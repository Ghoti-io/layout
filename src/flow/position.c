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
 * Positioned layout's offsets (design.md §12, "Positioning"; CSS Positioned Layout 3): a box's used `position`, and how
 * far its insets move it from where the flow put it. The flow is laid out as if no box were moved, and the offset is
 * added where a fragment is placed in its parent, so that it changes no sibling's position, no margin and no baseline,
 * only where the box and what it holds are painted and what scrollable overflow they make.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"

#include <ghoti.io/layout/length.h>

GLAY_Position glay__position(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  static const struct {
    const char * word;
    GLAY_Position position;
  } words[] = {
      {"relative", GLAY_POSITION_RELATIVE},
      {"absolute", GLAY_POSITION_ABSOLUTE},
      {"fixed", GLAY_POSITION_FIXED},
      {"sticky", GLAY_POSITION_STICKY},
  };
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->position);
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(v, words[i].word)) {
      return words[i].position;
    }
  }
  return GLAY_POSITION_STATIC;
}

GLAY_Position glay__box_position(const GLAY_FlowProps * props, const GLAY_Box * box) {
  GLAY_Position at = glay__position(props, (const GMARK_CSS_Computed_Style *)glay_box_style(box));
  if (glay__frameset_mode(glay_box_mode(box))) {
    /* Whatever its style says (frameset.c): in the top layer it is absolute, and never fixed (both pinned browsers). */
    return glay__box_top(box) ? GLAY_POSITION_ABSOLUTE : GLAY_POSITION_STATIC;
  }
  if (glay__box_top(box) && at != GLAY_POSITION_FIXED) {
    return GLAY_POSITION_ABSOLUTE;
  }
  return at;
}

/* One inset: `*set` false for `auto`, and for a percentage of an indefinite size. (Markup computes an anchor() on a box
   that is not absolutely positioned to its fallback, so none reaches here.) */
GLAY_Result glay__inset(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GLAY_Unit * basis,
    bool * set, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  GLAY_LengthKind kind;
  GLAY_Result r;
  *set = false;
  *out = glay_unit_zero();
  if (!v || glay__is_keyword(v, "auto")) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, basis, glay__used_zoom(style), out, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  *set = kind == GLAY_LENGTH_RESOLVED;
  if (!*set) {
    *out = glay_unit_zero();
  }
  return GLAY_OK;
}

/* The four insets of `style` against `basis`, by physical side. */
static GLAY_Result relative_insets(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_InsetBasis * basis, bool set[4], GLAY_Unit v[4], bool * clamped, GLAY_Error * error) {
  bool horizontal = glay_flow_inline_is_horizontal(basis->flow);
  const GLAY_Unit * block = basis->block_size.kind == GLAY_SIZE_DEFINITE ? &basis->block_size.value : NULL;
  const GLAY_Unit * width = horizontal ? &basis->inline_size : block;
  const GLAY_Unit * height = horizontal ? block : &basis->inline_size;
  GLAY_Result r;
  for (int s = 0; s < 4; s++) {
    bool vertical_side = s == GMARK_CSS_SIDE_TOP || s == GMARK_CSS_SIDE_BOTTOM;
    if ((r = glay__inset(style, props->inset[s], vertical_side ? height : width, &set[s], &v[s], clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__used_relative_insets(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_InsetBasis * basis, unsigned * sides, GLAY_Unit out[4], bool * clamped, GLAY_Error * error) {
  static const int opposite[4] = {GMARK_CSS_SIDE_BOTTOM, GMARK_CSS_SIDE_LEFT, GMARK_CSS_SIDE_TOP, GMARK_CSS_SIDE_RIGHT};
  bool set[4];
  GLAY_Unit v[4];
  GLAY_Result r;
  *sides = 0;
  if (glay__position(props, style) != GLAY_POSITION_RELATIVE) {
    return GLAY_OK;
  }
  if ((r = relative_insets(props, style, basis, set, v, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (int s = 0; s < 4; s++) {
    out[s] = set[s] ? v[s] : glay_unit_sub(glay_unit_zero(), v[opposite[s]], clamped);
    *sides |= 1u << s;
  }
  return GLAY_OK;
}

GLAY_Result glay__relative_offset(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_InsetBasis * basis, GLAY_LogicalOffset * offset, bool * clamped, GLAY_Error * error) {
  bool horizontal = glay_flow_inline_is_horizontal(basis->flow);
  GMARK_CSS_Side inline_start = gmark_css_flow_inline_side(basis->flow, false);
  GMARK_CSS_Side block_start = gmark_css_flow_block_side(basis->flow, false);
  bool set[4];
  GLAY_Unit v[4], dx, dy, di, db;
  /* Whether the containing block starts at the right, and at the bottom: the end inset there is the one ignored. */
  bool right_start = (horizontal ? inline_start : block_start) == GMARK_CSS_SIDE_RIGHT;
  bool bottom_start = (horizontal ? block_start : inline_start) == GMARK_CSS_SIDE_BOTTOM;
  GLAY_Result r;
  if (glay__position(props, style) != GLAY_POSITION_RELATIVE) {
    return GLAY_OK;
  }
  if ((r = relative_insets(props, style, basis, set, v, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* §3.3: with one inset of an axis `auto` it is the other's negation; with neither, the containing block's end side is
     ignored (the box is over-constrained). The insets are inward: `right` moves the box left. */
  if (set[GMARK_CSS_SIDE_LEFT] && !(set[GMARK_CSS_SIDE_RIGHT] && right_start)) {
    dx = v[GMARK_CSS_SIDE_LEFT];
  }
  else {
    dx = glay_unit_sub(glay_unit_zero(), v[GMARK_CSS_SIDE_RIGHT], clamped);
  }
  if (set[GMARK_CSS_SIDE_TOP] && !(set[GMARK_CSS_SIDE_BOTTOM] && bottom_start)) {
    dy = v[GMARK_CSS_SIDE_TOP];
  }
  else {
    dy = glay_unit_sub(glay_unit_zero(), v[GMARK_CSS_SIDE_BOTTOM], clamped);
  }
  di = horizontal ? dx : dy;
  db = horizontal ? dy : dx;
  if (inline_start == (horizontal ? GMARK_CSS_SIDE_RIGHT : GMARK_CSS_SIDE_BOTTOM)) {
    di = glay_unit_sub(glay_unit_zero(), di, clamped);
  }
  if (block_start == (horizontal ? GMARK_CSS_SIDE_BOTTOM : GMARK_CSS_SIDE_RIGHT)) {
    db = glay_unit_sub(glay_unit_zero(), db, clamped);
  }
  offset->inline_offset = glay_unit_add(offset->inline_offset, di, clamped);
  offset->block_offset = glay_unit_add(offset->block_offset, db, clamped);
  return GLAY_OK;
}

/* What a sticky mark reads its insets from: the box's style, held. */
typedef struct StickyInsets {
  const GLAY_Allocator * allocator;
  GMARK_CSS_Property_Id id[4];
  GMARK_CSS_Computed_Style * style;
} StickyInsets;

static void sticky_release(const void * data) {
  StickyInsets * s = (StickyInsets *)glay__mutable(data);
  gmark_css_computed_free(s->style);
  s->allocator->free_fn(s->allocator->ctx, s);
}

/* Percentages of a sticky box's insets are of the scrollport. */
static GLAY_Result sticky_insets(const void * data, GLAY_Unit width, GLAY_Unit height, bool set[4], GLAY_Unit v[4],
    bool * clamped, GLAY_Error * error) {
  const StickyInsets * s = (const StickyInsets *)data;
  for (int i = 0; i < 4; i++) {
    bool vertical = i == GMARK_CSS_SIDE_TOP || i == GMARK_CSS_SIDE_BOTTOM;
    GLAY_Result r = glay__inset(s->style, s->id[i], vertical ? &height : &width, &set[i], &v[i], clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__mark_sticky(const GLAY_FlowProps * props, const GLAY_Allocator * a, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * cb_flow, GLAY_Unit cb_inline, bool inline_box, GLAY_FragmentBuilder * builder, size_t index,
    const GLAY_Box * piece_of, bool * clamped,
    GLAY_Error * error) {
  GLAY_StickyMark m;
  StickyInsets * data;
  GMARK_CSS_Side inline_end = gmark_css_flow_inline_side(cb_flow, true), block_end = gmark_css_flow_block_side(cb_flow, true);
  if (glay__position(props, style) != GLAY_POSITION_STICKY) {
    return GLAY_OK;
  }
  memset(&m, 0, sizeof m);
  for (int i = 0; i < 4; i++) {
    bool set;
    GLAY_Result r = glay__inset(style, props->margin[i], &cb_inline, &set, &m.margin[i], clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (inline_box) {
    /* An inline box's block-axis margins take no part in layout (CSS 2 §9.4.2). */
    bool horizontal = glay_flow_inline_is_horizontal(cb_flow);
    m.margin[horizontal ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_LEFT] = glay_unit_zero();
    m.margin[horizontal ? GMARK_CSS_SIDE_BOTTOM : GMARK_CSS_SIDE_RIGHT] = glay_unit_zero();
  }
  m.end_right = inline_end == GMARK_CSS_SIDE_RIGHT || block_end == GMARK_CSS_SIDE_RIGHT;
  m.end_bottom = inline_end == GMARK_CSS_SIDE_BOTTOM || block_end == GMARK_CSS_SIDE_BOTTOM;
  data = (StickyInsets *)a->malloc_fn(a->ctx, sizeof *data);
  if (!data) {
    if (error) {
      error->message = "Out of memory marking a sticky box";
    }
    return GLAY_ERR_OOM;
  }
  data->allocator = a;
  memcpy(data->id, props->inset, sizeof data->id);
  data->style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  m.data = data;
  m.release = sticky_release;
  m.insets = sticky_insets;
  return glay__fragment_builder_mark_sticky(builder, index, &m, piece_of, error);
}

/* glay__relative_offset() of `x`, where `x` has box properties of its own: an anonymous box's style is its parent's, and
   none of its box properties apply; a text run's is its element's. */
static GLAY_Result own_offset(const GLAY_FlowProps * props, const GLAY_InlineEnv * env, const GLAY_Box * x,
    const GLAY_InsetBasis * basis, GLAY_LogicalOffset * offset, bool * clamped, GLAY_Error * error) {
  return glay_box_anonymous(x) || glay_box_mode(x) == &env->text_mode ? GLAY_OK
      : glay__relative_offset(props, (const GMARK_CSS_Computed_Style *)glay_box_style(x), basis, offset, clamped, error);
}

GLAY_Result glay__relative_chain(const GLAY_FlowProps * props, const struct GLAY_InlineEnv * env, const GLAY_Box * box,
    const GLAY_Box * stop, const GLAY_InsetBasis * basis, uint64_t pass, GLAY_LogicalOffset * offset, bool * clamped,
    GLAY_Error * error) {
  GLAY_LogicalOffset sum = {glay_unit_zero(), glay_unit_zero()}, rest;
  const GLAY_Box * up, * x;
  GLAY_Result r;
  if (!box || box == stop) {
    return GLAY_OK;
  }
  if ((r = own_offset(props, env, box, basis, offset, clamped, error)) != GLAY_OK) {
    return r;
  }
  up = glay_box_parent(box);
  for (x = up; x && x != stop && glay__inline_level(env, x); x = glay_box_parent(x)) {
    const GLAY_AncestorMemo * m = glay__box_memo(x);
    if (m->sum_pass == pass) {
      sum.inline_offset = glay_unit_add(sum.inline_offset, m->sum.inline_offset, clamped);
      sum.block_offset = glay_unit_add(sum.block_offset, m->sum.block_offset, clamped);
      break;
    }
    if ((r = own_offset(props, env, x, basis, &sum, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  /* Each box the walk passed keeps what it found from there on. */
  rest = sum;
  for (const GLAY_Box * y = up; y != x; y = glay_box_parent(y)) {
    GLAY_AncestorMemo * m = glay__box_memo(y);
    GLAY_LogicalOffset own = {glay_unit_zero(), glay_unit_zero()};
    m->sum_pass = pass;
    m->sum = rest;
    if ((r = own_offset(props, env, y, basis, &own, clamped, error)) != GLAY_OK) {
      return r;
    }
    rest.inline_offset = glay_unit_sub(rest.inline_offset, own.inline_offset, clamped);
    rest.block_offset = glay_unit_sub(rest.block_offset, own.block_offset, clamped);
  }
  offset->inline_offset = glay_unit_add(offset->inline_offset, sum.inline_offset, clamped);
  offset->block_offset = glay_unit_add(offset->block_offset, sum.block_offset, clamped);
  return GLAY_OK;
}
