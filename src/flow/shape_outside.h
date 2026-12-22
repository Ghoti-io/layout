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
 * The float area `shape-outside` and `shape-margin` give a float (shape_outside.c; CSS Shapes 1): a contour built once
 * from the style and the box's used sizes, and what it leaves free beside a line. There is no layout in it. A float's
 * place, and which of its sides content wraps on, are its caller's.
 */

#ifndef GHOTI_IO_GLAY_SHAPE_OUTSIDE_H
#define GHOTI_IO_GLAY_SHAPE_OUTSIDE_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The properties a float's shape is read from, looked up once in the registry. */
typedef struct GLAY_ShapeProps {
  GMARK_CSS_Property_Id shape_outside, shape_margin;
  GMARK_CSS_Property_Id border_radius[4], corner_shape[4]; ///< By corner: top-left, top-right, bottom-right, bottom-left.
} GLAY_ShapeProps;

/** Look every property up; ::GLAY_ERR_INTERNAL naming one the registry lacks. */
GLAY_Result glay__shape_props_init(GLAY_ShapeProps * props, const GMARK_CSS_Registry * registry, GLAY_Error * error);

/** What a computed `shape-outside` is. */
typedef enum GLAY_ShapeKind {
  GLAY_SHAPE_NONE = 0, ///< `none`: the float area is the margin box.
  GLAY_SHAPE_GEOMETRY, ///< A basic shape, a `<shape-box>` or both: glay__shape_create() builds it.
  GLAY_SHAPE_IMAGE     ///< An `<image>`, whose shape is in its alpha channel: not built here.
} GLAY_ShapeKind;

GLAY_ShapeKind glay__shape_kind(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style);

/** A box's used sizes, physical (sides by ::GMARK_CSS_Side), and what its shape is asked in. */
typedef struct GLAY_ShapeBox {
  GLAY_Unit width, height;                    ///< Its border box.
  GLAY_Unit margin[4], border[4], padding[4];
  GLAY_Unit margin_basis; ///< The inline size of its containing block, which a percentage `shape-margin` is of.
  GMARK_CSS_Flow flow; ///< The containing block's: the lines beside the float run in it, and its block axis is asked along.
} GLAY_ShapeBox;

/** Build the float area of a box whose `shape-outside` is ::GLAY_SHAPE_GEOMETRY. `*clamped` is set when a value was. The
    contour (space.h) has one reference, dropped with glay__shape_unref(). */
GLAY_Result glay__shape_create(const GLAY_Allocator * allocator, const GLAY_ShapeProps * props,
    const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box, bool * clamped, GLAY_ShapeContour ** out,
    GLAY_Error * error);

/** Take a reference; returns `contour`. NULL is accepted and returned. */
GLAY_ShapeContour * glay__shape_ref(GLAY_ShapeContour * contour);

/** Drop a reference, freeing the contour with the last (NULL is allowed). */
void glay__shape_unref(GLAY_ShapeContour * contour);

/** The room a float area leaves inside the margin box over a band of block positions. */
typedef struct GLAY_ShapeRoom {
  /** The float area reaches the band. When not, the float holds no content there, and each room is the margin box's
      inline size. */
  bool any;
  GLAY_Unit line_left; ///< From the margin box's line-left edge to the float area: what content before a right float gains.
  GLAY_Unit line_right; ///< From the float area to the margin box's line-right edge: what content after a left float gains.
  size_t steps;         ///< The work the answer took (a bounded number: see shape_outside.c).
} GLAY_ShapeRoom;

/**
 * The room over the block positions from `start` to `end`, measured from the margin box's block-start edge in the flow's
 * block direction; line-left and line-right are the flow's, whatever its `direction`.
 *
 * The band is open: a float area that only touches one of its ends is not in it. With `end` not after `start` it is the
 * one position `start`, which an area starting there is in and one ending there is not. Each room is that of the exact
 * geometry, snapped to 2^-20 px as a length is and rounded down to 1/64 px.
 *
 * Each side is searched in at most 4096 steps, and its margin box edge, where the outline passes it, in as many again.
 * A search that runs out takes the bounding boxes of what it has not looked at (or the hull of a curve's part) for the
 * area itself, and an edge it could not settle for a covered one. So the room is then at most the exact one: less by as
 * much as those boxes stand out past the outline, down to none at the worst. `any` may be true for a band that the area
 * comes near and does not reach; it is never false for one it does.
 */
GLAY_ShapeRoom glay__shape_room(const GLAY_ShapeContour * contour, GLAY_Unit start, GLAY_Unit end);

/** The number of pieces the contour is held as (for the tests' bounds). */
size_t glay__shape_pieces(const GLAY_ShapeContour * contour);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_SHAPE_OUTSIDE_H
