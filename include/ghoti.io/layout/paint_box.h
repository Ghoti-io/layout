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
 * @file paint_box.h
 *
 * What a painter needs of a box's own geometry that the fragment's rectangle does not give back: the padding layout
 * used. A percentage `padding` is a percentage of the width of the containing block (CSS Box Model 3, 5.1) and the
 * painter does not know that block's width at the fragment, nor what a flex or grid item's or a table cell's
 * containing block is; layout solved it, so it says. `background-clip: content-box` and the content box of a
 * replaced element's picture (`object-fit`) are what read it.
 *
 * Read from the fragment of a ::GLAY_PAINT_DECORATIONS item (::GLAY_PaintItem::fragment), without a copy; valid as long as the
 * fragment (the layout result) is. The lengths are used ones in device px, as the fragment's rectangle is: the element's effective zoom
 * and the device pixel ratio are in them already, and a painter does not multiply them by it again (paint_text.h's are computed lengths, which it
 * does by both). They are physical, in the order of GMARK_CSS_Side (top, right, bottom, left), and are what the box was laid
 * out with. Block containers, flex and grid containers and their items, inline boxes and replaced elements record theirs.
 */

#ifndef GHOTI_IO_GLAY_PAINT_BOX_H
#define GHOTI_IO_GLAY_PAINT_BOX_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The padding a box was laid out with, physical: top, right, bottom, left.
 *
 * @param fragment A box's own fragment (not a line's, which has no box); NULL is refused.
 * @param out Receives four lengths; untouched on false.
 * @return Whether the fragment recorded a padding: false for NULL, for a line, and for a fragment of a mode that sets
 *         none, which is of a box padding does not apply to (a table's row, column or group of them). Its padding is zero,
 *         whatever its style says.
 */
GLAY_API bool glay_fragment_padding(const GLAY_Fragment * fragment, GLAY_Unit out[4]);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GLAY_PAINT_BOX_H */
