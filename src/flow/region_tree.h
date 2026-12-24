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
 * Where a flow goes on in other boxes of the same content (region_tree.c; design.md section 21, "Fragment boxes").
 */

#ifndef GHOTI_IO_GLAY_REGION_TREE_H
#define GHOTI_IO_GLAY_REGION_TREE_H

#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Whether a place has one in other boxes. */
typedef enum GLAY_TokenLost {
  GLAY_TOKEN_FOUND = 0,
  GLAY_TOKEN_OTHER, ///< No: there are other boxes, or other text, before it.
  GLAY_TOKEN_KEPT   ///< Not known: a container there keeps more of where it goes on than its token says.
} GLAY_TokenLost;

/** `token`, where a flow whose boxes are in one root goes on, as the same place in the boxes in `root`, which were made of the same content with
    other styles, into `*out`. NULL there: it has none, and `*why` says why. */
GLAY_Result glay__region_token_in(const GLAY_Context * c, const GLAY_BreakToken * token, const GLAY_Box * root, GLAY_BreakToken ** out, GLAY_TokenLost * why,
    GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REGION_TREE_H
