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

// Subscripts, superscripts and mmultiscripts (src/math/scripts.c), worked by hand from MathML Core, whose sentences are
// quoted. Lengths are in px. Unless a test says otherwise the children are
//
//             inline size   ascent   descent   ink ascent   ink descent
//   base          100         50        20         45           15        italic correction 7
//   sub            40         30        12         24            8
//   super          30         26        10         22            6
//
// and the constants are those of plain(), where SubscriptShiftDown and SuperscriptShiftUp decide the shifts.

extern "C" {
#include "../../src/math/scripts_internal.h"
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

const GLAY_MathBox SUB = box(40, 30, 12, 24, 8);
const GLAY_MathBox SUPER = box(30, 26, 10, 22, 6);

GLAY_MathScriptBase a_base(bool large_op = false) {
  return {box(100, 50, 20, 45, 15, 7), large_op, {}, {}};
}

GLAY_MathConstants plain() {
  GLAY_MathConstants c{};
  c.subscript_shift_down = U(25);
  c.subscript_top_max = U(10);
  c.subscript_baseline_drop_min = U(5);
  c.superscript_shift_up = U(40);
  c.superscript_shift_up_cramped = U(33);
  c.superscript_bottom_min = U(12);
  c.superscript_baseline_drop_max = U(20);
  c.sub_superscript_gap_min = U(8);
  c.superscript_bottom_max_with_subscript = U(38);
  c.space_after_script = U(4);
  return c;
}

double px_of(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

GLAY_MathScripts laid(const GLAY_MathScriptBase & base, const GLAY_MathBox * sub, const GLAY_MathBox * super,
    const GLAY_MathConstants & c, bool compact = false) {
  GLAY_MathScripts out;
  bool clamped = false;
  glay__math_sub_sup(&base, sub, super, &c, compact, &out, &clamped);
  EXPECT_FALSE(clamped);
  return out;
}

struct Pair {
  bool pre;
  GLAY_MathBox sub, super;
};

// Everything an element's layout says, in 1/64 px, before saturation.
struct Answer {
  int64_t inline_size = 0, ascent = 0, descent = 0, sub_shift = 0, super_shift = 0, base_offset = 0;
  std::vector<int64_t> sub_offsets, super_offsets;
  std::vector<int64_t> all() const {
    std::vector<int64_t> v{inline_size, ascent, descent, sub_shift, super_shift, base_offset};
    v.insert(v.end(), sub_offsets.begin(), sub_offsets.end());
    v.insert(v.end(), super_offsets.begin(), super_offsets.end());
    return v;
  }
};

Answer multi(const GLAY_MathScriptBase & base, const std::vector<Pair> & pairs, const GLAY_MathConstants & c, bool compact, bool * clamped) {
  GLAY_MathMulti m;
  GLAY_MathScripts s;
  Answer a;
  glay__math_multi_begin(&m, &base, &c, compact);
  for (const Pair & p : pairs) {
    glay__math_multi_measure(&m, p.pre, &p.sub, &p.super);
  }
  glay__math_multi_end(&m, &s, clamped);
  for (const Pair & p : pairs) {
    GLAY_MathPlace sub, super;
    glay__math_multi_place(&m, p.pre, &p.sub, &p.super, &sub, &super, clamped);
    a.sub_offsets.push_back(glay_unit_to_raw(sub.inline_offset));
    EXPECT_EQ(glay_unit_to_raw(sub.rise), glay_unit_to_raw(s.sub.rise)); // one for all pairs
    a.super_offsets.push_back(glay_unit_to_raw(super.inline_offset));
    EXPECT_EQ(glay_unit_to_raw(super.rise), glay_unit_to_raw(s.super.rise));
  }
  a.inline_size = glay_unit_to_raw(s.box.inline_size);
  a.ascent = glay_unit_to_raw(s.box.ascent);
  a.descent = glay_unit_to_raw(s.box.descent);
  a.sub_shift = -glay_unit_to_raw(s.sub.rise);
  a.super_shift = glay_unit_to_raw(s.super.rise);
  a.base_offset = glay_unit_to_raw(s.base.inline_offset);
  return a;
}

// The text's steps for mmultiscripts, one after the other as it lists them, with the readings that scripts.c gives; the
// inline size as both browsers have it, with neither italic correction.
Answer by_the_text(const GLAY_MathScriptBase & base, const std::vector<Pair> & pairs, const GLAY_MathConstants & c, bool compact) {
  const auto r = [](GLAY_Unit u) -> int64_t { return glay_unit_to_raw(u); };
  const int64_t large = base.large_op ? r(base.box.italic_correction) : 0, italic = base.large_op ? 0 : r(base.box.italic_correction);
  const int64_t space = r(c.space_after_script), W = r(base.box.inline_size);
  Answer a;
  a.sub_offsets.resize(pairs.size());
  a.super_offsets.resize(pairs.size());
  for (size_t i = 0; i < pairs.size(); i++) {
    const Pair & p = pairs[i];
    int64_t down = std::max({r(c.subscript_shift_down), r(p.sub.ink_ascent) - r(c.subscript_top_max),
        r(c.subscript_baseline_drop_min) + r(base.box.ink_descent)});
    int64_t up = std::max({r(compact ? c.superscript_shift_up_cramped : c.superscript_shift_up),
        r(c.superscript_bottom_min) + r(p.super.ink_descent), r(base.box.ink_ascent) - r(c.superscript_baseline_drop_max)});
    const auto gap = [&] { return (down - r(p.sub.ink_ascent)) + (up - r(p.super.ink_descent)); };
    if (gap() < r(c.sub_superscript_gap_min)) {
      int64_t delta = r(c.superscript_bottom_max_with_subscript) - (up - r(p.super.ink_descent));
      if (delta > 0) {
        up += std::min(delta, r(c.sub_superscript_gap_min) - gap());
      }
      delta = r(c.sub_superscript_gap_min) - gap();
      if (delta > 0) {
        down += delta;
      }
    }
    a.sub_shift = i ? std::max(a.sub_shift, down) : down;
    a.super_shift = i ? std::max(a.super_shift, up) : up;
  }
  a.ascent = r(base.box.ascent);
  a.descent = r(base.box.descent);
  for (const Pair & p : pairs) {
    a.ascent = std::max({a.ascent, r(p.sub.ascent) - a.sub_shift, r(p.super.ascent) + a.super_shift});
    a.descent = std::max({a.descent, r(p.sub.descent) + a.sub_shift, r(p.super.descent) - a.super_shift});
  }
  int64_t at = 0;
  for (size_t i = 0; i < pairs.size(); i++) {
    if (pairs[i].pre) {
      const int64_t sub = r(pairs[i].sub.inline_size), super = r(pairs[i].super.inline_size), pair = std::max(sub, super);
      at += space;
      a.sub_offsets[i] = at + pair - sub;
      a.super_offsets[i] = at + pair - super;
      at += pair;
    }
  }
  a.base_offset = at;
  at += W;
  a.inline_size = at;
  for (size_t i = 0; i < pairs.size(); i++) {
    if (!pairs[i].pre) {
      const int64_t sub = r(pairs[i].sub.inline_size), super = r(pairs[i].super.inline_size);
      a.sub_offsets[i] = at - large;
      a.super_offsets[i] = at + italic;
      a.inline_size = std::max({a.inline_size, at + sub + space, at + super + space});
      at += std::max(sub, super);
      at += space;
    }
  }
  return a;
}

} // namespace

// ---- msub

TEST(MathScripts, ASubscriptFollowsItsBase) {
  // "The inline size of the math content is the inline size of the msub base's margin box - LargeOpItalicCorrection + the
  // inline size of the msub subscript's margin box + SpaceAfterScript": 100 - 0 + 40 + 4.
  // SubShift = max(25, 24 - 10, 5 + 15) = 25. Ascent max(50, 30 - 25); descent max(20, 12 + 25).
  const GLAY_MathScripts s = laid(a_base(), &SUB, nullptr, plain());
  EXPECT_EQ(px_of(s.box.inline_size), 144);
  EXPECT_EQ(-px_of(s.sub.rise), 25);
  EXPECT_EQ(px_of(s.box.ascent), 50);
  EXPECT_EQ(px_of(s.box.descent), 37);
  EXPECT_EQ(px_of(s.base.inline_offset), 0);
  EXPECT_EQ(px_of(s.sub.inline_offset), 100);
  EXPECT_EQ(px_of(s.super.rise), 0);
  EXPECT_EQ(px_of(s.super.inline_offset), 0);
  // The ink of anything but a token: "in other cases, they just match normal ascent and descent". No italic correction.
  EXPECT_EQ(px_of(s.box.ink_ascent), 50);
  EXPECT_EQ(px_of(s.box.ink_descent), 37);
  EXPECT_EQ(px_of(s.box.italic_correction), 0);
}

TEST(MathScripts, ASubscriptGoesUnderTheOverhangOfALargeOperator) {
  // "The inline offset of the msub subscript is the inline size of the msub base's margin box - LargeOpItalicCorrection":
  // 100 - 7. The text takes the 7 off the inline size too, and no browser does: 100 + 40 + 4.
  const GLAY_MathScripts s = laid(a_base(true), &SUB, nullptr, plain());
  EXPECT_EQ(px_of(s.sub.inline_offset), 93);
  EXPECT_EQ(px_of(s.box.inline_size), 144);
  const GLAY_MathBox empty{};
  EXPECT_EQ(px_of(laid(a_base(true), &empty, nullptr, plain()).box.inline_size), 104);
}

TEST(MathScripts, SubscriptShiftDown) {
  GLAY_MathConstants c = plain(); // "SubShift is the maximum between: SubscriptShiftDown", ...
  c.subscript_shift_down = U(31);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, nullptr, c).sub.rise), 31);
}

TEST(MathScripts, SubscriptTopMax) {
  GLAY_MathConstants c = plain(); // "the ink line-ascent of the subscript's margin box - SubscriptTopMax": 24 - -5
  c.subscript_top_max = U(-5);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, nullptr, c).sub.rise), 29);
}

TEST(MathScripts, SubscriptBaselineDropMin) {
  GLAY_MathConstants c = plain(); // "SubscriptBaselineDropMin + the ink line-descent of the msub base's margin box": 12 + 15
  c.subscript_baseline_drop_min = U(12);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, nullptr, c).sub.rise), 27);
}

TEST(MathScripts, ATallSubscriptRaisesTheAscent) {
  // "The line-ascent of the subscript's margin box - SubShift": 90 - 25, its ink no higher than before.
  const GLAY_MathBox tall = box(40, 90, 12, 24, 8);
  EXPECT_EQ(px_of(laid(a_base(), &tall, nullptr, plain()).box.ascent), 65);
}

// ---- msup

TEST(MathScripts, ASuperscriptFollowsItsBaseAndItsItalicCorrection) {
  // "The inline size of the msup base's margin box + ItalicCorrection + the inline size of the msup superscript's margin
  // box + SpaceAfterScript", but no browser counts the 7: 100 + 30 + 4. SuperShift = max(40, 12 + 6, 45 - 20) = 40.
  // Ascent max(50, 26 + 40); descent max(20, 10 - 40).
  const GLAY_MathScripts s = laid(a_base(), nullptr, &SUPER, plain());
  EXPECT_EQ(px_of(s.box.inline_size), 134);
  EXPECT_EQ(px_of(s.super.inline_offset), 107);
  EXPECT_EQ(px_of(s.super.rise), 40);
  EXPECT_EQ(px_of(s.box.ascent), 66);
  EXPECT_EQ(px_of(s.box.descent), 20);
  EXPECT_EQ(-px_of(s.sub.rise), 0);
  EXPECT_EQ(px_of(s.sub.inline_offset), 0);
}

TEST(MathScripts, ASuperscriptOfALargeOperatorIsNotMovedByItsItalicCorrection) {
  // "ItalicCorrection is the italic correction of the msup base if it is not an embellished operator with the largeop
  // property and 0 otherwise."
  const GLAY_MathScripts s = laid(a_base(true), nullptr, &SUPER, plain());
  EXPECT_EQ(px_of(s.super.inline_offset), 100);
  EXPECT_EQ(px_of(s.box.inline_size), 134);
}

TEST(MathScripts, SuperscriptShiftUp) {
  GLAY_MathConstants c = plain();
  c.superscript_shift_up = U(47);
  EXPECT_EQ(px_of(laid(a_base(), nullptr, &SUPER, c).super.rise), 47);
}

TEST(MathScripts, SuperscriptShiftUpCramped) {
  // "The value SuperscriptShiftUpCramped if the element has a computed math-shift property equal to compact, or
  // SuperscriptShiftUp otherwise."
  const GLAY_MathScripts s = laid(a_base(), nullptr, &SUPER, plain(), true);
  EXPECT_EQ(px_of(s.super.rise), 33);
  EXPECT_EQ(px_of(s.box.ascent), 59);
}

TEST(MathScripts, SuperscriptBottomMin) {
  GLAY_MathConstants c = plain(); // "SuperscriptBottomMin + the ink line-descent of the superscript's margin box": 36 + 6
  c.superscript_bottom_min = U(36);
  EXPECT_EQ(px_of(laid(a_base(), nullptr, &SUPER, c).super.rise), 42);
}

TEST(MathScripts, SuperscriptBaselineDropMax) {
  GLAY_MathConstants c = plain(); // "The ink line-ascent of the msup base's margin box - SuperscriptBaselineDropMax": 45 - 2
  c.superscript_baseline_drop_max = U(2);
  EXPECT_EQ(px_of(laid(a_base(), nullptr, &SUPER, c).super.rise), 43);
}

TEST(MathScripts, ADeepSuperscriptLowersTheDescent) {
  // "The line-descent of the superscript's margin box - SuperShift": 70 - 40, its ink no lower than before.
  const GLAY_MathBox deep = box(30, 26, 70, 22, 6);
  EXPECT_EQ(px_of(laid(a_base(), nullptr, &deep, plain()).box.descent), 30);
}

TEST(MathScripts, SpaceAfterScript) {
  GLAY_MathConstants c = plain();
  c.space_after_script = U(9);
  EXPECT_EQ(px_of(laid(a_base(), &SUB, nullptr, c).box.inline_size), 149);
  EXPECT_EQ(px_of(laid(a_base(), nullptr, &SUPER, c).box.inline_size), 139);
  EXPECT_EQ(px_of(laid(a_base(), &SUB, &SUPER, c).box.inline_size), 149);
}

// ---- msubsup

TEST(MathScripts, BothScriptsTakeTheGreaterSize) {
  // "The maximum between the [...] inline size of the math content calculated in" msub, 144, and msup, 134; and the same of
  // the ascents, 50 and 66, and the descents, 37 and 20. The gap is (25 - 24) + (40 - 6) = 35, more than 8.
  const GLAY_MathScripts s = laid(a_base(), &SUB, &SUPER, plain());
  EXPECT_EQ(px_of(s.box.inline_size), 144);
  EXPECT_EQ(px_of(s.box.ascent), 66);
  EXPECT_EQ(px_of(s.box.descent), 37);
  EXPECT_EQ(-px_of(s.sub.rise), 25);
  EXPECT_EQ(px_of(s.super.rise), 40);
  EXPECT_EQ(px_of(s.sub.inline_offset), 100);
  EXPECT_EQ(px_of(s.super.inline_offset), 107);
  // A superscript of 45 is wider than the subscript: 100 + 45 + 4.
  const GLAY_MathBox wide = box(45, 26, 10, 22, 6);
  EXPECT_EQ(px_of(laid(a_base(), &SUB, &wide, plain()).box.inline_size), 149);
}

TEST(MathScripts, SubSuperscriptGapMin) {
  // "If SubSuperGap is not at least SubSuperscriptGapMin": 35 is, 50 is 15 short. The superscript's bottom, at 40 - 6 = 34,
  // may rise to 38, which is 4; the subscript sinks by the other 11.
  GLAY_MathConstants c = plain();
  c.sub_superscript_gap_min = U(35);
  EXPECT_EQ(px_of(laid(a_base(), &SUB, &SUPER, c).super.rise), 40);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, &SUPER, c).sub.rise), 25);
  c.sub_superscript_gap_min = U(50);
  const GLAY_MathScripts s = laid(a_base(), &SUB, &SUPER, c);
  EXPECT_EQ(px_of(s.super.rise), 44);
  EXPECT_EQ(-px_of(s.sub.rise), 36);
  // "using the adjusted values": 26 + 44 and 12 + 36.
  EXPECT_EQ(px_of(s.box.ascent), 70);
  EXPECT_EQ(px_of(s.box.descent), 48);
}

TEST(MathScripts, SuperscriptBottomMaxWithSubscript) {
  // "Let D be SuperscriptBottomMaxWithSubscript - (SuperShift - the ink line-descent of the msubsup superscript's margin
  // box). If D > 0 then set D to the minimum between D [and] SubSuperscriptGapMin - SubSuperGap and increase SuperShift".
  GLAY_MathConstants c = plain();
  c.sub_superscript_gap_min = U(50);
  c.superscript_bottom_max_with_subscript = U(60); // D = 26, of which the 15 that are missing are enough
  EXPECT_EQ(px_of(laid(a_base(), &SUB, &SUPER, c).super.rise), 55);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, &SUPER, c).sub.rise), 25);
  c.superscript_bottom_max_with_subscript = U(30); // D = -4: the superscript is higher already, and is not lowered
  EXPECT_EQ(px_of(laid(a_base(), &SUB, &SUPER, c).super.rise), 40);
  EXPECT_EQ(-px_of(laid(a_base(), &SUB, &SUPER, c).sub.rise), 40);
}

TEST(MathScripts, ARealFontFromItsTablesToItsPlaces) {
  // STIX Two Math at 1,000 px: an italic f (glyph 3331, 577 wide, italic correction 20) with x (559 wide) below and 2 (495
  // wide) above, at one size. Constants: SubscriptShiftDown 210, SubscriptTopMax 368, SubscriptBaselineDropMin 160,
  // SuperscriptShiftUp 360, SuperscriptBottomMin 120, SuperscriptBaselineDropMax 230, SubSuperscriptGapMin 150,
  // SuperscriptBottomMaxWithSubscript 380, SpaceAfterScript 40.
  GLAY_MathFont f;
  GLAY_MathConstants c;
  bool clamped = false;
  ASSERT_EQ(glay__math_font_init(&f, pinned("STIXTwoMath-Regular.otf"), nullptr, 1000, glay_allocator_default(), nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_constants_read(&f, &c, &clamped, nullptr), GLAY_OK);
  const auto glyph = [&](uint32_t character, GLAY_MathGlyph * g) {
    bool found = false;
    uint32_t id = 0;
    EXPECT_EQ(glay__math_glyph_for_char(&f, character, false, &found, &id, nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_glyph_read(&f, id, &found, g, &clamped, nullptr), GLAY_OK);
    EXPECT_TRUE(found);
    return GLAY_MathBox{g->advance, g->ascent, g->descent, g->ascent, g->descent, g->italic_correction};
  };
  GLAY_MathGlyph g;
  const GLAY_MathBox sub = glyph(0x1D465, &g), super = glyph('2', &g);
  GLAY_MathScriptBase base{glyph(0x1D453, &g), false, {}, {}};
  const double base_up = px_of(base.box.ascent), base_down = px_of(base.box.descent), sub_up = px_of(sub.ascent);
  EXPECT_EQ(base_up, 711);
  EXPECT_EQ(base_down, 225);
  EXPECT_EQ(sub_up, 479);
  const GLAY_MathScripts s = laid(base, &sub, &super, c);
  EXPECT_EQ(px_of(s.sub.inline_offset), 577);
  EXPECT_EQ(px_of(s.super.inline_offset), 597);
  EXPECT_EQ(px_of(s.box.inline_size), 1176); // 577 + max(559, 495) + 40
  EXPECT_EQ(-px_of(s.sub.rise), 385);   // max(210, 479 - 368, 160 + 225)
  EXPECT_EQ(px_of(s.super.rise), 481); // max(360, 120, 711 - 230); the gap, (385 - 479) + 481, is more than 150
}

// ---- mmultiscripts

TEST(MathScripts, PrescriptsAndPostscripts) {
  // Prescripts (sub 10, super 25), (35, 15); postscripts (40, 30), (20, 50). SpaceAfterScript 4, italic correction 7.
  //
  // Before the base, "increment inline-offset by SpaceAfterScript", then "place the subscript at inline-start position
  // inline-offset + pair-inline-size - the inline size of the subscript's margin box":
  //   4, pair 25: sub 4 + 25 - 10 = 19, super 4; 29 + 4 = 33, pair 35: sub 33, super 33 + 35 - 15 = 53; the base at 68.
  // After it, from 168: "the subscript at inline-start position inline-offset - LargeOpItalicCorrection", "the superscript
  // at inline-start position inline-offset + ItalicCorrection": sub 168, super 175; 168 + 40 + 4 = 212: sub 212, super 219.
  // The inline size is the greatest end with its space, the 7 not counted: 168 + 40, 168 + 30, 212 + 20, 212 + 50, so 262 + 4.
  const std::vector<Pair> pairs{{false, box(40, 30, 12, 24, 8), box(30, 26, 10, 22, 6)}, {true, box(10, 30, 12, 24, 8), box(25, 26, 10, 22, 6)},
      {false, box(20, 30, 12, 24, 8), box(50, 26, 10, 22, 6)}, {true, box(35, 30, 12, 24, 8), box(15, 26, 10, 22, 6)}};
  const auto px64 = [](std::vector<int64_t> v) {
    for (int64_t & x : v) {
      x *= 64;
    }
    return v;
  };
  bool clamped = false;
  Answer a = multi(a_base(), pairs, plain(), false, &clamped);
  EXPECT_EQ(a.base_offset, 68 * 64);
  EXPECT_EQ(a.sub_offsets, px64({168, 19, 212, 33}));
  EXPECT_EQ(a.super_offsets, px64({175, 4, 219, 53}));
  EXPECT_EQ(a.inline_size, 266 * 64);
  EXPECT_EQ(a.sub_shift, 25 * 64);
  EXPECT_EQ(a.super_shift, 40 * 64);
  // A large operator: subscripts 7 earlier and superscripts not later. The greatest end is 212 + 50.
  a = multi(a_base(true), pairs, plain(), false, &clamped);
  EXPECT_EQ(a.sub_offsets, px64({161, 19, 205, 33}));
  EXPECT_EQ(a.super_offsets, px64({168, 4, 212, 53}));
  EXPECT_EQ(a.inline_size, 266 * 64);
  EXPECT_FALSE(clamped);
}

TEST(MathScripts, EveryPairHasTheGreatestShift) {
  // "SubShift (respectively SuperShift) is calculated by taking the maximum of all subshifts (respectively supershifts) of
  // each subscript/superscript pair", the prescripts among them. The second postscript's subscript, its ink 40 high, needs
  // 40 - 10 = 30; the prescript's superscript, its ink 35 deep, needs 12 + 35 = 47.
  const std::vector<Pair> pairs{{false, SUB, SUPER}, {false, box(40, 44, 12, 40, 8), SUPER}, {true, SUB, box(30, 26, 38, 22, 35)}};
  bool clamped = false;
  const Answer a = multi(a_base(), pairs, plain(), false, &clamped);
  EXPECT_EQ(a.sub_shift, 30 * 64);
  EXPECT_EQ(a.super_shift, 47 * 64);
  EXPECT_EQ(a.ascent, (26 + 47) * 64);
  EXPECT_EQ(a.descent, (12 + 30) * 64);
}

TEST(MathScripts, NoScriptsAreTheBaseAlone) {
  // A valid mmultiscripts may have empty lists. Nothing says what its shifts are then, and nothing is shifted.
  bool clamped = false;
  const Answer a = multi(a_base(), {}, plain(), false, &clamped);
  EXPECT_EQ(a.all(), (std::vector<int64_t>{100 * 64, 50 * 64, 20 * 64, 0, 0, 0}));
  // Prescripts alone: "set inline-size to inline-offset" at the base's end, 4 + 40 + 100.
  const Answer p = multi(a_base(), {{true, SUB, SUPER}}, plain(), false, &clamped);
  EXPECT_EQ(p.inline_size, 144 * 64);
  EXPECT_EQ(p.base_offset, 44 * 64);
}

TEST(MathScripts, OnePairOfPostscriptsIsMsubsup) {
  // "An <mmultiscripts> with only one subscript/superscript pair of mmultiscripts postscripts is laid out the same as a
  // <msubsup> with the same in-flow children." The numbers are BothScriptsTakeTheGreaterSize's, then any others.
  bool clamped = false;
  EXPECT_EQ(multi(a_base(), {{false, SUB, SUPER}}, plain(), false, &clamped).all(),
      (std::vector<int64_t>{144 * 64, 66 * 64, 37 * 64, 25 * 64, 40 * 64, 0, 100 * 64, 107 * 64}));
  std::mt19937 rng(84);
  const auto any = [&](int least, int most) { return glay_unit_from_raw(std::uniform_int_distribution<int>(least, most)(rng), &clamped); };
  const auto any_box = [&] { return GLAY_MathBox{any(0, 9000), any(-900, 9000), any(-900, 9000), any(-900, 9000), any(-900, 9000), any(0, 900)}; };
  for (int i = 0; i < 5000; i++) {
    const GLAY_MathScriptBase base{any_box(), i % 3 == 0, {}, {}};
    const GLAY_MathBox sub = any_box(), super = any_box();
    GLAY_MathConstants c{};
    for (GLAY_Unit * k : {&c.subscript_shift_down, &c.subscript_top_max, &c.subscript_baseline_drop_min, &c.superscript_shift_up,
             &c.superscript_shift_up_cramped, &c.superscript_bottom_min, &c.superscript_baseline_drop_max, &c.sub_superscript_gap_min,
             &c.superscript_bottom_max_with_subscript, &c.space_after_script}) {
      *k = any(0, 5000);
    }
    const bool compact = i % 2 == 0;
    const GLAY_MathScripts s = laid(base, &sub, &super, c, compact);
    std::vector<int64_t> want;
    for (GLAY_Unit u : {s.box.inline_size, s.box.ascent, s.box.descent, glay_unit_neg(s.sub.rise), s.super.rise, s.base.inline_offset, s.sub.inline_offset, s.super.inline_offset}) {
      want.push_back(glay_unit_to_raw(u));
    }
    ASSERT_EQ(multi(base, {{false, sub, super}}, c, compact, &clamped).all(), want) << i;
  }
}

TEST(MathScripts, AnyNumbersAreTheTextsStepsAndSaturate) {
  // Against by_the_text(), which takes the steps in the text's order over whole lists. A third of the numbers are the ends of
  // the range, as a damaged font or a hostile style can make them: each answer is the exact one, brought into the range, and
  // `clamped` is set when that changed one, and only then.
  std::mt19937 rng(4);
  bool ignored = false;
  int saturated = 0, exact = 0;
  for (int i = 0; i < 20000; i++) {
    const bool wild = i % 2;
    const auto any = [&] {
      const uint32_t pick = rng() % 6;
      const int64_t v = !wild || pick > 1 ? static_cast<int64_t>(rng() % 12000) - 3000 : pick ? INT32_MAX : -int64_t{INT32_MAX};
      return glay_unit_from_raw(v, &ignored);
    };
    const auto any_box = [&] { return GLAY_MathBox{any(), any(), any(), any(), any(), any()}; };
    GLAY_MathConstants c{};
    for (GLAY_Unit * k : {&c.subscript_shift_down, &c.subscript_top_max, &c.subscript_baseline_drop_min, &c.superscript_shift_up,
             &c.superscript_shift_up_cramped, &c.superscript_bottom_min, &c.superscript_baseline_drop_max, &c.sub_superscript_gap_min,
             &c.superscript_bottom_max_with_subscript, &c.space_after_script}) {
      *k = any();
    }
    const GLAY_MathScriptBase base{any_box(), (rng() & 1) != 0, {}, {}};
    std::vector<Pair> pairs;
    for (uint32_t n = rng() % 5; n; n--) {
      pairs.push_back({(rng() & 1) != 0, any_box(), any_box()});
    }
    const bool compact = (rng() & 1) != 0;
    std::vector<int64_t> want = by_the_text(base, pairs, c, compact).all();
    bool past = false, clamped = false;
    for (int64_t & v : want) {
      past = past || v > INT32_MAX || v < -int64_t{INT32_MAX};
      v = std::clamp<int64_t>(v, -int64_t{INT32_MAX}, INT32_MAX);
    }
    ASSERT_EQ(multi(base, pairs, c, compact, &clamped).all(), want) << i;
    ASSERT_EQ(clamped, past) << i;
    (past ? saturated : exact)++;
  }
  EXPECT_GT(saturated, 5000);
  EXPECT_GT(exact, 10000);
}

TEST(MathScripts, AMillionPairsAreOnePassEach) {
  // 1 px each and no space: the state is of one size, and a step that looked back at the pairs before it would not end.
  GLAY_MathConstants c = plain();
  c.space_after_script = U(0);
  const GLAY_MathBox one = box(1, 1, 0, 1, 0);
  const int pairs = 1000000;
  GLAY_MathScriptBase base = a_base();
  GLAY_MathMulti m;
  GLAY_MathScripts s;
  GLAY_MathPlace sub{}, super{};
  bool clamped = false;
  glay__math_multi_begin(&m, &base, &c, false);
  for (int i = 0; i < pairs; i++) {
    glay__math_multi_measure(&m, i % 2, &one, &one);
  }
  glay__math_multi_end(&m, &s, &clamped);
  for (int i = 0; i < pairs; i++) {
    glay__math_multi_place(&m, i % 2, &one, &one, &sub, &super, &clamped);
    if (i == pairs - 2) { // the last postscripts
      EXPECT_EQ(px_of(sub.inline_offset), 500000 + 100 + 499999);
      EXPECT_EQ(px_of(super.inline_offset), 500000 + 100 + 499999 + 7);
    }
  }
  EXPECT_EQ(px_of(sub.inline_offset), 499999); // the last prescripts, which end at the base
  EXPECT_EQ(px_of(s.base.inline_offset), 500000);
  EXPECT_EQ(px_of(s.box.inline_size), 1000000 + 100);
  EXPECT_FALSE(clamped);
}

TEST(MathScripts, RightToLeftIsTheMirrorImage) {
  // "The inline offset of a child box is the line-left offset if the CSS property direction is ltr and is the inline size of
  // the box - (line-left offset + inline size of the child box) otherwise." In the 144 of BothScriptsTakeTheGreaterSize the
  // base is at 144 - 100, the subscript at 144 - (100 + 40), the superscript at 144 - (107 + 30).
  const GLAY_MathScripts s = laid(a_base(), &SUB, &SUPER, plain());
  bool clamped = false;
  EXPECT_EQ(px_of(glay__math_from_left(s.box.inline_size, s.base.inline_offset, U(100), true, &clamped)), 44);
  EXPECT_EQ(px_of(glay__math_from_left(s.box.inline_size, s.sub.inline_offset, U(40), true, &clamped)), 4);
  EXPECT_EQ(px_of(glay__math_from_left(s.box.inline_size, s.super.inline_offset, U(30), true, &clamped)), 7);
  EXPECT_EQ(px_of(glay__math_from_left(s.box.inline_size, s.super.inline_offset, U(30), false, &clamped)), 107);
  EXPECT_FALSE(clamped);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
