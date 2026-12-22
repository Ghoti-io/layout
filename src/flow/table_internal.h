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

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The modes of a table's boxes. A layout context holds one of these. */
typedef struct GLAY_TableModes {
  GLAY_BlockModeData data; ///< What the modes point to: the properties, inline layout's data and the document's quirks.
  GLAY_Mode wrapper;       ///< The table wrapper box (table_wrap.c).
  GLAY_Mode grid;          ///< The table grid box (table.c), which lays out and places every part.
  GLAY_Mode part;          ///< A row group, a row, a column group or a column, whose size and place the grid gives it.
} GLAY_TableModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base);

/** The wrapper's step (table_wrap.c). */
GLAY_Result glay__table_wrap_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_INTERNAL_H
