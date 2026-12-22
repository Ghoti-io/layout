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

// Underscripts and overscripts (src/math/underover.c), worked by hand from MathML Core, whose sentences are quoted. Lengths
// are in px. Unless a test says otherwise the children are
//
//             inline size   ascent   descent   ink ascent   ink descent
//   base          100         50        20         45           15        italic correction 8
//   under          60         30        12         24            8
//   over           40         26        10         22            6

extern "C" {
#include "../../src/math/underover_internal.h"
}

#include "../math_fonts.h"
#include "../test_helpers.h"

#include <algorithm>
#include <climits>
#include <random>

using namespace math_fonts;

namespace {

GLAY_MathBox box(double inline_size, double ascent, double descent, double ink_ascent, double ink_descent, double italic = 0) {
  return {U(inline_size), U(ascent), U(descent), U(ink_ascent), U(ink_descent), U(italic)};
}

const GLAY_MathBox UNDER = box(60, 30, 12, 24, 8);
const GLAY_MathBox OVER = box(40, 26, 10, 22, 6);

GLAY_MathConstants plain() {
  GLAY_MathConstants c{};
  c.lower_limit_baseline_drop_min = U(40);
  c.lower_limit_gap_min = U(9);
  c.stretch_stack_bottom_shift_down = U(35);
  c.stretch_stack_gap_above_min = U(7);
  c.underbar_vertical_gap = U(11);
  c.underbar_extra_descender = U(3);
  c.upper_limit_baseline_rise_min = U(30);
  c.upper_limit_gap_min = U(5);
  c.stretch_stack_top_shift_up = U(28);
  c.stretch_stack_gap_below_min = U(4);
  c.overbar_vertical_gap = U(13);
  c.overbar_extra_ascender = U(2);
  c.accent_base_height = U(58);
  return c;
}

enum Kind { ORDINARY, LARGE, STRETCHY };

GLAY_MathUnderOverIn children(const GLAY_MathBox * under, const GLAY_MathBox * over, Kind kind = ORDINARY) {
  GLAY_MathUnderOverIn in{};
  in.base = {box(100, 50, 20, 45, 15, 8), kind == LARGE};
  in.base_stretchy_inline = kind == STRETCHY;
  in.under = under;
  in.over = over;
  return in;
}

double px_of(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

GLAY_MathUnderOver laid(const GLAY_MathUnderOverIn & in, const GLAY_MathConstants & c = plain()) {
  GLAY_MathUnderOver out;
  bool clamped = false;
  glay__math_under_over(&in, &c, &out, &clamped);
  EXPECT_FALSE(clamped);
  return out;
}

std::vector<int64_t> all(const GLAY_MathUnderOver & o) {
  std::vector<int64_t> v;
  for (GLAY_Unit u : {o.box.inline_size, o.box.ascent, o.box.descent, glay_unit_neg(o.under.rise), o.over.rise, o.base.inline_offset, o.under.inline_offset, o.over.inline_offset}) {
    v.push_back(glay_unit_to_raw(u));
  }
  return v;
}

} // namespace

// ---- munder

TEST(MathUnderOver, AnUnderscriptIsCenteredBelowItsBase) {
  // The greatest of 100/2 and 60/2 less the least of -100/2 and -60/2 is 100. "The inline offset of the munder base is -m -
  // half the inline size of the base's margin box", 50 - 50; of the underscript 50 - 30.
  // UnderShift 11 + 24, the ascent of the underscript's ink, and UnderExtraDescender 3. The underscript is below "by a
  // distance equal to the ink line-descent of the munder base's margin box + UnderShift", 15 + 35 = 50; the descent there
  // is 12 + 50 + 3.
  const GLAY_MathUnderOver o = laid(children(&UNDER, nullptr));
  EXPECT_EQ(px_of(o.box.inline_size), 100);
  EXPECT_EQ(px_of(o.base.inline_offset), 0);
  EXPECT_EQ(px_of(o.under.inline_offset), 20);
  EXPECT_EQ(-px_of(o.under.rise), 50);
  EXPECT_EQ(px_of(o.box.descent), 65);
  EXPECT_EQ(px_of(o.box.ascent), 50);
  EXPECT_EQ(px_of(o.over.rise), 0);
  EXPECT_EQ(px_of(o.over.inline_offset), 0);
  EXPECT_EQ(px_of(o.box.ink_ascent), 50); // the ink of anything but a token is the box's
  EXPECT_EQ(px_of(o.box.ink_descent), 65);
  EXPECT_EQ(px_of(o.box.italic_correction), 0);
}

TEST(MathUnderOver, ALargeOperatorsUnderscriptIsMovedByHalfItsItalicCorrection) {
  // "Half the inline size of the munder underscript's margin box - half LargeOpItalicCorrection": from -34 to 26, in the
  // base's -50 to 50. The italic correction of a base that is not a large operator is 0 (the test above).
  GLAY_MathUnderOver o = laid(children(&UNDER, nullptr, LARGE));
  EXPECT_EQ(px_of(o.box.inline_size), 100);
  EXPECT_EQ(px_of(o.under.inline_offset), 16);
  // 96 wide, it is from -52 to 44, and starts the content: 50 + 52 wide, the base at 2.
  const GLAY_MathBox wide = box(96, 30, 12, 24, 8);
  o = laid(children(&wide, nullptr, LARGE));
  EXPECT_EQ(px_of(o.box.inline_size), 102);
  EXPECT_EQ(px_of(o.base.inline_offset), 2);
  EXPECT_EQ(px_of(o.under.inline_offset), 0);
}

TEST(MathUnderOver, LowerLimitBaselineDropMin) {
  // A large operator: "UnderShift is the maximum of LowerLimitBaselineDropMin" and 9 + 24. "UnderExtraDescender is 0."
  GLAY_MathUnderOver o = laid(children(&UNDER, nullptr, LARGE));
  EXPECT_EQ(-px_of(o.under.rise), 15 + 40);
  EXPECT_EQ(px_of(o.box.descent), 12 + 55);
}

TEST(MathUnderOver, LowerLimitGapMin) {
  GLAY_MathConstants c = plain(); // "LowerLimitGapMin + the ascent of the munder underscript", of its ink: 20 + 24
  c.lower_limit_gap_min = U(20);
  EXPECT_EQ(-px_of(laid(children(&UNDER, nullptr, LARGE), c).under.rise), 15 + 44);
}

TEST(MathUnderOver, StretchStackBottomShiftDown) {
  // A base that stretches along the inline axis: the maximum of StretchStackBottomShiftDown and 7 + 24, with no extra.
  const GLAY_MathUnderOver o = laid(children(&UNDER, nullptr, STRETCHY));
  EXPECT_EQ(-px_of(o.under.rise), 15 + 35);
  EXPECT_EQ(px_of(o.box.descent), 12 + 50);
  EXPECT_EQ(px_of(o.under.inline_offset), 20);
}

TEST(MathUnderOver, StretchStackGapAboveMin) {
  GLAY_MathConstants c = plain(); // "StretchStackGapAboveMin + the ascent of the munder underscript": 15 + 24
  c.stretch_stack_gap_above_min = U(15);
  EXPECT_EQ(-px_of(laid(children(&UNDER, nullptr, STRETCHY), c).under.rise), 15 + 39);
}

TEST(MathUnderOver, UnderbarVerticalGap) {
  // "UnderShift is equal to UnderbarVerticalGap if the accentunder attribute is not an ASCII case-insensitive match to true
  // and to zero otherwise." The ink of the underscript begins that far below the ink of the base.
  GLAY_MathConstants c = plain();
  c.underbar_vertical_gap = U(19);
  GLAY_MathUnderOverIn in = children(&UNDER, nullptr);
  EXPECT_EQ(-px_of(laid(in, c).under.rise), 15 + 19 + 24);
  in.accent_under = true;
  EXPECT_EQ(-px_of(laid(in, c).under.rise), 15 + 24);
  EXPECT_EQ(px_of(laid(in, c).box.descent), 12 + 39 + 3);
}

TEST(MathUnderOver, UnderbarExtraDescender) {
  GLAY_MathConstants c = plain();
  c.underbar_extra_descender = U(10);
  EXPECT_EQ(px_of(laid(children(&UNDER, nullptr), c).box.descent), 12 + 50 + 10);
}

TEST(MathUnderOver, ATallUnderscriptRaisesTheAscent) {
  const GLAY_MathBox tall = box(60, 110, 12, 24, 8); // 110 - 50
  EXPECT_EQ(px_of(laid(children(&tall, nullptr)).box.ascent), 60);
}

// ---- mover

TEST(MathUnderOver, AnOverscriptIsCenteredAboveItsBase) {
  // "Half the inline size of the mover overscript's margin box": from -20 to 20. OverShift 13 + 6, the descent of the
  // overscript's ink, above the ink of the base, 45 + 19 = 64, and OverExtraAscender 2: the ascent is 26 + 64 + 2.
  const GLAY_MathUnderOver o = laid(children(nullptr, &OVER));
  EXPECT_EQ(px_of(o.box.inline_size), 100);
  EXPECT_EQ(px_of(o.base.inline_offset), 0);
  EXPECT_EQ(px_of(o.over.inline_offset), 30);
  EXPECT_EQ(px_of(o.over.rise), 64);
  EXPECT_EQ(px_of(o.box.ascent), 92);
  EXPECT_EQ(px_of(o.box.descent), 20);
  EXPECT_EQ(-px_of(o.under.rise), 0);
  EXPECT_EQ(px_of(o.under.inline_offset), 0);
  // A large operator's is half its italic correction later.
  EXPECT_EQ(px_of(laid(children(nullptr, &OVER, LARGE)).over.inline_offset), 34);
}

TEST(MathUnderOver, AnOverscriptWiderThanItsBaseIsCenteredToo) {
  // 120 wide, from -60 to 60: it starts the content, and the base is 10 later.
  const GLAY_MathBox wide = box(120, 26, 10, 22, 6);
  const GLAY_MathUnderOver o = laid(children(nullptr, &wide));
  EXPECT_EQ(px_of(o.over.inline_offset), 0);
  EXPECT_EQ(px_of(o.base.inline_offset), 10);
  EXPECT_EQ(px_of(o.box.inline_size), 120);
}

TEST(MathUnderOver, OrdinaryScriptsAreWhereABrowserHasThem) {
  // Chromium 159, by its boxes, at 100 px in a made font: UnderbarVerticalGap 18, UnderbarExtraDescender 10,
  // OverbarVerticalGap 12, OverbarExtraAscender 9, AccentBaseHeight 45. The base's ink is from 50 above the baseline to 15
  // below, the script's from 30 to 5. With `accent` a base of 30 above, 10 above at its foot, is under AccentBaseHeight.
  GLAY_MathConstants c{};
  c.underbar_vertical_gap = U(18);
  c.underbar_extra_descender = U(10);
  c.overbar_vertical_gap = U(12);
  c.overbar_extra_ascender = U(9);
  c.accent_base_height = U(45);
  const GLAY_MathBox script = box(40, 30, 5, 30, 5);
  GLAY_MathUnderOverIn in{};
  in.base = {box(60, 50, 15, 50, 15), false};
  in.under = in.over = &script;
  GLAY_MathUnderOver o = laid(in, c);
  EXPECT_EQ(px_of(o.under.rise) + 30, -33);
  EXPECT_EQ(px_of(o.box.descent), 78);
  EXPECT_EQ(px_of(o.over.rise) - 5, 62);
  EXPECT_EQ(px_of(o.box.ascent), 106);
  in.accent = in.accent_under = true;
  o = laid(in, c);
  EXPECT_EQ(px_of(o.under.rise) + 30, -15);
  EXPECT_EQ(px_of(o.box.descent), 60);
  EXPECT_EQ(px_of(o.over.rise) - 5, 50);
  EXPECT_EQ(px_of(o.box.ascent), 94);
  in.base = {box(40, 30, -10, 30, -10), false};
  o = laid(in, c);
  EXPECT_EQ(px_of(o.over.rise) - 5, 45);
  EXPECT_EQ(px_of(o.box.ascent), 89);
}

TEST(MathUnderOver, UpperLimitBaselineRiseMin) {
  // A large operator: the maximum of UpperLimitBaselineRiseMin and 5 + 6. "OverExtraAscender is 0."
  const GLAY_MathUnderOver o = laid(children(nullptr, &OVER, LARGE));
  EXPECT_EQ(px_of(o.over.rise), 45 + 30);
  EXPECT_EQ(px_of(o.box.ascent), 26 + 75);
}

TEST(MathUnderOver, UpperLimitGapMin) {
  GLAY_MathConstants c = plain(); // "UpperLimitGapMin + the descent of the mover overscript", of its ink: 28 + 6
  c.upper_limit_gap_min = U(28);
  EXPECT_EQ(px_of(laid(children(nullptr, &OVER, LARGE), c).over.rise), 45 + 34);
}

TEST(MathUnderOver, StretchStackTopShiftUp) {
  const GLAY_MathUnderOver o = laid(children(nullptr, &OVER, STRETCHY)); // max(28, 4 + 6), with no extra
  EXPECT_EQ(px_of(o.over.rise), 45 + 28);
  EXPECT_EQ(px_of(o.box.ascent), 26 + 73);
}

TEST(MathUnderOver, StretchStackGapBelowMin) {
  GLAY_MathConstants c = plain(); // "StretchStackGapBelowMin + the descent of the mover overscript": 25 + 6
  c.stretch_stack_gap_below_min = U(25);
  EXPECT_EQ(px_of(laid(children(nullptr, &OVER, STRETCHY), c).over.rise), 45 + 31);
}

TEST(MathUnderOver, ABaseThatIsBothIsALargeOperator) {
  // "By considering three cases in the following order".
  GLAY_MathUnderOverIn in = children(&UNDER, &OVER, LARGE);
  in.base_stretchy_inline = true;
  EXPECT_EQ(-px_of(laid(in).under.rise), 15 + 40);
  EXPECT_EQ(px_of(laid(in).over.rise), 45 + 30);
}

TEST(MathUnderOver, OverbarVerticalGap) {
  GLAY_MathConstants c = plain();
  c.overbar_vertical_gap = U(21);
  EXPECT_EQ(px_of(laid(children(nullptr, &OVER), c).over.rise), 45 + 21 + 6);
}

TEST(MathUnderOver, OverbarExtraAscender) {
  GLAY_MathConstants c = plain();
  c.overbar_extra_ascender = U(12);
  EXPECT_EQ(px_of(laid(children(nullptr, &OVER), c).box.ascent), 26 + 64 + 12);
}

TEST(MathUnderOver, AccentBaseHeight) {
  // "Or AccentBaseHeight minus the line-ascent of the mover base's margin box if this difference is nonnegative": 58 - 50;
  // "or 0 otherwise". The line-ascent is not the ink's, 45, above which OverShift is counted. The ink of the overscript
  // begins there, 6 below its baseline.
  GLAY_MathConstants c = plain();
  GLAY_MathUnderOverIn in = children(nullptr, &OVER);
  in.accent = true;
  EXPECT_EQ(px_of(laid(in, c).over.rise), 45 + 8 + 6);
  EXPECT_EQ(px_of(laid(in, c).box.ascent), 26 + 59 + 2);
  c.accent_base_height = U(50);
  EXPECT_EQ(px_of(laid(in, c).over.rise), 45 + 6);
  c.accent_base_height = U(41);
  EXPECT_EQ(px_of(laid(in, c).over.rise), 45 + 6);
}

TEST(MathUnderOver, ADeepOverscriptLowersTheDescent) {
  const GLAY_MathBox deep = box(40, 26, 90, 22, 6); // 90 - 64
  EXPECT_EQ(px_of(laid(children(nullptr, &deep)).box.descent), 26);
}

TEST(MathUnderOver, ARealAccentFromItsTablesToItsPlace) {
  // STIX Two Math at 1,000 px: an italic x, 559 wide, under U+0302, which is 0 wide. Its origin is at 559 / 2. The x is
  // lower than AccentBaseHeight, 480: the accent's ink begins at that height, and so its baseline is lower by as much as
  // the ink is above it.
  GLAY_MathFont f;
  GLAY_MathConstants c;
  bool clamped = false;
  ASSERT_EQ(glay__math_font_init(&f, pinned("STIXTwoMath-Regular.otf"), nullptr, 1000, glay_allocator_default(), nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_constants_read(&f, &c, &clamped, nullptr), GLAY_OK);
  const auto glyph = [&](uint32_t character) {
    GLAY_MathGlyph g{};
    bool found = false;
    uint32_t id = 0;
    EXPECT_EQ(glay__math_glyph_for_char(&f, character, false, &found, &id, nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_glyph_read(&f, id, &found, &g, &clamped, nullptr), GLAY_OK);
    EXPECT_TRUE(found);
    return g;
  };
  const GLAY_MathGlyph x = glyph(0x1D465), hat = glyph(0x302);
  const GLAY_MathBox over{hat.advance, hat.ascent, hat.descent, hat.ascent, hat.descent, hat.italic_correction};
  GLAY_MathUnderOverIn in{};
  in.base = {{x.advance, x.ascent, x.descent, x.ascent, x.descent, x.italic_correction}, false};
  in.over = &over;
  in.accent = true;
  const GLAY_MathUnderOver o = laid(in, c);
  EXPECT_LT(px_of(x.ascent), 480);
  EXPECT_LT(px_of(hat.descent), 0);
  EXPECT_EQ(px_of(o.over.rise), 480 + px_of(hat.descent));
  EXPECT_EQ(px_of(o.over.inline_offset), 279.5);
  EXPECT_EQ(px_of(o.box.inline_size), 559);
}

// ---- munderover

TEST(MathUnderOver, BothScriptsTakeTheExtremesOfEither) {
  // "These extrema are calculated by taking the extremum value of the corresponding extrema": the base from -50 to 50, the
  // underscript, 120 wide, from -60 to 60, the overscript, 80 wide, from -40 to 40. So 120, and the offsets from "the new
  // minimum m", -60: 10, 0 and 20. The shifts are those of munder and of mover.
  const GLAY_MathBox under = box(120, 30, 12, 24, 8), over = box(80, 26, 10, 22, 6);
  EXPECT_EQ(all(laid(children(&under, &over))), (std::vector<int64_t>{120 * 64, 92 * 64, 65 * 64, 50 * 64, 64 * 64, 10 * 64, 0, 20 * 64}));
}

TEST(MathUnderOver, HalvesAreRoundedOnceAndHoldEveryChild) {
  // In 1/64 px. A base of 3 and an underscript of 2: 3 wide, the underscript at 1/2, rounded down. A base of 3 and an
  // underscript of 4: 4 wide. A large operator of 2 with an italic correction of 1 and an underscript of 2: from -1.5 to 1,
  // rounded up to 3.
  bool clamped = false;
  const auto u = [&](int64_t v) { return glay_unit_from_raw(v, &clamped); };
  const auto sizes = [&](int base, int italic, int under) {
    const GLAY_MathBox b{u(under), {}, {}, {}, {}, {}};
    GLAY_MathUnderOverIn in{};
    in.base = {{u(base), {}, {}, {}, {}, u(italic)}, true};
    in.under = &b;
    const std::vector<int64_t> v = all(laid(in));
    return std::vector<int64_t>{v[0], v[5], v[6]};
  };
  EXPECT_EQ(sizes(3, 0, 2), (std::vector<int64_t>{3, 0, 0}));
  EXPECT_EQ(sizes(3, 0, 4), (std::vector<int64_t>{4, 0, 0}));
  EXPECT_EQ(sizes(2, 1, 2), (std::vector<int64_t>{3, 0, 0}));
  EXPECT_EQ(sizes(8, 1, 2), (std::vector<int64_t>{8, 0, 2})); // from -4: -1.5 is 2.5 later
  EXPECT_EQ(sizes(2, 3, 5), (std::vector<int64_t>{5, 3, 0})); // -4 to 1 and -1 to 1
}

TEST(MathUnderOver, AnyNumbersAreTheTextsStepsAndSaturate) {
  // Against the text's steps in its own order, in `double`, which holds a half of these numbers exactly. A third of half of
  // the inputs are the ends of the range: each answer is the exact one, brought into the range, and `clamped` is set when
  // that changed one, and only then.
  std::mt19937 rng(44);
  const auto r = [](GLAY_Unit u) -> double { return glay_unit_to_raw(u); };
  const auto floor_of = [](double v) {
    const double t = static_cast<double>(static_cast<int64_t>(v));
    return t > v ? t - 1 : t;
  };
  bool ignored = false;
  int saturated = 0, exact = 0;
  for (int i = 0; i < 20000; i++) {
    const auto any = [&] {
      const uint32_t pick = rng() % 6;
      const int64_t v = i % 2 == 0 || pick > 1 ? static_cast<int64_t>(rng() % 12000) - 3000 : pick ? INT32_MAX : -int64_t{INT32_MAX};
      return glay_unit_from_raw(v, &ignored);
    };
    const auto any_box = [&] { return GLAY_MathBox{any(), any(), any(), any(), any(), any()}; };
    GLAY_MathConstants c{};
    for (GLAY_Unit * k : {&c.lower_limit_baseline_drop_min, &c.lower_limit_gap_min, &c.stretch_stack_bottom_shift_down,
             &c.stretch_stack_gap_above_min, &c.underbar_vertical_gap, &c.underbar_extra_descender, &c.upper_limit_baseline_rise_min,
             &c.upper_limit_gap_min, &c.stretch_stack_top_shift_up, &c.stretch_stack_gap_below_min, &c.overbar_vertical_gap,
             &c.overbar_extra_ascender, &c.accent_base_height}) {
      *k = any();
    }
    const GLAY_MathBox under = any_box(), over = any_box();
    const uint32_t which = rng() % 3, kind = rng() % 4;
    GLAY_MathUnderOverIn in{};
    in.base = {any_box(), (kind & 1) != 0};
    in.base_stretchy_inline = (kind & 2) != 0;
    in.under = which == 1 ? nullptr : &under;
    in.over = which == 2 ? nullptr : &over;
    in.accent = (rng() & 1) != 0;
    in.accent_under = (rng() & 1) != 0;

    const GLAY_MathBox & b = in.base.box;
    const double W = r(b.inline_size), L = in.base.large_op ? r(in.base.box.italic_correction) : 0;
    double hi = W / 2, lo = -W / 2, ascent = r(b.ascent), descent = r(b.descent), drop = 0, rise = 0, extra = 0;
    if (in.under) {
      hi = std::max(hi, r(under.inline_size) / 2 - L / 2);
      lo = std::min(lo, -r(under.inline_size) / 2 - L / 2);
      double shift;
      if (in.base.large_op) {
        shift = std::max(r(c.lower_limit_baseline_drop_min), r(c.lower_limit_gap_min) + r(under.ink_ascent));
      }
      else if (in.base_stretchy_inline) {
        shift = std::max(r(c.stretch_stack_bottom_shift_down), r(c.stretch_stack_gap_above_min) + r(under.ink_ascent));
      }
      else {
        shift = (in.accent_under ? 0 : r(c.underbar_vertical_gap)) + r(under.ink_ascent);
        extra = r(c.underbar_extra_descender);
      }
      drop = r(b.ink_descent) + shift;
      ascent = std::max(ascent, r(under.ascent) - drop);
      descent = std::max(descent, r(under.descent) + drop + extra);
    }
    extra = 0;
    if (in.over) {
      hi = std::max(hi, r(over.inline_size) / 2 + L / 2);
      lo = std::min(lo, -r(over.inline_size) / 2 + L / 2);
      double shift;
      if (in.base.large_op) {
        shift = std::max(r(c.upper_limit_baseline_rise_min), r(c.upper_limit_gap_min) + r(over.ink_descent));
      }
      else if (in.base_stretchy_inline) {
        shift = std::max(r(c.stretch_stack_top_shift_up), r(c.stretch_stack_gap_below_min) + r(over.ink_descent));
      }
      else {
        shift = (in.accent ? std::max(r(c.accent_base_height) - r(b.ascent), 0.0) : r(c.overbar_vertical_gap)) + r(over.ink_descent);
        extra = r(c.overbar_extra_ascender);
      }
      rise = r(b.ink_ascent) + shift;
      ascent = std::max(ascent, r(over.ascent) + rise + extra);
      descent = std::max(descent, r(over.descent) - rise);
    }
    const std::vector<double> want{-floor_of(-std::max(hi - lo, lo - hi)), ascent, descent, drop, rise, floor_of(-lo - W / 2),
        in.under ? floor_of(-lo - r(under.inline_size) / 2 - L / 2) : 0, in.over ? floor_of(-lo - r(over.inline_size) / 2 + L / 2) : 0};
    bool past = false, clamped = false;
    std::vector<int64_t> in_range;
    for (double v : want) {
      past = past || v > INT32_MAX || v < -double{INT32_MAX};
      in_range.push_back(static_cast<int64_t>(std::clamp(v, -double{INT32_MAX}, double{INT32_MAX})));
    }
    GLAY_MathUnderOver o;
    glay__math_under_over(&in, &c, &o, &clamped);
    ASSERT_EQ(all(o), in_range) << i;
    ASSERT_EQ(clamped, past) << i;
    (past ? saturated : exact)++;
  }
  EXPECT_GT(saturated, 5000);
  EXPECT_GT(exact, 10000);
}

TEST(MathUnderOver, RightToLeftIsTheMirrorImage) {
  // The offsets are from the inline-start edge. The large operator's underscript, 16 later than it, is 16 before the right
  // edge of the 100: at 100 - (16 + 60).
  const GLAY_MathUnderOver o = laid(children(&UNDER, nullptr, LARGE));
  bool clamped = false;
  EXPECT_EQ(px_of(glay__math_from_left(o.box.inline_size, o.under.inline_offset, U(60), true, &clamped)), 24);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
