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
 * What a math box is to the arithmetic of the others, and the arithmetic of the boxes that hold their children on one
 * baseline: the row (MathML Core, "Layout of <mrow>"), `mspace` and `mpadded`.
 *
 * No function of this header, of fraction_internal.h or of radical_internal.h knows of a box tree, a style or a fragment,
 * allocates, or fails. Metrics and constants go in; the math content box, the places of the children and the bars come out.
 *
 * Coordinates. Everything is relative to the writing mode, as the text has it: an inline offset is from the parent's
 * inline-start edge, so nothing here asks for the direction (glay__math_from_left() does), and a rise is a distance from
 * the parent's alphabetic baseline towards the line-over edge, negative below it (glay__math_block_offset() turns it into
 * a block offset). A child is its margin box: its metrics, and the place it is given, are of that.
 *
 * Range. Every result is exact, or the largest length there is with `clamped` set: a sum is saturated once and not at each
 * of its terms, except along a row, which is saturated after each step because a row has no greatest length.
 */

#ifndef GHOTI_IO_GLAY_MATH_ROW_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_ROW_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/unit.h>

#include <stdbool.h>

/**
 * The metrics of a box ("Box Model"). Ascents are positive above the alphabetic baseline and descents positive below it;
 * either may be negative.
 *
 * To ask for a minimum or a maximum content size, give the children theirs as `inline_size` and read the result's: each
 * function here whose text says "calculated like the min-content inline size" gives all three so.
 */
typedef struct GLAY_MathBox {
  GLAY_Unit inline_size;
  GLAY_Unit ascent;            ///< Line-ascent.
  GLAY_Unit descent;           ///< Line-descent.
  GLAY_Unit ink_ascent;        ///< Ink line-ascent: the line-ascent for a box that does not say another.
  GLAY_Unit ink_descent;       ///< Ink line-descent, the same.
  GLAY_Unit italic_correction; ///< 0 for a box that has none, which is the text's fallback.
} GLAY_MathBox;

/** Where a child is put. */
typedef struct GLAY_MathPlace {
  GLAY_Unit inline_offset; ///< Of its margin box.
  GLAY_Unit rise;          ///< Of its alphabetic baseline above the parent's.
} GLAY_MathPlace;

/** A bar: a filled rectangle. */
typedef struct GLAY_MathBar {
  GLAY_Unit inline_offset;
  GLAY_Unit inline_size;
  GLAY_Unit rise;      ///< Of its line-over edge above the parent's alphabetic baseline.
  GLAY_Unit thickness; ///< Its block size, never negative.
} GLAY_MathBar;

/** A length an attribute or a property may give: absent, invalid, `auto`, or a percentage where the text ignores one. */
typedef struct GLAY_MathLength {
  bool given;
  GLAY_Unit value; ///< Read only when given.
} GLAY_MathLength;

/* ---- from the text's coordinates to a parent's edges ---- */

/** "The line-left offset ... is the inline size of the box - (line-left offset + inline size of the child box)" if `rtl`. */
GLAY_Unit glay__math_from_left(GLAY_Unit parent_inline_size, GLAY_Unit inline_offset, GLAY_Unit inline_size, bool rtl,
    bool * clamped);

/**
 * The block offset, in `parent`, of something at `rise` that reaches `ascent` above and `descent` below that. A bar has an
 * ascent of 0 and its thickness as descent. `line_under_first`: the block-start edge is the line-under one, as in
 * `vertical-lr`.
 */
GLAY_Unit glay__math_block_offset(const GLAY_MathBox * parent, GLAY_Unit rise, GLAY_Unit ascent, GLAY_Unit descent,
    bool line_under_first, bool * clamped);

/**
 * The inline offset that puts the middle of `inner` at the middle of `outer`: half their difference, toward zero. Negative
 * when `inner` is the larger. Also how a fraction's math content box lies in a content box of another size.
 */
GLAY_Unit glay__math_centered(GLAY_Unit outer, GLAY_Unit inner, bool * clamped);

/** How far ink reaches past the baseline on one side, as a box has it: out to a whole device px. */
GLAY_Unit glay__math_ink_px(GLAY_Unit reach, bool * clamped);

/* ---- <mrow> ---- */

/** One in-flow child of a row. */
typedef struct GLAY_MathRowChild {
  GLAY_MathBox box;
  bool embellished; ///< It is an embellished operator: never slanted, and spaced by the two below.
  GLAY_Unit lspace; ///< Its core operator's, read only when embellished.
  GLAY_Unit rspace;
} GLAY_MathRowChild;

/**
 * A row being filled, one child at a time and in order, so that its caller needs no list of them:
 *
 *     glay__math_row_init(&row, add_space);
 *     for each in-flow child: glay__math_row_add(&row, &child, &place, &clamped);
 *     glay__math_row_finish(&row, &box, &clamped);
 *
 * The same loop with the children's minimum or maximum content sizes gives the row's, in `box.inline_size`.
 */
typedef struct GLAY_MathRow {
  bool add_space;
  bool any;                          ///< A child has been added.
  GLAY_Unit offset;                  ///< The text's inline-offset.
  GLAY_Unit previous;                ///< The text's previous-italic-correction.
  GLAY_Unit ascent, descent;         ///< The greatest so far.
  GLAY_Unit ink_ascent, ink_descent; ///< The same.
} GLAY_MathRow;

/** Begin a row. `add_space`: "the box corresponds to a `math` element or is not an embellished operator". */
void glay__math_row_init(GLAY_MathRow * row, bool add_space);

/** Put the next child after the others. `place` may be NULL. */
void glay__math_row_add(GLAY_MathRow * row, const GLAY_MathRowChild * child, GLAY_MathPlace * place, bool * clamped);

/** The row's math content box. A row with no child is empty: every metric is 0. */
void glay__math_row_finish(const GLAY_MathRow * row, GLAY_MathBox * out, bool * clamped);

/* ---- <mspace> ---- */

/**
 * `width` and `height` are the resolved properties of those names, to which the attributes are hints (`auto`: 0, there
 * being no content), and `height_attribute` is the `height` attribute itself, resolved: the text's requested line-ascent.
 */
void glay__math_space(GLAY_Unit width, GLAY_Unit height, GLAY_MathLength height_attribute, GLAY_MathBox * out, bool * clamped);

/* ---- <mpadded> ---- */

/** What an `mpadded` asks for ("Inner box and requested parameters"): the `width` property, and four attributes. */
typedef struct GLAY_MathPadding {
  GLAY_MathLength width; ///< Not given: `auto`.
  GLAY_MathLength height;
  GLAY_MathLength depth;
  GLAY_MathLength lspace;
  GLAY_MathLength voffset;
} GLAY_MathPadding;

/** The box around `inner`, the mpadded inner box, and where that is put in it. */
void glay__math_padded(const GLAY_MathBox * inner, const GLAY_MathPadding * asked, GLAY_MathBox * out, GLAY_MathPlace * place);

#endif // GHOTI_IO_GLAY_MATH_ROW_INTERNAL_H
