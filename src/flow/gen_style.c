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
 * The styles that boxes are made with. What asks the styled tree for one asks here (tools/check-styles.sh), so that there is one place
 * that says which style a node has where its boxes are: in a fragment box, what is there inherits from that box and has the rules for it
 * (CSS Overflow 5, "Styling inside fragments"; gen_within.h).
 */

#include "gen_internal.h"

#include <ghoti.io/layout/macros.h>

#include "gen_within.h"
#include "region.h"

#include <string.h>

/* ---- what is in a fragment box ---- */

/* A style known in one: `node`'s, or its pseudo-element's. */
typedef struct Known {
  GLAY_Node node; /* NULL: free */
  GLAY_Pseudo pseudo;
  GMARK_CSS_Computed_Style * style;
} Known;

struct GLAY_GenWithin {
  GLAY_Node element;
  uint64_t number;
  const GMARK_CSS_Computed_Style * box; /* a reference */
  GLAY_GenWithin * outer;               /* what the element is in itself */
  GLAY_GenWithin * next;                /* all there are, to free them */
  GLAY_Node details, summary;           /* the last `details` asked about, and its summary */
  Known * known;                        /* an open addressing table */
  size_t known_count, known_cap;
  size_t place_count;
  GLAY_InFragment places[];
};

GLAY_Result glay__gen_within_make(GLAY_Context * c, GLAY_Node element, uint64_t number, const GMARK_CSS_Computed_Style * box, GLAY_GenWithin ** out,
    GLAY_Error * error) {
  const size_t outside = c->within ? c->within->place_count : 0, own = number ? 1 : 0;
  GLAY_GenWithin * w = outside > (SIZE_MAX - sizeof *w) / sizeof *w->places - own ? NULL
      : (GLAY_GenWithin *)c->a->calloc_fn(c->a->ctx, 1, sizeof *w + (outside + own) * sizeof *w->places);
  if (!w) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a fragment box's style", NULL);
  }
  w->element = element;
  w->number = number;
  w->box = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(box));
  w->outer = c->within;
  w->place_count = outside + own;
  if (own) {
    w->places[0] = (GLAY_InFragment){element, number};
  }
  if (outside) {
    memcpy(&w->places[own], c->within->places, outside * sizeof *w->places);
  }
  w->next = c->regions.within;
  c->regions.within = w;
  *out = w;
  return GLAY_OK;
}

uint64_t glay__gen_within_number(const GLAY_GenWithin * w) {
  return w->number;
}

const GMARK_CSS_Computed_Style * glay__gen_within_box(const GLAY_GenWithin * w) {
  return w->box;
}

void glay__gen_within_free(const GLAY_Allocator * a, GLAY_GenWithin * w) {
  while (w) {
    GLAY_GenWithin * next = w->next;
    for (size_t i = 0; i < w->known_cap; i++) {
      gmark_css_computed_free(w->known[i].style);
    }
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(w->box));
    a->free_fn(a->ctx, w->known);
    a->free_fn(a->ctx, w);
    w = next;
  }
}

static Known * known_at(const GLAY_GenWithin * w, GLAY_Node n, GLAY_Pseudo pseudo) {
  uint64_t x = (uint64_t)(uintptr_t)n + (uint64_t)pseudo;
  if (!w->known_cap) {
    return NULL;
  }
  x ^= x >> 33;
  x *= UINT64_C(0xff51afd7ed558ccd);
  x ^= x >> 33;
  size_t j = (size_t)x & (w->known_cap - 1);
  while (w->known[j].node && (w->known[j].node != n || w->known[j].pseudo != pseudo)) {
    j = (j + 1) & (w->known_cap - 1);
  }
  return &w->known[j];
}

/* Keep `style`, whose reference is taken. */
static GLAY_Result known_add(GLAY_Context * c, GLAY_GenWithin * w, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  if ((w->known_count + 1) * 2 > w->known_cap) {
    GLAY_GenWithin more = *w;
    more.known_cap = w->known_cap ? w->known_cap * 2 : 16;
    if (!(more.known = (Known *)c->a->calloc_fn(c->a->ctx, more.known_cap, sizeof *more.known))) {
      gmark_css_computed_free(style);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the styles in a fragment box", NULL);
    }
    for (size_t i = 0; i < w->known_cap; i++) {
      if (w->known[i].node) {
        *known_at(&more, w->known[i].node, w->known[i].pseudo) = w->known[i];
      }
    }
    c->a->free_fn(c->a->ctx, w->known);
    w->known = more.known;
    w->known_cap = more.known_cap;
  }
  *known_at(w, n, pseudo) = (Known){n, pseudo, style};
  w->known_count++;
  return GLAY_OK;
}

/* The pseudo-element, or the element itself (NONE), that a pseudo-element inherits from. */
static GLAY_Pseudo pseudo_up(GLAY_Pseudo pseudo) {
  switch (pseudo) {
  case GLAY_PSEUDO_BEFORE_MARKER: return GLAY_PSEUDO_BEFORE;
  case GLAY_PSEUDO_AFTER_MARKER: return GLAY_PSEUDO_AFTER;
  case GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER: return GLAY_PSEUDO_DEFAULT_SUMMARY;
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_BEFORE;
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_AFTER;
  case GLAY_PSEUDO_COLUMN_SCROLL_MARKER: return GLAY_PSEUDO_COLUMN;
  case GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_COLUMN;
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE:
  case GLAY_PSEUDO_DETAILS_CONTENT_AFTER:
  case GLAY_PSEUDO_DETAILS_CONTENT_MARKER:
  case GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE:
  case GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_START:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_START:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_END:
  case GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END:
  case GLAY_PSEUDO_DETAILS_CONTENT_COLUMN: return GLAY_PSEUDO_DETAILS_CONTENT;
  default: return GLAY_PSEUDO_NONE;
  }
}

/* What `*n` (`*pseudo`) inherits from in the tree, in its place; NULL above the root. */
static void inherits_from(const GLAY_Context * c, GLAY_GenWithin * w, GLAY_Node * n, GLAY_Pseudo * pseudo) {
  const GLAY_Node of = *n;
  if (*pseudo != GLAY_PSEUDO_NONE) {
    *pseudo = pseudo_up(*pseudo);
    return;
  }
  *n = c->tree->parent(c->tree->user, of);
  if (*n && *n != w->details) {
    GLAY_Node summary = NULL;
    if (!glay__gen_details_of(c, *n, &summary)) {
      return;
    }
    w->details = *n;
    w->summary = summary;
  }
  if (*n && of != w->summary) {
    *pseudo = GLAY_PSEUDO_DETAILS_CONTENT;
  }
}

/* One style in `w`: with the rules for what is in its boxes, from `parent`, and with `first_line_parent` on a first line. */
static GLAY_Result styled(GLAY_Context * c, const GLAY_GenWithin * w, GLAY_Node n, GLAY_Pseudo pseudo, uint64_t index, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  c->parented = true;
  *out = NULL;
  *version = 0;
  return c->tree->style_in_fragments(c->tree->user, n, pseudo, index, w->places, w->place_count, parent, first_line_parent, out, version, error);
}

/* The style of `n` (`pseudo`) in `w`, in `*out` a reference that `w` holds; `*inside` false: it is not in its element. A node that has none
   (a pseudo-element without a style) gives NULL. */
static GLAY_Result style_in(GLAY_Context * c, GLAY_GenWithin * w, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style ** out, bool * inside,
    GLAY_Error * error) {
  /* Up to what is known or to the element itself, and down again. */
  Known few[16], * path = few;
  size_t count = 0, cap = sizeof few / sizeof few[0];
  const GMARK_CSS_Computed_Style * style = NULL;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  *inside = true;
  for (;;) {
    const Known * k;
    if (!n || (n == w->element && pseudo == GLAY_PSEUDO_NONE)) {
      *inside = n && count;
      style = w->box;
      break;
    }
    if ((k = known_at(w, n, pseudo)) != NULL && k->node) {
      style = k->style;
      break;
    }
    if (count == cap) {
      Known * grown = cap > SIZE_MAX / sizeof *grown / 2 ? NULL : (Known *)c->a->malloc_fn(c->a->ctx, cap * 2 * sizeof *grown);
      if (!grown) {
        r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory finding a style in a fragment box", NULL);
        break;
      }
      memcpy(grown, path, count * sizeof *grown);
      if (path != few) {
        c->a->free_fn(c->a->ctx, path);
      }
      path = grown;
      cap *= 2;
    }
    path[count++] = (Known){n, pseudo, NULL};
    inherits_from(c, w, &n, &pseudo);
  }
  while (r == GLAY_OK && *inside && count && style) {
    const Known * at = &path[--count];
    GMARK_CSS_Computed_Style * made = NULL;
    uint64_t version;
    if ((r = styled(c, w, at->node, at->pseudo, 0, style, NULL, &made, &version, error)) == GLAY_OK && made) {
      r = known_add(c, w, at->node, at->pseudo, made, error);
    }
    style = made;
  }
  if (path != few) {
    c->a->free_fn(c->a->ctx, path);
  }
  *out = r == GLAY_OK && *inside ? style : NULL;
  return r;
}

/* The innermost of what the walk is in that `n` (`pseudo`) is in, and its style there; NULL for none. */
static GLAY_Result within_find(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_GenWithin ** in, const GMARK_CSS_Computed_Style ** out,
    GLAY_Error * error) {
  *in = NULL;
  *out = NULL;
  for (GLAY_GenWithin * w = c->within; w; w = w->outer) {
    bool inside = false;
    const GLAY_Result r = style_in(c, w, n, pseudo, out, &inside, error);
    if (r != GLAY_OK || inside) {
      *in = w;
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result styles_equal(const GMARK_CSS_Computed_Style * a, const GMARK_CSS_Computed_Style * b, bool * out, GLAY_Error * error) {
  unsigned char x[GMARK_CSS_COMPUTED_HASH_LENGTH], y[GMARK_CSS_COMPUTED_HASH_LENGTH];
  if (!a || !b || a == b) {
    *out = a == b;
    return GLAY_OK;
  }
  if (gmark_css_computed_hash(a, x) != GMARK_CSS_OK || gmark_css_computed_hash(b, y) != GMARK_CSS_OK) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not hash a style", "markup");
  }
  *out = memcmp(x, y, sizeof x) == 0;
  return GLAY_OK;
}

GLAY_Result glay__gen_within_same(GLAY_Context * c, GLAY_GenWithin * a, GLAY_GenWithin * b, bool * same, GLAY_Error * error) {
  static const GLAY_Pseudo kPseudo[] = {GLAY_PSEUDO_BEFORE, GLAY_PSEUDO_AFTER, GLAY_PSEUDO_MARKER, GLAY_PSEUDO_FIRST_LINE, GLAY_PSEUDO_FIRST_LETTER,
      GLAY_PSEUDO_DEFAULT_SUMMARY, GLAY_PSEUDO_DETAILS_CONTENT};
  const size_t pseudos = sizeof kPseudo / sizeof kPseudo[0];
  const GLAY_StyledTree * t = c->tree;
  GMARK_CSS_Computed_Style * mixed = NULL;
  GMARK_CSS_Status st;
  GLAY_Node k = t->first_child(t->user, a->element);
  GLAY_Result r;
  /* Its text: the inherited properties. */
  if ((st = gmark_css_computed_with_inherited(a->box, b->box, &mixed)) != GMARK_CSS_OK) {
    return st == GMARK_CSS_E_OOM ? glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory comparing styles", NULL)
        : glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not compare the styles of two fragment boxes", "markup");
  }
  r = styles_equal(a->box, mixed, same, error);
  gmark_css_computed_free(mixed);
  /* Its elements and pseudo-elements, which may say `inherit` of any other. */
  for (size_t i = 0; r == GLAY_OK && *same && (i < pseudos || k); i++) {
    const GLAY_Pseudo pseudo = i < pseudos ? kPseudo[i] : GLAY_PSEUDO_NONE;
    const GLAY_Node of = i < pseudos ? a->element : k;
    const GMARK_CSS_Computed_Style * x = NULL, * y = NULL;
    bool inside;
    if (i >= pseudos) {
      k = t->next_sibling(t->user, k);
      if (t->kind(t->user, of) != GLAY_NODE_ELEMENT) {
        continue;
      }
    }
    if ((r = style_in(c, a, of, pseudo, &x, &inside, error)) == GLAY_OK && (r = style_in(c, b, of, pseudo, &y, &inside, error)) == GLAY_OK) {
      r = styles_equal(x, y, same, error);
    }
  }
  return r;
}

GLAY_GenWithin * glay__gen_within_of(const GLAY_Context * c, const GLAY_Box * box) {
  if (!c->regions.within) {
    return NULL;
  }
  while (box && !glay__box_flow_root(box)) {
    box = glay_box_parent(box);
  }
  return box ? glay__region_within(box) : NULL;
}

/* ---- the styles ---- */

GLAY_Result glay__gen_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    GLAY_Error * error) {
  if (c->within) {
    const GMARK_CSS_Computed_Style * style;
    GLAY_GenWithin * in;
    const GLAY_Result r = within_find(c, node, pseudo, &in, &style, error);
    if (r != GLAY_OK || in) {
      *version = 0;
      *out = style ? gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style)) : NULL;
      return r;
    }
  }
  if (c->marker_states && (pseudo == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER)) {
    return c->tree->state_style(c->tree->user, node, pseudo, c->marker_states, out, version, error);
  }
  return c->tree->style(c->tree->user, node, pseudo, out, version, error);
}

GLAY_Result glay__gen_style_at(GLAY_Context * c, const GLAY_Box * box, GLAY_Node node, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  GLAY_GenWithin * const was = c->within;
  c->within = glay__gen_within_of(c, box);
  const GLAY_Result r = glay__gen_style(c, node, pseudo, out, version, error);
  c->within = was;
  return r;
}

GLAY_Result glay__gen_parented_style(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, GLAY_Error * error) {
  GLAY_GenWithin * in = NULL;
  uint64_t v = 0;
  GLAY_Result r;
  *out = NULL;
  if (c->within) {
    /* (Where it is, and what it inherits from there, unless the caller says.) */
    const GMARK_CSS_Computed_Style * up;
    GLAY_Node from = node;
    GLAY_Pseudo of = pseudo;
    inherits_from(c, c->within, &from, &of);
    if ((r = within_find(c, from, of, &in, &up, error)) != GLAY_OK) {
      return r;
    }
    for (GLAY_GenWithin * w = in ? NULL : c->within; w && !in; w = w->outer) {
      if (from == w->element && of == GLAY_PSEUDO_NONE) {
        in = w;
        up = w->box;
      }
    }
    parent = parent ? parent : up;
  }
  r = in ? styled(c, in, node, pseudo, 0, parent, first_line_parent, out, &v, error)
         : c->tree->style_with_parents(c->tree->user, node, pseudo, parent, first_line_parent, out, &v, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!*out) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The styled tree gave no style made from parents to a box it styles", "style_with_parents");
  }
  c->parented = true;
  return GLAY_OK;
}

GLAY_Result glay__gen_fragment_style(GLAY_Context * c, GLAY_Node element, uint64_t number, GMARK_CSS_Computed_Style ** out, uint64_t * version,
    bool * inside, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * own = NULL;
  GLAY_GenWithin * in = NULL;
  GLAY_Result r = c->tree->fragment_style(c->tree->user, element, number, out, version, inside, error);
  if (r != GLAY_OK || !c->within || (r = within_find(c, element, GLAY_PSEUDO_NONE, &in, &own, error)) != GLAY_OK || !in) {
    return r;
  }
  /* It is in a fragment box itself: its style is another there. */
  GLAY_Node up = element;
  GLAY_Pseudo of = GLAY_PSEUDO_NONE;
  const GMARK_CSS_Computed_Style * parent;
  bool there;
  gmark_css_computed_free(*out);
  *out = NULL;
  inherits_from(c, in, &up, &of);
  if ((r = style_in(c, in, up, of, &parent, &there, error)) != GLAY_OK) {
    return r;
  }
  return styled(c, in, element, GLAY_PSEUDO_NONE, number, there ? parent : in->box, NULL, out, version, error);
}
