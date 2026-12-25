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
#include "outline.h"
#include "shape_image.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Look every property up; ::GLAY_ERR_INTERNAL naming one the registry lacks. */
GLAY_Result glay__shape_props_init(GLAY_ShapeProps * props, const GMARK_CSS_Registry * registry, GLAY_Error * error);

/** What a computed `shape-outside` is. */
typedef enum GLAY_ShapeKind {
  GLAY_SHAPE_NONE = 0, ///< `none`: the float area is the margin box.
  GLAY_SHAPE_GEOMETRY, ///< A basic shape, a `<shape-box>` or both: glay__shape_create() builds it.
  GLAY_SHAPE_IMAGE     ///< An `<image>`: glay__shape_create_image() builds it from its alpha.
} GLAY_ShapeKind;

/** Whether a computed `shape-outside` or `shape-inside` that is no keyword of its own is an `<image>`. */
bool glay__shape_value_image(const GMARK_CSS_Value * v);

/** What `shape-outside` names. */
GLAY_ShapeKind glay__shape_kind(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style);

/** A box's used sizes, physical (sides by ::GMARK_CSS_Side), and what its shape is asked in. */
typedef struct GLAY_ShapeBox {
  GLAY_Unit width, height;                    ///< Its border box.
  GLAY_Unit margin[4], border[4], padding[4];
  GLAY_Unit gutter[4];    ///< What scrollbars take between its border and its padding box.
  GLAY_Unit margin_basis; ///< The inline size of its containing block, which a percentage `shape-margin` is of.
  GMARK_CSS_Flow flow; ///< The containing block's: the lines beside the float run in it, and its block axis is asked along.
} GLAY_ShapeBox;

/** Build the float area of a box whose `shape-outside` is ::GLAY_SHAPE_GEOMETRY. `*clamped` is set when a value was. The
    contour (space.h) has one reference, dropped with glay__shape_unref(). */
GLAY_Result glay__shape_create(const GLAY_Allocator * allocator, const GLAY_ShapeProps * props,
    const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box, bool * clamped, GLAY_ShapeContour ** out,
    GLAY_Error * error);

/**
 * How many pixels across and down to draw the image of a box whose `shape-outside` is ::GLAY_SHAPE_IMAGE: one to a CSS px of
 * its content box, which it is drawn into as a replaced element of that size would be; fewer, each standing for more, where
 * that is above `most` pixels. False when the content box is empty: the float area is then empty too, and
 * glay__shape_create_image() takes no pixels.
 */
bool glay__shape_image_size(const GLAY_ShapeBox * box, uint64_t most, uint32_t * width, uint32_t * height);

/** As glay__shape_create(), from the image's alpha drawn `width` by `height` pixels large, `stride` bytes to a row; it is
    not kept. */
GLAY_Result glay__shape_create_image(const GLAY_Allocator * allocator, const GLAY_ShapeProps * props,
    const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box, const uint8_t * alpha, uint32_t width, uint32_t height,
    size_t stride, bool * clamped, GLAY_ShapeContour ** out, GLAY_Error * error);

/**
 * The area of an initial letter whose glyphs' outline lines go round (`initial-letter-wrap: all`), in a margin box `width` by `height` px:
 * `count` bands of equal height from its top, in each of which it reaches `reach` px from the box's line-left edge, or from the other one
 * where `right`.
 */
GLAY_Result glay__shape_create_bands(const GLAY_Allocator * allocator, double width, double height, const double * reach, size_t count,
    bool right, GLAY_ShapeContour ** out, GLAY_Error * error);

/** The `corner-shape` of each corner of `style` that has radii (its `K`; 1, round, for one that has none). True when one
    is not round. */
bool glay__shape_corners_shaped(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, double radii[4][2],
    double k[4], GLAY_Result * result, GLAY_Error * error);

/** Add the border contour path of `box` with no insets (CSS Borders 4) as lines, clockwise from the left end of its top
    side, and closed. `radii` are by corner, horizontal and vertical, and are reduced so that no two corners overlap. */
GLAY_Result glay__shape_box_outline(GLAY_Outline * p, const GLAY_OutlineRect * box, double radii[4][2], const double k[4],
    GLAY_Error * error);

/** What glay__float_shape() reads of a float that is laid out. */
typedef struct GLAY_FloatShapeAsk {
  const GLAY_Allocator * allocator;
  const GLAY_FlowProps * props;
  const GLAY_StyledTree * tree;
  uint64_t max_pixels;           ///< The limits' `max_shape_pixels`.
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  const GLAY_Fragment * fragment; ///< Its border box (for glay__float_shape()).
  const GLAY_Edges * margins;     ///< Its used margins, in `flow`.
  const GMARK_CSS_Flow * flow;    ///< Its containing block's.
  GLAY_Unit cb_inline;            ///< And the inline size of that.
} GLAY_FloatShapeAsk;

/** The box itself, as its shape's reference boxes are found in it. */
GLAY_Result glay__float_shape_box(const GLAY_FloatShapeAsk * ask, GLAY_ShapeBox * box, bool * clamped, GLAY_Error * error);

/**
 * The float area of a float, from its style: `*out` is a reference, or NULL for the margin box, which `none` is and an image
 * that is not valid. The alpha of an image is asked of the tree's `image_alpha`; without that callback `*lacks` is set, and
 * the caller refuses the box. Only lines go by the area: other floats and formatting contexts keep to the margin box.
 */
GLAY_Result glay__float_shape(const GLAY_FloatShapeAsk * ask, GLAY_ShapeContour ** out, bool * lacks, bool * clamped, GLAY_Error * error);

/** The same for a box whose edges are `of`, whatever `fragment` and `margins` are: an initial letter's, which has no fragment yet. */
GLAY_Result glay__box_shape(const GLAY_FloatShapeAsk * ask, const GLAY_ShapeBox * of, GLAY_ShapeContour ** out, bool * lacks, bool * clamped,
    GLAY_Error * error);

/** One edge of an outline, in the coordinates of a margin box as its lines see it: along the line from its line-left edge, and in the
    block direction from its block-start edge. `y0` is not after `y1`; `up`: the outline runs the other way. */
typedef struct GLAY_ShapeEdge {
  double x0, y0, x1, y1;
  bool up;
} GLAY_ShapeEdge;

/** How far a chord may be from the curve it is held for, px: a sixteenth of a unit, since along a line that all but touches the curve it is off by more. */
#define GLAY_SHAPE_CHORD (GLAY_UNIT_LEAST_PX / 16)

/** An outline as straight edges, each curve as chords that are off it by ::GLAY_SHAPE_CHORD at most. */
typedef struct GLAY_ShapeEdges {
  GLAY_ShapeEdge * edge; ///< Allocated with the allocator given; the caller frees it.
  size_t count;
  bool even_odd;         ///< What is inside by the even-odd rule; else by the winding number, `up` counting against it.
  bool none;             ///< The value is no shape (a path that cannot be read).
  bool parted;           ///< Each edge is known to have what is inside on one side of it alone, as an image's have.
} GLAY_ShapeEdges;

/** The most edges an outline may have: more is ::GLAY_ERR_LIMIT. */
#define GLAY_SHAPE_EDGES_MAX ((size_t)1 << 20)

/** The outline of `v`, a basic shape, a box or both, for `box`: of its content box where `content` and the value names no box, else of its
    margin box. Nothing is clipped. */
GLAY_Result glay__shape_edges(const GLAY_Allocator * a, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, const GMARK_CSS_Value * v, bool content, GLAY_ShapeEdges * out, bool * clamped, GLAY_Error * error);

/** The alpha of an image drawn over the content box of `box` (glay__shape_image_size()) as rows of pixels in the coordinates of its edges
    (GLAY_ShapeEdge), with the threshold of `style` and no margin. */
void glay__shape_pixels(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box,
    const uint8_t * alpha, uint32_t width, uint32_t height, size_t stride, GLAY_ShapePixels * out);

/** The content box of `box` in the coordinates of its edges (GLAY_ShapeEdge). */
GLAY_LogicalRect glay__shape_content(const GLAY_ShapeBox * box, bool * clamped);

/** The used `shape-margin` of a box, px, a percentage being of `basis`. */
GLAY_Result glay__shape_margin(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit basis, double * out,
    bool * clamped, GLAY_Error * error);

/** And its used `shape-padding`. */
GLAY_Result glay__shape_padding(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit basis, double * out,
    bool * clamped, GLAY_Error * error);

/** Whether two contours are the same area, found the same way. NULL is the same as NULL alone. */
bool glay__shape_equal(const GLAY_ShapeContour * a, const GLAY_ShapeContour * b);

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
 * one position `start`: an area that starts there is in it, but not at the margin box's own edge (CSS 2, 9.5: a line is beside a
 * float where it is "below the top margin edge of the float"), nor where only an edge of a `polygon()` touches it; one that ends
 * there is not. The area is clipped to the margin box: one wholly past an edge of it reaches that edge, so that content on the other
 * side keeps out of the whole box. The ends of the area are those of the exact geometry, as lengths from the margin box's
 * line-left edge: snapped to 2^-20 px and rounded down to 1/64 px, as in the pinned browsers.
 *
 * Each side is searched in at most 4096 steps. A search that runs out takes the bounding boxes of what it has not looked at (or the
 * hull of a curve's part) for the area itself. So the room is then at most the exact one: less by as much as those boxes stand out
 * past the outline, down to none at the worst. `any` may be true for a band that the area comes near and does not reach; it is
 * never false for one it does.
 */
GLAY_ShapeRoom glay__shape_room(const GLAY_ShapeContour * contour, GLAY_Unit start, GLAY_Unit end);

/** The number of pieces, or of runs of an image's rows, the contour is held as (for the tests' bounds). */
size_t glay__shape_pieces(const GLAY_ShapeContour * contour);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_SHAPE_OUTSIDE_H
