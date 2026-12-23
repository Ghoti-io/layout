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
 * The collapsed borders of a table (table_border.c): which border wins along every edge of the grid, what the cells and
 * the table are left with for their own borders, and the list of pieces to paint. It is CSS 2 17.6.2 and its conflict
 * resolution (17.6.2.1), on the slots of table_grid.h.
 *
 * What the box code supplies: the four border widths and styles of the table, and of every cell, row, row group, column
 * box and column group, by the *table's* writing mode and direction ("further to the left (if the table's direction is
 * ltr; right, if it is rtl)" is then always towards the inline start). A color is not needed: a piece names the box and
 * the side it comes from, and the painter reads the color there.
 *
 * What it gets back:
 *
 * - before the columns are measured, the borders each cell has: half of the widest border along each of its sides. They
 *   go into GLAY_TableCellWidth::offsets and into the cell's own layout. A border of an odd number of layout units
 *   gives the smaller half to what comes before its line;
 * - the table's own borders, which take the place of its border and padding: half of the widest border along each side,
 *   over all rows and columns, as browsers and CSS Tables 3 have it. (CSS 2 looks at the first row only and lets wider
 *   borders of later rows spill into the margin.);
 * - for layout-paint, the pieces, in grid lines. Line n is where track n starts, and the last is the table's far edge:
 *   with the tracks of table_width.h, half a table border inside its border box. Every piece is a rectangle, centered on
 *   its line by the halves above. If the tracks have room for their borders, no corner is left open and no two overlap.
 *
 * Where the texts are silent or contradict each other:
 *
 * - each stretch of an edge is decided for itself (CSS 2: "borders at every edge of every cell"), so a cell that spans
 *   two others may show two borders on one side. CSS Tables 3 gives all cells a chain of spans connects one border;
 * - every cell with a side on an edge has its say and is as wide there as the winner, also where two overlap on one side of
 *   it (Chromium; Firefox leaves out the other of the two, not what is across the edge);
 * - no border is there inside a cell that spans the line, not even that of a cell which overlaps it. Where there is no
 *   cell the borders of everything else are there still (both browsers);
 * - each column of a column box with a `span` has the box's borders, but a column group has its own around all its
 *   columns, so one that holds no column box is a column box without borders in a group with them;
 * - of equal borders of two cells side by side, that of the cell whose first row is further up wins, then the one before
 *   (CSS Tables 3's order; "further to the left ... and further to the top" does not say which goes first);
 * - where lines cross, the border that would win a conflict paints the crossing, of borders of the same kind the one
 *   whose box is first, and of one box's in the order block-end, inline-end, block-start, inline-start. No text says
 *   who does; that is what the browsers' pictures agree with.
 */

#ifndef GHOTI_IO_GLAY_TABLE_BORDER_H
#define GHOTI_IO_GLAY_TABLE_BORDER_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include "table_grid.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** `border-style`, the more specific the later. */
typedef enum GLAY_TableBorderStyle {
  GLAY_TABLE_BORDER_NONE,
  GLAY_TABLE_BORDER_INSET,
  GLAY_TABLE_BORDER_GROOVE,
  GLAY_TABLE_BORDER_OUTSET,
  GLAY_TABLE_BORDER_RIDGE,
  GLAY_TABLE_BORDER_DOTTED,
  GLAY_TABLE_BORDER_DASHED,
  GLAY_TABLE_BORDER_SOLID,
  GLAY_TABLE_BORDER_DOUBLE,
  GLAY_TABLE_BORDER_HIDDEN
} GLAY_TableBorderStyle;

/** Indices of the sides, by the table's writing mode. */
typedef enum GLAY_TableSide {
  GLAY_TABLE_BLOCK_START,
  GLAY_TABLE_INLINE_END,
  GLAY_TABLE_BLOCK_END,
  GLAY_TABLE_INLINE_START
} GLAY_TableSide;

typedef struct GLAY_TableBorder {
  GLAY_Unit width; ///< Computed. Not read for `none` and `hidden`.
  GLAY_TableBorderStyle style;
} GLAY_TableBorder;

/** Of one box, by ::GLAY_TableSide. */
typedef struct GLAY_TableBorders {
  GLAY_TableBorder side[4];
} GLAY_TableBorders;

/** Whose border it is. Of equal borders the first of these wins. */
typedef enum GLAY_TableOrigin {
  GLAY_TABLE_OF_CELL,
  GLAY_TABLE_OF_ROW,
  GLAY_TABLE_OF_ROW_GROUP,
  GLAY_TABLE_OF_COLUMN,
  GLAY_TABLE_OF_COLUMN_GROUP,
  GLAY_TABLE_OF_TABLE
} GLAY_TableOrigin;

/** Any of the arrays but `cells` may be NULL when none of its boxes has a border. */
typedef struct GLAY_TableBorderInput {
  const GLAY_TableGrid * grid;
  GLAY_TableBorders table;
  const GLAY_TableBorders * cells;         ///< In the grid's order.
  const GLAY_TableBorders * rows;
  const GLAY_TableBorders * row_groups;
  const uint32_t * row_group;              ///< Of each row, its group, or ::GLAY_TABLE_NONE.
  const GLAY_TableBorders * columns;       ///< Of the column boxes, as GLAY_TableGrid::column_box counts them.
  const GLAY_TableBorders * column_groups;
  const uint32_t * column_group;           ///< Of each column box, its group, or ::GLAY_TABLE_NONE.
  size_t max_edges;                        ///< How many pieces there may be.
  uint64_t max_steps;                      ///< GLAY_Limits::max_table_steps: how much work finding them may be.
} GLAY_TableBorderInput;

/** The borders a box is laid out with, by ::GLAY_TableSide. */
typedef struct GLAY_TableUsedBorders {
  GLAY_Unit width[4];
} GLAY_TableUsedBorders;

/** A piece of border. A border ends at each crossing, and a dashed or dotted one at each line, where its pattern begins anew. */
typedef struct GLAY_TableEdge {
  uint32_t line;     ///< The grid line it lies on: a row line, or a column line.
  uint32_t from, to; ///< The lines it goes from and to, across: column lines for one on a row line.
  /** How far past those it begins and ends, towards the end; negative towards the start. This is where the crossings
      are given to one border: a piece that has one goes to its far side, and the others stop at its near side. */
  GLAY_Unit from_offset, to_offset;
  /** The width of the crossing before its beginning and after its end, where the border that has it is one of the same box (or this
      same border, up to the crossing), as wide and of the same style, so that neither wins; else zero. */
  GLAY_Unit from_lap, to_lap;
  GLAY_Unit width;   ///< More than 0; half of it before the line, rounded down to a unit.
  GLAY_TableBorderStyle style; ///< Never `none` or `hidden`.
  GLAY_TableOrigin origin;
  uint32_t index;    ///< Which cell, row, row group, column box or column group; 0 for the table.
  GLAY_TableSide side; ///< The side of that box.
} GLAY_TableEdge;

typedef struct GLAY_TableCollapsed {
  GLAY_TableUsedBorders table;
  GLAY_TableUsedBorders * cells; ///< In the grid's order.
  /** Those on row lines, then those on column lines, each by line and then by `from`. */
  GLAY_TableEdge * edges;
  size_t row_edges, edge_count;
} GLAY_TableCollapsed;

/** The half of a border `width` wide that lies before its line, rounded down to a unit; the rest lies after it. */
GLAY_Unit glay__table_half_before(GLAY_Unit width);

/**
 * Resolve the borders. A table without rows or without columns has no edges, and so no borders, not even its own (both
 * browsers).
 *
 * The work is that of the cells, rows and columns, and of the pieces, each times the logarithm of the columns. Rows
 * with borders beside cells of long rowspans can make many pieces of a small table, which `max_edges` bounds, and cells
 * that overlap are looked at at every place they share, which `max_steps` does. `steps` (may be NULL) has the work done
 * added to it.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_LIMIT for more pieces than `max_edges` or work than `max_steps`, or ::GLAY_ERR_OOM.
 * `*out` is written only on success, and is freed with glay__table_collapsed_free().
 */
GLAY_Result glay__table_collapse(const GLAY_Allocator * allocator, const GLAY_TableBorderInput * in,
    GLAY_TableCollapsed * out, size_t * steps, GLAY_Error * error);

/** Give a crossing anew to one of the pieces that meet there, as glay__table_collapse() did: those that end at the point, `left` and
    `up`, have their `to_offset` and `to_lap` set, and those that begin there, `right` and `down`, the other two. NULL: there is none. */
void glay__table_meet(GLAY_TableEdge * left, GLAY_TableEdge * right, GLAY_TableEdge * up, GLAY_TableEdge * down);

void glay__table_collapsed_free(const GLAY_Allocator * allocator, GLAY_TableCollapsed * collapsed);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_BORDER_H
