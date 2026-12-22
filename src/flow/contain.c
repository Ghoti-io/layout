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
 * Containment (design.md §12, "Containment"): what `contain` and `content-visibility` give a box (CSS Containment 2),
 * and the size its size containment takes (`contain-intrinsic-width` and `-height`, CSS Sizing 4, 5.2). Box generation
 * and the block mode put them to use.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/length.h>

#include "../core/box_internal.h"
#include "flow_internal.h"

#include <ghoti.io/markup/css/css_container.h>

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* One keyword of `contain`. */
static void contain_word(const GMARK_CSS_Value * v, GLAY_Containment * out) {
  if (glay__is_keyword(v, "strict")) {
    out->size = out->layout = out->style = out->paint = true;
  }
  else if (glay__is_keyword(v, "content")) {
    out->layout = out->style = out->paint = true;
  }
  else if (glay__is_keyword(v, "size")) {
    out->size = true;
  }
  else if (glay__is_keyword(v, "inline-size")) {
    out->inline_size = true;
  }
  else if (glay__is_keyword(v, "layout")) {
    out->layout = true;
  }
  else if (glay__is_keyword(v, "style")) {
    out->style = true;
  }
  else if (glay__is_keyword(v, "paint")) {
    out->paint = true;
  }
}

void glay__containment_read(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Containment * out) {
  const GMARK_CSS_Value * c, * cv;
  memset(out, 0, sizeof *out);
  if (!style) {
    return;
  }
  /* `contain: none | strict | content | [[size | inline-size] || layout || style || paint]`: markup gives the keywords
     as a list, or one keyword alone. */
  c = gmark_css_computed_root(style, props->contain);
  if (c && c->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < c->child_count; i++) {
      contain_word(&c->children[i], out);
    }
  }
  else if (c) {
    contain_word(c, out);
  }
  /* CSS Containment 2, 4: `hidden` gives the box size, layout, style and paint containment and skips its contents;
     `auto` "turn[s] on layout containment, style containment, and paint containment", and the element skips its
     contents, with the size containment that gives, only while it is not relevant to the user (box generation). */
  out->contain_style = out->style;
  cv = gmark_css_computed_root(style, props->content_visibility);
  if (glay__is_keyword(cv, "hidden")) {
    out->size = out->layout = out->style = out->paint = out->skips = true;
  }
  else if (glay__is_keyword(cv, "auto")) {
    out->layout = out->style = out->paint = out->cv_auto = true;
  }
  /* CSS Conditional 5, 5.1: `container-type: size` "Applies style containment and size containment to the principal
     box, and establishes an independent formatting context"; `inline-size` the same with inline-size containment;
     `scroll-state` applies none. */
  {
    GMARK_CSS_Container_Info info;
    if (gmark_css_container_info(style, &info) == GMARK_CSS_OK &&
        (info.types & (GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE))) {
      if (info.types & GMARK_CSS_CONTAINER_TYPE_SIZE) {
        out->size = true;
      }
      else {
        out->inline_size = true;
      }
      out->style = out->contain_style = true;
      out->query = true;
    }
    /* CSS Anchor Positioning 2: `anchored` "applies style containment to the query container". */
    if (gmark_css_container_info(style, &info) == GMARK_CSS_OK && (info.types & GMARK_CSS_CONTAINER_TYPE_ANCHORED)) {
      out->style = out->contain_style = true;
    }
  }
  out->any = out->size || out->inline_size || out->layout || out->style || out->paint || (cv && !glay__is_keyword(cv, "visible"));
}

GLAY_Result glay__contain_intrinsic(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool width,
    GLAY_Unit * out, bool * remembered, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, width ? props->contain_intrinsic_width
                                                                           : props->contain_intrinsic_height)
                                    : NULL;
  const GMARK_CSS_Value * parts = v;
  size_t n = 1;
  GLAY_Unit zero = glay_unit_zero();
  *out = zero;
  *remembered = false;
  if (!v) {
    return GLAY_OK;
  }
  /* `none | <length [0,∞]> | auto [<length [0,∞]> | none]`. */
  if (v->kind == GMARK_CSS_VAL_LIST) {
    parts = v->children;
    n = v->child_count;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * p = &parts[i];
    if (glay__is_keyword(p, "auto")) {
      *remembered = true;
    }
    else if (!glay__is_keyword(p, "none")) {
      GLAY_LengthKind kind;
      GLAY_Result r = glay_length_resolve(p, &zero, glay__used_zoom(style), out, &kind, clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (kind != GLAY_LENGTH_RESOLVED) {
        return fail(error, GLAY_ERR_INTERNAL, "A computed contain-intrinsic size is not a length",
            width ? "contain-intrinsic-width" : "contain-intrinsic-height");
      }
      *out = glay_unit_max_of(*out, zero);
    }
  }
  return GLAY_OK;
}

bool glay__contain_empty(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool width) {
  const GLAY_BoxSkip * skip = glay__box_skip(box);
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, width ? props->contain_intrinsic_width : props->contain_intrinsic_height);
  const size_t n = !v ? 0 : v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * p = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(p, "auto") ? skip->skipping && skip->remembered : !glay__is_keyword(p, "none")) {
      return false;
    }
  }
  return true;
}

GLAY_Result glay__contain_used(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool width, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GLAY_BoxSkip * skip = glay__box_skip(box);
  bool remembered = false;
  GLAY_Result r = glay__contain_intrinsic(props, style, width, out, &remembered, clamped, error);
  if (r == GLAY_OK && remembered && skip->skipping && skip->remembered) {
    *out = width ? skip->width : skip->height;
  }
  return r;
}
