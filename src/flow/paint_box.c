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
 * The public accessor for a box's used padding (paint_box.h). The fragment's record is core's
 * (glay__fragment_padding()); this puts it in a function a painter can call.
 */

#include "../core/fragment_internal.h"

#include <ghoti.io/layout/paint_box.h>

bool glay_fragment_padding(const GLAY_Fragment * fragment, GLAY_Unit out[4]) {
  if (!fragment || !out) {
    return false;
  }
  return glay__fragment_padding(fragment, out);
}
