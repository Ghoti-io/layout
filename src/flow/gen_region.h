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
 * Named flows and regions as box generation sees them (gen_region.c; CSS Regions 1; design.md section 21). One walk of the styled tree
 * finds them all before a box is made, since a flow's content may come before its first region, or have none.
 */

#ifndef GHOTI_IO_GLAY_GEN_REGION_H
#define GHOTI_IO_GLAY_GEN_REGION_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"
#include "fragment_feed.h"
#include "gen_within.h"
#include "region_graph.h"

#ifdef __cplusplus
extern "C" {
#endif

struct Frame;
struct GLAY_RegionRecord;

/** An element that is in a named flow by its own `flow-into`, or could be a region. */
typedef struct GLAY_RegionElement {
  GLAY_Node node;
  GLAY_Pseudo pseudo; ///< NONE, or the pseudo-element of `node` it is, which is here for its fragment boxes alone.
  size_t into;        ///< The flow it goes into, or its content does; GLAY_NO_FLOW for none.
  bool content;       ///< Its content does.
  bool region;        ///< It is a region, of the flow `from`.
  bool own;           ///< It has fragment boxes (gen_fragments.h): each is a region of the flow `from`.
  size_t boxes;       ///< Such: the flow without a name that its content is; GLAY_NO_FLOW where a `flow-from` puts another in its boxes.
  size_t from;        ///< The flow its `flow-from` names, or `boxes`; GLAY_NO_FLOW for none.
  size_t next_member; ///< The element after it in the flow it goes into, in document order; GLAY_NO_FLOW for the last.
  struct GLAY_RegionRecord * first_box; ///< With `own`: its first box, the others being next to it, with which its content went where it
                                        ///< goes; NULL before there is one.
  bool closed;        ///< Such: a box of it is the last for its style.
  bool walked;        ///< Such: box generation has come to it, and it does not skip its contents.
} GLAY_RegionElement;

/** The boxes made of the content of a flow. An element with `continue: fragments` has them more than once where what is in it has other styles
    in one of its fragment boxes than in another: each holds all of the content, of which a layout shows what is in those boxes. */
typedef struct GLAY_FlowTree {
  GLAY_GenWithin * as; ///< The first fragment box they are for.
  bool plain;          ///< What is in it has the styles it has in the element itself: nothing asks for them in the box.
  GLAY_Box * root;     ///< GLAY_NamedFlow::root of these; NULL while no box of the element is made.
  unsigned char value[GMARK_CSS_COMPUTED_HASH_LENGTH]; ///< The box's style.
} GLAY_FlowTree;

/** A fragment box's style that was compared (glay__gen_fragment_tree()). */
typedef struct GLAY_FlowChecked {
  unsigned char value[GMARK_CSS_COMPUTED_HASH_LENGTH];
  uint64_t number;
  size_t tree;
} GLAY_FlowChecked;

/** A named flow. */
typedef struct GLAY_NamedFlow {
  char * name; ///< Owned, NUL-terminated.
  size_t name_length;
  GLAY_Node scope; ///< The element with style containment its name is scoped to; NULL for the document.
  uint64_t hash;
  bool shown;             ///< It has a region that has a box: its content makes boxes.
  size_t place;           ///< Its place in the order of layout: before every flow with a region in it.
  GLAY_Node first_region; ///< NULL for none.
  GLAY_Pseudo first_pseudo; ///< And which pseudo-element of it that is.
  size_t first_member, last_member;
  struct GLAY_RegionRecord * regions, * last_region; ///< Its region chain, in document order (region.h): owned.
  bool holds_regions;   ///< There is a region of another flow in it.
  GLAY_Feed feed;       ///< Its fragments.
  uint64_t layouts;     ///< How many of them the last layout of the document asked for.
  GMARK_CSS_Flow flow;  ///< Its writing mode, which is its first region's.
  GLAY_Box * root;      ///< The box its content is in: anonymous, and not among the children of its parent, the initial containing block.
  struct Frame * frame; ///< What box generation keeps of it from one of its elements to the next; NULL before the first.
  size_t at;            ///< While it is walked in: 1 more than its frame. Else 0.
  GLAY_FragmentWithin within; ///< What its first region says of the root.
  bool left;            ///< The last layout of it had no more regions for all that is in it.
  bool own;             ///< It is the content of an element with `continue: fragments`, which is `first_region`; it has no name.
  /* Such, of an element and no pseudo-element: */
  GLAY_FlowTree * trees; ///< its boxes, once a fragment box of it was met; `root` is of the last that was made.
  size_t tree_count, tree_cap;
  size_t tree_next;     ///< Which are for the fragment box being made.
  struct GLAY_CounterMark * mark; ///< Where the counters stand before the content, for each but the first; NULL while none is to come.
  GLAY_FlowChecked checked[4];
  size_t check_count;   ///< How many it has seen.
} GLAY_NamedFlow;

/** All of a box tree. */
typedef struct GLAY_Regions {
  bool on;     ///< There are some.
  bool looked; ///< They were looked for: with `on` false there are none.
  bool own;    ///< Some are of fragment boxes.
  bool wanted; ///< A style was met that asks for them, by a generation that did not look for any.
  GLAY_RegionElement * elements;
  size_t element_count, element_cap;
  size_t * slots; ///< An open addressing table over `elements`, by node: 1 more than the index.
  size_t slot_cap;
  GLAY_NamedFlow * flows;
  size_t flow_count, flow_cap;
  size_t * flow_slots; ///< One over `flows`, by scope and name.
  size_t flow_slot_cap;
  GLAY_Region * facts; ///< glay_context_regions(): made when first laid out.
  size_t fact_count;
  GLAY_GenWithin * within; ///< All that styles were asked for in.
} GLAY_Regions;

/** Whether the computed `content` of a pseudo-element is `none`, or the `normal` that computes to it on ::before and ::after. */
bool glay__gen_pseudo_no_content(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `style` has a `flow-from` that names a flow. */
bool glay__gen_region_named(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `style` has a `flow-into` or a `flow-from` that names a flow. */
bool glay__gen_region_wanted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Find the flows and regions of the tree under `root`, into the context's. Nothing is found when it fails. */
GLAY_Result glay__gen_regions_find(GLAY_Context * c, GLAY_Node root, GLAY_Error * error);

/** The root of the `i`th boxes made of `flow`'s content, from 0; NULL for none. */
GLAY_Box * glay__gen_flow_root(const GLAY_NamedFlow * flow, size_t i);

/** Whether something in `element` goes into a flow, shows one or has fragment boxes. */
bool glay__gen_region_in(const GLAY_Context * c, GLAY_Node element);

void glay__gen_regions_free(const GLAY_Allocator * allocator, GLAY_Regions * regions);

/** What is known of element `node`; NULL for one with neither property. */
const GLAY_RegionElement * glay__gen_region_find(const GLAY_Regions * regions, GLAY_Node node, GLAY_Pseudo pseudo);

/** The same, of one that is there, to say how far the walk has come with it. */
GLAY_RegionElement * glay__gen_region_at(GLAY_Regions * regions, GLAY_Node node, GLAY_Pseudo pseudo);

/** The first element inside `top` after `after` and all that is in it (NULL: from the start) that goes into a flow, or whose content
    does, in document order; NULL for none. */
GLAY_Node glay__gen_region_next(const GLAY_Context * c, GLAY_Node top, GLAY_Node after);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GEN_REGION_H
