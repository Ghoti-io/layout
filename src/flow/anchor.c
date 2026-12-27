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
 * Anchor positioning (design.md §12, "Anchor positioning"; CSS Anchor Positioning 1): which box an anchor() or
 * anchor-size() of an absolutely positioned box refers to, and where that box is.
 *
 * A containing block lays its out-of-flow boxes out in an order in which every box a later one may anchor to is already
 * placed, so an anchor is found among the fragments of the containing block's holder as they stand: the index below walks
 * them once, each new one once more as it is appended, and keeps each box's border box in the holder's coordinates, its
 * transforms applied. Of a containing block that fragmentainers divide, the earlier fragments' boxes are in it too.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/markup/css/css_math.h>

#include "flow_internal.h"

#include <stdlib.h>
#include <string.h>

/* One fragment of a box: its border box's bounding rectangle in the holder's border box, in px. */
typedef struct Entry {
  const GLAY_Box * box;
  const GLAY_Fragment * f;
  double x0, y0, x1, y1;
  const GLAY_Fragment * scroller; /* the nearest scroll container between it and the holder; NULL: none */
  bool fixed;                     /* it or a box round it is fixed to the viewport */
} Entry;

/* A box and its place in tree order, sorted by the box's address. */
typedef struct Ordinal {
  const GLAY_Box * box;
  size_t at;
} Ordinal;

struct GLAY_AnchorIndex {
  const GLAY_Allocator * allocator;
  Entry * entries;
  size_t count, capacity;
  size_t walked; /* the holder builder's children already in `entries` */
  bool begun;    /* the boxes of earlier fragments are */
  Ordinal * order;
  size_t order_count, order_capacity;
  struct GLAY_AnchorWalk * stack; /* the fragments walk() is in */
  size_t stack_count, stack_capacity;
};

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory finding anchors", NULL);
  return GLAY_ERR_OOM;
}

static GLAY_Result internal(GLAY_Error * error, const char * message) {
  glay__error_set(error, GLAY_ERR_INTERNAL, message, NULL);
  return GLAY_ERR_INTERNAL;
}

void glay__anchor_free(GLAY_OofSolve * s) {
  if (s->order) {
    s->allocator->free_fn(s->allocator->ctx, s->order);
  }
  s->order = NULL;
  s->order_capacity = 0;
  GLAY_AnchorIndex * index = s->anchors;
  if (index) {
    const GLAY_Allocator * a = index->allocator;
    a->free_fn(a->ctx, index->entries);
    a->free_fn(a->ctx, index->order);
    a->free_fn(a->ctx, index->stack);
    a->free_fn(a->ctx, index);
    s->anchors = NULL;
  }
  if (s->uses) {
    s->allocator->free_fn(s->allocator->ctx, s->uses);
    s->uses = NULL;
    s->use_capacity = 0;
  }
}

/* `items` with room for one more than `count`, moved where it had to be; NULL, `items` standing, out of memory. */
static void * room(const GLAY_Allocator * a, void * items, size_t * capacity, size_t count, size_t size) {
  size_t more = *capacity ? *capacity * 2 : 32;
  void * to;
  if (count < *capacity) {
    return items;
  }
  to = a->realloc_fn(a->ctx, items, more * size);
  if (to) {
    *capacity = more;
  }
  return to;
}

static const GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(box);
}

/* ---- which values hold anchor functions ---- */

static bool math_anchored(const GMARK_CSS_Math_Node * n) {
  if (n->anchor) {
    return true;
  }
  for (size_t i = 0; i < n->kid_count; i++) {
    if (math_anchored(n->kids[i])) {
      return true;
    }
  }
  return false;
}

bool glay__value_anchored(const GMARK_CSS_Value * v) {
  GMARK_CSS_Anchor_Function f;
  if (!v) {
    return false;
  }
  if (gmark_css_value_anchor(v, &f) || (v->math && math_anchored(v->math->root))) {
    return true;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (glay__value_anchored(&v->children[i])) {
      return true;
    }
  }
  return false;
}

static const GMARK_CSS_Value * value_of(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  return glay__value_single(gmark_css_computed_root(style, id));
}

void glay__anchor_sizes(const GLAY_FlowProps * props, GMARK_CSS_Property_Id out[GLAY_ANCHOR_SIZES]) {
  out[0] = props->width;
  out[1] = props->height;
  out[2] = props->min_width;
  out[3] = props->min_height;
  out[4] = props->max_width;
  out[5] = props->max_height;
}

bool glay__style_anchored(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Property_Id sizes[GLAY_ANCHOR_SIZES];
  if (!style) {
    return false;
  }
  for (int s = 0; s < 4; s++) {
    if (glay__value_anchored(value_of(style, props->inset[s])) || glay__value_anchored(value_of(style, props->margin[s]))) {
      return true;
    }
  }
  glay__anchor_sizes(props, sizes);
  for (int i = 0; i < GLAY_ANCHOR_SIZES; i++) {
    if (glay__value_anchored(value_of(style, sizes[i]))) {
      return true;
    }
  }
  return false;
}

bool glay__anchor_centered(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, id) : NULL;
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  for (size_t i = 0; i < n; i++) {
    if (glay__is_keyword(v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v, "anchor-center")) {
      return true;
    }
  }
  return false;
}

/* Whether `style` has a `position-area` other than `none`. */
static bool has_area(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->position_area) : NULL;
  return v && !glay__is_keyword(v, "none");
}

bool glay__style_anchor_placed(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return has_area(props, style) || glay__anchor_centered(style, props->justify_self) ||
      glay__anchor_centered(style, props->align_self);
}

/* ---- tree order ---- */

static int by_box(const void * a, const void * b) {
  const Ordinal * x = (const Ordinal *)a, * y = (const Ordinal *)b;
  uintptr_t p = (uintptr_t)x->box, q = (uintptr_t)y->box;
  return (p > q) - (p < q);
}

/* Number the boxes of `top`'s subtree in tree order, once. */
static GLAY_Result number(GLAY_AnchorIndex * ix, const GLAY_Box * top, GLAY_Error * error) {
  const GLAY_Box * b = top;
  if (ix->order_count) {
    return GLAY_OK;
  }
  while (b) {
    Ordinal * order = (Ordinal *)room(ix->allocator, ix->order, &ix->order_capacity, ix->order_count, sizeof *ix->order);
    if (!order) {
      return oom(error);
    }
    ix->order = order;
    ix->order[ix->order_count].box = b;
    ix->order[ix->order_count].at = ix->order_count;
    ix->order_count++;
    if (glay_box_first_child(b)) {
      b = glay_box_first_child(b);
      continue;
    }
    while (b != top && !glay_box_next_sibling(b)) {
      b = glay_box_parent(b);
    }
    b = b == top ? NULL : glay_box_next_sibling(b);
  }
  if (ix->order_count > 1) {
    qsort(ix->order, ix->order_count, sizeof *ix->order, by_box);
  }
  return GLAY_OK;
}

static size_t ordinal(const GLAY_AnchorIndex * ix, const GLAY_Box * box) {
  Ordinal key;
  const Ordinal * found;
  key.box = box;
  key.at = 0;
  found = (const Ordinal *)bsearch(&key, ix->order, ix->order_count, sizeof *ix->order, by_box);
  return found ? found->at : SIZE_MAX;
}

static GLAY_Result index_of(GLAY_OofSolve * s, GLAY_AnchorIndex ** out, GLAY_Error * error) {
  if (!s->anchors) {
    GLAY_AnchorIndex * ix = (GLAY_AnchorIndex *)s->allocator->malloc_fn(s->allocator->ctx, sizeof *ix);
    if (!ix) {
      return oom(error);
    }
    memset(ix, 0, sizeof *ix);
    ix->allocator = s->allocator;
    s->anchors = ix;
  }
  *out = s->anchors;
  return number(s->anchors, s->holder_box, error);
}

/* ---- the order the containing block lays its boxes out in ---- */

typedef struct Pending {
  uint32_t top;
  bool viewport_fixed;
  size_t at, was;
  GLAY_Oof entry;
} Pending;

static int by_layout(const void * a, const void * b) {
  const Pending * x = (const Pending *)a, * y = (const Pending *)b;
  if (x->top != y->top) {
    return x->top < y->top ? -1 : 1;
  }
  if (x->viewport_fixed != y->viewport_fixed) {
    return x->viewport_fixed ? 1 : -1;
  }
  if (x->at != y->at) {
    return x->at < y->at ? -1 : 1;
  }
  return (x->was > y->was) - (x->was < y->was);
}

static uint32_t top_of(const GLAY_Box * box) {
  for (; box; box = glay_box_parent(box)) {
    if (glay__box_top(box)) {
      return glay__box_top(box);
    }
  }
  return 0;
}

GLAY_Result glay__anchor_order(GLAY_OofSolve * s, GLAY_OofList * list, GLAY_Error * error) {
  GLAY_AnchorIndex * ix;
  Pending * pending;
  size_t n = list->count - s->next, i;
  bool anchored = false;
  GLAY_Result r;
  if (list->count <= s->ordered) {
    return GLAY_OK;
  }
  s->ordered = list->count;
  for (i = s->next; i < list->count && !anchored; i++) {
    const GMARK_CSS_Computed_Style * style = style_of(list->items[i].box);
    anchored = glay__style_anchored(s->props, style) || glay__style_anchor_placed(s->props, style) ||
        gmark_css_computed_position_option_count(style) ||
        (s->scrolls && style && glay__anchor_defaulted(s->props, style));
  }
  if ((!anchored && !s->anchors) || n < 2) {
    return GLAY_OK;
  }
  if ((r = index_of(s, &ix, error)) != GLAY_OK) {
    return r;
  }
  pending = (Pending *)s->allocator->malloc_fn(s->allocator->ctx, n * sizeof *pending);
  if (!pending) {
    return oom(error);
  }
  for (i = 0; i < n; i++) {
    const GLAY_Oof * e = &list->items[s->next + i];
    pending[i].entry = *e;
    pending[i].top = top_of(e->box);
    pending[i].viewport_fixed = s->viewport && !e->inline_cb && glay__box_position(s->props, e->box) == GLAY_POSITION_FIXED;
    pending[i].at = ordinal(ix, e->box);
    pending[i].was = i;
  }
  if (n > 1) {
    qsort(pending, n, sizeof *pending, by_layout);
  }
  for (i = 0; i < n; i++) {
    list->items[s->next + i] = pending[i].entry;
  }
  s->allocator->free_fn(s->allocator->ctx, pending);
  return GLAY_OK;
}

/* ---- where the boxes are ---- */

/* The bounding rectangle of the rectangle (x, y, x + w, y + h) as `m` maps it. */
static void bounds(const double m[16], double x, double y, double w, double h, Entry * e) {
  for (int corner = 0; corner < 4; corner++) {
    double px = x + (corner & 1 ? w : 0.0), py = y + (corner & 2 ? h : 0.0);
    double tx = m[0] * px + m[4] * py + m[12], ty = m[1] * px + m[5] * py + m[13], tw = m[3] * px + m[7] * py + m[15];
    if (tw > 0 && tw != 1.0) {
      tx /= tw;
      ty /= tw;
    }
    if (!corner || tx < e->x0) {
      e->x0 = tx;
    }
    if (!corner || tx > e->x1) {
      e->x1 = tx;
    }
    if (!corner || ty < e->y0) {
      e->y0 = ty;
    }
    if (!corner || ty > e->y1) {
      e->y1 = ty;
    }
  }
}

/* What a fragment is walked in: the matrix that maps the holder's coordinates of untransformed boxes to where they are
   drawn, the perspective of the fragment's parent element, and what is between it and the holder. */
typedef struct Walk {
  double m[16];
  const GLAY_FragmentTransform * perspective;
  double perspective_x, perspective_y;
  const GLAY_Fragment * scroller;
  bool fixed;
} Walk;

/* A fragment being walked: where it is, what its children are walked in, and the child to walk next. A stack of these
   is walked, so that no depth of boxes takes C stack. */
struct GLAY_AnchorWalk {
  const GLAY_Fragment * f;
  double x, y, w, h;
  Walk down;
  size_t i;
};

/* Put `f`, whose border box is (x, y, w, h), in the index, and on the stack for its children. */
static GLAY_Result enter(GLAY_AnchorIndex * ix, const GLAY_Fragment * f, double x, double y, double w, double h,
    const Walk * in, GLAY_Error * error) {
  const GLAY_Box * box = glay_fragment_box(f);
  const GLAY_FragmentTransform * t = glay_fragment_transform(f);
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
  Walk down = *in;
  if (t) {
    double next[16], placed[16];
    if (in->perspective) {
      glay__matrix_about(placed, in->perspective->m, in->perspective_x, in->perspective_y);
      glay__matrix_multiply(next, down.m, placed);
      memcpy(down.m, next, sizeof next);
    }
    glay__matrix_about(placed, t->m, x, y);
    glay__matrix_multiply(next, down.m, placed);
    memcpy(down.m, next, sizeof next);
  }
  if (box && !glay_box_anonymous(box) && style_of(box)) {
    Entry * e, * entries;
    entries = (Entry *)room(ix->allocator, ix->entries, &ix->capacity, ix->count, sizeof *ix->entries);
    if (!entries) {
      return oom(error);
    }
    ix->entries = entries;
    e = &ix->entries[ix->count++];
    e->box = box;
    e->f = f;
    e->scroller = in->scroller;
    e->fixed = in->fixed;
    bounds(down.m, x, y, w, h, e);
    down.perspective = NULL; /* an anonymous box or a line between keeps its parent element's */
  }
  if (glay_fragment_perspective(f)) {
    down.perspective = glay_fragment_perspective(f);
    down.perspective_x = x;
    down.perspective_y = y;
  }
  if (sc && sc->scroll_container) {
    down.scroller = f;
  }
  if (!glay_fragment_child_count(f)) {
    return GLAY_OK;
  }
  struct GLAY_AnchorWalk * stack = (struct GLAY_AnchorWalk *)room(ix->allocator, ix->stack, &ix->stack_capacity,
      ix->stack_count, sizeof *ix->stack);
  if (!stack) {
    return oom(error);
  }
  ix->stack = stack;
  struct GLAY_AnchorWalk * w_ = &ix->stack[ix->stack_count++];
  w_->f = f;
  w_->x = x;
  w_->y = y;
  w_->w = w;
  w_->h = h;
  w_->down = down;
  w_->i = 0;
  return GLAY_OK;
}

/* A block inside an inline box is, to that inline box, a fragment as wide as the containing block: the anonymous blocks beside it, which
   hold the box's parts, are. Widen the block's entry across the lines to the one at `p`, in the coordinates the entry was made in. */
static void widen_split(Entry * e, const Walk * in, double x, double y, const GLAY_PhysicalRect * p, bool across_x) {
  Entry wide;
  if (across_x) {
    bounds(in->m, x + glay_unit_to_px(p->x), e->y0, glay_unit_to_px(p->width), 0, &wide);
    e->x0 = wide.x0 < e->x0 ? wide.x0 : e->x0;
    e->x1 = wide.x1 > e->x1 ? wide.x1 : e->x1;
  }
  else {
    bounds(in->m, e->x0, y + glay_unit_to_px(p->y), 0, glay_unit_to_px(p->height), &wide);
    e->y0 = wide.y0 < e->y0 ? wide.y0 : e->y0;
    e->y1 = wide.y1 > e->y1 ? wide.y1 : e->y1;
  }
}

/* Whether `f` is of a block that splits an inline box (a line has no box). */
static bool split_block(const GLAY_Fragment * f) {
  const GLAY_Box * box = glay_fragment_box(f);
  return box && glay__box_split_in(box);
}

static bool anonymous_block(const GLAY_Fragment * f) {
  const GLAY_Box * box = glay_fragment_box(f);
  return box && glay_box_anonymous(box);
}

/* Index `f` and what is under it, in tree order. */
static GLAY_Result walk(GLAY_AnchorIndex * ix, const GLAY_Fragment * f, double x, double y, double w, double h, const Walk * in,
    GLAY_Error * error) {
  ix->stack_count = 0;
  GLAY_Result r = enter(ix, f, x, y, w, h, in, error);
  while (r == GLAY_OK && ix->stack_count) {
    struct GLAY_AnchorWalk * at = &ix->stack[ix->stack_count - 1];
    size_t i = at->i++;
    if (i == glay_fragment_child_count(at->f)) {
      ix->stack_count--;
      continue;
    }
    if (glay_fragment_child_suppressed(at->f, i)) {
      continue;
    }
    const GLAY_Fragment * c = glay_fragment_child(at->f, i);
    const GMARK_CSS_Flow * flow = glay_fragment_flow(at->f);
    GLAY_LogicalRect in_f;
    GLAY_PhysicalRect p;
    GLAY_Unit width, height;
    bool clamped = false;
    in_f.offset = glay_fragment_child_offset(at->f, i);
    in_f.size = glay_fragment_size_in(c, flow);
    if (glay_unit_from_px(at->w, &width, &clamped), glay_unit_from_px(at->h, &height, &clamped),
        glay_logical_to_physical(flow, width, height, &in_f, &p, &clamped) != GLAY_OK) {
      return internal(error, "A writing mode is outside markup's enumerations");
    }
    Walk child = at->down;
    child.fixed = child.fixed || glay_fragment_child_fixed(at->f, i);
    const GLAY_Fragment * holder = at->f;
    const double hx = at->x, hy = at->y, hw = at->w, hh = at->h; /* (`at` may move) */
    const size_t before = ix->count;
    r = enter(ix, c, at->x + glay_unit_to_px(p.x), at->y + glay_unit_to_px(p.y), glay_unit_to_px(p.width),
        glay_unit_to_px(p.height), &child, error); /* (`at` may move) */
    if (r == GLAY_OK && ix->count > before && split_block(c)) {
      for (size_t k = 0; k < glay_fragment_child_count(holder); k++) {
        const GLAY_Fragment * beside = glay_fragment_child(holder, k);
        GLAY_LogicalRect rect;
        if (!anonymous_block(beside)) {
          continue;
        }
        rect.offset = glay_fragment_child_offset(holder, k);
        rect.size = glay_fragment_size_in(beside, flow);
        if (glay_unit_from_px(hw, &width, &clamped), glay_unit_from_px(hh, &height, &clamped),
            glay_logical_to_physical(flow, width, height, &rect, &p, &clamped) != GLAY_OK) {
          return internal(error, "A writing mode is outside markup's enumerations");
        }
        widen_split(&ix->entries[before], &child, hx, hy, &p, glay_flow_inline_is_horizontal(flow));
        break;
      }
    }
  }
  return r;
}

/* Bring the index up to the holder builder's children. */
static GLAY_Result update(GLAY_OofSolve * s, GLAY_AnchorIndex * ix, const GLAY_FragmentBuilder * builder, GLAY_Error * error) {
  GLAY_Unit width = glay_flow_inline_is_horizontal(&s->flow) ? s->holder.inline_size : s->holder.block_size;
  GLAY_Unit height = glay_flow_inline_is_horizontal(&s->flow) ? s->holder.block_size : s->holder.inline_size;
  for (; ix->walked < glay__fragment_builder_child_count(builder); ix->walked++) {
    GLAY_LogicalRect in_holder;
    const GLAY_Fragment * c = glay__fragment_builder_child(builder, ix->walked, &in_holder.offset);
    GLAY_PhysicalRect p;
    Walk in;
    bool clamped = false;
    GLAY_Result r;
    if (glay__fragment_builder_child_suppressed(builder, ix->walked)) {
      continue;
    }
    in_holder.size = glay_fragment_size_in(c, &s->flow);
    if (glay_logical_to_physical(&s->flow, width, height, &in_holder, &p, &clamped) != GLAY_OK) {
      return internal(error, "A writing mode is outside markup's enumerations");
    }
    memset(&in, 0, sizeof in);
    in.m[0] = in.m[5] = in.m[10] = in.m[15] = 1.0;
    in.fixed = glay__fragment_builder_child_fixed(builder, ix->walked);
    const size_t before = ix->count;
    if ((r = walk(ix, c, glay_unit_to_px(p.x), glay_unit_to_px(p.y), glay_unit_to_px(p.width),
             glay_unit_to_px(p.height), &in, error)) != GLAY_OK) {
      return r;
    }
    if (ix->count <= before || !split_block(c)) {
      continue;
    }
    for (size_t k = 0; k < glay__fragment_builder_child_count(builder); k++) {
      GLAY_LogicalRect rect;
      const GLAY_Fragment * beside = glay__fragment_builder_child(builder, k, &rect.offset);
      if (!anonymous_block(beside)) {
        continue;
      }
      rect.size = glay_fragment_size_in(beside, &s->flow);
      if (glay_logical_to_physical(&s->flow, width, height, &rect, &p, &clamped) != GLAY_OK) {
        return internal(error, "A writing mode is outside markup's enumerations");
      }
      widen_split(&ix->entries[before], &in, 0.0, 0.0, &p, glay_flow_inline_is_horizontal(&s->flow));
      break;
    }
  }
  return GLAY_OK;
}

/* ---- a containing block in several fragments ---- */

/* The boxes of one fragment of a containing block, after those of the ones before it: "it sees the anchor box as unfragmented" (CSS Anchor
   Positioning 1, "anchor boxes"), so each is where it is in the fragments put end to end. */
struct GLAY_AnchorsBefore {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_AnchorsBefore * before;
  size_t count;
  Entry items[]; /* `f` is not kept */
};

GLAY_AnchorsBefore * glay__anchors_ref(GLAY_AnchorsBefore * b) {
  if (b) {
    gcu_atomic_size_fetch_add(&b->refs, 1);
  }
  return b;
}

void glay__anchors_unref(GLAY_AnchorsBefore * b) {
  while (b && gcu_atomic_size_fetch_sub(&b->refs, 1) == 1) {
    GLAY_AnchorsBefore * before = b->before;
    for (size_t i = 0; i < b->count; i++) {
      glay_fragment_unref((GLAY_Fragment *)glay__mutable(b->items[i].scroller));
    }
    b->allocator->free_fn(b->allocator->ctx, b);
    b = before;
  }
}

bool glay__anchors_equal(const GLAY_AnchorsBefore * a, const GLAY_AnchorsBefore * b) {
  for (; a != b; a = a->before, b = b->before) {
    if (!a || !b || a->count != b->count) {
      return false;
    }
    for (size_t i = 0; i < a->count; i++) {
      const Entry * x = &a->items[i], * y = &b->items[i];
      if (x->box != y->box || x->scroller != y->scroller || x->fixed != y->fixed || x->x0 < y->x0 || x->x0 > y->x0 || x->y0 < y->y0 || x->y0 > y->y0 ||
          x->x1 < y->x1 || x->x1 > y->x1 || x->y1 < y->y1 || x->y1 > y->y1) {
        return false;
      }
    }
  }
  return true;
}

bool glay__anchored(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = style_of(box);
  return style && (glay__style_anchored(props, style) || glay__style_anchor_placed(props, style) || gmark_css_computed_position_option_count(style) ||
                      glay__anchor_defaulted(props, style));
}

static bool placed_by_anchor(const void * props, const GLAY_Box * box) {
  return glay__box_abspos(box) && glay__anchored((const GLAY_FlowProps *)props, box);
}

bool glay__anchors_used(const GLAY_FlowProps * props, const GLAY_Box * box) {
  GLAY_AnchoredMemo * m = glay__box_anchored_memo(box);
  if (!m->any && m->epoch != glay__box_epoch(box)) { /* (once there is one, that is a reason to look and no more) */
    m->epoch = glay__box_epoch(box);
    m->any = glay__box_any(box, placed_by_anchor, props);
  }
  return m->any;
}

/* What leads from the whole of a containing block, whose block start is 0, to its fragment in a holder of `size`, along the block axis `*x`
   (physical); `down` leads there in `flow`. */
static GLAY_Result way_down(const GMARK_CSS_Flow * flow, GLAY_LogicalSize size, GLAY_Unit down, bool * x, double * by, GLAY_Error * error) {
  const bool horizontal = glay_flow_inline_is_horizontal(flow);
  const GLAY_LogicalRect at = {{glay_unit_zero(), down}, {glay_unit_zero(), glay_unit_zero()}};
  GLAY_PhysicalRect p;
  bool clamped = false;
  if (glay_logical_to_physical(flow, horizontal ? size.inline_size : size.block_size, horizontal ? size.block_size : size.inline_size, &at, &p, &clamped) !=
      GLAY_OK) {
    return internal(error, "A writing mode is outside markup's enumerations");
  }
  *x = !horizontal;
  *by = glay_unit_to_px(horizontal ? p.y : p.x);
  return GLAY_OK;
}

static void move(Entry * e, bool x, double by) {
  *(x ? &e->x0 : &e->y0) += by;
  *(x ? &e->x1 : &e->y1) += by;
}

GLAY_Result glay__anchors_note(const GLAY_Allocator * a, const GMARK_CSS_Flow * flow, GLAY_LogicalSize holder, GLAY_Unit down,
    const GLAY_FragmentBuilder * builder, GLAY_AnchorsBefore * before, GLAY_AnchorsBefore ** out, GLAY_Error * error) {
  GLAY_AnchorIndex ix;
  GLAY_OofSolve s;
  GLAY_AnchorsBefore * b = NULL;
  GLAY_Result r;
  bool x = false;
  double by = 0;
  memset(&ix, 0, sizeof ix);
  memset(&s, 0, sizeof s);
  ix.allocator = a;
  s.flow = *flow;
  s.holder = holder;
  if ((r = way_down(flow, holder, down, &x, &by, error)) == GLAY_OK && (r = update(&s, &ix, builder, error)) == GLAY_OK) {
    b = ix.count > (SIZE_MAX - sizeof *b) / sizeof(Entry) ? NULL : (GLAY_AnchorsBefore *)a->malloc_fn(a->ctx, sizeof *b + ix.count * sizeof(Entry));
    r = b ? GLAY_OK : oom(error);
  }
  if (b) {
    gcu_atomic_size_init(&b->refs, 1);
    b->allocator = a;
    b->before = glay__anchors_ref(before);
    b->count = ix.count;
    for (size_t i = 0; i < ix.count; i++) {
      b->items[i] = ix.entries[i];
      b->items[i].f = NULL;
      (void)glay_fragment_ref((GLAY_Fragment *)glay__mutable(b->items[i].scroller));
      move(&b->items[i], x, -by);
    }
  }
  a->free_fn(a->ctx, ix.entries);
  a->free_fn(a->ctx, ix.stack);
  *out = b;
  return r;
}

/* Put the boxes of earlier fragments in the index, where they are from the holder. */
static GLAY_Result begin(const GLAY_OofSolve * s, GLAY_AnchorIndex * ix, GLAY_Error * error) {
  bool x = false;
  double by = 0;
  GLAY_Result r = ix->begun || !(s->before[0] || s->before[1]) ? GLAY_OK : way_down(&s->flow, s->holder, s->down, &x, &by, error);
  for (int k = 0; r == GLAY_OK && !ix->begun && k < 2; k++) {
    for (const GLAY_AnchorsBefore * b = s->before[k]; b; b = b->before) {
      for (size_t i = 0; i < b->count; i++) {
        Entry * entries = (Entry *)room(ix->allocator, ix->entries, &ix->capacity, ix->count, sizeof *ix->entries);
        if (!entries) {
          return oom(error);
        }
        ix->entries = entries;
        ix->entries[ix->count] = b->items[i];
        move(&ix->entries[ix->count++], x, by);
      }
    }
  }
  ix->begun = r == GLAY_OK;
  return r;
}

/* ---- which box ---- */

/* Whether two boxes are one element's (an inline box a block broke has a box for each part). */
static bool same_box(const GLAY_Box * a, const GLAY_Box * b) {
  return a == b || (glay_box_node(a) == glay_box_node(b) && glay_box_pseudo(a) == glay_box_pseudo(b) &&
                       glay_box_mode(a) == glay_box_mode(b) && glay_box_node(a) && !glay__box_alone(a));
}

static bool absolutely_positioned(const GLAY_OofSolve * s, const GLAY_Box * box) {
  GLAY_Position at;
  if (glay_box_anonymous(box) || !style_of(box)) {
    return false;
  }
  at = glay__box_position(s->props, box);
  return at == GLAY_POSITION_ABSOLUTE || at == GLAY_POSITION_FIXED;
}

/* The box that is `box`'s containing block: NULL for the viewport. */
static const GLAY_Box * containing_block(const GLAY_OofSolve * s, const GLAY_Box * box) {
  const GLAY_Box * root = glay_box_tree_root(glay__box_tree(box));
  bool fixed;
  if (box == root) {
    return NULL;
  }
  if (!absolutely_positioned(s, box)) {
    return glay_box_parent(box);
  }
  fixed = glay__box_position(s->props, box) == GLAY_POSITION_FIXED;
  for (const GLAY_Box * a = glay_box_parent(box); a; a = glay_box_parent(a)) {
    const GLAY_Box * split;
    bool absolute_here = false, fixed_here = false;
    if (!glay_box_anonymous(a) && style_of(a)) {
      glay__oof_contains(s->props, a, glay_box_mode(a) == s->inline_mode, &absolute_here, &fixed_here);
      if (fixed ? fixed_here : absolute_here) {
        return a;
      }
    }
    for (split = glay__box_split_in(a); split; split = glay_box_parent(split)) {
      if (!glay_box_anonymous(split) && glay_box_mode(split) == s->inline_mode) {
        glay__oof_contains(s->props, split, true, &absolute_here, &fixed_here);
        if (fixed ? fixed_here : absolute_here) {
          return split;
        }
      }
    }
  }
  return fixed ? NULL : root;
}

/* Whether containing block `cb` (NULL: the viewport) is the containing block of `box`, or is an inline box that `box`, a box
   in the flow, broke in parts: what is in such a block is in the inline box too. */
static bool contained_in(const GLAY_OofSolve * s, const GLAY_Box * box, const GLAY_Box * cb) {
  const GLAY_Box * own = containing_block(s, box);
  if (own == cb || (own && cb && same_box(own, cb))) {
    return true;
  }
  if (cb && glay_box_mode(cb) == s->inline_mode && !absolutely_positioned(s, box)) {
    for (const GLAY_Box * split = glay__box_split_in(box); split; split = glay_box_parent(split)) {
      if (same_box(split, cb)) {
        return true;
      }
    }
  }
  return false;
}

/* "laid out strictly before" (CSS Anchor Positioning 1, "acceptable anchor element"): the box itself, or a box that is
   its containing block or further up, has `query`'s containing block and is not after it. */
static bool laid_out_before(const GLAY_OofSolve * s, const GLAY_Box * anchor, const GLAY_Box * query) {
  const GLAY_AnchorIndex * ix = s->anchors;
  const GLAY_Box * cb = containing_block(s, query);
  /* An element in the skipped contents of a box the query is not in is not laid out for it (CSS Containment 2, 4). */
  for (const GLAY_Box * x = glay_box_parent(anchor); x; x = glay_box_parent(x)) {
    if (glay__box_skip(x)->skipping) {
      const GLAY_Box * q = glay_box_parent(query);
      while (q && q != x) {
        q = glay_box_parent(q);
      }
      if (!q) {
        return false;
      }
    }
  }
  for (const GLAY_Box * x = anchor; x; x = containing_block(s, x)) {
    if (contained_in(s, x, cb)) {
      uint32_t mine = top_of(x), theirs = top_of(query);
      if (mine != theirs) {
        return mine < theirs;
      }
      return !absolutely_positioned(s, x) || ordinal(ix, x) < ordinal(ix, query);
    }
  }
  return false;
}

/* Whether the list `v` of dashed identifiers holds `name`, or `v` is `all` where `all` counts. */
static bool names(const GMARK_CSS_Value * v, const char * name, size_t length, bool all) {
  size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * item = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (!item->text.data) {
      continue;
    }
    if (item->kind == GMARK_CSS_VAL_KEYWORD) {
      if (all && item->text.length == 3 && glay__is_keyword(item, "all")) {
        return true;
      }
    }
    else if (item->text.length == length && !memcmp(item->text.data, name, length)) {
      return true;
    }
  }
  return false;
}

/* Whether `box` is an element whose `property`, anchor-name or anchor-scope, is not `none`. */
static bool declares(const GLAY_Box * box, GMARK_CSS_Property_Id property) {
  const GMARK_CSS_Value * v;
  if (glay_box_anonymous(box) || !style_of(box)) {
    return false;
  }
  v = gmark_css_computed_root(style_of(box), property);
  return v && !glay__is_keyword(v, "none");
}

bool glay__anchor_names_in(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_Box * b = box;
  while (b) {
    if (declares(b, props->anchor_name)) {
      return true;
    }
    if (glay_box_first_child(b)) {
      b = glay_box_first_child(b);
      continue;
    }
    while (b != box && !glay_box_next_sibling(b)) {
      b = glay_box_parent(b);
    }
    b = b == box ? NULL : glay_box_next_sibling(b);
  }
  return false;
}

/* The nearest of `box` and the boxes round it that declares anchor-scope (`scope`) or anchor-name; NULL for none. Each
   box the walk passes keeps the answer, so that asking from every box of a deep chain walks it once. */
static const GLAY_Box * declaring(const GLAY_OofSolve * s, const GLAY_Box * box, bool scope) {
  GMARK_CSS_Property_Id property = scope ? s->props->anchor_scope : s->props->anchor_name;
  const GLAY_Box * x, * found = NULL;
  uint64_t epoch;
  if (!box) {
    return NULL;
  }
  epoch = glay__box_epoch(box);
  for (x = box; x; x = glay_box_parent(x)) {
    const GLAY_AncestorMemo * m = glay__box_memo(x);
    if ((scope ? m->scope_epoch : m->named_epoch) == epoch) {
      found = scope ? m->scope : m->named;
      break;
    }
    if (declares(x, property)) {
      found = x;
      break;
    }
  }
  for (const GLAY_Box * y = box; y != x; y = glay_box_parent(y)) {
    GLAY_AncestorMemo * m = glay__box_memo(y);
    if (scope) {
      m->scope_epoch = epoch;
      m->scope = found;
    }
    else {
      m->named_epoch = epoch;
      m->named = found;
    }
  }
  return found;
}

/* The nearest of `box` and the boxes round it whose anchor-scope covers `name` of tree scope `context`. */
static const GLAY_Box * scope_of(const GLAY_OofSolve * s, const GLAY_Box * box, const char * name, size_t length,
    uint32_t context) {
  for (box = declaring(s, box, true); box; box = declaring(s, glay_box_parent(box), true)) {
    if (names(gmark_css_computed_root(style_of(box), s->props->anchor_scope), name, length, true) &&
        gmark_css_computed_declaration_context(style_of(box), s->props->anchor_scope) == context) {
      return box;
    }
  }
  return NULL;
}

/* Whether a reference of tree scope `from` loosely matches a name of tree scope `of`: its own, or one above it. */
static bool loosely(const GLAY_OofSolve * s, uint32_t from, uint32_t of) {
  if (from == of || !of) {
    return true;
  }
  while (s->tree && s->tree->size >= offsetof(GLAY_StyledTree, tree_scope_parent) + sizeof s->tree->tree_scope_parent &&
         s->tree->tree_scope_parent && from) {
    uint32_t up = s->tree->tree_scope_parent(s->tree->user, from);
    if (up >= from) {
      break; /* a host's tree scope has a lower number than its shadow tree's */
    }
    if (up == of) {
      return true;
    }
    from = up;
  }
  return false;
}

/* Whether `anchor` has the anchor name, as a reference of tree scope `context` from `query` sees it. */
static bool named(const GLAY_OofSolve * s, const GLAY_Box * anchor, const GLAY_Box * query, const char * name, size_t length,
    uint32_t context) {
  uint32_t of;
  if (!names(gmark_css_computed_root(style_of(anchor), s->props->anchor_name), name, length, false)) {
    return false;
  }
  of = gmark_css_computed_declaration_context(style_of(anchor), s->props->anchor_name);
  return loosely(s, context, of) && scope_of(s, anchor, name, length, of) == scope_of(s, glay_box_parent(query), name, length, of);
}

static bool indexed(const GLAY_AnchorIndex * ix, const GLAY_Box * box) {
  for (size_t i = 0; i < ix->count; i++) {
    if (same_box(ix->entries[i].box, box)) {
      return true;
    }
  }
  return false;
}

/* The target anchor element of `query` for a name (CSS Anchor Positioning 1, "target anchor element"): the nearest box
   round it that has the name and is acceptable, else the last in tree order. NULL: none. */
static const GLAY_Box * target(const GLAY_OofSolve * s, const GLAY_Box * query, const char * name, size_t length,
    uint32_t context) {
  const GLAY_AnchorIndex * ix = s->anchors;
  const GLAY_Box * best = NULL;
  size_t best_at = 0;
  for (const GLAY_Box * a = declaring(s, glay_box_parent(query), false); a; a = declaring(s, glay_box_parent(a), false)) {
    if (named(s, a, query, name, length, context) && indexed(ix, a) &&
        laid_out_before(s, a, query)) {
      return a;
    }
  }
  for (size_t i = 0; i < ix->count; i++) {
    const GLAY_Box * box = ix->entries[i].box;
    size_t at;
    if (!named(s, box, query, name, length, context)) {
      continue;
    }
    at = ordinal(ix, box);
    if ((!best || at > best_at) && laid_out_before(s, box, query)) {
      best = box;
      best_at = at;
    }
  }
  return best;
}

/* The implicit anchor element of `query` (CSS Anchor Positioning 1, "implicit anchor element"), where it is acceptable. */
static const GLAY_Box * implicit(const GLAY_OofSolve * s, const GLAY_Box * query) {
  const GLAY_AnchorIndex * ix = s->anchors;
  GLAY_Node node = (GLAY_Node)glay_box_node(query);
  if (glay_box_pseudo(query) == GLAY_PSEUDO_NONE) {
    if (!s->tree || s->tree->size < offsetof(GLAY_StyledTree, implicit_anchor) + sizeof s->tree->implicit_anchor ||
        !s->tree->implicit_anchor || !(node = s->tree->implicit_anchor(s->tree->user, node))) {
      return NULL;
    }
  }
  /* The box of `node` itself: a pseudo-element's originating element. */
  for (size_t i = 0; i < ix->count; i++) {
    const GLAY_Box * box = ix->entries[i].box;
    if (box != query && glay_box_node(box) == node && glay_box_pseudo(box) == GLAY_PSEUDO_NONE &&
        laid_out_before(s, box, query)) {
      return box;
    }
  }
  return NULL;
}

/* The element box round `query` that a `match-parent` anchor is that of (a pseudo-element's is its originating
   element's own box); NULL where it has none that is absolutely positioned, which only one has a default anchor. */
static const GLAY_Box * anchor_parent(const GLAY_OofSolve * s, const GLAY_Box * query) {
  const GLAY_Box * parent = glay_box_parent(query);
  while (parent && glay_box_anonymous(parent)) {
    parent = glay_box_parent(parent);
  }
  if (glay_box_pseudo(query) != GLAY_PSEUDO_NONE) {
    for (size_t i = 0; i < s->anchors->count; i++) {
      const GLAY_Box * box = s->anchors->entries[i].box;
      if (glay_box_node(box) == glay_box_node(query) && glay_box_pseudo(box) == GLAY_PSEUDO_NONE) {
        parent = box;
        break;
      }
    }
  }
  return parent && style_of(parent) && absolutely_positioned(s, parent) ? parent : NULL;
}

static bool matches_parent(const GLAY_OofSolve * s, const GLAY_Box * query) {
  const GMARK_CSS_Value * v = value_of(style_of(query), s->props->position_anchor);
  return v && glay__is_keyword(v, "match-parent");
}

/* The default anchor element of `query` (CSS Anchor Positioning 1, 'position-anchor'). NULL: none. */
static const GLAY_Box * default_anchor(const GLAY_OofSolve * s, const GLAY_Box * query) {
  /* `match-parent` up to the box that names one of its own, without recursion. */
  const GLAY_Box * from = query, * found;
  while (matches_parent(s, from)) {
    if (!(from = anchor_parent(s, from))) {
      return NULL;
    }
  }
  const GMARK_CSS_Computed_Style * style = style_of(from);
  const GMARK_CSS_Value * v = value_of(style, s->props->position_anchor);
  if (!v || glay__is_keyword(v, "none") || (glay__is_keyword(v, "normal") && !has_area(s->props, style))) {
    return NULL;
  }
  /* `normal` is `auto` where `position-area` is not `none`. */
  if (glay__is_keyword(v, "auto") || glay__is_keyword(v, "normal")) {
    found = implicit(s, from);
  }
  else {
    found = v->text.data ? target(s, from, v->text.data, v->text.length,
                               gmark_css_computed_declaration_context(style, s->props->position_anchor))
                         : NULL;
  }
  /* Each box that matched its parent needs the anchor acceptable to itself too. */
  for (const GLAY_Box * b = query; found && b != from; b = anchor_parent(s, b)) {
    if (!laid_out_before(s, found, b)) {
      found = NULL;
    }
  }
  return found;
}

/* ---- the functions' values ---- */

static bool view_anchor_scroll(const GLAY_ViewSource * view, const GLAY_Box * box, const GLAY_Box * anchor, GLAY_Unit * x,
    GLAY_Unit * y);

/* The remembered scroll offset `box`'s placing takes for `anchor`: what the context gave it, else what the caller keeps,
   else none. */
static void remembered(const GLAY_ViewSource * view, const GLAY_Box * box, const GLAY_Box * anchor, GLAY_Unit * x,
    GLAY_Unit * y) {
  size_t n;
  const GLAY_AnchorMemory * m = glay__box_anchor_memory(box, &n);
  *x = *y = glay_unit_zero();
  for (size_t i = 0; i < n; i++) {
    if (m[i].node == glay_box_node(anchor) && m[i].pseudo == (int)glay_box_pseudo(anchor)) {
      *x = m[i].x;
      *y = m[i].y;
      return;
    }
  }
  GLAY_Unit vx = glay_unit_zero(), vy = glay_unit_zero();
  if (view_anchor_scroll(view, box, anchor, &vx, &vy)) {
    *x = vx;
    *y = vy;
  }
}

/* List `anchor` among those the box being placed refers to, once, and give its remembered offset (`x` and `y` may be
   NULL). */
static GLAY_Result use(GLAY_AnchorQuery * q, const GLAY_Box * anchor, GLAY_Unit * x, GLAY_Unit * y, GLAY_Error * error) {
  GLAY_OofSolve * s = q->solve;
  GLAY_AnchorUses * u = s->uses;
  GLAY_Unit rx, ry;
  size_t i = 0;
  remembered(s->environment ? s->environment->view : NULL, q->box, anchor, &rx, &ry);
  if (x) {
    *x = rx;
    *y = ry;
  }
  for (; u && i < u->count; i++) {
    if (u->use[i].anchor == anchor) {
      return GLAY_OK;
    }
  }
  if (!u || u->count == s->use_capacity) {
    size_t capacity = s->use_capacity ? s->use_capacity * 2 : 4;
    u = (GLAY_AnchorUses *)s->allocator->realloc_fn(s->allocator->ctx, s->uses,
        offsetof(GLAY_AnchorUses, use) + capacity * sizeof u->use[0]);
    if (!u) {
      return oom(error);
    }
    if (!s->uses) {
      memset(u, 0, offsetof(GLAY_AnchorUses, use));
    }
    s->uses = u;
    s->use_capacity = capacity;
  }
  u->use[u->count].anchor = anchor;
  u->use[u->count].x = rx;
  u->use[u->count].y = ry;
  u->count++;
  return GLAY_OK;
}

void glay__anchor_containing(GLAY_AnchorQuery * q, const GLAY_PhysicalRect * cb) {
  q->cb[0] = glay_unit_to_px(cb->x);
  q->cb[1] = glay_unit_to_px(cb->y);
  q->cb[2] = glay_unit_to_px(glay_unit_add(cb->x, cb->width, q->solve->clamped));
  q->cb[3] = glay_unit_to_px(glay_unit_add(cb->y, cb->height, q->solve->clamped));
}

bool glay__anchor_defaulted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = value_of(style, props->position_anchor);
  return v && !glay__is_keyword(v, "none") && (!glay__is_keyword(v, "normal") || has_area(props, style));
}

GLAY_Result glay__anchor_begin(GLAY_OofSolve * s, const GLAY_FragmentBuilder * builder, const GLAY_Box * box,
    const GLAY_PhysicalRect * cb, GLAY_AnchorQuery * q, GLAY_Error * error) {
  GLAY_AnchorIndex * ix;
  GLAY_Result r;
  memset(q, 0, sizeof *q);
  if ((r = index_of(s, &ix, error)) != GLAY_OK || (r = begin(s, ix, error)) != GLAY_OK || (r = update(s, ix, builder, error)) != GLAY_OK) {
    return r;
  }
  q->solve = s;
  q->box = box;
  q->style = style_of(box);
  glay__anchor_containing(q, cb);
  q->zoom = glay__used_zoom(q->style);
  q->standard = default_anchor(s, box);
  if (s->uses) {
    s->uses->count = 0;
    s->uses->compensates_x = s->uses->compensates_y = false;
    s->uses->standard = NULL;
  }
  if (q->standard) {
    const Entry * e = NULL;
    for (size_t i = 0; i < ix->count && !e; i++) {
      e = same_box(ix->entries[i].box, q->standard) ? &ix->entries[i] : NULL;
    }
    if (!e) {
      return internal(error, "A default anchor is not where it was found");
    }
    q->standard_scroller = e->scroller;
    q->standard_fixed = e->fixed;
    /* The default anchor's offset is remembered whether or not a function refers to it. */
    if ((r = use(q, e->box, NULL, NULL, error)) != GLAY_OK) {
      return r;
    }
    s->uses->standard = e->box;
    remembered(s->environment ? s->environment->view : NULL, q->box, e->box, &s->uses->x, &s->uses->y);
  }
  return GLAY_OK;
}

GLAY_Result glay__anchor_end(GLAY_AnchorQuery * q, GLAY_Error * error) {
  const GLAY_AnchorUses * u = q->solve->uses;
  return glay__box_set_anchor_uses(q->box, u && u->count ? u : NULL, error);
}

/* One anchor() or anchor-size() of the property being resolved. */
typedef struct Use {
  GLAY_AnchorQuery * q;
  GLAY_AnchorSlot slot;
  uint32_t context;
  GLAY_Result result; /* of keeping what was referred to */
  GLAY_Error * error;
} Use;

/* The rectangle of the fragments of `anchor`'s box in the index; false where it has none. */
static bool rect_of(const GLAY_AnchorIndex * ix, const GLAY_Box * anchor, Entry * at, const Entry ** first) {
  *first = NULL;
  /* A fragmented anchor box is the rectangle bounding its fragments. */
  for (size_t i = 0; i < ix->count; i++) {
    const Entry * e = &ix->entries[i];
    /* (A block that splits an inline box is one of that box's fragments.) */
    const GLAY_Box * split = glay__box_split_in(e->box);
    while (split && !same_box(split, anchor)) {
      split = glay_box_parent(split);
    }
    if (!split && !same_box(e->box, anchor)) {
      continue;
    }
    if (!*first) {
      *at = *e;
      *first = e;
    }
    else {
      at->x0 = e->x0 < at->x0 ? e->x0 : at->x0;
      at->y0 = e->y0 < at->y0 ? e->y0 : at->y0;
      at->x1 = e->x1 > at->x1 ? e->x1 : at->x1;
      at->y1 = e->y1 > at->y1 ? e->y1 : at->y1;
    }
  }
  return *first != NULL;
}

/* Move `at` to where its remembered offset leaves it, listing the anchor among those the box refers to. */
static GLAY_Result seen(GLAY_AnchorQuery * q, const GLAY_Box * anchor, Entry * at, GLAY_Error * error) {
  GLAY_Unit rx, ry;
  GLAY_Result r = use(q, anchor, &rx, &ry, error);
  if (r != GLAY_OK) {
    return r;
  }
  at->x0 -= glay_unit_to_px(rx);
  at->x1 -= glay_unit_to_px(rx);
  at->y0 -= glay_unit_to_px(ry);
  at->y1 -= glay_unit_to_px(ry);
  return GLAY_OK;
}

GLAY_Result glay__anchor_default_rect(GLAY_AnchorQuery * q, GLAY_PhysicalRect * out, bool * found, GLAY_Error * error) {
  Entry at = {0};
  const Entry * first;
  GLAY_Unit x0 = glay_unit_zero(), y0 = glay_unit_zero(), x1 = glay_unit_zero(), y1 = glay_unit_zero();
  bool * clamped = q->solve->clamped;
  GLAY_Result r;
  *found = q->standard && rect_of(q->solve->anchors, q->standard, &at, &first);
  if (!*found) {
    return GLAY_OK;
  }
  if ((r = seen(q, first->box, &at, error)) != GLAY_OK) {
    return r;
  }
  (void)glay_unit_from_px(at.x0, &x0, clamped);
  (void)glay_unit_from_px(at.y0, &y0, clamped);
  (void)glay_unit_from_px(at.x1, &x1, clamped);
  (void)glay_unit_from_px(at.y1, &y1, clamped);
  out->x = x0;
  out->y = y0;
  out->width = glay_unit_sub(x1, x0, clamped);
  out->height = glay_unit_sub(y1, y0, clamped);
  return GLAY_OK;
}

static bool function_px(void * user, const GMARK_CSS_Anchor_Function * f, double * px) {
  Use * u = (Use *)user;
  GLAY_AnchorQuery * q = u->q;
  GLAY_OofSolve * s = q->solve;
  const GLAY_Box * anchor;
  Entry at = {0};
  const Entry * first;
  int axis = u->slot.axis;
  GMARK_CSS_Flow own = gmark_css_computed_flow(q->style);
  anchor = f->name.length ? target(s, q->box, f->name.data, f->name.length, u->context) : q->standard;
  q->lost = q->lost || (!f->name.length && !q->standard);
  if (!anchor || !rect_of(s->anchors, anchor, &at, &first)) {
    return false;
  }
  if ((u->result = seen(q, first->box, &at, u->error)) != GLAY_OK) {
    return false;
  }
  /* A box follows the default anchor in an axis where an inset refers to something scrolling with it. */
  if (!f->is_size && u->slot.side >= 0 && q->standard && first->scroller == q->standard_scroller &&
      first->fixed == q->standard_fixed) {
    if (axis) {
      s->uses->compensates_y = true;
    }
    else {
      s->uses->compensates_x = true;
    }
  }
  if (f->is_size) {
    bool horizontal;
    switch (f->size) {
    case GMARK_CSS_ANCHOR_SIZE_WIDTH:
      horizontal = true;
      break;
    case GMARK_CSS_ANCHOR_SIZE_HEIGHT:
      horizontal = false;
      break;
    case GMARK_CSS_ANCHOR_SIZE_BLOCK:
      horizontal = !glay_flow_inline_is_horizontal(&s->flow);
      break;
    case GMARK_CSS_ANCHOR_SIZE_INLINE:
      horizontal = glay_flow_inline_is_horizontal(&s->flow);
      break;
    case GMARK_CSS_ANCHOR_SIZE_SELF_BLOCK:
      horizontal = !glay_flow_inline_is_horizontal(&own);
      break;
    case GMARK_CSS_ANCHOR_SIZE_SELF_INLINE:
      horizontal = glay_flow_inline_is_horizontal(&own);
      break;
    default:
      horizontal = axis == 0;
      break;
    }
    *px = (horizontal ? at.x1 - at.x0 : at.y1 - at.y0) / q->zoom;
    return true;
  }
  {
    bool low_property = u->slot.side == GMARK_CSS_SIDE_LEFT || u->slot.side == GMARK_CSS_SIDE_TOP;
    double low = axis ? at.y0 : at.x0, high = axis ? at.y1 : at.x1, edge, fraction = 0.0;
    bool percentage = false;
    const GMARK_CSS_Flow * flow = &s->flow;
    bool from_start = false;
    if (u->slot.side < 0) {
      return false;
    }
    switch (f->side) {
    case GMARK_CSS_ANCHOR_SIDE_LEFT:
    case GMARK_CSS_ANCHOR_SIDE_TOP:
      edge = low;
      break;
    case GMARK_CSS_ANCHOR_SIDE_RIGHT:
    case GMARK_CSS_ANCHOR_SIDE_BOTTOM:
      edge = high;
      break;
    case GMARK_CSS_ANCHOR_SIDE_INSIDE:
      edge = low_property ? low : high;
      break;
    case GMARK_CSS_ANCHOR_SIDE_OUTSIDE:
      edge = low_property ? high : low;
      break;
    case GMARK_CSS_ANCHOR_SIDE_SELF_START:
      flow = &own;
      from_start = true;
      break;
    case GMARK_CSS_ANCHOR_SIDE_START:
      from_start = true;
      break;
    case GMARK_CSS_ANCHOR_SIDE_SELF_END:
      flow = &own;
      from_start = true;
      fraction = 1.0;
      break;
    case GMARK_CSS_ANCHOR_SIDE_END:
      from_start = true;
      fraction = 1.0;
      break;
    case GMARK_CSS_ANCHOR_SIDE_CENTER:
      from_start = true;
      fraction = 0.5;
      break;
    case GMARK_CSS_ANCHOR_SIDE_PERCENTAGE:
      from_start = true;
      percentage = true;
      break;
    default:
      return false;
    }
    if (from_start) {
      double along = fraction * (high - low);
      if (percentage) {
        /* The percentage of the anchor's extent, resolved by markup (design.md §2.1). */
        GMARK_CSS_Value pct;
        memset(&pct, 0, sizeof pct);
        pct.kind = GMARK_CSS_VAL_PERCENTAGE;
        pct.number = f->side_percentage;
        if (!gmark_css_percentage_resolve(&pct, high - low, &along)) {
          return false;
        }
      }
      edge = glay__start_is_low(flow, axis) ? low + along : high - along;
    }
    *px = (low_property ? edge - q->cb[axis] : q->cb[axis + 2] - edge) / q->zoom;
    return true;
  }
}

GLAY_Result glay__anchor_length(GLAY_AnchorQuery * q, GMARK_CSS_Property_Id property, const GMARK_CSS_Value * v,
    GLAY_AnchorSlot slot, GLAY_Unit basis, GLAY_Unit * out, bool * valid, GLAY_Error * error) {
  GMARK_CSS_Math_Env env;
  GMARK_CSS_Status status;
  Use u;
  double px = 0.0;
  bool resolved = false;
  u.q = q;
  u.slot = slot;
  u.context = gmark_css_computed_declaration_context(q->style, property);
  u.result = GLAY_OK;
  u.error = error;
  memset(&env, 0, sizeof env);
  env.user = &u;
  env.anchor = function_px;
  env.has_percent_basis = true;
  env.percent_basis = glay_unit_to_px(basis) / q->zoom;
  status = gmark_css_value_resolve_length(v, &env, NULL, &px, &resolved);
  if (u.result != GLAY_OK) {
    return u.result;
  }
  if (status == GMARK_CSS_E_OOM) {
    return oom(error);
  }
  if (status != GMARK_CSS_OK) {
    return internal(error, "markup refused to resolve an anchor function");
  }
  /* A function that cannot be resolved, with no fallback, makes the declaration invalid at computed-value time. */
  *valid = resolved;
  *out = glay_unit_zero();
  if (resolved) {
    (void)glay_unit_from_px(px * q->zoom, out, q->solve->clamped);
  }
  return GLAY_OK;
}

/* A function of a calc-size() calculation as it is asked for, kept for the box's own layout. */
typedef struct {
  Use use;
  GMARK_CSS_Property_Id property;
  size_t level;
  GLAY_AnchorAnswers * into;
} Recording;

static bool recorded_px(void * user, const GMARK_CSS_Anchor_Function * f, double * px) {
  Recording * r = (Recording *)user;
  GLAY_AnchorAnswers * into = r->into;
  const GLAY_Allocator * a = r->use.q->solve->allocator;
  GLAY_AnchorAnswer * answer;
  double v = 0.0;
  bool resolved = function_px(&r->use, f, &v);
  if (r->use.result != GLAY_OK) {
    return false;
  }
  if (into->count == into->capacity) {
    size_t capacity = into->capacity ? into->capacity * 2 : 4;
    GLAY_AnchorAnswer * grown = (GLAY_AnchorAnswer *)a->realloc_fn(a->ctx, into->items, capacity * sizeof *grown);
    if (!grown) {
      r->use.result = oom(r->use.error);
      return false;
    }
    into->items = grown;
    into->capacity = capacity;
  }
  answer = &into->items[into->count++];
  memset(answer, 0, sizeof *answer); /* the answers are compared as bytes */
  answer->property = r->property;
  answer->level = r->level;
  answer->resolved = resolved;
  if (resolved) {
    answer->px = v;
    *px = v;
  }
  return resolved;
}

GLAY_Result glay__anchor_calc(GLAY_AnchorQuery * q, GMARK_CSS_Property_Id property, const GMARK_CSS_Value * calc,
    size_t level, GLAY_AnchorSlot slot, GLAY_AnchorAnswers * into, bool * valid, GLAY_Error * error) {
  GMARK_CSS_Math_Env env;
  GMARK_CSS_Status status;
  Recording r;
  double px = 0.0;
  bool resolved = false;
  r.use.q = q;
  r.use.slot = slot;
  r.use.context = gmark_css_computed_declaration_context(q->style, property);
  r.use.result = GLAY_OK;
  r.use.error = error;
  r.property = property;
  r.level = level;
  r.into = into;
  memset(&env, 0, sizeof env);
  env.user = &r;
  env.anchor = recorded_px;
  /* Whether it resolves depends on neither the basis nor the percentage basis. */
  status = gmark_css_calc_size_resolve(calc, 0.0, &env, NULL, &px, &resolved);
  if (r.use.result != GLAY_OK) {
    return r.use.result;
  }
  if (status == GMARK_CSS_E_OOM) {
    return oom(error);
  }
  if (status != GMARK_CSS_OK) {
    return internal(error, "markup refused to resolve a calc-size() calculation");
  }
  *valid = resolved;
  return GLAY_OK;
}

/* ---- what has scrolled since ---- */

/* One fragment, with where scrolling and sticky positioning have it now: how far, in the holder that is the whole
   layout, it is from where layout put it. */
typedef struct Moved {
  const GLAY_Fragment * f;
  size_t parent;
  bool fixed;                    /* to the viewport, which scrolling does not move */
  GLAY_Unit sticky_x, sticky_y;  /* its own sticky shift */
  size_t shifted;                /* 1 + the last scroll container that added to it */
  GLAY_Unit scroll_x, scroll_y;  /* what its own scrolling moves its content by */
  GLAY_Unit x, y;
} Moved;

typedef struct At {
  const void * key;
  size_t index;
} At;

static int by_key(const void * a, const void * b) {
  const At * x = (const At *)a, * y = (const At *)b;
  uintptr_t p = (uintptr_t)x->key, q = (uintptr_t)y->key;
  if (p != q) {
    return p < q ? -1 : 1;
  }
  return (x->index > y->index) - (x->index < y->index);
}

/* The first index at or after `from` that `key` is at, or SIZE_MAX. */
static size_t at_of(const At * at, size_t count, const void * key, size_t from) {
  At want = {key, from};
  size_t low = 0, high = count;
  while (low < high) {
    size_t mid = low + (high - low) / 2;
    if (by_key(&at[mid], &want) < 0) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  return low < count && at[low].key == key ? at[low].index : SIZE_MAX;
}

static bool view_state(const GLAY_ViewSource * view, const void * node, int pseudo, GLAY_ScrollState * out) {
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  if (!view || view->size < offsetof(GLAY_ViewSource, state) + sizeof view->state || !view->state || !node ||
      !view->state(view->user, node, pseudo, out)) {
    memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    return false;
  }
  return true;
}

static bool view_anchor_scroll(const GLAY_ViewSource * view, const GLAY_Box * box, const GLAY_Box * anchor, GLAY_Unit * x,
    GLAY_Unit * y) {
  return view && view->size >= offsetof(GLAY_ViewSource, anchor_scroll) + sizeof view->anchor_scroll && view->anchor_scroll &&
      view->anchor_scroll(view->user, glay_box_node(box), (int)glay_box_pseudo(box), glay_box_node(anchor),
          (int)glay_box_pseudo(anchor), x, y);
}

/* Whether the offsets `box` was placed with are not what the caller keeps now. */
static bool memory_stale(const GLAY_ViewSource * view, const GLAY_Box * box) {
  size_t n;
  const GLAY_AnchorMemory * m = glay__box_anchor_memory(box, &n);
  bool kept = view && view->size >= offsetof(GLAY_ViewSource, anchor_scroll) + sizeof view->anchor_scroll && view->anchor_scroll;
  for (size_t i = 0; i < n; i++) {
    GLAY_Unit x = glay_unit_zero(), y = glay_unit_zero();
    if (!kept || !view->anchor_scroll(view->user, glay_box_node(box), (int)glay_box_pseudo(box), m[i].node, m[i].pseudo, &x, &y)) {
      x = y = glay_unit_zero();
    }
    if (glay_unit_cmp(x, m[i].x) || glay_unit_cmp(y, m[i].y)) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__anchor_restart(const GLAY_ViewSource * view, const GLAY_Box * root, GLAY_Error * error) {
  for (const GLAY_Box * b = root; b;) {
    const GLAY_PositionState * st = glay__box_position_state(b);
    GLAY_Result r;
    if (memory_stale(view, b) && (r = glay__box_set_anchor_memory(b, NULL, 0, true, error)) != GLAY_OK) {
      return r;
    }
    if (glay_unit_cmp(st->shift_x, glay_unit_zero()) || glay_unit_cmp(st->shift_y, glay_unit_zero())) {
      glay__box_shift_option(b, glay_unit_zero(), glay_unit_zero());
    }
    const GLAY_Box * next = glay_box_first_child(b);
    while (!next && b != root) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
  return GLAY_OK;
}

/* What a scroll of `offset` toward side `end` moves content by. */
static void content_moves(GMARK_CSS_Side end, GLAY_Unit offset, GLAY_Unit * x, GLAY_Unit * y, bool * clamped) {
  GLAY_Unit d = end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_BOTTOM ? glay_unit_sub(glay_unit_zero(), offset, clamped)
                                                                              : offset;
  *(end == GMARK_CSS_SIDE_RIGHT || end == GMARK_CSS_SIDE_LEFT ? x : y) = d;
}

/* The entry of fragment `f`, a sticky box's below `all[index]`, that this scroll container has not shifted yet. A fragment is there more
   than once in a table header or footer that is repeated, and has a shift for each place. */
static size_t sticky_place(const Moved * all, const At * fragments, size_t count, size_t index, const GLAY_Fragment * f) {
  size_t k = at_of(fragments, count, f, index), next;
  bool lone = true;
  for (; k != SIZE_MAX; k = next, lone = false) {
    size_t up = k;
    next = at_of(fragments, count, f, k + 1);
    if (lone && next == SIZE_MAX) {
      break;
    }
    if (all[k].shifted == index + 1) {
      continue;
    }
    while (up > index) {
      up = all[up].parent; /* (which is before it) */
    }
    if (up == index) {
      break;
    }
  }
  return k;
}

/* How the view source has scroll container `m->f` (the initial containing block's when `top`) scrolled: what that moves
   its content by, in `m`, and its sticky descendants' shifts, into `all`. */
static GLAY_Result scrolled_by(const GLAY_Allocator * a, const GLAY_ViewSource * view, Moved * all, const At * fragments,
    size_t count, size_t index, GLAY_Error * error) {
  Moved * m = &all[index];
  const GLAY_Fragment * f = m->f;
  const GLAY_Box * b = glay_fragment_box(f);
  const void * node = b ? glay_box_node(b) : NULL;
  GLAY_ScrollState at;
  GLAY_StickyShift * shifts;
  GLAY_Result r;
  size_t n = 0;
  bool clamped = false;
  /* The top fragment is the initial containing block's, scrolled as the root element says. */
  if (!index && b && glay_box_first_child(b)) {
    node = glay_box_node(glay_box_first_child(b));
  }
  view_state(view, node, b && glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT
          : GLAY_PSEUDO_NONE,
      &at);
  if (glay_fragment_scroll_position(f, &at, &at)) {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
    content_moves(gmark_css_flow_inline_side(flow, true), at.inline_offset, &m->scroll_x, &m->scroll_y, &clamped);
    content_moves(gmark_css_flow_block_side(flow, true), at.block_offset, &m->scroll_x, &m->scroll_y, &clamped);
  }
  if ((r = glay_fragment_sticky_shifts(f, &at, NULL, 0, &n, error)) != GLAY_OK || !n) {
    return r;
  }
  shifts = (GLAY_StickyShift *)a->calloc_fn(a->ctx, n, sizeof *shifts);
  if (!shifts) {
    return oom(error);
  }
  if ((r = glay_fragment_sticky_shifts(f, &at, shifts, n, &n, error)) == GLAY_OK) {
    for (size_t i = 0; i < n; i++) {
      size_t k = sticky_place(all, fragments, count, index, shifts[i].fragment);
      if (k != SIZE_MAX) {
        all[k].shifted = index + 1;
        all[k].sticky_x = glay_unit_add(all[k].sticky_x, shifts[i].x, &clamped);
        all[k].sticky_y = glay_unit_add(all[k].sticky_y, shifts[i].y, &clamped);
      }
    }
  }
  a->free_fn(a->ctx, shifts);
  return r;
}

/* How far what a fragment's parent holds has moved. */
static void base_of(const Moved * all, size_t i, GLAY_Unit * x, GLAY_Unit * y, bool * clamped) {
  *x = *y = glay_unit_zero();
  if (i && !all[i].fixed) {
    const Moved * p = &all[all[i].parent];
    *x = glay_unit_add(p->x, p->scroll_x, clamped);
    *y = glay_unit_add(p->y, p->scroll_y, clamped);
  }
}

/* Move every fragment: parents come before their children, and an anchor's movement is what the pass before found, so
   passes go on until one changes nothing (each settles one more box anchored to an anchored one). */
static void move_all(Moved * all, size_t count, const At * boxes, size_t passes) {
  bool changed = true, clamped = false;
  for (size_t pass = 0; changed && pass <= passes; pass++) {
    changed = false;
    for (size_t i = 0; i < count; i++) {
      const GLAY_Box * b = glay_fragment_box(all[i].f);
      const GLAY_AnchorUses * u = b ? glay__box_anchor_uses(b) : NULL;
      GLAY_Unit bx, by, x, y;
      size_t anchor;
      base_of(all, i, &bx, &by, &clamped);
      x = glay_unit_add(bx, all[i].sticky_x, &clamped);
      y = glay_unit_add(by, all[i].sticky_y, &clamped);
      if (u && u->standard && (anchor = at_of(boxes, count, u->standard, 0)) != SIZE_MAX) {
        if (u->compensates_x) {
          x = glay_unit_add(glay_unit_add(x, glay_unit_sub(all[anchor].x, bx, &clamped), &clamped), u->x, &clamped);
        }
        if (u->compensates_y) {
          y = glay_unit_add(glay_unit_add(y, glay_unit_sub(all[anchor].y, by, &clamped), &clamped), u->y, &clamped);
        }
      }
      changed = changed || glay_unit_cmp(x, all[i].x) || glay_unit_cmp(y, all[i].y);
      all[i].x = x;
      all[i].y = y;
    }
  }
}

static int by_fragment(const void * a, const void * b) {
  uintptr_t p = (uintptr_t)((const Entry *)a)->f, q = (uintptr_t)((const Entry *)b)->f;
  return (p > q) - (p < q);
}

/* The entry of fragment `f` in `ix`, sorted by fragment; NULL: it has none. */
static const Entry * entry_of(const GLAY_AnchorIndex * ix, const GLAY_Fragment * f) {
  Entry key;
  memset(&key, 0, sizeof key);
  key.f = f;
  return (const Entry *)bsearch(&key, ix->entries, ix->count, sizeof *ix->entries, by_fragment);
}

/* Whether fragment `a`'s scrolling or clipping leaves nothing of the rectangle `r` (px, where it is drawn). */
static bool clips_away(const Moved * all, size_t a, const GLAY_AnchorIndex * ix, const double r[4]) {
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(all[a].f);
  const Entry * e;
  const GMARK_CSS_Flow * flow;
  GLAY_LogicalSize size;
  GLAY_PhysicalRect port;
  GLAY_Unit width, height;
  bool clamped = false, horizontal, clip_x, clip_y;
  double x0, y0, x1, y1;
  if (!sc || !(e = entry_of(ix, all[a].f))) {
    return false;
  }
  flow = glay_fragment_flow(all[a].f);
  horizontal = glay_flow_inline_is_horizontal(flow);
  clip_x = sc->scroll_container || (horizontal ? sc->inline_axis : sc->block_axis) == GLAY_OVERFLOW_CLIP;
  clip_y = sc->scroll_container || (horizontal ? sc->block_axis : sc->inline_axis) == GLAY_OVERFLOW_CLIP;
  size = glay_fragment_size_in(all[a].f, flow);
  width = horizontal ? size.inline_size : size.block_size;
  height = horizontal ? size.block_size : size.inline_size;
  if ((!clip_x && !clip_y) || glay_logical_to_physical(flow, width, height, &sc->scrollport, &port, &clamped) != GLAY_OK) {
    return false;
  }
  x0 = e->x0 + glay_unit_to_px(all[a].x) + glay_unit_to_px(port.x);
  y0 = e->y0 + glay_unit_to_px(all[a].y) + glay_unit_to_px(port.y);
  x1 = x0 + glay_unit_to_px(port.width);
  y1 = y0 + glay_unit_to_px(port.height);
  /* A rectangle of no area is clipped only where it is outside; another needs area inside. */
  if (r[2] > r[0] && r[3] > r[1]) {
    return (clip_x && (r[2] <= x0 || r[0] >= x1)) || (clip_y && (r[3] <= y0 || r[1] >= y1));
  }
  return (clip_x && (r[2] < x0 || r[0] > x1)) || (clip_y && (r[3] < y0 || r[1] > y1));
}

/* Whether `position-visibility` of `style` has the keyword `word`; with no declaration it is `anchor-visible`. */
bool glay__position_visibility_has(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const char * word) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->position_visibility) : NULL;
  if (!v) {
    return !strcmp(word, "anchor-visible");
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    return glay__is_keyword(v, word);
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (glay__is_keyword(&v->children[i], word)) {
      return true;
    }
  }
  return false;
}

/* CSS Anchor Positioning 1, 'position-visibility: anchor-visible': hide each box whose default anchor box is invisible,
   or wholly clipped by boxes between it and the positioned box's containing block. */
static GLAY_Result judge_anchors(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_Fragment * root,
    const Moved * all, size_t count, const At * boxes, uint64_t max_restarts, GLAY_Error * error) {
  GLAY_AnchorIndex ix;
  GLAY_LogicalSize size;
  const GMARK_CSS_Flow * flow = glay_fragment_flow(root);
  Walk in;
  GLAY_Result r;
  bool horizontal = glay_flow_inline_is_horizontal(flow), changed = true;
  memset(&ix, 0, sizeof ix);
  ix.allocator = a;
  memset(&in, 0, sizeof in);
  in.m[0] = in.m[5] = in.m[10] = in.m[15] = 1.0;
  size = glay_fragment_size_in(root, flow);
  if ((r = walk(&ix, root, 0.0, 0.0, glay_unit_to_px(horizontal ? size.inline_size : size.block_size),
           glay_unit_to_px(horizontal ? size.block_size : size.inline_size), &in, error)) != GLAY_OK) {
    goto done;
  }
  if (ix.count) {
    qsort(ix.entries, ix.count, sizeof *ix.entries, by_fragment);
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_Box * b = glay_fragment_box(all[i].f);
    if (b && glay__box_anchor_uses(b)) {
      glay__box_position_state(b)->clipped = false;
    }
  }
  /* A hidden box's boxes are invisible anchors: pass until nothing more is hidden. Each pass after the first is for a box
     that anchors to one a pass before hid, further on in this order, and counts against `max_restarts`. */
  for (uint64_t pass = 0; changed; pass++) {
    if (pass > max_restarts) {
      glay__error_set(error, GLAY_ERR_LIMIT, "Hiding the boxes anchored to hidden boxes did not finish within the restart limit",
          "max_restarts");
      r = GLAY_ERR_LIMIT;
      goto done;
    }
    changed = false;
    for (size_t i = 0; i < count; i++) {
      const GLAY_Box * b = glay_fragment_box(all[i].f);
      const GLAY_AnchorUses * u = b ? glay__box_anchor_uses(b) : NULL;
      GLAY_PositionState * st;
      const GMARK_CSS_Value * seen;
      bool gone;
      if (!u || !u->standard || glay__box_position_state(b)->clipped ||
          !glay__position_visibility_has(props, (const GMARK_CSS_Computed_Style *)glay_box_style(b), "anchor-visible")) {
        continue;
      }
      st = glay__box_position_state(b);
      seen = gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(u->standard), props->visibility);
      gone = glay_box_force_hidden(u->standard) || (seen && !glay__is_keyword(seen, "visible"));
      if (!gone) {
        /* Clipped: no fragment of the anchor box shows through the boxes between it and the containing block. */
        size_t fragments = 0, away = 0;
        for (size_t k = 0, at; (at = at_of(boxes, count, u->standard, k)) != SIZE_MAX; k++) {
          const Entry * e = entry_of(&ix, all[at].f);
          double rect[4];
          if (!e) {
            continue;
          }
          fragments++;
          rect[0] = e->x0 + glay_unit_to_px(all[at].x);
          rect[1] = e->y0 + glay_unit_to_px(all[at].y);
          rect[2] = e->x1 + glay_unit_to_px(all[at].x);
          rect[3] = e->y1 + glay_unit_to_px(all[at].y);
          for (size_t up = all[at].parent; up; up = all[up].parent) {
            size_t q = all[i].parent;
            while (q != up && q) {
              q = all[q].parent;
            }
            if (q == up) {
              break; /* the containing block's fragment, or one round it */
            }
            if (clips_away(all, up, &ix, rect)) {
              away++;
              break;
            }
          }
        }
        gone = fragments && away == fragments;
      }
      if (gone) {
        st->clipped = true;
        changed = true;
      }
    }
  }
done:
  a->free_fn(a->ctx, ix.entries);
  a->free_fn(a->ctx, ix.stack);
  return r;
}

static GLAY_Result report_use(const GLAY_Allocator * a, GLAY_AnchorScrolls * out, const GLAY_Box * box,
    const GLAY_AnchorUse * use, GLAY_Error * error) {
  GLAY_RememberedScroll * e, * items;
  if (!glay_box_node(box) || !glay_box_node(use->anchor)) {
    return GLAY_OK;
  }
  items = (GLAY_RememberedScroll *)room(a, out->items, &out->capacity, out->count, sizeof *items);
  if (!items) {
    return oom(error);
  }
  out->items = items;
  e = &items[out->count++];
  e->element = glay_box_node(box);
  e->pseudo = (int)glay_box_pseudo(box);
  e->anchor = glay_box_node(use->anchor);
  e->anchor_pseudo = (int)glay_box_pseudo(use->anchor);
  e->x = use->x;
  e->y = use->y;
  return GLAY_OK;
}

GLAY_Result glay__anchor_reconcile(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_ViewSource * view,
    const GLAY_Fragment * root,
    bool apply, bool * changed, GLAY_AnchorScrolls * report, uint64_t max_restarts, GLAY_Error * error) {
  Moved * all = NULL, * grown;
  At * fragments = NULL, * boxes = NULL;
  GLAY_AnchorMemory * memory = NULL;
  size_t count = 0, capacity = 0, anchored = 0, memory_capacity = 0;
  GLAY_Result r = GLAY_OK;
  bool clamped = false;
  *changed = false;
  /* The fragments in preorder, the list serving as the queue of those whose children are still to be read. */
  grown = (Moved *)room(a, NULL, &capacity, 0, sizeof *all);
  if (!grown) {
    return oom(error);
  }
  all = grown;
  memset(&all[0], 0, sizeof all[0]);
  all[0].f = root;
  count = 1;
  for (size_t i = 0; i < count; i++) {
    for (size_t k = 0; k < glay_fragment_child_count(all[i].f); k++) {
      grown = (Moved *)room(a, all, &capacity, count, sizeof *all);
      if (!grown) {
        r = oom(error);
        goto done;
      }
      all = grown;
      memset(&all[count], 0, sizeof all[count]);
      all[count].f = glay_fragment_child(all[i].f, k);
      all[count].parent = i;
      all[count].fixed = glay_fragment_child_fixed(all[i].f, k);
      count++;
    }
  }
  fragments = (At *)a->malloc_fn(a->ctx, count * sizeof *fragments);
  boxes = (At *)a->malloc_fn(a->ctx, count * sizeof *boxes);
  if (!fragments || !boxes) {
    r = oom(error);
    goto done;
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_Box * b = glay_fragment_box(all[i].f);
    fragments[i].key = all[i].f;
    fragments[i].index = i;
    boxes[i].key = b;
    boxes[i].index = i;
    anchored += (size_t)(b && glay__box_anchor_uses(b));
  }
  if (!anchored) {
    goto done;
  }
  if (count > 1) {
    qsort(fragments, count, sizeof *fragments, by_key);
  }
  if (count > 1) {
    qsort(boxes, count, sizeof *boxes, by_key);
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(all[i].f);
    if (sc && sc->scroll_container && (r = scrolled_by(a, view, all, fragments, count, i, error)) != GLAY_OK) {
      goto done;
    }
  }
  move_all(all, count, boxes, anchored);
  for (size_t i = 0; i < count; i++) {
    const GLAY_Box * b = glay_fragment_box(all[i].f);
    const GLAY_AnchorUses * u = b ? glay__box_anchor_uses(b) : NULL;
    GLAY_Unit bx, by;
    bool differs = false;
    if (!u) {
      continue;
    }
    base_of(all, i, &bx, &by, &clamped);
    for (size_t k = 0; k < u->count; k++) {
      size_t anchor = at_of(boxes, count, u->use[k].anchor, 0);
      GLAY_Unit x = glay_unit_zero(), y = glay_unit_zero();
      GLAY_AnchorMemory * list;
      /* A newly chosen option recalculates the offsets (CSS Anchor Positioning 1, "anchor recalculation point"). */
      if ((glay__box_position_state(b)->recalculated || !view_anchor_scroll(view, b, u->use[k].anchor, &x, &y)) &&
          anchor != SIZE_MAX) {
        x = glay_unit_sub(bx, all[anchor].x, &clamped);
        y = glay_unit_sub(by, all[anchor].y, &clamped);
      }
      differs = differs || glay_unit_cmp(x, u->use[k].x) || glay_unit_cmp(y, u->use[k].y);
      list = (GLAY_AnchorMemory *)room(a, memory, &memory_capacity, k, sizeof *memory);
      if (!list) {
        r = oom(error);
        goto done;
      }
      memory = list;
      memset(&memory[k], 0, sizeof memory[k]);
      memory[k].node = glay_box_node(u->use[k].anchor);
      memory[k].pseudo = (int)glay_box_pseudo(u->use[k].anchor);
      memory[k].x = x;
      memory[k].y = y;
      if (report && (r = report_use(a, report, b, &u->use[k], error)) != GLAY_OK) {
        goto done;
      }
    }
    {
      /* The default scroll shift the box's option is judged with: how far its default anchor box has scrolled since the
         offset it was placed with. */
      GLAY_PositionState * st = glay__box_position_state(b);
      GLAY_Unit sx = glay_unit_zero(), sy = glay_unit_zero();
      size_t anchor = u->standard ? at_of(boxes, count, u->standard, 0) : SIZE_MAX;
      if (st->has_options && anchor != SIZE_MAX) {
        if (u->compensates_x) {
          sx = glay_unit_sub(u->x, glay_unit_sub(bx, all[anchor].x, &clamped), &clamped);
        }
        if (u->compensates_y) {
          sy = glay_unit_sub(u->y, glay_unit_sub(by, all[anchor].y, &clamped), &clamped);
        }
      }
      if (st->has_options && (glay_unit_cmp(sx, st->shift_x) || glay_unit_cmp(sy, st->shift_y))) {
        *changed = true;
        if (apply) {
          glay__box_shift_option(b, sx, sy);
        }
      }
    }
    *changed = *changed || differs;
    /* Kept whether or not it differs: it is what the box is placed with, which the next layout compares with what the
       caller keeps then. */
    if (apply && (r = glay__box_set_anchor_memory(b, memory, u->count, differs, error)) != GLAY_OK) {
      goto done;
    }
  }
  r = judge_anchors(a, props, root, all, count, boxes, max_restarts, error);
done:
  a->free_fn(a->ctx, memory);
  a->free_fn(a->ctx, boxes);
  a->free_fn(a->ctx, fragments);
  a->free_fn(a->ctx, all);
  return r;
}
