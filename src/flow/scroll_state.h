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
 * The states of scroll markers and scroll buttons after a layout (CSS Overflow 5; design.md §12).
 */

#ifndef GHOTI_IO_GLAY_SCROLL_STATE_H
#define GHOTI_IO_GLAY_SCROLL_STATE_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/styled.h>

#include <stdbool.h>
#include <stdint.h>

/** Find what the scroll markers and buttons of the layout `res` are and tell the styled tree. `*again`: a style may
    differ now, so the boxes are to be made and laid out again. */
GLAY_Result glay__scroll_states(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, bool * again,
    GLAY_Error * error);

/** The ::GLAY_SCROLL_* bits the last layout found the `::column::scroll-marker` of column `column` of (node, pseudo) in;
    0 for none. */
uint32_t glay__scroll_column_states(const GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, uint32_t column);

#endif // GHOTI_IO_GLAY_SCROLL_STATE_H
