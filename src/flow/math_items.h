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
 * Making the record of a math box's graphical items (math.h), which its fragment keeps.
 */

#ifndef GHOTI_IO_GLAY_MATH_ITEMS_H
#define GHOTI_IO_GLAY_MATH_ITEMS_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/math.h>

#include "../math/stretch_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** An item of `s` set in `font`, whose line-left end is at `rect`'s and whose baseline is the ascent of `s` below its
    line-over side: `rect` is `s`'s inline size by its ascent and descent. It points to `s` until glay__math_items_make()
    copies that. */
GLAY_MathItem glay__math_item_glyphs(const GLAY_MathFont * font, const GLAY_MathStretched * s, const GLAY_LogicalRect * rect);

/**
 * Copy `count` items (at least one) into one block of `a`, in `*out`, for glay__fragment_builder_set_math(). `glyphs` of an
 * item of glyphs points to a ::GLAY_MathStretched, which is copied with its parts, so the construction it was made from
 * may go. The rectangle of a line is made from its ends and thickness here. ::GLAY_ERR_OOM, or ::GLAY_ERR_INTERNAL for an
 * item that is not what math.h says of its kind.
 */
GLAY_Result glay__math_items_make(const GLAY_Allocator * a, const GLAY_MathItem * items, size_t count, GLAY_FragmentMath ** out,
    bool * clamped, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_MATH_ITEMS_H
