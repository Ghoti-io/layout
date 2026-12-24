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
 * @file break.h
 *
 * What the parts of a fragmented layout tell each other about breaks (design.md §5; CSS Fragmentation 4): what the
 * `break-*` properties ask for at a point between two boxes, how good a break there is, and which point a box is to
 * break at when it is laid out again to end at a better one.
 */

#ifndef GHOTI_IO_GLAY_BREAK_H
#define GHOTI_IO_GLAY_BREAK_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A box of the box tree (box.h). */
typedef struct GLAY_Box GLAY_Box;

/** @brief The page a break to a page asks for (`break-before: left` and the like). */
typedef enum GLAY_BreakSide {
  GLAY_BREAK_SIDE_ANY = 0, ///< The next page, whichever it is.
  GLAY_BREAK_SIDE_LEFT,    ///< The next left page.
  GLAY_BREAK_SIDE_RIGHT,   ///< The next right page.
  GLAY_BREAK_SIDE_RECTO,   ///< The next page of the side the first page of the page progression is on.
  GLAY_BREAK_SIDE_VERSO    ///< The next page of the other side.
} GLAY_BreakSide;

/** @brief The bit ::GLAY_BreakWish::force has for `break-before: always`: a break of the nearest fragmentation context,
 * whatever its kind. */
#define GLAY_BREAK_NEAREST 0x80u

/** @brief The bit ::GLAY_BreakWish has for a break between the columns around those of the nearest multi-column container: what
 * `break-before: column` asks for of a box that spans the columns, which is in none of them. A space whose container is itself in a
 * column has it in ::GLAY_Fragmentainer::enclosing. */
#define GLAY_BREAK_COLUMN_AROUND 0x40u

/**
 * @brief What the `break-before` and `break-after` values that meet at one point ask for (CSS Fragmentation 4,
 * #forced-breaks: values that name different contexts are all satisfied). Zeroed: `auto`, nothing.
 *
 * The bits are GLAY_FRAGMENTATION_BIT() of a kind. `page`, `left`, `right`, `recto` and `verso` force the page's bit,
 * `column` and `region` their own, `all` all three and `always` ::GLAY_BREAK_NEAREST; `avoid` avoids all three and
 * `avoid-page` and the like one. A point where `force` has the bit of a context the box is in breaks whatever `avoid` has.
 */
typedef struct GLAY_BreakWish {
  uint8_t force; ///< The contexts to break.
  uint8_t avoid; ///< The contexts not to break here.
  uint8_t side;  ///< A ::GLAY_BreakSide, read where `force` has the page's bit.
} GLAY_BreakWish;

/**
 * @brief How good an unforced break at a point is, by which of the four rules of CSS Fragmentation 4, #unforced-breaks,
 * it breaks. A greater one is better, but that the two of rule 3 are as good as each other.
 */
typedef enum GLAY_BreakAppeal {
  GLAY_BREAK_APPEAL_LAST_RESORT = 0, ///< No possible break point: a break anywhere, so that no content is lost.
  GLAY_BREAK_APPEAL_AVOIDED,         ///< Against rule 1, 2 or 4: a `break-*` or `break-inside` value avoids it.
  GLAY_BREAK_APPEAL_ORPHANS,         ///< Against rule 3 alone: fewer lines than `orphans` before it.
  GLAY_BREAK_APPEAL_WIDOWS,          ///< Against rule 3 alone: only fewer lines than `widows` after it. Balanced columns bear it.
  GLAY_BREAK_APPEAL_PERFECT          ///< Against no rule, or a forced break.
} GLAY_BreakAppeal;

/** @brief Where in a box a break point is. */
typedef enum GLAY_BreakPlace {
  GLAY_BREAK_BEFORE_CHILD = 0, ///< Before the box's child box `index`, counted from the first one in flow of the fragment being laid out.
  GLAY_BREAK_AFTER_LINES,      ///< After its line box `index` (from 1), counted from the box's start over all its fragments.
  GLAY_BREAK_BEFORE_ROW,       ///< Before its flex line, grid row or table row `index`.
  GLAY_BREAK_INSIDE_CHILD,     ///< Inside its child box `index`, counted the same, at the point `inner`.
  /** Right after the box itself, whose parent breaks there: its last line is the last one before the break. Told to what the box
      ends with as well; no layout answers it. */
  GLAY_BREAK_AFTER_BOX
} GLAY_BreakPlace;

/**
 * @brief One possible break in a box, immutable and reference-counted: the best one a layout passed
 * (::GLAY_LayoutOutputs::best_break), and then where the box is told to break (::GLAY_ConstraintSpace::stop_at).
 */
typedef struct GLAY_BreakPoint GLAY_BreakPoint;

/**
 * @brief Make a break point in `box`. Its reference count is 1.
 *
 * @param inner For ::GLAY_BREAK_INSIDE_CHILD the point in the child, which gains a reference; else NULL. `appeal` is
 *   the point's own, which is `inner`'s or worse where the box itself avoids a break inside.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no box or `out`, a place or appeal outside its enumeration, a missing `inner`
 *   or one that does not belong, no line before the point), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_break_point_create(const GLAY_Allocator * allocator, const GLAY_Box * box, GLAY_BreakPlace place,
    size_t index, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner, GLAY_BreakPoint ** out, GLAY_Error * error);
/** @brief Take a reference; returns `point`. NULL is accepted and returned. */
GLAY_API GLAY_BreakPoint * glay_break_point_ref(GLAY_BreakPoint * point);
/** @brief Drop a reference, freeing the point, and the inner ones it held alone, with the last. NULL is accepted. */
GLAY_API void glay_break_point_unref(GLAY_BreakPoint * point);
GLAY_API const GLAY_Box * glay_break_point_box(const GLAY_BreakPoint * point);
GLAY_API GLAY_BreakPlace glay_break_point_place(const GLAY_BreakPoint * point);
GLAY_API size_t glay_break_point_index(const GLAY_BreakPoint * point);
GLAY_API GLAY_BreakAppeal glay_break_point_appeal(const GLAY_BreakPoint * point);
/** @brief The point inside the child, or NULL. */
GLAY_API GLAY_BreakPoint * glay_break_point_inner(const GLAY_BreakPoint * point);
/** @brief Whether two points are the same place in the same box, their appeals not compared (NULL equals only NULL). */
GLAY_API bool glay_break_point_equal(const GLAY_BreakPoint * a, const GLAY_BreakPoint * b);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BREAK_H
