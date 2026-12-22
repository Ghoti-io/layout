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
 * Breaking a box across fragmentainers (break_internal.h). Not built yet: a box that is resumed is refused.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "break_internal.h"

GLAY_Result glay__block_resume(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)data;
  (void)step;
  return glay__unbuilt(error, "fragmentation of a block box", "7.B1");
}

GLAY_Result glay__monolith_resume(GLAY_ModeStep * step, GLAY_Error * error) {
  (void)step;
  return glay__unbuilt(error, "fragmentation of a replaced element", "7.B3");
}
