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
 * the explicit grid (grid_tracks.c), the columns and then the rows are sized (grid_size.c) from what the items ask of
 * them, and each item is laid out in its area. A grid that needs item sizing or alignment this does not do places no
 * item and is refused by name.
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
  bool want[2];                /* it lies in a track of the axis that is sized by its items */
  GLAY_GridContribution ask[2]; /* what it asks of the axis's tracks */
  GLAY_Unit min_content, max_content; /* its own intrinsic sizes, as the columns were sized with them */
} GridItem;

/* Where a run is: grid sizing's steps (CSS Grid 2, 12.1), each a pass over the items, then their layout. */
typedef enum {
  GRID_COLUMNS = 0, /* measuring items for the columns */
  GRID_ROWS,        /* laying them out at their widths for the rows */
  GRID_RECHECK,     /* measuring again with the rows known */
  GRID_ROWS_AGAIN,  /* the rows again, where a column moved */
  GRID_LAYOUT
} GridPhase;

struct GLAY_Grid {
  GridItem * items;
  size_t count;
  GLAY_GridArea * areas;
  GLAY_GridExtent extent;
  GLAY_Unit * start[2]; /* each track's start in the content box, */
  GLAY_Unit * size[2];  /* and its size (0 where it collapses) */
  GLAY_GridTrack * tracks[2];
  GLAY_GridSizing * sizing[2]; /* each track's sizing function */
  const GMARK_CSS_Value * gap_value[2];
  GLAY_Unit gap[2];
  double zoom;
  bool percent[2];      /* a percentage of the axis's size could not be resolved */
  GLAY_GridContribution * contributions;
  GLAY_Unit total[2];   /* the tracks and the gaps */
  GLAY_Unit block_extent; /* what the rows give an automatic block size */
  GLAY_Unit content[2]; /* a measure's answer: min-content and max-content */
  uint8_t phase;
  bool changed;         /* a column contribution moved once the rows were known */
  size_t next;          /* the item being asked for */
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
    a->free_fn(a->ctx, g->tracks[x]);
    a->free_fn(a->ctx, g->sizing[x]);
  }
  a->free_fn(a->ctx, g->contributions);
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

/* A length or percentage against `basis` (NULL: none); false where it holds a percentage that has nothing to be of. */
static GLAY_Result length_of(const GLAY_GridInput * in, const GMARK_CSS_Value * v, const GLAY_Unit * basis, double zoom,
    GLAY_Unit * out, bool * resolved, GLAY_Error * error) {
  GLAY_LengthKind kind;
  *out = glay_unit_zero();
  *resolved = false;
  GLAY_Result r = glay_length_resolve(v, basis, zoom, out, &kind, in->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  *resolved = kind == GLAY_LENGTH_RESOLVED;
  *out = *resolved ? glay_unit_max_of(*out, glay_unit_zero()) : glay_unit_zero();
  return GLAY_OK;
}

/* The sizing functions and gutter of axis `x` as sizing reads them, against `basis`, the container's size in the axis
   (NULL: indefinite). A percentage track of an indefinite size is `auto` (CSS Grid 2, 7.2.1), a percentage gutter zero
   (CSS Box Alignment 3, 8.3); both are marked for the axis. */
static GLAY_Result resolve_tracks(GLAY_Grid * g, const GLAY_GridInput * in, int x, const GLAY_Unit * basis,
    GLAY_Error * error) {
  GLAY_Result r;
  bool resolved = true;
  g->gap[x] = glay_unit_zero();
  g->percent[x] = false;
  if (g->gap_value[x]) {
    if ((r = length_of(in, g->gap_value[x], basis, g->zoom, &g->gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
    g->percent[x] = !resolved;
  }
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    const GLAY_GridSizing * s = &g->sizing[x][t];
    GLAY_GridTrack * track = &g->tracks[x][t];
    GLAY_Unit v;
    track->min_kind = s->min_kind;
    track->max_kind = s->max_kind;
    track->fit_content = false;
    track->min = track->max = 0;
    track->factor = 0;
    if (s->min_kind == GLAY_BREADTH_LENGTH) {
      if ((r = length_of(in, s->min, basis, g->zoom, &v, &resolved, error)) != GLAY_OK) {
        return r;
      }
      track->min = glay_unit_to_raw(v);
      if (!resolved) {
        track->min_kind = GLAY_BREADTH_AUTO;
        g->percent[x] = true;
      }
    }
    if (s->fit_content || s->max_kind == GLAY_BREADTH_LENGTH) {
      if ((r = length_of(in, s->max, basis, g->zoom, &v, &resolved, error)) != GLAY_OK) {
        return r;
      }
      track->max = glay_unit_to_raw(v);
      track->fit_content = s->fit_content && resolved;
      if (s->fit_content) {
        track->max_kind = resolved ? GLAY_BREADTH_MAX_CONTENT : GLAY_BREADTH_AUTO;
      }
      else if (!resolved) {
        track->max_kind = GLAY_BREADTH_AUTO;
      }
      g->percent[x] = g->percent[x] || !resolved;
    }
    if (track->collapsed) {
      /* 7.2.3.2: "treated as having a fixed track sizing function of 0px". */
      track->min_kind = track->max_kind = GLAY_BREADTH_LENGTH;
      track->fit_content = false;
      track->min = track->max = 0;
    }
    if (track->max_kind == GLAY_BREADTH_FLEX && s->max->number > 0) {
      track->factor = s->max->number < 1e9 ? s->max->number : 1e9;
    }
  }
  return GLAY_OK;
}

/* Each track's place in the content box from its size. */
static void place_tracks(GLAY_Grid * g, const GLAY_GridInput * in, int x) {
  GLAY_Unit at = glay_unit_zero();
  bool first = true;
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    const GLAY_GridTrack * track = &g->tracks[x][t];
    GLAY_Unit size = glay_unit_from_raw(track->base, in->clamped);
    if (!track->collapsed) {
      if (!first) {
        at = glay_unit_add(at, g->gap[x], in->clamped);
      }
      first = false;
    }
    g->start[x][t] = at;
    g->size[x][t] = size;
    at = glay_unit_add(at, size, in->clamped);
  }
  g->total[x] = at;
}

/* Which items lie in a track of axis `x` that its items size. */
static GLAY_Result mark_wanted(GLAY_Grid * g, GLAY_ModeStep * step, int x, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const uint32_t n = g->extent.tracks[x];
  uint32_t * before = (uint32_t *)a->calloc_fn(a->ctx, (size_t)n + 1, sizeof *before);
  if (!before) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  for (uint32_t t = 0; t < n; t++) {
    const GLAY_GridTrack * track = &g->tracks[x][t];
    before[t + 1] = before[t] + (!track->collapsed && (track->min_kind != GLAY_BREADTH_LENGTH || track->fit_content ||
                                                          track->max_kind != GLAY_BREADTH_LENGTH));
  }
  for (size_t i = 0; i < g->count; i++) {
    g->items[i].want[x] = before[g->areas[i].end[x]] != before[g->areas[i].start[x]];
  }
  a->free_fn(a->ctx, before);
  return GLAY_OK;
}

/* Size axis `x`'s tracks from what its items ask. */
static GLAY_Result size_axis(GLAY_Grid * g, GLAY_ModeStep * step, int x,
    const GLAY_GridSpace * space, GLAY_Error * error) {
  size_t n = 0;
  for (size_t i = 0; i < g->count; i++) {
    if (g->items[i].want[x]) {
      GLAY_GridContribution * c = &g->contributions[n++];
      *c = g->items[i].ask[x];
      c->start = (uint32_t)g->areas[i].start[x];
      c->span = (uint32_t)(g->areas[i].end[x] - g->areas[i].start[x]);
    }
  }
  return glay__grid_size_tracks(glay_step_allocator(step), g->tracks[x], g->extent.tracks[x], g->contributions, n, space,
      glay_step_limits(step)->max_grid_cells / 4, error);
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
  GLAY_Unit gap[2] = {glay_unit_zero(), glay_unit_zero()};
  bool column_flow = false, dense = false;
  size_t n = 0;
  GLAY_Result r;
  memset(axis, 0, sizeof axis);
  if (!style) {
    return grid_fail(error, GLAY_ERR_INTERNAL, "A grid container has no style", NULL);
  }
  check_container(g, in);
  g->zoom = zoom;
  for (int x = 0; x < 2; x++) {
    const GMARK_CSS_Value * v = glay__value_single(computed(in->box, x ? p->row_gap : p->column_gap));
    g->gap_value[x] = v && !glay__is_keyword(v, "normal") ? v : NULL; /* `normal` is zero in a grid */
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
      /* A percentage is of the containing block's size where the measure has it, else cyclic, and none (css-sizing-3,
         cyclic percentages). */
      if ((r = glay_length_resolve(sv.value,
               in->containing_inline->kind == GLAY_SIZE_DEFINITE ? &in->containing_inline->value : NULL, zoom, &v, &kind,
               in->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (kind != GLAY_LENGTH_RESOLVED) {
        continue;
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
  /* A percentage gap counts against the size the repetitions fill. */
  for (int x = 0; x < 2; x++) {
    const GLAY_Unit * basis = room[x].has_size  ? &room[x].size
                              : room[x].has_max ? &room[x].max
                              : room[x].has_min ? &room[x].min
                                                : NULL;
    bool resolved;
    if (g->gap_value[x] && (r = length_of(in, g->gap_value[x], basis, zoom, &gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
    room[x].gap = gap[x];
  }
  {
    const GMARK_CSS_Value * templates[2] = {computed(in->box, p->grid_template_columns), computed(in->box, p->grid_template_rows)};
    const GMARK_CSS_Value * autos[2] = {computed(in->box, p->grid_auto_columns), computed(in->box, p->grid_auto_rows)};
    if ((r = glay__grid_axes_read(a, templates, autos, computed(in->box, p->grid_template_areas), room, zoom,
             limits->max_grid_tracks, limits->max_grid_cells, axis, error)) != GLAY_OK) {
      goto done;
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
    if (!tracks) {
      continue;
    }
    if (!(g->start[x] = (GLAY_Unit *)a->calloc_fn(a->ctx, tracks, sizeof *g->start[x])) ||
        !(g->size[x] = (GLAY_Unit *)a->calloc_fn(a->ctx, tracks, sizeof *g->size[x])) ||
        !(g->tracks[x] = (GLAY_GridTrack *)a->calloc_fn(a->ctx, tracks, sizeof *g->tracks[x])) ||
        !(g->sizing[x] = (GLAY_GridSizing *)a->calloc_fn(a->ctx, tracks, sizeof *g->sizing[x]))) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    for (uint32_t t = 0; t < tracks; t++) {
      g->sizing[x][t] = *glay__grid_sizing(&axis[x], (int64_t)t - g->extent.before[x]);
    }
    if (axis[x].fit_to > axis[x].fit_from) {
      /* 7.2.3.2: an empty auto-fit track "with no in-flow grid items placed into or spanning across it" collapses, and
         the gutters on either side of it with it. */
      int32_t through = 0; /* the furthest end of an area that started at or before the track */
      int32_t * reach = (int32_t *)a->calloc_fn(a->ctx, tracks, sizeof *reach);
      if (!reach) {
        r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
        goto done;
      }
      for (size_t i = 0; i < g->count; i++) {
        const int32_t s = g->areas[i].start[x], e = g->areas[i].end[x];
        reach[s] = e > reach[s] ? e : reach[s];
      }
      for (uint32_t t = 0; t < tracks; t++) {
        const int64_t index = (int64_t)t - g->extent.before[x];
        through = reach[t] > through ? reach[t] : through;
        g->tracks[x][t].collapsed = index >= axis[x].fit_from && index < axis[x].fit_to && through <= (int32_t)t;
      }
      a->free_fn(a->ctx, reach);
    }
  }
  if (g->count && !(g->contributions = (GLAY_GridContribution *)a->calloc_fn(a->ctx, g->count, sizeof *g->contributions))) {
    r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    goto done;
  }
  if (!g->refused) {
    const GLAY_Unit * basis = in->inline_indefinite ? NULL : &in->content_inline;
    if ((r = resolve_tracks(g, in, 0, basis, error)) != GLAY_OK ||
        (r = mark_wanted(g, step, 0, error)) != GLAY_OK) {
      goto done;
    }
  }
done:
  a->free_fn(a->ctx, lines);
  glay__grid_axis_free(a, &axis[0]);
  glay__grid_axis_free(a, &axis[1]);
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

/* An item laid in an area of a known inline size: its margins, its border-box inline size and, where its height is
   automatic, the padding and border in the block axis. */
typedef struct ItemBox {
  GLAY_Unit border_box;
  bool auto_height;
  GLAY_Unit pb_block;
} ItemBox;

static GLAY_Result item_box(GLAY_Grid * g, const GLAY_GridInput * in, GridItem * it, GLAY_Unit area_inline,
    const GLAY_Size * block, ItemBox * out, GLAY_Error * error) {
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Margin is, ie, bs, be;
  GLAY_InlineUsed used;
  GLAY_Edges padding, border;
  GLAY_SizeValue height;
  bool needs = false;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  out->border_box = area_inline;
  memset(it->margin, 0, sizeof it->margin);
  if (glay_box_anonymous(it->box)) {
    return GLAY_OK;
  }
  if ((r = glay__read_margins(p, style, &in->flow, area_inline, &is, &ie, &bs, &be, in->clamped, error)) != GLAY_OK ||
      (r = glay__block_inline_size(p, style, &in->flow, area_inline, block, block, false, NULL, &used, &needs, in->clamped,
           error)) != GLAY_OK) {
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
  out->border_box = used.border_box;
  if ((r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, 0), &height, error)) != GLAY_OK ||
      (r = glay__read_padding_border(p, style, &in->flow, area_inline, &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  out->auto_height = height.kind == GLAY_SV_AUTO && !height.calc;
  out->pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  return GLAY_OK;
}

/* The block size an item with an automatic height stretches to in an area `area` high (CSS Grid 2, 6.2). */
static GLAY_Result stretched(GLAY_Grid * g, const GLAY_GridInput * in, const GridItem * it, const ItemBox * box,
    GLAY_Unit area, GLAY_Unit * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Unit min, max, v;
  bool has_min, has_max;
  GLAY_Result r;
  if ((r = block_limit(in, it->box, style, 1, area, box->pb_block, &min, &has_min, g, error)) != GLAY_OK ||
      (r = block_limit(in, it->box, style, 2, area, box->pb_block, &max, &has_max, g, error)) != GLAY_OK) {
    return r;
  }
  v = glay_unit_sub(glay_unit_sub(area, it->margin[2], in->clamped), it->margin[3], in->clamped);
  v = has_max ? glay_unit_min_of(v, max) : v;
  v = has_min ? glay_unit_max_of(v, min) : v;
  *out = glay_unit_max_of(v, box->pb_block);
  return GLAY_OK;
}

static void item_area(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i, int x, GLAY_Unit * from, GLAY_Unit * extent) {
  const uint32_t s = (uint32_t)g->areas[i].start[x], e = (uint32_t)g->areas[i].end[x] - 1;
  *from = g->start[x][s];
  *extent = glay_unit_sub(glay_unit_add(g->start[x][e], g->size[x][e], in->clamped), g->start[x][s], in->clamped);
}

/* Lay the item `g->next` out in its area. For the rows' sizing (`contribution`) the area has its width alone, and the
   item's block size is its content's; for the grid's layout its block size, where automatic, stretches to the area
   (CSS Grid 2, 6.2). */
static GLAY_Result ask_item(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, bool contribution,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  GLAY_Size block, available;
  GLAY_Unit block_box = glay_unit_zero();
  ItemBox box;
  GLAY_Result r;
  item_area(g, in, g->next, 0, &it->offset_inline, &it->area_inline);
  if (contribution) {
    it->offset_block = it->area_block = glay_unit_zero();
    block.kind = available.kind = GLAY_SIZE_INDEFINITE;
  }
  else {
    item_area(g, in, g->next, 1, &it->offset_block, &it->area_block);
    block.kind = available.kind = GLAY_SIZE_DEFINITE;
  }
  block.value = available.value = it->area_block;
  if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused) {
    return r;
  }
  if (!contribution && box.auto_height && !glay_box_anonymous(it->box) &&
      ((r = stretched(g, in, it, &box, it->area_block, &block_box, error)) != GLAY_OK || g->refused)) {
    return r;
  }
  it->offset_inline = glay_unit_add(it->offset_inline, it->margin[0], in->clamped);
  it->offset_block = glay_unit_add(it->offset_block, it->margin[2], in->clamped);
  glay__child_space(&in->flow, it->area_inline, &block, &available, box.border_box, glay_step_space(step)->environment,
      in->scrollport, &g->space);
  if (!contribution && box.auto_height && !glay_box_anonymous(it->box)) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = block_box;
  }
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  g->asked = true;
  glay_step_layout(step, it->box, &g->space);
  return GLAY_OK;
}

/* Measure the item `g->next` for the columns: with `rows`, in an area whose block size is known. */
static GLAY_Result ask_measure_item(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, bool rows,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()}, block = indefinite;
  GLAY_Unit from, fixed = glay_unit_zero();
  bool impose = false;
  GLAY_Result r;
  if (rows) {
    ItemBox box;
    item_area(g, in, g->next, 1, &from, &block.value);
    block.kind = GLAY_SIZE_DEFINITE;
    item_area(g, in, g->next, 0, &from, &it->area_inline);
    if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused) {
      return r;
    }
    if (box.auto_height && !glay_box_anonymous(it->box)) {
      if ((r = stretched(g, in, it, &box, block.value, &fixed, error)) != GLAY_OK || g->refused) {
        return r;
      }
      impose = true;
    }
  }
  glay__measure_space(&in->flow, &indefinite, &block, &block, glay_step_space(step)->environment, in->scrollport,
      &g->space);
  /* A percentage of the area's width is of a size being found: its padding and margins are zero (CSS Sizing 3, 5.2.1). */
  g->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
  g->space.percent_inline.value = glay_unit_zero();
  if (impose) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = fixed;
  }
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  g->asked = true;
  glay_step_measure(step, it->box, &g->space);
  return GLAY_OK;
}

/* A minimum size property as a border-box size; `*is_auto` for `auto`. A percentage, and a keyword, whose item the
   layout refuses, are zero. */
static GLAY_Result minimum_of(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool inline_axis, GLAY_Unit pb, GLAY_Unit * out, bool * is_auto, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_Result r;
  *out = pb;
  *is_auto = false;
  if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, inline_axis, 1), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO && !sv.calc) {
    *is_auto = true;
  }
  else if (sv.kind == GLAY_SV_LENGTH && !sv.calc) {
    GLAY_Unit v;
    bool resolved;
    if ((r = length_of(in, sv.value, NULL, sv.zoom, &v, &resolved, error)) != GLAY_OK) {
      return r;
    }
    if (resolved) {
      *out = glay__border_box(in->props, style) ? glay_unit_max_of(v, pb) : glay_unit_add(v, pb, in->clamped);
    }
  }
  return GLAY_OK;
}

/* Whether the preferred size in an axis behaves as `auto` or depends on the containing block's (CSS Grid 2, 12.5, the
   minimum contribution). */
static GLAY_Result size_depends(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool inline_axis, bool * depends, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_Result r;
  *depends = true;
  if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, inline_axis, 0), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO) {
    return GLAY_OK;
  }
  if (sv.kind == GLAY_SV_LENGTH && !sv.calc) {
    GLAY_Unit v;
    bool resolved;
    if ((r = length_of(in, sv.value, NULL, sv.zoom, &v, &resolved, error)) != GLAY_OK) {
      return r;
    }
    *depends = !resolved;
    return GLAY_OK;
  }
  *depends = sv.calc;
  return GLAY_OK;
}

/* What the item `it` asks of an axis, its outer min-content and max-content contributions given (`outer`, margins and all)
   and `edges` its margins, padding and border there, `margins` the margins alone. */
static GLAY_Result contribution(const GLAY_GridInput * in, const GridItem * it, bool inline_axis, int64_t min_content,
    int64_t max_content, GLAY_Unit margins, GLAY_Unit pb, GLAY_GridContribution * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  bool depends = true, is_auto = true;
  GLAY_Unit minimum = glay_unit_zero();
  GLAY_Result r;
  out->min_content = min_content;
  out->max_content = max_content;
  out->floor = glay_unit_to_raw(glay_unit_add(margins, pb, in->clamped));
  out->minimum = min_content;
  out->automatic = true;
  if (glay_box_anonymous(it->box)) {
    return GLAY_OK;
  }
  if ((r = size_depends(in, it->box, style, inline_axis, &depends, error)) != GLAY_OK) {
    return r;
  }
  if (!depends) {
    out->automatic = false;
    return GLAY_OK;
  }
  if ((r = minimum_of(in, it->box, style, inline_axis, pb, &minimum, &is_auto, error)) != GLAY_OK) {
    return r;
  }
  /* 6.6: a scroll container has no content-based minimum. */
  if (!is_auto || glay__scroll_overflow(in->props, style, &in->flow, inline_axis)) {
    out->minimum = glay_unit_to_raw(glay_unit_add(margins, is_auto ? pb : minimum, in->clamped));
    out->automatic = false;
  }
  return GLAY_OK;
}

/* The measure of `g->next` answered: what it asks of the columns. */
static GLAY_Result column_contribution(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Intrinsic * sizes,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Intrinsic c = *sizes;
  GLAY_Unit margins = glay_unit_zero(), pb = glay_unit_zero();
  GLAY_Result r;
  if (!glay_box_anonymous(it->box)) {
    GLAY_Margin is, ie, bs, be;
    GLAY_Edges padding, border;
    bool needs = false;
    if ((r = glay__inline_contribution(p, style, &in->flow, &indefinite, &indefinite, &indefinite, sizes, &c, &needs,
             in->clamped, error)) != GLAY_OK ||
        (r = glay__read_margins(p, style, &in->flow, glay_unit_zero(), &is, &ie, &bs, &be, in->clamped, error)) !=
            GLAY_OK ||
        (r = glay__read_padding_border(p, style, &in->flow, glay_unit_zero(), &padding, &border, in->clamped, error)) !=
            GLAY_OK) {
      return r;
    }
    margins = glay_unit_add(is.value, ie.value, in->clamped);
    pb = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
        glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped);
  }
  return contribution(in, it, true, glay_unit_to_raw(c.min_content), glay_unit_to_raw(c.max_content), margins, pb,
      &it->ask[0], error);
}

/* The layout of `g->next` at its width answered: what it asks of the rows, its height and margins (CSS Sizing 3: a box's
   block-size min-content and max-content are its content's height). */
static GLAY_Result row_contribution(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_LayoutResult * res,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_Size block = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GLAY_Unit size = glay_fragment_size_in(glay_layout_result_fragment(res), &in->flow).block_size;
  ItemBox box;
  GLAY_Result r;
  if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused) {
    return r;
  }
  const GLAY_Unit margins = glay_unit_add(it->margin[2], it->margin[3], in->clamped);
  const int64_t outer = glay_unit_to_raw(glay_unit_add(size, margins, in->clamped));
  return contribution(in, it, false, outer, outer, margins, box.pb_block, &it->ask[1], error);
}

/* The rows' space: the container's block size where it is definite, else found from the content. */
static GLAY_GridSpace row_space(const GLAY_Grid * g, const GLAY_GridInput * in) {
  GLAY_GridSpace space;
  memset(&space, 0, sizeof space);
  space.constraint = in->content_block->kind == GLAY_SIZE_DEFINITE ? GLAY_GRID_SIZE_AVAILABLE : GLAY_GRID_SIZE_MAX_CONTENT;
  space.available = space.constraint == GLAY_GRID_SIZE_AVAILABLE ? glay_unit_to_raw(in->content_block->value) : 0;
  space.min = glay_unit_to_raw(in->min_block);
  space.has_max = in->has_max;
  space.max = glay_unit_to_raw(in->max_block);
  space.gap = glay_unit_to_raw(g->gap[1]);
  return space;
}

static GLAY_Result size_rows(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_GridSpace space;
  GLAY_Result r;
  const bool definite = in->content_block->kind == GLAY_SIZE_DEFINITE;
  if ((r = resolve_tracks(g, in, 1, definite ? &in->content_block->value : NULL, error)) != GLAY_OK) {
    return r;
  }
  space = row_space(g, in);
  if ((r = size_axis(g, step, 1, &space, error)) != GLAY_OK) {
    return r;
  }
  place_tracks(g, in, 1);
  g->block_extent = g->total[1];
  if (!definite && g->percent[1]) {
    /* 7.2.1: percentages are `auto` while the container's size is found, then of that size. */
    GLAY_Unit height = g->total[1];
    height = in->has_max ? glay_unit_min_of(height, in->max_block) : height;
    height = glay_unit_max_of(height, in->min_block);
    if ((r = resolve_tracks(g, in, 1, &height, error)) != GLAY_OK) {
      return r;
    }
    space = row_space(g, in);
    space.constraint = GLAY_GRID_SIZE_AVAILABLE;
    space.available = glay_unit_to_raw(height);
    if ((r = size_axis(g, step, 1, &space, error)) != GLAY_OK) {
      return r;
    }
    place_tracks(g, in, 1);
  }
  return GLAY_OK;
}

static GLAY_Result size_columns(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in,
    GLAY_GridConstraint constraint, GLAY_Error * error) {
  GLAY_GridSpace space;
  GLAY_Result r;
  memset(&space, 0, sizeof space);
  space.constraint = constraint;
  space.available = glay_unit_to_raw(in->content_inline);
  space.gap = glay_unit_to_raw(g->gap[0]);
  if ((r = size_axis(g, step, 0, &space, error)) != GLAY_OK) {
    return r;
  }
  place_tracks(g, in, 0);
  return GLAY_OK;
}

/* Start a run: the state, the items placed and the tracks ready. */
static GLAY_Result grid_start(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_Grid * g = (GLAY_Grid *)a->calloc_fn(a->ctx, 1, sizeof *g);
  if (!g) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  *state = g;
  return prepare(g, step, in, error);
}

/* The sizing passes: they go on until an item is asked for (`g->asked`) or the run reaches the grid's layout, or, of a
   measure, is done. */
static GLAY_Result size_grid(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  while (g->phase != GRID_LAYOUT && !g->refused) {
    const int x = g->phase == GRID_ROWS || g->phase == GRID_ROWS_AGAIN;
    if (g->asked) {
      GridItem * it = &g->items[g->next];
      g->asked = false;
      if (x) {
        const GLAY_LayoutResult * res = glay_step_child_layout(step);
        if (!res) {
          return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered with no layout", NULL);
        }
        in->absorb(in->user, glay_layout_result_deps(res));
        *in->clamped = *in->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
        if ((r = row_contribution(g, in, res, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        const GLAY_MeasureResult * res = glay_step_child_measure(step);
        GLAY_Intrinsic sizes;
        if (!res) {
          return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered a measure with no sizes", NULL);
        }
        in->absorb(in->user, glay_measure_result_deps(res));
        *in->clamped = *in->clamped || glay_measure_result_clamped(res);
        sizes.min_content = glay_measure_result_min_content(res);
        sizes.max_content = glay_measure_result_max_content(res);
        if (g->phase == GRID_COLUMNS || glay_unit_to_raw(sizes.min_content) != glay_unit_to_raw(it->min_content) ||
            glay_unit_to_raw(sizes.max_content) != glay_unit_to_raw(it->max_content)) {
          g->changed = g->phase == GRID_RECHECK;
          it->min_content = sizes.min_content;
          it->max_content = sizes.max_content;
          if ((r = column_contribution(g, in, &sizes, error)) != GLAY_OK) {
            return r;
          }
        }
      }
      g->next++;
      continue;
    }
    while (g->next < g->count && !g->items[g->next].want[x]) {
      g->next++;
    }
    if (g->next < g->count) {
      r = x ? ask_item(g, step, in, true, error) : ask_measure_item(g, step, in, g->phase == GRID_RECHECK, error);
      if (r != GLAY_OK || g->asked) {
        return r;
      }
      continue;
    }
    /* The pass is over. */
    g->next = 0;
    if (g->phase == GRID_COLUMNS) {
      if (in->inline_indefinite) {
        for (int which = 0; which < 2; which++) {
          if ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
              (r = size_columns(g, step, in, which ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT, error)) !=
                  GLAY_OK) {
            return r;
          }
          g->content[which] = g->total[0];
        }
        g->phase = GRID_LAYOUT;
      }
      else {
        if ((r = size_columns(g, step, in, GLAY_GRID_SIZE_AVAILABLE, error)) != GLAY_OK ||
            (r = resolve_tracks(g, in, 1,
                 in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value : NULL, error)) != GLAY_OK ||
            (r = mark_wanted(g, step, 1, error)) != GLAY_OK) {
          return r;
        }
        g->phase = GRID_ROWS;
      }
    }
    else if (g->phase == GRID_RECHECK) {
      if (g->changed) {
        if ((r = resolve_tracks(g, in, 0, &in->content_inline, error)) != GLAY_OK ||
            (r = size_columns(g, step, in, GLAY_GRID_SIZE_AVAILABLE, error)) != GLAY_OK) {
          return r;
        }
        g->phase = GRID_ROWS_AGAIN;
      }
      else {
        g->phase = GRID_LAYOUT;
      }
    }
    else {
      if ((r = size_rows(g, step, in, error)) != GLAY_OK) {
        return r;
      }
      /* 12.1, step 3: the columns again if the rows have changed what an item asks of them (once). */
      bool columns = false;
      for (size_t i = 0; g->phase == GRID_ROWS && i < g->count; i++) {
        columns = columns || g->items[i].want[0];
      }
      g->phase = columns ? GRID_RECHECK : GRID_LAYOUT;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__grid_measure(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Unit * min_content,
    GLAY_Unit * max_content, bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  *min_content = *max_content = glay_unit_zero();
  if (!*state && (r = grid_start(state, step, in, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Grid * g = *state;
  if ((r = size_grid(g, step, in, error)) != GLAY_OK) {
    return r;
  }
  *waiting = g->asked;
  /* A refused grid measures as nothing; a measure result carries no refusals, and the layout that uses it refuses. */
  if (!g->asked && !g->refused) {
    *min_content = g->content[0];
    *max_content = g->content[1];
  }
  return GLAY_OK;
}

GLAY_Result glay__grid_run(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, bool * waiting,
    GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  if (!*state && (r = grid_start(state, step, in, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Grid * g = *state;
  if (g->phase != GRID_LAYOUT) {
    if ((r = size_grid(g, step, in, error)) != GLAY_OK) {
      return r;
    }
    if (g->asked || g->refused) {
      *waiting = g->asked;
      return GLAY_OK;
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
    if ((r = ask_item(g, step, in, false, error)) != GLAY_OK) {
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
  return g->refused ? glay_unit_zero() : g->block_extent;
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
