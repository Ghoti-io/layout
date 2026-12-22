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
 * Square roots and roots (radical_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "radical_internal.h"

#include <stdint.h>
#include <string.h>

/* A length for sums of a few of them, which are exact in 64 bits. */
static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static int64_t larger(int64_t a, int64_t b) {
  return a > b ? a : b;
}

/* The thickness of the overbar: a damaged font's negative one is 0, as a fraction's is. */
static int64_t rule_thickness(const GLAY_MathConstants * c) {
  return larger(raw(c->radical_rule_thickness), 0);
}

static int64_t radical_gap(const GLAY_MathConstants * c, bool display) {
  return raw(display ? c->radical_display_style_vertical_gap : c->radical_vertical_gap);
}

GLAY_Unit glay__math_radical_target(const GLAY_MathConstants * c, bool display, const GLAY_MathBox * base, bool * clamped) {
  return glay_unit_from_raw(rule_thickness(c) + radical_gap(c, display) + raw(base->ink_ascent) + raw(base->ink_descent),
      clamped);
}

void glay__math_square_root(const GLAY_MathConstants * c, bool display, const GLAY_MathBox * base, const GLAY_MathStretched * surd,
    GLAY_MathRadical * out, bool * clamped) {
  const int64_t rule = rule_thickness(c), extra = raw(c->radical_extra_ascender);
  /* "The sum of the ink line-ascent of the msqrt base, the radical gap, the RadicalRuleThickness and
     RadicalExtraAscender." */
  const int64_t ascent = larger(raw(base->ascent), raw(base->ink_ascent) + radical_gap(c, display) + rule + extra);
  /* "The sum of the line-ascent and line-descent for the box metrics of the radical glyph and of the RadicalExtraAscender,
     minus the line-ascent of the math content." */
  const int64_t descent = larger(raw(base->descent), raw(surd->ascent) + raw(surd->descent) + extra - ascent);
  memset(out, 0, sizeof *out);
  out->box.inline_size = glay_unit_add(surd->width, base->inline_size, clamped);
  out->box.ascent = out->box.ink_ascent = glay_unit_from_raw(ascent, clamped);
  out->box.descent = out->box.ink_descent = glay_unit_from_raw(descent, clamped);
  out->base.inline_offset = out->overbar.inline_offset = surd->width;
  out->overbar.inline_size = base->inline_size;
  /* Its center is "the line-ascent of the math content, minus the RadicalExtraAscender, minus half the
     RadicalRuleThickness" above the baseline: its line-over edge is that without the half. */
  out->overbar.rise = glay_unit_from_raw(ascent - extra, clamped);
  out->overbar.thickness = glay_unit_from_raw(rule, clamped);
  /* "shifted away from the line-over edge of the overbar towards the line-under by ... the ascent" of the glyph */
  out->surd.rise = glay_unit_from_raw(ascent - extra - raw(surd->ascent), clamped);
}

/* AdjustedRadicalKernBeforeDegree, "max(0, RadicalKernBeforeDegree)". */
static int64_t kern_before(const GLAY_MathConstants * c) {
  return larger(0, raw(c->radical_kern_before_degree));
}

/* AdjustedRadicalKernAfterDegree, "max(-inline size of the index's margin box, RadicalKernAfterDegree)". */
static int64_t kern_after(const GLAY_MathConstants * c, GLAY_Unit index) {
  return larger(-raw(index), raw(c->radical_kern_after_degree));
}

GLAY_Unit glay__math_root_inline_size(const GLAY_MathConstants * c, GLAY_Unit index, GLAY_Unit root, bool * clamped) {
  return glay_unit_from_raw(kern_before(c) + raw(index) + kern_after(c, index) + raw(root), clamped);
}

void glay__math_root(const GLAY_MathConstants * c, const GLAY_MathRadical * root, const GLAY_MathBox * index,
    GLAY_MathRadical * out, bool * clamped) {
  const int64_t ascent = raw(root->box.ascent), descent = raw(root->box.descent);
  /* Where B begins. The text gives "the mroot base" the offset "the same + the inline size of the index's margin box",
     without the kern after the index; but its inline size has that kern, and it says that "the root index will overlap the
     surd", which only the kern makes it do. */
  const int64_t start = kern_before(c) + raw(index->inline_size) + kern_after(c, index->inline_size);
  /* "RadicalDegreeBottomRaisePercent x the block size of B", rounded once for the three uses of it. */
  const int64_t raised = raw(glay_unit_mul_div(glay_unit_from_raw(ascent + descent, clamped),
      c->radical_degree_bottom_raise_percent, GLAY_MATH_FRACTION, GLAY_ROUND_NEAREST, clamped));
  GLAY_MathRadical r = *root;
  r.box.inline_size = glay__math_root_inline_size(c, index->inline_size, root->box.inline_size, clamped);
  /* The text's line-ascent leaves out the index's line-descent, which its place below has: the index would be drawn above
     the content. Chromium 159 and Firefox 162 both hold it, and so it is added. The line-descent is as the text has it, with
     the index's line-ascent, though it is more than the index needs: Chromium 159 adds the index's too, Firefox 162 does not. */
  r.box.ascent = r.box.ink_ascent =
      glay_unit_from_raw(larger(-descent + raised + raw(index->descent) + raw(index->ascent), ascent), clamped);
  r.box.descent = r.box.ink_descent = glay_unit_from_raw(larger(descent - raised + raw(index->ascent), descent), clamped);
  r.index.inline_offset = glay_unit_from_raw(kern_before(c), clamped);
  /* "shifted away from the line-under edge", which is B's, whose block size the distance is a part of. */
  r.index.rise = glay_unit_from_raw(-descent + raised + raw(index->descent), clamped);
  r.base.inline_offset = glay_unit_from_raw(start + raw(root->base.inline_offset), clamped);
  r.surd.inline_offset = glay_unit_from_raw(start + raw(root->surd.inline_offset), clamped);
  r.overbar.inline_offset = glay_unit_from_raw(start + raw(root->overbar.inline_offset), clamped);
  *out = r;
}
