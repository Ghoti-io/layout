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
 * The layout of named flows in their region chains (region.c; CSS Regions 1, "Regions Visual Formatting Steps"; design.md section 21).
 */

#ifndef GHOTI_IO_GLAY_REGION_H
#define GHOTI_IO_GLAY_REGION_H

#include <ghoti.io/layout/macros.h>

#include "../core/fragment_internal.h"
#include "gen_region.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What is round a region's box for its part of a flow, from its border box, with counted references. */
typedef struct GLAY_RegionAround GLAY_RegionAround;

/** What the last layout of a region's box, or of a flow, was asked with. */
typedef struct GLAY_RegionRoom {
  GLAY_Unit width;
  GLAY_Unit height;
  bool endless;  ///< `height` is no limit.
  bool unforced; ///< The breaks its regions would be forced to have are none.
  bool last;     ///< What has no room in it has none anywhere.
  uint64_t columns;  ///< It is that many columns, each `width` wide and `height` high; 0: it is none.
  bool discards;     ///< `continue: discard`: what has no room in it is not shown at all.
  uint32_t lines;    ///< It ends after so many lines; 0: `max-lines` says nothing.
  GLAY_Unit before;  ///< So much of the first of them has something else in it,
  GLAY_Unit after;   ///< and of the last.
  GLAY_FragmentWithin within; ///< The first of a flow's: what the root of the flow is told.
} GLAY_RegionRoom;

/** One region. It stands at one address, since the mode of its box is in it. */
typedef struct GLAY_RegionRecord {
  GLAY_BlockModeData data; ///< The mode's `ctx`, so first.
  GLAY_Mode mode;
  struct GLAY_RegionRecord * next;
  const struct GLAY_RegionRecord * prev; ///< Before it in its chain.
  GLAY_Node node;
  GLAY_Pseudo pseudo; ///< NONE, or the pseudo-element of `node` that is the region.
  GLAY_Box * box;     ///< The region flow content box: the anonymous box in the region that its part of the flow is in.
  GLAY_NamedFlow * flow; ///< Which it shows.
  bool first;         ///< Of its chain.
  GMARK_CSS_Flow own; ///< Its own writing mode and direction.
  uint64_t number;    ///< A fragment box's, from 1.
  size_t tree;        ///< Which of the flow's boxes it shows (GLAY_NamedFlow::trees); SIZE_MAX: there is one root.
  /* What the layout of its box found. */
  bool seen;          ///< It has a fragment.
  bool placed;        ///< It has one that does not only say that the box begins in the next fragmentainer.
  uint32_t reading;   ///< In which reading; its fragments in that one add up to these:
  GLAY_Unit all;      ///< how high its content box is,
  GLAY_Unit before, after; ///< and how much of either what stands before and after the flow takes.
  uint64_t columns;   ///< Its used `column-count`; 0: it is no multi-column container.
  GLAY_RegionAround * around; ///< What its lines keep out of and are to be on, where its box was last seen; NULL: nothing.
  bool definite, imposed, contained; ///< GLAY_FragmentRegion's.
  GLAY_Unit least;
  bool limited;       ///< Its height is limited, to
  GLAY_Unit limit;    ///< that much for the flow, beside its ::before and ::after.
  GLAY_Unit room;     ///< What there is for the flow.
  GLAY_Unit width;
  GLAY_Size percent_block;
  GLAY_Scrollport scrollport;
  /* What the layout of its flow found. */
  GLAY_RegionRoom asked; ///< With what `held` was laid out,
  GLAY_RegionAround * told; ///< and with what round it.
  const GLAY_Box * shown; ///< The root whose boxes it shows,
  GLAY_BreakToken * begins; ///< and where in them, a reference; NULL: at the start.
  const GLAY_BreakToken * met; ///< That, as the fragment before it says it: GLAY_Feed holds it.
  uint8_t lost;       ///< GLAY_TokenLost: where it goes on has no place in its own boxes, so that it shows those of the one before it.
  bool open;          ///< It had no end; then
  GLAY_ConstraintSpace space; ///< the flow was laid out in this, but for what was round it.
  bool unsettled;     ///< No layout has it where the flow was laid out for.
  size_t held;        ///< Its fragment among those of the flow (GLAY_NamedFlow::feed), the first where it has columns; SIZE_MAX for none.
  size_t held_end;    ///< And the one after its last.
  bool spans;         ///< A box in those spans its columns.
  bool over;          ///< Its columns do not hold what it has.
  bool leaves;        ///< It is the last of the fragment boxes its element has, and there is more for another.
  GLAY_Unit measure;  ///< How high its box is,
  GLAY_RegionAround * sized; ///< with that round it.
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  GLAY_SnapReport snap; ///< What was moved to a line grid in it.
  bool shows;         ///< The fragment goes into the box.
  GLAY_RegionState state;
} GLAY_RegionRecord;

/** A record for a region of flow `flow` that is in flow `in`, to give its box the mode of; freed with the flows. */
/* `number`: a fragment box's; 0 for another region. */
GLAY_Result glay__region_make(GLAY_Context * c, size_t flow, size_t in, uint64_t number, GLAY_RegionRecord ** out, GLAY_Error * error);
/** Its box is made, `node` the region's element. */
GLAY_Result glay__region_place(GLAY_Context * c, GLAY_RegionRecord * region, GLAY_Box * box, GLAY_Node node, GLAY_Error * error);
/** Whether `box` is a region's box for its part of a flow. */
bool glay__region_content(const GLAY_Box * box);
/** Where `box` is a fragment box of a flex or a grid container, that container, the root of its flow; else NULL. The properties for a block
    container are not for such a box, nor are the other's. */
const GLAY_Box * glay__region_flex(const GLAY_Box * box);
/** Whether what is in `box` is clamped, if `box` is a line-clamp container, in the root of the flow it is a fragment box for. */
bool glay__region_clamped(const GLAY_Box * box);
/** Whether `box` is a fragment box after the first there is of its element: what is known by element is of that one. */
bool glay__region_later(const GLAY_Box * box);

/** Which fragment box of its element `box` is, from 1; 0 where it is none. */
uint64_t glay__region_number(const GLAY_Box * box);
/** The root of the flow that fragment box `box` shows a part of; NULL: it is no fragment box. */
const GLAY_Box * glay__region_shown(const GLAY_Box * box);
/** Whether `child` is a child of the grid container that `box` is a fragment box of. */
bool glay__region_grid_child(const GLAY_Box * box, const GLAY_Box * child);
/** What styles are asked for in for what is in `root`, the root of a flow whose glay__box_set_around() was called: NULL for nothing. */
GLAY_GenWithin * glay__region_within(const GLAY_Box * root);
void glay__region_records_free(const GLAY_Allocator * allocator, GLAY_NamedFlow * flow);

/** Lay the box tree out, and the named flows in it. Each flow is laid out at most four times, however deep regions are in other flows.
    `*again`: there is no result, since the elements with fragment boxes (gen_fragments.h) are to have another number of them. */
GLAY_Result glay__regions_lay_out(GLAY_Context * c, const GLAY_Environment * env, bool * again, GLAY_LayoutResult ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REGION_H
