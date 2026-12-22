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
 * The heights and baselines of a table's rows (table_height.h).
 */

#include "table_height.h"

#include <string.h>

static GLAY_Unit larger(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_max_of(a, b);
}

void glay__table_row_heights(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells, const GLAY_Unit * specified,
    GLAY_TableRowHeight * rows) {
  for (uint32_t y = 0; y < grid->rows; y++) {
    GLAY_TableRowHeight * row = &rows[y];
    memset(row, 0, sizeof *row);
    /* "First the cells that are aligned on their baseline are positioned." */
    for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
      if (cells[i].align == GLAY_TABLE_ALIGN_BASELINE) {
        row->baseline = row->has_baseline ? larger(row->baseline, cells[i].baseline) : cells[i].baseline;
        row->has_baseline = true;
      }
    }
    row->min = specified ? larger(specified[y], glay_unit_zero()) : glay_unit_zero();
    for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
      if (grid->areas[i].rows == 1) {
        /* Its top is where the baselines meet; every other cell fits a row that is as tall as it is. */
        GLAY_Unit top = glay__table_cell_shift(&cells[i], row, glay_unit_zero());
        row->min = larger(row->min, larger(glay_unit_add(top, cells[i].height, NULL), cells[i].specified));
      }
    }
  }
}

GLAY_Unit glay__table_cell_shift(const GLAY_TableCellHeight * cell, const GLAY_TableRowHeight * row, GLAY_Unit extent) {
  if (cell->align == GLAY_TABLE_ALIGN_BASELINE) {
    return glay_unit_sub(row->baseline, cell->baseline, NULL);
  }
  GLAY_Unit rest = larger(glay_unit_sub(extent, cell->height, NULL), glay_unit_zero());
  if (cell->align == GLAY_TABLE_ALIGN_MIDDLE) {
    return glay_unit_from_raw(glay_unit_to_raw(rest) / 2, NULL);
  }
  return cell->align == GLAY_TABLE_ALIGN_BOTTOM ? rest : glay_unit_zero();
}

bool glay__table_row_baseline(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells,
    const GLAY_TableRowHeight * rows, const GLAY_Unit * extents, uint32_t y, GLAY_Unit * baseline) {
  if (rows[y].has_baseline) {
    *baseline = rows[y].baseline;
    return true;
  }
  uint32_t first = grid->first_cell[y], end = grid->first_cell[y + 1];
  for (uint32_t i = first; i < end; i++) {
    GLAY_Unit at = glay_unit_add(glay__table_cell_shift(&cells[i], &rows[y], extents[i]), cells[i].content_end, NULL);
    *baseline = i == first ? at : larger(*baseline, at);
  }
  return first < end;
}
