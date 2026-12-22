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
 * Pages: the entries that lay a document out one page at a time (context.h) and the mode of a page box
 * (page_internal.h). Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#include "gen_internal.h"
#include "page_internal.h"

static GLAY_Result page_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a page", "7.P1");
}

void glay__page_modes_init(GLAY_PageModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->page = (GLAY_Mode){.name = "page", .step = page_step, .ctx = &modes->data};
}

GLAY_Result glay_context_layout_page(GLAY_Context * context, const GLAY_PageInput * input, const GLAY_Environment * environment,
    GLAY_Page * out, GLAY_Error * error) {
  if (!context || !input || !environment || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A page needs a context, its input, an environment and somewhere to go",
        !context ? "context" : !input ? "input" : !environment ? "environment" : "out");
  }
  if (input->size < sizeof *input) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The page input's size is below the struct's", "size");
  }
  if (out->size < sizeof *out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The page's size is below the struct's", "size");
  }
  if (glay_unit_cmp(input->width, glay_unit_zero()) <= 0 || glay_unit_cmp(input->height, glay_unit_zero()) <= 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A page's default size is above 0 in both axes",
        glay_unit_cmp(input->width, glay_unit_zero()) <= 0 ? "width" : "height");
  }
  if ((input->number == 1) != (input->after == NULL) || input->number == 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "Page 1 begins the document, and every later one continues from a token", "number");
  }
  if (!glay_styled_tree_has(context->tree, GLAY_STYLED_CB_PAGE_STYLE)) {
    return glay__gen_fail(error, GLAY_ERR_UNSUPPORTED, "The styled tree has no styles for pages", "page_style");
  }
  return glay__unbuilt(error, "layout in pages", "7.P1");
}

void glay_page_release(GLAY_Page * page) {
  if (page) {
    glay_layout_result_unref(page->result);
    glay_break_token_unref(page->next);
    page->result = NULL;
    page->next = NULL;
  }
}

bool glay_context_pages_settled(const GLAY_Context * context) {
  (void)context; /* no page has been laid out, so none used a number that later changed */
  return true;
}
