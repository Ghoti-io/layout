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
 * Exclusions (CSS Exclusions 1): the boxes a containing block has with a `wrap-flow` that is not `auto`, once it has been laid out without
 * a wrapping context, and what its content wraps around when it is laid out again (wrap_flow.c). Whoever lays the containing block out
 * (block.c, viewport.c) keeps a GLAY_WrapSet of the first layout's boxes for the second.
 */

#ifndef GHOTI_IO_GLAY_WRAP_FLOW_H
#define GHOTI_IO_GLAY_WRAP_FLOW_H

#include <ghoti.io/layout/macros.h>

#include "float_internal.h"
#include "flow_internal.h"
#include "wrap.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Whether `box`, a block-level box its containing block has placed, is an exclusion, and which sides of it lines may be on. */
bool glay__wrap_flow(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_ExclusionSide * side);

/** Whether a box of `style` becomes one if it is block-level. */
bool glay__wrap_flow_set(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether what is outside `box` is wrapped around by its content: it has some, and `wrap-through` does not stop it. */
bool glay__wrap_through(const GLAY_FlowProps * props, const GLAY_Box * box);

/** An exclusion, as it is laid out where nothing is wrapped around. */
typedef struct GLAY_WrapItem {
  const GLAY_Box * box;
  GLAY_LayoutResult * res;  ///< A reference.
  size_t child;             ///< Which child of that layout's fragment it was,
  size_t placed;            ///< and which it is in the layout after it; SIZE_MAX before it is one.
  GLAY_LogicalRect rect;    ///< Its border box in the containing block's.
  GLAY_WrapShape * area;    ///< Its exclusion area; NULL for an empty one.
  GLAY_LogicalOffset inset; ///< Where its border box starts in the area's coordinates, from their line-left.
  GLAY_ExclusionSide side;
  const GLAY_Box * within;  ///< The inline box that is its containing block, whose content alone wraps around it; NULL: that is what the set is of.
  size_t rank;              ///< How it is painted among the others: glay__wrap_set_ready().
  struct GLAY_WrapLevel * level;
  size_t levels;
} GLAY_WrapItem;

/** The exclusions of one containing block: zeroed for none. Ready (glay__wrap_set_ready()), they are in painting order, the last on top. */
typedef struct GLAY_WrapSet {
  const GLAY_Allocator * a;
  GLAY_FragmentBuilder * from; ///< The fragment they were in; owned.
  GLAY_WrapItem * item;
  size_t count, cap;
  struct GLAY_WrapKey * by_box; ///< The items in the order of their boxes' addresses.
  /* In fragmentainers the places are those of the containing block laid out unbroken, its fragments put end to end. */
  bool fragmented;    ///< The boxes are in a fragment of it: what is positioned is laid out there as any such box,
  bool pages;         ///< and it is the initial containing block, in pages, where what is fixed is on every page;
  GLAY_Unit passed;   ///< so much of it is before this fragment.
} GLAY_WrapSet;

/** `box`, laid out with the answer `res` and now child `child` of its containing block's fragment, is kept where it is an exclusion. `within` is the inline box
    that is its containing block, or NULL. */
GLAY_Result glay__wrap_set_note(const GLAY_Allocator * a, const GLAY_FlowProps * props, GLAY_WrapSet * set, const GLAY_Box * box,
    const GLAY_Box * within, const GLAY_LayoutResult * res, size_t child, GLAY_Error * error);

/** What glay__wrap_set_ready() reads of the containing block. */
typedef struct GLAY_WrapHolder {
  const GLAY_FlowProps * props;
  const GLAY_StyledTree * tree;
  const GLAY_Limits * limits;
  const GLAY_Box * box;     ///< It.
  GMARK_CSS_Flow flow;
  GLAY_Unit cb_inline;      ///< The inline size a percentage `shape-margin` is of.
  bool * clamped;
} GLAY_WrapHolder;

/**
 * The containing block has been laid out with nothing to wrap around, into `*builder`, which the set takes: the exclusion areas, and the
 * order. `*lacks` is a box whose `shape-outside` is an image the caller cannot give, or NULL.
 */
GLAY_Result glay__wrap_set_ready(GLAY_WrapSet * set, const GLAY_WrapHolder * holder, GLAY_FragmentBuilder ** builder, const GLAY_Box ** lacks,
    GLAY_Error * error);

/** The item that is `box`; NULL where none is, or for a NULL set. */
GLAY_WrapItem * glay__wrap_set_find(const GLAY_WrapSet * set, const GLAY_Box * box);

/** The boxes of `list` from `from` on that are items: laid out, not to be again. In a fragment, but for positioned ones. */
void glay__wrap_set_have(const GLAY_WrapSet * set, GLAY_OofList * list, size_t from);

/** `outer` (NULL: nothing) and besides the exclusions, for a containing block whose place in the context `frame` says. The content of
    item `i` wraps around glay__wrap_outer(`*out`, i + 1): the exclusions painted over it. */
GLAY_Result glay__wrap_set_context(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_ContextFrame * frame, GLAY_WrapContext * outer,
    GLAY_WrapContext ** out, GLAY_Error * error);

/** What of `wrap`, made by glay__wrap_set_context() of `set`, item `i` wraps around: what is painted over it. */
GLAY_WrapContext * glay__wrap_set_over(const GLAY_WrapSet * set, GLAY_WrapContext * wrap, size_t i);

/** How much is before this fragment of what `box`, an item, is placed in. */
GLAY_Unit glay__wrap_set_passed(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_Box * box);

/** Whether `box`, an item whose first or only fragment `f` is at `at` in this fragment, is elsewhere than it was found to be. */
bool glay__wrap_set_moved(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_Box * box, const GLAY_Fragment * f,
    GLAY_LogicalOffset at);

/** glay__wrap_set_place(), also in a fragment: the whole box, where it starts in this one. */
GLAY_Result glay__wrap_set_copy(const GLAY_FlowProps * props, GLAY_WrapSet * set, size_t i, GLAY_FragmentBuilder * builder, GLAY_Error * error);

/** Item `i` where it was, as the next child of `builder`. In a fragment this does nothing: glay__wrap_set_copy() places those that are
    in the flow, and positioned ones are laid out there as any positioned box. */
GLAY_Result glay__wrap_set_place(GLAY_WrapSet * set, size_t i, GLAY_FragmentBuilder * builder, GLAY_Error * error);

void glay__wrap_set_free(GLAY_WrapSet * set);

/**
 * What the content of `box`, which has a formatting context of its own and its border box at `rect` in a box of `flow` that `frame` places,
 * wraps around of `wrap`: `*out` is a reference, NULL for nothing. The size of `rect` is read where the box is of another writing mode.
 */
GLAY_Result glay__wrap_into(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_ContextFrame * frame, const GMARK_CSS_Flow * flow,
    const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, bool * clamped, GLAY_Error * error);

/** The block size of `box`, in its own writing mode, of its `size` in a box of `flow`. */
GLAY_Unit glay__wrap_block_size(const GMARK_CSS_Flow * flow, const GLAY_Box * box, GLAY_LogicalSize size);

/** What boxes whose places follow from their sizes were last told they are to wrap around: zeroed for nothing. */
typedef struct GLAY_WrapTold {
  struct GLAY_WrapToldBox {
    const GLAY_Box * box;
    GLAY_WrapContext * wrap; ///< A reference.
    GLAY_LineTold line;      ///< What it is told of the line grid of its parent.
    size_t order;            ///< The how many-th it was added.
  } * at;                    ///< In the order of the boxes' addresses.
  size_t count, cap;
} GLAY_WrapTold;

/** What `box` was told; NULL for nothing. */
const struct GLAY_WrapToldBox * glay__wrap_told_box(const GLAY_WrapTold * told, const GLAY_Box * box);
/** Whether two, sorted, tell the same boxes the same. */
bool glay__wrap_told_equal(const GLAY_WrapTold * a, const GLAY_WrapTold * b);
GLAY_WrapContext * glay__wrap_told(const GLAY_WrapTold * told, const GLAY_Box * box);
/** Add a box; glay__wrap_told_sort() after the last. */
GLAY_Result glay__wrap_told_add(const GLAY_Allocator * a, GLAY_WrapTold * told, const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LineTold * line,
    GLAY_Error * error);
void glay__wrap_told_sort(GLAY_WrapTold * told);
void glay__wrap_told_free(const GLAY_Allocator * a, GLAY_WrapTold * told);

/** What the boxes of a flex or grid container are laid out with, for the algorithm: the items that are none, and what each is told. */
typedef struct GLAY_WrapItems {
  const GLAY_WrapSet * set;
  const GLAY_WrapTold * told;
  GLAY_LineGrid lines; ///< The line grid their container is in, or makes, from its content box: what one not told yet is told.
} GLAY_WrapItems;

/** Lay `box`, an item, out in `space` with what it was told. */
void glay__wrap_items_tell(const GLAY_WrapItems * items, const GLAY_Box * box, GLAY_ConstraintSpace * space);

/** Whether a flex or grid item stays out of the algorithm: it is an exclusion that is held where it was. */
bool glay__wrap_items_skip(const GLAY_WrapItems * items, const GLAY_Box * box);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GLAY_WRAP_FLOW_H */
