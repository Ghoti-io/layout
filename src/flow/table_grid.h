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

/**
 * @file
 *
 * The slots of a table (table_grid.c): which rows and columns every cell covers, from the spans of the cells, the rows
 * and the column boxes alone. It is HTML's algorithm for forming a table, with CSS 2 §17.5's rule that a cell ends with
 * its row group, and of columns nothing needs merged into the one before them.
 *
 * Merging follows the browsers and not CSS Tables 3, "Track merging", which keeps every column a box defines and every
 * column at which a cell ends. In auto mode a column stays when some cell originates in it or a column box gives it a
 * width; the browsers agree on that. They differ over a box whose only size is a `min-width`, and there the text decides:
 * it stays. In fixed mode every column stays.
 *
 * What the box code supplies, all of it in the order the table is laid out in (the header group first, the footer group
 * last; CSS Tables 3, "Fixup"):
 *
 * - the column boxes, one entry for each `table-column` and one for each `table-column-group` that holds none;
 * - the rows, each with the number of its cells and the number of its group. Rows that are children of the table itself
 *   and follow one another are a group too, for `rowspan`. A group without rows takes
 *   no number here (table_height.h wants to know of it);
 * - the cells of the first row, then of the second, and so on, with their `colspan` and `rowspan`, already held to
 *   HTML's 1000 and 65534.
 *
 * Nothing is kept per slot, so a `rowspan` of 65534 costs what one of 1 does: a cell costs the logarithm of the number
 * of columns, and a column a few bytes. A slot no cell covers ("missing cells", CSS Tables 3) is not listed: a cell put
 * there would have no content, no size and no background.
 */

#ifndef GHOTI_IO_GLAY_TABLE_GRID_H
#define GHOTI_IO_GLAY_TABLE_GRID_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Not a column box: the column is there because a cell reaches it. */
#define GLAY_TABLE_NONE UINT32_MAX

/** The slots a cell asks for. */
typedef struct GLAY_TableSpan {
  uint32_t columns; ///< `colspan`; 0 counts as 1.
  uint32_t rows;    ///< `rowspan`; 0 is every row to the end of the group.
} GLAY_TableSpan;

typedef struct GLAY_TableRow {
  uint32_t cells; ///< How many of the cells are this row's.
  uint32_t group; ///< Any number, the same for the rows of one group and another for the next group.
} GLAY_TableRow;

/** A column box, or a column group box that holds no column. */
typedef struct GLAY_TableColumn {
  uint32_t span; ///< `span`; 0 counts as 1.
  /** Its `width`, or its group's where its own is `auto`, is a length or a percentage other than 0, or its `min-width`
      is not 0. `calc()` of a percentage and a length counts as `auto`. Its columns are never merged. */
  bool sized;
} GLAY_TableColumn;

typedef struct GLAY_TableGridInput {
  const GLAY_TableColumn * columns;
  size_t column_count;
  const GLAY_TableRow * rows;
  size_t row_count;
  const GLAY_TableSpan * cells;
  size_t cell_count;       ///< The sum of the rows' cells.
  bool fixed;              ///< The table is laid out in fixed mode: no column is merged.
  uint64_t max_cells;      ///< GLAY_Limits::max_table_cells: for the cells, and for the columns before any is merged.
  uint64_t max_span;       ///< GLAY_Limits::max_table_span.
} GLAY_TableGridInput;

/** The slots a cell covers. */
typedef struct GLAY_TableArea {
  uint32_t row, column;    ///< The first of them, where the cell originates.
  uint32_t rows, columns;  ///< How many; at least 1 each.
  uint32_t span;           ///< Its columns before any was merged: more than `columns`, or the same.
} GLAY_TableArea;

typedef struct GLAY_TableGrid {
  uint32_t rows;           ///< As many as there are row boxes.
  uint32_t columns;
  size_t cells;
  GLAY_TableArea * areas;  ///< Of each cell, in the order given: by row, and in a row by column.
  uint32_t * first_cell;   ///< Of each row, the index of its first cell; and at `rows`, the number of cells.
  uint32_t * column_box;   ///< Of each column, the index of the column box that defines it, or ::GLAY_TABLE_NONE.
  uint32_t * first_column; ///< Of each column, its number before any was merged: those up to the next one's are merged into it.
} GLAY_TableGrid;

/**
 * Work out the slots. Two cells may cover the same slot (a `colspan` that runs into a `rowspan` from above): HTML lets
 * them overlap, and so does this.
 *
 * `steps` (may be NULL) has the work done added to it, for the tests of its growth.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_LIMIT for more cells or columns than `max_cells` or a longer span than `max_span`;
 * ::GLAY_ERR_INVALID when the rows' cells do not add up to `cell_count`; ::GLAY_ERR_OOM. `*out` is written only on
 * success, and is freed with glay__table_grid_free().
 */
GLAY_Result glay__table_grid(const GLAY_Allocator * allocator, const GLAY_TableGridInput * in, GLAY_TableGrid * out,
    size_t * steps, GLAY_Error * error);

void glay__table_grid_free(const GLAY_Allocator * allocator, GLAY_TableGrid * grid);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_GRID_H
