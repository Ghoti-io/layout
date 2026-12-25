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
 * The absolute layout model (design.md §12, "Absolute positioning"; CSS Positioned Layout 3, 3 to 5): a box that
 * `position: absolute` or `fixed` takes out of flow is sized and placed in its containing block, once that block's own
 * size is known. It passes up from the box it would have been in, with its static-position rectangle, as a layout output,
 * until it reaches its containing block, which lays it out.
 *
 * The geometry is worked out in the two physical axes (0 horizontal, 1 vertical), where the containing block's writing
 * mode, the box's and its parent's each name a side.
 */

#include "../core/error_internal.h"
#include "flow_internal.h"
#include "wrap.h"
#include "grid.h"
#include "inline_internal.h"
#include "placed.h"
#include "region.h"

#include "../core/box_internal.h"
#include "../core/box_math.h"

GLAY_Result glay__oof_add(const GLAY_Allocator * a, GLAY_OofList * list, const GLAY_Oof * entry, GLAY_Error * error) {
  if (list->count == list->cap) {
    size_t cap = list->cap ? list->cap * 2 : 4;
    GLAY_Oof * items = cap > SIZE_MAX / sizeof *items ? NULL : (GLAY_Oof *)a->calloc_fn(a->ctx, cap, sizeof *items);
    if (!items) {
      if (error) {
        error->node = NULL;
        error->field = NULL;
        error->message = "Out of memory holding out-of-flow boxes";
      }
      return GLAY_ERR_OOM;
    }
    if (list->count) {
      memcpy(items, list->items, list->count * sizeof *items);
      a->free_fn(a->ctx, list->items);
    }
    list->items = items;
    list->cap = cap;
  }
  list->items[list->count] = *entry;
  (void)glay__ahead_ref(list->items[list->count++].ahead);
  return GLAY_OK;
}

void glay__oof_free(const GLAY_Allocator * a, GLAY_OofList * list) {
  for (size_t i = 0; i < list->count; i++) {
    glay__ahead_unref(list->items[i].ahead);
  }
  if (list->items) {
    a->free_fn(a->ctx, list->items);
  }
  memset(list, 0, sizeof *list);
}

static GLAY_Result internal(GLAY_Error * error, const char * message) {
  if (error) {
    error->node = NULL;
    error->field = NULL;
    error->message = message;
  }
  return GLAY_ERR_INTERNAL;
}

static int inline_axis(const GMARK_CSS_Flow * flow) {
  return glay_flow_inline_is_horizontal(flow) ? 0 : 1;
}

/* A logical rectangle of `flow`, in a container `width` by `height`, as a physical one. */
static GLAY_Result physical(const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, const GLAY_LogicalRect * r,
    GLAY_PhysicalRect * out, bool * clamped, GLAY_Error * error) {
  if (glay_logical_to_physical(flow, width, height, r, out, clamped) != GLAY_OK) {
    return internal(error, "A writing mode is outside markup's enumerations");
  }
  return GLAY_OK;
}

/* The inverse. */
GLAY_LogicalRect glay__logical_in(const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, const GLAY_PhysicalRect * r,
    bool * clamped) {
  GLAY_LogicalRect out;
  int i = inline_axis(flow);
  GLAY_Unit at[2] = {r->x, r->y}, size[2] = {r->width, r->height}, of[2] = {width, height}, start[2];
  for (int a = 0; a < 2; a++) {
    start[a] = glay__start_is_low(flow, a) ? at[a] : glay_unit_sub(glay_unit_sub(of[a], at[a], clamped), size[a], clamped);
  }
  out.offset.inline_offset = start[i];
  out.offset.block_offset = start[1 - i];
  out.size.inline_size = size[i];
  out.size.block_size = size[1 - i];
  return out;
}

/* A fragment's physical size. */
static void physical_size(const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit * width, GLAY_Unit * height) {
  GLAY_LogicalSize s = glay_fragment_size_in(f, flow);
  bool horizontal = inline_axis(flow) == 0;
  *width = horizontal ? s.inline_size : s.block_size;
  *height = horizontal ? s.block_size : s.inline_size;
}

GLAY_Result glay__oof_take(const GLAY_Allocator * a, GLAY_OofList * list, const GLAY_LayoutResult * res,
    const GMARK_CSS_Flow * flow, size_t child, bool * clamped, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  GLAY_Unit width, height;
  GLAY_Result r;
  if (!o->out_of_flow_count) {
    return GLAY_OK;
  }
  physical_size(f, flow, &width, &height);
  for (size_t i = 0; i < o->out_of_flow_count; i++) {
    const GLAY_OutOfFlow * in = &o->out_of_flow[i];
    GLAY_PhysicalRect p;
    GLAY_Oof e;
    memset(&e, 0, sizeof e);
    if ((r = physical(glay_fragment_flow(f), width, height, &in->static_rect, &p, clamped, error)) != GLAY_OK) {
      return r;
    }
    e.box = in->box;
    e.rect = glay__logical_in(flow, width, height, &p, clamped);
    e.static_flow = in->static_flow;
    memcpy(e.flex_static, in->flex_static, sizeof e.flex_static);
    memcpy(e.static_part, in->static_part, sizeof e.static_part);
    e.static_consumed = in->static_consumed;
    e.static_after = in->static_after;
    e.child = child;
    e.ahead = glay__ahead_ref(in->ahead);
    if (e.ahead && (r = glay__ahead_into(a, f, flow, &e.ahead, clamped, error)) != GLAY_OK) {
      glay__ahead_unref(e.ahead);
      return r;
    }
    r = glay__oof_add(a, list, &e, error);
    glay__ahead_unref(e.ahead);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__oof_static_rect(const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * out, bool * clamped,
    GLAY_Error * error) {
  *out = e->rect;
  if (e->child != SIZE_MAX) {
    GLAY_LogicalOffset at;
    if (e->child >= glay__fragment_builder_child_count(builder)) {
      return internal(error, "An out-of-flow box's holder lost the child it came from");
    }
    (void)glay__fragment_builder_child(builder, e->child, &at);
    out->offset.inline_offset = glay_unit_add(out->offset.inline_offset, at.inline_offset, clamped);
    out->offset.block_offset = glay_unit_add(out->offset.block_offset, at.block_offset, clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__oof_outputs(const GLAY_Allocator * a, const GLAY_OofList * list, const GLAY_FragmentBuilder * builder,
    GLAY_OutOfFlow ** out, size_t * count, bool * clamped, GLAY_Error * error) {
  GLAY_OutOfFlow * made;
  size_t n = 0, k = 0;
  GLAY_Result r;
  *out = NULL;
  *count = 0;
  for (size_t i = 0; i < list->count; i++) {
    n += !list->items[i].done;
  }
  if (!n) {
    return GLAY_OK;
  }
  made = (GLAY_OutOfFlow *)a->calloc_fn(a->ctx, n, sizeof *made);
  if (!made) {
    if (error) {
      error->node = NULL;
      error->field = NULL;
      error->message = "Out of memory propagating out-of-flow boxes";
    }
    return GLAY_ERR_OOM;
  }
  for (size_t i = 0; i < list->count; i++) {
    const GLAY_Oof * e = &list->items[i];
    if (e->done) {
      continue;
    }
    made[k].box = e->box;
    made[k].static_flow = e->static_flow;
    memcpy(made[k].flex_static, e->flex_static, sizeof made[k].flex_static);
    memcpy(made[k].static_part, e->static_part, sizeof made[k].static_part);
    made[k].static_consumed = e->static_consumed;
    made[k].static_after = e->static_after;
    if ((r = glay__oof_static_rect(e, builder, &made[k].static_rect, clamped, error)) != GLAY_OK) {
      glay__oof_outputs_free(a, made, n);
      return r;
    }
    if (e->ahead) {
      GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
      const GLAY_Unit shift = e->child == SIZE_MAX ? glay_unit_zero() : glay__fragment_builder_child_shift(builder, e->child);
      if (e->child != SIZE_MAX) {
        (void)glay__fragment_builder_child(builder, e->child, &at);
      }
      made[k].static_rect.offset.block_offset = glay_unit_sub(made[k].static_rect.offset.block_offset, shift, clamped);
      GLAY_LogicalSize size;
      const GLAY_Box * holder = glay__fragment_builder_holder(builder, &size);
      made[k].ahead = glay__ahead_ref(e->ahead);
      if ((r = glay__ahead_from(a, at, shift, holder, size, &made[k].ahead, clamped, error)) != GLAY_OK) {
        glay__oof_outputs_free(a, made, n);
        return r;
      }
    }
    k++;
  }
  *out = made;
  *count = n;
  return GLAY_OK;
}

void glay__oof_outputs_free(const GLAY_Allocator * a, GLAY_OutOfFlow * made, size_t count) {
  for (size_t i = 0; made && i < count; i++) {
    glay__ahead_unref(made[i].ahead);
  }
  a->free_fn(a->ctx, made);
}

/* Whether `v`, a `will-change` value, names one of the `count` properties of `names`. */
bool glay__will_change_names(const GMARK_CSS_Value * v, const char * const * names, size_t count) {
  size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * item = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (!item->text.data) {
      continue;
    }
    for (size_t k = 0; k < count; k++) {
      size_t at = 0;
      while (at < item->text.length && names[k][at]) {
        char c = item->text.data[at];
        if ((c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c) != names[k][at]) {
          break;
        }
        at++;
      }
      if (at == item->text.length && !names[k][at]) {
        return true;
      }
    }
  }
  return false;
}

bool glay__set_to_other_than(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const char * initial) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, id);
  return v && !glay__is_keyword(v, initial);
}

void glay__oof_contains(const GLAY_FlowProps * props, const GLAY_Box * box, bool inline_box, bool * absolute, bool * fixed) {
  /* CSS Will Change 1: naming a property some value of which would make the box a containing block makes it one. */
  static const char * const effects[] = {"filter", "backdrop-filter", "-webkit-filter"};
  static const char * const transforms[] = {"transform", "translate", "rotate", "scale", "offset-path", "offset",
      "perspective", "transform-style", "contain", "-webkit-transform", "-webkit-perspective",
      "-webkit-transform-style"};
  static const char * const position[] = {"position"};
  static const char * const backface[] = {"backface-visibility", "-webkit-backface-visibility"};
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box), * parent = NULL;
  const GMARK_CSS_Value * will;
  bool all = false;
  *absolute = *fixed = false;
  if (!style) {
    return;
  }
  for (const GLAY_Box * p = glay_box_parent(box); p && !parent; p = glay_box_parent(p)) {
    if (!glay_box_anonymous(p)) {
      parent = (const GMARK_CSS_Computed_Style *)glay_box_style(p);
    }
  }
  will = gmark_css_computed_root(style, props->will_change);
  if (parent) {
    /* Filter Effects 1 and 2: not on the document's root element. */
    all = glay__set_to_other_than(style, props->filter, "none") || glay__set_to_other_than(style, props->backdrop_filter, "none") ||
        glay__will_change_names(will, effects, sizeof effects / sizeof effects[0]);
  }
  if (!inline_box && !all) {
    GLAY_Containment c;
    /* CSS Transforms 2: a hidden back face in a 3D rendering context makes one too. */
    bool in_3d = parent && gmark_css_computed_used_preserve_3d(parent, false);
    glay__containment_read(props, style, &c);
    const GLAY_TableBoxPart part = glay__box_table(box)->part;
    if (part > GLAY_TABLE_BOX_GRID && part != GLAY_TABLE_BOX_CELL && part != GLAY_TABLE_BOX_CAPTION) {
      memset(&c, 0, sizeof c); /* no effect on a row, a column or a group of either (CSS Containment 2) */
    }
    all = glay__transform_any(props, style) || glay__set_to_other_than(style, props->perspective, "none") ||
        glay__set_to_other_than(style, props->transform_style, "flat") || c.layout || c.paint ||
        (in_3d && glay__set_to_other_than(style, props->backface_visibility, "visible")) ||
        glay__will_change_names(will, transforms, sizeof transforms / sizeof transforms[0]) ||
        (in_3d && glay__will_change_names(will, backface, sizeof backface / sizeof backface[0]));
  }
  *fixed = all;
  /* CSS Regions 1, 3.2: "Each CSS Region establishes a containing block for absolutely positioned elements". */
  *absolute = all || glay__box_css_region(box) || glay__box_position(props, box) != GLAY_POSITION_STATIC ||
      glay__will_change_names(will, position, sizeof position / sizeof position[0]);
}

/* ---- one box ---- */

/* SIDE_ANCHOR: `anchor-center`, centered on the default anchor box. */
typedef enum Side { SIDE_NORMAL, SIDE_LOW, SIDE_HIGH, SIDE_CENTER, SIDE_ANCHOR } Side;

typedef struct Align {
  Side side;
  GLAY_AlignSafety safety;
  bool stretch;
  bool baseline; /* from a baseline value */
  bool normal;   /* what `normal` is in an area */
} Align;

/* A box's geometry in its containing block, per physical axis. */
typedef struct Geometry {
  const GMARK_CSS_Computed_Style * style;
  GMARK_CSS_Flow flow;     /* the box's */
  GLAY_Position position;
  bool replaced;
  int cb_inline;           /* the containing block's inline axis */
  GMARK_CSS_Flow cb_flow;  /* and its writing mode */
  GLAY_Unit cb_low[2], cb_size[2];
  GLAY_Unit original_low[2], original_size[2]; /* the containing block before a grid area or `position-area` took a part of it */
  GLAY_Unit reach_low[2], reach_size[2]; /* and with it what can be scrolled to, for a box without `safe` or `unsafe` */
  bool area;               /* `position-area` took a part of it */
  bool anchor;             /* it has a default anchor box, */
  GLAY_Unit anchor_low[2], anchor_size[2];    /* which is here */
  bool set_low[2], set_high[2];  /* the computed insets that are not `auto` */
  GLAY_Unit imcb[2];       /* the inset-modified containing block's size, `auto` insets as 0 */
  bool negative;           /* it was negative and made zero, */
  bool lost;               /* and the box refers to a default anchor box it has not. */
  GLAY_Unit low[2], high[2];     /* the inset-modified containing block's edges */
  GLAY_Unit inset_low[2], inset_high[2]; /* the insets as they resolve, an `auto` one 0 */
  GLAY_Margin margin_low[2], margin_high[2];
  Align align[2];          /* the actual position's */
  Side statically[2];      /* where both insets are `auto`: how the box sits on its static position */
  GLAY_Unit center[2];     /* and, for SIDE_CENTER, what it is centered on */
  bool safe_static[2];     /* the static alignment is `safe`: */
  GLAY_Unit static_low[2], static_size[2]; /* the static-position rectangle it then falls back to the start of */
  bool static_start_low[2];                /* and the side that start is on */
  bool stretch[2];         /* an automatic size fills the inset-modified containing block */
} Geometry;

static GLAY_Unit margin_box_room(const Geometry * g, int a, bool * clamped) {
  return glay_unit_max_of(glay_unit_sub(g->high[a], g->low[a], clamped), glay_unit_zero());
}

/* The box's `justify-self` or `align-self` on axis `a`, as a side of the axis, read in `flow`'s terms; `auto` takes
   `items`' `justify-items` or `align-items`, `normal` where there is none. */
/* Whether `v` is a baseline value: 1 for `baseline` and `first baseline`, 2 for `last baseline`, 0 for any other. */
static int baseline_value(const GMARK_CSS_Value * v) {
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  bool last = false, baseline = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    last = last || glay__is_keyword(k, "last");
    baseline = baseline || glay__is_keyword(k, "baseline");
  }
  return !baseline ? 0 : last ? 2 : 1;
}

/* One value of a self-alignment property, read as glay__alignment_value() reads it, except that an absolutely positioned
   box's baseline values fall back to the container's `start` and `end`, not to the box's own (`self-start`, `self-end`: CSS Box
   Alignment 3, "baseline-values"), as in both pinned browsers and web-platform-tests' css-align/abspos. */
static void self_value(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * flow, const GMARK_CSS_Flow * own, bool block,
    GLAY_AlignPosition * position, Align * out, bool * automatic) {
  const int baseline = baseline_value(v);
  glay__alignment_value(v, flow, own, block, position, &out->safety, &out->stretch, automatic);
  if (baseline) {
    *position = baseline == 1 ? GLAY_ALIGN_START : GLAY_ALIGN_END;
    out->baseline = true;
  }
}

static Align alignment(const GLAY_FlowProps * props, const Geometry * g, const GMARK_CSS_Flow * flow, int justify_axis,
    const GMARK_CSS_Computed_Style * items, bool items_justify_only, int a) {
  bool block = a != inline_axis(flow), automatic = false;
  /* `justify-*` is the containing block's inline axis and `align-*` its block axis; where a grid container's child has
     its static position, the grid's. */
  bool justify = a == justify_axis;
  GLAY_AlignPosition position = GLAY_ALIGN_NORMAL;
  Align out = {SIDE_NORMAL, GLAY_ALIGN_DEFAULT, false, false, false};
  self_value(gmark_css_computed_root(g->style, justify ? props->justify_self : props->align_self), flow, &g->flow, block,
      &position, &out, &automatic);
  if (automatic && items && (justify || !items_justify_only)) {
    self_value(gmark_css_computed_root(items, justify ? props->justify_items : props->align_items), flow, &g->flow, block,
        &position, &out, &automatic);
  }
  if (position == GLAY_ALIGN_CENTER) {
    out.side = SIDE_CENTER;
  }
  else if (position != GLAY_ALIGN_NORMAL) {
    out.side = (position == GLAY_ALIGN_START) == glay__start_is_low(flow, a) ? SIDE_LOW : SIDE_HIGH;
  }
  if (g->anchor && glay__anchor_centered(g->style, justify ? props->justify_self : props->align_self)) {
    out.side = SIDE_ANCHOR;
  }
  return out;
}

/* Whether the box stays at the start of its static-position rectangle: "align-self, justify-self have no effects on MathML
   elements" (MathML Core, "CSS styling"), nor has a formula's box any for its children, whatever they are. In a flex or a
   grid container both pinned browsers align a formula all the same, and so do we (the corpus's math-static-position). */
static bool static_unaligned(const GLAY_Box * box, bool grid_child) {
  const GLAY_Box * parent = glay_box_parent(box);
  return (parent && glay__box_math(parent)) || (!grid_child && glay__box_math(box));
}

/* One inset of the box on axis `a`, its anchor functions resolved (glay__inset() where it has none). */
static GLAY_Result inset(const GLAY_OofSolve * s, GLAY_AnchorQuery * q, const Geometry * g, int a, GMARK_CSS_Side side,
    bool * set, GLAY_Unit * out, GLAY_Error * error) {
  GMARK_CSS_Property_Id id = s->props->inset[side];
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(g->style, id));
  GLAY_AnchorSlot slot;
  if (!q || !glay__value_anchored(v)) {
    return glay__inset(g->style, id, &g->cb_size[a], set, out, s->clamped, error);
  }
  slot.axis = a;
  slot.side = (int)side;
  return glay__anchor_length(q, id, v, slot, g->cb_size[a], out, set, error);
}

/* Resolve the anchor functions of the box's sizes and margins, which its own layout reads (glay__box_set_anchored()),
   gathering those of calc-size() calculations in `answers`. One that is invalid at computed-value time leaves its property
   at the initial value. */
static GLAY_Result anchored_items(const GLAY_OofSolve * s, GLAY_AnchorQuery * q, const Geometry * g, GLAY_Unit cb_inline,
    GLAY_Anchored * anchored, size_t * count, GLAY_AnchorAnswers * answers, GLAY_Error * error) {
  const GLAY_FlowProps * props = s->props;
  GMARK_CSS_Property_Id ids[GLAY_ANCHOR_SIZES + 4];
  size_t n = 0;
  GLAY_Result r;
  glay__anchor_sizes(props, ids);
  for (int m = 0; m < 4; m++) {
    ids[GLAY_ANCHOR_SIZES + m] = props->margin[m];
  }
  for (int i = 0; i < GLAY_ANCHOR_SIZES + 4; i++) {
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(g->style, ids[i])), * basis = NULL;
    bool margin = i >= GLAY_ANCHOR_SIZES, valid = true;
    /* width, height, then the minimums, then the maximums, in pairs. */
    GLAY_AnchorSlot slot = {margin ? (i - GLAY_ANCHOR_SIZES == GMARK_CSS_SIDE_LEFT || i - GLAY_ANCHOR_SIZES == GMARK_CSS_SIDE_RIGHT ? 0 : 1)
                                   : (ids[i] == props->width || ids[i] == props->min_width || ids[i] == props->max_width ? 0 : 1),
        -1};
    GLAY_Unit used = glay_unit_zero();
    if (!glay__value_anchored(v)) {
      continue;
    }
    for (size_t level = 0; gmark_css_calc_size_parts(v, &basis, NULL) && basis; level++) {
      bool resolved = false;
      if ((r = glay__anchor_calc(q, ids[i], v, level, slot, answers, &resolved, error)) != GLAY_OK) {
        return r;
      }
      valid = valid && resolved;
      v = glay__value_single(basis);
    }
    if (valid) {
      if (!glay__value_anchored(v)) {
        continue; /* only the calculations have functions: the property is as written */
      }
      if ((glay__is_function(v, "fit-content") || glay__is_function(v, "stretch")) && v->child_count == 1) {
        v = &v->children[0];
      }
      if ((r = glay__anchor_length(q, ids[i], v, slot, margin ? cb_inline : g->cb_size[slot.axis], &used, &valid, error)) !=
          GLAY_OK) {
        return r;
      }
    }
    anchored->items[n].property = ids[i];
    anchored->items[n].state = valid ? GLAY_ANCHORED_PX
        : ids[i] == props->max_width || ids[i] == props->max_height ? GLAY_ANCHORED_NONE : GLAY_ANCHORED_AUTO;
    if (valid) {
      anchored->items[n].value.kind = GMARK_CSS_VAL_DIMENSION;
      anchored->items[n].value.unit = GMARK_CSS_UNIT_PX;
      anchored->items[n].value.number = glay_unit_to_px(used) / q->zoom;
    }
    n++;
  }
  *count = n;
  return GLAY_OK;
}

static GLAY_Result anchored_values(const GLAY_OofSolve * s, GLAY_AnchorQuery * q, const Geometry * g,
    GLAY_Unit cb_inline, GLAY_Error * error) {
  const GLAY_Allocator * a = s->allocator;
  GLAY_AnchorAnswers answers = {NULL, 0, 0};
  GLAY_Anchored anchored, * kept = NULL;
  size_t n = 0, size = 0;
  GLAY_Result r;
  memset(&anchored, 0, sizeof anchored);
  r = anchored_items(s, q, g, cb_inline, &anchored, &n, &answers, error);
  if (r == GLAY_OK && (n || answers.count)) {
    size = sizeof anchored + answers.count * sizeof *answers.items;
    if ((kept = (GLAY_Anchored *)a->malloc_fn(a->ctx, size)) == NULL) {
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory keeping a box's anchored values", NULL);
      r = GLAY_ERR_OOM;
    }
    else {
      memset(kept, 0, size);
      memcpy(kept, &anchored, sizeof anchored);
      kept->answer_count = answers.count;
      if (answers.count) {
        memcpy(kept + 1, answers.items, answers.count * sizeof *answers.items);
      }
    }
  }
  if (r == GLAY_OK) {
    r = glay__box_set_anchored(q->box, kept, size, error);
  }
  a->free_fn(a->ctx, kept);
  a->free_fn(a->ctx, answers.items);
  return r;
}

/* The scrollable containing block the document establishes: "the union of the initial containing block and the margin
   box of the root element's generated box" (css-position-4, "Scrollable Containing Block"). The root's fragment is the
   first of the viewport's. */
static GLAY_Result document_extent(const GLAY_OofSolve * s, const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * out,
    GLAY_Error * error) {
  GLAY_LogicalRect r;
  const GLAY_Fragment * root;
  const GLAY_Box * box;
  GLAY_Margin m[4];
  GLAY_Result status;
  *out = s->cb;
  if (!glay__fragment_builder_child_count(builder)) {
    return GLAY_OK;
  }
  root = glay__fragment_builder_child(builder, 0, &r.offset);
  box = glay_fragment_box(root);
  if (!box || !glay_box_style(box)) {
    return GLAY_OK;
  }
  r.size = glay_fragment_size_in(root, &s->flow);
  if ((status = glay__box_read_margins(s->props, box, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &s->flow,
           s->cb.size.inline_size, &m[0], &m[1], &m[2], &m[3], s->clamped, error)) != GLAY_OK) {
    return status;
  }
  r.offset.inline_offset = glay_unit_sub(r.offset.inline_offset, m[0].value, s->clamped);
  r.offset.block_offset = glay_unit_sub(r.offset.block_offset, m[2].value, s->clamped);
  r.size.inline_size = glay_unit_add(glay_unit_add(r.size.inline_size, m[0].value, s->clamped), m[1].value, s->clamped);
  r.size.block_size = glay_unit_add(glay_unit_add(r.size.block_size, m[2].value, s->clamped), m[3].value, s->clamped);
  glay__logical_rect_union(out, &r, s->clamped);
  return GLAY_OK;
}

/* CSS Anchor Positioning 1, "Area-specific Default Alignment": what `normal` is in `area` on axis `a`, toward the anchor
   box; with just one inset `auto`, unsafely toward the other. */
static void area_alignment(const GLAY_PositionArea * area, int a, bool set_low, bool set_high, Align * out) {
  if (set_low != set_high) {
    out->side = set_low ? SIDE_LOW : SIDE_HIGH;
    out->safety = GLAY_ALIGN_UNSAFE;
  }
  else if (area->first[a] == 1 && area->last[a] == 1) {
    out->side = SIDE_CENTER;
  }
  else if (area->first[a] == 0 && area->last[a] == 2) {
    out->side = SIDE_ANCHOR;
  }
  else {
    out->side = area->first[a] == 0 ? SIDE_HIGH : SIDE_LOW;
  }
  out->normal = true;
}

static void zero_auto(GLAY_Margin * margin) {
  if (margin->is_auto) {
    margin->is_auto = false;
    margin->value = glay_unit_zero();
  }
}

/* The containing block of `e`, in the holder. That of a box in a rendered legend is the whole padding box of its fieldset (CSS Positioned Layout 3,
   2.1): only what is in the content box is below the legend. */
static GLAY_LogicalRect containing(const GLAY_OofSolve * s, const GLAY_Oof * e) {
  GLAY_LogicalRect cb = e->inline_cb ? e->cb : s->cb;
  if (e->of_legend && !e->inline_cb) {
    const GLAY_Unit up = glay_unit_add(e->legend_room, s->round.block_start, s->clamped);
    cb.offset.inline_offset = glay_unit_sub(cb.offset.inline_offset, s->round.inline_start, s->clamped);
    cb.offset.block_offset = glay_unit_sub(cb.offset.block_offset, up, s->clamped);
    cb.size.inline_size = glay_unit_add(cb.size.inline_size, glay_unit_add(s->round.inline_start, s->round.inline_end, s->clamped), s->clamped);
    cb.size.block_size = glay_unit_add(cb.size.block_size, glay_unit_add(up, s->round.block_end, s->clamped), s->clamped);
  }
  return cb;
}

static GLAY_Result geometry(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, Geometry * g,
    GLAY_Error * error) {
  static const GMARK_CSS_Flow physical_flow = {
      GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_DIRECTION_LTR, GMARK_CSS_TEXT_ORIENTATION_MIXED};
  const GLAY_FlowProps * props = s->props;
  GLAY_Unit width, height, cb_inline_size;
  GLAY_PhysicalRect cb, at;
  GLAY_LogicalRect rect;
  const GMARK_CSS_Computed_Style * items = NULL;
  bool items_justify_only = false, grid_child = false;
  bool horizontal = inline_axis(&s->flow) == 0;
  GLAY_AnchorQuery q;
  bool anchored;
  GLAY_Result r;
  memset(g, 0, sizeof *g);
  g->style = (const GMARK_CSS_Computed_Style *)glay_box_style(e->box);
  if (!g->style) {
    return internal(error, "An out-of-flow box has no style");
  }
  g->flow = gmark_css_computed_flow(g->style);
  g->position = glay__box_position(props, e->box);
  g->replaced = glay__box_replaced(e->box) != NULL;
  g->cb_inline = inline_axis(&s->flow);
  g->cb_flow = e->inline_cb ? e->cb_flow : s->flow;
  width = horizontal ? s->holder.inline_size : s->holder.block_size;
  height = horizontal ? s->holder.block_size : s->holder.inline_size;
  GLAY_LogicalRect own = containing(s, e);
  const bool in_grid = s->grid && !e->inline_cb && !e->of_legend;
  if (in_grid && !glay__grid_abspos_area(s->grid, props, e->box, s->grid_origin, s->grid_rows, &own, s->clamped)) {
    glay__error_set(error, GLAY_ERR_INTERNAL, "markup computed a grid line layout does not know", "grid-row-start");
    return GLAY_ERR_INTERNAL;
  }
  if (s->holder_box && glay__region_grid_child(s->holder_box, e->box) &&
      (r = s->refuse(s->user, e->box, "a positioned child of a grid container whose fragment boxes contain it", "7.Z1c", error)) != GLAY_OK) {
    return r; /* (the grid's lines are not known in them) */
  }
  if ((r = physical(&s->flow, width, height, &own, &cb, s->clamped, error)) != GLAY_OK ||
      (r = glay__oof_static_rect(e, builder, &rect, s->clamped, error)) != GLAY_OK) {
    return r;
  }
  const GLAY_LogicalRect content = rect;
  if (in_grid && glay_box_parent(e->box) == s->holder_box) {
    /* The static-position rectangle of a grid container's child is its containing block, where that is the grid's (CSS
       Positioned Layout 3, #staticpos-rect). */
    rect = own;
  }
  if ((r = physical(&s->flow, width, height, &rect, &at, s->clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((e->flex_static[0] | e->flex_static[1]) & GLAY_STATIC_CONTENT) {
    GLAY_PhysicalRect in_content;
    if ((r = physical(&s->flow, width, height, &content, &in_content, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (e->flex_static[0] & GLAY_STATIC_CONTENT) {
      at.x = in_content.x;
      at.width = in_content.width;
    }
    if (e->flex_static[1] & GLAY_STATIC_CONTENT) {
      at.y = in_content.y;
      at.height = in_content.height;
    }
  }
  g->cb_low[0] = cb.x;
  g->cb_low[1] = cb.y;
  g->cb_size[0] = cb.width;
  g->cb_size[1] = cb.height;
  cb_inline_size = g->cb_size[g->cb_inline];
  anchored = glay__style_anchored(props, g->style);
  bool placed = glay__style_anchor_placed(props, g->style), in_area = false;
  GLAY_PositionArea area;
  /* In a scroll container a box with a default anchor has the scrollable containing block, whether or not anything
     refers to it (CSS Anchor Positioning 1, 'position-anchor'). */
  bool scrolled = s->scrolls && !e->inline_cb && !e->of_legend && !(s->viewport && g->position == GLAY_POSITION_FIXED);
  /* A box fixed to the viewport with a default anchor box may reach into what the document scrolls (below). */
  bool fixed_view = s->viewport && !e->inline_cb && g->position == GLAY_POSITION_FIXED;
  bool begun = anchored || placed || ((scrolled || fixed_view) && glay__anchor_defaulted(props, g->style));
  if (begun && (r = glay__anchor_begin(s, builder, e->box, &cb, &q, error)) != GLAY_OK) {
    return r;
  }
  GLAY_LogicalRect whole = containing(s, e);
  if (begun && scrolled && q.standard) {
    GLAY_LogicalRect extent = s->extent;
    if (s->viewport && (r = document_extent(s, builder, &extent, error)) != GLAY_OK) {
      return r;
    }
    whole = extent;
    if (in_grid) {
      (void)glay__grid_abspos_area(s->grid, props, e->box, s->grid_origin, s->grid_rows, &extent, s->clamped);
    }
    if ((r = physical(&s->flow, width, height, &extent, &cb, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    g->cb_low[0] = cb.x;
    g->cb_low[1] = cb.y;
    g->cb_size[0] = cb.width;
    g->cb_size[1] = cb.height;
    cb_inline_size = g->cb_size[g->cb_inline];
    glay__anchor_containing(&q, &cb);
  }
  {
    /* "The element's original containing block is its containing block before applying any of these effects" (CSS Positioned
       Layout 3, 2.1): the grid area is one, and `position-area` the other. */
    GLAY_PhysicalRect before;
    if ((r = physical(&s->flow, width, height, &whole, &before, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    g->original_low[0] = g->reach_low[0] = before.x;
    g->original_low[1] = g->reach_low[1] = before.y;
    g->original_size[0] = g->reach_size[0] = before.width;
    g->original_size[1] = g->reach_size[1] = before.height;
  }
  if (begun && fixed_view && q.standard && !q.standard_fixed) {
    /* CSS Box Alignment 3, "Self-Alignment for Absolutely Positioned Boxes": the anchor box scrolls with the document,
       so the box can be scrolled to wherever the document's scrollable overflow reaches. */
    GLAY_LogicalRect extent;
    GLAY_PhysicalRect reach;
    if ((r = document_extent(s, builder, &extent, error)) != GLAY_OK ||
        (r = physical(&s->flow, width, height, &extent, &reach, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    GLAY_Unit low[2] = {reach.x, reach.y}, size[2] = {reach.width, reach.height};
    for (int a = 0; a < 2; a++) {
      GLAY_Unit end = glay_unit_max_of(glay_unit_add(g->original_low[a], g->original_size[a], s->clamped),
          glay_unit_add(low[a], size[a], s->clamped));
      g->reach_low[a] = glay_unit_min_of(g->original_low[a], low[a]);
      g->reach_size[a] = glay_unit_sub(end, g->reach_low[a], s->clamped);
    }
  }
  if (placed && q.standard) {
    GLAY_PhysicalRect box;
    if ((r = glay__anchor_default_rect(&q, &box, &g->anchor, error)) != GLAY_OK) {
      return r;
    }
    g->anchor_low[0] = box.x;
    g->anchor_low[1] = box.y;
    g->anchor_size[0] = box.width;
    g->anchor_size[1] = box.height;
    in_area = g->anchor && glay__position_area(g->style, props->position_area, &g->cb_flow, &g->flow, &area);
  }
  g->area = in_area;
  if (in_area) {
    /* CSS Anchor Positioning 1, "Resolving the Position Area Grid": the containing block's edges and the anchor box's,
       the outer lines reaching out to the anchor box where it is past them. The area is the containing block from here. */
    for (int a = 0; a < 2; a++) {
      GLAY_Unit line[4];
      line[1] = g->anchor_low[a];
      line[2] = glay_unit_add(g->anchor_low[a], g->anchor_size[a], s->clamped);
      line[0] = glay_unit_min_of(g->cb_low[a], line[1]);
      line[3] = glay_unit_max_of(glay_unit_add(g->cb_low[a], g->cb_size[a], s->clamped), line[2]);
      g->cb_low[a] = line[area.first[a]];
      g->cb_size[a] = glay_unit_sub(line[area.last[a] + 1], line[area.first[a]], s->clamped);
    }
    cb.x = g->cb_low[0];
    cb.y = g->cb_low[1];
    cb.width = g->cb_size[0];
    cb.height = g->cb_size[1];
    cb_inline_size = g->cb_size[g->cb_inline];
    glay__anchor_containing(&q, &cb);
    s->uses->compensates_x = s->uses->compensates_y = true;
  }
  if (anchored) {
    if ((r = anchored_values(s, &q, g, cb_inline_size, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (glay__box_anchored(e->box) &&
      (r = glay__box_set_anchored(e->box, NULL, 0, error)) != GLAY_OK) {
    return r;
  }
  {
    /* The margins' percentages are of the containing block's inline size, on every side. */
    if ((r = glay__box_read_margins(props, e->box, g->style, &physical_flow, cb_inline_size, &g->margin_low[0], &g->margin_high[0],
             &g->margin_low[1], &g->margin_high[1], s->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  for (const GLAY_Box * p = glay_box_parent(e->box); p; p = glay_box_parent(p)) {
    if (!glay_box_anonymous(p)) {
      items = (const GMARK_CSS_Computed_Style *)glay_box_style(p);
      /* The parent's `align-items` and `justify-items` give the default only where they would apply to the box were it in
         the flow (CSS Box Alignment 3, `align-self: auto`): a block container has `justify-items` for its block-level
         children and no `align-items`, and an inline box has neither. */
      if (items && !glay__box_flex_container(p)) {
        const GMARK_CSS_Value * display = glay__value_single(gmark_css_computed_root(items, props->display));
        if (display && glay__is_keyword(display, "inline")) {
          items = NULL;
        }
        else {
          items_justify_only = true;
        }
      }
      grid_child = items && !items_justify_only;
      break;
    }
  }
  for (int a = 0; a < 2; a++) {
    static const GMARK_CSS_Side low_side[2] = {GMARK_CSS_SIDE_LEFT, GMARK_CSS_SIDE_TOP};
    static const GMARK_CSS_Side high_side[2] = {GMARK_CSS_SIDE_RIGHT, GMARK_CSS_SIDE_BOTTOM};
    GLAY_Unit low, high, static_low = a ? at.y : at.x, static_size = a ? at.height : at.width;
    GLAY_Unit cb_end = glay_unit_add(g->cb_low[a], g->cb_size[a], s->clamped);
    if ((r = inset(s, anchored ? &q : NULL, g, a, low_side[a], &g->set_low[a], &low, error)) != GLAY_OK ||
        (r = inset(s, anchored ? &q : NULL, g, a, high_side[a], &g->set_high[a], &high, error)) != GLAY_OK) {
      return r;
    }
    g->inset_low[a] = g->set_low[a] ? low : glay_unit_zero();
    g->inset_high[a] = g->set_high[a] ? high : glay_unit_zero();
    g->imcb[a] = glay_unit_max_of(glay_unit_sub(glay_unit_sub(g->cb_size[a], g->set_low[a] ? low : glay_unit_zero(), s->clamped),
                                      g->set_high[a] ? high : glay_unit_zero(), s->clamped),
        glay_unit_zero());
    g->align[a] = alignment(props, g, &g->cb_flow, g->cb_inline, NULL, false, a);
    if (in_area && g->align[a].side == SIDE_NORMAL && !g->align[a].stretch) {
      area_alignment(&area, a, g->set_low[a], g->set_high[a], &g->align[a]);
    }
    /* CSS Anchor Positioning 1: in an area, and centered on the anchor, `auto` insets and margins are 0. */
    if (in_area || g->align[a].side == SIDE_ANCHOR) {
      g->set_low[a] = g->set_high[a] = true;
      zero_auto(&g->margin_low[a]);
      zero_auto(&g->margin_high[a]);
    }
    if (g->align[a].side == SIDE_ANCHOR) {
      if (a) {
        s->uses->compensates_y = true;
      }
      else {
        s->uses->compensates_x = true;
      }
    }
    g->low[a] = glay_unit_add(g->cb_low[a], low, s->clamped);
    g->high[a] = glay_unit_sub(cb_end, high, s->clamped);
    if (!g->set_low[a] && !g->set_high[a]) {
      /* Both `auto`: the box goes to its static position, aligned in the static-position rectangle. */
      if ((e->flex_static[a] & GLAY_STATIC_SIDE) != GLAY_STATIC_NONE) {
        int side = e->flex_static[a] & GLAY_STATIC_SIDE;
        g->statically[a] = side == GLAY_STATIC_CENTER ? SIDE_CENTER : side == GLAY_STATIC_LOW ? SIDE_LOW : SIDE_HIGH;
        g->safe_static[a] = e->flex_static[a] & GLAY_STATIC_SAFE;
        g->static_low[a] = static_low;
        g->static_size[a] = static_size;
        g->static_start_low[a] = glay__start_is_low(&e->static_flow, a);
      }
      else {
        static const Align unaligned = {SIDE_NORMAL, GLAY_ALIGN_DEFAULT, false, false, false};
        Align st = static_unaligned(e->box, grid_child) ? unaligned
                                                        : alignment(props, g, &e->static_flow, grid_child ? inline_axis(&e->static_flow) : g->cb_inline, items,
                                                              items_justify_only, a);
        const bool to_low = glay__start_is_low(&e->static_flow, a) != ((e->flex_static[a] & GLAY_STATIC_FROM_END) != 0);
        g->statically[a] = st.side != SIDE_NORMAL ? st.side : to_low ? SIDE_LOW : SIDE_HIGH;
        g->safe_static[a] = grid_child && st.safety == GLAY_ALIGN_SAFE && !st.baseline; /* (as both pinned browsers) */
        g->static_low[a] = static_low;
        g->static_size[a] = static_size;
        g->static_start_low[a] = glay__start_is_low(&e->static_flow, a);
      }
      if ((e->flex_static[a] & GLAY_STATIC_OPEN) && !(e->flex_static[a] & GLAY_STATIC_SIDE) && !(in_grid && glay_box_parent(e->box) == s->holder_box) &&
          g->statically[a] != (g->static_start_low[a] ? SIDE_LOW : SIDE_HIGH) &&
          (r = s->refuse(s->user, e->box, "a positioned box that is aligned in a flex or grid container that breaks", "7.B4n", error)) != GLAY_OK) {
        return r; /* (how high the grid is, is found in a later fragment; the grid itself waits for that) */
      }
      if (g->statically[a] == SIDE_LOW) {
        g->low[a] = static_low;
        g->high[a] = cb_end;
        if (glay_unit_cmp(g->high[a], g->low[a]) < 0) {
          g->high[a] = g->low[a];
        }
      }
      else if (g->statically[a] == SIDE_HIGH) {
        g->low[a] = g->cb_low[a];
        g->high[a] = glay_unit_add(static_low, static_size, s->clamped);
        if (glay_unit_cmp(g->high[a], g->low[a]) < 0) {
          g->low[a] = g->high[a];
        }
      }
      else {
        /* Centered: the inset-modified containing block is the largest centered on the same point inside the containing
           block. */
        GLAY_Unit c = glay_unit_add(static_low, glay_unit_mul_div(static_size, 1, 2, GLAY_ROUND_ZERO, s->clamped), s->clamped);
        GLAY_Unit half = glay_unit_max_of(glay_unit_min_of(glay_unit_sub(c, g->cb_low[a], s->clamped),
                                              glay_unit_sub(cb_end, c, s->clamped)),
            glay_unit_zero());
        g->center[a] = c;
        g->low[a] = glay_unit_sub(c, half, s->clamped);
        g->high[a] = glay_unit_add(c, half, s->clamped);
      }
    }
    else if (glay_unit_cmp(g->high[a], g->low[a]) < 0) {
      /* A negative size: the weaker inset gives way, the `auto` one, or with neither the containing block's end side. */
      bool give_high = !g->set_high[a] || (g->set_low[a] && glay__start_is_low(&g->cb_flow, a));
      g->negative = true;
      if (give_high) {
        g->high[a] = g->low[a];
      }
      else {
        g->low[a] = g->high[a];
      }
    }
    /* CSS Positioned Layout 3, "Automatic Sizes of Absolutely-Positioned Boxes": neither inset `auto`, an automatic size
       stretches where the alignment is `stretch`, or is `normal` and the box is not replaced; `auto` margins do not
       keep it from stretching. */
    g->stretch[a] = g->set_low[a] && g->set_high[a] &&
        (g->align[a].stretch || (g->align[a].side == SIDE_NORMAL && !g->replaced && !glay__table_wrapper(e->box)));
  }
  /* CSS Anchor Positioning 1, 'position-visibility: anchor-valid'. */
  g->lost = (begun && q.lost) || (placed && !g->anchor);
  if (begun) {
    return glay__anchor_end(&q, error);
  }
  return glay__box_anchor_uses(e->box) ? glay__box_set_anchor_uses(e->box, NULL, error) : GLAY_OK;
}

GLAY_Result glay__oof_imcb(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, GLAY_Unit size[2],
    GLAY_Error * error) {
  Geometry g;
  GLAY_Result r = geometry(s, e, builder, &g, error);
  if (r == GLAY_OK) {
    size[0] = g.imcb[0];
    size[1] = g.imcb[1];
  }
  return r;
}

static GLAY_Size definite(GLAY_Unit value) {
  GLAY_Size s;
  s.kind = GLAY_SIZE_DEFINITE;
  s.value = value;
  return s;
}

/* Ask for the box: its layout, or first its measure where its inline size reads it. */
static GLAY_Result ask(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_Box * box, Geometry * g, GLAY_Error * error) {
  const GLAY_FlowProps * props = s->props;
  int ci = g->cb_inline, bi = 1 - ci;
  GLAY_Size cb_inline = definite(g->cb_size[ci]), cb_block = definite(g->cb_size[bi]);
  GLAY_Size room_inline, room_block;
  GLAY_Size letter = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Unit used = glay_unit_zero();
  GLAY_SizeValue own[2];
  GLAY_Ratio ratio;
  bool ratio_border = false, needs = false;
  int i = inline_axis(&g->flow), b = 1 - i;
  GLAY_Result r;
  room_inline = definite(margin_box_room(g, ci, s->clamped));
  room_block = definite(margin_box_room(g, bi, s->clamped));
  if (g->replaced) {
    GLAY_ReplacedSpace sp;
    GLAY_LogicalSize size;
    memset(&sp, 0, sizeof sp);
    sp.cb_flow = s->flow;
    sp.percent_inline = cb_inline;
    sp.percent_block = cb_block;
    sp.available_inline = room_inline;
    sp.available_block = room_block;
    sp.stretch_inline = g->stretch[ci];
    sp.stretch_block = g->stretch[bi];
    if ((r = glay__replaced_size(props, box, &sp, &size, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__child_space(&s->flow, cb_inline.value, &cb_block, &room_block, size.inline_size, s->environment, s->scrollport,
        &s->space);
    s->space.fixed_block = definite(size.block_size);
    s->asked = 2;
    glay_step_layout(step, box, &s->space);
    return GLAY_OK;
  }
  if ((r = glay__box_read_size(box, g->style, glay__axis_property(props, &g->flow, true, 0), &own[0], error)) != GLAY_OK ||
      (r = glay__box_read_size(box, g->style, glay__axis_property(props, &g->flow, false, 0), &own[1], error)) != GLAY_OK) {
    return r;
  }
  if (glay__aspect_ratio(props, g->style, &g->flow, &ratio, &ratio_border)) {
    /* CSS Sizing 4, 5.1 and CSS Positioned Layout 3, 4: with a preferred aspect ratio, `normal` stretches one axis only,
       and the ratio gives the other; an explicit `stretch` is as written. */
    bool auto_inline = own[0].kind == GLAY_SV_AUTO;
    bool auto_block = own[1].kind == GLAY_SV_AUTO;
    if (auto_block && !auto_inline) {
      g->stretch[b] = g->stretch[b] && g->align[b].stretch;
    }
    else if (auto_inline && !auto_block) {
      g->stretch[i] = g->stretch[i] && g->align[i].stretch;
    }
    else if (auto_inline && auto_block && g->stretch[i] && g->stretch[b] && !g->align[b].stretch) {
      g->stretch[b] = false;
    }
    else if (auto_inline && auto_block && g->stretch[b] && !g->stretch[i] && !g->align[b].stretch) {
      /* The inline axis is the ratio-dependent one: it reads the stretched block size. */
      GLAY_Unit margins = glay_unit_add(g->margin_low[b].value, g->margin_high[b].value, s->clamped);
      letter = definite(glay_unit_max_of(glay_unit_sub(margin_box_room(g, b, s->clamped), margins, s->clamped),
          glay_unit_zero()));
      g->stretch[b] = false;
    }
  }
  {
    GLAY_Size basis = definite(g->cb_size[i]), block_basis = definite(g->cb_size[b]);
    GLAY_Size block_avail = definite(margin_box_room(g, b, s->clamped));
    if (glay__table_wrapper(box)) {
      const GLAY_TableIntrinsic table = {s->sizes, s->automatic, s->edges};
      needs = !s->sized;
      if (!needs && (r = glay__table_inline_size(props, box, &g->flow, &cb_inline, &basis, &block_basis, &block_avail, 0,
                         margin_box_room(g, i, s->clamped),
                         glay_unit_min_of(margin_box_room(g, i, s->clamped), glay_unit_max_of(g->cb_size[i], glay_unit_zero())), g->stretch[i], &table, &used, s->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = glay__fit_inline_size(props, box, g->style, &g->flow, &cb_inline, &basis, &block_basis, &block_avail, 0, &letter, NULL,
             margin_box_room(g, i, s->clamped), s->sized ? &s->sizes : NULL, g->stretch[i], &used, &needs, s->clamped,
             error)) != GLAY_OK) {
      return r;
    }
  }
  if (needs) {
    glay__measure_space(&s->flow, &cb_inline, &cb_block, &room_block, s->environment, s->scrollport, &s->space);
    if (g->stretch[b]) {
      /* A block size that both insets give is definite, and its content's percentages are of it: the height of a replaced
         element goes through its ratio into the width it contributes (both pinned browsers). */
      if (i == ci) {
        s->space.fixed_block = room_block;
      }
      else {
        s->space.fixed_inline = s->space.available_inline = room_inline;
      }
    }
    s->asked = 1;
    glay_step_measure(step, box, &s->space);
    return GLAY_OK;
  }
  /* The space is in the containing block's flow: an orthogonal box's inline size is its block-axis one, and its own block
     size fills the containing block's inline axis where it stretches. */
  glay__child_space(&s->flow, cb_inline.value, &cb_block, &room_block, used, s->environment, s->scrollport, &s->space);
  s->space.available_inline = room_inline;
  s->space.content_inline = !g->stretch[i];
  s->space.table_captions = glay__table_wrapper(box) ? s->captions : glay_unit_zero();
  if (i == ci) {
    if (g->stretch[b]) {
      s->space.fixed_block = room_block;
    }
  }
  else {
    s->space.fixed_block = definite(used);
    s->space.fixed_inline = room_inline;
    if (!g->stretch[b]) {
      s->space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
      s->space.fixed_inline.value = glay_unit_zero();
    }
  }
  s->asked = 2;
  if (s->lines.active && glay__line_grid_from(s->props, box, s->lines_box)) {
    s->space.line_grid = glay__line_grid_at(&s->lines, s->cb.offset.block_offset); /* (its place follows, tell()) */
  }
  glay_step_layout(step, box, &s->space);
  return GLAY_OK;
}

/* Where the box's margin box starts on axis `a`, its size `subject` there and its margins solved (CSS Positioned Layout
   3, 4 and 5; CSS Box Alignment 3, 4.4). */
static GLAY_Unit place_axis(const GLAY_OofSolve * s, const Geometry * g, int a, GLAY_Unit subject, bool margins_auto) {
  bool * clamped = s->clamped;
  GLAY_Unit low = g->low[a], high = g->high[a];
  GLAY_Unit at_high = glay_unit_sub(high, subject, clamped);
  bool start_low = glay__start_is_low(&g->cb_flow, a), open_low, open_high, scrolls;
  GLAY_Unit start = start_low ? low : at_high, p, limit_low, limit_high;
  Align al = g->align[a];
  if (g->set_low[a] != g->set_high[a]) {
    return g->set_low[a] ? low : at_high;
  }
  if (!g->set_low[a]) {
    if (g->safe_static[a] && glay_unit_cmp(subject, g->static_size[a]) > 0) {
      /* "safe": an alignment subject that overflows its alignment container is aligned as `start` (CSS Box Alignment 3,
         4.4), by the writing mode of the flex container. */
      return g->static_start_low[a]
          ? g->static_low[a]
          : glay_unit_sub(glay_unit_add(g->static_low[a], g->static_size[a], clamped), subject, clamped);
    }
    if (g->statically[a] == SIDE_CENTER) {
      return glay_unit_sub(g->center[a], glay_unit_mul_div(subject, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
    }
    return g->statically[a] == SIDE_LOW ? low : at_high;
  }
  if (margins_auto) {
    return low;
  }
  if (al.side == SIDE_NORMAL) {
    return start;
  }
  if (al.side == SIDE_ANCHOR) {
    GLAY_Unit center = glay_unit_add(g->anchor_low[a],
        glay_unit_mul_div(g->anchor_size[a], 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
    p = glay_unit_sub(center, glay_unit_mul_div(subject, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
  }
  else if (al.side == SIDE_LOW) {
    p = low;
  }
  else if (al.side == SIDE_HIGH) {
    p = at_high;
  }
  else {
    p = glay_unit_add(low, glay_unit_mul_div(glay_unit_sub(at_high, low, clamped), 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
  }
  if (al.safety == GLAY_ALIGN_UNSAFE) {
    return p;
  }
  if (glay_unit_cmp(at_high, low) >= 0) {
    return glay_unit_min_of(glay_unit_max_of(p, low), at_high); /* it fits, and stays within */
  }
  /* The default overflow alignment: within the containing block together with the inset-modified one, reaching past the
     end where that can be scrolled to, keeping as much of the inset-modified one covered as can be; start-aligned in it
     where the box does not fit even there. */
  scrolls = s->scrolls && !(s->viewport && g->position == GLAY_POSITION_FIXED);
  open_low = scrolls && !start_low;
  open_high = scrolls && start_low;
  {
    const GLAY_Unit * from = al.safety == GLAY_ALIGN_SAFE ? g->original_low : g->reach_low;
    const GLAY_Unit * size = al.safety == GLAY_ALIGN_SAFE ? g->original_size : g->reach_size;
    limit_low = glay_unit_min_of(low, from[a]);
    limit_high = glay_unit_max_of(high, glay_unit_add(from[a], size[a], clamped));
  }
  if (al.safety == GLAY_ALIGN_SAFE && !al.normal && al.side != SIDE_ANCHOR) {
    /* The text has `safe` do as no keyword does. Both pinned browsers take the box as `start` instead, outside an area and
       where it does not fit the overflow limit rectangle with no regard to that rectangle; in an area where it fits, one of
       them keeps it within, and the text does. */
    p = start;
    if (!g->area || (!open_low && !open_high && glay_unit_cmp(glay_unit_sub(limit_high, limit_low, clamped), subject) < 0)) {
      return p;
    }
  }
  if (!open_low && !open_high && glay_unit_cmp(glay_unit_sub(limit_high, limit_low, clamped), subject) < 0) {
    return start_low ? limit_low : glay_unit_sub(limit_high, subject, clamped);
  }
  {
    GLAY_Unit least = at_high, most = low;
    if (!open_low) {
      least = glay_unit_max_of(least, limit_low);
    }
    if (!open_high) {
      most = glay_unit_min_of(most, glay_unit_sub(limit_high, subject, clamped));
    }
    return glay_unit_min_of(glay_unit_max_of(p, least), most);
  }
}

/* Where the box's border box goes in the holder, its `auto` margins solved, its size `size`. `*fits` says whether its
   margin box is in the inset-modified containing block, moved by the default scroll shift (CSS Anchor Positioning 1,
   "Applying Position Fallback"). */
static void solve_box(const GLAY_OofSolve * s, const Geometry * g, const GLAY_PositionState * st, const GLAY_Unit size[2],
    GLAY_Unit at[2], GLAY_Unit margins[2][2], bool * fits) {
  *fits = !g->negative;
  for (int a = 0; a < 2; a++) {
    GLAY_Unit zero = glay_unit_zero(), ms = g->margin_low[a].value, me = g->margin_high[a].value, subject, start;
    bool automatic = false;
    if (g->set_low[a] && g->set_high[a] && (g->margin_low[a].is_auto || g->margin_high[a].is_auto)) {
      GLAY_Unit rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(margin_box_room(g, a, s->clamped), size[a], s->clamped), ms,
                                         s->clamped),
          me, s->clamped);
      automatic = true;
      if (g->margin_low[a].is_auto && g->margin_high[a].is_auto) {
        /* CSS 2 §10.3.7 and §10.6.4: equal, but in the inline axis never negative, where the start one is then zero. */
        if (a == g->cb_inline && glay_unit_cmp(rest, zero) < 0) {
          ms = glay__start_is_low(&g->cb_flow, a) ? zero : rest;
          me = glay__start_is_low(&g->cb_flow, a) ? rest : zero;
        }
        else {
          ms = glay_unit_mul_div(rest, 1, 2, GLAY_ROUND_ZERO, s->clamped);
          me = glay_unit_sub(rest, ms, s->clamped);
        }
      }
      else if (g->margin_low[a].is_auto) {
        ms = rest;
      }
      else {
        me = rest;
      }
    }
    margins[a][0] = ms;
    margins[a][1] = me;
    subject = glay_unit_add(glay_unit_add(ms, size[a], s->clamped), me, s->clamped);
    start = place_axis(s, g, a, subject, automatic);
    at[a] = glay_unit_add(start, ms, s->clamped);
    /* The shift since the offsets were remembered, which the current styles are the only ones to have. */
    if (st && s->applied == s->current) {
      start = glay_unit_add(start, a ? st->shift_y : st->shift_x, s->clamped);
    }
    *fits = *fits && glay_unit_cmp(start, g->low[a]) >= 0 &&
        glay_unit_cmp(glay_unit_add(start, subject, s->clamped), g->high[a]) <= 0;
  }
}

/* Record on child `index`, an absolutely positioned box placed with its border box at `at` and its margins `margins`,
   its used margins and insets (CSS Positioned Layout 3, "Resolving Overconstrained Insets"). An inset that is not `auto`
   is what it resolves to, over-constrained or not, as both pinned browsers answer. An `auto` one is, under `normal`
   alignment, the distance from that side of the containing block to the margin box as laid out; under another alignment
   the used value "Resolving auto Insets" gives, which the inset-modified containing block's edge holds. */
static void record_used(const GLAY_OofSolve * s, const Geometry * g, const GLAY_Unit size[2], const GLAY_Unit at[2],
    GLAY_Unit margins[2][2], GLAY_FragmentBuilder * builder, size_t index) {
  GLAY_Unit margin[4], inset[4];
  bool * clamped = s->clamped;
  for (int a = 0; a < 2; a++) {
    static const GMARK_CSS_Side low_side[2] = {GMARK_CSS_SIDE_LEFT, GMARK_CSS_SIDE_TOP};
    static const GMARK_CSS_Side high_side[2] = {GMARK_CSS_SIDE_RIGHT, GMARK_CSS_SIDE_BOTTOM};
    bool normal = g->align[a].side == SIDE_NORMAL && !g->align[a].stretch;
    GLAY_Unit cb_end = glay_unit_add(g->cb_low[a], g->cb_size[a], clamped);
    margin[low_side[a]] = margins[a][0];
    margin[high_side[a]] = margins[a][1];
    inset[low_side[a]] = g->set_low[a] ? g->inset_low[a]
        : glay_unit_sub(normal ? glay_unit_sub(at[a], margins[a][0], clamped) : g->low[a], g->cb_low[a], clamped);
    inset[high_side[a]] = g->set_high[a]
        ? g->inset_high[a]
        : glay_unit_sub(cb_end,
              normal ? glay_unit_add(glay_unit_add(at[a], size[a], clamped), margins[a][1], clamped) : g->high[a], clamped);
  }
  glay__fragment_builder_set_child_margins(builder, index, margin);
  glay__fragment_builder_set_child_insets(builder, index, 0xf, inset);
}

/* Whether a size of the box in the containing block's block axis is given by the containing block's. */
static GLAY_Result size_of_extent(const GLAY_OofSolve * s, const GLAY_Oof * e, const Geometry * g, bool * out, GLAY_Error * error) {
  *out = false;
  for (int i = 0; i < 3 && !*out; i++) {
    GLAY_SizeValue v;
    GLAY_Result r = glay__box_read_size(e->box, g->style, glay__axis_property(s->props, &s->flow, false, i), &v, error);
    if (r != GLAY_OK) {
      return r;
    }
    *out = v.calc || (i == 0 && v.kind == GLAY_SV_AUTO && g->stretch[1 - inline_axis(&s->flow)]) || v.kind == GLAY_SV_STRETCH || v.kind == GLAY_SV_STRETCH_FN || v.kind == GLAY_SV_CONTAIN;
    if (!*out && (v.kind == GLAY_SV_LENGTH || v.kind == GLAY_SV_FIT_CONTENT_FN)) {
      GLAY_Unit value;
      GLAY_LengthKind kind;
      bool scratch = false;
      if ((r = glay_length_resolve(v.value, NULL, v.zoom, &value, &kind, &scratch, error)) != GLAY_OK) {
        return r;
      }
      *out = kind != GLAY_LENGTH_RESOLVED;
    }
  }
  return GLAY_OK;
}

/* Whether the place or the size the box has depends on the containing block's block size. */
static GLAY_Result reads_extent(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, const Geometry * g,
    const GLAY_Unit size[2], const GLAY_Unit at[2], bool * out, GLAY_Error * error) {
  const int block = 1 - inline_axis(&s->flow);
  const GLAY_Unit was = s->cb.size.block_size;
  bool * const clamped = s->clamped;
  bool scratch = false, fits;
  GLAY_Unit moved[2], margins[2][2];
  Geometry other;
  GLAY_Result r;
  if ((r = size_of_extent(s, e, g, out, error)) != GLAY_OK || *out) {
    return r;
  }
  if (s->trying != GLAY_TRY_NONE || glay__style_anchored(s->props, g->style)) {
    *out = true;
    return GLAY_OK;
  }
  /* What it gives in a far higher one tells of insets, margins and alignment alike. */
  s->clamped = &scratch;
  s->cb.size.block_size = glay_unit_add(was, glay_unit_from_raw(1 << 28, NULL), &scratch);
  if ((r = geometry(s, e, builder, &other, error)) == GLAY_OK) {
    solve_box(s, &other, glay__box_position_state(e->box), size, moved, margins, &fits);
    *out = glay_unit_cmp(moved[block], at[block]) != 0;
  }
  s->cb.size.block_size = was;
  s->clamped = clamped;
  return r;
}

/* The box laid out to `res` is in a containing block that breaks: what becomes of it here. */
static GLAY_Result part_box(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_FragmentBuilder * builder, const GLAY_Oof * e, const Geometry * g,
    const GLAY_LayoutResult * res, GLAY_OofFate * fate, GLAY_Error * error) {
  const bool parted = s->asked == 3, horizontal = inline_axis(&s->flow) == 0;
  const GLAY_Unit width = horizontal ? s->holder.inline_size : s->holder.block_size, height = horizontal ? s->holder.block_size : s->holder.inline_size;
  GLAY_LogicalRect at;
  bool reads = false;
  GLAY_Result r;
  if (!parted) {
    const GLAY_PhysicalRect p = {s->part_at[0], s->part_at[1], s->part_size[0], s->part_size[1]};
    s->part_rect = glay__logical_in(&s->flow, width, height, &p, s->clamped);
    if ((r = reads_extent(s, e, builder, g, s->part_size, s->part_at, &reads, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__oof_static_rect(e, builder, &at, s->clamped, error)) != GLAY_OK ||
      (r = s->part(s->user, step, e, &at, res, parted, reads, &s->space, &s->part_rect, fate, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* A fragment, and where it is in the holder. */
typedef struct Found {
  const GLAY_Fragment * f;
  GLAY_Unit at[2];
} Found;

typedef struct FoundList {
  Found * items;
  size_t count, cap;
} FoundList;

static GLAY_Result found_add(const GLAY_Allocator * a, FoundList * l, const GLAY_Box * box, const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    GLAY_Unit height, GLAY_LogicalOffset offset, const GLAY_Unit from[2], bool * clamped, GLAY_Error * error) {
  const GLAY_Box * b = box, * of = glay_fragment_box(f);
  const GLAY_LogicalRect r = {offset, glay_fragment_size_in(f, flow)};
  GLAY_PhysicalRect p;
  while (b && b != of) {
    b = glay_box_parent(b);
  }
  if (!b || glay_fragment_part(f) == GLAY_FRAGMENT_AHEAD || glay_fragment_part(f) == GLAY_FRAGMENT_REPEATED) {
    return GLAY_OK;
  }
  if (l->count == l->cap) {
    const size_t cap = l->cap ? l->cap * 2 : 16;
    Found * items = cap > SIZE_MAX / sizeof *items ? NULL : (Found *)a->malloc_fn(a->ctx, cap * sizeof *items);
    if (!items) {
      if (error) {
        error->node = NULL;
        error->field = NULL;
        error->message = "Out of memory finding a box's fragments";
      }
      return GLAY_ERR_OOM;
    }
    if (l->count) {
      memcpy(items, l->items, l->count * sizeof *items);
      a->free_fn(a->ctx, l->items);
    }
    l->items = items;
    l->cap = cap;
  }
  if (glay_logical_to_physical(flow, width, height, &r, &p, clamped) != GLAY_OK) {
    return GLAY_ERR_INTERNAL;
  }
  l->items[l->count++] = (Found){f, {glay_unit_add(from[0], p.x, clamped), glay_unit_add(from[1], p.y, clamped)}};
  return GLAY_OK;
}

/* The fragments of `box` in `builder`, in order. The caller frees `l->items`. */
static GLAY_Result fragments_of(GLAY_OofSolve * s, const GLAY_Allocator * a, const GLAY_FragmentBuilder * builder, const GLAY_Box * box, FoundList * l, GLAY_Error * error) {
  const bool horizontal = inline_axis(&s->flow) == 0;
  const GLAY_Unit zero[2] = {glay_unit_zero(), glay_unit_zero()};
  size_t own = 0;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < glay__fragment_builder_child_count(builder); i++) {
    GLAY_LogicalOffset at;
    const GLAY_Fragment * f = glay__fragment_builder_child(builder, i, &at);
    r = found_add(a, l, box, f, &s->flow, horizontal ? s->holder.inline_size : s->holder.block_size, horizontal ? s->holder.block_size : s->holder.inline_size, at,
        zero, s->clamped, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < l->count; i++) {
    const Found in = l->items[i];
    const GMARK_CSS_Flow * flow = glay_fragment_flow(in.f);
    const GLAY_LogicalSize size = glay_fragment_size(in.f);
    const bool along = glay_flow_inline_is_horizontal(flow);
    if (glay_fragment_box(in.f) == box) {
      l->items[own++] = in;
      continue;
    }
    for (size_t k = 0; r == GLAY_OK && k < glay_fragment_child_count(in.f); k++) {
      r = found_add(a, l, box, glay_fragment_child(in.f, k), flow, along ? size.inline_size : size.block_size, along ? size.block_size : size.inline_size,
          glay_fragment_child_offset(in.f, k), in.at, s->clamped, error);
    }
  }
  l->count = own;
  return r;
}

/* Where the box of `f` would start in axis `a`, its block axis, if it were whole, and where it is in the other. */
static void whole_start(const GLAY_OofSolve * s, const Found * f, int a, bool start_low, GLAY_Unit to[2]) {
  const GLAY_LogicalSize z = glay_fragment_size_in(f->f, &s->flow);
  const GLAY_Unit consumed = glay_fragment_consumed_block_size(f->f), high = a == inline_axis(&s->flow) ? z.inline_size : z.block_size;
  to[0] = f->at[0];
  to[1] = f->at[1];
  to[a] = start_low ? glay_unit_sub(to[a], consumed, s->clamped) : glay_unit_add(glay_unit_add(to[a], high, s->clamped), consumed, s->clamped);
}

/* Where the container of `e` would start in axis `a` if it were whole, by the fragment that `e` was found in; false where that is not in `l`. */
static bool found_start(const GLAY_OofSolve * s, const FoundList * l, const GLAY_Oof * e, int a, bool start_low, GLAY_Unit to[2]) {
  for (size_t i = 0; i < l->count; i++) {
    if (glay_unit_cmp(glay_fragment_consumed_block_size(l->items[i].f), e->static_consumed) == 0) {
      whole_start(s, &l->items[i], a, start_low, to);
      return true;
    }
  }
  return false;
}

/* The rectangle that `e` is aligned in is as high as its container was found to be, where all the fragments of that are in `builder`. */
static GLAY_Result close_open(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_FragmentBuilder * builder, GLAY_Oof * e, GLAY_Error * error) {
  const int a = 1 - inline_axis(&s->flow);
  const bool low = glay__start_is_low(&e->static_flow, a);
  FoundList l = {NULL, 0, 0};
  GLAY_Unit start[2];
  GLAY_Result r;
  if (s->part || !(e->flex_static[a] & GLAY_STATIC_OPEN)) {
    return GLAY_OK;
  }
  r = fragments_of(s, glay_step_allocator(step), builder, glay_box_parent(e->box), &l, error);
  const GLAY_Fragment * last = r == GLAY_OK && l.count ? l.items[l.count - 1].f : NULL;
  const GLAY_BreakToken * t = last ? glay_fragment_break_token(last) : NULL;
  if (last && (!t || glay_break_token_ended(t)) && found_start(s, &l, e, a, low, start)) {
    GLAY_LogicalRect at;
    if ((r = glay__oof_static_rect(e, builder, &at, s->clamped, error)) == GLAY_OK) {
      const bool horizontal = a == 1;
      const GLAY_Unit was = at.size.block_size;
      const GLAY_Unit all = glay_unit_add(glay_fragment_consumed_block_size(last), glay_fragment_size_in(last, &s->flow).block_size, s->clamped);
      GLAY_PhysicalRect p;
      r = glay_logical_to_physical(&s->flow, horizontal ? s->holder.inline_size : s->holder.block_size, horizontal ? s->holder.block_size : s->holder.inline_size,
          &at, &p, s->clamped);
      const GLAY_Unit from = a ? p.y : p.x;
      const GLAY_Unit above = low ? glay_unit_sub(from, start[a], s->clamped) : glay_unit_sub(start[a], glay_unit_add(from, was, s->clamped), s->clamped);
      e->rect.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(all, above, s->clamped), e->static_after, s->clamped), glay_unit_zero());
      if (low != glay__start_is_low(&s->flow, a)) {
        e->rect.offset.block_offset = glay_unit_sub(glay_unit_add(e->rect.offset.block_offset, was, s->clamped), e->rect.size.block_size, s->clamped);
      }
      e->flex_static[a] &= (uint8_t)~GLAY_STATIC_OPEN;
    }
  }
  if (l.items) {
    glay_step_allocator(step)->free_fn(glay_step_allocator(step)->ctx, l.items);
  }
  return r;
}

/* A box whose static position, aligned in a container that a break divides, is in another fragmentainer than the one it was found in, where what
   contains it is around the fragmentainers: move it to there. It is where the edge or the point that it is aligned by is, and hangs from that, as
   in Chromium. (Firefox aligns it in the container's first fragment.) */
static GLAY_Result aligned_elsewhere(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_FragmentBuilder * builder, const GLAY_Oof * e, const Geometry * g,
    const GLAY_Unit size[2], GLAY_Unit at[2], GLAY_Unit margins[2][2], GLAY_Error * error) {
  for (int a = 0; a < 2 && !s->part; a++) {
    if (!(e->flex_static[a] & GLAY_STATIC_PARTED) || g->set_low[a] || g->set_high[a]) {
      continue;
    }
    const bool safe = g->safe_static[a] &&
        glay_unit_cmp(glay_unit_add(glay_unit_add(size[a], margins[a][0], s->clamped), margins[a][1], s->clamped), g->static_size[a]) > 0;
    const bool low = safe ? g->static_start_low[a] : g->statically[a] == SIDE_LOW;
    const GLAY_Unit high = glay_unit_add(g->static_low[a], g->static_size[a], s->clamped);
    const GLAY_Unit edge = low ? g->static_low[a] : safe || g->statically[a] == SIDE_HIGH ? high : g->center[a];
    const GLAY_Unit from = g->static_start_low[a] ? glay_unit_sub(edge, g->static_low[a], s->clamped) : glay_unit_sub(high, edge, s->clamped);
    if ((glay_unit_cmp(from, e->static_part[0]) > 0 || glay_unit_cmp(from, glay_unit_zero()) <= 0) && glay_unit_cmp(from, e->static_part[1]) <= 0) {
      continue;
    }
    /* Where the container would start if it were whole, by the fragment the box was found in, and by the one the edge is in, which is that
       before a break for an edge at the break. */
    FoundList l = {NULL, 0, 0};
    GLAY_Unit start[2][2];
    bool known = false;
    GLAY_Result r = fragments_of(s, glay_step_allocator(step), builder, glay_box_parent(e->box), &l, error);
    GLAY_Unit above = glay_unit_zero(); /* the container's block-start border and padding */
    known = r == GLAY_OK && found_start(s, &l, e, a, g->static_start_low[a], start[0]);
    above = !known                   ? above
        : g->static_start_low[a] ? glay_unit_sub(g->static_low[a], start[0][a], s->clamped)
                                 : glay_unit_sub(start[0][a], glay_unit_add(g->static_low[a], g->static_size[a], s->clamped), s->clamped);
    for (size_t i = 0; known && i < l.count; i++) {
      if (!i || glay_unit_cmp(glay_fragment_consumed_block_size(l.items[i].f), glay_unit_add(from, above, s->clamped)) < 0) {
        whole_start(s, &l.items[i], a, g->static_start_low[a], start[1]);
      }
    }
    if (l.items) {
      glay_step_allocator(step)->free_fn(glay_step_allocator(step)->ctx, l.items);
    }
    if (r != GLAY_OK) {
      return r;
    }
    if (!known) {
      return s->refuse(s->user, e->box, "a positioned box that is aligned in a flex or grid container that breaks", "7.B4n", error);
    }
    for (int k = 0; k < 2; k++) {
      at[k] = glay_unit_add(at[k], glay_unit_sub(start[1][k], start[0][k], s->clamped), s->clamped);
    }
  }
  return GLAY_OK;
}

/* How many of the boxes that `e`, one that begins before its containing block, is in have no fragment here, from the innermost out. */
static GLAY_Result levels_ahead(GLAY_OofSolve * s, const GLAY_Allocator * a, const GLAY_FragmentBuilder * builder, const GLAY_Oof * e, size_t * out, GLAY_Error * error) {
  size_t have = 0;
  GLAY_Result r = GLAY_OK;
  for (*out = 0; r == GLAY_OK && !have && *out < e->ahead->count; *out += !have) {
    FoundList l = {NULL, 0, 0};
    r = fragments_of(s, a, builder, e->ahead->levels[*out].box, &l, error);
    have = l.count;
    if (l.items) {
      a->free_fn(a->ctx, l.items);
    }
  }
  return r;
}

/* The box begins before its containing block: put `*f`, its fragment at `*at`, in empty ones of the `count` innermost boxes it is in, which have none here,
   so that what they do to what is in them is done to it (their transforms, about where it begins, and their groups). `*in` is where it is in the
   outermost one, which is `*f` then, at `*at`. */
static GLAY_Result put_ahead(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_Oof * e, size_t count, const Geometry * g, const GLAY_Unit size[2], const GLAY_Unit at_whole[2],
    GLAY_Unit margins[2][2], GLAY_Fragment ** f, GLAY_LogicalOffset * at, GLAY_LogicalOffset * in, GLAY_Error * error) {
  const GLAY_Unit zero = glay_unit_zero(), start = glay_unit_sub(at->block_offset, e->cb_moved.block_offset, s->clamped);
  const GLAY_LogicalOffset shown = *at;
  const bool horizontal = inline_axis(&s->flow) == 0;
  bool used = false;
  for (size_t i = 0; i < count; i++) {
    const GLAY_AheadLevel * v = &e->ahead->levels[i];
    const GLAY_LogicalOffset own = {v->rect.offset.inline_offset, glay_unit_add(start, v->down, s->clamped)};
    const GLAY_LogicalOffset to = {glay_unit_sub(at->inline_offset, own.inline_offset, s->clamped), glay_unit_sub(at->block_offset, own.block_offset, s->clamped)};
    const GLAY_LogicalSize high = {v->rect.size.inline_size, zero};
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(v->box);
    GLAY_FragmentBuilder * b = NULL;
    GLAY_Fragment * made = NULL;
    GLAY_Result r;
    if (glay_box_anonymous(v->box) || !style || glay__box_table(v->box)->part != GLAY_TABLE_BOX_NONE) {
      continue;
    }
    if ((r = glay_fragment_builder_create(glay_step_allocator(step), v->box, &s->flow, &b, error)) != GLAY_OK) {
      return r;
    }
    if ((r = glay_fragment_builder_set_size(b, high, error)) == GLAY_OK && (r = glay_fragment_builder_set_part(b, GLAY_FRAGMENT_AHEAD, zero, error)) == GLAY_OK &&
        (r = glay_fragment_builder_add_child(b, *f, to, error)) == GLAY_OK) {
      GLAY_FragmentTransform m;
      GLAY_FragmentMotion motion;
      const GLAY_PhysicalRect all = {zero, zero, horizontal ? high.inline_size : zero, horizontal ? zero : high.inline_size};
      if (!used) {
        record_used(s, g, size, at_whole, margins, b, 0);
        used = true;
      }
      glay__fragment_builder_set_preserve_3d(b, gmark_css_computed_used_preserve_3d(style, false));
      if (glay__perspective_matrix(s->props, style, all.width, all.height, &all, m.m, s->clamped, error, &r)) {
        r = glay_fragment_builder_set_perspective(b, &m, error);
      }
      if (r == GLAY_OK && glay__transform_any(s->props, style) &&
          (r = glay__transform_matrix(s->props, style, all.width, all.height, &all, m.m, glay__motion_any(s->props, style) ? &motion : NULL, s->clamped, error)) == GLAY_OK &&
          !glay__motion_any(s->props, style)) {
        r = glay_fragment_builder_set_transform(b, &m, error);
      }
    }
    if (r != GLAY_OK) {
      glay_fragment_builder_discard(b);
      return r;
    }
    if ((r = glay_fragment_builder_finish(b, &made, error)) != GLAY_OK) {
      return r;
    }
    glay_fragment_unref(*f);
    *f = made;
    *at = own;
  }
  in->inline_offset = glay_unit_sub(shown.inline_offset, at->inline_offset, s->clamped);
  in->block_offset = glay_unit_sub(shown.block_offset, at->block_offset, s->clamped);
  return GLAY_OK;
}

/* What a box at `in` in a child of the holder let through, `list` from `had` on, is to be from the corner of that child. */
static GLAY_Result take_ahead(GLAY_OofSolve * s, const GLAY_Allocator * a, GLAY_OofList * list, size_t had, GLAY_LogicalOffset in, GLAY_Error * error) {
  for (size_t i = had; i < list->count; i++) {
    GLAY_Oof * e = &list->items[i];
    e->rect.offset.inline_offset = glay_unit_add(e->rect.offset.inline_offset, in.inline_offset, s->clamped);
    e->rect.offset.block_offset = glay_unit_add(e->rect.offset.block_offset, in.block_offset, s->clamped);
    if (e->ahead) {
      GLAY_Result r = glay__ahead_from(a, in, glay_unit_zero(), NULL, (GLAY_LogicalSize){glay_unit_zero(), glay_unit_zero()}, &e->ahead, s->clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

/* The box has been laid out: place it, and take what escapes it. */
static GLAY_Result place_box(GLAY_OofSolve * s, GLAY_ModeStep * step, GLAY_FragmentBuilder * builder, GLAY_OofList * list,
    const Geometry * g, const GLAY_LayoutResult * res, const GLAY_Unit size[2], const GLAY_Unit at[2],
    GLAY_Unit margins[2][2], GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  bool horizontal = inline_axis(&s->flow) == 0;
  GLAY_Unit width = horizontal ? s->holder.inline_size : s->holder.block_size;
  GLAY_Unit height = horizontal ? s->holder.block_size : s->holder.inline_size;
  GLAY_PhysicalRect p;
  GLAY_LogicalRect rect;
  GLAY_LogicalOffset in = {glay_unit_zero(), glay_unit_zero()};
  GLAY_Fragment * piece;
  size_t index, ahead = 0;
  bool wrapped;
  GLAY_Result r;
  if (list->items[s->next].ahead && (r = levels_ahead(s, glay_step_allocator(step), builder, &list->items[s->next], &ahead, error)) != GLAY_OK) {
    return r;
  }
  p.x = at[0];
  p.y = at[1];
  p.width = size[0];
  p.height = size[1];
  rect = glay__logical_in(&s->flow, width, height, &p, s->clamped);
  if (s->part) {
    /* part_box() made it for this box. (The rest is the whole box's, whose used values every fragment has.) */
    rect.offset = s->part_rect.offset;
    rect.size = glay_fragment_size_in(f, &s->flow);
  }
  if (s->part && list->items[s->next].inline_cb) {
    rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, list->items[s->next].cb_moved.inline_offset, s->clamped);
    rect.offset.block_offset = glay_unit_add(rect.offset.block_offset, list->items[s->next].cb_moved.block_offset, s->clamped);
  }
  if (s->part) {
    if ((r = physical(&s->flow, width, height, &rect, &p, s->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  index = glay__fragment_builder_child_count(builder);
  if (s->motion && glay__motion_any(s->props, g->style)) {
    if ((r = glay__fragment_place(f, glay_unit_to_px(p.x), glay_unit_to_px(p.y),
             glay__motion_through, glay__motion_place, s->motion, &piece, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    piece = glay_fragment_ref((GLAY_Fragment *)glay__mutable(f));
  }
  f = piece;
  r = ahead ? put_ahead(s, step, &list->items[s->next], ahead, g, size, at, margins, &piece, &rect.offset, &in, error) : GLAY_OK;
  wrapped = piece != f;
  f = glay_layout_result_fragment(res);
  r = r == GLAY_OK ? glay_fragment_builder_add_child(builder, piece, rect.offset, error) : r;
  glay_fragment_unref(piece);
  if (r == GLAY_OK && list->items[s->next].ahead) {
    const GLAY_Ahead * k = list->items[s->next].ahead;
    glay__fragment_builder_set_child_shift(builder, index, list->items[s->next].cb_moved.block_offset);
    glay__fragment_builder_set_child_within(builder, index, ahead < k->count ? k->levels[ahead].box : NULL);
  }
  if (r == GLAY_OK && glay_fragment_part(f) == GLAY_FRAGMENT_FIRST && (list->items[s->next].begun || list->items[s->next].every == GLAY_EVERY_HELD)) {
    glay__fragment_builder_set_child_again(builder, index);
  }
  if (r == GLAY_OK && !wrapped) {
    record_used(s, g, size, at, margins, builder, index);
  }
  if (r == GLAY_OK && list->items[s->next].of_legend && s->scrolls) {
    glay__fragment_builder_set_child_unscrolled(builder, index); /* only the content box scrolls */
  }
  if (r == GLAY_OK && list->items[s->next].inline_cb && list->items[s->next].sticky) {
    r = glay__fragment_builder_follow_inline(builder, index, list->items[s->next].sticky, error);
  }
  if (r == GLAY_OK && list->items[s->next].suppressed) {
    r = glay_fragment_builder_suppress_child(builder, index, error);
  }
  if (r != GLAY_OK ||
      (s->viewport && g->position == GLAY_POSITION_FIXED && !list->items[s->next].inline_cb &&
          (r = glay_fragment_builder_fix_child(builder, index, error)) != GLAY_OK) ||
      (r = s->took(s->user, &list->items[s->next], res, error)) != GLAY_OK) {
    return r;
  }
  {
    const size_t had = list->count;
    const bool of_legend = list->items[s->next].of_legend;
    const GLAY_Unit legend_room = list->items[s->next].legend_room;
    if ((r = glay__oof_take(glay_step_allocator(step), list, res, &s->flow, index, s->clamped, error)) != GLAY_OK ||
        (wrapped && (r = take_ahead(s, glay_step_allocator(step), list, had, in, error)) != GLAY_OK)) {
      return r;
    }
    for (size_t i = had; i < list->count; i++) { /* (what escapes a box in the legend is in it too) */
      list->items[i].of_legend = of_legend;
      list->items[i].legend_room = legend_room;
    }
    return list->count > had && s->escaped ? s->escaped(s->user, error) : GLAY_OK;
  }
}

static bool same_rect(const GLAY_LogicalRect * a, const GLAY_LogicalRect * b) {
  return glay_unit_cmp(a->offset.inline_offset, b->offset.inline_offset) == 0 && glay_unit_cmp(a->offset.block_offset, b->offset.block_offset) == 0 &&
      glay_unit_cmp(a->size.inline_size, b->size.inline_size) == 0 && glay_unit_cmp(a->size.block_size, b->size.block_size) == 0;
}

/* How often a box is told what is round it. */
#define TELLINGS 32

/* The box is laid out, and its place follows: what is round it there, where that is not what it was told, it is laid out around, which may
   move it again. */
static GLAY_Result tell(GLAY_OofSolve * s, GLAY_ModeStep * step, const GLAY_Box * box, const GLAY_LayoutResult * res, const GLAY_Unit size[2],
    const GLAY_Unit at[2], bool * again, GLAY_Error * error) {
  const bool horizontal = inline_axis(&s->flow) == 0;
  const GLAY_PhysicalRect p = {at[0], at[1], size[0], size[1]};
  const GLAY_LogicalRect rect = glay__logical_in(&s->flow, horizontal ? s->holder.inline_size : s->holder.block_size,
      horizontal ? s->holder.block_size : s->holder.inline_size, &p, s->clamped);
  GLAY_WrapContext * now = NULL;
  GLAY_Result r = s->wrap(s->user, box, &rect, &now, error);
  const bool moved = s->space.line_grid.active && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_LINE_GRID) &&
      glay__line_grid_next(&s->line, &s->lines, s->space.line_grid.offset, s->space.line_grid.end, &glay_layout_result_outputs(res)->snap,
          rect.offset.block_offset, rect.size.block_size, s->clamped);
  *again = false;
  if (r != GLAY_OK) {
    return r;
  }
  if ((moved || !glay__wrap_equal(now, s->told)) && !(s->once && s->tellings)) {
    if (moved && (r = glay__line_grid_again(s->lines_env, glay_step_limits(step), s->tellings, error)) != GLAY_OK) {
      glay__wrap_unref(now);
      return r;
    }
    /* (One that a line grid moves has an answer though this does not find it: css-line-grid-1, "Interacting with other alignments".) */
    if (s->tellings && !s->line.placed && same_rect(&rect, &s->kept)) {
      s->once = true;
      s->tellings = 0;
      glay__wrap_unref(now);
      glay__wrap_unref(s->told);
      s->told = NULL;
      s->space.wrap = NULL;
      *again = true;
      glay_step_layout(step, box, &s->space);
      return GLAY_OK;
    }
    if (++s->tellings <= TELLINGS) {
      if (glay__round_kept(s->tellings)) {
        s->kept = rect;
      }
      *again = true;
      glay__wrap_unref(s->told);
      s->told = now;
      s->space.wrap = now;
      if (moved) {
        s->space.line_grid.offset = s->line.line;
        s->space.line_grid.end = s->line.end;
      }
      glay_step_layout(step, box, &s->space);
      return GLAY_OK;
    }
    r = moved || s->line.placed ? s->refuse(s->user, box, "line-grid: a box whose place in its line grid does not settle", "7.Z9", error)
                                : s->refuse(s->user, box, "a box whose place in a wrapping context does not settle", "7.Z9", error);
  }
  glay__wrap_unref(now);
  /* The next box, or this one with other styles, is asked for with nothing first. */
  glay__wrap_unref(s->told);
  s->told = NULL;
  memset(&s->line, 0, sizeof s->line);
  s->tellings = 0;
  s->once = false;
  return r;
}

GLAY_Result glay__oof_run(GLAY_OofSolve * s, GLAY_ModeStep * step, GLAY_FragmentBuilder * builder, GLAY_OofList * list,
    bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  while (s->next < list->count) {
    const GLAY_Box * box;
    Geometry g;
    GLAY_Position position;
    if (!s->asked && s->begun != s->next + 1 && (r = glay__anchor_order(s, list, error)) != GLAY_OK) {
      return r;
    }
    box = list->items[s->next].box;
    if (list->items[s->next].done) {
      s->next++;
      continue;
    }
    position = glay__box_position(s->props, box);
    if (list->items[s->next].ahead && !list->items[s->next].inline_cb) {
      s->next++; /* the fragmented flow this is in places it */
      continue;
    }
    if (!list->items[s->next].inline_cb && !(position == GLAY_POSITION_FIXED ? s->fixed : s->absolute)) {
      s->next++; /* its containing block is further up */
      continue;
    }
    if (s->turn) {
      s->turn(s, &list->items[s->next]);
    }
    if (s->asked == 1) {
      const GLAY_MeasureResult * res = glay_step_child_measure(step);
      if (!res) {
        return internal(error, "An out-of-flow box answered a measure with no sizes");
      }
      s->absorb(s->user, glay_measure_result_deps(res));
      s->sizes.min_content = glay_measure_result_min_content(res);
      s->sizes.max_content = glay_measure_result_max_content(res);
      s->automatic = glay__measure_result_table_automatic(res);
      s->captions = glay__measure_result_table_captions(res);
      s->edges = glay__measure_result_table_edges(res);
      s->sized = true;
      *s->clamped = *s->clamped || glay_measure_result_clamped(res);
    }
    if (!s->asked && (r = close_open(s, step, builder, &list->items[s->next], error)) != GLAY_OK) {
      return r;
    }
    if (s->begun != s->next + 1 && (r = glay__fallback_begin(s, &list->items[s->next], builder, error)) != GLAY_OK) {
      return r;
    }
    if ((r = geometry(s, &list->items[s->next], builder, &g, error)) != GLAY_OK) {
      return r;
    }
    /* An option whose inset-modified containing block is negative is passed over (CSS Anchor Positioning 1, "determine
       position fallback styles"). */
    if (s->trying == GLAY_TRY_OPTION && !s->asked && g.negative) {
      bool again;
      if ((r = glay__fallback_next(s, &list->items[s->next], builder, &again, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (s->asked >= 2) {
      const GLAY_LayoutResult * res = glay_step_child_layout(step);
      GLAY_Unit size[2], at[2], margins[2][2];
      GLAY_OofFate fate = GLAY_OOF_HERE;
      bool fits;
      if (!res) {
        return internal(error, "An out-of-flow box answered with no layout");
      }
      s->absorb(s->user, glay_layout_result_deps(res));
      if (s->asked == 3) {
        memcpy(size, s->part_size, sizeof size);
        memcpy(at, s->part_at, sizeof at);
        memcpy(margins, s->part_margins, sizeof margins);
        fits = s->part_fits;
      }
      else {
        physical_size(glay_layout_result_fragment(res), &s->flow, &size[0], &size[1]);
        solve_box(s, &g, glay__box_position_state(box), size, at, margins, &fits);
      }
      if (s->wrap && s->asked == 2) {
        bool again;
        if ((r = tell(s, step, box, res, size, at, &again, error)) != GLAY_OK) {
          return r;
        }
        if (again) {
          *waiting = true;
          return GLAY_OK;
        }
      }
      if (s->asked == 2 && !fits && (s->trying == GLAY_TRY_CURRENT || s->trying == GLAY_TRY_OPTION)) {
        bool again;
        s->asked = 0;
        s->sized = false;
        if ((r = glay__fallback_next(s, &list->items[s->next], builder, &again, error)) != GLAY_OK) {
          return r;
        }
        if (again) {
          continue;
        }
      }
      if (s->part) {
        memcpy(s->part_size, size, sizeof size);
        memcpy(s->part_at, at, sizeof at);
        memcpy(s->part_margins, margins, sizeof margins);
        s->part_fits = fits;
        if ((r = part_box(s, step, builder, &list->items[s->next], &g, res, &fate, error)) != GLAY_OK) {
          return r;
        }
        if (fate == GLAY_OOF_ASKED) {
          s->asked = 3;
          *waiting = true;
          return GLAY_OK;
        }
      }
      if (fate == GLAY_OOF_AHEAD) {
        GLAY_Oof * e = &list->items[s->next];
        GLAY_LogicalRect from;
        const GLAY_LogicalRect cb = containing(s, e);
        if ((r = glay__oof_static_rect(e, builder, &from, s->clamped, error)) != GLAY_OK ||
            (r = glay__ahead_begin(glay_step_allocator(step), e, s->holder_box, &cb, &s->flow, &e->ahead, error)) != GLAY_OK) {
          return r;
        }
        e->rect = from;
        e->child = SIZE_MAX;
        e->inline_cb = e->cb_set = false;
        s->asked = 0;
        s->sized = false;
        s->next++;
        continue;
      }
      list->items[s->next].done = true;
      glay__fallback_commit(s, &list->items[s->next], fits, g.lost);
      if ((r = aligned_elsewhere(s, step, builder, &list->items[s->next], &g, size, at, margins, error)) != GLAY_OK) {
        return r;
      }
      if (fate == GLAY_OOF_HERE && (r = place_box(s, step, builder, list, &g, res, size, at, margins, error)) != GLAY_OK) {
        return r;
      }
      s->asked = 0;
      s->sized = false;
      s->next++;
      continue;
    }
    if ((r = ask(s, step, box, &g, error)) != GLAY_OK) {
      return r;
    }
    *waiting = true;
    return GLAY_OK;
  }
  return GLAY_OK;
}
