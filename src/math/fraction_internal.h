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
 * The arithmetic of `mfrac`: with a bar (MathML Core, "Fraction with nonzero line thickness") and without one ("Fraction
 * with zero line thickness", a stack). row_internal.h says what the coordinates are.
 */

#ifndef GHOTI_IO_GLAY_MATH_FRACTION_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_FRACTION_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "font_internal.h"
#include "row_internal.h"

/** A fraction's math content box and what is in it. */
typedef struct GLAY_MathFraction {
  GLAY_MathBox box;
  GLAY_MathPlace numerator;
  GLAY_MathPlace denominator;
  /**
   * The fraction bar, across the math content box; a thickness of 0 is no bar. In a content box of another inline size the
   * math content box is centered (glay__math_centered()) and the bar is the content box's whole width instead.
   */
  GLAY_MathBar bar;
} GLAY_MathFraction;

/**
 * The fraction line thickness for the `linethickness` attribute, whose percentages its caller has resolved against
 * `glay__math_fraction_thickness(c, not given)`, the default. "A negative value is interpreted as 0", the default of a
 * damaged font included.
 */
GLAY_Unit glay__math_fraction_thickness(const GLAY_MathConstants * c, GLAY_MathLength linethickness);

/**
 * Lay out a fraction. `display`: its `math-style` is `normal`. `thickness` as above; 0 lays out a stack.
 *
 * Where a thickness is an odd number of units, its half above the math axis is the smaller, so that the gaps are to the
 * bar's own edges.
 */
void glay__math_fraction(const GLAY_MathConstants * c, bool display, GLAY_Unit thickness, const GLAY_MathBox * numerator,
    const GLAY_MathBox * denominator, GLAY_MathFraction * out, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_FRACTION_INTERNAL_H
