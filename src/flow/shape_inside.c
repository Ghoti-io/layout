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
 * `shape-inside` and `shape-padding` (CSS Shapes 2): the shape a box's lines are held in, built once the box's size is known
 * and handed to the boxes in its block formatting context (wrap.h).
 *
 * "The exclusion areas are defined by subtracting the shape from the element's content area", and they are in its wrapping
 * context, so they shorten lines and move floats, and blocks go where they went. Below the content area nothing is excluded:
 * "overflow continues outside the rectangular bounds of the element".
 *
 * A box of a definite height has its content area before its content is laid out. One of an automatic height has not:
 * - Where the shape is the same whatever the height is, the content area ends where the shape does at the latest: "an auto-sized
 *   element should use the shape as a constraint in determining its maximum size".
 * - Where it is not, the box is laid out with no shape for its height, and then once more with that height held and the shape
 *   in it.
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "block_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"
#include "shape_outside.h"
#include "wrap.h"

#include <ghoti.io/math/basic.h>

#include <string.h>

typedef enum InsideKind { INSIDE_NONE, INSIDE_SHAPE, INSIDE_IMAGE } InsideKind;

/* What `shape-inside` is: the value its shape is of, and whether that is `shape-outside`'s. `auto` is the content box, which excludes
   nothing; nor does `display` (CSS Round Display 1): the environment names a viewport that is wholly in the display. */
static InsideKind inside_kind(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Value ** value,
    bool * outside) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->shape.shape_inside) : NULL;
  *value = v;
  *outside = false;
  if (!v || glay__is_keyword(v, "auto") || glay__is_keyword(v, "display")) {
    return INSIDE_NONE;
  }
  if (glay__is_keyword(v, "outside-shape")) {
    GLAY_ShapeKind kind = glay__shape_kind(&props->shape, style);
    *value = gmark_css_computed_root(style, props->shape.shape_outside);
    *outside = true;
    return kind == GLAY_SHAPE_NONE ? INSIDE_NONE : kind == GLAY_SHAPE_IMAGE ? INSIDE_IMAGE : INSIDE_SHAPE;
  }
  return glay__shape_value_image(v) ? INSIDE_IMAGE : INSIDE_SHAPE;
}

bool glay__shape_inside_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v;
  bool outside;
  return inside_kind(props, style, &v, &outside) != INSIDE_NONE;
}

/* "Applies To: block-level elements": not an atomic inline, nor a part of a table; the table itself has no lines of its own. */
static bool applies(const BlockLocal * l) {
  const GLAY_BlockModeData * data = l->data;
  return !data->anonymous && !data->atomic && !data->embedded && !data->wrapper && !data->math && !l->cell &&
      glay__block_styled(data, l->box) && glay__box_table(l->box)->part == GLAY_TABLE_BOX_NONE;
}

/* The box's edges with `height` for its scrollport's content box, in its own flow, which its lines run in. */
static GLAY_Result shape_box(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_Unit height, GLAY_ShapeBox * b, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  GLAY_Margin is, ie, bs, be;
  GLAY_Unit block;
  GLAY_Result r = glay__box_read_margins(l->data->props, l->box, style, &l->flow, l->margin_basis, &is, &ie, &bs, &be, &l->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if ((is.is_auto || ie.is_auto) && !l->flex_item && !l->orthogonal && !glay__box_out_of_flow(l->box) &&
      space->available_inline.kind == GLAY_SIZE_DEFINITE) {
    /* In flow, `auto` margins take the rest of the containing block's inline size (CSS 2 §10.3.3). */
    GLAY_Unit rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(space->available_inline.value, l->inline_size, &l->clamped), is.value, &l->clamped),
        ie.value, &l->clamped);
    rest = glay_unit_max_of(rest, glay_unit_zero());
    if (is.is_auto && ie.is_auto) {
      is.value = glay_unit_mul_div(rest, 1, 2, GLAY_ROUND_ZERO, &l->clamped);
      ie.value = glay_unit_sub(rest, is.value, &l->clamped);
    }
    else if (is.is_auto) {
      is.value = rest;
    }
    else {
      ie.value = rest;
    }
  }
  memset(b, 0, sizeof *b);
  b->flow = l->flow;
  b->margin_basis = l->margin_basis;
  block = glay_unit_add(glay_unit_add(glay_unit_add(l->brk.starts[1], l->padding.block_end, &l->clamped),
                            glay_unit_add(l->brk.starts[0], l->border.block_end, &l->clamped), &l->clamped),
      glay_unit_add(height, l->gutter_block, &l->clamped), &l->clamped);
  b->width = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? l->inline_size : block;
  b->height = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? block : l->inline_size;
  glay__physical_edges(&l->flow, is.value, ie.value, bs.value, be.value, b->margin);
  glay__physical_edges(&l->flow, l->padding.inline_start, l->padding.inline_end, l->brk.starts[1], l->padding.block_end, b->padding);
  /* (The box's inline-axis gutters are counted with its borders.) */
  glay__physical_edges(&l->flow, glay_unit_sub(l->border.inline_start, l->gutter.inline_start, &l->clamped),
      glay_unit_sub(l->border.inline_end, l->gutter.inline_end, &l->clamped), l->brk.starts[0], l->border.block_end, b->border);
  glay__physical_edges(&l->flow, l->gutter.inline_start, l->gutter.inline_end, l->gutter.block_start, l->gutter.block_end, b->gutter);
  return GLAY_OK;
}

/* The outline for `height`; `*none` where the value turns out to be no shape, and the property to be `auto`. */
static GLAY_Result outline(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_Unit height, GLAY_ShapeBox * b, GLAY_ShapeEdges * out,
    bool * none, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_StyledTree * tree = l->data->inl ? l->data->inl->tree : NULL;
  const GMARK_CSS_Value * v;
  const uint8_t * alpha = NULL;
  uint32_t width = 0, tall = 0;
  size_t stride = 0;
  bool outside, valid = true;
  InsideKind kind = inside_kind(props, style, &v, &outside);
  GLAY_ShapePixels pixels;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  *none = false;
  if ((r = shape_box(space, l, height, b, error)) != GLAY_OK) {
    return r;
  }
  if (kind == INSIDE_SHAPE) {
    r = glay__shape_edges(l->allocator, &props->shape, style, b, v, !outside, out, &l->clamped, error);
    *none = r == GLAY_OK && out->none;
    return r;
  }
  if (!tree || !glay_styled_tree_has(tree, GLAY_STYLED_CB_IMAGE_ALPHA)) {
    *none = true;
    return glay__block_refusal_add(l->allocator, l, l->box, "shape-inside: an image, with no image_alpha callback in the styled tree", "-", error);
  }
  if (!glay__shape_image_size(b, l->floats.limits->max_shape_pixels, &width, &tall)) {
    return GLAY_OK; /* an empty content box, and nothing in it */
  }
  if ((r = tree->image_alpha(tree->user, (GLAY_Node)glay_box_node(l->box), glay_box_pseudo(l->box), glay__value_single(v), width, tall, &alpha,
           &stride, &valid, error)) != GLAY_OK) {
    return r;
  }
  if (!valid) {
    *none = true;
    return GLAY_OK;
  }
  if (!alpha || stride < width) {
    return glay__block_fail(error, GLAY_ERR_INVALID, "The caller's image_alpha gave no alpha, or rows shorter than their width", "image_alpha");
  }
  glay__shape_pixels(&props->shape, style, b, alpha, width, tall, stride, &pixels);
  return glay__wrap_pixels(l->allocator, &pixels, out, error);
}

static bool same_edges(const GLAY_ShapeEdges * a, const GLAY_ShapeEdges * b) {
  if (a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    const GLAY_ShapeEdge * p = &a->edge[i];
    const GLAY_ShapeEdge * q = &b->edge[i];
    if (p->x0 != q->x0 || p->y0 != q->y0 || p->x1 != q->x1 || p->y1 != q->y1) {
      return false;
    }
  }
  return true;
}

/* The shape for `height`, and where its coordinates are. */
static GLAY_Result build(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_Unit height, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  BlockWrap * w = &l->wrap;
  GLAY_WrapWork work = {0, l->floats.limits->max_shape_steps};
  const GMARK_CSS_Value * v;
  double margin = 0, padding = 0;
  GLAY_ShapeEdges edges;
  GLAY_ShapeBox b;
  bool none, outside;
  GLAY_Result r = outline(space, l, height, &b, &edges, &none, error);
  if (r != GLAY_OK || none) {
    l->allocator->free_fn(l->allocator->ctx, edges.edge);
    return r;
  }
  (void)inside_kind(props, style, &v, &outside);
  if ((!outside || (r = glay__shape_margin(&props->shape, style, l->margin_basis, &margin, &l->clamped, error)) == GLAY_OK) &&
      (r = glay__shape_padding(&props->shape, style, l->margin_basis, &padding, &l->clamped, error)) == GLAY_OK) {
    r = glay__wrap_shape_create(l->allocator, &edges, margin, padding, &work, &w->shape, error);
  }
  l->allocator->free_fn(l->allocator->ctx, edges.edge);
  w->inset = glay__shape_content(&b, &l->clamped).offset;
  w->height = height;
  return r;
}

void glay__block_wrap_resume(GLAY_ModeStep * step, BlockLocal * l) {
  BlockBreakData was;
  if (glay__block_break_was(step, &was) && was.hold > 0) {
    l->wrap.held = true;
    l->wrap.hold = glay_unit_from_raw(was.hold, NULL);
  }
}

/* The content box of this fragment starts so much further down the shape. */
static void goes_on(BlockLocal * l) {
  BlockWrap * w = &l->wrap;
  if (l->brk.from) {
    const GLAY_Unit laid = glay_unit_from_raw(l->brk.was.laid, NULL);
    w->inset.block_offset = glay_unit_add(w->inset.block_offset, laid, &l->clamped);
    w->height = glay_unit_max_of(glay_unit_sub(w->height, laid, &l->clamped), glay_unit_zero());
  }
}

/* The shape is made once the block size of the content is known, that of all of it: this pass is in no fragmentainer. */
static void shape_waits(BlockLocal * l) {
  l->wrap.waits = true;
  l->brk.on = false;
}

GLAY_Result glay__block_wrap_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockWrap * w = &l->wrap;
  GLAY_ShapeBox b;
  GLAY_ShapeEdges one, two;
  const GMARK_CSS_Value * v;
  bool none = false, same, outside;
  double end = 0;
  GLAY_Unit past = glay_unit_from_px_int(1000, NULL);
  GLAY_Result r;
  w->keeps = glay__wrap_held(space->wrap, &w->keep);
  /* A box with exclusions is first laid out without what is round it, which is known from a laying before. Were it found out anew each
     time, by a laying with all but its own, the boxes nested in it would be asked about each choice of the contexts round them. */
  l->excl.bare = l->excl.bare || (!l->excl.looked && !l->excl.set.count && glay__box_excludes(l->box) &&
      (space->wrap || (applies(l) && glay__shape_inside_on(l->data->props, glay__block_style_of(l->box)))));
  if (l->excl.bare) {
    return GLAY_OK;
  }
  if (!w->keeps) {
    w->now = glay__wrap_ref(space->wrap);
  }
  else {
    const GLAY_LogicalOffset here = {glay_unit_zero(), glay_unit_zero()};
    if ((r = glay__wrap_from(l->allocator, space->wrap, here, &w->now, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!applies(l) || !glay__shape_inside_on(l->data->props, glay__block_style_of(l->box))) {
    return GLAY_OK;
  }
  if (l->brk.from && glay_break_token_ended(l->brk.from)) {
    return GLAY_OK; /* what overflows the box is below its shape */
  }
  /* The shape is of the box whole, and each fragment has the part of it that its own part of the content box is
     (`box-decoration-break: slice`: "as if ... laid out ... then broken"). */
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    r = build(space, l, l->brk.on ? l->brk.whole[0] : l->content_block.value, error);
    goes_on(l);
    return r;
  }
  if (w->held) {
    r = build(space, l, w->hold, error);
    goes_on(l);
    return r;
  }
  if (inside_kind(l->data->props, glay__block_style_of(l->box), &v, &outside) == INSIDE_IMAGE) {
    shape_waits(l); /* it is drawn over the content box */
    return GLAY_OK;
  }
  if ((r = outline(space, l, glay_unit_zero(), &b, &one, &none, error)) != GLAY_OK || none) {
    l->allocator->free_fn(l->allocator->ctx, one.edge);
    return r;
  }
  r = outline(space, l, past, &b, &two, &none, error);
  same = r == GLAY_OK && same_edges(&one, &two);
  l->allocator->free_fn(l->allocator->ctx, one.edge);
  l->allocator->free_fn(l->allocator->ctx, two.edge);
  if (r != GLAY_OK) {
    return r;
  }
  if (!same) {
    shape_waits(l);
    return GLAY_OK;
  }
  if ((r = build(space, l, glay_unit_zero(), error)) != GLAY_OK) {
    return r;
  }
  if (glay__wrap_shape_end(w->shape, &end)) {
    (void)glay_unit_from_px(end, &w->height, &l->clamped);
    w->height = glay_unit_max_of(glay_unit_sub(w->height, w->inset.block_offset, &l->clamped), glay_unit_zero());
  }
  goes_on(l);
  w->ends = true;
  w->end = w->height;
  /* The content area is no higher than its max, and one the min makes higher has no shape in the rest. */
  if (l->has_max) {
    w->height = glay_unit_min_of(w->height, glay_unit_max_of(glay_unit_sub(l->max_block, l->gutter_block, &l->clamped), glay_unit_zero()));
  }
  w->height = glay_unit_max_of(w->height, glay_unit_sub(l->min_block, l->gutter_block, &l->clamped));
  return GLAY_OK;
}

GLAY_WrapContext * glay__block_wrap_at(BlockLocal * l, const GLAY_LogicalRect * content) {
  BlockWrap * w = &l->wrap;
  GLAY_LogicalOffset origin;
  GLAY_LogicalRect rect = *content;
  GLAY_WrapContext * made = NULL;
  GLAY_Result r = GLAY_OK;
  if (!w->shape && !l->excl.set.count) {
    return w->now;
  }
  if (w->own && glay_unit_cmp(w->at.inline_offset, content->offset.inline_offset) == 0 &&
      glay_unit_cmp(w->at.block_offset, content->offset.block_offset) == 0) {
    return w->own;
  }
  if (w->shape) {
    origin.inline_offset = glay_unit_sub(content->offset.inline_offset, w->inset.inline_offset, &l->clamped);
    origin.block_offset = glay_unit_sub(content->offset.block_offset, w->inset.block_offset, &l->clamped);
    rect.size.block_size = w->height;
    r = glay__wrap_create(l->allocator, w->now, w->shape, origin, &rect, &made, NULL);
  }
  if (r == GLAY_OK && l->excl.set.count) {
    GLAY_WrapContext * outer = made;
    r = glay__wrap_set_context(l->data->props, &l->excl.set, &l->floats.frame, outer ? outer : w->now, &made, NULL);
    glay__wrap_unref(outer);
  }
  if (r != GLAY_OK) {
    w->lost = r; /* (glay__block_wrap_end() says so) */
    return w->now;
  }
  glay__wrap_unref(w->own);
  w->own = made;
  w->at = content->offset;
  return made;
}

GLAY_WrapContext * glay__block_wrap_moved(BlockLocal * l, GLAY_WrapContext * wrap) {
  BlockWrap * w = &l->wrap;
  const GLAY_LogicalOffset at = {glay_unit_zero(), l->lines.shifted};
  GLAY_Result r;
  if (!wrap || w->shape || glay_unit_cmp(at.block_offset, glay_unit_zero()) == 0) {
    return wrap;
  }
  if (w->view_of != wrap) {
    glay__wrap_unref(w->view);
    w->view = w->view_of = NULL;
    if ((r = glay__wrap_from(l->allocator, wrap, at, &w->view, NULL)) != GLAY_OK) {
      w->lost = r;
      return wrap;
    }
    w->view_of = wrap;
  }
  return w->view;
}

GLAY_Result glay__block_wrap_end(BlockLocal * l, GLAY_Error * error) {
  return l->wrap.lost == GLAY_OK ? GLAY_OK : glay__block_fail(error, l->wrap.lost, "Out of memory building what text wraps around", "wrap-flow");
}

GLAY_Unit glay__block_wrap_content(BlockLocal * l, GLAY_Unit content) {
  return l->wrap.ends ? glay_unit_min_of(content, l->wrap.end) : content;
}

bool glay__block_wrap_holds(BlockLocal * l, GLAY_Unit block_size) {
  BlockWrap * w = &l->wrap;
  if (!w->waits) {
    return false;
  }
  w->hold = glay_unit_sub(glay_unit_sub(glay_unit_sub(block_size, glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped), &l->clamped),
                              glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped),
      l->gutter_block, &l->clamped);
  w->hold = glay_unit_max_of(w->hold, glay_unit_zero());
  w->again = true;
  return true;
}

void glay__block_wrap_free(BlockLocal * l) {
  BlockWrap * w = &l->wrap;
  glay__wrap_unref(w->now);
  glay__wrap_unref(w->view);
  glay__wrap_unref(w->own);
  glay__wrap_unref(w->child);
  glay__wrap_shape_unref(w->shape);
  memset(w, 0, sizeof *w);
}
