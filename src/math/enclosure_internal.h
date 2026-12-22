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
 * What `menclose` draws around its contents (MathML 4, "Enclose Expression Inside Notation"): the notations its attribute
 * names, and where the strokes of each are.
 *
 * The text leaves the distances and the strokes to the renderer, and gives the paddings that "seem to work well". So every
 * number that is not in the text is here and in design.md, section 20.
 *
 * Coordinates are of the contents: `x` from their line-left edge, whatever the direction, and a rise from their
 * alphabetic baseline towards the line-over side. Nothing here knows of a box, allocates or fails.
 */

#ifndef GHOTI_IO_GLAY_MATH_ENCLOSURE_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_ENCLOSURE_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "row_internal.h"

#include <stddef.h>
#include <stdint.h>

/** A set of notations. `box`, `actuarial` and `madruwb` are the sides they are made of. */
typedef uint32_t GLAY_MathNotations;
#define GLAY_MATH_NOTATION_LEFT ((GLAY_MathNotations)1 << 0)
#define GLAY_MATH_NOTATION_RIGHT ((GLAY_MathNotations)1 << 1)
#define GLAY_MATH_NOTATION_TOP ((GLAY_MathNotations)1 << 2)
#define GLAY_MATH_NOTATION_BOTTOM ((GLAY_MathNotations)1 << 3)
#define GLAY_MATH_NOTATION_ROUNDEDBOX ((GLAY_MathNotations)1 << 4)
#define GLAY_MATH_NOTATION_CIRCLE ((GLAY_MathNotations)1 << 5)
#define GLAY_MATH_NOTATION_PHASORANGLE ((GLAY_MathNotations)1 << 6)
#define GLAY_MATH_NOTATION_UPDIAGONALSTRIKE ((GLAY_MathNotations)1 << 7)
#define GLAY_MATH_NOTATION_DOWNDIAGONALSTRIKE ((GLAY_MathNotations)1 << 8)
#define GLAY_MATH_NOTATION_VERTICALSTRIKE ((GLAY_MathNotations)1 << 9)
#define GLAY_MATH_NOTATION_HORIZONTALSTRIKE ((GLAY_MathNotations)1 << 10)
/** The first of the twelve arrows, in the order of the text's list. */
#define GLAY_MATH_NOTATION_ARROWS_SHIFT 11
#define GLAY_MATH_ARROWS 12
/** The two that are drawn with a stretched glyph and the bar over the contents. */
#define GLAY_MATH_NOTATION_LONGDIV ((GLAY_MathNotations)1 << 23)
#define GLAY_MATH_NOTATION_RADICAL ((GLAY_MathNotations)1 << 24)

/**
 * The notations a `notation` attribute names: "separated by whitespace", "ASCII case-insensitive". A name twice is one, and
 * one that is not known is ignored, as "Conforming renderers may ignore any value they do not handle".
 */
GLAY_MathNotations glay__math_notations(const char * value, size_t length);

/** What the strokes are measured by. */
typedef struct GLAY_MathEnclosing {
  GLAY_Unit inline_size;      ///< Of the contents.
  GLAY_Unit ascent, descent;  ///< Of the contents, the ink with them.
  GLAY_Unit pad_inline;       ///< "0.4em in the horizontal direction"
  GLAY_Unit pad_block;        ///< "and .5ex in the vertical direction"
  GLAY_Unit thickness;        ///< Of a stroke. None is drawn, nor has it room, where this is not above 0.
  bool rtl;                   ///< Read by `phasorangle` alone.
} GLAY_MathEnclosing;

/** What a stroke is. */
typedef enum GLAY_MathStrokeKind {
  GLAY_MATH_STROKE_BAR = 0, ///< The rectangle, filled.
  GLAY_MATH_STROKE_LINE,    ///< A line of the thickness, from (`x`, `rise`) to (`x1`, `rise1`).
  GLAY_MATH_STROKE_ROUND    ///< A line of the thickness along the inside of the rectangle's edge, with corners of the radii.
} GLAY_MathStrokeKind;

typedef struct GLAY_MathStroke {
  GLAY_MathStrokeKind kind;
  bool upright;                        ///< A bar whose thickness is its inline size.
  GLAY_Unit x, rise;                   ///< The line-left end of the line-over edge; the start of a line.
  GLAY_Unit x1, rise1;                 ///< The end of a line.
  GLAY_Unit inline_size, block_size;   ///< Of the rectangle.
  GLAY_Unit radius_inline, radius_block;
} GLAY_MathStroke;

/** The most strokes there are: two bars, two round ones, the angle's two, four strikes, and twelve arrows with 16 heads of
    two strokes. A box is one round stroke in place of its four bars, which leaves the count of the sides at three. */
#define GLAY_MATH_MAX_STROKES (3 + 2 + 2 + 4 + GLAY_MATH_ARROWS + 2 * 16)

/** The room the notations take around the contents: never negative. */
typedef struct GLAY_MathRoom {
  GLAY_Unit left, right, over, under;
} GLAY_MathRoom;

/**
 * The strokes of `notations`, but for ::GLAY_MATH_NOTATION_LONGDIV and ::GLAY_MATH_NOTATION_RADICAL, and the least room that
 * holds each as if the others were not there. Returns how many strokes there are, at most ::GLAY_MATH_MAX_STROKES. A strike
 * and an arrow lie over the contents and take no room.
 *
 * `left` and `right` do not depend on the ascent and the descent, so that a measure, which does not know these, gives them too.
 */
size_t glay__math_enclosure(const GLAY_MathEnclosing * e, GLAY_MathNotations notations, GLAY_MathStroke * out, GLAY_MathRoom * room,
    bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_ENCLOSURE_INTERNAL_H
