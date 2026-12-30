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
 * What the paint order (paint.c) reads of the context that made a layout.
 */

#ifndef GHOTI_IO_GLAY_PAINT_INTERNAL_H
#define GHOTI_IO_GLAY_PAINT_INTERNAL_H

#include "flow_internal.h"
#include "inline_internal.h"

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/paint.h>

typedef struct GLAY_PaintEnv {
  const GLAY_FlowProps * props;
  const GLAY_InlineEnv * inl;       /* the modes of inline-level boxes */
  const GLAY_Mode * viewport_mode;  /* the initial containing block's box's */
  const GLAY_Box * root_box;        /* the box tree's root, NULL for an empty tree */
  const GLAY_Allocator * a;
  const GLAY_Limits * limits;
  /* Where what one page's list reads of the whole box tree is kept for the next page's (paint.c): NULL, or what is there, itself NULL
     until a list of several pages has been made. */
  struct GLAY_PaintKept ** kept;
} GLAY_PaintEnv;

/** Forget what is kept of the boxes, as before anything changes them; `*kept` NULL: nothing is. */
void glay__paint_kept_drop(struct GLAY_PaintKept ** kept);

/** The paint order of page `index` of `pages`, layouts of `env`'s boxes; `count` 1 for a layout that is in no pages, or a page alone. */
GLAY_Result glay__paint_list_make(const GLAY_PaintEnv * env, const GLAY_LayoutResult * const * pages, const GLAY_PageLedger * ledger,
    size_t count, size_t index, GLAY_PaintList ** out, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_PAINT_INTERNAL_H
