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
 * @file element_rects.h
 *
 * Where each element of a laid out document is: the rectangles CSSOM View's getClientRects() lists, for every element at once, from one
 * layout result. A caller that draws a page and has to say where on it an element is (a link's area in a printed document, a highlight)
 * asks here instead of walking the fragments.
 */

#ifndef GHOTI_IO_GLAY_ELEMENT_RECTS_H
#define GHOTI_IO_GLAY_ELEMENT_RECTS_H

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief One border box of an element, physical: from the top left corner of the result's root fragment (the page box, for a page). */
typedef struct GLAY_ElementRect {
  GLAY_Node element;
  GLAY_Unit x;
  GLAY_Unit y;
  GLAY_Unit width;
  GLAY_Unit height;
  /** ::GLAY_FRAGMENT_REPEATED for a box in a table's header or footer drawn again in a later fragmentainer. It is drawn there, and is none
      of CSSOM View's client rectangles. Otherwise whether the box goes on from an earlier fragment. */
  GLAY_FragmentPart part;
  /** The box is in layout and is not drawn: past a line clamp, or in a collapsed table row or column, or hidden by
      `position-visibility`. `visibility` and `opacity` are not looked at. */
  bool undrawn;
} GLAY_ElementRect;

/** @brief The rectangles of one result's elements; glay_element_rects_destroy() frees it. */
typedef struct GLAY_ElementRects GLAY_ElementRects;

/**
 * @brief Read the border boxes of every element of a layout result: a whole document's, or one page's (GLAY_Page::result).
 *
 * As CSSOM View 1, getClientRects(), with these rules.
 * - An element has one rectangle for each of its boxes: an inline box one for each line it is on, a block divided between columns, pages
 *   or regions one in each. A page's result has that page's only.
 * - A block that splits an inline box (CSS 2, 9.2.1.1) is one of the rectangles of the inline element too.
 * - A table has its table box's and then its captions' boxes; each caption has its own too. The table wrapper box is no element's.
 * - Pseudo-elements, anonymous boxes and text have none of their own. An element with no box (`display: none`, `contents`) has none.
 * - A `br` that is a forced line break has one of no width along its line (of no height in vertical text), where the line breaks, as
 *   high as the content area of the inline box it is in (of its own font under the line height quirks), as Chromium gives it. Its own
 *   margins, borders, padding, offsets and transform do not move it. In a MathML row, where it is no break, it has none.
 * - Under a transform a rectangle is the smallest that holds the transformed border box, rounded outward to 1/64 px. Each transformed box
 *   is flattened into its parent. A box with a corner at or behind the viewer of a perspective has no rectangle.
 * - Relative and anchor positioning are applied. Every scroll container, the viewport included, is at its initial scroll position, and
 *   sticky boxes are where that position and the page put them.
 * - Lengths are in device px (unit.h), not divided by the effective zoom. Nothing clips them.
 *
 * @param context The context that made the result, with no layout made since that is not one of the same document's pages.
 * @param result The layout.
 * @param allocator The allocator; NULL for the default.
 * @param out Receives the rectangles, NULL on failure.
 * @param error Receives the failure; may be NULL.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument), ::GLAY_ERR_OOM, or ::GLAY_ERR_LIMIT past 4194304 rectangles.
 */
GLAY_API GLAY_Result glay_context_element_rects(const GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Allocator * allocator, GLAY_ElementRects ** out, GLAY_Error * error);

/**
 * @brief The rectangles of `element`, in the order of its fragments in the fragment tree (the first line's first).
 *
 * @param rects The rectangles; may be NULL.
 * @param element The element.
 * @param count Receives how many; may not be NULL.
 * @return The first of them, valid while `rects` is; NULL where there are none.
 */
GLAY_API const GLAY_ElementRect * glay_element_rects_of(const GLAY_ElementRects * rects, GLAY_Node element, size_t * count);

/** @brief Free the rectangles. NULL is allowed. */
GLAY_API void glay_element_rects_destroy(GLAY_ElementRects * rects);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_ELEMENT_RECTS_H
