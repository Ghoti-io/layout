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
 * Cross-references (CSS Generated Content 3, "Cross references": target-counter(), target-counters(), target-text(); design.md section 18).
 * A reference shows what the document is where its link leads, which may be behind it in the walk that makes the boxes, and on a page that is
 * not laid out yet. So the context keeps an answer for each target and what is asked of it: the walk uses the one there is, once it is over the
 * answers are found again, and if one that is in the boxes is another, the boxes are made again. What only the pages know, which the target is
 * on, is found while they are laid out, and used when they are laid out again (glay_context_pages_settled()).
 */

#include "../core/box_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "gen_internal.h"
#include "page_internal.h"

#include <string.h>

/* What is asked of a target. */
typedef enum RefKind {
  REF_COUNTER, /* the counters of a name */
  REF_CONTENT, /* its text */
  REF_LETTER,  /* its first letter */
  REF_BEFORE,  /* the text of its ::before */
  REF_AFTER,   /* and of its ::after */
} RefKind;

typedef struct Answer {
  struct Answer * next;
  RefKind kind;
  int64_t * values; /* REF_COUNTER: from the outermost in, */
  size_t count;     /* so many; else the bytes of `text` */
  char * text;
  bool boxes;       /* the document's boxes have it; */
  bool pages;       /* a margin box had it, of the pages last laid out */
  size_t length;
  char name[];      /* the counter's, `length` bytes */
} Answer;

/* An element that a reference leads to. */
struct GLAY_PageRef {
  GLAY_Node node;
  GLAY_PagePlace place; /* where the element is, or is in */
  bool placed;
  bool late; /* first met in a margin box, when pages it may be on were laid out */
  Answer * answers;
};

/* ---- the targets ---- */

static size_t slot_of(const GLAY_Context * c, GLAY_Node node) {
  size_t j = (size_t)(((uintptr_t)node >> 4) * 0x9E3779B97F4A7C15u >> 20) & (c->ref_slots - 1);
  while (c->ref_at[j] && c->refs[c->ref_at[j] - 1].node != node) {
    j = (j + 1) & (c->ref_slots - 1);
  }
  return j;
}

static GLAY_PageRef * find(const GLAY_Context * c, GLAY_Node node) {
  const size_t at = c->ref_count ? c->ref_at[slot_of(c, node)] : 0;
  return at ? &c->refs[at - 1] : NULL;
}

static GLAY_Result oom(GLAY_Error * error) {
  return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping cross-references", NULL);
}

static GLAY_Result add(GLAY_Context * c, GLAY_Node node, GLAY_PageRef ** out, GLAY_Error * error) {
  if (c->ref_count == c->ref_cap) {
    const size_t cap = c->ref_cap ? 2 * c->ref_cap : 16;
    GLAY_PageRef * grown = (GLAY_PageRef *)c->a->realloc_fn(c->a->ctx, c->refs, cap * sizeof *grown);
    size_t * at;
    if (!grown) {
      return oom(error);
    }
    c->refs = grown;
    if (!(at = (size_t *)c->a->calloc_fn(c->a->ctx, 2 * cap, sizeof *at))) {
      return oom(error);
    }
    c->a->free_fn(c->a->ctx, c->ref_at);
    c->ref_at = at;
    c->ref_cap = cap;
    c->ref_slots = 2 * cap;
    for (size_t i = 0; i < c->ref_count; i++) {
      c->ref_at[slot_of(c, c->refs[i].node)] = i + 1;
    }
  }
  c->ref_at[slot_of(c, node)] = c->ref_count + 1;
  *out = &c->refs[c->ref_count++];
  memset(*out, 0, sizeof **out);
  (*out)->node = node;
  return GLAY_OK;
}

void glay__page_refs_free(GLAY_Context * c) {
  for (size_t i = 0; i < c->ref_count; i++) {
    for (Answer * a = c->refs[i].answers, * next; a; a = next) {
      next = a->next;
      c->a->free_fn(c->a->ctx, a->values);
      c->a->free_fn(c->a->ctx, a->text);
      c->a->free_fn(c->a->ctx, a);
    }
  }
  c->a->free_fn(c->a->ctx, c->refs);
  c->a->free_fn(c->a->ctx, c->ref_at);
  c->refs = NULL;
  c->ref_at = NULL;
  c->ref_count = c->ref_cap = c->ref_slots = 0;
  c->refs_off = c->refs_told = false;
}

void glay__page_refs_begin(GLAY_Context * c) {
  for (size_t i = 0; i < c->ref_count; i++) {
    c->refs[i].placed = false;
    for (Answer * a = c->refs[i].answers; a; a = a->next) {
      a->boxes = false;
    }
  }
}

void glay__page_refs_meet(GLAY_Context * c, GLAY_Node n, uint64_t at, const GLAY_Box * around, bool inside) {
  GLAY_PageRef * ref = find(c, n);
  if (ref) {
    ref->placed = true;
    memset(&ref->place, 0, sizeof ref->place);
    ref->place.at = at;
    ref->place.around = around;
    ref->place.inside = inside;
  }
}

size_t glay__page_refs_places(GLAY_Context * c, size_t i, GLAY_PagePlace ** out) {
  if (i < c->ref_count) {
    *out = c->refs[i].placed ? &c->refs[i].place : NULL;
  }
  return c->ref_count;
}

/* ---- the answers ---- */

/* Take over `values` or `text` as what `a` is; whether it was another. */
static bool take(GLAY_Context * c, Answer * a, int64_t * values, char * text, size_t count) {
  const size_t bytes = values ? count * sizeof *values : count;
  const bool same = a->count == count && (!count || memcmp(a->values ? (const void *)a->values : (const void *)a->text, values ? (const void *)values : (const void *)text, bytes) == 0);
  if (same) {
    c->a->free_fn(c->a->ctx, values);
    c->a->free_fn(c->a->ctx, text);
    return false;
  }
  c->a->free_fn(c->a->ctx, a->values);
  c->a->free_fn(c->a->ctx, a->text);
  a->values = values;
  a->text = text;
  a->count = count;
  return true;
}

/* The box that `n`, or what it is in where it has none of its own, is in, and which of them that is. */
static const GLAY_Box * box_of(const GLAY_Context * c, GLAY_Node n) {
  const GLAY_Box * box = NULL;
  for (; n && !(box = glay__gen_map_get(&c->map, n)); n = c->tree->parent(c->tree->user, n)) {
  }
  return box;
}

/* Where the target is, unless the walk said it (an element with no box). */
static void place(const GLAY_Context * c, GLAY_PageRef * ref) {
  const GLAY_Box * box = ref->placed ? NULL : box_of(c, ref->node), * in = box ? glay_box_parent(box) : NULL;
  if (!box) {
    return;
  }
  while (in && (glay_box_mode(in) == &c->inl.inline_mode || !glay_box_node(in))) {
    in = glay_box_parent(in);
  }
  memset(&ref->place, 0, sizeof ref->place);
  ref->placed = true;
  ref->place.box = box;
  ref->place.around = in;
  ref->place.at = glay__box_point(box, false) + 1; /* (after the element's own counter properties) */
}

typedef struct Collect {
  GLAY_Context * c;
  int64_t * values;
  size_t count, cap;
} Collect;

static GLAY_Result collect(void * user, const char * name, size_t length, int64_t value, GLAY_Error * error) {
  Collect * to = (Collect *)user;
  (void)name, (void)length;
  if (to->count == to->cap) {
    const size_t cap = to->cap ? 2 * to->cap : 4;
    int64_t * grown = (int64_t *)to->c->a->realloc_fn(to->c->a->ctx, to->values, cap * sizeof *grown);
    if (!grown) {
      return oom(error);
    }
    to->values = grown;
    to->cap = cap;
  }
  to->values[to->count++] = value;
  return GLAY_OK;
}

/* The counters of the answer's name at its target: the document's, and where it has none of the name, the page's that the target is on.
   `*known` false: that page is not laid out yet. */
static GLAY_Result count(GLAY_Context * c, const GLAY_PageRef * ref, const Answer * a, Collect * to, bool * known, GLAY_Error * error) {
  const uint32_t page = c->paging ? ref->place.page : 0;
  GLAY_Result r;
  *known = true;
  if (!ref->placed || (r = glay__counters_at(c->counters, ref->place.at, a->name, a->length, false, collect, to, error)) != GLAY_OK || to->count || !c->paging) {
    return ref->placed ? r : GLAY_OK;
  }
  if (!page || page > c->page_box_count) {
    *known = false;
    return GLAY_OK;
  }
  if (a->length == 5 && memcmp(a->name, "pages", 5) == 0) {
    return collect(to, a->name, a->length, c->page_total, error);
  }
  for (size_t i = 0; i < c->page_records[page - 1].after.count; i++) {
    const GLAY_PageCounter * one = &c->page_records[page - 1].after.items[i];
    if (one->length == a->length && (!a->length || memcmp(one->name, a->name, a->length) == 0)) {
      return collect(to, one->name, one->length, one->value, error);
    }
  }
  return GLAY_OK;
}

/* The text the answer is about, as `string-set` would have it. */
static GLAY_Result text(GLAY_Context * c, GLAY_Node node, RefKind kind, char ** out, size_t * length, GLAY_Error * error) {
  static const char * const kWhat[] = {NULL, "text", "first-letter", "before", "after"};
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version;
  GLAY_Result r = c->tree->style(c->tree->user, node, GLAY_PSEUDO_NONE, &style, &version, error);
  if (r == GLAY_OK && !style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  r = r != GLAY_OK ? r : glay__page_text(c, node, style, kWhat[kind], out, length, error);
  gmark_css_computed_free(style);
  return r;
}

/* Find the answer again; `*changed` where it is another. */
static GLAY_Result again(GLAY_Context * c, const GLAY_PageRef * ref, Answer * a, bool * changed, GLAY_Error * error) {
  char * s = NULL;
  size_t length = 0;
  GLAY_Result r;
  if (a->kind == REF_COUNTER) {
    Collect to = {c, NULL, 0, 0};
    bool known;
    if ((r = count(c, ref, a, &to, &known, error)) != GLAY_OK || !known) {
      c->a->free_fn(c->a->ctx, to.values);
      return r;
    }
    *changed = take(c, a, to.values, NULL, to.count);
    return GLAY_OK;
  }
  if ((r = text(c, ref->node, a->kind, &s, &length, error)) == GLAY_OK) {
    *changed = take(c, a, NULL, s, length);
  }
  return r;
}

GLAY_Result glay__page_refs_built(GLAY_Context * c, size_t round, bool * rebuild, GLAY_Error * error) {
  bool texts = false;
  size_t most = 2;
  *rebuild = false;
  for (size_t i = 0; i < c->ref_count; i++) {
    GLAY_PageRef * ref = &c->refs[i];
    bool read = false;
    for (const Answer * a = ref->answers; a; a = a->next) {
      read = read || a->boxes;
      most += a->kind == REF_BEFORE || a->kind == REF_AFTER;
    }
    if (!ref->placed && read && !round && !glay__gen_map_get(&c->map, ref->node)) {
      *rebuild = true; /* the walk may have passed it, and did not know that it matters where it is */
    }
    place(c, ref);
    for (Answer * a = ref->answers; a; a = a->next) {
      bool changed = false;
      GLAY_Result r = again(c, ref, a, &changed, error);
      if (r != GLAY_OK) {
        return r;
      }
      *rebuild = *rebuild || (changed && a->boxes);
      texts = texts || (changed && a->boxes && a->kind != REF_COUNTER);
    }
  }
  if (*rebuild && texts && round > most) {
    /* One round finds what one reference to a pseudo-element's text has in it: more rounds than there are find a circle. */
    *rebuild = false;
    return glay__gen_refuse(c, c->refs[0].node, GLAY_PSEUDO_NONE, "target-text() of a ::before or an ::after that has its own text in it", "7.P3b", error);
  }
  return GLAY_OK;
}

GLAY_Result glay__page_refs_paged(GLAY_Context * c, GLAY_Error * error) {
  for (size_t i = 0; i < c->ref_count; i++) {
    if (c->refs[i].late) {
      c->refs_off = true;
      c->refs_told = c->refs_told || !glay__gen_map_get(&c->map, c->refs[i].node); /* (as in glay__page_refs_built()) */
      place(c, &c->refs[i]);
    }
    for (Answer * a = c->refs[i].answers; a; a = a->next) {
      bool changed = false;
      GLAY_Result r = a->kind == REF_COUNTER ? again(c, &c->refs[i], a, &changed, error) : GLAY_OK;
      if (r != GLAY_OK) {
        return r;
      }
      c->refs_told = c->refs_told || (changed && a->boxes);
      c->refs_off = c->refs_off || (changed && (a->boxes || a->pages));
    }
  }
  return GLAY_OK;
}

void glay__page_refs_pages(GLAY_Context * c) {
  c->rebuild = c->rebuild || c->refs_told;
  c->refs_off = c->refs_told = false;
  for (size_t i = 0; i < c->ref_count; i++) {
    c->refs[i].late = false;
    for (Answer * a = c->refs[i].answers; a; a = a->next) {
      a->pages = false;
    }
  }
}

/* ---- the functions ---- */

static GLAY_Result reference(GLAY_Context * c, const GLAY_GenContent * g, const GMARK_CSS_Value * function, bool in_page, GLAY_RefValue * out, GLAY_Error * error) {
  const GMARK_CSS_Value * args[2] = {NULL, NULL};
  const bool of_text = glay__is_function(function, "target-text");
  RefKind kind = REF_COUNTER;
  size_t args_count = 0;
  GLAY_Node node = NULL;
  GLAY_PageRef * ref;
  Answer * a;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_LINK_TARGET)) {
    return g->refuse(g->user, g->node, g->pseudo, "generated content: a cross-reference, with no link_target callback in the styled tree", "-", error);
  }
  glay__content_arguments(function, args, &args_count, 2);
  if (!args_count || (!of_text && (args_count < 2 || args[1]->kind != GMARK_CSS_VAL_CUSTOM_IDENT))) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup gave a cross-reference without a link or a name", "content");
  }
  if ((r = c->tree->link_target(c->tree->user, g->node, args[0], &node, error)) != GLAY_OK || !node) {
    return r; /* (what it shows then, the specification leaves open: "must treat that as an error", "what should error handling be?") */
  }
  if (of_text) {
    kind = glay__is_keyword(args[1], "before") ? REF_BEFORE : glay__is_keyword(args[1], "after") ? REF_AFTER : glay__is_keyword(args[1], "first-letter") ? REF_LETTER : REF_CONTENT;
  }
  if (!(ref = find(c, node))) {
    if ((r = add(c, node, &ref, error)) != GLAY_OK) {
      return r;
    }
    ref->late = in_page;
  }
  for (a = ref->answers; a; a = a->next) {
    if (a->kind == kind && (of_text || (a->length == args[1]->text.length && (!a->length || memcmp(a->name, args[1]->text.data, a->length) == 0)))) {
      break;
    }
  }
  if (!a) {
    const size_t length = of_text ? 0 : args[1]->text.length;
    if (!(a = (Answer *)c->a->calloc_fn(c->a->ctx, 1, sizeof *a + length))) {
      return oom(error);
    }
    a->kind = kind;
    a->length = length;
    if (length) {
      memcpy(a->name, args[1]->text.data, length);
    }
    a->next = ref->answers;
    ref->answers = a;
  }
  a->boxes = a->boxes || !in_page;
  a->pages = a->pages || in_page;
  if (kind == REF_CONTENT || kind == REF_LETTER || (kind != REF_COUNTER && in_page)) { /* the tree has the first two whatever the walk has met */
    bool changed;
    if ((r = again(c, ref, a, &changed, error)) != GLAY_OK) {
      return r;
    }
  }
  out->found = true;
  out->values = a->values;
  out->text = a->text ? a->text : "";
  out->count = a->count;
  return GLAY_OK;
}

GLAY_Result glay__page_ref(void * user, const GLAY_GenContent * g, const GMARK_CSS_Value * function, GLAY_RefValue * out, GLAY_Error * error) {
  return reference((GLAY_Context *)user, g, function, false, out, error);
}

GLAY_Result glay__page_ref_in_page(void * user, const GLAY_GenContent * g, const GMARK_CSS_Value * function, GLAY_RefValue * out, GLAY_Error * error) {
  return reference((GLAY_Context *)user, g, function, true, out, error);
}
