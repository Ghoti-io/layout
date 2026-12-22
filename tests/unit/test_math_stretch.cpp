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

// Stretching a glyph (src/math/stretch.c). In the worked examples a font of 1,000 units to the em is set at 1,000 px, so that
// a unit is a pixel, and the names are the text's (MathML Core, "Size variants for operators (MathVariants)"): N and S the
// number and the sum of the parts, Ext those that repeat; o_min the least overlap; r the repetitions; T the target.
// A part is written (start connector, end connector, full advance), as fontTools prints the font's.

extern "C" {
#include "../../src/math/stretch_internal.h"
}

#include "../math_fonts.h"
#include "../test_helpers.h"

#include <chrono>
#include <cstdio>
#include <random>

using namespace math_fonts;

namespace {

int32_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

// A construction and the font it was read from.
struct Read {
  GLAY_MathConstruction c;
  bool clamped = false;
  Read(const GFNT_Face * face, uint32_t character, GLAY_MathAxis axis, double size = 1000, uint32_t max_glyphs = GLAY_MATH_MAX_GLYPHS,
      const GLAY_Allocator * a = nullptr) {
    GLAY_MathFont f;
    bool found = false;
    uint32_t glyph = 0;
    EXPECT_EQ(glay__math_font_init(&f, face, nullptr, size, a ? a : glay_allocator_default(), nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_glyph_for_char(&f, character, false, &found, &glyph, nullptr), GLAY_OK);
    EXPECT_TRUE(found);
    EXPECT_EQ(glay__math_construction_read(&f, glyph, character, axis, max_glyphs, &c, &clamped, nullptr), GLAY_OK);
  }
  ~Read() { glay__math_construction_free(&c); }
  Read(const Read &) = delete;
  Read & operator=(const Read &) = delete;

  GLAY_MathStretched to(GLAY_Unit target) {
    GLAY_MathStretched s;
    EXPECT_EQ(glay__math_stretch(&c, target, &s, &clamped, nullptr), GLAY_OK);
    return s;
  }
  GLAY_MathStretched to(double target) { return to(U(target)); }
};

struct Placed {
  uint32_t glyph;
  double x, y;
  bool operator==(const Placed & o) const { return glyph == o.glyph && x == o.x && y == o.y; }
};
std::ostream & operator<<(std::ostream & os, const Placed & p) {
  return os << "{" << p.glyph << ", " << p.x << ", " << p.y << "}";
}

std::vector<Placed> placed(const GLAY_MathStretched & s) {
  std::vector<Placed> out;
  GLAY_MathWalk w;
  GLAY_MathPiece p;
  bool clamped = false;
  glay__math_walk_init(&w, &s);
  while (glay__math_walk_next(&w, &p, &clamped)) {
    out.push_back({p.glyph, glay_unit_to_px(p.x), glay_unit_to_px(p.y)});
  }
  EXPECT_FALSE(glay__math_walk_next(&w, &p, &clamped));
  EXPECT_EQ(out.size(), glay__math_glyph_count(&s));
  return out;
}

const GFNT_Face * stix() {
  return pinned("STIXTwoMath-Regular.otf");
}

// A font whose "(" has the given assembly over parts of ink as tall as their advance, and a base of 100.
struct Assembly {
  Font font;
  Construction c;
  explicit Assembly(int overlap, const std::vector<Part> & parts) {
    font.math = font.variants = true;
    font.overlap = overlap;
    c.glyph = font.add(300, 0, 100, '(');
    for (Part p : parts) {
      p.glyph = font.add(400, 0, p.advance);
      c.parts.push_back(p);
    }
  }
  std::vector<uint8_t> file() {
    font.constructions = {c};
    return font.file();
  }
};

bool valid(int overlap, const std::vector<Part> & parts) {
  const Face face(Assembly(overlap, parts).file());
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(r.c.exists, r.c.has_assembly);
  return r.c.has_assembly;
}

} // namespace

TEST(MathStretch, AParenthesisTakesTheFirstSizeThatIsLargeEnough) {
  // STIX's "(": glyph 1064, ink -196 to 736, so 932 tall. Its variants: 933 (itself), 1187 (glyph 1301), 1427, 1667, 1907,
  // 2145, 2385, 2625, 2865, 3101, 3341, 3581, 3821 (glyph 1312).
  Read r(stix(), '(', GLAY_MATH_AXIS_BLOCK);
  ASSERT_TRUE(r.c.exists);
  EXPECT_FALSE(r.c.unicode);
  for (double t : {-5.0, 0.0, 900.0, 932.0}) {
    const GLAY_MathStretched s = r.to(t);
    EXPECT_EQ(s.glyph, 1064u) << t;
    EXPECT_TRUE(s.covers) << t;
    EXPECT_EQ(raw(s.width), px(357));
    EXPECT_EQ(raw(s.ascent), px(736));
    EXPECT_EQ(raw(s.descent), px(196));
  }
  EXPECT_EQ(r.to(933).glyph, 1064u);
  EXPECT_EQ(r.to(933 + 1.0 / 64).glyph, 1301u);
  GLAY_MathStretched s = r.to(1187);
  EXPECT_EQ(s.glyph, 1301u);
  EXPECT_EQ(raw(s.width), px(381));
  EXPECT_EQ(raw(s.ascent), px(863));
  EXPECT_EQ(raw(s.descent), px(323));
  EXPECT_EQ(r.to(1187 + 1.0 / 64).glyph, 1302u);
  EXPECT_EQ(r.to(3821).glyph, 1312u);
  EXPECT_EQ(placed(r.to(3821)), (std::vector<Placed>{{1312, 0, 0}}));
  EXPECT_EQ(r.to(3821 + 1.0 / 64).part_count, 3u);
  // "The maximum width of all possible vertical constructions": the variant of 3821 is 633 wide, the assembly 484.
  EXPECT_EQ(raw(r.c.preferred_inline_size), px(633));
  EXPECT_FALSE(r.clamped);
}

TEST(MathStretch, AnAssemblyRepeatsItsExtendersAndSharesOutTheOverlap) {
  // STIX's "(", o_min 100: bottom (0, 250, 1273) glyph 4862, extender (1000, 1000, 1252) glyph 4861, whose ink begins 1 below
  // its baseline, and top (250, 0, 1273) glyph 4860. S_NonExt 2546, S_Ext,NonOverlapping 1152. The connectors that join: 250.
  Read r(stix(), '(', GLAY_MATH_AXIS_BLOCK);
  // T = 5000: r = ceil((5000 - 2546 + 100) / 1152) = ceil(2.2) = 3, so 5 glyphs; without overlap 2546 + 3756 = 6302, whose
  // excess shared out is 1302 / 4 = 325.5, more than the connectors' 250. The size: 6302 - 4 * 250 = 5302.
  GLAY_MathStretched s = r.to(5000);
  EXPECT_EQ(s.repeat, 3u);
  EXPECT_EQ(raw(s.overlap), px(250));
  EXPECT_EQ(raw(s.ascent), px(5302));
  EXPECT_EQ(raw(s.descent), 0);
  EXPECT_EQ(raw(s.width), px(484));
  EXPECT_EQ(raw(s.italic_correction), 0);
  EXPECT_TRUE(s.covers);
  // Bottoms at 0, 1273 - 250 = 1023, then 1252 - 250 = 1002 more each; the top ends at 4029 + 1273 = 5302.
  EXPECT_EQ(placed(s),
      (std::vector<Placed>{{4862, 0, 0}, {4861, 0, -1024}, {4861, 0, -2026}, {4861, 0, -3028}, {4860, 0, -4029}}));
  // T = 4500: r = ceil(2054 / 1152) = 2; 5050 - 4500 = 550 over 3 joins is 183.33, cut to 1/64 px: 11733 of them, and the one
  // over is the first join's. The size is T.
  s = r.to(4500);
  EXPECT_EQ(s.repeat, 2u);
  EXPECT_EQ(raw(s.overlap), 11733);
  EXPECT_EQ(s.deeper, 1u);
  EXPECT_EQ(raw(s.ascent), px(4500));
  EXPECT_TRUE(s.covers);
}

TEST(MathStretch, ABraceHasTwoExtendersAndAMiddle) {
  // STIX's "{", o_min 100: (0, 500, 1275), (1000, 1000, 1001)*, (500, 500, 1947), (1000, 1000, 1001)*, (500, 0, 1275).
  // T = 6000: S_NonExt 4497, r = ceil((6000 - 4497 + 200) / (2002 - 200)) = 1; 6499 - 6000 = 499 over 4 joins, 124.75.
  Read r(stix(), '{', GLAY_MATH_AXIS_BLOCK);
  const GLAY_MathStretched s = r.to(6000);
  EXPECT_EQ(s.repeat, 1u);
  EXPECT_EQ(raw(s.overlap), px(124.75));
  EXPECT_EQ(raw(s.ascent), px(6000));
  EXPECT_EQ(raw(s.width), px(600));
  EXPECT_EQ(raw(r.c.preferred_inline_size), px(600)); // the assembly's, where the widest variant is 588
  // T = 8000: r = ceil(3703 / 1802) = 3; 9 glyphs, 4497 + 6006 = 10503; 2503 / 8 = 312.875, under the connectors' 500.
  const GLAY_MathStretched t = r.to(8000);
  EXPECT_EQ(t.repeat, 3u);
  EXPECT_EQ(raw(t.overlap), px(312.875));
  EXPECT_EQ(raw(t.ascent), px(8000));
  EXPECT_EQ(glay__math_glyph_count(&t), 9u);
}

TEST(MathStretch, AnIntegralHasTheItalicCorrectionOfTheFormTaken) {
  // STIX's integral: 230 for itself, 540 for its variant of 2347 (glyph 1699), 80 for its assembly: (0, 800, 1896),
  // (600, 600, 1251)*, (800, 0, 1630). T = 4000: r = ceil((4000 - 3526 + 100) / 1151) = 1; 777 / 2 = 388.5.
  Read r(stix(), 0x222B, GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(raw(r.to(900).italic_correction), px(230));
  EXPECT_EQ(r.to(1000).glyph, 1699u);
  EXPECT_EQ(raw(r.to(1000).italic_correction), px(540));
  EXPECT_EQ(raw(r.to(1000).width), px(1032));
  const GLAY_MathStretched s = r.to(4000);
  EXPECT_EQ(raw(s.overlap), px(388.5));
  EXPECT_EQ(raw(s.ascent), px(4000));
  EXPECT_EQ(raw(s.width), px(767));
  EXPECT_EQ(raw(s.italic_correction), px(80));
}

TEST(MathStretch, WhereNothingIsLargeEnoughTheLastOneTriedIsTaken) {
  // STIX's sum has a variant of 1326 (glyph 1647) and no assembly.
  Read r(stix(), 0x2211, GLAY_MATH_AXIS_BLOCK);
  EXPECT_TRUE(r.to(1326).covers);
  const GLAY_MathStretched s = r.to(5000);
  EXPECT_EQ(s.glyph, 1647u);
  EXPECT_FALSE(s.covers);
  EXPECT_EQ(raw(s.ascent), px(919));
  EXPECT_EQ(raw(s.descent), px(406));
  // The last is the table's last, and not the largest.
  Font f;
  f.math = f.variants = true;
  const uint32_t base = f.add(300, 0, 100, '('), big = f.add(310, 0, 900), small = f.add(320, 0, 500);
  f.constructions = {{true, base, {{big, 900}, {small, 500}}, {}, 0}};
  const Face face(f.file());
  Read q(face.face, '(', GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(q.to(400).glyph, big); // the first that fits, though a later one fits closer
  EXPECT_EQ(q.to(1000).glyph, small);
  EXPECT_FALSE(q.to(1000).covers);
}

TEST(MathStretch, AnOverbraceIsStretchedAlongTheInlineAxis) {
  // STIX's U+23DE: advance 630, ink 588 to 826; the largest variant 2601 (glyph 2113). Parts, o_min 100: (0, 300, 957),
  // (600, 600, 751)*, (300, 300, 943), (600, 600, 751)*, (300, 0, 957). T = 4000: S_NonExt 2857,
  // r = ceil((4000 - 2857 + 200) / (1502 - 200)) = ceil(1.03) = 2; 7 glyphs, 5861; 1861 / 6 = 310.2, but the connectors 300.
  Read r(stix(), 0x23DE, GLAY_MATH_AXIS_INLINE);
  EXPECT_EQ(r.to(630).glyph, 2105u);
  EXPECT_EQ(raw(r.to(630).descent), px(-588));
  EXPECT_EQ(r.to(2601).glyph, 2113u);
  EXPECT_EQ(raw(r.c.preferred_inline_size), px(630));
  const GLAY_MathStretched s = r.to(4000);
  EXPECT_EQ(s.repeat, 2u);
  EXPECT_EQ(raw(s.overlap), px(300));
  EXPECT_EQ(raw(s.width), px(4061)); // 5861 - 6 * 300
  EXPECT_EQ(raw(s.ascent), px(970)); // the middle's
  EXPECT_EQ(raw(s.descent), px(-542)); // the ends'
  EXPECT_EQ(placed(s), (std::vector<Placed>{{2106, 0, 0}, {2073, 657, 0}, {2073, 1108, 0}, {2107, 1559, 0}, {2073, 2202, 0},
                           {2073, 2653, 0}, {2108, 3104, 0}}));
}

TEST(MathStretch, AConnectorThatJoinsNothingIsNotCounted) {
  // The start of the first part and the end of the last one: 0 in STIX's and the web-platform-tests' own assemblies.
  EXPECT_TRUE(valid(100, {{0, 200, 500, false}, {200, 200, 500, true}, {200, 0, 500, false}}));
  EXPECT_FALSE(valid(100, {{200, 99, 500, false}, {200, 200, 500, true}, {200, 200, 500, false}}));
  EXPECT_FALSE(valid(100, {{200, 200, 500, false}, {99, 200, 500, true}, {200, 200, 500, false}}));
  EXPECT_FALSE(valid(100, {{200, 200, 500, false}, {200, 99, 500, true}, {200, 200, 500, false}}));
  EXPECT_FALSE(valid(100, {{200, 200, 500, false}, {200, 200, 500, true}, {99, 200, 500, false}}));
  // At the ends too when the part repeats, which joins it to itself.
  EXPECT_FALSE(valid(100, {{99, 200, 500, true}, {200, 200, 500, false}}));
  EXPECT_FALSE(valid(100, {{200, 200, 500, false}, {200, 99, 500, true}}));
  // STIX's right arrow is such a font: its head, the last part, is (0, 200, 505), and 0 joins the shaft. By the text's
  // condition the assembly is invalid, and the arrow stays as it is.
  Read r(stix(), 0x2192, GLAY_MATH_AXIS_INLINE);
  EXPECT_TRUE(r.c.exists);
  EXPECT_FALSE(r.c.has_assembly);
  EXPECT_EQ(raw(r.to(2000).width), px(948));
  EXPECT_FALSE(r.to(2000).covers);
}

TEST(MathStretch, AnAssemblyHasToGrow) {
  const Part end = {0, 200, 500, false};
  EXPECT_TRUE(valid(100, {end, {100, 100, 101, true}}));
  EXPECT_FALSE(valid(100, {end, {100, 100, 100, true}})); // S_Ext,NonOverlapping is 0
  EXPECT_FALSE(valid(100, {end, {100, 100, 50, true}}));  // and here negative
  EXPECT_FALSE(valid(0, {end, {100, 100, 0, true}}));
  EXPECT_FALSE(valid(100, {end, {200, 200, 500, false}})); // no extender
  EXPECT_TRUE(valid(100, {end, {100, 100, 50, true}, {100, 100, 151, true}})); // the sum counts: 201 over 200
}

TEST(MathStretch, AnAssemblyWithAGlyphTheFaceLacksIsNotValid) {
  Assembly a(0, {{0, 0, 500, false}, {0, 0, 500, true}});
  a.c.parts[1].glyph = 999;
  const Face face(a.file());
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK);
  EXPECT_FALSE(r.c.has_assembly);
  EXPECT_EQ(r.c.parts, nullptr);
  // And such a variant is passed over.
  Font f;
  f.math = f.variants = true;
  const uint32_t base = f.add(300, 0, 100, '('), big = f.add(310, 0, 900);
  f.constructions = {{true, base, {{999, 500}, {big, 900}, {998, 2000}}, {}, 0}};
  const Face g(f.file());
  Read q(g.face, '(', GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(q.to(400).glyph, big);
  EXPECT_EQ(q.to(1500).glyph, big);
}

TEST(MathStretch, TheWebPlatformTestsFonts) {
  // stretchy.woff's U+295A: variants 1001, 2001, 3001, 4001 (glyphs 5, 7, 9, 11 upwards), o_min 500, (0, 1000, 3000) glyph 9,
  // (1000, 1000, 2000)* glyph 7. T = 5000: r = ceil((5000 - 3000 + 0) / 1500) = 2; 7000; 2000 / 2 = 1000.
  Read v(pinned("stretchy.woff"), 0x295A, GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(v.to(1000).glyph, 3u);
  EXPECT_EQ(v.to(3001).glyph, 9u);
  EXPECT_EQ(v.to(4001).glyph, 11u);
  EXPECT_EQ(raw(v.to(5000).ascent), px(5000));
  EXPECT_EQ(placed(v.to(5000)), (std::vector<Placed>{{9, 0, 0}, {7, 0, -2000}, {7, 0, -3000}}));
  // T = 4002: r = 1, 5000 - 4002 = 998 for the one join.
  EXPECT_EQ(raw(v.to(4002).overlap), px(998));
  Read h(pinned("stretchy.woff"), 0x295A, GLAY_MATH_AXIS_INLINE);
  EXPECT_EQ(h.to(2001).glyph, 8u);
  EXPECT_EQ(raw(h.to(2001).width), px(2000));
  EXPECT_EQ(placed(h.to(5000)), (std::vector<Placed>{{10, 0, 0}, {8, 2000, 0}, {8, 3000, 0}}));
  EXPECT_EQ(raw(h.to(5000).ascent), px(1000));
  // stretchy-centered-on-baseline.woff: the same, with the parts' ink -1500 to 1500 and -1000 to 1000. Their bottoms, and not
  // their baselines, are at 0, 2000 and 3000.
  Read c(pinned("stretchy-centered-on-baseline.woff"), 0x295A, GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(placed(c.to(5000)), (std::vector<Placed>{{8, 0, -1500}, {6, 0, -3000}, {6, 0, -4000}}));
  EXPECT_EQ(raw(c.to(5000).descent), 0);
  // The large operator U+2AFF at its displayOperatorMinHeight of 7000: (0, 500, 1000), (500, 500, 2000)*, (500, 0, 1000), o_min 0:
  // r = ceil(5000 / 2000) = 3; 8000; 1000 / 4 = 250. The widest part is 7000; the assembly's italics correction 5000.
  Read o(pinned("largeop-displayoperatorminheight7000-2AFF-italiccorrection5000.woff"), 0x2AFF, GLAY_MATH_AXIS_BLOCK);
  const GLAY_MathStretched s = o.to(7000);
  EXPECT_EQ(s.repeat, 3u);
  EXPECT_EQ(raw(s.overlap), px(250));
  EXPECT_EQ(raw(s.ascent), px(7000));
  EXPECT_EQ(raw(s.width), px(7000));
  EXPECT_EQ(raw(s.italic_correction), px(5000));
  EXPECT_EQ(raw(o.c.preferred_inline_size), px(7000));
  // axisheight5000-verticalarrow14000.woff's U+21A8: a bottom of 19000 is enough alone, so no extender: r = 0.
  Read z(pinned("axisheight5000-verticalarrow14000.woff"), 0x21A8, GLAY_MATH_AXIS_BLOCK);
  EXPECT_EQ(z.to(14001).glyph, 4u);
  EXPECT_EQ(z.to(14002).repeat, 0u);
  EXPECT_EQ(raw(z.to(14002).ascent), px(19000));
  EXPECT_EQ(placed(z.to(14002)), (std::vector<Placed>{{5, 0, 0}}));
}

TEST(MathStretch, AGlyphTheFontHasNoConstructionForIsAFailure) {
  Read r(stix(), 'A', GLAY_MATH_AXIS_BLOCK);
  EXPECT_FALSE(r.c.exists);
  EXPECT_EQ(raw(r.c.base.advance), px(718));
  EXPECT_EQ(raw(r.c.preferred_inline_size), px(718));
  GLAY_MathStretched s;
  GLAY_Error e;
  EXPECT_EQ(glay__math_stretch(&r.c, U(10), &s, &r.clamped, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "construction");
  // "(" is stretched along the block axis only.
  Read h(stix(), '(', GLAY_MATH_AXIS_INLINE);
  EXPECT_FALSE(h.c.exists);
}

TEST(MathStretch, TheUnicodeAssembliesOfAFontWithoutVariants) {
  // "(": U+239D at the bottom, U+239C the extender, U+239B on top; connectors and o_min 0, sizes the ink's.
  Font f;
  f.add(400, -200, 800, '(');
  const uint32_t bottom = f.add(500, -100, 900, 0x239D), ext = f.add(450, 0, 600, 0x239C), top = f.add(480, 0, 800, 0x239B);
  const auto check = [&](const Face & face) {
    // T = 4000: r = ceil((4000 - 1800) / 600) = 4; 1800 + 2400 = 4200, and no connector to overlap by.
    Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK);
    ASSERT_TRUE(r.c.exists);
    EXPECT_TRUE(r.c.unicode);
    EXPECT_EQ(raw(r.c.preferred_inline_size), px(500));
    const GLAY_MathStretched s = r.to(4000);
    EXPECT_EQ(raw(s.ascent), px(4200));
    EXPECT_EQ(raw(s.overlap), 0);
    EXPECT_EQ(placed(s), (std::vector<Placed>{{bottom, 0, -100}, {ext, 0, -1000}, {ext, 0, -1600}, {ext, 0, -2200},
                             {ext, 0, -2800}, {top, 0, -3400}}));
    EXPECT_EQ(r.to(1000).part_count, 0u);
    // T = 1001: no variants, and bottom and top alone are 1800.
    EXPECT_EQ(r.to(1001).repeat, 0u);
    EXPECT_EQ(raw(r.to(1001).ascent), px(1800));
    Read h(face.face, '(', GLAY_MATH_AXIS_INLINE);
    EXPECT_FALSE(h.c.exists);
  };
  check(Face(f.file()));
  f.math = true; // a MATH table with constants and no MathVariants
  f.constants.assign(GFNT_MATH_CONSTANT_COUNT, 1);
  check(Face(f.file()));
  // A font that has the table is asked by its table alone.
  f.variants = true;
  f.constructions = {{true, top, {{ext, 700}}, {}, 0}};
  const Face with(f.file());
  Read r(with.face, '(', GLAY_MATH_AXIS_BLOCK);
  EXPECT_FALSE(r.c.exists);
}

// The construction of `c` set right to left.
static void read_rtl(const GFNT_Face * face, uint32_t c, GLAY_MathConstruction * out) {
  GLAY_MathFont f;
  bool found = false, clamped = false;
  uint32_t glyph = 0;
  ASSERT_EQ(glay__math_font_init(&f, face, nullptr, 1000, glay_allocator_default(), nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_glyph_for_char(&f, c, true, &found, &glyph, nullptr), GLAY_OK);
  ASSERT_TRUE(found);
  ASSERT_EQ(glay__math_construction_read(&f, glyph, c, GLAY_MATH_AXIS_BLOCK, 100, out, &clamped, nullptr), GLAY_OK);
}

TEST(MathStretch, ARightToLeftVariantIsStretchedByItsOwnTable) {
  // The radical sign has a size of 2000 that is 700 wide, and its rtlm variant one that is 750 wide with an assembly:
  // (0, 100, 1000), (100, 100, 500)*, o_min 0. T = 3000: r = ceil(2000 / 500) = 4; no excess to overlap by.
  Font f;
  f.math = f.variants = true;
  const uint32_t radical = f.add(600, 0, 1000, 0x221A), size = f.add(700, 0, 2000), mirrored = f.add(650, 0, 1000),
                 mirrored_size = f.add(750, 0, 2000), foot = f.add(740, 0, 1000), stem = f.add(740, 0, 500);
  f.constructions = {{true, radical, {{size, 2000}}, {}, 0},
      {true, mirrored, {{mirrored_size, 2000}}, {{0, 100, 1000, false, foot}, {100, 100, 500, true, stem}}, 0}};
  f.rtlm = {{radical, mirrored}};
  const Face face(f.file());
  GLAY_MathConstruction c = {};
  GLAY_MathStretched s;
  bool clamped = false;
  read_rtl(face.face, 0x221A, &c);
  ASSERT_TRUE(c.exists);
  EXPECT_EQ(raw(c.preferred_inline_size), px(750));
  ASSERT_EQ(glay__math_stretch(&c, U(1500), &s, &clamped, nullptr), GLAY_OK);
  EXPECT_EQ(s.glyph, mirrored_size);
  EXPECT_EQ(raw(s.width), px(750));
  ASSERT_EQ(glay__math_stretch(&c, U(3000), &s, &clamped, nullptr), GLAY_OK);
  EXPECT_EQ(s.repeat, 4u);
  EXPECT_EQ(raw(s.ascent), px(3000));
  EXPECT_EQ(raw(s.width), px(740));
  glay__math_construction_free(&c);
}

TEST(MathStretch, AMirroredCharacterHasItsOwnUnicodeAssembly) {
  // "(" set right to left is drawn as ")", so it grows by the row of U+0029: U+23A0, U+239F repeated, U+239E.
  Font f;
  f.add(400, 0, 800, '(');
  for (uint32_t c : {0x239Du, 0x239Cu, 0x239Bu}) {
    f.add(500, 0, 600, c);
  }
  const uint32_t right = f.add(400, 0, 800, ')'), bottom = f.add(510, 0, 600, 0x23A0), stem = f.add(510, 0, 600, 0x239F),
                 top = f.add(510, 0, 600, 0x239E), odd = f.add(410, 0, 800);
  const Face face(f.file());
  GLAY_MathConstruction c = {};
  read_rtl(face.face, '(', &c);
  EXPECT_EQ(c.base.glyph, right);
  ASSERT_EQ(c.part_count, 3u);
  EXPECT_EQ(c.parts[0].glyph, bottom);
  EXPECT_EQ(c.parts[1].glyph, stem);
  EXPECT_EQ(c.parts[2].glyph, top);
  glay__math_construction_free(&c);
  // A variant that is neither character's glyph has no listed parts that face its way.
  f.rtlm = {{1, odd}};
  const Face with(f.file());
  read_rtl(with.face, '(', &c);
  EXPECT_EQ(c.base.glyph, odd);
  EXPECT_FALSE(c.exists);
  glay__math_construction_free(&c);
}

TEST(MathStretch, AUnicodeAssemblyNeedsItsCharactersAndAnExtenderWithInk) {
  Font f;
  f.add(400, 0, 800, '(');
  f.add(500, 0, 900, 0x239D);
  f.add(500, 0, 900, 0x239B);
  const Face lacks(f.file());
  EXPECT_FALSE(Read(lacks.face, '(', GLAY_MATH_AXIS_BLOCK).c.exists);
  f.add(500, 0, 0, 0x239C);
  const Face blank(f.file());
  EXPECT_FALSE(Read(blank.face, '(', GLAY_MATH_AXIS_BLOCK).c.exists);
  // At 0.001 px the extender is there and rounds to nothing.
  f.glyphs.back().top = 900;
  const Face tiny(f.file());
  EXPECT_FALSE(Read(tiny.face, '(', GLAY_MATH_AXIS_BLOCK, 0.001).c.exists);
  EXPECT_TRUE(Read(tiny.face, '(', GLAY_MATH_AXIS_BLOCK).c.exists);
}

TEST(MathStretch, EveryUnicodeAssemblyIsTheTables) {
  // tables/unicode-assembly.html of w3c/mathml-core: base and axis, extender, bottom or left, middle, top or right.
  const char * const rows[] = {
      "0028V 239C 239D - 239B", "0029V 239F 23A0 - 239E", "003DH 003D 003D - -",
      "005BV 23A2 23A3 - 23A1", "005DV 23A5 23A6 - 23A4", "005FH 005F 005F - -",
      "007BV 23AA 23A9 23A8 23A7", "007CV 007C 007C - -", "007DV 23AA 23AD 23AC 23AB",
      "00AFH 00AF 00AF - -", "2016V 2016 2016 - -", "203EH 203E 203E - -",
      "2190H 23AF 2190 - 23AF", "2191V 23D0 23D0 - 2191", "2192H 23AF 23AF - 2192",
      "2193V 23D0 2193 - 23D0", "2194H 23AF 2190 - 2192", "2195V 23D0 2193 - 2191",
      "21A4H 23AF 2190 - 22A3", "21A6H 23AF 22A2 - 2192", "21BCH 23AF 21BC - 23AF",
      "21BDH 23AF 21BD - 23AF", "21C0H 23AF 23AF - 21C0", "21C1H 23AF 23AF - 21C1",
      "2223V 2223 2223 - -", "2225V 2225 2225 - -", "2308V 23A2 23A2 - 23A1",
      "2309V 23A5 23A5 - 23A4", "230AV 23A2 23A3 - -", "230BV 23A5 23A6 - -",
      "23B0V 23AA 23AD - 23A7", "23B1V 23AA 23A9 - 23AB", "27F5H 23AF 2190 - 23AF",
      "27F6H 23AF 23AF - 2192", "27F7H 23AF 2190 - 2192", "294EH 23AF 21BC - 21C0",
      "2950H 23AF 21BD - 21C1", "295AH 23AF 21BC - 22A3", "295BH 23AF 22A2 - 21C0",
      "295EH 23AF 21BD - 22A3", "295FH 23AF 22A2 - 21C1",
  };
  Font f;
  std::map<uint32_t, uint32_t> glyphs;
  const auto glyph = [&](uint32_t c) {
    if (c && !glyphs.count(c)) {
      const uint32_t g = f.add(500, 0, 500, c);
      glyphs[c] = g;
    }
  };
  struct Row {
    uint32_t base, part[4];
    char axis;
  };
  std::vector<Row> all;
  for (const char * row : rows) {
    Row r{};
    char field[4][8];
    ASSERT_EQ(std::sscanf(row, "%4x%c %7s %7s %7s %7s", &r.base, &r.axis, field[0], field[1], field[2], field[3]), 6) << row;
    for (int i = 0; i < 4; i++) {
      r.part[i] = field[i][0] == '-' ? 0 : static_cast<uint32_t>(std::strtoul(field[i], nullptr, 16));
      glyph(r.part[i]);
    }
    glyph(r.base);
    all.push_back(r);
  }
  ASSERT_EQ(all.size(), 41u);
  const Face face(f.file());
  for (const Row & row : all) {
    const GLAY_MathAxis axis = row.axis == 'V' ? GLAY_MATH_AXIS_BLOCK : GLAY_MATH_AXIS_INLINE;
    std::vector<uint32_t> want = {glyphs[row.part[1]], glyphs[row.part[0]]}, got;
    if (row.part[2]) {
      want.push_back(glyphs[row.part[2]]);
      want.push_back(glyphs[row.part[0]]);
    }
    if (row.part[3]) {
      want.push_back(glyphs[row.part[3]]);
    }
    Read r(face.face, row.base, axis);
    for (size_t i = 0; i < r.c.part_count; i++) {
      got.push_back(r.c.parts[i].glyph);
      EXPECT_EQ(r.c.parts[i].extender, i % 2 == 1) << std::hex << row.base;
    }
    EXPECT_EQ(got, want) << std::hex << row.base;
    EXPECT_FALSE(Read(face.face, row.base, axis == GLAY_MATH_AXIS_BLOCK ? GLAY_MATH_AXIS_INLINE : GLAY_MATH_AXIS_BLOCK).c.exists);
  }
}

TEST(MathStretch, AnAssemblyOfExtendersAloneHasAtLeastOne) {
  // o_min 200 and T = 150: the formula's r is 0, of no glyphs at all.
  const Face face(Assembly(200, {{200, 200, 500, true}}).file());
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK);
  const GLAY_MathStretched s = r.to(150);
  EXPECT_EQ(s.repeat, 1u);
  EXPECT_EQ(raw(s.ascent), px(500));
  EXPECT_EQ(raw(r.to(700).ascent), px(800)); // two, 1000, of which the connectors take back 200
}

TEST(MathStretch, ConnectorsLongerThanTheirPartsDoNotShrinkItUnderTheTarget) {
  const Face face(Assembly(10, {{0, 65535, 300, false}, {65535, 65535, 20, true}, {65535, 0, 300, false}}).file());
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK);
  ASSERT_TRUE(r.c.has_assembly);
  for (double t : {101.0, 350.0, 600.0, 611.0, 5000.0}) {
    const GLAY_MathStretched s = r.to(t);
    EXPECT_TRUE(s.covers) << t;
    EXPECT_GE(raw(s.ascent), px(t)) << t;
    EXPECT_LE(raw(s.ascent), px(t + 1)) << t;
  }
}

TEST(MathStretch, AHugeTargetTakesNoMoreGlyphsThanTheLimit) {
  Read r(stix(), '(', GLAY_MATH_AXIS_BLOCK, 16);
  const GLAY_MathStretched s = r.to(glay_unit_max());
  EXPECT_EQ(s.repeat, GLAY_MATH_MAX_GLYPHS - 2u);
  EXPECT_EQ(glay__math_glyph_count(&s), static_cast<size_t>(GLAY_MATH_MAX_GLYPHS));
  EXPECT_FALSE(s.covers);
  EXPECT_EQ(raw(s.overlap), raw(r.c.min_overlap)); // as long as so many can be
  EXPECT_FALSE(r.clamped);
  // The brace has two extenders: 4096 less its 3 other parts is 4093, so 2046 of each.
  Read b(stix(), '{', GLAY_MATH_AXIS_BLOCK, 16, 4096);
  EXPECT_EQ(b.to(glay_unit_max()).repeat, 2046u);
  // At 3e7 px each of these parts is 1.5e7 px: three of them reach the largest length, 2^25 px, and pass it, which is said.
  const Face face(Assembly(0, {{0, 0, 500, false}, {0, 0, 500, true}}).file());
  Read h(face.face, '(', GLAY_MATH_AXIS_BLOCK, 3e7, UINT32_MAX);
  EXPECT_FALSE(h.clamped);
  const GLAY_MathStretched t = h.to(glay_unit_max());
  EXPECT_EQ(t.repeat, 2u);
  EXPECT_TRUE(t.covers);
  EXPECT_TRUE(h.clamped);
  EXPECT_EQ(raw(t.ascent), GLAY_UNIT_MAX_RAW);
}

TEST(MathStretch, AFontSizeAtWhichTheExtenderIsNothing) {
  // At 0.01 px the extender of 1252 units is 1 of 1/64 px and the overlap of 100 is 0; at 0.001 px both are 0.
  for (double size : {0.0, 0.001, 0.01}) {
    Read r(stix(), '(', GLAY_MATH_AXIS_BLOCK, size);
    const GLAY_MathStretched s = r.to(100);
    EXPECT_LE(glay__math_glyph_count(&s), static_cast<size_t>(GLAY_MATH_MAX_GLYPHS)) << size;
    EXPECT_EQ(s.covers, size == 0.01) << size;
    EXPECT_EQ(s.repeat, size == 0.01 ? 6398u : 1u) << size; // 6,400 of 1/64 px, of which the ends are 1 each
  }
}

TEST(MathStretch, AnAssemblyOfMorePartsThanTheLimitIsNotUsed) {
  std::vector<Part> parts(64, Part{10, 10, 100, true});
  const Face face(Assembly(0, parts).file());
  EXPECT_TRUE(Read(face.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, 64).c.has_assembly);
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, 63);
  EXPECT_FALSE(r.c.has_assembly);
  EXPECT_FALSE(r.c.exists);
  // The Unicode assembly of "(" has three.
  Font f;
  for (uint32_t c : {0x28u, 0x239Bu, 0x239Cu, 0x239Du}) {
    f.add(400, 0, 800, c);
  }
  const Face u(f.file());
  EXPECT_TRUE(Read(u.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, 3).c.exists);
  EXPECT_FALSE(Read(u.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, 2).c.exists);
}

TEST(MathStretch, ReadingIsLinearInWhatTheFontListsAndStretchingIsNot) {
  // One glyph for every part, so that a request for memory for each part, or each target, shows.
  size_t requests[2], peak[2];
  for (size_t round = 0; round < 2; round++) {
    const size_t n = GLAY_MATH_MAX_GLYPHS / 2 << round;
    Font f;
    f.math = f.variants = true;
    Construction c;
    c.glyph = f.add(300, 0, 100, '(');
    const uint32_t part = f.add(400, 0, 100);
    c.parts.assign(n, Part{10, 10, 100, true, part});
    f.constructions = {c};
    const Face face(f.file());
    Counting counting;
    const auto t0 = std::chrono::steady_clock::now();
    Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, GLAY_MATH_MAX_GLYPHS, &counting.a);
    const auto t1 = std::chrono::steady_clock::now();
    ASSERT_TRUE(r.c.has_assembly);
    requests[round] = counting.requests;
    peak[round] = counting.peak;
    const GLAY_MathStretched s = r.to(glay_unit_max());
    EXPECT_EQ(counting.requests, requests[round]);
    EXPECT_EQ(glay__math_glyph_count(&s), static_cast<size_t>(GLAY_MATH_MAX_GLYPHS));
    std::printf("%zu parts: %zu requests, %zu bytes at most, read in %lld us\n", n, counting.requests, counting.peak,
        static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count()));
  }
  EXPECT_EQ(requests[0], requests[1]);
  EXPECT_LE(peak[1], 2 * peak[0]);
  EXPECT_LE(peak[1], GLAY_MATH_MAX_GLYPHS * (sizeof(GLAY_MathPart) + sizeof(GLAY_MathGlyph)) + 4096);
  // The most variants a table can list, each larger than the last.
  Font f;
  f.math = f.variants = true;
  Construction c;
  c.glyph = f.add(300, 0, 100, '(');
  const uint32_t big = f.add(310, 0, 900);
  for (int i = 1; i <= 65535; i++) {
    c.variants.push_back({big, i});
  }
  f.constructions = {c};
  const Face face(f.file());
  Counting counting;
  const auto t0 = std::chrono::steady_clock::now();
  Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK, 1000, GLAY_MATH_MAX_GLYPHS, &counting.a);
  const auto t1 = std::chrono::steady_clock::now();
  EXPECT_EQ(r.c.size_count, 65535u);
  EXPECT_LE(counting.peak, 3 * 65536 * sizeof(GLAY_MathSize));
  EXPECT_LT(counting.requests, 100u); // the list doubles as it grows
  EXPECT_TRUE(r.to(65535).covers);
  EXPECT_FALSE(r.to(65536).covers);
  std::printf("65535 variants: %zu requests, %zu bytes at most, read in %lld us\n", counting.requests, counting.peak,
      static_cast<long long>(std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count()));
}

// The glyph as it is, whether or not it can be stretched, for what is drawn in any case.
TEST(MathStretch, AGlyphCanBeTakenAsItIs) {
  Font f;
  f.add(400, -100, 800, '(');
  const Face none(f.file());
  Read r(none.face, '(', GLAY_MATH_AXIS_BLOCK);
  GLAY_MathStretched s;
  EXPECT_FALSE(r.c.exists);
  ASSERT_TRUE(glay__math_unstretched(&r.c, U(900), &s));
  EXPECT_EQ(raw(s.ascent), px(800));
  EXPECT_EQ(raw(s.descent), px(100));
  EXPECT_EQ(raw(s.width), px(400));
  EXPECT_TRUE(s.covers);
  EXPECT_EQ(placed(s).size(), 1u);
  ASSERT_TRUE(glay__math_unstretched(&r.c, U(901), &s));
  EXPECT_FALSE(s.covers);
  r.c.has_base = false;
  EXPECT_FALSE(glay__math_unstretched(&r.c, U(1), &s));
  EXPECT_EQ(raw(s.width), 0);
}

TEST(MathStretch, AnyAssemblyKeepsTheTextsPromises) {
  std::mt19937 random(8);
  const auto below = [&](uint32_t n) { return static_cast<int>(random() % n); };
  size_t assemblies = 0, covered = 0, cut = 0, shared = 0;
  for (int round = 0; round < 1500; round++) {
    const int overlap = below(4) ? below(300) : 0;
    std::vector<Part> parts(static_cast<size_t>(1 + below(6)));
    for (Part & p : parts) {
      p = {overlap + below(900) - 20, overlap + below(900) - 20, below(8) ? below(3000) : below(60), below(2) == 0};
      p.start = std::max(p.start, 0);
      p.end = std::max(p.end, 0);
    }
    const Face face(Assembly(overlap, parts).file());
    const uint32_t limit = static_cast<uint32_t>(6 + below(200));
    const double size = below(2) ? 1000 : 0.01 * (1 + below(300000));
    Read r(face.face, '(', GLAY_MATH_AXIS_BLOCK, size, limit);
    if (!r.c.has_assembly) {
      continue;
    }
    for (int k = 0; k < 6; k++) {
      bool clamped = false;
      const int32_t base = raw(r.c.base.ascent) + raw(r.c.base.descent);
      const int32_t target = base + 1 + static_cast<int32_t>(random() % (k < 3 ? 400000 : 100000000));
      const GLAY_MathStretched s = r.to(glay_unit_from_raw(target, &clamped));
      ASSERT_GT(s.part_count, 0u);
      assemblies++;
      const size_t count = glay__math_glyph_count(&s);
      EXPECT_GE(count, 1u);
      EXPECT_LE(count, limit);
      EXPECT_EQ(s.covers, raw(s.ascent) >= target);
      EXPECT_GE(raw(s.ascent), 0);
      if (count > 1) {
        EXPECT_GE(raw(s.overlap), raw(r.c.min_overlap));
        EXPECT_LE(raw(s.overlap), raw(r.c.max_overlap));
        shared += raw(s.overlap) > raw(r.c.min_overlap) && raw(s.overlap) < raw(r.c.max_overlap);
      }
      // No fewer repetitions reach the target, at the least overlap; and a target that is missed had no room for more.
      const auto length = [&](int64_t repeat) {
        const int64_t others = static_cast<int64_t>(r.c.part_count - r.c.extender_count);
        const int64_t glyphs = others + repeat * static_cast<int64_t>(r.c.extender_count);
        return r.c.other_size + repeat * r.c.extender_size - raw(r.c.min_overlap) * (glyphs - 1);
      };
      if (s.repeat && r.c.part_count > r.c.extender_count) {
        EXPECT_LT(length(static_cast<int64_t>(s.repeat) - 1), target);
      }
      if (!s.covers && length(2) > length(1)) {
        EXPECT_GT(count + r.c.extender_count, limit);
        cut++;
      }
      covered += s.covers;
      // The walk ends where the size says.
      GLAY_MathWalk w;
      GLAY_MathPiece p;
      int64_t end = 0;
      glay__math_walk_init(&w, &s);
      while (glay__math_walk_next(&w, &p, &clamped)) {
        end = w.at + raw(s.overlap);
      }
      EXPECT_EQ(end, raw(s.ascent));
      EXPECT_EQ(w.deeper, 0u);
      if (s.covers && raw(s.overlap) < raw(r.c.max_overlap) && raw(s.overlap) > raw(r.c.min_overlap)) {
        EXPECT_EQ(raw(s.ascent), target) << "an even split of the extra size leaves none";
      }
    }
  }
  // The rounds reached every case above.
  EXPECT_GT(assemblies, 1000u);
  EXPECT_GT(covered, 500u);
  EXPECT_GT(cut, 100u);
  EXPECT_GT(shared, 100u);
}

TEST(MathStretch, AFailedAllocationIsSaidAndLeavesNothing) {
  // A font's variants and assembly, and a Unicode assembly.
  Assembly a(10, {{0, 20, 500, false}, {20, 20, 500, true}, {20, 0, 500, false}});
  for (int i = 0; i < 20; i++) {
    a.c.variants.push_back({a.font.add(300, 0, 110 + i), 110 + i});
  }
  Font f;
  for (uint32_t c : {0x28u, 0x239Bu, 0x239Cu, 0x239Du}) {
    f.add(400, 0, 800, c);
  }
  const Face faces[2] = {Face(a.file()), Face(f.file())};
  for (const Face & face : faces) {
    size_t reading = 0, stretching = 0;
    for (size_t n = 1;; n++) {
      Counting counting;
      GLAY_MathFont font;
      GLAY_MathConstruction c;
      GLAY_MathStretched s;
      GLAY_Error e;
      bool clamped = false, found = false;
      uint32_t glyph = 0;
      ASSERT_EQ(glay__math_font_init(&font, face.face, nullptr, 1000, &counting.a, nullptr), GLAY_OK);
      ASSERT_EQ(glay__math_glyph_for_char(&font, '(', false, &found, &glyph, nullptr), GLAY_OK);
      counting.fail_at = n;
      GLAY_Result r = glay__math_construction_read(&font, glyph, '(', GLAY_MATH_AXIS_BLOCK, 100, &c, &clamped, &e);
      if (r != GLAY_OK) {
        EXPECT_EQ(r, GLAY_ERR_OOM) << n;
        EXPECT_EQ(e.result, GLAY_ERR_OOM);
        EXPECT_FALSE(c.exists);
        EXPECT_EQ(c.sizes, nullptr);
        EXPECT_EQ(c.parts, nullptr);
        EXPECT_EQ(counting.live, 0u) << n;
        reading++;
        continue;
      }
      r = glay__math_stretch(&c, U(120), &s, &clamped, &e); // a variant, whose ink is read
      glay__math_construction_free(&c);
      EXPECT_EQ(counting.live, 0u) << n;
      if (r == GLAY_OK) {
        break;
      }
      EXPECT_EQ(r, GLAY_ERR_OOM);
      stretching++;
    }
    EXPECT_GE(reading, 4u); // the base's outline, the parts, their glyphs' and those glyphs' outlines
    EXPECT_EQ(stretching > 0, &face == &faces[0]);
  }
  GLAY_MathConstruction none = {};
  glay__math_construction_free(&none);
  glay__math_construction_free(nullptr);
}

// The limit a layout has is the arithmetic's own where the caller sets none, and never more than the arithmetic counts to.
TEST(MathStretch, TheLimitOfALayoutBoundsAnAssembly) {
  GLAY_Limits limits;
  ASSERT_EQ(glay_limits_resolve(nullptr, &limits, nullptr), GLAY_OK);
  EXPECT_EQ(limits.max_math_glyphs, static_cast<uint64_t>(GLAY_MATH_MAX_GLYPHS));
  bool found = false;
  for (unsigned i = 0; i < glay_limits_field_count(); i++) {
    const char * name = nullptr;
    uint64_t hard = 0;
    ASSERT_TRUE(glay_limits_field_info(i, &name, nullptr, &hard));
    if (std::string(name) == "max_math_glyphs") {
      found = true;
      EXPECT_LE(hard, static_cast<uint64_t>(INT32_MAX));
    }
  }
  EXPECT_TRUE(found);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
