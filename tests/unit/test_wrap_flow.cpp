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

// CSS Exclusions 1, `wrap-flow` and `wrap-through`. No browser lays any of it out, so every place is worked by hand from the text, with
// boxes 10px square for the text in lines 10px high; and on pages made at random, no box is on what it is to wrap around.

#include "../test_helpers.h"

#include <algorithm>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

const char * const kSheet =
    "body{width:300px;font:10px/10px Ahem} .s{position:relative;width:100px} .x{position:absolute;wrap-flow:both}"
    "i{display:inline-block;width:10px;height:10px;vertical-align:top} p{margin:0}";

std::string Boxes(int n) {
  std::string out;
  for (int k = 0; k < n; k++) out += "<i></i>";
  return out;
}

struct Place {
  double x, y, w, h;
  const void * parent; // the element it is a child of
  bool operator==(const Place & o) const { return x == o.x && y == o.y && w == o.w && h == o.h; }
};

struct Laid {
  std::vector<std::pair<double, std::vector<double>>> at; // of the `<i>`s of the element asked about: each line's place, and theirs
  std::map<std::string, Place> id;
  std::vector<Place> boxes; // every `<i>`
  std::vector<std::string> refused;
  GLAY_Result result = GLAY_OK;
  uint64_t layouts = 0;
};

// Lay `body` out; the lines are those of the `<i>`s in the element with id `in` ("": all).
Laid Lay(const std::string & body, const std::string & in = "", const std::string & more = "", uint64_t steps = 0) {
  Laid out;
  Page page(body, kSheet + more);
  GLAY_StyledTree table = *page.t();
  GLAY_Limits limits{};
  limits.max_shape_steps = steps;
  Refused refused;
  GLAY_Context * c = nullptr;
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = &table;
  o.registry = registry();
  o.limits = &limits;
  o.strict = false;
  o.refused = &Refused::fn;
  o.refused_user = &refused;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(300, 600);
  out.result = glay_context_layout(c, &env, &res, &e);
  if (!steps) {
    EXPECT_EQ(out.result, GLAY_OK) << (e.message ? e.message : "") << " " << body;
  }
  out.layouts = glay_context_stats(c).layouts;
  const auto attribute = [](const GMARK_Tree_Node * n) {
    GMARK_Tree_Attribute at;
    return n && gmark_tree_element_get_attribute(n, nullptr, "id", &at) ? std::string(at.value) : std::string();
  };
  const GMARK_CSS_Flow across{}; // horizontal, left to right
  std::vector<std::pair<double, double>> found;
  std::function<void(const GLAY_Fragment *, double, double)> walk = [&](const GLAY_Fragment * f, double x, double y) {
    const GLAY_Box * b = glay_fragment_box(f);
    const auto * n = b && !glay_box_anonymous(b) ? static_cast<const GMARK_Tree_Node *>(glay_box_node(b)) : nullptr;
    if (n && gmark_tree_element_local_name(n)) {
      const GLAY_LogicalSize s = glay_fragment_size_in(f, &across);
      const Place r{x, y, glay_unit_to_px(s.inline_size), glay_unit_to_px(s.block_size), gmark_tree_node_parent(n)};
      if (!attribute(n).empty()) {
        out.id[attribute(n)] = r;
      }
      if (std::string(gmark_tree_element_local_name(n)) == "i") {
        out.boxes.push_back(r);
        if (in.empty() || attribute(static_cast<const GMARK_Tree_Node *>(r.parent)) == in) {
          found.push_back({y, x});
        }
      }
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_LogicalSize s = glay_fragment_size_in(f, &across);
      const GLAY_LogicalRect rect = {glay_fragment_child_offset(f, i), glay_fragment_size_in(glay_fragment_child(f, i), glay_fragment_flow(f))};
      GLAY_PhysicalRect at{};
      EXPECT_EQ(glay_logical_to_physical(glay_fragment_flow(f), s.inline_size, s.block_size, &rect, &at, nullptr), GLAY_OK);
      walk(glay_fragment_child(f, i), x + glay_unit_to_px(at.x), y + glay_unit_to_px(at.y));
    }
  };
  if (res) {
    walk(glay_layout_result_fragment(res), 0, 0);
  }
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  std::sort(found.begin(), found.end());
  for (auto [y, x] : found) {
    if (out.at.empty() || out.at.back().first != y) out.at.push_back({y, {}});
    out.at.back().second.push_back(x);
  }
  out.refused = refused.features;
  return out;
}

using P = std::vector<double>;
using L = std::vector<std::pair<double, P>>;

P Row(double from, int n) {
  P out;
  for (int k = 0; k < n; k++) out.push_back(from + 10 * k);
  return out;
}

P Join(P a, const P & b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

const P kFull = Row(0, 10);

} // namespace

TEST(WrapFlow, EachValueLeavesItsSides) {
  // 40px wide from 20px, over the second and third lines: 2 boxes before it, 4 after.
  const auto lay = [&](const std::string & value) {
    return Lay("<div class=s><b class=x style='wrap-flow:" + value + ";left:20px;top:10px;width:40px;height:20px'></b>" + Boxes(24) + "</div>").at;
  };
  const P low = Row(0, 2), high = Row(60, 4);
  EXPECT_EQ(lay("auto"), (L{{0, kFull}, {10, kFull}, {20, Row(0, 4)}}));
  EXPECT_EQ(lay("both"), (L{{0, kFull}, {10, Join(low, high)}, {20, Join(low, high)}, {30, Row(0, 2)}}));
  EXPECT_EQ(lay("start"), (L{{0, kFull}, {10, low}, {20, low}, {30, kFull}}));
  EXPECT_EQ(lay("end"), (L{{0, kFull}, {10, high}, {20, high}, {30, Row(0, 6)}}));
  EXPECT_EQ(lay("minimum"), (L{{0, kFull}, {10, low}, {20, low}, {30, kFull}}));
  EXPECT_EQ(lay("maximum"), (L{{0, kFull}, {10, high}, {20, high}, {30, Row(0, 6)}}));
  EXPECT_EQ(lay("clear"), (L{{0, kFull}, {30, kFull}, {40, Row(0, 4)}}));
}

TEST(WrapFlow, ALineGoesOnWhereTheAreaEnds) {
  // Not at the next whole px.
  EXPECT_EQ(Lay("<div class=s><b class=x style='wrap-flow:clear;left:0;top:0;width:10px;height:10.5px'></b>" + Boxes(3) + "</div>").at,
      (L{{10.5, Row(0, 3)}}));
  // Nor where there is another further down.
  EXPECT_EQ(Lay("<div class=s><b class=x style='wrap-flow:clear;left:0;top:0;width:10px;height:10.5px'></b>"
                "<b class=x style='wrap-flow:clear;left:0;top:40px;width:10px;height:10px'></b>" + Boxes(3) + "</div>").at, (L{{10.5, Row(0, 3)}}));
}

TEST(WrapFlow, TheSidesAreThoseOfTheLinesDirection) {
  const auto lay = [&](const std::string & value, const std::string & left) {
    return Lay("<div class=s style='direction:rtl'><b class=x style='wrap-flow:" + value + ";left:" + left + ";top:0;width:40px;height:10px'></b>" +
               Boxes(4) + "</div>").at;
  };
  EXPECT_EQ(lay("start", "20px"), (L{{0, Row(60, 4)}}));
  EXPECT_EQ(lay("end", "20px"), (L{{0, Row(0, 2)}, {10, Row(80, 2)}}));
  // Of two that are as wide the start one.
  EXPECT_EQ(lay("minimum", "30px"), (L{{0, Row(70, 3)}, {10, Row(90, 1)}}));
}

TEST(WrapFlow, OneInFlowStaysWhereItWas) {
  // It is laid out as a block first, below the first paragraph; then the rest is as if it were not in the flow.
  const Laid l = Lay("<div class=s id=s><p id=a>" + Boxes(3) + "</p><p id=x style='wrap-flow:both;margin-left:30px;width:40px;height:20px'></p><p id=b>" +
                     Boxes(20) + "</p></div>", "b");
  EXPECT_EQ(l.id.at("x"), (Place{30, 10, 40, 20, nullptr}));
  EXPECT_EQ(l.at, (L{{10, Join(Row(0, 3), Row(70, 3))}, {20, Join(Row(0, 3), Row(70, 3))}, {30, Row(0, 8)}}));
  EXPECT_EQ(l.id.at("s").h, 40);
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, TheOnesPaintedOverAreWrappedAroundByThoseUnder) {
  // Two that overlap over 20px: the later in the tree is on top, and the text of the earlier goes round it. `z-index` turns that about.
  const auto lay = [&](const std::string & z, const char * in) {
    return Lay("<div class=s><div class=x id=a style='left:0;top:0;width:40px;height:20px;" + z + "'>" + Boxes(6) +
               "</div><div class=x id=b style='left:20px;top:0;width:40px;height:20px'>" + Boxes(6) + "</div></div>", in);
  };
  EXPECT_EQ(lay("", "a").at, (L{{0, Row(0, 2)}, {10, Row(0, 2)}, {20, Row(0, 2)}}));
  EXPECT_EQ(lay("", "b").at, (L{{0, Row(20, 4)}, {10, Row(20, 2)}}));
  EXPECT_EQ(lay("z-index:1", "a").at, (L{{0, Row(0, 4)}, {10, Row(0, 2)}}));
  EXPECT_EQ(lay("z-index:1", "b").at, (L{{0, Row(40, 2)}, {10, Row(40, 2)}, {20, Row(20, 2)}}));
  // "The position and size of the exclusions are not re-processed", with an automatic height too.
  const Laid held = Lay("<div class=s><div class=x id=a style='left:0;top:0;width:40px'>" + Boxes(6) +
                        "</div><div class=x style='left:20px;top:0;width:40px;height:20px'></div></div>", "a");
  EXPECT_EQ(held.id.at("a"), (Place{0, 0, 40, 20, nullptr}));
  EXPECT_EQ(held.at, (L{{0, Row(0, 2)}, {10, Row(0, 2)}, {20, Row(0, 2)}}));
}

TEST(WrapFlow, WhatIsInAnotherFormattingContextWrapsToo) {
  const std::string x = "<b class=x style='left:30px;top:10px;width:40px;height:20px'></b>";
  const L round = {{0, kFull}, {10, Join(Row(0, 3), Row(70, 3))}, {20, Join(Row(0, 3), Row(70, 3))}, {30, Row(0, 3)}};
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='display:flow-root'>" + Boxes(25) + "</div></div>").at, round);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div><div style='display:flow-root'><div style='overflow:hidden'>" + Boxes(25) + "</div></div></div></div>").at, round);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='position:absolute;left:0;top:0;width:100px'>" + Boxes(25) + "</div></div>").at, round);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='display:flex'><p>" + Boxes(25) + "</p></div></div>").at, round);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='display:grid'><p>" + Boxes(25) + "</p></div></div>").at, round);
  // One inset 10px into it sees it from there.
  EXPECT_EQ(Lay("<div class=s style='display:flow-root'>" + x + "<div style='display:flow-root;margin:10px 0 0 10px'>" + Boxes(10) + "</div></div>").at,
      (L{{10, Join(Row(10, 2), Row(70, 3))}, {20, Join(Row(10, 2), Row(70, 3))}}));
}

TEST(WrapFlow, WrapThroughNoneStopsIt) {
  const std::string x = "<b class=x style='left:30px;top:0;width:40px;height:20px'></b>";
  for (const char * display : {"block", "flow-root", "flex"}) {
    const std::string d = display;
    EXPECT_EQ(Lay("<div class=s>" + x + "<div style='wrap-through:none;display:" + d + "'><p>" + Boxes(12) + "</p></div></div>").at,
        (L{{0, kFull}, {10, Row(0, 2)}})) << d;
  }
  // Its own exclusions are its content's all the same.
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='wrap-through:none;position:relative'><b class=x style='left:0;top:0;width:20px;height:10px'></b>" +
                Boxes(12) + "</div></div>").at,
      (L{{0, Row(20, 8)}, {10, Row(0, 4)}}));
}

TEST(WrapFlow, ItemsAreExclusionsAndMoveAsTheyGrow) {
  // A grid's: both items in one cell, and the second on top of the first, whose text goes round it.
  const Laid g = Lay("<div class=s style='display:grid;grid:30px/100px'><p id=t style='grid-area:1/1'>" + Boxes(20) +
                     "</p><p id=x style='grid-area:1/1;wrap-flow:both;width:40px;height:20px;justify-self:center'></p></div>");
  EXPECT_EQ(g.id.at("x"), (Place{30, 0, 40, 20, nullptr}));
  EXPECT_EQ(g.at, (L{{0, Join(Row(0, 3), Row(70, 3))}, {10, Join(Row(0, 3), Row(70, 3))}, {20, Row(0, 8)}}));
  // A column's: the first grows by the line it loses, and the second is where that puts it.
  const Laid c = Lay("<div class=s><b class=x style='left:0;top:0;width:50px;height:20px'></b><div style='display:flex;flex-direction:column'><p id=a>" +
                     Boxes(10) + "</p><p id=b>" + Boxes(10) + "</p></div></div>", "b");
  EXPECT_EQ(c.id.at("a"), (Place{0, 0, 100, 20, nullptr}));
  EXPECT_EQ(c.at, (L{{20, kFull}}));
  // One at the bottom grows upward into it: 10 boxes take two lines, the upper beside it.
  const Laid u = Lay("<div class=s style='height:40px'><b class=x style='left:0;top:0;width:50px;height:30px'></b>"
                     "<div id=u style='position:absolute;left:0;bottom:0;width:100px'>" + Boxes(15) + "</div></div>", "u");
  EXPECT_EQ(u.id.at("u"), (Place{0, 20, 100, 20, nullptr}));
  EXPECT_EQ(u.at, (L{{20, Row(50, 5)}, {30, kFull}}));
}

TEST(WrapFlow, TheInitialContainingBlockHasThem) {
  EXPECT_EQ(Lay("<b class=x style='left:30px;top:10px;width:40px;height:20px'></b><div style='width:100px'>" + Boxes(25) + "</div>").at,
      (L{{0, kFull}, {10, Join(Row(0, 3), Row(70, 3))}, {20, Join(Row(0, 3), Row(70, 3))}, {30, Row(0, 3)}}));
  // And each is wrapped around by those under it.
  EXPECT_EQ(Lay("<div class=x id=a style='left:0;top:0;width:40px;height:20px'>" + Boxes(4) +
                "</div><b class=x style='left:20px;top:0;width:40px;height:20px'></b>", "a").at,
      (L{{0, Row(0, 2)}, {10, Row(0, 2)}}));
}

TEST(WrapFlow, FloatsAvoidThem) {
  const std::string x = "<b class=x style='left:0;top:0;width:60px;height:20px'></b>";
  // 40px beside it: there; 50px: below it, and the text beside that.
  const Laid beside = Lay("<div class=s>" + x + "<p id=f style='float:left;width:40px;height:10px'></p>" + Boxes(4) + "</div>");
  EXPECT_EQ(beside.id.at("f"), (Place{60, 0, 40, 10, nullptr}));
  EXPECT_EQ(beside.at, (L{{10, Row(60, 4)}}));
  EXPECT_EQ(Lay("<div class=s>" + x + "<p id=f style='float:left;width:50px;height:10px'></p></div>").id.at("f"), (Place{0, 20, 50, 10, nullptr}));
  EXPECT_EQ(Lay("<div class=s>" + x + "<i></i><span id=f style='float:left;width:50px;height:10px'></span></div>").id.at("f"), (Place{0, 20, 50, 10, nullptr}));
}

TEST(WrapFlow, AFloatIsAtItsOwnSideOfOne) {
  const std::string x = "<b class=x style='left:30px;top:0;width:40px;height:20px'></b>";
  for (const auto & [side, at] : {std::pair<std::string, double>{"left", 0}, {"right", 80}}) {
    EXPECT_EQ(Lay("<div class=s>" + x + "<p id=f style='float:" + side + ";width:20px;height:10px'></p></div>").id.at("f"), (Place{at, 0, 20, 10, nullptr}))
        << side;
  }
}

TEST(WrapFlow, TheAreaIsShapeOutsides) {
  // The lower left half of a square of 40px: in the first line it is up to 10px wide, in the next 20px.
  const std::string shape = "shape-outside:polygon(0 0,40px 40px,0 40px)";
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:0;width:40px;height:40px;" + shape + "'></b>" + Boxes(34) + "</div>").at,
      (L{{0, Row(10, 9)}, {10, Row(20, 8)}, {20, Row(30, 7)}, {30, Row(40, 6)}, {40, Row(0, 4)}}));
  // `shape-margin` grows a shape, and does nothing to a border box; the margin box is a shape too.
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:0;width:20px;height:10px;shape-margin:10px'></b>" + Boxes(8) + "</div>").at, (L{{0, Row(20, 8)}}));
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:0;width:20px;height:10px;margin-right:10px;shape-outside:margin-box'></b>" + Boxes(7) + "</div>").at,
      (L{{0, Row(30, 7)}}));
}

TEST(WrapFlow, AShapeInsideHoldsBoxesOfTheirOwnContexts) {
  const auto held = [&](const std::string & inner) {
    return Lay("<div class=s style='height:60px;shape-inside:inset(20px)'>" + inner + "</div>");
  };
  EXPECT_EQ(held("<div style='display:flow-root'>" + Boxes(8) + "</div>").at, (L{{20, Row(20, 6)}, {30, Row(20, 2)}}));
  EXPECT_EQ(Lay("<div class=s style='display:flex;height:60px;shape-inside:inset(20px)'><p>" + Boxes(8) + "</p></div>").at,
      (L{{20, Row(20, 6)}, {30, Row(20, 2)}}));
}

TEST(WrapFlow, OneOfNoWidthOrHeightKeepsNothingOut) {
  const std::string text = Boxes(12);
  const L plain = {{0, kFull}, {10, Row(0, 2)}};
  for (const char * size : {"", "width:80px", "height:20px", "width:80px;shape-margin:5px", "width:0;height:0;shape-outside:border-box"}) {
    const std::string x = "<b class=x style='left:0;top:0;" + std::string(size) + "'></b>";
    EXPECT_EQ(Lay("<div class=s>" + x + text + "</div>").at, plain) << size;
    EXPECT_EQ(Lay("<div class=s>" + x + "<b class=x style='left:0;top:0;width:30px;height:10px'></b>" + text + "</div>").at, (L{{0, Row(30, 7)}, {10, Row(0, 5)}})) << size;
  }
}

TEST(WrapFlow, AShapeOfNoSizeKeepsLinesOutOfItsMargin) {
  // CSS Shapes 1 on a shape that is only a line: it has no effect, but `shape-margin` "must be 0px (otherwise the line would expand to
  // enclose an area)". So a point with a margin of 5px is a disc, whose lower half is in the first line.
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:0;width:0;height:0;shape-outside:border-box;shape-margin:5px'></b>" + Boxes(12) + "</div>").at,
      (L{{0, Row(5, 9)}, {10, Row(0, 3)}}));
}

TEST(WrapFlow, OnlyBlockLevelBoxesAreExclusions) {
  EXPECT_EQ(Lay("<div class=s><span style='display:inline-block;wrap-flow:both;width:20px;height:10px'></span>" + Boxes(2) + "</div>").at, (L{{0, Row(20, 2)}}));
  // The root element is one to the boxes beside it in the initial containing block, unless it floats.
  const std::string beside = "<b style='position:absolute;left:0;top:0'><i></i></b>";
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both}").refused, std::vector<std::string>{"an exclusion that is the root element (7.Z9)"});
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;float:left}").refused, std::vector<std::string>{});
  EXPECT_EQ(Lay("<div class=s><p style='float:left;wrap-flow:clear;width:20px;height:10px'></p>" + Boxes(2) + "</div>").at, (L{{0, Row(20, 2)}}));
}

TEST(WrapFlow, WhatIsNotBuiltIsRefused) {
  using R = std::vector<std::string>;
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  const R untold = {"a table, a formula or another writing mode in a wrapping context (7.Z9)"};
  EXPECT_EQ(Lay("<div class=s>" + x + "<table><tr><td>" + Boxes(2) + "</table></div>").refused, untold);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='writing-mode:vertical-rl;height:20px'>" + Boxes(2) + "</div></div>").refused, untold);
  // As a positioned box, and as an item.
  EXPECT_EQ(Lay("<div class=s>" + x + "<table style='position:absolute;left:0;top:0'><tr><td>" + Boxes(2) + "</table></div>").refused, untold);
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='display:flex'><p style='writing-mode:vertical-rl;height:20px'>" + Boxes(2) + "</p></div></div>").refused,
      untold);
  EXPECT_EQ(Lay("<div class=s>" + x + "<p style='height:10px'></p><table><tr><td>" + Boxes(2) + "</table></div>").refused, R{}); // it is not reached
  EXPECT_EQ(Lay("<div class=s style='height:60px;shape-inside:inset(20px)'><p style='float:left'>" + Boxes(2) + "</p></div>").refused,
      R{"a float in a shape-inside (7.Z9)"});
  EXPECT_EQ(Lay("<div class=s style='position:static'><span style='position:relative'>" + x + Boxes(2) + "</span></div>").refused,
      R{"an exclusion whose containing block is an inline box (7.Z9)"});
  EXPECT_EQ(Lay("<div class=s>" + x + "<b style='position:fixed;left:0;top:0'>" + Boxes(1) + "</b></div>").refused,
      R{"a positioned box out of the containing block of an exclusion (7.Z9)"});
}

TEST(WrapFlow, TheSearchAndTheLayingsAreBounded) {
  const std::string x = "<b class=x style='left:0;top:0;width:100px;height:5000px'></b>";
  EXPECT_EQ(Lay("<div class=s>" + x + Boxes(1) + "</div>", "", "", 5).result, GLAY_ERR_LIMIT);
  EXPECT_EQ(Lay("<div class=s>" + x + "<p style='float:left;width:10px;height:10px'></p></div>", "", "", 5).result, GLAY_ERR_LIMIT);
  EXPECT_EQ(Lay("<div class=s>" + x + Boxes(1) + "</div>").at, (L{{5000, Row(0, 1)}}));
  // One in another, each with an exclusion: what is laid out grows with the depth, not as a power of it.
  const auto nested = [&](int depth) {
    std::string open, close;
    for (int k = 0; k < depth; k++) {
      open += "<div style='position:relative;display:flow-root'><b class=x style='left:" + std::to_string(5 * k) + "px;top:0;width:5px;height:5px'></b>";
      close += "</div>";
    }
    return (double)Lay(open + Boxes(4) + close).layouts;
  };
  const double four = nested(4), eight = nested(8), sixteen = nested(16);
  EXPECT_LT(eight / four, 5) << four << " " << eight;
  EXPECT_LT(sixteen / eight, 5) << eight << " " << sixteen;
}

// On pages made at random: no box of text stands on an exclusion that it is to wrap around, and laying out once more gives the same.
TEST(WrapFlow, NothingStandsOnWhatItWrapsAround) {
  std::mt19937 rng(7);
  int looked = 0, clean = 0, refused = 0;
  for (int round = 0; round < 400; round++) {
    const auto pick = [&](int n) { return std::uniform_int_distribution<int>(0, n - 1)(rng); };
    const char * sides[] = {"both", "start", "end", "minimum", "maximum", "clear"};
    std::string body = "<div class=s style='width:200px'>";
    const int n = 1 + pick(3);
    for (int k = 0; k < n; k++) {
      // Late in the tree, and so on top, whatever is under them.
      body += "<b class=x id=x" + std::to_string(k) + " style='z-index:9;wrap-flow:" + sides[pick(6)] + ";left:" + std::to_string(5 * pick(36)) + "px;top:" +
              std::to_string(5 * pick(16)) + "px;width:" + std::to_string(5 + 5 * pick(16)) + "px;height:" + std::to_string(5 + 5 * pick(8)) + "px'></b>";
    }
    std::function<std::string(int)> inner = [&](int depth) {
      const char * open[] = {"<div>", "<div style='display:flow-root;margin:3px 7px'>", "<div style='display:flex;gap:4px'>", "<div style='display:flex;flex-direction:column'>",
          "<div style='display:grid;grid:auto/60px 1fr'>", "<div style='padding:5px'>", "<div style='position:relative'>",
          "<div style='position:absolute;bottom:0;right:0;width:90px'>", "<div style='overflow:hidden;width:60%'>"};
      std::string out;
      for (int k = 1 + pick(3); k-- > 0;) {
        out += depth && pick(3) ? open[pick(9)] + inner(depth - 1) + "</div>" : "<p>" + Boxes(1 + pick(30)) + "</p>";
      }
      return out;
    };
    body += inner(2) + "</div>";
    const Laid l = Lay(body);
    if (!l.refused.empty()) {
      refused++;
      for (const std::string & r : l.refused) {
        EXPECT_EQ(r, "a box whose place in a wrapping context does not settle (7.Z9)") << body;
      }
      continue;
    }
    clean++;
    for (int k = 0; k < n; k++) {
      const Place & x = l.id.at("x" + std::to_string(k));
      for (const Place & i : l.boxes) {
        looked++;
        ASSERT_FALSE(i.x < x.x + x.w && x.x < i.x + i.w && i.y < x.y + x.h && x.y < i.y + i.h)
            << "round " << round << ": " << i.x << "," << i.y << " on x" << k << " " << body;
      }
    }
  }
  EXPECT_GT(looked, 20000);
  EXPECT_GT(clean, 350) << refused;
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
