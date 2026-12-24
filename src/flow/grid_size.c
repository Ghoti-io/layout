/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Layout.
 *
 * Ghoti.io Layout is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * Ghoti.io Layout is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
 * or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
 * License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The track sizing algorithm (CSS Grid 2, 12.3 to 12.7; design.md section 14) over data alone: tracks with their sizing
 * functions and the contributions of what lies in them, of one axis. A subgrid's items are further contributions.
 *
 * Arithmetic is in raw layout units. A share that does not divide is the floor of each track's exact position (the track
 * i of n takes floor(s(i+1)/n) - floor(si/n)), for equal shares and for flexible ones alike.
 *
 * Items with the same first track and span are one entry, its contributions their largest: every step takes the largest
 * increase any item asks of a track, and a larger contribution over the same tracks never asks less of any.
 */

#include "grid.h"

#include <stdlib.h>
#include <string.h>

#include "../core/error_internal.h"

#define INF INT64_MAX
/* Far past any layout size (which saturates at 2^31 raw), so that sums of tracks cannot overflow. */
#define CEILING ((int64_t)1 << 48)

/* The contributions of an entry, by what takes them. */
typedef struct Entry {
  uint32_t start, span;
  int64_t minimum;     /* its minimum contribution */
  int64_t limited_min; /* its min-content contribution limited by fixed maximums and floored by the minimum */
  int64_t limited_max;
  int64_t min_content, max_content;
  bool flexible;       /* it spans a flexible track */
} Entry;

typedef struct Sizer {
  GLAY_GridTrack * t;
  uint32_t n;
  int64_t gap;
  GLAY_GridConstraint constraint;
  /* Scratch, one per track. */
  int64_t * planned, * incurred, * head;
  uint32_t * set, * order, * touched;
  bool * marked, * growable;
  size_t touched_count;
} Sizer;

static int64_t clamp_size(int64_t v) {
  return v < 0 ? 0 : v > CEILING ? CEILING : v;
}

static bool intrinsic(uint8_t kind) {
  return kind == GLAY_BREADTH_AUTO || kind == GLAY_BREADTH_MIN_CONTENT || kind == GLAY_BREADTH_MAX_CONTENT;
}

/* `s` times the part `i` of `n`, floored. `s` is at most 2^48 and `i`, `n` at most 2^24: split so as not to overflow. */
static int64_t part(int64_t s, uint32_t i, uint32_t n) {
  return s / n * i + s % n * i / n;
}

/* Compare by key, then track, so that the order is the same everywhere. */
typedef struct Ranked {
  double key;
  uint32_t track;
} Ranked;

static int ranked_cmp(const void * a, const void * b) {
  const Ranked * x = (const Ranked *)a, * y = (const Ranked *)b;
  if (x->key != y->key) {
    return x->key < y->key ? -1 : 1;
  }
  return x->track < y->track ? -1 : x->track > y->track;
}

typedef struct Head {
  int64_t head;
  uint32_t track;
} Head;

static int head_cmp(const void * a, const void * b) {
  const Head * x = (const Head *)a, * y = (const Head *)b;
  if (x->head != y->head) {
    return x->head < y->head ? -1 : 1;
  }
  return x->track < y->track ? -1 : x->track > y->track;
}

static int track_cmp(const void * a, const void * b) {
  const Head * x = (const Head *)a, * y = (const Head *)b;
  return x->track < y->track ? -1 : x->track > y->track;
}

/* Distribute `space` equally among the `k` tracks of `set`, a track taking no more than its `head[]` (INF: no limit),
   adding to `inc[]`. `work` holds `k`. The rest is returned. */
static int64_t share(const uint32_t * set, size_t k, const int64_t * head, int64_t * inc, int64_t space, Head * work) {
  size_t frozen = 0;
  if (!k || space <= 0) {
    return space;
  }
  for (size_t i = 0; i < k; i++) {
    work[i].head = head[set[i]];
    work[i].track = set[i];
  }
  if (k > 1) {
    qsort(work, k, sizeof *work, head_cmp);
  }
  while (frozen < k && work[frozen].head <= space / (int64_t)(k - frozen)) {
    inc[work[frozen].track] += work[frozen].head;
    space -= work[frozen].head;
    frozen++;
  }
  const uint32_t left = (uint32_t)(k - frozen);
  if (!left) {
    return space;
  }
  /* The rest all have room for an equal share; the odd units go by the tracks' order. */
  if (left > 1) {
    qsort(work + frozen, left, sizeof *work, track_cmp);
  }
  for (uint32_t i = 0; i < left; i++) {
    inc[work[frozen + i].track] += part(space, i + 1, left) - part(space, i, left);
  }
  return 0;
}

int64_t glay__grid_tracks_total(const GLAY_GridTrack * t, uint32_t n, int64_t gap) {
  int64_t total = 0;
  bool first = true;
  for (uint32_t i = 0; i < n; i++) {
    if (t[i].collapsed) {
      continue;
    }
    total = clamp_size(total + t[i].base + (first ? 0 : gap));
    first = false;
  }
  return total;
}

/* The steps of 12.5 an accommodation is for. */
typedef enum {
  PHASE_INTRINSIC_MIN = 0,
  PHASE_CONTENT_MIN,
  PHASE_MAX_CONTENT_AUTO, /* limited max-content into auto and max-content minimums, under a max-content constraint */
  PHASE_MAX_CONTENT_MIN,
  PHASE_INTRINSIC_MAX,
  PHASE_MAX_CONTENT_MAX,
  PHASE_COUNT
} Phase;

static bool affects(const GLAY_GridTrack * t, Phase phase, bool flex_step) {
  if (flex_step && t->max_kind != GLAY_BREADTH_FLEX) {
    return false;
  }
  switch (phase) {
    case PHASE_INTRINSIC_MIN:
      return intrinsic(t->min_kind);
    case PHASE_CONTENT_MIN:
      return t->min_kind == GLAY_BREADTH_MIN_CONTENT || t->min_kind == GLAY_BREADTH_MAX_CONTENT;
    case PHASE_MAX_CONTENT_AUTO:
      return t->min_kind == GLAY_BREADTH_AUTO || t->min_kind == GLAY_BREADTH_MAX_CONTENT;
    case PHASE_MAX_CONTENT_MIN:
      return t->min_kind == GLAY_BREADTH_MAX_CONTENT;
    case PHASE_INTRINSIC_MAX:
      return intrinsic(t->max_kind);
    case PHASE_MAX_CONTENT_MAX:
      return t->max_kind == GLAY_BREADTH_MAX_CONTENT || t->max_kind == GLAY_BREADTH_AUTO;
    default:
      return false;
  }
}

/* How much more `track` may take up to its limit, past what it has already incurred: of its base size, or with `limits`
   of its growth limit. */
static int64_t headroom(const Sizer * s, uint32_t track, bool limits) {
  const GLAY_GridTrack * t = &s->t[track];
  int64_t size = t->base, limit = t->limit;
  if (limits) {
    size = t->limit == INF ? t->base : t->limit;
    limit = t->limit != INF && !s->growable[track] ? t->limit : t->fit_content ? t->max : INF;
  }
  else if (t->fit_content && t->max < limit) {
    limit = t->max;
  }
  if (limit == INF) {
    return INF;
  }
  size += s->incurred[track];
  return limit > size ? limit - size : 0;
}

/* Distribute extra space (12.5.1) for one entry in one phase: fill `planned[]`. */
static void accommodate(Sizer * s, const Entry * e, Phase phase, bool flex_step, Head * work) {
  const bool limits = phase >= PHASE_INTRINSIC_MAX;
  const int64_t contribution = phase == PHASE_INTRINSIC_MIN
                                   ? (s->constraint == GLAY_GRID_SIZE_AVAILABLE ? e->minimum : e->limited_min)
                               : phase == PHASE_CONTENT_MIN ? e->min_content
                               : phase == PHASE_MAX_CONTENT_AUTO ? e->limited_max
                               : phase == PHASE_INTRINSIC_MAX ? e->min_content
                                                              : e->max_content;
  int64_t space = contribution;
  size_t k = 0, gutters = 0;
  uint32_t * set = s->set, * others = s->order;
  size_t other = 0;
  for (uint32_t i = e->start; i < e->start + e->span; i++) {
    const GLAY_GridTrack * t = &s->t[i];
    space -= limits && t->limit != INF ? t->limit : t->base;
    gutters += t->collapsed ? 0 : 1;
    if (affects(t, phase, flex_step)) {
      set[k++] = i;
    }
    else {
      others[other++] = i;
    }
  }
  if (!k) {
    return;
  }
  space -= gutters ? s->gap * (int64_t)(gutters - 1) : 0;
  space = space > 0 ? space : 0;
  for (uint32_t i = e->start; i < e->start + e->span; i++) {
    s->incurred[i] = 0;
  }
  if (flex_step) {
    /* By the flex factors where they sum to 1 or more; else that part by them and the rest equally. */
    double sum = 0, at = 0;
    for (size_t i = 0; i < k; i++) {
      sum += s->t[set[i]].factor;
    }
    int64_t given = 0;
    for (size_t i = 0; i < k; i++) {
      at += sum >= 1 ? s->t[set[i]].factor / sum : s->t[set[i]].factor + (1 - sum) / (double)k;
      int64_t to = i + 1 == k ? space : (int64_t)((double)space * at + 1e-6);
      to = to > space ? space : to < given ? given : to;
      s->incurred[set[i]] = to - given;
      given = to;
    }
  }
  else if (space) {
    for (size_t i = 0; i < k; i++) {
      s->head[set[i]] = headroom(s, set[i], limits);
    }
    space = share(set, k, s->head, s->incurred, space, work);
    if (space && other) {
      for (size_t i = 0; i < other; i++) {
        /* A flexible track takes its space in 12.5's fourth step. */
        s->head[others[i]] = s->t[others[i]].max_kind == GLAY_BREADTH_FLEX ? 0 : headroom(s, others[i], limits);
      }
      space = share(others, other, s->head, s->incurred, space, work);
    }
    /* Beyond the limits, into the tracks whose maximum sizing function says they take it; a fit-content() track is
       max-content until it reaches its argument. */
    while (space) {
      size_t m = 0;
      for (size_t i = 0; i < k; i++) {
        const GLAY_GridTrack * t = &s->t[set[i]];
        const bool full = t->fit_content && (limits && t->limit != INF ? t->limit : t->base) + s->incurred[set[i]] >= t->max;
        const bool wanted = phase == PHASE_MAX_CONTENT_AUTO || phase == PHASE_MAX_CONTENT_MIN
                                ? t->max_kind == GLAY_BREADTH_MAX_CONTENT || t->max_kind == GLAY_BREADTH_AUTO
                                : intrinsic(t->max_kind);
        if (wanted && !full) {
          others[m] = set[i];
          s->head[set[i]] = t->fit_content ? t->max - (limits && t->limit != INF ? t->limit : t->base) - s->incurred[set[i]] : INF;
          m++;
        }
      }
      if (!m) {
        if (!limits) {
          for (size_t i = 0; i < k; i++) {
            s->head[set[i]] = INF;
          }
          share(set, k, s->head, s->incurred, space, work);
        }
        break;
      }
      space = share(others, m, s->head, s->incurred, space, work);
    }
  }
  for (size_t i = 0; i < k; i++) {
    const uint32_t track = set[i];
    if (!s->marked[track]) {
      s->marked[track] = true;
      s->touched[s->touched_count++] = track;
      s->planned[track] = 0;
    }
    if (s->incurred[track] > s->planned[track]) {
      s->planned[track] = s->incurred[track];
    }
  }
}

/* One phase over the entries of a group: what they ask is planned, then given. */
static void run_phase(Sizer * s, const Entry * e, size_t count, Phase phase, bool flex_step, Head * work) {
  s->touched_count = 0;
  for (size_t i = 0; i < count; i++) {
    accommodate(s, &e[i], phase, flex_step, work);
  }
  for (size_t i = 0; i < s->touched_count; i++) {
    const uint32_t track = s->touched[i];
    GLAY_GridTrack * t = &s->t[track];
    s->marked[track] = false;
    if (phase < PHASE_INTRINSIC_MAX) {
      t->base = clamp_size(t->base + s->planned[track]);
    }
    else if (t->limit == INF) {
      t->limit = clamp_size(t->base + s->planned[track]);
      s->growable[track] = phase == PHASE_INTRINSIC_MAX;
    }
    else {
      t->limit = clamp_size(t->limit + s->planned[track]);
    }
  }
}

static void limits_follow_bases(Sizer * s) {
  for (uint32_t i = 0; i < s->n; i++) {
    if (s->t[i].limit < s->t[i].base) {
      s->t[i].limit = s->t[i].base;
    }
  }
}

/* The five accommodations of a group of spanning items (12.5, step 3 and 4). */
static void spanning(Sizer * s, const Entry * e, size_t count, bool flex_step, Head * work) {
  run_phase(s, e, count, PHASE_INTRINSIC_MIN, flex_step, work);
  run_phase(s, e, count, PHASE_CONTENT_MIN, flex_step, work);
  if (s->constraint == GLAY_GRID_SIZE_MAX_CONTENT) {
    run_phase(s, e, count, PHASE_MAX_CONTENT_AUTO, flex_step, work);
  }
  run_phase(s, e, count, PHASE_MAX_CONTENT_MIN, flex_step, work);
  limits_follow_bases(s);
  if (!flex_step) {
    /* (a flexible track's maximum is not intrinsic) */
    run_phase(s, e, count, PHASE_INTRINSIC_MAX, false, work);
    limits_follow_bases(s);
    run_phase(s, e, count, PHASE_MAX_CONTENT_MAX, false, work);
    limits_follow_bases(s);
    memset(s->growable, 0, s->n * sizeof *s->growable);
  }
}

/* 12.5, step 2: the items of one track that does not flex. */
static void single_span(Sizer * s, const Entry * e) {
  GLAY_GridTrack * t = &s->t[e->start];
  if (t->min_kind == GLAY_BREADTH_MIN_CONTENT) {
    t->base = t->base > e->min_content ? t->base : clamp_size(e->min_content);
  }
  else if (t->min_kind == GLAY_BREADTH_MAX_CONTENT) {
    t->base = t->base > e->max_content ? t->base : clamp_size(e->max_content);
  }
  else if (t->min_kind == GLAY_BREADTH_AUTO) {
    /* Under a min-content constraint 12.5 step 2 asks for the limited min-content contribution, and both browsers take the minimum
       contribution there. In a size found from the content, the rows of an automatic height among them, both do as the text says. */
    const int64_t v = s->constraint == GLAY_GRID_SIZE_MAX_CONTENT ? e->limited_min : e->minimum;
    t->base = t->base > v ? t->base : clamp_size(v);
  }
  if (t->max_kind == GLAY_BREADTH_MIN_CONTENT || t->max_kind == GLAY_BREADTH_MAX_CONTENT || t->max_kind == GLAY_BREADTH_AUTO) {
    int64_t v = clamp_size(t->max_kind == GLAY_BREADTH_MIN_CONTENT ? e->min_content : e->max_content);
    if (t->fit_content && v > t->max) {
      v = t->max;
    }
    t->limit = t->limit == INF || v > t->limit ? v : t->limit;
  }
  if (t->limit < t->base) {
    t->limit = t->base;
  }
}

/* 12.6: distribute `free` to the bases, up to the limits. */
static void maximize(Sizer * s, int64_t space, Head * work) {
  size_t k = 0;
  for (uint32_t i = 0; i < s->n; i++) {
    s->incurred[i] = 0;
    if (!s->t[i].collapsed && s->t[i].limit > s->t[i].base) {
      s->set[k++] = i;
      s->head[i] = s->t[i].limit - s->t[i].base;
    }
  }
  share(s->set, k, s->head, s->incurred, space, work);
  for (uint32_t i = 0; i < s->n; i++) {
    s->t[i].base += s->incurred[i];
  }
}

/* 12.7.1: the size of an fr that fills `space` with the `count` tracks from `start`, gutters apart; `work` holds `count`.
   Zero where nothing is left to fill. */
static double find_fr(const Sizer * s, uint32_t start, uint32_t count, int64_t space, Ranked * work) {
  double sum = 0, leftover = (double)space;
  size_t k = 0;
  for (uint32_t i = start; i < start + count; i++) {
    const GLAY_GridTrack * t = &s->t[i];
    if (t->max_kind == GLAY_BREADTH_FLEX && t->factor > 0) {
      sum += t->factor;
      work[k].key = -((double)t->base / t->factor);
      work[k].track = i;
      k++;
    }
    else {
      leftover -= (double)t->base;
    }
  }
  /* The largest base per flex factor first: those are the ones an fr may be too small for. */
  if (k > 1) {
    qsort(work, k, sizeof *work, ranked_cmp);
  }
  for (size_t i = 0; i < k; i++) {
    const double fr = leftover / (sum > 1 ? sum : 1);
    if (fr >= -work[i].key) {
      return fr > 0 ? fr : 0;
    }
    leftover -= (double)s->t[work[i].track].base;
    sum -= s->t[work[i].track].factor;
  }
  return 0;
}

/* The bases the flex fraction `fr` gives, into `out[]`. */
static void flexed(const Sizer * s, double fr, int64_t * out) {
  double at = 0;
  for (uint32_t i = 0; i < s->n; i++) {
    const GLAY_GridTrack * t = &s->t[i];
    out[i] = t->base;
    if (t->max_kind != GLAY_BREADTH_FLEX || t->collapsed || (double)t->base > fr * t->factor) {
      continue; /* (a track whose base is the larger keeps it, and takes no part of the space) */
    }
    const int64_t from = (int64_t)(at + 1e-6); /* (never negative: truncation floors) */
    const double most = (double)CEILING;
    at += fr * t->factor;
    at = at > most ? most : at;
    const int64_t size = (int64_t)(at + 1e-6) - from;
    out[i] = size > t->base ? size : t->base;
  }
}

static int64_t total_of(const Sizer * s, const int64_t * base) {
  int64_t total = 0;
  bool first = true;
  for (uint32_t i = 0; i < s->n; i++) {
    if (s->t[i].collapsed) {
      continue;
    }
    total = clamp_size(total + base[i] + (first ? 0 : s->gap));
    first = false;
  }
  return total;
}

static int64_t gutters_of(const Sizer * s, uint32_t start, uint32_t count) {
  int64_t n = 0;
  for (uint32_t i = start; i < start + count; i++) {
    n += s->t[i].collapsed ? 0 : 1;
  }
  return n > 1 ? s->gap * (n - 1) : 0;
}

static void expand_flexible(Sizer * s, const GLAY_GridSpace * space, const Entry * flex_entries, size_t count,
    Ranked * ranked) {
  const int64_t gutters = gutters_of(s, 0, s->n);
  double fr = 0;
  if (s->constraint == GLAY_GRID_SIZE_MIN_CONTENT) {
    return;
  }
  if (s->constraint == GLAY_GRID_SIZE_AVAILABLE) {
    if (space->available > glay__grid_tracks_total(s->t, s->n, s->gap)) {
      fr = find_fr(s, 0, s->n, space->available - gutters, ranked);
    }
  }
  else {
    for (uint32_t i = 0; i < s->n; i++) {
      const GLAY_GridTrack * t = &s->t[i];
      if (t->max_kind == GLAY_BREADTH_FLEX) {
        const double v = t->factor > 1 ? (double)t->base / t->factor : (double)t->base;
        fr = v > fr ? v : fr;
      }
    }
    for (size_t i = 0; i < count; i++) {
      const Entry * e = &flex_entries[i];
      const double v = find_fr(s, e->start, e->span, e->max_content - gutters_of(s, e->start, e->span), ranked);
      fr = v > fr ? v : fr;
    }
  }
  flexed(s, fr, s->planned);
  if (s->constraint != GLAY_GRID_SIZE_AVAILABLE) {
    const int64_t total = total_of(s, s->planned);
    const bool over = space->has_max && total > space->max, under = total < space->min;
    if (over || under) {
      fr = find_fr(s, 0, s->n, (under ? space->min : space->max) - gutters, ranked);
      flexed(s, fr, s->planned);
    }
  }
  for (uint32_t i = 0; i < s->n; i++) {
    s->t[i].base = s->planned[i];
  }
}

/* 12.8. */
static void stretch_auto(Sizer * s, const GLAY_GridSpace * space) {
  const int64_t available = s->constraint == GLAY_GRID_SIZE_AVAILABLE ? space->available : space->min;
  uint32_t k = 0, at = 0;
  if (space->no_stretch || (s->constraint == GLAY_GRID_SIZE_MIN_CONTENT && !space->min)) {
    return;
  }
  const int64_t rest = available - glay__grid_tracks_total(s->t, s->n, s->gap);
  for (uint32_t i = 0; i < s->n; i++) {
    k += s->t[i].max_kind == GLAY_BREADTH_AUTO && !s->t[i].collapsed;
  }
  if (rest <= 0 || !k) {
    return;
  }
  for (uint32_t i = 0; i < s->n; i++) {
    if (s->t[i].max_kind == GLAY_BREADTH_AUTO && !s->t[i].collapsed) {
      s->t[i].base += part(rest, at + 1, k) - part(rest, at, k);
      at++;
    }
  }
}

static int entry_cmp(const void * a, const void * b) {
  const Entry * x = (const Entry *)a, * y = (const Entry *)b;
  if (x->flexible != y->flexible) {
    return x->flexible ? 1 : -1;
  }
  if (x->span != y->span) {
    return x->span < y->span ? -1 : 1;
  }
  return x->start < y->start ? -1 : x->start > y->start;
}

/* What the tracks before each one hold, for an item's span to be read in constant time. */
typedef struct Prefix {
  uint32_t content, flexible, automatic, fixed, shown;
  int64_t fixed_max, limit_max; /* the sums of fixed maximums; and of those and fit-content() arguments */
  uint32_t limited;
} Prefix;

/* The entries the items make, with their contributions as each step takes them; `*count` of them. */
static size_t entries(const Sizer * s, const GLAY_GridContribution * items, size_t item_count, const Prefix * p,
    Entry * out) {
  size_t n = 0;
  for (size_t i = 0; i < item_count; i++) {
    const GLAY_GridContribution * c = &items[i];
    const uint32_t a = c->start, b = c->start + c->span;
    Entry * e;
    if (p[b].content == p[a].content && p[b].flexible == p[a].flexible) {
      continue; /* only tracks of a fixed size */
    }
    if (c->edge && !intrinsic(s->t[a].min_kind)) {
      continue;
    }
    e = &out[n++];
    e->start = a;
    e->span = c->span;
    e->flexible = p[b].flexible != p[a].flexible;
    e->min_content = clamp_size(c->min_content);
    e->max_content = clamp_size(c->max_content);
    int64_t minimum = c->minimum;
    if (c->automatic) {
      /* 6.6: content-based where it spans an auto minimum and, spanning more than one track, no flexible one; within
         fixed maximums, the stretch fit into them. */
      minimum = c->floor;
      if (p[b].automatic != p[a].automatic && (c->span == 1 || !e->flexible)) {
        minimum = c->minimum;
        if (p[b].fixed - p[a].fixed == c->span) {
          const uint32_t shown = p[b].shown - p[a].shown;
          const int64_t most = p[b].fixed_max - p[a].fixed_max + (shown ? s->gap * (int64_t)(shown - 1) : 0);
          minimum = minimum < most ? minimum : most;
        }
        minimum = minimum > c->floor ? minimum : c->floor;
      }
    }
    e->minimum = clamp_size(minimum);
    e->limited_min = e->min_content;
    e->limited_max = e->max_content;
    if (p[b].limited - p[a].limited == c->span) {
      const uint32_t shown = p[b].shown - p[a].shown;
      const int64_t most = p[b].limit_max - p[a].limit_max + (shown ? s->gap * (int64_t)(shown - 1) : 0);
      e->limited_min = e->limited_min < most ? e->limited_min : most;
      e->limited_max = e->limited_max < most ? e->limited_max : most;
    }
    e->limited_min = e->limited_min > e->minimum ? e->limited_min : e->minimum;
    e->limited_max = e->limited_max > e->minimum ? e->limited_max : e->minimum;
  }
  if (n > 1) {
    qsort(out, n, sizeof *out, entry_cmp);
  }
  size_t kept = 0;
  for (size_t i = 0; i < n; i++) {
    Entry * last = kept ? &out[kept - 1] : NULL;
    if (last && last->start == out[i].start && last->span == out[i].span) {
#define LARGEST(f) last->f = last->f > out[i].f ? last->f : out[i].f
      LARGEST(minimum);
      LARGEST(limited_min);
      LARGEST(limited_max);
      LARGEST(min_content);
      LARGEST(max_content);
#undef LARGEST
    }
    else {
      out[kept++] = out[i];
    }
  }
  return kept;
}

GLAY_Result glay__grid_size_tracks(const GLAY_Allocator * a, GLAY_GridTrack * tracks, uint32_t count,
    const GLAY_GridContribution * items, size_t item_count, const GLAY_GridSpace * space, uint64_t work_limit,
    GLAY_Error * error) {
  Sizer s;
  Prefix * prefix = NULL;
  Entry * e = NULL;
  Head * work = NULL;
  Ranked * ranked = NULL;
  int64_t * longs = NULL;
  uint32_t * ints = NULL;
  bool * flags = NULL;
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  if (!count) {
    return GLAY_OK;
  }
  memset(&s, 0, sizeof s);
  s.t = tracks;
  s.n = count;
  s.gap = space->gap;
  s.constraint = space->constraint;
  if (!(prefix = (Prefix *)a->calloc_fn(a->ctx, (size_t)count + 1, sizeof *prefix)) ||
      !(longs = (int64_t *)a->calloc_fn(a->ctx, (size_t)count * 3, sizeof *longs)) ||
      !(ints = (uint32_t *)a->calloc_fn(a->ctx, (size_t)count * 3, sizeof *ints)) ||
      !(flags = (bool *)a->calloc_fn(a->ctx, (size_t)count * 2, sizeof *flags)) ||
      !(work = (Head *)a->calloc_fn(a->ctx, count, sizeof *work)) ||
      !(ranked = (Ranked *)a->calloc_fn(a->ctx, count, sizeof *ranked)) ||
      (item_count && !(e = (Entry *)a->calloc_fn(a->ctx, item_count, sizeof *e)))) {
    r = GLAY_ERR_OOM;
    glay__error_set(error, r, "Out of memory sizing a grid's tracks", NULL);
    goto done;
  }
  s.planned = longs;
  s.incurred = longs + count;
  s.head = longs + 2 * (size_t)count;
  s.set = ints;
  s.order = ints + count;
  s.touched = ints + 2 * (size_t)count;
  s.marked = flags;
  s.growable = flags + count;
  /* 12.4 */
  for (uint32_t i = 0; i < count; i++) {
    GLAY_GridTrack * t = &tracks[i];
    t->base = !t->collapsed && t->min_kind == GLAY_BREADTH_LENGTH ? clamp_size(t->min) : 0;
    t->limit = t->collapsed                              ? 0
               : t->max_kind == GLAY_BREADTH_LENGTH && !t->fit_content ? clamp_size(t->max)
                                                                       : INF;
    if (t->limit < t->base) {
      t->limit = t->base;
    }
    Prefix * p = &prefix[i + 1];
    const bool fixed = !t->fit_content && t->max_kind == GLAY_BREADTH_LENGTH;
    *p = prefix[i];
    p->content += !t->collapsed && (intrinsic(t->min_kind) || intrinsic(t->max_kind));
    p->flexible += t->max_kind == GLAY_BREADTH_FLEX;
    p->automatic += t->min_kind == GLAY_BREADTH_AUTO;
    p->shown += !t->collapsed;
    if (fixed) {
      p->fixed++;
      p->fixed_max += clamp_size(t->max);
    }
    if (fixed || t->fit_content) {
      p->limited++;
      p->limit_max += clamp_size(t->max);
    }
  }
  n = entries(&s, items, item_count, prefix, e);
  {
    uint64_t spans = 0;
    for (size_t i = 0; i < n; i++) {
      spans += e[i].span;
      if (spans > work_limit) {
        r = GLAY_ERR_LIMIT;
        glay__error_set(error, r, "A grid's items span more tracks than sizing them is allowed", "max_grid_cells");
        goto done;
      }
    }
  }
  /* 12.5 */
  {
    size_t i = 0;
    while (i < n && !e[i].flexible) {
      size_t j = i + 1;
      while (j < n && !e[j].flexible && e[j].span == e[i].span) {
        j++;
      }
      if (e[i].span == 1) {
        for (size_t k = i; k < j; k++) {
          single_span(&s, &e[k]);
        }
      }
      else {
        spanning(&s, &e[i], j - i, false, work);
      }
      i = j;
    }
    if (i < n) {
      spanning(&s, &e[i], n - i, true, work);
    }
    for (uint32_t t = 0; t < count; t++) {
      if (tracks[t].limit == INF) {
        tracks[t].limit = tracks[t].base;
      }
    }
    /* 12.6 */
    if (s.constraint == GLAY_GRID_SIZE_AVAILABLE) {
      const int64_t rest = space->available - glay__grid_tracks_total(tracks, count, s.gap);
      if (rest > 0) {
        maximize(&s, rest, work);
      }
    }
    else if (s.constraint == GLAY_GRID_SIZE_MAX_CONTENT) {
      for (uint32_t t = 0; t < count; t++) {
        s.planned[t] = tracks[t].limit;
      }
      if (space->has_max && total_of(&s, s.planned) > space->max) {
        const int64_t rest = space->max - glay__grid_tracks_total(tracks, count, s.gap);
        if (rest > 0) {
          maximize(&s, rest, work);
        }
      }
      else {
        for (uint32_t t = 0; t < count; t++) {
          tracks[t].base = tracks[t].limit;
        }
      }
    }
    expand_flexible(&s, space, e + i, n - i, ranked);
    stretch_auto(&s, space);
  }
done:
  a->free_fn(a->ctx, prefix);
  a->free_fn(a->ctx, longs);
  a->free_fn(a->ctx, ints);
  a->free_fn(a->ctx, flags);
  a->free_fn(a->ctx, work);
  a->free_fn(a->ctx, ranked);
  a->free_fn(a->ctx, e);
  return r;
}
