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
 * Grid lanes (CSS Grid Layout 3; design.md section 14): the parts of a grid container's algorithm (grid.c) that differ
 * where its items have tracks in one axis only, the grid axis, and stack in the other. The tracks of the grid axis are
 * sized with every `auto` item at every place it could take; the items are then placed one after the other, each in the
 * lanes whose running position is least, and laid out there before the next is placed.
 */

#include "grid_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"

#include <stdlib.h>
#include <string.h>

#include "../core/error_internal.h"
#include "../core/scale.h"

#include <ghoti.io/layout/length.h>

#define LANES_EMPTY INT64_MIN

static GLAY_Result lanes_fail(GLAY_Error * error, GLAY_Result result, const char * message) {
  glay__error_set(error, result, message, NULL);
  return result;
}

bool glay__grid_lanes_display(const GMARK_CSS_Value * display) {
  return display && (glay__gen_display_has(display, "grid-lanes") || glay__gen_display_has(display, "inline-grid-lanes"));
}

/* Whether a computed track list is absent or `none`. */
static bool no_tracks(const GMARK_CSS_Value * v) {
  return !v || glay__is_keyword(v, "none");
}

/* The words of a `grid-lanes-direction` value into `d`: the two reversals together are a list inside the list. */
static void direction_words(const GMARK_CSS_Value * v, GLAY_LanesDirection * d) {
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      direction_words(&v->children[i], d);
    }
    return;
  }
  d->stack = glay__is_keyword(v, "row") ? 0 : glay__is_keyword(v, "column") ? 1 : d->stack;
  d->fill_reverse = d->fill_reverse || glay__is_keyword(v, "fill-reverse");
  d->track_reverse = d->track_reverse || glay__is_keyword(v, "track-reverse");
}

GLAY_LanesDirection glay__grid_lanes_direction(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->grid_lanes_direction) : NULL;
  GLAY_LanesDirection d = {-1, false, false};
  if (v) {
    direction_words(v, &d);
  }
  if (d.stack < 0) {
    d.stack = style && no_tracks(gmark_css_computed_root(style, props->grid_template_columns)) &&
                      !no_tracks(gmark_css_computed_root(style, props->grid_template_rows))
                  ? 0
                  : 1;
  }
  return d;
}

/* The first lane of the `n`th place that `span` lanes could take, in the order an item looks: from the start, or with
   `track-reverse` from the end. Its own inverse. */
static uint32_t lanes_nth(const GLAY_Grid * g, uint32_t n, uint32_t span) {
  return g->track_reverse ? g->extent.tracks[1 - g->stack] - span - n : n;
}

/* The span of an item with no definite place in an axis, and whether it has none. */
static bool auto_span(const GLAY_GridLine * start, const GLAY_GridLine * end, uint32_t * span) {
  const bool definite = start->kind == GLAY_GRID_LINE_NUMBER || start->kind == GLAY_GRID_LINE_IDENT ||
                        end->kind == GLAY_GRID_LINE_NUMBER || end->kind == GLAY_GRID_LINE_IDENT;
  const GLAY_GridLine * s = start->kind == GLAY_GRID_LINE_SPAN ? start : end->kind == GLAY_GRID_LINE_SPAN ? end : NULL;
  int64_t n = s && !s->name ? s->n : 1;
  *span = n > GLAY_GRID_LINE_LIMIT ? (uint32_t)GLAY_GRID_LINE_LIMIT : n < 1 ? 1 : (uint32_t)n;
  return !definite;
}

GLAY_Result glay__grid_lanes_place(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridLines lines[2],
    const GLAY_GridItemLines * items, uint64_t max_tracks, uint64_t max_cells, GLAY_Error * error) {
  const int x = 1 - g->stack;
  GLAY_GridItemLines * fixed = NULL;
  GLAY_GridArea * placed = NULL;
  uint32_t widest = 0;
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  if (g->count && (!(fixed = (GLAY_GridItemLines *)a->calloc_fn(a->ctx, g->count, sizeof *fixed)) ||
                      !(placed = (GLAY_GridArea *)a->calloc_fn(a->ctx, g->count, sizeof *placed)))) {
    r = lanes_fail(error, GLAY_ERR_OOM, "Out of memory placing a grid lanes container's items");
    goto done;
  }
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    it->lane_auto = auto_span(&items[i].start[x], &items[i].end[x], &it->lane_span);
    if (g->probe_repeats && !it->lane_auto) {
      /* "Ignore explicit item placement": only how far it spans is kept. */
      const GLAY_GridLine * s = &items[i].start[x], * e = &items[i].end[x];
      if (s->kind == GLAY_GRID_LINE_NUMBER && e->kind == GLAY_GRID_LINE_NUMBER && s->n != e->n) {
        const int64_t span = s->n < e->n ? (int64_t)e->n - s->n : (int64_t)s->n - e->n;
        it->lane_span = span > GLAY_GRID_LINE_LIMIT ? (uint32_t)GLAY_GRID_LINE_LIMIT : (uint32_t)span;
      }
      it->lane_auto = true;
    }
    if (it->lane_auto) {
      widest = it->lane_span > widest ? it->lane_span : widest;
      continue;
    }
    fixed[n] = items[i];
    /* one line of the stacking axis for all: what is definite in both axes may overlap */
    fixed[n].start[g->stack] = (GLAY_GridLine){GLAY_GRID_LINE_NUMBER, 1, NULL, 0};
    fixed[n].end[g->stack] = (GLAY_GridLine){GLAY_GRID_LINE_AUTO, 0, NULL, 0};
    n++;
  }
  if ((r = glay__grid_place(a, lines, fixed, n, false, false, max_tracks, max_cells, placed, &g->extent, error)) != GLAY_OK) {
    goto done;
  }
  if (widest > g->extent.tracks[x] && g->sub[x]) {
    for (size_t i = 0; i < g->count; i++) { /* a subgrid adds no tracks (CSS Grid 2, #subgrid-implicit) */
      GridItem * it = &g->items[i];
      it->lane_span = it->lane_span > g->extent.tracks[x] ? g->extent.tracks[x] : it->lane_span;
    }
  }
  else if (widest > g->extent.tracks[x]) {
    if (widest > max_tracks) {
      r = lanes_fail(error, GLAY_ERR_LIMIT, "A grid lanes item spans more tracks than the limit");
      goto done;
    }
    g->extent.tracks[x] = widest;
  }
  g->extent.tracks[g->stack] = 1;
  g->extent.before[g->stack] = 0;
  n = 0;
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    GLAY_GridArea * area = &g->areas[i];
    area->start[g->stack] = 0;
    area->end[g->stack] = 1;
    if (it->lane_auto) {
      area->start[x] = 0;
      area->end[x] = (int32_t)it->lane_span;
    }
    else {
      area->start[x] = placed[n].start[x];
      area->end[x] = placed[n].end[x];
      it->lane_span = (uint32_t)(area->end[x] - area->start[x]);
      n++;
    }
  }
done:
  a->free_fn(a->ctx, fixed);
  a->free_fn(a->ctx, placed);
  return r;
}

GLAY_Result glay__grid_lanes_collapse(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridAxis * axis, GLAY_Error * error) {
  const int x = 1 - g->stack;
  const uint32_t tracks = g->extent.tracks[x];
  if (axis->fit_to <= axis->fit_from || !tracks) {
    return GLAY_OK;
  }
  uint8_t * taken = (uint8_t *)a->calloc_fn(a->ctx, tracks, 1);
  if (!taken) {
    return lanes_fail(error, GLAY_ERR_OOM, "Out of memory placing a grid lanes container's items");
  }
  /* "All tracks occupied by explicitly placed items are considered occupied. With the sum of the spans of all auto-placed
     items as N, all unoccupied tracks up to the Nth such track are considered occupied." */
  uint64_t spans = 0;
  for (size_t i = 0; i < g->count; i++) {
    if (g->items[i].lane_auto) {
      spans += g->items[i].lane_span;
    }
    else {
      for (int32_t t = g->areas[i].start[x]; t < g->areas[i].end[x]; t++) {
        taken[t] = 1;
      }
    }
  }
  for (uint32_t t = 0; t < tracks; t++) {
    const int64_t index = (int64_t)t - g->extent.before[x];
    if (!taken[t] && spans) {
      spans--;
    }
    else if (!taken[t]) {
      g->tracks[x][t].collapsed = index >= axis->fit_from && index < axis->fit_to;
    }
  }
  a->free_fn(a->ctx, taken);
  return GLAY_OK;
}

/* ---- the grid axis (CSS Grid 3, #track-sizing) ---- */

/* What an item asks of axis `x`, its baseline shim added where it shares a baseline along the rows. */
static GLAY_GridContribution lanes_ask(const GridItem * it, int x) {
  GLAY_GridContribution c = it->ask[x];
  if (!x) {
    c.minimum += it->lane_shim[0];
    c.min_content += it->lane_shim[1];
    c.max_content += it->lane_shim[2];
    c.floor += it->lane_shim[3];
  }
  return c;
}

/* Adds to `c` what brings a baseline from its distance to its item's edge to a group's: `by[0]` to what is asked at the
   min-content block size, `by[1]` at the max-content one. */
static void lanes_shim(GLAY_GridContribution * c, const int64_t by[2]) {
  c->minimum += by[0];
  c->min_content += by[0];
  c->max_content += by[1];
  c->floor += by[0];
}

/* The most of each contribution among `auto` items of one span, which place alike (#track-sizing-performance), and of one
   baseline-sharing kind along rows: none, first or last. Of one that shares, what each asks is kept without its baseline's
   distance, and `far` the farthest of those: what it adds to the shared baseline depends on the track. */
typedef struct LaneGroup {
  uint32_t span;
  bool automatic;
  int kind;
  int64_t far[2];
  GLAY_GridContribution most;
} LaneGroup;

static void most_of(GLAY_GridContribution * out, const GLAY_GridContribution * c) {
  out->minimum = c->minimum > out->minimum ? c->minimum : out->minimum;
  out->min_content = c->min_content > out->min_content ? c->min_content : out->min_content;
  out->max_content = c->max_content > out->max_content ? c->max_content : out->max_content;
  out->floor = c->floor > out->floor ? c->floor : out->floor;
}

static int group_cmp(const void * a, const void * b) {
  const LaneGroup * p = (const LaneGroup *)a, * q = (const LaneGroup *)b;
  if (p->span != q->span) {
    return p->span < q->span ? -1 : 1;
  }
  if (p->automatic != q->automatic) {
    return (int)p->automatic - (int)q->automatic;
  }
  return p->kind - q->kind;
}

/* Whether no collapsed track lies in the `span` tracks from `from` on: a collapsed track takes no `auto` item. */
static bool lanes_open(const GLAY_GridTrack * tracks, uint32_t from, uint32_t span) {
  for (uint32_t t = from; t < from + span; t++) {
    if (tracks[t].collapsed) {
      return false;
    }
  }
  return true;
}

/* ---- baselines along row lanes (#track-sizing, #grid-lanes-baseline-alignment) ---- */

/* The kind of baseline sharing an item takes part in along rows: 0 none, 1 flush with its first row's start, 2 with its
   last row's end. */
static int row_kind(const GridItem * it) {
  return it->baseline ? 1 + glay__grid_baseline_group(it) : 0;
}

/* `c`, what `it` asks of the rows, less its baseline's distance from the edge its group is flush with. */
static int64_t row_distance(const GridItem * it, int i) {
  return glay__grid_baseline_group(it) ? it->base_end[i] : it->base_start[i];
}

/* What each group shares at each grid line, [4 * line + 2 * (kind - 1) + pass]. The items of a row are those placed in it
   and every one with no definite place that could be (css-grid-3, #track-sizing: all of them contribute to every track
   they could take), as Chromium and web-platform-tests have it; so one of these adds to each row what the baseline there
   asks of it, not what the first row's does. */
static void row_baselines(const GLAY_Grid * g, const LaneGroup * groups, size_t kinds, int64_t * most) {
  const uint32_t tracks = g->extent.tracks[1];
  for (size_t i = 0; i < g->count; i++) {
    const GridItem * it = &g->items[i];
    if (!it->baseline || it->lane_auto) {
      continue;
    }
    const int k = glay__grid_baseline_group(it);
    int64_t * slot = &most[4 * (size_t)(k ? g->areas[i].end[1] : g->areas[i].start[1]) + 2 * (size_t)k];
    for (int c = 0; c < 2; c++) {
      /* (what its line shares, a subgrid's items' too) */
      const int64_t shared = row_distance(it, c) + it->shim[c];
      slot[c] = shared > slot[c] ? shared : slot[c];
    }
  }
  for (size_t n = 0; n < kinds; n++) {
    for (uint32_t t = 0; groups[n].kind && groups[n].span <= tracks && t <= tracks - groups[n].span; t++) {
      if (!lanes_open(g->tracks[1], t, groups[n].span)) {
        continue;
      }
      const int k = groups[n].kind - 1;
      int64_t * slot = &most[4 * (size_t)(k ? t + groups[n].span : t) + 2 * (size_t)k];
      for (int c = 0; c < 2; c++) {
        slot[c] = groups[n].far[c] > slot[c] ? groups[n].far[c] : slot[c];
      }
    }
  }
}

/* ---- baselines along column lanes (#grid-lanes-baseline-alignment) ---- */

/* Whether an item is aligned by a baseline in the grid axis of column lanes. */
static bool column_shares(const GridItem * it) {
  return (it->self[0].kind == GLAY_AK_BASELINE || it->self[0].kind == GLAY_AK_LAST_BASELINE) && !it->auto_margin[0] &&
         !it->auto_margin[1] && !it->sub[0];
}

/* Whether it is aligned at its area's end edge. */
static bool column_at_end(const GridItem * it) {
  return (it->self[0].kind == GLAY_AK_LAST_BASELINE) != (it->ortho && it->self_flipped[0]);
}

/* Whether an item is a subgrid whose items share a baseline along the columns. */
static bool sub_shares(const GLAY_Grid * g, size_t i) {
  for (size_t k = 0; g->items[i].sub[0] && k < glay__grid_sub_asks(g, i, 0); k++) {
    if (glay__grid_sub_ask(g, i, 0, k).group) {
      return true;
    }
  }
  return false;
}

/* The group that what a subgrid's item asks is of, as column_sizing_shims() numbers them. */
static size_t sub_key(const GLAY_Grid * g, const GridItem * it, const GLAY_SubgridAsk * e) {
  const size_t tracks = g->extent.tracks[0];
  return it->lane_auto ? tracks + (e->span <= tracks ? e->span : tracks) : (size_t)(e->group == 2 ? e->start + e->span - 1 : e->start);
}

/* What sharing a baseline adds to what each item asks of the columns. The items of one lane and one edge share; those with
   no definite place share among those of their span, as if in one track (#track-sizing-performance). */
static GLAY_Result column_sizing_shims(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int64_t ** groups,
    GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const size_t tracks = g->extent.tracks[0];
  int64_t * most = NULL;
  *groups = NULL;
  for (size_t i = 0; i < g->count; i++) {
    memset(g->items[i].lane_shim, 0, sizeof g->items[i].lane_shim);
  }
  for (size_t i = 0; i < g->count && !most; i++) {
    if ((column_shares(&g->items[i]) || sub_shares(g, i)) &&
        !(most = (int64_t *)a->calloc_fn(a->ctx, (2 * tracks + 1) * 8, sizeof *most))) {
      return lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
    }
  }
  if (!most) {
    return GLAY_OK;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      /* What the items of a subgrid ask share with the container's own, wherever the subgrid is (#track-sizing-subgrid). */
      for (size_t n = 0; !pass && it->sub[0] && n < glay__grid_sub_asks(g, i, 0); n++) {
        const GLAY_SubgridAsk e = glay__grid_sub_ask(g, i, 0, n);
        if (!e.group) {
          continue;
        }
        int64_t * slot = &most[8 * sub_key(g, it, &e) + 4 * (size_t)(e.group == 2)];
        for (int k = 0; k < 4; k++) {
          slot[k] = e.base[k] > slot[k] ? e.base[k] : slot[k];
        }
      }
      if (!column_shares(it)) {
        continue;
      }
      const bool end = column_at_end(it);
      const size_t key = it->lane_auto ? tracks + (it->lane_span <= tracks ? it->lane_span : tracks)
                                       : (size_t)(end ? g->areas[i].end[0] - 1 : g->areas[i].start[0]);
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
      const int64_t own[4] = {it->ask[0].minimum, it->ask[0].min_content, it->ask[0].max_content, it->ask[0].floor};
      for (int k = 0; k < 4; k++) {
        const int64_t from_start = glay_unit_to_raw(m[0].value) +
                                   glay__grid_column_distance(in, it, NULL, own[k] > margins ? own[k] - margins : 0);
        const int64_t distance = end ? own[k] - from_start : from_start;
        int64_t * slot = &most[8 * key + 4 * (size_t)end + (size_t)k];
        if (!pass) {
          *slot = distance > *slot ? distance : *slot;
        }
        else {
          it->lane_shim[k] = *slot - distance;
        }
      }
    }
  }
  *groups = most;
  return GLAY_OK;
}

/* Every item placed and laid out: put those that align by a baseline at the edge of their lanes that their group is at,
   those of one lane on one baseline. One alone is at that edge too, as in a grid. */
static GLAY_Result column_baselines(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridInput * in, GLAY_Error * error) {
  const size_t tracks = g->extent.tracks[0];
  int64_t * most = NULL;
  for (size_t i = 0; i < g->count && !most; i++) {
    if (column_shares(&g->items[i]) && !(most = (int64_t *)a->calloc_fn(a->ctx, tracks * 2 + 1, sizeof *most))) {
      return lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
    }
  }
  if (!most) {
    return GLAY_OK;
  }
  if (g->lane_most) {
    memcpy(most, g->lane_most, tracks * 2 * sizeof *most);
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      if (!column_shares(it)) {
        continue;
      }
      const bool end = column_at_end(it);
      const size_t column = (size_t)(end ? g->areas[i].end[0] - 1 : g->areas[i].start[0]);
      const int64_t size = glay_unit_to_raw(it->lane_box[0]);
      const int64_t from_start = glay_unit_to_raw(it->margin[0]) +
                                 glay__grid_column_distance(in, it, glay_layout_result_fragment(it->result), size);
      const int64_t distance = end ? size + glay_unit_to_raw(it->margin[0]) + glay_unit_to_raw(it->margin[1]) - from_start
                                   : from_start;
      int64_t * slot = &most[2 * column + end];
      if (!pass) {
        *slot = distance > *slot ? distance : *slot;
      }
      else {
        GLAY_Unit from, extent;
        glay__grid_column_area(g, in, i, &from, &extent);
        const int64_t edge = glay_unit_to_raw(from) + (end ? glay_unit_to_raw(extent) - *slot : *slot);
        it->offset_inline = glay_unit_add(glay_unit_from_raw(edge - from_start, in->clamped), it->margin[0], in->clamped);
      }
    }
  }
  a->free_fn(a->ctx, most);
  return GLAY_OK;
}

GLAY_Result glay__grid_lanes_baselines(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridInput * in, bool * again,
    GLAY_Error * error) {
  const size_t tracks = g->extent.tracks[0];
  bool shares = false;
  for (size_t i = 0; g->stack == 1 && i < g->count && !shares; i++) {
    shares = sub_shares(g, i);
  }
  if (!shares) {
    return GLAY_OK;
  }
  int64_t * seeds = (int64_t *)a->calloc_fn(a->ctx, tracks, 8 * sizeof *seeds);
  if (!seeds || (!g->lane_most && !(g->lane_most = (int64_t *)a->calloc_fn(a->ctx, tracks, 2 * sizeof *g->lane_most)))) {
    a->free_fn(a->ctx, seeds);
    return lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
  }
  glay__grid_seed_groups(g, 0, true, seeds);
  for (size_t t = 0; t < tracks; t++) {
    g->lane_most[2 * t] = seeds[8 * t];
    g->lane_most[2 * t + 1] = seeds[8 * t + 4];
  }
  a->free_fn(a->ctx, seeds);
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    if (!column_shares(it) || !it->result) {
      continue;
    }
    const bool end = column_at_end(it);
    const int64_t size = glay_unit_to_raw(glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).inline_size);
    const int64_t from_start =
        glay_unit_to_raw(it->margin[0]) + glay__grid_column_distance(in, it, glay_layout_result_fragment(it->result), size);
    const int64_t distance = end ? size + glay_unit_to_raw(it->margin[0]) + glay_unit_to_raw(it->margin[1]) - from_start : from_start;
    int64_t * slot = &g->lane_most[2 * (size_t)(end ? g->areas[i].end[0] - 1 : g->areas[i].start[0]) + end];
    *slot = distance > *slot ? distance : *slot;
  }
  /* A subgrid that was told other distances than these is told again. */
  bool other = false;
  for (size_t t = 0; g->made[0][1] && t < tracks; t++) {
    other = other || g->made[0][1]->track[t].most[0] != g->lane_most[2 * t] || g->made[0][1]->track[t].most[1] != g->lane_most[2 * t + 1];
  }
  if (other) {
    glay__subgrid_tracks_unref(g->made[0][1]);
    g->made[0][1] = NULL;
    for (size_t i = 0; i < g->count; i++) {
      g->items[i].lane_again = sub_shares(g, i);
    }
    *again = true;
  }
  return GLAY_OK;
}

GLAY_Result glay__grid_lanes_size(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x,
    const GLAY_GridSpace * space, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Limits * limits = glay_step_limits(step);
  const uint32_t tracks = g->extent.tracks[x];
  LaneGroup * groups = NULL;
  GLAY_GridContribution * all = NULL;
  size_t autos = 0, kinds = 0, n = 0;
  uint64_t total = 0;
  GLAY_Result r = GLAY_OK;
  int64_t * shared = NULL, * rows = NULL;
  bool row_sharing = false;
  if (x == 0 && g->stack == 1 && (r = column_sizing_shims(g, step, in, &shared, error)) != GLAY_OK) {
    return r;
  }
  /* A subgrid's items count as the container's own (CSS Grid 2, #subgrid-item-contribution). Those of one with no definite
     place are all asked for in every track it could take them to (CSS Grid 3, #track-sizing-subgrid). */
  for (size_t i = 0; i < g->count; i++) {
    const GridItem * it = &g->items[i];
    if (!it->want[x]) {
      continue;
    }
    if (it->sub[x]) {
      total += (uint64_t)glay__grid_sub_asks(g, i, x) * (it->lane_auto ? tracks : 1);
    }
    else if (it->lane_auto) {
      autos++;
    }
    else {
      total++;
    }
  }
  if (total > limits->max_grid_cells) {
    a->free_fn(a->ctx, shared);
    return lanes_fail(error, GLAY_ERR_LIMIT, "A grid lanes container's items have more places than the limit on grid cells");
  }
  if (autos && !(groups = (LaneGroup *)a->calloc_fn(a->ctx, autos, sizeof *groups))) {
    a->free_fn(a->ctx, shared);
    return lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
  }
  for (size_t i = 0; i < g->count; i++) {
    const GridItem * it = &g->items[i];
    if (it->want[x] && it->lane_auto && !it->sub[x]) {
      GLAY_GridContribution c = lanes_ask(it, x);
      LaneGroup one = {it->lane_span, c.automatic, x ? row_kind(it) : 0, {0, 0}, c};
      if (one.kind) {
        const int64_t less[2] = {-row_distance(it, 0), -row_distance(it, 1)};
        one.far[0] = -less[0];
        one.far[1] = -less[1];
        lanes_shim(&one.most, less);
      }
      groups[kinds++] = one;
    }
  }
  if (kinds > 1) {
    qsort(groups, kinds, sizeof *groups, group_cmp);
    size_t out = 0;
    for (size_t i = 1; i < kinds; i++) {
      if (!group_cmp(&groups[out], &groups[i])) {
        most_of(&groups[out].most, &groups[i].most);
        for (int c = 0; c < 2; c++) {
          groups[out].far[c] = groups[i].far[c] > groups[out].far[c] ? groups[i].far[c] : groups[out].far[c];
        }
      }
      else {
        groups[++out] = groups[i];
      }
    }
    kinds = out + 1;
  }
  for (size_t k = 0; k < kinds; k++) {
    total += groups[k].span <= tracks ? tracks - groups[k].span + 1 : 0;
  }
  for (size_t i = 0; x && i < g->count && !row_sharing; i++) {
    row_sharing = g->items[i].baseline;
  }
  if (total > limits->max_grid_cells) {
    r = lanes_fail(error, GLAY_ERR_LIMIT, "A grid lanes container's items have more places than the limit on grid cells");
  }
  else if (row_sharing && !(rows = (int64_t *)a->calloc_fn(a->ctx, 4 * ((size_t)tracks + 1), sizeof *rows))) {
    r = lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
  }
  else if (total && !(all = (GLAY_GridContribution *)a->calloc_fn(a->ctx, (size_t)total, sizeof *all))) {
    r = lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
  }
  if (r == GLAY_OK) {
    if (rows) {
      row_baselines(g, groups, kinds, rows);
    }
    for (size_t i = 0; i < g->count; i++) {
      const GridItem * it = &g->items[i];
      if (!it->want[x]) {
        continue;
      }
      if (it->sub[x]) {
        for (size_t k = 0; k < glay__grid_sub_asks(g, i, x); k++) {
          GLAY_SubgridAsk e = glay__grid_sub_ask(g, i, x, k);
          for (int j = 0; shared && e.group && j < 4; j++) {
            e.ask[j] += shared[8 * sub_key(g, it, &e) + 4 * (size_t)(e.group == 2) + (size_t)j];
          }
          if (shared && e.group) {
            memset(e.base, 0, sizeof e.base); /* (it is in the group's now) */
          }
          /* With no definite place, what a subgrid asks is asked in every track it could take it to, wherever it lies in the
             subgrid, and so is what its own edges take: a track gets "the largest margin/border/padding contribution of each
             edge" (#track-sizing-subgrid), also a track that an edge cannot reach, as Chromium and web-platform-tests have
             it. */
          const uint32_t reach = it->lane_auto ? e.span : e.start + e.span;
          for (uint32_t t = 0; t < (it->lane_auto ? tracks : 1) && reach + t <= tracks; t++) {
            const uint32_t start = it->lane_auto ? t : e.start;
            all[n++] = (GLAY_GridContribution){.start = start, .span = e.span,
                .minimum = e.ask[0] + e.base[0], .min_content = e.ask[1] + e.base[1], .max_content = e.ask[2] + e.base[2],
                .floor = e.ask[3] + e.base[3], .automatic = true, .edge = e.edges != 0};
          }
        }
      }
      else if (!it->lane_auto) {
        all[n] = lanes_ask(it, x);
        if (x && it->baseline) {
          const int k = glay__grid_baseline_group(it);
          const int64_t * line = &rows[4 * (size_t)(k ? g->areas[i].end[x] : g->areas[i].start[x]) + 2 * (size_t)k];
          const int64_t by[2] = {line[0] - row_distance(it, 0), line[1] - row_distance(it, 1)};
          lanes_shim(&all[n], by);
        }
        all[n].start = (uint32_t)g->areas[i].start[x];
        all[n++].span = it->lane_span;
      }
    }
    for (size_t k = 0; k < kinds; k++) {
      for (uint32_t t = 0; groups[k].span <= tracks && t <= tracks - groups[k].span; t++) {
        if (lanes_open(g->tracks[x], t, groups[k].span)) {
          all[n] = groups[k].most;
          if (groups[k].kind) {
            const int kind = groups[k].kind - 1;
            lanes_shim(&all[n], &rows[4 * (size_t)(kind ? t + groups[k].span : t) + 2 * (size_t)kind]);
          }
          all[n].start = t;
          all[n++].span = groups[k].span;
        }
      }
    }
    r = glay__grid_size_tracks(a, g->tracks[x], tracks, all, n, space, limits->max_grid_cells / 4, error);
  }
  a->free_fn(a->ctx, all);
  a->free_fn(a->ctx, groups);
  a->free_fn(a->ctx, shared);
  a->free_fn(a->ctx, rows);
  return r;
}

/* ---- the stacking axis (CSS Grid 3, #grid-lanes-layout-algorithm) ---- */

static void lanes_reset(GLAY_Grid * g) {
  const uint32_t tracks = g->extent.tracks[1 - g->stack];
  g->cursor = 0;
  g->lane_extent = 0;
  g->lane_work = 0;
  for (uint32_t t = 0; t < tracks; t++) {
    g->running[t] = 0;
    g->reach[t] = LANES_EMPTY;
  }
  for (size_t i = 0; i < g->count; i++) {
    g->items[i].lane_placed = false;
  }
}

/* `fit-tolerance` in the grid axis, `basis` its size for a percentage (NULL: none, and it is zero). */
static GLAY_Result lanes_tolerance(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Unit * basis, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, in->props->fit_tolerance));
  GLAY_Unit out = glay_unit_zero();
  bool resolved = true;
  GLAY_Result r = GLAY_OK;
  if (v && glay__is_keyword(v, "infinite")) {
    g->tolerance = INT64_MAX;
    return GLAY_OK;
  }
  if (!v || glay__is_keyword(v, "normal")) {
    /* "Resolves to a used value of 1em in grid lanes layout". */
    v = glay__value_single(gmark_css_computed_root(style, in->props->font_size));
  }
  if (v) {
    r = glay__grid_length(in, v, basis, g->zoom, &out, &resolved, error);
  }
  g->tolerance = r == GLAY_OK && resolved && glay_unit_to_raw(out) > 0 ? glay_unit_to_raw(out) : 0;
  return r;
}

GLAY_Result glay__grid_lanes_begin(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const int x = 1 - g->stack;
  const uint32_t tracks = g->extent.tracks[x];
  GLAY_Result r;
  g->lane_gap = 0;
  if (g->gap_value[g->stack]) {
    const GLAY_Unit zero = glay_unit_zero();
    const GLAY_Unit * basis = g->stack == 0                                      ? &in->content_inline
                              : in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value
                                                                              : &zero;
    GLAY_Unit gap;
    bool resolved;
    if ((r = glay__grid_length(in, g->gap_value[g->stack], basis, g->zoom, &gap, &resolved, error)) != GLAY_OK) {
      return r;
    }
    g->lane_gap = glay_unit_to_raw(gap);
  }
  GLAY_Unit size = g->total[x];
  if (x == 0) {
    size = in->content_inline;
  }
  else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
    /* (through a ratio, not below what the rows take, which the maximum caps) */
    size = in->content_block->value;
    if (in->block_floor) {
      const GLAY_Unit floor = in->has_max ? glay_unit_min_of(g->total[x], in->max_block) : g->total[x];
      size = glay_unit_max_of(size, floor);
    }
  }
  else if ((r = glay__block_held(&in->calc, size, in->has_max ? &in->max_block : NULL, in->min_block, &size, in->clamped,
                error)) != GLAY_OK) {
    return r; /* the percentage is of the size the container takes, within its limits */
  }
  if ((r = lanes_tolerance(g, in, &size, error)) != GLAY_OK) {
    return r;
  }
  if (!g->running && tracks &&
      (!(g->running = (int64_t *)a->calloc_fn(a->ctx, tracks, sizeof *g->running)) ||
          !(g->reach = (int64_t *)a->calloc_fn(a->ctx, tracks, sizeof *g->reach)))) {
    return lanes_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid lanes container out");
  }
  lanes_reset(g);
  return GLAY_OK;
}

/* The largest running position of the lanes `from` to `from + span`. */
static int64_t lanes_top(const GLAY_Grid * g, uint32_t from, uint32_t span) {
  int64_t top = INT64_MIN;
  for (uint32_t t = from; t < from + span; t++) {
    top = g->running[t] > top ? g->running[t] : top;
  }
  return top;
}

void glay__grid_lanes_choose(GLAY_Grid * g, size_t i) {
  const GridItem * it = &g->items[i];
  const int x = 1 - g->stack;
  const uint32_t tracks = g->extent.tracks[x], span = it->lane_span;
  if (!it->lane_auto || span > tracks) {
    return;
  }
  int64_t best = INT64_MAX;
  for (uint32_t n = 0; n <= tracks - span; n++) {
    const uint32_t t = lanes_nth(g, n, span);
    if (lanes_open(g->tracks[x], t, span)) {
      const int64_t top = lanes_top(g, t, span);
      best = top < best ? top : best;
    }
  }
  const int64_t limit = g->tolerance > INT64_MAX - best ? INT64_MAX : best + g->tolerance;
  uint32_t first = UINT32_MAX, at = UINT32_MAX;
  for (uint32_t n = 0; n <= tracks - span && at == UINT32_MAX; n++) {
    const uint32_t t = lanes_nth(g, n, span);
    if (lanes_open(g->tracks[x], t, span) && lanes_top(g, t, span) <= limit) {
      first = first == UINT32_MAX ? n : first;
      at = n >= g->cursor ? n : at;
    }
  }
  at = lanes_nth(g, at != UINT32_MAX ? at : first != UINT32_MAX ? first : 0, span);
  g->areas[i].start[x] = (int32_t)at;
  g->areas[i].end[x] = (int32_t)(at + span);
}

/* The size of the tracks of the grid axis that the `span` from `from` on take. */
static int64_t lanes_width(const GLAY_Grid * g, uint32_t from, uint32_t span) {
  int64_t size = 0;
  for (uint32_t t = from; t < from + span; t++) {
    size += g->tracks[1 - g->stack][t].base;
  }
  return size;
}

/* Whether nothing placed before item `i` lies in the `span` lanes from `from` on between `at` and `at + size`. */
static bool lanes_free(GLAY_Grid * g, size_t i, uint32_t from, uint32_t span, int64_t at, int64_t size) {
  const int x = 1 - g->stack;
  g->lane_work += i;
  for (size_t k = 0; k < i; k++) {
    const GridItem * it = &g->items[k];
    if (it->lane_placed && (uint32_t)g->areas[k].start[x] < from + span && (uint32_t)g->areas[k].end[x] > from && it->lane_taken &&
        it->lane_at < at + size && at < it->lane_at + it->lane_taken) {
      return false;
    }
  }
  return true;
}

/* Whether a space that ends at `end` was skipped: in one of the `span` lanes from `from` on something placed lies after
   it. Where every one of them is only open there, nothing was skipped (as Chromium has it of lanes open and skipped
   together: one skipped is enough). */
static bool lanes_skipped(const GLAY_Grid * g, uint32_t from, uint32_t span, int64_t end) {
  for (uint32_t t = from; t < from + span; t++) {
    if (end <= g->running[t]) {
      return true;
    }
  }
  return false;
}

/* `grid-auto-flow: dense` (#grid-lanes-dense-packing): the highest space skipped before that item `i`, `size` long with
   its gap, fits, in lanes of the same size as its own; the start-most of those within the tolerance of the highest. Its
   area is moved there and `*at` set; false where there is none. An item with a definite place backfills in its own lanes
   alone (that is its placement), as Chromium has it. */
static bool lanes_backfill(GLAY_Grid * g, size_t i, int64_t size, int64_t * at) {
  const int x = 1 - g->stack;
  const uint32_t tracks = g->extent.tracks[x], span = g->items[i].lane_span;
  const uint32_t own = (uint32_t)g->areas[i].start[x];
  const int64_t top = lanes_top(g, own, span), width = lanes_width(g, own, span);
  int64_t best = INT64_MAX;
  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t n = 0; n <= tracks - span; n++) {
      const uint32_t t = lanes_nth(g, n, span);
      if ((!g->items[i].lane_auto && t != own) || !lanes_open(g->tracks[x], t, span) || lanes_width(g, t, span) != width) {
        continue;
      }
      int64_t found = INT64_MAX;
      /* A space starts at the container's edge or where an item ends. */
      for (size_t k = 0; k <= i; k++) {
        const GridItem * it = &g->items[k < i ? k : 0];
        const int64_t y = k == i ? 0 : it->lane_at + it->lane_taken;
        /* Higher than where the item would lie, or as high in lanes nearer the start. */
        const bool early = y < top || (y == top && (g->track_reverse ? t > own : t < own));
        if ((k < i && !it->lane_placed) || y < 0 || !early || y >= found) {
          continue;
        }
        if (lanes_skipped(g, t, span, y + size) && lanes_free(g, i, t, span, y, size)) {
          found = y;
        }
      }
      if (found == INT64_MAX) {
        continue;
      }
      if (!pass) {
        best = found < best ? found : best;
      }
      else if (found <= (g->tolerance > INT64_MAX - best ? INT64_MAX : best + g->tolerance)) {
        g->areas[i].start[x] = (int32_t)t;
        g->areas[i].end[x] = (int32_t)(t + span);
        *at = found;
        return true;
      }
    }
    if (best == INT64_MAX) {
      break;
    }
  }
  return false;
}

GLAY_Result glay__grid_lanes_put(GLAY_Grid * g, size_t i, int64_t outer, GLAY_Error * error) {
  GridItem * it = &g->items[i];
  const int x = 1 - g->stack;
  const uint32_t from = (uint32_t)g->areas[i].start[x], span = it->lane_span;
  const int64_t size = outer > 0 ? outer : 0;
  int64_t at = 0;
  it->lane_size = size;
  /* A negative margin box takes back the gap after it, down to where it was put and no further: the browsers, against the
     text, which floors the size alone at zero (#grid-lanes-layout-algorithm). */
  it->lane_taken = outer > -g->lane_gap ? outer + g->lane_gap : 0;
  if (g->dense && span <= g->extent.tracks[x] && lanes_backfill(g, i, size + g->lane_gap, &at)) {
    bool clamped = false; /* (two track starts, which were in range) */
    /* (the running positions and the cursor stay as they were before it) */
    const uint32_t to = (uint32_t)g->areas[i].start[x];
    if (x == 0) {
      /* It was laid out against the lanes it was first given, which are as large: move it over. */
      it->offset_inline = glay_unit_from_raw(glay_unit_to_raw(it->offset_inline) + glay_unit_to_raw(g->start[0][to]) -
                                                 glay_unit_to_raw(g->start[0][from]), &clamped);
    }
    for (uint32_t t = to; t < to + span; t++) {
      const int64_t end = at + size;
      if (at + it->lane_taken > g->running[t]) {
        g->running[t] = at + it->lane_taken;
        g->reach[t] = end;
      }
    }
    it->lane_at = at;
    it->lane_placed = true;
    g->lane_extent = at + size > g->lane_extent ? at + size : g->lane_extent;
    return GLAY_OK;
  }
  if (g->lane_work > (uint64_t)1 << 28) {
    return lanes_fail(error, GLAY_ERR_LIMIT, "Dense packing of grid lanes needs more work than the limit");
  }
  at = lanes_top(g, from, span);
  const int64_t end = at + size;
  for (uint32_t t = from; t < from + span; t++) {
    g->running[t] = at + it->lane_taken;
    g->reach[t] = end;
  }
  if (it->lane_auto) {
    g->cursor = lanes_nth(g, from, span) + span;
  }
  it->lane_at = at;
  it->lane_placed = true;
  g->lane_extent = end > g->lane_extent ? end : g->lane_extent;
  return GLAY_OK;
}

/* Whether a self-alignment value stretches an item over the gap after it: `normal` does not in the stacking axis. */
static bool fills(const GridItem * it, int s) {
  return it->self[s].kind == GLAY_AK_STRETCH && !it->replaced;
}

bool glay__grid_lanes_gaps(GLAY_Grid * g) {
  const int s = g->stack, x = 1 - s;
  bool any = false;
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    const int64_t end = it->lane_at + it->lane_size;
    /* The nearest item after it in one of its lanes, or else the end of the stacking range (#stacking-self-alignment). */
    int64_t limit = g->lane_extent;
    for (size_t k = 0; k < g->count; k++) {
      const GridItem * next = &g->items[k];
      if (k != i && next->lane_at >= end && g->areas[k].start[x] < g->areas[i].end[x] &&
          g->areas[k].end[x] > g->areas[i].start[x] && next->lane_at - g->lane_gap < limit) {
        limit = next->lane_at - g->lane_gap;
      }
    }
    it->lane_free = limit > end ? limit - end : 0;
    it->lane_fill = it->lane_free > 0 && fills(it, s);
    any = any || it->lane_fill;
  }
  return any;
}

/* Whether `other` was put before `it` in a lane they share: higher in the stacking axis, or as high and earlier in the
   order they are placed in, as where a negative margin takes back what an item took. */
static bool placed_before(const GridItem * other, size_t k, const GridItem * it, size_t i) {
  return other->lane_at < it->lane_at || (other->lane_at == it->lane_at && k < i);
}

size_t glay__grid_lanes_baseline_item(const GLAY_Grid * g, bool last, size_t n, GLAY_LaneBaselineAt * get,
    const void * data) {
  const int x = 0;
  size_t best = (size_t)-1;
  int64_t at = 0;
  bool own = false;
  for (size_t a = 0; a < n; a++) {
    const GLAY_LaneBaseline one = get(data, a, last);
    const size_t i = one.item;
    const GridItem * it = &g->items[i];
    bool outer = false; /* the first (last) placed in one of its lanes */
    for (int32_t t = g->areas[i].start[x]; t < g->areas[i].end[x] && !outer; t++) {
      outer = true;
      for (size_t b = 0; b < n && outer; b++) {
        const size_t k = get(data, b, last).item;
        if (k != i && g->areas[k].start[x] <= t && g->areas[k].end[x] > t) {
          outer = last ? placed_before(&g->items[k], k, it, i) : placed_before(it, i, &g->items[k], k);
        }
      }
    }
    if (!outer || (own && !one.own)) {
      continue;
    }
    if (best == (size_t)-1 || (one.own && !own) || (last ? one.at > at : one.at < at)) {
      best = i;
      at = one.at;
      own = one.own;
    }
  }
  return best;
}

/* What a value means in the stacking axis where the items fill it from its end: `normal`, `stretch` and `flow-start`
   are that end and `flow-end` the start, and a distributed value's fallback is "safe flow-start" (CSS Box Alignment 3,
   #positional-values: they follow the placement direction). `start`, `end` and the rest name the writing mode's edges.
   Where a `safe` value overflows `free` space it is the filling end too (as Chromium). */
static GLAY_FlexAlign filling(const GLAY_FlexAlign * align, int64_t free) {
  GLAY_FlexAlign a = *align;
  if (a.safety == GLAY_ALIGN_SAFE && free < 0) {
    return (GLAY_FlexAlign){GLAY_AK_FLOW_END, GLAY_ALIGN_DEFAULT};
  }
  switch (a.kind) {
  case GLAY_AK_AUTO:
  case GLAY_AK_NORMAL:
  case GLAY_AK_STRETCH:
  case GLAY_AK_FLOW_START:
    a.kind = GLAY_AK_FLOW_END;
    break;
  case GLAY_AK_FLOW_END:
    a.kind = GLAY_AK_FLOW_START;
    break;
  case GLAY_AK_BETWEEN:
    a = (GLAY_FlexAlign){GLAY_AK_FLOW_END, GLAY_ALIGN_SAFE};
    break;
  default:
    break;
  }
  return a;
}

GLAY_Result glay__grid_lanes_finish(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridInput * in,
    GLAY_Error * error) {
  const int s = g->stack;
  GLAY_Unit range = glay_unit_from_raw(g->lane_extent, in->clamped), size = range;
  GLAY_Result r;
  if (s == 0) {
    size = in->content_inline;
  }
  else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
    size = in->content_block->value;
  }
  else if ((r = glay__block_held(&in->calc, range, in->has_max ? &in->max_block : NULL, in->min_block, &size, in->clamped,
                error)) != GLAY_OK) {
    return r;
  }
  /* The stacking range is aligned as a whole (#stacking-content-alignment): a distributed value falls back. */
  const int64_t free = glay_unit_to_raw(size) - g->lane_extent;
  const GLAY_AlignAxis axis = {false, g->left[s], false};
  const GLAY_FlexAlign content = g->fill_reverse ? filling(&g->content_align[s], free) : g->content_align[s];
  int64_t lead = 0, between = 0;
  if (!glay__align_gutters(content.kind, free, 1, &lead, &between)) {
    lead = glay__align_shift(&content, &axis, free);
  }
  const GLAY_Unit shift = glay_unit_from_raw(lead, in->clamped), end = glay_unit_add(shift, range, in->clamped);
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    const GLAY_LogicalSize box = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow);
    it->lane_box[0] = box.inline_size;
    it->lane_box[1] = box.block_size;
    it->lane_synth = glay__synthesized_item_baseline(&in->flow, box.block_size, in->clamped);
    if (g->fill_reverse) {
      /* The margin box, and the space it is aligned in, are turned about the middle of the stacking range: the space
         is then before it. */
      /* (the margin box's own size, which may be less than nothing and moved no lane back) */
      const int64_t outer = it->lane_fill
                                ? it->lane_size + it->lane_free
                                : glay_unit_to_raw(glay_unit_add(it->lane_box[s],
                                      glay_unit_add(it->margin[2 * s], it->margin[2 * s + 1], in->clamped), in->clamped));
      it->lane_at = g->lane_extent - it->lane_at - outer - (it->lane_fill ? 0 : it->lane_free);
    }
    const GLAY_FlexAlign self = g->fill_reverse ? filling(&it->self[s], it->lane_free) : it->self[s];
    const int64_t own = it->lane_fill ? 0 : glay__align_shift(&self, &(GLAY_AlignAxis){false, g->left[s], it->self_flipped[s]},
                                          it->lane_free);
    const GLAY_Unit at = glay_unit_add(glay_unit_add(shift, glay_unit_from_raw(it->lane_at + own, in->clamped), in->clamped),
        it->margin[2 * s], in->clamped);
    *(s ? &it->offset_block : &it->offset_inline) = at;
  }
  if (s == 1 && (r = column_baselines(g, a, in, error)) != GLAY_OK) {
    return r;
  }
  /* The two lines of the stacking axis are the range's edges (#abspos). */
  g->edge[s][0] = g->edge[s][1] = shift;
  g->edge[s][2] = g->edge[s][3] = end;
  g->start[s][0] = shift;
  /* A gap of the grid axis runs to the content box's edges where the stacking range is not packed away from them
     (`normal` and `stretch`, and a container with no items), and with the range where it is. */
  const bool fills_box = !g->count || g->content_align[s].kind == GLAY_AK_NORMAL || g->content_align[s].kind == GLAY_AK_STRETCH;
  g->lane_from = fills_box ? glay_unit_zero() : shift;
  g->lane_to = fills_box ? glay_unit_max_of(size, end) : end;
  if (s == 1) {
    g->block_extent = range;
  }
  return GLAY_OK;
}

GLAY_GapSpan glay__grid_lanes_range(const GLAY_Grid * g) {
  return (GLAY_GapSpan){g->lane_from, g->lane_to};
}

GLAY_Unit glay__grid_lanes_gap(const GLAY_Grid * g) {
  return glay_unit_from_raw(g->lane_gap, NULL);
}

/* ---- gaps (CSS Gap Decorations 1) ---- */

GLAY_Result glay__grid_lanes_gaps_record(const GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_Unit origin[2],
    const uint32_t * live, const GLAY_GapSpan * gutters, size_t tracks, GLAY_GapSpan extent, const GLAY_GridPart * part,
    size_t before, size_t all, uint64_t limit,
    GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const int s = g->stack, x = 1 - s;
  bool clamped = false; /* (what saturates here has saturated in the items' own places) */
  GLAY_LaneItem * items = NULL;
  size_t * skipped = NULL, * whole = NULL;
  GLAY_Result r;
  const size_t count = part ? part->piece_count : g->count;
  if (count && !(items = (GLAY_LaneItem *)a->calloc_fn(a->ctx, count, sizeof *items))) {
    return lanes_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps");
  }
  const GLAY_Unit shift = g->start[s][0];
  size_t held = 0;
  for (size_t n = 0; n < count; n++) {
    const GLAY_LanePiece * piece = part ? &part->pieces[n] : NULL;
    const size_t i = piece ? piece->item : n;
    const GridItem * it = &g->items[i];
    GLAY_LaneItem * to = &items[held];
    GLAY_Unit offset[2] = {it->offset_inline, it->offset_block}, box_size[2] = {it->lane_box[0], it->lane_box[1]},
              margin[4];
    memcpy(margin, it->margin, sizeof margin);
    if (piece) {
      offset[1] = piece->top;
      box_size[1] = piece->size;
      margin[2] = piece->begins ? margin[2] : glay_unit_zero();
      margin[3] = piece->ends ? margin[3] : glay_unit_zero();
    }
    to->start = live[g->areas[i].start[x]];
    to->end = live[g->areas[i].end[x]];
    if (to->start == to->end) {
      continue; /* none of its rows is here */
    }
    held++;
    to->at = piece && s ? glay_unit_add(origin[s], glay_unit_sub(offset[s], margin[2], &clamped), &clamped)
                        : glay_unit_add(origin[s], glay_unit_add(shift, glay_unit_from_raw(it->lane_at, &clamped), &clamped), &clamped);
    to->margin.start = glay_unit_add(origin[s], glay_unit_sub(offset[s], margin[2 * s], &clamped), &clamped);
    if (piece && s && piece->begins) {
      /* The gap before an item lies before what it was placed in, not before where its alignment in that put it
         (`fill-reverse` has the free space before it). */
      const GLAY_Unit own = glay_unit_sub(glay_unit_sub(it->offset_block, it->margin[2], &clamped),
          glay_unit_add(shift, glay_unit_from_raw(it->lane_at, &clamped), &clamped), &clamped);
      to->at = glay_unit_sub(to->at, own, &clamped);
      to->leads = true;
    }
    /* (where negative margins leave less than nothing, the end lies before the start) */
    const GLAY_Unit outer = it->lane_fill && !(piece && s) ? glay_unit_from_raw(it->lane_size + it->lane_free, &clamped)
                                          : glay_unit_add(box_size[s],
                                                glay_unit_add(margin[2 * s], margin[2 * s + 1], &clamped), &clamped);
    to->margin.end = glay_unit_add(to->margin.start, outer, &clamped);
    const GLAY_Unit ax = glay_unit_add(origin[x], offset[x], &clamped), al = glay_unit_add(origin[s], offset[s], &clamped);
    to->across = (GLAY_GapSpan){ax, glay_unit_add(ax, box_size[x], &clamped)};
    to->along = (GLAY_GapSpan){al, glay_unit_add(al, box_size[s], &clamped)};
  }
  /* The gaps between the items of a column that a break leaves in other fragments are counted: how many of each track's items
     are before the first of those here, and how many it has in all. */
  if (part && s && tracks) {
    int64_t * first = (int64_t *)a->calloc_fn(a->ctx, tracks, sizeof *first);
    skipped = (size_t *)a->calloc_fn(a->ctx, tracks, sizeof *skipped);
    whole = (size_t *)a->calloc_fn(a->ctx, tracks, sizeof *whole);
    if (!first || !skipped || !whole) {
      a->free_fn(a->ctx, first);
      r = lanes_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps");
      goto done;
    }
    for (size_t t = 0; t < tracks; t++) {
      first[t] = INT64_MAX;
    }
    for (size_t n = 0; n < count; n++) {
      const size_t i = part->pieces[n].item;
      for (uint32_t t = live[g->areas[i].start[x]]; t < live[g->areas[i].end[x]]; t++) {
        first[t] = g->items[i].lane_at < first[t] ? g->items[i].lane_at : first[t];
      }
    }
    for (size_t i = 0; i < g->count; i++) {
      for (uint32_t t = live[g->areas[i].start[x]]; t < live[g->areas[i].end[x]]; t++) {
        whole[t]++;
        skipped[t] += g->items[i].lane_at < first[t];
      }
    }
    a->free_fn(a->ctx, first);
  }
  const GLAY_GapSpan range = part && s ? part->range : (GLAY_GapSpan){g->lane_from, g->lane_to};
  r = glay__gaps_lanes(a, gutters, tracks, extent,
      (GLAY_GapSpan){glay_unit_add(origin[s], range.start, &clamped), glay_unit_add(origin[s], range.end, &clamped)},
      glay_unit_from_raw(g->lane_gap, &clamped), s ? GLAY_GAP_ROW : GLAY_GAP_COLUMN, g->fill_reverse, g->track_reverse, items, held,
      &(GLAY_GapNumbering){before, all, skipped, whole}, limit, out, error);
done:
  a->free_fn(a->ctx, skipped);
  a->free_fn(a->ctx, whole);
  a->free_fn(a->ctx, items);
  return r;
}
