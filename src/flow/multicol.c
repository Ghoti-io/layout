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
 * Multi-column containers (multicol_internal.h). Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "multicol_internal.h"

static GLAY_Result multicol_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a multi-column container", "7.M1");
}

void glay__multicol_modes_init(GLAY_MulticolModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->container = (GLAY_Mode){.name = "multi-column", .step = multicol_step, .ctx = &modes->data};
}
