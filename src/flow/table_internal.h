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
 * Tables as their files share them (design.md section 15): what box generation makes of the `display` values of a table
 * (gen_table.c) and the modes that lay the boxes out (table.c, table_wrap.c), over the arithmetic of table_grid.h,
 * table_width.h, table_height.h and table_border.h, which sees no box.
 *
 * A table is two boxes (CSS Tables 3, "Table structure"): the wrapper, which is what its parent places and holds the
 * captions, and in it the grid, whose descendants are the row groups, rows, columns and column groups. A cell is a block
 * container with an independent formatting context, a block mode's box.
 */

#ifndef GHOTI_IO_GLAY_TABLE_INTERNAL_H
#define GHOTI_IO_GLAY_TABLE_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "../core/box_table.h"
#include "flow_internal.h"
#include "table_grid.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The modes of a table's boxes. A layout context holds one of these. */
typedef struct GLAY_TableModes {
  GLAY_BlockModeData data; ///< What the modes point to: the properties, inline layout's data and the document's quirks.
  GLAY_Mode wrapper;       ///< The table wrapper box (table_wrap.c).
  GLAY_Mode grid;          ///< The table grid box (table.c), which lays out and places every part.
  GLAY_Mode cell;          ///< A cell: a block container with an independent formatting context, as a caption is.
  GLAY_Mode caption;
  GLAY_BlockModeData anonymous_data;
  GLAY_Mode anonymous_cell; ///< A cell no element has: none of its box properties are its style's, which is the row's around it.
  GLAY_Mode part;          ///< A row group, a row, a column group or a column, whose size and place the grid gives it.
} GLAY_TableModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base);

/** Whether box generation makes boxes of tables, off until they are laid out: a `display` of theirs is refused by name, and
    makes none. On, for what builds that layout and its tests, the boxes are made and laying them out is refused. */
void glay__context_make_tables(GLAY_Context * context, bool make);

/** The boxes in a table's grid, in the order they are laid out: the header group first and the footer group last. */
typedef struct GLAY_TableBoxes {
  const GLAY_Box ** columns; ///< The column boxes, and in its place each column group that holds none.
  size_t column_count;
  bool * sized;              ///< GLAY_TableColumn::sized of each: false, until the caller has read their widths.
  const GLAY_Box ** groups;  ///< The row groups, those without rows too. NULL: the rows next to each other that are in none.
  size_t group_count;
  const GLAY_Box ** rows;
  uint32_t * group_of_row;   ///< Of each row, the index of its group.
  size_t row_count;
  const GLAY_Box ** cells;   ///< Row by row.
  size_t cell_count;
} GLAY_TableBoxes;

/** List the boxes in `grid`, a box of the part ::GLAY_TABLE_BOX_GRID. ::GLAY_ERR_LIMIT for more than `max_cells`
    (GLAY_Limits::max_table_cells) cells, rows or columns. The list is good for as long as the boxes are. */
GLAY_Result glay__table_boxes(const GLAY_Allocator * allocator, const GLAY_Box * grid, uint64_t max_cells, GLAY_TableBoxes * out,
    GLAY_Error * error);
void glay__table_boxes_free(const GLAY_Allocator * allocator, GLAY_TableBoxes * boxes);

/** Their slots (glay__table_grid()): its cells, rows and column boxes are those of `boxes`, by index. */
GLAY_Result glay__table_boxes_grid(const GLAY_Allocator * allocator, const GLAY_TableBoxes * boxes, bool fixed, uint64_t max_cells,
    uint64_t max_span, GLAY_TableGrid * out, GLAY_Error * error);

/** Whether a cell holds nothing but white space that collapsed away (GLAY_TableCellHeight::empty, `empty-cells`). */
bool glay__table_cell_empty(const GLAY_Box * cell);

/** The wrapper's step (table_wrap.c). */
GLAY_Result glay__table_wrap_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_INTERNAL_H
