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
 * Underscripts and overscripts (underover_internal.h).
 *
 * Where the text contradicts itself, or both browsers leave it:
 *
 *   - The line-descent of `munder` counts "the line-descent of the munder underscript's margin box + UnderShift", but the
 *     underscript is placed "the ink line-descent of the munder base's margin box + UnderShift" below the baseline. The
 *     figure, which `munder` "is laid out as shown on", has the content enclose the underscript where it is placed. Sizes
 *     are made of the places here, and likewise for `mover`.
 *   - `mover` places its overscript by half its inline size, though its inline size counts it from TopAccentAttachment,
 *     which the box model defines as "a reference offset [...] that should be used when positioning that box as an accent".
 *     Half the inline size is used for both here: neither Chromium 159 nor Firefox 162 looks at the attachment. The two
 *     agree where a box has none.
 *   - The text moves the scripts of a large operator by half its LargeOpItalicCorrection, the one under it back and the one
 *     over it on. Chromium 159 and Firefox 162 both leave them centered, and so they are here.
 *   - UnderExtraDescender and OverExtraAscender are the names meant wherever the text has UnderExtraAscender and
 *     OverExtraDescender, which nothing sets or nothing reads.
 *   - "The ascent of the munder underscript" and "the descent of the mover overscript" are those of the ink: the figures
 *     draw the gap that they are added to from ink to ink.
 *   - For a base that is neither a large operator nor stretches along the inline axis, UnderShift is UnderbarVerticalGap or
 *     0 and OverShift is OverbarVerticalGap or what is missing to AccentBaseHeight, without those ascents and descents. An
 *     underscript would be drawn over its base, though the constant is a gap between the two; and the note under `mover`
 *     says that the rule is to "ensure that the bottom of overscript is at least AccentBaseHeight above the alphabetic
 *     baseline of the base". They are added in this case as in the other two, which is where Chromium 159 has the scripts.
 *     Firefox 162 leaves more room, and does not overlap them either.
 */

#include <ghoti.io/layout/macros.h>

#include "underover_internal.h"

#include <stddef.h>
#include <string.h>

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static int64_t max_of(int64_t a, int64_t b) {
  return a > b ? a : b;
}

static int64_t min_of(int64_t a, int64_t b) {
  return a < b ? a : b;
}

/* Half of `twice`, rounded down. */
static GLAY_Unit half_down(int64_t twice, bool * clamped) {
  return glay_unit_from_raw((twice - (twice & 1)) / 2, clamped);
}

/* MathML Core takes StretchStackGapAboveMin for the script under a stretched base and StretchStackGapBelowMin for the one over
   it. OpenType, whose constants they are, defines the first as the gap to the element above the stretched one and the second as
   that to the one below (the MATH table, MathConstants), and they are used so: a sentence that refers to a definition and
   contradicts it is not followed against it. */
static int64_t under_shift(const GLAY_MathUnderOverIn * in, const GLAY_MathConstants * c, int64_t * extra) {
  const int64_t ascent = raw(in->under->ink_ascent);
  *extra = 0;
  if (in->base.large_op) {
    return max_of(raw(c->lower_limit_baseline_drop_min), raw(c->lower_limit_gap_min) + ascent);
  }
  if (in->base_stretchy_inline) {
    return max_of(raw(c->stretch_stack_bottom_shift_down), raw(c->stretch_stack_gap_below_min) + ascent);
  }
  *extra = raw(c->underbar_extra_descender);
  return (in->accent_under ? 0 : raw(c->underbar_vertical_gap)) + ascent;
}

static int64_t over_shift(const GLAY_MathUnderOverIn * in, const GLAY_MathConstants * c, int64_t * extra) {
  const int64_t descent = raw(in->over->ink_descent);
  *extra = 0;
  if (in->base.large_op) {
    return max_of(raw(c->upper_limit_baseline_rise_min), raw(c->upper_limit_gap_min) + descent);
  }
  if (in->base_stretchy_inline) {
    return max_of(raw(c->stretch_stack_top_shift_up), raw(c->stretch_stack_gap_above_min) + descent);
  }
  *extra = raw(c->overbar_extra_ascender);
  return (in->accent ? max_of(raw(c->accent_base_height) - raw(in->base.box.ascent), 0) : raw(c->overbar_vertical_gap)) + descent;
}

void glay__math_under_over(const GLAY_MathUnderOverIn * in, const GLAY_MathConstants * c, GLAY_MathUnderOver * out, bool * clamped) {
  const GLAY_MathBox * base = &in->base.box;
  const int64_t size = raw(base->inline_size);
  int64_t ascent = raw(base->ascent), descent = raw(base->descent);
  /* On the inline axis everything is doubled, and so exact: the start of each child, from the middle of the base, and the
     least start and the greatest end of any. */
  int64_t least = -size, greatest = size, under_start = 0, over_start = 0, extra;
  memset(out, 0, sizeof *out);
  if (in->under) {
    const int64_t under = raw(in->under->inline_size);
    const int64_t drop = raw(base->ink_descent) + under_shift(in, c, &extra);
    under_start = -under;
    least = min_of(least, under_start);
    greatest = max_of(greatest, under);
    ascent = max_of(ascent, raw(in->under->ascent) - drop);
    descent = max_of(descent, raw(in->under->descent) + drop + extra);
    out->under.rise = glay_unit_from_raw(-drop, clamped);
  }
  if (in->over) {
    const int64_t over = raw(in->over->inline_size);
    const int64_t rise = raw(base->ink_ascent) + over_shift(in, c, &extra);
    over_start = -over;
    least = min_of(least, over_start);
    greatest = max_of(greatest, over);
    ascent = max_of(ascent, raw(in->over->ascent) + rise + extra);
    descent = max_of(descent, raw(in->over->descent) - rise);
    out->over.rise = glay_unit_from_raw(rise, clamped);
  }
  {
    /* "The absolute difference": the two change places when negative margins make a box of a negative size. */
    const int64_t width = greatest > least ? greatest - least : least - greatest;
    out->box.inline_size = glay_unit_from_raw((width + (width & 1)) / 2, clamped);
  }
  out->box.ascent = glay_unit_from_raw(ascent, clamped);
  out->box.descent = glay_unit_from_raw(descent, clamped);
  out->box.ink_ascent = out->box.ascent;
  out->box.ink_descent = out->box.descent;
  out->base.inline_offset = half_down(-least - size, clamped);
  out->under.inline_offset = in->under ? half_down(under_start - least, clamped) : glay_unit_zero();
  out->over.inline_offset = in->over ? half_down(over_start - least, clamped) : glay_unit_zero();
}
