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
 * The boxes of an element with `continue: fragments` (gen_fragments.c; CSS Overflow 5, "Fragmented Overflow"; design.md section 21). The
 * element's content is a flow of its own and its boxes are the regions of it (gen_region.h, region.h). How many there are its content
 * decides, so it is found by laying out: with one, and with more as long as something is left over.
 */

#ifndef GHOTI_IO_GLAY_GEN_FRAGMENTS_H
#define GHOTI_IO_GLAY_GEN_FRAGMENTS_H

#include <ghoti.io/layout/macros.h>

#include "gen_region.h"

#ifdef __cplusplus
extern "C" {
#endif

/** How many boxes an element has in the box tree that is next made. */
typedef struct GLAY_FragmentCount {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  uint64_t boxes;
  uint64_t few;  ///< With so many something was left over; 0 for none tried.
  uint64_t many; ///< With so many nothing was; 0 for none tried.
} GLAY_FragmentCount;

/** The search for them all. It outlives the box trees it has made. */
typedef struct GLAY_FragmentSearch {
  bool on; ///< The box tree is one of a search; else the last was the answer, and what changes begins another.
  GLAY_FragmentCount * counts; ///< An open addressing table, by node and pseudo-element; a free place has a NULL one.
  size_t count, cap;
} GLAY_FragmentSearch;

/** The entry of `n`, or of its pseudo-element, or a place without a node; NULL for an empty table. */
GLAY_FragmentCount * glay__gen_count_at(const GLAY_FragmentSearch * search, GLAY_Node n, GLAY_Pseudo pseudo);

/** That entry, made with one box if there is none; NULL when there is no memory for it. */
GLAY_FragmentCount * glay__gen_count_of(const GLAY_Allocator * allocator, GLAY_FragmentSearch * search, GLAY_Node n, GLAY_Pseudo pseudo);

/** Whether `style` is one of an element with fragment boxes. */
bool glay__gen_fragments_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Find which boxes of the content of `flow` (GLAY_NamedFlow::trees) fragment box `number` of `n`, whose style is `box`, is to show: into its
    `tree_next`. `inside`: some rule is for what is in that box. What the style asks that is not built is refused. */
GLAY_Result glay__gen_fragment_tree(GLAY_Context * c, GLAY_NamedFlow * flow, GLAY_Node n, const GMARK_CSS_Computed_Style * box, uint64_t number, bool inside,
    GLAY_Error * error);

/** Whether pseudo-element `pseudo` may have fragment boxes. */
bool glay__gen_fragments_pseudo(GLAY_Pseudo pseudo);

/** Whether box `number` of element `n`, or of its pseudo-element, just made or found to be `display: none`, has one after it in this box tree. */
bool glay__gen_fragment_more(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, uint64_t number);

/** A layout begins that keeps nothing of the last. `*again`: the box tree has the boxes of another search, so it is to be made again. */
void glay__gen_fragments_begin(GLAY_Context * c, bool * again);

/** The flows are laid out: whether every element has as many boxes as its content needs, or `*again` as above. */
GLAY_Result glay__gen_fragments_judge(GLAY_Context * c, bool * again, GLAY_Error * error);

void glay__gen_fragments_free(const GLAY_Allocator * allocator, GLAY_FragmentSearch * search);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GEN_FRAGMENTS_H
