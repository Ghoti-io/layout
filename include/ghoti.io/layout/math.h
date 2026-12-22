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
 * @file math.h
 *
 * What a math box draws besides its text (MathML Core's "extra graphical items"): the bar of a fraction, the sign and
 * the overbar of a root, a stretched or large operator, the strokes of an enclosure. A painter draws them after the box's
 * text and background, where the paint list has a ::GLAY_PAINT_MODE item for each. They are in the color of the
 * box's element. Lengths are in device px, as every length of a fragment.
 */

#ifndef GHOTI_IO_GLAY_MATH_H
#define GHOTI_IO_GLAY_MATH_H

#include <ghoti.io/font/face.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a graphical item is. */
typedef enum GLAY_MathItemKind {
  GLAY_MATH_ITEM_BAR = 1, ///< A bar: its rectangle, filled.
  /**
   * The glyphs of one operator or radical sign, drawn as text is: the character's own, a larger variant of it, or an
   * assembly of parts (glay_math_glyphs()). They stand for the text of the box where it has any.
   */
  GLAY_MATH_ITEM_GLYPHS,
  GLAY_MATH_ITEM_LINE, ///< A straight stroke `thickness` wide from `from` to `to`, its ends cut square there.
  /**
   * A stroke `thickness` wide along the inside of the rectangle's edge, whose corners are quarters of ellipses of
   * radii `radius` at the outside: a circle or an ellipse where those are half the rectangle.
   */
  GLAY_MATH_ITEM_ROUND
} GLAY_MathItemKind;

/** @brief One graphical item. Places and sizes are in the fragment's border box and flow. */
typedef struct GLAY_MathItem {
  GLAY_MathItemKind kind;
  /** What it covers: a bar itself, the glyphs' advances by their ink, the least rectangle that holds a line's stroke. */
  GLAY_LogicalRect rect;
  GLAY_Unit thickness;           ///< ::GLAY_MATH_ITEM_LINE and ::GLAY_MATH_ITEM_ROUND: greater than zero; 0 for the others.
  /** ::GLAY_MATH_ITEM_BAR: it runs across the line, so its thickness is its inline size; false: along it, and the thickness is its
      block size. A bar is drawn no thinner than a device pixel, for which its thickness has to be known from its length. */
  bool upright;
  GLAY_LogicalOffset from, to;   ///< ::GLAY_MATH_ITEM_LINE: the middle of its two ends.
  GLAY_LogicalSize radius;       ///< ::GLAY_MATH_ITEM_ROUND: never negative.
  /** ::GLAY_MATH_ITEM_GLYPHS: the face, NULL for the other kinds. It is the caller's (GLAY_FontSource::match), as a
      text run's is, and lives as long. */
  const GFNT_Face * face;
  const GFNT_Variation * variation; ///< NULL for the face's default. It lives as long as the fragment.
  double size_px;                ///< ::GLAY_MATH_ITEM_GLYPHS: the font size, the element's zoom and its `font-size-adjust` in it.
  GLAY_Unit ascent;              ///< ::GLAY_MATH_ITEM_GLYPHS: from the rectangle's line-over side to the baseline of the first glyph.
  const void * glyphs;           ///< ::GLAY_MATH_ITEM_GLYPHS: what glay_math_glyphs() reads.
} GLAY_MathItem;

/** @brief The graphical items of a math box, in the order they are drawn. Everything it points to is the fragment's. */
typedef struct GLAY_FragmentMath {
  const GLAY_MathItem * items;
  size_t count;
} GLAY_FragmentMath;

/** @brief The graphical items of `fragment`; NULL where it has none. Valid while the fragment is. */
GLAY_API const GLAY_FragmentMath * glay_fragment_math(const GLAY_Fragment * fragment);

/** @brief One glyph of an item, where it is drawn. */
typedef struct GLAY_MathPlacedGlyph {
  uint32_t glyph;
  double x, y; ///< Its origin, in physical px from the fragment's top left corner, `y` downwards.
} GLAY_MathPlacedGlyph;

/**
 * @brief A walk over the glyphs of an item. A part of an assembly that is repeated is kept once, so the glyphs are given
 * one after another and there is no array of them; there are at most GLAY_Limits::max_math_glyphs.
 */
typedef struct GLAY_MathGlyphs {
  const GLAY_MathItem * item;
  /** How every glyph is turned about its origin: 0 not at all, 1 a quarter turn clockwise (vertical text), 3 one
      counterclockwise (`sideways-lr`), as GLAY_TextRun::quarter_turns. */
  unsigned quarter_turns;
  size_t count;          ///< How many glyphs there are in all.
  double left, over;     ///< The walk's own: the line-left end of the baseline.
  size_t part;           ///< The walk's own.
  uint32_t done;         ///< The walk's own.
  uint32_t deeper;       ///< The walk's own.
  int64_t at;            ///< The walk's own.
} GLAY_MathGlyphs;

/**
 * @brief Begin a walk over the glyphs of item `index` of `fragment`.
 *
 * @return Whether the fragment has such an item and it is one of glyphs; false leaves `*out` zeroed.
 */
GLAY_API bool glay_math_glyphs(const GLAY_Fragment * fragment, size_t index, GLAY_MathGlyphs * out);
/** @brief The next glyph, from line-left to line-right or from the bottom up; false when there are no more. */
GLAY_API bool glay_math_glyphs_next(GLAY_MathGlyphs * glyphs, GLAY_MathPlacedGlyph * out);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_MATH_H
