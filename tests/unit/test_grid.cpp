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

#include <algorithm>
#include <cstring>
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
  bool clamped = false;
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
    p.clamped = extent.clamped;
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
  EXPECT_TRUE(p.clamped);
  EXPECT_FALSE(place(1, 1, {{"50000", "auto", "1", "auto"}}).clamped);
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

// The lines an absolutely positioned box names (CSS Grid 2, 9.1), of a grid of 4 explicit columns, A B A B A, with one
// implicit track before them and two after: lines -1 to 6 counted from the first explicit one.
TEST(GridPlacement, LinesOfAnAbsolutelyPositionedBox) {
  const GLAY_Allocator * a = glay_allocator_default();
  GLAY_GridLines lines{};
  GLAY_Error e{};
  lines.explicit_tracks = 4;
  for (int i = 0; i < 5; i++) {
    ASSERT_EQ(glay__grid_names_add(a, &lines.names, i % 2 ? "B" : "A", 1, i, 1000, &e), GLAY_OK);
  }
  glay__grid_names_sort(&lines.names);
  const struct {
    const char * start;
    const char * end;
    const char * want;
  } cases[] = {{"auto", "auto", "auto auto"}, {"2", "4", "1 3"}, {"2", "auto", "1 auto"}, {"auto", "2", "auto 1"},
      {"span 2", "auto", "auto auto"}, {"auto", "span 2", "auto auto"}, {"span 2", "span 2", "auto auto"},
      {"2", "span 2", "1 3"}, {"span 2", "4", "1 3"}, {"4", "2", "1 3"}, {"3", "3", "2 3"},
      {"7", "auto", "6 auto"}, {"8", "auto", "auto auto"}, {"-6", "auto", "-1 auto"}, {"-7", "auto", "auto auto"},
      {"7", "7", "6 auto"}, {"9", "7", "6 auto"}, {"-9", "span 4", "auto 0"}, {"B", "A -1", "1 4"},
      {"B 3", "auto", "5 auto"}, {"B 5", "auto", "auto auto"}, {"2", "span A", "1 2"},
      {"2147483647", "span 2147483647", "auto auto"}, {"span 2147483647", "-2147483647", "auto auto"}};
  for (const auto & c : cases) {
    bool has[2];
    int64_t at[2];
    glay__grid_abspos_lines(&lines, Line(c.start).g, Line(c.end).g, -1, 6, has, at);
    std::string got = (has[0] ? std::to_string(at[0]) : "auto") + " " + (has[1] ? std::to_string(at[1]) : "auto");
    EXPECT_EQ(got, c.want) << c.start << " / " << c.end;
  }
  glay__grid_names_free(a, &lines.names);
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

// Self-alignment and auto margins place a box in its area; an `auto` column stretches only where the tracks are not
// otherwise aligned.
TEST(Grid, AlignmentInAreasAndOfTracks) {
  GridPage f("<div class=g style='grid-template-columns:100px 100px;grid-auto-rows:40px'>"
             "<div id=a style='justify-self:center;align-self:end;width:20px;height:10px'></div>"
             "<div id=b style='margin:auto;width:20px;height:10px'></div>"
             "<div id=c style='justify-self:start'>XX</div></div>"
             "<div class=g style='justify-content:space-between;grid-template-columns:40px auto'>"
             "<div id=d></div><div id=e>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a"), (Rect{px(40), px(30), px(20), px(10)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(140), px(15), px(20), px(10)}));
  EXPECT_EQ(f.at("#c"), (Rect{0, px(40), px(40), px(40)}));
  EXPECT_EQ(f.at("#e"), (Rect{px(280), px(80), px(20), px(20)}));
}

// Items aligned on their first baselines are shifted to share it, and the row holds the shifted boxes.
// Items that share a column under `justify-self: baseline` align their line-left edges, and an `auto` column holds what
// that shifts; a last baseline group sits flush with the column's end.
TEST(Grid, BaselineAlignmentInColumns) {
  GridPage f("<div class=g style='grid-template-columns:auto 50px;justify-content:start;justify-items:baseline'>"
             "<div id=a style='margin-left:30px;width:20px;height:10px'></div><div id=n></div>"
             "<div id=b style='width:40px;height:10px'></div><div></div></div>"
             "<div class=g style='grid-template-columns:100px;justify-items:last baseline'>"
             "<div id=c style='margin-left:5px;width:20px;height:10px'></div>"
             "<div id=d style='width:40px;margin-right:3px;height:10px'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a").x, px(30));
  EXPECT_EQ(f.at("#b").x, px(30));
  EXPECT_EQ(f.at("#n").x, px(70));
  EXPECT_EQ(f.at("#c").x, px(57));
  EXPECT_EQ(f.at("#d").x, px(57));
  // A vertical item has baselines of its own there: one whose block start is on the right is flush with the column's
  // end, and shares its group with no horizontal item.
  GridPage turned("<div class=g style='grid-template-columns:100px;grid-auto-rows:20px;justify-items:baseline'>"
                  "<div id=a style='writing-mode:vertical-rl'>X</div><div id=b style='writing-mode:vertical-rl;"
                  "font-size:40px'>X</div><div id=c>X</div><div id=d style='writing-mode:vertical-lr'>X</div></div>");
  ASSERT_EQ(turned.status, GLAY_OK);
  EXPECT_TRUE(turned.cx.refused.features.empty()) << turned.cx.refused.features[0];
  EXPECT_EQ(turned.at("#a").x, px(70));
  EXPECT_EQ(turned.at("#b").x, px(60));
  EXPECT_EQ(turned.at("#c").x, px(10));
  EXPECT_EQ(turned.at("#d").x, 0);
}

TEST(Grid, BaselineAlignment) {
  GridPage f("<div id=g class=g style='grid-template-columns:100px 100px;align-items:baseline'>"
             "<div id=a>X</div><div id=b style='font-size:30px'>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a"), (Rect{0, px(8), px(100), px(20)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(100), 0, px(100), px(30)}));
  EXPECT_EQ(f.at("#g"), (Rect{0, 0, px(300), px(30)}));
}

// An orthogonal item's width comes from its content at the height its row gives (two lines in 60px), the column is
// sized by it, and it is aligned by the container's axes; its baseline is synthesized, at its bottom.
TEST(Grid, OrthogonalItems) {
  const std::string v = "writing-mode:vertical-rl";
  GridPage f("<div class=g style='grid-template-columns:auto 50px;grid-template-rows:60px;justify-content:start'>"
             "<div id=a style='" + v + "'>XX XX</div><div id=b></div></div>"
             "<div class=g style='grid-template-columns:100px;grid-template-rows:80px;place-items:center'>"
             "<div id=c style='" + v + "'>XX XX</div></div>"
             "<div style='display:flex;align-items:baseline'><div class=g style='grid-template-columns:100px;width:100px'>"
             "<div style='" + v + "'>XX XX</div></div><div id=t>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a"), (Rect{0, 0, px(60), px(40)})); // (a vertical box's sizes are its own: height, then width)
  EXPECT_EQ(f.at("#b"), (Rect{px(40), 0, px(50), px(60)}));
  EXPECT_EQ(f.at("#c"), (Rect{px(30), px(60), px(80), px(40)}));
  /* (the grid's baseline is its item's bottom, 100px down: the text beside it, whose own is at 16px, moves to 84) */
  EXPECT_EQ(f.at("#t").y - f.at("#c").y, px(84 + 80));
}

// An inline grid or flex box whose first item is orthogonal has a synthesized baseline, at the item's bottom, and it is
// aligned as one of no text: the line is as tall as its ascent and the strut's descent.
TEST(Grid, SynthesizedBaselineOfAnAtomicContainer) {
  for (const char * d : {"inline-grid;grid-template-rows:60px", "inline-flex"}) {
    GridPage f("<div id=a>X<div style='display:" + std::string(d) +
               ";height:60px'><div style='writing-mode:vertical-rl'>XX XX</div></div></div>");
    ASSERT_EQ(f.status, GLAY_OK) << d;
    EXPECT_EQ(f.at("#a").h, px(64)) << d;
  }
}

// Percentages of a gutter are zero while a size is found, so calc()'s fixed part is in it; a size through a ratio holds
// the content; a content size counts no repetitions from the box's own width; items are measured against fixed rows.
TEST(Grid, ContentSizes) {
  GridPage f("<div id=a class=g style='width:auto;display:inline-grid;grid-template-columns:90px 90px;gap:calc(20px + 5%)'>"
             "<div></div><div></div></div>"
             "<div><div id=b class=g style='width:100px;aspect-ratio:2;max-width:50px;align-content:center'>"
             "<div id=c style='width:100px;height:100px'></div></div></div>"
             "<div style='display:flex;width:100px'><div style='width:50px;flex:none'></div>"
             "<div id=d class=g style='width:200px;grid-template-columns:repeat(auto-fill,50px)'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a").w, px(200));
  EXPECT_EQ(f.at("#b").h, px(100));
  EXPECT_EQ(f.at("#c").y, f.at("#b").y);
  EXPECT_EQ(f.at("#d").w, px(50));
  // Block sizes reach the repetitions through the ratio.
  GridPage square("<div id=a style='display:inline-grid;aspect-ratio:1;min-height:60px;"
                  "grid-template-columns:repeat(auto-fill,50px)'></div><br><div id=c style='display:inline-grid;"
                  "aspect-ratio:1;height:130px;grid-template-columns:repeat(auto-fill,50px)'></div>");
  ASSERT_EQ(square.status, GLAY_OK);
  EXPECT_TRUE(square.cx.refused.features.empty()) << square.cx.refused.features[0];
  EXPECT_EQ(square.at("#a").w, px(100));
  EXPECT_EQ(square.at("#a").h, px(100));
  EXPECT_EQ(square.at("#c").w, px(130));
}

// Automatic repetitions fill the size a maximum holds the grid to, which is the minimum where that is the larger; without a
// maximum they are the fewest that fulfill the minimum. The last track's item says how many there are.
TEST(Grid, RepetitionsFillAMaximumBelowTheMinimum) {
  struct Case {
    const char * max;
    int min;
    int last; // where the last track starts, in the content box
    const char * sizing;
  };
  const Case cases[] = {
      {"none", 0, 0, "content-box"},
      {"none", 125, 100, "content-box"},
      {"50px", 125, 50, "content-box"},
      {"125px", 50, 50, "content-box"},
      {"50px", 100, 50, "content-box"},
      {"50px", 100, 0, "border-box"},
      {"0", 60, 0, "content-box"},
      {"max-content", 125, 100, "content-box"},
  };
  for (const Case & k : cases) {
    for (const char * axis : {"height", "width"}) {
      const bool rows = std::string(axis) == "height";
      GridPage f(std::string("<div style='width:max-content'><div style='display:grid;padding:5px;box-sizing:") + k.sizing + ";grid:" +
                 (rows ? "repeat(auto-fill,50px)/20px" : "20px/repeat(auto-fill,50px)") + ";max-" + axis + ":" + k.max + ";min-" + axis +
                 ":" + std::to_string(k.min) + "px'><div id=i style='grid-area:-2/-2'></div></div></div>");
      ASSERT_EQ(f.status, GLAY_OK);
      EXPECT_EQ(rows ? f.at("#i").y : f.at("#i").x, px(5 + k.last)) << axis << " " << k.max << " " << k.min << " " << k.sizing;
    }
  }
}

// Only an explicit `stretch` stretches a box with a preferred aspect ratio (`normal` fills the width where its height is
// not definite); the ratio follows the box's flow and carries `min-height` and `max-height` to the width.
TEST(Grid, AspectRatioItems) {
  const std::string open = "<div class=g style='grid-template-columns:100px;grid-template-rows:80px'>";
  const std::string r = "aspect-ratio:2/1;";
  GridPage f(open + "<div id=a style='" + r + "'></div></div>" + open + "<div id=b style='" + r +
             "align-self:stretch'></div></div>" + open + "<div id=c style='" + r + "height:30px'></div></div>" + open +
             "<div id=d style='" + r + "max-height:20px'></div></div>" + open + "<div id=e style='" + r +
             "min-height:70px'></div></div>" + open + "<div id=f style='" + r +
             "justify-self:stretch;height:30px'></div></div>" + open + "<div id=g style='aspect-ratio:1;height:30px'>" +
             "XXXXXX</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a"), (Rect{0, 0, px(100), px(50)}));
  EXPECT_EQ(f.at("#b"), (Rect{0, px(80), px(160), px(80)}));
  EXPECT_EQ(f.at("#c"), (Rect{0, px(160), px(60), px(30)}));
  EXPECT_EQ(f.at("#d"), (Rect{0, px(240), px(40), px(20)}));
  EXPECT_EQ(f.at("#e"), (Rect{0, px(320), px(140), px(70)}));
  EXPECT_EQ(f.at("#f"), (Rect{0, px(400), px(100), px(30)}));
  EXPECT_EQ(f.at("#g"), (Rect{0, px(480), px(120), px(30)}));
}

// A content keyword holds a stretched item to its content's height, in fixed rows too.
TEST(Grid, KeywordLimitsOfStretchedItems) {
  GridPage f("<div class=g style='grid-template-columns:100px;grid-template-rows:80px'><div id=a style='max-height:"
             "max-content'>X</div></div><div class=g style='grid-template-columns:100px;grid-template-rows:30px'>"
             "<div id=b style='min-height:min-content'>X<br>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a").h, px(20));
  EXPECT_EQ(f.at("#b").h, px(40));
}

// What is not built is refused by name and places no item.
// What an orthogonal item asks of rows that are not fixed is its own min-content and max-content sizes; a percentage is
// automatic there and then of its area.
TEST(Grid, OrthogonalItemsInUnfixedRows) {
  const std::string v = "writing-mode:vertical-rl";
  GridPage f("<div id=g class=g style='justify-content:start;grid-template-columns:auto'><div id=a style='" + v +
             "'>XX XX X</div></div>"
             "<div id=h class=g style='height:80px;justify-content:start;grid-template-columns:auto'><div id=b style='" + v +
             "'>XX XX X</div></div>"
             "<div class=g style='grid-template-columns:100px;grid-template-rows:80px'><div id=c style='" + v +
             ";height:50%'>XX XX X</div></div>"
             "<div class=g style='grid-template-columns:200px;grid-template-rows:80px;place-items:start'><div id=d style='" + v +
             ";aspect-ratio:2;height:30px'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#g").h, px(140)); // (its seven letters in one line)
  EXPECT_EQ(f.at("#a"), (Rect{0, 0, px(140), px(20)}));
  EXPECT_EQ(f.at("#b"), (Rect{0, px(140), px(80), px(40)}));
  EXPECT_EQ(f.at("#c").w, px(40));
  EXPECT_EQ(f.at("#d"), (Rect{0, px(300), px(30), px(60)}));
}

// min-height and max-height that only the item's own layout can read hold what stretching gives it.
TEST(Grid, ContentLimitsOfAStretchedItem) {
  GridPage f("<div class=g style='grid-template-columns:50px 50px 50px 50px;grid-template-rows:100px'>"
             "<div id=a style='max-height:fit-content(5px)'>X<br>X</div>"
             "<div id=b style='max-height:calc-size(max-content, size * .5)'>X<br>X</div>"
             "<div id=c style='min-height:calc-size(max-content, size * 3)'>X<br>X</div>"
             "<div id=d style='aspect-ratio:1;align-self:stretch;max-height:calc-size(max-content, size * .5)'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a").h, px(40));
  EXPECT_EQ(f.at("#b").h, px(20));
  EXPECT_EQ(f.at("#c").h, px(120));
  EXPECT_EQ(f.at("#d").h, px(50));
}

// align-content: baseline pads an item's content to the baseline its row shares, and the row holds what that adds.
TEST(Grid, ContentBaselineAlignment) {
  GridPage f("<div id=g class=g style='grid-template-columns:100px 100px'>"
             "<div style='align-content:baseline;font-size:40px'><div id=a>X</div></div>"
             "<div id=i style='align-content:baseline'><div id=b>X</div><div>X</div></div></div>"
             "<div id=h class=g style='grid-template-columns:100px 100px;align-items:end'>"
             "<div style='align-content:last baseline;font-size:40px'><div id=c>X</div></div>"
             "<div id=j style='align-content:last baseline'><div id=d>X</div></div></div>"
             "<div class=g style='grid-template-columns:100px 100px;align-items:start'>"
             "<div style='align-self:baseline;font-size:40px'>X</div>"
             "<div id=k style='align-content:baseline;margin-bottom:auto'><div id=e>X</div></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#g").h, px(56));
  EXPECT_EQ(f.at("#a").y, 0);
  EXPECT_EQ(f.at("#b").y, px(16)); // (baselines at 32px and 16px)
  EXPECT_EQ(f.at("#i").h, px(56));
  EXPECT_EQ(f.at("#c").y, px(56));
  EXPECT_EQ(f.at("#d").y, px(72)); // (4px of padding under it: what is below the baselines is 8px and 4px)
  EXPECT_EQ(f.at("#j"), (Rect{px(100), px(72), px(100), px(24)}));
  EXPECT_EQ(f.at("#k").y, px(96));
  EXPECT_EQ(f.at("#e").y, px(112));
}

// CSS Grid 2, #row-align: an item whose width depends on a column sized from its items is out of baseline alignment by the
// text. Both pinned browsers align one with a baseline of its own (design.md), however the container came to be sized, and
// give the others their fallback alignment, for a flexible column of a container of definite width too.
TEST(Grid, BaselineCyclesOfColumns) {
  const struct {
    const char * around;
    const char * grid;
  } cases[] = {
      {"", ""},
      {"", "position:absolute"},
      {"", "position:absolute;left:0;right:0"},
      {"", "display:inline-grid"},
      {"", "justify-self:start"},
      {"display:grid", "margin:0 auto"},
      {"display:flex", "flex:1"},
      {"display:flex;flex-direction:column", "align-self:start"},
  };
  for (const auto & c : cases) {
    for (const bool lines : {true, false}) {
      GridPage f(std::string("<div style='position:relative;width:300px;") + c.around + "'><div id=g style='" + c.grid +
                     "'><div id=a class=v style='width:60px;font-size:40px'>X</div><div id=b class=v style='width:50%'>" +
                     (lines ? "X" : "") + "</div></div></div>",
          "#g{display:grid;grid-template-columns:1fr;justify-items:baseline} .v{writing-mode:vertical-rl}");
      ASSERT_EQ(f.status, GLAY_OK);
      EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
      const Rect g = f.at("#g"), b = f.at("#b");
      EXPECT_EQ(b.h, g.w / 2) << c.around << c.grid; // (its own block size)
      // 10px in from its start side (the right) for the baselines, the lines' centers, to meet, or at that side.
      EXPECT_EQ(g.x + g.w - b.x - b.h, lines ? px(10) : 0) << c.around << c.grid;
    }
  }
}

// Which keyword of align-self holds the edge an item's content aligns from makes no difference.
TEST(Grid, ContentBaselineHeldByAnyKeyword) {
  const struct {
    const char * content;
    const char * self;
    bool aligned;
  } cases[] = {{"baseline", "start", true}, {"baseline", "self-start", true}, {"baseline", "flex-start", true},
      {"baseline", "self-end", false}, {"baseline", "flex-end", false}, {"last baseline", "end", true},
      {"last baseline", "self-end", true}, {"last baseline", "flex-end", true}, {"last baseline", "self-start", false}};
  for (const auto & c : cases) {
    const std::string style = std::string("align-content:") + c.content + ";align-self:" + c.self;
    GridPage f("<div class=g style='grid-template-columns:100px 100px;grid-template-rows:60px'><div style='" + style +
               ";font-size:40px'>X</div><div id=i style='" + style + "'>X</div></div>");
    ASSERT_EQ(f.status, GLAY_OK);
    // The baselines are 32px and 16px down their lines, and 8px and 4px up from their ends.
    const int added = !c.aligned ? 0 : c.content[0] == 'l' ? 4 : 16;
    EXPECT_EQ(f.at("#i").h, px(20 + added)) << style;
  }
  // `right` holds the start edge of a vertical-rl item in its column, and `left` does not.
  for (const bool right : {true, false}) {
    const std::string style = std::string("writing-mode:vertical-rl;align-content:baseline;justify-self:") + (right ? "right" : "left");
    GridPage f("<div class=g style='grid-template-columns:100px;grid-auto-rows:40px'><div style='" + style +
               ";font-size:40px'>X</div><div id=i style='" + style + "'>X</div></div>");
    ASSERT_EQ(f.status, GLAY_OK);
    EXPECT_EQ(f.at("#i").h, px(right ? 30 : 20)) << style;
  }
}

TEST(Grid, ALoneContentBaselineFallsBack) {
  // An item alone in its content baseline group has its fallback alignment.
  GridPage alone("<div class=g style='grid-template-columns:50px 50px;grid-template-rows:60px'><div style='align-content:"
                 "last baseline'><div id=a style='height:20px'></div></div><div></div></div>");
  ASSERT_EQ(alone.status, GLAY_OK);
  EXPECT_TRUE(alone.cx.refused.features.empty()) << alone.cx.refused.features[0];
  EXPECT_EQ(alone.at("#a").y, px(40));
}

// CSS Box Alignment 3, 9.3: vertical items align their content along the column they share, from its side their own block
// start is on (or their block end for the last baseline), and the column holds what that adds. Ahem's vertical baseline is
// central: 10px into a 20px line and 20px into a 40px one.
TEST(Grid, ContentBaselinesAlongAColumn) {
  const std::string v = "writing-mode:vertical-lr;align-content:baseline", big = ";font-size:40px;padding-left:10px'>";
  GridPage f("<div id=g class=g style='width:max-content;grid-auto-rows:40px'><div id=a style='" + v + "'><div id=b>X</div></div>"
             "<div id=ci style='" + v + big + "<div id=c>X</div></div></div>"
             "<div class=g style='grid-template-columns:150px;grid-auto-rows:40px'><div id=di style='writing-mode:vertical-rl;"
             "align-content:baseline'><div id=d>X</div></div><div style='writing-mode:vertical-rl;align-content:baseline;font-size:40px'>X</div></div>"
             "<div class=g style='grid-template-columns:60px;grid-auto-rows:40px'><div id=ei style='writing-mode:vertical-lr;"
             "align-content:last baseline'><div id=e>X</div></div><div style='writing-mode:vertical-lr;align-content:last baseline;font-size:40px'>X</div></div>"
             "<div class=g style='grid-template-columns:90px;grid-auto-rows:40px'><div id=hi style='" + v + "'><div id=h>X</div></div>"
             "<div id=i style='writing-mode:vertical-lr;justify-self:baseline" + big + "X</div></div>"
             "<div class=g style='grid-template-columns:90px;grid-auto-rows:40px'><div id=j style='justify-self:center;" + v +
             "'>X</div><div style='" + v + big + "X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty());
  EXPECT_EQ(f.at("#g").w, px(50));
  EXPECT_EQ(f.at("#a").h, px(50));
  // (an item's own block offsets, along the column, are the `y` of these rectangles)
  EXPECT_EQ(f.at("#b").y - f.at("#a").y, px(20));
  EXPECT_EQ(f.at("#c").y - f.at("#ci").y, px(10));
  EXPECT_EQ(f.at("#d").y - f.at("#di").y, px(10));
  EXPECT_EQ(f.at("#e").y - f.at("#ei").y, px(30));
  EXPECT_EQ(f.at("#h").y - f.at("#hi").y, px(20));
  EXPECT_EQ(f.at("#i").x, 0);
  EXPECT_EQ(f.at("#j").x, px(35)); // centered, it is in no group
}

// Three places where the text is not followed, as no browser does (design.md): an overflowing item with an `auto` margin is
// at its area's start, `align-content: last baseline` leaves the tracks at the start, and an item whose height is a
// percentage of a content-sized row is aligned by its baseline.
TEST(Grid, AsBrowsersAlign) {
  GridPage f("<div class=g style='grid-template-columns:50px 50px;column-gap:40px'><div id=a style='margin:0 auto;width:70px;height:20px;"
             "justify-self:center'></div><div id=b style='margin-left:auto;width:70px;height:20px;justify-self:end'></div></div>"
             "<div class=g style='grid-template:20px/20px 20px;height:40px'><div id=c style='margin:auto 0;height:30px;align-self:end'></div>"
             "<div id=d style='height:30px;align-self:end'></div></div>"
             "<div id=e class=g style='height:60px;grid-template:20px/30px;align-content:last baseline'><div id=h></div></div>"
             "<div id=i class=g style='grid-template-columns:40px 40px;align-items:baseline;height:80px'><div id=j style='height:50%'>X</div>"
             "<div style='font-size:40px'>X</div></div><div id=k class=g style='grid-template-columns:40px 40px;align-items:baseline'>"
             "<div id=l style='height:50%'>X</div><div style='font-size:40px'>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").x, 0);
  EXPECT_EQ(f.at("#b").x, px(90));
  EXPECT_EQ(f.at("#c").y, px(20));
  EXPECT_EQ(f.at("#d").y, px(10));
  EXPECT_EQ(f.at("#h").y, f.at("#e").y);
  EXPECT_EQ(f.at("#j").y - f.at("#i").y, px(16));
  EXPECT_EQ(f.at("#l").y - f.at("#k").y, px(16));
}

// Such an item that has no baseline of its own (it is empty, or its lines run the other way) keeps its fallback alignment, and
// leaves the others where they were and the row as high as they make it.
TEST(Grid, APercentageHeightWithoutABaselineIsNotAligned) {
  for (const char * item : {"<div id=a style='height:20%;padding:20px 0'></div>",
           "<div id=a style='height:20%;padding:20px 0;writing-mode:vertical-rl'>X</div>"}) {
    GridPage f(std::string("<div id=g class=g style='grid-template-columns:50px 50px 50px;align-items:baseline;height:100px'>"
                           "<div id=b style='padding:20px 0 60px'>X</div>") + item + "<div id=c style='align-self:stretch'></div></div>");
    ASSERT_EQ(f.status, GLAY_OK) << item;
    EXPECT_EQ(f.at("#a").y, f.at("#g").y) << item;
    EXPECT_EQ(f.at("#b").y, f.at("#g").y) << item;
    EXPECT_EQ(f.at("#c").h, px(100)) << item;
  }
}

// A line's number and a span may be calculations, which are integers when layout reads them; a span is at least one.
TEST(Grid, CalculatedLines) {
  GridPage f("<div class=g style='grid-template-columns:repeat(6,30px);position:relative'><div id=a style='grid-area:calc(1)/calc(1 + 1)'>"
             "</div><div id=b style='grid-area:1/calc(2.5)'></div><div id=c style='grid-area:2/2/3/span calc(3 - 1)'></div>"
             "<div id=e style='grid-area:2/span calc(-2)/3/4'></div>"
             "<div id=h style='grid-area:2/span calc(0)/3/-1'></div><div id=i style='position:absolute;inset:0;grid-column:auto/calc(3)'></div>"
             "<div id=j style='position:absolute;inset:0;grid-column:calc(1 + 1)/calc(5 - 1)'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty());
  const struct {
    const char * id;
    int x, w;
  } want[] = {{"#a", 30, 30}, {"#b", 60, 30}, {"#c", 30, 60}, {"#e", 60, 30}, {"#h", 150, 30}, {"#i", 0, 60}, {"#j", 30, 60}};
  for (const auto & w : want) {
    EXPECT_EQ(f.at(w.id).x, px(w.x)) << w.id;
    EXPECT_EQ(f.at(w.id).w, px(w.w)) << w.id;
  }
}

// CSS Grid 2, 9: a box a grid container is the containing block of is positioned in the area its lines name, `auto` ones
// being the padding edges, and one with `auto` insets is where a sole item of that area would be.
TEST(Grid, AbsolutelyPositionedBoxesInAreas) {
  GridPage f("<div class=g style='position:relative;width:100px;padding:5px;border:1px solid;gap:2px;"
             "grid-template-columns:20px 30px;grid-template-rows:10px 12px'>"
             "<div><div id=in style='position:absolute;inset:0;grid-area:2/2/3/3'></div></div>"
             "<div id=a style='position:absolute;inset:0;grid-area:1/2/2/3'></div>"
             "<div id=b style='position:absolute;inset:0;grid-column:2/3'></div>"
             "<div id=c style='position:absolute;inset:0;grid-column:auto/2;grid-row:9'></div>"
             "<div id=d style='position:absolute;width:4px;height:4px;grid-area:2/2/3/3;place-self:center end'></div>"
             "<div id=e style='position:absolute;width:4px;height:4px'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#in"), (Rect{px(28), px(18), px(30), px(12)}));
  EXPECT_EQ(f.at("#a"), (Rect{px(28), px(6), px(30), px(10)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(28), px(1), px(30), px(34)}));
  EXPECT_EQ(f.at("#c"), (Rect{px(1), px(1), px(25), px(34)}));
  EXPECT_EQ(f.at("#d"), (Rect{px(54), px(22), px(4), px(4)}));
  EXPECT_EQ(f.at("#e"), (Rect{px(1), px(1), px(4), px(4)}));
  // The grid is no containing block: the content box is the static position, whatever lines the child names.
  GridPage out("<div class=g style='width:100px;padding:5px;grid-template-columns:20px 30px;grid-template-rows:10px'>"
               "<div id=a style='position:absolute;width:4px;height:4px;grid-column:2;justify-self:end'></div></div>");
  ASSERT_EQ(out.status, GLAY_OK);
  EXPECT_EQ(out.at("#a"), (Rect{px(101), px(5), px(4), px(4)}));
}

// CSS Containment 2, 3.2: a grid contained in size is as high as its tracks without its items, which are then laid out in
// tracks they do size.
TEST(Grid, SizeContainment) {
  GridPage f("<div id=g class=g style='contain:size;grid-template-rows:10px auto;grid-auto-rows:50px;gap:3px'>"
             "<div></div><div id=a style='height:20px'></div><div id=b></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#g").h, px(13));
  EXPECT_EQ(f.at("#a"), (Rect{0, px(13), px(300), px(20)}));
  EXPECT_EQ(f.at("#b"), (Rect{0, px(36), px(300), px(50)}));
}

// CSS Overflow 3, 2.2: a scrolling grid's overflow holds its items' margin areas and its tracks, with its end padding.
TEST(Grid, ScrollableOverflow) {
  GridPage f("<div id=g class=g style='overflow:hidden;width:50px;height:20px;padding:4px;grid-template-columns:70px;"
             "grid-template-rows:60px'><div style='height:10px'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  GLAY_LogicalRect area{};
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(f.result));
  while (!todo.empty()) {
    const GLAY_Fragment * k = todo.back();
    todo.pop_back();
    if (glay_fragment_box(k) && glay_box_node(glay_fragment_box(k)) == f.p.el("#g")) {
      ASSERT_TRUE(glay_fragment_scrolling_area(k, &area));
    }
    for (size_t i = 0; i < glay_fragment_child_count(k); i++) {
      todo.push_back(glay_fragment_child(k, i));
    }
  }
  EXPECT_EQ(glay_unit_to_px(area.size.inline_size), 78);
  EXPECT_EQ(glay_unit_to_px(area.size.block_size), 68);
}

namespace {

// Tracks of one sizing each, run through the sizing algorithm alone; the sizes in raw units.
GLAY_GridTrack sized(uint8_t min_kind, uint8_t max_kind, int64_t min = 0, int64_t max = 0, double factor = 0) {
  GLAY_GridTrack t{};
  t.min_kind = min_kind;
  t.max_kind = max_kind;
  t.min = min;
  t.max = max;
  t.factor = factor;
  return t;
}

GLAY_GridTrack auto_track() {
  return sized(GLAY_BREADTH_AUTO, GLAY_BREADTH_AUTO);
}

GLAY_GridContribution asks(uint32_t start, uint32_t span, int64_t min_content, int64_t max_content) {
  GLAY_GridContribution c{};
  c.start = start;
  c.span = span;
  c.minimum = c.min_content = min_content;
  c.max_content = max_content;
  return c;
}

std::vector<int64_t> size_tracks(std::vector<GLAY_GridTrack> t, const std::vector<GLAY_GridContribution> & items,
    GLAY_GridConstraint constraint, int64_t available = 0, GLAY_Result expect = GLAY_OK, uint64_t work = 1u << 20) {
  GLAY_GridSpace space{};
  space.constraint = constraint;
  space.available = available;
  GLAY_Error e{};
  EXPECT_EQ(glay__grid_size_tracks(glay_allocator_default(), t.data(), static_cast<uint32_t>(t.size()), items.data(),
                items.size(), &space, work, &e),
      expect);
  std::vector<int64_t> out;
  for (const auto & track : t) {
    out.push_back(track.base);
  }
  return out;
}

using Sizes = std::vector<int64_t>;

} // namespace

// A share that does not divide goes by each track's exact position, floored: in the stretch of auto tracks, in the space
// of a spanning item, in maximizing and in flexible tracks.
TEST(GridSizing, Remainders) {
  const std::vector<GLAY_GridTrack> three(3, auto_track());
  EXPECT_EQ(size_tracks(three, {}, GLAY_GRID_SIZE_AVAILABLE, 100), (Sizes{33, 33, 34}));
  EXPECT_EQ(size_tracks(three, {asks(0, 3, 101, 101)}, GLAY_GRID_SIZE_MIN_CONTENT), (Sizes{33, 34, 34}));
  const std::vector<GLAY_GridTrack> fixed(3, sized(GLAY_BREADTH_LENGTH, GLAY_BREADTH_LENGTH, 0, 1000));
  EXPECT_EQ(size_tracks(fixed, {}, GLAY_GRID_SIZE_AVAILABLE, 200), (Sizes{66, 67, 67}));
  const std::vector<GLAY_GridTrack> fr(3, sized(GLAY_BREADTH_AUTO, GLAY_BREADTH_FLEX, 0, 0, 1));
  EXPECT_EQ(size_tracks(fr, {}, GLAY_GRID_SIZE_AVAILABLE, 100), (Sizes{33, 33, 34}));
}

// 12.5.1: a track is frozen at its growth limit and the rest grow on; past every limit, only into tracks whose maximum is
// sized by content.
TEST(GridSizing, LimitsAndBeyond) {
  // An item of 10 in one track freezes it at 10 in the spanning item's share of 100; the other takes 90.
  const std::vector<GLAY_GridTrack> two(2, sized(GLAY_BREADTH_MIN_CONTENT, GLAY_BREADTH_MAX_CONTENT));
  EXPECT_EQ(size_tracks(two, {asks(0, 1, 10, 10), asks(0, 2, 30, 100)}, GLAY_GRID_SIZE_MAX_CONTENT), (Sizes{10, 90}));
  EXPECT_EQ(size_tracks(two, {asks(0, 1, 10, 10), asks(0, 2, 30, 100)}, GLAY_GRID_SIZE_MIN_CONTENT), (Sizes{10, 20}));
  // fit-content() takes no more than its argument from a spanning item; the other track takes what is left.
  std::vector<GLAY_GridTrack> fit = {sized(GLAY_BREADTH_AUTO, GLAY_BREADTH_MAX_CONTENT, 0, 40), auto_track()};
  fit[0].fit_content = true;
  EXPECT_EQ(size_tracks(fit, {asks(0, 2, 10, 300)}, GLAY_GRID_SIZE_MAX_CONTENT), (Sizes{40, 260}));
  // The automatic minimum spans no flexible track, and is within fixed maximums.
  GLAY_GridContribution word = asks(0, 2, 200, 200);
  word.automatic = true;
  word.floor = 5;
  const std::vector<GLAY_GridTrack> flex(2, sized(GLAY_BREADTH_AUTO, GLAY_BREADTH_FLEX, 0, 0, 1));
  EXPECT_EQ(size_tracks(flex, {word}, GLAY_GRID_SIZE_AVAILABLE, 50), (Sizes{25, 25}));
  const std::vector<GLAY_GridTrack> capped(2, sized(GLAY_BREADTH_AUTO, GLAY_BREADTH_LENGTH, 0, 30));
  EXPECT_EQ(size_tracks(capped, {word}, GLAY_GRID_SIZE_AVAILABLE, 0), (Sizes{30, 30}));
}

// Where browsers and CSS Grid 2's track sizing part for spanning items, the text is followed.
TEST(GridSizing, SpanningItemsFollowTheText) {
  // Under a max-content constraint auto minimums are raised by limited max-content contributions: 60 more, equally.
  const std::vector<GLAY_GridTrack> autos(2, auto_track());
  EXPECT_EQ(size_tracks(autos, {asks(1, 1, 20, 80), asks(0, 2, 20, 80)}, GLAY_GRID_SIZE_MAX_CONTENT), (Sizes{30, 80}));
  // Space past the affected track's limit goes to the track that is not affected, which keeps none of it.
  const std::vector<GLAY_GridTrack> mixed = {
      sized(GLAY_BREADTH_MIN_CONTENT, GLAY_BREADTH_MIN_CONTENT), sized(GLAY_BREADTH_LENGTH, GLAY_BREADTH_LENGTH, 10, 100)};
  EXPECT_EQ(size_tracks(mixed, {asks(0, 1, 10, 10), asks(0, 2, 50, 50)}, GLAY_GRID_SIZE_MIN_CONTENT), (Sizes{10, 10}));
}

// 12.7: flex factors summing to less than one leave space; a track whose base is larger than its share is taken out.
TEST(GridSizing, FlexibleTracks) {
  const uint8_t a = GLAY_BREADTH_AUTO, f = GLAY_BREADTH_FLEX;
  EXPECT_EQ(size_tracks({sized(a, f, 0, 0, 0.25), sized(a, f, 0, 0, 0.25)}, {}, GLAY_GRID_SIZE_AVAILABLE, 400),
      (Sizes{100, 100}));
  EXPECT_EQ(size_tracks({sized(a, f, 0, 0, 1), sized(a, f, 0, 0, 1)}, {asks(0, 1, 300, 300)}, GLAY_GRID_SIZE_AVAILABLE, 400),
      (Sizes{300, 100}));
  // Under a max-content constraint the largest share any track or item needs.
  EXPECT_EQ(size_tracks({sized(a, f, 0, 0, 1), sized(a, f, 0, 0, 3)}, {asks(0, 1, 80, 80), asks(1, 1, 60, 60)},
                GLAY_GRID_SIZE_MAX_CONTENT),
      (Sizes{80, 240}));
}

// The spans of distinct areas are bounded; items alike count once.
TEST(GridSizing, WorkLimit) {
  const std::vector<GLAY_GridTrack> t(100, auto_track());
  std::vector<GLAY_GridContribution> same(100000, asks(0, 100, 10, 10));
  size_tracks(t, same, GLAY_GRID_SIZE_MAX_CONTENT, 0, GLAY_OK, 100);
  std::vector<GLAY_GridContribution> distinct;
  for (uint32_t i = 0; i < 50; i++) {
    distinct.push_back(asks(i, 50, 10, 10));
  }
  size_tracks(t, distinct, GLAY_GRID_SIZE_MAX_CONTENT, 0, GLAY_ERR_LIMIT, 100);
}

// The columns from their items, then the rows from the items at those widths; an automatic height is the rows'.
TEST(Grid, ContentSizedTracks) {
  GridPage f("<div id=g class=g style='grid-template-columns:auto 1fr min-content'><div id=a>XX</div>"
             "<div id=b>XXXX XXXX XXXX XXXX</div><div id=c>X X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#a"), (Rect{0, 0, px(40), px(40)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(40), 0, px(240), px(40)}));
  EXPECT_EQ(f.at("#c"), (Rect{px(280), 0, px(20), px(40)}));
  EXPECT_EQ(f.at("#g"), (Rect{0, 0, px(300), px(40)}));
}

// A grid's min-content and max-content widths are its columns under each constraint.
TEST(Grid, IntrinsicWidths) {
  for (const auto & c : {std::pair<const char *, int>{"min-content", 120}, {"max-content", 180}}) {
    GridPage f("<div id=g class=g style='width:" + std::string(c.first) +
               ";grid-template-columns:auto auto'><div>XXXX XX</div><div>XX</div></div>");
    ASSERT_EQ(f.status, GLAY_OK);
    EXPECT_EQ(f.at("#g").w, px(c.second)) << c.first;
  }
}

// 7.2.1: a percentage row of a grid with an automatic height is `auto` while the height is found, then of that height.
TEST(Grid, PercentagesOfAnIndefiniteSize) {
  GridPage f("<div id=g class=g style='grid-template-rows:50% auto;grid-template-columns:100px'><div id=a>X</div>"
             "<div id=b>X<br>X<br>X</div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#g").h, px(80));
  EXPECT_EQ(f.at("#a").h, px(40));
  EXPECT_EQ(f.at("#b"), (Rect{0, px(40), px(100), px(60)}));
}

// Flexible rows of an automatic height are sized again against the height they gave, as browsers do.
TEST(Grid, FlexibleRowsOfAnIndefiniteSize) {
  GridPage f("<div id=g class=g style='grid-template-columns:100px;grid-template-rows:repeat(2,minmax(0,.4fr))'>"
             "<div id=a style='grid-row:2;height:100px'></div></div>"
             "<div id=h class=g style='grid-template-columns:100px;grid-template-rows:minmax(0,.5fr) minmax(10px,auto);"
             "min-height:100px;align-content:start'><div style='height:60px'></div><div id=b style='height:30px'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#g").h, px(80));
  EXPECT_EQ(f.at("#a").y, px(32));
  EXPECT_EQ(f.at("#h").h, px(100));
  EXPECT_EQ(f.at("#b").y, px(80 + 35));
}

// E2: nested grids cost in proportion to their depth, not twice as much a level.
TEST(Grid, NestedContainersAreLinearInTheirDepth) {
  // Fitted and baseline-aligned items are asked for their own sizes and baselines besides.
  for (const char * style : {"", "grid-template-columns:1fr auto", "grid-template-rows:1fr;min-height:400px",
           "justify-items:start", "justify-items:center;align-items:baseline", "justify-content:center;align-content:end"}) {
    uint64_t layouts[3], measures[3];
    for (int k = 0; k < 3; k++) {
      std::string body = "XX";
      for (int i = 0; i < 6 * (k + 1); i++) {
        body = std::string("<div class=g style='width:auto;") + style + "'>" + body + "</div>";
      }
      GridPage f(body);
      ASSERT_EQ(f.status, GLAY_OK);
      layouts[k] = glay_context_stats(f.cx.c).layouts;
      measures[k] = glay_context_stats(f.cx.c).measures;
    }
    printf("[%s] layouts %llu %llu %llu measures %llu %llu %llu\n", style, (unsigned long long)layouts[0],
        (unsigned long long)layouts[1], (unsigned long long)layouts[2], (unsigned long long)measures[0],
        (unsigned long long)measures[1], (unsigned long long)measures[2]);
    EXPECT_EQ(layouts[2] - layouts[1], layouts[1] - layouts[0]) << style;
    EXPECT_EQ(measures[2] - measures[1], measures[1] - measures[0]) << style;
  }
}

// Where every level lays its items out at a size they did not have (a taller sibling, a percentage below the nest, a
// nest in a flexible row), each box keeps what it was asked before and the cost stays within the square of the depth.
TEST(Grid, NestedContainersAreNotExponential) {
  for (int shape = 0; shape < 5; shape++) {
    const int depth = 12;
    std::string body = shape == 1 ? "<div style='height:50%'></div>" : "XX";
    for (int i = 0; i < depth; i++) {
      const std::string size = std::to_string(30 * (i + 2));
      if (shape == 2) {
        body = "<div class=g style='width:auto;grid-template-rows:" + size + "px;grid-template-columns:auto'>" + body + "</div>";
      }
      else if (shape == 3) {
        body = std::string("<div style='display:") + (i % 2 ? "flex" : "grid;grid-template-columns:auto auto") + "'><div style='height:" +
               size + "px'></div>" + body + "</div>";
      }
      else if (shape == 4) {
        body = "<div class=g style='width:auto;grid-template-columns:auto auto;justify-items:start;align-items:baseline'>"
               "<div style='font-size:" + std::to_string(20 + i) + "px'>X</div>" + body + "</div>";
      }
      else {
        body = "<div class=g style='width:auto;grid-template-columns:auto auto'><div style='height:" + size + "px'></div>" +
               body + "</div>";
      }
    }
    GridPage f(body);
    ASSERT_EQ(f.status, GLAY_OK);
    const uint64_t layouts = glay_context_stats(f.cx.c).layouts, measures = glay_context_stats(f.cx.c).measures;
    printf("shape %d: layouts %llu measures %llu\n", shape, (unsigned long long)layouts, (unsigned long long)measures);
    EXPECT_LE(layouts, 4u * depth * depth) << shape;
    EXPECT_LE(measures, 4u * depth * depth) << shape;
  }
}

// 7.2.3.2, a grid measured for its contribution: the repetitions fill its `width` held by `max-width`, less padding
// and border under border-box.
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
  // A percentage is of the containing block where the measure knows it, and none where it is cyclic.
  GridPage f("<div style='width:600px'><div id=d style='display:grid;grid-template-columns:repeat(auto-fill,100px);"
             "grid-auto-rows:10px;width:max-content;max-width:50%'><div id=d0 style='grid-column:-2'></div></div>"
             "<div style='display:inline-block'><div id=a style='display:grid;grid-template-columns:repeat(auto-fill,100px);"
             "grid-auto-rows:10px;max-width:50%'><div id=a0 style='grid-column:-2'></div></div></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty()) << f.cx.refused.features[0];
  EXPECT_EQ(f.at("#d").w, px(300));
  EXPECT_EQ(f.at("#d0").x, px(200));
  EXPECT_EQ(f.at("#a").w, px(50));
  EXPECT_EQ(f.at("#a0").w, px(100));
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

const char * const kSubgrid = ".c,.r{display:grid} .c{grid-template-columns:subgrid} .r{grid-template-rows:subgrid}";

// E4: a subgrid's items size its parent's tracks through one answer a level, so nesting costs in proportion to its depth.
TEST(Subgrid, NestingIsLinearInItsDepth) {
  const char * both = "grid-template:subgrid/subgrid;grid-area:1/1/-1/-1", * columns = "grid-template-columns:subgrid;grid-column:1/-1",
             * rows = "grid-template-rows:subgrid;grid-row:1/-1";
  const struct {
    const char * style[2];
  } shapes[] = {{{both, both}}, {{columns, columns}}, {{rows, rows}}, {{columns, both}}, {{columns, rows}}, {{both, rows}},
      {{"writing-mode:vertical-rl;grid-template:subgrid/subgrid;grid-area:1/1/-1/-1", "writing-mode:horizontal-tb;grid-template:subgrid/subgrid;grid-area:1/1/-1/-1"}},
      {{"padding:1px;gap:3px;align-items:baseline;grid-template:subgrid/subgrid;grid-area:1/1/-1/-1", "gap:7px;grid-template:subgrid/subgrid;grid-area:1/1/-1/-1"}}};
  for (size_t s = 0; s < sizeof shapes / sizeof *shapes; s++) {
    uint64_t layouts[3], measures[3];
    for (int k = 0; k < 3; k++) {
      std::string body = "<div>XX X</div><div>X</div><div>XX</div>";
      for (int i = 0; i < 6 * (k + 1); i++) {
        body = std::string("<div style='display:grid;") + shapes[s].style[i % 2] + "'>" + body + "<div>XX X</div></div>";
      }
      GridPage f("<div class=g style='width:auto;grid-template:auto auto/auto auto'>" + body + "</div>");
      ASSERT_EQ(f.status, GLAY_OK);
      EXPECT_TRUE(f.cx.refused.features.empty());
      layouts[k] = glay_context_stats(f.cx.c).layouts;
      measures[k] = glay_context_stats(f.cx.c).measures;
    }
    printf("subgrid %zu: layouts %llu %llu %llu measures %llu %llu %llu\n", s, (unsigned long long)layouts[0],
        (unsigned long long)layouts[1], (unsigned long long)layouts[2], (unsigned long long)measures[0],
        (unsigned long long)measures[1], (unsigned long long)measures[2]);
    EXPECT_EQ(layouts[2] - layouts[1], layouts[1] - layouts[0]) << s;
    EXPECT_EQ(measures[2] - measures[1], measures[1] - measures[0]) << s;
  }
}

// CSS Grid 2, #subgrid-indexing, #subgrid-line-name-inheritance, #subgrid-area-inheritance, #subgrid-implicit: a
// subgrid's lines are its own, with the parent's names beside its own, areas clipped to it, and no implicit tracks.
TEST(Subgrid, LinesNamesAndAreas) {
  GridPage f("<div class=g style='grid-template-columns:repeat(6,40px)'><div class=c style='grid-area:1/2/2/6'>"
             "<div id=a style='grid-area:1/4'></div><div id=b style='grid-area:1/7'></div>"
             "<div id=k style='grid-area:2/-9/3/-8'></div><div id=c style='grid-area:1/2/2/9'></div><div id=d style='grid-area:1/1/2/-1'></div></div></div>"
             "<div class=g style='grid-template-columns:[x] 40px [a] 50px [b] 60px [c] 70px [d]'>"
             "<div class=c style='grid-area:1/a/2/d;grid-template-columns:subgrid [q] repeat(auto-fill,[r]) [s]'>"
             "<div id=e style='grid-area:1/b/2/d'></div><div id=f style='grid-area:1/r 2'></div>"
             "<div id=h style='grid-area:1/q/2/s'></div></div></div>"
             "<div class=g style=\"grid-template:'a a b' 20px 'd d b' 20px/40px 50px 60px\"><div class='c r' style='grid-area:1/2/3/4'>"
             "<div id=i style='grid-area:a'></div><div id=j style='grid-area:b'></div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty());
  const struct {
    const char * id;
    int x, w;
  } want[] = {{"#a", 160, 40}, {"#b", 160, 40}, {"#k", 40, 40}, {"#c", 80, 120}, {"#d", 40, 160}, {"#e", 90, 130}, {"#f", 150, 70},
      {"#h", 40, 180}, {"#i", 40, 50}, {"#j", 90, 60}};
  for (const auto & w : want) {
    EXPECT_EQ(f.at(w.id).x, px(w.x)) << w.id;
    EXPECT_EQ(f.at(w.id).w, px(w.w)) << w.id;
  }
}

// #subgrid-span: with no span of its own a subgrid takes the tracks its line names make, less one, and at least one. Both
// pinned browsers take one whatever its names; the text is followed.
TEST(Subgrid, AutomaticSpan) {
  GridPage f("<div class=g style='grid-template-columns:repeat(8,30px)'>"
             "<div id=a class=c style='grid-template-columns:subgrid [a] [b] [c]'></div><div id=b class=c></div>"
             "<div id=c class=c style='grid-template-columns:subgrid [a] repeat(auto-fill,[b]) [c] [d]'></div>"
             "<div id=d class=c style='grid-template-columns:subgrid repeat(2,[a] [b]);grid-column:auto/9'></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").w, px(60));
  EXPECT_EQ(f.at("#b").w, px(30));
  EXPECT_EQ(f.at("#c").w, px(60));
  EXPECT_EQ(f.at("#d"), (Rect{px(150), 0, px(90), 0}));
}

// #subgrid-gaps and #subgrid-margins: a subgrid's own gutter is centered in its parent's as that was laid out, its edges
// move what is beside them, and it fills its area whatever its sizes and alignment say.
TEST(Subgrid, GapsAndEdges) {
  GridPage f("<div class=g style='grid-template-columns:repeat(4,50px);gap:10px'><div id=s class=c style='grid-column:1/-1;"
             "column-gap:30px;margin:0 1px 0 2px;border:solid;border-width:0 3px 0 4px;padding:0 5px 0 6px;width:9px;justify-self:end'>"
             "<div id=a></div><div id=b></div><div></div><div id=d></div></div></div>"
             "<div class=g style='width:290px;grid-template-columns:repeat(4,50px);justify-content:space-between'>"
             "<div class=c style='grid-column:1/-1;column-gap:20px'><div id=e></div><div id=h></div></div></div>"
             "<div class=g style='grid-template-columns:repeat(4,50px);column-gap:10px'><div class=c style='grid-column:1/4;"
             "column-gap:20px;padding:0 5px'><div class=c style='grid-column:1/4;padding:0 3px'><div id=i></div><div id=j></div></div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#s"), (Rect{px(2), 0, px(227), 0}));
  EXPECT_EQ(f.at("#a"), (Rect{px(12), 0, px(28), 0}));
  EXPECT_EQ(f.at("#b"), (Rect{px(70), 0, px(30), 0}));
  EXPECT_EQ(f.at("#d"), (Rect{px(190), 0, px(31), 0}));
  EXPECT_EQ(f.at("#e").w, px(50 + 5));
  EXPECT_EQ(f.at("#h"), (Rect{px(80 - 5), 0, px(60), 0}));
  EXPECT_EQ(f.at("#i"), (Rect{px(8), 0, px(37), 0}));
  EXPECT_EQ(f.at("#j"), (Rect{px(65), 0, px(40), 0}));
}

// #subgrid-item-contribution: the tracks are sized by the items of subgrids however deep, with the edges on the way.
TEST(Subgrid, ItemsSizeTheTracks) {
  GridPage f("<div class=g style='grid-template-columns:auto auto auto;justify-content:start;column-gap:10px'>"
             "<div id=s class=c style='grid-column:1/-1;column-gap:30px'><div class=c style='grid-column:2/4;padding:0 7px;column-gap:20px'>"
             "<div id=a>XX</div><div id=b>XXX</div></div><div id=c>XX</div></div></div>"
             "<div id=h class=g style='grid-template-rows:auto auto;grid-template-columns:100px 60px'><div class=r style='grid-row:1/3;"
             "row-gap:6px;padding:3px 0 5px'><div id=d>X X X X X X</div><div id=e>X</div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#s").w, px(204));
  EXPECT_EQ(f.at("#a"), (Rect{px(77), 0, px(40), px(20)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(137), 0, px(60), px(20)}));
  EXPECT_EQ(f.at("#c").w, px(40));
  EXPECT_EQ(f.at("#d").h, px(40));
  EXPECT_EQ(f.at("#e").h, px(20));
  EXPECT_EQ(f.at("#h").h, px(3 + 40 + 6 + 20 + 5));
}

// A subgrid's edges each size the outer track there, with or without items in it, as every browser has it and the working
// group resolved (csswg-drafts issue 7465, whose examples come first; the text gives them to the nearest items). Inside another subgrid an edge has that one's edge or half its gutter difference added.
TEST(Subgrid, EdgesSizeTheOuterTracks) {
  const struct {
    const char * grid, * sub, * inside;
    int want[4];
  } cases[] = {
      {"auto auto auto", "PAD:90px 10px", "<i style='grid-AXIS:2;SIZE:100px'></i>", {90, 100, 10}},
      {"0px auto 0px", "PAD:90px 10px", "<i style='grid-AXIS:2;SIZE:100px'></i>", {0, 100, 0}},
      {"10px auto", "PAD:50px 0", "<i style='grid-AXIS:2;SIZE:50px'></i>", {10, 50}},
      {"auto auto auto auto", "PAD:20px 10px", "<i style='grid-AXIS:2/4;SIZE:40px'></i><i style='grid-AXIS:3;SIZE:60px'></i>", {20, 0, 60, 10}},
      {"auto auto auto", "PAD:20px 10px", "", {20, 0, 10}},
      {"auto auto", "PAD:20px 10px;grid-AXIS:2", "", {0, 30}},
      {"auto auto auto", "PAD:4px 0;MARGIN:-10px 6px", "", {0, 0, 6}},
      {"minmax(0,auto) 20px fit-content(5px)", "PAD:20px 10px", "", {0, 20, 10}},
      {"auto auto auto;gap:10px", "gap:30px;PAD:20px 10px", "", {20, 0, 10}},
      {"auto auto auto auto", "PAD:20px 10px", "<b style='grid-AXIS:2/4;PAD:5px 7px'></b>", {20, 5, 7, 10}},
      {"auto auto auto", "PAD:20px 10px", "<b style='grid-AXIS:1/4;PAD:5px 7px'></b>", {25, 0, 17}},
      {"auto auto auto", "PAD:20px 10px", "<b style='grid-AXIS:2;PAD:5px 7px'></b>", {20, 12, 10}},
      {"auto auto auto auto;gap:10px", "gap:20px;PAD:20px 10px", "<b style='grid-AXIS:2/4;gap:40px;PAD:5px 7px'></b>", {20, 10, 12, 10}},
      {"auto auto auto auto;gap:10px", "gap:20px;PAD:20px 10px", "<b style='grid-AXIS:1/3;gap:40px;PAD:5px 7px'></b>", {25, 12, 0, 10}},
      {"auto auto auto;gap:10px", "gap:40px;PAD:20px 10px", "<b style='grid-AXIS:1;gap:80px;PAD:5px 7px'></b>", {47, 0, 10}},
      {"auto auto auto auto;gap:10px", "gap:20px;PAD:20px 10px", "<b style='grid-AXIS:2/4;gap:40px;PAD:5px 7px;direction:rtl'></b>",
          {20, 12, 10, 10}},
  };
  const auto with = [](std::string s, bool rows) {
    const struct {
      const char * from, * to[2];
    } words[] = {{"AXIS", {"column", "row"}}, {"PAD", {"padding-inline", "padding-block"}}, {"MARGIN", {"margin-inline", "margin-block"}},
        {"SIZE", {"inline-size", "block-size"}}};
    for (const auto & w : words) {
      for (size_t at; (at = s.find(w.from)) != std::string::npos;) {
        s.replace(at, std::strlen(w.from), w.to[rows]);
      }
    }
    return s;
  };
  for (const auto & c : cases) {
    for (const char * flow : {"", "direction:rtl", "writing-mode:vertical-rl", "writing-mode:vertical-lr"}) {
      for (bool rows : {false, true}) {
        if (std::strstr(c.inside, "rtl") && (rows || std::strstr(flow, "rtl"))) {
          continue; /* (`direction` turns the inline axis, and nothing in a grid that has it) */
        }
        std::string body = "<div class=g style='justify-content:start;align-content:start;" + std::string(flow) + ";grid-template-" +
                           (rows ? "rows:" : "columns:") + c.grid + "'><b id=s style='grid-AXIS:1/-1;" + c.sub + "'>" + c.inside + "</b>";
        const int count = 1 + (int)std::count(c.grid, c.grid + std::strlen(c.grid), ' ');
        for (int n = 0; n < count; n++) {
          body += "<i id=t" + std::to_string(n) + " style='grid-AXIS:" + std::to_string(n + 1) + ";grid-" + (rows ? "column" : "row") + ":2'></i>";
        }
        GridPage f(with(body + "</div>", rows), std::string("b{display:grid;grid-template-") + (rows ? "rows" : "columns") + ":subgrid} i{display:block}");
        ASSERT_EQ(f.status, GLAY_OK);
        for (int t = 0; t < count; t++) {
          const Rect r = f.at(("#t" + std::to_string(t)).c_str());
          EXPECT_EQ(rows ? r.h : r.w, px(c.want[t])) << c.grid << " | " << c.sub << " | " << c.inside << " | " << flow
                                                    << (rows ? " rows " : " columns ") << t;
        }
      }
    }
  }
}

// #row-align: the items of a subgrid share the baseline groups of the rows with those of the parent and of its other
// subgrids.
TEST(Subgrid, SharedBaselines) {
  GridPage f("<div class=g style='grid-template-rows:auto auto;grid-template-columns:100px 100px 100px;align-items:baseline'>"
             "<div class=r style='grid-row:1/3;align-items:baseline'><div id=a style='font-size:40px'>X</div><div>X</div></div>"
             "<div id=b>X</div><div id=c style='padding-top:30px'>X</div></div>"
             "<div class=g style='grid-template-rows:auto auto;grid-template-columns:100px 100px'><div class=r style='grid-row:1/3'>"
             "<div id=d style='align-content:baseline;padding-top:10px'><div id=e>X</div></div><div></div></div>"
             "<div style='align-content:baseline;font-size:40px'>X</div></div>"
             "<div class=g style='grid-template-rows:auto auto;grid-template-columns:100px 100px;align-items:baseline'><div id=h>X</div>"
             "<div id=s class=r style='grid-row:1/3;align-items:baseline'><div style='font-size:40px;padding-top:5px'>X</div><div>X</div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").y, px(14));
  EXPECT_EQ(f.at("#b").y, px(30));
  EXPECT_EQ(f.at("#c").y, 0);
  EXPECT_EQ(f.at("#e").y - f.at("#d").y, px(16));
  EXPECT_EQ(f.at("#h").y - f.at("#s").y, px(21)); // the subgrid's item leads the group
}

// A subgrid whose own axes run the other way, or across its parent's, has the same tracks from its own sides.
TEST(Subgrid, OtherDirections) {
  GridPage f("<div class=g style='grid-template-columns:30px 40px 50px 60px;gap:5px'><div class=c style='grid-column:1/4;"
             "direction:rtl;padding:0 2px 0 7px'><div id=a>X</div><div>X</div><div id=c>X</div></div></div>"
             "<div class=g style='grid-template:auto auto/auto auto;justify-content:start'><div class='c r' style='grid-area:1/1/3/3;"
             "writing-mode:vertical-rl'><div>XX</div><div>XXX</div><div>XXXX</div><div>X</div></div><div id=t style='grid-area:1/1'></div>"
             "<div id=u style='grid-area:2/2'></div></div>"
             "<div class=g style='grid-template-columns:[a] 30px [b] 40px [c] 50px [d]'><div class=c style='grid-column:1/4;direction:rtl'>"
             "<div id=v style='grid-column:b'></div><div id=w style='grid-column:c'></div></div></div>"
             "<div class=g style='grid-template-columns:50px 50px'><div class=c style='grid-column:1/3;column-gap:0.015625px'><div></div>"
             "<div id=x></div></div><div class=c style='grid-column:1/3;column-gap:0.015625px;direction:rtl'><div id=y></div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty());
  EXPECT_EQ(f.at("#a").w, px(48));
  EXPECT_EQ(f.at("#c").w, px(23));
  EXPECT_EQ(f.at("#t").w, px(20));
  EXPECT_EQ(f.at("#t").h, px(80));
  EXPECT_EQ(f.at("#u").h, px(60));
  EXPECT_EQ(f.at("#v").w, px(30));
  EXPECT_EQ(f.at("#w").w, px(40));
  EXPECT_EQ(f.at("#x").w, f.at("#y").w); // the odd unit of a gutter is on the same side whichever way the subgrid runs
}

// What a parent tells its subgrid is part of what the subgrid's layout is kept by: an edit that moves a line's name alone,
// no size, lays the subgrid out again.
TEST(Subgrid, FollowsItsParentsEdits) {
  GridPage f("<div id=g class=g style='grid-template-columns:[a] 40px 40px'><div class=c style='grid-column:1/3'><div id=a style="
             "'grid-column:a'>X</div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").x, 0);
  const char * styles[] = {"grid-template-columns:40px [a] 40px", "grid-template-columns:[a] 40px 40px"};
  for (int i = 0; i < 2; i++) {
    ASSERT_EQ(gmark_tree_element_set_attribute(f.p.el("#g"), nullptr, nullptr, "style", styles[i], std::strlen(styles[i])), GMARK_TREE_OK);
    f.p.sync();
    const GLAY_Change change = {f.p.el("#g"), GLAY_CHANGE_STYLE};
    ASSERT_EQ(glay_context_changed(f.cx.c, &change, 1, nullptr), GLAY_OK);
    GLAY_Environment env = viewport();
    glay_layout_result_unref(f.result);
    f.result = nullptr;
    ASSERT_EQ(glay_context_layout(f.cx.c, &env, &f.result, nullptr), GLAY_OK);
    f.rects.clear();
    f.collect(glay_layout_result_fragment(f.result), 0, 0);
    EXPECT_EQ(f.at("#a").x, i ? 0 : px(40)) << styles[i];
  }
}

// #subgrid-listing: with no parent grid, or made an independent formatting context, an axis has no tracks of another's.
TEST(Subgrid, WhereItCannotBe) {
  for (const char * style : {"contain:layout", "contain:paint", "container-type:inline-size", "position:absolute"}) {
    GridPage f(std::string("<div class=g style='position:relative;grid-template-columns:repeat(4,40px)'><div class=c style='width:120px;"
                           "grid-column:1/4;") + style + "'><div id=a>X</div></div></div>", kSubgrid);
    ASSERT_EQ(f.status, GLAY_OK);
    EXPECT_TRUE(f.cx.refused.features.empty()) << style;
    EXPECT_EQ(f.at("#a").w, px(120)) << style;
  }
  for (const char * style : {"contain:size", "contain:style", "overflow:hidden"}) {
    GridPage f(std::string("<div class=g style='grid-template-columns:repeat(4,40px)'><div class=c style='grid-column:1/4;") +
                   style + "'><div id=a>X</div></div></div>", kSubgrid);
    ASSERT_EQ(f.status, GLAY_OK);
    EXPECT_EQ(f.at("#a").w, px(40)) << style;
  }
  GridPage f("<div class='c r'><div id=a>X</div></div><div class=g><div><div class=c><div id=b>X</div></div></div></div>", kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_TRUE(f.cx.refused.features.empty());
  EXPECT_EQ(f.at("#b").w, px(300));
}

// #abspos: an absolutely positioned box names a subgrid's lines, and its padding edges for `auto`.
TEST(Subgrid, AbsolutelyPositionedBoxes) {
  GridPage f("<div class=g style='grid-template-columns:repeat(4,40px);gap:6px'><div class=c style='grid-column:2/5;column-gap:10px;"
             "position:relative;padding:3px'><div id=a style='position:absolute;inset:0;grid-column:2/3'></div>"
             "<div id=b style='position:absolute;inset:0;grid-column:1/-1'></div>"
             "<div id=c style='position:absolute;inset:0;grid-column:2/auto'></div><div style='height:20px'></div></div></div>",
      kSubgrid);
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a"), (Rect{px(94), 0, px(36), px(26)}));
  EXPECT_EQ(f.at("#b"), (Rect{px(49), 0, px(126), px(26)}));
  EXPECT_EQ(f.at("#c"), (Rect{px(94), 0, px(84), px(26)}));
}

// A nest over many tracks stops at the cell limit, and many subgrids each cost what their items do.
TEST(Subgrid, HostileNests) {
  std::string body = "<div>X</div>";
  for (int i = 0; i < 30; i++) {
    body = "<div class='c r' style='grid-area:1/1/-1/-1'>" + body + "</div>";
  }
  GridPage deep("<div class=g style='grid-template-columns:repeat(60000,1px);grid-template-rows:10px'>" + body + "</div>", kSubgrid);
  EXPECT_EQ(deep.status, GLAY_ERR_LIMIT);
  EXPECT_EQ(deep.field, "max_grid_cells");
  uint64_t boxes[2];
  for (int k = 0; k < 2; k++) {
    std::string row;
    for (int i = 0; i < 200 * (k + 1); i++) {
      row += "<div class=c style='grid-column:1/-1'><div>XX</div><div>X</div><div>XXX</div></div>";
    }
    GridPage f("<div id=g class=g style='width:auto;grid-template-columns:auto auto auto;justify-content:start'>" + row + "</div>", kSubgrid);
    ASSERT_EQ(f.status, GLAY_OK);
    boxes[k] = glay_context_stats(f.cx.c).layouts + glay_context_stats(f.cx.c).measures;
  }
  EXPECT_LE(boxes[1], 2 * boxes[0]);
}

// Memory running out anywhere in a nest of subgrids fails the layout and leaks nothing.
TEST(Subgrid, WithoutMemory) {
  struct Budget {
    long count = 0, fail_at = -1, live = 0;
    bool take() {
      return count++ != fail_at;
    }
    static void * m(void * c, size_t n) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::malloc(n ? n : 1) : nullptr;
      b->live += q != nullptr;
      return q;
    }
    static void * z(void * c, size_t n, size_t size) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
      b->live += q != nullptr;
      return q;
    }
    static void * r(void * c, void * old, size_t n) {
      Budget * b = static_cast<Budget *>(c);
      void * q = b->take() ? std::realloc(old, n ? n : 1) : nullptr;
      b->live += !old && q;
      return q;
    }
    static void f(void * c, void * q) {
      static_cast<Budget *>(c)->live -= q != nullptr;
      std::free(q);
    }
  };
  Page p("<div class=g style=\"grid-template:'a b' auto 'c b' auto/[x] auto auto;align-items:baseline;justify-items:baseline\">"
         "<div class='c r' style='grid-area:1/1/3/3;gap:3px;padding:1px'><div class=c style='grid-area:a/a/c/b;grid-template-columns:subgrid [y]'>"
         "<div style='align-self:baseline;justify-self:baseline'>X</div></div><div style='align-self:baseline'>XX</div>"
         "<div style='writing-mode:vertical-rl'>X</div></div><div>X</div></div>",
      "body{margin:0;font:20px/1 Ahem} .g{display:grid;width:300px}" + std::string(kSubgrid));
  long ooms = 0;
  bool done = false;
  for (long k = 0; k < 100000 && !done; k++) {
    Budget budget;
    budget.fail_at = k;
    GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.allocator = &a;
    GLAY_Context * c = nullptr;
    GLAY_Result made = glay_context_create(&o, &c, nullptr);
    if (made == GLAY_OK) {
      GLAY_LayoutResult * out = nullptr;
      GLAY_Environment e = viewport();
      GLAY_Error err{};
      made = glay_context_layout(c, &e, &out, &err);
      done = made == GLAY_OK && budget.count <= k;
      glay_layout_result_unref(out);
      glay_context_destroy(c);
    }
    if (made != GLAY_OK) {
      ASSERT_EQ(made, GLAY_ERR_OOM) << "allocation " << k;
      ooms++;
    }
    ASSERT_EQ(budget.live, 0) << "allocation " << k;
  }
  EXPECT_TRUE(done);
  EXPECT_GT(ooms, 200);
}

// A calculation of an integer is an integer in a computed value, one of a length's sign or of a container unit too, so none
// reaches a line, a span or a repeat() count.
TEST(Grid, CalculatedLinesSpansAndCounts) {
  GridPage f("<div class=g style='position:relative;grid-template-columns:repeat(calc(1 + sign(1em)),10px) repeat(calc(1 + 1),20px)'>"
             "<div id=a style='grid-column:calc(1 + sign(1em)) / span calc(4 / 2)'>X</div>"
             "<div id=b style='position:absolute;inset:0;grid-column:calc(2 + sign(1cqw)) / calc(-1 * 1)'></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").x, px(10));
  EXPECT_EQ(f.at("#a").w, px(30));
  EXPECT_EQ(f.at("#b").x, px(20));
  EXPECT_EQ(f.at("#b").w, px(40));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
// A negative margin on an inline box moves its border box and does not widen it.
TEST(Grid, NegativeMarginsOfInlineBoxesInAnItem) {
  GridPage f("<div class=g><div>Y<span id=a style='margin-left:-7px'>XX</span>Y<span id=b style='margin-right:-5px'>XX</span>"
             "<span id=c style='margin-right:-9px;padding-right:4px'>XX</span></div></div>");
  ASSERT_EQ(f.status, GLAY_OK);
  EXPECT_EQ(f.at("#a").x, px(13));
  EXPECT_EQ(f.at("#a").w, px(40));
  EXPECT_EQ(f.at("#b").w, px(40));
  EXPECT_EQ(f.at("#c").w, px(44));
}
