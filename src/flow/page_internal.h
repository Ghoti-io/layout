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

/** Set the mode up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__page_modes_init(GLAY_PageModes * modes, const GLAY_BlockModeData * base);

/** One page being laid out: what was asked, and what the layout found beside its result. */
typedef struct GLAY_Paging {
  const GLAY_PageInput * in;
  GMARK_CSS_Page_Context context;
  GLAY_Unit width, height; /**< The page box's, before it is turned. */
  int32_t rotation;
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

/** Free the boxes of pages, which are no part of the document's tree, with their styles. */
void glay__page_boxes_free(GLAY_Context * c);

/** glay_context_layout() of one page (context.c). */
GLAY_Result glay__context_page(GLAY_Context * c, GLAY_Paging * paging, const GLAY_Environment * env, GLAY_LayoutResult ** out,
    GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAGE_INTERNAL_H
