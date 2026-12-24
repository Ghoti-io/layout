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
 * How far what is on a page goes past its page area along the pages, which are one picture cut at the page breaks (design.md section 18,
 * "What goes past its page"): for the page that is added for it, and for the pages whose paint lists show it (paint.c).
 */

#include "page_internal.h"

#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "../core/scale.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "outline.h"

#include <string.h>

/* A fragment on the page, and where its corner is, px from the page area's as laid out. */
typedef struct Placed {
  const GLAY_Fragment * f;
  double x, y;
  double ink;     /* how far the effects of the boxes around draw beside what is in them */
  size_t matrix;  /* what the transforms around do: 1 + a Reach::matrices, 0: nothing */
  bool moved;     /* by a transform or the insets of a relative box, its own or one around it */
} Placed;

typedef struct Reach {
  const GLAY_FlowProps * props;
  const GLAY_Allocator * a;
  Placed * stack;
  size_t depth, cap;
  double (*matrices)[16];
  size_t matrix_count, matrix_cap;
  bool lines, back; /* the pages follow each other downward, or else to the left */
  double whole;     /* the area's extent along them */
  GLAY_PageReach * out;
} Reach;

/* The lengths in `v`, all as if they went one way; a number is so many `one`. */
static double lengths_in(const GMARK_CSS_Value * v, double one, double zoom, int depth) {
  double sum = 0, px = 0;
  bool clamped = false;
  if (!v || depth > 8) {
    return 0;
  }
  if (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER) {
    return v->number < 0 ? -v->number * one : v->number * one;
  }
  if (glay__outline_is_number(v)) {
    return glay__outline_length(v, one, zoom, &px, &clamped, "filter", NULL) != GLAY_OK ? 0 : px < 0 ? -px : px;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    sum += lengths_in(&v->children[i], one, zoom, depth + 1);
  }
  return sum;
}

/* How far a box of `size` px may draw past its edges, no less than it does: shadows, its outline, its border image; and by `*around` what
   its filter draws of all that is in it. A blur is drawn as far out as three of its standard deviations, of which a shadow's radius is two. */
static double ink_of(const GLAY_FlowProps * p, const GMARK_CSS_Computed_Style * style, double size, double * around) {
  const double zoom = glay__used_zoom(style);
  const GMARK_CSS_Value * filter = gmark_css_computed_root(style, p->filter);
  double ink = lengths_in(gmark_css_computed_root(style, p->shadow_offset), 0, zoom, 0) +
               2 * lengths_in(gmark_css_computed_root(style, p->shadow_blur), 0, zoom, 0) +
               lengths_in(gmark_css_computed_root(style, p->shadow_spread), 0, zoom, 0) +
               2 * lengths_in(gmark_css_computed_root(style, p->text_shadow), 0, zoom, 0) +
               lengths_in(gmark_css_computed_root(style, p->border_image_outset), size, zoom, 0);
  if (glay__set_to_other_than(style, p->outline_style, "none")) {
    ink += lengths_in(gmark_css_computed_root(style, p->outline_width), 0, zoom, 0) +
           lengths_in(gmark_css_computed_root(style, p->outline_offset), 0, zoom, 0);
  }
  *around = 0;
  if (glay__set_to_other_than(style, p->filter, "none")) {
    /* (An SVG filter's region is a tenth of the box larger on each side, unless it says otherwise: "x, y: -10%".) */
    *around = 3 * lengths_in(filter, 0, zoom, 0) + size;
  }
  return ink;
}

/* Take in the rectangle, px from the area's corner. */
static void reach_rect(Reach * r, const Placed * at, double x, double y, double width, double height, double ink) {
  const double * m = at->matrix ? r->matrices[at->matrix - 1] : NULL;
  const bool area = width > 0 && height > 0;
  double low[2] = {0, 0}, high[2] = {0, 0}; /* without its ink, and with it */
  for (int k = 0; k < 2; k++) {
    const double more = k ? ink : 0;
    for (int i = 0; i < 4; i++) {
      const double px = i & 1 ? x + width + more : x - more, py = i & 2 ? y + height + more : y - more;
      double to = r->lines ? py : px;
      if (m) {
        const double w = m[3] * px + m[7] * py + m[15];
        to = w > 0 ? (r->lines ? m[1] * px + m[5] * py + m[13] : m[0] * px + m[4] * py + m[12]) / w : to;
      }
      to = r->back ? r->whole - to : to;
      low[k] = !i || to < low[k] ? to : low[k];
      high[k] = !i || to > high[k] ? to : high[k];
    }
  }
  if (area || ink > 0) {
    r->out->low = low[1] < r->out->low ? low[1] : r->out->low;
    r->out->high = high[1] > r->out->high ? high[1] : r->out->high;
  }
  if (area && at->moved && high[0] > r->out->moved) {
    r->out->moved = high[0];
  }
}

typedef struct TextReach {
  Reach * r;
  const Placed * at;
} TextReach;

static void reach_text(void * ctx, const GLAY_Box * box, double x, double y, double width, double height) {
  const TextReach * t = (const TextReach *)ctx;
  (void)box;
  reach_rect(t->r, t->at, t->at->x + x, t->at->y + y, width, height, t->at->ink);
}

static Placed * reach_push(Reach * r) {
  if (r->depth == r->cap) {
    const size_t cap = r->cap ? r->cap * 2 : 32;
    Placed * grown = cap > SIZE_MAX / sizeof *grown ? NULL : (Placed *)r->a->realloc_fn(r->a->ctx, r->stack, cap * sizeof *grown);
    if (!grown) {
      return NULL;
    }
    r->stack = grown;
    r->cap = cap;
  }
  return &r->stack[r->depth++];
}

/* What `t` of a box at (x, y) does under the transforms around `at`. */
static bool reach_transform(Reach * r, Placed * at, const GLAY_FragmentTransform * t) {
  double own[16];
  if (r->matrix_count == r->matrix_cap) {
    const size_t cap = r->matrix_cap ? r->matrix_cap * 2 : 8;
    double (*grown)[16] = cap > SIZE_MAX / sizeof *grown ? NULL : (double (*)[16])r->a->realloc_fn(r->a->ctx, r->matrices, cap * sizeof *grown);
    if (!grown) {
      return false;
    }
    r->matrices = grown;
    r->matrix_cap = cap;
  }
  glay__matrix_about(own, t->m, at->x, at->y);
  if (at->matrix) {
    glay__matrix_multiply(r->matrices[r->matrix_count], r->matrices[at->matrix - 1], own);
  }
  else {
    memcpy(r->matrices[r->matrix_count], own, sizeof own);
  }
  at->matrix = ++r->matrix_count;
  return true;
}

GLAY_Result glay__page_reach(const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_Fragment * area, GLAY_PageReach * out,
    GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(area);
  Reach r;
  Placed * p;
  bool ok = false;
  memset(&r, 0, sizeof r);
  r.props = props;
  r.a = a;
  r.out = out;
  r.lines = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  r.back = !r.lines && !glay__start_is_low(flow, 0);
  r.whole = glay_unit_to_px(glay_fragment_size(area).block_size);
  out->low = out->moved = out->before = 0;
  out->high = r.whole;
  if (!(p = reach_push(&r))) {
    goto done;
  }
  *p = (Placed){area, 0, 0, 0, 0, false};
  while (r.depth) {
    Placed at = r.stack[--r.depth];
    const GLAY_Box * box = glay_fragment_box(at.f);
    const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
    const GLAY_FragmentTransform * t = glay_fragment_transform(at.f);
    if (at.f != area) {
      const GLAY_LogicalSize s = glay_fragment_size(at.f);
      const bool wide = gmark_css_flow_axis(glay_fragment_flow(at.f), true) == GMARK_CSS_AXIS_HORIZONTAL;
      const double width = glay_unit_to_px(wide ? s.inline_size : s.block_size), height = glay_unit_to_px(wide ? s.block_size : s.inline_size);
      double around = 0, ink = 0;
      if (t) {
        at.moved = true;
        if (!reach_transform(&r, &at, t)) {
          goto done;
        }
      }
      if (style && !glay_box_anonymous(box)) {
        ink = ink_of(props, style, width > height ? width : height, &around);
      }
      at.ink += around;
      reach_rect(&r, &at, at.x, at.y, width, height, at.ink + ink);
      /* A shadow of the text is inherited, so it is of the lines in the box. */
      if (!box) {
        TextReach text = {&r, &at};
        glay__inline_text_runs(at.f, reach_text, &text);
      }
    }
    if (glay_fragment_scroll(at.f)) {
      continue; /* (it clips) */
    }
    for (size_t i = 0; i < glay_fragment_child_count(at.f); i++) {
      const GLAY_UsedEdges * used = glay__fragment_child_used(at.f, i);
      const GLAY_Fragment * f = glay_fragment_child(at.f, i);
      const GLAY_Box * child = glay_fragment_box(f);
      const GLAY_Position position = child && !glay_box_anonymous(child) ? glay__box_position(props, child) : GLAY_POSITION_STATIC;
      double x = 0, y = 0;
      if (at.f == area && position == GLAY_POSITION_FIXED) {
        continue; /* what of it is outside the area does not print (CSS Positioned Layout 3, 2.1) */
      }
      if (!(p = reach_push(&r))) {
        goto done;
      }
      glay__fragment_child_origin(at.f, i, &x, &y);
      *p = (Placed){f, at.x + x, at.y + y, at.ink, at.matrix, at.moved};
      if (used && position == GLAY_POSITION_RELATIVE) {
        const GMARK_CSS_Side low = r.lines ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_LEFT;
        p->moved = p->moved || (used->insets & (1u << low) && glay_unit_cmp(used->inset[low], glay_unit_zero()) != 0);
      }
    }
  }
  ok = true;
done:
  a->free_fn(a->ctx, r.stack);
  a->free_fn(a->ctx, r.matrices);
  return ok ? GLAY_OK : glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory looking for what goes past a page", NULL);
}
