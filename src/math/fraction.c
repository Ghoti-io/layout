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
 * Fractions and stacks (fraction_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "fraction_internal.h"

#include <stdint.h>
#include <string.h>

/* A length for sums of a few of them, which are exact in 64 bits. */
static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static int64_t larger(int64_t a, int64_t b) {
  return a > b ? a : b;
}

/* How far a numerator is raised and a denominator lowered. */
typedef struct Shifts {
  int64_t up, down;
} Shifts;

static Shifts bar_shifts(const GLAY_MathConstants * c, bool display, int64_t over, int64_t under, const GLAY_MathBox * numerator,
    const GLAY_MathBox * denominator) {
  const int64_t axis = raw(c->axis_height);
  Shifts s;
  /* "The AxisHeight + half the fraction line thickness + FractionNumeratorGapMin ... + the ink line-descent of the
     numerator's margin box." */
  s.up = larger(raw(display ? c->fraction_numerator_display_style_shift_up : c->fraction_numerator_shift_up),
      axis + over + raw(display ? c->fraction_num_display_style_gap_min : c->fraction_numerator_gap_min) +
          raw(numerator->ink_descent));
  /* "Half the fraction line thickness + FractionDenominatorGapMin ... + the ink line-ascent of the denominator's margin box
     - the AxisHeight." */
  s.down = larger(raw(display ? c->fraction_denominator_display_style_shift_down : c->fraction_denominator_shift_down),
      under + raw(display ? c->fraction_denom_display_style_gap_min : c->fraction_denominator_gap_min) +
          raw(denominator->ink_ascent) - axis);
  return s;
}

static Shifts stack_shifts(const GLAY_MathConstants * c, bool display, const GLAY_MathBox * numerator,
    const GLAY_MathBox * denominator) {
  int64_t gap, delta;
  Shifts s;
  s.up = raw(display ? c->stack_top_display_style_shift_up : c->stack_top_shift_up);
  s.down = raw(display ? c->stack_bottom_display_style_shift_down : c->stack_bottom_shift_down);
  gap = (s.down - raw(denominator->ink_ascent)) + (s.up - raw(numerator->ink_descent));
  delta = raw(display ? c->stack_display_style_gap_min : c->stack_gap_min) - gap;
  if (delta > 0) {
    /* "increased by delta/2 and delta - delta/2" */
    s.up += delta / 2;
    s.down += delta - delta / 2;
  }
  return s;
}

GLAY_Unit glay__math_fraction_thickness(const GLAY_MathConstants * c, GLAY_MathLength linethickness) {
  return glay_unit_max_of(linethickness.given ? linethickness.value : c->fraction_rule_thickness, glay_unit_zero());
}

void glay__math_fraction(const GLAY_MathConstants * c, bool display, GLAY_Unit thickness, const GLAY_MathBox * numerator,
    const GLAY_MathBox * denominator, GLAY_MathFraction * out, bool * clamped) {
  const int64_t axis = raw(c->axis_height), line = larger(raw(thickness), 0);
  const int64_t over = line / 2, under = line - over;
  const Shifts s = line ? bar_shifts(c, display, over, under, numerator, denominator)
                        : stack_shifts(c, display, numerator, denominator);
  int64_t ascent = larger(s.up + raw(numerator->ascent), -s.down + raw(denominator->ascent));
  int64_t descent = larger(larger(-s.up + raw(numerator->descent), s.down + raw(denominator->descent)), 0);
  const GLAY_Unit size = glay_unit_max_of(numerator->inline_size, denominator->inline_size);
  memset(out, 0, sizeof *out);
  if (line) {
    /* "AxisHeight plus half the fraction line thickness", and "-AxisHeight plus half" of it. */
    ascent = larger(ascent, axis + over);
    descent = larger(descent, -axis + under);
    out->bar.inline_size = size;
    out->bar.rise = glay_unit_from_raw(axis + over, clamped);
    out->bar.thickness = glay_unit_from_raw(line, clamped);
  }
  out->box.inline_size = size;
  out->box.ascent = out->box.ink_ascent = glay_unit_from_raw(ascent, clamped);
  out->box.descent = out->box.ink_descent = glay_unit_from_raw(descent, clamped);
  out->numerator.inline_offset = glay__math_centered(size, numerator->inline_size, clamped);
  out->numerator.rise = glay_unit_from_raw(s.up, clamped);
  out->denominator.inline_offset = glay__math_centered(size, denominator->inline_size, clamped);
  out->denominator.rise = glay_unit_from_raw(-s.down, clamped);
}
