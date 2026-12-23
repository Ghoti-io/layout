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

// CSS Shapes 2, `shape-inside` and `shape-padding`: where the lines of a box go that a shape holds. No browser lays any of it out, so
// every place is worked by hand from the text, with boxes 10px square for the text. What a shape leaves over a band (wrap.h) is also
// checked against its definition, point by point, on shapes made at random.

#include "../test_helpers.h"

extern "C" {
#include "../../src/core/fragment_internal.h"
#include "../../src/flow/wrap.h"
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

// What the caller's image_alpha gives.
struct Alpha {
  enum Fault { NONE, INVALID, NO_ALPHA, SHORT_ROWS, FAILS };
  Fault fault = NONE;
  double part = 0.5; // the share of each row that is opaque, from the left
  uint64_t most = 0; // the most pixels asked for in one call
  int calls = 0;
  std::vector<uint8_t> bytes;

  static GLAY_Result draw(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t width, uint32_t height, const uint8_t ** alpha,
      size_t * stride, bool * valid, GLAY_Error * error);
};

Alpha g_alpha;

GLAY_Result Alpha::draw(void *, GLAY_Node, GLAY_Pseudo, const GMARK_CSS_Value *, uint32_t width, uint32_t height, const uint8_t ** alpha,
    size_t * stride, bool * valid, GLAY_Error * error) {
  g_alpha.calls++;
  g_alpha.most = std::max(g_alpha.most, (uint64_t)width * height);
  switch (g_alpha.fault) {
    case INVALID: *valid = false; return GLAY_OK;
    case NO_ALPHA: return GLAY_OK;
    case FAILS: error->message = "no memory for the image"; return GLAY_ERR_OOM;
    default: break;
  }
  g_alpha.bytes.assign((size_t)width * height, 0);
  for (uint32_t y = 0; y < height; y++) {
    std::fill_n(g_alpha.bytes.begin() + (size_t)y * width, (size_t)(g_alpha.part * width), (uint8_t)255);
  }
  *alpha = g_alpha.bytes.data();
  *stride = g_alpha.fault == SHORT_ROWS ? width - 1 : width;
  return GLAY_OK;
}

// A page whose table draws images, and a context over it.
struct Drawn {
  Page page;
  GLAY_StyledTree table;
  GLAY_Limits limits{};
  Refused refused;
  GLAY_Context * c = nullptr;
  Drawn(const std::string & body, const std::string & sheet, bool draws = true, uint64_t steps = 0, uint64_t pixels = 0) : page(body, sheet) {
    table = *page.t();
    table.image_alpha = draws ? &Alpha::draw : nullptr;
    limits.max_shape_steps = steps;
    limits.max_shape_pixels = pixels;
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = &table;
    o.registry = registry();
    o.limits = &limits;
    o.strict = false;
    o.refused = &Refused::fn;
    o.refused_user = &refused;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  }
  Drawn(const Drawn &) = delete;
  Drawn & operator=(const Drawn &) = delete;
  ~Drawn() {
    glay_context_destroy(c);
  }
  GLAY_Result result() {
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(300, 600);
    GLAY_Result r = glay_context_layout(c, &env, &res, nullptr);
    glay_layout_result_unref(res);
    return r;
  }
  // Every fragment's place and size, in preorder.
  std::vector<int32_t> flat() {
    std::vector<int32_t> out;
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Environment env = viewport(300, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
    std::function<void(const GLAY_Fragment *)> walk = [&](const GLAY_Fragment * f) {
      GLAY_LogicalSize s = glay_fragment_size(f);
      out.insert(out.end(), {glay_unit_to_raw(s.inline_size), glay_unit_to_raw(s.block_size)});
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
        out.insert(out.end(), {glay_unit_to_raw(at.inline_offset), glay_unit_to_raw(at.block_offset)});
        walk(glay_fragment_child(f, i));
      }
    };
    if (res) {
      walk(glay_layout_result_fragment(res));
    }
    glay_layout_result_unref(res);
    return out;
  }
  // Where an element's fragment is, in px from the page's corner: every box here is in a horizontal, left-to-right flow but where a test says.
  std::vector<double> at(const char * selector) {
    std::vector<double> out;
    const void * node = page.el(selector);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport(300, 600);
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    std::function<void(const GLAY_Fragment *, double, double)> walk = [&](const GLAY_Fragment * f, double x, double y) {
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && glay_box_node(b) == node) {
        out = {x, y};
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
        walk(glay_fragment_child(f, i), x + glay_unit_to_px(o.inline_offset), y + glay_unit_to_px(o.block_offset));
      }
    };
    if (res) {
      walk(glay_layout_result_fragment(res), 0, 0);
    }
    glay_layout_result_unref(res);
    return out;
  }
};


const char * const kSheet =
    "body{width:300px;font:10px/10px Ahem} .s{width:100px;height:100px} i{display:inline-block;width:10px;height:10px;vertical-align:top}"
    ".first::first-line{line-height:20px}";

std::string Boxes(int n) {
  std::string out;
  for (int k = 0; k < n; k++) {
    out += "<i id=i" + std::to_string(k) + "></i>";
  }
  return out;
}

using P = std::vector<double>;

// The lines of the `<i>`s of a page: the block position of each, and where the boxes on it are.
struct Lines {
  std::vector<std::pair<double, P>> at;
  double height = -1; // of the box .s
  std::vector<std::string> refused;
};

Lines Of(const std::string & body, bool draws = true, uint64_t steps = 0) {
  Lines out;
  Drawn d(body, kSheet, draws, steps);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(300, 600);
  EXPECT_EQ(glay_context_layout(d.c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "") << " " << body;
  std::vector<std::pair<double, double>> found;
  std::function<void(const GLAY_Fragment *, double, double)> walk = [&](const GLAY_Fragment * f, double x, double y) {
    const GLAY_Box * b = glay_fragment_box(f);
    const auto * n = b && !glay_box_anonymous(b) ? static_cast<const GMARK_Tree_Node *>(glay_box_node(b)) : nullptr;
    if (n && n == d.page.el(".s")) {
      out.height = glay_unit_to_px(glay_fragment_size(f).block_size);
    }
    if (n && std::string(gmark_tree_element_local_name(n)) == "i") {
      found.push_back({y, x});
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      walk(glay_fragment_child(f, i), x + glay_unit_to_px(o.inline_offset), y + glay_unit_to_px(o.block_offset));
    }
  };
  if (res) {
    walk(glay_layout_result_fragment(res), 0, 0);
  }
  glay_layout_result_unref(res);
  std::sort(found.begin(), found.end());
  for (auto [y, x] : found) {
    if (out.at.empty() || out.at.back().first != y) {
      out.at.push_back({y, {}});
    }
    out.at.back().second.push_back(x);
  }
  out.refused = d.refused.features;
  return out;
}

Lines Held(const std::string & style, int n, const std::string & after = "") {
  return Of("<div class=s style='" + style + "'>" + Boxes(n) + "</div>" + after);
}

using L = std::vector<std::pair<double, P>>;

P Row(double from, int n) {
  P out;
  for (int k = 0; k < n; k++) {
    out.push_back(from + 10 * k);
  }
  return out;
}

P Join(P a, const P & b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

} // namespace

TEST(ShapeInside, LinesAreInTheShapeAndBelowTheBox) {
  // 20 to 90 across and 20 to 70 down: 7 on each of 5 lines, and what is left goes on below the box, at its whole width.
  EXPECT_EQ(Held("shape-inside:inset(20px 10px 30px 20px)", 37).at,
      (L{{20, Row(20, 7)}, {30, Row(20, 7)}, {40, Row(20, 7)}, {50, Row(20, 7)}, {60, Row(20, 7)}, {100, Row(0, 2)}}));
  // A slope is as narrow as at the end of the line where it is narrowest: at 10 down, 90.
  EXPECT_EQ(Held("shape-inside:polygon(0 0,100px 0,0 100px)", 18).at, (L{{0, Row(0, 9)}, {10, Row(0, 8)}, {20, Row(0, 1)}}));
  // Nothing of the shape in the box: no line in it.
  EXPECT_EQ(Held("shape-inside:inset(0 0 0 100px)", 1).at, (L{{100, {0}}}));
  EXPECT_EQ(Held("shape-inside:circle(0)", 1).at, (L{{100, {0}}}));
}

TEST(ShapeInside, ALineIsInEveryPieceOfTheShape) {
  const std::string u = "shape-inside:polygon(0 0,30px 0,30px 20px,70px 20px,70px 0,100px 0,100px 100px,0 100px)";
  EXPECT_EQ(Held(u, 13).at, (L{{0, Join(Row(0, 3), Row(70, 3))}, {10, Join(Row(0, 3), Row(70, 3))}, {20, {0}}}));
  // The pieces are one line: to `::first-line`, and to a clamp.
  EXPECT_EQ(Of("<div class='s first' style='" + u + "'>" + Boxes(7) + "</div>").at, (L{{0, Join(Row(0, 3), Row(70, 3))}, {20, {0}}}));
  EXPECT_EQ(Held("height:auto;line-clamp:2 no-ellipsis;" + u, 19).height, 20);
  // Its mark, 10px wide, is at the end of the line, so in the last piece.
  const Lines marked = Held("height:auto;line-clamp:1 \"X\";" + u, 19); // (with the lines it hides)
  ASSERT_FALSE(marked.at.empty());
  EXPECT_EQ(marked.at[0].first, 0);
  EXPECT_EQ(marked.at[0].second, Join(Row(0, 3), Row(70, 2)));
  // What needs more than one piece has goes to where one is as wide.
  const Lines wide = Of("<div class=s style='" + u + "'><i style='width:40px'></i></div>");
  EXPECT_EQ(wide.at, (L{{20, {0}}}));
}

TEST(ShapeInside, TheFillRuleOfAShapeThatCrossesItself) {
  // A square, and in it one drawn the same way round: a hole by the even-odd rule, and none by the winding number.
  const std::string two = "0 0,100px 0,100px 100px,0 100px,0 0,30px 10px,70px 10px,70px 20px,30px 20px,30px 10px)";
  EXPECT_EQ(Held("shape-inside:polygon(evenodd," + two, 17).at, (L{{0, Row(0, 10)}, {10, Join(Row(0, 3), Row(70, 3))}, {20, {0}}}));
  EXPECT_EQ(Held("shape-inside:polygon(" + two, 21).at, (L{{0, Row(0, 10)}, {10, Row(0, 10)}, {20, {0}}}));
  // Drawn twice, its edges on one another, is once by the winding number, with a padding too, and nothing by the even-odd rule.
  const std::string twice = "20px 20px,80px 20px,80px 80px,20px 80px,20px 20px,80px 20px,80px 80px,20px 80px)";
  EXPECT_EQ(Held("shape-inside:polygon(" + twice, 7).at, (L{{20, Row(20, 6)}, {30, {20}}}));
  EXPECT_EQ(Held("shape-padding:10px;shape-inside:polygon(" + twice, 5).at, (L{{30, Row(30, 4)}, {40, {30}}}));
}

TEST(ShapeInside, TheBoxTheShapeIsOf) {
  // A content box from 20 to 80 in a border box of 100, which 10px of border and 10px of padding are round.
  const auto of = [](const std::string & shape, int n) {
    return Of("<div style='width:60px;height:60px;padding:10px;border:10px solid;shape-inside:" + shape + "'>" + Boxes(n) + "</div>").at;
  };
  EXPECT_EQ(of("inset(10px)", 5), (L{{30, Row(30, 4)}, {40, {30}}}));
  EXPECT_EQ(of("inset(10px) content-box", 5), of("inset(10px)", 5));
  EXPECT_EQ(of("inset(30px) border-box", 5), (L{{30, Row(30, 4)}, {40, {30}}}));
  EXPECT_EQ(of("border-box inset(40px)", 3), (L{{40, Row(40, 2)}, {50, {40}}}));
  EXPECT_EQ(of("inset(30px) padding-box", 3), (L{{40, Row(40, 2)}, {50, {40}}}));
  // One that reaches past the content area leaves all of it: "subtracting the shape from the element's content area".
  EXPECT_EQ(of("border-box", 7), (L{{20, Row(20, 6)}, {30, {20}}}));
}

TEST(ShapeInside, ACircle) {
  // Radius 50. A box 10px wide fits from sqrt(50^2 - 5^2) above the center, so from 1px down, where the circle is 9.95 to either side; and
  // over 11 to 21 it is as wide as at 11, sqrt(50^2 - 39^2) = 31.29 to either side.
  const Lines l = Held("shape-inside:circle()", 7);
  ASSERT_EQ(l.at.size(), 2u);
  EXPECT_EQ(l.at[0].first, 1);
  EXPECT_EQ(l.at[0].second, (P{40.0625}));
  EXPECT_EQ(l.at[1].first, 11);
  EXPECT_EQ(l.at[1].second, Row(18.71875, 6));
}

TEST(ShapeInside, PaddingIsADistanceFromTheShape) {
  EXPECT_EQ(Held("shape-inside:inset(10px);shape-padding:10px", 7).at, (L{{20, Row(20, 6)}, {30, Row(20, 1)}}));
  // (Of the containing block's inline size, the body's: 5%.)
  EXPECT_EQ(Held("shape-inside:inset(5px);shape-padding:5%", 7).at, (L{{20, Row(20, 6)}, {30, Row(20, 1)}}));
  // So far inside a circle is a smaller one.
  EXPECT_EQ(Held("shape-inside:circle();shape-padding:10px", 40).at, Held("shape-inside:circle(40px)", 40).at);
  // Round a corner that stands into the area it is an arc: 10px from (50, 50) at 5px below it is sqrt(10^2 - 5^2) = 8.66 to its right.
  EXPECT_EQ(Of("<div class=s style='shape-inside:polygon(50px 0,100px 0,100px 100px,0 100px,0 50px,50px 50px);shape-padding:10px'>"
               "<i></i><br><i style='height:35px'></i><br><i></i></div>").at,
      (L{{10, {60}}, {20, {60}}, {55, {58.671875}}}));
  EXPECT_EQ(Held("shape-inside:auto;shape-padding:10px", 1).at, (L{{0, {0}}}));
}

TEST(ShapeInside, OfTheShapeOutside) {
  // `auto` margins are 100 to either side of it, and in the margin box the shape is of.
  EXPECT_EQ(Held("margin:0 auto;shape-outside:inset(0 110px);shape-inside:outside-shape", 9).at, (L{{0, Row(110, 8)}, {10, {110}}}));
  const std::string inside = ";shape-inside:outside-shape";
  EXPECT_EQ(Held("shape-outside:inset(10px)" + inside, 9).at, (L{{10, Row(10, 8)}, {20, Row(10, 1)}}));
  // "computed based on the shape defined by the shape-outside and shape-margin properties".
  {
    // (The corners of what is grown are round: at 10px down it is from 20px on, and a unit's error of the arc there is a few across.)
    const Lines l = Held("shape-outside:inset(20px);shape-margin:10px" + inside, 1);
    ASSERT_EQ(l.at.size(), 1u);
    EXPECT_EQ(l.at[0].first, 10);
    EXPECT_NEAR(l.at[0].second[0], 20, 0.05);
  }
  EXPECT_EQ(Held("shape-outside:circle(30px);shape-margin:10px" + inside, 40).at, Held("shape-inside:circle(40px)", 40).at);
  EXPECT_EQ(Held("shape-outside:none" + inside, 1).at, (L{{0, {0}}}));
  // Its box is the margin box, and this property's own the content box.
  const std::string left = "polygon(0 0,50px 0,50px 100px,0 100px)";
  EXPECT_EQ(Held("padding-left:20px;shape-outside:" + left + inside, 4).at, (L{{0, Row(20, 3)}, {10, {20}}}));
  EXPECT_EQ(Held("padding-left:20px;shape-inside:" + left, 6).at, (L{{0, Row(20, 5)}, {10, {20}}}));
}

TEST(ShapeInside, AnAutomaticHeightEndsWithTheShape) {
  const std::string shape = "height:auto;shape-inside:polygon(0 0,50px 0,50px 40px,0 40px)";
  const L four = {{0, Row(0, 5)}, {10, Row(0, 5)}, {20, Row(0, 5)}, {30, Row(0, 5)}};
  Lines l = Held(shape, 21);
  EXPECT_EQ(l.height, 40);
  L want = four;
  want.push_back({40, {0}});
  EXPECT_EQ(l.at, want);
  EXPECT_EQ(Held(shape, 3).height, 10);
  // No shape is left in what a min-height adds; a max-height ends it sooner.
  l = Held(shape + ";min-height:60px", 21);
  EXPECT_EQ(l.height, 60);
  want.back().first = 60;
  EXPECT_EQ(l.at, want);
  l = Held(shape + ";max-height:20px", 11);
  EXPECT_EQ(l.height, 20);
  EXPECT_EQ(l.at, (L{{0, Row(0, 5)}, {10, Row(0, 5)}, {20, {0}}}));
}

TEST(ShapeInside, AShapeOfAnAutomaticHeightIsLaidOutTwice) {
  // Without it, 2 lines: 20px. In that a circle of radius 10 around (50, 10), in which a box 10px square fits from 2px down, where
  // the circle is sqrt(10^2 - 8^2) = 6 to either side.
  const Lines l = Held("height:auto;shape-inside:circle()", 16);
  EXPECT_EQ(l.height, 20);
  EXPECT_EQ(l.at, (L{{2, {44}}, {20, Row(0, 10)}, {30, Row(0, 5)}}));
  // And what comes after the box is after that height.
  EXPECT_EQ(Of("<div class=s style='height:auto;shape-inside:inset(50% 0 0 0)'>" + Boxes(20) + "</div><i></i>").height, 20);
}

TEST(ShapeInside, ItHoldsTheLinesOfTheBoxesInIt) {
  const std::string shape = "<div class=s style='shape-inside:inset(20px 10px 30px 20px)'>";
  EXPECT_EQ(Of(shape + "<div>" + Boxes(2) + "</div><p style='margin:0'>" + Boxes(1) + "</p></div>").at, (L{{20, Row(20, 2)}, {30, {20}}}));
  // A block goes where it went; its lines do not.
  EXPECT_EQ(Of(shape + "<div style='margin-left:50px'>" + Boxes(5) + "</div></div>").at, (L{{20, Row(50, 4)}, {30, {50}}}));
  // Both shapes, where a box in it has one: 30 to 60.
  EXPECT_EQ(Of(shape + "<div style='height:50px;shape-inside:polygon(30px 0,60px 0,60px 50px,30px 50px)'>" + Boxes(4) + "</div></div>").at,
      (L{{20, Row(30, 3)}, {30, {30}}}));
  // After the box nothing is left of it.
  EXPECT_EQ(Of(shape + "</div><div>" + Boxes(1) + "</div>").at, (L{{100, {0}}}));
  // The margin of its first box is the box's own, and the shape begins below it.
  EXPECT_EQ(Of("<div class=s style='shape-inside:inset(20px)'><div style='margin-top:7px'>" + Boxes(1) + "</div></div>").at, (L{{27, {20}}}));
}

TEST(ShapeInside, WhereItAppliesAndWhereNot) {
  EXPECT_EQ(Held("shape-inside:display", 1).at, (L{{0, {0}}}));
  EXPECT_EQ(Of("<div class=s style='shape-inside:display'><div style='display:flow-root'>X</div></div>").refused, (std::vector<std::string>{}));
  EXPECT_EQ(Held("display:inline-block;shape-inside:inset(20px)", 1).at, (L{{0, {0}}}));
  EXPECT_EQ(Held("display:table-cell;shape-inside:inset(20px)", 1).at, (L{{0, {0}}}));
  EXPECT_EQ(Held("float:left;shape-inside:inset(20px)", 1).at, (L{{20, {20}}}));
  EXPECT_EQ(Held("position:absolute;top:5px;shape-inside:inset(20px)", 1).at, (L{{25, {20}}}));
  EXPECT_EQ(Held("display:flow-root;shape-inside:inset(20px)", 1).at, (L{{20, {20}}}));
  EXPECT_EQ(Held("shape-inside:path(\"M 20 20 q\")", 1).at, (L{{0, {0}}})) << "a path that cannot be read is no shape";
}

TEST(ShapeInside, FloatsAreInTheShape) {
  // From 20 to 90, and from 20 to 70 down. "Floats will avoid exclusion areas" (css-exclusions-1): at the shape's edge, the lines beside it.
  const std::string shape = "<div class=s style='shape-inside:inset(20px 10px 30px 20px)'>";
  const std::string at = "'><i style='height:30px;width:40px'></i></";
  EXPECT_EQ(Of(shape + "<b style='float:left" + at + "b>" + Boxes(6) + "</div>").at, (L{{20, {20, 60, 70, 80}}, {30, {60, 70, 80}}}));
  EXPECT_EQ(Of(shape + "<b style='float:right" + at + "b>" + Boxes(6) + "</div>").at, (L{{20, {20, 30, 40, 50}}, {30, {20, 30, 40}}}));
  EXPECT_EQ(Of(shape + "<p style='margin:0;float:left" + at + "p>" + Boxes(3) + "</div>").at, (L{{20, {20, 60, 70, 80}}}));
  // The margin box is what goes in it; a second one, 40px wide, has no room beside the first, nor any below it that is 30px high.
  EXPECT_EQ(Of(shape + "<p style='margin:5px;float:left" + at + "p></div>").at, (L{{25, {25}}}));
  EXPECT_EQ(Of(shape + "<b style='float:left" + at + "b><b style='float:left" + at + "b></div>").at, (L{{20, {20}}, {100, {0}}}));
  // What fits beside neither goes below what is in its way.
  EXPECT_EQ(Of(shape + "<b style='float:left;width:40px;height:33px'></b><i style='width:60px'></i></div>").at, (L{{53, {20}}}));
  // One that is higher than the shape is below the content box.
  EXPECT_EQ(Of(shape + "<b style='float:left;width:40px;height:133px'></b><i style='width:80px'></i></div>").at, (L{{233, {0}}}));
  // In a circle of radius 50 a box 20px wide first fits 2px down, where the circle is sqrt(50^2 - 48^2) = 14 to either side.
  EXPECT_EQ(Of("<div class=s style='shape-inside:circle(50px)'><b style='float:left'><i style='width:20px;height:20px'></i></b></div>").at, (L{{2, {36}}}));
  // Each of two pieces: a float at the start is in the first, one at the end in the last.
  const std::string two = "<div class=s style='shape-inside:polygon(0 0,30px 0,30px 100px,70px 100px,70px 0,100px 0,100px 100px,0 100px)'>";
  EXPECT_EQ(Of(two + "<b style='float:left'><i></i></b><b style='float:right'><i></i></b></div>").at, (L{{0, {0, 90}}}));
}

TEST(ShapeInside, TheContentOfAFloatThatIsNotAllInTheShape) {
  // Its margins say it has no width, so it stays where it is, 40px wide at 0: its lines are where the shape begins, 20 in and 20 down.
  const std::string shape = "<div class=s style='shape-inside:inset(20px)'>";
  for (const char * tag : {"p", "span"}) {
    EXPECT_EQ(Of(shape + "<" + tag + " style='float:left;width:40px;margin:0 -40px 0 0'>" + Boxes(3) + "</" + tag + "></div>").at,
        (L{{20, Row(20, 2)}, {30, {20}}}))
        << tag;
    // What overflows one that is in the shape: 20px high from 20 on, 60px of lines, of which those below 80 have no room before 100.
    EXPECT_EQ(Of(shape + "<" + tag + " style='float:left;width:10px;height:20px;margin:0'>" + Boxes(7) + "</" + tag + "></div>").at,
        (L{{20, {20}}, {30, {20}}, {40, {20}}, {50, {20}}, {60, {20}}, {70, {20}}, {100, {20}}}))
        << tag;
  }
}

TEST(ShapeInside, TheOtherWays) {
  // From the right, in a shape 20 from the left and 10 from the right: a fragment's offset is from its line's start.
  EXPECT_EQ(Held("direction:rtl;shape-inside:inset(20px 10px 30px 20px)", 8).at, (L{{20, Row(10, 7)}, {30, {10}}}));
  // The piece at the right is the first of two.
  EXPECT_EQ(Held("direction:rtl;shape-inside:polygon(0 0,20px 0,20px 90px,40px 90px,40px 0,100px 0,100px 100px,0 100px)", 7).at, (L{{0, Join(Row(0, 6), {80})}}));
  // Of lines that begin at the bottom, the one there is.
  EXPECT_EQ(Held("writing-mode:sideways-lr;shape-inside:polygon(0 0,100px 0,100px 100px,0 100px,0 40px,90px 40px,90px 20px,0 20px)", 7).at,
      (L{{0, Join(Row(0, 6), {80})}}));
  // Lines downward, the first at the right: 10 in from there, and 20 down.
  EXPECT_EQ(Held("writing-mode:vertical-rl;shape-inside:inset(20px 10px 30px 20px)", 6).at, (L{{10, Row(20, 5)}, {20, {20}}}));
  EXPECT_EQ(Held("writing-mode:vertical-lr;shape-inside:inset(20px 10px 30px 20px)", 6).at, (L{{20, Row(20, 5)}, {30, {20}}}));
}

TEST(ShapeInside, AnInitialLetter) {
  const std::string letter = "<span style='initial-letter:2;initial-letter-wrap:none;display:inline-block;width:20px;height:20px'></span>";
  // Beside it, where the shape begins; the letter reaches 2px above the line's cap height, as without a shape.
  const Lines with = Of("<div class=s style='shape-inside:inset(20px 10px 30px 20px)'>" + letter + Boxes(11) + "</div>");
  const Lines without = Of("<div class=s style='width:70px'>" + letter + Boxes(11) + "</div>");
  ASSERT_EQ(with.at.size(), without.at.size());
  for (size_t k = 0; k < with.at.size(); k++) {
    P moved = without.at[k].second;
    for (double & x : moved) x += 20;
    EXPECT_EQ(with.at[k].first, without.at[k].first + 20);
    EXPECT_EQ(with.at[k].second, moved);
  }
}

TEST(ShapeInside, AnImageIsDrawnByTheCaller) {
  g_alpha = Alpha{};
  const std::string image = "shape-inside:url(a.png)";
  EXPECT_EQ(Held(image, 6).at, (L{{0, Row(0, 5)}, {10, {0}}}));
  EXPECT_EQ(g_alpha.most, 10000u);
  EXPECT_EQ(Held(image + ";shape-padding:10px", 4).at, (L{{10, Row(10, 3)}, {20, {10}}}));
  EXPECT_EQ(Held("shape-inside:outside-shape;shape-outside:url(a.png);shape-margin:10px", 7).at[0].second.size(), 6u);
  // Drawn over the content box, whose height is what it is without the image: one line, and with it the rest is below.
  EXPECT_EQ(Held(image + ";height:auto", 7).at, (L{{0, Row(0, 5)}, {10, Row(0, 2)}}));
  g_alpha.part = 0;
  EXPECT_EQ(Held(image, 1).at, (L{{100, {0}}}));
  g_alpha.fault = Alpha::INVALID;
  EXPECT_EQ(Held(image, 1).at, (L{{0, {0}}}));
  for (auto [fault, says] : {std::pair{Alpha::NO_ALPHA, GLAY_ERR_INVALID}, {Alpha::SHORT_ROWS, GLAY_ERR_INVALID}, {Alpha::FAILS, GLAY_ERR_OOM}}) {
    g_alpha.fault = fault;
    Drawn d("<div class=s style='" + image + "'>X</div>", kSheet);
    EXPECT_EQ(d.result(), says) << fault;
  }
  g_alpha = Alpha{};
  const Lines none = Of("<div class=s style='" + image + "'>" + Boxes(1) + "</div>", false);
  EXPECT_EQ(none.refused, (std::vector<std::string>{"shape-inside: an image, with no image_alpha callback in the styled tree (-)"}));
}

TEST(ShapeInside, TheSearchIsBounded) {
  // A piece too wide for a tall shape is looked for down to its end, a px at a time.
  const std::string tall = "<div class=s style='height:100000px;shape-inside:polygon(0 0,100px 0,0 100%)'><i style='width:99.99px'></i><i style='width:100px'></i></div>";
  Drawn few(tall, kSheet, true, 100), all(tall, kSheet);
  EXPECT_EQ(few.result(), GLAY_ERR_LIMIT);
  EXPECT_EQ(all.result(), GLAY_OK);
  // What each line looks at is counted together: 190 lines between four teeth, each of two edges as high as they all are.
  auto least = [&](int lines) {
    std::string shape;
    for (int x = 0; x < 100; x += 25) {
      const std::string l = std::to_string(x), r = std::to_string(x + 20), n = std::to_string(x + 25);
      shape += l + "px 0," + r + "px 0," + r + "px 1990px," + n + "px 1990px,";
    }
    const std::string body = "<div class=s style='height:2000px;shape-inside:polygon(" + shape + "100px 100%,0 100%)'>" + Boxes(8 * lines) + "</div>";
    uint64_t lo = 1, hi = 100000;
    while (lo < hi) {
      const uint64_t mid = lo + (hi - lo) / 2;
      Drawn d(body, kSheet, true, mid);
      if (d.result() == GLAY_OK) {
        hi = mid;
      }
      else {
        lo = mid + 1;
      }
    }
    return lo;
  };
  const uint64_t one = least(1), all_lines = least(190);
  EXPECT_GT(all_lines, 190u * 8u) << one;
  EXPECT_LT(all_lines, 190u * 100u) << one;
  EXPECT_LT(one, all_lines / 2);
  // Lines in a shape with as many corners: the work grows as they do.
  auto steps = [](int n) {
    std::string shape = "0 0";
    for (int i = 0; i < n; i++) {
      shape += ",100px " + std::to_string(20 * i) + "px,90px " + std::to_string(20 * i + 10) + "px";
    }
    Drawn d("<div class=s style='height:" + std::to_string(20 * n) + "px;shape-inside:polygon(" + shape + ",0 " + std::to_string(20 * n) + "px)'>" +
            Boxes(9 * n) + "</div>", kSheet);
    EXPECT_EQ(d.result(), GLAY_OK);
    return (double)glay_context_stats(d.c).float_steps;
  };
  const double small = steps(50), large = steps(200);
  EXPECT_GT(small, 500);
  EXPECT_LT(large, 6 * small) << small << " and " << large;
}

// An allocation that fails ends the layout, loses nothing, and the next layout of the same context is as if it had not.
TEST(ShapeInside, EveryAllocationCanFail) {
  struct Counted {
    long count = 0, fail_at = -1, live = 0;
    void * take(void * p) {
      if (count++ == fail_at) {
        std::free(p);
        return nullptr;
      }
      live += p != nullptr;
      return p;
    }
  };
  Page page("<div class=s style='height:auto;shape-inside:polygon(0 0,40px 0,50% 50%,60px 0,100px 0,100px 100px,0 100px);shape-padding:2px'>" +
          Boxes(12) + "<i style='float:left'></i>" + Boxes(3) + "</div>", kSheet);
  long failed = 0;
  int32_t whole = -1;
  for (long at = -1;; at++) {
    Counted n;
    GLAY_Allocator a{&n, [](void * c, size_t size) { return static_cast<Counted *>(c)->take(std::malloc(size ? size : 1)); },
        [](void * c, size_t k, size_t size) { return static_cast<Counted *>(c)->take(std::calloc(k ? k : 1, size ? size : 1)); },
        [](void * c, void * old, size_t size) -> void * {
          Counted * k = static_cast<Counted *>(c);
          if (k->count++ == k->fail_at) {
            return nullptr;
          }
          k->live += !old;
          return std::realloc(old, size ? size : 1);
        },
        [](void * c, void * p) {
          static_cast<Counted *>(c)->live -= p != nullptr;
          std::free(p);
        }};
    GLAY_ContextOptions o = glay_context_options_default();
    GLAY_Context * c = nullptr;
    GLAY_Environment env = viewport(300, 600);
    o.fonts = glay_test_fonts(true);
    o.tree = page.t();
    o.registry = registry();
    o.allocator = &a;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    n.count = 0;
    n.fail_at = at;
    auto high = [&](GLAY_Result * r) {
      GLAY_LayoutResult * res = nullptr;
      *r = glay_context_layout(c, &env, &res, nullptr);
      int32_t out = -1;
      std::function<void(const GLAY_Fragment *)> walk = [&](const GLAY_Fragment * f) {
        const GLAY_Box * b = glay_fragment_box(f);
        if (b && glay_box_node(b) == page.el(".s")) {
          out = glay_unit_to_raw(glay_fragment_size(f).block_size);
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
    };
    GLAY_Result r;
    const int32_t first = high(&r);
    const bool past = n.count <= at;
    if (at < 0) {
      whole = first;
      ASSERT_GT(whole, 0);
    }
    if (r == GLAY_OK) {
      ASSERT_EQ(first, whole) << at;
    }
    else {
      ASSERT_EQ(r, GLAY_ERR_OOM) << at;
      failed++;
      n.fail_at = -1;
      ASSERT_EQ(high(&r), whole) << at;
      ASSERT_EQ(r, GLAY_OK) << at;
    }
    glay_context_destroy(c);
    ASSERT_EQ(n.live, 0) << at;
    if (at >= 0 && past) {
      break;
    }
  }
  EXPECT_GT(failed, 100);
}

TEST(ShapeInside, AChangeIsLaidOutAgain) {
  const std::string in = "'><div id=a><i></i><i></i></div><div>" + Boxes(12) + "</div></div>";
  for (const char * to : {"shape-inside:inset(20px)", "shape-inside:auto", "shape-inside:circle()", "shape-inside:inset(10px);shape-padding:7px", "shape-inside:circle();height:auto"}) {
    Drawn live(std::string("<div id=s class=s style='shape-inside:inset(10px)") + in, kSheet), fresh(std::string("<div id=s class=s style='") + to + in, kSheet);
    const std::vector<int32_t> before = live.flat();
    ASSERT_NE(before, fresh.flat());
    ASSERT_EQ(gmark_tree_element_set_attribute(live.page.el("#s"), nullptr, nullptr, "style", to, std::strlen(to)), GMARK_TREE_OK);
    live.page.sync();
    GLAY_Change change{live.page.el("#s"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(live.c, &change, 1, nullptr), GLAY_OK);
    EXPECT_EQ(live.flat(), fresh.flat()) << to;
  }
}

// The stretches over a band are those of the text: a point is in one where every point as far from it as the padding, at every height of
// the band, is in the shape, or as near to it as the margin.
TEST(ShapeInside, WhatAShapeLeavesIsWhatTheTextSays) {
  std::mt19937 rng(20261222);
  const GLAY_Allocator * a = glay_allocator_default();
  int free = 0, held = 0;
  for (int round = 0; round < 400; round++) {
    const auto pick = [&](int lo, int hi) { return (double)std::uniform_int_distribution<int>(lo, hi)(rng); };
    const int n = (int)pick(3, 8);
    std::vector<std::pair<double, double>> v;
    for (int i = 0; i < n; i++) v.push_back({pick(0, 40) * 2.5, pick(0, 40) * 2.5});
    std::vector<GLAY_ShapeEdge> edge;
    for (int i = 0; i < n; i++) {
      auto p = v[i], q = v[(i + 1) % n];
      const bool up = p.second > q.second;
      if (up) std::swap(p, q);
      edge.push_back({p.first, p.second, q.first, q.second, up});
    }
    GLAY_ShapeEdges edges{};
    edges.edge = edge.data();
    edges.count = edge.size();
    edges.even_odd = round & 1;
    const double margin = round % 3 == 1 ? pick(1, 12) : 0, padding = round % 4 >= 2 ? pick(1, 8) : 0;
    const auto distance = [&](double x, double y) {
      double best = 1e9;
      for (const GLAY_ShapeEdge & e : edge) {
        const double dx = e.x1 - e.x0, dy = e.y1 - e.y0, l2 = dx * dx + dy * dy;
        const double t = l2 > 0 ? std::clamp(((x - e.x0) * dx + (y - e.y0) * dy) / l2, 0.0, 1.0) : 0;
        best = std::min(best, std::hypot(e.x0 + t * dx - x, e.y0 + t * dy - y));
      }
      return best;
    };
    const auto inside = [&](double x, double y) {
      int w = 0;
      for (const GLAY_ShapeEdge & e : edge) {
        if (e.y0 <= y && y < e.y1 && e.x0 + (e.x1 - e.x0) * (y - e.y0) / (e.y1 - e.y0) < x) w += e.up ? -1 : 1;
      }
      return (edges.even_odd ? w & 1 : w != 0) || (margin > 0 && distance(x, y) < margin);
    };
    GLAY_WrapShape * shape = nullptr;
    GLAY_WrapContext * wrap = nullptr;
    GLAY_WrapWork work{0, (uint64_t)1 << 26};
    ASSERT_EQ(glay__wrap_shape_create(a, &edges, margin, padding, &work, &shape, nullptr), GLAY_OK);
    const GLAY_LogicalRect rect = {{U(-50), U(-50)}, {U(200), U(200)}};
    ASSERT_EQ(glay__wrap_create(a, nullptr, shape, {U(0), U(0)}, &rect, &wrap, nullptr), GLAY_OK);
    if (!round) {
      // Two that keep lines out of the same place, for all and for the content of one box (which only its address says here), are not the same.
      GLAY_WrapContext * all = nullptr, * part = nullptr;
      const int box = 0;
      ASSERT_EQ(glay__wrap_exclude(a, wrap, shape, {U(0), U(0)}, GLAY_EXCLUSION_BOTH, &all, nullptr), GLAY_OK);
      ASSERT_EQ(glay__wrap_exclude(a, wrap, shape, {U(0), U(0)}, GLAY_EXCLUSION_BOTH, &part, nullptr), GLAY_OK);
      EXPECT_TRUE(glay__wrap_equal(all, part));
      glay__wrap_within(part, reinterpret_cast<const GLAY_Box *>(&box));
      EXPECT_FALSE(glay__wrap_equal(all, part));
      glay__wrap_unref(all);
      glay__wrap_unref(part);
    }
    GLAY_WrapRoom room{};
    room.a = a;
    for (int band = 0; band < 6; band++) {
      const double top = pick(-10, 100) + 0.37, high = pick(1, 20);
      const GLAY_WrapLine line = {-50, 150, false, nullptr, 0};
      ASSERT_EQ(glay__wrap_room(wrap, &line, top, high, -50, 150, &room, &work, nullptr), GLAY_OK);
      // A coarse look at each half px: free where all the points are in, held where one is clearly out; `slack` px of doubt at the ends.
      const double slack = 0.6;
      const auto all_in = [&](double x, double grow) {
        for (double y = top; y <= top + high + 1e-9; y += 0.25) {
          if (padding == 0) {
            if (!inside(x, y)) return false;
            continue;
          }
          for (int k = 0; k < 48; k++) {
            const double angle = k * M_PI / 24;
            for (double r : {0.3, 0.6, 1.0}) {
              if (!inside(x + std::cos(angle) * r * (padding + grow), y + std::sin(angle) * r * (padding + grow))) return false;
            }
          }
        }
        return true;
      };
      for (double x = -45; x < 145; x += 1.3) {
        bool in = false, near_end = false;
        for (size_t i = 0; i < room.count; i++) {
          in = in || (room.span[i].from < x && x < room.span[i].to);
          near_end = near_end || std::fabs(room.span[i].from - x) < slack || std::fabs(room.span[i].to - x) < slack;
        }
        if (near_end) continue;
        if (in) {
          free++;
          ASSERT_TRUE(all_in(x, -0.02)) << "round " << round << " at " << x << " over " << top << " and " << high;
        }
        else if (all_in(x, 0.02) && all_in(x - 0.3, 0.02) && all_in(x + 0.3, 0.02)) {
          // Held by what lies between the points looked at: an edge that comes within a quarter px of the band's points.
          bool thin = false;
          for (double y = top; y <= top + high && !thin; y += 0.02) {
            for (double dx = -0.3; dx <= 0.3 && !thin; dx += 0.05) thin = !inside(x + dx, y) || (padding > 0 && distance(x + dx, y) < padding + 0.3) || distance(x + dx, y) < 0.3;
          }
          ASSERT_TRUE(thin) << "round " << round << " at " << x << " over " << top << " and " << high;
        }
        else {
          held++;
        }
      }
    }
    glay__wrap_room_free(&room);
    glay__wrap_unref(wrap);
    glay__wrap_shape_unref(shape);
  }
  EXPECT_GT(free, 2000);
  EXPECT_GT(held, 20000);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
