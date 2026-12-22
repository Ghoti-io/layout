/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

/* The geometry of scroll and view progress timelines (Scroll-driven Animations 1; design.md §13): which scroll
   container and which subject a timeline measures is layout's answer, and the progress over them markup's.

   The answer is read from the layout and the scroll positions alone: markup asks while it computes a style, so no
   style is computed here. */

#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "cssom_internal.h"
#include <ghoti.io/layout/space.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* ---- the records ---- */

static const GMARK_CSS_Value * list_items(const GMARK_CSS_Value * v, size_t * count) {
  if (!v) {
    *count = 0;
    return NULL;
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_COMMA) {
    *count = v->child_count;
    return v->children;
  }
  *count = 1;
  return v;
}

/* Whether `v` is the name: the last place it has in the list, or SIZE_MAX. */
static size_t named_at(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const char * name, size_t length) {
  size_t count, at = SIZE_MAX;
  const GMARK_CSS_Value * v = list_items(gmark_css_computed_root(style, id), &count);
  for (size_t i = 0; i < count; i++) {
    const GMARK_CSS_Value * one = glay__value_single(&v[i]);
    if (one && one->kind != GMARK_CSS_VAL_KEYWORD && one->text.data && one->text.length == length &&
        !memcmp(one->text.data, name, length)) {
      at = i;
    }
  }
  return at;
}

static bool names_any(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  size_t count;
  const GMARK_CSS_Value * v = list_items(gmark_css_computed_root(style, id), &count);
  for (size_t i = 0; i < count; i++) {
    if (!glay__is_keyword(glay__value_single(&v[i]), "none")) {
      return true;
    }
  }
  return false;
}

static const GLAY_CSSOMRecord * record_of(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo) {
  if (!s->record_table_size) {
    return NULL;
  }
  for (size_t i = glay__cssom_slot(node, pseudo, s->record_table_size);; i = (i + 1) & (s->record_table_size - 1)) {
    uint32_t at = s->record_table[i];
    if (!at) {
      return NULL;
    }
    if (s->records[at - 1].node == node && s->records[at - 1].pseudo == pseudo) {
      return &s->records[at - 1];
    }
  }
}

/* A new record, its subtree itself alone, with its style kept if it says something of named timelines. */
static GLAY_Result record(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const void * node, int pseudo, uint32_t parent,
    uint32_t * out, GLAY_Error * error) {
  const GLAY_CSSOMEntry * e = glay__cssom_entry(s, node, pseudo);
  GMARK_CSS_Computed_Style * style = NULL;
  GLAY_CSSOMRecord * r;
  if (s->record_count >= GLAY_CSSOM_NONE - 1) {
    goto oom;
  }
  if (s->record_count == s->record_cap) {
    size_t cap = s->record_cap ? s->record_cap * 2 : 64;
    void * grown = cap > SIZE_MAX / sizeof *s->records
        ? NULL
        : o->a->realloc_fn(o->a->ctx, s->records, cap * sizeof *s->records);
    if (!grown) {
      goto oom;
    }
    s->records = (GLAY_CSSOMRecord *)grown;
    s->record_cap = cap;
  }
  if (e && e->style) {
    style = gmark_css_computed_retain(e->style);
    if (!style) {
      goto oom;
    }
  }
  else {
    uint64_t version = 0;
    GLAY_Result result = s->tree->style(s->tree->user, (GLAY_Node)node, (GLAY_Pseudo)pseudo, &style, &version, error);
    if (result != GLAY_OK) {
      return result;
    }
  }
  r = &s->records[s->record_count];
  memset(r, 0, sizeof *r);
  r->node = node;
  r->pseudo = pseudo;
  r->parent = parent;
  r->end = (uint32_t)s->record_count + 1;
  if (style) {
    r->contents = glay__is_keyword(glay__value_single(gmark_css_computed_root(style, s->props.display)), "contents");
    if (names_any(style, s->ids.scroll_name) || names_any(style, s->ids.view_name) || names_any(style, s->ids.scope)) {
      r->style = style;
    }
    else {
      gmark_css_computed_free(style);
    }
  }
  *out = (uint32_t)s->record_count++;
  return GLAY_OK;
oom:
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory keeping the flat tree for timelines", NULL);
  return GLAY_ERR_OOM;
}

typedef struct Walk {
  uint32_t record;
  const void * node;
  GLAY_Node cursor, skip;
  int stage; /* 0: children; 1 and 2: a details element's summary, then its content slot; 3: done */
  bool element;
} Walk;

static GLAY_Node element_from(const GLAY_StyledTree * t, GLAY_Node n, GLAY_Node skip) {
  while (n && (n == skip || t->kind(t->user, n) != GLAY_NODE_ELEMENT)) {
    n = t->next_sibling(t->user, n);
  }
  return n;
}

static bool html_is(const GLAY_StyledTree * t, GLAY_Node n, const char * name) {
  const char * had = t->size >= offsetof(GLAY_StyledTree, html_name) + sizeof t->html_name && t->html_name
      ? t->html_name(t->user, n)
      : NULL;
  return had && !strcmp(had, name);
}

/* A record of each pseudo-element of the node's that has a box, for those before its children (or after them). */
static GLAY_Result pseudo_records(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const void * node, uint32_t parent, bool after,
    GLAY_Error * error) {
  for (int p = GLAY_PSEUDO_BEFORE; p <= GLAY_PSEUDO_LAST; p++) {
    uint32_t index;
    GLAY_Result r;
    if ((p == GLAY_PSEUDO_AFTER) != after || p == GLAY_PSEUDO_DETAILS_CONTENT || !glay__cssom_entry(s, node, p)) {
      continue;
    }
    if ((r = record(o, s, node, p, parent, &index, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__cssom_records(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, GLAY_Error * error) {
  const GLAY_StyledTree * t = s->tree;
  const GLAY_Allocator * a = o->a;
  Walk * stack = NULL;
  size_t depth = 0, cap = 0;
  GLAY_Node pending = t->root(t->user);
  uint32_t parent = GLAY_CSSOM_NONE;
  GLAY_Result r = GLAY_OK;
  while (r == GLAY_OK && (pending || depth)) {
    Walk * top;
    if (pending) {
      /* Enter an element: its record, the pseudo-elements before its children, and the walk of those. */
      Walk w;
      memset(&w, 0, sizeof w);
      w.node = pending;
      w.element = true;
      if ((r = record(o, s, pending, GLAY_PSEUDO_NONE, parent, &w.record, error)) != GLAY_OK ||
          (r = pseudo_records(o, s, pending, w.record, false, error)) != GLAY_OK) {
        break;
      }
      if (glay__cssom_entry(s, pending, GLAY_PSEUDO_DETAILS_CONTENT) && html_is(t, pending, "details")) {
        GLAY_Node c = element_from(t, t->first_child(t->user, pending), NULL);
        while (c && !html_is(t, c, "summary")) {
          c = element_from(t, t->next_sibling(t->user, c), NULL);
        }
        w.skip = c;
        w.stage = 1;
      }
      else {
        w.cursor = element_from(t, t->first_child(t->user, pending), NULL);
      }
      pending = NULL;
      if (depth == cap) {
        size_t next = cap ? cap * 2 : 64;
        void * grown = next > SIZE_MAX / sizeof *stack ? NULL : a->realloc_fn(a->ctx, stack, next * sizeof *stack);
        if (!grown) {
          glay__error_set(error, r = GLAY_ERR_OOM, "Out of memory keeping the flat tree for timelines", NULL);
          break;
        }
        stack = (Walk *)grown;
        cap = next;
      }
      stack[depth++] = w;
      continue;
    }
    top = &stack[depth - 1];
    if (top->stage == 0 && top->cursor) {
      pending = top->cursor;
      parent = top->record;
      top->cursor = element_from(t, t->next_sibling(t->user, top->cursor), top->skip);
    }
    else if (top->stage == 1) {
      pending = top->skip;
      parent = top->record;
      top->stage = 2;
    }
    else if (top->stage == 2) {
      Walk slot;
      memset(&slot, 0, sizeof slot);
      slot.node = top->node;
      top->stage = 3;
      if ((r = record(o, s, top->node, GLAY_PSEUDO_DETAILS_CONTENT, top->record, &slot.record, error)) != GLAY_OK) {
        break;
      }
      slot.cursor = element_from(t, t->first_child(t->user, (GLAY_Node)top->node), top->skip);
      slot.skip = top->skip;
      if (depth == cap) {
        size_t next = cap * 2;
        void * grown = next > SIZE_MAX / sizeof *stack ? NULL : a->realloc_fn(a->ctx, stack, next * sizeof *stack);
        if (!grown) {
          glay__error_set(error, r = GLAY_ERR_OOM, "Out of memory keeping the flat tree for timelines", NULL);
          break;
        }
        stack = (Walk *)grown;
        cap = next;
      }
      stack[depth++] = slot;
    }
    else {
      if (top->element) {
        r = pseudo_records(o, s, top->node, top->record, true, error);
      }
      s->records[top->record].end = (uint32_t)s->record_count;
      depth--;
    }
  }
  a->free_fn(a->ctx, stack);
  if (r != GLAY_OK || !s->record_count) {
    return r;
  }
  for (s->record_table_size = 64; s->record_table_size < s->record_count * 2; s->record_table_size *= 2) {
  }
  s->record_table = (uint32_t *)a->calloc_fn(a->ctx, s->record_table_size, sizeof *s->record_table);
  if (!s->record_table) {
    s->record_table_size = 0;
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory keeping the flat tree for timelines", NULL);
    return GLAY_ERR_OOM;
  }
  for (size_t k = 0; k < s->record_count; k++) {
    size_t i = glay__cssom_slot(s->records[k].node, s->records[k].pseudo, s->record_table_size);
    while (s->record_table[i]) {
      i = (i + 1) & (s->record_table_size - 1);
    }
    s->record_table[i] = (uint32_t)k + 1;
  }
  return GLAY_OK;
}

/* ---- the lookup of a name (markup's, over the records) ---- */

static const void * host_parent(void * host, const void * element) {
  const GLAY_CSSOMSnapshot * s = (const GLAY_CSSOMSnapshot *)host;
  const GLAY_CSSOMRecord * r = (const GLAY_CSSOMRecord *)element;
  return r->parent == GLAY_CSSOM_NONE ? NULL : &s->records[r->parent];
}

static bool defines(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMRecord * r, const char * name, size_t length) {
  return r->style && (named_at(r->style, s->ids.scroll_name, name, length) != SIZE_MAX ||
      named_at(r->style, s->ids.view_name, name, length) != SIZE_MAX);
}

static bool host_defines(void * host, const void * element, const char * name, size_t length) {
  return defines((const GLAY_CSSOMSnapshot *)host, (const GLAY_CSSOMRecord *)element, name, length);
}

static bool host_scopes(void * host, const void * element, const char * name, size_t length) {
  const GLAY_CSSOMSnapshot * s = (const GLAY_CSSOMSnapshot *)host;
  const GLAY_CSSOMRecord * r = (const GLAY_CSSOMRecord *)element;
  return r->style && (glay__is_keyword(glay__value_single(gmark_css_computed_root(r->style, s->ids.scope)), "all") ||
      named_at(r->style, s->ids.scope, name, length) != SIZE_MAX);
}

static const void * host_last_below(void * host, const void * element, const char * name, size_t length) {
  const GLAY_CSSOMSnapshot * s = (const GLAY_CSSOMSnapshot *)host;
  const GLAY_CSSOMRecord * r = (const GLAY_CSSOMRecord *)element;
  const void * last = NULL;
  for (size_t i = (size_t)(r - s->records) + 1; i < r->end;) {
    const GLAY_CSSOMRecord * below = &s->records[i];
    /* A name a descendant scopes is in scope for that descendant's subtree only (`timeline-scope`). */
    if (host_scopes(host, below, name, length)) {
      i = below->end;
      continue;
    }
    if (defines(s, below, name, length)) {
      last = below;
    }
    i++;
  }
  return last;
}

/* ---- the geometry ---- */

/* The nearest scroll container above an element: its entry's, or for one with no box as its parent's content has it
   (`display: contents`). False where it has no box for another reason (it is not rendered). */
static bool scroller_above(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo, uint32_t * out) {
  const GLAY_CSSOMEntry * e = glay__cssom_entry(s, node, pseudo);
  const GLAY_CSSOMRecord * r;
  if (e) {
    *out = e->scroller;
    return true;
  }
  r = record_of(s, node, pseudo);
  if (!r || !r->contents) {
    return false;
  }
  while (r->parent != GLAY_CSSOM_NONE) {
    r = &s->records[r->parent];
    e = glay__cssom_entry(s, r->node, r->pseudo);
    if (e) {
      *out = e->own_scroller != GLAY_CSSOM_NONE ? e->own_scroller : e->scroller;
      return true;
    }
    if (!r->contents) {
      return false;
    }
  }
  *out = s->viewport;
  return true;
}

/* One scroll container along an axis: its geometry, and what the subject's place is measured with. */
typedef struct Along {
  const GLAY_CSSOMScroller * sc;
  const GLAY_CSSOMEntry * container; /* NULL for a viewport whose root has no box */
  GLAY_LogicalRect area;
  GLAY_LogicalSize port;
  bool inline_axis;
  double zoom;   /* in units per unscaled px */
  double offset; /* the scroll offset from the start of the scrolling area, in units */
} Along;

static bool along(const GLAY_CSSOMSnapshot * s, uint32_t scroller, int axis, Along * out, GMARK_Anim_Scroll_Geometry * g) {
  const GLAY_FragmentScroll * scroll;
  const GMARK_CSS_Flow * flow;
  GLAY_ScrollState state;
  double range, reach;
  if (scroller == GLAY_CSSOM_NONE) {
    return false;
  }
  memset(out, 0, sizeof *out);
  out->sc = &s->scrollers[scroller];
  out->container = out->sc->node ? glay__cssom_entry(s, out->sc->node, out->sc->pseudo) : NULL;
  scroll = glay_fragment_scroll(out->sc->fragment);
  if (!scroll || !glay_fragment_scrolling_area(out->sc->fragment, &out->area)) {
    return false;
  }
  flow = glay_fragment_flow(out->sc->fragment);
  out->port = scroll->scrollport.size;
  out->inline_axis = axis == GMARK_CSS_ANIM_AXIS_INLINE ||
      (axis == GMARK_CSS_ANIM_AXIS_X && glay_flow_inline_is_horizontal(flow)) ||
      (axis == GMARK_CSS_ANIM_AXIS_Y && !glay_flow_inline_is_horizontal(flow));
  out->zoom = GLAY_UNIT_PER_PX *
      (out->container && out->container->style ? glay__cssom_zoom(out->container->style) : glay_layout_result_device_pixel_ratio(s->result));
  /* The scroll position now (GLAY_ViewSource::state), from the initial one the fragments are at. */
  memset(&state, 0, sizeof state);
  state.size = sizeof state;
  if (out->sc->node && s->view && s->view->size >= offsetof(GLAY_ViewSource, state) + sizeof s->view->state &&
      s->view->state &&
      !s->view->state(s->view->user, out->sc->node,
          out->sc->pseudo == GLAY_PSEUDO_DETAILS_CONTENT ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE, &state)) {
    memset(&state, 0, sizeof state);
  }
  reach = glay_unit_to_raw(out->inline_axis ? scroll->inline_start_reach : scroll->block_start_reach);
  range = out->inline_axis
      ? (double)glay_unit_to_raw(out->area.size.inline_size) - glay_unit_to_raw(out->port.inline_size)
      : (double)glay_unit_to_raw(out->area.size.block_size) - glay_unit_to_raw(out->port.block_size);
  out->offset = reach + glay_unit_to_raw(out->inline_axis ? state.inline_offset : state.block_offset);
  out->offset = out->offset > range ? range : out->offset;
  out->offset = out->offset > 0 ? out->offset : 0;
  g->scrollable = true;
  g->scroll_offset = out->offset / out->zoom;
  g->scrollable_size = glay_unit_to_raw(out->inline_axis ? out->area.size.inline_size : out->area.size.block_size) / out->zoom;
  g->container_size = glay_unit_to_raw(out->inline_axis ? out->port.inline_size : out->port.block_size) / out->zoom;
  return true;
}

/* The side of the axis the scroll offset grows from. */
static GMARK_CSS_Side start_side(const Along * a) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(a->sc->fragment);
  return a->inline_axis ? gmark_css_flow_inline_side(flow, false) : gmark_css_flow_block_side(flow, false);
}

/* The subject's border box along the axis, from the start of the scrolling area. */
static GMARK_CSS_Status subject_along(const Along * a, const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * subject,
    uint32_t scroller, GMARK_Anim_View_Geometry * g) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(a->sc->fragment);
  GLAY_LogicalSize size = glay_fragment_size(a->sc->fragment);
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  GLAY_PhysicalRect p;
  GMARK_CSS_Side side = start_side(a);
  double x0, y0, x1, y1, start, length;
  bool clamped = false;
  if (glay_logical_to_physical(flow, horizontal ? size.inline_size : size.block_size,
          horizontal ? size.block_size : size.inline_size, &a->area, &p, &clamped) != GLAY_OK) {
    return GMARK_CSS_E_INTERNAL;
  }
  x0 = a->sc->x + glay_unit_to_raw(p.x);
  y0 = a->sc->y + glay_unit_to_raw(p.y);
  x1 = x0 + glay_unit_to_raw(p.width);
  y1 = y0 + glay_unit_to_raw(p.height);
  switch (side) {
  case GMARK_CSS_SIDE_LEFT: start = subject->rect.x0 - x0; break;
  case GMARK_CSS_SIDE_RIGHT: start = x1 - subject->rect.x1; break;
  case GMARK_CSS_SIDE_TOP: start = subject->rect.y0 - y0; break;
  default: start = y1 - subject->rect.y1; break;
  }
  length = side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_RIGHT ? subject->rect.x1 - subject->rect.x0
                                                                       : subject->rect.y1 - subject->rect.y0;
  /* A box fixed to the viewport stays where it is in it, and so moves along what the viewport scrolls over. */
  if (subject->fixed && scroller == s->viewport) {
    start += a->offset;
  }
  g->has_subject = true;
  g->subject_start = start / a->zoom;
  g->subject_size = length / a->zoom;
  return GMARK_CSS_OK;
}

/* One inset of the view progress visibility range: `auto` is the container's scroll-padding on that side (CSS Scroll
   Snap 1), its `auto` 0 and its percentages of the scrollport. */
static GMARK_CSS_Status scroll_padding(const Along * a, const GLAY_CSSOMSnapshot * s, GMARK_CSS_Side side, double * out) {
  const GMARK_CSS_Value * v;
  bool horizontal = side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_RIGHT;
  bool inline_side = horizontal == glay_flow_inline_is_horizontal(glay_fragment_flow(a->sc->fragment));
  *out = 0;
  if (!a->container || !a->container->style) {
    return GMARK_CSS_OK;
  }
  v = glay__value_single(gmark_css_computed_root(a->container->style, s->ids.scroll_padding[side]));
  if (!v || glay__is_keyword(v, "auto")) {
    return GMARK_CSS_OK;
  }
  return glay__cssom_length(v, glay_unit_to_raw(inline_side ? a->port.inline_size : a->port.block_size) / a->zoom, out);
}

/* The view-timeline-inset of a timeline's place in the list: `[ auto | <length-percentage> ]{1,2}`. */
static GMARK_CSS_Status named_insets(const Along * a, const GLAY_CSSOMSnapshot * s, const GMARK_CSS_Computed_Style * style,
    size_t at, GMARK_Anim_View_Geometry * g) {
  size_t count;
  const GMARK_CSS_Value * v = list_items(gmark_css_computed_root(style, s->ids.view_inset), &count);
  GMARK_CSS_Side side = start_side(a);
  if (!count) {
    return GMARK_CSS_E_INTERNAL;
  }
  v = &v[at % count];
  for (int end = 0; end < 2; end++) {
    const GMARK_CSS_Value * one = v->kind == GMARK_CSS_VAL_LIST && v->child_count
        ? &v->children[(size_t)end < v->child_count ? (size_t)end : 0]
        : v;
    double * out = end ? &g->inset_end : &g->inset_start;
    GMARK_CSS_Side physical = end ? (GMARK_CSS_Side)((int)side ^ 2) : side;
    double basis = g->scroller.container_size;
    GMARK_CSS_Status st = glay__is_keyword(one, "auto") ? scroll_padding(a, s, physical, out)
                                                        : glay__cssom_length(one, basis, out);
    if (st != GMARK_CSS_OK) {
      return st;
    }
  }
  return GMARK_CSS_OK;
}

/* The timeline of `kind` over `subject` in `scroller`. */
/* The stretches of scroll offsets over which sticking holds the subject, as markup takes them: one box for each ramp of
   the subject's shift, each in the offsets that the ones before it leave (a box inside another sticks by what the outer
   one did not take up, gmark_anim_view_geometry_set_sticky()). The end side's go from the highest down, each moving what
   is below it up by its length; the start side's from the lowest up, each moving what is above it down. */
/* A count of units as a `double`, saturated. Converted from 32 bits: from 64 it goes through the x87 unit on 32-bit
   x86. */
static double units(int64_t v) {
  return (double)(int32_t)(v > INT32_MAX ? INT32_MAX : v < -INT32_MAX ? -INT32_MAX : v);
}

typedef struct Stuck {
  const GLAY_Allocator * allocator;
  GMARK_Anim_Sticky_Box * boxes;
  size_t count;
} Stuck;

static GMARK_CSS_Status stuck_measure(const Along * a, const GLAY_CSSOMEntry * subject, GMARK_Anim_View_Geometry * g,
    Stuck * stuck) {
  GMARK_CSS_Side end = (GMARK_CSS_Side)((int)start_side(a) ^ 2);
  GLAY_StickyRamp * ramps = NULL;
  size_t count = 0, ends = 0;
  int64_t base, moved = 0;
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(a->sc->fragment);
  int64_t reach = glay_unit_to_raw(a->inline_axis ? sc->inline_start_reach : sc->block_start_reach);
  GLAY_Result r = glay__fragment_sticky_ramps(a->sc->fragment, subject->fragment, end, &base, &ramps, &count, NULL);
  if (r != GLAY_OK) {
    return r == GLAY_ERR_OOM ? GMARK_CSS_E_OOM : GMARK_CSS_E_INTERNAL;
  }
  g->subject_start += units(base) / a->zoom;
  if (!count) {
    stuck->allocator->free_fn(stuck->allocator->ctx, ramps);
    return GMARK_CSS_OK;
  }
  stuck->boxes = (GMARK_Anim_Sticky_Box *)stuck->allocator->calloc_fn(stuck->allocator->ctx, count, sizeof *stuck->boxes);
  if (!stuck->boxes) {
    stuck->allocator->free_fn(stuck->allocator->ctx, ramps);
    return GMARK_CSS_E_OOM;
  }
  while (ends < count && ramps[ends].holds_end) {
    ends++;
  }
  for (size_t i = ends; i-- > 0; stuck->count++) {
    GMARK_Anim_Sticky_Box * b = &stuck->boxes[stuck->count];
    b->end_from = units(ramps[i].from + reach + moved) / a->zoom;
    b->end_to = units(ramps[i].to + reach + moved) / a->zoom;
    moved += ramps[i].to - ramps[i].from;
  }
  moved = 0;
  for (size_t i = ends; i < count; i++, stuck->count++) {
    GMARK_Anim_Sticky_Box * b = &stuck->boxes[stuck->count];
    b->start_from = units(ramps[i].from + reach - moved) / a->zoom;
    b->start_to = units(ramps[i].to + reach - moved) / a->zoom;
    moved += ramps[i].to - ramps[i].from;
  }
  stuck->allocator->free_fn(stuck->allocator->ctx, ramps);
  return GMARK_CSS_OK;
}

/* Gives markup the stretches, once the subject, the scroller and the insets are set, and frees them. */
static GMARK_CSS_Status stuck_set(GMARK_CSS_Status st, Stuck * stuck, GMARK_Anim_View_Geometry * g) {
  if (st == GMARK_CSS_OK && stuck->count && !gmark_anim_view_geometry_set_sticky(g, stuck->boxes, stuck->count)) {
    st = GMARK_CSS_E_INTERNAL;
  }
  if (stuck->boxes) {
    stuck->allocator->free_fn(stuck->allocator->ctx, stuck->boxes);
  }
  return st;
}

static GMARK_CSS_Status view_timeline(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * subject, int axis, Along * a,
    GMARK_Anim_Timeline * timeline, Stuck * stuck, bool * measured) {
  GMARK_Anim_View_Geometry * g = &timeline->geometry;
  *measured = false;
  if (!subject || !subject->fragment || !along(s, subject->scroller, axis, a, &g->scroller)) {
    return GMARK_CSS_OK;
  }
  *measured = true;
  {
    GMARK_CSS_Status st = subject_along(a, s, subject, subject->scroller, g);
    return st != GMARK_CSS_OK ? st : stuck_measure(a, subject, g, stuck);
  }
}

static GMARK_CSS_Status named_timeline(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo,
    const GMARK_CSS_Anim_Effect * effect, GMARK_Anim_Timeline * timeline, Stuck * stuck, bool * known) {
  const GLAY_CSSOMRecord * from = record_of(s, node, pseudo);
  const GLAY_CSSOMRecord * definer;
  const GLAY_CSSOMEntry * e;
  GMARK_Anim_Scope_Host host;
  GMARK_CSS_Property_Id axis_id;
  const GMARK_CSS_Value * axes;
  const char * name = effect->timeline_name.data;
  size_t length = effect->timeline_name.length, at, count;
  bool view = false, measured;
  Along a;
  int axis = GMARK_CSS_ANIM_AXIS_BLOCK;
  if (!from || !name) {
    return GMARK_CSS_OK;
  }
  host.host = (void *)glay__mutable(s);
  host.parent = host_parent;
  host.defines = host_defines;
  host.scopes = host_scopes;
  host.last_defined_below = host_last_below;
  definer = (const GLAY_CSSOMRecord *)gmark_anim_timeline_lookup(&host, from, name, length);
  if (!definer) {
    return GMARK_CSS_OK;
  }
  /* A scroll timeline wins over a view timeline of the same name, and a later name over an earlier. */
  at = named_at(definer->style, s->ids.scroll_name, name, length);
  axis_id = s->ids.scroll_axis;
  if (at == SIZE_MAX) {
    view = true;
    at = named_at(definer->style, s->ids.view_name, name, length);
    axis_id = s->ids.view_axis;
  }
  axes = list_items(gmark_css_computed_root(definer->style, axis_id), &count);
  if (count) {
    const GMARK_CSS_Value * v = glay__value_single(&axes[at % count]);
    axis = glay__is_keyword(v, "inline") ? GMARK_CSS_ANIM_AXIS_INLINE
        : glay__is_keyword(v, "x")       ? GMARK_CSS_ANIM_AXIS_X
        : glay__is_keyword(v, "y")       ? GMARK_CSS_ANIM_AXIS_Y
                                         : GMARK_CSS_ANIM_AXIS_BLOCK;
  }
  *known = true;
  timeline->kind = view ? GMARK_ANIM_TIMELINE_VIEW : GMARK_ANIM_TIMELINE_SCROLL;
  timeline->axis = (GMARK_Anim_Axis)axis;
  e = glay__cssom_entry(s, definer->node, definer->pseudo);
  if (!view) {
    if (e) {
      along(s, e->own_scroller, axis, &a, &timeline->geometry.scroller);
    }
    return GMARK_CSS_OK;
  }
  {
    GMARK_CSS_Status st = view_timeline(s, e, axis, &a, timeline, stuck, &measured);
    if (st == GMARK_CSS_OK && measured) {
      st = named_insets(&a, s, definer->style, at, &timeline->geometry);
    }
    return stuck_set(st, stuck, &timeline->geometry);
  }
}

GMARK_CSS_Status glay__cssom_animation_progress(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo_list,
    const GMARK_CSS_Anim_Effect * effect, GMARK_Anim_Timeline * timeline, bool * known) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  const GLAY_CSSOMSnapshot * s = o->snapshot;
  const GLAY_CSSOMEntry * e;
  GMARK_CSS_Status st;
  Along a;
  Stuck stuck = {NULL, NULL, 0};
  uint32_t scroller = GLAY_CSSOM_NONE;
  int pseudo;
  stuck.allocator = o->a;
  *known = false;
  memset(timeline, 0, sizeof *timeline);
  if (!s) {
    return GMARK_CSS_OK; /* nothing has been measured: the timeline is inactive */
  }
  if ((st = glay__cssom_pseudo(o, pseudo_list, &pseudo)) != GMARK_CSS_OK || pseudo < 0) {
    return st;
  }
  if (effect->timeline_kind == GMARK_CSS_ANIM_TIMELINE_NAMED) {
    st = named_timeline(s, element, pseudo, effect, timeline, &stuck, known);
  }
  else if (effect->timeline_kind == GMARK_CSS_ANIM_TIMELINE_SCROLL ||
      effect->timeline_kind == GMARK_CSS_ANIM_TIMELINE_VIEW) {
    bool view = effect->timeline_kind == GMARK_CSS_ANIM_TIMELINE_VIEW;
    e = glay__cssom_entry(s, element, pseudo);
    if (!scroller_above(s, element, pseudo, &scroller)) {
      return glay__cssom_absent_unbuilt(s, element, pseudo) ? GMARK_CSS_E_UNSUPPORTED : GMARK_CSS_OK;
    }
    *known = true;
    timeline->kind = view ? GMARK_ANIM_TIMELINE_VIEW : GMARK_ANIM_TIMELINE_SCROLL;
    timeline->axis = (GMARK_Anim_Axis)effect->axis;
    if (!view) {
      if (effect->scroller == GMARK_CSS_ANIM_SCROLLER_ROOT) {
        scroller = s->viewport;
      }
      else if (effect->scroller == GMARK_CSS_ANIM_SCROLLER_SELF) {
        scroller = e ? e->own_scroller : GLAY_CSSOM_NONE;
      }
      along(s, scroller, (int)effect->axis, &a, &timeline->geometry.scroller);
    }
    else {
      bool measured;
      st = view_timeline(s, e, (int)effect->axis, &a, timeline, &stuck, &measured);
      if (st == GMARK_CSS_OK && measured) {
        GMARK_CSS_Side side = start_side(&a);
        for (int end = 0; end < 2 && st == GMARK_CSS_OK; end++) {
          const GMARK_CSS_Anim_Inset * inset = end ? &effect->inset_end : &effect->inset_start;
          double * out = end ? &timeline->geometry.inset_end : &timeline->geometry.inset_start;
          if (inset->is_auto) {
            st = scroll_padding(&a, s, end ? (GMARK_CSS_Side)((int)side ^ 2) : side, out);
          }
          else {
            /* The `<length-percentage>` as markup split it: its percentage is markup's to resolve. */
            GMARK_CSS_Value percent;
            memset(&percent, 0, sizeof percent);
            percent.kind = GMARK_CSS_VAL_PERCENTAGE;
            percent.number = inset->percent;
            st = glay__cssom_length(&percent, timeline->geometry.scroller.container_size, out);
            *out = glay__cssom_ranged(*out + inset->px);
          }
        }
      }
      st = stuck_set(st, &stuck, &timeline->geometry);
    }
  }
  if (st != GMARK_CSS_OK) {
    *known = false;
  }
  return st;
}
