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
 * What the scroll markers and scroll buttons of a laid out document are (CSS Overflow 5, "Calculating the Active Scroll
 * Marker" and "Scroll Buttons"; design.md §12), for the styled tree to give to what styles it.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/run.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "../style/cssom_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "scroll_state.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NONE SIZE_MAX

/* A box of an element or a pseudo-element, where its first fragment is: device px from the top left of the top
   fragment, at no scroll offset. */
typedef struct {
  const GLAY_Fragment * f;
  const GLAY_Box * box;
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  double x, y, w, h;
  double drawn[4]; /* the same rectangle with the transforms applied that are between it and its scroll container */
  size_t scroller; /* the item of the scroll container it is scrolled by; NONE */
  uint32_t column; /* of a column, and of a ::column::scroll-marker: which */
  bool is_column;
} Item;

typedef struct {
  const GLAY_Fragment * f;
  double x, y;
  size_t scroller;
  /* What the transforms of the boxes round it, up to its scroll container, do to a point where layout put it, and the
     perspective its parent element gives it: as anchor.c composes them. */
  double m[16];
  const GLAY_FragmentTransform * perspective;
  double perspective_x, perspective_y;
  bool moved; /* `m` or `perspective` is not the identity */
} Step;

/* A marker of a group and what it scrolls to. */
typedef struct {
  const void * group; /* the group's box, or the scroll-target-group element */
  size_t order;       /* in its group, the flat tree's */
  GLAY_ScrollControl control;
  size_t target;      /* the item it scrolls to, or NONE */
} Marker;

typedef struct {
  GLAY_Context * c;
  const GLAY_Allocator * a;
  const GLAY_Environment * env;
  Item * items;
  size_t n, cap;
  Step * steps;
  size_t steps_n, steps_cap;
  Marker * markers;
  size_t markers_n, markers_cap;
  const struct Key * keys; /* the items that have a node, by node, column and pseudo */
  size_t keys_n;
  GLAY_ScrollControl * out;
  size_t out_n, out_cap;
} Walk;

static GLAY_Result oom(GLAY_Error * error) {
  return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory finding the states of scroll markers and buttons", NULL);
}

/* Make room for item `count` of the array `*items` points at: `items` is the address of the pointer. */
static bool room(const GLAY_Allocator * a, void * items, size_t * cap, size_t count, size_t size) {
  size_t want = *cap ? *cap : 16;
  void * had, * grown;
  if (count < *cap) {
    return true;
  }
  while (want <= count) {
    if (want > SIZE_MAX / 2 / size) {
      return false;
    }
    want *= 2;
  }
  memcpy(&had, items, sizeof had);
  if (!(grown = a->realloc_fn(a->ctx, had, want * size))) {
    return false;
  }
  memcpy(items, &grown, sizeof grown);
  *cap = want;
  return true;
}

#define ROOM(w, list, count, cap) room((w)->a, &(w)->list, &(w)->cap, (w)->count, sizeof *(w)->list)

/* The physical rectangle of the logical rectangle `in` of fragment `f`, whose size is (width, height). */
static bool physical(const GLAY_Fragment * f, double width, double height, const GLAY_LogicalRect * in, GLAY_PhysicalRect * out) {
  GLAY_Unit uw, uh;
  bool clamped = false;
  (void)glay_unit_from_px(width, &uw, &clamped);
  (void)glay_unit_from_px(height, &uh, &clamped);
  return glay_logical_to_physical(glay_fragment_flow(f), uw, uh, in, out, &clamped) == GLAY_OK;
}

static bool scrolls(const GLAY_Fragment * f) {
  const GLAY_FragmentScroll * s = glay_fragment_scroll(f);
  return s && s->scroll_container;
}

static bool marker_pseudo(GLAY_Pseudo p) {
  return p == GLAY_PSEUDO_SCROLL_MARKER || p == GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER ||
      p == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || p == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER;
}

static bool column_marker(GLAY_Pseudo p) {
  return p == GLAY_PSEUDO_COLUMN_SCROLL_MARKER || p == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER;
}

/* The element or pseudo-element a marker pseudo-element is of. */
static GLAY_Pseudo marker_owner(GLAY_Pseudo p) {
  return p == GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER || p == GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER
      ? GLAY_PSEUDO_DETAILS_CONTENT : GLAY_PSEUDO_NONE;
}

/* The bounding rectangle of the rectangle (x, y, w, h) through `m`, flattened. */
static void drawn_bounds(const double m[16], double x, double y, double w, double h, double out[4]) {
  double low[2] = {0, 0}, high[2] = {0, 0};
  for (int i = 0; i < 4; i++) {
    const double px = x + (i & 1 ? w : 0), py = y + (i & 2 ? h : 0);
    double q = m[3] * px + m[7] * py + m[15];
    q = q > 1e-6 || q < -1e-6 ? q : 1e-6;
    const double at[2] = {(m[0] * px + m[4] * py + m[12]) / q, (m[1] * px + m[5] * py + m[13]) / q};
    for (int k = 0; k < 2; k++) {
      low[k] = !i || at[k] < low[k] ? at[k] : low[k];
      high[k] = !i || at[k] > high[k] ? at[k] : high[k];
    }
  }
  out[0] = low[0];
  out[1] = low[1];
  out[2] = high[0] - low[0];
  out[3] = high[1] - low[1];
}

/* Apply the transform of `f`, whose border box starts at (x, y), to what `s` says of the boxes round it. */
static void transformed(Step * s, const GLAY_Fragment * f, double x, double y) {
  const GLAY_FragmentTransform * t = glay_fragment_transform(f);
  double next[16], placed[16];
  if (!t) {
    return;
  }
  if (s->perspective) {
    glay__matrix_about(placed, s->perspective->m, s->perspective_x, s->perspective_y);
    glay__matrix_multiply(next, s->m, placed);
    memcpy(s->m, next, sizeof next);
  }
  glay__matrix_about(placed, t->m, x, y);
  glay__matrix_multiply(next, s->m, placed);
  memcpy(s->m, next, sizeof next);
  s->moved = true;
}

static void untransformed(Step * s) {
  memset(s->m, 0, sizeof s->m);
  s->m[0] = s->m[5] = s->m[10] = s->m[15] = 1;
  s->perspective = NULL;
  s->moved = false;
}

static GLAY_Result collect(Walk * w, const GLAY_Fragment * top, GLAY_Error * error) {
  if (!ROOM(w, steps, steps_n, steps_cap)) {
    return oom(error);
  }
  memset(&w->steps[0], 0, sizeof w->steps[0]);
  untransformed(&w->steps[0]);
  w->steps[0].f = top;
  w->steps[0].scroller = NONE;
  w->steps_n = 1;
  while (w->steps_n) {
    Step s = w->steps[--w->steps_n];
    const GLAY_Box * b = glay_fragment_box(s.f);
    const GLAY_LogicalSize size = glay_fragment_size_in(s.f, glay_fragment_flow(s.f));
    const bool vertical = !glay_flow_inline_is_horizontal(glay_fragment_flow(s.f));
    const double width = glay_unit_to_px(vertical ? size.block_size : size.inline_size);
    const double height = glay_unit_to_px(vertical ? size.inline_size : size.block_size);
    const GLAY_Box * around = b ? glay_box_parent(b) : NULL;
    const bool column = around && glay__multicol_flow(around) == b;
    const bool root = s.f == top && b && glay_box_first_child(b);
    size_t within = s.scroller;
    transformed(&s, s.f, s.x, s.y);
    double drawn[4] = {s.x, s.y, width, height};
    if (s.moved) {
      drawn_bounds(s.m, s.x, s.y, width, height, drawn);
    }
    if (b && (column || root || !glay_box_anonymous(b))) {
      Item * it;
      if (!ROOM(w, items, n, cap)) {
        return oom(error);
      }
      it = &w->items[w->n];
      *it = (Item){s.f, b, NULL, GLAY_PSEUDO_NONE, s.x, s.y, width, height, {drawn[0], drawn[1], drawn[2], drawn[3]},
          s.scroller, 0, column};
      s.perspective = NULL; /* an anonymous box or a line between keeps its parent element's */
      if (root) {
        it->node = glay_box_node(glay__box_root_element(b));
      }
      else if (column) {
        it->node = glay_box_node(around);
        it->pseudo = glay_box_pseudo(around);
      }
      else {
        it->node = glay_box_node(b);
        it->pseudo = glay_box_pseudo(b);
      }
      if (scrolls(s.f) && !column) {
        /* What is in it is placed in it: its own transform, and those round it, carry the scroll port along. */
        within = w->n;
        untransformed(&s);
      }
      w->n++;
    }
    if (glay_fragment_perspective(s.f)) {
      s.perspective = glay_fragment_perspective(s.f);
      s.perspective_x = s.x;
      s.perspective_y = s.y;
    }
    for (size_t i = glay_fragment_child_count(s.f); i-- > 0;) {
      const GLAY_Fragment * k = glay_fragment_child(s.f, i);
      GLAY_LogicalRect in;
      GLAY_PhysicalRect p;
      if (glay_fragment_child_suppressed(s.f, i)) {
        continue;
      }
      in.offset = glay_fragment_child_offset(s.f, i);
      in.size = glay_fragment_size_in(k, glay_fragment_flow(s.f));
      if (!physical(s.f, width, height, &in, &p)) {
        return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A writing mode is outside markup's enumerations", NULL);
      }
      if (!ROOM(w, steps, steps_n, steps_cap)) {
        return oom(error);
      }
      Step * to = &w->steps[w->steps_n++];
      *to = s;
      to->f = k;
      to->x = s.x + glay_unit_to_px(p.x);
      to->y = s.y + glay_unit_to_px(p.y);
      to->scroller = within;
    }
  }
  return GLAY_OK;
}

typedef struct Key {
  GLAY_Node node;
  int pseudo;
  bool column;
  uint32_t at;
  size_t item;
} Key;

static int by_key(const void * a, const void * b) {
  const Key * x = a, * y = b;
  if (x->node != y->node) {
    return (uintptr_t)x->node < (uintptr_t)y->node ? -1 : 1;
  }
  if (x->column != y->column) {
    return x->column ? 1 : -1;
  }
  if (x->pseudo != y->pseudo) {
    return x->pseudo < y->pseudo ? -1 : 1;
  }
  return x->item < y->item ? -1 : x->item > y->item;
}

/* Number the columns of each container, and sort what has a node so that it can be found. */
static GLAY_Result keys(Walk * w, Key ** out, size_t * count, GLAY_Error * error) {
  Key * k = w->a->malloc_fn(w->a->ctx, (w->n ? w->n : 1) * sizeof *k);
  size_t n = 0;
  uint32_t column = 0;
  if (!k) {
    return oom(error);
  }
  for (size_t i = 0; i < w->n; i++) {
    const Item * it = &w->items[i];
    if (it->node) {
      k[n++] = (Key){it->node, (int)it->pseudo, it->is_column, 0, i};
    }
  }
  qsort(k, n, sizeof *k, by_key);
  for (size_t i = 0; i < n; i++) {
    column = i && k[i].column && k[i - 1].column && k[i].node == k[i - 1].node && k[i].pseudo == k[i - 1].pseudo ? column + 1 : 0;
    if (k[i].column) {
      k[i].at = column;
      w->items[k[i].item].column = column;
    }
  }
  *out = k;
  *count = n;
  return GLAY_OK;
}

/* The item of the first fragment of (node, pseudo), or of column `at` of it. */
static size_t find(const Key * k, size_t n, GLAY_Node node, GLAY_Pseudo pseudo, bool column, uint32_t at) {
  size_t lo = 0, hi = n;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    const Key * m = &k[mid];
    const bool before = m->node != node ? (uintptr_t)m->node < (uintptr_t)node
        : m->column != column           ? !m->column
        : m->pseudo != (int)pseudo      ? m->pseudo < (int)pseudo
                                        : column && m->at < at;
    if (before) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return lo < n && k[lo].node == node && k[lo].column == column && k[lo].pseudo == (int)pseudo && (!column || k[lo].at == at)
      ? k[lo].item : NONE;
}

static bool add_marker(Walk * w, const void * group, GLAY_Node node, GLAY_Pseudo pseudo, uint32_t column, size_t target) {
  if (!ROOM(w, markers, markers_n, markers_cap)) {
    return false;
  }
  w->markers[w->markers_n] = (Marker){group, w->markers_n, {node, pseudo, column, 0}, target};
  w->markers_n++;
  return true;
}

/* Whether `element` has `scroll-target-group: auto`. */
static bool target_group(const Walk * w, const Item * it) {
  const GMARK_CSS_Computed_Style * style = it->pseudo == GLAY_PSEUDO_NONE && !it->is_column
      ? (const GMARK_CSS_Computed_Style *)glay_box_style(it->box) : NULL;
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, w->c->props.scroll_target_group) : NULL;
  return v && glay__is_keyword(v, "auto");
}

typedef struct {
  GLAY_Node node;
  size_t item;
} Group;

static int by_group_node(const void * a, const void * b) {
  const Group * x = a, * y = b;
  return (uintptr_t)x->node < (uintptr_t)y->node ? -1 : (uintptr_t)x->node > (uintptr_t)y->node;
}

/* The markers of the elements with `scroll-target-group: auto`: the elements with a scroll target under each, but for
   those under another such element. */
static GLAY_Result target_groups(Walk * w, const Key * k, size_t nk, GLAY_Error * error) {
  const GLAY_StyledTree * t = w->c->tree;
  Group * groups = NULL;
  size_t n = 0, cap = 0;
  GLAY_Result r = GLAY_OK;
  if (!glay_styled_tree_has(t, GLAY_STYLED_CB_SCROLL_TARGET)) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < w->n; i++) {
    if (target_group(w, &w->items[i])) {
      if (!room(w->a, &groups, &cap, n, sizeof *groups)) {
        w->a->free_fn(w->a->ctx, groups);
        return oom(error);
      }
      groups[n++] = (Group){w->items[i].node, i};
    }
  }
  if (n) {
    qsort(groups, n, sizeof *groups, by_group_node);
  }
  for (size_t g = 0; r == GLAY_OK && g < n; g++) {
    const GLAY_Node top = groups[g].node;
    GLAY_Node at = t->first_child(t->user, top);
    if (g && groups[g - 1].node == top) {
      continue;
    }
    while (at) {
      const Group sought = {at, 0};
      GLAY_Node next = NULL;
      if (t->kind(t->user, at) == GLAY_NODE_ELEMENT && !bsearch(&sought, groups, n, sizeof *groups, by_group_node)) {
        const GLAY_Node to = t->scroll_target(t->user, at);
        if (to && !add_marker(w, top, at, GLAY_PSEUDO_NONE, 0, find(k, nk, to, GLAY_PSEUDO_NONE, false, 0))) {
          r = oom(error);
          break;
        }
        next = t->first_child(t->user, at);
      }
      while (!next && at != top) {
        next = t->next_sibling(t->user, at);
        at = next ? at : t->parent(t->user, at);
      }
      at = next;
    }
  }
  w->a->free_fn(w->a->ctx, groups);
  return r;
}

/* The markers with boxes: those of the ::scroll-marker-groups. */
static GLAY_Result marker_boxes(Walk * w, const Key * k, size_t nk, GLAY_Error * error) {
  for (size_t i = 0; i < w->n; i++) {
    const Item * it = &w->items[i];
    const GLAY_Box * group;
    size_t target;
    uint32_t column = 0;
    if (it->is_column || !marker_pseudo(it->pseudo)) {
      continue;
    }
    for (group = glay_box_parent(it->box); group; group = glay_box_parent(group)) {
      const GLAY_Pseudo p = glay_box_pseudo(group);
      if (p == GLAY_PSEUDO_SCROLL_MARKER_GROUP || p == GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP) {
        break;
      }
    }
    if (!group) {
      continue;
    }
    if (column_marker(it->pseudo)) {
      /* The boxes of one container's column markers are in column order. */
      for (size_t m = w->markers_n; m-- > 0;) {
        if (w->markers[m].control.node == it->node && w->markers[m].control.pseudo == it->pseudo) {
          column = w->markers[m].control.column + 1;
          break;
        }
      }
      target = find(k, nk, it->node, marker_owner(it->pseudo), true, column);
    }
    else {
      target = find(k, nk, it->node, marker_owner(it->pseudo), false, 0);
    }
    if (!add_marker(w, group, it->node, it->pseudo, column, target)) {
      return oom(error);
    }
  }
  return GLAY_OK;
}

/* ---- the active marker ---- */

/* What one target is in an axis of a scroll container. */
typedef struct {
  size_t item;
  double pos[2]; /* block, inline: the scroll position that brings it into view */
  bool in;       /* still among the selected */
} Candidate;

/* The distances of a physical rectangle from the start and end sides of an axis of `flow`, measured from the start
   side of the port. */
static void along(const GMARK_CSS_Flow * flow, bool block, const double port[4], const double rect[4], double * start,
    double * end) {
  const GMARK_CSS_Side side = block ? gmark_css_flow_block_side(flow, false) : gmark_css_flow_inline_side(flow, false);
  const bool x = side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_RIGHT;
  const double p0 = x ? port[0] : port[1], pl = x ? port[2] : port[3];
  const double r0 = x ? rect[0] : rect[1], rl = x ? rect[2] : rect[3];
  if (side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_TOP) {
    *start = r0 - p0;
  }
  else {
    *start = (p0 + pl) - (r0 + rl);
  }
  *end = *start + rl;
}

/* The `scroll-padding` or `scroll-margin` of a box on each physical side, in device px; `auto` is 0, and a percentage is
   of the port's size on that axis. */
static void edges(const Walk * w, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Property_Id ids[4], double width,
    double height, double out[4]) {
  for (int side = 0; side < 4; side++) {
    const GMARK_CSS_Value * v = style ? glay__value_single(gmark_css_computed_root(style, ids[side])) : NULL;
    const bool x = side == GMARK_CSS_SIDE_LEFT || side == GMARK_CSS_SIDE_RIGHT;
    double px = 0;
    out[side] = 0;
    if (v && !glay__is_keyword(v, "auto") && glay__cssom_length(v, (x ? width : height) / w->c->dpr, &px) == GMARK_CSS_OK) {
      out[side] = px * w->c->dpr;
    }
  }
}

/* Move a rectangle's edges outward by `by`, one for each physical side. */
static void grow(double rect[4], const double by[4], double sign) {
  rect[0] -= sign * by[GMARK_CSS_SIDE_LEFT];
  rect[1] -= sign * by[GMARK_CSS_SIDE_TOP];
  rect[2] += sign * (by[GMARK_CSS_SIDE_LEFT] + by[GMARK_CSS_SIDE_RIGHT]);
  rect[3] += sign * (by[GMARK_CSS_SIDE_TOP] + by[GMARK_CSS_SIDE_BOTTOM]);
}

/* The `scroll-snap-align` of `style` in the block and inline axes of the scroll container: 0 `start` or `none`, 1
   `center`, 2 `end`. The value is the block axis's keyword then the inline's, one keyword for both (CSS Scroll Snap 2,
   "scroll-snap-align"). */
static void snap_align(const Walk * w, const GMARK_CSS_Computed_Style * style, int out[2]) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, w->c->props.scroll_snap_align) : NULL;
  const bool list = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 2;
  for (int axis = 0; axis < 2; axis++) {
    const GMARK_CSS_Value * one = list ? &v->children[axis] : v;
    out[axis] = !one ? 0 : glay__is_keyword(one, "center") ? 1 : glay__is_keyword(one, "end") ? 2 : 0;
  }
}

/* The style a target is aligned by and whose `scroll-margin` it has: its box's, and for a column its `::column`'s
   (CSS Multi-column 2, "The ::column pseudo-element"), which `*held` keeps for the caller to free. */
static GLAY_Result target_style(Walk * w, const Item * t, const GMARK_CSS_Computed_Style ** out,
    GMARK_CSS_Computed_Style ** held, GLAY_Error * error) {
  uint64_t version = 0;
  GLAY_Result r = GLAY_OK;
  *held = NULL;
  if (!t->is_column) {
    *out = t->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(t->box) : NULL;
  }
  else {
    r = glay__gen_style(w->c, t->node, glay__gen_pseudo_of(t->pseudo, GLAY_PSEUDO_COLUMN), held, &version, error);
    *out = *held;
  }
  return r;
}

/* Where scroll container `s` is scrolled and how far it can be: device px in its flow. */
static bool scroll_of(const Walk * w, const Item * s, GLAY_ScrollRange * range, GLAY_ScrollState * used) {
  const GLAY_ViewSource * src = w->env->view;
  GLAY_ScrollState at;
  memset(&at, 0, sizeof at);
  at.size = sizeof at;
  if (src && src->size >= offsetof(GLAY_ViewSource, state) + sizeof src->state && src->state && s->node &&
      !src->state(src->user, s->node, s->pseudo, &at)) {
    memset(&at, 0, sizeof at);
    at.size = sizeof at;
  }
  memset(used, 0, sizeof *used);
  used->size = sizeof *used;
  return glay_fragment_scroll_range(s->f, range) && glay_fragment_scroll_position(s->f, &at, used);
}

/* Steps 4 to 6 of the example algorithm for one axis: give the unreachable targets positions within reach, and keep of
   the candidates still in those at the selected position. */
static void select_axis(Candidate * cands, size_t n, int axis, double port, double least, double most, double position) {
  const double range = most - least;
  if (range > 0) {
    const double d = port / 8 < range / 2 ? port / 8 : range / 2;
    const double low = least + d, high = most - d;
    double min = 0, max = 0;
    bool before = false, after = false;
    for (size_t i = 0; i < n; i++) {
      const double p = cands[i].pos[axis];
      if (p < low && (!before || p < min)) {
        min = p;
        before = true;
      }
      if (p > high && (!after || p > max)) {
        max = p;
        after = true;
      }
    }
    for (size_t i = 0; i < n; i++) {
      const double p = cands[i].pos[axis];
      if (p < low) {
        cands[i].pos[axis] = least + (p - min) / (low - min) * d;
      }
      else if (p > high) {
        cands[i].pos[axis] = (p - high) / (max - high) * d + high;
      }
    }
  }
  /* (Positions are of 1/64 px boxes and the offset of whole device px.) */
  bool clamped = false;
  const double slack = glay_unit_to_px(glay_unit_from_raw(1, &clamped));
  double selected = 0, first = 0;
  bool some = false, any = false;
  for (size_t i = 0; i < n; i++) {
    const double p = cands[i].pos[axis];
    double nearest = 0;
    bool smaller = false;
    if (!cands[i].in) {
      continue;
    }
    if (!any || p < first) {
      first = p;
      any = true;
    }
    for (size_t j = 0; j < n; j++) {
      const double q = cands[j].pos[axis];
      if (cands[j].in && q < p && (!smaller || q > nearest)) {
        nearest = q;
        smaller = true;
      }
    }
    if ((p <= position + slack || (smaller && nearest < position - port / 2 && p < position + port / 2)) && (!some || p > selected)) {
      selected = p;
      some = true;
    }
  }
  selected = some ? selected : first;
  for (size_t i = 0; i < n; i++) {
    cands[i].in = cands[i].in && cands[i].pos[axis] >= selected - slack && cands[i].pos[axis] <= selected + slack;
  }
}

/* Whether node `a` is before node `b` in the tree. */
static bool node_before(const GLAY_StyledTree * t, GLAY_Node a, GLAY_Node b) {
  size_t da = 0, db = 0;
  GLAY_Node x = a, y = b;
  for (GLAY_Node n = a; n; n = t->parent(t->user, n)) {
    da++;
  }
  for (GLAY_Node n = b; n; n = t->parent(t->user, n)) {
    db++;
  }
  for (; da > db; da--) {
    x = t->parent(t->user, x);
  }
  for (; db > da; db--) {
    y = t->parent(t->user, y);
  }
  if (x == y) {
    return x == a && a != b; /* an ancestor is first */
  }
  while (t->parent(t->user, x) != t->parent(t->user, y)) {
    x = t->parent(t->user, x);
    y = t->parent(t->user, y);
  }
  for (GLAY_Node n = x; n; n = t->next_sibling(t->user, n)) {
    if (n == y) {
      return true;
    }
  }
  return false;
}

/* Whether item `a` is before item `b` in tree order, or is it: a column after its container and before what is in that. */
static bool item_until(const Walk * w, size_t a, size_t b) {
  const Item * x = &w->items[a], * y = &w->items[b];
  if (x->node != y->node) {
    return node_before(w->c->tree, x->node, y->node);
  }
  return x->is_column != y->is_column ? y->is_column : !x->is_column || x->column <= y->column;
}

/* The candidate that the current scroll target of scroll container `s` chooses: the last in tree order that is not
   after it, or the first; NONE where `s` has no current scroll target that has a box. */
static size_t targeted(const Walk * w, const Item * s, const Candidate * cands, size_t n) {
  const GLAY_ViewSource * src = w->env->view;
  const void * node = NULL;
  int pseudo = GLAY_PSEUDO_NONE;
  uint32_t column = 0;
  size_t to, last = NONE, first = NONE;
  if (!src || src->size < offsetof(GLAY_ViewSource, current_target) + sizeof src->current_target || !src->current_target ||
      !s->node || !src->current_target(src->user, s->node, s->pseudo, &node, &pseudo, &column) || !node) {
    return NONE;
  }
  to = pseudo == GLAY_PSEUDO_COLUMN
      ? find(w->keys, w->keys_n, (GLAY_Node)node, GLAY_PSEUDO_NONE, true, column)
      : find(w->keys, w->keys_n, (GLAY_Node)node, (GLAY_Pseudo)pseudo, false, 0);
  if (to == NONE) {
    return NONE;
  }
  for (size_t i = 0; i < n; i++) {
    const size_t at = cands[i].item;
    if (first == NONE || item_until(w, at, cands[first].item)) {
      first = i;
    }
    if (item_until(w, at, to) && (last == NONE || item_until(w, cands[last].item, at))) {
      last = i;
    }
  }
  return last != NONE ? last : first;
}

/* The chain of scroll containers round a target, outermost first. */
typedef struct {
  size_t marker;
  size_t from, depth; /* in the pool */
} Chain;

/* The active marker of the group of `n` markers at `m`: an index of them, or NONE. */
static GLAY_Result active(Walk * w, const Marker * m, size_t n, size_t * out, GLAY_Error * error) {
  Chain * chains = w->a->malloc_fn(w->a->ctx, n * sizeof *chains);
  Candidate * cands = w->a->malloc_fn(w->a->ctx, n * sizeof *cands);
  size_t * pool = NULL, pooled = 0, pool_cap = 0, live = 0, level = 0, shared = NONE;
  GLAY_Result r = GLAY_OK;
  *out = NONE;
  if (!chains || !cands) {
    r = oom(error);
  }
  for (size_t i = 0; r == GLAY_OK && i < n; i++) {
    size_t depth = 0;
    if (m[i].target == NONE) {
      continue;
    }
    for (size_t s = w->items[m[i].target].scroller; s != NONE; s = w->items[s].scroller) {
      depth++;
    }
    if (!depth) {
      continue; /* nothing scrolls it */
    }
    while (pooled + depth > pool_cap) {
      if (!room(w->a, &pool, &pool_cap, pooled + depth - 1, sizeof *pool)) {
        r = oom(error);
        break;
      }
    }
    if (r != GLAY_OK) {
      break;
    }
    chains[live] = (Chain){i, pooled, depth};
    for (size_t s = w->items[m[i].target].scroller, d = depth; s != NONE; s = w->items[s].scroller) {
      pool[pooled + --d] = s;
    }
    pooled += depth;
    live++;
  }
  /* The nearest common ancestor scroll container of the targets. */
  for (size_t d = 0; r == GLAY_OK && live; d++) {
    size_t at = d < chains[0].depth ? pool[chains[0].from + d] : NONE;
    for (size_t i = 1; i < live && at != NONE; i++) {
      at = d < chains[i].depth && pool[chains[i].from + d] == at ? at : NONE;
    }
    if (at == NONE) {
      break;
    }
    shared = at;
    level = d;
  }
  while (r == GLAY_OK && shared != NONE && live) {
    const Item * s = &w->items[shared];
    const GMARK_CSS_Flow * flow = glay_fragment_flow(s->f);
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(s->f);
    GLAY_ScrollRange range;
    GLAY_ScrollState used;
    GLAY_PhysicalRect p;
    GLAY_LogicalRect area;
    double port[4], snapped[4], padding[4], margin[4];
    size_t best = NONE, best_node = NONE, kept = 0;
    if (!scroll_of(w, s, &range, &used) || !physical(s->f, s->w, s->h, &sc->scrollport, &p) ||
        !glay_fragment_scrolling_area(s->f, &area)) {
      break;
    }
    port[0] = s->x + glay_unit_to_px(p.x);
    port[1] = s->y + glay_unit_to_px(p.y);
    port[2] = glay_unit_to_px(p.width);
    port[3] = glay_unit_to_px(p.height);
    memcpy(snapped, port, sizeof port);
    edges(w, s->box ? (const GMARK_CSS_Computed_Style *)glay_box_style(s->box) : NULL, w->c->props.scroll_padding, port[2], port[3], padding);
    grow(snapped, padding, -1);
    for (size_t i = 0; i < live; i++) {
      /* The target itself, or the scroll container of this one that holds it. */
      const size_t item = chains[i].depth > level + 1 ? pool[chains[i].from + level + 1] : m[chains[i].marker].target;
      const Item * t = &w->items[item];
      double rect[4] = {t->drawn[0], t->drawn[1], t->drawn[2], t->drawn[3]};
      const GMARK_CSS_Computed_Style * style = NULL;
      GMARK_CSS_Computed_Style * held = NULL;
      int align[2];
      if ((r = target_style(w, t, &style, &held, error)) != GLAY_OK) {
        break;
      }
      edges(w, style, w->c->props.scroll_margin, port[2], port[3], margin);
      grow(rect, margin, 1);
      snap_align(w, style, align);
      gmark_css_computed_free(held);
      cands[i] = (Candidate){item, {0, 0}, true};
      for (int axis = 0; axis < 2; axis++) {
        double start, end, pstart, pend;
        along(flow, !axis, port, rect, &start, &end);
        along(flow, !axis, port, snapped, &pstart, &pend);
        /* (`align` is the block axis first, as `axis` is.) */
        cands[i].pos[axis] = align[axis] == 1 ? (start + end) / 2 - (pstart + pend) / 2
            : align[axis] == 2                ? end - pend
                                              : start - pstart;
      }
    }
    if (r != GLAY_OK) {
      break;
    }
    /* A scroll container with a current scroll target is not judged by where it is scrolled. */
    const size_t chosen = targeted(w, s, cands, live);
    for (size_t i = 0; chosen != NONE && i < live; i++) {
      cands[i].in = cands[i].item == cands[chosen].item;
    }
    for (int axis = 0; chosen == NONE && axis < 2; axis++) {
      const double size = glay_unit_to_px(axis ? sc->scrollport.size.inline_size : sc->scrollport.size.block_size);
      select_axis(cands, live, axis, size, glay_unit_to_px(axis ? range.inline_min : range.block_min),
          glay_unit_to_px(axis ? range.inline_max : range.block_max),
          glay_unit_to_px(axis ? used.inline_offset : used.block_offset));
    }
    for (size_t i = 0; i < live; i++) {
      const GLAY_Node node = w->items[cands[i].item].node;
      if (cands[i].in && (best == NONE || node_before(w->c->tree, node, w->items[best].node))) {
        best = cands[i].item;
        best_node = i;
      }
    }
    if (best == NONE) {
      break;
    }
    /* Inside it, if it is a scroll container that holds targets. */
    for (size_t i = 0; i < live; i++) {
      if (chains[i].depth > level + 1 && pool[chains[i].from + level + 1] == best) {
        chains[kept++] = chains[i];
      }
    }
    if (!kept) {
      size_t earliest = chains[best_node].marker;
      for (size_t i = 0; i < live; i++) {
        if (cands[i].item == best && chains[i].marker < earliest) {
          earliest = chains[i].marker;
        }
      }
      *out = earliest;
      break;
    }
    live = kept;
    shared = best;
    level++;
  }
  w->a->free_fn(w->a->ctx, pool);
  w->a->free_fn(w->a->ctx, cands);
  w->a->free_fn(w->a->ctx, chains);
  return r;
}

static int by_group(const void * a, const void * b) {
  const Marker * x = a, * y = b;
  if (x->group != y->group) {
    return (uintptr_t)x->group < (uintptr_t)y->group ? -1 : 1;
  }
  return x->order < y->order ? -1 : x->order > y->order;
}

static bool report(Walk * w, const GLAY_ScrollControl * control) {
  if (!ROOM(w, out, out_n, out_cap)) {
    return false;
  }
  w->out[w->out_n++] = *control;
  return true;
}

static GLAY_Result markers(Walk * w, GLAY_Error * error) {
  if (w->markers_n) {
    qsort(w->markers, w->markers_n, sizeof *w->markers, by_group);
  }
  for (size_t from = 0, to; from < w->markers_n; from = to) {
    size_t at = NONE;
    GLAY_Result r;
    for (to = from + 1; to < w->markers_n && w->markers[to].group == w->markers[from].group; to++) {
    }
    if ((r = active(w, &w->markers[from], to - from, &at, error)) != GLAY_OK) {
      return r;
    }
    for (size_t i = from; at != NONE && i < to; i++) {
      w->markers[i].control.states = i - from < at ? GLAY_SCROLL_TARGET_BEFORE
          : i - from == at                         ? GLAY_SCROLL_TARGET_CURRENT
                                                   : GLAY_SCROLL_TARGET_AFTER;
    }
    for (size_t i = from; i < to; i++) {
      if (!report(w, &w->markers[i].control)) {
        return oom(error);
      }
    }
  }
  return GLAY_OK;
}

/* The four buttons of every scroll container. */
static GLAY_Result buttons(Walk * w, GLAY_Error * error) {
  for (size_t i = 0; i < w->n; i++) {
    const Item * s = &w->items[i];
    GLAY_ScrollRange range;
    GLAY_ScrollState used;
    if (!s->node || s->is_column || (s->pseudo != GLAY_PSEUDO_NONE && s->pseudo != GLAY_PSEUDO_DETAILS_CONTENT) ||
        !scrolls(s->f) || !scroll_of(w, s, &range, &used)) {
      continue;
    }
    const bool can[4] = {glay_unit_cmp(used.block_offset, range.block_min) > 0, glay_unit_cmp(used.inline_offset, range.inline_min) > 0,
        glay_unit_cmp(used.inline_offset, range.inline_max) < 0, glay_unit_cmp(used.block_offset, range.block_max) < 0};
    for (int slot = 0; slot < 4; slot++) {
      const GLAY_ScrollControl c = {s->node, glay__gen_pseudo_of(s->pseudo, glay__gen_scroll_boxes[slot + 1]), 0,
          can[slot] ? GLAY_SCROLL_ENABLED : GLAY_SCROLL_DISABLED};
      if (!report(w, &c)) {
        return oom(error);
      }
    }
  }
  return GLAY_OK;
}

/* Keep the states of the column markers, which box generation asks for. `*changed` where they differ from before. */
static GLAY_Result keep_columns(GLAY_Context * c, const Walk * w, bool * changed, GLAY_Error * error) {
  size_t n = 0;
  *changed = false;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STATE_STYLE)) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < w->out_n; i++) {
    const GLAY_ScrollControl * k = &w->out[i];
    if (!column_marker(k->pseudo) || !k->states) {
      continue;
    }
    if (n >= c->column_states_count || c->column_states[n].node != k->node || c->column_states[n].pseudo != k->pseudo ||
        c->column_states[n].column != k->column || c->column_states[n].states != k->states) {
      *changed = true;
      if (!room(c->a, &c->column_states, &c->column_states_cap, n, sizeof *c->column_states)) {
        return oom(error);
      }
      c->column_states[n] = *k;
    }
    n++;
  }
  *changed = *changed || n != c->column_states_count;
  c->column_states_count = n;
  return GLAY_OK;
}

uint32_t glay__scroll_column_states(const GLAY_Context * c, GLAY_Node node, GLAY_Pseudo pseudo, uint32_t column) {
  for (size_t i = 0; i < c->column_states_count; i++) {
    const GLAY_ScrollControl * k = &c->column_states[i];
    if (k->node == node && k->pseudo == pseudo && k->column == column) {
      return k->states;
    }
  }
  return 0;
}

GLAY_Result glay__scroll_states(GLAY_Context * c, const GLAY_LayoutResult * res, const GLAY_Environment * env, bool * again,
    GLAY_Error * error) {
  Walk w;
  Key * k = NULL;
  size_t nk = 0;
  bool restyled = false, columns = false;
  GLAY_Result r;
  *again = false;
  if (!glay_styled_tree_has(c->tree, GLAY_STYLED_CB_SCROLL_STATES) || !glay_layout_result_fragment(res)) {
    return GLAY_OK;
  }
  memset(&w, 0, sizeof w);
  w.c = c;
  w.a = c->a;
  w.env = env;
  if ((r = collect(&w, glay_layout_result_fragment(res), error)) == GLAY_OK && (r = keys(&w, &k, &nk, error)) == GLAY_OK &&
      (w.keys = k, w.keys_n = nk, true) &&
      (r = target_groups(&w, k, nk, error)) == GLAY_OK && (r = marker_boxes(&w, k, nk, error)) == GLAY_OK &&
      (r = markers(&w, error)) == GLAY_OK && (r = buttons(&w, error)) == GLAY_OK &&
      (r = c->tree->scroll_states(c->tree->user, w.out, w.out_n, &restyled, error)) == GLAY_OK &&
      (r = keep_columns(c, &w, &columns, error)) == GLAY_OK) {
    *again = restyled || columns;
  }
  c->a->free_fn(c->a->ctx, k);
  c->a->free_fn(c->a->ctx, w.items);
  c->a->free_fn(c->a->ctx, w.steps);
  c->a->free_fn(c->a->ctx, w.markers);
  c->a->free_fn(c->a->ctx, w.out);
  return r;
}
