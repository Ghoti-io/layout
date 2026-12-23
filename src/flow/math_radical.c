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
 * Square roots and roots with an index (math_internal.h), over radical_internal.h and the stretching of the radical sign.
 */

#include <ghoti.io/layout/macros.h>

#include "../core/error_internal.h"
#include "../math/radical_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "math_items.h"

/* U+221A SQUARE ROOT */
#define RADICAL_SIGN 0x221A

/* What the font can do with a sign: zeroed where it has none.

   Right to left, Core has no glyph for the radical sign where the font has neither an `rtlm` variant nor a mirrored character's: the sign is
   Bidi_Mirrored and no character is its mirror image. What a radical is then drawn with is not said. Both pinned browsers
   have the sign as it is, which is what shaping the character as text gives too. */
static GLAY_Result sign_glyph(const GLAY_MathFont * font, uint32_t c, bool rtl, bool * found, uint32_t * glyph, GLAY_Error * error) {
  GLAY_Result r = glay__math_glyph_for_char(font, c, rtl, found, glyph, error);
  if (r == GLAY_OK && !*found && rtl) {
    r = glay__math_glyph_for_char(font, c, false, found, glyph, error);
  }
  return r;
}

GLAY_Result glay__math_sign_read(GLAY_MathArrangement * m, const GLAY_MathFont * font, uint32_t c, bool rtl, GLAY_MathConstruction * out,
    GLAY_Error * error) {
  uint32_t glyph = 0;
  bool found = false;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if ((r = sign_glyph(font, c, rtl, &found, &glyph, error)) != GLAY_OK || !found) {
    return r;
  }
  return glay__math_construction_read(font, glyph, c, GLAY_MATH_AXIS_BLOCK, m->inl->max_math_glyphs, out, m->clamped, error);
}

/* The two boxes laid out around the sign, which `s` is the stretched form of. */
static GLAY_Result lay_out(GLAY_MathArrangement * m, const GLAY_MathFont * font, const GLAY_MathConstants * c,
    const GLAY_MathConstruction * sign, GLAY_Error * error) {
  const bool display = !glay__math_style_compact(m->props, m->style);
  const GLAY_MathBox * base = &m->kids[0].metrics;
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_MathStretched s;
  GLAY_MathRadical root;
  GLAY_MathItem items[2];
  size_t n = 0;
  const GLAY_Unit target = glay__math_radical_target(c, display, base, m->clamped);
  bool drawn = true;
  GLAY_Result r;
  if (!sign->exists) {
    /* "Exit with failure", after which Core leaves what is drawn to us: the sign as it is, as both pinned browsers do, or
       none in a font without one. */
    drawn = glay__math_unstretched(sign, target, &s);
  }
  else if ((r = glay__math_stretch(sign, target, &s, m->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__math_square_root(c, display, base, &s, &root, m->clamped);
  if (m->count == 2) {
    glay__math_root(c, &root, &m->kids[1].metrics, &root, m->clamped);
    m->kids[1].place = root.index;
  }
  m->kids[0].place = root.base;
  m->content = root.box;
  if (drawn) {
    const GLAY_LogicalRect at = glay__math_rect(m, root.surd.inline_offset, glay_unit_add(root.surd.rise, s.ascent, m->clamped), s.width,
        glay_unit_add(s.ascent, s.descent, m->clamped));
    items[n++] = glay__math_item_glyphs(font, &s, &at);
  }
  if (glay_unit_cmp(root.overbar.thickness, zero) > 0 && glay_unit_cmp(root.overbar.inline_size, zero) > 0) {
    memset(&items[n], 0, sizeof items[n]);
    items[n].kind = GLAY_MATH_ITEM_BAR;
    items[n++].rect = glay__math_rect(m, root.overbar.inline_offset, root.overbar.rise, root.overbar.inline_size, root.overbar.thickness);
  }
  return glay__math_draw(m, items, n, error);
}

GLAY_Result glay__math_arrange_radical(GLAY_MathArrangement * m, GLAY_Error * error) {
  const bool index = glay__box_math(m->box)->element == GLAY_MATH_ELEMENT_ROOT;
  const bool rtl = gmark_css_computed_flow(m->style).direction == GMARK_CSS_DIRECTION_RTL;
  GLAY_MathFont font;
  GLAY_MathConstants c;
  static const GLAY_MathConstruction none;
  const GLAY_MathConstruction * sign = &none;
  const GLAY_MathKept * kept = NULL;
  uint32_t glyph = 0;
  bool found = false;
  GLAY_Result r;
  if (index && m->count != 2) {
    return glay__math_arrange_row(m, error);
  }
  if ((r = glay__math_read_font(m, &font, &c, error)) != GLAY_OK || (r = sign_glyph(&font, RADICAL_SIGN, rtl, &found, &glyph, error)) != GLAY_OK) {
    return r;
  }
  if (found) {
    /* Every radical of a font has the one sign, so it is kept as an operator's forms are. */
    if ((r = glay__math_construction_keep(m->inl, &font, glyph, RADICAL_SIGN, GLAY_MATH_AXIS_BLOCK, &kept, m->clamped, error)) != GLAY_OK) {
      return r;
    }
    sign = &kept->construction;
  }
  if (m->pass == GLAY_MATH_PASS_LAYOUT) {
    r = lay_out(m, &font, &c, sign, error);
  }
  else {
    /* "The preferred inline size of a glyph stretched along the block axis": the widest form, so the content may be narrower. */
    m->content.inline_size = glay_unit_add(sign->preferred_inline_size, m->kids[0].metrics.inline_size, m->clamped);
    if (index) {
      m->content.inline_size = glay__math_root_inline_size(&c, m->kids[1].metrics.inline_size, m->content.inline_size, m->clamped);
    }
  }
  return r;
}
