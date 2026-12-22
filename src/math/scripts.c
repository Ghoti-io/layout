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
 * Subscripts and superscripts (scripts_internal.h).
 *
 * One pair of scripts after a base is `msubsup`, and one script is a pair without the other, so all four elements are the
 * sums below. Where the text contradicts itself about `mmultiscripts`, it is read so that this holds, which is its own
 * statement: "An <mmultiscripts> with only one subscript/superscript pair of mmultiscripts postscripts is laid out the same
 * as a <msubsup> with the same in-flow children."
 *
 *   - The size adds LargeOpItalicCorrection to a subscript and takes ItalicCorrection from a superscript; the placement and
 *     the sizes of `msub` and `msup` do the opposite. Both browsers leave both out of the size, of all four elements, and so
 *     is it here: a pair is as wide as the wider of the two, from the end of the base. The places have them.
 *   - The size leaves out the SpaceAfterScript after the last pair; `msubsup` has it, and so does the figure of
 *     `mmultiscripts`. It is counted here.
 *   - The `x` of the size's formulas is defined nowhere. It is the inline-offset of the pair.
 */

#include <ghoti.io/layout/macros.h>

#include "scripts_internal.h"

#include <stddef.h>
#include <string.h>

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static int64_t max_of(int64_t a, int64_t b) {
  return a > b ? a : b;
}

static void raise_to(int64_t * greatest, int64_t v, bool first) {
  if (first || v > *greatest) {
    *greatest = v;
  }
}

/* "LargeOpItalicCorrection is the italic correction of the msub base if it is an embellished operator with the largeop
   property and 0 otherwise." */
static int64_t large_op_italic_correction(const GLAY_MathScriptBase * base) {
  return base->large_op ? raw(base->box.italic_correction) : 0;
}

/* "ItalicCorrection is the italic correction of the msup base if it is not an embellished operator with the largeop
   property and 0 otherwise." */
static int64_t italic_correction(const GLAY_MathScriptBase * base) {
  return base->large_op ? 0 : raw(base->box.italic_correction);
}

/* The wider of the pair that stands at the base, each from there. */
static int64_t cut_size(const GLAY_MathScriptBase * base, const GLAY_MathBox * sub, const GLAY_MathBox * super) {
  const int64_t s = sub ? raw(sub->inline_size) + raw(base->sub_kern) : 0, t = super ? raw(super->inline_size) + raw(base->super_kern) : 0;
  return !sub ? t : !super ? s : max_of(s, t);
}

/* The wider of a pair. */
static int64_t pair_size(const GLAY_MathBox * sub, const GLAY_MathBox * super) {
  if (!sub || !super) {
    return sub ? raw(sub->inline_size) : super ? raw(super->inline_size) : 0;
  }
  return max_of(raw(sub->inline_size), raw(super->inline_size));
}

/* SubShift and SuperShift of one pair. */
static void shifts(const GLAY_MathMulti * m, const GLAY_MathBox * sub, const GLAY_MathBox * super, int64_t * sub_shift,
    int64_t * super_shift) {
  const GLAY_MathConstants * c = m->c;
  int64_t down = 0, up = 0;
  if (sub) {
    down = raw(c->subscript_shift_down);
    down = max_of(down, raw(sub->ink_ascent) - raw(c->subscript_top_max));
    down = max_of(down, raw(c->subscript_baseline_drop_min) + raw(m->base.box.ink_descent));
  }
  if (super) {
    up = raw(m->compact ? c->superscript_shift_up_cramped : c->superscript_shift_up);
    up = max_of(up, raw(c->superscript_bottom_min) + raw(super->ink_descent));
    up = max_of(up, raw(m->base.box.ink_ascent) - raw(c->superscript_baseline_drop_max));
  }
  if (sub && super) {
    const int64_t bottom = up - raw(super->ink_descent); /* of the superscript, above the baseline */
    const int64_t missing = raw(c->sub_superscript_gap_min) - ((down - raw(sub->ink_ascent)) + bottom);
    if (missing > 0) {
      /* The superscript rises first, but its bottom to no more than SuperscriptBottomMaxWithSubscript; then the subscript
         sinks by what is still missing. */
      int64_t rise = raw(c->superscript_bottom_max_with_subscript) - bottom;
      rise = rise > missing ? missing : max_of(rise, 0);
      up += rise;
      down += missing - rise;
    }
  }
  *sub_shift = down;
  *super_shift = up;
}

void glay__math_multi_begin(GLAY_MathMulti * m, const GLAY_MathScriptBase * base, const GLAY_MathConstants * c, bool compact) {
  memset(m, 0, sizeof *m);
  m->c = c;
  m->base = *base;
  m->compact = compact;
}

void glay__math_multi_measure(
    GLAY_MathMulti * m, bool prescript, const GLAY_MathBox * sub, const GLAY_MathBox * super) {
  const int64_t space = raw(m->c->space_after_script);
  int64_t sub_shift, super_shift;
  if (!sub && !super) {
    return;
  }
  shifts(m, sub, super, &sub_shift, &super_shift);
  if (sub) {
    raise_to(&m->sub_shift, sub_shift, !m->has_sub);
    raise_to(&m->sub_ascent, raw(sub->ascent), !m->has_sub);
    raise_to(&m->sub_descent, raw(sub->descent), !m->has_sub);
    m->has_sub = true;
  }
  if (super) {
    raise_to(&m->super_shift, super_shift, !m->has_super);
    raise_to(&m->super_ascent, raw(super->ascent), !m->has_super);
    raise_to(&m->super_descent, raw(super->descent), !m->has_super);
    m->has_super = true;
  }
  if (prescript) {
    m->before += space + pair_size(sub, super);
    return;
  }
  {
    const int64_t size = m->has_post ? pair_size(sub, super) : cut_size(&m->base, sub, super);
    raise_to(&m->extent, m->after + size + space, !m->has_post);
    m->has_post = true;
    m->after += size + space;
  }
}

/* `extent` is how far the content reaches past the base's inline-end edge. */
static void finish(const GLAY_MathMulti * m, int64_t extent, GLAY_MathScripts * out, bool * clamped) {
  int64_t ascent = raw(m->base.box.ascent), descent = raw(m->base.box.descent);
  if (m->has_sub) {
    ascent = max_of(ascent, m->sub_ascent - m->sub_shift);
    descent = max_of(descent, m->sub_descent + m->sub_shift);
  }
  if (m->has_super) {
    ascent = max_of(ascent, m->super_ascent + m->super_shift);
    descent = max_of(descent, m->super_descent - m->super_shift);
  }
  memset(out, 0, sizeof *out);
  out->box.inline_size = glay_unit_from_raw(m->before + raw(m->base.box.inline_size) + extent, clamped);
  out->box.ascent = glay_unit_from_raw(ascent, clamped);
  out->box.descent = glay_unit_from_raw(descent, clamped);
  out->box.ink_ascent = out->box.ascent;
  out->box.ink_descent = out->box.descent;
  out->base.inline_offset = glay_unit_from_raw(m->before, clamped);
  out->sub.rise = glay_unit_from_raw(-m->sub_shift, clamped);
  out->super.rise = glay_unit_from_raw(m->super_shift, clamped);
}

void glay__math_multi_end(const GLAY_MathMulti * m, GLAY_MathScripts * out, bool * clamped) {
  /* "set inline-size to inline-offset", at the base's end; then "modify inline-size to be at least" each postscript's. */
  finish(m, m->has_post ? max_of(m->extent, 0) : 0, out, clamped);
}

void glay__math_multi_place(GLAY_MathMulti * m, bool prescript, const GLAY_MathBox * sub, const GLAY_MathBox * super,
    GLAY_MathPlace * sub_place, GLAY_MathPlace * super_place, bool * clamped) {
  const int64_t space = raw(m->c->space_after_script), size = pair_size(sub, super);
  int64_t sub_at, super_at;
  if (prescript) {
    m->pre_at += space;
    sub_at = m->pre_at + size - (sub ? raw(sub->inline_size) : 0);
    super_at = m->pre_at + size - (super ? raw(super->inline_size) : 0);
    m->pre_at += size;
  }
  else {
    const int64_t at = m->before + raw(m->base.box.inline_size) + m->post_at;
    sub_at = at - large_op_italic_correction(&m->base);
    super_at = at + italic_correction(&m->base);
    if (m->post_placed) {
      m->post_at += size + space;
    }
    else {
      sub_at += raw(m->base.sub_kern);
      super_at += raw(m->base.super_kern);
      m->post_placed = true;
      m->post_at += cut_size(&m->base, sub, super) + space;
    }
  }
  memset(sub_place, 0, sizeof *sub_place);
  memset(super_place, 0, sizeof *super_place);
  if (sub) {
    sub_place->inline_offset = glay_unit_from_raw(sub_at, clamped);
    sub_place->rise = glay_unit_from_raw(-m->sub_shift, clamped);
  }
  if (super) {
    super_place->inline_offset = glay_unit_from_raw(super_at, clamped);
    super_place->rise = glay_unit_from_raw(m->super_shift, clamped);
  }
}

void glay__math_sub_sup(const GLAY_MathScriptBase * base, const GLAY_MathBox * sub, const GLAY_MathBox * super,
    const GLAY_MathConstants * c, bool compact, GLAY_MathScripts * out, bool * clamped) {
  GLAY_MathMulti m;
  glay__math_multi_begin(&m, base, c, compact);
  glay__math_multi_measure(&m, false, sub, super);
  /* Not at least the base's size, unlike `mmultiscripts`: it is a sum, and a script's margins may make it less. */
  finish(&m, m.extent, out, clamped);
  glay__math_multi_place(&m, false, sub, super, &out->sub, &out->super, clamped);
}

/* The kerning of a glyph at a height above the baseline of its box; a box has none. */
static int64_t kern_of(const GLAY_MathCut * c, GLAY_MathCorner corner, int64_t height, bool * clamped) {
  return c->glyph_known ? raw(glay__math_kern_at(&c->font, c->glyph, corner, glay_unit_from_raw(height + raw(c->down), clamped), clamped)) : 0;
}

GLAY_Unit glay__math_cut_in(const GLAY_MathCut * base, const GLAY_MathCut * script, GLAY_Unit rise, bool super, bool rtl, bool * clamped) {
  const GLAY_MathCorner of_base = super ? (rtl ? GLAY_MATH_CORNER_TOP_LEFT : GLAY_MATH_CORNER_TOP_RIGHT)
                                        : (rtl ? GLAY_MATH_CORNER_BOTTOM_LEFT : GLAY_MATH_CORNER_BOTTOM_RIGHT);
  const GLAY_MathCorner of_script = super ? (rtl ? GLAY_MATH_CORNER_BOTTOM_RIGHT : GLAY_MATH_CORNER_BOTTOM_LEFT)
                                          : (rtl ? GLAY_MATH_CORNER_TOP_RIGHT : GLAY_MATH_CORNER_TOP_LEFT);
  /* "At the bottom of the superscript-glyph bounding box" and "at the top of the base-glyph bounding box"; for a subscript, at
     its top and at the bottom of the base. Each is from the baseline of the box asked. */
  const int64_t near = super ? -raw(script->descent) : raw(script->ascent), edge = super ? raw(base->ascent) : -raw(base->descent);
  const int64_t one = kern_of(base, of_base, raw(rise) + near, clamped) + kern_of(script, of_script, near, clamped);
  const int64_t two = kern_of(base, of_base, edge, clamped) + kern_of(script, of_script, edge - raw(rise), clamped);
  return glay_unit_from_raw(one < two ? one : two, clamped);
}
