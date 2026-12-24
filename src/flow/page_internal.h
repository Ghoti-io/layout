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
 * Pages (page.c; design.md section 18): the mode of a page box, which holds the page area, a fragment of the document, and
 * the margin boxes around it.
 */

#ifndef GHOTI_IO_GLAY_PAGE_INTERNAL_H
#define GHOTI_IO_GLAY_PAGE_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The mode of a page box. A layout context holds one of these. */
typedef struct GLAY_PageModes {
  GLAY_BlockModeData data;
  GLAY_Mode page;
} GLAY_PageModes;

/** The margin boxes there may be, in the order of their pseudo-elements: clockwise from the top left corner. */
#define GLAY_PAGE_MARGIN_BOXES 16

/** Some counters by name with a value each, the outermost first where a name is there more than once. The names are the list's own. */
typedef struct GLAY_PageCounter {
  char * name;
  size_t length;
  int64_t value;
} GLAY_PageCounter;
typedef struct GLAY_PageCounters {
  GLAY_PageCounter * items;
  size_t count, cap;
} GLAY_PageCounters;

/** What a layout context keeps of a page beside its box. */
typedef struct GLAY_PageRecord {
  GLAY_PageCounters after;                       /**< The counters of page contexts as the page leaves them to the next. */
  GLAY_BoxTree * boxes[GLAY_PAGE_MARGIN_BOXES];  /**< A tree for each margin box of the page last laid out, NULL for none. */
  uint64_t sum;                                  /**< Of what is in them. */
  double extent, moved;                          /**< Its page area's extent along the pages, px, and GLAY_PageReach::moved. */
} GLAY_PageRecord;

/** How far a page's contents go past its area along the pages (page_reach.c). */
GLAY_Result glay__page_reach(const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_Fragment * area, GLAY_PageReach * out, GLAY_Error * error);

/** The margin boxes of a page that is being laid out, before they are the page's. */
typedef struct GLAY_PageMargins {
  GLAY_PageRecord now;
  GLAY_LayoutRefusal * refusals; /**< What was refused in them, in making them or in laying them out. */
  size_t refusal_count, refusal_cap;
} GLAY_PageMargins;

/** One axis of a page box: the page, its two margins, its padding and border together, and what is left for the page area. */
typedef struct GLAY_PageAxis {
  GLAY_Unit page, start, end, edges, content;
} GLAY_PageAxis;

/** `page-margin-safety` (CSS Paged Media 3), of a page or a margin box, and what it adds or sees to at a side of the sheet. */
typedef struct GLAY_PageSafety {
  bool clamp, add;
  GLAY_Unit inset[4]; /**< By GMARK_CSS_Side. */
} GLAY_PageSafety;

GLAY_Result glay__page_safety(GLAY_Context * c, GLAY_Pseudo area, const GMARK_CSS_Computed_Style * style, GLAY_PageSafety * out, GLAY_Error * error);
/** The used value of a margin that is `margin` without it, at `side` of the sheet. */
GLAY_Unit glay__page_safe(const GLAY_PageSafety * safety, int side, GLAY_Unit margin, bool * clamped);

/** Set the mode up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__page_modes_init(GLAY_PageModes * modes, const GLAY_BlockModeData * base);

/** One page being laid out: what was asked, and what the layout found beside its result. */
typedef struct GLAY_Paging {
  const GLAY_PageInput * in;
  GMARK_CSS_Page_Context context;
  GLAY_Unit width, height; /**< The page box's, before it is turned. */
  int32_t rotation;
  GLAY_PageSheet sheet;
  GLAY_BreakToken * next;  /**< A reference. */
  bool stands;
  uint64_t made, styled;
} GLAY_Paging;

/**
 * Lay out the page `c` is laying out (its `paging`), once its boxes are made. `*out`: a result whose fragment is the page box's.
 */
GLAY_Result glay__page_lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error);

/**
 * The page area of page 1, which `c` is laying out: a width and a height. Without the document's boxes it is that of a page
 * whose name and side nothing has set.
 */
GLAY_Result glay__page_first_area(GLAY_Context * c, GLAY_Unit size[2], GLAY_Error * error);

/** Where the page `c` is laying out begins in the walk of the document's counters; `on` is its page area, NULL for a blank page. */
uint64_t glay__page_counters_point(const GLAY_Context * c, const GLAY_Fragment * on);
/**
 * The counter properties of a page of the style `style` that begins `at` there: the counters of page contexts are `before` before it (NULL:
 * page 1) and `*after` after it, and its margin boxes begin with `*shown`.
 */
GLAY_Result glay__page_counters_step(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * before, const GMARK_CSS_Computed_Style * style,
    GLAY_PageCounters * after, GLAY_PageCounters * shown, GLAY_Error * error);
/** Set the context's `page_counters` up for one margin box of the style `style`, from `*all` (empty at first), which must outlive its text. */
GLAY_Result glay__page_counters_margin(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * shown, const GMARK_CSS_Computed_Style * style, GLAY_PageCounters * all,
    GLAY_Error * error);
void glay__page_counters_free(const GLAY_Allocator * a, GLAY_PageCounters * list);

/**
 * Make the margin boxes of the page `c` is laying out, with its style `style`: "A page-margin box is
 * generated if and only if the computed value of its 'content' property is not 'none'" (CSS Paged Media 3). `on`: its page area, NULL for a blank page.
 */
GLAY_Result glay__page_margins_make(GLAY_Context * c, const GLAY_Fragment * on, const GMARK_CSS_Computed_Style * style, GLAY_PageMargins * out,
    GLAY_Error * error);
/** Lay them out in the margins of the page and add them to `builder`, the page's. */
GLAY_Result glay__page_margins_lay(GLAY_Context * c, const GLAY_Environment * env, GLAY_PageMargins * margins, const GLAY_PageAxis * x, const GLAY_PageAxis * y,
    GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error);
/** Free what `margins` still holds; and what `record` does. */
void glay__page_margins_free(GLAY_Context * c, GLAY_PageMargins * margins);
void glay__page_record_free(GLAY_Context * c, GLAY_PageRecord * record);

/** Free the boxes of pages, which are no part of the document's tree, with their styles. */
void glay__page_boxes_free(GLAY_Context * c);

/** glay_context_layout() of one page (context.c). */
GLAY_Result glay__context_page(GLAY_Context * c, GLAY_Paging * paging, const GLAY_Environment * env, GLAY_LayoutResult ** out,
    GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAGE_INTERNAL_H
