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

// Rows, spaces and padding (src/math/row.c), worked by hand in px from the sentences of MathML Core quoted beside them.

extern "C" {
#include "../../src/math/row_internal.h"
}

#include "../test_helpers.h"

#include <vector>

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

GLAY_MathRowChild plain(double inline_size, double italic = 0) {
  GLAY_MathRowChild c;
  c.box = box(inline_size, 10, 2, 9, 1);
  c.box.italic_correction = U(italic);
  c.embellished = false;
  c.lspace = c.rspace = U(5555); // not an operator's, so not to be read
  return c;
}

GLAY_MathRowChild op(double inline_size, double lspace, double rspace, double italic = 0) {
  GLAY_MathRowChild c = plain(inline_size, italic);
  c.embellished = true;
  c.lspace = U(lspace);
  c.rspace = U(rspace);
  return c;
}

struct Laid {
  std::vector<GLAY_MathPlace> at;
  GLAY_MathBox box;
  bool clamped = false;
};

Laid lay(const std::vector<GLAY_MathRowChild> & children, bool add_space = true) {
  Laid l;
  GLAY_MathRow row;
  glay__math_row_init(&row, add_space);
  for (const GLAY_MathRowChild & c : children) {
    GLAY_MathPlace p;
    glay__math_row_add(&row, &c, &p, &l.clamped);
    l.at.push_back(p);
  }
  glay__math_row_finish(&row, &l.box, &l.clamped);
  return l;
}

GLAY_MathLength given(double length) {
  return {true, U(length)};
}

const GLAY_MathLength absent = {false, glay_unit_from_raw(5555, nullptr)}; // a value not to be read

} // namespace

TEST(MathRow, ChildrenFollowOneAnotherOnOneBaseline) {
  // "The child boxes are put in a row one after the other with all their alphabetic baselines aligned."
  const Laid l = lay({plain(20), plain(10), plain(5)});
  EXPECT_PX(l.at[0].inline_offset, 0);
  EXPECT_PX(l.at[1].inline_offset, 20);
  EXPECT_PX(l.at[2].inline_offset, 30);
  for (const GLAY_MathPlace & p : l.at) {
    EXPECT_PX(p.rise, 0);
  }
  EXPECT_PX(l.box.inline_size, 35);
  EXPECT_PX(l.box.italic_correction, 0);
  EXPECT_FALSE(l.clamped);
}

TEST(MathRow, AnItalicCorrectionIsAddedBeforeAChildThatIsNotSlanted) {
  // "If the child is not slanted, then increment inline-offset by previous-italic-correction."
  const Laid l = lay({plain(10, 3), plain(20)});
  EXPECT_PX(l.at[1].inline_offset, 13);
  EXPECT_PX(l.box.inline_size, 33);
  EXPECT_PX(l.box.italic_correction, 0); // the last child has none
}

TEST(MathRow, BetweenSlantedChildrenThereIsNoCorrection) {
  // The second is slanted, so nothing is added before it, and "set previous-italic-correction to its italic correction"
  // forgets the first one's 3. At the end, "increment inline-offset by previous-italic-correction": 10 + 10 + 2.
  const Laid l = lay({plain(10, 3), plain(10, 2)});
  EXPECT_PX(l.at[1].inline_offset, 10);
  EXPECT_PX(l.box.inline_size, 22);
  EXPECT_PX(l.box.italic_correction, 2);
}

TEST(MathRow, ANegativeCorrectionIsNonzero) {
  // "A child box is slanted if it ... has nonzero italic correction": 10 - 3, and between two slanted ones nothing.
  const Laid l = lay({plain(10, -3), plain(10, -2), plain(20)});
  EXPECT_PX(l.at[1].inline_offset, 10);
  EXPECT_PX(l.at[2].inline_offset, 18);
  EXPECT_PX(l.box.inline_size, 38);
}

TEST(MathRow, AnOperatorIsSpacedAndNotSlanted) {
  // The correction of the 10 wide child, then "its lspace property": 10 + 3 + 4 = 17. After the operator's 8, "its rspace
  // property": 30. Its own correction of 6 "is used when attaching scripts" and moves nothing here.
  const Laid l = lay({plain(10, 3), op(8, 4, 5, 6), plain(20)});
  EXPECT_PX(l.at[1].inline_offset, 17);
  EXPECT_PX(l.at[2].inline_offset, 30);
  EXPECT_PX(l.box.inline_size, 50);
}

TEST(MathRow, AnEmbellishedRowAddsNoSpace) {
  // "Set add-space to true if the box ... is not an embellished operator; and to false otherwise." The correction stays.
  const Laid l = lay({plain(10, 3), op(8, 4, 5, 6), plain(20)}, false);
  EXPECT_PX(l.at[1].inline_offset, 13);
  EXPECT_PX(l.at[2].inline_offset, 21);
  EXPECT_PX(l.box.inline_size, 41);
}

TEST(MathRow, ARowThatEndsWithAnOperatorHasNoCorrection) {
  // "... which is the final value of previous-italic-correction", 0 after any child that is not slanted.
  const Laid l = lay({op(8, 0, 0, 6)});
  EXPECT_PX(l.box.inline_size, 8);
  EXPECT_PX(l.box.italic_correction, 0);
}

TEST(MathRow, EachMetricIsTheMaximumOfTheChildrens) {
  // "The ink line-ascent (respectively line-ascent) of the math content is the maximum of the ink line-ascents ... of all
  // the in-flow children's margin boxes. Similarly, the ink line-descent (respectively line-descent)". Each from another.
  GLAY_MathRowChild a = plain(1), b = plain(1), c = plain(1), d = plain(1);
  a.box = box(1, 40, 1, 2, 3);
  b.box = box(1, 4, 50, 2, 3);
  c.box = box(1, 4, 1, 30, 3);
  d.box = box(1, 4, 1, 2, 20);
  const Laid l = lay({a, b, c, d});
  EXPECT_PX(l.box.ascent, 40);
  EXPECT_PX(l.box.descent, 50);
  EXPECT_PX(l.box.ink_ascent, 30);
  EXPECT_PX(l.box.ink_descent, 20);
}

TEST(MathRow, AMaximumMayBeNegative) {
  // A lone minus sign: its ink ends 3 above the baseline. And one that lies under it.
  GLAY_MathRowChild over = plain(1), under = plain(1);
  over.box = box(1, 6, -3, 5, -4);
  under.box = box(1, -3, 6, -4, 5);
  Laid l = lay({over});
  EXPECT_PX(l.box.descent, -3);
  EXPECT_PX(l.box.ink_descent, -4);
  l = lay({under});
  EXPECT_PX(l.box.ascent, -3);
  EXPECT_PX(l.box.ink_ascent, -4);
}

TEST(MathRow, ARowWithNoChildIsEmpty) {
  const Laid l = lay({});
  for (GLAY_Unit v : {l.box.inline_size, l.box.ascent, l.box.descent, l.box.ink_ascent, l.box.ink_descent, l.box.italic_correction}) {
    EXPECT_PX(v, 0);
  }
}

TEST(MathRow, APlaceNeedNotBeAsked) {
  GLAY_MathRow row;
  GLAY_MathBox b;
  const GLAY_MathRowChild c = plain(20);
  glay__math_row_init(&row, true);
  glay__math_row_add(&row, &c, nullptr, nullptr);
  glay__math_row_finish(&row, &b, nullptr);
  EXPECT_PX(b.inline_size, 20);
}

TEST(MathRow, ARowTooLongSaturates) {
  GLAY_MathRowChild wide = plain(1);
  wide.box.inline_size = glay_unit_max();
  Laid l = lay({wide, wide, wide});
  EXPECT_EQ(raw(l.at[2].inline_offset), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(l.box.inline_size), GLAY_UNIT_MAX_RAW);
  EXPECT_TRUE(l.clamped);
  // The spaces and the corrections alike, and downwards.
  GLAY_MathRowChild o = op(0, 0, 0), i = plain(0);
  o.lspace = o.rspace = i.box.italic_correction = glay_unit_min();
  l = lay({i, o, o});
  EXPECT_EQ(raw(l.box.inline_size), -GLAY_UNIT_MAX_RAW);
  EXPECT_TRUE(l.clamped);
}

TEST(MathRow, RightToLeftTheRowIsMirrored) {
  // "The inline offset of a child box is the line-left offset if the CSS property direction is ltr and is the inline size
  // of the box - (line-left offset + inline size of the child box) otherwise." 33 wide: 33 - (0 + 10), 33 - (13 + 20).
  const Laid l = lay({plain(10, 3), plain(20)});
  bool clamped = false;
  EXPECT_PX(glay__math_from_left(l.box.inline_size, l.at[0].inline_offset, U(10), true, &clamped), 23);
  EXPECT_PX(glay__math_from_left(l.box.inline_size, l.at[1].inline_offset, U(20), true, &clamped), 0);
  EXPECT_PX(glay__math_from_left(l.box.inline_size, l.at[1].inline_offset, U(20), false, &clamped), 13);
  EXPECT_FALSE(clamped);
  EXPECT_EQ(raw(glay__math_from_left(glay_unit_min(), U(1), U(1), true, &clamped)), -GLAY_UNIT_MAX_RAW);
  EXPECT_TRUE(clamped);
}

TEST(MathRow, ABlockOffsetIsFromTheEdgeTheWritingModeStartsAt) {
  // "The block offset of the alphabetic baseline of a box is the line-ascent if the CSS property writing-mode is
  // horizontal-lr, vertical-rl or sideways-rl and is the line-descent otherwise." The parent has 30 above its baseline and
  // 12 below; the child, raised by 7, 10 and 4. From the top: 30 - 7 - 10. From below: 12 + 7 - 4. The two and the child's
  // 14 make 42.
  const GLAY_MathBox parent = box(1, 30, 12, 30, 12);
  bool clamped = false;
  EXPECT_PX(glay__math_block_offset(&parent, U(7), U(10), U(4), false, &clamped), 13);
  EXPECT_PX(glay__math_block_offset(&parent, U(7), U(10), U(4), true, &clamped), 15);
  EXPECT_FALSE(clamped);
  EXPECT_EQ(raw(glay__math_block_offset(&parent, glay_unit_min(), U(10), U(4), false, &clamped)), GLAY_UNIT_MAX_RAW);
  EXPECT_TRUE(clamped);
}

TEST(MathRow, CenteringHalvesTowardZero) {
  bool clamped = false;
  EXPECT_PX(glay__math_centered(U(40), U(20), &clamped), 10);
  EXPECT_PX(glay__math_centered(U(20), U(40), &clamped), -10);
  EXPECT_EQ(raw(glay__math_centered(units(41), units(20), &clamped)), 10);
  EXPECT_EQ(raw(glay__math_centered(units(20), units(41), &clamped)), -10);
  // Half of a difference that is itself past the range.
  EXPECT_EQ(raw(glay__math_centered(glay_unit_max(), glay_unit_min(), &clamped)), GLAY_UNIT_MAX_RAW);
  EXPECT_FALSE(clamped);
}

TEST(MathSpace, TheAttributeGivesTheAscentAndThePropertyTheWhole) {
  // "The block size of the math content is equal to the resolved value of the height property. The line-ascent of the math
  // content is equal to the requested line-ascent": width 20, height="10px" depth="4px", so a height property of 14.
  GLAY_MathBox b;
  bool clamped = false;
  glay__math_space(U(20), U(14), given(10), &b, &clamped);
  EXPECT_PX(b.inline_size, 20);
  EXPECT_PX(b.ascent, 10);
  EXPECT_PX(b.descent, 4);
  EXPECT_PX(b.ink_ascent, 10);
  EXPECT_PX(b.ink_descent, 4);
  EXPECT_PX(b.italic_correction, 0);
  EXPECT_FALSE(clamped);
}

TEST(MathSpace, WithoutTheAttributeAllOfItIsBelowTheBaseline) {
  // "If the height attribute is absent, invalid or a percentage then the requested line-ascent is 0." depth="4px" alone.
  GLAY_MathBox b;
  glay__math_space(U(20), U(4), absent, &b, nullptr);
  EXPECT_PX(b.ascent, 0);
  EXPECT_PX(b.descent, 4);
}

TEST(MathSpace, ANegativeHeightIsZero) {
  // "Otherwise the requested line-ascent is the resolved value of the height attribute, clamping negative values to 0."
  GLAY_MathBox b;
  glay__math_space(U(20), U(4), given(-10), &b, nullptr);
  EXPECT_PX(b.ascent, 0);
  EXPECT_PX(b.descent, 4);
}

TEST(MathSpace, AStyleSheetMayMakeItLessThanItsAscent) {
  // height="10px" with `height: 6px` from a style sheet: the ascent is still the attribute's, and the whole is 6.
  GLAY_MathBox b;
  bool clamped = false;
  glay__math_space(U(20), U(6), given(10), &b, &clamped);
  EXPECT_PX(b.ascent, 10);
  EXPECT_PX(b.descent, -4);
  EXPECT_FALSE(clamped);
}

TEST(MathPadded, WithoutAttributesItIsItsContent) {
  // "Without attributes, it behaves like an mrow": all four metrics of the inner box, its line-descent included.
  const GLAY_MathBox inner = box(30, 12, 5, 11, 3);
  const GLAY_MathPadding none = {absent, absent, absent, absent, absent};
  GLAY_MathBox b;
  GLAY_MathPlace p;
  glay__math_padded(&inner, &none, &b, &p);
  EXPECT_PX(b.inline_size, 30);
  EXPECT_PX(b.ascent, 12);
  EXPECT_PX(b.descent, 5);
  EXPECT_PX(b.ink_ascent, 12); // "If not specified, it is aligned with the line-over edge."
  EXPECT_PX(b.ink_descent, 5);
  EXPECT_PX(p.inline_offset, 0);
  EXPECT_PX(p.rise, 0);
}

TEST(MathPadded, EachAttributeGivesOneThing) {
  // "The inline size of the math content is the requested width", "The line-ascent ... is the requested height", "The
  // line-descent ... is the requested depth"; the inner box's baseline is raised "by the requested voffset towards the
  // line-over". Neither lspace nor voffset changes a size.
  const GLAY_MathBox inner = box(30, 12, 5, 11, 3);
  const GLAY_MathPadding all = {given(50), given(20), given(9), given(7), given(4)};
  GLAY_MathBox b;
  GLAY_MathPlace p;
  glay__math_padded(&inner, &all, &b, &p);
  EXPECT_PX(b.inline_size, 50);
  EXPECT_PX(b.ascent, 20);
  EXPECT_PX(b.descent, 9);
  EXPECT_PX(p.inline_offset, 7);
  EXPECT_PX(p.rise, 4);
  // Right-to-left, lspace is from the right edge: 50 - (7 + 30).
  EXPECT_PX(glay__math_from_left(b.inline_size, p.inline_offset, inner.inline_size, true, nullptr), 13);
}

TEST(MathPadded, NegativeValuesAreZeroButForVoffset) {
  // "clamping negative values to 0" for height, depth and lspace; "Negative voffset values are not clamped to 0."
  const GLAY_MathBox inner = box(30, 12, 5, 11, 3);
  const GLAY_MathPadding all = {given(0), given(-20), given(-9), given(-7), given(-4)};
  GLAY_MathBox b;
  GLAY_MathPlace p;
  glay__math_padded(&inner, &all, &b, &p);
  EXPECT_PX(b.inline_size, 0);
  EXPECT_PX(b.ascent, 0);
  EXPECT_PX(b.descent, 0);
  EXPECT_PX(p.inline_offset, 0);
  EXPECT_PX(p.rise, -4);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
