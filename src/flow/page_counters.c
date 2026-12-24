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
 * The counters of page contexts and margin boxes (CSS Paged Media 3, "Page-based Counters"; design.md section 18). A page context's
 * counters go on from page to page: they are a list of names with a value each, kept with the page (GLAY_PageRecord). What a page or a
 * margin box does to a counter of the document is its own; a counter neither names is read as the document has it where the page begins.
 */

#include "../core/box_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "gen_internal.h"
#include "page_internal.h"

#include <string.h>

/* ---- lists ---- */

void glay__page_counters_free(const GLAY_Allocator * a, GLAY_PageCounters * list) {
  for (size_t i = 0; i < list->count; i++) {
    a->free_fn(a->ctx, list->items[i].name);
  }
  a->free_fn(a->ctx, list->items);
  memset(list, 0, sizeof *list);
}

static GLAY_PageCounter * find(const GLAY_PageCounters * list, const char * name, size_t length) {
  for (size_t i = list->count; i-- > 0;) {
    if (list->items[i].length == length && (!length || memcmp(list->items[i].name, name, length) == 0)) {
      return &list->items[i];
    }
  }
  return NULL;
}

/* One more counter, inside the ones there are. */
static GLAY_Result push(const GLAY_Allocator * a, GLAY_PageCounters * list, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  GLAY_PageCounter * one;
  if (list->count == list->cap) {
    const size_t cap = list->cap ? 2 * list->cap : 4;
    GLAY_PageCounter * grown = (GLAY_PageCounter *)a->realloc_fn(a->ctx, list->items, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the counters of a page", NULL);
    }
    list->items = grown;
    list->cap = cap;
  }
  one = &list->items[list->count];
  if (!(one->name = (char *)a->malloc_fn(a->ctx, length + 1))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the counters of a page", NULL);
  }
  if (length) {
    memcpy(one->name, name, length);
  }
  one->name[length] = '\0';
  one->length = length;
  one->value = value;
  list->count++;
  return GLAY_OK;
}

typedef struct Into {
  const GLAY_Allocator * a;
  GLAY_PageCounters * list;
} Into;

static GLAY_Result into(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  const Into * i = (const Into *)user;
  return push(i->a, i->list, name, length, value, error);
}

static GLAY_Result seed(GLAY_Counters * counters, const GLAY_PageCounters * list, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < list->count; i++) {
    r = glay__counters_seed(counters, list->items[i].name, list->items[i].length, list->items[i].value, error);
  }
  return r;
}

/* ---- where a page begins ---- */

typedef struct FirstOf {
  uint64_t at;
  bool any;
} FirstOf;

static void first_of(FirstOf * f, const GLAY_Box * box) {
  const uint64_t at = glay__box_point(box, false);
  f->at = !f->any || at < f->at ? at : f->at;
  f->any = true;
}

static void first_run(void * user, const GLAY_Box * box, double x, double y, double width, double height) {
  (void)x, (void)y, (void)width, (void)height;
  first_of((FirstOf *)user, box);
}

/* The first fragment of `box` in `f`, or NULL. */
static const GLAY_Fragment * fragment_of(const GLAY_Fragment * f, const GLAY_Box * box) {
  if (glay_fragment_box(f) == box) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * found = fragment_of(glay_fragment_child(f, i), box);
    if (found) {
      return found;
    }
  }
  return NULL;
}

/* The point of the walk at which the first line of `box` on the page area `on` begins: that of the first text or atomic inline on it. */
static uint64_t line_point(const GLAY_Fragment * on, const GLAY_Box * box) {
  const uint64_t least = glay__box_point(box, false) + 1;
  const GLAY_Fragment * f = on ? fragment_of(on, box) : NULL;
  for (size_t i = 0; f && i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * line = glay_fragment_child(f, i);
    FirstOf first = {0, false};
    if (glay_fragment_box(line)) {
      continue;
    }
    glay__inline_text_runs(line, first_run, &first);
    for (size_t k = 0; k < glay_fragment_child_count(line); k++) {
      const GLAY_Box * b = glay_fragment_box(glay_fragment_child(line, k));
      if (b && glay__box_out_of_flow(b) == GLAY_IN_FLOW) {
        first_of(&first, b);
      }
    }
    if (first.any) {
      return first.at > least ? first.at : least;
    }
  }
  return least;
}

/* Where a page that begins at `from` (NULL: the document `icb`) begins: a margin box reads a counter of the document "as if the page-margin
   box were an element within the document at the start of the page, inside the deepest element in the normal flow that spans the page
   break". */
static uint64_t point_of(const GLAY_InlineEnv * inl, const GLAY_Box * icb, const GLAY_BreakToken * from, const GLAY_Fragment * on) {
  if (!from) {
    const GLAY_Box * root = glay__box_root_element(icb);
    return root ? glay__box_point(root, false) + 1 : 0;
  }
  for (;;) {
    const GLAY_Box * box = glay_break_token_box(from);
    const size_t count = glay_break_token_child_count(from);
    const GLAY_BreakToken * next = NULL;
    if (glay_break_token_before(from)) {
      return glay__box_point(box, false);
    }
    if (glay__box_table(box)->part == GLAY_TABLE_BOX_GRID) {
      const GLAY_Box * row = glay__table_token_row(from);
      if (row) {
        return glay__box_point(row, false);
      }
    }
    if (glay__inline_owner(inl, box)) {
      return line_point(on, box);
    }
    for (size_t i = count; !next && i-- > 0;) {
      const GLAY_BreakToken * t = glay_break_token_child(from, i);
      next = glay__box_out_of_flow(glay_break_token_box(t)) == GLAY_IN_FLOW && !glay__box_floats(glay_break_token_box(t)) ? t : NULL;
    }
    if (!next || glay_break_token_finished(from)) {
      const uint64_t end = glay__box_point(box, true);
      return end ? end : glay__box_point(box, false) + 1;
    }
    from = next;
  }
}

/* ---- the counters of a page ---- */

typedef struct Touch {
  GLAY_Context * c;
  GLAY_PageCounters * list;
  uint64_t at;
} Touch;

/* A counter that a page context or a margin box names is its own from there: it begins with the innermost of the document's. */
static GLAY_Result touch(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  const Touch * t = (const Touch *)user;
  Into to = {t->c->a, t->list};
  const size_t had = t->list->count;
  GLAY_Result r;
  (void)value;
  if (length == 5 && memcmp(name, "pages", 5) == 0) {
    return GLAY_OK; /* nothing sets it */
  }
  if (find(t->list, name, length)) {
    return GLAY_OK;
  }
  r = glay__counters_at(t->c->counters, t->at, name, length, true, into, &to, error);
  return r != GLAY_OK || t->list->count != had ? r : push(t->c->a, t->list, name, length, 0, error);
}

/* A counter that a margin box resets "obscures any counters of the same name in both the page context and the document": counters() has
   none of them. */
static GLAY_Result hide(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  const Touch * t = (const Touch *)user;
  size_t kept = 0;
  (void)value, (void)error;
  if (length == 5 && memcmp(name, "pages", 5) == 0) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < t->list->count; i++) {
    const GLAY_PageCounter one = t->list->items[i];
    if (one.length == length && memcmp(one.name, name, length) == 0) {
      t->c->a->free_fn(t->c->a->ctx, one.name);
    }
    else {
      t->list->items[kept++] = one;
    }
  }
  t->list->count = kept;
  return GLAY_OK;
}

static GLAY_Result touched(Touch * t, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  const GLAY_FlowProps * props = &t->c->props;
  GLAY_Result r = glay__counters_named(gmark_css_computed_root(style, props->counter_reset), touch, t, error);
  r = r != GLAY_OK ? r : glay__counters_named(gmark_css_computed_root(style, props->counter_increment), touch, t, error);
  return r != GLAY_OK ? r : glay__counters_named(gmark_css_computed_root(style, props->counter_set), touch, t, error);
}

uint64_t glay__page_counters_point(const GLAY_Context * c, const GLAY_Fragment * on) {
  return point_of(&c->inl, glay_box_tree_root(c->boxes), c->paging->in->after, on);
}

GLAY_Result glay__page_counters_step(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * before, const GMARK_CSS_Computed_Style * style,
    GLAY_PageCounters * after, GLAY_PageCounters * shown, GLAY_Error * error) {
  GLAY_PageCounters first = {0};
  Touch t = {c, &first, at};
  Into to = {c->a, after};
  GLAY_Result r = GLAY_OK;
  if (!c->page_counters && (r = glay__counters_create(c->a, &c->page_counters, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_refs(c->page_counters, glay__page_ref_in_page, c);
  for (size_t i = 0; before && r == GLAY_OK && i < before->count; i++) {
    r = push(c->a, &first, before->items[i].name, before->items[i].length, before->items[i].value, error);
  }
  if (r == GLAY_OK && !find(&first, "page", 4)) {
    r = push(c->a, &first, "page", 4, 0, error);
  }
  glay__counters_begin(c->page_counters, c->tree, &c->langs);
  if (r == GLAY_OK && (r = touched(&t, style, error)) == GLAY_OK && (r = seed(c->page_counters, &first, error)) == GLAY_OK &&
      (r = glay__counters_page(c->page_counters, &c->props, style, error)) == GLAY_OK &&
      (r = glay__counters_values(c->page_counters, true, into, &to, error)) == GLAY_OK) {
    to.list = shown;
    r = glay__counters_values(c->page_counters, false, into, &to, error);
  }
  glay__page_counters_free(c->a, &first);
  return r;
}

/* ---- the counters of a margin box ---- */

/* The counters its text reads and nothing has touched are the document's, each of a name. */
static GLAY_Result reads(GLAY_Context * c, uint64_t at, const GMARK_CSS_Value * v, GLAY_PageCounters * list, GLAY_Error * error) {
  const GMARK_CSS_Value * name = v ? glay__content_counter(v) : NULL;
  GLAY_Result r = GLAY_OK;
  if (name) {
    Into to = {c->a, list};
    if (name->text.length == 5 && memcmp(name->text.data, "pages", 5) == 0) {
      c->page_total_read = true;
    }
    return find(list, name->text.data, name->text.length) ? GLAY_OK
                                                           : glay__counters_at(c->counters, at, name->text.data, name->text.length, false, into, &to, error);
  }
  for (size_t i = 0; v && v->kind == GMARK_CSS_VAL_LIST && r == GLAY_OK && i < v->child_count; i++) {
    r = reads(c, at, &v->children[i], list, error);
  }
  return r;
}

GLAY_Result glay__page_counters_margin(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * shown, const GMARK_CSS_Computed_Style * style, GLAY_PageCounters * all,
    GLAY_Error * error) {
  Touch t = {c, all, at};
  GLAY_Result r = push(c->a, all, "pages", 5, c->page_total, error);
  for (size_t i = 0; r == GLAY_OK && i < shown->count; i++) {
    r = push(c->a, all, shown->items[i].name, shown->items[i].length, shown->items[i].value, error);
  }
  glay__counters_begin(c->page_counters, c->tree, &c->langs);
  if (r == GLAY_OK && (r = touched(&t, style, error)) == GLAY_OK &&
      (r = reads(c, at, gmark_css_computed_root(style, c->props.content), all, error)) == GLAY_OK &&
      (r = glay__counters_named(gmark_css_computed_root(style, c->props.counter_reset), hide, &t, error)) == GLAY_OK) {
    r = seed(c->page_counters, all, error);
  }
  return r;
}

/* ---- the counters of what a margin box takes from the document ---- */

static GLAY_Result string_reads(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * page, const GMARK_CSS_Value * v, GLAY_PageCounters * list, GLAY_Error * error) {
  const GMARK_CSS_Value * name = glay__content_counter(v);
  const size_t had = list->count;
  const GLAY_PageCounter * of_page;
  GLAY_Result r = reads(c, at, v, list, error);
  if (r != GLAY_OK || !name || list->count != had || find(list, name->text.data, name->text.length) ||
      !(of_page = find(page, name->text.data, name->text.length))) {
    return r;
  }
  return push(c->a, list, of_page->name, of_page->length, of_page->value, error);
}

GLAY_Result glay__page_counters_string(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * page, const GMARK_CSS_Value * list, size_t count,
    GLAY_PageCounters * all, GLAY_Error * error) {
  GLAY_Result r = push(c->a, all, "pages", 5, c->page_total, error);
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    r = string_reads(c, at, page, &list[i], all, error);
  }
  glay__counters_begin(c->name_counters, c->tree, &c->langs);
  return r != GLAY_OK ? r : seed(c->name_counters, all, error);
}

GLAY_Result glay__page_counters_running(GLAY_Context * c, uint64_t at, const GLAY_PageCounters * shown, const char * but, GLAY_PageCounters * all, GLAY_Error * error) {
  Into to = {c->a, all};
  GLAY_Result r = glay__counters_at(c->counters, at, NULL, 0, false, into, &to, error);
  c->page_total_read = c->page_total_read || !but; /* (what is in it may ask) */
  r = r != GLAY_OK ? r : push(c->a, all, "pages", 5, c->page_total, error);
  for (size_t i = 0; r == GLAY_OK && i < shown->count; i++) {
    if (!but || strcmp(shown->items[i].name, but) != 0) {
      r = push(c->a, all, shown->items[i].name, shown->items[i].length, shown->items[i].value, error);
    }
  }
  glay__counters_begin(c->page_counters, c->tree, &c->langs);
  return r != GLAY_OK ? r : seed(c->page_counters, all, error);
}
