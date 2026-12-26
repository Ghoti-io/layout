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
 * Named strings and running elements (CSS Generated Content for Paged Media 3, 1; CSS Generated Content 3; design.md section 18). The walk
 * of the document notes what `string-set` gives a name to and what `position: running()` takes out of the flow, in document order; each page,
 * once it is laid out, says which of them are on it; and a margin box asks what a name is there: string(), element(). The text of a named
 * string is made when it is asked for.
 */

#include "../core/box_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "page_internal.h"

#include <stdlib.h>
#include <string.h>

struct GLAY_PageText {
  GLAY_PageText * next;
  char text[];
};

/* ---- what the walk of the document notes ---- */

void glay__page_names_free(GLAY_Context * c) {
  for (size_t i = 0; i < c->page_name_count; i++) {
    gmark_css_computed_free(c->page_names[i].style);
    c->a->free_fn(c->a->ctx, c->page_names[i].letter);
  }
  c->a->free_fn(c->a->ctx, c->page_names);
  c->page_names = NULL;
  c->page_name_count = c->page_name_cap = c->page_name_moved = c->running_pseudos = 0;
  c->running = false;
  for (size_t i = 0; i < c->said_count; i++) {
    gmark_css_computed_free(c->said[i]->style);
    gmark_css_computed_free(c->said[i]->originating);
    c->a->free_fn(c->a->ctx, c->said[i]->text);
    c->a->free_fn(c->a->ctx, c->said[i]);
  }
  c->a->free_fn(c->a->ctx, c->said);
  c->said = NULL;
  c->said_count = c->said_cap = 0;
}

GLAY_Result glay__page_say(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Computed_Style * of, GLAY_PseudoText ** out,
    GLAY_Error * error) {
  GLAY_PseudoText * one;
  if (c->said_count == c->said_cap) {
    const size_t cap = c->said_cap ? 2 * c->said_cap : 16;
    GLAY_PseudoText ** grown = (GLAY_PseudoText **)c->a->realloc_fn(c->a->ctx, c->said, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the text of a pseudo-element", NULL);
    }
    c->said = grown;
    c->said_cap = cap;
  }
  if (!(one = (GLAY_PseudoText *)c->a->calloc_fn(c->a->ctx, 1, sizeof *one))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the text of a pseudo-element", NULL);
  }
  one->node = n;
  one->pseudo = pseudo;
  one->style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  one->originating = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(of));
  c->said[c->said_count++] = one;
  c->said_sorted = false;
  *out = one;
  return GLAY_OK;
}

static int by_element(const void * a, const void * b) {
  const GLAY_PseudoText * x = *(GLAY_PseudoText * const *)a, * y = *(GLAY_PseudoText * const *)b;
  const uintptr_t m = (uintptr_t)x->node, n = (uintptr_t)y->node;
  return m != n ? (m > n) - (m < n) : ((int)x->pseudo > (int)y->pseudo) - ((int)x->pseudo < (int)y->pseudo);
}

/* What glay__page_say() has kept of a pseudo-element; NULL: nothing. */
static const GLAY_PseudoText * said_of(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo) {
  GLAY_PseudoText key, * const at = &key;
  GLAY_PseudoText ** found;
  if (!c->said_count) {
    return NULL;
  }
  if (!c->said_sorted) {
    qsort(c->said, c->said_count, sizeof *c->said, by_element);
    c->said_sorted = true;
  }
  memset(&key, 0, sizeof key);
  key.node = n;
  key.pseudo = pseudo;
  found = (GLAY_PseudoText **)bsearch(&at, c->said, c->said_count, sizeof *c->said, by_element);
  return found ? *found : NULL;
}

static bool wants_column(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, c->props.float_reference), "column");
}

static GLAY_Result note(GLAY_Context * c, const GLAY_PageName * one, GLAY_Error * error) {
  if (!one->value && c->page_name_moved++ >= c->limits.max_moved_boxes) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "More boxes are taken out of the flow of pages than the limit allows", "max_moved_boxes");
  }
  if (c->page_name_count == c->page_name_cap) {
    const size_t cap = c->page_name_cap ? 2 * c->page_name_cap : 16;
    GLAY_PageName * grown = (GLAY_PageName *)c->a->realloc_fn(c->a->ctx, c->page_names, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping named strings", NULL);
    }
    c->page_names = grown;
    c->page_name_cap = cap;
  }
  c->running_pseudos += one->pseudo != GLAY_PSEUDO_NONE;
  c->page_names[c->page_name_count] = *one;
  c->page_names[c->page_name_count++].style = gmark_css_computed_retain(one->style);
  return GLAY_OK;
}

/* The pairs of a computed `string-set`. */
static GLAY_Result note_pairs(GLAY_Context * c, GLAY_PageName * one, const GMARK_CSS_Value * v, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (v->kind != GMARK_CSS_VAL_LIST || !v->child_count) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup gave a string-set that is no list of a name and what it is", "string-set");
  }
  if (v->children[0].kind == GMARK_CSS_VAL_CUSTOM_IDENT) {
    if (v->child_count < 2) {
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup gave a string-set a name alone", "string-set");
    }
    one->name = &v->children[0];
    one->value = &v->children[1];
    one->value_count = v->child_count - 1;
    if (one->value_count == 1 && one->value->kind == GMARK_CSS_VAL_LIST) {
      one->value_count = one->value->child_count;
      one->value = one->value->children;
    }
    return note(c, one, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < v->child_count; i++) {
    r = note_pairs(c, one, &v->children[i], error);
  }
  return r;
}

/* The named strings of an element of the style `style`, whose own counter properties have been done at `at`. */
static GLAY_Result note_strings(GLAY_Context * c, GLAY_Node n, GMARK_CSS_Computed_Style * style, uint64_t at, const GLAY_Box * around, bool inside, GLAY_Error * error) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.string_set);
  GLAY_PageName one;
  if (!c->paging || !v || glay__is_keyword(v, "none")) {
    return GLAY_OK;
  }
  memset(&one, 0, sizeof one);
  one.node = n;
  one.style = style;
  one.place.at = at;
  one.place.around = around;
  one.place.inside = inside;
  return note_pairs(c, &one, v, error);
}

const GMARK_CSS_Value * glay__page_running(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, c->inl.p.position));
  if (!glay__is_function(v, "running")) {
    return NULL;
  }
  for (v = v->child_count ? &v->children[0] : NULL; v && v->kind == GMARK_CSS_VAL_LIST; v = v->child_count ? &v->children[0] : NULL) {
  }
  return v && v->kind == GMARK_CSS_VAL_CUSTOM_IDENT ? v : NULL;
}

bool glay__page_runs(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_NONE || pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER || pseudo == GLAY_PSEUDO_FOOTNOTE_CALL;
}

static GLAY_Result nothing(void * user, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step, GLAY_Error * error) {
  (void)user, (void)node, (void)pseudo, (void)feature, (void)step, (void)error;
  return GLAY_OK;
}

static GLAY_Result no_text(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error) {
  (void)user, (void)function, (void)text, (void)length, (void)error;
  return GLAY_OK;
}

typedef struct PseudoOf {
  GLAY_Context * c;
  const GLAY_PseudoText * said;
} PseudoOf;

/* Whether a marker's image is one: with an invalid one it has its string (CSS Lists 3, 3.2). */
static GLAY_Result marker_image(void * user, const GMARK_CSS_Value * image, bool marker, bool * made, GLAY_Error * error) {
  const PseudoOf * in = (const PseudoOf *)user;
  GLAY_Replaced m;
  (void)marker;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  return in->c->tree->image(in->c->tree->user, in->said->node, in->said->pseudo, image, made, &m, error);
}

/* What a pseudo-element of an element that is in no box does to the counters and the quote depth. `met`: for the first time, in the block container
   `around`, so its text is kept, and it is noted where it is a running element of its own. */
static GLAY_Result pseudo_counts(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * of, bool met, size_t outer, const GLAY_Box * around,
    GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_DisplayRead d;
  uint64_t version;
  GLAY_Result r = glay__gen_style(c, n, pseudo, &style, &version, error);
  const GMARK_CSS_Value * content = r == GLAY_OK && style ? gmark_css_computed_root(style, c->props.content) : NULL;
  if (content && (pseudo == GLAY_PSEUDO_MARKER ? glay__marker_generates(&c->props, style, of) : !glay__is_keyword(content, "none") && !glay__is_keyword(content, "normal")) &&
      (r = glay__read_display(&c->props, style, &d, error)) == GLAY_OK && d.kind != GLAY_DISPLAY_NONE) {
    GLAY_GenContent g;
    PseudoOf in;
    GLAY_PageUse use;
    bool any;
    memset(&g, 0, sizeof g);
    g.node = n;
    g.pseudo = pseudo;
    g.style = style;
    g.originating = of;
    g.applies = d.kind != GLAY_DISPLAY_CONTENTS && !glay__pseudo_marker(pseudo);
    g.list_item = d.list_item;
    g.replaced = glay__content_replacement(&c->props, style) != NULL;
    g.refuse = nothing;
    g.named = met ? glay__page_use : no_text;
    g.named_user = &use;
    memset(&use, 0, sizeof use);
    use.c = c;
    use.node = n;
    use.pseudo = pseudo;
    use.place.at = glay__counters_now(c->counters) + 1;
    use.place.around = around;
    if (met && c->paging && g.applies && glay__page_runs(pseudo) && glay__page_running(c, style)) {
      GLAY_PageName one;
      memset(&one, 0, sizeof one);
      one.node = n;
      one.pseudo = pseudo;
      one.style = style;
      one.name = glay__page_running(c, style);
      one.place.at = glay__counters_now(c->counters) + 1;
      one.place.around = around;
      r = note(c, &one, error);
    }
    /* A ::before or ::after that floats in a page float or a footnote, which `outer` is one more than, is noted as an element in one is. */
    if (r == GLAY_OK && met && outer && c->paging && g.applies && (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER) && glay__page_floats_itself(c, n, pseudo, style)) {
      GLAY_PageName one;
      memset(&one, 0, sizeof one);
      one.node = n;
      one.pseudo = pseudo;
      one.style = style;
      one.floated = true;
      one.column = wants_column(c, one.style);
      one.snapped = glay__page_snapped(c, n, one.pseudo);
      one.outer = outer;
      one.place.at = glay__counters_now(c->counters) + 1;
      one.place.around = around;
      r = note(c, &one, error);
    }
    if (r == GLAY_OK && met && !g.replaced && pseudo != GLAY_PSEUDO_FOOTNOTE_CALL && pseudo != GLAY_PSEUDO_FOOTNOTE_MARKER && (r = glay__page_say(c, n, pseudo, style, of, &g.said, error)) == GLAY_OK && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_IMAGE)) {
      in.c = c;
      in.said = g.said;
      g.image = marker_image;
      g.user = &in;
    }
    r = r != GLAY_OK ? r : glay__counters_pseudo(c->counters, &c->props, &g, &any, error);
  }
  gmark_css_computed_free(style);
  return r;
}

GLAY_Result glay__page_pseudo_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * of, GLAY_Error * error) {
  return pseudo_counts(c, n, pseudo, of, true, 0, c->frames[c->frames[depth - 1].block].box, error);
}

/* One element of a subtree that makes no box in the document. */
typedef struct Unseen {
  GLAY_Node node;
  GMARK_CSS_Computed_Style * style;
  bool counts; /* it is in a running element or a footnote, whose counters and quotes are the document's all the same */
  bool opened, contained;
  bool items;  /* its children are items, which do not float */
} Unseen;

typedef struct UnseenWalk {
  Unseen * items;
  size_t count, cap;
  size_t contained; /* how many of them, and of what they are in, have style containment */
  bool unnoted;     /* it is walked for its counters alone: it was noted before */
  bool note;        /* it is a footnote, */
  size_t name;      /* noted as this one, */
  size_t depth;     /* whose call goes where the children of the walk's last frame of so many do */
  bool floats;      /* it is a page float, noted as `name` */
} UnseenWalk;

/* Whether `float` of `style` makes a footnote of an element that nothing around it keeps from floating. */
static bool floats_down(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GLAY_Position at = glay__position(&c->props, style);
  return at != GLAY_POSITION_ABSOLUTE && at != GLAY_POSITION_FIXED && glay__is_keyword(gmark_css_computed_root(style, c->inl.p.float_), "footnote") &&
         glay__page_note_able(c, style);
}

/* One more than the name of the footnote or page float that is walked; 0: neither is. */
static size_t outer_of(const UnseenWalk * w) {
  return w->note || w->floats ? w->name + 1 : 0;
}

static GLAY_Result unseen_enter(GLAY_Context * c, UnseenWalk * w, GLAY_Node n, bool counts, const GLAY_Box * around, GLAY_Error * error) {
  const bool top = !w->count;
  const bool item = !top && w->items[w->count - 1].items;
  bool footnote = top && w->note;
  GLAY_DisplayRead d;
  GLAY_Containment k;
  Unseen * one;
  uint64_t version, at;
  GLAY_Result r;
  if ((uint64_t)w->count + 2 > c->limits.max_depth) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (w->count == w->cap) {
    const size_t cap = w->cap ? 2 * w->cap : 16;
    Unseen * grown = (Unseen *)c->a->realloc_fn(c->a->ctx, w->items, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking what makes no box", NULL);
    }
    w->items = grown;
    w->cap = cap;
  }
  one = &w->items[w->count++];
  memset(one, 0, sizeof *one);
  one->node = n;
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &one->style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!one->style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if ((r = glay__read_display(&c->props, one->style, &d, error)) != GLAY_OK) {
    return r;
  }
  one->counts = counts && d.kind != GLAY_DISPLAY_NONE;
  one->items = d.kind == GLAY_DISPLAY_CONTENTS ? item : d.flex || d.grid || d.math;
  const bool held = (w->note || w->floats) && !top && one->counts && !item && d.kind != GLAY_DISPLAY_CONTENTS && !glay__page_running(c, one->style);
  const bool floated = held && c->paging && !w->unnoted && glay__page_floats_itself(c, n, GLAY_PSEUDO_NONE, one->style);
  footnote = footnote || (held && floats_down(c, one->style));
  if (c->paging && one->counts && !top && !w->unnoted && d.kind != GLAY_DISPLAY_CONTENTS && (footnote || floated || glay__page_running(c, one->style))) {
    GLAY_PageName in;
    memset(&in, 0, sizeof in);
    in.node = n;
    in.style = one->style;
    in.name = footnote || floated ? NULL : glay__page_running(c, one->style);
    in.footnote = footnote;
    in.floated = floated;
    in.column = floated && wants_column(c, one->style);
    in.snapped = glay__page_snapped(c, n, GLAY_PSEUDO_NONE);
    in.outer = footnote || floated ? w->name + 1 : 0;
    in.place.at = glay__counters_now(c->counters) + 1;
    in.place.around = around;
    if ((r = note(c, &in, error)) != GLAY_OK) {
      return r;
    }
  }
  if (one->counts && d.kind != GLAY_DISPLAY_CONTENTS) {
    glay__containment_read(&c->props, one->style, &k);
    one->contained = k.style;
    if (footnote) {
      glay__counters_footnote(c->counters, glay__page_note_start(c, n));
    }
    if ((k.style && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) ||
        (r = glay__counters_element(c->counters, &c->props, one->style, d.list_item, error)) != GLAY_OK) {
      return r;
    }
    one->opened = true;
    at = glay__counters_now(c->counters);
  }
  else {
    at = glay__counters_tick(c->counters);
  }
  if (!w->unnoted) {
    glay__page_refs_meet(c, n, at, around, false);
    if (!w->contained && (r = note_strings(c, n, one->style, at, around, false, error)) != GLAY_OK) {
      return r;
    }
  }
  w->contained += one->contained;
  if (footnote && top) {
    /* "a ::footnote-call pseudo-element is inserted in its place" */
    if ((r = glay__gen_generated_for(c, w->depth, n, one->style, GLAY_PSEUDO_FOOTNOTE_CALL, false, error)) != GLAY_OK) {
      return r;
    }
    if (!w->unnoted) {
      c->page_names[w->name].place.box = c->made_box;
    }
  }
  else if (footnote && (r = pseudo_counts(c, n, GLAY_PSEUDO_FOOTNOTE_CALL, one->style, !w->unnoted, 0, around, error)) != GLAY_OK) {
    return r;
  }
  if (footnote && (r = pseudo_counts(c, n, GLAY_PSEUDO_FOOTNOTE_MARKER, one->style, false, 0, around, error)) != GLAY_OK) {
    return r;
  }
  if (one->opened && d.list_item && (r = pseudo_counts(c, n, GLAY_PSEUDO_MARKER, one->style, !w->unnoted, 0, around, error)) != GLAY_OK) {
    return r;
  }
  return one->counts ? pseudo_counts(c, n, GLAY_PSEUDO_BEFORE, one->style, !w->unnoted, outer_of(w), around, error) : GLAY_OK;
}

static GLAY_Result unseen_leave(GLAY_Context * c, UnseenWalk * w, const GLAY_Box * around, GLAY_Error * error) {
  Unseen * one = &w->items[w->count - 1];
  GLAY_Result r = one->counts ? pseudo_counts(c, one->node, GLAY_PSEUDO_AFTER, one->style, !w->unnoted, outer_of(w), around, error) : GLAY_OK;
  if (one->opened) {
    glay__counters_close(c->counters);
  }
  w->contained -= one->contained;
  gmark_css_computed_free(one->style);
  w->count--;
  return r;
}

/* The subtree of `n`, which makes no box in the document: `counts` for a running element's, and not for what `display: none` leaves out. `contained`:
   it is in an element with style containment. `as`: what else there is to say of it, NULL for nothing. */
static GLAY_Result unseen(GLAY_Context * c, GLAY_Node n, bool counts, bool contained, const UnseenWalk * as, const GLAY_Box * around, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  UnseenWalk w = as ? *as : (UnseenWalk){0};
  w.contained = contained;
  GLAY_Node next = t->first_child(t->user, n);
  GLAY_Result r = unseen_enter(c, &w, n, counts, around, error);
  while (r == GLAY_OK && w.count) {
    if (next && t->kind(t->user, next) == GLAY_NODE_ELEMENT) {
      if (c->paging && !w.unnoted && c->regions.on && glay__gen_region_find(&c->regions, next, GLAY_PSEUDO_NONE) &&
          (r = glay__gen_refuse(c, next, GLAY_PSEUDO_NONE, "flow-into or flow-from in a running element, or in one with no box, of a document in pages", "7.Z2b", error)) != GLAY_OK) {
        break;
      }
      r = unseen_enter(c, &w, next, w.items[w.count - 1].counts, around, error);
      next = t->first_child(t->user, next);
    }
    else if (next) {
      next = t->next_sibling(t->user, next);
    }
    else {
      const GLAY_Node left = w.items[w.count - 1].node;
      r = unseen_leave(c, &w, around, error);
      next = w.count ? t->next_sibling(t->user, left) : NULL;
    }
  }
  while (w.count) {
    gmark_css_computed_free(w.items[--w.count].style);
  }
  c->a->free_fn(c->a->ctx, w.items);
  return r;
}

GLAY_Result glay__page_names_meet(GLAY_Context * c, const Frame * in, size_t depth, GLAY_Node n, const Made * made, GLAY_Error * error) {
  const GLAY_Box * around = depth ? in[in[depth - 1].block].box : glay_box_tree_root(c->boxes);
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_DisplayRead d;
  uint64_t version, at;
  bool contained = false;
  GLAY_Result r = GLAY_OK;
  if (!c->paging && !c->ref_count) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < depth && !contained; i++) {
    contained = in[i].style_contain;
  }
  if (made->makes_box || made->contents) {
    const bool boxed = made->makes_box && !made->br && !made->wbr;
    at = boxed ? glay__counters_now(c->counters) + 1 : glay__counters_tick(c->counters);
    if (!boxed) {
      glay__page_refs_meet(c, n, at, around, made->contents);
    }
    /* "the 'string-set' property must have no effects on descendants of that element" (CSS Generated Content 3) */
    return contained ? GLAY_OK : note_strings(c, n, made->style, at, around, made->contents, error);
  }
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &style, &version, error)) != GLAY_OK || !style) {
    return r;
  }
  if (made->running) {
    GLAY_PageName one;
    memset(&one, 0, sizeof one);
    one.node = n;
    one.style = style;
    one.name = glay__page_running(c, style);
    one.place.at = glay__counters_now(c->counters) + 1;
    one.place.around = around;
    if ((r = note(c, &one, error)) == GLAY_OK) {
      r = unseen(c, n, true, contained, NULL, around, error);
    }
  }
  else if ((r = glay__read_display(&c->props, style, &d, error)) == GLAY_OK) {
    if (d.kind == GLAY_DISPLAY_NONE) {
      r = unseen(c, n, false, contained, NULL, around, error);
    }
    else {
      at = glay__counters_tick(c->counters);
      glay__page_refs_meet(c, n, at, around, false);
      r = contained ? GLAY_OK : note_strings(c, n, style, at, around, false, error);
    }
  }
  gmark_css_computed_free(style);
  return r;
}

GLAY_Result glay__page_float_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Error * error) {
  const Frame * in = c->frames;
  const GLAY_Box * around = in[in[depth - 1].block].box;
  bool contained = false;
  GLAY_PageName one;
  uint64_t version;
  GLAY_Result r;
  for (size_t i = 0; i < depth && !contained; i++) {
    contained = in[i].style_contain;
  }
  memset(&one, 0, sizeof one);
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &one.style, &version, error)) != GLAY_OK) {
    return r;
  }
  one.node = n;
  one.floated = true;
  one.column = wants_column(c, one.style);
  one.snapped = glay__page_snapped(c, n, one.pseudo);
  /* Where "an empty inline element" would be (CSS Page Floats 3, "float anchor"): placed as a running element is. */
  one.place.at = glay__counters_now(c->counters) + 1;
  one.place.around = around;
  UnseenWalk as = {0};
  as.floats = true;
  as.name = c->page_name_count;
  as.depth = depth;
  as.unnoted = c->running_node != NULL; /* (in a float or a footnote: it was noted before) */
  if (!as.unnoted) {
    r = note(c, &one, error);
  }
  gmark_css_computed_free(one.style);
  return r != GLAY_OK ? r : unseen(c, n, true, contained, &as, around, error);
}

GLAY_Result glay__page_pseudo_float_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * of, GLAY_Error * error) {
  const GLAY_Box * around = c->frames[c->frames[depth - 1].block].box;
  GLAY_PageName one;
  uint64_t version;
  GLAY_Result r;
  memset(&one, 0, sizeof one);
  if ((r = glay__gen_style(c, n, pseudo, &one.style, &version, error)) != GLAY_OK) {
    return r;
  }
  one.node = n;
  one.pseudo = pseudo;
  one.floated = true;
  one.column = wants_column(c, one.style);
  one.snapped = glay__page_snapped(c, n, one.pseudo);
  one.place.at = glay__counters_now(c->counters) + 1;
  one.place.around = around;
  r = note(c, &one, error);
  gmark_css_computed_free(one.style);
  return r != GLAY_OK ? r : pseudo_counts(c, n, pseudo, of, true, 0, around, error);
}

GLAY_Result glay__page_letter_float_meet(GLAY_Context * c, const GLAY_Box * around, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style,
    uint64_t version, const char * text, size_t length, GLAY_Error * error) {
  GLAY_PageName one;
  GLAY_Result r;
  memset(&one, 0, sizeof one);
  if (!(one.letter = (char *)c->a->malloc_fn(c->a->ctx, length ? length : 1))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
  }
  memcpy(one.letter, text, length);
  one.letter_length = length;
  one.letter_version = version;
  one.node = n;
  one.pseudo = pseudo;
  one.style = style;
  one.floated = true;
  one.column = wants_column(c, one.style);
  one.snapped = glay__page_snapped(c, n, one.pseudo);
  one.place.at = glay__counters_now(c->counters) + 1;
  one.place.around = around;
  if ((r = note(c, &one, error)) != GLAY_OK) {
    c->a->free_fn(c->a->ctx, one.letter);
  }
  return r;
}

GLAY_Result glay__page_note_meet(GLAY_Context * c, size_t depth, GLAY_Node n, GLAY_Error * error) {
  const Frame * in = c->frames;
  const GLAY_Box * around = in[in[depth - 1].block].box;
  UnseenWalk as = {0};
  bool contained = false;
  GLAY_Result r = GLAY_OK;
  as.unnoted = c->running_node != NULL;
  as.note = true;
  as.name = c->page_name_count;
  as.depth = depth;
  for (size_t i = 0; i < depth && !contained; i++) {
    contained = in[i].style_contain;
  }
  if (!as.unnoted) {
    GLAY_PageName one;
    uint64_t version;
    memset(&one, 0, sizeof one);
    if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &one.style, &version, error)) != GLAY_OK) {
      return r;
    }
    one.node = n;
    one.footnote = true;
    one.place.at = glay__counters_now(c->counters) + 1;
    one.place.around = around;
    r = note(c, &one, error);
    gmark_css_computed_free(one.style);
  }
  return r != GLAY_OK ? r : unseen(c, n, true, contained, &as, around, error);
}

/* ---- which page each is on ---- */

typedef struct Seen1 {
  const GLAY_Box * box;
  bool ended; /* nothing of it is on a later page */
} Seen1;

/* What a page shows: every box with something on it, and what they are in. */
typedef struct Shown {
  GLAY_Context * c;
  Seen1 * slots;
  size_t count, cap;
  const GLAY_Box ** order; /* the boxes with a fragment or text of their own, as they are met, but for those whose place is not in the flow */
  size_t order_count, order_cap;
  const GLAY_Box * first;  /* the first of these that holds no other */
  uint64_t most;           /* no point of any of them is above it */
  bool aside;              /* in what is out of the flow */
  bool oom;
} Shown;

static size_t slot_of(const Shown * s, const GLAY_Box * box) {
  const uintptr_t key = (uintptr_t)box;
  size_t j = (size_t)((key >> 4) * 0x9E3779B97F4A7C15u >> 20) & (s->cap - 1);
  while (s->slots[j].box && s->slots[j].box != box) {
    j = (j + 1) & (s->cap - 1);
  }
  return j;
}

static const Seen1 * shown_box(const Shown * s, const GLAY_Box * box) {
  const Seen1 * at = s->cap ? &s->slots[slot_of(s, box)] : NULL;
  return at && at->box ? at : NULL;
}

/* Put `box` in; whether it was there. */
static bool shown_put(Shown * s, const GLAY_Box * box, bool ended) {
  size_t j;
  if ((s->count + 1) * 2 > s->cap) {
    Shown was = *s;
    s->cap = was.cap ? 2 * was.cap : 64;
    if (!(s->slots = (Seen1 *)s->c->a->calloc_fn(s->c->a->ctx, s->cap, sizeof *s->slots))) {
      s->slots = was.slots;
      s->cap = was.cap;
      s->oom = true;
      return true;
    }
    for (size_t i = 0; i < was.cap; i++) {
      if (was.slots[i].box) {
        s->slots[slot_of(s, was.slots[i].box)] = was.slots[i];
      }
    }
    s->c->a->free_fn(s->c->a->ctx, was.slots);
  }
  j = slot_of(s, box);
  s->slots[j].ended = s->slots[j].ended || ended;
  if (s->slots[j].box) {
    return true;
  }
  s->slots[j].box = box;
  s->count++;
  return false;
}

static void shown_own(Shown * s, const GLAY_Box * box, bool ended, bool leaf) {
  const uint64_t at = glay__box_point(box, false), end = ended ? glay__box_point(box, true) : 0;
  s->most = at > s->most ? at : s->most;
  s->most = end > s->most ? end : s->most;
  shown_put(s, box, ended);
  for (const GLAY_Box * b = glay_box_parent(box); b && !shown_put(s, b, false); b = glay_box_parent(b)) {
  }
  if (s->aside || s->oom) {
    return;
  }
  if (leaf && !s->first && !glay__pseudo_marker(glay_box_pseudo(box))) {
    s->first = box;
  }
  if (s->order_count == s->order_cap) {
    const size_t cap = s->order_cap ? 2 * s->order_cap : 64;
    const GLAY_Box ** grown = (const GLAY_Box **)s->c->a->realloc_fn(s->c->a->ctx, (void *)s->order, cap * sizeof *grown);
    if (!grown) {
      s->oom = true;
      return;
    }
    s->order = grown;
    s->order_cap = cap;
  }
  s->order[s->order_count++] = box;
}

static void shown_run(void * user, const GLAY_Box * box, double x, double y, double width, double height) {
  (void)x, (void)y, (void)width, (void)height;
  shown_own((Shown *)user, box, true, true);
}

static void shown_in(Shown * s, const GLAY_Fragment * f, bool goes_on) {
  if (glay_fragment_box(f) && glay__pseudo_page_notes(glay_box_pseudo(glay_fragment_box(f)))) {
    return; /* the footnote area of a column, whose boxes are not the document's */
  }
  const GLAY_Box * box = glay_fragment_box(f);
  const size_t count = glay_fragment_child_count(f);
  const bool was = s->aside, on = glay_fragment_break_token(f) != NULL;
  if (box) {
    s->aside = s->aside || (glay__box_out_of_flow(box) != GLAY_IN_FLOW && !glay__box_floats(box)) ||
               (goes_on && glay__box_table(box)->part == GLAY_TABLE_BOX_FOOTER_GROUP); /* repeated, before what it is after */
    shown_own(s, box, !on, !count);
  }
  else {
    glay__inline_text_runs(f, shown_run, s);
  }
  for (size_t i = 0; i < count && !s->oom; i++) {
    shown_in(s, glay_fragment_child(f, i), box ? on : goes_on);
  }
  s->aside = was;
}

static bool box_in(const GLAY_Box * box, const GLAY_Box * in) {
  for (box = glay_box_parent(box); box && box != in; box = glay_box_parent(box)) {
  }
  return box != NULL;
}

/* Where a search among the children of a block container stopped: the elements with no box come in tree order. */
typedef struct Cursor {
  const GLAY_Box * around, * child;
} Cursor;

/* Find `place->after`. */
static void seek(const GLAY_Context * c, Cursor * from, GLAY_PagePlace * place) {
  const GLAY_Box * k;
  place->sought = true;
  if (place->box || place->inside || !place->around || glay__inline_owner(&c->inl, place->around)) {
    return;
  }
  k = from->around == place->around && from->child && glay__box_point(from->child, false) < place->at ? from->child : glay_box_first_child(place->around);
  for (; k && glay__box_point(k, false) < place->at; k = glay_box_next_sibling(k)) {
    if (glay__box_out_of_flow(k) == GLAY_IN_FLOW) {
      place->after = k;
    }
  }
  from->around = place->around;
  from->child = place->after;
}

/* Whether an element that shows nothing on any page is on this one: "Assigned at the point when the content box of the element is first
   created (or would have been created if the element's display value is none)". In a line that is where what comes after it is. Among blocks an
   empty box would be right after the box before it, though the next one begins a page; with none before it, where the block container begins. And no
   element is after the end of what it is in. */
static bool here(const Shown * s, const GLAY_PagePlace * one) {
  const Seen1 * around = one->around ? shown_box(s, one->around) : NULL;
  const Seen1 * after = one->after ? shown_box(s, one->after) : NULL;
  if (!around) {
    return false;
  }
  if (after ? after->ended : !one->after && !one->box && !one->inside && !glay__inline_owner(&s->c->inl, one->around)) {
    return true;
  }
  for (size_t i = 0; i < s->order_count; i++) {
    if (glay__box_point(s->order[i], false) >= one->at && box_in(s->order[i], one->around)) {
      return true;
    }
  }
  return around->ended;
}

/* Say in `place` whether the element is on page `number`, unless it is on one before. */
static void find_on(const GLAY_Context * c, const Shown * s, Cursor * from, uint32_t number, GLAY_PagePlace * place) {
  const GLAY_Box * box = place->box;
  if (place->page && place->page < number) {
    return;
  }
  place->page = place->page == number ? 0 : place->page;
  if (!place->sought) {
    seek(c, from, place);
  }
  if ((box || place->inside) && place->at > s->most + 1) {
    return; /* nothing here is as late */
  }
  /* (An inline box shows nothing where it has no text.) */
  if (box && glay_box_mode(box) != &c->inl.inline_mode ? shown_box(s, box) != NULL : (box && shown_box(s, box)) || here(s, place)) {
    place->page = number;
  }
}

typedef struct FindUse {
  const GLAY_Context * c;
  const Shown * s;
  Cursor from;
} FindUse;

static void find_use(void * user, GLAY_PagePlace * place) {
  FindUse * f = (FindUse *)user;
  find_on(f->c, f->s, &f->from, f->c->paging->in->number, place);
}

GLAY_Result glay__page_anchor_in(GLAY_Context * c, const GLAY_Box * flow, const GLAY_Fragment * column, size_t name, bool * in, GLAY_Error * error) {
  GLAY_PagePlace place = c->page_names[name].place;
  Cursor from = {NULL, NULL};
  const GLAY_Box * b;
  Shown s;
  *in = false;
  for (b = place.around; b && b != flow; b = glay_box_parent(b)) {
  }
  if (!b) {
    return GLAY_OK;
  }
  memset(&s, 0, sizeof s);
  s.c = c;
  shown_in(&s, column, false);
  if (!s.oom) {
    seek(c, &from, &place);
    *in = here(&s, &place);
  }
  const bool oom = s.oom;
  c->a->free_fn(c->a->ctx, s.slots);
  c->a->free_fn(c->a->ctx, (void *)s.order);
  return oom ? glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory finding the anchor of a page float", NULL) : GLAY_OK;
}

GLAY_Result glay__page_names_find(GLAY_Context * c, const GLAY_Fragment * on, GLAY_Error * error) {
  const uint32_t number = c->paging->in->number;
  GLAY_PagePlace * place = NULL;
  const size_t refs = glay__page_refs_places(c, 0, &place);
  Cursor from = {NULL, NULL};
  Shown s;
  if (!c->page_name_count && !refs && !glay__page_uses_slots(c)) {
    return GLAY_OK;
  }
  memset(&s, 0, sizeof s);
  s.c = c;
  if (on) {
    shown_in(&s, on, false);
  }
  for (size_t i = 0; i < c->page_name_count && !s.oom; i++) {
    GLAY_PageName * one = &c->page_names[i];
    if (one->outer) {
      /* Its call, or its anchor, is in that footnote, which begins there, or in that page float, which is shown there. */
      const GLAY_PageName * in = &c->page_names[one->outer - 1];
      one->place.page = in->floated ? in->on : in->place.page;
      continue;
    }
    if (!one->footnote) {
      one->place.box = one->value ? glay__gen_map_get(&c->map, one->node) : NULL;
    }
    if (one->footnote && one->place.box && glay_box_first_child(one->place.box)) {
      /* It is where its call is seen, and nowhere else. */
      if (!one->place.page || one->place.page >= number) {
        one->place.page = shown_box(&s, one->place.box) ? number : one->place.page == number ? 0 : one->place.page;
      }
      continue;
    }
    find_on(c, &s, &from, number, &one->place);
  }
  for (size_t i = 0; i < refs && !s.oom; i++) {
    glay__page_refs_places(c, i, &place);
    if (place) {
      find_on(c, &s, &from, number, place);
    }
  }
  for (size_t i = 0; i < glay__page_uses_slots(c) && !s.oom; i++) {
    FindUse f = {c, &s, {NULL, NULL}};
    glay__page_uses_places(c, i, find_use, &f);
  }
  c->page_name_first = s.first;
  c->a->free_fn(c->a->ctx, s.slots);
  c->a->free_fn(c->a->ctx, (void *)s.order);
  return s.oom ? glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory finding the named strings of a page", NULL) : GLAY_OK;
}

/* ---- what a name is on a page ---- */

/* "If the element is the first element on the page". */
static bool begins_page(const GLAY_Context * c, const GLAY_PageName * one) {
  const GLAY_Box * box = one->pseudo == GLAY_PSEUDO_NONE ? glay__gen_map_get(&c->map, one->node) : NULL, * first = c->page_name_first;
  if (!first) {
    return true;
  }
  return box ? first == box || box_in(first, box) || glay__box_tree_order(first, box) > 0 : glay__box_point(first, false) >= one->place.at;
}

const GMARK_CSS_Value * glay__page_string_name(const GMARK_CSS_Value * function, GLAY_PageWhich * which) {
  const GMARK_CSS_Value * args[2] = {NULL, NULL};
  size_t count = 0;
  glay__content_arguments(function, args, &count, 2);
  if (!count || args[0]->kind != GMARK_CSS_VAL_CUSTOM_IDENT) {
    return NULL;
  }
  *which = count < 2                                     ? GLAY_PAGE_FIRST
           : glay__is_keyword(args[1], "last")           ? GLAY_PAGE_LAST
           : glay__is_keyword(args[1], "start")          ? GLAY_PAGE_START
           : glay__is_keyword(args[1], "first-except")   ? GLAY_PAGE_FIRST_EXCEPT
                                                         : GLAY_PAGE_FIRST;
  return args[0];
}

/* What string() and element() read. NULL: nothing. `running`: of the running elements. */
static const GLAY_PageName * in_effect(const GLAY_Context * c, const char * name, size_t length, GLAY_PageWhich which, bool running) {
  const uint32_t number = c->paging->in->number;
  const GLAY_PageName * entry = NULL, * first = NULL, * last = NULL;
  for (size_t i = 0; i < c->page_name_count; i++) {
    const GLAY_PageName * one = &c->page_names[i];
    if (one->footnote || one->floated || !one->place.page || one->place.page > number || (one->value == NULL) != running || one->name->text.length != length ||
        (length && memcmp(one->name->text.data, name, length) != 0)) {
      continue;
    }
    if (one->place.page == number) {
      first = first ? first : one;
      last = one;
    }
    else if (!entry || one->place.page >= entry->place.page) {
      entry = one;
    }
  }
  if (which == GLAY_PAGE_LAST) {
    return last ? last : entry;
  }
  if (which == GLAY_PAGE_START) {
    return first && begins_page(c, first) ? first : entry;
  }
  if (which == GLAY_PAGE_FIRST_EXCEPT) {
    return first ? NULL : entry;
  }
  return first ? first : entry;
}

bool glay__page_running_in(const GLAY_Context * c, const GMARK_CSS_Value * function, GLAY_RunningIn * out, uint64_t * at) {
  GLAY_PageWhich which = GLAY_PAGE_FIRST;
  const GMARK_CSS_Value * name = glay__page_string_name(function, &which);
  const GLAY_PageName * one = name ? in_effect(c, name->text.data, name->text.length, which, true) : NULL;
  if (one) {
    out->node = one->node;
    out->pseudo = one->pseudo;
    out->note = GLAY_NOTE_NONE;
    *at = one->place.at - 1;
  }
  return one != NULL;
}

/* ---- the text of a named string ---- */

typedef struct Build {
  GLAY_Context * c;
  const GLAY_PageName * one;
  const GLAY_PageCounters * now;
  GLAY_PageText ** texts;
  GMARK_CSS_Counter_Text out; /* (a growing string) */
} Build;

static GLAY_Result keep(const GLAY_Allocator * a, GLAY_PageText ** texts, const char * text, size_t length, const char ** out, GLAY_Error * error) {
  GLAY_PageText * t = (GLAY_PageText *)a->malloc_fn(a->ctx, sizeof *t + length + 1);
  if (!t) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a named string", NULL);
  }
  if (length) {
    memcpy(t->text, text, length);
  }
  t->text[length] = '\0';
  t->next = *texts;
  *texts = t;
  *out = t->text;
  return GLAY_OK;
}

void glay__page_texts_free(const GLAY_Allocator * a, GLAY_PageText * texts) {
  while (texts) {
    GLAY_PageText * next = texts->next;
    a->free_fn(a->ctx, texts);
    texts = next;
  }
}

/* Text "as if 'white-space: normal' had been set": each run of white space is one space, and none begins it. */
static GLAY_Result collapse(GMARK_CSS_Counter_Text * out, const char * s, size_t length, GLAY_Error * error) {
  size_t from = 0;
  for (size_t i = 0; i <= length; i++) {
    const bool space = i < length && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == '\f');
    if (i < length && !space) {
      continue;
    }
    if ((i > from && gmark_css_counter_text_append(out, s + from, i - from) != GMARK_CSS_OK) ||
        (space && out->length && out->data[out->length - 1] != ' ' && gmark_css_counter_text_append(out, " ", 1) != GMARK_CSS_OK)) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a named string", NULL);
    }
    from = i + 1;
  }
  return GLAY_OK;
}

/* A line break and the edges of a block are space, or two words that no line has together would be one. */
static GLAY_Result edge_of(GLAY_Context * c, GLAY_Node n, bool * makes_none, GMARK_CSS_Counter_Text * out, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const char * html = glay_styled_tree_has(t, GLAY_STYLED_CB_HTML_NAME) ? t->html_name(t->user, n) : NULL;
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_DisplayRead d;
  uint64_t version;
  GLAY_Result r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &style, &version, error);
  *makes_none = true;
  if (r == GLAY_OK && style && (r = glay__read_display(&c->props, style, &d, error)) == GLAY_OK && d.kind != GLAY_DISPLAY_NONE) {
    *makes_none = false;
    if ((d.kind != GLAY_DISPLAY_INLINE && d.kind != GLAY_DISPLAY_INLINE_BLOCK && d.kind != GLAY_DISPLAY_CONTENTS) || (html && strcmp(html, "br") == 0)) {
      r = collapse(out, " ", 1, error);
    }
  }
  gmark_css_computed_free(style);
  return r;
}

/* "The string value of the element": its text, but for what makes no box in it. */
static GLAY_Result text_of(GLAY_Context * c, GLAY_Node top, GMARK_CSS_Counter_Text * out, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Node n = t->first_child(t->user, top);
  GLAY_Result r = GLAY_OK;
  while (n && r == GLAY_OK) {
    bool into = false, none = false;
    if (t->kind(t->user, n) == GLAY_NODE_TEXT) {
      const char * s = NULL;
      size_t length = 0;
      uint64_t version;
      if ((r = t->text(t->user, n, &s, &length, &version, error)) == GLAY_OK) {
        r = collapse(out, s, length, error);
      }
    }
    else if ((r = edge_of(c, n, &none, out, error)) == GLAY_OK) {
      into = !none && t->first_child(t->user, n);
    }
    if (r != GLAY_OK) {
      break;
    }
    if (into) {
      n = t->first_child(t->user, n);
      continue;
    }
    while (r == GLAY_OK && n != top && !t->next_sibling(t->user, n)) {
      n = t->parent(t->user, n);
      r = n == top ? GLAY_OK : edge_of(c, n, &none, out, error);
    }
    n = n == top ? NULL : t->next_sibling(t->user, n);
  }
  return r;
}

/* The text of a pseudo-element of `node`, where its box is in the element's, `in`. */
static GLAY_Result pseudo_text(const GLAY_Box * in, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Counter_Text * out, GLAY_Error * error) {
  const GLAY_Box * b = in;
  while (b && !(glay_box_node(b) == node && glay_box_pseudo(b) == pseudo)) {
    b = glay__gen_next_in(b, in);
  }
  GLAY_Result r = GLAY_OK;
  for (const GLAY_Box * k = b; k && r == GLAY_OK; k = glay__gen_next_in(k, b)) {
    size_t length = 0;
    const char * text = glay__box_leader(k) ? NULL : glay_box_text(k, &length); /* (a leader is as long as its line has room: no text of its own) */
    r = text ? collapse(out, text, length, error) : GLAY_OK;
  }
  return r;
}

GLAY_Result glay__page_text(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * what, char ** out, size_t * length, GLAY_Error * error) {
  const GLAY_PseudoText * said;
  const GLAY_Pseudo pseudo = strcmp(what, "before") == 0  ? GLAY_PSEUDO_BEFORE
                             : strcmp(what, "after") == 0 ? GLAY_PSEUDO_AFTER
                             : strcmp(what, "marker") == 0 ? GLAY_PSEUDO_MARKER
                                                           : GLAY_PSEUDO_NONE;
  GMARK_CSS_Counter_Text of;
  size_t from = 0, to;
  GLAY_Result r = GLAY_OK;
  gmark_css_counter_text_init(&of, c->a);
  if (pseudo == GLAY_PSEUDO_NONE) {
    r = text_of(c, n, &of, error);
  }
  else if ((said = said_of(c, n, pseudo)) != NULL) {
    r = said->text ? collapse(&of, said->text, said->length, error) : GLAY_OK;
  }
  else {
    r = pseudo_text(glay__gen_map_get(&c->map, n), n, pseudo, &of, error); /* (none in what makes no box) */
  }
  to = of.length;
  while (to && of.data[to - 1] == ' ') {
    to--;
  }
  if (r == GLAY_OK && strcmp(what, "first-letter") == 0 && !glay__gen_first_letter_in(c, n, style, of.data ? of.data : "", to, &from, &to)) {
    to = from;
  }
  if (r == GLAY_OK && !(*out = (char *)c->a->malloc_fn(c->a->ctx, to - from + 1))) {
    r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making the text of an element", NULL);
  }
  if (r == GLAY_OK) {
    if (to > from) {
      memcpy(*out, of.data + from, to - from);
    }
    (*out)[to - from] = '\0';
    *length = to - from;
  }
  gmark_css_counter_text_release(&of);
  return r;
}

/* content() (CSS Generated Content 3): what it says of the element a string is set on. */
static GLAY_Result content_text(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error) {
  static const char * const kWhat[] = {"before", "after", "marker", "first-letter"};
  Build * b = (Build *)user;
  const GMARK_CSS_Value * what = NULL;
  const char * of = "text";
  char * out = NULL;
  size_t count = 0;
  GLAY_Result r;
  if (function->kind == GMARK_CSS_VAL_FUNCTION) {
    glay__content_arguments(function, &what, &count, 1);
  }
  for (size_t i = 0; what && i < sizeof kWhat / sizeof kWhat[0]; i++) {
    of = glay__is_keyword(what, kWhat[i]) ? kWhat[i] : of;
  }
  if ((r = glay__page_text(b->c, b->one->node, b->one->style, of, &out, length, error)) == GLAY_OK) {
    r = keep(b->c->a, b->texts, out, *length, text, error);
    b->c->a->free_fn(b->c->a->ctx, out);
  }
  return r;
}

GLAY_Result glay__page_string(void * user, const GMARK_CSS_Value * function, const char ** text, size_t * length, GLAY_Error * error) {
  GLAY_PageWhich which = GLAY_PAGE_FIRST;
  const GMARK_CSS_Value * name = glay__page_string_name(function, &which);
  return name ? glay__page_string_of((const GLAY_PageStrings *)user, name->text.data, name->text.length, which, text, length, error) : GLAY_OK;
}

GLAY_Result glay__page_string_of(const GLAY_PageStrings * in, const char * name, size_t name_length, GLAY_PageWhich which, const char ** text, size_t * length, GLAY_Error * error) {
  GLAY_Context * c = in->c;
  const GLAY_PageName * one = in_effect(c, name, name_length, which, false);
  GLAY_PageCounters seen = {0};
  GMARK_CSS_Counter_Text out;
  GLAY_GenContent g;
  Build b;
  GLAY_Result r;
  if (!one) {
    return GLAY_OK; /* "If there is no value, the empty string" */
  }
  if (!c->name_counters && (r = glay__counters_create(c->a, &c->name_counters, error)) != GLAY_OK) {
    return r;
  }
  memset(&b, 0, sizeof b);
  b.c = c;
  b.one = one;
  b.texts = in->texts;
  memset(&g, 0, sizeof g);
  g.node = one->node;
  g.style = g.originating = one->style;
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  g.named = content_text;
  g.named_user = &b;
  g.list = one->value;
  g.list_count = one->value_count;
  gmark_css_counter_text_init(&out, c->a);
  if ((r = glay__page_counters_string(c, one->place.at, one->place.page == c->paging->in->number ? in->now : &c->page_records[one->place.page - 1].after, one->value, one->value_count, &seen,
           error)) == GLAY_OK &&
      (r = glay__counters_text(c->name_counters, &c->props, &g, &out, error)) == GLAY_OK && (r = keep(c->a, in->texts, out.data, out.length, text, error)) == GLAY_OK) {
    *length = out.length;
  }
  gmark_css_counter_text_release(&out);
  glay__page_counters_free(c->a, &seen);
  return r;
}
