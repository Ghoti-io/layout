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
 * Fractions, and the two elements that are spaces, `mspace` and `mpadded` (math_internal.h), over fraction_internal.h and
 * row_internal.h.
 */

#include <ghoti.io/layout/macros.h>

#include "../math/fraction_internal.h"
#include "math_internal.h"

/* `mspace` and `mpadded`: `width`, and `height` of `mspace`, are properties of any block container, whose hints the
   attributes are. What the attributes say besides is read here; none of it has a part in an inline size. */
GLAY_Result glay__math_arrange_space(GLAY_MathArrangement * m, GLAY_Error * error) {
  GLAY_MathPadding asked;
  GLAY_Result r;
  memset(&asked, 0, sizeof asked);
  if (glay__box_math(m->box)->element == GLAY_MATH_ELEMENT_SPACE) {
    GLAY_MathLength height = {false, {0}};
    if (m->count) {
      /* A child, which a style sheet or a script can give it: a row of them, below. */
      return glay__math_arrange_row(m, error);
    }
    if (m->pass == GLAY_MATH_PASS_LAYOUT && (r = glay__math_read_length(m, "height", NULL, &height, error)) != GLAY_OK) {
      return r;
    }
    glay__math_space(glay_unit_zero(), glay_unit_zero(), height, &m->content, m->clamped);
    return GLAY_OK;
  }
  if (m->pass == GLAY_MATH_PASS_LAYOUT &&
      ((r = glay__math_read_length(m, "height", NULL, &asked.height, error)) != GLAY_OK ||
          (r = glay__math_read_length(m, "depth", NULL, &asked.depth, error)) != GLAY_OK ||
          (r = glay__math_read_length(m, "lspace", NULL, &asked.lspace, error)) != GLAY_OK ||
          (r = glay__math_read_length(m, "voffset", NULL, &asked.voffset, error)) != GLAY_OK)) {
    return r;
  }
  glay__math_padded(&m->kids[0].metrics, &asked, &m->content, &m->kids[0].place);
  return GLAY_OK;
}

/* The fraction line thickness: `linethickness`, whose percentages are of the font's own. */
static GLAY_Result thickness_of(GLAY_MathArrangement * m, const GLAY_MathConstants * c, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_MathLength asked = {false, {0}};
  const GLAY_Unit normal = glay__math_fraction_thickness(c, asked);
  GLAY_Result r = glay__math_read_length(m, "linethickness", &normal, &asked, error);
  *out = glay__math_fraction_thickness(c, asked);
  return r;
}

GLAY_Result glay__math_arrange_fraction(GLAY_MathArrangement * m, GLAY_Error * error) {
  GLAY_MathFont font;
  GLAY_MathConstants c;
  GLAY_MathFraction f;
  GLAY_MathItem bar;
  GLAY_Unit thickness, shift;
  GLAY_Result r;
  if (m->count != 2) {
    return glay__math_arrange_row(m, error);
  }
  if (m->pass != GLAY_MATH_PASS_LAYOUT) {
    m->content.inline_size = glay_unit_max_of(m->kids[0].metrics.inline_size, m->kids[1].metrics.inline_size);
    return GLAY_OK;
  }
  if ((r = glay__math_read_font(m, &font, &c, error)) != GLAY_OK || (r = thickness_of(m, &c, &thickness, error)) != GLAY_OK) {
    return r;
  }
  glay__math_fraction(&c, !glay__math_style_compact(m->props, m->style), thickness, &m->kids[0].metrics, &m->kids[1].metrics, &f, m->clamped);
  /* "The middles of these edges are at the same position": over both edges where it is the wider, as Chromium has it too. */
  shift = glay__math_centered(m->available, f.box.inline_size, m->clamped);
  m->content = f.box;
  m->kids[0].place = f.numerator;
  m->kids[1].place = f.denominator;
  for (size_t i = 0; i < 2; i++) {
    m->kids[i].place.inline_offset = glay_unit_add(m->kids[i].place.inline_offset, shift, m->clamped);
  }
  if (glay_unit_cmp(f.bar.thickness, glay_unit_zero()) <= 0 || glay_unit_cmp(m->available, glay_unit_zero()) <= 0) {
    return GLAY_OK;
  }
  memset(&bar, 0, sizeof bar);
  bar.kind = GLAY_MATH_ITEM_BAR;
  bar.rect = glay__math_rect(m, glay_unit_zero(), f.bar.rise, m->available, f.bar.thickness);
  return glay__math_draw(m, &bar, 1, error);
}
