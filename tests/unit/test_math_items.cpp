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
// What a math box draws besides its text (math.h): the record its fragment keeps, and the walk over a stretched glyph in
// each writing mode. The font's numbers are those test_math_stretch.cpp works out for STIX's left parenthesis.

extern "C" {
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/math_items.h"
}

#include "../math_fonts.h"
#include "../test_helpers.h"

#include <ghoti.io/layout/layout.h>

#include <cmath>
#include <cstdlib>
#include <limits>
#include <ostream>
#include <vector>

namespace {

GLAY_Unit Len(double px) { return glay_unit_from_raw(static_cast<int64_t>(px * 64), nullptr); }
double Px(GLAY_Unit u) { return static_cast<double>(glay_unit_to_raw(u)) / 64; }

struct Placed {
  uint32_t glyph;
  double x, y;
  bool operator==(const Placed &) const = default;
};

std::ostream & operator<<(std::ostream & os, const Placed & p) { return os << "{" << p.glyph << ", " << p.x << ", " << p.y << "}"; }

// Every allocation counted, the one numbered `fail_at` refused.
struct Counting {
  GLAY_Allocator a{};
  int live = 0, made = 0, fail_at = -1;
  Counting() {
    a.ctx = this;
    a.malloc_fn = [](void * c, size_t n) { return static_cast<Counting *>(c)->take(std::malloc(n ? n : 1)); };
    a.calloc_fn = [](void * c, size_t n, size_t s) { return static_cast<Counting *>(c)->take(std::calloc(n ? n : 1, s ? s : 1)); };
    a.realloc_fn = [](void * c, void * p, size_t n) { return p ? std::realloc(p, n) : static_cast<Counting *>(c)->take(std::malloc(n)); };
    a.free_fn = [](void * c, void * p) {
      static_cast<Counting *>(c)->live -= p != nullptr;
      std::free(p);
    };
  }
  void * take(void * p) {
    if (made++ == fail_at) {
      std::free(p);
      return nullptr;
    }
    live++;
    return p;
  }
};

const GLAY_Box * box() {
  static int any;
  return reinterpret_cast<const GLAY_Box *>(&any);
}

GMARK_CSS_Flow flow(GMARK_CSS_Writing_Mode mode, bool rtl = false) {
  GMARK_CSS_Flow f{};
  f.writing_mode = mode;
  f.direction = rtl ? GMARK_CSS_DIRECTION_RTL : GMARK_CSS_DIRECTION_LTR;
  return f;
}

// A fragment 500 by 6000 px that holds `items`; NULL where the record could not be made.
GLAY_Fragment * fragment(const GLAY_Allocator * a, const std::vector<GLAY_MathItem> & items, GMARK_CSS_Flow f, GLAY_Result * r = nullptr) {
  GLAY_FragmentMath * math = nullptr;
  bool clamped = false;
  GLAY_Error e{};
  GLAY_Result got = glay__math_items_make(a, items.data(), items.size(), &math, &clamped, &e);
  if (r) {
    *r = got;
  }
  if (got != GLAY_OK) {
    EXPECT_EQ(math, nullptr);
    return nullptr;
  }
  GLAY_FragmentBuilder * b = nullptr;
  GLAY_Fragment * out = nullptr;
  EXPECT_EQ(glay_fragment_builder_create(a, box(), &f, &b, nullptr), GLAY_OK);
  glay_fragment_builder_set_size(b, {Len(500), Len(6000)}, nullptr);
  glay__fragment_builder_set_math(b, math);
  EXPECT_EQ(glay_fragment_builder_finish(b, &out, nullptr), GLAY_OK);
  return out;
}

GLAY_MathItem bar(double i, double b, double w, double h) {
  GLAY_MathItem it{};
  it.kind = GLAY_MATH_ITEM_BAR;
  it.rect = {{Len(i), Len(b)}, {Len(w), Len(h)}};
  return it;
}

std::vector<Placed> walk(const GLAY_Fragment * f, size_t item, unsigned turns, size_t count) {
  std::vector<Placed> out;
  GLAY_MathGlyphs g;
  GLAY_MathPlacedGlyph p{};
  EXPECT_TRUE(glay_math_glyphs(f, item, &g));
  EXPECT_EQ(g.quarter_turns, turns);
  EXPECT_EQ(g.count, count);
  while (glay_math_glyphs_next(&g, &p)) {
    out.push_back({p.glyph, p.x, p.y});
  }
  EXPECT_FALSE(glay_math_glyphs_next(&g, &p));
  return out;
}

} // namespace

// The location of a font is made for one arrangement; a fragment outlives that, so each of its items has a copy.
TEST(MathItems, ALocationIsCopied) {
  std::vector<GFNT_F2Dot14> first = {100, -200, 300}, second = {400};
  GFNT_Variation at[2] = {{first.data(), first.size(), {}}, {second.data(), second.size(), {}}};
  GLAY_MathStretched run[2] = {};
  GLAY_MathItem items[2] = {};
  for (int i = 0; i < 2; i++) {
    items[i].kind = GLAY_MATH_ITEM_GLYPHS;
    items[i].glyphs = &run[i];
    items[i].variation = &at[i];
    items[i].face = math_fonts::pinned("STIXTwoMath-Regular.otf");
    items[i].size_px = 16;
  }
  Counting c;
  GLAY_Fragment * f = fragment(&c.a, {items[0], items[1]}, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB));
  ASSERT_NE(f, nullptr);
  first.assign(3, 7);
  second.assign(1, 7);
  at[0].count = at[1].count = 0;
  const GLAY_FragmentMath * m = glay_fragment_math(f);
  ASSERT_EQ(m->count, 2u);
  const auto read = [&](size_t i) { return std::vector<GFNT_F2Dot14>(m->items[i].variation->coords, m->items[i].variation->coords + m->items[i].variation->count); };
  EXPECT_EQ(read(0), (std::vector<GFNT_F2Dot14>{100, -200, 300}));
  EXPECT_EQ(read(1), (std::vector<GFNT_F2Dot14>{400}));
  glay_fragment_unref(f);
  EXPECT_EQ(c.live, 0);
}

// The parenthesis at 5000 px: glyph 4862, three times 4861 and 4860, 5302 px high from the baseline up and 484 wide. The
// construction is freed before the walk, which reads the fragment's own copy.
TEST(MathItems, AStretchedGlyphIsWalkedInEveryWritingMode) {
  const GLAY_Allocator * a = glay_allocator_default();
  GLAY_MathFont font;
  uint32_t glyph = 0;
  bool found = false, clamped = false;
  ASSERT_EQ(glay__math_font_init(&font, math_fonts::pinned("STIXTwoMath-Regular.otf"), nullptr, 1000, a, nullptr), GLAY_OK);
  ASSERT_EQ(glay__math_glyph_for_char(&font, '(', false, &found, &glyph, nullptr), GLAY_OK);
  auto make = [&](GMARK_CSS_Flow f) {
    GLAY_MathConstruction c;
    GLAY_MathStretched s;
    EXPECT_EQ(glay__math_construction_read(&font, glyph, '(', GLAY_MATH_AXIS_BLOCK, GLAY_MATH_MAX_GLYPHS, &c, &clamped, nullptr), GLAY_OK);
    EXPECT_EQ(glay__math_stretch(&c, Len(5000), &s, &clamped, nullptr), GLAY_OK);
    GLAY_LogicalRect r = {{Len(6), Len(100)}, {s.width, Len(5302)}};
    GLAY_Fragment * out = fragment(a, {bar(1, 2, 3, 4), glay__math_item_glyphs(&font, &s, &r)}, f);
    glay__math_construction_free(&c);
    return out;
  };
  // The baseline is 5302 below the line-over side of the item, which is 100 into the box.
  GLAY_Fragment * f = make(flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB));
  EXPECT_EQ(walk(f, 1, 0, 5), (std::vector<Placed>{{4862, 6, 5402}, {4861, 6, 5402 - 1024}, {4861, 6, 5402 - 2026},
                                  {4861, 6, 5402 - 3028}, {4860, 6, 5402 - 4029}}));
  const GLAY_FragmentMath * m = glay_fragment_math(f);
  ASSERT_NE(m, nullptr);
  ASSERT_EQ(m->count, 2u);
  EXPECT_EQ(m->items[0].kind, GLAY_MATH_ITEM_BAR);
  EXPECT_EQ(Px(m->items[0].rect.size.block_size), 4);
  EXPECT_EQ(m->items[1].size_px, 1000);
  EXPECT_EQ(m->items[1].face, font.face);
  GLAY_MathGlyphs g;
  EXPECT_FALSE(glay_math_glyphs(f, 0, &g)); // a bar
  EXPECT_FALSE(glay_math_glyphs(f, 2, &g));
  EXPECT_FALSE(glay_math_glyphs(nullptr, 0, &g));
  EXPECT_FALSE(glay_math_glyphs(f, 1, nullptr));
  EXPECT_EQ(g.item, nullptr);
  glay_fragment_unref(f);
  // Right to left, the box's inline start is at its right: the item's left is 500 - 6 - 484.
  f = make(flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, true));
  EXPECT_EQ(walk(f, 1, 0, 5)[0], (Placed{4862, 10, 5402}));
  glay_fragment_unref(f);
  // Vertical, the box is 6000 wide and 500 high, and line-over is the right, whichever side blocks start at.
  f = make(flow(GMARK_CSS_WRITING_MODE_VERTICAL_RL));
  EXPECT_EQ(walk(f, 1, 1, 5)[0], (Placed{4862, 5900 - 5302, 6}));
  EXPECT_EQ(walk(f, 1, 1, 5)[4], (Placed{4860, 5900 - 5302 + 4029, 6}));
  glay_fragment_unref(f);
  f = make(flow(GMARK_CSS_WRITING_MODE_VERTICAL_LR));
  EXPECT_EQ(walk(f, 1, 1, 5)[0], (Placed{4862, 100, 6}));
  EXPECT_EQ(walk(f, 1, 1, 5)[4], (Placed{4860, 4129, 6}));
  glay_fragment_unref(f);
  f = make(flow(GMARK_CSS_WRITING_MODE_SIDEWAYS_RL));
  EXPECT_EQ(walk(f, 1, 1, 5)[0], (Placed{4862, 5900 - 5302, 6}));
  glay_fragment_unref(f);
  // Line-left is the bottom and line-over the left.
  f = make(flow(GMARK_CSS_WRITING_MODE_SIDEWAYS_LR));
  EXPECT_EQ(walk(f, 1, 3, 5)[0], (Placed{4862, 5402, 494}));
  EXPECT_EQ(walk(f, 1, 3, 5)[4], (Placed{4860, 5402 - 4029, 494}));
  glay_fragment_unref(f);
}

// Along the inline axis the glyphs go from line-left to line-right, whatever the direction.
TEST(MathItems, AnInlineAssemblyRunsFromLineLeft) {
  GLAY_MathPart parts[2] = {{7, Len(10), Len(0), false}, {8, Len(20), Len(0), true}};
  GLAY_MathStretched s{};
  s.axis = GLAY_MATH_AXIS_INLINE;
  s.width = Len(66);
  s.ascent = Len(9);
  s.descent = Len(-1);
  s.parts = parts;
  s.part_count = 2;
  s.repeat = 3;
  s.overlap = Len(4);
  GLAY_MathFont font{};
  font.face = math_fonts::pinned("STIXTwoMath-Regular.otf");
  font.size_px = 16;
  GLAY_LogicalRect r = {{Len(100), Len(30)}, {Len(66), Len(8)}};
  GLAY_Fragment * f = fragment(glay_allocator_default(), {glay__math_item_glyphs(&font, &s, &r)}, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, true));
  // 500 - 100 - 66 = 334, and the baseline 9 below 30.
  EXPECT_EQ(walk(f, 0, 0, 4), (std::vector<Placed>{{7, 334, 39}, {8, 340, 39}, {8, 356, 39}, {8, 372, 39}}));
  glay_fragment_unref(f);
  f = fragment(glay_allocator_default(), {glay__math_item_glyphs(&font, &s, &r)}, flow(GMARK_CSS_WRITING_MODE_SIDEWAYS_LR));
  // The bottom of a box 500 high, 100 up.
  EXPECT_EQ(walk(f, 0, 3, 4), (std::vector<Placed>{{7, 39, 400}, {8, 39, 394}, {8, 39, 378}, {8, 39, 362}}));
  glay_fragment_unref(f);
}

// A line's rectangle holds its stroke, square ends and all.
TEST(MathItems, ALineCoversItsStroke) {
  auto rect = [](double i0, double b0, double i1, double b1, double thickness) {
    GLAY_MathItem it{};
    it.kind = GLAY_MATH_ITEM_LINE;
    it.from = {Len(i0), Len(b0)};
    it.to = {Len(i1), Len(b1)};
    it.thickness = Len(thickness);
    GLAY_Fragment * f = fragment(glay_allocator_default(), {it}, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB));
    const GLAY_LogicalRect & r = glay_fragment_math(f)->items[0].rect;
    std::vector<double> out = {Px(r.offset.inline_offset), Px(r.offset.block_offset), Px(r.size.inline_size), Px(r.size.block_size)};
    glay_fragment_unref(f);
    return out;
  };
  EXPECT_EQ(rect(10, 20, 110, 20, 4), (std::vector<double>{10, 18, 100, 4}));
  EXPECT_EQ(rect(10, 90, 10, 20, 4), (std::vector<double>{8, 20, 4, 70}));
  // 30 across and 40 along: half the thickness, 5, reaches 5 * 40/50 = 4 across and 3 along.
  EXPECT_EQ(rect(40, 10, 10, 50, 10), (std::vector<double>{6, 7, 38, 46}));
  EXPECT_EQ(rect(5, 6, 5, 6, 10), (std::vector<double>{5, 6, 0, 0}));
}

TEST(MathItems, AnItemThatIsNotOneOfItsKindIsRefused) {
  GLAY_MathStretched s{};
  GLAY_MathFont font{};
  font.face = math_fonts::pinned("STIXTwoMath-Regular.otf");
  font.size_px = 16;
  GLAY_LogicalRect r{};
  const GLAY_MathItem glyphs = glay__math_item_glyphs(&font, &s, &r), good = bar(0, 0, 1, 1);
  std::vector<GLAY_MathItem> bad;
  auto plant = [&](GLAY_MathItem it, auto change) {
    change(it);
    bad.push_back(it);
  };
  plant(good, [](GLAY_MathItem & i) { i.kind = static_cast<GLAY_MathItemKind>(0); });
  plant(good, [](GLAY_MathItem & i) { i.kind = static_cast<GLAY_MathItemKind>(5); });
  plant(good, [](GLAY_MathItem & i) { i.thickness = Len(1); });
  plant(good, [](GLAY_MathItem & i) { i.kind = GLAY_MATH_ITEM_LINE; });
  plant(good, [&](GLAY_MathItem & i) { i.glyphs = &s; });
  plant(good, [](GLAY_MathItem & i) {
    i.kind = GLAY_MATH_ITEM_ROUND;
    i.thickness = Len(1);
    i.radius.block_size = Len(-1);
  });
  plant(glyphs, [](GLAY_MathItem & i) { i.glyphs = nullptr; });
  plant(glyphs, [](GLAY_MathItem & i) { i.face = nullptr; });
  plant(glyphs, [](GLAY_MathItem & i) { i.size_px = -1; });
  plant(glyphs, [](GLAY_MathItem & i) { i.size_px = std::numeric_limits<double>::infinity(); });
  plant(glyphs, [](GLAY_MathItem & i) { i.size_px = std::nan(""); });
  Counting c;
  for (size_t i = 0; i < bad.size(); i++) {
    GLAY_Result got = GLAY_OK;
    EXPECT_EQ(fragment(&c.a, {good, bad[i]}, flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB), &got), nullptr) << i;
    EXPECT_EQ(got, GLAY_ERR_INTERNAL) << i;
  }
  EXPECT_EQ(c.live, 0);
  EXPECT_EQ(c.made, 0);
}

// The record is the builder's until it finishes and then the fragment's, a second one replaces the first, and none is lost.
TEST(MathItems, TheRecordIsFreedWithItsOwner) {
  Counting c;
  const GMARK_CSS_Flow h = flow(GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
  GLAY_Fragment * f = fragment(&c.a, {bar(0, 0, 1, 1)}, h);
  EXPECT_NE(c.live, 0);
  glay_fragment_unref(f);
  EXPECT_EQ(c.live, 0);
  GLAY_FragmentBuilder * b = nullptr;
  ASSERT_EQ(glay_fragment_builder_create(&c.a, box(), &h, &b, nullptr), GLAY_OK);
  const GLAY_MathItem one = bar(0, 0, 1, 1);
  bool clamped = false;
  for (int i = 0; i < 2; i++) {
    GLAY_FragmentMath * math = nullptr;
    ASSERT_EQ(glay__math_items_make(&c.a, &one, 1, &math, &clamped, nullptr), GLAY_OK);
    glay__fragment_builder_set_math(b, math);
  }
  glay_fragment_builder_discard(b);
  EXPECT_EQ(c.live, 0);
  EXPECT_EQ(glay_fragment_math(nullptr), nullptr);
  c.made = 0;
  c.fail_at = 0;
  GLAY_Result got = GLAY_OK;
  EXPECT_EQ(fragment(&c.a, {one}, h, &got), nullptr);
  EXPECT_EQ(got, GLAY_ERR_OOM);
  EXPECT_EQ(c.live, 0);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
