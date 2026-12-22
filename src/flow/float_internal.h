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

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The side a `float` value puts a box on, in its containing block's flow `cb`: `left` and `right` are the line-left and
 * line-right sides in every writing mode (CSS Writing Modes 4). False, with `*side` untouched, for `none` and for the
 * values CSS Page Floats adds (`top`, `block-start`, `footnote`, ...).
 */
bool glay__float_side(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, GLAY_ExclusionSide * side);

/** The same for a `clear` value: a set of GLAY_EXCLUSION_SIDE_*, 0 for `none`. False for the values that name no inline side. */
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

/** Where a border box starts whose margin box starts at `margin_box`. */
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
} GLAY_FloatPlace;

/**
 * Where the float goes (CSS 2 §9.5.1): `out` is its margin box, ready to be added to `space`. Rules 1, 2, 3, 5 and 7, and
 * the rule `clear` adds, are kept against every float in `space`, which are the ones before it; then it is as high as it
 * can be, and there as far to its side as it can be (rules 8 and 9). It has no contour: the caller adds the float's. `visits` is as in exclusion.h.
 */
void glay__float_position(const GLAY_ExclusionSpace * space, const GLAY_FloatPlace * place, GLAY_Exclusion * out,
    size_t * visits, bool * clamped);

/** glay__exclusions_add(), and ::GLAY_ERR_LIMIT when `space` has as many floats as `limits->max_floats` allows. */
GLAY_Result glay__float_add(const GLAY_Limits * limits, const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * placed, GLAY_ExclusionSpace ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FLOAT_INTERNAL_H
