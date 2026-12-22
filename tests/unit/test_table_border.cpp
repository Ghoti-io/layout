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

// The collapsed borders of a table (table_border.h): CSS 2's rules one by one and its two examples; what browsers paint
// at missing cells and where lines cross; and random tables with spans that overlap, against a table of slots that
// looks at every border at every place, with the pieces laid out to see that none overlap and no crossing is open.

#include <gtest/gtest.h>

#include "../../src/flow/table_border.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <tuple>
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
  static void * r(void * c, void * p, size_t n) {
    Heap * h = static_cast<Heap *>(c);
    if (h->calls++ == h->fail_at) {
      return nullptr;
    }
    h->live += p == nullptr;
    return std::realloc(p, n);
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

// "6s": the width and the first letters of the style; without a letter it is solid. Before it the sides: t r b l, or
// none for all. Several are divided by commas.
void set(GLAY_TableBorders & b, const std::string & text) {
  std::istringstream parts(text);
  std::string part;
  while (std::getline(parts, part, ',')) {
    size_t digits = part.find_first_of("0123456789"), end = part.find_first_not_of("0123456789.", digits);
    std::string sides = part.substr(0, digits), style = end == std::string::npos ? "solid" : part.substr(end);
    static const char * const names[] = {"none", "inset", "groove", "outset", "ridge", "dotted", "dashed", "solid", "double", "hidden"};
    GLAY_TableBorderStyle s = GLAY_TABLE_BORDER_NONE;
    for (int i = 0; i < 10; i++) {
      if (std::string(names[i]).compare(0, style.size(), style) == 0) {
        s = static_cast<GLAY_TableBorderStyle>(i);
      }
    }
    for (int i = 0; i < 4; i++) {
      if (sides.empty() || sides.find("trbl"[i]) != std::string::npos) {
        b.side[i] = {px(std::stod(part.substr(digits, end - digits))), s};
      }
    }
  }
}

struct Table {
  std::vector<GLAY_TableColumn> column_list;
  std::vector<GLAY_TableRow> row_list;
  std::vector<GLAY_TableSpan> spans;
  std::vector<GLAY_TableBorders> cells, rows, groups, columns, column_groups;
  std::vector<uint32_t> row_group, column_group;
  GLAY_TableGrid grid{};
  GLAY_TableBorderInput in{};
  GLAY_TableCollapsed out{};
  size_t steps = 0;

  // Rows are divided by `|` and row groups by `||`. A cell is `.` with, after `:`, its borders and, before it, its spans
  // as `2x1` (columns by rows). A row's own borders are a word that begins with `R:`, its group's with `G:`; a column's
  // are words `C:`, and one that begins a new column group `K:` holds that group's and starts it.
  explicit Table(const std::string & text, const std::string & table = "") {
    set(in.table, table);
    std::istringstream words(text);
    std::string word;
    uint32_t group = GLAY_TABLE_NONE;
    groups.emplace_back();
    auto begin = [&] {
      row_list.push_back({0, static_cast<uint32_t>(groups.size())});
      rows.emplace_back();
      row_group.push_back(static_cast<uint32_t>(groups.size() - 1));
    };
    while (words >> word) {
      std::string borders = word.size() > 2 && word[1] == ':' ? word.substr(2) : "";
      if (word[0] == 'K') {
        column_groups.emplace_back();
        set(column_groups.back(), borders);
        group = static_cast<uint32_t>(column_groups.size() - 1);
      }
      else if (word[0] == 'C') {
        columns.emplace_back();
        set(columns.back(), borders);
        column_group.push_back(group);
        column_list.push_back({1, false});
      }
      else {
        if (row_list.empty()) {
          begin();
        }
        if (word == "||") {
          groups.emplace_back();
        }
        if (word[0] == '|') {
          begin();
        }
        else if (word[0] == 'R') {
          set(rows.back(), borders);
        }
        else if (word[0] == 'G') {
          set(groups.back(), borders);
        }
        else {
          GLAY_TableSpan span{1, 1};
          if (word[0] != '.') {
            std::sscanf(word.c_str(), "%ux%u", &span.columns, &span.rows);
          }
          spans.push_back(span);
          cells.emplace_back();
          size_t colon = word.find(':');
          if (colon != std::string::npos) {
            set(cells.back(), word.substr(colon + 1));
          }
          row_list.back().cells++;
        }
      }
    }
    run();
  }
  Table() = default;
  Table(const Table &) = delete;
  ~Table() {
    glay__table_collapsed_free(nullptr, &out);
    glay__table_grid_free(nullptr, &grid);
  }
  void form() {
    GLAY_TableGridInput g{};
    g.columns = column_list.data();
    g.column_count = column_list.size();
    g.rows = row_list.data();
    g.row_count = row_list.size();
    g.cells = spans.data();
    g.cell_count = spans.size();
    g.max_cells = 1u << 22;
    g.max_span = 65534;
    ASSERT_EQ(glay__table_grid(nullptr, &g, &grid, nullptr, nullptr), GLAY_OK);
    in.grid = &grid;
    in.cells = cells.data();
    in.rows = rows.data();
    in.row_groups = groups.data();
    in.row_group = row_group.data();
    in.columns = columns.data();
    in.column_groups = column_groups.data();
    in.column_group = column_group.data();
    if (!in.max_steps) {
      in.max_steps = UINT64_MAX;
    }
    if (!in.max_edges) {
      in.max_edges = 1u << 20;
    }
  }
  void run() {
    form();
    ASSERT_EQ(glay__table_collapse(nullptr, &in, &out, &steps, nullptr), GLAY_OK);
  }
  const GLAY_TableEdge * begin() const {
    return out.edges;
  }
  const GLAY_TableEdge * end() const {
    return out.edges + out.edge_count;
  }
  bool on_row(const GLAY_TableEdge & e) const {
    return &e < out.edges + out.row_edges;
  }

  // The piece as a rectangle x0 y0 x1 y1, in layout units, with the grid lines 100px apart.
  struct Box {
    int64_t at[4];
  };
  Box box(const GLAY_TableEdge & e) const {
    const int64_t track = 6400, w = glay_unit_to_raw(e.width), line = e.line * track - w / 2;
    const int64_t from = e.from * track + glay_unit_to_raw(e.from_offset), to = e.to * track + glay_unit_to_raw(e.to_offset);
    return on_row(e) ? Box{{from, line, to, line + w}} : Box{{line, from, line + w, to}};
  }
  // Who paints the layout unit right of and below a point given in pixels: "c0.b" is cell 0's block-end side.
  std::string at(double x, double y) const {
    std::string found;
    int64_t u = glay_unit_to_raw(px(x)), v = glay_unit_to_raw(px(y));
    for (const GLAY_TableEdge & e : *this) {
      Box b = box(e);
      if (b.at[0] <= u && u < b.at[2] && b.at[1] <= v && v < b.at[3]) {
        found += name(e);
      }
    }
    return found.empty() ? "-" : found;
  }
  static std::string name(const GLAY_TableEdge & e) {
    static const char * const kinds[] = {"c", "r", "g", "C", "K", "t"};
    return kinds[e.origin] + std::to_string(e.index) + "." + "trbl"[e.side];
  }
  std::string used(const GLAY_TableUsedBorders & b) const {
    char s[80];
    std::snprintf(s, sizeof s, "%g %g %g %g", glay_unit_to_px(b.width[0]), glay_unit_to_px(b.width[1]),
        glay_unit_to_px(b.width[2]), glay_unit_to_px(b.width[3]));
    return s;
  }
  std::string cell(size_t i) const {
    return used(out.cells[i]);
  }
  std::string table() const {
    return used(out.table);
  }
};

// Two cells side by side, or one above the other: who paints the middle of the edge between them.
std::string beside(const std::string & left, const std::string & right, const std::string & rest = "") {
  return Table(".:" + left + " .:" + right + rest).at(100, 50);
}

// CSS 2 17.6.2.1, rule by rule, with the borders both browsers paint.
TEST(TableBorder, WhoWins) {
  // 1. "Borders with the border-style of hidden take precedence over all other conflicting borders."
  EXPECT_EQ(beside("r1h", "l4"), "-");
  EXPECT_EQ(beside("r4", "l1h"), "-");
  // 2. "Borders with a style of none have the lowest priority", however wide they say they are.
  EXPECT_EQ(beside("r9n", "l4"), "c1.l");
  EXPECT_EQ(beside("r9n", "l9n"), "-");
  EXPECT_EQ(beside("r0", "l0"), "-");
  // 3. "narrow borders are discarded in favor of wider ones", then by style.
  EXPECT_EQ(beside("r4", "l5"), "c1.l");
  EXPECT_EQ(beside("r5", "l4"), "c0.r");
  EXPECT_EQ(beside("r4double", "l5inset"), "c1.l");
  const char * styles[] = {"double", "solid", "dashed", "dotted", "ridge", "outset", "groove", "inset"};
  for (int i = 0; i + 1 < 8; i++) {
    EXPECT_EQ(beside(std::string("r4") + styles[i], std::string("l4") + styles[i + 1]), "c0.r") << styles[i];
    EXPECT_EQ(beside(std::string("r4") + styles[i + 1], std::string("l4") + styles[i]), "c1.l") << styles[i];
  }
  // 4. "a style set on a cell wins over one on a row, which wins over a row group, column, column group and, lastly,
  // table", at the edges where they meet.
  EXPECT_EQ(Table("R:4 .:t4").at(50, 0), "c0.t");
  EXPECT_EQ(Table("G:4 R:4 .").at(50, 0), "r0.t");
  EXPECT_EQ(Table("C:4 G:4 .").at(0, 50), "g0.l");
  EXPECT_EQ(Table("K:4 C:4 G:. .").at(0, 50), "C0.l");
  EXPECT_EQ(Table("K:4 C: .", "4").at(0, 50), "K0.l");
  EXPECT_EQ(Table("K:4 C: .", "4").at(50, 0), "K0.t");
  EXPECT_EQ(Table("C:4 G:4 .").at(50, 100), "g0.b");
  EXPECT_EQ(Table(".", "4").at(100, 50), "t0.r");
  // "When two elements of the same type conflict, then the one further to the left and further to the top wins."
  EXPECT_EQ(beside("r4", "l4"), "c0.r");
  EXPECT_EQ(Table(".:b4 | .:t4").at(50, 100), "c0.b");
  EXPECT_EQ(Table("R:4 . | R:4 .").at(50, 100), "r0.b");
  EXPECT_EQ(Table("G:4 . || G:4 .").at(50, 100), "g0.b");
  EXPECT_EQ(Table("C:4 C:4 . .").at(100, 50), "C0.r");
  EXPECT_EQ(Table("K:4 C: K:4 C: . .").at(100, 50), "K0.r");
  // A cell of the row above beside one further to the left of the row below: CSS Tables 3's order, by rows.
  EXPECT_EQ(Table(". 1x2:l4 | .:r4").at(100, 150), "c1.l");
  // A row and a group end where they end.
  EXPECT_EQ(Table("G:4 . | .").at(50, 100), "-");
  EXPECT_EQ(Table("K:4 C: C: . .").at(100, 50), "-");
  EXPECT_EQ(Table("R:4 . .").at(100, 50), "-");
}

// CSS 2's first example: the table 5px solid yellow, col1 3px solid black, cells 1px solid red, cell 5 5px dashed blue,
// cell 6 5px solid green.
TEST(TableBorder, TheFirstExampleOfCss2) {
  Table t("C:3 C: C: .:1 .:1 .:1 | .:1 .:5dashed .:5 | .:1 .:1 .:1 | .:1 .:1 .:1 | .:1 .:1 .:1", "5");
  EXPECT_EQ(t.at(50, 0), "t0.t");
  EXPECT_EQ(t.at(0, 350), "t0.l");
  EXPECT_EQ(t.at(50, 100), "c0.b");
  EXPECT_EQ(t.at(100, 50), "C0.r");   // 3px over 1px
  EXPECT_EQ(t.at(100, 150), "c4.l");  // 5px dashed over 3px solid
  EXPECT_EQ(t.at(200, 150), "c5.l");  // solid over dashed
  EXPECT_EQ(t.at(150, 100), "c4.t");
  EXPECT_EQ(t.at(250, 200), "c5.b");
  EXPECT_EQ(t.at(300, 150), "c5.r");  // the cell over the table, both 5px solid
  EXPECT_EQ(t.at(300, 250), "t0.r");
  EXPECT_EQ(t.at(200, 250), "c7.r");
  EXPECT_EQ(t.table(), "2.5 2.5 2.5 2.5");
  EXPECT_EQ(t.cell(4), "2.5 2.5 2.5 2.5");
  EXPECT_EQ(t.cell(0), "2.5 1.5 0.5 2.5");
  EXPECT_EQ(t.cell(3), "0.5 2.5 0.5 2.5");
}

// Its second: "Table with two omitted internal borders". `medium` is 3px.
TEST(TableBorder, TheSecondExampleOfCss2) {
  Table t(".:r0h,b0h .:3 | .:3none .:3", "3");
  EXPECT_EQ(t.at(100, 50), "-");
  EXPECT_EQ(t.at(50, 100), "-");
  EXPECT_EQ(t.at(100, 150), "c3.l");
  EXPECT_EQ(t.at(150, 100), "c1.b");
  EXPECT_EQ(t.at(50, 0), "t0.t");
  EXPECT_EQ(t.at(150, 0), "c1.t");
  EXPECT_EQ(t.at(50, 200), "t0.b");
}

// The halves, as both browsers lay tables of cells of 40 by 20 out.
TEST(TableBorder, WhatIsLeftForTheBoxes) {
  // "The top border width of the table is equal to half of the maximum collapsed top border", and so for the sides over
  // all rows: 10 for borders of 2 and 20, whichever row is first.
  Table t(".:2 | .:2,l20");
  EXPECT_EQ(t.table(), "1 1 1 10");
  EXPECT_EQ(t.cell(0), "1 1 1 1");
  EXPECT_EQ(t.cell(1), "1 1 1 10");
  EXPECT_EQ(Table(".:2,l20 | .:2").table(), "1 1 1 10");
  EXPECT_EQ(Table(".:2 .:2,t20").table(), "10 1 1 1");
  // A cell has half the widest border along its side: 1 + 40 + 5.
  Table s("1x2:2 .:2 | .:2,l10");
  EXPECT_EQ(s.cell(0), "1 5 1 1");
  EXPECT_EQ(s.cell(1), "1 1 1 1");
  EXPECT_EQ(s.cell(2), "1 1 1 5");
  Table u("2x1:2 | .:2,t10 .:2");
  EXPECT_EQ(u.cell(0), "1 1 5 1");
  EXPECT_EQ(u.at(50, 100), "c1.t");
  EXPECT_EQ(u.at(150, 100), "c0.b");
  // "User agents must find a consistent rule for rounding off in the case of an odd number of discrete units": 5 is no
  // odd number of units, 1/64 is.
  EXPECT_EQ(Table(".:r5 .").cell(0), "0 2.5 0 0");
  Table o(".:r0.015625 .", "0.046875");
  EXPECT_EQ(o.cell(0), "0.03125 0 0.015625 0.03125");
  EXPECT_EQ(o.cell(1), "0.03125 0.015625 0.015625 0.015625");
  EXPECT_EQ(o.table(), "0.015625 0.03125 0.03125 0.015625");
  // Hidden takes the room away too.
  EXPECT_EQ(Table(".:4 .:4,l1h").cell(0), "2 0 2 2");
}

// Where there is no cell (measured).
TEST(TableBorder, MissingCells) {
  EXPECT_EQ(Table("R:4 . | . .").at(150, 100), "r0.b");
  EXPECT_EQ(Table(". . | R:4 . | .").at(150, 200), "r1.b");
  EXPECT_EQ(Table("G:4 . || . .").at(150, 100), "g0.b");
  EXPECT_EQ(Table(". . | .", "4").at(200, 150), "t0.r");
  EXPECT_EQ(Table("R:4 . | . .").at(200, 50), "r0.r");
  EXPECT_EQ(Table("C: C:4 . . | .").at(100, 150), "C1.l"); // beside a cell
  EXPECT_EQ(Table("C: C:4 . . . | .").at(200, 150), "C1.r"); // and between two missing ones
  EXPECT_EQ(Table("C: K:4 C: . . . | .").at(200, 150), "K0.r");
  EXPECT_EQ(Table("C:4 . . | || |").at(100, 250), "C0.r");
  EXPECT_EQ(Table("C: C:4 . | . .").at(150, 0), "C1.t");
  EXPECT_EQ(Table("C: C:4 . . | .").at(150, 200), "C1.b");
}

// No border is inside a cell, a row's or that of a cell which overlaps it (measured).
TEST(TableBorder, InsideACell) {
  Table t("R:6 1x2 . | .");
  EXPECT_EQ(t.at(50, 100), "-");
  EXPECT_EQ(t.at(150, 100), "r0.b");
  EXPECT_EQ(t.cell(0), "3 0 0 3");
  Table o(". 1x2 | 2x1:t4");
  EXPECT_EQ(o.at(50, 100), "c2.t");
  EXPECT_EQ(o.at(150, 100), "-");
  Table c(". 1x2:l4 | 2x1");
  EXPECT_EQ(c.at(100, 50), "c1.l");
  EXPECT_EQ(c.at(100, 150), "-");
}

// Two cells that overlap both have the edge they share, and their say on it (Chromium; Firefox agrees on the
// first two).
TEST(TableBorder, CellsThatOverlap) {
  Table across(". 1x2 .:6 | 2x1 .:10"); // cell 3 runs into cell 1 from the row above
  EXPECT_EQ(across.cell(1), "0 5 0 0");
  EXPECT_EQ(across.cell(3), "0 5 0 0");
  EXPECT_EQ(Table(". 1x2 . | 2x1:10 .").at(200, 150), "c3.r");
  Table wider(". 1x2:4 . | 2x1:10 .");
  EXPECT_EQ(wider.at(200, 50), "c1.r");
  EXPECT_EQ(wider.at(200, 150), "c3.r");
  EXPECT_EQ(wider.cell(1), "2 5 5 2");
  EXPECT_EQ(wider.cell(4), "0 0 0 5");
  EXPECT_EQ(Table(". 1x2:4 . | 2x1:4 .").at(200, 150), "c1.r");
  EXPECT_EQ(Table(". 1x2:4 . | 2x1:0h .").at(200, 150), "-");
  EXPECT_EQ(Table(". 1x2:10 | 2x1:4 | . .").at(150, 200), "c1.b");
}

// Rows that each run into the cells of all the rows above: many cells at one place. The work is bounded.
TEST(TableBorder, ManyCellsThatOverlap) {
  Table t;
  const uint32_t n = 200;
  for (uint32_t y = 0; y < n; y++) {
    if (y + 1 < n) {
      t.spans.push_back({n - 1 - y, 1});
    }
    t.spans.push_back({y + 1, 0});
    t.row_list.push_back({y + 1 < n ? 2u : 1u, 0});
  }
  t.cells.resize(t.spans.size());
  set(t.cells.back(), "3");
  t.rows.resize(n);
  t.groups.resize(1);
  t.row_group.assign(n, 0);
  t.run();
  EXPECT_EQ(t.cell(1), "0 1.5 1.5 0"); // the last cell has a border
  EXPECT_GT(t.steps, n * n / 2);
  t.in.max_steps = n * n / 2;
  GLAY_TableCollapsed c{};
  GLAY_Error e{};
  EXPECT_EQ(glay__table_collapse(nullptr, &t.in, &c, nullptr, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_table_steps");
}

// Each column of a `col span=2` has the borders of the box; a column group has one around it (measured).
TEST(TableBorder, SpansOfColumns) {
  Table t;
  t.column_list = {{2, false}};
  t.columns.resize(1);
  set(t.columns[0], "4");
  t.column_group = {0};
  t.column_groups.resize(1);
  t.row_list = {{3, 0}};
  t.spans.assign(3, {1, 1});
  t.cells.resize(3);
  t.rows.resize(1);
  t.groups.resize(1);
  t.row_group = {0};
  t.run();
  EXPECT_EQ(t.at(100, 50), "C0.r");
  EXPECT_EQ(t.at(200, 50), "C0.r");
  EXPECT_EQ(t.at(50, 0), "C0.t");
  EXPECT_EQ(t.at(250, 0), "-");
  EXPECT_EQ(Table("K:4 C: C: . . .").at(100, 50), "-");
  EXPECT_EQ(Table("K:4 C: C: . . .").at(200, 50), "K0.r");
}

std::string four(const std::string & a, const std::string & b, const std::string & c, const std::string & d, double x, double y) {
  auto cell = [](const std::string & s) { return s.empty() ? std::string(".") : ".:" + s; };
  return Table(cell(a) + " " + cell(b) + " | " + cell(c) + " " + cell(d)).at(100 + x, 100 + y);
}

// Where lines cross. No text says who paints there. Every value is what Chromium paints; Firefox paints the same where
// the comment does not say otherwise.
TEST(TableBorder, Crossings) {
  // The wider.
  EXPECT_EQ(four("b10,r4", "b10", "r4", "", 0, 0), "c0.b");
  EXPECT_EQ(four("b4,r10", "b4", "r10", "", 0, 0), "c0.r");
  EXPECT_EQ(four("b10,r4", "", "r4", "", 0, -4), "c0.b");
  // The style (in Firefox the row line).
  EXPECT_EQ(four("b6dashed,r6", "b6dashed", "r6", "", 0, 0), "c0.r");
  EXPECT_EQ(four("b6,r6dotted", "b6", "r6dotted", "", 0, 0), "c0.b");
  // The kind of box.
  EXPECT_EQ(Table("R:b6 .:r6 . | .:r6 .").at(100, 100), "c0.r");
  EXPECT_EQ(Table("C:r6 .:b6 .:b6 | . .").at(100, 100), "c0.b");
  EXPECT_EQ(Table(".:r6 . | R:t6 . .").at(100, 100), "c0.r"); // Firefox: the row
  // The first cell.
  EXPECT_EQ(four("r6", "", "t6,r6", "t6", 0, 0), "c0.r");
  EXPECT_EQ(four("", "", "r6", "t6", 0, 0), "c2.r");
  EXPECT_EQ(four("", "l6", "t6", "", 0, 0), "c1.l"); // Firefox: the row line
  EXPECT_EQ(four("r6", "b6", "r6", "", 0, 0), "c0.r"); // Firefox: the row line
  EXPECT_EQ(four("r6", "b6", "", "", 0, 0), "c0.r");
  EXPECT_EQ(four("b6", "", "r6", "", 0, 0), "c0.b");
  // The side.
  EXPECT_EQ(four("b6,r6", "b6", "r6", "", 0, 0), "c0.b");
  Table one(".:6");
  EXPECT_EQ(one.at(100, 100), "c0.b");
  EXPECT_EQ(one.at(100, 0), "c0.r");
  EXPECT_EQ(one.at(0, 100), "c0.b");
  EXPECT_EQ(one.at(0, 0), "c0.t"); // Firefox: the left side
  // Nothing crosses: each ends at the point.
  EXPECT_EQ(four("b6", "b6", "", "", -1, 0), "c0.b");
  EXPECT_EQ(four("b6", "b6", "", "", 1, 0), "c1.b");
  EXPECT_EQ(four("b6", "", "", "", 1, 0), "-");
  EXPECT_EQ(four("r6", "", "r6", "", 0, -1), "c0.r");
  EXPECT_EQ(four("r6", "", "r6", "", 0, 1), "c2.r");
  // The crossing is as wide as the wider upright border and as tall as the taller lying one.
  EXPECT_EQ(four("b10,r4", "", "", "", 1, 0), "c0.b"); // Firefox: the cell's other side
  EXPECT_EQ(four("b10,r4", "b2", "", "", 1, 4), "c0.b");
  EXPECT_EQ(four("b10,r4", "b2", "", "", 3, 4), "-");
  EXPECT_EQ(four("b6,r4", "", "r10", "", -3, -2), "c2.r");
  EXPECT_EQ(four("b6,r4", "", "r10", "", -3, 2), "c2.r");
  EXPECT_EQ(four("b6,r4", "", "r10", "", -3, -4), "-");
}

// The record itself: a border goes on as one piece past what it wins against, and is cut by what it does not.
TEST(TableBorder, Pieces) {
  auto list = [](const Table & t) {
    std::string s;
    for (const GLAY_TableEdge & e : t) {
      char b[160], laps[80] = "";
      if (glay_unit_to_raw(e.from_lap) || glay_unit_to_raw(e.to_lap)) {
        std::snprintf(laps, sizeof laps, " (%g %g)", glay_unit_to_px(e.from_lap), glay_unit_to_px(e.to_lap));
      }
      std::snprintf(b, sizeof b, "%s%u %u%+g..%u%+g %s %g%s", t.on_row(e) ? "R" : "C", e.line, e.from, glay_unit_to_px(e.from_offset), e.to,
          glay_unit_to_px(e.to_offset), Table::name(e).c_str(), glay_unit_to_px(e.width), laps);
      s += (s.empty() ? "" : "; ") + std::string(b);
    }
    return s;
  };
  // Every border ends where another crosses it. The winner has the crossing, and its next piece says that it ties with it.
  EXPECT_EQ(list(Table("R:b10 .:r4 .:r4 . | . . .")),
      "R1 0+0..1+2 r0.b 10; R1 1+2..2+2 r0.b 10 (4 0); R1 2+2..3+0 r0.b 10 (4 0); C1 0+0..1-5 c0.r 4; C2 0+0..1-5 c1.r 4");
  EXPECT_EQ(list(Table("C:r10 C: R:b4 . . | . .")),
      "R1 0+0..1-5 r0.b 4; R1 1+5..2+0 r0.b 4; C1 0+0..1+2 C0.r 10; C1 1+2..2+0 C0.r 10 (4 0)");
  EXPECT_EQ(list(Table("C:r4 C: R:b10 . . | . . | R:t10 . .")),
      "R1 0+0..1+2 r0.b 10; R1 1+2..2+0 r0.b 10 (4 0); R2 0+0..1+2 r2.t 10; R2 1+2..2+0 r2.t 10 (4 0); C1 0+0..1-5 C0.r 4; C1 1+5..2-5 C0.r 4; C1 2+5..3+0 C0.r 4");
  // Four alike borders of one box tie at a corner: the one that has it and the other, which would.
  EXPECT_EQ(list(Table(". .", "3")),
      "R0 0-1.5..2-1.5 t0.t 3 (0 3); R1 0-1.5..2+1.5 t0.b 3; C0 0+1.5..1-1.5 t0.l 3 (3 3); C2 0-1.5..1-1.5 t0.r 3 (0 3)");
  // Dashes and dots begin anew at every line, solid ones go on where nothing crosses them.
  EXPECT_EQ(list(Table("R:b4 . . . | . . .")), "R1 0+0..3+0 r0.b 4");
  EXPECT_EQ(list(Table("R:b4dashed . . . | . . .")), "R1 0+0..1+0 r0.b 4; R1 1+0..2+0 r0.b 4; R1 2+0..3+0 r0.b 4");
}

// Every border at a place, by its rank.
struct Say {
  GLAY_TableBorder b;
  GLAY_TableOrigin origin;
  uint32_t index;
  GLAY_TableSide side;
  int order; // of the sides, in a crossing
};

bool beats(const Say & a, const Say & b) {
  auto key = [](const Say & s) {
    bool hidden = s.b.style == GLAY_TABLE_BORDER_HIDDEN, none = s.b.style == GLAY_TABLE_BORDER_NONE;
    return std::vector<int64_t>{hidden, !none, hidden || none ? 0 : glay_unit_to_raw(s.b.width), s.b.style, -static_cast<int64_t>(s.origin),
        -static_cast<int64_t>(s.index), -s.order};
  };
  return key(a) > key(b);
}

// Random tables: every edge of every slot against every border there is on it.
TEST(TableBorder, AgainstEveryBorder) {
  std::mt19937 rng(17);
  auto pick = [&](uint32_t n) { return static_cast<uint32_t>(rng() % n); };
  size_t pieces = 0, cuts = 0, overlaps = 0, crossings = 0, laps = 0;
  for (int round = 0; round < 3000; round++) {
    Table t;
    auto borders = [&](uint32_t rare) {
      GLAY_TableBorders b{};
      for (GLAY_TableBorder & s : b.side) {
        if (!pick(rare)) {
          s.style = static_cast<GLAY_TableBorderStyle>(pick(3) ? 7 : pick(10));
          s.width = glay_unit_from_raw(64 * pick(7) + pick(2), nullptr);
        }
      }
      return b;
    };
    for (uint32_t i = pick(4); i; i--) {
      t.column_list.push_back({1 + pick(2), false});
      t.columns.push_back(borders(3));
      t.column_group.push_back(pick(3) ? static_cast<uint32_t>(t.column_groups.size()) : GLAY_TABLE_NONE);
      if (pick(2)) {
        t.column_groups.push_back(borders(3));
      }
    }
    t.column_groups.push_back(borders(3));
    for (uint32_t y = 1 + pick(5); y; y--) {
      if (t.groups.empty() || !pick(3)) {
        t.groups.push_back(borders(3));
      }
      t.row_list.push_back({pick(4), static_cast<uint32_t>(t.groups.size())});
      t.rows.push_back(borders(3));
      t.row_group.push_back(static_cast<uint32_t>(t.groups.size() - 1));
      for (uint32_t k = t.row_list.back().cells; k; k--) {
        t.spans.push_back({1 + pick(3) * pick(2), pick(4)});
        t.cells.push_back(borders(2));
      }
    }
    t.in.table = borders(2);
    t.run();
    if (HasFatalFailure()) {
      return;
    }
    const uint32_t rows = t.grid.rows, columns = t.grid.columns;
    if (!columns) {
      EXPECT_EQ(t.out.edge_count, 0u);
      continue;
    }
    auto group = [&](const std::vector<uint32_t> & of, uint32_t i) { return i == GLAY_TABLE_NONE ? i : of[i]; };
    // The winner at slot `p` of a line, none when `b.style` is; and the cells on its two sides.
    auto winner = [&](bool row, uint32_t line, uint32_t p, std::vector<uint32_t> & sides) {
      Say best{{glay_unit_zero(), GLAY_TABLE_BORDER_NONE}, GLAY_TABLE_OF_TABLE, 9, GLAY_TABLE_BLOCK_START, 9};
      const GLAY_TableSide start = row ? GLAY_TABLE_BLOCK_START : GLAY_TABLE_INLINE_START, end = row ? GLAY_TABLE_BLOCK_END : GLAY_TABLE_INLINE_END;
      auto say = [&](const std::vector<GLAY_TableBorders> & v, GLAY_TableOrigin origin, uint32_t index, GLAY_TableSide side) {
        if (index != GLAY_TABLE_NONE) {
          Say s{v[index].side[side], origin, index, side, side == end ? 0 : 1};
          best = beats(s, best) ? s : best;
        }
      };
      const uint32_t last = row ? rows : columns;
      bool inside = false;
      std::vector<uint32_t> ends, starts;
      for (uint32_t i = 0; i < t.grid.cells; i++) {
        const GLAY_TableArea & a = t.grid.areas[i];
        uint32_t from = row ? a.row : a.column, to = from + (row ? a.rows : a.columns), low = row ? a.column : a.row, high = low + (row ? a.columns : a.rows);
        if (p >= low && p < high) {
          inside |= from < line && line < to;
          if (from == line) starts.push_back(i);
          if (to == line) ends.push_back(i);
        }
      }
      if (inside) {
        return best;
      }
      overlaps += (ends.size() > 1) + (starts.size() > 1);
      for (uint32_t i : ends) say(t.cells, GLAY_TABLE_OF_CELL, i, end), sides.push_back(i);
      for (uint32_t i : starts) say(t.cells, GLAY_TABLE_OF_CELL, i, start), sides.push_back(i);
      const uint32_t before = line ? line - 1 : GLAY_TABLE_NONE, after = line < last ? line : GLAY_TABLE_NONE;
      const bool outer = !line || line == last;
      const GLAY_TableSide out = line ? end : start;
      auto box = [&](uint32_t c) { return c == GLAY_TABLE_NONE ? c : t.grid.column_box[c]; };
      if (row) {
        say(t.rows, GLAY_TABLE_OF_ROW, before, end);
        say(t.rows, GLAY_TABLE_OF_ROW, after, start);
        if (group(t.row_group, before) != group(t.row_group, after)) {
          say(t.groups, GLAY_TABLE_OF_ROW_GROUP, group(t.row_group, before), end);
          say(t.groups, GLAY_TABLE_OF_ROW_GROUP, group(t.row_group, after), start);
        }
        if (outer) {
          say(t.columns, GLAY_TABLE_OF_COLUMN, box(p), out);
          say(t.column_groups, GLAY_TABLE_OF_COLUMN_GROUP, group(t.column_group, box(p)), out);
        }
      }
      else {
        if (outer) {
          say(t.rows, GLAY_TABLE_OF_ROW, p, out);
          say(t.groups, GLAY_TABLE_OF_ROW_GROUP, t.row_group[p], out);
        }
        say(t.columns, GLAY_TABLE_OF_COLUMN, box(before), end);
        say(t.columns, GLAY_TABLE_OF_COLUMN, box(after), start);
        uint32_t g0 = group(t.column_group, box(before)), g1 = group(t.column_group, box(after));
        if (g0 != g1) {
          say(t.column_groups, GLAY_TABLE_OF_COLUMN_GROUP, g0, end);
          say(t.column_groups, GLAY_TABLE_OF_COLUMN_GROUP, g1, start);
        }
      }
      if (outer) {
        say({t.in.table}, GLAY_TABLE_OF_TABLE, 0, out);
      }
      if (best.b.style == GLAY_TABLE_BORDER_HIDDEN || best.b.style == GLAY_TABLE_BORDER_NONE || glay_unit_to_raw(best.b.width) == 0) {
        best.b = {glay_unit_zero(), GLAY_TABLE_BORDER_NONE};
      }
      return best;
    };
    // What the pieces say of each place: exactly one, the winner.
    std::vector<GLAY_TableUsedBorders> used(t.cells.size() + 1);
    std::vector<std::vector<Say>> say[2];
    for (int row = 0; row < 2; row++) {
      const uint32_t lines = row ? rows : columns, length = row ? columns : rows;
      say[row].resize(lines + 1);
      for (uint32_t line = 0; line <= lines; line++) {
        for (uint32_t p = 0; p < length; p++) {
          std::vector<uint32_t> sides;
          Say s = winner(row, line, p, sides);
          say[row][line].push_back(s);
          std::string expected = s.b.style == GLAY_TABLE_BORDER_NONE ? "" : Table::name({0, 0, 0, {}, {}, {}, {}, {}, s.b.style, s.origin, s.index, s.side});
          std::string found;
          for (const GLAY_TableEdge & e : t) {
            if (t.on_row(e) == (row == 1) && e.line == line && e.from <= p && p < e.to) {
              found += Table::name(e);
              ASSERT_EQ(glay_unit_cmp(e.width, s.b.width), 0);
              ASSERT_EQ(e.style, s.b.style);
            }
          }
          ASSERT_EQ(found, expected) << round << " " << row << " " << line << " " << p;
          auto widen = [&](GLAY_TableUsedBorders & u, int side) { u.width[side] = glay_unit_max_of(u.width[side], s.b.width); };
          for (uint32_t i : sides) {
            const GLAY_TableArea & a = t.grid.areas[i];
            widen(used[i], row ? (a.row == line ? 0 : 2) : a.column == line ? 3 : 1);
          }
          if (!line || line == lines) {
            widen(used.back(), row ? (line ? 2 : 0) : line ? 1 : 3);
          }
        }
      }
    }
    for (size_t i = 0; i < used.size(); i++) {
      const GLAY_TableUsedBorders & has = i < t.cells.size() ? t.out.cells[i] : t.out.table;
      for (int s = 0; s < 4; s++) {
        bool larger = (s == 0 || s == 3) == (i < t.cells.size()); // after its line
        ASSERT_EQ(glay_unit_to_raw(has.width[s]), (glay_unit_to_raw(used[i].width[s]) + larger) / 2) << round << " " << i << " " << s;
      }
    }
    // The pieces in order, none over another.
    std::vector<Table::Box> boxes;
    for (const GLAY_TableEdge & e : t) {
      if (&e != t.begin() && &e != t.out.edges + t.out.row_edges) {
        const GLAY_TableEdge & b = *(&e - 1);
        ASSERT_TRUE(b.line < e.line || (b.line == e.line && b.to <= e.from));
        cuts += b.line == e.line && b.to == e.from && Table::name(b) == Table::name(e);
      }
      Table::Box b = t.box(e);
      for (const Table::Box & o : boxes) {
        ASSERT_FALSE(b.at[0] < o.at[2] && o.at[0] < b.at[2] && b.at[1] < o.at[3] && o.at[1] < b.at[3]) << round << " " << Table::name(e);
      }
      boxes.push_back(b);
      pieces++;
    }
    // Every crossing is whole, and its winner's.
    std::map<std::pair<uint32_t, uint32_t>, std::tuple<Say, int64_t, int64_t>> won;
    for (uint32_t y = 0; y <= rows; y++) {
      for (uint32_t x = 0; x <= columns; x++) {
        Say best{{glay_unit_zero(), GLAY_TABLE_BORDER_NONE}, GLAY_TABLE_OF_TABLE, 9, GLAY_TABLE_BLOCK_START, 9};
        int64_t tall = 0, wide = 0;
        auto arm = [&](Say s, int64_t & size) {
          static const int order[] = {2, 1, 0, 3};
          s.order = order[s.side];
          size = std::max<int64_t>(size, glay_unit_to_raw(s.b.width));
          best = beats(s, best) ? s : best;
        };
        if (x) arm(say[1][y][x - 1], tall);
        if (x < columns) arm(say[1][y][x], tall);
        if (y) arm(say[0][x][y - 1], wide);
        if (y < rows) arm(say[0][x][y], wide);
        if (!tall || !wide) {
          continue;
        }
        crossings++;
        won[{x, y}] = {best, wide, tall};
        const std::string expected = Table::name({0, 0, 0, {}, {}, {}, {}, {}, best.b.style, best.origin, best.index, best.side});
        double x0 = x * 100.0 - static_cast<double>(wide / 2) / 64, y0 = y * 100.0 - static_cast<double>(tall / 2) / 64;
        for (double dx : {0.0, static_cast<double>(wide - 1) / 64}) {
          for (double dy : {0.0, static_cast<double>(tall - 1) / 64}) {
            ASSERT_EQ(t.at(x0 + dx, y0 + dy), expected) << round << " at " << x << " " << y;
          }
        }
      }
    }
    // A piece says of a crossing it does not have when the border that has it is no better, but of the same box: another side of it, or
    // the same one before the crossing.
    for (const GLAY_TableEdge & e : t) {
      for (uint32_t at : {e.from, e.to}) {
        auto found = won.find(t.on_row(e) ? std::pair{at, e.line} : std::pair{e.line, at});
        const bool has = at == e.from ? glay_unit_to_raw(e.from_offset) <= 0 : glay_unit_to_raw(e.to_offset) > 0;
        int64_t expected = 0;
        if (found != won.end()) {
          const auto & [best, wide, tall] = found->second;
          if (best.origin == e.origin && best.index == e.index && !has && best.b.style == e.style &&
              !glay_unit_cmp(best.b.width, e.width)) {
            expected = t.on_row(e) ? wide : tall;
            laps++;
          }
        }
        ASSERT_EQ(glay_unit_to_raw(at == e.from ? e.from_lap : e.to_lap), expected) << round << " " << Table::name(e) << " at " << at;
      }
    }
  }
  EXPECT_GT(laps, 1000u);
  EXPECT_GT(pieces, 30000u);
  EXPECT_GT(cuts, 1000u);
  EXPECT_GT(overlaps, 100u);
  EXPECT_GT(crossings, 10000u);
}

TEST(TableBorder, NoColumnsOrNoRows) {
  Table t("|", "6,l4h,b2none");
  EXPECT_EQ(t.grid.columns, 0u);
  EXPECT_EQ(t.out.edge_count, 0u);
  EXPECT_EQ(t.table(), "0 0 0 0"); // m1 t18 to t30: neither browser has a border then, the table's own or a row's
  EXPECT_EQ(Table("C:4 C:", "6").table(), "0 0 0 0");
}

// Arrays that no box needs may be left out.
TEST(TableBorder, OnlyCells) {
  Table t(".:4 .:4");
  GLAY_TableBorderInput in{};
  in.grid = &t.grid;
  in.cells = t.cells.data();
  in.max_edges = 100;
  in.max_steps = 1000;
  GLAY_TableCollapsed c{};
  ASSERT_EQ(glay__table_collapse(nullptr, &in, &c, nullptr, nullptr), GLAY_OK);
  EXPECT_EQ(c.edge_count, t.out.edge_count);
  glay__table_collapsed_free(nullptr, &c);
}

TEST(TableBorder, Limit) {
  Table t("C:4 C:4 R:6 .:1 . | R:6 . .", "3");
  const size_t n = t.out.edge_count;
  for (size_t limit = 0; limit <= n; limit++) {
    t.in.max_edges = limit;
    GLAY_TableCollapsed c{};
    GLAY_Error e{};
    ASSERT_EQ(glay__table_collapse(nullptr, &t.in, &c, nullptr, &e), limit < n ? GLAY_ERR_LIMIT : GLAY_OK) << limit;
    EXPECT_EQ(e.result, limit < n ? GLAY_ERR_LIMIT : GLAY_OK);
    EXPECT_EQ(c.edges != nullptr, limit == n);
    glay__table_collapsed_free(nullptr, &c);
  }
}

TEST(TableBorder, EveryAllocationMayFail) {
  std::string body = "C:4 C:4 C:4";
  for (int y = 0; y < 12; y++) {
    body += std::string(y ? " |" : "") + " R:5 .:3 2x2:7";
  }
  Table t(body, "3");
  Heap whole;
  GLAY_TableCollapsed c{};
  ASSERT_EQ(glay__table_collapse(&whole.a, &t.in, &c, nullptr, nullptr), GLAY_OK);
  glay__table_collapsed_free(&whole.a, &c);
  EXPECT_EQ(whole.live, 0);
  ASSERT_GT(whole.calls, 20);
  for (long i = 0; i < whole.calls; i++) {
    Heap h;
    h.fail_at = i;
    GLAY_Error e{};
    GLAY_TableCollapsed none{};
    EXPECT_EQ(glay__table_collapse(&h.a, &t.in, &none, nullptr, &e), GLAY_ERR_OOM) << i;
    EXPECT_EQ(e.result, GLAY_ERR_OOM);
    EXPECT_EQ(none.edges, nullptr);
    EXPECT_EQ(h.live, 0) << i;
  }
}

// The work grows with the cells, not with the slots they cover: rows of one cell or none in and beside columns of long
// rowspans, rows with borders and no cells under a wide first row, and an ordinary table.
TEST(TableBorder, WhatItCosts) {
  auto steps = [](uint32_t wide, uint32_t rows, uint32_t rowspan, bool cell, const char * row) {
    Table t;
    t.row_list.push_back({wide, 0});
    for (uint32_t i = 0; i < wide; i++) {
      t.spans.push_back({1, i % 2 ? rowspan : 1});
    }
    t.cells.resize(wide);
    for (GLAY_TableBorders & b : t.cells) {
      set(b, "1");
    }
    for (uint32_t y = 0; y < rows; y++) {
      t.row_list.push_back({cell, 0});
      if (cell) {
        t.spans.push_back({1, 1});
        t.cells.emplace_back();
        set(t.cells.back(), "1");
      }
    }
    t.rows.resize(rows + 1);
    for (GLAY_TableBorders & b : t.rows) {
      set(b, row);
    }
    t.groups.resize(1);
    t.row_group.assign(rows + 1, 0);
    t.run();
    return t.steps;
  };
  EXPECT_LT(steps(20000, 20000, 0, true, "0none"), 40000u * 200);
  EXPECT_LT(steps(4000, 4000, 0, false, "0none"), 8000u * 200);
  EXPECT_LT(steps(20000, 20000, 1, false, "2"), 40000u * 200);
  EXPECT_LT(steps(20000, 20000, 1, true, "2"), 40000u * 200);
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
