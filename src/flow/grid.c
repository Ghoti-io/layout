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
  GLAY_FlexAlign self[2];      /* its `justify-self` and `align-self`, `auto` being the container's `*-items` */
  bool stretch[2];             /* that value stretches an automatic size */
  bool fit;                    /* its inline size is found from its own content (fit-content, or a keyword) */
  bool self_flipped[2];        /* its own start side along the axis is the container's end side */
  bool auto_margin[4];         /* which of `margin` are `auto` */
  bool baseline;               /* it takes part in baseline alignment in the block axis, */
  bool baseline_last;          /* with its last baseline, */
  bool flipped;                /* its block-start edge is the container's block-end edge; */
  bool percent_block;          /* its block size reads a percentage of the area; */
  bool ortho;                  /* its inline axis is the container's block axis (CSS Writing Modes 4, 7.3); */
  bool replaced;               /* a replaced element, sized by glay__replaced_size() and not stretched by `normal` */
  bool has_ratio;              /* a non-replaced box with a preferred aspect ratio, which `normal` does not stretch in */
  GLAY_Ratio ratio;            /* the block axis (CSS Grid 2, #grid-item-sizing) */
  bool ratio_border;
  bool limit_content;          /* a `min-height` or `max-height` is a content keyword, so it is laid out for */
  bool content_known;          /* its content's block size, */
  GLAY_Unit content_block;     /* border box */
  int64_t base_start, base_end; /* its baseline's distance to its margin box's start and end edges, */
  int64_t shim;                /* and what aligning it adds to what it asks of the rows */
  GLAY_GridContribution ask[2]; /* what it asks of the axis's tracks */
  uint8_t shares;              /* `justify-self` baseline alignment with others of its column: 1 first, 2 last */
  int64_t shim_inline;         /* and what that adds to its offset */
  GLAY_Unit min_content, max_content; /* its own intrinsic sizes, as the columns were sized with them */
  GLAY_Intrinsic own;          /* an orthogonal item's intrinsic sizes along its own inline axis, once measured */
  bool own_known;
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
  GLAY_FlexAlign content_align[2]; /* `justify-content` and `align-content` */
  int left[2];                     /* GLAY_AlignAxis::left of each axis */
  bool percent[2];      /* a percentage of the axis's size could not be resolved */
  GLAY_GridContribution * contributions;
  GLAY_Unit total[2];   /* the tracks and the gaps */
  GLAY_Unit block_extent; /* what the rows give an automatic block size */
  GLAY_Unit content[2]; /* a measure's answer: min-content and max-content */
  uint8_t phase;
  bool changed;         /* a column contribution moved once the rows were known */
  size_t next;          /* the item being asked for */
  bool asked;
  bool asking_own;      /* the question is an orthogonal item's own intrinsic sizes */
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
    /* While the size is being found a gutter's percentages are of zero, so calc()'s fixed part counts. */
    const GLAY_Unit zero = glay_unit_zero();
    if (!resolved && (r = length_of(in, g->gap_value[x], &zero, g->zoom, &g->gap[x], &resolved, error)) != GLAY_OK) {
      return r;
    }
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

static int64_t half_floor(int64_t a) {
  return a >= 0 ? a / 2 : -((-a + 1) / 2);
}

/* Where `align` puts a subject in `free` space of axis `x` (negative where it overflows): the offset from the start. */
static int64_t align_shift(const GLAY_Grid * g, int x, const GLAY_FlexAlign * align, bool self_flipped, int64_t free) {
  const GLAY_AlignAxis axis = {false, g->left[x], self_flipped};
  bool safe;
  const GLAY_AlignWhere where = glay__align_where(align, &axis, &safe);
  if (safe && free < 0) {
    return 0;
  }
  return where == GLAY_AT_END ? free : where == GLAY_AT_CENTER ? half_floor(free) : 0;
}

/* Each track's place in the content box from its size. `room`, the container's size in the axis (NULL: there is none to
   align in), is where the tracks are aligned (CSS Grid 2, #grid-align). */
static void place_tracks(GLAY_Grid * g, const GLAY_GridInput * in, int x, const GLAY_Unit * room) {
  const GLAY_AlignKind kind = g->content_align[x].kind;
  const bool distributed = kind == GLAY_AK_BETWEEN || kind == GLAY_AK_AROUND || kind == GLAY_AK_EVENLY;
  GLAY_Unit at = glay_unit_zero();
  int64_t free = 0, lead = 0, between = 0, n = 0;
  bool first = true;
  for (uint32_t t = 0; t < g->extent.tracks[x]; t++) {
    n += !g->tracks[x][t].collapsed;
  }
  if (room) {
    free = glay_unit_to_raw(*room) - glay__grid_tracks_total(g->tracks[x], g->extent.tracks[x], glay_unit_to_raw(g->gap[x]));
    if (!distributed || free <= 0 || n < (kind == GLAY_AK_BETWEEN ? 2 : 1)) {
      lead = align_shift(g, x, &g->content_align[x], false, free);
    }
    else {
      /* Each gutter takes the same whole share, and the outer two of `space-around` half of one (both pinned browsers). */
      between = free / (kind == GLAY_AK_BETWEEN ? n - 1 : kind == GLAY_AK_AROUND ? n : n + 1);
      lead = kind == GLAY_AK_BETWEEN ? 0 : kind == GLAY_AK_AROUND ? between / 2 : between;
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
            glay_unit_to_raw(m[0].value) + column_baseline(in, own[k] > margins ? own[k] - margins : 0);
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

/* Size axis `x`'s tracks from what its items ask. */
static GLAY_Result size_axis(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x,
    const GLAY_GridSpace * space, GLAY_Error * error) {
  size_t n = 0;
  for (size_t i = 0; i < g->count; i++) {
    if (g->items[i].want[x]) {
      GLAY_GridContribution * c = &g->contributions[n++];
      *c = g->items[i].ask[x];
      c->start = (uint32_t)g->areas[i].start[x];
      c->span = (uint32_t)(g->areas[i].end[x] - g->areas[i].start[x]);
      if (x && g->items[i].baseline) {
        c->minimum += g->items[i].shim;
        c->min_content += g->items[i].shim;
        c->max_content += g->items[i].shim;
        c->floor += g->items[i].shim;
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

static const GLAY_Box * next_item(const GLAY_Box * b) {
  /* A fieldset's rendered legend is no item of its grid (HTML, 15.3.13). */
  while (b && (glay__box_out_of_flow(b) != GLAY_IN_FLOW || glay__box_legend(b))) {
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
  static const char * const none[] = {"none"};
  static const char * const visible[] = {"visible"};
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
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

/* What an orthogonal item asks that is not done here: its own size properties read percentages of an area whose two
   axes are found at different times, and where the container's height is definite its rows are that estimate before
   they are sized, which is not built. */
static GLAY_Result check_turned(GLAY_Grid * g, const GLAY_GridInput * in, const GridItem * it, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  if (it->has_ratio) {
    refuse_grid(g, "an orthogonal grid item with aspect-ratio", "6");
  }
  for (int k = 0; k < 6; k++) {
    GLAY_SizeValue sv;
    GLAY_Unit v;
    bool resolved = true;
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, k < 3, k % 3), &sv, error);
    if (r == GLAY_OK && sv.kind == GLAY_SV_LENGTH && !sv.calc) {
      r = length_of(in, sv.value, NULL, sv.zoom, &v, &resolved, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    if (!resolved || sv.calc || sv.kind == GLAY_SV_STRETCH || sv.kind == GLAY_SV_STRETCH_FN) {
      refuse_grid(g, "an orthogonal grid item with a percentage size", "6");
    }
  }
  return GLAY_OK;
}

/* What an item asks of its grid area that is not done here. */
static void check_item(GLAY_Grid * g, const GLAY_GridInput * in, const GLAY_Box * box) {
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  if (glay_box_anonymous(box) || !style) {
    return;
  }
  if (glay__position(p, style) == GLAY_POSITION_STICKY) {
    refuse_grid(g, "a sticky grid item", "6");
  }
}

/* An item whose content takes part in baseline alignment with its row's (CSS Box Alignment 3, 9.3): one with `align-content:
   baseline` whose self-alignment keeps the edge it aligns from at its area's. 0 for none, 1 first, 2 last. */
static int content_baseline(const GLAY_GridInput * in, const GridItem * it) {
  if (glay_box_anonymous(it->box) || it->replaced || it->ortho) {
    return 0;
  }
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_AlignKind content = glay__align_read(gmark_css_computed_root(style, in->props->align_content)).kind;
  const bool last = content == GLAY_AK_LAST_BASELINE;
  if (!last && content != GLAY_AK_BASELINE) {
    return 0;
  }
  const GLAY_AlignKind self = it->self[1].kind;
  const bool edge = self == GLAY_AK_NORMAL || self == GLAY_AK_STRETCH || self == GLAY_AK_AUTO ||
                    self == (last ? GLAY_AK_END : GLAY_AK_START) || self == (last ? GLAY_AK_LAST_BASELINE : GLAY_AK_BASELINE);
  return edge && !it->auto_margin[2] && !it->auto_margin[3] ? 1 + last : 0;
}

/* The container's content alignment, and what `left` and `right` name in each axis. */
static void read_content_align(GLAY_Grid * g, const GLAY_GridInput * in, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[2] = {in->props->justify_content, in->props->align_content};
  for (int x = 0; x < 2; x++) {
    g->content_align[x] = glay__align_read(gmark_css_computed_root(style, ids[x]));
  }
  g->left[0] = in->flow.direction == GMARK_CSS_DIRECTION_RTL ? -1 : 1; /* the line-left side */
  g->left[1] = gmark_css_flow_axis(&in->flow, false) == GMARK_CSS_AXIS_HORIZONTAL
                   ? (glay__flow_start_side(&in->flow, true) == 0 ? 1 : -1)
                   : 0;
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
    /* `normal` sizes such a box as a block is sized: its block size follows its ratio. */
    it->stretch[1] = it->self[1].kind == GLAY_AK_STRETCH;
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
  /* The content's size is the floor under a width the ratio gives. */
  it->fit = it->fit || it->has_ratio;
  for (int which = 1; which < 3; which++) {
    GLAY_SizeValue sv;
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, which), &sv, error);
    if (r != GLAY_OK) {
      return r;
    }
    it->limit_content = it->limit_content || (!sv.calc && glay__size_is_intrinsic(sv.kind) && !it->ortho && !it->replaced);
  }
  for (int which = 0; which < 3 && it->baseline; which++) {
    GLAY_SizeValue sv;
    GLAY_Unit v;
    bool resolved = true;
    GLAY_Result r = glay__box_read_size(it->box, style, glay__axis_property(p, &in->flow, false, which), &sv, error);
    if (r == GLAY_OK && sv.kind == GLAY_SV_LENGTH && !sv.calc) {
      r = length_of(in, sv.value, NULL, sv.zoom, &v, &resolved, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    it->percent_block = it->percent_block || !resolved || sv.calc;
  }
  it->baseline = it->baseline && !it->auto_margin[2] && !it->auto_margin[3];
  return GLAY_OK;
}

/* CSS Grid 2, #column-align: an item whose block size depends on a row whose size depends on the items takes no part in
   baseline alignment, and has its fallback alignment. Read once, with the rows' sizing functions resolved. */
static GLAY_Result baseline_cycles(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const uint32_t n = g->extent.tracks[1];
  uint32_t * before = (uint32_t *)a->calloc_fn(a->ctx, (size_t)n + 1, sizeof *before);
  if (!before) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  for (uint32_t t = 0; t < n; t++) {
    const GLAY_GridTrack * track = &g->tracks[1][t];
    const bool indefinite = in->content_block->kind != GLAY_SIZE_DEFINITE;
    before[t + 1] = before[t] + (!track->collapsed &&
                                    (track->min_kind != GLAY_BREADTH_LENGTH || track->fit_content ||
                                        (track->max_kind != GLAY_BREADTH_LENGTH &&
                                            (track->max_kind != GLAY_BREADTH_FLEX || indefinite))));
  }
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    it->baseline = it->baseline && !(it->percent_block && before[g->areas[i].end[1]] != before[g->areas[i].start[1]]);
  }
  a->free_fn(a->ctx, before);
  return GLAY_OK;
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
   Box Alignment 3, 9.1: one is synthesized from the border box where it has none). */
static void base_distances(const GLAY_GridInput * in, GridItem * it, const GLAY_Fragment * f) {
  const GLAY_Unit size = glay_fragment_size_in(f, &in->flow).block_size;
  const GLAY_Baselines b = item_baselines(in, it, f);
  const bool has = it->baseline_last ? b.has_last : b.has_first;
  const GLAY_Unit own = has ? (it->baseline_last ? b.last : b.first)
                            : glay__synthesized_item_baseline(&in->flow, size, in->clamped);
  const GLAY_Unit from_start =
      glay_unit_add(it->margin[2], it->flipped ? glay_unit_sub(size, own, in->clamped) : own, in->clamped);
  const GLAY_Unit outer =
      glay_unit_add(size, glay_unit_add(it->margin[2], it->margin[3], in->clamped), in->clamped);
  it->base_start = glay_unit_to_raw(from_start);
  it->base_end = glay_unit_to_raw(glay_unit_sub(outer, from_start, in->clamped));
}

/* The baseline-sharing group of an item (CSS Box Alignment 3, 9.2): 0 is flush with the start of its first row, 1 with
   the end of its last. */
static int baseline_group(const GridItem * it) {
  return it->baseline_last != it->flipped;
}

/* What aligning each baseline-aligned item with its group adds on the group's flush side (CSS Grid 2, 12.5, step 1). */
static GLAY_Result baseline_shims(GLAY_Grid * g, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const size_t lines = (size_t)g->extent.tracks[1] + 1;
  int64_t * most;
  bool any = false;
  for (size_t i = 0; i < g->count && !any; i++) {
    any = g->items[i].baseline;
  }
  if (!any) {
    return GLAY_OK;
  }
  if (!(most = (int64_t *)a->calloc_fn(a->ctx, 2 * lines, sizeof *most))) {
    return grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->count; i++) {
      GridItem * it = &g->items[i];
      if (!it->baseline) {
        continue;
      }
      const int k = baseline_group(it);
      const size_t line = (size_t)(k ? g->areas[i].end[1] : g->areas[i].start[1]);
      const int64_t distance = k ? it->base_end : it->base_start;
      int64_t * slot = &most[2 * line + (size_t)k];
      if (!pass) {
        *slot = distance > *slot ? distance : *slot;
      }
      else {
        it->shim = *slot - distance;
      }
    }
  }
  a->free_fn(a->ctx, most);
  return GLAY_OK;
}

/* The block size an item's inline size is found against before the rows are sized (CSS Grid 2, 12.1, step 1): its
   rows' sizes where every one of them is fixed, else unknown. */
static GLAY_Size fixed_rows(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i) {
  GLAY_Size out = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Unit sum = glay_unit_zero();
  if (!g->tracks[1]) {
    return out;
  }
  for (int32_t t = g->areas[i].start[1]; t < g->areas[i].end[1]; t++) {
    const GLAY_GridTrack * track = &g->tracks[1][t];
    if (track->fit_content || track->max_kind != GLAY_BREADTH_LENGTH) {
      return out;
    }
    sum = glay_unit_add(sum, glay_unit_from_raw(track->max, in->clamped), in->clamped);
    sum = t > g->areas[i].start[1] ? glay_unit_add(sum, g->gap[1], in->clamped) : sum;
  }
  out.kind = GLAY_SIZE_DEFINITE;
  out.value = sum;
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
  room[1].min = in->min_block;
  if (in->inline_indefinite && (r = transfer_room(in, style, room, error)) != GLAY_OK) {
    return r;
  }
  /* A percentage gap counts against the size the repetitions fill. */
  for (int x = 0; x < 2; x++) {
    const GLAY_Unit * basis = room[x].has_size  ? &room[x].size
                              : room[x].has_max ? &room[x].max
                              : room[x].has_min ? &room[x].min
                                                : NULL;
    bool resolved;
    const GLAY_Unit zero = glay_unit_zero();
    if (g->gap_value[x] && (r = length_of(in, g->gap_value[x], basis ? basis : &zero, zoom, &gap[x], &resolved, error)) != GLAY_OK) {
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
    if ((r = read_self_align(in, &g->items[i], error)) != GLAY_OK) {
      goto done;
    }
    if (glay_box_anonymous(b)) {
      continue; /* "always auto-placed" */
    }
    if (g->items[i].ortho && (r = check_turned(g, in, &g->items[i], error)) != GLAY_OK) {
      goto done;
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
  if (!g->refused && g->extent.tracks[1]) {
    /* Content of items that share a row's group is shifted to share a baseline, which is not built; one alone in its
       group has the fallback alignment, which its own layout gives it. */
    uint32_t * sharing = (uint32_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[1] * 2, sizeof *sharing);
    if (!sharing) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    for (size_t i = 0; i < g->count; i++) {
      const int group = content_baseline(in, &g->items[i]);
      if (group && sharing[2 * (group == 2 ? g->areas[i].end[1] - 1 : g->areas[i].start[1]) + group - 1]++) {
        refuse_grid(g, "align-content: baseline on grid items that share a row", "6");
      }
    }
    a->free_fn(a->ctx, sharing);
  }
  if (!g->refused && g->extent.tracks[0]) {
    /* Baseline self-alignment in the inline axis: items that share a column's group are aligned by synthesized
       baselines. One alone in its group has its fallback alignment, which is where the group would put it. */
    uint32_t * sharing = (uint32_t *)a->calloc_fn(a->ctx, (size_t)g->extent.tracks[0] * 2, sizeof *sharing);
    if (!sharing) {
      r = grid_fail(error, GLAY_ERR_OOM, "Out of memory laying a grid container out", NULL);
      goto done;
    }
    for (int pass = 0; pass < 2; pass++) {
      for (size_t i = 0; i < g->count; i++) {
        GridItem * it = &g->items[i];
        const bool last = it->self[0].kind == GLAY_AK_LAST_BASELINE;
        if ((!last && it->self[0].kind != GLAY_AK_BASELINE) || it->auto_margin[0] || it->auto_margin[1]) {
          continue;
        }
        uint32_t * n = &sharing[2 * (last ? g->areas[i].end[0] - 1 : g->areas[i].start[0]) + last];
        if (!pass) {
          ++*n;
        }
        else if (*n > 1) {
          it->shares = last ? 2 : 1;
          if (it->ortho) {
            /* Its own baselines lie along the columns' axis, and are not read. */
            refuse_grid(g, "justify-self: baseline on an orthogonal grid item that shares a column", "6");
          }
        }
      }
    }
    a->free_fn(a->ctx, sharing);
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
    /* (the rows first: items are measured for the columns against those that are fixed) */
    if ((r = resolve_tracks(g, in, 1,
             in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value : NULL, error)) != GLAY_OK ||
        (r = resolve_tracks(g, in, 0, basis, error)) != GLAY_OK ||
        (r = mark_wanted(g, step, 0, error)) != GLAY_OK) {
      goto done;
    }
    for (size_t i = 0; i < g->count; i++) {
      if (g->items[i].ortho && in->content_block->kind == GLAY_SIZE_DEFINITE &&
          fixed_rows(g, in, i).kind != GLAY_SIZE_DEFINITE) {
        refuse_grid(g, "an orthogonal grid item in rows that are not fixed, under a definite height", "6");
      }
    }
  }
done:
  a->free_fn(a->ctx, lines);
  glay__grid_axis_free(a, &axis[0]);
  glay__grid_axis_free(a, &axis[1]);
  return r;
}

/* A `min-height` or `max-height` in an area `area` high as a border-box size, `*has` false where it limits nothing. A
   content keyword is the content's height (CSS Sizing 3, 3.2, the block-axis content sizes), known once the item has
   been laid out for its rows; `stretch` is what a stretched item has already. */
static GLAY_Result block_limit(const GLAY_GridInput * in, const GridItem * it, int which, GLAY_Unit area, GLAY_Unit pb,
    GLAY_Unit * out, bool * has, GLAY_Grid * g, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_SizeValue sv;
  GLAY_LengthKind kind;
  GLAY_Result r;
  *has = false;
  if ((r = glay__box_read_size(it->box, style, glay__axis_property(in->props, &in->flow, false, which), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO || sv.kind == GLAY_SV_NONE || (sv.kind == GLAY_SV_STRETCH && !sv.calc)) {
    return GLAY_OK;
  }
  if (!sv.calc && glay__size_is_intrinsic(sv.kind) && sv.kind != GLAY_SV_FIT_CONTENT_FN && sv.kind != GLAY_SV_STRETCH_FN &&
      sv.kind != GLAY_SV_CONTAIN && !it->ortho && !it->has_ratio && !it->replaced) {
    *has = it->content_known;
    *out = it->content_block;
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
  bool replaced;
  GLAY_Unit replaced_block; /* a replaced item's border-box block size */
} ItemBox;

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

static GLAY_Result stretched(GLAY_Grid * g, const GLAY_GridInput * in, const GridItem * it, const ItemBox * box,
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
  if (height.kind == GLAY_SV_AUTO && !height.calc) {
    if (!it->stretch[1] || it->auto_margin[2] || it->auto_margin[3] || block->kind != GLAY_SIZE_DEFINITE) {
      return GLAY_OK;
    }
    GLAY_Margin is, ie, bs, be;
    if ((r = glay__read_margins(in->props, style, &in->flow, area_inline, &is, &ie, &bs, &be, in->clamped, error)) !=
        GLAY_OK) {
      return r;
    }
    it->margin[2] = bs.value;
    it->margin[3] = be.value;
    if ((r = stretched(g, in, it, &box, area, &v, error)) != GLAY_OK || g->refused) {
      return r;
    }
  }
  else {
    if (height.kind != GLAY_SV_LENGTH || height.calc) {
      return GLAY_OK;
    }
    if ((r = length_of(in, height.value, block->kind == GLAY_SIZE_DEFINITE ? &block->value : NULL, height.zoom, &v,
             &resolved, error)) != GLAY_OK ||
        !resolved) {
      return r;
    }
    v = glay__border_box(in->props, style) ? glay_unit_max_of(v, box.pb_block) : glay_unit_add(v, box.pb_block, in->clamped);
    if ((r = block_limit(in, it, 1, area, box.pb_block, &limit_min, &has_min, g, error)) != GLAY_OK ||
        (r = block_limit(in, it, 2, area, box.pb_block, &limit_max, &has_max, g, error)) != GLAY_OK ||
        g->refused) {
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
    if ((r = length_of(in, sv.value, block->kind == GLAY_SIZE_DEFINITE ? &block->value : NULL, sv.zoom, &v, &resolved,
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
    else {
      if ((r = width_through(g, in, it, area_inline, block, &through, error)) != GLAY_OK || g->refused) {
        return r;
      }
      if (through.kind == GLAY_SIZE_DEFINITE) {
        over = &through;
        fit_auto = false;
      }
    }
  }
  if (!it->replaced && (r = glay__block_inline_size(p, style, &in->flow, area_inline, block, block, fit_auto,
           it->fit ? &own : NULL, over, &used, &needs, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (it->has_ratio && !over && !needs) {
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
          (r = glay__block_inline_size(p, style, &in->flow, area_inline, block, block, false, it->fit ? &own : NULL,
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
  out->auto_height = !it->replaced && height.kind == GLAY_SV_AUTO && !height.calc;
  out->pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  return GLAY_OK;
}

/* Whether the item's block size is stretched to its area (CSS Grid 2, 6.2): an automatic one that no `auto` margin and no
   other alignment keeps at its content's. */
static bool stretches_block(const GridItem * it, const ItemBox * box) {
  return box->auto_height && it->stretch[1] && !it->auto_margin[2] && !it->auto_margin[3] && !glay_box_anonymous(it->box);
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
  return glay_unit_from_raw(align_shift(g, x, &it->self[x], it->self_flipped[x], free), in->clamped);
}

/* The block size an item with an automatic height stretches to in an area `area` high (CSS Grid 2, 6.2). */
static GLAY_Result stretched(GLAY_Grid * g, const GLAY_GridInput * in, const GridItem * it, const ItemBox * box,
    GLAY_Unit area, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit min, max, v;
  bool has_min, has_max;
  GLAY_Result r;
  if ((r = block_limit(in, it, 1, area, box->pb_block, &min, &has_min, g, error)) != GLAY_OK ||
      (r = block_limit(in, it, 2, area, box->pb_block, &max, &has_max, g, error)) != GLAY_OK) {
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

/* An orthogonal item's own inline size, which lies along the container's block axis, fitted into `area` (CSS Writing
   Modes 4, 7.3.1; with no area yet, into the initial containing block): `*asked` where its sizes must be measured. */
static GLAY_Result own_inline_size(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GridItem * it,
    const GLAY_Size * area, GLAY_Unit * out, bool * asked, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Environment * env = glay_step_space(step)->environment;
  GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  GLAY_Size basis = *area;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  if (basis.kind != GLAY_SIZE_DEFINITE) {
    if (!env) {
      return grid_fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
          "environment");
    }
    basis.kind = GLAY_SIZE_DEFINITE;
    basis.value = gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL ? env->viewport_width : env->viewport_height;
  }
  if ((r = glay__fit_inline_size(in->props, NULL, style, &own, &basis, &basis, &basis, &basis, NULL, NULL, basis.value,
           it->own_known ? &it->own : NULL, false, out, &needs, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
    glay__measure_space(&own, &basis, &indefinite, &indefinite, env, in->scrollport, &g->space);
    g->asked = g->asking_own = *asked = true;
    glay_step_measure(step, it->box, &g->space);
  }
  return GLAY_OK;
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
  it->own_known = true;
  g->asked = g->asking_own = false;
  return GLAY_OK;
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
  if (!contribution && stretches_block(it, &box) &&
      ((r = stretched(g, in, it, &box, it->area_block, &block_box, error)) != GLAY_OK || g->refused)) {
    return r;
  }
  GLAY_Unit own = block_box;
  if (it->ortho && !box.replaced && (contribution || !stretches_block(it, &box))) {
    bool asked;
    if ((r = own_inline_size(g, step, in, it, &block, &own, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
  }
  /* An orthogonal item not stretched across has the width its content gives, and is placed once it is known. */
  const bool fitted_width = it->ortho && !box.replaced && it->fit;
  if (!contribution && !fitted_width && !it->shares) {
    const GLAY_Unit shift = align_item(g, in, it, 0, it->area_inline, box.border_box);
    it->offset_inline = glay_unit_add(glay_unit_add(it->offset_inline, shift, in->clamped), it->margin[0], in->clamped);
  }
  glay__child_space(&in->flow, it->area_inline, &block, &available, box.border_box, glay_step_space(step)->environment,
      in->scrollport, &g->space);
  if (!contribution && stretches_block(it, &box)) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = block_box;
  }
  if (box.replaced) {
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = box.replaced_block;
  }
  if (it->ortho && !box.replaced) {
    /* The space is in the container's flow: an orthogonal item's own inline size is its block-axis one. */
    g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    g->space.fixed_block.value = own;
    if (fitted_width) {
      g->space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
      g->space.fixed_inline.value = glay_unit_zero();
    }
  }
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  g->asked = true;
  glay_step_layout(step, it->box, &g->space);
  return GLAY_OK;
}

static GLAY_Result replaced_column(GLAY_Grid * g, const GLAY_GridInput * in, bool rows, GLAY_Error * error);

/* Whether the item's width comes from its content at a height the rows give, so it is measured again with them. */
static bool refits(const GridItem * it) {
  return it->ortho && it->fit;
}

static GLAY_Result own_inline_size(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GridItem * it,
    const GLAY_Size * area, GLAY_Unit * out, bool * asked, GLAY_Error * error);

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
  if (block.kind == GLAY_SIZE_DEFINITE && stretches_block(it, &box)) {
    if ((r = stretched(g, in, it, &box, block.value, &own, error)) != GLAY_OK || g->refused) {
      return r;
    }
  }
  else if ((r = own_inline_size(g, step, in, it, &block, &own, &asked, error)) != GLAY_OK || asked) {
    return r;
  }
  glay__child_space(&in->flow, glay_unit_zero(), &indefinite, &block, glay_unit_zero(), glay_step_space(step)->environment,
      in->scrollport, &g->space);
  g->space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
  g->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
  g->space.fixed_block.value = own;
  g->space.flex_block = (uint8_t)GLAY_FLEX_BLOCK_NONE;
  g->asked = true;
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
  bool impose = false;
  GLAY_Result r;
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
    if (stretches_block(it, &box)) {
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

/* A minimum size property as a border-box size; `*is_auto` for `auto`. A percentage is zero, and so is a keyword, but
   `min-content` and `max-content`, which `*keyword` names. */
static GLAY_Result minimum_of(const GLAY_GridInput * in, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    bool inline_axis, GLAY_Unit pb, GLAY_Unit * out, bool * is_auto, GLAY_SizeValueKind * keyword, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_Result r;
  *out = pb;
  *is_auto = false;
  *keyword = GLAY_SV_LENGTH;
  if ((r = glay__box_read_size(box, style, glay__axis_property(in->props, &in->flow, inline_axis, 1), &sv, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sv.kind == GLAY_SV_AUTO && !sv.calc) {
    *is_auto = true;
  }
  else if (sv.kind == GLAY_SV_MIN_CONTENT || sv.kind == GLAY_SV_MAX_CONTENT) {
    *keyword = sv.kind;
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
  GLAY_SizeValueKind keyword = GLAY_SV_LENGTH;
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
  if (keyword != GLAY_SV_LENGTH) {
    /* A content keyword's used minimum: the measured size in the inline axis, the content's height in the block one. */
    minimum = !inline_axis                        ? glay_unit_from_raw(min_content - glay_unit_to_raw(margins), in->clamped)
              : keyword == GLAY_SV_MIN_CONTENT ? it->min_content
                                                  : it->max_content;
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
    bool rows, GLAY_Error * error) {
  GridItem * it = &g->items[g->next];
  const GLAY_FlowProps * p = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Intrinsic c = *sizes;
  GLAY_Unit margins = glay_unit_zero(), pb = glay_unit_zero();
  GLAY_Result r;
  if (it->has_ratio && it->self[0].kind != GLAY_AK_STRETCH) {
    /* Stretched to fixed rows, or to the sized ones, its ratio gives its width. */
    GLAY_Size block = fixed_rows(g, in, g->next), through;
    GLAY_Unit from;
    if (rows) {
      item_area(g, in, g->next, 1, &from, &block.value);
      block.kind = GLAY_SIZE_DEFINITE;
    }
    if ((r = width_through(g, in, it, glay_unit_zero(), &block, &through, error)) != GLAY_OK || g->refused) {
      return r;
    }
    if (through.kind == GLAY_SIZE_DEFINITE) {
      c.min_content = c.max_content = through.value;
    }
    else if ((r = width_limits(in, it, glay_unit_zero(), &block, &c.min_content, error)) != GLAY_OK ||
             (r = width_limits(in, it, glay_unit_zero(), &block, &c.max_content, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!glay_box_anonymous(it->box)) {
    GLAY_Margin is, ie, bs, be;
    GLAY_Edges padding, border;
    bool needs = false;
    const GLAY_Intrinsic measured = c;
    if ((r = glay__inline_contribution(p, style, &in->flow, &indefinite, &indefinite, &indefinite, &measured, &c, &needs,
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
  if ((r = glay__replaced_contribution(p, it->box, &in->flow, &block, NULL, &c, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(p, style, &in->flow, glay_unit_zero(), &is, &ie, &bs, &be, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_padding_border(p, style, &in->flow, glay_unit_zero(), &padding, &border, in->clamped, error)) !=
          GLAY_OK) {
    return r;
  }
  if (block.kind == GLAY_SIZE_DEFINITE && it->stretch[1] && !it->stretch[0] && !it->auto_margin[2] &&
      !it->auto_margin[3]) {
    /* Stretched to the rows, its ratio gives its width. */
    GLAY_LogicalSize size;
    if ((r = replaced_box(in, it, in->content_inline, &block, &size, error)) != GLAY_OK) {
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
  it->content_block = size;
  it->content_known = true;
  if (it->baseline) {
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
static void place_rows(GLAY_Grid * g, const GLAY_GridInput * in) {
  GLAY_Unit height;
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
    height = in->has_max ? glay_unit_min_of(height, in->max_block) : height;
    height = glay_unit_max_of(height, in->min_block);
  }
  place_tracks(g, in, 1, &height);
}

static GLAY_Result size_rows(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_GridSpace space;
  GLAY_Result r;
  const bool definite = in->content_block->kind == GLAY_SIZE_DEFINITE;
  if ((r = baseline_shims(g, step, error)) != GLAY_OK) {
    return r;
  }
  if ((r = resolve_tracks(g, in, 1, definite ? &in->content_block->value : NULL, error)) != GLAY_OK) {
    return r;
  }
  space = row_space(g, in);
  if ((r = size_axis(g, step, in, 1, &space, error)) != GLAY_OK) {
    return r;
  }
  place_rows(g, in);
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
    height = in->has_max ? glay_unit_min_of(height, in->max_block) : height;
    height = glay_unit_max_of(height, in->min_block);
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

/* The sizing passes: they go on until an item is asked for (`g->asked`) or the run reaches the grid's layout, or, of a
   measure, is done. */
static GLAY_Result size_grid(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error) {
  GLAY_Result r;
  while (g->phase != GRID_LAYOUT && !g->refused) {
    const int x = g->phase == GRID_ROWS || g->phase == GRID_ROWS_AGAIN;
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
        if ((r = row_contribution(g, in, res, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        GLAY_Intrinsic sizes;
        if (it->ortho && !it->replaced) {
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
        if (g->phase == GRID_COLUMNS || glay_unit_to_raw(sizes.min_content) != glay_unit_to_raw(it->min_content) ||
            glay_unit_to_raw(sizes.max_content) != glay_unit_to_raw(it->max_content)) {
          g->changed = g->changed || g->phase == GRID_RECHECK;
          it->min_content = sizes.min_content;
          it->max_content = sizes.max_content;
          if ((r = column_contribution(g, in, &sizes, g->phase == GRID_RECHECK, error)) != GLAY_OK) {
            return r;
          }
        }
      }
      g->next++;
      continue;
    }
    /* Columns: an item whose own width is fitted to its content is measured wherever it lies. */
    while (g->next < g->count && !g->items[g->next].want[x] && !(g->phase == GRID_RECHECK && refits(&g->items[g->next])) &&
           !(g->phase == GRID_COLUMNS &&
             ((!in->inline_indefinite && g->items[g->next].fit) || g->items[g->next].shares)) &&
           !(x && (g->items[g->next].baseline || g->items[g->next].limit_content))) {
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
            (r = mark_wanted(g, step, 1, error)) != GLAY_OK ||
            (r = baseline_cycles(g, step, in, error)) != GLAY_OK) {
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
        columns = columns || g->items[i].want[0] || refits(&g->items[i]);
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

/* Every item laid out: each placed in its area's block axis, by its margins, its baseline group or `align-self`. */
/* The items that share a column's baseline group placed in it: their baselines in one line, the group flush with the
   column's start (first baselines) or end (last). */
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
      const int64_t from_start = glay_unit_to_raw(it->margin[0]) + column_baseline(in, size);
      const int64_t distance = last ? outer - from_start : from_start;
      int64_t * slot = &most[2 * column + (size_t)last];
      if (!pass) {
        *slot = distance > *slot ? distance : *slot;
        continue;
      }
      GLAY_Unit from, extent;
      item_area(g, in, i, 0, &from, &extent);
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
  if ((r = place_shared_columns(g, step, in, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < g->count; i++) {
    GridItem * it = &g->items[i];
    if (it->baseline) {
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
    if (it->ortho && !it->replaced && it->fit && !it->shares) {
      const GLAY_Unit width = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).inline_size;
      item_area(g, in, i, 0, &from, &extent);
      shift = align_item(g, in, it, 0, it->area_inline, width);
      it->offset_inline = glay_unit_add(glay_unit_add(from, shift, in->clamped), it->margin[0], in->clamped);
    }
    item_area(g, in, i, 1, &from, &extent);
    if (!it->baseline) {
      shift = align_item(g, in, it, 1, it->area_block, size);
    }
    else if (!baseline_group(it)) {
      shift = glay_unit_from_raw(it->shim, in->clamped);
    }
    else {
      shift = glay_unit_sub(it->area_block,
          glay_unit_from_raw(it->shim + it->base_start + it->base_end, in->clamped), in->clamped);
    }
    it->offset_block = glay_unit_add(glay_unit_add(from, shift, in->clamped), it->margin[2], in->clamped);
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
  else if (g->asking_own) {
    if ((r = own_answered(g, step, in, error)) != GLAY_OK) {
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
      it->baselines = item_baselines(in, it, glay_layout_result_fragment(res));
    }
  }
  if (g->next < g->count && !g->refused) {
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

/* 10.6: the baseline set comes from the first (last) row that holds any item. An item aligned on its first baseline
   there gives it, else one aligned on its last (the other way round for the container's last baseline); else the first of
   its items in grid order that has a baseline; else one is synthesized from the first item in grid order. An item
   spanning rows counts where its span starts, one aligned or read by its far side where it ends. */
size_t glay__grid_baseline_item(const GLAY_Grid * g, bool last, bool * item_last) {
  size_t best[4] = {(size_t)-1, (size_t)-1, (size_t)-1, (size_t)-1};
  int32_t row = 0;
  *item_last = last;
  if (g->refused) {
    return (size_t)-1;
  }
  for (size_t i = 0; i < g->count; i++) {
    const int32_t at = last ? g->areas[i].end[1] - 1 : g->areas[i].start[1];
    row = !i || (last ? at > row : at < row) ? at : row;
  }
  for (size_t i = 0; i < g->count; i++) {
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
