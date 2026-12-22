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
 * Box generation for tables: the ten `display` values of a table and its parts, and the anonymous boxes that make a
 * whole table of them (CSS Tables 3, "Fixup"). Not built yet.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"

GLAY_Result glay__gen_table(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GLAY_DisplayRead * display,
    GLAY_Error * error) {
  return glay__gen_refuse(c, n, pseudo, display->feature, display->step, error);
}
