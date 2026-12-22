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

// Square roots and roots (src/math/radical.c), worked by hand in px from the sentences of MathML Core quoted beside them.
// The base is 30 wide, 12 above its baseline and 5 below, its ink 10 and 4; the radical glyph 9 wide, 20 above and 3 below.

extern "C" {
#include "../../src/math/radical_internal.h"
}

#include "../math_fonts.h"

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

GLAY_MathConstants radical(bool display) {
  GLAY_MathConstants c = poisoned();
  (display ? c.radical_display_style_vertical_gap : c.radical_vertical_gap) = U(0);
  c.radical_rule_thickness = c.radical_extra_ascender = U(0);
  return c;
}

GLAY_MathStretched glyph(double width, double ascent, double descent) {
  GLAY_MathStretched s;
  std::memset(&s, 0, sizeof s);
  s.width = U(width);
  s.ascent = U(ascent);
  s.descent = U(descent);
  return s;
}

const GLAY_MathBox base = box(30, 12, 5, 10, 4);

GLAY_MathRadical root(const GLAY_MathConstants & c, bool display, const GLAY_MathBox & b = base) {
  const GLAY_MathStretched s = glyph(9, 20, 3);
  GLAY_MathRadical r;
  bool clamped = false;
  glay__math_square_root(&c, display, &b, &s, &r, &clamped);
  EXPECT_FALSE(clamped);
  return r;
}

double target(const GLAY_MathConstants & c, bool display) {
  bool clamped = false;
  const GLAY_Unit t = glay__math_radical_target(&c, display, &base, &clamped);
  EXPECT_FALSE(clamped);
  return glay_unit_to_px(t);
}

// The root of most tests of an index: 39 wide, 16 above and 10 below, by TheParts.
GLAY_MathConstants indexed() {
  GLAY_MathConstants c = radical(false);
  c.radical_vertical_gap = U(2);
  c.radical_rule_thickness = U(1);
  c.radical_extra_ascender = U(3);
  c.radical_kern_before_degree = c.radical_kern_after_degree = U(0);
  c.radical_degree_bottom_raise_percent = 5000;
  return c;
}

GLAY_MathRadical with_index(const GLAY_MathConstants & c, const GLAY_MathBox & index) {
  const GLAY_MathRadical b = root(c, false);
  GLAY_MathRadical r;
  bool clamped = false;
  glay__math_root(&c, &b, &index, &r, &clamped);
  EXPECT_FALSE(clamped);
  return r;
}

const GLAY_MathBox degree = box(8, 6, 2, 6, 2);

} // namespace

TEST(MathRadical, TheParts) {
  // Gap 2, rule 1, extra ascender 3. "The radical target size ... is the sum of RadicalRuleThickness, radical gap and the
  // ink height of the base": 1 + 2 + 14.
  const GLAY_MathConstants c = indexed();
  const GLAY_MathRadical r = root(c, false);
  EXPECT_EQ(target(c, false), 17);
  // Line-ascent: "the ink line-ascent of the msqrt base, the radical gap, the RadicalRuleThickness and
  // RadicalExtraAscender", 10 + 2 + 1 + 3. Line-descent: "the line-ascent and line-descent for the box metrics of the
  // radical glyph and of the RadicalExtraAscender, minus the line-ascent of the math content", 20 + 3 + 3 - 16.
  EXPECT_PX(r.box.ascent, 16);
  EXPECT_PX(r.box.descent, 10);
  EXPECT_PX(r.box.ink_ascent, 16);
  EXPECT_PX(r.box.ink_descent, 10);
  EXPECT_PX(r.box.italic_correction, 0);
  // "The sum of the advance width of the box metrics of the radical glyph and of the inline size of the msqrt base's".
  EXPECT_PX(r.box.inline_size, 39);
  // "The inline offsets of the msqrt base and overbar are also the same and equal to the width of the ... radical glyph."
  EXPECT_PX(r.base.inline_offset, 9);
  EXPECT_PX(r.base.rise, 0);
  EXPECT_PX(r.overbar.inline_offset, 9);
  EXPECT_PX(r.overbar.inline_size, 30);
  // Its center is 16 - 3 - 0.5 up, and it is 1 thick: from 13 to 12, 2 over the ink of the base.
  EXPECT_PX(r.overbar.rise, 13);
  EXPECT_PX(r.overbar.thickness, 1);
  // The surd "at inline offset 0", its top at the bar's line-over edge: 13 - 20.
  EXPECT_PX(r.surd.inline_offset, 0);
  EXPECT_PX(r.surd.rise, -7);
  EXPECT_PX(r.index.inline_offset, 0);
  EXPECT_PX(r.index.rise, 0);
}

TEST(MathRadical, RadicalVerticalGap) {
  GLAY_MathConstants c = radical(false);
  c.radical_vertical_gap = U(6);
  EXPECT_PX(root(c, false).box.ascent, 16);
  EXPECT_EQ(target(c, false), 20);
}

TEST(MathRadical, RadicalDisplayStyleVerticalGap) {
  GLAY_MathConstants c = radical(true);
  c.radical_display_style_vertical_gap = U(7);
  EXPECT_PX(root(c, true).box.ascent, 17);
  EXPECT_EQ(target(c, true), 21);
}

TEST(MathRadical, RadicalRuleThickness) {
  GLAY_MathConstants c = radical(false);
  c.radical_rule_thickness = U(5);
  GLAY_MathRadical r = root(c, false);
  EXPECT_PX(r.box.ascent, 15);
  EXPECT_PX(r.overbar.rise, 15);
  EXPECT_PX(r.overbar.thickness, 5);
  EXPECT_EQ(target(c, false), 19);
  // A damaged font's negative thickness draws nothing and takes nothing away.
  c.radical_rule_thickness = U(-5);
  r = root(c, false);
  EXPECT_PX(r.box.ascent, 12);
  EXPECT_PX(r.overbar.thickness, 0);
  EXPECT_EQ(target(c, false), 14);
}

TEST(MathRadical, RadicalExtraAscender) {
  // 10 + 7 above; 20 + 3 + 7 - 17 below. The bar and the surd stay under the space, and the target does not count it.
  GLAY_MathConstants c = radical(false);
  c.radical_extra_ascender = U(7);
  const GLAY_MathRadical r = root(c, false);
  EXPECT_PX(r.box.ascent, 17);
  EXPECT_PX(r.box.descent, 13);
  EXPECT_PX(r.overbar.rise, 10);
  EXPECT_PX(r.surd.rise, -10);
  EXPECT_EQ(target(c, false), 14);
}

TEST(MathRadical, TheBasesOwnBoxMayBeTheLarger) {
  // "The line-ascent of the msqrt base's margin box", 40, over the 16 of its ink and the rest; the line-descent 25, over
  // 20 + 3 + 3 - 40. The bar goes up with the box: 40 - 3.
  const GLAY_MathRadical r = root(indexed(), false, box(30, 40, 25, 10, 4));
  EXPECT_PX(r.box.ascent, 40);
  EXPECT_PX(r.box.descent, 25);
  EXPECT_PX(r.overbar.rise, 37);
  EXPECT_PX(r.surd.rise, 17);
}

TEST(MathRadical, RightToLeftTheSurdIsOnTheRight) {
  const GLAY_MathRadical r = root(indexed(), false);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.surd.inline_offset, U(9), true, nullptr), 30);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.base.inline_offset, base.inline_size, true, nullptr), 0);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.overbar.inline_offset, r.overbar.inline_size, true, nullptr), 0);
}

TEST(MathRadical, WithoutAGlyphTheBarIsLeft) {
  const GLAY_MathConstants c = indexed();
  const GLAY_MathStretched none = glyph(0, 0, 0);
  GLAY_MathRadical r;
  glay__math_square_root(&c, false, &base, &none, &r, nullptr);
  EXPECT_PX(r.box.inline_size, 30);
  EXPECT_PX(r.box.ascent, 16);
  EXPECT_PX(r.box.descent, 5);
  EXPECT_PX(r.overbar.thickness, 1);
}

TEST(MathRadical, AStretchedGlyphsTopIsTheBarsTop) {
  // STIX Two Math at 1,000 px, display style: a target of its rule 68, its gap 170 and an ink height of 1,000.
  GLAY_MathFont f;
  GLAY_MathConstants c;
  GLAY_MathConstruction k;
  GLAY_MathStretched s;
  GLAY_MathRadical r;
  uint32_t g = 0;
  bool found = false, clamped = false;
  const GLAY_MathBox tall = box(500, 800, 300, 750, 250);
  ASSERT_EQ(glay__math_font_init(&f, math_fonts::pinned("STIXTwoMath-Regular.otf"), nullptr, 1000,
                glay_allocator_default(), nullptr),
      GLAY_OK);
  ASSERT_EQ(glay__math_constants_read(&f, &c, &clamped, nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_glyph_for_char(&f, 0x221A, false, &found, &g, nullptr), GLAY_OK);
  ASSERT_TRUE(found);
  ASSERT_EQ(glay__math_construction_read(&f, g, 0x221A, GLAY_MATH_AXIS_BLOCK, GLAY_MATH_MAX_GLYPHS, &k, &clamped, nullptr),
      GLAY_OK);
  const GLAY_Unit t = glay__math_radical_target(&c, true, &tall, &clamped);
  EXPECT_PX(t, 1238);
  ASSERT_EQ(glay__math_stretch(&k, t, &s, &clamped, nullptr), GLAY_OK);
  EXPECT_TRUE(s.covers);
  glay__math_square_root(&c, true, &tall, &s, &r, &clamped);
  EXPECT_PX(r.box.ascent, 750 + 170 + 68 + 78);
  EXPECT_PX(r.overbar.rise, 750 + 170 + 68);
  EXPECT_EQ(raw(r.surd.rise) + raw(s.ascent), raw(r.overbar.rise));
  // It covers the target, so it reaches the bottom of the base's ink, and the box holds it.
  EXPECT_LE(raw(r.surd.rise) - raw(s.descent), -px(250));
  EXPECT_EQ(raw(r.box.descent), std::max(px(300), raw(s.descent) - raw(r.surd.rise)));
  EXPECT_FALSE(clamped);
  glay__math_construction_free(&k);
}

TEST(MathRoot, RadicalKernBeforeDegree) {
  // The index is 8 wide. "The inline offset of the index is AdjustedRadicalKernBeforeDegree", "max(0,
  // RadicalKernBeforeDegree)", and what follows the index moves with it.
  GLAY_MathConstants c = indexed();
  c.radical_kern_before_degree = U(5);
  GLAY_MathRadical r = with_index(c, degree);
  EXPECT_PX(r.index.inline_offset, 5);
  EXPECT_PX(r.surd.inline_offset, 13);
  EXPECT_PX(r.base.inline_offset, 22);
  EXPECT_PX(r.overbar.inline_offset, 22);
  EXPECT_PX(r.overbar.inline_size, 30);
  EXPECT_PX(r.box.inline_size, 52);
  c.radical_kern_before_degree = U(-5);
  r = with_index(c, degree);
  EXPECT_PX(r.index.inline_offset, 0);
  EXPECT_PX(r.box.inline_size, 47);
}

TEST(MathRoot, RadicalKernAfterDegree) {
  // "The root index will overlap the surd": with -3 the surd begins 3 before the index ends, and the base with it, and the
  // whole is "the sum of AdjustedRadicalKernBeforeDegree, the inline size of the index's margin box,
  // AdjustedRadicalKernAfterDegree and of the inline size of B", 0 + 8 - 3 + 39.
  GLAY_MathConstants c = indexed();
  c.radical_kern_after_degree = U(-3);
  GLAY_MathRadical r = with_index(c, degree);
  EXPECT_PX(r.index.inline_offset, 0);
  EXPECT_PX(r.surd.inline_offset, 5);
  EXPECT_PX(r.base.inline_offset, 14);
  EXPECT_PX(r.box.inline_size, 44);
  // "max(-inline size of the index's margin box, RadicalKernAfterDegree)": no further than the index is wide.
  c.radical_kern_after_degree = U(-20);
  r = with_index(c, degree);
  EXPECT_PX(r.surd.inline_offset, 0);
  EXPECT_PX(r.box.inline_size, 39);
  c.radical_kern_after_degree = U(4);
  EXPECT_PX(with_index(c, degree).box.inline_size, 51);
}

TEST(MathRoot, TheContentSizesClampByTheirOwnIndex) {
  // "max(-min-content inline size, RadicalKernAfterDegree) (respectively max(-max-content inline size ...))": 5 before and
  // -20 after, around an index of 8 to 30: 5 + 8 - 8 + 39, and 5 + 30 - 20 + 60.
  GLAY_MathConstants c = indexed();
  c.radical_kern_before_degree = U(5);
  c.radical_kern_after_degree = U(-20);
  EXPECT_PX(glay__math_root_inline_size(&c, U(8), U(39), nullptr), 44);
  EXPECT_PX(glay__math_root_inline_size(&c, U(30), U(60), nullptr), 75);
}

TEST(MathRoot, RadicalDegreeBottomRaisePercent) {
  // B is 16 above and 10 below, a block size of 26. The index's baseline is "shifted away from the line-under edge by ...
  // RadicalDegreeBottomRaisePercent x the block size of B + the line-descent of the index's margin box": half of 26 and 2,
  // from 10 below the baseline. Its bottom is 13 above the edge.
  GLAY_MathConstants c = indexed();
  GLAY_MathRadical r = with_index(c, degree);
  EXPECT_PX(r.index.rise, 5);
  EXPECT_PX(r.box.ascent, 16); // over -10 + 13 + 6 + 2
  EXPECT_PX(r.box.descent, 10); // over 10 - 13 + 6
  EXPECT_PX(r.surd.rise, -7);
  EXPECT_PX(r.overbar.rise, 13);
  c.radical_degree_bottom_raise_percent = 20000;
  r = with_index(c, degree);
  EXPECT_PX(r.index.rise, 44); // -10 + 52 + 2
  // "-the line-descent of B + RadicalDegreeBottomRaisePercent x the block size of B + the line-ascent of the index's", and
  // its line-descent, by which its baseline is above its bottom: the content ends where the index does, 6 above 44.
  EXPECT_PX(r.box.ascent, 50);
  EXPECT_PX(r.box.ink_ascent, 50);
  EXPECT_PX(r.box.descent, 10);
  EXPECT_PX(r.box.ink_descent, 10);
}

TEST(MathRoot, TheDescentIsTheTexts) {
  // "the line-descent of B - RadicalDegreeBottomRaisePercent x the block size of B + the line-ascent of the index's margin
  // box": 10 - 13 + 30 for a tall index.
  const GLAY_MathRadical r = with_index(indexed(), box(8, 30, 2, 30, 2));
  EXPECT_PX(r.box.descent, 27);
  EXPECT_PX(r.box.ink_descent, 27);
  EXPECT_PX(r.box.ascent, 35); // -10 + 13 + 30 + 2
}

TEST(MathRoot, TheRaiseIsRoundedOnceToTheNearest) {
  // Half of a block size of 3 units is 1.5: 2 of them. B has no descent, nor has the index.
  GLAY_MathConstants c = indexed();
  GLAY_MathRadical b, r;
  const GLAY_MathBox none = box(0, 0, 0, 0, 0);
  std::memset(&b, 0, sizeof b);
  b.box.ascent = units(3);
  glay__math_root(&c, &b, &none, &r, nullptr);
  EXPECT_EQ(raw(r.index.rise), 2);
  EXPECT_EQ(raw(r.box.ascent), 3);
}

TEST(MathRoot, TheRootMayBeReplaced) {
  GLAY_MathConstants c = indexed();
  c.radical_kern_before_degree = U(5);
  c.radical_kern_after_degree = U(-3);
  const GLAY_MathRadical apart = with_index(c, degree);
  GLAY_MathRadical r = root(c, false);
  glay__math_root(&c, &r, &degree, &r, nullptr);
  EXPECT_EQ(std::memcmp(&apart, &r, sizeof r), 0); // lengths alone: no padding
}

TEST(MathRoot, RightToLeftTheIndexIsOnTheRight) {
  // 5 + 8 - 3 + 39 = 49 wide: the index from 49 - (5 + 8), the surd from 49 - (10 + 9), the base at the left edge.
  GLAY_MathConstants c = indexed();
  c.radical_kern_before_degree = U(5);
  c.radical_kern_after_degree = U(-3);
  const GLAY_MathRadical r = with_index(c, degree);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.index.inline_offset, degree.inline_size, true, nullptr), 36);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.surd.inline_offset, U(9), true, nullptr), 30);
  EXPECT_PX(glay__math_from_left(r.box.inline_size, r.base.inline_offset, base.inline_size, true, nullptr), 0);
}

TEST(MathRoot, DamagedConstantsSaturate) {
  GLAY_MathConstants c = indexed();
  const GLAY_MathStretched s = glyph(9, 20, 3);
  GLAY_MathRadical r;
  bool clamped = false;
  // An extra ascender of the largest length cancels in the bar's place, max + 13 - max, and in the surd's.
  c.radical_extra_ascender = glay_unit_max();
  glay__math_square_root(&c, false, &base, &s, &r, &clamped);
  EXPECT_TRUE(clamped);
  EXPECT_EQ(raw(r.box.ascent), GLAY_UNIT_MAX_RAW);
  EXPECT_PX(r.box.descent, 10);
  EXPECT_PX(r.overbar.rise, 13);
  EXPECT_PX(r.surd.rise, -7);
  clamped = false;
  c.radical_vertical_gap = glay_unit_max();
  EXPECT_EQ(raw(glay__math_radical_target(&c, false, &base, &clamped)), GLAY_UNIT_MAX_RAW);
  EXPECT_TRUE(clamped);
  // The kerns, and a percentage of the largest a font can hold.
  c = indexed();
  c.radical_kern_before_degree = c.radical_kern_after_degree = glay_unit_max();
  c.radical_degree_bottom_raise_percent = INT32_MAX;
  const GLAY_MathRadical b = root(c, false);
  clamped = false;
  glay__math_root(&c, &b, &degree, &r, &clamped);
  EXPECT_TRUE(clamped);
  EXPECT_EQ(raw(r.box.inline_size), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(r.surd.inline_offset), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(r.index.inline_offset), GLAY_UNIT_MAX_RAW);
  // Everything the largest, and everything the smallest.
  for (GLAY_Unit v : {glay_unit_max(), glay_unit_min()}) {
    for (bool display : {false, true}) {
      GLAY_Unit * all = &c.default_rule_thickness;
      for (size_t i = 0; all + i <= &c.radical_kern_after_degree; i++) {
        all[i] = v;
      }
      c.radical_degree_bottom_raise_percent = raw(v);
      const GLAY_MathBox e = {v, v, v, v, v, v};
      GLAY_MathStretched g = glyph(0, 0, 0);
      g.width = g.ascent = g.descent = v;
      clamped = false;
      glay__math_square_root(&c, display, &e, &g, &r, &clamped);
      glay__math_root(&c, &r, &e, &r, &clamped);
      EXPECT_TRUE(clamped);
      EXPECT_GE(raw(r.overbar.thickness), 0);
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
