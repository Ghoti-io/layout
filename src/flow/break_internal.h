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

/**
 * Make `space` that of the root of a fragmented flow in fragmentainer `index` of its context (counted from 0), which
 * goes on from `from` (NULL in the first): the box starts where the fragmentainer does, with no float before it. One
 * less than 1px high counts as 1px (CSS Fragmentation 3, 4.4: "UAs must assume a minimum fragmentainer block size of 1px").
 * `enclosing` is as in ::GLAY_Fragmentainer.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_LIMIT past `max_fragmentainers`.
 */
GLAY_Result glay__fragmentainer_enter(GLAY_ConstraintSpace * space, GLAY_FragmentationKind kind, GLAY_Unit block_size,
    uint8_t enclosing, uint64_t index, const GLAY_BreakToken * from, const GLAY_Limits * limits, GLAY_Error * error);

/** What `break-before` (`after` false) or `break-after` of `style` asks for. */
GLAY_BreakWish glay__break_wish(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool after);

/** The same of a monolithic box (CSS Fragmentation 3, 4.1), which has content past a break only where it was sliced. */
GLAY_Result glay__monolith_resume(GLAY_ModeStep * step, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BREAK_INTERNAL_H
