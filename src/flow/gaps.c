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
 * The record of a container's gaps (gaps.h).
 */

#include "gaps.h"

#include "../core/error_internal.h"

#include <stdlib.h>
#include <string.h>

static GLAY_Result gaps_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static bool draws(const GMARK_CSS_Value * v, int depth) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    return !glay__is_keyword(v, "none") && !glay__is_keyword(v, "hidden") && !glay__is_keyword(v, "auto"); /* (`repeat(auto, ...)`) */
  }
  for (size_t i = 0; depth < 8 && i < v->child_count; i++) {
    if (draws(&v->children[i], depth + 1)) {
      return true;
    }
  }
  return false;
}

bool glay__gaps_wanted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return style && (draws(gmark_css_computed_root(style, props->rule_style[0]), 0) ||
                      draws(gmark_css_computed_root(style, props->rule_style[1]), 0));
}

/* ---- the record's one allocation ---- */

typedef struct Record {
  GLAY_FragmentGaps * out;
  GLAY_Gap * gaps[2];
  GLAY_GapJunction * junctions;
  GLAY_GapRun * runs;
  GLAY_GapStretch * stretches;
} Record;

static GLAY_Result record_make(const GLAY_Allocator * a, GLAY_GapContainer container, size_t columns, size_t rows,
    size_t junctions, size_t runs, size_t stretches, Record * rec, GLAY_Error * error) {
  /* Every part is a struct whose alignment is a pointer's or less, and whose size is a multiple of its alignment: laid
     out from the strictest down they need no padding between them. */
  const size_t sizes[5] = {sizeof(GLAY_FragmentGaps), sizeof(GLAY_Gap), sizeof(GLAY_GapJunction), sizeof(GLAY_GapRun),
      sizeof(GLAY_GapStretch)};
  const size_t counts[5] = {1, columns + rows, junctions, runs, stretches};
  size_t at[5], total = 0;
  _Static_assert(_Alignof(GLAY_FragmentGaps) >= _Alignof(GLAY_Gap) && _Alignof(GLAY_Gap) >= _Alignof(GLAY_GapJunction) &&
          _Alignof(GLAY_GapJunction) >= _Alignof(GLAY_GapRun) && _Alignof(GLAY_GapRun) >= _Alignof(GLAY_GapStretch),
      "the parts are laid out without padding");
  for (int i = 0; i < 5; i++) {
    at[i] = total;
    if (counts[i] > (SIZE_MAX - total) / sizes[i]) {
      return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
    }
    total += counts[i] * sizes[i];
  }
  char * base = (char *)a->calloc_fn(a->ctx, 1, total);
  if (!base) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  rec->out = (GLAY_FragmentGaps *)(void *)base;
  rec->gaps[0] = (GLAY_Gap *)(void *)(base + at[1]);
  rec->gaps[1] = rec->gaps[0] + columns;
  rec->junctions = (GLAY_GapJunction *)(void *)(base + at[2]);
  rec->runs = (GLAY_GapRun *)(void *)(base + at[3]);
  rec->stretches = (GLAY_GapStretch *)(void *)(base + at[4]);
  rec->out->container = container;
  rec->out->gaps[0] = rec->gaps[0];
  rec->out->gaps[1] = rec->gaps[1];
  rec->out->count[0] = rec->out->total[0] = columns; /* (a container that breaks says how many it has itself) */
  rec->out->count[1] = rec->out->total[1] = rows;
  return GLAY_OK;
}

/* A gap of axis `x` (GLAY_GapAxis) as wide as `across` that runs along `along`. */
static void set_gap(GLAY_Gap * g, int x, GLAY_GapSpan across, GLAY_GapSpan along) {
  bool clamped = false;
  const GLAY_Unit width = glay_unit_sub(across.end, across.start, &clamped);
  const GLAY_Unit length = glay_unit_sub(along.end, along.start, &clamped);
  g->rect.offset.inline_offset = x == GLAY_GAP_COLUMN ? across.start : along.start;
  g->rect.offset.block_offset = x == GLAY_GAP_COLUMN ? along.start : across.start;
  g->rect.size.inline_size = x == GLAY_GAP_COLUMN ? width : length;
  g->rect.size.block_size = x == GLAY_GAP_COLUMN ? length : width;
  g->before = (GLAY_GapJunction){along.start, along.start, GLAY_GAP_NONE, GLAY_GAP_NONE};
  g->after = (GLAY_GapJunction){along.end, along.end, GLAY_GAP_NONE, GLAY_GAP_NONE};
}

/* ---- grid ---- */

/* An item beside or across gutter `gap` starts (or ends) at segment `at`. */
typedef struct Edge {
  uint32_t gap, at;
  uint8_t which; /* the bit's index: 0 crossed, 1 before, 2 after */
  int8_t step;
} Edge;

static int by_edge(const void * a, const void * b) {
  const Edge * x = (const Edge *)a, * y = (const Edge *)b;
  if (x->gap != y->gap) {
    return x->gap < y->gap ? -1 : 1;
  }
  return x->at < y->at ? -1 : x->at > y->at;
}

/* The gutters of one axis an item touches: the ones it lies across, and one on each side. */
static size_t touched(const GLAY_GapArea * area, int x, size_t gutters) {
  return (size_t)(area->end[x] - area->start[x] - 1) + (area->start[x] > 0) + (area->end[x] <= gutters);
}

static size_t put_edges(Edge * edges, size_t n, const GLAY_GapArea * area, int x, uint32_t gap, uint8_t which) {
  edges[n++] = (Edge){gap, area->start[1 - x], which, 1};
  edges[n++] = (Edge){gap, area->end[1 - x], which, -1};
  return n;
}

/* The runs of axis `x`'s gutters, each of `segments` segments, from the sorted edges. */
static size_t make_runs(GLAY_Gap * gaps, size_t count, size_t segments, const Edge * edges, size_t edge_count,
    GLAY_GapRun * runs) {
  size_t e = 0, n = 0;
  for (size_t i = 0; i < count; i++) {
    size_t inside[3] = {0, 0, 0};
    GLAY_GapRun * first = &runs[n], * last = NULL;
    size_t at = 0;
    while (at < segments) {
      unsigned flags;
      size_t next;
      for (; e < edge_count && edges[e].gap == i && edges[e].at == at; e++) {
        inside[edges[e].which] += (size_t)(ptrdiff_t)edges[e].step;
      }
      next = e < edge_count && edges[e].gap == i ? edges[e].at : segments;
      flags = inside[0] ? (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER
                        : (inside[1] ? (unsigned)GLAY_GAP_BEFORE : 0u) | (inside[2] ? (unsigned)GLAY_GAP_AFTER : 0u);
      if (last && last->flags == flags) {
        last->end = next;
      }
      else {
        last = &runs[n++];
        last->end = next;
        last->flags = flags;
      }
      at = next;
    }
    while (e < edge_count && edges[e].gap == i) {
      e++; /* the ends at the last track */
    }
    gaps[i].runs = first;
    gaps[i].run_count = (size_t)(&runs[n] - first);
  }
  return n;
}

GLAY_Result glay__gaps_grid(const GLAY_Allocator * a, const GLAY_GapSpan * const gutters[2], const size_t count[2],
    size_t rows_before, const GLAY_GapSpan extent[2], const GLAY_GapArea * areas, size_t area_count, uint64_t limit, GLAY_FragmentGaps ** out,
    GLAY_Error * error) {
  GLAY_Result r;
  Record rec;
  Edge * edges = NULL;
  size_t sides[2] = {0, 0}, n = 0;
  *out = NULL;
  for (size_t i = 0; i < area_count; i++) {
    sides[0] += touched(&areas[i], 0, count[0]);
    sides[1] += touched(&areas[i], 1, count[1]);
    if ((uint64_t)sides[0] + sides[1] > limit || sides[0] + sides[1] > SIZE_MAX / (4 * sizeof *edges)) {
      return gaps_fail(error, GLAY_ERR_LIMIT, "The items of a grid lie beside more gaps than the limit allows", "max_grid_cells");
    }
  }
  /* A run starts at an edge or at its gap's start. */
  const size_t most = sides[0] > sides[1] ? sides[0] : sides[1];
  if (most && !(edges = (Edge *)a->malloc_fn(a->ctx, most * 2 * sizeof *edges))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  if ((r = record_make(a, GLAY_GAPS_GRID, count[0], count[1], count[0] + count[1],
           count[0] + count[1] + 2 * (sides[0] + sides[1]), 0, &rec, error)) != GLAY_OK) {
    a->free_fn(a->ctx, edges);
    return r;
  }
  /* Every column gap meets the same row gaps, and the other way round. */
  GLAY_GapJunction * met[2] = {rec.junctions, rec.junctions + count[1]};
  for (int x = 0; x < 2; x++) {
    size_t m = 0;
    for (size_t i = 0; i < count[1 - x]; i++) {
      met[x][i] = (GLAY_GapJunction){gutters[1 - x][i].start, gutters[1 - x][i].end, i, GLAY_GAP_NONE};
    }
    for (size_t i = 0; i < count[x]; i++) {
      set_gap(&rec.gaps[x][i], x, gutters[x][i], extent[1 - x]);
      rec.gaps[x][i].number = x == GLAY_GAP_ROW ? rows_before + i : i;
      rec.gaps[x][i].junctions = met[x];
      rec.gaps[x][i].junction_count = count[1 - x];
    }
    for (size_t i = 0; count[x] && i < area_count; i++) {
      const GLAY_GapArea * it = &areas[i];
      if (it->start[x] > 0) {
        m = put_edges(edges, m, it, x, it->start[x] - 1, 2);
      }
      for (uint32_t t = it->start[x]; t + 1 < it->end[x]; t++) {
        m = put_edges(edges, m, it, x, t, 0);
      }
      if (it->end[x] <= count[x]) {
        m = put_edges(edges, m, it, x, it->end[x] - 1, 1);
      }
    }
    if (m) {
      qsort(edges, m, sizeof *edges, by_edge);
    }
    n += make_runs(rec.gaps[x], count[x], count[1 - x] + 1, edges, m, rec.runs + n);
  }
  a->free_fn(a->ctx, edges);
  *out = rec.out;
  return GLAY_OK;
}

/* ---- grid lanes ---- */

/* One track of an item: the items of one track in the order of their places along it. */
typedef struct LaneEntry {
  uint32_t track;
  GLAY_Unit at;
  size_t item;
} LaneEntry;

static int by_place(const void * a, const void * b) {
  const LaneEntry * x = (const LaneEntry *)a, * y = (const LaneEntry *)b;
  if (x->track != y->track) {
    return x->track < y->track ? -1 : 1;
  }
  if (glay_unit_to_raw(x->at) != glay_unit_to_raw(y->at)) {
    return glay_unit_cmp(x->at, y->at) < 0 ? -1 : 1;
  }
  return x->item < y->item ? -1 : x->item > y->item;
}

static int by_junction(const void * a, const void * b) {
  const GLAY_GapJunction * x = (const GLAY_GapJunction *)a, * y = (const GLAY_GapJunction *)b;
  const int order = glay_unit_cmp(x->start, y->start);
  return order ? order : x->crossing < y->crossing ? -1 : x->crossing > y->crossing; /* (::GLAY_GAP_NONE last) */
}

static int by_stretch(const void * a, const void * b) {
  return glay_unit_cmp(((const GLAY_GapStretch *)a)->start, ((const GLAY_GapStretch *)b)->start);
}

/* Put in order and joined where they overlap or touch; an empty one is left out. */
static size_t joined(GLAY_GapStretch * s, size_t n) {
  size_t out = 0;
  if (n) {
    qsort(s, n, sizeof *s, by_stretch);
  }
  for (size_t i = 0; i < n; i++) {
    if (glay_unit_cmp(s[i].end, s[i].start) <= 0) {
      continue;
    }
    if (out && glay_unit_cmp(s[i].start, s[out - 1].end) <= 0) {
      s[out - 1].end = glay_unit_max_of(s[out - 1].end, s[i].end);
    }
    else {
      s[out++] = s[i];
    }
  }
  return out;
}

/* Join the stretches of `s`, apart and in order, that only gutters of `through` (likewise) lie between. */
static size_t bridged(GLAY_GapStretch * s, size_t n, const GLAY_GapStretch * through, size_t gutters) {
  size_t out = 0, k = 0;
  for (size_t i = 0; i < n; i++) {
    if (out) {
      while (k < gutters && glay_unit_cmp(through[k].end, s[out - 1].end) <= 0) {
        k++;
      }
      if (k < gutters && glay_unit_cmp(through[k].start, s[out - 1].end) <= 0 && glay_unit_cmp(through[k].end, s[i].start) >= 0) {
        s[out - 1].end = s[i].end;
        continue;
      }
    }
    s[out++] = s[i];
  }
  return out;
}

/* What one gap of the grid axis is made of, in scratch space the sizes of which the record's maker knows. */
typedef struct LaneGap {
  GLAY_GapJunction * met;                        /* its junctions, */
  GLAY_GapStretch * gutters, * over, * side[2];  /* the stacking axis's gutters beside it, the items across it, and those
                                                    on each side, */
  GLAY_GapStretch * both;                        /* and what is made of the last two */
  size_t met_count, gutter_count, over_count, side_count[2], both_count;
} LaneGap;

/* Whether one of the stretches of `s`, joined, lies in part between `from` and `to`; `*k` goes on from segment to segment. */
static bool lies(const GLAY_GapStretch * s, size_t n, size_t * k, GLAY_Unit from, GLAY_Unit to) {
  while (*k < n && glay_unit_cmp(s[*k].end, from) <= 0) {
    ++*k;
  }
  return *k < n && glay_unit_cmp(s[*k].start, to) < 0;
}

static void lane_junction(LaneGap * g, GLAY_Unit start, GLAY_Unit end, GLAY_GapSpan range, size_t crossing) {
  start = glay_unit_max_of(start, range.start);
  end = glay_unit_min_of(end, range.end);
  if (glay_unit_cmp(start, end) <= 0) {
    g->met[g->met_count++] = (GLAY_GapJunction){start, end, crossing, GLAY_GAP_NONE};
  }
}

/* Whether junction `i` of `g` and the one after it are one place, taken twice. */
static bool twice(const LaneGap * g, size_t i) {
  return i + 1 < g->met_count && glay_unit_cmp(g->met[i].start, g->met[i + 1].start) == 0;
}

/* Gather gap `t`, between tracks `t` and `t + 1`. `base[u]` is the first stacking gap of track `u`. */
static void lane_gap_of(LaneGap * g, size_t t, const LaneEntry * entries, const size_t * first, const size_t * base,
    const GLAY_LaneItem * items, const GLAY_GapSpan * sides, GLAY_GapSpan range, GLAY_Unit gap) {
  bool clamped = false; /* (what saturates here has saturated in the items' own places) */
  g->met_count = g->gutter_count = g->over_count = g->side_count[0] = g->side_count[1] = 0;
  for (int s = 0; s < 2; s++) {
    const size_t u = t + (size_t)s;
    for (size_t k = first[u]; k < first[u + 1]; k++) {
      const GLAY_LaneItem * it = &items[entries[k].item];
      if (k > first[u]) {
        const GLAY_Unit from = glay_unit_sub(it->at, gap, &clamped);
        g->gutters[g->gutter_count++] = (GLAY_GapStretch){from, it->at};
        lane_junction(g, from, it->at, range, base[u] + (k - first[u]) - 1);
      }
      if (it->start <= t && it->end > t + 1) {
        if (!s) {
          /* "from distance before its leading edge to distance after its trailing edge", once it is aligned. */
          g->over[g->over_count++] = (GLAY_GapStretch){it->margin.start, it->margin.end};
          lane_junction(g, glay_unit_sub(it->margin.start, gap, &clamped), it->margin.start, range, GLAY_GAP_NONE);
          lane_junction(g, it->margin.end, glay_unit_add(it->margin.end, gap, &clamped), range, GLAY_GAP_NONE);
        }
      }
      /* An item is beside the gap where its box reaches into the track on that side. */
      if (glay_unit_cmp(it->across.start, sides[s].end) < 0 && glay_unit_cmp(it->across.end, sides[s].start) > 0) {
        g->side[s][g->side_count[s]++] = (GLAY_GapStretch){it->along.start, it->along.end};
      }
    }
  }
  /* The junctions, joined. */
  if (g->met_count) {
    size_t out = 0;
    qsort(g->met, g->met_count, sizeof *g->met, by_junction);
    for (size_t i = 1; i < g->met_count; i++) {
      if (glay_unit_cmp(g->met[i].start, g->met[out].end) <= 0) {
        g->met[out].end = glay_unit_max_of(g->met[out].end, g->met[i].end);
        if (g->met[out].crossing == GLAY_GAP_NONE) {
          g->met[out].crossing = g->met[i].crossing;
        }
        else if (g->met[i].crossing != GLAY_GAP_NONE && g->met[i].crossing != g->met[out].crossing) {
          g->met[out].beside = g->met[i].crossing;
        }
      }
      else {
        g->met[++out] = g->met[i];
      }
    }
    g->met_count = out + 1;
  }
  /* A spanning item whose margin box is nothing or less (a negative margin) has its two junctions in one, with no
     segment for the item to cross: the junction is two, of one place, and the empty segment between them is crossed. */
  for (size_t k = first[t]; k < first[t + 1]; k++) {
    const GLAY_LaneItem * it = &items[entries[k].item];
    if (it->start > t || it->end <= t + 1 || glay_unit_cmp(it->margin.end, it->margin.start) > 0) {
      continue;
    }
    for (size_t i = 0; i < g->met_count; i++) {
      if (glay_unit_cmp(g->met[i].start, it->margin.start) <= 0 && glay_unit_cmp(g->met[i].end, it->margin.start) >= 0) {
        if (!twice(g, i) && !(i && twice(g, i - 1))) {
          memmove(&g->met[i + 1], &g->met[i], (g->met_count - i) * sizeof *g->met);
          g->met_count++;
        }
        break;
      }
    }
  }
  g->gutter_count = joined(g->gutters, g->gutter_count);
  g->over_count = joined(g->over, g->over_count);
  g->side_count[0] = joined(g->side[0], g->side_count[0]);
  g->side_count[1] = joined(g->side[1], g->side_count[1]);
  g->both_count = 0;
  for (size_t i = 0, k = 0; i < g->side_count[0] && k < g->side_count[1];) {
    const GLAY_GapStretch * x = &g->side[0][i], * y = &g->side[1][k];
    const GLAY_Unit from = glay_unit_max_of(x->start, y->start), to = glay_unit_min_of(x->end, y->end);
    if (glay_unit_cmp(from, to) < 0) {
      g->both[g->both_count++] = (GLAY_GapStretch){from, to};
    }
    if (glay_unit_cmp(x->end, y->end) < 0) {
      i++;
    }
    else {
      k++;
    }
  }
  g->both_count = bridged(g->both, joined(g->both, g->both_count), g->gutters, g->gutter_count);
}

/* The runs of gap `g`'s segments, into `runs` where that is given; how many there are. */
static size_t lane_runs(const LaneGap * g, GLAY_GapSpan range, GLAY_GapRun * runs) {
  const size_t segments = g->met_count + 1;
  size_t n = 0, c = 0, b = 0, a = 0;
  unsigned before = 0;
  for (size_t s = 0; s < segments; s++) {
    GLAY_Unit from = s ? g->met[s - 1].end : range.start, to = s < g->met_count ? g->met[s].start : range.end;
    unsigned flags = 0;
    /* An empty segment at an end of the range reads as the one past the junction, so that no rule begins in it. */
    if (glay_unit_cmp(from, to) >= 0 && segments > 1 && !s) {
      from = g->met[0].end;
      to = g->met_count > 1 ? g->met[1].start : range.end;
    }
    if ((s && s < g->met_count && twice(g, s - 1)) || lies(g->over, g->over_count, &c, from, to)) {
      flags = (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER;
    }
    else {
      flags |= lies(g->side[0], g->side_count[0], &b, from, to) ? (unsigned)GLAY_GAP_BEFORE : 0u;
      flags |= lies(g->side[1], g->side_count[1], &a, from, to) ? (unsigned)GLAY_GAP_AFTER : 0u;
      if (glay_unit_cmp(from, to) >= 0 && s) {
        flags = before;
      }
    }
    if (n && before == flags) {
      if (runs) {
        runs[n - 1].end = s + 1;
      }
    }
    else {
      if (runs) {
        runs[n] = (GLAY_GapRun){s + 1, flags};
      }
      n++;
    }
    before = flags;
  }
  return n;
}

/* Whether the first item of track `t` that is here has a gap before it though what it follows is not: that is in an
   earlier part, and there is room for the gap between where this part begins and the item. */
static size_t lane_leads(const GLAY_GapNumbering * numbering, size_t t, const GLAY_LaneItem * item, GLAY_Unit start,
    GLAY_Unit gap) {
  bool clamped = false;
  return numbering->skipped && numbering->skipped[t] && item->leads &&
      glay_unit_cmp(glay_unit_sub(item->at, gap, &clamped), start) >= 0;
}

GLAY_Result glay__gaps_lanes(const GLAY_Allocator * a, const GLAY_GapSpan * gutters, size_t tracks, GLAY_GapSpan extent,
    GLAY_GapSpan range, GLAY_Unit gap, GLAY_GapAxis stacking, bool stacking_back, bool tracks_back, const GLAY_LaneItem * items,
    size_t item_count, const GLAY_GapNumbering * numbering, uint64_t limit,
    GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const int s = stacking, x = 1 - s;
  const size_t grid_gaps = tracks ? tracks - 1 : 0;
  LaneEntry * entries = NULL;
  size_t * first = NULL, * base = NULL, total = 0, within = 0, junctions = 0, runs = 1, stretches = 0, most = 0;
  GLAY_GapSpan sides[2];
  GLAY_GapJunction * met = NULL;
  GLAY_GapStretch * scratch = NULL;
  LaneGap g;
  Record rec;
  GLAY_Result r = GLAY_ERR_OOM;
  *out = NULL;
  memset(&g, 0, sizeof g);
  for (size_t i = 0; i < item_count; i++) {
    total += items[i].end - items[i].start;
    if (total > limit || total > SIZE_MAX / (16 * sizeof *entries)) {
      return gaps_fail(error, GLAY_ERR_LIMIT, "The items of a grid lie beside more gaps than the limit allows", "max_grid_cells");
    }
  }
  if ((total && !(entries = (LaneEntry *)a->malloc_fn(a->ctx, total * sizeof *entries))) ||
      !(first = (size_t *)a->calloc_fn(a->ctx, tracks + 1, sizeof *first)) ||
      !(base = (size_t *)a->calloc_fn(a->ctx, tracks + 1, sizeof *base))) {
    goto oom;
  }
  total = 0;
  for (size_t i = 0; i < item_count; i++) {
    for (uint32_t t = items[i].start; t < items[i].end; t++) {
      entries[total++] = (LaneEntry){t, items[i].at, i};
      first[t + 1]++;
    }
  }
  if (total) {
    qsort(entries, total, sizeof *entries, by_place);
  }
  for (size_t t = 0; t < tracks; t++) {
    const size_t here = first[t + 1];
    first[t + 1] += first[t];
    base[t] = within;
    within += here ? here - 1 + lane_leads(numbering, t, &items[entries[first[t]].item], range.start, gap) : 0;
  }
  /* A gap of the grid axis is beside two tracks, and an item of them gives it at most four junctions. */
  for (size_t t = 0; t < grid_gaps; t++) {
    const size_t n = first[t + 2] - first[t];
    most = n > most ? n : most;
  }
  if (most && (!(met = (GLAY_GapJunction *)a->malloc_fn(a->ctx, most * 4 * sizeof *met)) ||
                  !(scratch = (GLAY_GapStretch *)a->malloc_fn(a->ctx, most * 8 * sizeof *scratch)))) {
    goto oom;
  }
  g.met = met;
  g.gutters = scratch;
  g.over = scratch + most;
  g.side[0] = scratch + 2 * most;
  g.side[1] = scratch + 3 * most;
  g.both = scratch + 4 * most;
  /* Counted, and then written. */
  for (int pass = 0; pass < 2; pass++) {
    size_t m = 0, n = 1, k = 0;
    if (pass && (r = record_make(a, GLAY_GAPS_LANES, s == GLAY_GAP_COLUMN ? within : grid_gaps,
                     s == GLAY_GAP_COLUMN ? grid_gaps : within, junctions, runs, stretches, &rec, error)) != GLAY_OK) {
      goto done;
    }
    for (size_t t = 0; t < grid_gaps; t++) {
      sides[0] = (GLAY_GapSpan){t ? gutters[t - 1].end : extent.start, gutters[t].start};
      sides[1] = (GLAY_GapSpan){gutters[t].end, t + 1 < grid_gaps ? gutters[t + 1].start : extent.end};
      lane_gap_of(&g, t, entries, first, base, items, sides, range, gap);
      if (!pass) {
        junctions += g.met_count;
        runs += lane_runs(&g, range, NULL);
        stretches += g.both_count;
        continue;
      }
      GLAY_Gap * to = &rec.gaps[x][t];
      set_gap(to, x, gutters[t], range);
      const size_t all = numbering->all ? numbering->all : grid_gaps;
      to->number = tracks_back ? all - 1 - numbering->before - t : numbering->before + t;
      to->junctions = rec.junctions + m;
      to->junction_count = g.met_count;
      for (size_t i = 0; i < g.met_count; i++) {
        rec.junctions[m++] = g.met[i];
      }
      to->runs = rec.runs + n;
      to->run_count = lane_runs(&g, range, rec.runs + n);
      n += to->run_count;
      to->both = rec.stretches + k;
      to->both_count = g.both_count;
      for (size_t i = 0; i < g.both_count; i++) {
        rec.stretches[k++] = g.both[i];
      }
    }
  }
  rec.runs[0] = (GLAY_GapRun){1, (unsigned)GLAY_GAP_BEFORE | GLAY_GAP_AFTER}; /* every stacking gap's */
  rec.out->stacking = stacking;
  for (size_t t = 0; t < tracks; t++) {
    const GLAY_GapSpan along = {t ? gutters[t - 1].end : extent.start, t < grid_gaps ? gutters[t].start : extent.end};
    const size_t here = first[t + 1] - first[t];
    const size_t lead = here ? lane_leads(numbering, t, &items[entries[first[t]].item], range.start, gap) : 0;
    for (size_t k = 1 - lead; k < here; k++) {
      GLAY_Gap * to = &rec.gaps[s][base[t] + k - 1 + lead];
      const GLAY_Unit at = entries[first[t] + k].at;
      bool clamped = false;
      set_gap(to, s, (GLAY_GapSpan){glay_unit_sub(at, gap, &clamped), at}, along);
      const size_t items_in = numbering->whole ? numbering->whole[t] : here;
      const size_t at_gap = (numbering->skipped ? numbering->skipped[t] : 0) + k - 1;
      to->number = stacking_back ? items_in - 2 - at_gap : at_gap;
      to->among = items_in - 1;
      to->runs = rec.runs;
      /* In a part, one that is not wholly in it (negative margins put an item at its edge) keeps its number and is not
         drawn. */
      to->run_count = numbering->skipped &&
                  (glay_unit_cmp(glay_unit_sub(at, gap, &clamped), range.start) < 0 || glay_unit_cmp(at, range.end) > 0)
          ? 0
          : 1;
      if (t) {
        to->before = (GLAY_GapJunction){gutters[t - 1].start, along.start, t - 1, GLAY_GAP_NONE};
      }
      if (t < grid_gaps) {
        to->after = (GLAY_GapJunction){along.end, gutters[t].end, t, GLAY_GAP_NONE};
      }
    }
  }
  if (numbering->all) {
    rec.out->total[x] = numbering->all; /* (as the grid's: those that a break took are counted) */
  }
  *out = rec.out;
  r = GLAY_OK;
  goto done;
oom:
  gaps_fail(error, r, "Out of memory recording a container's gaps", NULL);
done:
  a->free_fn(a->ctx, entries);
  a->free_fn(a->ctx, first);
  a->free_fn(a->ctx, base);
  a->free_fn(a->ctx, met);
  a->free_fn(a->ctx, scratch);
  return r;
}

/* ---- columns ---- */

/* How many of `rows` from the first on have their columns in the same places, what spans them between two of those among them. `*after`: with what
   follows them and is of none. */
static size_t rows_alike(const GLAY_ColumnRow * rows, size_t count, size_t * after) {
  const GLAY_ColumnRow * of = rows->spanner ? NULL : rows;
  size_t n = 1, i = 1;
  for (; i < count; i++) {
    if (!rows[i].spanner) {
      if (of && (rows[i].lead != of->lead || rows[i].between != of->between)) {
        break;
      }
      of = &rows[i];
      n = i + 1;
    }
    else if (rows[i].under) {
      n = i + 1; /* (the gaps go on to the row gap above it) */
    }
  }
  *after = i;
  return n;
}

/* Where row `i` of `n` is: what spans the columns takes all that is between the two rows, or row gaps, that it is between. */
static GLAY_GapSpan row_along(const GLAY_ColumnRow * rows, size_t n, size_t i) {
  GLAY_GapSpan s = rows[i].along;
  if (rows[i].spanner) {
    s.start = rows[i].under ? rows[i].gap.end : i ? rows[i - 1].along.end : s.start;
    s.end = i + 1 == n ? s.end : rows[i + 1].under ? rows[i + 1].gap.start : rows[i + 1].along.start;
  }
  return s;
}

static unsigned beside(const GLAY_ColumnRow * row, size_t k) {
  return row->spanner ? (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER
                      : (k < row->columns ? (unsigned)GLAY_GAP_BEFORE : 0u) | (k + 1 < row->columns ? (unsigned)GLAY_GAP_AFTER : 0u);
}

/* Whether something else than beside the gap before it is beside gap `k`, in one of the rows. */
static bool differs(const GLAY_ColumnRow * rows, size_t n, size_t k) {
  for (size_t i = 0; k && i < n; i++) {
    if (!rows[i].spanner && (rows[i].columns == k || rows[i].columns == k + 1)) {
      return true;
    }
  }
  return !k;
}

/* What is beside a row gap, a column at a time: `inner` + 1 of them, those above it and those below. */
static GLAY_GapRun * row_runs(const GLAY_ColumnRow * above, const GLAY_ColumnRow * below, size_t inner, GLAY_GapRun * run) {
  const size_t most = inner + 1, a = above->spanner || above->columns > most ? most : above->columns,
               b = below->spanner || below->columns > most ? most : below->columns, both = a < b ? a : b, one = a < b ? b : a;
  if (both) {
    *run++ = (GLAY_GapRun){both, (unsigned)GLAY_GAP_BEFORE | GLAY_GAP_AFTER};
  }
  if (one > both) {
    *run++ = (GLAY_GapRun){one, a > b ? GLAY_GAP_BEFORE : GLAY_GAP_AFTER};
  }
  return run;
}

GLAY_Result glay__gaps_columns(const GLAY_Allocator * a, const GLAY_ColumnRow * rows, size_t row_count, size_t count, GLAY_GapSpan across,
    size_t row_total, GLAY_ColumnGapFn where, const void * ctx, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const size_t inner = count ? count - 1 : 0;
  Record rec;
  GLAY_Result r;
  size_t gaps = 0, junctions = 0, most = inner, at = 0, under = 0, first = 0;
  uint64_t runs = 0, work = 0;
  *out = NULL;
  while (first < row_count && rows[first].spanner && !(first + 1 < row_count && rows[first + 1].under)) {
    first++; /* (nothing is between two columns before the first row of them) */
  }
  for (size_t i = first, n, all; i < row_count; i += all) {
    size_t widest = 0;
    n = rows_alike(rows + i, row_count - i, &all);
    for (size_t k = i; k < i + n; k++) {
      const size_t over = !rows[k].spanner && rows[k].columns > inner + 1 ? rows[k].columns - 1 - inner : 0;
      widest = !rows[k].spanner && rows[k].columns > widest ? rows[k].columns : widest;
      gaps += over;
      runs += over ? 1 : 0;
      most = inner + over > most ? inner + over : most;
      if (k > i && rows[k].under) {
        under++;
        runs += 2;
        junctions += under == 1 ? inner : 0;
      }
    }
    gaps += inner;
    junctions += n - 1;
    /* Past the widest row nothing is beside any gap, and they share what is said of the first. */
    work += (uint64_t)(widest < inner ? widest + 1 : inner) * n;
    if (work > limit || gaps > limit) {
      return gaps_fail(error, GLAY_ERR_LIMIT, "The gaps between columns change more often than the limit allows", "max_grid_cells");
    }
    for (size_t k = 0; k < inner && k <= widest; k++) {
      runs += differs(rows + i, n, k) ? n : 0;
    }
  }
  if ((r = record_make(a, GLAY_GAPS_MULTICOL, gaps, under, junctions, (size_t)runs, 0, &rec, error)) != GLAY_OK) {
    return r;
  }
  GLAY_GapJunction * met = rec.junctions, * crossed = NULL;
  GLAY_GapRun * run = rec.runs;
  under = 0;
  for (size_t i = first, n, all; i < row_count; i += all) {
    const GLAY_ColumnRow * row = rows + i;
    const GLAY_GapRun * shared = NULL;
    size_t shared_count = 0;
    n = rows_alike(row, row_count - i, &all);
    const GLAY_GapJunction * mine = met;
    const GLAY_ColumnRow * placed = row;
    const size_t base = at;
    for (size_t k = 1; placed->spanner && k < n; k++) {
      placed = &row[k];
    }
    for (size_t k = 0; k + 1 < n; k++) {
      const GLAY_GapSpan here = row_along(row, n, k), next = row_along(row, n, k + 1);
      *met++ = (GLAY_GapJunction){here.end, next.start, GLAY_GAP_NONE, GLAY_GAP_NONE};
      if (row[k + 1].under) {
        GLAY_Gap * g = &rec.gaps[1][under];
        met[-1] = (GLAY_GapJunction){row[k + 1].gap.start, row[k + 1].gap.end, under++, GLAY_GAP_NONE};
        set_gap(g, GLAY_GAP_ROW, row[k + 1].gap, across);
        g->number = row[k + 1].number;
        g->runs = run;
        run = row_runs(&row[k], &row[k + 1], inner, run);
        g->run_count = (size_t)(run - g->runs);
        g->junction_count = inner; /* (all rows that wrap are alike: these are the gaps of every one of them) */
      }
    }
    for (size_t k = 0; k < inner; k++) {
      GLAY_Gap * g = &rec.gaps[0][at++];
      set_gap(g, GLAY_GAP_COLUMN, where(ctx, placed, k), (GLAY_GapSpan){row_along(row, n, 0).start, row_along(row, n, n - 1).end});
      g->number = k;
      g->junctions = n > 1 ? mine : NULL;
      g->junction_count = n - 1;
      if (!shared || differs(row, n, k)) {
        shared = run;
        for (size_t t = 0; t < n; t++) {
          *run++ = (GLAY_GapRun){t + 1, beside(&row[t], k)};
        }
        shared_count = (size_t)(run - shared);
      }
      g->runs = shared;
      g->run_count = shared_count;
    }
    if (under && !crossed) {
      crossed = met;
      for (size_t k = 0; k < inner; k++) {
        const GLAY_LogicalRect * rect = &rec.gaps[0][base + k].rect;
        bool clamped = false;
        *met++ = (GLAY_GapJunction){rect->offset.inline_offset, glay_unit_add(rect->offset.inline_offset, rect->size.inline_size, &clamped), base + k, GLAY_GAP_NONE};
      }
      for (size_t k = 0; k < rec.out->count[1]; k++) {
        rec.gaps[1][k].junctions = inner ? crossed : NULL;
      }
    }
    for (size_t t = 0; t < n; t++) {
      const GLAY_GapRun * both = run;
      if (row[t].spanner) {
        continue;
      }
      if (row[t].columns > inner + 1) {
        *run++ = (GLAY_GapRun){1, GLAY_GAP_BEFORE | GLAY_GAP_AFTER};
      }
      for (size_t k = inner; k + 1 < row[t].columns; k++) {
        GLAY_Gap * g = &rec.gaps[0][at++];
        set_gap(g, GLAY_GAP_COLUMN, where(ctx, &row[t], k), row[t].along);
        g->number = k;
        g->runs = both;
        g->run_count = 1;
      }
    }
  }
  rec.out->total[0] = most;
  rec.out->total[1] = row_total;
  *out = rec.out;
  return GLAY_OK;
}

/* ---- flex ---- */

static int by_start(const void * a, const void * b) {
  const GLAY_GapSpan * x = (const GLAY_GapSpan *)a, * y = (const GLAY_GapSpan *)b;
  const int32_t p = glay_unit_to_raw(x->start), q = glay_unit_to_raw(y->start);
  return p < q ? -1 : p > q;
}

GLAY_Result glay__gaps_flex(const GLAY_Allocator * a, const GLAY_GapLine * lines, size_t line_count,
    const GLAY_GapSpan * gaps, GLAY_GapSpan main, bool column, bool reversed, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  /* The gaps between items are column gaps where the main axis is the inline axis. */
  const int item = column ? GLAY_GAP_ROW : GLAY_GAP_COLUMN, line = 1 - item;
  const size_t item_gaps = line_count ? lines[line_count - 1].first + lines[line_count - 1].count : 0;
  const size_t line_gaps = line_count ? line_count - 1 : 0;
  GLAY_Result r;
  Record rec;
  GLAY_GapSpan * met = NULL;
  size_t n = 0;
  *out = NULL;
  if (item_gaps > SIZE_MAX / (4 * sizeof(GLAY_Gap)) || line_gaps > SIZE_MAX / (4 * sizeof(GLAY_Gap))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  /* A line's gaps are met by the gap before the line and by the one after it. */
  if (line_gaps && item_gaps && !(met = (GLAY_GapSpan *)a->malloc_fn(a->ctx, item_gaps * sizeof *met))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  if ((r = record_make(a, GLAY_GAPS_FLEX, item == 0 ? item_gaps : line_gaps, item == 0 ? line_gaps : item_gaps,
           line_gaps ? 2 * item_gaps : 0, item_gaps + line_gaps, 0, &rec, error)) != GLAY_OK) {
    a->free_fn(a->ctx, met);
    return r;
  }
  for (size_t i = 0; i < item_gaps + line_gaps; i++) {
    rec.runs[i].end = 1;
  }
  for (size_t l = 0; l < line_gaps; l++) {
    const GLAY_GapLine * low = &lines[reversed ? l + 1 : l], * high = &lines[reversed ? l : l + 1];
    GLAY_Gap * g = &rec.gaps[line][l];
    GLAY_GapJunction * first = &rec.junctions[n];
    size_t m = 0, made = 0;
    set_gap(g, line, (GLAY_GapSpan){low->cross.end, high->cross.start}, main);
    g->number = lines[l].line;
    for (int side = 0; side < 2; side++) {
      const GLAY_GapLine * ln = side ? high : low;
      for (size_t i = 0; i < ln->count; i++) {
        met[m++] = gaps[ln->first + i];
      }
    }
    if (m) {
      qsort(met, m, sizeof *met, by_start); /* (a negative margin can put a later gap before an earlier one) */
    }
    for (size_t i = 0; i < m; i++) {
      const GLAY_Unit s = glay_unit_max_of(met[i].start, main.start), e = glay_unit_min_of(met[i].end, main.end);
      if (glay_unit_to_raw(s) > glay_unit_to_raw(e)) {
        continue; /* outside the content box, where no line gap reaches */
      }
      if (made && glay_unit_to_raw(s) <= glay_unit_to_raw(first[made - 1].end)) {
        first[made - 1].end = glay_unit_max_of(first[made - 1].end, e);
      }
      else {
        first[made++] = (GLAY_GapJunction){s, e, GLAY_GAP_NONE, GLAY_GAP_NONE};
      }
    }
    g->junctions = first;
    g->junction_count = made;
    g->runs = &rec.runs[item_gaps + l];
    g->run_count = 1;
    rec.runs[item_gaps + l].end = made + 1;
    n += made;
  }
  for (size_t l = 0; l < line_count; l++) {
    /* The line gaps that touch it, by where they are. */
    const size_t lower = reversed ? l : l - 1, upper = reversed ? l - 1 : l; /* (l - 1 at 0 is past every gap) */
    for (size_t i = 0; i < lines[l].count; i++) {
      const size_t at = lines[l].first + i;
      GLAY_Gap * g = &rec.gaps[item][at];
      set_gap(g, item, gaps[at], lines[l].cross);
      g->number = lines[l].number + i;
      g->runs = &rec.runs[at];
      g->run_count = 1;
      if (lower < line_gaps) {
        g->before.start = lines[reversed ? l + 1 : l - 1].cross.end;
        g->before.crossing = lower;
      }
      if (upper < line_gaps) {
        g->after.end = lines[reversed ? l - 1 : l + 1].cross.start;
        g->after.crossing = upper;
      }
    }
  }
  a->free_fn(a->ctx, met);
  *out = rec.out;
  return GLAY_OK;
}
