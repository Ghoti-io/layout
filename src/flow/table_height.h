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
 * The heights the rows of a table need for the cells of one row, their baselines, and where a cell's content lies in the
 * height it is given (table_height.c): CSS Tables 3, "Row layout (first pass)", and CSS 2 17.5.3, on the slots of
 * table_grid.h.
 *
 * It does not share out height: neither what a cell that spans several rows needs beyond them, nor what a table's
 * `height` leaves over. glay__table_row_heights() gives the heights both start from.
 *
 * What the box code supplies: of each cell, laid out at the width of its columns with `height: auto`, its border-box
 * height, its baseline and the end of its content box, all from the border-box top and with the borders of the collapsed
 * model already halved; and its own `height`, made into a border-box height by `box-sizing`. In the first pass a
 * percentage height is 0, of rows and of cells; for the second, once the table's height is known, it is what the
 * percentage resolves to, and everything else stays the same.
 */

#ifndef GHOTI_IO_GLAY_TABLE_HEIGHT_H
#define GHOTI_IO_GLAY_TABLE_HEIGHT_H

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include "table_grid.h"

#include <stdbool.h>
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

typedef struct GLAY_TableCellHeight {
  GLAY_TableCellAlign align;
  GLAY_Unit height;      ///< The border box with `height: auto`.
  GLAY_Unit baseline;    ///< Of its first line or table row in flow, or else `content_end`. It may lie past the box.
  GLAY_Unit content_end; ///< The bottom edge of its content box.
  GLAY_Unit specified;   ///< The border-box height its `height` asks for; 0 for `auto`.
} GLAY_TableCellHeight;

typedef struct GLAY_TableRowHeight {
  GLAY_Unit min;      ///< The "minimum height of a row", from the cells that span it alone.
  GLAY_Unit baseline; ///< From its top. Only when `has_baseline`.
  bool has_baseline;  ///< Some cell that originates in it is aligned at the baseline.
} GLAY_TableRowHeight;

/**
 * The minimum heights and the baselines of the grid's rows. `specified` has the `height` of each row, 0 for `auto`; NULL
 * when none has one.
 *
 * A cell that spans several rows counts for the first of them with its baseline and "a height of 0px": it can move the
 * other cells down, and makes no room for itself.
 */
void glay__table_row_heights(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells, const GLAY_Unit * specified,
    GLAY_TableRowHeight * rows);

/**
 * How far down a cell's content moves when the cell is stretched to `extent`, the height of the rows it spans with the
 * spacing between them. `row` is the first of them. Content that is taller than the extent stays at the top, where
 * CSS Tables 3 keeps what overflows. The bottom padding takes the rest of the extent.
 */
GLAY_Unit glay__table_cell_shift(const GLAY_TableCellHeight * cell, const GLAY_TableRowHeight * row, GLAY_Unit extent);

/**
 * The baseline of row `y` once the rows have their heights: its own, or without a cell aligned there "the bottom content
 * edge of the lowest cell in the row". `extents` has the final height of each of the grid's cells. The baseline of the
 * first row is the table's.
 *
 * @return false for a row in which no cell originates. The text gives it no baseline.
 */
bool glay__table_row_baseline(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells,
    const GLAY_TableRowHeight * rows, const GLAY_Unit * extents, uint32_t y, GLAY_Unit * baseline);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_HEIGHT_H
