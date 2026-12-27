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
 * Floats (design.md §12, "Floats"): which side a float goes to, its size and its margin box, and where CSS 2 §9.5.1's
 * rules put it among the floats before it. Only geometry: a layout mode decides when a float is placed.
 */

#ifndef GHOTI_IO_GLAY_FLOAT_INTERNAL_H
#define GHOTI_IO_GLAY_FLOAT_INTERNAL_H

#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>

#include "exclusion.h"
#include "flow_internal.h"
#include "wrap.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Where a box lies in its block formatting context: the way from offsets in the box, which run with its `direction`, to
 * the context's, which run from line-left in every box (space.h), and back. The boxes of one context share a writing mode,
 * since a block container with another one starts a context of its own (CSS Writing Modes 4, 3.2).
 */
typedef struct GLAY_ContextFrame {
  GLAY_LogicalOffset at; ///< The box's border box in the context: its line-left and block-start edges (GLAY_ConstraintSpace::bfc_offset).
  GLAY_Unit inline_size; ///< The border box's inline size.
  bool mirrored;         ///< The box's inline start is line-right.
} GLAY_ContextFrame;

/** The frame of a box whose own flow is `flow`. A box that starts a context lies at 0, 0 of it. */
GLAY_ContextFrame glay__context_frame(const GMARK_CSS_Flow * flow, GLAY_LogicalOffset bfc_offset, GLAY_Unit inline_size);

/**
 * A rectangle of the box (from its border box's start corner, in its own flow) as one of the context. Of a child's border
 * box the offset is the child's `bfc_offset`; of the content box the inline edges are those a float is placed between.
 */
GLAY_LogicalRect glay__context_from_box(const GLAY_ContextFrame * frame, GLAY_LogicalRect rect, bool * clamped);

/** The other way: a rectangle of the context, such as a placed float's margin box, in the box's own flow. */
GLAY_LogicalRect glay__context_to_box(const GLAY_ContextFrame * frame, GLAY_LogicalRect rect, bool * clamped);

/**
 * The side of the exclusion space a `float` value puts a box on, `cb` being its containing block's flow: `left` and
 * `right` are line-left and line-right in every writing mode (CSS Writing Modes 4), and `inline-start` and `inline-end` go
 * by the containing block's direction (CSS Logical 1). False, with `*side` untouched, for `none` and for the values CSS
 * Page Floats adds (`top`, `block-start`, `footnote`, ...), which are 7.Z4's.
 */
bool glay__float_side(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, GLAY_ExclusionSide * side);

/**
 * The sides a `clear` value clears for a block-level box or a float that is no page float: a set of GLAY_EXCLUSION_SIDE_*,
 * 0 for `none`. The block sides are there the inline ones, `block-start` as `inline-start` and `block-end` as `inline-end`
 * (CSS Page Floats 3, 'clear'), and `top` and `bottom` the logical side at that edge. False for no value of `clear`.
 */
bool glay__clear_sides(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, unsigned * sides);

/**
 * The border-box inline size of a float that is not replaced (CSS 2 §10.3.5): its `width`, or for `auto` the
 * shrink-to-fit width, `min(max(min-content, available), max-content)`, the available width being the containing block's
 * less the float's margins, border and padding; either is then held to its min and max. `cb_inline` is the containing
 * block's inline size and `flow` its flow, whose inline axis has to be the float's own (an orthogonal float is sized by
 * glay__fit_inline_size() in its own). The floats beside it do not count: they move the float and do not narrow it.
 * `sizes`, `needs` and the block sizes are as for glay__fit_inline_size(). A replaced float is sized by
 * glay__replaced_size(), as an inline replaced element is (CSS 2 §10.3.6).
 */
GLAY_Result glay__float_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    const GLAY_Intrinsic * sizes, GLAY_Unit * border_box, bool * needs, bool * clamped, GLAY_Error * error);

/** A float's used margins in its containing block's flow: `auto` is 0 (CSS 2 §10.3.5, §10.6.3), and none collapses. */
GLAY_Result glay__float_margins(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, GLAY_Edges * out, bool * clamped, GLAY_Error * error);

/** The size of the margin box round a border box: below zero in an axis whose margins are negative enough. */
GLAY_LogicalSize glay__float_margin_box(GLAY_LogicalSize border_box, const GLAY_Edges * margins, bool * clamped);

/** Where a border box starts whose margin box starts at `margin_box`, both in the flow of the margins (so after
    glay__context_to_box()). */
GLAY_LogicalOffset glay__float_border_offset(GLAY_LogicalOffset margin_box, const GLAY_Edges * margins, bool * clamped);

/** What decides where a float goes, besides the floats before it. Offsets are in the block formatting context. */
typedef struct GLAY_FloatPlace {
  GLAY_ExclusionSide side;
  unsigned clear;                     ///< The float's own `clear`: GLAY_EXCLUSION_SIDE_*.
  /** The highest its outer top may be: the furthest down of the top of its containing block's content box (rule 4), the
      outer top of each block box before it (rule 5) and the top of each line box with content before it (rule 6). */
  GLAY_Unit top;
  GLAY_Unit inline_start, inline_end; ///< The edges of its containing block's content box.
  GLAY_LogicalSize size;              ///< Its margin box.
  bool mirrored;                      ///< Its containing block's inline axis runs leftward (GLAY_ContextFrame::mirrored).
  bool divided;                       ///< The fragmentainer ends at `end` and may divide it: there is nothing of it below that,
  GLAY_Unit end;                      ///< and what is there is not in its way.
} GLAY_FloatPlace;

/**
 * Where the float goes (CSS 2 §9.5.1): `out` is its margin box, ready to be added to `space`. Rules 1, 2, 3, 5 and 7, and
 * the rule `clear` adds, are kept against every float in `space`, which are the ones before it; then it is as high as it
 * can be, and there as far to its side as it can be (rules 8 and 9). One wider than its containing block is kept clear
 * only of those that reach into that block, and one of no width or a negative one of none, two departures from rules 3 and
 * 7. It has no contour: the caller adds the
 * float's. `visits` is as in exclusion.h.
 */
void glay__float_position(const GLAY_ExclusionSpace * space, const GLAY_FloatPlace * place, GLAY_Exclusion * out,
    size_t * visits, bool * clamped);

/**
 * The same with exclusions in `wrap` (NULL: none): "floats will avoid exclusion areas" (CSS Exclusions 1, "Effect of exclusions on floats").
 * It is as high as its margin box has a place between them and the floats, and there as far to its side as it can be; below them all it is
 * where it would be without them.
 */
GLAY_Result glay__float_position_around(const GLAY_Allocator * a, const GLAY_ExclusionSpace * space, const GLAY_WrapContext * wrap,
    const GLAY_FloatPlace * place, GLAY_Exclusion * out, size_t * visits, GLAY_WrapWork * work, bool * clamped, GLAY_Error * error);

/** glay__exclusions_add(), and ::GLAY_ERR_LIMIT when `space` has as many floats as `limits->max_floats` allows. */
GLAY_Result glay__float_add(const GLAY_Limits * limits, const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * placed, GLAY_ExclusionSpace ** out, GLAY_Error * error);

/** One float in a paragraph's text (design.md §12, "Floats"): its block container lays it out, as an atomic inline, and the
    paragraph finds its place. */
typedef struct GLAY_InlineFloat {
  const GLAY_Box * box;
  const GLAY_Fragment * fragment; ///< Its border box.
  GLAY_Edges margins;             ///< glay__float_margins(), in the block container's flow.
  GLAY_ExclusionSide side;        ///< glay__float_side().
  unsigned clear;                 ///< glay__clear_sides().
  GLAY_ShapeContour * shape;      ///< Its float area (glay__block_float_shape()), a reference; NULL: its margin box.
  /* In a fragmentainer. It is laid out in none first; one that may be divided and does not end in it there, or that a forced break is in, is
     asked for once more where it came out, and the lines laid again round the answer. */
  bool breaks, forces;            ///< It may be divided; and a forced break is in it.
  bool cut;                       ///< Not divided, and not put off either, but left where it stands (a page slices it): it is in the other writing mode.
  bool asked;                     ///< `fragment` is of the fragmentainer, for a margin edge at `asked_at` in the context.
  bool late;                      ///< Then: it is to begin in the next one, for the want of `lacks`.
  bool goes_on;                   ///< What the fragmentainer has of it is not all.
  GLAY_Unit asked_at, lacks;
  GLAY_Unit whole;                ///< The height of its margin box undivided, which its place is found with, whatever is here of it.
  GLAY_Unit edge;                 ///< Where the lines put its margin edge.
  bool wanted;                    ///< An answer: it is to be asked for at `edge`.
} GLAY_InlineFloat;

/** One float in a paragraph's text as its intrinsic sizes count it (glay__inline_measure()). */
typedef struct GLAY_FloatSize {
  GLAY_Unit width;                ///< Its max-content contribution, its margins in it, and no less than zero.
  GLAY_ExclusionSide side;        ///< glay__float_side().
  unsigned clear;                 ///< glay__clear_sides().
} GLAY_FloatSize;

/** What `line-snap` does with a line: nothing, or its dominant baseline or its middle meets the grid's. */
typedef enum GLAY_LineSnapKind { GLAY_LINE_SNAP_NONE = 0, GLAY_LINE_SNAP_BASELINE, GLAY_LINE_SNAP_CONTAIN } GLAY_LineSnapKind;

typedef struct GLAY_LineSnap {
  GLAY_LineSnapKind kind;
  GLAY_LineGrid grid;         ///< In the block formatting context.
  GLAY_GridBaseline baseline; ///< The kind of the lines' dominant baseline,
  GLAY_Unit central;          ///< and how far below that their central one is.
  bool asked, settled;        ///< Written: the first line was asked about, and has its place;
  GLAY_Unit from, moved;      ///< where it was first, and how far that is from where it is.
} GLAY_LineSnap;

/**
 * The floats round a paragraph and in it. The paragraph adds each of its floats' fragments to the builder, after its lines
 * and in order, and names none among the out-of-flow boxes; a float is no line and no content of the block container.
 */
typedef struct GLAY_InlineFloats {
  GLAY_ContextFrame frame;            ///< Of the block container's border box.
  GLAY_LogicalRect content;           ///< Its content box in the context: the edges of lines and floats, and the first line's top.
  GLAY_ExclusionSpace * before;       ///< The floats before the paragraph; borrowed. NULL: none.
  GLAY_WrapContext * wrap;            ///< What its lines keep out of besides (wrap.h); borrowed. NULL: nothing.
  GLAY_InlineFloat * floats;          ///< Its own, in glay__inline_next_float() order.
  size_t count;
  const GLAY_Limits * limits;         ///< Their `max_floats`.
  size_t first;                       ///< How many of them fragments before this one hold; only their `box` is read.
  /** The box is in a fragmentainer, which begins and ends at these block offsets of the context. A float that does not end in it
      goes to the next one, and those after it, unless it is at its very start: then, on `pages`, the rest of it is on the next. */
  bool bounded, pages;
  GLAY_Unit begin, end;
  /* What the paragraph answers. */
  GLAY_ExclusionSpace * after;        ///< Every float now: a reference, the caller's; `before` itself where none was added.
  bool reads;                         ///< What `before` holds placed a line or a float.
  /** With `count`: the furthest ends of their margin boxes, before any relative positioning, in the block container's border
      box: content that a scroll container has its padding after. */
  GLAY_LogicalOffset reach;
  size_t placed;                      ///< The first of its own that has no place here: `count` where all have.
  bool put_off;                       ///< The text met that one here, but it goes to the next fragmentainer.
  GLAY_Unit lacks;                    ///< The room more that would have let it stay.
  /** The paragraph is after a clamp point (CSS Overflow 4), where nothing is shown: its initial letter keeps no room below it. */
  bool suppressed;
  GLAY_LineSnap snap;                 ///< What its lines are moved to.
  size_t steps;                       ///< Work counted: events of its lines, and nodes of the space and parts of shapes looked at.
  size_t shape_steps;                 ///< And of those, looking for places beside shapes, which `limits->max_shape_steps` bounds.
} GLAY_InlineFloats;

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FLOAT_INTERNAL_H
