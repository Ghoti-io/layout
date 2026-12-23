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
 * `menclose` of MathML 4 (math_internal.h), over enclosure_internal.h; `radical` and `longdiv` over radical_internal.h and
 * the stretching of their signs. It is laid out so only where the caller asks for it (::GLAY_MATH_EXTENSION_MENCLOSE).
 */

#include <ghoti.io/layout/macros.h>

#include "../math/enclosure_internal.h"
#include "../math/radical_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "math_items.h"

/* U+221A SQUARE ROOT, U+27CC LONG DIVISION, U+0029 RIGHT PARENTHESIS */
#define RADICAL_SIGN 0x221A
#define DIVISION_SIGN 0x27CC
#define PARENTHESIS 0x0029

#define MAX_ITEMS (GLAY_MATH_MAX_STROKES + 4)

/* An enclosure as it is made: the room is the greatest of what the notations take. */
typedef struct Enclosure {
  GLAY_MathArrangement * m;
  GLAY_MathFont font;
  GLAY_MathConstants constants;
  GLAY_MathEnclosing in;
  GLAY_MathRoom room;
  bool rtl;
  GLAY_MathConstruction radical, division, parenthesis; /* the last where the division sign does not reach */
  GLAY_MathStretched radical_sign, division_sign;
  bool radical_drawn, division_drawn;
  GLAY_MathRadical root;
} Enclosure;

static GLAY_Result notations_read(GLAY_MathArrangement * m, GLAY_MathNotations * out, GLAY_Error * error) {
  const GLAY_StyledTree * tree = m->inl->tree;
  const char * value = NULL;
  size_t length = 0;
  GLAY_Result r = GLAY_OK;
  *out = 0;
  if (glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE) &&
      (r = tree->math_attribute(tree->user, glay_box_node(m->box), "notation", &value, &length, error)) == GLAY_OK && value) {
    *out = glay__math_notations(value, length);
  }
  return r;
}

static void widen(GLAY_Unit * room, GLAY_Unit to) {
  *room = glay_unit_max_of(*room, to);
}

/* What the two signs need, as text of the element is mirrored or not. In a measure only their widest forms are known. */
static GLAY_Result signs_read(Enclosure * e, GLAY_MathNotations n, GLAY_Error * error) {
  GLAY_Result r;
  if (n & GLAY_MATH_NOTATION_RADICAL) {
    if ((r = glay__math_sign_read(e->m, &e->font, RADICAL_SIGN, e->rtl, &e->radical, error)) != GLAY_OK) {
      return r;
    }
    widen(e->rtl ? &e->room.right : &e->room.left, e->radical.preferred_inline_size);
  }
  if (n & GLAY_MATH_NOTATION_LONGDIV) {
    if ((r = glay__math_sign_read(e->m, &e->font, DIVISION_SIGN, false, &e->division, error)) != GLAY_OK ||
        (r = glay__math_sign_read(e->m, &e->font, PARENTHESIS, false, &e->parenthesis, error)) != GLAY_OK) {
      return r;
    }
    widen(&e->room.left, e->division.preferred_inline_size);
    widen(&e->room.left, e->parenthesis.preferred_inline_size);
  }
  return GLAY_OK;
}

static GLAY_Result stretch(const GLAY_MathConstruction * sign, GLAY_Unit target, bool * drawn, GLAY_MathStretched * out, bool * clamped,
    GLAY_Error * error) {
  *drawn = true;
  if (!sign->exists) {
    *drawn = glay__math_unstretched(sign, target, out);
    return GLAY_OK;
  }
  return glay__math_stretch(sign, target, out, clamped, error);
}

static GLAY_Unit height(const GLAY_MathStretched * s, bool * clamped) {
  return glay_unit_add(s->ascent, s->descent, clamped);
}

GLAY_Result glay__math_division_sign(const GLAY_MathConstruction * division, const GLAY_MathConstruction * parenthesis, GLAY_Unit target,
    bool * drawn, GLAY_MathStretched * out, bool * clamped, GLAY_Error * error) {
  GLAY_MathStretched other;
  bool found;
  GLAY_Result r = stretch(division, target, drawn, out, clamped, error);
  if (r != GLAY_OK || (*drawn && out->covers) || (r = stretch(parenthesis, target, &found, &other, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (found && (!*drawn || glay_unit_cmp(height(&other, clamped), height(out, clamped)) > 0)) {
    *out = other;
    *drawn = true;
  }
  return GLAY_OK;
}

/* The two signs as they are drawn, and the room they take. */
static GLAY_Result signs_lay_out(Enclosure * e, GLAY_MathNotations n, GLAY_Error * error) {
  bool * clamped = e->m->clamped;
  const GLAY_MathBox * base = &e->m->kids[0].metrics;
  GLAY_Result r;
  if (n & GLAY_MATH_NOTATION_RADICAL) {
    const bool display = !glay__math_style_compact(e->m->props, e->m->style);
    if ((r = stretch(&e->radical, glay__math_radical_target(&e->constants, display, base, clamped), &e->radical_drawn, &e->radical_sign,
             clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__math_square_root(&e->constants, display, base, &e->radical_sign, &e->root, clamped);
    widen(e->rtl ? &e->room.right : &e->room.left, e->radical_sign.width);
    widen(&e->room.over, glay_unit_sub(e->root.box.ascent, e->in.ascent, clamped));
    widen(&e->room.under, glay_unit_sub(e->root.box.descent, e->in.descent, clamped));
  }
  if (n & GLAY_MATH_NOTATION_LONGDIV) {
    const GLAY_Unit over = glay_unit_add(e->in.pad_block, e->in.thickness, clamped);
    const GLAY_Unit target = glay_unit_add(glay_unit_add(e->in.ascent, e->in.descent, clamped), over, clamped);
    if ((r = glay__math_division_sign(&e->division, &e->parenthesis, target, &e->division_drawn, &e->division_sign, clamped, error)) != GLAY_OK) {
      return r;
    }
    widen(&e->room.left, e->division_sign.width);
    widen(&e->room.over, over);
    widen(&e->room.under, glay_unit_sub(height(&e->division_sign, clamped), target, clamped));
  }
  return GLAY_OK;
}

/* The inline offset in the math content box of what is at `x` from the line-left edge of the contents. */
static GLAY_Unit from_start(const Enclosure * e, GLAY_Unit x, GLAY_Unit inline_size) {
  bool * clamped = e->m->clamped;
  return e->rtl ? glay_unit_add(e->room.right, glay_unit_sub(glay_unit_sub(e->in.inline_size, x, clamped), inline_size, clamped), clamped)
                : glay_unit_add(e->room.left, x, clamped);
}

static void bar(const Enclosure * e, GLAY_Unit x, GLAY_Unit rise, GLAY_Unit inline_size, GLAY_Unit block_size, bool upright,
    GLAY_MathItem * items, size_t * n) {
  if (glay_unit_cmp(inline_size, glay_unit_zero()) > 0 && glay_unit_cmp(block_size, glay_unit_zero()) > 0) {
    GLAY_MathItem * it = &items[(*n)++];
    memset(it, 0, sizeof *it);
    it->kind = GLAY_MATH_ITEM_BAR;
    it->upright = upright;
    it->rect = glay__math_rect(e->m, from_start(e, x, inline_size), rise, inline_size, block_size);
  }
}

static GLAY_MathItem glyphs(const Enclosure * e, const GLAY_MathStretched * s, GLAY_Unit x, GLAY_Unit rise) {
  const GLAY_LogicalRect at = glay__math_rect(e->m, from_start(e, x, s->width), glay_unit_add(rise, s->ascent, e->m->clamped), s->width,
      glay_unit_add(s->ascent, s->descent, e->m->clamped));
  return glay__math_item_glyphs(&e->font, s, &at);
}

static GLAY_Result draw(const Enclosure * e, GLAY_MathNotations n, const GLAY_MathStroke * strokes, size_t count, GLAY_Error * error) {
  GLAY_MathItem items[MAX_ITEMS];
  bool * clamped = e->m->clamped;
  const GLAY_Unit zero = glay_unit_zero();
  size_t k = 0;
  for (size_t i = 0; i < count; i++) {
    const GLAY_MathStroke * s = &strokes[i];
    GLAY_MathItem * it = &items[k];
    if (s->kind == GLAY_MATH_STROKE_BAR) {
      bar(e, s->x, s->rise, s->inline_size, s->block_size, s->upright, items, &k);
      continue;
    }
    memset(it, 0, sizeof *it);
    k++;
    it->thickness = e->in.thickness;
    if (s->kind == GLAY_MATH_STROKE_LINE) {
      it->kind = GLAY_MATH_ITEM_LINE;
      it->from = glay__math_rect(e->m, from_start(e, s->x, zero), s->rise, zero, zero).offset;
      it->to = glay__math_rect(e->m, from_start(e, s->x1, zero), s->rise1, zero, zero).offset;
      continue;
    }
    it->kind = GLAY_MATH_ITEM_ROUND;
    it->rect = glay__math_rect(e->m, from_start(e, s->x, s->inline_size), s->rise, s->inline_size, s->block_size);
    it->radius.inline_size = s->radius_inline;
    it->radius.block_size = s->radius_block;
  }
  if (n & GLAY_MATH_NOTATION_RADICAL) {
    if (e->radical_drawn) {
      items[k++] = glyphs(e, &e->radical_sign, e->rtl ? e->in.inline_size : glay_unit_sub(zero, e->radical_sign.width, clamped),
          e->root.surd.rise);
    }
    bar(e, zero, e->root.overbar.rise, e->in.inline_size, e->root.overbar.thickness, false, items, &k);
  }
  if (n & GLAY_MATH_NOTATION_LONGDIV) {
    const GLAY_Unit over = glay_unit_add(e->in.ascent, glay_unit_add(e->in.pad_block, e->in.thickness, clamped), clamped);
    if (e->division_drawn) {
      items[k++] = glyphs(e, &e->division_sign, glay_unit_sub(zero, e->division_sign.width, clamped),
          glay_unit_sub(over, e->division_sign.ascent, clamped));
    }
    bar(e, zero, over, e->in.inline_size, e->in.thickness, false, items, &k);
  }
  return glay__math_draw(e->m, items, k, error);
}

static GLAY_Result enclose(Enclosure * e, GLAY_MathNotations n, GLAY_Error * error) {
  GLAY_MathArrangement * m = e->m;
  const GLAY_MathBox * base = &m->kids[0].metrics;
  GLAY_MathStroke strokes[GLAY_MATH_MAX_STROKES];
  size_t count;
  double ex = 0;
  GLAY_Result r;
  if ((r = glay__math_read_font(m, &e->font, &e->constants, error)) != GLAY_OK ||
      (r = glay__math_x_height(&e->font, &ex, error)) != GLAY_OK) {
    return r;
  }
  e->rtl = gmark_css_computed_flow(m->style).direction == GMARK_CSS_DIRECTION_RTL;
  e->in.rtl = e->rtl;
  e->in.inline_size = base->inline_size;
  e->in.ascent = glay_unit_max_of(base->ascent, base->ink_ascent);
  e->in.descent = glay_unit_max_of(base->descent, base->ink_descent);
  e->in.pad_inline = glay__math_px(0.4 * e->font.em_px, m->clamped);
  e->in.pad_block = glay__math_px(0.5 * ex, m->clamped);
  e->in.thickness = glay_unit_max_of(e->constants.fraction_rule_thickness, glay_unit_zero());
  count = glay__math_enclosure(&e->in, n, strokes, &e->room, m->clamped);
  if (m->pass != GLAY_MATH_PASS_LAYOUT) {
    if ((r = signs_read(e, n, error)) == GLAY_OK) {
      m->content.inline_size = glay_unit_add(glay_unit_add(e->room.left, base->inline_size, m->clamped), e->room.right, m->clamped);
    }
    return r;
  }
  {
    /* Only a measure has room for the widest forms of the signs. */
    const GLAY_MathRoom room = e->room;
    r = signs_read(e, n, error);
    e->room = room;
  }
  if (r != GLAY_OK || (r = signs_lay_out(e, n, error)) != GLAY_OK) {
    return r;
  }
  m->content.inline_size = glay_unit_add(glay_unit_add(e->room.left, base->inline_size, m->clamped), e->room.right, m->clamped);
  m->content.ascent = m->content.ink_ascent = glay_unit_add(e->in.ascent, e->room.over, m->clamped);
  m->content.descent = m->content.ink_descent = glay_unit_add(e->in.descent, e->room.under, m->clamped);
  m->kids[0].place.inline_offset = e->rtl ? e->room.right : e->room.left;
  return draw(e, n, strokes, count, error);
}

GLAY_Result glay__math_arrange_enclose(GLAY_MathArrangement * m, GLAY_Error * error) {
  GLAY_MathNotations n;
  Enclosure e;
  GLAY_Result r = notations_read(m, &n, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!n) {
    /* "if no notation is given, or if it is an empty string, then menclose should not draw": its contents, as they are. */
    m->content = m->kids[0].metrics;
    m->content.italic_correction = glay_unit_zero();
    return GLAY_OK;
  }
  memset(&e, 0, sizeof e);
  e.m = m;
  r = enclose(&e, n, error);
  glay__math_construction_free(&e.radical);
  glay__math_construction_free(&e.division);
  glay__math_construction_free(&e.parenthesis);
  return r;
}
