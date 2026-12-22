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
 * The table grid box and its parts: their modes (table_internal.h). Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "table_internal.h"

static GLAY_Result grid_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a table", "7.T3");
}

static GLAY_Result part_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a part of a table", "7.T3");
}

void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->wrapper = (GLAY_Mode){.name = "table wrapper", .step = glay__table_wrap_step, .ctx = &modes->data};
  modes->grid = (GLAY_Mode){.name = "table", .step = grid_step, .ctx = &modes->data};
  modes->cell = (GLAY_Mode){.name = "table cell", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->data};
  modes->caption = modes->cell;
  modes->caption.name = "table caption";
  modes->anonymous_data = *base;
  modes->anonymous_data.anonymous = true;
  modes->anonymous_cell = modes->cell;
  modes->anonymous_cell.name = "anonymous table cell";
  modes->anonymous_cell.ctx = &modes->anonymous_data;
  modes->part = (GLAY_Mode){.name = "part of a table", .step = part_step, .ctx = &modes->data};
}
