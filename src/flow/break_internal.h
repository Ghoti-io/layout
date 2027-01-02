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
#include "placed.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The least a flow goes on by in one fragmentainer: a CSS px, in the units of layout (`env` may be NULL). */
GLAY_Unit glay__least_progress(const GLAY_Environment * env);

/**
 * Make `space` that of the root of a fragmented flow in fragmentainer `index` of its context (counted from 0), which
 * goes on from `from` (NULL in the first): the box starts where the fragmentainer does, with no float before it. One
 * less than 1px high counts as 1px (CSS Fragmentation 3, 4.4: "UAs must assume a minimum fragmentainer block size of 1px"):
 * glay__least_progress() of `space->environment`, which is to be set before.
 * `enclosing` is as in ::GLAY_Fragmentainer.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_LIMIT past `max_fragmentainers`.
 */
GLAY_Result glay__fragmentainer_enter(GLAY_ConstraintSpace * space, GLAY_FragmentationKind kind, GLAY_Unit block_size,
    uint8_t enclosing, uint64_t index, const GLAY_BreakToken * from, const GLAY_Limits * limits, GLAY_Error * error);

/** Make the fragmentainer of `space`, just entered, one with no end (GLAY_Fragmentainer::endless). */
void glay__fragmentainer_endless(GLAY_ConstraintSpace * space);

/** Whether `f` (NULL: none) is a page, lies in one, or is measured for one (GLAY_Fragmentainer::paged): there a box that cuts off or scrolls what is in it breaks, in columns too
 * (design.md, section 16). */
static inline bool glay__fragmentainer_paged(const GLAY_Fragmentainer * f) {
  return f && (f->paged || (f->kind != GLAY_FRAGMENTATION_NONE &&
      (f->kind == GLAY_FRAGMENTATION_PAGE || (f->enclosing & GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE)))));
}

/** Whether a break as good as `a` is better than one as good as `than`: the text drops `orphans` and `widows` together. */
static inline bool glay__break_better(GLAY_BreakAppeal a, GLAY_BreakAppeal than) {
  return (a == GLAY_BREAK_APPEAL_WIDOWS ? GLAY_BREAK_APPEAL_ORPHANS : a) > (than == GLAY_BREAK_APPEAL_WIDOWS ? GLAY_BREAK_APPEAL_ORPHANS : than);
}

/** Whether no break may divide `box`, in a flow of `in`: what cuts or scrolls its overflow in a column, and in either kind of
    fragmentainer what is replaced, has size containment, or has another writing mode. */
bool glay__break_never(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box);

/** What `break-before` (`after` false) or `break-after` of `style` asks for. */
GLAY_BreakWish glay__break_wish(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool after);

/**
 * What the break properties at one end of `box` ask for: of the box itself and, down its first or last children, of each
 * whose value propagates out to it (CSS Fragmentation 4, 3.1). Of a table that is by its order of display, and of a row
 * by all its cells. `in` and `f` are as in glay__break_never().
 */
GLAY_BreakWish glay__break_wish_at(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box, bool after);

/** The name of the page that `box` starts on, or with `after` ends on: its start or end page value (CSS Paged Media 3, 7.1). NULL is
    the page with no name. */
const GMARK_CSS_Value * glay__page_name(const GLAY_FlowProps * props, const GLAY_Box * box, bool after);

/** The name of the page that `from` goes on on: of what begins there, or of the innermost box that does. */
const GMARK_CSS_Value * glay__page_name_from(const GLAY_FlowProps * props, const GLAY_BreakToken * from);
/** The row a token of a table's grid goes on with, or the group of one that has no box (table.c); NULL where only cells go on. */
const GLAY_Box * glay__table_token_row(const GLAY_BreakToken * from);
/** Whether what goes on from `from` (NULL: the document, of the box `icb`) lies as it did when the last serial given was `made`, wherever a
    change before it has been: page.c. */
bool glay__break_stands(const GLAY_FlowProps * props, const GLAY_BreakToken * was, const GLAY_BreakToken * from, uint64_t made);
/** Whether two boxes that meet at a class A break point are on pages of different names, which forces a page break between them. */
bool glay__page_changes(const GLAY_FlowProps * props, const GLAY_Box * before, const GLAY_Box * after);

/** Whether a break is forced somewhere in `box`, in whatever kind of fragmentainer, by what is not in a monolithic box in it. */
bool glay__break_forces(const GLAY_FlowProps * props, const GMARK_CSS_Flow * in, const GLAY_Fragmentainer * f, const GLAY_Box * box);

/** Reduce what `wish` forces to the contexts the box is in, and its side to a page's; false: it forces nothing here. */
bool glay__break_wish_here(const GLAY_Fragmentainer * f, GLAY_BreakWish * wish);

/** What a fragment of a box with `box-decoration-break: clone` takes from its fragmentainer for the edges it repeats; zero in one
    that repeats none. */
typedef struct GLAY_ClonedEdges {
  GLAY_Unit start, end; /* border and padding, of the block axis */
} GLAY_ClonedEdges;

/**
 * Leave in `border` and `padding` what a fragment of a box of `style` (NULL: an anonymous box) has at its block-start edge, and
 * answer what it repeats. `from` is the token it goes on from, NULL in its first fragment. By `slice` a box has its start edges in the
 * first fragment and its end edges in the last (CSS Fragmentation 3, 5.4); by `clone` every fragment has both. A fragment
 * after the box has ended has none by either: it only holds what overflows the box.
 */
GLAY_ClonedEdges glay__fragment_edges(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_BreakToken * from,
    GLAY_Edges * border, GLAY_Edges * padding, bool * clamped);

/** Make `f`, the fragmentainer of a box, that of its content: what is between the edges it repeats. They are no progress, so what is
    right after them is at the start of it. */
void glay__fragmentainer_within(GLAY_Fragmentainer * f, const GLAY_ClonedEdges * edges, bool * clamped);

/** The contexts whose breaks `break-inside` of `style` avoids: bits as in GLAY_BreakWish::avoid. */
uint8_t glay__break_inside(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/**
 * Where the root of a fragmented flow, laid out in a fragmentainer to `res`, is to break instead, or NULL where that break
 * stands: a better one was passed. The root is then laid out once more in the same space with this for
 * GLAY_ConstraintSpace::stop_at, and that answer stands whatever it says itself. Borrowed from `res`.
 */
GLAY_BreakPoint * glay__fragmentainer_better(const GLAY_LayoutResult * res);

/**
 * Whether the fragmented flow, now laid out to its end, is to be laid out again: `res`, its fragment `index`, found positioned boxes that
 * begin in an earlier one, as a box does that is placed by the end of a containing block that breaks. They are added to `*placed`, which is
 * GLAY_ConstraintSpace::placed of the next layout, and `*from` becomes the first fragment to lay out again where it is greater. Asked of
 * every fragment in turn, with `*from` as SIZE_MAX, it leaves that where the flow stands. Every time brings the places of
 * boxes that had none, so at most as many are needed as such containing blocks are nested.
 */
GLAY_Result glay__fragmentainer_placed(const GLAY_Allocator * allocator, const GLAY_LayoutResult * res, size_t index, GLAY_PlacedBoxes ** placed,
    size_t * from, GLAY_Error * error);

/** What a monolithic box answers a resume with: an internal error. It never breaks; one taller than its page is laid out whole
    on each page that shows a part of it, by the box around it. */
GLAY_Result glay__monolith_resume(GLAY_ModeStep * step, GLAY_Error * error);

/** Where a box that is no flow of blocks goes on, as its token holds it: a row or a line of it. */
typedef struct GLAY_RowPlace {
  uint32_t flow; ///< Which of the flows it lays out side by side: a line of a column flex container.
  uint32_t row;
  bool begun;    ///< Some of the row is laid out,
  int32_t done;  ///< and how much: in raw units.
} GLAY_RowPlace;

/** The place number `index` in `token`, that of a flex or grid container (flex_break.c), of a table's grid (table.c) or of a formula
    (math_lines.c). False: there is none; it has one for each flow that goes on. */
bool glay__flex_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out);
bool glay__table_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out);
bool glay__math_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BREAK_INTERNAL_H
