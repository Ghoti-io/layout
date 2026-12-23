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
 * What is around the stack of a long division (MathML 4, "Long Division <mlongdiv>"): the divisor, the result where it is no row of
 * the stack, and the rules and signs between them, for the ten values of `longdivstyle`. The text names the notations and shows
 * a picture of each; the distances are in design.md, section 20.
 *
 * An `x` is from the line-left edge of the whole, whatever the direction: "left" and "right" are the page's. A `y` is from the
 * line-over edge of the stack, down, and what is beside a row higher than the stack is at a negative one. Nothing here knows
 * of a box, allocates or fails.
 */

#ifndef GHOTI_IO_GLAY_MATH_LONGDIV_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_LONGDIV_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "stack_internal.h"

/** The styles, in the order of the text's descriptions. */
typedef enum GLAY_MathDivisionStyle {
  GLAY_MATH_DIVISION_LEFT_TOP = 0,
  GLAY_MATH_DIVISION_STACKED_RIGHT_RIGHT,
  GLAY_MATH_DIVISION_MEDIUM_STACKED_RIGHT_RIGHT,
  GLAY_MATH_DIVISION_SHORT_STACKED_RIGHT_RIGHT,
  GLAY_MATH_DIVISION_RIGHT_TOP,
  GLAY_MATH_DIVISION_LEFT_SLASH_RIGHT,       ///< `left/\right`
  GLAY_MATH_DIVISION_LEFT_PARENTHESIS_RIGHT, ///< `left)(right`
  GLAY_MATH_DIVISION_COLON_RIGHT_RIGHT,      ///< `:right=right`
  GLAY_MATH_DIVISION_STACKED_LEFT_LEFT,
  GLAY_MATH_DIVISION_STACKED_LEFT_LINE_TOP
} GLAY_MathDivisionStyle;

/** The style a `longdivstyle` names, ASCII case-insensitive: `lefttop` for one that is not known. */
GLAY_MathDivisionStyle glay__math_division_style(const char * value, size_t length);
/** Whether its result is a row of the stack, over the dividend, with a rule between them. */
bool glay__math_division_over(GLAY_MathDivisionStyle style);
/** The characters drawn at the left of the dividend, or of what is right of it, and the next; 0 for none. The first of
    ::GLAY_MATH_DIVISION_LEFT_TOP is as high as the dividend. */
void glay__math_division_signs(GLAY_MathDivisionStyle style, uint32_t out[2]);

/** Something with a baseline: a sign, or a box. */
typedef struct GLAY_MathDivisionPiece {
  GLAY_Unit width, over, under;
  GLAY_Unit before, after; ///< The space beside a sign.
  GLAY_Unit x, y;          ///< Set: its line-left edge and its baseline.
} GLAY_MathDivisionPiece;

typedef struct GLAY_MathDivisionBar {
  GLAY_Unit x, y, width, height;
  bool upright;
} GLAY_MathDivisionBar;

/** The most rules there are: over the stack, beside the divisor and under it. */
#define GLAY_MATH_DIVISION_BARS 3

typedef struct GLAY_MathDivision {
  GLAY_MathDivisionStyle style;
  GLAY_Unit width, height;          ///< Of the stack.
  GLAY_Unit rule;                   ///< The line-over edge of the rule over the dividend, for a style with one.
  GLAY_Unit top, baseline, bottom;  ///< Of the dividend.
  GLAY_Unit thickness;              ///< Of the rules.
  GLAY_Unit pad;                    ///< Beside an upright one.
  GLAY_Unit gap_over, gap_under;    ///< Over and under the one below the divisor.
  GLAY_MathDivisionPiece divisor, result, signs[2]; ///< `result` is read where it is no row.
  /** @name Set by glay__math_division_place()
   *  @{ */
  GLAY_Unit x;                      ///< Of the stack.
  GLAY_Unit whole;                  ///< The width of all.
  GLAY_Unit from, to;               ///< Its line-over and line-under edges, no nearer than the stack's.
  GLAY_MathDivisionBar bars[GLAY_MATH_DIVISION_BARS];
  size_t bar_count;
  /** @} */
} GLAY_MathDivision;

void glay__math_division_place(GLAY_MathDivision * d, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_LONGDIV_INTERNAL_H
