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
 * The border boxes of every element of a layout result (element_rects.h). One walk of the fragment tree, on an explicit stack: each
 * fragment's place in the root is its parent's plus its own, less what sticky and anchor positioning move it by, mapped through the
 * transforms above it.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"
#include <ghoti.io/layout/element_rects.h>
#include <ghoti.io/layout/paint.h>
#include <ghoti.io/math/math.h>
#include <stdlib.h>
#include <string.h>

/* A block that splits deeply nested inline boxes is a rectangle of each, so their number is a product. */
#define MOST_RECTS ((size_t)1 << 22)

typedef struct Entry {
  GLAY_ElementRect rect;
  size_t order; /* in the walk: what sorting by element keeps */
} Entry;

struct GLAY_ElementRects {
  const GLAY_Allocator * allocator;
  GLAY_ElementRect * items; /* sorted by element */
  size_t count;
};

/* A 4x4 matrix, column-major as GLAY_FragmentTransform is. */
typedef struct Matrix {
  double m[16];
} Matrix;

typedef struct Shift {
  const GLAY_Fragment * fragment;
  int64_t x, y;
} Shift;

typedef struct Shifts {
  Shift * items;
  size_t count, capacity;
} Shifts;

typedef struct Frame {
  const GLAY_Fragment * f;
  const void * node; /* of the nearest fragment at or above f whose box has one */
  int64_t x, y;      /* f's place in the root, in 1/64 px */
  size_t matrix;     /* under a transform: 1 + the index in `matrices` of the map from f's coordinates (px) to the root's; else 0 */
  bool repeated, undrawn;
  /* For f's own rectangles, added when f is taken off the stack and so before what is in it: */
  const GLAY_Fragment * parent; /* NULL where f has none */
  const void * above;           /* the nearest node above f */
  int64_t at[4];
} Frame;

typedef struct Walk {
  const GLAY_Allocator * a;
  const GLAY_StyledTree * tree;
  Entry * entries;
  size_t count, capacity;
  Frame * stack;
  size_t depth, stack_capacity;
  Matrix * matrices;
  size_t matrix_count, matrix_capacity;
  Shifts sticky, anchored;
} Walk;

/* Room for one more in the array `*(T **)items`, which is left as it was where there is none. */
static bool grow(Walk * w, void * items, size_t count, size_t * capacity, size_t size) {
  if (count < *capacity) {
    return true;
  }
  const size_t more = *capacity ? *capacity * 2 : 64;
  if (more > SIZE_MAX / size) {
    return false;
  }
  void * p;
  memcpy(&p, items, sizeof p);
  p = w->a->realloc_fn(w->a->ctx, p, more * size);
  if (!p) {
    return false;
  }
  memcpy(items, &p, sizeof p);
  *capacity = more;
  return true;
}

#define GROW(w, items, count, capacity) grow((w), &(items), (count), &(capacity), sizeof *(items))

static Matrix identity(void) {
  Matrix o;
  memset(&o, 0, sizeof o);
  o.m[0] = o.m[5] = o.m[10] = o.m[15] = 1.0;
  return o;
}

static Matrix multiply(const Matrix * a, const double b[16]) {
  Matrix o;
  for (int c = 0; c < 4; c++) {
    for (int r = 0; r < 4; r++) {
      double s = 0;
      for (int k = 0; k < 4; k++) {
        s += a->m[k * 4 + r] * b[c * 4 + k];
      }
      o.m[c * 4 + r] = s;
    }
  }
  return o;
}

/* CSS Transforms 2, 6: a flat element's accumulated matrix, as its children take it: its z row and column dropped. */
static Matrix flatten(Matrix a) {
  a.m[2] = a.m[6] = a.m[14] = 0;
  a.m[8] = a.m[9] = a.m[11] = 0;
  a.m[10] = 1;
  return a;
}

static int32_t held(int64_t raw) {
  return raw > INT32_MAX ? INT32_MAX : raw < INT32_MIN ? INT32_MIN : (int32_t)raw;
}

static GLAY_Unit unit(int64_t raw) {
  bool clamped = false;
  return glay_unit_from_raw(held(raw), &clamped);
}

/* A coordinate in px to 1/64 px, outward: `up` for an end. */
static int64_t outward(double px, bool up) {
  double raw = gmath_round(px * 1048576.0) / 1048576.0 * GLAY_UNIT_PER_PX;
  raw = up ? gmath_ceil(raw) : gmath_floor(raw);
  return !(raw > -2147483648.0) ? INT32_MIN : !(raw < 2147483647.0) ? INT32_MAX : (int64_t)raw;
}

/* The rectangle round the box `width` by `height` at `x`, `y` (1/64 px) in what `m` maps; false where a corner is not in front of the
   viewer. */
static bool map_box(const Matrix * m, int64_t left, int64_t top, int64_t width, int64_t height, int64_t out[4]) {
  const double xs[2] = {(double)left * GLAY_UNIT_LEAST_PX, (double)(left + width) * GLAY_UNIT_LEAST_PX};
  const double ys[2] = {(double)top * GLAY_UNIT_LEAST_PX, (double)(top + height) * GLAY_UNIT_LEAST_PX};
  double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  for (int i = 0; i < 4; i++) {
    const double x = xs[i & 1], y = ys[i >> 1];
    const double pw = m->m[3] * x + m->m[7] * y + m->m[15];
    if (!(pw > 0)) {
      return false;
    }
    const double px = (m->m[0] * x + m->m[4] * y + m->m[12]) / pw;
    const double py = (m->m[1] * x + m->m[5] * y + m->m[13]) / pw;
    x0 = i == 0 || px < x0 ? px : x0;
    y0 = i == 0 || py < y0 ? py : y0;
    x1 = i == 0 || px > x1 ? px : x1;
    y1 = i == 0 || py > y1 ? py : y1;
  }
  out[0] = outward(x0, false);
  out[1] = outward(y0, false);
  out[2] = outward(x1, true) - out[0];
  out[3] = outward(y1, true) - out[1];
  return true;
}

/* Adds the sticky shifts the scroll container `f` resolves at its initial position, or with no `f` those of the page. */
static GLAY_Result add_shifts(Walk * w, const GLAY_Fragment * f, const GLAY_LayoutResult * page, GLAY_Error * error) {
  size_t count = 0;
  GLAY_Result r = f ? glay_fragment_sticky_shifts(f, NULL, NULL, 0, &count, error) : glay_page_sticky_shifts(page, NULL, 0, &count, error);
  if (r != GLAY_OK || !count) {
    return r;
  }
  GLAY_StickyShift * s = count > SIZE_MAX / sizeof *s ? NULL : w->a->malloc_fn(w->a->ctx, count * sizeof *s);
  if (!s) {
    return GLAY_ERR_OOM;
  }
  r = f ? glay_fragment_sticky_shifts(f, NULL, s, count, &count, error) : glay_page_sticky_shifts(page, s, count, &count, error);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    if (!GROW(w, w->sticky.items, w->sticky.count, w->sticky.capacity)) {
      r = GLAY_ERR_OOM;
      break;
    }
    w->sticky.items[w->sticky.count++] = (Shift){s[i].fragment, glay_unit_to_raw(s[i].x), glay_unit_to_raw(s[i].y)};
  }
  w->a->free_fn(w->a->ctx, s);
  return r;
}

static int by_fragment(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)((const Shift *)a)->fragment, y = (uintptr_t)((const Shift *)b)->fragment;
  return x < y ? -1 : x > y;
}

/* The sum of the shifts of `f` in `s`, which is sorted by fragment. */
static Shift shift_of(const Shifts * s, const GLAY_Fragment * f) {
  Shift sum = {f, 0, 0};
  size_t low = 0, high = s->count;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if ((uintptr_t)s->items[mid].fragment < (uintptr_t)f) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  for (; low < s->count && s->items[low].fragment == f; low++) {
    sum.x += s->items[low].x;
    sum.y += s->items[low].y;
  }
  return sum;
}

/* How far sticky positioning and anchors move what is drawn through each node of a paint list, with nothing scrolled. A node follows its
   parent and its anchor's node, so one pass in the list's order finds them, unless an anchor's comes later, which takes another. */
static GLAY_Result anchor_shifts(Walk * w, const GLAY_Context * context, const GLAY_LayoutResult * result, GLAY_Error * error) {
  GLAY_PaintList * list = NULL;
  GLAY_Result r = glay_context_paint_list(context, result, &list, error);
  if (r != GLAY_OK) {
    return r;
  }
  const size_t n = glay_paint_list_node_count(list);
  int64_t * at = n ? w->a->calloc_fn(w->a->ctx, n, 2 * sizeof *at) : NULL;
  if (n && !at) {
    r = GLAY_ERR_OOM;
  }
  bool again = r == GLAY_OK;
  /* A chain of boxes anchored to one another settles one link a pass at worst; the walk of a real one takes two. */
  for (int pass = 0; again && pass < 64; pass++) {
    again = false;
    for (size_t i = 1; i < n; i++) {
      const GLAY_PaintNode * k = glay_paint_list_node(list, i);
      int64_t x = at[2 * k->parent], y = at[2 * k->parent + 1];
      if (k->kind == GLAY_PAINT_NODE_STICKY) {
        const Shift s = shift_of(&w->sticky, k->fragment);
        x += s.x;
        y += s.y;
      }
      else if (k->kind == GLAY_PAINT_NODE_ANCHOR) {
        x += k->clip_x ? at[2 * k->anchor] - at[2 * k->parent] + glay_unit_to_raw(k->remembered_x) : 0;
        y += k->clip_y ? at[2 * k->anchor + 1] - at[2 * k->parent + 1] + glay_unit_to_raw(k->remembered_y) : 0;
      }
      again = again || x != at[2 * i] || y != at[2 * i + 1];
      at[2 * i] = x;
      at[2 * i + 1] = y;
    }
  }
  for (size_t i = 1; r == GLAY_OK && i < n; i++) {
    const GLAY_PaintNode * k = glay_paint_list_node(list, i);
    if (k->kind != GLAY_PAINT_NODE_ANCHOR) {
      continue;
    }
    if (!GROW(w, w->anchored.items, w->anchored.count, w->anchored.capacity)) {
      r = GLAY_ERR_OOM;
      break;
    }
    w->anchored.items[w->anchored.count++] = (Shift){k->fragment, at[2 * i] - at[2 * k->parent], at[2 * i + 1] - at[2 * k->parent + 1]};
  }
  if (r == GLAY_OK && w->anchored.count) {
    qsort(w->anchored.items, w->anchored.count, sizeof *w->anchored.items, by_fragment);
  }
  w->a->free_fn(w->a->ctx, at);
  glay_paint_list_destroy(list);
  return r;
}

static bool element_node(const Walk * w, const void * node) {
  return node && w->tree->kind(w->tree->user, (GLAY_Node)node) == GLAY_NODE_ELEMENT;
}

/* `later`: after the element's own, whatever the walk's order. */
static GLAY_Result add_rect(Walk * w, const void * element, const int64_t at[4], GLAY_FragmentPart part, bool undrawn, bool later) {
  if (w->count == MOST_RECTS) {
    return GLAY_ERR_LIMIT;
  }
  if (!GROW(w, w->entries, w->count, w->capacity)) {
    return GLAY_ERR_OOM;
  }
  Entry * e = &w->entries[w->count];
  e->order = w->count++ + (later ? MOST_RECTS : 0);
  e->rect = (GLAY_ElementRect){(GLAY_Node)element, unit(at[0]), unit(at[1]), unit(at[2]), unit(at[3]), part, undrawn};
  return GLAY_OK;
}

/* The rectangles fragment `k` is: its element's, and, where it is a block that split inline boxes, theirs. `parent` is the fragment it is
   in, `above` the nearest node at or above that. */
static GLAY_Result rects_of(Walk * w, const GLAY_Fragment * k, const GLAY_Fragment * parent, const void * above, const int64_t at[4],
    bool repeated, bool undrawn) {
  const GLAY_Box * b = glay_fragment_box(k);
  if (!b || glay_fragment_part(k) == GLAY_FRAGMENT_AHEAD) {
    return GLAY_OK;
  }
  const GLAY_FragmentPart part = repeated ? GLAY_FRAGMENT_REPEATED : glay_fragment_part(k);
  const void * node = glay_box_node(b);
  const GLAY_Pseudo pseudo = glay_box_pseudo(b);
  undrawn = undrawn || glay_box_force_hidden(b);
  if (pseudo == GLAY_PSEUDO_NONE && element_node(w, node) && !glay__table_wrapper(b)) {
    const GLAY_Result r = add_rect(w, node, at, part, undrawn, false);
    if (r != GLAY_OK) {
      return r;
    }
  }
  /* CSSOM View: a table's rectangles are its table box's and its caption's (Firefox's; Chromium has the wrapper's one). */
  const GLAY_Box * wrapper = glay_box_parent(b);
  if (wrapper && glay__table_wrapper(wrapper) && node && glay_box_node(wrapper) && node != glay_box_node(wrapper) &&
      pseudo == GLAY_PSEUDO_NONE && element_node(w, glay_box_node(wrapper))) {
    const GLAY_Result r = add_rect(w, glay_box_node(wrapper), at, part, undrawn, true);
    if (r != GLAY_OK) {
      return r;
    }
  }
  /* Both pinned browsers' rectangles of an inline element cover the blocks it was split around. One laid out on a line, out of flow, or by
     a box further up than its parent is none. */
  const GLAY_Box * holder = glay_fragment_box(parent);
  if (!holder || holder != glay_box_parent(b) || glay__box_out_of_flow(b)) {
    return GLAY_OK;
  }
  for (const GLAY_Box * i = glay_box_split_inline(b); i && glay_box_node(i) != above; i = glay_box_parent(i)) {
    if (glay_box_pseudo(i) == GLAY_PSEUDO_NONE && element_node(w, glay_box_node(i))) {
      const GLAY_Result r = add_rect(w, glay_box_node(i), at, part, undrawn, false);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

static int64_t nearest(double px) {
  const double raw = gmath_round(px * GLAY_UNIT_PER_PX);
  return !(raw > -2147483648.0) ? INT32_MIN : !(raw < 2147483647.0) ? INT32_MAX : (int64_t)raw;
}

/* The `br` elements of the line `fr` is. One is a forced break of no box (context.c, forced_break()), and the run its line has of it is
   its rectangle: no width along the line, and across it the content area of the box it is in, as both pinned browsers give it. */
static GLAY_Result line_breaks(Walk * w, const Frame * fr) {
  GLAY_InlineLineView line;
  if (glay_fragment_box(fr->f) || !glay__inline_line_view(fr->f, &line)) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < line.line->run_count; i++) {
    GLAY_InlineRunView run;
    size_t length = 0;
    if (!glay__inline_run_view(fr->f, i, &run) || run.kind != GLAY_INLINE_SPAN_OTHER || !run.box) {
      continue;
    }
    const char * text = glay_box_text(run.box, &length);
    if (!text || length != 1 || text[0] != '\n' || glay_box_pseudo(run.box) != GLAY_PSEUDO_NONE || !element_node(w, glay_box_node(run.box))) {
      continue;
    }
    const int64_t x = nearest(run.x + run.central + run.dx), y = nearest(run.y + run.dy), width = nearest(run.width), height = nearest(run.height);
    int64_t at[4] = {held(fr->x + x), held(fr->y + y), width, height};
    if (fr->matrix && !map_box(&w->matrices[fr->matrix - 1], x, y, width, height, at)) {
      continue;
    }
    const GLAY_Result r = add_rect(w, glay_box_node(run.box), at, fr->repeated ? GLAY_FRAGMENT_REPEATED : glay_fragment_part(fr->f),
        fr->undrawn || line.suppressed, false);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* What moves boxes from where layout placed them: the sticky shifts of the page and of each scroll container, unscrolled, and then those
   of the boxes that follow an anchor, which the paint list is the account of. */
static GLAY_Result shifts(Walk * w, const GLAY_Context * context, const GLAY_LayoutResult * result, GLAY_Error * error) {
  GLAY_Result r = add_shifts(w, NULL, result, error);
  bool anchors = false;
  if (r == GLAY_OK && !GROW(w, w->stack, 0, w->stack_capacity)) {
    r = GLAY_ERR_OOM;
  }
  if (r == GLAY_OK) {
    w->stack[w->depth++] = (Frame){glay_layout_result_fragment(result), NULL, 0, 0, 0, false, false, NULL, NULL, {0}};
  }
  while (r == GLAY_OK && w->depth) {
    const GLAY_Fragment * f = w->stack[--w->depth].f;
    const GLAY_FragmentScroll * scroll = glay_fragment_scroll(f);
    const GLAY_Box * b = glay_fragment_box(f);
    GLAY_AnchorScroll anchor;
    anchors = anchors || (b && glay_box_anchor_scroll(b, &anchor));
    if (scroll && scroll->scroll_container) {
      r = add_shifts(w, f, result, error);
    }
    for (size_t i = 0; r == GLAY_OK && i < glay_fragment_child_count(f); i++) {
      if (!GROW(w, w->stack, w->depth, w->stack_capacity)) {
        r = GLAY_ERR_OOM;
        break;
      }
      w->stack[w->depth++] = (Frame){glay_fragment_child(f, i), NULL, 0, 0, 0, false, false, NULL, NULL, {0}};
    }
  }
  if (r == GLAY_OK && w->sticky.count) {
    qsort(w->sticky.items, w->sticky.count, sizeof *w->sticky.items, by_fragment);
  }
  return r == GLAY_OK && anchors ? anchor_shifts(w, context, result, error) : r;
}

static GLAY_Result walk(Walk * w, const GLAY_Fragment * root) {
  if (!GROW(w, w->stack, 0, w->stack_capacity)) {
    return GLAY_ERR_OOM;
  }
  w->stack[w->depth++] = (Frame){root, NULL, 0, 0, 0, false, false, NULL, NULL, {0}};
  while (w->depth) {
    const Frame fr = w->stack[--w->depth];
    if (fr.parent) {
      const GLAY_Result added = rects_of(w, fr.f, fr.parent, fr.above, fr.at, fr.repeated, fr.undrawn);
      if (added != GLAY_OK) {
        return added;
      }
    }
    const GLAY_Result broken = line_breaks(w, &fr);
    if (broken != GLAY_OK) {
      return broken;
    }
    const GMARK_CSS_Flow * flow = glay_fragment_flow(fr.f);
    const GLAY_LogicalSize own = glay_fragment_size(fr.f);
    const bool horizontal = glay_flow_inline_is_horizontal(flow);
    const GLAY_Unit width = horizontal ? own.inline_size : own.block_size;
    const GLAY_Unit height = horizontal ? own.block_size : own.inline_size;
    const size_t n = glay_fragment_child_count(fr.f);
    /* Pushed last to first, so that they are walked in their order. */
    for (size_t i = n; i-- > 0;) {
      const GLAY_Fragment * k = glay_fragment_child(fr.f, i);
      GLAY_LogicalRect logical;
      GLAY_PhysicalRect r;
      bool clamped = false;
      memset(&logical, 0, sizeof logical);
      memset(&r, 0, sizeof r);
      logical.offset = glay_fragment_child_offset(fr.f, i);
      logical.size = glay_fragment_size_in(k, flow);
      const GLAY_Result mapped = glay_logical_to_physical(flow, width, height, &logical, &r, &clamped);
      if (mapped != GLAY_OK) {
        return mapped;
      }
      const Shift stuck = shift_of(&w->sticky, k), anchored = shift_of(&w->anchored, k);
      const int64_t dx = glay_unit_to_raw(r.x) + stuck.x + anchored.x, dy = glay_unit_to_raw(r.y) + stuck.y + anchored.y;
      Frame next = {k, fr.node, held(fr.x + dx), held(fr.y + dy), 0, fr.repeated || glay_fragment_part(k) == GLAY_FRAGMENT_REPEATED,
          fr.undrawn || glay_fragment_child_suppressed(fr.f, i), NULL, NULL, {0}};
      int64_t at[4] = {next.x, next.y, glay_unit_to_raw(r.width), glay_unit_to_raw(r.height)};
      bool seen = true;
      const GLAY_FragmentTransform * t = glay_fragment_transform(k);
      if (fr.matrix || t) {
        const GLAY_FragmentTransform * perspective = glay_fragment_perspective(fr.f);
        Matrix base = fr.matrix ? w->matrices[fr.matrix - 1] : identity(), place = identity();
        if (!fr.matrix) {
          base.m[12] = (double)fr.x * GLAY_UNIT_LEAST_PX;
          base.m[13] = (double)fr.y * GLAY_UNIT_LEAST_PX;
        }
        if (perspective && t) {
          base = multiply(&base, perspective->m);
        }
        place.m[12] = (double)dx * GLAY_UNIT_LEAST_PX;
        place.m[13] = (double)dy * GLAY_UNIT_LEAST_PX;
        Matrix m = multiply(&base, place.m);
        if (t) {
          m = multiply(&m, t->m);
        }
        if (!GROW(w, w->matrices, w->matrix_count, w->matrix_capacity)) {
          return GLAY_ERR_OOM;
        }
        w->matrices[w->matrix_count] = flatten(m);
        next.matrix = ++w->matrix_count;
        seen = map_box(&w->matrices[w->matrix_count - 1], 0, 0, at[2], at[3], at);
      }
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b)) {
        next.node = glay_box_node(b);
      }
      if (seen) {
        next.parent = fr.f;
        next.above = fr.node;
        memcpy(next.at, at, sizeof at);
      }
      if (!GROW(w, w->stack, w->depth, w->stack_capacity)) {
        return GLAY_ERR_OOM;
      }
      w->stack[w->depth++] = next;
    }
  }
  return GLAY_OK;
}

static int by_element(const void * a, const void * b) {
  const Entry * x = a;
  const Entry * y = b;
  const uintptr_t m = (uintptr_t)x->rect.element, n = (uintptr_t)y->rect.element;
  return m != n ? (m < n ? -1 : 1) : (x->order > y->order) - (x->order < y->order);
}

GLAY_Result glay_context_element_rects(const GLAY_Context * context, const GLAY_LayoutResult * result, const GLAY_Allocator * allocator,
    GLAY_ElementRects ** out, GLAY_Error * error) {
  if (out) {
    *out = NULL;
  }
  if (!context || !result || !out || !glay_layout_result_fragment(result)) {
    glay__error_set(error, GLAY_ERR_INVALID, "The rectangles of elements need a context, a layout of it and somewhere to go",
        !context ? "context" : !out ? "out" : "result");
    return GLAY_ERR_INVALID;
  }
  GLAY_ContextView view;
  glay__context_view(context, &view);
  Walk w;
  memset(&w, 0, sizeof w);
  w.a = allocator ? allocator : glay_allocator_default();
  w.tree = view.tree;
  GLAY_Result r = shifts(&w, context, result, error);
  if (r == GLAY_OK) {
    r = walk(&w, glay_layout_result_fragment(result));
  }
  GLAY_ElementRects * made = NULL;
  if (r == GLAY_OK) {
    made = w.a->calloc_fn(w.a->ctx, 1, sizeof *made);
    r = made ? GLAY_OK : GLAY_ERR_OOM;
  }
  if (r == GLAY_OK) {
    made->allocator = w.a;
    made->items = w.count ? w.a->malloc_fn(w.a->ctx, w.count * sizeof *made->items) : NULL;
    r = w.count && !made->items ? GLAY_ERR_OOM : GLAY_OK;
  }
  if (r == GLAY_OK) {
    if (w.count) {
      qsort(w.entries, w.count, sizeof *w.entries, by_element);
    }
    for (size_t i = 0; i < w.count; i++) {
      made->items[i] = w.entries[i].rect;
    }
    made->count = w.count;
    *out = made;
  }
  else {
    w.a->free_fn(w.a->ctx, made);
    glay__error_set(error, r, r == GLAY_ERR_LIMIT ? "More than 4194304 rectangles of elements" : "The rectangles of elements could not be made",
        NULL);
  }
  w.a->free_fn(w.a->ctx, w.entries);
  w.a->free_fn(w.a->ctx, w.stack);
  w.a->free_fn(w.a->ctx, w.matrices);
  w.a->free_fn(w.a->ctx, w.sticky.items);
  w.a->free_fn(w.a->ctx, w.anchored.items);
  return r;
}

const GLAY_ElementRect * glay_element_rects_of(const GLAY_ElementRects * rects, GLAY_Node element, size_t * count) {
  if (!count) {
    return NULL;
  }
  *count = 0;
  if (!rects) {
    return NULL;
  }
  size_t low = 0, high = rects->count;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if ((uintptr_t)rects->items[mid].element < (uintptr_t)element) {
      low = mid + 1;
    }
    else {
      high = mid;
    }
  }
  while (low + *count < rects->count && rects->items[low + *count].element == element) {
    ++*count;
  }
  return *count ? &rects->items[low] : NULL;
}

void glay_element_rects_destroy(GLAY_ElementRects * rects) {
  if (rects) {
    rects->allocator->free_fn(rects->allocator->ctx, rects->items);
    rects->allocator->free_fn(rects->allocator->ctx, rects);
  }
}
