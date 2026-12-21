// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io Layout.
//
// Ghoti.io Layout is free software: you can redistribute it and/or modify it
// under the terms of the GNU Lesser General Public License version 3 as
// published by the Free Software Foundation.
//
// Ghoti.io Layout is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
// License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

// Fractions and stacks (src/math/fraction.c), worked by hand in px from the sentences of MathML Core quoted beside them.
// The numerator is 40 wide, 12 above its baseline and 5 below, its ink 10 and 4; the denominator 20, 14 and 6, 11 and 3.

extern "C" {
#include "../../src/math/fraction_internal.h"
}

#include "../test_helpers.h"

#include <cstring>

namespace {

GLAY_Unit units(int64_t n) {
  return glay_unit_from_raw(n, nullptr);
}

int32_t raw(GLAY_Unit v) {
  return glay_unit_to_raw(v);
}

// Lengths compare in 1/64 px, which is what the names below are of.
#define EXPECT_PX(length, pixels) EXPECT_EQ(raw(length), px(pixels))

GLAY_MathBox box(double inline_size, double ascent, double descent, double ink_ascent, double ink_descent) {
  GLAY_MathBox b;
  b.inline_size = U(inline_size);
  b.ascent = U(ascent);
  b.descent = U(descent);
  b.ink_ascent = U(ink_ascent);
  b.ink_descent = U(ink_descent);
  b.italic_correction = U(0);
  return b;
}

// Every constant is 7,777 px, so that a formula that reads one it should not is seen to; a test sets those it may read.
GLAY_MathConstants poisoned() {
  GLAY_MathConstants c;
  GLAY_Unit all[sizeof c / sizeof(GLAY_Unit)];
  for (GLAY_Unit & v : all) {
    v = U(7777);
  }
  static_assert(sizeof all == sizeof c, "every member is a length or as large as one");
  std::memcpy(&c, all, sizeof c);
  return c;
}

// A formula's own constants are 0 until a test gives them a value: the others stay poisoned.
GLAY_MathConstants bar(bool display) {
  GLAY_MathConstants c = poisoned();
  c.axis_height = U(5);
  (display ? c.fraction_numerator_display_style_shift_up : c.fraction_numerator_shift_up) = U(0);
  (display ? c.fraction_num_display_style_gap_min : c.fraction_numerator_gap_min) = U(0);
  (display ? c.fraction_denominator_display_style_shift_down : c.fraction_denominator_shift_down) = U(0);
  (display ? c.fraction_denom_display_style_gap_min : c.fraction_denominator_gap_min) = U(0);
  return c;
}

GLAY_MathConstants stack(bool display) {
  GLAY_MathConstants c = poisoned();
  (display ? c.stack_top_display_style_shift_up : c.stack_top_shift_up) = U(10);
  (display ? c.stack_bottom_display_style_shift_down : c.stack_bottom_shift_down) = U(12);
  (display ? c.stack_display_style_gap_min : c.stack_gap_min) = U(0);
  return c;
}

GLAY_MathFraction lay(const GLAY_MathConstants & c, bool display, GLAY_Unit thickness, const GLAY_MathBox & numerator,
    const GLAY_MathBox & denominator, bool clamps = false) {
  GLAY_MathFraction f;
  bool clamped = false;
  glay__math_fraction(&c, display, thickness, &numerator, &denominator, &f, &clamped);
  EXPECT_EQ(clamped, clamps);
  return f;
}

GLAY_MathFraction lay(const GLAY_MathConstants & c, bool display, double thickness) {
  return lay(c, display, U(thickness), box(40, 12, 5, 10, 4), box(20, 14, 6, 11, 3));
}

} // namespace

TEST(MathFraction, TheInkIsKeptOffTheBar) {
  // With no least shift and no gap, NumeratorShift is "the AxisHeight + half the fraction line thickness + ... + the ink
  // line-descent of the numerator's margin box", 5 + 1 + 4 = 10, and DenominatorShift "half the fraction line thickness +
  // ... + the ink line-ascent of the denominator's margin box - the AxisHeight", 1 + 11 - 5 = 7.
  const GLAY_MathFraction f = lay(bar(false), false, 2);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -7);
  // Line-ascent: "Numerator Shift + the line-ascent of the numerator's margin box", 10 + 12. Line-descent: "Denominator
  // Shift + the line-descent of the denominator's margin box", 7 + 6.
  EXPECT_PX(f.box.ascent, 22);
  EXPECT_PX(f.box.descent, 13);
  EXPECT_PX(f.box.ink_ascent, 22);
  EXPECT_PX(f.box.ink_descent, 13);
  EXPECT_PX(f.box.italic_correction, 0);
  // "The inline size of the math content is the maximum between the inline size of the numerator's margin box and the inline
  // size of the denominator's margin box"; each is offset by "half the inline size of the math content - half the inline
  // size of" itself.
  EXPECT_PX(f.box.inline_size, 40);
  EXPECT_PX(f.numerator.inline_offset, 0);
  EXPECT_PX(f.denominator.inline_offset, 10);
  // "The center of the fraction bar is shifted away from the alphabetic baseline ... by a distance of AxisHeight".
  EXPECT_PX(f.bar.rise, 6);
  EXPECT_PX(f.bar.thickness, 2);
  EXPECT_PX(f.bar.inline_offset, 0);
  EXPECT_PX(f.bar.inline_size, 40);
}

TEST(MathFraction, AxisHeight) {
  // 20 + 1 + 4 = 25 up; 1 + 11 - 20 = -8 down, over a least shift of -50: the denominator is above the baseline too.
  GLAY_MathConstants c = bar(false);
  c.axis_height = U(20);
  c.fraction_denominator_shift_down = U(-50);
  const GLAY_MathFraction f = lay(c, false, 2);
  EXPECT_PX(f.numerator.rise, 25);
  EXPECT_PX(f.denominator.rise, 8);
  EXPECT_PX(f.bar.rise, 21);
  EXPECT_PX(f.box.ascent, 37);
  EXPECT_PX(f.box.descent, 0); // of -20, -2, -19 and the text's 0
}

TEST(MathFraction, FractionNumeratorShiftUp) {
  GLAY_MathConstants c = bar(false);
  c.fraction_numerator_shift_up = U(30);
  const GLAY_MathFraction f = lay(c, false, 2);
  EXPECT_PX(f.numerator.rise, 30);
  EXPECT_PX(f.denominator.rise, -7);
  EXPECT_PX(f.box.ascent, 42);
  EXPECT_PX(f.box.descent, 13);
}

TEST(MathFraction, FractionNumeratorDisplayStyleShiftUp) {
  GLAY_MathConstants c = bar(true);
  c.fraction_numerator_display_style_shift_up = U(31);
  const GLAY_MathFraction f = lay(c, true, 2);
  EXPECT_PX(f.numerator.rise, 31);
  EXPECT_PX(f.denominator.rise, -7);
}

TEST(MathFraction, FractionDenominatorShiftDown) {
  GLAY_MathConstants c = bar(false);
  c.fraction_denominator_shift_down = U(30);
  const GLAY_MathFraction f = lay(c, false, 2);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -30);
  EXPECT_PX(f.box.descent, 36);
}

TEST(MathFraction, FractionDenominatorDisplayStyleShiftDown) {
  GLAY_MathConstants c = bar(true);
  c.fraction_denominator_display_style_shift_down = U(31);
  const GLAY_MathFraction f = lay(c, true, 2);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -31);
}

TEST(MathFraction, FractionNumeratorGapMin) {
  GLAY_MathConstants c = bar(false);
  c.fraction_numerator_gap_min = U(3);
  const GLAY_MathFraction f = lay(c, false, 2);
  EXPECT_PX(f.numerator.rise, 13); // 5 + 1 + 3 + 4
  EXPECT_PX(f.denominator.rise, -7);
}

TEST(MathFraction, FractionNumDisplayStyleGapMin) {
  GLAY_MathConstants c = bar(true);
  c.fraction_num_display_style_gap_min = U(8);
  const GLAY_MathFraction f = lay(c, true, 2);
  EXPECT_PX(f.numerator.rise, 18); // 5 + 1 + 8 + 4
  EXPECT_PX(f.denominator.rise, -7);
}

TEST(MathFraction, FractionDenominatorGapMin) {
  GLAY_MathConstants c = bar(false);
  c.fraction_denominator_gap_min = U(3);
  const GLAY_MathFraction f = lay(c, false, 2);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -10); // 1 + 3 + 11 - 5
}

TEST(MathFraction, FractionDenomDisplayStyleGapMin) {
  GLAY_MathConstants c = bar(true);
  c.fraction_denom_display_style_gap_min = U(8);
  const GLAY_MathFraction f = lay(c, true, 2);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -15); // 1 + 8 + 11 - 5
}

TEST(MathFraction, FractionRuleThickness) {
  // "If the attribute is absent or has an invalid value, FractionRuleThickness is used as the default value ... A negative
  // value is interpreted as 0."
  GLAY_MathConstants c = poisoned();
  c.fraction_rule_thickness = U(3);
  EXPECT_PX(glay__math_fraction_thickness(&c, {false, U(9)}), 3);
  EXPECT_PX(glay__math_fraction_thickness(&c, {true, U(9)}), 9);
  EXPECT_PX(glay__math_fraction_thickness(&c, {true, U(0)}), 0);
  EXPECT_PX(glay__math_fraction_thickness(&c, {true, U(-1)}), 0);
  c.fraction_rule_thickness = U(-3); // a damaged font's
  EXPECT_PX(glay__math_fraction_thickness(&c, {false, U(9)}), 0);
}

TEST(MathFraction, AnOddThicknessIsDividedWithoutLoss) {
  // 3 units: 1 above the axis and 2 below it. Both gaps are 0, so the ink touches the bar on both sides: the numerator's
  // ends 5 px + 1 up, the denominator's begins 5 px - 2 up.
  const GLAY_MathFraction f = lay(bar(false), false, units(3), box(40, 12, 5, 10, 4), box(20, 14, 6, 11, 3));
  EXPECT_EQ(raw(f.bar.rise), px(5) + 1);
  EXPECT_EQ(raw(f.bar.thickness), 3);
  EXPECT_EQ(raw(f.numerator.rise) - px(4), raw(f.bar.rise));
  EXPECT_EQ(raw(f.denominator.rise) + px(11), raw(f.bar.rise) - raw(f.bar.thickness));
}

TEST(MathFraction, TheBarIsInsideTheBox) {
  // "AxisHeight plus half the fraction line thickness" bounds the ascent where the children do not, and "-AxisHeight plus
  // half" the descent, with an axis under the baseline.
  GLAY_MathConstants c = bar(false);
  const GLAY_MathBox low = box(10, -50, 0, 0, 0), high = box(10, -50, -50, -50, 0);
  GLAY_MathFraction f = lay(c, false, U(2), low, high);
  EXPECT_PX(f.box.ascent, 6);  // of 6 - 50, -50 and 5 + 1
  EXPECT_PX(f.box.descent, 0); // of -6, -50, -5 + 1 and 0
  c.axis_height = U(-5);
  f = lay(c, false, U(2), low, high);
  EXPECT_PX(f.box.ascent, -4);
  EXPECT_PX(f.box.descent, 6);
}

TEST(MathFraction, EitherChildMayBoundEitherEdge) {
  // "-Denominator Shift + the line-ascent of the denominator's margin box", -7 + 90, and "-Numerator Shift + the
  // line-descent of the numerator's margin box", -10 + 80: the line boxes, the ink being where it was.
  const GLAY_MathFraction f = lay(bar(false), false, U(2), box(20, 12, 80, 10, 4), box(40, 90, 6, 11, 3));
  EXPECT_PX(f.box.ascent, 83);
  EXPECT_PX(f.box.descent, 70);
  EXPECT_PX(f.box.inline_size, 40); // and here the denominator is the wider
  EXPECT_PX(f.numerator.inline_offset, 10);
  EXPECT_PX(f.denominator.inline_offset, 0);
}

TEST(MathFraction, RightToLeftTheOddUnitChangesSides) {
  // 41 units and 20: 10 on the inline-start side and 11 on the other. The bar has the whole width either way.
  GLAY_MathBox n = box(0, 12, 5, 10, 4), d = box(0, 14, 6, 11, 3);
  n.inline_size = units(41);
  d.inline_size = units(20);
  const GLAY_MathFraction f = lay(bar(false), false, U(2), n, d);
  EXPECT_EQ(raw(f.denominator.inline_offset), 10);
  EXPECT_EQ(raw(glay__math_from_left(f.box.inline_size, f.denominator.inline_offset, d.inline_size, true, nullptr)), 11);
  EXPECT_EQ(raw(glay__math_from_left(f.box.inline_size, f.bar.inline_offset, f.bar.inline_size, true, nullptr)), 0);
}

TEST(MathFraction, DamagedConstantsSaturate) {
  GLAY_MathConstants c = bar(false);
  c.fraction_numerator_shift_up = c.fraction_denominator_shift_down = glay_unit_max();
  const GLAY_MathBox n = box(40, 12, 5, 10, 4), d = box(20, 14, 6, 11, 3);
  GLAY_MathFraction f = lay(c, false, U(2), n, d, true);
  EXPECT_EQ(raw(f.numerator.rise), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(f.denominator.rise), -GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(f.box.ascent), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(f.box.descent), GLAY_UNIT_MAX_RAW);
  // Terms past the range that cancel are not cut on the way: up max + 1 - max + 4, down 1 + max + 11 - max.
  c = bar(false);
  c.axis_height = c.fraction_denominator_gap_min = glay_unit_max();
  c.fraction_numerator_gap_min = glay_unit_min();
  f = lay(c, false, U(2), n, d, true);
  EXPECT_PX(f.numerator.rise, 5);
  EXPECT_PX(f.denominator.rise, -12);
  EXPECT_EQ(raw(f.bar.rise), GLAY_UNIT_MAX_RAW);
  // Every length the largest, and every one the smallest, a thickness included.
  for (GLAY_Unit v : {glay_unit_max(), glay_unit_min()}) {
    for (bool display : {false, true}) {
      c = poisoned();
      GLAY_Unit * all = &c.default_rule_thickness;
      for (size_t i = 0; all + i <= &c.radical_kern_after_degree; i++) {
        all[i] = v;
      }
      const GLAY_MathBox b = {v, v, v, v, v, v};
      bool clamped = false;
      glay__math_fraction(&c, display, v, &b, &b, &f, &clamped);
      EXPECT_GE(raw(f.bar.thickness), 0);
      if (raw(v) > 0) {
        EXPECT_TRUE(clamped);
      }
      else {
        // No thickness, so a stack, with a gap of 0: of max - max and -2 max, and of the same and 0.
        EXPECT_FALSE(clamped);
        EXPECT_PX(f.box.ascent, 0);
        EXPECT_PX(f.box.descent, 0);
      }
    }
  }
}

TEST(MathStack, TheLeastShiftsAreEnoughWhereTheGapIs) {
  // The Gap is "(BottomShift - the ink line-ascent of the denominator's margin box) + (TopShift - the ink line-descent of
  // the numerator's margin box)": 12 - 11 + 10 - 4 = 7, over a GapMin of 0.
  for (bool display : {false, true}) {
    const GLAY_MathFraction f = lay(stack(display), display, 0);
    EXPECT_PX(f.numerator.rise, 10);
    EXPECT_PX(f.denominator.rise, -12);
    EXPECT_PX(f.box.ascent, 22);  // "TopShift + the line-ascent of the numerator's margin box"
    EXPECT_PX(f.box.descent, 18); // "BottomShift + the line-descent of the denominator's margin box"
    EXPECT_PX(f.box.ink_ascent, 22);
    EXPECT_PX(f.box.ink_descent, 18);
    EXPECT_PX(f.box.inline_size, 40);
    EXPECT_PX(f.denominator.inline_offset, 10);
    EXPECT_PX(f.bar.thickness, 0); // and no bar, wherever the axis is
    EXPECT_PX(f.bar.inline_size, 0);
  }
}

TEST(MathStack, StackTopShiftUp) {
  GLAY_MathConstants c = stack(false);
  c.stack_top_shift_up = U(25);
  const GLAY_MathFraction f = lay(c, false, 0);
  EXPECT_PX(f.numerator.rise, 25);
  EXPECT_PX(f.denominator.rise, -12);
}

TEST(MathStack, StackTopDisplayStyleShiftUp) {
  GLAY_MathConstants c = stack(true);
  c.stack_top_display_style_shift_up = U(26);
  const GLAY_MathFraction f = lay(c, true, 0);
  EXPECT_PX(f.numerator.rise, 26);
  EXPECT_PX(f.denominator.rise, -12);
}

TEST(MathStack, StackBottomShiftDown) {
  GLAY_MathConstants c = stack(false);
  c.stack_bottom_shift_down = U(25);
  const GLAY_MathFraction f = lay(c, false, 0);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -25);
}

TEST(MathStack, StackBottomDisplayStyleShiftDown) {
  GLAY_MathConstants c = stack(true);
  c.stack_bottom_display_style_shift_down = U(26);
  const GLAY_MathFraction f = lay(c, true, 0);
  EXPECT_PX(f.numerator.rise, 10);
  EXPECT_PX(f.denominator.rise, -26);
}

TEST(MathStack, StackGapMin) {
  // "If delta = GapMin - Gap is positive then TopShift and BottomShift are respectively increased by delta/2 and delta -
  // delta/2": 20 - 7 = 13, so 6.5 each.
  GLAY_MathConstants c = stack(false);
  c.stack_gap_min = U(20);
  GLAY_MathFraction f = lay(c, false, 0);
  EXPECT_PX(f.numerator.rise, 16.5);
  EXPECT_PX(f.denominator.rise, -18.5);
  // 7 px and 3 units: 1 and 2 of them, so that the gap is the whole of it.
  c.stack_gap_min = units(7 * 64 + 3);
  f = lay(c, false, 0);
  EXPECT_EQ(raw(f.numerator.rise), 10 * 64 + 1);
  EXPECT_EQ(raw(f.denominator.rise), -(12 * 64 + 2));
}

TEST(MathStack, StackDisplayStyleGapMin) {
  GLAY_MathConstants c = stack(true);
  c.stack_display_style_gap_min = U(21); // 14 over the gap
  const GLAY_MathFraction f = lay(c, true, 0);
  EXPECT_PX(f.numerator.rise, 17);
  EXPECT_PX(f.denominator.rise, -19);
}

TEST(MathStack, EitherChildMayBoundEitherEdge) {
  // "-BottomShift + the line-ascent of the denominator's margin box", -12 + 90; "-TopShift + the line-descent of the
  // numerator's margin box", -10 + 80; and the text's 0 under them.
  GLAY_MathFraction f = lay(stack(false), false, U(0), box(20, 12, 80, 10, 4), box(40, 90, 6, 11, 3));
  EXPECT_PX(f.box.ascent, 78);
  EXPECT_PX(f.box.descent, 70);
  f = lay(stack(false), false, U(0), box(20, 12, 5, 10, 4), box(40, 14, -13, 11, -13));
  EXPECT_PX(f.box.descent, 0); // of -10 + 5, 12 - 13 and 0
}

TEST(MathStack, DamagedConstantsSaturate) {
  // Both shifts far below 0 and the least gap far above: -max + (3 max + 15)/2, which is in the range, exactly.
  GLAY_MathConstants c = stack(false);
  c.stack_top_shift_up = c.stack_bottom_shift_down = glay_unit_min();
  c.stack_gap_min = glay_unit_max();
  const int64_t delta = 3 * static_cast<int64_t>(GLAY_UNIT_MAX_RAW) + 15 * 64;
  GLAY_MathFraction f = lay(c, false, U(0), box(40, 12, 5, 10, 4), box(20, 14, 6, 11, 3));
  EXPECT_EQ(raw(f.numerator.rise), -static_cast<int64_t>(GLAY_UNIT_MAX_RAW) + delta / 2);
  EXPECT_EQ(raw(f.denominator.rise), static_cast<int64_t>(GLAY_UNIT_MAX_RAW) - (delta - delta / 2));
  c.stack_top_shift_up = c.stack_bottom_shift_down = glay_unit_max();
  f = lay(c, false, U(0), box(40, 12, 5, 10, 4), box(20, 14, 6, 11, 3), true);
  EXPECT_EQ(raw(f.box.ascent), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(f.box.descent), GLAY_UNIT_MAX_RAW);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
