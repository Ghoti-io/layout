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
 * How many boxes an element with `continue: fragments` has, and what their styles may be (gen_fragments.h).
 */

#include "gen_fragments.h"

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "gen_internal.h"
#include "region.h"

#include <string.h>

bool glay__gen_fragments_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, props->continue_), "fragments");
}

bool glay__gen_fragments_pseudo(GLAY_Pseudo pseudo) {
  switch (pseudo) {
  case GLAY_PSEUDO_BEFORE:
  case GLAY_PSEUDO_AFTER:
  case GLAY_PSEUDO_BACKDROP:
  case GLAY_PSEUDO_DETAILS_CONTENT:
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE:
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER: return true;
  default: return false;
  }
}

/* ---- the counts ---- */

static size_t count_hash(GLAY_Node n, GLAY_Pseudo pseudo, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)n + (uint64_t)pseudo;
  x ^= x >> 33;
  x *= UINT64_C(0xff51afd7ed558ccd);
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

GLAY_FragmentCount * glay__gen_count_at(const GLAY_FragmentSearch * s, GLAY_Node n, GLAY_Pseudo pseudo) {
  size_t j;
  if (!s->cap) {
    return NULL;
  }
  for (j = count_hash(n, pseudo, s->cap); s->counts[j].node && (s->counts[j].node != n || s->counts[j].pseudo != pseudo); j = (j + 1) & (s->cap - 1)) {
  }
  return &s->counts[j];
}

GLAY_FragmentCount * glay__gen_count_of(const GLAY_Allocator * a, GLAY_FragmentSearch * s, GLAY_Node n, GLAY_Pseudo pseudo) {
  GLAY_FragmentCount * at = glay__gen_count_at(s, n, pseudo);
  if (at && at->node) {
    return at;
  }
  if ((s->count + 1) * 2 > s->cap) {
    GLAY_FragmentSearch next = *s;
    next.cap = s->cap ? s->cap * 2 : 16;
    if (!(next.counts = (GLAY_FragmentCount *)a->calloc_fn(a->ctx, next.cap, sizeof *next.counts))) {
      return NULL;
    }
    for (size_t i = 0; i < s->cap; i++) {
      if (s->counts[i].node) {
        *glay__gen_count_at(&next, s->counts[i].node, s->counts[i].pseudo) = s->counts[i];
      }
    }
    a->free_fn(a->ctx, s->counts);
    *s = next;
    at = glay__gen_count_at(s, n, pseudo);
  }
  *at = (GLAY_FragmentCount){.node = n, .pseudo = pseudo, .boxes = 1};
  s->count++;
  return at;
}

void glay__gen_fragments_free(const GLAY_Allocator * a, GLAY_FragmentSearch * s) {
  a->free_fn(a->ctx, s->counts);
  memset(s, 0, sizeof *s);
}

bool glay__gen_fragment_more(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, uint64_t number) {
  const GLAY_FragmentCount * at = glay__gen_count_at(&c->fragments, n, pseudo);
  /* "If a fragment box has a computed value of continue other than fragments then that fragment box is the last fragment." */
  const bool last = pseudo == GLAY_PSEUDO_NONE && c->fragment_last; /* (every box of a pseudo-element has its style) */
  glay__gen_region_at(&c->regions, n, pseudo)->closed = last;
  return !last && at && at->node && number < at->boxes;
}

void glay__gen_fragments_begin(GLAY_Context * c, bool * again) {
  GLAY_FragmentSearch * s = &c->fragments;
  *again = false;
  if (s->on) {
    return;
  }
  /* From one box each time, whatever the last layout came to: where boxes make room for one another more than one number of them can hold
     everything, and what is laid out may not depend on what was before it. */
  for (size_t i = 0; i < s->cap; i++) {
    *again = *again || s->counts[i].boxes > 1;
  }
  if (s->cap) {
    memset(s->counts, 0, s->cap * sizeof *s->counts);
  }
  s->count = 0;
  s->on = c->regions.own;
}

/* The boxes the next layout has for `k`, some of whose content is left over with those it has. `none`: the last so many were not made. */
static GLAY_Result count_grow(const GLAY_Context * c, GLAY_FragmentCount * k, uint64_t none, GLAY_Error * error) {
  if (none > c->limits.max_restarts) {
    return GLAY_OK; /* `display: none` for every one from some number on: the content has no more boxes to go into */
  }
  if (k->boxes >= c->limits.max_fragmentainers) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "An element has more fragment boxes than the limit allows", "max_fragmentainers");
  }
  k->few = k->boxes;
  if (k->many <= k->few) {
    k->many = 0; /* what is around it changed since */
  }
  k->boxes = k->many ? k->few + (k->many - k->few + 1) / 2 : k->few * 2;
  if (k->boxes > c->limits.max_fragmentainers) {
    k->boxes = c->limits.max_fragmentainers;
  }
  return GLAY_OK;
}

/* What `of` counts has fewer boxes than were laid out: with how many something is left over in what it is in was found with more in them. */
static void around_forget(const GLAY_Context * c, GLAY_FragmentSearch * s, const GLAY_FragmentCount * of) {
  static const GLAY_Pseudo kHolds[] = {GLAY_PSEUDO_NONE, GLAY_PSEUDO_DETAILS_CONTENT};
  for (GLAY_Node n = of->pseudo == GLAY_PSEUDO_NONE ? c->tree->parent(c->tree->user, of->node) : of->node; n; n = c->tree->parent(c->tree->user, n)) {
    for (size_t i = 0; i < sizeof kHolds / sizeof kHolds[0]; i++) {
      GLAY_FragmentCount * k = glay__gen_count_at(s, n, kHolds[i]);
      if (k && k->node && k != of) {
        k->few = 0;
      }
    }
  }
}

GLAY_Result glay__gen_fragments_judge(GLAY_Context * c, bool * again, GLAY_Error * error) {
  GLAY_FragmentSearch * s = &c->fragments;
  *again = false;
  for (size_t i = 0; s->on && i < c->regions.element_count; i++) {
    const GLAY_RegionElement * e = &c->regions.elements[i];
    const GLAY_NamedFlow * f;
    GLAY_FragmentCount * k;
    uint64_t used = 0, last = 0;
    bool seen = false, end = false, left;
    GLAY_Result r;
    if (!e->own || !e->walked) {
      continue;
    }
    f = &c->regions.flows[e->from];
    if (!(k = glay__gen_count_of(c->a, s, e->node, e->pseudo))) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory counting fragment boxes", NULL);
    }
    left = f->own && f->left;
    for (const GLAY_RegionRecord * b = e->first_box; b && b->node == e->node; b = b->next) {
      seen = seen || b->seen;
      end = b->seen;
      left = left || b->leaves;
      last = b->number;
      used = b->held != SIZE_MAX || !used ? b->number : used; /* an element with nothing in it has one box too */
    }
    if (e->first_box && !seen) {
      continue; /* it is in something that is not laid out */
    }
    const uint64_t boxes = k->boxes;
    if (!e->closed && left && e->first_box && !end) {
      continue; /* what it is in had no room for the boxes it has: that has more first */
    }
    if (!e->closed && (left || !e->first_box)) {
      if ((r = count_grow(c, k, boxes - last, error)) != GLAY_OK) {
        return r;
      }
    }
    else if (used && used < boxes && used > k->few) {
      /* Boxes with nothing in them "would otherwise" not be there, and what is around the others may be another without them. */
      k->many = boxes;
      k->boxes = used;
      around_forget(c, s, k);
    }
    *again = *again || k->boxes != boxes;
  }
  s->on = *again;
  return GLAY_OK;
}

/* ---- the styles ---- */

static GLAY_Result value_hash(const GMARK_CSS_Computed_Style * style, unsigned char * out, GLAY_Error * error) {
  return gmark_css_computed_hash(style, out) == GMARK_CSS_OK ? GLAY_OK
      : glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not hash a style", "markup");
}

static GLAY_Result same_value(const GMARK_CSS_Computed_Style * a, const GMARK_CSS_Computed_Style * b, bool * out, GLAY_Error * error) {
  unsigned char x[GMARK_CSS_COMPUTED_HASH_LENGTH], y[GMARK_CSS_COMPUTED_HASH_LENGTH];
  GLAY_Result r = value_hash(a, x, error);
  if (r == GLAY_OK && (r = value_hash(b, y, error)) == GLAY_OK) {
    *out = memcmp(x, y, sizeof x) == 0;
  }
  return r;
}

/* Whether what is directly in the box of style `box` has the styles it has in one of style `own`, the element's: `*same`. What is in that
   again then has them too. */
static GLAY_Result inherits_same(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * own, const GMARK_CSS_Computed_Style * box,
    bool * same, GLAY_Error * error) {
  static const GLAY_Pseudo kPseudo[] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_MARKER, GLAY_PSEUDO_FIRST_LINE, GLAY_PSEUDO_FIRST_LETTER};
  const size_t pseudos = sizeof kPseudo / sizeof kPseudo[0];
  const GLAY_StyledTree * t = c->tree;
  GMARK_CSS_Computed_Style * mixed = NULL;
  GMARK_CSS_Status st;
  GLAY_Node k = t->first_child(t->user, n);
  GLAY_Result r;
  *same = false;
  /* Its text: the inherited properties. */
  if ((st = gmark_css_computed_with_inherited(own, box, &mixed)) != GMARK_CSS_OK) {
    return st == GMARK_CSS_E_OOM ? glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory comparing styles", NULL)
        : glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not compare the styles of an element and its fragment box", "markup");
  }
  r = same_value(own, mixed, same, error);
  gmark_css_computed_free(mixed);
  /* Its elements and pseudo-elements, which may say `inherit` of any other. */
  for (size_t i = 0; r == GLAY_OK && *same && (i < pseudos || k); i++) {
    const GLAY_Pseudo pseudo = i < pseudos ? kPseudo[i] : GLAY_PSEUDO_NONE;
    const GLAY_Node of = i < pseudos ? n : k;
    GMARK_CSS_Computed_Style * now = NULL, * in = NULL;
    uint64_t v = 0;
    if (i >= pseudos) {
      k = t->next_sibling(t->user, k);
      if (t->kind(t->user, of) != GLAY_NODE_ELEMENT) {
        continue;
      }
    }
    if ((r = glay__gen_style(c, of, pseudo, &now, &v, error)) == GLAY_OK && now &&
        (r = c->tree->style_with_parents(c->tree->user, of, pseudo, box, NULL, &in, &v, error)) == GLAY_OK) {
      if (in) {
        r = same_value(now, in, same, error);
      }
      else {
        *same = false;
      }
    }
    gmark_css_computed_free(now);
    gmark_css_computed_free(in);
  }
  return r;
}

GLAY_Result glay__gen_fragment_check(GLAY_Context * c, GLAY_NamedFlow * f, GLAY_Node n, const GMARK_CSS_Computed_Style * box, GLAY_Error * error) {
  const size_t kept = sizeof f->checked / sizeof f->checked[0];
  unsigned char value[GMARK_CSS_COMPUTED_HASH_LENGTH];
  GMARK_CSS_Computed_Style * own = NULL;
  GMARK_CSS_Container_Info info;
  uint64_t v = 0;
  bool same = false;
  GLAY_Result r = value_hash(box, value, error);
  if (r != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < kept && i < f->check_count; i++) {
    if (memcmp(f->checked[i], value, sizeof value) == 0) {
      return GLAY_OK;
    }
  }
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &own, &v, error)) != GLAY_OK || (r = same_value(own, box, &same, error)) != GLAY_OK) {
    gmark_css_computed_free(own);
    return r;
  }
  same = same || !f->own; /* (what is in a named flow has another parent) */
  if (r == GLAY_OK && !same) {
    r = c->tree->style_with_parents ? inherits_same(c, n, own, box, &same, error)
                                    : glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "style_with_parents", "-", error);
  }
  gmark_css_computed_free(own);
  if (r == GLAY_OK && !same && c->tree->style_with_parents) {
    r = glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "a ::nth-fragment() whose style its contents inherit", "7.Z1b", error);
  }
  if (r == GLAY_OK && glay__line_clamp_container(&c->props, box)) {
    r = glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "a fragment box that clamps its lines", "7.Z1b", error);
  }
  if (r == GLAY_OK && ((gmark_css_container_info(box, &info) == GMARK_CSS_OK && info.types) || gmark_css_computed_position_option_count(box))) {
    r = glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "a fragment box that is a query container or has position options", "7.Z1b", error);
  }
  if (r == GLAY_OK) {
    memcpy(f->checked[f->check_count++ % kept], value, sizeof value);
  }
  return r;
}
