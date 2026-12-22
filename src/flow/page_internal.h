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

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAGE_INTERNAL_H
