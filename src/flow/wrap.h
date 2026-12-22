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
 * Library-internal: what lines keep out of besides the floats (the wrapping context of CSS Exclusions 1), for the boxes whose
 * `shape-inside` holds them (CSS Shapes 2): the outline of the area lines may be in, held by its edges, and the stretches it
 * leaves over a band of block positions. shape_inside.c makes one from a box's style; inline_float.c asks.
 *
 * What is held is the boundary of the area, so a stretch of the band that no edge reaches over the band's whole height is
 * wholly in the area or wholly out of it, and which of the two is found at one position in it. `shape-padding` moves no edge:
 * a line keeps that far from each, which is what lies in the area whose every point is that far inside. Both are exact, but
 * that a curve is held by chords GLAY_SHAPE_CHORD from it at most.
 */

#ifndef GHOTI_IO_GLAY_WRAP_H
#define GHOTI_IO_GLAY_WRAP_H

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include "shape_image.h"
#include "shape_outside.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The area of one box, in the coordinates of its margin box as its lines see it (GLAY_ShapeEdge): immutable, with references. */
typedef struct GLAY_WrapShape GLAY_WrapShape;

/** Work counted, and how much there may be: more is ::GLAY_ERR_LIMIT naming `max_shape_steps`. */
typedef struct GLAY_WrapWork {
  uint64_t steps, most;
} GLAY_WrapWork;

/**
 * The area inside `edges`, grown by `margin` (`shape-margin`), for lines that keep `padding` (`shape-padding`) from its edge.
 * Both are px and not negative. The edges are not kept.
 */
GLAY_Result glay__wrap_shape_create(const GLAY_Allocator * a, const GLAY_ShapeEdges * edges, double margin, double padding, GLAY_WrapWork * work,
    GLAY_WrapShape ** out, GLAY_Error * error);

GLAY_WrapShape * glay__wrap_shape_ref(GLAY_WrapShape * shape);
void glay__wrap_shape_unref(GLAY_WrapShape * shape);

/** The furthest its area reaches in the block direction; false for an empty one. */
bool glay__wrap_shape_end(const GLAY_WrapShape * shape, double * end);

/** The outline of an image's pixels whose alpha is above the threshold (`pixels->margin` is not read). */
GLAY_Result glay__wrap_pixels(const GLAY_Allocator * a, const GLAY_ShapePixels * pixels, GLAY_ShapeEdges * out, GLAY_Error * error);

/**
 * `parent` (NULL: nothing) and besides, out of `shape` where that does not cover `rect`: the content box in the context, at `origin`
 * of which the shape's coordinates start. "The exclusion areas are defined by subtracting the shape from the element's content area."
 */
GLAY_Result glay__wrap_create(const GLAY_Allocator * a, GLAY_WrapContext * parent, GLAY_WrapShape * shape, GLAY_LogicalOffset origin,
    const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error);

GLAY_WrapContext * glay__wrap_ref(GLAY_WrapContext * wrap);
void glay__wrap_unref(GLAY_WrapContext * wrap);

/** Whether two keep lines out of the same places. */
bool glay__wrap_equal(const GLAY_WrapContext * a, const GLAY_WrapContext * b);

/** The block offset in the context below which nothing is kept out of; glay_unit_min() for NULL. */
GLAY_Unit glay__wrap_end(const GLAY_WrapContext * wrap);

/** A stretch along the line, from the context's line-left, px. */
typedef struct GLAY_WrapSpan {
  double from, to;
} GLAY_WrapSpan;

/** The stretches glay__wrap_room() found, and its scratch: start from a zeroed one, end with glay__wrap_room_free(). */
typedef struct GLAY_WrapRoom {
  const GLAY_Allocator * a;
  GLAY_WrapSpan * span; ///< In order, none touching the next, their ends on whole units.
  size_t count, cap;
  GLAY_WrapSpan * other;
  size_t other_cap;
  GLAY_WrapSpan * cut;
  size_t cut_cap;
  struct GLAY_WrapCross * cross;
  size_t cross_cap;
} GLAY_WrapRoom;

/** The parts of `from` to `to` that are free over the whole band from `top`, `size` high (none: one unit). */
GLAY_Result glay__wrap_room(const GLAY_WrapContext * wrap, double top, double size, double from, double to, GLAY_WrapRoom * room,
    GLAY_WrapWork * work, GLAY_Error * error);

void glay__wrap_room_free(GLAY_WrapRoom * room);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_WRAP_H
