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

// The widths of a table's columns (table_width.h): values worked by hand from the sentences of CSS Tables 3 and CSS 2,
// the widths two browsers gave the same tables where the text agrees with them, properties over random tables, extreme
// lengths, failed allocations, and what many spanning cells cost.

#include <gtest/gtest.h>

#include "../../src/flow/share.h"
#include "../../src/flow/table_width.h"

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

GLAY_TableSize no_size() {
  return {GLAY_TABLE_SIZE_AUTO, glay_unit_zero(), 0, glay_unit_zero(), glay_unit_max()};
}

void set_width(GLAY_TableSize & s, const std::string & v) {
  if (v.back() == '%') {
    s.kind = GLAY_TABLE_SIZE_PERCENT;
    s.percent = glay__table_percent(std::stod(v));
  }
  else {
    s.kind = GLAY_TABLE_SIZE_LENGTH;
    s.width = px(std::stod(v));
  }
}

// A table in a line. Rows are divided by `|`, cells by blanks. A cell is `[span*]min[/max]` and after commas `w` for
// `width`, `n` for `min-width`, `x` for `max-width`, `p` for its padding,
// and `b` for `box-sizing: border-box`. A column box is `-` with the same, `g` for
// its group's width, and `s` for its span.
struct Table {
  std::vector<GLAY_TableColumn> columns;
  std::vector<GLAY_TableRow> rows;
  std::vector<GLAY_TableSpan> spans;
  std::vector<GLAY_TableCellWidth> cells;
  std::vector<GLAY_TableColumnWidth> boxes;
  GLAY_TableGrid grid{};
  GLAY_TableWidthInput in{};
  std::vector<GLAY_TableColumnMeasure> measure;

  Table(const std::string & cols, const std::string & body, bool fixed, double spacing = 0) {
    std::istringstream c(cols), b(body);
    std::string word;
    while (c >> word) {
      GLAY_TableColumn column{1, false};
      GLAY_TableColumnWidth box{no_size(), no_size()};
      each(word, [&](char k, const std::string & v) {
        if (k == 's') column.span = static_cast<uint32_t>(std::stoul(v));
        else if (k == 'g') set_width(box.group, v);
        else size(box.own, k, v);
      });
      column.sized = glay__table_column_sized(&box);
      columns.push_back(column);
      boxes.push_back(box);
    }
    rows.push_back({0, 0});
    while (b >> word) {
      if (word == "|") {
        rows.push_back({0, 0});
        continue;
      }
      GLAY_TableCellWidth cell{no_size(), false, glay_unit_zero(), glay_unit_zero(), glay_unit_zero(), glay_unit_zero(), false, false};
      uint32_t span = 1;
      size_t star = word.find('*');
      if (star != std::string::npos) {
        span = static_cast<uint32_t>(std::stoul(word));
        word = word.substr(star + 1);
      }
      cell.min_content = px(std::stod(word));
      size_t slash = word.find('/');
      cell.max_content = slash == std::string::npos ? cell.min_content : px(std::stod(word.substr(slash + 1)));
      each(word, [&](char k, const std::string & v) {
        if (k == 'p') cell.offsets = px(std::stod(v));
        else if (k == 'b') cell.border_box = true;
        else size(cell.size, k, v);
      });
      rows.back().cells++;
      spans.push_back({span, 1});
      cells.push_back(cell);
    }
    form(fixed);
    in.spacing = px(spacing);
    run(fixed);
  }
  Table() = default;
  Table(const Table &) = delete;
  ~Table() {
    glay__table_grid_free(nullptr, &grid);
  }
  void form(bool fixed) {
    GLAY_TableGridInput g{};
    g.columns = columns.data();
    g.column_count = columns.size();
    g.rows = rows.data();
    g.row_count = rows.size();
    g.cells = spans.data();
    g.cell_count = spans.size();
    g.fixed = fixed;
    g.max_cells = 1u << 22;
    g.max_span = 65534;
    ASSERT_EQ(glay__table_grid(nullptr, &g, &grid, nullptr, nullptr), GLAY_OK);
    in.grid = &grid;
    in.cells = cells.data();
    in.boxes = boxes.data();
    in.spacing = glay_unit_zero();
    measure.resize(grid.columns);
  }
  void run(bool fixed) {
    if (fixed) {
      glay__table_measure_fixed(&in, measure.data());
    }
    else {
      ASSERT_EQ(glay__table_measure(nullptr, &in, measure.data(), nullptr, nullptr), GLAY_OK);
    }
  }
  template <class F> static void each(const std::string & word, F f) {
    std::istringstream parts(word);
    std::string part;
    std::getline(parts, part, ',');
    while (std::getline(parts, part, ',')) {
      f(part[0], part.substr(1));
    }
  }
  static void size(GLAY_TableSize & s, char k, const std::string & v) {
    if (k == 'w') set_width(s, v);
    else if (k == 'n') s.min_width = px(std::stod(v));
    else if (k == 'x') s.max_width = px(std::stod(v));
    else ADD_FAILURE() << k;
  }
  std::vector<GLAY_Unit> widths(GLAY_Unit assignable, bool fixed) const {
    std::vector<GLAY_Unit> w(grid.columns);
    glay__table_distribute(measure.data(), w.size(), assignable, fixed, w.data());
    return w;
  }
};

// "12.5 30": pixels, cut to two places as the layout units they are.
std::string text(GLAY_Unit u) {
  if (glay_unit_cmp(u, glay_unit_max()) == 0) {
    return "inf";
  }
  char s[40];
  std::snprintf(s, sizeof s, "%.2f", static_cast<double>(static_cast<long>(glay_unit_to_px(u) * 100 + 1e-6)) / 100);
  std::string t = s;
  while (t.back() == '0') t.pop_back();
  if (t.back() == '.') t.pop_back();
  return t;
}

std::string text(const std::vector<GLAY_Unit> & v) {
  std::string t;
  for (GLAY_Unit u : v) {
    t += (t.empty() ? "" : " ") + text(u);
  }
  return t;
}

// "min max percent" of each column, and `c` for a constrained one.
std::string text(const std::vector<GLAY_TableColumnMeasure> & v) {
  std::string t;
  for (const GLAY_TableColumnMeasure & c : v) {
    char s[90];
    std::snprintf(s, sizeof s, "%s%s/%s", t.empty() ? "" : " ", text(c.min).c_str(), text(c.max).c_str());
    t += s;
    if (c.percent) {
      std::snprintf(s, sizeof s, ":%.6g%%", static_cast<double>(c.percent) / 4294967296.0);
      t += s;
    }
    t += c.constrained ? "c" : "";
  }
  return t;
}

struct Measured {
  const char * columns, * body, * expected;
  double spacing = 0;
};

std::string measured(const Measured & m) {
  return text(Table(m.columns, m.body, false, m.spacing).measure);
}

// CSS Tables 3, "Computing cell measures" and the measures "based on cells of span up to 1".
TEST(TableWidth, ColumnsFromCellsOfOneColumn) {
  for (const Measured & m : std::vector<Measured>{
           // "max(min-width, min-content width) adjusted by the cell intrinsic offsets", and the larger of the cells.
           {"", "20/40,p6 | 10/60 | 5,n30", "30/60"},
           // "a table-cell in a constrained column is max(min-width, width, min-content width, ...)"; an auto cell there
           // has no width to add, so its max-content width does not count.
           {"", "10/200,w50 | 60/120", "60/60c"},
           {"", "10/200,w50 | 30/120", "30/50c"},
           {"", "40/80,w30", "40/40c"},
           // A percentage does not constrain, and the largest counts. 0% is no percentage.
           {"", "10/90,w20% | 5/8,w30%", "10/90:30%"},
           {"", "10/90,w0%", "10/90"},
           // max-width caps the contents too, min-width wins over it (td-max-width-auto-layout, td-min-width-auto-layout).
           {"", "4,w50,x1", "1/1c"},
           {"", "4,w50,x100", "4/50c"},
           {"", "4,w200,n150,x100", "150/150c"},
           {"", "60/100,x40", "40/40"},
           {"", "4,w50,n150,p10", "160/160c"},
           // Not "the outer min-content width of a table-column is max(min-width, width)": a width is no minimum. Probe c,
           // `col` of 100px over a cell of 20, in tables of 30 to 200.
           {"-,w100", "20/40", "20/100c"},
           {"-,n60", "20", "60/60"},
           {"-,w100,x60", "20", "20/60c"}, // the text; Chromium has 20/100
           {"-,w20%", "10", "10/10:20%"},
           // A group counts for a column that is auto, as in computing-column-measure-0, tests one to four.
           {"-,w10,g1", "0,w1", "0/10c"},
           {"-,w1,g10", "0,w1", "0/1c"},
           {"-,w1,g1", "0,w10", "0/10c"},
           {"-,g10", "0,w1", "0/10c"},
           {"-,g20%", "5", "5/5:20%"},
           {"-,w5%,g20%", "5", "5/5:5%"},
           // Two columns of one box, and a column no box defines.
           {"-,w30,s2", "1 2 3", "1/30c 2/30c 3/3"},
       }) {
    EXPECT_EQ(measured(m), m.expected) << m.columns << " : " << m.body;
  }
}

// "For min-content and max-content widths it should refer to the rules for distributing excess width to columns". Each
// value is what both browsers show, read back from the widths of a table of 1px (min) or of auto width (max).
TEST(TableWidth, ColumnsFromSpanningCells) {
  for (const Measured & m : std::vector<Measured>{
           // Unconstrained columns grow with their max-content widths.
           {"", "2*200 | 20 60", "50/50 150/150"},
           {"", "2*100/200 | 10/20 30/60", "25/50 75/150"},
           // First up to the max-content widths, 60 of 80: halfway from 20 40 to 40 80.
           {"", "2*90 | 20/40 40/80", "30/40 60/80"},
           // A constrained column stays while there is another; when all are, they grow alike.
           {"", "2*250 | 0,w50 20", "50/50c 200/200"},
           {"", "2*300 | 0,w50 0,w100", "100/100c 200/200c"},
           // An auto cell over constrained columns asks for its min-content width only; one with a width, for that.
           {"", "2*100/200 | 0,w50 0,w60", "45.45/50c 54.54/60c"},
           {"", "2*100/200 | 20 0,w60", "40/140 60/60c"},
           {"", "2*100/200,w100 | 20 30", "40/40 60/60"},
           {"", "2*0,w100 | 20 30", "20/40 30/60"},
           // computing-column-measure and colspan-fixed-column-min-content: 80 beside 10 fixed, and so on.
           {"", "2*100 | 0,w50 0", "50/50c 50/50"},
           {"", "2*100/200 | 0,w50 20", "50/50c 50/150"},
           // A percentage column takes that part of the cell, then the others grow.
           {"", "2*100 | 10,w50% 10", "50/50:50% 50/50"},
           {"", "2*100 | 10,w50% 10,w20%", "71.42/71.42:50% 28.57/28.57:20%"},
           // computing-column-measure-1, test one: 51 over 10 and 20 is 17 and 34.
           {"-,w10 -,w20", "0,w1 0,w2 | 2*0,w51", "0/17c 0/34c"},
           // The spacing between is the cell's: 100 - 10 is shared.
           {"", "2*100 | 20 20", "45/45 45/45", 10},
           {"", "2*15 | 0 0", "2.5/2.5 2.5/2.5", 10},
           {"", "2*5 | 0 0", "0/0 0/0", 10},
           // Spans of 2 before spans of 3: 100 makes 50 50, and then 300 shares 50 50 10 out as 136.36 136.36 27.27.
           {"", "3*300 | 2*100 | 10 10 10", "136.35/136.35 136.35/136.35 27.28/27.28"},
           // Spans of one length do not see each other, and the larger contribution counts.
           {"", "2*100 0 | 0 2*60 | 10 10 10", "50/50 50/50 30/30"},
           {"", "2*100 0 | 0 2*160 | 10 10 10", "50/50 80/80 80/80"},
           // Nothing at all in the columns: equal parts.
           {"", "2*100 | 0 0", "50/50 50/50"},
       }) {
    EXPECT_EQ(measured(m), m.expected) << m.body;
  }
}

// "intrinsic percentage width of a column based on cells of span up to N", and of the column.
TEST(TableWidth, Percentages) {
  for (const Measured & m : std::vector<Measured>{
           // "Multiply by the ratio of the column's non-spanning max-content width ..."
           {"", "2*0,w50% 0 | 20 60 20", "20/20:12.5% 60/60:37.5% 20/20"},
           // "Subtract the intrinsic percentage width ... of all columns that the cell spans"
           {"", "2*0,w50% 0 | 20,w10% 60 20", "20/20:10% 60/60:40% 20/20"},
           {"", "2*0,w19% 0 | 20,w20% 60 20", "20/20:20% 60/60 20/20"},
           // "if this ratio is undefined because the denominator is zero, instead use the 1 divided by the number"
           {"", "2*0,w50% 0 | 0 0 20", "0/0:25% 0/0:25% 20/20"},
           {"", "3*0,w50% 0 | 0,w20% 0 0 20", "0/0:20% 0/0:15% 0/0:15% 20/20"},
           // By the text the 500 of the other row's span would not count ("non-spanning"); in both browsers it does.
           {"", "3*0,w30% | 2*500 0 | 10 10 10", "250/250:14.7059% 250/250:14.7059% 10/10:0.588235%"},
           // Columns with percentages wide enough together still take their parts of a span, and what that leaves: 40% of 150 is
           // 60, less than the 83 of the second, and the 7 over are shared.
           {"", "2*30/150 | 55/88,w40% 83,w40%", "55/88:40% 83/86.5:40%"},
           // The max-content width of an auto cell over a length and a percentage widens the second; a length's, the first.
           {"", "2*10/200 | 10,w15 10,w30%", "10/15c 10/185:30%"},
           {"", "2*10,w100 | 10,w15 10,w30%", "10/70c 10/30:30%"},
           {"", "2*127 | 10,w15 79,w30%", "48/48c 79/79:30%"},
           // "100% minus the sum of the intrinsic percentage width of all prior columns"
           {"", "1,w60% 1,w60% 1,w10%", "1/1:60% 1/1:40% 1/1"},
           {"", "1,w500% 1", "1/1:100% 1/1"},
       }) {
    EXPECT_EQ(measured(m), m.expected) << m.body;
  }
}

struct Case {
  const char * columns, * body;
  double width; // the table's; 0 for auto
  const char * expected;
  double spacing = 0;
};

std::string laid_out(const Case & k, bool fixed) {
  Table t(k.columns, k.body, fixed, k.spacing);
  GLAY_TableSum s = glay__table_sum(t.measure.data(), t.measure.size(), true);
  GLAY_Unit spacing = px(k.spacing * (t.grid.columns + 1));
  GLAY_TableUsedWidth u{};
  u.grid_min = glay_unit_add(s.min, spacing, nullptr);
  u.grid_max = glay_unit_add(s.max, spacing, nullptr);
  u.has_width = k.width != 0;
  u.width = px(k.width);
  u.max_width = glay_unit_max();
  u.available = px(2000);
  return text(t.widths(glay_unit_sub(glay__table_used_width(&u), spacing, nullptr), fixed));
}

// Tables both browsers lay out so (within their own rounding).
TEST(TableWidth, AutoTables) {
  for (const Case & k : std::vector<Case>{
           // "distributing excess width", rule by rule.
           {"", "0,w50 20 60", 300, "50 62.5 187.5"},
           {"", "0,w50 0 0", 300, "50 125 125"},
           {"", "0 20", 300, "0 300"},
           {"", "0,w50 0,w100", 300, "100 200"},
           {"", "0,w50 10,w10%", 300, "270 30"},
           {"", "10,w10% 10,w20%", 300, "100 200"},
           {"", "0,w0 0,w20", 200, "0 200"},
           {"-,w40", "", 200, "200"},
           // computing-column-measure-1, test two.
           {"-,w10 -", "0,w1 0 | 2*0,w51", 0, "10 41"},
           // Below the max-content guess: between two neighboring guesses.
           {"", "20/40 40/80 10/50,w50", 100, "20 40 40"},
           {"", "20/40 40/80 10,w20%", 100, "26.65 53.34 20"},
           {"", "20/40 40/80 10,w50%", 75, "20 40 15"},
           {"", "20,w50 10/30", 40, "30 10"},
           {"", "20/40 20/40", 50, "25 25"},
           {"", "20/40,w50% 40/80", 100, "50 50"},
           // Never below the minimum.
           {"", "20/40 40/80", 10, "20 40"},
           // Percentages over 100: 60% and 40% of 200, less what the auto column needs.
           {"", "10,w60% 10,w60% 20", 200, "107.76 72.23 20"},
           // A percentage of 0 is auto.
           {"", "20,w0% 20", 200, "100 100"},
           // width: auto, where a percentage makes the table wide enough for the contents.
           {"", "20,w50% 60", 0, "60 60"},
           {"", "40,w20% 20", 0, "40 160"},
           {"", "10,w50% 60", 0, "60 60", 10},
           {"", "50,w1% 60", 0, "50 1950"},
           {"", "30,w60% 30,w40% 0", 0, "45 30 0"},
           {"", "20,w100%", 0, "20"},
           {"", "10,w50% 0,w50", 0, "50 50"},
           {"", "2*200 30 | 10,w50% 10 0", 0, "130 100 30"},
           {"", "2*300,w50% 40 | 20 60 0", 0, "75 225 300"},
           {"", "40/80,w50%,x60 10", 0, "60 60"},
           // Spacing is not a column's.
           {"", "0,w50% 0", 230, "100 100", 10},
       }) {
    EXPECT_EQ(laid_out(k, false), k.expected) << k.body << " in " << k.width;
  }
}

// The text's GRIDMAX is "the sum of the max-content width of all the columns", which a percentage does not enlarge. Both
// browsers enlarge a table of auto width by it, and none of `max-content` width: probes k, kn and kf, a cell of 20 with
// 25% beside one of 60 as a block, float, inline table, absolute box, flex item and grid item.
TEST(TableWidth, Sums) {
  auto sum = [](const char * body) {
    Table t("", body, false);
    GLAY_TableSum s = glay__table_sum(t.measure.data(), t.measure.size(), false);
    return text(std::vector<GLAY_Unit>{s.min, s.max, glay__table_sum(t.measure.data(), t.measure.size(), true).max});
  };
  EXPECT_EQ(sum("10/20 30/40"), "40 60 60");
  EXPECT_EQ(sum("10/20,w50% 30/40"), "40 60 80");  // 40 is the other half
  EXPECT_EQ(sum("10/50,w50% 30/40"), "40 90 100"); // 50 is a half
  EXPECT_EQ(sum("10/20,w100% 30/40"), "40 60 inf");
  EXPECT_EQ(sum("10/20,w100% 0"), "10 20 20");
  EXPECT_EQ(sum("10,w60% 10,w60% 10"), "30 30 inf");
  EXPECT_EQ(sum("10,w90%"), "10 10 11.12"); // the least width of which 90% is 10: rounded up
  EXPECT_EQ(sum(""), "0 0 0");
  // No unit is added for a percentage that is no multiple of 2^-32: 128px is 0.2% of 64000px.
  EXPECT_EQ(sum("128,w0.2%"), "128 128 64000");
}

// CSS 2 17.5.2.1 and "Changes to width distribution in fixed mode". The contents (999) never matter.
TEST(TableWidth, FixedTables) {
  for (const Case & k : std::vector<Case>{
           // "A column element with a value other than auto for the width property sets the width for that column.
           // Otherwise, a cell in the first row ..."
           {"-,w50", "999,w100 999", 300, "50 250"},
           {"-,w100", "999,w50 999", 300, "100 200"},
           {"-,w50%", "999,w100 999", 300, "150 150"},
           {"-,g80", "999,w50 999", 300, "50 250"},
           {"", "999,w100 999 | 999 999,w250", 300, "100 200"},
           // "If the cell spans more than one column, the width is divided over the columns."
           {"", "2*999,w100 999 | 999 999 999", 300, "45 45 170", 10},
           {"-,w30", "2*999,w100 999 | 999 999 999", 300, "30 50 220"},
           {"", "2*999,w40% 999 | 999 999 999", 300, "60 60 180"},
           {"", "3*999,w10 999", 300, "0 0 0 250", 10},
           {"", "2*999,w100,p40 0,w100", 240, "70 70 100"},
           {"-,w25% -,w25 -,w25 -", "4*0,w50% 0", 400, "100 25 25 50 200"},
           // "Any remaining columns equally divide the remaining horizontal table space"
           {"", "999 999 999", 90, "30 30 30"},
           {"", "999,p200 999", 300, "150 150"},
           {"", "999,p100 999,w280", 300, "20 280"},
           {"", "0,n150 0", 300, "150 150"},
           {"", "0,w100,x60 0", 300, "60 240"},
           {"-,w50,x20", "0 0", 300, "50 250"}, // not of a column box
           {"-,w50,n80", "0 0", 300, "80 220"},
           {"", "0,w100,n160 0", 300, "160 140"},
           {"", "0,w50% 0", 230, "100 100", 10},
           {"", "0,w100 0,w50% 0", 300, "100 150 50"},
           // Not "Cells ignore their border and padding size if their width is a percentage", but probe f4: both browsers
           // add them. Not of a border box, nor to the percentage of a column box.
           {"", "0,w10%,p20 0", 300, "50 250"},
           {"", "0,w50%,p20 0", 300, "170 130"},
           {"", "0,w90%,p20 0", 300, "290 10"},
           {"", "0,w95%,p20 0", 300, "300 0"},
           {"", "0,w100%,p20 0", 300, "300 0"},
           {"", "0,w0%,p20 0", 300, "20 280"},
           {"", "0,w50%,p30 0", 300, "180 120"},
           {"", "0,w50%,p20,b 0", 300, "150 150"},
           {"-,w50%", "0,p20 0", 300, "150 150"},
           {"-,w50%", "0,w50%,p20 0", 300, "150 150"},
           {"", "0,w20%,p20 0,w100", 300, "80 220"},
           {"", "0,w50%,p20 0", 300, "155 115", 10},
           {"", "0,w0%,p20 0,w50", 300, "20 280"},
           // Where they are apart the text decides, as Firefox has it: the offsets aside, the rest by percentage; and
           // none for a cell of two columns.
           {"", "0,w50%,p20 0,w50%", 300, "160 140"},
           {"", "0,w50%,p20 0,w30%", 300, "195 105"},
           {"", "0,w20%,p20 0,w20%", 300, "160 140"},
           {"", "0,w50%,p20 0,w100 0,w50%,p40", 300, "90 100 110"},
           {"", "2*0,w40%,p20 0", 300, "60 60 180"},
           {"", "0,w0%,p20 0,w0%,p40", 300, "140 160"},
           {"", "0,w10%,p20 0,w0%,p40 0,w10", 300, "50 40 210"},
           // Probe f5: they do not widen the table, and take what the lengths leave.
           {"", "0,w50%,p20 0", 1, "1 0"},
           {"", "0,w50%,p20 0", 30, "30 0"},
           {"", "0,w50%,p20 0", 60, "50 10"},
           {"", "0,w100 0,w50%,p20", 1, "100 0"},
           {"", "0,w100 0,w50%,p20", 110, "100 10"},
           {"", "0,w100 0,w50%,p20", 130, "100 30"},
           {"", "0,w100 0,w50%,p20", 200, "100 100"},
           {"", "0,w50%,p20 0,w20%,p40", 30, "10 20"}, // by hand
           // "resolved relative to their percentage value such that the sum of columns width meets the assignable width"
           {"", "0,w80% 0,w60%", 280, "160 120"},
           {"", "0,w80% 0,w60% 0", 280, "160 120 0"},
           {"", "0,w100 0,w80% 0,w40%", 220, "100 80 40"},
           {"", "0,w100 0,w80% 0", 200, "100 100 0"},
           // "if there are columns with non-zero length widths ... proportionally to width", then percentages, then equally
           {"", "0,w100 0,w50", 300, "200 100"},
           {"", "0,w20% 0,w10%", 300, "200 100"},
           {"", "0,w0 0,w0", 300, "150 150"},
           {"", "0,w0 0,w100", 300, "0 300"},
           {"", "0,w0% 0,w50", 300, "0 300"},
           {"", "0,w0% 0", 300, "0 300"},
           {"", "0,w0% 0,w50%", 300, "0 300"},
           // fixed-layout-excess-width-distribution-001: 10%, 20px, 10px of 300.
           {"", "0,w20 0,w10 0,w10%", 300, "180 90 30"},
           // "The width of the table is then the greater of the value of the width property ... and the sum"
           {"", "0,w200 0 0,w200", 300, "200 0 200"},
           // Columns the first row does not reach, and no first row.
           {"", "0,w100 | 0 0 0", 300, "100 100 100"},
           {"-,w50 -", "", 300, "50 250"},
           {"-,w0% -", "", 300, "0 300"},
       }) {
    EXPECT_EQ(laid_out(k, true), k.expected) << k.columns << " : " << k.body << " in " << k.width;
  }
}

// Which column boxes keep their columns: probes m5 t1 to t70. A `min-width` alone does so in the text and Firefox, not in
// Chromium.
TEST(TableWidth, SizedColumns) {
  auto sized = [](const char * column) { return Table(column, "", false).columns[0].sized; };
  for (const char * yes : {"-,w30", "-,w20%", "-,n30", "-,g30", "-,g20%", "-,w0,n30"}) {
    EXPECT_TRUE(sized(yes)) << yes;
  }
  for (const char * no : {"-", "-,w0", "-,w0%", "-,x30", "-,g0", "-,w0,g30"}) {
    EXPECT_FALSE(sized(no)) << no;
  }
}

// "Computing the table width".
TEST(TableWidth, UsedWidth) {
  GLAY_TableUsedWidth u{px(100), px(400), px(0), false, px(0), px(0), glay_unit_max(), px(300)};
  EXPECT_EQ(text(glay__table_used_width(&u)), "300"); // min(GRIDMAX, the containing block)
  u.available = px(500);
  EXPECT_EQ(text(glay__table_used_width(&u)), "400");
  u.available = px(50);
  EXPECT_EQ(text(glay__table_used_width(&u)), "100"); // GRIDMIN
  u.caption_min = px(150);
  EXPECT_EQ(text(glay__table_used_width(&u)), "150");
  u.min_width = px(160);
  EXPECT_EQ(text(glay__table_used_width(&u)), "160");
  u.has_width = true;
  u.width = px(700);
  EXPECT_EQ(text(glay__table_used_width(&u)), "700"); // whatever is available
  u.max_width = px(200);
  EXPECT_EQ(text(glay__table_used_width(&u)), "200");
  u.max_width = px(120);
  EXPECT_EQ(text(glay__table_used_width(&u)), "160");
}

struct Track {
  double size;
  bool collapsed;
};

// "Positioning of cells, captions and other internal table boxes": "the widths of all previous visible columns" and
// "border-spacing times the amount of previous visible columns plus one"; a cell has "border-spacing times the amount of
// spanned visible columns minus one".
TEST(TableWidth, Places) {
  auto place = [](std::vector<Track> v, double start, double spacing, size_t first = 0, size_t count = 0) {
    std::vector<GLAY_Unit> sizes;
    std::vector<GLAY_TableTrack> t;
    for (Track k : v) {
      sizes.push_back(px(k.size));
      t.push_back({glay_unit_zero(), glay_unit_zero(), k.collapsed});
    }
    GLAY_Unit end = glay__table_place(sizes.data(), v.size(), px(start), px(spacing), t.data());
    if (count) {
      GLAY_Unit at, size;
      glay__table_extent(t.data(), first, count, px(spacing), &at, &size);
      return text(at) + "+" + text(size);
    }
    std::string s;
    for (const GLAY_TableTrack & k : t) {
      s += text(k.start) + "+" + text(k.size) + " ";
    }
    return s + text(end);
  };
  std::vector<Track> v{{30, false}, {40, true}, {50, false}, {60, true}};
  EXPECT_EQ(place(v, 3, 10), "13+30 53+0 53+50 113+0 113");
  EXPECT_EQ(place(v, 3, 10, 0, 3), "13+90");
  EXPECT_EQ(place(v, 3, 10, 0, 4), "13+90"); // the last is not visible
  EXPECT_EQ(place(v, 3, 10, 0, 2), "13+30");
  EXPECT_EQ(place(v, 3, 10, 1, 2), "53+50");
  EXPECT_EQ(place(v, 3, 10, 1, 1), "53+0");
  EXPECT_EQ(place({{30, true}, {40, true}}, 0, 10, 0, 2), "10+0");
  EXPECT_EQ(place({{30, true}, {40, true}}, 0, 10), "10+0 10+0 10");
  EXPECT_EQ(place({{30, false}, {40, false}}, 5, 0), "5+30 35+40 75");
  EXPECT_EQ(place({}, 5, 10), "5"); // "containing at least one column"
}

// Shares: exact against 128 bits, and never more than a unit from the exact share.
TEST(TableShare, AgainstWideArithmetic) {
#ifdef __SIZEOF_INT128__
  __extension__ typedef unsigned __int128 Wide;
  std::mt19937_64 rng(5);
  for (int i = 0; i < 200000; i++) {
    uint64_t a = rng() >> (rng() % 64), b = rng() >> (rng() % 64), add = rng() >> (rng() % 64), c = (rng() >> (rng() % 64)) | 1;
    Wide q = (static_cast<Wide>(a) * b + add) / c;
    ASSERT_EQ(glay__mul_div64(a, b, add, c), q > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(q)) << a << " " << b << " " << add << " " << c;
  }
#else
  GTEST_SKIP() << "no 128-bit integers to compare with";
#endif
}

TEST(TableShare, DivisionAgainstWideArithmetic) {
#ifdef __SIZEOF_INT128__
  __extension__ typedef unsigned __int128 Wide;
  std::mt19937_64 rng(6);
  auto wide = [&] {
    Wide w = (static_cast<Wide>(rng()) << 64) | rng();
    return w >> (rng() % 128);
  };
  auto parts = [](Wide w) { return GLAY_Wide{static_cast<uint64_t>(w >> 64), static_cast<uint64_t>(w)}; };
  for (int i = 0; i < 200000; i++) {
    Wide a = wide(), b = wide() | 1, q = a / b;
    ASSERT_EQ(glay__wide_div(parts(a), parts(b)), q > UINT64_MAX ? UINT64_MAX : static_cast<uint64_t>(q));
  }
#else
  GTEST_SKIP() << "no 128-bit integers to compare with";
#endif
}

TEST(TableShare, SharesAddUp) {
  GLAY_Shares s{100, 7, 0, 0};
  EXPECT_EQ(glay__next_share(&s, 1), 14u); // 14.28
  EXPECT_EQ(glay__next_share(&s, 0), 0u);
  EXPECT_EQ(glay__next_share(&s, 2), 28u); // 42.86
  EXPECT_EQ(glay__next_share(&s, 4), 58u);
  GLAY_Shares none{0, 0, 0, 0};
  EXPECT_EQ(glay__next_share(&none, 5), 0u);
}

TEST(TableWidth, PercentagesAsNumbers) {
  EXPECT_EQ(glay__table_percent(100), GLAY_TABLE_PERCENT_ALL);
  EXPECT_EQ(glay__table_percent(0.5), GLAY_TABLE_PERCENT_ALL / 200);
  EXPECT_EQ(glay__table_percent(-3), 0u);
  EXPECT_EQ(glay__table_percent(1e300), GLAY_TABLE_PERCENT_ALL * 10000);
  EXPECT_EQ(glay__table_percent(std::strtod("nan", nullptr)), 0u);
  // 0.2% is no multiple of 2^-32, and is 128 of 64000 all the same.
  EXPECT_EQ(laid_out({"", "0,w0.2% 0", 64000, "", 0}, true), "128 63872");
}

int64_t total(const std::vector<GLAY_Unit> & v) {
  int64_t s = 0;
  for (GLAY_Unit u : v) {
    s += glay_unit_to_raw(u);
  }
  return s;
}

// Random tables: the widths add up to the assignable width, no column is below its minimum, no wider table gives a
// column less, and every spanning cell has its min-content width once the columns have theirs.
TEST(TableWidth, RandomTables) {
  std::mt19937 rng(3);
  auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  size_t spanning = 0, percents = 0, capped = 0;
  for (int round = 0; round < 4000; round++) {
    std::string cols, body;
    for (int i = pick(4); i > 0; i--) {
      static const char * const kinds[] = {"- ", "-,w30 ", "-,w20% ", "-,n25 ", "-,g40 ", "-,w0 "};
      cols += kinds[pick(6)];
    }
    for (int y = 1 + pick(4); y > 0; y--) {
      for (int x = 1 + pick(4); x > 0; x--) {
        int min = pick(60);
        body += std::to_string(1 + pick(3)) + "*" + std::to_string(min) + "/" + std::to_string(min + pick(90));
        static const char * const kinds[] = {"", "", "", ",w45", ",w13.3%", ",w55%", ",n33", ",x21", ",p7"};
        body += std::string(kinds[pick(9)]) + " ";
      }
      body += y > 1 ? "| " : "";
    }
    SCOPED_TRACE(cols + " : " + body);
    double spacing = pick(3) * 2.5;
    Table t(cols, body, false, spacing);
    int64_t min = 0;
    uint64_t percent = 0;
    for (const GLAY_TableColumnMeasure & c : t.measure) {
      ASSERT_LE(glay_unit_cmp(c.min, c.max), 0);
      min += glay_unit_to_raw(c.min);
      percent += c.percent;
    }
    ASSERT_LE(percent, GLAY_TABLE_PERCENT_ALL);
    capped += percent == GLAY_TABLE_PERCENT_ALL;
    percents += percent != 0;
    std::vector<GLAY_Unit> last;
    for (double w : {0.0, 50.0, 100.0, 133.0, 180.0, 260.0, 500.0, 2000.0}) {
      std::vector<GLAY_Unit> v = t.widths(px(w), false);
      ASSERT_EQ(total(v), std::max<int64_t>(min, glay_unit_to_raw(px(w)))) << w;
      for (size_t c = 0; c < v.size(); c++) {
        ASSERT_GE(glay_unit_cmp(v[c], t.measure[c].min), 0) << w;
        if (!last.empty()) {
          ASSERT_GE(glay_unit_to_raw(v[c]) + 2, glay_unit_to_raw(last[c])) << w; // two edges, each floored
        }
      }
      last = v;
    }
    for (size_t i = 0; i < t.grid.cells; i++) {
      const GLAY_TableArea & at = t.grid.areas[i];
      const GLAY_TableCellWidth & cell = t.cells[i];
      GLAY_Unit has = px(spacing * (at.columns - 1));
      for (uint32_t c = at.column; c < at.column + at.columns; c++) {
        has = glay_unit_add(has, t.measure[c].min, nullptr);
      }
      GLAY_Unit asks = glay_unit_add(glay_unit_max_of(cell.size.min_width, glay_unit_min_of(cell.size.max_width, cell.min_content)), cell.offsets, nullptr);
      ASSERT_GE(glay_unit_cmp(has, asks), 0) << i;
      spanning += at.columns > 1;
    }
    // In fixed mode too, but for the minimums, which are the lengths.
    Table f(cols, body, true, spacing);
    int64_t lengths = 0;
    for (const GLAY_TableColumnMeasure & c : f.measure) {
      lengths += glay_unit_to_raw(c.max);
    }
    for (double w : {0.0, 77.7, 200.0, 2000.0}) {
      ASSERT_EQ(total(f.widths(px(w), true)), std::max<int64_t>(lengths, glay_unit_to_raw(px(w)))) << w;
    }
  }
  EXPECT_GT(spanning, 1000u);
  EXPECT_GT(percents, 1000u);
  EXPECT_GT(capped, 100u);
}

// The largest lengths and percentages there are: everything saturates, and nothing is negative.
TEST(TableWidth, ExtremeLengths) {
  Table t("-,w33554431 -,g33554431", "33554431,p33554431 3*33554431,w33554431,p33554431 5 | 3*0,w999999% 1,w999999% 2*1 | 0 0 0 0 0", false, 33554431);
  EXPECT_EQ(t.grid.columns, 5u); // no cell originates in the sixth
  for (bool percentages : {false, true}) {
    GLAY_TableSum s = glay__table_sum(t.measure.data(), t.measure.size(), percentages);
    EXPECT_EQ(text(s.min), "inf");
    EXPECT_EQ(text(s.max), "inf");
  }
  for (GLAY_Unit w : {glay_unit_max(), glay_unit_zero(), glay_unit_min()}) {
    for (bool fixed : {false, true}) {
      for (GLAY_Unit u : t.widths(w, fixed)) {
        EXPECT_GE(glay_unit_cmp(u, glay_unit_zero()), 0);
      }
    }
  }
  std::vector<GLAY_Unit> v(5, glay_unit_max());
  std::vector<GLAY_TableTrack> tracks(5);
  EXPECT_EQ(text(glay__table_place(v.data(), 5, glay_unit_max(), glay_unit_max(), tracks.data())), "inf");
}

TEST(TableWidth, NoColumns) {
  Table t("", "", false);
  EXPECT_EQ(t.grid.columns, 0u);
  EXPECT_TRUE(t.widths(px(100), false).empty());
  EXPECT_TRUE(t.widths(px(100), true).empty());
}

TEST(TableWidth, EveryAllocationMayFail) {
  Table t("", "3*300 | 2*100 1 | 10 10 10", false);
  std::vector<GLAY_TableColumnMeasure> out(3);
  Heap whole;
  ASSERT_EQ(glay__table_measure(&whole.a, &t.in, out.data(), nullptr, nullptr), GLAY_OK);
  EXPECT_EQ(whole.live, 0);
  ASSERT_EQ(whole.calls, 6);
  for (long i = 0; i < whole.calls; i++) {
    Heap h;
    h.fail_at = i;
    GLAY_Error e{};
    EXPECT_EQ(glay__table_measure(&h.a, &t.in, out.data(), nullptr, &e), GLAY_ERR_OOM) << i;
    EXPECT_EQ(e.result, GLAY_ERR_OOM);
    EXPECT_EQ(h.live, 0) << i;
  }
}

// Many cells over the same columns cost what one does; and spans of 1000 at every column, 1000 columns' work each.
TEST(TableWidth, WhatSpansCost) {
  auto steps = [](size_t rows, uint32_t span, uint32_t columns) {
    Table t;
    t.rows.push_back({columns, 0});
    t.spans.assign(columns, {1, 1});
    for (size_t y = 0; y < rows; y++) {
      uint32_t before = static_cast<uint32_t>(y % (columns - span + 1));
      t.rows.push_back({before ? 2u : 1u, 0});
      if (before) {
        t.spans.push_back({before, 1});
      }
      t.spans.push_back({span, 1});
    }
    for (size_t i = 0; i < t.spans.size(); i++) {
      t.cells.push_back({no_size(), false, px(static_cast<double>(i % 97) * 10), px(static_cast<double>(i % 89) * 20), px(1), glay_unit_zero(), false, false});
    }
    t.form(false);
    size_t n = 0;
    EXPECT_EQ(glay__table_measure(nullptr, &t.in, t.measure.data(), &n, nullptr), GLAY_OK);
    return n;
  };
  EXPECT_LT(steps(50000, 1000, 1000), 50000u + 1000 * 10); // all the same span
  size_t apart = steps(2000, 1000, 3000);
  EXPECT_LT(apart, 2 * 2000u * 1000 * 5 + 10000);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
