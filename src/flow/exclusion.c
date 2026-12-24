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
 * The exclusion space (space.h, exclusion.h): the floats of a block formatting context as a persistent value.
 *
 * It holds two trees, and adding a float copies one path of each and shares the rest:
 *
 * - The *list*, the exclusions in the order they were added, eight to a leaf and eight children to a branch, each node
 *   with the block positions its exclusions reach. Its shape follows from the count alone, so two equal lists have the
 *   same shape and a comparison skips what they share.
 * - The *profile*, the room left at every block position: a height-balanced search tree of the positions where it
 *   changes, each with the room from there to the next. A float narrows a range of them, which marks the few subtrees
 *   that make the range up. Each node has the extremes of its subtree, so that "does a box fit all along here" is
 *   answered from the top of a subtree.
 *
 * The profile and not the list answers the questions, because the list cannot be searched by block position when long
 * and short floats alternate: every subtree then has a float that reaches a position and a wider one that does not.
 *
 * A node only one space can reach is changed in place; one that is shared is copied first. So the nodes a call has just
 * made are not copied twice, and no node of an earlier space ever changes. Both trees are shallow (a height-balanced
 * tree of 2^27 nodes is under 40 deep), so walking them recursively is bounded.
 */

#include "exclusion.h"
#include "shape_outside.h"
#include "../core/error_internal.h"

#include <ghoti.io/cutil/atomic.h>

#include <string.h>

/* What the inline-start floats reach to, and the inline-end floats reach from. */
typedef struct Room {
  GLAY_Unit start, end;
} Room;

/* Over a subtree of the profile. A width is of the room between the floats: glay_unit_max() where a side has none, for
   any box fits there. */
typedef struct Extremes {
  GLAY_Unit max_start, min_end, min_width; /* exact: a box fits everywhere if it fits in these */
  GLAY_Unit min_start, max_end, max_width; /* the last no less than the widest: a box fits nowhere if not in these */
} Extremes;

typedef struct StepData {
  GLAY_Unit at;  /* the room changes here */
  int height;
  Room own;      /* the room from here to the next change, but for the marks */
  Room mark;     /* narrows this node and all below it; `all` counts it, theirs do not */
  Extremes all;
} StepData;

typedef struct Step {
  GCU_Atomic_Size refs;
  struct Step * child[2];
  StepData d;
} Step;

#define FAN_BITS 3
#define FAN (1u << FAN_BITS)

/* A node of the list: the head of a Leaf at level 0, of a Branch above. */
typedef struct List {
  GCU_Atomic_Size refs;
  GLAY_Unit min_top, max_bottom; /* of the exclusions that take up any position */
} List;

typedef struct Leaf {
  List head;
  GLAY_Exclusion item[FAN];
} Leaf;

typedef struct Branch {
  List head;
  List * child[FAN];
} Branch;

struct GLAY_ExclusionSpace {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t count;
  size_t shaped; /* of them, those with a contour */
  uint64_t hash;
  GLAY_Unit last_top;
  GLAY_Unit bottom[2]; /* by side */
  GLAY_Unit letter[2]; /* and the initial letters', which `last_top` and `bottom` leave out */
  Step * steps;
  List * list;
  unsigned level;      /* the list's root's */
  uint8_t marks;       /* glay__exclusions_mark(): the sides, and BARRED */
  GLAY_ExclusionRest rest[2]; /* by side: glay__exclusions_rest(), the highest and the widest of them */
};

#define BARRED 4u

/* A change being made: once an allocation has failed the trees may lack parts, and are only fit to be dropped. */
typedef struct Build {
  const GLAY_Allocator * allocator;
  bool failed;
} Build;

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
}

static void * take(Build * b, size_t size) {
  void * p = b->failed ? NULL : b->allocator->malloc_fn(b->allocator->ctx, size);
  if (!p) {
    b->failed = true;
    return NULL;
  }
  memset(p, 0, size);
  return p;
}

static void count_visit(size_t * visits) {
  if (visits) {
    ++*visits;
  }
}

/* The end of a band, itself not in it. A band of no block size is its one position: lengths are whole units. */
static GLAY_Unit band_end(GLAY_Unit top, GLAY_Unit block_size) {
  GLAY_Unit one = glay_unit_from_raw(1, NULL);
  return glay_unit_add(top, glay_unit_max_of(block_size, one), NULL);
}

/* ---- rooms ---- */

static Room room_all(void) {
  Room r;
  r.start = glay_unit_min();
  r.end = glay_unit_max();
  return r;
}

static bool room_is_all(Room r) {
  return glay_unit_cmp(r.start, glay_unit_min()) == 0 && glay_unit_cmp(r.end, glay_unit_max()) == 0;
}

static Room room_meet(Room a, Room b) {
  a.start = glay_unit_max_of(a.start, b.start);
  a.end = glay_unit_min_of(a.end, b.end);
  return a;
}

static GLAY_Unit width_between(GLAY_Unit start, GLAY_Unit end) {
  if (glay_unit_cmp(start, glay_unit_min()) == 0 || glay_unit_cmp(end, glay_unit_max()) == 0) {
    return glay_unit_max();
  }
  return glay_unit_sub(end, start, NULL);
}

static Extremes extremes_of(Room r) {
  Extremes e;
  e.max_start = e.min_start = r.start;
  e.min_end = e.max_end = r.end;
  e.min_width = e.max_width = width_between(r.start, r.end);
  return e;
}

static Extremes extremes_join(Extremes a, const Extremes * b) {
  a.max_start = glay_unit_max_of(a.max_start, b->max_start);
  a.min_end = glay_unit_min_of(a.min_end, b->min_end);
  a.min_width = glay_unit_min_of(a.min_width, b->min_width);
  a.min_start = glay_unit_min_of(a.min_start, b->min_start);
  a.max_end = glay_unit_max_of(a.max_end, b->max_end);
  a.max_width = glay_unit_max_of(a.max_width, b->max_width);
  return a;
}

/* The extremes of rooms that are each narrowed by `r`. The narrowest is the narrowest there was, or lies between one of
   r's edges and the furthest opposite one. */
static Extremes extremes_narrow(Extremes e, Room r) {
  e.max_start = glay_unit_max_of(e.max_start, r.start);
  e.min_start = glay_unit_max_of(e.min_start, r.start);
  e.min_end = glay_unit_min_of(e.min_end, r.end);
  e.max_end = glay_unit_min_of(e.max_end, r.end);
  e.min_width = glay_unit_min_of(e.min_width, width_between(e.max_start, r.end));
  e.min_width = glay_unit_min_of(e.min_width, width_between(r.start, e.min_end));
  e.max_width = glay_unit_min_of(e.max_width, width_between(e.min_start, e.max_end));
  return e;
}

/* ---- the profile ---- */

static Step * step_ref(Step * n) {
  if (n) {
    gcu_atomic_size_fetch_add(&n->refs, 1);
  }
  return n;
}

static void step_drop(const GLAY_Allocator * a, Step * n) {
  if (n && gcu_atomic_size_fetch_sub(&n->refs, 1) == 1) {
    step_drop(a, n->child[0]);
    step_drop(a, n->child[1]);
    a->free_fn(a->ctx, n);
  }
}

/* The functions that change a tree take over the caller's reference to `n` and give one to what they return, which is
   NULL, or lacks a part, once the build has failed. */

static Step * step_own(Build * b, Step * n) {
  Step * c;
  if (!n || gcu_atomic_size_load(&n->refs) == 1) {
    return n;
  }
  if ((c = (Step *)take(b, sizeof *c))) {
    gcu_atomic_size_init(&c->refs, 1);
    c->child[0] = step_ref(n->child[0]);
    c->child[1] = step_ref(n->child[1]);
    c->d = n->d;
  }
  step_drop(b->allocator, n);
  return c;
}

static int step_height(const Step * n) {
  return n ? n->d.height : 0;
}

/* Work out what a node keeps of its subtree. */
static void step_sum(Step * n) {
  Extremes e = extremes_of(n->d.own);
  int l = step_height(n->child[0]), r = step_height(n->child[1]);
  for (int i = 0; i < 2; i++) {
    if (n->child[i]) {
      e = extremes_join(e, &n->child[i]->d.all);
    }
  }
  n->d.all = extremes_narrow(e, n->d.mark);
  n->d.height = 1 + (l > r ? l : r);
}

/* Narrow a node the build owns, and all below it. */
static void step_mark(Step * n, Room r) {
  n->d.mark = room_meet(n->d.mark, r);
  n->d.all = extremes_narrow(n->d.all, r);
}

/* Move an owned node's mark down to its children, before one of its subtrees changes what it holds. */
static void step_settle(Build * b, Step * n) {
  Room r = n->d.mark;
  if (room_is_all(r)) {
    return;
  }
  for (int i = 0; i < 2; i++) {
    if (n->child[i] && (n->child[i] = step_own(b, n->child[i]))) {
      step_mark(n->child[i], r);
    }
  }
  n->d.own = room_meet(n->d.own, r);
  n->d.mark = room_all();
}

/* Turn n's child on `side` into its parent. Both are owned and have no mark. */
static Step * step_turn(Step * n, int side) {
  Step * c = n->child[side];
  n->child[side] = c->child[!side];
  c->child[!side] = n;
  step_sum(n);
  step_sum(c);
  return c;
}

/* Add the position `at`, which the tree does not have, with the room `room`. Every node on the way is owned and settled,
   so a turn meets no mark. */
static Step * step_insert(Build * b, Step * n, GLAY_Unit at, Room room) {
  int side;
  if (!n) {
    if ((n = (Step *)take(b, sizeof *n))) {
      gcu_atomic_size_init(&n->refs, 1);
      n->d.at = at;
      n->d.own = room;
      n->d.mark = room_all();
      step_sum(n);
    }
    return n;
  }
  if (!(n = step_own(b, n))) {
    return NULL;
  }
  step_settle(b, n);
  if (b->failed) {
    return n;
  }
  side = glay_unit_cmp(at, n->d.at) > 0;
  n->child[side] = step_insert(b, n->child[side], at, room);
  if (b->failed) {
    return n;
  }
  if (step_height(n->child[side]) > step_height(n->child[!side]) + 1) {
    Step * c = n->child[side];
    if (step_height(c->child[!side]) > step_height(c->child[side])) {
      n->child[side] = step_turn(c, !side);
    }
    return step_turn(n, side);
  }
  step_sum(n);
  return n;
}

/* Narrow the room at the positions from `lo` to before `hi`; `above` and `below`: all of the subtree is known to be on
   that side of the bound. */
static Step * step_narrow(Build * b, Step * n, GLAY_Unit lo, GLAY_Unit hi, bool above, bool below, Room r) {
  if (!n || !(n = step_own(b, n))) {
    return n;
  }
  if (above && below) {
    step_mark(n, r);
    return n;
  }
  if (glay_unit_cmp(n->d.at, lo) < 0) {
    n->child[1] = step_narrow(b, n->child[1], lo, hi, above, below, r);
  }
  else if (glay_unit_cmp(n->d.at, hi) >= 0) {
    n->child[0] = step_narrow(b, n->child[0], lo, hi, above, below, r);
  }
  else {
    n->d.own = room_meet(n->d.own, r);
    n->child[0] = step_narrow(b, n->child[0], lo, hi, above, true, r);
    n->child[1] = step_narrow(b, n->child[1], lo, hi, true, below, r);
  }
  step_sum(n);
  return n;
}

/* The stretch of positions with one room that a position is in. */
typedef struct Stretch {
  Room room;
  GLAY_Unit from, to; /* `to` is not in it; glay_unit_min() and glay_unit_max() for no end */
  bool starts, ends;  /* the profile has the position `from`, and `to` */
} Stretch;

static Stretch stretch_at(const Step * n, GLAY_Unit at, size_t * visits) {
  Stretch s;
  Room marks = room_all();
  s.room = marks;
  s.from = glay_unit_min();
  s.to = glay_unit_max();
  s.starts = s.ends = false;
  while (n) {
    count_visit(visits);
    marks = room_meet(marks, n->d.mark);
    if (glay_unit_cmp(n->d.at, at) <= 0) {
      s.room = room_meet(n->d.own, marks);
      s.from = n->d.at;
      s.starts = true;
      n = n->child[1];
    }
    else {
      s.to = n->d.at;
      s.ends = true;
      n = n->child[0];
    }
  }
  return s;
}

/* Meet `out` with the room at every change from `lo` to before `hi`. `marks`: those of the nodes above. */
static void steps_room(const Step * n, GLAY_Unit lo, GLAY_Unit hi, bool above, bool below, Room marks, Room * out,
    size_t * visits) {
  if (!n) {
    return;
  }
  count_visit(visits);
  if (above && below) {
    Room r;
    r.start = n->d.all.max_start;
    r.end = n->d.all.min_end;
    *out = room_meet(*out, room_meet(r, marks));
    return;
  }
  marks = room_meet(marks, n->d.mark);
  if (glay_unit_cmp(n->d.at, lo) < 0) {
    steps_room(n->child[1], lo, hi, above, below, marks, out, visits);
  }
  else if (glay_unit_cmp(n->d.at, hi) >= 0) {
    steps_room(n->child[0], lo, hi, above, below, marks, out, visits);
  }
  else {
    *out = room_meet(*out, room_meet(n->d.own, marks));
    steps_room(n->child[0], lo, hi, above, true, marks, out, visits);
    steps_room(n->child[1], lo, hi, true, below, marks, out, visits);
  }
}

/* What a room has to be for a box to fit in it. */
typedef struct Need {
  GLAY_Unit start; /* the inline-start floats reach no further than this, */
  GLAY_Unit end;   /* the inline-end ones no nearer, */
  GLAY_Unit width; /* and this is between them */
} Need;

static bool fits(const Need * need, GLAY_Unit start, GLAY_Unit end, GLAY_Unit width) {
  return glay_unit_cmp(start, need->start) <= 0 && glay_unit_cmp(end, need->end) >= 0 &&
      glay_unit_cmp(width, need->width) >= 0;
}

static bool room_fits(const Need * need, Room r) {
  return fits(need, r.start, r.end, width_between(r.start, r.end));
}

/* The first change after `after` from which a box fits. */
static bool steps_next_fit(const Step * n, GLAY_Unit after, const Need * need, Room marks, GLAY_Unit * at, size_t * visits) {
  Extremes e;
  if (!n) {
    return false;
  }
  count_visit(visits);
  e = extremes_narrow(n->d.all, marks);
  if (!fits(need, e.min_start, e.max_end, e.max_width)) {
    return false;
  }
  marks = room_meet(marks, n->d.mark);
  if (glay_unit_cmp(n->d.at, after) > 0) {
    if (steps_next_fit(n->child[0], after, need, marks, at, visits)) {
      return true;
    }
    if (room_fits(need, room_meet(n->d.own, marks))) {
      *at = n->d.at;
      return true;
    }
  }
  return steps_next_fit(n->child[1], after, need, marks, at, visits);
}

/* The last change from `lo` to before `hi` from which a box does not fit. */
static bool steps_last_unfit(const Step * n, GLAY_Unit lo, GLAY_Unit hi, const Need * need, Room marks, GLAY_Unit * at,
    size_t * visits) {
  Extremes e;
  if (!n) {
    return false;
  }
  count_visit(visits);
  e = extremes_narrow(n->d.all, marks);
  if (fits(need, e.max_start, e.min_end, e.min_width)) {
    return false;
  }
  marks = room_meet(marks, n->d.mark);
  if (glay_unit_cmp(n->d.at, hi) < 0) {
    if (steps_last_unfit(n->child[1], lo, hi, need, marks, at, visits)) {
      return true;
    }
    if (glay_unit_cmp(n->d.at, lo) < 0) {
      return false;
    }
    if (!room_fits(need, room_meet(n->d.own, marks))) {
      *at = n->d.at;
      return true;
    }
  }
  return steps_last_unfit(n->child[0], lo, hi, need, marks, at, visits);
}

/* ---- the list ---- */

/* A node is allocated as what its level says; its head is the first member of either. */

static const Leaf * leaf_of(const List * n) {
  const void * p = n;
  return (const Leaf *)p;
}

static const Branch * branch_of(const List * n) {
  const void * p = n;
  return (const Branch *)p;
}

static Leaf * leaf_edit(List * n) {
  void * p = n;
  return (Leaf *)p;
}

static Branch * branch_edit(List * n) {
  void * p = n;
  return (Branch *)p;
}

static void list_drop(const GLAY_Allocator * a, List * n, unsigned level) {
  if (n && gcu_atomic_size_fetch_sub(&n->refs, 1) == 1) {
    if (level) {
      for (unsigned i = 0; i < FAN; i++) {
        list_drop(a, branch_edit(n)->child[i], level - 1);
      }
    }
    else {
      for (unsigned i = 0; i < FAN; i++) {
        glay__shape_unref(leaf_edit(n)->item[i].shape); /* NULL in a slot not filled */
      }
    }
    a->free_fn(a->ctx, n);
  }
}

/* A node of `level` the build owns: `n`, its copy, or a new one for NULL. Takes over the reference to `n`. */
static List * list_own(Build * b, List * n, unsigned level) {
  List * c;
  if (n && gcu_atomic_size_load(&n->refs) == 1) {
    return n;
  }
  if ((c = (List *)take(b, level ? sizeof(Branch) : sizeof(Leaf)))) {
    gcu_atomic_size_init(&c->refs, 1);
    c->min_top = n ? n->min_top : glay_unit_max();
    c->max_bottom = n ? n->max_bottom : glay_unit_min();
    if (n && level) {
      for (unsigned i = 0; i < FAN; i++) {
        List * k = branch_edit(n)->child[i];
        if (k) {
          gcu_atomic_size_fetch_add(&k->refs, 1);
        }
        branch_edit(c)->child[i] = k;
      }
    }
    else if (n) {
      memcpy(leaf_edit(c)->item, leaf_edit(n)->item, sizeof leaf_edit(c)->item);
      for (unsigned i = 0; i < FAN; i++) {
        (void)glay__shape_ref(leaf_edit(c)->item[i].shape);
      }
    }
  }
  list_drop(b->allocator, n, level);
  return c;
}

static unsigned slot_of(size_t index, unsigned level) {
  return (unsigned)(index >> (FAN_BITS * level)) & (FAN - 1);
}

/* Whether an exclusion that reaches from `top` to `bottom` narrows the room there: one without an area does not. */
static bool takes_up(const GLAY_Exclusion * e, GLAY_Unit top, GLAY_Unit bottom) {
  return glay_unit_cmp(top, bottom) < 0 && glay_unit_cmp(e->rect.size.inline_size, glay_unit_zero()) > 0;
}

/* Put an exclusion that reaches from `top` to `bottom` at `index`, the list's count. */
static List * list_append(Build * b, List * n, unsigned level, size_t index, const GLAY_Exclusion * e, GLAY_Unit top,
    GLAY_Unit bottom) {
  unsigned slot = slot_of(index, level);
  if (!(n = list_own(b, n, level))) {
    return NULL;
  }
  if (takes_up(e, top, bottom)) {
    n->min_top = glay_unit_min_of(n->min_top, top);
    n->max_bottom = glay_unit_max_of(n->max_bottom, bottom);
  }
  if (level) {
    List ** child = &branch_edit(n)->child[slot];
    *child = list_append(b, *child, level - 1, index, e, top, bottom);
  }
  else {
    leaf_edit(n)->item[slot] = *e;
    (void)glay__shape_ref(e->shape);
  }
  return n;
}

static bool exclusion_equal(const GLAY_Exclusion * a, const GLAY_Exclusion * b) {
  return a->side == b->side && a->letter == b->letter && glay__shape_equal(a->shape, b->shape) && glay_unit_cmp(a->rect.offset.inline_offset, b->rect.offset.inline_offset) == 0 &&
      glay_unit_cmp(a->rect.offset.block_offset, b->rect.offset.block_offset) == 0 &&
      glay_unit_cmp(a->rect.size.inline_size, b->rect.size.inline_size) == 0 &&
      glay_unit_cmp(a->rect.size.block_size, b->rect.size.block_size) == 0;
}

/* Whether the first `count` exclusions under two nodes of `level` are the same. */
static bool list_equal(const List * a, const List * b, unsigned level, size_t count, size_t * visits) {
  size_t each = (size_t)1 << (FAN_BITS * level);
  count_visit(visits);
  if (a == b) {
    return true;
  }
  for (unsigned i = 0; i < FAN && count; i++) {
    size_t here = count < each ? count : each;
    if (level ? !list_equal(branch_of(a)->child[i], branch_of(b)->child[i], level - 1, here, visits)
              : !exclusion_equal(&leaf_of(a)->item[i], &leaf_of(b)->item[i])) {
      return false;
    }
    count -= here;
  }
  return true;
}

/* The first index at or after `from` (counted from this node's first) whose exclusion takes up a position from `top` to
   before `end`; `count`, the number under the node, for none. */
static size_t list_in_band(const List * n, unsigned level, size_t count, size_t from, GLAY_Unit top, GLAY_Unit end,
    size_t * visits) {
  size_t each = (size_t)1 << (FAN_BITS * level);
  count_visit(visits);
  if (glay_unit_cmp(n->min_top, end) >= 0 || glay_unit_cmp(n->max_bottom, top) <= 0) {
    return count;
  }
  for (size_t i = from / each; i * each < count; i++) {
    size_t base = i * each;
    if (level) {
      size_t here = count - base < each ? count - base : each;
      size_t k = list_in_band(branch_of(n)->child[i], level - 1, here, from > base ? from - base : 0, top, end, visits);
      if (k < here) {
        return base + k;
      }
    }
    else {
      const GLAY_Exclusion * e = &leaf_of(n)->item[i];
      const GLAY_LogicalRect * r = &e->rect;
      GLAY_Unit bottom = glay_unit_add(r->offset.block_offset, r->size.block_size, NULL);
      if (takes_up(e, r->offset.block_offset, bottom) && glay_unit_cmp(r->offset.block_offset, end) < 0 &&
          glay_unit_cmp(bottom, top) > 0) {
        return i;
      }
    }
  }
  return count;
}

/* ---- the space ---- */

static uint64_t hash_step(uint64_t h, GLAY_Unit u) {
  h ^= (uint64_t)(uint32_t)glay_unit_to_raw(u);
  h *= UINT64_C(0x9E3779B97F4A7C15);
  return h ^ (h >> 32);
}

/* Add one exclusion to a space nobody else has yet. */
static void space_put(Build * b, GLAY_ExclusionSpace * s, const GLAY_Exclusion * e) {
  GLAY_Unit top = e->rect.offset.block_offset;
  GLAY_Unit bottom = glay_unit_add(top, e->rect.size.block_size, NULL);
  int side = (int)e->side;
  if (s->list && (s->count >> (FAN_BITS * (s->level + 1)))) {
    /* The tree is full: it becomes the first child of a new root. */
    List * root = list_own(b, NULL, s->level + 1);
    if (!root) {
      return;
    }
    root->min_top = s->list->min_top;
    root->max_bottom = s->list->max_bottom;
    branch_edit(root)->child[0] = s->list;
    s->list = root;
    s->level++;
  }
  s->list = list_append(b, s->list, s->level, s->count, e, top, bottom);
  if (takes_up(e, top, bottom)) {
    GLAY_Unit edge[2];
    Room r = room_all();
    if (e->side == GLAY_EXCLUSION_INLINE_START) {
      r.start = glay_unit_add(e->rect.offset.inline_offset, e->rect.size.inline_size, NULL);
    }
    else {
      r.end = e->rect.offset.inline_offset;
    }
    edge[0] = top;
    edge[1] = bottom;
    for (int i = 0; i < 2 && !b->failed; i++) {
      Stretch at = stretch_at(s->steps, edge[i], NULL);
      if (!at.starts || glay_unit_cmp(at.from, edge[i]) != 0) {
        s->steps = step_insert(b, s->steps, edge[i], at.room);
      }
    }
    if (!b->failed) {
      s->steps = step_narrow(b, s->steps, top, bottom, false, false, r);
    }
  }
  if (e->letter) {
    s->letter[side] = glay_unit_max_of(s->letter[side], bottom);
  }
  else {
    s->last_top = glay_unit_max_of(s->last_top, top);
    s->bottom[side] = glay_unit_max_of(s->bottom[side], bottom);
  }
  s->hash = hash_step(s->hash + (uint64_t)side + (e->shape ? 3 : 1) + (e->letter ? 4 : 0), e->rect.offset.inline_offset);
  s->hash = hash_step(s->hash, top);
  s->hash = hash_step(s->hash, e->rect.size.inline_size);
  s->hash = hash_step(s->hash, e->rect.size.block_size);
  s->count++;
  s->shaped += e->shape != NULL;
}

/* A space with the exclusions of `from` (NULL: none), its own reference counted. */
static GLAY_ExclusionSpace * space_new(Build * b, const GLAY_ExclusionSpace * from) {
  GLAY_ExclusionSpace * s = (GLAY_ExclusionSpace *)take(b, sizeof *s);
  if (!s) {
    return NULL;
  }
  gcu_atomic_size_init(&s->refs, 1);
  s->allocator = b->allocator;
  s->last_top = s->bottom[0] = s->bottom[1] = s->letter[0] = s->letter[1] = glay_unit_min();
  if (from) {
    s->count = from->count;
    s->shaped = from->shaped;
    s->hash = from->hash;
    s->last_top = from->last_top;
    s->bottom[0] = from->bottom[0];
    s->bottom[1] = from->bottom[1];
    s->letter[0] = from->letter[0];
    s->letter[1] = from->letter[1];
    s->level = from->level;
    s->marks = from->marks;
    memcpy(s->rest, from->rest, sizeof s->rest);
    s->steps = step_ref(from->steps);
    s->list = from->list;
    if (s->list) {
      gcu_atomic_size_fetch_add(&s->list->refs, 1);
    }
  }
  return s;
}

static GLAY_Result space_done(Build * b, GLAY_ExclusionSpace * s, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  if (b->failed) {
    glay_exclusions_unref(s);
    fail(error, GLAY_ERR_OOM, "Out of memory making an exclusion space", NULL);
    return GLAY_ERR_OOM;
  }
  *out = s;
  return GLAY_OK;
}

static GLAY_Result check_side(const GLAY_Exclusion * e, GLAY_Error * error) {
  switch (e->side) {
    case GLAY_EXCLUSION_INLINE_START:
    case GLAY_EXCLUSION_INLINE_END:
      return GLAY_OK;
    case GLAY_EXCLUSION_BOTH:
    case GLAY_EXCLUSION_MINIMUM:
    case GLAY_EXCLUSION_MAXIMUM:
    case GLAY_EXCLUSION_NEITHER:
      break; /* a side of `wrap-flow`, whose areas are no floats: wrap_flow.c */
  }
  fail(error, GLAY_ERR_INVALID, "An exclusion's side is outside the enumeration", "side");
  return GLAY_ERR_INVALID;
}

GLAY_Result glay_exclusions_create(const GLAY_Allocator * allocator, const GLAY_Exclusion * list,
    size_t count, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  Build b = {allocator ? allocator : glay_allocator_default(), false};
  GLAY_ExclusionSpace * s;
  GLAY_Result r;
  if (!out || (count && !list)) {
    fail(error, GLAY_ERR_INVALID, "An exclusion space needs somewhere to go, and a list when it has a count", NULL);
    return GLAY_ERR_INVALID;
  }
  for (size_t i = 0; i < count; i++) {
    if (glay_unit_cmp(list[i].rect.size.inline_size, glay_unit_zero()) < 0 ||
        glay_unit_cmp(list[i].rect.size.block_size, glay_unit_zero()) < 0) {
      fail(error, GLAY_ERR_INVALID, "An exclusion has a negative size", "rect");
      return GLAY_ERR_INVALID;
    }
    if ((r = check_side(&list[i], error)) != GLAY_OK) {
      return r;
    }
  }
  s = space_new(&b, NULL);
  for (size_t i = 0; i < count && !b.failed; i++) {
    space_put(&b, s, &list[i]);
  }
  return space_done(&b, s, out, error);
}

GLAY_Result glay__exclusions_add(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * exclusion, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  Build b = {space ? space->allocator : allocator ? allocator : glay_allocator_default(), false};
  GLAY_ExclusionSpace * s;
  GLAY_Result r;
  if ((r = check_side(exclusion, error)) != GLAY_OK) {
    return r;
  }
  if ((s = space_new(&b, space))) {
    space_put(&b, s, exclusion);
  }
  return space_done(&b, s, out, error);
}

GLAY_Result glay__exclusions_mark(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space, unsigned sides, bool barred,
    GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  Build b = {space ? space->allocator : allocator ? allocator : glay_allocator_default(), false};
  GLAY_ExclusionSpace * s = space_new(&b, space);
  if (s) {
    s->marks |= (uint8_t)(sides | (barred ? BARRED : 0));
  }
  return space_done(&b, s, out, error);
}

GLAY_Result glay__exclusions_rest(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space, GLAY_ExclusionSide side,
    GLAY_ExclusionRest rest, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  Build b = {space ? space->allocator : allocator ? allocator : glay_allocator_default(), false};
  GLAY_ExclusionSpace * s = space_new(&b, space);
  if (s) {
    GLAY_ExclusionRest * had = &s->rest[side];
    const bool first = glay_unit_cmp(had->high, glay_unit_zero()) <= 0;
    had->edge = first ? rest.edge : side == GLAY_EXCLUSION_INLINE_START ? glay_unit_max_of(had->edge, rest.edge) : glay_unit_min_of(had->edge, rest.edge);
    had->high = glay_unit_max_of(had->high, rest.high);
    s->marks |= (uint8_t)(side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END);
  }
  return space_done(&b, s, out, error);
}

void glay__exclusions_next_room(const GLAY_ExclusionSpace * space, GLAY_Unit at, GLAY_ExclusionRoom * out) {
  const Room all = room_all();
  out->start = all.start;
  out->end = all.end;
  out->same_from = at;
  out->same_to = glay_unit_max();
  for (int side = 0; space && side < 2; side++) {
    const GLAY_ExclusionRest * rest = &space->rest[side];
    if (glay_unit_cmp(at, rest->high) < 0) {
      *(side == GLAY_EXCLUSION_INLINE_START ? &out->start : &out->end) = rest->edge;
      out->same_to = glay_unit_min_of(out->same_to, glay_unit_sub(rest->high, glay_unit_from_raw(1, NULL), NULL));
    }
  }
}

unsigned glay__exclusions_go_on(const GLAY_ExclusionSpace * space) {
  return space ? space->marks & ~BARRED : 0;
}

bool glay__exclusions_barred(const GLAY_ExclusionSpace * space) {
  return space && (space->marks & BARRED);
}

GLAY_ExclusionSpace * glay_exclusions_ref(GLAY_ExclusionSpace * space) {
  if (space) {
    gcu_atomic_size_fetch_add(&space->refs, 1);
  }
  return space;
}

void glay_exclusions_unref(GLAY_ExclusionSpace * space) {
  if (space && gcu_atomic_size_fetch_sub(&space->refs, 1) == 1) {
    step_drop(space->allocator, space->steps);
    list_drop(space->allocator, space->list, space->level);
    space->allocator->free_fn(space->allocator->ctx, space);
  }
}

size_t glay_exclusions_count(const GLAY_ExclusionSpace * space) {
  return space ? space->count : 0;
}

const GLAY_Exclusion * glay_exclusions_at(const GLAY_ExclusionSpace * space, size_t index) {
  const List * n;
  if (!space || index >= space->count) {
    return NULL;
  }
  n = space->list;
  for (unsigned level = space->level; level; level--) {
    n = branch_of(n)->child[slot_of(index, level)];
  }
  return &leaf_of(n)->item[slot_of(index, 0)];
}

uint64_t glay__exclusions_hash(const GLAY_ExclusionSpace * space) {
  uint64_t h;
  if (!space) {
    return 0;
  }
  h = space->hash + space->marks;
  for (int side = 0; side < 2; side++) {
    if (glay_unit_cmp(space->rest[side].high, glay_unit_zero()) > 0) {
      h = hash_step(hash_step(h, space->rest[side].high), space->rest[side].edge);
    }
  }
  return h;
}

bool glay__exclusions_same(const GLAY_ExclusionSpace * a, const GLAY_ExclusionSpace * b, size_t * visits) {
  size_t n = glay_exclusions_count(a);
  if (a == b) {
    return true;
  }
  if (n != glay_exclusions_count(b) || (a ? a->marks : 0) != (b ? b->marks : 0) || glay__exclusions_hash(a) != glay__exclusions_hash(b)) {
    return false;
  }
  for (int side = 0; a && b && side < 2; side++) {
    if (glay_unit_cmp(a->rest[side].high, b->rest[side].high) != 0 || glay_unit_cmp(a->rest[side].edge, b->rest[side].edge) != 0) {
      return false;
    }
  }
  return n == 0 || list_equal(a->list, b->list, a->level, n, visits);
}

bool glay_exclusions_equal(const GLAY_ExclusionSpace * a, const GLAY_ExclusionSpace * b) {
  return glay__exclusions_same(a, b, NULL);
}

GLAY_Unit glay__exclusions_last_top(const GLAY_ExclusionSpace * space) {
  return space ? space->last_top : glay_unit_min();
}

static GLAY_Unit lowest(const GLAY_Unit bottom[2], unsigned sides) {
  GLAY_Unit end = glay_unit_min();
  if (sides & GLAY_EXCLUSION_SIDE_START) {
    end = glay_unit_max_of(end, bottom[GLAY_EXCLUSION_INLINE_START]);
  }
  if (sides & GLAY_EXCLUSION_SIDE_END) {
    end = glay_unit_max_of(end, bottom[GLAY_EXCLUSION_INLINE_END]);
  }
  return end;
}

GLAY_Unit glay__exclusions_end(const GLAY_ExclusionSpace * space, unsigned sides) {
  return space ? lowest(space->bottom, sides) : glay_unit_min();
}

GLAY_Unit glay__exclusions_letters_end(const GLAY_ExclusionSpace * space, unsigned sides) {
  return space ? lowest(space->letter, sides) : glay_unit_min();
}

size_t glay__exclusions_in_band(const GLAY_ExclusionSpace * space, size_t from, GLAY_Unit top, GLAY_Unit block_size,
    size_t * visits) {
  size_t n = glay_exclusions_count(space);
  return from >= n ? n : list_in_band(space->list, space->level, n, from, top, band_end(top, block_size), visits);
}

void glay__exclusions_room(const GLAY_ExclusionSpace * space, GLAY_Unit top, GLAY_Unit block_size, GLAY_ExclusionRoom * out,
    size_t * visits) {
  const Step * steps = space ? space->steps : NULL;
  GLAY_Unit one = glay_unit_from_raw(1, NULL);
  GLAY_Unit reach = glay_unit_sub(glay_unit_max_of(block_size, one), one, NULL); /* from the top to the last position */
  Stretch first = stretch_at(steps, top, visits);
  Stretch last = glay_unit_cmp(reach, glay_unit_zero()) > 0 ? stretch_at(steps, glay_unit_add(top, reach, NULL), visits) : first;
  Room r = first.room;
  if (first.ends && glay_unit_cmp(first.from, last.from) != 0) {
    steps_room(steps, first.to, band_end(top, block_size), false, false, room_all(), &r, visits);
  }
  out->start = r.start;
  out->end = r.end;
  /* The band's first and last positions each stay in their stretch. An end that is not there is no bound, which
     subtracting from it would make it. */
  out->same_from = first.from;
  if (last.starts) {
    out->same_from = glay_unit_max_of(out->same_from, glay_unit_sub(last.from, reach, NULL));
  }
  out->same_to = first.ends ? glay_unit_sub(first.to, one, NULL) : glay_unit_max();
  if (last.ends) {
    out->same_to = glay_unit_min_of(out->same_to, glay_unit_sub(glay_unit_sub(last.to, one, NULL), reach, NULL));
  }
}

/* glay__exclusions_line_room(); true when an exclusion with a contour takes up a position of the band. */
static bool line_room(const GLAY_ExclusionSpace * space, GLAY_Unit top, GLAY_Unit block_size, GLAY_ExclusionRoom * out,
    size_t * visits) {
  GLAY_Unit band = glay_unit_max_of(block_size, glay_unit_zero());
  Room r = room_all();
  bool shaped = false;
  glay__exclusions_room(space, top, block_size, out, visits);
  if (!space || !space->shaped) {
    return false;
  }
  for (size_t i = 0; (i = glay__exclusions_in_band(space, i, top, block_size, visits)) < space->count; i++) {
    const GLAY_Exclusion * e = glay_exclusions_at(space, i);
    GLAY_Unit from = e->rect.offset.inline_offset, to = glay_unit_add(from, e->rect.size.inline_size, NULL);
    bool start = e->side == GLAY_EXCLUSION_INLINE_START;
    shaped = shaped || e->shape;
    if (start ? glay_unit_cmp(to, r.start) <= 0 : glay_unit_cmp(from, r.end) >= 0) {
      continue; /* its margin box reaches no further than another one's area, so its own area does not either */
    }
    if (e->shape) {
      GLAY_Unit at = glay_unit_sub(top, e->rect.offset.block_offset, NULL);
      GLAY_ShapeRoom area = glay__shape_room(e->shape, at, glay_unit_add(at, band, NULL));
      if (visits) {
        *visits += area.steps;
      }
      if (!area.any) {
        continue;
      }
      from = glay_unit_add(from, area.line_left, NULL);
      to = glay_unit_sub(to, area.line_right, NULL);
    }
    if (start) {
      r.start = glay_unit_max_of(r.start, to);
    }
    else {
      r.end = glay_unit_min_of(r.end, from);
    }
  }
  if (shaped) {
    out->start = r.start;
    out->end = r.end;
    out->same_from = out->same_to = top;
  }
  return shaped;
}

void glay__exclusions_line_room(const GLAY_ExclusionSpace * space, GLAY_Unit top, GLAY_Unit block_size,
    GLAY_ExclusionRoom * out, size_t * visits) {
  (void)line_room(space, top, block_size, out, visits);
}

/* Whether the room takes `width` between the edges of the containing block, or has nothing that a line could go below. */
static bool line_fits(const GLAY_ExclusionRoom * room, GLAY_Unit start, GLAY_Unit end, GLAY_Unit width) {
  GLAY_Unit from = glay_unit_max_of(room->start, start), to = glay_unit_min_of(room->end, end);
  return (glay_unit_cmp(from, start) == 0 && glay_unit_cmp(to, end) == 0) ||
      (glay_unit_cmp(from, to) <= 0 && glay_unit_cmp(glay_unit_sub(to, from, NULL), width) >= 0);
}

bool glay__exclusions_line_fit(const GLAY_ExclusionSpace * space, GLAY_Unit top, const GLAY_LogicalRect * content,
    GLAY_LogicalSize line, size_t most, GLAY_Unit * next, size_t * visits) {
  GLAY_Unit one = glay_unit_from_raw(1, NULL), start = content->offset.inline_offset;
  GLAY_Unit end = glay_unit_add(start, content->size.inline_size, NULL);
  GLAY_Unit width = glay_unit_max_of(line.inline_size, one), size = glay_unit_max_of(line.block_size, glay_unit_zero());
  /* Half the line's height, in whole px. */
  int32_t half = glay_unit_to_raw(size) / (2 * GLAY_UNIT_PER_PX), jump = half;
  GLAY_ExclusionRoom room;
  size_t spent = 0;
  bool wide = glay_unit_cmp(width, content->size.inline_size) > 0, shaped, ok = true;
  /* A line of no height that is wider than the content box goes below the floats all the same, those it starts level with too. */
  size = wide ? glay_unit_max_of(size, one) : size;
  shaped = line_room(space, top, size, &room, &spent);
  *next = top;
  if (glay_unit_cmp(glay_unit_max_of(room.start, start), start) == 0 && glay_unit_cmp(glay_unit_min_of(room.end, end), end) == 0 && wide) {
    shaped = false; /* nothing beside it, and wider than the content box: no lower place has more room */
  }
  else if (!shaped) {
    *next = glay_unit_cmp(room.same_to, glay_unit_max()) < 0 ? glay_unit_add(room.same_to, one, NULL) : top;
  }
  while (shaped) {
    GLAY_Unit px = glay_unit_from_px_int(1, NULL);
    if (jump > 0) {
      /* Of the lines that start 1 to `jump` px down, each has the band from the last one's top to the first one's bottom in it. */
      GLAY_Unit by = glay_unit_from_px_int(jump, NULL), last = glay_unit_add(*next, by, NULL);
      if (line_room(space, last, glay_unit_sub(glay_unit_add(size, px, NULL), by, NULL), &room, &spent) &&
          !line_fits(&room, start, end, width)) {
        *next = last;
        jump = jump < half ? jump * 2 < half ? jump * 2 : half : half;
      }
      else {
        jump /= 2;
      }
    }
    else {
      GLAY_Unit was = *next;
      *next = glay_unit_add(*next, px, NULL);
      shaped = line_room(space, *next, size, &room, &spent);
      if (line_fits(&room, start, end, width) || glay_unit_cmp(was, *next) == 0) {
        break;
      }
      jump = half ? 1 : 0;
    }
    if (spent > most) {
      ok = false;
      break;
    }
  }
  if (visits) {
    *visits += spent;
  }
  return ok;
}

/* What a box needs of the room beside it. Put against the inline-start side it starts at the containing block's edge or
   where the floats there end, the further of the two, and
   - ends by the containing block's other edge, unless it starts at its own;
   - ends by where the inline-end floats start.
   A box that starts at one of two places ends by a line if it would from both, which gives a bound for each. */
static Need need_of(const GLAY_ExclusionFit * fit) {
  Need n;
  GLAY_Unit from_start = glay_unit_add(fit->inline_start, fit->size.inline_size, NULL);
  GLAY_Unit from_end = glay_unit_sub(fit->inline_end, fit->size.inline_size, NULL);
  n.width = fit->size.inline_size;
  if (fit->side == GLAY_EXCLUSION_INLINE_START) {
    n.start = glay_unit_max_of(fit->inline_start, from_end);
    n.end = from_start;
  }
  else {
    n.end = glay_unit_min_of(fit->inline_end, from_start);
    n.start = from_end;
  }
  return n;
}

GLAY_Unit glay__exclusions_fit(const GLAY_ExclusionSpace * space, const GLAY_ExclusionFit * fit, size_t * visits) {
  const Step * steps = space ? space->steps : NULL;
  Need need = need_of(fit);
  GLAY_Unit one = glay_unit_from_raw(1, NULL);
  GLAY_Unit y = fit->top;
  for (;;) {
    GLAY_Unit end = band_end(y, fit->size.block_size);
    GLAY_Unit from = y, next = y;
    Room r = stretch_at(steps, y, visits).room;
    GLAY_Unit lo = glay_unit_add(y, one, NULL);
    if (glay_unit_cmp(lo, end) < 0) {
      steps_room(steps, lo, end, false, false, room_all(), &r, visits);
    }
    if (room_fits(&need, r)) {
      return y;
    }
    /* Each stretch where the box does not fit by itself has to be passed whole, so the last of them. Where it fits in
       each and not in all together, one of the floats beside it has to end, so the next change is the next to try. */
    if (glay_unit_cmp(lo, end) < 0) {
      (void)steps_last_unfit(steps, lo, end, &need, room_all(), &from, visits);
    }
    if (!steps_next_fit(steps, from, &need, room_all(), &next, visits)) {
      return y; /* not reached: after the last change there are no floats, and there any box fits */
    }
    y = next;
  }
}
