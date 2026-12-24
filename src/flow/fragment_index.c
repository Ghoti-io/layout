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
 * @file fragment_index.c
 *
 * The fragments of each divided box (fragment_index.h).
 *
 * The tree, or that of each page in turn, is walked twice, each time in its own order, which is that of the fragmentainers. The first walk finds the boxes with a
 * fragment that is continued, repeated or not the last; the second lists every fragment of those. So a layout that divided nothing costs
 * a walk and no memory.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/unit.h>

#include "flow_internal.h"

#include <stdint.h>
#include <string.h>

#define NONE SIZE_MAX

typedef struct Slot {
  const void * key;
  size_t value;
} Slot;

/* A map from addresses, half empty at the least; its capacity is a power of two. */
typedef struct Map {
  Slot * slots;
  size_t count, cap;
} Map;

typedef struct Of {
  const GLAY_Box * box;
  size_t first, count; /* its places */
} Of;

struct GLAY_FragmentIndex {
  const GLAY_Allocator * a;
  GLAY_Fragment ** roots; /* held: the layout's, or those of the pages of a document */
  size_t root_count;
  Map box_map;          /* GLAY_Box -> Of */
  Map fragment_map;     /* GLAY_Fragment -> GLAY_FragmentIndexEntry; the first of those that are the same fragment */
  Of * boxes;
  size_t box_count, box_cap;
  GLAY_FragmentIndexEntry * places; /* those of a box together, in order */
  size_t place_count;
};

/* A fragment to visit, and what is around it. */
typedef struct Visit {
  const GLAY_Fragment * f;
  const GLAY_Fragment * fragmentainer;
  size_t copy;   /* the repeated place it is in, as GLAY_PaintItem::copy; 0 for none */
  bool repeated; /* the fragment around it is a repeated one */
} Visit;

/* A place as it is found, before those of one box are put together. */
typedef struct Found {
  const GLAY_Fragment * f;
  const GLAY_Fragment * fragmentainer;
  size_t of, copy;
} Found;

typedef struct Walk {
  const GLAY_Allocator * a;
  Visit * todo;
  size_t todo_count, todo_cap;
  Found * found;
  size_t found_count, found_cap;
  size_t copies;
} Walk;

static size_t slot_of(const Slot * slots, size_t cap, const void * key) {
  uint64_t x = (uint64_t)(uintptr_t)key;
  x ^= x >> 33;
  x *= UINT64_C(0xff51afd7ed558ccd);
  x ^= x >> 29;
  size_t at = (size_t)x & (cap - 1);
  while (slots[at].key && slots[at].key != key) {
    at = (at + 1) & (cap - 1);
  }
  return at;
}

static size_t map_get(const Map * m, const void * key) {
  if (!m->cap) {
    return NONE;
  }
  const Slot * s = &m->slots[slot_of(m->slots, m->cap, key)];
  return s->key ? s->value : NONE;
}

/* `key`, which is not in the map, as `value`. */
static bool map_put(const GLAY_Allocator * a, Map * m, const void * key, size_t value) {
  if (m->count >= m->cap / 2) {
    const size_t cap = m->cap ? m->cap * 2 : 32;
    Slot * slots = cap > m->cap ? (Slot *)a->calloc_fn(a->ctx, cap, sizeof *slots) : NULL;
    if (!slots) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].key) {
        slots[slot_of(slots, cap, m->slots[i].key)] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = slots;
    m->cap = cap;
  }
  Slot * s = &m->slots[slot_of(m->slots, m->cap, key)];
  s->key = key;
  s->value = value;
  m->count++;
  return true;
}

/* `*array`, of `*cap` items of `size` bytes with `count` in use, with room for `more`. */
static bool room_for(const GLAY_Allocator * a, void * array, size_t count, size_t more, size_t * cap, size_t size) {
  void * was;
  void * now;
  size_t c = *cap ? *cap : 16;
  if (more <= *cap - count) {
    return true;
  }
  if (more > SIZE_MAX / 2 / size - count) {
    return false;
  }
  while (c - count < more) {
    c *= 2;
  }
  memcpy(&was, array, sizeof was);
  now = a->realloc_fn(a->ctx, was, c * size);
  if (!now) {
    return false;
  }
  memcpy(array, &now, sizeof now);
  *cap = c;
  return true;
}

/* Whether a fragment says that its box has others: one says so of an only one too, where what is after it was not laid out. */
static bool noted(const GLAY_Fragment * f) {
  return glay_fragment_box(f) && glay_fragment_part(f) != GLAY_FRAGMENT_AHEAD && (glay_fragment_part(f) != GLAY_FRAGMENT_FIRST || glay_fragment_break_token(f));
}

/* Take the next fragment off the list, and put its children that are shown on it, the first of them on top. */
static bool next(Walk * w, Visit * out) {
  const Visit at = w->todo[--w->todo_count];
  const GLAY_Box * box = glay_fragment_box(at.f);
  const size_t n = glay_fragment_child_count(at.f);
  Visit in = at;
  in.repeated = glay_fragment_part(at.f) == GLAY_FRAGMENT_REPEATED;
  if (in.repeated && !at.repeated) { /* (a repeated group's rows are repeated too, and are of its place) */
    in.copy = ++w->copies;
  }
  *out = in;
  out->fragmentainer = at.fragmentainer;
  if (box && (glay_box_pseudo(box) == GLAY_PSEUDO_PAGE || glay__multicol_around(glay__mutable(box)) != box)) {
    in.fragmentainer = at.f;
  }
  if (!room_for(w->a, &w->todo, w->todo_count, n, &w->todo_cap, sizeof *w->todo)) {
    return false;
  }
  for (size_t i = n; i-- > 0;) {
    if (!glay_fragment_child_suppressed(at.f, i)) {
      in.f = glay_fragment_child(at.f, i);
      w->todo[w->todo_count++] = in;
    }
  }
  return true;
}

/* All the roots, the first of them on top. */
static bool begin(Walk * w, const GLAY_FragmentIndex * x) {
  const size_t n = x->root_count;
  w->copies = 0;
  if (!room_for(w->a, &w->todo, 0, n, &w->todo_cap, sizeof *w->todo)) {
    return false;
  }
  memset(w->todo, 0, n * sizeof *w->todo);
  for (size_t i = 0; i < n; i++) {
    w->todo[i].f = x->roots[n - 1 - i];
  }
  w->todo_count = n;
  return true;
}

static bool find_boxes(GLAY_FragmentIndex * x, Walk * w) {
  Visit v;
  if (!begin(w, x)) {
    return false;
  }
  while (w->todo_count) {
    if (!next(w, &v)) {
      return false;
    }
    const GLAY_Box * box = glay_fragment_box(v.f);
    if (!noted(v.f) || map_get(&x->box_map, box) != NONE) {
      continue;
    }
    if (!room_for(x->a, &x->boxes, x->box_count, 1, &x->box_cap, sizeof *x->boxes) || !map_put(x->a, &x->box_map, box, x->box_count)) {
      return false;
    }
    Of * of = &x->boxes[x->box_count++];
    memset(of, 0, sizeof *of);
    of->box = box;
  }
  return true;
}

static bool find_fragments(GLAY_FragmentIndex * x, Walk * w) {
  Visit v;
  if (!begin(w, x)) {
    return false;
  }
  while (w->todo_count) {
    if (!next(w, &v)) {
      return false;
    }
    const GLAY_Box * box = glay_fragment_box(v.f);
    const size_t of = box && glay_fragment_part(v.f) != GLAY_FRAGMENT_AHEAD ? map_get(&x->box_map, box) : NONE;
    if (of == NONE) {
      continue;
    }
    if (!room_for(w->a, &w->found, w->found_count, 1, &w->found_cap, sizeof *w->found)) {
      return false;
    }
    Found * found = &w->found[w->found_count++];
    memset(found, 0, sizeof *found);
    found->f = v.f;
    found->fragmentainer = v.fragmentainer;
    found->of = of;
    found->copy = v.copy;
    x->boxes[of].count++;
  }
  return true;
}

/* What is known of the `n` places at `p`, which are one box's: the box itself, or one copy of it. */
static void put_together(GLAY_FragmentIndexEntry * p, size_t n) {
  GLAY_Unit whole = glay_unit_zero();
  size_t count = 0;
  bool ended = false;
  for (size_t i = 0; i < n; i++) {
    const GLAY_BreakToken * t = glay_fragment_break_token(p[i].fragment);
    p[i].past = ended;
    p[i].index = count;
    p[i].before = whole;
    if (!ended) {
      count++;
      whole = glay_unit_add(whole, glay_fragment_size(p[i].fragment).block_size, NULL);
    }
    p[i].start_broken = p[i].index > 0 || ended || glay_fragment_part(p[i].fragment) == GLAY_FRAGMENT_CONTINUED;
    ended = ended || (t && glay_break_token_ended(t));
    p[i].end_broken = p[i].past || (t && !ended);
  }
  for (size_t i = 0; i < n; i++) {
    p[i].count = count;
    p[i].whole = whole;
    p[i].end_broken = p[i].end_broken || p[i].index + 1 < count;
  }
}

/* Put what was found in the order of the boxes. */
static bool sort_out(GLAY_FragmentIndex * x, const Walk * w) {
  if (!w->found_count) {
    return true;
  }
  x->places = (GLAY_FragmentIndexEntry *)x->a->calloc_fn(x->a->ctx, w->found_count, sizeof *x->places);
  if (!x->places) {
    return false;
  }
  x->place_count = w->found_count;
  for (size_t i = 0, first = 0; i < x->box_count; i++) {
    x->boxes[i].first = first;
    first += x->boxes[i].count;
    x->boxes[i].count = 0;
  }
  bool ok = true;
  for (size_t i = 0; ok && i < w->found_count; i++) {
    const Found * found = &w->found[i];
    Of * of = &x->boxes[found->of];
    const size_t at = of->first + of->count++;
    GLAY_FragmentIndexEntry * p = &x->places[at];
    p->fragment = found->f;
    p->box = of->box;
    p->fragmentainer = found->fragmentainer;
    p->copy = found->copy;
    /* (The cells of a repeated row, and all that is in them, may be the very fragments of the first one.) */
    ok = map_get(&x->fragment_map, found->f) != NONE || map_put(x->a, &x->fragment_map, found->f, at);
  }
  for (size_t i = 0; ok && i < x->box_count; i++) {
    const Of * of = &x->boxes[i];
    for (size_t from = of->first, to; from < of->first + of->count; from = to) {
      for (to = from + 1; to < of->first + of->count && x->places[to].copy == x->places[from].copy; to++) {
      }
      put_together(&x->places[from], to - from);
    }
  }
  return ok;
}

GLAY_Result glay_fragment_index_create(const GLAY_Allocator * allocator, const GLAY_LayoutResult * result, GLAY_FragmentIndex ** out,
    GLAY_Error * error) {
  return glay_fragment_index_create_pages(allocator, &result, 1, out, error);
}

GLAY_Result glay_fragment_index_create_pages(const GLAY_Allocator * allocator, const GLAY_LayoutResult * const * results, size_t count,
    GLAY_FragmentIndex ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  GLAY_FragmentIndex * x;
  Walk w;
  bool ok;
  if (out) {
    *out = NULL;
  }
  bool given = results && count > 0;
  for (size_t i = 0; given && i < count; i++) {
    given = results[i] != NULL;
  }
  if (!out || !given) {
    glay__error_set(error, GLAY_ERR_INVALID, "A fragment index needs a layout and a place for the index", out ? "result" : "out");
    return GLAY_ERR_INVALID;
  }
  memset(&w, 0, sizeof w);
  w.a = a;
  x = (GLAY_FragmentIndex *)a->calloc_fn(a->ctx, 1, sizeof *x);
  if (x) {
    x->a = a;
    x->roots = (GLAY_Fragment **)a->calloc_fn(a->ctx, count, sizeof *x->roots);
    for (size_t i = 0; x->roots && i < count; i++) {
      x->roots[x->root_count++] = glay_fragment_ref((GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(results[i])));
    }
  }
  ok = x && x->roots && find_boxes(x, &w) && (!x->box_count || find_fragments(x, &w)) && sort_out(x, &w);
  a->free_fn(a->ctx, w.todo);
  a->free_fn(a->ctx, w.found);
  if (!ok) {
    glay_fragment_index_destroy(x);
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory listing the fragments of the divided boxes", NULL);
    return GLAY_ERR_OOM;
  }
  *out = x;
  return GLAY_OK;
}

void glay_fragment_index_destroy(GLAY_FragmentIndex * index) {
  if (index) {
    const GLAY_Allocator * a = index->a;
    for (size_t i = 0; i < index->root_count; i++) {
      glay_fragment_unref(index->roots[i]);
    }
    a->free_fn(a->ctx, index->roots);
    a->free_fn(a->ctx, index->box_map.slots);
    a->free_fn(a->ctx, index->fragment_map.slots);
    a->free_fn(a->ctx, index->boxes);
    a->free_fn(a->ctx, index->places);
    a->free_fn(a->ctx, index);
  }
}

bool glay_fragment_index_find(const GLAY_FragmentIndex * index, const GLAY_Fragment * fragment, GLAY_FragmentIndexEntry * out) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!index || !fragment || !out || !glay_fragment_box(fragment)) {
    return false;
  }
  const size_t at = map_get(&index->fragment_map, fragment);
  if (at != NONE) {
    *out = index->places[at];
    return true;
  }
  out->fragment = fragment;
  out->box = glay_fragment_box(fragment);
  out->count = 1;
  out->whole = glay_fragment_size(fragment).block_size;
  return true;
}

size_t glay_fragment_index_count(const GLAY_FragmentIndex * index, const GLAY_Box * box) {
  const size_t at = index && box ? map_get(&index->box_map, box) : NONE;
  return at == NONE ? 0 : index->boxes[at].count;
}

const GLAY_FragmentIndexEntry * glay_fragment_index_at(const GLAY_FragmentIndex * index, const GLAY_Box * box, size_t at) {
  const size_t of = index && box ? map_get(&index->box_map, box) : NONE;
  return of == NONE || at >= index->boxes[of].count ? NULL : &index->places[index->boxes[of].first + at];
}
