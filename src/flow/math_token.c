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
 * The text of `mi`, `mn`, `ms` and `mtext`, and of an `mo` that is not drawn as a stretched glyph (math_internal.h; MathML Core, "Layout of <mtext>").
 *
 * A token's content is a block container's, laid out by the block mode and inline layout. Two things are its own: its text
 * does not wrap (glay__math_text_owner()), and where it is text and nothing else its one line is no line box but the text
 * itself, as tall as its ink, which is what this file makes of it.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/fragment_internal.h"
#include "../math/font_internal.h"
#include "block_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"
#include "math_internal.h"

static bool token(const GLAY_Box * box) {
  const GLAY_BoxMath * math = box ? glay__box_math(box) : NULL;
  return math && (math->element == GLAY_MATH_ELEMENT_TOKEN || math->element == GLAY_MATH_ELEMENT_OPERATOR);
}

bool glay__math_text_owner(const GLAY_Box * box) {
  return token(box) || (glay_box_anonymous(box) && token(glay_box_parent(box)));
}

/* Whether the token `box` has no box in it but text. (A `br`'s, a forced line break, is none.) */
static bool text_only(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    if (!glay__inline_text(env, k)) {
      return false;
    }
  }
  return true;
}

/* "If the text is made of a single glyph with an entry in the MathItalicsCorrectionInfo table": that entry, else 0. */
static GLAY_Result italic_of(BlockLocal * l, const GLAYINLINE_Line * line, GLAY_Unit * out, GLAY_Error * error) {
  const GLAYINLINE_LineRun * run = NULL;
  GLAY_MathFont font;
  GLAY_MathGlyph glyph;
  size_t glyphs = 0;
  bool found;
  GLAY_Result r;
  *out = glay_unit_zero();
  for (size_t i = 0; i < line->run_count; i++) {
    if (line->runs[i].glyph_count) {
      run = &line->runs[i];
      glyphs += run->glyph_count;
    }
  }
  if (glyphs != 1 || run->object || !run->face) {
    return GLAY_OK;
  }
  if ((r = glay__math_font_init(&font, run->face, run->variation, run->size, l->allocator, error)) != GLAY_OK ||
      (r = glay__math_glyph_read(&font, run->glyphs[0].glyph, &found, &glyph, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (found) {
    *out = glyph.italic_correction;
  }
  return GLAY_OK;
}

GLAY_Result glay__math_token_fit(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Unit start = glay__block_content_block_start(l);
  GLAY_InlineLineView view;
  GLAY_LogicalOffset at;
  GLAY_Unit ascent = glay_unit_zero(), descent = glay_unit_zero();
  GLAY_Result r;
  size_t lines;
  if (!token(l->box) || !data->inl || !text_only(data->inl, l->box) || glay__inline_vertical_flow(&l->flow)) {
    return GLAY_OK;
  }
  lines = glay__fragment_builder_child_count(l->builder);
  if (lines > 1) {
    return GLAY_OK; /* it has a forced line break: a block container's lines */
  }
  if (lines && glay__inline_line_view(glay__fragment_builder_child(l->builder, 0, &at), &view) && !view.phantom && l->baselines.has_first) {
    const GLAYINLINE_Rect * ink = &view.line->ink;
    if (ink->width > 0 || ink->height > 0) {
      const double baseline = view.line->baseline;
      if (!glay_unit_from_measure(baseline - ink->y, &ascent, &l->clamped) ||
          !glay_unit_from_measure(ink->y + ink->height - baseline, &descent, &l->clamped)) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave ink bounds that are not numbers", "layout-inline");
      }
    }
    if ((r = italic_of(l, view.line, &l->math_content.italic_correction, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_shift_children(l->builder,
        glay_unit_sub(glay_unit_add(start, ascent, &l->clamped), l->baselines.first, &l->clamped), &l->clamped);
  }
  /* Text with no ink, and none at all, has no height; its baseline is where its content box starts. */
  l->leading = false;
  l->placed = true;
  l->pos = glay_unit_add(ascent, descent, &l->clamped);
  l->baselines.has_first = l->baselines.has_last = true;
  l->baselines.first = l->baselines.last = glay_unit_add(start, ascent, &l->clamped);
  l->inflow_block_end = glay_unit_add(start, l->pos, &l->clamped);
  l->math_content.has_ink = true;
  l->math_content.ink_ascent = ascent;
  l->math_content.ink_descent = descent;
  return GLAY_OK;
}
