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
 * A region that a fragmentation context around it may divide (CSS Regions 1, "Nested fragmentation contexts"): its box breaks "as if it were a
 * simple div containing the fragment contents". region.c asks for the flow and gives the answers.
 */

#ifndef GHOTI_IO_GLAY_REGION_BREAK_H
#define GHOTI_IO_GLAY_REGION_BREAK_H

#include <ghoti.io/layout/macros.h>

#include "region.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What an answer of the flow comes to. */
typedef enum GLAY_RegionPartNext {
  GLAY_REGION_PART_DONE = 0,  ///< It is in the region's box, whose part of the flow ends with it.
  GLAY_REGION_PART_GOES_ON,   ///< It is, and the box breaks where it does.
  GLAY_REGION_PART_AGAIN,     ///< The flow is to be asked once more, in GLAY_RegionPart::space as it is now.
  GLAY_REGION_PART_MOVES,     ///< The box begins in the next fragmentainer.
  GLAY_REGION_PART_WHOLE,     ///< The undivided one has room, and is what the box shows.
  GLAY_REGION_PART_ELSEWHERE  ///< As done, but the flow does not end where it did undivided.
} GLAY_RegionPartNext;

/** One fragment of a region's box. Zeroed, but for a `space` that is the flow's, in no fragmentainer. */
typedef struct GLAY_RegionPart {
  GLAY_ConstraintSpace space;
  const GLAY_BreakToken * start; ///< Where the region's part begins,
  const GLAY_BreakToken * from;  ///< where this fragment does (NULL for either: with the flow),
  const GLAY_BreakToken * to;    ///< and where the part ends; NULL: with the flow.
  const GLAY_LayoutResult * whole; ///< The part undivided.
  GLAY_BreakPoint * end;         ///< Where the flow was told to break: before the last lines of the region, for `widows`,
  bool finds;                    ///< or at `to`, in a region with columns.
  GLAY_PlacedBoxes * placed;     ///< What `space` says of positioned boxes.
  uint32_t parts;                ///< How many fragments of the box before this one show some of the flow.
  bool begun;                    ///< The box has a fragment before this one.
  bool columns;                  ///< The region has columns, whose height is no limit of it;
  GLAY_Unit high;                ///< else it is so high.
  GLAY_Unit used;                ///< What of that is in the fragments before this one.
  GLAY_Unit room;                ///< What the fragmentainer has left.
  bool empty;                    ///< The region shows nothing, but the boxes around where the flow is,
  GLAY_Unit left;                ///< in so much of its height from here on.
  bool ends;                     ///< `space` ends where the region does.
} GLAY_RegionPart;

/** Set up a fragment in the fragmentainer of `space`; `own` is the token of the region's box, or NULL; `from`, `whole` and `room` are of the region;
    `empty`: what it holds ends where it begins. */
void glay__region_part_begin(GLAY_RegionPart * part, const GLAY_ConstraintSpace * space, const GLAY_BreakToken * own,
    const GLAY_BreakToken * from, const GLAY_LayoutResult * whole, const GLAY_RegionRoom * room, bool empty);
GLAY_Result glay__region_part_take(GLAY_RegionPart * part, const GLAY_FlowProps * props, const GLAY_Allocator * allocator,
    const GLAY_LayoutResult * result, GLAY_RegionPartNext * next, GLAY_Error * error);
/** Where a break could be in the region's last fragment, whose flow answered `result`: a point in the flow, or NULL. */
GLAY_Result glay__region_part_last(const GLAY_RegionPart * part, const GLAY_FlowProps * props, const GLAY_Allocator * allocator,
    const GLAY_LayoutResult * result, GLAY_BreakPoint ** out, GLAY_Error * error);
void glay__region_part_free(GLAY_RegionPart * part);

/** Whether two tokens of one flow (NULL: its end) are the same place in it, however much is laid out before it. */
GLAY_Result glay__region_same_place(const GLAY_Allocator * allocator, const GLAY_BreakToken * a, const GLAY_BreakToken * b, bool * out,
    GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REGION_BREAK_H
