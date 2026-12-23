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
 * Multi-column containers (multicol.c; design.md section 17). The container is an ordinary block container that begins a
 * formatting context, in whatever mode its `display` gives it. All its content is in one box of its own, the *column flow*: an
 * anonymous box of the container's own style whose fragments are the column boxes, side by side.
 */

#ifndef GHOTI_IO_GLAY_MULTICOL_INTERNAL_H
#define GHOTI_IO_GLAY_MULTICOL_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The mode of a column flow. A layout context holds one of these. */
typedef struct GLAY_MulticolModes {
  GLAY_BlockModeData data; ///< What the mode points to: a block box's, with GLAY_BlockModeData::columns.
  GLAY_Mode flow;
} GLAY_MulticolModes;

/** Set the mode up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__multicol_modes_init(GLAY_MulticolModes * modes, const GLAY_BlockModeData * base);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_MULTICOL_INTERNAL_H
