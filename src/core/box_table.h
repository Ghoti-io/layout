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
 * What a box is to a table: box generation writes it (gen_table.c), and a table's layout reads it.
 */

#ifndef GHOTI_IO_GLAY_BOX_TABLE_H
#define GHOTI_IO_GLAY_BOX_TABLE_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/macros.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a box is to the table it belongs to (gen_table.c). A table's element has two boxes, the wrapper and in it the
    grid, both of its node and style. */
typedef enum GLAY_TableBoxPart {
  GLAY_TABLE_BOX_NONE = 0, ///< No part of a table. What a cell or a caption holds is none.
  GLAY_TABLE_BOX_WRAPPER,  ///< Its children: the grid, first, and then the captions.
  GLAY_TABLE_BOX_GRID,     ///< Its children: row groups, rows, column groups and columns, in the order of the tree.
  GLAY_TABLE_BOX_ROW_GROUP,
  GLAY_TABLE_BOX_HEADER_GROUP, ///< The first of its table. Any other `table-header-group` is a row group.
  GLAY_TABLE_BOX_FOOTER_GROUP, ///< The first, likewise.
  GLAY_TABLE_BOX_ROW,
  GLAY_TABLE_BOX_CELL,         ///< A block container.
  GLAY_TABLE_BOX_COLUMN_GROUP, ///< Its children: columns.
  GLAY_TABLE_BOX_COLUMN,       ///< It has no children.
  GLAY_TABLE_BOX_CAPTION       ///< A block container.
} GLAY_TableBoxPart;

typedef struct GLAY_BoxTable {
  GLAY_TableBoxPart part;
  uint32_t columns; ///< The columns a cell, a column or a column group spans; at least 1. 0 for every other part.
  uint32_t rows;    ///< The rows a cell spans; 0 for all to the end of its group. 0 for every other part.
} GLAY_BoxTable;

void glay__box_set_table(GLAY_Box * box, GLAY_BoxTable table);
const GLAY_BoxTable * glay__box_table(const GLAY_Box * box);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BOX_TABLE_H
