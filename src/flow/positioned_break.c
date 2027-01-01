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

/*
 * Positioned boxes whose containing block is in a fragmentainer (CSS Fragmentation 3, 5.1 and 5.4; design.md section 16).
 *
 * The fragments of the containing block, put end to end, are one block, and a box in it has its place in that: here every
 * fragment asks absolute.c with the whole of it as the containing block, in the fragment's own coordinates. A box begins in the
 * fragment its start falls in, and from there it is a flow parallel to the containing block's, which breaks as any does. One that
 * starts below this fragment, or goes on from it, is kept in the containing block's token (GLAY_BreakTokenInit::held). Where
 * the containing block has ended, the fragmentainers go on being put end to end below it.
 *
 * The place of some is known only when the containing block has ended, as with `bottom` and an automatic height. They are kept until
 * then too. One that turns out to begin in an earlier fragment is answered (GLAY_LayoutOutputs::placed), and the fragmented flow is
 * laid out again from the containing block's first fragment, which is told of it and of how high the whole is.
 *
 * Where the containing block is an inline box, it goes from the start of its first piece to the end of its last, and is known when the block
 * container's lines have ended. The block container keeps the boxes and those pieces.
 *
 * The initial containing block of a document in pages is such a containing block too (icb_page.c), as high as the first page's area. What is
 * fixed to every page is kept beside the boxes that wait, and makes no page.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "block_internal.h"
#include "break_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* One box: its entry, whose static position is in the whole containing block, and where it starts there. */
typedef struct Later {
  GLAY_Oof entry;
  GLAY_Unit at;
  GLAY_BreakToken * token; /* GOES_ON: from this, or NULL where it is whole */
  uint8_t state;
} Later;

enum {
  GOES_ON, /* it has begun */
  WAITS,   /* it begins in a later fragment */
  ASKS,    /* where it begins is known only when the containing block has ended */
  BACK,    /* it begins in an earlier fragment */
  EVERY,   /* it is fixed to this page and every later one: its static position is in the page's area */
  RECALL   /* and to those before too, which another layout of the pages is told of */
};

/* The boxes that are still to begin, in the order they do: one list for all the tokens that hold the same ones. */
typedef struct Waiting {
  GCU_Atomic_Size refs;
  size_t count;
  const GLAY_Allocator * allocator;
  const GLAY_Box ** boxes; /* the same in the order of their addresses, in this block; NULL: not needed of them */
  Later items[];
} Waiting;

/* Boxes that ask where they begin, as one fragment found them, after those that the ones before it did. */
typedef struct Asking {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  struct Asking * before;
  size_t count;
  Later items[];
} Asking;

/* Of one containing block: how high its padding box is in all, how many fragments of it are before the one that says so, and the boxes. */
typedef struct Placed {
  const GLAY_Box * box;
  GLAY_Unit tall;
  uint32_t before;
  Waiting * boxes;
  GLAY_AnchorsBefore * anchors; /* what is in the whole of it, where a box of these is placed by an anchor; else NULL */
  GLAY_GridRows * rows;         /* a grid's rows */
  bool named;                   /* one that this layout sends back is, or has in it, a box with an anchor name */
} Placed;

struct GLAY_PlacedBoxes {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t count;
  Placed items[]; /* in the order of their boxes' addresses */
};

/* What a token holds: those of `waiting` from `from` on, the ones that have begun, and those that ask. */
typedef struct GLAY_PositionedHeld {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  Waiting * waiting;
  Asking * asking;
  GLAY_InlinePieces * pieces;
  GLAY_AnchorsBefore * anchors; /* what is in the fragments so far, where a box is placed by an anchor; else NULL */
  GLAY_GridRows * rows;         /* a grid's rows in them */
  Asking * every;               /* those that are fixed to every page from here on */
  size_t from, count;
  bool named;                   /* names_go_back() */
  Later begun[];
} Held;

/* A list was made of copies of `items`, or is dropped: what they refer to, but for their tokens, has as many more or less. */
static void ahead_ref(const Later * items, size_t count) {
  for (size_t i = 0; i < count; i++) {
    (void)glay__ahead_ref(items[i].entry.ahead);
  }
}

static void ahead_unref(const Later * items, size_t count) {
  for (size_t i = 0; i < count; i++) {
    glay__ahead_unref(items[i].entry.ahead);
  }
}

static void waiting_unref(Waiting * w) {
  if (w && gcu_atomic_size_fetch_sub(&w->refs, 1) == 1) {
    ahead_unref(w->items, w->count);
    w->allocator->free_fn(w->allocator->ctx, w);
  }
}

static Waiting * waiting_ref(Waiting * w) {
  if (w) {
    gcu_atomic_size_fetch_add(&w->refs, 1);
  }
  return w;
}

static Asking * asking_ref(Asking * k) {
  if (k) {
    gcu_atomic_size_fetch_add(&k->refs, 1);
  }
  return k;
}

static void asking_unref(Asking * k) {
  while (k && gcu_atomic_size_fetch_sub(&k->refs, 1) == 1) {
    Asking * before = k->before;
    ahead_unref(k->items, k->count);
    k->allocator->free_fn(k->allocator->ctx, k);
    k = before;
  }
}

static void held_ref(void * held) {
  gcu_atomic_size_fetch_add(&((Held *)held)->refs, 1);
}

static void held_unref(void * held) {
  Held * h = (Held *)held;
  if (h && gcu_atomic_size_fetch_sub(&h->refs, 1) == 1) {
    for (size_t i = 0; i < h->count; i++) {
      glay_break_token_unref(h->begun[i].token);
    }
    ahead_unref(h->begun, h->count);
    waiting_unref(h->waiting);
    asking_unref(h->asking);
    asking_unref(h->every);
    glay__inline_pieces_unref(h->pieces);
    glay__anchors_unref(h->anchors);
    glay__grid_rows_unref(h->rows);
    h->allocator->free_fn(h->allocator->ctx, h);
  }
}

static const Held * held_before(const BlockLocal * l) {
  return l->brk.from ? (const Held *)glay_break_token_held(l->brk.from) : NULL;
}

/* Those that wait since before this fragment, from `*from` on. */
static Waiting * waiting_before(const BlockLocal * l, size_t * from) {
  const Held * h = held_before(l);
  *from = h ? h->from : 0;
  return h ? h->waiting : !l->brk.from && l->brk.given ? l->brk.given->boxes : NULL;
}

/* Whether some of them are for a later fragment still. */
static bool waiting_left(const BlockLocal * l) {
  size_t from;
  const Waiting * w = waiting_before(l, &from);
  return w && l->brk.later_from < w->count;
}

/* The next box of `*at` and those before it, which `*i` of are read; NULL: there is none. */
static const GLAY_Box * asking_next(const Asking ** at, size_t * i) {
  while (*at && *i == (*at)->count) {
    *at = (*at)->before;
    *i = 0;
  }
  return *at ? (*at)->items[(*at)->count - 1 - (*i)++].entry.box : NULL;
}

bool glay__positioned_same(const GLAY_BreakToken * a, const GLAY_BreakToken * b, size_t * begun) {
  static const Held none;
  const Held * x = (const Held *)glay_break_token_held(a), * y = (const Held *)glay_break_token_held(b);
  const Asking * m, * n;
  size_t i = 0, k = 0, left;
  x = x ? x : &none;
  y = y ? y : &none;
  left = x->waiting ? x->waiting->count - x->from : 0;
  if (x->count != y->count || left != (y->waiting ? y->waiting->count - y->from : 0) || !glay__anchors_equal(x->anchors, y->anchors) ||
      !glay__grid_rows_equal(x->rows, y->rows)) {
    return false;
  }
  for (size_t w = 0; w < left; w++) {
    if (x->waiting->items[x->from + w].entry.box != y->waiting->items[y->from + w].entry.box) {
      return false;
    }
  }
  for (size_t w = 0; w < x->count; w++) {
    if (x->begun[w].entry.box != y->begun[w].entry.box || !x->begun[w].token != !y->begun[w].token) {
      return false;
    }
  }
  m = x->asking;
  n = y->asking;
  for (const GLAY_Box * box = asking_next(&m, &i); box == asking_next(&n, &k); box = asking_next(&m, &i)) {
    if (!box) {
      *begun = x->count;
      return true;
    }
  }
  return false;
}

const GLAY_BreakToken * glay__positioned_begun(const GLAY_BreakToken * token, size_t index) {
  return ((const Held *)glay_break_token_held(token))->begun[index].token;
}

const GLAY_Box * glay__positioned_open(const GLAY_BreakToken * token, size_t index) {
  const Held * h = (const Held *)glay_break_token_held(token);
  return h && index < h->count ? h->begun[index].entry.box : NULL;
}

bool glay__positioned_awaits(const GLAY_BreakToken * token) {
  const Held * h = (const Held *)glay_break_token_held(token);
  const Asking * at = h ? h->asking : NULL;
  size_t i = 0;
  return h && ((h->waiting && h->waiting->count > h->from) || asking_next(&at, &i));
}

/* ---- what one layout of the flow tells the next (placed.h) ---- */

static int by_place(const void * a, const void * b) {
  const Later * x = (const Later *)a, * y = (const Later *)b;
  const int c = glay_unit_cmp(x->at, y->at);
  return c ? c : glay__box_tree_order(x->entry.box, y->entry.box);
}

static int address(const GLAY_Box * a, const GLAY_Box * b) {
  return ((uintptr_t)a > (uintptr_t)b) - ((uintptr_t)a < (uintptr_t)b);
}

static int by_address(const void * a, const void * b) {
  return address(((const Later *)a)->entry.box, ((const Later *)b)->entry.box);
}

GLAY_PlacedBoxes * glay__placed_ref(GLAY_PlacedBoxes * p) {
  if (p) {
    gcu_atomic_size_fetch_add(&p->refs, 1);
  }
  return p;
}

void glay__placed_unref(GLAY_PlacedBoxes * p) {
  if (p && gcu_atomic_size_fetch_sub(&p->refs, 1) == 1) {
    for (size_t i = 0; i < p->count; i++) {
      waiting_unref(p->items[i].boxes);
      glay__anchors_unref(p->items[i].anchors);
      glay__grid_rows_unref(p->items[i].rows);
    }
    p->allocator->free_fn(p->allocator->ctx, p);
  }
}

bool glay__placed_equal(const GLAY_PlacedBoxes * a, const GLAY_PlacedBoxes * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    const Placed * x = &a->items[i], * y = &b->items[i];
    if (x->box != y->box || glay_unit_cmp(x->tall, y->tall) != 0 || x->boxes->count != y->boxes->count || !glay__anchors_equal(x->anchors, y->anchors) ||
        !glay__grid_rows_equal(x->rows, y->rows)) {
      return false;
    }
    for (size_t k = 0; x->boxes != y->boxes && k < x->boxes->count; k++) {
      const Later * m = &x->boxes->items[k], * n = &y->boxes->items[k];
      const GLAY_LogicalRect * u = &m->entry.cb, * v = &n->entry.cb;
      if (m->entry.box != n->entry.box || glay_unit_cmp(m->at, n->at) != 0 || m->entry.cb_box != n->entry.cb_box ||
          !glay__ahead_equal(m->entry.ahead, n->entry.ahead) ||
          glay_unit_cmp(u->offset.inline_offset, v->offset.inline_offset) != 0 || glay_unit_cmp(u->offset.block_offset, v->offset.block_offset) != 0 ||
          glay_unit_cmp(u->size.inline_size, v->size.inline_size) != 0 || glay_unit_cmp(u->size.block_size, v->size.block_size) != 0 ||
          glay_unit_cmp(m->entry.rect.offset.inline_offset, n->entry.rect.offset.inline_offset) != 0 ||
          glay_unit_cmp(m->entry.rect.offset.block_offset, n->entry.rect.offset.block_offset) != 0) {
        return false;
      }
    }
  }
  return true;
}

size_t glay__placed_back(const GLAY_PlacedBoxes * p) {
  size_t back = 0;
  for (size_t i = 0; p && i < p->count; i++) {
    back = p->items[i].before > back ? p->items[i].before : back;
  }
  return back;
}

bool glay__placed_beside(const GLAY_PlacedBoxes * p) {
  for (size_t i = 0; p && i < p->count; i++) {
    if (p->items[i].rows || p->items[i].anchors) {
      return true;
    }
  }
  return false;
}

static GLAY_Result lists_oom(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping positioned boxes for later fragments", NULL);
}

static Waiting * waiting_new(const GLAY_Allocator * a, size_t count) {
  Waiting * w = count > (SIZE_MAX - sizeof *w) / (sizeof(Later) + sizeof *w->boxes) ? NULL : (Waiting *)a->malloc_fn(a->ctx, sizeof *w + count * (sizeof(Later) + sizeof *w->boxes));
  if (w) {
    gcu_atomic_size_init(&w->refs, 1);
    w->allocator = a;
    w->count = count;
    w->boxes = NULL;
  }
  return w;
}

static int box_order(const void * a, const void * b) {
  return address(*(const GLAY_Box * const *)a, *(const GLAY_Box * const *)b);
}

/* So that they can be found by their boxes. */
static void waiting_index(Waiting * w) {
  w->boxes = (const GLAY_Box **)(void *)(w->items + w->count);
  for (size_t i = 0; i < w->count; i++) {
    w->boxes[i] = w->items[i].entry.box;
  }
  qsort(w->boxes, w->count, sizeof *w->boxes, box_order);
}

/* Whether an earlier layout gave `box` its place. */
static bool gives(const Placed * p, const GLAY_Box * box) {
  return p && bsearch(&box, p->boxes->boxes, p->boxes->count, sizeof(const GLAY_Box *), box_order);
}

/* The boxes of both, each once. */
static GLAY_Result boxes_join(const GLAY_Allocator * a, const Waiting * x, const Waiting * y, Waiting ** out, GLAY_Error * error) {
  Waiting * w = waiting_new(a, x->count + y->count);
  size_t n = 0;
  if (!w) {
    return lists_oom(error);
  }
  memcpy(w->items, x->items, x->count * sizeof(Later));
  memcpy(w->items + x->count, y->items, y->count * sizeof(Later));
  qsort(w->items, w->count, sizeof(Later), by_address);
  for (size_t i = 0; i < w->count; i++) {
    if (!n || w->items[n - 1].entry.box != w->items[i].entry.box) {
      w->items[n++] = w->items[i];
    }
  }
  w->count = n;
  ahead_ref(w->items, n);
  qsort(w->items, n, sizeof(Later), by_place);
  waiting_index(w);
  *out = w;
  return GLAY_OK;
}

GLAY_Result glay__placed_join(const GLAY_Allocator * a, GLAY_PlacedBoxes ** into, GLAY_PlacedBoxes * more, bool * grew, GLAY_Error * error) {
  GLAY_PlacedBoxes * was = *into, * p;
  GLAY_Result r = GLAY_OK;
  if (grew) {
    *grew = more && !was;
  }
  if (!more || !was || more == was) {
    if (!was) {
      *into = glay__placed_ref(more);
    }
    return GLAY_OK;
  }
  if (was->count + more->count > (SIZE_MAX - sizeof *p) / sizeof *p->items ||
      !(p = (GLAY_PlacedBoxes *)a->calloc_fn(a->ctx, 1, sizeof *p + (was->count + more->count) * sizeof *p->items))) {
    return lists_oom(error);
  }
  gcu_atomic_size_init(&p->refs, 1);
  p->allocator = a;
  for (size_t i = 0, k = 0; r == GLAY_OK && (i < was->count || k < more->count);) {
    const int c = i == was->count ? 1 : k == more->count ? -1 : address(was->items[i].box, more->items[k].box);
    Placed * to = &p->items[p->count];
    const size_t had = c > 0 ? 0 : was->items[i].boxes->count;
    *to = c < 0 ? was->items[i] : more->items[k];
    if (c == 0) {
      to->boxes = NULL;
      to->before = was->items[i].before > to->before ? was->items[i].before : to->before;
      if ((r = boxes_join(a, was->items[i].boxes, more->items[k].boxes, &to->boxes, error)) != GLAY_OK) {
        break;
      }
    }
    else {
      (void)waiting_ref(to->boxes);
    }
    (void)glay__anchors_ref(to->anchors); /* (of the two for one box the later, which has what was placed since) */
    (void)glay__grid_rows_ref(to->rows);
    to->named = to->named || (c == 0 && was->items[i].named);
    p->count++;
    if (grew && to->boxes->count > had) {
      *grew = true;
    }
    i += c <= 0;
    k += c >= 0;
  }
  if (r != GLAY_OK) {
    glay__placed_unref(p);
    return r;
  }
  *into = p;
  glay__placed_unref(was);
  return GLAY_OK;
}

GLAY_Result glay__fragmentainer_placed(const GLAY_Allocator * a, const GLAY_LayoutResult * res, size_t index, GLAY_PlacedBoxes ** placed, size_t * from,
    GLAY_Error * error) {
  GLAY_PlacedBoxes * found = glay_layout_result_outputs(res)->placed;
  const size_t back = glay__placed_back(found);
  bool grew;
  GLAY_Result r;
  if (!found) {
    return GLAY_OK;
  }
  if ((r = glay__placed_join(a, placed, found, &grew, error)) != GLAY_OK) {
    return r;
  }
  if (!grew) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A positioned box was given its place and is asked for again", NULL);
  }
  index = back < index ? index - back : 0;
  *from = index < *from ? index : *from;
  return GLAY_OK;
}

static const Placed * placed_of(const GLAY_PlacedBoxes * p, const GLAY_Box * box) {
  size_t low = 0, high = p ? p->count : 0;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    const int c = address(p->items[mid].box, box);
    if (!c) {
      return &p->items[mid];
    }
    if (c < 0) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  return NULL;
}

/* ---- the whole containing block ---- */

/* What the boxes around the box repeat above it. */
static GLAY_Unit repeated_above(BlockLocal * l) {
  return glay_unit_sub(l->brk.within.cloned_start, l->brk.cloned.start, &l->clamped);
}

/* Where in the fragmentainer the box starts, and how high that is: the whole of it, with the room of the edges that `box-decoration-break: clone`
   repeats, of the box and of those around it. A positioned box is over them (both browsers). */
static GLAY_Unit starts_in(BlockLocal * l) {
  return glay_unit_add(l->brk.place, repeated_above(l), &l->clamped);
}

static GLAY_Unit fragmentainer_size(BlockLocal * l) {
  const GLAY_Fragmentainer * f = &l->brk.within;
  return glay_unit_add(f->block_size, glay_unit_add(f->cloned_start, f->cloned_end, &l->clamped), &l->clamped);
}

/* Where in this fragment of the box its part of the padding box starts: one that goes on has the start edge it repeats in that. */
static GLAY_Unit part_start(BlockLocal * l) {
  return l->brk.from && glay_unit_cmp(l->brk.cloned.start, glay_unit_zero()) > 0 ? glay_unit_zero()
                                                                                 : glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped);
}

/* And where the place of positioned boxes in it goes on: at the start of the fragmentainer, above what the boxes around repeat. */
static GLAY_Unit padding_start(BlockLocal * l) {
  return l->brk.from ? glay_unit_sub(part_start(l), repeated_above(l), &l->clamped) : part_start(l);
}

/* How much higher that part is than the padding box that the fragment by itself has, which is between its edges. */
static GLAY_Unit part_more(BlockLocal * l) {
  return glay_unit_sub(glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped), part_start(l), &l->clamped);
}

GLAY_Unit glay__positioned_content_start(BlockLocal * l) {
  if (l->brk.from && glay_unit_cmp(l->brk.within.cloned_start, glay_unit_zero()) > 0) {
    return glay_unit_sub(glay__block_content_block_start(l), glay_unit_from_raw(l->brk.was.laid, NULL), &l->clamped);
  }
  return glay_unit_add(glay_unit_sub(padding_start(l), glay_unit_from_raw(l->brk.was.passed, NULL), &l->clamped), l->brk.starts[1], &l->clamped);
}

/* Whether nothing of the box itself is in a later fragment. */
static bool ends_here(const BlockLocal * l) {
  return !l->brk.token || glay_break_token_ended(l->brk.token);
}

void glay__positioned_reach(BlockLocal * l, GLAY_Unit high, bool ended, GLAY_Unit * above, GLAY_Unit * passed, GLAY_Unit * tall) {
  BlockBreak * b = &l->brk;
  const bool repeats = !ended && glay_unit_cmp(b->cloned.end, glay_unit_zero()) > 0; /* the end edge here, which is not the last */
  GLAY_Unit part = glay_unit_sub(glay_unit_sub(high, part_start(l), &l->clamped), b->ends_later || repeats ? glay_unit_zero() : l->border.block_end, &l->clamped);
  *above = glay_unit_from_raw(b->was.above, NULL);
  *tall = b->from && glay_break_token_ended(b->from) ? glay_unit_from_raw(b->was.tall, NULL)
      : glay_unit_add(*above, glay_unit_sub(part, l->gutter.block_end, &l->clamped), &l->clamped);
  *above = glay_unit_add(*above, part, &l->clamped);
  if (!b->within.endless) {
    /* What overflows the fragmentainer is not passed. (Nor what is blank before a box that spans the columns: Chromium.) Less than nothing is
       where the padding box starts further down, under a legend that is higher than this. */
    const GLAY_Unit room = glay_unit_sub(fragmentainer_size(l), glay_unit_add(starts_in(l), padding_start(l), &l->clamped), &l->clamped);
    /* What the boxes around repeat is, too. */
    part = glay_unit_add(part, glay_unit_sub(part_start(l), padding_start(l), &l->clamped), &l->clamped);
    part = glay_unit_add(part, repeats ? glay_unit_sub(b->within.cloned_end, b->cloned.end, &l->clamped) : b->within.cloned_end, &l->clamped);
    part = ended ? room : glay_unit_min_of(part, room);
  }
  *passed = glay_unit_add(glay_unit_from_raw(b->was.passed, NULL), part, &l->clamped);
}

/* How high the whole containing block is; false: what is known of it is only how much there is so far. */
static bool whole_height(BlockLocal * l, GLAY_Unit here, GLAY_Unit * out) {
  const BlockBreak * b = &l->brk;
  if (b->icb) {
    *out = glay_unit_from_raw(b->was.tall, NULL);
    return true;
  }
  if (b->given) {
    *out = b->given->tall;
    return true;
  }
  if (b->from && glay_break_token_ended(b->from)) {
    *out = glay_unit_from_raw(b->was.tall, NULL);
    return true;
  }
  *out = glay_unit_add(glay_unit_from_raw(b->was.above, NULL), glay_unit_add(here, part_more(l), &l->clamped), &l->clamped);
  if (ends_here(l) || b->within.discards) {
    return true;
  }
  if (l->content_block.kind == GLAY_SIZE_DEFINITE && !l->ratio_floor && !l->fieldset && !l->cell && !l->data->flex &&
      glay_unit_cmp(glay_unit_add(b->cloned.start, b->cloned.end, NULL), glay_unit_zero()) == 0) {
    /* (`min-height` and `max-height` are in it.) */
    *out = glay_unit_max_of(glay_unit_add(b->whole[0], glay_unit_add(b->starts[1], l->padding.block_end, &l->clamped), &l->clamped), *out);
    return true;
  }
  return false;
}

/* ---- the boxes of one fragment ---- */

static int by_tree(const void * a, const void * b) {
  return glay__box_tree_order(((const GLAY_Oof *)a)->box, ((const GLAY_Oof *)b)->box);
}

/* What leads from the whole of the box to this fragment. */
static GLAY_Unit down_to(BlockLocal * l) {
  return glay_unit_sub(padding_start(l), glay_unit_from_raw(l->brk.was.passed, NULL), &l->clamped);
}

const GLAY_InlinePieces * glay__positioned_pieces(BlockLocal * l, GLAY_Unit * down) {
  const Held * h = held_before(l);
  *down = down_to(l);
  return h ? h->pieces : NULL;
}

/* Whether where each of its boxes begins is known in this fragment, if not where it began: it ends here, or with what is shown of it. */
static bool all_known(BlockLocal * l) {
  GLAY_Unit scratch;
  return (!glay__block_break_goes_on(l) || l->brk.within.discards) && whole_height(l, glay_unit_zero(), &scratch);
}

/* An entry kept from an earlier fragment, with its static position and its containing block, if that is an inline box, in this one. */
static GLAY_Result take(BlockLocal * l, const Later * x, GLAY_Error * error) {
  GLAY_Oof e = x->entry;
  const GLAY_Unit down = down_to(l);
  if (x->state == EVERY || x->state == RECALL) {
    e.every = x->state == EVERY ? GLAY_EVERY_HELD : GLAY_EVERY_TOLD;
    return glay__oof_add(l->allocator, &l->oof, &e, error);
  }
  e.rect.offset.block_offset = glay_unit_add(e.rect.offset.block_offset, down, &l->clamped);
  e.cb.offset.block_offset = glay_unit_add(e.cb.offset.block_offset, down, &l->clamped);
  e.begun = x->state == GOES_ON;
  e.settled = x->state != ASKS;
  e.from = x->token;
  return glay__oof_add(l->allocator, &l->oof, &e, error);
}

static int entry_order(const void * a, const void * b) {
  return address((*(GLAY_Oof * const *)a)->box, (*(GLAY_Oof * const *)b)->box);
}

/* Whether the box, or an inline box in its lines, is the containing block of positioned boxes. */
static bool contains(const BlockLocal * l) {
  bool absolute = l->brk.icb, fixed = false;
  if (!absolute && !glay_box_anonymous(l->box) && !l->data->embedded) {
    glay__oof_contains(l->data->props, l->box, false, &absolute, &fixed);
  }
  return absolute || fixed || glay__inline_boxes_contain(l);
}

/* That of `by`, `n` entries in the order of their boxes' addresses, which has the box of `x`, is not begun from here. */
static void skip(GLAY_Oof ** by, size_t n, const Later * x) {
  size_t low = 0, high = n;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if (address(by[mid]->box, x->entry.box) < 0) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  if (low < n && by[low]->box == x->entry.box) {
    by[low]->done = true;
    by[low]->every = GLAY_EVERY_HELD;
  }
}

/* Whether the box is what the fragments of a fragmented flow are of: columns, or the document's pages. */
static bool is_flow(const BlockLocal * l) {
  return l->brk.icb || glay__multicol_around(glay__mutable(l->box)) != l->box;
}

/* Those that begin before their containing blocks are this box's to place, where it is the fragmented flow: as if an inline box contained them. */
static GLAY_Result take_ahead(BlockLocal * l, GLAY_Error * error) {
  for (size_t i = l->brk.oofs_known; is_flow(l) && i < l->oof.count; i++) {
    GLAY_Oof * e = &l->oof.items[i];
    GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
    GLAY_Unit shift = glay_unit_zero();
    GLAY_Result r;
    if (!e->ahead || e->done || e->inline_cb) {
      continue;
    }
    if (e->child != SIZE_MAX) {
      (void)glay__fragment_builder_child(l->builder, e->child, &at);
      shift = glay__fragment_builder_child_shift(l->builder, e->child);
    }
    if ((r = glay__oof_static_rect(e, l->builder, &e->rect, &l->clamped, error)) != GLAY_OK ||
        (r = glay__ahead_from(l->allocator, at, shift, NULL, l->size, &e->ahead, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    e->rect.offset.block_offset = glay_unit_sub(e->rect.offset.block_offset, shift, &l->clamped);
    e->child = SIZE_MAX;
    e->inline_cb = e->cb_set = true;
    e->cb_open = false;
    e->cb_box = e->ahead->cb_box;
    e->cb = e->ahead->cb;
    e->cb_flow = e->ahead->cb_flow;
    e->cb_moved = e->ahead->moved;
  }
  return GLAY_OK;
}

GLAY_Result glay__positioned_known(BlockLocal * l, GLAY_Error * error) {
  const Held * h = held_before(l);
  /* (Elsewhere glay__positioned_part() asks of each whether it is given: one that is found in a row counts for its height.) */
  const Waiting * w = l->brk.icb && l->brk.given ? l->brk.given->boxes : NULL;
  const size_t n = l->oof.count - l->brk.oofs_known;
  GLAY_Oof ** by;
  const GLAY_Result r = take_ahead(l, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!n || (!w && !(h && h->every))) {
    l->brk.oofs_known = l->oof.count;
    return GLAY_OK;
  }
  if (!(by = (GLAY_Oof **)l->allocator->malloc_fn(l->allocator->ctx, n * sizeof *by))) {
    return lists_oom(error);
  }
  for (size_t i = 0; i < n; i++) {
    by[i] = &l->oof.items[l->brk.oofs_known + i];
  }
  qsort(by, n, sizeof *by, entry_order);
  for (size_t i = 0; w && i < w->count; i++) {
    skip(by, n, &w->items[i]);
  }
  for (const Asking * k = h ? h->every : NULL; k; k = k->before) {
    for (size_t i = 0; i < k->count; i++) {
      skip(by, n, &k->items[i]);
    }
  }
  l->allocator->free_fn(l->allocator->ctx, by);
  l->brk.oofs_known = l->oof.count;
  return GLAY_OK;
}

/* Those that are fixed to every page. */
static GLAY_Result take_every(BlockLocal * l, GLAY_Error * error) {
  const Held * h = held_before(l);
  for (const Asking * k = h ? h->every : NULL; k; k = k->before) {
    for (size_t i = 0; i < k->count; i++) {
      GLAY_Result r = take(l, &k->items[i], error);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__positioned_take(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const Held * h = held_before(l);
  const size_t own = l->oof.count;
  const Waiting * w;
  GLAY_Result r;
  glay__positioned_free(l->allocator, l);
  b->given = placed_of(glay_step_space(step)->placed, l->box);
  b->asked_placed = true;
  b->anchored = glay__anchors_used(l->data->props, l->box);
  if (l->data->grid && contains(l)) {
    if (b->given && b->given->rows) {
      b->grid_rows = glay__grid_rows_ref(b->given->rows);
    }
    else if ((b->from ? h && h->rows : glay__block_break_goes_on(l) && glay__grid_rows_named(l)) &&
        (r = glay__grid_rows_note(l, h ? h->rows : NULL, glay_unit_neg(down_to(l)), &b->grid_rows, error)) != GLAY_OK) {
      return r;
    }
  }
  b->oofs_known = 0;
  if ((r = glay__positioned_known(l, error)) != GLAY_OK || (r = take_every(l, error)) != GLAY_OK) {
    return r;
  }
  if (b->blank) {
    return GLAY_OK; /* (they are in the order of the page they were found on: nothing else is here) */
  }
  for (const Asking * k = h && all_known(l) ? h->asking : NULL; k; k = k->before) {
    for (size_t i = 0; i < k->count; i++) {
      if ((r = take(l, &k->items[i], error)) != GLAY_OK) {
        return r;
      }
    }
  }
  for (size_t i = 0; h && i < h->count; i++) {
    if ((r = take(l, &h->begun[i], error)) != GLAY_OK) {
      return r;
    }
  }
  w = waiting_before(l, &b->later_from);
  if (w) {
    /* Those that start above where this fragmentainer ends. */
    const GLAY_Unit end = glay_unit_sub(glay_unit_add(glay_unit_from_raw(b->was.passed, NULL), fragmentainer_size(l), &l->clamped),
        glay_unit_add(starts_in(l), padding_start(l), &l->clamped), &l->clamped);
    for (; b->later_from < w->count && glay_unit_cmp(w->items[b->later_from].at, end) < 0; b->later_from++) {
      if ((r = take(l, &w->items[b->later_from], error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (l->oof.count > own) {
    qsort(l->oof.items, l->oof.count, sizeof *l->oof.items, by_tree);
  }
  b->oofs_known = l->oof.count;
  return GLAY_OK;
}

void glay__positioned_free(const GLAY_Allocator * a, BlockLocal * l) {
  glay__wrap_unref(l->oof_told);
  l->oof_told = NULL;
  BlockBreak * b = &l->brk;
  for (size_t i = 0; i < b->later_count; i++) {
    glay_break_token_unref(((Later *)b->later)[i].token);
  }
  ahead_unref((const Later *)b->later, b->later_count);
  a->free_fn(a->ctx, b->later);
  glay_break_point_unref(b->positioned_stop);
  b->later = NULL;
  b->positioned_stop = NULL;
  glay__grid_rows_unref(b->grid_rows);
  b->grid_rows = NULL;
  b->later_count = b->later_cap = b->later_from = 0;
  b->back_named = false;
}

/* Whether `e` comes after the box that spans the columns and ends this row: it is placed in the row, and makes it no higher (both browsers). */
static bool after_spanner(const BlockLocal * l, const GLAY_Oof * e) {
  return glay__block_break_spanned(l) && l->brk.within.spanner && glay__box_tree_order(l->brk.within.spanner, e->box) < 0;
}

/* What a positioned box that is divided says of the room it lacks, which balanced columns ask for. (Of a break that something avoids in it, and of
   its `widows`, neither browser makes a column higher.) */
static void parted_breaks(BlockLocal * l, const GLAY_Oof * e, const GLAY_LayoutResult * res) {
  BlockBreak * b = &l->brk;
  if (after_spanner(l, e)) {
    return;
  }
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  b->tallest = glay_unit_max_of(b->tallest, o->tallest_unbreakable);
  b->cut_anywhere = b->cut_anywhere || o->cut_anywhere;
  b->trims_breaks = b->trims_breaks || o->trims_breaks;
  if (o->has_shortage) {
    glay__block_break_short(l, o->shortage);
  }
}

/* Whether what the box's place is measured from may still change: more of the containing block's content is to come, also of what overflows it, or
   a positioned box, which may be the anchor. (Of one that goes back to an earlier fragment names_go_back() says so.) */
static bool anchors_open(const BlockLocal * l) {
  const BlockBreak * b = &l->brk;
  bool open = ((glay__block_break_goes_on(l) || b->beside_count) && !b->within.discards) || waiting_left(l);
  for (size_t i = 0; i < b->later_count; i++) {
    const int state = ((const Later *)b->later)[i].state;
    open = open || state == WAITS || state == GOES_ON;
  }
  return open;
}

/* Whether how high the row of columns is to be, which a box that spans them ends, is asked for: what is positioned has then no more of the
   height of its containing block than there is above that box (both browsers), which places nothing. */
static bool height_so_far(const BlockLocal * l) {
  return l->brk.within.endless && glay__block_break_spanned(l) && !(l->brk.from && glay_break_token_ended(l->brk.from));
}

/* Keep `e`, which starts at `at` of the box, for the next fragment. */
static GLAY_Result keep(BlockLocal * l, const GLAY_Oof * e, const GLAY_LogicalRect * position, GLAY_Unit at, const GLAY_BreakToken * token, int state,
    GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const GLAY_Unit up = glay_unit_neg(down_to(l));
  Later * x;
  if (b->later_count == b->later_cap) {
    const size_t cap = b->later_cap ? b->later_cap * 2 : 4;
    Later * grown = cap > SIZE_MAX / sizeof *grown ? NULL : (Later *)l->allocator->realloc_fn(l->allocator->ctx, b->later, cap * sizeof *grown);
    if (!grown) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping a positioned box for a later fragment", NULL);
    }
    b->later = grown;
    b->later_cap = cap;
  }
  x = &((Later *)b->later)[b->later_count++];
  memset(x, 0, sizeof *x);
  x->entry = *e;
  (void)glay__ahead_ref(x->entry.ahead);
  x->entry.rect = *position;
  x->entry.rect.offset.block_offset = glay_unit_add(position->offset.block_offset, up, &l->clamped);
  x->entry.cb.offset.block_offset = glay_unit_add(e->cb.offset.block_offset, up, &l->clamped);
  x->entry.cb_set = e->inline_cb && !e->cb_open;
  x->entry.child = SIZE_MAX;
  x->entry.after = 0;
  x->entry.done = x->entry.begun = x->entry.settled = false;
  x->entry.from = NULL;
  x->at = glay_unit_add(at, up, &l->clamped);
  x->state = (uint8_t)state;
  b->back_named = b->back_named || (state == BACK && b->anchored && glay__anchor_names_in(l->data->props, e->box));
  x->token = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(token));
  return GLAY_OK;
}

/* Whether the box is at its static position in the block axis. */
static bool static_there(const BlockLocal * l, const GLAY_Box * box) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const bool down = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  const GMARK_CSS_Value * low = gmark_css_computed_root(style, props->inset[down ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_LEFT]);
  const GMARK_CSS_Value * high = gmark_css_computed_root(style, props->inset[down ? GMARK_CSS_SIDE_BOTTOM : GMARK_CSS_SIDE_RIGHT]);
  return glay__is_keyword(low, "auto") && glay__is_keyword(high, "auto") && !glay__anchored(props, box);
}

GLAY_Result glay__positioned_every(BlockLocal * l, GLAY_Error * error) {
  for (size_t i = 0; i < l->oof.count; i++) {
    const GLAY_Oof * e = &l->oof.items[i];
    GLAY_LogicalRect at;
    Later * x;
    GLAY_Result r;
    if (e->every == GLAY_EVERY_HELD || glay__box_position(l->data->props, e->box) != GLAY_POSITION_FIXED) {
      continue;
    }
    /* On a page before the one it is found on, its static position is past the end of the page's area, where nothing prints. */
    const int state = !e->every && l->brk.within.later && !static_there(l, e->box) ? RECALL : EVERY;
    if ((r = glay__oof_static_rect(e, l->builder, &at, &l->clamped, error)) != GLAY_OK ||
        (r = keep(l, e, &at, glay_unit_zero(), NULL, state, error)) != GLAY_OK) {
      return r;
    }
    x = &((Later *)l->brk.later)[l->brk.later_count - 1];
    x->entry.rect = at;
    x->at = glay_unit_min(); /* before all that waits */
  }
  return GLAY_OK;
}

/* Whether what is past the end of the box, which is here, is not shown. */
static bool clips_here(const BlockLocal * l) {
  return glay__overflow_block(&l->ov, &l->flow) != GLAY_OVERFLOW_VISIBLE && ends_here(l);
}

/* Whether the containing block of `e` is an area that rows of the grid bound, of which some are in later fragments: a break may move them. */
static bool rows_open(const BlockLocal * l, const GLAY_Oof * e) {
  const GLAY_OofSolve * s = &l->solve;
  return l->brk.grid_rows && s->grid && !s->grid_rows && !e->inline_cb && !e->of_legend && glay__grid_abspos_rows(s->grid, l->data->props, e->box);
}

/* `space` is in the fragmentainer that the containing block is in, from `top` of it on. */
static void in_fragmentainer(GLAY_ModeStep * step, BlockLocal * l, GLAY_ConstraintSpace * space, GLAY_Unit top) {
  space->fragmentainer = l->brk.within;
  space->fragmentainer.yields = false; /* its place is given */
  space->placed = glay_step_space(step)->placed;
  space->fragmentainer.block_offset = top;
  space->fragmentainer.block_size = fragmentainer_size(l);
  space->fragmentainer.cloned_start = space->fragmentainer.cloned_end = glay_unit_zero();
  space->fragmentainer.spanners = space->fragmentainer.contained = false;
  space->fragmentainer.spanner = NULL;
  space->fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_EDGES;
  if (clips_here(l)) {
    glay__fragmentainer_endless(space); /* what is left of it is past the end, and not shown: it is not divided for that (Chromium) */
    space->fragmentainer.unforced = true;
    space->fragmentainer.enclosing = 0;
  }
}

/* Whether a box with an anchor name goes back to an earlier fragment, here or in a box inside this one: the next layout has it there. */
static bool names_go_back(const BlockLocal * l) {
  bool any = l->brk.back_named || (held_before(l) && held_before(l)->named);
  for (size_t i = 0; l->placed_boxes && i < l->placed_boxes->count; i++) {
    any = any || l->placed_boxes->items[i].named;
  }
  return any;
}

/* What `box`, at `inline_offset` and `top` of this fragment, is to go round, told to `space`: it is laid out again in each fragment it is in,
   where the places of exclusions are this fragment's (design.md, section 12, "Exclusions"). */
static GLAY_Result tell_fragment(BlockLocal * l, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_Unit top, GLAY_ConstraintSpace * space,
    GLAY_Error * error) {
  GLAY_LogicalRect at = *rect;
  GLAY_Result r;
  at.offset.block_offset = top;
  glay__wrap_unref(l->oof_told);
  l->oof_told = NULL;
  r = glay__block_oof_wrap(l, box, &at, &l->oof_told, error);
  space->wrap = l->oof_told;
  return r;
}

GLAY_Result glay__positioned_part(void * user, GLAY_ModeStep * step, const GLAY_Oof * e, const GLAY_LogicalRect * position, const GLAY_LayoutResult * res,
    bool parted, bool reads, GLAY_ConstraintSpace * space, GLAY_LogicalRect * rect, GLAY_OofFate * fate, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  BlockBreak * b = &l->brk;
  const GLAY_Unit zero = glay_unit_zero(), own = starts_in(l), end = fragmentainer_size(l);
  GLAY_Unit top = glay_unit_add(own, rect->offset.block_offset, &l->clamped), low;
  const char * feature, * at_step;
  GLAY_Unit whole;
  bool divides, crosses;
  GLAY_Result r;
  *fate = GLAY_OOF_HERE;
  /* Found in another of these, which has only now ended; and in a row whose height is looked for, only what is found in it counts (both browsers). */
  if (!parted && !e->begun && gives(b->given, e->box) && e->settled == height_so_far(l)) {
    b->exact = b->exact || e->settled;
    *fate = GLAY_OOF_LATER;
    return GLAY_OK;
  }
  const bool earlier = b->from && !e->begun && glay_unit_cmp(top, glay_unit_min_of(own, zero)) < 0;
  if (b->anchored && !parted && !e->begun && !e->settled && glay__anchored(l->data->props, e->box)) {
    if (anchors_open(l)) {
      *fate = GLAY_OOF_LATER;
      return keep(l, e, position, rect->offset.block_offset, NULL, ASKS, error);
    }
    if (names_go_back(l)) {
      *fate = GLAY_OOF_LATER; /* that may be its anchor: it is found again in the layout that has it there */
      return GLAY_OK;
    }
  }
  /* (A break that is forced in it is one where the column has no end too.) */
  const bool unending = b->within.endless && !glay__break_forces(l->data->props, &l->flow, &b->within, e->box);
  /* (Where only the box that clips has none, what begins above the column begins in the one before.) */
  const bool above = b->uncut && !glay_step_space(step)->fragmentainer.endless && glay_unit_cmp(top, zero) < 0;
  if ((unending || b->within.discards) && !e->from && !earlier && !above) {
    if (parted) {
      parted_breaks(l, e, res);
    }
    else if (glay__break_never(l->data->props, &l->flow, &b->within, e->box)) {
      b->tallest = glay_unit_max_of(b->tallest, rect->size.block_size); /* no column is less high (both browsers) */
    }
    else if (!b->within.discards && glay__block_break_divides(l, e->box, &feature, &at_step)) {
      *fate = GLAY_OOF_ASKED; /* nor is it than what is in the box and no break divides, which only a layout that may break says */
      in_fragmentainer(step, l, space, top);
      if ((r = tell_fragment(l, e->box, rect, top, space, error)) != GLAY_OK) {
        return r;
      }
      glay_step_layout(step, e->box, space);
      return GLAY_OK;
    }
    /* Nothing of it is in another; but with less room than this it is asked again, and anywhere else where it begins before its container. */
    b->exact = b->exact || glay_unit_cmp(rect->offset.block_offset, zero) < 0;
    if (res) {
      const GLAY_LogicalRect over = glay_fragment_overflow(glay_layout_result_fragment(res));
      const GLAY_Unit reach = glay_unit_max_of(rect->size.block_size, glay_unit_add(over.offset.block_offset, over.size.block_size, &l->clamped));
      b->needed = glay_unit_max_of(b->needed, glay_unit_add(rect->offset.block_offset, reach, &l->clamped));
    }
    return GLAY_OK;
  }
  b->exact = true;
  if (parted) {
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
    GLAY_BreakPoint * better = glay__fragmentainer_better(res);
    if (better && !b->positioned_stop) {
      b->positioned_stop = glay_break_point_ref(better);
      space->stop_at = b->positioned_stop;
      *fate = GLAY_OOF_ASKED;
    }
    else {
      glay_break_point_unref(b->positioned_stop);
      b->positioned_stop = NULL;
      if (t && glay_break_token_before(t)) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A positioned box began in a later fragmentainer than its place", NULL);
      }
      parted_breaks(l, e, res);
      return t ? keep(l, e, position, rect->offset.block_offset, t, GOES_ON, error) : GLAY_OK;
    }
  }
  else {
    const bool open = (e->inline_cb && e->cb_open) || rows_open(l, e) || (reads && earlier && height_so_far(l));
    const bool known = !open && (!((reads && !e->inline_cb) || earlier) || whole_height(l, l->solve.cb.size.block_size, &whole));
    if (!known || earlier) {
      *fate = GLAY_OOF_LATER;
      if (known && gives(b->given, e->box)) {
        return GLAY_OK; /* it was: while the height of a row is looked for, what is found in it is asked about once more */
      }
      return keep(l, e, position, rect->offset.block_offset, NULL, known ? BACK : ASKS, error);
    }
    /* Of a box that comes after one which spans the columns, the part above that one ends where it does, and what is blank under it is none of the
       height: what begins past that end is below, and what is placed from the end of the whole begins as much lower (Chromium). For one that
       comes before it the part goes on to the column's end (both browsers). */
    const GLAY_Unit stop = glay_unit_add(glay_unit_add(own, part_start(l), &l->clamped), b->part_high, &l->clamped);
    const bool blank = !e->from && !ends_here(l) && glay_unit_cmp(stop, end) < 0 && after_spanner(l, e);
    const int past = glay_unit_cmp(top, blank ? stop : end);
    if (blank && reads && past < 0) {
      const GLAY_Unit by = glay_unit_sub(end, stop, &l->clamped);
      rect->offset.block_offset = glay_unit_add(rect->offset.block_offset, by, &l->clamped);
      top = glay_unit_add(top, by, &l->clamped);
    }
    if (!b->from && !e->begun && b->within.later && glay_unit_cmp(top, zero) < 0) {
      if (b->within.kind != GLAY_FRAGMENTATION_REGION) {
        *fate = GLAY_OOF_AHEAD;
        return GLAY_OK;
      }
      if ((r = glay__block_refusal_add(l->allocator, l, e->box, "a positioned box that starts in a region before its containing block", "7.Z2b", error)) != GLAY_OK) {
        return r;
      }
    }
    if (clips_here(l) && !e->from) {
      return GLAY_OK; /* what is past its end is not shown, so nothing is divided for it (Chromium) */
    }
    /* (One of no height is still in the column that ends where it is: both browsers.) */
    if (!e->from && (past > 0 || (past == 0 && glay_unit_cmp(rect->size.block_size, zero) > 0))) {
      *fate = GLAY_OOF_LATER;
    }
    low = glay_unit_add(top, rect->size.block_size, &l->clamped);
    divides = glay__block_break_divides(l, e->box, &feature, &at_step);
    crosses = glay_unit_cmp(low, end) > 0;
    if (!divides && b->pages && res && !crosses) {
      /* On a page what overflows it is on the next ones too, as in flow. */
      const GLAY_LogicalOffset at = {zero, top};
      const GLAY_LogicalSize in = {l->size.inline_size, end};
      GLAY_LogicalRect all;
      crosses = glay__fragment_contribution(glay_layout_result_fragment(res), at, &l->flow, in, NULL, &all, &l->clamped) &&
          glay_unit_cmp(glay_unit_add(all.offset.block_offset, all.size.block_size, &l->clamped), end) > 0;
    }
    if (*fate == GLAY_OOF_LATER) {
      return keep(l, e, position, rect->offset.block_offset, NULL, WAITS, error);
    }
    if (!divides) {
      if (feature && crosses) {
        return glay__block_refusal_add(l->allocator, l, e->box, feature, at_step, error);
      }
      /* Where it crosses the end of a column, one that is to hold it is as high as that (both browsers). */
      if (!after_spanner(l, e)) {
        b->tallest = glay_unit_max_of(b->tallest, !b->pages && crosses ? low : rect->size.block_size);
      }
      /* On a page the rest of it is on the next. */
      return b->pages && crosses ? keep(l, e, position, rect->offset.block_offset, NULL, GOES_ON, error) : GLAY_OK;
    }
    *fate = GLAY_OOF_ASKED;
    in_fragmentainer(step, l, space, top);
    if (e->from) {
      space->fragmentainer.block_offset = zero;
      rect->offset.block_offset = glay_unit_neg(own);
    }
    else if (glay_unit_cmp(top, zero) > 0) {
      /* It is where it is, but its content may begin in the next. */
      space->fragmentainer_start = GLAY_FRAGMENTAINER_FIXED;
      if (glay__block_break_holds(step, l)) {
        space->fragmentainer_held = (GLAY_Size){GLAY_SIZE_DEFINITE, glay_unit_max()}; /* what begins it stays, as in flow (both browsers) */
      }
    }
  }
  if (*fate == GLAY_OOF_ASKED) {
    if ((r = tell_fragment(l, e->box, rect, e->from ? zero : top, space, error)) != GLAY_OK) {
      return r;
    }
    if (e->from) {
      glay_step_resume(step, e->box, space, e->from);
    }
    else {
      glay_step_layout(step, e->box, space);
    }
  }
  return GLAY_OK;
}

void glay__positioned_solve(BlockLocal * l, GLAY_OofSolve * s) {
  if (l->brk.on) {
    BlockBreak * b = &l->brk;
    GLAY_Unit whole;
    const GLAY_Unit down = glay_unit_sub(padding_start(l), glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped), &l->clamped);
    (void)whole_height(l, s->cb.size.block_size, &whole);
    b->part_high = glay_unit_add(s->cb.size.block_size, part_more(l), &l->clamped);
    if (height_so_far(l)) {
      whole = glay_unit_add(glay_unit_from_raw(b->was.above, NULL), b->part_high, &l->clamped);
    }
    s->part = glay__positioned_part;
    s->cb.offset.block_offset = glay_unit_add(s->cb.offset.block_offset, glay_unit_sub(down, glay_unit_from_raw(l->brk.was.passed, NULL), &l->clamped), &l->clamped);
    s->cb.size.block_size = whole;
    s->before[0] = held_before(l) ? held_before(l)->anchors : NULL;
    s->before[1] = l->brk.given ? l->brk.given->anchors : NULL;
    s->down = down_to(l);
    if (s->grid || l->brk.grid_rows) {
      s->grid_origin.block_offset = glay__positioned_content_start(l);
      if ((s->grid_rows = glay__grid_rows_whole(l->brk.grid_rows, &s->grid))) {
        s->grid_origin.block_offset = s->down;
      }
    }
  }
}

/* Those of what this fragment found that are in `state`, copied to `to`. */
static size_t pick(const BlockLocal * l, int state, Later * to) {
  const Later * later = (const Later *)l->brk.later;
  size_t n = 0;
  for (size_t i = 0; i < l->brk.later_count; i++) {
    if (later[i].state == state) {
      if (to) {
        to[n] = later[i];
      }
      n++;
    }
  }
  return n;
}

/* The ones to begin later: those this fragment did not reach, and what it found. */
static GLAY_Result waiting_make(BlockLocal * l, Waiting ** out, size_t * from, GLAY_Error * error) {
  const size_t found = pick(l, WAITS, NULL);
  size_t scratch;
  Waiting * was = waiting_before(l, &scratch), * w;
  const size_t left = was ? was->count - l->brk.later_from : 0;
  *out = NULL;
  *from = 0;
  if (!found) {
    if (left) {
      *out = waiting_ref(was);
      *from = l->brk.later_from;
    }
    return GLAY_OK;
  }
  if (!(w = waiting_new(l->allocator, left + found))) {
    return lists_oom(error);
  }
  (void)pick(l, WAITS, w->items);
  qsort(w->items, found, sizeof *w->items, by_place);
  /* Both parts are in order: they are merged from the end, where there is room. */
  for (size_t to = left + found, i = found, k = left; k;) {
    const Later * x = &was->items[l->brk.later_from + k - 1];
    if (i && by_place(&w->items[i - 1], x) > 0) {
      w->items[--to] = w->items[--i];
    }
    else {
      w->items[--to] = *x;
      k--;
    }
  }
  ahead_ref(w->items, w->count);
  *out = w;
  return GLAY_OK;
}

/* `before` and those that this fragment found to be in `state`: the ones that ask, but for those before where this one knows where they begin;
   or the ones that are fixed to every page. */
static GLAY_Result asking_make(BlockLocal * l, Asking * before, int state, Asking ** out, GLAY_Error * error) {
  const size_t found = pick(l, state, NULL);
  Asking * k;
  *out = NULL;
  if (!found) {
    *out = asking_ref(before);
    return GLAY_OK;
  }
  if (found > (SIZE_MAX - sizeof *k) / sizeof(Later) || !(k = (Asking *)l->allocator->malloc_fn(l->allocator->ctx, sizeof *k + found * sizeof(Later)))) {
    return lists_oom(error);
  }
  gcu_atomic_size_init(&k->refs, 1);
  k->allocator = l->allocator;
  k->before = asking_ref(before);
  k->count = pick(l, state, k->items);
  ahead_ref(k->items, k->count);
  *out = k;
  return GLAY_OK;
}

/* Answer the ones that begin in an earlier fragment. */
static GLAY_Result placed_make(BlockLocal * l, GLAY_AnchorsBefore * anchors, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const size_t back = pick(l, BACK, NULL), found = back + pick(l, RECALL, NULL);
  GLAY_PlacedBoxes * p;
  GLAY_Result r;
  if (!found) {
    return GLAY_OK;
  }
  if (!(p = (GLAY_PlacedBoxes *)a->calloc_fn(a->ctx, 1, sizeof *p + sizeof *p->items))) {
    return lists_oom(error);
  }
  gcu_atomic_size_init(&p->refs, 1);
  p->allocator = a;
  if (!(p->items[0].boxes = waiting_new(a, found))) {
    glay__placed_unref(p);
    return lists_oom(error);
  }
  (void)pick(l, BACK, p->items[0].boxes->items);
  (void)pick(l, RECALL, p->items[0].boxes->items + back);
  ahead_ref(p->items[0].boxes->items, found);
  p->count = 1;
  p->items[0].box = l->box;
  p->items[0].named = l->brk.back_named;
  p->items[0].anchors = glay__anchors_ref(anchors);
  p->items[0].rows = glay__grid_rows_ref(l->brk.grid_rows);
  p->items[0].before = l->brk.was.fragments;
  /* The whole: what has less of it to go by asks and does not answer. */
  p->items[0].tall = l->brk.icb ? glay_unit_from_raw(l->brk.was.tall, NULL) : l->solve.cb.size.block_size;
  qsort(p->items[0].boxes->items, found, sizeof(Later), by_place);
  waiting_index(p->items[0].boxes);
  r = glay__placed_join(a, &l->placed_boxes, p, NULL, error);
  glay__placed_unref(p);
  return r;
}

/* Give the token what is left of the boxes, if anything is. */
static GLAY_Result hold(GLAY_ModeStep * step, BlockLocal * l, GLAY_AnchorsBefore * anchors, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const Held * before = held_before(l);
  Later * later = (Later *)b->later;
  const size_t begun = pick(l, GOES_ON, NULL), every = pick(l, EVERY, NULL), left = b->later_count - every - pick(l, BACK, NULL) - pick(l, RECALL, NULL);
  size_t n = 0;
  Asking * asking = before && !all_known(l) ? before->asking : NULL;
  GLAY_InlinePieces * pieces = NULL;
  Held * h;
  GLAY_Result r;
  if (!b->token) {
    b->inline_oofs = b->from ? b->was.inline_oofs != 0 : glay__inline_boxes_contain(l); /* (else its token's making found it) */
  }
  /* (Where the box has ended, a positioned box that goes on beside it may still hold one that an inline box here contains.) */
  if ((glay__block_break_goes_on(l) || b->token || left || waiting_left(l)) &&
      (r = glay__inline_pieces_note(l, before ? before->pieces : NULL, glay_unit_neg(down_to(l)), &pieces, error)) != GLAY_OK) {
    return r;
  }
  const bool followed = b->icb && !b->token && glay_step_space(step)->fragmentainer.followed;
  const bool named = b->anchored && glay__block_break_goes_on(l) && names_go_back(l);
  if (!named && !followed && !asking && !pieces && !((anchors || b->grid_rows || every || (before && before->every)) && glay__block_break_goes_on(l)) && !left && !waiting_left(l)) {
    return GLAY_OK;
  }
  if (begun > (SIZE_MAX - sizeof *h) / sizeof *later || !(h = (Held *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *h + begun * sizeof *later))) {
    glay__inline_pieces_unref(pieces);
    return lists_oom(error);
  }
  gcu_atomic_size_init(&h->refs, 1);
  h->allocator = l->allocator;
  h->named = named;
  h->pieces = pieces;
  h->anchors = glay__anchors_ref(anchors);
  h->rows = glay__grid_rows_ref(b->grid_rows);
  if ((r = waiting_make(l, &h->waiting, &h->from, error)) == GLAY_OK && (r = asking_make(l, asking, ASKS, &h->asking, error)) == GLAY_OK &&
      (r = asking_make(l, before ? before->every : NULL, EVERY, &h->every, error)) == GLAY_OK) {
    for (size_t i = 0; i < b->later_count; i++) {
      if (later[i].state == GOES_ON) {
        h->begun[n++] = later[i];
        later[i].token = NULL; /* its reference moves */
        (void)glay__ahead_ref(later[i].entry.ahead);
      }
    }
    h->count = n;
    r = glay__block_break_hold(step, l, h, held_ref, held_unref, error);
  }
  held_unref(h);
  return r;
}

GLAY_Result glay__positioned_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  const Held * before = held_before(l);
  GLAY_AnchorsBefore * anchors = NULL;
  GLAY_Result r;
  if (!b->on || !b->asked_placed) {
    return GLAY_OK;
  }
  if (b->anchored && (glay__block_break_goes_on(l) || b->later_count) && contains(l) &&
      (r = glay__anchors_note(l->allocator, &l->flow, l->size, down_to(l), l->builder, before ? before->anchors : NULL, &anchors, error)) != GLAY_OK) {
    return r;
  }
  r = placed_make(l, anchors, error);
  if (r == GLAY_OK) {
    r = hold(step, l, anchors, error);
  }
  glay__anchors_unref(anchors);
  return r;
}
