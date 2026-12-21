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
 * The arithmetic of `msqrt` and `mroot` (MathML Core, "Radicals <msqrt>, <mroot>"). row_internal.h says what the
 * coordinates are.
 *
 *     target = glay__math_radical_target(&constants, display, &base, &clamped);
 *     ... glay__math_stretch() the glyph of U+221A to it, along the block axis ...
 *     glay__math_square_root(&constants, display, &base, &surd, &root, &clamped);
 *     if (mroot) glay__math_root(&constants, &root, &index, &root, &clamped);
 *
 * A radical without its glyph, the font having none, is laid out with a zeroed ::GLAY_MathStretched: the bar is left.
 */

#ifndef GHOTI_IO_GLAY_MATH_RADICAL_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_RADICAL_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "font_internal.h"
#include "row_internal.h"
#include "stretch_internal.h"

/** A radical's math content box and what is in it. */
typedef struct GLAY_MathRadical {
  GLAY_MathBox box;
  GLAY_MathPlace base;
  GLAY_MathPlace index; ///< Zeroed for a square root.
  GLAY_MathPlace surd;  ///< The baseline of the stretched glyph, whose inline size is its width.
  GLAY_MathBar overbar;
} GLAY_MathRadical;

/** "The radical target size": the rule's thickness, the radical gap and the ink height of the base. */
GLAY_Unit glay__math_radical_target(const GLAY_MathConstants * c, bool display, const GLAY_MathBox * base, bool * clamped);

/**
 * Lay out a square root. `display`: its `math-style` is `normal`. `surd` is the radical glyph stretched to the target size;
 * only its width, ascent and descent are read.
 *
 * Its minimum content size is the preferred inline size of the radical glyph plus the base's, and is not asked here.
 */
void glay__math_square_root(const GLAY_MathConstants * c, bool display, const GLAY_MathBox * base, const GLAY_MathStretched * surd,
    GLAY_MathRadical * out, bool * clamped);

/**
 * The inline size of a root: that of its index and of `root`, the text's box B, with the kerns between. One formula for the
 * minimum, the maximum and the used size, each made of the same size of the two boxes.
 */
GLAY_Unit glay__math_root_inline_size(const GLAY_MathConstants * c, GLAY_Unit index, GLAY_Unit root, bool * clamped);

/** Put an index before `root`, a square root laid out as above. `out` may be `root`. */
void glay__math_root(const GLAY_MathConstants * c, const GLAY_MathRadical * root, const GLAY_MathBox * index,
    GLAY_MathRadical * out, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_RADICAL_INTERNAL_H
