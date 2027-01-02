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
 * What box generation knows of named flows (gen_region.h): the elements that go into one and those that take their content from one, found
 * in one walk of the styled tree before a box is made.
 */

#include "gen_region.h"

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_fragments.h"
#include "gen_internal.h"
#include "region.h"
#include "region_graph.h"

#include <string.h>

/* An element whose children the walk is in. */
typedef struct Level {
  GLAY_Node node;
  GLAY_Node element; /* the node where it has a box or contents, so that its pseudo-elements are asked; else NULL */
  GLAY_Node scope; /* the nearest element with style containment, itself included; NULL for none */
  size_t in;       /* the flow its children are in */
  size_t under;    /* the candidate whose children they are */
  bool slotted;    /* a details' whose ::details-content is divided: all its children but `summary` are in the flow `slot` instead */
  GLAY_Node summary;
  size_t slot;
} Level;

typedef struct RegionWalk {
  GLAY_Context * c;
  GLAY_Regions * out;
  Level * levels;
  size_t level_count, level_cap;
  GLAY_RegionCandidate * candidates;
  GLAY_Node * candidate_node;
  size_t candidate_count, candidate_cap;
  size_t * order;
  bool * shown;
  GLAY_Node * cyclic; /* the elements, in the order they are met, whose `flow-from` counts as `none`, as they are in what it names */
  size_t cyclic_count, cyclic_met;
} RegionWalk;

static GLAY_Result region_oom(GLAY_Error * error) {
  return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory finding named flows", NULL);
}

/* The array `p` of `cap` items of `size`, or one twice as long that holds them: NULL when there is no memory for it. */
static void * grown(const GLAY_Allocator * a, void * p, size_t * cap, size_t size) {
  const size_t more = *cap ? *cap * 2 : 8;
  void * q = more > SIZE_MAX / size ? NULL : a->realloc_fn(a->ctx, p, more * size);
  if (q) {
    *cap = more;
  }
  return q;
}

static size_t node_hash(GLAY_Node n, GLAY_Pseudo pseudo, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)n + (uint64_t)pseudo;
  x ^= x >> 33;
  x *= UINT64_C(0xff51afd7ed558ccd);
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

const GLAY_RegionElement * glay__gen_region_find(const GLAY_Regions * g, GLAY_Node node, GLAY_Pseudo pseudo) {
  if (!g->slot_cap) {
    return NULL;
  }
  for (size_t j = node_hash(node, pseudo, g->slot_cap);; j = (j + 1) & (g->slot_cap - 1)) {
    if (!g->slots[j]) {
      return NULL;
    }
    if (g->elements[g->slots[j] - 1].node == node && g->elements[g->slots[j] - 1].pseudo == pseudo) {
      return &g->elements[g->slots[j] - 1];
    }
  }
}

GLAY_RegionElement * glay__gen_region_at(GLAY_Regions * g, GLAY_Node node, GLAY_Pseudo pseudo) {
  return &g->elements[glay__gen_region_find(g, node, pseudo) - g->elements];
}

/* The table of the elements, once all are known. */
static GLAY_Result slots_make(const GLAY_Allocator * a, GLAY_Regions * g, GLAY_Error * error) {
  size_t cap = 16;
  while (cap / 2 < g->element_count) {
    cap *= 2;
  }
  if (!(g->slots = (size_t *)a->calloc_fn(a->ctx, cap, sizeof *g->slots))) {
    return region_oom(error);
  }
  g->slot_cap = cap;
  for (size_t i = 0; i < g->element_count; i++) {
    size_t j = node_hash(g->elements[i].node, g->elements[i].pseudo, cap);
    while (g->slots[j]) {
      j = (j + 1) & (cap - 1);
    }
    g->slots[j] = i + 1;
  }
  return GLAY_OK;
}

/* The flow of that name in that scope, made if it is not there. The name table is open addressing over `flows`, by `flow_slots`. */
static GLAY_Result flow_of(RegionWalk * w, const GMARK_CSS_String * name, GLAY_Node scope, size_t * out, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  GLAY_Regions * g = w->out;
  uint64_t h = UINT64_C(14695981039346656037) ^ (uint64_t)(uintptr_t)scope;
  GLAY_NamedFlow * f;
  size_t j;
  if ((g->flow_count + 1) * 2 > g->flow_slot_cap) {
    size_t cap = g->flow_slot_cap ? g->flow_slot_cap * 2 : 16;
    size_t * s;
    while (cap / 2 < g->flow_count + 1) {
      cap *= 2; /* there are flows without a name, too */
    }
    if (!(s = (size_t *)a->calloc_fn(a->ctx, cap, sizeof *s))) {
      return region_oom(error);
    }
    for (size_t i = 0; i < g->flow_count; i++) {
      if (g->flows[i].own) {
        continue;
      }
      for (j = (size_t)g->flows[i].hash & (cap - 1); s[j]; j = (j + 1) & (cap - 1)) {
      }
      s[j] = i + 1;
    }
    a->free_fn(a->ctx, g->flow_slots);
    g->flow_slots = s;
    g->flow_slot_cap = cap;
  }
  for (size_t i = 0; i < name->length; i++) {
    h = (h ^ (unsigned char)name->data[i]) * UINT64_C(1099511628211);
  }
  h ^= h >> 32;
  for (j = (size_t)h & (g->flow_slot_cap - 1); g->flow_slots[j]; j = (j + 1) & (g->flow_slot_cap - 1)) {
    f = &g->flows[g->flow_slots[j] - 1];
    if (f->hash == h && f->scope == scope && f->name_length == name->length && memcmp(f->name, name->data, name->length) == 0) {
      *out = g->flow_slots[j] - 1;
      return GLAY_OK;
    }
  }
  if (g->flow_count == g->flow_cap) {
    f = (GLAY_NamedFlow *)grown(a, g->flows, &g->flow_cap, sizeof *f);
    if (!f) {
      return region_oom(error);
    }
    g->flows = f;
  }
  f = &g->flows[g->flow_count];
  memset(f, 0, sizeof *f);
  if (!(f->name = (char *)a->malloc_fn(a->ctx, name->length + 1))) {
    return region_oom(error);
  }
  memcpy(f->name, name->data, name->length);
  f->name[name->length] = 0;
  f->name_length = name->length;
  f->scope = scope;
  f->hash = h;
  f->first_member = f->last_member = GLAY_NO_FLOW;
  g->flow_slots[j] = ++g->flow_count;
  *out = g->flow_count - 1;
  return GLAY_OK;
}

/* A flow for the content of the element `n`, which nothing names. */
static GLAY_Result flow_own(RegionWalk * w, GLAY_Node n, size_t * out, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  GLAY_Regions * g = w->out;
  GLAY_NamedFlow * f;
  if (g->flow_count == g->flow_cap) {
    f = (GLAY_NamedFlow *)grown(a, g->flows, &g->flow_cap, sizeof *f);
    if (!f) {
      return region_oom(error);
    }
    g->flows = f;
  }
  f = &g->flows[g->flow_count];
  memset(f, 0, sizeof *f);
  f->own = true;
  f->scope = n;
  f->first_member = f->last_member = GLAY_NO_FLOW;
  *out = g->flow_count++;
  return GLAY_OK;
}

/* Whether `v` is the word `word`, in any case. `none` is a `<custom-ident>` to a grammar that asks for one first, so not of kind keyword. */
static bool word_is(const GMARK_CSS_Value * v, const char * word) {
  const size_t n = strlen(word);
  if (!v->text.data || v->text.length != n) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const char c = v->text.data[i];
    if ((c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c) != word[i]) {
      return false;
    }
  }
  return true;
}

/* The name `v`, a computed `flow-into` or `flow-from`, gives; NULL for `none` and the words that name no flow. `*content`: the keyword. */
static const GMARK_CSS_String * name_of(const GMARK_CSS_Value * v, bool * content) {
  static const char * const no_name[] = {"none", "inherit", "default", "auto", "initial"};
  const GMARK_CSS_Value * name = v;
  *content = false;
  if (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count) {
    name = &v->children[0];
    *content = v->child_count > 1 && word_is(&v->children[1], "content");
  }
  if (!name || !name->text.data || !name->text.length) {
    return NULL;
  }
  for (size_t i = 0; i < sizeof no_name / sizeof no_name[0]; i++) {
    if (word_is(name, no_name[i])) {
      return NULL;
    }
  }
  return &name->text;
}

bool glay__gen_pseudo_no_content(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * content = gmark_css_computed_root(style, props->content);
  return content && (glay__is_keyword(content, "none") || glay__is_keyword(content, "normal"));
}

bool glay__gen_region_named(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  bool content;
  return name_of(gmark_css_computed_root(style, props->flow_from), &content) != NULL;
}

bool glay__gen_region_wanted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  bool content;
  return name_of(gmark_css_computed_root(style, props->flow_into), &content) != NULL || glay__gen_region_named(props, style) ||
      glay__gen_fragments_on(props, style);
}

/* Whether element `n`, or its pseudo-element, with a `flow-from` or, for `own`, with `continue: fragments`, is of the kind that a region may be: a block
   container that is not replaced, with its own content, or for a pseudo-element with none ("content/none for a pseudo-element", CSS Regions 1;
   `normal` is that on ::before and ::after). (What makes it one of its place, a flex item or a float, has made its computed display that of a
   block already.) */
static GLAY_Result may_be_region(RegionWalk * w, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool own, bool * out, GLAY_Error * error) {
  GLAY_Context * c = w->c;
  Place place;
  Made made;
  const bool was = c->quiet;
  GLAY_Result r;
  *out = false;
  if (pseudo == GLAY_PSEUDO_NONE ? !glay__is_keyword(gmark_css_computed_root(style, c->props.content), "normal")
                                  : !own && !glay__gen_pseudo_no_content(&c->props, style)) {
    return GLAY_OK;
  }
  memset(&place, 0, sizeof place);
  place.container = style;
  place.block = SIZE_MAX;
  c->quiet = true;
  c->region_asked = !own;
  r = glay__gen_element(c, n, pseudo, &c->icb_flow, false, GLAY_FILL_NONE, &place, &made, error);
  c->region_asked = false;
  c->quiet = was;
  if (r != GLAY_OK) {
    return r;
  }
  *out = made.makes_box && !made.replaced && (!made.flex || own) && !made.math && !made.frameset && !made.br && !made.wbr &&
      (!made.inline_level || made.atomic) &&
      (made.part == GLAY_TABLE_BOX_NONE || made.part == GLAY_TABLE_BOX_CELL || made.part == GLAY_TABLE_BOX_CAPTION);
  gmark_css_computed_free(made.style);
  if (own) {
    /* (What is not taken here is refused as its box is made: element_in().) */
    *out = *out && (pseudo != GLAY_PSEUDO_NONE || c->tree->fragment_style);
    return GLAY_OK;
  }
  return GLAY_OK;
}

/* Keep that `n` is in flow `into`, or its content is, and that it is a candidate; `boxes` as for GLAY_RegionElement. */
static GLAY_Result element_keep(RegionWalk * w, GLAY_Node n, GLAY_Pseudo pseudo, size_t into, bool content, bool own, size_t boxes, size_t candidate, GLAY_Error * error) {
  GLAY_Regions * g = w->out;
  GLAY_RegionElement * e;
  if (g->element_count == g->element_cap) {
    e = (GLAY_RegionElement *)grown(w->c->a, g->elements, &g->element_cap, sizeof *e);
    if (!e) {
      return region_oom(error);
    }
    g->elements = e;
  }
  e = &g->elements[g->element_count];
  memset(e, 0, sizeof *e);
  e->node = n;
  e->pseudo = pseudo;
  e->into = into;
  e->content = content;
  e->own = own;
  e->boxes = boxes;
  g->own = g->own || own;
  if (boxes != GLAY_NO_FLOW) {
    g->flows[boxes].first_member = g->flows[boxes].last_member = g->element_count;
  }
  e->from = candidate;
  e->next_member = GLAY_NO_FLOW;
  if (into != GLAY_NO_FLOW) {
    GLAY_NamedFlow * f = &g->flows[into];
    if (f->last_member == GLAY_NO_FLOW) {
      f->first_member = g->element_count;
    }
    else {
      g->elements[f->last_member].next_member = g->element_count;
    }
    f->last_member = g->element_count;
  }
  g->element_count++;
  return GLAY_OK;
}

static GLAY_Result candidate_keep(RegionWalk * w, GLAY_Node n, size_t in, size_t from, size_t under, size_t * out, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  if (w->candidate_count == w->candidate_cap) {
    size_t cap = w->candidate_cap;
    GLAY_RegionCandidate * k = (GLAY_RegionCandidate *)grown(a, w->candidates, &cap, sizeof *k);
    GLAY_Node * nodes;
    if (!k) {
      return region_oom(error);
    }
    w->candidates = k;
    cap = w->candidate_cap;
    if (!(nodes = (GLAY_Node *)grown(a, w->candidate_node, &cap, sizeof *nodes))) {
      return region_oom(error);
    }
    w->candidate_node = nodes;
    w->candidate_cap = cap;
  }
  w->candidates[w->candidate_count] = (GLAY_RegionCandidate){.in = in, .from = from, .under = under, .region = false};
  w->candidate_node[w->candidate_count] = n;
  *out = w->candidate_count++;
  return GLAY_OK;
}

/* The pseudo-element `pseudo` of element `n`, where it has fragment boxes or is a region ("Block container pseudo-elements where the value of
   'flow-from' computes to a <custom-ident> and the value of 'content' computes to content/none are generated as CSS Regions", CSS Regions 1).
   `*made` whether it is one of them, with `*boxes` the flow of its content where that is its own. `scope` is the element's own. */
static GLAY_Result region_pseudo(RegionWalk * w, GLAY_Node n, GLAY_Pseudo pseudo, const Level * at, bool slotted, bool * made, size_t * boxes,
    GLAY_Error * error) {
  GLAY_Context * c = w->c;
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  const GMARK_CSS_String * name = NULL;
  size_t from = GLAY_NO_FLOW, candidate;
  bool region = false, divided = false, ignored;
  GLAY_Result r;
  *made = false;
  *boxes = GLAY_NO_FLOW;
  if ((r = glay__gen_style(c, n, pseudo, &style, &version, error)) != GLAY_OK || !style) {
    goto done;
  }
  name = name_of(gmark_css_computed_root(style, c->props.flow_from), &ignored);
  if (name) {
    GLAY_Containment contain;
    glay__containment_read(&c->props, style, &contain);
    if ((r = may_be_region(w, n, pseudo, style, false, &region, error)) != GLAY_OK ||
        (region && (r = flow_of(w, name, contain.style ? n : at->scope, &from, error)) != GLAY_OK)) {
      goto done;
    }
  }
  if (glay__gen_fragments_on(&c->props, style) && (r = may_be_region(w, n, pseudo, style, true, &divided, error)) != GLAY_OK) {
    goto done;
  }
  if (divided && !region) {
    if ((r = flow_own(w, n, boxes, error)) != GLAY_OK) {
      goto done;
    }
    from = *boxes;
  }
  if (region || divided) {
    *made = true;
    /* (The node of a candidate says which element is in the flow it names, which a pseudo-element is never in.) */
    if ((r = candidate_keep(w, NULL, pseudo == GLAY_PSEUDO_BACKDROP ? GLAY_NO_FLOW : slotted ? at->slot : at->in, from,
             pseudo == GLAY_PSEUDO_BACKDROP || slotted ? GLAY_NO_FLOW : at->under, &candidate, error)) == GLAY_OK) {
      r = element_keep(w, n, pseudo, GLAY_NO_FLOW, false, divided, *boxes, candidate, error);
    }
  }
done:
  gmark_css_computed_free(style);
  return r;
}

/* The pseudo-elements of element `n` that are before its children in the document, or, for `after`, after them; `at` is what is said of its
   children, and is told whose they are. */
static GLAY_Result region_pseudos(RegionWalk * w, GLAY_Node n, Level * at, bool after, GLAY_Error * error) {
  static const GLAY_Pseudo kBefore[] = {GLAY_PSEUDO_DETAILS_CONTENT, GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_BACKDROP, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE};
  static const GLAY_Pseudo kAfter[] = {GLAY_PSEUDO_DETAILS_CONTENT_AFTER, GLAY_PSEUDO_AFTER};
  const GLAY_Pseudo * list = after ? kAfter : kBefore;
  const size_t count = after ? sizeof kAfter / sizeof kAfter[0] : sizeof kBefore / sizeof kBefore[0];
  GLAY_Context * c = w->c;
  const bool details = glay__gen_details_of(c, n, &at->summary);
  for (size_t i = 0; i < count; i++) {
    const GLAY_Pseudo pseudo = list[i];
    const bool slot = pseudo == GLAY_PSEUDO_DETAILS_CONTENT;
    const bool inner = pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_AFTER;
    size_t boxes;
    bool made;
    GLAY_Result r;
    if ((!details && (slot || inner)) || (pseudo == GLAY_PSEUDO_BACKDROP && !glay__gen_top_index(c, n))) {
      continue;
    }
    if ((r = region_pseudo(w, n, pseudo, at, at->slotted && inner, &made, &boxes, error)) != GLAY_OK) {
      return r;
    }
    if (made && slot && boxes != GLAY_NO_FLOW) {
      at->slotted = true;
      at->slot = boxes;
    }
  }
  return GLAY_OK;
}

/* Element `n`, a child of what `up` says: `*into_it` whether its children are walked, with `*own` for them. */
static GLAY_Result region_element(RegionWalk * w, GLAY_Node n, const Level * up, Level * own, bool * into_it, GLAY_Error * error) {
  GLAY_Context * c = w->c;
  const GLAY_StyledTree * t = c->tree;
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  const GMARK_CSS_String * name;
  size_t into = GLAY_NO_FLOW, boxes = GLAY_NO_FLOW, candidate = GLAY_NO_FLOW, in = up->in, under = up->under;
  bool content = false, region = false, divided = false, ignored;
  GLAY_Containment contain;
  GLAY_DisplayRead display;
  GLAY_Result r;
  *into_it = false;
  *own = *up;
  own->node = n;
  own->element = NULL;
  own->slotted = false;
  if (up->slotted && n != up->summary) {
    in = up->slot;
    under = GLAY_NO_FLOW;
  }
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) != GLAY_OK || display.kind == GLAY_DISPLAY_NONE) {
    goto done;
  }
  glay__containment_read(&c->props, style, &contain);
  if (contain.style) {
    own->scope = n;
  }
  if ((name = name_of(gmark_css_computed_root(style, c->props.flow_into), &content)) &&
      (r = flow_of(w, name, own->scope, &into, error)) != GLAY_OK) {
    goto done;
  }
  if (into != GLAY_NO_FLOW && !content) {
    in = into;
    under = GLAY_NO_FLOW;
  }
  name = name_of(gmark_css_computed_root(style, c->props.flow_from), &ignored);
  if (w->cyclic_met < w->cyclic_count && w->cyclic[w->cyclic_met] == n) {
    w->cyclic_met++;
    name = NULL;
  }
  if (name) {
    size_t from;
    if ((r = may_be_region(w, n, GLAY_PSEUDO_NONE, style, false, &region, error)) != GLAY_OK ||
        (region && ((r = flow_of(w, name, own->scope, &from, error)) != GLAY_OK ||
                       (r = candidate_keep(w, n, in, from, under, &candidate, error)) != GLAY_OK))) {
      goto done;
    }
  }
  if ((w->level_count || !c->embedded) && glay__gen_fragments_on(&c->props, style)) { /* (an embedded root is the rectangle it is laid out in) */
    if ((r = may_be_region(w, n, GLAY_PSEUDO_NONE, style, true, &divided, error)) != GLAY_OK) {
      goto done;
    }
    if (divided && !region) {
      /* (With a `flow-from` its boxes show that flow, and what is in it is nowhere, as in any region.) */
      if ((r = flow_own(w, n, &boxes, error)) != GLAY_OK || (r = candidate_keep(w, n, in, boxes, under, &candidate, error)) != GLAY_OK) {
        goto done;
      }
      region = true;
    }
  }
  if ((into != GLAY_NO_FLOW || region) && (r = element_keep(w, n, GLAY_PSEUDO_NONE, into, content, divided, boxes, candidate, error)) != GLAY_OK) {
    goto done;
  }
  own->in = into != GLAY_NO_FLOW && content ? into : boxes != GLAY_NO_FLOW ? boxes : in;
  own->under = region ? candidate : under;
  if ((into != GLAY_NO_FLOW && content) || boxes != GLAY_NO_FLOW) {
    own->under = GLAY_NO_FLOW;
  }
  *into_it = t->first_child(t->user, n) != NULL;
  own->element = n;
  r = region_pseudos(w, n, own, false, error);
done:
  gmark_css_computed_free(style);
  return r;
}

/* The walk itself, on a stack of its own: any depth takes no more of the C stack (design.md section 1). */
static GLAY_Result region_walk(RegionWalk * w, GLAY_Node root, GLAY_Error * error) {
  GLAY_Context * c = w->c;
  const GLAY_StyledTree * t = c->tree;
  const Level outside = {NULL, NULL, NULL, GLAY_NO_FLOW, GLAY_NO_FLOW, false, NULL, GLAY_NO_FLOW};
  GLAY_Node n = root;
  while (n) {
    bool into = false;
    if (t->kind(t->user, n) == GLAY_NODE_ELEMENT) {
      Level own;
      GLAY_Result r = region_element(w, n, w->level_count ? &w->levels[w->level_count - 1] : &outside, &own, &into, error);
      if (r == GLAY_OK && !into && own.element) {
        r = region_pseudos(w, n, &own, true, error);
      }
      if (r != GLAY_OK) {
        if (error && !error->node) {
          error->node = n;
        }
        return r;
      }
      if (into) {
        if ((uint64_t)w->level_count + 2 > c->limits.max_depth) {
          return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
        }
        if (w->level_count == w->level_cap) {
          Level * l = (Level *)grown(c->a, w->levels, &w->level_cap, sizeof *l);
          if (!l) {
            return region_oom(error);
          }
          w->levels = l;
        }
        w->levels[w->level_count++] = own;
        n = t->first_child(t->user, n);
        continue;
      }
    }
    while (n != root && !t->next_sibling(t->user, n)) {
      Level * const done = &w->levels[--w->level_count];
      GLAY_Result r = region_pseudos(w, done->node, done, true, error);
      if (r != GLAY_OK) {
        return r;
      }
      n = done->node;
    }
    n = n == root ? NULL : t->next_sibling(t->user, n);
  }
  return GLAY_OK;
}

/* The elements that are no region since they are in the flow they name (RegionWalk::cyclic); `*divided` whether one of them has fragment
   boxes. (One that is in what a region does not show makes no box, whatever it is.) */
static GLAY_Result cyclic_find(RegionWalk * w, bool * divided, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  const GLAY_Regions * g = w->out;
  *divided = false;
  for (size_t i = 0; i < g->element_count; i++) {
    const GLAY_RegionElement * e = &g->elements[i];
    *divided = *divided || (e->own && !w->candidates[e->from].region);
  }
  if (!*divided) {
    return GLAY_OK;
  }
  if (!(w->cyclic = (GLAY_Node *)a->malloc_fn(a->ctx, w->candidate_count * sizeof *w->cyclic))) {
    return region_oom(error);
  }
  for (size_t i = 0; i < w->candidate_count; i++) {
    if (!w->candidates[i].region && w->candidate_node[i]) {
      w->cyclic[w->cyclic_count++] = w->candidate_node[i];
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_regions_find(GLAY_Context * c, GLAY_Node root, GLAY_Error * error) {
  const GLAY_Allocator * a = c->a;
  GLAY_Regions * g = &c->regions;
  RegionWalk w;
  GLAY_Result r;
  memset(&w, 0, sizeof w);
  w.c = c;
  w.out = g;
  g->looked = true;
again:
  if ((r = region_walk(&w, root, error)) != GLAY_OK || !g->element_count) {
    goto done;
  }
  if (g->flow_count) {
    w.order = (size_t *)a->calloc_fn(a->ctx, g->flow_count, sizeof *w.order);
    w.shown = (bool *)a->calloc_fn(a->ctx, g->flow_count, sizeof *w.shown);
    if (!w.order || !w.shown) {
      r = region_oom(error);
      goto done;
    }
    if ((r = glay__region_graph(a, w.candidates, w.candidate_count, g->flow_count, w.order, w.shown, error)) != GLAY_OK) {
      goto done;
    }
    if (!w.cyclic) {
      bool divided;
      if ((r = cyclic_find(&w, &divided, error)) != GLAY_OK) {
        goto done;
      }
      if (divided) {
        /* One of them has fragment boxes, whose content is then its own: another flow, which the order of them all is to have. */
        glay__gen_regions_free(a, g);
        g->looked = true;
        a->free_fn(a->ctx, w.order);
        a->free_fn(a->ctx, w.shown);
        w.order = NULL;
        w.shown = NULL;
        w.level_count = w.candidate_count = 0;
        goto again;
      }
    }
  }
  for (size_t f = 0; f < g->flow_count; f++) {
    g->flows[f].shown = w.shown[f];
    g->flows[w.order[f]].place = f;
  }
  for (size_t i = 0; i < g->element_count; i++) {
    GLAY_RegionElement * e = &g->elements[i];
    const GLAY_RegionCandidate * k = e->from == GLAY_NO_FLOW ? NULL : &w.candidates[e->from];
    e->region = k && k->region;
    e->from = k ? k->from : GLAY_NO_FLOW;
    if (e->region && (k->in == GLAY_NO_FLOW || w.shown[k->in]) && !g->flows[e->from].first_region) {
      g->flows[e->from].first_pseudo = e->pseudo;
      g->flows[e->from].first_region = e->node; /* in document order, as the elements are */
    }
  }
  if ((r = slots_make(a, g, error)) == GLAY_OK) {
    g->on = true;
  }
done:
  a->free_fn(a->ctx, w.levels);
  a->free_fn(a->ctx, w.cyclic);
  a->free_fn(a->ctx, w.candidates);
  a->free_fn(a->ctx, w.candidate_node);
  a->free_fn(a->ctx, w.order);
  a->free_fn(a->ctx, w.shown);
  return r;
}

GLAY_Box * glay__gen_flow_root(const GLAY_NamedFlow * flow, size_t i) {
  return flow->tree_count ? (i < flow->tree_count ? flow->trees[i].root : NULL) : i ? NULL : flow->root;
}

bool glay__gen_region_in(const GLAY_Context * c, GLAY_Node element) {
  for (size_t i = 0; i < c->regions.element_count; i++) {
    GLAY_Node n = c->regions.elements[i].node;
    bool in = n == element && c->regions.elements[i].pseudo != GLAY_PSEUDO_NONE;
    while (!in && n && n != element) {
      n = c->tree->parent(c->tree->user, n);
      in = n == element;
    }
    if (in) {
      return true;
    }
  }
  return false;
}

void glay__gen_regions_free(const GLAY_Allocator * a, GLAY_Regions * g) {
  for (size_t i = 0; i < g->flow_count; i++) {
    a->free_fn(a->ctx, g->flows[i].name);
    a->free_fn(a->ctx, g->flows[i].frame);
    a->free_fn(a->ctx, g->flows[i].trees);
    glay__counters_mark_free(a, g->flows[i].mark);
    glay__region_records_free(a, &g->flows[i]);
  }
  a->free_fn(a->ctx, g->flows);
  a->free_fn(a->ctx, g->flow_slots);
  a->free_fn(a->ctx, g->facts);
  a->free_fn(a->ctx, g->elements);
  a->free_fn(a->ctx, g->slots);
  glay__gen_within_free(a, g->within);
  memset(g, 0, sizeof *g);
}

GLAY_Node glay__gen_region_next(const GLAY_Context * c, GLAY_Node top, GLAY_Node after) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Node n = after ? after : top;
  bool into = !after;
  for (;;) {
    GLAY_Node next = into ? t->first_child(t->user, n) : NULL;
    while (!next) {
      if (n == top) {
        return NULL;
      }
      if (!(next = t->next_sibling(t->user, n))) {
        n = t->parent(t->user, n);
      }
    }
    n = next;
    into = t->kind(t->user, n) == GLAY_NODE_ELEMENT;
    if (into) {
      const GLAY_RegionElement * e = glay__gen_region_find(&c->regions, n, GLAY_PSEUDO_NONE);
      if (e && e->into != GLAY_NO_FLOW) {
        return n;
      }
    }
  }
}
