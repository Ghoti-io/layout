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

// A page and the context that lays it out, once or again.
struct Kept {
  Page page;
  GLAY_StyledTree table;
  GLAY_Limits limits{};
  Refused refused;
  GLAY_Context * c = nullptr;
  Kept(const std::string & body, const std::string & more, uint64_t steps = 0) : page(body, kSheet + more), table(*page.t()) {
    limits.max_shape_steps = steps;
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
  Kept(const Kept &) = delete;
  Kept & operator=(const Kept &) = delete;
  ~Kept() {
    glay_context_destroy(c);
  }
};

// The `<i>`s of the fragments under `top`, and every element with an id, `down` px further down than they are. `in` as in Lay().
void Collect(const GLAY_Fragment * top, const std::string & in, double down, Laid & out, std::vector<std::pair<double, double>> & found) {
  const auto attribute = [](const GMARK_Tree_Node * n) {
    GMARK_Tree_Attribute at;
    return n && gmark_tree_element_get_attribute(n, nullptr, "id", &at) ? std::string(at.value) : std::string();
  };
  const GMARK_CSS_Flow across{}; // horizontal, left to right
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
  walk(top, 0, down);
}

void Lines(std::vector<std::pair<double, double>> & found, Laid & out) {
  std::sort(found.begin(), found.end());
  for (auto [y, x] : found) {
    if (out.at.empty() || out.at.back().first != y) out.at.push_back({y, {}});
    out.at.back().second.push_back(x);
  }
}

// Lay a page out; the lines are those of the `<i>`s in the element with id `in` ("": all).
Laid Lay(Kept & kept, const std::string & in, uint64_t version) {
  Laid out;
  GLAY_Context * c = kept.c;
  kept.refused = {};
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(300, 600);
  env.version = version;
  out.result = glay_context_layout(c, &env, &res, &e);
  if (!kept.limits.max_shape_steps) {
    EXPECT_EQ(out.result, GLAY_OK) << (e.message ? e.message : "");
  }
  out.layouts = glay_context_stats(c).layouts;
  std::vector<std::pair<double, double>> found;
  if (res) {
    Collect(glay_layout_result_fragment(res), in, 0, out, found);
  }
  glay_layout_result_unref(res);
  Lines(found, out);
  out.refused = kept.refused.features;
  return out;
}

Laid Lay(const std::string & body, const std::string & in = "", const std::string & more = "", uint64_t steps = 0) {
  Kept kept(body, more, steps);
  const Laid out = Lay(kept, in, 1);
  EXPECT_TRUE(steps || out.result == GLAY_OK) << body;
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

// The document in pages 200px wide and `height` high; the `<i>`s of page `n` (from 0) are n * 1000 down.
Laid Print(const std::string & body, int height = 40, const std::string & more = "") {
  Kept kept(body, "body{margin:0;width:100px}@page{size:200px " + std::to_string(height) + "px;margin:0}" + more);
  Laid out;
  std::vector<std::pair<double, double>> found;
  GLAY_Environment env = viewport(200, height);
  GLAY_Page page{};
  const GLAY_BreakToken * after = nullptr;
  std::vector<GLAY_Page> pages;
  for (int n = 0; n < 40; n++) {
    GLAY_PageInput input{};
    GLAY_Error e{};
    input.size = sizeof input;
    input.number = static_cast<uint32_t>(n + 1);
    input.width = glay_unit_from_px_int(200, nullptr);
    input.height = glay_unit_from_px_int(height, nullptr);
    input.after = after;
    page = GLAY_Page{};
    page.size = sizeof page;
    out.result = glay_context_layout_page(kept.c, &input, &env, &page, &e);
    EXPECT_EQ(out.result, GLAY_OK) << (e.message ? e.message : "") << " " << body;
    if (out.result != GLAY_OK) break;
    pages.push_back(page);
    Collect(glay_layout_result_fragment(page.result), "", 1000 * n, out, found);
    after = page.next;
    if (!after) break;
  }
  for (GLAY_Page & p : pages) glay_page_release(&p);
  Lines(found, out);
  out.refused = kept.refused.features;
  return out;
}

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
  // One whose lines run down keeps its width: 10, of a column of 3. The upper 10px are another's.
  const Laid across = Lay("<div class=s><div class=x id=a style='left:0;top:0;height:30px;writing-mode:vertical-lr'>" + Boxes(3) +
                          "</div><div class=x style='left:0;top:0;width:40px;height:10px'></div></div>", "a");
  EXPECT_EQ(across.id.at("a"), (Place{0, 0, 10, 30, nullptr}));
  EXPECT_EQ(across.at, (L{{10, {0, 10}}, {20, {0}}}));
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

TEST(WrapFlow, TheContentOfAFloatOverOneWraps) {
  // It takes no width, so it is at 0, on the exclusion, 50px wide: 3 boxes beside that, and then 5 under it.
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  for (const char * tag : {"p", "span"}) {
    EXPECT_EQ(Lay("<div class=s>" + x + "<" + tag + " style='float:left;width:50px;margin:0 -50px 0 0'>" + Boxes(8) + "</" + tag + "></div>").at,
        (L{{0, Row(20, 3)}, {10, Row(0, 5)}}))
        << tag;
  }
  // One on the second line, found there.
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:10px;width:20px;height:10px'></b>" + Boxes(12) +
                "<span id=f style='float:left;width:50px;margin:0 -50px 0 0'>" + Boxes(8) + "</span></div>", "f").at, (L{{10, Row(20, 3)}, {20, Row(0, 5)}}));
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
  EXPECT_EQ(held("<table style='border-spacing:0;width:100px'><tr><td style='padding:0;vertical-align:top'>" + Boxes(8) + "</table>").at, (L{{20, Row(20, 6)}, {30, Row(20, 2)}}));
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
  EXPECT_EQ(Lay("<div class=s><p style='float:left;wrap-flow:clear;width:20px;height:10px'></p>" + Boxes(2) + "</div>").at, (L{{0, Row(20, 2)}}));
}

TEST(WrapFlow, TheRootElementIsOneToTheBoxesBesideIt) {
  // Those whose containing block is the initial one: under it is the first place for text. One that floats is none.
  const std::string beside = "<b style='position:absolute;left:0;top:0'><i></i></b>";
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;height:20px}").at, (L{{20, Row(0, 1)}}));
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;height:20px;margin-top:5px}").at, (L{{25, Row(0, 1)}}));
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;height:20px;float:left}").at, (L{{0, Row(0, 1)}}));
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;height:20px;wrap-through:none}").at, (L{{20, Row(0, 1)}}));
  // The others are over it, whatever their `z-index`: its content goes round them, with its size and place, and once.
  for (const char * z : {"auto", "-1"}) {
    const Laid l = Lay("<div id=d>" + Boxes(3) + "<b class=x style='left:0;top:0;width:20px;height:10px;z-index:" + z + "'><i></i></b></div>", "d", "html{wrap-flow:both}");
    EXPECT_EQ(l.at, (L{{0, Row(20, 3)}})) << z;
    EXPECT_EQ(l.boxes.size(), 4u) << z;
  }
  // On an offset path it is the containing block of them all, and none is beside it.
  EXPECT_EQ(Lay(beside, "", "html{wrap-flow:both;height:20px;offset-path:path('M 50 50 h 10')}").at, (L{{0, Row(0, 1)}}));
}

TEST(WrapFlow, TheRootElementWrapsWhereItIs) {
  // Its lines run as the body's do, whatever its own `writing-mode`: the first is at the right.
  const std::string right = "<b class=x style='right:0;top:0;width:10px;height:50px'></b>";
  for (const char * root : {"horizontal-tb", "vertical-lr", "sideways-lr"}) {
    EXPECT_EQ(Lay(right + Boxes(3), "", "body{writing-mode:vertical-rl}html{writing-mode:" + std::string(root) + "}").at, (L{{50, {290}}, {60, {290}}, {70, {290}}})) << root;
  }
  // 40 to make 50 of its 10, half of it above.
  EXPECT_EQ(Lay("<b class=x style='left:0;top:20px;width:30px;height:10px'></b>" + Boxes(3), "", "html{block-step-size:50px}").at, (L{{20, Row(30, 3)}}));
}

TEST(WrapFlow, OneInAnotherIsLaidOutOnce) {
  // Both have the same containing block: the outer 40px wide and in flow, the inner at 60px.
  const Laid l = Lay("<div class=s><div style='wrap-flow:both;width:40px;height:20px'><b class=x style='left:60px;top:0;width:20px;height:10px'><i></i></b></div><p id=p>" +
                     Boxes(6) + "</p></div>", "p");
  EXPECT_EQ(l.at, (L{{0, Join(Row(40, 2), Row(80, 2))}, {10, Row(40, 2)}}));
  EXPECT_EQ(l.boxes.size(), 7u);
}

TEST(WrapFlow, ABoxWrapsAroundWhatItsContainingBlockDoes) {
  // "A box inherits its containing block's wrapping context": a fixed one is in the viewport, whatever it is written in.
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  EXPECT_EQ(Lay("<div class=s>" + x + "<b id=f style='position:fixed;left:0;top:0'>" + Boxes(1) + "</b></div>", "f").at, (L{{0, Row(0, 1)}}));
  EXPECT_EQ(Lay("<div class=s>" + x + "<b id=f style='position:absolute;left:0;top:0;width:30px'>" + Boxes(1) + "</b></div>", "f").at, (L{{0, Row(20, 1)}}));
}

TEST(WrapFlow, OneOnAnOffsetPathIsWhereItIsLaidOut) {
  // An offset path is a transform, which moves nothing else.
  const std::string path = "offset-path:path(\"M 50 50 h 10\");width:20px;height:10px";
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:0;" + path + "'></b>" + Boxes(2) + "</div>").at, (L{{0, Row(20, 2)}}));
  EXPECT_EQ(Lay("<div class=s><p style='wrap-flow:both;" + path + "'></p>" + Boxes(2) + "</div>").at, (L{{0, Row(20, 2)}}));
  EXPECT_EQ(Lay("<b class=x style='left:0;top:0;" + path + "'></b>" + Boxes(2)).at, (L{{0, Row(20, 2)}}));
}

TEST(WrapFlow, TheCellsOfATableWrap) {
  const std::string more = "table{border-spacing:0;width:100px} td{padding:0;width:50px;vertical-align:top} caption{text-align:left}";
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  const auto lay = [&](const std::string & body, const char * in = "") {
    const Laid l = Lay("<div class=s>" + body + "</div>", in, more);
    EXPECT_EQ(l.refused, std::vector<std::string>{}) << body;
    return l;
  };
  EXPECT_EQ(lay(x + "<table><tr><td>" + Boxes(4) + "<td>" + Boxes(5) + "</table>").at, (L{{0, Join(Row(20, 3), Row(50, 5))}, {10, Row(0, 1)}}));
  EXPECT_EQ(lay(x + "<table style='position:absolute;left:0;top:0;width:50px'><tr><td>" + Boxes(4) + "</table>").at, (L{{0, Row(20, 3)}, {10, Row(0, 1)}}));
  // The second row is where the height of the first puts it, not its content.
  EXPECT_EQ(lay("<b class=x style='left:0;top:30px;width:20px;height:10px'></b><table><tr style='height:30px'><td>" + Boxes(1) + "<td><tr><td>" + Boxes(4) + "<td></table>").at,
      (L{{0, Row(0, 1)}, {30, Row(20, 3)}, {40, Row(0, 1)}}));
  // And the table is below its caption, which wraps too.
  EXPECT_EQ(lay("<b class=x style='left:0;top:0;width:20px;height:20px'></b><table><caption>" + Boxes(2) + "</caption><tr><td>" + Boxes(4) + "<td></table>").at,
      (L{{0, Row(20, 2)}, {10, Row(20, 3)}, {20, Row(0, 1)}}));
  // From right to left the first cell is the right one.
  EXPECT_EQ(lay("<b class=x style='left:80px;top:0;width:20px;height:10px'></b><table style='direction:rtl'><tr><td id=a>" + Boxes(4) + "<td></table>", "a").at,
      (L{{0, Row(50, 3)}, {10, Row(90, 1)}}));
  // A collapsed column: the second cell is where the first was.
  EXPECT_EQ(lay(x + "<table><col style='visibility:collapse'><col><tr><td><td id=a>" + Boxes(4) + "</table>", "a").at, (L{{0, Row(20, 3)}, {10, Row(0, 1)}}));
  // The table's `wrap-through` stops it, and a cell, no block-level element, has none.
  EXPECT_EQ(lay(x + "<table style='wrap-through:none'><tr><td>" + Boxes(4) + "<td></table>").at, (L{{0, Row(0, 4)}}));
  EXPECT_EQ(lay(x + "<table><tr><td style='wrap-through:none'>" + Boxes(4) + "<td></table>").at, (L{{0, Row(20, 3)}, {10, Row(0, 1)}}));
}

TEST(WrapFlow, APositionedBoxInARowWraps) {
  // Under a first row of 10px, whatever part of the table contains it; its cell is 100px wide.
  const std::string x = "<b class=x style='left:0;top:10px;width:30px;height:10px'></b>";
  const auto lay = [&](const std::string & group, const std::string & row) {
    return Lay("<div class=s>" + x + "<table style='border-spacing:0;width:100px'><tbody style='" + group + "'><tr><td style='padding:0;height:10px'><tr style='" + row +
                   "'><td style='padding:0;height:30px'><div id=a style='position:absolute;top:0;left:0;width:100px'>" + Boxes(12) + "</div></table></div>", "a");
  };
  const L round = {{10, Row(30, 7)}, {20, Row(0, 5)}};
  EXPECT_EQ(lay("", "position:relative").at, round);
  EXPECT_EQ(lay("position:relative", "").at, (L{{0, kFull}, {10, Row(30, 2)}})) << "from the group's top";
  EXPECT_EQ(lay("", "position:relative").refused, std::vector<std::string>{});
}

TEST(WrapFlow, ARowAndARowGroupHaveExclusions) {
  const std::string more = "table{border-spacing:0;width:100px}td{padding:0;vertical-align:top}.r{position:relative}";
  const auto lay = [&](const std::string & body) {
    const Laid l = Lay(body, "", more);
    EXPECT_EQ(l.refused, std::vector<std::string>{}) << body;
    return l.at;
  };
  const std::string x = "<b class=x style='left:0;top:0;width:30px;height:10px'></b>";
  // The cells of its row go round it, and no others.
  EXPECT_EQ(lay("<table><tr><td>" + Boxes(10) + "<tr class=r><td>" + x + Boxes(12) + "<tr><td>" + Boxes(10) + "</table>"),
      (L{{0, kFull}, {10, Row(30, 7)}, {20, Row(0, 5)}, {30, kFull}}));
  EXPECT_EQ(lay("<table><tr class=r><td style='width:40px'>" + Boxes(2) + "<td>" + "<b class=x style='left:20px;top:0;width:30px;height:10px'></b>" + Boxes(6) + "</table>"),
      (L{{0, Join(Row(0, 2), Row(50, 5))}, {10, {40}}})) << "whichever cell it is in";
  // One of the group moves the rows, and the lower ones are where that puts them.
  EXPECT_EQ(lay("<table><tbody class=r><tr><td><b class=x style='left:0;top:5px;width:30px;height:10px'></b>" + Boxes(10) + "<tr><td>" + Boxes(10) + "</table>"),
      (L{{0, Row(30, 7)}, {10, Row(30, 3)}, {20, kFull}}));
  // The row's, the group's and those round the table.
  EXPECT_EQ(lay("<div class=s><b class=x style='left:80px;top:0;width:20px;height:15px'></b><table><tr class=r><td>" + x + Boxes(12) + "</table></div>"),
      (L{{0, Row(30, 5)}, {10, Row(0, 7)}}));
  EXPECT_EQ(lay("<table><tbody class=r><tr class=r><td><b class=x style='left:50px;top:0;width:10px;height:10px'></b>" + Boxes(6) + "<tr><td><i style='position:absolute;top:0;left:0;wrap-flow:both'></i></table>").front(),
      (std::pair<double, P>{0, Join(Join(P{0}, Row(10, 4)), Row(60, 2))}));
  // One under another goes round that, and stays as it was.
  EXPECT_EQ(lay("<table><tr class=r><td><b class=x style='left:0;top:0;width:100px;height:20px'>" + Boxes(3) + "</b><b class=x style='left:0;top:0;width:10px;height:10px'></b>" + Boxes(10) + "</table>"),
      (L{{0, Row(10, 3)}, {20, kFull}}));
  // The one under is no higher for that, and what is in the row goes round it as it is.
  const Laid held = Lay("<table><tr class=r><td><b class=x id=u style='left:0;top:0;width:40px'>" + Boxes(4) + "</b><b class=x style='left:0;top:0;width:10px;height:10px'></b>" +
                            Boxes(8) + "</table>", "", more);
  EXPECT_EQ(held.id.at("u"), (Place{0, 0, 40, 10, nullptr}));
  // Where the rows above are found to have another height than nothing.
  EXPECT_EQ(lay("<table><tr style='height:20px'></tr><tr class=r><td><b class=x style='left:0;top:0;width:100px;height:20px'>" + Boxes(3) +
                "</b><b class=x style='left:0;top:0;width:10px;height:10px'></b>" + Boxes(10) + "</table>"), (L{{20, Row(10, 3)}, {40, kFull}}));
  // Rows of 10 and 20 that share 60 are 20 and 40: the second is found at 10, and is at 20, and nothing in the first asks what is round it.
  EXPECT_EQ(lay("<table style='height:60px;width:50px'><tr><td><p style='height:10px'></p><tr class=r><td><b class=x style='left:0;top:0;width:20px;height:10px'></b>" + Boxes(5) + "</table>"),
      (L{{20, Row(20, 3)}, {30, Row(0, 2)}}));
  // And a box that is none does, in the row.
  EXPECT_EQ(lay("<table><tr class=r><td style='height:20px'>" + x + "<p style='position:absolute;top:0;left:0;width:100px'>" + Boxes(9) + "</p></table>"),
      (L{{0, Row(30, 7)}, {10, Row(0, 2)}}));
  // From the right, and with its lines down.
  EXPECT_EQ(lay("<div style='direction:rtl;width:100px'><table><tr class=r><td>" + x + Boxes(12) + "</table></div>").front(), (std::pair<double, P>{0, Row(30, 7)}));
  // Tables in one another: what is laid out grows with the depth, not as a power of it.
  const auto nested = [&](int depth) {
    std::string open, close;
    for (int k = 0; k < depth; k++) {
      open += "<table><tr class=r><td><b class=x style='left:" + std::to_string(5 * k) + "px;top:0;width:5px;height:5px'></b>";
      close += "</table>";
    }
    return (double)Lay(open + Boxes(4) + close, "", more).layouts;
  };
  const double three = nested(3), six = nested(6), twelve = nested(12);
  EXPECT_LT(six / three, 5) << three << " " << six;
  EXPECT_LT(twelve / six, 5) << six << " " << twelve;
}

TEST(WrapFlow, AFormulaIsNoText) {
  const std::string math = "<math style='display:block math'><mtext>" + Boxes(3) + "</mtext></math>";
  const Laid l = Lay("<div class=s><b class=x style='left:0;top:0;width:60px;height:10px'></b>" + math + "</div>");
  EXPECT_EQ(l.at, Lay("<div class=s>" + math + "</div>").at);
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, ARenderedLegendWrapsAndIsOne) {
  const std::string more = "fieldset{border:0;padding:0;margin:0;position:relative} legend{padding:0}";
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  // 40px wide, 20 of them taken in its first line: two lines, and the content under them.
  const Laid l = Lay("<div class=s>" + x + "<fieldset><legend>" + Boxes(4) + "</legend><p>" + Boxes(4) + "</p></fieldset></div>", "", more);
  EXPECT_EQ(l.at, (L{{0, Row(20, 2)}, {10, Row(0, 2)}, {20, Row(0, 4)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One that reaches 5px into the content, which goes round it; and what is over it is in its own way. It keeps its height.
  const auto reach = [&](const std::string & over, const char * in) {
    return Lay("<fieldset style='width:100px'>" + over + "<legend id=l style='wrap-flow:both;width:20px;margin-bottom:-5px'>" + Boxes(2) + "</legend><p id=p>" + Boxes(4) +
               "</p></fieldset>", in, more);
  };
  EXPECT_EQ(reach("", "p").at, (L{{5, Row(20, 4)}}));
  EXPECT_EQ(reach("", "l").at, (L{{0, Row(0, 2)}}));
  const Laid under = reach("<b class=x style='left:0;top:-5px;width:10px;height:10px'></b>", "l"); // (the padding box is under the legend)
  EXPECT_EQ(under.at, (L{{0, Row(10, 1)}, {10, Row(0, 1)}}));
  EXPECT_EQ(under.id.at("l"), (Place{0, 0, 20, 10, nullptr}));
  EXPECT_EQ(under.id.at("p").y, 5);
  EXPECT_EQ(under.boxes.size(), 6u);
}

TEST(WrapFlow, LinesOfAnotherWritingModeWrap) {
  // 20px wide and 10 high, in the upper left corner of columns 20px high: a column in it has one box, under it, and another two.
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>";
  const auto lay = [&](const std::string & body, const char * in = "") {
    const Laid l = Lay("<div class=s>" + body + "</div>", in);
    EXPECT_EQ(l.refused, std::vector<std::string>{}) << body;
    return l;
  };
  const auto columns = [&](const std::string & mode, const std::string & more, int n) {
    return lay(x + "<div style='width:40px;height:20px;writing-mode:" + mode + ";" + more + "'>" + Boxes(n) + "</div>").at;
  };
  for (const char * more : {"", "display:flow-root", "position:absolute;left:0;top:0"}) {
    // From the left: the first two are the short ones. In one of them the last is at the bottom.
    EXPECT_EQ(columns("vertical-lr", more, 3), (L{{0, {20}}, {10, {0, 10}}})) << more;
    EXPECT_EQ(columns("sideways-lr", more, 3), (L{{10, {0, 10, 20}}})) << more;
    for (const char * mode : {"vertical-rl", "sideways-rl"}) {
      EXPECT_EQ(columns(mode, more, 5), (L{{0, {20, 30}}, {10, {10, 20, 30}}})) << mode << more;
    }
    // Upward, and the other way across it: the sides of an exclusion are those of the line.
    EXPECT_EQ(columns("vertical-lr", std::string("direction:rtl;") + more, 3), (L{{10, {0, 10, 20}}})) << more;
  }
  // As wide as its columns, which the one it loses a box in makes one more, and so again: it is told until it stays.
  EXPECT_EQ(lay(x + "<div style='height:20px;writing-mode:vertical-rl'>" + Boxes(2) + "</div>").at, (L{{10, {0, 10}}}));
  EXPECT_EQ(lay(x + "<div style='height:20px;writing-mode:vertical-rl'>" + Boxes(4) + "</div>").at, (L{{0, {20}}, {10, {0, 10, 20}}}));
  // Under it nothing is in the way, and what is after the box is under it.
  EXPECT_EQ(lay(x + "<p style='height:10px'></p><div style='height:20px;writing-mode:vertical-lr'>" + Boxes(2) + "</div><p>" + Boxes(1) + "</p>").at,
      (L{{10, {0}}, {20, {0}}, {30, {0}}}));
  // An item, and a cell.
  EXPECT_EQ(lay(x + "<div style='display:flex'><p style='writing-mode:vertical-rl;height:20px'>" + Boxes(4) + "</p></div>").at, (L{{0, {20}}, {10, {0, 10, 20}}}));
  EXPECT_EQ(lay(x + "<table style='border-spacing:0'><tr><td style='padding:0;vertical-align:top;writing-mode:vertical-lr;width:40px;height:20px'>" + Boxes(3) + "</table>").at,
      (L{{0, {20}}, {10, {0, 10}}}));
  // The other way: lines across, in columns; and columns in those again.
  const auto in = [&](const std::string & mode, const std::string & body) {
    return Lay("<div class=s style='height:100px;writing-mode:" + mode + "'>" + x + body + "</div>").at;
  };
  for (const char * mode : {"vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    EXPECT_EQ(in(mode, "<div style='writing-mode:horizontal-tb;width:100px;height:100px'>" + Boxes(10) + "</div>"), (L{{0, Row(20, 8)}, {10, Row(0, 2)}})) << mode;
    EXPECT_EQ(in(mode, "<div style='writing-mode:horizontal-tb;width:100px;height:100px'><div style='writing-mode:vertical-lr;height:20px;width:40px'>" + Boxes(3) + "</div></div>"),
        (L{{0, {20}}, {10, {0, 10}}})) << mode;
  }
  // A shape and its margin turn with it: the lower left half of a square of 40px, whose columns are 10, 20, 30 and 40px down when they end.
  EXPECT_EQ(lay("<b class=x style='left:0;top:0;width:40px;height:40px;shape-outside:polygon(0 0,40px 0,0 40px)'></b><div style='writing-mode:vertical-lr;height:50px;width:40px'>" +
                Boxes(10) + "</div>").at,
      (L{{10, {30}}, {20, {20, 30}}, {30, {10, 20, 30}}, {40, {0, 10, 20, 30}}}));
  EXPECT_EQ(lay("<b class=x style='left:0;top:0;width:10px;height:10px;shape-outside:border-box;shape-margin:10px'></b><div style='writing-mode:vertical-lr;height:30px;width:20px'>" +
                Boxes(3) + "</div>").at.back().first, 20);
}

TEST(WrapFlow, ABoxThatNoPlaceSettlesWrapsAsWhereItWas) {
  // At the bottom of 40px: one line, on the exclusion; two if it goes round that, the first of which is over it and then has room for all.
  // It is laid out round what is where its one line was, and then stands where its two put it.
  const std::string x = "<b class=x style='left:0;top:30px;width:50px;height:10px'></b>";
  const L two = {{20, Row(50, 5)}, {30, Row(0, 5)}};
  for (const std::string & body : {"<div class=s style='height:40px'>" + x + "<div style='position:absolute;left:0;bottom:0;width:100px'>" + Boxes(10) + "</div></div>",
           "<div class=s style='height:40px;display:grid;align-items:end'>" + x + "<p>" + Boxes(10) + "</p></div>",
           "<div class=s style='height:40px;display:flex;flex-direction:column;justify-content:end'>" + x + "<p>" + Boxes(10) + "</p></div>"}) {
    const Laid l = Lay(body);
    EXPECT_EQ(l.at, two) << body;
    EXPECT_EQ(l.refused, std::vector<std::string>{}) << body;
  }
  // Where the places it comes back to are not the first of all: one line, two, three, two and so on. It is still the first that counts.
  const std::string y = "<b class=x style='left:0;top:30px;width:50px;height:10px'></b><b class=x style='left:0;top:20px;width:60px;height:10px'></b>"
                        "<b class=x style='left:0;top:10px;width:40px;height:10px'></b>";
  for (const std::string & body : {"<div class=s style='height:40px'>" + y + "<div style='position:absolute;left:0;bottom:0;width:100px'>" + Boxes(10) + "</div></div>",
           "<div class=s style='height:40px;display:grid;align-items:end'>" + y + "<p>" + Boxes(10) + "</p></div>"}) {
    EXPECT_EQ(Lay(body).at, two) << body;
  }
  // A row's place depends on its own height where the rows share the table's: at 30 of 60 with one line, 20 with two, 15 with three.
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:30px;width:50px;height:10px'></b><b class=x style='left:0;top:28px;width:60px;height:2px'></b>"
                "<b class=x style='left:0;top:15px;width:40px;height:2px'></b><table style='border-spacing:0;width:100px;height:60px'><tr><td style='padding:0'><p style='height:10px'></p>"
                "<tr><td style='padding:0;vertical-align:top'>" + Boxes(10) + "</table></div>").at, two);
  // Each box begins anew: the second takes six rounds, beside what leaves room for one in a line.
  const Laid after = Lay("<div class=s style='height:40px'>" + x + "<b class=x style='left:200px;top:-100px;width:90px;height:140px'></b>"
                         "<div style='position:absolute;left:0;bottom:0;width:100px'>" + Boxes(10) + "</div>"
                         "<div id=n style='position:absolute;left:200px;bottom:0;width:100px'>" + Boxes(6) + "</div></div>", "n");
  EXPECT_EQ(after.at.size(), 6u);
  EXPECT_EQ(after.refused, std::vector<std::string>{});
  // The same of columns at the right, in flow: one of two boxes, or two of one, of which the left is beside it.
  const Laid c = Lay("<div class=s style='direction:rtl'><b class=x style='left:90px;top:0;width:10px;height:10px'></b>"
                     "<div style='direction:ltr;writing-mode:vertical-lr;height:20px'>" + Boxes(2) + "</div></div>");
  EXPECT_EQ(c.at, (L{{0, {90}}, {10, {80}}}));
  EXPECT_EQ(c.refused, std::vector<std::string>{});
}

TEST(WrapFlow, ABoxThatTakesLongToSettleIsNotTakenForOneThatDoesNot) {
  // At the bottom of 5000px beside what leaves a line of 10 room for one box; under that a line has ten. Told where it is, the box ends lower than
  // that by the lines it took more, so each time a tenth of the boxes under it, rounded up, gets a line of its own beside it. That goes on until
  // there is none, 50 of them in 22 times and 400 in 41, of which 32 are allowed.
  const auto lay = [&](int n) {
    return Lay("<div class=s style='height:5000px'><b class=x style='left:0;top:0;width:90px;height:5000px'></b>"
               "<div style='position:absolute;left:0;bottom:0;width:100px'>" + Boxes(n) + "</div></div>");
  };
  for (const int n : {6, 50}) {
    const Laid l = lay(n);
    EXPECT_EQ(l.refused, std::vector<std::string>{}) << n;
    L alone;
    for (int k = n; k > 0; k--) {
      alone.push_back({5000.0 - 10 * k, {90}});
    }
    EXPECT_EQ(l.at, alone) << n;
  }
  EXPECT_EQ(lay(400).refused, std::vector<std::string>{"a box whose place in a wrapping context does not settle (7.Z9)"});
}

// Where a box stands that no place settles is of the page alone: not of what was laid out before, nor of what is kept from it.
TEST(WrapFlow, ALayoutKeptFromBeforeIsTheOneMadeAnew) {
  const std::string sheet = "#s{height:40px} .t{bottom:0;top:auto;left:0;width:100px} .a{position:absolute} .g{display:grid;align-items:end} .f{display:flex;flex-direction:column;justify-content:end}"
                            ".m{align-content:center} .w{width:80px} .h{height:60px !important} .u{top:0;left:0;width:50px;height:10px} .v{top:30px;left:0;width:50px;height:10px}"
                            ".l{top:20px;left:60px;width:30px;height:20px} .k{position:relative} .n{display:none} .r{writing-mode:vertical-lr;height:30px}";
  const std::string body = "<div class=s id=s><b class='x v' id=x></b><b class='x n' id=z></b><div class='a t' id=p>" + Boxes(10) + "</div><p id=q>" + Boxes(1) + "<span id=o><b class=n id=j></b>" + Boxes(3) + "</span>" +
                           "</p><table style='border-spacing:0;width:100px'><tr id=e><td style='padding:0'><b class=n id=y></b>" + Boxes(7) + "</table></div>";
  const std::vector<std::pair<std::string, std::vector<std::string>>> edits = {
      {"#s", {"s", "s g", "s f", "s m", "s h", "s g h", "s w", "s f w", "s m h"}}, {"#x", {"x v", "x u", "x l", "x n", "u a"}},
      {"#z", {"x n", "x u", "x l", "x v"}}, {"#p", {"a t", "", "w", "a t w", "r", "a t r", "n"}}, {"#q", {"", "w", "a t", "n", "r"}},
      {"#e", {"k", "", "k"}}, {"#y", {"x u", "x l", "n"}},
      {"#o", {"k", "", "k"}}, {"#j", {"x u", "x l", "n"}}};
  std::mt19937 rng(20261223);
  int compared = 0, standing = 0;
  for (int seq = 0; seq < 40; seq++) {
    Kept live(body, sheet), shadow(body, sheet);
    Lay(live, "", 1);
    for (int step = 0; step < 20; step++) {
      const auto & [id, to] = edits[rng() % edits.size()];
      const std::string & cls = to[rng() % to.size()];
      for (Kept * k : {&live, &shadow}) {
        ASSERT_EQ(gmark_tree_element_set_attribute(k->page.el(id.c_str()), nullptr, nullptr, "class", cls.c_str(), cls.size()), GMARK_TREE_OK);
      }
      const GLAY_Change change = {live.page.el(id.c_str()), GLAY_CHANGE_STYLE};
      ASSERT_EQ(glay_context_changed(live.c, &change, 1, nullptr), GLAY_OK);
      Kept fresh(body, sheet);
      for (const auto & e : edits) {
        GMARK_Tree_Attribute at;
        const std::string now = gmark_tree_element_get_attribute(shadow.page.el(e.first.c_str()), nullptr, "class", &at) ? at.value : "";
        ASSERT_EQ(gmark_tree_element_set_attribute(fresh.page.el(e.first.c_str()), nullptr, nullptr, "class", now.c_str(), now.size()), GMARK_TREE_OK);
      }
      const Laid a = Lay(live, "", 2 + step), b = Lay(fresh, "", 1);
      ASSERT_EQ(a.at, b.at) << "sequence " << seq << " step " << step;
      ASSERT_EQ(a.id, b.id) << "sequence " << seq << " step " << step;
      ASSERT_EQ(b.refused, std::vector<std::string>{});
      compared++;
      const Place & x = b.id.count("x") ? b.id.at("x") : Place{};
      for (const Place & i : b.boxes) {
        if (i.x < x.x + x.w && x.x < i.x + i.w && i.y < x.y + x.h && x.y < i.y + i.h) {
          standing++;
          break;
        }
      }
    }
  }
  EXPECT_EQ(compared, 800);
  EXPECT_GT(standing, 20) << "boxes that no place settles are among them";
}

TEST(WrapFlow, ABoxThatNoPlaceSettlesIsNotSearchedForAgain) {
  // The inner of two on the grid settles nowhere, as its first line is of one box in one place and the last beside it. The outer takes it as
  // it is, and does not go round after round itself, which would be refused.
  const Laid l = Lay("<div class=s style='line-grid:create;line-height:30px'><b class=x style='bottom:20px;width:60px;height:30px'></b><div style='line-height:20px'>"
                     "<div style='box-snap:last-baseline'><div style='box-snap:baseline'><p style='box-snap:block-start'>" + Boxes(1) + "</p>" + Boxes(1) + "</div></div>" +
                     Boxes(1) + "<p>" + Boxes(1) + "</p></div></div>");
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, ContentThatIsMovedWrapsWhereItIs) {
  const std::string x = "<b class=x style='left:0;top:0;width:50px;height:20px'></b>";
  // In the middle of 40px: one line of 10 at 15, on the exclusion; 5 beside it and the rest under it, 10 to 30.
  EXPECT_EQ(Lay("<div class=s style='height:40px;align-content:center'>" + x + Boxes(10) + "</div>").at, (L{{10, Row(50, 5)}, {20, Row(0, 5)}}));
  EXPECT_EQ(Lay("<div class=s style='height:40px;align-content:end'>" + x + Boxes(10) + "</div>").at, (L{{30, kFull}}));
  EXPECT_EQ(Lay("<div class=s>" + x + "<table style='border-spacing:0;width:100px;height:40px'><tr><td style='padding:0;vertical-align:middle'>" + Boxes(10) + "</table></div>").at,
      (L{{10, Row(50, 5)}, {20, Row(0, 5)}}));
}

TEST(WrapFlow, AShapeIsTurnedForEachWritingMode) {
  // One exclusion with a shape, 10 wide at the left of 40, beside boxes of either vertical mode: the right column has the boxes in both.
  const std::string x = "<b class=x style='left:0;top:0;width:40px;height:20px;shape-outside:inset(0 30px 0 0)'></b>";
  const auto lay = [&](const char * mode) {
    return "<div style='position:absolute;left:0;top:0;width:20px;height:20px;writing-mode:" + std::string(mode) + "'>" + Boxes(2) + "</div>";
  };
  const L right = {{0, {10}}, {10, {10}}}, both = {{0, {10, 10}}, {10, {10, 10}}};
  EXPECT_EQ(Lay("<div class=s>" + x + lay("vertical-lr") + "</div>").at, right);
  EXPECT_EQ(Lay("<div class=s>" + x + lay("vertical-rl") + "</div>").at, right);
  EXPECT_EQ(Lay("<div class=s>" + x + lay("vertical-lr") + lay("vertical-rl") + "</div>").at, both);
  EXPECT_EQ(Lay("<div class=s>" + x + lay("vertical-rl") + lay("vertical-lr") + "</div>").at, both) << "the shape's first turn is not the second's";
}

TEST(WrapFlow, ColumnsWrap) {
  // Two of 50, 20 high. The second has the area over its first 20 in its first line.
  const std::string x = "<b class=x style='left:50px;top:0;width:20px;height:10px'></b>", style = "columns:2;column-gap:0;column-fill:auto;height:20px;orphans:1;widows:1";
  const L want = {{0, Join(Row(0, 5), Row(70, 3))}, {10, Row(0, 10)}};
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='" + style + "'>" + Boxes(18) + "</div></div>").at, want);
  // One where the columns begin at 10 down is in the way of the lines at its height alone.
  EXPECT_EQ(Lay("<div class=s>" + x + "<div style='padding-top:10px;" + style + "'>" + Boxes(20) + "</div></div>").at, (L{{10, Row(0, 10)}, {20, Row(0, 10)}}));
  // A box that spans the columns goes round what is beside it as any block does, and the columns under it round what is beside them.
  const std::string low = "<b class=x style='left:50px;top:10px;width:20px;height:10px'></b><b class=x style='left:0;top:20px;width:20px;height:10px'></b>";
  EXPECT_EQ(Lay("<div class=s>" + low + "<div style='columns:2;column-gap:0;orphans:1;widows:1'>" + Boxes(10) + "<div style='column-span:all'>" + Boxes(8) + "</div>" +
                Boxes(8) + "</div></div>").at,
      (L{{0, Row(0, 10)}, {10, Join(Row(0, 5), Row(70, 3))}, {20, Join(Row(20, 3), Row(50, 5))}}));
  // A shape is of the whole box: 10 in on either side of both, not of each.
  EXPECT_EQ(Lay("<div class=s style='shape-inside:inset(0 10px);" + style + "'>" + Boxes(16) + "</div>").at, (L{{0, Row(10, 8)}, {10, Row(10, 8)}}));
}

// Whose containing block is an inline box is an exclusion to the content of that, and to nothing else on its lines.
TEST(WrapFlow, OneInAnInlineBoxIsToItsContentAlone) {
  const auto lay = [&](int before, const std::string & at, int in, int after, const std::string & more = "") {
    const Laid l = Lay("<div class=s style='position:static;" + more + "'>" + Boxes(before) + "<span style='position:relative'><b class=x style='" + at + "'></b>" +
                       Boxes(in) + "</span>" + Boxes(after) + "</div>");
    EXPECT_EQ(l.refused, std::vector<std::string>{});
    return l.at;
  };
  // All of the text is in it.
  EXPECT_EQ(lay(0, "left:40px;top:0;width:20px;height:10px", 12, 0), (L{{0, Join(Row(0, 4), Row(60, 4))}, {10, Row(0, 4)}}));
  // Text before it and after it is where the area is, and that in it is not.
  EXPECT_EQ(lay(3, "left:-20px;top:0;width:20px;height:10px", 3, 2), (L{{0, Row(0, 8)}}));
  EXPECT_EQ(lay(3, "left:20px;top:0;width:20px;height:10px", 4, 1), (L{{0, Join(Row(0, 5), Row(70, 3))}}));
  EXPECT_EQ(lay(0, "left:40px;top:0;width:20px;height:10px", 2, 8), (L{{0, Row(0, 10)}}));
  // On its first line, on one between and on its last.
  EXPECT_EQ(lay(3, "left:-30px;top:0;width:20px;height:30px", 17, 4), (L{{0, Row(0, 10)}, {10, Row(20, 8)}, {20, Join(Row(20, 2), Row(40, 4))}}));
  // The same from the right.
  EXPECT_EQ(lay(3, "right:20px;top:0;width:20px;height:10px", 4, 1, "direction:rtl"), (L{{0, Join(Row(0, 3), Row(50, 5))}}));
}

TEST(WrapFlow, WhatIsInAnInlineBoxWrapsAroundItsExclusions) {
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:10px'></b>", f = "<b id=f style='position:absolute;left:0;top:0;width:30px'>" + Boxes(1) + "</b>";
  const std::string back = std::string(f).replace(f.find("left:0"), 6, "left:-20px"); // (the box begins at 20, where its text goes)
  const std::string open = "<span style='position:relative'>";
  const L over = {{0, Row(0, 1)}}, round = {{0, Row(20, 1)}};
  EXPECT_EQ(Lay("<div class=s>" + open + x + back + Boxes(2) + "</span></div>", "f").at, round);
  EXPECT_EQ(Lay("<div class=s>" + open + x + open + back + Boxes(2) + "</span></span></div>", "f").at, round) << "in a box in it";
  EXPECT_EQ(Lay("<div class=s>" + f + open + x + Boxes(2) + "</span></div>", "f").at, over) << "the block's";
  EXPECT_EQ(Lay("<div class=s>" + open + f + Boxes(1) + "</span>" + open + "<b class=x style='left:-10px;top:0;width:20px;height:10px'></b>" + Boxes(2) + "</span></div>", "f").at, over) << "another's";
  // Text of a box in it is its own; that of an inline-block is that block's.
  EXPECT_EQ(Lay("<div class=s>" + open + x + "<em>" + Boxes(2) + "</em></span></div>").at, (L{{0, Row(20, 2)}}));
  EXPECT_EQ(Lay("<div class=s>" + open + x + "<b id=f style='display:inline-block;margin-left:-20px'>" + Boxes(2) + "</b></span></div>", "f").at, (L{{0, Row(0, 2)}}));
  // Each of two boxes has its own.
  const std::string y = "<b class=x style='left:10px;top:0;width:20px;height:10px'></b>";
  EXPECT_EQ(Lay("<div class=s>" + open + y + Boxes(2) + "</span>" + open + y + Boxes(2) + "</span></div>").at, (L{{0, {0, 30, 50, 60}}})) << "the second's is where that began, at 20, without the first's";
  // One is painted over the other, which wraps around it, but not around the block's text.
  EXPECT_EQ(Lay("<div class=s>" + open + "<b class=x id=f style='left:0;top:0;width:40px;height:10px'>" + Boxes(1) + "</b>" + x + Boxes(2) + "</span></div>", "f").at, round);
}

TEST(WrapFlow, AWordThatIsHalfInAnInlineBoxIsWhollyClear) {
  // Its second half is on the area at 90, on the next line it is not, and then nothing of the box is on the first.
  const Laid l = Lay("<div class=s>" + Boxes(8) + "a<span style='position:relative'><b class=x style='left:0;top:0;width:10px;height:10px'></b>a</span>" + Boxes(1) + "</div>");
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  EXPECT_EQ(l.at, (L{{0, Row(0, 8)}, {10, Row(20, 1)}}));
  // One laying later: another box is moved first, which puts the word there.
  EXPECT_EQ(Lay("<div class=s>" + Boxes(1) + "<span style='position:relative'><b class=x style='left:0;top:0;width:10px;height:10px'></b>" + Boxes(1) + "</span>" + Boxes(5) +
                "a<span style='position:relative'><b class=x style='left:10px;top:0;width:10px;height:10px'></b>a</span>" + Boxes(1) + "</div>").at,
      (L{{0, Join({0}, Row(20, 6))}, {10, Row(20, 1)}}));
}

// The box before moves where the second begins, by 5px, but not where it ends, which is after what is too wide for the first line. The text
// between them is not kept out of the second's area, which was over what is its end now.
TEST(WrapFlow, WhereAnInlineBoxBeginsIsLookedAtAgain) {
  const std::string open = "<span style='position:relative'><b class=x style='left:0;top:0;height:10px;width:5px'></b>";
  EXPECT_EQ(Lay("<div class=s>" + Boxes(1) + open + Boxes(1) + "</span>" + Boxes(3) + open + Boxes(1) + "<i style='width:60px'></i></span></div>").at,
      (L{{0, {0, 15, 25, 35, 45, 55}}, {10, {0}}}));
}

// The parts of a box that a block divides are one box, and the block is not in it. Nor is a block of another writing mode.
TEST(WrapFlow, ABlockInAnInlineBoxIsNotOfIt) {
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:30px'></b>";
  EXPECT_EQ(Lay("<div class=s><span style='position:relative'>" + x + Boxes(1) + "<p>" + Boxes(1) + "</p>" + Boxes(1) + "</span></div>").at, (L{{0, {20}}, {10, {0}}, {20, {20}}}));
  EXPECT_EQ(Lay("<div class=s><span style='position:relative'>" + x + Boxes(1) + "</span><p style='writing-mode:vertical-lr;height:20px'>" + Boxes(2) + "</p></div>").at,
      (L{{0, {20}}, {10, {0}}, {20, {0}}}));
}

TEST(WrapFlow, AnExclusionOfAnInlineBoxBecomesTheBlocks) {
  // In the same place both times: only what wraps around it changes.
  Kept kept("<div class=s><span id=o class=k><b class=x style='left:0;top:0;width:20px;height:20px'></b></span>" + Boxes(1) + "<p id=q>" + Boxes(2) + "</p></div>", ".k{position:relative}");
  for (int k = 0; k < 4; k++) {
    const std::string cls = k % 2 ? "" : "k";
    ASSERT_EQ(gmark_tree_element_set_attribute(kept.page.el("#o"), nullptr, nullptr, "class", cls.c_str(), cls.size()), GMARK_TREE_OK);
    const GLAY_Change change = {kept.page.el("#o"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(kept.c, &change, 1, nullptr), GLAY_OK);
    EXPECT_EQ(Lay(kept, "q", 2 + k).at, (L{{10, Row(k % 2 ? 20 : 0, 2)}})) << k;
  }
}

TEST(WrapFlow, AnInlineBoxInAnotherWritingModeHasThem) {
  for (const char * mode : {"vertical-lr", "sideways-lr", "vertical-rl;direction:rtl", "sideways-lr;direction:rtl"}) {
    const bool up = std::string(mode) == "sideways-lr" || std::string(mode) == "vertical-rl;direction:rtl";
    const Laid l = Lay("<div class=s style='position:static;width:10px;height:100px;writing-mode:" + std::string(mode) + "'>" + Boxes(3) +
                       "<span style='position:relative'><b class=x style='" + (up ? "bottom" : "top") + ":20px;left:0;width:10px;height:20px'></b>" + Boxes(4) + "</span>" + Boxes(1) + "</div>");
    L want;
    for (const double at : {0, 10, 20, 30, 40, 70, 80, 90}) {
      want.push_back({up ? 90 - at : at, {0}});
    }
    std::sort(want.begin(), want.end());
    EXPECT_EQ(l.at, want) << mode;
  }
}

// Its padding is its own, and that of a box before it is not: 5px and 3px at the ends of each. The box begins at 28, and the area is from 53 to 63, or from 18 to 38.
// The last line of a box ends it at the left where text goes to the left: 4 boxes are before it, 6 of its own on its first line and 6 on the next,
// round the area, and 2 of the 3 after it.
TEST(WrapFlow, AnInlineBoxOfTwoLinesFromRightToLeft) {
  const Laid l = Lay("<div class=s dir=rtl>" + Boxes(4) + "<span style='position:relative'><b class=x style='right:-30px;top:10px;width:20px;height:10px'></b>" + Boxes(12) +
                     "</span>" + Boxes(3) + "</div>");
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, Join(Row(0, 7), {90})}, {20, {90}}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, TheEdgesOfInlineBoxesAreCounted) {
  for (const char * mode : {"horizontal-tb", "horizontal-tb;direction:rtl", "horizontal-tb;direction:rtl;display:flow-root", "sideways-lr", "sideways-lr;direction:rtl"}) for (const bool over : {false, true}) {
    const std::string m = mode;
    const bool across = m[0] == 'h', back = m.rfind("horizontal-tb;direction:rtl", 0) == 0 || m == "sideways-lr";
    const Laid l = Lay("<div class=s style='position:static;width:" + std::string(across ? "100px" : "10px;height:100px") + ";writing-mode:" + m + "'><u style='padding-inline:5px 3px'>" + Boxes(2) +
                       "</u><span style='position:relative;padding-inline:5px 3px'><b class=x style='inset-inline-start:" + std::string(over ? "-10px;inline-size:20px" : "25px;inline-size:10px") + ";inset-block-start:0;block-size:10px'></b>" +
                       Boxes(3) + "</span>" + Boxes(1) + "</div>");
    L want;
    P row;
    for (const double at : over ? P{5, 15, 43, 53, 63, 76} : P{5, 15, 33, 43, 63, 76}) {
      const double x = back ? 90 - at : at;
      if (across) row.push_back(x);
      else want.push_back({x, {0}});
    }
    std::sort(row.begin(), row.end());
    if (across) want.push_back({0, row});
    std::sort(want.begin(), want.end());
    EXPECT_EQ(l.at, want) << mode;
  }
}

// Against a line filled box by box: only those in the inline box pass over its area.
TEST(WrapFlow, AnInlineBoxAmongText) {
  std::mt19937 rng(11);
  const auto pick = [&](int n) { return (int)(rng() % (unsigned)n); };
  int moved = 0;
  for (int round = 0; round < 400; round++) {
    const int before = pick(14), in = 1 + pick(25), after = pick(14);
    const int left = 5 * (pick(24) - 8), top = 5 * (pick(8) - 1), wide = 5 + 5 * pick(24), high = 5 + 5 * pick(6);
    const int x0 = 10 * (before % 10) + left, y0 = 10 * (before / 10) + top;
    const int first = before && pick(2) ? 1 + pick(before) : 0, push = 5 * pick(5); // another box before it, which its own area moves
    L want;
    int x = 0, y = 0;
    for (int k = 0; k < before + in + after; k++) {
      const bool inside = k >= before && k < before + in;
      for (;;) {
        if (inside && y < y0 + high && y0 < y + 10 && x < x0 + wide && x0 < x + 10) {
          x = x0 + wide;
          moved++;
        }
        if (k < first && !y && x < push) {
          x = push;
        }
        if (x + 10 <= 100) {
          break;
        }
        x = 0;
        y = want.empty() || want.back().first != y ? y0 + high : y + 10; // (a line with no room at all is where the area ends)
      }
      if (want.empty() || want.back().first != y) want.push_back({(double)y, {}});
      want.back().second.push_back(x);
      x += 10;
    }
    const auto px = [](int v) { return std::to_string(v) + "px;"; };
    const std::string body = "<div class=s style='position:static'><span style='position:relative'><b class=x style='left:0;top:0;height:10px;width:" + px(first ? push : 0) + "'></b>" + Boxes(first) + "</span>" +
                             Boxes(before - first) + "<span style='position:relative'><b class=x style='left:" + px(left) + "top:" + px(top) +
                             "width:" + px(wide) + "height:" + px(high) + "'></b>" + Boxes(in) + "</span>" + Boxes(after) + "</div>";
    const Laid l = Lay(body);
    EXPECT_EQ(l.at, want) << body;
    EXPECT_EQ(l.refused, std::vector<std::string>{});
  }
  EXPECT_GT(moved, 100);
}

// "Exclusions potentially impact the content laid out in region chains, just as for non-regions": what one region shows is where it is in a block
// container that begins a formatting context. '%' in `body` is that box, with `style`.
void SameInARegion(const std::string & body, const std::string & style, const std::string & content) {
  const size_t at = body.find('%');
  ASSERT_NE(at, std::string::npos) << body;
  const Laid box = Lay(std::string(body).replace(at, 1, "<div class=f style='" + style + "'><div id=q>" + content + "</div></div>"), "", ".f{display:flow-root}");
  const Laid region = Lay("<div id=q style='flow-into:n'>" + content + "</div>" + std::string(body).replace(at, 1, "<div style='flow-from:n;" + style + "'></div>"));
  EXPECT_EQ(region.at, box.at) << body << style;
  EXPECT_EQ(region.refused, std::vector<std::string>{}) << body << style;
  EXPECT_EQ(box.refused, std::vector<std::string>{}) << body << style;
}

TEST(WrapFlow, TheContentOfARegionWrapsAsThatOfABox) {
  const std::string x = "<b class=x style='left:0;top:0;width:20px;height:15px'></b>";
  const struct {
    std::string body, style;
  } rows[] = {
      {"<div class=s>" + x + "%</div>", ""},
      {"<div class=s>" + x + "%</div>", "height:20px"},
      {"<div class=s>" + x + "%</div>", "margin:5px 0 0 10px;padding:5px"},
      {"<div class=s dir=rtl>" + x + Boxes(3) + "%</div>", ""},
      {"<div class=s><b class=x style='left:30px;top:15px;width:20px;height:20px'></b><p>" + Boxes(12) + "</p>%<p>" + Boxes(12) + "</p></div>", ""},
      {"<div class=s><b class=x style='left:0;bottom:0;width:20px;height:15px'></b>%</div>", ""},
      {"<div class=s style='display:flex'><b class=x style='left:0;top:5px;width:20px;height:10px'></b><p style='width:10px'></p>%</div>", "width:70px"},
      {"<div class=s style='display:grid'>" + x + "<p style='height:10px'></p>%</div>", ""},
      {"<div class=s>" + x + "%" + Boxes(9) + "</div>", "float:left;width:60px"},
      {"<div class=s>" + x + Boxes(1) + "%</div>", "display:inline-block;width:50px"},
      {"<div class=s>" + x + "<div style='display:table;width:100px'>%</div></div>", "display:table-cell"},
      {"<div class=s>" + x + "<div style='columns:2;column-gap:0'>%</div></div>", ""},
      {"<div class=s>" + x + "%</div>", "columns:2;column-gap:0"},
      {"<div class=s>" + x + "%</div>", "position:absolute;left:10px;top:5px;width:60px"},
  };
  for (const auto & k : rows) {
    const std::string content = Boxes(13) + "<br>" + Boxes(12);
    SameInARegion(k.body, k.style, k.body.find("rtl") == std::string::npos ? content : "<div dir=rtl>" + content + "</div>");
  }
}

// The same with areas anywhere, from above or below, and boxes beside the region.
TEST(WrapFlow, TheContentOfARegionWrapsAsThatOfABoxAnywhere) {
  std::mt19937 random(9);
  const auto any = [&](int from, int to) { return from + static_cast<int>(random() % static_cast<unsigned>(to - from + 1)); };
  for (int k = 0; k < 150 && !testing::Test::HasFailure(); k++) {
    std::string areas;
    for (int n = any(1, 3); n; n--) {
      const char * const side = any(0, 3) ? "top" : "bottom";
      areas += "<b class=x style='left:" + std::to_string(any(0, 8) * 10) + "px;" + side + ":" + std::to_string(any(0, 50)) + "px;width:" + std::to_string(any(1, 6) * 10) +
               "px;height:" + std::to_string(any(1, 30)) + "px'></b>";
    }
    SameInARegion("<div class=s>" + areas + "<p>" + Boxes(any(0, 15)) + "</p>%<p>" + Boxes(any(0, 15)) + "</p></div>", any(0, 1) ? "" : "margin:3px 0 0 10px", Boxes(any(1, 30)));
  }
}

// Each region of a chain has its own place among the areas, which says how much of the flow it holds.
TEST(WrapFlow, EachRegionOfAChainWrapsWhereItIs) {
  const auto chain = [](int boxes, const std::string & first, const std::string & second, const std::string & body) {
    return Lay("<div style='flow-into:n'>" + Boxes(boxes) + "</div>" + body, "", "#r{flow-from:n;" + first + "} #t{flow-from:n;" + second + "}");
  };
  // 20px of the first line of the first, half of the first line of the second.
  Laid l = chain(30, "height:20px", "", "<div class=s><b class=x style='left:0;top:0;width:20px;height:10px'></b><div id=r></div></div>"
                                        "<div class=s><b class=x style='left:0;top:0;width:50px;height:10px'></b><div id=t></div></div>");
  EXPECT_EQ(l.at, (L{{0, Row(20, 8)}, {10, kFull}, {20, Row(50, 5)}, {30, Row(0, 7)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // The first is as high as its part is there, three lines and not two; so the second begins at 30, where the lower area is.
  l = Lay("<div style='flow-into:n'>" + Boxes(20) + "<p style='break-before:region'>" + Boxes(14) + "</p></div>"
          "<div class=s><b class=x style='left:0;top:0;width:50px;height:10px'></b><b class=x style='left:0;top:30px;width:90px;height:10px'></b>"
          "<div id=r></div><div id=t></div></div>", "", "#r,#t{flow-from:n}");
  EXPECT_EQ(l.at, (L{{0, Row(50, 5)}, {10, kFull}, {20, Row(0, 5)}, {30, {90}}, {40, kFull}, {50, Row(0, 3)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // The area hangs from the end of a box whose height the first region decides: 30px without it, so that it is at 20.
  l = Lay("<div style='flow-into:n'>" + Boxes(30) + "<p style='break-before:region'>" + Boxes(4) + "</p></div>"
          "<div class=s><b class=x style='left:0;bottom:0;width:50px;height:10px'></b><div id=r></div></div><div id=t></div>", "", "#r,#t{flow-from:n}");
  EXPECT_EQ(l.at, Lay("<div class=s><b class=x style='left:0;bottom:0;width:50px;height:10px'></b><div style='display:flow-root'>" + Boxes(30) + "</div></div>" + Boxes(4)).at);
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // The last holds nothing where it comes to be, though it held a line where it was first thought to be, at 0: it is not as high as that.
  l = Lay("<div style='flow-into:m'>" + Boxes(10) + "</div><div style='flow-into:n'>" + Boxes(8) + "</div>"
          "<div class=s><b class=x style='left:0;top:0;width:70px;height:10px'></b><div style='flow-from:m'></div><div id=r></div><div id=t></div>" + Boxes(2) + "</div>", "",
      "#r{flow-from:n;height:10px} #t{flow-from:n}");
  EXPECT_EQ(l.at, (L{{0, Row(70, 3)}, {10, Row(0, 7)}, {20, Row(0, 8)}, {30, Row(0, 2)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // A region in the flow of another: the areas are round both.
  l = Lay("<div style='flow-into:m'>" + Boxes(12) + "</div><div style='flow-into:n'>" + Boxes(3) + "<div id=t style='flow-from:m'></div></div>"
          "<div class=s><b class=x style='left:0;top:0;width:20px;height:20px'></b><div id=r style='flow-from:n'></div></div>");
  EXPECT_EQ(l.at, (L{{0, Row(20, 3)}, {10, Row(20, 8)}, {20, Row(0, 4)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // An element's fragment boxes, each 20px high.
  l = Lay("<div class=s><b class=x style='left:0;top:15px;width:40px;height:10px'></b><div style='continue:fragments;height:20px'>" + Boxes(36) + "</div></div>");
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, Row(40, 6)}, {20, Row(40, 6)}, {30, kFull}, {40, Row(0, 4)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

// The area is 20px above the end of the box round both regions. Where it is beside the first one's second line, 10 boxes are left for the other,
// which are two lines; so the area is 10px lower, below the first, and 5 are left, which are one. No place settles that.
// Regions of flows of their own under one another: where one is is known when those over it are as high as what is in them there. The same
// in the flow of another region.
TEST(WrapFlow, RegionsUnderOneAnotherComeToRest) {
  uint64_t laid = 0;
  std::mt19937 random(5);
  const auto any = [&](int from, int to) { return from + static_cast<int>(random() % static_cast<unsigned>(to - from + 1)); };
  for (int k = 0; k < 60 && !testing::Test::HasFailure(); k++) {
    std::string areas, flows, regions, open, boxes;
    // The second region of a chain begins where the first ends, a line's height on, so that only areas at such places leave its lines where a box has them.
    const bool chains = k % 2;
    for (int top = any(0, 10); top < 200; top += any(10, 40)) {
      top = chains ? top / 10 * 10 : top;
      areas += "<b class=x style='left:" + std::to_string(any(0, 5) * 10) + "px;top:" + std::to_string(top) + "px;width:" + std::to_string(any(2, 7) * 10) + "px;height:10px'></b>";
    }
    for (int n = any(3, 8), i = 0; i < n; i++) {
      const std::string text = Boxes(any(5, 25)), name = "r" + std::to_string(i);
      flows += "<div style='flow-into:" + name + "'>" + text + "</div>";
      // The first of a chain has an end.
      regions += (chains && i % 2 ? "<div style='height:10px;flow-from:" + name + "'></div>" : "") + "<div style='flow-from:" + name + "'></div>";
      open += "<div style='flow-from:" + name + "'></div>";
      boxes += "<div class=f>" + (i % 2 ? "<div style='break-inside:avoid'>" + text + "</div>" : text) + "</div>";
    }
    const std::string sheet = ".f{display:flow-root}";
    const Laid box = Lay("<div class=s>" + areas + boxes + "</div>", "", sheet);
    const Laid region = Lay(flows + "<div class=s>" + areas + regions + "</div>", "", sheet);
    const Laid inner = Lay(flows + "<div style='flow-into:all'>" + open + "</div><div class=s>" + areas + "<div style='flow-from:all'></div></div>", "", sheet);
    EXPECT_EQ(region.at, box.at) << k << areas << regions;
    EXPECT_EQ(region.refused, std::vector<std::string>{}) << k;
    laid += chains ? region.layouts : 0;
    EXPECT_EQ(inner.at, box.at) << k << areas << regions;
    EXPECT_EQ(inner.refused, std::vector<std::string>{}) << k;
    // In a box of the flow that is never divided nothing divides them either.
    const Laid whole = Lay(flows + "<div style='flow-into:all'><div style='overflow:hidden'>" + regions + "</div></div><div class=s>" + areas + "<div style='flow-from:all'></div></div>", "", sheet);
    EXPECT_EQ(whole.at, box.at) << k << areas << regions;
    EXPECT_EQ(whole.refused, std::vector<std::string>{}) << k;
  }
  // What was laid out for another place is not kept, which would cost another round (11936 with it, 9943 without).
  EXPECT_LT(laid, 10800u);
}

// A line that an area parts is one line to a break: as high as it is once, and with one place in the count.
TEST(WrapFlow, ALineInTwoPartsIsOneToABreak) {
  const auto lay = [](int boxes, int high, const std::string & more = "") {
    const Laid l = Lay("<div id=q>" + Boxes(boxes) + "</div><div class=s><b class=x style='left:10px;top:0;width:10px;height:20px'></b><div id=r></div></div><div id=t></div>", "",
        "#q{flow-into:n;orphans:1;widows:1} #r{flow-from:n;height:" + std::to_string(high) + "px} #t{flow-from:n}" + more);
    EXPECT_EQ(l.refused, std::vector<std::string>{});
    return l.at;
  };
  const P parted = {0, 20, 30, 40, 50, 60, 70, 80, 90};
  EXPECT_EQ(lay(2, 10), (L{{0, {0, 20}}}));
  EXPECT_EQ(lay(9, 10), (L{{0, parted}}));
  EXPECT_EQ(lay(12, 10), (L{{0, parted}, {10, Row(0, 3)}}));
  EXPECT_EQ(lay(12, 20), (L{{0, parted}, {10, {0, 20, 30}}}));
  EXPECT_EQ(lay(33, 30), (L{{0, parted}, {10, parted}, {20, kFull}, {30, Row(0, 5)}}));
  // One whose first part has no room for anything, which is no line then.
  EXPECT_EQ(lay(12, 20, "#q{} .x{margin-left:-5px;width:35px!important}"), (L{{0, Row(40, 6)}, {10, Row(40, 6)}}));
  EXPECT_EQ(Lay("<div id=q>" + Boxes(12) + "</div><div class=s><b class=x style='left:0;top:0;width:100px;height:10px'></b>"
                "<b class=x style='left:5px;top:10px;width:35px;height:10px'></b><div id=r></div></div><div id=t></div>", "",
                "#q{flow-into:n;orphans:1;widows:1} #r{flow-from:n;height:20px} #t{flow-from:n}").at, (L{{10, Row(40, 6)}, {20, Row(0, 6)}}));
  // The same after white space, which is all there is in the first part.
  EXPECT_EQ(Lay("<div id=q><br> " + Boxes(12) + "</div><div class=s><b class=x style='left:0;top:10px;width:100px;height:10px'></b>"
                "<b class=x style='left:5px;top:20px;width:35px;height:10px'></b><div id=r></div></div><div id=t></div>", "",
                "#q{flow-into:n;orphans:1;widows:1} #r{flow-from:n;height:30px} #t{flow-from:n}").at, (L{{20, Row(40, 6)}, {30, Row(0, 6)}}));
  // And in a paragraph that begins with an initial letter, two lines high and 22.5px at the most.
  EXPECT_EQ(Lay("<div class=s><b class=x style='left:0;top:30px;width:100px;height:10px'></b><b class=x style='left:5px;top:40px;width:35px;height:10px'></b>"
                "<div id=q>XX<br>X<br>X<br> " + Boxes(12) + "</div></div>", "", "#q::first-letter{initial-letter:2}").at, (L{{40, Row(40, 6)}, {50, Row(0, 6)}}));
  // Its first line is laid out in a style of its own.
  EXPECT_EQ(lay(12, 10, "#q::first-line{color:red}"), (L{{0, parted}, {10, Row(0, 3)}}));
  EXPECT_EQ(lay(33, 20, "#q::first-line{color:red}"), (L{{0, parted}, {10, parted}, {20, Row(0, 15)}})) << "the other region is not in the box of the areas";
  EXPECT_EQ(lay(33, 30, "#q::first-line{color:red}"), (L{{0, parted}, {10, parted}, {20, kFull}, {30, Row(0, 5)}}));
}

// A float that a region divides is where the areas leave room for what is there of it, in a paragraph and between blocks.
TEST(WrapFlow, FloatsAreDivided) {
  const auto lay = [](const std::string & flow, const std::string & areas, int high) {
    const Laid l = Lay("<div id=q>" + flow + "</div><div class=s>" + areas + "<div id=r></div></div><div id=t></div>", "",
        "#q{flow-into:n;orphans:1;widows:1} #q i{float:left} #r{flow-from:n;height:" + std::to_string(high) + "px} #t{flow-from:n}");
    EXPECT_EQ(l.refused, std::vector<std::string>{});
    return l;
  };
  const std::string block = "<div style='height:0'></div>";
  // Under the first line there is room for 15 only from 25 on, which is in the next region. Nothing of it would have room at 10.
  const std::string two = "<b class=x style='left:45px;top:5px;width:50px;height:20px'></b><b class=x style='left:5px;top:10px;width:30px;height:25px'></b>";
  EXPECT_EQ(lay("<br><i style='width:15px;height:10px'></i>", two, 20).at, (L{{20, {0}}}));
  EXPECT_EQ(lay("<div style='height:10px'></div><i style='width:15px;height:10px'></i>" + block, two, 20).at, (L{{20, {0}}}));
  // An area past the end of the region is not in the way of what is in it.
  for (const std::string & before : {std::string(), block}) {
    const Laid l = lay(before + "<i style='width:15px;height:40px'></i>" + (before.empty() ? "X" : before), "<b class=x style='left:0;top:20px;width:50px;height:20px'></b>", 20);
    EXPECT_EQ(l.at, (L{{0, {0}}, {20, {0}}})) << before;
    ASSERT_EQ(l.boxes.size(), 2u);
    EXPECT_EQ(l.boxes[0].h, 20);
    EXPECT_EQ(l.boxes[1].h, 20);
    // One in it is: from 20 on there are 10 of it here.
    const Laid under = lay(before + "<i style='width:80px;height:40px'></i>" + (before.empty() ? "X" : before), "<b class=x style='left:0;top:10px;width:30px;height:10px'></b>", 30);
    EXPECT_EQ(under.at, (L{{20, {0}}, {30, {0}}})) << before;
    ASSERT_EQ(under.boxes.size(), 2u);
    EXPECT_EQ(under.boxes[0].h, 10);
    EXPECT_EQ(under.boxes[1].h, 30);
  }
  // Any page comes to an end, and no part of a float is in an area.
  std::mt19937 random(3);
  const auto any = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
  for (int k = 0; k < 3000 && !testing::Test::HasFailure(); k++) {
    const char * const bits[] = {"X", " ", "<br>", "XX ", "<div style='height:5px'></div>"};
    std::string flow, areas;
    std::vector<Place> of;
    for (int n = 1 + any(8); n > 0; n--) {
      flow += any(5) < 2 ? "<i style='float:" + std::string(any(2) ? "left" : "right") + ";width:" + std::to_string(5 + 5 * any(8)) + "px;height:" + std::to_string(5 * any(10)) + "px'></i>"
                         : std::string(bits[any(k % 2 ? 4 : 5)]);
    }
    for (int n = 1 + any(2); n > 0; n--) {
      const Place p{5.0 * any(12), 5.0 * any(8), 5.0 + 5 * any(10), 5.0 + 5 * any(5), nullptr};
      of.push_back(p);
      areas += "<b class=x style='left:" + std::to_string(p.x) + "px;top:" + std::to_string(p.y) + "px;width:" + std::to_string(p.w) + "px;height:" + std::to_string(p.h) + "px'></b>";
    }
    const int high = 10 + 10 * any(4);
    const Laid l = lay(flow, areas, high);
    for (const Place & b : l.boxes) {
      for (const Place & p : of) {
        EXPECT_FALSE(b.y < high && b.h > 0 && b.x < p.x + p.w && p.x < b.x + b.w && b.y < p.y + p.h && p.y < b.y + b.h) << k << " " << b.x << "," << b.y << "\n" << flow << "\n" << areas << high;
      }
    }
  }
}

TEST(WrapFlow, ARegionThatNoPlaceSettlesIsRefused) {
  const auto lay = [](int boxes) {
    return Lay("<div style='flow-into:n'>" + Boxes(boxes) + "</div><div class=s><b class=x style='left:0;bottom:10px;width:50px;height:10px'></b>"
               "<div style='flow-from:n;height:20px'></div><div style='flow-from:n;margin-left:50px'></div></div>");
  };
  EXPECT_EQ(lay(25).refused, std::vector<std::string>{"a box whose place in a wrapping context does not settle (7.Z9)"});
  // The same where they are in the flow of another region, in a box that is never divided.
  EXPECT_EQ(Lay("<div style='flow-into:n'>" + Boxes(25) + "</div><div style='flow-into:m'><div style='overflow:hidden'><div style='flow-from:n;height:20px'></div>"
                "<div style='flow-from:n;margin-left:50px'></div></div></div><div class=s><b class=x style='left:0;bottom:10px;width:50px;height:10px'></b>"
                "<div style='flow-from:m'></div></div>").refused, std::vector<std::string>{"a box whose place in a wrapping context does not settle (7.Z9)"});
  // With 20 there is one line for the other, and the area is beside the first.
  const Laid l = lay(20);
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, Row(50, 5)}, {20, Row(50, 5)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

// What the last region cuts off is laid out for a positioned box whose containing block goes on there. The region beside an area stays as it is without.
TEST(WrapFlow, ARegionShowsNothingOfWhatItCutsOff) {
  const auto lay = [](const std::string & positioned, const std::string & area) {
    return Lay("<div style='flow-into:n'><div style='position:relative'>" + positioned + Boxes(50) + "</div></div><div class=s><b class=x style='width:50px;height:10px;" + area + "'></b>"
               "<div id=r style='flow-from:n;height:20px;region-fragment:break'></div></div>");
  };
  const std::string z = "<u id=z style='position:absolute;left:0;width:5px;height:5px;bottom:";
  EXPECT_EQ(lay("", "left:0;top:10px").at, (L{{0, kFull}, {10, Row(50, 5)}}));
  for (const std::string & area : {std::string("left:0;top:0"), std::string("left:0;top:10px"), std::string("left:0;bottom:0"), std::string("left:50px;bottom:10px")}) {
    const Laid plain = lay("", area), with = lay(z + "0'></u>", area);
    EXPECT_EQ(with.at, plain.at) << area;
    EXPECT_TRUE(with.id.at("r") == plain.id.at("r")) << area;
    EXPECT_EQ(with.id.count("z"), 0u) << area;
    EXPECT_EQ(with.refused, std::vector<std::string>{}) << area;
  }
}

TEST(WrapFlow, WhatIsNotBuiltIsRefused) {
  // Where a region that columns divide ends was found with nothing round it.
  const std::string region = "<p style='flow-into:n'>" + Boxes(30) + "</p><div class=s><b class=x style='left:0;top:0;width:20px;height:10px%'></b>"
                             "<div style='columns:2;column-gap:0'><div style='flow-from:n;height:20px'></div></div></div><div style='flow-from:n'></div>";
  EXPECT_EQ(Lay(std::string(region).replace(region.find('%'), 1, "")).refused, std::vector<std::string>{"a region with an end in a fragmentainer, in a wrapping context (7.Z9)"});
  EXPECT_EQ(Lay(std::string(region).replace(region.find('%'), 1, ";wrap-flow:auto")).refused, std::vector<std::string>{});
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

// On pages made at random: no box of text stands on an exclusion that it is to wrap around, but in a box that no place settles.
TEST(WrapFlow, NothingStandsOnWhatItWrapsAround) {
  std::mt19937 rng(7);
  int looked = 0, standing = 0, refused = 0;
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
      EXPECT_EQ(l.refused, std::vector<std::string>{"a box whose place in a wrapping context does not settle (7.Z9)"}) << body;
      continue;
    }
    bool stands = false;
    for (int k = 0; k < n; k++) {
      const Place & x = l.id.at("x" + std::to_string(k));
      for (const Place & i : l.boxes) {
        looked++;
        stands = stands || (i.x < x.x + x.w && x.x < i.x + i.w && i.y < x.y + x.h && x.y < i.y + i.h);
      }
    }
    // Only a box at the end of something, or in the middle of it, may have no place that settles.
    if (stands) {
      standing++;
      EXPECT_NE(body.find("bottom:0"), std::string::npos) << "round " << round << " " << body;
    }
  }
  EXPECT_GT(looked, 20000);
  EXPECT_LT(standing, 40);
  EXPECT_LT(refused, 10);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// In columns and pages the places of exclusions are those of their containing block laid out unbroken, its fragments put end to end, and
// what is in each fragment goes round the part that is there.
namespace {
const std::string kColumns = "columns:2;column-gap:0;column-fill:auto;width:200px;height:40px;orphans:1;widows:1";
std::string InColumns(const std::string & inner) {
  return "<div style='" + kColumns + "'>" + inner + "</div>";
}
// Lines of two columns of 100px: those of the first and, beside them, those of the second.
P Both(const P & first, P second) {
  for (double & x : second) x += 100;
  return Join(first, second);
}
const P kRound = Join(Row(0, 2), Row(60, 4)); // beside an area from 20px to 60px
} // namespace

TEST(WrapFlow, ColumnsBreakWhatHasExclusions) {
  // 30px down and 20px high: the fourth line of the first column and the first of the second.
  const std::string x = "<b class=x style='left:20px;top:30px;width:40px;height:20px'></b>";
  Laid l = Lay(InColumns("<div class=s>" + x + Boxes(48) + "</div>"));
  EXPECT_EQ(l.at, (L{{0, Both(kFull, kRound)}, {10, Both(kFull, Row(0, 6))}, {20, kFull}, {30, kRound}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One that is all in the second column.
  l = Lay(InColumns("<div class=s><b class=x style='left:20px;top:50px;width:40px;height:10px'></b>" + Boxes(56) + "</div>"));
  EXPECT_EQ(l.at, (L{{0, Both(kFull, kFull)}, {10, Both(kFull, kRound)}, {20, kFull}, {30, kFull}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // And in a box that breaks nowhere.
  l = Lay(InColumns("<div class=s><b class=x style='left:20px;top:10px;width:40px;height:10px'></b>" + Boxes(16) + "</div>"));
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, kRound}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, AnExclusionInTheFlowIsInTheColumnItStartsIn) {
  const std::string b = "<b id=b style='display:block;wrap-flow:both;width:40px;height:10px;margin-left:20px'></b>";
  Laid l = Lay(InColumns("<div class=s>" + b + Boxes(40) + "</div>"));
  EXPECT_EQ(l.at, (L{{0, Both(kRound, Row(0, 4))}, {10, kFull}, {20, kFull}, {30, kFull}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // 50px down: the second line of the second column.
  l = Lay(InColumns("<div class=s><div style='height:50px'></div>" + b + Boxes(20) + "</div>"));
  EXPECT_EQ(l.at, (L{{10, P{100, 110, 160, 170, 180, 190}}, {20, Row(100, 10)}, {30, Row(100, 4)}}));
  EXPECT_EQ(l.id["b"], (Place{120, 10, 40, 10, l.id["b"].parent}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One that a break would divide is not built.
  l = Lay(InColumns("<div class=s><div style='height:30px'></div><b style='display:block;wrap-flow:both;width:40px;height:20px'></b>" + Boxes(4) + "</div>"));
  EXPECT_EQ(l.refused, std::vector<std::string>{"an in-flow exclusion that a break divides (7.Z9)"});
}

TEST(WrapFlow, AnExclusionThatItsBrokenContainingBlockMovesIsRefused) {
  // Its bottom is that of a box which the text, going round it, makes higher than it was without it.
  const Laid l = Lay(InColumns("<div class=s><b class=x style='left:0;bottom:0;width:40px;height:10px'></b>" + Boxes(50) + "</div>"));
  EXPECT_EQ(l.refused, std::vector<std::string>{"an exclusion that the size of a broken containing block moves (7.Z9)"});
}

TEST(WrapFlow, ATableInColumnsGoesRoundExclusions) {
  const std::string more = "table{border-spacing:0;width:100px}td{padding:0;vertical-align:top}.r{position:relative}";
  const std::string x = "<b class=x style='left:0;top:0;width:30px;height:10px'></b>";
  // One round the table, by its place in the unbroken containing block.
  Laid l = Lay(InColumns("<div class=s><b class=x style='left:0;top:50px;width:30px;height:10px'></b><table><tr><td>" + Boxes(70) + "</table></div>"), "", more);
  EXPECT_EQ(l.at, (L{{0, Both(kFull, kFull)}, {10, Both(kFull, Row(30, 7))}, {20, Both(kFull, kFull)}, {30, Both(kFull, Row(0, 3))}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One in a cell's box.
  l = Lay(InColumns("<table><tr><td>" + Boxes(40) + "<tr><td><div class=s>" + x + Boxes(12) + "</div></table>"), "", more);
  EXPECT_EQ(l.at, (L{{0, Both(kFull, Row(30, 7))}, {10, Both(kFull, Row(0, 5))}, {20, kFull}, {30, kFull}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, AnExclusionOfATableRowInColumnsIsRefused) {
  const std::string more = "table{border-spacing:0;width:100px}td{padding:0;vertical-align:top}.r{position:relative}thead{break-inside:avoid}";
  const std::string row = "<tr class=r><td><b class=x style='left:0;top:0;width:30px;height:10px'></b>" + Boxes(12);
  const std::vector<std::string> refused{"an exclusion of a table row where a break may divide it (7.Z9)"};
  EXPECT_EQ(Lay(InColumns("<table><tr><td>" + Boxes(40) + row + "</table>"), "", more).refused, refused);
  // A header that each piece of the table repeats.
  EXPECT_EQ(Lay(InColumns("<table><thead>" + row + "<tbody><tr><td>" + Boxes(30) + "<tr><td>" + Boxes(30) + "</table>"), "", more).refused, refused);
}

TEST(WrapFlow, APositionedBoxInColumnsGoesRoundThem) {
  const std::string x = "<div class=s><b class=x style='left:0;top:50px;width:30px;height:10px'></b>";
  const L want{{0, Both(kFull, kFull)}, {10, Both(kFull, Row(30, 7))}, {20, Both(kFull, kFull)}, {30, Both(kFull, Row(0, 3))}};
  Laid l = Lay(InColumns(x + "<div style='position:absolute;left:0;top:0;width:100px'>" + Boxes(70) + "</div></div>"));
  EXPECT_EQ(l.at, want);
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One that begins after what is in the flow, and one that is only moved by its position.
  l = Lay(InColumns(x + "<div style='height:70px'></div><div style='position:absolute;left:0;top:0;width:100px'>" + Boxes(70) + "</div></div>"));
  EXPECT_EQ(l.at, want);
  l = Lay(InColumns(x + "<div style='position:relative;left:0'>" + Boxes(70) + "</div></div>"));
  EXPECT_EQ(l.at, want);
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, ASpannerBesideExclusionsInColumnsIsRefused) {
  const Laid l = Lay(InColumns("<div class=s><b class=x style='left:0;top:50px;width:30px;height:10px'></b><div style='column-span:all'>" + Boxes(20) + "</div></div>"));
  EXPECT_EQ(l.refused, std::vector<std::string>{"a column spanner in a containing block that has exclusions (7.Z9)"});
}

TEST(WrapFlow, PagesGoRoundTheExclusionsOfTheInitialContainingBlock) {
  const std::string x = "<b class=x style='left:20px;top:30px;width:40px;height:20px'></b>";
  Laid l = Print(x + Boxes(48));
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, kFull}, {20, kFull}, {30, kRound}, {1000, kRound}, {1010, Row(0, 6)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
  // One that the first page knows nothing of.
  l = Print("<b class=x style='left:20px;top:50px;width:40px;height:10px'></b>" + Boxes(56));
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, kFull}, {20, kFull}, {30, kFull}, {1000, kFull}, {1010, kRound}}));
  // A fixed one is on every page.
  l = Print("<b style='position:fixed;wrap-flow:both;left:20px;top:10px;width:40px;height:10px'></b>" + Boxes(68));
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, kRound}, {20, kFull}, {30, kFull}, {1000, kFull}, {1010, kRound}, {1020, kFull}, {1030, Row(0, 6)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}

TEST(WrapFlow, PagesBreakAContainingBlockWithExclusions) {
  const Laid l = Print("<div class=s><b class=x style='left:20px;top:30px;width:40px;height:20px'></b>" + Boxes(48) + "</div>");
  EXPECT_EQ(l.at, (L{{0, kFull}, {10, kFull}, {20, kFull}, {30, kRound}, {1000, kRound}, {1010, Row(0, 6)}}));
  EXPECT_EQ(l.refused, std::vector<std::string>{});
}
