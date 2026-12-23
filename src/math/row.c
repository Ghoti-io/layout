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
 * Rows, spaces and padding (row_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "row_internal.h"

#include <stdint.h>
#include <string.h>

/* A length for sums of a few of them, which are exact in 64 bits. */
static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

GLAY_Unit glay__math_from_left(GLAY_Unit parent_inline_size, GLAY_Unit inline_offset, GLAY_Unit inline_size, bool rtl,
    bool * clamped) {
  return rtl ? glay_unit_from_raw(raw(parent_inline_size) - raw(inline_offset) - raw(inline_size), clamped) : inline_offset;
}

GLAY_Unit glay__math_block_offset(const GLAY_MathBox * parent, GLAY_Unit rise, GLAY_Unit ascent, GLAY_Unit descent,
    bool line_under_first, bool * clamped) {
  return glay_unit_from_raw(line_under_first ? raw(parent->descent) + raw(rise) - raw(descent)
                                             : raw(parent->ascent) - raw(rise) - raw(ascent),
      clamped);
}

GLAY_Unit glay__math_centered(GLAY_Unit outer, GLAY_Unit inner, bool * clamped) {
  return glay_unit_from_raw(glay_unit_div_(raw(outer) - raw(inner), 2, GLAY_ROUND_ZERO), clamped);
}

GLAY_Unit glay__math_ink_px(GLAY_Unit reach, bool * clamped) {
  const int64_t over = raw(reach) % GLAY_UNIT_PER_PX;
  return glay_unit_from_raw(raw(reach) + (over > 0 ? GLAY_UNIT_PER_PX - over : -over), clamped);
}

void glay__math_row_init(GLAY_MathRow * row, bool add_space) {
  memset(row, 0, sizeof *row);
  row->add_space = add_space;
}

void glay__math_row_add(GLAY_MathRow * row, const GLAY_MathRowChild * child, GLAY_MathPlace * place, bool * clamped) {
  const GLAY_MathBox * box = &child->box;
  const bool spaced = child->embellished && row->add_space;
  if (spaced) {
    row->offset = glay_unit_add(row->offset, child->lspace, clamped);
  }
  if (place) {
    place->inline_offset = row->offset;
    place->rise = glay_unit_zero(); /* "the alphabetic baseline of the child is aligned with the alphabetic baseline" */
  }
  row->offset = glay_unit_add(row->offset, box->inline_size, clamped);
  /* "A child box is slanted if it is not an embellished operator and has nonzero italic correction." The text adds it to the
     offset before a child that is not slanted, and at the end. Neither browser adds one in a row, so none is added here. */
  row->previous = child->embellished ? glay_unit_zero() : box->italic_correction;
  if (spaced) {
    row->offset = glay_unit_add(row->offset, child->rspace, clamped);
  }
  /* A maximum over the children alone, which may be negative: ink wholly above the baseline has a negative descent. */
  row->ascent = row->any ? glay_unit_max_of(row->ascent, box->ascent) : box->ascent;
  row->descent = row->any ? glay_unit_max_of(row->descent, box->descent) : box->descent;
  row->ink_ascent = row->any ? glay_unit_max_of(row->ink_ascent, box->ink_ascent) : box->ink_ascent;
  row->ink_descent = row->any ? glay_unit_max_of(row->ink_descent, box->ink_descent) : box->ink_descent;
  row->any = true;
}

void glay__math_row_finish(const GLAY_MathRow * row, GLAY_MathBox * out, bool * clamped) {
  (void)clamped;
  out->inline_size = row->offset;
  out->ascent = row->ascent;
  out->descent = row->descent;
  out->ink_ascent = row->ink_ascent;
  out->ink_descent = row->ink_descent;
  /* "the italic correction of the last in-flow child, which is the final value of previous-italic-correction". The two
     differ for an embellished operator, whose correction the algorithm sets to 0; the value is what is defined here. */
  out->italic_correction = row->previous;
}

/* "clamping negative values to 0", or `otherwise` for a length that is not given. */
static GLAY_Unit requested(GLAY_MathLength asked, GLAY_Unit otherwise) {
  return asked.given ? glay_unit_max_of(asked.value, glay_unit_zero()) : otherwise;
}

void glay__math_space(GLAY_Unit width, GLAY_Unit height, GLAY_MathLength height_attribute, GLAY_MathBox * out, bool * clamped) {
  memset(out, 0, sizeof *out);
  out->inline_size = width;
  out->ascent = out->ink_ascent = requested(height_attribute, glay_unit_zero());
  /* What is left of "the block size of the math content", which is the sum of the two: negative where a style sheet makes
     the height less than the attribute. */
  out->descent = out->ink_descent = glay_unit_sub(height, out->ascent, clamped);
}

void glay__math_padded(const GLAY_MathBox * inner, const GLAY_MathPadding * asked, GLAY_MathBox * out, GLAY_MathPlace * place) {
  GLAY_MathBox box;
  memset(&box, 0, sizeof box);
  box.inline_size = requested(asked->width, inner->inline_size);
  box.ascent = box.ink_ascent = requested(asked->height, inner->ascent);
  /* The text's default depth is "the inner line-ascent", but also "without attributes, it behaves like an mrow", which it
     does only with the inner line-descent. */
  box.descent = box.ink_descent = requested(asked->depth, inner->descent);
  place->inline_offset = requested(asked->lspace, glay_unit_zero());
  place->rise = asked->voffset.given ? asked->voffset.value : glay_unit_zero(); /* "not clamped to 0" */
  *out = box;
}
