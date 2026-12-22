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
 * Framesets (frameset_internal.h). Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "frameset_internal.h"
#include "gen_internal.h"

static GLAY_Result frameset_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a frameset", "7.T8");
}

void glay__frameset_modes_init(GLAY_FramesetModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->frameset = (GLAY_Mode){.name = "frameset", .step = frameset_step, .ctx = &modes->data};
}

GLAY_Result glay__gen_frameset(GLAY_Context * c, GLAY_Node n, GLAY_Error * error) {
  return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "frameset", "7.T8", error);
}
