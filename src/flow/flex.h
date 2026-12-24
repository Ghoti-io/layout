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
 * The flex layout algorithm (CSS Flexible Box Layout 1, 9) over a flex container's items, run by the container's
 * mode (block.c), which lays out the container's own box. Every question to an item is a request of the run.
 *
 * Built so far: one line, in every flex-direction, writing mode and direction, with auto margins on the items. Box
 * generation refuses by name whatever else a container or item asks for (context.c), and such a value reads here as
 * the property's initial one.
 */

#ifndef GHOTI_IO_GLAY_FLEX_H
#define GHOTI_IO_GLAY_FLEX_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"
#include "gaps.h"

/** Whether an item's line was settled in an earlier fragment of another inline size. */
typedef enum GLAY_FlexKeep {
  GLAY_FLEX_KEEP_NONE = 0, ///< No: it is collected as any.
  GLAY_FLEX_KEEP_STARTS,   ///< It begins such a line,
  GLAY_FLEX_KEEP_GOES_ON   ///< or goes on in the line of the item before it.
} GLAY_FlexKeep;

/** What the container's box gives the algorithm, all in its content box. */
typedef struct GLAY_FlexInput {
  const GLAY_FlowProps * props;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_Unit content_inline;           ///< The container's content inline size (zero while it is being found, `inline_indefinite`).
  bool inline_indefinite;             ///< It is being found (an intrinsic size): a percentage of it is cyclic, and resolves against nothing.
  const GLAY_Size * percent_block;    ///< What the items' block-axis percentages resolve against: the container's block size where that is definite.
  const GLAY_Size * content_block;    ///< The container's content block size where it is known (definite, or imposed on it), or indefinite.
  GLAY_Unit min_block;                ///< Its min block size (content box),
  bool has_max;                       ///< and whether it has a max block size,
  GLAY_Unit max_block;                ///< which is this.
  GLAY_BlockCalc calc;                ///< What its automatic block size goes through besides (`sv` NULL: nothing).
  const GLAY_Scrollport * scrollport; ///< The nearest scroll container, for the items' spaces.
  GLAY_Unit ortho_room;               ///< Where an item is orthogonal: the room its inline size fits into, in the container's block axis (CSS Writing Modes 4, 7.3.1).
  void (*absorb)(void * user, const GLAY_Dependencies * deps); ///< Take what an item's answer read.
  void * user;
  const struct GLAY_WrapItems * wrapped; ///< The items' exclusions and what they wrap around; or NULL.
  bool wraps;                         ///< It is a row that wraps, for glay__flex_contribution().
  bool sizes_only;                    ///< Stop once the lines' cross sizes are known (the intrinsic cross size, 9.9.2): no item is stretched or placed.
  bool * clamped;
  const uint8_t * keeps;              ///< NULL, or a GLAY_FlexKeep for each item in order-modified order: what a break left of its line stays together.
} GLAY_FlexInput;

/** One item as the algorithm left it. */
typedef struct GLAY_FlexPlaced {
  const GLAY_Box * box;
  const GLAY_LayoutResult * result; ///< Its final layout, held by the state.
  GLAY_Unit inline_offset;          ///< Its border box's offset in the container's content box,
  GLAY_Unit block_offset;
  GLAY_Unit margin[4];              ///< its used margins: inline start, inline end, block start, block end.
  GLAY_Baselines baselines;         ///< Its own baselines from its border box's block-start edge, as the container takes them.
  bool again;                       ///< Of one in a container that breaks: earlier pages show it too (glay__fragment_builder_set_child_again()).
} GLAY_FlexPlaced;

typedef struct GLAY_Flex GLAY_Flex;

/** A `row-gap` or `column-gap` of `style` (CSS Box Alignment 3, 8): `normal` is zero in a flex container, a percentage is of
    `*basis` and zero where there is none. */
GLAY_Result glay__flex_gap(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GLAY_Unit * basis,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** Whether a box of `style` is a scroll container in the axis `main_inline` names of `flow`. */
bool glay__scroll_overflow(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool main_inline);

/** Run the algorithm on from where `*state` (NULL at first) is: `*waiting` when an item was asked for, else it is done. */
GLAY_Result glay__flex_run(GLAY_Flex ** state, GLAY_ModeStep * step, const GLAY_FlexInput * in, bool * waiting,
    GLAY_Error * error);

/** What an item that is a table has between its wrapper's edges and its content's, beside its padding and border. */
typedef struct GLAY_FlexTable {
  GLAY_TableEdges edges; ///< Its borders in the collapsed model.
  GLAY_Unit captions;    ///< How high its captions are, where that is known.
} GLAY_FlexTable;

/**
 * A row item's min-content and max-content contributions to its container's intrinsic main size (CSS Flexbox 1, 9.9.1):
 * `outer`, its contributions as a block-level box (margins included, `auto` margins and cyclic percentages as zero), capped
 * by its flex base size where it cannot grow, floored by it where it cannot shrink, and held to its min and max main size,
 * the automatic minimum among them. The min-content one in a row that wraps leaves the flex base size out, so it
 * can be the larger of the two. `sizes` are the item's own min-content and max-content sizes, border box. `in` is
 * the container's, with `inline_indefinite` set. `table`: what counts as border and padding of an item that is a table, NULL for another.
 */
GLAY_Result glay__flex_contribution(const GLAY_FlexInput * in, const GLAY_Box * item, const GLAY_Intrinsic * outer,
    const GLAY_Intrinsic * sizes, const GLAY_FlexTable * table, GLAY_Intrinsic * out, GLAY_Error * error);

/** The sum of the lines' cross sizes and the gaps between them, once the run is done (or stopped by `sizes_only`). */
GLAY_Unit glay__flex_lines_total(const GLAY_Flex * state);

/** Which of the container's logical axes it lays out in reverse: `row-reverse` and `column-reverse` the main axis,
 * `wrap-reverse` the cross one. A scroll container's scroll origin is at the end of such an axis (CSS Overflow 3, 2.3). */
void glay__flex_reversed(const GLAY_Flex * state, bool * inline_axis, bool * block_axis);

/**
 * Where a row item will be stretched to a definite height while its container's contributions are measured (CSS Flexbox 1,
 * 9.8), make `block` that definite border-box block size; leave it as it is otherwise. `in` as for
 * glay__flex_contribution().
 */
GLAY_Result glay__flex_measure_stretch(const GLAY_FlexInput * in, const GLAY_Box * item, GLAY_Size * block, GLAY_Error * error);

/**
 * How an absolutely positioned child of the container sits on its static position (CSS Flexbox 1, 4.1: as though it were the
 * sole flex item, whose size its alignment then places): for the main and the cross axis, -1 at the container's logical
 * start, 0 centered, 1 at its logical end. `*safe` when its own alignment is `safe`, which is not
 * built.
 */
/* `flex-line-count`, at least 1; `style` may be NULL. */
uint64_t glay__flex_line_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property);

/* The `flex-line-count` of a balancing container (1 for any other), which its max-content main size depends on. */
uint64_t glay__flex_balanced_minimum(const GMARK_CSS_Computed_Style * style, const GLAY_FlowProps * props);

void glay__flex_static_align(const GLAY_FlexInput * in, const GLAY_Box * child, int * main, int * cross, bool * column, bool * safe);

size_t glay__flex_count(const GLAY_Flex * state);
/**
 * The item a flex container's first (or `last`) baseline is taken from (CSS Flexbox 1, 8.5), by index in the order the items
 * are given by glay__flex_item(), and with `*item_last` whether it is that item's last baseline: the items of the startmost
 * (endmost) line that are baseline-aligned first, else those aligned the other way, else the first (last) that has a baseline
 * of its own, else the first (last) item, whose baseline the caller synthesizes. `(size_t)-1` when there is no item.
 */
size_t glay__flex_baseline_item(const GLAY_Flex * state, bool last, bool * item_last);
/**
 * The cross size of a row container whose height is automatic (CSS Flexbox 1, 9.4 step 15: its lines'), which is more than its
 * items reach where a line is made taller than they are (baseline alignment with a collapsed item, a strut); 0 where the height
 * is definite or the container is a column.
 */
GLAY_Unit glay__flex_cross_extent(const GLAY_Flex * state);
/** The container's automatic block size as its lines give it, which a calc-size() is put on once; false where it was not found. */
bool glay__flex_automatic(const GLAY_Flex * state, GLAY_Unit * out);
void glay__flex_item(const GLAY_Flex * state, size_t index, GLAY_FlexPlaced * out);
/**
 * The gaps of a container the run is done with (gaps.h), in the border box the content box starts at (`inline_start`,
 * `block_start`) of.
 */
GLAY_Result glay__flex_gaps(const GLAY_Flex * state, const GLAY_Allocator * a, GLAY_Unit inline_start, GLAY_Unit block_start,
    GLAY_FragmentGaps ** out, GLAY_Error * error);
/** The item of the flex container `box` that is at its block-start (`after`: block-end) edge, before layout. Of one line along the
    inline axis all are: that is the first of them, and with `beside`, one of them, the next. NULL where there is none, or lines are
    wrapped to, which only layout tells. */
const GLAY_Box * glay__flex_end_box(const GLAY_FlowProps * props, const GLAY_Box * box, bool after, const GLAY_Box * beside);
void glay__flex_free(const GLAY_Allocator * a, GLAY_Flex * state);

#endif // GHOTI_IO_GLAY_FLEX_H
