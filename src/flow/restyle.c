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
 * A change the caller reports (glay_context_changed()): a restyled element whose boxes are unchanged keeps them, and any
 * other has the box tree generated again (design.md §12).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/markup/css/css_style.h>

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "page_internal.h"
#include "inline_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

bool glay__gen_values_equal(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b) {
  if (!a || !b) {
    return a == b;
  }
  if (a->kind != b->kind || a->number != b->number || a->unit != b->unit || a->child_count != b->child_count ||
      a->text.length != b->text.length || (a->text.length && memcmp(a->text.data, b->text.data, a->text.length) != 0)) {
    return false;
  }
  for (size_t i = 0; i < a->child_count; i++) {
    if (!glay__gen_values_equal(&a->children[i], &b->children[i])) {
      return false;
    }
  }
  return true;
}

static bool flows_equal(const GMARK_CSS_Flow * a, const GMARK_CSS_Flow * b) {
  return a->writing_mode == b->writing_mode && a->direction == b->direction && a->text_orientation == b->text_orientation;
}

GLAY_Result glay__gen_restyle(GLAY_Context * c, GLAY_Node n, bool * rebuild, GLAY_Error * error) {
  GLAY_Box * box = glay__gen_map_get(&c->map, n);
  GLAY_Box * parent;
  const GMARK_CSS_Computed_Style * old;
  const GMARK_CSS_Computed_Style * parent_style;
  const GMARK_CSS_Value * a, * b;
  GMARK_CSS_Flow fo, fn, pflow;
  Made made;
  Place place;
  size_t kept = 0;
  GLAY_Result r;
  if (!box) {
    *rebuild = true; /* an element with no box may now generate one */
    return GLAY_OK;
  }
  if (glay__gen_top_index(c, n)) {
    *rebuild = true; /* its `overlay` decides where its box is, and it has a ::backdrop */
    return GLAY_OK;
  }
  /* ::first-line and ::first-letter: one the element had, or has now, changes boxes it does not own (a first letter's
     box, the kept ::first-line). A details' slot's two need no asking: a slot that can have them is a box among the
     details' children, which rebuilds below as every pseudo-element box there does. */
  if (glay__gen_seen_get(&c->typo, n)) {
    *rebuild = true;
    return GLAY_OK;
  }
  for (int i = 0; i < 2; i++) {
    static const GLAY_Pseudo typo[2] = {GLAY_PSEUDO_FIRST_LINE, GLAY_PSEUDO_FIRST_LETTER};
    GMARK_CSS_Computed_Style * ps = NULL;
    uint64_t pv = 0;
    bool any;
    if ((r = glay__gen_style(c, n, typo[i], &ps, &pv, error)) != GLAY_OK) {
      return r;
    }
    any = glay__gen_sets_anything(ps);
    gmark_css_computed_free(ps);
    if (any) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (glay__box_table(box)->part != GLAY_TABLE_BOX_NONE) {
    *rebuild = true; /* a table's element has two boxes, and those around a part are made of what is beside it */
    return GLAY_OK;
  }
  parent = glay_box_parent(box);
  /* Inline content is generated again whole: an inline box, a box in an anonymous block, and a block container with
     inline content (a text run, an inline box or an anonymous block among its children), because what an inline box's
     style decides (its splits, its edges, its text's white space) reaches boxes that are not its own. */
  if (glay_box_mode(box) == &c->inl.inline_mode || glay__inline_atomic(&c->inl, box) ||
      glay_box_mode(box) == &c->inl.break_mode || (glay_box_anonymous(parent) && glay_box_parent(parent)) || glay__box_replaced(box) ||
      glay__frameset_mode(glay_box_mode(box))) {
    /* A replaced element too: its style decides what its content is (`content`, `appearance`). And a frameset or a frame. */
    *rebuild = true;
    return GLAY_OK;
  }
  /* With the promise, an element above a changed one may be all that is reported. What is below a box kept in place is not
     read again, and an element with no box has no version to compare: so an element with one below it is not kept. */
  if (c->restyles_reported) {
    for (GLAY_Node k = c->tree->first_child(c->tree->user, n); k; k = c->tree->next_sibling(c->tree->user, k)) {
      if (c->tree->kind(c->tree->user, k) == GLAY_NODE_ELEMENT) {
        *rebuild = true;
        return GLAY_OK;
      }
    }
  }
  /* (A multi-column container has an anonymous box in it too. A child that a run-in sequence went into holds boxes
     this element's styles decide: its ::before, when that is a run-in.) */
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    if (glay_box_anonymous(k) || glay__inline_level(&c->inl, k) || glay__box_ran_in(k)) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (glay__box_flex_container(parent) || glay__box_flex_container(box)) {
    /* A flex container's items and their text are generated again whole. (A fieldset's rendered legend needs no rule of
       its own: what makes a legend one or not, its box, its position and its float, rebuilds below for any box.) */
    *rebuild = true;
    return GLAY_OK;
  }
  parent_style = glay_box_anonymous(parent) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(parent);
  /* The element's refusals are found again: one it had, or one found now, rebuilds, so that the build records each
     where it belongs (an inline formatting context's container is checked only when its inline content is met). */
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].node != n) {
      c->refusals[kept++] = c->refusals[i];
    }
  }
  if (kept != c->refusal_count) {
    c->refusal_count = kept;
    *rebuild = true;
    return GLAY_OK;
  }
  if (parent_style && !glay_box_parent(glay_box_parent(parent))) {
    /* A child of the root: if it is the body, its writing mode or direction may be the principal one, which every box
       is checked against, so a change of it rebuilds. */
    GMARK_CSS_Flow now;
    if ((r = glay__gen_principal(c, glay_box_node(parent), parent_style, &now, error)) != GLAY_OK) {
      return r;
    }
    if (!flows_equal(&now, &c->icb_flow)) {
      *rebuild = true;
      return GLAY_OK;
    }
  }
  if (parent_style) {
    pflow = glay__gen_box_flow(c, parent);
  }
  place.container = parent_style;
  place.parent = NULL;
  place.block = SIZE_MAX;
  place.shifted = NULL;
  place.ruby = false;
  place.annotation = false;
  place.legacy = false;
  place.item = false;
  place.inlinifies = false;
  place.math = glay__gen_math_of(parent); /* (what makes operators and spaces of its formula, its display and position, rebuilds) */
  if ((r = glay__gen_element(c, n, GLAY_PSEUDO_NONE, parent_style ? &pflow : NULL, parent_style == NULL,
           parent_style == NULL ? (c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE)
                                : (n == c->body ? GLAY_FILL_BODY : GLAY_FILL_NONE),
           &place, &made, error)) != GLAY_OK) {
    return r;
  }
  if (!made.makes_box || made.columns || made.mode != glay_box_mode(box) || c->refusal_count != kept || made.replaced ||
      made.html.align_descendants != GLAY_HTML_ALIGN_NONE || made.html.applicable_align ||
      made.html.vertical_marquee != glay__box_html(box)->vertical_marquee || made.oof != glay__box_out_of_flow(box)) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* Counters: a change of what the element does to them, or of whether it is a list item (which increments list-item
     and has a ::marker), changes generated text anywhere after it, so it rebuilds. */
  {
    const GMARK_CSS_Computed_Style * was = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
    const GMARK_CSS_Property_Id ids[3] = {c->props.counter_reset, c->props.counter_increment, c->props.counter_set};
    GLAY_DisplayRead d;
    bool same = true;
    if ((r = glay__read_display(&c->props, was, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    for (size_t i = 0; i < 3 && same; i++) {
      same = glay__gen_values_equal(gmark_css_computed_root(was, ids[i]), gmark_css_computed_root(made.style, ids[i]));
    }
    if (!same || d.list_item != made.list_item) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* Overflow: whether the box is a scroll container decides its mode (it establishes an independent formatting
     context); the root's and the body's values decide which element the viewport takes its overflow from, and what it
     takes (CSS Overflow 3, 3.3), which box generation reads (build()). */
  {
    const GMARK_CSS_Computed_Style * was = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
    const GMARK_CSS_Property_Id ids[4] = {c->props.overflow_x, c->props.overflow_y, c->props.scrollbar_width,
        c->props.scrollbar_gutter};
    const GMARK_CSS_Property_Id contain[4] = {c->props.contain, c->props.content_visibility, c->props.container_type,
        c->props.scroll_marker_group};
    bool same = glay__gen_scrolls_here(c, n, was) == glay__gen_scrolls_here(c, n, made.style);
    if (!parent_style || !glay_box_parent(glay_box_parent(parent))) {
      for (size_t i = 0; i < 4 && same; i++) {
        same = glay__gen_values_equal(gmark_css_computed_root(was, ids[i]), gmark_css_computed_root(made.style, ids[i]));
      }
    }
    /* Containment (CSS Containment 2, and `container-type`'s, CSS Conditional 5): the box's mode (independent or not),
       whether its contents are generated, the counters' scopes, and on the html element or the body what propagates. */
    for (size_t i = 0; i < 4 && same; i++) {
      same = glay__gen_values_equal(gmark_css_computed_root(was, contain[i]), gmark_css_computed_root(made.style, contain[i]));
    }
    /* Perspective needs no check: what it decides is refused in inline content (atomic_element()), and a block
       container with inline content was rebuilt above. */
    if (!same) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* Its ::marker, ::before and ::after, found again: a pseudo-element box that is there, or would be now, rebuilds,
     because the style change that reached the element may be one of theirs. A details' ::details-content and default
     summary are among those there (styled from it and its `open` attribute); a slot that makes no box shows its
     contents open or closed alike (`content-visibility` does not apply to `display: contents` or `none`). */
  {
    const GLAY_Box * first = glay_box_first_child(box);
    bool had = c->running_pseudos != 0; /* (one with no box may be this element's) */
    for (const GLAY_Box * k = first; k; k = glay_box_next_sibling(k)) {
      had = had || glay_box_pseudo(k) != GLAY_PSEUDO_NONE;
    }
    if (!had && made.list_item) {
      GMARK_CSS_Computed_Style * ms = NULL;
      uint64_t mv = 0;
      if ((r = glay__gen_style(c, n, GLAY_PSEUDO_MARKER, &ms, &mv, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      had = ms && glay__marker_generates(&c->props, ms, made.style);
      gmark_css_computed_free(ms);
    }
    /* (And a details' slot's, which may be `display: contents` or make no box.) */
    GLAY_Node summary = NULL;
    const GLAY_Pseudo asked[4] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE,
        GLAY_PSEUDO_DETAILS_CONTENT_AFTER};
    for (int i = 0; i < (glay__gen_details_of(c, n, &summary) ? 4 : 2) && !had; i++) {
      Made pm;
      GMARK_CSS_Flow own = parent_style ? gmark_css_computed_flow(made.style) : c->icb_flow;
      Place own_place = {made.style, NULL, SIZE_MAX, NULL, false, false, false, false, GEN_MATH_NONE, false};
      if ((r = glay__gen_element(c, n, asked[i], &own, false, GLAY_FILL_NONE, &own_place, &pm, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      gmark_css_computed_free(pm.style);
      had = pm.makes_box || pm.contents || pm.running || pm.floated || c->refusal_count != kept;
    }
    /* One that is to be a region has a box without content (gen_region.c), which the walk above does not make until the flows are looked for. */
    static const GLAY_Pseudo regional[3] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_BACKDROP};
    for (int i = 0; i < 3 && !had; i++) {
      GMARK_CSS_Computed_Style * ps = NULL;
      uint64_t pv = 0;
      if ((r = glay__gen_style(c, n, regional[i], &ps, &pv, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      had = ps && glay__gen_region_named(&c->props, ps);
      gmark_css_computed_free(ps);
    }
    /* Its ::scroll-marker, and a scroll container's ::scroll-marker-group and ::scroll-button()s, which are boxes of
       other boxes (CSS Overflow 5). */
    for (int i = -1; i < 5 && !had; i++) {
      Made pm;
      Place own_place = {made.style, NULL, SIZE_MAX, NULL, false, false, false, false, GEN_MATH_NONE, false};
      GMARK_CSS_Flow own = gmark_css_computed_flow(made.style);
      if (i >= 0 && !glay__gen_scrolls_here(c, n, made.style)) {
        break;
      }
      if ((r = glay__gen_element(c, n, i < 0 ? GLAY_PSEUDO_SCROLL_MARKER : glay__gen_scroll_boxes[i], &own, false, GLAY_FILL_NONE, &own_place,
               &pm, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
      gmark_css_computed_free(pm.style);
      had = pm.makes_box || c->refusal_count != kept;
    }
    if (had) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* What box generation read for this element's children: the flow (their writing-mode and, under the root,
     their direction are checked against it, and the root's is the initial containing block's) and
     white-space-collapse (their white space). */
  old = (const GMARK_CSS_Computed_Style *)glay__box_base_style(box);
  fo = gmark_css_computed_flow(old);
  fn = gmark_css_computed_flow(made.style);
  a = gmark_css_computed_root(old, c->props.white_space_collapse);
  b = gmark_css_computed_root(made.style, c->props.white_space_collapse);
  if (!flows_equal(&fo, &fn) || !a || !b || a->text.length != b->text.length ||
      memcmp(a->text.data, b->text.data, a->text.length) != 0) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* What reaches past its own box: its decorations, which propagate to its inline content, and its text-box-trim, which
     trims a descendant's line. And its `display`, whose change can leave a box of the same mode with other boxes under
     it: `block ruby`, and the root's `ruby`, put an anonymous ruby container around the content. And what named flow it or
     its content is in, or it shows, and its named strings. And whether it makes a line grid, which a letter in it was measured in
     (glay__line_grid_spacing()). */
  {
    const GMARK_CSS_Property_Id reach[8] = {c->inl.p.text_decoration_line, c->inl.p.text_box_trim, c->props.display,
        c->props.flow_into, c->props.flow_from, c->props.region_fragment, c->props.line_grid, c->props.string_set};
    for (size_t i = 0; i < 8; i++) {
      if (!glay__gen_values_equal(gmark_css_computed_root(old, reach[i]), gmark_css_computed_root(made.style, reach[i]))) {
        gmark_css_computed_free(made.style);
        *rebuild = true;
        return GLAY_OK;
      }
    }
    /* Whether an element may be a region. (Which named flow a name is of is its containment's, compared above.) */
    if (c->regions.on && !glay__gen_values_equal(gmark_css_computed_root(old, c->props.content), gmark_css_computed_root(made.style, c->props.content))) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* The effective zoom is the product of the zooms above, which no inherited property shows, and every used length of
     the descendants is multiplied by it (CSS Viewport 1). */
  if (glay__used_zoom(old) != glay__used_zoom(made.style)) {
    gmark_css_computed_free(made.style);
    *rebuild = true;
    return GLAY_OK;
  }
  /* What its descendants inherit and their boxes keep: a font, a line height, text alignment, a quote list. */
  for (size_t i = 0; i < c->inherited_count; i++) {
    if (!glay__gen_values_equal(gmark_css_computed_root(old, c->inherited[i]), gmark_css_computed_root(made.style, c->inherited[i]))) {
      gmark_css_computed_free(made.style);
      *rebuild = true;
      return GLAY_OK;
    }
  }
  /* What is in a box with position options was allowed options of its own by how many this one had
     (GLAY_Limits::max_position_layouts), and by whether it is one that tries them. */
  if (gmark_css_computed_position_option_count(old) || gmark_css_computed_position_option_count(made.style)) {
    glay__box_cache_drop_down(box);
  }
  /* The lines of what it decorates keep the style that does (GLAY_TextDecoration), which is not its own after this. */
  if (glay__inline_decorates(&c->inl, old)) {
    glay__box_cache_drop_down(box);
  }
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(old));
  glay__box_set_style(box, made.style, made.version);
  if (glay__gen_style_block_dependent(c, made.style)) {
    glay__box_mark_block_dependent(box);
  }
  glay__box_cache_drop_up(box);
  glay__box_renew_up(box);
  return GLAY_OK;
}

GLAY_Result glay_context_changed(GLAY_Context * c, const GLAY_Change * changes, size_t count, GLAY_Error * error) {
  size_t styled = 0;
  GLAY_Result r;
  if (!c || (count && !changes)) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "Reporting changes needs a context and the changes", c ? "changes" : "context");
  }
  for (size_t i = 0; i < count; i++) {
    if ((r = glay_change_check(c->tree, &changes[i], error)) != GLAY_OK) {
      return r;
    }
    if (changes[i].reasons == GLAY_CHANGE_STYLE) {
      styled++;
    }
  }
  c->cq_told = true;
  if (styled > SIZE_MAX - c->restyled_count) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Too many restyled elements to keep", NULL);
  }
  if (c->restyled_count + styled > c->restyled_cap) {
    size_t cap = c->restyled_cap ? c->restyled_cap : 16;
    GLAY_Node * grown;
    while (cap < c->restyled_count + styled) {
      cap *= 2;
    }
    grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->restyled, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the restyled elements", NULL);
    }
    c->restyled = grown;
    c->restyled_cap = cap;
  }
  for (size_t i = 0; i < count; i++) {
    uint32_t why = changes[i].reasons;
    if (why != GLAY_CHANGE_ENVIRONMENT) {
      c->pages_changed = true;
    }
    if (why != GLAY_CHANGE_ENVIRONMENT && c->boxes) {
      c->edited = true;
      glay__box_tree_set_outdated(c->boxes, true);
    }
    if (why != GLAY_CHANGE_ENVIRONMENT) {
      glay__page_snaps_clear(c);
    }
    if (why == GLAY_CHANGE_STYLE) {
      glay__page_uses_restyled(c);
    }
    else if (why != GLAY_CHANGE_ENVIRONMENT) {
      glay__page_uses_free(c); /* (an element may be gone) */
    }
    if (why != GLAY_CHANGE_ENVIRONMENT && c->ref_count) {
      c->rebuild = true; /* what a link leads to, and its text, have no version to compare */
      if (why != GLAY_CHANGE_STYLE) {
        glay__page_refs_free(c); /* (an element may be gone) */
      }
    }
    if (why == GLAY_CHANGE_STYLE) {
      c->restyled[c->restyled_count++] = changes[i].node;
    }
    else if (why != GLAY_CHANGE_ENVIRONMENT &&
             !(c->restyles_reported && c->boxes && !(why & ~(uint32_t)(GLAY_CHANGE_TEXT | GLAY_CHANGE_CHILDREN)) &&
                 glay__gen_lists_add(c, changes[i].node, why == GLAY_CHANGE_TEXT))) {
      /* Text (white space or not), a child list, replaced content or a size given from outside: the boxes
         are generated again. An environment change drops nothing (the cache compares it). */
      c->rebuild = true;
    }
  }
  return GLAY_OK;
}
