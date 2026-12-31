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

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/run.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_style.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_counter_style.h>
#include <ghoti.io/markup/css/css_logical.h>

#include "../core/fragment_internal.h"

#include <stdbool.h>
#include <string.h>

/** The properties a float's shape is read from (shape_outside.h). */
typedef struct GLAY_ShapeProps {
  GMARK_CSS_Property_Id shape_outside, shape_margin, shape_image_threshold, shape_inside, shape_padding;
  GMARK_CSS_Property_Id border_radius[4], corner_shape[4]; ///< By corner: top-left, top-right, bottom-right, bottom-left.
} GLAY_ShapeProps;

/** The properties the flow code reads, looked up once in the context's registry. Sides are physical, by ::GMARK_CSS_Side. */
typedef struct GLAY_FlowProps {
  bool release_pages; /**< GLAY_ContextOptions::release_pages: a grid in pages keeps no item's layout from one to the next. */
  GLAY_ShapeProps shape;
  GMARK_CSS_Property_Id display;
  GMARK_CSS_Property_Id break_before, break_after, break_inside, page, margin_break, box_decoration_break, orphans, widows;
  GMARK_CSS_Property_Id math_style, math_shift;
  GMARK_CSS_Property_Id content;
  GMARK_CSS_Property_Id white_space_collapse;
  GMARK_CSS_Property_Id box_sizing;
  GMARK_CSS_Property_Id counter_reset, counter_increment, counter_set, quotes;
  GMARK_CSS_Property_Id list_style_type, list_style_image, list_style_position, marker_side;
  GMARK_CSS_Property_Id width, height, min_width, min_height, max_width, max_height;
  GMARK_CSS_Property_Id scroll_marker_group;
  GMARK_CSS_Property_Id scroll_target_group, scroll_padding[4], scroll_margin[4]; /* the margins and paddings by GMARK_CSS_Side */
  GMARK_CSS_Property_Id scroll_snap_align;
  GMARK_CSS_Property_Id overflow_x, overflow_y, scrollbar_gutter, scrollbar_width;
  GMARK_CSS_Property_Id overflow_clip_margin[4];
  GMARK_CSS_Property_Id contain, content_visibility, contain_intrinsic_width, contain_intrinsic_height, container_type;
  GMARK_CSS_Property_Id transform, translate, rotate, scale, transform_origin, transform_box, transform_style;
  GMARK_CSS_Property_Id perspective, perspective_origin;
  GMARK_CSS_Property_Id filter, backdrop_filter, backface_visibility, will_change, overlay;
  GMARK_CSS_Property_Id shadow_offset, shadow_blur, shadow_spread, text_shadow, border_image_outset; /* read for how far a box draws: page_reach.c */
  GMARK_CSS_Property_Id outline_style, outline_width, outline_offset;
  GMARK_CSS_Property_Id offset_path, offset_distance, offset_position, offset_anchor, offset_rotate;
  GMARK_CSS_Property_Id anchor_name, anchor_scope, position_anchor, position_area;
  GMARK_CSS_Property_Id position_try_order, position_try_fallbacks, position_visibility, visibility;
  GMARK_CSS_Property_Id aspect_ratio, frame_sizing, image_orientation, image_resolution, object_view_box, appearance;
  GMARK_CSS_Property_Id font_size;
  GMARK_CSS_Property_Id continue_, max_lines, block_ellipsis, text_overflow;
  GMARK_CSS_Property_Id align_content, justify_self, justify_items, align_self, align_items, margin_trim, min_intrinsic_sizing;
  GMARK_CSS_Property_Id block_step_size, block_step_insert, block_step_align, block_step_round, line_height_step;
  GMARK_CSS_Property_Id line_grid, line_snap, box_snap;
  bool line_grids; ///< A box that was generated has a `line-snap` or a `box-snap`: boxes are told what line grid they are in (line_grid.c).
  GMARK_CSS_Property_Id wrap_flow, wrap_through;
  GMARK_CSS_Property_Id flow_into, flow_from, region_fragment;
  GMARK_CSS_Property_Id string_set, copy_into, footnote_display, footnote_policy, float_reference, float_defer, float_offset;
  GMARK_CSS_Property_Id margin[4];
  GMARK_CSS_Property_Id position, clear;
  GMARK_CSS_Property_Id flex_direction, flex_grow, flex_shrink, flex_basis, justify_content, flex_wrap, flex_line_count, order, row_gap, column_gap, rule_style[2] /* by GLAY_GapAxis */, wrap_before, wrap_after;
  GMARK_CSS_Property_Id column_count, column_width, column_height, column_wrap, column_fill, column_span;
  GMARK_CSS_Property_Id text_align_all;
  GMARK_CSS_Property_Id table_layout, border_spacing, border_collapse, caption_side, alignment_baseline, baseline_shift;
  GMARK_CSS_Property_Id box_orient, box_direction, box_pack, box_align, box_flex, box_ordinal_group;
  GMARK_CSS_Property_Id grid_template_rows, grid_template_columns, grid_template_areas, grid_auto_rows, grid_auto_columns,
      grid_auto_flow, grid_row_start, grid_row_end, grid_column_start, grid_column_end;
  GMARK_CSS_Property_Id fit_tolerance, grid_lanes_direction, grid_lanes_pack;
  /* The properties that make a stacking context and nothing else layout does (paint.c). */
  GMARK_CSS_Property_Id view_transition_name;
  GMARK_CSS_Property_Id z_index, opacity, mix_blend_mode, isolation, clip_path, mask_image, mask_border_source;
  GMARK_CSS_Property_Id clip; ///< `clip`, which a paint list's chains hold (paint.c).
  GMARK_CSS_Property_Id inset[4]; ///< `top`, `right`, `bottom`, `left`: physical, like every side array.
  GMARK_CSS_Property_Id padding[4];
  GMARK_CSS_Property_Id border_width[4];
  GMARK_CSS_Property_Id border_style[4];
  GMARK_CSS_Property_Id border_radius[4]; ///< By corner: top-left, top-right, bottom-right, bottom-left.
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

/** What a sizing property's computed value is (CSS Sizing 3's and Sizing 4's `<box-size>`). */
typedef enum GLAY_SizeValueKind {
  GLAY_SV_AUTO = 0,       ///< `auto` (width, height, the min sizes).
  GLAY_SV_NONE,           ///< `none` (the max sizes).
  GLAY_SV_LENGTH,         ///< A length-percentage: `value` is read through glay_length_resolve().
  GLAY_SV_MIN_CONTENT,    ///< `min-content`.
  GLAY_SV_MAX_CONTENT,    ///< `max-content`.
  GLAY_SV_FIT_CONTENT,    ///< `fit-content`.
  GLAY_SV_FIT_CONTENT_FN, ///< `fit-content(L)`: `value` is L.
  GLAY_SV_STRETCH,        ///< `stretch`.
  GLAY_SV_STRETCH_FN,     ///< `stretch(L)`: `value` is L.
  GLAY_SV_CONTAIN         ///< `contain`: contain-fit sizing for a box with a preferred aspect ratio (glay__replaced_size(),
                          ///< and a non-replaced box's ratio-dependent axis), stretch-fit sizing for one without (CSS Sizing 4).
} GLAY_SizeValueKind;

typedef struct GLAY_SizeValue {
  GLAY_SizeValueKind kind;
  const GMARK_CSS_Value * value; ///< The computed value; for the two functions, their argument.
  double zoom;                   ///< The style's effective zoom, which multiplies a length in `value` (CSS Viewport 1).
  /** The outermost `calc-size()` (CSS Sizing 4, 7), NULL for none: `kind` and `value` are then its innermost basis, which
      the property behaves as "for all purposes except resolution", and the size that basis resolves to is put through the
      calculations (glay__calc_size()). The basis `any` reads as a length of zero. */
  const GMARK_CSS_Value * calc;
  GMARK_CSS_Property_Id property;         ///< The property read,
  const struct GLAY_Anchored * anchored;  ///< and what the box's containing block resolved of its anchor functions, NULL
                                          ///< for nothing: the calculations' `anchor-size()` is answered from it.
} GLAY_SizeValue;

/** CSS Sizing 4, 7.2: the used size of `sv`'s `calc-size()` (`sv->calc`, not NULL) whose basis resolved to `size`, both in
    the property's terms (a border box under `box-sizing: border-box`, else a content box). A nested `calc-size()` is
    resolved first and is the next one's `size`. The calculations' percentages are of `percent_basis`, and of zero where
    that is NULL (indefinite). Not floored. ::GLAY_ERR_INTERNAL when markup cannot resolve the calculation. */
GLAY_Result glay__calc_size(const GLAY_SizeValue * sv, GLAY_Unit size, const GLAY_Unit * percent_basis, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error);

/** Whether a sizing value is a length-percentage with a percentage in it. */
bool glay__block_needs_basis(const GLAY_SizeValue * sv);

/** Whether the containing block of `box` is an html or body element that fills the viewport by its quirk, whose height is
    offered as room and stays `auto` to a percentage (block.c). */
GLAY_Result glay__block_in_filled(const GLAY_Box * box, bool * out, GLAY_Error * error);

/** A content-box size `*out` put through `sv`'s calc-size(), and a block-axis sizing value as a content-box size (block.c,
    which says what `*definite` and `*content` are). */
GLAY_Result glay__calc_content(const GLAY_SizeValue * sv, const GLAY_Unit * basis, bool border_box, GLAY_Unit pb,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error);
/** What a box's automatic block size goes through that is not a length known beforehand: the calc-size() of its height, min and max
    whose basis is that size (`sv[0]`, `sv[1]` and `sv[2]`; `calc` NULL for none), percentages of `basis` (NULL: of zero). */
typedef struct GLAY_BlockCalc {
  const GLAY_SizeValue * sv;
  const GLAY_Unit * basis;
  bool border_box;
  GLAY_Unit pb;     ///< The block-axis padding and border.
  GLAY_Unit gutter; ///< The block-axis scrollbar gutter, which the sizes a calc-size() is of have in them and those given and answered have not.
} GLAY_BlockCalc;
/** The content-box block size for the automatic one `content`: `calc` and the max and min applied, the max first (CSS 2, 10.7). */
GLAY_Result glay__block_held(const GLAY_BlockCalc * calc, GLAY_Unit content, const GLAY_Unit * max, GLAY_Unit min, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error);
GLAY_Result glay__block_axis(const GLAY_SizeValue * sv, const GLAY_Unit * basis, const GLAY_Unit * available, GLAY_Unit margins,
    bool border_box, GLAY_Unit pb, GLAY_Unit * out, bool * definite, bool * content, bool * clamped, GLAY_Error * error);
/* The same of a min size, a percentage of which with no basis "is treated as '0'" (CSS 2, 10.7), whatever length is added to it. */
GLAY_Result glay__block_axis_min(const GLAY_SizeValue * sv, const GLAY_Unit * basis, const GLAY_Unit * available, GLAY_Unit margins,
    bool border_box, GLAY_Unit pb, GLAY_Unit * out, bool * definite, bool * content, bool * clamped, GLAY_Error * error);

/** Read a sizing property of `style`. ::GLAY_ERR_INTERNAL when markup has no value for it, or one layout does not know. */
GLAY_Result glay__read_size(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_SizeValue * out,
    GLAY_Error * error);

/** Whether a size value is one of the content-based keywords and functions that read a box's min-content and max-content
    sizes wherever they are used: `min-content`, `max-content`, `fit-content` and `fit-content()`. */
bool glay__size_is_intrinsic(GLAY_SizeValueKind kind);

/** Whether a size value is stretch-fit sizing: `stretch`, `stretch()` and `contain` (GLAY_SV_CONTAIN). */
bool glay__size_is_stretch(GLAY_SizeValueKind kind);

/** CSS Overflow 4, `continue`: whether a block container with `style` is a line-clamp container (`continue: collapse`, or
    `-webkit-legacy` on a vertical legacy box, gmark_css_computed_is_vertical_webkit_box()). Box generation makes such a
    box independent, and its block layout clamps: the one predicate both read. */
bool glay__line_clamp_container(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Where a positional alignment puts its alignment subject in its alignment container, in the axis aligned. */
typedef enum GLAY_AlignPosition {
  GLAY_ALIGN_NORMAL = 0, ///< `normal`: the layout mode's own behavior.
  GLAY_ALIGN_START,      ///< Flush with the container's start edge.
  GLAY_ALIGN_CENTER,     ///< Centered.
  GLAY_ALIGN_END         ///< Flush with the container's end edge.
} GLAY_AlignPosition;

/** `block-step-insert` (CSS Rhythmic Sizing 1): what takes the space that rounds a box's outer block size. */
typedef enum GLAY_StepInsert { GLAY_STEP_MARGIN = 0, GLAY_STEP_PADDING, GLAY_STEP_CONTENT } GLAY_StepInsert;

/** `block-step-round`. */
typedef enum GLAY_StepRound { GLAY_STEP_UP = 0, GLAY_STEP_DOWN, GLAY_STEP_NEAREST } GLAY_StepRound;

/** The block step sizing of a box (rhythm.c). */
typedef struct GLAY_Rhythm {
  int64_t step; ///< `block-step-size`, raw; 0 for none, and for a box it does not apply to.
  GLAY_StepInsert insert;
  GLAY_StepRound round;
  GLAY_AlignPosition align; ///< Where the box is in the space: `start` has it all at the end.
} GLAY_Rhythm;

/** What `round` adds to an outer size `size` to make it a multiple of `step` (all raw), or takes from it. Rounded up a size
    is one step at least. */
int64_t glay__rhythm_round(int64_t size, int64_t step, GLAY_StepRound round);

/** Whether `shape-inside` of a style is a shape (shape_inside.c). */
bool glay__shape_inside_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `block-step-size` is other than `none`: "Values other than none cause the box to establish an independent
    formatting context". */
bool glay__rhythm_independent(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `box` makes a stacking context by a property that is neither its position nor its `z-index` (paint.c), and what its `z-index` is
    where it applies: `*set` false for `auto`. */
bool glay__paint_stacks(const GLAY_FlowProps * props, const GLAY_Box * box);
int32_t glay__paint_z(const GLAY_FlowProps * props, const GLAY_Box * box, bool * set);

/** What `line-height-step` (`step` px, 0 for none) makes of a line `height` px high. */
double glay__rhythm_line(double height, double step);

/** `line-height-step`, in px; 0 for none. */
GLAY_Result glay__rhythm_line_step(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, double * out, bool * clamped,
    GLAY_Error * error);

/** The block step sizing of `box`. */
GLAY_Result glay__rhythm_read(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Rhythm * out, bool * clamped,
    GLAY_Error * error);

/** The margin `box`, `block_size` high with `margins` of its own, is given at its start and its end; none where its padding
    or its content takes the space. */
GLAY_Result glay__rhythm_margins(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Unit block_size, GLAY_Unit margins,
    GLAY_Unit * start, GLAY_Unit * end, bool * clamped, GLAY_Error * error);

struct GLAY_InlineEnv;

/** Whether a box of `style` moves its lines, or itself, to a line grid (CSS Line Grid 1). */
bool glay__line_grid_used(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether a box of `style` moves itself to one. */
bool glay__box_snaps(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The line grid a box of `style` and `flow` makes, its offset zero; not active where it has no font. */
GLAY_Result glay__line_grid_make(struct GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_LineGrid * out, bool * clamped, GLAY_Error * error);

/** How far apart the baselines of lines `height` px high are in block container `holder`, whose lines go to the grid it is in: "the
    baseline-to-baseline spacing required by the baseline grid" (CSS Inline 3, Font Sizing of Initial Letters). Zero where they go to none.
    The grid is found from the boxes `holder` is in, so that a letter is as wide where its block is measured as where it is laid out. */
GLAY_Result glay__line_grid_spacing(struct GLAY_InlineEnv * env, const GLAY_Box * holder, double height, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error);

/** What `grid` is to a box in a formatting context of its own whose border box starts at `top` in the one `grid`'s offset is of. */
GLAY_LineGrid glay__line_grid_at(const GLAY_LineGrid * grid, GLAY_Unit top);

/** How often a box is moved to a line of the grid before it is refused: once is enough unless its size, or where its baseline is, depends on
    where it is. */
enum { GLAY_LINE_GRID_MOVES = 32 };

/** Whether the grid that `box`, a positioned box, is in is that of what is in `holder` itself, which lays it out: no box between them makes one. */
bool glay__line_grid_from(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_Box * holder);

/** Whether what is found again and again until it stays is to be kept at round `n`, from 1, to see whether it comes back: at each power of
    two. What follows from itself alone and comes back does so for ever; what only takes long does not. */
static inline bool glay__round_kept(uint32_t n) {
  return (n & (n - 1)) == 0;
}

/** What a box is told of the line grid, which is placed only once it is laid out; zeroed at first. */
typedef struct GLAY_LineTold {
  GLAY_Unit line, end; ///< Where a line of the grid is from its start, and how much space goes to its end (::GLAY_LineGrid::end).
  GLAY_Unit top, high; ///< Where it was the last time, and how high.
  GLAY_Unit next;      ///< Where it is thought to be the next time.
  bool placed;         ///< There was a last time.
  uint8_t up;          ///< By how much its start goes up as it grows: 0 not at all, or not known; 1 half of that, as in the middle of something;
                       ///< 2 all, as at the end of it.
  bool off;            ///< It is not where it was told it is.
  bool odd;            ///< It moved as its own growing does not explain: others move it.
} GLAY_LineTold;

/** A box that was told of a line at `line` from its start and laid out with `end` at its end, for `report`, is `high` and came to be at `top`
    in what `grid` is from the start of: whether it is not on the grid there, and then what to tell it next. One whose lines are in its way,
    as each shift of them moves its start, is given the one adjustment that puts it right ("Interacting with other alignments"). */
bool glay__line_grid_next(GLAY_LineTold * told, const GLAY_LineGrid * grid, GLAY_Unit line, GLAY_Unit end, const GLAY_SnapReport * report,
    GLAY_Unit top, GLAY_Unit high, bool * clamped);

/** A box and what is in it is laid out again, the `rounds`th time after the first, as it was told of another place in the grid than it has.
    Boxes in one another multiply what each takes, which is held to the budget of those that look for a place beside floats. */
GLAY_Result glay__line_grid_again(struct GLAY_InlineEnv * env, const GLAY_Limits * limits, uint32_t rounds, GLAY_Error * error);

/** How far below `at` the next baseline of kind `kind` of `grid` is, zero where one is there. */
GLAY_Unit glay__line_grid_shift(const GLAY_LineGrid * grid, GLAY_GridBaseline kind, GLAY_Unit at);

/** How far the middle of what reaches from `from` to `to` is above the next middle between a text-over edge of `grid` and a text-under
    edge after it, to less than the least unit. */
GLAY_Unit glay__line_grid_shift_center(const GLAY_LineGrid * grid, GLAY_Unit from, GLAY_Unit to);

/** How far below `at` the line of `grid` is that `box-snap` puts the block-start edge of `box` on, or its block-end one (`end`); zero where
    it puts that edge on none. */
GLAY_Unit glay__line_grid_edge(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_LineGrid * grid, bool end, GLAY_Unit at);

/** How far `box-snap` moves `box`, laid out as `f`, down from `top`, a block offset in `flow` of what `grid`'s offset is one in. */
GLAY_Result glay__line_grid_box_shift(const GLAY_FlowProps * props, struct GLAY_InlineEnv * env, const GLAY_Box * box, const GLAY_Fragment * f,
    const GMARK_CSS_Flow * flow, const GLAY_LineGrid * grid, GLAY_Unit top, GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** Where `box-snap` puts `box`, laid out as `res` with its border box at `*top` and the space `*end` at its end: `*settled` where they stay;
    else it is to be laid out again with what they are then. */
GLAY_Result glay__line_grid_move(const GLAY_FlowProps * props, struct GLAY_InlineEnv * env, const GLAY_Box * box, const GLAY_LayoutResult * res,
    const GMARK_CSS_Flow * flow, const GLAY_LineGrid * grid, GLAY_Unit * top, GLAY_Unit * end, bool * settled, bool * clamped, GLAY_Error * error);

/** glay__rhythm_read(), with no step where margins take the space. */
GLAY_Result glay__rhythm_inside(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Rhythm * rhythm, bool * clamped,
    GLAY_Error * error);

/** Give `extra` to a box's padding, or take it from that as far as it goes; what the start side grew by. */
GLAY_Unit glay__rhythm_padding(const GLAY_Rhythm * rhythm, int64_t extra, GLAY_Unit * start, GLAY_Unit * end, bool * clamped);

/** An overflow alignment (CSS Box Alignment 3, 4.4). */
typedef enum GLAY_AlignSafety {
  GLAY_ALIGN_DEFAULT = 0, ///< None given: the layout mode's default.
  GLAY_ALIGN_SAFE,        ///< `safe`: an overflowing subject is start-aligned.
  GLAY_ALIGN_UNSAFE       ///< `unsafe`: the alignment holds whatever overflows.
} GLAY_AlignSafety;

/** A block container's `align-content` (CSS Box Alignment 3, 5.1, block containers): its position in the block axis,
    a distributed or baseline value taken as its fallback alignment, and its overflow alignment. */
void glay__align_content(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_AlignPosition * position,
    GLAY_AlignSafety * safety);
/* A block container's margin-trim (CSS Box 4, 4.1): whether it trims at its block-start and its block-end edge. */
void glay__margin_trim(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * start, bool * end);
/** CSS Sizing 4, min-intrinsic-sizing, for an orthogonal flow (`own` its flow), whose contributions in its parent's
    inline axis are its block size (CSS Writing Modes 4, 7.3): `*compress` when its min-content contribution is
    "compressed", "calculated by pretending the box were empty", and then `*empty` that border-box block size: its
    padding and border, and its min and max where they are lengths. Not compressed where a block size of its own (a
    length, or an explicit min-content, max-content or fit-content) sizes it as its content does. */
GLAY_Result glay__orthogonal_compressed(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * own, bool * compress, GLAY_Unit * empty, bool * clamped, GLAY_Error * error);

/** One self-alignment or default-alignment value (CSS Box Alignment 3, 6 and 7), read in the containing block's block
    axis (`block`) or inline axis: `*automatic` for `auto`, `*stretch` for `stretch`, the position in the containing
    block's writing mode `cb_flow` for a box of writing mode `flow`. */
/** The baseline a flex or grid item with none of its own gives, synthesized from its border box of block size `block_size`
    (CSS Align 3, 9.1), from the block-start edge (block.c). */
GLAY_Unit glay__synthesized_item_baseline(const GMARK_CSS_Flow * flow, GLAY_Unit block_size, bool * clamped);

void glay__alignment_value(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * flow,
    bool block, GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * stretch, bool * automatic);

/** A block-level box's `justify-self` (CSS Box Alignment 3, 6.1, block-level boxes), `auto` taken from `parent`'s
    `justify-items` without its `legacy` keyword (normal when `parent` is NULL), and resolved to the containing block's
    inline axis (`cb_flow`) and the box's own flow (`flow`): `self-start` and `self-end` are the box's own start and end
    sides there, `left` and `right` its line-left and line-right sides, a baseline value its fallback alignment (no
    shared alignment context: `safe self-start` and `safe self-end`). `*stretch` is set for `stretch`, with `*position`
    normal. */
void glay__justify_self(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * flow,
    GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * stretch);

/** CSS Overflow 4, `max-lines`: its integer (`*lines`, 0 for none; at most UINT32_MAX - 1) and whether it has `auto`. */
void glay__max_lines(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, uint32_t * lines, bool * automatic);

/** Where a `text-overflow` value puts its mark: one value is the end edge's, which is a line's own (its inline base
    direction's, CSS Writing Modes 4); two are the line-left edge's and the line-right edge's, the start and end edges of a
    left-to-right line whatever the line's direction. */
typedef enum GLAY_OverflowMarkSlot {
  GLAY_OVERFLOW_MARK_LEFT = 0,
  GLAY_OVERFLOW_MARK_RIGHT,
  GLAY_OVERFLOW_MARK_END,
  GLAY_OVERFLOW_MARK_SLOTS
} GLAY_OverflowMarkSlot;

/** CSS Overflow 4, `text-overflow`: the value for each slot (GLAY_OverflowMarkSlot) where it is `ellipsis` or a non-empty
    `<string>`, which put a mark in place of clipped content; NULL where it is `clip`, `fade` or `fade()`, which only
    clip, and for the slots the value does not have. */
void glay__text_overflow_marks(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Value * marks[GLAY_OVERFLOW_MARK_SLOTS]);

/** What a computed `display` makes, in step 3.1's terms. */
typedef enum GLAY_DisplayKind {
  GLAY_DISPLAY_NONE = 0, ///< No box.
  GLAY_DISPLAY_BLOCK,    ///< A block box: a block container in its parent's formatting context.
  GLAY_DISPLAY_FLOW_ROOT, ///< A block box that establishes an independent block formatting context.
  GLAY_DISPLAY_CONTENTS, ///< No box of its own: its children and its `::before` and `::after` stand in its place.
  GLAY_DISPLAY_INLINE,   ///< An inline box (`inline flow`): inline-level, its contents in its parent's inline formatting context.
  GLAY_DISPLAY_INLINE_BLOCK, ///< An atomic inline (`inline flow-root`, `inline-block`): inline-level, laid out inside as a block
                             ///< formatting context root, and one unbreakable item in its parent's inline formatting context.
  GLAY_DISPLAY_REFUSED   ///< A value a later step builds: `feature` and `step` name it.
} GLAY_DisplayKind;

/** The part of a ruby structure (CSS Ruby 1, 2.1) a box's `display` makes it: each makes an inline box (CSS Ruby 1, 2.1.1:
    ruby boxes are inline-level), whose part the inline layout reads from its style (glay__ruby_role()). */
typedef enum GLAY_RubyRole {
  GLAY_RUBY_NONE = 0,           ///< Not a ruby box.
  GLAY_RUBY_CONTAINER,          ///< `ruby` (`inline ruby`): a ruby container.
  GLAY_RUBY_BASE,               ///< `ruby-base`.
  GLAY_RUBY_TEXT,               ///< `ruby-text`: a ruby annotation.
  GLAY_RUBY_BASE_CONTAINER,     ///< `ruby-base-container`.
  GLAY_RUBY_TEXT_CONTAINER,     ///< `ruby-text-container`: a ruby annotation container.
  /** `block ruby` or `run-in ruby`: the principal box of a ruby whose outer display type is not `inline`, a block box or
      a run-in, which holds an inline-level ruby container (CSS Ruby 1, 2.1.2). The container is anonymous: its children
      are the principal box's, which markup inlinifies, and it inherits from it what is inherited. */
  GLAY_RUBY_PRINCIPAL
} GLAY_RubyRole;

/** The part of a table a `display` value makes a box (CSS Tables 3, "Table structure"). */
typedef enum GLAY_TableRole {
  GLAY_TABLE_ROLE_NONE = 0,
  GLAY_TABLE_ROLE_TABLE, ///< The box is block-level.
  GLAY_TABLE_ROLE_INLINE_TABLE,
  GLAY_TABLE_ROLE_ROW_GROUP,
  GLAY_TABLE_ROLE_HEADER_GROUP,
  GLAY_TABLE_ROLE_FOOTER_GROUP,
  GLAY_TABLE_ROLE_ROW,
  GLAY_TABLE_ROLE_CELL,
  GLAY_TABLE_ROLE_COLUMN_GROUP,
  GLAY_TABLE_ROLE_COLUMN,
  GLAY_TABLE_ROLE_CAPTION
} GLAY_TableRole;

typedef struct GLAY_DisplayRead {
  GLAY_DisplayKind kind;
  bool flex; ///< A ::GLAY_DISPLAY_FLOW_ROOT box whose inside is a flex or grid formatting context: its children are items.
  bool grid; ///< And that context is a grid one (grid.c).
  GLAY_RubyRole ruby;   ///< The ruby part the box is, ::GLAY_RUBY_NONE for none: an inline box's, or a principal box's.
  GLAY_TableRole table; ///< The part of a table the box is, ::GLAY_TABLE_ROLE_NONE for none.
  bool math;            ///< `block math` or `inline math`.
  bool inline_math;     ///< The second.
  bool list_item;       ///< The box is a list item (CSS Lists 3, 2): block-level, or an inline box or atomic inline.
  bool run_in;          ///< For ::GLAY_DISPLAY_INLINE and ::GLAY_DISPLAY_INLINE_BLOCK: the outer display is `run-in` (CSS Display 3, 5).
  const char * feature; ///< For ::GLAY_DISPLAY_REFUSED: static.
  const char * step;    ///< For ::GLAY_DISPLAY_REFUSED: static.
} GLAY_DisplayRead;

/** Whether the style's box is a legacy `-webkit-box` or `-webkit-inline-box` (Compatibility Standard): a flex container
    whose direction, packing, alignment and items' flexibility and order are the `-webkit-box-*` properties'. A vertical
    one that clamps its lines computes to `flow-root` (markup) and is none. */
bool glay__legacy_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The main axis a flex container of `style` has: whether it is the block axis, and whether it is reversed. */
void glay__flex_direction(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * column, bool * reverse);

GLAY_Result glay__read_display(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_DisplayRead * out,
    GLAY_Error * error);

/** The ruby part a computed `display` makes (glay__read_display()'s `ruby`), without the rest of the reading. */
GLAY_RubyRole glay__ruby_role_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The `transform` functions of `list` (a computed `transform` that is not `none`) post-multiplied into the identity,
    against a reference box of `width` by `height`, unzoomed: CSS Transforms 2's resolved value. */
GLAY_Result glay__transform_list_matrix(const GMARK_CSS_Value * list, GLAY_Unit width, GLAY_Unit height, double out[16],
    bool * clamped, GLAY_Error * error);

/** What the CSSOM answers (cssom.c) read of a context's last layout. */
typedef struct GLAY_ContextView {
  const GLAY_StyledTree * tree;
  const GMARK_CSS_Registry * registry;
  const GLAY_FlowProps * props;
  const GLAY_BoxTree * boxes;     /**< NULL: none was built. */
  const struct GLAY_Regions * regions; /**< The named flows (gen_region.h). */
  const GLAY_Mode * inline_mode;  /**< Of a non-replaced inline box. */
  const GLAY_Mode * text_mode;    /**< Of a text run. */
  const GLAY_Mode * break_mode;   /**< Of a forced break (`br`). */
  const GLAY_Refusal * refusals;  /**< Box generation's. */
  size_t refusal_count;
  const char * diagnostic;        /**< The `feature` of a refusal that is a diagnostic only. */
} GLAY_ContextView;

void glay__context_view(const GLAY_Context * context, GLAY_ContextView * out);

/** The selector of pseudo-element `pseudo` (`::before`), its length in `*length`; NULL for none. */
const char * glay__pseudo_selector(GLAY_Pseudo pseudo, size_t * length);

/** A list of one part as that part; any other value as itself. */
const GMARK_CSS_Value * glay__value_single(const GMARK_CSS_Value * value);

/** Whether a keyword value is `word` (ASCII case-insensitive, as CSS keywords are). */
bool glay__is_keyword(const GMARK_CSS_Value * value, const char * word);
/** Whether `value` is the function `name` (ASCII case-insensitive): markup keeps a function's name as its text. */
bool glay__is_function(const GMARK_CSS_Value * value, const char * name);

/** A flow's four logical edges as physical ones, by GMARK_CSS_Side. */
void glay__physical_edges(const GMARK_CSS_Flow * flow, GLAY_Unit inline_start, GLAY_Unit inline_end,
    GLAY_Unit block_start, GLAY_Unit block_end, GLAY_Unit out[4]);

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

/** A box's intrinsic sizes in one axis (CSS Sizing 3, intrinsic sizes): its min-content and max-content sizes, border box. */
typedef struct GLAY_Intrinsic {
  GLAY_Unit min_content;
  GLAY_Unit max_content;
} GLAY_Intrinsic;

/** A block-level box's used inline size and inline margins (CSS 2 §10.3.3, §10.4), in the containing block's flow. */
typedef struct GLAY_InlineUsed {
  GLAY_Unit border_box;   ///< The border-box inline size.
  GLAY_Unit margin_start; ///< The used inline-start margin.
  GLAY_Unit margin_end;   ///< The used inline-end margin (what the equation leaves it).
} GLAY_InlineUsed;

/**
 * The room stretch-fit sizing fits a margin box into in one axis of `flow`: `room`, and where it is definite the margins on
 * the sides in `joined` (::GLAY_ConstraintSpace::stretch_joined) more, so that they count as zero. CSS Sizing 3,
 * "Stretch-fit Sizing": for an in-flow block-level box in the block axis, "if the ancestor element percentages resolve
 * against does not have a block-start border or padding and is not an independent formatting context, treat the element's
 * block-start margin as zero", and the block-end one likewise.
 */
GLAY_Size glay__stretch_room(const GLAY_Size * room, const GMARK_CSS_Flow * flow, bool inline_axis, GLAY_Unit start, GLAY_Unit end,
    uint8_t joined, bool * clamped);

/**
 * The used inline size of a block-level box in normal flow whose inline axis is its containing block's (`cb_inline`
 * long), with the intrinsic size keywords (CSS Sizing 3 and 4, the sizing values): `sizes` are the box's own min-content and
 * max-content sizes, NULL when they have not been measured. When a value needs them and `sizes` is NULL, `*needs` is
 * set and `out` is not written: the caller measures the box and calls again. `needs` may be NULL only with `sizes`.
 * `block_basis` is what the box's block-axis percentages resolve against: an automatic inline size with a preferred aspect
 * ratio comes from a definite block size through it (CSS Sizing 4, 5.1). `block_avail` is the block size the containing
 * block's content box offers, which an inline size of `contain` fits the ratio into (CSS Sizing 4, 7.1); `joined` the sides
 * on which a stretch-fit block size counts the margin as zero (glay__stretch_room()). With
 * `fit_auto` an automatic inline size is `fit-content` (CSS Box Alignment 3, 6.1: the automatic size of a block-level box
 * whose justify-self is not normal). `through` (NULL: the ratio's own rule) overrides what a preferred aspect ratio gives
 * an automatic inline size: indefinite for no ratio, else that border-box size. */
GLAY_Result glay__block_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb_inline, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, bool fit_auto, const GLAY_Intrinsic * sizes, const GLAY_Size * through, GLAY_InlineUsed * out, bool * needs, bool * clamped,
    GLAY_Error * error);

/**
 * glay__block_inline_size() for a box beside floats, which has `room` to fill between them and its margins: an automatic size,
 * `stretch` and `fit-content` are of that, and percentages of `cb_inline` still (CSS Sizing 3, "Stretch-fit Sizing").
 */
GLAY_Result glay__beside_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb_inline, GLAY_Unit room, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, bool fit_auto, const GLAY_Intrinsic * sizes, GLAY_Unit * border_box, bool * needs, bool * clamped,
    GLAY_Error * error);

/** The inline margins of a block-level box whose extent in the containing block's inline axis is already known
    (`extent`, its margin box less its margins): CSS 2 §10.3.3 with that as the width and no padding or border apart. */
void glay__solve_inline_margins(GLAY_Unit cb_inline, GLAY_Unit extent, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * used_ms,
    GLAY_Unit * used_me, bool * clamped);

/**
 * A block-level box's min-content and max-content contributions to its containing block's inline size (CSS Sizing 3,
 * intrinsic contributions): its outer size, margins included, under a min-content and a max-content constraint, its own `width`,
 * `min-width` and `max-width` applied. `basis` is the containing block's inline size, indefinite while that size is
 * itself being found: a percentage that would resolve against it is then cyclic (5.2.1), and a preferred or max size
 * holding one is its initial value, a min size, margin or padding holding one resolves against zero. `sizes` and `needs`
 * are as for glay__block_inline_size(), `block_avail` and `joined` too (a stretch-fit block size is definite under an inline
 * constraint, and a preferred aspect ratio carries it), and `letter_block` as for glay__fit_inline_size(). A contribution may be negative
 * (negative margins); the container floors its sum. `compressible` is the box's (box_internal.h).
 */
GLAY_Result glay__inline_contribution(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, const GLAY_Size * letter_block, const GLAY_Intrinsic * sizes, GLAY_Intrinsic * out, bool * needs, bool * clamped,
    bool compressible, GLAY_Error * error);

/** glay__inline_contribution() for a box whose margin and padding percentages are of another size than its inline sizes':
    `edge_basis`, where an orthogonal box's containing block has its inline size and its block size is not known. */
GLAY_Result glay__edged_contribution(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, const GLAY_Size * edge_basis, const GLAY_Size * basis, const GLAY_Size * block_basis,
    const GLAY_Size * block_avail, uint8_t joined, const GLAY_Size * letter_block, const GLAY_Intrinsic * sizes, GLAY_Intrinsic * out, bool * needs, bool * clamped,
    bool compressible, GLAY_Error * error);

/** What a table gives its inline size: the intrinsic sizes of its grid, border box, the captions' minimum held in both. */
typedef struct GLAY_TableIntrinsic {
  GLAY_Intrinsic sizes;
  GLAY_Unit automatic; ///< What stands for its max-content size where its `width` is `auto`: percentages of columns enlarge it.
  GLAY_TableEdges edges; ///< Its borders in the collapsed model.
} GLAY_TableIntrinsic;

/** Whether `box` is a table wrapper box, whose size and margins the functions below find: its parent places it by them, and
    an anonymous one, which has its parent's style, has no width, margin, padding or border. */
bool glay__table_wrapper(const GLAY_Box * box);

/** Whether `caption` is placed after its table's grid (`caption-side`). */
bool glay__table_caption_below(const GLAY_FlowProps * props, const GLAY_Box * caption);

/** Whether `box` is the root element's: in the initial containing block before what is in the top layer, or without one in an
    embedded layout. */
bool glay__table_root(const GLAY_Box * box);

/** The flow of block-level box `box` in a box whose own is `around`: its style's, but that a box of the root element has the principal writing
    mode, which is `around` there. */
GMARK_CSS_Flow glay__block_flow_of(const GLAY_Box * box, const GMARK_CSS_Flow * around);
/** The writing mode and direction of a cell in a table of `table`: its own, or for an anonymous one what it inherits, which is
    the table's where that comes from the root element, whose used ones are the principal ones. */
GMARK_CSS_Flow glay__table_cell_flow(const GLAY_Box * cell, const GMARK_CSS_Flow * table);

/** How much higher than its grid the wrapper is, in its own flow: its captions with their margins. */
GLAY_Unit glay__table_captions_size(const GLAY_Fragment * wrapper, bool * clamped);

/** Its margins, as glay__read_margins() reads them. */
GLAY_Result glay__table_margins(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit basis,
    GLAY_Margin * is, GLAY_Margin * ie, GLAY_Margin * bs, GLAY_Margin * be, bool * clamped, GLAY_Error * error);

/**
 * A table's used inline size, border box, in its own flow `flow` (CSS Tables 3, "Computing the table width"): its `width`,
 * or for `auto` its shrink-to-fit width, `stretch` it all the same, in `available`; then `max-width` and `min-width`; and
 * never less than its min-content size. The bases are glay__fit_inline_size()'s. `fitted` is what the keyword `fit-content`
 * fits it into: `available`, but for a positioned one no more than its containing block (both browsers).
 */
GLAY_Result glay__table_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    uint8_t joined, GLAY_Unit available, GLAY_Unit fitted, bool stretch, const GLAY_TableIntrinsic * table, GLAY_Unit * border_box,
    bool * clamped, GLAY_Error * error);

/** What it contributes to the size of a box around it whose inline axis is its own (glay__inline_contribution()). */
GLAY_Result glay__table_contribution(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * basis, const GLAY_Size * block_basis, const GLAY_Size * block_avail, uint8_t joined,
    const GLAY_TableIntrinsic * table, GLAY_Intrinsic * out, bool * clamped, GLAY_Error * error);

/**
 * An inline initial letter's border-box size in one axis of `flow` (CSS Inline 3, Sizing the Initial Letter Box): "if
 * the initial letter's preferred width/preferred height is definite, use that value (clamped as required by the min
 * size and max size properties, and handling 'box-sizing' as required) for that dimension of the box. Otherwise it is
 * considered to have an automatic size", `automatic` (its border box). The min and max sizes hold the automatic size
 * too, since they apply to every box that accepts `width` or `height` (CSS Sizing 3, 5.2). A percentage, and
 * stretch-fit sizing, are against `basis`, the containing block's size in the axis (NULL or indefinite: a preferred or
 * max size holding one is automatic, a min size resolves against zero, as for any box). An intrinsic keyword is the
 * automatic size: the letter's content is one line laid out as wide as it is. `margins` and `pb` are its margins, and
 * its padding and border, in the axis. No preferred aspect ratio: it does not apply to inline boxes (CSS Sizing 4).
 * `*is_auto` (NULL: not asked) says whether the preferred size is automatic, which the min and max sizes may still hold.
 */
GLAY_Result glay__letter_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool inline_axis, const GLAY_Size * basis, GLAY_Unit margins, GLAY_Unit pb, GLAY_Unit automatic, GLAY_Unit * border_box,
    bool * is_auto, bool * clamped, GLAY_Error * error);

/** Whether the inline-axis padding of `style` (sides by `flow`) has a percentage: a measure of the box then reads its
    containing block's inline size. */
/** Whether the preferred inline size of `style` in `flow` holds a percentage. */
bool glay__inline_size_needs_basis(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow);

bool glay__inline_padding_needs_basis(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow);

/* ---- modes ---- */

/** Whether `box` is a flex container: its mode is the flex one (a block box's, whose content flex.c lays out). */
bool glay__box_flex_container(const GLAY_Box * box);

/** Which of the Quirks Mode Standard's fill quirks a block box takes (§3.6, §3.7). */
typedef enum GLAY_FillQuirk {
  GLAY_FILL_NONE = 0, ///< Neither.
  GLAY_FILL_HTML,     ///< The html element fills the viewport: the root, an HTML `html` element, in quirks mode.
  GLAY_FILL_BODY      ///< The body element fills the html element: the document's body element, in quirks mode.
} GLAY_FillQuirk;

/** The viewport's overflow (CSS Overflow 3, 3.3): the viewport takes the `overflow` values of the root element, or of an
    HTML root's first body child whose display is not none when the root's are `visible` in both axes; the element they
    come from then has a used overflow of `visible`. Box generation sets it; the initial containing block's mode (whose
    `ctx` this is) and the block modes read it. */
struct GLAY_InlineEnv;

typedef struct GLAY_ViewportData {
  const GLAY_FlowProps * props;
  GLAY_Node source;                        ///< The element the values come from; NULL when there is no root.
  const GMARK_CSS_Computed_Style * style;  ///< Its style, which the context holds a reference to.
  struct GLAY_InlineEnv * inl;             ///< Inline layout's, as a block box's (GLAY_BlockModeData::inl).
  /** The root is laid out in a fixed containing block (glay_context_layout_embedded()): the space's sizes, not the
      environment's viewport, with no viewport overflow and no scrollbars of its own. */
  bool embedded;
} GLAY_ViewportData;

struct GLAY_InlineEnv;

/** A box's used `position` (CSS Positioned Layout 3, 2). */
typedef enum GLAY_Position {
  GLAY_POSITION_STATIC,
  GLAY_POSITION_RELATIVE,
  GLAY_POSITION_ABSOLUTE,
  GLAY_POSITION_FIXED,
  GLAY_POSITION_STICKY
} GLAY_Position;

GLAY_Position glay__position(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** The position of `box`: its style's, but a box of the top layer is `fixed` or else `absolute` whatever it says
    (CSS Positioned Layout 4). */
GLAY_Position glay__box_position(const GLAY_FlowProps * props, const GLAY_Box * box);

/** Whether `v`, a `will-change` value, names one of the `count` properties of `names` (ASCII case-insensitively). */
bool glay__will_change_names(const GMARK_CSS_Value * v, const char * const * names, size_t count);

/** Whether `style` gives property `id` a value other than the keyword `initial`. */
bool glay__set_to_other_than(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const char * initial);


/** One inset of `style`, property `id`: `*set` false for `auto`, and for a percentage of an indefinite size (`basis`
    NULL). */
GLAY_Result glay__inset(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GLAY_Unit * basis, bool * set,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** The containing block relative insets resolve against: its flow and content box. The block size is indefinite where a
    percentage of it behaves as `auto`. */
typedef struct GLAY_InsetBasis {
  const GMARK_CSS_Flow * flow;
  GLAY_Unit inline_size;
  GLAY_Size block_size;
} GLAY_InsetBasis;

/** Adds to `*offset` (logical in `basis`'s flow) how far `position: relative` moves a box of `style` from where the flow
    puts it (CSS Positioned Layout 3, 3.3); nothing for any other position. */
GLAY_Result glay__relative_offset(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_InsetBasis * basis, GLAY_LogicalOffset * offset, bool * clamped, GLAY_Error * error);

/** Marks child `index` of `builder` where `style` makes its box sticky (CSS Positioned Layout 3, 3.4); `cb_inline` is
    its containing block's inline size, in `cb_flow`; `inline_box`, it is a non-replaced inline box's fragment. */
GLAY_Result glay__mark_sticky(const GLAY_FlowProps * props, const GLAY_Allocator * a, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb_inline, bool inline_box, GLAY_FragmentBuilder * builder, size_t index,
    const GLAY_Box * piece_of, bool * clamped,
    GLAY_Error * error);

/** The used values of the insets of a `position: relative` box of `style`, by physical side: each inset that is not
    `auto` as it resolves (an over-constrained end one too, as the pinned browsers answer), an `auto` one the negation of
    the other, or 0. `*sides` gets bit 1 << side for each, none for any other position. */
GLAY_Result glay__used_relative_insets(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_InsetBasis * basis, unsigned * sides, GLAY_Unit out[4], bool * clamped, GLAY_Error * error);

/** glay__relative_offset() of `box` and of each inline box it is in, all of which move it, up to and not including `stop`,
    the block container: the walk also ends at the first box above `box` that is not inline-level (an anonymous block
    box). `pass` (glay__box_new_pass()) keys what the walk keeps at each inline box: calls with one `stop` and `basis` may
    share it. */
GLAY_Result glay__relative_chain(const GLAY_FlowProps * props, const struct GLAY_InlineEnv * env, const GLAY_Box * box,
    const GLAY_Box * stop, const GLAY_InsetBasis * basis, uint64_t pass, GLAY_LogicalOffset * offset, bool * clamped,
    GLAY_Error * error);

/** What a block mode's `ctx` points to. */
typedef struct GLAY_BlockModeData {
  struct GLAY_InlineEnv * inl; ///< Inline layout's (inline_internal.h): a block container with inline content lays it out there.
  bool anonymous;      ///< An anonymous block box (CSS 2 §9.2.1.1): its style is its parent's, and none of its box properties apply.
  const GLAY_FlowProps * props;
  bool independent;    ///< The box establishes an independent block formatting context (flow-root, the root element).
  bool quirks;         ///< The document is in quirks mode: the percentage height calculation quirk holds (§3.5).
  GLAY_FillQuirk fill; ///< The fill quirk the box takes, when its computed block size is `auto`.
  bool principal;      ///< The root element's box: its used writing mode and direction are the space's, the principal writing mode (CSS Writing Modes 4, 8), not its computed ones.
  bool atomic;         ///< An atomic inline (`inline-block`): inline-level, independent, placed by its parent's inline layout.
  /** The root of a layout in a fixed containing block: its border box is the rectangle (the space's fixed sizes), with no
      margin, border, padding, size, aspect ratio or transform of its own. */
  bool embedded;
  const GLAY_ViewportData * viewport; ///< Whose overflow went to the viewport (that box's own is laid out as `visible`).
  /** A flex or grid container's mode: the box is a block box's, whose children are items, laid out by flex.c or, */
  bool flex;
  bool grid; ///< with `flex` set too, by grid.c.
  bool math; ///< A box of a formula, whose content math.c or math_token.c lays out (math_internal.h).
  /** A table wrapper box (table_wrap.c), with `anonymous` set: its padding, borders, sizes and overflow are the grid's. Its
      block-level children are the captions and, between them, the grid. */
  bool wrapper;
  /** The column flow of a multi-column container (multicol.c), with `anonymous` and `independent` set: the box all of the container's
      content is in, whose fragments are the column boxes. */
  bool columns;
  struct GLAY_ColumnNoteHook * column_notes; /**< Of a multi-column container: asked for the footnotes of its columns (column_notes.h). */
} GLAY_BlockModeData;

static inline bool glay__pseudo_scroll_group(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_SCROLL_MARKER_GROUP || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP;
}

/** Whether the box of an element's pseudo-element goes beside the element's, and not in it: a marker group's or a scroll button's. */
static inline bool glay__pseudo_beside(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_SCROLL_MARKER_GROUP ||
         (pseudo >= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END);
}

/** Whether a pseudo-element is a ::marker: a list item's (an element, a details' slot or its default summary), a list item ::before's or ::after's, or a footnote's. */
static inline bool glay__pseudo_marker(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_MARKER || pseudo == GLAY_PSEUDO_BEFORE_MARKER || pseudo == GLAY_PSEUDO_AFTER_MARKER ||
         pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_MARKER || pseudo == GLAY_PSEUDO_FOOTNOTE_MARKER ||
         pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER;
}

/** Whether a pseudo-element is the footnote area of a page. */
static inline bool glay__pseudo_page_notes(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_PAGE_FOOTNOTES;
}

/** Whether a pseudo-element is a page-margin box of a page. */
static inline bool glay__pseudo_page_margin(GLAY_Pseudo pseudo) {
  return pseudo >= GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER && pseudo <= GLAY_PSEUDO_PAGE_LEFT_TOP;
}

/* Whether `pseudo` is a ::first-letter: a block's, or a details' slot's (`::details-content::first-letter`). */
static inline bool glay__pseudo_first_letter(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_FIRST_LETTER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER;
}

/* ---- overflow (overflow.c; CSS Overflow 3 and 4, CSS Scrollbars 1) ---- */

/** How a box treats its overflow, as its style and the environment say. */
typedef struct GLAY_OverflowUsed {
  GLAY_Overflow x, y;           ///< The used `overflow-x` and `overflow-y` (3.1: visible and clip beside a scrolling axis become auto and hidden).
  bool scroll;                  ///< A scroll container: either is hidden, scroll or auto.
  GLAY_Unit thickness;          ///< Its scrollbars' thickness: the environment's for its `scrollbar-width`, 0 for `none`.
  bool none;                    ///< `scrollbar-width: none`: no scrollbar shows, and none takes room.
  bool stable, both_edges;      ///< `scrollbar-gutter: stable`, and `both-edges` with it.
  GLAY_Unit clip_margin[4];     ///< `overflow-clip-margin`'s length on each physical side (::GMARK_CSS_Side).
  int clip_box[4];              ///< Its `<visual-box>` on each side: 0 content-box, 1 padding-box, 2 border-box.
  bool rl_left;                 ///< In vertical-rl and sideways-rl its vertical scrollbar is at the left (::GLAY_SCROLLBAR_RL_LEFT).
} GLAY_OverflowUsed;

/** The used overflow of `style`; all visible for a box whose overflow is laid out elsewhere (an anonymous box, one whose
    value went to the viewport): the caller passes NULL `style` for it. `env` may be NULL (no scrollbars take room). */
GLAY_Result glay__overflow_read(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_Environment * env,
    GLAY_OverflowUsed * out, bool * clamped, GLAY_Error * error);

/** The used overflow of a table's grid or its wrapper, neither of which scrolls: `hidden` clips as `clip` does, and what would scroll is
    `visible` (CSS Tables 3, "Overrides applying in all modes"). With `contained`, paint containment clips too. */
GLAY_Result glay__overflow_read_table(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Computed_Style * contained,
    GLAY_OverflowUsed * out, bool * clamped, GLAY_Error * error);

/** Whether `style` makes its box a scroll container (CSS Overflow 3, 3): `hidden`, `scroll` or `auto` in either axis. */
bool glay__overflow_scrolls(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The viewport's used overflow (CSS Overflow 3, 3.3): the values of `source` (the root's or the body's; NULL: none),
    `visible` as `auto` and `clip` as `hidden`, so always a scroll container; its scrollbars are `root`'s. */
void glay__overflow_read_viewport(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * source,
    const GMARK_CSS_Computed_Style * root, const GLAY_Environment * env, GLAY_OverflowUsed * out);

/** The used overflow along the inline and block axes of `flow`. */
GLAY_Overflow glay__overflow_inline(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow);
GLAY_Overflow glay__overflow_block(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow);

/** The scrollbar gutters of a scroll container in the logical sides of `flow`: the block-axis scrollbar's, there when
    `block_bar` shows or `stable` reserves it (and on the opposite edge too under `stable both-edges`), and the
    inline-axis scrollbar's when `inline_bar` shows, each on the side the environment's placement gives it
    (::GLAY_Environment::scrollbar_placement). */
void glay__overflow_gutters(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow, bool inline_bar, bool block_bar, GLAY_Edges * out);

/** The overflow clip edge of a box with its border box `size`, padding and border in the sides of `flow` (CSS Overflow 4,
    `overflow-clip-margin`): its `<visual-box>` outset by the margin, per side. */
GLAY_LogicalRect glay__overflow_clip_edge(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size,
    const GLAY_Edges * padding, const GLAY_Edges * border, bool * clamped);

/** What `contain` and `content-visibility` give a box (CSS Containment 2), before whether each applies to it: size
    containment does not apply to an inline box, and none of them to a box that is not a principal box. */
typedef struct GLAY_Containment {
  bool size;        ///< Size containment (`size`, `strict`, `content-visibility: hidden`).
  bool inline_size; ///< Inline-size containment (`inline-size`).
  bool layout;      ///< Layout containment (`layout`, `content`, `strict`, `content-visibility: hidden`).
  bool style;       ///< Style containment (as layout).
  bool paint;       ///< Paint containment (as layout).
  bool contain_style; ///< Style containment from `contain` or `container-type`: an inline box's, which `content-visibility` does not apply to.
  bool query;       ///< A size query container (`container-type` `size` or `inline-size`): an independent formatting context.
  bool skips;       ///< `content-visibility: hidden`: the box's contents are skipped.
  bool cv_auto;     ///< `content-visibility: auto`: the box's contents are skipped while it is not relevant to the user,
                    ///< which box generation asks (GLAY_BoxSkip); the containment it always gives is set here.
  bool any;         ///< Any containment, or `content-visibility` other than `visible`.
} GLAY_Containment;

/** The containment of `style` (NULL: none). What `content-visibility: auto` gives beyond layout, style and paint
    containment depends on the element's relevance to the user, which only box generation knows: a box that skips its
    contents says so itself (glay__box_skip()). */
void glay__containment_read(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Containment * out);

/** `contain-intrinsic-width` (`width`) or `-height` of `style`: the size its size containment takes in that axis (CSS
    Sizing 4, 5.2: `none` is 0). `*remembered` when the value asks for a last remembered size (`auto`), which replaces
    `*out` while the box skips its contents and the element has one (glay__contain_used()). */
GLAY_Result glay__contain_intrinsic(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool width,
    GLAY_Unit * out, bool * remembered, bool * clamped, GLAY_Error * error);

/** The `feature` of an entry among a layout's refusals that is no refusal but the diagnostic ::GLAY_DIAG_GRID_CLAMPED.
    Known by its address. */
extern const char glay__diag_grid_clamped[];
/** Whether the box has no contain-intrinsic size in that axis: size containment then sizes it "as if empty". */
bool glay__contain_empty(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool width);

/** The size the size containment of `box` (of `style`) takes in physical axis `width` or height: its
    `contain-intrinsic-*` length, or the element's last remembered size in that axis when the value is `auto`, the box
    skips its contents and the element has one (CSS Sizing 4, 5.2: "If auto is specified and the element has a last
    remembered size and is currently skipping its contents"). */
GLAY_Result glay__contain_used(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool width, GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** Paint containment's clip (CSS Containment 2, 3.3): a box that is no scroll container clips its contents at its
    overflow clip edge, as `overflow: clip` does in each axis (`overflow-clip-margin` too). */
GLAY_Result glay__overflow_paint_contain(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    GLAY_OverflowUsed * out, bool * clamped, GLAY_Error * error);

/* ---- transforms (transform.c; CSS Transforms 1 and 2) ---- */

/** Whether `style` transforms its box: `transform`, `translate`, `rotate` or `scale` other than `none`, or an offset path
    (glay__motion_any()). */
bool glay__transform_any(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The current transformation matrix of a box of `style` (CSS Transforms 2, 6), column-major, in px, in its own physical
    coordinates: the origin at its border box's top-left, whose size is `width` by `height`. `content` is its content
    box there (the reference box of `transform-box: content-box`). With `motion`, the parts before and after the offset
    transform go there and `out` is the two with none between (the box is placed later, glay__motion_place()); without,
    the offset transform is not in `out`. */
GLAY_Result glay__transform_matrix(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit width,
    GLAY_Unit height, const GLAY_PhysicalRect * content, double out[16], GLAY_FragmentMotion * motion, bool * clamped,
    GLAY_Error * error);

/* ---- motion paths (motion.c; Motion Path 1) ---- */

/** Whether `style` gives its box an offset path layout builds: `offset-path` other than `none` and without a `url()`
    (refused at box generation, glay__motion_url(), and laid out as `none`). */
bool glay__motion_any(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `style`'s `offset-path` holds a `url()`. */
bool glay__motion_url(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The coordinate boxes of a containing block a `<coord-box>` names (CSS Box 4, 3.1). */
enum { GLAY_MOTION_CONTENT_BOX = 0, GLAY_MOTION_PADDING_BOX, GLAY_MOTION_BORDER_BOX, GLAY_MOTION_BOXES };

/** A containing block the boxes in it are placed on their offset paths in (glay__fragment_builder_place(), whose `ctx`
    this is for glay__motion_place()). */
typedef struct GLAY_MotionFrame {
  const GLAY_FlowProps * props;
  const GLAY_Allocator * allocator;
  /** Its content, padding and border boxes (by GLAY_MOTION_*): x, y, width and height in px, physical, in its border
      box's coordinates. */
  double boxes[GLAY_MOTION_BOXES][4];
  /** The element that establishes it, whose `border-radius` rounds a path that is a `<coord-box>` alone; NULL for an
      anonymous box and the initial containing block, which have none. */
  const GMARK_CSS_Computed_Style * style;
  /** Set when a value was clamped. */
  bool * clamped;
  /** The styled tree, whose `url_shape` gives the path of an `offset-path: url()`; and set when it was asked. */
  const GLAY_StyledTree * tree;
  bool * url_read;
} GLAY_MotionFrame;

/** A ::GLAY_FragmentPlace: the transformation matrix of the box `fragment` (with motion parts) whose border box's top-left
    corner is at (x, y) in the containing block `ctx` (a ::GLAY_MotionFrame): its parts before and after the offset
    transform, with that between (Motion Path 1, 2.10). */
GLAY_Result glay__motion_place(void * ctx, const GLAY_Fragment * fragment, double x, double y, GLAY_FragmentTransform * out,
    GLAY_Error * error);

/** A ::GLAY_FragmentThrough: whether the boxes in `fragment` have its parent's containing block (a line, or a fragment
    no block-level or atomic box's layout made: an inline box's). */
bool glay__motion_through(const GLAY_Fragment * fragment);

/** The perspective matrix a box of `style` and border box `width` by `height` gives its children (`perspective` and
    `perspective-origin`, whose reference box is `content` under `transform-box: content-box`), in its own coordinates as
    above: false for `perspective: none` (or a failure, in `*result`). */
bool glay__perspective_matrix(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit width,
    GLAY_Unit height, const GLAY_PhysicalRect * content, double out[16], bool * clamped, GLAY_Error * error,
    GLAY_Result * result);

/** The block mode's step and release (one function for every block box; the mode's data says which). */
GLAY_Result glay__block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
void glay__block_release(const GLAY_Mode * mode, void * local);

/** Whether `style` asks for columns: a `column-count`, a `column-width` or a `column-height` that is not `auto` (CSS Multi-column 2, 2). */
bool glay__multicol_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Whether a multi-column container's rows wrap or have a height of their own. */
bool glay__multicol_rows(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether the content of a block container of `style` is a fragmented flow whose overflow is not rendered: `continue: discard` (CSS
    Overflow 4). Where it has no columns either, its one fragmentainer is laid out as a column is. */
bool glay__continue_discard(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The column flow of `box` where that is a multi-column container, or one whose content is discarded, else NULL. Only its
    outside markers and its rendered legend are before it in the box. */
const GLAY_Box * glay__multicol_flow(const GLAY_Box * box);

/** Whether a style asks for `column-span: all`, which makes its box begin a formatting context wherever it is (CSS Multi-column 1, 6). */
bool glay__column_span_all(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Whether `box` spans the columns of the container it is in: in flow in that one's own block formatting context, with no containing block of
    fixed-position boxes between the two. */
bool glay__multicol_spans(const GLAY_FlowProps * props, const GLAY_Box * box);
/** Whether `box` spans the columns of the region it is shown in, where that has any: it is so in the block formatting context of its named flow. */
bool glay__multicol_spans_region(const GLAY_FlowProps * props, const GLAY_Box * box);
/** The first box in the tree that does after `after`, or for NULL of all, in the column flow `flow`; NULL: there is none. */
const GLAY_Box * glay__multicol_spanner(const GLAY_FlowProps * props, const GLAY_Box * flow, const GLAY_Box * after);

/** The container `box` is the column flow of; `box` itself where it is none. */
GLAY_Box * glay__multicol_around(GLAY_Box * box);

/** Whether a mode lays out a `frameset` or a `frame` in one (frameset.c), to which `position` and most properties do not apply. */
bool glay__frameset_mode(const GLAY_Mode * mode);

/** Whether `mode` is that of a frameset, a frame or the box round a frameset: what no fragmentainer divides. */
bool glay__frameset_whole(const GLAY_Mode * mode);

/** The initial containing block's mode: its `ctx` is the ::GLAY_FlowProps. */
GLAY_Result glay__viewport_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
void glay__viewport_release(const GLAY_Mode * mode, void * local);

/** Lay a block-level child out in a containing block: the space its parent gives it (design.md §12). `cb_percent_block`
    is what the child's block-axis percentages resolve against; `cb_available_block` the block size the containing
    block's content box offers (the fill quirks read it); `scrollport` the nearest scroll container's (NULL: none, the
    viewport's), in `flow`. */
void glay__child_space(const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, GLAY_Unit border_box_inline, const GLAY_Environment * environment,
    const GLAY_Scrollport * scrollport, GLAY_ConstraintSpace * out);

/**
 * The border-box inline size, in its own flow, of a box sized by shrink-to-fit (CSS 2 §10.3.9 for an atomic inline) or
 * by fit-content into `available` (CSS Writing Modes 4, 7.3.2 for an orthogonal flow): an automatic size is
 * `min(max-content, max(min-content, stretch-fit))`, the stretch-fit size fitting the margin box (`auto` margins as zero)
 * into `available`; a percentage resolves against `basis` (indefinite: an automatic size, a min of 0, a max of none);
 * padding and margin percentages against `cb_inline` (indefinite: zero, the cyclic case). `flow` names the box's inline
 * sides. `sizes` and `needs` are as for glay__block_inline_size(). `letter_block` is an atomic initial letter's
 * automatic block size (glay__inline_letter_block(); NULL or indefinite: none), which a preferred aspect ratio reads as
 * a definite block size. `letter_inline` is the same span for an atomic initial letter orthogonal to its block container,
 * where it lies in the box's own inline axis (NULL or indefinite: none): an automatic inline size is that span, held by
 * the min and max as a definite size is. `joined` is as for glay__block_inline_size(), and holds for the box's inline axis too
 * where that is the containing block's block axis: a stretch keyword reads it, an automatic size does not.
 */
GLAY_Result glay__fit_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * basis, const GLAY_Size * block_basis,
    const GLAY_Size * block_avail, uint8_t joined, const GLAY_Size * letter_block, const GLAY_Size * letter_inline, GLAY_Unit available,
    const GLAY_Intrinsic * sizes, bool stretch_auto, GLAY_Unit * border_box, bool * needs, bool * clamped,
    GLAY_Error * error);

/** The same for a table's cell, whose borders are `borders` in the collapsed model (GLAY_ConstraintSpace::cell_borders), and whose
    sizes are its border box's where `within` says so, whatever its `box-sizing`. */
GLAY_Result glay__fit_cell_inline_size(const GLAY_FlowProps * props, const GLAY_CellBorders * borders,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * basis,
    const GLAY_Size * block_basis, const GLAY_Size * block_avail, GLAY_Unit available, const GLAY_Intrinsic * sizes,
    bool within, GLAY_Unit * border_box, bool * needs, bool * clamped, GLAY_Error * error);

/** Put a cell's collapsed borders `borders`, where it has any, in the place of `border`, which is of `flow`. */
void glay__take_cell_borders(const GLAY_CellBorders * borders, const GMARK_CSS_Flow * flow, GLAY_Edges * border);

/** Measure a block-level child of a containing block (design.md §12): the space its parent gives it. `cb_inline` is the
    containing block's inline size, indefinite while the containing block is itself being measured (its children's
    inline percentages are then cyclic); the rest as glay__child_space(). */
void glay__measure_space(const GMARK_CSS_Flow * flow, const GLAY_Size * cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, const GLAY_Environment * environment, const GLAY_Scrollport * scrollport,
    GLAY_ConstraintSpace * out);

/* ---- replaced elements (replaced.c) ---- */

/** A ratio, `w / h`: a pair of integers, both above 0 (AL-6: never a `double` compared). */
typedef struct GLAY_Ratio {
  int32_t w, h;
} GLAY_Ratio;

/** A ratio from two finite numbers above 0, each held to 1/65536 (fewer bits for a side too large for that) and reduced:
    false when either is not finite and above 0, a degenerate ratio. */
bool glay__ratio_from(double w, double h, GLAY_Ratio * out);

/** Copy what a caller's callback filled (its `size` may stop short of the struct's end) into `out`, every field there. */
void glay__replaced_read(const GLAY_Replaced * given, GLAY_Replaced * out);

/** Where a replaced box is sized (design.md §12): its containing block's flow and sizes. `contribution` 0 lays it out; 1 and
    2 find its min-content and max-content contributions in the containing block's inline axis (CSS Sizing 3, 5.2), where
    a cyclic percentage resolves against zero for the min-content one and behaves as its initial value for the other. */
typedef struct GLAY_ReplacedSpace {
  GMARK_CSS_Flow cb_flow;
  GLAY_Size percent_inline, percent_block;     ///< What percentages resolve against (padding and margins: the inline one).
  GLAY_Size available_inline, available_block; ///< What stretch-fit and contain-fit sizing fill: the containing block's content box.
  uint8_t stretch_joined;                      ///< The sides on which they count its margin as zero (glay__stretch_room()).
  int contribution;
  /** `justify-self: stretch` applies to it (CSS Box Alignment 3, 6.1: "When the box's computed width/height ... is
      auto and neither of its margins ... are auto"): its automatic inline size is stretch-fit sizing. */
  bool stretch_inline;
  /** And its automatic block size: an absolutely positioned box's `align-self: stretch`. */
  bool stretch_block;
  /** An atomic initial letter's automatic block size, its border box's (inline_letter.c, glay__inline_letter_block()): its
      block size where its computed one is automatic. Indefinite for any other box. */
  GLAY_Size letter_block;
  /** A flex item's sizes its container imposes (CSS Flexbox 1, 9.7, 9.4): the flexed main size and the cross size, border box,
      in the containing block's inline and block axes; indefinite for none. Each is the axis's preferred size, and the
      axis's min and max hold nothing more (the container held it to them). */
  GLAY_Size forced_inline, forced_block;
  /** A flex item asked for its content's block size (CSS Flexbox 1, 9.2): its `height`, `min-height` and `max-height` are as if
      initial. */
  bool ignore_block;
  /** A flex item's min and max sizes in its main axis (`free_main_inline`: the containing block's inline axis, else its block
      axis) are the container's to apply, after the flex base size and the automatic minimum (CSS Flexbox 1, 9.2, 9.7): its
      own sizes do not carry them. */
  bool free_main, free_main_inline;
} GLAY_ReplacedSpace;

/**
 * The used border-box size of replaced box `box`, in its containing block's logical axes (CSS 2 §10.3.2, §10.3.4, §10.6.2,
 * the min and max of §10.4 and §10.7 with their constraint table; CSS Sizing 3 and 4's sizing values, `aspect-ratio`, its
 * min and max transfers and contain-fit sizing; the natural size as `image-orientation`, `image-resolution` and
 * `frame-sizing` make it). One function for every caller, so that the size a parent gives a replaced box and the size the
 * box lays itself out at are the same.
 */
GLAY_Result glay__replaced_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ReplacedSpace * space,
    GLAY_LogicalSize * border, bool * clamped, GLAY_Error * error);

/**
 * A replaced flex item's border-box size in one axis when its size in the other is `given` (border box): its main size from its
 * cross size (`from_main` false; CSS Flexbox 1, 4.5, the transferred size suggestion; 9.2) or its cross size from its main
 * size (`from_main`; 9.4, step 7). `*has_ratio` says it has a preferred aspect ratio to carry the size across. `main_inline`
 * says the main axis is the containing block's inline axis (a row).
 */
GLAY_Result glay__replaced_through_ratio(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * cb_flow,
    const GLAY_Size * percent_inline, const GLAY_Size * percent_block, bool main_inline, bool from_main, GLAY_Unit given,
    bool * has_ratio, GLAY_Unit * other, bool * clamped, GLAY_Error * error);

/** A replaced box's min-content and max-content contributions to its containing block's inline size, its inline margins
    included (`auto` and a cyclic percentage as zero), with `percent_block` the block-axis percentage basis, `joined`
    GLAY_ReplacedSpace's `stretch_joined` and `letter_block` as GLAY_ReplacedSpace's (NULL: indefinite). */
GLAY_Result glay__replaced_contribution(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * cb_flow,
    const GLAY_Size * percent_block, uint8_t joined, const GLAY_Size * letter_block, GLAY_Intrinsic * out, bool * clamped,
    GLAY_Error * error);

/** Whether `style` (a replaced element's) has `image-resolution: snap`, whose natural size depends on the environment's
    device pixel ratio (GLAY_BoxReplaced). */
bool glay__replaced_snaps(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** Whether `style`'s `appearance` makes a devolvable widget an ordinary element (CSS UI 4, 7.1: `none`). */
bool glay__appearance_devolves(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** The layout and measure of a replaced box, which the block mode hands it (its mode is a block mode whose box is replaced). */
GLAY_Result glay__replaced_step(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error);

/** The preferred aspect ratio `aspect-ratio` gives a non-replaced box (CSS Sizing 4, 5.1): false for none (`auto`, or a
    degenerate ratio), `ratio->w` along the inline axis of `flow` and `ratio->h` along its block axis. `*border_box` says the ratio is of the border box (a `<ratio>` alone under `box-sizing: border-box`). */
bool glay__aspect_ratio(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Ratio * ratio,
    bool * border_box);

/* ---- generated content (counters.c) ---- */

/** The `<image>` that makes an element or pseudo-element replaced (CSS Generated Content 3, 2: `<content-replacement>`, and
    a content list of a single image, which is one), or NULL when its content is not one image. */
const GMARK_CSS_Value * glay__content_replacement(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/** What a `content` function is (CSS Generated Content 3, 2). */
typedef enum GLAY_ContentFunction {
  GLAY_CONTENT_FN_UNKNOWN = 0,  ///< Not a function, or one layout does not know.
  GLAY_CONTENT_FN_COUNTER,      ///< counter()
  GLAY_CONTENT_FN_COUNTERS,     ///< counters()
  GLAY_CONTENT_FN_TARGET,       ///< target-counter(), target-counters(), target-text()
  GLAY_CONTENT_FN_NAMED_STRING, ///< string(), content()
  GLAY_CONTENT_FN_LEADER,       ///< leader()
  GLAY_CONTENT_FN_RUNNING,      ///< element() with the name of a running element
  GLAY_CONTENT_FN_IMAGE         ///< An `<image>` function.
} GLAY_ContentFunction;

GLAY_ContentFunction glay__content_function(const GMARK_CSS_Value * value);
/** The arguments of a `content` function: the first `max` of them in `out`, and in `*count` (0 at first) how many there are. */
void glay__content_arguments(const GMARK_CSS_Value * function, const GMARK_CSS_Value ** out, size_t * count, size_t max);
/** The name in a counter() or counters(), or NULL for anything else. */
const GMARK_CSS_Value * glay__content_counter(const GMARK_CSS_Value * value);

/** The counters, quote depth and generated text of one box generation (counters.c). */
typedef struct GLAY_Counters GLAY_Counters;

/** How a refusal found in generated content is reported: the context's own (gen_marker.c). */
typedef GLAY_Result (*GLAY_GenRefuseFn)(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error);

struct GLAY_LangTable; /* text_internal.h */

/** The style of `node` (`pseudo`) and its version, as the styled tree's callback `style` gives them (gen_style.c). */
GLAY_Result glay__gen_style(struct GLAY_Context * context, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    GLAY_Error * error);

/** The same where `box` is, once the boxes are made: what is in a fragment box may have other styles there. */
GLAY_Result glay__gen_style_at(struct GLAY_Context * context, const GLAY_Box * box, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error);

/** The text of a pseudo-element, kept where no box in its element's has it (page_strings.c). */
typedef struct GLAY_PseudoText {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  GMARK_CSS_Computed_Style * style, * originating; ///< References: the walk's pieces of the text are in them.
  char * text;                                     ///< Set by glay__counters_finish(); NULL: none.
  size_t length;
} GLAY_PseudoText;

/** One pseudo-element's generated content. */
typedef struct GLAY_GenContent {
  GLAY_Node node;                               ///< The originating element.
  GLAY_Pseudo pseudo;
  const GMARK_CSS_Computed_Style * style;       ///< The pseudo-element's: its content, quotes and counter properties.
  const GMARK_CSS_Computed_Style * originating; ///< The originating element's (a marker's `normal` reads its list-style-*).
  bool applies;                                 ///< Its counter properties take effect: it generates a box, and is not a ::marker (CSS Lists 3, 3.1.1).
  bool list_item;                               ///< With `applies`: it is a list item, which increments list-item (CSS Lists 3, 4.5).
  GLAY_Box * box;                               ///< The box its text goes to; NULL for none (its content still moves the quote depth).
  bool replaced;                                ///< Its content is one image that replaces it (glay__content_replacement()): its
                                                ///< counter properties apply, and its content makes no text.
  GLAY_GenRefuseFn refuse;
  void * user;
  /** An image of the content, or a marker image (`marker`): append an anonymous inline replaced element for it to `box`;
      `*made` false for an invalid image, which makes none. NULL: images are refused by name. */
  GLAY_Result (*image)(void * user, const GMARK_CSS_Value * image, bool marker, bool * made, GLAY_Error * error);
  /** A text run of the pseudo-element's style appended to `box`, which a run of the content's text between images goes to. */
  GLAY_Result (*segment)(void * user, GLAY_Box ** out, GLAY_Error * error);
  /** A leader of the content, `leader()` with the string `text` (`length` bytes): append a box for it to `box`, after the
      text so far; `*made` false for a string of line breaks alone, which makes none. */
  GLAY_Result (*leader)(void * user, const char * text, size_t length, bool * made, GLAY_Error * error);
  /** Its text goes to text runs in `box` (`segment`), as with images, never to `box` itself: a ::first-letter waits for
      it, and is made in a run (gen_marker.c). */
  bool runs;
  /** Its text makes anonymous flex or grid items: with `runs`, text that is empty makes no run, and so no item. */
  bool items;
  /** What string() is, or content() in `string-set`: text that outlives glay__counters_finish(). NULL: nothing. */
  GLAY_Result (*named)(void * named_user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error);
  void * named_user;
  const GMARK_CSS_Value * list; ///< glay__counters_text(): a `<content-list>` of `string-set`, in place of the style's `content`.
  size_t list_count;
  GLAY_PseudoText * said; ///< Where its text is kept besides, whether or not it has a box; NULL: nowhere.
} GLAY_GenContent;

/** Whether the generation made no counter and no operation on one, ends at quote depth 0 and read no counter style. */
bool glay__counters_quiet(const GLAY_Counters * c);
/** What the walk has done to counters and quotes so far (gen_list.c: whether a box's content reaches anything outside it). */
typedef struct GLAY_CounterStand {
  uint64_t touches;   ///< Counters made, changed or read, and quotes, since the reset.
  uint64_t quotes;    ///< The quotes among them.
  bool none_in_scope; ///< No counter is in scope here.
  uint64_t births;    ///< Counters instantiated since the reset.
  uint64_t absent_items; ///< `list-item` counters instantiated for want of one.
} GLAY_CounterStand;
void glay__counters_stand(const GLAY_Counters * c, GLAY_CounterStand * out);
/** Whether every counter moved or read after touch `touches` was instantiated after the first `births`, and none was
    looked for in vain (but for `list-item`, GLAY_CounterStand::absent_items). Quotes are not asked about. */
bool glay__counters_contained(const GLAY_Counters * c, uint64_t touches, uint64_t births);
/* Whether an element just walked, whose counters are those born after `births`, has a reversed() counter without a
   starting value: it is in scope in the element's following siblings, and its value counts what they do to it. */
bool glay__counters_reaches_on(const GLAY_Counters * c, uint64_t births);

/** Whether a counter whose value glay__counters_own() made unknown has been moved or read. */
bool glay__counters_lost(const GLAY_Counters * c);
/** Whether a `list-item` counter is in scope, and its value here: INT64_MIN where that is not known before the end. */
bool glay__counters_item(const GLAY_Counters * c, int64_t * value);
/** Before the element at hand closes: the counters its own properties made, after the first `births`, are `owner`'s, which
    hears of a later read (glay__box_set_exported()); with `unknown`, their values are not to be relied on. */
void glay__counters_own(GLAY_Counters * c, uint64_t births, GLAY_Box * owner, bool unknown);
/** A walk of one element's content has begun, after a reset: the whole tree's has counters in scope there that this one
    has not, so none_in_scope is false throughout. */
void glay__counters_outside(GLAY_Counters * c);

GLAY_Result glay__counters_create(const GLAY_Allocator * allocator, GLAY_Counters ** out, GLAY_Error * error);
/** What a target-counter(), target-counters() or target-text() shows: the counters of its name where its link leads, the outermost first, or text;
    either outlives the text it goes into. */
typedef struct GLAY_RefValue {
  bool found; ///< False: the link leads nowhere in the document.
  const int64_t * values;
  const char * text;
  size_t count; ///< Of `values`, or the bytes of `text`.
} GLAY_RefValue;
typedef GLAY_Result (*GLAY_CounterRefFn)(void * user, const GLAY_GenContent * g, const GMARK_CSS_Value * function, GLAY_RefValue * out, GLAY_Error * error);
/** Have `counters` ask `fn` for them. */
void glay__counters_refs(GLAY_Counters * counters, GLAY_CounterRefFn fn, void * user);
void glay__counters_destroy(GLAY_Counters * counters);
/** Start a box generation: no counters, depth 0, quote depth 0; counter style names are looked up in `tree`. */
void glay__counters_reset(GLAY_Counters * counters, const GLAY_StyledTree * tree, struct GLAY_LangTable * langs);
/** Whether the generation since the reset looked a counter style name up, and the definitions' version it was given
    (the styled tree's `counter_style`): what the boxes' text depends on beyond the styles. */
bool glay__counters_styles_read(const GLAY_Counters * counters, uint64_t * version);
/** An element in tree order that generates a box (`style` its own, whose counter properties apply), or one with
    `display: contents` (`style` NULL), whose pseudo-elements and children follow until glay__counters_close(). */
GLAY_Result glay__counters_element(GLAY_Counters * counters, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    bool list_item, GLAY_Error * error);
void glay__counters_close(GLAY_Counters * counters);

/** The element about to be given to glay__counters_element() has style containment (CSS Containment 2, 3.4): until it
    closes, its counter-increment and counter-set and its descendants' act on counters of its own, while a counter() or
    counters() still reads the counters outside it ("not itself scoped"). */
GLAY_Result glay__counters_contain(GLAY_Counters * counters, GLAY_Error * error);
/** The element about to be given to glay__counters_element() is a footnote (CSS Generated Content for Paged Media 3, 2.2): `counter-increment` of
    its style that does not name `footnote` has `footnote 1` too, and with `start` that counter is `*start` before it. */
void glay__counters_footnote(GLAY_Counters * counters, const int64_t * start);
/** The element about to be is the root of a document in pages, which has the `footnote` counter of all its footnotes: it is 0 there unless
    the element's own `counter-reset` names it. */
void glay__counters_footnotes(GLAY_Counters * counters);
/** A pseudo-element of the element last opened, in tree order: its counter properties when they apply, then its content's
    text, recorded for its box. `*nonempty` says whether that text is anything (inline content). Refusals go to `g->refuse`. */
GLAY_Result glay__counters_pseudo(GLAY_Counters * counters, const GLAY_FlowProps * props, const GLAY_GenContent * g,
    bool * nonempty, GLAY_Error * error);
/** Whether a list item's ::marker generates a box (CSS Lists 3, 3.1 and 3.2). */
bool glay__marker_generates(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * marker,
    const GMARK_CSS_Computed_Style * originating);
/** The image symbols of a counter representation (`text->images`, at least one), whose text run `run` is: set its text
    and make its images and the text between them after it. */
typedef GLAY_Result (*GLAY_CounterImagesFn)(void * user, GLAY_Box * run, const GMARK_CSS_Counter_Text * text, GLAY_Error * error);
/** The end of the walk: every counter's values, and each recorded box's text (glay_box_text()); a text with images in it
    goes to `images`. */
GLAY_Result glay__counters_finish(GLAY_Counters * counters, GLAY_CounterImagesFn images, void * user, GLAY_Error * error);
/** Where the walk stands before content that it may go into again, for boxes that hold it with other styles. */
typedef struct GLAY_CounterMark GLAY_CounterMark;
GLAY_Result glay__counters_mark(const GLAY_Counters * counters, GLAY_CounterMark ** out, GLAY_Error * error);
/** The walk goes into that content again: the counters in scope and the quote depth are as they were at `mark`, and what is done to them is
    of this time alone; until glay__counters_back(), after which they stand as they did before. */
GLAY_Result glay__counters_again_from(GLAY_Counters * counters, GLAY_CounterMark * mark, GLAY_Error * error);
void glay__counters_back(GLAY_Counters * counters, GLAY_CounterMark * mark);
void glay__counters_mark_free(const GLAY_Allocator * allocator, GLAY_CounterMark * mark);

/** A point in the walk: what has happened so far, and nothing after it (glay__counters_at()). */
uint64_t glay__counters_now(const GLAY_Counters * counters);
/** A point of its own, for an element that does nothing to the counters. */
uint64_t glay__counters_tick(GLAY_Counters * counters);
/** Append the text of `g->list` to `out`, with the counter values of now, every counter's being known (glay__counters_seed()). */
GLAY_Result glay__counters_text(GLAY_Counters * counters, const GLAY_FlowProps * props, const GLAY_GenContent * g, GMARK_CSS_Counter_Text * out,
    GLAY_Error * error);
/** A counter and a value; anything but ::GLAY_OK ends what calls it. */
typedef GLAY_Result (*GLAY_CounterValueFn)(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error);
/** After glay__counters_finish(): the counters of a name in scope at point `at` of the walk, the outermost first or only the
    innermost, with their values there. `name` NULL: those of every name (with `innermost_only` false). */
GLAY_Result glay__counters_at(const GLAY_Counters * counters, uint64_t at, const char * name, size_t length, bool innermost_only,
    GLAY_CounterValueFn fn, void * user, GLAY_Error * error);
/** The counters a counter property's computed value names. */
GLAY_Result glay__counters_named(const GMARK_CSS_Value * value, GLAY_CounterValueFn fn, void * user, GLAY_Error * error);

/* The counters of a page and of its margin boxes (page_counters.c), in an instance of their own. */
/** glay__counters_reset(), for counters that nothing but glay__counters_seed() makes `pages` one of: no property changes it. */
void glay__counters_begin(GLAY_Counters * counters, const GLAY_StyledTree * tree, struct GLAY_LangTable * langs);
/** Whether anything has read `pages` since then. */
bool glay__counters_pages_read(const GLAY_Counters * counters);
/** Before anything else: a counter there is, inside the ones seeded so far. */
GLAY_Result glay__counters_seed(GLAY_Counters * counters, const char * name, size_t length, int64_t value, GLAY_Error * error);
/** The counter properties of a page context: `page` is "incremented by 1 on every page of the document, unless the
    'counter-increment' property in the page context explicitly specifies a different increment" (CSS Paged Media 3). */
GLAY_Result glay__counters_page(GLAY_Counters * counters, const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Error * error);
/** The values now: of every counter seeded, or of the innermost of each name. */
GLAY_Result glay__counters_values(const GLAY_Counters * counters, bool seeds, GLAY_CounterValueFn fn, void * user, GLAY_Error * error);
/** How many boxes wait for their text: the first of the next pseudo-element's is this one. */
size_t glay__counters_target_count(const GLAY_Counters * counters);
/** Set now the text of the boxes from target `from` on (those of the pseudo-elements generated since
    glay__counters_target_count() said `from`), as the end of the walk would, for a ::first-letter that waits for it (CSS
    Pseudo 4, 3.2): with the counter values as of now, which are their values. `*known` false, and nothing set, when one
    is a reversed counter's whose starting value is computed from operations still to come (CSS Lists 3, 4.4.2): the
    generation is then to be done again with the values this one computes (glay__counters_again()). */
GLAY_Result glay__counters_settle(GLAY_Counters * counters, size_t from, GLAY_CounterImagesFn images, void * user, bool * known,
    GLAY_Error * error);
/** After glay__counters_finish(): whether text settled during the walk lacked a value, and the generation is to be done
    again, the next glay__counters_reset() keeping every counter's starting value from this one. */
bool glay__counters_again(const GLAY_Counters * counters);

/* ---- absolutely and fixed positioned boxes (absolute.c; CSS Positioned Layout 3) ---- */

/** An out-of-flow box on its way to its containing block, held by a box it passes through. */
typedef struct GLAY_Oof {
  const GLAY_Box * box;
  /** Its static-position rectangle, in the holder's flow, from the border box of the holder fragment's child `child`, or
      from the holder's own. */
  GLAY_LogicalRect rect;
  GMARK_CSS_Flow static_flow; ///< The writing mode of the box the rectangle is in, which aligns in it.
  size_t child;               ///< SIZE_MAX: `rect` is from the holder's own border box.
  size_t after;               ///< For one from the holder's own: the holder fragment's children before it.
  /** Set by the holder that solves it, where its containing block is an inline box in it: that box's rectangle, in the
      holder, and its writing mode (CSS Positioned Layout 3, 2.1). */
  bool inline_cb;
  const GLAY_Box * cb_box;    ///< That inline box.
  GLAY_LogicalRect cb;
  GMARK_CSS_Flow cb_flow;
  /** Where breaks divide the holder: how far that inline box is moved by relative positioning, which is after them. `cb` and `rect`, and so the
      places of the breaks, are without it, and each piece is moved by it. */
  GLAY_LogicalOffset cb_moved;
  const GLAY_Box * sticky;    ///< The sticky inline box its containing block is or is in, which it moves with; NULL none.
  bool suppressed;            ///< Its containing block is a line clamp suppresses: what it lays out is suppressed too.
  bool done;                  ///< Laid out or refused here: it goes no further.
  /** In a containing block that breaks (positioned_break.c): it has begun in an earlier fragment, and goes on from `from`, the holder's
      token's, or where that is NULL is not divided and reaches past the break. */
  bool begun;
  const GLAY_BreakToken * from;
  bool cb_open;               ///< More of the inline box that is its containing block may be in a later fragment,
  bool settled;               ///< It begins in this one, by what a later fragment or an earlier layout has found.
  bool cb_set;                ///< or all of it is known, and `cb` is its rectangle.
  uint8_t every;              ///< Of one that is fixed to every page: GLAY_EVERY_*.
  /** A flex container's child: how its alignment properties put it on its static position, per physical axis (x, y), in
      place of its `justify-self` and `align-self` (CSS Flexbox 1, 4.1): 0 none, else GLAY_STATIC_*. */
  uint8_t flex_static[2];
  GLAY_Unit static_part[2]; ///< With GLAY_STATIC_PARTED: from where to where of the rectangle the fragment it was found in has.
  GLAY_Unit static_consumed; ///< And the block size that fragment's box has before it.
  bool of_legend;            ///< It is in the holder's rendered legend, which is in no part of the fieldset's content box: its containing block
  GLAY_Unit legend_room;     ///< begins at the fieldset's own border, so much above that of the content's (GLAY_OofSolve::cb).
  struct GLAY_Ahead * ahead; ///< It begins before its containing block does, and is on its way to the fragmented flow, or there. A reference.
} GLAY_Oof;

/** One of the boxes from the containing block of such a box to the fragmented flow: `rect` where it is shown in the holder (its place and size in the
    block axis say nothing), and `down` how far relative positioning moves it in the block axis, with those it is in. */
typedef struct GLAY_AheadLevel {
  const GLAY_Box * box;
  GLAY_LogicalRect rect;
  GLAY_Unit down;
} GLAY_AheadLevel;

/** GLAY_Oof::ahead. Each holder makes one of its own from the last. */
typedef struct GLAY_Ahead {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * cb_box;
  GLAY_LogicalRect cb;       ///< The whole containing block, in the holder, before relative positioning moves it in the block axis;
  GLAY_LogicalOffset moved;  ///< and how far that is, and in the inline axis how far it moves an inline box that is the containing block.
  GMARK_CSS_Flow cb_flow;
  size_t count;
  GLAY_AheadLevel * levels;  ///< In the same block. The first is the box that has the containing block in it, or is it.
} GLAY_Ahead;

/** Whether the static position of `box`, a child of a grid container of the style `grid` and the writing mode `flow`, is at the start of its content box
    in the block axis. */
bool glay__static_at_start(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * grid, const GMARK_CSS_Flow * flow);
/** One of entry `e`, whose containing block is `cb` where it is not an inline box. */
GLAY_Result glay__ahead_begin(const GLAY_Allocator * a, const GLAY_Oof * e, const GLAY_Box * box, const GLAY_LogicalRect * cb, const GMARK_CSS_Flow * flow,
    GLAY_Ahead ** out, GLAY_Error * error);
/** `*ahead` as the parent of `f` has it, whose flow is `flow`, from the corner of `f`. */
GLAY_Result glay__ahead_into(const GLAY_Allocator * a, const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Ahead ** ahead, bool * clamped, GLAY_Error * error);
/** `*ahead` from the corner of the holder, where what it is from is at `at`, `shift` of that by relative positioning; and in `box`, where it is not
    NULL, the holder, of `size`. */
GLAY_Result glay__ahead_from(const GLAY_Allocator * a, GLAY_LogicalOffset at, GLAY_Unit shift, const GLAY_Box * box, GLAY_LogicalSize size, GLAY_Ahead ** ahead,
    bool * clamped, GLAY_Error * error);
bool glay__ahead_equal(const GLAY_Ahead * a, const GLAY_Ahead * b);
/** Release what glay__oof_outputs() made. */
void glay__oof_outputs_free(const GLAY_Allocator * a, GLAY_OutOfFlow * made, size_t count);

/** The page before has told of it, or an earlier layout of the pages; or neither. */
enum { GLAY_EVERY_FOUND, GLAY_EVERY_HELD, GLAY_EVERY_TOLD };

enum { GLAY_STATIC_NONE, GLAY_STATIC_LOW, GLAY_STATIC_HIGH, GLAY_STATIC_CENTER };
/** Or'ed in: a `safe` alignment, which is `start` where the box overflows the static-position rectangle. */
enum { GLAY_STATIC_SAFE = 4 };
/** Or'ed in, in the container's block axis: a break divides the container, and the rectangle is all of it; and its block size is not
    known in this fragment. */
enum { GLAY_STATIC_PARTED = 8, GLAY_STATIC_SIDE = 3 };
/** Or'ed in, in grid lanes that are reversed. In the content box's rectangle whatever contains the box (`fill-reverse`); and at the
    far side where its alignment says nothing (`track-reverse`). */
enum { GLAY_STATIC_CONTENT = 32, GLAY_STATIC_FROM_END = 64 };

typedef struct GLAY_OofList {
  GLAY_Oof * items;
  size_t count, cap;
} GLAY_OofList;

/** An entry's static-position rectangle, from the holder's border box; `builder` makes the holder's fragment. */
GLAY_Result glay__oof_static_rect(const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * out, bool * clamped,
    GLAY_Error * error);
GLAY_Result glay__oof_add(const GLAY_Allocator * a, GLAY_OofList * list, const GLAY_Oof * entry, GLAY_Error * error);
void glay__oof_free(const GLAY_Allocator * a, GLAY_OofList * list);
/** The physical rectangle `r` in a box `width` by `height` (physical), as a logical one of `flow`. */
GLAY_LogicalRect glay__logical_in(const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, const GLAY_PhysicalRect * r,
    bool * clamped);

/** Takes the out-of-flow boxes a child's layout propagated into `list`, their static positions in the holder's flow
    `flow` and from the child's border box; `child` is the index the child has, or is about to have, among the holder
    fragment's. */
GLAY_Result glay__oof_take(const GLAY_Allocator * a, GLAY_OofList * list, const GLAY_LayoutResult * res,
    const GMARK_CSS_Flow * flow, size_t child, bool * clamped, GLAY_Error * error);

/** The entries not done here, as the holder's layout propagates them, from its border box: `*out`, of `*count` entries,
    is NULL where there are none, and is the caller's to free with `a`. */
GLAY_Result glay__oof_outputs(const GLAY_Allocator * a, const GLAY_OofList * list, const GLAY_FragmentBuilder * builder,
    GLAY_OutOfFlow ** out, size_t * count, bool * clamped, GLAY_Error * error);

/** What a box contains (CSS Positioned Layout 3, 2.1): whether it is the containing block of its absolutely positioned
    descendants, and of its fixed positioned ones, by `position` or by a property of its own (a transform, a
    perspective, `preserve-3d`, a filter, layout or paint containment, `will-change`). `inline_box` says it is a
    non-replaced inline box, which those that apply to transformable elements alone do not. */
void glay__oof_contains(const GLAY_FlowProps * props, const GLAY_Box * box, bool inline_box, bool * absolute, bool * fixed);

/** Whether `box` is a row, or a row group that is not the header or the footer, that contains by `position: relative` alone and makes no layer of its own.
    Where breaks may divide its table, the table's wrapper places what such a one contains, as what an inline box contains. */
bool glay__table_part_contains(const GLAY_FlowProps * props, const GLAY_Box * box);

typedef GLAY_Result (*GLAY_OofRefuseFn)(void * user, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error);
typedef void (*GLAY_OofAbsorbFn)(void * user, const GLAY_Dependencies * deps);
typedef GLAY_Result (*GLAY_OofTookFn)(void * user, const GLAY_Oof * entry, const GLAY_LayoutResult * res, GLAY_Error * error);
/** What the content of `box` wraps around with its border box at `rect` in the holder: a reference, or NULL. */
typedef GLAY_Result (*GLAY_OofWrapFn)(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error);

/** What becomes of an out-of-flow box in the fragment of its containing block that is being laid out. */
typedef enum GLAY_OofFate {
  GLAY_OOF_HERE,  ///< It is placed as it is laid out.
  GLAY_OOF_ASKED, ///< It is asked for again, in the fragmentainer.
  GLAY_OOF_LATER, ///< It is in none of this fragment, and kept for a later one.
  GLAY_OOF_AHEAD  ///< It begins in a fragmentainer before the containing block's first: the fragmented flow places it.
} GLAY_OofFate;
/** Of entry `e`, laid out to `res` in the space `space`, in no fragmentainer or, with `parted`, in one. `rect` is its border box in the
    holder, which this may move; `reads` says that its place or size depends on how high the whole containing block is. */
typedef GLAY_Result (*GLAY_OofPartFn)(void * user, GLAY_ModeStep * step, const GLAY_Oof * e, const GLAY_LogicalRect * static_rect, const GLAY_LayoutResult * res,
    bool parted, bool reads, GLAY_ConstraintSpace * space, GLAY_LogicalRect * rect, GLAY_OofFate * fate, GLAY_Error * error);

/** A containing block's out-of-flow boxes being laid out. The containing block fills the first part once. */
typedef struct GLAY_OofSolve {
  const GLAY_FlowProps * props;
  GMARK_CSS_Flow flow;     ///< The containing block's writing mode, which is the holder fragment's.
  GLAY_LogicalSize holder; ///< The holder fragment's size.
  GLAY_LogicalRect cb;     ///< The containing block's rectangle, in the holder.
  const GLAY_LogicalSize * fixed_size; ///< Of the initial containing block, its fixed boxes' containing block's size where that is another; else NULL.
  GLAY_Edges round;        ///< Of a fieldset, what its padding box has round `cb` besides the room of its legend (GLAY_Oof::legend_room).
  const GLAY_Scrollport * scrollport;
  const GLAY_Environment * environment;
  bool absolute, fixed;    ///< Which boxes it is the containing block of.
  bool scrolls;            ///< What passes the containing block's end sides can be scrolled to.
  const struct GLAY_Grid * grid; ///< The holder is this grid container, whose lines placement properties name; or NULL.
  GLAY_LogicalOffset grid_origin; ///< Its content box's origin, in the holder; in the block axis what `grid_rows` are from.
  const struct GLAY_GapSpan * grid_rows; ///< Where its rows are, of a grid that breaks; NULL: where the grid has them.
  bool viewport;           ///< It is the initial containing block, whose fixed boxes are fixed to the viewport.
  void * user;
  GLAY_OofRefuseFn refuse;
  GLAY_OofAbsorbFn absorb;
  GLAY_OofTookFn took;     ///< A child's whole layout, the holder fragment's last child, for its refusals.
  GLAY_Result (*escaped)(void * user, GLAY_Error * error); ///< Boxes that escape a child were added to the list; NULL: nothing is to be done.
  GLAY_OofWrapFn wrap;     ///< NULL where nothing is wrapped around.
  void (*turn)(struct GLAY_OofSolve * s, const GLAY_Oof * e); ///< `e` is next: `cb` and `part` are to be its. NULL where they are the same for all.
  GLAY_OofPartFn part;     ///< NULL where the holder is in no fragmentainer. In one, `cb` is the whole containing block.
  GLAY_WrapContext * told; ///< What the box at `next` was laid out around, and how often it was told something new.
  GLAY_LineGrid lines;     ///< The line grid in the holder, from its border box; not `active` where none is known.
  struct GLAY_InlineEnv * lines_env; ///< With them, what glay__line_grid_again() counts in.
  const GLAY_Box * lines_box; ///< The box whose grid that is for what is in it: the holder, or NULL for the initial containing block.
  GLAY_LineTold line;      ///< And what it was told of `lines`.
  uint32_t tellings;
  GLAY_LogicalRect kept;   ///< One of the places it had, glay__round_kept(),
  bool once;               ///< and it had it again, so that none settles: it is told once more, of the place it has when it is told nothing.
  bool * clamped;
  /* What the solver keeps between asks. */
  size_t next;
  uint8_t asked;           ///< 0 none, 1 a measure, 2 a layout, 3 one in the fragmentainer.
  GLAY_LogicalRect part_rect; ///< Of the box asked for in the fragmentainer: where it goes,
  GLAY_Unit part_size[2], part_at[2], part_margins[2][2]; ///< and what it is in none.
  bool part_fits;
  bool sized;
  GLAY_Intrinsic sizes;
  GLAY_Unit automatic;     ///< With `sizes`, a table's GLAY_TableIntrinsic::automatic.
  GLAY_Unit captions;      ///< And how wide its captions need it (GLAY_ConstraintSpace::table_captions).
  GLAY_TableEdges edges;   ///< And its GLAY_TableIntrinsic::edges.
  GLAY_ConstraintSpace space;
  /** In the viewport's step, the containing block's boxes a fixed or absolute box's offset path names, all the initial
      containing block; NULL in a box's step, whose containing block places them (place_motion()). */
  struct GLAY_MotionFrame * motion;
  /* Anchor positioning (anchor.c). */
  const GLAY_Allocator * allocator;
  const GLAY_Box * holder_box;       ///< The box whose fragment the boxes are laid into: the box tree's root in the viewport's step.
  const GLAY_StyledTree * tree;      ///< The implicit anchor elements and the tree scopes.
  const GLAY_Mode * inline_mode;     ///< An inline box's, which is a containing block of fewer properties.
  struct GLAY_AnchorIndex * anchors; ///< Where the boxes are; NULL until a box refers to one. glay__anchor_free() frees it, and `uses`.
  /** In a containing block that breaks, where the boxes of its earlier fragments are, and those an earlier layout found; `down` leads from
      the whole of it to this one. Either may be NULL. */
  const struct GLAY_AnchorsBefore * before[2];
  GLAY_Unit down;
  size_t ordered;                    ///< The entries of the list already in the order they are laid out.
  struct GLAY_AnchorUses * uses;     ///< The anchors of the box being placed, with room for `use_capacity`.
  size_t use_capacity;
  GLAY_LogicalRect extent; ///< With `has_extent`, the scrollable containing block, in the holder (css-position-4).
  bool has_extent;
  /* Position options (fallback.c), for the box at `next`. */
  size_t begun;            ///< `next` + 1 once its options are read.
  uint8_t trying;          ///< GLAY_TRY_*.
  size_t * order;          ///< The options still to try, `order_count` of them, from `order_at`.
  size_t order_count, order_at, order_capacity;
  size_t computed;         ///< The entry its computed style has applied (the recorded one); SIZE_MAX none.
  size_t current;          ///< The entry of the styles it keeps where none fits.
  size_t applied;          ///< The entry its style has now.
  size_t options;          ///< How many entries of `position-try-fallbacks` are considered; 0: it has none.
  size_t max_options;      ///< GLAY_Limits::max_position_options.
  uint64_t max_layouts;    ///< GLAY_Limits::max_position_layouts.
} GLAY_OofSolve;

#define GLAY_TRY_NONE 0    ///< One set of styles: nothing to choose.
#define GLAY_TRY_CURRENT 1 ///< The current styles, the others if they overflow.
#define GLAY_TRY_OPTION 2  ///< An option of `order`.
#define GLAY_TRY_KEPT 3    ///< None fits: the current styles again.

/* ---- position options (fallback.c; CSS Anchor Positioning 1, "Applying Position Fallback") ---- */

/** Ready the choice for entry `e` of the list: read its options and give its box the first styles to try. */
GLAY_Result glay__fallback_begin(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder,
    GLAY_Error * error);
/** The styles the box has do not do: give it the next to try. `*again` false: there is none, and they are the ones. */
GLAY_Result glay__fallback_next(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, bool * again,
    GLAY_Error * error);
/** Keep what the box's placing came to. */
void glay__fallback_commit(GLAY_OofSolve * s, const GLAY_Oof * e, bool fits, bool lost_anchor);
/** The size of the inset-modified containing block entry `e`'s box has with its styles, `auto` insets as 0, per
    physical axis (absolute.c). */
GLAY_Result glay__oof_imcb(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, GLAY_Unit size[2],
    GLAY_Error * error);

/* ---- position-area (area.c; CSS Anchor Positioning 1) ---- */

/** The tracks of the position-area grid a `position-area` selects, per physical axis (0 is x): the first and the last,
    of the three counted from the left and from the top. */
typedef struct {
  uint8_t first[2], last[2];
} GLAY_PositionArea;

/** Whether `style`'s `position-area` (property `id`) is other than `none`, and the tracks it selects, its flow-relative
    keywords read in `cb_flow`, the containing block's writing mode, or `own`, the box's. */
bool glay__position_area(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GMARK_CSS_Flow * cb_flow,
    const GMARK_CSS_Flow * own, GLAY_PositionArea * out);

/** The tracks the `position-area` value `v` selects; false where it is none. */
bool glay__position_area_value(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * own,
    GLAY_PositionArea * out);

/** The tracks the `<position-area-query>` of `n` words selects (CSS Anchor Positioning 2, "anchored"), and in `wild`
    the axes that `any` leaves open; false where the words are no such query. */
bool glay__position_area_query(const char * const * word, const size_t * length, size_t n, const GMARK_CSS_Flow * cb_flow,
    const GMARK_CSS_Flow * own, GLAY_PositionArea * out, bool wild[2]);

/** What of a box's applied position option an anchored() query reads. */
typedef struct GLAY_AnchoredOption {
  bool applied;          /**< An entry of `position-try-fallbacks` is applied. */
  const char * name;     /**< Its `@position-try` rule, an interned string; NULL: none. */
  uint8_t tactic[3];     /**< Its try tactics in order, */
  uint8_t tactics;       /**< and how many. */
  bool area;             /**< It is a `position-area`, */
  GLAY_PositionArea tracks; /**< which selects these. */
  GMARK_CSS_Flow cb_flow, own; /**< The containing block's writing mode and the box's. */
} GLAY_AnchoredOption;

/** Whether the anchored() query value `value` matches `a`. */
bool glay__anchored_matches(const GLAY_AnchoredOption * a, const char * value, size_t length);

/** The entry of the computed `position-try-fallbacks` value `list` applied, into `a`; `*name` its `@position-try`
    rule's name, not yet interned (`a->name` is left NULL). */
void glay__anchored_entry(const GMARK_CSS_Value * list, size_t option, GLAY_AnchoredOption * a, GMARK_CSS_String * name);

/** Whether the start side of `flow` on physical axis `a` is the left or the top one. */
bool glay__start_is_low(const GMARK_CSS_Flow * flow, int a);

/* ---- anchor positioning (anchor.c; CSS Anchor Positioning 1) ---- */

/** The properties of a box's sizes: width, height, and their minimums and maximums. */
#define GLAY_ANCHOR_SIZES 6

/** What one `anchor-size()` of a `calc-size()` calculation came to. A calculation asks for its functions in the same
    order every time it is resolved, so an answer is found by its place in that order and no name is kept. */
typedef struct {
  GMARK_CSS_Property_Id property;
  size_t level;  ///< The calc-size(), 0 for the outermost.
  bool resolved; ///< False: the function takes its fallback.
  double px;     ///< Unscaled.
} GLAY_AnchorAnswer;

/** The answers as they are gathered. */
typedef struct {
  GLAY_AnchorAnswer * items;
  size_t count, capacity;
} GLAY_AnchorAnswers;

/** What a box's containing block resolved of the anchor functions in its sizes and margins, which its layout reads in
    their place (glay__box_set_anchored()). */
typedef struct GLAY_Anchored {
  struct {
    GMARK_CSS_Property_Id property; ///< 0: unused.
    uint8_t state;                  ///< GLAY_ANCHORED_*.
    GMARK_CSS_Value value;          ///< For ::GLAY_ANCHORED_PX: the length, unscaled.
  } items[GLAY_ANCHOR_SIZES + 4];
  size_t answer_count; ///< The calculations' answers, which follow this in memory (glay__anchored_answer()).
} GLAY_Anchored;

/** Answer `i` of those that follow `anchored`, each property's in the order asked. */
static inline GLAY_AnchorAnswer glay__anchored_answer(const GLAY_Anchored * anchored, size_t i) {
  GLAY_AnchorAnswer answer;
  memcpy(&answer, (const unsigned char *)anchored + sizeof *anchored + i * sizeof answer, sizeof answer);
  return answer;
}

#define GLAY_ANCHORED_PX 1   ///< The property's value is `value`.
#define GLAY_ANCHORED_AUTO 2 ///< Invalid at computed-value time: `auto` (a margin: 0).
#define GLAY_ANCHORED_NONE 3 ///< Invalid at computed-value time: `none`.

/** Which value of a box a function is in: the physical axis (0 is x) of its property, and the side of an inset property,
    or -1 for a size or a margin. */
typedef struct {
  int axis;
  int side;
} GLAY_AnchorSlot;

/** What a box's anchor functions are resolved against. */
typedef struct {
  GLAY_OofSolve * solve;
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  const GLAY_Box * standard; ///< The default anchor element, NULL for none.
  const GLAY_Fragment * standard_scroller; ///< Its nearest scroll container under the holder, NULL for none,
  bool standard_fixed;                     ///< and whether it is fixed to the viewport.
  double cb[4];              ///< The containing block, in the holder, in px: left, top, right, bottom.
  double zoom;
  bool lost;                 ///< A function referred to the default anchor box, and there is none.
} GLAY_AnchorQuery;

/** Whether `v` has an anchor() or anchor-size() anywhere in it. */
bool glay__value_anchored(const GMARK_CSS_Value * v);
/** Whether an inset, margin or size of `style` does. */
bool glay__style_anchored(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** The size properties: width, height, min-width, min-height, max-width, max-height. */
void glay__anchor_sizes(const GLAY_FlowProps * props, GMARK_CSS_Property_Id out[GLAY_ANCHOR_SIZES]);
/** Put the entries of `list` not yet laid out in an order in which every box one may anchor to comes before it. */
GLAY_Result glay__anchor_order(GLAY_OofSolve * s, GLAY_OofList * list, GLAY_Error * error);
/** Ready `q` for out-of-flow box `box`, whose containing block is `cb` in the holder, `builder` holding what is placed. */
GLAY_Result glay__anchor_begin(GLAY_OofSolve * s, const GLAY_FragmentBuilder * builder, const GLAY_Box * box,
    const GLAY_PhysicalRect * cb, GLAY_AnchorQuery * q, GLAY_Error * error);
/** Resolve `calc`, the calc-size() `level` levels down in `property`'s value, far enough to answer its `anchor-size()`
    functions, adding each to `into`. `*valid` is false where one has no anchor and no fallback, which makes the
    declaration invalid at computed-value time (CSS Anchor Positioning 1). */
GLAY_Result glay__anchor_calc(GLAY_AnchorQuery * q, GMARK_CSS_Property_Id property, const GMARK_CSS_Value * calc,
    size_t level, GLAY_AnchorSlot slot, GLAY_AnchorAnswers * into, bool * valid, GLAY_Error * error);
/** The used length of `v`, a value of `property` with anchor functions, its percentages of `basis`; `*valid` false where
    a function neither resolves nor has a fallback. */
GLAY_Result glay__anchor_length(GLAY_AnchorQuery * q, GMARK_CSS_Property_Id property, const GMARK_CSS_Value * v,
    GLAY_AnchorSlot slot, GLAY_Unit basis, GLAY_Unit * out, bool * valid, GLAY_Error * error);
/** Move `q`'s containing block to `cb`. */
void glay__anchor_containing(GLAY_AnchorQuery * q, const GLAY_PhysicalRect * cb);
/** Whether `style` places its box by its default anchor element with no anchor function: a `position-area`, or a
    self-alignment of `anchor-center`. */
bool glay__style_anchor_placed(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Whether the self-alignment property `id` of `style` is `anchor-center`. */
bool glay__anchor_centered(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id);
/** The default anchor box's rectangle (the rectangle bounding its fragments, where it is fragmented), in the holder, as
    its remembered scroll offset has it; `*found` false where `q` has no default anchor. */
GLAY_Result glay__anchor_default_rect(GLAY_AnchorQuery * q, GLAY_PhysicalRect * out, bool * found, GLAY_Error * error);
/** Whether `style` may give a box a default anchor element. */
bool glay__anchor_defaulted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Keep on the box the anchors its placing referred to (glay__box_set_anchor_uses()). */
GLAY_Result glay__anchor_end(GLAY_AnchorQuery * q, GLAY_Error * error);
/** Whether where the out-of-flow `box` is may be measured from an anchor, and whether that is so of any in its tree. */
bool glay__anchored(const GLAY_FlowProps * props, const GLAY_Box * box);
bool glay__anchors_used(const GLAY_FlowProps * props, const GLAY_Box * box);
/** Whether `box` or one inside it has an anchor name. */
bool glay__anchor_names_in(const GLAY_FlowProps * props, const GLAY_Box * box);
/** Where the boxes are that the fragments of a containing block so far hold, in the whole of it: a list that its tokens share. */
typedef struct GLAY_AnchorsBefore GLAY_AnchorsBefore;
GLAY_AnchorsBefore * glay__anchors_ref(GLAY_AnchorsBefore * before);
void glay__anchors_unref(GLAY_AnchorsBefore * before);
bool glay__anchors_equal(const GLAY_AnchorsBefore * a, const GLAY_AnchorsBefore * b);
/** Make `*out` the list with those of the fragment that `builder` makes, `holder` large in `flow`, a reference; `down` leads from the whole
    containing block to it. */
GLAY_Result glay__anchors_note(const GLAY_Allocator * a, const GMARK_CSS_Flow * flow, GLAY_LogicalSize holder, GLAY_Unit down,
    const GLAY_FragmentBuilder * builder, GLAY_AnchorsBefore * before, GLAY_AnchorsBefore ** out, GLAY_Error * error);
void glay__anchor_free(GLAY_OofSolve * s);
/** After a layout of the fragments under `root`: how far each anchor of each anchor-positioned box has scrolled, now.
    Where the offset the view source remembers, or else that one, is not what the box was placed with, `*changed`, and
    with `apply` the box is given it for the next layout. With `report`, the offsets used are listed. */
typedef struct GLAY_AnchorScrolls {
  GLAY_RememberedScroll * items;
  size_t count, capacity;
} GLAY_AnchorScrolls;
/** Whether the computed `position-visibility` of `style` has keyword `word`; with no declaration it is
    `anchor-visible`. */
bool glay__position_visibility_has(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const char * word);
/* Before a layout: forget, box by box, what an earlier one worked out on the way (the offsets the caller no longer
   keeps, the default scroll shifts), so that the layout starts from what the caller gives, as a layout from nothing
   does. */
GLAY_Result glay__anchor_restart(const GLAY_ViewSource * view, const GLAY_Box * root, GLAY_Error * error);
GLAY_Result glay__anchor_reconcile(const GLAY_Allocator * allocator, const GLAY_FlowProps * props,
    const GLAY_ViewSource * view, const GLAY_Fragment * root, bool apply, bool * changed, GLAY_AnchorScrolls * report,
    uint64_t max_restarts, GLAY_Error * error);
typedef struct GLAY_AnchorIndex GLAY_AnchorIndex;

/** glay__read_margins() of a box's own margins: what anchor positioning resolved of them, where it did. */
GLAY_Result glay__box_read_margins(const GLAY_FlowProps * props, const GLAY_Box * box,
    const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * is, GLAY_Margin * ie,
    GLAY_Margin * bs, GLAY_Margin * be, bool * clamped, GLAY_Error * error);

/** `out` = `a` x `b`, 4x4 matrices column by column. */
void glay__matrix_multiply(double out[16], const double a[16], const double b[16]);
/** `matrix`, of the space of a box at (x, y), in the space it is in: T(x, y) matrix T(-x, -y). */
void glay__matrix_about(double out[16], const double matrix[16], double x, double y);

/** glay__read_size() of a box's own size: what anchor positioning resolved of it, where it did. */
GLAY_Result glay__box_read_size(const GLAY_Box * box, const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property,
    GLAY_SizeValue * out, GLAY_Error * error);

/** Lays the entries of `list` the containing block contains into `builder`. `*waiting`: a child was asked for; call again
    with its answer. */
GLAY_Result glay__oof_run(GLAY_OofSolve * s, GLAY_ModeStep * step, GLAY_FragmentBuilder * builder, GLAY_OofList * list,
    bool * waiting, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_FLOW_INTERNAL_H
