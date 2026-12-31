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
#include "gen_within.h"
#include "inline_internal.h"
#include "frameset_internal.h"
#include "region.h"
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
    /* A fragment box's style is the one the element has in a box of its number. */
    const uint64_t number = pseudo == GLAY_PSEUDO_NONE ? glay__region_number(b) : 0;
    bool inside = false;
    if ((r = number ? glay__gen_fragment_style(c, n, number, &style, &version, &inside, error)
                    : glay__gen_style(c, n, pseudo, &style, &version, error)) != GLAY_OK) {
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

/* `list`, with room for one more of `size` bytes after its `count`; NULL where there is no memory, `list` as it was. */
static void * room(const GLAY_Allocator * a, void * list, size_t count, size_t * cap, size_t size) {
  const size_t wider = *cap ? *cap * 2 : 8;
  void * grown;
  if (count < *cap) {
    return list;
  }
  if (wider > SIZE_MAX / size || !(grown = a->realloc_fn(a->ctx, list, wider * size))) {
    return NULL;
  }
  *cap = wider;
  return grown;
}

bool glay__gen_lists_add(GLAY_Context * c, GLAY_Node node, bool text) {
  if (text) {
    node = c->tree->parent(c->tree->user, node);
    if (!node) {
      return true; /* a text node out of the document: the change of the child list it was taken from says so */
    }
  }
  GLAY_Node * grown = (GLAY_Node *)room(c->a, c->listed, c->listed_count, &c->listed_cap, sizeof *c->listed);
  if (!grown) {
    return false;
  }
  c->listed = grown;
  if (!(grown = (GLAY_Node *)room(c->a, c->edited_at, c->edited_count, &c->edited_cap, sizeof *c->edited_at))) {
    return false;
  }
  c->edited_at = grown;
  c->edited_at[c->edited_count++] = node;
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
  return c->paging || c->paged_boxes || c->parented || c->refusal_count || c->typo_scroll || c->regions.on ||
      c->regions.wanted || c->ref_count || c->ref_asked || c->asked_n || c->running;
}

/* Whether the content of element `n` alone cannot be generated for what is above it or in the top layer: a ::first-line or
   ::first-letter of its own or of an ancestor takes the first text there is, which the walk of `n` alone cannot tell; and a
   box of the top layer is made where its element is walked but goes elsewhere. */
static bool held_above(const GLAY_Context * c, GLAY_Node n) {
  for (size_t i = 0; i < c->top_count; i++) {
    for (GLAY_Node t = c->tree->parent(c->tree->user, c->top[i].node); t; t = c->tree->parent(c->tree->user, t)) {
      if (t == n) {
        return true;
      }
    }
  }
  for (; n; n = c->tree->parent(c->tree->user, n)) {
    if (glay__gen_seen_get(&c->typo, n)) {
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

/* Whether `box`, a list item's, has no marker box but an outside one, which stays as it is while its content is made
   again: an inside one is in the inline content, in an anonymous box of it where there are blocks too. */
static bool marker_stays(const GLAY_Context * c, const GLAY_Box * box) {
  for (const GLAY_Box * b = box; b; b = glay__gen_next_in(b, box)) {
    if (b != box && glay_box_node(b) == glay_box_node(box) && glay__pseudo_marker(glay_box_pseudo(b)) &&
        (glay_box_parent(b) != box || glay_box_mode(b) != &c->marker_mode)) {
      return false;
    }
  }
  return true;
}

/* Whether content that counts, under `box`, counts with counters made in it or by its element alone, in an element that
   has a `counter-reset` (an ordered list), none of which is read after it: a walk that begins at the element gives it what the whole one does. */
static bool rooted(const GLAY_Context * c, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
  const GMARK_CSS_Value * reset = style ? gmark_css_computed_root(style, c->props.counter_reset) : NULL;
  return reset && !glay__is_keyword(reset, "none") && glay__box_contained(box) && !glay__box_wants_no_item(box) && !glay__box_exported(box) && !glay__box_item(box)->kind;
}

/* Whether a box of `part` in a table may be walked from: what is in a cell or a caption is a block container's, and what
   is in a row group, its rows, is between no two parts that are outside it. */
static bool walked_from(GLAY_TableBoxPart part) {
  return part == GLAY_TABLE_BOX_NONE || part == GLAY_TABLE_BOX_CELL || part == GLAY_TABLE_BOX_CAPTION ||
      part == GLAY_TABLE_BOX_ROW_GROUP || part == GLAY_TABLE_BOX_HEADER_GROUP || part == GLAY_TABLE_BOX_FOOTER_GROUP;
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
      glay__inline_level(&c->inl, b) || glay__box_replaced(b) || glay__frameset_mode(glay_box_mode(b)) || glay__box_ran_in(b) ||
      !walked_from(glay__box_table(b)->part) ||
      glay__gen_details_of(c, n, &summary) || held_above(c, n)) {
    return GLAY_OK;
  }
  if (!glay__box_untouched(b) && !glay__box_apart(b) && !rooted(c, b)) {
    return GLAY_OK; /* what it does to counters or quotes is seen outside it, or comes from there */
  }
  /* (A scroll container further up keeps the ::scroll-marker of what is in it in a box beside it.) */
  for (const GLAY_Box * a = b; a; a = glay_box_parent(a)) {
    const GMARK_CSS_Computed_Style * s = a == b || glay_box_anonymous(a) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(a);
    if (glay__box_html(a)->aligned != GLAY_HTML_ALIGN_NONE || glay__box_math(a) || (s && glay__gen_group_wanted(c, s))) {
      return GLAY_OK;
    }
  }
  if ((r = made_of(c, n, b, &made, error)) != GLAY_OK) {
    return r;
  }
  if (made.makes_box && made.mode == glay_box_mode(b) && !made.columns && !made.flex && made.part == glay__box_table(b)->part && !made.math && !made.math_table &&
      !made.math_cell && !made.replaced && !made.fieldset && !made.legend && !made.top && (!made.list_item || marker_stays(c, b)) &&
      !made.skips && !made.style_contain && made.html.align_descendants == GLAY_HTML_ALIGN_NONE && !made.html.applicable_align && !(glay__gen_scrolls_here(c, n, made.style) && glay__gen_group_wanted(c, made.style))) {
    *box = b;
  }
  gmark_css_computed_free(made.style);
  return GLAY_OK;
}

/* Whether an element of the top layer was taken out of the document and still has its box, which is in the initial
   containing block: no list holds it. */
static bool top_gone(GLAY_Context * c) {
  for (size_t i = 0; i < c->top_count; i++) {
    if (!attached(c, c->top[i].node) && glay__gen_map_get(&c->map, c->top[i].node)) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__gen_lists_plan(GLAY_Context * c, GLAY_Error * error) {
  size_t kept = 0;
  if (reaches(c) || top_gone(c)) {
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
    if (!box || c->refusal_count) {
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
    /* What it had of a ::first-line or ::first-letter the walk finds again. */
    if (b != box && glay_box_node(b)) {
      glay__gen_seen_delete(c->a, &c->typo, (GLAY_Node)glay_box_node(b));
    }
  }
  for (GLAY_Box * k = (GLAY_Box *)glay__mutable(glay_box_first_child(box)); k;
       k = (GLAY_Box *)glay__mutable(glay_box_next_sibling(k))) {
    glay__gen_free_styles(k);
  }
  glay__box_drop_children(box);
}

/* What is asked of each child of a box whose content is to be generated again: whether it is kept as it is. */
typedef struct Keeping {
  GLAY_Context * c;
  GLAY_Node parent;
  const Seen * dirty; /* the nodes an edit was reported in or on, and all above them (dirty_nodes()) */
  bool oom;
} Keeping;

/* Whether the counters can be walked past a kept box that does something to them: its content does nothing to them, or
   no counter but its own, so that its own properties walked again are all a walk would do here. */
static bool counts_alone(const GLAY_Box * b) {
  const GLAY_BoxItem * item = glay__box_item(b);
  if (glay__box_table(b)->part != GLAY_TABLE_BOX_NONE || item->kind == 2) {
    return false;
  }
  /* (A list item whose content does nothing; or another element whose content does something, with its own alone.) */
  return item->kind ? glay__box_untouched(b) : !glay__box_untouched(b) && glay__box_contained(b);
}

/* The bits of a node in the set dirty_nodes() fills. */
enum { DIRTY = 1, RESTYLED = 2 };

/* Whether element `n` is a child of `parent`, or is in it under elements that have no box of their own round it (a
   `display: contents` element, an inline box a block has broken), none of them reported restyled: an element between
   them that was may have restyled all below it. */
static bool directly_in(const Keeping * k, GLAY_Node n) {
  const GLAY_StyledTree * t = k->c->tree;
  for (n = t->parent(t->user, n); n && n != k->parent; n = t->parent(t->user, n)) {
    /* (Only an inline box's parts, or nothing: a table part or a block between them makes what is round the box.) */
    const GLAY_Box * between = glay__gen_map_get(&k->c->map, n);
    if ((glay__gen_seen_get(k->dirty, n) & RESTYLED) || (between && !glay__inline_level(&k->c->inl, between))) {
      return false;
    }
  }
  return n != NULL;
}

/* Whether box `b` stands for an element that `style` makes a part of a table and that is not one: a form control or a
   fieldset, which is a block or, in a ruby or a run-in, an atomic inline, by where it is (and no style version says which). */
static bool level_by_place(const GLAY_Context * c, const GLAY_Box * b, const GMARK_CSS_Computed_Style * style) {
  static const char * const parts[] = {"table-row-group", "table-header-group", "table-footer-group", "table-row",
      "table-column-group", "table-column", "table-cell", "table-caption"};
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.display);
  if (glay__box_table(b)->part == GLAY_TABLE_BOX_NONE) {
    for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++) {
      if (glay__gen_display_has(v, parts[i])) {
        return true;
      }
    }
  }
  return false;
}

/* A child element's own box is kept with all in it where no edit is in it and what it does to counters and quotes can be
   walked past (counts_alone()): a block box, a float or a positioned box, an atomic inline, and an inline box that no block has broken. */
static bool take_child(void * user, GLAY_Box * b) {
  Keeping * k = (Keeping *)user;
  GLAY_Context * c = k->c;
  const GLAY_Node n = (GLAY_Node)glay_box_node(b);
  const GLAY_TableBoxPart part = glay__box_table(b)->part;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  if (k->oom || glay_box_anonymous(b) || !n || glay_box_pseudo(b) != GLAY_PSEUDO_NONE || (!glay__box_quiet(b) && !counts_alone(b)) ||
      c->tree->kind(c->tree->user, n) != GLAY_NODE_ELEMENT || !directly_in(k, n) ||
      /* (Where elements stand between, only a block in the flow is kept: an inline box in an inline box is made with it.) */
      (c->tree->parent(c->tree->user, n) != k->parent && (glay__inline_level(&c->inl, b) || glay__box_out_of_flow(b))) ||
      glay__gen_map_get(&c->map, n) != b || glay__gen_seen_get(k->dirty, n) || glay__inline_part_flags(&c->inl, b) ||
      glay__box_top(b) || glay__box_legend(b) || glay__box_math(b) || glay__box_ran_in(b) || level_by_place(c, b, style) ||
      (part != GLAY_TABLE_BOX_NONE && part != GLAY_TABLE_BOX_WRAPPER && part != GLAY_TABLE_BOX_ROW) ||
      (style && glay__gen_group_wanted(c, style)) ||
      /* (Whether a run-in runs in is what follows it, which the walk asks as it meets the element.) */
      (style && glay__gen_display_has(gmark_css_computed_root(style, c->props.display), "run-in"))) {
    return false;
  }
  GLAY_Box ** grown = (GLAY_Box **)room(c->a, c->aside, c->aside_count, &c->aside_cap, sizeof *c->aside);
  if (!grown) {
    k->oom = true;
    return false;
  }
  c->aside = grown;
  c->aside[c->aside_count++] = b;
  return true;
}

/* Set the children of `box` that are kept aside, those in the anonymous block boxes of its inline content too. */
static void keep_children(Keeping * k, GLAY_Box * box) {
  glay__box_detach_children(box, take_child, k);
  for (GLAY_Box * a = (GLAY_Box *)glay__mutable(glay_box_first_child(box)); a;
       a = (GLAY_Box *)glay__mutable(glay_box_next_sibling(a))) {
    if (glay_box_mode(a) == &k->c->anon_mode) {
      glay__box_detach_children(a, take_child, k);
    }
  }
}

/* Take a kept box that cannot be kept after all out of the way, so that the walk makes its element's afresh. */
static void discard(GLAY_Context * c, GLAY_Box * box) {
  for (size_t i = 0; i < c->aside_count; i++) {
    const size_t at = (c->aside_met + i) % c->aside_count; /* (they are met in the order they were set aside) */
    if (c->aside[at] == box) {
      c->aside[at] = NULL;
      break;
    }
  }
  for (const GLAY_Box * b = box; b; b = glay__gen_next_in(b, box)) {
    glay__inline_forget(&c->inl, b);
    if (glay_box_node(b) && glay__gen_map_get(&c->map, (GLAY_Node)glay_box_node(b)) == b) {
      glay__gen_map_delete(&c->map, (GLAY_Node)glay_box_node(b));
    }
    if (glay_box_node(b)) {
      glay__gen_seen_delete(c->a, &c->typo, (GLAY_Node)glay_box_node(b));
    }
  }
  glay__gen_free_styles(box);
  glay__box_discard(box);
}

/* A counter in scope where kept box `top` now is: nothing in it is apart from what is outside any more. */
static void counted_beside(const GLAY_Counters * counters, GLAY_Box * top) {
  GLAY_CounterStand stand;
  glay__counters_stand(counters, &stand);
  if (!stand.none_in_scope) {
    for (GLAY_Box * b = top; b; b = (GLAY_Box *)glay__mutable(glay__gen_next_in(b, top))) {
      glay__box_set_reach(b, glay__box_quiet(b), glay__box_untouched(b), false);
    }
  }
}

/* Whether list item box `box`, whose number is another now, can be kept with its marker written again, one that
   counts_alone() allows, so its content does nothing to counters and its marker has no content of the sheet's: the only
   marker it has of its own, if any, is an outside one, returned in `*marker`. */
static bool renumbers(const GLAY_Context * c, const GLAY_Box * box, GLAY_Box ** marker) {
  const GLAY_Node n = (GLAY_Node)glay_box_node(box);
  *marker = NULL;
  if (glay__gen_seen_get(&c->typo, n)) {
    return false;
  }
  for (const GLAY_Box * b = box; b; b = glay__gen_next_in(b, box)) {
    if (b != box && glay_box_node(b) == n && glay__pseudo_marker(glay_box_pseudo(b))) {
      if (glay_box_parent(b) != box || glay_box_mode(b) != &c->marker_mode) { /* (an element has one of its own) */
        return false;
      }
      *marker = (GLAY_Box *)glay__mutable(b);
    }
  }
  return true;
}

GLAY_Result glay__gen_kept_counts(GLAY_Context * c, GLAY_Box * box, bool * stays, GLAY_Error * error) {
  const GLAY_BoxItem * item = glay__box_item(box);
  int64_t number = 0;
  bool had;
  *stays = true;
  if (c->runin_count) {
    *stays = false; /* a run-in sequence waits, which it may be for this box or hold it: the walk says, so it is made */
    discard(c, box);
    return GLAY_OK;
  }
  if (glay__box_quiet(box)) {
    counted_beside(c->counters, box);
    return GLAY_OK;
  }
  had = glay__counters_item(c->counters, &number);
  GLAY_Box * marker = NULL;
  const bool renumber = item->kind && (had != item->before_had || number != item->before);
  if (!counts_alone(box) || (glay__box_wants_no_item(box) && had) || (renumber && !renumbers(c, box, &marker))) {
    *stays = false; /* (a list item with its number in its content, say) */
    discard(c, box);
    return GLAY_OK;
  }
  GLAY_CounterStand stand;
  const int64_t before = number;
  const bool was_had = had;
  glay__counters_stand(c->counters, &stand);
  GLAY_Result r = glay__counters_element(c->counters, &c->props, (const GMARK_CSS_Computed_Style *)glay__box_base_style(box),
      item->kind != 0, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (renumber) {
    GLAY_BoxItem now = *item;
    now.before_had = was_had;
    now.before = before;
    had = glay__counters_item(c->counters, &number);
    now.after_had = had;
    now.after = number;
    if (marker && (r = glay__gen_marker_again(c, box, marker, error)) != GLAY_OK) {
      return r;
    }
    glay__box_set_item(box, &now);
  }
  else if (item->kind) {
    had = glay__counters_item(c->counters, &number);
    c->kept_lost = c->kept_lost || had != item->after_had || number != item->after;
  }
  counted_beside(c->counters, box);
  glay__counters_own(c->counters, stand.births, box, !glay__box_untouched(box));
  glay__counters_close(c->counters);
  return GLAY_OK;
}

static bool take_marker(void * user, GLAY_Box * b) {
  GLAY_Box ** marker = (GLAY_Box **)user;
  if (*marker || !glay__pseudo_marker(glay_box_pseudo(b))) {
    return false;
  }
  *marker = b;
  return true;
}

/* The nodes an edit was reported in or on, with all above them. */
static bool dirty_nodes(GLAY_Context * c, Seen * dirty) {
  for (size_t i = 0; i < c->edited_count + c->restyled_were; i++) {
    for (GLAY_Node n = i < c->edited_count ? c->edited_at[i] : c->restyled[i - c->edited_count];
         n && !(glay__gen_seen_get(dirty, n) & DIRTY); n = c->tree->parent(c->tree->user, n)) {
      if (!glay__gen_seen_add(c->a, dirty, n, DIRTY)) {
        return false;
      }
    }
  }
  for (size_t i = 0; i < c->restyled_were; i++) {
    if (!glay__gen_seen_add(c->a, dirty, c->restyled[i], RESTYLED)) {
      return false;
    }
  }
  return true;
}

/* Whether element `n` or one above it was reported restyled: what is below it may have any new style. */
static bool restyled_at(const GLAY_Context * c, GLAY_Node n) {
  for (; n; n = c->tree->parent(c->tree->user, n)) {
    for (size_t i = 0; i < c->restyled_were; i++) {
      if (c->restyled[i] == n) {
        return true;
      }
    }
  }
  return false;
}

/* Put the kept boxes still aside back under `box`, in no order, so that what takes the tree away finds them. */
static void aside_return(GLAY_Context * c, GLAY_Box * box) {
  for (size_t i = 0; i < c->aside_count; i++) {
    if (c->aside[i] && !glay_box_parent(c->aside[i])) {
      glay__box_attach(box, c->aside[i]);
    }
  }
  c->aside_count = c->aside_met = 0;
}

/* Generate again the content of each element listed. */
static GLAY_Result lists_build(GLAY_Context * c, const Seen * dirty, GLAY_Error * error) {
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
    Keeping keeping = {c, n, dirty, false};
    c->aside_count = c->aside_met = 0;
    if (!restyled_at(c, n)) {
      keep_children(&keeping, box);
    }
    if (keeping.oom) {
      aside_return(c, box);
      gmark_css_computed_free(made.style);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping boxes", NULL);
    }
    const bool apart = glay__box_apart(box), quiet = glay__box_quiet(box), was_rooted = rooted(c, box);
    const bool contained = glay__box_contained(box), wants = glay__box_wants_no_item(box);
    const GLAY_BoxItem item = *glay__box_item(box); /* (the walk here does not count the element as a list item) */
    c->kept_lost = false;
    /* A list item's marker is what it was: the content does nothing to the counters it was made from. */
    GLAY_Box * marker = NULL;
    if (made.list_item) {
      glay__box_detach_children(box, take_marker, &marker);
    }
    drop_content(c, box);
    glay__box_set_mode(box, made.mode);
    if (marker) {
      glay__box_attach(box, marker);
    }
    /* The content is walked with counters of its own: the record of the whole generation stays as it is. */
    GLAY_Counters * const record = c->counters;
    uint64_t was = 0, now = 0;
    const bool read = glay__counters_styles_read(record, &was);
    if (!c->list_counters && (r = glay__counters_create(c->a, &c->list_counters, error)) != GLAY_OK) {
      aside_return(c, box);
      gmark_css_computed_free(made.style);
      return r;
    }
    /* (A cross-reference met here is one the boxes now hold: reaches() then has everything made.) */
    glay__counters_refs(c->list_counters, glay__page_ref, c);
    made.list_item = false; /* (its counter and its marker are not made a second time) */
    c->counters = c->list_counters;
    glay__counters_reset(c->counters, c->tree, &c->langs);
    if (!apart) {
      glay__counters_outside(c->counters);
    }
    GLAY_CounterStand before, after;
    glay__counters_stand(c->counters, &before);
    const size_t twins = c->twin_count;
    r = glay__gen_walk(c, n, box, &made, &flow, error);
    if (r == GLAY_OK) {
      r = glay__counters_finish(c->counters, glay__gen_counter_images, c, error);
    }
    glay__counters_stand(c->counters, &after);
    /* What the whole generation could not say of itself: a style definition that only this content reads, or a value that
       only a second walk gives. */
    const bool unsaid = r == GLAY_OK &&
        ((glay__counters_styles_read(c->counters, &now) && (!read || now != was)) || glay__counters_again(c->counters) ||
            glay__counters_lost(c->counters) || c->kept_lost);
    c->counters = record;
    /* (One not met has no place: everything is made again, which takes it away.) */
    const bool lost = r == GLAY_OK && c->aside_met != c->aside_count;
    aside_return(c, box);
    if (r == GLAY_OK) {
      r = glay__gen_check_boxes(c, box, true, error);
    }
    /* The line twins of the blocks made here, once their originals are checked, as the whole generation makes them. */
    for (size_t k = twins; k < c->twin_count && r == GLAY_OK; k++) {
      c->within = glay__gen_within_of(c, c->twin_blocks[k]);
      r = glay__gen_line_twins(c, c->twin_blocks[k], error);
      c->within = NULL;
    }
    c->twin_count = twins;
    gmark_css_computed_free(made.style);
    if (r == GLAY_ERR_OOM || r == GLAY_ERR_LIMIT) {
      return r;
    }
    /* What the new content does to counters is what the whole walk would give only where it does nothing, or where
       nothing from outside was in scope. */
    const bool alone = r == GLAY_OK && glay__box_contained(box), absent = r == GLAY_OK && glay__box_wants_no_item(box);
    if (r != GLAY_OK || unsaid || lost || reaches(c) ||
        (!glay__box_untouched(box) && !(apart && glay__box_apart(box)) && !(was_rooted && alone && !absent))) {
      /* What a generation of everything finds is what the caller is told. */
      if (error) {
        memset(error, 0, sizeof *error);
      }
      c->rebuild = true;
      return GLAY_OK;
    }
    /* A box outside keeps its results: each is taken again only where its space admits it, as after a restyle in place. */
    /* (The element's own counter properties were not walked again as the whole walk walks them.) */
    const bool silent = before.touches == after.touches;
    glay__box_set_reach(box, quiet && silent, glay__box_untouched(box), apart && glay__box_apart(box));
    glay__box_set_contained(box, contained && alone, wants || absent);
    glay__box_set_item(box, &item);
    /* Content that counts where none did: nothing above it may be kept as it is, since its numbers are what comes
       before it. */
    for (GLAY_Box * a = (GLAY_Box *)glay__mutable(glay_box_parent(box)); !silent && a;
         a = (GLAY_Box *)glay__mutable(glay_box_parent(a))) {
      glay__box_set_reach(a, false, false, glay__box_apart(a));
    }
    for (GLAY_Box * a = (GLAY_Box *)glay__mutable(glay_box_parent(box)); (contained && !alone) || (absent && !wants);) {
      if (!a) {
        break;
      }
      glay__box_set_contained(a, glay__box_contained(a) && alone, glay__box_wants_no_item(a) || absent);
      a = (GLAY_Box *)glay__mutable(glay_box_parent(a));
    }
    glay__box_cache_drop_up(box);
    glay__box_renew_up(box);
    c->points_stale = true;
    c->list_builds++;
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_lists_build(GLAY_Context * c, GLAY_Error * error) {
  Seen dirty = {0};
  if (!dirty_nodes(c, &dirty)) {
    glay__gen_seen_clear(c->a, &dirty);
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory generating an element's content again", NULL);
  }
  const GLAY_Result r = lists_build(c, &dirty, error);
  glay__gen_seen_clear(c->a, &dirty);
  return r;
}
