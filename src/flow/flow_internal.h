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
 * What box generation, the block and viewport modes and the layout context share (design.md §12).
 *
 * **One reader per value.** Box generation decides what a style refuses by calling the same readers
 * the modes lay out with (glay__read_size(), glay__read_display()), so the two can never disagree about
 * whether a value is built: a value box generation let through is one the mode reads, and a value it
 * reported (the reporting form) reads as the property's initial value in the mode.
 */

#ifndef GHOTI_IO_GLAY_FLOW_INTERNAL_H
#define GHOTI_IO_GLAY_FLOW_INTERNAL_H

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/run.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_logical.h>

#include <stdbool.h>
#include <string.h>

/** The properties the flow code reads, looked up once in the context's registry. Sides are physical, by ::GMARK_CSS_Side. */
typedef struct GLAY_FlowProps {
  GMARK_CSS_Property_Id display;
  GMARK_CSS_Property_Id content;
  GMARK_CSS_Property_Id white_space_collapse;
  GMARK_CSS_Property_Id box_sizing;
  GMARK_CSS_Property_Id width, height, min_width, min_height, max_width, max_height;
  GMARK_CSS_Property_Id margin[4];
  GMARK_CSS_Property_Id padding[4];
  GMARK_CSS_Property_Id border_width[4];
  GMARK_CSS_Property_Id border_style[4];
} GLAY_FlowProps;

/** Look every property up; ::GLAY_ERR_INTERNAL naming one the registry lacks (markup's pin has them all). */
GLAY_Result glay__flow_props_init(GLAY_FlowProps * props, const GMARK_CSS_Registry * registry, GLAY_Error * error);

/* A reference-counted object held through a const pointer, as one the holder may take or drop a
   reference to (a fragment a parent keeps, a style box generation retained). memcpy, not a cast through
   an integer, so the strict-aliasing gate has nothing to suspect. */
static inline void * glay__mutable(const void * p) {
  void * m;
  memcpy(&m, &p, sizeof m);
  return m;
}

/* ---- values ---- */

/** What a sizing property's computed value is. */
typedef enum GLAY_SizeValueKind {
  GLAY_SV_AUTO = 0, ///< `auto` (width, height, the min sizes).
  GLAY_SV_NONE,     ///< `none` (the max sizes).
  GLAY_SV_LENGTH,   ///< A length-percentage: `value` is read through glay_length_resolve().
  GLAY_SV_REFUSED   ///< A value step 3.1 does not build (an intrinsic size keyword or function: 3.5).
} GLAY_SizeValueKind;

typedef struct GLAY_SizeValue {
  GLAY_SizeValueKind kind;
  const GMARK_CSS_Value * value;
} GLAY_SizeValue;

/** Read a sizing property of `style`. ::GLAY_ERR_INTERNAL when markup has no value for it. */
GLAY_Result glay__read_size(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_SizeValue * out,
    GLAY_Error * error);

/** What a computed `display` makes, in step 3.1's terms. */
typedef enum GLAY_DisplayKind {
  GLAY_DISPLAY_NONE = 0, ///< No box.
  GLAY_DISPLAY_BLOCK,    ///< A block box: a block container in its parent's formatting context.
  GLAY_DISPLAY_FLOW_ROOT, ///< A block box that establishes an independent block formatting context.
  GLAY_DISPLAY_CONTENTS, ///< No box of its own: its children and its `::before` and `::after` stand in its place.
  GLAY_DISPLAY_REFUSED   ///< A value a later step builds: `feature` and `step` name it.
} GLAY_DisplayKind;

typedef struct GLAY_DisplayRead {
  GLAY_DisplayKind kind;
  const char * feature; ///< For ::GLAY_DISPLAY_REFUSED: static.
  const char * step;    ///< For ::GLAY_DISPLAY_REFUSED: static.
} GLAY_DisplayRead;

GLAY_Result glay__read_display(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_DisplayRead * out,
    GLAY_Error * error);

/** A list of one part as that part; any other value as itself. */
const GMARK_CSS_Value * glay__value_single(const GMARK_CSS_Value * value);

/** Whether a keyword value is `word` (ASCII case-insensitive, as CSS keywords are). */
bool glay__is_keyword(const GMARK_CSS_Value * value, const char * word);

/** `box-sizing: border-box`. */
bool glay__border_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/* ---- edges and sizes ---- */

/** A box's four edges of one kind, in a flow's logical terms. */
typedef struct GLAY_Edges {
  GLAY_Unit inline_start, inline_end, block_start, block_end;
} GLAY_Edges;

/**
 * The padding and the used border widths of `style`, mapped to the logical sides of `flow`, padding percentages
 * against `basis` (the containing block's inline size). Both are never negative. A border whose style is `none`
 * or `hidden` is 0 wide: markup keeps the computed width, and CSS Backgrounds 3, 4.3 zeroes only the used one.
 */
GLAY_Result glay__read_padding_border(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Edges * padding, GLAY_Edges * border, bool * clamped,
    GLAY_Error * error);

/** A margin: `auto` or a length (percentages against the containing block's inline size). */
typedef struct GLAY_Margin {
  bool is_auto;
  GLAY_Unit value; ///< 0 for `auto`.
} GLAY_Margin;

/** The four margins of `style`, mapped to the logical sides of `flow` (the containing block's). */
GLAY_Result glay__read_margins(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * inline_start, GLAY_Margin * inline_end,
    GLAY_Margin * block_start, GLAY_Margin * block_end, bool * clamped, GLAY_Error * error);

/** The physical property of an axis of `flow`: `width` for the inline axis of horizontal-tb, and so on. */
GMARK_CSS_Property_Id glay__axis_property(const GLAY_FlowProps * props, const GMARK_CSS_Flow * flow, bool inline_axis,
    int which /* 0 size, 1 min, 2 max */);

/** A block-level box's used inline size and inline margins (CSS 2 §10.3.3, §10.4), in the containing block's flow. */
typedef struct GLAY_InlineUsed {
  GLAY_Unit border_box;   ///< The border-box inline size.
  GLAY_Unit margin_start; ///< The used inline-start margin.
  GLAY_Unit margin_end;   ///< The used inline-end margin (what the equation leaves it).
} GLAY_InlineUsed;

GLAY_Result glay__block_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb_inline, GLAY_InlineUsed * out, bool * clamped, GLAY_Error * error);

/** The inline margins of a block-level box whose extent in the containing block's inline axis is already known
    (`extent`, its margin box less its margins): CSS 2 §10.3.3 with that as the width and no padding or border apart. */
void glay__solve_inline_margins(GLAY_Unit cb_inline, GLAY_Unit extent, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * used_ms,
    GLAY_Unit * used_me, bool * clamped);

/** The border-box inline size, in its own flow, of a box in an orthogonal flow whose inline size is a length (box
    generation refuses any other, CSS Writing Modes 4, 7.3): `basis` is the containing block's size in that axis (its
    block size; indefinite makes a min percentage 0 and a max percentage none), `cb_inline` the containing block's
    inline size, which padding and border percentages resolve against. */
GLAY_Result glay__orthogonal_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * basis, GLAY_Unit * border_box, bool * clamped,
    GLAY_Error * error);

/* ---- modes ---- */

/** Which of the Quirks Mode Standard's fill quirks a block box takes (§3.6, §3.7). */
typedef enum GLAY_FillQuirk {
  GLAY_FILL_NONE = 0, ///< Neither.
  GLAY_FILL_HTML,     ///< The html element fills the viewport: the root, an HTML `html` element, in quirks mode.
  GLAY_FILL_BODY      ///< The body element fills the html element: the document's body element, in quirks mode.
} GLAY_FillQuirk;

/** What a block mode's `ctx` points to. */
typedef struct GLAY_BlockModeData {
  const GLAY_FlowProps * props;
  bool independent;    ///< The box establishes an independent block formatting context (flow-root, the root element).
  bool quirks;         ///< The document is in quirks mode: the percentage height calculation quirk holds (§3.5).
  GLAY_FillQuirk fill; ///< The fill quirk the box takes, when its computed block size is `auto`.
  bool principal;      ///< The root element's box: its used writing mode and direction are the space's, the principal writing mode (CSS Writing Modes 4, 8), not its computed ones.
} GLAY_BlockModeData;

/** The block mode's step and release (one function for every block box; the mode's data says which). */
GLAY_Result glay__block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
void glay__block_release(const GLAY_Mode * mode, void * local);

/** The initial containing block's mode: its `ctx` is the ::GLAY_FlowProps. */
GLAY_Result glay__viewport_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
void glay__viewport_release(const GLAY_Mode * mode, void * local);

/** Lay a block-level child out in a containing block: the space its parent gives it (design.md §12). `cb_percent_block`
    is what the child's block-axis percentages resolve against; `cb_available_block` the block size the containing
    block's content box offers (the fill quirks read it). */
void glay__child_space(const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, GLAY_Unit border_box_inline, const GLAY_Environment * environment,
    GLAY_ConstraintSpace * out);

#endif // GHOTI_IO_GLAY_FLOW_INTERNAL_H
