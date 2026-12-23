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

#ifndef GHOTI_IO_GLAY_LENGTH_INTERNAL_H
#define GHOTI_IO_GLAY_LENGTH_INTERNAL_H

#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/macros.h>

/** glay_length_resolve() with the length in px as it is computed, to no unit of layout's: for what is a number in a matrix. It may be
    an infinity or a NaN. */
GLAY_Result glay__length_px(const GMARK_CSS_Value * value, const GLAY_Unit * basis, double zoom, double * out,
    GLAY_LengthKind * kind, GLAY_Error * error);

#endif /* GHOTI_IO_GLAY_LENGTH_INTERNAL_H */
