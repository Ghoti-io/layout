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

/**
 * `parent` (NULL: nothing) and besides, out of an exclusion (CSS Exclusions 1): `area`, at `origin` of which its coordinates start. `side` says
 * which sides of it lines may be on: ::GLAY_EXCLUSION_BOTH, one of the two of the flow of whoever asks, the one with the least room or with the
 * most (::GLAY_EXCLUSION_MINIMUM, ::GLAY_EXCLUSION_MAXIMUM), or neither.
 */
GLAY_Result glay__wrap_exclude(const GLAY_Allocator * a, GLAY_WrapContext * parent, GLAY_WrapShape * area, GLAY_LogicalOffset origin,
    GLAY_ExclusionSide side, GLAY_WrapContext ** out, GLAY_Error * error);

/** The innermost link of `wrap`, just made, keeps out only what is in inline box `box`, the containing block of the exclusion. */
void glay__wrap_within(GLAY_WrapContext * wrap, const GLAY_Box * box);

/** The boxes that some links keep only the content of out of their areas: NULL after the last. `*at` begins as `wrap`. */
const GLAY_Box * glay__wrap_next_within(const GLAY_WrapContext ** at);

/** `wrap` for a box whose containing block is inline box `box`, or NULL where that is a block container: what is only for the content of that
    box, or of one it is in, is for all, and what is for another's is not in it. A reference. */
GLAY_Result glay__wrap_open(const GLAY_Allocator * a, GLAY_WrapContext * wrap, const GLAY_Box * box, GLAY_WrapContext ** out, GLAY_Error * error);

/** The same places seen from a context whose origin is at `at` in this one. NULL for NULL. It takes one step whatever `wrap` holds. */
GLAY_Result glay__wrap_from(const GLAY_Allocator * a, GLAY_WrapContext * wrap, GLAY_LogicalOffset at, GLAY_WrapContext ** out,
    GLAY_Error * error);

/** How the axes of one flow lie in another's: along the new line `xx` times along the old one and `xy` times down the old blocks, and down the
    new blocks `yx` and `yy` times. Each is 1, -1 or 0. */
typedef struct GLAY_WrapTurn {
  int xx, xy, yx, yy;
} GLAY_WrapTurn;

/** What is turned, for a box of another writing mode whose line-left and block-start corner is at `corner` in this context. It takes a step
    for each link; the turned shapes are kept with the shapes. NULL for NULL. */
GLAY_Result glay__wrap_turn(const GLAY_Allocator * a, GLAY_WrapContext * wrap, const GLAY_WrapTurn * turn, GLAY_LogicalOffset corner,
    GLAY_WrapContext ** out, GLAY_Error * error);

/** A view as glay__wrap_from() gives it, for a box that is an exclusion of its own and keeps the block size `size` it had without it: "the position and size of the
    exclusions are not re-processed". What the box passes on (glay__wrap_from()) does not say so. */
GLAY_Result glay__wrap_hold(const GLAY_Allocator * a, GLAY_WrapContext * wrap, GLAY_Unit size, GLAY_WrapContext ** out, GLAY_Error * error);

/** Whether it says so, and the size. */
bool glay__wrap_held(const GLAY_WrapContext * wrap, GLAY_Unit * size);

/** What it was made of by the last `links` calls of glay__wrap_exclude() or glay__wrap_create(). Borrowed. */
GLAY_WrapContext * glay__wrap_outer(GLAY_WrapContext * wrap, size_t links);

/** Where to look next below `from`, which had no room: a CSS px down, or sooner where an exclusion ends. */
GLAY_Result glay__wrap_lower(const GLAY_WrapContext * wrap, GLAY_Unit from, GLAY_WrapWork * work, GLAY_Unit * next, GLAY_Error * error);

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

/** Where on a line the content of inline box `box` is, for what only that wraps around: px from the context's line-left. */
typedef struct GLAY_WrapPart {
  const GLAY_Box * box;
  double begin;  ///< What is on the line before it goes on to here, over any area.
  double end;    ///< And its own to here: an area that starts further on is not met. (One that starts before that is, all of it.)
  bool leftward; ///< The line is read toward its line-left.
} GLAY_WrapPart;

/** The content box a line is in, from the context's line-left, px, and whether its lines begin at the other end of it. */
typedef struct GLAY_WrapLine {
  double from, to;
  bool leftward;
  const GLAY_WrapPart * part; ///< Of the boxes that are not among them, nothing is on the line.
  size_t parts;
} GLAY_WrapLine;

/** The parts of `from` to `to` that are free over the whole band from `top`, `size` high (none: one unit), for a line in `line`. */
GLAY_Result glay__wrap_room(const GLAY_WrapContext * wrap, const GLAY_WrapLine * line, double top, double size, double from, double to, GLAY_WrapRoom * room,
    GLAY_WrapWork * work, GLAY_Error * error);

void glay__wrap_room_free(GLAY_WrapRoom * room);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_WRAP_H
