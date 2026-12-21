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

// Grid definition and placement (CSS Grid 2, sections 7 and 8; design.md section 14): placement over data alone
// (grid_place.c), and grids with fixed tracks laid out. Text is set in Ahem at 20px.

#include "../test_helpers.h"

#include "../../src/flow/grid.h"

#include <map>
#include <string>
#include <vector>

namespace {

// One `grid-*-start` or `-end`, as CSS writes it: "auto", "3", "C -1", "span 2", "span C", "C".
struct Line {
  GLAY_GridLine g{};
  Line() : Line("auto") {
  }
  Line(const char * text) {
    std::vector<std::string> words;
    std::string word;
    for (const char * p = text;; p++) {
      if (*p == ' ' || !*p) {
        words.push_back(word);
        word.clear();
        if (!*p) {
          break;
        }
      }
      else {
        word += *p;
      }
    }
    static std::map<std::string, std::string> names;
    bool named = false, number = false, span = false;
    for (const std::string & w : words) {
      if (w == "span") {
        span = true;
      }
      else if (w != "auto" && (w[0] == '-' || (w[0] >= '0' && w[0] <= '9'))) {
        number = true;
        g.n = std::stoll(w);
      }
      else if (w != "auto") {
        named = true;
        const std::string & kept = names.emplace(w, w).first->second;
        g.name = kept.c_str();
        g.length = static_cast<uint32_t>(kept.size());
      }
    }
    if (span) {
      g.kind = GLAY_GRID_LINE_SPAN;
      g.n = number ? g.n : 1;
    }
    else if (number) {
      g.kind = GLAY_GRID_LINE_NUMBER;
    }
    else if (named) {
      g.kind = GLAY_GRID_LINE_IDENT;
    }
  }
};

struct Item {
  Line column_start{}, column_end{}, row_start{}, row_end{};
};

// The areas as "column-start column-end row-start row-end" in tracks of the implicit grid.
struct Placed {
  GLAY_Result result;
  std::vector<std::string> areas;
  uint32_t columns = 0, rows = 0, columns_before = 0, rows_before = 0;
  std::string field;
};

Placed place(uint32_t columns, uint32_t rows, const std::vector<Item> & items, const char * flow = "row",
    const std::vector<std::pair<const char *, int>> & column_names = {}, uint64_t max_tracks = 1u << 16,
    uint64_t max_cells = 1u << 24) {
  const GLAY_Allocator * a = glay_allocator_default();
  GLAY_GridLines lines[2] = {};
  lines[0].explicit_tracks = columns;
  lines[1].explicit_tracks = rows;
  GLAY_Error e{};
  for (const auto & n : column_names) {
    EXPECT_EQ(glay__grid_names_add(a, &lines[0].names, n.first, std::string(n.first).size(), n.second, 1000, &e), GLAY_OK);
  }
  glay__grid_names_sort(&lines[0].names);
  std::vector<GLAY_GridItemLines> in;
  for (const Item & i : items) {
    GLAY_GridItemLines l{};
    l.start[0] = i.column_start.g;
    l.end[0] = i.column_end.g;
    l.start[1] = i.row_start.g;
    l.end[1] = i.row_end.g;
    in.push_back(l);
  }
  std::vector<GLAY_GridArea> areas(items.size());
  GLAY_GridExtent extent{};
  Placed p;
  p.result = glay__grid_place(a, lines, in.data(), in.size(), std::string(flow).find("column") != std::string::npos,
      std::string(flow).find("dense") != std::string::npos, max_tracks, max_cells, areas.data(), &extent, &e);
  p.field = e.field ? e.field : "";
  if (p.result == GLAY_OK) {
    for (const GLAY_GridArea & g : areas) {
      p.areas.push_back(std::to_string(g.start[0]) + " " + std::to_string(g.end[0]) + " " + std::to_string(g.start[1]) +
                        " " + std::to_string(g.end[1]));
    }
    p.columns = extent.tracks[0];
    p.rows = extent.tracks[1];
    p.columns_before = extent.before[0];
    p.rows_before = extent.before[1];
  }
  glay__grid_names_free(a, &lines[0].names);
  return p;
}

} // namespace

// CSS Grid 2, 8.3's example: eight columns whose nine lines are named A B C A B C A B C, and the lines each
// declaration places the item between.
TEST(GridPlacement, TheSpecificationsLineExample) {
  std::vector<std::pair<const char *, int>> names;
  for (int i = 0; i < 9; i++) {
    names.push_back({i % 3 == 0 ? "A" : i % 3 == 1 ? "B" : "C", i});
  }
  const struct {
    const char * start;
    const char * end;
    int from, to; // the specification's line numbers
  } cases[] = {{"4", "auto", 4, 5}, {"auto", "6", 5, 6}, {"C", "C -1", 3, 9}, {"C", "span C", 3, 6},
      {"span C", "C -1", 6, 9}, {"5", "C -1", 5, 9}, {"5", "span C", 5, 6}, {"8", "8", 8, 9}, {"B 2", "span 1", 5, 6}};
  for (const auto & c : cases) {
    Placed p = place(8, 1, {{c.start, c.end, "1", "auto"}}, "row", names);
    ASSERT_EQ(p.result, GLAY_OK);
    EXPECT_EQ(p.areas[0], std::to_string(c.from - 1) + " " + std::to_string(c.to - 1) + " 0 1") << c.start << " / " << c.end;
    EXPECT_EQ(p.columns, 8u);
  }
  // "Error: The end span is ignored, and an auto-placed item can't span to a named line": a span of 1.
  Placed p = place(8, 1, {{"span C", "span C", "auto", "auto"}}, "row", names);
  EXPECT_EQ(p.areas[0], "0 1 0 1");
}

// 8.3.1, the conflicts: start past end swaps, equal drops the end, two spans drop the end's.
TEST(GridPlacement, ConflictsAndImplicitLines) {
  Placed p = place(3, 1, {{"3", "1", "1", "auto"}, {"2", "2", "1", "auto"}, {"span 2", "span 3", "1", "auto"}});
  ASSERT_EQ(p.result, GLAY_OK);
  EXPECT_EQ(p.areas[0].substr(0, 3), "0 2");
  EXPECT_EQ(p.areas[1].substr(0, 3), "1 2");
  // A negative line past the explicit grid's start makes implicit tracks before it, and the explicit lines shift.
  p = place(2, 1, {{"-5", "auto", "1", "auto"}, {"1", "auto", "1", "auto"}});
  EXPECT_EQ(p.columns_before, 2u);
  EXPECT_EQ(p.columns, 4u);
  EXPECT_EQ(p.areas[0], "0 1 0 1");
  EXPECT_EQ(p.areas[1], "2 3 0 1");
  // "If not enough lines with that name exist, all implicit grid lines are assumed to have that name": the second
  // line named x of a grid with one is the first implicit line after it, and startward, before it.
  p = place(2, 1, {{"x 2", "auto", "1", "auto"}, {"x -2", "auto", "1", "auto"}}, "row", {{"x", 1}});
  EXPECT_EQ(p.columns_before, 1u);
  EXPECT_EQ(p.areas[0], "4 5 0 1"); // line 3, after the explicit grid's line 2
  EXPECT_EQ(p.areas[1], "0 1 0 1"); // line -1
  // A span to a name searches from the opposite line: the specification's `span foo / 4` of a one-column grid puts
  // its start on an implicit line before the grid.
  p = place(1, 1, {{"span foo", "4", "1", "auto"}});
  EXPECT_EQ(p.columns_before, 1u);
  EXPECT_EQ(p.areas[0], "0 4 0 1");
  // An explicit grid with no columns still has its one line, and the implicit grid runs to it.
  p = place(0, 0, {{"-3", "auto", "auto", "auto"}});
  EXPECT_EQ(p.columns, 2u);
  EXPECT_EQ(p.areas[0], "0 1 0 1");
}

// 8.5: what is definite is placed first, then what is locked to a row, then the rest behind a cursor; `dense` starts
// each search at the start.
TEST(GridPlacement, AutoPlacement) {
  // The item locked to row 1 takes its first column, so the span of 3 begins beside it; the fourth item's column is
  // behind the cursor, which moves to the next row for it.
  const std::vector<Item> items = {{"span 3"}, {"span 2"}, {}, {"2"}, {"auto", "auto", "1"}};
  Placed p = place(4, 0, items);
  ASSERT_EQ(p.result, GLAY_OK);
  EXPECT_EQ(p.areas, (std::vector<std::string>{"1 4 0 1", "0 2 1 2", "2 3 1 2", "1 2 2 3", "0 1 0 1"}));
  // Sparse leaves the gap behind the cursor; dense goes back for it.
  p = place(4, 0, {{"span 3"}, {"span 2"}, {}});
  EXPECT_EQ(p.areas, (std::vector<std::string>{"0 3 0 1", "0 2 1 2", "2 3 1 2"}));
  p = place(4, 0, {{"span 3"}, {"span 2"}, {}}, "row dense");
  EXPECT_EQ(p.areas, (std::vector<std::string>{"0 3 0 1", "0 2 1 2", "3 4 0 1"}));
  // Items locked to one row come after each other; dense fills a gap an earlier one left.
  const std::vector<Item> locked = {{"2", "auto", "1"}, {"span 2", "auto", "1"}, {"auto", "auto", "1"}};
  p = place(3, 1, locked);
  EXPECT_EQ(p.areas, (std::vector<std::string>{"1 2 0 1", "2 4 0 1", "4 5 0 1"}));
  p = place(3, 1, locked, "row dense");
  EXPECT_EQ(p.areas, (std::vector<std::string>{"1 2 0 1", "2 4 0 1", "0 1 0 1"}));
  // Column flow is the same with the axes swapped, and a span wider than the grid widens it (step 3).
  p = place(0, 2, {{}, {}, {}, {"auto", "auto", "span 3"}}, "column");
  EXPECT_EQ(p.areas, (std::vector<std::string>{"0 1 0 1", "0 1 1 2", "0 1 2 3", "1 2 0 3"}));
  EXPECT_EQ(p.rows, 3u);
}

// The implicit grid is clamped at 10,000,000 lines each way (#overlarge-grids), and what is left is held to the limits;
// placing is held to a multiple of the cell limit.
TEST(GridPlacement, Limits) {
  Placed p = place(1, 1, {{"2000000000", "auto", "1", "auto"}});
  EXPECT_EQ(p.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(p.field, "max_grid_tracks");
  p = place(1, 1, {{"2000000000", "auto", "1", "auto"}, {"-2000000000", "span 2", "1", "auto"}}, "row", {},
      uint64_t{1} << 25, uint64_t{1} << 30);
  ASSERT_EQ(p.result, GLAY_OK);
  EXPECT_EQ(p.columns_before, 10000000u);
  EXPECT_EQ(p.columns, 20000001u);
  EXPECT_EQ(p.areas[0], "20000000 20000001 0 1");
  EXPECT_EQ(p.areas[1], "0 1 0 1"); // wholly before the limit: the first track, whatever its span
  p = place(1, 1, {{"300", "auto", "300", "auto"}}, "row", {}, 1u << 16, 10000);
  EXPECT_EQ(p.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(p.field, "max_grid_cells");
  // Dense packing of many items resumes each search where the last for that span ended: 60,000 items in one column.
  p = place(1, 0, std::vector<Item>(60000), "row dense");
  ASSERT_EQ(p.result, GLAY_OK);
  EXPECT_EQ(p.rows, 60000u);
  // Many areas laid over one another are bounded by the work limit, not run to the end.
  p = place(1000, 1000, std::vector<Item>(100000, Item{"1", "-1", "1", "-1"}));
  EXPECT_EQ(p.result, GLAY_ERR_LIMIT);
  EXPECT_EQ(p.field, "max_grid_cells");
}

namespace {

// Lays out `body` in the lenient form (so refusals are listed) and collects the border boxes by element.
struct GridPage {
  Page p;
  Context cx;
  GLAY_LayoutResult * result = nullptr;
  GLAY_Result status = GLAY_OK;
  std::string field;
  std::map<const void *, Rect> rects;
  std::map<const void *, GLAY_Baselines> baselines;
  explicit GridPage(const std::string & body, const std::string & sheet = "")
      : p(body, "body{margin:0;font:20px/1 Ahem} .g{display:grid;width:300px}" + sheet), cx(p, false) {
    GLAY_Environment env = viewport();
    GLAY_Error e{};
    status = glay_context_layout(cx.c, &env, &result, &e);
    field = e.field ? e.field : "";
    if (status == GLAY_OK) {
      collect(glay_layout_result_fragment(result), 0, 0);
    }
  }
  ~GridPage() {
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
      if (b && glay_box_node(b) && !glay_box_anonymous(b) && !rects.count(glay_box_node(b))) {
        rects[glay_box_node(b)] = r;
        baselines[glay_box_node(b)] = glay_fragment_baselines(k);
      }
      collect(k, r.x, r.y);
    }
  }
  Rect at(const char * id) {
    auto it = rects.find(p.el(id));
    return it == rects.end() ? Rect{-1, -1, -1, -1} : it->second;
  }
};

} // namespace

// A grid of fixed tracks: items in their areas, `order`, gaps, and the container's height from its rows.
TEST(Grid, ItemsInTheirAreas) {
  GridPage f("<div id=g class=g style='grid-template-columns:50px 60px;grid-auto-rows:30px;gap:5px 10px'>"
             "<div id=a></div><div id=b style='margin:2px 3px'></div><div id=c style='order:-1;width:20px;height:10px'></div>"
             "</div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#c"), (Rect{0, 0, px(20), px(10)}));
  EXPECT_EQ(f.at("#a"), (Rect{px(60), 0, px(60), px(30)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(3), px(37), px(44), px(26)}));
  EXPECT_EQ(f.at("#g"), (Rect{0, 0, px(300), px(65)}));
}

// An explicit track count given by repeat() past the track limit, and a line that far out, fail by the limit.
TEST(Grid, OverlargeGrids) {
  for (const char * style : {"grid-template-columns:repeat(100000,1px)", "grid-template-rows:repeat(100000,[a b c] 1px)",
           "grid-template-columns:repeat(2000000000,[a] 1px 1px)"}) {
    GridPage f("<div class=g style='" + std::string(style) + "'></div>");
    EXPECT_EQ(f.status, GLAY_ERR_LIMIT) << style;
    EXPECT_EQ(f.field, "max_grid_tracks") << style;
  }
  GridPage f("<div class=g style='grid-template-columns:10px;grid-auto-columns:10px;grid-auto-rows:10px'>"
             "<div style='grid-column:1000000000'></div></div>");
  EXPECT_EQ(f.status, GLAY_ERR_LIMIT);
  EXPECT_EQ(f.field, "max_grid_tracks");
}

// What is not built is refused by name and places no item.
TEST(Grid, Refusals) {
  const struct {
    const char * grid;
    const char * item;
    const char * feature;
  } cases[] = {
      {"", "", "a grid track sized by its content or a flex factor"},
      {"grid-template-columns:1fr;grid-auto-rows:10px", "", "a grid track sized by its content or a flex factor"},
      {"grid-template-columns:minmax(10px,20px);grid-auto-rows:10px", "", "a minmax() grid track that can grow"},
      {"grid-template-columns:fit-content(10px);grid-auto-rows:10px", "", "a grid track sized by its content or a flex factor"},
      {"grid-template-columns:50%;grid-auto-rows:10px", "", "a percentage grid track"},
      {"grid-template-columns:10px;grid-auto-rows:10px;column-gap:5%", "", "a percentage grid gap"},
      {"grid-template-columns:subgrid;grid-auto-rows:10px", "", "grid-template: subgrid"},
      {"justify-content:center", "", "justify-content or align-content on a grid container"},
      {"align-items:center", "", "justify-items or align-items on a grid container"},
      {"overflow:hidden", "", "a scrolling grid container"},
      {"contain:size", "", "containment of a grid container"},
      {"margin-trim:block", "", "margin-trim on a grid container"},
      {"", "margin:auto", "an auto margin on a grid item"},
      {"", "justify-self:center", "justify-self or align-self on a grid item"},
      {"", "aspect-ratio:1/1", "aspect-ratio on a grid item"},
      {"", "position:sticky", "a sticky grid item"},
      {"", "writing-mode:vertical-rl", "an orthogonal grid item"},
      {"", "width:min-content", "a grid item sized by an intrinsic size keyword"},
      {"", "min-height:max-content", "a grid item with a keyword min-height or max-height"},
      {"", "position:absolute", "an absolutely positioned child of a grid container"},
  };
  for (const auto & c : cases) {
    const std::string grid = *c.item ? "grid-template-columns:10px;grid-auto-rows:10px;" : "";
    GridPage f("<div id=g class=g style='" + grid + c.grid + "'><div id=a style='" + c.item + "'></div></div>");
    ASSERT_EQ(f.status, GLAY_OK) << c.grid << c.item;
    ASSERT_FALSE(f.cx.refused.features.empty()) << c.grid << c.item;
    EXPECT_EQ(f.cx.refused.features[0], std::string(c.feature) + " (6)") << c.grid << c.item;
  }
  // A grid fieldset, inline-grid, and grid placement of a box the grid positions.
  const struct {
    const char * body;
    const char * feature;
  } others[] = {{"<fieldset style='display:grid'></fieldset>", "a grid fieldset (6)"},
      {"<div style='display:inline-grid'></div>", "display: inline-grid (6)"},
      {"<div class=g style='position:relative;grid-template-columns:10px;grid-auto-rows:10px'><div>"
       "<div style='position:absolute;grid-column:1'></div></div></div>",
          "grid placement of an absolutely positioned box (6)"}};
  for (const auto & o : others) {
    GridPage f(o.body);
    ASSERT_EQ(f.status, GLAY_OK);
    ASSERT_FALSE(f.cx.refused.features.empty()) << o.body;
    EXPECT_EQ(f.cx.refused.features[0], o.feature) << o.body;
  }
}

// 7.2.3.2, a grid measured for its contribution: the repetitions fill its `width` held by `max-width`, less padding
// and border under border-box; with a percentage that a measure cannot resolve, it is refused.
TEST(Grid, MeasuredAutoRepeat) {
  const std::string grid = "<div style='display:inline-block'><div id=g style='display:grid;grid-template-columns:repeat(auto-fill,100px);"
                           "grid-auto-rows:10px;";
  const struct {
    const char * style;
    int width;
  } cases[] = {{"max-width:300px", 300}, {"width:500px;max-width:300px", 300},
      {"width:320px;box-sizing:border-box;padding:0 20px", 320}};
  for (const auto & c : cases) {
    GridPage f(grid + c.style + "'><div id=a style='grid-column:-2'></div></div></div>");
    ASSERT_EQ(f.status, GLAY_OK);
    EXPECT_TRUE(f.cx.refused.features.empty()) << c.style;
    EXPECT_EQ(f.at("#g").w, c.width * 64) << c.style;
    EXPECT_EQ(f.at("#a").w, 100 * 64) << c.style;
  }
  // Sized by a keyword against a percentage, the repetitions depend on what the measure could not read.
  for (const char * box : {"<div style='width:600px'>", "<div style='display:flex'>"}) {
    const char * width = std::string(box).find("600px") != std::string::npos ? "width:max-content;" : "";
    GridPage f(box + std::string("<div style='display:grid;grid-template-columns:repeat(auto-fill,100px);") + width +
               "max-width:50%'></div></div>");
    ASSERT_FALSE(f.cx.refused.features.empty()) << box;
    EXPECT_EQ(f.cx.refused.features[0], "repeat(auto-fill) with a percentage min-width or max-width on a grid not stretched (6)")
        << box;
  }
}

// CSS Grid 2, 10.6: the first baseline is that of the first item in grid order, in the first row with items, that has
// one, else one synthesized; the last likewise from the last row. Both pinned browsers synthesize from the first item
// even where a later one has a baseline; the text is followed.
TEST(Grid, Baselines) {
  const std::string sheet = " .b{display:grid;grid-template-columns:40px 40px;grid-auto-rows:30px}";
  GridPage f("<div id=g class=b><div></div><div style='padding-top:7px'>X</div><div style='padding-top:1px'>X</div></div>"
             "<div id=h class=b><div style='height:12px'></div><div></div></div>",
      sheet);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(glay_unit_to_raw(f.baselines[f.p.el("#g")].first), px(23));
  EXPECT_EQ(glay_unit_to_raw(f.baselines[f.p.el("#g")].last), px(30 + 17));
  EXPECT_EQ(glay_unit_to_raw(f.baselines[f.p.el("#h")].first), px(12));
  EXPECT_EQ(glay_unit_to_raw(f.baselines[f.p.el("#h")].last), px(30));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
