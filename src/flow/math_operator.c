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
 * Operators (math_internal.h; MathML Core, "Layout of operators"): what an `mo` is read from, and the glyph it is drawn as
 * where it is stretched or large. Any other is text (math_token.c).
 *
 * The arithmetic is in src/math/: the properties in embellish_internal.h, the stretching in stretch_internal.h. A row finds
 * what its operators stretch to (glay__math_next()); an operator reads that from its constraint space.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "block_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "math_items.h"
#include "paragraph_internal.h"

#include <ghoti.io/unicode/utf.h>

/* ---- what is read of an `mo` ---- */

/* The most bytes of a text in several boxes that are read: more than any text the dictionary has. */
#define TEXT_BYTES 32

/* A callback of GLAY_MathOperatorSource::attribute cannot fail, so a failure of the tree's is kept. */
typedef struct Reader {
  const GLAY_FlowProps * props;
  GLAY_InlineEnv * inl;
  bool * clamped;
  GLAY_Result failed;
  GLAY_Error error;
  char joined[TEXT_BYTES];
} Reader;

static const char * name_of(GLAY_MathOperatorAttribute attribute) {
  switch (attribute) {
  case GLAY_MATH_ATTRIBUTE_FORM: return "form";
  case GLAY_MATH_ATTRIBUTE_STRETCHY: return "stretchy";
  case GLAY_MATH_ATTRIBUTE_SYMMETRIC: return "symmetric";
  case GLAY_MATH_ATTRIBUTE_LARGEOP: return "largeop";
  case GLAY_MATH_ATTRIBUTE_MOVABLELIMITS: return "movablelimits";
  case GLAY_MATH_ATTRIBUTE_LSPACE: return "lspace";
  case GLAY_MATH_ATTRIBUTE_RSPACE: return "rspace";
  case GLAY_MATH_ATTRIBUTE_MINSIZE: return "minsize";
  case GLAY_MATH_ATTRIBUTE_MAXSIZE: return "maxsize";
  }
  return "";
}

/* (Text on the two sides of a comment is in two boxes.) */
static GLAY_Result read_text(void * user, const void * core, const char ** text, size_t * length, GLAY_Error * error) {
  Reader * rd = (Reader *)user;
  const GLAY_Box * first = glay_box_first_child((const GLAY_Box *)core);
  size_t used = 0;
  (void)error;
  *text = "";
  *length = 0;
  for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
    if (!glay__inline_text(rd->inl, k)) {
      *text = NULL;
      *length = 0;
      return GLAY_OK;
    }
  }
  if (first && !glay_box_next_sibling(first)) {
    *text = glay_box_text(first, length);
    return GLAY_OK;
  }
  for (const GLAY_Box * k = first; k && used < sizeof rd->joined; k = glay_box_next_sibling(k)) {
    size_t n = 0;
    const char * part = glay_box_text(k, &n);
    n = n < sizeof rd->joined - used ? n : sizeof rd->joined - used;
    if (n) {
      memcpy(rd->joined + used, part, n);
    }
    used += n;
  }
  *text = rd->joined;
  *length = used;
  return GLAY_OK;
}

static const char * read_attribute(void * user, const void * core, GLAY_MathOperatorAttribute attribute, size_t * length) {
  Reader * rd = (Reader *)user;
  const GLAY_StyledTree * tree = rd->inl->tree;
  const char * value = NULL;
  *length = 0;
  if (rd->failed == GLAY_OK && glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)) {
    rd->failed = tree->math_attribute(tree->user, glay_box_node((const GLAY_Box *)core), name_of(attribute), &value, length, &rd->error);
    if (rd->failed != GLAY_OK) {
      value = NULL;
    }
  }
  return value;
}

static GLAY_Result read_length(void * user, const void * core, GLAY_MathOperatorAttribute attribute, GLAY_Unit basis, bool * given,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  Reader * rd = (Reader *)user;
  const GLAY_StyledTree * tree = rd->inl->tree;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Unit value = glay_unit_zero();
  GLAY_Result r;
  *given = false;
  if (!glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_LENGTH)) {
    return GLAY_OK;
  }
  r = tree->math_length(tree->user, glay_box_node((const GLAY_Box *)core), name_of(attribute),
      glay__block_style_of((const GLAY_Box *)core), &basis, &kind, &value, clamped, error);
  if (r == GLAY_OK && kind == GLAY_LENGTH_RESOLVED) {
    *given = true;
    *out = value;
  }
  return r;
}

static GLAY_Unit read_em(void * user, const void * core) {
  Reader * rd = (Reader *)user;
  double px = 0;
  glay__inline_read_size(rd->inl, glay__block_style_of((const GLAY_Box *)core), &px, rd->clamped);
  return glay__math_px(px, rd->clamped);
}

static GLAY_MathOperatorSource source_of(Reader * rd, const GLAY_FlowProps * props, GLAY_InlineEnv * inl, bool * clamped) {
  GLAY_MathOperatorSource s = {rd, read_text, read_attribute, read_length, read_em};
  memset(rd, 0, sizeof *rd);
  rd->props = props;
  rd->inl = inl;
  rd->clamped = clamped;
  rd->failed = GLAY_OK;
  return s;
}

/* `r`, or what an attribute's callback failed with, which was first. */
static GLAY_Result read_done(const Reader * rd, GLAY_Result r, GLAY_Error * error) {
  if (rd->failed != GLAY_OK && error) {
    *error = rd->error;
  }
  return rd->failed != GLAY_OK ? rd->failed : r;
}

GLAY_Result glay__math_operator_read(const GLAY_FlowProps * props, GLAY_InlineEnv * inl, const GLAY_Box * box,
    GLAY_MathOperatorProperties * out, bool * clamped, GLAY_Error * error) {
  Reader rd;
  const GLAY_MathOperatorSource s = source_of(&rd, props, inl, clamped);
  return read_done(&rd, glay__math_operator_properties(&s, &glay__box_math(box)->embellishment, out, clamped, error), error);
}

/* ---- what fonts can do, kept ---- */

/* Slots, of which a key has one: a formula has few operators, at few sizes. */
#define SLOTS 128
/* A construction of more variants and parts than this is not kept past its use, whatever the font says. */
#define KEPT_FORMS 1024

typedef struct GLAY_MathConstructionSlot {
  bool used;
  GFNT_Variation at; /* what `kept.font.variation` points to, unless it is NULL */
  uint32_t glyph, c;
  GLAY_MathAxis axis;
  GLAY_MathKept kept;
} GLAY_MathConstructionSlot;

/* (The faces are the font table's, which keeps them while the context lives; a location is the style's, and compared by its
   coordinates.) */
static bool same_location(const GFNT_Variation * a, const GFNT_Variation * b) {
  return a == b || (a && b && a->count == b->count && a->delta_rounding == b->delta_rounding &&
                       (!a->count || !memcmp(a->coords, b->coords, a->count * sizeof *a->coords)));
}

static bool slot_is(const GLAY_MathConstructionSlot * s, const GLAY_MathFont * font, uint32_t glyph, uint32_t c, GLAY_MathAxis axis) {
  return s->used && s->kept.font.face == font->face && same_location(s->kept.font.variation, font->variation) &&
         s->kept.font.size_px == font->size_px &&
         s->glyph == glyph && s->c == c && s->axis == axis;
}

static size_t slot_of(const GLAY_MathFont * font, uint32_t glyph, uint32_t c, GLAY_MathAxis axis) {
  uint64_t h = (uint64_t)(uintptr_t)font->face, size = 0;
  memcpy(&size, &font->size_px, sizeof size);
  for (size_t i = 0; font->variation && i < font->variation->count; i++) {
    h = (h ^ (uint64_t)(uint16_t)font->variation->coords[i]) * 0x9E3779B97F4A7C15u;
  }
  h = (h ^ (h >> 32) ^ size) * 0x9E3779B97F4A7C15u;
  h = (h ^ (h >> 32) ^ ((uint64_t)glyph << 32 | c)) * 0x9E3779B97F4A7C15u;
  h = (h ^ (h >> 32) ^ (uint64_t)axis) * 0x9E3779B97F4A7C15u;
  return (size_t)(h >> 32) % SLOTS;
}

static void slot_empty(GLAY_InlineEnv * inl, GLAY_MathConstructionSlot * s) {
  glay__math_construction_free(&s->kept.construction);
  inl->a->free_fn(inl->a->ctx, (void *)glay__mutable(s->at.coords));
  memset(s, 0, sizeof *s);
}

/* `font` in the slot, which is empty: for as long as the slot is. */
static GLAY_Result slot_font(GLAY_InlineEnv * inl, GLAY_MathConstructionSlot * s, const GLAY_MathFont * font, GLAY_Error * error) {
  s->kept.font = *font;
  s->kept.font.a = inl->a;
  if (font->variation) {
    const size_t bytes = font->variation->count * sizeof *font->variation->coords;
    GFNT_F2Dot14 * coords = bytes ? (GFNT_F2Dot14 *)inl->a->malloc_fn(inl->a->ctx, bytes) : NULL;
    if (bytes && !coords) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping the forms of a formula's operators", NULL);
    }
    if (bytes) {
      memcpy(coords, font->variation->coords, bytes);
    }
    s->at = *font->variation;
    s->at.coords = coords;
    s->kept.font.variation = &s->at;
  }
  return GLAY_OK;
}

GLAY_Result glay__math_construction_keep(GLAY_InlineEnv * inl, const GLAY_MathFont * font, uint32_t glyph, uint32_t c, GLAY_MathAxis axis,
    const GLAY_MathKept ** out, bool * clamped, GLAY_Error * error) {
  GLAY_MathConstructionSlot * s;
  GLAY_MathConstants constants;
  bool over = false;
  GLAY_Result r;
  *out = NULL;
  if (!inl->math_constructions &&
      !(inl->math_constructions = (GLAY_MathConstructionSlot *)inl->a->calloc_fn(inl->a->ctx, SLOTS, sizeof *inl->math_constructions))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping the forms of a formula's operators", NULL);
  }
  s = &inl->math_constructions[slot_of(font, glyph, c, axis)];
  if (!slot_is(s, font, glyph, c, axis)) {
    slot_empty(inl, s);
    if ((r = slot_font(inl, s, font, error)) != GLAY_OK ||
        (r = glay__math_construction_read(&s->kept.font, glyph, c, axis, inl->max_math_glyphs, &s->kept.construction, &over, error)) != GLAY_OK ||
        (r = glay__math_constants_read(&s->kept.font, &constants, &over, error)) != GLAY_OK) {
      slot_empty(inl, s);
      return r;
    }
    s->glyph = glyph;
    s->c = c;
    s->axis = axis;
    s->kept.axis_height = constants.axis_height;
    s->kept.display_operator_min_height = constants.display_operator_min_height;
    /* One that is too large, or that a length could not hold, is read again for the next that asks. */
    s->used = !over && s->kept.construction.size_count <= KEPT_FORMS && s->kept.construction.part_count <= KEPT_FORMS;
    *clamped = *clamped || over;
  }
  *out = &s->kept;
  return GLAY_OK;
}

void glay__math_constructions_free(GLAY_InlineEnv * inl) {
  for (size_t i = 0; inl->math_constructions && i < SLOTS; i++) {
    slot_empty(inl, &inl->math_constructions[i]);
  }
  if (inl->math_constructions) {
    inl->a->free_fn(inl->a->ctx, inl->math_constructions);
    inl->math_constructions = NULL;
  }
}

/* ---- an operator that is a glyph ---- */

/* An operator the font has forms of along its stretch axis, and that its properties have them drawn for. */
typedef struct Glyph {
  const GLAY_MathKept * kept; ///< NULL: it is text.
  GLAY_MathOperatorProperties op;
} Glyph;

/* The one character that is all of the text of `box`; false where there is none or more. */
static bool one_character(Reader * rd, const GLAY_Box * box, uint32_t * c) {
  const char * text = NULL;
  size_t length = 0;
  (void)read_text(rd, box, &text, &length, NULL); /* (it cannot fail) */
  return text && length && guni_utf8_decode(text, length, c, NULL) == length;
}

uint32_t glay__math_operator_character(const GLAY_FlowProps * props, GLAY_InlineEnv * inl, const GLAY_Box * core, bool * clamped) {
  Reader rd;
  uint32_t c = 0;
  (void)source_of(&rd, props, inl, clamped);
  return one_character(&rd, core, &c) ? c : 0;
}

/* `measuring`: one that stretches along the inline axis is as wide as its text then, and nothing is asked of its font. */
static GLAY_Result glyph_of(const GLAY_BlockModeData * data, BlockLocal * l, bool measuring, Glyph * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_FontEntry * fe = NULL;
  const GLAY_MathKept * kept;
  Reader rd;
  uint32_t c = 0, glyph = 0;
  GLAY_TextStore store = {l->allocator, NULL, 0, 0};
  GLAY_MathFont font;
  bool found = false;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (glay__box_math(l->box)->element != GLAY_MATH_ELEMENT_OPERATOR || !data->inl) {
    return GLAY_OK;
  }
  (void)source_of(&rd, data->props, data->inl, &l->clamped);
  if (!one_character(&rd, l->box, &c)) {
    return GLAY_OK;
  }
  if ((r = glay__math_operator_read(data->props, data->inl, l->box, &out->op, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (out->op.stretchy ? out->op.stretches_inline && measuring : !out->op.largeop || glay__math_style_compact(data->props, style)) {
    return GLAY_OK;
  }
  if ((r = glay__inline_fonts_for(data->inl, style, &fe, error)) != GLAY_OK || !fe) {
    return r;
  }
  if ((r = glay__math_font_of(data->inl, style, &store, &font, &l->clamped, error)) == GLAY_OK &&
      (r = glay__math_glyph_for_char(&font, c, l->flow.direction == GMARK_CSS_DIRECTION_RTL, &found, &glyph, error)) == GLAY_OK && found &&
      (r = glay__math_construction_keep(data->inl, &font, glyph, c,
           out->op.stretchy && out->op.stretches_inline ? GLAY_MATH_AXIS_INLINE : GLAY_MATH_AXIS_BLOCK, &kept, &l->clamped, error)) == GLAY_OK &&
      kept->construction.exists) {
    out->kept = kept;
  }
  glay__text_store_free(&store);
  return r;
}

/* How tall the operator is before it is stretched: the box of its glyph, in whole device px. */
static GLAY_Unit unstretched_height(const Glyph * g, bool * clamped) {
  const GLAY_MathGlyph * base = &g->kept->construction.base;
  return glay_unit_add(glay__math_ink_px(base->ascent, clamped), glay__math_ink_px(base->descent, clamped), clamped);
}

/* The target sizes of a stretchy operator told to reach `to`, held between `minsize` and `maxsize`: *ascent and *descent. */
static GLAY_Result target_of(const GLAY_BlockModeData * data, BlockLocal * l, const Glyph * g, const GLAY_MathStretch * to, GLAY_Unit * ascent,
    GLAY_Unit * descent, GLAY_Error * error) {
  const GLAY_Unit zero = glay_unit_zero(), axis = g->kept->axis_height;
  GLAY_MathOperatorSizes sizes;
  GLAY_Unit t, held;
  Reader rd;
  const GLAY_MathOperatorSource s = source_of(&rd, data->props, data->inl, &l->clamped);
  GLAY_Result r = read_done(&rd, glay__math_operator_sizes(&s, &glay__box_math(l->box)->embellishment,
                                     unstretched_height(g, &l->clamped), &sizes, &l->clamped, error), error);
  if (r != GLAY_OK) {
    return r;
  }
  *ascent = to->ascent;
  *descent = to->descent;
  if (g->op.symmetric) {
    const GLAY_Unit half =
        glay_unit_max_of(glay_unit_sub(to->ascent, axis, &l->clamped), glay_unit_add(to->descent, axis, &l->clamped));
    *ascent = glay_unit_add(half, axis, &l->clamped);
    *descent = glay_unit_sub(half, axis, &l->clamped);
  }
  sizes.minsize = glay_unit_max_of(sizes.minsize, zero);
  sizes.maxsize = glay_unit_max_of(sizes.maxsize, sizes.minsize);
  t = glay_unit_add(*ascent, *descent, &l->clamped);
  if (glay_unit_cmp(t, zero) <= 0) {
    held = sizes.minsize;
    *ascent = glay_unit_add(glay__math_centered(held, zero, &l->clamped), axis, &l->clamped);
  }
  else if (glay_unit_cmp(t, sizes.minsize) < 0 || (sizes.bounded && glay_unit_cmp(sizes.maxsize, t) < 0)) {
    held = glay_unit_cmp(t, sizes.minsize) < 0 ? sizes.minsize : sizes.maxsize;
    *ascent = glay_unit_max_of(zero,
        glay_unit_add(glay_unit_mul_div(glay_unit_sub(*ascent, axis, &l->clamped), glay_unit_to_raw(held), glay_unit_to_raw(t), GLAY_ROUND_NEAREST, &l->clamped), axis, &l->clamped));
  }
  else {
    return GLAY_OK;
  }
  *descent = glay_unit_sub(held, *ascent, &l->clamped);
  return GLAY_OK;
}

GLAY_Result glay__math_operator_measure(const GLAY_BlockModeData * data, BlockLocal * l, bool * sized, GLAY_Error * error) {
  Glyph g;
  GLAY_Result r = glyph_of(data, l, true, &g, error);
  *sized = r == GLAY_OK && g.kept;
  if (*sized) {
    l->acc.min_content = l->acc.max_content = g.kept->construction.preferred_inline_size;
  }
  return r;
}

/* An operator that was measured at its widest form and is told no size: "fall back to the layout algorithm of mtext". It is as
   wide as its text. */
static GLAY_Result as_text(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool grows, GLAY_Error * error) {
  GLAY_Intrinsic text = {{0}, {0}};
  const GLAY_Unit none[2] = {glay_unit_zero(), glay_unit_zero()};
  GLAY_Result r = glay__inline_measure(data->inl, l->box, &l->flow, &l->child_percent_block, NULL, 0, NULL, 0, none, l->allocator, &text,
      &l->clamped, error);
  return r == GLAY_OK ? glay__math_resize(data, step, l, text.max_content, grows, error) : r;
}

GLAY_Result glay__math_operator_draw(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_MathStretch * to = &space->math_stretch;
  GLAY_Unit ascent, descent, height, down = glay_unit_zero();
  GLAY_MathStretched s;
  GLAY_MathItem item;
  GLAY_LogicalRect rect;
  GLAY_FragmentMath * math = NULL;
  bool wide;
  Glyph g;
  GLAY_Result r;
  if (to->kind == GLAY_MATH_STRETCH_SHOWN && glay__box_math(l->box)->element == GLAY_MATH_ELEMENT_OPERATOR && data->inl) {
    if ((r = glay__math_shown_set(data, space, l->box, error)) == GLAY_OK) {
      r = as_text(data, step, l, true, error);
    }
    data->inl->math_shown = NULL;
    return r;
  }
  if ((r = glyph_of(data, l, false, &g, error)) != GLAY_OK || !g.kept) {
    return r;
  }
  wide = g.op.stretchy && g.op.stretches_inline;
  if (wide) {
    if (to->kind != GLAY_MATH_STRETCH_INLINE || l->orthogonal) {
      return GLAY_OK;
    }
    ascent = descent = glay_unit_zero();
    height = to->inline_size; /* (its size along the axis; `minsize` and `maxsize` have no part in it) */
  }
  else if (g.op.stretchy) {
    if (to->kind != GLAY_MATH_STRETCH_BLOCK || l->orthogonal) {
      return as_text(data, step, l, false, error);
    }
    if ((r = target_of(data, l, &g, to, &ascent, &descent, error)) != GLAY_OK) {
      return r;
    }
    height = glay_unit_add(ascent, descent, &l->clamped);
  }
  else {
    /* A large operator: as tall as a displayed one at the least, and centered on the axis. */
    ascent = g.kept->axis_height;
    descent = glay_unit_sub(glay_unit_zero(), ascent, &l->clamped);
    height = g.kept->display_operator_min_height;
  }
  if ((r = glay__math_stretch_boxed(&g.kept->construction, height, &s, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!wide && (g.op.stretchy || g.op.symmetric)) {
    /* "Shifted towards the line-under by a value such that its center aligns with the center of the target." */
    down = glay__math_centered(glay_unit_sub(s.ascent, s.descent, &l->clamped), glay_unit_sub(ascent, descent, &l->clamped), &l->clamped);
  }
  ascent = glay_unit_sub(s.ascent, down, &l->clamped);
  descent = glay_unit_add(s.descent, down, &l->clamped);
  if ((r = glay__math_resize(data, step, l, s.width, wide, error)) != GLAY_OK) {
    return r;
  }
  rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  rect.offset.block_offset = glay__block_content_block_start(l);
  rect.size.inline_size = s.width;
  rect.size.block_size = glay_unit_add(ascent, descent, &l->clamped);
  item = glay__math_item_glyphs(&g.kept->font, &s, &rect);
  if ((r = glay__math_items_make(l->allocator, &item, 1, &math, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__fragment_builder_set_math(l->builder, math);
  l->math_drawn = true;
  l->child = NULL;
  l->leading = false;
  l->placed = true;
  l->pos = rect.size.block_size;
  l->baselines.has_first = l->baselines.has_last = true;
  l->baselines.first = l->baselines.last = glay_unit_add(rect.offset.block_offset,
      glay__inline_over_at_block_start(&l->flow) ? ascent : descent, &l->clamped);
  glay__block_inflow_reach(l, glay_unit_add(rect.offset.inline_offset, s.width, &l->clamped),
      glay_unit_add(rect.offset.block_offset, rect.size.block_size, &l->clamped));
  l->math_content.has_ink = true;
  l->math_content.ink_ascent = ascent;
  l->math_content.ink_descent = descent;
  l->math_content.italic_correction = s.italic_correction;
  return GLAY_OK;
}
