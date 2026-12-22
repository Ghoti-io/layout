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


// Floats in text (CSS 2 9.5; design.md 12, "Floats"): what the corpus's float-text cases cannot show. What it costs, what
// limits and failures do, and what text-fit, which no browser has, does beside floats.

#include "../test_helpers.h"

#include <functional>
#include <map>
#include <string>

namespace {

const char * const kSheet = "body{font:20px/20px Ahem} i{float:left;width:20px;height:30px} .r{float:right}";

std::string Repeat(const std::string & s, size_t n) {
  std::string out;
  for (size_t i = 0; i < n; i++) {
    out += s;
  }
  return out;
}

GLAY_Result Create(Page & p, const GLAY_Limits * limits, GLAY_Context ** c) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.limits = limits;
  return glay_context_create(&o, c, nullptr);
}

struct Cost {
  uint64_t steps, layouts;
};

Cost Measure(const std::string & body) {
  Page p(body, kSheet);
  Context cx(p);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(400, 600);
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
  glay_layout_result_unref(res);
  GLAY_ContextStats s = glay_context_stats(cx.c);
  return {s.float_steps, s.layouts};
}

// The size of the last fragment of the element `id`.
GLAY_LogicalSize SizeOf(const std::string & body, const char * id) {
  Page p(body, std::string(kSheet) + "div{width:200px} .f{text-fit:grow}");
  Context cx(p);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Environment env = viewport(400, 600);
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  GLAY_LogicalSize out{};
  std::function<void(const GLAY_Fragment *)> walk = [&](const GLAY_Fragment * f) {
    const GLAY_Box * b = glay_fragment_box(f);
    if (b && glay_box_node(b) == p.el(id)) {
      out = glay_fragment_size(f);
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      walk(glay_fragment_child(f, i));
    }
  };
  if (res) {
    walk(glay_layout_result_fragment(res));
  }
  glay_layout_result_unref(res);
  return out;
}

double WidthOfA(const std::string & body) { return glay_unit_to_px(SizeOf(body, "#a").inline_size); }
double HeightOfW(const std::string & body) { return glay_unit_to_px(SizeOf(body, "#w").block_size); }

} // namespace

// Four times the text with four times the floats is four times the steps, and half as much again at most for the depth of the space's tree:
// where every float is placed at once, where each waits for the next line, where lines are laid again without the
// float that was put beside them, where the floats pile up beside one line and the next, and where breaks clear them.
TEST(FloatText, ALongParagraphIsLinearInItsFloats) {
  const struct {
    const char * name, * part, * style;
  } kinds[] = {
      {"beside its line", "XX<i></i> XXX ", ""},
      {"below its line", "XXXXXXXXXXXXXXXXXXX<i style='width:40px'></i> XX ", ""},
      {"taken back", "XXXXXXX XXXXXXX<i style='width:100px'></i>XXXX ", ""},
      {"both sides", "X<i></i>X <i class=r></i>XX XXXX ", ""},
      {"many at a place", "X<i style='width:4px'></i><i style='width:3px;height:50px'></i><i></i> ", ""},
      {"only floats", "<b><i></i></b>", ""},
      {"no text fits", "<i style='width:390px'></i>XX ", ""},
      {"clear", "XX<i></i>XX<br style='clear:both'>", ""},
      {"balanced", "XX <i></i>XXX XX<i class=r></i> XXXX XXX XXXX XXXX XXXX X<br>", "text-wrap:balance"},
  };
  for (const auto & k : kinds) {
    SCOPED_TRACE(k.name);
    const auto body = [&](size_t n) { return "<div style='" + std::string(k.style) + "'>" + Repeat(k.part, n) + "</div>"; };
    const Cost small = Measure(body(100)), large = Measure(body(400));
    EXPECT_GT(small.steps, 100u);
    EXPECT_LT((double)large.steps, 6.5 * (double)small.steps) << small.steps << " and " << large.steps;
    EXPECT_LE(large.layouts, 4 * small.layouts + 8);
  }
}

TEST(FloatText, TooManyFloatsFail) {
  Page p("<div>" + Repeat("XX<i></i> ", 5) + "</div>", kSheet);
  for (uint32_t most : {4u, 5u}) {
    GLAY_Limits limits{};
    limits.max_floats = most;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(Create(p, &limits, &c), GLAY_OK);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(200, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), most == 5 ? GLAY_OK : GLAY_ERR_LIMIT);
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

// CSS Text 5, text-fit: "If any feature is active that would cause the inline size of the line box to change based on its
// block-axis position (such as float or initial-letter), scaling is disabled for the block."
TEST(FloatText, TextFitIsOffBesideFloats) {
  EXPECT_EQ(WidthOfA("<div class=f><span id=a>XXXX</span></div>"), 200);
  EXPECT_EQ(WidthOfA("<div class=f><span id=a>XXXX</span><i></i></div>"), 80);
  EXPECT_EQ(WidthOfA("<i></i><div class=f><span id=a>XXXX</span></div>"), 80);
  EXPECT_EQ(WidthOfA("<i></i><div style='height:40px'></div><div class=f><span id=a>XXXX</span></div>"), 200);
}

// CSS 2 9.5: a line "too small to contain any content" moves down. A break fits where floats leave exactly no room, which is
// both browsers' reading, and not where floats of the two sides cross, which is Chromium's. The height of `#w` says which.
TEST(FloatText, ABreakFitsInNoRoomAndNotBetweenFloatsThatCross) {
  const std::string text = "<br><span>XX</span></div>", root = "<div id=w style='display:flow-root;width:200px'>",
                    right = "<i class=r style='width:100px;height:40px'></i>";
  EXPECT_EQ(HeightOfW(root + right + "<i style='width:100px;height:60px'></i>" + text), 60);
  EXPECT_EQ(HeightOfW(root + "<i style='width:250px;height:40px'></i>" + text), 60);
  EXPECT_EQ(HeightOfW(root + right + "<div style='width:50px'><i style='width:150px;height:60px'></i></div>" + text), 80);
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
