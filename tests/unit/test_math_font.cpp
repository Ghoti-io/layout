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

// What MathML Core takes from a font (src/math/font.c). The values are worked by hand from the fonts' own numbers, which
// fontTools prints: at 1,000 px a font of 1,000 units to the em has one unit to the pixel. The fonts are STIX Two Math and
// the web-platform-tests' math fonts, each of which has one large value (tools/math-fonts/FONTS), and fonts made here.

extern "C" {
#include "../../src/math/font_internal.h"
}

#include "../math_fonts.h"
#include "../test_helpers.h"

#include <cmath>
#include <limits>

using namespace math_fonts;

namespace {

GLAY_MathFont at(const GFNT_Face * face, double size, const GLAY_Allocator * a = nullptr) {
  GLAY_MathFont f;
  EXPECT_EQ(glay__math_font_init(&f, face, nullptr, size, a ? a : glay_allocator_default(), nullptr), GLAY_OK);
  return f;
}

GLAY_MathConstants constants_of(const GFNT_Face * face, double size) {
  GLAY_MathFont f = at(face, size);
  GLAY_MathConstants c;
  bool clamped = false;
  EXPECT_EQ(glay__math_constants_read(&f, &c, &clamped, nullptr), GLAY_OK);
  EXPECT_FALSE(clamped);
  return c;
}

int32_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

// Every length of the constants with its place in the MATH table, by hand from the table's list in OpenType 1.9.
struct Member {
  const char * name;
  GLAY_Unit GLAY_MathConstants::*member;
  GFNT_MathConstant which;
};
#define M(member, which) {#member, &GLAY_MathConstants::member, GFNT_MATH_##which}
const Member members[] = {
    M(display_operator_min_height, DISPLAY_OPERATOR_MIN_HEIGHT),
    M(axis_height, AXIS_HEIGHT),
    M(accent_base_height, ACCENT_BASE_HEIGHT),
    M(subscript_shift_down, SUBSCRIPT_SHIFT_DOWN),
    M(subscript_top_max, SUBSCRIPT_TOP_MAX),
    M(subscript_baseline_drop_min, SUBSCRIPT_BASELINE_DROP_MIN),
    M(superscript_shift_up, SUPERSCRIPT_SHIFT_UP),
    M(superscript_shift_up_cramped, SUPERSCRIPT_SHIFT_UP_CRAMPED),
    M(superscript_bottom_min, SUPERSCRIPT_BOTTOM_MIN),
    M(superscript_baseline_drop_max, SUPERSCRIPT_BASELINE_DROP_MAX),
    M(sub_superscript_gap_min, SUB_SUPERSCRIPT_GAP_MIN),
    M(superscript_bottom_max_with_subscript, SUPERSCRIPT_BOTTOM_MAX_WITH_SUBSCRIPT),
    M(space_after_script, SPACE_AFTER_SCRIPT),
    M(upper_limit_gap_min, UPPER_LIMIT_GAP_MIN),
    M(upper_limit_baseline_rise_min, UPPER_LIMIT_BASELINE_RISE_MIN),
    M(lower_limit_gap_min, LOWER_LIMIT_GAP_MIN),
    M(lower_limit_baseline_drop_min, LOWER_LIMIT_BASELINE_DROP_MIN),
    M(stack_top_shift_up, STACK_TOP_SHIFT_UP),
    M(stack_top_display_style_shift_up, STACK_TOP_DISPLAY_STYLE_SHIFT_UP),
    M(stack_bottom_shift_down, STACK_BOTTOM_SHIFT_DOWN),
    M(stack_bottom_display_style_shift_down, STACK_BOTTOM_DISPLAY_STYLE_SHIFT_DOWN),
    M(stack_gap_min, STACK_GAP_MIN),
    M(stack_display_style_gap_min, STACK_DISPLAY_STYLE_GAP_MIN),
    M(stretch_stack_top_shift_up, STRETCH_STACK_TOP_SHIFT_UP),
    M(stretch_stack_bottom_shift_down, STRETCH_STACK_BOTTOM_SHIFT_DOWN),
    M(stretch_stack_gap_above_min, STRETCH_STACK_GAP_ABOVE_MIN),
    M(stretch_stack_gap_below_min, STRETCH_STACK_GAP_BELOW_MIN),
    M(fraction_numerator_shift_up, FRACTION_NUMERATOR_SHIFT_UP),
    M(fraction_numerator_display_style_shift_up, FRACTION_NUMERATOR_DISPLAY_STYLE_SHIFT_UP),
    M(fraction_denominator_shift_down, FRACTION_DENOMINATOR_SHIFT_DOWN),
    M(fraction_denominator_display_style_shift_down, FRACTION_DENOMINATOR_DISPLAY_STYLE_SHIFT_DOWN),
    M(fraction_numerator_gap_min, FRACTION_NUMERATOR_GAP_MIN),
    M(fraction_num_display_style_gap_min, FRACTION_NUM_DISPLAY_STYLE_GAP_MIN),
    M(fraction_rule_thickness, FRACTION_RULE_THICKNESS),
    M(fraction_denominator_gap_min, FRACTION_DENOMINATOR_GAP_MIN),
    M(fraction_denom_display_style_gap_min, FRACTION_DENOM_DISPLAY_STYLE_GAP_MIN),
    M(overbar_vertical_gap, OVERBAR_VERTICAL_GAP),
    M(overbar_extra_ascender, OVERBAR_EXTRA_ASCENDER),
    M(underbar_vertical_gap, UNDERBAR_VERTICAL_GAP),
    M(underbar_extra_descender, UNDERBAR_EXTRA_DESCENDER),
    M(radical_vertical_gap, RADICAL_VERTICAL_GAP),
    M(radical_display_style_vertical_gap, RADICAL_DISPLAY_STYLE_VERTICAL_GAP),
    M(radical_rule_thickness, RADICAL_RULE_THICKNESS),
    M(radical_extra_ascender, RADICAL_EXTRA_ASCENDER),
    M(radical_kern_before_degree, RADICAL_KERN_BEFORE_DEGREE),
    M(radical_kern_after_degree, RADICAL_KERN_AFTER_DEGREE),
};
#undef M

Font with_constants() {
  Font f;
  f.math = true;
  for (int i = 0; i < GFNT_MATH_CONSTANT_COUNT; i++) {
    f.constants.push_back(100 + i);
  }
  return f;
}

} // namespace

TEST(MathFont, ARoundedValueIsTheNearestHalfAwayFromZero) {
  // In 1/64 px: one unit of 1,000 at 7.8125 px is 0.0078125 px, half of one; at 10 px, 0.64 of one.
  Face face(Font{}.file());
  GLAY_MathFont f = at(face.face, 7.8125);
  bool clamped = false;
  EXPECT_EQ(raw(glay__math_scale(&f, 1, &clamped)), 1);
  EXPECT_EQ(raw(glay__math_scale(&f, -1, &clamped)), -1);
  EXPECT_EQ(raw(glay__math_scale(&f, 3, &clamped)), 2);  // 1.5
  EXPECT_EQ(raw(glay__math_scale(&f, 0, &clamped)), 0);
  f = at(face.face, 10);
  EXPECT_EQ(raw(glay__math_scale(&f, 1, &clamped)), 1);  // 0.64
  EXPECT_EQ(raw(glay__math_scale(&f, 2, &clamped)), 1);  // 1.28
  EXPECT_EQ(raw(glay__math_scale(&f, -2, &clamped)), -1);
  EXPECT_FALSE(clamped);
}

TEST(MathFont, AFontNeedsAFaceAndAFiniteSize) {
  Face face(Font{}.file());
  const GLAY_Allocator * a = glay_allocator_default();
  GLAY_MathFont f;
  GLAY_Error e;
  EXPECT_EQ(glay__math_font_init(&f, nullptr, nullptr, 10, a, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "face");
  EXPECT_EQ(glay__math_font_init(&f, face.face, nullptr, 10, nullptr, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "allocator");
  for (double size : {-1.0, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_EQ(glay__math_font_init(&f, face.face, nullptr, size, a, &e), GLAY_ERR_INVALID);
    EXPECT_STREQ(e.field, "font-size");
  }
  EXPECT_EQ(glay__math_font_init(&f, face.face, nullptr, 0, a, &e), GLAY_OK);
}

TEST(MathFont, StixsConstantsAreItsTables) {
  const GLAY_MathConstants c = constants_of(pinned("STIXTwoMath-Regular.otf"), 1000);
  // MathConstants as fontTools prints it, from displayOperatorMinHeight; what Core does not use is apart, by name.
  const std::map<GFNT_MathConstant, int> unused = {{GFNT_MATH_MATH_LEADING, 150}, {GFNT_MATH_FLATTENED_ACCENT_BASE_HEIGHT, 656},
      {GFNT_MATH_SKEWED_FRACTION_HORIZONTAL_GAP, 350}, {GFNT_MATH_SKEWED_FRACTION_VERTICAL_GAP, 68},
      {GFNT_MATH_OVERBAR_RULE_THICKNESS, 68}, {GFNT_MATH_UNDERBAR_RULE_THICKNESS, 68}};
  const int table[] = {1800, 150, 258, 480, 656, 210, 368, 160, 360, 252, 120, 230, 150, 380, 40, 135, 300, 135, 670, 470, 780, 385,
      690, 150, 300, 800, 590, 68, 68, 585, 640, 585, 640, 68, 150, 68, 68, 150, 350, 68, 175, 68, 68, 175, 68, 68, 85, 170, 68, 78,
      65, -335};
  ASSERT_EQ(std::size(table) + 4, static_cast<size_t>(GFNT_MATH_CONSTANT_COUNT));
  // MathML 4 breaks lines and Core does not.
  EXPECT_EQ(raw(c.math_leading), px(150));
  size_t seen = unused.size();
  for (const Member & m : members) {
    EXPECT_EQ(raw(c.*m.member), px(table[m.which - GFNT_MATH_DISPLAY_OPERATOR_MIN_HEIGHT])) << m.name;
    EXPECT_EQ(unused.count(m.which), 0u) << m.name;
    seen++;
  }
  EXPECT_EQ(seen, std::size(table));
  EXPECT_EQ(c.script_percent_scale_down, 7000);
  EXPECT_EQ(c.script_script_percent_scale_down, 5500);
  EXPECT_EQ(c.radical_degree_bottom_raise_percent, 5500);
  EXPECT_EQ(raw(c.default_rule_thickness), px(51)); // post.underlineThickness
}

TEST(MathFont, EachConstantIsReadFromItsOwnEntry) {
  const Face face(with_constants().file());
  const GLAY_MathConstants c = constants_of(face.face, 1000);
  for (const Member & m : members) {
    EXPECT_EQ(raw(c.*m.member), px(100 + m.which)) << m.name;
  }
  EXPECT_EQ(c.script_percent_scale_down, 10000);
  EXPECT_EQ(c.script_script_percent_scale_down, 10100);
  EXPECT_EQ(c.radical_degree_bottom_raise_percent, 15500);
}

TEST(MathFont, TheWebPlatformTestsFontsGiveTheirOneValue) {
  EXPECT_EQ(raw(constants_of(pinned("axisheight5000-verticalarrow14000.woff"), 1000).axis_height), px(5000));
  EXPECT_EQ(raw(constants_of(pinned("fraction-rulethickness10000.woff"), 1000).fraction_rule_thickness), px(10000));
  EXPECT_EQ(raw(constants_of(pinned("radical-kernbeforedegree4000-rulethickness1000.woff"), 1000).radical_kern_before_degree),
      px(4000));
  EXPECT_EQ(raw(constants_of(pinned("scripts-spaceafterscript3000.woff"), 1000).space_after_script), px(3000));
  EXPECT_EQ(raw(constants_of(pinned("largeop-displayoperatorminheight7000-2AFF-italiccorrection5000.woff"), 1000)
                    .display_operator_min_height), px(7000));
  // A zero in the table is its value, and not a reason for the fallback (half of an x-height, here 0 too, and 4 rules)...
  const GLAY_MathConstants zero = constants_of(pinned("stretchy.woff"), 1000);
  EXPECT_EQ(raw(zero.superscript_shift_up), 0); // OS/2.ySuperscriptYOffset is 576
  // ... but in the script percentages: "or 0.71 if ... is null or not available".
  const GLAY_MathConstants null = constants_of(pinned("scriptpercentscaledown0-scriptscriptpercentscaledown40.woff"), 1000);
  EXPECT_EQ(null.script_percent_scale_down, 7100);
  EXPECT_EQ(null.script_script_percent_scale_down, 4000);
}

TEST(MathFont, AFontWithoutATableHasTheTextsFallbacks) {
  // sxHeight 500, ySubscriptYOffset 168, ySuperscriptYOffset 576, underlineThickness 50, at 720 px: a unit is 0.72 px.
  const GLAY_MathConstants c = constants_of(pinned("xheight500.woff"), 720);
  std::map<std::string, int32_t> want = {
      {"axis_height", px(180)},                             // half of 360
      {"accent_base_height", px(360)},                      // the x-height
      {"subscript_shift_down", 7741},                       // 120.96 px, 7741.44 of 1/64
      {"subscript_top_max", px(288)},                       // 4/5 of 360
      {"superscript_shift_up", 26542},                      // 414.72 px, 26542.08 of 1/64
      {"superscript_bottom_min", px(90)},                   // 1/4 of 360
      {"sub_superscript_gap_min", px(144)},                 // 4 rules of 36
      {"superscript_bottom_max_with_subscript", px(288)},   // 4/5 of 360
      {"space_after_script", px(30)},                       // 1/24em
      {"stack_gap_min", px(108)},                           // 3 rules
      {"stack_display_style_gap_min", px(252)},             // 7 rules
      {"fraction_numerator_gap_min", px(36)},
      {"fraction_num_display_style_gap_min", px(108)},
      {"fraction_rule_thickness", px(36)},
      {"fraction_denominator_gap_min", px(36)},
      {"fraction_denom_display_style_gap_min", px(108)},
      {"overbar_vertical_gap", px(108)},
      {"overbar_extra_ascender", px(36)},
      {"underbar_vertical_gap", px(108)},
      {"underbar_extra_descender", px(36)},
      {"radical_vertical_gap", px(45)},                     // 1 1/4 rules
      {"radical_display_style_vertical_gap", px(126)},      // a rule and 1/4 of 360
      {"radical_rule_thickness", px(36)},
      {"radical_extra_ascender", px(36)},
      {"radical_kern_before_degree", px(200)},              // 5/18em
      {"radical_kern_after_degree", px(-400)},              // -10/18em
  };
  for (const Member & m : members) {
    EXPECT_EQ(raw(c.*m.member), want.count(m.name) ? want[m.name] : 0) << m.name;
  }
  EXPECT_EQ(c.script_percent_scale_down, 7100);
  EXPECT_EQ(c.script_script_percent_scale_down, 5041);
  EXPECT_EQ(c.radical_degree_bottom_raise_percent, 6000);
  EXPECT_EQ(raw(c.math_leading), 0);
}

TEST(MathFont, AFallbackIsRoundedOnce) {
  // At 10 px a rule is 32 of 1/64 px; 5/18em is 177.78, 10/18em 355.56, 1/24em 26.67, and a rule at 0.3 px is 0.96.
  const GFNT_Face * face = pinned("xheight500.woff");
  const GLAY_MathConstants c = constants_of(face, 10);
  EXPECT_EQ(raw(c.radical_vertical_gap), 40);
  EXPECT_EQ(raw(c.radical_kern_before_degree), 178);
  EXPECT_EQ(raw(c.radical_kern_after_degree), -356);
  EXPECT_EQ(raw(c.space_after_script), 27);
  // 0.6 px: the rule is 1.92, so 2; 7 of them are 13.44, so 13 and not 14.
  EXPECT_EQ(raw(constants_of(face, 0.6).stack_display_style_gap_min), 13);
}

TEST(MathFont, TheXHeightIsTheOneExHas) {
  // No OS/2: the height of the "o" (400 above the baseline, 10 below it), as the `ex` unit; no post: no rule.
  Font f;
  f.add(500, -10, 410, 'o');
  const Face o(f.file());
  GLAY_MathConstants c = constants_of(o.face, 1000);
  EXPECT_EQ(raw(c.accent_base_height), px(400));
  EXPECT_EQ(raw(c.axis_height), px(200));
  EXPECT_EQ(raw(c.default_rule_thickness), 0);
  EXPECT_EQ(raw(c.subscript_shift_down), 0);
  const Face none(Font{}.file());
  c = constants_of(none.face, 1000);
  EXPECT_EQ(raw(c.accent_base_height), 0);
  EXPECT_EQ(raw(c.radical_kern_after_degree), px(-10000.0 / 18) - 1); // px() truncates 555.5556; -35555.56 rounds
}

TEST(MathFont, ANegativeUnderlineIsNoRule) {
  Font f;
  f.post = true;
  f.underline = -50;
  const Face face(f.file());
  EXPECT_EQ(raw(constants_of(face.face, 1000).stack_gap_min), 0);
}

TEST(MathFont, ATableCutShortGivesWhatItHoldsAndFallsBackAfter) {
  Font f = with_constants();
  f.post = true;
  f.underline = 50;
  // A header of 10, 8 bytes of numbers, then records of 4 from mathLeading: the last one whole is fractionNumeratorGapMin.
  f.cut = 10 + 8 + 4 * (GFNT_MATH_FRACTION_NUMERATOR_GAP_MIN - 4 + 1);
  const Face face(f.file());
  const GLAY_MathConstants c = constants_of(face.face, 1000);
  EXPECT_EQ(raw(c.fraction_numerator_gap_min), px(100 + GFNT_MATH_FRACTION_NUMERATOR_GAP_MIN));
  EXPECT_EQ(raw(c.fraction_num_display_style_gap_min), px(150)); // 3 rules
  EXPECT_EQ(c.radical_degree_bottom_raise_percent, 6000);
  EXPECT_EQ(c.script_percent_scale_down, 10000);
  Font g = with_constants();
  g.cut = 3;
  const Face header(g.file());
  EXPECT_EQ(constants_of(header.face, 1000).script_percent_scale_down, 7100);
}

TEST(MathFont, AValuePastTheRangeIsClampedAndSaysSo) {
  Font f = with_constants();
  f.constants[GFNT_MATH_AXIS_HEIGHT] = 32767;
  f.constants[GFNT_MATH_RADICAL_KERN_AFTER_DEGREE] = -32768;
  const Face face(f.file());
  GLAY_MathFont m = at(face.face, 1e300);
  GLAY_MathConstants c;
  bool clamped = false;
  EXPECT_EQ(glay__math_constants_read(&m, &c, &clamped, nullptr), GLAY_OK);
  EXPECT_TRUE(clamped);
  EXPECT_EQ(raw(c.axis_height), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(c.radical_kern_after_degree), -GLAY_UNIT_MAX_RAW);
  m = at(face.face, 1.7e308); // 32767 of these is infinite
  EXPECT_EQ(glay__math_constants_read(&m, &c, &clamped, nullptr), GLAY_OK);
  EXPECT_EQ(raw(c.axis_height), GLAY_UNIT_MAX_RAW);
  EXPECT_EQ(raw(constants_of(face.face, 0).axis_height), 0);
}

TEST(MathFont, AGlyphHasItsInkAndItsMathValues) {
  GLAY_MathFont f = at(pinned("STIXTwoMath-Regular.otf"), 1000);
  GLAY_MathGlyph g;
  bool found = false, clamped = false;
  uint32_t id = 0;
  // U+222B: advance 684, ink from -226 to 727, italics correction 230, no accent attachment: half the advance.
  ASSERT_EQ(glay__math_glyph_for_char(&f, 0x222B, false, &found, &id, nullptr), GLAY_OK);
  ASSERT_TRUE(found);
  EXPECT_EQ(id, 1698u);
  ASSERT_EQ(glay__math_glyph_read(&f, id, &found, &g, &clamped, nullptr), GLAY_OK);
  ASSERT_TRUE(found);
  EXPECT_EQ(raw(g.advance), px(684));
  EXPECT_EQ(raw(g.ascent), px(727));
  EXPECT_EQ(raw(g.descent), px(226));
  EXPECT_TRUE(g.has_italic_correction);
  EXPECT_EQ(raw(g.italic_correction), px(230));
  EXPECT_FALSE(g.has_top_accent);
  EXPECT_EQ(raw(g.top_accent), px(342));
  // "A": listed at 360, where half its advance of 718 is 359.
  ASSERT_EQ(glay__math_glyph_for_char(&f, 'A', false, &found, &id, nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_glyph_read(&f, id, &found, &g, &clamped, nullptr), GLAY_OK);
  EXPECT_TRUE(g.has_top_accent);
  EXPECT_EQ(raw(g.top_accent), px(360));
  EXPECT_FALSE(g.has_italic_correction);
  EXPECT_EQ(raw(g.italic_correction), 0);
  // U+2192, an arrow whose ink is from 58 to 459, wholly above the baseline.
  ASSERT_EQ(glay__math_glyph_for_char(&f, 0x2192, false, &found, &id, nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_glyph_read(&f, id, &found, &g, &clamped, nullptr), GLAY_OK);
  EXPECT_EQ(raw(g.ascent), px(459));
  EXPECT_EQ(raw(g.descent), px(-58));
  EXPECT_FALSE(clamped);
}

TEST(MathFont, AVariableFontIsReadWhereItIsSet) {
  // RobotoExtremo (tools/fonts/FONTS, 2,048 units) by default: sxHeight 1052, "e" 1060 wide. At weight 900 and optical size 144,
  // the ends of their axes, as fontTools' instancer makes that instance: 914 and 1267. No MATH, so accentBaseHeight is sxHeight.
  const Face face("third_party/fonts/RobotoExtremo-VF.subset.ttf");
  const GFNT_F2Dot14 coords[3] = {1 << 14, 0, 1 << 14}; // wght, wdth, opsz
  GFNT_Variation heavy{};
  heavy.coords = coords;
  heavy.count = 3;
  const std::pair<const GFNT_Variation *, std::pair<int, int>> cases[] = {{nullptr, {1052, 1060}}, {&heavy, {914, 1267}}};
  for (const auto & [variation, want] : cases) {
    GLAY_MathFont f;
    GLAY_MathConstants c;
    GLAY_MathGlyph g;
    bool found = false, clamped = false;
    uint32_t id = 0;
    ASSERT_EQ(glay__math_font_init(&f, face.face, variation, 2048, glay_allocator_default(), nullptr), GLAY_OK);
    ASSERT_EQ(glay__math_constants_read(&f, &c, &clamped, nullptr), GLAY_OK);
    EXPECT_EQ(raw(c.accent_base_height), px(want.first));
    ASSERT_EQ(glay__math_glyph_for_char(&f, 'e', false, &found, &id, nullptr), GLAY_OK);
    ASSERT_EQ(glay__math_glyph_read(&f, id, &found, &g, &clamped, nullptr), GLAY_OK);
    EXPECT_EQ(raw(g.advance), px(want.second));
  }
}

TEST(MathFont, AGlyphWithNoInkOrNoPlaceInTheFont) {
  Font font;
  const uint32_t space = font.add(251, 0, 0, ' ');
  const Face face(font.file());
  GLAY_MathFont f = at(face.face, 1000);
  GLAY_MathGlyph g;
  bool found = false, clamped = false;
  uint32_t id = 7;
  ASSERT_EQ(glay__math_glyph_read(&f, space, &found, &g, &clamped, nullptr), GLAY_OK);
  EXPECT_TRUE(found);
  EXPECT_EQ(raw(g.advance), px(251));
  EXPECT_EQ(raw(g.top_accent), px(125.5));
  EXPECT_EQ(raw(g.ascent), 0);
  EXPECT_EQ(raw(g.descent), 0);
  ASSERT_EQ(glay__math_glyph_read(&f, 60000, &found, &g, &clamped, nullptr), GLAY_OK);
  EXPECT_FALSE(found);
  EXPECT_EQ(raw(g.advance), 0);
  ASSERT_EQ(glay__math_glyph_for_char(&f, 0x1D400, false, &found, &id, nullptr), GLAY_OK);
  EXPECT_FALSE(found);
  EXPECT_EQ(id, 0u);
}

// The glyph of `c`, or 0 for a failure.
static uint32_t glyph_of(const GFNT_Face * face, uint32_t c, bool rtl) {
  GLAY_MathFont f = at(face, 1000);
  bool found = false;
  uint32_t id = 7;
  EXPECT_EQ(glay__math_glyph_for_char(&f, c, rtl, &found, &id, nullptr), GLAY_OK);
  EXPECT_EQ(found, id != 0);
  return id;
}

TEST(MathFont, RightToLeftTakesTheMirroredCharacter) {
  // Bidi_Mirrored: the parentheses, each other's image; "<", whose image ">" the font lacks; the sum and the radical sign,
  // which no character mirrors. Not Bidi_Mirrored: "+" and the arrow, which stay as they are.
  Font f;
  const uint32_t left = f.add(400, 0, 800, '('), right = f.add(400, 0, 800, ')'), plus = f.add(500, 0, 500, '+'),
                 arrow = f.add(900, 0, 400, 0x2192);
  f.add(500, 0, 500, '<');
  f.add(900, 0, 900, 0x2211);
  f.add(900, 0, 900, 0x221A);
  const Face face(f.file());
  EXPECT_EQ(glyph_of(face.face, '(', false), left);
  EXPECT_EQ(glyph_of(face.face, '(', true), right);
  EXPECT_EQ(glyph_of(face.face, ')', true), left);
  EXPECT_EQ(glyph_of(face.face, '+', true), plus);
  EXPECT_EQ(glyph_of(face.face, 0x2192, true), arrow);
  EXPECT_EQ(glyph_of(face.face, '<', true), 0u);
  EXPECT_EQ(glyph_of(face.face, 0x2211, true), 0u);
  EXPECT_EQ(glyph_of(face.face, 0x221A, true), 0u);
  EXPECT_EQ(glyph_of(face.face, '>', true), 0u); // not mapped, though its image is
}

TEST(MathFont, RightToLeftTakesTheFontsVariantFirst) {
  Font f;
  const uint32_t left = f.add(400, 0, 800, '('), right = f.add(400, 0, 800, ')'), plus = f.add(500, 0, 500, '+'),
                 radical = f.add(900, 0, 900, 0x221A), left_rtlm = f.add(410, 0, 800), plus_rtlm = f.add(510, 0, 500),
                 radical_rtlm = f.add(910, 0, 900);
  f.rtlm = {{left, left_rtlm}, {plus, plus_rtlm}, {radical, radical_rtlm}};
  // Under `math`, and under the scripts that stand in for one the font does not list.
  for (const char * script : {"math", "DFLT", "latn"}) {
    f.rtlm_script = script;
    const Face face(f.file());
    EXPECT_EQ(glyph_of(face.face, '(', true), left_rtlm) << script; // and not `right`
    EXPECT_EQ(glyph_of(face.face, '+', true), plus_rtlm) << script; // not Bidi_Mirrored
    EXPECT_EQ(glyph_of(face.face, 0x221A, true), radical_rtlm) << script;
    EXPECT_EQ(glyph_of(face.face, ')', true), left) << script;      // no variant: the mirrored character
    EXPECT_EQ(glyph_of(face.face, '(', false), left) << script;
    EXPECT_EQ(glyph_of(face.face, 0x221A, false), radical) << script;
  }
  // A GSUB cut short in its lookup list has no variant to give.
  f.rtlm_cut = 46;
  const Face cut(f.file());
  EXPECT_EQ(glyph_of(cut.face, '(', true), right);
  EXPECT_EQ(glyph_of(cut.face, 0x221A, true), 0u);
}

TEST(MathFont, AFailedAllocationOfAVariantIsSaid) {
  Font font;
  const uint32_t left = font.add(400, 0, 800, '('), variant = font.add(400, 0, 800);
  font.add(400, 0, 800, ')'); // what a failure taken for "no variant" would give
  font.rtlm = {{left, variant}};
  Counting counting; // the face's allocator, which is what the lookup asks
  const Face face(font.file(), &counting.a);
  GLAY_MathFont f = at(face.face, 1000);
  size_t failures = 0;
  const size_t live = counting.live;
  for (size_t n = 1;; n++) {
    GLAY_Error e;
    bool found = true;
    uint32_t id = 7;
    counting.requests = 0;
    counting.fail_at = n;
    const GLAY_Result r = glay__math_glyph_for_char(&f, '(', true, &found, &id, &e);
    counting.fail_at = 0;
    EXPECT_EQ(counting.live, live) << n;
    if (r == GLAY_OK) {
      EXPECT_EQ(id, variant);
      break;
    }
    EXPECT_EQ(r, GLAY_ERR_OOM) << n;
    EXPECT_EQ(e.result, GLAY_ERR_OOM);
    EXPECT_FALSE(found);
    EXPECT_EQ(id, 0u);
    failures++;
  }
  EXPECT_GE(failures, 1u);
}

TEST(MathFont, AFailedAllocationIsSaid) {
  Font font = with_constants();
  const uint32_t o = font.add(500, -10, 410, 'o');
  const Face face(font.file());
  size_t failures = 0;
  for (size_t n = 1;; n++) {
    Counting counting;
    GLAY_MathFont f = at(face.face, 1000, &counting.a);
    GLAY_MathConstants c;
    GLAY_MathGlyph g;
    GLAY_Error e;
    bool found = false, clamped = false;
    counting.fail_at = n;
    GLAY_Result r = glay__math_constants_read(&f, &c, &clamped, &e);
    if (r == GLAY_OK) {
      r = glay__math_glyph_read(&f, o, &found, &g, &clamped, &e);
    }
    EXPECT_EQ(counting.live, 0u) << n;
    if (r == GLAY_OK) {
      EXPECT_LT(counting.requests, n);
      EXPECT_TRUE(found);
      break;
    }
    EXPECT_EQ(r, GLAY_ERR_OOM) << n;
    EXPECT_EQ(e.result, GLAY_ERR_OOM);
    failures++;
  }
  EXPECT_GE(failures, 2u); // an outline in each of the two calls
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
