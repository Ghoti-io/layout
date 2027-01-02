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

// Grid lanes (CSS Grid 3; grid_lanes.c): the tracks of one axis, and the items stacked in the other. Every number is worked
// from the text; where the pinned browsers disagree it is what the one that follows the text does.

#include "../test_helpers.h"

#include <map>
#include <string>

namespace {

// Lays out `body` in the lenient form (so refusals are listed) and collects the border boxes by element.
struct LanesPage {
  Page p;
  Context cx;
  GLAY_LayoutResult * result = nullptr;
  GLAY_Result status = GLAY_OK;
  std::string field;
  std::map<const void *, Rect> rects;
  std::map<const void *, GLAY_Baselines> baselines;
  std::map<const void *, const GLAY_Fragment *> fragments;
  std::map<const void *, int> pieces;
  explicit LanesPage(const std::string & body, const std::string & sheet = "")
      : p(body, "body{margin:0;font:20px/1 Ahem} .g{display:grid-lanes;width:300px;grid-template-columns:repeat(3,100px)}" + sheet), cx(p, false) {
    GLAY_Environment env = viewport();
    GLAY_Error e{};
    status = glay_context_layout(cx.c, &env, &result, &e);
    field = e.field ? e.field : "";
    if (status == GLAY_OK) {
      collect(glay_layout_result_fragment(result), 0, 0);
    }
  }
  ~LanesPage() {
    glay_layout_result_unref(result);
  }
  // Horizontal boxes only.
  void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      GLAY_LogicalSize s = glay_fragment_size(k);
      Rect r{ox + glay_unit_to_raw(at.inline_offset), oy + glay_unit_to_raw(at.block_offset),
          glay_unit_to_raw(s.inline_size), glay_unit_to_raw(s.block_size)};
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) && !glay_box_anonymous(b)) {
        pieces[glay_box_node(b)]++;
      }
      if (b && glay_box_node(b) && !glay_box_anonymous(b) && !rects.count(glay_box_node(b))) {
        rects[glay_box_node(b)] = r;
        baselines[glay_box_node(b)] = glay_fragment_baselines(k);
        fragments[glay_box_node(b)] = k;
      }
      collect(k, r.x, r.y);
    }
  }
  Rect at(const char * id) {
    auto it = rects.find(p.el(id));
    return it == rects.end() ? Rect{-1, -1, -1, -1} : it->second;
  }
};

// Boxes of the given heights, ids a, b, c and on.
std::string items(std::initializer_list<int> heights) {
  std::string out;
  char id = 'a';
  for (int h : heights) {
    out += "<div id=" + std::string(1, id++) + " style='height:" + std::to_string(h) + "px'></div>";
  }
  return out;
}

struct Want {
  const char * id;
  int x, y, w, h;
};

void check(const std::string & style, const std::string & body, std::initializer_list<Want> wants) {
  LanesPage f("<div id=g class=g style='" + style + "'>" + body + "</div>");
  ASSERT_EQ(f.status, GLAY_OK) << style << body;
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  for (const Want & w : wants) {
    EXPECT_EQ(f.at((std::string("#") + w.id).c_str()), (Rect{px(w.x), px(w.y), px(w.w), px(w.h)})) << w.id << " of " << style << body;
  }
}

} // namespace

// Each item goes to the lane whose running position is least; the container is as tall as its longest lane.
TEST(GridLanes, ItemsGoToTheShortestLane) {
  check("", items({100, 40, 60, 30, 30, 30}),
      {{"a", 0, 0, 100, 100}, {"b", 100, 0, 100, 40}, {"c", 200, 0, 100, 60}, {"d", 100, 40, 100, 30},
          {"e", 200, 60, 100, 30}, {"f", 100, 70, 100, 30}, {"g", 0, 0, 300, 100}});
}

// Positions within `fit-tolerance` (normal: 1em) of the least tie; the first of them at or after the cursor is taken.
TEST(GridLanes, FitTolerance) {
  check("", items({50, 40, 45, 10, 10, 10}), {{"d", 0, 50, 100, 10}, {"e", 100, 40, 100, 10}, {"f", 200, 45, 100, 10}});
  check("fit-tolerance:0", items({50, 40, 45, 10, 10, 10}),
      {{"d", 100, 40, 100, 10}, {"e", 200, 45, 100, 10}, {"f", 0, 50, 100, 10}});
  check("fit-tolerance:infinite", items({150, 40, 45, 10, 10, 10}),
      {{"d", 0, 150, 100, 10}, {"e", 100, 40, 100, 10}, {"f", 200, 45, 100, 10}});
  check("fit-tolerance:50%", items({150, 40, 45, 10}), {{"d", 0, 150, 100, 10}});
}

// A definite item goes to its lane and leaves the cursor; a spanning one starts below the lowest of the lanes it takes.
TEST(GridLanes, DefiniteAndSpanningItems) {
  check("", "<div id=a style='height:10px;grid-column:2'></div><div id=b style='height:10px'></div>",
      {{"a", 100, 0, 100, 10}, {"b", 0, 0, 100, 10}});
  check("", items({100, 40, 60}) + "<div id=d style='height:30px;grid-column:span 2'></div>",
      {{"d", 100, 60, 200, 30}, {"g", 0, 0, 300, 100}});
}

// `order` is taken before document order.
TEST(GridLanes, Order) {
  check("fit-tolerance:0", "<div id=a style='height:50px;order:2'></div><div id=b style='height:40px'></div>"
                           "<div id=c style='height:30px'></div><div id=d style='height:10px'></div>",
      {{"b", 0, 0, 100, 40}, {"c", 100, 0, 100, 30}, {"d", 200, 0, 100, 10}, {"a", 200, 10, 100, 50}});
}

// Dense packing fills a space a spanning item left, where its lanes are as large as the ones the item would have had.
TEST(GridLanes, DensePacking) {
  check("fit-tolerance:0;grid-lanes-pack:dense", items({60}) + "<div id=b style='height:30px;grid-column:span 3'></div>"
                                              "<div id=c style='height:20px'></div><div id=d style='height:20px'></div>",
      {{"c", 100, 0, 100, 20}, {"d", 200, 0, 100, 20}, {"g", 0, 0, 300, 90}});
  // Within the tolerance of the highest space, the start-most one: under `c`.
  check("grid-lanes-pack:dense", items({60}) + "<div id=b style='height:30px;grid-column:span 3'></div>"
                                              "<div id=c style='height:20px'></div><div id=d style='height:20px'></div>",
      {{"c", 100, 0, 100, 20}, {"d", 100, 20, 100, 20}});
  // An item with a definite place goes back too, in its own lanes: `d` under `c`, above where `b` ends lane 2.
  check("fit-tolerance:0;grid-lanes-pack:dense", items({60}) + "<div id=b style='height:30px;grid-column:span 3'></div>"
                                              "<div id=c style='height:20px'></div><div id=d style='height:20px;grid-column:2'></div>",
      {{"c", 100, 0, 100, 20}, {"d", 100, 20, 100, 20}, {"g", 0, 0, 300, 90}});
}

// `grid-auto-flow` says nothing to grid lanes (as both pinned browsers).
// The open end of a lane is no skipped space: the fifth box goes under the first, as fit-tolerance says, not under the third,
// which ends a little higher. A space that is skipped in one lane and open in the next is one.
TEST(GridLanes, DensePackingSkippedSpacesOnly) {
  check("width:400px;grid-template-columns:repeat(4,100px);grid-lanes-pack:dense;fit-tolerance:20px", items({110, 200, 100, 90, 70}),
      {{"d", 300, 0, 100, 90}, {"e", 0, 110, 100, 70}});
  check("fit-tolerance:0;grid-lanes-pack:dense",
      "<div id=a style='height:100px;grid-column:1'></div><div id=b style='height:20px;grid-column:2'></div>"
      "<div id=s style='height:20px;grid-column:1/3'></div><div id=c style='height:10px;grid-column:3'></div>"
      "<div id=w style='height:30px;grid-column:2/4'></div>",
      {{"w", 100, 20, 200, 30}});
}

// An item moves its lane on by its margin box and the gap, never back past where it was put.
TEST(GridLanes, NegativeMarginTakesBackTheGap) {
  const char * style = "fit-tolerance:0;width:170px;grid-template-columns:50px 50px;gap:10px";
  auto body = [](int margin) {
    return "<div id=a style='height:30px'></div><div id=b style='height:40px'></div><div id=c style='height:15px;margin-bottom:" +
        std::to_string(margin) + "px'></div><div id=d style='height:10px'></div><div id=e style='height:5px'></div>";
  };
  check(style, body(-5), {{"d", 60, 50, 50, 10}, {"e", 0, 60, 50, 5}});
  check(style, body(-25), {{"d", 0, 40, 50, 10}, {"e", 60, 50, 50, 5}});
  check(style, body(-100), {{"d", 0, 40, 50, 10}, {"e", 60, 50, 50, 5}});
}

// The width of row lanes is found with the items in their rows where their own widths follow them: two subgrids of lanes,
// each with a box before the next one down, around a grid whose box is as wide as its row is tall. It is placed in the
// second row, so all are 200px wide and not the first row's 100px.
TEST(GridLanes, WidthOfRowLanesFollowsTheRows) {
  const std::string open = "<div style='display:grid-lanes;fit-tolerance:0;grid-template-rows:subgrid;grid-row:1/-1'>";
  check("width:max-content;fit-tolerance:0;grid-template-columns:none;grid-template-rows:100px 200px",
      "<div style='grid-row:1;width:40px;height:8px'></div>" + open + "<div style='grid-row:1;width:20px;height:8px'></div>" +
          "<div id=s style='display:grid-lanes;fit-tolerance:0;grid-template-rows:subgrid'>"
          "<div style='display:grid;grid-template-rows:subgrid;grid-row:1/-1'><div style='aspect-ratio:1;grid-row:1;min-height:0'>"
          "</div></div></div></div>",
      {{"g", 0, 0, 240, 300}, {"s", 40, 100, 200, 200}});
}

// A skipped space as high as the place an item would take is taken where it is in a lane nearer the start.
TEST(GridLanes, DensePackingPrefersTheNearerOfTwoEqualPlaces) {
  check("fit-tolerance:0;grid-lanes-pack:dense;gap:10px;width:290px;grid-template-columns:repeat(3,1fr)",
      "<div style='height:110px'></div><div style='height:40px'></div><div style='height:40px'></div>"
      "<div style='height:40px;grid-column:1/span 2'></div><div id=a style='height:60px'></div><div id=b style='height:40px'></div>",
      {{"a", 100, 50, 90, 60}, {"b", 200, 50, 90, 40}});
}

// An item of less than nothing, gap and all, leaves a skipped space as it was.
TEST(GridLanes, DensePackingAroundAnItemOfNegativeSize) {
  check("fit-tolerance:0;grid-lanes-pack:dense;gap:10px;width:210px;grid-template-columns:repeat(2,100px)",
      "<div style='height:100px'></div><div style='height:20px;grid-column:span 2'></div>"
      "<div style='height:30px;margin-top:-45px;grid-column:2'></div><div id=d style='height:100px'></div>",
      {{"d", 110, 0, 100, 100}, {"g", 0, 0, 210, 130}});
}

TEST(GridLanes, AutoFlowDenseIsNotPack) {
  check("fit-tolerance:0;grid-auto-flow:dense", items({60}) + "<div id=b style='height:30px;grid-column:span 3'></div>"
                                              "<div id=c style='height:20px'></div><div id=d style='height:20px'></div>",
      {{"c", 0, 90, 100, 20}, {"d", 100, 90, 100, 20}, {"g", 0, 0, 300, 110}});
}

// `grid-lanes-direction` names the lanes, whatever the templates say.
TEST(GridLanes, DirectionNamesTheLanes) {
  const std::string three = "<div id=a style='width:50px;height:5px'></div><div id=b style='width:30px;height:5px'></div>"
                            "<div id=c style='width:20px;height:5px'></div>";
  check("fit-tolerance:0;grid-lanes-direction:row;grid-template-columns:repeat(3,100px);grid-template-rows:20px 20px", three,
      {{"a", 0, 0, 50, 5}, {"b", 0, 20, 30, 5}, {"c", 30, 20, 20, 5}, {"g", 0, 0, 300, 40}});
  check("grid-lanes-direction:column;grid-template-columns:none;grid-template-rows:20px 20px", items({30, 10}),
      {{"a", 0, 0, 300, 30}, {"b", 0, 30, 300, 10}, {"g", 0, 0, 300, 40}});
}

// With `track-reverse` an `auto` item looks for its lane from the end; lines and tracks are where they were, and in the
// grid axis `flex-start` names the end.
TEST(GridLanes, TrackReverse) {
  check("grid-lanes-direction:column track-reverse", items({100, 40, 60, 30}),
      {{"a", 200, 0, 100, 100}, {"b", 100, 0, 100, 40}, {"c", 0, 0, 100, 60}, {"d", 100, 40, 100, 30}});
  check("grid-lanes-direction:column track-reverse", "<div id=a style='height:10px;grid-column:1'></div>",
      {{"a", 0, 0, 100, 10}});
  const char * narrow = "grid-lanes-direction:column track-reverse;grid-template-columns:repeat(3,50px);justify-content:";
  check(std::string(narrow) + "flex-start", items({10}), {{"a", 250, 0, 50, 10}});
  check(std::string(narrow) + "flex-end", items({10}), {{"a", 100, 0, 50, 10}});
  check(std::string(narrow) + "start", items({10}), {{"a", 100, 0, 50, 10}});
}

// The two reversals together, in either order.
TEST(GridLanes, BothReversals) {
  for (const char * d : {"column fill-reverse track-reverse", "column track-reverse fill-reverse"}) {
    check(std::string("grid-lanes-direction:") + d, items({100, 40}), {{"a", 200, 0, 100, 100}, {"b", 100, 60, 100, 40}});
  }
}

// With `fill-reverse` the items stack from the end of the stacking axis, their margins as they were.
TEST(GridLanes, FillReverse) {
  const char * back = "grid-lanes-direction:column fill-reverse";
  check(back, items({100, 40, 60, 30}),
      {{"a", 0, 0, 100, 100}, {"b", 100, 60, 100, 40}, {"c", 200, 40, 100, 60}, {"d", 100, 30, 100, 30}, {"g", 0, 0, 300, 100}});
  check(std::string(back) + ";height:100px", "<div id=a style='height:30px;margin:5px 0 10px'></div>", {{"a", 0, 60, 100, 30}});
  // A margin box of less than nothing is turned as it is, its margins where they were (as Chromium).
  check(back, "<div id=a style='height:50px'></div><div id=b style='height:10px;margin-top:-25px;grid-column:1'></div>",
      {{"a", 0, 0, 100, 50}, {"b", 0, -10, 100, 10}});
  // The content box is filled from its end: `flow-start` is that end, `start` and `end` the block's own edges.
  const std::string tall = std::string(back) + ";height:100px;align-content:";
  check(tall + "start", items({30}), {{"a", 0, 0, 100, 30}});
  check(tall + "flex-start", items({30}), {{"a", 0, 70, 100, 30}});
  check(tall + "flex-end", items({30}), {{"a", 0, 0, 100, 30}});
  check(tall + "end", items({30}), {{"a", 0, 70, 100, 30}});
  check(tall + "center", items({30}), {{"a", 0, 35, 100, 30}});
  check(tall + "space-between", items({30}), {{"a", 0, 70, 100, 30}});
  // A range longer than the box overflows at its far side, also under `safe`, and at the near one only by name.
  const std::string low = std::string(back) + ";height:60px;align-content:";
  const std::string column = "<div id=a style='height:40px;grid-column:1'></div><div id=b style='height:40px;grid-column:1'></div>";
  check(low + "safe center", column, {{"a", 0, 20, 100, 40}, {"b", 0, -20, 100, 40}});
  check(low + "start", column, {{"a", 0, 40, 100, 40}, {"b", 0, 0, 100, 40}});
  // Self-alignment in the space before an item: up to the end of the range.
  const char * two = "<div id=a style='height:100px'></div><div id=b style='height:40px;align-self:%s'></div>";
  for (const auto & [align, y] : {std::pair<const char *, int>{"normal", 60}, {"flex-end", 0}, {"start", 0}, {"end", 60}, {"center", 30}}) {
    char body[200];
    std::snprintf(body, sizeof body, two, align);
    check(back, body, {{"b", 100, y, 100, 40}});
  }
  // Row lanes fill from the inline end.
  check("grid-lanes-direction:row fill-reverse;fit-tolerance:0;grid-template-rows:20px 20px",
      "<div id=a style='width:50px'></div><div id=b style='width:30px'></div><div id=c style='width:20px'></div>",
      {{"a", 250, 0, 50, 20}, {"b", 270, 20, 30, 20}, {"c", 250, 20, 20, 20}});
}

// The static position of an absolutely positioned child (as Chromium): at the filling end of the content box whatever its
// alignment, and at the far side of the grid axis where its alignment says nothing.
TEST(GridLanes, ReversedStaticPositions) {
  const char * child = "<div id=a style='position:absolute;width:5px;height:5px;%s'></div>";
  char body[200], centred[200];
  std::snprintf(body, sizeof body, child, "");
  std::snprintf(centred, sizeof centred, child, "align-self:center");
  check("height:100px;grid-lanes-direction:column fill-reverse", body, {{"a", 0, 95, 5, 5}});
  check("height:100px;grid-lanes-direction:column fill-reverse;position:relative;padding:4px 0 8px", centred, {{"a", 0, 99, 5, 5}});
  check("height:100px;grid-lanes-direction:column track-reverse", body, {{"a", 295, 0, 5, 5}});
  check("height:100px;grid-lanes-direction:row fill-reverse;grid-template-rows:20px", body, {{"a", 295, 0, 5, 5}});
  check("height:100px;grid-lanes-direction:row track-reverse;grid-template-rows:20px", body, {{"a", 0, 95, 5, 5}});
}

// Tracks that do not fit a `track-reverse` scroll container hang off the start of the grid axis, not its end, whatever
// their alignment (in a container that does not scroll they hang off the end as ever), and a reversed axis has its scroll origin at its end: what overflows is reached toward the start.
TEST(GridLanes, ReversedOverflow) {
  const struct {
    const char * style, * item;
    int x, y, inline_reach, block_reach, count;
  } cases[] = {
      {"column track-reverse;grid-template-columns:repeat(3,40px)", "height:10px", 60, 0, 20, 0, 3},
      {"column track-reverse;grid-template-columns:repeat(3,40px);justify-content:center", "height:10px", 50, 0, 30, 0, 3},
      {"column track-reverse;grid-template-columns:repeat(3,40px);justify-content:flex-start", "height:10px", 60, 0, 20, 0, 3},
      {"row track-reverse;grid-template-rows:repeat(3,40px)", "width:10px", 0, 60, 0, 20, 3},
      {"column fill-reverse;grid-template-columns:repeat(2,50px)", "height:130px", 0, -30, 0, 30, 1},
      {"row fill-reverse;grid-template-rows:repeat(2,50px)", "width:130px", -30, 0, 30, 0, 1},
  };
  for (const auto & c : cases) {
    std::string body = "<div id=a style='" + std::string(c.item) + "'></div>";
    for (int i = 1; i < c.count; i++) {
      body += "<div style='" + std::string(c.item) + "'></div>";
    }
    LanesPage f("<div id=g class=g style='width:100px;height:100px;overflow:hidden;grid-lanes-direction:" + std::string(c.style) +
        "'>" + body + "</div>");
    ASSERT_EQ(f.status, GLAY_OK) << c.style;
    EXPECT_EQ(f.at("#a").x, px(c.x)) << c.style;
    EXPECT_EQ(f.at("#a").y, px(c.y)) << c.style;
    const GLAY_FragmentScroll * scroll = glay_fragment_scroll(f.fragments[f.p.el("#g")]);
    ASSERT_NE(scroll, nullptr) << c.style;
    EXPECT_EQ(glay_unit_to_raw(scroll->inline_start_reach), px(c.inline_reach)) << c.style;
    EXPECT_EQ(glay_unit_to_raw(scroll->block_start_reach), px(c.block_reach)) << c.style;
  }
  check("grid-lanes-direction:column track-reverse;width:100px;grid-template-columns:repeat(3,40px)", items({10}),
      {{"a", 80, 0, 40, 10}});
}

// With no baseline among the items first (last) in their lanes, the container's is synthesized from the highest (lowest) of
// their alignment baselines, which is where their border boxes end, not where they begin. Where a negative margin has two
// items at one place in a lane, the later one is the last.
TEST(GridLanes, ContainerBaselinesOfEmptyItems) {
  const struct {
    const char * body;
    int first, last;
  } cases[] = {
      {"<div style='height:60px'></div><div style='height:20px'></div>", 20, 60},
      {"<div style='height:20px'></div><div style='height:30px'></div><div style='height:60px;grid-column:1'></div>"
       "<div style='height:10px;grid-column:2'></div>", 20, 80},
      {"<div style='height:50px;margin-bottom:-80px'></div><div style='height:10px'></div>"
       "<div style='height:20px;grid-column:1'></div>", 10, 20},
  };
  for (const auto & c : cases) {
    LanesPage f("<div id=g class=g style='grid-template-columns:100px 100px'>" + std::string(c.body) + "</div>");
    ASSERT_EQ(f.status, GLAY_OK) << c.body;
    const GLAY_Baselines b = f.baselines[f.p.el("#g")];
    EXPECT_EQ(glay_unit_to_raw(b.first), px(c.first)) << c.body;
    EXPECT_EQ(glay_unit_to_raw(b.last), px(c.last)) << c.body;
  }
}

// A fragment of column lanes takes its baselines from the items first and last in their lanes there: with `c` in the second
// column, the multicol's first baseline is its (10px) and its last is `a`'s in the first (20px).
TEST(GridLanes, BaselinesOfAFragment) {
  const std::string lanes = "<div style='columns:2;column-fill:auto;column-gap:0;width:100px;height:50px'>"
      "<div style='display:grid-lanes;grid-template-columns:20px 20px'><div style='height:20px;grid-column:1'></div>"
      "<div style='height:15px;grid-column:2'></div><div style='height:10px;grid-column:1;break-before:column'></div></div></div>";
  for (const auto & [align, y] : {std::pair<const char *, int>{"first baseline", 6}, {"last baseline", 16}}) {
    LanesPage f("<div style='display:flex;align-items:" + std::string(align) + "'>" + lanes +
        "<div id=m style='width:4px;height:4px'></div></div>");
    ASSERT_EQ(f.status, GLAY_OK) << align;
    EXPECT_EQ(f.at("#m").y, px(y)) << align;
  }
}

// A break that is avoided before an item goes back into an item before it that is in several lanes, where that has a point of its
// own: `b` breaks between its two children and both lanes go on, so `c` begins under what is left of it (web-platform-tests
// column-early-breaks-008).
TEST(GridLanes, AnAvoidedBreakGoesBackIntoAnItemOfSeveralLanes) {
  LanesPage f("<div style='columns:2;column-gap:0;column-fill:auto;width:80px;height:100px'>"
      "<div style='display:grid-lanes;grid-template-columns:20px 20px;width:40px'>"
      "<div style='grid-column:span 2;height:20px;break-inside:avoid'></div>"
      "<div id=b style='grid-column:span 2'><div style='height:20px'></div><div id=d style='height:20px'></div></div>"
      "<div id=c style='grid-column:2;height:60px;break-before:avoid;break-inside:avoid'></div></div></div>");
  ASSERT_EQ(f.status, GLAY_OK) << f.field;
  EXPECT_EQ(f.pieces[f.p.el("#b")], 2);
  EXPECT_EQ(f.at("#b"), (Rect{px(0), px(20), px(40), px(80)}));
  EXPECT_EQ(f.at("#d"), (Rect{px(40), px(0), px(40), px(20)}));
  EXPECT_EQ(f.at("#c"), (Rect{px(60), px(20), px(20), px(60)}));
}

// A row of lanes pushed whole to the next column grows there and not in the column before, where an item over both rows
// stays as long as it was.
TEST(GridLanes, ARowPushedOnDoesNotStretchWhatEndsBeforeIt) {
  const std::string two = "<div style='height:20px'></div><div style='height:20px;break-before:column'></div>";
  LanesPage f("<div style='columns:3;column-gap:0;column-fill:auto;width:300px;height:100px'>"
      "<div style='display:grid-lanes;grid-template-rows:40px auto;width:100px'><div style='width:20px;grid-row:1'></div>"
      "<div id=b style='width:20px;grid-row:1 / 3'></div><div id=c style='width:20px;grid-row:2;break-before:column'>" + two +
      "</div></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#b").h, px(80));
  EXPECT_EQ(f.pieces[f.p.el("#b")], 1);
}

// An item under a subgrid with no definite place, itself in a lanes subgrid, may go to any track, and takes what both
// edges of each subgrid above it do: 60px of its own and 2 * (1 + 3 + 10) of the three.
TEST(GridLanes, EdgesAboveASubgridWithNoDefinitePlace) {
  const std::string sub = "<div style='display:grid-lanes;grid-template-columns:subgrid;";
  check("grid-template-columns:auto auto auto;width:max-content",
      sub + "grid-column:1/-1;padding:0 10px'>" + sub + "padding:0 3px'><div style='display:grid;grid-template-columns:subgrid;"
      "grid-column:1/-1;padding:0 1px'><div style='width:60px;height:5px'></div></div></div></div>",
      {{"g", 0, 0, 264, 5}});
}

// The gap of the stacking axis is between an item and the one before it in its lane, that of the grid axis between lanes.
TEST(GridLanes, Gaps) {
  check("gap:7px 5px;grid-template-columns:repeat(3,50px)", items({30, 40, 50, 10, 10}),
      {{"b", 55, 0, 50, 40}, {"d", 0, 37, 50, 10}, {"e", 55, 47, 50, 10}, {"g", 0, 0, 300, 57}});
}

// Margins do not collapse, and an outer size below zero does not move a lane back.
TEST(GridLanes, Margins) {
  check("", "<div id=a style='height:30px;margin-bottom:-50px'></div><div id=b style='height:40px'></div>"
            "<div id=c style='height:50px'></div><div id=d style='height:10px'></div>",
      {{"a", 0, 0, 100, 30}, {"d", 0, 0, 100, 10}, {"g", 0, 0, 300, 50}});
}

// Every `auto` item sizes every lane (#track-sizing), a definite one its own alone.
TEST(GridLanes, TrackSizing) {
  check("grid-template-columns:auto auto;width:max-content", "<div id=a>aa</div><div id=b>bbbbb</div><div id=c>c</div>",
      {{"a", 0, 0, 100, 20}, {"b", 100, 0, 100, 20}, {"g", 0, 0, 200, 40}});
  check("grid-template-columns:auto auto;width:max-content",
      "<div id=a style='grid-column:1'>aaaaaa</div><div id=b>bb</div><div id=c>c</div>",
      {{"a", 0, 0, 120, 20}, {"g", 0, 0, 160, 40}});
  /* (the specification's example of a spanning item at every start) */
  check("grid-template-columns:auto auto 100px auto auto;width:max-content",
      "<div id=a style='width:220px;grid-column:span 2'></div>", {{"g", 0, 0, 560, 0}});
}

// Where the templates name rows alone, the lanes are rows and the items are as wide as their content.
TEST(GridLanes, RowLanes) {
  check("grid-template-columns:none;grid-template-rows:repeat(2,50px)",
      "<div id=a>aaa</div><div id=b>bb bb</div><div id=c>c</div>",
      {{"a", 0, 0, 60, 50}, {"b", 0, 50, 100, 50}, {"c", 60, 0, 20, 50}, {"g", 0, 0, 300, 100}});
  check("grid-template-columns:none;grid-template-rows:repeat(2,50px);width:min-content",
      "<div id=a>aa aaa</div><div id=b>b</div><div id=c>cc c</div>", {{"g", 0, 0, 60, 100}});
}

// `repeat(auto-fit)` collapses the empty lanes, counted by the sum of the spans of the `auto` items.
TEST(GridLanes, AutoFit) {
  check("grid-template-columns:repeat(auto-fit,70px)", "<div id=a style='grid-column:3'>a</div><div id=b>b</div>",
      {{"a", 70, 0, 70, 20}, {"b", 0, 0, 70, 20}});
}

// The stacking range as a whole is aligned by the content-distribution property of its axis.
TEST(GridLanes, ContentAlignment) {
  check("height:200px;align-content:center", items({30, 80, 20}), {{"a", 0, 60, 100, 30}, {"b", 100, 60, 100, 80}});
  check("height:50px;align-content:end", items({30, 80, 20}), {{"a", 0, -30, 100, 30}});
  check("height:200px;align-content:space-between", items({30, 80, 20}), {{"a", 0, 0, 100, 30}});
}

// A repetition of tracks with no definite size is counted by their size with every item placed everywhere.
TEST(GridLanes, IntrinsicAutoRepeat) {
  // The widest item is 80px: three columns of it go into 300px, stretched to fill it.
  check("grid-template-columns:repeat(auto-fill,auto)", "<div id=a>aaaa</div><div id=b>aa</div><div id=c>a</div>",
      {{"a", 0, 0, 100, 20}, {"b", 100, 0, 100, 20}, {"c", 200, 0, 100, 20}});
  // Rows of 30px in 90px.
  check("grid-template-columns:none;grid-template-rows:repeat(auto-fill,auto);height:90px",
      "<div id=a style='height:30px'>a</div><div id=b style='height:10px'>bb</div>", {{"a", 0, 0, 20, 30}, {"b", 0, 30, 40, 10}});
  // A definite place counts as no place while the size is found, and is taken after.
  check("grid-template-columns:repeat(auto-fill,auto)", "<div id=a style='grid-column:3'>a</div><div id=b>aaaa</div>",
      {{"a", 200, 0, 100, 20}, {"b", 0, 0, 100, 20}});
  // Measured, as an inline box is: by both entry points.
  for (const char * axis : {"grid-template-columns:repeat(auto-fill,auto);max-width:250px",
           "grid-template-columns:none;grid-template-rows:repeat(auto-fill,auto);height:90px;width:min-content"}) {
    LanesPage f("<div class=g style='display:inline-grid-lanes;" + std::string(axis) + "'><div>aaaa</div></div>");
    EXPECT_EQ(f.status, GLAY_OK) << axis;
  }
}

// A percentage of the grid axis is of the size the container takes: here the minimum, or the size through a ratio.
TEST(GridLanes, FitTolerancePercentageOfTheUsedSize) {
  const std::string rows = "grid-template-columns:none;grid-template-rows:50px 50px;fit-tolerance:10%;";
  const std::string body = "<div id=a style='width:50px'></div><div id=b style='width:26px'></div><div id=c style='width:10px'></div>";
  // The lanes reach 50 and 26: of 100px a tenth is below the difference, of 300 and 400px above it.
  check(rows, body, {{"c", 26, 50, 10, 50}});
  check(rows + "min-height:300px", body, {{"c", 50, 0, 10, 50}});
  check(rows + "width:200px;aspect-ratio:1/2", body, {{"c", 50, 0, 10, 50}});
  check(rows + "min-height:300px;max-height:100px", body, {{"c", 50, 0, 10, 50}});
  check(rows + "max-height:80px;height:300px", body, {{"c", 26, 50, 10, 50}});
  // The width found for the content is found with the same tolerance: of 100px of rows the third item goes under the second.
  check(rows + "width:max-content", body, {{"g", 0, 0, 50, 100}});
  check(rows + "width:max-content;min-height:300px", body, {{"g", 0, 0, 60, 300}});
  check(rows + "width:max-content", "<div style='width:30px'></div><div style='width:26px'></div><div style='width:10px'></div>",
      {{"g", 0, 0, 40, 100}});
}

// Self-alignment in the stacking axis has the gap after an item: to the next one of its lanes, or the end of the stacking
// range - which the last items make, not the container.
TEST(GridLanes, StackingSelfAlignment) {
  // Lanes a, b, c reach 70, 40 and 120; d follows b to 100, e spans lanes one and two and starts at 100 - a and d have gaps.
  const std::string body = items({70, 40, 120, 60}) + "<div id=e style='height:10px;grid-column:span 2'></div>";
  check("align-items:end", body, {{"a", 0, 30, 100, 70}, {"b", 100, 0, 100, 40}, {"d", 100, 40, 100, 60}, {"c", 200, 0, 100, 120}, {"e", 0, 110, 200, 10}});
  check("align-items:center", body, {{"a", 0, 15, 100, 70}, {"d", 100, 40, 100, 60}});
  check("", body, {{"a", 0, 0, 100, 70}});
  // An automatic size is stretched over the gap by `stretch`, not by `normal`.
  const std::string automatic = items({70, 40}) + "<div id=c><div id=d style='height:100%'></div></div>";
  check("align-items:stretch", automatic, {{"a", 0, 0, 100, 70}, {"b", 100, 0, 100, 40}, {"c", 200, 0, 100, 70}});
  check("", "<div id=a></div><div id=b style='height:50px'></div>", {{"a", 0, 0, 100, 0}});
  check("align-items:stretch", "<div id=a></div><div id=b style='height:50px'></div>", {{"a", 0, 0, 100, 50}, {"b", 100, 0, 100, 50}});
}

TEST(GridLanes, RowLanesSelfAlignment) {
  const std::string lanes = "grid-template-columns:none;grid-template-rows:50px 50px;";
  const std::string body = "<div id=a>aaaa</div><div id=b>b</div>"; // the range ends where a does, at 80
  check(lanes + "justify-items:end", body, {{"a", 0, 0, 80, 50}, {"b", 60, 50, 20, 50}});
  check(lanes + "justify-items:stretch", body, {{"a", 0, 0, 80, 50}, {"b", 0, 50, 80, 50}});
}

// The items of a subgrid share the baselines of the columns with the container's own, as in a grid with a row for each of
// the two (web-platform-tests column-grid-lanes-item-baseline-subgrid-001 and -002), the columns sized for what they add.
TEST(GridLanes, BaselinesOfASubgridAlongColumnLanes) {
  const char * const cases[] = {"baseline", "last baseline"};
  for (const char * align : cases) {
    for (const char * columns : {"auto", "auto auto"}) {
      std::map<std::string, Rect> want;
      for (const char * display : {"grid", "grid-lanes"}) {
        const std::string v = "writing-mode:vertical-rl;text-decoration:underline;";
        LanesPage f("<div id=g style='display:" + std::string(display) + ";grid-template-columns:" + columns +
            ";font:16px/1 Ahem;width:max-content;justify-content:start;align-content:start;justify-items:" + align + "'>"
            "<div id=a style='grid-column:1;font-size:40px;" + v + "'>X</div>"
            "<div id=s style='grid-column:1;display:grid;grid-template-rows:none;grid-template-columns:subgrid;margin-left:10px;"
            "border-left:4px solid;padding-left:6px;justify-items:" + align + "'>"
            "<div id=b style='font-size:20px;" + v + "'>X</div><div id=c style='font-size:28px;" + v + "'>X</div></div></div>");
        ASSERT_EQ(f.status, GLAY_OK) << f.field;
        EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
        for (const char * id : {"#a", "#s", "#b", "#c", "#g"}) {
          if (std::string(display) == "grid") {
            want[id] = f.at(id);
          }
          else {
            EXPECT_EQ(f.at(id), want[id]) << id << " " << align << " " << columns;
          }
        }
      }
    }
  }
}

TEST(GridLanes, GridAxisBaselines) {
  check("grid-template-columns:none;grid-template-rows:50px 50px",
      "<div id=a style='grid-row:1;align-self:baseline;font-size:40px'>a</div><div id=b style='grid-row:1;align-self:baseline'>b</div>",
      {{"a", 0, 0, 40, 40}, {"b", 40, 16, 20, 20}});
}

// An item with no definite row has its width from the row it is given: the subgrid goes to the second, 100px, and the
// square in it makes it 100px wide, not the 50px of the first.
TEST(GridLanes, RowLanesWidthFollowsTheRow) {
  check("grid-template-columns:none;grid-template-rows:50px 100px",
      "<div style='grid-row:1;width:40px;height:10px'></div>"
      "<div id=s style='display:grid;grid-template-rows:subgrid'><div id=a style='aspect-ratio:1;height:100%'></div></div>",
      {{"s", 0, 50, 100, 100}, {"a", 0, 50, 100, 100}});
}

// An item in another writing mode takes its place in the lanes like any other. (A box's size is read in its own flow: for
// a vertical item its height and then its width.)
TEST(GridLanes, OrthogonalItems) {
  // Two 20px lines of vertical text are 40px wide; in a column lane the item is its content's 80px long.
  check("", "<div id=a style='writing-mode:vertical-rl'>aaaa<br>bb</div><div id=b style='height:10px'></div>",
      {{"a", 0, 0, 80, 100}, {"b", 100, 0, 100, 10}, {"g", 0, 0, 300, 80}});
  // Along row lanes its width is what stacks.
  check("grid-template-columns:none;grid-template-rows:100px 100px;fit-tolerance:0",
      "<div id=a style='writing-mode:vertical-rl'>aaaa<br>bb</div><div id=b style='writing-mode:vertical-rl'>a</div>"
      "<div id=c style='writing-mode:vertical-rl'>a</div>",
      {{"a", 0, 0, 100, 40}, {"b", 0, 100, 100, 20}, {"c", 20, 100, 100, 20}});
}

// The stacking axis gives an item no height while its column is measured: a vertical line is not wrapped into a narrower
// column of none, and a percentage height stays indefinite.
TEST(GridLanes, NothingDefiniteAlongTheStackingAxis) {
  // The second column takes its one line of 20px, and not the four lines of its words.
  check("grid-template-columns:auto auto;width:max-content",
      "<div id=a style='grid-column:1;width:100px;height:10px'></div>"
      "<div id=b style='grid-column:2;writing-mode:vertical-rl'>a a a a</div>",
      {{"g", 0, 0, 120, 140}});
  check("grid-template-columns:auto;width:max-content",
      "<div id=a style='height:50%'><div style='width:100px;height:10px'></div></div>", {{"a", 0, 0, 100, 10}});
}

// The row an item shares a baseline in is as tall as the shifted items reach.
TEST(GridLanes, BaselineShimsSizeTheRows) {
  const std::string body = "<div id=a style='grid-row:1;width:40px;height:60px'>x</div>"
                           "<div id=b style='grid-row:1;width:40px;height:30px;font-size:40px'>x</div>";
  // Ahem's baselines are 16px and 32px down: the first item moves 16px, and the row is 76px.
  check("grid-template-columns:none;grid-template-rows:minmax(auto,0px);align-items:baseline", body,
      {{"a", 0, 16, 40, 60}, {"b", 40, 0, 40, 30}, {"g", 0, 0, 300, 76}});
}

// An item with no definite row could be in any, so each row is sized with it aligned to what that row shares, not to what
// the first does (css-grid-3, #track-sizing; Chromium, whose figures these are; web-platform-tests
// grid-lanes-baseline-alignment-affects-intrinsic-size-009). #a shares #b's baseline in the first row, 16px down; the
// second row, where it stands alone, is its own 20px. Of the other, the last row is the 35px that #e leaves it.
TEST(GridLanes, AnAutoItemSharesEachRowsBaseline) {
  check("grid-template-columns:none;grid-template-rows:auto auto;align-items:baseline;fit-tolerance:0",
      "<div id=a style='width:40px'>x</div><div id=b style='grid-row:1;width:40px;font-size:40px'>x</div>",
      {{"a", 0, 16, 40, 20}, {"b", 40, 0, 40, 40}, {"g", 0, 0, 300, 60}});
  check("grid-template-columns:none;grid-template-rows:auto 30px auto;align-items:baseline;fit-tolerance:0",
      "<div id=a style='width:60px'>x</div><div id=b style='width:60px'>x</div><div id=c style='width:60px;font-size:30px'>x</div>"
      "<div id=d style='width:60px;font-size:40px;padding-top:25px;grid-row:span 2'>x</div>"
      "<div id=e style='width:60px;padding-bottom:5px;grid-row:3'>x</div>",
      {{"a", 0, 41, 60, 20}, {"d", 60, 0, 60, 65}, {"g", 0, 0, 300, 128}});
}

// The first baseline is the highest of the items placed first in their lanes, the last the lowest of those placed last.
TEST(GridLanes, ContainerBaselines) {
  LanesPage f("<div class=g id=g><div style='padding-top:30px'>a</div><div style='padding-top:5px'>b</div>"
              "<div style='height:90px'></div><div style='padding-top:40px'>d</div></div>");
  GLAY_Baselines b = f.baselines[f.p.el("#g")];
  ASSERT_TRUE(b.has_first && b.has_last);
  // Ahem's baseline is 16px into a 20px line: the second item's is highest among the first three.
  EXPECT_EQ(glay_unit_to_raw(b.first), (5 + 16) * 64);
  // Last in their lanes: the first (46), the fourth (25 + 40 + 16) and the third, which has no baseline.
  EXPECT_EQ(glay_unit_to_raw(b.last), (25 + 40 + 16) * 64);
}

// What a later slice builds is refused by name.
// A grid lanes container that subgrids a grid's columns lays its items in them, and they size them.
TEST(GridLanes, SubgridOfAGrid) {
  const std::string open = "<div style='display:grid-lanes;grid-template-columns:subgrid;grid-column:1/-1'>";
  check("display:grid;grid-template-columns:50px 80px 100px",
      open + "<div id=a style='height:10px'></div><div id=b style='height:20px'></div><div id=c style='height:30px'></div></div>",
      {{"a", 0, 0, 50, 10}, {"b", 50, 0, 80, 20}, {"c", 130, 0, 100, 30}});
  // An item with no definite place sizes every column of the subgrid.
  check("display:grid;grid-template-columns:auto auto;width:max-content",
      open + "<div style='width:40px;height:10px'></div></div>", {{"g", 0, 0, 80, 10}});
  check("display:grid;grid-template-columns:auto auto;width:max-content",
      open + "<div style='width:40px;height:10px;grid-column:2'></div></div>", {{"g", 0, 0, 40, 10}});
}

// The width of row lanes counts what an orthogonal subgrid of them makes of its rows: placed in the second row, the box with a
// ratio is as wide as that row is high (200px, after 40px of the first item).
TEST(GridLanes, AnOrthogonalSubgridOfRowsIsMeasuredInThem) {
  check("grid-template-columns:none;grid-template-rows:100px 200px 300px;width:max-content;fit-tolerance:0",
      "<div style='grid-row:1;width:40px;height:8px'></div>"
      "<div style='display:grid-lanes;fit-tolerance:0;grid-row:1/-1;grid-template-rows:subgrid'>"
      "<div style='grid-row:1;width:20px;height:8px'></div>"
      "<div style='display:grid-lanes;fit-tolerance:0;writing-mode:vertical-lr;grid-template-rows:subgrid;grid-template-columns:subgrid'>"
      "<div style='display:grid;writing-mode:horizontal-tb;grid-column:1/-1;grid-template-columns:auto 10px;grid-template-rows:subgrid'>"
      "<div style='aspect-ratio:1;min-width:0;min-height:0;grid-column:1;grid-row:1'></div>"
      "<div style='grid-column:2;grid-row:1'></div></div></div></div>",
      {{"g", 0, 0, 250, 600}});
}

// The rows of row lanes are sized and placed before the width is taken again, so that a box with a ratio nested in
// subgrids of them is as wide as its row is high less their edges, whether the rows follow their items or have fixed sizes
// (css-grid/grid-lanes .../row-auto-placed-subgrid-standalone-columns-005).
TEST(GridLanes, TheWidthOfRowLanesIsFoundAgainInRowsThatFollowTheirItems) {
  const std::string open = "<div id=g style='display:grid-lanes;fit-tolerance:0;width:max-content;border:2px solid;grid-template-rows:";
  const auto body = [](const char * inner, const char * middle) {
    const std::string sub = std::string("<div style='") + inner + "grid-template-rows:subgrid;";
    return "<div style='grid-row:1;width:40px;height:8px'></div>" + sub + "border:2px solid;grid-row:1/-1'>"
        "<div style='grid-row:1;width:20px;height:8px'></div>" + sub + "border:2px solid;" + middle + "'>" +
        sub + "display:grid;border:2px solid;grid-row:1/-1;grid-template-columns:auto 10px'>"
        "<div style='aspect-ratio:1;min-height:60px;min-width:0;grid-column:1;grid-row:1'></div>"
        "<div style='grid-column:2;grid-row:1'></div></div></div></div></div>";
  };
  LanesPage test(open + "min-content minmax(100px,max-content) 150px'>" + body("display:grid-lanes;fit-tolerance:0;", ""));
  LanesPage ref(open + "72px 100px 150px'>" + body("display:grid;", "grid-row:2"));
  ASSERT_EQ(test.status, GLAY_OK);
  ASSERT_EQ(ref.status, GLAY_OK);
  /* (40px of the first item, and 92 of the nested box, 10 of the marker and three borders: as Chromium has it) */
  EXPECT_EQ(test.at("#g"), (Rect{px(0), px(0), px(158), px(326)}));
  EXPECT_EQ(ref.at("#g"), (Rect{px(0), px(0), px(158), px(326)}));
}

// The items of a grid that subgrids a grid lanes container's columns size them, in every place an automatically placed
// subgrid could take.
TEST(GridLanes, SubgridInGridLanes) {
  const std::string items = "<div id=a style='width:30px;height:10px'></div><div id=b style='width:70px;height:10px'></div></div>";
  const std::string style = "grid-template-columns:auto auto auto;width:max-content";
  check(style, "<div style='display:grid;grid-template-columns:subgrid;grid-column:span 2'>" + items,
      {{"g", 0, 0, 210, 10}, {"a", 0, 0, 30, 10}, {"b", 70, 0, 70, 10}});
  check(style, "<div style='display:grid;grid-template-columns:subgrid;grid-column:2/4'>" + items,
      {{"g", 0, 0, 100, 10}, {"a", 0, 0, 30, 10}, {"b", 30, 0, 70, 10}});
  // What the edges of an automatically placed subgrid take, every column gets: the first column its end too.
  check(style, "<div style='display:grid;grid-template-columns:subgrid;grid-column:span 2;padding-left:50px'></div>",
      {{"g", 0, 0, 150, 0}});
  // `subgrid` in the stacking axis is as `none`: the rows are the grid's own.
  check("grid-template-columns:50px 80px 100px",
      "<div style='display:grid;grid-template-rows:subgrid;grid-column:2'><div id=a style='height:10px'></div>"
      "<div id=b style='height:20px'></div></div>", {{"a", 50, 0, 80, 10}, {"b", 50, 10, 80, 20}});
  // Lanes in lanes.
  check("grid-template-columns:50px 80px 100px",
      "<div style='display:grid-lanes;grid-template-columns:subgrid;grid-column:2/4'>"
      "<div id=a style='height:10px'></div><div id=b style='height:20px'></div></div>",
      {{"a", 50, 0, 80, 10}, {"b", 130, 0, 100, 20}});
}

// Along column lanes the items of one lane share the baseline that a horizontal box has along that axis, its left edge: by
// the last baseline the widest reaches the end of the lane and the others begin where it does, also one that overflows.
TEST(GridLanes, ColumnBaselines) {
  check("justify-items:last baseline", "<div id=a style='width:60px;height:10px;grid-column:1'></div>"
                                       "<div id=b style='width:80px;height:10px;grid-column:1'></div>"
                                       "<div id=c style='width:120px;height:10px;grid-column:2'></div>",
      {{"a", 20, 0, 60, 10}, {"b", 20, 10, 80, 10}, {"c", 80, 0, 120, 10}});
  check("justify-items:baseline", "<div id=a style='width:60px;height:10px;grid-column:2'></div>", {{"a", 100, 0, 60, 10}});
}

// An orthogonal item's baseline along the columns is its line's, known once it is measured, and the track has room for what
// sharing it moves the item by: b's line is 40px from its edge and a's 10px, so a, 80px wide, moves by 30px.
TEST(GridLanes, ColumnBaselinesOfOrthogonalItems) {
  check("grid-template-columns:auto auto;justify-content:start",
      "<div id=a style='writing-mode:vertical-lr;justify-self:baseline;grid-column:1;width:80px'>a</div>"
      "<div id=b style='writing-mode:vertical-lr;justify-self:baseline;grid-column:1;padding-left:30px'>b</div>"
      "<div id=c style='grid-column:2;width:10px;height:10px'></div>",
      {{"c", 110, 0, 10, 10}});
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
