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
 * The grid layout algorithm (CSS Grid 2, 12) as far as it is built (grid.h): the items are placed (grid_place.c) over
 * the explicit grid (grid_tracks.c) and each is laid out in its area. Every used track must have a fixed size: a grid
 * with a track that sizes to its content or flexes places no item and is refused by name, as is one that needs item
 * sizing or alignment this does not do.
 */

#include "grid.h"

#include <stdlib.h>
#include <string.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"

#include <ghoti.io/layout/length.h>

typedef struct GridItem {
  const GLAY_Box * box;
  int64_t order;
  size_t doc;
  GLAY_Unit margin[4]; /* logical: inline start, inline end, block start, block end */
  GLAY_Unit offset_inline, offset_block, area_inline, area_block;
  GLAY_Baselines baselines;
  GLAY_LayoutResult * result;
} GridItem;

struct GLAY_Grid {
  GridItem * items;
  size_t count;
  GLAY_GridArea * areas;
  GLAY_GridExtent extent;
  GLAY_Unit * start[2]; /* each track's start in the content box, */
  GLAY_Unit * size[2];  /* and its size (0 where it collapses) */
  GLAY_Unit total[2];   /* the tracks and the gaps */
  size_t next;          /* the item being laid out */
  bool asked;
  const char * refused, * step;
  GLAY_ConstraintSpace space;
};

static GLAY_Result grid_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

void glay__grid_free(const GLAY_Allocator * a, GLAY_Grid * g) {
  if (!g) {
    return;
  }
  for (size_t i = 0; i < g->count; i++) {
    glay_layout_result_unref(g->items[i].result);
  }
  a->free_fn(a->ctx, g->items);
  a->free_fn(a->ctx, g->areas);
  for (int x = 0; x < 2; x++) {
    a->free_fn(a->ctx, g->start[x]);
    a->free_fn(a->ctx, g->size[x]);
  }
  a->free_fn(a->ctx, g);
}

static void refuse_grid(GLAY_Grid * g, const char * feature, const char * step) {
  if (!g->refused) {
    g->refused = feature;
    g->step = step;
  }
}

static const GMARK_CSS_Value * computed(const GLAY_Box * box, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  return style ? gmark_css_computed_root(style, id) : NULL;
}

/* One `grid-*-start` or `-end` value: `auto`, `<custom-ident>`, `<integer> <custom-ident>?` or `span` with either or
   both, however markup nests them. */
static bool read_line(const GMARK_CSS_Value * v, GLAY_GridLine * out, int depth) {
  if (!v) {
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; depth < 8 && i < v->child_count; i++) {
      if (!read_line(&v->children[i], out, depth + 1)) {
        return false;
      }
    }
    return true;
  }
  if (v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER) {
    const double n = v->number;
    out->n = n > 1e12 ? (int64_t)1000000000000 : n < -1e12 ? -(int64_t)1000000000000 : (int64_t)n;
    if (out->kind != GLAY_GRID_LINE_SPAN) {
      out->kind = GLAY_GRID_LINE_NUMBER;
    }
    return true;
  }
  if (glay__is_keyword(v, "auto")) {
    return true;
  }
  if (glay__is_keyword(v, "span")) {
    out->kind = GLAY_GRID_LINE_SPAN;
    if (!out->n) {
      out->n = 1;
    }
    return true;
  }
  if ((v->kind == GMARK_CSS_VAL_CUSTOM_IDENT || v->kind == GMARK_CSS_VAL_KEYWORD) && v->text.length) {
    out->name = v->text.data;
    out->length = (uint32_t)v->text.length;
    return true;
  }
  return false; /* a calculation */
}

static void line_done(GLAY_GridLine * l) {
  if (l->kind == GLAY_GRID_LINE_AUTO && l->name) {
    l->kind = GLAY_GRID_LINE_IDENT;
  }
}

/* A gap (CSS Box Alignment 3, 8): `normal` is zero in a grid container. A percentage is left to step 6.9. */
static GLAY_Result read_gap(GLAY_Grid * g, const GLAY_GridInput * in, GMARK_CSS_Property_Id id, GLAY_Unit * out,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const GMARK_CSS_Value * v = glay__value_single(computed(in->box, id));
  GLAY_LengthKind kind;
  GLAY_Result r;
  *out = glay_unit_zero();
  if (!v || glay__is_keyword(v, "normal")) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, NULL, gmark_css_computed_effective_zoom(style), out, &kind, in->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    refuse_grid(g, "a percentage grid gap", "6");
    *out = glay_unit_zero();
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  return GLAY_OK;
}

/* The used size of a track: fixed where both its sizing functions are lengths, the maximum no greater than the minimum
   where they differ (a larger one is grown into, which is track sizing's, 12.5). */
static GLAY_Result track_size(GLAY_Grid * g, const GLAY_GridSizing * s, double zoom, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_Unit min, max;
  GLAY_LengthKind a, b;
  GLAY_Result r;
  *out = glay_unit_zero();
  if (s->fit_content || s->min_kind != GLAY_BREADTH_LENGTH || s->max_kind != GLAY_BREADTH_LENGTH) {
    refuse_grid(g, "a grid track sized by its content or a flex factor", "6");
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(s->min, NULL, zoom, &min, &a, clamped, error)) != GLAY_OK ||
      (r = glay_length_resolve(s->max, NULL, zoom, &max, &b, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (a != GLAY_LENGTH_RESOLVED || b != GLAY_LENGTH_RESOLVED) {
    refuse_grid(g, "a percentage grid track", "6");
    return GLAY_OK;
  }
  if (glay_unit_to_raw(max) > glay_unit_to_raw(min) && s->min != s->max) {
    refuse_grid(g, "a minmax() grid track that can grow", "6");
    return GLAY_OK;
  }
  *out = glay_unit_max_of(min, glay_unit_zero());
  return GLAY_OK;
}

static int item_cmp(const void * a, const void * b) {
  const GridItem * x = (const GridItem *)a, * y = (const GridItem *)b;
  if (x->order != y->order) {
    return x->order < y->order ? -1 : 1;
  }
  return x->doc < y->doc ? -1 : x->doc > y->doc;
}

static const GLAY_Box * next_item(const GLAY_Box * b) {
  while (b && glay__box_out_of_flow(b) != GLAY_IN_FLOW) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

/* Whether `box`'s property `id` is one of the `count` keywords `words`, or has no value. */
static bool is_one_of(const GLAY_Box * box, GMARK_CSS_Property_Id id, const char * const * words, size_t count) {
  const GMARK_CSS_Value * v = glay__value_single(computed(box, id));
  if (!v) {
    return true;
  }
  for (size_t i = 0; i < count; i++) {
    if (glay__is_keyword(v, words[i])) {
      return true;
    }
  }
  return false;
}

/* Whether a track list holds a `repeat(auto-fill)` or `repeat(auto-fit)`, as computed: lists, the repeat() a
   function. */
static bool repeats_automatically(const GMARK_CSS_Value * v) {
  if (!v) {
    return false;
  }
  if (glay__is_keyword(v, "auto-fill") || glay__is_keyword(v, "auto-fit")) {
    return true;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (repeats_automatically(&v->children[i])) {
      return true;
    }
  }
  return false;
}

/* Whether the grid's width may have come from a measure of it that could not read a percentage `min-width` or
   `max-width` (its `width` a keyword, or `auto` where the box shrinks to fit or is an item), so that the repetitions
   counted here would not be those of 7.2.3.2. */
static GLAY_Result width_from_measure(const GLAY_GridInput * in, const GMARK_CSS_Computed_Style * style, bool * may,
    GLAY_Error * error) {
  const GLAY_FlowProps * p = in->props;
  bool percent = false;
  GLAY_SizeValue sv;
  GLAY_Result r;
  *may = false;
  for (int which = 1; which <= 2; which++) {
    GLAY_Unit v;
    GLAY_LengthKind kind;
    if ((r = glay__read_size(style, glay__axis_property(p, &in->flow, true, which), &sv, error)) != GLAY_OK) {
      return r;
    }
    if (sv.kind != GLAY_SV_LENGTH) {
      continue;
    }
    if (sv.calc) {
      percent = true;
      continue;
    }
    if ((r = glay_length_resolve(sv.value, NULL, sv.zoom, &v, &kind, in->clamped, error)) != GLAY_OK) {
      return r;
    }
    percent = percent || kind != GLAY_LENGTH_RESOLVED;
  }
  if (!percent) {
    return GLAY_OK;
  }
  if ((r = glay__read_size(style, glay__axis_property(p, &in->flow, true, 0), &sv, error)) != GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_LENGTH) {
    return GLAY_OK;
  }
  const GLAY_Box * parent = glay_box_parent(in->box);
  const GMARK_CSS_Value * d = parent ? glay__value_single(computed(parent, p->display)) : NULL;
  const GLAY_Position position = glay__position(p, style);
  *may = sv.kind != GLAY_SV_AUTO || position == GLAY_POSITION_ABSOLUTE || position == GLAY_POSITION_FIXED ||
         (d && (glay__is_keyword(d, "flex") || glay__is_keyword(d, "grid") || glay__is_keyword(d, "inline-flex")));
  return GLAY_OK;
}

/* What the container asks that is not done here. */
static void check_container(GLAY_Grid * g, const GLAY_GridInput * in) {
  static const char * const normal[] = {"normal", "stretch", "legacy"};
  static const char * const none[] = {"none"};
  static const char * const visible[] = {"visible"};
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  if (!is_one_of(in->box, p->justify_content, normal, 2) || !is_one_of(in->box, p->align_content, normal, 2)) {
    refuse_grid(g, "justify-content or align-content on a grid container", "6");
  }
  if (!is_one_of(in->box, p->justify_items, normal, 3) || !is_one_of(in->box, p->align_items, normal, 2)) {
    refuse_grid(g, "justify-items or align-items on a grid container", "6");
  }
  if (!is_one_of(in->box, p->margin_trim, none, 1)) {
    refuse_grid(g, "margin-trim on a grid container", "6");
  }
  if (!is_one_of(in->box, p->contain, none, 1) || !is_one_of(in->box, p->content_visibility, visible, 1)) {
    refuse_grid(g, "containment of a grid container", "6");
  }
  if (glay__scroll_overflow(p, style, &in->flow, true) || glay__scroll_overflow(p, style, &in->flow, false)) {
    refuse_grid(g, "a scrolling grid container", "6");
  }
  for (const GLAY_Box * b = glay_box_first_child(in->box); b; b = glay_box_next_sibling(b)) {
    if (glay__box_out_of_flow(b) != GLAY_IN_FLOW) {
      refuse_grid(g, "an absolutely positioned child of a grid container", "6");
    }
  }
}

/* What an item asks of its grid area that is not done here. */
static void check_item(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Box * box) {
  static const char * const normal[] = {"auto", "normal", "stretch"};
  static const char * const automatic[] = {"auto"};
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  if (glay_box_anonymous(box) || !style) {
    return;
  }
  if (glay__box_replaced(box)) {
    refuse_grid(g, "a replaced grid item", "6");
  }
  GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  if (gmark_css_flow_axis(&own, true) != gmark_css_flow_axis(&in->flow, true)) {
    refuse_grid(g, "an orthogonal grid item", "6");
  }
  if (!is_one_of(box, p->justify_self, normal, 3) || !is_one_of(box, p->align_self, normal, 3)) {
    refuse_grid(g, "justify-self or align-self on a grid item", "6");
  }
  if (!is_one_of(box, p->aspect_ratio, automatic, 1)) {
    refuse_grid(g, "aspect-ratio on a grid item", "6");
  }
  if (glay__position(p, style) == GLAY_POSITION_STICKY) {
    refuse_grid(g, "a sticky grid item", "6");
  }
}

/* Gather the items, place them and size the tracks. */
static GLAY_Result prepare(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Limits * limits = glay_step_limits(step);
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const double zoom = style ? gmark_css_computed_effective_zoom(style) : 1.0;
  GLAY_GridItemLines * lines = NULL;
  GLAY_GridAxis axis[2];
  GLAY_GridRoom room[2];
  GLAY_Unit gap[2];
  bool column_flow = false, dense = false;
  size_t n = 0;
  GLAY_Result r;
  memset(axis, 0, sizeof axis);
  if (!style) {
    return grid_fail(error, GLAY_ERR_INTERNAL, "A grid container has no style", NULL);
  }
  check_container(g, in);
  if ((r = read_gap(g, in, p->column_gap, &gap[0], error)) != GLAY_OK ||
      (r = read_gap(g, in, p->row_gap, &gap[1], error)) != GLAY_OK) {
    return r;
  }
  memset(room, 0, sizeof room);
  /* 7.2.3.2: auto repetitions fill a definite size, else a maximum, else fulfill a minimum. A block container's width is
     definite; measuring one, its own `width`, `max-width` and `min-width` are read. */
  if (!in->inline_indefinite) {
    room[0].has_size = true;
    room[0].size = in->content_inline;
  }
  else {
    const GMARK_CSS_Property_Id sizes[3] = {
        glay__axis_property(p, &in->flow, true, 0), glay__axis_property(p, &in->flow, true, 2),
        glay__axis_property(p, &in->flow, true, 1)};
    for (int i = 0; i < 3; i++) {
      GLAY_SizeValue sv;
      GLAY_Unit v;
      GLAY_LengthKind kind;
      if ((r = glay__read_size(style, sizes[i], &sv, error)) != GLAY_OK) {
        return r;
      }
      if (sv.kind != GLAY_SV_LENGTH) {
        continue;
      }
      if (sv.calc) {
        continue;
      }
      if ((r = glay_length_resolve(sv.value, NULL, zoom, &v, &kind, in->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (kind != GLAY_LENGTH_RESOLVED) {
        continue; /* a percentage is none while a size is measured (css-sizing-3, cyclic percentages) */
      }
      if (glay__border_box(p, style)) {
        v = glay_unit_to_raw(v) > glay_unit_to_raw(in->pb_inline) ? glay_unit_sub(v, in->pb_inline, in->clamped) : glay_unit_zero();
      }
      if (i == 0) {
        room[0].has_size = true;
        room[0].size = v;
      }
      else if (i == 1) {
        room[0].has_max = true;
        room[0].max = v;
      }
      else {
        room[0].has_min = glay_unit_to_raw(v) > 0;
        room[0].min = v;
      }
    }
    /* A definite `width` is held by the maximum and the minimum. */
    if (room[0].has_size) {
      if (room[0].has_max) {
        room[0].size = glay_unit_min_of(room[0].size, room[0].max);
      }
      if (room[0].has_min) {
        room[0].size = glay_unit_max_of(room[0].size, room[0].min);
      }
    }
  }
  if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
    room[1].has_size = true;
    room[1].size = in->content_block->value;
  }
  room[1].has_max = in->has_max;
  room[1].max = in->max_block;
  room[1].has_min = glay_unit_to_raw(in->min_block) > 0;
  room[1].min = in->min_block;
  room[0].gap = gap[0];
  room[1].gap = gap[1];
  {
    const GMARK_CSS_Value * templates[2] = {computed(in->box, p->grid_template_columns), computed(in->box, p->grid_template_rows)};
    const GMARK_CSS_Value * autos[2] = {computed(in->box, p->grid_auto_columns), computed(in->box, p->grid_auto_rows)};
    if ((r = glay__grid_axes_read(a, templates, autos, computed(in->box, p->grid_template_areas), room, zoom,
             limits->max_grid_tracks, limits->max_grid_cells, axis, error)) != GLAY_OK) {
      goto done;
    }
  }
  if (!in->inline_indefinite && repeats_automatically(computed(in->box, p->grid_template_columns))) {
    bool may = false;
    if ((r = width_from_measure(in, style, &may, error)) != GLAY_OK) {
      goto done;
    }
    if (may) {
      refuse_grid(g, "repeat(auto-fill) with a percentage min-width or max-width on a grid not stretched", "6");
    }
  }
  if (axis[0].subgrid || axis[1].subgrid) {
    refuse_grid(g, "grid-template: subgrid", "6");
  }
  {
    const GMARK_CSS_Value * flow = computed(in->box, p->grid_auto_flow);
    const size_t words = flow && flow->kind == GMARK_CSS_VAL_LIST ? flow->child_count : flow ? 1 : 0;
    for (size_t i = 0; i < words; i++) {
      const GMARK_CSS_Value * w = flow->kind == GMARK_CSS_VAL_LIST ? &flow->children[i] : flow;
      column_flow = column_flow || glay__is_keyword(w, "column");
      dense = dense || glay__is_keyword(w, "dense");
    }
  }
  for (const GLAY_Box * b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    n++;
  }
  if (n && (!(g->items = (GridItem *)a->calloc_fn(a->ctx, n, sizeof *g->items)) ||
               !(g->areas = (GLAY_GridArea *)a->calloc_fn(a->ctx, n, sizeof *g->areas)) ||
               !(lines = (GLAY_GridItemLines *)a->calloc_fn(a->ctx, n, sizeof *lines)))) {
    r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    goto done;
  }
  g->count = n;
  n = 0;
  for (const GLAY_Box * b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    GridItem * it = &g->items[n];
    it->box = b;
    it->doc = n++;
    if (!glay_box_anonymous(b)) {
      const GMARK_CSS_Value * o = glay__value_single(computed(b, p->order));
      if (o && (o->kind == GMARK_CSS_VAL_INTEGER || o->kind == GMARK_CSS_VAL_NUMBER)) {
        it->order = (int64_t)o->number;
      }
    }
  }
  /* 6.3: order-modified document order, which auto-placement and painting take. */
  if (g->count > 1) {
    qsort(g->items, g->count, sizeof *g->items, item_cmp);
  }
  for (size_t i = 0; i < g->count; i++) {
    const GLAY_Box * b = g->items[i].box;
    check_item(g, in, b);
    if (glay_box_anonymous(b)) {
      continue; /* "always auto-placed" */
    }
    const GMARK_CSS_Property_Id ids[2][2] = {
        {p->grid_column_start, p->grid_column_end}, {p->grid_row_start, p->grid_row_end}};
    for (int x = 0; x < 2; x++) {
      if (!read_line(computed(b, ids[x][0]), &lines[i].start[x], 0) ||
          !read_line(computed(b, ids[x][1]), &lines[i].end[x], 0)) {
        refuse_grid(g, "a grid line given by a calculation", "6");
      }
      line_done(&lines[i].start[x]);
      line_done(&lines[i].end[x]);
    }
  }
  if (!g->refused) {
    const GLAY_GridLines both[2] = {axis[0].lines, axis[1].lines};
    if ((r = glay__grid_place(a, both, lines, g->count, column_flow, dense, limits->max_grid_tracks,
             limits->max_grid_cells, g->areas, &g->extent, error)) != GLAY_OK) {
      goto done;
    }
  }
  for (int x = 0; x < 2 && !g->refused; x++) {
    const uint32_t tracks = g->extent.tracks[x];
    bool * occupied = NULL;
    bool first = true;
    GLAY_Unit at = glay_unit_zero();
    if (!tracks) {
      continue;
    }
    if (!(g->start[x] = (GLAY_Unit *)a->calloc_fn(a->ctx, tracks, sizeof *g->start[x])) ||
        !(g->size[x] = (GLAY_Unit *)a->calloc_fn(a->ctx, tracks, sizeof *g->size[x])) ||
        !(occupied = (bool *)a->calloc_fn(a->ctx, tracks, sizeof *occupied))) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    if (axis[x].fit_to > axis[x].fit_from) {
      /* 7.2.3.2: an empty auto-fit track "with no in-flow grid items placed into or spanning across it" collapses, and
         the gutters on either side of it with it. */
      int32_t through = 0; /* the furthest end of an area that started at or before the track */
      int32_t * reach = (int32_t *)a->calloc_fn(a->ctx, tracks, sizeof *reach);
      if (!reach) {
        a->free_fn(a->ctx, occupied);
        r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
        goto done;
      }
      for (size_t i = 0; i < g->count; i++) {
        const int32_t s = g->areas[i].start[x], e = g->areas[i].end[x];
        reach[s] = e > reach[s] ? e : reach[s];
      }
      for (uint32_t t = 0; t < tracks; t++) {
        through = reach[t] > through ? reach[t] : through;
        occupied[t] = through > (int32_t)t;
      }
      a->free_fn(a->ctx, reach);
    }
    for (uint32_t t = 0; t < tracks && !g->refused; t++) {
      const int64_t index = (int64_t)t - g->extent.before[x];
      const bool collapsed = index >= axis[x].fit_from && index < axis[x].fit_to && !occupied[t];
      GLAY_Unit size = glay_unit_zero();
      if (!collapsed) {
        if ((r = track_size(g, glay__grid_sizing(&axis[x], index), zoom, &size, in->clamped, error)) != GLAY_OK) {
          a->free_fn(a->ctx, occupied);
          goto done;
        }
        if (!first) {
          at = glay_unit_add(at, gap[x], in->clamped);
        }
        first = false;
      }
      g->start[x][t] = at;
      g->size[x][t] = size;
      at = glay_unit_add(at, size, in->clamped);
    }
    g->total[x] = at;
    a->free_fn(a->ctx, occupied);
  }
done:
  a->free_fn(a->ctx, lines);
  glay__grid_axis_free(a, &axis[0]);
  glay__grid_axis_free(a, &axis[1]);
  return r;
}

GLAY_Result glay__grid_measure(GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Unit * size, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_Grid * g = (GLAY_Grid *)a->calloc_fn(a->ctx, 1, sizeof *g);
  GLAY_Result r;
  *size = glay_unit_zero();
  if (!g) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory measuring a grid container", NULL);
  }
  r = prepare(g, step, in, error);
  /* A refused grid measures as nothing; a measure result carries no refusals, and the layout that uses it refuses. */
  if (r == GLAY_OK && !g->refused) {
    *size = g->total[0];
  }
  glay__grid_free(a, g);
  return r;
}

/* The inset `limit` of a stretched item: a `min-height` or `max-height` as a border-box size. */
static GLAY_Result block_limit(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    int which, GLAY_Unit area, GLAY_Unit pb, GLAY_Unit * out, bool * has, GLAY_Grid * g, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_LengthKind kind;
  GLAY_Result r;
  *has = false;
  if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, false, which), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO || sv.kind == GLAY_SV_NONE) {
    return GLAY_OK;
  }
  if (sv.kind != GLAY_SV_LENGTH || sv.calc) {
    refuse_grid(g, "a grid item with a keyword min-height or max-height", "6");
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(sv.value, &area, sv.zoom, out, &kind, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind == GLAY_LENGTH_RESOLVED) {
    *has = true;
    *out = glay__border_box(in->props, style) ? glay_unit_max_of(*out, pb) : glay_unit_add(*out, pb, in->clamped);
  }
  return GLAY_OK;
}

/* Lay the item `g->next` out in its area: its inline size as a block-level box in a containing block the size of the
   area has it, and its block size, where automatic, stretched to the area (CSS Grid 2, 6.2). */
static GLAY_Result ask_item(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_GridArea * area = &g->areas[g->next];
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Unit * from[2] = {&it->offset_inline, &it->offset_block}, * extent[2] = {&it->area_inline, &it->area_block};
  GLAY_Size block, available;
  GLAY_Unit border_box, block_box = glay_unit_zero();
  bool impose = false;
  GLAY_Result r;
  for (int x = 0; x < 2; x++) {
    const uint32_t s = (uint32_t)area->start[x], e = (uint32_t)area->end[x] - 1;
    *from[x] = g->start[x][s];
    *extent[x] = glay_unit_sub(glay_unit_add(g->start[x][e], g->size[x][e], in->clamped), g->start[x][s], in->clamped);
  }
  block.kind = available.kind = GLAY_SIZE_DEFINITE;
  block.value = available.value = it->area_block;
  border_box = it->area_inline;
  if (!glay_box_anonymous(it->box)) {
    GLAY_Margin is, ie, bs, be;
    GLAY_InlineUsed used;
    GLAY_Edges padding, border;
    GLAY_SizeValue height;
    bool needs = false;
    if ((r = glay__read_margins(p, style, &in->flow, it->area_inline, &is, &ie, &bs, &be, in->clamped, error)) != GLAY_OK ||
        (r = glay__block_inline_size(p, style, &in->flow, it->area_inline, &block, &available, false, NULL, &used, &needs,
             in->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (needs) {
      refuse_grid(g, "a grid item sized by an intrinsic size keyword", "6");
      return GLAY_OK;
    }
    if (is.is_auto || ie.is_auto || bs.is_auto || be.is_auto) {
      refuse_grid(g, "an auto margin on a grid item", "6");
      return GLAY_OK;
    }
    it->margin[0] = is.value;
    it->margin[1] = ie.value;
    it->margin[2] = bs.value;
    it->margin[3] = be.value;
    border_box = used.border_box;
    if ((r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, 0), &height, error)) != GLAY_OK ||
        (r = glay__read_padding_border(p, style, &in->flow, it->area_inline, &padding, &border, in->clamped, error)) !=
            GLAY_OK) {
      return r;
    }
    if (height.kind == GLAY_SV_AUTO && !height.calc) {
      const GLAY_Unit pb = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
          glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
      GLAY_Unit min, max;
      bool has_min, has_max;
      if ((r = block_limit(in, it->box, style, 1, it->area_block, pb, &min, &has_min, g, error)) != GLAY_OK ||
          (r = block_limit(in, it->box, style, 2, it->area_block, pb, &max, &has_max, g, error)) != GLAY_OK) {
        return r;
      }
      block_box = glay_unit_sub(glay_unit_sub(it->area_block, it->margin[2], in->clamped), it->margin[3], in->clamped);
      block_box = has_max ? glay_unit_min_of(block_box, max) : block_box;
      block_box = has_min ? glay_unit_max_of(block_box, min) : block_box;
      block_box = glay_unit_max_of(block_box, pb);
      impose = true;
    }
    it->offset_inline = glay_unit_add(it->offset_inline, it->margin[0], in->clamped);
    it->offset_block = glay_unit_add(it->offset_block, it->margin[2], in->clamped);
  }
  if (g->refused) {
    return GLAY_OK;
  }
  glay__child_space(&in->flow, it->area_inline, &block, &available, border_box, glay_step_space(step)->environment,
      in->scrollport, &g->space);
  if (impose) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = block_box;
  }
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  g->asked = true;
  glay_step_layout(step, it->box, &g->space);
  return GLAY_OK;
}

GLAY_Result glay__grid_run(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, bool * waiting,
    GLAY_Error * error) {
  GLAY_Grid * g = *state;
  GLAY_Result r;
  *waiting = false;
  if (!g) {
    const GLAY_Allocator * a = glay_step_allocator(step);
    if (!(g = (GLAY_Grid *)a->calloc_fn(a->ctx, 1, sizeof *g))) {
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    }
    *state = g;
    if ((r = prepare(g, step, in, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (g->asked) {
    GridItem * it = &g->items[g->next];
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered with no layout", NULL);
    }
    in->absorb(in->user, glay_layout_result_deps(res));
    it->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    g->asked = false;
    g->next++;
    {
      const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
      const GLAY_Fragment * f = glay_layout_result_fragment(res);
      GLAY_Baselines b = glay_fragment_baselines(f);
      if (!glay_box_anonymous(it->box) && glay__scroll_overflow(in->props, style, &in->flow, false)) {
        const GLAY_Unit size = glay_fragment_size_in(f, &in->flow).block_size;
        b.first = glay_unit_min_of(glay_unit_max_of(b.first, glay_unit_zero()), size);
        b.last = glay_unit_min_of(glay_unit_max_of(b.last, glay_unit_zero()), size);
      }
      it->baselines = b;
    }
  }
  if (g->next < g->count && !g->refused) {
    if ((r = ask_item(g, step, in, error)) != GLAY_OK) {
      return r;
    }
    *waiting = g->asked;
  }
  return GLAY_OK;
}

const char * glay__grid_refused(const GLAY_Grid * g, const char ** step) {
  *step = g->step;
  return g->refused;
}

size_t glay__grid_count(const GLAY_Grid * g) {
  return g->refused ? 0 : g->count;
}

void glay__grid_item(const GLAY_Grid * g, size_t index, GLAY_FlexPlaced * out) {
  const GridItem * it = &g->items[index];
  out->box = it->box;
  out->result = it->result;
  out->inline_offset = it->offset_inline;
  out->block_offset = it->offset_block;
  memcpy(out->margin, it->margin, sizeof out->margin);
  out->baselines = it->baselines;
}

void glay__grid_item_area(const GLAY_Grid * g, size_t index, GLAY_Unit * inline_size, GLAY_Unit * block_size) {
  *inline_size = g->items[index].area_inline;
  *block_size = g->items[index].area_block;
}

GLAY_Unit glay__grid_block_extent(const GLAY_Grid * g) {
  return g->refused ? glay_unit_zero() : g->total[1];
}

/* 10.6: the baseline set comes from the items in the first (last) row that holds any: the first of them in grid order
   that has a baseline, else one synthesized from the first item in grid order. An item spanning rows counts where its
   span starts (ends). No item is baseline-aligned here, which is refused. */
size_t glay__grid_baseline_item(const GLAY_Grid * g, bool last, bool * item_last) {
  size_t best = (size_t)-1, any = (size_t)-1;
  int32_t row = 0;
  *item_last = last;
  if (g->refused) {
    return best;
  }
  for (size_t i = 0; i < g->count; i++) {
    const int32_t at = last ? g->areas[i].end[1] : g->areas[i].start[1];
    row = !i || (last ? at > row : at < row) ? at : row;
  }
  for (size_t i = 0; i < g->count; i++) {
    const GridItem * it = &g->items[i];
    const int32_t at = last ? g->areas[i].end[1] : g->areas[i].start[1];
    const bool has = last ? it->baselines.has_last : it->baselines.has_first;
    if (at != row) {
      continue;
    }
    /* Grid order within the row: the column, then order-modified document order. */
    size_t * slot = has ? &best : &any;
    if (*slot == (size_t)-1 || (last ? g->areas[i].end[0] >= g->areas[*slot].end[0]
                                     : g->areas[i].start[0] < g->areas[*slot].start[0])) {
      *slot = i;
    }
  }
  return best != (size_t)-1 ? best : any;
}
