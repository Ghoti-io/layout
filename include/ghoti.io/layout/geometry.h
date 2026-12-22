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
 * @file geometry.h
 *
 * Logical sizes, offsets and rectangles, and the one conversion to physical ones.
 *
 * The lengths are in the px of whatever holds them: device px in all that layout lays out (unit.h).
 *
 * Layout works in the inline and block axes of a writing mode and never in x and y. A
 * rectangle becomes physical only at the edge (painting, hit testing, `foreignObject`),
 * through glay_logical_to_physical(), which takes the writing mode as `markup`'s
 * ::GMARK_CSS_Flow and asks `markup` which side each axis starts at, so the mapping of
 * `writing-mode`, `direction` and `text-orientation` to sides is written once, there.
 */

#ifndef GHOTI_IO_GLAY_GEOMETRY_H
#define GHOTI_IO_GLAY_GEOMETRY_H

#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_logical.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A size in the inline and block axes. */
typedef struct GLAY_LogicalSize {
  GLAY_Unit inline_size;
  GLAY_Unit block_size;
} GLAY_LogicalSize;

/** @brief An offset along the inline and block axes, from the inline-start and block-start edges. */
typedef struct GLAY_LogicalOffset {
  GLAY_Unit inline_offset;
  GLAY_Unit block_offset;
} GLAY_LogicalOffset;

/** @brief A rectangle in a container's inline and block axes. */
typedef struct GLAY_LogicalRect {
  GLAY_LogicalOffset offset;
  GLAY_LogicalSize size;
} GLAY_LogicalRect;

/** @brief A rectangle in x (rightward) and y (downward), from the container's top-left corner. */
typedef struct GLAY_PhysicalRect {
  GLAY_Unit x;
  GLAY_Unit y;
  GLAY_Unit width;
  GLAY_Unit height;
} GLAY_PhysicalRect;

/**
 * @brief The physical rectangle of `rect`, given in the logical axes of a container whose writing
 * mode is `flow` and whose physical size is `container_width` by `container_height`.
 *
 * An axis that starts at the top or left edge keeps its offset; one that starts at the bottom or
 * right edge places the rectangle at the container's extent less the offset less the size.
 * The arithmetic saturates (design.md §2) and sets `*clamped` (when given) if it did.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID for a NULL `flow`, `rect` or `out`, or a flow whose
 *   values are outside `markup`'s enumerations.
 */
GLAY_API GLAY_Result glay_logical_to_physical(const GMARK_CSS_Flow * flow, GLAY_Unit container_width,
    GLAY_Unit container_height, const GLAY_LogicalRect * rect, GLAY_PhysicalRect * out, bool * clamped);

/** @brief Whether the inline axis of `flow` is horizontal (`horizontal-tb`), false for every vertical mode. */
GLAY_API bool glay_flow_inline_is_horizontal(const GMARK_CSS_Flow * flow);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GEOMETRY_H
