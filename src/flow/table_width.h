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
 * The widths of a table's columns (table_width.c): what each column asks for, how wide the table is, and how that width
 * is shared out. It is CSS Tables 3, "Computing table measures" to "Distributing excess width to columns", on the slots
 * of table_grid.h and on measures the box code took; nothing here sees a box or runs layout.
 *
 * A table in auto mode is laid out by
 *
 * 1. glay__table_measure(): the min-content, max-content and intrinsic percentage width of each column;
 * 2. glay__table_sum(): the same of all of them together, which with the spacing, borders and padding are the table's
 *    GRIDMIN and GRIDMAX, and so its own min-content and max-content contributions;
 * 3. glay__table_used_width();
 * 4. glay__table_distribute() of that width without the spacing, borders and padding: the used widths;
 * 5. glay__table_place(), which leaves collapsed columns out, and glay__table_extent() of each cell, column and group.
 *
 * In fixed mode glay__table_measure_fixed() takes the place of the first, and no cell need be measured.
 *
 * What the box code supplies:
 *
 * - of each cell, its min-content and max-content width as a content box (a percentage inside that depends on the cell
 *   counts as `auto`), its own padding and borders on the two sides, and `width`, `min-width` and `max-width` made into
 *   content-box lengths by `box-sizing`. In the collapsed model the borders are the halves table_border.h gives;
 * - of each column box and column group box, the same three properties as they are ("irrespective of the value of
 *   box-sizing");
 * - `width: calc()` of a percentage and a length as `auto`, for cells and columns alike;
 * - a percentage as the smaller of a percentage `width` and a percentage `max-width`. A percentage `max-width` beside
 *   another `width` is none, and a percentage `min-width` is ignored.
 *
 * Lengths saturate. A measure costs its cells and columns, and up to twice the columns spanned for each set of cells
 * that span the same columns, which HTML's largest `colspan` of 1000 bounds.
 */

#ifndef GHOTI_IO_GLAY_TABLE_WIDTH_H
#define GHOTI_IO_GLAY_TABLE_WIDTH_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include "table_grid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A percentage: 2^32 to one percent. */
typedef uint64_t GLAY_TablePercent;

/** One hundred percent. */
#define GLAY_TABLE_PERCENT_ALL ((GLAY_TablePercent)100 << 32)

/** A percentage as it is written (50 for `50%`): to the nearest, at least 0, and at most a million percent. */
GLAY_TablePercent glay__table_percent(double percentage);

typedef enum GLAY_TableSizeKind {
  GLAY_TABLE_SIZE_AUTO,
  GLAY_TABLE_SIZE_LENGTH,
  GLAY_TABLE_SIZE_PERCENT
} GLAY_TableSizeKind;

/** `width`, `min-width` and `max-width` of a cell, a column box or a column group box. */
typedef struct GLAY_TableSize {
  GLAY_TableSizeKind kind;   ///< Of `width`.
  GLAY_Unit width;           ///< Where it is a length.
  GLAY_TablePercent percent; ///< Where it is a percentage.
  GLAY_Unit min_width;       ///< 0 for `auto`.
  GLAY_Unit max_width;       ///< glay_unit_max() for `none`.
} GLAY_TableSize;

/** A cell. In fixed mode the contents are not read. */
typedef struct GLAY_TableCellWidth {
  GLAY_TableSize size;
  GLAY_Unit min_content, max_content; ///< Of the content box.
  GLAY_Unit offsets; ///< Its padding and borders, start and end together.
} GLAY_TableCellWidth;

/** A column box, or a column group box that holds none (which is `own`, with an `auto` group). */
typedef struct GLAY_TableColumnWidth {
  GLAY_TableSize own;
  GLAY_TableSize group; ///< Of the group it is in; `auto`, 0 and `none` where there is none.
} GLAY_TableColumnWidth;

typedef struct GLAY_TableWidthInput {
  const GLAY_TableGrid * grid;
  const GLAY_TableCellWidth * cells;   ///< Of the grid's cells, in its order. In fixed mode the first row's will do.
  const GLAY_TableColumnWidth * boxes; ///< Of the column boxes, as GLAY_TableGrid::column_box counts them.
  GLAY_Unit spacing; ///< Horizontal `border-spacing`; 0 in the collapsed model.
} GLAY_TableWidthInput;

/** What a column asks for. */
typedef struct GLAY_TableColumnMeasure {
  GLAY_Unit min, max;        ///< min <= max. In fixed mode both are the column's length.
  GLAY_TablePercent percent; ///< The intrinsic percentage width; all of them together are at most 100%.
  bool constrained;          ///< Its width is a length ("constrainedness"). In fixed mode, or a percentage of 0.
  bool originates;           ///< Some cell originates in it.
} GLAY_TableColumnMeasure;

/**
 * "Computing column measures", into the `in->grid->columns` columns of `out`.
 *
 * Where the text leaves the matter open or contradicts itself:
 *
 * - it says itself that its formulas for a spanning cell are wrong and should be the rules by which a table's width is
 *   shared out, so they are: the columns take the cell's min-content width as they would take a table's, and then its
 *   max-content width. A percentage column takes that part of the cell;
 * - a cell of `auto` width that spans only constrained columns counts as one in a constrained column;
 * - a column box that is not `auto` counts and its group does not;
 * - `max-width` of a cell caps its min-content width too, and `min-width` wins over it.
 *
 * `steps` (may be NULL) has the work done added to it. @return ::GLAY_OK or ::GLAY_ERR_OOM.
 */
GLAY_Result glay__table_measure(const GLAY_Allocator * allocator, const GLAY_TableWidthInput * in,
    GLAY_TableColumnMeasure * out, size_t * steps, GLAY_Error * error);

/**
 * The same in fixed mode, from the column boxes and the first row (CSS 2 17.5.2.1): a column box that is not `auto`
 * sets the width, else the cell of the first row does, and one that spans several columns is divided equally among them.
 * "Cells ignore their border and padding size if their width is a percentage" (CSS Tables 3).
 */
void glay__table_measure_fixed(const GLAY_TableWidthInput * in, GLAY_TableColumnMeasure * out);

/** All columns together, without spacing. */
typedef struct GLAY_TableSum {
  GLAY_Unit min, max;
  /** The least width, `max` at least, at which every column has its max-content width once the percentages are taken of
      it; glay_unit_max() when there is none. CSS Tables 3 makes GRIDMAX of `max`; browsers make it of this. */
  GLAY_Unit percent_max;
} GLAY_TableSum;

GLAY_TableSum glay__table_sum(const GLAY_TableColumnMeasure * columns, size_t count);

/** The widths a table's own width comes from, all of the same box (its border box, say). */
typedef struct GLAY_TableUsedWidth {
  GLAY_Unit grid_min;    ///< GRIDMIN: GLAY_TableSum::min with the spacing, and the borders and padding if that is the box.
  GLAY_Unit grid_max;    ///< GRIDMAX.
  GLAY_Unit caption_min; ///< CAPMIN: the largest min-content contribution of a caption.
  bool has_width;        ///< `width` is not `auto`.
  GLAY_Unit width;       ///< Resolved.
  GLAY_Unit min_width;   ///< Resolved; 0 for `auto`.
  GLAY_Unit max_width;   ///< Resolved; glay_unit_max() for `none`.
  GLAY_Unit available;   ///< The containing block's width, less the margins.
} GLAY_TableUsedWidth;

/** "Computing the table width". `max-width`, which the text does not mention, caps the width before the minimums. */
GLAY_Unit glay__table_used_width(const GLAY_TableUsedWidth * in);

/**
 * "Distribution algorithm": the used widths of the columns for an assignable width, in fixed mode by the rules of that
 * mode. They add up to `assignable`, or to the columns' minimums where that is more. An edge between two columns that
 * falls inside a layout unit is floored to it.
 */
void glay__table_distribute(const GLAY_TableColumnMeasure * columns, size_t count, GLAY_Unit assignable, bool fixed,
    GLAY_Unit * widths);

/** Where a column or a row lies. */
typedef struct GLAY_TableTrack {
  GLAY_Unit start, size;
  bool collapsed; ///< `visibility: collapse`, its own or its group's: it has no size, and no spacing of its own.
} GLAY_TableTrack;

/**
 * Place the tracks, whose `collapsed` is given, from `start`, each after a spacing. Works for rows as for columns.
 *
 * @return where the last spacing ends: the table's size in this axis, once `start` and the far border and padding are
 * counted in. No track at all has no spacing.
 */
GLAY_Unit glay__table_place(const GLAY_Unit * sizes, size_t count, GLAY_Unit start, GLAY_Unit spacing,
    GLAY_TableTrack * tracks);

/** Where `count` (at least 1) tracks from `first` on lie together, the spacing between the visible ones included. */
void glay__table_extent(const GLAY_TableTrack * tracks, size_t first, size_t count, GLAY_Unit spacing, GLAY_Unit * start,
    GLAY_Unit * size);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_WIDTH_H
