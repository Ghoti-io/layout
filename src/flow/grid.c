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

#include "../core/scale.h"
#include "grid_internal.h"
#include "row_break.h"
#include "wrap_flow.h"

#include <stdlib.h>
#include <string.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"

#include <ghoti.io/layout/length.h>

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
    glay__subgrid_asks_unref(g->items[i].asks[0]);
    glay__subgrid_asks_unref(g->items[i].asks[1]);
    glay__subgrid_unref(g->items[i].told);
  }
  a->free_fn(a->ctx, g->items);
  a->free_fn(a->ctx, g->laid);
  a->free_fn(a->ctx, g->areas);
  for (int x = 0; x < 2; x++) {
    a->free_fn(a->ctx, g->start[x]);
    a->free_fn(a->ctx, g->size[x]);
    a->free_fn(a->ctx, g->edge[x]);
    glay__grid_axis_free(a, &g->axis[x]);
    a->free_fn(a->ctx, g->tracks[x]);
    a->free_fn(a->ctx, g->sizing[x]);
    a->free_fn(a->ctx, g->strings[x]);
    glay__subgrid_names_unref(g->names[x]);
    glay__subgrid_tracks_unref(g->made[x][0]);
    glay__subgrid_tracks_unref(g->made[x][1]);
  }
  glay__subgrid_asks_unref(g->answer);
  glay__subgrid_unref(g->parent);
  a->free_fn(a->ctx, g->contributions);
  a->free_fn(a->ctx, g->running);
  a->free_fn(a->ctx, g->lane_most);
  a->free_fn(a->ctx, g->hypothetical);
  a->free_fn(a->ctx, g->reach);
  a->free_fn(a->ctx, g);
}

bool glay__grid_reads_subgrid(const GLAY_Grid * g) {
  return g->says_subgrid;
}

GLAY_SubgridAsks * glay__grid_asks(const GLAY_Grid * g) {
  return g->answer;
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
  return false; /* nothing css-grid-2 has: a calculation of an integer is an integer once computed */
}

static void line_done(GLAY_GridLine * l) {
  if (l->kind == GLAY_GRID_LINE_AUTO && l->name) {
    l->kind = GLAY_GRID_LINE_IDENT;
  }
}

/* A box's four placement properties; false where one is no value of theirs. */
static bool read_lines(const GLAY_FlowProps * p, const GLAY_Box * box, GLAY_GridItemLines * out) {
  const GMARK_CSS_Property_Id ids[2][2] = {
      {p->grid_column_start, p->grid_column_end}, {p->grid_row_start, p->grid_row_end}};
  bool read = true;
  memset(out, 0, sizeof *out);
  for (int x = 0; x < 2; x++) {
    read = read_line(computed(box, ids[x][0]), &out->start[x], 0) && read;
    read = read_line(computed(box, ids[x][1]), &out->end[x], 0) && read;
    line_done(&out->start[x]);
    line_done(&out->end[x]);
  }
  return read;
}

/* A length or percentage against `basis` (NULL: none); false where it holds a percentage that has nothing to be of. */
GLAY_Result glay__grid_length(const GLAY_GridInput * in, const GMARK_CSS_Value * v, const GLAY_Unit * basis, double zoom,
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

/* Whether the axis is subgridded and its tracks are sized. */
static bool given(const GLAY_Grid * g, int x) {
  return g->sub[x] && g->parent->axis[x].tracks->sized;
}

/* The tracks of a subgridded axis: the parent's where they are sized, each inner gutter this grid's own, centered in
   the root's as it is there, any free space it was given in it (CSS Grid 2, #subgrid-gaps), the outermost lines at the
   content box's edges. A parent whose tracks are not sized yet has told which are fixed, and the others are `auto`. */
static void subgrid_tracks(GLAY_Grid * g, const GLAY_GridInput * in, int x) {
  const GLAY_SubgridAxis * axis = &g->parent->axis[x];
  const bool own = g->gap_value[x] || !axis->root_gap;
  for (uint32_t t = 0; axis->tracks->sized && t <= axis->span; t++) {
    int64_t start, end;
    glay__subgrid_line(axis, t, &start, &end);
    const int64_t more = own ? glay_unit_to_raw(g->gap[x]) - (start - end) : 0;
    const int64_t half = axis->root_flip ? more - more / 2 : more / 2;
    start = t ? start - g->origin[x] + half : 0;
    end = t < axis->span ? end - g->origin[x] - (more - half) : g->room[x];
    g->edge[x][2 * t] = glay_unit_from_raw(t < axis->span ? start : end, in->clamped);
    g->edge[x][2 * t + 1] = glay_unit_from_raw(t ? end : start, in->clamped);
  }
  for (uint32_t t = 0; t < axis->span; t++) {
    GLAY_GridTrack * track = &g->tracks[x][t];
    int64_t size = glay__subgrid_track(axis, t)->fixed;
    memset(track, 0, sizeof *track);
    if (axis->tracks->sized) {
      g->start[x][t] = g->edge[x][2 * t];
      size = glay_unit_to_raw(g->edge[x][2 * t + 3]) - glay_unit_to_raw(g->edge[x][2 * t]);
      size = size > 0 ? size : 0;
      g->size[x][t] = glay_unit_from_raw(size, in->clamped);
    }
    track->min_kind = track->max_kind = size < 0 ? GLAY_BREADTH_AUTO : GLAY_BREADTH_LENGTH;
    track->min = track->max = track->base = size < 0 ? 0 : size;
  }
  if (axis->tracks->sized) {
    g->total[x] = glay_unit_from_raw(g->room[x], in->clamped);
  }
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
  if (g->lanes && x == g->stack) {
    for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
      g->tracks[x][t].min_kind = g->tracks[x][t].max_kind = GLAY_BREADTH_LENGTH;
      g->tracks[x][t].min = g->tracks[x][t].max = g->tracks[x][t].base = basis ? glay_unit_to_raw(*basis) : 0;
      if (g->start[x]) {
        g->size[x][t] = basis ? *basis : glay_unit_zero();
      }
    }
    return GLAY_OK;
  }
  if (g->gap_value[x]) {
    if ((r = glay__grid_length(in, g->gap_value[x], basis, g->zoom, &g->gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
    g->percent[x] = !resolved;
    /* While the size is being found a gutter's percentages are of zero, so calc()'s fixed part counts. */
    const GLAY_Unit zero = glay_unit_zero();
    if (!resolved && (r = glay__grid_length(in, g->gap_value[x], &zero, g->zoom, &g->gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
  }
  if (g->sub[x]) {
    if (!g->gap_value[x]) {
      g->gap[x] = glay_unit_from_raw(g->parent->axis[x].gap, in->clamped); /* `normal`: the parent's */
    }
    subgrid_tracks(g, in, x);
    return GLAY_OK;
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
      if ((r = glay__grid_length(in, s->min, basis, g->zoom, &v, &resolved, error)) != GLAY_OK) {
        return r;
      }
      track->min = glay_unit_to_raw(v);
      if (!resolved) {
        track->min_kind = GLAY_BREADTH_AUTO;
        g->percent[x] = true;
      }
    }
    if (s->fit_content || s->max_kind == GLAY_BREADTH_LENGTH) {
      if ((r = glay__grid_length(in, s->max, basis, g->zoom, &v, &resolved, error)) != GLAY_OK) {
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

/* Where `align` puts a subject in `free` space of axis `x` (negative where it overflows): the offset from the start. */
static int64_t align_shift(const GLAY_Grid * g, int x, const GLAY_FlexAlign * align, bool self_flipped, int64_t free) {
  const GLAY_AlignAxis axis = {false, g->left[x], self_flipped};
  GLAY_FlexAlign a = *align;
  /* In the grid axis of grid lanes with `track-reverse`, `flow-start` and `flex-start` name its end: they follow the
     placement direction (CSS Grid 3, #grid-axis-alignment). */
  if (g->lanes && g->track_reverse && x != g->stack) {
    a.kind = a.kind == GLAY_AK_FLOW_START ? GLAY_AK_FLOW_END : a.kind == GLAY_AK_FLOW_END ? GLAY_AK_FLOW_START : a.kind;
  }
  return glay__align_shift(&a, &axis, free);
}

/* What `justify-content` or `align-content` adds to each gutter between those of axis `x`'s tracks that hold their place where
   `free` space is left, and puts before the first (`*lead`). */
static int64_t gutter_share(const GLAY_Grid * g, int x, int64_t free, int64_t * lead) {
  int64_t between;
  int64_t n = 0;
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    n += !g->tracks[x][t].collapsed;
  }
  if (!glay__align_gutters(g->content_align[x].kind, free, n, lead, &between)) {
    *lead = align_shift(g, x, &g->content_align[x], false, free);
  }
  return between;
}

/* Each track's place in the content box from its size. `room`, the container's size in the axis (NULL: there is none to
   align in), is where the tracks are aligned (CSS Grid 2, #grid-align). */
static void place_tracks(GLAY_Grid * g, const GLAY_GridInput * in, int x, const GLAY_Unit * room) {
  GLAY_Unit at = glay_unit_zero();
  int64_t lead = 0, between = 0;
  bool first = true;
  if (given(g, x)) {
    return; /* (`align-content` and `justify-content` do not apply: subgrid_tracks()) */
  }
  if (room) {
    const int64_t free = glay_unit_to_raw(*room) - glay__grid_tracks_total(g->tracks[x], g->extent.tracks[x], glay_unit_to_raw(g->gap[x]));
    between = gutter_share(g, x, free, &lead);
    /* In a scroll container with `track-reverse` the scroll origin of the grid axis is at its end, and what does not fit
       hangs off the start, not the end, whatever the alignment (as Chromium, the one browser that has it; no text does).
       `flow-start` and `flow-end` name the sides of the reversed direction already (align_shift()). */
    if (free < 0 && g->lanes && g->track_reverse && x != g->stack && g->content_align[x].kind != GLAY_AK_FLOW_START &&
        g->content_align[x].kind != GLAY_AK_FLOW_END &&
        glay__overflow_scrolls(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(in->box))) {
      lead += free;
    }
  }
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    const GLAY_GridTrack * track = &g->tracks[x][t];
    GLAY_Unit size = glay_unit_from_raw(track->base, in->clamped);
    if (!track->collapsed) {
      if (!first) {
        at = glay_unit_add(at, glay_unit_add(g->gap[x], glay_unit_from_raw(between, in->clamped), in->clamped), in->clamped);
      }
      first = false;
    }
    g->start[x][t] = glay_unit_add(at, glay_unit_from_raw(lead, in->clamped), in->clamped);
    g->size[x][t] = size;
    at = glay_unit_add(at, size, in->clamped);
  }
  g->total[x] = at;
  /* The gutters on either side of a collapsed track coincide, so its lines are those of the tracks around it. */
  const uint32_t count = g->extent.tracks[x];
  at = glay_unit_from_raw(lead, in->clamped);
  for (uint32_t t = 0; t <= count; t++) {
    g->edge[x][2 * t + 1] = at;
    if (t < count && !g->tracks[x][t].collapsed) {
      at = glay_unit_add(g->start[x][t], g->size[x][t], in->clamped);
    }
  }
  for (uint32_t t = count + 1; t-- > 0;) {
    at = t < count && !g->tracks[x][t].collapsed ? g->start[x][t] : at;
    g->edge[x][2 * t] = at;
  }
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
    g->items[i].want[x] = (g->sub[x] && g->parent->axis[x].collect) || (g->items[i].sub[x] && !given(g, x)) ||
                          (g->lanes && x != g->stack && g->items[i].lane_auto ? before[n] != 0
                              : before[g->areas[i].end[x]] != before[g->areas[i].start[x]]);
  }
  a->free_fn(a->ctx, before);
  return GLAY_OK;
}

/* How far a `size` border box's synthesized baseline for `justify-self` is from its inline-start edge (CSS Box
   Alignment 3, 9.1): the line-left edge in a horizontal container, the center in a vertical one, and under sideways
   text the edge at the inline end. */
static int64_t column_baseline(const GLAY_GridInput * in, int64_t size) {
  const bool rtl = in->flow.direction == GMARK_CSS_DIRECTION_RTL;
  if (gmark_css_flow_axis(&in->flow, false) == GMARK_CSS_AXIS_HORIZONTAL) { /* the block axis: a vertical container */
    const bool sideways = (in->flow.writing_mode != GMARK_CSS_WRITING_MODE_VERTICAL_RL &&
                              in->flow.writing_mode != GMARK_CSS_WRITING_MODE_VERTICAL_LR) ||
                          in->flow.text_orientation == GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
    return !sideways ? size / 2 : rtl ? 0 : size;
  }
  return rtl ? size : 0;
}

/* How far the baseline a `size` border box of the item `it` is aligned by along the columns' axis is from its inline-start
   edge in the container's flow. An orthogonal item's lines run across that axis, so it has baselines of its own there,
   counted from its own block-start edge; one without them has the line-under edge of its border box. */
static int64_t shared_baseline(const GLAY_GridInput * in, const GridItem * it, int64_t size) {
  if (!it->ortho) {
    return column_baseline(in, size);
  }
  const GMARK_CSS_Flow own = gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(it->box));
  const int64_t base = it->column_based                                          ? it->column_base
                       : own.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR ? 0
                                                                                  : size;
  return it->self_flipped[0] ? size - base : base;
}

/* An orthogonal item laid out: its own baseline along the columns' axis, a scroll container's held to its border box. */
static void read_column_base(const GLAY_GridInput * in, GridItem * it, const GLAY_Fragment * f) {
  const GLAY_Baselines b = glay_fragment_baselines(f);
  if (!it->ortho || !it->shares) {
    return;
  }
  it->column_based = it->shares_last ? b.has_last : b.has_first;
  if (it->cyclic_inline && !it->column_based) {
    it->shares = 0; /* a baseline synthesized from a size that depends on the columns: its fallback alignment */
    return;
  }
  it->column_base = glay_unit_to_raw(it->shares_last ? b.last : b.first);
  if (glay__scroll_overflow(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box), &in->flow, true)) {
    const int64_t size = glay_unit_to_raw(glay_fragment_size_in(f, &in->flow).inline_size);
    it->column_base = it->column_base < 0 ? 0 : it->column_base > size ? size : it->column_base;
  }
}

/* What aligning the items that share a column's baseline group adds to each of the four sizes they ask of the columns
   (CSS Grid 2, 12.5, step 1). */
static GLAY_Result column_shims(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in,
    GLAY_GridContribution * asks, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  int64_t * most = NULL;
  for (size_t i = 0; i < g->count && !most; i++) {
    if (g->items[i].shares &&
        !(most = (int64_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[0] * 8, sizeof *most))) {
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    }
  }
  if (!most) {
    return GLAY_OK;
  }
  for (int pass = 0; pass < 2; pass++) {
    size_t n = 0;
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      GLAY_GridContribution * c = it->want[0] ? &asks[n++] : NULL;
      if (!it->shares) {
        continue;
      }
      const bool last = it->shares == 2;
      const size_t column = (size_t)(last ? g->areas[i].end[0] - 1 : g->areas[i].start[0]);
      GLAY_Margin m[4]; /* percentages of zero, as the sizes it asks have them */
      memset(m, 0, sizeof m);
      if (!glay_box_anonymous(it->box)) {
        const GLAY_Result r = glay__read_margins(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box),
            &in->flow, glay_unit_zero(), &m[0], &m[1], &m[2], &m[3], in->clamped, error);
        if (r != GLAY_OK) {
          a->free_fn(a->ctx, most);
          return r;
        }
      }
      const int64_t margins = glay_unit_to_raw(glay_unit_add(m[0].value, m[1].value, in->clamped));
      /* (an item in fixed columns alone asks nothing of them, but the others are aligned with it) */
      int64_t * ask[4] = {c ? &c->minimum : NULL, c ? &c->min_content : NULL, c ? &c->max_content : NULL,
          c ? &c->floor : NULL};
      const int64_t own[4] = {it->ask[0].minimum, it->ask[0].min_content, it->ask[0].max_content, it->ask[0].floor};
      for (int k = 0; k < 4; k++) {
        const int64_t from_start =
            glay_unit_to_raw(m[0].value) + shared_baseline(in, it, own[k] > margins ? own[k] - margins : 0);
        const int64_t distance = last ? own[k] - from_start : from_start;
        int64_t * slot = &most[8 * column + 4 * (size_t)last + (size_t)k];
        if (!pass) {
          *slot = distance > *slot ? distance : *slot;
        }
        else if (ask[k]) {
          *ask[k] += *slot - distance;
        }
      }
    }
  }
  a->free_fn(a->ctx, most);
  return GLAY_OK;
}

int64_t glay__grid_column_distance(const GLAY_GridInput * in, GridItem * it, const GLAY_Fragment * f, int64_t size) {
  if (f && it->ortho) {
    it->shares_last = it->self[0].kind == GLAY_AK_LAST_BASELINE;
    it->shares = 1;
    read_column_base(in, it, f);
    it->shares = 0;
  }
  return shared_baseline(in, it, size);
}

static bool sized_by_items(const GLAY_Grid * g, int x, uint32_t t);
static void item_area(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i, int x, GLAY_Unit * from,
    GLAY_Unit * extent);

/* ---- subgrids (CSS Grid 2, #subgrids; subgrid.h) ---- */

/* Whether the first word of a computed track list is `subgrid`. */
static bool template_subgrid(const GMARK_CSS_Value * v) {
  while (v && v->kind == GMARK_CSS_VAL_LIST) {
    v = v->child_count ? &v->children[0] : NULL;
  }
  return glay__is_keyword(v, "subgrid");
}

/* Which axes of this grid the item is a subgrid in: those whose tracks its own track list says are `subgrid`, unless the
   box is made an independent formatting context (#subgrid-listing). In such an axis it is always stretched, and its
   alignment and sizes there are ignored (#subgrid-box-alignment). */
static void read_subgrid(GLAY_Grid * g, const GLAY_GridInput * in, GridItem * it) {
  const GLAY_Mode * mode = glay_box_mode(it->box);
  const GMARK_CSS_Property_Id template[2] = {in->props->grid_template_columns, in->props->grid_template_rows};
  GLAY_Containment contain;
  if (glay_box_anonymous(it->box) || it->replaced || !mode || mode->step != glay__block_step ||
      !((const GLAY_BlockModeData *)mode->ctx)->grid) {
    return;
  }
  for (int x = 0; x < 2; x++) {
    it->sub[x] = template_subgrid(computed(it->box, template[it->ortho ? 1 - x : x]));
  }
  const bool lanes = glay__grid_lanes_display(
      gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(it->box), in->props->display));
  if (lanes) {
    /* A grid lanes container's stacking axis has no track list to speak of (CSS Grid 3, #grid-lanes-track-properties). */
    const int s = glay__grid_lanes_direction(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box)).stack;
    it->sub[it->ortho ? 1 - s : s] = false;
  }
  if (!it->sub[0] && !it->sub[1]) {
    return;
  }
  glay__containment_read(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box), &contain);
  if (contain.layout || contain.paint || contain.query) {
    it->sub[0] = it->sub[1] = false;
    return;
  }
  g->mixed = true;
  for (int x = 0; x < 2; x++) {
    if (it->sub[x]) {
      it->self[x] = (GLAY_FlexAlign){GLAY_AK_NORMAL, GLAY_ALIGN_DEFAULT};
      it->stretch[x] = true;
      it->auto_margin[2 * x] = it->auto_margin[2 * x + 1] = false;
    }
  }
  if (it->sub[0]) {
    it->fit = it->has_ratio = false;
  }
  if (it->sub[1]) {
    it->baseline = it->limits_itself = false;
  }
}

/* An automatic span of a subgrid is as many tracks as its own line names make (#subgrid-span). */
static GLAY_Result subgrid_span(const GLAY_GridInput * in, const GLAY_Allocator * a, const GridItem * it, int x,
    GLAY_GridItemLines * lines, GLAY_Error * error) {
  const GMARK_CSS_Property_Id template[2] = {in->props->grid_template_columns, in->props->grid_template_rows};
  GLAY_GridLine * start = &lines->start[x], * end = &lines->end[x];
  const bool open[2] = {start->kind == GLAY_GRID_LINE_AUTO, end->kind == GLAY_GRID_LINE_AUTO};
  uint32_t listed;
  if (!it->sub[x] || !(open[0] || open[1]) || start->kind == GLAY_GRID_LINE_SPAN || end->kind == GLAY_GRID_LINE_SPAN) {
    return GLAY_OK;
  }
  const GLAY_Result r = glay__grid_line_names(a, computed(it->box, template[it->ortho ? 1 - x : x]), 0, NULL, NULL, &listed, error);
  GLAY_GridLine * at = open[1] ? end : start;
  at->kind = GLAY_GRID_LINE_SPAN;
  at->n = listed > 2 ? (int64_t)listed - 1 : 1;
  return r;
}

/* The names a subgrid's own list gives its lines. */
typedef struct LineNames {
  const GLAY_Allocator * a;
  GLAY_GridNames * names;
  int32_t line;
  uint64_t limit;
  GLAY_Result r;
  GLAY_Error * error;
} LineNames;

static bool add_line_name(void * user, const char * name, size_t length) {
  LineNames * l = (LineNames *)user;
  if (!name) {
    l->line++;
    return true;
  }
  l->r = glay__grid_names_add(l->a, l->names, name, length, l->line, l->limit, l->error);
  return l->r == GLAY_OK;
}

/* Take what the parent told into axis `x`: as many tracks as it spans, the names of its lines and areas beside the
   subgrid's own (#subgrid-line-name-inheritance, #subgrid-area-inheritance), and where its content box lies. */
static GLAY_Result read_parent(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Allocator * a, int x, GLAY_GridAxis * own,
    const GMARK_CSS_Value * list, uint64_t limit, GLAY_Error * error) {
  const GLAY_SubgridAxis * axis = &g->parent->axis[x];
  const GLAY_SubgridNames * names = axis->names;
  const int64_t low = axis->name_from, high = low + axis->span;
  LineNames named = {a, &own->lines.names, 0, limit, GLAY_OK, error};
  uint32_t listed;
  size_t bytes = 0, clipped = 0;
  GLAY_Result r = glay__grid_line_names(a, list, axis->span + 1, add_line_name, &named, &listed, error);
  if (named.r != GLAY_OK || r != GLAY_OK) {
    return named.r != GLAY_OK ? named.r : r;
  }
  g->sub[x] = true;
  /* The subgrid's own areas end where its tracks do. */
  for (size_t i = 0; i < own->lines.names.count; i++) {
    GLAY_GridName * n = &own->lines.names.at[i];
    n->line = n->line > (int32_t)axis->span ? (int32_t)axis->span : n->line;
  }
  size_t kept = 0;
  for (size_t i = 0; i < own->area_count; i++) {
    GLAY_SubgridName n = own->areas[i];
    n.end = n.end > (int32_t)axis->span ? (int32_t)axis->span : n.end;
    if (n.start < n.end) {
      own->areas[kept++] = n;
    }
  }
  own->area_count = kept;
  own->lines.explicit_tracks = axis->span;
  own->lines.fixed = true;
  own->template_tracks = 0;
  for (size_t i = 0; i < names->line_count; i++) {
    const GLAY_SubgridName * n = &names->lines[i];
    if (n->start >= low && n->start <= high &&
        (r = glay__grid_names_add(a, &own->lines.names, n->name, n->length,
             (int32_t)(axis->name_flip ? high - n->start : n->start - low), limit, error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t i = 0; i < names->area_count; i++) {
    if (names->areas[i].start < high && names->areas[i].end > low) {
      bytes += 2 * (size_t)names->areas[i].length + sizeof "-start" + sizeof "-end";
      clipped++;
    }
  }
  if (clipped) {
    GLAY_SubgridName * all = (GLAY_SubgridName *)a->calloc_fn(a->ctx, own->area_count + clipped, sizeof *all);
    char * out = g->strings[x] = (char *)a->calloc_fn(a->ctx, bytes, 1);
    if (!all || !out) {
      a->free_fn(a->ctx, all);
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
    }
    if (own->area_count) {
      memcpy(all, own->areas, own->area_count * sizeof *all);
    }
    a->free_fn(a->ctx, own->areas);
    own->areas = all;
    for (size_t i = 0; i < names->area_count; i++) {
      GLAY_SubgridName n = names->areas[i];
      if (n.start >= high || n.end <= low) {
        continue;
      }
      const int64_t from = (n.start > low ? n.start : low) - low, to = (n.end < high ? n.end : high) - low;
      n.start = (int32_t)(axis->name_flip ? axis->span - to : from);
      n.end = (int32_t)(axis->name_flip ? axis->span - from : to);
      own->areas[own->area_count++] = n;
      for (int end = 0; end < 2; end++) {
        const char * suffix = end ? "-end" : "-start";
        const size_t m = strlen(suffix);
        memcpy(out, n.name, n.length);
        memcpy(out + n.length, suffix, m);
        if ((r = glay__grid_names_add(a, &own->lines.names, out, n.length + m, end ? n.end : n.start, limit, error)) != GLAY_OK) {
          return r;
        }
        own->lines.names.at[own->lines.names.count - 1].implicit = true;
        out += n.length + m;
      }
    }
  }
  glay__grid_names_sort(&own->lines.names);
  g->lead[x] = glay_unit_to_raw(glay_unit_add(in->margin[2 * x], in->edge[2 * x], in->clamped));
  g->tail[x] = glay_unit_to_raw(glay_unit_add(in->margin[2 * x + 1], in->edge[2 * x + 1], in->clamped));
  if (axis->tracks->sized) {
    g->origin[x] = axis->area_at + g->lead[x];
    g->room[x] = axis->area_size - g->lead[x] - g->tail[x];
    g->room[x] = g->room[x] > 0 ? g->room[x] : 0;
  }
  return GLAY_OK;
}

/* A baseline's distance in an area `extent` wide, from those of the item's min-content and max-content sizes. */
static int64_t used_base(int64_t base_min, int64_t base_max, int64_t least, int64_t most, int64_t extent) {
  if (most <= least || extent >= most) {
    return base_max;
  }
  return extent <= least ? base_min
                         : base_min + (int64_t)((double)(base_max - base_min) * (double)(extent - least) / (double)(most - least));
}

/* What item `i`'s own items ask along axis `x`, entry `k`, in this grid's lines. */
static GLAY_SubgridAsk asked_of(const GLAY_Grid * g, size_t i, int x, size_t k) {
  GLAY_SubgridAsk e = g->items[i].asks[x]->at[k];
  const uint32_t start = (uint32_t)g->areas[i].start[x], end = (uint32_t)g->areas[i].end[x];
  if (g->items[i].self_flipped[x]) {
    e.start = end - e.start - e.span;
    e.group = e.group ? (uint8_t)(3 - e.group) : 0;
    e.edges = (uint8_t)((e.edges & 1) << 1 | e.edges >> 1);
  }
  else {
    e.start += start;
  }
  return e;
}

static size_t asks_count(const GLAY_Grid * g, size_t i, int x) {
  return g->items[i].sub[x] && g->items[i].asks[x] ? g->items[i].asks[x]->count : 0;
}

size_t glay__grid_sub_asks(const GLAY_Grid * g, size_t i, int x) {
  return asks_count(g, i, x);
}

GLAY_SubgridAsk glay__grid_sub_ask(const GLAY_Grid * g, size_t i, int x, size_t k) {
  return asked_of(g, i, x, k);
}

/* The baseline distances that other grids' items set for the groups of axis `x`'s tracks: `most[8 * track + 4 * end + k]`
   for the sizes of GLAY_SubgridAsk::ask. In a subgrid whose tracks are given the root grid has found them; otherwise they
   are those of the items of this grid's own subgrids, once the tracks are sized (`placed`) at their used sizes. */
void glay__grid_seed_groups(const GLAY_Grid * g, int x, bool placed, int64_t * most) {
  if (given(g, x)) {
    const GLAY_SubgridAxis * axis = &g->parent->axis[x];
    for (uint32_t t = 0; t < axis->span; t++) {
      int64_t start, end, unused;
      glay__subgrid_line(axis, t, &start, &unused);
      glay__subgrid_line(axis, t + 1, &unused, &end);
      /* From the edges of this grid's own areas. */
      const int64_t moved[2] = {g->origin[x] + glay_unit_to_raw(g->edge[x][2 * t]) - start,
          end - g->origin[x] - glay_unit_to_raw(g->edge[x][2 * t + 3])};
      for (int side = 0; side < 2; side++) {
        for (int k = 0; k < 4; k++) {
          most[8 * (size_t)t + 4 * (size_t)side + (size_t)k] = glay__subgrid_most(axis, t, side) - moved[side];
        }
      }
    }
    return;
  }
  for (size_t i = 0; g->mixed && i < g->count; i++) {
    for (size_t j = 0; j < asks_count(g, i, x); j++) {
      const GLAY_SubgridAsk e = asked_of(g, i, x, j);
      if (!e.group) {
        continue;
      }
      const uint32_t last = e.start + e.span - 1;
      int64_t * slot = &most[8 * (size_t)(e.group == 2 ? last : e.start) + 4 * (size_t)(e.group == 2)];
      const int64_t extent = placed ? glay_unit_to_raw(g->start[x][last]) + glay_unit_to_raw(g->size[x][last]) -
                                          glay_unit_to_raw(g->start[x][e.start])
                                    : 0;
      const int64_t used = used_base(e.base[1], e.base[2], e.base[1] + e.ask[1], e.base[2] + e.ask[2], extent);
      for (int k = 0; k < 4; k++) {
        const int64_t distance = placed ? used : e.base[k];
        slot[k] = distance > slot[k] ? distance : slot[k];
      }
    }
  }
}

/* An item's margins along an axis as its contribution there counts them, percentages of zero. */
static GLAY_Result zero_margins(const GLAY_GridInput * in, const GridItem * it, GLAY_Margin m[4], GLAY_Error * error) {
  memset(m, 0, 4 * sizeof *m);
  return glay_box_anonymous(it->box)
             ? GLAY_OK
             : glay__read_margins(in->props, (const GMARK_CSS_Computed_Style *)glay_box_style(it->box), &in->flow,
                   glay_unit_zero(), &m[0], &m[1], &m[2], &m[3], in->clamped, error);
}

/* The distances of a column-aligned item's baseline to its group's edge, for each of the sizes it asks (`own`). */
static GLAY_Result column_bases(const GLAY_GridInput * in, const GridItem * it, const int64_t own[4], int64_t out[4],
    GLAY_Error * error) {
  GLAY_Margin m[4];
  const GLAY_Result r = zero_margins(in, it, m, error);
  const int64_t margins = glay_unit_to_raw(glay_unit_add(m[0].value, m[1].value, in->clamped));
  for (int k = 0; r == GLAY_OK && k < 4; k++) {
    const int64_t from_start =
        glay_unit_to_raw(m[0].value) + shared_baseline(in, it, own[k] > margins ? own[k] - margins : 0);
    out[k] = it->shares == 2 ? own[k] - from_start : from_start;
  }
  return r;
}

/* What the item itself asks along axis `x`, as a subgrid hands it up. */
static GLAY_Result own_ask(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i, int x, GLAY_SubgridAsk * out,
    GLAY_Error * error) {
  const GridItem * it = &g->items[i];
  const GLAY_GridContribution * c = &it->ask[x];
  GLAY_Result r = GLAY_OK;
  memset(out, 0, sizeof *out);
  out->start = (uint32_t)g->areas[i].start[x];
  out->span = (uint32_t)(g->areas[i].end[x] - g->areas[i].start[x]);
  out->ask[0] = c->minimum;
  out->ask[1] = c->min_content;
  out->ask[2] = c->max_content;
  out->ask[3] = c->automatic ? c->floor : c->minimum;
  if (!x && it->shares) {
    out->group = it->shares;
    r = column_bases(in, it, out->ask, out->base, error);
  }
  else if (x && (it->baseline || it->content_share)) {
    const int64_t * from = glay__grid_baseline_group(it) ? it->base_end : it->base_start;
    out->group = (uint8_t)(1 + glay__grid_baseline_group(it));
    out->base[0] = out->base[1] = out->base[3] = from[0];
    out->base[2] = from[1];
  }
  for (int k = 0; out->group && k < 4; k++) {
    out->ask[k] -= out->base[k];
  }
  return r;
}

/* The answer to the parent's question: what the items ask of its tracks along axis `x` (#subgrid-item-contribution). */
static GLAY_Result answer_parent(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_SubgridAsk * all = NULL;
  uint64_t weight = 0;
  size_t n = 0, total = 0;
  GLAY_Result r = GLAY_OK;
  const uint32_t tracks = g->extent.tracks[x];
  const uint64_t limit = glay_step_limits(step)->max_grid_cells / 4;
  for (size_t i = 0; i < g->count; i++) {
    /* An item of a grid lanes subgrid with no definite place is asked for in every track it could take
       (CSS Grid 3, #track-sizing-subgrid). */
    total += (g->items[i].sub[x] ? asks_count(g, i, x) : 1) * (g->lanes && g->items[i].lane_auto ? tracks : 1);
    if (total > limit) {
      return grid_fail(error, GLAY_ERR_LIMIT, "A subgrid's items have more places than the limit on grid cells", "max_grid_cells");
    }
  }
  if (total && !(all = (GLAY_SubgridAsk *)a->calloc_fn(a->ctx, total, sizeof *all))) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory answering for a subgrid", NULL);
  }
  for (size_t i = 0; r == GLAY_OK && i < g->count; i++) {
    const size_t from = n;
    if (!g->items[i].sub[x]) {
      r = own_ask(g, in, i, x, &all[n++], error);
    }
    else {
      for (size_t k = 0; k < asks_count(g, i, x); k++) {
        all[n++] = asked_of(g, i, x, k);
      }
      weight += g->items[i].asks[x] ? g->items[i].asks[x]->weight : 0;
    }
    if (g->lanes && g->items[i].lane_auto) {
      const size_t own = n - from;
      /* What such a subgrid holds may go to every track (CSS Grid 3, #track-sizing-subgrid: "the largest
         margin/border/padding contribution of each edge at which it could hypothetically be placed"), so it takes what both
         of these edges do, as Chromium and web-platform-tests have it. */
      for (size_t k = 0; g->items[i].sub[x] && k < own; k++) {
        all[from + k].both = !all[from + k].edges;
      }
      for (uint32_t t = 1; t < tracks; t++) {
        for (size_t k = 0; k < own; k++) {
          GLAY_SubgridAsk e = all[from + k];
          if (e.start + e.span + t <= tracks) {
            e.start += t;
            all[n++] = e;
          }
        }
      }
    }
  }
  if (r == GLAY_OK) {
    glay__subgrid_asks_unref(g->answer);
    g->answer = NULL;
    r = glay__subgrid_asks_create(a, all, n, weight, &g->parent->axis[x], g->lead[x], g->tail[x], glay_unit_to_raw(g->gap[x]),
        limit, &g->answer, error);
  }
  a->free_fn(a->ctx, all);
  return r;
}

/* The names of axis `x` for the subgrids in it. */
static GLAY_Result tell_names(GLAY_Grid * g, const GLAY_Allocator * a, int x, GLAY_Error * error) {
  const GLAY_GridNames * from = &g->axis[x].lines.names;
  size_t n = 0;
  if (g->names[x]) {
    return GLAY_OK;
  }
  GLAY_SubgridName * lines = NULL;
  if (from->count && !(lines = (GLAY_SubgridName *)a->calloc_fn(a->ctx, from->count, sizeof *lines))) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
  }
  for (size_t i = 0; i < from->count; i++) {
    if (!from->at[i].implicit) {
      lines[n++] = (GLAY_SubgridName){from->at[i].name, from->at[i].length, from->at[i].line, from->at[i].line};
    }
  }
  g->names[x] = glay__subgrid_names_create(a, lines, n, g->axis[x].areas, g->axis[x].area_count);
  a->free_fn(a->ctx, lines);
  return g->names[x] ? GLAY_OK : grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
}

/* The tracks of a standalone axis for the subgrids in it, `sized` or only what is known of them before. */
static GLAY_Result tell_tracks(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x, bool sized,
    GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const uint32_t n = g->extent.tracks[x];
  int64_t * most = NULL;
  if (g->made[x][sized]) {
    return GLAY_OK;
  }
  /* Which tracks their items size does not change over the layout, whatever is resolved since. */
  GLAY_Result r = sized ? tell_tracks(g, step, in, x, false, error) : GLAY_OK;
  if (r != GLAY_OK) {
    return r;
  }
  GLAY_SubgridTracks * t = glay__subgrid_tracks_create(a, n);
  if (!t || (sized && n && !(most = (int64_t *)a->calloc_fn(a->ctx, (size_t)n * 8, sizeof *most)))) {
    glay__subgrid_tracks_unref(t);
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
  }
  t->sized = sized;
  for (uint32_t i = 0; i < n; i++) {
    const GLAY_GridTrack * track = &g->tracks[x][i];
    if (x && sized) {
      GLAY_Unit start, end;
      t->track[i].grows = glay__grid_row(g, i, in->content_block->kind == GLAY_SIZE_DEFINITE, &start, &end);
    }
    t->track[i].intrinsic = sized ? g->made[x][0]->track[i].intrinsic : sized_by_items(g, x, i);
    t->track[i].fixed = sized                                                         ? glay_unit_to_raw(g->size[x][i])
                        : track->max_kind == GLAY_BREADTH_LENGTH && !track->fit_content ? (track->max > track->min ? track->max : track->min)
                                                                                        : -1;
  }
  for (uint32_t i = 0; sized && i <= n; i++) {
    t->track[i].start = glay_unit_to_raw(g->edge[x][2 * i]);
    t->track[i].end = glay_unit_to_raw(g->edge[x][2 * i + 1]);
  }
  if (most) {
    glay__grid_seed_groups(g, x, true, most);
    for (uint32_t i = 0; i < n; i++) {
      t->track[i].most[0] = most[8 * (size_t)i];
      t->track[i].most[1] = most[8 * (size_t)i + 4];
    }
    a->free_fn(a->ctx, most);
    for (size_t i = 0; i < g->count; i++) {
      GLAY_SubgridAsk e;
      if (g->items[i].sub[x] || !(x ? g->items[i].baseline || g->items[i].content_share : g->items[i].shares != 0)) {
        continue;
      }
      if ((r = own_ask(g, in, i, x, &e, error)) != GLAY_OK) {
        glay__subgrid_tracks_unref(t);
        return r;
      }
      GLAY_Unit from, extent;
      item_area(g, in, i, x, &from, &extent);
      const int64_t distance =
          used_base(e.base[1], e.base[2], e.base[1] + e.ask[1], e.base[2] + e.ask[2], glay_unit_to_raw(extent));
      int64_t * slot = &t->track[e.group == 2 ? e.start + e.span - 1 : e.start].most[e.group == 2];
      *slot = distance > *slot ? distance : *slot;
    }
  }
  /* Column lanes: what the items of each column set, once they are placed (glay__grid_lanes_baselines()). */
  for (uint32_t i = 0; sized && !x && g->lane_most && i < n; i++) {
    t->track[i].most[0] = g->lane_most[2 * (size_t)i];
    t->track[i].most[1] = g->lane_most[2 * (size_t)i + 1];
  }
  g->made[x][sized] = t;
  return GLAY_OK;
}

/* The axis was sized anew. */
static void retell(GLAY_Grid * g, int x) {
  glay__subgrid_tracks_unref(g->made[x][1]);
  g->made[x][1] = NULL;
}

/* Tell item `i`, which is a subgrid, of the tracks it spans, in the space it is about to be asked with; `collect` is the
   axis its items' contributions are asked along, or -1. */
static GLAY_Result tell(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, size_t i, int collect,
    GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const uint64_t limit = glay_step_limits(step)->max_grid_cells / 16;
  GridItem * it = &g->items[i];
  GLAY_Result r = GLAY_OK;
  if (!it->sub[0] && !it->sub[1]) {
    return GLAY_OK;
  }
  GLAY_Subgrid * s = (GLAY_Subgrid *)a->calloc_fn(a->ctx, 1, sizeof *s);
  if (!s) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
  }
  gcu_atomic_size_init(&s->refs, 1);
  s->allocator = a;
  s->weight = 1 + (g->parent ? g->parent->weight : 0);
  for (int x = 0; x < 2 && r == GLAY_OK; x++) {
    if (!it->sub[x]) {
      continue;
    }
    GLAY_SubgridAxis * axis = &s->axis[it->ortho ? 1 - x : x];
    const bool sized = x ? g->phase == GRID_RECHECK || g->phase == GRID_LAYOUT || g->rows_first : g->phase != GRID_COLUMNS;
    const bool flip = it->self_flipped[x];
    const uint32_t start = (uint32_t)g->areas[i].start[x], end = (uint32_t)g->areas[i].end[x];
    axis->subgridded = true;
    axis->collect = x == collect;
    axis->span = end - start;
    axis->gap = glay_unit_to_raw(g->gap[x]);
    axis->root_gap = !g->sub[x] || (!g->gap_value[x] && g->parent->axis[x].root_gap);
    /* "auto-placed subgrids don't inherit any line names from their parent grid" (CSS Grid 3, #subgrids) */
    const bool unnamed = g->lanes && it->lane_auto;
    if ((r = tell_names(g, a, x, error)) != GLAY_OK ||
        (!g->sub[x] && (r = tell_tracks(g, step, in, x, sized, error)) != GLAY_OK)) {
      break;
    }
    axis->names = unnamed ? glay__subgrid_names_create(a, NULL, 0, NULL, 0) : glay__subgrid_names_ref(g->names[x]);
    if (!axis->names) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a subgrid out", NULL);
      break;
    }
    axis->name_from = (int32_t)((int64_t)start - g->extent.before[x]);
    axis->name_flip = flip;
    int64_t origin = 0;
    if (g->sub[x]) {
      const GLAY_SubgridAxis * above = &g->parent->axis[x];
      axis->tracks = glay__subgrid_tracks_ref(above->tracks);
      axis->root_from = above->root_flip ? above->root_from + above->span - end : above->root_from + start;
      axis->root_flip = above->root_flip != flip;
      origin = g->origin[x];
    }
    else {
      axis->tracks = glay__subgrid_tracks_ref(g->made[x][sized]);
      axis->root_from = start;
      axis->root_flip = flip;
    }
    if (axis->tracks->sized) {
      GLAY_Unit from, extent;
      item_area(g, in, i, x, &from, &extent);
      axis->area_size = glay_unit_to_raw(extent);
      axis->area_at = origin + glay_unit_to_raw(from);
      axis->area_at = flip ? -(axis->area_at + axis->area_size) : axis->area_at;
    }
    s->weight += axis->span + axis->names->line_count + axis->names->area_count;
  }
  if (r == GLAY_OK && s->weight > limit) {
    r = grid_fail(error, GLAY_ERR_LIMIT, "Subgrids nest over more tracks and names than the cell limit allows", "max_grid_cells");
  }
  if (r != GLAY_OK) {
    glay__subgrid_unref(s);
    return r;
  }
  glay__subgrid_unref(it->told);
  it->told = s;
  g->space.subgrid = s;
  return GLAY_OK;
}

/* A subgrid's answer along axis `x`; false in `*same` where it is not what it was. */
static void take_asks(GridItem * it, int x, GLAY_SubgridAsks * asks, bool * same) {
  *same = glay__subgrid_asks_equal(it->asks[x], asks);
  glay__subgrid_asks_ref(asks);
  glay__subgrid_asks_unref(it->asks[x]);
  it->asks[x] = asks;
}

/* Size axis `x` where an item is a subgrid in it, whose own items count as this grid's (#subgrid-item-contribution). */
static GLAY_Result size_mixed(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x,
    const GLAY_GridSpace * space, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  int64_t * most = NULL;
  size_t total = 0, n = 0;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < g->count; i++) {
    total += g->items[i].want[x] ? (g->items[i].sub[x] ? asks_count(g, i, x) : 1) : 0;
  }
  GLAY_GridContribution * all = NULL;
  if (g->extent.tracks[x] && !(most = (int64_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[x] * 8, sizeof *most))) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  if (total && !(all = (GLAY_GridContribution *)a->calloc_fn(a->ctx, total, sizeof *all))) {
    r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  if (r == GLAY_OK && most) {
    glay__grid_seed_groups(g, x, false, most);
  }
  for (int pass = 0; pass < 2 && r == GLAY_OK; pass++) {
    for (size_t i = 0; r == GLAY_OK && i < g->count; i++) {
      const GridItem * it = &g->items[i];
      const bool grouped = x ? it->baseline || it->content_share : it->shares != 0;
      if (!pass ? it->sub[x] || !grouped : !it->want[x]) {
        continue;
      }
      const size_t count = it->sub[x] ? asks_count(g, i, x) : 1;
      for (size_t k = 0; r == GLAY_OK && k < count; k++) {
        GLAY_SubgridAsk e;
        if (it->sub[x]) {
          e = asked_of(g, i, x, k);
        }
        else if ((r = own_ask(g, in, i, x, &e, error)) != GLAY_OK) {
          break;
        }
        int64_t * slot = &most[8 * (size_t)(e.group == 2 ? e.start + e.span - 1 : e.start) + 4 * (size_t)(e.group == 2)];
        for (int j = 0; e.group && j < 4; j++) {
          if (!pass) {
            slot[j] = e.base[j] > slot[j] ? e.base[j] : slot[j];
          }
          else {
            e.ask[j] += slot[j];
          }
        }
        if (pass) {
          GLAY_GridContribution * c = &all[n++];
          c->start = e.start;
          c->span = e.span;
          c->minimum = e.ask[0];
          c->min_content = e.ask[1];
          c->max_content = e.ask[2];
          c->floor = e.ask[3];
          c->automatic = true;
          c->edge = e.edges != 0;
        }
      }
    }
  }
  if (r == GLAY_OK) {
    r = glay__grid_size_tracks(a, g->tracks[x], g->extent.tracks[x], all, n, space, glay_step_limits(step)->max_grid_cells / 4,
        error);
  }
  a->free_fn(a->ctx, most);
  a->free_fn(a->ctx, all);
  return r;
}

/* Size axis `x`'s tracks from what its items ask. */
static GLAY_Result size_axis(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x,
    const GLAY_GridSpace * space, GLAY_Error * error) {
  size_t n = 0;
  if (g->lanes) {
    return glay__grid_lanes_size(g, step, in, x, space, error);
  }
  if (g->mixed) {
    return size_mixed(g, step, in, x, space, error);
  }
  for (size_t i = 0; i < g->count; i++) {
    if (g->items[i].want[x]) {
      GLAY_GridContribution * c = &g->contributions[n++];
      *c = g->items[i].ask[x];
      c->start = (uint32_t)g->areas[i].start[x];
      c->span = (uint32_t)(g->areas[i].end[x] - g->areas[i].start[x]);
      if (x && g->items[i].baseline) {
        c->minimum += g->items[i].shim[0];
        c->min_content += g->items[i].shim[0];
        c->max_content += g->items[i].shim[1];
        c->floor += g->items[i].shim[0];
      }
    }
  }
  if (!x) {
    const GLAY_Result r = column_shims(g, step, in, g->contributions, error);
    if (r != GLAY_OK) {
      return r;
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

static const GLAY_Box * next_item(const GLAY_GridInput * in, const GLAY_Box * b) {
  /* A fieldset's rendered legend is no item of its grid (HTML, 15.3.13). */
  while (b && (glay__box_out_of_flow(b) != GLAY_IN_FLOW || glay__box_legend(b) || (in->wrapped && glay__wrap_items_skip(in->wrapped, b)))) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

static const GLAY_Box * first_item(const GLAY_GridInput * in) {
  return in->no_items ? NULL : next_item(in, glay_box_first_child(in->box));
}

/* Whether what `left` names is the start side of axis `x` (1), its end side (-1) or neither (0). */
static int line_left(const GLAY_GridInput * in, int x) {
  if (!x) {
    return in->flow.direction == GMARK_CSS_DIRECTION_RTL ? -1 : 1; /* the line-left side */
  }
  return gmark_css_flow_axis(&in->flow, false) == GMARK_CSS_AXIS_HORIZONTAL
             ? (glay__flow_start_side(&in->flow, true) == 0 ? 1 : -1)
             : 0;
}

/* An item whose content takes part in baseline alignment with its row's, or an orthogonal item's with its column's (CSS Box
   Alignment 3, 9.3): one with `align-content: baseline` whose self-alignment keeps the edge it aligns from at its area's.
   0 for none, 1 first, 2 last. */
static int content_baseline(const GLAY_GridInput * in, const GridItem * it) {
  if (glay_box_anonymous(it->box) || it->replaced || it->sub[!it->ortho]) {
    return 0;
  }
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_AlignKind content = glay__align_read(gmark_css_computed_root(style, in->props->align_content)).kind;
  const bool last = content == GLAY_AK_LAST_BASELINE;
  if (!last && content != GLAY_AK_BASELINE) {
    return 0;
  }
  const int x = !it->ortho; /* its block axis, in the container's */
  const bool at_end = last != it->self_flipped[x];
  if (it->auto_margin[2 * x] || it->auto_margin[2 * x + 1]) {
    /* An `auto` margin on the other side alone holds the edge where it is. */
    return !it->auto_margin[2 * x + at_end] ? 1 + last : 0;
  }
  const GLAY_AlignKind self = it->self[x].kind;
  if (self == GLAY_AK_NORMAL || self == GLAY_AK_STRETCH || self == GLAY_AK_AUTO) {
    return 1 + last;
  }
  const GLAY_AlignAxis axis = {false, line_left(in, x), it->self_flipped[x]};
  bool safe;
  return glay__align_where(&it->self[x], &axis, &safe) == (at_end ? GLAY_AT_END : GLAY_AT_START) ? 1 + last : 0;
}

/* The container's content alignment, and what `left` and `right` name in each axis. */
static void read_content_align(GLAY_Grid * g, const GLAY_GridInput * in, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[2] = {in->props->justify_content, in->props->align_content};
  for (int x = 0; x < 2; x++) {
    g->content_align[x] = glay__align_read(gmark_css_computed_root(style, ids[x]));
    if (g->content_align[x].kind == GLAY_AK_LAST_BASELINE) {
      g->content_align[x].kind = GLAY_AK_START; /* (`safe end` by the text; not so in either pinned browser) */
    }
  }
  g->left[0] = line_left(in, 0);
  g->left[1] = line_left(in, 1);
}

/* How an item sits in its area: its own alignment, `auto` being the container's `justify-items` or `align-items` (an
   anonymous item's is always that), and whether its inline size is found from its content. */
static GLAY_Result read_self_align(const GLAY_GridInput * in, GridItem * it, GLAY_Error * error) {
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * parent = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const GMARK_CSS_Computed_Style * style =
      glay_box_anonymous(it->box) ? NULL : (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GMARK_CSS_Property_Id self[2] = {p->justify_self, p->align_self}, items[2] = {p->justify_items, p->align_items};
  for (int x = 0; x < 2; x++) {
    GLAY_FlexAlign a = {GLAY_AK_AUTO, GLAY_ALIGN_DEFAULT};
    if (style) {
      a = glay__align_read(gmark_css_computed_root(style, self[x]));
    }
    if (a.kind == GLAY_AK_AUTO) {
      a = glay__align_read(gmark_css_computed_root(parent, items[x]));
    }
    it->self[x] = a;
    it->stretch[x] = a.kind == GLAY_AK_NORMAL || a.kind == GLAY_AK_STRETCH || a.kind == GLAY_AK_AUTO;
  }
  it->fit = !it->stretch[0];
  if (!style) {
    return GLAY_OK;
  }
  const GLAY_BoxReplaced * rep = glay__box_replaced(it->box);
  if (rep) {
    /* `normal` sizes a replaced item as a block-level box. CSS Grid 2, #grid-item-sizing, makes it `stretch` in an axis
       in which the item has neither a natural size nor an aspect ratio; browsers do not, and an <svg> with no size keeps
       its default 300 by 150 (documentation/design.md, "Grid: what is built"). */
    it->replaced = true;
    for (int x = 0; x < 2; x++) {
      it->stretch[x] = it->stretch[x] && it->self[x].kind != GLAY_AK_NORMAL;
    }
  }
  GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  it->ortho = gmark_css_flow_axis(&own, true) != gmark_css_flow_axis(&in->flow, true);
  if (!rep && (it->has_ratio = glay__aspect_ratio(p, style, &in->flow, &it->ratio, &it->ratio_border))) {
    /* `normal` sizes such a box as a block is sized: its own inline size fills the area and its block size follows its
       ratio. */
    it->stretch[!it->ortho] = it->self[!it->ortho].kind == GLAY_AK_STRETCH;
  }
  /* An orthogonal item's side along one of the container's axes is its own along the other. */
  for (int x = 0; x < 2; x++) {
    it->self_flipped[x] = glay__flow_start_side(&own, (x == 1) != it->ortho) != glay__flow_start_side(&in->flow, x == 1);
  }
  it->flipped = !it->ortho && it->self_flipped[1];
  it->baseline_last = it->self[1].kind == GLAY_AK_LAST_BASELINE;
  it->baseline = it->baseline_last || it->self[1].kind == GLAY_AK_BASELINE;
  {
    GLAY_Margin m[4];
    const GLAY_Result r = glay__read_margins(p, style, &in->flow, glay_unit_zero(), &m[0], &m[1], &m[2], &m[3],
        in->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    for (int k = 0; k < 4; k++) {
      it->auto_margin[k] = m[k].is_auto;
    }
    it->fit = !it->replaced && (it->fit || it->auto_margin[0] || it->auto_margin[1]);
  }
  for (int which = 0; which < 3; which++) {
    GLAY_SizeValue sv;
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, true, which), &sv, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (!it->replaced && sv.kind != GLAY_SV_AUTO && sv.kind != GLAY_SV_NONE && sv.kind != GLAY_SV_LENGTH) {
      it->fit = true;
    }
  }
  it->table = glay__table_wrapper(it->box);
  it->fit = it->fit || (it->table && !it->ortho); /* (never narrower than its cells need) */
  /* The content's size is the floor under a width the ratio gives. */
  it->fit = it->fit || (it->has_ratio && !(it->ortho && it->stretch[0]));
  for (int which = 1; which < 3; which++) {
    GLAY_SizeValue sv;
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, which), &sv, error);
    if (r != GLAY_OK) {
      return r;
    }
    it->capped = it->capped || (which == 2 && sv.kind != GLAY_SV_NONE);
    it->limits_itself = it->limits_itself || (!it->ortho && !it->replaced &&
                                                 (sv.calc || (sv.kind != GLAY_SV_AUTO && sv.kind != GLAY_SV_NONE &&
                                                                 sv.kind != GLAY_SV_LENGTH && sv.kind != GLAY_SV_STRETCH)));
  }
  const bool aligned[2] = {it->self[0].kind == GLAY_AK_BASELINE || it->self[0].kind == GLAY_AK_LAST_BASELINE,
      it->baseline || content_baseline(in, it)};
  it->percent_inline = aligned[0] && glay__inline_padding_needs_basis(p, style, &in->flow);
  for (int which = 0; which < 6; which++) {
    GLAY_SizeValue sv;
    GLAY_Unit v;
    bool resolved = true, * percent = which < 3 ? &it->percent_inline : &it->percent_block;
    if (!aligned[which / 3]) {
      continue;
    }
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, which < 3, which % 3), &sv, error);
    if (r == GLAY_OK && sv.kind == GLAY_SV_LENGTH && !sv.calc) {
      r = glay__grid_length(in, sv.value, NULL, sv.zoom, &v, &resolved, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    *percent = *percent || !resolved || sv.calc || sv.kind == GLAY_SV_STRETCH;
  }
  it->baseline = it->baseline && !it->auto_margin[2] && !it->auto_margin[3];
  return GLAY_OK;
}

/* Whether track `t` counts as intrinsically sized for a baseline cycle. */
static bool sized_by_items(const GLAY_Grid * g, int x, uint32_t t) {
  const GLAY_GridTrack * track = &g->tracks[x][t];
  if (g->sub[x]) {
    return glay__subgrid_track(&g->parent->axis[x], t)->intrinsic;
  }
  return !track->collapsed && (track->min_kind != GLAY_BREADTH_LENGTH || track->fit_content || track->max_kind != GLAY_BREADTH_LENGTH);
}

/* CSS Grid 2, #row-align and #column-align: an item whose size along axis `x` depends on a track whose size depends on the
   items takes no part in baseline alignment there, and has its fallback alignment. Both pinned browsers align one that has a
   baseline of its own all the same, which base_distances() and read_column_base() see once it is laid out; and they take
   flexible tracks as such whether or not the container has a definite size. Read once, with the axis's sizing functions
   resolved. */
static GLAY_Result baseline_cycles(GLAY_Grid * g, GLAY_ModeStep * step, int x, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const uint32_t n = g->extent.tracks[x];
  uint32_t * before = (uint32_t *)a->calloc_fn(a->ctx, (size_t)n + 1, sizeof *before);
  if (!before) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  for (uint32_t t = 0; t < n; t++) {
    before[t + 1] = before[t] + sized_by_items(g, x, t);
  }
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    if (!(x ? it->percent_block : it->percent_inline) || before[g->areas[i].end[x]] == before[g->areas[i].start[x]]) {
      continue;
    }
    /* (an item whose block axis is not `x` has no baseline there) */
    if (!x) {
      it->cyclic_inline = true;
      it->shares = it->ortho ? it->shares : 0;
    }
    else {
      it->cyclic_block = true;
      it->baseline = it->baseline && !it->ortho;
      it->content_share = 0;
    }
  }
  a->free_fn(a->ctx, before);
  return GLAY_OK;
}

/* Whether an item that takes part in its row's baseline alignment, itself or by its content, does so by its last one. */
static bool by_last(const GridItem * it) {
  return it->content_share ? it->content_share == 2 : it->baseline_last;
}

/* An item's baselines from its border box's block-start edge; a scroll container's held to its border box. */
static GLAY_Baselines item_baselines(const GLAY_GridInput * in, const GridItem * it, const GLAY_Fragment * f) {
  GLAY_Baselines b = glay_fragment_baselines(f);
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  if (it->ortho) {
    /* Its baselines lie along the container's inline axis: it has none in the block axis (CSS Box Alignment 3, 9.1). */
    memset(&b, 0, sizeof b);
    return b;
  }
  if (!glay_box_anonymous(it->box) && glay__scroll_overflow(in->props, style, &in->flow, false)) {
    const GLAY_Unit size = glay_fragment_size_in(f, &in->flow).block_size;
    b.first = glay_unit_min_of(glay_unit_max_of(b.first, glay_unit_zero()), size);
    b.last = glay_unit_min_of(glay_unit_max_of(b.last, glay_unit_zero()), size);
  }
  return b;
}

/* The distances from a baseline-aligned item's baseline to its margin box's start and end edges in the block axis (CSS
   Box Alignment 3, 9.1: one is synthesized from the border box where it has none), for a border box `size` high whose
   baselines are `b`. */
static void base_distance(const GLAY_GridInput * in, GridItem * it, GLAY_Unit size, const GLAY_Baselines * b, int k) {
  const bool last = by_last(it), has = last ? b->has_last : b->has_first;
  const GLAY_Unit own = has ? (last ? b->last : b->first)
                            : glay__synthesized_item_baseline(&in->flow, size, in->clamped);
  const GLAY_Unit from_start =
      glay_unit_add(it->margin[2], it->flipped ? glay_unit_sub(size, own, in->clamped) : own, in->clamped);
  const GLAY_Unit outer =
      glay_unit_add(size, glay_unit_add(it->margin[2], it->margin[3], in->clamped), in->clamped);
  it->base_start[k] = glay_unit_to_raw(from_start);
  it->base_end[k] = glay_unit_to_raw(glay_unit_sub(outer, from_start, in->clamped));
}

static void base_distances(const GLAY_GridInput * in, GridItem * it, const GLAY_Fragment * f) {
  const GLAY_Unit size = glay_fragment_size_in(f, &in->flow).block_size;
  const GLAY_Baselines b = item_baselines(in, it, f);
  if (it->cyclic_block && it->baseline && !(by_last(it) ? b.has_last : b.has_first)) {
    it->baseline = false; /* a baseline synthesized from a size that depends on the rows: its fallback alignment */
    return;
  }
  for (int k = 0; k < 2; k++) {
    base_distance(in, it, size, &b, k);
  }
}

/* The baseline-sharing group of an item (CSS Box Alignment 3, 9.2): 0 is flush with the start of its first row, 1 with
   the end of its last. */
int glay__grid_baseline_group(const GridItem * it) {
  return by_last(it) != it->flipped;
}

/* What aligning each baseline-aligned item with its group adds on the group's flush side (CSS Grid 2, 12.5, step 1). */
static GLAY_Result baseline_shims(GLAY_Grid * g, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const size_t lines = (size_t)g->extent.tracks[1] + 1;
  int64_t * most;
  bool any = false;
  for (size_t i = 0; i < g->count && !any; i++) {
    any = g->items[i].baseline || g->items[i].content_share;
  }
  if (!any) {
    return GLAY_OK;
  }
  if (!(most = (int64_t *)a->calloc_fn(a->ctx, 4 * lines, sizeof *most))) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  if (g->mixed || given(g, 1)) {
    /* The groups of the items of its subgrids, or of the grid it is a subgrid of. */
    int64_t * seeds = (int64_t *)a->calloc_fn(a->ctx, 8 * lines, sizeof *seeds);
    if (!seeds) {
      a->free_fn(a->ctx, most);
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    }
    glay__grid_seed_groups(g, 1, g->phase == GRID_LAYOUT, seeds);
    for (size_t t = 0; t + 1 < lines; t++) {
      for (size_t c = 0; c < 2; c++) {
        most[4 * t + c] = seeds[8 * t + 1 + c];
        most[4 * (t + 1) + 2 + c] = seeds[8 * t + 5 + c];
      }
    }
    a->free_fn(a->ctx, seeds);
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      if (!it->baseline && !it->content_share) {
        continue;
      }
      const int k = glay__grid_baseline_group(it);
      const size_t line = (size_t)(k ? g->areas[i].end[1] : g->areas[i].start[1]);
      for (int c = 0; c < 2; c++) {
        const int64_t distance = k ? it->base_end[c] : it->base_start[c];
        int64_t * slot = &most[4 * line + 2 * (size_t)k + (size_t)c];
        if (!pass) {
          *slot = distance > *slot ? distance : *slot;
        }
        else {
          it->shim[c] = *slot - distance;
        }
      }
    }
  }
  a->free_fn(a->ctx, most);
  return GLAY_OK;
}

/* The block size an item's inline size is found against before the rows are sized (CSS Grid 2, 12.1, step 1): its rows'
   sizes where every one of them has a definite maximum, else infinite, which is not definite here. "If both the grid
   container and all tracks have definite sizes, also apply align-content to find the final effective size of any gaps
   spanned by such items." */
/* Whether the rows are a grid lanes container's stacking axis, whose one track says nothing of what an item has there. */
static bool stacked_rows(const GLAY_Grid * g) {
  return g->lanes && g->stack == 1;
}

static GLAY_Size fixed_rows(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i) {
  GLAY_Size out = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  int64_t sum = 0, spanned = 0, all = 0, tracks = 0;
  bool definite = in->content_block->kind == GLAY_SIZE_DEFINITE;
  if (!g->tracks[1] || stacked_rows(g)) {
    return out;
  }
  if (given(g, 1)) {
    GLAY_Unit from;
    item_area(g, in, i, 1, &from, &out.value);
    out.kind = GLAY_SIZE_DEFINITE;
    return out;
  }
  for (int32_t t = g->areas[i].start[1]; t < g->areas[i].end[1]; t++) {
    const GLAY_GridTrack * track = &g->tracks[1][t];
    if (track->fit_content || track->max_kind != GLAY_BREADTH_LENGTH) {
      return out;
    }
    sum += track->max;
    spanned += !track->collapsed;
  }
  for (uint32_t t = 0; definite && t < g->extent.tracks[1]; t++) {
    const GLAY_GridTrack * track = &g->tracks[1][t];
    definite = !track->fit_content && track->max_kind == GLAY_BREADTH_LENGTH && track->min_kind == GLAY_BREADTH_LENGTH;
    all += track->max > track->min ? track->max : track->min;
    tracks += !track->collapsed;
  }
  int64_t gutter = glay_unit_to_raw(g->gap[1]);
  if (definite) {
    all += tracks > 1 ? gutter * (tracks - 1) : 0;
    int64_t lead;
    gutter += gutter_share(g, 1, glay_unit_to_raw(in->content_block->value) - all, &lead);
  }
  sum += spanned > 1 ? gutter * (spanned - 1) : 0;
  out.kind = GLAY_SIZE_DEFINITE;
  out.value = glay_unit_from_raw(sum, in->clamped);
  return out;
}

/* A container with a preferred aspect ratio whose width is being found: its block sizes are widths through the ratio,
   which the automatic column repetitions fill (CSS Sizing 4, 5.1 and 5.3). */
static GLAY_Result transfer_room(const GLAY_GridInput * in, const GMARK_CSS_Computed_Style * style, GLAY_GridRoom * room,
    GLAY_Error * error) {
  GLAY_Ratio ratio;
  bool ratio_border = false;
  GLAY_Edges padding, border;
  GLAY_Result r;
  if (!glay__aspect_ratio(in->props, style, &in->flow, &ratio, &ratio_border)) {
    return GLAY_OK;
  }
  if ((r = glay__read_padding_border(in->props, style, &in->flow, glay_unit_zero(), &padding, &border, in->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  const GLAY_Unit pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  const bool has[3] = {in->content_block->kind == GLAY_SIZE_DEFINITE, in->has_max, glay_unit_to_raw(in->min_block) > 0};
  const GLAY_Unit block[3] = {has[0] ? in->content_block->value : glay_unit_zero(), in->max_block, in->min_block};
  GLAY_Unit width[3];
  for (int i = 0; i < 3; i++) {
    width[i] = glay_unit_mul_div(ratio_border ? glay_unit_add(block[i], pb_block, in->clamped) : block[i], ratio.w, ratio.h,
        GLAY_ROUND_ZERO, in->clamped);
    if (ratio_border) {
      width[i] = glay_unit_max_of(glay_unit_sub(width[i], in->pb_inline, in->clamped), glay_unit_zero());
    }
  }
  if (has[0]) {
    room[0].has_size = true;
    room[0].size = width[0];
  }
  if (has[1] && !room[0].has_max) {
    room[0].has_max = true;
    room[0].max = width[1];
  }
  if (has[2] && !room[0].has_min) {
    room[0].has_min = true;
    room[0].min = width[2];
  }
  return GLAY_OK;
}

/* Gather the items, place them and size the tracks. */
/* A grid lanes container that holds what a later slice builds places no item. */
static void refuse_lanes(GLAY_Grid * g, const char * feature, const char * step) {
  g->refused = feature;
  g->step = step;
}

static GLAY_Result prepare(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Limits * limits = glay_step_limits(step);
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const double zoom = style ? glay__used_zoom(style) : 1.0;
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
  g->zoom = zoom;
  read_content_align(g, in, style);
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
    /* Not `width`: a content size does not read it (a flex or grid parent's automatic minimum is of the content). */
    const GMARK_CSS_Property_Id sizes[2] = {
        glay__axis_property(p, &in->flow, true, 2), glay__axis_property(p, &in->flow, true, 1)};
    for (int i = 0; i < 2; i++) {
      GLAY_SizeValue sv;
      GLAY_Unit v;
      GLAY_LengthKind kind;
      if ((r = glay__read_size(style, sizes[i], &sv, error)) != GLAY_OK) {
        return r;
      }
      if (sv.calc) {
        continue;
      }
      if (sv.kind == GLAY_SV_STRETCH && in->containing_inline->kind == GLAY_SIZE_DEFINITE) {
        /* The margin box fills the containing block where a percentage would resolve (CSS Sizing 3, "Stretch-fit Sizing"). */
        GLAY_Margin m[4];
        if ((r = glay__read_margins(p, style, &in->flow, in->containing_inline->value, &m[0], &m[1], &m[2], &m[3], in->clamped,
                 error)) != GLAY_OK) {
          return r;
        }
        v = glay_unit_sub(glay_unit_sub(glay_unit_sub(in->containing_inline->value, m[0].value, in->clamped), m[1].value,
                in->clamped), in->pb_inline, in->clamped);
        room[0].has_max = room[0].has_max || i == 0;
        room[0].has_min = room[0].has_min || (i == 1 && glay_unit_to_raw(v) > 0);
        *(i == 0 ? &room[0].max : &room[0].min) = glay_unit_max_of(v, glay_unit_zero());
        continue;
      }
      if (sv.kind != GLAY_SV_LENGTH) {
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
        room[0].has_max = true;
        room[0].max = v;
      }
      else {
        room[0].has_min = glay_unit_to_raw(v) > 0;
        room[0].min = v;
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
  room[0].repeats = in->first ? in->first->axis[0].repeats : 0;
  room[1].repeats = in->first ? in->first->axis[1].repeats : 0;
  room[1].min = in->min_block;
  if (in->inline_indefinite && (r = transfer_room(in, style, room, error)) != GLAY_OK) {
    return r;
  }
  /* The repetitions are the most that do not "overflow the content box", which a maximum below the minimum leaves at the
     minimum (CSS 2, 10.4 and 10.7). */
  for (int x = 0; x < 2; x++) {
    if (room[x].has_max && room[x].has_min) {
      room[x].max = glay_unit_max_of(room[x].max, room[x].min);
    }
  }
  /* A percentage gap counts against the size the repetitions fill. */
  for (int x = 0; x < 2; x++) {
    const GLAY_Unit * basis = room[x].has_size  ? &room[x].size
                              : room[x].has_max ? &room[x].max
                              : room[x].has_min ? &room[x].min
                                                : NULL;
    bool resolved;
    const GLAY_Unit zero = glay_unit_zero();
    if (g->gap_value[x] && (r = glay__grid_length(in, g->gap_value[x], basis ? basis : &zero, zoom, &gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
    room[x].gap = gap[x];
  }
  {
    const GMARK_CSS_Value * templates[2] = {computed(in->box, p->grid_template_columns), computed(in->box, p->grid_template_rows)};
    const GMARK_CSS_Value * autos[2] = {computed(in->box, p->grid_auto_columns), computed(in->box, p->grid_auto_rows)};
    g->lanes = glay__grid_lanes_display(gmark_css_computed_root(style, p->display));
    if (g->lanes) {
      /* The templates and implicit tracks of the stacking axis are ignored (CSS Grid 3, #grid-lanes-track-properties). */
      const GLAY_LanesDirection direction = glay__grid_lanes_direction(p, style);
      g->stack = direction.stack;
      g->fill_reverse = direction.fill_reverse;
      g->track_reverse = direction.track_reverse;
      templates[g->stack] = autos[g->stack] = NULL;
      room[1 - g->stack].repeats = g->probe_repeats ? g->probe_repeats : room[1 - g->stack].repeats;
      room[1 - g->stack].hypothetical = g->hypothetical;
    }
    if ((r = glay__grid_axes_read(a, templates, autos, computed(in->box, p->grid_template_areas), room, zoom,
             limits->max_grid_tracks, limits->max_grid_cells, axis, error)) != GLAY_OK) {
      goto done;
    }
  }
  g->says_subgrid = axis[0].subgrid || axis[1].subgrid;
  if (g->says_subgrid) {
    /* With no parent grid to share it, or made an independent formatting context, an axis has no explicit tracks but those
       of its areas (#subgrid-listing: the used value is `none`). */
    const GMARK_CSS_Value * lists[2] = {computed(in->box, p->grid_template_columns), computed(in->box, p->grid_template_rows)};
    g->parent = glay__subgrid_ref(glay_step_space(step)->subgrid);
    for (int x = 0; x < 2; x++) {
      if (axis[x].subgrid && g->parent && g->parent->axis[x].subgridded &&
          (r = read_parent(g, in, a, x, &axis[x], lists[x], limits->max_grid_cells, error)) != GLAY_OK) {
        goto done;
      }
    }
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
  for (const GLAY_Box * b = first_item(in); b; b = next_item(in, glay_box_next_sibling(b))) {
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
  for (const GLAY_Box * b = first_item(in); b; b = next_item(in, glay_box_next_sibling(b))) {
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
    if ((r = read_self_align(in, &g->items[i], error)) != GLAY_OK) {
      goto done;
    }
    read_subgrid(g, in, &g->items[i]);
    if (g->lanes) {
      GridItem * it = &g->items[i];
      /* A grid cannot take the parent's stacking axis, which has no tracks: `subgrid` there is as `none`. The text has it
         "act as a stacking axis" and asks itself what that gives a grid; this is Chromium (csswg-drafts 13529, open). */
      it->sub[g->stack] = false;

      /* In the stacking axis an automatic size is the content's, and an `auto` margin is zero (both pinned browsers); no
         baseline alignment there (CSS Grid 3, #grid-lanes-baseline-alignment). */
      it->stretch[g->stack] = false;
      it->auto_margin[2 * g->stack] = it->auto_margin[2 * g->stack + 1] = false;
      it->fit = !it->replaced && (it->fit || !it->stretch[0]);
      /* Where the lanes are rows the grid axis is the block axis, and baseline alignment there is a grid's. Along columns
         grid_lanes.c aligns the items once they have their lanes. */
      it->baseline = it->baseline && g->stack == 0;
    }
    /* (what a subgrid's items ask of the columns may depend on the rows it shares) */
    g->turns = g->turns || (g->items[i].ortho && !g->items[i].replaced) || g->items[i].sub[1];
    g->turns = g->turns || (in->content_block->kind == GLAY_SIZE_DEFINITE && g->items[i].has_ratio);
    if (glay_box_anonymous(b)) {
      continue; /* "always auto-placed" */
    }
    if (!read_lines(p, b, &lines[i])) {
      r = grid_fail(error, GLAY_ERR_INTERNAL, "markup computed a grid line layout does not know", "grid-row-start");
      goto done;
    }
    for (int x = 0; x < 2; x++) {
      if ((r = subgrid_span(in, a, &g->items[i], x, &lines[i], error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  /* In a container of definite height a percentage of the rows makes, through a ratio, a width of a height they give. */
  g->turns = g->turns || (in->content_block->kind == GLAY_SIZE_DEFINITE && glay__box_block_dependent(glay_step_box(step)));
  g->turns = g->turns && !g->sub[1]; /* (its parent asks again with those known) */
  if (g->lanes) {
    g->turns = false;
    /* (`grid-auto-flow` says nothing to grid lanes: documentation/design.md, "Grid lanes") */
    g->dense = glay__is_keyword(glay__value_single(computed(in->box, p->grid_lanes_pack)), "dense");
  }
  if (g->lanes && !g->refused) {
    const GLAY_GridLines both[2] = {axis[0].lines, axis[1].lines};
    if ((r = glay__grid_lanes_place(g, a, both, lines, limits->max_grid_tracks, limits->max_grid_cells, error)) != GLAY_OK) {
      goto done;
    }
    const uint32_t listed = axis[1 - g->stack].intrinsic_repeat;
    if (listed && !g->probe_repeats) {
      /* "repeat the track listing 2 + (largest span - 2) / (number of tracks in repeat()) times, rounded down" */
      uint64_t largest = 1;
      for (size_t i = 0; i < g->count; i++) {
        largest = g->items[i].lane_span > largest ? g->items[i].lane_span : largest;
      }
      const uint64_t times = (2 * (uint64_t)listed + largest - 2) / listed;
      if (times * listed > limits->max_grid_tracks) {
        r = grid_fail(error, GLAY_ERR_LIMIT, "A grid has more tracks than the limit allows", "max_grid_tracks");
        goto done;
      }
      g->restart_repeats = times < 1 ? 1 : (uint32_t)times;
      g->probe_entries = listed;
      goto done;
    }
  }
  else if (!g->refused) {
    const GLAY_GridLines both[2] = {axis[0].lines, axis[1].lines};
    if ((r = glay__grid_place(a, both, lines, g->count, column_flow, dense, limits->max_grid_tracks,
             limits->max_grid_cells, g->areas, &g->extent, error)) != GLAY_OK) {
      goto done;
    }
  }
  if (!g->refused && !g->lanes && g->extent.tracks[1]) {
    /* The content of an item with `align-content: baseline` is aligned with the others of its row's group, those that
       are aligned themselves among them; one alone in its group has the fallback alignment, which its own layout gives
       it. */
    uint32_t * sharing = (uint32_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[1] * 2, sizeof *sharing);
    if (!sharing) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    for (int pass = 0; pass < 2; pass++) {
      for (size_t i = 0; i < g->count; i++) {
        GridItem * it = &g->items[i];
        it->content_share = it->baseline || it->ortho ? 0 : (uint8_t)content_baseline(in, it);
        if (!it->baseline && !it->content_share) {
          continue;
        }
        const int k = glay__grid_baseline_group(it);
        uint32_t * n = &sharing[2 * (k ? g->areas[i].end[1] - 1 : g->areas[i].start[1]) + k];
        if (!pass) {
          ++*n;
        }
        else if (*n < 2 && !g->mixed && !g->sub[1]) { /* (items of other grids may share its group) */
          it->content_share = 0;
        }
      }
    }
    a->free_fn(a->ctx, sharing);
  }
  if (!g->refused && !g->lanes && g->extent.tracks[0]) {
    /* Baseline self-alignment in the inline axis: items that share a column's group are aligned by their baselines
       there, synthesized for an item whose lines run along the axis. One alone is a group of its own, at that edge of its
       area, as both pinned browsers have it, and not at the text's safe fallback alignment, which is another place
       where it overflows its area or its own start side is the container's end side. */
    uint32_t * sharing = (uint32_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[0] * 2, sizeof *sharing);
    if (!sharing) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    for (int pass = 0; pass < 2; pass++) {
      for (size_t i = 0; i < g->count; i++) {
        GridItem * it = &g->items[i];
        const bool self = (it->self[0].kind == GLAY_AK_LAST_BASELINE || it->self[0].kind == GLAY_AK_BASELINE) &&
                          !it->auto_margin[0] && !it->auto_margin[1];
        const int content = self || !it->ortho ? 0 : content_baseline(in, it);
        const bool last = self ? it->self[0].kind == GLAY_AK_LAST_BASELINE : content == 2;
        if (!self && !content) {
          continue;
        }
        /* (an item whose own start side is the container's end side is flush with that side by its first baseline) */
        const bool end = last != (it->ortho && it->self_flipped[0]);
        uint32_t * n = &sharing[2 * (end ? g->areas[i].end[0] - 1 : g->areas[i].start[0]) + end];
        if (!pass) {
          ++*n;
        }
        else if (*n > 1 || self || g->mixed || g->sub[0]) {
          it->shares = end ? 2 : 1;
          it->content_column = content != 0;
          it->shares_last = last;
        }
      }
    }
    a->free_fn(a->ctx, sharing);
  }
  for (int x = 0; x < 2 && !g->refused; x++) {
    const uint32_t tracks = g->extent.tracks[x];
    if (!(g->edge[x] = (GLAY_Unit *)a->calloc_fn(a->ctx, 2 * ((size_t)tracks + 1), sizeof *g->edge[x]))) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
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
    if (axis[x].fit_to > axis[x].fit_from && !g->lanes) {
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
  if (g->lanes && !g->refused && !g->probe_repeats && (r = glay__grid_lanes_collapse(g, a, &axis[1 - g->stack], error)) != GLAY_OK) {
    goto done;
  }
  if (g->count && !(g->contributions = (GLAY_GridContribution *)a->calloc_fn(a->ctx, g->count, sizeof *g->contributions))) {
    r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    goto done;
  }
  if (!g->refused) {
    const GLAY_Unit * basis = in->inline_indefinite ? NULL : &in->content_inline;
    /* (the rows first: items are measured for the columns against those that are fixed) */
    if ((r = resolve_tracks(g, in, 1,
             in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value : NULL, error)) != GLAY_OK ||
        (r = resolve_tracks(g, in, 0, basis, error)) != GLAY_OK || (r = baseline_cycles(g, step, 0, error)) != GLAY_OK ||
        (r = mark_wanted(g, step, 0, error)) != GLAY_OK) {
      goto done;
    }
  }
done:
  a->free_fn(a->ctx, lines);
  memcpy(g->axis, axis, sizeof axis); /* an absolutely positioned box names its lines (glay__grid_abspos_area()) */
  return r;
}

/* An item laid in an area of a known inline size: its margins, its border-box inline size and, where its height is
   automatic, the padding and border in the block axis. */
typedef struct ItemBox {
  GLAY_Unit border_box;
  bool auto_height;
  GLAY_Unit pb_block;
  bool replaced;
  GLAY_Unit replaced_block; /* a replaced item's border-box block size */
  bool has_ratio_block;     /* a preferred aspect ratio gives its width this border-box block size, */
  GLAY_Unit ratio_block;    /* which is its content's as `min-height` and `max-height` read it */
} ItemBox;

/* A `min-height` or `max-height` in an area `area` high as a border-box size, `*has` false where it limits nothing.
   `stretch` is what a stretched item has already, and a content keyword limits nothing where the box's ratio has not
   given it a height. */
static GLAY_Result block_limit(const GLAY_GridInput * in, const GridItem * it, int which, GLAY_Unit area,
    const ItemBox * box, GLAY_Unit * out, bool * has, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const bool border_box = glay__border_box(in->props, style);
  GLAY_SizeValue sv;
  GLAY_Unit v = glay_unit_zero();
  bool content = false;
  GLAY_Result r;
  *has = false;
  if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, which), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_NONE || ((sv.kind == GLAY_SV_AUTO || sv.kind == GLAY_SV_STRETCH) && !sv.calc)) {
    return GLAY_OK;
  }
  if ((r = glay__block_axis(&sv, &area, &area, glay_unit_add(it->margin[2], it->margin[3], in->clamped), border_box,
           box->pb_block, &v, has, &content, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!*has && (content ? box->has_ratio_block : sv.kind == GLAY_SV_AUTO)) {
    /* (the automatic minimum size, which a calc-size() may name, is zero in a definite area) */
    v = content ? glay_unit_max_of(glay_unit_sub(box->ratio_block, box->pb_block, in->clamped), glay_unit_zero()) : v;
    *has = true;
    if ((r = glay__calc_content(&sv, &area, border_box, box->pb_block, &v, in->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  *out = glay_unit_add(v, box->pb_block, in->clamped);
  return GLAY_OK;
}

/* A replaced item's border-box size in an area `area_inline` wide whose block size is `block`. */
static GLAY_Result replaced_box(const GLAY_GridInput * in, const GridItem * it, GLAY_Unit area_inline,
    const GLAY_Size * block, GLAY_LogicalSize * out, GLAY_Error * error) {
  GLAY_ReplacedSpace sp;
  memset(&sp, 0, sizeof sp);
  sp.cb_flow = in->flow;
  sp.percent_inline.kind = GLAY_SIZE_DEFINITE;
  sp.percent_inline.value = area_inline;
  sp.percent_block = *block;
  sp.available_inline = sp.percent_inline;
  sp.available_block = *block;
  sp.stretch_inline = it->stretch[0] && !it->auto_margin[0] && !it->auto_margin[1];
  sp.stretch_block = it->stretch[1] && !it->auto_margin[2] && !it->auto_margin[3] && block->kind == GLAY_SIZE_DEFINITE;
  return glay__replaced_size(in->props, it->box, &sp, out, in->clamped, error);
}

/* The border-box block size the ratio gives the border-box inline size `width`. */
static GLAY_Unit down_ratio(const GLAY_GridInput * in, const GridItem * it, GLAY_Unit width, GLAY_Unit pb_inline,
    GLAY_Unit pb_block) {
  if (it->ratio_border) {
    return glay_unit_max_of(glay_unit_mul_div(width, it->ratio.h, it->ratio.w, GLAY_ROUND_ZERO, in->clamped), pb_block);
  }
  return glay_unit_add(glay_unit_mul_div(glay_unit_sub(width, pb_inline, in->clamped), it->ratio.h, it->ratio.w,
                           GLAY_ROUND_ZERO, in->clamped),
      pb_block, in->clamped);
}

/* The border-box inline size the ratio gives the border-box block size `block`. */
static GLAY_Unit through_ratio(const GLAY_GridInput * in, const GridItem * it, GLAY_Unit block, GLAY_Unit pb_inline,
    GLAY_Unit pb_block) {
  if (it->ratio_border) {
    return glay_unit_max_of(glay_unit_mul_div(block, it->ratio.w, it->ratio.h, GLAY_ROUND_ZERO, in->clamped), pb_inline);
  }
  return glay_unit_add(glay_unit_mul_div(glay_unit_sub(block, pb_block, in->clamped), it->ratio.w, it->ratio.h,
                           GLAY_ROUND_ZERO, in->clamped),
      pb_inline, in->clamped);
}

static GLAY_Result stretched(const GLAY_GridInput * in, const GridItem * it, const ItemBox * box,
    GLAY_Unit area, GLAY_Unit * out, GLAY_Error * error);

/* Whether the ratio gives the item a width from a block size that is definite, its own length or one an explicit
   `stretch` gives it: `*width` is that size, border box, held above the content's where `min-width` is automatic (CSS
   Sizing 4, 5.2). */
static GLAY_Result width_through(GLAY_Grid * g, const GLAY_GridInput * in, GridItem * it, GLAY_Unit area_inline,
    const GLAY_Size * block, GLAY_Size * width, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Edges padding, border;
  GLAY_SizeValue height, min;
  ItemBox box;
  GLAY_Unit v, limit_min, limit_max;
  bool has_min, has_max, resolved = false;
  GLAY_Result r;
  width->kind = GLAY_SIZE_INDEFINITE;
  width->value = glay_unit_zero();
  if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, 0), &height, error)) !=
          GLAY_OK ||
      (r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, true, 1), &min, error)) !=
          GLAY_OK ||
      (r = glay__read_padding_border(in->props, style, &in->flow, area_inline, &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  memset(&box, 0, sizeof box);
  box.pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  const GLAY_Unit area = block->kind == GLAY_SIZE_DEFINITE ? block->value : glay_unit_zero();
  GLAY_Margin is, ie, bs, be;
  if ((r = glay__read_margins(in->props, style, &in->flow, area_inline, &is, &ie, &bs, &be, in->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  it->margin[2] = bs.value;
  it->margin[3] = be.value;
  if (height.kind == GLAY_SV_AUTO && !height.calc) {
    if (!it->stretch[1] || it->auto_margin[2] || it->auto_margin[3] || block->kind != GLAY_SIZE_DEFINITE) {
      return GLAY_OK;
    }
    if ((r = stretched(in, it, &box, area, &v, error)) != GLAY_OK || g->refused) {
      return r;
    }
  }
  else {
    if (height.kind != GLAY_SV_LENGTH || height.calc) {
      return GLAY_OK;
    }
    if ((r = glay__grid_length(in, height.value, block->kind == GLAY_SIZE_DEFINITE ? &block->value : NULL, height.zoom, &v,
             &resolved, error)) != GLAY_OK ||
        !resolved) {
      return r;
    }
    v = glay__border_box(in->props, style) ? glay_unit_max_of(v, box.pb_block) : glay_unit_add(v, box.pb_block, in->clamped);
    if ((r = block_limit(in, it, 1, area, &box, &limit_min, &has_min, error)) != GLAY_OK ||
        (r = block_limit(in, it, 2, area, &box, &limit_max, &has_max, error)) != GLAY_OK) {
      return r;
    }
    v = has_max ? glay_unit_min_of(v, limit_max) : v;
    v = has_min ? glay_unit_max_of(v, limit_min) : v;
  }
  width->kind = GLAY_SIZE_DEFINITE;
  width->value = through_ratio(in, it, v,
      glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
          glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped),
      box.pb_block);
  if (min.kind == GLAY_SV_AUTO && !min.calc && !glay__scroll_overflow(in->props, style, &in->flow, true)) {
    width->value = glay_unit_max_of(width->value, it->min_content);
  }
  return GLAY_OK;
}

/* The limits `min-height` and `max-height` put on the width of a box with a ratio whose block size is not definite
   (CSS Sizing 4, 5.3: a minimum and maximum size transfer through the ratio). */
static GLAY_Result width_limits(const GLAY_GridInput * in, const GridItem * it, GLAY_Unit area_inline,
    const GLAY_Size * block, GLAY_Unit * width, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Edges padding, border;
  GLAY_Result r;
  if ((r = glay__read_padding_border(in->props, style, &in->flow, area_inline, &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  const GLAY_Unit pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  const GLAY_Unit pb_inline = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
      glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped);
  for (int which = 2; which >= 1; which--) { /* the maximum, then the minimum, which wins */
    GLAY_SizeValue sv;
    GLAY_Unit v;
    bool resolved;
    if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, which), &sv, error)) !=
        GLAY_OK) {
      return r;
    }
    if (sv.kind != GLAY_SV_LENGTH || sv.calc) {
      continue;
    }
    if ((r = glay__grid_length(in, sv.value, block->kind == GLAY_SIZE_DEFINITE ? &block->value : NULL, sv.zoom, &v, &resolved,
             error)) != GLAY_OK) {
      return r;
    }
    if (!resolved) {
      continue;
    }
    v = glay__border_box(in->props, style) ? glay_unit_max_of(v, pb_block) : glay_unit_add(v, pb_block, in->clamped);
    v = through_ratio(in, it, v, pb_inline, pb_block);
    if (which == 1) {
      *width = glay_unit_max_of(*width, v);
    }
    else if (glay_unit_cmp(*width, v) > 0) {
      /* The automatic minimum, the content's, holds against a transferred maximum. */
      /* It holds against the content too: the content size suggestion is clamped by it (CSS Grid 2, 6.6). */
      *width = v;
    }
  }
  return GLAY_OK;
}

/* item_box() of a table, whose width is its own functions' (flow_internal.h). Its height is its rows' in the area, which it finds
   itself: its captions are outside of what its sizes say. */
static GLAY_Result table_box(const GLAY_GridInput * in, GridItem * it, GLAY_Unit area_inline, const GLAY_Size * block, ItemBox * out,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Size area = {GLAY_SIZE_DEFINITE, area_inline};
  const bool stretch = it->stretch[0] && !it->auto_margin[0] && !it->auto_margin[1];
  GLAY_Margin m[4];
  GLAY_SizeValue height;
  GLAY_Result r;
  if ((r = glay__table_margins(in->props, it->box, &in->flow, area_inline, &m[0], &m[1], &m[2], &m[3], in->clamped, error)) != GLAY_OK ||
      (r = glay__table_inline_size(in->props, it->box, &in->flow, &area, &area, block, block, 0, area_inline, area_inline, stretch, &it->grid,
           &out->border_box, in->clamped, error)) != GLAY_OK ||
      (r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, 0), &height, error)) != GLAY_OK) {
    return r;
  }
  for (int k = 0; k < 4; k++) {
    it->margin[k] = m[k].is_auto ? glay_unit_zero() : m[k].value;
  }
  out->auto_height = height.kind == GLAY_SV_AUTO && !height.calc;
  return GLAY_OK;
}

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
  if (it->table && !it->ortho) {
    return table_box(in, it, area_inline, block, out, error);
  }
  if (glay_box_anonymous(it->box)) {
    if (!it->stretch[0]) {
      out->border_box = glay_unit_min_of(it->max_content, glay_unit_max_of(it->min_content, area_inline));
    }
    return GLAY_OK;
  }
  GLAY_Intrinsic own = {it->min_content, it->max_content};
  if ((r = glay__read_margins(p, style, &in->flow, area_inline, &is, &ie, &bs, &be, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (it->replaced) {
    GLAY_LogicalSize size;
    if ((r = replaced_box(in, it, area_inline, block, &size, error)) != GLAY_OK) {
      return r;
    }
    out->replaced = true;
    out->border_box = size.inline_size;
    out->replaced_block = size.block_size;
  }
  if (!it->replaced && it->fit) {
    /* The content sizes were measured with percentage padding zero (CSS Sizing 3, 5.2.1); it is of the area now. */
    GLAY_Edges zero_padding, padding_now, unused;
    if ((r = glay__read_padding_border(p, style, &in->flow, glay_unit_zero(), &zero_padding, &unused, in->clamped, error)) !=
            GLAY_OK ||
        (r = glay__read_padding_border(p, style, &in->flow, area_inline, &padding_now, &unused, in->clamped, error)) !=
            GLAY_OK) {
      return r;
    }
    const GLAY_Unit grown = glay_unit_sub(glay_unit_add(padding_now.inline_start, padding_now.inline_end, in->clamped),
        glay_unit_add(zero_padding.inline_start, zero_padding.inline_end, in->clamped), in->clamped);
    own.min_content = glay_unit_add(own.min_content, grown, in->clamped);
    own.max_content = glay_unit_add(own.max_content, grown, in->clamped);
  }
  bool fit_auto = !it->stretch[0] || it->auto_margin[0] || it->auto_margin[1];
  GLAY_Size through = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GLAY_Size * over = NULL;
  if (it->has_ratio) {
    if (it->self[0].kind == GLAY_AK_STRETCH && !it->auto_margin[0] && !it->auto_margin[1]) {
      over = &through; /* an explicit `stretch` fills the area whatever the ratio */
    }
    else if (!it->ortho) { /* (an orthogonal item's own layout takes its width from its height) */
      if ((r = width_through(g, in, it, area_inline, block, &through, error)) != GLAY_OK || g->refused) {
        return r;
      }
      if (through.kind == GLAY_SIZE_DEFINITE) {
        over = &through;
        fit_auto = false;
      }
    }
  }
  if (it->sub[0]) {
    memset(&used, 0, sizeof used);
  }
  else if (!it->replaced && (r = glay__block_inline_size(p, style, &in->flow, area_inline, block, block, 0, fit_auto,
           it->fit ? &own : NULL, over, &used, &needs, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (it->has_ratio && !it->ortho && !over && !needs) {
    GLAY_SizeValue width;
    if ((r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, true, 0), &width, error)) != GLAY_OK) {
      return r;
    }
    if (width.kind == GLAY_SV_AUTO && !width.calc) {
      through.kind = GLAY_SIZE_DEFINITE;
      through.value = used.border_box;
      if ((r = width_limits(in, it, area_inline, block, &through.value, error)) != GLAY_OK) {
        return r;
      }
      if (glay_unit_cmp(through.value, used.border_box) != 0 &&
          (r = glay__block_inline_size(p, style, &in->flow, area_inline, block, block, 0, false, it->fit ? &own : NULL,
               &through, &used, &needs, in->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  else if (needs) {
    return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item needs sizes it was not asked for", NULL);
  }
  /* 11.2: `auto` margins are zero while tracks are sized; position_items() and ask_item() share the free space out. */
  it->margin[0] = is.is_auto ? glay_unit_zero() : is.value;
  it->margin[1] = ie.is_auto ? glay_unit_zero() : ie.value;
  it->margin[2] = bs.is_auto ? glay_unit_zero() : bs.value;
  it->margin[3] = be.is_auto ? glay_unit_zero() : be.value;
  if (!it->replaced) {
    out->border_box = used.border_box;
  }
  if ((r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, 0), &height, error)) != GLAY_OK ||
      (r = glay__read_padding_border(p, style, &in->flow, area_inline, &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  if (it->sub[0]) {
    /* A subgrid fills its area, whatever its sizes and alignment (CSS Grid 2, #subgrid-box-alignment). */
    out->border_box = glay_unit_max_of(
        glay_unit_sub(glay_unit_sub(area_inline, it->margin[0], in->clamped), it->margin[1], in->clamped),
        glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
            glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped));
  }
  out->auto_height = !it->replaced && height.kind == GLAY_SV_AUTO && !height.calc;
  out->pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  out->pb_block = glay_unit_add(out->pb_block, it->content_shim, in->clamped);
  if (it->has_ratio && !it->ortho) {
    out->has_ratio_block = true;
    out->ratio_block = down_ratio(in, it, out->border_box,
        glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
            glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped),
        out->pb_block);
  }
  return GLAY_OK;
}

/* Whether the item's block size is stretched to its area (CSS Grid 2, 6.2): an automatic one that no `auto` margin and no
   other alignment keeps at its content's. */
static bool stretches_block(const GridItem * it, const ItemBox * box) {
  return it->sub[1] || (box->auto_height && it->stretch[1] && !it->auto_margin[2] && !it->auto_margin[3] && !glay_box_anonymous(it->box));
}

/* The margins of one axis (`start` its start's index) with the free space of the area: `auto` ones take what is positive,
   and otherwise the alignment places the box. The result is the margin box's offset from the area's start. */
static GLAY_Unit align_item(const GLAY_Grid * g, const GLAY_GridInput * in, GridItem * it, int x, GLAY_Unit area,
    GLAY_Unit size) {
  const int start = x * 2;
  const int64_t free = glay_unit_to_raw(glay_unit_sub(
      glay_unit_sub(glay_unit_sub(area, size, in->clamped), it->margin[start], in->clamped), it->margin[start + 1],
      in->clamped));
  const bool a = it->auto_margin[start], b = it->auto_margin[start + 1];
  if ((a || b) && free > 0) {
    const int64_t first = a && b ? free / 2 : a ? free : 0;
    if (a) {
      it->margin[start] = glay_unit_from_raw(first, in->clamped);
    }
    if (b) {
      it->margin[start + 1] = glay_unit_from_raw(free - first, in->clamped);
    }
    return glay_unit_zero();
  }
  if (a || b) {
    /* (by the text its self-alignment applies then; both pinned browsers put it at the start) */
    return glay_unit_zero();
  }
  return glay_unit_from_raw(align_shift(g, x, &it->self[x], it->self_flipped[x], free), in->clamped);
}

/* The block size an item with an automatic height stretches to in an area `area` high (CSS Grid 2, 6.2). */
static GLAY_Result stretched(const GLAY_GridInput * in, const GridItem * it, const ItemBox * box,
    GLAY_Unit area, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit min, max, v;
  bool has_min = false, has_max = false;
  GLAY_Result r;
  if (!it->sub[1] && ((r = block_limit(in, it, 1, area, box, &min, &has_min, error)) != GLAY_OK ||
      (r = block_limit(in, it, 2, area, box, &max, &has_max, error)) != GLAY_OK)) {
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
  if (given(g, x)) {
    /* (a subgrid's edges may take more than its outer tracks have) */
    *extent = glay_unit_max_of(glay_unit_sub(g->edge[x][2 * e + 3], *from, in->clamped), glay_unit_zero());
    return;
  }
  *extent = glay_unit_sub(glay_unit_add(g->start[x][e], g->size[x][e], in->clamped), g->start[x][s], in->clamped);
}

void glay__grid_column_area(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i, GLAY_Unit * from, GLAY_Unit * extent) {
  item_area(g, in, i, 0, from, extent);
}

static GLAY_Result size_depends(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool inline_axis, bool * depends, GLAY_Error * error);
static GLAY_Result contribution(const GLAY_GridInput * in, const GridItem * it, bool inline_axis, int64_t min_content,
    int64_t max_content, GLAY_Unit margins, GLAY_Unit pb, GLAY_GridContribution * out, GLAY_Error * error);

/* An orthogonal item's padding and border, and its margins, along its own two axes in the container's flow. */
static GLAY_Result turned_edges(const GLAY_GridInput * in, const GridItem * it, const GLAY_Size * area_inline,
    GLAY_Unit * pb_inline, GLAY_Unit * pb_block, GLAY_Unit * margins_inline, GLAY_Unit * margins_block, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Unit basis = area_inline->kind == GLAY_SIZE_DEFINITE ? area_inline->value : glay_unit_zero();
  GLAY_Edges padding, border;
  GLAY_Margin m[4];
  GLAY_Result r;
  if ((r = glay__read_padding_border(in->props, style, &in->flow, basis, &padding, &border, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(in->props, style, &in->flow, basis, &m[0], &m[1], &m[2], &m[3], in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  *pb_inline = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
      glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped);
  *pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  *margins_inline = glay_unit_add(m[0].value, m[1].value, in->clamped);
  *margins_block = glay_unit_add(m[2].value, m[3].value, in->clamped);
  return GLAY_OK;
}

/* One of an orthogonal item's size properties across it (`which`: 0 `width`, 1 its minimum, 2 its maximum) as a border
   box, in an area `area_inline` wide: `*has` false for a keyword, and for a percentage of an area not yet known. */
static GLAY_Result turned_width(const GLAY_GridInput * in, const GridItem * it, const GLAY_Size * area_inline, int which,
    GLAY_Unit pb, bool * has, bool * automatic, GLAY_Unit * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_SizeValue sv;
  GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, true, which), &sv, error);
  *has = false;
  *automatic = r == GLAY_OK && sv.kind == GLAY_SV_AUTO && !sv.calc;
  if (r != GLAY_OK || sv.kind != GLAY_SV_LENGTH || sv.calc) {
    return r;
  }
  if ((r = glay__grid_length(in, sv.value, area_inline->kind == GLAY_SIZE_DEFINITE ? &area_inline->value : NULL, sv.zoom, out, has,
           error)) == GLAY_OK && *has) {
    *out = glay__border_box(in->props, style) ? glay_unit_max_of(*out, pb) : glay_unit_add(*out, pb, in->clamped);
  }
  return r;
}

/* What an orthogonal item's preferred aspect ratio makes of `*own`, its automatic own inline size (CSS Sizing 4, 5.1 and
   5.3): a definite width, its own or the one an explicit `justify-self: stretch` gives it, gives that size through the
   ratio, above its content's where its minimum is automatic; otherwise the limits of its width hold it through the
   ratio. While the rows are found (`contributes`) `normal` fills the width of the area as well, the one that is known. */
static GLAY_Result turned_ratio(const GLAY_GridInput * in, const GridItem * it, const GLAY_Size * area_inline,
    GLAY_Unit least, bool contributes, GLAY_Unit * own, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Unit pb[2], margins[2], width[3];
  bool has[3], automatic[3];
  GLAY_Result r;
  if ((r = turned_edges(in, it, area_inline, &pb[0], &pb[1], &margins[0], &margins[1], error)) != GLAY_OK) {
    return r;
  }
  for (int which = 0; which < 3; which++) {
    if ((r = turned_width(in, it, area_inline, which, pb[0], &has[which], &automatic[which], &width[which], error)) !=
        GLAY_OK) {
      return r;
    }
  }
  if (!has[0] && automatic[0] && (it->stretch[0] || (contributes && it->self[0].kind == GLAY_AK_NORMAL)) && !it->auto_margin[0] && !it->auto_margin[1] &&
      area_inline->kind == GLAY_SIZE_DEFINITE) {
    has[0] = true;
    width[0] = glay_unit_max_of(glay_unit_sub(area_inline->value, margins[0], in->clamped), pb[0]);
  }
  if (has[0]) {
    width[0] = has[2] ? glay_unit_min_of(width[0], width[2]) : width[0];
    width[0] = has[1] ? glay_unit_max_of(width[0], width[1]) : width[0];
  }
  for (int which = 0; which < 3; which++) {
    if (!has[which]) {
      continue;
    }
    width[which] = down_ratio(in, it, width[which], pb[0], pb[1]);
  }
  if (has[0]) {
    GLAY_SizeValue min;
    if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, 1), &min, error)) !=
        GLAY_OK) {
      return r;
    }
    const bool floor = min.kind == GLAY_SV_AUTO && !min.calc && !glay__scroll_overflow(in->props, style, &in->flow, false);
    *own = floor ? glay_unit_max_of(width[0], least) : width[0];
    return GLAY_OK;
  }
  *own = has[2] ? glay_unit_min_of(*own, width[2]) : *own;
  *own = has[1] ? glay_unit_max_of(*own, width[1]) : *own;
  return GLAY_OK;
}

/* Ask for an orthogonal item's own min-content and max-content sizes, its percentage padding zero. */
static GLAY_Result ask_own(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GridItem * it, GLAY_Error * error) {
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GMARK_CSS_Flow own = gmark_css_computed_flow((const GMARK_CSS_Computed_Style *)glay_box_style(it->box));
  glay__measure_space(&own, &indefinite, &indefinite, &indefinite, glay_step_space(step)->environment, in->scrollport,
      &g->space);
  g->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
  const bool rows = g->phase == GRID_ROWS || g->phase == GRID_ROWS_AGAIN;
  const GLAY_Result r = tell(g, step, in, (size_t)(it - g->items), rows ? 1 : -1, error);
  if (r != GLAY_OK) {
    return r;
  }
  g->asked = g->asking_own = true;
  glay_step_measure(step, it->box, &g->space);
  return GLAY_OK;
}

/* Whether those sizes are known. A subgrid's change with what is known of the tracks it shares. */
static bool own_ready(const GLAY_Grid * g, const GridItem * it) {
  return it->own_known && (!(it->sub[0] || it->sub[1]) || it->own_round == g->round);
}

/* Those sizes in an area `area_inline` wide, which its percentage padding is of. */
static GLAY_Result own_sizes(const GLAY_GridInput * in, const GridItem * it, const GLAY_Size * area_inline,
    GLAY_Intrinsic * out, GLAY_Error * error) {
  const GLAY_Size zero = {GLAY_SIZE_DEFINITE, glay_unit_zero()};
  GLAY_Unit unused, before, now, margins;
  GLAY_Result r;
  if ((r = turned_edges(in, it, &zero, &unused, &before, &margins, &margins, error)) != GLAY_OK ||
      (r = turned_edges(in, it, area_inline, &unused, &now, &margins, &margins, error)) != GLAY_OK) {
    return r;
  }
  out->min_content = glay_unit_add(it->own.min_content, glay_unit_sub(now, before, in->clamped), in->clamped);
  out->max_content = glay_unit_add(it->own.max_content, glay_unit_sub(now, before, in->clamped), in->clamped);
  return GLAY_OK;
}

/* An orthogonal item's min-content and max-content contributions to the rows, its own inline axis lying along them:
   margins and all, `*margins` those alone. A percentage of the rows, and `stretch` in them, behave as `auto`. */
static GLAY_Result turned_contribution(const GLAY_GridInput * in, const GridItem * it, const GLAY_Size * area_inline,
    GLAY_Intrinsic * out, GLAY_Unit * margins, GLAY_Unit * pb, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  GLAY_Intrinsic sizes;
  GLAY_Unit unused;
  bool needs = false;
  GLAY_Result r;
  if (it->table) {
    /* (a percentage of its margins and padding is of the area's width, which is known, and was zero as it was measured) */
    const GLAY_Size zero = {GLAY_SIZE_DEFINITE, glay_unit_zero()};
    GLAY_Unit pb_before, margins_before, more;
    if ((r = turned_edges(in, it, area_inline, &unused, pb, &unused, margins, error)) != GLAY_OK ||
        (r = turned_edges(in, it, &zero, &unused, &pb_before, &unused, &margins_before, error)) != GLAY_OK ||
        (r = glay__table_contribution(in->props, it->box, &own, &indefinite, area_inline, &indefinite, 0, &it->grid, out, in->clamped,
             error)) != GLAY_OK) {
      return r;
    }
    more = glay_unit_add(glay_unit_sub(*margins, margins_before, in->clamped),
        it->grid.edges.collapsed ? glay_unit_zero() : glay_unit_sub(*pb, pb_before, in->clamped), in->clamped);
    out->min_content = glay_unit_add(out->min_content, more, in->clamped);
    out->max_content = glay_unit_add(out->max_content, more, in->clamped);
    return GLAY_OK;
  }
  if ((r = own_sizes(in, it, area_inline, &sizes, error)) != GLAY_OK ||
      (r = turned_edges(in, it, area_inline, &unused, pb, &unused, margins, error)) != GLAY_OK ||
      (r = glay__edged_contribution(in->props, style, &own, area_inline, &indefinite, area_inline, &indefinite, 0, &indefinite, &sizes, out,
           &needs, in->clamped, glay__box_compressible(it->box), error)) != GLAY_OK) {
    return r;
  }
  if (it->has_ratio) {
    bool depends = true;
    GLAY_SizeValue height;
    if ((r = size_depends(in, it->box, style, false, &depends, error)) != GLAY_OK ||
        (r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, 0), &height, error)) !=
            GLAY_OK) {
      return r;
    }
    for (int k = 0; depends && !height.calc && k < 2; k++) {
      GLAY_Unit * c = k ? &out->max_content : &out->min_content;
      GLAY_Unit v = glay_unit_sub(*c, *margins, in->clamped);
      if ((r = turned_ratio(in, it, area_inline, sizes.min_content, true, &v, error)) != GLAY_OK) {
        return r;
      }
      *c = glay_unit_add(v, *margins, in->clamped);
    }
  }
  return GLAY_OK;
}

/* An orthogonal item's own inline size, which lies along the container's block axis, in an area `area_inline` by `area`:
   it fills the area (`fill`) or is fitted into it (CSS Writing Modes 4, 7.3.1). With no `area` yet, the available space
   is infinite (CSS Grid 2, 12.1, step 1), so it is its max-content contribution's. `*asked` where its sizes must be
   measured. */
static GLAY_Result own_inline_size(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GridItem * it,
    const GLAY_Size * area_inline, const GLAY_Size * area, bool fill, GLAY_Unit * out, bool * asked, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  GLAY_Intrinsic sizes;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  if (!own_ready(g, it)) {
    *asked = true;
    return ask_own(g, step, in, it, error);
  }
  if (area->kind != GLAY_SIZE_DEFINITE) {
    GLAY_Unit margins, pb;
    if ((r = turned_contribution(in, it, area_inline, &sizes, &margins, &pb, error)) != GLAY_OK) {
      return r;
    }
    *out = glay_unit_max_of(glay_unit_sub(sizes.max_content, margins, in->clamped), pb);
    return GLAY_OK;
  }
  if (it->table) {
    return glay__table_inline_size(in->props, it->box, &own, area_inline, area, area_inline, area_inline, 0, area->value, area->value, fill,
        &it->grid, out, in->clamped, error);
  }
  if ((r = own_sizes(in, it, area_inline, &sizes, error)) != GLAY_OK ||
      (r = glay__fit_inline_size(in->props, NULL, style, &own, area_inline, area, area_inline, area_inline, 0, NULL, NULL,
           area->value, &sizes, fill, out, &needs, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (it->has_ratio && !(fill && it->self[1].kind == GLAY_AK_STRETCH)) {
    GLAY_SizeValue height;
    bool resolved = false;
    GLAY_Unit unused;
    if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, 0), &height, error)) !=
        GLAY_OK) {
      return r;
    }
    if (height.kind == GLAY_SV_AUTO && !height.calc) {
      if ((r = turned_ratio(in, it, area_inline, sizes.min_content, false, out, error)) != GLAY_OK) {
        return r;
      }
      /* Its own limits hold over what the ratio carries across. */
      for (int which = 2; which >= 1; which--) {
        if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, which), &height,
                 error)) != GLAY_OK) {
          return r;
        }
        if (height.kind != GLAY_SV_LENGTH || height.calc) {
          continue;
        }
        GLAY_Unit v, pb;
        if ((r = glay__grid_length(in, height.value, &area->value, height.zoom, &v, &resolved, error)) != GLAY_OK ||
            (r = turned_edges(in, it, area_inline, &unused, &pb, &unused, &unused, error)) != GLAY_OK) {
          return r;
        }
        v = glay__border_box(in->props, style) ? glay_unit_max_of(v, pb) : glay_unit_add(v, pb, in->clamped);
        *out = which == 2 ? glay_unit_min_of(*out, v) : glay_unit_max_of(*out, v);
      }
    }
  }
  return GLAY_OK;
}

/* What an orthogonal item asks of the rows: its own inline sizes, which need no layout. */
static GLAY_Result turned_row(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_Size width = {GLAY_SIZE_DEFINITE, it->area_inline}, block = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Intrinsic c;
  GLAY_Unit margins, pb;
  ItemBox box;
  GLAY_Result r;
  if (!own_ready(g, it)) {
    return ask_own(g, step, in, it, error);
  }
  if (it->sub[1]) {
    g->next++; /* what its items ask stands for it */
    return GLAY_OK;
  }
  if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused ||
      (r = turned_contribution(in, it, &width, &c, &margins, &pb, error)) != GLAY_OK) {
    return r;
  }
  if (it->baseline) {
    GLAY_Baselines none;
    memset(&none, 0, sizeof none);
    base_distance(in, it, glay_unit_sub(c.min_content, margins, in->clamped), &none, 0);
    base_distance(in, it, glay_unit_sub(c.max_content, margins, in->clamped), &none, 1);
  }
  g->next++;
  return contribution(in, it, false, glay_unit_to_raw(c.min_content), glay_unit_to_raw(c.max_content), margins, pb,
      &it->ask[1], error);
}

/* The measure of an orthogonal item's own sizes answered. */
static GLAY_Result own_answered(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_MeasureResult * res = glay_step_child_measure(step);
  GridItem * it = &g->items[g->next];
  if (!res) {
    return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered a measure with no sizes", NULL);
  }
  in->absorb(in->user, glay_measure_result_deps(res));
  *in->clamped = *in->clamped || glay_measure_result_clamped(res);
  it->own.min_content = glay_measure_result_min_content(res);
  it->own.max_content = glay_measure_result_max_content(res);
  it->grid = (GLAY_TableIntrinsic){it->own, glay__measure_result_table_automatic(res), glay__measure_result_table_edges(res)};
  it->captions_need = glay__measure_result_table_captions(res);
  it->own_known = true;
  it->own_round = g->round;
  if (it->sub[1] && (g->phase == GRID_ROWS || g->phase == GRID_ROWS_AGAIN)) {
    bool same;
    take_asks(it, 1, glay__measure_result_asks(res), &same);
  }
  g->asked = g->asking_own = false;
  return GLAY_OK;
}

/* Lay the item `g->next` out in its area. For the rows' sizing (`contribution`) the area has its width alone, and the
   item's block size is its content's; for the grid's layout its block size, where automatic, stretches to the area
   (CSS Grid 2, 6.2). */
/* Whether the width an item is aligned with is known once it is laid out: an orthogonal one's that is its content's, and a table's,
   which collapsed columns make narrower. */
static bool late(const GridItem * it) {
  return it->table || (it->ortho && !it->replaced && it->fit);
}

static GLAY_Result ask_item(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, bool contribution,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  GLAY_Size block, available;
  GLAY_Unit block_box = glay_unit_zero();
  ItemBox box;
  GLAY_Result r;
  if (g->lanes && !contribution && !g->refilling) {
    glay__grid_lanes_choose(g, g->next);
  }
  item_area(g, in, g->next, 0, &it->offset_inline, &it->area_inline);
  if (contribution && it->ortho && !it->replaced) {
    return turned_row(g, step, in, error);
  }
  if (contribution) {
    if (!g->shimming) {
      it->content_shim = glay_unit_zero();
    }
    it->offset_block = it->area_block = glay_unit_zero();
    block.kind = available.kind = GLAY_SIZE_INDEFINITE;
  }
  else {
    item_area(g, in, g->next, 1, &it->offset_block, &it->area_block);
    block.kind = available.kind = GLAY_SIZE_DEFINITE;
  }
  block.value = available.value = it->area_block;
  if (g->lanes && !contribution && g->stack == 1) {
    /* The containing block is the content box in the stacking axis (CSS Grid 3, #containing-block). */
    block = available = *in->content_block;
    it->area_block = block.kind == GLAY_SIZE_DEFINITE ? block.value : glay_unit_zero();
  }
  if (g->lanes && g->refilling && g->stack == 0) {
    /* Stretched over the gap after it: its margin box is as long as it was and the gap. */
    it->area_inline = glay_unit_from_raw(it->lane_size + it->lane_free, in->clamped);
    it->stretch[0] = true;
    it->fit = false;
  }
  if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused) {
    return r;
  }
  const bool turned = it->ortho && !box.replaced;
  it->grows = box.auto_height && !box.replaced && !it->table && !turned && !it->capped;
  /* An item whose limits only its own layout can read stretches there too. */
  const bool stretches = !contribution && !turned && stretches_block(it, &box), itself = it->table || (it->limits_itself && !it->has_ratio);
  if (stretches && !itself &&
      ((r = stretched(in, it, &box, it->area_block, &block_box, error)) != GLAY_OK || g->refused)) {
    return r;
  }
  GLAY_Unit own = block_box;
  if (turned && it->sub[1]) {
    if ((r = stretched(in, it, &box, it->area_block, &own, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (turned) {
    const GLAY_Size width = {GLAY_SIZE_DEFINITE, it->area_inline};
    bool asked;
    if ((r = own_inline_size(g, step, in, it, &width, &block, stretches_block(it, &box), &own, &asked, error)) != GLAY_OK ||
        asked) {
      return r;
    }
  }
  /* An orthogonal item not stretched across has the width its content gives, and is placed once it is known. */
  const bool fitted_width = turned && (it->fit || it->table);
  /* (a table across the grid finds its own width in the area, as one along it finds its height) */
  const bool filled_width = turned && it->table && it->stretch[0] && !it->auto_margin[0] && !it->auto_margin[1];
  if (!contribution && !late(it) && (!it->shares || it->content_column) && !(g->lanes && g->stack == 0)) {
    const GLAY_Unit shift = align_item(g, in, it, 0, it->area_inline, box.border_box);
    it->offset_inline = glay_unit_add(glay_unit_add(it->offset_inline, shift, in->clamped), it->margin[0], in->clamped);
  }
  glay__child_space(&in->flow, it->area_inline, &block, &available, box.border_box, glay_step_space(step)->environment,
      in->scrollport, &g->space);
  if (stretches && !itself) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = block_box;
  }
  if (g->lanes && g->refilling && g->stack == 1 && box.auto_height && !box.replaced) {
    GLAY_Unit fill;
    if ((r = stretched(in, it, &box, glay_unit_from_raw(it->lane_size + it->lane_free, in->clamped), &fill, error)) != GLAY_OK) {
      return r;
    }
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = fill;
  }
  if (box.replaced) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = box.replaced_block;
  }
  if (turned) {
    /* The space is in the container's flow: an orthogonal item's own inline size is its block-axis one. */
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = own;
    if (fitted_width) {
      g->space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
      g->space.fixed_inline.value = glay_unit_zero();
    }
  }
  g->space.table_captions = it->table ? it->captions_need : glay_unit_zero();
  g->space.content_inline = turned ? !stretches_block(it, &box) : !it->stretch[0] || it->auto_margin[0] || it->auto_margin[1];
  g->space.flex_block = (uint8_t)((stretches && itself) || filled_width ? GLAY_FLEX_BLOCK_STRETCH : GLAY_FLEX_BLOCK_NONE);
  if (it->content_share == 2) {
    g->space.baseline_shim.end = it->content_shim;
  }
  else if (it->content_share) {
    g->space.baseline_shim.start = it->content_shim;
  }
  if (it->shares_last) {
    g->space.baseline_shim.end = glay_unit_add(g->space.baseline_shim.end, it->column_shim, in->clamped);
  }
  else {
    g->space.baseline_shim.start = glay_unit_add(g->space.baseline_shim.start, it->column_shim, in->clamped);
  }
  if ((r = tell(g, step, in, g->next, contribution ? 1 : -1, error)) != GLAY_OK) {
    return r;
  }
  g->asked = true;
  glay__wrap_items_tell(in->wrapped, it->box, &g->space);
  if (in->breaks && !contribution) {
    const GLAY_Allocator * al = glay_step_allocator(step);
    if (!g->laid && !(g->laid = (GLAY_ConstraintSpace *)al->calloc_fn(al->ctx, g->count, sizeof *g->laid))) {
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid out", NULL);
    }
    g->laid[g->next] = g->space;
  }
  glay_step_layout(step, it->box, &g->space);
  return GLAY_OK;
}

static GLAY_Result replaced_column(GLAY_Grid * g, const GLAY_GridInput * in, bool rows, GLAY_Error * error);

/* Whether the item's width comes from its content at a height the rows give, so it is measured again with them. */
static bool refits(const GridItem * it) {
  return it->ortho && !it->replaced && (it->fit || it->shares);
}

/* What an orthogonal item asks of the columns is its block size, which only a layout at its own inline size gives. */
static GLAY_Result ask_turned_column(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, bool rows,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Size block = indefinite;
  GLAY_Unit from, own = glay_unit_zero();
  ItemBox box;
  bool asked;
  GLAY_Result r;
  if (rows) {
    item_area(g, in, g->next, 1, &from, &block.value);
    block.kind = GLAY_SIZE_DEFINITE;
  }
  else {
    block = fixed_rows(g, in, g->next);
  }
  if ((r = item_box(g, in, it, glay_unit_zero(), &block, &box, error)) != GLAY_OK || g->refused) {
    return r;
  }
  if (it->sub[1] && block.kind == GLAY_SIZE_DEFINITE) {
    if ((r = stretched(in, it, &box, block.value, &own, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = own_inline_size(g, step, in, it, &indefinite, &block, stretches_block(it, &box), &own, &asked, error)) !=
               GLAY_OK ||
           asked) {
    return r;
  }
  glay__child_space(&in->flow, glay_unit_zero(), &indefinite, &block, glay_unit_zero(), glay_step_space(step)->environment,
      in->scrollport, &g->space);
  /* A percentage of the area's width, and `stretch` in it, are of a size being found: both behave as `auto`. */
  g->space.fixed_inline = g->space.percent_inline = g->space.available_inline = indefinite;
  g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
  g->space.fixed_block.value = own;
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  if ((r = tell(g, step, in, g->next, 0, error)) != GLAY_OK) {
    return r;
  }
  g->asked = true;
  glay__wrap_items_tell(in->wrapped, it->box, &g->space);
  glay_step_layout(step, it->box, &g->space);
  return GLAY_OK;
}

/* The layout that answers for an orthogonal item's columns. */
static GLAY_Result turned_sizes(GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Intrinsic * out, GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  if (!res) {
    return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered with no layout", NULL);
  }
  in->absorb(in->user, glay_layout_result_deps(res));
  *in->clamped = *in->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
  out->min_content = out->max_content = glay_fragment_size_in(glay_layout_result_fragment(res), &in->flow).inline_size;
  return GLAY_OK;
}

/* Measure the item `g->next` for the columns: with `rows`, in an area whose block size is known. */
static GLAY_Result ask_measure_item(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, bool rows,
    GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()}, block = indefinite;
  GLAY_Unit from, fixed = glay_unit_zero();
  bool impose = false, itself = false;
  GLAY_Result r;
  rows = rows && !stacked_rows(g);
  if (it->replaced) {
    return replaced_column(g, in, rows, error);
  }
  if (it->ortho) {
    return ask_turned_column(g, step, in, rows, error);
  }
  if (rows) {
    item_area(g, in, g->next, 1, &from, &block.value);
    block.kind = GLAY_SIZE_DEFINITE;
    item_area(g, in, g->next, 0, &from, &it->area_inline);
  }
  else {
    block = fixed_rows(g, in, g->next);
  }
  if (block.kind == GLAY_SIZE_DEFINITE) {
    ItemBox box;
    if ((r = item_box(g, in, it, it->area_inline, &block, &box, error)) != GLAY_OK || g->refused) {
      return r;
    }
    itself = stretches_block(it, &box) && (it->table || (it->limits_itself && !it->has_ratio));
    if (stretches_block(it, &box) && !itself) {
      if ((r = stretched(in, it, &box, block.value, &fixed, error)) != GLAY_OK || g->refused) {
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
  g->space.flex_block = (uint8_t)(itself ? GLAY_FLEX_BLOCK_STRETCH : GLAY_FLEX_BLOCK_NONE);
  if ((r = tell(g, step, in, g->next, 0, error)) != GLAY_OK) {
    return r;
  }
  g->asked = true;
  glay_step_measure(step, it->box, &g->space);
  return GLAY_OK;
}

/* A minimum size property as a border-box size; `*is_auto` for `auto`. A percentage is zero, and so is `stretch`; one of
   the content is in `*content`, whose kind is a length otherwise. */
static GLAY_Result minimum_of(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool inline_axis, GLAY_Unit pb, GLAY_Unit * out, bool * is_auto, GLAY_SizeValue * content, GLAY_Error * error) {
  const bool border_box = glay__border_box(in->props, style);
  GLAY_SizeValue sv;
  GLAY_Unit v = glay_unit_zero();
  bool definite;
  GLAY_Result r;
  *out = pb;
  *is_auto = false;
  memset(content, 0, sizeof *content);
  content->kind = GLAY_SV_LENGTH;
  if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, inline_axis, 1), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO && !sv.calc) {
    *is_auto = true;
    return GLAY_OK;
  }
  if (glay__size_is_intrinsic(sv.kind)) {
    /* A slider whose height is a percentage has no min-content height (both pinned browsers; glay__block_begin()). */
    GLAY_SizeValue preferred;
    if (!inline_axis && glay__box_slider(box)) {
      if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, inline_axis, 0), &preferred, error)) !=
          GLAY_OK) {
        return r;
      }
      if (sv.kind == GLAY_SV_MIN_CONTENT && glay__block_needs_basis(&preferred)) {
        return GLAY_OK;
      }
    }
    *content = sv;
    return GLAY_OK;
  }
  if ((r = glay__block_axis_min(&sv, NULL, NULL, glay_unit_zero(), border_box, pb, &v, &definite, NULL, in->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (!definite) {
    v = glay_unit_zero();
    if ((r = glay__calc_content(&sv, NULL, border_box, pb, &v, in->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  *out = glay_unit_add(v, pb, in->clamped);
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
    if ((r = glay__grid_length(in, sv.value, NULL, sv.zoom, &v, &resolved, error)) != GLAY_OK) {
      return r;
    }
    *depends = !resolved;
    return GLAY_OK;
  }
  /* `stretch` and calc-size() are of the containing block's size; the other keywords are of the content. */
  *depends = sv.calc || sv.kind == GLAY_SV_STRETCH || sv.kind == GLAY_SV_STRETCH_FN;
  return GLAY_OK;
}

/* What the item `it` asks of an axis, its outer min-content and max-content contributions given (`outer`, margins and all)
   and `edges` its margins, padding and border there, `margins` the margins alone. */
static GLAY_Result contribution(const GLAY_GridInput * in, const GridItem * it, bool inline_axis, int64_t min_content,
    int64_t max_content, GLAY_Unit margins, GLAY_Unit pb, GLAY_GridContribution * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  bool depends = true, is_auto = true;
  GLAY_Unit minimum = glay_unit_zero();
  GLAY_SizeValue keyword;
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
  if ((r = minimum_of(in, it->box, style, inline_axis, pb, &minimum, &is_auto, &keyword, error)) != GLAY_OK) {
    return r;
  }
  if (keyword.kind != GLAY_SV_LENGTH) {
    /* A content keyword's used minimum: the measured size in the item's own inline axis, the content's height in its
       block one. */
    const bool own_axis = inline_axis != (it->ortho && !it->replaced);
    const GLAY_Unit outer = glay_unit_from_raw(min_content - glay_unit_to_raw(margins), in->clamped);
    const GLAY_Unit least = inline_axis ? it->min_content : it->own.min_content;
    const GLAY_Unit most = inline_axis ? it->max_content : it->own.max_content;
    minimum = !own_axis || it->replaced ? outer : keyword.kind == GLAY_SV_MAX_CONTENT ? most : least;
    if (keyword.calc) {
      GLAY_Unit v = glay_unit_max_of(glay_unit_sub(minimum, pb, in->clamped), glay_unit_zero());
      if ((r = glay__calc_content(&keyword, NULL, glay__border_box(in->props, style), pb, &v, in->clamped, error)) !=
          GLAY_OK) {
        return r;
      }
      v = glay_unit_add(v, pb, in->clamped);
      /* The height was laid out with this minimum: where that made it larger, it is already what the calculation gave. */
      minimum = own_axis ? v : glay_unit_min_of(v, minimum);
    }
  }
  /* 6.6: a scroll container has no content-based minimum. */
  if (!is_auto || glay__scroll_overflow(in->props, style, &in->flow, inline_axis)) {
    out->minimum = it->table ? min_content : glay_unit_to_raw(glay_unit_add(margins, is_auto ? pb : minimum, in->clamped));
    out->automatic = false;
  }
  return GLAY_OK;
}

/* The measure of `g->next` answered: what it asks of the columns. */
static GLAY_Result column_contribution(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Intrinsic * sizes,
    bool rows, GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Size area = indefinite;
  GLAY_Intrinsic c = *sizes;
  GLAY_Unit margins = glay_unit_zero(), pb = glay_unit_zero();
  GLAY_Result r;
  if (it->has_ratio && !it->ortho && it->self[0].kind != GLAY_AK_STRETCH) {
    /* Stretched to fixed rows, or to the sized ones, its ratio gives its width. */
    GLAY_Size block = fixed_rows(g, in, g->next), through;
    GLAY_Unit from;
    if (rows) {
      item_area(g, in, g->next, 1, &from, &block.value);
      block.kind = GLAY_SIZE_DEFINITE;
    }
    area = block;
    /* (`normal` too, though its layout then sizes it as a block: both pinned browsers, grid-fit-definite-height) */
    const bool stretch = it->stretch[1];
    it->stretch[1] = stretch || it->self[1].kind == GLAY_AK_NORMAL;
    r = width_through(g, in, it, glay_unit_zero(), &block, &through, error);
    it->stretch[1] = stretch;
    if (r != GLAY_OK || g->refused) {
      return r;
    }
    if (through.kind == GLAY_SIZE_DEFINITE) {
      c.max_content = through.value;
      /* (not the least width of a scroll container that is not stretched: grid-aspect-ratio-minimum g7) */
      if (it->self[1].kind != GLAY_AK_NORMAL || !glay__scroll_overflow(p, style, &in->flow, true)) {
        c.min_content = through.value;
      }
    }
    else if ((r = width_limits(in, it, glay_unit_zero(), &block, &c.min_content, error)) != GLAY_OK ||
             (r = width_limits(in, it, glay_unit_zero(), &block, &c.max_content, error)) != GLAY_OK) {
      return r;
    }
  }
  if (it->table && !it->ortho) {
    if ((r = glay__table_contribution(p, it->box, &in->flow, &indefinite, &area, &indefinite, 0, &it->grid, &c, in->clamped, error)) !=
        GLAY_OK) {
      return r;
    }
  }
  else if (it->table) {
    GLAY_Margin m[4];
    if ((r = glay__table_margins(p, it->box, &in->flow, glay_unit_zero(), &m[0], &m[1], &m[2], &m[3], in->clamped, error)) != GLAY_OK) {
      return r;
    }
    margins = glay_unit_add(m[0].value, m[1].value, in->clamped);
    c.min_content = glay_unit_add(c.min_content, margins, in->clamped);
    c.max_content = glay_unit_add(c.max_content, margins, in->clamped);
  }
  else if (!glay_box_anonymous(it->box)) {
    GLAY_Margin is, ie, bs, be;
    GLAY_Edges padding, border;
    bool needs = false;
    const GLAY_Intrinsic measured = c;
    if ((r = glay__inline_contribution(p, style, &in->flow, &indefinite, &area, &indefinite, 0, &indefinite, &measured, &c, &needs,
             in->clamped, glay__box_compressible(it->box), error)) != GLAY_OK ||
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

/* What a replaced item asks of the columns, from its own sizes: with `rows`, in an area whose block size is known. */
static GLAY_Result replaced_column(GLAY_Grid * g, const GLAY_GridInput * in, bool rows, GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Size block = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Intrinsic c;
  GLAY_Margin is, ie, bs, be;
  GLAY_Edges padding, border;
  GLAY_Unit from;
  GLAY_Result r;
  if (rows) {
    item_area(g, in, g->next, 1, &from, &block.value);
    block.kind = GLAY_SIZE_DEFINITE;
  }
  else {
    block = fixed_rows(g, in, g->next);
  }
  if ((r = glay__replaced_contribution(p, it->box, &in->flow, &block, 0, NULL, &c, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(p, style, &in->flow, glay_unit_zero(), &is, &ie, &bs, &be, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_padding_border(p, style, &in->flow, glay_unit_zero(), &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  if (block.kind == GLAY_SIZE_DEFINITE && it->stretch[1] && !it->auto_margin[2] && !it->auto_margin[3]) {
    /* Stretched to the rows, its ratio gives its width, also where it is to be stretched to the columns after: they are as
       wide as that (both browsers). */
    GridItem free = *it;
    free.stretch[0] = false;
    GLAY_LogicalSize size;
    if ((r = replaced_box(in, &free, in->content_inline, &block, &size, error)) != GLAY_OK) {
      return r;
    }
    c.min_content = c.max_content = size.inline_size;
  }
  if (!rows || glay_unit_to_raw(c.min_content) != glay_unit_to_raw(it->min_content) ||
      glay_unit_to_raw(c.max_content) != glay_unit_to_raw(it->max_content)) {
    g->changed = g->changed || rows;
    it->min_content = c.min_content;
    it->max_content = c.max_content;
    r = contribution(in, it, true, glay_unit_to_raw(c.min_content), glay_unit_to_raw(c.max_content),
        glay_unit_add(is.value, ie.value, in->clamped),
        glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
            glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped),
        &it->ask[0], error);
  }
  g->next++;
  return r;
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
  if ((it->baseline || it->content_share) && !g->shimming) {
    base_distances(in, it, glay_layout_result_fragment(res));
  }
  return contribution(in, it, false, outer, outer, margins, box.pb_block, &it->ask[1], error);
}

static bool no_stretch(const GLAY_Grid * g, int x) {
  return g->content_align[x].kind != GLAY_AK_NORMAL && g->content_align[x].kind != GLAY_AK_STRETCH;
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
  space.no_stretch = no_stretch(g, 1);
  return space;
}

/* The rows placed in the container's block size: the definite one, or what the rows give held by its limits. */
static GLAY_Result place_rows(GLAY_Grid * g, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Unit height;
  GLAY_Result r;
  if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
    height = in->content_block->value;
    if (in->block_floor) {
      /* CSS Sizing 4, 5.3: a size through a ratio is never below the content's, which the maximum caps; the tracks
         are aligned in the size the box takes. */
      GLAY_Unit floor = glay_unit_from_raw(
          glay__grid_tracks_total(g->tracks[1], g->extent.tracks[1], glay_unit_to_raw(g->gap[1])), in->clamped);
      floor = in->has_max ? glay_unit_min_of(floor, in->max_block) : floor;
      height = glay_unit_max_of(height, floor);
    }
  }
  else {
    height = glay_unit_from_raw(
        glay__grid_tracks_total(g->tracks[1], g->extent.tracks[1], glay_unit_to_raw(g->gap[1])), in->clamped);
    if ((r = glay__block_held(&in->calc, height, in->has_max ? &in->max_block : NULL, in->min_block, &height, in->clamped, error)) !=
        GLAY_OK) {
      return r;
    }
  }
  place_tracks(g, in, 1, &height);
  return GLAY_OK;
}

static GLAY_Result size_rows(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_GridSpace space;
  GLAY_Result r;
  const bool probing = g->lanes && g->probe_repeats; /* (content sizes alone, of no definite size) */
  const bool definite = in->content_block->kind == GLAY_SIZE_DEFINITE && !probing;
  if ((r = baseline_shims(g, step, error)) != GLAY_OK) {
    return r;
  }
  if ((r = resolve_tracks(g, in, 1, definite ? &in->content_block->value : NULL, error)) != GLAY_OK) {
    return r;
  }
  retell(g, 1);
  if (given(g, 1)) {
    g->block_extent = g->total[1];
    return GLAY_OK;
  }
  space = row_space(g, in);
  if (probing) {
    space.constraint = GLAY_GRID_SIZE_MAX_CONTENT;
    space.available = space.min = 0;
    space.has_max = false;
  }
  if ((r = size_axis(g, step, in, 1, &space, error)) != GLAY_OK) {
    return r;
  }
  if (probing) {
    return GLAY_OK; /* (the tracks' own sizes are all that is read) */
  }
  if ((r = place_rows(g, in, error)) != GLAY_OK) {
    return r;
  }
  g->block_extent = glay_unit_from_raw(
      glay__grid_tracks_total(g->tracks[1], g->extent.tracks[1], glay_unit_to_raw(g->gap[1])), in->clamped);
  bool flexible = false;
  for (uint32_t t = 0; !definite && t < g->extent.tracks[1] && !flexible; t++) {
    flexible = !g->tracks[1][t].collapsed && g->tracks[1][t].max_kind == GLAY_BREADTH_FLEX;
  }
  if (!definite && (g->percent[1] || flexible)) {
    /* 7.2.1: percentages are `auto` while the container's size is found, then of that size. Flexible rows are sized
       again against it too, which 12.7 does not say: factors that sum to less than one then take that part of a height
       that was already only that part of the content's. Browsers do, and a web-platform-tests page holds them to it
       (documentation/design.md, "Grid: what is built"). */
    GLAY_Unit height = g->block_extent;
    if ((r = glay__block_held(&in->calc, height, in->has_max ? &in->max_block : NULL, in->min_block, &height, in->clamped, error)) !=
        GLAY_OK) {
      return r;
    }
    if ((r = resolve_tracks(g, in, 1, &height, error)) != GLAY_OK) {
      return r;
    }
    space = row_space(g, in);
    space.constraint = GLAY_GRID_SIZE_AVAILABLE;
    space.available = glay_unit_to_raw(height);
    if ((r = size_axis(g, step, in, 1, &space, error)) != GLAY_OK) {
      return r;
    }
    place_tracks(g, in, 1, &height);
  }
  return GLAY_OK;
}

static GLAY_Result size_columns(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in,
    GLAY_GridConstraint constraint, GLAY_Error * error) {
  GLAY_GridSpace space;
  GLAY_Result r;
  retell(g, 0);
  if (given(g, 0)) {
    return GLAY_OK;
  }
  memset(&space, 0, sizeof space);
  space.constraint = constraint;
  space.available = glay_unit_to_raw(in->content_inline);
  space.gap = glay_unit_to_raw(g->gap[0]);
  space.no_stretch = no_stretch(g, 0);
  if ((r = size_axis(g, step, in, 0, &space, error)) != GLAY_OK) {
    return r;
  }
  place_tracks(g, in, 0, in->inline_indefinite ? NULL : &in->content_inline);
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

/* The grid begun again for an intrinsic automatic repetition (`probe` its repetitions, or 0 with what that run gave). */
static GLAY_Result grid_again(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, uint32_t probe,
    GLAY_Unit * hypothetical, uint32_t entries, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_Grid * g = (GLAY_Grid *)a->calloc_fn(a->ctx, 1, sizeof *g);
  if (!g) {
    a->free_fn(a->ctx, hypothetical);
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  g->probe_repeats = probe;
  g->probe_entries = entries;
  g->hypothetical = hypothetical;
  glay__grid_free(a, *state);
  *state = g;
  return prepare(g, step, in, error);
}

/* The probe run has sized its grid axis: "the hypothetical size of each track in the repeat() listing is given by the
   largest track corresponding to that entry". */
static GLAY_Result probe_done(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_Grid * g = *state;
  const int x = 1 - g->stack;
  const uint32_t entries = g->probe_entries, from = g->axis[x].repeat_from, to = from + g->probe_repeats * entries;
  GLAY_Unit * sizes = (GLAY_Unit *)a->calloc_fn(a->ctx, entries, sizeof *sizes);
  if (!sizes) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    const int64_t index = (int64_t)t - g->extent.before[x];
    if (index >= from && index < to) {
      GLAY_Unit * size = &sizes[(index - from) % entries];
      *size = glay_unit_max_of(*size, glay_unit_from_raw(g->tracks[x][t].base, in->clamped));
    }
  }
  return grid_again(state, step, in, 0, sizes, entries, error);
}

/* The columns are sized: ready the rows. */
static GLAY_Result rows_begin(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const bool probing = g->lanes && g->probe_repeats; /* (content sizes alone, of no definite size) */
  GLAY_Result r = resolve_tracks(g, in, 1,
      in->content_block->kind == GLAY_SIZE_DEFINITE && !probing ? &in->content_block->value : NULL, error);
  if (r == GLAY_OK) {
    r = mark_wanted(g, step, 1, error);
  }
  return r == GLAY_OK ? baseline_cycles(g, step, 1, error) : r;
}

/* Whether the parent grid asked what this subgrid's items ask of its tracks along the axis. */
static bool collects(const GLAY_Grid * g, int x) {
  return g->sub[x] && g->parent->axis[x].collect;
}

/* Whether an item of row lanes is as wide as the rows it is in make it: a subgrid of them or a box with a ratio, in rows
   that have their sizes before any item is placed. An orthogonal box is one as a subgrid of them alone. */
static bool follows_rows(const GLAY_Grid * g, size_t i) {
  const GridItem * it = &g->items[i];
  if (!it->fit || it->replaced || (!it->sub[1] && (it->ortho || !it->has_ratio))) {
    return false;
  }
  if (given(g, 1) || g->rows_first) {
    return true; /* (a subgrid of rows has them from its parent) */
  }
  for (int32_t t = g->areas[i].start[1]; t < g->areas[i].end[1]; t++) {
    if (g->tracks[1][t].max_kind != GLAY_BREADTH_LENGTH || g->tracks[1][t].fit_content) {
      return false;
    }
  }
  return true;
}

/* Whether the width of row lanes, measured, wants the rows sized and placed first: an item's width follows its rows
   (follows_rows()). Rows of a fixed size want it too, since a subgrid is told where its rows are, and its edges come out
   of the ones it is in. */
static bool rows_wanted(const GLAY_Grid * g) {
  for (size_t i = 0; i < g->count; i++) {
    const GridItem * it = &g->items[i];
    if (it->fit && !it->replaced && (it->sub[1] || (!it->ortho && it->has_ratio))) {
      return true;
    }
  }
  return false;
}

/* The min-content and max-content widths of row lanes: the stacking range with every item at that size. One whose width
   follows its rows is measured again in the ones it is given, so this stops for it (`g->asked`) and is run again. */
static GLAY_Result lanes_widths(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  bool answered = false;
  if (g->asking_own) {
    if ((r = own_answered(g, step, in, error)) != GLAY_OK ||
        (r = ask_measure_item(g, step, in, true, error)) != GLAY_OK || g->asked) {
      return r;
    }
  }
  if (g->asked) {
    GridItem * it = &g->items[g->next];
    GLAY_Intrinsic sizes;
    g->asked = false;
    if (it->ortho && !it->replaced) {
      /* (an orthogonal item's columns are answered by a layout: ask_turned_column()) */
      if ((r = turned_sizes(step, in, &sizes, error)) != GLAY_OK) {
        return r;
      }
    }
    else {
      const GLAY_MeasureResult * res = glay_step_child_measure(step);
      if (!res) {
        return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered a measure with no sizes", NULL);
      }
      in->absorb(in->user, glay_measure_result_deps(res));
      *in->clamped = *in->clamped || glay_measure_result_clamped(res);
      sizes.min_content = glay_measure_result_min_content(res);
      sizes.max_content = glay_measure_result_max_content(res);
    }
    it->min_content = sizes.min_content;
    it->max_content = sizes.max_content;
    if ((r = column_contribution(g, in, &sizes, false, error)) != GLAY_OK) {
      return r;
    }
    answered = true;
  }
  for (; g->lane_which < 2; g->lane_which++, g->next = 0) {
    if (!g->next && !answered && (r = glay__grid_lanes_begin(g, step, in, error)) != GLAY_OK) {
      return r;
    }
    for (; g->next < g->count; g->next++) {
      if (!answered) {
        /* (the rows are the grid axis: the one chosen here is the one it is measured in) */
        glay__grid_lanes_choose(g, g->next);
        if (follows_rows(g, g->next)) {
          return ask_measure_item(g, step, in, true, error);
        }
      }
      answered = false;
      const GLAY_GridContribution * ask = &g->items[g->next].ask[0];
      if ((r = glay__grid_lanes_put(g, g->next, g->lane_which ? ask->max_content : ask->min_content, error)) != GLAY_OK) {
        return r;
      }
    }
    g->content[g->lane_which] = glay_unit_from_raw(g->lane_extent, in->clamped);
  }
  g->next = 0;
  return GLAY_OK;
}

/* The sizing passes: they go on until an item is asked for (`g->asked`) or the run reaches the grid's layout, or, of a
   measure, is done. */
static GLAY_Result size_grid(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  while (g->phase != GRID_LAYOUT && !g->refused) {
    const int x = g->phase == GRID_ROWS || g->phase == GRID_ROWS_AGAIN;
    if (g->phase == GRID_LANES_WIDTH) {
      if ((r = lanes_widths(g, step, in, error)) != GLAY_OK || g->asked) {
        return r;
      }
      if (!g->rows_first && !g->sub[0] && !g->sub[1] && rows_wanted(g)) {
        /* The rows are sized against the width just found, and the width is found again in them. */
        if ((r = resolve_tracks(g, in, 0, &g->content[1], error)) != GLAY_OK ||
            (r = rows_begin(g, step, in, error)) != GLAY_OK) {
          return r;
        }
        g->rows_first = true;
        g->start[0][0] = glay_unit_zero();
        g->phase = GRID_ROWS;
        continue;
      }
      g->phase = GRID_LAYOUT;
      if (collects(g, 0)) { /* (a subgrid's columns: what its items ask of them) */
        return answer_parent(g, step, in, 0, error);
      }
      continue;
    }
    if (g->asking_own) {
      if ((r = own_answered(g, step, in, error)) != GLAY_OK ||
          (r = x ? ask_item(g, step, in, true, error) : ask_measure_item(g, step, in, g->phase == GRID_RECHECK, error)) !=
              GLAY_OK ||
          g->asked) {
        return r;
      }
      continue;
    }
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
        if (it->sub[1]) {
          bool same;
          take_asks(it, 1, glay__fragment_asks(glay_layout_result_fragment(res)), &same);
        }
        else if ((r = row_contribution(g, in, res, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        GLAY_Intrinsic sizes;
        GLAY_SubgridAsks * asks = NULL;
        if (it->ortho && !it->replaced) {
          if ((r = turned_sizes(step, in, &sizes, error)) != GLAY_OK) {
            return r;
          }
          read_column_base(in, it, glay_layout_result_fragment(glay_step_child_layout(step)));
          if (g->lanes && g->stack == 1) {
            /* (kept for the shims of column lanes, whose items are in no sharing group yet) */
            (void)glay__grid_column_distance(in, it, glay_layout_result_fragment(glay_step_child_layout(step)), 0);
          }
          asks = glay__fragment_asks(glay_layout_result_fragment(glay_step_child_layout(step)));
        }
        else {
          const GLAY_MeasureResult * res = glay_step_child_measure(step);
          if (!res) {
            return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered a measure with no sizes", NULL);
          }
          in->absorb(in->user, glay_measure_result_deps(res));
          *in->clamped = *in->clamped || glay_measure_result_clamped(res);
          sizes.min_content = glay_measure_result_min_content(res);
          sizes.max_content = glay_measure_result_max_content(res);
          it->grid = (GLAY_TableIntrinsic){sizes, glay__measure_result_table_automatic(res), glay__measure_result_table_edges(res)};
          it->captions_need = glay__measure_result_table_captions(res);
          asks = glay__measure_result_asks(res);
        }
        if (it->sub[0]) {
          bool same;
          take_asks(it, 0, asks, &same);
          g->changed = g->changed || (g->phase == GRID_RECHECK && !same);
        }
        else if (g->phase == GRID_COLUMNS || it->has_ratio ||
            glay_unit_to_raw(sizes.min_content) != glay_unit_to_raw(it->min_content) ||
            glay_unit_to_raw(sizes.max_content) != glay_unit_to_raw(it->max_content)) {
          /* (a ratio's width follows the rows though the content measures the same) */
          const int64_t least = it->ask[0].min_content, most = it->ask[0].max_content, floor = it->ask[0].minimum;
          const bool moved = glay_unit_to_raw(sizes.min_content) != glay_unit_to_raw(it->min_content) ||
                             glay_unit_to_raw(sizes.max_content) != glay_unit_to_raw(it->max_content);
          it->min_content = sizes.min_content;
          it->max_content = sizes.max_content;
          if ((r = column_contribution(g, in, &sizes, g->phase == GRID_RECHECK, error)) != GLAY_OK) {
            return r;
          }
          g->changed = g->changed || (g->phase == GRID_RECHECK && (moved || it->ask[0].min_content != least ||
                                                                      it->ask[0].max_content != most || it->ask[0].minimum != floor));
        }
      }
      g->next++;
      continue;
    }
    /* Columns: an item whose own width is fitted to its content is measured wherever it lies. */
    while (g->next < g->count && !g->items[g->next].want[x] && !(g->lanes && g->stack == 0 && !x && in->inline_indefinite) && !(g->phase == GRID_RECHECK && refits(&g->items[g->next])) &&
           !(g->phase == GRID_COLUMNS &&
             ((!in->inline_indefinite && g->items[g->next].fit) || g->items[g->next].shares)) &&
           !(x && (g->items[g->next].baseline || g->items[g->next].content_share))) {
      g->next++;
    }
    while (g->shimming && g->next < g->count && glay_unit_to_raw(g->items[g->next].content_shim) == 0) {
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
    g->round++;
    if (g->phase == GRID_COLUMNS && g->lanes) {
      if (g->probe_repeats) {
        /* The columns' content sizes alone; rows are sized as the next phase sizes them, against no size. */
        if ((r = resolve_tracks(g, in, 0, g->stack == 0 && !in->inline_indefinite ? &in->content_inline : NULL, error)) !=
            GLAY_OK) {
          return r;
        }
        if (g->stack == 1) {
          if ((r = size_columns(g, step, in, GLAY_GRID_SIZE_MAX_CONTENT, error)) != GLAY_OK) {
            return r;
          }
          g->phase = GRID_LAYOUT;
        }
        else {
          if ((r = rows_begin(g, step, in, error)) != GLAY_OK) {
            return r;
          }
          g->start[0][0] = glay_unit_zero();
          g->phase = GRID_ROWS;
        }
      }
      else if (in->inline_indefinite) {
        if (g->lanes && g->stack == 0) {
          /* No row is sized while the width is found: a percentage fit-tolerance is of what the fixed ones add up to. */
          if ((r = resolve_tracks(g, in, 1, NULL, error)) != GLAY_OK) {
            return r;
          }
          int64_t rows = g->extent.tracks[1] > 1 ? glay_unit_to_raw(g->gap[1]) * (int64_t)(g->extent.tracks[1] - 1) : 0;
          for (uint32_t t = 0; t < g->extent.tracks[1]; t++) {
            rows += g->tracks[1][t].max_kind == GLAY_BREADTH_LENGTH && !g->tracks[1][t].fit_content ? g->tracks[1][t].max : 0;
          }
          g->total[1] = glay_unit_from_raw(rows, in->clamped);
        }
        if (g->stack == 0) {
          g->phase = GRID_LANES_WIDTH;
          g->lane_which = 0;
          continue;
        }
        for (int which = 0; which < 2; which++) {
          if ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
              (r = size_columns(g, step, in, which ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT, error)) !=
                  GLAY_OK) {
            return r;
          }
          g->content[which] = g->total[0];
        }
        g->phase = GRID_LAYOUT;
        if (collects(g, 0)) { /* (a subgrid's columns: what its items ask of them) */
          return answer_parent(g, step, in, 0, error);
        }
      }
      else if (g->stack == 1) {
        /* The columns are the lanes: the items are laid out in them one after the other. */
        if ((r = size_columns(g, step, in, GLAY_GRID_SIZE_AVAILABLE, error)) != GLAY_OK ||
            (r = resolve_tracks(g, in, 1,
                 in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value : NULL, error)) != GLAY_OK) {
          return r;
        }
        g->phase = GRID_LAYOUT;
      }
      else {
        if ((r = resolve_tracks(g, in, 0, &in->content_inline, error)) != GLAY_OK ||
            (r = rows_begin(g, step, in, error)) != GLAY_OK) {
          return r;
        }
        g->start[0][0] = glay_unit_zero();
        g->phase = GRID_ROWS;
      }
    }
    else if (g->phase == GRID_COLUMNS) {
      if (in->inline_indefinite && g->turns) {
        /* The width an orthogonal item gives depends on its rows (CSS Grid 2, 12.1, step 3). */
        if ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
            (r = size_columns(g, step, in, g->which || g->sub[0] ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT,
                 error)) != GLAY_OK ||
            (r = rows_begin(g, step, in, error)) != GLAY_OK) {
          return r;
        }
        g->phase = GRID_ROWS;
      }
      else if (in->inline_indefinite) {
        for (int which = 0; which < 2; which++) {
          if ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
              (r = size_columns(g, step, in, which ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT, error)) !=
                  GLAY_OK) {
            return r;
          }
          g->content[which] = g->total[0];
        }
        g->phase = GRID_LAYOUT;
        if (collects(g, 0)) {
          return answer_parent(g, step, in, 0, error);
        }
      }
      else {
        if ((r = size_columns(g, step, in, GLAY_GRID_SIZE_AVAILABLE, error)) != GLAY_OK ||
            (r = rows_begin(g, step, in, error)) != GLAY_OK) {
          return r;
        }
        g->phase = GRID_ROWS;
      }
    }
    else if (g->phase == GRID_RECHECK) {
      if (in->inline_indefinite && g->sub[0]) {
        /* The parent sizes the columns: one round finds what the items ask of them, and what they give is an estimate. */
        for (int which = 0; which < 2; which++) {
          if ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
              (r = size_columns(g, step, in, which ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT, error)) !=
                  GLAY_OK) {
            return r;
          }
          g->content[which] = g->total[0];
        }
        g->phase = GRID_LAYOUT;
        return collects(g, 0) ? answer_parent(g, step, in, 0, error) : GLAY_OK;
      }
      if (in->inline_indefinite) {
        /* A measure: the columns again if they changed, then the other constraint. */
        if (g->changed && ((r = resolve_tracks(g, in, 0, NULL, error)) != GLAY_OK ||
                              (r = size_columns(g, step, in,
                                   g->which ? GLAY_GRID_SIZE_MAX_CONTENT : GLAY_GRID_SIZE_MIN_CONTENT, error)) != GLAY_OK)) {
          return r;
        }
        g->content[g->which] = g->total[0];
        g->changed = false;
        g->phase = g->which ? GRID_LAYOUT : GRID_COLUMNS;
        g->which = 1;
      }
      else if (g->changed) {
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
    else if (!in->inline_indefinite && collects(g, 1)) {
      g->collected = true;
      g->phase = GRID_LAYOUT;
      return answer_parent(g, step, in, 1, error);
    }
    else {
      if (!g->shimming) {
        /* Baseline content-alignment is padding, which the items it moves are laid out again with. */
        if ((r = baseline_shims(g, step, error)) != GLAY_OK) {
          return r;
        }
        for (size_t i = 0; i < g->count; i++) {
          GridItem * it = &g->items[i];
          it->content_shim = it->content_share ? glay_unit_from_raw(it->shim[0], in->clamped) : glay_unit_zero();
          g->shimming = g->shimming || glay_unit_to_raw(it->content_shim) != 0;
        }
        if (g->shimming) {
          continue;
        }
      }
      g->shimming = false;
      if ((r = size_rows(g, step, in, error)) != GLAY_OK) {
        return r;
      }
      /* 12.1, step 3: the columns again if the rows have changed what an item asks of them (once). */
      bool columns = false;
      for (size_t i = 0; g->phase == GRID_ROWS && i < g->count; i++) {
        columns = columns || g->items[i].want[0] || refits(&g->items[i]);
      }
      /* (given rows were known when the columns were sized) */
      if (g->rows_first) {
        g->phase = GRID_LANES_WIDTH;
        g->lane_which = 0;
        continue;
      }
      g->phase = (!g->lanes && columns && !given(g, 1)) || in->inline_indefinite ? GRID_RECHECK : GRID_LAYOUT;
    }
  }
  return GLAY_OK;
}

/* The sizing passes, begun again where an intrinsic automatic repetition needs it, until an item is asked for or the grid
   is sized. */
static GLAY_Result run_sizing(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  for (;;) {
    GLAY_Grid * g = *state;
    if (g->restart_repeats) {
      if ((r = grid_again(state, step, in, g->restart_repeats, NULL, g->probe_entries, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if ((r = size_grid(g, step, in, error)) != GLAY_OK || g->asked || g->refused || g->collected || !g->probe_repeats) {
      return r;
    }
    if ((r = probe_done(state, step, in, error)) != GLAY_OK) {
      return r;
    }
  }
}

GLAY_Result glay__grid_measure(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Unit * min_content,
    GLAY_Unit * max_content, bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  *min_content = *max_content = glay_unit_zero();
  if (!*state && (r = grid_start(state, step, in, error)) != GLAY_OK) {
    return r;
  }
  if ((r = run_sizing(state, step, in, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Grid * g = *state;
  *waiting = g->asked;
  /* A refused grid measures as nothing; a measure result carries no refusals, and the layout that uses it refuses. */
  if (!g->asked && !g->refused) {
    *min_content = g->content[0];
    *max_content = g->content[1];
  }
  return GLAY_OK;
}

/* Every item laid out: each placed in its area's block axis, by its margins, its baseline group or `align-self`. */
/* The items that share a column's baseline group placed in it: their baselines in one line, the group flush with the
   column's start (first baselines) or end (last). One that shares by its content keeps its place, and is laid out again
   with what its baseline lacks added to its padding. */
static GLAY_Result place_shared_columns(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in,
    GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  int64_t * most = NULL;
  for (size_t i = 0; i < g->count && !most; i++) {
    if (g->items[i].shares &&
        !(most = (int64_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[0] * 2, sizeof *most))) {
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    }
  }
  if (!most) {
    return GLAY_OK;
  }
  if (g->mixed || given(g, 0)) {
    int64_t * seeds = (int64_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[0] * 8, sizeof *seeds);
    if (!seeds) {
      a->free_fn(a->ctx, most);
      return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
    }
    glay__grid_seed_groups(g, 0, true, seeds);
    for (size_t t = 0; t < g->extent.tracks[0]; t++) {
      most[2 * t] = seeds[8 * t];
      most[2 * t + 1] = seeds[8 * t + 4];
    }
    a->free_fn(a->ctx, seeds);
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      if (!it->shares) {
        continue;
      }
      const bool last = it->shares == 2;
      const size_t column = (size_t)(last ? g->areas[i].end[0] - 1 : g->areas[i].start[0]);
      const int64_t size =
          glay_unit_to_raw(glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).inline_size);
      const int64_t outer = size + glay_unit_to_raw(glay_unit_add(it->margin[0], it->margin[1], in->clamped));
      GLAY_Unit from, extent;
      item_area(g, in, i, 0, &from, &extent);
      read_column_base(in, it, glay_layout_result_fragment(it->result));
      if (!it->shares) {
        if (!it->content_column) {
          it->offset_inline = glay_unit_add(glay_unit_add(from, align_item(g, in, it, 0, it->area_inline, glay_unit_from_raw(size, in->clamped)),
              in->clamped), it->margin[0], in->clamped);
        }
        continue;
      }
      const int64_t from_start = glay_unit_to_raw(it->margin[0]) + shared_baseline(in, it, size);
      const int64_t distance = last ? outer - from_start : from_start;
      int64_t * slot = &most[2 * column + (size_t)last];
      if (!pass) {
        *slot = distance > *slot ? distance : *slot;
        continue;
      }
      if (it->content_column) {
        it->column_shim = glay_unit_from_raw(*slot - distance, in->clamped);
        continue;
      }
      const int64_t shift = last ? glay_unit_to_raw(extent) - (*slot - distance) - outer : *slot - distance;
      it->offset_inline = glay_unit_add(
          glay_unit_add(from, glay_unit_from_raw(shift, in->clamped), in->clamped), it->margin[0], in->clamped);
    }
  }
  a->free_fn(a->ctx, most);
  return GLAY_OK;
}

static GLAY_Result position_items(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    if (it->baseline || it->content_share) {
      base_distances(in, it, glay_layout_result_fragment(it->result));
    }
  }
  if ((r = baseline_shims(g, step, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    const GLAY_Unit size =
        glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).block_size;
    GLAY_Unit from, extent, shift;
    if (late(it) && (!it->shares || it->content_column)) {
      const GLAY_Unit width = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).inline_size;
      item_area(g, in, i, 0, &from, &extent);
      shift = align_item(g, in, it, 0, it->area_inline, width);
      it->offset_inline = glay_unit_add(glay_unit_add(from, shift, in->clamped), it->margin[0], in->clamped);
    }
    if (g->lanes && g->stack == 1) {
      continue; /* glay__grid_lanes_finish() */
    }
    item_area(g, in, i, 1, &from, &extent);
    if (!it->baseline) {
      shift = align_item(g, in, it, 1, it->area_block, size);
    }
    else if (!glay__grid_baseline_group(it)) {
      shift = glay_unit_from_raw(it->shim[0], in->clamped);
    }
    else {
      shift = glay_unit_sub(it->area_block,
          glay_unit_from_raw(it->shim[0] + it->base_start[0] + it->base_end[0], in->clamped), in->clamped);
    }
    it->offset_block = glay_unit_add(glay_unit_add(from, shift, in->clamped), it->margin[2], in->clamped);
  }
  return g->lanes ? glay__grid_lanes_finish(g, glay_step_allocator(step), in, error) : GLAY_OK;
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
    if ((r = run_sizing(state, step, in, error)) != GLAY_OK) {
      return r;
    }
    g = *state;
    if (g->asked || g->refused || g->collected) {
      *waiting = g->asked;
      return GLAY_OK;
    }
  }
  else if (g->asking_own) {
    if ((r = own_answered(g, step, in, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (g->asked && g->items[g->next].lane_measure == 1) {
    GridItem * it = &g->items[g->next];
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered a measure with no sizes", NULL);
    }
    in->absorb(in->user, glay_measure_result_deps(res));
    *in->clamped = *in->clamped || glay_measure_result_clamped(res);
    it->min_content = glay_measure_result_min_content(res);
    it->max_content = glay_measure_result_max_content(res);
    it->grid = (GLAY_TableIntrinsic){{it->min_content, it->max_content}, glay__measure_result_table_automatic(res),
        glay__measure_result_table_edges(res)};
    it->lane_measure = 2;
    g->asked = false;
  }
  else if (g->asked) {
    GridItem * it = &g->items[g->next];
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return grid_fail(error, GLAY_ERR_INTERNAL, "A grid item answered with no layout", NULL);
    }
    in->absorb(in->user, glay_layout_result_deps(res));
    glay_layout_result_unref(it->result);
    it->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    g->asked = false;
    g->next++;
    it->baselines = item_baselines(in, it, glay_layout_result_fragment(res));
    if (g->lanes && !g->refilling) {
      const GLAY_LogicalSize size = glay_fragment_size_in(glay_layout_result_fragment(res), &in->flow);
      const int s = 2 * g->stack;
      const GLAY_Unit outer = glay_unit_add(glay_unit_add(g->stack ? size.block_size : size.inline_size, it->margin[s],
          in->clamped), it->margin[s + 1], in->clamped);
      if ((r = glay__grid_lanes_put(g, g->next - 1, glay_unit_to_raw(outer), error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (g->next == g->count && !g->columns_shared) {
    if ((r = place_shared_columns(g, step, in, error)) != GLAY_OK) {
      return r;
    }
    g->columns_shared = true;
    g->next = 0;
  }
  while (g->columns_shared && !g->refilling && g->next < g->count && glay_unit_to_raw(g->items[g->next].column_shim) == 0) {
    g->next++;
  }
  if (g->lanes && !g->refused && !g->refilling && g->next == g->count && !g->asked) {
    bool again = glay__grid_lanes_gaps(g);
    if ((r = glay__grid_lanes_baselines(g, glay_step_allocator(step), in, &again, error)) != GLAY_OK) {
      return r;
    }
    if (again) {
      g->refilling = true;
      g->next = 0;
    }
  }
  while (g->refilling && g->next < g->count && !g->items[g->next].lane_fill && !g->items[g->next].lane_again) {
    g->next++;
  }
  if (g->lanes && !g->next && !g->refused && (r = glay__grid_lanes_begin(g, step, in, error)) != GLAY_OK) {
    return r;
  }
  if (g->next < g->count && !g->refused) {
    /* In row lanes an item's width was found before it had rows. One whose width follows them, a subgrid of them or a box
       with a ratio, is measured again in the ones it has. */
    GridItem * it = &g->items[g->next];
    if (g->lanes && g->stack == 0 && !g->refilling && !it->lane_measure && it->fit && !it->ortho && !it->replaced &&
        (it->sub[1] || it->has_ratio)) {
      glay__grid_lanes_choose(g, g->next);
      it->lane_measure = 1;
      if ((r = ask_measure_item(g, step, in, true, error)) != GLAY_OK) {
        return r;
      }
      *waiting = g->asked;
      return GLAY_OK;
    }
    if ((r = ask_item(g, step, in, false, error)) != GLAY_OK) {
      return r;
    }
    *waiting = g->asked;
  }
  if (g->next == g->count && !g->asked && !g->refused) {
    return position_items(g, step, in, error);
  }
  return GLAY_OK;
}

const char * glay__grid_refused(const GLAY_Grid * g, const char ** step) {
  *step = g->step;
  return g->refused;
}

size_t glay__grid_count(const GLAY_Grid * g) {
  return g->refused || g->collected ? 0 : g->count;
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

void glay__grid_item_area(const GLAY_Grid * g, size_t index, GLAY_LogicalRect * area) {
  area->offset.inline_offset = g->start[0][g->areas[index].start[0]];
  area->offset.block_offset = g->start[1][g->areas[index].start[1]];
  area->size.inline_size = g->items[index].area_inline;
  area->size.block_size = g->items[index].area_block;
}

bool glay__grid_abspos_area(const GLAY_Grid * g, const GLAY_FlowProps * props, const GLAY_Box * box,
    GLAY_LogicalOffset content, const GLAY_GapSpan * rows, GLAY_LogicalRect * cb, bool * clamped) {
  GLAY_GridItemLines lines;
  GLAY_Unit * offset[2] = {&cb->offset.inline_offset, &cb->offset.block_offset};
  GLAY_Unit * size[2] = {&cb->size.inline_size, &cb->size.block_size};
  const GLAY_Unit origin[2] = {content.inline_offset, content.block_offset};
  if (g->refused) {
    return true;
  }
  const bool read = read_lines(props, box, &lines);
  for (int x = 0; x < 2; x++) {
    const int64_t before = g->extent.before[x];
    bool has[2];
    int64_t at[2];
    glay__grid_abspos_lines(&g->axis[x].lines, lines.start[x], lines.end[x], -before, g->extent.tracks[x] - before, has, at);
    GLAY_Unit from = *offset[x], to = glay_unit_add(*offset[x], *size[x], clamped);
    const bool placed = x && rows && g->extent.tracks[1]; /* the rows are where the fragments have them */
    if (has[0]) {
      const int64_t t = at[0] + before;
      from = glay_unit_add(origin[x], !placed ? g->edge[x][2 * t] : t < g->extent.tracks[1] ? rows[t].start : rows[t - 1].end, clamped);
    }
    if (has[1]) {
      const int64_t t = at[1] + before;
      to = glay_unit_add(origin[x], !placed ? g->edge[x][2 * t + 1] : t ? rows[t - 1].end : rows[0].start, clamped);
    }
    *offset[x] = from;
    *size[x] = glay_unit_max_of(glay_unit_sub(to, from, clamped), glay_unit_zero());
  }
  return read;
}

bool glay__grid_abspos_rows(const GLAY_Grid * g, const GLAY_FlowProps * props, const GLAY_Box * box) {
  const int64_t before = g->extent.before[1];
  GLAY_GridItemLines lines;
  bool has[2];
  int64_t at[2];
  if (g->refused || !read_lines(props, box, &lines)) {
    return false;
  }
  glay__grid_abspos_lines(&g->axis[1].lines, lines.start[1], lines.end[1], -before, g->extent.tracks[1] - before, has, at);
  return has[0] || has[1];
}

typedef struct UsedTracks {
  GLAY_FragmentTracks tracks; /* first: the block of memory is known by it */
  GLAY_Unit size[];
} UsedTracks;

GLAY_Result glay__grid_used_tracks(const GLAY_Allocator * a, const GLAY_Grid * g, GLAY_FragmentTracks ** out,
    GLAY_Error * error) {
  /* each within max_grid_tracks; a grid lanes container has none in its stacking axis */
  const size_t columns = g->lanes && g->stack == 0 ? 0 : g->extent.tracks[0],
               rows = g->lanes && g->stack == 1 ? 0 : g->extent.tracks[1];
  *out = NULL;
  if (g->refused) {
    return GLAY_OK;
  }
  UsedTracks * used = (UsedTracks *)a->calloc_fn(a->ctx, 1, sizeof *used + (columns + rows) * sizeof *used->size);
  if (!used) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory keeping a grid's tracks", NULL);
  }
  GLAY_FragmentTracks * t = &used->tracks;
  t->size = used->size;
  for (int x = 0; x < 2; x++) {
    t->subgrid[x] = g->sub[x];
    t->count[x] = (uint32_t)(x ? rows : columns);
    t->before[x] = g->extent.before[x];
    t->listed[x] = g->axis[x].template_tracks;
    if (t->count[x]) {
      memcpy(t->size + (x ? columns : 0), g->size[x], t->count[x] * sizeof *t->size);
    }
  }
  *out = t;
  return GLAY_OK;
}

bool glay__grid_clamped(const GLAY_Grid * g) {
  return !g->refused && g->extent.clamped;
}

GLAY_Unit glay__grid_end(const GLAY_Grid * g, int x) {
  return g->refused ? glay_unit_zero() : g->edge[x][2 * (size_t)g->extent.tracks[x] + 1];
}

GLAY_Unit glay__grid_block_extent(const GLAY_Grid * g) {
  return g->refused ? glay_unit_zero() : g->block_extent;
}

/* Item `i` of grid lanes, for the container's baselines. */
static GLAY_LaneBaseline lane_baseline(const void * data, size_t i, bool last) {
  const GridItem * it = &((const GLAY_Grid *)data)->items[i];
  const bool own = last ? it->baselines.has_last : it->baselines.has_first;
  const GLAY_Unit line = !own ? it->lane_synth : last ? it->baselines.last : it->baselines.first;
  return (GLAY_LaneBaseline){i, glay_unit_to_raw(it->offset_block) + glay_unit_to_raw(line), own};
}

/* 10.6: the baseline set comes from the first (last) row that holds any item. An item aligned on its first baseline
   there gives it, else one aligned on its last (the other way round for the container's last baseline); else the first of
   its items in grid order that has a baseline; else one is synthesized from the first item in grid order. An item
   spanning rows counts where its span starts, one aligned or read by its far side where it ends. */
size_t glay__grid_rows_baseline_item(const GLAY_Grid * g, size_t from, size_t to, bool last, bool * item_last) {
  size_t best[4] = {(size_t)-1, (size_t)-1, (size_t)-1, (size_t)-1};
  int32_t row = -1;
  *item_last = last;
  if (g->refused) {
    return (size_t)-1;
  }
  if (g->lanes && g->stack == 1) {
    return glay__grid_lanes_baseline_item(g, last, g->count, lane_baseline, g);
  }
  for (size_t i = 0; i < g->count; i++) {
    const int32_t at = last ? g->areas[i].end[1] - 1 : g->areas[i].start[1];
    if ((size_t)at >= from && (size_t)at <= to && (row < 0 || (last ? at > row : at < row))) {
      row = at;
    }
  }
  for (size_t i = 0; row >= 0 && i < g->count; i++) {
    const GridItem * it = &g->items[i];
    const int32_t start = g->areas[i].start[1], end = g->areas[i].end[1] - 1;
    int slot = -1;
    if (it->baseline && (it->baseline_last ? end : start) == row) {
      slot = it->baseline_last == last ? 0 : 1;
    }
    else if ((last ? end : start) == row) {
      slot = (last ? it->baselines.has_last : it->baselines.has_first) ? 2 : 3;
    }
    if (slot < 0) {
      continue;
    }
    /* Grid order within the row: the column, then order-modified document order. */
    size_t * at = &best[slot];
    if (*at == (size_t)-1 || (last ? g->areas[i].end[0] >= g->areas[*at].end[0]
                                   : g->areas[i].start[0] < g->areas[*at].start[0])) {
      *at = i;
    }
  }
  for (int slot = 0; slot < 4; slot++) {
    if (best[slot] != (size_t)-1) {
      *item_last = slot < 2 ? g->items[best[slot]].baseline_last : last;
      return best[slot];
    }
  }
  return (size_t)-1;
}

size_t glay__grid_baseline_item(const GLAY_Grid * g, bool last, bool * item_last) {
  return glay__grid_rows_baseline_item(g, 0, g->extent.tracks[1], last, item_last);
}

/* ---- for a break (grid_break.c) ---- */

bool glay__grid_subgrid_rows(const GLAY_FlowProps * props, const GLAY_Box * box) {
  return template_subgrid(computed(box, props->grid_template_rows));
}

size_t glay__grid_rows(const GLAY_Grid * g) {
  return g->refused ? 0 : g->extent.tracks[1];
}

bool glay__grid_row(const GLAY_Grid * g, size_t row, bool definite, GLAY_Unit * start, GLAY_Unit * end) {
  const GLAY_GridTrack * t = &g->tracks[1][row];
  *start = g->start[1][row];
  *end = glay_unit_add(*start, g->size[1][row], NULL);
  if (given(g, 1)) {
    return glay__subgrid_track(&g->parent->axis[1], (uint32_t)row)->grows; /* (its place is the parent's to change too) */
  }
  return t->min_kind != GLAY_BREADTH_LENGTH || (t->max_kind == GLAY_BREADTH_FLEX ? !definite : t->max_kind != GLAY_BREADTH_LENGTH);
}

bool glay__grid_rows_shared(const GLAY_Grid * g) {
  return given(g, 1);
}

void glay__grid_row_lines(const GLAY_Grid * g, size_t row, int64_t * above, int64_t * below) {
  *above = *below = 0;
  if (given(g, 1)) {
    int64_t start, end, unused;
    glay__subgrid_line(&g->parent->axis[1], (uint32_t)row, &start, &unused);
    glay__subgrid_line(&g->parent->axis[1], (uint32_t)row + 1, &unused, &end);
    *above = g->origin[1] + glay_unit_to_raw(g->start[1][row]) - start;
    *below = end - g->origin[1] - glay_unit_to_raw(glay_unit_add(g->start[1][row], g->size[1][row], NULL));
  }
}

bool glay__grid_item_shares(const GLAY_Grid * g, size_t index) {
  const GridItem * it = &g->items[index];
  return it->sub[1] && !it->ortho && !it->self_flipped[1] && it->told;
}

size_t glay__grid_item_rows(const GLAY_Grid * g, size_t index, size_t * count) {
  *count = (size_t)(g->areas[index].end[1] - g->areas[index].start[1]);
  return (size_t)g->areas[index].start[1];
}

const GLAY_ConstraintSpace * glay__grid_item_space(const GLAY_Grid * g, size_t index) {
  return &g->laid[index];
}

void glay__grid_item_as(const GLAY_Grid * g, const GLAY_FlowProps * props, const GMARK_CSS_Flow * flow, size_t index, GLAY_LayoutResult * result,
    GLAY_FlexPlaced * out) {
  GLAY_GridInput in;
  memset(&in, 0, sizeof in);
  in.props = props;
  in.flow = *flow;
  glay__grid_item(g, index, out);
  out->result = result;
  out->baselines = item_baselines(&in, &g->items[index], glay_layout_result_fragment(result));
}

int glay__grid_lanes_box(const GLAY_Box * box, const GLAY_FlowProps * p) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  if (!glay__grid_lanes_display(gmark_css_computed_root(style, p->display))) {
    return 0;
  }
  return glay__grid_lanes_direction(p, style).stack == 1 ? 1 : 2;
}

void glay__grid_reversed(const GLAY_Grid * g, bool * inline_axis, bool * block_axis) {
  const bool lanes = !g->refused && g->lanes;
  *inline_axis = lanes && (g->stack == 0 ? g->fill_reverse : g->track_reverse);
  *block_axis = lanes && (g->stack == 1 ? g->fill_reverse : g->track_reverse);
}

int glay__grid_lanes_axis(const GLAY_Grid * g) {
  return g->lanes && !g->refused ? (g->stack == 1 ? 1 : 2) : 0;
}

size_t glay__grid_lanes_lane(const GLAY_Grid * g, size_t index, size_t * span, bool * grows) {
  const size_t x = 1 - (size_t)g->stack;
  *span = g->areas[index].end[x] - g->areas[index].start[x];
  *grows = g->items[index].grows;
  return g->areas[index].start[x];
}

/* ---- what a break may let go and lay again (grid_break.c) ---- */

static GLAY_Unit laid_high(const GLAY_Grid * g, size_t index, const GLAY_LayoutResult * result) {
  return glay_fragment_size_in(glay_layout_result_fragment(result), &g->laid[index].flow).block_size;
}

/* Whether laying item `index` out in the space kept for it says all that its layout was: not where that space names what a later
   page has its own of. */
static bool lays_again(const GLAY_Grid * g, size_t index) {
  const GLAY_ConstraintSpace * s;
  if (!g->laid) {
    return false;
  }
  s = &g->laid[index];
  return !s->exclusions && !s->wrap && !s->placed && !s->stop_at && (!s->subgrid || s->subgrid == g->items[index].told);
}

void glay__grid_let_go(GLAY_Grid * g) {
  for (size_t i = 0, n = glay__grid_count(g); i < n; i++) {
    GridItem * it = &g->items[i];
    if (it->result && lays_again(g, i)) {
      it->high = laid_high(g, i, it->result);
      it->overfull = glay__row_item_overfull(it->result);
      glay_layout_result_unref(it->result);
      it->result = NULL;
    }
  }
}

bool glay__grid_item_held(const GLAY_Grid * g, size_t index) {
  return g->items[index].result != NULL;
}

bool glay__grid_item_take(GLAY_Grid * g, size_t index, GLAY_LayoutResult * result) {
  GridItem * it = &g->items[index];
  if (glay_unit_cmp(laid_high(g, index, result), it->high) != 0 || glay__row_item_overfull(result) != it->overfull) {
    return false;
  }
  it->result = glay_layout_result_ref(result);
  return true;
}

GLAY_Unit glay__grid_item_high(const GLAY_Grid * g, size_t index) {
  const GridItem * it = &g->items[index];
  return it->result ? laid_high(g, index, it->result) : it->high;
}

bool glay__grid_item_overfull(const GLAY_Grid * g, size_t index) {
  const GridItem * it = &g->items[index];
  return it->result ? glay__row_item_overfull(it->result) : it->overfull;
}

/* ---- gaps (CSS Gap Decorations 1) ---- */

GLAY_Result glay__grid_gaps(const GLAY_Grid * g, const GLAY_Allocator * a, GLAY_Unit inline_start, GLAY_Unit block_start,
    const GLAY_GridPart * part, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_Unit origin[2] = {inline_start, block_start};
  bool clamped = false; /* (what saturates here has saturated in the items' own places) */
  GLAY_GapSpan * gutters[2] = {NULL, NULL}, extent[2];
  uint32_t * live[2] = {NULL, NULL}; /* how many tracks before each one hold their place */
  GLAY_GapArea * areas = NULL;
  size_t count[2] = {0, 0}, held = 0, before = 0, all = 0;
  GLAY_Result r = GLAY_ERR_OOM;
  *out = NULL;
  if (g->refused || !g->extent.tracks[0] || !g->extent.tracks[1] || (part && !part->count)) {
    return GLAY_OK;
  }
  if (g->count && !(areas = (GLAY_GapArea *)a->malloc_fn(a->ctx, g->count * sizeof *areas))) {
    goto oom;
  }
  for (int x = 0; x < 2; x++) {
    const uint32_t tracks = g->extent.tracks[x];
    uint32_t n = 0;
    extent[x] = (GLAY_GapSpan){origin[x], origin[x]};
    if (!(gutters[x] = (GLAY_GapSpan *)a->malloc_fn(a->ctx, (size_t)tracks * sizeof *gutters[x])) ||
        !(live[x] = (uint32_t *)a->malloc_fn(a->ctx, ((size_t)tracks + 1) * sizeof *live[x]))) {
      goto oom;
    }
    for (uint32_t t = 0; t < tracks; t++) {
      live[x][t] = n;
      if (g->tracks[x][t].collapsed) {
        continue; /* the gutters on either side of it are one (CSS Grid 2, 7.2.3.2) */
      }
      all += x;
      if (x && part && (t < part->first || t - part->first >= part->count)) {
        before += t < part->first;
        continue; /* it is in another fragment */
      }
      const GLAY_Unit start = x && part ? glay_unit_add(origin[x], part->rows[t - part->first].start, &clamped)
                                        : glay_unit_add(origin[x], g->start[x][t], &clamped);
      const GLAY_Unit end = x && part   ? glay_unit_add(origin[x], part->rows[t - part->first].end, &clamped)
                            : given(g, x) ? glay_unit_add(origin[x], g->edge[x][2 * (size_t)t + 3], &clamped)
                                        : glay_unit_add(start, g->size[x][t], &clamped);
      if (n) {
        gutters[x][n - 1] = (GLAY_GapSpan){extent[x].end, start};
      }
      else {
        extent[x].start = start;
      }
      extent[x].end = end; /* (a subgrid's edge may be wider than its outer track) */
      n++;
    }
    live[x][tracks] = n;
    if (!n) {
      r = GLAY_OK; /* every track collapsed: there is nothing between them */
      goto done;
    }
    count[x] = n - 1;
    if (g->lanes && x == g->stack) {
      continue; /* its one track stands for no tracks: glay__grid_lanes_gaps_record() */
    }
    for (size_t i = 0; i < g->count; i++) {
      areas[i].start[x] = live[x][g->areas[i].start[x]];
      areas[i].end[x] = live[x][g->areas[i].end[x]]; /* (an item's tracks are not empty, so none collapses) */
    }
  }
  if (g->lanes) {
    const int x = 1 - g->stack;
    r = glay__grid_lanes_gaps_record(g, a, origin, live[x], gutters[x], (size_t)count[x] + 1, extent[x], part,
        x && part ? before : 0, x && part ? all - 1 : 0, limit, out, error);
    goto done;
  }
  /* Those that no row here is of are not here; of the others the rows that are not here are at its ends. */
  for (size_t i = 0; i < g->count; i++) {
    if (areas[i].start[1] < areas[i].end[1]) {
      areas[held++] = areas[i];
    }
  }
  r = glay__gaps_grid(a, (const GLAY_GapSpan * const *)gutters, count, before, extent, areas, held, limit, out, error);
  if (r == GLAY_OK && part) {
    /* "still consumes a gap decoration value": a gap that a break took is counted. */
    (*out)->total[GLAY_GAP_ROW] = all - 1;
  }
  goto done;
oom:
  grid_fail(error, r, "Out of memory recording a container's gaps", NULL);
done:
  for (int x = 0; x < 2; x++) {
    a->free_fn(a->ctx, gutters[x]);
    a->free_fn(a->ctx, live[x]);
  }
  a->free_fn(a->ctx, areas);
  return r;
}
