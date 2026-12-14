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
  bool any;       /* a query's `any`, which every set of tracks matches */
} Word;

static bool word_is(const char * w, size_t n, const char * s) {
  return strlen(s) == n && !memcmp(w, s, n);
}

static bool word_read(const char * from, size_t length, Word * out) {
  char text[40];
  const char * w = text;
  size_t n = length;
  memset(out, 0, sizeof *out);
  out->axis = out->side = -1;
  if (!from || length >= sizeof text) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    char c = from[i];
    text[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
  }
  if (word_is(w, n, "any")) { /* of an anchored() query only, which the value's grammar has not */
    out->any = true;
    return true;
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

/* The tracks `n` words (1 or 2) select. `query` is an anchored() query's, where a lone word that names its axis says
   nothing of the other one, and `wild` marks the axes that any tracks match. */
static bool words_select(Word word[2], size_t n, bool query, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * own,
    GLAY_PositionArea * out, bool wild[2]) {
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
      word[1].all = !query;
      word[1].any = query;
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
    if (wild) {
      wild[a] = k->any;
    }
    if (k->all || k->any) {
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

bool glay__position_area(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GMARK_CSS_Flow * cb_flow,
    const GMARK_CSS_Flow * own, GLAY_PositionArea * out) {
  return glay__position_area_value(style ? gmark_css_computed_root(style, id) : NULL, cb_flow, own, out);
}

bool glay__position_area_value(const GMARK_CSS_Value * v, const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Flow * own,
    GLAY_PositionArea * out) {
  Word word[2];
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  if (!n || n > 2) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * w = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (w->kind != GMARK_CSS_VAL_KEYWORD || !word_read(w->text.data, w->text.length, &word[i]) || word[i].any) {
      return false; /* `none` is read here as no area */
    }
  }
  return words_select(word, n, false, cb_flow, own, out, NULL);
}

bool glay__position_area_query(const char * const * text, const size_t * length, size_t n, const GMARK_CSS_Flow * cb_flow,
    const GMARK_CSS_Flow * own, GLAY_PositionArea * out, bool wild[2]) {
  Word word[2];
  if (!n || n > 2) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    if (!word_read(text[i], length[i], &word[i])) {
      return false;
    }
  }
  return words_select(word, n, true, cb_flow, own, out, wild);
}

bool glay__start_is_low(const GMARK_CSS_Flow * flow, int a) {
  GMARK_CSS_Side side = a == axis_of(flow, true) ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false);
  return side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_TOP;
}
