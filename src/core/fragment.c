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
 * Break tokens, fragments, and layout and measure results (fragment.h).
 *
 * Each is one allocation with an atomic reference count. A token or fragment whose count
 * reaches zero is put on a list threaded through its own `next_free` field, and the list is
 * drained in a loop that drops each child's reference in turn, so freeing a tree takes no
 * C stack proportional to its depth and no allocation.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/geometry.h>

#include "../flow/placed.h"
#include "../flow/subgrid.h"
#include "box_internal.h"
#include "../flow/wrap.h"
#include "fragment_internal.h"

#include <ghoti.io/math/basic.h>

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
}

static const GLAY_Allocator * pick(const GLAY_Allocator * allocator) {
  return allocator ? allocator : glay_allocator_default();
}

static bool negative(GLAY_Unit u) {
  return glay_unit_cmp(u, glay_unit_zero()) < 0;
}

static bool flow_valid(const GMARK_CSS_Flow * flow) {
  return (int)flow->writing_mode >= (int)GMARK_CSS_WRITING_MODE_HORIZONTAL_TB &&
      (int)flow->writing_mode <= (int)GMARK_CSS_WRITING_MODE_SIDEWAYS_LR &&
      ((int)flow->direction == (int)GMARK_CSS_DIRECTION_LTR || (int)flow->direction == (int)GMARK_CSS_DIRECTION_RTL) &&
      (int)flow->text_orientation >= (int)GMARK_CSS_TEXT_ORIENTATION_MIXED &&
      (int)flow->text_orientation <= (int)GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
}

/* ---- break token ---- */

struct GLAY_BreakToken {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * box; /* only to compare with: it may be gone */
  uint64_t serial;      /* its glay__box_serial() when the token was made */
  GLAY_Unit consumed;
  size_t data_size;
  size_t child_count;
  GLAY_BreakToken * next_free;
  bool before, rest, finished, ended, positioned;
  bool holds; /* `held` is not NULL, here or in a child */
  GLAY_BreakCause cause;
  GLAY_BreakWish wish;
  void * record;
  void (*record_ref)(void * record);
  void (*record_unref)(void * record);
  void * held;
  void (*held_unref)(void * held);
  unsigned char * data;
  GLAY_BreakToken * children[]; /* then the data bytes */
};

GLAY_Result glay_break_token_create(const GLAY_Allocator * allocator, const GLAY_BreakTokenInit * init,
    GLAY_BreakToken ** out, GLAY_Error * error) {
  GLAY_BreakToken * t;
  size_t i;
  size_t bytes;
  size_t data_size = init ? init->data_size : 0;
  size_t child_count = init ? init->child_count : 0;
  GLAY_BreakToken * const * children = init ? init->children : NULL;
  if (!init || !init->box || !out || (data_size && !init->data) || (child_count && !children) ||
      negative(init->consumed_block_size)) {
    fail(error, GLAY_ERR_INVALID, "A break token needs a box, somewhere to go, a non-negative consumed size, and its data and children when it has sizes for them", NULL);
    return GLAY_ERR_INVALID;
  }
  if (init->before && glay_unit_cmp(init->consumed_block_size, glay_unit_zero()) != 0) {
    fail(error, GLAY_ERR_INVALID, "A box that broke before it started has consumed nothing", "before");
    return GLAY_ERR_INVALID;
  }
  if (init->rest && !init->before) {
    fail(error, GLAY_ERR_INVALID, "Only floats that have not started wait together", "rest");
    return GLAY_ERR_INVALID;
  }
  if (init->before && init->ended) {
    fail(error, GLAY_ERR_INVALID, "A box that broke before it started has not ended", "ended");
    return GLAY_ERR_INVALID;
  }
  if ((int)init->cause < (int)GLAY_BREAK_CAUSE_ROOM || (int)init->cause > (int)GLAY_BREAK_CAUSE_SLICE_END) {
    fail(error, GLAY_ERR_INVALID, "A break token's cause is outside the enumeration", "cause");
    return GLAY_ERR_INVALID;
  }
  if (init->record && (!init->record_ref || !init->record_unref)) {
    fail(error, GLAY_ERR_INVALID, "A break token's record needs the functions that count it", "record");
    return GLAY_ERR_INVALID;
  }
  if (init->held && (!init->held_ref || !init->held_unref || init->before)) {
    fail(error, GLAY_ERR_INVALID, "The positioned boxes a break token holds need the functions that count them, and a box that has started", "held");
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < child_count; i++) {
    if (!children[i]) {
      fail(error, GLAY_ERR_INVALID, "A break token's child is NULL", "children");
      return GLAY_ERR_INVALID;
    }
  }
  if (child_count > (SIZE_MAX - sizeof(GLAY_BreakToken)) / sizeof(GLAY_BreakToken *) ||
      data_size > SIZE_MAX - sizeof(GLAY_BreakToken) - child_count * sizeof(GLAY_BreakToken *)) {
    fail(error, GLAY_ERR_OOM, "The break token is too large to allocate", NULL);
    return GLAY_ERR_OOM;
  }
  allocator = pick(allocator);
  bytes = sizeof(GLAY_BreakToken) + child_count * sizeof(GLAY_BreakToken *) + data_size;
  t = (GLAY_BreakToken *)allocator->malloc_fn(allocator->ctx, bytes);
  if (!t) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a break token", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&t->refs, 1);
  t->allocator = allocator;
  t->box = init->box;
  t->serial = glay__box_serial(init->box);
  t->consumed = init->consumed_block_size;
  t->before = init->before;
  t->rest = init->rest;
  t->finished = init->finished;
  t->ended = init->ended;
  t->cause = init->cause;
  memset(&t->wish, 0, sizeof t->wish);
  if (init->cause != GLAY_BREAK_CAUSE_ROOM) {
    t->wish = init->wish;
  }
  t->record = init->record;
  t->record_ref = init->record_ref;
  t->record_unref = init->record_unref;
  if (t->record) {
    init->record_ref(t->record);
  }
  t->held = init->held;
  t->held_unref = init->held_unref;
  if (t->held) {
    init->held_ref(t->held);
  }
  t->positioned = init->finished && init->ended && (init->held || child_count);
  t->holds = init->held != NULL;
  t->data_size = data_size;
  t->child_count = child_count;
  t->next_free = NULL;
  t->data = (unsigned char *)&t->children[child_count];
  for (i = 0; i < child_count; i++) {
    t->children[i] = glay_break_token_ref(children[i]);
    t->positioned = t->positioned && children[i]->positioned;
    t->holds = t->holds || children[i]->holds;
  }
  if (data_size) {
    memcpy(t->data, init->data, data_size);
  }
  *out = t;
  return GLAY_OK;
}

GLAY_BreakToken * glay_break_token_ref(GLAY_BreakToken * token) {
  if (token) {
    gcu_atomic_size_fetch_add(&token->refs, 1);
  }
  return token;
}

void glay_break_token_unref(GLAY_BreakToken * token) {
  GLAY_BreakToken * list;
  if (!token || gcu_atomic_size_fetch_sub(&token->refs, 1) != 1) {
    return;
  }
  token->next_free = NULL;
  list = token;
  while (list) {
    GLAY_BreakToken * t = list;
    size_t i;
    list = t->next_free;
    for (i = 0; i < t->child_count; i++) {
      GLAY_BreakToken * c = t->children[i];
      if (gcu_atomic_size_fetch_sub(&c->refs, 1) == 1) {
        c->next_free = list;
        list = c;
      }
    }
    if (t->record) {
      t->record_unref(t->record);
    }
    if (t->held) {
      t->held_unref(t->held);
    }
    t->allocator->free_fn(t->allocator->ctx, t);
  }
}

bool glay__break_token_of(const GLAY_BreakToken * token, const GLAY_Box * box) {
  return token->box == box && token->serial == glay__box_serial(box) && !glay__box_outdated(box);
}

void glay__break_token_hold(GLAY_BreakToken * token, void * held, void (*ref)(void * held), void (*unref)(void * held)) {
  ref(held);
  if (token->held) {
    token->held_unref(token->held);
  }
  token->held = held;
  token->holds = true;
  token->held_unref = unref;
  token->positioned = token->positioned || (token->finished && token->ended && !token->child_count);
}

const GLAY_Box * glay_break_token_box(const GLAY_BreakToken * token) {
  return token->box;
}

GLAY_Unit glay_break_token_consumed_block_size(const GLAY_BreakToken * token) {
  return token->consumed;
}

const void * glay_break_token_data(const GLAY_BreakToken * token, size_t * size) {
  if (size) {
    *size = token->data_size;
  }
  return token->data_size ? token->data : NULL;
}

size_t glay_break_token_child_count(const GLAY_BreakToken * token) {
  return token->child_count;
}

const GLAY_BreakToken * glay_break_token_child(const GLAY_BreakToken * token, size_t index) {
  return index < token->child_count ? token->children[index] : NULL;
}

bool glay_break_token_before(const GLAY_BreakToken * token) {
  return token->before;
}

bool glay_break_token_rest(const GLAY_BreakToken * token) {
  return token->rest;
}

bool glay_break_token_finished(const GLAY_BreakToken * token) {
  return token->finished;
}

bool glay_break_token_ended(const GLAY_BreakToken * token) {
  return token->ended;
}

GLAY_BreakCause glay_break_token_cause(const GLAY_BreakToken * token) {
  return token->cause;
}

GLAY_BreakWish glay_break_token_wish(const GLAY_BreakToken * token) {
  return token->wish;
}

const void * glay_break_token_record(const GLAY_BreakToken * token) {
  return token->record;
}

const void * glay_break_token_held(const GLAY_BreakToken * token) {
  return token->held;
}

bool glay_break_token_positioned(const GLAY_BreakToken * token) {
  return token->positioned;
}

/* Two tokens, all but what they were made of and their children: whether they are at the same place in the same box. */
static bool token_place(const GLAY_BreakToken * a, const GLAY_BreakToken * b) {
  return a->box == b->box && glay_unit_cmp(a->consumed, b->consumed) == 0 && a->before == b->before && a->rest == b->rest &&
      a->finished == b->finished && a->ended == b->ended && a->cause == b->cause && a->wish.force == b->wish.force && a->wish.avoid == b->wish.avoid &&
      a->wish.side == b->wish.side && a->child_count == b->child_count && a->data_size == b->data_size &&
      (a->data_size == 0 || memcmp(a->data, b->data, a->data_size) == 0);
}

static bool token_same(void * user, const GLAY_BreakToken * a, const GLAY_BreakToken * b) {
  (void)user;
  return a->serial == b->serial && a->record == b->record && a->held == b->held && token_place(a, b);
}

/* Whether `pair` holds of two tokens and of their children, pair by pair; a token and itself always are. */
static bool token_pairs(const GLAY_BreakToken * a, const GLAY_BreakToken * b,
    bool (*pair)(void * user, const GLAY_BreakToken * a, const GLAY_BreakToken * b), void * user) {
  typedef struct Pair {
    const GLAY_BreakToken * a;
    const GLAY_BreakToken * b;
  } Pair;
  const GLAY_Allocator * allocator = a ? a->allocator : NULL;
  Pair * stack = NULL;
  size_t count = 0, capacity = 0;
  bool same = true;
  if (!a || !b) {
    return a == b;
  }
  /* The last child is gone on with in place and the others wait on the stack, so a chain of single children takes none. */
  for (;;) {
    if (a != b) {
      size_t n = a->child_count;
      if (!pair(user, a, b)) {
        same = false;
        break;
      }
      if (n > 1 && n - 1 > capacity - count) {
        size_t want = count + (n - 1) > capacity * 2 ? count + (n - 1) : capacity * 2;
        Pair * grown = want > SIZE_MAX / sizeof *stack ? NULL :
            (Pair *)allocator->realloc_fn(allocator->ctx, stack, want * sizeof *stack);
        if (!grown) {
          same = false;
          break;
        }
        stack = grown;
        capacity = want;
      }
      for (size_t i = 0; i + 1 < n; i++) {
        stack[count].a = a->children[i];
        stack[count++].b = b->children[i];
      }
      if (n) {
        const GLAY_BreakToken * last = b->children[n - 1];
        a = a->children[n - 1];
        b = last;
        continue;
      }
    }
    if (!count) {
      break;
    }
    count--;
    a = stack[count].a;
    b = stack[count].b;
  }
  allocator->free_fn(allocator->ctx, stack);
  return same;
}

bool glay_break_token_equal(const GLAY_BreakToken * a, const GLAY_BreakToken * b) {
  return token_pairs(a, b, token_same, NULL);
}

typedef struct Stands {
  GLAY_TokenStands stands;
  void * user;
} Stands;

static bool token_stands(void * user, const GLAY_BreakToken * a, const GLAY_BreakToken * b) {
  const Stands * s = (const Stands *)user;
  /* (The positioned boxes that a token holds have tokens of their own, with records of the layout they were made in: they are not compared.) */
  return !a->held && !b->held && token_place(a, b) && s->stands(s->user, b);
}

bool glay__break_token_stands(const GLAY_BreakToken * was, const GLAY_BreakToken * now, GLAY_TokenStands stands, void * user) {
  Stands s = {stands, user};
  return token_pairs(was, now, token_stands, &s);
}

/* `t` alone, of its box as it is now, with references to the children it has. */
static GLAY_BreakToken * token_copy(const GLAY_BreakToken * t) {
  const size_t bytes = sizeof(GLAY_BreakToken) + t->child_count * sizeof(GLAY_BreakToken *) + t->data_size;
  GLAY_BreakToken * c = (GLAY_BreakToken *)t->allocator->malloc_fn(t->allocator->ctx, bytes);
  if (!c) {
    return NULL;
  }
  memcpy(c, t, bytes);
  gcu_atomic_size_init(&c->refs, 1);
  c->serial = glay__box_serial(t->box);
  c->next_free = NULL;
  c->data = (unsigned char *)&c->children[c->child_count];
  if (c->record) {
    c->record_ref(c->record);
  }
  for (size_t i = 0; i < c->child_count; i++) {
    glay_break_token_ref(c->children[i]);
  }
  return c;
}

bool glay__break_token_holds(const GLAY_BreakToken * token) {
  return token->holds;
}

GLAY_Result glay__break_token_renew(const GLAY_BreakToken * token, GLAY_BreakToken ** out, GLAY_Error * error) {
  GLAY_BreakToken * top = token_copy(token), * todo = top;
  /* The copies whose children are still the old ones wait on a list through `next_free`. */
  while (todo) {
    GLAY_BreakToken * t = todo;
    todo = t->next_free;
    t->next_free = NULL;
    for (size_t i = 0; i < t->child_count; i++) {
      GLAY_BreakToken * c = token_copy(t->children[i]);
      if (!c) {
        glay_break_token_unref(top);
        top = NULL;
        todo = NULL;
        break;
      }
      glay_break_token_unref(t->children[i]);
      t->children[i] = c;
      c->next_free = todo;
      todo = c;
    }
  }
  if (!top) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a break token", NULL);
    return GLAY_ERR_OOM;
  }
  *out = top;
  return GLAY_OK;
}

GLAY_Result glay__break_token_move(const GLAY_BreakToken * token, GLAY_TokenMove move, void * user, GLAY_BreakToken ** out, GLAY_Error * error) {
  /* The copies whose children are still the old ones, with the box each was of. */
  typedef struct Moved {
    GLAY_BreakToken * copy;
    const GLAY_Box * was;
  } Moved;
  const GLAY_Allocator * a = token->allocator;
  GLAY_BreakToken * top = token_copy(token);
  Moved * todo = NULL;
  size_t count = 0, cap = 0;
  bool oom = !top;
  *out = NULL;
  if (top && (top->box = move(user, token, NULL, NULL, top->data)) != NULL) {
    top->serial = glay__box_serial(top->box);
    if ((oom = !(todo = (Moved *)a->malloc_fn(a->ctx, 16 * sizeof *todo))) == false) {
      cap = 16;
      todo[count++] = (Moved){top, token->box};
    }
  }
  else {
    glay_break_token_unref(top);
    top = NULL;
  }
  while (count && top && !oom) {
    const Moved t = todo[--count];
    for (size_t i = 0; i < t.copy->child_count && top; i++) {
      const GLAY_BreakToken * old = t.copy->children[i];
      GLAY_BreakToken * c = token_copy(old);
      const GLAY_Box * box = c ? move(user, old, t.was, t.copy->box, c->data) : NULL;
      if (box && count == cap) {
        Moved * grown = cap > SIZE_MAX / sizeof *grown / 2 ? NULL : (Moved *)a->realloc_fn(a->ctx, todo, cap * 2 * sizeof *grown);
        cap = grown ? cap * 2 : cap;
        todo = grown ? grown : todo;
        oom = !grown;
      }
      oom = oom || !c;
      if (!box || oom) {
        glay_break_token_unref(c);
        glay_break_token_unref(top);
        top = NULL;
        break;
      }
      todo[count++] = (Moved){c, old->box};
      c->box = box;
      c->serial = glay__box_serial(box);
      t.copy->children[i] = c;
      glay_break_token_unref((GLAY_BreakToken *)glay__mutable(old));
    }
  }
  a->free_fn(a->ctx, todo);
  if (oom) {
    glay_break_token_unref(top);
    fail(error, GLAY_ERR_OOM, "Out of memory making a break token", NULL);
    return GLAY_ERR_OOM;
  }
  *out = top;
  return GLAY_OK;
}

/* ---- fragment ---- */

typedef struct Child {
  GLAY_Fragment * fragment;
  GLAY_LogicalOffset offset;
  bool suppressed; /* visually suppressed (CSS Overflow 4): no part in the parent's overflow */
  bool fixed;      /* fixed to the viewport: it does not scroll with it */
  bool unscrolled; /* it does not scroll with its parent, nor is it clipped by it: a fieldset's rendered legend */
  bool clamped;    /* a float in a line-clamp container (glay__fragment_builder_set_child_clamped()) */
  bool again;      /* earlier pages show it too (glay__fragment_builder_set_child_again()) */
  bool sliced;     /* and what lies before its parent's start is theirs alone (glay__fragment_builder_set_child_sliced()) */
  GLAY_UsedEdges used; /* what the parent's layout used to place it (glay__fragment_child_used()) */
  GLAY_Unit shift;     /* glay__fragment_builder_set_child_shift() */
  const GLAY_Box * within; /* glay__fragment_builder_set_child_within() */
} Child;

/* A sticky mark, shared by the entries made of it (a list is copied into each ancestor's). */
typedef struct Mark {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_StickyMark m;
} Mark;

/* A rectangle physical in a fragment's border box: from its top-left corner. */
typedef struct Area {
  GLAY_Unit x, y, width, height;
} Area;

enum { AXIS_X = 1, AXIS_Y = 2 };

/* One sticky box, or one that goes with one, below a fragment. */
typedef struct Sticky {
  size_t child;       /* the child of the fragment it is, or is in */
  size_t inner;       /* its entry in that child's list; SIZE_MAX: the child itself */
  size_t parent;      /* the entry of this list it is inside or follows, whose shift it has too; SIZE_MAX: none */
  Mark * mark;        /* NULL: it follows `parent` and has no constraint of its own */
  uint8_t pending;    /* the axes no scroll container below has resolved (AXIS_*) */
  size_t group;       /* the first entry of this list for the same box (an inline box's fragments on its lines, which move
                         as one), whose `box` covers them all; SIZE_MAX: none, or it is that one */
  uint8_t claimed;    /* the axes this fragment, a scroll container's, resolves */
  bool own_content;   /* `containing` is this fragment's own content box, set as it was sealed */
  bool follows;       /* `parent` is not a fragment it is inside: a sibling it is in (an inline box's fragment on its
                         line), an inline box it is in, or an earlier entry of the same fragment */
  bool interim;       /* a later entry of the same fragment has its shift too: this one is not reported */
  const GLAY_Box * as; /* the inline box this is a piece of, where the fragment is another box's; NULL: its own */
  bool contained;     /* `containing` is set */
  bool inside;        /* it is in the fragment of an entry of this list, by itself or by what it follows */
  bool held;          /* what it is in lies in `containing` and does not move that: a sticky part of a table in another */
  size_t mover;       /* `held`: the entry that does move `containing`, with all in it; SIZE_MAX: none */
  bool fixed;         /* it is in a child fixed to the viewport, which scrolling the viewport does not move */
  Area box, containing;
  bool set[4];        /* the insets against this fragment's scrollport, where it claims an axis */
  GLAY_Unit inset[4];
} Sticky;

/* Shared by a fragment and its copies. */
typedef struct StickyList {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t count;
  Sticky e[];
} StickyList;

/* A child of a builder that is sticky, or goes with a sticky box. With a `mark`, it is that box's, or a piece of the
   inline box `box`; with none, it follows child `of`, or with `of` SIZE_MAX all the pieces of the inline box `box`. */
typedef struct Marked {
  size_t child, of;
  Mark * mark;
  const GLAY_Box * box;
} Marked;

static void mark_unref(Mark * m) {
  if (m && gcu_atomic_size_fetch_sub(&m->refs, 1) == 1) {
    m->m.release(m->m.data);
    m->allocator->free_fn(m->allocator->ctx, m);
  }
}

static void marked_release(GLAY_FragmentBuilder * builder);
static const GLAY_Fragment * sticky_fragment(const GLAY_Fragment * f, size_t index);
static GLAY_Result marked_add(GLAY_FragmentBuilder * builder, size_t child, size_t of, Mark * mark, const GLAY_Box * box, GLAY_Error * error);
static bool sticky_gather(const GLAY_FragmentBuilder * builder, GLAY_Fragment * f, GLAY_Result * r, GLAY_Error * error);

static void sticky_unref(StickyList * l) {
  if (l && gcu_atomic_size_fetch_sub(&l->refs, 1) == 1) {
    for (size_t i = 0; i < l->count; i++) {
      mark_unref(l->e[i].mark);
    }
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

/* What few fragments have: a scroll container's, a fieldset's and a transformed box's. It is in the fragment's own block,
   after its children, where the fragment has any of them; one that has none points at rare_none, which is never written. */
typedef struct FragmentRare {
  GLAY_FragmentScroll scroll;
  GLAY_FragmentFieldset fieldset;
  GLAY_FragmentTransform transform, perspective;
} FragmentRare;

static const FragmentRare rare_none;

struct GLAY_Fragment {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_LogicalSize size;
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  GLAY_LogicalRect overflow;
  GLAY_LogicalRect inflow; /* the overflow before any transform (glay__fragment_inflow()) */
  bool has_content;        /* a block container's content box (glay__fragment_content()) */
  bool has_clamp_edge;     /* a line-clamp container's (glay__fragment_clamp_edge()) */
  GLAY_Unit clamp_edge;
  GLAY_LogicalRect content;
  bool has_padding;        /* a box's used padding (glay__fragment_padding()) */
  GLAY_Unit padding[4];
  bool has_scroll;
  bool has_transform, has_perspective;
  bool has_fieldset; /* a fieldset with a rendered legend */
  const FragmentRare * rare; /* never NULL */
  bool preserve_3d;        /* its used transform-style is preserve-3d (glay__fragment_builder_set_preserve_3d()) */
  bool has_bare;           /* a line's own extent, without its children (glay__fragment_builder_set_bare()) */
  GLAY_LogicalRect bare;
  bool clamped;
  GLAY_FragmentPart part;
  GLAY_Unit consumed; /* the block size of the box before it */
  uint8_t unrepeated; /* glay_fragment_builder_set_unrepeated_edges(): 1 for the block-start edge, 2 for the block-end one */
  GLAY_BreakToken * break_token;
  void * attachment;               /* internal data a mode keeps reachable from the fragment (fragment_internal.h) */
  void (*release)(void * attachment);
  GLAY_FragmentMotion * motion;    /* a box with an offset path's (owned unless `base`) */
  GLAY_FragmentGaps * gaps;        /* its gaps (gaps.h), NULL none; owned unless `base` */
  GLAY_FragmentTable * table;      /* its table record (table.h), as `gaps` */
  GLAY_FragmentFrameset * frameset; /* its frameset record (frameset.h), as `gaps` */
  GLAY_FragmentRegion * region;    /* a region's (fragment_internal.h), as `gaps` */
  bool region_inside;              /* this fragment or one in it has such a record */
  GLAY_FragmentMath * math;        /* a math box's graphical items (math.h), as `gaps` */
  GLAY_FragmentTracks * tracks;    /* a grid container's (owned unless `base`) */
  GLAY_SubgridAsks * asks;         /* a subgrid's answer to its parent (counted unless `base`) */
  GLAY_SubgridRows * rows;         /* and which of the rows it shares are in it, as `asks` */
  GLAY_Fragment * base;            /* a placed copy's original, which owns the attachment and the motion parts */
  bool motion_inside;              /* a child has motion parts, or one in it has */
  bool judge, judge_inside;        /* a line to judge again once its block has placed it; one in it is */
  bool clamped_inside;             /* this fragment or one in it is clamped */
  uint64_t count;                  /* the fragments of the tree from this one down, saturating */
  StickyList * sticky;             /* the sticky boxes below it; NULL none */
  GLAY_Fragment * next_free;
  size_t child_count;
  Child children[];
};

_Static_assert(_Alignof(FragmentRare) <= _Alignof(Child), "the rare part of a fragment follows its children");

/* The bytes of a fragment of `children` children, with or without a rare part; and where that part is in one that has it. */
static size_t fragment_bytes(size_t children, bool rare) {
  return sizeof(GLAY_Fragment) + children * sizeof(Child) + (rare ? sizeof(FragmentRare) : 0);
}

static FragmentRare * own_rare(GLAY_Fragment * f) {
  return (FragmentRare *)(void *)(f->children + f->child_count);
}

struct GLAY_FragmentBuilder {
  bool oom; /* the children's overflow could not be walked for want of memory: finishing fails */
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_LogicalSize size;
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  GLAY_LogicalRect overflow;
  bool has_overflow;
  GLAY_LogicalRect inflow;
  bool has_inflow;
  bool has_content;
  bool has_clamp_edge;
  GLAY_Unit clamp_edge;
  GLAY_LogicalRect content;
  bool has_padding;
  GLAY_Unit padding[4];
  bool has_scroll;
  GLAY_FragmentScroll scroll;
  bool has_transform, has_perspective;
  bool has_fieldset; /* a fieldset with a rendered legend */
  GLAY_FragmentFieldset fieldset;
  GLAY_FragmentTransform transform, perspective;
  bool preserve_3d;
  bool has_bare;
  GLAY_LogicalRect bare;
  bool clamped;
  GLAY_FragmentPart part;
  GLAY_Unit consumed;
  uint8_t unrepeated;
  GLAY_BreakToken * break_token;
  void * attachment;
  void (*release)(void * attachment);
  GLAY_FragmentMotion * motion;
  GLAY_FragmentGaps * gaps;
  GLAY_FragmentTable * table;
  GLAY_FragmentFrameset * frameset;
  GLAY_FragmentRegion * region;
  GLAY_FragmentMath * math;
  GLAY_FragmentTracks * tracks;
  GLAY_SubgridAsks * asks;
  GLAY_SubgridRows * rows;
  bool judge;
  Marked * marked;
  size_t marked_count, marked_capacity;
  bool sticky_containing;
  Child * children;
  size_t child_count;
  size_t child_capacity;
};

void glay__fragment_builder_attach(GLAY_FragmentBuilder * builder, void * attachment, void (*release)(void * attachment)) {
  if (builder->release) {
    builder->release(builder->attachment);
  }
  builder->attachment = attachment;
  builder->release = release;
}

const void * glay__fragment_attachment(const GLAY_Fragment * fragment) {
  return fragment->attachment;
}

GLAY_Result glay_fragment_builder_create(const GLAY_Allocator * allocator, const GLAY_Box * box,
    const GMARK_CSS_Flow * flow, GLAY_FragmentBuilder ** out, GLAY_Error * error) {
  GLAY_FragmentBuilder * b;
  if (!out || !flow || !flow_valid(flow)) {
    fail(error, GLAY_ERR_INVALID, "A fragment builder needs somewhere to go and a writing mode within markup's enumerations", "flow");
    return GLAY_ERR_INVALID;
  }
  allocator = pick(allocator);
  b = (GLAY_FragmentBuilder *)allocator->calloc_fn(allocator->ctx, 1, sizeof(*b));
  if (!b) {
    fail(error, GLAY_ERR_OOM, "Out of memory starting a fragment", NULL);
    return GLAY_ERR_OOM;
  }
  b->allocator = allocator;
  b->box = box;
  b->flow = *flow;
  *out = b;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_set_size(GLAY_FragmentBuilder * builder, GLAY_LogicalSize size, GLAY_Error * error) {
  if (negative(size.inline_size) || negative(size.block_size)) {
    fail(error, GLAY_ERR_INVALID, "A fragment's size is negative", "size");
    return GLAY_ERR_INVALID;
  }
  builder->size = size;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_add_child(GLAY_FragmentBuilder * builder, GLAY_Fragment * child,
    GLAY_LogicalOffset offset, GLAY_Error * error) {
  if (!child) {
    fail(error, GLAY_ERR_INVALID, "A fragment's child is NULL", "child");
    return GLAY_ERR_INVALID;
  }
  if (builder->child_count == builder->child_capacity) {
    size_t grown = builder->child_capacity ? builder->child_capacity * 2 : 4;
    Child * bigger;
    if (grown < builder->child_capacity || grown > (SIZE_MAX - sizeof(GLAY_Fragment) - sizeof(FragmentRare)) / sizeof(Child)) {
      fail(error, GLAY_ERR_OOM, "The fragment has too many children to allocate", NULL);
      return GLAY_ERR_OOM;
    }
    bigger = (Child *)builder->allocator->realloc_fn(builder->allocator->ctx, builder->children, grown * sizeof(Child));
    if (!bigger) {
      fail(error, GLAY_ERR_OOM, "Out of memory adding a child fragment", NULL);
      return GLAY_ERR_OOM;
    }
    builder->children = bigger;
    builder->child_capacity = grown;
  }
  builder->children[builder->child_count].fragment = glay_fragment_ref(child);
  builder->children[builder->child_count].offset = offset;
  builder->children[builder->child_count].suppressed = false;
  builder->children[builder->child_count].fixed = false;
  builder->children[builder->child_count].unscrolled = false;
  builder->children[builder->child_count].again = false;
  builder->children[builder->child_count].clamped = false;
  builder->children[builder->child_count].sliced = false;
  memset(&builder->children[builder->child_count].used, 0, sizeof(GLAY_UsedEdges));
  builder->children[builder->child_count].shift = glay_unit_zero();
  builder->children[builder->child_count].within = NULL;
  builder->child_count++;
  return GLAY_OK;
}

GLAY_Result glay__fragment_builder_copy_child(GLAY_FragmentBuilder * builder, const GLAY_FragmentBuilder * from, size_t index, GLAY_Error * error) {
  const Child * c = &from->children[index];
  const size_t to = builder->child_count;
  GLAY_Result r = glay_fragment_builder_add_child(builder, c->fragment, c->offset, error);
  if (r != GLAY_OK) {
    return r;
  }
  builder->children[to] = *c;
  for (size_t i = 0; i < from->marked_count; i++) {
    const Marked * m = &from->marked[i];
    if (m->child != index || m->of != SIZE_MAX) {
      continue;
    }
    if (m->mark) {
      gcu_atomic_size_fetch_add(&m->mark->refs, 1);
    }
    if ((r = marked_add(builder, to, SIZE_MAX, m->mark, m->box, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

void glay__fragment_builder_replace_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Fragment * fragment) {
  GLAY_Fragment * was = builder->children[index].fragment;
  builder->children[index].fragment = glay_fragment_ref(fragment);
  glay_fragment_unref(was);
}

void glay__fragment_builder_child_margins(const GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit margin[4]) {
  memcpy(margin, builder->children[index].used.margin, sizeof builder->children[index].used.margin);
}

GLAY_Result glay_fragment_builder_suppress_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Error * error) {
  if (!builder || index >= builder->child_count) {
    fail(error, GLAY_ERR_INVALID, "No child of the fragment has that index", "index");
    return GLAY_ERR_INVALID;
  }
  builder->children[index].suppressed = true;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_fix_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Error * error) {
  if (!builder || index >= builder->child_count) {
    fail(error, GLAY_ERR_INVALID, "No child of the fragment has that index", "index");
    return GLAY_ERR_INVALID;
  }
  builder->children[index].fixed = true;
  return GLAY_OK;
}

void glay_fragment_builder_set_baselines(GLAY_FragmentBuilder * builder, GLAY_Baselines baselines) {
  builder->baselines = baselines;
}

void glay__fragment_builder_set_baseline_source(GLAY_FragmentBuilder * builder, GLAY_BaselineSource source) {
  builder->baseline_source = source;
}

GLAY_BaselineSource glay__fragment_baseline_source(const GLAY_Fragment * fragment) {
  return fragment->baseline_source;
}

GLAY_Result glay_fragment_builder_set_overflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect overflow,
    GLAY_Error * error) {
  if (negative(overflow.size.inline_size) || negative(overflow.size.block_size)) {
    fail(error, GLAY_ERR_INVALID, "An overflow rectangle's size is negative", "overflow");
    return GLAY_ERR_INVALID;
  }
  builder->overflow = overflow;
  builder->has_overflow = true;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_set_scroll(GLAY_FragmentBuilder * builder, const GLAY_FragmentScroll * scroll,
    GLAY_Error * error) {
  if (!builder || !scroll) {
    fail(error, GLAY_ERR_INVALID, "Setting a fragment's overflow handling needs a builder and the record", !builder ? "builder" : "scroll");
    return GLAY_ERR_INVALID;
  }
  if (negative(scroll->scrollport.size.inline_size) || negative(scroll->scrollport.size.block_size) ||
      negative(scroll->clip.size.inline_size) || negative(scroll->clip.size.block_size) || negative(scroll->gutter_inline_start) ||
      negative(scroll->gutter_inline_end) || negative(scroll->gutter_block_start) || negative(scroll->gutter_block_end) ||
      negative(scroll->block_start_reach) || negative(scroll->inline_start_reach)) {
    fail(error, GLAY_ERR_INVALID, "A scrollport, an overflow clip edge, a scrollbar gutter or a reach is negative", "scroll");
    return GLAY_ERR_INVALID;
  }
  builder->scroll = *scroll;
  builder->has_scroll = true;
  return GLAY_OK;
}

static bool matrix_finite(const GLAY_FragmentTransform * t) {
  for (int i = 0; i < 16; i++) {
    /* Finite: not NaN, and inside the double range (x - x is NaN for an infinity). */
    if (!(t->m[i] - t->m[i] == 0)) {
      return false;
    }
  }
  return true;
}

static GLAY_Result set_matrix(GLAY_FragmentBuilder * builder, const GLAY_FragmentTransform * t, bool * has,
    GLAY_FragmentTransform * into, const char * field, GLAY_Error * error) {
  if (!builder) {
    fail(error, GLAY_ERR_INVALID, "Setting a fragment's matrix needs a builder", "builder");
    return GLAY_ERR_INVALID;
  }
  if (t && !matrix_finite(t)) {
    fail(error, GLAY_ERR_INVALID, "A fragment's matrix holds a number that is not finite", field);
    return GLAY_ERR_INVALID;
  }
  *has = t != NULL;
  if (t) {
    *into = *t;
  }
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_set_transform(GLAY_FragmentBuilder * builder, const GLAY_FragmentTransform * transform,
    GLAY_Error * error) {
  return set_matrix(builder, transform, builder ? &builder->has_transform : NULL, builder ? &builder->transform : NULL,
      "transform", error);
}

GLAY_Result glay_fragment_builder_set_perspective(GLAY_FragmentBuilder * builder, const GLAY_FragmentTransform * perspective,
    GLAY_Error * error) {
  return set_matrix(builder, perspective, builder ? &builder->has_perspective : NULL, builder ? &builder->perspective : NULL,
      "perspective", error);
}

size_t glay__fragment_builder_child_count(const GLAY_FragmentBuilder * builder) {
  return builder->child_count;
}

bool glay__fragment_builder_child_suppressed(const GLAY_FragmentBuilder * builder, size_t index) {
  return index < builder->child_count && builder->children[index].suppressed;
}

bool glay__fragment_builder_child_fixed(const GLAY_FragmentBuilder * builder, size_t index) {
  return index < builder->child_count && builder->children[index].fixed;
}

const GLAY_Fragment * glay__fragment_builder_child(const GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset * offset) {
  *offset = builder->children[index].offset;
  return builder->children[index].fragment;
}

void glay__logical_rect_union(GLAY_LogicalRect * acc, const GLAY_LogicalRect * r, bool * clamped) {
  GLAY_Unit is = glay_unit_min_of(acc->offset.inline_offset, r->offset.inline_offset);
  GLAY_Unit bs = glay_unit_min_of(acc->offset.block_offset, r->offset.block_offset);
  GLAY_Unit ie = glay_unit_max_of(glay_unit_add(acc->offset.inline_offset, acc->size.inline_size, clamped),
      glay_unit_add(r->offset.inline_offset, r->size.inline_size, clamped));
  GLAY_Unit be = glay_unit_max_of(glay_unit_add(acc->offset.block_offset, acc->size.block_size, clamped),
      glay_unit_add(r->offset.block_offset, r->size.block_size, clamped));
  acc->offset.inline_offset = is;
  acc->offset.block_offset = bs;
  acc->size.inline_size = glay_unit_sub(ie, is, clamped);
  acc->size.block_size = glay_unit_sub(be, bs, clamped);
}

static bool no_area(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_cmp(a, glay_unit_zero()) <= 0 || glay_unit_cmp(b, glay_unit_zero()) <= 0;
}

/* The physical size of a rectangle of logical size `s` in `flow`. */
static void physical_size(const GMARK_CSS_Flow * flow, GLAY_LogicalSize s, GLAY_Unit * w, GLAY_Unit * h) {
  bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  *w = horizontal ? s.inline_size : s.block_size;
  *h = horizontal ? s.block_size : s.inline_size;
}

/* The logical rectangle in `flow` (a container of physical size w by h) of a physical one: glay_logical_to_physical()'s
   inverse, each logical axis measured from the side it starts at. */
static GLAY_LogicalRect to_logical(const GMARK_CSS_Flow * flow, GLAY_Unit w, GLAY_Unit h, const GLAY_PhysicalRect * p, bool * clamped) {
  GLAY_LogicalRect out;
  GMARK_CSS_Side sides[2] = {gmark_css_flow_inline_side(flow, false), gmark_css_flow_block_side(flow, false)};
  GLAY_Unit * offs[2] = {&out.offset.inline_offset, &out.offset.block_offset};
  GLAY_Unit * sizes[2] = {&out.size.inline_size, &out.size.block_size};
  for (int i = 0; i < 2; i++) {
    switch (sides[i]) {
    case GMARK_CSS_SIDE_LEFT:
      *offs[i] = p->x;
      *sizes[i] = p->width;
      break;
    case GMARK_CSS_SIDE_RIGHT:
      *offs[i] = glay_unit_sub(glay_unit_sub(w, p->x, clamped), p->width, clamped);
      *sizes[i] = p->width;
      break;
    case GMARK_CSS_SIDE_TOP:
      *offs[i] = p->y;
      *sizes[i] = p->height;
      break;
    default:
      *offs[i] = glay_unit_sub(glay_unit_sub(h, p->y, clamped), p->height, clamped);
      *sizes[i] = p->height;
      break;
    }
  }
  return out;
}

/* A homogeneous point. */
typedef struct Point4 {
  double v[4];
} Point4;

static Point4 apply(const double m[16], double x, double y) {
  Point4 o;
  for (int r = 0; r < 4; r++) {
    o.v[r] = m[r] * x + m[4 + r] * y + m[12 + r];
  }
  return o;
}

/* Below this a homogeneous point's w is at or behind the viewer's plane. */
#define W_MIN (1.0 / 1048576.0)

/* A mapped coordinate in px to a whole unit, outward (`up` for an end, down for a start). It is snapped to a multiple of
   2^-20 px first (round half away from zero), as a computed length is (design.md §2): that absorbs the few ulps a sine
   or a product leaves, so that a corner a quarter turn maps exactly onto a unit is not pushed a unit outward. */
static GLAY_Unit to_unit(double px, bool up, bool * clamped) {
  double raw;
  if (gmath_fabs(px) < 1048576.0 * 1048576.0) {
    px = gmath_round(px * 1048576.0) / 1048576.0;
  }
  raw = px * GLAY_UNIT_PER_PX;
  raw = up ? gmath_ceil(raw) : gmath_floor(raw);
  if (!(raw > -2147483648.0)) {
    raw = -2147483648.0;
  }
  if (!(raw < 2147483647.0)) {
    raw = 2147483647.0;
  }
  return glay_unit_from_raw((int32_t)raw, clamped); /* clamped above; a 64-bit conversion would use x87 */
}

/* The bounds, in px, of what has been projected. */
typedef struct Bounds {
  bool any;
  double x0, y0, x1, y1;
} Bounds;

/* What is left to project of a 3D rendering context: a fragment whose children are still to be, with what
   collect_child() takes for them. A stack of its own, so that any depth of preserve-3d boxes takes no more of the C
   stack (design.md §1); the union of bounds does not depend on the order. */
typedef struct Work3D {
  const GLAY_Fragment * f;
  double b[16], p[16];
  bool has_p;
  const GLAY_Box * owner;
} Work3D;

typedef struct Walk3D {
  Work3D * items;
  size_t n, cap;
  bool oom;
} Walk3D;

/* The px rectangle x0..x1 by y0..y1 mapped through `m` (CSS Transforms 2, 6: a point is (x, y, 0, 1), and drawn at x/w,
   y/w) and added to `b`. The part of it at or behind the viewer (w <= 0) is cut away first, as a renderer clips it;
   false when that is all of it. */
static bool project(const double m[16], double x0, double y0, double x1, double y1, Bounds * b) {
  Point4 in[4], out[8];
  size_t n = 0;
  in[0] = apply(m, x0, y0);
  in[1] = apply(m, x1, y0);
  in[2] = apply(m, x1, y1);
  in[3] = apply(m, x0, y1);
  /* Sutherland-Hodgman against the plane w = W_MIN. */
  for (int i = 0; i < 4; i++) {
    const Point4 * a = &in[i];
    const Point4 * c = &in[(i + 1) % 4];
    bool ain = a->v[3] >= W_MIN, cin = c->v[3] >= W_MIN;
    if (ain) {
      out[n++] = *a;
    }
    if (ain != cin) {
      double t = (W_MIN - a->v[3]) / (c->v[3] - a->v[3]);
      Point4 k;
      for (int j = 0; j < 4; j++) {
        k.v[j] = a->v[j] + (c->v[j] - a->v[j]) * t;
      }
      out[n++] = k;
    }
  }
  for (size_t i = 0; i < n; i++) {
    double x = out[i].v[0] / out[i].v[3], y = out[i].v[1] / out[i].v[3];
    if (!b->any || x < b->x0) {
      b->x0 = x;
    }
    if (!b->any || x > b->x1) {
      b->x1 = x;
    }
    if (!b->any || y < b->y0) {
      b->y0 = y;
    }
    if (!b->any || y > b->y1) {
      b->y1 = y;
    }
    b->any = true;
  }
  return n > 0;
}

/* project() of what adds to a scrollable overflow: a rectangle of no area, whether it had none or the transform took it,
   adds nothing (CSS Overflow 3, 2.2). Under 2^-20 px is none: to_unit() absorbs as much. */
static bool project_area(const double m[16], double x0, double y0, double x1, double y1, Bounds * all) {
  Bounds here, *const b = &here;
  memset(b, 0, sizeof *b);
  if (!project(m, x0, y0, x1, y1, b) || b->x1 - b->x0 < 1.0 / 1048576.0 || b->y1 - b->y0 < 1.0 / 1048576.0) {
    return false;
  }
  if (!all->any) {
    *all = *b;
    return true;
  }
  all->x0 = b->x0 < all->x0 ? b->x0 : all->x0;
  all->x1 = b->x1 > all->x1 ? b->x1 : all->x1;
  all->y0 = b->y0 < all->y0 ? b->y0 : all->y0;
  all->y1 = b->y1 > all->y1 ? b->y1 : all->y1;
  return true;
}

/* The smallest rectangle of whole units around `b` (which holds something). */
static GLAY_PhysicalRect bounds_rect(const Bounds * b, bool * clamped) {
  GLAY_PhysicalRect p;
  p.x = to_unit(b->x0, false, clamped);
  p.y = to_unit(b->y0, false, clamped);
  p.width = glay_unit_sub(to_unit(b->x1, true, clamped), p.x, clamped);
  p.height = glay_unit_sub(to_unit(b->y1, true, clamped), p.y, clamped);
  return p;
}

/* `*p` (units, in the coordinates `m` maps from) replaced by the smallest rectangle of whole units holding what `m` maps
   it to (project()); false when all of it is at or behind the viewer, or where it has to have an `area` and has none. */
static bool map_rect(const double m[16], GLAY_PhysicalRect * p, bool area, bool * clamped) {
  double x0 = glay_unit_to_px(p->x), y0 = glay_unit_to_px(p->y);
  double x1 = x0 + glay_unit_to_px(p->width), y1 = y0 + glay_unit_to_px(p->height);
  Bounds b;
  memset(&b, 0, sizeof b);
  if (!(area ? project_area : project)(m, x0, y0, x1, y1, &b)) {
    return false;
  }
  *p = bounds_rect(&b, clamped);
  return true;
}

/* `a` x `b`, column-major. */
static void multiply(double out[16], const double a[16], const double b[16]) {
  for (int c = 0; c < 4; c++) {
    for (int r = 0; r < 4; r++) {
      double s = 0;
      for (int k = 0; k < 4; k++) {
        s += a[k * 4 + r] * b[c * 4 + k];
      }
      out[c * 4 + r] = s;
    }
  }
}

/* `m` x translate(x, y). */
static void translated(double out[16], const double m[16], double x, double y) {
  double t[16];
  memset(t, 0, sizeof t);
  t[0] = t[5] = t[10] = t[15] = 1.0;
  t[12] = x;
  t[13] = y;
  multiply(out, m, t);
}

/* A fragment that is no element's box for transforms: a line, or an anonymous box (whose style is its parent's, and
   which has no transform or perspective of its own). Its children's parent element is the box above it, so they take
   that box's perspective and share its 3D rendering context (CSS Transforms 2, 6). */
static bool transparent(const GLAY_Fragment * f) {
  return !f->box || glay_box_anonymous(f->box);
}

/* Where a child at `at` lies in a fragment of flow `flow` and logical size `size`, physically, in px. */
static void child_origin(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size,
    double * x, double * y, bool * clamped) {
  GLAY_LogicalRect own;
  GLAY_PhysicalRect origin;
  GLAY_Unit pw, ph;
  physical_size(flow, size, &pw, &ph);
  memset(&origin, 0, sizeof origin);
  own.offset = at;
  own.size = glay_fragment_size_in(child, flow);
  (void)glay_logical_to_physical(flow, pw, ph, &own, &origin, clamped);
  *x = glay_unit_to_px(origin.x);
  *y = glay_unit_to_px(origin.y);
}

/* `r`, a rectangle in `f`'s own logical coordinates, mapped through `m` (from f's physical px) into `b`. */
static void project_logical(const GLAY_Fragment * f, const GLAY_LogicalRect * r, const double m[16], Bounds * b, bool * clamped) {
  GLAY_PhysicalRect p;
  GLAY_Unit w, h;
  double x0, y0;
  physical_size(&f->flow, f->size, &w, &h);
  memset(&p, 0, sizeof p);
  (void)glay_logical_to_physical(&f->flow, w, h, r, &p, clamped);
  x0 = glay_unit_to_px(p.x);
  y0 = glay_unit_to_px(p.y);
  (void)project_area(m, x0, y0, x0 + glay_unit_to_px(p.width), y0 + glay_unit_to_px(p.height), b);
}

/* What a fragment that flattens its content adds, in its own coordinates: a scroll container's border box, else its
   overflow. */
static GLAY_LogicalRect flat_extent(const GLAY_Fragment * f) {
  GLAY_LogicalRect r;
  if (f->has_scroll && f->rare->scroll.scroll_container) {
    r.offset.inline_offset = glay_unit_zero();
    r.offset.block_offset = glay_unit_zero();
    r.size = f->size;
    return r;
  }
  return f->overflow;
}

/* A transparent fragment's own extent: a line's line box and text, an anonymous box's border box. */
GLAY_LogicalRect glay__fragment_bare(const GLAY_Fragment * f) {
  GLAY_LogicalRect r;
  if (f->has_bare) {
    return f->bare;
  }
  r.offset.inline_offset = glay_unit_zero();
  r.offset.block_offset = glay_unit_zero();
  r.size = f->size;
  return r;
}

/* What of a child contribution() takes: its overflow, as transformed (EXTENT_OVERFLOW); its in-flow overflow, with no
   transform (EXTENT_INFLOW); or its border box alone, as transformed (EXTENT_BORDER). */
typedef enum Extent { EXTENT_OVERFLOW, EXTENT_INFLOW, EXTENT_BORDER } Extent;

static void collect(const GLAY_Fragment * f, const double b[16], const double * p, const GLAY_Box * owner, Walk3D * walk);
static bool contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize parent,
    const GLAY_FragmentTransform * perspective, Extent extent, GLAY_LogicalRect * out, bool * clamped);

/* The element a box is a child of: its nearest ancestor that is not anonymous (NULL for the root). */
static const GLAY_Box * parent_element(const GLAY_Box * box) {
  const GLAY_Box * p = glay_box_parent(box);
  while (p && glay_box_anonymous(p)) {
    p = glay_box_parent(p);
  }
  return p;
}

/* One child `k` at `at` of a fragment of flow `flow` and size `size`, in the parent's accumulated 3D transformation
   matrix (CSS Transforms 2, 6), up to the plane of the root of the 3D rendering context the parent is in (the target):
   `b` maps the parent's physical px to the target's, `p` is the perspective the parent
   gives its children, in its own coordinates (NULL: none). A box with a transform, or with a used transform-style of
   preserve-3d, takes the perspective, its place and its own transform; a preserve-3d one adds its border box and goes on
   into its children (its 3D rendering context's members are not flattened into its plane), any other its flattened
   extent. A line or an anonymous box is passed through: its own extent, then its children, which take the parent's
   perspective. A box with neither is flat in the parent's plane at z = 0, where a perspective moves nothing. `owner` is
   the element whose perspective `p` is and whose context this is (NULL: k is its child, as a direct child is): a box on a
   line whose parent element is another (an inline box, which is not transformable, so has no perspective and is flat)
   is not reached by either, and is flattened into that inline box's plane, the parent's at z = 0. */
static void collect_child(const GLAY_Fragment * k, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size,
    const double b[16], const double * p, const GLAY_Box * owner, Bounds * acc, Walk3D * walk, bool * clamped) {
  double ox, oy, t[16];
  GLAY_LogicalRect r;
  if (owner && k->box && !glay_box_anonymous(k->box) && parent_element(k->box) != owner) {
    GLAY_PhysicalRect pr;
    GLAY_Unit pw, ph;
    if (contribution(k, at, flow, size, NULL, EXTENT_OVERFLOW, &r, clamped)) {
      physical_size(flow, size, &pw, &ph);
      memset(&pr, 0, sizeof pr);
      (void)glay_logical_to_physical(flow, pw, ph, &r, &pr, clamped);
      double x0 = glay_unit_to_px(pr.x), y0 = glay_unit_to_px(pr.y);
      (void)project_area(b, x0, y0, x0 + glay_unit_to_px(pr.width), y0 + glay_unit_to_px(pr.height), acc);
    }
    return;
  }
  child_origin(k, at, flow, size, &ox, &oy, clamped);
  if (transparent(k)) {
    translated(t, b, ox, oy);
    r = glay__fragment_bare(k);
    project_logical(k, &r, t, acc, clamped);
    if (p) {
      /* The parent's perspective in k's coordinates: translate(-o), the perspective, translate(o). */
      double kp[16], tmp[16], back[16];
      memset(back, 0, sizeof back);
      back[0] = back[5] = back[10] = back[15] = 1.0;
      back[12] = -ox;
      back[13] = -oy;
      multiply(tmp, back, p);
      translated(kp, tmp, ox, oy);
      collect(k, t, kp, owner, walk);
    }
    else {
      collect(k, t, NULL, owner, walk);
    }
    return;
  }
  if (k->has_transform || k->preserve_3d) {
    double m[16], bp[16];
    if (p) {
      multiply(bp, b, p);
    }
    else {
      memcpy(bp, b, sizeof bp);
    }
    translated(t, bp, ox, oy);
    if (k->has_transform) {
      multiply(m, t, k->rare->transform.m);
    }
    else {
      memcpy(m, t, sizeof m);
    }
    if (k->preserve_3d) {
      r.offset.inline_offset = glay_unit_zero();
      r.offset.block_offset = glay_unit_zero();
      r.size = k->size;
      project_logical(k, &r, m, acc, clamped);
      collect(k, m, k->has_perspective ? k->rare->perspective.m : NULL, k->box, walk);
    }
    else {
      r = flat_extent(k);
      project_logical(k, &r, m, acc, clamped);
    }
    return;
  }
  translated(t, b, ox, oy);
  r = flat_extent(k);
  project_logical(k, &r, t, acc, clamped);
}

/* Every child of `f` (collect_child()), put on the walk to be done. */
static void collect(const GLAY_Fragment * f, const double b[16], const double * p, const GLAY_Box * owner, Walk3D * walk) {
  Work3D * w;
  if (walk->n == walk->cap) {
    size_t cap = walk->cap ? walk->cap * 2 : 8;
    Work3D * grown = cap <= SIZE_MAX / sizeof *grown
        ? (Work3D *)f->allocator->realloc_fn(f->allocator->ctx, walk->items, cap * sizeof *grown)
        : NULL;
    if (!grown) {
      walk->oom = true;
      return;
    }
    walk->items = grown;
    walk->cap = cap;
  }
  w = &walk->items[walk->n++];
  w->f = f;
  memcpy(w->b, b, sizeof w->b);
  w->has_p = p != NULL;
  if (p) {
    memcpy(w->p, p, sizeof w->p);
  }
  w->owner = owner;
}

/* collect_child() of `k`, and of everything it puts on the walk, into `acc`. False: out of memory. */
static bool collect_tree(const GLAY_Fragment * k, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size,
    const double b[16], const double * p, const GLAY_Box * owner, Bounds * acc, bool * clamped) {
  Walk3D walk = {NULL, 0, 0, false};
  collect_child(k, at, flow, size, b, p, owner, acc, &walk, clamped);
  while (walk.n && !walk.oom) {
    Work3D w = walk.items[--walk.n]; /* a copy: the children it adds may move the stack */
    for (size_t i = 0; i < w.f->child_count; i++) {
      if (!w.f->children[i].suppressed && !w.f->children[i].clamped) {
        collect_child(w.f->children[i].fragment, w.f->children[i].offset, &w.f->flow, w.f->size, w.b, w.has_p ? w.p : NULL,
            w.owner, acc, &walk, clamped);
      }
    }
  }
  k->allocator->free_fn(k->allocator->ctx, walk.items);
  return !walk.oom;
}

/* `acc` as a logical rectangle of a parent of flow `flow` and size `size`; false when it holds nothing. */
static bool bounds_logical(const Bounds * acc, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size, GLAY_LogicalRect * out,
    bool * clamped) {
  GLAY_PhysicalRect p;
  GLAY_Unit pw, ph;
  if (!acc->any) {
    return false;
  }
  physical_size(flow, size, &pw, &ph);
  p = bounds_rect(acc, clamped);
  *out = to_logical(flow, pw, ph, &p, clamped);
  return true;
}

/* What `child` at `at` adds to the overflow of a parent of flow `flow` and size `parent` that gives it `perspective`, of
   the `extent` it is asked for; `in_context` says the parent's used transform-style is preserve-3d, so a preserve-3d
   child extends the parent's 3D rendering context. False where it adds nothing, as an overflow of no area does. */
static bool contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize parent,
    const GLAY_FragmentTransform * perspective, Extent extent, GLAY_LogicalRect * out, bool * clamped) {
  GLAY_LogicalRect box, own;
  GLAY_PhysicalRect p, origin;
  GLAY_Unit cw, ch, pw, ph;
  bool flat = extent == EXTENT_INFLOW;
  if (extent == EXTENT_BORDER || (child->has_scroll && child->rare->scroll.scroll_container)) {
    box.offset.inline_offset = glay_unit_zero();
    box.offset.block_offset = glay_unit_zero();
    box.size = child->size;
  }
  else {
    box = flat ? child->inflow : child->overflow;
  }
  physical_size(&child->flow, child->size, &cw, &ch);
  physical_size(flow, parent, &pw, &ph);
  memset(&p, 0, sizeof p);
  memset(&origin, 0, sizeof origin);
  (void)glay_logical_to_physical(&child->flow, cw, ch, &box, &p, clamped);
  /* Where the child's border box lies in the parent, physically. */
  own.offset = at;
  own.size = glay_fragment_size_in(child, flow);
  (void)glay_logical_to_physical(flow, pw, ph, &own, &origin, clamped);
  if (child->has_transform && !flat) {
    /* The parent's perspective, then the child's place in the parent, then its own transform (CSS Transforms 2, 6, the
       accumulated 3D transformation matrix), in px. A box with no transform is flat at z = 0, which a perspective
       leaves where it is. */
    double m[16], t[16];
    memset(t, 0, sizeof t);
    t[0] = t[5] = t[10] = t[15] = 1.0;
    t[12] = glay_unit_to_px(origin.x);
    t[13] = glay_unit_to_px(origin.y);
    if (perspective) {
      double pt[16];
      multiply(pt, perspective->m, t);
      memcpy(t, pt, sizeof t);
    }
    multiply(m, t, child->rare->transform.m);
    if (!map_rect(m, &p, extent == EXTENT_OVERFLOW, clamped)) {
      return false;
    }
  }
  else {
    p.x = glay_unit_add(p.x, origin.x, clamped);
    p.y = glay_unit_add(p.y, origin.y, clamped);
    if (extent == EXTENT_OVERFLOW && no_area(p.width, p.height)) {
      return false;
    }
  }
  *out = to_logical(flow, pw, ph, &p, clamped);
  return true;
}

bool glay__fragment_contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, const GLAY_FragmentTransform * perspective, GLAY_LogicalRect * out, bool * clamped) {
  return contribution(child, at, flow, parent, perspective, EXTENT_OVERFLOW, out, clamped);
}

/* Whether `child` at `at`, in a scroll container of flow `flow` and size `parent` whose scroll origin is `origin` (in its
   logical coordinates; NULL: it has none), has its border box, as transformed, wholly within the container's unreachable
   scrollable overflow region: the area before the scroll origin in either axis (CSS Overflow 3, 2.3), which a box with
   no extent in an axis at the origin itself is not within. The container's line boxes count whatever (3.3), and none is
   within: a line starts no further back than the container's content, which is at or after the origin in both axes. */
static bool before(GLAY_Unit start, GLAY_Unit size, GLAY_Unit origin, bool * clamped) {
  int c = glay_unit_cmp(glay_unit_add(start, size, clamped), origin);
  return c < 0 || (c == 0 && glay_unit_cmp(size, glay_unit_zero()) > 0);
}

static bool past(GLAY_Unit start, GLAY_Unit size, GLAY_Unit end, bool * clamped) {
  int c = glay_unit_cmp(start, end);
  (void)clamped;
  return c > 0 || (c == 0 && glay_unit_cmp(size, glay_unit_zero()) > 0);
}

static bool unreachable(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow, GLAY_LogicalSize parent,
    const GLAY_FragmentTransform * perspective, const GLAY_LogicalOffset * origin, const GLAY_LogicalOffset * end,
    bool * clamped) {
  GLAY_LogicalRect r;
  if (!origin || !contribution(child, at, flow, parent, perspective, EXTENT_BORDER, &r, clamped)) {
    return false;
  }
  return before(r.offset.inline_offset, r.size.inline_size, origin->inline_offset, clamped) ||
         before(r.offset.block_offset, r.size.block_size, origin->block_offset, clamped) ||
         (end && (past(r.offset.inline_offset, r.size.inline_size, end->inline_offset, clamped) ||
                  past(r.offset.block_offset, r.size.block_size, end->block_offset, clamped)));
}

bool glay__fragment_unreachable(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, GLAY_LogicalOffset origin, bool * clamped) {
  return unreachable(child, at, flow, parent, NULL, &origin, NULL, clamped);
}

GLAY_LogicalRect glay__fragment_inflow(const GLAY_Fragment * fragment) {
  return fragment->inflow;
}

void glay__fragment_builder_set_content(GLAY_FragmentBuilder * builder, GLAY_LogicalRect content) {
  builder->content = content;
  builder->has_content = true;
}

void glay__fragment_builder_set_padding(GLAY_FragmentBuilder * builder, const GLAY_Unit padding[4]) {
  builder->has_padding = true;
  memcpy(builder->padding, padding, sizeof builder->padding);
}

bool glay__fragment_padding(const GLAY_Fragment * fragment, GLAY_Unit out[4]) {
  if (!fragment->has_padding) {
    return false;
  }
  memcpy(out, fragment->padding, sizeof fragment->padding);
  return true;
}

void glay__fragment_builder_set_child_margins(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Unit margin[4]) {
  if (index < builder->child_count) {
    memcpy(builder->children[index].used.margin, margin, sizeof builder->children[index].used.margin);
    builder->children[index].used.has_margin = true;
  }
}

void glay__fragment_builder_cut_child_margin(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit cut) {
  if (index < builder->child_count) {
    builder->children[index].used.cut = cut;
  }
}

void glay__fragment_builder_set_child_insets(GLAY_FragmentBuilder * builder, size_t index, unsigned sides,
    const GLAY_Unit inset[4]) {
  if (index < builder->child_count) {
    memcpy(builder->children[index].used.inset, inset, sizeof builder->children[index].used.inset);
    builder->children[index].used.insets = (uint8_t)sides;
  }
}

void glay__fragment_builder_trim_child_margin(GLAY_FragmentBuilder * builder, size_t index, GMARK_CSS_Side side) {
  if (index < builder->child_count) {
    builder->children[index].used.margin[side] = glay_unit_zero();
  }
}

const GLAY_UsedEdges * glay__fragment_child_used(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count ? &fragment->children[index].used : NULL;
}

bool glay__fragment_content(const GLAY_Fragment * fragment, GLAY_LogicalRect * out) {
  if (!fragment || !fragment->has_content) {
    return false;
  }
  *out = fragment->content;
  return true;
}

void glay__fragment_builder_set_inflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect inflow) {
  builder->inflow = inflow;
  builder->has_inflow = true;
}

void glay__fragment_builder_children_inflow(const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped) {
  for (size_t i = 0; i < builder->child_count; i++) {
    GLAY_LogicalRect r;
    if (!builder->children[i].suppressed &&
        contribution(builder->children[i].fragment, builder->children[i].offset, &builder->flow, builder->size, NULL, EXTENT_INFLOW,
            &r, clamped)) {
      glay__logical_rect_union(acc, &r, clamped);
    }
  }
}

void glay__fragment_builder_move_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset delta, bool * clamped) {
  GLAY_LogicalOffset * at = &builder->children[index].offset;
  at->inline_offset = glay_unit_add(at->inline_offset, delta.inline_offset, clamped);
  at->block_offset = glay_unit_add(at->block_offset, delta.block_offset, clamped);
}

void glay__fragment_builder_set_child_unscrolled(GLAY_FragmentBuilder * builder, size_t index) {
  if (index < builder->child_count) {
    builder->children[index].unscrolled = true;
  }
}

bool glay_fragment_child_unscrolled(const GLAY_Fragment * fragment, size_t index) {
  return fragment && index < fragment->child_count && fragment->children[index].unscrolled;
}

void glay__fragment_builder_set_child_clamped(GLAY_FragmentBuilder * builder, size_t index) {
  if (index < builder->child_count) {
    builder->children[index].clamped = true;
  }
}

void glay__fragment_builder_set_child_again(GLAY_FragmentBuilder * builder, size_t index) {
  if (index < builder->child_count) {
    builder->children[index].again = true;
  }
}

void glay__fragment_builder_set_child_sliced(GLAY_FragmentBuilder * builder, size_t index) {
  if (index < builder->child_count) {
    builder->children[index].sliced = true;
  }
}

const GLAY_Box * glay__fragment_builder_holder(const GLAY_FragmentBuilder * builder, GLAY_LogicalSize * size) {
  *size = builder->size;
  return builder->box;
}

void glay__fragment_builder_set_child_shift(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit shift) {
  if (index < builder->child_count) {
    builder->children[index].shift = shift;
  }
}

GLAY_Unit glay__fragment_builder_child_shift(const GLAY_FragmentBuilder * builder, size_t index) {
  return index < builder->child_count ? builder->children[index].shift : glay_unit_zero();
}

void glay__fragment_builder_set_child_within(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Box * box) {
  if (index < builder->child_count) {
    builder->children[index].within = box;
  }
}

const GLAY_Box * glay__fragment_child_within(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count ? fragment->children[index].within : NULL;
}

bool glay__fragment_child_again(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count && fragment->children[index].again;
}

bool glay__fragment_child_sliced(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count && fragment->children[index].sliced;
}

bool glay__fragment_child_clamped(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count && fragment->children[index].clamped;
}

void glay__fragment_builder_set_clamp_edge(GLAY_FragmentBuilder * builder, GLAY_Unit edge) {
  builder->clamp_edge = edge;
  builder->has_clamp_edge = true;
}

bool glay__fragment_clamp_edge(const GLAY_Fragment * fragment, GLAY_Unit * edge) {
  *edge = fragment->clamp_edge;
  return fragment->has_clamp_edge;
}

void glay__fragment_builder_set_tracks(GLAY_FragmentBuilder * builder, GLAY_FragmentTracks * tracks) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->tracks);
  builder->tracks = tracks;
}

void glay__fragment_builder_set_asks(GLAY_FragmentBuilder * builder, GLAY_SubgridAsks * asks) {
  glay__subgrid_asks_unref(builder->asks);
  builder->asks = asks;
}

void glay__fragment_builder_set_rows(GLAY_FragmentBuilder * builder, GLAY_SubgridRows * rows) {
  glay__subgrid_rows_unref(builder->rows);
  builder->rows = rows;
}

const GLAY_SubgridRows * glay__fragment_rows(const GLAY_Fragment * fragment) {
  return fragment->rows;
}

GLAY_SubgridAsks * glay__fragment_asks(const GLAY_Fragment * fragment) {
  return fragment->asks;
}

const GLAY_FragmentTracks * glay__fragment_tracks(const GLAY_Fragment * fragment) {
  return fragment ? fragment->tracks : NULL;
}

void glay__fragment_builder_set_fieldset(GLAY_FragmentBuilder * builder, const GLAY_FragmentFieldset * fieldset) {
  builder->fieldset = *fieldset;
  builder->has_fieldset = true;
}

const GLAY_FragmentFieldset * glay_fragment_fieldset(const GLAY_Fragment * fragment) {
  return fragment && fragment->has_fieldset ? &fragment->rare->fieldset : NULL;
}

void glay__fragment_builder_set_gaps(GLAY_FragmentBuilder * builder, GLAY_FragmentGaps * gaps) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->gaps);
  builder->gaps = gaps;
}

void glay__fragment_builder_set_table(GLAY_FragmentBuilder * builder, GLAY_FragmentTable * table) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->table);
  builder->table = table;
}

void glay__fragment_builder_set_math(GLAY_FragmentBuilder * builder, GLAY_FragmentMath * math) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->math);
  builder->math = math;
}

const GLAY_FragmentMath * glay_fragment_math(const GLAY_Fragment * fragment) {
  return fragment ? fragment->math : NULL;
}

void glay__fragment_builder_set_frameset(GLAY_FragmentBuilder * builder, GLAY_FragmentFrameset * frameset) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->frameset);
  builder->frameset = frameset;
}

void glay__fragment_builder_set_region(GLAY_FragmentBuilder * builder, GLAY_FragmentRegion * region) {
  builder->allocator->free_fn(builder->allocator->ctx, builder->region);
  builder->region = region;
}

const GLAY_FragmentRegion * glay__fragment_region(const GLAY_Fragment * fragment) {
  return fragment->region;
}

bool glay__fragment_region_inside(const GLAY_Fragment * fragment) {
  return fragment->region_inside;
}

const GLAY_FragmentFrameset * glay_fragment_frameset(const GLAY_Fragment * fragment) {
  return fragment ? fragment->frameset : NULL;
}

const GLAY_FragmentTable * glay_fragment_table(const GLAY_Fragment * fragment) {
  return fragment ? fragment->table : NULL;
}

const GLAY_FragmentGaps * glay_fragment_gaps(const GLAY_Fragment * fragment) {
  return fragment ? fragment->gaps : NULL;
}

void glay__fragment_builder_shift_children(GLAY_FragmentBuilder * builder, GLAY_Unit block_delta, bool * clamped) {
  for (size_t i = 0; i < builder->child_count; i++) {
    builder->children[i].offset.block_offset = glay_unit_add(builder->children[i].offset.block_offset, block_delta, clamped);
  }
}

void glay__fragment_builder_set_child_block_offset(GLAY_FragmentBuilder * builder, size_t index, GLAY_Unit block_offset) {
  builder->children[index].offset.block_offset = block_offset;
}

/* What `count` children add to the overflow of a parent of `box`, flow `flow` and size `size`, which gives them
   `perspective` (NULL: none) and whose used transform-style is preserve-3d or not. In a scroll container whose scroll
   origin is `origin` (NULL: none), a child whose border box is wholly within the unreachable scrollable overflow region
   adds nothing, its own scrollable overflow included (CSS Overflow 3, 3.3: the border boxes of the boxes it is the
   containing block of that are "positioned not wholly within its unreachable scrollable overflow region", and the
   scrollable overflow rectangles "of all of the above boxes"). A line counts whatever (unreachable()), with what is on
   it, which is in its scrollable overflow rectangle; an anonymous box is a box like any other. A child whose scrollable
   overflow rectangle has no area adds nothing; one whose border box has none but which holds something that has adds the
   rectangle that holds both, as in both pinned browsers. */
static void children_overflow(const Child * children, size_t count, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize size, const GLAY_FragmentTransform * perspective, bool preserve_3d, const GLAY_LogicalOffset * origin,
    const GLAY_LogicalOffset * end, GLAY_LogicalRect * acc, bool * clamped, bool * oom) {
  for (size_t i = 0; i < count; i++) {
    const Child * c = &children[i];
    GLAY_LogicalRect r;
    if (c->suppressed || c->clamped || (c->unscrolled && origin) || unreachable(c->fragment, c->offset, flow, size, perspective, origin, end, clamped)) {
      continue;
    }
    if (transparent(c->fragment) && (perspective || preserve_3d)) {
      /* A line or an anonymous box: the transformed atomic inlines in it are this box's element's children, which take
         its perspective and share its 3D rendering context through it (collect_child()). */
      double id[16];
      Bounds b;
      memset(id, 0, sizeof id);
      id[0] = id[5] = id[10] = id[15] = 1.0;
      memset(&b, 0, sizeof b);
      *oom = !collect_tree(c->fragment, c->offset, flow, size, id, perspective ? perspective->m : NULL, box, &b, clamped) || *oom;
      if (bounds_logical(&b, flow, size, &r, clamped)) {
        glay__logical_rect_union(acc, &r, clamped);
      }
    }
    else if (preserve_3d && c->fragment->preserve_3d) {
      /* A box that extends its parent's 3D rendering context: its members are mapped by their accumulated matrices into
         the plane of the context's root, not flattened into its own (collect_child()). The root itself is flat in its
         parent: CSS Overflow 3 projects each box "onto the plane of the element that establishes its 3D rendering
         context", so a member's depth is kept up to the root's plane, and the root's overflow, so found, is transformed
         as any box's. */
      double id[16];
      Bounds b;
      memset(id, 0, sizeof id);
      id[0] = id[5] = id[10] = id[15] = 1.0;
      memset(&b, 0, sizeof b);
      *oom = !collect_tree(c->fragment, c->offset, flow, size, id, perspective ? perspective->m : NULL, NULL, &b, clamped) || *oom;
      if (bounds_logical(&b, flow, size, &r, clamped)) {
        glay__logical_rect_union(acc, &r, clamped);
      }
    }
    else if (contribution(c->fragment, c->offset, flow, size, perspective, EXTENT_OVERFLOW, &r, clamped)) {
      glay__logical_rect_union(acc, &r, clamped);
    }
  }
}

void glay__fragment_builder_children_overflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped) {
  children_overflow(builder->children, builder->child_count, builder->box, &builder->flow, builder->size,
      builder->has_perspective ? &builder->perspective : NULL, builder->preserve_3d, NULL, NULL, acc, clamped, &builder->oom);
}

void glay__fragment_builder_children_scrollable(GLAY_FragmentBuilder * builder, GLAY_LogicalOffset origin,
    const GLAY_LogicalOffset * end, GLAY_LogicalRect * acc, bool * clamped) {
  children_overflow(builder->children, builder->child_count, builder->box, &builder->flow, builder->size,
      builder->has_perspective ? &builder->perspective : NULL, builder->preserve_3d, &origin, end, acc, clamped,
      &builder->oom);
}

void glay__fragment_builder_set_preserve_3d(GLAY_FragmentBuilder * builder, bool preserve_3d) {
  builder->preserve_3d = preserve_3d;
}

void glay__fragment_builder_set_bare(GLAY_FragmentBuilder * builder, GLAY_LogicalRect bare) {
  builder->bare = bare;
  builder->has_bare = true;
}

void glay_fragment_builder_set_clamped(GLAY_FragmentBuilder * builder, bool clamped) {
  builder->clamped = clamped;
}

GLAY_Result glay_fragment_builder_set_part(GLAY_FragmentBuilder * builder, GLAY_FragmentPart part, GLAY_Unit consumed,
    GLAY_Error * error) {
  if ((int)part < (int)GLAY_FRAGMENT_FIRST || (int)part > (int)GLAY_FRAGMENT_AHEAD || negative(consumed) ||
      (part != GLAY_FRAGMENT_CONTINUED && glay_unit_cmp(consumed, glay_unit_zero()) != 0)) {
    fail(error, GLAY_ERR_INVALID, "A fragment's part is outside the enumeration, or its consumed size is negative or not a continued one's", "part");
    return GLAY_ERR_INVALID;
  }
  builder->part = part;
  builder->consumed = consumed;
  return GLAY_OK;
}

void glay_fragment_builder_set_break_token(GLAY_FragmentBuilder * builder, GLAY_BreakToken * token) {
  GLAY_BreakToken * old = builder->break_token;
  builder->break_token = glay_break_token_ref(token);
  glay_break_token_unref(old);
}

void glay_fragment_builder_discard(GLAY_FragmentBuilder * builder) {
  size_t i;
  if (!builder) {
    return;
  }
  for (i = 0; i < builder->child_count; i++) {
    glay_fragment_unref(builder->children[i].fragment);
  }
  glay_break_token_unref(builder->break_token);
  if (builder->release) {
    builder->release(builder->attachment);
  }
  if (builder->motion) {
    builder->allocator->free_fn(builder->allocator->ctx, builder->motion);
  }
  builder->allocator->free_fn(builder->allocator->ctx, builder->gaps);
  builder->allocator->free_fn(builder->allocator->ctx, builder->table);
  builder->allocator->free_fn(builder->allocator->ctx, builder->frameset);
  builder->allocator->free_fn(builder->allocator->ctx, builder->region);
  builder->allocator->free_fn(builder->allocator->ctx, builder->math);
  builder->allocator->free_fn(builder->allocator->ctx, builder->tracks);
  glay__subgrid_asks_unref(builder->asks);
  glay__subgrid_rows_unref(builder->rows);
  marked_release(builder);
  builder->allocator->free_fn(builder->allocator->ctx, builder->children);
  builder->allocator->free_fn(builder->allocator->ctx, builder);
}

GLAY_Result glay_fragment_builder_finish(GLAY_FragmentBuilder * builder, GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_Fragment * f;
  const GLAY_Allocator * a;
  if (!builder || !out) {
    fail(error, GLAY_ERR_INVALID, "Finishing a fragment needs the builder and somewhere to put the fragment", NULL);
    glay_fragment_builder_discard(builder);
    return GLAY_ERR_INVALID;
  }
  a = builder->allocator;
  const bool rare = builder->has_scroll || builder->has_fieldset || builder->has_transform || builder->has_perspective;
  f = (GLAY_Fragment *)a->malloc_fn(a->ctx, fragment_bytes(builder->child_count, rare));
  if (!f) {
    fail(error, GLAY_ERR_OOM, "Out of memory sealing a fragment", NULL);
    glay_fragment_builder_discard(builder);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&f->refs, 1);
  f->allocator = a;
  f->box = builder->box;
  f->flow = builder->flow;
  f->size = builder->size;
  f->baselines = builder->baselines;
  f->baseline_source = builder->baseline_source;
  f->has_content = builder->has_content;
  f->has_clamp_edge = builder->has_clamp_edge;
  f->clamp_edge = builder->clamp_edge;
  f->content = builder->content;
  f->has_padding = builder->has_padding;
  memcpy(f->padding, builder->padding, sizeof f->padding);
  f->has_scroll = builder->has_scroll;
  f->has_fieldset = builder->has_fieldset;
  f->has_transform = builder->has_transform;
  f->has_perspective = builder->has_perspective;
  f->child_count = builder->child_count; /* where the rare part starts */
  f->rare = &rare_none;
  if (rare) {
    FragmentRare * own = own_rare(f);
    own->scroll = builder->scroll;
    own->fieldset = builder->fieldset;
    own->transform = builder->transform;
    own->perspective = builder->perspective;
    f->rare = own;
  }
  f->preserve_3d = builder->preserve_3d;
  f->has_bare = builder->has_bare;
  f->bare = builder->bare;
  if (builder->has_overflow) {
    f->overflow = builder->overflow;
    f->inflow = builder->has_inflow ? builder->inflow : builder->overflow;
  }
  else {
    /* CSS Overflow 3, 2.2: a box's scrollable overflow is its own border box and what each child adds to it. */
    bool clamped = false;
    f->overflow.offset.inline_offset = glay_unit_zero();
    f->overflow.offset.block_offset = glay_unit_zero();
    f->overflow.size = builder->size;
    f->inflow = f->overflow;
    glay__fragment_builder_children_overflow(builder, &f->overflow, &clamped);
    glay__fragment_builder_children_inflow(builder, &f->inflow, &clamped);
    builder->clamped = builder->clamped || clamped;
  }
  if (builder->oom) {
    a->free_fn(a->ctx, f);
    fail(error, GLAY_ERR_OOM, "Out of memory walking a 3D rendering context", NULL);
    glay_fragment_builder_discard(builder);
    return GLAY_ERR_OOM;
  }
  f->clamped = builder->clamped;
  {
    GLAY_Result r;
    if (!sticky_gather(builder, f, &r, error)) {
      sticky_unref(f->sticky);
      a->free_fn(a->ctx, f);
      glay_fragment_builder_discard(builder);
      return r;
    }
  }
  f->part = builder->part;
  f->consumed = builder->consumed;
  f->unrepeated = builder->unrepeated;
  f->break_token = builder->break_token; /* the builder's reference moves */
  f->attachment = builder->attachment;   /* and so does its attachment */
  f->release = builder->release;
  f->motion = builder->motion;           /* and its motion parts */
  f->gaps = builder->gaps;               /* and its gaps */
  f->table = builder->table;             /* and its table record */
  f->frameset = builder->frameset;       /* and its frameset record */
  f->region = builder->region;           /* and its region record */
  f->math = builder->math;               /* and its graphical items */
  f->asks = builder->asks;
  f->rows = builder->rows;
  f->tracks = builder->tracks;           /* and its grid's tracks */
  f->base = NULL;
  f->judge = builder->judge;
  f->judge_inside = false;
  for (size_t i = 0; i < builder->child_count; i++) {
    f->judge_inside = f->judge_inside || builder->children[i].fragment->judge || builder->children[i].fragment->judge_inside;
  }
  f->region_inside = f->region != NULL;
  for (size_t i = 0; i < builder->child_count; i++) {
    f->region_inside = f->region_inside || builder->children[i].fragment->region_inside;
  }
  f->motion_inside = false;
  for (size_t i = 0; i < builder->child_count; i++) {
    f->motion_inside = f->motion_inside || builder->children[i].fragment->motion || builder->children[i].fragment->motion_inside;
  }
  f->next_free = NULL;
  f->child_count = builder->child_count;
  f->count = 1;
  for (size_t i = 0; i < builder->child_count; i++) {
    uint64_t n = builder->children[i].fragment->count;
    f->count = f->count > UINT64_MAX - n ? UINT64_MAX : f->count + n;
  }
  f->clamped_inside = f->clamped;
  for (size_t i = 0; i < builder->child_count; i++) {
    f->clamped_inside = f->clamped_inside || builder->children[i].fragment->clamped_inside;
  }
  if (builder->child_count) {
    memcpy(f->children, builder->children, builder->child_count * sizeof(Child)); /* the references move */
  }
  marked_release(builder);
  a->free_fn(a->ctx, builder->children);
  a->free_fn(a->ctx, builder);
  *out = f;
  return GLAY_OK;
}

/* ---- motion paths ---- */

GLAY_Result glay__fragment_builder_set_motion(GLAY_FragmentBuilder * builder, const GLAY_FragmentMotion * motion, GLAY_Error * error) {
  GLAY_FragmentTransform t;
  GLAY_Result r;
  if (!builder->motion &&
      !(builder->motion = (GLAY_FragmentMotion *)builder->allocator->malloc_fn(builder->allocator->ctx, sizeof *builder->motion))) {
    fail(error, GLAY_ERR_OOM, "Out of memory keeping a box's motion path", NULL);
    return GLAY_ERR_OOM;
  }
  *builder->motion = *motion;
  multiply(t.m, motion->pre, motion->post);
  if ((r = glay_fragment_builder_set_transform(builder, &t, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

const GLAY_FragmentMotion * glay__fragment_motion(const GLAY_Fragment * fragment) {
  return fragment ? fragment->motion : NULL;
}

/* A fragment held through a const pointer, as one the holder takes a reference to (memcpy, not a cast through an
   integer, so the strict-aliasing gate has nothing to suspect). */
static GLAY_Fragment * mutable_fragment(const GLAY_Fragment * f) {
  GLAY_Fragment * m;
  memcpy(&m, &f, sizeof m);
  return m;
}

/* A copy of `f` sharing what it holds: its children and break token referenced again, its attachment and motion parts
   its original's, which it keeps a reference to (`f` itself where `f` is a copy with an attachment of its own). With
   `transformed`, the copy has a transform of its own for the caller to write, `*transform`. */
static GLAY_Fragment * copy_of(const GLAY_Fragment * f, GLAY_FragmentTransform ** transform, GLAY_Error * error) {
  const GLAY_Allocator * a = f->allocator;
  const bool rare = transform || f->rare != &rare_none;
  GLAY_Fragment * c = (GLAY_Fragment *)a->malloc_fn(a->ctx, fragment_bytes(f->child_count, rare));
  if (!c) {
    fail(error, GLAY_ERR_OOM, "Out of memory copying a placed fragment", NULL);
    return NULL;
  }
  memcpy(c, f, fragment_bytes(f->child_count, false));
  if (rare) {
    FragmentRare * own = own_rare(c);
    *own = *f->rare;
    c->rare = own;
    if (transform) {
      *transform = &own->transform;
    }
  }
  gcu_atomic_size_init(&c->refs, 1);
  for (size_t i = 0; i < c->child_count; i++) {
    (void)glay_fragment_ref(c->children[i].fragment);
  }
  c->break_token = glay_break_token_ref(f->break_token);
  c->release = NULL;
  c->base = glay_fragment_ref(f->base && !f->release ? f->base : mutable_fragment(f));
  c->next_free = NULL;
  if (c->sticky) {
    gcu_atomic_size_fetch_add(&c->sticky->refs, 1);
  }
  return c;
}

/* One fragment being placed, its children in turn: `placed[i]` is the new reference for a child replaced, NULL for one
   kept. A stack of these is walked, so that no depth of boxes takes C stack. */
typedef struct Placing {
  const GLAY_Fragment * k;
  double x, y; /* where its border box is in the containing block */
  GLAY_Fragment ** placed;
  size_t i;    /* the child being placed */
  bool any;    /* one was replaced */
} Placing;

typedef struct PlacingStack {
  const GLAY_Allocator * allocator;
  Placing * items;
  size_t count, capacity;
} PlacingStack;

/* `k` at (x, y): answered at once in `*out` (its placed copy, or NULL where nothing in it moved), or put on the stack
   for its children to be placed first, `*pushed` true. */
static GLAY_Result place_enter(PlacingStack * s, const GLAY_Fragment * k, double x, double y, GLAY_FragmentThrough through,
    GLAY_FragmentPlace place, void * ctx, GLAY_Fragment ** out, bool * pushed, GLAY_Error * error) {
  const GLAY_Allocator * a = s->allocator;
  GLAY_Fragment * c;
  GLAY_Result r;
  *out = NULL;
  *pushed = false;
  if (k->motion) {
    GLAY_FragmentTransform t;
    if ((r = place(ctx, k, x, y, &t, error)) != GLAY_OK) {
      return r;
    }
    if (!matrix_finite(&t)) {
      fail(error, GLAY_ERR_INVALID, "A fragment's matrix holds a number that is not finite", "transform");
      return GLAY_ERR_INVALID;
    }
    GLAY_FragmentTransform * own = NULL;
    if (!(c = copy_of(k, &own, error))) {
      return GLAY_ERR_OOM;
    }
    c->has_transform = true;
    *own = t;
    *out = c;
    return GLAY_OK;
  }
  if (!k->motion_inside || !through(k)) {
    return GLAY_OK;
  }
  Placing f = {k, x, y, NULL, 0, false};
  if (s->count == s->capacity) {
    size_t capacity = s->capacity ? s->capacity * 2 : 16;
    Placing * grown = (Placing *)a->realloc_fn(a->ctx, s->items, capacity * sizeof *grown);
    if (!grown) {
      fail(error, GLAY_ERR_OOM, "Out of memory placing a box on its motion path", NULL);
      return GLAY_ERR_OOM;
    }
    s->items = grown;
    s->capacity = capacity;
  }
  if (!(f.placed = (GLAY_Fragment **)a->calloc_fn(a->ctx, k->child_count ? k->child_count : 1, sizeof *f.placed))) {
    fail(error, GLAY_ERR_OOM, "Out of memory placing a box on its motion path", NULL);
    return GLAY_ERR_OOM;
  }
  s->items[s->count++] = f;
  *pushed = true;
  return GLAY_OK;
}

/* The copy of a fragment whose children are placed, in `*out`; NULL where none was replaced. Takes `f->placed`'s
   references. */
static GLAY_Result place_leave(Placing * f, GLAY_Fragment ** out, GLAY_Error * error) {
  const GLAY_Fragment * k = f->k;
  GLAY_Fragment * c;
  bool clamped = false, oom = false;
  *out = NULL;
  if (!f->any) {
    return GLAY_OK;
  }
  if (!(c = copy_of(k, NULL, error))) {
    for (size_t i = 0; i < k->child_count; i++) {
      glay_fragment_unref(f->placed[i]);
    }
    return GLAY_ERR_OOM;
  }
  for (size_t i = 0; i < c->child_count; i++) {
    if (f->placed[i]) {
      glay_fragment_unref(c->children[i].fragment);
      c->children[i].fragment = f->placed[i]; /* the reference moves */
    }
  }
  /* Its scrollable overflow again: its own extent (a line's line box and text, any other's border box) and what each
     child adds, as glay_fragment_builder_finish() and a line's layout find it. What it holds as layout placed it is
     unchanged: no transform is in that. */
  c->overflow = glay__fragment_bare(c);
  children_overflow(c->children, c->child_count, c->box, &c->flow, c->size, c->has_perspective ? &c->rare->perspective : NULL,
      c->preserve_3d, NULL, NULL, &c->overflow, &clamped, &oom);
  c->clamped = c->clamped || clamped;
  c->clamped_inside = c->clamped_inside || c->clamped;
  for (size_t i = 0; i < c->child_count; i++) {
    c->clamped_inside = c->clamped_inside || c->children[i].fragment->clamped_inside;
  }
  if (oom) {
    glay_fragment_unref(c);
    fail(error, GLAY_ERR_OOM, "Out of memory placing a box on its motion path", NULL);
    return GLAY_ERR_OOM;
  }
  *out = c;
  return GLAY_OK;
}

/* `k` at (x, y) in the containing block: `*out` its placed copy, or NULL when nothing in it moved. */
static GLAY_Result place_one(const GLAY_Fragment * k, double x, double y, GLAY_FragmentThrough through, GLAY_FragmentPlace place,
    void * ctx, GLAY_Fragment ** out, GLAY_Error * error) {
  PlacingStack s = {k->allocator, NULL, 0, 0};
  bool pushed = false;
  GLAY_Result r = place_enter(&s, k, x, y, through, place, ctx, out, &pushed, error);
  while (r == GLAY_OK && s.count) {
    Placing * f = &s.items[s.count - 1];
    GLAY_Fragment * made = NULL;
    if (f->i < f->k->child_count) {
      const Child * child = &f->k->children[f->i];
      double cx, cy;
      bool clamped = false;
      if (child->fragment->motion || child->fragment->motion_inside) {
        child_origin(child->fragment, child->offset, &f->k->flow, f->k->size, &cx, &cy, &clamped);
        r = place_enter(&s, child->fragment, f->x + cx, f->y + cy, through, place, ctx, &made, &pushed, error);
        if (r != GLAY_OK || pushed) {
          continue;
        }
        f->placed[f->i] = made; /* (the stack has not moved: nothing was pushed) */
        f->any = f->any || made;
      }
      f->i++;
      continue;
    }
    r = place_leave(f, &made, error);
    s.allocator->free_fn(s.allocator->ctx, f->placed);
    s.count--;
    if (r != GLAY_OK) {
      break;
    }
    if (!s.count) {
      *out = made;
      break;
    }
    f = &s.items[s.count - 1];
    f->placed[f->i] = made;
    f->any = f->any || made;
    f->i++;
  }
  while (s.count) {
    Placing * f = &s.items[--s.count];
    for (size_t i = 0; i < f->i; i++) {
      glay_fragment_unref(f->placed[i]);
    }
    s.allocator->free_fn(s.allocator->ctx, f->placed);
  }
  s.allocator->free_fn(s.allocator->ctx, s.items);
  return r;
}

GLAY_Result glay__fragment_builder_place(GLAY_FragmentBuilder * builder, GLAY_FragmentThrough through, GLAY_FragmentPlace place,
    void * ctx, GLAY_Error * error) {
  GLAY_Fragment ** placed;
  GLAY_Result r;
  bool inside = false;
  for (size_t i = 0; i < builder->child_count; i++) {
    inside = inside || builder->children[i].fragment->motion || builder->children[i].fragment->motion_inside;
  }
  if (!inside) {
    return GLAY_OK;
  }
  if (!(placed = (GLAY_Fragment **)builder->allocator->malloc_fn(builder->allocator->ctx, builder->child_count * sizeof *placed))) {
    fail(error, GLAY_ERR_OOM, "Out of memory placing a box on its motion path", NULL);
    return GLAY_ERR_OOM;
  }
  r = GLAY_OK;
  size_t done = 0;
  for (; r == GLAY_OK && done < builder->child_count; done++) {
    const Child * child = &builder->children[done];
    double x, y;
    bool clamped = false;
    placed[done] = NULL;
    if (child->fragment->motion || child->fragment->motion_inside) {
      child_origin(child->fragment, child->offset, &builder->flow, builder->size, &x, &y, &clamped);
      r = place_one(child->fragment, x, y, through, place, ctx, &placed[done], error);
    }
  }
  if (r != GLAY_OK) {
    for (size_t i = 0; i < done; i++) {
      glay_fragment_unref(placed[i]);
    }
  }
  else {
    for (size_t i = 0; i < builder->child_count; i++) {
      if (placed[i]) {
        glay_fragment_unref(builder->children[i].fragment);
        builder->children[i].fragment = placed[i];
      }
    }
  }
  builder->allocator->free_fn(builder->allocator->ctx, placed);
  return r;
}

/* ---- lines judged again once placed (glay__fragment_builder_judge()) ---- */

void glay__fragment_builder_set_judge(GLAY_FragmentBuilder * builder) {
  builder->judge = true;
}

const GLAY_FragmentTransform * glay__fragment_builder_perspective(const GLAY_FragmentBuilder * builder) {
  return builder->has_perspective ? &builder->perspective : NULL;
}

static GLAY_Result judge_one(const GLAY_Fragment * k, double x, double y, GLAY_FragmentJudge judge, void * ctx,
    GLAY_Fragment ** out, GLAY_Error * error);

/* Replace, in the `count` children of a fragment of flow `flow` and size `size` whose border box is at (x, y), each one
   in which a line is judged anew. */
static GLAY_Result judge_children(Child * children, size_t count, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size, double x,
    double y, GLAY_FragmentJudge judge, void * ctx, GLAY_Error * error) {
  bool clamped = false;
  for (size_t i = 0; i < count; i++) {
    GLAY_Fragment * judged = NULL;
    double cx, cy;
    GLAY_Result r;
    if (!children[i].fragment->judge && !children[i].fragment->judge_inside) {
      continue;
    }
    child_origin(children[i].fragment, children[i].offset, flow, size, &cx, &cy, &clamped);
    if ((r = judge_one(children[i].fragment, x + cx, y + cy, judge, ctx, &judged, error)) != GLAY_OK) {
      return r;
    }
    if (judged) {
      glay_fragment_unref(children[i].fragment);
      children[i].fragment = judged; /* the reference moves */
    }
  }
  return GLAY_OK;
}

/* `k`, a line or an anonymous box at (x, y) in the block container's border box: `*out` a copy with its lines judged
   anew, or NULL where none is. A box of an element judged what is in it when it was finished. */
static GLAY_Result judge_one(const GLAY_Fragment * k, double x, double y, GLAY_FragmentJudge judge, void * ctx,
    GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_Fragment * c;
  GLAY_Result r;
  *out = NULL;
  if (!transparent(k)) {
    return GLAY_OK;
  }
  if (!(c = copy_of(k, NULL, error))) {
    return GLAY_ERR_OOM;
  }
  if (k->judge) {
    void * attachment = NULL;
    void (*release)(void *) = NULL;
    if ((r = judge(ctx, k, x, y, &attachment, &release, error)) != GLAY_OK) {
      glay_fragment_unref(c);
      return r;
    }
    c->attachment = attachment;
    c->release = release;
  }
  if (k->judge_inside && (r = judge_children(c->children, c->child_count, &c->flow, c->size, x, y, judge, ctx, error)) != GLAY_OK) {
    glay_fragment_unref(c);
    return r;
  }
  c->judge = c->judge_inside = false; /* judged: its new attachment holds nothing to judge it by again */
  for (size_t i = 0; i < c->child_count; i++) {
    c->clamped_inside = c->clamped_inside || c->children[i].fragment->clamped_inside;
  }
  *out = c;
  return GLAY_OK;
}

GLAY_Result glay__fragment_builder_judge(GLAY_FragmentBuilder * builder, GLAY_FragmentJudge judge, void * ctx, GLAY_Error * error) {
  return judge_children(builder->children, builder->child_count, &builder->flow, builder->size, 0, 0, judge, ctx, error);
}

bool glay__fragment_seen(const GLAY_Fragment * f, double x, double y, const GLAY_FragmentTransform * perspective,
    const GLAY_Box * owner, double bounds[4]) {
  double at[16], m[16], tmp[16], w, h;
  GLAY_Unit pw, ph;
  Bounds b;
  physical_size(&f->flow, f->size, &pw, &ph);
  w = glay_unit_to_px(pw);
  h = glay_unit_to_px(ph);
  memset(m, 0, sizeof m);
  m[0] = m[5] = m[10] = m[15] = 1.0;
  if (perspective && owner && f->box && parent_element(f->box) == owner) {
    memcpy(m, perspective->m, sizeof m);
  }
  translated(at, m, x, y);
  if (f->has_transform) {
    multiply(tmp, at, f->rare->transform.m);
    memcpy(at, tmp, sizeof at);
  }
  memset(&b, 0, sizeof b);
  if (!project(at, 0, 0, w, h, &b)) {
    return false;
  }
  bounds[0] = b.x0;
  bounds[1] = b.y0;
  bounds[2] = b.x1;
  bounds[3] = b.y1;
  return true;
}

void glay__fragment_child_origin(const GLAY_Fragment * f, size_t i, double * x, double * y) {
  bool clamped = false;
  child_origin(f->children[i].fragment, f->children[i].offset, &f->flow, f->size, x, y, &clamped);
}

GLAY_Result glay__fragment_place(const GLAY_Fragment * fragment, double x, double y, GLAY_FragmentThrough through,
    GLAY_FragmentPlace place, void * ctx, GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_Result r = place_one(fragment, x, y, through, place, ctx, out, error);
  if (r == GLAY_OK && !*out) {
    *out = glay_fragment_ref(mutable_fragment(fragment));
  }
  return r;
}

GLAY_Fragment * glay_fragment_edge_copy(const GLAY_Fragment * fragment) {
  GLAY_Fragment * f;
  GLAY_FragmentTable * table = NULL;
  const bool rare = fragment && (fragment->has_scroll || fragment->has_fieldset);
  if (!fragment) {
    return NULL;
  }
  const GLAY_Allocator * a = fragment->allocator;
  if (!(f = (GLAY_Fragment *)a->calloc_fn(a->ctx, 1, fragment_bytes(0, rare)))) {
    return NULL;
  }
  if (fragment->table) {
    if (!(table = (GLAY_FragmentTable *)a->calloc_fn(a->ctx, 1, sizeof *table))) {
      a->free_fn(a->ctx, f);
      return NULL;
    }
    table->column = fragment->table->column;
    table->collapsed = fragment->table->collapsed;
    table->empty_cell = fragment->table->empty_cell;
    table->has_border = fragment->table->has_border;
    memcpy(table->border, fragment->table->border, sizeof table->border);
  }
  gcu_atomic_size_store(&f->refs, 1);
  f->allocator = a;
  f->flow = fragment->flow;
  f->size = fragment->size;
  f->part = fragment->part;
  f->consumed = fragment->consumed;
  f->unrepeated = fragment->unrepeated;
  f->has_padding = fragment->has_padding;
  memcpy(f->padding, fragment->padding, sizeof f->padding);
  f->has_content = fragment->has_content;
  f->content = fragment->content;
  f->table = table;
  f->count = 1;
  f->rare = &rare_none;
  if (rare) {
    FragmentRare * r = own_rare(f);
    f->has_scroll = fragment->has_scroll;
    f->has_fieldset = fragment->has_fieldset;
    r->scroll = fragment->rare->scroll;
    r->fieldset = fragment->rare->fieldset;
    f->rare = r;
  }
  return f;
}

GLAY_Fragment * glay_fragment_ref(GLAY_Fragment * fragment) {
  if (fragment) {
    gcu_atomic_size_fetch_add(&fragment->refs, 1);
  }
  return fragment;
}

void glay_fragment_unref(GLAY_Fragment * fragment) {
  GLAY_Fragment * list;
  if (!fragment || gcu_atomic_size_fetch_sub(&fragment->refs, 1) != 1) {
    return;
  }
  fragment->next_free = NULL;
  list = fragment;
  while (list) {
    GLAY_Fragment * f = list;
    size_t i;
    list = f->next_free;
    for (i = 0; i < f->child_count; i++) {
      GLAY_Fragment * c = f->children[i].fragment;
      if (gcu_atomic_size_fetch_sub(&c->refs, 1) == 1) {
        c->next_free = list;
        list = c;
      }
    }
    if (f->base) {
      if (gcu_atomic_size_fetch_sub(&f->base->refs, 1) == 1) {
        f->base->next_free = list;
        list = f->base;
      }
    }
    else {
      f->allocator->free_fn(f->allocator->ctx, f->motion);
      f->allocator->free_fn(f->allocator->ctx, f->gaps);
      f->allocator->free_fn(f->allocator->ctx, f->table);
      f->allocator->free_fn(f->allocator->ctx, f->frameset);
      f->allocator->free_fn(f->allocator->ctx, f->region);
      f->allocator->free_fn(f->allocator->ctx, f->math);
      f->allocator->free_fn(f->allocator->ctx, f->tracks);
      glay__subgrid_asks_unref(f->asks);
      glay__subgrid_rows_unref(f->rows);
    }
    glay_break_token_unref(f->break_token);
    sticky_unref(f->sticky);
    if (f->release) {
      f->release(f->attachment);
    }
    f->allocator->free_fn(f->allocator->ctx, f);
  }
}

const GLAY_Box * glay_fragment_box(const GLAY_Fragment * fragment) {
  return fragment->box;
}

const GMARK_CSS_Flow * glay_fragment_flow(const GLAY_Fragment * fragment) {
  return &fragment->flow;
}

GLAY_LogicalSize glay_fragment_size(const GLAY_Fragment * fragment) {
  return fragment->size;
}

GLAY_LogicalSize glay_fragment_size_in(const GLAY_Fragment * fragment, const GMARK_CSS_Flow * flow) {
  GLAY_LogicalSize s = fragment->size;
  if (glay_flow_inline_is_horizontal(&fragment->flow) != glay_flow_inline_is_horizontal(flow)) {
    GLAY_Unit t = s.inline_size;
    s.inline_size = s.block_size;
    s.block_size = t;
  }
  return s;
}

size_t glay_fragment_child_count(const GLAY_Fragment * fragment) {
  return fragment->child_count;
}

const GLAY_Fragment * glay_fragment_child(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count ? fragment->children[index].fragment : NULL;
}

GLAY_LogicalOffset glay_fragment_child_offset(const GLAY_Fragment * fragment, size_t index) {
  GLAY_LogicalOffset zero;
  if (index < fragment->child_count) {
    return fragment->children[index].offset;
  }
  zero.inline_offset = glay_unit_zero();
  zero.block_offset = glay_unit_zero();
  return zero;
}

bool glay_fragment_child_suppressed(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count && fragment->children[index].suppressed;
}

bool glay_fragment_child_fixed(const GLAY_Fragment * fragment, size_t index) {
  return fragment && index < fragment->child_count && fragment->children[index].fixed;
}

GLAY_Baselines glay_fragment_baselines(const GLAY_Fragment * fragment) {
  return fragment->baselines;
}

GLAY_LogicalRect glay_fragment_overflow(const GLAY_Fragment * fragment) {
  return fragment->overflow;
}

bool glay_fragment_clamped(const GLAY_Fragment * fragment) {
  return fragment->clamped;
}

const GLAY_FragmentTransform * glay_fragment_transform(const GLAY_Fragment * fragment) {
  return fragment && fragment->has_transform ? &fragment->rare->transform : NULL;
}

const GLAY_FragmentTransform * glay_fragment_perspective(const GLAY_Fragment * fragment) {
  return fragment && fragment->has_perspective ? &fragment->rare->perspective : NULL;
}

const GLAY_FragmentScroll * glay_fragment_scroll(const GLAY_Fragment * fragment) {
  return fragment && fragment->has_scroll ? &fragment->rare->scroll : NULL;
}

bool glay_fragment_scrolling_area(const GLAY_Fragment * fragment, GLAY_LogicalRect * out) {
  const GLAY_FragmentScroll * s = glay_fragment_scroll(fragment);
  GLAY_Unit is, bs, ie, be, oie, obe;
  bool clamped = false;
  if (!s || !s->scroll_container || !out) {
    return false;
  }
  is = glay_unit_sub(s->scrollport.offset.inline_offset, s->inline_start_reach, &clamped);
  ie = glay_unit_add(s->scrollport.offset.inline_offset, s->scrollport.size.inline_size, &clamped);
  be = glay_unit_add(s->scrollport.offset.block_offset, s->scrollport.size.block_size, &clamped);
  bs = glay_unit_sub(s->scrollport.offset.block_offset, s->block_start_reach, &clamped);
  oie = glay_unit_add(fragment->overflow.offset.inline_offset, fragment->overflow.size.inline_size, &clamped);
  obe = glay_unit_add(fragment->overflow.offset.block_offset, fragment->overflow.size.block_size, &clamped);
  out->offset.inline_offset = is;
  out->offset.block_offset = bs;
  out->size.inline_size = glay_unit_sub(glay_unit_max_of(ie, oie), is, &clamped);
  out->size.block_size = glay_unit_sub(glay_unit_max_of(be, obe), bs, &clamped);
  return true;
}

GLAY_Result glay_fragment_unscrolled_area(const GLAY_Fragment * fragment, const GLAY_LogicalRect * padding_box,
    GLAY_LogicalRect * out, GLAY_Error * error) {
  const GLAY_FragmentScroll * s = glay_fragment_scroll(fragment);
  GLAY_LogicalRect acc;
  GLAY_Unit ie, be;
  bool clamped = false, oom = false;
  if (!fragment || !padding_box || !out || (s && s->scroll_container)) {
    fail(error, GLAY_ERR_INVALID, "An unscrolled area needs a box that is not a scroll container, its padding box and somewhere to go",
        !fragment ? "fragment" : !padding_box ? "padding_box" : !out ? "out" : "fragment");
    return GLAY_ERR_INVALID;
  }
  acc = *padding_box;
  children_overflow(fragment->children, fragment->child_count, fragment->box, &fragment->flow, fragment->size,
      fragment->has_perspective ? &fragment->rare->perspective : NULL, fragment->preserve_3d, NULL, NULL, &acc, &clamped, &oom);
  if (oom) {
    fail(error, GLAY_ERR_OOM, "Out of memory", NULL);
    return GLAY_ERR_OOM;
  }
  /* Nothing toward a start side is scrolled to: the area starts where the padding box does. */
  ie = glay_unit_add(acc.offset.inline_offset, acc.size.inline_size, &clamped);
  be = glay_unit_add(acc.offset.block_offset, acc.size.block_size, &clamped);
  out->offset = padding_box->offset;
  out->size.inline_size = glay_unit_sub(ie, padding_box->offset.inline_offset, &clamped);
  out->size.block_size = glay_unit_sub(be, padding_box->offset.block_offset, &clamped);
  return GLAY_OK;
}

/* The whole device px at or under `raw`, in units. */
static int64_t whole_px_down(int64_t raw) {
  const int64_t rest = raw % GLAY_UNIT_PER_PX;
  return raw - (rest < 0 ? rest + GLAY_UNIT_PER_PX : rest);
}

/* The nearest whole device px, the larger of two equally near. */
static int64_t whole_px(int64_t raw) {
  return whole_px_down(raw + GLAY_UNIT_PER_PX / 2);
}

/* Whether offsets grow toward the right or the bottom on an axis whose end is on side `end`. The rules for whole px are
   about the page's directions, not the box's: Chromium's, measured with content to either side at ratios of 1, 1.5 and
   2.25 (cssom-view-1 says nothing of a position's precision). */
static bool grows(GMARK_CSS_Side end) {
  return end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_BOTTOM;
}

/* The offsets one axis has, `reach` past its start and `size` in all less the scrollport's `port`. */
static void scroll_range(GMARK_CSS_Side end, GLAY_Unit size, GLAY_Unit port, GLAY_Unit reach, GLAY_Unit * least, GLAY_Unit * most) {
  int64_t range = (int64_t)glay_unit_to_raw(size) - glay_unit_to_raw(port);
  int64_t lo = -(int64_t)glay_unit_to_raw(reach), hi;
  range = range > 0 ? range : 0;
  hi = range + lo > 0 ? range + lo : 0;
  if (grows(end)) {
    lo = -whole_px_down(-lo);
    hi = whole_px(hi);
  }
  else {
    /* toward the left or the top: the offset is the position's opposite */
    lo = -whole_px(-lo);
    hi = whole_px_down(hi);
  }
  *least = glay_unit_from_raw(lo, NULL);
  *most = glay_unit_from_raw(hi, NULL);
}

bool glay_fragment_scroll_range(const GLAY_Fragment * fragment, GLAY_ScrollRange * out) {
  const GLAY_FragmentScroll * s = glay_fragment_scroll(fragment);
  GLAY_LogicalRect area;
  if (!out || !glay_fragment_scrolling_area(fragment, &area)) {
    return false;
  }
  scroll_range(gmark_css_flow_inline_side(&fragment->flow, true), area.size.inline_size, s->scrollport.size.inline_size,
      s->inline_start_reach, &out->inline_min, &out->inline_max);
  scroll_range(gmark_css_flow_block_side(&fragment->flow, true), area.size.block_size, s->scrollport.size.block_size,
      s->block_start_reach, &out->block_min, &out->block_max);
  return true;
}

static GLAY_Unit scroll_at(GMARK_CSS_Side end, GLAY_Unit wanted, GLAY_Unit least, GLAY_Unit most) {
  const int64_t raw = glay_unit_to_raw(wanted);
  const GLAY_Unit at = glay_unit_from_raw(grows(end) ? whole_px(raw) : -whole_px(-raw), NULL);
  return glay_unit_min_of(glay_unit_max_of(at, least), most);
}

bool glay_fragment_scroll_position(const GLAY_Fragment * fragment, const GLAY_ScrollState * wanted, GLAY_ScrollState * used) {
  GLAY_ScrollRange range;
  GLAY_ScrollState at;
  if (!used || !glay_fragment_scroll_range(fragment, &range)) {
    return false;
  }
  memset(&at, 0, sizeof at);
  at.size = sizeof at;
  at.scrolled = wanted ? wanted->scrolled : 0;
  at.inline_offset = scroll_at(gmark_css_flow_inline_side(&fragment->flow, true),
      wanted ? wanted->inline_offset : glay_unit_zero(), range.inline_min, range.inline_max);
  at.block_offset = scroll_at(gmark_css_flow_block_side(&fragment->flow, true),
      wanted ? wanted->block_offset : glay_unit_zero(), range.block_min, range.block_max);
  *used = at;
  return true;
}

const GLAY_BreakToken * glay_fragment_break_token(const GLAY_Fragment * fragment) {
  return fragment->break_token;
}

void glay_fragment_builder_set_unrepeated_edges(GLAY_FragmentBuilder * builder, bool start, bool end) {
  builder->unrepeated = (uint8_t)((start ? 1u : 0u) | (end ? 2u : 0u));
}

bool glay_fragment_edge_unrepeated(const GLAY_Fragment * fragment, bool end) {
  return (fragment->unrepeated >> (end ? 1 : 0)) & 1u;
}

GLAY_FragmentPart glay_fragment_part(const GLAY_Fragment * fragment) {
  return fragment->part;
}

GLAY_Unit glay_fragment_consumed_block_size(const GLAY_Fragment * fragment) {
  return fragment->consumed;
}

/* ---- results ---- */

/** The space a result was made for: its exclusions referenced, its environment copied. Never written once made. Results made
    for the same space hold one (where it refers to nothing counted). */
typedef struct GLAY_ResultKey {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_ConstraintSpace space;
  GLAY_Environment environment;
} Key;

static GLAY_Result check_key(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error) {
  GLAY_Result r;
  if (!deps || !key) {
    fail(error, GLAY_ERR_INVALID, "A result needs its dependency report and the space it was made for", NULL);
    return GLAY_ERR_INVALID;
  }
  r = glay_space_check(key, error);
  if (r != GLAY_OK) {
    return r;
  }
  return glay_deps_check(deps, key, error);
}

void glay__result_key_unref(Key * k) {
  if (!k || gcu_atomic_size_fetch_sub(&k->refs, 1) != 1) {
    return;
  }
  glay_exclusions_unref(k->space.exclusions);
  glay__wrap_unref(k->space.wrap);
  glay__subgrid_unref(k->space.subgrid);
  glay_break_point_unref(k->space.stop_at);
  glay__placed_unref(k->space.placed);
  k->allocator->free_fn(k->allocator->ctx, k);
}

static uint64_t key_mix(uint64_t h, const void * bytes, size_t length) {
  const unsigned char * b = (const unsigned char *)bytes;
  size_t i = 0;
  for (; i + 8 <= length; i += 8) {
    uint64_t word;
    memcpy(&word, b + i, sizeof word);
    h = (h ^ word) * UINT64_C(0x100000001b3);
    h ^= h >> 29;
  }
  for (; i < length; i++) {
    h = (h ^ b[i]) * UINT64_C(0x100000001b3);
  }
  return h;
}

/* The two spaces byte for byte, but for where each has its environment, and the environments likewise. (Bytes that differ
   only in padding make two keys where one would have done.) */
static bool key_holds(const Key * k, const GLAY_ConstraintSpace * space) {
  const size_t at = offsetof(GLAY_ConstraintSpace, environment), after = at + sizeof space->environment;
  return memcmp(&k->space, space, at) == 0 &&
         memcmp((const char *)&k->space + after, (const char *)space + after, sizeof *space - after) == 0 &&
         !k->space.environment == !space->environment &&
         (!space->environment || memcmp(&k->environment, space->environment, sizeof k->environment) == 0);
}

/* Whether the tree of `box` may hold a key for `space`, and if so its place: not one that holds something counted, which
   would then be held for as long as the tree is. */
static Key ** key_slot(const GLAY_Allocator * allocator, const GLAY_Box * box, const GLAY_ConstraintSpace * space) {
  const size_t at = offsetof(GLAY_ConstraintSpace, environment), after = at + sizeof space->environment;
  uint64_t h;
  if (space->exclusions || space->wrap || space->subgrid || space->stop_at || space->placed) {
    return NULL;
  }
  h = key_mix(UINT64_C(0xcbf29ce484222325), space, at);
  h = key_mix(h, (const char *)space + after, sizeof *space - after);
  if (space->environment) {
    h = key_mix(h, space->environment, sizeof *space->environment);
  }
  return glay__box_key_slot(box, allocator, h ^ (h >> 32));
}

/* A key of its own for `space`; NULL without memory. */
static Key * key_new(const GLAY_Allocator * allocator, const GLAY_ConstraintSpace * space) {
  Key * k = (Key *)allocator->calloc_fn(allocator->ctx, 1, sizeof *k);
  if (!k) {
    return NULL;
  }
  gcu_atomic_size_init(&k->refs, 1);
  k->allocator = allocator;
  memcpy(&k->space, space, sizeof k->space);
  k->space.exclusions = glay_exclusions_ref(space->exclusions);
  k->space.wrap = glay__wrap_ref(space->wrap);
  k->space.subgrid = glay__subgrid_ref(space->subgrid);
  k->space.stop_at = glay_break_point_ref(space->stop_at);
  k->space.placed = glay__placed_ref(space->placed);
  if (space->environment) {
    memcpy(&k->environment, space->environment, sizeof k->environment);
    k->space.environment = &k->environment;
  }
  return k;
}

/* Give `*held` the key that the tree of `box` has for the same space, or give the tree this one. Where nothing has read the
   key yet: the one let go may be freed. */
static void key_share(Key ** held, const GLAY_Box * box) {
  Key ** slot = key_slot((*held)->allocator, box, &(*held)->space);
  if (!slot) {
    return;
  }
  if (*slot && *slot != *held && key_holds(*slot, &(*held)->space)) {
    gcu_atomic_size_fetch_add(&(*slot)->refs, 1);
    glay__result_key_unref(*held);
    *held = *slot;
  }
  else if (*slot != *held) {
    glay__result_key_unref(*slot);
    gcu_atomic_size_fetch_add(&(*held)->refs, 1);
    *slot = *held;
  }
}

struct GLAY_LayoutResult {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_Fragment * fragment;
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  Key * key;
  bool key_shared; /* glay__layout_result_share_key() was asked */
  GLAY_Diagnostic * diagnostics; /* NULL: none */
  size_t diagnostic_count;
  GLAY_OutOfFlow out_of_flow[];
};

GLAY_Result glay_layout_result_create(const GLAY_Allocator * allocator, GLAY_Fragment * fragment,
    const GLAY_LayoutOutputs * outputs, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_LayoutResult * r;
  GLAY_Result status;
  size_t n = outputs ? outputs->out_of_flow_count : 0;
  size_t m = outputs ? outputs->refusal_count : 0;
  size_t i, at;
  if (!fragment || !out) {
    fail(error, GLAY_ERR_INVALID, "A layout result needs a fragment and somewhere to go", NULL);
    return GLAY_ERR_INVALID;
  }
  if (n && !outputs->out_of_flow) {
    fail(error, GLAY_ERR_INVALID, "The out-of-flow list is NULL with a count", "out_of_flow");
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < n; i++) {
    if (!outputs->out_of_flow[i].box) {
      fail(error, GLAY_ERR_INVALID, "An out-of-flow entry has no box", "out_of_flow");
      return GLAY_ERR_INVALID;
    }
  }
  if (m && !outputs->refusals) {
    fail(error, GLAY_ERR_INVALID, "The refusal list is NULL with a count", "refusals");
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < m; i++) {
    if (!outputs->refusals[i].box || !outputs->refusals[i].feature || !outputs->refusals[i].step) {
      fail(error, GLAY_ERR_INVALID, "A refusal has no box, feature or step", "refusals");
      return GLAY_ERR_INVALID;
    }
  }
  if (outputs && (glay_unit_cmp(outputs->start_margin_strut.positive, glay_unit_zero()) < 0 ||
                     glay_unit_cmp(outputs->start_margin_strut.negative, glay_unit_zero()) > 0)) {
    fail(error, GLAY_ERR_INVALID, "The start margin strut's positive part is negative or its negative part positive", "start_margin_strut");
    return GLAY_ERR_INVALID;
  }
  if (outputs && (glay_unit_cmp(outputs->end_margin_strut.positive, glay_unit_zero()) < 0 ||
                     glay_unit_cmp(outputs->end_margin_strut.negative, glay_unit_zero()) > 0)) {
    fail(error, GLAY_ERR_INVALID, "The end margin strut's positive part is negative or its negative part positive", "end_margin_strut");
    return GLAY_ERR_INVALID;
  }
  if (outputs && ((outputs->has_shortage && glay_unit_cmp(outputs->shortage, glay_unit_zero()) <= 0) ||
                     negative(outputs->tallest_unbreakable))) {
    fail(error, GLAY_ERR_INVALID, "The shortage is not greater than zero, or the tallest unbreakable size is negative", "shortage");
    return GLAY_ERR_INVALID;
  }
  status = check_key(deps, key, error);
  if (status != GLAY_OK) {
    return status;
  }
  if (n > (SIZE_MAX / 2 - sizeof(GLAY_LayoutResult)) / sizeof(GLAY_OutOfFlow) ||
      m > (SIZE_MAX / 2 - _Alignof(GLAY_LayoutRefusal)) / sizeof(GLAY_LayoutRefusal)) {
    fail(error, GLAY_ERR_OOM, "The out-of-flow list or the refusals are too long to allocate", NULL);
    return GLAY_ERR_OOM;
  }
  /* The refusals follow the out-of-flow list in the same block, aligned for their pointers. */
  at = sizeof(GLAY_LayoutResult) + n * sizeof(GLAY_OutOfFlow);
  at = (at + _Alignof(GLAY_LayoutRefusal) - 1) / _Alignof(GLAY_LayoutRefusal) * _Alignof(GLAY_LayoutRefusal);
  allocator = pick(allocator);
  r = (GLAY_LayoutResult *)allocator->calloc_fn(allocator->ctx, 1, at + m * sizeof(GLAY_LayoutRefusal));
  if (!r) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a layout result", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = allocator;
  r->fragment = glay_fragment_ref(fragment);
  if (outputs) {
    r->outputs = *outputs;
    r->outputs.exclusions = glay_exclusions_ref(outputs->exclusions);
    r->outputs.best_break = glay_break_point_ref(outputs->best_break);
    r->outputs.placed = glay__placed_ref(outputs->placed);
  }
  if (n) {
    memcpy(r->out_of_flow, outputs->out_of_flow, n * sizeof(GLAY_OutOfFlow));
    for (i = 0; i < n; i++) {
      (void)glay__ahead_ref(r->out_of_flow[i].ahead);
    }
  }
  r->outputs.out_of_flow = n ? r->out_of_flow : NULL;
  r->outputs.out_of_flow_count = n;
  if (m) {
    GLAY_LayoutRefusal * list = (GLAY_LayoutRefusal *)(void *)((char *)r + at);
    memcpy(list, outputs->refusals, m * sizeof(GLAY_LayoutRefusal));
    r->outputs.refusals = list;
  }
  else {
    r->outputs.refusals = NULL;
  }
  r->outputs.refusal_count = m;
  r->deps = *deps;
  r->key = key_new(allocator, key);
  if (!r->key) {
    glay_layout_result_unref(r);
    fail(error, GLAY_ERR_OOM, "Out of memory making a layout result", NULL);
    return GLAY_ERR_OOM;
  }
  *out = r;
  return GLAY_OK;
}

GLAY_LayoutResult * glay_layout_result_ref(GLAY_LayoutResult * result) {
  if (result) {
    gcu_atomic_size_fetch_add(&result->refs, 1);
  }
  return result;
}

void glay_layout_result_unref(GLAY_LayoutResult * result) {
  if (!result || gcu_atomic_size_fetch_sub(&result->refs, 1) != 1) {
    return;
  }
  glay_fragment_unref(result->fragment);
  glay_exclusions_unref(result->outputs.exclusions);
  glay_break_point_unref(result->outputs.best_break);
  glay__placed_unref(result->outputs.placed);
  for (size_t i = 0; i < result->outputs.out_of_flow_count; i++) {
    glay__ahead_unref(result->out_of_flow[i].ahead);
  }
  glay__result_key_unref(result->key);
  result->allocator->free_fn(result->allocator->ctx, result->diagnostics);
  result->allocator->free_fn(result->allocator->ctx, result);
}

uint64_t glay__fragment_count(const GLAY_Fragment * fragment) {
  return fragment->count;
}

bool glay__layout_result_diagnose(GLAY_LayoutResult * result, const GLAY_Diagnostic * diagnostics, size_t count) {
  GLAY_Diagnostic * copy;
  /* A result given out before is the same layout's answer, its diagnostics with it. */
  if (!count || result->diagnostics) {
    return true;
  }
  copy = (GLAY_Diagnostic *)result->allocator->malloc_fn(result->allocator->ctx, count * sizeof *copy);
  if (!copy) {
    return false;
  }
  memcpy(copy, diagnostics, count * sizeof *copy);
  result->diagnostics = copy;
  result->diagnostic_count = count;
  return true;
}

const GLAY_Diagnostic * glay_layout_result_diagnostics(const GLAY_LayoutResult * result, size_t * count) {
  if (count) {
    *count = result ? result->diagnostic_count : 0;
  }
  return result ? result->diagnostics : NULL;
}

bool glay_layout_result_clamped(const GLAY_LayoutResult * result) {
  return result && result->fragment->clamped_inside;
}

const GLAY_Fragment * glay_layout_result_fragment(const GLAY_LayoutResult * result) {
  return result->fragment;
}

double glay_layout_result_device_pixel_ratio(const GLAY_LayoutResult * result) {
  return glay__device_pixel_ratio(result->key->space.environment);
}

const GLAY_LayoutOutputs * glay_layout_result_outputs(const GLAY_LayoutResult * result) {
  return &result->outputs;
}

const GLAY_Dependencies * glay_layout_result_deps(const GLAY_LayoutResult * result) {
  return &result->deps;
}

const GLAY_ConstraintSpace * glay_layout_result_key(const GLAY_LayoutResult * result) {
  return &result->key->space;
}

bool glay_layout_result_admits(const GLAY_LayoutResult * result, const GLAY_ConstraintSpace * space) {
  return glay_deps_admits(&result->deps, &result->key->space, space);
}

struct GLAY_MeasureResult {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_Unit min_content;
  GLAY_Unit max_content;
  bool clamped;
  GLAY_Dependencies deps;
  Key * key;
  bool key_shared;      /* glay__measure_result_share_key() was asked */
  GLAY_SubgridAsks * asks; /* what a subgrid's items ask of the parent's tracks */
  GLAY_Unit table_automatic; /* a table's preferred size under `width: auto` */
  GLAY_Unit table_captions;  /* and the widest min-content contribution of its captions */
  GLAY_TableEdges table_edges;
  GLAY_CharacterSides character_sides;
};

GLAY_Result glay_measure_result_create(const GLAY_Allocator * allocator, GLAY_Unit min_content,
    GLAY_Unit max_content, bool clamped, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_MeasureResult ** out, GLAY_Error * error) {
  GLAY_MeasureResult * r;
  GLAY_Result status;
  if (!out || negative(min_content) || glay_unit_cmp(max_content, min_content) < 0) {
    fail(error, GLAY_ERR_INVALID, "A measure result needs somewhere to go, a non-negative min-content size and a max-content size at least as large", NULL);
    return GLAY_ERR_INVALID;
  }
  status = check_key(deps, key, error);
  if (status != GLAY_OK) {
    return status;
  }
  allocator = pick(allocator);
  r = (GLAY_MeasureResult *)allocator->calloc_fn(allocator->ctx, 1, sizeof(*r));
  if (!r) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a measure result", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = allocator;
  r->min_content = min_content;
  r->max_content = max_content;
  r->clamped = clamped;
  r->deps = *deps;
  r->key = key_new(allocator, key);
  if (!r->key) {
    allocator->free_fn(allocator->ctx, r);
    fail(error, GLAY_ERR_OOM, "Out of memory making a measure result", NULL);
    return GLAY_ERR_OOM;
  }
  *out = r;
  return GLAY_OK;
}

void glay__measure_result_share_key(GLAY_MeasureResult * result, const GLAY_Box * box) {
  if (!result->key_shared) {
    result->key_shared = true;
    key_share(&result->key, box);
  }
}

void glay__layout_result_share_key(GLAY_LayoutResult * result, const GLAY_Box * box) {
  if (!result->key_shared) {
    result->key_shared = true;
    key_share(&result->key, box);
  }
}

void glay__measure_result_set_asks(GLAY_MeasureResult * result, GLAY_SubgridAsks * asks) {
  glay__subgrid_asks_unref(result->asks);
  result->asks = asks;
}

GLAY_SubgridAsks * glay__measure_result_asks(const GLAY_MeasureResult * result) {
  return result->asks;
}

void glay__measure_result_set_table_automatic(GLAY_MeasureResult * result, GLAY_Unit automatic) {
  result->table_automatic = automatic;
}

GLAY_Unit glay__measure_result_table_automatic(const GLAY_MeasureResult * result) {
  return result->table_automatic;
}

void glay__measure_result_set_table_captions(GLAY_MeasureResult * result, GLAY_Unit captions) {
  result->table_captions = captions;
}

GLAY_Unit glay__measure_result_table_captions(const GLAY_MeasureResult * result) {
  return result->table_captions;
}

void glay__measure_result_set_table_edges(GLAY_MeasureResult * result, GLAY_TableEdges edges) {
  result->table_edges = edges;
}

GLAY_TableEdges glay__measure_result_table_edges(const GLAY_MeasureResult * result) {
  return result->table_edges;
}

void glay__measure_result_set_character_sides(GLAY_MeasureResult * result, GLAY_CharacterSides sides) {
  result->character_sides = sides;
}

GLAY_CharacterSides glay__measure_result_character_sides(const GLAY_MeasureResult * result) {
  return result->character_sides;
}

GLAY_MeasureResult * glay_measure_result_ref(GLAY_MeasureResult * result) {
  if (result) {
    gcu_atomic_size_fetch_add(&result->refs, 1);
  }
  return result;
}

void glay_measure_result_unref(GLAY_MeasureResult * result) {
  if (!result || gcu_atomic_size_fetch_sub(&result->refs, 1) != 1) {
    return;
  }
  glay__result_key_unref(result->key);
  glay__subgrid_asks_unref(result->asks);
  result->allocator->free_fn(result->allocator->ctx, result);
}

GLAY_Unit glay_measure_result_min_content(const GLAY_MeasureResult * result) {
  return result->min_content;
}

GLAY_Unit glay_measure_result_max_content(const GLAY_MeasureResult * result) {
  return result->max_content;
}

bool glay_measure_result_clamped(const GLAY_MeasureResult * result) {
  return result->clamped;
}

const GLAY_Dependencies * glay_measure_result_deps(const GLAY_MeasureResult * result) {
  return &result->deps;
}

const GLAY_ConstraintSpace * glay_measure_result_key(const GLAY_MeasureResult * result) {
  return &result->key->space;
}

bool glay_measure_result_admits(const GLAY_MeasureResult * result, const GLAY_ConstraintSpace * space) {
  return glay_deps_admits(&result->deps, &result->key->space, space);
}

GLAY_Unit glay_fit_content(GLAY_Unit min_content, GLAY_Unit max_content, GLAY_Size available) {
  switch (available.kind) {
    case GLAY_SIZE_DEFINITE:
      return glay_unit_min_of(max_content, glay_unit_max_of(min_content, available.value));
    case GLAY_SIZE_MIN_CONTENT:
      return glay_unit_min_of(max_content, glay_unit_max_of(min_content, glay_unit_zero()));
    default: /* a max-content constraint or indefinite space: the stretch-fit size is infinite */
      return max_content;
  }
}

/* ---- sticky positioning (CSS Positioned Layout 3, 3.4) ----

   The flow lays a sticky box out as any other and marks its fragment in its parent. Each fragment's list holds the
   marked boxes below it, their rectangles brought into its own border box as it is finished; a scroll container's takes
   the axes it scrolls, and only the others go on up. */

static void marked_release(GLAY_FragmentBuilder * builder) {
  for (size_t i = 0; i < builder->marked_count; i++) {
    mark_unref(builder->marked[i].mark);
  }
  builder->allocator->free_fn(builder->allocator->ctx, builder->marked);
}

static GLAY_Result marked_add(GLAY_FragmentBuilder * builder, size_t child, size_t of, Mark * mark, const GLAY_Box * box,
    GLAY_Error * error) {
  if (builder->marked_count == builder->marked_capacity) {
    size_t grown = builder->marked_capacity ? builder->marked_capacity * 2 : 4;
    Marked * bigger = grown > SIZE_MAX / sizeof(Marked) ? NULL
        : (Marked *)builder->allocator->realloc_fn(builder->allocator->ctx, builder->marked, grown * sizeof(Marked));
    if (!bigger) {
      mark_unref(mark);
      fail(error, GLAY_ERR_OOM, "Out of memory marking a sticky box", NULL);
      return GLAY_ERR_OOM;
    }
    builder->marked = bigger;
    builder->marked_capacity = grown;
  }
  builder->marked[builder->marked_count].child = child;
  builder->marked[builder->marked_count].of = of;
  builder->marked[builder->marked_count].mark = mark;
  builder->marked[builder->marked_count].box = box;
  builder->marked_count++;
  return GLAY_OK;
}

GLAY_Result glay__fragment_builder_mark_sticky(GLAY_FragmentBuilder * builder, size_t index, const GLAY_StickyMark * mark,
    const GLAY_Box * piece_of, GLAY_Error * error) {
  Mark * m = (Mark *)builder->allocator->malloc_fn(builder->allocator->ctx, sizeof *m);
  if (!m) {
    mark->release(mark->data);
    fail(error, GLAY_ERR_OOM, "Out of memory marking a sticky box", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&m->refs, 1);
  m->allocator = builder->allocator;
  m->m = *mark;
  return marked_add(builder, index, SIZE_MAX, m, piece_of, error);
}

GLAY_Result glay__fragment_builder_follow_sticky(GLAY_FragmentBuilder * builder, size_t index, size_t of,
    GLAY_Error * error) {
  return marked_add(builder, index, of, NULL, NULL, error);
}

GLAY_Result glay__fragment_builder_follow_inline(GLAY_FragmentBuilder * builder, size_t index, const GLAY_Box * box,
    GLAY_Error * error) {
  return marked_add(builder, index, SIZE_MAX, NULL, box, error);
}

void glay__fragment_builder_set_sticky_containing(GLAY_FragmentBuilder * builder) {
  builder->sticky_containing = true;
}

/* A logical rectangle of a fragment of `flow` and `size`, physical. */
static bool area_of(const GMARK_CSS_Flow * flow, GLAY_LogicalSize size, const GLAY_LogicalRect * r, Area * out) {
  bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  GLAY_PhysicalRect p;
  bool clamped = false;
  if (glay_logical_to_physical(flow, horizontal ? size.inline_size : size.block_size,
          horizontal ? size.block_size : size.inline_size, r, &p, &clamped) != GLAY_OK) {
    return false;
  }
  out->x = p.x;
  out->y = p.y;
  out->width = p.width;
  out->height = p.height;
  return true;
}

/* The list of the fragment `f`, whose children are `builder`'s; false for want of memory, or an inset that would not
   resolve (`*r`). */
/* The GLAY_Box whose fragment an entry of `builder`'s list is of. */
static const GLAY_Box * entry_box(const GLAY_FragmentBuilder * builder, const Sticky * e) {
  if (e->as) {
    return e->as;
  }
  const GLAY_Fragment * f = builder->children[e->child].fragment;
  return (e->inner == SIZE_MAX ? f : sticky_fragment(f, e->inner))->box;
}

/* What makes boxes' sticky fragments one box's: the element, or pseudo-element, and the mode. An inline box a block
   broke is several boxes (CSS 2 §9.2.1.1). */
typedef struct Boxed {
  const void * node;
  const GLAY_Mode * mode;
  int pseudo;
  size_t entry;
} Boxed;

static Boxed boxed_of(const GLAY_Box * box, size_t entry) {
  Boxed b = {NULL, NULL, 0, entry};
  b.node = glay__box_alone(box) ? NULL : glay_box_node(box);
  if (!b.node) {
    b.node = box; /* a box with no element is itself alone */
  }
  b.mode = glay_box_mode(box);
  b.pseudo = (int)glay_box_pseudo(box);
  return b;
}

static int key_compare(const Boxed * x, const Boxed * y) {
  if (x->node != y->node) {
    return (uintptr_t)x->node < (uintptr_t)y->node ? -1 : 1;
  }
  if (x->mode != y->mode) {
    return (uintptr_t)x->mode < (uintptr_t)y->mode ? -1 : 1;
  }
  return x->pseudo < y->pseudo ? -1 : x->pseudo > y->pseudo;
}

static int boxed_compare(const void * a, const void * b) {
  const Boxed * x = (const Boxed *)a, * y = (const Boxed *)b;
  int by_key = key_compare(x, y);
  if (by_key) {
    return by_key;
  }
  return x->entry < y->entry ? -1 : x->entry > y->entry;
}

static void area_union(Area * a, const Area * b, bool * clamped) {
  GLAY_Unit right = glay_unit_max_of(glay_unit_add(a->x, a->width, clamped), glay_unit_add(b->x, b->width, clamped));
  GLAY_Unit bottom = glay_unit_max_of(glay_unit_add(a->y, a->height, clamped), glay_unit_add(b->y, b->height, clamped));
  a->x = glay_unit_min_of(a->x, b->x);
  a->y = glay_unit_min_of(a->y, b->y);
  a->width = glay_unit_sub(right, a->x, clamped);
  a->height = glay_unit_sub(bottom, a->y, clamped);
}

/* The fragment whose content box entry `e` of `builder`'s list has for its containing block. NULL: that is further up. */
static const GLAY_Fragment * entry_containing(const GLAY_FragmentBuilder * builder, const Sticky * e) {
  const GLAY_Fragment * f = builder->children[e->child].fragment, * found = NULL;
  size_t index = e->inner;
  for (;;) {
    if (index != SIZE_MAX && f->sticky->e[index].own_content) {
      found = f;
    }
    if (index == SIZE_MAX) {
      return found;
    }
    e = &f->sticky->e[index];
    f = f->children[e->child].fragment;
    index = e->inner;
  }
}

/* CSS Positioned Layout 3, 3.4 shifts a box: the fragments of one inline box, on however many lines, are one box, which
   is constrained where all of them are and moves as one. They are in the list of the block that holds the lines, where
   they are joined under the first; false for want of memory. Those of a box that columns divide move as one too: they
   are in several fragments of its containing block, and are measured end to end once all are there (sticky_stitch()). */
static bool sticky_group(const GLAY_FragmentBuilder * builder, StickyList * l, bool * clamped) {
  const GLAY_Allocator * a = builder->allocator;
  size_t n = 0;
  Boxed * boxed = (Boxed *)a->malloc_fn(a->ctx, l->count * sizeof *boxed);
  if (!boxed) {
    return false;
  }
  for (size_t i = 0; i < l->count; i++) {
    if (l->e[i].mark && l->e[i].group == SIZE_MAX) {
      boxed[n] = boxed_of(entry_box(builder, &l->e[i]), i);
      n++;
    }
  }
  if (n > 1) {
    qsort(boxed, n, sizeof *boxed, boxed_compare);
  }
  for (size_t i = 1, first = 0; i < n; i++) {
    if (key_compare(&boxed[i], &boxed[first])) {
      first = i;
      continue;
    }
    if (entry_containing(builder, &l->e[boxed[first].entry]) ==
        entry_containing(builder, &l->e[boxed[i].entry])) {
      area_union(&l->e[boxed[first].entry].box, &l->e[boxed[i].entry].box, clamped);
    }
    l->e[boxed[i].entry].group = boxed[first].entry;
  }
  for (size_t i = 0; i < l->count; i++) {
    /* A member of a member: groups made in two children that are joined here. */
    size_t g = l->e[i].group;
    if (g != SIZE_MAX && l->e[g].group != SIZE_MAX) {
      l->e[i].group = l->e[g].group;
    }
  }
  a->free_fn(a->ctx, boxed);
  return true;
}

/* The area of a scroll container's fragment that the insets of its sticky boxes are taken from, and are percentages of:
   its scrollport less its padding, as both pinned browsers have it (design.md, "Positioning"). False where it does not fit. */
static bool sticky_port(const GLAY_Fragment * f, Area * port, bool * clamped) {
  const GLAY_Unit * p = f->padding;
  if (!area_of(&f->flow, f->size, &f->rare->scroll.scrollport, port)) {
    return false;
  }
  if (f->has_padding) {
    port->x = glay_unit_add(port->x, p[GMARK_CSS_SIDE_LEFT], clamped);
    port->y = glay_unit_add(port->y, p[GMARK_CSS_SIDE_TOP], clamped);
    port->width = glay_unit_max_of(glay_unit_zero(), glay_unit_sub(port->width,
        glay_unit_add(p[GMARK_CSS_SIDE_LEFT], p[GMARK_CSS_SIDE_RIGHT], clamped), clamped));
    port->height = glay_unit_max_of(glay_unit_zero(), glay_unit_sub(port->height,
        glay_unit_add(p[GMARK_CSS_SIDE_TOP], p[GMARK_CSS_SIDE_BOTTOM], clamped), clamped));
  }
  return true;
}

/* A fragment of a containing block that columns divide: where its content begins, the contents of those before it put
   end to end, and its size, along the axis they follow one another on. */
typedef struct Stitch {
  const GLAY_Fragment * f;
  GLAY_Unit start, size;
} Stitch;

/* The fragments of `box` under the children of `builder`, in their order: how many are in `*out`, which holds `*capacity`
   and is grown; SIZE_MAX for want of memory. */
static size_t stitches_of(const GLAY_FragmentBuilder * builder, const GLAY_Box * box, Stitch ** out, size_t * capacity,
    bool * clamped) {
  const GLAY_Allocator * a = builder->allocator;
  const GLAY_Fragment ** stack = NULL;
  size_t count = 0, depth = 0, cap = 0;
  for (size_t k = 0; k < builder->child_count; k++) {
    const GLAY_Fragment * f = builder->children[k].fragment;
    for (;;) {
      const bool found = f->box == box && f->has_content && f->part <= GLAY_FRAGMENT_CONTINUED;
      if (found) {
        if (count == *capacity) {
          size_t grown = *capacity ? *capacity * 2 : 8;
          Stitch * more = grown > SIZE_MAX / sizeof **out ? NULL : (Stitch *)a->realloc_fn(a->ctx, *out, grown * sizeof **out);
          if (!more) {
            goto oom;
          }
          *out = more;
          *capacity = grown;
        }
        Stitch * s = &(*out)[count];
        s->f = f;
        s->start = count ? glay_unit_add(s[-1].start, s[-1].size, clamped) : glay_unit_zero();
        s->size = f->content.size.block_size;
        count++;
      }
      else if (f->child_count > cap - depth) {
        size_t grown = cap ? cap : 16;
        while (grown - depth < f->child_count) {
          grown *= 2;
        }
        const GLAY_Fragment ** more = (const GLAY_Fragment **)a->realloc_fn(a->ctx, (void *)stack, grown * sizeof *more);
        if (!more) {
          goto oom;
        }
        stack = more;
        cap = grown;
      }
      for (size_t i = found ? 0 : f->child_count; i-- > 0;) {
        stack[depth++] = f->children[i].fragment;
      }
      if (!depth) {
        break;
      }
      f = stack[--depth];
    }
  }
  a->free_fn(a->ctx, (void *)stack);
  return count;
oom:
  a->free_fn(a->ctx, (void *)stack);
  return SIZE_MAX;
}

/* The boxes of `l`, the list of the scroll container `builder` makes, that are in a containing block which columns
   divide: one that they divide too is as high as its pieces are end to end, and it may go on past the column it is in as
   far as what follows it in the later ones is high. Where the blocks go up or to the left it may not: there both pinned
   browsers keep it in the first piece's column (design.md, "Positioning"). False for want of memory. */
static bool sticky_stitch(const GLAY_FragmentBuilder * builder, StickyList * l, bool * clamped) {
  const GLAY_Allocator * a = builder->allocator;
  Stitch * all = NULL;
  size_t capacity = 0;
  bool fits = true;
  for (size_t i = 0; i < l->count && fits; i++) {
    Sticky * e = &l->e[i];
    size_t count, own = SIZE_MAX;
    const GLAY_Fragment * in = e->mark && e->group == SIZE_MAX && e->claimed ? entry_containing(builder, e) : NULL;
    if (!in || !in->break_token) {
      continue;
    }
    count = stitches_of(builder, in->box, &all, &capacity, clamped);
    fits = count != SIZE_MAX;
    for (size_t k = 0; fits && k < count; k++) {
      if (all[k].f == in) {
        own = k;
      }
    }
    if (own == SIZE_MAX) {
      continue;
    }
    const bool vertical = gmark_css_flow_axis(&in->flow, false) == GMARK_CSS_AXIS_VERTICAL; /* the blocks go down or up */
    const GMARK_CSS_Side end = gmark_css_flow_block_side(&in->flow, true);
    const bool high = end == GMARK_CSS_SIDE_BOTTOM || end == GMARK_CSS_SIDE_RIGHT;
    GLAY_Unit * at = vertical ? &e->box.y : &e->box.x, * size = vertical ? &e->box.height : &e->box.width;
    GLAY_Unit * from = vertical ? &e->containing.y : &e->containing.x;
    GLAY_Unit * room = vertical ? &e->containing.height : &e->containing.width;
    /* Where a piece begins in its containing block's fragment, along the blocks. */
    const GLAY_Unit begins = high ? glay_unit_sub(*at, *from, clamped)
        : glay_unit_sub(glay_unit_add(*from, *room, clamped), glay_unit_add(*at, *size, clamped), clamped);
    const GLAY_Unit first = glay_unit_add(all[own].start, begins, clamped);
    GLAY_Unit last = glay_unit_add(first, *size, clamped);
    for (size_t j = i + 1; j < l->count; j++) {
      const Sticky * o = &l->e[j];
      const GLAY_Fragment * there = o->group == i ? entry_containing(builder, o) : NULL;
      size_t k = 0;
      if (!there) {
        continue;
      }
      while (k < count && all[k].f != there) {
        k++;
      }
      if (k == count) {
        continue;
      }
      const GLAY_Unit o_at = vertical ? o->box.y : o->box.x, o_size = vertical ? o->box.height : o->box.width;
      const GLAY_Unit o_from = vertical ? o->containing.y : o->containing.x;
      const GLAY_Unit o_room = vertical ? o->containing.height : o->containing.width;
      const GLAY_Unit o_begins = high ? glay_unit_sub(o_at, o_from, clamped)
          : glay_unit_sub(glay_unit_add(o_from, o_room, clamped), glay_unit_add(o_at, o_size, clamped), clamped);
      last = glay_unit_max_of(last,
          glay_unit_add(glay_unit_add(all[k].start, o_begins, clamped), o_size, clamped));
    }
    const GLAY_Unit whole = glay_unit_sub(last, first, clamped);
    if (high) {
      *room = glay_unit_add(begins, glay_unit_sub(glay_unit_add(all[count - 1].start, all[count - 1].size, clamped), first, clamped),
          clamped);
    }
    else {
      *at = glay_unit_sub(glay_unit_add(*at, *size, clamped), whole, clamped);
    }
    *size = whole;
  }
  a->free_fn(a->ctx, all);
  return fits;
}

static bool sticky_gather(const GLAY_FragmentBuilder * builder, GLAY_Fragment * f, GLAY_Result * r, GLAY_Error * error) {
  const GLAY_Allocator * a = builder->allocator;
  size_t count = builder->marked_count, kept = 0, * at, * map, longest = 0;
  StickyList * l;
  bool clamped = false;
  f->sticky = NULL;
  *r = GLAY_OK;
  for (size_t i = 0; i < builder->child_count; i++) {
    const StickyList * c = builder->children[i].fragment->sticky;
    for (size_t j = 0; c && j < c->count; j++) {
      count += c->e[j].pending != 0;
    }
    if (c && c->count > longest) {
      longest = c->count;
    }
  }
  if (!count) {
    return true;
  }
  if (count > (SIZE_MAX - sizeof(StickyList)) / sizeof(Sticky) || builder->child_count > SIZE_MAX / sizeof *at - longest) {
    goto oom;
  }
  l = (StickyList *)a->calloc_fn(a->ctx, 1, sizeof *l + count * sizeof(Sticky));
  /* `at`: each child's own entry; `map`: a child's list's entries in this one. */
  at = (size_t *)a->malloc_fn(a->ctx, (builder->child_count + longest) * sizeof *at);
  if (!l || !at) {
    a->free_fn(a->ctx, l);
    a->free_fn(a->ctx, at);
    goto oom;
  }
  map = at + builder->child_count;
  gcu_atomic_size_init(&l->refs, 1);
  l->allocator = a;
  for (size_t i = 0; i < builder->child_count; i++) {
    at[i] = SIZE_MAX;
  }
  /* In the children's order, a child's own entry before those below it: an entry comes after the one it is in. */
  {
    size_t next = 0; /* `marked` is in the order of its children */
    for (size_t i = 0; i < builder->child_count; i++) {
      const GLAY_Fragment * child = builder->children[i].fragment;
      const StickyList * c = child->sticky;
      GLAY_LogicalRect rect;
      Area where;
      rect.offset = builder->children[i].offset;
      rect.size = glay_fragment_size_in(child, &f->flow);
      if (!area_of(&f->flow, f->size, &rect, &where)) {
        continue;
      }
      /* A child's entry holds a mark, the box it follows, or both; each further mark of the child, of an inline box it
         is a piece of or its own, is another entry, which follows the one before and takes its place. */
      for (; next < builder->marked_count && builder->marked[next].child <= i; next++) {
        const Marked * m = &builder->marked[next];
        Sticky * e;
        if (m->child != i || (m->of != SIZE_MAX && at[m->of] == SIZE_MAX)) {
          continue;
        }
        if (at[i] == SIZE_MAX) {
          e = &l->e[kept];
          e->child = i;
          e->inner = SIZE_MAX;
          e->parent = SIZE_MAX;
          e->group = SIZE_MAX;
          e->pending = AXIS_X | AXIS_Y;
          e->fixed = builder->children[i].fixed;
          e->box = where;
          at[i] = kept++;
        }
        else if (m->mark && l->e[at[i]].mark) {
          e = &l->e[kept];
          *e = l->e[at[i]];
          e->parent = at[i];
          e->follows = true;
          l->e[at[i]].interim = true;
          at[i] = kept++;
        }
        e = &l->e[at[i]];
        if (m->mark) {
          e->mark = m->mark;
          e->as = m->box;
          gcu_atomic_size_fetch_add(&e->mark->refs, 1);
        }
        else if (m->of != SIZE_MAX) {
          e->parent = at[m->of];
          e->follows = true;
        }
      }
      for (size_t j = 0; c && j < c->count; j++) {
        const Sticky * from = &c->e[j];
        Sticky * e;
        map[j] = SIZE_MAX;
        if (!from->pending) {
          continue;
        }
        e = &l->e[kept];
        *e = *from;
        e->claimed = 0;
        e->own_content = false;
        e->group = from->group != SIZE_MAX && map[from->group] != SIZE_MAX ? map[from->group] : SIZE_MAX;
        e->child = i;
        e->inner = j;
        e->fixed = from->fixed || builder->children[i].fixed;
        if (from->parent != SIZE_MAX && map[from->parent] != SIZE_MAX) {
          e->parent = map[from->parent];
        }
        else {
          e->parent = at[i]; /* inside the child, if that is one */
          e->follows = false;
        }
        e->mover = e->held && from->mover != SIZE_MAX && map[from->mover] != SIZE_MAX ? map[from->mover] : at[i];
        e->box.x = glay_unit_add(e->box.x, where.x, &clamped);
        e->box.y = glay_unit_add(e->box.y, where.y, &clamped);
        e->containing.x = glay_unit_add(e->containing.x, where.x, &clamped);
        e->containing.y = glay_unit_add(e->containing.y, where.y, &clamped);
        if (e->mark) {
          gcu_atomic_size_fetch_add(&e->mark->refs, 1);
        }
        map[j] = kept++;
      }
    }
  }
  l->count = kept;
  f->sticky = l;
  if (kept > 1 && !sticky_group(builder, l, &clamped)) {
    a->free_fn(a->ctx, at);
    goto oom;
  }
  /* What follows an inline box's pieces goes where they do: after the first, which the block's lines gave before it. */
  for (size_t next = 0; next < builder->marked_count; next++) {
    const Marked * m = &builder->marked[next];
    if (m->mark || !m->box || at[m->child] == SIZE_MAX) {
      continue;
    }
    Boxed want = boxed_of(m->box, 0);
    for (size_t h = 0; h < at[m->child]; h++) {
      Boxed have;
      if (l->e[h].mark && l->e[h].group == SIZE_MAX &&
          (have = boxed_of(entry_box(builder, &l->e[h]), h), !key_compare(&have, &want))) {
        l->e[at[m->child]].parent = h;
        l->e[at[m->child]].follows = true;
        break;
      }
    }
  }
  a->free_fn(a->ctx, at);
  if (builder->sticky_containing && f->has_content) {
    Area content;
    if (area_of(&f->flow, f->size, &f->content, &content)) {
      for (size_t i = 0; i < l->count; i++) {
        /* An entry comes after its parent, so one pass finds what each is inside. */
        size_t up = l->e[i].parent;
        l->e[i].inside = up != SIZE_MAX && (!l->e[i].follows || l->e[up].inside);
        if (!l->e[i].contained) {
          l->e[i].contained = true;
          l->e[i].own_content = true;
          l->e[i].containing = content;
          l->e[i].held = l->e[i].inside;
          l->e[i].mover = SIZE_MAX;
        }
      }
    }
  }
  if (f->has_scroll && f->rare->scroll.scroll_container) {
    bool horizontal = gmark_css_flow_axis(&f->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
    uint8_t takes = 0;
    Area port, view;
    if (!area_of(&f->flow, f->size, &f->rare->scroll.scrollport, &port) || !sticky_port(f, &view, &clamped)) {
      return true;
    }
    if (f->rare->scroll.inline_axis != GLAY_OVERFLOW_CLIP) {
      takes |= horizontal ? AXIS_X : AXIS_Y;
    }
    if (f->rare->scroll.block_axis != GLAY_OVERFLOW_CLIP) {
      takes |= horizontal ? AXIS_Y : AXIS_X;
    }
    Area scrolled;
    bool scrolls = false;
    GLAY_LogicalRect extent;
    Area content;
    /* A sticky box whose containing block is the scroll container itself stays in it through all that scrolls in it: the
       scrolling area, less the padding. */
    if (f->has_content && glay_fragment_scrolling_area(f, &extent) && area_of(&f->flow, f->size, &extent, &scrolled) &&
        area_of(&f->flow, f->size, &f->content, &content)) {
      GLAY_Unit left = glay_unit_sub(content.x, port.x, &clamped), top = glay_unit_sub(content.y, port.y, &clamped);
      GLAY_Unit right = glay_unit_sub(glay_unit_add(port.x, port.width, &clamped),
          glay_unit_add(content.x, content.width, &clamped), &clamped);
      GLAY_Unit bottom = glay_unit_sub(glay_unit_add(port.y, port.height, &clamped),
          glay_unit_add(content.y, content.height, &clamped), &clamped);
      scrolled.x = glay_unit_add(scrolled.x, left, &clamped);
      scrolled.y = glay_unit_add(scrolled.y, top, &clamped);
      scrolled.width = glay_unit_sub(glay_unit_sub(scrolled.width, left, &clamped), right, &clamped);
      scrolled.height = glay_unit_sub(glay_unit_sub(scrolled.height, top, &clamped), bottom, &clamped);
      scrolls = true;
    }
    for (size_t i = 0; i < l->count; i++) {
      Sticky * e = &l->e[i];
      if (scrolls && e->own_content) {
        if (takes & AXIS_X) {
          e->containing.x = scrolled.x;
          e->containing.width = scrolled.width;
        }
        if (takes & AXIS_Y) {
          e->containing.y = scrolled.y;
          e->containing.height = scrolled.height;
        }
      }
      e->claimed = e->pending & takes;
      e->pending &= (uint8_t)~takes;
      if (e->claimed && !e->contained) {
        /* The root's: its containing block is the initial one, the scrollport. */
        e->contained = true;
        e->containing = port;
      }
      if (e->claimed && e->mark &&
          (*r = e->mark->m.insets(e->mark->m.data, view.width, view.height, e->set, e->inset, &clamped, error)) !=
              GLAY_OK) {
        return false;
      }
    }
    if (!sticky_stitch(builder, l, &clamped)) {
      goto oom;
    }
  }
  f->clamped = f->clamped || clamped;
  return true;
oom:
  *r = GLAY_ERR_OOM;
  fail(error, GLAY_ERR_OOM, "Out of memory gathering sticky boxes", NULL);
  return false;
}

/* One axis of one box's shift: the box from `at` for `size`, its margins `before` and `after` it, its containing block
   from `low` to `high`, the sticky view rectangle's insets from the scrollport (from `port_low` to `port_high`), and
   whether the containing block's end side is the high one. All where they are seen. */
static GLAY_Unit sticky_axis(GLAY_Unit at, GLAY_Unit size, GLAY_Unit before, GLAY_Unit after, GLAY_Unit low, GLAY_Unit high,
    GLAY_Unit port_low, GLAY_Unit port_high, bool set_low, GLAY_Unit inset_low, bool set_high, GLAY_Unit inset_high,
    bool end_high, bool * clamped) {
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit view_low, view_high, end, room;
  if (!set_low && !set_high) {
    return zero;
  }
  view_low = set_low ? glay_unit_add(port_low, inset_low, clamped) : port_low;
  view_high = set_high ? glay_unit_sub(port_high, inset_high, clamped) : port_high;
  if (glay_unit_cmp(glay_unit_sub(view_high, view_low, clamped), size) < 0) {
    /* The end inset is reduced until the rectangle holds the box. */
    if (end_high) {
      view_high = glay_unit_add(view_low, size, clamped);
    }
    else {
      view_low = glay_unit_sub(view_high, size, clamped);
    }
  }
  end = glay_unit_add(at, size, clamped);
  /* The position box is the margin box, and no shift takes it past the containing block's edges: one that is already
     past an edge does not go further. */
  if (set_low && glay_unit_cmp(at, view_low) < 0) {
    room = glay_unit_max_of(glay_unit_sub(high, glay_unit_add(end, after, clamped), clamped), zero);
    return glay_unit_min_of(glay_unit_sub(view_low, at, clamped), room);
  }
  if (set_high && glay_unit_cmp(end, view_high) > 0) {
    room = glay_unit_max_of(glay_unit_sub(glay_unit_sub(at, before, clamped), low, clamped), zero);
    return glay_unit_sub(zero, glay_unit_min_of(glay_unit_sub(end, view_high, clamped), room), clamped);
  }
  return zero;
}

/* Where a scroll offset toward the end side `end` moves the content: -offset toward the right and bottom, +offset toward
   the left and top. */
static void content_moves(GMARK_CSS_Side end, GLAY_Unit offset, GLAY_Unit * x, GLAY_Unit * y, bool * clamped) {
  GLAY_Unit d = end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_BOTTOM ? glay_unit_sub(glay_unit_zero(), offset, clamped)
                                                                              : offset;
  *(end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_LEFT ? x : y) = d;
}

/* The fragment an entry is of. */
static const GLAY_Fragment * sticky_fragment(const GLAY_Fragment * f, size_t index) {
  for (;;) {
    const Sticky * e = &f->sticky->e[index];
    f = f->children[e->child].fragment;
    if (e->inner == SIZE_MAX) {
      return f;
    }
    index = e->inner;
  }
}

/* What the sticky entries of one scroll container resolve to where its content has moved by (mx, my): each entry's
   whole shift, the part of it that is its own, and the part no fragment it is in carries (its own, and that of what it
   follows). Entry `i` reads those before it that it names (`parent`, `group`), which the caller has resolved. */
typedef struct StickyAt {
  GLAY_Unit (*shift)[2], (*own)[2], (*carried)[2];
  Area port;
  GLAY_Unit mx, my;
  bool clamped;
} StickyAt;

static void sticky_resolve(const StickyList * l, size_t i, StickyAt * at) {
  const Sticky * e = &l->e[i];
  GLAY_Unit px = e->parent == SIZE_MAX ? glay_unit_zero() : at->shift[e->parent][0];
  GLAY_Unit py = e->parent == SIZE_MAX ? glay_unit_zero() : at->shift[e->parent][1];
  GLAY_Unit own_x = glay_unit_zero(), own_y = glay_unit_zero();
  /* What scrolling does to where this one is seen: nothing to one in a box fixed to the viewport. */
  GLAY_Unit sx = e->fixed ? glay_unit_zero() : at->mx, sy = e->fixed ? glay_unit_zero() : at->my;
  if (e->group != SIZE_MAX) {
    own_x = at->own[e->group][0];
    own_y = at->own[e->group][1];
  }
  else if (e->claimed && e->mark) {
    const GLAY_StickyMark * m = &e->mark->m;
    GLAY_Unit dx = glay_unit_add(sx, px, &at->clamped), dy = glay_unit_add(sy, py, &at->clamped);
    /* The containing block of one in a sticky inline box does not move with that box. */
    GLAY_Unit fx = e->follows ? glay_unit_sub(dx, at->carried[e->parent][0], &at->clamped) : dx;
    GLAY_Unit fy = e->follows ? glay_unit_sub(dy, at->carried[e->parent][1], &at->clamped) : dy;
    if (e->held) {
      fx = e->mover == SIZE_MAX ? sx : glay_unit_add(sx, at->shift[e->mover][0], &at->clamped);
      fy = e->mover == SIZE_MAX ? sy : glay_unit_add(sy, at->shift[e->mover][1], &at->clamped);
    }
    GLAY_Unit cx = glay_unit_add(e->containing.x, fx, &at->clamped);
    GLAY_Unit cy = glay_unit_add(e->containing.y, fy, &at->clamped);
    if (e->claimed & AXIS_X) {
      own_x = sticky_axis(glay_unit_add(e->box.x, dx, &at->clamped), e->box.width, m->margin[GMARK_CSS_SIDE_LEFT],
          m->margin[GMARK_CSS_SIDE_RIGHT], cx, glay_unit_add(cx, e->containing.width, &at->clamped), at->port.x,
          glay_unit_add(at->port.x, at->port.width, &at->clamped), e->set[GMARK_CSS_SIDE_LEFT], e->inset[GMARK_CSS_SIDE_LEFT],
          e->set[GMARK_CSS_SIDE_RIGHT], e->inset[GMARK_CSS_SIDE_RIGHT], m->end_right, &at->clamped);
    }
    if (e->claimed & AXIS_Y) {
      own_y = sticky_axis(glay_unit_add(e->box.y, dy, &at->clamped), e->box.height, m->margin[GMARK_CSS_SIDE_TOP],
          m->margin[GMARK_CSS_SIDE_BOTTOM], cy, glay_unit_add(cy, e->containing.height, &at->clamped), at->port.y,
          glay_unit_add(at->port.y, at->port.height, &at->clamped), e->set[GMARK_CSS_SIDE_TOP], e->inset[GMARK_CSS_SIDE_TOP],
          e->set[GMARK_CSS_SIDE_BOTTOM], e->inset[GMARK_CSS_SIDE_BOTTOM], m->end_bottom, &at->clamped);
    }
  }
  at->own[i][0] = own_x;
  at->own[i][1] = own_y;
  at->shift[i][0] = glay_unit_add(px, own_x, &at->clamped);
  at->shift[i][1] = glay_unit_add(py, own_y, &at->clamped);
  at->carried[i][0] = e->follows ? glay_unit_add(at->carried[e->parent][0], own_x, &at->clamped) : own_x;
  at->carried[i][1] = e->follows ? glay_unit_add(at->carried[e->parent][1], own_y, &at->clamped) : own_y;
}

/* The shifts of `l`, the sticky entries of `fragment` as they are claimed in it; `at` has the scrollport and how far the content has moved. */
static GLAY_Result sticky_shifts(const GLAY_Fragment * fragment, const StickyList * l, StickyAt * at, GLAY_StickyShift * out, size_t capacity,
    size_t * count, GLAY_Error * error) {
  size_t n = 0;
  /* Three arrays of the entries, one allocation. */
  at->shift = (GLAY_Unit (*)[2])fragment->allocator->calloc_fn(fragment->allocator->ctx, l->count, 3 * sizeof *at->shift);
  if (!at->shift) {
    fail(error, GLAY_ERR_OOM, "Out of memory resolving sticky boxes", NULL);
    return GLAY_ERR_OOM;
  }
  at->own = at->shift + l->count;
  at->carried = at->own + l->count;
  for (size_t i = 0; i < l->count; i++) {
    sticky_resolve(l, i, at);
    const Sticky * e = &l->e[i];
    if (e->claimed && !e->interim) {
      if (n < capacity) {
        out[n].fragment = sticky_fragment(fragment, i);
        out[n].x = at->carried[i][0];
        out[n].y = at->carried[i][1];
      }
      n++;
    }
  }
  fragment->allocator->free_fn(fragment->allocator->ctx, at->shift);
  *count = n;
  return GLAY_OK;
}

/* A page has no scroll container for its viewport, and CSS Positioned Layout 3, 3.4 no word for what is then "the nearest scrollport". The page
   area is taken, as the box that `fixed` boxes have there (2.1): both ways for what is in one of those. Along the pages the document is one
   strip, which starts at its scrollport's start: only what begins there moves a box in the flow, and none past the part of its containing block
   on this page. Where the strip's scrollport would end no text says, nor any browser that does not take the screen's window for it. */
GLAY_Result glay_page_sticky_shifts(const GLAY_LayoutResult * page, GLAY_StickyShift * out, size_t capacity, size_t * count, GLAY_Error * error) {
  const GLAY_Fragment * area;
  const GLAY_PageReach * reach;
  StickyList * l;
  StickyAt at;
  GLAY_LogicalRect all;
  GMARK_CSS_Side start, end;
  GLAY_Unit before, far;
  GLAY_Result r = GLAY_OK;
  if (!page || !count || (capacity && !out)) {
    fail(error, GLAY_ERR_INVALID, "A page's sticky shifts need a page, somewhere to count them and room for what is asked for", NULL);
    return GLAY_ERR_INVALID;
  }
  *count = 0;
  reach = &glay_layout_result_outputs(page)->page_reach;
  area = glay_layout_result_fragment(page);
  if (!(reach->high > 0) || !area->child_count || !(area = area->children[0].fragment)->sticky) {
    return GLAY_OK; /* no page, or one with nothing of the document */
  }
  memset(&at, 0, sizeof at);
  memset(&all, 0, sizeof all);
  all.size = area->size;
  if (!area_of(&area->flow, area->size, &all, &at.port)) {
    return GLAY_OK;
  }
  l = (StickyList *)area->allocator->malloc_fn(area->allocator->ctx, sizeof *l + area->sticky->count * sizeof(Sticky));
  if (!l) {
    fail(error, GLAY_ERR_OOM, "Out of memory resolving sticky boxes", NULL);
    return GLAY_ERR_OOM;
  }
  l->count = area->sticky->count;
  memcpy(l->e, area->sticky->e, l->count * sizeof(Sticky)); /* (their marks are the area's) */
  start = gmark_css_flow_block_side(&area->flow, false);
  end = gmark_css_flow_block_side(&area->flow, true);
  far = glay_unit_from_px_int(1 << 22, &at.clamped);
  if (!glay_unit_from_px(reach->before, &before, &at.clamped)) {
    before = far;
  }
  for (size_t i = 0; r == GLAY_OK && i < l->count; i++) {
    Sticky * e = &l->e[i];
    e->claimed = e->pending;
    if (!e->claimed) {
      continue;
    }
    if (!e->contained) { /* the root's */
      e->contained = true;
      e->containing = at.port;
    }
    if (e->mark && (r = e->mark->m.insets(e->mark->m.data, at.port.width, at.port.height, e->set, e->inset, &at.clamped, error)) == GLAY_OK && !e->fixed) {
      e->inset[start] = glay_unit_sub(e->inset[start], before, &at.clamped);
      e->set[end] = e->set[start]; /* (so far off that the box is never outside it, nor the rectangle too small for the box) */
      e->inset[end] = glay_unit_sub(glay_unit_zero(), far, &at.clamped);
    }
  }
  r = r == GLAY_OK ? sticky_shifts(area, l, &at, out, capacity, count, error) : r;
  area->allocator->free_fn(area->allocator->ctx, l);
  return r;
}

GLAY_Result glay_fragment_sticky_shifts(const GLAY_Fragment * fragment, const GLAY_ScrollState * scroll, GLAY_StickyShift * out,
    size_t capacity, size_t * count, GLAY_Error * error) {
  const StickyList * l;
  StickyAt at;
  GLAY_Unit mx = glay_unit_zero(), my = glay_unit_zero();
  GLAY_ScrollState used;
  bool clamped = false;
  if (!fragment || !count || (capacity && !out) || (scroll && scroll->size < sizeof *scroll)) {
    fail(error, GLAY_ERR_INVALID, "Sticky shifts need a fragment, somewhere to count them and room for what is asked for",
        NULL);
    return GLAY_ERR_INVALID;
  }
  *count = 0;
  l = fragment->sticky;
  if (!l || !fragment->has_scroll || !fragment->rare->scroll.scroll_container ||
      !sticky_port(fragment, &at.port, &clamped)) {
    return GLAY_OK;
  }
  if (scroll && glay_fragment_scroll_position(fragment, scroll, &used)) {
    content_moves(gmark_css_flow_inline_side(&fragment->flow, true), used.inline_offset, &mx, &my, &clamped);
    content_moves(gmark_css_flow_block_side(&fragment->flow, true), used.block_offset, &mx, &my, &clamped);
  }
  at.mx = mx;
  at.my = my;
  at.clamped = clamped;
  return sticky_shifts(fragment, l, &at, out, capacity, count, error);
}

/* Whether `target` is `fragment` or below it; false with `*oom` set when the walk has no memory. */
static bool sticky_holds(const GLAY_Allocator * a, const GLAY_Fragment * fragment, const GLAY_Fragment * target,
    const GLAY_Fragment *** stack, size_t * cap, bool * oom) {
  size_t depth = 0;
  for (const GLAY_Fragment * f = fragment;; f = (*stack)[--depth]) {
    if (f == target) {
      return true;
    }
    if (f->child_count > *cap - depth) {
      size_t grown = *cap ? *cap : 16;
      const GLAY_Fragment ** more;
      while (grown - depth < f->child_count) {
        grown *= 2;
      }
      more = (const GLAY_Fragment **)a->realloc_fn(a->ctx, (void *)*stack, grown * sizeof *more);
      if (!more) {
        *oom = true;
        return false;
      }
      *stack = more;
      *cap = grown;
    }
    for (size_t i = 0; i < f->child_count; i++) {
      (*stack)[depth++] = f->children[i].fragment;
    }
    if (!depth) {
      return false;
    }
  }
}

/* How far sticking has moved a box along one axis where its content is scrolled `offset` toward the side `end`,
   positive toward that side: the sum of the shifts of the fragments it is in, from the entries `need` (in order), of which
   those `on` marks are its own and its containers'. */
static int64_t sticky_along(const StickyList * l, const size_t * need, size_t count, const bool * on, StickyAt * at,
    GMARK_CSS_Side end, int64_t offset) {
  bool horizontal = end == GMARK_CSS_SIDE_LEFT || end == GMARK_CSS_SIDE_RIGHT;
  int64_t sum = 0;
  at->mx = at->my = glay_unit_zero();
  content_moves(end, glay_unit_from_raw(offset, &at->clamped), &at->mx, &at->my, &at->clamped);
  for (size_t i = 0; i < count; i++) {
    sticky_resolve(l, need[i], at);
    if (on[need[i]]) {
      sum += glay_unit_to_raw(at->carried[need[i]][horizontal ? 0 : 1]);
    }
  }
  return end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_BOTTOM ? sum : -sum;
}

/* Far past any place a sticky box begins or ceases to hold: 16 million px either way. */
#define STICKY_FAR ((int64_t)1 << 30)

GLAY_Result glay__fragment_sticky_ramps(const GLAY_Fragment * scroller, const GLAY_Fragment * target, GMARK_CSS_Side end,
    int64_t * base, GLAY_StickyRamp ** ramps, size_t * ramp_count, GLAY_Error * error) {
  const StickyList * l = scroller->sticky;
  const GLAY_Allocator * a = scroller->allocator;
  const GLAY_Fragment ** stack = NULL;
  size_t stack_cap = 0;
  StickyAt at;
  GLAY_StickyRamp * out = NULL;
  size_t * need = NULL, needed = 0, n = 0, cap = 0, depth = 0;
  bool * on = NULL, * wanted, oom = false, any = false;
  /* The intervals still to search and the function at their ends: thirty-one halvings is the deepest it goes. */
  struct {
    int64_t from, to, at_from, at_to;
  } todo[64];
  GLAY_Result r = GLAY_OK;
  *base = 0;
  *ramps = NULL;
  *ramp_count = 0;
  memset(&at, 0, sizeof at);
  if (!l || !scroller->has_scroll || !scroller->rare->scroll.scroll_container ||
      !sticky_port(scroller, &at.port, &at.clamped)) {
    return GLAY_OK;
  }
  on = (bool *)a->calloc_fn(a->ctx, l->count, 2 * sizeof *on);
  if (!on) {
    goto oom;
  }
  wanted = on + l->count;
  /* The reported entries of the box and of the boxes it is in (glay_fragment_sticky_shifts()). */
  for (size_t i = 0; i < l->count && !oom; i++) {
    if (l->e[i].claimed && !l->e[i].interim && sticky_holds(a, sticky_fragment(scroller, i), target, &stack, &stack_cap, &oom)) {
      on[i] = wanted[i] = any = true;
    }
  }
  if (oom) {
    goto oom;
  }
  if (!any) {
    goto done;
  }
  at.shift = (GLAY_Unit (*)[2])a->calloc_fn(a->ctx, l->count, 3 * sizeof *at.shift);
  need = (size_t *)a->malloc_fn(a->ctx, l->count * sizeof *need);
  if (!at.shift || !need) {
    goto oom;
  }
  at.own = at.shift + l->count;
  at.carried = at.own + l->count;
  /* What those read, and what that reads: each names only entries before it. */
  for (size_t i = l->count; i-- > 0;) {
    if (!wanted[i]) {
      continue;
    }
    if (l->e[i].parent != SIZE_MAX) {
      wanted[l->e[i].parent] = true;
    }
    if (l->e[i].group != SIZE_MAX) {
      wanted[l->e[i].group] = true;
    }
    if (l->e[i].held && l->e[i].mover != SIZE_MAX) {
      wanted[l->e[i].mover] = true;
    }
  }
  for (size_t i = 0; i < l->count; i++) {
    if (wanted[i]) {
      need[needed++] = i;
    }
  }
  /* The shift never falls as the offset grows, and grows no faster than it: an interval over which it has not grown is
     flat, one over which it has grown by the interval's length is a ramp, and any other is halved. */
  todo[0].from = -STICKY_FAR;
  todo[0].to = STICKY_FAR;
  todo[0].at_from = sticky_along(l, need, needed, on, &at, end, -STICKY_FAR);
  todo[0].at_to = sticky_along(l, need, needed, on, &at, end, STICKY_FAR);
  /* Where nothing holds the shift is 0; one in a box fixed to the viewport has one shift at every offset (`base`). */
  *base = todo[0].at_from > 0 ? todo[0].at_from : todo[0].at_to < 0 ? todo[0].at_to : 0;
  depth = 1;
  while (depth) {
    int64_t from = todo[depth - 1].from, to = todo[depth - 1].to;
    int64_t low = todo[depth - 1].at_from, high = todo[depth - 1].at_to;
    depth--;
    if (high <= low) {
      continue;
    }
    if (high - low < to - from && to - from > 1) {
      int64_t mid = from + (to - from) / 2;
      int64_t at_mid = sticky_along(l, need, needed, on, &at, end, mid);
      /* The later half goes on first, so that the ramps come out in order. */
      todo[depth].from = mid;
      todo[depth].to = to;
      todo[depth].at_from = at_mid;
      todo[depth].at_to = high;
      depth++;
      todo[depth].from = from;
      todo[depth].to = mid;
      todo[depth].at_from = low;
      todo[depth].at_to = at_mid;
      depth++;
      continue;
    }
    if (n + 2 > cap) {
      size_t grown = cap ? cap * 2 : 8;
      GLAY_StickyRamp * more = (GLAY_StickyRamp *)a->realloc_fn(a->ctx, out, grown * sizeof *out);
      if (!more) {
        goto oom;
      }
      out = more;
      cap = grown;
    }
    if (n && out[n - 1].to == from && out[n - 1].holds_end == (low < *base)) {
      out[n - 1].to = to;
    }
    else {
      out[n].from = from;
      out[n].to = to;
      out[n].holds_end = low < *base;
      n++;
    }
    /* One ramp across the place where nothing holds is the end side's up to it and the start side's after. */
    if (low < *base && high > *base) {
      int64_t split = from + (*base - low);
      out[n - 1].to = split;
      out[n].from = split;
      out[n].to = to;
      out[n].holds_end = false;
      n++;
    }
  }
  *ramps = out;
  *ramp_count = n;
  goto done;
oom:
  r = GLAY_ERR_OOM;
  fail(error, GLAY_ERR_OOM, "Out of memory measuring a sticky box", NULL);
  a->free_fn(a->ctx, out);
done:
  a->free_fn(a->ctx, (void *)stack);
  a->free_fn(a->ctx, at.shift);
  a->free_fn(a->ctx, need);
  a->free_fn(a->ctx, on);
  return r;
}
