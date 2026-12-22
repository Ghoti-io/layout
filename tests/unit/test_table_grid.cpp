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

// Forming a table (table_grid.h): HTML's algorithm against a table of slots filled in one by one, over random spans; the
// examples of CSS 2 and CSS Tables 3; the end of a row group; merged columns; limits, failed allocations, and what huge
// spans cost.

#include <gtest/gtest.h>

#include "../../src/flow/table_grid.h"
#include "../../src/flow/table_slots.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

struct Heap {
  long calls = 0, live = 0, fail_at = -1;
  size_t bytes = 0; // asked for in all
  GLAY_Allocator a;
  Heap() : a{this, m, z, r, f} {
  }
  static void * m(void * c, size_t n) {
    Heap * h = static_cast<Heap *>(c);
    if (h->calls++ == h->fail_at) {
      return nullptr;
    }
    h->live++;
    h->bytes += n;
    return std::malloc(n);
  }
  static void * z(void * c, size_t n, size_t size) {
    void * p = m(c, n * size);
    return p ? std::memset(p, 0, n * size) : nullptr;
  }
  static void * r(void *, void *, size_t) {
    ADD_FAILURE() << "forming a table reallocates nothing";
    return nullptr;
  }
  static void f(void * c, void * p) {
    static_cast<Heap *>(c)->live -= p != nullptr;
    std::free(p);
  }
};

// A table as it is written: rows of cells {colspan, rowspan}, by group, and column boxes.
using Row = std::vector<GLAY_TableSpan>;
struct Source {
  std::vector<std::vector<Row>> groups;
  std::vector<GLAY_TableColumn> columns;
  GLAY_TableMerge merge = GLAY_TABLE_MERGE_SAME_CELLS;
  uint64_t max_cells = 1u << 22, max_span = 65534;
};

struct Formed {
  GLAY_TableGrid g{};
  GLAY_Result result = GLAY_OK;
  GLAY_Error error{};
  size_t steps = 0;
  const GLAY_Allocator * a;
  explicit Formed(const Source & s, const GLAY_Allocator * allocator = nullptr) : a(allocator) {
    std::vector<GLAY_TableRow> rows;
    std::vector<GLAY_TableSpan> cells;
    for (size_t i = 0; i < s.groups.size(); i++) {
      for (const Row & r : s.groups[i]) {
        rows.push_back({static_cast<uint32_t>(r.size()), static_cast<uint32_t>(i)});
        cells.insert(cells.end(), r.begin(), r.end());
      }
    }
    GLAY_TableGridInput in{};
    in.columns = s.columns.data();
    in.column_count = s.columns.size();
    in.rows = rows.data();
    in.row_count = rows.size();
    in.cells = cells.data();
    in.cell_count = cells.size();
    in.merge = s.merge;
    in.max_cells = s.max_cells;
    in.max_span = s.max_span;
    result = glay__table_grid(a, &in, &g, &steps, &error);
  }
  Formed(const Formed &) = delete;
  ~Formed() {
    glay__table_grid_free(a, &g);
  }
  // "row,column rowsxcolumns" of a cell.
  std::string at(size_t i) const {
    const GLAY_TableArea & c = g.areas[i];
    return std::to_string(c.row) + "," + std::to_string(c.column) + " " + std::to_string(c.rows) + "x" + std::to_string(c.columns);
  }
};

constexpr GLAY_TableSpan k1{1, 1};

// CSS Tables 3, "Dimensioning the row/column grid", the second example: a rowspan pushes the next row's cells along.
TEST(TableGrid, TheExampleOfCssTables) {
  Formed t({{{{{1, 2}, k1}, {k1, k1, k1}}}, {}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.rows, 2u);
  EXPECT_EQ(t.g.columns, 4u);
  EXPECT_EQ(t.at(0), "0,0 2x1");
  EXPECT_EQ(t.at(1), "0,1 1x1");
  EXPECT_EQ(t.at(2), "1,1 1x1");
  EXPECT_EQ(t.at(4), "1,3 1x1");
  EXPECT_EQ(t.g.first_cell[0], 0u);
  EXPECT_EQ(t.g.first_cell[1], 2u);
  EXPECT_EQ(t.g.first_cell[2], 5u);
}

// CSS 2 17.5's example of rule 5: cell 5 (colspan 2) runs into cell 2 (rowspan 2). HTML: "Those slots now have two cells
// overlapping".
TEST(TableGrid, CellsMayOverlap) {
  Formed t({{{{k1, {1, 2}, k1, k1}, {{2, 1}}}}, {}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.at(1), "0,1 2x1");
  EXPECT_EQ(t.at(4), "1,0 1x2");
  EXPECT_EQ(t.g.columns, 4u);
}

// CSS 2 17.5, rule 6: "A cell box cannot extend beyond the last row box of a table or row group; the user agents must
// shorten it until it fits." And HTML's rowspan of 0: the cell grows to the end of the group.
TEST(TableGrid, ACellEndsWithItsGroup) {
  Formed t({{{{{1, 9}, {1, 0}, k1}, {k1}, {k1}}, {{{1, 0}, {1, 2}}}, {{k1}}}, {}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.rows, 5u);
  EXPECT_EQ(t.at(0), "0,0 3x1");
  EXPECT_EQ(t.at(1), "0,1 3x1");
  EXPECT_EQ(t.at(3), "1,2 1x1");
  EXPECT_EQ(t.at(5), "3,0 1x1"); // alone in its group
  EXPECT_EQ(t.at(6), "3,1 1x1");
  EXPECT_EQ(t.at(7), "4,0 1x1"); // nothing reaches into the next group
}

// Spans of 0 and absent spans count as 1 for columns (HTML: "or returned zero ... let colspan be 1").
TEST(TableGrid, AZeroColspanIsOne) {
  Formed t({{{{{0, 1}, k1}}}, {{0, false}, {2, false}}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.at(0), "0,0 1x1");
  EXPECT_EQ(t.at(1), "0,1 1x1");
  EXPECT_EQ(t.g.columns, 3u);
  EXPECT_EQ(t.g.column_box[0], 0u);
  EXPECT_EQ(t.g.column_box[1], 1u);
  EXPECT_EQ(t.g.column_box[2], 1u);
}

// Rows without cells are rows still, at the end too: "the table occupies exactly as many grid rows as there are row
// elements" (CSS 2 17.5, rule 1).
TEST(TableGrid, EmptyRowsStay) {
  Formed t({{{{}, {k1}, {}, {}}}, {}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.rows, 4u);
  EXPECT_EQ(t.g.columns, 1u);
  EXPECT_EQ(t.g.first_cell[1], 0u);
  EXPECT_EQ(t.g.first_cell[2], 1u);
  EXPECT_EQ(t.g.first_cell[4], 1u);
  EXPECT_EQ(t.at(0), "1,0 1x1");
}

TEST(TableGrid, NothingAtAll) {
  Formed none({{}, {}}), columns({{}, {{2, false}}}), row({{{{}}}, {}});
  ASSERT_EQ(none.result, GLAY_OK);
  EXPECT_EQ(none.g.rows + none.g.columns, 0u);
  ASSERT_EQ(columns.result, GLAY_OK);
  EXPECT_EQ(columns.g.columns, 2u);
  EXPECT_EQ(columns.g.rows, 0u);
  ASSERT_EQ(row.result, GLAY_OK);
  EXPECT_EQ(row.g.rows, 1u);
  EXPECT_EQ(row.g.columns, 0u);
}

// CSS Tables 3, "Track merging": "there is no table-column/table-row box defining the said track explicitly, and both the
// said track and the previous one are spanned by the exact same set of cells".
TEST(TableGrid, ColumnsNothingTellsApartAreMerged) {
  Source s{{{{{10, 1}, k1}, {{10, 1}, k1}}}, {}};
  Formed a(s);
  ASSERT_EQ(a.result, GLAY_OK);
  EXPECT_EQ(a.g.columns, 2u); // the table of css-tables/column-track-merging.html: 180px with 20px of spacing
  EXPECT_EQ(a.at(0), "0,0 1x1");
  EXPECT_EQ(a.at(3), "1,1 1x1");
  // "For tables in fixed mode ... every column is preserved."
  s.merge = GLAY_TABLE_MERGE_NONE;
  Formed f(s);
  ASSERT_EQ(f.result, GLAY_OK);
  EXPECT_EQ(f.g.columns, 11u);
  EXPECT_EQ(f.at(1), "0,10 1x1");
  EXPECT_EQ(f.at(0), "0,0 1x10");
}

// A cell that begins or ends inside a span keeps the columns on both sides apart.
TEST(TableGrid, AColumnIsKeptWhereACellBeginsOrEnds) {
  Formed t({{{{{5, 1}}, {k1}, {{3, 1}, k1}}}, {}});
  ASSERT_EQ(t.result, GLAY_OK);
  // Columns 0 | 1 2 | 3 | 4.
  EXPECT_EQ(t.g.columns, 4u);
  EXPECT_EQ(t.at(0), "0,0 1x4");
  EXPECT_EQ(t.at(2), "2,0 1x2");
  EXPECT_EQ(t.at(3), "2,2 1x1");
}

// What both browsers do (measured): `colspan=3` over a cell of 1, and over two cells of 1.
TEST(TableGrid, AColumnNoCellBeginsInMayBeMerged) {
  Source s{{{{{3, 1}}, {k1}}}, {}};
  EXPECT_EQ(Formed(s).g.columns, 2u);
  s.merge = GLAY_TABLE_MERGE_NO_ORIGIN;
  Formed one(s);
  EXPECT_EQ(one.g.columns, 1u);
  EXPECT_EQ(one.at(0), "0,0 1x1");
  s.groups[0][1].push_back(k1);
  Formed two(s);
  EXPECT_EQ(two.g.columns, 2u);
  EXPECT_EQ(two.at(0), "0,0 1x2");
}

// A column a box defines is merged only where the caller says so; one no box defines is merged into it.
TEST(TableGrid, ColumnsOfColumnBoxes) {
  Formed kept({{{{{4, 1}}}}, {{1, false}, {2, false}}});
  ASSERT_EQ(kept.result, GLAY_OK);
  EXPECT_EQ(kept.g.columns, 3u);
  EXPECT_EQ(kept.at(0), "0,0 1x3");
  EXPECT_EQ(kept.g.column_box[2], 1u);
  Formed merged({{{{k1}}}, {{3, true}, {1, false}, {2, true}}});
  ASSERT_EQ(merged.result, GLAY_OK);
  // The first by the cell, the two others of its box together, the box that does not merge with what follows it.
  EXPECT_EQ(merged.g.columns, 3u);
  EXPECT_EQ(merged.g.column_box[0], 0u);
  EXPECT_EQ(merged.g.column_box[1], 0u);
  EXPECT_EQ(merged.g.column_box[2], 1u);
}

TEST(TableGrid, ColumnsBeyondTheBoxesHaveNone) {
  Formed t({{{{k1, k1, k1}}}, {{2, false}}});
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.column_box[1], 0u);
  EXPECT_EQ(t.g.column_box[2], GLAY_TABLE_NONE);
}

// Every table against HTML's algorithm with a set of cells for each slot.
TEST(TableGrid, AgainstATableOfSlots) {
  std::mt19937 rng(7);
  auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  size_t overlapping = 0, merges = 0;
  for (int round = 0; round < 3000; round++) {
    Source s;
    s.merge = static_cast<GLAY_TableMerge>(pick(3));
    for (int i = pick(3); i > 0; i--) {
      s.columns.push_back({static_cast<uint32_t>(pick(4)), pick(2) == 0});
    }
    for (int i = 1 + pick(3); i > 0; i--) {
      std::vector<Row> group;
      for (int k = pick(6); k > 0; k--) {
        Row row;
        for (int c = pick(6); c > 0; c--) {
          row.push_back({static_cast<uint32_t>(pick(3) ? 1 : pick(12)), static_cast<uint32_t>(pick(2) ? 1 : pick(5))});
        }
        group.push_back(row);
      }
      s.groups.push_back(group);
    }
    Formed t(s);
    ASSERT_EQ(t.result, GLAY_OK);
    std::vector<std::vector<std::set<int>>> slots;
    size_t width = 0, y = 0;
    std::vector<bool> stays;
    for (const GLAY_TableColumn & c : s.columns) {
      for (uint32_t k = std::max(c.span, 1u); k; k--) {
        stays.push_back(!c.merges);
        width++;
      }
    }
    auto slot = [&](size_t row, size_t col) -> std::set<int> & {
      if (slots.size() <= row) slots.resize(row + 1);
      if (slots[row].size() <= col) slots[row].resize(col + 1);
      return slots[row][col];
    };
    struct Model { size_t row, column, rows, columns; };
    std::vector<Model> cells;
    for (const auto & group : s.groups) {
      size_t end = y + group.size();
      for (const Row & row : group) {
        size_t x = 0;
        for (const GLAY_TableSpan & c : row) {
          while (!slot(y, x).empty()) x++;
          Model m{y, x, c.rows ? std::min<size_t>(c.rows, end - y) : end - y, std::max(c.columns, 1u)};
          bool twice = false;
          for (size_t i = 0; i < m.rows; i++) {
            for (size_t k = 0; k < m.columns; k++) {
              twice |= !slot(y + i, x + k).empty();
              slot(y + i, x + k).insert(static_cast<int>(cells.size()));
            }
          }
          overlapping += twice;
          cells.push_back(m);
          x += m.columns;
          width = std::max(width, x);
        }
        y++;
      }
    }
    // Merge, comparing the sets of cells of each column with those of the one before.
    std::vector<size_t> number(width);
    size_t kept = 0;
    std::set<int> before;
    for (size_t x = 0; x < width; x++) {
      std::set<int> here;
      for (size_t row = 0; row < y; row++) {
        here.insert(slot(row, x).begin(), slot(row, x).end());
      }
      bool origin = std::any_of(cells.begin(), cells.end(), [&](const Model & m) { return m.column == x; });
      bool same = x && !(x < stays.size() && stays[x]) &&
          (s.merge == GLAY_TABLE_MERGE_SAME_CELLS ? here == before : s.merge == GLAY_TABLE_MERGE_NO_ORIGIN && !origin);
      merges += same;
      kept += !same;
      number[x] = kept - 1;
      before = here;
    }
    ASSERT_EQ(t.g.rows, y);
    ASSERT_EQ(t.g.columns, kept) << "round " << round;
    ASSERT_EQ(t.g.cells, cells.size());
    for (size_t i = 0; i < cells.size(); i++) {
      const Model & m = cells[i];
      ASSERT_EQ(t.at(i), std::to_string(m.row) + "," + std::to_string(number[m.column]) + " " + std::to_string(m.rows) + "x" +
          std::to_string(number[m.column + m.columns - 1] - number[m.column] + 1)) << "round " << round << " cell " << i;
    }
  }
  EXPECT_GT(overlapping, 300u);
  EXPECT_GT(merges, 1000u);
}

TEST(TableGrid, Limits) {
  Source s{{{{k1, k1}, {{3, 7}}}}, {}};
  s.max_cells = 3;
  EXPECT_EQ(Formed(s).result, GLAY_OK);
  Source column{{{{k1}, {k1}, {k1}}}, {}};
  column.max_cells = 2;
  EXPECT_EQ(Formed(column).result, GLAY_ERR_LIMIT); // three cells
  s.groups[0][0][1].columns = 3;
  Formed wide(s);
  EXPECT_EQ(wide.result, GLAY_ERR_LIMIT); // four columns
  EXPECT_STREQ(wide.error.field, "colspan");
  s.groups[0][0][1].columns = 1;
  s.max_span = 7;
  EXPECT_EQ(Formed(s).result, GLAY_OK);
  s.max_span = 6;
  Formed tall(s);
  EXPECT_EQ(tall.result, GLAY_ERR_LIMIT);
  EXPECT_STREQ(tall.error.field, "rowspan");
  Source c{{}, {{2, false}, {2, false}}};
  c.max_cells = 4;
  EXPECT_EQ(Formed(c).result, GLAY_OK);
  c.max_cells = 3;
  EXPECT_EQ(Formed(c).result, GLAY_ERR_LIMIT);
  c.max_cells = 4;
  c.max_span = 1;
  EXPECT_EQ(Formed(c).result, GLAY_ERR_LIMIT);
  // The largest spans there are, with no limit asked for: refused, and no arithmetic wraps.
  Source h{{{{{UINT32_MAX, UINT32_MAX}, {UINT32_MAX, UINT32_MAX}}}}, {{UINT32_MAX, false}, {UINT32_MAX, false}}};
  h.max_cells = h.max_span = UINT64_MAX;
  EXPECT_EQ(Formed(h).result, GLAY_ERR_LIMIT);
  h.columns.clear();
  EXPECT_EQ(Formed(h).result, GLAY_ERR_LIMIT);
}

TEST(TableGrid, RowsThatDoNotAddUp) {
  GLAY_TableRow row{2, 0};
  GLAY_TableSpan cell{1, 1};
  GLAY_TableGridInput in{};
  in.rows = &row;
  in.row_count = 1;
  in.cells = &cell;
  in.cell_count = 1;
  in.max_cells = in.max_span = 10;
  GLAY_TableGrid g{};
  EXPECT_EQ(glay__table_grid(nullptr, &in, &g, nullptr, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(g.areas, nullptr);
}

TEST(TableGrid, EveryAllocationMayFail) {
  Source s{{{{{9, 3}, {9, 2}}, {{30, 2}}, {k1}}}, {{2, false}}};
  Heap whole;
  {
    Formed t(s, &whole.a);
    ASSERT_EQ(t.result, GLAY_OK);
  }
  EXPECT_EQ(whole.live, 0);
  ASSERT_GT(whole.calls, 6);
  for (long i = 0; i < whole.calls; i++) {
    Heap h;
    h.fail_at = i;
    Formed t(s, &h.a);
    EXPECT_EQ(t.result, GLAY_ERR_OOM) << i;
    EXPECT_EQ(t.error.result, GLAY_ERR_OOM);
    EXPECT_EQ(t.g.areas, nullptr);
    EXPECT_EQ(h.live, 0) << i;
  }
}

// A row of `n` cells that all reach down through `n` rows of one cell each, which has to go past them: by slots that is
// n squared. And the same with every second column free, where the free ones fill up one row at a time.
TEST(TableGrid, HugeRowspansCostTheirCells) {
  size_t steps[2], bytes[2];
  for (int k = 0; k < 2; k++) {
    size_t n = k ? 32000 : 2000;
    Source s;
    s.groups.push_back({Row(n, {1, 65534})});
    for (size_t i = 0; i < n; i++) {
      s.groups[0].push_back({{1, i % 2 ? 1u : 0u}});
    }
    Heap h;
    {
      Formed t(s, &h.a);
      ASSERT_EQ(t.result, GLAY_OK);
      EXPECT_EQ(t.g.areas[n].column, n);
      // Row 1's cell reaches to the end, so row 2's goes past it, and row 3's beside row 2's, whose span is 1.
      EXPECT_EQ(t.g.areas[n + 1].column, n + 1);
      EXPECT_EQ(t.g.areas[n + 2].column, n + 1);
      EXPECT_EQ(t.g.areas[n].rows, n);
      steps[k] = t.steps;
    }
    bytes[k] = h.bytes;
  }
  RecordProperty("steps_2000", static_cast<int>(steps[0]));
  RecordProperty("steps_32000", static_cast<int>(steps[1]));
  EXPECT_LT(steps[1], steps[0] * 16 * 2);
  EXPECT_LT(steps[1], 64000u * 80);
  EXPECT_LT(bytes[1], bytes[0] * 16 * 3 / 2);
}

// Every other column free: the search passes over the taken ones by their subtrees.
TEST(TableGrid, AlternatingRowspans) {
  size_t n = 20000;
  Source s;
  Row first;
  for (size_t i = 0; i < n; i++) {
    first.push_back({1, i % 2 ? 1u : 0u});
  }
  s.groups.push_back({first});
  for (size_t i = 0; i < 50; i++) {
    s.groups[0].push_back(Row(n / 2, k1));
  }
  Formed t(s);
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.columns, n);
  EXPECT_EQ(t.g.areas[n].column, 1u);
  EXPECT_EQ(t.g.areas[n + 1].column, 3u);
  EXPECT_EQ(t.g.areas[t.g.cells - 1].column, n - 1);
  EXPECT_LT(t.steps, t.g.cells * 50);
}

// Wide cells: a thousand of 1000 columns are a million columns to place and a thousand to lay out.
TEST(TableGrid, HugeColspansAreMerged) {
  Source s{{{Row(1000, {1000, 65534}), {{1000, 1}}}}, {}};
  Formed t(s);
  ASSERT_EQ(t.result, GLAY_OK);
  EXPECT_EQ(t.g.columns, 1001u);
  EXPECT_LT(t.steps, 1001u * 100);
  s.groups[0][0].resize(4195, {1000, 1}); // past 2^22 columns
  EXPECT_EQ(Formed(s).result, GLAY_ERR_LIMIT);
}

// The line of slots against an array: covering, growing, and both searches.
TEST(TableSlots, AgainstAnArray) {
  std::mt19937 rng(11);
  for (int round = 0; round < 200; round++) {
    GLAY_TableSlots s{};
    s.allocator = glay_allocator_default();
    std::vector<uint32_t> model;
    EXPECT_EQ(glay__table_slots_free_from(&s, 3, 0), 3u); // no room yet: everything is free
    EXPECT_EQ(glay__table_slots_covered_from(&s, 3, 0), GLAY_TABLE_NO_SLOT);
    for (int i = 0; i < 60; i++) {
      uint32_t from = rng() % 90, to = from + rng() % 20, until = rng() % 12;
      ASSERT_TRUE(glay__table_slots_reach(&s, to));
      model.resize(s.capacity);
      glay__table_slots_cover(&s, from, to, until);
      for (uint32_t k = from; k < to; k++) {
        model[k] = std::max(model[k], until);
      }
      uint32_t at = rng() % (s.capacity + 3), line = rng() % 12, free = at, covered = at;
      while (free < s.capacity && model[free] > line) free++;
      while (covered < s.capacity && model[covered] <= line) covered++;
      ASSERT_EQ(glay__table_slots_free_from(&s, at, line), free);
      ASSERT_EQ(glay__table_slots_covered_from(&s, at, line), covered >= s.capacity ? GLAY_TABLE_NO_SLOT : covered);
    }
    glay__table_slots_free(&s);
  }
}

} // namespace

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
