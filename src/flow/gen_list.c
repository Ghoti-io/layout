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
 * The promise a caller makes about restyles (design.md §12), and the check of it.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>

#include <ghoti.io/markup/css/css_style.h>

#include "../core/box_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "frameset_internal.h"
#include "../core/box_math.h"

#include <string.h>

/* Whether element `n`, or one above it, is in `reported`, or `n` is no longer in the document: it has no style to compare,
   and its box goes with the edit that took it out. */
static bool excused(const GLAY_Context * c, const Seen * reported, GLAY_Node root, GLAY_Node n) {
  GLAY_Node top = n;
  for (; n; n = c->tree->parent(c->tree->user, n)) {
    if (glay__gen_seen_get(reported, n)) {
      return true;
    }
    top = n;
  }
  return top != root;
}

GLAY_Result glay__gen_restyles_check(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_Box * top = glay_box_tree_root(c->boxes);
  const GLAY_Node root = c->tree->root(c->tree->user);
  Seen reported = {0};
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->restyled_count; i++) {
    if (!glay__gen_seen_add(c->a, &reported, c->restyled[i], 1)) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory checking the reported restyles", NULL);
      break;
    }
  }
  for (const GLAY_Box * b = top; b && r == GLAY_OK; b = glay__gen_next_in(b, top)) {
    const GLAY_Node n = (GLAY_Node)glay_box_node(b);
    const GLAY_Pseudo pseudo = glay_box_pseudo(b);
    GMARK_CSS_Computed_Style * style = NULL;
    uint64_t version = 0;
    if (glay_box_anonymous(b) || !n || !glay_box_style_version(b) || c->tree->kind(c->tree->user, n) != GLAY_NODE_ELEMENT ||
        (pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_BEFORE && pseudo != GLAY_PSEUDO_AFTER)) {
      continue;
    }
    /* A text box shares the style of the box it is in, an element's generated text's among them. */
    if (glay_box_mode(b) == &c->inl.text_mode) {
      continue;
    }
    /* A `br` or a `wbr` may share the style of the box it is in, and so has no version of its own. */
    if (glay_box_mode(b) == &c->inl.break_mode && glay_box_style_version(b) == glay_box_style_version(glay_box_parent(b))) {
      continue;
    }
    if (excused(c, &reported, root, n)) {
      continue;
    }
    if ((r = glay__gen_style(c, n, pseudo, &style, &version, error)) != GLAY_OK) {
      break;
    }
    gmark_css_computed_free(style);
    if (version != glay_box_style_version(b)) {
      r = glay__gen_fail(error, GLAY_ERR_INVALID, "An element's style changed and it was not reported as restyled",
          "restyles_reported");
      if (error) {
        error->node = n;
      }
    }
  }
  glay__gen_seen_clear(c->a, &reported);
  return r;
}

/* ---- one element's content again ---- */

bool glay__gen_lists_add(GLAY_Context * c, GLAY_Node node, bool text) {
  if (text) {
    node = c->tree->parent(c->tree->user, node);
    if (!node) {
      return true; /* a text node out of the document: the change of the child list it was taken from says so */
    }
  }
  if (c->listed_count == c->listed_cap) {
    const size_t cap = c->listed_cap ? c->listed_cap * 2 : 8;
    GLAY_Node * grown;
    if (cap > SIZE_MAX / sizeof *grown || !(grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->listed, cap * sizeof *grown))) {
      return false;
    }
    c->listed = grown;
    c->listed_cap = cap;
  }
  c->listed[c->listed_count++] = node;
  return true;
}

static bool attached(const GLAY_Context * c, GLAY_Node n) {
  const GLAY_Node root = c->tree->root(c->tree->user);
  while (n && n != root) {
    n = c->tree->parent(c->tree->user, n);
  }
  return n != NULL;
}

/* Whether an element above `n` is one of those listed. */
static bool listed_over(const GLAY_Context * c, GLAY_Node n) {
  for (n = c->tree->parent(c->tree->user, n); n; n = c->tree->parent(c->tree->user, n)) {
    for (size_t i = 0; i < c->listed_count; i++) {
      if (c->listed[i] == n) {
        return true;
      }
    }
  }
  return false;
}

bool glay__gen_lists_hold(const GLAY_Context * c, GLAY_Node node) {
  return !attached(c, node) || listed_over(c, node);
}

/* Whether the document holds anything that reaches from one element's content to another's, or back. Each is reason to
   make all the boxes; what an edit brings in is found by asking again when the content has been generated. */
static bool reaches(const GLAY_Context * c) {
  return c->paging || c->paged_boxes || c->parented || c->refusal_count || c->typo.count || c->twin_count || c->saw_runin ||
      c->top_count || c->regions.on || c->regions.wanted || c->ref_count || c->asked_n || c->running || c->cq_boxes ||
      !glay__counters_quiet(c->counters);
}

/* Whether a box below `top` is a pseudo-element's: its text may count or quote, and a marker is of a box further up. */
static bool generated_below(const GLAY_Box * top) {
  for (const GLAY_Box * b = glay__gen_next_in(top, top); b; b = glay__gen_next_in(b, top)) {
    if (glay_box_pseudo(b) != GLAY_PSEUDO_NONE || glay__box_line_twin(b)) {
      return true;
    }
  }
  return false;
}

/* What box generation makes of element `n`, whose box is `box`, as a restyle of it asks. */
static GLAY_Result made_of(GLAY_Context * c, GLAY_Node n, const GLAY_Box * box, Made * made, GLAY_Error * error) {
  const GLAY_Box * parent = glay_box_parent(box);
  const GMARK_CSS_Computed_Style * style = glay_box_anonymous(parent) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(parent);
  GMARK_CSS_Flow flow;
  Place place = {style, NULL, SIZE_MAX, NULL, false, false, false, false, GEN_MATH_NONE, false};
  if (style) {
    flow = glay__gen_box_flow(c, parent);
  }
  return glay__gen_element(c, n, GLAY_PSEUDO_NONE, style ? &flow : NULL, style == NULL,
      style == NULL ? (c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE) : (n == c->body ? GLAY_FILL_BODY : GLAY_FILL_NONE), &place,
      made, error);
}

/* The box of element `n` where its content can be generated again alone: a block container in flow or out of it whose
   children are a block container's, with nothing above it that its content reads. NULL in `*box` where not. */
static GLAY_Result list_root(GLAY_Context * c, GLAY_Node n, GLAY_Box ** box, GLAY_Error * error) {
  GLAY_Box * b = glay__gen_map_get(&c->map, n);
  GLAY_Node summary = NULL;
  Made made;
  GLAY_Result r;
  *box = NULL;
  if (!b || n == c->tree->root(c->tree->user) || glay_box_anonymous(glay_box_parent(b)) || glay__box_flex_container(b) ||
      glay__inline_level(&c->inl, b) || glay__box_replaced(b) || glay__frameset_mode(glay_box_mode(b)) || glay__box_split_in(b) ||
      glay__box_table(b)->part != GLAY_TABLE_BOX_NONE || glay__gen_details_of(c, n, &summary)) {
    return GLAY_OK;
  }
  /* (And nothing in a table: its parts' cached results do not all hold once one cell's content is another.) */
  for (const GLAY_Box * a = b; a; a = glay_box_parent(a)) {
    if (glay__box_table(a)->part != GLAY_TABLE_BOX_NONE || glay__box_html(a)->aligned != GLAY_HTML_ALIGN_NONE || glay__box_math(a)) {
      return GLAY_OK;
    }
  }
  if ((r = made_of(c, n, b, &made, error)) != GLAY_OK) {
    return r;
  }
  if (made.makes_box && made.mode == glay_box_mode(b) && !made.columns && !made.flex && !made.part && !made.math && !made.math_table &&
      !made.math_cell && !made.replaced && !made.fieldset && !made.legend && !made.top && !made.list_item && !made.skips &&
      !made.style_contain && made.html.align_descendants == GLAY_HTML_ALIGN_NONE && !made.html.applicable_align && !(glay__gen_scrolls_here(c, n, made.style) && glay__gen_group_wanted(c, made.style))) {
    *box = b;
  }
  gmark_css_computed_free(made.style);
  return GLAY_OK;
}

GLAY_Result glay__gen_lists_plan(GLAY_Context * c, GLAY_Error * error) {
  size_t kept = 0;
  if (reaches(c)) {
    c->rebuild = true;
    return GLAY_OK;
  }
  for (size_t i = 0; i < c->listed_count; i++) {
    GLAY_Node n = c->listed[i];
    GLAY_Box * box = NULL;
    if (!attached(c, n)) {
      continue; /* its boxes go with the list it was taken from */
    }
    /* Generating more is never wrong: climb to the first element that can be generated alone. */
    for (; n; n = c->tree->parent(c->tree->user, n)) {
      GLAY_Result r = list_root(c, n, &box, error);
      if (r != GLAY_OK) {
        return r;
      }
      if (box) {
        break;
      }
    }
    if (!box || c->refusal_count || generated_below(box)) {
      c->rebuild = true;
      return GLAY_OK;
    }
    c->listed[kept++] = n;
  }
  c->listed_count = kept;
  /* One inside another, and one twice, are one. */
  kept = 0;
  for (size_t i = 0; i < c->listed_count; i++) {
    const GLAY_Node n = c->listed[i];
    bool again = listed_over(c, n);
    for (size_t k = 0; k < kept && !again; k++) {
      again = c->listed[k] == n;
    }
    if (!again) {
      c->listed[kept++] = n;
    }
  }
  c->listed_count = kept;
  return GLAY_OK;
}

/* Take away the boxes below `box`, and what names them. */
static void drop_content(GLAY_Context * c, GLAY_Box * box) {
  for (const GLAY_Box * b = box; b; b = glay__gen_next_in(b, box)) {
    glay__inline_forget(&c->inl, b);
    if (b != box && glay_box_node(b) && glay__gen_map_get(&c->map, (GLAY_Node)glay_box_node(b)) == b) {
      glay__gen_map_delete(&c->map, (GLAY_Node)glay_box_node(b));
    }
  }
  for (GLAY_Box * k = (GLAY_Box *)glay__mutable(glay_box_first_child(box)); k;
       k = (GLAY_Box *)glay__mutable(glay_box_next_sibling(k))) {
    glay__gen_free_styles(k);
  }
  glay__box_drop_children(box);
}

GLAY_Result glay__gen_lists_build(GLAY_Context * c, GLAY_Error * error) {
  for (size_t i = 0; i < c->listed_count; i++) {
    const GLAY_Node n = c->listed[i];
    GLAY_Box * box = glay__gen_map_get(&c->map, n);
    GMARK_CSS_Flow flow;
    Made made;
    GLAY_Result r;
    if (!box) {
      c->rebuild = true;
      return GLAY_OK;
    }
    if ((r = made_of(c, n, box, &made, error)) != GLAY_OK) {
      return r;
    }
    flow = glay__gen_box_flow(c, box);
    drop_content(c, box);
    glay__box_set_mode(box, made.mode);
    glay__counters_reset(c->counters, c->tree, &c->langs);
    r = glay__gen_walk(c, n, box, &made, &flow, error);
    if (r == GLAY_OK) {
      r = glay__counters_finish(c->counters, glay__gen_counter_images, c, error);
    }
    if (r == GLAY_OK) {
      r = glay__gen_check_boxes(c, box, true, error);
    }
    gmark_css_computed_free(made.style);
    if (r == GLAY_ERR_OOM || r == GLAY_ERR_LIMIT) {
      return r;
    }
    if (r != GLAY_OK || reaches(c) || generated_below(box)) {
      /* What a generation of everything finds is what the caller is told. */
      if (error) {
        memset(error, 0, sizeof *error);
      }
      c->rebuild = true;
      return GLAY_OK;
    }
    /* No result kept by a box outside is trusted either: the random edits found ones that did not hold, beside floats and
       in orthogonal flows and tables. So layout is done as after a generation of everything. */
    glay__box_cache_drop_down((GLAY_Box *)glay__mutable(glay_box_tree_root(c->boxes)));
    glay__box_cache_drop_up(box);
    glay__box_renew_up(box);
    c->list_builds++;
  }
  return GLAY_OK;
}
