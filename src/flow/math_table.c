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
 * What a table has of a formula (math_internal.h).
 *
 * The boxes of an `mtable`, an `mtr` and an `mtd` are those of a CSS table, which the table's files lay out: "The mtable
 * element is as a CSS table and the min-content inline size, max-content inline size, inline size, block size, first
 * baseline set and last baseline set sets are determined accordingly". A formula adds two things: the table stands with its
 * center on the math axis, and what is in a cell is a row, which the cell's `text-align` places.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "paragraph_internal.h"
#include "text_internal.h"

#include "../math/font_internal.h"
#include "../math/row_internal.h"

GLAY_Result glay__math_table_baseline(GLAY_InlineEnv * inl, const GLAY_Allocator * a, const GMARK_CSS_Computed_Style * style,
    GLAY_Unit block_size, const GMARK_CSS_Flow * flow, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  GLAY_TextStore store = {a, NULL, 0, 0};
  GLAY_MathFont font;
  GLAY_MathConstants constants;
  GLAY_Result r = glay__math_font_of(inl, style, &store, &font, clamped, error);
  if (r == GLAY_OK && (r = glay__math_constants_read(&font, &constants, clamped, error)) == GLAY_OK) {
    const GLAY_Unit half = glay_unit_mul_div(block_size, 1, 2, GLAY_ROUND_NEAREST, clamped);
    /* The axis is above the baseline, and the box starts at its line-over side but in `vertical-lr`. */
    *out = !glay__inline_over_at_block_start(flow) ? glay_unit_sub(half, constants.axis_height, clamped) : glay_unit_add(half, constants.axis_height, clamped);
  }
  glay__text_store_free(&store);
  return r;
}

GLAY_Unit glay__math_cell_offset(const GLAY_InlineEnv * inl, const GMARK_CSS_Computed_Style * style, bool rtl, GLAY_Unit room,
    GLAY_Unit content, bool * clamped) {
  const GLAY_Unit free = glay_unit_sub(room, content, clamped);
  GLAYINLINE_Align align;
  GLAYINLINE_AlignLast last;
  if (glay_unit_cmp(free, glay_unit_zero()) <= 0) {
    return glay_unit_zero();
  }
  (void)glay__inline_read_align(inl, style, &align, &last);
  switch (last) {
  case GLAYINLINE_ALIGN_LAST_START: align = GLAYINLINE_ALIGN_START; break;
  case GLAYINLINE_ALIGN_LAST_END: align = GLAYINLINE_ALIGN_END; break;
  case GLAYINLINE_ALIGN_LAST_LEFT: align = GLAYINLINE_ALIGN_LEFT; break;
  case GLAYINLINE_ALIGN_LAST_RIGHT: align = GLAYINLINE_ALIGN_RIGHT; break;
  case GLAYINLINE_ALIGN_LAST_CENTER: align = GLAYINLINE_ALIGN_CENTER; break;
  default: break;
  }
  switch (align) {
  case GLAYINLINE_ALIGN_CENTER: return glay__math_centered(room, content, clamped);
  case GLAYINLINE_ALIGN_END: return free;
  case GLAYINLINE_ALIGN_LEFT: return rtl ? free : glay_unit_zero();
  case GLAYINLINE_ALIGN_RIGHT: return rtl ? glay_unit_zero() : free;
  default: return glay_unit_zero();
  }
}
