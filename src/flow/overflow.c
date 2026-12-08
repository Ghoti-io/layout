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
 * Overflow (design.md §12, "Overflow"): the used values of `overflow-x` and `overflow-y`, a scroll container's scrollbar
 * gutters, the overflow clip edge, and what a fragment's children add to its scrollable overflow (CSS Overflow 3, 2.2).
 * The block mode and the viewport put them together (block.c).
 */

#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/layout/length.h>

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

static GLAY_Overflow kind_of(const GMARK_CSS_Value * v) {
  return glay__is_keyword(v, "hidden")   ? GLAY_OVERFLOW_HIDDEN
         : glay__is_keyword(v, "clip")   ? GLAY_OVERFLOW_CLIP
         : glay__is_keyword(v, "scroll") ? GLAY_OVERFLOW_SCROLL
         : glay__is_keyword(v, "auto")   ? GLAY_OVERFLOW_AUTO
                                         : GLAY_OVERFLOW_VISIBLE;
}

static bool scrolls(GLAY_Overflow o) {
  return o == GLAY_OVERFLOW_HIDDEN || o == GLAY_OVERFLOW_SCROLL || o == GLAY_OVERFLOW_AUTO;
}

/* One side's `overflow-clip-margin`: `<visual-box> || <length [0,∞]>`, either part omitted (padding-box, 0). */
static GLAY_Result clip_margin(const GMARK_CSS_Value * v, GLAY_Unit * length, int * box, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * parts = v;
  size_t n = 1;
  GLAY_Unit zero = glay_unit_zero();
  *length = zero;
  *box = 1;
  if (!v) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed value for overflow-clip-margin", "overflow-clip-margin");
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    parts = v->children;
    n = v->child_count;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * p = &parts[i];
    if (glay__is_keyword(p, "content-box")) {
      *box = 0;
    }
    else if (glay__is_keyword(p, "padding-box")) {
      *box = 1;
    }
    else if (glay__is_keyword(p, "border-box")) {
      *box = 2;
    }
    else {
      GLAY_LengthKind kind;
      GLAY_Result r = glay_length_resolve(p, &zero, length, &kind, clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (kind != GLAY_LENGTH_RESOLVED) {
        return fail(error, GLAY_ERR_INTERNAL, "A computed overflow-clip-margin is not a length", "overflow-clip-margin");
      }
      *length = glay_unit_max_of(*length, zero);
    }
  }
  return GLAY_OK;
}

/* The scrollbars' thickness and gutter of a scroll container of `style` (`scrollbar-width`, `scrollbar-gutter`). */
static void scrollbars(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_Environment * env,
    GLAY_OverflowUsed * out) {
  const GMARK_CSS_Value * w = style ? gmark_css_computed_root(style, props->scrollbar_width) : NULL;
  const GMARK_CSS_Value * g = style ? gmark_css_computed_root(style, props->scrollbar_gutter) : NULL;
  /* CSS Scrollbars 1, `scrollbar-width`: `none` shows no scrollbar and takes no room; `thin` and `auto` take the
     environment's thickness for each. */
  out->none = glay__is_keyword(w, "none");
  out->thickness = glay_unit_zero();
  if (env && !out->none) {
    out->thickness = glay_unit_max_of(glay__is_keyword(w, "thin") ? env->scrollbar_thin_thickness : env->scrollbar_thickness,
        glay_unit_zero());
  }
  /* `scrollbar-gutter: auto | stable && both-edges?`: markup gives the keywords as a list, or one keyword alone. */
  out->stable = out->both_edges = false;
  if (g && g->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < g->child_count; i++) {
      out->stable = out->stable || glay__is_keyword(&g->children[i], "stable");
      out->both_edges = out->both_edges || glay__is_keyword(&g->children[i], "both-edges");
    }
  }
  else {
    out->stable = glay__is_keyword(g, "stable");
  }
  out->both_edges = out->both_edges && out->stable;
}

static void used_init(GLAY_OverflowUsed * out) {
  memset(out, 0, sizeof *out);
  for (int s = 0; s < 4; s++) {
    out->clip_margin[s] = glay_unit_zero();
    out->clip_box[s] = 1;
  }
  out->thickness = glay_unit_zero();
}

GLAY_Result glay__overflow_read(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_Environment * env,
    GLAY_OverflowUsed * out, bool * clamped, GLAY_Error * error) {
  used_init(out);
  if (!style) {
    return GLAY_OK;
  }
  out->x = kind_of(gmark_css_computed_root(style, props->overflow_x));
  out->y = kind_of(gmark_css_computed_root(style, props->overflow_y));
  /* CSS Overflow 3, 3.1: "if one of overflow-x or overflow-y is neither visible nor clip, then visible is interpreted as
     auto and clip is interpreted as hidden" (the computed value, which markup may already have given). */
  if (scrolls(out->x) || scrolls(out->y)) {
    GLAY_Overflow * axis[2] = {&out->x, &out->y};
    for (int i = 0; i < 2; i++) {
      *axis[i] = *axis[i] == GLAY_OVERFLOW_VISIBLE ? GLAY_OVERFLOW_AUTO : *axis[i] == GLAY_OVERFLOW_CLIP ? GLAY_OVERFLOW_HIDDEN : *axis[i];
    }
    out->scroll = true;
    scrollbars(props, style, env, out);
  }
  if (out->x == GLAY_OVERFLOW_CLIP || out->y == GLAY_OVERFLOW_CLIP) {
    for (int s = 0; s < 4; s++) {
      GLAY_Result r = clip_margin(gmark_css_computed_root(style, props->overflow_clip_margin[s]), &out->clip_margin[s],
          &out->clip_box[s], clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__overflow_paint_contain(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    GLAY_OverflowUsed * out, bool * clamped, GLAY_Error * error) {
  bool margins = out->x == GLAY_OVERFLOW_CLIP || out->y == GLAY_OVERFLOW_CLIP;
  if (out->scroll || !style) {
    return GLAY_OK; /* a scroll container clips at its padding box already, and a box of no style has no containment */
  }
  out->x = GLAY_OVERFLOW_CLIP;
  out->y = GLAY_OVERFLOW_CLIP;
  for (int s = 0; s < 4 && !margins; s++) {
    GLAY_Result r = clip_margin(gmark_css_computed_root(style, props->overflow_clip_margin[s]), &out->clip_margin[s],
        &out->clip_box[s], clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

void glay__overflow_read_viewport(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * source,
    const GMARK_CSS_Computed_Style * root, const GLAY_Environment * env, GLAY_OverflowUsed * out) {
  GLAY_Overflow * axis[2] = {&out->x, &out->y};
  used_init(out);
  if (source) {
    out->x = kind_of(gmark_css_computed_root(source, props->overflow_x));
    out->y = kind_of(gmark_css_computed_root(source, props->overflow_y));
  }
  /* CSS Overflow 3, 3.3: the viewport is a scroll container whatever it takes: "If visible is applied to the viewport,
     it must be interpreted as auto. If clip is applied to the viewport, it must be interpreted as hidden." Its
     scrollbars are the root's (`scrollbar-width` and `scrollbar-gutter` on the root apply to the viewport). */
  for (int i = 0; i < 2; i++) {
    *axis[i] = *axis[i] == GLAY_OVERFLOW_VISIBLE ? GLAY_OVERFLOW_AUTO : *axis[i] == GLAY_OVERFLOW_CLIP ? GLAY_OVERFLOW_HIDDEN : *axis[i];
  }
  out->scroll = true;
  scrollbars(props, root, env, out);
}

bool glay__overflow_scrolls(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return style && (scrolls(kind_of(gmark_css_computed_root(style, props->overflow_x))) ||
                      scrolls(kind_of(gmark_css_computed_root(style, props->overflow_y))));
}

const char * glay__overflow_placement(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow, bool inline_bar, bool block_bar) {
  bool vertical = !glay_flow_inline_is_horizontal(flow);
  bool any = inline_bar || block_bar || o->stable;
  if (!o->scroll || o->none) {
    return NULL; /* no scrollbar shows and none takes room: nothing to place */
  }
  /* Where a scrollbar sits outside horizontal-tb is CSS Overflow 3's scrollbar layout, whose text the pinned set does
     not hold, and the pinned browsers place them differently: with direction rtl in a vertical writing mode Chromium and
     Firefox both put the block-axis scrollbar at the inline-start edge (not the inline-end one, as everywhere else),
     and in vertical-rl Chromium puts the inline-axis scrollbar on the right (the block-start edge) where Firefox puts it
     on the left (block-end). The sideways writing modes were not probed. */
  if (any && (flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_RL || flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR)) {
    return "a scrollbar in a sideways writing mode";
  }
  if (any && vertical && flow->direction == GMARK_CSS_DIRECTION_RTL) {
    return "a scrollbar in a vertical writing mode with direction: rtl";
  }
  if (inline_bar && flow->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL) {
    return "an inline-axis scrollbar in vertical-rl";
  }
  return NULL;
}

const char * glay__overflow_refusal(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow) {
  GLAY_OverflowUsed o;
  bool clamped = false;
  GLAY_Overflow io, bo;
  if (!glay__overflow_scrolls(props, style) || glay__overflow_read(props, style, NULL, &o, &clamped, NULL) != GLAY_OK) {
    return NULL;
  }
  io = glay__overflow_inline(&o, flow);
  bo = glay__overflow_block(&o, flow);
  return glay__overflow_placement(&o, flow, io == GLAY_OVERFLOW_SCROLL || io == GLAY_OVERFLOW_AUTO,
      bo == GLAY_OVERFLOW_SCROLL || bo == GLAY_OVERFLOW_AUTO);
}

GLAY_Overflow glay__overflow_inline(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow) {
  return glay_flow_inline_is_horizontal(flow) ? o->x : o->y;
}

GLAY_Overflow glay__overflow_block(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow) {
  return glay_flow_inline_is_horizontal(flow) ? o->y : o->x;
}

void glay__overflow_gutters(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow, bool inline_bar, bool block_bar, GLAY_Edges * out) {
  GLAY_Unit zero = glay_unit_zero();
  bool block_gutter;
  out->inline_start = out->inline_end = out->block_start = out->block_end = zero;
  if (!o->scroll) {
    return;
  }
  /* CSS Overflow 3, `scrollbar-gutter`: `stable` reserves the gutter of the scrollbar that scrolls the block axis
     whenever that axis is hidden, scroll or auto, on the inline-end edge, and with `both-edges` on the inline-start edge
     as well; the scrollbar shows in it. Both pinned browsers place the block-axis scrollbar and its gutter there in
     horizontal-tb (either direction) and in vertical-lr and vertical-rl with an ltr direction, and the inline-axis
     scrollbar on the block-end edge in horizontal-tb and vertical-lr; box generation refuses the rest. */
  block_gutter = block_bar || (o->stable && scrolls(glay__overflow_block(o, flow)));
  if (block_gutter) {
    out->inline_end = o->thickness;
    if (o->both_edges) {
      out->inline_start = o->thickness;
    }
  }
  if (inline_bar) {
    out->block_end = o->thickness;
  }
}

GLAY_LogicalRect glay__overflow_clip_edge(const GLAY_OverflowUsed * o, const GMARK_CSS_Flow * flow, GLAY_LogicalSize size,
    const GLAY_Edges * padding, const GLAY_Edges * border, bool * clamped) {
  GMARK_CSS_Side side[4];
  const GLAY_Unit * pad[4] = {&padding->inline_start, &padding->inline_end, &padding->block_start, &padding->block_end};
  const GLAY_Unit * bord[4] = {&border->inline_start, &border->inline_end, &border->block_start, &border->block_end};
  GLAY_Unit in[4]; /* how far inside the border box each edge lies */
  GLAY_LogicalRect out;
  side[0] = gmark_css_flow_inline_side(flow, false);
  side[1] = gmark_css_flow_inline_side(flow, true);
  side[2] = gmark_css_flow_block_side(flow, false);
  side[3] = gmark_css_flow_block_side(flow, true);
  for (int i = 0; i < 4; i++) {
    int vb = o->clip_box[side[i]];
    GLAY_Unit inset = vb == 2 ? glay_unit_zero() : vb == 1 ? *bord[i] : glay_unit_add(*bord[i], *pad[i], clamped);
    in[i] = glay_unit_sub(inset, o->clip_margin[side[i]], clamped);
  }
  out.offset.inline_offset = in[0];
  out.offset.block_offset = in[2];
  out.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.inline_size, in[0], clamped), in[1], clamped), glay_unit_zero());
  out.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, in[2], clamped), in[3], clamped), glay_unit_zero());
  return out;
}
