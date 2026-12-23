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
 * Formulas as their files share them (design.md section 20): what box generation makes of MathML's elements (gen_math.c)
 * and the modes that lay the boxes out, over the arithmetic of src/math/, which sees no box. What a box is in its formula
 * is kept on the box (GLAY_BoxMath, box_math.h).
 */

#ifndef GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H
#define GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "../core/box_math.h"
#include "../math/font_internal.h"
#include "../math/row_internal.h"
#include "../math/stretch_internal.h"
#include "flow_internal.h"

#include <ghoti.io/layout/math.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The modes of the boxes of a formula. A layout context holds one of these. They are block modes (`GLAY_BlockModeData::math`):
 * a math box's size, edges, overflow, containment, transforms and out-of-flow boxes are any block container's, and only
 * what is in its content box is laid out here. Which element it is is on the box (glay__box_math()), not in the mode.
 */
typedef struct GLAY_MathModes {
  GLAY_BlockModeData block_data, line_data, root_data, anonymous_data;
  GLAY_Mode block;     ///< A block-level box, and every box whose parent is a math box.
  GLAY_Mode line;      ///< An atomic inline: `inline math` in a line. Inline layout has a copy (`GLAY_InlineEnv::atomic_math_mode`).
  GLAY_Mode root;      ///< The root element.
  GLAY_Mode anonymous; ///< An anonymous `mrow` box (glay__gen_math_anonymous_row()): its style is its parent's, whose box properties are not its own.
} GLAY_MathModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__math_modes_init(GLAY_MathModes * modes, const GLAY_BlockModeData * base);

/* ---- how an element places its children ---- */

/** An in-flow child of a math box, in the order of the tree. */
typedef struct GLAY_MathKid {
  const GLAY_Box * box;
  /** Of its margin box. In a measure only the inline size, its min-content or max-content contribution, is set, and the
      rest are 0: no size of MathML Core's as browsers have it takes an italic correction. */
  GLAY_MathBox metrics;
  GLAY_Unit over, under; ///< What an operator beside it is stretched over, above and below the baseline: its ink without its margins.
  /** It is an embellished operator, and these are its properties: its core operator's, with the form of its own place. */
  bool embellished;
  GLAY_MathOperatorProperties op; ///< Meant only where `embellished`.
  const GLAY_Fragment * fragment; ///< What it was laid out as; NULL in a measure.
  GLAY_MathPlace place; ///< What the arrange function sets: where its margin box goes in the math content box.
  size_t part;          ///< And in a stack, the innermost of its parts that holds the child; SIZE_MAX for none.
} GLAY_MathKid;

/** How the children of a math box are placed: by its element, unless it has not the children the element asks for. */
typedef enum GLAY_MathShape {
  GLAY_MATH_SHAPE_ROW = 0,    ///< As a row's.
  GLAY_MATH_SHAPE_OWN,        ///< In a way of the element's own, in which nothing is stretched to anything: a fraction, a radical.
  GLAY_MATH_SHAPE_SUB_SUP,    ///< A base with a subscript, a superscript or both beside it.
  GLAY_MATH_SHAPE_UNDER_OVER, ///< A base with one under it, over it or both.
  GLAY_MATH_SHAPE_MULTI       ///< A base with pairs of scripts after it and before it.
} GLAY_MathShape;

/** What a math box is being arranged for. */
typedef enum GLAY_MathPass {
  GLAY_MATH_PASS_MIN = 0, ///< Its min-content inline size.
  GLAY_MATH_PASS_MAX,     ///< Its max-content inline size.
  GLAY_MATH_PASS_LAYOUT   ///< Its layout: the children are laid out.
} GLAY_MathPass;

/** One arrangement of the content of a math box. */
typedef struct GLAY_MathArrangement {
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  const GLAY_FlowProps * props;
  struct GLAY_InlineEnv * inl;
  const GLAY_Allocator * allocator;
  struct GLAY_TextStore * store; ///< What a font read here points into, until the arrangement is done.
  GLAY_MathPass pass;
  GLAY_MathShape shape;
  GLAY_MathKid * kids;
  size_t count;
  GLAY_MathBox content; ///< What the function sets: the math content box. In a measure only what a kid's has.
  /** @name In the layout only: what is drawn, and what is as wide as the content box, needs them.
   *  @{ */
  GLAY_Unit available;            ///< The content box's inline size, which `content` is at the start of, whatever its own.
  GLAY_LogicalOffset origin;      ///< Where the content box starts in the border box.
  bool under_first;               ///< It starts at its line-under side (`vertical-lr`); glay__math_rect() has regard to it.
  GLAY_FragmentBuilder * builder; ///< The box's fragment, for glay__math_draw(); NULL while its size is found, when nothing is drawn.
  struct GLAY_MathStackParts ** parts; ///< Where a stack's go, with `builder`.
  /** @} */
  bool * clamped;
} GLAY_MathArrangement;

/**
 * The layout of an element (MathML Core, "Layout Algorithms"), of which the arithmetic is in src/math/: the metrics of the
 * children in, their places and the math content box out. One function answers for the two intrinsic sizes and for the
 * layout, so that they cannot differ. It draws nothing and asks nothing of a child: that is math.c's, around it.
 */
typedef GLAY_Result (*GLAY_MathArrange)(GLAY_MathArrangement * m, GLAY_Error * error);

/** @name The arrange functions, by element (math.c has the table)
 *  @{ */
GLAY_Result glay__math_arrange_row(GLAY_MathArrangement * m, GLAY_Error * error); ///< Also a schema's with the wrong number of children.
GLAY_Result glay__math_arrange_space(GLAY_MathArrangement * m, GLAY_Error * error);
GLAY_Result glay__math_arrange_fraction(GLAY_MathArrangement * m, GLAY_Error * error);
GLAY_Result glay__math_arrange_radical(GLAY_MathArrangement * m, GLAY_Error * error);
GLAY_Result glay__math_arrange_enclose(GLAY_MathArrangement * m, GLAY_Error * error);
GLAY_Result glay__math_arrange_scripts(GLAY_MathArrangement * m, GLAY_Error * error);
/** @} */

/* ---- elementary math (math_stack.c, math_stack_parts.c) ---- */

/** Whether `box` is laid out by the stack it is in: a row, a group of rows, what is in a row and is no cell of it. */
bool glay__math_part(const GLAY_Box * box);

/** The boxes `box` lays out, in the order of the tree: its children, and in place of a part what is in that. NULL: no more. */
const GLAY_Box * glay__math_kid_first(const GLAY_Box * box);
const GLAY_Box * glay__math_kid_next(const GLAY_Box * box, const GLAY_Box * kid);

/** A part of a stack. */
typedef struct GLAY_MathStackPart {
  const GLAY_Box * box;
  size_t parent;         ///< The part it is in; SIZE_MAX for the stack.
  size_t first_kid;      ///< The next child of the stack in the order of the tree, in it or after it.
  GLAY_LogicalRect rect; ///< Its fragment, in the border box of the stack.
  /** @name While the fragments are made (math_stack_parts.c)
   *  @{ */
  GLAY_FragmentBuilder * builder;
  GLAY_OofList oof;
  size_t first_item;
  /** @} */
} GLAY_MathStackPart;

/** The parts of a stack in the order of the tree, what is drawn in each, `items` of `item_part`, in no order but that of each, and
    the part each of its out-of-flow boxes is in, SIZE_MAX for none, in the order of the tree. */
typedef struct GLAY_MathStackParts {
  GLAY_MathStackPart * parts;
  size_t count;
  GLAY_MathItem * items;
  size_t * item_part;
  size_t item_count;
  size_t * oof_part;
  size_t oof_count;
  size_t next;  ///< The part to begin next.
  size_t in;    ///< The innermost that is begun; SIZE_MAX for none.
  size_t kid;   ///< The child to place next.
  bool begun;   ///< The fragments are being made: a box a part contains may be waited for.
} GLAY_MathStackParts;

void glay__math_stack_parts_free(const GLAY_Allocator * a, GLAY_MathStackParts * parts);
/** The sign of a long division, U+27CC as `division`, or `parenthesis` where that is higher and the first does not reach `target`, or is
    in no font: `*drawn` false where neither is (math_enclose.c). */
GLAY_Result glay__math_division_sign(const GLAY_MathConstruction * division, const GLAY_MathConstruction * parenthesis, GLAY_Unit target,
    bool * drawn, GLAY_MathStretched * out, bool * clamped, GLAY_Error * error);
GLAY_Result glay__math_arrange_stack(GLAY_MathArrangement * m, GLAY_Error * error);

/* ---- several lines (math_lines.c) ---- */

struct GLAY_MathLines;

/** Whether `box` is what is broken into lines: a formula or the row of an `mtd`, where the caller asks for it. */
bool glay__math_breaks(const struct GLAY_InlineEnv * inl, const GLAY_Box * box);
/** The leaf `leaf` of the formula, a box that is never broken. */
const GLAY_Box * glay__math_lines_leaf(const struct GLAY_MathLines * ls, size_t leaf);
void glay__math_lines_free(const GLAY_Allocator * a, struct GLAY_MathLines * ls);

/** The first available font of `style`, which there must be, as text in the style is set in it: `font-size-adjust`, its axes and all.
    What it points to besides the face is in `store`, as is what is allocated through it. */
GLAY_Result glay__math_font_of(struct GLAY_InlineEnv * inl, const GMARK_CSS_Computed_Style * style, struct GLAY_TextStore * store,
    GLAY_MathFont * font, bool * clamped, GLAY_Error * error);

/**
 * What the font of the box gives a formula: `font`, and with `constants` (NULL: not asked) its layout constants. The font is
 * the first of `font-family`; that there is one box generation has seen to.
 */
GLAY_Result glay__math_read_font(GLAY_MathArrangement * m, GLAY_MathFont * font, GLAY_MathConstants * constants, GLAY_Error * error);

/** The attribute `name` of the box's element as a length; not given where it is absent, invalid or a percentage and `basis`
    is NULL. */
GLAY_Result glay__math_read_length(GLAY_MathArrangement * m, const char * name, const GLAY_Unit * basis, GLAY_MathLength * out,
    GLAY_Error * error);

/**
 * The baseline of an `mtable`, from the block-start edge of its box, which is `block_size` tall: "The center of the table is
 * aligned with the math axis" (MathML Core, "Table or Matrix"), that of the table's own font (math_table.c).
 */
GLAY_Result glay__math_table_baseline(struct GLAY_InlineEnv * inl, const GLAY_Allocator * a, const GMARK_CSS_Computed_Style * style,
    GLAY_Unit block_size, const GMARK_CSS_Flow * flow, GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/**
 * How far from the start of a cell `room` wide the row of an `mtd` is, which is `content` wide: "content centered in the
 * cell" by the `text-align` of the user-agent style sheet, and where an author's value says otherwise (math_table.c). A row
 * that is wider starts at the start.
 */
GLAY_Unit glay__math_cell_offset(const struct GLAY_InlineEnv * inl, const GMARK_CSS_Computed_Style * style, bool rtl, GLAY_Unit room,
    GLAY_Unit content, bool * clamped);

/** Whether `box` is the anonymous row in an `mtd` that is a cell. */
bool glay__math_cell_row(const GLAY_Box * box);

/**
 * What an `mtd` whose `text-align` is a string has to the two sides of its column's alignment axis: its row, `content` wide, "as
 * if the alignment character had been inserted at the end of its contents" (CSS Text 4, "Character-based Alignment in a Table
 * Column"; math_table.c). Not aligned with a keyword, or with nothing in the row.
 */
GLAY_Result glay__math_cell_sides(struct GLAY_InlineEnv * inl, const GLAY_Box * cell, const GMARK_CSS_Flow * flow, GLAY_Unit content,
    GLAY_CharacterSides * out, bool * clamped, GLAY_Error * error);

/** glay__math_cell_offset() of such a row, `axis` from the line-right edge of its cell's content box. */
GLAY_Result glay__math_cell_on_axis(struct GLAY_InlineEnv * inl, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Unit axis, GLAY_Unit room, GLAY_Unit content, GLAY_Unit * out, bool * clamped, GLAY_Error * error);

/** The rectangle of something at `inline_offset` whose line-over edge is `rise` above the baseline, in the border box:
    `m->content` is set. */
GLAY_LogicalRect glay__math_rect(const GLAY_MathArrangement * m, GLAY_Unit inline_offset, GLAY_Unit rise, GLAY_Unit inline_size,
    GLAY_Unit block_size);
/** Give the box's fragment `count` graphical items (none: nothing), a copy, in the order they are drawn. Once a layout. */
GLAY_Result glay__math_draw(GLAY_MathArrangement * m, const GLAY_MathItem * items, size_t count, GLAY_Error * error);

/** What the font of the box can do with the sign `c` along the block axis: zeroed where it has none. `rtl`: the mirrored form
    (math_radical.c). glay__math_construction_free() frees it, after a failure too. */
GLAY_Result glay__math_sign_read(GLAY_MathArrangement * m, const GLAY_MathFont * font, uint32_t c, bool rtl, GLAY_MathConstruction * out,
    GLAY_Error * error);

/** The shape of a scripted element with these children (math_scripts.c). */
GLAY_MathShape glay__math_scripts_shape(const GLAY_FlowProps * props, const struct GLAY_InlineEnv * inl, const GLAY_Box * box,
    const GLAY_MathKid * kids, size_t count);

/** Whether the content of `box` is laid out by an arrange function. Not a token's, which is text or a block container's. */
bool glay__math_arranged(const GLAY_Box * box);

/* ---- operators (math_operator.c) ---- */

/** The properties of `box`, an embellished operator (its record has a core operator). */
GLAY_Result glay__math_operator_read(const GLAY_FlowProps * props, struct GLAY_InlineEnv * inl, const GLAY_Box * box,
    GLAY_MathOperatorProperties * out, bool * clamped, GLAY_Error * error);

/**
 * What a font can do with a glyph along an axis, and its layout constants, kept while the context lives in a table of fixed
 * size. The answer is good until the next call.
 */
typedef struct GLAY_MathKept {
  GLAY_MathFont font; ///< The font asked of, its location a copy.
  GLAY_MathConstruction construction;
  GLAY_Unit axis_height;                 ///< The font's.
  GLAY_Unit display_operator_min_height; ///< The same.
} GLAY_MathKept;
/** `font`, `glyph`, `c` and `axis` are glay__math_construction_read()'s. */
GLAY_Result glay__math_construction_keep(struct GLAY_InlineEnv * inl, const GLAY_MathFont * font, uint32_t glyph, uint32_t c,
    GLAY_MathAxis axis, const GLAY_MathKept ** out, bool * clamped, GLAY_Error * error);
/** The one character that is all the text of the `mo` `core`; 0 where it has none or more. */
uint32_t glay__math_operator_character(const GLAY_FlowProps * props, struct GLAY_InlineEnv * inl, const GLAY_Box * core, bool * clamped);
/** Free what the calls above keep. */
void glay__math_constructions_free(struct GLAY_InlineEnv * inl);

/* ---- tokens (math_token.c) ---- */

/** Whether `box` holds the text of a token, which is on one line however wide it is: a token, or an anonymous block box
    in one. */
bool glay__math_text_owner(const GLAY_Box * box);

/** The glyph that is all the text of the token `f` is of, or the one form of an operator that is drawn in place of its text, and the
    font it is set in. `*down`: how far its baseline is below the token's, as an operator is drawn with its center on that of its
    target. `*found` false: a box of another kind, or more text than that. */
GLAY_Result glay__math_glyph_of(const GLAY_Fragment * f, const GLAY_Allocator * a, bool * found, GLAY_MathFont * font, uint32_t * glyph,
    GLAY_Unit * down, bool * clamped, GLAY_Error * error);

/** What an element of the MathML namespace is laid out as. An unknown one is a row, as are `math` and the grouping
    elements (MathML Core, "Unknown elements"). */
GLAY_MathElement glay__math_element(const char * name);

/** Whether the style's `math-style` is `compact`; `normal` is what a formula set by itself has. */
bool glay__math_style_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Whether its `math-shift` is `compact`: superscripts are raised less. */
bool glay__math_shift_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H
