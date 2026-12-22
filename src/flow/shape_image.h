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
 * Library-internal: the float area of an image (CSS Shapes 1, 3.2 "Shapes from Image"): the pixels whose alpha is above
 * the threshold, and those within `shape-margin` of one. shape_outside.h decides which image and where it lies.
 */

#ifndef GHOTI_IO_GLAY_SHAPE_IMAGE_H
#define GHOTI_IO_GLAY_SHAPE_IMAGE_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The rows of an image's pixels that lie along the lines, each held by its ends. */
typedef struct GLAY_ShapeRows GLAY_ShapeRows;

/** An image's alpha, and where its pixels lie in the margin box: rows count in the block direction from the block-start
    edge, and the pixels of a row from line-left. All lengths are px. */
typedef struct GLAY_ShapePixels {
  const uint8_t * alpha;       ///< The byte of the first pixel of the first row.
  ptrdiff_t row, pixel;        ///< The bytes from a row to the next, and from a pixel of a row to the next.
  size_t rows, pixels;
  double top, left;            ///< Where the first row and its first pixel start.
  double row_size, pixel_size; ///< Above 0.
  double threshold;            ///< From 0 to 1: a pixel is in the shape when its alpha is above it.
  double margin;               ///< `shape-margin`, not negative.
} GLAY_ShapePixels;

/**
 * Read the shape out of the alpha, which is not kept. The memory is of the order of the rows, whatever the image holds.
 * @return ::GLAY_OK or ::GLAY_ERR_OOM.
 */
GLAY_Result glay__shape_rows_create(const GLAY_Allocator * allocator, const GLAY_ShapePixels * pixels, GLAY_ShapeRows ** out,
    GLAY_Error * error);

/** Free the rows; NULL is allowed. */
void glay__shape_rows_free(GLAY_ShapeRows * rows);

/**
 * How far the area reaches over the block positions between `y0` and `y1` (with `point`, at `y0`): `*left` and `*right` from
 * the margin box's line-left edge, past the box's edges where the area is (the caller clips). False, and neither set, when it is not in the band.
 *
 * A pixel is in the area when its center is within the margin of the center of one in the shape, so the area is made of
 * whole pixels, as the image is. `*steps` has the tree nodes looked at added to it: each of two searches stops after 4096,
 * and then takes the bounds of what it has not looked at, so that the area can only come out larger.
 */
bool glay__shape_rows_reach(const GLAY_ShapeRows * rows, double y0, double y1, bool point, double * left, double * right,
    size_t * steps);

/** Whether two are the same area. */
bool glay__shape_rows_equal(const GLAY_ShapeRows * a, const GLAY_ShapeRows * b);

/** How many runs of equal rows are held (for the tests' bounds). */
size_t glay__shape_rows_count(const GLAY_ShapeRows * rows);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_SHAPE_IMAGE_H
