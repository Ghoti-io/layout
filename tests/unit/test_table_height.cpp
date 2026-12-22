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
// and CSS 2 17.5.3, the figure of CSS 2 that shows every alignment in one row, and random rows.

#include <gtest/gtest.h>

#include "../../src/flow/table_height.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

namespace {

GLAY_Unit px(double v) {
  GLAY_Unit u = glay_unit_zero();
  EXPECT_TRUE(glay_unit_from_px(v, &u, nullptr));
  return u;
}

struct Cell {
  char align; // b t m e
  double height, baseline = 0, content_end = 0, specified = 0;
  uint32_t rows = 1;
};

struct Table {
  std::vector<GLAY_TableCellHeight> cells;
  std::vector<GLAY_Unit> specified;
  std::vector<GLAY_TableRowHeight> rows;
  GLAY_TableGrid grid{};
  explicit Table(const std::vector<std::vector<Cell>> & source, const std::vector<double> & heights = {}) {
    std::vector<GLAY_TableRow> list;
    std::vector<GLAY_TableSpan> spans;
    for (const std::vector<Cell> & row : source) {
      list.push_back({static_cast<uint32_t>(row.size()), 0});
      for (const Cell & c : row) {
        spans.push_back({1, c.rows});
        GLAY_TableCellAlign align = c.align == 'b' ? GLAY_TABLE_ALIGN_BASELINE : c.align == 't' ? GLAY_TABLE_ALIGN_TOP :
            c.align == 'm' ? GLAY_TABLE_ALIGN_MIDDLE : GLAY_TABLE_ALIGN_BOTTOM;
        cells.push_back({align, px(c.height), px(c.baseline), px(c.content_end), px(c.specified)});
      }
    }
    for (double h : heights) {
      specified.push_back(px(h));
    }
    GLAY_TableGridInput in{};
    in.rows = list.data();
    in.row_count = list.size();
    in.cells = spans.data();
    in.cell_count = spans.size();
    in.max_cells = in.max_span = 100000;
    EXPECT_EQ(glay__table_grid(nullptr, &in, &grid, nullptr, nullptr), GLAY_OK);
    rows.resize(grid.rows);
    glay__table_row_heights(&grid, cells.data(), heights.empty() ? nullptr : specified.data(), rows.data());
  }
  Table(const Table &) = delete;
  ~Table() {
    glay__table_grid_free(nullptr, &grid);
  }
  double min(size_t y) const {
    return glay_unit_to_px(rows[y].min);
  }
  double shift(size_t i, double extent) const {
    return glay_unit_to_px(glay__table_cell_shift(&cells[i], &rows[grid.areas[i].row], px(extent)));
  }
  double baseline(uint32_t y, double extent) const {
    std::vector<GLAY_Unit> extents(cells.size(), px(extent));
    GLAY_Unit b = px(-1);
    bool found = glay__table_row_baseline(&grid, cells.data(), rows.data(), extents.data(), y, &b);
    EXPECT_EQ(found, glay_unit_to_px(b) >= 0);
    return glay_unit_to_px(b);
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
  EXPECT_EQ(u.min(0), 20);
  EXPECT_EQ(u.shift(0, 100), 10); // "aligned with the bottom of the last row it spans"
}

// "If a row doesn't have any cell that has vertical-align: baseline, the baseline of that row is the bottom content edge
// of the lowest cell in the row."
TEST(TableHeight, ARowWithoutABaseline) {
  Table t({{{'t', 30, 0, 25}, {'e', 50, 0, 45}}});
  EXPECT_EQ(t.baseline(0, 50), 45);
  EXPECT_EQ(t.baseline(0, 80), 75); // moved down with the bottom
  EXPECT_EQ(Table({{{'t', 30, 0, 25}}}).baseline(0, 80), 25);
  EXPECT_EQ(Table({{{'t', 30, 0, 25}, {'m', 10, 0, 5}}}).baseline(0, 80), 40);
  EXPECT_EQ(Table({{{'e', 50, 0, 45}, {'t', 30, 0, 25}}}).baseline(0, 80), 75);
  EXPECT_EQ(Table({{}}).baseline(0, 80), -1); // none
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

TEST(TableHeight, ExtremeHeights) {
  Table t({{{'b', 33554431, 33554431, 33554431, 33554431}, {'b', 33554431, 0}}}, {33554431});
  EXPECT_EQ(glay_unit_cmp(t.rows[0].min, glay_unit_max()), 0);
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
