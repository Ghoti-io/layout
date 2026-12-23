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
 * The laying out of one flow through a series of fragmentainers (fragment_feed.c; design.md section 16): the fragments so far, the token the
 * next goes on from, and what each is asked with. Whose fragmentainers they are, where their fragments go and who lays the flow out is
 * the caller's: a multi-column container asks from a step.
 *
 * For each fragmentainer the caller makes the child's space, calls glay__feed_enter(), lays the flow out in it (or resumes it, from
 * glay__feed_token()), and gives the answer to glay__feed_take(); until glay__feed_ended(). An answer may be asked for once more, in the same
 * space made anew, which is entered as the first was.
 */

#ifndef GHOTI_IO_GLAY_FRAGMENT_FEED_H
#define GHOTI_IO_GLAY_FRAGMENT_FEED_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** One series. All zero is one at the start of its flow. */
typedef struct GLAY_Feed {
  GLAY_LayoutResult ** held; ///< The fragments so far, in order, a reference to each.
  size_t count, cap;
  const GLAY_BreakToken * from; ///< Where the first begins; NULL for the start of the flow. The caller's to keep.
  GLAY_LayoutResult * first;    ///< While the last one asked for is asked once more: the answer that found a better break.
  bool again;                   ///< It is.
  bool entered;                 ///< The one being asked for is in a fragmentainer (glay__feed_enter()).
  GLAY_PlacedBoxes * placed;    ///< What the fragments found of the positioned boxes in them (glay__feed_placed()), for the next ones asked for.
} GLAY_Feed;

/** Forget the fragments and what they found, so that the series begins again where it began; the memory for them is kept. */
void glay__feed_drop(GLAY_Feed * feed);

/** Forget all but the first `count` fragments. */
void glay__feed_keep(GLAY_Feed * feed, size_t count);

/** Free all it holds. */
void glay__feed_free(GLAY_Feed * feed, const GLAY_Allocator * allocator);

/** The token the next fragment goes on from; NULL at the start of the flow and at its end. Of whatever box: nothing here looks into it. */
const GLAY_BreakToken * glay__feed_token(const GLAY_Feed * feed);

/** Whether there is nothing left to ask for. */
bool glay__feed_ended(const GLAY_Feed * feed);

/**
 * Put `space` into the next fragmentainer: of `kind`, `height` high, inside those of `enclosing` (bits), its index that of the fragment,
 * no more than `limits` allows. One that is `endless` has no limit of height, so nothing but a forced break ends a fragment there.
 * Everything else in `space` stays as the caller made it. It is not called for a flow that is in no fragmentainer, whose one fragment is all of it.
 */
GLAY_Result glay__feed_enter(GLAY_Feed * feed, GLAY_ConstraintSpace * space, GLAY_FragmentationKind kind, GLAY_Unit height, bool endless,
    uint8_t enclosing, const GLAY_Limits * limits, GLAY_Error * error);

/** The answer to what was asked for. `*again`: it is not kept, and the same fragmentainer is to be asked for once more, to end at the better
    break this one found. Else it is the next fragment, of which a reference is held. */
GLAY_Result glay__feed_take(GLAY_Feed * feed, const GLAY_LayoutResult * result, const GLAY_Allocator * allocator, bool * again,
    GLAY_Error * error);

/**
 * Once it has ended: whether some of it is to be laid out again, for positioned boxes that begin in an earlier fragment than the one that
 * could say where (glay__fragmentainer_placed()). `*from`: the first fragment for that, those before it to be kept (glay__feed_keep());
 * SIZE_MAX: none, and the series stands. It is asked again when the flow has ended again.
 */
GLAY_Result glay__feed_placed(GLAY_Feed * feed, const GLAY_Allocator * allocator, size_t * from, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FRAGMENT_FEED_H
