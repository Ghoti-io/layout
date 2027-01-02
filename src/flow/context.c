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
 * The layout context (context.h): box generation from the styled tree, the refusals it finds, the changes
 * the caller reports, and the entry into the run with each box's cached result (design.md §12).
 *
 * Its parts (gen_internal.h): gen_letter.c, gen_line.c, gen_marker.c and gen_scroll.c, what pseudo-elements generate, and
 * restyle.c, the changes the caller reports.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/font_metrics.h>
#include <ghoti.io/layout/ledger.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/refusal.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/markup/css/css_cascade.h>
#include <ghoti.io/markup/css/css_container.h>
#include <ghoti.io/markup/css/css_style.h>
#include <ghoti.io/markup/tree/tree_document.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "float_internal.h"
#include "gen_internal.h"
#include "region.h"
#include "scroll_state.h"
#include "wrap_flow.h"
#include "paint_internal.h"
#include "inline_internal.h"
#include "page_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- node to box ---- */

static size_t map_hash(GLAY_Node n, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)n;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

static void map_clear(const GLAY_Allocator * a, Map * m) {
  a->free_fn(a->ctx, m->slots);
  memset(m, 0, sizeof *m);
}

static bool map_put(const GLAY_Allocator * a, Map * m, GLAY_Node node, GLAY_Box * box) {
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 64;
    MapSlot * s = (MapSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
    if (!s) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].node) {
        size_t j = map_hash(m->slots[i].node, cap);
        while (s[j].node) {
          j = (j + 1) & (cap - 1);
        }
        s[j] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  {
    size_t j = map_hash(node, m->cap);
    while (m->slots[j].node && m->slots[j].node != node) {
      j = (j + 1) & (m->cap - 1);
    }
    if (!m->slots[j].node) {
      m->count++;
    }
    m->slots[j].node = node;
    m->slots[j].box = box;
  }
  return true;
}

void glay__gen_map_delete(Map * m, GLAY_Node node) {
  size_t j, mask = m->cap - 1;
  if (!m->cap) {
    return;
  }
  for (j = map_hash(node, m->cap); m->slots[j].node != node; j = (j + 1) & mask) {
    if (!m->slots[j].node) {
      return;
    }
  }
  /* What follows in the run moves back over the gap where its own place is not after it. */
  for (size_t k = (j + 1) & mask; m->slots[k].node; k = (k + 1) & mask) {
    if (((k - map_hash(m->slots[k].node, m->cap)) & mask) >= ((k - j) & mask)) {
      m->slots[j] = m->slots[k];
      j = k;
    }
  }
  memset(&m->slots[j], 0, sizeof m->slots[j]);
  m->count--;
}

GLAY_Box * glay__gen_map_get(const Map * m, GLAY_Node node) {
  if (!m->cap || !node) {
    return NULL;
  }
  for (size_t j = map_hash(node, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].node) {
      return NULL;
    }
    if (m->slots[j].node == node) {
      return m->slots[j].box;
    }
  }
}

/* Whether `pseudo` is a ::scroll-marker-group, a ::scroll-marker or a ::scroll-button(), an element's or a slot's. */
static bool scroll_pseudo(GLAY_Pseudo pseudo) {
  return (pseudo >= GLAY_PSEUDO_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END) ||
      (pseudo >= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP && pseudo <= GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END);
}

/* ---- a set of bits by node ---- */

void glay__gen_seen_clear(const GLAY_Allocator * a, Seen * m) {
  a->free_fn(a->ctx, m->slots);
  memset(m, 0, sizeof *m);
}

/* Take `node` out, closing the gap it leaves in its chain. */
void glay__gen_seen_delete(const GLAY_Allocator * a, Seen * m, GLAY_Node node) {
  size_t i, j;
  (void)a;
  if (!m->cap) {
    return;
  }
  for (i = map_hash(node, m->cap); m->slots[i].node != node; i = (i + 1) & (m->cap - 1)) {
    if (!m->slots[i].node) {
      return;
    }
  }
  for (j = (i + 1) & (m->cap - 1); m->slots[j].node; j = (j + 1) & (m->cap - 1)) {
    const size_t home = map_hash(m->slots[j].node, m->cap);
    /* Moved back where its home is not after the gap. */
    if (((j - home) & (m->cap - 1)) >= ((j - i) & (m->cap - 1))) {
      m->slots[i] = m->slots[j];
      i = j;
    }
  }
  m->slots[i].node = NULL;
  m->slots[i].bits = 0;
  m->count--;
}

unsigned glay__gen_seen_get(const Seen * m, GLAY_Node node) {
  if (!m->cap) {
    return 0;
  }
  for (size_t j = map_hash(node, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].node) {
      return 0;
    }
    if (m->slots[j].node == node) {
      return m->slots[j].bits;
    }
  }
}

bool glay__gen_seen_add(const GLAY_Allocator * a, Seen * m, GLAY_Node node, unsigned bits) {
  size_t j;
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 16;
    SeenSlot * s = (SeenSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
    if (!s) {
      return false;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].node) {
        size_t k = map_hash(m->slots[i].node, cap);
        while (s[k].node) {
          k = (k + 1) & (cap - 1);
        }
        s[k] = m->slots[i];
      }
    }
    a->free_fn(a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  j = map_hash(node, m->cap);
  while (m->slots[j].node && m->slots[j].node != node) {
    j = (j + 1) & (m->cap - 1);
  }
  if (!m->slots[j].node) {
    m->slots[j].node = node;
    m->count++;
  }
  m->slots[j].bits |= bits;
  return true;
}

/* ---- query containers' answers ---- */

/* The order of the answers: by node, then by box (the element's own first). */
static int cq_key(GLAY_Node an, GMARK_CSS_Container_Pseudo ap, GLAY_Node bn, GMARK_CSS_Container_Pseudo bp) {
  uintptr_t x = (uintptr_t)an, y = (uintptr_t)bn;
  if (x != y) {
    return x < y ? -1 : 1;
  }
  return (int)ap < (int)bp ? -1 : (int)ap > (int)bp;
}

static int cq_order(const void * a, const void * b) {
  const CQEntry * x = (const CQEntry *)a, * y = (const CQEntry *)b;
  return cq_key(x->node, x->pseudo, y->node, y->pseudo);
}

static const CQEntry * cq_find(const CQSnap * s, GLAY_Node node, GMARK_CSS_Container_Pseudo pseudo) {
  size_t lo = 0, hi = s->n;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    int k = cq_key(s->e[mid].node, s->e[mid].pseudo, node, pseudo);
    if (k == 0) {
      return &s->e[mid];
    }
    if (k < 0) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return NULL;
}

static bool cq_states_equal(const GMARK_CSS_Container_Scroll_State * a, const GMARK_CSS_Container_Scroll_State * b) {
  return a->sticky == b->sticky && a->scroll_container == b->scroll_container && a->snap_target == b->snap_target &&
         a->stuck == b->stuck && a->snapped == b->snapped && a->scrollable == b->scrollable && a->scrolled == b->scrolled;
}

static bool cq_anchored_equal(const GLAY_AnchoredOption * a, const GLAY_AnchoredOption * b) {
  return a->applied == b->applied && a->name == b->name && a->tactics == b->tactics &&
         !memcmp(a->tactic, b->tactic, a->tactics) && a->area == b->area &&
         (!a->area || (!memcmp(a->tracks.first, b->tracks.first, sizeof a->tracks.first) &&
                          !memcmp(a->tracks.last, b->tracks.last, sizeof a->tracks.last) &&
                          a->cb_flow.writing_mode == b->cb_flow.writing_mode && a->cb_flow.direction == b->cb_flow.direction &&
                          a->own.writing_mode == b->own.writing_mode && a->own.direction == b->own.direction));
}

/* What changed of a container between two answers: GMARK_CSS_CONTAINER_READ_* of the readers it makes stale. */
static uint32_t cq_changed(const CQEntry * a, const CQEntry * b) {
  uint32_t kinds = 0;
  if (!a || !b) {
    return GMARK_CSS_CONTAINER_READ_SIZE | GMARK_CSS_CONTAINER_READ_UNIT | GMARK_CSS_CONTAINER_READ_SCROLL_STATE |
           GMARK_CSS_CONTAINER_READ_ANCHORED;
  }
  if (a->has_box != b->has_box || (a->has_box && (a->width != b->width || a->height != b->height))) {
    kinds |= GMARK_CSS_CONTAINER_READ_SIZE | GMARK_CSS_CONTAINER_READ_UNIT;
  }
  if (a->has_state != b->has_state || (a->has_state && !cq_states_equal(&a->state, &b->state))) {
    kinds |= GMARK_CSS_CONTAINER_READ_SCROLL_STATE;
  }
  if (a->has_anchored != b->has_anchored || (a->has_anchored && !cq_anchored_equal(&a->anchored, &b->anchored))) {
    kinds |= GMARK_CSS_CONTAINER_READ_ANCHORED;
  }
  return kinds;
}

static bool cq_snaps_equal(const CQSnap * a, const CQSnap * b) {
  if (a->n != b->n) {
    return false;
  }
  for (size_t i = 0; i < a->n; i++) {
    if (a->e[i].node != b->e[i].node || a->e[i].pseudo != b->e[i].pseudo || cq_changed(&a->e[i], &b->e[i])) {
      return false;
    }
  }
  return true;
}

/* ---- the context ---- */

/* The container types whose containers answer from layout. */
#define CQ_TYPES                                                                                                        \
  (GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE | GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE |       \
      GMARK_CSS_CONTAINER_TYPE_ANCHORED)

/* The strict form's refusal of `feature` of `node`. */
static GLAY_Result fail_refused(GLAY_Error * error, GLAY_Node node, const char * feature) {
  (void)glay__gen_fail(error, GLAY_ERR_UNSUPPORTED, "The document uses a feature that is not supported yet", feature);
  if (error) {
    error->node = node;
  }
  return GLAY_ERR_UNSUPPORTED;
}

GLAY_ContextOptions glay_context_options_default(void) {
  GLAY_ContextOptions o;
  memset(&o, 0, sizeof o);
  o.size = sizeof o;
  o.strict = true;
  return o;
}

/* Every box's style is a reference box generation took; free them, then the tree. */
/* The source container queries read (styled.h): the answers the current styles are computed with. */
static bool cq_content_box(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Metrics * out) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e = cq_find(&c->cq_now, element, pseudo);
  if (!e || !e->has_box || !out) {
    return false;
  }
  out->width = e->width;
  out->height = e->height;
  return true;
}

static bool cq_scroll_state(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Scroll_State * out) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e = cq_find(&c->cq_now, element, pseudo);
  if (!e || !e->has_state || !out) {
    return false;
  }
  *out = e->state;
  return true;
}

static bool cq_anchored_fallback(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, const GMARK_CSS_String * value,
    bool * matches) {
  const GLAY_Context * c = (const GLAY_Context *)user;
  const CQEntry * e;
  GLAY_AnchoredOption none;
  if (!value || !matches) {
    return false;
  }
  /* Nothing laid out yet: no option is applied. */
  e = cq_find(&c->cq_now, element, pseudo);
  memset(&none, 0, sizeof none);
  *matches = glay__anchored_matches(e && e->has_anchored ? &e->anchored : &none, value->data, value->length);
  return true;
}

/* The context's one copy of a `@position-try` rule's name, so that answers can be kept and compared by address. */
static const char * cq_intern(GLAY_Context * c, const GMARK_CSS_String * name) {
  char * copy, ** grown;
  for (size_t i = 0; i < c->name_count; i++) {
    if (strlen(c->names[i]) == name->length && !memcmp(c->names[i], name->data, name->length)) {
      return c->names[i];
    }
  }
  copy = (char *)c->a->malloc_fn(c->a->ctx, name->length + 1);
  grown = copy ? (char **)c->a->realloc_fn(c->a->ctx, c->names, (c->name_count + 1) * sizeof *grown) : NULL;
  if (!grown) {
    c->a->free_fn(c->a->ctx, copy);
    return NULL;
  }
  memcpy(copy, name->data, name->length);
  copy[name->length] = 0;
  c->names = grown;
  c->names[c->name_count++] = copy;
  return copy;
}

/* The answer of an anchored container: which position option its box is laid out with. */
static bool cq_anchored_entry(GLAY_Context * c, const GLAY_Fragment * f, const GLAY_Box * b, CQEntry * e) {
  const GLAY_PositionState * st = glay__box_position_state(b);
  GMARK_CSS_String name = {NULL, 0};
  e->has_anchored = true;
  if (!st->has_options || !st->placed || st->option == GLAY_POSITION_OPTION_NONE) {
    return true;
  }
  e->anchored.cb_flow = st->containing_flow;
  e->anchored.own = *glay_fragment_flow(f);
  glay__anchored_entry(gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay__box_base_style(b),
                           c->props.position_try_fallbacks),
      st->option, &e->anchored, &name);
  return !name.length || (e->anchored.name = cq_intern(c, &name)) != NULL;
}

static bool cq_push(const GLAY_Allocator * a, CQSnap * s, const CQEntry * e) {
  if (s->n == s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 16;
    CQEntry * grown = (CQEntry *)a->realloc_fn(a->ctx, s->e, cap * sizeof *grown);
    if (!grown) {
      return false;
    }
    s->e = grown;
    s->cap = cap;
  }
  s->e[s->n++] = *e;
  return true;
}

/* A container's answer from its fragment: the content box of a size container's block container (in its own flow,
   given as width and height), and a scroll-state container's scroll state (CSS Conditional 5, 6.3) at the offsets the
   caller's scroll source gives (GLAY_ViewSource; without one, the initial scroll position). A scroll container is
   scrollable past an edge in an axis the user can scroll (`auto` or `scroll`; not `hidden`, 6.3.4: "does not match for
   a overflow: hidden container") where its scrolling area reaches past its scrollport there at the caller's offset: the
   area is its scrollport grown toward the end sides, and toward the block-start side by the overflow content alignment
   makes reachable (glay_fragment_scrolling_area()). `scrolled` is the
   caller's last relative scroll, and the axes it is snapped in, and so whether it is a snap target, the caller's snap
   choice (CSS Scroll Snap 2: a snap target is one "the user-agent has chosen to snap a given snap container to"). A
   sticky container is stuck to the edges it is shifted to stay inside (6.3.1; `stuck`, a physical GMARK_CSS_EDGE_*
   each), and one that is not sticky to none. The root element is no scroll container: its
   `overflow` goes to the viewport, and "the element from which the value is propagated must have a used value for
   overflow of visible" (CSS Overflow 3, 3.3), so "none of the values match" (CSS Conditional 5, 6.3.4) for it, whatever
   the viewport scrolls. */
static void cq_entry(const GLAY_Fragment * f, const GLAY_Box * b, const GLAY_Environment * env, uint32_t types,
    GMARK_CSS_Container_Pseudo pseudo, CQEntry * out) {
  GLAY_LogicalRect cb;
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const GLAY_ViewSource * src = env ? env->view : NULL;
  bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  memset(out, 0, sizeof *out);
  out->node = glay_box_node(b);
  out->pseudo = pseudo;
  if ((types & (GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE)) && glay__fragment_content(f, &cb)) {
    /* An inline-size container answers its inline axis only (CSS Conditional 5, 5.1): markup asks it nothing of its
       block size, which its contents decide, so that size is no answer and is given as 0, and a change of it makes
       nothing stale. */
    GLAY_Unit block = (types & GMARK_CSS_CONTAINER_TYPE_SIZE) ? cb.size.block_size : glay_unit_zero();
    /* Unscaled, as markup takes every length of a query (GMARK_CSS_Environment): the used size divided by the
       container's own effective zoom, its "unscaled value" (CSS Viewport 1), so that `cqw` is unscaled as `vw` is and
       the element using it multiplies it by its own zoom. */
    const double zoom = glay__used_zoom((const GMARK_CSS_Computed_Style *)glay_box_style(b));
    out->has_box = true;
    out->width = glay_unit_to_px(horizontal ? cb.size.inline_size : block) / zoom;
    out->height = glay_unit_to_px(horizontal ? block : cb.size.inline_size) / zoom;
  }
  if (types & GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE) {
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
    GLAY_ScrollRange range;
    out->has_state = true;
    if (sc && sc->scroll_container) {
      GLAY_ScrollState at;
      memset(&at, 0, sizeof at);
      at.size = sizeof at;
      if (!src || !src->state || src->size < offsetof(GLAY_ViewSource, state) + sizeof src->state ||
          !src->state(src->user, out->node, (int)glay_box_pseudo(b), &at)) {
        memset(&at, 0, sizeof at);
      }
      out->state.scroll_container = true;
      out->state.scrolled = at.scrolled & (GMARK_CSS_EDGE_TOP | GMARK_CSS_EDGE_RIGHT | GMARK_CSS_EDGE_BOTTOM | GMARK_CSS_EDGE_LEFT);
      if (glay_fragment_scroll_range(f, &range) && glay_fragment_scroll_position(f, &at, &at)) {
        const bool user[2] = {sc->inline_axis == GLAY_OVERFLOW_AUTO || sc->inline_axis == GLAY_OVERFLOW_SCROLL,
            sc->block_axis == GLAY_OVERFLOW_AUTO || sc->block_axis == GLAY_OVERFLOW_SCROLL};
        const GLAY_Unit least[2] = {range.inline_min, range.block_min}, most[2] = {range.inline_max, range.block_max};
        const GLAY_Unit offset[2] = {at.inline_offset, at.block_offset};
        for (int a = 0; a < 2; a++) {
          if (!user[a]) {
            continue;
          }
          if (glay_unit_cmp(offset[a], most[a]) < 0) {
            out->state.scrollable |= 1u << (unsigned)(a == 0 ? gmark_css_flow_inline_side(flow, true) : gmark_css_flow_block_side(flow, true));
          }
          if (glay_unit_cmp(offset[a], least[a]) > 0) {
            out->state.scrollable |= 1u << (unsigned)(a == 0 ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false));
          }
        }
      }
    }
    if (src && src->snapped && src->size >= offsetof(GLAY_ViewSource, snapped) + sizeof src->snapped) {
      out->state.snapped = src->snapped(src->user, out->node, (int)glay_box_pseudo(b)) & (GMARK_CSS_SNAP_AXIS_X | GMARK_CSS_SNAP_AXIS_Y);
      out->state.snap_target = out->state.snapped != 0;
    }
  }
}

/* Whether a box may be a query container: an element's own (its principal box), or a details' ::details-content
   (markup's GMARK_CSS_CONTAINER_DETAILS_CONTENT); no other pseudo-element is one. */
static bool cq_box(const GLAY_Box * b) {
  return glay_box_pseudo(b) == GLAY_PSEUDO_NONE || glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT;
}

/* A walk of a fragment tree on a stack of its own, so that a tree of any depth takes no more of the C stack than one
   fragment (design.md §1). In preorder: a fragment, then each child's subtree in order. */
typedef struct FragmentWalk {
  const GLAY_Fragment ** items;
  size_t n, cap;
} FragmentWalk;

static bool walk_children(const GLAY_Allocator * a, FragmentWalk * w, const GLAY_Fragment * f) {
  size_t count = glay_fragment_child_count(f);
  if (count > w->cap - w->n) {
    size_t cap = w->cap ? w->cap : 64;
    while (count > cap - w->n) {
      if (cap > SIZE_MAX / 2 / sizeof *w->items) {
        return false;
      }
      cap *= 2;
    }
    const GLAY_Fragment ** grown = (const GLAY_Fragment **)a->realloc_fn(a->ctx, w->items, cap * sizeof *grown);
    if (!grown) {
      return false;
    }
    w->items = grown;
    w->cap = cap;
  }
  for (size_t i = count; i-- > 0;) {
    w->items[w->n++] = glay_fragment_child(f, i);
  }
  return true;
}

bool glay__gen_each_fragment(GLAY_Context * c, const GLAY_Fragment * root, void (*visit)(GLAY_Context *, const GLAY_Fragment *)) {
  FragmentWalk w = {NULL, 0, 0};
  bool ok = true;
  for (const GLAY_Fragment * f = root; f && ok; f = w.n ? w.items[--w.n] : NULL) {
    visit(c, f);
    ok = walk_children(c->a, &w, f);
  }
  c->a->free_fn(c->a->ctx, w.items);
  return ok;
}

/* How far sticky positioning shifts fragments, at the scroll source's offsets. */
typedef struct CQShifts {
  GLAY_StickyShift * items;
  size_t count, cap;
} CQShifts;

/* Room for `count` more. */
static bool cq_shifts_room(GLAY_Context * c, CQShifts * out, size_t count) {
  if (out->count + count > out->cap) {
    size_t grown = out->cap ? out->cap * 2 : 16;
    GLAY_StickyShift * bigger;
    grown = grown < out->count + count ? out->count + count : grown;
    bigger = grown > SIZE_MAX / sizeof *bigger ? NULL
        : (GLAY_StickyShift *)c->a->realloc_fn(c->a->ctx, out->items, grown * sizeof *bigger);
    if (!bigger) {
      return false;
    }
    out->items = bigger;
    out->cap = grown;
  }
  return true;
}

/* Adds what the scroll container `f` shifts below it, where the caller has scrolled `node`'s box. */
static GLAY_Result cq_shifts(GLAY_Context * c, const GLAY_Fragment * f, const void * node, int pseudo,
    const GLAY_Environment * env, CQShifts * out, GLAY_Error * error) {
  const GLAY_ViewSource * src = env ? env->view : NULL;
  GLAY_ScrollState at;
  size_t count = 0;
  GLAY_Result r;
  memset(&at, 0, sizeof at);
  at.size = sizeof at;
  if ((r = glay_fragment_sticky_shifts(f, NULL, NULL, 0, &count, error)) != GLAY_OK || !count) {
    return r;
  }
  if (src && src->size >= offsetof(GLAY_ViewSource, state) + sizeof src->state && src->state && node &&
      !src->state(src->user, node, pseudo, &at)) {
    memset(&at, 0, sizeof at);
    at.size = sizeof at;
  }
  if (!cq_shifts_room(c, out, count)) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping sticky shifts", NULL);
  }
  r = glay_fragment_sticky_shifts(f, &at, out->items + out->count, count, &count, error);
  out->count += count;
  return r;
}

/* Adds what page `page` itself shifts. */
static GLAY_Result cq_page_shifts(GLAY_Context * c, const GLAY_LayoutResult * page, CQShifts * out, GLAY_Error * error) {
  size_t count = 0;
  GLAY_Result r = glay_page_sticky_shifts(page, NULL, 0, &count, error);
  if (r != GLAY_OK || !count) {
    return r;
  }
  if (!cq_shifts_room(c, out, count)) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping sticky shifts", NULL);
  }
  r = glay_page_sticky_shifts(page, out->items + out->count, count, &count, error);
  out->count += count;
  return r;
}

/* The edges a fragment is stuck to: those its shift keeps it inside. */
static uint32_t cq_stuck(const CQShifts * shifts, const GLAY_Fragment * f) {
  GLAY_Unit x = glay_unit_zero(), y = glay_unit_zero();
  bool clamped = false;
  uint32_t edges = 0;
  for (size_t i = 0; i < shifts->count; i++) {
    if (shifts->items[i].fragment == f) {
      x = glay_unit_add(x, shifts->items[i].x, &clamped);
      y = glay_unit_add(y, shifts->items[i].y, &clamped);
    }
  }
  if (glay_unit_cmp(x, glay_unit_zero())) {
    edges |= glay_unit_cmp(x, glay_unit_zero()) > 0 ? GMARK_CSS_EDGE_LEFT : GMARK_CSS_EDGE_RIGHT;
  }
  if (glay_unit_cmp(y, glay_unit_zero())) {
    edges |= glay_unit_cmp(y, glay_unit_zero()) > 0 ? GMARK_CSS_EDGE_TOP : GMARK_CSS_EDGE_BOTTOM;
  }
  return edges;
}

/* The answer of one fragment's box, where it is a container. */
static GLAY_Result cq_collect_one(GLAY_Context * c, const GLAY_Fragment * f, const GLAY_Environment * env,
    const CQShifts * shifts, CQSnap * out, GLAY_Error * error) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (glay_fragment_part(f) != GLAY_FRAGMENT_FIRST) {
    return GLAY_OK; /* a box in several fragmentainers has one answer, and its styles one size to be computed with: its first fragment's */
  }
  if (b && !glay_box_anonymous(b) && cq_box(b) && glay_box_node(b) && glay_box_style(b) && !glay__region_later(b)) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    GMARK_CSS_Container_Info info;
    uint32_t types;
    if (gmark_css_container_info(style, &info) != GMARK_CSS_OK) {
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not read a computed container-type", "container-type");
    }
    types = info.types & CQ_TYPES;
    /* A table and its internal boxes take no size containment (CSS Containment 2, 3.1), so their sizes follow their contents and they
       answer no size query (CSS Conditional 5, 5.1), as in both pinned browsers: an answer would depend on what was answered before. */
    const GLAY_TableBoxPart part = glay__box_table(b)->part;
    if (part != GLAY_TABLE_BOX_NONE && part != GLAY_TABLE_BOX_CAPTION) {
      types &= ~(uint32_t)(GMARK_CSS_CONTAINER_TYPE_SIZE | GMARK_CSS_CONTAINER_TYPE_INLINE_SIZE);
    }
    if (types) {
      CQEntry e;
      cq_entry(f, b, env, types,
          glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT ? GMARK_CSS_CONTAINER_DETAILS_CONTENT : GMARK_CSS_CONTAINER_NO_PSEUDO, &e);
      if (types & GMARK_CSS_CONTAINER_TYPE_SCROLL_STATE) {
        e.state.sticky = glay__position(&c->props, style) == GLAY_POSITION_STICKY;
        e.state.stuck = cq_stuck(shifts, f);
      }
      if (((types & GMARK_CSS_CONTAINER_TYPE_ANCHORED) && !cq_anchored_entry(c, f, b, &e)) || !cq_push(c->a, out, &e)) {
        return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a query container's answer", NULL);
      }
    }
  }
  return GLAY_OK;
}

/* The answers of the containers in a layout's fragments, or a page's, unsorted (cq_sort()). */
static GLAY_Result cq_collect(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, CQSnap * out, GLAY_Error * error) {
  FragmentWalk w = {NULL, 0, 0};
  CQShifts shifts = {NULL, 0, 0};
  const GLAY_Fragment * f = glay_layout_result_fragment(res), * const top = f;
  GLAY_Result r = cq_page_shifts(c, res, &shifts, error);
  while (r == GLAY_OK && f) {
    /* A scroll container before what is in it: its shifts are known where they are asked for. The top fragment is
       the initial containing block's, scrolled as the root element says. */
    const GLAY_Box * b = glay_fragment_box(f);
    if (glay_fragment_scroll(f)) {
      const void * node = b ? glay_box_node(b) : NULL;
      if (f == top && b && glay_box_first_child(b)) {
        node = glay_box_node(glay__box_root_element(b));
      }
      if ((r = cq_shifts(c, f, node, b && glay_box_pseudo(b) == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT
                   : GLAY_PSEUDO_NONE, env, &shifts, error)) != GLAY_OK) {
        break;
      }
    }
    if ((r = cq_collect_one(c, f, env, &shifts, out, error)) != GLAY_OK) {
      break;
    }
    if (!walk_children(c->a, &w, f)) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking the query containers' fragments", NULL);
      break;
    }
    f = w.n ? w.items[--w.n] : NULL;
  }
  c->a->free_fn(c->a->ctx, shifts.items);
  c->a->free_fn(c->a->ctx, w.items);
  return r;
}

/* Sort the answers by node, keeping one for each: an element has more than one here only as an inline box split across lines,
   whose answers are all alike (no content box, no scroll container). */
static void cq_sort(CQSnap * s) {
  size_t k = 0;
  if (s->n > 1) {
    qsort(s->e, s->n, sizeof *s->e, cq_order);
  }
  for (size_t i = 0; i < s->n; i++) {
    if (!k || s->e[k - 1].node != s->e[i].node || s->e[k - 1].pseudo != s->e[i].pseudo) {
      s->e[k++] = s->e[i];
    }
  }
  s->n = k;
}

/* Release the styles of box `top`, of the boxes in it, and of their line twins' (glay__box_line_twin()), which the
   context owns. */
void glay__gen_free_styles(GLAY_Box * top) {
  for (GLAY_Box * b = top; b;) {
    GLAY_Box * next = glay_box_first_child(b);
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_base_style(b)));
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_line_style(b)));
    if (glay__box_replaced(b)) {
      gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(glay__box_replaced(b)->content_style));
    }
    if (glay__box_line_twin(b)) {
      glay__gen_free_styles(glay__box_line_twin(b));
    }
    while (!next && b && b != top) {
      next = glay_box_next_sibling(b);
      b = glay_box_parent(b);
    }
    b = next;
  }
}

/* Forget box `top`, the boxes in it, and their line twins. */
static void forget_boxes(GLAY_Context * c, const GLAY_Box * top) {
  for (const GLAY_Box * b = top; b; b = glay__gen_next_in(b, top)) {
    glay__inline_forget(&c->inl, b);
    if (glay__box_line_twin(b)) {
      forget_boxes(c, glay__box_line_twin(b));
    }
  }
}

void glay__gen_tree_drop(GLAY_Context * c, GLAY_BoxTree * tree) {
  GLAY_Box * top = tree ? glay_box_tree_root(tree) : NULL;
  if (top) {
    forget_boxes(c, top);
    glay__gen_free_styles(top);
  }
  glay_box_tree_destroy(tree);
}

static void free_boxes(GLAY_Context * c) {
  GLAY_Box * b;
  glay__page_boxes_free(c);
  if (!c->boxes) {
    return;
  }
  b = glay_box_tree_root(c->boxes);
  if (b) {
    glay__gen_free_styles(b);
  }
  for (size_t i = 0; i < c->regions.flow_count; i++) {
    GLAY_Box * root;
    for (size_t k = 0; (root = glay__gen_flow_root(&c->regions.flows[i], k)) != NULL || k < c->regions.flows[i].tree_count; k++) {
      if (root) {
        glay__gen_free_styles(root);
      }
    }
  }
  glay__gen_regions_free(c->a, &c->regions);
  glay__column_notes_free(&c->column_notes);
  glay__page_names_free(c);
  {
    GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
    c->retired.layouts += n->layouts;
    c->retired.hits += n->hits;
    c->retired.measures += n->measures;
    c->retired.measure_hits += n->measure_hits;
    c->retired.boxes += n->boxes;
  }
  glay_box_tree_destroy(c->boxes);
  c->boxes = NULL;
  c->twin_count = 0;
  c->parented = false;
  c->within = NULL;
  c->walked_again = false;
  map_clear(c->a, &c->map);
  glay__inline_parts_clear(&c->inl);
  glay__inline_first_lines_clear(&c->inl);
  glay__inline_kept_clear(&c->inl);
  c->refusal_count = 0;
  glay__gen_seen_clear(c->a, &c->typo);
  c->typo_scroll = false;
  gmark_css_computed_free(c->fl_style);
  c->fl_style = NULL;
  glay__gen_table_clear(c);
  c->fl_punct = NULL;
  gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(c->viewport_data.style));
  c->viewport_data.style = NULL;
  c->viewport_data.source = NULL;
}

GLAY_Result glay_context_create(const GLAY_ContextOptions * options, GLAY_Context ** out, GLAY_Error * error) {
  GLAY_Context * c;
  const GLAY_Allocator * a;
  GLAY_Result r;
  if (!options || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A context needs options and somewhere to go", options ? "out" : "options");
  }
  if (options->size < offsetof(GLAY_ContextOptions, mode) + sizeof(options->mode)) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The options' size is smaller than the struct as first published", "size");
  }
  if (!options->tree) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A context needs a styled tree", "tree");
  }
  if (!options->registry) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A context needs the registry its styles are computed with", "registry");
  }
  if (!options->strict && !options->refused) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The reporting form needs a callback for its refusals", "refused");
  }
  if (options->size >= offsetof(GLAY_ContextOptions, math_extensions) + sizeof(options->math_extensions) &&
      (options->math_extensions & ~(GLAY_MATH_EXTENSION_MENCLOSE | GLAY_MATH_EXTENSION_SSTY | GLAY_MATH_EXTENSION_KERN |
                                       GLAY_MATH_EXTENSION_ELEMENTARY | GLAY_MATH_EXTENSION_LINEBREAK))) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "An extension of MathML that is not known is asked for", "math_extensions");
  }
  if ((int)options->mode < (int)GLAY_DOCUMENT_NO_QUIRKS || (int)options->mode > (int)GLAY_DOCUMENT_QUIRKS) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The document mode is outside the enumeration", "mode");
  }
  if ((r = glay_styled_tree_check(options->tree, error)) != GLAY_OK) {
    return r;
  }
  if (options->mode == GLAY_DOCUMENT_QUIRKS && !glay_styled_tree_has(options->tree, GLAY_STYLED_CB_HTML_NAME)) {
    return glay__gen_fail(error, GLAY_ERR_UNSUPPORTED, "Quirks mode's quirks name the html and body elements, and the tree cannot",
        "html_name");
  }
  a = options->allocator ? options->allocator : glay_allocator_default();
  c = (GLAY_Context *)a->calloc_fn(a->ctx, 1, sizeof *c);
  if (!c) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
  }
  c->a = a;
  c->tree = options->tree;
  c->registry = options->registry;
  c->strict = options->strict;
  c->mode = options->mode;
  c->refused = options->refused;
  c->refused_user = options->refused_user;
  c->metrics = options->size >= offsetof(GLAY_ContextOptions, font_metrics) + sizeof(options->font_metrics)
                   ? options->font_metrics
                   : NULL;
  if ((r = glay_limits_resolve(options->limits, &c->limits, error)) != GLAY_OK ||
      (r = glay__flow_props_init(&c->props, c->registry, error)) != GLAY_OK ||
      (r = glay_refusal_check_create(c->registry, a, &c->check, error)) != GLAY_OK) {
    a->free_fn(a->ctx, c);
    return r;
  }
  if ((r = glay__inline_env_init(&c->inl, c->registry, &c->props,
           options->size >= offsetof(GLAY_ContextOptions, fonts) + sizeof(options->fonts) ? options->fonts : NULL, &c->limits, a,
           error)) != GLAY_OK) {
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  /* The Quirks Mode Standard's line height quirks: in quirks and limited-quirks mode alike, as both name them. */
  c->inl.line_quirks = c->mode != GLAY_DOCUMENT_NO_QUIRKS;
  if (options->size >= offsetof(GLAY_ContextOptions, sa_break_user) + sizeof(options->sa_break_user)) {
    c->inl.sa_given = options->sa_break_at;
    c->inl.sa_given_user = options->sa_break_user;
  }
  c->inl.tree = c->tree;
  c->inl.context = c;
  c->langs.a = a;
  glay__lang_table_next(&c->langs);
  c->inl.langs = &c->langs;
  if (options->size >= offsetof(GLAY_ContextOptions, hyphenation_count) + sizeof(options->hyphenation_count) &&
      (r = glay__hyphenation_init(&c->inl.hyph, options->hyphenation, options->hyphenation_count, a, error)) != GLAY_OK) {
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  if ((r = glay__counters_create(a, &c->counters, error)) != GLAY_OK) {
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return r;
  }
  glay__counters_refs(c->counters, glay__page_ref, c);
  /* The inherited properties of the ledger's layout and inline entries: a restyle that changes one reaches the boxes
     of the element's descendants, which keep their own styles, so it rebuilds. */
  c->inherited = (GMARK_CSS_Property_Id *)a->calloc_fn(a->ctx, glay_property_ledger_count() + 1, sizeof *c->inherited);
  if (!c->inherited) {
    glay__counters_destroy(c->counters);
    glay__inline_env_free(&c->inl);
    glay_refusal_check_destroy(c->check);
    a->free_fn(a->ctx, c);
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
  }
  for (size_t i = 0; i < glay_property_ledger_count(); i++) {
    const GLAY_PropertyEntry * e = glay_property_ledger_at(i);
    GMARK_CSS_Property_Info info;
    GMARK_CSS_Property_Id id;
    if (e->alias_of || (e->role != GLAY_PROPERTY_LAYOUT && e->role != GLAY_PROPERTY_INLINE)) {
      continue;
    }
    id = gmark_css_registry_find_property(c->registry, e->name, strlen(e->name));
    if (id != GMARK_CSS_PROPERTY_NONE && gmark_css_registry_property_info(c->registry, id, &info) &&
        info.inherited == GMARK_CSS_INHERIT_YES) {
      c->inherited[c->inherited_count++] = id;
    }
  }
  for (int f = 0; f < 3; f++) {
    static const char * const names[3][3] = {
        {"block", "flow-root", "root"},
        {"block (the html element fills the viewport)", "flow-root (the html element fills the viewport)",
            "root (the html element fills the viewport)"},
        {"block (the body element fills the html element)", "flow-root (the body element fills the html element)",
            "root (the body element fills the html element)"},
    };
    for (int i = 0; i < 3; i++) {
      c->block_data[f][i].props = &c->props;
      c->block_data[f][i].inl = &c->inl;
      c->block_data[f][i].independent = i >= 1;
      c->block_data[f][i].principal = i == 2;
      c->block_data[f][i].quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
      c->block_data[f][i].fill = (GLAY_FillQuirk)f;
      c->block_data[f][i].viewport = &c->viewport_data;
      c->block_data[f][i].column_notes = &c->column_notes;
      c->block_modes[f][i].name = names[f][i];
      c->block_modes[f][i].step = glay__block_step;
      c->block_modes[f][i].release = glay__block_release;
      c->block_modes[f][i].ctx = &c->block_data[f][i];
      c->flex_data[f][i] = c->block_data[f][i];
      c->flex_data[f][i].independent = true;
      c->flex_data[f][i].flex = true;
      c->flex_modes[f][i] = c->block_modes[f][i];
      c->flex_modes[f][i].name = "flex";
      c->flex_modes[f][i].ctx = &c->flex_data[f][i];
      c->grid_data[f][i] = c->flex_data[f][i];
      c->grid_data[f][i].grid = true;
      c->grid_modes[f][i] = c->flex_modes[f][i];
      c->grid_modes[f][i].name = "grid";
      c->grid_modes[f][i].ctx = &c->grid_data[f][i];
    }
  }
  glay__table_modes_init(&c->table, &c->block_data[GLAY_FILL_NONE][1]);
  glay__math_modes_init(&c->math, &c->block_data[GLAY_FILL_NONE][1]);
  c->inl.atomic_table_mode = c->table.wrapper;
  c->inl.atomic_table_mode.name = "inline-table";
  c->inl.atomic_math_mode = c->math.line;
  glay__multicol_modes_init(&c->multicol, &c->block_data[GLAY_FILL_NONE][1]);
  c->column_notes.c = c;
  glay__frameset_modes_init(&c->frameset, &c->block_data[GLAY_FILL_NONE][1]);
  c->inl.atomic_frameset_mode = c->frameset.frameset;
  glay__page_modes_init(&c->page, &c->block_data[GLAY_FILL_NONE][1]);
  c->embedded_data = c->block_data[0][2];
  c->embedded_data.embedded = true;
  c->embedded_mode = c->block_modes[0][2];
  c->embedded_mode.name = "root in a fixed containing block";
  c->embedded_mode.ctx = &c->embedded_data;
  c->viewport_mode.name = "initial containing block";
  c->viewport_mode.step = glay__viewport_step;
  c->viewport_mode.release = glay__viewport_release;
  c->viewport_data.props = &c->props;
  c->viewport_data.inl = &c->inl;
  c->viewport_mode.ctx = &c->viewport_data;
  c->inl.atomic_data.viewport = &c->viewport_data;
  c->inl.atomic_flex_data.viewport = &c->viewport_data;
  c->inl.atomic_grid_data.viewport = &c->viewport_data;
  c->inl.atomic_data.quirks = c->inl.atomic_flex_data.quirks = c->inl.atomic_grid_data.quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
  c->anon_data.props = &c->props;
  c->anon_data.inl = &c->inl;
  c->anon_data.anonymous = true;
  c->anon_data.quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
  c->anon_mode.name = "anonymous block";
  c->anon_mode.step = glay__block_step;
  c->anon_mode.release = glay__block_release;
  c->anon_mode.ctx = &c->anon_data;
  c->run_data = c->anon_data;
  c->run_data.independent = true;
  c->run_mode = c->anon_mode;
  c->run_mode.ctx = &c->run_data;
  c->run_flex_data = c->run_data;
  c->run_flex_data.flex = true;
  c->run_flex_mode = c->run_mode;
  c->run_flex_mode.name = "anonymous flex";
  c->run_flex_mode.ctx = &c->run_flex_data;
  c->run_grid_data = c->run_flex_data;
  c->run_grid_data.grid = true;
  c->run_grid_mode = c->run_mode;
  c->run_grid_mode.name = "anonymous grid";
  c->run_grid_mode.ctx = &c->run_grid_data;
  c->marker_data.props = &c->props;
  c->marker_data.inl = &c->inl;
  c->marker_data.independent = true;
  c->marker_data.quirks = c->mode == GLAY_DOCUMENT_QUIRKS;
  c->marker_mode.name = "list marker (outside)";
  c->marker_mode.step = glay__block_step;
  c->marker_mode.release = glay__block_release;
  c->marker_mode.ctx = &c->marker_data;
  c->cq = glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINERS) &&
          glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINER_READS) &&
          glay_styled_tree_has(c->tree, GLAY_STYLED_CB_CONTAINER_STYLE);
  c->cq_source.size = sizeof c->cq_source;
  c->cq_source.user = c;
  c->cq_source.content_box = cq_content_box;
  c->cq_source.scroll_state = cq_scroll_state;
  c->cq_source.anchored_fallback = cq_anchored_fallback;
  c->rebuild = true;
  c->strict_diagnostics = options->size >= offsetof(GLAY_ContextOptions, strict_diagnostics) + sizeof(options->strict_diagnostics) &&
                          options->strict_diagnostics;
  c->inl.math_extensions = options->size >= offsetof(GLAY_ContextOptions, math_extensions) + sizeof(options->math_extensions) ? options->math_extensions : 0;
  c->inl.t.ssty = (c->inl.math_extensions & GLAY_MATH_EXTENSION_SSTY) != 0;
  c->lay_out_skipped = options->size >= offsetof(GLAY_ContextOptions, lay_out_skipped_contents) +
                                            sizeof(options->lay_out_skipped_contents) &&
                       options->lay_out_skipped_contents;
  c->restyles_reported = options->size >= offsetof(GLAY_ContextOptions, restyles_reported) + sizeof(options->restyles_reported) &&
                         options->restyles_reported;
  c->check_restyles = options->size >= offsetof(GLAY_ContextOptions, check_restyles) + sizeof(options->check_restyles) &&
                      options->check_restyles;
  c->release_pages = options->size >= offsetof(GLAY_ContextOptions, release_pages) + sizeof(options->release_pages) &&
                     options->release_pages;
  c->props.release_pages = c->release_pages;
  {
    const char * text = options->size >= offsetof(GLAY_ContextOptions, details_summary) + sizeof(options->details_summary) &&
                                options->details_summary
                            ? options->details_summary
                            : "Details";
    c->summary_length = strlen(text);
    c->summary_text = (char *)a->malloc_fn(a->ctx, c->summary_length + 1);
    if (!c->summary_text) {
      glay_context_destroy(c);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a context", NULL);
    }
    memcpy(c->summary_text, text, c->summary_length + 1);
  }
  *out = c;
  return GLAY_OK;
}

void glay_context_destroy(GLAY_Context * c) {
  if (!c) {
    return;
  }
  if (c->cq) {
    /* (The tree holds cq_source, which is freed with the context.) */
    bool restyled = false;
    (void)c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_GONE, &restyled, NULL);
  }
  glay__paint_kept_drop(&c->paint_kept);
  free_boxes(c);
  glay__gen_fragments_free(c->a, &c->fragments);
  c->a->free_fn(c->a->ctx, c->column_states);
  c->a->free_fn(c->a->ctx, c->column_pages);
  glay__gen_fragments_free(c->a, &c->marks[0]);
  glay__gen_fragments_free(c->a, &c->marks[1]);
  glay__gen_seen_clear(c->a, &c->typo);
  c->typo_scroll = false;
  glay__lang_table_free(&c->langs);
  glay__inline_env_free(&c->inl);
  glay_refusal_check_destroy(c->check);
  glay__counters_destroy(c->page_counters);
  glay__counters_destroy(c->counters);
  glay__counters_destroy(c->list_counters);
  c->a->free_fn(c->a->ctx, c->edited_at);
  c->a->free_fn(c->a->ctx, c->aside);
  c->a->free_fn(c->a->ctx, c->inherited);
  c->a->free_fn(c->a->ctx, c->note_starts);
  c->a->free_fn(c->a->ctx, c->snaps);
  c->a->free_fn(c->a->ctx, c->restyled);
  c->a->free_fn(c->a->ctx, c->listed);
  c->a->free_fn(c->a->ctx, c->top);
  c->a->free_fn(c->a->ctx, c->twin_blocks);
  glay__counters_destroy(c->name_counters);
  glay__page_refs_free(c);
  glay__page_uses_free(c);
  c->a->free_fn(c->a->ctx, c->runin);
  glay__gen_leads_drop(c);
  c->a->free_fn(c->a->ctx, c->leads);
  c->a->free_fn(c->a->ctx, (void *)c->runin_text);
  c->a->free_fn(c->a->ctx, c->runin_before);
  c->a->free_fn(c->a->ctx, c->frames);
  c->a->free_fn(c->a->ctx, c->scan);
  c->a->free_fn(c->a->ctx, c->spaces);
  c->a->free_fn(c->a->ctx, c->summary_text);
  c->a->free_fn(c->a->ctx, c->refusals);
  c->a->free_fn(c->a->ctx, c->reported);
  c->a->free_fn(c->a->ctx, c->cq_now.e);
  c->a->free_fn(c->a->ctx, c->cq_prev.e);
  c->a->free_fn(c->a->ctx, c->cq_next.e);
  c->a->free_fn(c->a->ctx, c->cq_found.e);
  c->a->free_fn(c->a->ctx, c->cq_before.e);
  c->a->free_fn(c->a->ctx, c->cq_given.e);
  c->a->free_fn(c->a->ctx, c->asked);
  c->a->free_fn(c->a->ctx, c->remember);
  c->a->free_fn(c->a->ctx, c->scrolls.items);
  c->a->free_fn(c->a->ctx, c->choices);
  for (size_t i = 0; i < c->name_count; i++) {
    c->a->free_fn(c->a->ctx, c->names[i]);
  }
  c->a->free_fn(c->a->ctx, c->names);
  c->a->free_fn(c->a->ctx, c);
}

GLAY_Result glay_context_font_for(GLAY_Context * c, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag language,
    GLAY_FontFor * out, GLAY_Error * error) {
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!c || !query || !out) {
    glay__error_set(error, GLAY_ERR_INVALID, "A face is asked of a context, for a query, into somewhere to go",
        !c ? "context" : !query ? "query" : "out");
    return GLAY_ERR_INVALID;
  }
  return glay__font_for(&c->inl.fonts_cache, query, codepoint, language, out, error);
}

GLAY_ContextStats glay_context_stats(const GLAY_Context * c) {
  GLAY_ContextStats s;
  memset(&s, 0, sizeof s);
  if (c) {
    s.box_builds = c->box_builds;
    s.list_builds = c->list_builds;
    s.layouts = c->retired.layouts;
    s.cache_hits = c->retired.hits;
    s.measures = c->retired.measures;
    s.measure_hits = c->retired.measure_hits;
    s.boxes = c->retired.boxes;
    s.sa_dictionaries = c->inl.sa_made;
    s.container_passes = c->cq_passes;
    s.float_steps = c->inl.float_steps;
    if (c->boxes) {
      const GLAY_BoxCounts * n = glay__box_tree_counts(c->boxes);
      s.layouts += n->layouts;
      s.cache_hits += n->hits;
      s.measures += n->measures;
      s.measure_hits += n->measure_hits;
      s.boxes += n->boxes;
    }
  }
  return s;
}

/* ---- refusals ---- */

/* The `feature` of a kept entry that is not a refusal but a diagnostic (GLAY_DIAG_MISSING_MEASURE), kept with them so
   that a change of the tree drops and finds it as it does them. Known by its address. */
static const char kMissingMeasure[] = "a replaced element nothing measured";

/* Keep one refusal or diagnostic of the box tree being made. */
static GLAY_Result keep(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  if (c->refusal_count == c->refusal_cap) {
    size_t cap = c->refusal_cap ? c->refusal_cap * 2 : 16;
    GLAY_Refusal * grown = (GLAY_Refusal *)c->a->realloc_fn(c->a->ctx, c->refusals, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a refusal", NULL);
    }
    c->refusals = grown;
    c->refusal_cap = cap;
  }
  c->refusals[c->refusal_count].node = node;
  c->refusals[c->refusal_count].pseudo = pseudo;
  c->refusals[c->refusal_count].feature = feature;
  c->refusals[c->refusal_count].step = step;
  c->refusal_count++;
  return GLAY_OK;
}

/* The first refusal kept, the diagnostics passed over; NULL with none. */
static const GLAY_Refusal * first_refusal(const GLAY_Context * c) {
  for (size_t i = 0; i < c->refusal_count; i++) {
    if (c->refusals[i].feature != kMissingMeasure) {
      return &c->refusals[i];
    }
  }
  return NULL;
}

GLAY_Result glay__gen_refuse(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step,
    GLAY_Error * error) {
  if (c->quiet) {
    return GLAY_OK;
  }
  if (c->strict && !c->cq) {
    return fail_refused(error, node, feature);
  }
  /* With container queries the strict form keeps it too: a style read before its containers' boxes were laid out may
     not be the style the layout ends with, so it fails on the first refusal of the box tree it ends with
     (glay_context_layout()). One found at two sites is kept twice, and reported once (report()). */
  return keep(c, node, pseudo, feature, step, error);
}

/* The hash of a refusal: its node and feature (FNV-1a), the feature by content, since two sites may name one feature in
   two copies of its text. Its pseudo-element is compared, not hashed. */
static size_t refusal_hash(const GLAY_Refusal * rf) {
  uint64_t h = 14695981039346656037u;
  uintptr_t node = (uintptr_t)rf->node;
  for (size_t i = 0; i < sizeof node; i++) {
    h = (h ^ (uint8_t)(node >> (8 * i))) * 1099511628211u;
  }
  for (const char * t = rf->feature; *t; t++) {
    h = (h ^ (uint8_t)*t) * 1099511628211u;
  }
  return (size_t)h;
}

/* Report refusal `rf` to the caller unless this layout has reported it already (GLAY_Context::reported): a refusal is
   one of its node, pseudo-element and feature (whose text names one step wherever it is found), which box generation, a
   container query and the layout may each find, and each box of a node (an atomic inline and its line twin, the parts
   of a split inline box) again. */
static GLAY_Result report(GLAY_Context * c, const GLAY_Refusal * rf, GLAY_Error * error) {
  size_t at;
  if ((c->reported_count + 1) * 2 > c->reported_cap) {
    size_t cap = c->reported_cap ? c->reported_cap * 2 : 64;
    GLAY_Refusal * grown;
    if (cap > SIZE_MAX / 2 / sizeof *grown ||
        !(grown = (GLAY_Refusal *)c->a->calloc_fn(c->a->ctx, cap, sizeof *grown))) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the refusals reported", NULL);
    }
    for (size_t i = 0; i < c->reported_cap; i++) {
      if (c->reported[i].feature) {
        for (at = refusal_hash(&c->reported[i]) & (cap - 1); grown[at].feature; at = (at + 1) & (cap - 1)) {
        }
        grown[at] = c->reported[i];
      }
    }
    c->a->free_fn(c->a->ctx, c->reported);
    c->reported = grown;
    c->reported_cap = cap;
  }
  for (at = refusal_hash(rf) & (c->reported_cap - 1); c->reported[at].feature; at = (at + 1) & (c->reported_cap - 1)) {
    const GLAY_Refusal * k = &c->reported[at];
    if (k->node == rf->node && k->pseudo == rf->pseudo && strcmp(k->feature, rf->feature) == 0) {
      return GLAY_OK;
    }
  }
  c->reported[at] = *rf;
  c->reported_count++;
  c->refused(c->refused_user, rf);
  return GLAY_OK;
}

typedef struct LedgerWalk {
  GLAY_Context * c;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  const GMARK_CSS_Computed_Style * style;
  const GMARK_CSS_Computed_Style * base; /* NULL, or a style whose values the refused ones must differ from */
  int roles; /* which roles it refuses: LEDGER_LAYOUT, LEDGER_INLINE */
  GLAY_Result status;
  GLAY_Error * error;
} LedgerWalk;

/* Whether a property places a box in its parent (CSS Positioned Layout 3, CSS 2 §9.5): none of them applies to the
   root of a layout in a fixed containing block, whose rectangle is its placement (SVG 2, 12.2: a `foreignObject`'s
   positioning rectangle). */
static bool places_in_parent(const char * name) {
  static const char * const names[] = {"position", "float", "clear", "top", "right", "bottom", "left",
      "inset-block-start", "inset-block-end", "inset-inline-start", "inset-inline-end"};
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    if (strcmp(name, names[i]) == 0) {
      return true;
    }
  }
  return false;
}

/* ---- the top layer (CSS Positioned Layout 4) ---- */

static int by_top_node(const void * a, const void * b) {
  uintptr_t x = (uintptr_t)((const TopElement *)a)->node, y = (uintptr_t)((const TopElement *)b)->node;
  return (x > y) - (x < y);
}

uint32_t glay__gen_top_index(const GLAY_Context * c, GLAY_Node n) {
  TopElement key = {n, 0};
  const TopElement * found = c->top_count
      ? (const TopElement *)bsearch(&key, c->top, c->top_count, sizeof *c->top, by_top_node)
      : NULL;
  return found ? found->index + 1 : 0;
}

/* The tree's top layer, read into the context. */
static GLAY_Result top_read(GLAY_Context * c, GLAY_Error * error) {
  c->top_count = 0;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_TOP_LAYER)) {
    return GLAY_OK;
  }
  for (size_t i = 0;; i++) {
    GLAY_Node n = c->tree->top_layer(c->tree->user, i);
    if (!n) {
      break;
    }
    if ((uint64_t)i >= c->limits.max_boxes || i >= UINT32_MAX / 4) {
      return glay__gen_fail(error, GLAY_ERR_LIMIT, "The top layer holds more elements than the box limit allows", "max_boxes");
    }
    if (c->top_count == c->top_cap) {
      size_t cap = c->top_cap ? c->top_cap * 2 : 8;
      TopElement * grown = (TopElement *)c->a->realloc_fn(c->a->ctx, c->top, cap * sizeof *grown);
      if (!grown) {
        return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory reading the top layer", NULL);
      }
      c->top = grown;
      c->top_cap = cap;
    }
    c->top[c->top_count].node = n;
    c->top[c->top_count].index = (uint32_t)i;
    c->top_count++;
  }
  if (c->top_count > 1) {
    qsort(c->top, c->top_count, sizeof *c->top, by_top_node);
  }
  for (size_t i = 1; i < c->top_count; i++) {
    if (c->top[i].node == c->top[i - 1].node) {
      return glay__gen_fail(error, GLAY_ERR_INVALID, "The top layer holds an element twice", "top_layer");
    }
  }
  return GLAY_OK;
}

/* Whether the top layer differs from what the boxes were made with. */
static bool top_changed(const GLAY_Context * c) {
  size_t i = 0;
  GLAY_Node n;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_TOP_LAYER)) {
    return false;
  }
  for (; (n = c->tree->top_layer(c->tree->user, i)) != NULL; i++) {
    if (i >= c->top_count || glay__gen_top_index(c, n) != i + 1) {
      return true;
    }
  }
  return i != c->top_count;
}

/* Whether element `n` of style `style` is rendered in the top layer: it is in it and its `overlay` is `auto`. Its
   index from 1, else 0. */
static uint32_t top_rendered(const GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style) {
  uint32_t at = glay__gen_top_index(c, n);
  return at && glay__is_keyword(gmark_css_computed_root(style, c->props.overlay), "auto") ? at : 0;
}

/* Whether `value` of `float` is one of CSS 2's or CSS Logical 1's, which put a box beside the lines; the others but `none`
   are CSS Page Floats 3's. */
static bool floats_beside(const GMARK_CSS_Value * value) {
  static const GMARK_CSS_Flow flow; /* (which side it is does not matter here) */
  GLAY_ExclusionSide side;
  return glay__float_side(value, &flow, &side);
}

/* A ledger refusal of a layout property, or of an inline one: an inline property is read where a style is set in an
   inline formatting context (a block container with inline content, an inline box, text), so a block box with no
   inline content reads none of them. */
static bool ledger_refused(void * user, const GLAY_PropertyEntry * e) {
  LedgerWalk * w = (LedgerWalk *)user;
  if (!((e->role == GLAY_PROPERTY_LAYOUT && (w->roles & LEDGER_LAYOUT)) ||
          (e->role == GLAY_PROPERTY_INLINE && (w->roles & LEDGER_INLINE)))) {
    return true;
  }
  if (w->c->embedded && w->pseudo == GLAY_PSEUDO_NONE && w->node == w->c->tree->root(w->c->tree->user) &&
      places_in_parent(e->name)) {
    return true; /* an embedded root is placed by the rectangle it is given, not by these */
  }
  if (strcmp(e->name, "float") == 0 || strcmp(e->name, "clear") == 0) {
    return true; /* `float` is read where the box is made (element_in()): the layout that would place the float refuses it. Every value of
                    `clear` is built (glay__clear_sides(), and a page float's closes()) */
  }
  if (w->base) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(w->c->registry, e->name, strlen(e->name));
    if (id == GMARK_CSS_PROPERTY_NONE || glay__gen_values_equal(gmark_css_computed_root(w->style, id), gmark_css_computed_root(w->base, id))) {
      return true; /* the originating element's own value, refused (or not) where it is */
    }
  }
  w->status = glay__gen_refuse(w->c, w->node, w->pseudo, e->name, e->steps, w->error);
  return w->status == GLAY_OK;
}

static GLAY_Result ledger_over(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Computed_Style * base, int roles, GLAY_Error * error) {
  LedgerWalk w;
  GLAY_Result r;
  w.c = c;
  w.node = node;
  w.pseudo = pseudo;
  w.style = style;
  w.base = base;
  w.roles = roles;
  w.status = GLAY_OK;
  w.error = error;
  if ((r = glay_refusal_check_style(c->check, style, ledger_refused, &w, NULL, error)) != GLAY_OK) {
    return r;
  }
  return w.status;
}

GLAY_Result glay__gen_ledger(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, int roles,
    GLAY_Error * error) {
  c->props.line_grids = c->props.line_grids || glay__line_grid_used(&c->props, style);
  return ledger_over(c, node, pseudo, style, NULL, roles, error);
}

GLAY_Result glay__gen_inline_refuse(void * user, const char * feature, const char * step, GLAY_Error * error) {
  InlineRefusal * ir = (InlineRefusal *)user;
  return glay__gen_refuse(ir->c, ir->node, ir->pseudo, feature, step, error);
}

GLAY_Lang glay__gen_node_lang(const GLAY_Context * c, GLAY_Node node) {
  return glay__lang_of(c->inl.langs, c->tree, node);
}

/* The patterns for the language of the element `node` whose style is `style`, which its text is hyphenated with under
   `hyphens: auto` (each span by its own language's, inline.c, hyphenators_make()): refused, step `-`, where none were
   given for it. */
static GLAY_Result hyphens_check(GLAY_Context * c, GLAY_Node node, const GMARK_CSS_Computed_Style * style, InlineRefusal * ir,
    GLAY_Error * error) {
  if (!node) {
    return GLAY_OK;
  }
  return glay__text_check_hyphens(&c->inl.t, &c->inl.hyph, style, glay__gen_node_lang(c, node), glay__gen_inline_refuse, ir, error);
}

GLAY_Result glay__gen_container_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, bool * settable, GLAY_Error * error) {
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  *settable = false;
  if ((r = glay__inline_check_container(&c->inl, style, flow, glay__gen_inline_refuse, &ir, settable, error)) != GLAY_OK || !*settable) {
    return r;
  }
  if ((r = glay__inline_check_text_box(&c->inl, style, glay__gen_inline_refuse, &ir, error)) != GLAY_OK ||
      (r = hyphens_check(c, node, style, &ir, error)) != GLAY_OK) {
    return r;
  }
  return glay__gen_ledger(c, node, pseudo, style, LEDGER_INLINE, error);
}

/* ---- box generation ---- */

GMARK_CSS_Flow glay__gen_box_flow(const GLAY_Context * c, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  if (glay__box_principal(box) || (parent && glay_box_anonymous(parent) && !glay_box_parent(parent))) {
    return c->icb_flow;
  }
  if (glay_box_anonymous(box) && parent) {
    return glay__gen_box_flow(c, parent); /* an anonymous block box's is its parent's */
  }
  return gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(box));
}

GLAY_Result glay__gen_inline_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * parent_flow, const Place * place, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  GLAY_Result r;
  *ok = false;
  (void)parent_flow; /* one of another writing mode is an inline-block, which markup computes (glay__gen_element()) */
  if (!place || !place->container) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup computed an inline display on the root, where it is block", "display");
  }
  if (place->block != SIZE_MAX && !c->quiet) {
    if ((r = glay__gen_ensure_ifc(c, place->block, &settable, error)) != GLAY_OK || !settable) {
      return r; /* the block container's inline content is refused, this box with it */
    }
  }
  if (c->quiet) {
    *ok = true;
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = n;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_style(&c->inl, style, glay__gen_inline_refuse, &ir, &settable, error)) != GLAY_OK || !settable) {
    return r;
  }
  if ((r = hyphens_check(c, n, style, &ir, error)) != GLAY_OK ||
      (r = glay__gen_ledger(c, n, pseudo, style, LEDGER_LAYOUT | LEDGER_INLINE, error)) != GLAY_OK) {
    return r;
  }
  *ok = true;
  return GLAY_OK;
}

/* An atomic inline: it is set as one object in the inline formatting context of `place`, and is a block formatting
   context root for its own content. */
static GLAY_Result atomic_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const Place * place, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  bool settable = false;
  GLAY_Result r;
  *ok = false;
  if (!place || !place->container) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup computed an inline display on the root, where it is block", "display");
  }
  if (place->block != SIZE_MAX && !c->quiet) {
    if ((r = glay__gen_ensure_ifc(c, place->block, &settable, error)) != GLAY_OK || !settable) {
      return r; /* the block container's inline content is refused, this box with it */
    }
  }
  if (c->quiet) {
    *ok = true;
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = n;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_atomic(&c->inl, place->container, place->parent, place->shifted, style, glay__gen_inline_refuse, &ir,
           error)) != GLAY_OK) {
    return r;
  }
  *ok = true;
  return GLAY_OK;
}

bool glay__gen_scrolls_here(const GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style) {
  return style && !(n && n == c->viewport_data.source) && glay__overflow_scrolls(&c->props, style);
}

/* The view source's answers (GLAY_ViewSource): a callback the struct stops before, or NULL, answers as its "NULL:" says. */
static bool view_relevant(const GLAY_ViewSource * v, GLAY_Node n, GLAY_Pseudo pseudo) {
  return v && v->size >= offsetof(GLAY_ViewSource, relevant) + sizeof v->relevant && v->relevant &&
      v->relevant(v->user, n, (int)pseudo);
}

/* The size is the caller's, in CSS px, as it was given to it (remember_size()): it outlives a change of the ratio. */
static bool view_remembered(const GLAY_Context * c, GLAY_Node n, GLAY_Unit * width, GLAY_Unit * height) {
  const GLAY_ViewSource * v = c->view;
  *width = *height = glay_unit_zero();
  if (v && v->size >= offsetof(GLAY_ViewSource, remembered) + sizeof v->remembered && v->remembered &&
      v->remembered(v->user, n, width, height)) {
    *width = glay__device(glay_unit_max_of(*width, glay_unit_zero()), c->dpr);
    *height = glay__device(glay_unit_max_of(*height, glay_unit_zero()), c->dpr);
    return true;
  }
  *width = *height = glay_unit_zero();
  return false;
}

/* Keep a question box generation asked the view source, while it is generating the boxes. */
static GLAY_Result view_note(GLAY_Context * c, const ViewAsk * q, GLAY_Error * error) {
  if (!c->asking) {
    return GLAY_OK;
  }
  if (c->asked_n == c->asked_cap) {
    size_t cap = c->asked_cap ? c->asked_cap * 2 : 16;
    ViewAsk * grown = (ViewAsk *)c->a->realloc_fn(c->a->ctx, c->asked, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping what the view source answered", NULL);
    }
    c->asked = grown;
    c->asked_cap = cap;
  }
  c->asked[c->asked_n++] = *q;
  return GLAY_OK;
}

/* Whether the view source answers a question box generation asked differently now. */
static bool view_changed(const GLAY_Context * c) {
  for (size_t i = 0; i < c->asked_n; i++) {
    const ViewAsk * q = &c->asked[i];
    if (q->remembered) {
      GLAY_Unit w, h;
      bool has = view_remembered(c, q->node, &w, &h);
      if (has != q->answer || glay_unit_cmp(w, q->width) != 0 || glay_unit_cmp(h, q->height) != 0) {
        return true;
      }
    }
    else if (view_relevant(c->view, q->node, q->pseudo) != q->answer) {
      return true;
    }
  }
  return false;
}

/* `contain` and `content-visibility` (CSS Containment 2) on a box they apply to: a block container, an atomic inline or a
   replaced element (`replaced`). Layout and paint containment make the box independent (`*independent`, 3.1 and 3.3);
   size containment is the block mode's and the replaced sizing's. The box skips its contents (`*skip`) for
   `content-visibility: hidden`, and for `auto` while the view source says it is not relevant to the user (4.1: its
   "currently relevant to the user" flag is "initially false"), which gives it size containment too; then its
   `contain-intrinsic-*: auto` read the element's last remembered size, which the view source keeps (CSS Sizing 4,
   5.2.2; a pseudo-element, which no ResizeObserver can observe, has none). `*skips`: it has contents to skip, which
   generate no boxes (a ::before's or ::after's are its generated content; a replaced element's is its image, which the
   replaced sizing skips). The containing block that layout and paint containment make for fixed and absolute
   descendants is glay__oof_contains()'s. */
static GLAY_Result containment_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    bool replaced, bool * independent, bool * skips, GLAY_BoxSkip * skip, bool * style_contain, GLAY_Error * error) {
  GLAY_Containment k;
  GLAY_Result r;
  *independent = *skips = *style_contain = false;
  memset(skip, 0, sizeof *skip);
  glay__containment_read(&c->props, style, &k);
  if (!k.any) {
    return GLAY_OK;
  }
  skip->skipping = k.skips;
  if (k.cv_auto) {
    ViewAsk q;
    memset(&q, 0, sizeof q);
    q.node = n;
    q.pseudo = pseudo;
    q.answer = view_relevant(c->view, n, pseudo);
    if ((r = view_note(c, &q, error)) != GLAY_OK) {
      return r;
    }
    skip->skipping = !q.answer;
  }
  if (skip->skipping && pseudo == GLAY_PSEUDO_NONE) {
    bool any = false;
    for (int w = 0; w < 2; w++) {
      GLAY_Unit ignored;
      bool remembered = false, clamped = false;
      if ((r = glay__contain_intrinsic(&c->props, style, w == 0, &ignored, &remembered, &clamped, error)) != GLAY_OK) {
        return r;
      }
      any = any || remembered;
    }
    if (any) {
      ViewAsk q;
      memset(&q, 0, sizeof q);
      q.node = n;
      q.pseudo = pseudo;
      q.remembered = true;
      q.answer = view_remembered(c, n, &q.width, &q.height);
      if ((r = view_note(c, &q, error)) != GLAY_OK) {
        return r;
      }
      skip->remembered = q.answer;
      skip->width = q.width;
      skip->height = q.height;
    }
  }
  /* CSS Conditional 5, 5.1: a size query container "establishes an independent formatting context". On a replaced
     element `container-type` gives that and its containment, which replaced sizing applies; its box is no container any
     style layout lays out can query, since a replaced element's children make no boxes (CSS Display 3, 2.2: its content
     is outside CSS's formatting model) and it has no ::before, ::after or ::marker box (glay__replaced_*). */
  *independent = k.layout || k.paint || k.query;
  *skips = skip->skipping && !replaced && !c->lay_out_skipped;
  /* Style containment scopes what is inside the element (CSS Containment 2, 3.4: "the effects of the property on that
     element are unaffected by scoping"). Inside a ::before or ::after is only its generated content, whose counter() and
     quotation marks are the pseudo-element's own `content` and so unaffected, and its ::marker, whose counter
     properties do not apply (CSS Lists 3, 3.1.1): it changes nothing there. */
  *style_contain = k.style && pseudo == GLAY_PSEUDO_NONE;
  return GLAY_OK;
}

/* Transforms on a transformable box (CSS Transforms 1, 3: a block-level or atomic inline-level box; an inline box takes
   none). Its matrix is the block mode's (transform.c), and it extends its parent's scrollable overflow; the containing
   block it makes for fixed and absolute descendants is glay__oof_contains()'s, its stacking context paint.c's, and its
   painting 5b's. An
   `offset-path` (Motion Path 1) is laid out (motion.c), a `url()` with the geometry the styled tree's `url_shape` gives;
   without it, a `url()` is refused and laid out as `none`. A 3D rendering context (`transform-style: preserve-3d`) is the block mode's and
   fragment.c's. */
static GLAY_Result transform_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  GLAY_Result r;
  if (glay__motion_url(&c->props, style) && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_URL_SHAPE) &&
      (r = glay__gen_refuse(c, n, pseudo, "offset-path: url() in a styled tree without url_shape", "-", error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* `overflow` (CSS Overflow 3, 3): a value other than `visible` or `clip` in either axis makes a block container a scroll
   container (`*scroll`), which establishes an independent formatting context; `clip` clips without one. The element
   whose values went to the viewport (CSS Overflow 3, 3.3) has a used `visible`. An inline box's is not read: `overflow`
   does not apply to it. */
static void overflow_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, bool * scroll) {
  *scroll = !(pseudo == GLAY_PSEUDO_NONE && n == c->viewport_data.source) && glay__overflow_scrolls(&c->props, style);
}

/* The font-relative units whose metric markup assumed in making a value of `style` (n's, or its pseudo-element's):
   each refused, step `-` (the caller's fonts decide it). markup marks the value, so a style that inherits or reads it
   is refused as well, and a style that stops using it is not. A failure the callbacks kept fails the layout. */
static GLAY_Result metrics_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  uint32_t marks;
  GLAY_Result r;
  if (c->metrics && (r = glay_font_metrics_status(c->metrics, error)) != GLAY_OK) {
    return r;
  }
  marks = gmark_css_computed_assumed_any(style);
  for (uint32_t bit = 1; marks; bit <<= 1) {
    const char * feature;
    if (!(marks & bit)) {
      continue;
    }
    marks &= ~bit;
    if (!(feature = glay_font_metric_feature(bit))) {
      feature = "a font-relative unit without the font's metric"; /* a mark newer than this build */
    }
    if ((r = glay__gen_refuse(c, n, pseudo, feature, "-", error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* What an element, or one of its pseudo-elements, generates, with its refusals: the one predicate both the build and a
   restyle use. `parent_flow` is the used flow of the box its box would go into (NULL for the root); `place` says
   whose inline content an inline box would be. */
/* Whether an element is the HTML element of a local name (the tree's `html_name`; a tree without it has no HTML elements). */
static const GLAY_RegionElement * flowed(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo);
static bool elsewhere_goes(const GLAY_Context * c, GLAY_Node n);
static bool html_named(const GLAY_Context * c, GLAY_Node n, const char * name) {
  const char * got;
  return glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_NAME) && (got = c->tree->html_name(c->tree->user, n)) != NULL &&
         strcmp(got, name) == 0;
}

bool glay__gen_html_named(const GLAY_Context * c, GLAY_Node n, const char * name) {
  return html_named(c, n, name);
}

/* Whether an element is SVG's `svg` (the tree's `element_name`; a tree without it has none). */
static bool svg_root_element(const GLAY_Context * c, GLAY_Node n) {
  const char * ns = NULL, * name;
  return glay_styled_tree_has(c->tree, GLAY_STYLED_CB_ELEMENT_NAME) &&
         (name = c->tree->element_name(c->tree->user, n, &ns)) != NULL && ns && strcmp(ns, GMARK_TREE_NS_SVG) == 0 &&
         strcmp(name, "svg") == 0;
}

static GLAY_Result rendered_legend(GLAY_Context * c, GLAY_Node n, bool * is, GLAY_Error * error);

/* `container-type` and `container-name` (CSS Conditional 5, 5.1 and 5.2) on any element: what makes a query container
   is markup's to read, and its box's containment is the box's (containment_check()). A tree without the container
   callbacks cannot be given the boxes, so a query container in one is refused (step `-`: the caller decides what its
   styles answer). */
static GLAY_Result query_container_check(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  GMARK_CSS_Container_Info info;
  GLAY_Result r;
  if (gmark_css_container_info(style, &info) != GMARK_CSS_OK) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup could not read a computed container-type", "container-type");
  }
  if (!c->cq && (info.types & CQ_TYPES) &&
      (r = glay__gen_refuse(c, n, pseudo, "container-type in a styled tree without the container callbacks", "-", error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_take_replaced(const GLAY_Replaced * given,
    bool anonymous, GLAY_BoxReplaced * out, GLAY_Error * error) {
  GLAY_Result r = glay_replaced_check(given, error);
  if (r != GLAY_OK) {
    return r;
  }
  memset(out, 0, sizeof *out);
  glay__replaced_read(given, &out->content);
  out->anonymous = anonymous;
  out->default_width = glay_unit_from_px_int(300, NULL);
  out->default_height = glay_unit_from_px_int(150, NULL);
  return GLAY_OK;
}

/* Whether element `n` (or its pseudo-element) is replaced, and what its content measures (`out->rep`): its `content` one
   image (CSS Generated Content 3, 2, which the styled tree's `image` measures: an invalid image makes a natural size of 0
   by 0, the first of the section's suggestions for what it leaves undefined), or, for an element, the caller's
   `replaced`. A devolvable widget whose `appearance` is `none` is not (CSS UI 4, 7.1), nor an `img` the caller says
   represents text (the HTML Standard's rendering, "Images"). */
static GLAY_Result replaced_of(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GLAY_DisplayRead * display, Made * out, bool * replaced, GLAY_Error * error) {
  /* `display: contents` leaves nothing to replace: of an element whose `content` is an image the contents are shown (the CSS Working
     Group's resolution on CSS Display 3, Appendix B, w3c/csswg-drafts issue 14102, which leaves `none` to the elements it lists). */
  const GMARK_CSS_Value * image =
      glay__pseudo_marker(pseudo) || display->kind == GLAY_DISPLAY_CONTENTS ? NULL : glay__content_replacement(&c->props, style);
  GLAY_Replaced m;
  GLAY_Result r;
  *replaced = false;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  if (image) {
    bool valid = true;
    if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_IMAGE)) {
      /* Only the caller can say what the image measures. On an element it is refused here, and `content` reads as its
         initial value, which has no effect; a pseudo-element's content is refused as its other images are (counters.c). */
      if (pseudo == GLAY_PSEUDO_NONE &&
          (r = glay__gen_refuse(c, n, pseudo, "content: an image, with no image callback in the styled tree", "-", error)) != GLAY_OK) {
        return r;
      }
    }
    else {
      if ((r = c->tree->image(c->tree->user, n, pseudo, image, &valid, &m, error)) != GLAY_OK) {
        return r;
      }
      if (!valid) {
        memset(&m, 0, sizeof m);
        m.size = sizeof m;
        m.has_natural_width = m.has_natural_height = true;
      }
      *replaced = true;
    }
  }
  else if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_REPLACED) && !out->html.represents_text) {
    if ((r = c->tree->replaced(c->tree->user, n, replaced, &m, error)) != GLAY_OK) {
      return r;
    }
    if (*replaced) {
      GLAY_Replaced whole;
      glay__replaced_read(&m, &whole);
      if (whole.devolvable && glay__appearance_devolves(&c->props, style)) {
        *replaced = false;
      }
    }
  }
  /* An element that is replaced whatever its content (the HTML Standard's rendering, "Replaced elements", and an SVG
     `svg`), with no
     way given to measure it: laid out as one with no natural size, and said (context.h). A tree with the callback has
     answered for it. */
  if (!*replaced && !image && pseudo == GLAY_PSEUDO_NONE && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_REPLACED) &&
      !out->html.represents_text &&
      (html_named(c, n, "img") || html_named(c, n, "video") || html_named(c, n, "canvas") || html_named(c, n, "iframe") ||
          html_named(c, n, "embed") || html_named(c, n, "audio") || svg_root_element(c, n))) {
    *replaced = true;
    if (!c->quiet && (r = keep(c, n, pseudo, kMissingMeasure, "-", error)) != GLAY_OK) {
      return r;
    }
  }
  if (*replaced) {
    if ((r = glay__gen_take_replaced(&m, false, &out->rep, error)) != GLAY_OK) {
      return r;
    }
    out->rep.svg_root = pseudo == GLAY_PSEUDO_NONE && svg_root_element(c, n);
  }
  return GLAY_OK;
}

/* A replaced element's box (design.md §12): an atomic inline when its display is inline-level, else block-level and
   independent (a replaced element establishes no formatting context for content it has none of). Its sizes are read
   here as a block container's are; `overflow` changes only what is painted of it (its content is never laid out), so it
   is not refused. */
static GLAY_Result replaced_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style,
    uint64_t version, const GLAY_DisplayRead * display, const Place * place, Made * out, GLAY_Error * error) {
  bool inline_level = display->kind == GLAY_DISPLAY_INLINE || display->kind == GLAY_DISPLAY_INLINE_BLOCK;
  GLAY_Result r;
  if (inline_level) {
    bool ok = false;
    if ((r = atomic_element(c, n, pseudo, style, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
  }
  if ((r = glay__gen_ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
    goto done;
  }
  {
    bool independent, skips;
    if ((r = containment_check(c, n, pseudo, style, true, &independent, &skips, &out->skip, &out->style_contain, error)) != GLAY_OK ||
        (r = transform_check(c, n, pseudo, style, error)) != GLAY_OK) {
      goto done;
    }
  }
  out->makes_box = true;
  out->replaced = true;
  out->inline_level = inline_level;
  out->atomic = inline_level;
  /* `run-in` (CSS Display 3, 2.1: "Outer display types do affect replaced elements"): an atomic inline that joins the
     block box after it as any run-in does (runin_defer()). `list-item`: the element increments `list-item` (CSS Lists
     3, 4.5), and its ::marker has no place: `inside` puts it "at the start of the list item's contents" and `outside`
     places it against a block container's first line, and a replaced element has neither (its content is outside
     CSS, CSS Display 3, 2.2), so it generates no box. */
  out->run_in = display->run_in;
  out->list_item = display->list_item;
  out->mode = inline_level ? &c->inl.atomic_mode : &c->block_modes[GLAY_FILL_NONE][1];
  out->style = style;
  out->version = version;
  return GLAY_OK;
done:
  gmark_css_computed_free(style);
  out->makes_box = false;
  out->replaced = false;
  return r;
}

bool glay__gen_control(const GLAY_Context * c, GLAY_Node n, GLAY_HtmlInput input) {
  return html_named(c, n, "button") || html_named(c, n, "select") || html_named(c, n, "textarea") ||
         (html_named(c, n, "input") && input == GLAY_HTML_INPUT_OTHER);
}

/* Whether an element is drawn as one control. */
static bool one_picture(const GLAY_Context * c, GLAY_Node n) {
  return html_named(c, n, "button") || html_named(c, n, "select") || html_named(c, n, "textarea") || html_named(c, n, "input") ||
         html_named(c, n, "meter") || html_named(c, n, "progress");
}

bool glay__gen_display_has(const GMARK_CSS_Value * v, const char * word) {
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (glay__is_keyword(&v->children[i], word)) {
        return true;
      }
    }
    return false;
  }
  return glay__is_keyword(v, word);
}

/* Whether a style's `display` was declared `flow-root`, and is not one computed from `flow`. A declaration with a substitution in it, or of a
   CSS-wide keyword, is taken to ask for it: the winner says only what was written. */
static bool asks_flow_root(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Cascade_Entry e;
  if (!gmark_css_computed_specified(style, props->display, &e)) {
    return false;
  }
  return e.outcome != GMARK_CSS_PROP_RESULT_VALID || glay__gen_display_has(gmark_css_value_set_root(e.set), "flow-root");
}

/* Where an absolutely positioned box would be were it in flow, by the `display` it would have there, its computed one
   having been blockified (CSS Positioned Layout 3, the static position: the hypothetical box). */
static GLAY_OutOfFlowBox display_before(const GMARK_CSS_Computed_Style * style) {
  /* A run-in box "behaves exactly as any other inline-level box" (CSS Display 3, 5), and CSS 2 §10.3.7 and §10.6.4 leave
     the place to a guess: where it would run into the block after it, it is taken as on a line of its own before it. */
  static const char * const inlines[] = {"run-in", "inline", "inline-block", "inline-table", "inline-flex", "inline-grid",
      "ruby", "ruby-base", "ruby-text", "ruby-base-container", "ruby-text-container", "math", "-webkit-inline-box",
      "-webkit-inline-flex"};
  const GMARK_CSS_Value * v = gmark_css_computed_static_display(style);
  if (!v || glay__gen_display_has(v, "block")) {
    return GLAY_OOF_WAS_BLOCK; /* `block ruby`, `block flow-root` */
  }
  for (size_t i = 0; i < sizeof inlines / sizeof inlines[0]; i++) {
    if (glay__gen_display_has(v, inlines[i])) {
      return GLAY_OOF_WAS_INLINE;
    }
  }
  /* The rest are block-level, a table part among them: the anonymous table around it would be, in a block (CSS 2
     §17.2.1); in an inline box it would be an inline table, and both pinned browsers guess the block there too. */
  return GLAY_OOF_WAS_BLOCK;
}

/* Whether `property`'s computed value is one of the keywords of `words`, ended by NULL. */
/* What a child of a fieldset's box is to it, from its style: `*contents` when it has no box and its children stand for
   it, `*legend` when it is one that can be the rendered legend (HTML, 15.3.13: a `legend` element whose used `float` is
   `none` and whose used `position` is not `absolute` or `fixed`). */
static GLAY_Result legend_candidate(GLAY_Context * c, GLAY_Node n, bool * contents, bool * legend, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  GLAY_DisplayRead display;
  GLAY_Result r;
  *contents = *legend = false;
  if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &style, &version, error)) != GLAY_OK || !style) {
    return r;
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) == GLAY_OK) {
    const GMARK_CSS_Value * pos = gmark_css_computed_root(style, c->inl.p.position);
    *contents = display.kind == GLAY_DISPLAY_CONTENTS;
    *legend = !*contents && display.kind != GLAY_DISPLAY_NONE && html_named(c, n, "legend") &&
              glay__is_keyword(gmark_css_computed_root(style, c->inl.p.float_), "none") && !glay__is_keyword(pos, "absolute") &&
              !glay__is_keyword(pos, "fixed");
  }
  gmark_css_computed_free(style);
  return r;
}

/* Whether `n` is the rendered legend of a fieldset (HTML, 15.3.13): the first child box of the fieldset's box that can be
   one, a `display: contents` element's children standing for it. */
static GLAY_Result rendered_legend(GLAY_Context * c, GLAY_Node n, bool * is, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Node up, k;
  bool contents = true, legend = false;
  GLAY_Result r;
  *is = false;
  if (!html_named(c, n, "legend") || elsewhere_goes(c, n)) {
    return GLAY_OK;
  }
  for (up = t->parent(t->user, n); up; up = t->parent(t->user, up)) {
    if ((r = legend_candidate(c, up, &contents, &legend, error)) != GLAY_OK) {
      return r;
    }
    if (!contents) {
      break;
    }
  }
  if (!up || !html_named(c, up, "fieldset")) {
    return GLAY_OK;
  }
  for (k = t->first_child(t->user, up); k;) {
    contents = legend = false;
    if (t->kind(t->user, k) == GLAY_NODE_ELEMENT && !elsewhere_goes(c, k) && (r = legend_candidate(c, k, &contents, &legend, error)) != GLAY_OK) {
      return r;
    }
    if (legend) {
      *is = k == n;
      return GLAY_OK;
    }
    /* In tree order, into a box-less element's children and out again, no further than the fieldset. */
    if (contents && t->first_child(t->user, k)) {
      k = t->first_child(t->user, k);
      continue;
    }
    while (k && k != up && !t->next_sibling(t->user, k)) {
      k = t->parent(t->user, k);
    }
    k = k && k != up ? t->next_sibling(t->user, k) : NULL;
  }
  return GLAY_OK;
}

/* Whether an element or pseudo-element whose display is a table's or a part's is a replaced element, asked before its other properties are
   (element_in() asks again for what it measures, and says then what is to be said of it). */
static GLAY_Result table_replaced(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style,
    const GLAY_DisplayRead * display, GLAY_HtmlRendering * html, bool * replaced, GLAY_Error * error) {
  bool was = c->quiet;
  Made m;
  GLAY_Result r = GLAY_OK;
  memset(&m, 0, sizeof m);
  *replaced = false;
  c->quiet = true;
  if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_RENDERING)) {
    m.html.size = sizeof m.html;
    m.html.frameset_border_width = -1;
    r = c->tree->html_rendering(c->tree->user, n, &m.html, error);
  }
  *html = m.html;
  if (r == GLAY_OK) {
    r = replaced_of(c, n, pseudo, style, display, &m, replaced, error);
  }
  c->quiet = was;
  return r;
}

/* Refuse `continue: fragments` of a box that is not divided. Before the flows are known nothing is, and the boxes are made again. */
static GLAY_Result fragments_refuse(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_Error * error) {
  const GLAY_RegionElement * e = flowed(c, n, pseudo);
  if ((e && e->own) || (!c->regions.looked && (pseudo == GLAY_PSEUDO_NONE || glay__gen_fragments_pseudo(pseudo)))) {
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_NONE && !c->tree->fragment_style) {
    return glay__gen_refuse(c, n, pseudo, "fragment_style", "-", error);
  }
  return pseudo != GLAY_PSEUDO_NONE ? glay__gen_refuse(c, n, pseudo, "continue: fragments on a scroll marker, a marker group or a scroll button", "7.Z1c", error)
      : glay__gen_refuse(c, n, pseudo, "continue: fragments on the root of a document laid out in a rectangle", "7.Z1c", error);
}

/* Whether `content` is the element() that "can only be used in page margin boxes" (CSS Generated Content for Paged Media 3, 1.2.3): nowhere else
   is it a value at all. */
static bool running_content(const GMARK_CSS_Value * v) {
  while (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  return v && glay__content_function(v) == GLAY_CONTENT_FN_RUNNING;
}

/* Refuse what is told of an element by its one box, where it is in fragment boxes whose contents have styles of their own: it may have several. */
static GLAY_Result one_box(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  if (gmark_css_computed_position_option_count(style) || (pseudo == GLAY_PSEUDO_NONE && glay__gen_top_index(c, n))) {
    return glay__gen_refuse(c, n, pseudo, "position options or the top layer in fragment boxes whose contents have other styles", "7.Z1c", error);
  }
  return GLAY_OK;
}

/* Whether a pseudo-element without content has a box all the same, to be a region (gen_region.c): one that is a region, or that is being asked
   whether it may be one. A `flow-from` on one is a reason to look for flows. */
static bool region_pseudo_box(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * style) {
  if (!glay__gen_pseudo_no_content(&c->props, style) || !glay__gen_region_named(&c->props, style)) {
    return false;
  }
  if (c->region_asked) {
    return true;
  }
  if (!c->regions.on) {
    c->regions.wanted = true;
    return false;
  }
  const GLAY_RegionElement * e = flowed(c, n, pseudo);
  return e && e->region;
}

/* (`given`, NULL but for a floated ::first-letter: its style, of `version`, which is not asked of the styled tree. It has no
   `content`: its box is there because its text is.) */
static GLAY_Result element_in(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * given, uint64_t version,
    const GMARK_CSS_Flow * parent_flow, bool is_root, GLAY_FillQuirk fill, const Place * place, Made * out, GLAY_Error * error) {
  GMARK_CSS_Computed_Style * style = NULL;
  const GMARK_CSS_Value * content = NULL;
  GLAY_DisplayRead display;
  Place out_of_ruby, legend_place_in, legacy_place;
  bool fieldset = false, legend = false;
  bool independent = false, scroll = false, embedded_root = false, divided = false;
  GLAY_NoteDisplay note = GLAY_NOTE_NONE;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (given) {
    style = gmark_css_computed_retain(given);
  }
  else if (pseudo == GLAY_PSEUDO_NONE && c->fragment_node == n && n) {
    GLAY_NamedFlow * flow = &c->regions.flows[flowed(c, n, pseudo)->from];
    bool inside = false;
    if ((r = glay__gen_fragment_style(c, n, c->fragment_number, &style, &version, &inside, error)) != GLAY_OK ||
        (style && (r = glay__gen_fragment_tree(c, flow, n, style, c->fragment_number, inside, error)) != GLAY_OK)) {
      gmark_css_computed_free(style);
      return r;
    }
    c->fragment_last = style && !glay__gen_fragments_on(&c->props, style);
  }
  else if ((r = glay__gen_style(c, n, pseudo, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    if (pseudo != GLAY_PSEUDO_NONE) {
      return GLAY_OK; /* the element originates no such pseudo-element */
    }
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if (!given && pseudo != GLAY_PSEUDO_NONE && pseudo != GLAY_PSEUDO_DETAILS_CONTENT && pseudo != GLAY_PSEUDO_DEFAULT_SUMMARY &&
      !glay__pseudo_scroll_group(pseudo)) { /* a marker group's box is what holds the markers, whatever its `content` */
    /* CSS Generated Content 3: `none`, and `normal`, which computes to `none` on ::before and ::after, generate no box
       whatever the display. A details' slot and default summary are elements of its shadow tree (an element-backed
       pseudo-element, CSS Pseudo 4, 9.4), whose `content` is an element's. */
    content = gmark_css_computed_root(style, c->props.content);
    if (!content) {
      r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup has no computed content for a pseudo-element", "content");
      goto done;
    }
    /* CSS Positioned Layout 4, "The ::backdrop Pseudo-Element": it generates a box unless its content is `none`. */
    if ((glay__is_keyword(content, "none") || (glay__is_keyword(content, "normal") && pseudo != GLAY_PSEUDO_BACKDROP) || running_content(content)) &&
        !region_pseudo_box(c, n, pseudo, style)) {
      goto done;
    }
  }
  if ((c->within || c->walked_again) && (r = one_box(c, n, pseudo, style, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = glay__read_display(&c->props, style, &display, error)) != GLAY_OK) {
    goto done;
  }
  if (pseudo == GLAY_PSEUDO_NONE && n == c->turned_body && display.kind == GLAY_DISPLAY_FLOW_ROOT &&
      !asks_flow_root(&c->props, style)) {
    /* markup computed `flow-root` for a writing mode that is not its parent's, which is by the root's computed value. In the box tree the
       root's is the body's own, so the body is in no other (CSS Writing Modes 4, 3.2 and 8), and margins collapse through it, as in both
       pinned browsers. */
    display.kind = GLAY_DISPLAY_BLOCK;
  }
  if (!c->regions.on && !c->regions.wanted && pseudo == GLAY_PSEUDO_NONE) {
    c->regions.wanted = glay__gen_region_wanted(&c->props, style);
  }
  else if (!c->regions.on && !c->regions.wanted && glay__gen_fragments_pseudo(pseudo)) {
    c->regions.wanted = glay__gen_fragments_on(&c->props, style);
  }
  if (pseudo == GLAY_PSEUDO_NONE && !(c->embedded && is_root) && html_named(c, n, "frameset")) {
    if ((r = glay__gen_frameset(c, n, style, version, is_root, place, out, error)) != GLAY_OK || !out->makes_box) {
      goto done;
    }
    return GLAY_OK;
  }
  if (display.kind == GLAY_DISPLAY_NONE) {
    goto done;
  }
  if (glay__pseudo_scroll_group(pseudo)) {
    /* A marker group with no box of its own (`contents`) has none to attach markers to; one of an inline-level display
       is block-level, as the pinned Chromium makes it. */
    if (display.kind == GLAY_DISPLAY_CONTENTS) {
      goto done;
    }
    if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
    display.run_in = false;
  }
  if (display.kind != GLAY_DISPLAY_CONTENTS && !(n == c->running_node && pseudo == c->running_pseudo) && !glay__pseudo_marker(pseudo) && glay__page_running(c, style)) {
    /* "removes the element (and associated ::before and ::after pseudo-elements) from the normal flow, and makes it available to place in a page
       margin box" (CSS Generated Content for Paged Media 3, 1.2.1). In a layout that is not in pages there is no such box, and it stays where it
       is: both pinned browsers, which know no `running()`, show it there. */
    c->running = true;
    if (c->paging && !glay__page_runs(pseudo)) {
      if ((r = glay__gen_refuse(c, n, pseudo, "position: running() on a ::backdrop, a part of a details element or a scroll control", "7.Z10", error)) != GLAY_OK) {
        goto done;
      }
    }
    else if (c->paging) {
      out->running = true;
      goto done;
    }
  }
  if (c->paging && !glay__is_keyword(gmark_css_computed_root(style, c->props.copy_into), "none") &&
      (r = glay__gen_refuse(c, n, pseudo, "copy-into", "7.Z10", error)) != GLAY_OK) {
    goto done;
  }
  embedded_root = c->embedded && is_root && pseudo == GLAY_PSEUDO_NONE;
  if (embedded_root) {
    /* The root of a layout in a fixed containing block is a block container at its rectangle whatever its computed
       display (SVG 2, 12.2, of a `foreignObject`); `contents` is no box (CSS Display 3, Appendix B). */
    if (display.kind == GLAY_DISPLAY_CONTENTS) {
      goto done;
    }
    display.kind = GLAY_DISPLAY_FLOW_ROOT;
    display.flex = display.grid = false;
    display.list_item = false;
    display.run_in = false;
  }
  /* HTML, 15.3.13: a fieldset's `display` behaves as `inline-block` when its outer display type is inline and as
     `flow-root` otherwise (its anonymous content box is the flex or grid container its own display names), and its
     rendered legend's is blockified, which is no item of a flex fieldset's. */
  fieldset = !embedded_root && pseudo == GLAY_PSEUDO_NONE && display.kind != GLAY_DISPLAY_NONE &&
             display.kind != GLAY_DISPLAY_CONTENTS && html_named(c, n, "fieldset");
  if (fieldset) {
    const GMARK_CSS_Value * d = gmark_css_computed_root(style, c->props.display);
    if (display.kind == GLAY_DISPLAY_REFUSED && !glay__gen_display_has(d, "grid") && !glay__gen_display_has(d, "inline-grid") &&
        !glay__gen_display_has(d, "grid-lanes") &&
        !glay__gen_display_has(d, "inline-grid-lanes")) {
      display.kind = glay__gen_display_has(d, "inline") || glay__gen_display_has(d, "inline-table") ? GLAY_DISPLAY_INLINE_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_INLINE_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
    /* The content box is a flex container for `flex` and `inline-flex`, not for the legacy box, whose children it lays
       out as a block container does (HTML 15.3.13, and both pinned browsers). */
    display.flex = display.flex && !glay__legacy_box(&c->props, style);
    display.list_item = false;
    display.run_in = false;
  }
  if (display.flex && flowed(c, n, pseudo) && flowed(c, n, pseudo)->own) {
    /* Its boxes are block containers, each of a part of the flex or grid container that its flow's root is (flow_root()). */
    display.flex = display.grid = false;
    divided = true;
    display.kind = display.kind == GLAY_DISPLAY_BLOCK ? GLAY_DISPLAY_FLOW_ROOT : display.kind;
  }
  if (!embedded_root && pseudo == GLAY_PSEUDO_NONE && display.kind != GLAY_DISPLAY_NONE && display.kind != GLAY_DISPLAY_CONTENTS) {
    if ((r = rendered_legend(c, n, &legend, error)) != GLAY_OK) {
      goto done;
    }
    /* "The first such child box" is it: the first fragment box of a legend that has them. */
    legend = legend && !(c->fragment_node == n && flowed(c, n, pseudo)->first_box);
    if (legend) {
      if (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK || display.kind == GLAY_DISPLAY_BLOCK) {
        display.kind = GLAY_DISPLAY_FLOW_ROOT;
      }
      display.run_in = false;
      if (place) {
        legend_place_in = *place;
        legend_place_in.item = false;
        legend_place_in.ruby = legend_place_in.annotation = legend_place_in.inlinifies = false; /* (a `block ruby` fieldset's) */
        place = &legend_place_in;
      }
    }
  }
  out->fieldset = fieldset;
  out->textarea = pseudo == GLAY_PSEUDO_NONE && html_named(c, n, "textarea");
  out->legend = legend;
  if (display.math) {
    if ((r = glay__gen_math(c, n, pseudo, style, &display, out, error)) != GLAY_OK || display.kind == GLAY_DISPLAY_REFUSED) {
      goto done;
    }
  }
  if (display.kind == GLAY_DISPLAY_REFUSED && display.table != GLAY_TABLE_ROLE_NONE) {
    bool replaced = false;
    if ((r = table_replaced(c, n, pseudo, style, &display, &out->html, &replaced, error)) != GLAY_OK ||
        (r = glay__gen_table(c, n, pseudo, style, replaced, place, &display, out)) != GLAY_OK || display.kind == GLAY_DISPLAY_REFUSED) {
      goto done;
    }
    if (out->part && pseudo == GLAY_PSEUDO_NONE) {
      bool ok = true;
      if ((r = glay__gen_math_table(c, n, style, out, &ok, error)) != GLAY_OK || !ok) {
        display.kind = GLAY_DISPLAY_REFUSED;
        goto done;
      }
    }
  }
  if (display.kind == GLAY_DISPLAY_REFUSED) {
    r = glay__gen_refuse(c, n, pseudo, display.feature, display.step, error);
    goto done;
  }
  if (place && place->legacy && display.kind != GLAY_DISPLAY_CONTENTS && !out->oof && !out->top) {
    /* A legacy box does not blockify its children (Compatibility Standard as both pinned browsers have it): a run of
       inline-level ones is one anonymous item, which `item` false puts there. */
    const bool inline_level = display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK;
    if (place->item && inline_level) {
      legacy_place = *place;
      legacy_place.item = false;
      place = &legacy_place;
    }
  }
  if (!embedded_root && (pseudo == GLAY_PSEUDO_NONE || pseudo == GLAY_PSEUDO_BACKDROP)) {
    /* CSS Positioned Layout 4, "Top Layer Styling": an element rendered in the top layer, and its ::backdrop, are boxes
       beside the root's. markup computes what the section says of their `position` and `display`. */
    uint32_t at = pseudo == GLAY_PSEUDO_NONE ? top_rendered(c, n, style) : glay__gen_top_index(c, n);
    if (at) {
      out->top = pseudo == GLAY_PSEUDO_NONE ? 2 * at : 2 * at - 1;
      /* It is no child of a ruby box, whatever its element's parent is. */
      if (place && place->ruby) {
        out_of_ruby = *place;
        out_of_ruby.ruby = false;
        out_of_ruby.annotation = false;
        place = &out_of_ruby;
      }
    }
  }
  if (!embedded_root && display.kind != GLAY_DISPLAY_CONTENTS && !glay__pseudo_marker(pseudo)) {
    GLAY_Position at = glay__position(&c->props, style);
    if (at == GLAY_POSITION_ABSOLUTE || at == GLAY_POSITION_FIXED) {
      out->oof = display_before(style);
    }
    else if (!out->top && !(place && (place->item || place->math))) {
      /* CSS 2 §9.5. A flex or grid item does not float (CSS Flexbox 1, 4), nor a child of a math box (MathML Core), and a top
         layer box is positioned. */
      const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->inl.p.float_);
      const bool divided_root = is_root && c->fragment_node == n && pseudo == GLAY_PSEUDO_NONE;
      const GMARK_CSS_Value * reference = gmark_css_computed_root(style, c->props.float_reference);
      /* (In a margin box what is floated is in no page's flow: its float reference is a line box.) */
      /* (One that snaps is in the flow until it is found near an edge.) */
      const bool on_page = c->paging && glay__page_referenced(c, n, style) && !(c->running_node && c->running_note == GLAY_NOTE_NONE) &&
                           (!glay__page_snaps(v) || glay__page_snapped(c, n, pseudo));
      if (glay__is_keyword(v, "none") || (is_root && !divided_root && (floats_beside(v) || on_page))) {
        /* The viewport floats the root element (viewport.c). It is no out-of-flow box of a block container, but for one with fragment
           boxes, which are in one. */
      }
      else if (glay__is_keyword(v, "footnote")) {
        /* "An element becomes a footnote by applying float: footnote to that element" (CSS Generated Content for Paged Media 3, 2.2): not a
           pseudo-element, nor the root, which has nothing to be called from. Without pages there is no footnote area, and in a page's margin the
           content of a page is not the document's: it stays where it is. */
        const bool element = pseudo == GLAY_PSEUDO_NONE && !is_root;
        c->running = c->running || element;
        if (element && c->paging && n == c->running_node && c->running_note != GLAY_NOTE_NONE && c->running_note != GLAY_NOTE_FLOAT) {
          note = c->running_note;
        }
        else if (element && c->paging && (!c->running_node || c->running_note != GLAY_NOTE_NONE)) {
          if (glay__page_note_able(c, style)) {
            gmark_css_computed_free(style);
            memset(out, 0, sizeof *out);
            out->footnote = true;
            return GLAY_OK;
          }
          else {
            r = glay__gen_refuse(c, n, pseudo, "float: footnote in a document of vertical text", "7.Z5b", error);
          }
        }
      }
      else if (on_page && !(n == c->running_node && pseudo == c->running_pseudo && c->running_note == GLAY_NOTE_FLOAT)) {
        bool built = false;
        r = glay__page_float_check(c, n, pseudo, style, &built, error);
        if (built) {
          c->running = true;
          gmark_css_computed_free(style);
          memset(out, 0, sizeof *out);
          out->floated = true;
          return GLAY_OK;
        }
      }
      else if (glay__is_keyword(reference, "column") && glay__gen_in_columns(c, n)) {
        /* (Without pages nothing takes it out of the column; in a float or a footnote it is where it is.) */
        r = c->paging ? GLAY_OK : glay__gen_refuse(c, n, pseudo, "a page float with float-reference: column in a layout that is not in pages", "7.Z4b", error);
      }
      else if (glay__is_keyword(reference, "region") && c->regions.on) {
        r = glay__gen_refuse(c, n, pseudo, "a page float with float-reference: region", "7.Z4b", error);
      }
      else if (!floats_beside(v)) {
        /* What is left are the snap values, which have "no effect if the element is an inline float". */
      }
      else {
        out->oof = GLAY_OOF_FLOAT;
      }
      if (r != GLAY_OK) {
        goto done;
      }
    }
  }
  if (note == GLAY_NOTE_INLINE && !out->part) {
    /* "placed in the footnote area as an inline element". (markup blockified it, as it does all that floats.) */
    display.kind = display.kind == GLAY_DISPLAY_BLOCK ? GLAY_DISPLAY_INLINE : display.kind == GLAY_DISPLAY_FLOW_ROOT ? GLAY_DISPLAY_INLINE_BLOCK : display.kind;
  }
  if (place && place->item && !out->top && !embedded_root && pseudo != GLAY_PSEUDO_NONE) {
    /* Blockified, as every item is (CSS Flexbox 1, 4). markup knows the parent box of a ::before and an ::after; a scroll
       marker's is its group, and a group's and a button's their scroll container's parent. */
    if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
  }
  if (place && place->math == GEN_MATH_ROW && !out->top && !out->oof &&
      (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK)) {
    /* MathML Core places the "in-flow child boxes" of a row, which is no line: each child is a box, an inline-level one too. A
       `br` or a `wbr` is text, and makes none. */
    if (pseudo == GLAY_PSEUDO_NONE && (html_named(c, n, "br") || html_named(c, n, "wbr"))) {
      goto done;
    }
    display.kind = display.kind == GLAY_DISPLAY_INLINE ? GLAY_DISPLAY_BLOCK : GLAY_DISPLAY_FLOW_ROOT;
    display.run_in = false;
  }
  if (pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY && display.run_in) {
    /* Only the shadow tree's rules style it (`display: list-item`), and `display` is not inherited. */
    r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup gave a details' default summary a run-in display, which no rule of it sets", "display");
    goto done;
  }
  if (place && place->inlinifies && !out->oof && !out->top &&
      (display.kind == GLAY_DISPLAY_BLOCK || display.kind == GLAY_DISPLAY_FLOW_ROOT) &&
      (scroll_pseudo(pseudo) || (!out->part && glay__gen_table_part(display.table))) &&
      glay__is_keyword(gmark_css_computed_root(style, c->inl.p.float_), "none")) {
    /* Inlinified here, where markup cannot. Inlinification "has no effect on layout-internal boxes" (CSS Display 3, 2.7), so
       the `display` of a part of a table is left as it is; but an element that HTML makes a block container whatever part it
       is (a control, a fieldset) is none. The boxes beside a scroll container are its siblings, not its children, so that what
       holds them is not what markup knows to be their parent. */
    display.kind = GLAY_DISPLAY_INLINE_BLOCK;
  }
  if (place && place->inlinifies && !out->oof && !out->top && display.kind != GLAY_DISPLAY_INLINE && display.kind != GLAY_DISPLAY_INLINE_BLOCK &&
      display.kind != GLAY_DISPLAY_CONTENTS && (!out->part || out->part == GLAY_TABLE_BOX_WRAPPER)) {
    /* (Inlinification "has no effect on layout-internal boxes", CSS Display 3, 2.7: an anonymous inline-table goes around
       a part of a table.) CSS Ruby 1, 2.2 step 1 inlinifies every in-flow box a ruby box directly contains, and an inline box inlinified
       inlinifies its own in-flow children in turn (CSS Display 3, 2.7), which markup computes: no in-flow box inside a
       ruby box is block-level. One that is, is a float or absolutely positioned, and takes no part in the ruby (inline_ruby.c,
       ruby_oofs()). A run-in box does the same (CSS Display 3, 5): a block-level box in it would break it around that block (CSS 2
       §9.2.1.1), and the block box after it, moved into, could not hold it. */
    r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup computed a block-level display for an in-flow box inside a ruby or run-in box, which "
                                        "CSS Ruby 1, 2.2 and CSS Display 3, 5 inlinify", "display");
    goto done;
  }
  if ((r = metrics_check(c, n, pseudo, style, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = query_container_check(c, n, pseudo, style, error)) != GLAY_OK) {
    goto done;
  }
  if (display.kind == GLAY_DISPLAY_CONTENTS && is_root) {
    /* CSS Display 3, the root element's principal box: `contents` computes to `block` there. */
    r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup computed display: contents on the root, where it is block", "display");
    goto done;
  }
  if (pseudo == GLAY_PSEUDO_NONE && glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_RENDERING)) {
    out->html.size = sizeof out->html;
    out->html.frameset_border_width = -1;
    if ((r = c->tree->html_rendering(c->tree->user, n, &out->html, error)) != GLAY_OK) {
      goto done;
    }
  }
  out->compressible = pseudo == GLAY_PSEUDO_NONE &&
      (out->textarea || html_named(c, n, "select") || html_named(c, n, "progress") || html_named(c, n, "meter") ||
          html_named(c, n, "marquee") ||
          (html_named(c, n, "input") && out->html.input_sizing != GLAY_HTML_INPUT_SIZING_BUTTON &&
              out->html.input != GLAY_HTML_INPUT_IMAGE_BUTTON));
  out->slider = pseudo == GLAY_PSEUDO_NONE && html_named(c, n, "input") && out->html.input_sizing == GLAY_HTML_INPUT_SIZING_RANGE;
  if (out->oof && display.kind == GLAY_DISPLAY_INLINE && display.table == GLAY_TABLE_ROLE_TABLE && pseudo == GLAY_PSEUDO_NONE &&
      (html_named(c, n, "br") || html_named(c, n, "wbr"))) {
    /* A break is one whatever part of a table it names (glay__gen_table()), but out of flow it is a box, as with the `block` that any
       other display but `table` computes to there (Firefox; Chromium breaks the line for a `br` in or out of flow). */
    display.kind = GLAY_DISPLAY_BLOCK;
  }
  if (out->oof && (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) && !place->ruby) {
    r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup did not blockify a float or an absolutely positioned box", "display");
    goto done;
  }
  if (!embedded_root && pseudo != GLAY_PSEUDO_BACKDROP && !glay__pseudo_scroll_group(pseudo) && !out->part) { /* `content` replaces nothing of these */
    bool replaced = false;
    if ((r = replaced_of(c, n, pseudo, style, &display, out, &replaced, error)) != GLAY_OK) {
      goto done;
    }
    if (replaced) {
      if (display.kind == GLAY_DISPLAY_CONTENTS) {
        /* CSS Display 3, Appendix B: `contents` computes to `none` on a replaced element. */
        goto done;
      }
      return replaced_element(c, n, pseudo, style, version, &display, place, out, error);
    }
  }
  if (!embedded_root && pseudo == GLAY_PSEUDO_NONE && glay__gen_control(c, n, out->html.input)) {
    /* The inner display type of a form control "is always 'flow-root'" (HTML, "Form controls"; both pinned browsers),
       but for a checkbox, a radio button and an image button (GLAY_HtmlInput). */
    if (display.kind == GLAY_DISPLAY_INLINE) {
      display.kind = GLAY_DISPLAY_INLINE_BLOCK;
    }
    else if (display.kind == GLAY_DISPLAY_BLOCK) {
      display.kind = GLAY_DISPLAY_FLOW_ROOT;
    }
  }
  /* A ruby container or internal ruby box of another writing mode than its line's is laid out in its line's writing mode.
     CSS Writing Modes 4, 3.2 changes a box of another writing mode than its parent's only where "its 'display' computes
     instead to 'inline-block'" (an in-flow `inline`), "If the box is a block container", or where "its specified inner
     display type is 'flow'": a ruby container's display is `ruby` and its inner display type `ruby`, so it stays "a
     non-atomic inline-level box" (CSS Ruby 1, 2.1.1) whose contents "participate in the same inline formatting context
     that contains the ruby container". That context is laid out in its block container's writing mode, so the ruby's
     bases and annotations are laid out in it, as the rest of the line is; the box's own `writing-mode` (which applies to
     it, and to the bases and annotations) lays nothing out in another mode. The inter-character annotation, which CSS
     Ruby 1 sets in a column across a horizontal line, is laid out by its `ruby-position`, not by its `writing-mode`. A
     ruby whose principal box is a block container (`block ruby`) is that box's own formatting context in its own writing
     mode (3.2), and its ruby container is in that box's line. (A replaced element of a ruby display is none of these:
     "it is handled as having a used value of 'inline'", CSS Display 3, 2.4, and was laid out above.) */
  if (display.kind == GLAY_DISPLAY_CONTENTS) {
    /* CSS Display 3, box generation: no box, replaced by its contents (for an element, its children and its ::before
       and ::after, which the walk generates; for a pseudo-element, its content). Its own box properties apply to no
       box, so neither they nor its flow are read. */
    out->contents = true;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  /* The display of a br or wbr that makes no box of its own. markup blockified the one in a flex or grid container, as it does
     every child: with no box it is no item either, and stays in the run of text it is in, which one anonymous item holds
     (CSS Flexbox 1, 4; Chromium, and Firefox after text). */
  const bool newline = display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK ||
                       (place && place->item && !out->oof && !out->top);
  if (pseudo == GLAY_PSEUDO_NONE && newline && html_named(c, n, "br")) {
    /* The HTML Standard's rendering (Rendering, "Phrasing content": `br { display-outside: newline; }`): a forced line
       break, which CSS has no display value for. It is a segment break that ends its line whatever the white space
       (forced_break()), set in the style of the box it is in: both pinned browsers give a br's own font and line height
       no part in its line, but under the line height quirks. The rendering's `display-outside: newline` is no box at all, so another inline-level display
       (`inline-block`, `run-in`, `inline list-item`) is the same break (both pinned browsers break there too), and the
       br's own margins, borders and padding belong to no box and take no room; `block` makes an ordinary empty block
       box, as in both. */
    if ((r = glay__gen_ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
      goto done;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->br = true;
    out->mode = &c->inl.break_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (pseudo == GLAY_PSEUDO_NONE && newline && html_named(c, n, "wbr")) {
    /* The HTML Standard's rendering (`wbr { display-outside: break-opportunity; }`): a line break opportunity and no
       box, as a `br` is a break (break_opportunity()). */
    if ((r = glay__gen_ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
      goto done;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->wbr = true;
    out->mode = &c->inl.text_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  if (place && place->item && !out->top && !out->oof) {
    if (display.kind == GLAY_DISPLAY_INLINE || display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
      r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "markup did not blockify a flex item", "display");
      goto done;
    }
  }
  if (display.kind == GLAY_DISPLAY_INLINE_BLOCK) {
    /* CSS 2 §9.2.2: an atomic inline, `inline-block` (or `inline flow-root`). An inline box whose writing mode is not its
       parent box's is one too, an orthogonal flow (CSS Writing Modes 4, 7.3) when its inline axis is not its parent's:
       3.2 makes its computed inner display type flow-root, which markup applies, so its display is `inline-block` here.
       Its sizes apply (§10.3.9, §10.6.6). */
    bool ok = false;
    if ((r = atomic_element(c, n, pseudo, style, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
    out->atomic = true;
  }
  else if (display.kind == GLAY_DISPLAY_INLINE) {
    /* CSS 2 §9.2.2: an inline box, whose content joins its block container's inline formatting context. Its sizes do
       not apply (§10.3.1, §10.6.1), so they are not read. */
    bool ok = false;
    if ((r = glay__gen_inline_element(c, n, pseudo, style, parent_flow, place, &ok, error)) != GLAY_OK || !ok) {
      goto done;
    }
    {
      /* Of containment only style containment applies to an inline box (CSS Containment 2, 3). */
      GLAY_Containment k;
      glay__containment_read(&c->props, style, &k);
      out->style_contain = k.contain_style && pseudo == GLAY_PSEUDO_NONE;
    }
    out->makes_box = true;
    out->inline_level = true;
    out->list_item = display.list_item;
    out->run_in = display.run_in;
    out->mode = &c->inl.inline_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  /* CSS Writing Modes 4, 3.2: a block container whose writing mode is not its parent box's has a computed inner display
     type of flow-root, so it establishes an independent formatting context; markup applies it (both pinned browsers
     leave the computed value `block` and lay it out so all the same), and the display is `flow-root` here. An orthogonal
     flow (7.3) is sized in its own writing mode against the containing block's block size, an automatic or percentage
     inline size by 7.3.1 and 7.3.2 (the block mode, glay__fit_inline_size()). */
  /* An atomic inline's own inline properties are read where its content is set, its own inline formatting context's
     container check; in its parent's it is an object, whose vertical-align and font glay__inline_check_atomic() read. */
  if ((r = glay__gen_ledger(c, n, pseudo, style, LEDGER_LAYOUT, error)) != GLAY_OK) {
    goto done;
  }
  if (glay__gen_tabular(out->part) && out->part != GLAY_TABLE_BOX_WRAPPER) {
    /* `overflow` does not apply to a table's tracks and groups, nor do the kinds of containment but style containment
       (CSS Containment 2, 3: they have no effect on "an internal table box"). */
    GLAY_Containment k;
    glay__containment_read(&c->props, style, &k);
    out->style_contain = k.contain_style && pseudo == GLAY_PSEUDO_NONE;
    if ((r = transform_check(c, n, pseudo, style, error)) != GLAY_OK) {
      goto done;
    }
  }
  else {
    bool contained;
    overflow_check(c, n, pseudo, style, &scroll);
    if ((r = containment_check(c, n, pseudo, style, false, &contained, &out->skips, &out->skip, &out->style_contain, error)) != GLAY_OK ||
        (!embedded_root && (r = transform_check(c, n, pseudo, style, error)) != GLAY_OK)) {
      goto done;
    }
    independent = independent || scroll || contained;
    if (out->part == GLAY_TABLE_BOX_WRAPPER || out->part == GLAY_TABLE_BOX_CELL) {
      /* Nothing with an inner display type of `table`, and no internal table box, can skip its contents: size containment
         has no effect on it (CSS Containment 2, 3.1 and 4). */
      GLAY_Containment k;
      glay__containment_read(&c->props, style, &k);
      out->skips = false;
      memset(&out->skip, 0, sizeof out->skip);
      out->style_contain = k.contain_style && pseudo == GLAY_PSEUDO_NONE;
    }
  }
  /* CSS Overflow 4, `continue` (it applies to block containers, and an inline box or a replaced element has returned
     above): `discard` makes the box a fragmentation container (below); `collapse`, and `-webkit-legacy` on a vertical
     legacy box, a line-clamp container, which "must establish an independent formatting context". */
  /* CSS Overflow 5 has two more, for flex and grid containers too. What `paginate` does is not written: its section is "Issue: Write this
     section". */
  if (!glay__gen_tabular(out->part) && !out->math) {
    const GMARK_CSS_Value * more = gmark_css_computed_root(style, c->props.continue_);
    if ((glay__is_keyword(more, "paginate") && (r = glay__gen_refuse(c, n, pseudo, "continue: paginate", "7.Z1", error)) != GLAY_OK) ||
        (glay__gen_fragments_on(&c->props, style) && (r = fragments_refuse(c, n, pseudo, error)) != GLAY_OK)) {
      goto done;
    }
  }
  independent = independent || glay__line_clamp_container(&c->props, style) || glay__column_span_all(&c->props, style);
  {
    /* CSS Box Alignment 3, 5.1, block containers: "All values other than align-content: normal force the block container
       to establish an independent formatting context." */
    GLAY_AlignPosition position;
    GLAY_AlignSafety safety;
    glay__align_content(&c->props, style, &position, &safety);
    independent = independent || position != GLAY_ALIGN_NORMAL || glay__rhythm_independent(&c->props, style);
    /* "An element becomes an exclusion when its wrap-flow property has a computed value other than auto", and "establishes a new block
       formatting context" (CSS Exclusions 1). */
    independent = independent || (!out->atomic && glay__wrap_flow_set(&c->props, style));
    /* "CSS Regions establish a new block formatting Context" (CSS Regions 1). */
    const GLAY_RegionElement * region = flowed(c, n, pseudo);
    independent = independent || (region && region->region);
    if (out->math && !out->atomic && !out->oof && !(place && place->item)) {
      const GMARK_CSS_Value * insert = gmark_css_computed_root(style, c->props.block_step_insert);
      if (glay__rhythm_independent(&c->props, style) && !glay__is_keyword(insert, "margin-box") &&
          (r = glay__gen_refuse(c, n, pseudo, "block-step-insert in a formula", "7.Z9", error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  if (!out->inline_level && !glay__column_span_all(&c->props, style) &&
      !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, c->props.column_span)), "none") &&
      (r = glay__gen_refuse(c, n, pseudo, "a column-span of some of the columns", "7.Z11", error)) != GLAY_OK) {
    goto done;
  }
  /* A fragment box is the fragmentation container itself, one with `continue: discard` too. */
  const bool fragment_box = c->fragment_node == n && n && pseudo == GLAY_PSEUDO_NONE;
  if ((glay__multicol_on(&c->props, style) || (glay__continue_discard(&c->props, style) && !fragment_box)) && !display.flex && !divided && !out->math && !out->skips &&
      (!out->part || out->part == GLAY_TABLE_BOX_CELL || out->part == GLAY_TABLE_BOX_CAPTION)) {
    /* CSS Multi-column 1, 3: a block container but for a table's wrapper, which none of its own boxes are. */
    out->columns = independent = true;
  }
  out->makes_box = true;
  out->list_item = display.list_item;
  out->run_in = display.run_in;
  if (out->atomic) {
    out->inline_level = true;
    out->flex = display.flex;
    out->mode = out->part      ? &c->inl.atomic_table_mode
                : out->math    ? &c->inl.atomic_math_mode
                : display.grid ? &c->inl.atomic_grid_mode
                : display.flex ? &c->inl.atomic_flex_mode
                               : &c->inl.atomic_mode;
    out->style = style;
    out->version = version;
    return GLAY_OK;
  }
  /* Quirks Mode Standard §3.7 applies the body's fill to one that is not inline-level, absolutely positioned, floated
     or a column spanner: here an inline-level body is an inline box, which takes no fill mode. The html element's fill has no
     such condition. */
  if ((out->oof || glay__column_span_all(&c->props, style)) && fill == GLAY_FILL_BODY) {
    fill = GLAY_FILL_NONE;
  }
  /* A float and an absolutely positioned box establish an independent formatting context (CSS 2 §9.4.1). */
  out->flex = display.flex;
  out->mode = embedded_root ? &c->embedded_mode
              : out->part    ? glay__gen_table_mode(c, out->part)
              : out->math    ? (is_root ? &c->math.root : &c->math.block)
              : display.grid ? &c->grid_modes[fill][is_root ? 2 : 1]
              : display.flex ? &c->flex_modes[fill][is_root ? 2 : 1]
                             : &c->block_modes[fill][is_root ? 2
                                   : (independent || out->oof || display.kind == GLAY_DISPLAY_FLOW_ROOT ||
                                         (place && (place->item || place->math == GEN_MATH_ROW))) ? 1 : 0];
  out->style = style;
  out->version = version;
  return GLAY_OK;
done:
  gmark_css_computed_free(style);
  return r;
}

GLAY_Result glay__gen_element(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, const GMARK_CSS_Flow * parent_flow,
    bool is_root, GLAY_FillQuirk fill, const Place * place, Made * out, GLAY_Error * error) {
  GLAY_Result r = element_in(c, n, pseudo, NULL, 0, parent_flow, is_root, fill, place, out, error);
  if (r != GLAY_OK && error && !error->node) {
    error->node = n;
  }
  return r;
}

GLAY_Result glay__gen_float(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style * style, uint64_t version,
    const GMARK_CSS_Flow * parent_flow, const Place * place, Made * out, GLAY_Error * error) {
  GLAY_Result r = element_in(c, n, pseudo, style, version, parent_flow, false, GLAY_FILL_NONE, place, out, error);
  if (r != GLAY_OK && error && !error->node) {
    error->node = n;
  }
  return r;
}

/* ---- the walk ---- */

static Kids frame_kids(const Frame * f) {
  Kids k;
  memset(&k, 0, sizeof k);
  k.bare = f->aside != FRAME_HERE;
  k.flow = f->aside == FRAME_FLOW ? f->flow + 1 : 0;
  k.node = f->node;
  k.pseudo = f->pseudo;
  k.details = f->details;
  k.summary = f->summary;
  return k;
}

bool glay__gen_details_of(const GLAY_Context * c, GLAY_Node n, GLAY_Node * summary) {
  const GLAY_StyledTree * t = c->tree;
  *summary = NULL;
  if (!html_named(c, n, "details")) {
    return false;
  }
  for (GLAY_Node k = t->first_child(t->user, n); k; k = t->next_sibling(t->user, k)) {
    if (t->kind(t->user, k) == GLAY_NODE_ELEMENT && html_named(c, k, "summary")) {
      *summary = k;
      break;
    }
  }
  return true;
}

GLAY_Pseudo glay__gen_pseudo_of(GLAY_Pseudo owner, GLAY_Pseudo which) {
  switch (owner) {
  case GLAY_PSEUDO_NONE: return which;
  case GLAY_PSEUDO_DETAILS_CONTENT:
    switch (which) {
    case GLAY_PSEUDO_BEFORE: return GLAY_PSEUDO_DETAILS_CONTENT_BEFORE;
    case GLAY_PSEUDO_AFTER: return GLAY_PSEUDO_DETAILS_CONTENT_AFTER;
    case GLAY_PSEUDO_SCROLL_MARKER_GROUP: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP;
    case GLAY_PSEUDO_SCROLL_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER;
    case GLAY_PSEUDO_COLUMN: return GLAY_PSEUDO_DETAILS_CONTENT_COLUMN;
    case GLAY_PSEUDO_COLUMN_SCROLL_MARKER: return GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER;
    case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_START;
    case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_START;
    case GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_END;
    case GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END: return GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END;
    default: return GLAY_PSEUDO_DETAILS_CONTENT_MARKER;
    }
  case GLAY_PSEUDO_DEFAULT_SUMMARY: return which == GLAY_PSEUDO_MARKER ? GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER : GLAY_PSEUDO_NONE;
  default: return GLAY_PSEUDO_NONE;
  }
}

/* The ::marker of a ::before or ::after `pseudo` that is a list item (CSS Lists 3, 3.1). */
static GLAY_Pseudo generated_marker(GLAY_Pseudo pseudo) {
  switch (pseudo) {
  case GLAY_PSEUDO_BEFORE: return GLAY_PSEUDO_BEFORE_MARKER;
  case GLAY_PSEUDO_AFTER: return GLAY_PSEUDO_AFTER_MARKER;
  case GLAY_PSEUDO_DETAILS_CONTENT_BEFORE: return GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER;
  default: return GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER;
  }
}

/* The kids of element `n` (its own box's or its contents'). */
static Kids element_kids(const GLAY_Context * c, GLAY_Node n) {
  Kids k;
  memset(&k, 0, sizeof k);
  k.node = n;
  k.pseudo = GLAY_PSEUDO_NONE;
  k.details = glay__gen_details_of(c, n, &k.summary);
  return k;
}

/* The kids of a details' ::details-content. */
static Kids slot_kids(const Kids * details) {
  Kids k = *details;
  k.pseudo = GLAY_PSEUDO_DETAILS_CONTENT;
  k.details = false;
  return k;
}

/* What named flows make of element `n`, or of its pseudo-element; NULL where they make nothing of it. */
static const GLAY_RegionElement * flowed(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo) {
  return c->regions.on && n ? glay__gen_region_find(&c->regions, n, pseudo) : NULL;
}

/* Whether element `n` itself goes into a named flow, away from its parent. */
static bool elsewhere_goes(const GLAY_Context * c, GLAY_Node n) {
  const GLAY_RegionElement * e = flowed(c, n, GLAY_PSEUDO_NONE);
  return e && e->into != GLAY_NO_FLOW && !e->content;
}

/* Whether what is in `n`, or in its pseudo-element, is not in its box: it is in a named flow, or `n` is a region. */
static bool hollow(const GLAY_Context * c, GLAY_Node n, GLAY_Pseudo pseudo) {
  const GLAY_RegionElement * e = flowed(c, n, pseudo);
  return e && (e->region || (e->into != GLAY_NO_FLOW && e->content));
}

/* Past the items from `*n` on that go into a named flow: they are not in `k`. */
static void kids_here(const GLAY_Context * c, const Kids * k, GLAY_Node * n) {
  const GLAY_StyledTree * t = c->tree;
  while (!k->all && elsewhere_goes(c, *n)) {
    *n = t->next_sibling(t->user, *n);
    if (*n && k->pseudo == GLAY_PSEUDO_DETAILS_CONTENT && *n == k->summary) {
      *n = t->next_sibling(t->user, *n);
    }
  }
}

/* The element of index `i`, an item of a named flow. */
static GLAY_Node flow_item(const GLAY_Context * c, size_t i) {
  return i == GLAY_NO_FLOW ? NULL : c->regions.elements[i].node;
}

/* The first item of `k`, or NULL. */
static void kids_first(const GLAY_Context * c, const Kids * k, GLAY_Node * n, GLAY_Pseudo * np) {
  const GLAY_StyledTree * t = c->tree;
  *np = GLAY_PSEUDO_NONE;
  if (k->flow) {
    *n = flow_item(c, c->regions.flows[k->flow - 1].first_member);
    return;
  }
  if (k->pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY || (!k->all && !k->bare && hollow(c, k->node, k->pseudo))) {
    *n = NULL;
    return;
  }
  if (k->details) {
    *n = k->summary ? k->summary : k->node;
    *np = k->summary ? GLAY_PSEUDO_NONE : GLAY_PSEUDO_DEFAULT_SUMMARY;
    return;
  }
  *n = t->first_child(t->user, k->node);
  if (*n && k->pseudo == GLAY_PSEUDO_DETAILS_CONTENT && *n == k->summary) {
    *n = t->next_sibling(t->user, *n);
  }
  kids_here(c, k, n);
}

/* The item of `k` after `prev` (of pseudo-element `pp`), or NULL. */
static void kids_next(const GLAY_Context * c, const Kids * k, GLAY_Node prev, GLAY_Pseudo pp, GLAY_Node * n, GLAY_Pseudo * np) {
  const GLAY_StyledTree * t = c->tree;
  *np = GLAY_PSEUDO_NONE;
  if (k->flow) {
    *n = flow_item(c, flowed(c, prev, GLAY_PSEUDO_NONE)->next_member);
    return;
  }
  if (k->details) {
    *n = pp == GLAY_PSEUDO_DETAILS_CONTENT ? NULL : k->node;
    *np = pp == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_NONE : GLAY_PSEUDO_DETAILS_CONTENT;
    return;
  }
  *n = t->next_sibling(t->user, prev);
  if (*n && k->pseudo == GLAY_PSEUDO_DETAILS_CONTENT && *n == k->summary) {
    *n = t->next_sibling(t->user, *n);
  }
  kids_here(c, k, n);
}

static void frame_place(const GLAY_Context * c, size_t count, Frame * f);

GLAY_Result glay__gen_push(GLAY_Context * c, size_t count, const Frame * frame, GLAY_Error * error) {
  /* The depth counts the initial containing block and every element walked into, `display: contents` ones too: the
     limit bounds the walk's stack as well as the box tree. */
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (count == c->frame_cap) {
    size_t cap = c->frame_cap ? c->frame_cap * 2 : 64;
    Frame * grown = (Frame *)c->a->realloc_fn(c->a->ctx, c->frames, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking the tree", NULL);
    }
    c->frames = grown;
    c->frame_cap = cap;
  }
  if (frame->kind == FRAME_BLOCK) {
    glay__gen_leads_drop(c); /* (a box in the top layer has gone nowhere that says so) */
  }
  c->frames[count] = *frame;
  c->frames[count].base = frame->kind == FRAME_CONTENTS ? c->frames[count - 1].base : count;
  frame_place(c, count, &c->frames[count]);
  GLAY_CounterStand stand;
  glay__counters_stand(c->counters, &stand);
  c->frames[count].entered = stand.touches;
  c->frames[count].births = stand.births;
  c->frames[count].absent = stand.absent_items;
  c->frames[count].quoted = stand.quotes;
  return GLAY_OK;
}

bool glay__gen_style_block_dependent(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[] = {c->props.width, c->props.height, c->props.min_width, c->props.min_height, c->props.max_width,
      c->props.max_height, c->props.flex_basis, c->props.row_gap, c->props.column_gap, c->props.inset[0], c->props.inset[1],
      c->props.inset[2], c->props.inset[3]};
  for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
    GLAY_SizeValue sv;
    GLAY_Unit v;
    GLAY_LengthKind kind;
    bool clamped = false;
    const GMARK_CSS_Value * raw = glay__value_single(gmark_css_computed_root(style, ids[i]));
    if (!raw || glay__is_keyword(raw, "auto") || glay__is_keyword(raw, "none") || glay__is_keyword(raw, "content") ||
        glay__is_keyword(raw, "normal")) {
      continue;
    }
    if (glay__read_size(style, ids[i], &sv, NULL) != GLAY_OK) {
      return true;
    }
    if (sv.calc || glay__size_is_stretch(sv.kind)) {
      return true;
    }
    if (sv.kind == GLAY_SV_LENGTH &&
        (glay_length_resolve(sv.value, NULL, sv.zoom, &v, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED)) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__gen_append(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const Made * made,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_BoxInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.node = n;
  init.pseudo = pseudo;
  init.mode = made->mode;
  init.style = made->style;
  init.style_version = made->version;
  init.content_version = made->content;
  if ((r = glay_box_tree_append(parent ? glay__box_tree(parent) : c->boxes, parent, &init, out, error)) != GLAY_OK) {
    gmark_css_computed_free(made->style);
    return r;
  }
  glay__box_set_point(*out, false, glay__counters_now(c->counters));
  glay__box_set_fieldset(*out, made->fieldset, made->legend);
  glay__box_set_textarea(*out, made->textarea);
  glay__box_set_compressible(*out, made->compressible, made->slider);
  if (glay__gen_style_block_dependent(c, made->style)) {
    glay__box_mark_block_dependent(*out);
  }
  glay__box_set_skip(*out, &made->skip);
  glay__box_set_out_of_flow(*out, made->oof);
  glay__box_set_top(*out, made->top);
  if (c->split_host) {
    const GLAY_Box * host = c->split_host;
    glay__box_set_split_in(*out, host);
    c->split_host = NULL;
  }
  /* The map finds an element's own box (a split inline box's first part); a pseudo-element's box is found through it. */
  if (pseudo == GLAY_PSEUDO_NONE && !c->running_node && made->mode != &c->inl.text_mode && made->mode != &c->inl.break_mode && !glay__gen_map_get(&c->map, n) &&
      !map_put(c->a, &c->map, n, *out)) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory indexing a box by its node", NULL);
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_append_sharing(GLAY_Context * c, GLAY_Box * parent, GLAY_Node n, GLAY_Pseudo pseudo, const GLAY_Mode * mode,
    const GMARK_CSS_Computed_Style * style, uint64_t version, uint64_t content, GLAY_Box ** out, GLAY_Error * error) {
  Made m;
  memset(&m, 0, sizeof m);
  m.mode = mode;
  m.style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  m.version = version;
  m.content = content;
  if (!n) {
    GLAY_BoxInit init;
    GLAY_Result r;
    memset(&init, 0, sizeof init);
    init.anonymous = true;
    init.mode = mode;
    init.style = m.style;
    init.style_version = version;
    if ((r = glay_box_tree_append(parent ? glay__box_tree(parent) : c->boxes, parent, &init, out, error)) != GLAY_OK) {
      gmark_css_computed_free(m.style);
      return r;
    }
    glay__box_set_point(*out, false, glay__counters_now(c->counters));
    return GLAY_OK;
  }
  return glay__gen_append(c, parent, n, pseudo, &m, out, error);
}

GLAY_Result glay__gen_columns_box(GLAY_Context * c, GLAY_Box * b, GLAY_Box ** in, GLAY_Error * error) {
  return glay__gen_append_sharing(c, b, NULL, GLAY_PSEUDO_NONE, &c->multicol.flow, (const GMARK_CSS_Computed_Style *)glay_box_style(b),
      glay_box_style_version(b), 0, in, error);
}

GLAY_Result glay__gen_ensure_ifc(GLAY_Context * c, size_t block, bool * settable, GLAY_Error * error) {
  Frame * bf = &c->frames[block];
  GLAY_Result r;
  if (bf->ifc == 0) {
    GMARK_CSS_Flow flow = glay__gen_box_flow(c, bf->box);
    bool ok = false;
    if ((r = glay__gen_container_check(c, bf->node, glay_box_pseudo(bf->box), bf->style, &flow, &ok, error)) != GLAY_OK) {
      return r;
    }
    bf->ifc = ok ? 1 : 2;
  }
  *settable = bf->ifc == 1;
  return GLAY_OK;
}

void glay__gen_leads_drop(GLAY_Context * c) {
  for (size_t i = 0; i < c->lead_count; i++) {
    gmark_css_computed_free(c->leads[i].style);
  }
  c->lead_count = 0;
}

/* Keep text node `n`, white space alone, in `style`, in case text goes on after it (glay__gen_leads_take()). `box` is the flex
   container's. */
static GLAY_Result leads_keep(GLAY_Context * c, const GLAY_Box * box, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  if (c->lead_box != box) {
    glay__gen_leads_drop(c);
    c->lead_box = box;
  }
  if (c->lead_count == c->lead_cap) {
    size_t cap = c->lead_cap ? c->lead_cap * 2 : 8;
    TextSpace * grown = (TextSpace *)c->a->realloc_fn(c->a->ctx, c->leads, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping white space", NULL);
    }
    c->leads = grown;
    c->lead_cap = cap;
  }
  c->leads[c->lead_count].node = n;
  c->leads[c->lead_count++].style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  return GLAY_OK;
}

GLAY_Result glay__gen_inline_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error) {
  size_t block = c->frames[fi].block;
  Frame * bf = &c->frames[block];
  GLAY_Box * parent = bf->box;
  GLAY_Result r;
  if (bf->mixed) {
    if (!bf->anon) {
      glay__gen_leads_drop(c); /* (those that begin this item were taken: glay__gen_leads_take()) */
      if ((r = glay__gen_append_sharing(c, bf->run ? bf->run : bf->box, NULL, GLAY_PSEUDO_NONE, &c->anon_mode, bf->style, glay_box_style_version(bf->box), 0,
               &bf->anon, error)) != GLAY_OK) {
        return r;
      }
      bf->anon_gen++;
      bf->any_inline = false;
    }
    parent = bf->anon;
  }
  size_t from = block + 1;
  /* Every inline frame under one whose part is in the anonymous block open now has its part there too. */
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE && c->frames[j].gen == c->frames[block].anon_gen) {
      from = j + 1;
      parent = c->frames[j].box;
      break;
    }
  }
  for (size_t j = from; j <= fi; j++) {
    Frame * g = &c->frames[j];
    if (g->kind != FRAME_INLINE) {
      continue;
    }
    if (g->gen != c->frames[block].anon_gen) {
      GLAY_Box * part = NULL;
      if ((r = glay__gen_append_sharing(c, parent, g->node, glay_box_pseudo(g->box), &c->inl.inline_mode, g->style,
               glay_box_style_version(g->box), 0, &part, error)) != GLAY_OK ||
          (r = glay__inline_part_mark(&c->inl, g->box, GLAY_PART_NEXT, error)) != GLAY_OK ||
          (r = glay__inline_part_mark(&c->inl, part, GLAY_PART_PREV, error)) != GLAY_OK) {
        return r;
      }
      g->box = part;
      g->gen = c->frames[block].anon_gen;
    }
    parent = g->box;
  }
  c->frames[block].any_inline = true;
  *out = parent;
  return GLAY_OK;
}

/* Where an out-of-flow box of frame `fi` goes: where its static position is found (CSS 2 §10.6.4), in the inline box it
   is in, or in the anonymous block box open now, or in the block container's box. It opens and closes no anonymous block
   box and breaks no inline box. */
static GLAY_Result oof_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error) {
  size_t j = fi;
  while (c->frames[j].kind == FRAME_CONTENTS) {
    j--;
  }
  if (c->frames[j].kind == FRAME_INLINE) {
    return glay__gen_inline_target(c, fi, out, error);
  }
  const Frame * bf = &c->frames[c->frames[fi].block];
  if (bf->flex) {
    /* A child of a flex container ends the child text sequence before it, positioned or not (CSS Flexbox 1, 4). */
    if (!bf->legacy) {
      return glay__gen_block_target(c, fi, out, error);
    }
    /* In a legacy box it ends no item (Chromium): the run goes on round it. */
    glay__gen_leads_drop(c);
    *out = bf->box;
    return GLAY_OK;
  }
  *out = bf->anon ? bf->anon : bf->box;
  return GLAY_OK;
}

GLAY_Result glay__gen_block_target(GLAY_Context * c, size_t fi, GLAY_Box ** out, GLAY_Error * error) {
  size_t block = c->frames[fi].block;
  Frame * bf = &c->frames[block];
  if (!bf->legacy || !c->frames[fi].inline_in) {
    bf->run = NULL;
  }
  else if (!bf->run) {
    /* (The inline box is in the anonymous box open now, which becomes the first block of the item.) */
    GLAY_Result r = glay__gen_append_sharing(c, bf->box, NULL, GLAY_PSEUDO_NONE, &c->run_mode, bf->style,
        glay_box_style_version(bf->box), 0, &bf->run, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay__box_wrap(bf->anon, bf->run);
  }
  bf->anon = NULL;
  glay__gen_leads_drop(c);
  /* The box appended next is inside the innermost of these inline boxes, though not its child (glay__gen_append()). */
  c->split_host = NULL;
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE) {
      if (!c->split_host) {
        c->split_host = c->frames[j].box;
      }
    }
  }
  /* Every inline frame under one already broken is broken. */
  for (size_t j = fi; j > block; j--) {
    if (c->frames[j].kind == FRAME_INLINE) {
      if (c->frames[j].split) {
        break;
      }
      c->frames[j].split = true;
    }
  }
  *out = bf->run ? bf->run : bf->box;
  return GLAY_OK;
}

/* `p` one inline box of style `style` further in: what being in it says, outermost first. */
static void place_enter(const GLAY_Context * c, Place * p, const GMARK_CSS_Computed_Style * style) {
  GLAY_RubyRole role = glay__ruby_role_of(&c->props, style);
  p->ruby = p->ruby || role != GLAY_RUBY_NONE;
  p->inlinifies = p->inlinifies || p->ruby || glay__gen_display_has(gmark_css_computed_root(style, c->props.display), "run-in");
  p->annotation = p->annotation || role == GLAY_RUBY_TEXT || role == GLAY_RUBY_TEXT_CONTAINER;
  if (glay__inline_shifted(&c->inl, style)) {
    p->shifted = style;
  }
}

Place glay__gen_place_of(const GLAY_Context * c, size_t fi) {
  const Frame * f = &c->frames[fi];
  Place p;
  p.container = c->frames[f->block].style;
  p.parent = f->inline_in;
  p.block = f->block;
  p.shifted = f->shifted;
  p.ruby = f->ruby;
  p.annotation = f->annotation;
  p.inlinifies = f->inlinifies;
  p.legacy = c->frames[f->block].legacy;
  p.math = c->frames[f->block].math;
  /* In a legacy box an inline box's content is in the anonymous item its run makes, and no items. */
  p.item = c->frames[f->block].flex && !(p.legacy && f->inline_in);
  return p;
}

/* What being directly in `f`, the frame about to be pushed on `count` others, says of a box. */
static void frame_place(const GLAY_Context * c, size_t count, Frame * f) {
  if (f->kind == FRAME_BLOCK) {
    f->inline_in = NULL;
    f->shifted = NULL;
    /* A block ruby's children are in its ruby container (CSS Ruby 1, 2.1.2). */
    f->ruby = f->style && glay__ruby_role_of(&c->props, f->style) == GLAY_RUBY_PRINCIPAL;
    f->annotation = false;
    f->inlinifies = f->ruby;
    return;
  }
  {
    const Frame * under = &c->frames[count - 1];
    Place p;
    memset(&p, 0, sizeof p);
    p.shifted = under->shifted;
    p.ruby = under->ruby;
    p.annotation = under->annotation;
    p.inlinifies = under->inlinifies;
    f->inline_in = under->inline_in;
    if (f->kind == FRAME_INLINE) {
      place_enter(c, &p, f->style); /* the nearest shifted box: the innermost, each entered after those around it */
      f->inline_in = f->style;
    }
    f->shifted = p.shifted;
    f->ruby = p.ruby;
    f->annotation = p.annotation;
    f->inlinifies = p.inlinifies;
  }
}

/* Text set in a `display: contents` element's (or pseudo-element's) style, which no box of its own has checked: its
   inline properties. */
static GLAY_Result loose_text_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo,
    const GMARK_CSS_Computed_Style * style, bool * ok, GLAY_Error * error) {
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = node;
  ir.pseudo = pseudo;
  if ((r = glay__inline_check_style(&c->inl, style, glay__gen_inline_refuse, &ir, ok, error)) != GLAY_OK || !*ok) {
    return r;
  }
  return glay__gen_ledger(c, node, pseudo, style, LEDGER_INLINE, error);
}

/* ---- ::first-line and ::first-letter ---- */

bool glay__gen_sets_anything(const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Cascaded * k;
  if (!s) {
    return false;
  }
  k = gmark_css_computed_cascaded(s);
  return !k || gmark_css_cascaded_count(k) > 0;
}

GLAY_Pseudo glay__gen_line_pseudo_of(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE : GLAY_PSEUDO_FIRST_LINE;
}

static GLAY_Pseudo letter_pseudo_of(GLAY_Pseudo pseudo) {
  return pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER : GLAY_PSEUDO_FIRST_LETTER;
}

/* The ::first-line and ::first-letter of the block container of frame `fi`, just pushed (CSS Pseudo 4, 2 and 3): a
   ::first-line that sets anything is kept for the layout, which styles its block's first formatted line with it
   (inline.c), with what it sets that is not built refused; a ::first-letter that does waits for the first text of
   that line (glay__gen_first_letter()). */
static GLAY_Result block_pseudos(GLAY_Context * c, size_t fi, GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  const GLAY_Pseudo lp = glay__gen_line_pseudo_of(f->pseudo), tp = letter_pseudo_of(f->pseudo);
  GMARK_CSS_Computed_Style * s = NULL;
  uint64_t v = 0;
  GLAY_Result r;
  if ((r = glay__gen_style(c, f->node, lp, &s, &v, error)) != GLAY_OK) {
    return r;
  }
  if (glay__gen_sets_anything(s)) {
    if (!glay__gen_seen_add(c->a, &c->typo, f->node, 1)) {
      gmark_css_computed_free(s);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-line", NULL);
    }
    if ((r = ledger_over(c, f->node, lp, s, f->style, LEDGER_LAYOUT | LEDGER_INLINE, error)) != GLAY_OK ||
        (r = glay__inline_first_line_put(&c->inl, glay__multicol_around(f->box), s, error)) != GLAY_OK) {
      gmark_css_computed_free(s);
      return r;
    }
  }
  gmark_css_computed_free(s);
  s = NULL;
  if ((r = glay__gen_style(c, f->node, tp, &s, &v, error)) != GLAY_OK) {
    return r;
  }
  if (glay__gen_sets_anything(s)) {
    if (!glay__gen_seen_add(c->a, &c->typo, f->node, 2)) {
      gmark_css_computed_free(s);
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
    }
    /* Where its first letter is an outer block's ::first-letter's too, CSS Pseudo 4, 3.2 nests the two; both pinned browsers
       have the innermost alone, which inherits nothing from the outer. */
    glay__gen_fl_cancel(c);
    c->fl_style = s;
    c->fl_origin = f->style;
    c->fl_version = v;
    c->fl_node = f->node;
    c->fl_pseudo = tp;
    c->fl_frame = fi;
    c->fl_moved = false;
    return GLAY_OK;
  }
  gmark_css_computed_free(s);
  return GLAY_OK;
}

void glay__gen_text_source(GLAY_Context * c, GLAY_Box * box, const char * s, size_t len) {
  /* (Compared as integers: `s` need not point into the same object.) */
  uintptr_t base = (uintptr_t)c->text_base, at = (uintptr_t)s;
  bool in = c->text_base && c->text_node && at >= base && at - base <= c->text_base_length && len <= c->text_base_length - (at - base);
  glay__box_set_text_source(box, in ? c->text_node : NULL, in ? (size_t)(at - base) : 0);
}

GLAY_Result glay__gen_text_run(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * parent = NULL, * box = NULL;
  GLAY_Result r;
  if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = glay__gen_append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.text_mode, style, glay_box_style_version(parent), version,
           &box, error)) != GLAY_OK) {
    return r;
  }
  if (out) {
    *out = box;
  }
  if ((r = glay__box_set_text(box, s, len, error)) != GLAY_OK) {
    return r;
  }
  glay__gen_text_source(c, box, s, len);
  return GLAY_OK;
}

GLAY_Result glay__gen_text_append(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  return glay__gen_text_run(c, fi, n, style, s, len, version, NULL, error);
}

/* A text node in frame `fi` (CSS 2 §9.2.2.1: an anonymous inline box of its parent's style). All white space that
   collapses generates nothing where nothing inline has gone into its block container yet, or between block-level boxes
   (CSS Text 3, 4.1.1 removes it at a line's start; §9.2.1.1 lets white space between blocks make no anonymous block). */
static GLAY_Result text(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Error * error) {
  return glay__gen_text_styled(c, fi, n, c->frames[fi].style, error);
}

static GLAY_Result loose_text_check(GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo,
    const GMARK_CSS_Computed_Style * style, bool * ok, GLAY_Error * error);

/* The same, in `style`: the frame's, or the parent's of white space moved with a run-in sequence. */
static GLAY_Result text_given(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

GLAY_Result glay__gen_text_styled(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  const char * s = NULL;
  size_t len = 0;
  uint64_t version = 0;
  GLAY_Result r = c->tree->text(c->tree->user, n, &s, &len, &version, error);
  Frame * bf = &c->frames[c->frames[fi].block];
  if (r != GLAY_OK) {
    return r;
  }
  if (bf->flex && !bf->anon && !bf->run) {
    /* CSS Flexbox 1, 4: a child text sequence of document white space alone is not rendered, whatever its
       white-space. */
    size_t i = 0;
    while (i < len && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r' || s[i] == '\f')) {
      i++;
    }
    if (i == len) {
      /* White space that collapses at the start of a line makes no difference there. */
      return (c->lead_box == bf->box && c->lead_count) || !glay__inline_collapsible(&c->inl, style, s, len)
          ? leads_keep(c, bf->box, n, style, error)
          : GLAY_OK;
    }
    if (len && (r = glay__gen_leads_take(c, fi, error)) != GLAY_OK) {
      return r;
    }
  }
  return text_given(c, fi, n, style, s, len, version, error);
}

GLAY_Result glay__gen_leads_take(GLAY_Context * c, size_t fi, GLAY_Error * error) {
  const Frame * bf = &c->frames[c->frames[fi].block];
  size_t count = c->lead_count;
  GLAY_Result r = GLAY_OK;
  if (!count || !bf->flex || bf->anon || bf->run || c->frames[fi].inline_in || c->lead_box != bf->box) {
    return GLAY_OK;
  }
  c->lead_count = 0;     /* the item the first of them opens drops what is kept (glay__gen_inline_target()) */
  c->spaces_out = true; /* after a part of a table it does not wait again: the text after it has shown what it is */
  for (size_t i = 0; i < count; i++) {
    const char * s = NULL;
    size_t len = 0;
    uint64_t version = 0;
    if (r == GLAY_OK && (r = c->tree->text(c->tree->user, c->leads[i].node, &s, &len, &version, error)) == GLAY_OK) {
      r = text_given(c, fi, c->leads[i].node, c->leads[i].style, s, len, version, error);
    }
    gmark_css_computed_free(c->leads[i].style);
  }
  c->spaces_out = false;
  return r;
}

/* Text of `len` bytes in frame `fi`, as a text node of node `n` would be (an `img` that represents text gives its own). */
static GLAY_Result text_given_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error);

static GLAY_Result text_given(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  GLAY_Result r;
  bool taken = false;
  if (c->frames[c->frames[fi].block].math == GEN_MATH_ROW && !glay__gen_math_number(c->frames[c->frames[fi].block].box)) {
    return GLAY_OK; /* a row's children are boxes: text in one makes none, as in the pinned Chromium (the text does not say) */
  }
  if ((r = glay__gen_table_text(c, fi, n, style, s, len, &taken, error)) != GLAY_OK || taken) {
    return r;
  }
  /* The boxes it makes of the data of a text node say where in it their text is (glay_box_text_source()); the text of an
     element's own (an `img`'s alternative text, a default summary's) is no node's data. */
  if (c->tree->kind(c->tree->user, n) == GLAY_NODE_TEXT) {
    c->text_node = n;
    c->text_base = s;
    c->text_base_length = len;
  }
  r = text_given_in(c, fi, n, style, s, len, version, error);
  c->text_node = NULL;
  c->text_base = NULL;
  c->text_base_length = 0;
  return r;
}

static GLAY_Result text_given_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  const Frame * bf = &c->frames[f->block];
  bool ok = false;
  GLAY_Result r;
  if (!len || (glay__inline_collapsible(&c->inl, style, s, len) && ((bf->mixed && !bf->anon) || !bf->any_inline))) {
    return GLAY_OK;
  }
  if ((uint64_t)len > c->limits.max_text_bytes) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "A text node has more text than the limit allows", "max_text_bytes");
  }
  if ((r = glay__gen_ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if (f->kind == FRAME_CONTENTS) {
    if (!f->text_ok) {
      if ((r = loose_text_check(c, f->node, GLAY_PSEUDO_NONE, f->style, &ok, error)) != GLAY_OK) {
        return r;
      }
      f->text_ok = ok ? 1 : 2;
    }
    if (f->text_ok != 1) {
      return GLAY_OK;
    }
  }
  if (style != f->style) {
    /* Moved here from another element: beside this box, as text of a style no box here has checked. */
    if ((r = loose_text_check(c, n, GLAY_PSEUDO_NONE, style, &ok, error)) != GLAY_OK || !ok) {
      return r;
    }
  }
  if (glay__gen_math_number(bf->box)) {
    return glay__gen_math_digits(c, bf->box, n, style, s, len, version, error);
  }
  if (c->fl_style && !glay__inline_collapsible(&c->inl, style, s, len)) {
    return glay__gen_first_letter(c, fi, n, style, s, len, version, error);
  }
  return glay__gen_text_append(c, fi, n, style, s, len, version, error);
}

/* An HTML `br` element of frame `fi`'s content whose style is `style` (glay__gen_element()): a forced line break, a box of the forced
   break mode whose text is one segment break in the style text directly in the frame is set in (its own under the line height
   quirks), which ends its line
   whatever the white space (inline.c). Its counter properties apply, as an element's that generates a box; it has no
   ::before or ::after, as in both pinned browsers. Before any letter it ends a first line that has none, so a pending
   ::first-letter has none (CSS Pseudo 4, 2.4). */
static GLAY_Result forced_break(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, uint64_t version,
    GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  GLAY_Box * parent = NULL, * box = NULL;
  bool ok = false;
  const bool own = c->inl.line_quirks; /* its own line height counts (inline.c) */
  GLAY_Containment k;
  GLAY_Result r;
  glay__containment_read(&c->props, style, &k);
  if (k.contain_style && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_element(c->counters, &c->props, style, false, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_close(c->counters);
  if ((r = glay__gen_ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if (f->kind == FRAME_CONTENTS) {
    if (!f->text_ok) {
      if ((r = loose_text_check(c, f->node, GLAY_PSEUDO_NONE, f->style, &ok, error)) != GLAY_OK) {
        return r;
      }
      f->text_ok = ok ? 1 : 2;
    }
    if (f->text_ok != 1) {
      return GLAY_OK;
    }
  }
  if (c->fl_style) {
    glay__gen_fl_cancel(c);
  }
  if ((r = glay__gen_leads_take(c, fi, error)) != GLAY_OK || (r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = glay__gen_append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.break_mode, own ? style : c->frames[fi].style,
           own ? version : glay_box_style_version(parent), 0, &box, error)) != GLAY_OK) {
    return r;
  }
  {
    GMARK_CSS_Flow flow = glay__gen_box_flow(c, c->frames[f->block].box);
    unsigned sides = 0;
    (void)glay__clear_sides(gmark_css_computed_root(style, c->props.clear), &flow, &sides);
    glay__box_set_break_clear(box, sides);
  }
  return glay__box_set_text(box, "\n", 1, error);
}

/* An HTML `wbr` element of frame `fi`'s content whose style is `style` (glay__gen_element()): a line break opportunity, set as the
   U+200B ZERO WIDTH SPACE that CSS Text 4 makes one (and that `word-space-transform` expands), in a text run in the
   element's own style, which inline layout sets as a `display: contents` element's text: in the box it is in, with that
   box's layout bounds, its own white space honored (the rendering's `nobr wbr { white-space: normal }`). */
static GLAY_Result break_opportunity(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    uint64_t version, GLAY_Error * error) {
  Frame * f = &c->frames[fi];
  GLAY_Box * parent = NULL, * box = NULL;
  bool ok = false;
  GLAY_Containment k;
  GLAY_Result r;
  glay__containment_read(&c->props, style, &k);
  if (k.contain_style && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_element(c->counters, &c->props, style, false, error)) != GLAY_OK) {
    return r;
  }
  glay__counters_close(c->counters);
  if ((r = glay__gen_ensure_ifc(c, f->block, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if ((r = loose_text_check(c, n, GLAY_PSEUDO_NONE, style, &ok, error)) != GLAY_OK || !ok) {
    return r;
  }
  if ((r = glay__gen_leads_take(c, fi, error)) != GLAY_OK || (r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK ||
      (r = glay__gen_append_sharing(c, parent, n, GLAY_PSEUDO_NONE, &c->inl.text_mode, style, version, 0, &box, error)) != GLAY_OK) {
    return r;
  }
  return glay__box_set_text(box, "\xE2\x80\x8B", 3, error);
}

/* Whether a pseudo-element's style can set its text, asked before its content is known (refusals not kept). */
static GLAY_Result quietly_settable(GLAY_Context * c, size_t fi, const GMARK_CSS_Computed_Style * style, bool container, bool * ok,
    GLAY_Error * error) {
  bool was = c->quiet;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  InlineRefusal ir;
  GLAY_Result r;
  ir.c = c;
  ir.node = c->frames[fi].node;
  ir.pseudo = GLAY_PSEUDO_NONE;
  c->quiet = true;
  r = container ? glay__inline_check_container(&c->inl, style, &flow, glay__gen_inline_refuse, &ir, ok, error)
                : glay__inline_check_style(&c->inl, style, glay__gen_inline_refuse, &ir, ok, error);
  c->quiet = was;
  return r;
}

/* Whether the content of a pseudo-element of `style` is empty strings alone. */
bool glay__gen_no_content(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, c->props.content), * list;
  size_t n;
  if (!v || v->kind != GMARK_CSS_VAL_LIST || !v->child_count) {
    return false;
  }
  list = &v->children[0];
  n = list->kind == GMARK_CSS_VAL_LIST ? list->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = list->kind == GMARK_CSS_VAL_LIST ? &list->children[i] : list;
    if (k->kind != GMARK_CSS_VAL_STRING || k->text.length) {
      return false;
    }
  }
  return true;
}

/* Whether element `n` (`np`), among the children of a column group, makes no box there because it is no column (CSS
   Tables 3, "Remove irrelevant boxes": "as if they were display:none"); `*descend`: it has `display: contents`, and its
   children stand for it. Asked quietly: what is refused of a box that is never made is not said. */
static GLAY_Result drops_in_columns(GLAY_Context * c, GLAY_Node n, GLAY_Pseudo np, const GMARK_CSS_Flow * flow, const Place * place,
    bool * dropped, bool * descend, GLAY_Error * error) {
  bool was = c->quiet;
  Place quiet = *place;
  Made m;
  GLAY_Result r;
  quiet.block = SIZE_MAX;
  c->quiet = true;
  r = glay__gen_element(c, n, np, flow, false, GLAY_FILL_NONE, &quiet, &m, error);
  c->quiet = was;
  if (r != GLAY_OK) {
    return r;
  }
  gmark_css_computed_free(m.style);
  *descend = m.contents;
  *dropped = !m.contents && m.part != GLAY_TABLE_BOX_COLUMN;
  return GLAY_OK;
}

/* The ::marker, ::before or ::after of the element of frame `count - 1`: a box at the start or end of the box that frame's
   children go into (CSS Display 3, box generation). A pseudo-element's content is inline, so nothing is walked inside its
   box; its text is resolved here, with its counters (counters.c), and set when the walk ends. A block-level one with
   text is a block container whose inline formatting context is that text; an inline one is an inline box holding it;
   a `display: contents` one's text is a text run of its style where its box would be. */
static GLAY_Result runin_keep(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * text_style, GLAY_Pseudo before,
    GLAY_Error * error);
static GLAY_Result following_block(GLAY_Context * c, size_t fi, GLAY_Node s, GLAY_Pseudo sp, GLAY_Node * out, GLAY_Pseudo * outp,
    GLAY_Error * error);
static GLAY_Result runin_into_generated(GLAY_Context * c, size_t count, GLAY_Box * b, GLAY_Error * error);
static void runin_join(GLAY_Context * c, size_t fi);

static GLAY_Result generated(GLAY_Context * c, size_t count, GLAY_Pseudo pseudo, GLAY_Error * error) {
  return glay__gen_generated_for(c, count, c->frames[count - 1].node, c->frames[count - 1].style, pseudo, false, error);
}

static GLAY_Result flow_root(GLAY_Context * c, GLAY_NamedFlow * w, size_t flow, GLAY_Error * error);
static GLAY_Result region_box(GLAY_Context * c, size_t count, GLAY_Box * parent, GLAY_Node node, const GMARK_CSS_Computed_Style * style,
    uint64_t version, size_t from, uint64_t number, GLAY_RegionRecord ** out, GLAY_Error * error);

/* One box of it: `*number`, which is then that of the next, or 0 where there is none. */
static GLAY_Result generated_box(GLAY_Context * c, size_t count, GLAY_Node origin, const GMARK_CSS_Computed_Style * origin_style,
    GLAY_Pseudo pseudo, bool moved, uint64_t * number, GLAY_Error * error) {
  const uint64_t fragment = *number;
  *number = 0;
  const Frame * f = &c->frames[count - 1];
  if (f->skips && pseudo != GLAY_PSEUDO_BACKDROP) {
    return GLAY_OK; /* skipped contents (enter()) */
  }
  size_t fi = count - 1;
  GLAY_GenContent g;
  GLAY_Box * b = NULL, * ran_in = NULL; /* the last box of the run-in sequence generated in `b` */
  GMARK_CSS_Flow pf;
  bool nonempty = false, ok = false, letter = false, dropped = false, descend = false;
  size_t from = 0;
  GLAY_Box * part_parent = NULL, * into = NULL; /* `into`: what holds its content */
  bool say = false;
  GLAY_PageUse use; /* where a string() in it is */
  Made made;
  Place place = glay__gen_place_of(c, fi);
  Place in = place;
  GLAY_Result r;
  c->made_box = NULL;
  memset(&g, 0, sizeof g);
  g.node = origin;
  g.pseudo = pseudo;
  g.originating = origin_style;
  g.refuse = glay__gen_content_refuse;
  g.user = c;
  g.named = glay__page_use;
  g.named_user = &use;
  memset(&use, 0, sizeof use);
  use.c = c;
  use.node = origin;
  use.pseudo = pseudo;
  pf = glay__gen_box_flow(c, c->frames[f->block].box);
  if (glay__gen_table_columns_only(c, fi)) {
    if ((r = drops_in_columns(c, origin, pseudo, &pf, &place, &dropped, &descend, error)) != GLAY_OK || dropped || descend) {
      return r; /* nothing but a column makes a box in a column group: no content of `display: contents` does */
    }
  }
  if ((r = glay__gen_element(c, origin, pseudo, &pf, false, GLAY_FILL_NONE, &place, &made, error)) != GLAY_OK) {
    return r;
  }
  if (made.running) {
    return c->running_node ? GLAY_OK : glay__page_pseudo_meet(c, count, origin, pseudo, origin_style, error);
  }
  if (made.floated) {
    return c->running_node ? GLAY_OK : glay__page_pseudo_float_meet(c, count, origin, pseudo, origin_style, error);
  }
  /* Its text is kept where glay__page_text() would not find it in the box of its element. */
  say = (c->paging || c->ref_count) && !c->running_node && (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER) &&
        (made.contents || made.oof || moved || !glay__gen_map_get(&c->map, origin));
  if (made.contents && (c->frames[f->base].slot || c->frames[f->base].after_part)) {
    if (glay__gen_no_content(c, made.style)) {
      gmark_css_computed_free(made.style);
      return GLAY_OK;
    }
    if ((r = glay__gen_table_content(c, fi, origin, pseudo, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
  }
  if (made.contents) {
    /* `display: contents` on the pseudo-element: no box, so its counter properties take no effect (CSS Lists 3, 4.4.3),
       and its content stands in its place: a text run of its style. */
    GLAY_Box * parent = NULL;
    /* Among the children of a flex or grid container its content makes items as it is found (gen_target()): its images are in
       its text's, as in both pinned browsers, where the text makes an item of each ("an inline anonymous replaced element", CSS
       Generated Content 3, 2; csswg-drafts 6532, open). */
    const bool items = c->frames[f->block].flex && !f->inline_in;
    g.style = made.style;
    if ((r = quietly_settable(c, fi, made.style, false, &ok, error)) == GLAY_OK && ok &&
        (r = glay__gen_ensure_ifc(c, f->block, &ok, error)) == GLAY_OK && ok && items) {
      g.box = c->frames[f->block].box;
    }
    else if (r == GLAY_OK && ok && (r = glay__gen_inline_target(c, fi, &parent, error)) == GLAY_OK) {
      r = glay__gen_append_sharing(c, parent, origin, pseudo, &c->inl.text_mode, made.style, made.version, 0, &g.box, error);
    }
    if (r == GLAY_OK) {
      /* Its images, and its text between them, go where its text does: beside that text run, in its place. */
      from = glay__counters_target_count(c->counters);
      glay__gen_begin(c, &g, parent, made.version);
      g.runs = items || c->fl_style != NULL;
      g.items = items;
      c->gen_frame = items ? fi : SIZE_MAX;
      use.place.at = glay__counters_now(c->counters) + 1;
      use.place.around = c->frames[c->frames[fi].block].box;
      use.place.inside = true;
      r = say ? glay__page_say(c, origin, pseudo, made.style, origin_style, &g.said, error) : GLAY_OK;
      r = r != GLAY_OK ? r : glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
    }
    if (r == GLAY_OK && nonempty) {
      /* Its refusals, now that it is known to have text. */
      r = loose_text_check(c, origin, pseudo, made.style, &ok, error);
    }
    if (r == GLAY_OK && nonempty && g.box && !items) {
      r = glay__gen_first_letter_generated(c, parent, g.box, from, &place, error);
    }
    gmark_css_computed_free(made.style);
    return r;
  }
  if (!made.makes_box) {
    return GLAY_OK;
  }
  if (made.run_in && (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE) && !moved &&
      (f->kind == FRAME_BLOCK || f->own_content)) {
    /* A run-in goes into the block box after it when there is one (CSS Display 3, 5): for a ::before, the element's
       first box-generating child, past white space that collapses, elements that make no box and run-ins. It waits
       with the run-in sequence for that box, where runin_emit() generates it; with none it is an inline box here. Its
       counters are then those it reads there, as a run-in element's are. */
    GLAY_Node target = NULL, first = NULL;
    GLAY_Pseudo tp = GLAY_PSEUDO_NONE, fp = GLAY_PSEUDO_NONE;
    Kids k = frame_kids(f);
    gmark_css_computed_free(made.style);
    k.all = f->own_content; /* (its element's box is none of these' parent) */
    kids_first(c, &k, &first, &fp);
    if ((r = following_block(c, fi, first, fp, &target, &tp, error)) != GLAY_OK) {
      return r;
    }
    if (target) {
      if (c->runin_count && (c->runin_target != target || c->runin_target_pseudo != tp)) {
        return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A run-in sequence waits for a block box another one does not", "run-in");
      }
      runin_join(c, fi);
      c->runin_target = target;
      c->runin_target_pseudo = tp;
      return runin_keep(c, origin, NULL, pseudo, error);
    }
    if ((r = glay__gen_element(c, origin, pseudo, &pf, false, GLAY_FILL_NONE, &place, &made, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__gen_table_item(c, fi, origin, pseudo, &made, &part_parent, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    return r;
  }
  if (made.replaced) {
    /* Replaced by its one image (CSS Generated Content 3, 2, `<content-replacement>`): a replaced element of its own
       style, whose counter properties apply and whose content makes no text. */
    GLAY_Box * parent = NULL;
    if ((uint64_t)count + 2 > c->limits.max_depth) {
      gmark_css_computed_free(made.style);
      return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
    }
    if (made.inline_level) {
      if (c->fl_style) {
        glay__gen_fl_cancel(c);
      }
      if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else if (made.oof) {
      if (made.top) {
        parent = glay_box_tree_root(c->boxes);
      }
      else if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else if ((r = glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    if ((r = glay__gen_append(c, parent, origin, pseudo, &made, &b, error)) != GLAY_OK ||
        (r = glay__box_set_replaced(b, &made.rep, error)) != GLAY_OK) {
      return r;
    }
    c->made_box = b;
    g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    g.applies = true;
    g.replaced = true;
    return glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error);
  }
  if ((uint64_t)count + 2 > c->limits.max_depth) {
    gmark_css_computed_free(made.style);
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (made.inline_level) {
    GLAY_Box * parent = NULL;
    if (made.atomic && c->fl_style) {
      glay__gen_fl_cancel(c); /* content before any letter, which its own content's first letter is not (enter()) */
    }
    if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
      gmark_css_computed_free(made.style);
      return r;
    }
    r = glay__gen_append(c, parent, origin, pseudo, &made, &b, error);
    ok = true;
    if (r == GLAY_OK && made.atomic) {
      /* An atomic inline whose inline content is its text, as a block-level one's is. */
      r = quietly_settable(c, fi, made.style, true, &ok, error);
    }
  }
  else {
    GLAY_Box * parent = NULL;
    if (made.top) {
      parent = glay_box_tree_root(c->boxes);
    }
    else if (made.oof) {
      if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    else {
      if ((made.flex || made.part == GLAY_TABLE_BOX_WRAPPER) && c->fl_style && c->fl_frame == f->block) {
        glay__gen_fl_cancel(c); /* a flex container has no first formatted line, and its ancestor's is not after it (walk_loop()) */
      }
      if (part_parent) {
        parent = part_parent;
      }
      else if ((r = glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        return r;
      }
    }
    r = glay__gen_append(c, parent, origin, pseudo, &made, &b, error);
    /* A block container whose inline content is its text: asked quietly now, and aloud once it is known to be text. */
    if (r == GLAY_OK) {
      r = quietly_settable(c, fi, made.style, true, &ok, error);
    }
    if (r == GLAY_OK) {
      into = b;
      r = made.columns ? glay__gen_columns_box(c, b, &into, error) : GLAY_OK;
    }
    if (r == GLAY_OK && c->runin_count && c->runin_target == origin && c->runin_target_pseudo == pseudo) {
      /* The run-in sequence before it (following_block(), runin_emit()) goes in first, "preceding any other boxes
         generated by the contents of the block" (CSS Display 3, 5). */
      r = runin_into_generated(c, count, into, error);
      f = &c->frames[fi]; /* the walk's frames may have moved */
      for (GLAY_Box * k = glay_box_first_child(into); k; k = glay_box_next_sibling(k)) {
        ran_in = k; /* the content's first letter, if the run-ins hold none, is after them */
      }
    }
  }
  if (r != GLAY_OK) {
    return r;
  }
  c->made_box = b;
  if (made.part && (r = glay__gen_table_box(c, origin, pseudo, &made, b, &part_parent, error)) != GLAY_OK) {
    return r;
  }
  if (!into) {
    into = b;
    if (made.columns && (r = glay__gen_columns_box(c, b, &into, error)) != GLAY_OK) {
      return r;
    }
  }
  const GLAY_RegionElement * own = made.skips ? NULL : flowed(c, origin, pseudo);
  bool empty = false; /* it is a region and has no content of its own */
  if (own && !own->own) {
    /* A region, which has no content of its own: its box for its part of the flow is all that is in it but what is floated or positioned
       there by nothing. */
    GLAY_RegionRecord * region = NULL;
    if (own->region) {
      empty = true;
      if (!made.oof && c->fl_style && !made.inline_level) {
        glay__gen_fl_cancel(c);
      }
      if ((r = region_box(c, count, into, origin, (const GMARK_CSS_Computed_Style *)glay_box_style(b), made.version, own->from, 0, &region,
               error)) != GLAY_OK) {
        return r;
      }
    }
    own = NULL;
  }
  if (own) {
    /* It has fragment boxes, and what is in it is in a flow of its own (hollow_enter()). */
    GLAY_RegionElement * e = glay__gen_region_at(&c->regions, origin, pseudo);
    GLAY_NamedFlow * w = &c->regions.flows[e->from];
    GLAY_RegionRecord * region = NULL;
    if (!made.oof && c->fl_style && !made.inline_level) {
      glay__gen_fl_cancel(c);
    }
    e->walked = true;
    if ((r = region_box(c, count, into, origin, (const GMARK_CSS_Computed_Style *)glay_box_style(b), made.version, e->from, fragment, &region,
             error)) != GLAY_OK) {
      return r;
    }
    *number = glay__gen_fragment_more(c, origin, pseudo, fragment) ? fragment + 1 : 0;
    if (e->first_box) {
      return GLAY_OK;
    }
    e->first_box = region;
    if (!w->root && (r = flow_root(c, w, e->from, error)) != GLAY_OK) {
      return r;
    }
    into = w->root;
  }
  if (scroll_pseudo(pseudo)) {
    c->typo_scroll = true;
    if (!glay__gen_seen_add(c->a, &c->typo, origin, 4)) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a scroll marker's element", NULL);
    }
  }
  if (glay__pseudo_scroll_group(pseudo) && c->group_following) {
    return GLAY_OK; /* its counter properties take effect where it is, after its originating element (glay__gen_scroll_group_left()) */
  }
  g.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  g.applies = true;
  g.list_item = made.list_item;
  /* A box that skips its contents (CSS Containment 2, 4) has its counter properties, which are its own, and no text or
     ::marker: its contents are its generated content and its marker. */
  g.box = ok && !made.skips && !empty && !glay__pseudo_scroll_group(pseudo) ? into : NULL; /* a marker group holds its markers */
  g.runs = made.columns || own; /* (the column flow, or that of fragment boxes, is no pseudo-element's box, whose text would be its own) */
  glay__gen_begin(c, &g, into, made.version);
  if (made.flex || (own && c->regions.flows[own->from].frame->flex)) {
    c->gen_flex = g.runs = g.items = true;
    c->gen_split = !glay__legacy_box(&c->props, g.style);
  }
  if (glay__gen_tabular(made.part)) {
    /* Its content is in an anonymous cell, made when some is found. A column has none. */
    c->gen_part = glay__box_table(part_parent)->part;
    c->gen_box = part_parent;
    g.runs = g.items = true;
    if (made.part == GLAY_TABLE_BOX_COLUMN || made.part == GLAY_TABLE_BOX_COLUMN_GROUP) {
      g.box = NULL;
    }
  }
  /* A pending ::first-letter looks in its text: an inline box's, in the box (CSS Pseudo 4, 3.2), or a block box's that
     begins the first formatted line, as a block child's does (glay__gen_element()), its text then being the block's first line. */
  letter = c->fl_style && !made.atomic && !made.oof && (made.inline_level || c->fl_frame == f->block);
  if (letter) {
    if (made.inline_level) {
      /* In the box: it is the inline box the letter's would be in. */
      place_enter(c, &in, g.style);
      in.parent = g.style;
    }
    else {
      /* The block container its text is the inline content of, checked by the caller (glay__gen_container_check()). */
      memset(&in, 0, sizeof in);
      in.container = g.style;
      in.block = SIZE_MAX;
      in.ruby = in.inlinifies = glay__ruby_role_of(&c->props, g.style) == GLAY_RUBY_PRINCIPAL;
    }
    from = glay__counters_target_count(c->counters);
    g.runs = true;
  }
  use.place.box = b;
  use.place.at = glay__counters_now(c->counters) + 1;
  use.place.around = c->frames[c->frames[fi].block].box;
  if ((say && (r = glay__page_say(c, origin, pseudo, g.style, origin_style, &g.said, error)) != GLAY_OK) ||
      (r = glay__counters_pseudo(c->counters, &c->props, &g, &nonempty, error)) != GLAY_OK) {
    return r;
  }
  if (letter) {
    if (g.box && (r = glay__gen_first_letter_generated(c, into, ran_in, from, &in, error)) != GLAY_OK) {
      return r;
    }
    if (!made.inline_level && c->fl_style) {
      /* Its first formatted line had no letter, or it has none: then neither has the block it is in (enter()). */
      glay__gen_fl_cancel(c);
    }
  }
  if (made.list_item && ok && !made.skips &&
      (pseudo == GLAY_PSEUDO_BEFORE || pseudo == GLAY_PSEUDO_AFTER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_BEFORE ||
          pseudo == GLAY_PSEUDO_DETAILS_CONTENT_AFTER)) {
    /* A list item ::before or ::after has a ::before::marker or ::after::marker (CSS Lists 3, 3.1), after its own
       counters, which increment list-item. An outside one makes the line box of a list item with no text. */
    if ((r = glay__gen_marker(c, fi, own ? into : b, generated_marker(pseudo), g.style, error)) != GLAY_OK) {
      return r;
    }
    GLAY_Box * marker = glay__box_last_child(into);
    if (marker && glay__pseudo_marker(glay_box_pseudo(marker))) {
      glay__box_move_to_start(marker); /* it is before the text, which is in boxes of its own where the box has columns, images or fragment boxes */
    }
    nonempty = nonempty || glay_box_first_child(own ? into : b) != NULL;
  }
  if ((!made.inline_level || made.atomic) && nonempty) {
    GMARK_CSS_Flow own = gmark_css_computed_flow(g.style);
    if (!ok) {
      /* Its text cannot be set: say why, aloud. */
      return glay__gen_container_check(c, origin, pseudo, g.style, &own, &ok, error);
    }
    return glay__gen_container_check(c, origin, pseudo, g.style, &own, &ok, error);
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_generated_for(GLAY_Context * c, size_t count, GLAY_Node origin, const GMARK_CSS_Computed_Style * origin_style,
    GLAY_Pseudo pseudo, bool moved, GLAY_Error * error) {
  uint64_t number = 1;
  GLAY_Result r;
  do {
    r = generated_box(c, count, origin, origin_style, pseudo, moved, &number, error);
  } while (r == GLAY_OK && number);
  return r;
}

static GLAY_Result runin_emit(GLAY_Context * c, size_t count, GLAY_Error * error);

/* The walk has just pushed frame `count - 1`: its element's counters (when it generates a box), then its ::marker, the
   run-in sequence that goes into it, and its ::before. */
static GLAY_Result enter(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  GLAY_Result r = GLAY_OK;
  if (f->fragment && flowed(c, f->node, f->pseudo)->first_box) {
    /* A fragment box after the one its element's content went into the flow from: the element's counters and its marker were met there. */
    return glay__counters_element(c->counters, &c->props, NULL, false, error);
  }
  if (c->paging && !c->running_node && (count == 1 || (count == 2 && c->frames[0].aside == FRAME_ROOTS))) {
    glay__counters_footnotes(c->counters); /* (this is the root element) */
  }
  if (f->style_contain && f->kind != FRAME_CONTENTS && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) {
    return r;
  }
  /* What is in an element with no box is in the box around that element, and the counters it makes are for what follows in
     that box: the Working Group had counters go by the box tree (csswg-drafts #674), as both pinned browsers do here. */
  if (f->pseudo == GLAY_PSEUDO_NONE) {
    glay__page_note_counts(c, f->node);
  }
  GLAY_BoxItem item = {0};
  if (f->list_item) {
    item.kind = 1;
    item.before_had = glay__counters_item(c->counters, &item.before);
  }
  if (f->kind != FRAME_CONTENTS && (r = glay__counters_element(c->counters, &c->props, f->style, f->list_item,
           error)) != GLAY_OK) {
    return r;
  }
  if (f->list_item) {
    item.after_had = glay__counters_item(c->counters, &item.after);
  }
  c->marker_custom = false;
  /* (A table's part is entered at its slot, above the frame that has its element's box.) */
  const size_t own = c->frames[count - 1].slot ? count - 2 : count - 1;
  glay__counters_stand(c->counters, &c->frames[own].inside);
  c->frames[own].inside_set = true;
  if (f->node == c->running_node && f->pseudo == GLAY_PSEUDO_NONE && c->running_note != GLAY_NOTE_NONE && c->running_note != GLAY_NOTE_FLOAT && !f->skips &&
      (r = glay__gen_marker(c, count - 1, NULL, GLAY_PSEUDO_FOOTNOTE_MARKER, f->style, error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1];
  if ((r = glay__gen_scroll_marker(c, count, count - 1, f->node, f->pseudo, f->style,
           f->kind == FRAME_CONTENTS ? GLAY_POSITION_STATIC : glay__position(&c->props, f->style),
           f->pseudo == GLAY_PSEUDO_NONE && top_rendered(c, f->node, f->style), error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1];
  if (f->skips) {
    /* `content-visibility: hidden` (CSS Containment 2, 4): no ::marker, ::before, ::after or children. No run-in sequence
       waits for this block: its layout containment makes it establish an independent formatting context, which a
       run-in does not join (following_block()). */
    return GLAY_OK;
  }
  if (f->fragment) {
    /* What is in the boxes is in the element's flow, its pseudo-elements too (hollow_enter()). No run-in sequence waits for one: a
       fragmentation container establishes an independent formatting context (following_block()). */
    return GLAY_OK;
  }
  /* The default summary's and the ::details-content's ::marker are pseudo-elements of their own (glay__gen_pseudo_of()). */
  if (f->list_item && glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_MARKER) != GLAY_PSEUDO_NONE) {
    GLAY_CounterStand before, after;
    glay__counters_stand(c->counters, &before);
    if ((r = glay__gen_marker(c, count - 1, NULL, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_MARKER), f->style, error)) != GLAY_OK) {
      return r;
    }
    glay__counters_stand(c->counters, &after);
    if (after.quotes == before.quotes) {
      /* The marker reads its number, and is no part of the content, which is what frame_alone() asks of. */
      c->frames[count - 1].inside.touches += after.touches - before.touches;
    }
  }
  if (c->frames[own].element && c->frames[own].kind != FRAME_CONTENTS) {
    if (item.kind && (c->marker_custom || (item.before_had && item.before == INT64_MIN) ||
                         (item.after_had && item.after == INT64_MIN))) {
      item.kind = 2;
    }
    glay__box_set_item(c->frames[own].element, &item);
  }
  f = &c->frames[count - 1];
  if (c->runin_count && f->node == c->runin_target && f->pseudo == c->runin_target_pseudo && f->kind == FRAME_BLOCK &&
      (r = runin_emit(c, count, error)) != GLAY_OK) {
    return r;
  }
  f = &c->frames[count - 1]; /* the run-ins' walk may have moved the frames */
  /* A details' slot has its own ::before and ::after; its default summary has none (no selector reaches it). */
  return glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE) != GLAY_PSEUDO_NONE
             ? generated(c, count, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE), error)
             : GLAY_OK;
}

static GLAY_Result scan_push(GLAY_Context * c, size_t depth, const Kids * k, bool in_inline, GLAY_Error * error) {
  if ((uint64_t)depth + 2 > c->limits.max_depth) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
  }
  if (depth == c->scan_cap) {
    size_t cap = c->scan_cap ? c->scan_cap * 2 : 32;
    Scan * grown = (Scan *)c->a->realloc_fn(c->a->ctx, c->scan, cap * sizeof *grown);
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking the tree", NULL);
    }
    c->scan = grown;
    c->scan_cap = cap;
  }
  c->scan[depth].kids = *k;
  c->scan[depth].stage = SCAN_BEFORE;
  c->scan[depth].in_inline = in_inline;
  c->scan[depth].inlinifies = false;
  kids_first(c, k, &c->scan[depth].at, &c->scan[depth].at_pseudo);
  return GLAY_OK;
}

/* The boxes before scroll container `n`: a marker group that precedes it, which `into` keeps, then its buttons (CSS
   Overflow 5). */
static GLAY_Result scroll_boxes_before(GLAY_Context * c, size_t count, GLAY_Node n, GLAY_Pseudo np, const GMARK_CSS_Computed_Style * style,
    Frame * into, GLAY_Error * error) {
  GLAY_Result r = glay__gen_group_wanted(c, style) == 1 ? glay__gen_scroll_group(c, count, n, np, style, false, into, error) : GLAY_OK;
  return r == GLAY_OK ? glay__gen_scroll_buttons(c, count, n, np, style, error) : r;
}

/* The one scan under prescan() and glay__gen_run_mixed(): from the entry at the bottom of the scan's stack on, a ::before,
   the kids, an ::after, and those of each `display: contents` element and inline box among them, until one is block-level
   (`*mixed`) or, with `in` not NONE, is a part that ends a run of what is no part of `in` (`*ended`). A part of a table
   is block-level through the anonymous table that goes round it; in an inline box, that is an inline-table. */
static GLAY_Result scan(GLAY_Context * c, const GMARK_CSS_Flow * flow, const Place * place, GLAY_TableBoxPart in, bool * mixed, bool * ended,
    GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  size_t depth = 1;
  GLAY_Result r = GLAY_OK;
  while (r == GLAY_OK && depth && !*mixed && !*ended) {
    Scan * sc = &c->scan[depth - 1];
    const bool in_inline = sc->in_inline;
    Place at = *place;
    GLAY_Node n = sc->kids.node;
    GLAY_Pseudo np = GLAY_PSEUDO_NONE;
    bool kid = false;
    Made m;
    at.inlinifies = at.inlinifies || sc->inlinifies;
    if (sc->stage == SCAN_KIDS) {
      n = sc->at;
      np = sc->at_pseudo;
      if (!n) {
        sc->stage = SCAN_AFTER;
        continue;
      }
      kids_next(c, &sc->kids, n, np, &sc->at, &sc->at_pseudo);
      if (t->kind(t->user, n) != GLAY_NODE_ELEMENT) {
        continue;
      }
      kid = true;
    }
    else if (sc->stage == SCAN_END) {
      depth--;
      continue;
    }
    else if (sc->kids.bare) {
      sc->stage++;
      continue;
    }
    else {
      np = glay__gen_pseudo_of(sc->kids.pseudo, sc->stage == SCAN_BEFORE ? GLAY_PSEUDO_BEFORE : GLAY_PSEUDO_AFTER);
      sc->stage++;
      if (np == GLAY_PSEUDO_NONE) {
        continue;
      }
    }
    if ((r = glay__gen_element(c, n, np, flow, false, GLAY_FILL_NONE, &at, &m, error)) != GLAY_OK) {
      break;
    }
    if (m.footnote) {
      kid = false; /* its call has no kids */
      if ((r = glay__gen_element(c, n, GLAY_PSEUDO_FOOTNOTE_CALL, flow, false, GLAY_FILL_NONE, &at, &m, error)) != GLAY_OK) {
        break;
      }
    }
    if (m.part && m.part != GLAY_TABLE_BOX_WRAPPER) {
      if (!in_inline) {
        *ended = in && (m.part == GLAY_TABLE_BOX_CELL || glay__gen_table_proper(in, m.part));
        *mixed = !*ended;
      }
      else if (kid && glay__gen_scroll_container_made(c, n, np, &m)) {
        /* A cell that scrolls has its marker group and buttons beside its anonymous table, not in it. */
        r = glay__gen_scroll_boxes_block(c, n, np, m.style, flow, &at, mixed, error);
      }
      gmark_css_computed_free(m.style);
      continue;
    }
    *mixed = m.makes_box && !m.inline_level && !m.oof;
    if (kid && !*mixed && glay__gen_scroll_container_made(c, n, np, &m)) {
      r = glay__gen_scroll_boxes_block(c, n, np, m.style, flow, &at, mixed, error);
    }
    if (m.makes_box && m.inline_level) {
      place_enter(c, &at, m.style);
    }
    gmark_css_computed_free(m.style);
    if (r == GLAY_OK && kid && !*mixed && !m.replaced && !m.br && !m.wbr && (m.contents || (m.inline_level && !m.atomic))) {
      /* Into it: an element's pseudo-elements and its kids. (A break has none, whatever the tree has in it.) */
      Kids into;
      if (np == GLAY_PSEUDO_NONE) {
        into = element_kids(c, n);
      }
      else {
        Kids up = element_kids(c, n);
        into = np == GLAY_PSEUDO_DETAILS_CONTENT ? slot_kids(&up) : up;
        into.pseudo = np;
        into.details = false;
      }
      if ((r = scan_push(c, depth, &into, in_inline || m.inline_level, error)) == GLAY_OK) {
        c->scan[depth].inlinifies = at.inlinifies;
        depth++;
      }
    }
  }
  return r;
}

/* Whether the box of `kids` (a block container of flow `flow` and style `style`) has a block-level box among its
   inline-level content: an item, an element's ::before or ::after, or one of theirs inside `display: contents` or
   inside an inline box, in the order kids_first() and kids_next() give. Asked quietly, of the predicate the walk uses. */
static GLAY_Result prescan(GLAY_Context * c, const Kids * kids, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GenMath math, bool * mixed, GLAY_Error * error) {
  Place place;
  bool was = c->quiet, ended = false;
  GLAY_Result r;
  memset(&place, 0, sizeof place);
  place.container = style;
  place.block = SIZE_MAX;
  place.math = math;
  place.inlinifies = glay__ruby_role_of(&c->props, style) == GLAY_RUBY_PRINCIPAL;
  *mixed = false;
  if ((r = scan_push(c, 0, kids, false, error)) != GLAY_OK) {
    return r;
  }
  c->quiet = true;
  r = scan(c, flow, &place, GLAY_TABLE_BOX_NONE, mixed, &ended, error);
  c->quiet = was;
  return r;
}

GLAY_Result glay__gen_run_mixed(GLAY_Context * c, size_t fi, int stage, GLAY_Node n, GLAY_Pseudo pseudo, GLAY_TableBoxPart in,
    bool * mixed, GLAY_Error * error) {
  GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[c->frames[fi].block].box);
  Place place = glay__gen_place_of(c, fi);
  bool was = c->quiet, ended = false;
  GLAY_Result r = GLAY_OK;
  place.block = SIZE_MAX;
  *mixed = false;
  c->quiet = true;
  for (size_t j = fi; r == GLAY_OK; j--) {
    Kids kids = frame_kids(&c->frames[j]);
    if ((r = scan_push(c, 0, &kids, false, error)) != GLAY_OK) {
      break;
    }
    if (stage != SCAN_BEFORE) {
      c->scan[0].at = n;
      c->scan[0].at_pseudo = pseudo;
      c->scan[0].stage = stage;
    }
    r = scan(c, &pf, &place, in, mixed, &ended, error);
    if (r != GLAY_OK || *mixed || ended || c->frames[j].kind != FRAME_CONTENTS) {
      break;
    }
    /* On after the `display: contents` element. */
    kids = frame_kids(&c->frames[j - 1]);
    kids_next(c, &kids, c->frames[j].node, c->frames[j].pseudo, &n, &pseudo);
    stage = SCAN_KIDS;
  }
  c->quiet = was;
  return r;
}

/* Whether pseudo-element `pseudo` (a ::before or ::after, or a slot's) of frame `fi`'s element is a block box that
   establishes no independent formatting context, one a run-in sequence before it goes into (CSS Display 3, 5): `*out`
   the element if so, else NULL. A run-in one is inline-level, part of the sequence; a frame whose contents are skipped
   is never one a sequence waits for (enter()). `fi` is an element's frame or a slot's, the frames a run-in sequence is
   among the children of, so `pseudo` is one (glay__gen_pseudo_of() gives none for a pseudo-element's own frame). Asked quietly. */
static GLAY_Result pseudo_block(GLAY_Context * c, size_t fi, GLAY_Pseudo pseudo, GLAY_Node * out, GLAY_Error * error) {
  const Frame * f = &c->frames[fi];
  GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[f->block].box);
  Place place = glay__gen_place_of(c, fi);
  bool was = c->quiet;
  Made m;
  GLAY_Result r;
  *out = NULL;
  place.block = SIZE_MAX;
  c->quiet = true;
  r = glay__gen_element(c, f->node, pseudo, &pf, false, GLAY_FILL_NONE, &place, &m, error);
  c->quiet = was;
  if (r != GLAY_OK) {
    return r;
  }
  gmark_css_computed_free(m.style);
  /* Only a block-level block container takes a block mode (one that makes no box has none), and the first of each
     fill's establishes no independent formatting context (glay__gen_element()). */
  if (m.mode == &c->block_modes[0][0] || m.mode == &c->block_modes[1][0] || m.mode == &c->block_modes[2][0]) {
    *out = f->node;
  }
  return GLAY_OK;
}

/* A block box after a run-in sequence, from `s` on among the children of frame `fi`'s element: the first that
   generates a box, past white space that collapses, elements that generate none and other run-ins, when that is a block
   box that establishes no independent formatting context (CSS Display 3, 5: "immediately followed by a block box that
   does not establish a new block formatting context"). Past the last child the box after them is the element's
   ::after, a sibling of its children's boxes: `*out` is then the element and `*outp` its ::after (or its slot's).
   `*out` NULL: there is none. Asked quietly, of the predicate the walk uses. */
static GLAY_Result following_block(GLAY_Context * c, size_t fi, GLAY_Node s, GLAY_Pseudo sp, GLAY_Node * out, GLAY_Pseudo * outp,
    GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const Frame * f = &c->frames[fi];
  Kids kids = frame_kids(f);
  GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[f->block].box);
  Place place = glay__gen_place_of(c, fi);
  bool was = c->quiet;
  GLAY_Result r = GLAY_OK;
  place.block = SIZE_MAX;
  *out = NULL;
  *outp = GLAY_PSEUDO_NONE;
  c->quiet = true;
  for (; s; kids_next(c, &kids, s, sp, &s, &sp)) {
    GLAY_NodeKind kind = t->kind(t->user, s);
    if (kind == GLAY_NODE_TEXT) {
      const char * text = NULL;
      size_t len = 0;
      uint64_t version = 0;
      if ((r = t->text(t->user, s, &text, &len, &version, error)) != GLAY_OK) {
        break;
      }
      if (!len || glay__inline_collapsible(&c->inl, f->style, text, len)) {
        continue;
      }
      break;
    }
    if (kind == GLAY_NODE_ELEMENT) {
      Made m;
      bool block;
      if ((r = glay__gen_element(c, s, sp, &pf, false, s == c->body && sp == GLAY_PSEUDO_NONE ? GLAY_FILL_BODY : GLAY_FILL_NONE, &place, &m,
               error)) != GLAY_OK) {
        break;
      }
      gmark_css_computed_free(m.style);
      if (m.footnote) {
        break; /* its call is in the line the run-in would be in */
      }
      if (!m.makes_box && !m.contents) {
        continue;
      }
      if (m.makes_box && (m.run_in || m.oof)) {
        continue; /* an out-of-flow box is not in flow, and one between run-ins is in their sequence (CSS Display 3, 5) */
      }
      block = m.makes_box && !m.inline_level &&
          (m.mode == &c->block_modes[0][0] || m.mode == &c->block_modes[1][0] || m.mode == &c->block_modes[2][0]);
      *out = block ? s : NULL;
      *outp = block ? sp : GLAY_PSEUDO_NONE;
      break;
    }
    break;
  }
  c->quiet = was;
  /* The loop breaks on the item that ends the search; it ends with `s` NULL when the children ran out first. */
  if (r == GLAY_OK && !s && (r = pseudo_block(c, fi, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER), out, error)) == GLAY_OK && *out) {
    *outp = glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER);
  }
  return r;
}

static GLAY_Result walk_loop(GLAY_Context * c, size_t * countp, size_t floor, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error);

/* What the content of the element whose frame `f` is did to counters and quotes, kept on its box. Content reaches nothing
   outside it where it does nothing to them, or where no counter was in scope as it began and it has no quotes: then
   every counter it reads or changes is made in it. */
static void frame_alone(GLAY_Context * c, const Frame * f) {
  GLAY_CounterStand now;
  if (!f->element || !f->inside_set) {
    return;
  }
  glay__counters_stand(c->counters, &now);
  glay__box_set_reach(f->element, now.touches == f->entered, now.touches == f->inside.touches,
      f->inside.none_in_scope && now.quotes == f->inside.quotes);
  /* (The starting value of a reversed() counter of the element's own counts what its following siblings do to it too.) */
  glay__box_set_contained(f->element, now.quotes == f->quoted && glay__counters_contained(c->counters, f->entered, f->births) &&
          !glay__counters_reaches_on(c->counters, f->births),
      now.absent_items != f->absent);
  if (!c->paging && !c->running_node) { /* (a page's counters go on after its boxes) */
    glay__counters_own(c->counters, f->births, f->element, false);
  }
}

/* Whether another run-in follows `n` among the children of frame `fi`'s element, past what a run-in sequence holds:
   white space that collapses, elements that make no box and out-of-flow boxes. Asked quietly. */
static GLAY_Result runin_follows(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo np, bool * follows, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const Frame * f = &c->frames[fi];
  Kids kids = frame_kids(f);
  GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[f->block].box);
  Place place = glay__gen_place_of(c, fi);
  bool was = c->quiet;
  GLAY_Node s = NULL;
  GLAY_Pseudo sp = GLAY_PSEUDO_NONE;
  GLAY_Result r = GLAY_OK;
  place.block = SIZE_MAX;
  *follows = false;
  c->quiet = true;
  for (kids_next(c, &kids, n, np, &s, &sp); s; kids_next(c, &kids, s, sp, &s, &sp)) {
    GLAY_NodeKind kind = t->kind(t->user, s);
    if (kind == GLAY_NODE_TEXT) {
      const char * text = NULL;
      size_t len = 0;
      uint64_t version = 0;
      if ((r = t->text(t->user, s, &text, &len, &version, error)) != GLAY_OK ||
          (len && !glay__inline_collapsible(&c->inl, f->style, text, len))) {
        break;
      }
      continue;
    }
    if (kind == GLAY_NODE_ELEMENT) {
      Made m;
      if ((r = glay__gen_element(c, s, sp, &pf, false, GLAY_FILL_NONE, &place, &m, error)) != GLAY_OK) {
        break;
      }
      gmark_css_computed_free(m.style);
      if ((!m.makes_box && !m.contents) || (m.makes_box && m.oof)) {
        continue;
      }
      *follows = m.makes_box && m.run_in;
    }
    break;
  }
  c->quiet = was;
  return r;
}

/* Mark frame `fi`'s box mixed where run-in element `n` (or its pseudo-element `np`) is a scroll container that puts a
   block box beside itself. Asked quietly. */
static GLAY_Result runin_boxes_block(GLAY_Context * c, size_t fi, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error) {
  GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[c->frames[fi].block].box);
  Place place = glay__gen_place_of(c, fi);
  const bool was = c->quiet;
  bool mixed = false;
  Made m;
  GLAY_Result r;
  place.block = SIZE_MAX;
  c->quiet = true;
  if ((r = glay__gen_element(c, n, np, &pf, false, GLAY_FILL_NONE, &place, &m, error)) == GLAY_OK) {
    if (glay__gen_scroll_container_made(c, n, np, &m)) {
      r = glay__gen_scroll_boxes_block(c, n, np, m.style, &pf, &place, &mixed, error);
    }
    gmark_css_computed_free(m.style);
  }
  c->quiet = was;
  c->frames[fi].mixed = c->frames[fi].mixed || mixed;
  return r;
}

/* Generate the run-in sequence waiting for the block box of frame `count - 1` (CSS Display 3, 5): "inserted as direct
   children of the block box's first inline formatting context ... before that box's contents". When the box's content
   starts with another such block box, that one's first inline formatting context is the first, and the sequence waits
   for it. Each run-in is walked where it now is, as an inline-level box of this box's inline formatting context. */
static GLAY_Result runin_emit(GLAY_Context * c, size_t count, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style ** styles;
  GLAY_Pseudo * before;
  GLAY_Node * list;
  size_t k;
  GLAY_Result r;
  if (c->frames[count - 1].mixed) {
    /* The sequence goes "preceding any other boxes generated by the contents of the block (including the box generated
       by the ::before pseudo-element, if any)", so the box after it is the ::before when that is a block box, else the
       first of the children (or, past them, the ::after: following_block()). */
    const Frame * f = &c->frames[count - 1];
    GLAY_Node next = NULL, first = NULL;
    GLAY_Pseudo np = GLAY_PSEUDO_NONE, fp = GLAY_PSEUDO_NONE;
    Kids kids = frame_kids(f);
    if ((r = pseudo_block(c, count - 1, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE), &next, error)) != GLAY_OK) {
      return r;
    }
    if (next) {
      np = glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_BEFORE);
    }
    else {
      kids_first(c, &kids, &first, &fp);
      if ((r = following_block(c, count - 1, first, fp, &next, &np, error)) != GLAY_OK) {
        return r;
      }
    }
    if (next) {
      c->runin_target = next;
      c->runin_target_pseudo = np;
      return GLAY_OK;
    }
  }
  /* The boxes from the one that takes the sequence up to the one the run-ins are children of hold what is not their
     element's (gen_list.c). */
  {
    const Frame * from = &c->frames[c->runin_top];
    const GLAY_Box * stop = from->element ? from->element : from->box;
    for (GLAY_Box * b = c->frames[count - 1].box; b && b != stop; b = (GLAY_Box *)glay__mutable(glay_box_parent(b))) {
      glay__box_set_ran_in(b);
    }
  }
  list = c->runin;
  styles = c->runin_text;
  before = c->runin_before;
  k = c->runin_count;
  c->runin = NULL;
  c->runin_text = NULL;
  c->runin_before = NULL;
  c->runin_count = c->runin_cap = 0;
  c->runin_target = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  /* White space after the last run-in is not between two: it stays where it was, where it collapses (at the end of a
     line, or between block-level boxes, where it makes no box). */
  while (k && styles[k - 1]) {
    k--;
  }
  r = GLAY_OK;
  /* A run-in that is a scroll container has block boxes beside it (its marker group and buttons), which the box then
     holds among the run-ins' inline content: asked first, so that they are wrapped from the start. */
  for (size_t i = 0; i < k && r == GLAY_OK && !c->frames[count - 1].mixed; i++) {
    if (!styles[i]) {
      r = runin_boxes_block(c, count - 1, list[i], before[i], error);
    }
  }
  for (size_t i = 0; i < k && r == GLAY_OK; i++) {
    size_t at = count;
    if (styles[i]) {
      r = glay__gen_text_styled(c, count - 1, list[i], styles[i], error);
      continue;
    }
    if (before[i] != GLAY_PSEUDO_NONE) {
      /* An element's run-in ::before, or its slot's, generated here from the element's style (the originating style,
         which only a marker reads: GLAY_GenContent). */
      GMARK_CSS_Computed_Style * os = NULL;
      uint64_t ov = 0;
      if ((r = glay__gen_style(c, list[i], GLAY_PSEUDO_NONE, &os, &ov, error)) == GLAY_OK) {
        r = os ? glay__gen_generated_for(c, count, list[i], os, before[i], true, error)
               : glay__gen_fail(error, GLAY_ERR_INVALID, "The styled tree gave no style for an element it gave one before", "style");
      }
      gmark_css_computed_free(os);
      continue;
    }
    c->runin_emitting = list[i];
    r = walk_loop(c, &at, count, list[i], GLAY_PSEUDO_NONE, error);
    c->runin_emitting = NULL;
  }
  c->a->free_fn(c->a->ctx, list);
  c->a->free_fn(c->a->ctx, (void *)styles);
  c->a->free_fn(c->a->ctx, before);
  return r;
}

/* Generate the run-in sequence waiting for block pseudo-element box `b` of frame `count - 1`'s element (its ::before or
   ::after, which no frame of the walk is for): in a frame of its own above that one, as runin_emit() generates it into an
   element's box, before the pseudo-element's own content. A pending ::first-letter looks in the run-ins' text as the
   walk sets it, and then (if they hold none) in the content after them (glay__gen_generated_for()). */
static GLAY_Result runin_into_generated(GLAY_Context * c, size_t count, GLAY_Box * b, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  Frame fr;
  GLAY_Result r;
  memset(&fr, 0, sizeof fr);
  fr.node = c->runin_target;
  fr.pseudo = c->runin_target_pseudo;
  fr.kind = FRAME_BLOCK;
  fr.box = b;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  fr.block = count;
  fr.align = f->align;
  fr.summary = f->summary;
  if ((r = glay__gen_push(c, count, &fr, error)) != GLAY_OK) {
    return r;
  }
  return runin_emit(c, count + 1, error);
}

/* Keep `n` in the waiting run-in sequence: a run-in (`text_style` NULL), or white space after one in that style;
   `before` the run-in's ::before (::GLAY_PSEUDO_BEFORE, or a details' slot's), or ::GLAY_PSEUDO_NONE for `n` itself. */
static GLAY_Result runin_keep(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * text_style, GLAY_Pseudo before,
    GLAY_Error * error) {
  if (c->runin_count == c->runin_cap) {
    size_t cap = c->runin_cap ? c->runin_cap * 2 : 8;
    GLAY_Node * grown = (GLAY_Node *)c->a->realloc_fn(c->a->ctx, c->runin, cap * sizeof *grown);
    const GMARK_CSS_Computed_Style ** styles;
    GLAY_Pseudo * flags;
    if (!grown) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin = grown;
    styles = (const GMARK_CSS_Computed_Style **)c->a->realloc_fn(c->a->ctx, (void *)c->runin_text, cap * sizeof *styles);
    if (!styles) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin_text = styles;
    flags = (GLAY_Pseudo *)c->a->realloc_fn(c->a->ctx, c->runin_before, cap * sizeof *flags);
    if (!flags) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
    }
    c->runin_before = flags;
    c->runin_cap = cap;
  }
  c->runin[c->runin_count] = n;
  c->runin_text[c->runin_count] = text_style;
  c->runin_before[c->runin_count] = before;
  c->runin_count++;
  return GLAY_OK;
}

/* A run-in of frame `fi`'s joins the sequence, which begins here where none waits. One that waits from a frame round
   this one is for the same block box, which this frame's element is round: the white space after its last run-in is
   then not between two (runin_emit()). */
static void runin_join(GLAY_Context * c, size_t fi) {
  if (!c->runin_count) {
    c->runin_top = fi;
  }
  else if (c->runin_frame != fi) {
    while (c->runin_count && c->runin_text[c->runin_count - 1]) {
      c->runin_count--;
    }
  }
  c->runin_frame = fi;
}

/* The walk is about to go into element `n`, or pseudo-element `np`, whose frame `fr` is to be: a sequence that waits
   for another box, which is a sibling of this element's, is set aside until it is left, so that the run-ins in it wait
   for boxes of their own. */
static GLAY_Result runin_aside(GLAY_Context * c, Frame * fr, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error) {
  GenPending * p;
  fr->waiting = NULL;
  if (!c->runin_count || (n == c->runin_target && np == c->runin_target_pseudo)) {
    return GLAY_OK;
  }
  if (!(p = (GenPending *)c->a->calloc_fn(c->a->ctx, 1, sizeof *p))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a run-in sequence", NULL);
  }
  p->runin = c->runin;
  p->runin_text = c->runin_text;
  p->runin_before = c->runin_before;
  p->runin_count = c->runin_count;
  p->runin_cap = c->runin_cap;
  p->runin_frame = c->runin_frame;
  p->runin_top = c->runin_top;
  p->runin_target = c->runin_target;
  p->runin_target_pseudo = c->runin_target_pseudo;
  c->runin = NULL;
  c->runin_text = NULL;
  c->runin_before = NULL;
  c->runin_count = c->runin_cap = 0;
  c->runin_target = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  fr->waiting = p;
  return GLAY_OK;
}

/* Take up again what runin_aside() set aside for `fr`, whose element has been left. */
static void runin_back(GLAY_Context * c, Frame * fr) {
  GenPending * p = fr->waiting;
  if (!p) {
    return;
  }
  c->a->free_fn(c->a->ctx, c->runin);
  c->a->free_fn(c->a->ctx, (void *)c->runin_text);
  c->a->free_fn(c->a->ctx, c->runin_before);
  c->runin = p->runin;
  c->runin_text = p->runin_text;
  c->runin_before = p->runin_before;
  c->runin_count = p->runin_count;
  c->runin_cap = p->runin_cap;
  c->runin_frame = p->runin_frame;
  c->runin_top = p->runin_top;
  c->runin_target = p->runin_target;
  c->runin_target_pseudo = p->runin_target_pseudo;
  c->a->free_fn(c->a->ctx, p);
  fr->waiting = NULL;
}

/* A run-in element `n` of block frame `fi`: whether it waits for the block box after it, and if so it is kept. */
static GLAY_Result runin_defer(GLAY_Context * c, size_t fi, GLAY_Node n, bool * deferred, GLAY_Error * error) {
  GLAY_Node target = NULL, next = NULL;
  GLAY_Pseudo tp = GLAY_PSEUDO_NONE, np = GLAY_PSEUDO_NONE;
  Kids k = frame_kids(&c->frames[fi]);
  GLAY_Result r;
  *deferred = false;
  if (n == c->runin_emitting || (c->frames[fi].kind != FRAME_BLOCK && !c->frames[fi].own_content)) {
    return GLAY_OK; /* being generated where it goes; or not a block container's child, where it is inline-level */
  }
  if (c->frames[fi].aside == FRAME_FLOW) {
    return glay__gen_refuse(c, n, GLAY_PSEUDO_NONE, "display: run-in at the top of a named flow", "7.Z2b", error);
  }
  kids_next(c, &k, n, GLAY_PSEUDO_NONE, &next, &np);
  if ((r = following_block(c, fi, next, np, &target, &tp, error)) != GLAY_OK || !target) {
    return r;
  }
  if (c->runin_count && (c->runin_target != target || c->runin_target_pseudo != tp)) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A run-in sequence waits for a block box another one does not", "run-in");
  }
  runin_join(c, fi);
  if ((r = runin_keep(c, n, NULL, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
    return r;
  }
  c->runin_target = target;
  c->runin_target_pseudo = tp;
  *deferred = true;
  return GLAY_OK;
}

/* The first item of frame `count - 1`, just entered. The default summary's kid is its text, the layout context's
   (GLAY_ContextOptions::details_summary), given here as an `img` gives the text it represents: a text run of the
   details in the default summary's style. */
static GLAY_Result kids_enter(GLAY_Context * c, size_t count, GLAY_Node * n, GLAY_Pseudo * np, GLAY_Error * error) {
  const Frame * f = &c->frames[count - 1];
  Kids kids = frame_kids(f);
  GLAY_Result r;
  if (f->pseudo == GLAY_PSEUDO_DEFAULT_SUMMARY &&
      (r = text_given(c, count - 1, f->node, f->style, c->summary_text, c->summary_length, 0, error)) != GLAY_OK) {
    return r;
  }
  kids.all = !hollow(c, f->node, f->pseudo); /* the walk meets what goes into a named flow too */
  kids_first(c, &kids, n, np);
  return GLAY_OK;
}

/* ---- named flows (gen_region.h) ---- */

/* Exchange what the context keeps between two items and `p`. */
static void pending_swap(GLAY_Context * c, GenPending * p) {
  const GenPending was = {c->leads, c->lead_count, c->lead_cap, c->lead_box, c->spaces, c->space_count, c->space_cap, c->runin, c->runin_text,
      c->runin_before, c->runin_count, c->runin_cap, c->runin_frame, c->runin_top, c->runin_target, c->runin_target_pseudo, false, NULL, NULL};
  c->leads = p->leads;
  c->lead_count = p->lead_count;
  c->lead_cap = p->lead_cap;
  c->lead_box = p->lead_box;
  c->spaces = p->spaces;
  c->space_count = p->space_count;
  c->space_cap = p->space_cap;
  c->runin = p->runin;
  c->runin_text = p->runin_text;
  c->runin_before = p->runin_before;
  c->runin_count = p->runin_count;
  c->runin_cap = p->runin_cap;
  c->runin_frame = p->runin_frame;
  c->runin_top = p->runin_top;
  c->runin_target = p->runin_target;
  c->runin_target_pseudo = p->runin_target_pseudo;
  *p = was;
}

/* Leave the flow root frame `fi`: what it holds is kept for the flow's next element, and what was set aside is back. */
static void flow_leave(GLAY_Context * c, size_t fi) {
  Frame * f = &c->frames[fi];
  GLAY_NamedFlow * w = &c->regions.flows[f->flow];
  FlState * letter = f->fl_saved;
  GenPending * p = f->pending;
  const size_t was_at = f->flow_was_at;
  if (p->of_boxes) {
    c->within = p->within;
    if (p->mark) {
      glay__counters_back(c->counters, p->mark);
      c->walked_again = false;
    }
  }
  f->fl_saved = NULL;
  f->pending = NULL;
  /* White space between parts of tables that still waits is of this flow alone: it is between two of its elements, where none is. */
  glay__gen_leads_drop(c);
  glay__gen_table_clear(c);
  c->a->free_fn(c->a->ctx, c->leads);
  c->a->free_fn(c->a->ctx, c->spaces);
  c->a->free_fn(c->a->ctx, c->runin);
  c->a->free_fn(c->a->ctx, (void *)c->runin_text);
  c->a->free_fn(c->a->ctx, c->runin_before);
  pending_swap(c, p);
  c->a->free_fn(c->a->ctx, p);
  if (c->fl_style && c->fl_frame == fi) {
    glay__gen_fl_cancel(c); /* the root's own, which had no letter */
  }
  glay__gen_fl_resume(c, letter);
  if (f->held_by) {
    Frame * in = &c->frames[f->held_by - 1];
    glay__box_move_tail(f->box, f->held_mark, in->held);
    in->held_anon = f->anon;
    in->held_any_inline = f->any_inline;
    in->held_gen = f->anon_gen;
  }
  *w->frame = *f;
  if (was_at) {
    /* An element of the flow was inside another of it, whose walk goes on in the same root. */
    Frame * outer = &c->frames[was_at - 1];
    Frame now = *f;
    now.node = outer->node;
    now.block = outer->block;
    now.base = outer->base;
    now.flow_was_at = outer->flow_was_at;
    now.aside_last = outer->aside_last;
    now.fl_saved = outer->fl_saved;
    now.pending = outer->pending;
    now.held_by = outer->held_by;
    now.held_mark = outer->held_mark;
    if (f->held_by) {
      /* The root goes on as it was, with the inline box open. */
      now.anon = outer->anon;
      now.any_inline = outer->any_inline;
      now.anon_gen = outer->anon_gen;
      now.run = outer->run;
    }
    *outer = now;
  }
  w->at = was_at;
}

/* Make the root of flow `w`, and the frame that is kept of it. */
/* The style that what is in flow `w` is in: its first region's, or that of the fragment box that its boxes are now made for. */
static GLAY_Result flow_style(GLAY_Context * c, const GLAY_NamedFlow * w, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  if (w->tree_count && !w->trees[w->tree_next].plain) {
    *version = 0;
    *out = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(glay__gen_within_box(w->trees[w->tree_next].as)));
    return GLAY_OK;
  }
  return glay__gen_style(c, w->first_region, w->first_pseudo, out, version, error);
}

static GLAY_Result flow_root(GLAY_Context * c, GLAY_NamedFlow * w, size_t flow, GLAY_Error * error) {
  const GLAY_Box * like = w->tree_count ? glay__gen_flow_root(w, 0) : NULL; /* (the boxes made of one content are of one kind) */
  GLAY_BoxInit init;
  GLAY_DisplayRead display;
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  GLAY_Result r;
  if (!(w->frame = (Frame *)c->a->calloc_fn(c->a->ctx, 1, sizeof *w->frame))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking a named flow", NULL);
  }
  memset(&display, 0, sizeof display);
  /* An anonymous box, so it has what it inherits, and no text says from what: its first region (which also gives its writing mode). */
  if ((r = flow_style(c, w, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (!style) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if (w->own && (r = glay__read_display(&c->props, style, &display, error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  if (display.flex && glay__legacy_box(&c->props, style) && w->first_pseudo == GLAY_PSEUDO_NONE && html_named(c, w->first_region, "fieldset")) {
    display.flex = false; /* (element_in()) */
  }
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = like ? glay_box_mode(like) : display.grid ? &c->run_grid_mode : display.flex ? &c->run_flex_mode : &c->run_mode;
  init.style = style;
  init.style_version = version;
  if ((r = glay__box_tree_append_detached(c->boxes, glay_box_tree_root(c->boxes), &init, &w->root, error)) != GLAY_OK) {
    gmark_css_computed_free(style);
    return r;
  }
  if (w->tree_count) {
    w->trees[w->tree_next].root = w->root;
  }
  if (w->own && w->first_pseudo == GLAY_PSEUDO_NONE && w->first_region == c->tree->root(c->tree->user)) {
    glay__box_mark_principal(w->root);
  }
  w->frame->kind = FRAME_BLOCK;
  w->frame->box = w->root;
  w->frame->style = style;
  w->frame->mixed = true; /* what its later elements are is not asked: its inline content is in anonymous blocks */
  w->frame->flex = init.mode != &c->run_mode;
  w->frame->legacy = w->frame->flex && glay__legacy_box(&c->props, style);
  w->frame->aside = FRAME_FLOW;
  w->frame->flow = flow;
  w->frame->pseudo = w->first_pseudo;
  return GLAY_OK;
}

/* The inline box of frame `over`, just above a flow's root, is to have something after it. Its part in the anonymous block is opened first, where
   no block-level box stands between, so that what is inline-level after it follows its last part in one line. */
static GLAY_Result hold_begin(GLAY_Context * c, size_t over, size_t count, GLAY_Error * error) {
  const size_t root = c->frames[over].block;
  size_t deepest = over;
  GLAY_Box * ignored = NULL;
  GLAY_BoxInit init;
  GLAY_Result r;
  while (deepest + 1 < count && c->frames[deepest + 1].kind != FRAME_BLOCK) {
    deepest++;
  }
  if (!c->frames[root].anon && (r = glay__gen_inline_target(c, deepest, &ignored, error)) != GLAY_OK) {
    return r;
  }
  Frame * in = &c->frames[over];
  const Frame * bf = &c->frames[root];
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->anon_mode;
  init.style = bf->style; /* (borrowed, as an anonymous box's is) */
  init.style_version = glay_box_style_version(bf->box);
  if ((r = glay__box_tree_append_detached(c->boxes, bf->box, &init, &in->held, error)) != GLAY_OK) {
    return r;
  }
  in->held_anon = bf->anon;
  in->held_any_inline = bf->any_inline;
  in->held_gen = bf->anon_gen;
  return GLAY_OK;
}

/* Put what waited for the inline box of `in` to end after it. */
static void hold_end(GLAY_Context * c, Frame * in) {
  Frame * root = &c->frames[in->block];
  if (glay_box_first_child(in->held)) {
    glay__box_move_tail(in->held, NULL, root->box);
    root->anon = in->held_anon;
    root->any_inline = in->held_any_inline;
    root->anon_gen = in->held_gen > root->anon_gen ? in->held_gen : root->anon_gen;
    root->run = NULL;
  }
  glay__box_discard(in->held);
  in->held = NULL;
}

/* Push the frame of flow `flow`'s root. `last`: for all the children of the frame under it, else for `node`. */
static GLAY_Result flow_push(GLAY_Context * c, size_t * count, size_t flow, GLAY_Node node, bool last, GLAY_Error * error) {
  GLAY_NamedFlow * w = &c->regions.flows[flow];
  Frame fr;
  GenPending * p;
  GLAY_Result r;
  size_t over = w->at;
  /* What is of the flow over its root: `display: contents` elements, and content whose element is not in the flow, are no boxes. */
  while (over && over < *count && c->frames[over].kind == FRAME_CONTENTS) {
    over++;
  }
  /* An inline box of the flow is open directly in the root: what is met now comes after it (flow_leave()). */
  const bool held = w->at && over < *count && c->frames[over].kind == FRAME_INLINE;
  if (held && !c->frames[over].held && (r = hold_begin(c, over, *count, error)) != GLAY_OK) {
    return r;
  }
  if (!w->at && !w->frame && (r = flow_root(c, w, flow, error)) != GLAY_OK) {
    return r;
  }
  fr = w->at ? c->frames[w->at - 1] : *w->frame;
  fr.node = node;
  fr.block = *count;
  fr.flow_was_at = w->at;
  fr.aside_last = last;
  fr.fl_saved = NULL;
  fr.waiting = NULL;
  memset(fr.marker, 0, sizeof fr.marker);
  fr.held = NULL;
  fr.held_by = 0;
  if (held) {
    const Frame * in = &c->frames[over];
    fr.held_by = over + 1;
    fr.held_mark = glay__box_last_child(fr.box);
    fr.anon = in->held_anon;
    fr.any_inline = in->held_any_inline;
    fr.anon_gen = in->held_gen;
    fr.run = NULL;
  }
  if (!(p = (GenPending *)c->a->calloc_fn(c->a->ctx, 1, sizeof *p))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory walking a named flow", NULL);
  }
  if ((r = glay__gen_fl_suspend(c, &fr.fl_saved, error)) != GLAY_OK) {
    c->a->free_fn(c->a->ctx, p);
    return r;
  }
  pending_swap(c, p);
  fr.pending = p;
  if ((r = glay__gen_push(c, *count, &fr, error)) != GLAY_OK) {
    pending_swap(c, p);
    c->a->free_fn(c->a->ctx, p);
    glay__gen_fl_resume(c, fr.fl_saved);
    return r;
  }
  w->at = ++*count;
  return GLAY_OK;
}

/* Where the walk goes on from `e`'s element, or from its content alone: into its flow, or past what makes no box of a flow without a
   region to what is in it and goes into another. `*n` is the item met there. `last` as for flow_push(). */
static GLAY_Result flow_enter(GLAY_Context * c, size_t * count, const GLAY_RegionElement * e, bool last, GLAY_Node * n, GLAY_Pseudo * np,
    GLAY_Error * error) {
  const GLAY_Node node = e->node;
  const bool shown = e->into != GLAY_NO_FLOW && c->regions.flows[e->into].shown;
  Frame fr;
  GLAY_Result r;
  *np = GLAY_PSEUDO_NONE;
  if (shown && (r = flow_push(c, count, e->into, node, last, error)) != GLAY_OK) {
    return r;
  }
  if (shown && !e->content) {
    *n = node;
    return GLAY_OK;
  }
  memset(&fr, 0, sizeof fr);
  fr.kind = FRAME_CONTENTS;
  fr.node = node;
  fr.block = c->frames[*count - 1].block;
  fr.aside = shown ? FRAME_FLOWED : FRAME_UNSEEN;
  fr.aside_last = shown || last;
  if (shown) {
    uint64_t version = 0;
    const GLAY_NamedFlow * w = &c->regions.flows[e->into];
    r = w->tree_count ? flow_style(c, w, &fr.contents, &version, error) : glay__gen_style(c, node, e->pseudo, &fr.contents, &version, error);
    if (r != GLAY_OK) {
      return r;
    }
    fr.style = fr.contents;
    fr.pseudo = e->pseudo;
    fr.details = glay__gen_details_of(c, node, &fr.summary) && fr.pseudo == GLAY_PSEUDO_NONE;
  }
  if ((r = glay__gen_push(c, *count, &fr, error)) != GLAY_OK) {
    gmark_css_computed_free(fr.contents);
    return r;
  }
  ++*count;
  if (shown) {
    Kids kids = frame_kids(&c->frames[*count - 1]);
    kids.all = true;
    kids_first(c, &kids, n, np);
  }
  else {
    *n = glay__gen_region_next(c, node, NULL);
  }
  return GLAY_OK;
}

/* Make in `parent`, the box of `node` or of its pseudo-element, whose style is `style` and which is box `number` of them (0 but for fragment
   boxes), what shows flow `from`; `count` frames are round it. */
static GLAY_Result region_box(GLAY_Context * c, size_t count, GLAY_Box * parent, GLAY_Node node, const GMARK_CSS_Computed_Style * style,
    uint64_t version, size_t from, uint64_t number, GLAY_RegionRecord ** out, GLAY_Error * error) {
  GLAY_Box * box = NULL;
  size_t in = GLAY_NO_FLOW;
  GLAY_Result r;
  for (size_t i = count; i-- > 0 && in == GLAY_NO_FLOW;) {
    in = c->frames[i].aside == FRAME_FLOW ? c->frames[i].flow : in;
  }
  if ((r = glay__region_make(c, from, in, number, out, error)) != GLAY_OK ||
      (r = glay__gen_append_sharing(c, parent, NULL, GLAY_PSEUDO_NONE, &(*out)->mode, style, version, 0, &box, error)) != GLAY_OK) {
    return r;
  }
  return glay__region_place(c, *out, box, node, error);
}

/* The walk is about to go into the children of the element of frame `*count - 1`, `*n` the first: where they are not that box's (hollow()),
   a region's box for its flow is made, and the walk goes where they are. */
static GLAY_Result hollow_enter(GLAY_Context * c, size_t * count, GLAY_Node * n, GLAY_Pseudo * np, GLAY_Error * error) {
  const size_t fi = *count - 1;
  const Frame * f = &c->frames[fi];
  const GLAY_RegionElement * e = f->aside == FRAME_HERE ? flowed(c, f->node, f->pseudo) : NULL;
  GLAY_Result r;
  if (!e || !hollow(c, f->node, f->pseudo)) {
    return GLAY_OK;
  }
  GLAY_RegionRecord * region = NULL;
  GLAY_NamedFlow * w = e->own && e->from == e->boxes ? &c->regions.flows[e->boxes] : NULL;
  GLAY_GenWithin * const outer = c->within;
  if (e->region) {
    GLAY_Box * parent = NULL;
    if (f->kind != FRAME_BLOCK) {
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A region is no block container", "flow-from");
    }
    if (c->fl_style && c->fl_frame == fi) {
      glay__gen_fl_cancel(c); /* no text of its own comes before a letter */
    }
    if ((r = glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK ||
        (r = region_box(c, *count, parent, f->node, f->style, glay_box_style_version(f->box), e->from, f->fragment, &region, error)) != GLAY_OK) {
      return r;
    }
  }
  /* The element itself is where it goes already, if it goes anywhere: only what is in it is left. */
  GLAY_RegionElement inner = *e;
  inner.into = e->content ? e->into : e->boxes;
  inner.content = true;
  if (e->own) {
    if (e->first_box && w && w->tree_count && !w->trees[w->tree_next].root && glay__gen_region_in(c, e->node)) {
      if ((r = glay__gen_refuse(c, e->node, e->pseudo, "a named flow, a region or fragment boxes in fragment boxes whose contents have other styles", "7.Z1c", error)) != GLAY_OK) {
        return r;
      }
      w->tree_next = 0; /* (where refusals are only told, it shows what the first does) */
    }
    region->tree = w && w->tree_count ? w->tree_next : SIZE_MAX;
    if (e->first_box && (!w || !w->tree_count || w->trees[w->tree_next].root)) {
      *n = NULL; /* its content is there from an earlier box */
      return GLAY_OK;
    }
    if (!e->first_box) {
      glay__gen_region_at(&c->regions, f->node, f->pseudo)->first_box = region;
      if (w && w->tree_count && glay__gen_fragment_more(c, e->node, e->pseudo, f->fragment) &&
          (r = glay__counters_mark(c->counters, &w->mark, error)) != GLAY_OK) {
        return r;
      }
    }
    else {
      /* What is in it has other styles here than in the boxes before: it is walked again, for boxes of its own. */
      c->a->free_fn(c->a->ctx, w->frame);
      w->frame = NULL;
      w->root = NULL;
      if ((r = glay__counters_again_from(c->counters, w->mark, error)) != GLAY_OK) {
        return r;
      }
      c->walked_again = true;
    }
    if (w && w->tree_count && !w->trees[w->tree_next].plain) {
      c->within = w->trees[w->tree_next].as;
    }
  }
  r = flow_enter(c, count, &inner, true, n, np, error);
  if (r == GLAY_OK && c->frames[*count - 1].aside == FRAME_FLOWED && e->own && w) {
    GenPending * p = c->frames[*count - 2].pending;
    p->of_boxes = true;
    p->within = outer;
    p->mark = c->walked_again ? w->mark : NULL;
  }
  if (r != GLAY_OK || inner.into != e->boxes || inner.into == GLAY_NO_FLOW ||
      !c->regions.flows[inner.into].shown) {
    return r;
  }
  /* The first box an element with `continue: fragments` has: the flow's root stands for the element, as its box does elsewhere. */
  {
    const size_t root = *count - 2;
    const bool item = c->frames[fi].list_item;
    c->frames[*count - 1].own_content = true;
    if ((!c->frames[root].flex && (r = block_pseudos(c, root, error)) != GLAY_OK) ||
        (item && (r = glay__gen_marker(c, root, NULL, glay__gen_pseudo_of(c->frames[root].pseudo, GLAY_PSEUDO_MARKER), c->frames[root].style, error)) != GLAY_OK)) {
      return r;
    }
    return generated(c, *count, glay__gen_pseudo_of(c->frames[root].pseudo, GLAY_PSEUDO_BEFORE), error);
  }
}

/* The item after `node` in the walk's frame `f`: that after it among its kids, those that go into a named flow included. */
static void walk_next(const GLAY_Context * c, const Frame * f, GLAY_Node node, GLAY_Pseudo pseudo, GLAY_Node * n, GLAY_Pseudo * np) {
  if (f->aside == FRAME_FLOW || f->aside == FRAME_ROOTS) {
    *n = NULL; /* it was pushed for one */
    *np = GLAY_PSEUDO_NONE;
  }
  else if (f->aside == FRAME_UNSEEN) {
    *n = glay__gen_region_next(c, f->node, node);
    *np = GLAY_PSEUDO_NONE;
  }
  else {
    Kids kids = frame_kids(f);
    kids.all = true;
    kids_next(c, &kids, node, pseudo, n, np);
  }
}

/* A pre-order walk of the styled tree from `n`, on an explicit stack of `*countp` frames. With `floor` 0 it is the
   whole walk, which ends when the last frame is left. Otherwise it walks the one node `n` in frame `floor - 1` (a
   run-in generated where it goes) and returns once that node is done, leaving the frames below `floor` as they were. */
static GLAY_Result walk_loop(GLAY_Context * c, size_t * countp, size_t floor, GLAY_Node n, GLAY_Pseudo np, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  size_t count = *countp;
  uint64_t fragment = 0; /* `n` is met again, for this box of it */
  Made made;
  Frame fr;
  GLAY_Result r = GLAY_OK;
  /* The item after `node` (of pseudo-element `pseudo`) among the kids of the frame it is in. */
#define WALK_NEXT(node, pseudo)                                                                                              \
  do {                                                                                                                     \
    if (count == floor) {                                                                                                  \
      goto done;                                                                                                           \
    }                                                                                                                      \
    {                                                                                                                      \
      walk_next(c, &c->frames[count - 1], (node), (pseudo), &n, &np);                                                      \
    }                                                                                                                      \
  } while (0)
  while (count > 0 && count >= floor) {
    size_t fi = count - 1;
    Frame * f = &c->frames[fi];
    if (!n && f->aside != FRAME_HERE) {
      if (f->own_content) {
        if ((r = generated(c, count, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER), error)) != GLAY_OK) {
          goto fail;
        }
        f = &c->frames[fi];
      }
      const bool last = f->aside_last;
      n = f->node;
      if (f->aside == FRAME_FLOW) {
        flow_leave(c, fi);
      }
      gmark_css_computed_free(f->contents);
      count--;
      if (last) {
        n = NULL; /* and with it the children of the frame under it */
        continue;
      }
      WALK_NEXT(n, GLAY_PSEUDO_NONE);
      continue;
    }
    if (!n) {
      GLAY_Pseudo left;
      if (!f->fragment && glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER) != GLAY_PSEUDO_NONE &&
          (r = generated(c, count, glay__gen_pseudo_of(f->pseudo, GLAY_PSEUDO_AFTER), error)) != GLAY_OK) {
        goto fail;
      }
      if ((r = glay__gen_table_end(c, fi, error)) != GLAY_OK || (r = glay__gen_column_markers(c, count, error)) != GLAY_OK) {
        goto fail;
      }
      if (c->frames[fi].slot) {
        /* A part's slot and the part are left together (Frame::slot). */
        count--;
        fi--;
      }
      f = &c->frames[fi];
      if (f->kind == FRAME_INLINE && f->split &&
          (f->gen != c->frames[f->block].anon_gen || !c->frames[f->block].anon)) {
        /* A broken inline box ends in a part after the last block-level box inside it (CSS 2 §9.2.1.1: "even if either
           side is empty"), which holds its end edge. No anonymous block box is open when nothing has followed that
           block-level box yet. */
        GLAY_Box * ignored = NULL;
        if ((r = glay__gen_inline_target(c, fi, &ignored, error)) != GLAY_OK) {
          goto fail;
        }
      }
      if (f->held) {
        hold_end(c, f);
      }
      if (f->kind != FRAME_CONTENTS) {
        if (f->box) {
          glay__box_set_point(f->box, true, glay__counters_now(c->counters));
        }
        frame_alone(c, f);
        glay__counters_close(c->counters);
      }
      if (f->group_after && fi && (r = glay__gen_scroll_group_left(c, f, error)) != GLAY_OK) {
        goto fail;
      }
      if (c->fl_style && c->fl_frame == fi) {
        /* Its first formatted line had no letter, or it has none: then neither has the block it is the first in-flow
           child of ("If no such line exists, it has no first formatted line", CSS Pseudo 4, 2.3), and a block after it
           is not on that block's first formatted line. */
        glay__gen_fl_cancel(c);
      }
      glay__gen_fl_resume(c, f->fl_saved);
      f->fl_saved = NULL;
      runin_back(c, f);
      n = f->node;
      left = f->pseudo;
      if (f->fragment_more) {
        fragment = f->fragment + 1;
      }
      gmark_css_computed_free(f->contents);
      count--;
      if (count == 0) {
        break;
      }
      if (fragment) {
        np = left;
        continue; /* the element again, for its next box */
      }
      WALK_NEXT(n, left);
      continue;
    }
    switch (t->kind(t->user, n)) {
    case GLAY_NODE_TEXT: {
      /* A text node's style is its parent element's, which is the frame's element. White space after a run-in that
         waits for a block box waits with it: the white space between two run-ins is part of their sequence (CSS
         Display 3, 5); after the last it collapses where it is. */
      const char * ts = NULL;
      size_t tl = 0;
      uint64_t tv = 0;
      if (c->runin_count && c->runin_frame == fi) {
        if ((r = t->text(t->user, n, &ts, &tl, &tv, error)) != GLAY_OK) {
          goto fail;
        }
        if (glay__inline_collapsible(&c->inl, f->style, ts, tl)) {
          if ((r = runin_keep(c, n, f->style, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
            goto fail;
          }
          WALK_NEXT(n, GLAY_PSEUDO_NONE);
          break;
        }
      }
      if ((r = text(c, fi, n, error)) != GLAY_OK) {
        goto fail;
      }
      WALK_NEXT(n, GLAY_PSEUDO_NONE);
      break;
    }
    case GLAY_NODE_ELEMENT: {
      GLAY_Box * b = NULL;
      /* The containing block, against whose flow the element's is checked, is its block container. */
      GMARK_CSS_Flow pf = glay__gen_box_flow(c, c->frames[f->block].box);
      Place place = glay__gen_place_of(c, fi);
      bool deferred = false;
      GLAY_Box * part_parent = NULL;
      if (c->aside_count && np == GLAY_PSEUDO_NONE) {
        /* A child whose box was kept (gen_list.c) goes back where the walk meets it, with all in it. */
        GLAY_Box * kept = glay__gen_map_get(&c->map, n);
        bool stays = kept && !glay_box_parent(kept);
        if (stays && (r = glay__gen_kept_counts(c, kept, &stays, error)) != GLAY_OK) {
          goto fail;
        }
        if (kept && !stays) {
          c->aside_met++; /* (made again) */
        }
        if (stays) {
          GLAY_Box * parent = NULL;
          memset(&made, 0, sizeof made);
          made.makes_box = true;
          made.mode = glay_box_mode(kept);
          made.part = glay__box_table(kept)->part;
          made.oof = glay__box_out_of_flow(kept);
          made.inline_level = glay__inline_level(&c->inl, kept);
          if ((r = glay__gen_table_item(c, fi, n, np, &made, &part_parent, error)) != GLAY_OK ||
              (!part_parent && (r = made.oof           ? oof_target(c, fi, &parent, error)
                                    : made.inline_level ? glay__gen_inline_target(c, fi, &parent, error)
                                                        : glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK)) {
            goto fail;
          }
          glay__box_attach(part_parent ? part_parent : parent, kept); /* (a row goes where its table says) */
          if (!part_parent && !made.oof && !made.inline_level) {
            /* (Which inline box a block has broken it is in, if any: glay__gen_block_target() says, as for a new one.) */
            glay__box_set_split_in(kept, c->split_host);
            c->split_host = NULL;
          }
          c->aside_met++;
          WALK_NEXT(n, np);
          break;
        }
      }
      const GLAY_RegionElement * elsewhere = np == GLAY_PSEUDO_NONE && f->aside != FRAME_FLOW ? flowed(c, n, np) : NULL;
      if (elsewhere && elsewhere->into != GLAY_NO_FLOW && (!elsewhere->content || f->aside == FRAME_UNSEEN)) {
        if ((r = flow_enter(c, &count, elsewhere, false, &n, &np, error)) != GLAY_OK) {
          goto fail;
        }
        break;
      }
      if (glay__gen_table_columns_only(c, fi)) {
        bool dropped = false, descend = false;
        if ((r = drops_in_columns(c, n, np, &pf, &place, &dropped, &descend, error)) != GLAY_OK) {
          goto fail;
        }
        if (dropped) {
          WALK_NEXT(n, np);
          break;
        }
      }
      const GLAY_RegionElement * own = flowed(c, n, np);
      own = own && own->own ? own : NULL;
      const uint64_t number = !own ? 0 : fragment ? fragment : 1;
      bool more = false;
      fragment = 0;
      if (own && np == GLAY_PSEUDO_NONE) {
        c->fragment_node = n;
        c->fragment_number = number;
      }
      if (f->aside == FRAME_ROOTS) {
        r = glay__gen_element(c, n, np, NULL, true, c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE, NULL, &made, error);
      }
      else {
        r = glay__gen_element(c, n, np, &pf, false, n == c->body && np == GLAY_PSEUDO_NONE ? GLAY_FILL_BODY : GLAY_FILL_NONE, &place, &made, error);
      }
      c->fragment_node = NULL;
      if (r != GLAY_OK) {
        goto fail;
      }
      if (own) {
        glay__gen_region_at(&c->regions, n, np)->walked = !made.skips;
        more = !made.skips && glay__gen_fragment_more(c, n, np, number);
        if (!made.makes_box && more) {
          fragment = number + 1; /* "it still counts as though it was generated" */
          break;
        }
      }
      Frame cell; /* what is known of a cell's marker group before its own frame is made */
      memset(&cell, 0, sizeof cell);
      if (made.part && made.part != GLAY_TABLE_BOX_WRAPPER && glay__gen_scroll_container_made(c, n, np, &made) &&
          (r = scroll_boxes_before(c, count, n, np, made.style, &cell, error)) != GLAY_OK) {
        /* (Before the anonymous boxes round the cell are made, or they would be before what precedes it.) */
        gmark_css_computed_free(made.style);
        goto fail;
      }
      if ((r = glay__gen_table_item(c, fi, n, np, &made, &part_parent, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      const bool notes = np == GLAY_PSEUDO_NONE && number <= 1 && !c->running_node;
      if ((made.br || made.wbr) && notes && (r = glay__page_names_meet(c, c->frames, count, n, &made, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      if (made.br) {
        r = forced_break(c, fi, n, made.style, made.version, error);
        gmark_css_computed_free(made.style);
        if (r != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.wbr) {
        r = break_opportunity(c, fi, n, made.style, made.version, error);
        gmark_css_computed_free(made.style);
        if (r != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.top && made.makes_box && (r = glay__gen_generated_for(c, count, n, made.style, GLAY_PSEUDO_BACKDROP, false, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      f = &c->frames[fi]; /* the walk's frames may have moved */
      if (made.oof && !made.top && c->runin_count && c->runin_frame == fi && n != c->runin_emitting) {
        /* CSS Display 3, 5: a run-in sequence holds the out-of-flow boxes between its run-ins, which go where they do. */
        bool between = false;
        if ((r = runin_follows(c, fi, n, np, &between, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if (between) {
          gmark_css_computed_free(made.style);
          if ((r = runin_keep(c, n, NULL, GLAY_PSEUDO_NONE, error)) != GLAY_OK) {
            goto fail;
          }
          WALK_NEXT(n, np);
          break;
        }
      }
      /* A details' ::details-content is the last of its kids, so no block box follows a run-in one; its default summary
         is never a run-in (glay__gen_element()). */
      if (made.makes_box && made.run_in && np == GLAY_PSEUDO_NONE && (r = runin_defer(c, fi, n, &deferred, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      if (deferred) {
        /* It goes into the block box after it, where that box's frame generates it. */
        gmark_css_computed_free(made.style);
        WALK_NEXT(n, np);
        break;
      }
      if (made.floated) {
        if ((r = glay__page_float_meet(c, count, n, error)) != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.footnote) {
        if ((r = glay__page_note_meet(c, count, n, error)) != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (notes && (r = glay__page_names_meet(c, c->frames, count, n, &made, error)) != GLAY_OK) {
        gmark_css_computed_free(made.style);
        goto fail;
      }
      memset(&fr, 0, sizeof fr);
      fr.node = n;
      fr.pseudo = np;
      fr.fragment = number;
      fr.fragment_more = more;
      if (np == GLAY_PSEUDO_NONE) {
        fr.details = glay__gen_details_of(c, n, &fr.summary);
      }
      else {
        fr.summary = f->summary; /* the details' (this is its frame) */
      }
      fr.block = f->block;
      fr.math = made.math_cell ? GEN_MATH_ROW : made.math;
      /* Both browsers align blocks only while the `text-align` that the aligning element gave is in effect: a declared one ends it, and so does a table. */
      fr.align = made.html.align_descendants != GLAY_HTML_ALIGN_NONE ? made.html.align_descendants
                 : gmark_css_computed_text_align_from_html(made.style) ? f->align : GLAY_HTML_ALIGN_NONE;
      if (made.frameset) {
        if (c->fl_style && c->fl_frame == f->block) {
          glay__gen_fl_cancel(c); /* content before any letter, which has none */
        }
        GLAY_Box * parent = NULL;
        if (made.top) {
          parent = glay_box_tree_root(c->boxes);
        }
        else if ((r = made.atomic ? glay__gen_inline_target(c, fi, &parent, error) : glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = glay__gen_frameset_boxes(c, count, n, &made, parent, error)) != GLAY_OK) {
          goto fail;
        }
        WALK_NEXT(n, np);
        break;
      }
      if (made.replaced) {
        /* A replaced element: its box, its counters, and nothing of what is inside it (CSS Generated Content 3, 2: its
           contents generate no boxes; it has no ::before or ::after). */
        GLAY_BoxHtml bh;
        memset(&bh, 0, sizeof bh);
        bh.aligned = made.html.applicable_align ? GLAY_HTML_ALIGN_NONE : f->align;
        bh.middle_on_baseline = made.html.middle_on_baseline;
        bh.img = c->mode == GLAY_DOCUMENT_QUIRKS && np == GLAY_PSEUDO_NONE && html_named(c, n, "img");
        if (made.inline_level) {
          GLAY_Box * parent = NULL;
          /* An atomic inline before any letter: a pending ::first-letter has none (CSS Pseudo 4, 3.1). */
          if (c->fl_style) {
            glay__gen_fl_cancel(c);
          }
          if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
            gmark_css_computed_free(made.style);
            goto fail;
          }
          if ((r = glay__gen_append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
            goto fail;
          }
        }
        else {
          GLAY_Box * parent = NULL;
          if (made.top) {
            parent = glay_box_tree_root(c->boxes);
          }
          else if (made.oof) {
            if ((r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
              gmark_css_computed_free(made.style);
              goto fail;
            }
          }
          else {
            if (c->fl_style && c->fl_frame == f->block) {
              glay__gen_fl_cancel(c); /* content the first formatted line does not enter: it establishes no line of its own */
            }
            if ((r = glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK) {
              gmark_css_computed_free(made.style);
              goto fail;
            }
          }
          if ((r = glay__gen_append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
            goto fail;
          }
        }
        glay__box_set_html(b, &bh);
        if (np == GLAY_PSEUDO_NONE) {
          glay__page_note_counts(c, n);
        }
        GLAY_CounterStand before, after;
        glay__counters_stand(c->counters, &before);
        if ((r = glay__box_set_replaced(b, &made.rep, error)) != GLAY_OK ||
            (made.style_contain && (r = glay__counters_contain(c->counters, error)) != GLAY_OK) ||
            (r = glay__counters_element(c->counters, &c->props, made.style, made.list_item, error)) != GLAY_OK ||
            (r = glay__gen_scroll_marker(c, count, count, n, np, (const GMARK_CSS_Computed_Style *)glay_box_style(b),
                 glay__position(&c->props, (const GMARK_CSS_Computed_Style *)glay_box_style(b)), made.top != 0, error)) !=
                GLAY_OK) {
          goto fail;
        }
        glay__counters_stand(c->counters, &after);
        glay__box_set_reach(b, before.touches == after.touches, false, false);
        glay__counters_close(c->counters);
        WALK_NEXT(n, np);
        break;
      }
      if (made.contents) {
        /* Its text-decoration-line decorates nothing: "Line decorations are propagated through the box tree, not
           through inheritance, and thus have no effect on descendants when specified on an element with display:
           contents" (CSS Text Decoration 4, 2.1); decorations_make() walks boxes, and it has none. */
        fr.kind = FRAME_CONTENTS;
        fr.contents = made.style;
        fr.style = made.style;
        if ((r = runin_aside(c, &fr, n, np, error)) != GLAY_OK || (r = glay__gen_push(c, count, &fr, error)) != GLAY_OK) {
          runin_back(c, &fr);
          gmark_css_computed_free(made.style);
          goto fail;
        }
        count++;
        if ((r = enter(c, count, error)) != GLAY_OK) {
          goto fail;
        }
        if ((r = kids_enter(c, count, &n, &np, error)) != GLAY_OK || (r = hollow_enter(c, &count, &n, &np, error)) != GLAY_OK) {
          goto fail;
        }
        break;
      }
      if (!made.makes_box) {
        WALK_NEXT(n, np);
        break;
      }
      if ((uint64_t)count + 2 > c->limits.max_depth) {
        gmark_css_computed_free(made.style);
        r = glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
        goto fail;
      }
      const bool tabular = glay__gen_tabular(made.part);
      fr.scroller = glay__gen_scroll_container_made(c, n, np, &made);
      if (fr.scroller && made.part && made.part != GLAY_TABLE_BOX_WRAPPER) {
        fr.group = cell.group;
        fr.group_pseudo = cell.group_pseudo;
      }
      else if (fr.scroller) {
        if ((r = scroll_boxes_before(c, count, n, np, made.style, &fr, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        f = &c->frames[fi]; /* the walk's frames may have moved */
      }
      if (made.inline_level) {
        GLAY_Box * parent = NULL;
        if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = glay__gen_append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
          goto fail;
        }
        if (made.atomic) {
          /* An atomic inline: the block container of what is inside it. Content before any letter: a pending
             ::first-letter has none (CSS Pseudo 4, 3.1), and its own content's first letter is not it. */
          if (c->fl_style) {
            glay__gen_fl_cancel(c);
          }
          Kids kids = frame_kids(&fr);
          fr.kind = FRAME_BLOCK;
          fr.block = count;
          pf = glay__gen_box_flow(c, b);
          fr.flex = fr.mixed = made.flex; /* an inline-flex container's text is in anonymous items */
          if (!made.skips && !fr.flex && !tabular && fr.math != GEN_MATH_ROW && (r = prescan(c, &kids, made.style, &pf, made.math, &fr.mixed, error)) != GLAY_OK) {
            goto fail;
          }
        }
        else {
          fr.kind = FRAME_INLINE;
          fr.gen = c->frames[f->block].anon_gen;
        }
      }
      else if (made.oof) {
        GLAY_Box * parent = made.top ? glay_box_tree_root(c->boxes) : NULL;
        Kids kids;
        if (!made.top && (r = oof_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        if ((r = glay__gen_append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
          goto fail;
        }
        if ((r = glay__gen_fl_suspend(c, &fr.fl_saved, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        fr.kind = FRAME_BLOCK;
        fr.block = count;
        pf = glay__gen_box_flow(c, b);
        kids = frame_kids(&fr);
        fr.flex = fr.mixed = made.flex; /* a flex container's text is in anonymous items */
        if (!made.skips && !fr.flex && !tabular && fr.math != GEN_MATH_ROW && (r = prescan(c, &kids, made.style, &pf, made.math, &fr.mixed, error)) != GLAY_OK) {
          glay__gen_fl_resume(c, fr.fl_saved);
          goto fail;
        }
      }
      else {
        if ((made.flex || made.math || made.part == GLAY_TABLE_BOX_WRAPPER) && c->fl_style && c->fl_frame == f->block) {
          /* A flex container, a formula or a table takes no part in the block formatting context its ancestor's first line is in. */
          glay__gen_fl_cancel(c);
        }
        if (!made.legend && c->fl_style && c->fl_frame == f->block) {
          /* A block box before any letter: the first formatted line is its own (CSS Pseudo 4, 2.3), where the first
             letter is looked for now; one that establishes an independent formatting context for its contents too,
             which takes part in this block formatting context all the same (3.2's note: what "does not participate in a
             block formatting context" cannot hold an ancestor's first-letter text). */
          c->fl_frame = count;
          c->fl_moved = true;
        }
        /* A rendered legend is the fieldset's box's child and breaks no anonymous box of its content, whose first formatted
           line and first letter are none of its. */
        if (made.legend && (r = glay__gen_fl_suspend(c, &fr.fl_saved, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          goto fail;
        }
        GLAY_Box * parent = part_parent ? part_parent : glay__multicol_around(c->frames[f->block].box); /* (a rendered legend's) */
        const Frame * around = &c->frames[f->block];
        if (made.legend && around->aside == FRAME_FLOW && c->regions.flows[around->flow].own) {
          /* A fieldset with fragment boxes: the first of them has it, and the content that they divide does not. */
          parent = glay__multicol_around(glay_box_parent(c->regions.flows[around->flow].regions->box));
        }
        if (!part_parent && !made.legend && (r = glay__gen_block_target(c, fi, &parent, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          glay__gen_fl_resume(c, fr.fl_saved);
          goto fail;
        }
        if ((r = glay__gen_append(c, parent, n, np, &made, &b, error)) != GLAY_OK) {
          glay__gen_fl_resume(c, fr.fl_saved);
          goto fail;
        }
        if (made.legend && glay__multicol_flow(parent)) {
          glay__box_move_to_end((GLAY_Box *)glay__mutable(glay__multicol_flow(parent)));
        }
        else if (made.legend && glay__region_content(glay_box_first_child(parent))) {
          glay__box_move_to_end((GLAY_Box *)glay__mutable(glay_box_first_child(parent)));
        }
        fr.kind = FRAME_BLOCK;
        fr.block = count;
        pf = glay__gen_box_flow(c, b);
        {
          Kids kids = frame_kids(&fr);
          fr.flex = fr.mixed = made.flex; /* a flex container's text is in anonymous items */
          if (!made.skips && !fr.flex && !tabular && fr.math != GEN_MATH_ROW && (r = prescan(c, &kids, made.style, &pf, made.math, &fr.mixed, error)) != GLAY_OK) {
            goto fail;
          }
        }
      }
      if (fr.scroller && glay__gen_group_wanted(c, made.style) == 2) {
        /* A group that follows it, made now, before its content, so that the markers have somewhere to go. */
        if ((r = glay__gen_scroll_group(c, count, n, np, made.style, true, &fr, error)) != GLAY_OK) {
          gmark_css_computed_free(made.style);
          glay__gen_fl_resume(c, fr.fl_saved);
          goto fail;
        }
        f = &c->frames[fi];
      }
      fr.box = b;
      fr.element = b;
      fr.style = made.style;
      const GLAY_RegionElement * region = flowed(c, n, np);
      fr.mixed = fr.mixed || (region && region->region); /* the box of its flow is a block */
      fr.legacy = fr.flex && glay__legacy_box(&c->props, made.style);
      fr.list_item = made.list_item;
      fr.skips = made.skips;
      fr.style_contain = made.style_contain;
      {
        GLAY_BoxHtml bh;
        memset(&bh, 0, sizeof bh);
        bh.aligned = made.html.applicable_align ? GLAY_HTML_ALIGN_NONE : f->align;
        bh.vertical_marquee = made.html.vertical_marquee;
        bh.button = np == GLAY_PSEUDO_NONE && html_named(c, n, "button");
        bh.control = np == GLAY_PSEUDO_NONE && one_picture(c, n);
        if (c->mode == GLAY_DOCUMENT_QUIRKS && np == GLAY_PSEUDO_NONE) {
          bh.nowrap = made.html.nowrap;
          bh.table = html_named(c, n, "table");
        }
        glay__box_set_html(b, &bh);
      }
      if (made.part) {
        if ((r = glay__gen_table_box(c, n, np, &made, b, &fr.box, error)) != GLAY_OK) {
          glay__gen_fl_resume(c, fr.fl_saved);
          goto fail;
        }
        fr.part = glay__box_table(fr.box)->part;
        fr.skips = fr.skips || fr.part == GLAY_TABLE_BOX_COLUMN; /* what is in a column makes no box */
      }
      if (made.columns && (r = glay__gen_columns_box(c, b, &fr.box, error)) != GLAY_OK) {
        glay__gen_fl_resume(c, fr.fl_saved);
        goto fail;
      }
      if ((made.math || made.math_table || made.math_cell) && (r = glay__gen_math_box(c, &made, b, &fr.box, error)) != GLAY_OK) {
        glay__gen_fl_resume(c, fr.fl_saved);
        goto fail;
      }
      if (made.math) {
        fr.math = glay__gen_math_of(b); /* an `mn` in a stack is no token */
        fr.mixed = fr.mixed && fr.math != GEN_MATH_ROW;
        fr.skips = fr.skips || glay__gen_math_line(b);
      }
      fr.skips = fr.skips || glay__gen_math_empty(&made);
      if ((r = runin_aside(c, &fr, n, np, error)) != GLAY_OK || (r = glay__gen_push(c, count, &fr, error)) != GLAY_OK) {
        runin_back(c, &fr);
        glay__gen_fl_resume(c, fr.fl_saved);
        goto fail;
      }
      count++;
      if (tabular && !fr.skips) {
        if ((r = glay__gen_table_slot(c, count, error)) != GLAY_OK) {
          goto fail;
        }
        count++;
      }
      /* A details' default summary has no ::first-line or ::first-letter of its own: no selector reaches it. Its slot
         has the slot's. */
      if ((fr.kind == FRAME_BLOCK && !fr.skips && !fr.fragment && !fr.flex && !fr.math && !tabular && (fr.pseudo == GLAY_PSEUDO_NONE || fr.pseudo == GLAY_PSEUDO_DETAILS_CONTENT) &&
              (r = block_pseudos(c, count - 1, error)) != GLAY_OK) ||
          (r = enter(c, count, error)) != GLAY_OK) {
        goto fail;
      }
      if (fr.skips) {
        n = NULL; /* its children are skipped (enter()) */
        break;
      }
      if (made.html.represents_text && made.html.text_length &&
          (r = text_given(c, count - 1, n, c->frames[count - 1].style, made.html.text, made.html.text_length, 0, error)) != GLAY_OK) {
        /* An `img` that represents text: a non-replaced phrasing element whose content is that text (the HTML Standard's
           rendering, "Images"), before its children, which an `img` has none of. */
        goto fail;
      }
      if ((r = kids_enter(c, count, &n, &np, error)) != GLAY_OK || (r = hollow_enter(c, &count, &n, &np, error)) != GLAY_OK) {
        goto fail;
      }
      break;
    }
    default:
      r = glay__gen_fail(error, GLAY_ERR_INVALID, "The tree gave a node of a kind that is not one", "kind");
      goto fail;
    }
  }
done:
#undef WALK_NEXT
  *countp = count;
  return GLAY_OK;
fail:
  /* The node the walk was at names the failure, where nothing nearer has: the item being taken, or the element whose
     end was being walked. */
  if (error && !error->node) {
    error->node = n ? n : count ? c->frames[count - 1].node : NULL;
  }
  glay__gen_fl_cancel(c);
  while (count > floor) {
    if (c->frames[count - 1].aside == FRAME_FLOW) {
      flow_leave(c, count - 1);
    }
    gmark_css_computed_free(c->frames[--count].contents);
    runin_back(c, &c->frames[count]);
    glay__gen_fl_resume(c, c->frames[count].fl_saved);
    c->frames[count].fl_saved = NULL;
    glay__gen_fl_cancel(c);
  }
  *countp = count;
  return r;
}

/* prescan() of the root, for the boxes that are its own children. */
static GLAY_Result root_scroll_mixed(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * style,
    bool * mixed, GLAY_Error * error) {
  Place place = {style, NULL, SIZE_MAX, NULL, false, false, false, false, GEN_MATH_NONE, false};
  bool was = c->quiet;
  GLAY_Result r;
  c->quiet = true;
  r = glay__gen_scroll_boxes_block(c, root, GLAY_PSEUDO_NONE, style, &c->icb_flow, &place, mixed, error);
  c->quiet = was;
  return r;
}

/* Whether a kept child (gen_list.c) of element `root` is a block-level box in flow. One kept from further in says nothing
   of what `root`'s own content is: the look ahead finds it, as it would a new one. */
static bool kept_block(const GLAY_Context * c, GLAY_Node root) {
  for (size_t i = 0; i < c->aside_count; i++) {
    if (!glay__box_out_of_flow(c->aside[i]) && !glay__inline_level(&c->inl, c->aside[i]) &&
        c->tree->parent(c->tree->user, (GLAY_Node)glay_box_node(c->aside[i])) == root) {
      return true;
    }
  }
  return false;
}

/* The walk of the styled tree below the root. */
GLAY_Result glay__gen_walk(GLAY_Context * c, GLAY_Node root, GLAY_Box * root_box, const Made * root_made, const GMARK_CSS_Flow * list_flow,
    GLAY_Error * error) {
  size_t count = 0;
  Frame fr;
  GLAY_Result r;
  const bool tabular = glay__gen_tabular(root_made->part);
  c->runin_count = 0;
  glay__gen_leads_drop(c);
  c->lead_box = NULL;
  c->runin_target = c->runin_emitting = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  memset(&fr, 0, sizeof fr);
  fr.node = root;
  fr.kind = FRAME_BLOCK;
  fr.box = fr.element = root_box;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(root_box);
  fr.list_item = root_made->list_item;
  fr.skips = root_made->skips;
  fr.style_contain = root_made->style_contain;
  fr.block = 0;
  fr.math = root_made->math_cell ? GEN_MATH_ROW : root_made->math;
  fr.skips = fr.skips || glay__gen_math_empty(root_made);
  fr.details = glay__gen_details_of(c, root, &fr.summary);
  {
    Kids kids = frame_kids(&fr);
    fr.flex = fr.mixed = root_made->flex;
    fr.legacy = fr.flex && glay__legacy_box(&c->props, fr.style);
    const GLAY_RegionElement * region = flowed(c, root, GLAY_PSEUDO_NONE);
    const bool holds = region && region->region;
    if ((root_made->part && (r = glay__gen_table_box(c, root, GLAY_PSEUDO_NONE, root_made, root_box, &fr.box, error)) != GLAY_OK) ||
        ((root_made->math || root_made->math_table || root_made->math_cell) &&
            (r = glay__gen_math_box(c, root_made, root_box, &fr.box, error)) != GLAY_OK) ||
        (root_made->columns && (r = glay__gen_columns_box(c, root_box, &fr.box, error)) != GLAY_OK) ||
        ((fr.mixed = fr.mixed || (!tabular && kept_block(c, root))), false) || /* (a kept block-level child needs no look ahead) */
        (!fr.mixed && !fr.skips && !fr.flex && !tabular && fr.math != GEN_MATH_ROW && (r = prescan(c, &kids, fr.style, list_flow ? list_flow : &c->icb_flow, root_made->math, &fr.mixed, error)) != GLAY_OK) ||
        (!list_flow && !fr.skips && !fr.mixed && !tabular && (!c->embedded || glay__gen_scrolls_here(c, root, fr.style)) &&
            (r = root_scroll_mixed(c, root, fr.style, &fr.mixed, error)) != GLAY_OK) ||
        ((fr.mixed = fr.mixed || holds), false) ||
        (r = glay__gen_push(c, count, &fr, error)) != GLAY_OK) {
      return r;
    }
  }
  count = 1;
  if (tabular) {
    /* (A row group's content generated alone, gen_list.c, is a walk from the group.) */
    c->frames[0].part = root_made->part == GLAY_TABLE_BOX_WRAPPER ? GLAY_TABLE_BOX_GRID : root_made->part;
    if ((r = glay__gen_table_slot(c, count, error)) != GLAY_OK) {
      return r;
    }
    count++;
  }
  c->frames[0].scroller = (!list_flow && !c->embedded) || glay__gen_scrolls_here(c, root, fr.style);
  if (c->frames[0].scroller) {
    /* The root's group and buttons are its own children: a group before its content, the buttons after that, and a
       group after it moved there once the walk is done. */
    Frame mine = c->frames[0];
    int wanted = glay__gen_group_wanted(c, fr.style);
    if (wanted && (r = glay__gen_scroll_group(c, count, root, GLAY_PSEUDO_NONE, fr.style, wanted == 2, &mine, error)) != GLAY_OK) {
      return r;
    }
    c->frames[0].group = mine.group;
    c->frames[0].group_pseudo = mine.group_pseudo;
    c->frames[0].group_after = mine.group_after;
    if ((r = glay__gen_scroll_buttons(c, count, root, GLAY_PSEUDO_NONE, fr.style, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((root_made->top &&
          (r = glay__gen_generated_for(c, count, root, fr.style, GLAY_PSEUDO_BACKDROP, false, error)) != GLAY_OK) ||
      (!fr.skips && !fr.flex && !fr.math && !tabular && (r = block_pseudos(c, 0, error)) != GLAY_OK) || (r = enter(c, count, error)) != GLAY_OK) {
    glay__gen_fl_cancel(c);
    gmark_css_computed_free(c->frames[0].contents);
    return r;
  }
  {
    GLAY_Node first = NULL;
    GLAY_Pseudo fp = GLAY_PSEUDO_NONE;
    if (!fr.skips && ((r = kids_enter(c, count, &first, &fp, error)) != GLAY_OK || (r = hollow_enter(c, &count, &first, &fp, error)) != GLAY_OK)) {
      return r;
    }
    if ((r = walk_loop(c, &count, 0, first, fp, error)) != GLAY_OK) {
      return r;
    }
  }
  if (c->runin_count) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A run-in sequence's block box was not generated", "run-in");
  }
  if (c->frames[0].group_after) {
    if ((r = glay__gen_scroll_group_last(c, c->frames[0].group, error)) != GLAY_OK) {
      return r;
    }
    return glay__gen_scroll_group_left(c, &c->frames[0], error);
  }
  return GLAY_OK;
}

/* The boxes of element `n`, or of its pseudo-element, in frame 0, whose counters begin as the context's have been set. */
static GLAY_Result running_one(GLAY_Context * c, const GLAY_RunningIn * one, GLAY_Error * error) {
  const GLAY_Node n = one->node;
  size_t count = 1;
  GLAY_Result r;
  c->running_node = n;
  c->running_pseudo = one->pseudo;
  c->running_note = one->note;
  c->runin_count = 0;
  c->runin_target = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  c->runin_emitting = n; /* a run-in goes into no box after it */
  if (one->pseudo != GLAY_PSEUDO_NONE) {
    GMARK_CSS_Computed_Style * style = NULL;
    uint64_t version;
    if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &style, &version, error)) == GLAY_OK) {
      r = style ? glay__gen_generated_for(c, 1, n, style, one->pseudo, true, error) : glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
      gmark_css_computed_free(style);
    }
    return r != GLAY_OK ? r : glay__counters_finish(c->counters, glay__gen_counter_images, c, error);
  }
  return (r = walk_loop(c, &count, 1, n, GLAY_PSEUDO_NONE, error)) != GLAY_OK || (r = glay__gen_table_end(c, 0, error)) != GLAY_OK
             ? r
             : glay__counters_finish(c->counters, glay__gen_counter_images, c, error);
}

GLAY_Result glay__gen_running(GLAY_Context * c, GLAY_Box * in, const GLAY_RunningIn * list, size_t count, GLAY_RunningFn before, void * user, GLAY_Error * error) {
  GLAY_BoxTree * const boxes = c->boxes;
  GLAY_Counters * const counters = c->counters;
  const bool regions = c->regions.on;
  const size_t twins = c->twin_count;
  Frame fr;
  GLAY_Result r = GLAY_OK;
  glay__gen_leads_drop(c);
  c->lead_box = NULL;
  memset(&fr, 0, sizeof fr);
  fr.kind = FRAME_BLOCK;
  fr.box = in;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(in);
  fr.mixed = true;
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    /* (`before` sets the counters up from the document's.) */
    if ((r = before(user, i, error)) != GLAY_OK) {
      break;
    }
    c->boxes = glay__box_tree(in);
    c->counters = c->page_counters;
    c->regions.on = false; /* (what goes into a named flow there was refused where it was met) */
    fr.node = c->tree->parent(c->tree->user, list[i].node);
    if (!i) {
      r = glay__gen_push(c, 0, &fr, error);
    }
    else {
      c->frames[0].node = fr.node;
      /* Two inline footnotes would be one word, had they nothing between them. */
      r = list[i].note == GLAY_NOTE_INLINE && list[i - 1].note == GLAY_NOTE_INLINE
              ? text_given(c, 0, fr.node, fr.style, " ", 1, glay_box_style_version(in), error) : GLAY_OK;
    }
    r = r != GLAY_OK ? r : running_one(c, &list[i], error);
    c->runin_emitting = NULL;
    c->running_node = NULL;
    c->running_pseudo = GLAY_PSEUDO_NONE;
    c->running_note = GLAY_NOTE_NONE;
    c->regions.on = regions;
    c->counters = counters;
    c->boxes = boxes;
  }
  c->boxes = glay__box_tree(in);
  r = r != GLAY_OK ? r : glay__gen_check_boxes(c, in, false, error);
  glay__gen_fl_cancel(c);
  glay__gen_leads_drop(c);
  glay__gen_table_clear(c);
  for (size_t i = twins; i < c->twin_count && r == GLAY_OK; i++) {
    r = glay__gen_line_twins(c, c->twin_blocks[i], error);
  }
  c->twin_count = twins;
  c->boxes = boxes;
  return r;
}

/* Whether a root element of `style` has scroll buttons or a marker group with a box. */
/* The root element has fragment boxes: a box round them in the initial containing block `icb`, and the walk for each. Its marker group and
   scroll buttons are the viewport's, beside the boxes: a group before them all or after them all, and the buttons before (CSS Overflow 5). */
static GLAY_Result roots_walk(GLAY_Context * c, GLAY_Box * icb, GLAY_Node root, const GMARK_CSS_Computed_Style * style, GLAY_Error * error) {
  size_t count = 0;
  Frame fr;
  Made made;
  GLAY_Result r;
  memset(&made, 0, sizeof made);
  made.mode = &c->run_mode;
  if ((r = c->tree->anonymous_style(c->tree->user, style, &made.style, error)) != GLAY_OK) {
    return r;
  }
  memset(&fr, 0, sizeof fr);
  c->runin_count = 0;
  glay__gen_leads_drop(c);
  c->lead_box = NULL;
  c->runin_target = c->runin_emitting = NULL;
  c->runin_target_pseudo = GLAY_PSEUDO_NONE;
  glay__counters_reset(c->counters, c->tree, &c->langs);
  if ((r = glay__gen_append_sharing(c, icb, NULL, GLAY_PSEUDO_NONE, made.mode, made.style, 0, 0, &fr.box, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    return r;
  }
  gmark_css_computed_free(made.style);
  glay__box_mark_roots(fr.box);
  fr.kind = FRAME_BLOCK;
  fr.style = (const GMARK_CSS_Computed_Style *)glay_box_style(fr.box);
  fr.mixed = true;
  fr.aside = FRAME_ROOTS;
  fr.aside_last = true;
  fr.scroller = true; /* a ::scroll-marker in it is in the root's group, where nothing nearer has one */
  if ((r = glay__gen_push(c, count, &fr, error)) != GLAY_OK) {
    return r;
  }
  count++;
  /* (Here frame 0 is the box round the root's boxes, so that what is made now stands beside them.) */
  Frame mine = c->frames[0];
  const int wanted = glay__gen_group_wanted(c, style);
  if (wanted && (r = glay__gen_scroll_group(c, count, root, GLAY_PSEUDO_NONE, style, wanted == 2, &mine, error)) != GLAY_OK) {
    return r;
  }
  c->frames[0].group = mine.group;
  c->frames[0].group_pseudo = mine.group_pseudo;
  c->frames[0].group_after = mine.group_after;
  if ((r = glay__gen_scroll_buttons(c, count, root, GLAY_PSEUDO_NONE, style, error)) != GLAY_OK ||
      (r = walk_loop(c, &count, 0, root, GLAY_PSEUDO_NONE, error)) != GLAY_OK || !c->frames[0].group_after) {
    return r;
  }
  if ((r = glay__gen_scroll_group_last(c, c->frames[0].group, error)) != GLAY_OK) {
    return r;
  }
  mine = c->frames[0];
  mine.node = root;
  mine.style = style;
  return glay__gen_scroll_group_left(c, &mine, error);
}

/* The principal writing mode (CSS Writing Modes 4, 8): the root's flow, except that when the root has an HTML body child
   whose display is not none, the root's used writing-mode and direction are the first such child's computed ones. The
   text lets text-orientation propagate too, and does not require it; it is left the root's. A tree without
   `html_name` has no HTML elements. Containment on the html element or on the body turns the propagation off (CSS
   Containment 2, 3: "propagation ... from the body to the root or viewport" does not happen), here and for `overflow`
   (viewport_source()). */
static bool contained(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  GLAY_Containment k;
  glay__containment_read(&c->props, style, &k);
  return k.size || k.inline_size || k.layout || k.style || k.paint;
}

static GLAY_Result principal_body(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style,
    GMARK_CSS_Flow * out, GLAY_Node * body, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  const char * name;
  GLAY_Result r;
  *out = gmark_css_computed_flow(root_style);
  *body = NULL;
  if (c->embedded || !glay_styled_tree_has(t, GLAY_STYLED_CB_HTML_NAME) || !(name = t->html_name(t->user, root)) || strcmp(name, "html") != 0 ||
      contained(c, root_style)) {
    return GLAY_OK;
  }
  for (GLAY_Node k = t->first_child(t->user, root); k; k = t->next_sibling(t->user, k)) {
    const char * kn;
    GMARK_CSS_Computed_Style * ks = NULL;
    uint64_t kv = 0;
    GLAY_DisplayRead d;
    if (t->kind(t->user, k) != GLAY_NODE_ELEMENT || !(kn = t->html_name(t->user, k)) || strcmp(kn, "body") != 0) {
      continue;
    }
    if ((r = glay__gen_style(c, k, GLAY_PSEUDO_NONE, &ks, &kv, error)) != GLAY_OK) {
      return r;
    }
    if (!ks) {
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
    }
    if ((r = glay__read_display(&c->props, ks, &d, error)) != GLAY_OK) {
      gmark_css_computed_free(ks);
      return r;
    }
    if (d.kind != GLAY_DISPLAY_NONE && contained(c, ks)) {
      gmark_css_computed_free(ks);
      return GLAY_OK; /* the body: it has containment, so nothing of it propagates */
    }
    if (d.kind != GLAY_DISPLAY_NONE) {
      GMARK_CSS_Flow bf = gmark_css_computed_flow(ks);
      out->writing_mode = bf.writing_mode;
      out->direction = bf.direction;
      *body = k;
      gmark_css_computed_free(ks);
      return GLAY_OK;
    }
    gmark_css_computed_free(ks);
  }
  return GLAY_OK;
}

GLAY_Result glay__gen_principal(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style, GMARK_CSS_Flow * out,
    GLAY_Error * error) {
  GLAY_Node body;
  return principal_body(c, root, root_style, out, &body, error);
}

/* The principal writing mode of the boxes being built, and the body that turned the root's. */
static GLAY_Result principal_take(GLAY_Context * c, GLAY_Node root, const GMARK_CSS_Computed_Style * root_style, GLAY_Error * error) {
  GLAY_Node body;
  const GMARK_CSS_Flow own = gmark_css_computed_flow(root_style);
  GLAY_Result r = principal_body(c, root, root_style, &c->icb_flow, &body, error);
  c->turned_body = r == GLAY_OK && c->icb_flow.writing_mode != own.writing_mode ? body : NULL;
  return r;
}

/* Whether a style's `overflow` is `visible` in both axes. */
static bool overflow_visible(const GLAY_Context * c, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(gmark_css_computed_root(style, c->props.overflow_x), "visible") &&
         glay__is_keyword(gmark_css_computed_root(style, c->props.overflow_y), "visible");
}

/* The element whose `overflow` the viewport takes (CSS Overflow 3, 3.3): the root, or, when the root is an HTML html
   element whose overflow is `visible` in both axes, its first body child whose display is not none (the body
   principal_body() finds, whatever the document mode). `*source` and `*style` (a reference the caller releases). */
static GLAY_Result viewport_source(GLAY_Context * c, GLAY_Node root, GLAY_Node * source, GMARK_CSS_Computed_Style ** style,
    GLAY_Error * error) {
  GMARK_CSS_Computed_Style * rs = NULL;
  GMARK_CSS_Flow f;
  GLAY_Node body = NULL;
  uint64_t v = 0;
  GLAY_Result r;
  *source = NULL;
  *style = NULL;
  if ((r = glay__gen_style(c, root, GLAY_PSEUDO_NONE, &rs, &v, error)) != GLAY_OK) {
    return r;
  }
  if (!rs) {
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
  }
  if ((r = principal_body(c, root, rs, &f, &body, error)) != GLAY_OK) {
    gmark_css_computed_free(rs);
    return r;
  }
  if (body && overflow_visible(c, rs)) {
    GMARK_CSS_Computed_Style * bs = NULL;
    gmark_css_computed_free(rs);
    if ((r = glay__gen_style(c, body, GLAY_PSEUDO_NONE, &bs, &v, error)) != GLAY_OK) {
      return r;
    }
    if (!bs) {
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
    }
    *source = body;
    *style = bs;
    return GLAY_OK;
  }
  *source = root;
  *style = rs;
  return GLAY_OK;
}

/* The nearest element a box stands for: its own, or its parent's (a text run's, an anonymous box's). */
static const GLAY_Box * element_box(const GLAY_Box * b) {
  while (b && !glay_box_node(b)) {
    b = glay_box_parent(b);
  }
  return b;
}

/* A ruby (CSS Ruby 1), once its content is known: a ruby container box, or the first box of a run of misparented internal
   ruby boxes that an anonymous one wraps. What its plan (ruby.c) or its properties hold that layout does not lay out
   as ruby is refused by name, at the box it is found at, or at the ruby; the inline layout asks the same question and
   lays a refused ruby out as the inline boxes it is made of. */
static GLAY_Result ruby_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  GLAY_RubyPlan plan;
  InlineRefusal ir;
  const GLAY_Box * at;
  bool ok = false;
  GLAY_Result r;
  GLAY_RubyRole role;
  const GLAY_Box * first = b;
  if (glay__ruby_principal(&c->inl, b)) {
    /* A block or run-in ruby's principal box: the anonymous ruby container of its children (CSS Ruby 1, 2.1.2). */
    if (!(first = glay__inflow_first(b))) {
      return GLAY_OK;
    }
    role = GLAY_RUBY_PRINCIPAL;
  }
  else if (glay_box_mode(b) != &c->inl.inline_mode) {
    return GLAY_OK;
  }
  else if ((role = glay__ruby_role(&c->inl, b)) != GLAY_RUBY_CONTAINER && !glay__ruby_run_start(&c->inl, b)) {
    return GLAY_OK;
  }
  else if (glay__ruby_in_annotation(&c->inl, b)) {
    return GLAY_OK; /* a nested ruby: its outer ruby's check is its own */
  }
  if ((r = glay__ruby_plan(&c->inl, role == GLAY_RUBY_CONTAINER ? b : NULL, first, &plan, error)) != GLAY_OK) {
    glay__ruby_plan_free(&c->inl, &plan);
    return r;
  }
  at = element_box(b);
  ir.c = c;
  ir.node = at ? glay_box_node(at) : NULL;
  ir.pseudo = at ? glay_box_pseudo(at) : GLAY_PSEUDO_NONE;
  r = glay__inline_ruby_check(&c->inl, &plan, glay__gen_inline_refuse, &ir, &ok, error);
  glay__ruby_plan_free(&c->inl, &plan);
  return r;
}

/* `initial-letter` on box `b`. It applies to an inline-level box first-most in its block container
   (glay__inline_initial_applies()), and elsewhere its used value is `normal`, which is no refusal. An inline box, or a
   ::first-letter (whose values letter_ready() checked), is an initial letter whose content is its own paragraph (inline.c): its text, the inline boxes, atomic inlines, forced line breaks and ruby in
   it. An atomic inline is an atomic initial
   letter (CSS Inline 3, Initial Letter Layout: its box sized as usual but for its automatic block size, and placed as a
   letter), checked as one and marked for layout (glay__box_atomic_letter()). (A ::marker's `initial-letter` is markup's
   to compute, as the properties CSS Lists 3 lets apply to it, which it is not one of.) */
static GLAY_Result letter_check(GLAY_Context * c, const GLAY_Box * b, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
  InlineRefusal ir;
  if (glay_box_anonymous(b) || !s || !glay__inline_level(&c->inl, b) ||
      glay__inline_text(&c->inl, b) || glay__inline_break(&c->inl, b) || !glay__inline_initial_letter(&c->inl, s) ||
      !glay__inline_initial_applies(&c->inl, b)) {
    return GLAY_OK;
  }
  ir.c = c;
  ir.node = glay_box_node(b);
  ir.pseudo = glay_box_pseudo(b);
  if (glay__inline_atomic(&c->inl, b)) {
    bool built = false;
    GLAY_Result r = glay__inline_check_atomic_letter(&c->inl, b, glay__gen_inline_refuse, &ir, &built, error);
    if (r == GLAY_OK && built) {
      glay__box_set_atomic_letter((GLAY_Box *)glay__mutable(b));
    }
    return r;
  }
  return glay__inline_check_initial_letter(&c->inl, s, glay__gen_inline_refuse, &ir, error);
}

/* The box tree; with `regions`, the named flows are looked for first. Without, GLAY_Regions::wanted says whether there may be some. */
static GLAY_Result build_boxes(GLAY_Context * c, bool regions, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_BoxInit init;
  GLAY_Box * icb = NULL, * root_box = NULL;
  GLAY_Node root;
  Made made;
  GLAY_Result r;
  c->inl.feature_values_read = false;
  free_boxes(c);
  c->points_stale = false;
  c->paged_boxes = c->paging != NULL;
  glay__page_refs_begin(c);
  glay__page_uses_begin(c);
  c->box_builds++;
  c->cq_boxes = 0;
  if ((r = glay_box_tree_create(c->a, &c->limits, &c->boxes, error)) != GLAY_OK) {
    return r;
  }
  glay__box_tree_set_caching(c->boxes, true);
  memset(&init, 0, sizeof init);
  init.anonymous = true;
  init.mode = &c->viewport_mode;
  if ((r = glay_box_tree_append(c->boxes, NULL, &init, &icb, error)) != GLAY_OK) {
    return r;
  }
  memset(&c->icb_flow, 0, sizeof c->icb_flow);
  c->turned_body = NULL;
  c->root_is_html = false;
  c->body = NULL;
  if ((r = top_read(c, error)) != GLAY_OK) {
    return r;
  }
  root = t->root(t->user);
  if (!root) {
    return GLAY_OK;
  }
  if (t->kind(t->user, root) != GLAY_NODE_ELEMENT) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The tree's root is not an element", "root");
  }
  c->viewport_data.embedded = c->embedded;
  if (!c->embedded) {
    /* The viewport's overflow; an embedded root's is its own box's. */
    GMARK_CSS_Computed_Style * vs = NULL;
    if ((r = viewport_source(c, root, &c->viewport_data.source, &vs, error)) != GLAY_OK) {
      return r;
    }
    c->viewport_data.style = vs;
  }
  if (c->mode == GLAY_DOCUMENT_QUIRKS && !c->embedded) {
    /* Quirks Mode Standard 2.2: the document's body element is the first child of the document element that is a
       body element, when the document element is an html element. */
    const char * name = t->html_name(t->user, root);
    c->root_is_html = name && strcmp(name, "html") == 0;
    for (GLAY_Node k = c->root_is_html ? t->first_child(t->user, root) : NULL; k && !c->body; k = t->next_sibling(t->user, k)) {
      if (t->kind(t->user, k) == GLAY_NODE_ELEMENT) {
        const char * kn = t->html_name(t->user, k);
        if (kn && strcmp(kn, "body") == 0) {
          c->body = k;
        }
      }
    }
  }
  if (regions && (r = glay__gen_regions_find(c, root, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__gen_element(c, root, GLAY_PSEUDO_NONE, NULL, true, c->root_is_html ? GLAY_FILL_HTML : GLAY_FILL_NONE, NULL, &made,
           error)) != GLAY_OK) {
    return r;
  }
  if (made.makes_box && elsewhere_goes(c, root)) {
    /* Every region is inside the root, so in the flow the root is in, or in one that has its regions there: no flow is shown. */
    gmark_css_computed_free(made.style);
    made.makes_box = false;
  }
  if (!made.makes_box) {
    /* The root generates no box: the initial containing block is empty, in its writing mode all the same. */
    GMARK_CSS_Computed_Style * s = NULL;
    uint64_t v = 0;
    if ((r = glay__gen_style(c, root, GLAY_PSEUDO_NONE, &s, &v, error)) != GLAY_OK) {
      return r;
    }
    r = principal_take(c, root, s, error);
    gmark_css_computed_free(s);
    if (r != GLAY_OK || !c->paging) {
      return r;
    }
    /* It may be a running element, and what sets a named string need not have a box. */
    glay__counters_reset(c->counters, t, &c->langs);
    glay__counters_footnotes(c->counters);
    r = glay__page_names_meet(c, NULL, 0, root, &made, error);
    return r != GLAY_OK ? r : glay__counters_finish(c->counters, glay__gen_counter_images, c, error);
  }
  if ((r = principal_take(c, root, made.style, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    return r;
  }
  const GLAY_RegionElement * own = flowed(c, root, GLAY_PSEUDO_NONE);
  if (own && own->own) {
    r = roots_walk(c, icb, root, made.style, error);
    gmark_css_computed_free(made.style);
    root_box = glay_box_first_child(icb);
  }
  else if (made.frameset) {
    glay__counters_reset(c->counters, t, &c->langs);
    r = glay__gen_frameset_boxes(c, 1, root, &made, icb, error);
    root_box = glay_box_first_child(icb);
  }
  else if ((r = glay__gen_append(c, icb, root, GLAY_PSEUDO_NONE, &made, &root_box, error)) == GLAY_OK) {
    glay__counters_reset(c->counters, t, &c->langs);
    glay__box_set_point(root_box, false, 0);
    r = glay__page_names_meet(c, NULL, 0, root, &made, error);
    /* A root whose `content` replaces it has nothing of its own: no box for its contents, its ::before or its ::after. */
    r = r != GLAY_OK ? r : made.replaced ? glay__box_set_replaced(root_box, &made.rep, error) : glay__gen_walk(c, root, root_box, &made, NULL, error);
  }
  if (r != GLAY_OK) {
    return r;
  }
  if ((r = glay__counters_finish(c->counters, glay__gen_counter_images, c, error)) != GLAY_OK) {
    return r;
  }
  /* Once every text is known: the inline boxes whose edges layout-inline would lose. */
  if ((r = glay__gen_check_boxes(c, root_box, true, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < c->regions.flow_count; i++) {
    /* CSS Regions 1, 3.2: what is around a flow's boxes is the first region, whichever they come to be in. */
    GLAY_NamedFlow * f = &c->regions.flows[i];
    for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
      GLAY_Box * root = glay__gen_flow_root(f, k->tree == SIZE_MAX ? 0 : k->tree);
      if (!root || glay__box_flow_root(root)) {
        continue;
      }
      glay__box_set_around(root, k->box);
      c->within = glay__region_within(root);
      if ((r = glay__gen_check_boxes(c, root, true, error)) != GLAY_OK) {
        return r;
      }
      c->within = NULL;
    }
  }
  /* The line twins (line_twin()), made once their originals are checked; what is refused of both is reported once
     (report()), and a twin's own blocks may add more. */
  for (size_t i = 0; i < c->twin_count && r == GLAY_OK; i++) {
    c->within = glay__gen_within_of(c, c->twin_blocks[i]);
    r = glay__gen_line_twins(c, c->twin_blocks[i], error);
    c->within = NULL;
  }
  return r;
}

static GLAY_Result build(GLAY_Context * c, GLAY_Error * error) {
  const bool regions = c->regions.on;
  GLAY_Result r;
  glay__gen_column_markers_begin(c);
  r = build_boxes(c, regions, error);
  if (!regions && c->regions.wanted && r != GLAY_ERR_OOM) {
    /* The first sign of a named flow: once more, with the flows known. (A document without one is walked once.) What was refused in what
       the flows change is nothing to the caller. */
    if (error) {
      memset(error, 0, sizeof *error);
    }
    r = build_boxes(c, true, error);
  }
  return r;
}

GLAY_Result glay__gen_check_boxes(GLAY_Context * c, GLAY_Box * top, bool count, GLAY_Error * error) {
  GLAY_Result r;
  for (const GLAY_Box * b = top; b; b = glay__gen_next_in(b, top)) {
    if (count && c->cq && !glay_box_anonymous(b) && cq_box(b) && glay_box_style(b)) {
      GMARK_CSS_Container_Info info;
      if (gmark_css_container_info((const GMARK_CSS_Computed_Style *)glay_box_style(b), &info) == GMARK_CSS_OK &&
          (info.types & CQ_TYPES)) {
        c->cq_boxes++;
      }
    }
    glay__gen_math_embellish((GLAY_Box *)glay__mutable(b));
    if ((r = letter_check(c, b, error)) != GLAY_OK ||
        (r = glay__gen_first_line_check(c, b, error)) != GLAY_OK || 
        (r = ruby_check(c, b, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Generate the boxes, keeping what box generation asks the view source (view_note()). */
static GLAY_Result build_asking(GLAY_Context * c, GLAY_Error * error) {
  GLAY_Result r;
  c->asked_n = 0;
  c->asking = true;
  c->dpr_built = c->dpr;
  r = build(c, error);
  c->asking = false;
  return r;
}

/* build_asking(), with every counter's starting value known. */
static GLAY_Result build_settled(GLAY_Context * c, GLAY_Error * error) {
  bool restyled = false;
  GLAY_Result r = GLAY_OK;
  for (int i = 0; r == GLAY_OK && (!i || (i == 1 && glay__counters_again(c->counters))); i++) {
    /* (Once more: text a ::first-letter was taken from read a reversed counter whose starting value the walk had not reached,
       glay__gen_first_letter_generated().) */
    if (c->cq && (r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_RESTART, &restyled, error)) != GLAY_OK) {
      return r;
    }
    r = build_asking(c, error);
  }
  return r;
}

/* The boxes, current with the tree: the restyled elements restyled, or the box tree generated again. With container
   queries a generation reads every style again, so the report of reads starts again before it. */
static GLAY_Result ensure_boxes(GLAY_Context * c, GLAY_Error * error) {
  /* A page after the first goes on from a place in these boxes: what has no version to compare is asked again at the next page 1. (A change that was told of ends the token.) */
  const bool goes_on = c->paging && c->paging->in->number > 1;
  GLAY_Result r;
  if ((c->running || c->ref_count || (c->points_stale && c->paging)) && c->boxes && c->paged_boxes != (c->paging != NULL)) {
    c->rebuild = true; /* a running element is in the flow of a layout that is not in pages, and no reference has a page there */
  }
  if (c->parented && !goes_on) {
    c->rebuild = true; /* its styles made from given parents have no version to compare (style_with_parents) */
  }
  if (!c->rebuild && c->boxes && top_changed(c)) {
    c->rebuild = true;
  }
  if (c->check_restyles && c->restyles_reported && c->edited && c->boxes && !c->restyle_all && !c->parented && !c->cq_boxes &&
      c->dpr == c->dpr_built && (r = glay__gen_restyles_check(c, error)) != GLAY_OK) {
    return r; /* (nothing is taken: the next layout checks again) */
  }
  c->edited = false;
  c->restyle_all = false;
  /* With the promise, an element that cannot take its new style in place is generated again in its parent's content. */
  const bool lists = c->restyles_reported && !c->regions.own;
  if (!c->rebuild && c->boxes && c->listed_count && (r = glay__gen_lists_plan(c, error)) != GLAY_OK) {
    c->rebuild = true;
    return r;
  }
  if (!c->rebuild && c->boxes) {
    /* (A fragment box has a style that is not its element's, and so has the marker of a column.) */
    /* (Which element a reference leads to, one that led nowhere too, has no version: an id may have moved.) */
    bool rebuild = (c->regions.own || c->column_states_count || c->ref_asked) && c->restyled_count;
    bool more = false;
    for (size_t i = 0; i < c->restyled_count && !rebuild; i++) {
      const GLAY_Node n = c->restyled[i];
      bool again = false;
      if (c->listed_count && glay__gen_lists_hold(c, n)) {
        continue;
      }
      if ((r = glay__gen_restyle(c, n, &again, error)) != GLAY_OK) {
        c->rebuild = true;
        c->restyled_count = 0;
        return r;
      }
      if (again) {
        /* (The root element is in no one's content, and what is above it has no box to generate.) */
        if (!lists || n == c->tree->root(c->tree->user) || !glay__gen_lists_add(c, n, true)) {
          rebuild = true;
        }
        more = true;
      }
    }
    c->rebuild = rebuild;
    if (!c->rebuild && more && (r = glay__gen_lists_plan(c, error)) != GLAY_OK) {
      c->rebuild = true;
      c->restyled_count = 0;
      return r;
    }
  }
  c->restyled_were = c->restyled_count;
  c->restyled_count = 0;
  if (!c->rebuild && c->boxes) {
    /* Generated text that read a counter style name depends on the definitions too, which no style version follows:
       when they moved, the boxes are generated again (design.md §4). */
    uint64_t was = 0;
    if (glay__counters_styles_read(c->counters, &was)) {
      const GMARK_CSS_Counter_Style * s = NULL;
      uint64_t now = 0;
      if ((r = c->tree->counter_style(c->tree->user, "decimal", 7, 0, &s, &now, error)) != GLAY_OK) {
        c->rebuild = true;
        return r;
      }
      c->rebuild = now != was;
    }
  }
  if (!c->rebuild && c->boxes && c->dpr != c->dpr_built) {
    /* Every length a box or a paragraph keeps is in device pixels: another ratio is a first layout. */
    c->rebuild = true;
  }
  if (!c->rebuild && c->boxes && view_changed(c)) {
    /* An element's relevance to the user, or its last remembered size while it skips its contents, decides which boxes
       it has and what its size containment takes (containment_check()): the view source answers otherwise now. */
    c->rebuild = true;
  }
  if (c->boxes && c->inl.url_shape_read && !goes_on) {
    /* A shape's geometry has no version of its own, so a box placed on an `offset-path: url()` is made again. */
    c->rebuild = true;
  }
  c->inl.url_shape_read = c->inl.url_shape_read && goes_on;
  if (!c->rebuild && c->boxes && c->inl.feature_values_read) {
    /* So does text set with the alternates a family's @font-feature-values names (inline.c, alternates_of()): the
       paragraphs kept with the boxes hold the features it selected. */
    const GMARK_CSS_Feature_Values * fv = NULL;
    uint64_t now = 0;
    if ((r = c->tree->feature_values(c->tree->user, "", 0, 0, &fv, &now, error)) != GLAY_OK) {
      c->rebuild = true;
      return r;
    }
    c->rebuild = now != c->inl.feature_values_version;
  }
  if (!c->rebuild && c->boxes && c->listed_count && (r = glay__gen_lists_build(c, error)) != GLAY_OK) {
    free_boxes(c);
    c->rebuild = true;
    c->listed_count = 0;
    c->edited_count = 0;
    return r;
  }
  c->listed_count = 0;
  c->edited_count = 0;
  if (c->rebuild || !c->boxes) {
    if ((r = build_settled(c, error)) == GLAY_OK) {
      bool more = false;
      /* A cross-reference shows what is later in the document (page_refs.c). */
      for (bool first = true; (r = glay__page_refs_built(c, first, &more, error)) == GLAY_OK && more && (r = build_settled(c, error)) == GLAY_OK; first = false) {
      }
    }
    if (r != GLAY_OK) {
      free_boxes(c);
      c->rebuild = true;
      return r;
    }
    {
      /* A border width of a style is whole device pixels at the ratio the style was computed at, and at no other. */
      const GLAY_Box * root = glay__box_root_element(glay_box_tree_root(c->boxes));
      const GMARK_CSS_Computed_Style * style = root ? (const GMARK_CSS_Computed_Style *)glay_box_style(root) : NULL;
      if (style && gmark_css_computed_device_pixel_ratio(style) != c->dpr) {
        free_boxes(c);
        c->rebuild = true;
        return glay__gen_fail(error, GLAY_ERR_INVALID, "The environment's device pixel ratio is not the one the styles were computed at",
            "device_pixel_ratio");
      }
    }
    c->rebuild = false;
  }
  glay__box_tree_set_outdated(c->boxes, false);
  return GLAY_OK;
}

/* Have the tree give styles whose viewport units are of `size`, in device px, NULL for its own viewport. The boxes are made again where theirs are of another. */
static GLAY_Result set_units(GLAY_Context * c, const GLAY_Unit * size, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_VIEWPORT)) {
    const double px[2] = {size ? glay_unit_to_css_px(size[0], c->dpr) : 0, size ? glay_unit_to_css_px(size[1], c->dpr) : 0};
    uint64_t version = 0;
    if ((r = c->tree->viewport(c->tree->user, size ? px : NULL, &version, error)) != GLAY_OK) {
      return r;
    }
    if (version != c->units_version || (size != NULL) != c->in_page_units ||
        (size && (glay_unit_cmp(size[0], c->units[0]) != 0 || glay_unit_cmp(size[1], c->units[1]) != 0))) {
      c->rebuild = true;
      c->restyle_all = true;
    }
    c->units_version = version;
  }
  c->in_page_units = size != NULL;
  if (size) {
    memcpy(c->units, size, sizeof c->units);
  }
  if (c->cq) {
    /* (the conditions are asked with the styles there are now) */
    bool restyled = false;
    r = c->tree->containers(c->tree->user, &c->cq_source, 0, &restyled, error);
    c->rebuild = c->rebuild || restyled;
  }
  return r;
}

/* The initial containing block of a document in pages, which viewport units and the room of an orthogonal flow are of, is page 1's area. It hangs on the boxes for nothing but the name of the page and its side. So the
   boxes are made with the units of the time before, or of a page that nothing names, and again if page 1 turns out to have another
   area; the name and the side are of properties that hold no length, so that settles it. */
static GLAY_Result page_units(GLAY_Context * c, GLAY_Error * error) {
  GLAY_Unit size[2];
  GLAY_Result r;
  if (!c->paging) {
    return set_units(c, NULL, error);
  }
  if (c->in_page_units) {
    memcpy(size, c->units, sizeof size);
  }
  else if (c->paging->in->number != 1) {
    return set_units(c, NULL, error); /* the token it continues from is of boxes that are gone: glay__page_lay_out() */
  }
  else if ((r = glay__page_first_area(c, size, error)) != GLAY_OK) {
    return r;
  }
  if ((r = set_units(c, size, error)) != GLAY_OK || c->paging->in->number != 1) {
    return r;
  }
  return (r = ensure_boxes(c, error)) != GLAY_OK || (r = glay__page_first_area(c, size, error)) != GLAY_OK ? r : set_units(c, size, error);
}

GLAY_Result glay__gen_lay_out(GLAY_Context * c, const GLAY_Environment * env, bool only_kept, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_ConstraintSpace space;
  GLAY_LayoutResult * hit;
  GLAY_Box * icb = glay_box_tree_root(c->boxes);
  GLAY_Unit width = c->embedded ? c->embed_width : glay__viewport_width(env);
  GLAY_Unit height = c->embedded ? c->embed_height : glay__viewport_height(env);
  if (c->paging) {
    const GLAY_Environment own = glay__environment_of(env, c->units[0], c->units[1]);
    return glay__page_lay_out(c, &own, out, error);
  }
  glay_space_init(&space);
  space.flow = c->icb_flow;
  c->inl.root_flow = c->icb_flow;
  space.environment = env;
  if (gmark_css_flow_axis(&space.flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    space.available_inline.value = width;
    space.available_block.value = height;
  }
  else {
    space.available_inline.value = height;
    space.available_block.value = width;
  }
  space.available_inline.kind = GLAY_SIZE_DEFINITE;
  space.available_block.kind = GLAY_SIZE_DEFINITE;
  space.percent_inline = space.available_inline;
  space.percent_block = space.available_block;
  hit = glay__box_cached(icb);
  if (hit && glay_layout_result_admits(hit, &space)) {
    glay__box_tree_counts(c->boxes)->hits++;
    *out = glay_layout_result_ref(hit);
    return GLAY_OK;
  }
  if (only_kept) {
    *out = NULL;
    return GLAY_OK;
  }
  return glay_layout(icb, &space, &c->limits, c->a, out, error);
}

typedef struct CQAny {
  bool any;
} CQAny;

static bool cq_any_reader(void * user, const GLAY_ContainerRead * read) {
  (void)read;
  ((CQAny *)user)->any = true;
  return false;
}

/* Whether a style reads what of a container's answer changed, `kinds`: `*any` is set then, and left as it is otherwise. */
static GLAY_Result cq_read(GLAY_Context * c, GLAY_Node node, GMARK_CSS_Container_Pseudo pseudo, uint32_t kinds, bool * any, GLAY_Error * error) {
  CQAny found = {false};
  GLAY_Result r = !kinds || *any ? GLAY_OK : c->tree->container_reads(c->tree->user, node, pseudo, kinds, cq_any_reader, &found, error);
  *any = *any || (r == GLAY_OK && found.any);
  return r;
}

/* After a layout: the containers' answers it found (`cq_next`) against those its styles read (`cq_now`). `*again` when
   an answer that a style read changed, so the styles must be computed again and the tree laid out again; `*cycle` when
   the answers are back to those before the last (a scroll-state answer that a style it changes changes back: CSS
   Conditional 5, 6.3.1, "Scroll state may cause layout cycles"). The answers are taken in either case. */
static GLAY_Result cq_compare(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, bool * again, bool * cycle,
    GLAY_Error * error) {
  CQSnap t;
  size_t i = 0, j = 0;
  GLAY_Result r;
  *again = *cycle = false;
  c->cq_next.n = 0;
  if ((r = cq_collect(c, res, env, &c->cq_next, error)) != GLAY_OK) {
    return r;
  }
  cq_sort(&c->cq_next);
  while (i < c->cq_now.n || j < c->cq_next.n) {
    const CQEntry * a = i < c->cq_now.n ? &c->cq_now.e[i] : NULL;
    const CQEntry * b = j < c->cq_next.n ? &c->cq_next.e[j] : NULL;
    GLAY_Node node;
    GMARK_CSS_Container_Pseudo pseudo;
    uint32_t kinds;
    int order = a && b ? cq_key(a->node, a->pseudo, b->node, b->pseudo) : a ? -1 : 1;
    if (order == 0) {
      node = a->node;
      pseudo = a->pseudo;
      kinds = cq_changed(a, b);
      i++;
      j++;
    }
    else if (order < 0) {
      node = a->node;
      pseudo = a->pseudo;
      kinds = cq_changed(a, NULL);
      i++;
    }
    else {
      node = b->node;
      pseudo = b->pseudo;
      kinds = cq_changed(NULL, b);
      j++;
    }
    if ((r = cq_read(c, node, pseudo, kinds, again, error)) != GLAY_OK) {
      return r;
    }
  }
  *cycle = *again && c->cq_prev_valid && cq_snaps_equal(&c->cq_next, &c->cq_prev);
  c->cq_prev_valid = true;
  t = c->cq_prev;
  c->cq_prev = c->cq_now;
  c->cq_now = c->cq_next;
  c->cq_next = t;
  return GLAY_OK;
}

static GLAY_Result cq_copy(GLAY_Context * c, CQSnap * to, const CQSnap * from, GLAY_Error * error) {
  to->n = 0;
  for (size_t i = 0; i < from->n; i++) {
    if (!cq_push(c->a, to, &from->e[i])) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the query containers' answers", NULL);
    }
  }
  return GLAY_OK;
}

/* Add to the answers `to` those of `from` whose containers are not among them. */
static GLAY_Result cq_join(GLAY_Context * c, CQSnap * to, const CQSnap * from, GLAY_Error * error) {
  const size_t had = to->n;
  for (size_t i = 0; i < from->n; i++) {
    const CQSnap sorted = {to->e, had, had};
    if (!cq_find(&sorted, from->e[i].node, from->e[i].pseudo) && !cq_push(c->a, to, &from->e[i])) {
      return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the query containers' answers", NULL);
    }
  }
  cq_sort(to);
  return GLAY_OK;
}

/* Page 1 begins. If the pages before it found other answers than their styles were computed with, the styles are computed again with those.
   (The tokens handed out are of the boxes there were, so that is not done before.) */
static GLAY_Result cq_pages_begin(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_PageInput * in = c->paging->in;
  /* (Another document, or pages of another size, answer otherwise for reasons of their own: that is no cycle.) */
  const bool same = !c->cq_told && glay_unit_cmp(in->width, c->cq_size[0]) == 0 && glay_unit_cmp(in->height, c->cq_size[1]) == 0;
  bool restyled = false;
  GLAY_Result r = GLAY_OK;
  c->cq_size[0] = in->width;
  c->cq_size[1] = in->height;
  c->page_refused = NULL;
  c->cq_told = false;
  c->cq_before_valid = c->cq_off && same;
  c->cq_again = c->cq_before_valid ? c->cq_again : 0;
  if (c->cq_off) {
    if (++c->cq_again > c->limits.max_restarts) {
      c->cq_again = 0;
      c->cq_off = false;
      return glay__gen_fail(error, GLAY_ERR_LIMIT, "Container queries did not settle within the restart limit", "max_restarts");
    }
    if ((r = cq_copy(c, &c->cq_before, &c->cq_now, error)) != GLAY_OK || (!c->cq_whole && (r = cq_join(c, &c->cq_found, &c->cq_now, error)) != GLAY_OK) ||
        (r = cq_copy(c, &c->cq_given, &c->cq_found, error)) != GLAY_OK) {
      return r;
    }
    const CQSnap t = c->cq_now;
    c->cq_now = c->cq_found;
    c->cq_found = t;
    c->cq_off = false;
    c->rebuild = true;
    c->cq_passes++;
    r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_CHANGED, &restyled, error);
  }
  c->cq_whole = false;
  c->cq_found.n = 0;
  return r;
}

/* cq_compare() for a page. A container answers from the first page it is on. One that is on none of the pages so far keeps the answer it had until the
   last page is laid out. Page 1 is laid out again at once (`*again`), since nothing is handed out yet; after a later one the pages are not settled.
   `*cycle`: the answers are back to those before the last, in page 1 (against `cq_prev`) or in all the pages: they
   find again what page 1 had answered otherwise since, or what the styles had before (`cq_found`, against `cq_now`). */
static GLAY_Result cq_page(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, bool * again, bool * cycle, GLAY_Error * error) {
  const bool first = c->paging->in->number == 1, last = !c->paging->next;
  bool stale = false;
  GLAY_Result r;
  *again = *cycle = false;
  if (first) {
    c->cq_found.n = 0;
  }
  c->cq_next.n = 0;
  if ((r = cq_collect(c, res, env, &c->cq_next, error)) != GLAY_OK) {
    return r;
  }
  cq_sort(&c->cq_next);
  for (size_t i = 0; r == GLAY_OK && i < c->cq_next.n; i++) {
    const CQEntry * e = &c->cq_next.e[i];
    if (!cq_find(&c->cq_found, e->node, e->pseudo)) {
      r = cq_read(c, e->node, e->pseudo, cq_changed(cq_find(&c->cq_now, e->node, e->pseudo), e), &stale, error);
    }
  }
  if (r != GLAY_OK || (r = cq_join(c, &c->cq_found, &c->cq_next, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; last && r == GLAY_OK && i < c->cq_now.n; i++) {
    const CQEntry * e = &c->cq_now.e[i];
    if (!cq_find(&c->cq_found, e->node, e->pseudo)) {
      r = cq_read(c, e->node, e->pseudo, cq_changed(e, NULL), &stale, error);
    }
  }
  if (r != GLAY_OK) {
    return r;
  }
  if (stale && first) {
    CQSnap t = c->cq_prev;
    if (!last && (r = cq_join(c, &c->cq_next, &c->cq_now, error)) != GLAY_OK) {
      return r;
    }
    *again = true;
    *cycle = c->cq_prev_valid && cq_snaps_equal(&c->cq_next, &c->cq_prev);
    c->cq_prev_valid = true;
    c->cq_prev = c->cq_now;
    c->cq_now = c->cq_next;
    c->cq_next = t;
    c->cq_whole = last;
    return GLAY_OK;
  }
  c->cq_off = c->cq_off || stale;
  c->cq_whole = last;
  if (last && c->cq_off) {
    *cycle = c->cq_before_valid && (cq_snaps_equal(&c->cq_found, &c->cq_before) || cq_snaps_equal(&c->cq_found, &c->cq_given));
    c->cq_off = !*cycle;
  }
  else if (last) {
    r = cq_copy(c, &c->cq_now, &c->cq_found, error); /* (what differs is read by nothing) */
  }
  return r;
}

typedef struct CQRefusals {
  GLAY_Context * c;
  Seen seen; /* the refusals made, by node: assumed metrics' bits */
  GLAY_Refusal first;
  bool any;
  GLAY_Result status;
  GLAY_Error * error;
} CQRefusals;

/* One refusal found once the layout ended: the strict form fails on the first; the reporting form reports each. */
static bool cq_refuse(CQRefusals * q, GLAY_Node node, GLAY_Pseudo pseudo, const char * feature, const char * step) {
  GLAY_Refusal rf;
  rf.node = node;
  rf.pseudo = pseudo;
  rf.feature = feature;
  rf.step = step;
  if (!q->any) {
    q->first = rf;
    q->any = true;
  }
  if (q->c->strict) {
    return false;
  }
  if ((q->status = report(q->c, &rf, q->error)) != GLAY_OK) {
    return false;
  }
  return true;
}

static bool cq_refuse_read(void * user, const GLAY_ContainerRead * read) {
  CQRefusals * q = (CQRefusals *)user;
  unsigned had = glay__gen_seen_get(&q->seen, read->element);
  unsigned want = read->assumed & ~had;
  if (!read->element || !want) {
    return true;
  }
  if (!glay__gen_seen_add(q->c->a, &q->seen, read->element, want)) {
    q->status = glay__gen_fail(q->error, GLAY_ERR_OOM, "Out of memory keeping the refusals of container queries", NULL);
    return false;
  }
  /* A size feature answered with a font-relative length whose metric nothing measured (GMARK_CSS_Container_Read's
     `assumed`): refused as the same unit in a value is (metrics_check()), step `-`. */
  for (unsigned bit = 1; bit != 0 && bit <= want; bit <<= 1) {
    if (want & bit) {
      const char * feature = glay_font_metric_feature(bit);
      if (!cq_refuse(q, read->element, GLAY_PSEUDO_NONE, feature ? feature : "a font-relative unit without the font's metric", "-")) {
        return false;
      }
    }
  }
  return true;
}

/* The refusals container queries make once the answers stand: an assumed metric behind a query's answer, and, where the answers flip with the
   styles they decide, those that differ from `flip` (NULL: they do not). */
static GLAY_Result cq_refusals(GLAY_Context * c, const CQSnap * flip, GLAY_Error * error) {
  CQRefusals q;
  GLAY_Result r = GLAY_OK;
  memset(&q, 0, sizeof q);
  q.c = c;
  q.status = GLAY_OK;
  q.error = error;
  for (size_t i = 0; i < c->cq_now.n; i++) {
    const CQEntry * e = &c->cq_now.e[i];
    uint32_t changed = flip ? cq_changed(e, cq_find(flip, e->node, e->pseudo)) : 0;
    if (changed &&
        !cq_refuse(&q, e->node, e->pseudo == GMARK_CSS_CONTAINER_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE,
            changed & GMARK_CSS_CONTAINER_READ_ANCHORED && !(changed & GMARK_CSS_CONTAINER_READ_SCROLL_STATE)
                ? "an anchored query whose answer changes the position option it reads (a layout cycle)"
            : c->paging && changed & GMARK_CSS_CONTAINER_READ_SIZE
                ? "a query that moves its container to a page that answers it otherwise (a layout cycle)"
                : "a scroll-state query whose answer changes the scroll state it reads (a layout cycle)",
            "-")) {
      break;
    }
  }
  if (!(c->strict && q.any) &&
      (r = c->tree->container_reads(c->tree->user, NULL, GMARK_CSS_CONTAINER_NO_PSEUDO, GMARK_CSS_CONTAINER_READ_ALL, cq_refuse_read,
           &q, error)) == GLAY_OK) {
    r = q.status;
  }
  glay__gen_seen_clear(c->a, &q.seen);
  if (r == GLAY_OK && c->strict && q.any) {
    r = fail_refused(error, q.first.node, q.first.feature);
  }
  return r;
}

/* The last remembered sizes the layout gives the caller (CSS Sizing 4, 5.2.2): "if an element has a
   contain-intrinsic-size: auto keyword in contain-intrinsic-size property ... but does not have size containment, record
   the current inner dimensions of its principal box". The elements whose box layout keeps an inner (content) box: a
   block container's, an atomic inline's, a replaced element's; an inline box's is no inner box any containment uses
   (size containment does not apply to one, CSS Containment 2, 3.2), so it records nothing. Physical, in CSS px. */
static GLAY_Result remember_size(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Error * error) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && !glay_box_anonymous(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE && glay_box_node(b) && glay_box_style(b) &&
      !glay__box_skip(b)->skipping) {
    const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    GLAY_Containment k;
    GLAY_LogicalRect content;
    bool any = false;
    glay__containment_read(&c->props, style, &k);
    for (int w = 0; w < 2 && !k.size; w++) {
      GLAY_Unit ignored;
      bool remembered = false, clamped = false;
      GLAY_Result r = glay__contain_intrinsic(&c->props, style, w == 0, &ignored, &remembered, &clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      any = any || remembered;
    }
    if (any && glay__fragment_content(f, &content) &&
        (c->remember_n == 0 || c->remember[c->remember_n - 1].element != glay_box_node(b))) {
      const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
      bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
      GLAY_RememberedSize * e;
      if (c->remember_n == c->remember_cap) {
        size_t cap = c->remember_cap ? c->remember_cap * 2 : 16;
        GLAY_RememberedSize * grown = (GLAY_RememberedSize *)c->a->realloc_fn(c->a->ctx, c->remember, cap * sizeof *grown);
        if (!grown) {
          return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the last remembered sizes", NULL);
        }
        c->remember = grown;
        c->remember_cap = cap;
      }
      e = &c->remember[c->remember_n++];
      e->element = glay_box_node(b);
      e->width = glay_unit_from_css_px(glay_unit_to_css_px(horizontal ? content.size.inline_size : content.size.block_size, c->dpr), 1.0, NULL);
      e->height = glay_unit_from_css_px(glay_unit_to_css_px(horizontal ? content.size.block_size : content.size.inline_size, c->dpr), 1.0, NULL);
    }
  }
  return GLAY_OK;
}

/* remember_size() over the fragments, in preorder. */
static GLAY_Result remember_sizes(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Error * error) {
  FragmentWalk w = {NULL, 0, 0};
  GLAY_Result r = GLAY_OK;
  while (f && (r = remember_size(c, f, error)) == GLAY_OK) {
    if (!walk_children(c->a, &w, f)) {
      r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping the last remembered sizes", NULL);
      break;
    }
    f = w.n ? w.items[--w.n] : NULL;
  }
  c->a->free_fn(c->a->ctx, w.items);
  return r;
}

/* The refusal's feature for one bit of GMARK_CSS_Assumed_Metric behind a media query; NULL for none of them. */
static const char * media_feature(uint32_t bit) {
  /* By bit, in GMARK_CSS_Assumed_Metric's order. */
  static const char * const features[] = {
      "a media query with ex units without the initial font's metric",
      "a media query with ch units without the initial font's metric",
      "a media query with cap units without the initial font's metric",
      "a media query with ic units without the initial font's metric",
      "a media query with lh units without the initial font's metric",
      "a media query with rex units without the initial font's metric",
      "a media query with rch units without the initial font's metric",
      "a media query with rcap units without the initial font's metric",
      "a media query with ric units without the initial font's metric",
      "a media query with rlh units without the initial font's metric",
  };
  for (size_t i = 0; i < sizeof features / sizeof features[0]; i++) {
    if (bit == (uint32_t)1 << i) {
      return features[i];
    }
  }
  return NULL;
}

/* The media queries of the tree's rules that rest on a font metric nothing measured (the styled tree's
   `media_assumed`): which rules apply to every element is then a guess, refused at the root element, step `-` (the
   caller's media environment answers the initial font's metrics). Each bit in `*bits`. */
static GLAY_Result media_assumed(GLAY_Context * c, uint32_t * bits, GLAY_Error * error) {
  *bits = 0;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_MEDIA_ASSUMED)) {
    return GLAY_OK;
  }
  return c->tree->media_assumed(c->tree->user, bits, error);
}

static GLAY_Result media_refusals(GLAY_Context * c, uint32_t bits, GLAY_Error * error) {
  GLAY_Node root = bits ? c->tree->root(c->tree->user) : NULL;
  for (uint32_t bit = 1; bits && bit; bit <<= 1) {
    GLAY_Refusal rf;
    if (!(bits & bit)) {
      continue;
    }
    bits &= ~bit;
    rf.node = root;
    rf.pseudo = GLAY_PSEUDO_NONE;
    rf.feature = media_feature(bit);
    rf.step = "-";
    if (!rf.feature) {
      rf.feature = "a media query with a font-relative unit without the initial font's metric"; /* a mark newer than this build */
    }
    if (c->strict) {
      return fail_refused(error, rf.node, rf.feature);
    }
    GLAY_Result r = report(c, &rf, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The diagnostics the box tree holds and those its layout found, each node once for each code, given to the result; with
   `strict_diagnostics`, the layout fails with the first. */
static GLAY_Result diagnose(GLAY_Context * c, GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Diagnostic * list = NULL;
  size_t n = 0, found = 0, cap = 16;
  GLAY_Node * seen = NULL; /* a table for each code */
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < c->refusal_count; i++) {
    found += c->refusals[i].feature == kMissingMeasure;
  }
  for (size_t i = 0; i < o->refusal_count; i++) {
    found += o->refusals[i].feature == glay__diag_grid_clamped;
  }
  if (!found) {
    return GLAY_OK;
  }
  while (cap < found * 2) {
    cap *= 2;
  }
  list = (GLAY_Diagnostic *)c->a->malloc_fn(c->a->ctx, found * sizeof *list);
  seen = (GLAY_Node *)c->a->calloc_fn(c->a->ctx, 2 * cap, sizeof *seen);
  if (!list || !seen) {
    r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a layout's diagnostics", NULL);
    goto done;
  }
  for (size_t i = 0; i < c->refusal_count + o->refusal_count; i++) {
    const bool laid = i >= c->refusal_count;
    const char * feature = laid ? o->refusals[i - c->refusal_count].feature : c->refusals[i].feature;
    GLAY_Node node;
    GLAY_Node * table = laid ? seen + cap : seen;
    size_t at;
    if (feature != (laid ? glay__diag_grid_clamped : kMissingMeasure)) {
      continue;
    }
    node = laid ? glay_box_node(o->refusals[i - c->refusal_count].box) : c->refusals[i].node;
    for (at = (size_t)(((uintptr_t)node >> 4) * 2654435761u) & (cap - 1); table[at] && table[at] != node;
        at = (at + 1) & (cap - 1)) {
    }
    if (table[at]) {
      continue;
    }
    table[at] = node;
    list[n].code = laid ? GLAY_DIAG_GRID_CLAMPED : GLAY_DIAG_MISSING_MEASURE;
    list[n].node = node;
    n++;
  }
  if (c->strict_diagnostics) {
    const bool clamped = list[0].code == GLAY_DIAG_GRID_CLAMPED;
    r = glay__gen_fail(error, GLAY_ERR_INVALID, clamped ? "A grid is larger than the furthest supported line" : "A replaced element has no measurement",
        clamped ? "grid" : "replaced");
    if (error) {
      error->node = list[0].node;
    }
  }
  else if (!glay__layout_result_diagnose(res, list, n)) {
    r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a layout's diagnostics", NULL);
  }
done:
  c->a->free_fn(c->a->ctx, list);
  c->a->free_fn(c->a->ctx, seen);
  return r;
}

/* The option each box with position options is laid out with, for the caller to record. */
static GLAY_Result list_choices(GLAY_Context * c, GLAY_Error * error) {
  const GLAY_Box * top = glay_box_tree_root(c->boxes);
  for (const GLAY_Box * first = top; first; first = glay_box_next_sibling(first)) {
    for (const GLAY_Box * b = first; b;) {
      const GLAY_PositionState * st = glay__box_position_state(b);
      const GLAY_Box * next = glay_box_first_child(b);
      if (st->has_options && st->placed && !glay__region_later(b)) {
        if (c->choice_count == c->choice_capacity) {
          size_t capacity = c->choice_capacity ? c->choice_capacity * 2 : 8;
          GLAY_PositionChoice * grown =
              (GLAY_PositionChoice *)c->a->realloc_fn(c->a->ctx, c->choices, capacity * sizeof *grown);
          if (!grown) {
            return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory listing position options", NULL);
          }
          c->choices = grown;
          c->choice_capacity = capacity;
        }
        GLAY_PositionChoice * o = &c->choices[c->choice_count++];
        memset(o, 0, sizeof *o);
        o->element = glay_box_node(b);
        o->pseudo = glay_box_pseudo(b);
        o->option = st->option;
        o->containing_flow = st->containing_flow;
      }
      while (!next && b != first) {
        next = glay_box_next_sibling(b);
        b = glay_box_parent(b);
      }
      b = next;
    }
  }
  return GLAY_OK;
}

/* A layout of the tree: in the viewport, or with `block` in a fixed containing block. */
static GLAY_Result layout_context(GLAY_Context * c, const GLAY_ContainingBlock * block, const GLAY_Environment * env,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_LayoutResult * res = NULL;
  bool again = false, cycle = false;
  uint32_t media = 0;
  GLAY_Result r;
  if (!c || !env || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A layout needs a context, an environment and somewhere to put the result",
        !c ? "context" : !env ? "environment" : "out");
  }
  if (glay_unit_cmp(env->viewport_width, glay_unit_zero()) < 0 || glay_unit_cmp(env->viewport_height, glay_unit_zero()) < 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The viewport's size is negative", "environment");
  }
  if ((block != NULL) != c->embedded) {
    /* The other kind of root: its box tree is another one. */
    c->embedded = block != NULL;
    c->rebuild = true;
  }
  if (block) {
    c->embed_width = glay__device(block->width, glay__device_pixel_ratio(env));
    c->embed_height = glay__device(block->height, glay__device_pixel_ratio(env));
  }
  c->view = env->view;
  c->dpr = glay__device_pixel_ratio(env);
  c->inl.ratio = c->dpr;
  c->inl.grid = 1.0;
  c->remember_n = 0;
  c->scrolls.count = 0;
  c->choice_count = 0;
  c->cq_prev_valid = false;
  if (c->paging && c->paging->in->number == 1) {
    glay__page_refs_pages(c);
    glay__page_uses_pages(c);
    if (glay_unit_cmp(c->snap_size[0], c->paging->in->width) != 0 || glay_unit_cmp(c->snap_size[1], c->paging->in->height) != 0) {
      c->snap_size[0] = c->paging->in->width;
      c->snap_size[1] = c->paging->in->height;
      c->rebuild = c->rebuild || c->snap_count;
      glay__page_snaps_clear(c);
    }
  }
  if ((c->paging && c->cq && c->paging->in->number == 1 && (r = cq_pages_begin(c, error)) != GLAY_OK) || (r = page_units(c, error)) != GLAY_OK) {
    return r;
  }
  if ((r = media_assumed(c, &media, error)) != GLAY_OK || (c->strict && (r = media_refusals(c, media, error)) != GLAY_OK)) {
    return r;
  }
  /* Container queries (CSS Conditional 5; design.md §12): a container's box is laid out before the styles inside it are
     final, so the layout is done again, with the answers it found, until no answer a style read changes. A container's
     size does not depend on what is inside it (the containment `container-type` gives), so a chain of nested containers
     settles in as many layouts as it is deep; a scroll-state answer can flip with the styles it decides, which ends the
     loop as a refusal. The count is bounded by `max_restarts` (GLAY_Limits): past it the layout fails, never loops. */
  /* Anchor positioning: a box laid out before what its anchors have scrolled by is known is laid out again with it,
     once (CSS Anchor Positioning 1, "anchor recalculation point"). */
  bool placed_again = false;
  uint64_t sought = 0; /* layouts to find how many fragment boxes there are */
  uint64_t marking = 0; /* ... and how many columns with a marker */
  unsigned scrolled = 0; /* ... and how often for the states of scroll markers and buttons */
  c->fragments.on = false;
  if (c->boxes && (glay__box_tree_anchor_users(c->boxes) || glay__box_tree_option_users(c->boxes)) &&
      (r = glay__anchor_restart(env->view, glay_box_tree_root(c->boxes), error)) != GLAY_OK) {
    return r;
  }
  for (uint64_t pass = 0;;) {
    again = false;
    if ((r = ensure_boxes(c, error)) != GLAY_OK) {
      return r;
    }
    if (c->strict && first_refusal(c) && (!c->cq || (c->cq_boxes == 0 && c->cq_now.n == 0))) {
      /* No container's box decides a style: the styles are final, and so is the first refusal. */
      r = fail_refused(error, first_refusal(c)->node, first_refusal(c)->feature);
      free_boxes(c);
      c->rebuild = true;
      return r;
    }
    if (c->paging && c->regions.on) {
      /* A chain goes through the regions of all the pages, which are laid out one at a time. */
      return glay__unbuilt(error, "regions in pages", "7.Z2b");
    }
    bool more = false;
    if ((r = c->regions.on ? glay__regions_lay_out(c, env, &more, &res, error) : glay__gen_lay_out(c, env, false, &res, error)) != GLAY_OK) {
      return r;
    }
    if (more) {
      /* An element has too few fragment boxes, or too many (gen_fragments.h). */
      glay_layout_result_unref(res);
      res = NULL;
      if (++sought > c->limits.max_restarts) {
        return glay__gen_fail(error, GLAY_ERR_LIMIT, "The number of fragment boxes was not found within the restart limit", "max_restarts");
      }
      c->rebuild = true;
      continue;
    }
    /* In pages a container's columns are those of all of them: they are counted page by page, and after the last the
       pages are laid out again where their number is not what the markers were made for (glay_context_pages_settled()). */
    if ((r = c->paging ? glay__gen_column_markers_paged(c, glay_layout_result_fragment(res), c->paging->in->number, !c->paging->next, error)
                       : glay__gen_column_markers_judge(c, glay_layout_result_fragment(res), marking >= 4, &more, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
    if (more) {
      glay_layout_result_unref(res);
      res = NULL;
      if (++marking > c->limits.max_restarts) {
        return glay__gen_fail(error, GLAY_ERR_LIMIT, "The number of columns with a scroll marker was not found within the restart limit",
            "max_restarts");
      }
      c->fragments.on = c->regions.own; /* the boxes are as many as they were */
      c->rebuild = true;
      continue;
    }
    if (c->boxes && glay__box_tree_anchor_users(c->boxes)) {
      bool moved = false;
      if ((r = glay__anchor_reconcile(c->a, &c->props, env->view, glay_layout_result_fragment(res), !placed_again, &moved, NULL,
               c->limits.max_restarts, error)) != GLAY_OK) {
        glay_layout_result_unref(res);
        return r;
      }
      if (moved && !placed_again) {
        placed_again = true;
        c->fragments.on = c->regions.own; /* the boxes are as many as they were */
        glay_layout_result_unref(res);
        res = NULL;
        continue;
      }
    }
    /* Scroll markers and buttons (CSS Overflow 5): their states are of where the layout put things, and a style that
       reads one is computed again with it. A browser answers from the last frame, so past four layouts the last
       stands, as one frame of a page whose states do not settle. */
    if (!c->paging) {
      bool restyle = false;
      if ((r = glay__scroll_states(c, res, env, &restyle, error)) != GLAY_OK) {
        glay_layout_result_unref(res);
        return r;
      }
      if (restyle && scrolled++ < 4) {
        glay_layout_result_unref(res);
        res = NULL;
        c->fragments.on = c->regions.own;
        c->rebuild = true;
        continue;
      }
    }
    if (!c->cq || (c->cq_boxes == 0 && c->cq_now.n == 0)) {
      break;
    }
    if ((r = c->paging ? cq_page(c, res, env, &again, &cycle, error) : cq_compare(c, res, env, &again, &cycle, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
    if (!again || cycle) {
      break;
    }
    if (pass >= c->limits.max_restarts) {
      glay_layout_result_unref(res);
      return glay__gen_fail(error, GLAY_ERR_LIMIT, "Container queries did not settle within the restart limit", "max_restarts");
    }
    glay_layout_result_unref(res);
    res = NULL;
    {
      bool restyled = false;
      if ((r = c->tree->containers(c->tree->user, &c->cq_source, GLAY_CONTAINERS_CHANGED, &restyled, error)) != GLAY_OK) {
        return r;
      }
    }
    c->cq_passes++;
    c->rebuild = true;
    marking = 0;
    placed_again = false;
    pass++;
  }
  /* While a page may be laid out again with other styles, what is refused may go with them: the strict form fails on the last page. */
  const bool later = c->paging && c->cq && (c->cq_boxes || c->cq_now.n) && (c->paging->next || c->cq_off);
  const CQSnap * flip = !cycle ? NULL : c->paging && !again ? &c->cq_found : &c->cq_prev;
  if (c->strict && !later && first_refusal(c)) {
    glay_layout_result_unref(res);
    r = fail_refused(error, first_refusal(c)->node, first_refusal(c)->feature);
    free_boxes(c);
    c->rebuild = true;
    return r;
  }
  if (c->strict && c->cq && (!later || cycle)) {
    if ((r = cq_refusals(c, flip, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
  }
  /* Each refusal once in this layout (report()), whichever sites found it. */
  if (c->reported_count) {
    memset(c->reported, 0, c->reported_cap * sizeof *c->reported);
    c->reported_count = 0;
  }
  for (size_t i = 0; !c->strict && i < c->refusal_count; i++) { /* (the strict form is at a page whose styles are not final) */
    if (c->refusals[i].feature != kMissingMeasure && (r = report(c, &c->refusals[i], error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      return r;
    }
  }
  if ((r = diagnose(c, res, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  if (!c->strict && (r = media_refusals(c, media, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  if (!c->strict && c->cq && (!later || cycle) && (r = cq_refusals(c, flip, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    return r;
  }
  /* What the layout refused once geometry was known (GLAY_LayoutRefusal): the strict form fails on the first, the
     reporting form reports each, after box generation's. A cached result carries its own. One that box generation, or
     another box of the node (an atomic inline and its line twin, glay__box_line_twin(), the parts of a split inline
     box), found too is reported once (report()). */
  {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
    for (size_t i = 0; i < o->refusal_count; i++) {
      GLAY_Refusal rf;
      if (o->refusals[i].feature == glay__diag_grid_clamped) {
        continue; /* diagnose() */
      }
      if (c->strict && later) {
        c->page_refused_node = c->page_refused ? c->page_refused_node : glay_box_node(o->refusals[i].box);
        c->page_refused = c->page_refused ? c->page_refused : o->refusals[i].feature;
        break;
      }
      if (c->strict) {
        GLAY_Result refused = fail_refused(error, glay_box_node(o->refusals[i].box), o->refusals[i].feature);
        glay_layout_result_unref(res);
        return refused;
      }
      rf.node = glay_box_node(o->refusals[i].box);
      rf.pseudo = glay_box_pseudo(o->refusals[i].box);
      rf.feature = o->refusals[i].feature;
      rf.step = o->refusals[i].step;
      if ((r = report(c, &rf, error)) != GLAY_OK) {
        glay_layout_result_unref(res);
        return r;
      }
    }
  }
  if (c->strict && c->paging && c->page_refused && !later) {
    glay_layout_result_unref(res);
    return fail_refused(error, c->page_refused_node, c->page_refused);
  }
  if ((r = remember_sizes(c, glay_layout_result_fragment(res), error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    c->remember_n = 0;
    return r;
  }
  if (c->boxes && glay__box_tree_anchor_users(c->boxes)) {
    bool moved = false;
    if ((r = glay__anchor_reconcile(c->a, &c->props, env->view, glay_layout_result_fragment(res), false, &moved, &c->scrolls,
             c->limits.max_restarts, error)) != GLAY_OK) {
      glay_layout_result_unref(res);
      c->remember_n = 0;
      c->scrolls.count = 0;
      return r;
    }
  }
  if (c->boxes && glay__box_tree_option_users(c->boxes) && (r = list_choices(c, error)) != GLAY_OK) {
    glay_layout_result_unref(res);
    c->remember_n = 0;
    c->scrolls.count = 0;
    c->choice_count = 0;
    return r;
  }
  *out = res;
  return GLAY_OK;
}

/* layout_context(), its error gathered here: what finds the failure's node writes it beside what the failure's own site
   wrote, which needs the node to start as none whatever the caller's struct holds. */
static GLAY_Result context_layout(GLAY_Context * c, const GLAY_ContainingBlock * block, const GLAY_Environment * env,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_Error found;
  glay__error_set(&found, GLAY_OK, NULL, NULL);
  if (c) {
    c->inl.root_steps = 0;
    glay__inline_kept_clear(&c->inl);
    memset(&c->inl.advances, 0, sizeof c->inl.advances); /* (the caller may have freed a face since) */
    glay__paint_kept_drop(&c->paint_kept);
    glay__lang_table_next(&c->langs);
  }
  GLAY_Result r = layout_context(c, block, env, out, &found);
  if (c) {
    glay__inline_kept_clear(&c->inl);
  }
  if (c && c->langs.failed) {
    if (r == GLAY_OK) {
      glay_layout_result_unref(*out);
      *out = NULL;
    }
    r = glay__gen_fail(&found, GLAY_ERR_OOM, "Out of memory keeping the languages of elements", NULL);
  }
  if (r != GLAY_OK && error) {
    *error = found;
  }
  return r;
}

GLAY_Result glay_context_layout(GLAY_Context * context, const GLAY_Environment * environment, GLAY_LayoutResult ** out,
    GLAY_Error * error) {
  return context_layout(context, NULL, environment, out, error);
}

GLAY_Result glay__context_page(GLAY_Context * c, GLAY_Paging * paging, const GLAY_Environment * env, GLAY_LayoutResult ** out,
    GLAY_Error * error) {
  GLAY_Result r;
  c->paging = paging;
  r = context_layout(c, NULL, env, out, error);
  c->paging = NULL;
  return r;
}

void glay__context_forget_measures(GLAY_Context * c) {
  glay__box_tree_drop_measures(c->boxes);
}

GLAY_Result glay_context_layout_embedded(GLAY_Context * context, const GLAY_ContainingBlock * block,
    const GLAY_Environment * environment, GLAY_LayoutResult ** out, GLAY_Error * error) {
  if (!block) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "An embedded layout needs a containing block", "block");
  }
  if (glay_unit_cmp(block->width, glay_unit_zero()) < 0 || glay_unit_cmp(block->height, glay_unit_zero()) < 0) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "The containing block's size is negative", "block");
  }
  return context_layout(context, block, environment, out, error);
}

static void paint_env(const GLAY_Context * context, GLAY_PaintEnv * env) {
  memset(env, 0, sizeof *env);
  env->props = &context->props;
  env->inl = &context->inl;
  env->viewport_mode = &context->viewport_mode;
  env->root_box = context->boxes ? glay_box_tree_root(context->boxes) : NULL;
  env->a = context->a;
  env->limits = &context->limits;
  /* (What is kept for the next page's list is no part of the context's state as a caller sees it, and a context is one thread's.) */
  env->kept = &((GLAY_Context *)context)->paint_kept;
}

GLAY_Result glay_context_paint_list(const GLAY_Context * context, const GLAY_LayoutResult * result, GLAY_PaintList ** out,
    GLAY_Error * error) {
  GLAY_PaintEnv env;
  if (out) {
    *out = NULL;
  }
  if (!context || !result || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A paint list needs a context, its layout result and somewhere to go",
        !context ? "context" : !result ? "result" : "out");
  }
  paint_env(context, &env);
  return glay__paint_list_make(&env, &result, NULL, 1, 0, out, error);
}

GLAY_Result glay_context_paint_list_page(const GLAY_Context * context, const GLAY_LayoutResult * const * pages, size_t count, size_t index,
    GLAY_PaintList ** out, GLAY_Error * error) {
  GLAY_PaintEnv env;
  if (out) {
    *out = NULL;
  }
  if (!context || !pages || index >= count || !out) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A page's paint list needs a context, all pages, which one it is and somewhere to go",
        !context ? "context" : !pages ? "pages" : !out ? "out" : "index");
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_Box * box = pages[i] ? glay_fragment_box(glay_layout_result_fragment(pages[i])) : NULL;
    if (!box || glay_box_pseudo(box) != GLAY_PSEUDO_PAGE) {
      return glay__gen_fail(error, GLAY_ERR_INVALID, "Each of the pages is the result of one", "pages");
    }
  }
  paint_env(context, &env);
  return glay__paint_list_make(&env, pages, NULL, count, index, out, error);
}

GLAY_Result glay_context_paint_list_recorded(const GLAY_Context * context, const GLAY_PageLedger * ledger,
    const GLAY_LayoutResult * const * pages, size_t index, GLAY_PaintList ** out, GLAY_Error * error) {
  GLAY_PaintEnv env;
  const size_t count = glay_page_ledger_count(ledger);
  if (out) {
    *out = NULL;
  }
  if (!context || !ledger || !pages || index >= count || !out || !pages[index]) {
    return glay__gen_fail(error, GLAY_ERR_INVALID, "A recorded page's paint list needs a context, a ledger, its pages, which one it is and somewhere to go",
        !context ? "context" : !ledger ? "ledger" : !pages ? "pages" : !out ? "out" : index >= count ? "index" : "pages");
  }
  paint_env(context, &env);
  return glay__paint_list_make(&env, pages, ledger, count, index, out, error);
}

void glay__context_view(const GLAY_Context * c, GLAY_ContextView * out) {
  memset(out, 0, sizeof *out);
  out->tree = c->tree;
  out->registry = c->registry;
  out->props = &c->props;
  out->boxes = c->boxes;
  out->regions = &c->regions;
  out->inline_mode = &c->inl.inline_mode;
  out->text_mode = &c->inl.text_mode;
  out->break_mode = &c->inl.break_mode;
  out->refusals = c->refusals;
  out->refusal_count = c->refusal_count;
  out->diagnostic = kMissingMeasure;
}

const GLAY_RememberedScroll * glay_context_remembered_scrolls(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->scrolls.count : 0;
  }
  return c && c->scrolls.count ? c->scrolls.items : NULL;
}

const GLAY_PositionChoice * glay_context_position_choices(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->choice_count : 0;
  }
  return c && c->choice_count ? c->choices : NULL;
}

const GLAY_Region * glay_context_regions(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->regions.fact_count : 0;
  }
  return c && c->regions.fact_count ? c->regions.facts : NULL;
}

const GLAY_RememberedSize * glay_context_remembered_sizes(const GLAY_Context * c, size_t * count) {
  if (count) {
    *count = c ? c->remember_n : 0;
  }
  return c && c->remember_n ? c->remember : NULL;
}
