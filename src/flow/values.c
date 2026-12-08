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
 * The flow code's readers of computed values (flow_internal.h), and the inline-axis equation of a
 * block-level box in normal flow (CSS 2 §10.3.3, with §10.4's min and max), written once for the block
 * mode and the initial containing block.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_registry.h>

#include "flow_internal.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

static GLAY_Result find(const GMARK_CSS_Registry * registry, const char * name, GMARK_CSS_Property_Id * out,
    GLAY_Error * error) {
  *out = gmark_css_registry_find_property(registry, name, strlen(name));
  if (*out == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "The registry has no property block layout reads", name);
  }
  return GLAY_OK;
}

GLAY_Result glay__flow_props_init(GLAY_FlowProps * p, const GMARK_CSS_Registry * registry, GLAY_Error * error) {
  /* By ::GMARK_CSS_Side: top, right, bottom, left. */
  static const char * const margin[4] = {"margin-top", "margin-right", "margin-bottom", "margin-left"};
  static const char * const padding[4] = {"padding-top", "padding-right", "padding-bottom", "padding-left"};
  static const char * const border[4] = {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"};
  static const char * const border_style[4] = {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"};
  struct {
    const char * name;
    GMARK_CSS_Property_Id * id;
  } one[] = {
      {"display", &p->display},
      {"content", &p->content},
      {"white-space-collapse", &p->white_space_collapse},
      {"box-sizing", &p->box_sizing},
      {"counter-reset", &p->counter_reset},
      {"counter-increment", &p->counter_increment},
      {"counter-set", &p->counter_set},
      {"quotes", &p->quotes},
      {"list-style-type", &p->list_style_type},
      {"list-style-image", &p->list_style_image},
      {"list-style-position", &p->list_style_position},
      {"width", &p->width},
      {"height", &p->height},
      {"min-width", &p->min_width},
      {"min-height", &p->min_height},
      {"max-width", &p->max_width},
      {"max-height", &p->max_height},
  };
  GLAY_Result r;
  memset(p, 0, sizeof *p);
  for (size_t i = 0; i < sizeof one / sizeof one[0]; i++) {
    if ((r = find(registry, one[i].name, one[i].id, error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t s = 0; s < 4; s++) {
    if ((r = find(registry, margin[s], &p->margin[s], error)) != GLAY_OK ||
        (r = find(registry, padding[s], &p->padding[s], error)) != GLAY_OK ||
        (r = find(registry, border[s], &p->border_width[s], error)) != GLAY_OK ||
        (r = find(registry, border_style[s], &p->border_style[s], error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

bool glay__is_keyword(const GMARK_CSS_Value * v, const char * word) {
  size_t n = strlen(word);
  v = glay__value_single(v);
  if (!v || v->kind != GMARK_CSS_VAL_KEYWORD || !v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = v->text.data[i];
    if (c >= 'A' && c <= 'Z') {
      c = (char)(c - 'A' + 'a');
    }
    if (c != word[i]) {
      return false;
    }
  }
  return true;
}

const GMARK_CSS_Value * glay__value_single(const GMARK_CSS_Value * v) {
  /* A grammar of juxtaposed parts (`display`'s `<display-outside> || <display-inside>`) gives a one-part
     value as a list of one, and markup's own reader takes either form (css_compute_algo.c). */
  return v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1 ? &v->children[0] : v;
}

static GLAY_Result root(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GMARK_CSS_Value ** out,
    GLAY_Error * error) {
  *out = glay__value_single(gmark_css_computed_root(style, id));
  if (!*out) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed value for a property block layout reads", NULL);
  }
  return GLAY_OK;
}

GLAY_Result glay__read_size(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_SizeValue * out,
    GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAY_Result r = root(style, property, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->value = v;
  if (glay__is_keyword(v, "auto")) {
    out->kind = GLAY_SV_AUTO;
  }
  else if (glay__is_keyword(v, "none")) {
    out->kind = GLAY_SV_NONE;
  }
  else if (v->math || v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_DIMENSION ||
           v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    out->kind = GLAY_SV_LENGTH;
  }
  else {
    /* min-content, max-content, fit-content, fit-content(), stretch and their legacy spellings: the
       intrinsic sizes are step 3.5's (CSS Sizing 3 and 4). */
    out->kind = GLAY_SV_REFUSED;
  }
  return GLAY_OK;
}

/* The computed `display` is markup's shortest spelling (css_compute_algo.c), so one keyword names every
   pair this step builds: `block`, `flow-root`, `none`, `contents`. Every other value is named and given to its step. */
GLAY_Result glay__read_display(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_DisplayRead * out,
    GLAY_Error * error) {
  static const struct {
    const char * word;
    const char * feature;
    const char * step;
  } later[] = {
      /* A run-in box is inline-level, and a run-in sequence goes into the first inline formatting context of the block
         that follows it, or into an anonymous block with the inline content after it (CSS Display 3, 2.5): inline
         layout's. */
      {"run-in", "display: run-in", "3.3c"},
      {"inline-block", "display: inline-block", "3.3b"},
      {"ruby", "display: ruby", "3.3"},
      {"ruby-base", "display: ruby-base", "3.3"},
      {"ruby-text", "display: ruby-text", "3.3"},
      {"ruby-base-container", "display: ruby-base-container", "3.3"},
      {"ruby-text-container", "display: ruby-text-container", "3.3"},
      {"flex", "display: flex", "6"},
      {"inline-flex", "display: inline-flex", "6"},
      {"grid", "display: grid", "6"},
      {"inline-grid", "display: inline-grid", "6"},
      /* The legacy box, laid out as flex. A vertical one that clamps lines computes to flow-root (inline-block),
         so it never arrives here; markup computes -webkit-flex and -webkit-inline-flex to flex and inline-flex. */
      {"-webkit-box", "display: -webkit-box", "6"},
      {"-webkit-inline-box", "display: -webkit-inline-box", "6"},
      {"table", "display: table", "7"},
      {"inline-table", "display: inline-table", "7"},
      {"table-row-group", "display: table-row-group", "7"},
      {"table-header-group", "display: table-header-group", "7"},
      {"table-footer-group", "display: table-footer-group", "7"},
      {"table-row", "display: table-row", "7"},
      {"table-cell", "display: table-cell", "7"},
      {"table-column-group", "display: table-column-group", "7"},
      {"table-column", "display: table-column", "7"},
      {"table-caption", "display: table-caption", "7"},
      {"math", "display: math", "8"},
  };
  const GMARK_CSS_Value * v;
  GLAY_Result r = root(style, props->display, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->feature = NULL;
  out->step = NULL;
  out->list_item = false;
  if (glay__is_keyword(v, "none")) {
    out->kind = GLAY_DISPLAY_NONE;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "block")) {
    out->kind = GLAY_DISPLAY_BLOCK;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "flow-root")) {
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "contents")) {
    out->kind = GLAY_DISPLAY_CONTENTS;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "inline")) {
    /* `inline flow`, which markup keeps as the one keyword. */
    out->kind = GLAY_DISPLAY_INLINE;
    return GLAY_OK;
  }
  if (glay__is_keyword(v, "list-item")) {
    /* `block flow list-item`, which markup keeps as the one keyword. */
    out->kind = GLAY_DISPLAY_BLOCK;
    out->list_item = true;
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->child_count == 3 && glay__is_keyword(&v->children[0], "block") &&
      glay__is_keyword(&v->children[1], "flow-root") && glay__is_keyword(&v->children[2], "list-item")) {
    /* The other list item a block-level box can be: markup spells every other one with `list-item` in three keywords. */
    out->kind = GLAY_DISPLAY_FLOW_ROOT;
    out->list_item = true;
    return GLAY_OK;
  }
  out->kind = GLAY_DISPLAY_REFUSED;
  for (size_t i = 0; i < sizeof later / sizeof later[0]; i++) {
    if (glay__is_keyword(v, later[i].word)) {
      out->feature = later[i].feature;
      out->step = later[i].step;
      return GLAY_OK;
    }
  }
  /* A pair markup keeps as two or three keywords (`inline flow-root list-item`, `block ruby`). Every such value
     other than the block-level list items read above is inline-level or has an inside a later step builds; the parts
     decide which step. One that names none of them is a value layout does not know. */
  out->feature = "display: a multi-keyword value";
  out->step = NULL;
  if (v->kind == GMARK_CSS_VAL_LIST) {
    bool atomic = false, item = false;
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      atomic = atomic || glay__is_keyword(c, "flow-root");
      item = item || glay__is_keyword(c, "list-item");
    }
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (glay__is_keyword(c, "inline") || glay__is_keyword(c, "ruby") || glay__is_keyword(c, "run-in")) {
        /* An inline list item has a marker (3.3c); an atomic inline (`inline flow-root`) is 3.3b's; ruby is 3.3's. */
        out->step = item || glay__is_keyword(c, "run-in") ? "3.3c" : atomic ? "3.3b" : "3.3";
      }
    }
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (glay__is_keyword(c, "flex") || glay__is_keyword(c, "grid")) {
        out->step = "6";
      }
      else if (glay__is_keyword(c, "table")) {
        out->step = "7";
      }
      else if (glay__is_keyword(c, "math")) {
        out->step = "8";
      }
    }
  }
  if (!out->step) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a display layout does not know", "display");
  }
  return GLAY_OK;
}

bool glay__border_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->box_sizing), "border-box");
}

/* A length-percentage that must be one (padding, a border width, a margin's non-auto value). */
static GLAY_Result length_of(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, GLAY_Unit basis,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAY_LengthKind kind;
  GLAY_Result r = root(style, id, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  r = glay_length_resolve(v, &basis, out, &kind, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed padding, border width or margin is not a length", NULL);
  }
  return GLAY_OK;
}

static void logical_sides(const GMARK_CSS_Flow * flow, GMARK_CSS_Side side[4]) {
  side[0] = gmark_css_flow_inline_side(flow, false);
  side[1] = gmark_css_flow_inline_side(flow, true);
  side[2] = gmark_css_flow_block_side(flow, false);
  side[3] = gmark_css_flow_block_side(flow, true);
}

GLAY_Result glay__read_padding_border(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Edges * padding, GLAY_Edges * border, bool * clamped,
    GLAY_Error * error) {
  GMARK_CSS_Side side[4];
  GLAY_Unit pv[4], bv[4];
  GLAY_Result r;
  logical_sides(flow, side);
  for (size_t i = 0; i < 4; i++) {
    if ((r = length_of(style, props->padding[side[i]], basis, &pv[i], clamped, error)) != GLAY_OK ||
        (r = length_of(style, props->border_width[side[i]], basis, &bv[i], clamped, error)) != GLAY_OK) {
      return r;
    }
    /* Neither takes a negative value; a calculation was range-checked to 0 by the reader. */
    pv[i] = glay_unit_max_of(pv[i], glay_unit_zero());
    bv[i] = glay_unit_max_of(bv[i], glay_unit_zero());
    {
      const GMARK_CSS_Value * bs;
      if ((r = root(style, props->border_style[side[i]], &bs, error)) != GLAY_OK) {
        return r;
      }
      if (glay__is_keyword(bs, "none") || glay__is_keyword(bs, "hidden")) {
        bv[i] = glay_unit_zero();
      }
    }
  }
  padding->inline_start = pv[0];
  padding->inline_end = pv[1];
  padding->block_start = pv[2];
  padding->block_end = pv[3];
  border->inline_start = bv[0];
  border->inline_end = bv[1];
  border->block_start = bv[2];
  border->block_end = bv[3];
  return GLAY_OK;
}

GLAY_Result glay__read_margins(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit basis, GLAY_Margin * is, GLAY_Margin * ie, GLAY_Margin * bs, GLAY_Margin * be,
    bool * clamped, GLAY_Error * error) {
  GMARK_CSS_Side side[4];
  GLAY_Margin * out[4] = {is, ie, bs, be};
  logical_sides(flow, side);
  for (size_t i = 0; i < 4; i++) {
    const GMARK_CSS_Value * v;
    GLAY_Result r = root(style, props->margin[side[i]], &v, error);
    if (r != GLAY_OK) {
      return r;
    }
    out[i]->is_auto = glay__is_keyword(v, "auto");
    out[i]->value = glay_unit_zero();
    if (!out[i]->is_auto && (r = length_of(style, props->margin[side[i]], basis, &out[i]->value, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GMARK_CSS_Property_Id glay__axis_property(const GLAY_FlowProps * props, const GMARK_CSS_Flow * flow, bool inline_axis,
    int which) {
  bool horizontal = gmark_css_flow_axis(flow, inline_axis) == GMARK_CSS_AXIS_HORIZONTAL;
  switch (which) {
  case 0: return horizontal ? props->width : props->height;
  case 1: return horizontal ? props->min_width : props->min_height;
  default: return horizontal ? props->max_width : props->max_height;
  }
}

/* A sizing value as a content-box size: `box-sizing: border-box` takes the padding and border off, and
   never below zero (CSS Sizing 3, 3.1: "the content box size is floored at zero"). */
static GLAY_Result content_size(const GLAY_SizeValue * sv, GLAY_Unit basis, bool border_box, GLAY_Unit pb, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r = glay_length_resolve(sv->value, &basis, out, &kind, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A sizing length did not resolve against a definite basis", NULL);
  }
  if (border_box) {
    *out = glay_unit_sub(*out, pb, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  return GLAY_OK;
}

/* CSS 2 §10.3.3 for one tentative content width (`width` NULL: auto). */
static void solve(GLAY_Unit cb, GLAY_Unit pb, const GLAY_Unit * width, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * content,
    GLAY_Unit * used_ms, GLAY_Unit * used_me, bool * clamped) {
  if (!width) {
    /* "If 'width' is set to 'auto', any other 'auto' values become '0' and 'width' follows from the
       resulting equality." The content width is never negative; what the floor leaves over-constrains
       the equation, which the inline-end margin absorbs below. */
    GLAY_Unit w = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), pb, clamped);
    *content = glay_unit_max_of(w, glay_unit_zero());
    *used_ms = ms.value;
  }
  else {
    GLAY_Unit rest;
    *content = *width;
    /* "If 'width' is not 'auto' and 'border-left-width' + ... + 'margin-right' is larger than the width
       of the containing block, then any 'auto' values for 'margin-left' or 'margin-right' are, for the
       following rules, treated as zero." */
    rest = glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), pb, clamped),
        *width, clamped);
    if (glay_unit_cmp(rest, glay_unit_zero()) < 0) {
      ms.is_auto = false;
      me.is_auto = false;
    }
    if (ms.is_auto && me.is_auto) {
      /* "If both 'margin-left' and 'margin-right' are 'auto', their used values are equal." The leftover
         is not negative here; an odd 1/64 goes to the end side (the start half is truncated). */
      *used_ms = glay_unit_mul_div(rest, 1, 2, GLAY_ROUND_ZERO, clamped);
    }
    else if (ms.is_auto) {
      *used_ms = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, me.value, clamped), pb, clamped), *width, clamped);
    }
    else {
      /* Only the end margin auto, or none: over-constrained, so the inline-end margin (of the containing
         block's direction) takes what is left (CSS Writing Modes 4, 7.1: the rules are in the containing
         block's writing mode). */
      *used_ms = ms.value;
    }
  }
  *used_me = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, *used_ms, clamped), pb, clamped), *content, clamped);
}

GLAY_Result glay__block_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb, GLAY_InlineUsed * out, bool * clamped, GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_SizeValue size, min, max;
  GLAY_Unit pb, content, used_ms, used_me, w, lo = glay_unit_zero(), hi = glay_unit_max();
  bool has_max = false;
  bool bb = glay__border_box(props, style);
  GLAY_Result r;
  /* The box's inline axis is its containing block's (box generation refused any other flow), so the
     containing block's flow names the box's own inline sides, in some order, and the sums are the same. */
  if ((r = glay__read_padding_border(props, style, cb_flow, cb, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, cb_flow, cb, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, cb_flow, true, 0), &size, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, cb_flow, true, 1), &min, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, cb_flow, true, 2), &max, error)) != GLAY_OK) {
    return r;
  }
  pb = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, clamped),
      glay_unit_add(border.inline_start, border.inline_end, clamped), clamped);
  /* A refused value (reported by box generation) reads as the initial one: auto, auto, none. */
  if (min.kind == GLAY_SV_LENGTH && (r = content_size(&min, cb, bb, pb, &lo, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (max.kind == GLAY_SV_LENGTH) {
    if ((r = content_size(&max, cb, bb, pb, &hi, clamped, error)) != GLAY_OK) {
      return r;
    }
    has_max = true;
  }
  if (size.kind == GLAY_SV_LENGTH) {
    if ((r = content_size(&size, cb, bb, pb, &w, clamped, error)) != GLAY_OK) {
      return r;
    }
    solve(cb, pb, &w, ms, me, &content, &used_ms, &used_me, clamped);
  }
  else {
    solve(cb, pb, NULL, ms, me, &content, &used_ms, &used_me, clamped);
  }
  /* §10.4: "If the tentative used width is greater than 'max-width', the rules above are applied again,
     but this time using the computed value of 'max-width' as the computed value for 'width'. If the
     resulting width is smaller than 'min-width', the rules above are applied again, but this time using
     the value of 'min-width' as the computed value for 'width'." */
  if (has_max && glay_unit_cmp(content, hi) > 0) {
    solve(cb, pb, &hi, ms, me, &content, &used_ms, &used_me, clamped);
  }
  if (glay_unit_cmp(content, lo) < 0) {
    solve(cb, pb, &lo, ms, me, &content, &used_ms, &used_me, clamped);
  }
  out->border_box = glay_unit_add(content, pb, clamped);
  out->margin_start = used_ms;
  out->margin_end = used_me;
  return GLAY_OK;
}

void glay__child_space(const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * cb_percent_block,
    const GLAY_Size * cb_available_block, GLAY_Unit border_box_inline, const GLAY_Environment * environment,
    GLAY_ConstraintSpace * out) {
  glay_space_init(out);
  out->flow = *flow;
  out->available_inline.kind = GLAY_SIZE_DEFINITE;
  out->available_inline.value = cb_inline;
  out->percent_inline = out->available_inline;
  out->available_block = *cb_available_block;
  out->percent_block = *cb_percent_block;
  out->fixed_inline.kind = GLAY_SIZE_DEFINITE;
  out->fixed_inline.value = border_box_inline;
  out->environment = environment;
}

void glay__solve_inline_margins(GLAY_Unit cb_inline, GLAY_Unit extent, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit * used_ms,
    GLAY_Unit * used_me, bool * clamped) {
  GLAY_Unit content;
  solve(cb_inline, glay_unit_zero(), &extent, ms, me, &content, used_ms, used_me, clamped);
}

/* A min or max of the orthogonal inline axis: `*has` false for none, for a refused value (read as its initial value)
   and for a percentage of an indefinite basis (CSS 2 §10.7 makes it 0 or none). */
static GLAY_Result orthogonal_limit(const GLAY_SizeValue * sv, const GLAY_Size * basis, bool bb, GLAY_Unit pb, GLAY_Unit * out,
    bool * has, bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  *has = false;
  if (sv->kind != GLAY_SV_LENGTH) {
    return GLAY_OK;
  }
  r = glay_length_resolve(sv->value, basis->kind == GLAY_SIZE_DEFINITE ? &basis->value : NULL, out, &kind, clamped, error);
  if (r != GLAY_OK || kind == GLAY_LENGTH_NEEDS_BASIS) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "An orthogonal flow's sizing value is not a length", NULL);
  }
  if (bb) {
    *out = glay_unit_sub(*out, pb, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  *has = true;
  return GLAY_OK;
}

GLAY_Result glay__orthogonal_inline_size(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * basis, GLAY_Unit * border_box, bool * clamped,
    GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_SizeValue size, min, max;
  GLAY_Unit pb, used, lo, hi;
  bool has_size, has_min, has_max;
  bool bb = glay__border_box(props, style);
  GLAY_Result r;
  if ((r = glay__read_padding_border(props, style, flow, cb_inline, &padding, &border, clamped, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, flow, true, 0), &size, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, flow, true, 1), &min, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, flow, true, 2), &max, error)) != GLAY_OK) {
    return r;
  }
  pb = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, clamped),
      glay_unit_add(border.inline_start, border.inline_end, clamped), clamped);
  if ((r = orthogonal_limit(&size, basis, bb, pb, &used, &has_size, clamped, error)) != GLAY_OK ||
      (r = orthogonal_limit(&min, basis, bb, pb, &lo, &has_min, clamped, error)) != GLAY_OK ||
      (r = orthogonal_limit(&max, basis, bb, pb, &hi, &has_max, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!has_size) {
    return fail(error, GLAY_ERR_INTERNAL, "An orthogonal flow reached layout without a definite inline size", NULL);
  }
  /* CSS 2 §10.4 and §10.7: the max, then the min, which wins a conflict. */
  if (has_max) {
    used = glay_unit_min_of(used, hi);
  }
  if (has_min) {
    used = glay_unit_max_of(used, lo);
  }
  *border_box = glay_unit_add(used, pb, clamped);
  return GLAY_OK;
}
