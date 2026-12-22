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
 * The heights of a table's rows, their baselines, and where a cell's content lies in the height it is given
 * (table_height.c): CSS Tables 3, "Row layout" and "Distributing excess height to rows", and CSS 2 17.5.3, on the slots of
 * table_grid.h. Nothing here sees a box or runs layout.
 *
 * 1. glay__table_row_heights(): the heights the cells, the rows and the row groups ask for, which are those of a table of
 *    `height: auto`;
 * 2. glay__table_share_height(): what a table's own height leaves over;
 * 3. glay__table_place() of the heights (table_width.h), which leaves collapsed rows out, and glay__table_extent() of
 *    each cell, row and group;
 * 4. glay__table_cell_shift() and glay__table_row_baseline().
 *
 * The text gives rows the algorithm of columns and is known to be unfinished; these rules are the ones the browsers agree
 * on. Where they differ the text decides, and Chromium where it is silent:
 *
 * - a cell that spans rows asks after those inside it. What it needs beyond its rows goes to those after its first that
 *   have only cells spanning more rows, equally (both, but for the order they go in); else to the rows with content and
 *   no length, in proportion to their heights; else to all that are not empty; else to the last. (Chromium prefers rows
 *   other spanning cells begin in, and Firefox takes a percentage for a length.) Its percentage height asks for nothing;
 * - the `height` of a row group counts, whatever the table's: percentages of its rows are resolved in it, then its rows
 *   without a height grow in proportion, equally when all are empty; else its empty rows, equally; else all in proportion;
 * - in a table's height the percentages come first, of groups and of rows in groups without a height. They are of the
 *   table's content box less the spacing around and between the groups (Chromium; Firefox takes off all spacing), at
 *   most 100% together in each group and of all groups, and where there is too little each gets the same part of what it lacks (the text and Chromium). Then
 *   rows without a height, in groups without one, grow in proportion, header and footer rows as well (the text and
 *   Firefox), equally when all are empty; else every row by the same (the text and Firefox). A height of 0 is as `auto`
 *   there, since it asks for nothing (Firefox);
 * - a group without rows has no `border-spacing` of its own and gets no height, but where a table's height is shared out
 *   a spacing is kept back for it, which stays empty at the end;
 * - a table's height never makes a row smaller. Rows that are collapsed take part, and lose their height afterwards;
 * - `min-height` and `max-height` of rows, groups and cells have no effect.
 *
 * What the box code supplies: of each cell, laid out at the width of its columns with `height: auto`, its border-box
 * height, its baseline and the end of its content box, all from the border-box top and with the borders of the collapsed
 * model already halved; the `height` of cells, made into a border-box height by `box-sizing`, of rows and of row groups;
 * and the table's used height, `min-height` and `max-height` applied. A cell whose height depends on it is laid out again
 * once its rows have theirs, which does not change them, but may the baselines (glay__table_level_rows()).
 *
 * Lengths saturate. The work is that of the rows and cells, and of the rows spanned for each set of cells that span the
 * same rows, which grows with the square of the rows and has a limit.
 */

#ifndef GHOTI_IO_GLAY_TABLE_HEIGHT_H
#define GHOTI_IO_GLAY_TABLE_HEIGHT_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include "table_grid.h"
#include "table_width.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** `vertical-align` of a cell; every value that is not one of the others is `baseline`. */
typedef enum GLAY_TableCellAlign {
  GLAY_TABLE_ALIGN_BASELINE,
  GLAY_TABLE_ALIGN_TOP,
  GLAY_TABLE_ALIGN_MIDDLE,
  GLAY_TABLE_ALIGN_BOTTOM
} GLAY_TableCellAlign;

/** The `height` of a cell, a row or a row group. */
typedef struct GLAY_TableHeight {
  GLAY_TableSizeKind kind;
  GLAY_Unit length;          ///< Where it is a length; of a cell, the border box's.
  GLAY_TablePercent percent; ///< Where it is a percentage.
} GLAY_TableHeight;

typedef struct GLAY_TableCellHeight {
  GLAY_TableCellAlign align;
  bool empty; ///< It has no content but white space, and so is not aligned at the baseline. Floats are content, positioned boxes are not.
  GLAY_Unit height;      ///< The border box with `height: auto`.
  GLAY_Unit baseline;    ///< Of its first line or table row in flow, or else `content_end`. It may lie past the box.
  GLAY_Unit content_start, content_end; ///< The top and bottom edges of its content box.
  GLAY_TableHeight specified;
} GLAY_TableCellHeight;

/** A row group, or rows that follow one another in the table itself (whose height is `auto`). */
typedef struct GLAY_TableRowGroup {
  uint32_t rows; ///< How many: 0 for a group without any, whose height is not read.
  GLAY_TableHeight specified;
} GLAY_TableRowGroup;

typedef struct GLAY_TableHeightInput {
  const GLAY_TableGrid * grid;
  const GLAY_TableCellHeight * cells; ///< Of the grid's cells, in its order.
  const GLAY_TableHeight * rows;      ///< The height of each row; NULL when all are `auto`.
  const GLAY_TableRowGroup * groups;  ///< In the order of the rows, all of which they hold.
  size_t group_count;
  GLAY_Unit spacing; ///< Vertical `border-spacing`; 0 in the collapsed model.
  uint64_t max_steps; ///< GLAY_Limits::max_table_steps, of the rows spanned; 0 for no limit.
} GLAY_TableHeightInput;

typedef struct GLAY_TableRowHeight {
  GLAY_Unit height;
  GLAY_Unit baseline; ///< From its top. Only when `has_baseline`.
  bool has_baseline;  ///< Some cell that originates in it is aligned at the baseline.
  /* What its own height and those of the cells of this row alone ask for. */
  bool has_length, has_percent; ///< One of them is a length, a percentage; 0 is one too.
  bool sized;                   ///< One of them is a length other than 0, or its group's height is not `auto` or 0.
  GLAY_TablePercent percent;    ///< The largest.
  bool spanned_only;            ///< It has cells, all of which span more rows, and no length but 0.
} GLAY_TableRowHeight;

/**
 * The heights of the grid's rows in a table of `height: auto`, and their baselines, into `rows`.
 *
 * A cell that spans several rows counts for the first of them with its baseline and "a height of 0px": it can move the
 * other cells down, and the row reaches to the baseline at least. What it then asks of its rows is its height without the distance it is moved down itself.
 *
 * `steps` (may be NULL) has the work done added to it. @return ::GLAY_OK, ::GLAY_ERR_OOM, or ::GLAY_ERR_LIMIT past `max_steps`.
 */
GLAY_Result glay__table_row_heights(const GLAY_Allocator * allocator, const GLAY_TableHeightInput * in,
    GLAY_TableRowHeight * rows, size_t * steps, GLAY_Error * error);

/**
 * Make the rows, which have the heights glay__table_row_heights() gave them, fill a table whose content box is `height`
 * tall (without the borders of the collapsed model). With the spacing they add up to it, unless they were taller or a
 * group is without rows.
 */
void glay__table_share_height(const GLAY_TableHeightInput * in, GLAY_Unit height, GLAY_TableRowHeight * rows);

/** Find the rows' baselines again, for cells whose own have moved. */
void glay__table_level_rows(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells, GLAY_TableRowHeight * rows);

/**
 * How far down a cell's content moves when the cell is stretched to `extent`, the height of the rows it spans with the
 * spacing between them. `row` is the first of them. Content that is taller than the extent stays at the top, where
 * CSS Tables 3 keeps what overflows. The bottom padding takes the rest of the extent.
 */
GLAY_Unit glay__table_cell_shift(const GLAY_TableCellHeight * cell, const GLAY_TableRowHeight * row, GLAY_Unit extent);

/**
 * Where the baseline of row `y` is once the rows have their heights: both edges are its own, or without a cell aligned there
 * the highest top and the lowest bottom content edge of its cells, from which it is synthesized (CSS Align 3, 9.1). Each cell is
 * stretched to its extent, wherever its content was moved. (CSS 2's "bottom content edge of the lowest cell in the row" would be
 * that of the content.) `extents` has the final height of each of the grid's cells. A row in which no cell originates has it at
 * its top.
 *
 * The baseline of the first row is the table's; a table without rows has its at the bottom.
 */
typedef struct GLAY_TableRowEdges {
  GLAY_Unit high, low;
} GLAY_TableRowEdges;

GLAY_TableRowEdges glay__table_row_baseline(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells,
    const GLAY_TableRowHeight * rows, const GLAY_Unit * extents, uint32_t y);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_HEIGHT_H
