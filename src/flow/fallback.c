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
 * Position options (design.md §12, "Anchor positioning"; CSS Anchor Positioning 1, "Overflow Management"): which of a
 * positioned box's styles it is laid out with. The containing block lays the box out with its current styles, and where
 * its margin box is not in its inset-modified containing block, with each entry of `position-try-fallbacks` in turn,
 * the first that fits being its styles from then on; where none does it keeps the current ones. `position-try-order`
 * puts the entries, and the base styles, in the order of the room they leave. The solver (absolute.c) does the laying
 * out; here are the styles.
 */

#include "flow_internal.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "region.h"

#include <stdlib.h>
#include <string.h>

static void release(void * style) {
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)style);
}

static const GLAY_Box * containing_box(const GLAY_OofSolve * s, const GLAY_Oof * e) {
  return e->inline_cb ? e->cb_box : s->holder_box;
}

/* The style of box `b`, under `top`, inheriting from the styles above it as they now are, or from `under` where that is `top`. */
static GLAY_Result style_under(const GLAY_StyledTree * t, const GLAY_Box * b, const GLAY_Box * top, const void * under, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  const GLAY_Node node = (GLAY_Node)glay_box_node(b);
  const GLAY_Box * up = glay_box_parent(b);
  uint64_t version = 0;
  while (up != top && (glay_box_anonymous(up) || glay__box_flow_root(up))) {
    up = glay_box_parent(up);
  }
  return t->style_with_parents(t->user, node, glay_box_pseudo(b), (const GMARK_CSS_Computed_Style *)(up == top && under ? under : glay_box_style(up)), NULL, out, &version, error);
}

/* What fragment box `top` shows is not in it: that its option changes nothing for that is asked of the outermost boxes of it, and refused where
   it does. */
static GLAY_Result shown_same(GLAY_OofSolve * s, const GLAY_Box * top, GLAY_Error * error) {
  const GLAY_StyledTree * t = s->tree;
  const GLAY_Box * shown = glay__region_shown(top);
  for (const GLAY_Box * b = shown ? glay_box_first_child(shown) : NULL; b;) {
    const GLAY_Box * next = glay_box_anonymous(b) ? glay_box_first_child(b) : NULL;
    const GLAY_Node node = (GLAY_Node)glay_box_node(b);
    if (!glay_box_anonymous(b) && node && t->kind(t->user, node) == GLAY_NODE_ELEMENT) {
      unsigned char x[GMARK_CSS_COMPUTED_HASH_LENGTH], y[GMARK_CSS_COMPUTED_HASH_LENGTH];
      GMARK_CSS_Computed_Style * style = NULL, * was = NULL;
      GLAY_Result r = style_under(t, b, top, NULL, &style, error);
      if (r == GLAY_OK) {
        r = style_under(t, b, top, glay__box_base_style(top), &was, error);
      }
      if (r != GLAY_OK) {
        gmark_css_computed_free(style);
        return r;
      }
      const bool same = !style || !was || (gmark_css_computed_hash(style, x) == GMARK_CSS_OK && gmark_css_computed_hash(was, y) == GMARK_CSS_OK && !memcmp(x, y, sizeof x));
      gmark_css_computed_free(style);
      gmark_css_computed_free(was);
      if (!same) {
        return s->refuse(s->user, top, "a position option of a fragment box that its contents inherit from", "7.Z1b", error);
      }
    }
    while (!next && b != shown) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
  return GLAY_OK;
}

/* An accepted property is not inherited, so a descendant sees an option only where it says `inherit`: with the option's
   style, or without it, make the styles of the boxes under `top` again from the ones above them. */
static GLAY_Result restyle_under(GLAY_OofSolve * s, const GLAY_Box * top, bool option, GLAY_Error * error) {
  const GLAY_StyledTree * t = s->tree;
  if (!glay_styled_tree_has(t, GLAY_STYLED_CB_STYLE_WITH_PARENTS)) {
    return GLAY_OK;
  }
  for (const GLAY_Box * b = glay_box_first_child(top); b;) {
    const GLAY_Box * next;
    GLAY_Node node = (GLAY_Node)glay_box_node(b);
    if (!glay_box_anonymous(b) && node && t->kind(t->user, node) == GLAY_NODE_ELEMENT) {
      GMARK_CSS_Computed_Style * style = NULL;
      if (option) {
        GLAY_Result r = style_under(t, b, top, NULL, &style, error);
        if (r != GLAY_OK) {
          return r;
        }
      }
      glay__box_set_option_style(b, style, release);
    }
    next = glay_box_first_child(b);
    while (!next && b != top) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
  return option ? shown_same(s, top, error) : GLAY_OK;
}

/* Give the box of `e` the styles with entry `option`; `*is` false, and no change, where it is no option. */
static GLAY_Result apply(GLAY_OofSolve * s, const GLAY_Oof * e, size_t option, bool * is, GLAY_Error * error) {
  const GLAY_Box * box = e->box;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Result r;
  *is = true;
  if (option != s->computed) {
    GMARK_CSS_Flow flow = e->inline_cb ? e->cb_flow : s->flow;
    r = s->tree->position_option_style(s->tree->user, (GLAY_Node)glay_box_node(box), glay_box_pseudo(box), option, &flow,
        &style, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (!style) {
      *is = false;
      return GLAY_OK;
    }
  }
  bool had = glay_box_style(box) != glay__box_base_style(box);
  glay__box_set_option_style(box, style, release);
  s->applied = option;
  return style || had ? restyle_under(s, box, style != NULL, error) : GLAY_OK;
}

typedef struct Choice {
  size_t option;
  GLAY_Unit size;
  size_t at;
} Choice;

static int by_size(const void * a, const void * b) {
  const Choice * x = (const Choice *)a, * y = (const Choice *)b;
  int c = glay_unit_cmp(y->size, x->size);
  return c ? c : (x->at > y->at) - (x->at < y->at);
}

/* The physical axis `position-try-order` sorts by (0 is x), -1 for `normal`. */
static int try_axis(const GLAY_OofSolve * s, const GLAY_Oof * e) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(
      (const GMARK_CSS_Computed_Style *)glay_box_style(e->box), s->props->position_try_order);
  GMARK_CSS_Flow flow = e->inline_cb ? e->cb_flow : s->flow;
  int block = flow.writing_mode == GMARK_CSS_WRITING_MODE_HORIZONTAL_TB ? 1 : 0;
  if (!v) {
    return -1;
  }
  return glay__is_keyword(v, "most-width") ? 0
      : glay__is_keyword(v, "most-height") ? 1
      : glay__is_keyword(v, "most-block-size") ? block
      : glay__is_keyword(v, "most-inline-size") ? 1 - block : -1;
}

/* List the options to try: the base styles and the entries, but not `but`'s where `skip`; sorted by the room they leave
   where `axis` says one. */
static GLAY_Result list_options(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, bool skip,
    size_t but, int axis, GLAY_Error * error) {
  const GLAY_Allocator * a = s->allocator;
  size_t n = 0;
  GLAY_Result r;
  if (s->options + 1 > s->order_capacity) {
    size_t * grown = (size_t *)a->realloc_fn(a->ctx, s->order, (s->options + 1) * sizeof *grown);
    if (!grown) {
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory listing a box's position options", NULL);
      return GLAY_ERR_OOM;
    }
    s->order = grown;
    s->order_capacity = s->options + 1;
  }
  for (size_t i = 0; i <= s->options; i++) {
    size_t option = i ? i - 1 : GLAY_POSITION_OPTION_NONE;
    if (!skip || option != but) {
      s->order[n++] = option;
    }
  }
  s->order_count = n;
  s->order_at = 0;
  if (axis < 0 || n < 2) {
    return GLAY_OK;
  }
  Choice * sorted = (Choice *)a->malloc_fn(a->ctx, n * sizeof *sorted);
  if (!sorted) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory sorting a box's position options", NULL);
    return GLAY_ERR_OOM;
  }
  size_t kept = 0;
  for (size_t i = 0; i < n; i++) {
    GLAY_Unit size[2];
    bool is;
    if ((r = apply(s, e, s->order[i], &is, error)) != GLAY_OK) {
      a->free_fn(a->ctx, sorted);
      return r;
    }
    if (!is) {
      continue;
    }
    if ((r = glay__oof_imcb(s, e, builder, size, error)) != GLAY_OK) {
      a->free_fn(a->ctx, sorted);
      return r;
    }
    sorted[kept].option = s->order[i];
    sorted[kept].size = size[axis];
    sorted[kept].at = i;
    kept++;
  }
  if (kept > 1) {
    qsort(sorted, kept, sizeof *sorted, by_size);
  }
  for (size_t i = 0; i < kept; i++) {
    s->order[i] = sorted[i].option;
  }
  s->order_count = kept;
  a->free_fn(a->ctx, sorted);
  return GLAY_OK;
}

/* Apply the first of the listed options from `order_at` on that is one; past the last, the current styles, to stay. */
static GLAY_Result next_listed(GLAY_OofSolve * s, const GLAY_Oof * e, GLAY_Error * error) {
  GLAY_Result r;
  bool is = false;
  for (; s->order_at < s->order_count; s->order_at++) {
    if ((r = apply(s, e, s->order[s->order_at], &is, error)) != GLAY_OK || is) {
      return r;
    }
  }
  s->trying = GLAY_TRY_KEPT;
  return apply(s, e, s->current, &is, error);
}

/* A box with options lays what it holds out once for each it tries (the current styles, the others, and the one kept),
   so boxes with options nested in one another multiply. Whether `box`, with `count` of its own, is in no other such box
   or the product along the chain stays within GLAY_Limits::max_position_layouts. It depends on the styles of the boxes
   round it alone, so a layout that reuses what an earlier one made decides as a layout from nothing does. */
static bool affordable(const GLAY_OofSolve * s, const GLAY_Box * box, size_t count) {
  uint64_t product = (uint64_t)count + 2;
  bool nested = false;
  for (const GLAY_Box * a = glay_box_parent(box); a; a = glay_box_parent(a)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay__box_base_style(a);
    if (!style || glay_box_anonymous(a) || !glay_box_node(a)) {
      continue;
    }
    size_t n = gmark_css_computed_position_option_count(style);
    GLAY_Position at = glay__box_position(s->props, a);
    if (!n || (at != GLAY_POSITION_ABSOLUTE && at != GLAY_POSITION_FIXED)) {
      continue;
    }
    n = n < s->max_options ? n : s->max_options;
    nested = true;
    if (product > s->max_layouts / ((uint64_t)n + 2)) {
      return false;
    }
    product *= (uint64_t)n + 2;
  }
  return !nested || product <= s->max_layouts;
}

GLAY_Result glay__fallback_begin(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder,
    GLAY_Error * error) {
  const GLAY_Box * box = e->box;
  GLAY_PositionState * st = glay__box_position_state(box);
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
  GLAY_Position position = glay__box_position(s->props, box);
  size_t count = 0, recorded = GLAY_POSITION_OPTION_NONE;
  bool changed = false, is;
  GLAY_Result r;
  s->begun = s->next + 1;
  s->trying = GLAY_TRY_NONE;
  s->options = 0;
  s->computed = s->current = s->applied = GLAY_POSITION_OPTION_NONE;
  if (glay_box_style(box) != glay__box_base_style(box)) {
    glay__box_set_option_style(box, NULL, release);
    if ((r = restyle_under(s, box, false, error)) != GLAY_OK) {
      return r;
    }
  }
  if (style && glay_box_node(box) && !glay_box_anonymous(box) &&
      (position == GLAY_POSITION_ABSOLUTE || position == GLAY_POSITION_FIXED)) {
    count = gmark_css_computed_position_option_count(style);
  }
  if (count && !glay_styled_tree_has(s->tree, GLAY_STYLED_CB_POSITION_OPTION_STYLE)) {
    if ((r = s->refuse(s->user, box, "position_option_style", "-", error)) != GLAY_OK) {
      return r;
    }
    count = 0;
  }
  if (count && !affordable(s, box, count < s->max_options ? count : s->max_options)) {
    count = 0;
  }
  glay__box_set_positioned_by_option(box, count != 0);
  if (!count) {
    return GLAY_OK;
  }
  if (glay_styled_tree_has(s->tree, GLAY_STYLED_CB_POSITION_OPTION)) {
    r = s->tree->position_option(s->tree->user, (GLAY_Node)glay_box_node(box), glay_box_pseudo(box), &recorded, &changed,
        error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (recorded != GLAY_POSITION_OPTION_NONE && (recorded >= count || glay__region_later(box))) {
    recorded = GLAY_POSITION_OPTION_NONE;
  }
  /* A containing block that is another box's is a fallback-sensitive change, which only layout sees. */
  const void * cb = glay_box_node(containing_box(s, e));
  changed = changed || (st->placed && st->containing != cb);
  s->computed = recorded;
  s->current = changed ? GLAY_POSITION_OPTION_NONE : recorded;
  s->options = count < s->max_options ? count : s->max_options;
  s->trying = GLAY_TRY_CURRENT;
  if ((r = apply(s, e, s->current, &is, error)) != GLAY_OK) {
    return r;
  }
  /* With nothing recorded, `position-try-order` chooses among all the options before any overflows, as both pinned
     browsers do; the base styles, once chosen, are kept while they fit, like a recorded option. */
  int axis = try_axis(s, e);
  bool stays = st->placed && !changed && st->option == GLAY_POSITION_OPTION_NONE;
  if (axis >= 0 && s->current == GLAY_POSITION_OPTION_NONE && !stays) {
    s->trying = GLAY_TRY_OPTION;
    if ((r = list_options(s, e, builder, false, 0, axis, error)) != GLAY_OK) {
      return r;
    }
    return next_listed(s, e, error);
  }
  return GLAY_OK;
}

GLAY_Result glay__fallback_next(GLAY_OofSolve * s, const GLAY_Oof * e, const GLAY_FragmentBuilder * builder, bool * again,
    GLAY_Error * error) {
  GLAY_Result r;
  *again = true;
  if (s->trying == GLAY_TRY_CURRENT) {
    size_t was = s->current;
    int axis = try_axis(s, e);
    s->trying = GLAY_TRY_OPTION;
    if ((r = list_options(s, e, builder, true, was, axis, error)) != GLAY_OK || (r = next_listed(s, e, error)) != GLAY_OK) {
      return r;
    }
    /* No other option, and the current styles are what was just laid out. */
    *again = !(s->trying == GLAY_TRY_KEPT && !s->order_count);
    return GLAY_OK;
  }
  s->order_at++;
  return next_listed(s, e, error);
}

void glay__fallback_commit(GLAY_OofSolve * s, const GLAY_Oof * e, bool fits, bool lost_anchor) {
  GLAY_PositionState * st = glay__box_position_state(e->box);
  st->has_options = s->options != 0;
  st->option = s->options ? s->applied : GLAY_POSITION_OPTION_NONE;
  st->recalculated = s->options && s->applied != s->computed;
  st->containing = glay_box_node(containing_box(s, e));
  st->containing_flow = e->inline_cb ? e->cb_flow : s->flow;
  st->placed = true;
  /* CSS Anchor Positioning 1, 'position-visibility'. */
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(e->box);
  st->hidden = (lost_anchor && glay__position_visibility_has(s->props, style, "anchor-valid")) ||
      (!fits && glay__position_visibility_has(s->props, style, "no-overflow"));
}

/* ---- anchored() container queries (CSS Anchor Positioning 2) ---- */

static const char * const TACTICS[] = {"flip-block", "flip-inline", "flip-start", "flip-x", "flip-y"};

/* The place of the word in TACTICS, or -1. */
static int tactic_of(const char * w, size_t n) {
  for (size_t t = 0; t < sizeof TACTICS / sizeof *TACTICS; t++) {
    size_t i = 0;
    for (; i < n && TACTICS[t][i]; i++) {
      char c = w[i] >= 'A' && w[i] <= 'Z' ? (char)(w[i] - 'A' + 'a') : w[i];
      if (c != TACTICS[t][i]) {
        break;
      }
    }
    if (i == n && !TACTICS[t][i]) {
      return (int)t;
    }
  }
  return -1;
}

static void entry_leaves(const GMARK_CSS_Value * v, GLAY_AnchoredOption * a, GMARK_CSS_String * name, int depth) {
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; depth < 4 && i < v->child_count; i++) {
      entry_leaves(&v->children[i], a, name, depth + 1);
    }
  }
  else if (v->kind == GMARK_CSS_VAL_DASHED_IDENT) {
    *name = v->text;
  }
  else if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    int t = tactic_of(v->text.data, v->text.length);
    if (t >= 0 && a->tactics < sizeof a->tactic) {
      a->tactic[a->tactics++] = (uint8_t)t;
    }
  }
}

void glay__anchored_entry(const GMARK_CSS_Value * list, size_t option, GLAY_AnchoredOption * a, GMARK_CSS_String * name) {
  const GMARK_CSS_Value * entry = list;
  name->data = NULL;
  name->length = 0;
  if (list && list->kind == GMARK_CSS_VAL_LIST && list->separator == GMARK_CSS_SEP_COMMA) {
    entry = option < list->child_count ? &list->children[option] : NULL;
  }
  if (!entry) {
    return;
  }
  a->applied = true;
  entry_leaves(entry, a, name, 0);
  if (!name->length && !a->tactics) {
    a->area = glay__position_area_value(entry, &a->cb_flow, &a->own, &a->tracks);
  }
}

bool glay__anchored_matches(const GLAY_AnchoredOption * a, const char * value, size_t length) {
  const char * word[5];
  size_t len[5], n = 0, names = 0, tactics = 0;
  uint8_t tactic[5];
  const char * name = NULL;
  size_t name_length = 0;
  for (size_t i = 0; i < length;) {
    size_t start;
    while (i < length && (value[i] == ' ' || value[i] == '\t' || value[i] == '\n' || value[i] == '\r' || value[i] == '\f')) {
      i++;
    }
    start = i;
    while (i < length && value[i] != ' ' && value[i] != '\t' && value[i] != '\n' && value[i] != '\r' && value[i] != '\f') {
      i++;
    }
    if (i > start) {
      if (n == sizeof word / sizeof *word) {
        return false;
      }
      word[n] = value + start;
      len[n++] = i - start;
    }
  }
  if (n == 1 && len[0] == 4 && (word[0][0] | 32) == 'n' && (word[0][1] | 32) == 'o' && (word[0][2] | 32) == 'n' &&
      (word[0][3] | 32) == 'e') {
    return !a->applied;
  }
  for (size_t i = 0; i < n; i++) {
    int t = tactic_of(word[i], len[i]);
    if (len[i] > 2 && word[i][0] == '-' && word[i][1] == '-') {
      name = word[i];
      name_length = len[i];
      names++;
    }
    else if (t >= 0) {
      tactic[tactics++] = (uint8_t)t;
    }
  }
  if (!n || !a->applied) {
    return false;
  }
  if (names || tactics) {
    /* "If any of the <dashed-ident> or <try-tactic> are left out of the query value, they need to be left out in the
       applied value", and the order of the tactics is significant. */
    if (a->area || names + tactics != n || names > 1 || tactics != a->tactics || memcmp(tactic, a->tactic, tactics)) {
      return false;
    }
    return names ? a->name && strlen(a->name) == name_length && !memcmp(a->name, name, name_length) : !a->name;
  }
  GLAY_PositionArea want;
  bool wild[2] = {false, false};
  if (!a->area || !glay__position_area_query(word, len, n, &a->cb_flow, &a->own, &want, wild)) {
    return false;
  }
  for (int axis = 0; axis < 2; axis++) {
    if (!wild[axis] && (want.first[axis] != a->tracks.first[axis] || want.last[axis] != a->tracks.last[axis])) {
      return false;
    }
  }
  return true;
}
