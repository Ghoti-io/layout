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
 * Breaking a box across fragmentainers (fragment_break.c; design.md section 16): what every mode shares of it. What a
 * mode is told of its fragmentainer is in the space (space.h), how a box broke in its token and result (fragment.h,
 * break.h), and what a mode does with its own rows, lines or items is the mode's.
 */

#ifndef GHOTI_IO_GLAY_BREAK_INTERNAL_H
#define GHOTI_IO_GLAY_BREAK_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Resume a block box after a break: the block mode's answer to ::GLAY_OP_RESUME. */
GLAY_Result glay__block_resume(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error);

/** The same of a monolithic box (CSS Fragmentation 3, 4.1), which has content past a break only where it was sliced. */
GLAY_Result glay__monolith_resume(GLAY_ModeStep * step, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BREAK_INTERNAL_H
