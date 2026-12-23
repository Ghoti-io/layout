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
 * CSS Box Alignment 3 for a flex container (align.c): reading a `justify-content`, `align-self` or `align-items` value,
 * saying where it puts its subject along a flex axis, and sharing a distributing value's free space out.
 */

#ifndef GHOTI_IO_GLAY_ALIGN_H
#define GHOTI_IO_GLAY_ALIGN_H

#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

/** What one keyword (with its overflow keyword) of an alignment value names. */
typedef enum GLAY_AlignKind {
  GLAY_AK_AUTO,          ///< `auto`, which `align-self` defers to `align-items`.
  GLAY_AK_NORMAL,
  GLAY_AK_STRETCH,
  GLAY_AK_FLOW_START,    ///< `flow-start`, `flex-start`.
  GLAY_AK_FLOW_END,
  GLAY_AK_START,
  GLAY_AK_END,
  GLAY_AK_SELF_START,
  GLAY_AK_SELF_END,
  GLAY_AK_CENTER,        ///< `center`, and `anchor-center`, which a box that is not positioned takes as `center`.
  GLAY_AK_LEFT,
  GLAY_AK_RIGHT,
  GLAY_AK_BASELINE,      ///< `first baseline`.
  GLAY_AK_LAST_BASELINE,
  GLAY_AK_BETWEEN,
  GLAY_AK_AROUND,
  GLAY_AK_EVENLY
} GLAY_AlignKind;

typedef struct GLAY_FlexAlign {
  GLAY_AlignKind kind;
  GLAY_AlignSafety safety;
} GLAY_FlexAlign;

/** Read a computed value: one keyword, or a list of an overflow keyword with one, or `last` with `baseline`. */
GLAY_FlexAlign glay__align_read(const GMARK_CSS_Value * value);

/** Where along a flex axis a value puts its subject, in the terms of the axis's own start edge. */
typedef enum GLAY_AlignWhere { GLAY_AT_START, GLAY_AT_END, GLAY_AT_CENTER } GLAY_AlignWhere;

/** What a flex axis is, for the values that name its edges. */
typedef struct GLAY_AlignAxis {
  bool reversed;      ///< The axis's flex start edge is its logical end edge (a reversed direction, or wrap-reverse).
  int left;           ///< `left` names the logical start edge (1), the logical end edge (-1) or neither (0: it is `start`).
  bool self_flipped;  ///< The subject's own start edge is the axis's logical end edge.
} GLAY_AlignAxis;

/**
 * Where `align` puts a subject: `*safe` says it falls back to the start edge of the logical axis when it overflows, which
 * `safe` asks for and a baseline value's fallback is. A distributing value is where its fallback puts it: the start edge
 * (`space-between`), or the center (`space-around`, `space-evenly`) as a safe one.
 */
GLAY_AlignWhere glay__align_where(const GLAY_FlexAlign * align, const GLAY_AlignAxis * axis, bool * safe);

/** How far from the start of `axis` a value puts its subject in `free` space, which is negative where the subject overflows. */
int64_t glay__align_shift(const GLAY_FlexAlign * align, const GLAY_AlignAxis * axis, int64_t free);

/** Whether `kind` shares `free` space out among `n` tracks: then `*between` is what each gutter between two gets, a whole number of
    units, and `*lead` what is before the first. Else both are 0, and its fallback alignment is glay__align_shift()'s. */
bool glay__align_gutters(GLAY_AlignKind kind, int64_t free, int64_t n, int64_t * lead, int64_t * between);

/** The extra space before item `k` of `n`, in units, of `free` (not negative) shared out by a distributing `kind`: the exact
    position, floored; or, where `up`, rounded up (what is floored is the position measured from the other edge). */
int64_t glay__align_distribute(GLAY_AlignKind kind, int64_t free, int64_t n, int64_t k, bool up);

/** The physical side (0 left, 1 right, 2 top, 3 bottom) where `flow`'s inline axis starts, or with `block` its block axis. */
int glay__flow_start_side(const GMARK_CSS_Flow * flow, bool block);

#endif // GHOTI_IO_GLAY_ALIGN_H
