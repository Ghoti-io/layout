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

#include "../core/box_table.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/unit.h>

#include "flow_internal.h"
#include "page_ledger.h"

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
  bool in_cut;   /* the fragment around it is a table row with a break */
} Visit;

/* A place as it is found, before those of one box are put together. */
typedef struct Found {
  const GLAY_Fragment * f;
  const GLAY_Fragment * fragmentainer;
  size_t of, copy;
  GLAY_Unit block;   /* the fragment's block size */
  uint8_t token;     /* TOKEN_* */
  bool continued;    /* its part is GLAY_FRAGMENT_CONTINUED */
} Found;

/* What a fragment's break token says. */
enum { TOKEN_NONE, TOKEN_GOES_ON, TOKEN_ENDED };

static uint8_t token_of(const GLAY_Fragment * f) {
  const GLAY_BreakToken * t = glay_fragment_break_token(f);
  return !t ? TOKEN_NONE : glay_break_token_ended(t) ? TOKEN_ENDED : TOKEN_GOES_ON;
}

static void found_facts(Found * found, const GLAY_Fragment * f) {
  found->block = glay_fragment_size(f).block_size;
  found->token = token_of(f);
  found->continued = glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED;
}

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
  in.in_cut = box && glay__box_table(box)->part == GLAY_TABLE_BOX_ROW && glay_fragment_break_token(at.f);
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
    found_facts(found, v.f);
    x->boxes[of].count++;
  }
  return true;
}

/* What is known of the `n` places at `p`, which are one box's: the box itself, or one copy of it. `facts` are those of their fragments. */
static void put_together(GLAY_FragmentIndexEntry * p, const Found * const * facts, size_t n) {
  GLAY_Unit whole = glay_unit_zero();
  size_t count = 0;
  bool ended = false;
  for (size_t i = 0; i < n; i++) {
    const uint8_t t = facts[i]->token;
    p[i].past = ended;
    p[i].index = count;
    p[i].before = whole;
    if (!ended) {
      count++;
      whole = glay_unit_add(whole, facts[i]->block, NULL);
    }
    p[i].start_broken = p[i].index > 0 || ended || facts[i]->continued;
    ended = ended || t == TOKEN_ENDED;
    p[i].end_broken = p[i].past || (t != TOKEN_NONE && !ended);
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
  const Found ** facts = (const Found **)x->a->calloc_fn(x->a->ctx, w->found_count, sizeof *facts);
  if (!facts) {
    return false;
  }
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
    facts[at] = found;
    /* (The cells of a repeated row, and all that is in them, may be the very fragments of the first one.) */
    ok = !found->f || map_get(&x->fragment_map, found->f) != NONE || map_put(x->a, &x->fragment_map, found->f, at);
  }
  for (size_t i = 0; ok && i < x->box_count; i++) {
    const Of * of = &x->boxes[i];
    for (size_t from = of->first, to; from < of->first + of->count; from = to) {
      for (to = from + 1; to < of->first + of->count && x->places[to].copy == x->places[from].copy; to++) {
      }
      put_together(&x->places[from], &facts[from], to - from);
    }
  }
  x->a->free_fn(x->a->ctx, facts);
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

/* ---- the pages of a document that are not all at hand ---- */

/* One fragment of a recorded page, in the order of the walk. */
typedef struct Rec {
  const void * node; /* its box's (glay_box_node()), which a later pass has too */
  GLAY_Fragment * edge; /* held: the copy of it, where it may be the first or the last of its box; NULL */
  size_t group;      /* which box of the ledger's it is of; NONE for no box */
  size_t copy;       /* as Found::copy */
  uint64_t shape;    /* its children's number and places */
  GLAY_Unit inline_size, block_size;
  GLAY_Pseudo pseudo;
  uint8_t part, token;
} Rec;

typedef struct Page {
  Rec * recs;
  size_t count;
  size_t copy_base, copies; /* the repeated places before it, and its own */
  size_t * parts;           /* the groups that are parts of a table with a fragment in its area */
  size_t part_count, part_cap;
  size_t * lenders;
  GLAY_LedgerPage info;
  GLAY_PageSheet sheet;
} Page;

struct GLAY_PageLedger {
  const GLAY_Allocator * a;
  Page * pages;
  size_t count, cap;
  Map boxes;     /* GLAY_Box -> group, of the pass that records */
  bool * noted;  /* by group: one of its fragments says that the box has others */
  size_t group_count, group_cap;
  size_t copies;
};

static uint64_t mix(uint64_t sum, const GLAY_Unit * u) {
  const uint8_t * b = (const uint8_t *)u;
  for (size_t i = 0; i < sizeof *u; i++) {
    sum = (sum ^ b[i]) * UINT64_C(1099511628211);
  }
  return sum;
}

/* What tells a fragment from another, apart from its box's group. */
static Rec rec_of(const GLAY_Fragment * f, size_t copy) {
  const GLAY_Box * box = glay_fragment_box(f);
  const GLAY_LogicalSize size = glay_fragment_size(f);
  const size_t n = glay_fragment_child_count(f);
  Rec r;
  memset(&r, 0, sizeof r);
  r.node = box ? glay_box_node(box) : NULL;
  r.pseudo = box ? glay_box_pseudo(box) : GLAY_PSEUDO_NONE;
  r.group = NONE;
  r.copy = copy;
  r.shape = (UINT64_C(14695981039346656037) ^ n) * UINT64_C(1099511628211);
  for (size_t i = 0; i < n; i++) {
    const GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
    r.shape = mix(mix(r.shape, &at.inline_offset), &at.block_offset);
  }
  r.inline_size = size.inline_size;
  r.block_size = size.block_size;
  r.part = (uint8_t)glay_fragment_part(f);
  r.token = token_of(f);
  return r;
}

static bool same_rec(const Rec * a, const Rec * b) {
  return a->node == b->node && a->pseudo == b->pseudo && a->copy == b->copy && a->shape == b->shape &&
      !glay_unit_cmp(a->inline_size, b->inline_size) && !glay_unit_cmp(a->block_size, b->block_size) && a->part == b->part &&
      a->token == b->token;
}

/* Whether the first fragment of `box` may be whole, with no break, though more of the box follows it: a table's columns, which have no
   content to break, and its header and footer groups with all in them, which pages may repeat. So may a cell of a row with a break, whose
   content is done though the cell goes on with its row. */
static bool may_not_say(const GLAY_Box * box) {
  for (; box; box = glay_box_parent(box)) {
    const GLAY_TableBoxPart part = glay__box_table(box)->part;
    if (part == GLAY_TABLE_BOX_HEADER_GROUP || part == GLAY_TABLE_BOX_FOOTER_GROUP || part == GLAY_TABLE_BOX_COLUMN_GROUP ||
        part == GLAY_TABLE_BOX_COLUMN) {
      return true;
    }
  }
  return false;
}

/* The walk of one page's fragments, its repeated places numbered from `base` + 1. */
static bool walk_page(Walk * w, const GLAY_LayoutResult * result, size_t base) {
  w->copies = base;
  if (!room_for(w->a, &w->todo, 0, 1, &w->todo_cap, sizeof *w->todo)) {
    return false;
  }
  memset(w->todo, 0, sizeof *w->todo);
  w->todo[0].f = glay_layout_result_fragment(result);
  w->todo_count = 1;
  return true;
}

static const GLAY_Fragment * page_box(const GLAY_LayoutResult * result) {
  const GLAY_Fragment * f = result ? glay_layout_result_fragment(result) : NULL;
  const GLAY_Box * box = f ? glay_fragment_box(f) : NULL;
  return box && glay_box_pseudo(box) == GLAY_PSEUDO_PAGE ? f : NULL;
}

/* The page area in page box `all`; NULL for a blank page (its first child may be a margin box). */
static const GLAY_Fragment * area_in(const GLAY_Fragment * all) {
  const GLAY_Fragment * first = glay_fragment_child_count(all) ? glay_fragment_child(all, 0) : NULL;
  return first && glay_fragment_box(first) && glay_box_pseudo(glay_fragment_box(first)) == GLAY_PSEUDO_NONE ? first : NULL;
}

static bool has_part(const Page * p, size_t group) {
  for (size_t i = 0; i < p->part_count; i++) {
    if (p->parts[i] == group) {
      return true;
    }
  }
  return false;
}

/* The parts of a table with a fragment in `area`, noted on `p`, and then the earlier pages it borrows from, which is what read_lenders()
   in paint.c finds. */
static bool read_parts(GLAY_PageLedger * l, Page * p, const GLAY_Fragment * area) {
  const GLAY_Allocator * a = l->a;
  const GLAY_Fragment ** stack = NULL;
  size_t depth = 0, cap = 0, lender_cap = 0;
  bool ok = true;
  for (int pass = 0; ok && pass < 2; pass++) {
    ok = room_for(a, &stack, depth, 1, &cap, sizeof *stack);
    if (ok) {
      stack[depth++] = area;
    }
    while (ok && depth) {
      const GLAY_Fragment * f = stack[--depth];
      const GLAY_Box * box = glay_fragment_box(f);
      if (!pass && box && glay__box_table(box)->part != GLAY_TABLE_BOX_NONE) {
        const size_t group = map_get(&l->boxes, box);
        if (group != NONE && !has_part(p, group) && (ok = room_for(a, &p->parts, p->part_count, 1, &p->part_cap, sizeof *p->parts))) {
          p->parts[p->part_count++] = group;
        }
      }
      for (size_t k = 0; ok && k < glay_fragment_child_count(f); k++) {
        const GLAY_Box * within = pass ? glay__fragment_child_within(f, k) : NULL;
        const size_t group = within && glay__box_table(within)->part != GLAY_TABLE_BOX_NONE ? map_get(&l->boxes, within) : NONE;
        if (group != NONE && !has_part(p, group)) {
          for (size_t i = 0; i < (size_t)(p - l->pages); i++) {
            if (!l->pages[i].info.area || !has_part(&l->pages[i], group)) {
              continue;
            }
            size_t n = 0;
            while (n < p->info.lender_count && p->lenders[n] != i) {
              n++;
            }
            if (n == p->info.lender_count && (ok = room_for(a, &p->lenders, n, 1, &lender_cap, sizeof *p->lenders))) {
              p->lenders[p->info.lender_count++] = i;
              p->info.lenders = p->lenders;
            }
            break;
          }
        }
        if (ok && (ok = room_for(a, &stack, depth, 1, &cap, sizeof *stack))) {
          stack[depth++] = glay_fragment_child(f, k);
        }
      }
    }
  }
  a->free_fn(a->ctx, stack);
  return ok;
}

GLAY_Result glay_page_ledger_create(const GLAY_Allocator * allocator, GLAY_PageLedger ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  if (!out) {
    glay__error_set(error, GLAY_ERR_INVALID, "A page ledger needs somewhere to go", "out");
    return GLAY_ERR_INVALID;
  }
  if (!(*out = (GLAY_PageLedger *)a->calloc_fn(a->ctx, 1, sizeof **out))) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory making a page ledger", NULL);
    return GLAY_ERR_OOM;
  }
  (*out)->a = a;
  return GLAY_OK;
}

void glay_page_ledger_destroy(GLAY_PageLedger * ledger) {
  if (!ledger) {
    return;
  }
  const GLAY_Allocator * a = ledger->a;
  for (size_t i = 0; i < ledger->count; i++) {
    Page * p = &ledger->pages[i];
    for (size_t k = 0; k < p->count; k++) {
      glay_fragment_unref(p->recs[k].edge);
    }
    a->free_fn(a->ctx, p->recs);
    a->free_fn(a->ctx, p->parts);
    a->free_fn(a->ctx, p->lenders);
  }
  a->free_fn(a->ctx, ledger->pages);
  a->free_fn(a->ctx, ledger->boxes.slots);
  a->free_fn(a->ctx, ledger->noted);
  a->free_fn(a->ctx, ledger);
}

size_t glay_page_ledger_count(const GLAY_PageLedger * ledger) {
  return ledger ? ledger->count : 0;
}

const GLAY_LedgerPage * glay__page_ledger_page(const GLAY_PageLedger * ledger, size_t index) {
  return &ledger->pages[index].info;
}

GLAY_Result glay_page_ledger_add(GLAY_PageLedger * ledger, const GLAY_LayoutResult * result, GLAY_Error * error) {
  const GLAY_Fragment * all = page_box(result);
  if (!ledger || !all) {
    glay__error_set(error, GLAY_ERR_INVALID, "A page ledger records the layouts of pages", !ledger ? "ledger" : "result");
    return GLAY_ERR_INVALID;
  }
  const GLAY_Allocator * a = ledger->a;
  Walk w;
  Visit v;
  size_t cap = 0;
  memset(&w, 0, sizeof w);
  w.a = a;
  bool ok = room_for(a, &ledger->pages, ledger->count, 1, &ledger->cap, sizeof *ledger->pages);
  Page * p = ok ? &ledger->pages[ledger->count] : NULL;
  if (ok) {
    const GLAY_Fragment * area = area_in(all);
    memset(p, 0, sizeof *p);
    ledger->count++;
    p->copy_base = ledger->copies;
    p->info.area = area != NULL;
    if (area) {
      p->info.flow = *glay_fragment_flow(area);
    }
    p->info.has_content = glay__fragment_content(all, &p->info.content);
    p->info.reach = glay_layout_result_outputs(result)->page_reach;
    p->sheet = glay_layout_result_outputs(result)->page_sheet;
    ok = walk_page(&w, result, p->copy_base);
  }
  while (ok && w.todo_count) {
    if (!(ok = next(&w, &v)) || !(ok = room_for(a, &p->recs, p->count, 1, &cap, sizeof *p->recs))) {
      break;
    }
    const GLAY_Box * box = glay_fragment_box(v.f);
    Rec * r = &p->recs[p->count];
    *r = rec_of(v.f, v.copy);
    if (box) {
      r->group = map_get(&ledger->boxes, box);
      if (r->group == NONE) {
        ok = room_for(a, &ledger->noted, ledger->group_count, 1, &ledger->group_cap, sizeof *ledger->noted) &&
            map_put(a, &ledger->boxes, box, ledger->group_count);
        if (!ok) {
          break;
        }
        ledger->noted[ledger->group_count] = false;
        r->group = ledger->group_count++;
      }
      if (noted(v.f)) {
        ledger->noted[r->group] = true;
      }
      /* What may be the first or the last fragment of a box that was divided: all that say so but those in its middle. And what
         does not say so (may_not_say()). */
      const bool end = ledger->noted[r->group] && !(glay_fragment_part(v.f) == GLAY_FRAGMENT_CONTINUED && r->token == TOKEN_GOES_ON);
      const bool quiet = may_not_say(box) || (glay__box_table(box)->part == GLAY_TABLE_BOX_CELL && (v.in_cut || glay__box_table(box)->rows != 1));
      if (!v.copy && (end || quiet) &&
          !(r->edge = glay_fragment_edge_copy(v.f))) {
        ok = false;
        break;
      }
    }
    p->count++;
  }
  if (ok) {
    ledger->copies = w.copies;
    p->copies = w.copies - p->copy_base;
    if (p->info.area) {
      ok = read_parts(ledger, p, area_in(all));
    }
  }
  a->free_fn(a->ctx, w.todo);
  if (!ok) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory recording a page", NULL);
    return GLAY_ERR_OOM;
  }
  return GLAY_OK;
}

/* Whether `result` is page `index` as recorded. With `fragments`, those of its records in their order are put there. */
static GLAY_Result match(const GLAY_PageLedger * l, size_t index, const GLAY_LayoutResult * result, const GLAY_Fragment ** fragments,
    const GLAY_Fragment ** fragmentainers, GLAY_Error * error) {
  const Page * p = &l->pages[index];
  const GLAY_Fragment * all = page_box(result);
  Walk w;
  Visit v;
  size_t at = 0;
  bool same = all != NULL, ok = true;
  memset(&w, 0, sizeof w);
  w.a = l->a;
  if (same) {
    GLAY_LogicalRect content;
    const bool has = glay__fragment_content(all, &content);
    const GLAY_PageReach reach = glay_layout_result_outputs(result)->page_reach;
    const GLAY_PageSheet sheet = glay_layout_result_outputs(result)->page_sheet;
    same = has == p->info.has_content && (area_in(all) != NULL) == p->info.area &&
        (!has || (!glay_unit_cmp(content.size.inline_size, p->info.content.size.inline_size) &&
                     !glay_unit_cmp(content.size.block_size, p->info.content.size.block_size) &&
                     !glay_unit_cmp(content.offset.inline_offset, p->info.content.offset.inline_offset) &&
                     !glay_unit_cmp(content.offset.block_offset, p->info.content.offset.block_offset))) &&
        reach.low == p->info.reach.low && reach.high == p->info.reach.high && reach.before == p->info.reach.before &&
        sheet.crop == p->sheet.crop && sheet.cross == p->sheet.cross;
    for (int k = 0; same && k < 4; k++) {
      same = !glay_unit_cmp(sheet.room[k], p->sheet.room[k]) && !glay_unit_cmp(sheet.bleed[k], p->sheet.bleed[k]);
    }
  }
  ok = !same || walk_page(&w, result, p->copy_base);
  while (same && ok && w.todo_count) {
    if (!(ok = next(&w, &v))) {
      break;
    }
    const Rec r = rec_of(v.f, v.copy);
    same = at < p->count && same_rec(&r, &p->recs[at]) && (glay_fragment_box(v.f) != NULL) == (p->recs[at].group != NONE);
    if (same && fragments) {
      fragments[at] = v.f;
      fragmentainers[at] = v.fragmentainer;
    }
    at++;
  }
  l->a->free_fn(l->a->ctx, w.todo);
  if (!ok) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory comparing a page with its record", NULL);
    return GLAY_ERR_OOM;
  }
  if (!same || at != p->count) {
    glay__error_set(error, GLAY_ERR_INVALID, "A page is not as the first pass laid it out", "pages");
    return GLAY_ERR_INVALID;
  }
  return GLAY_OK;
}

GLAY_Result glay_page_ledger_check(const GLAY_PageLedger * ledger, size_t index, const GLAY_LayoutResult * result, GLAY_Error * error) {
  if (!ledger || !result || index >= ledger->count) {
    glay__error_set(error, GLAY_ERR_INVALID, "Comparing a page needs a ledger, the page's layout and which of the recorded pages it is",
        !ledger ? "ledger" : !result ? "result" : "index");
    return GLAY_ERR_INVALID;
  }
  return match(ledger, index, result, NULL, NULL, error);
}

/* Where page `i` begins along the pages and how far it goes, px, as read_sheets() in paint.c measures. */
static double extent_of(const GLAY_PageLedger * l, size_t i, bool lines) {
  const GLAY_LogicalRect * r = &l->pages[i].info.content;
  return glay_unit_to_px(lines ? r->size.block_size : r->size.inline_size);
}

bool glay_page_ledger_needs(const GLAY_PageLedger * ledger, size_t index, size_t other) {
  if (!ledger || index >= ledger->count || other >= ledger->count) {
    return false;
  }
  if (index == other) {
    return true;
  }
  const Page * p = &ledger->pages[index];
  for (size_t i = 0; i < p->info.lender_count; i++) {
    if (p->lenders[i] == other) {
      return true;
    }
  }
  const GLAY_LedgerPage * first = NULL;
  for (size_t i = 0; !first && i < ledger->count; i++) {
    first = ledger->pages[i].info.area ? &ledger->pages[i].info : NULL;
  }
  if (!first || !ledger->pages[other].info.area) {
    return false;
  }
  const bool lines = gmark_css_flow_axis(&first->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  double at = 0, start = 0, end = 0;
  for (size_t i = 0; i <= index; i++) {
    start = end;
    end += extent_of(ledger, i, lines);
  }
  for (size_t i = 0; i < other; i++) {
    at += extent_of(ledger, i, lines);
  }
  const GLAY_PageReach * reach = &ledger->pages[other].info.reach;
  return other < index ? at + reach->high > start + 1.0 / 32 : at + reach->low < end - 1.0 / 32;
}

GLAY_Result glay_fragment_index_create_recorded(const GLAY_Allocator * allocator, const GLAY_PageLedger * ledger,
    const GLAY_LayoutResult * const * pages, GLAY_FragmentIndex ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  if (out) {
    *out = NULL;
  }
  if (!out || !ledger || !pages || !ledger->count) {
    glay__error_set(error, GLAY_ERR_INVALID, "A recorded fragment index needs a ledger, its pages and a place for the index",
        !out ? "out" : !pages ? "pages" : "ledger");
    return GLAY_ERR_INVALID;
  }
  GLAY_FragmentIndex * x = (GLAY_FragmentIndex *)a->calloc_fn(a->ctx, 1, sizeof *x);
  const GLAY_Fragment *** live = (const GLAY_Fragment ***)a->calloc_fn(a->ctx, ledger->count, 2 * sizeof *live);
  size_t * of = (size_t *)a->calloc_fn(a->ctx, ledger->group_count ? ledger->group_count : 1, sizeof *of);
  Walk w;
  memset(&w, 0, sizeof w);
  w.a = a;
  GLAY_Result r = GLAY_OK;
  bool ok = x && live && of, unrecorded = false;
  if (x) {
    x->a = a;
    ok = ok && (x->roots = (GLAY_Fragment **)a->calloc_fn(a->ctx, ledger->count, sizeof *x->roots)) != NULL;
  }
  for (size_t g = 0; ok && g < ledger->group_count; g++) {
    of[g] = NONE;
  }
  /* The fragments of the pages at hand, and the divided boxes that are on them. */
  for (size_t i = 0; ok && r == GLAY_OK && i < ledger->count; i++) {
    const Page * p = &ledger->pages[i];
    if (!pages[i] || !p->count) {
      continue;
    }
    if (!(live[2 * i] = (const GLAY_Fragment **)a->calloc_fn(a->ctx, p->count, 2 * sizeof **live))) {
      ok = false;
      break;
    }
    live[2 * i + 1] = live[2 * i] + p->count;
    if ((r = match(ledger, i, pages[i], live[2 * i], live[2 * i + 1], error)) != GLAY_OK) {
      break;
    }
    x->roots[x->root_count++] = glay_fragment_ref((GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(pages[i])));
    for (size_t k = 0; ok && k < p->count; k++) {
      const Rec * rec = &p->recs[k];
      if (rec->group == NONE || rec->part == GLAY_FRAGMENT_AHEAD || !ledger->noted[rec->group] || of[rec->group] != NONE) {
        continue;
      }
      const GLAY_Box * box = glay_fragment_box(live[2 * i][k]);
      if (!(ok = room_for(a, &x->boxes, x->box_count, 1, &x->box_cap, sizeof *x->boxes) && map_put(a, &x->box_map, box, x->box_count))) {
        break;
      }
      memset(&x->boxes[x->box_count], 0, sizeof *x->boxes);
      x->boxes[x->box_count].box = box;
      of[rec->group] = x->box_count++;
    }
  }
  /* Every fragment of those, in the order of the pages. */
  for (size_t i = 0; ok && r == GLAY_OK && x->box_count && i < ledger->count; i++) {
    const Page * p = &ledger->pages[i];
    for (size_t k = 0; ok && k < p->count; k++) {
      const Rec * rec = &p->recs[k];
      if (rec->group == NONE || rec->part == GLAY_FRAGMENT_AHEAD || of[rec->group] == NONE) {
        continue;
      }
      if (!(ok = room_for(a, &w.found, w.found_count, 1, &w.found_cap, sizeof *w.found))) {
        break;
      }
      Found * found = &w.found[w.found_count++];
      memset(found, 0, sizeof *found);
      found->f = pages[i] ? live[2 * i][k] : rec->edge;
      found->fragmentainer = pages[i] ? live[2 * i + 1][k] : NULL;
      found->of = of[rec->group];
      found->copy = rec->copy;
      found->block = rec->block_size;
      found->token = rec->token;
      found->continued = rec->part == GLAY_FRAGMENT_CONTINUED;
      x->boxes[found->of].count++;
    }
  }
  ok = ok && (r != GLAY_OK || sort_out(x, &w));
  /* A box's edges are taken from its first and its last fragment: one not at hand has to have been recorded. */
  for (size_t i = 0; ok && r == GLAY_OK && i < x->place_count; i++) {
    GLAY_FragmentIndexEntry * e = &x->places[i];
    if (!e->fragment && !e->past && !e->copy && ((e->index == 0 && !e->start_broken) || (e->index + 1 == e->count && !e->end_broken))) {
      unrecorded = true;
    }
  }
  for (size_t i = 0; live && i < ledger->count; i++) {
    a->free_fn(a->ctx, (void *)live[2 * i]);
  }
  a->free_fn(a->ctx, (void *)live);
  a->free_fn(a->ctx, of);
  a->free_fn(a->ctx, w.todo);
  a->free_fn(a->ctx, w.found);
  if (!ok || r != GLAY_OK || unrecorded) {
    glay_fragment_index_destroy(x);
    if (!ok) {
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory listing the fragments of the divided boxes", NULL);
      return GLAY_ERR_OOM;
    }
    if (unrecorded) {
      glay__error_set(error, GLAY_ERR_INVALID, "An edge of a divided box is on a page not given and was not recorded", "pages");
      return GLAY_ERR_INVALID;
    }
    return r;
  }
  *out = x;
  return GLAY_OK;
}
