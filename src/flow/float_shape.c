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
 * The float area of a float in the tree (design.md §12, "Shapes"): shape_outside.h's geometry, given the box layout made of
 * the float and, for an image, the alpha the caller draws.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/styled.h>

#include "shape_outside.h"

#include <string.h>

/* The box's edges, physical, in the containing block's flow and its own. */
GLAY_Result glay__float_shape_box(const GLAY_FloatShapeAsk * ask, GLAY_ShapeBox * b, bool * clamped, GLAY_Error * error) {
  GMARK_CSS_Flow own = gmark_css_computed_flow(ask->style);
  GLAY_LogicalSize size = glay_fragment_size_in(ask->fragment, &own);
  GLAY_LogicalRect content;
  GLAY_Edges padding, border;
  GLAY_Result r;
  memset(b, 0, sizeof *b);
  b->flow = *ask->flow;
  b->margin_basis = ask->cb_inline;
  b->width = b->height = size.block_size;
  *(gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL ? &b->width : &b->height) = size.inline_size;
  glay__physical_edges(ask->flow, ask->margins->inline_start, ask->margins->inline_end, ask->margins->block_start,
      ask->margins->block_end, b->margin);
  if (glay__box_table(ask->box)->part == GLAY_TABLE_BOX_WRAPPER) {
    return GLAY_OK; /* the table's own border and padding are its grid box's (CSS Tables 3, 3.4) */
  }
  if ((r = glay__read_padding_border(ask->props, ask->style, &own, ask->cb_inline, &padding, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__physical_edges(&own, padding.inline_start, padding.inline_end, padding.block_start, padding.block_end, b->padding);
  glay__physical_edges(&own, border.inline_start, border.inline_end, border.block_start, border.block_end, b->border);
  if (glay__fragment_content(ask->fragment, &content)) {
    GLAY_Unit in[4];
    glay__physical_edges(&own, content.offset.inline_offset,
        glay_unit_sub(glay_unit_sub(size.inline_size, content.offset.inline_offset, clamped), content.size.inline_size, clamped),
        content.offset.block_offset,
        glay_unit_sub(glay_unit_sub(size.block_size, content.offset.block_offset, clamped), content.size.block_size, clamped), in);
    for (int side = 0; side < 4; side++) {
      b->gutter[side] = glay_unit_max_of(
          glay_unit_sub(glay_unit_sub(in[side], b->border[side], clamped), b->padding[side], clamped), glay_unit_zero());
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__box_shape(const GLAY_FloatShapeAsk * ask, const GLAY_ShapeBox * of, GLAY_ShapeContour ** out, bool * lacks, bool * clamped,
    GLAY_Error * error) {
  const GLAY_ShapeProps * props = &ask->props->shape;
  GLAY_ShapeKind kind = glay__shape_kind(props, ask->style);
  const uint8_t * alpha = NULL;
  uint32_t width = 0, height = 0;
  size_t stride = 0;
  bool valid = true, empty = false;
  GLAY_Result r;
  *out = NULL;
  *lacks = false;
  if (kind == GLAY_SHAPE_NONE) {
    return GLAY_OK;
  }
  if (kind == GLAY_SHAPE_IMAGE && !glay_styled_tree_has(ask->tree, GLAY_STYLED_CB_IMAGE_ALPHA)) {
    *lacks = true;
    return GLAY_OK;
  }
  if (kind == GLAY_SHAPE_GEOMETRY) {
    return glay__shape_create(ask->allocator, props, ask->style, of, clamped, out, error);
  }
  if (!glay__shape_image_size(of, ask->max_pixels, &width, &height)) {
    /* Nothing to draw into; whether there is an image still decides whether there is a shape. */
    empty = true;
    width = height = 1;
  }
  if ((r = ask->tree->image_alpha(ask->tree->user, (GLAY_Node)glay_box_node(ask->box), glay_box_pseudo(ask->box),
           glay__value_single(gmark_css_computed_root(ask->style, props->shape_outside)), width, height, &alpha, &stride, &valid,
           error)) != GLAY_OK ||
      !valid) {
    return r;
  }
  if (!alpha || stride < width) {
    glay__error_set(error, GLAY_ERR_INVALID, "The caller's image_alpha gave no alpha, or rows shorter than their width", "image_alpha");
    return GLAY_ERR_INVALID;
  }
  return glay__shape_create_image(ask->allocator, props, ask->style, of, alpha, empty ? 0 : width, empty ? 0 : height, stride, clamped, out, error);
}

GLAY_Result glay__float_shape(const GLAY_FloatShapeAsk * ask, GLAY_ShapeContour ** out, bool * lacks, bool * clamped, GLAY_Error * error) {
  GLAY_ShapeBox box;
  GLAY_Result r;
  *out = NULL;
  *lacks = false;
  if (glay__shape_kind(&ask->props->shape, ask->style) == GLAY_SHAPE_NONE) {
    return GLAY_OK;
  }
  return (r = glay__float_shape_box(ask, &box, clamped, error)) != GLAY_OK ? r : glay__box_shape(ask, &box, out, lacks, clamped, error);
}
