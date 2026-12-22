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

// The heights and baselines of a table's rows (table_height.h): values worked by hand from the sentences of CSS Tables 3
// and CSS 2 17.5.3, the figure of CSS 2 that shows every alignment in one row, the heights two browsers gave the same
// tables, random tables, failed allocations, and what many spanning cells cost.

#include <gtest/gtest.h>

#include "../../src/flow/table_height.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct Heap {
  long calls = 0, live = 0, fail_at = -1;
  GLAY_Allocator a;
  Heap() : a{this, m, z, r, f} {
  }
  static void * m(void * c, size_t n) {
    Heap * h = static_cast<Heap *>(c);
    if (h->calls++ == h->fail_at) {
      return nullptr;
    }
    h->live++;
    return std::malloc(n);
  }
  static void * z(void * c, size_t n, size_t size) {
    void * p = m(c, n * size);
    return p ? std::memset(p, 0, n * size) : nullptr;
  }
  static void * r(void *, void *, size_t) {
    ADD_FAILURE() << "nothing is reallocated";
    return nullptr;
  }
  static void f(void * c, void * p) {
    static_cast<Heap *>(c)->live -= p != nullptr;
    std::free(p);
  }
};

GLAY_Unit px(double v) {
  GLAY_Unit u = glay_unit_zero();
  EXPECT_TRUE(glay_unit_from_px(v, &u, nullptr));
  return u;
}

GLAY_TableHeight height(const std::string & v) {
  if (v.empty()) {
    return {GLAY_TABLE_SIZE_AUTO, glay_unit_zero(), 0};
  }
  if (v.back() == '%') {
    return {GLAY_TABLE_SIZE_PERCENT, glay_unit_zero(), glay__table_percent(std::stod(v))};
  }
  return {GLAY_TABLE_SIZE_LENGTH, px(std::stod(v)), 0};
}

struct Cell {
  char align; // b t m e, and B for one at the baseline without content
  double height, baseline = 0, content_end = 0, specified = 0;
  uint32_t rows = 1;
  double content_start = 0;
};

struct Table {
  std::vector<GLAY_TableRow> list;
  std::vector<GLAY_TableSpan> spans;
  std::vector<GLAY_TableCellHeight> cells;
  std::vector<GLAY_TableHeight> specified;
  std::vector<GLAY_TableRowGroup> groups;
  std::vector<GLAY_TableRowHeight> rows;
  GLAY_TableGrid grid{};
  GLAY_TableHeightInput in{};
  GLAY_TableHeight own = height("");

  explicit Table(const std::vector<std::vector<Cell>> & source, const std::vector<double> & heights = {}) {
    for (const std::vector<Cell> & row : source) {
      list.push_back({static_cast<uint32_t>(row.size()), 0});
      for (const Cell & c : row) {
        spans.push_back({1, c.rows});
        GLAY_TableCellAlign align = c.align == 'b' || c.align == 'B' ? GLAY_TABLE_ALIGN_BASELINE : c.align == 't' ? GLAY_TABLE_ALIGN_TOP :
            c.align == 'm' ? GLAY_TABLE_ALIGN_MIDDLE : GLAY_TABLE_ALIGN_BOTTOM;
        cells.push_back({align, c.align == 'B', px(c.height), px(c.baseline), px(c.content_start), px(c.content_end),
            c.specified > 0 ? GLAY_TableHeight{GLAY_TABLE_SIZE_LENGTH, px(c.specified), 0} : height("")});
      }
    }
    for (double h : heights) {
      specified.push_back({GLAY_TABLE_SIZE_LENGTH, px(h), 0});
    }
    groups.push_back({static_cast<uint32_t>(list.size()), height("")});
    form();
    if (!heights.empty()) {
      in.rows = specified.data();
    }
    EXPECT_EQ(glay__table_row_heights(nullptr, &in, rows.data(), nullptr, nullptr), GLAY_OK);
  }

  // `table:200 s10 thead:50%[(tr:40)20:60 | 200x2 5]`: a table 200 high with a spacing of 10, a group of 50%, a row of 40
  // with a cell of 20 that asks for 60, and a row with a cell of 200 over two rows beside one of 5. All cells are at the
  // top. Words between the groups are the names of the probes' and tell nothing here.
  explicit Table(const char * text) {
    const std::string source = text;
    size_t at = source.find('['), from = 0;
    std::istringstream head(source.substr(0, source.rfind(' ', at)));
    std::string word;
    while (head >> word) {
      if (word[0] == 's') in.spacing = px(std::stod(word.substr(1)));
      else if (word.rfind("table:", 0) == 0) own = height(word.substr(6));
      else if (word != "table") ADD_FAILURE() << word;
    }
    for (; at != std::string::npos; from = source.find(']', at), at = source.find('[', from)) {
      size_t name = source.rfind(' ', at), colon = source.find(':', name);
      groups.push_back({0, height(colon < at ? source.substr(colon + 1, at - colon - 1) : "")});
      std::string body = source.substr(at + 1, source.find(']', at) - at - 1);
      if (body.empty()) {
        continue;
      }
      std::istringstream b(body + " |");
      auto row = [&] {
        list.push_back({0, static_cast<uint32_t>(groups.size() - 1)});
        specified.push_back(height(""));
        groups.back().rows++;
      };
      bool open = false;
      while (b >> word) {
        if (!open) {
          row();
          open = true;
        }
        if (word == "|") {
          open = false;
          continue;
        }
        if (word.rfind("(tr:", 0) == 0) {
          size_t end = word.find(')');
          specified.back() = height(word.substr(4, end - 4));
          word = word.substr(end + 1);
          if (word.empty()) {
            continue;
          }
        }
        size_t times = word.find('x');
        spans.push_back({1, times == std::string::npos ? 1 : static_cast<uint32_t>(std::stoul(word.substr(times + 1)))});
        word = word.substr(0, times);
        size_t asks = word.find(':');
        GLAY_Unit h = px(std::stod(word));
        cells.push_back({GLAY_TABLE_ALIGN_TOP, false, h, h, h, h, height(asks == std::string::npos ? "" : word.substr(asks + 1))});
        list.back().cells++;
      }
    }
    form();
    in.rows = specified.data();
    EXPECT_EQ(glay__table_row_heights(nullptr, &in, rows.data(), nullptr, nullptr), GLAY_OK);
    if (own.kind == GLAY_TABLE_SIZE_LENGTH) {
      glay__table_share_height(&in, own.length, rows.data());
    }
  }
  Table(const Table &) = delete;
  ~Table() {
    glay__table_grid_free(nullptr, &grid);
  }
  void form() {
    GLAY_TableGridInput g{};
    g.rows = list.data();
    g.row_count = list.size();
    g.cells = spans.data();
    g.cell_count = spans.size();
    g.max_cells = g.max_span = 100000;
    ASSERT_EQ(glay__table_grid(nullptr, &g, &grid, nullptr, nullptr), GLAY_OK);
    in.grid = &grid;
    in.cells = cells.data();
    in.groups = groups.data();
    in.group_count = groups.size();
    rows.resize(grid.rows);
  }
  double min(size_t y) const {
    return glay_unit_to_px(rows[y].height);
  }
  // "12.5 30": cut to two places.
  std::string heights() const {
    std::string all;
    for (const GLAY_TableRowHeight & r : rows) {
      char s[40];
      std::snprintf(s, sizeof s, "%.2f", static_cast<double>(static_cast<long>(glay_unit_to_px(r.height) * 100 + 1e-6)) / 100);
      std::string t = s;
      while (t.back() == '0') t.pop_back();
      if (t.back() == '.') t.pop_back();
      all += (all.empty() ? "" : " ") + t;
    }
    return all;
  }
  double shift(size_t i, double extent) const {
    return glay_unit_to_px(glay__table_cell_shift(&cells[i], &rows[grid.areas[i].row], px(extent)));
  }
  double baseline(uint32_t y, double extent) const {
    std::vector<GLAY_Unit> extents(cells.size(), px(extent));
    return glay_unit_to_px(glay__table_row_baseline(&grid, cells.data(), rows.data(), extents.data(), y).low);
  }
  double highest(uint32_t y, double extent) const {
    std::vector<GLAY_Unit> extents(cells.size(), px(extent));
    return glay_unit_to_px(glay__table_row_baseline(&grid, cells.data(), rows.data(), extents.data(), y).high);
  }
};

// "The maximum distance between the top of the cell box and the baseline over all cells that have vertical-align:
// baseline is used to set the baseline of the row."
TEST(TableHeight, BaselinesMeet) {
  Table t({{{'b', 20, 20}, {'b', 40, 10}}});
  EXPECT_EQ(t.baseline(0, 50), 20);
  EXPECT_EQ(t.shift(0, 50), 0);
  EXPECT_EQ(t.shift(1, 50), 10);
  EXPECT_EQ(t.min(0), 50); // 10 + 40
}

// CSS 2's figure: 1 and 2 at their baselines, 3 at the top, 4 at the bottom, 5 in the middle.
TEST(TableHeight, EveryAlignment) {
  Table t({{{'b', 30, 10}, {'b', 60, 40}, {'t', 50}, {'e', 20}, {'m', 20}}});
  EXPECT_EQ(t.min(0), 60);
  EXPECT_EQ(t.shift(0, 60), 30);
  EXPECT_EQ(t.shift(1, 60), 0);
  EXPECT_EQ(t.shift(2, 60), 0);
  EXPECT_EQ(t.shift(3, 60), 40);
  EXPECT_EQ(t.shift(4, 60), 20);
  // "the height of the row will be increased to the maximum of those cells, by lowering the bottom"
  EXPECT_EQ(Table({{{'b', 30, 10}, {'b', 60, 40}, {'e', 75}}}).min(0), 75);
  EXPECT_EQ(Table({{{'b', 30, 10}, {'b', 60, 40}, {'m', 76}}}).min(0), 76);
  EXPECT_EQ(Table({{{'t', 77}, {'b', 60, 40}}}).min(0), 77);
  EXPECT_EQ(t.shift(4, 61), 20.5);
}

// "The minimum height of a row is the maximum of" its own height, those of the cells that span it alone, and what they
// need. "Cell heights are considered auto" where they are aligned: 100 is not pushed down by the 30 of the baseline.
TEST(TableHeight, SpecifiedHeights) {
  EXPECT_EQ(Table({{{'t', 20}}}, {50}).min(0), 50);
  EXPECT_EQ(Table({{{'t', 60}}}, {50}).min(0), 60);
  EXPECT_EQ(Table({{{'b', 20, 10, 20, 100}, {'b', 45, 40}}}).min(0), 100);
  EXPECT_EQ(Table({{{'t', 20, 0, 0, 70, 2}}, {}}).min(0), 0); // spans two rows
  EXPECT_EQ(Table({{}}, {50}).min(0), 50);
  EXPECT_EQ(Table({{}}, {-5}).min(0), 0);
}

// "cells spanning multiple rows are considered having a height of 0px (but their correct baseline)", which is that of
// the first row they span.
TEST(TableHeight, CellsOfSeveralRows) {
  Table t({{{'b', 90, 60, 90, 0, 2}, {'b', 20, 20}}, {{'b', 50, 50}}});
  EXPECT_EQ(t.min(0), 60); // 40 + 20
  EXPECT_EQ(t.shift(1, 60), 40);
  EXPECT_EQ(t.baseline(0, 60), 60);
  EXPECT_EQ(t.min(1), 50);
  EXPECT_EQ(t.shift(2, 50), 0);
  Table u({{{'e', 90, 0, 0, 0, 2}, {'t', 20}}, {{'t', 30}}});
  EXPECT_EQ(u.min(0), 36); // 20 and 30 share the other 40
  EXPECT_EQ(u.shift(0, 100), 10); // "aligned with the bottom of the last row it spans"
}

// Not "the bottom content edge of the lowest cell in the row" where the content is, but of the stretched cell: probes e2
// t1 to t8, inline tables with a row of 60 and cells of 20 and 30, padded 5 or 15 and 25 below, at the top, in the middle
// and at the bottom, which both browsers place alike.
TEST(TableHeight, ARowWithoutABaseline) {
  for (char align : {'t', 'm', 'e', 'B'}) {
    EXPECT_EQ(Table({{{align, 20, 15, 15}}}).baseline(0, 60), 55) << align;
    EXPECT_EQ(Table({{{align, 30, 25, 25}}}).baseline(0, 60), 55) << align;
    EXPECT_EQ(Table({{{align, 35, 20, 20}}}).baseline(0, 60), 45) << align;
  }
  Table t({{{'t', 45, 30, 30, 0, 1, 12}, {'e', 35, 10, 10, 0, 1, 7}}}); // t8
  EXPECT_EQ(t.baseline(0, 60), 45);
  EXPECT_EQ(t.highest(0, 60), 7);
  EXPECT_EQ(Table({{{'e', 35, 10, 10}, {'t', 45, 30, 30}}}).baseline(0, 60), 45);
  // t10 and t11: a row without cells has it at its top, whatever its height.
  EXPECT_EQ(Table({{}}, {30}).baseline(0, 30), 0);
}

// A cell without content is not aligned at the baseline: probe e t1 and t2, a padding of 5 beside a baseline at 30.
// Chromium moves down a cell with a box of 10 and no line, as the text does; Firefox does not.
TEST(TableHeight, ACellWithoutContent) {
  Table t({{{'B', 10, 5, 5}, {'b', 30, 30, 30}}});
  EXPECT_EQ(t.baseline(0, 30), 30);
  EXPECT_EQ(t.shift(0, 30), 0);
  EXPECT_EQ(t.min(0), 30);
  EXPECT_EQ(Table({{{'b', 20, 15, 15}, {'b', 30, 30, 30}}}).min(0), 35);
  EXPECT_EQ(Table({{{'B', 60, 55, 55}, {'b', 30, 30, 30}}}).baseline(0, 60), 30); // t11: nor by a height of 50
  EXPECT_FALSE(Table({{{'B', 10, 5, 5}}}).rows[0].has_baseline);
}

// What is taller than its rows (they may be collapsed) stays at the top; a baseline below the box pushes the others.
TEST(TableHeight, OverflowAndBaselinesBelowTheBox) {
  Table t({{{'e', 50}, {'m', 50}, {'t', 50}}});
  EXPECT_EQ(t.shift(0, 20), 0);
  EXPECT_EQ(t.shift(1, 20), 0);
  EXPECT_EQ(t.shift(2, 20), 0);
  Table b({{{'b', 4, 18}, {'b', 20, 10}}});
  EXPECT_EQ(b.min(0), 28);
  EXPECT_EQ(b.shift(1, 28), 8);
  Table n({{{'b', 10, -4}}});
  EXPECT_EQ(glay_unit_to_px(n.rows[0].baseline), -4);
  EXPECT_EQ(n.min(0), 10);
}

// Random rows: no cell of one row sticks out at either end, baselines are on one line, and something fills the height.
TEST(TableHeight, RandomRows) {
  std::mt19937 rng(23);
  auto pick = [&](unsigned n) { return static_cast<double>(rng() % n); };
  for (int round = 0; round < 3000; round++) {
    std::vector<Cell> cells;
    for (double n = 1 + pick(6); n > 0; n--) {
      double h = pick(80);
      cells.push_back({"btme"[rng() % 4], h, pick(static_cast<unsigned>(h) + 1), h, rng() % 3 ? 0 : pick(90), 1});
    }
    double own = rng() % 3 ? 0 : pick(90);
    Table t({cells}, {own});
    const double height = t.min(0);
    bool filled = height == own;
    for (size_t i = 0; i < cells.size(); i++) {
      double at = t.shift(i, height);
      ASSERT_GE(at, 0);
      ASSERT_LE(at + cells[i].height, height);
      ASSERT_LE(cells[i].specified, height);
      filled |= at + cells[i].height == height || cells[i].specified == height;
      if (cells[i].align == 'b') {
        ASSERT_EQ(at + cells[i].baseline, t.baseline(0, height));
      }
    }
    ASSERT_TRUE(filled);
  }
}

struct Case {
  const char * table, * expected;
};

void check(const std::vector<Case> & cases) {
  for (const Case & c : cases) {
    EXPECT_EQ(Table(c.table).heights(), c.expected) << c.table;
  }
}

// The heights both browsers give these tables (within their own rounding): each is named by its probe, a page of mostly random
// tables of one kind and the number in it. One without a name is worked by hand. First what the rows ask for themselves.
TEST(TableHeight, Rows) {
  check({
      {"table tbody[(tr:80)10 | 10]", "80 10"},           // k3 t32: a row's length
      {"table tbody[10 | 0:50 | 10]", "10 50 10"},        // k3 t40: a cell's
      {"table tbody[60:50%x2 20 | 20 | 20]", "30 30 20"}, // one t51: a percentage has nothing to be of
      {"table tbody[20 | 30:50%]", "20 30"},
      {"table tbody[ | ]", "0 0"},
  });
}

// What a cell of several rows needs beyond them.
TEST(TableHeight, SpanningCells) {
  check({
      // In proportion to the heights of its rows.
      {"table tbody[50x2 10 | 30]", "12.5 37.5"},     // f t99
      {"table tbody[100x2 10 | 60]", "14.28 85.71"},  // g t30
      {"table s10 tbody[150x2 30 | 40]", "60 80"},    // l2 t37: less the spacing between
      {"table tbody[60:100x2 20 | 20]", "50 50"},     // one t54: its own length counts,
      {"table tbody[60:50%x2 20 | 20 | 20]", "30 30 20"}, // and its percentage does not, one t51
      // Not to a row with a length, nor to an empty one,
      {"table tbody[(tr:20)200x2 40 | 20]", "40 160"},        // g3 t97
      {"table tbody[150x2 40:30 | 20]", "40 110"},            // z2 t95
      {"table tbody[200x3 10:10 | 10 | ]", "10 190 0"},
      // unless there is no other,
      {"table tbody[200x3 | 10:10 | ]", "0 200 0"},           // one t11
      // and all to the last when all are empty.
      {"table tbody[200x2 | (tr:0)]", "0 200"},               // one t8
      {"table tbody[200x2 | (tr:10%)]", "0 200"},             // one t10
      {"table tbody[(tr:0)200x2 | ]", "0 200"},               // one t9
      // A cell inside another goes first, whichever is written first.
      {"table tbody[230x2 150x2 30 | 20]", "138 92"},         // g3 t77
      {"table tbody[90x3 | 60x2 10 | 20]", "0 30 60"},
      // Where they are apart: a percentage is no length and stands even beside one (the text and Chromium; Firefox has
      // 20 130, 10 140 and 20 180).
      {"table tbody[(tr:25%)150x2 20 | 40]", "50 100"},       // g2 t21
      {"table tbody[(tr:10%)150x2 10:10% | 20]", "50 100"},   // g3 t0
      {"table tbody[(tr:10%)200x2 20 | 60]", "50 150"},       // one t0
      // A length of 0 is a length (the text and Chromium; Firefox has 50 150).
      {"table tbody[(tr:0)200x2 20 | 60]", "20 180"},         // one t5
      // Rows in which other spanning cells begin have no advantage: Chromium has 60 20 80 50 and 0 125 75.
      {"table tbody[60 | 150x3 20 | 50x2 0 | 20]", "60 42.84 0 107.15"}, // f2 t81
      {"table tbody[200x3 0 | 150x2 50x2 20 | 20]", "0 100 100"},        // f2 t114
  });
}

// The height of a row group.
TEST(TableHeight, Groups) {
  check({
      {"table tbody:80[10 | 40]", "16 64"},                   // i t32
      {"table tbody:30[60 | (tr:80)0]", "60 80"},             // y t11: it is a minimum
      {"table s10 tbody:80[30 | (tr:10)30]", "40 30"},        // y3 t23: rows without a height first
      {"table tbody:50[20 | (tr:20)0 | 40]", "20 20 40"},
      {"table tbody:50[(tr:30)0 | (tr:10)0]", "37.5 12.5"},   // y2 t61: else all
      {"table tbody:80[(tr:50)0 | (tr:20)0]", "57.14 22.85"}, // y2 t90
      // Percentages come before both, of the group's own height with its spacing.
      {"table s10 tbody:80[(tr:50%)10 | (tr:0%)20:20]", "46.65 23.34"},
      {"table tbody:50[(tr:80%)30:30 | 0]", "40 10"},
      {"table:100 s10 tbody:50[(tr:20%)200x2 20 | (tr:20%)10] tbody[20]", "126.65 63.34 20"}, // l3 t2
      {"table tbody[30] tbody:50[(tr:10%)0]", "30 50"},       // i4 t79
      // Firefox leaves empty rows empty: 0 0, 80 0, 0 30, 64 20.
      {"table tbody:50[0 | 0]", "25 25"},                     // i t22
      {"table tbody:80[(tr:0)10 | 0]", "10 70"},              // y t101
      {"table tbody:30[(tr:0)0 | (tr:10)0]", "20 10"},        // y t44
      {"table s10 tbody:80[(tr:80%)0 | 20]", "50 20"},        // y3 t65
      // No rows, no height: the text and Firefox; Chromium has 75 more.
      {"table tbody[20] tbody:75[]", "20"},                   // one t29
  });
}

// The height of the table: its rows' percentages.
TEST(TableHeight, PercentagesInATable) {
  check({
      {"table:100 tbody[20 | 20:50%]", "50 50"},                        // one t44
      {"table:100 tbody[(tr:0%)0 | (tr:25%)0]", "75 25"},               // c3 t86: 0% is as auto
      {"table:300 tbody[(tr:0%)0 | (tr:10%)10]", "270 30"},             // c3 t4
      {"table:350 tbody[(tr:50%)60 | (tr:0%)0]", "175 175"},            // c3 t6
      {"table:200 tbody[(tr:80%)0:30 | (tr:25%)0:80]", "120 80"},       // x t123: 100% at most, in order
      {"table:300 tbody[(tr:10)0:80% | (tr:25%)10:80]", "220 80"},      // x t12
      {"table:400 tbody:50%[(tr:50%)10 | 10] tbody[10]", "100 100 200"}, // one t48: of the group's
      {"table:400 tbody:100[(tr:50%)10 | 10] tbody[10]", "50 50 300"},  // one t49
      {"table:350 tbody:20%[10] tbody:80%[40 | 0]", "70 280 0"},        // y5 t71
      {"table:100 tbody:80%[40] tbody:10%[20 | 0]", "80 20 0"},         // y5 t143
      // Too little for all: the text and Chromium; Firefox has 180 110 10.
      {"table:300 tbody[20:60% | 20:60% | 10]", "173.84 116.15 10"},    // one t45
      // Of the table less the spacing outside the groups: Chromium; Firefox has 35 35 and 216 54.
      {"table:100 s10 tbody[(tr:50%)20 | 0]", "40 30"},                 // l t31
      {"table:300 s10 tbody[(tr:80%)0 | 10]", "224 46"},                // l t105
      {"table:200 s10 tbody:20%[10:20%] tbody[40]", "34 136"},          // l3 t105
  });
}

// The rest of it.
TEST(TableHeight, TheRestOfATable) {
  check({
      {"table:200 tbody[60 | 30]", "133.32 66.67"},              // a t10: in proportion
      {"table:30 tbody[20 | 40]", "20 40"},                      // one t22: never less
      {"table:200 tbody[0 | 0]", "100 100"},                     // a t60: equally when all are empty
      {"table:350 tbody[0] tbody[0]", "175 175"},                // d t49
      {"table:350 tbody[20] tbody[40]", "116.65 233.34"},        // d t23: over all groups
      {"table:100 tbody[0 | 20 | 0 | 20]", "0 50 0 50"},         // a t0: and none to an empty one beside others
      {"table:200 s10 tbody[30 | 0 | 60]", "53.32 0 106.67"},    // l t74
      {"table:100 tbody[0 | (tr:80)0]", "20 80"},                // c2 t118: rows with a height keep it
      {"table:350 tbody[0:30 | 40]", "30 320"},                  // k t116
      {"table:200 tbody[(tr:20)20 | (tr:20)0]", "100 100"},      // b2 t39: unless all have one
      {"table:350 tbody[30] tbody:20[30]", "320 30"},            // i2 t73: and so do those of a group with one
      {"table:200 tbody[40] tbody:50[10]", "150 50"},            // y4 t103
      {"table:350 thead[20] tfoot[40]", "116.65 233.34"},        // e3 t5
      // A group without rows keeps a spacing.
      {"table:200 s10 tbody[20] tbody[]", "170"},                // eg t41
      {"table:200 s10 tbody[] tbody[20]", "170"},                // eg t42
      {"table:200 s10 tbody[20] tbody[] tbody[20]", "80 80"},    // eg t43
      // The text and Firefox, for header and footer rows as for others: Chromium has 10 250 20 20.
      {"table:300 thead[10] tbody[40] tfoot[20 | 20]", "33.32 133.32 66.67 66.67"}, // e2 t21
      {"table:350 thead[20] tbody[0]", "350 0"},                 // e t2: Chromium 20 330
      // Equally where every row has a height: Chromium has 123.1 76.9 and 70 280.
      {"table:200 tbody[(tr:80)0 | (tr:50)0]", "115 85"},        // b2 t45
      {"table:350 tbody[(tr:20)20 | (tr:80)0]", "145 205"},      // b2 t11
      // A height of 0 is as auto: Chromium has 10 290 and 90 10.
      {"table:300 tbody[(tr:0)10 | 0]", "300 0"},                // b t6
      {"table:100 tbody[60 | (tr:0%)10]", "85.7 14.29"},         // c t57
  });
}

// Baselines move the cells of row one, a spanning one too, and what it then asks for is its own height: probe sb.
TEST(TableHeight, SpanningCellsAtTheBaseline) {
  // t1: 60 over two rows with its baseline at its end, beside 20. The text and Chromium; Firefox has 20 50.
  EXPECT_EQ(Table({{{'b', 60, 60, 60, 0, 2}, {'b', 20, 20, 20}}, {{'b', 50, 50, 50}}}).heights(), "60 50");
  // t3 to t5: 100 with its baseline at 20, beside one at 60. It is moved down 40, and 100 is enough all the same.
  EXPECT_EQ(Table({{{'b', 100, 20, 100, 0, 2}, {'b', 60, 60, 60}}, {}}).heights(), "100 0");
  EXPECT_EQ(Table({{{'b', 100, 20, 100, 0, 2}, {'b', 60, 60, 60}}, {{'b', 50, 50, 50}}}).heights(), "60 50");
  EXPECT_EQ(Table({{{'b', 100, 20, 100, 0, 2}, {'b', 60, 60, 60}}, {{'b', 20, 20, 20}}}).heights(), "75 25");
  // Its first row reaches to its baseline, whatever is beside it (Chromium; Firefox has 20 80).
  EXPECT_EQ(Table({{{'b', 60, 50, 60, 0, 2}, {'t', 20, 20, 20}}, {{'b', 80, 80, 80}}}).heights(), "50 80");
}

// Random tables: no row is smaller than its cells and lengths ask for, a spanning cell fits, a group is as tall as its
// length, the rows with the spacing add up to the table's height unless they were taller, and no row shrinks for it.
TEST(TableHeight, RandomTables) {
  std::mt19937 rng(31);
  auto pick = [&](unsigned n) { return rng() % n; };
  auto any = [&](std::initializer_list<const char *> l) { return std::string(l.begin()[pick(static_cast<unsigned>(l.size()))]); };
  size_t spanning = 0, grown = 0, full = 0;
  for (int round = 0; round < 6000; round++) {
    std::string source = "s" + std::to_string(pick(3) * 7) + " ";
    for (unsigned g = 1 + pick(3); g; g--) {
      source += "tbody" + any({"", "", "", ":0", ":90", ":130", ":0%", ":30%", ":80%"}) + "[";
      for (unsigned y = pick(5); y; y--) {
        source += any({"", "", "", "(tr:0) ", "(tr:30) ", "(tr:0%) ", "(tr:25%) ", "(tr:70%) "});
        for (unsigned x = pick(4); x; x--) {
          source += std::to_string(pick(3) * pick(40)) + any({"", "", "", ":0", ":25", ":0%", ":33.3%"}) + any({"", "", "", "x2", "x3"}) + " ";
        }
        source += y > 1 ? "| " : "";
      }
      source += "] ";
    }
    SCOPED_TRACE(source);
    Table t(("table " + source).c_str());
    const int64_t spacing = glay_unit_to_raw(t.in.spacing);
    auto span = [&](const Table & of, size_t first, size_t count) {
      int64_t sum = count ? spacing * static_cast<int64_t>(count - 1) : 0;
      for (size_t y = first; y < first + count; y++) sum += glay_unit_to_raw(of.rows[y].height);
      return sum;
    };
    for (size_t i = 0; i < t.grid.cells; i++) {
      const GLAY_TableArea & at = t.grid.areas[i];
      ASSERT_GE(span(t, at.row, at.rows), glay_unit_to_raw(glay_unit_max_of(t.cells[i].height, t.cells[i].specified.length)));
      spanning += at.rows > 1;
    }
    size_t y = 0;
    for (const GLAY_TableRowGroup & g : t.groups) {
      if (g.rows) {
        ASSERT_GE(span(t, y, g.rows), glay_unit_to_raw(g.specified.length));
      }
      for (size_t end = y + g.rows; y < end; y++) {
        ASSERT_GE(glay_unit_cmp(t.rows[y].height, t.specified[y].length), 0);
      }
    }
    // A spacing is kept back for each group without rows.
    const int64_t natural = span(t, 0, t.rows.size()) + spacing * (2 + std::count_if(t.groups.begin(), t.groups.end(),
        [](const GLAY_TableRowGroup & g) { return !g.rows; }));
    for (int h : {0, 100, 333, 1000}) {
      Table u(("table:" + std::to_string(h) + " " + source).c_str());
      if (!t.rows.empty()) {
        ASSERT_EQ(span(u, 0, u.rows.size()) + natural - span(t, 0, t.rows.size()), std::max<int64_t>(natural, h * 64)) << h;
      }
      grown += natural < h * 64;
      full += natural >= h * 64;
      for (size_t k = 0; k < u.rows.size(); k++) {
        ASSERT_GE(glay_unit_cmp(u.rows[k].height, t.rows[k].height), 0) << h;
      }
    }
  }
  EXPECT_GT(spanning, 3000u);
  EXPECT_GT(grown, 3000u);
  EXPECT_GT(full, 3000u);
}

TEST(TableHeight, ExtremeHeights) {
  Table t({{{'b', 33554431, 33554431, 33554431, 33554431}, {'b', 33554431, 0}}}, {33554431});
  EXPECT_EQ(glay_unit_cmp(t.rows[0].height, glay_unit_max()), 0);
  Table u("table:33554431 s33554431 tbody:33554431[(tr:999999%)33554431x2 33554431:33554431 | (tr:999999%)] tbody:999999%[33554431x3 | 1 | 0]");
  Table v("table:33554431 tbody[0x2 | 0:50% | 0]");
  for (const Table * k : {&u, &v}) {
    for (const GLAY_TableRowHeight & r : k->rows) {
      EXPECT_GE(glay_unit_cmp(r.height, glay_unit_zero()), 0);
    }
  }
  for (GLAY_Unit h : {glay_unit_max(), glay_unit_min()}) {
    glay__table_share_height(&u.in, h, u.rows.data());
    EXPECT_GE(glay_unit_cmp(u.rows[0].height, glay_unit_zero()), 0);
  }
  Table none("table:100 s10 tbody:50[]");
  EXPECT_EQ(none.heights(), "");
}

TEST(TableHeight, EveryAllocationMayFail) {
  Table t("table tbody[100x2 10 | 20 | 90x2 | 5]");
  Heap whole;
  ASSERT_EQ(glay__table_row_heights(&whole.a, &t.in, t.rows.data(), nullptr, nullptr), GLAY_OK);
  EXPECT_EQ(whole.live, 0);
  ASSERT_EQ(whole.calls, 2);
  for (long i = 0; i < whole.calls; i++) {
    Heap h;
    h.fail_at = i;
    GLAY_Error e{};
    EXPECT_EQ(glay__table_row_heights(&h.a, &t.in, t.rows.data(), nullptr, &e), GLAY_ERR_OOM) << i;
    EXPECT_EQ(e.result, GLAY_ERR_OOM);
    EXPECT_EQ(h.live, 0) << i;
  }
}

// Many cells over the same rows cost what one does; and 1000 rows' work for each set of 1000 rows.
TEST(TableHeight, WhatSpansCost) {
  auto steps = [](uint32_t cells, uint32_t span, uint32_t rows) {
    std::vector<std::vector<Cell>> source(rows);
    for (uint32_t i = 0; i < cells; i++) {
      source[i % (rows - span + 1)].push_back({'t', static_cast<double>(i % 97) * 10, 0, 0, 0, span});
    }
    Table t(source);
    size_t n = 0;
    EXPECT_EQ(glay__table_row_heights(nullptr, &t.in, t.rows.data(), &n, nullptr), GLAY_OK);
    return n;
  };
  EXPECT_EQ(steps(20000, 1000, 1000), 20000u + 1000 + 1000);
  EXPECT_EQ(steps(2000, 1000, 2999), 2000u + 2999 + 2000 * 1000);
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
