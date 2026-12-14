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
 * `position-area` (design.md §12, "Anchor positioning"; CSS Anchor Positioning 1, 'position-area'): which tracks of the
 * grid round the default anchor box a value selects. The grid has three tracks in each physical axis, counted from the
 * left and from the top; a keyword that names a side of a writing mode is read in the containing block's, or for a
 * `self-` keyword in the box's own.
 */

#include "flow_internal.h"

#include <string.h>

/* What one keyword says: its axis where it names one, and the tracks it selects, before a direction is read. */
typedef struct Word {
  int axis;       /* 0 x, 1 y, -1 where the other keyword says */
  bool self;      /* read in the box's own writing mode */
  bool span;      /* the named side track and the center one */
  bool all;       /* span-all */
  bool center;
  int logical;    /* 1 a block keyword, 2 an inline one, 0 neither */
  int side;       /* for a physical word, 0 the low track, 1 the high one; else -1 */
  bool end;       /* for a flow-relative word, the end of its axis, not the start */
} Word;

static bool word_is(const char * w, size_t n, const char * s) {
  return strlen(s) == n && !memcmp(w, s, n);
}

static bool word_read(const GMARK_CSS_Value * v, Word * out) {
  char text[40];
  const char * w = text;
  size_t n;
  memset(out, 0, sizeof *out);
  out->axis = out->side = -1;
  if (!v || v->kind != GMARK_CSS_VAL_KEYWORD || !v->text.data || v->text.length >= sizeof text) {
    return false;
  }
  n = v->text.length;
  for (size_t i = 0; i < n; i++) {
    char c = v->text.data[i];
    text[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
  }
  if (word_is(w, n, "span-all")) {
    out->all = true;
    return true;
  }
  if (word_is(w, n, "center")) {
    out->center = true;
    return true;
  }
  if (n > 5 && !memcmp(w, "span-", 5)) {
    out->span = true;
    w += 5;
    n -= 5;
  }
  if (n > 5 && !memcmp(w, "self-", 5)) {
    out->self = true;
    w += 5;
    n -= 5;
  }
  if (word_is(w, n, "left") || word_is(w, n, "right")) {
    out->axis = 0;
    out->side = w[0] == 'r';
    return true;
  }
  if (word_is(w, n, "top") || word_is(w, n, "bottom")) {
    out->axis = 1;
    out->side = w[0] == 'b';
    return true;
  }
  if (n > 2 && (!memcmp(w, "x-", 2) || !memcmp(w, "y-", 2))) {
    out->axis = w[0] == 'y';
    w += 2;
    n -= 2;
  }
  else if (n > 6 && !memcmp(w, "block-", 6)) {
    out->logical = 1;
    w += 6;
    n -= 6;
  }
  else if (n > 7 && !memcmp(w, "inline-", 7)) {
    out->logical = 2;
    w += 7;
    n -= 7;
  }
  if (word_is(w, n, "start")) {
    return true;
  }
  if (word_is(w, n, "end")) {
    out->end = true;
    return true;
  }
  return false;
}

/* The physical axis of the block axis of `flow`, or with `inline_axis` of its inline one. */
static int axis_of(const GMARK_CSS_Flow * flow, bool inline_axis) {
  return (glay_flow_inline_is_horizontal(flow) == inline_axis) ? 0 : 1;
}

bool glay__position_area(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GMARK_CSS_Flow * cb_flow,
    const GMARK_CSS_Flow * own, GLAY_PositionArea * out) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, id) : NULL;
  Word word[2];
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  if (!n || n > 2) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    if (!word_read(v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v, &word[i])) {
      return false; /* `none` is read here as no area */
    }
  }
  for (size_t i = 0; i < n; i++) {
    if (word[i].logical) {
      word[i].axis = axis_of(word[i].self ? own : cb_flow, word[i].logical == 2);
    }
  }
  if (n == 1) {
    /* "If only a single keyword is given, it behaves as if the second keyword is span-all if the given keyword is
       unambiguous about its axis; otherwise, it behaves as if the given keyword was repeated." */
    word[1] = word[0];
    if (word[0].axis >= 0) {
      word[1].all = true;
      word[1].center = word[1].span = false;
      word[1].axis = !word[0].axis;
    }
  }
  if (word[0].axis < 0 && word[1].axis < 0) {
    /* "The first refers to the block axis of the box's containing block, and the second to the inline axis." For the
       `self-` keywords that writing mode is the box's own, as both pinned browsers have it. */
    word[0].axis = axis_of(word[0].self || word[1].self ? own : cb_flow, false);
    word[1].axis = !word[0].axis;
  }
  else if (word[0].axis < 0) {
    word[0].axis = !word[1].axis;
  }
  else if (word[1].axis < 0) {
    word[1].axis = !word[0].axis;
  }
  if (word[0].axis == word[1].axis) {
    return false;
  }
  for (size_t i = 0; i < 2; i++) {
    const Word * k = &word[i];
    int a = k->axis, track;
    if (k->all) {
      out->first[a] = 0;
      out->last[a] = 2;
      continue;
    }
    if (k->center) {
      out->first[a] = out->last[a] = 1;
      continue;
    }
    if (k->side >= 0) {
      track = k->side ? 2 : 0;
    }
    else {
      track = k->end == glay__start_is_low(k->self ? own : cb_flow, a) ? 2 : 0;
    }
    out->first[a] = (uint8_t)(k->span && track == 2 ? 1 : track);
    out->last[a] = (uint8_t)(k->span && track == 0 ? 1 : track);
  }
  return true;
}

bool glay__start_is_low(const GMARK_CSS_Flow * flow, int a) {
  GMARK_CSS_Side side = a == axis_of(flow, true) ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false);
  return side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_TOP;
}
