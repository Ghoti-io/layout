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
 * @file table.h
 *
 * What a painter needs of a table that no one box says: which cells the background of a row, a column or a group of
 * them shows through, and the borders of the collapsed model, which belong to the table as a whole. Everything else of a
 * table is its fragments': the grid, the row groups, rows, columns, column groups and cells each have one. Lengths are in
 * device px, as every length of a fragment.
 */

#ifndef GHOTI_IO_GLAY_TABLE_H
#define GHOTI_IO_GLAY_TABLE_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/markup/css/css_logical.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief A stretch of a collapsed border (CSS 2, 17.6.2): the winner of the conflict along one edge of the grid.
 *
 * Its color and style are those of `side` of `box`; it runs along that side, and its width is the rectangle's extent
 * across it. Where borders cross, the crossing is part of the piece that would win a conflict, so no corner between a table's
 * pieces is open. Only where a row or a column is narrower than the borders on its two sides leave room for may one be, or two
 * pieces overlap: the later is over the earlier.
 */
typedef struct GLAY_TableBorderPiece {
  GLAY_LogicalRect rect; ///< In the fragment's border box and flow. Half of a border at the table's edge lies in it.
  const GLAY_Box * box;  ///< The cell, row, row group, column, column group or table whose border it is.
  GMARK_CSS_Side side;   ///< The physical side of that box.
  /** How far the border also goes beyond the start and the end of `rect`, through a crossing that another piece has and that this
      one, of the same box and as wide and of the same style, would have as well. It lies over the pieces before it there and under
      those after it, so that it is seen only through a color that is not opaque. */
  GLAY_Unit start_lap, end_lap;
} GLAY_TableBorderPiece;

/** @brief One of the cells a row, a row group, a column or a column group shows its background in. */
typedef struct GLAY_TablePartCell {
  const GLAY_Box * box;
  GLAY_Unit border[4]; ///< In the collapsed model, its halves of the borders around it by ::GMARK_CSS_Side; zero in the separated one.
  bool empty;          ///< GLAY_FragmentTable::empty_cell of its own fragment.
} GLAY_TablePartCell;

/** @brief What the fragment of a table's grid, or of a part of it, records. Everything it points to is the fragment's. */
typedef struct GLAY_FragmentTable {
  /** Of a row, a row group, a column or a column group: the border boxes of the cells that originate in it, in its own
      border box and flow. Its background is painted in them and nowhere else, a cell that spans out of it whole (CSS
      Tables 3, "Drawing backgrounds and borders"). Each is where relative positioning moves it, and the row and the row group
      it is in, within the part. */
  const GLAY_LogicalRect * cells;
  const GLAY_TablePartCell * cell_parts; ///< Of each of them, whose it is.
  size_t cell_count;
  bool column; ///< The part is a column or a column group, which has a background and nothing else to draw.
  /** Of the grid in the collapsed model: its borders. The boxes of such a table draw none of their own. */
  const GLAY_TableBorderPiece * borders;
  size_t border_count;
  bool collapsed; ///< Of the grid: `border-collapse` is `collapse`. A table without any border has this and no piece.
  /** Of a cell in the separated model: it is empty, so that `empty-cells: hide` keeps its background and borders, and in its place
      those of the parts it is in, from being drawn (CSS 2, 17.5.1 and 17.6.1.1). Whether its style says so is for the painter to read. */
  bool empty_cell;
  /** Of the grid and of a cell in the collapsed model: the used widths of its borders, by ::GMARK_CSS_Side, which are its
      halves of the pieces and not those of its style. Its padding box begins inside them. */
  bool has_border;
  GLAY_Unit border[4];
} GLAY_FragmentTable;

/** @brief The table record of `fragment`; NULL where it is no table's, or has nothing to say. Valid while the fragment is. */
GLAY_API const GLAY_FragmentTable * glay_fragment_table(const GLAY_Fragment * fragment);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_H
