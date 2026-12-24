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
 * Boxes that begin in an earlier fragment of their containing block than the one that found where (positioned_break.c;
 * design.md section 16). That fragment's layout answers them (GLAY_LayoutOutputs::placed), and the fragmented flow is laid out again
 * from where the containing block begins, told of them (GLAY_ConstraintSpace::placed).
 */

#ifndef GHOTI_IO_GLAY_PLACED_H
#define GHOTI_IO_GLAY_PLACED_H

#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#ifdef __cplusplus
extern "C" {
#endif

GLAY_PlacedBoxes * glay__placed_ref(GLAY_PlacedBoxes * placed);
void glay__placed_unref(GLAY_PlacedBoxes * placed);

/** What is known of the containing block of a positioned box that begins in a fragmentainer before it does (positioned_ahead.c). */
struct GLAY_Ahead * glay__ahead_ref(struct GLAY_Ahead * ahead);
void glay__ahead_unref(struct GLAY_Ahead * ahead);

/** Whether both say the same of the same boxes; NULL is of none. */
bool glay__placed_equal(const GLAY_PlacedBoxes * a, const GLAY_PlacedBoxes * b);

/** Make `*into`, a reference the caller holds (NULL: none), what it and `more` say together. `grew`, where it is not NULL, is set to
    whether `more` had a box that `*into` did not. */
GLAY_Result glay__placed_join(const GLAY_Allocator * allocator, GLAY_PlacedBoxes ** into, GLAY_PlacedBoxes * more, bool * grew, GLAY_Error * error);

/** How many fragmentainers before the one that answered `placed` the first of its containing blocks begins. */
size_t glay__placed_back(const GLAY_PlacedBoxes * placed);

/** Whether some of the boxes have their places by the rows of a grid, or by anchors, as the layout that found them had those. */
bool glay__placed_beside(const GLAY_PlacedBoxes * placed);

/** Whether two tokens of one box keep the same positioned boxes for later, `*begun` of them (glay__positioned_begun()) having begun. */
bool glay__positioned_same(const GLAY_BreakToken * a, const GLAY_BreakToken * b, size_t * begun);

/** Where positioned box `index` of those that have begun goes on, as `token` of its containing block keeps it. */
const GLAY_BreakToken * glay__positioned_begun(const GLAY_BreakToken * token, size_t index);
/** Positioned box `index` that `token` says has begun and goes on; NULL: there are no more. */
const GLAY_Box * glay__positioned_open(const GLAY_BreakToken * token, size_t index);
/** Whether there are others for which `token` has no more than that they are to begin. */
bool glay__positioned_awaits(const GLAY_BreakToken * token);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PLACED_H
