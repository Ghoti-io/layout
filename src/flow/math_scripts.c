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
 * Subscripts and superscripts, and what is under and over a base (math_internal.h), over scripts_internal.h and
 * underover_internal.h. What of it is stretched is math.c's (glay__math_next()).
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../math/underover_internal.h"
#include "block_internal.h"
#include "inline_internal.h"
#include "math_internal.h"

#include <ghoti.io/markup/tree/tree_document.h>

/* ---- which layout it is ---- */

/* Whether `box` is of an `mprescripts` element, whatever its `display`. */
static bool is_prescripts(const GLAY_InlineEnv * inl, const GLAY_Box * box) {
  const char * ns = NULL, * name;
  if (glay_box_anonymous(box) || glay_box_pseudo(box) != GLAY_PSEUDO_NONE || !glay_styled_tree_has(inl->tree, GLAY_STYLED_CB_ELEMENT_NAME)) {
    return false;
  }
  name = inl->tree->element_name(inl->tree->user, glay_box_node(box), &ns);
  return name && ns && !strcmp(name, "mprescripts") && !strcmp(ns, GMARK_TREE_NS_MATHML);
}

/* Where the `mprescripts` of an `mmultiscripts` is among its children, `count` without one. */
static size_t separator(const GLAY_InlineEnv * inl, const GLAY_MathKid * kids, size_t count) {
  size_t i = 0;
  while (i < count && !is_prescripts(inl, kids[i].box)) {
    i++;
  }
  return i;
}

/* "A valid mmultiscripts element": a base, pairs of scripts, and optionally an `mprescripts` and more pairs. */
static bool multi_valid(const GLAY_InlineEnv * inl, const GLAY_MathKid * kids, size_t count) {
  const size_t at = separator(inl, kids, count);
  if (at == 0 || (at - 1) % 2 != 0) {
    return false;
  }
  return at == count || ((count - at - 1) % 2 == 0 && separator(inl, kids + at + 1, count - at - 1) == count - at - 1);
}

GLAY_MathShape glay__math_scripts_shape(const GLAY_FlowProps * props, const GLAY_InlineEnv * inl, const GLAY_Box * box,
    const GLAY_MathKid * kids, size_t count) {
  const GLAY_MathElement e = glay__box_math(box)->element;
  if (e == GLAY_MATH_ELEMENT_MULTISCRIPTS) {
    return multi_valid(inl, kids, count) ? GLAY_MATH_SHAPE_MULTI : GLAY_MATH_SHAPE_ROW;
  }
  if (count != (e == GLAY_MATH_ELEMENT_SUBSUP || e == GLAY_MATH_ELEMENT_UNDEROVER ? 3u : 2u)) {
    return GLAY_MATH_SHAPE_ROW;
  }
  if (e == GLAY_MATH_ELEMENT_SUB || e == GLAY_MATH_ELEMENT_SUP || e == GLAY_MATH_ELEMENT_SUBSUP) {
    return GLAY_MATH_SHAPE_SUB_SUP;
  }
  /* Limits stand beside their operator in a formula that is to be low. */
  return kids[0].embellished && kids[0].op.movablelimits && glay__math_style_compact(props, glay__block_style_of(box))
      ? GLAY_MATH_SHAPE_SUB_SUP
      : GLAY_MATH_SHAPE_UNDER_OVER;
}

/* ---- the layouts ---- */

static GLAY_MathScriptBase base_of(const GLAY_MathKid * kid) {
  GLAY_MathScriptBase base;
  memset(&base, 0, sizeof base);
  base.box = kid->metrics;
  base.large_op = kid->embellished && kid->op.largeop;
  return base;
}

/* Whether the attribute `name` of the element is "true", in ASCII letters of any case. */
static GLAY_Result is_true(const GLAY_MathArrangement * m, const char * name, bool * out, GLAY_Error * error) {
  static const char want[] = "true";
  const GLAY_StyledTree * tree = m->inl->tree;
  const char * value = NULL;
  size_t length = 0, same = 0;
  GLAY_Result r = GLAY_OK;
  if (glay_styled_tree_has(tree, GLAY_STYLED_CB_MATH_ATTRIBUTE)) {
    r = tree->math_attribute(tree->user, glay_box_node(m->box), name, &value, &length, error);
  }
  if (r == GLAY_OK && value && length == sizeof want - 1) {
    while (same < length && (value[same] >= 'A' && value[same] <= 'Z' ? value[same] - 'A' + 'a' : value[same]) == want[same]) {
      same++;
    }
  }
  *out = same == sizeof want - 1;
  return r;
}

static GLAY_Result under_over(GLAY_MathArrangement * m, const GLAY_MathConstants * c, GLAY_Error * error) {
  const GLAY_MathElement e = glay__box_math(m->box)->element;
  GLAY_MathKid * under = e == GLAY_MATH_ELEMENT_OVER ? NULL : &m->kids[1];
  GLAY_MathKid * over = e == GLAY_MATH_ELEMENT_UNDER ? NULL : &m->kids[m->count - 1];
  GLAY_MathUnderOverIn in;
  GLAY_MathUnderOver out;
  GLAY_Unit shift;
  GLAY_Result r;
  memset(&in, 0, sizeof in);
  in.base = base_of(&m->kids[0]);
  in.base_stretchy_inline = m->kids[0].embellished && m->kids[0].op.stretchy && m->kids[0].op.stretches_inline;
  in.under = under ? &under->metrics : NULL;
  in.over = over ? &over->metrics : NULL;
  if ((under && (r = is_true(m, "accentunder", &in.accent_under, error)) != GLAY_OK) ||
      (over && (r = is_true(m, "accent", &in.accent, error)) != GLAY_OK)) {
    return r;
  }
  glay__math_under_over(&in, c, &out, m->clamped);
  m->content = out.box;
  m->kids[0].place = out.base;
  if (under) {
    under->place = out.under;
  }
  if (over) {
    over->place = out.over;
  }
  if (m->pass == GLAY_MATH_PASS_LAYOUT) {
    /* "The middles of these edges are at the same position", as those of a fraction. */
    shift = glay__math_centered(m->available, out.box.inline_size, m->clamped);
    for (size_t i = 0; i < m->count; i++) {
      m->kids[i].place.inline_offset = glay_unit_add(m->kids[i].place.inline_offset, shift, m->clamped);
    }
  }
  return GLAY_OK;
}

/* What a base or a script is to the kerning: its glyph, or a box. */
static GLAY_Result cut_of(const GLAY_MathArrangement * m, const GLAY_MathKid * kid, GLAY_MathCut * out, GLAY_Error * error) {
  const GLAY_Fragment * f = kid->fragment;
  const GLAY_FragmentScroll * scroll = f ? glay_fragment_scroll(f) : NULL;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  out->ascent = kid->metrics.ink_ascent;
  out->descent = kid->metrics.ink_descent;
  /* One whose own baseline is not what it stands on, for containment, for its writing mode or because it scrolls, is a box. */
  if (f && glay_fragment_baselines(f).has_first && !(scroll && scroll->scroll_container) &&
      glay_fragment_flow(f)->writing_mode == gmark_css_computed_flow(m->style).writing_mode &&
      (r = glay__math_glyph_of(f, m->allocator, &out->glyph_known, &out->font, &out->glyph, &out->down, m->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (out->glyph_known) {
    GLAY_MathGlyph g;
    bool found = false;
    if ((r = glay__math_glyph_read(&out->font, out->glyph, &found, &g, m->clamped, error)) != GLAY_OK) {
      return r;
    }
    out->glyph_known = found;
    if (found) {
      out->ascent = glay_unit_sub(g.ascent, out->down, m->clamped);
      out->descent = glay_unit_add(g.descent, out->down, m->clamped);
    }
  }
  return GLAY_OK;
}

/* The kerning of the scripts at the base, whose rises are known. Only a layout knows the glyphs; a script that is NULL has none. */
static GLAY_Result kern(const GLAY_MathArrangement * m, const GLAY_MathKid * sub, const GLAY_MathKid * super, const GLAY_MathScripts * at,
    GLAY_MathScriptBase * base, GLAY_Error * error) {
  const bool rtl = gmark_css_computed_flow(m->style).direction == GMARK_CSS_DIRECTION_RTL;
  GLAY_MathCut b, s;
  GLAY_Result r;
  if (!(m->inl->math_extensions & GLAY_MATH_EXTENSION_KERN) || m->pass != GLAY_MATH_PASS_LAYOUT) {
    return GLAY_OK;
  }
  if ((r = cut_of(m, &m->kids[0], &b, error)) != GLAY_OK) {
    return r;
  }
  if (sub) {
    if ((r = cut_of(m, sub, &s, error)) != GLAY_OK) {
      return r;
    }
    base->sub_kern = glay__math_cut_in(&b, &s, at->sub.rise, false, rtl, m->clamped);
  }
  if (super) {
    if ((r = cut_of(m, super, &s, error)) != GLAY_OK) {
      return r;
    }
    base->super_kern = glay__math_cut_in(&b, &s, at->super.rise, true, rtl, m->clamped);
  }
  return GLAY_OK;
}

/* `msub`, `msup`, `msubsup`, and the three above where their limits have moved. */
static GLAY_Result sub_sup(GLAY_MathArrangement * m, const GLAY_MathConstants * c, GLAY_Error * error) {
  const GLAY_MathElement e = glay__box_math(m->box)->element;
  GLAY_MathScriptBase base = base_of(&m->kids[0]);
  GLAY_MathKid * sub = e == GLAY_MATH_ELEMENT_SUP || e == GLAY_MATH_ELEMENT_OVER ? NULL : &m->kids[1];
  GLAY_MathKid * super = e == GLAY_MATH_ELEMENT_SUB || e == GLAY_MATH_ELEMENT_UNDER ? NULL : &m->kids[m->count - 1];
  GLAY_MathScripts out;
  GLAY_Result r;
  /* The kerning asks how high the scripts are, and moves them along the line alone. */
  for (int kerned = 0; kerned < 2; kerned++) {
    glay__math_sub_sup(&base, sub ? &sub->metrics : NULL, super ? &super->metrics : NULL, c, glay__math_shift_compact(m->props, m->style),
        &out, m->clamped);
    if (!kerned && (r = kern(m, sub, super, &out, &base, error)) != GLAY_OK) {
      return r;
    }
  }
  m->content = out.box;
  m->kids[0].place = out.base;
  if (sub) {
    sub->place = out.sub;
  }
  if (super) {
    super->place = out.super;
  }
  return GLAY_OK;
}

static GLAY_Result multi(GLAY_MathArrangement * m, const GLAY_MathConstants * c, GLAY_Error * error) {
  GLAY_MathScriptBase base = base_of(&m->kids[0]);
  const size_t at = separator(m->inl, m->kids, m->count);
  GLAY_MathMulti s;
  GLAY_MathScripts out;
  GLAY_Result r;
  for (int kerned = 0; kerned < 2; kerned++) {
    glay__math_multi_begin(&s, &base, c, glay__math_shift_compact(m->props, m->style));
    for (size_t i = 1; i + 1 < m->count; i += i == at ? 1 : 2) {
      if (i != at) {
        glay__math_multi_measure(&s, i > at, &m->kids[i].metrics, &m->kids[i + 1].metrics);
      }
    }
    glay__math_multi_end(&s, &out, m->clamped);
    /* The first pair after the base alone stands at it. OpenType has no rule for the scripts before one. */
    if (!kerned && at > 1 && (r = kern(m, &m->kids[1], &m->kids[2], &out, &base, error)) != GLAY_OK) {
      return r;
    }
  }
  m->content = out.box;
  m->kids[0].place = out.base;
  if (at < m->count) {
    m->kids[at].place = out.base;
  }
  for (size_t i = 1; i + 1 < m->count; i += i == at ? 1 : 2) {
    if (i != at) {
      glay__math_multi_place(&s, i > at, &m->kids[i].metrics, &m->kids[i + 1].metrics, &m->kids[i].place, &m->kids[i + 1].place, m->clamped);
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__math_arrange_scripts(GLAY_MathArrangement * m, GLAY_Error * error) {
  GLAY_MathFont font;
  GLAY_MathConstants c;
  GLAY_Result r;
  if (m->shape == GLAY_MATH_SHAPE_ROW) {
    return glay__math_arrange_row(m, error);
  }
  if ((r = glay__math_read_font(m, &font, &c, error)) != GLAY_OK) {
    return r;
  }
  if (m->shape == GLAY_MATH_SHAPE_UNDER_OVER) {
    return under_over(m, &c, error);
  }
  if (m->shape == GLAY_MATH_SHAPE_MULTI) {
    return multi(m, &c, error);
  }
  return sub_sup(m, &c, error);
}
