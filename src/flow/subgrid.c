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
 * The records a grid and its subgrids exchange (subgrid.h), over data only.
 */

#include "subgrid.h"
#include "../core/error_internal.h"

#include <stdlib.h>
#include <string.h>

/* Each record and its array in one block of memory, which the record's address names. */
typedef struct NamesBlock {
  GLAY_SubgridNames names;
  GLAY_SubgridName at[];
} NamesBlock;

typedef struct TracksBlock {
  GLAY_SubgridTracks tracks;
  GLAY_SubgridTrack at[];
} TracksBlock;

typedef struct AsksBlock {
  GLAY_SubgridAsks asks;
  GLAY_SubgridAsk at[];
} AsksBlock;

static GLAY_Result subgrid_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* ---- names ---- */

static char * names_copy(GLAY_SubgridName * out, const GLAY_SubgridName * in, size_t count, char * bytes) {
  for (size_t i = 0; i < count; i++) {
    out[i] = in[i];
    out[i].name = bytes;
    memcpy(bytes, in[i].name, in[i].length);
    bytes += in[i].length;
  }
  return bytes;
}

GLAY_SubgridNames * glay__subgrid_names_create(const GLAY_Allocator * a, const GLAY_SubgridName * lines, size_t line_count,
    const GLAY_SubgridName * areas, size_t area_count) {
  size_t bytes = 0;
  const size_t count = line_count + area_count; /* (each held in memory already) */
  for (size_t i = 0; i < line_count; i++) {
    bytes += lines[i].length;
  }
  for (size_t i = 0; i < area_count; i++) {
    bytes += areas[i].length;
  }
  if (count > (SIZE_MAX / 2 - sizeof(NamesBlock)) / sizeof *lines || bytes > SIZE_MAX / 2) {
    return NULL;
  }
  NamesBlock * block = (NamesBlock *)a->calloc_fn(a->ctx, 1, sizeof *block + count * sizeof *lines + bytes);
  if (!block) {
    return NULL;
  }
  GLAY_SubgridNames * n = &block->names;
  gcu_atomic_size_init(&n->refs, 1);
  n->allocator = a;
  n->lines = block->at;
  n->areas = n->lines + line_count;
  n->line_count = line_count;
  n->area_count = area_count;
  names_copy(n->areas, areas, area_count, names_copy(n->lines, lines, line_count, (char *)(n->lines + count)));
  return n;
}

GLAY_SubgridNames * glay__subgrid_names_ref(GLAY_SubgridNames * n) {
  if (n) {
    gcu_atomic_size_fetch_add(&n->refs, 1);
  }
  return n;
}

void glay__subgrid_names_unref(GLAY_SubgridNames * n) {
  if (n && gcu_atomic_size_fetch_sub(&n->refs, 1) == 1) {
    n->allocator->free_fn(n->allocator->ctx, n);
  }
}

static bool names_same(const GLAY_SubgridName * a, const GLAY_SubgridName * b, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (a[i].start != b[i].start || a[i].end != b[i].end || a[i].length != b[i].length ||
        memcmp(a[i].name, b[i].name, a[i].length) != 0) {
      return false;
    }
  }
  return true;
}

static bool names_equal(const GLAY_SubgridNames * a, const GLAY_SubgridNames * b) {
  return a == b || (a->line_count == b->line_count && a->area_count == b->area_count &&
                       names_same(a->lines, b->lines, a->line_count) && names_same(a->areas, b->areas, a->area_count));
}

/* ---- tracks ---- */

GLAY_SubgridTracks * glay__subgrid_tracks_create(const GLAY_Allocator * a, uint32_t count) {
  TracksBlock * block = NULL;
  const size_t lines = (size_t)count + 1;
  if (lines && lines <= (SIZE_MAX - sizeof *block) / sizeof *block->at) {
    block = (TracksBlock *)a->calloc_fn(a->ctx, 1, sizeof *block + lines * sizeof *block->at);
  }
  GLAY_SubgridTracks * t = block ? &block->tracks : NULL;
  if (t) {
    gcu_atomic_size_init(&t->refs, 1);
    t->allocator = a;
    t->count = count;
    t->track = block->at;
  }
  return t;
}

GLAY_SubgridTracks * glay__subgrid_tracks_ref(GLAY_SubgridTracks * t) {
  if (t) {
    gcu_atomic_size_fetch_add(&t->refs, 1);
  }
  return t;
}

void glay__subgrid_tracks_unref(GLAY_SubgridTracks * t) {
  if (t && gcu_atomic_size_fetch_sub(&t->refs, 1) == 1) {
    t->allocator->free_fn(t->allocator->ctx, t);
  }
}

const GLAY_SubgridTrack * glay__subgrid_track(const GLAY_SubgridAxis * x, uint32_t index) {
  return &x->tracks->track[x->root_flip ? x->root_from + x->span - 1 - index : x->root_from + index];
}

void glay__subgrid_line(const GLAY_SubgridAxis * x, uint32_t line, int64_t * start, int64_t * end) {
  if (x->root_flip) {
    const GLAY_SubgridTrack * t = &x->tracks->track[x->root_from + x->span - line];
    *start = -t->end;
    *end = -t->start;
  }
  else {
    const GLAY_SubgridTrack * t = &x->tracks->track[x->root_from + line];
    *start = t->start;
    *end = t->end;
  }
}

int64_t glay__subgrid_most(const GLAY_SubgridAxis * x, uint32_t index, int end) {
  return glay__subgrid_track(x, index)->most[x->root_flip ? !end : end];
}

/* ---- the record ---- */

GLAY_Subgrid * glay__subgrid_ref(GLAY_Subgrid * s) {
  if (s) {
    gcu_atomic_size_fetch_add(&s->refs, 1);
  }
  return s;
}

void glay__subgrid_unref(GLAY_Subgrid * s) {
  if (s && gcu_atomic_size_fetch_sub(&s->refs, 1) == 1) {
    for (int x = 0; x < 2; x++) {
      glay__subgrid_names_unref(s->axis[x].names);
      glay__subgrid_tracks_unref(s->axis[x].tracks);
    }
    glay__subgrid_rows_unref(s->rows);
    s->allocator->free_fn(s->allocator->ctx, s);
  }
}

static bool axis_equal(const GLAY_SubgridAxis * a, const GLAY_SubgridAxis * b) {
  if (a->subgridded != b->subgridded) {
    return false;
  }
  if (!a->subgridded) {
    return true;
  }
  if (a->collect != b->collect || a->span != b->span || a->name_from != b->name_from || a->name_flip != b->name_flip ||
      a->gap != b->gap || a->root_gap != b->root_gap || a->tracks->sized != b->tracks->sized ||
      (a->tracks->sized && a->area_size != b->area_size)) {
    return false;
  }
  if (a->tracks != b->tracks || a->root_from != b->root_from || a->root_flip != b->root_flip || a->area_at != b->area_at) {
    for (uint32_t i = 0; i <= a->span; i++) {
      int64_t from[2], to[2];
      if (i < a->span) {
        const GLAY_SubgridTrack * s = glay__subgrid_track(a, i), * t = glay__subgrid_track(b, i);
        if (s->fixed != t->fixed || s->grows != t->grows || s->intrinsic != t->intrinsic || glay__subgrid_most(a, i, 0) != glay__subgrid_most(b, i, 0) ||
            glay__subgrid_most(a, i, 1) != glay__subgrid_most(b, i, 1)) {
          return false;
        }
      }
      glay__subgrid_line(a, i, &from[0], &to[0]);
      glay__subgrid_line(b, i, &from[1], &to[1]);
      /* The outer sides of the outermost lines are not the subgrid's. */
      if (a->tracks->sized && ((i < a->span && from[0] - a->area_at != from[1] - b->area_at) ||
                                  (i && to[0] - a->area_at != to[1] - b->area_at))) {
        return false;
      }
    }
  }
  return names_equal(a->names, b->names);
}

bool glay__subgrid_equal(const GLAY_Subgrid * a, const GLAY_Subgrid * b) {
  return a == b || (a && b && a->weight == b->weight && axis_equal(&a->axis[0], &b->axis[0]) &&
                       axis_equal(&a->axis[1], &b->axis[1]) && glay__subgrid_rows_equal(a->rows, b->rows));
}

GLAY_Subgrid * glay__subgrid_with_rows(const GLAY_Allocator * a, const GLAY_Subgrid * subgrid, GLAY_SubgridRows * rows) {
  GLAY_Subgrid * s = (GLAY_Subgrid *)a->calloc_fn(a->ctx, 1, sizeof *s);
  if (s) {
    gcu_atomic_size_init(&s->refs, 1);
    s->allocator = a;
    s->weight = subgrid->weight;
    for (int x = 0; x < 2; x++) {
      s->axis[x] = subgrid->axis[x];
      glay__subgrid_names_ref(s->axis[x].names);
      glay__subgrid_tracks_ref(s->axis[x].tracks);
    }
    s->rows = glay__subgrid_rows_ref(rows);
  }
  return s;
}

/* ---- the rows of a fragment ---- */

typedef struct RowsBlock {
  GLAY_SubgridRows rows;
  GLAY_SubgridRow at[];
} RowsBlock;

GLAY_SubgridRows * glay__subgrid_rows_create(const GLAY_Allocator * a, uint32_t count) {
  RowsBlock * block = NULL;
  GLAY_SubgridRows * r = NULL;
  const size_t n = count;
  if (n <= (SIZE_MAX / 2 - sizeof *block) / sizeof *block->at) {
    block = (RowsBlock *)a->calloc_fn(a->ctx, 1, sizeof *block + n * sizeof *block->at);
  }
  if (block) {
    r = &block->rows;
    r->at = block->at;
    gcu_atomic_size_init(&r->refs, 1);
    r->allocator = a;
    r->count = count;
    r->own = UINT32_MAX;
  }
  return r;
}

GLAY_SubgridRows * glay__subgrid_rows_ref(GLAY_SubgridRows * r) {
  if (r) {
    gcu_atomic_size_fetch_add(&r->refs, 1);
  }
  return r;
}

void glay__subgrid_rows_unref(GLAY_SubgridRows * r) {
  if (r && gcu_atomic_size_fetch_sub(&r->refs, 1) == 1) {
    r->allocator->free_fn(r->allocator->ctx, r);
  }
}

bool glay__subgrid_rows_equal(const GLAY_SubgridRows * a, const GLAY_SubgridRows * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->from != b->from || a->count != b->count || a->on != b->on || a->ends != b->ends || a->own != b->own) {
    return false;
  }
  for (uint32_t i = 0; i < a->count; i++) {
    if (a->at[i].start != b->at[i].start || a->at[i].end != b->at[i].end) {
      return false;
    }
  }
  return true;
}

/* ---- the answer ---- */

static int ask_cmp(const void * a, const void * b) {
  const GLAY_SubgridAsk * x = (const GLAY_SubgridAsk *)a, * y = (const GLAY_SubgridAsk *)b;
  if (x->start != y->start) {
    return x->start < y->start ? -1 : 1;
  }
  if (x->span != y->span) {
    return x->span < y->span ? -1 : 1;
  }
  if (x->group != y->group) {
    return (int)x->group - (int)y->group;
  }
  if (x->edges != y->edges) {
    return (int)x->edges - (int)y->edges;
  }
  return (int)x->both - (int)y->both;
}

/* Sort by area and group, and keep the largest of each. */
static size_t merge(GLAY_SubgridAsk * at, size_t count) {
  size_t kept = 0;
  if (count) {
    qsort(at, count, sizeof *at, ask_cmp);
  }
  for (size_t i = 0; i < count; i++) {
    if (!kept || ask_cmp(&at[kept - 1], &at[i]) != 0) {
      at[kept++] = at[i];
      continue;
    }
    for (int k = 0; k < 4; k++) {
      GLAY_SubgridAsk * to = &at[kept - 1];
      to->ask[k] = at[i].ask[k] > to->ask[k] ? at[i].ask[k] : to->ask[k];
      to->base[k] = at[i].base[k] > to->base[k] ? at[i].base[k] : to->base[k];
    }
  }
  return kept;
}

GLAY_Result glay__subgrid_asks_create(const GLAY_Allocator * a, GLAY_SubgridAsk * asks, size_t count, uint64_t weight,
    const GLAY_SubgridAxis * axis, int64_t lead, int64_t tail, int64_t gap, uint64_t limit, GLAY_SubgridAsks ** out,
    GLAY_Error * error) {
  const int64_t half = (gap - axis->gap) / 2, rest = gap - axis->gap - half;
  /* Its own two edges, each of the outer track by itself; those of one track are one ask. */
  const size_t edges = axis->span > 1 ? 2 : 1;
  *out = NULL;
  for (size_t i = 0; i < count; i++) {
    GLAY_SubgridAsk * e = &asks[i];
    /* (the edge of a subgrid inside this one is not beside the gutter on its other side) */
    const int64_t before = e->both ? lead + (e->start ? half : 0) : e->edges == 2 ? 0 : e->start ? half : lead,
                  after = e->both ? tail + (e->start + e->span < axis->span ? rest : 0)
                          : e->edges == 1 ? 0 : e->start + e->span < axis->span ? rest : tail;
    for (int k = 0; k < 4; k++) {
      e->base[k] += e->group == 1 ? before : e->group == 2 ? after : 0;
      e->ask[k] += e->group == 1 ? after : e->group == 2 ? before : before + after;
    }
    e->both = false; /* (it is in what is asked now) */
  }
  count = merge(asks, count);
  weight += count + edges;
  if (weight > limit) {
    return subgrid_fail(error, GLAY_ERR_LIMIT, "Nested subgrids hand up more items than the cell limit allows",
        "max_grid_cells");
  }
  if (count > (SIZE_MAX - sizeof(AsksBlock)) / sizeof *asks - edges) {
    return subgrid_fail(error, GLAY_ERR_OOM, "Out of memory answering for a subgrid", NULL);
  }
  AsksBlock * block = (AsksBlock *)a->calloc_fn(a->ctx, 1, sizeof *block + (count + edges) * sizeof *block->at);
  if (!block) {
    return subgrid_fail(error, GLAY_ERR_OOM, "Out of memory answering for a subgrid", NULL);
  }
  GLAY_SubgridAsks * l = &block->asks;
  gcu_atomic_size_init(&l->refs, 1);
  l->allocator = a;
  l->weight = weight;
  l->at = block->at;
  if (count) {
    memcpy(l->at, asks, count * sizeof *asks);
  }
  for (size_t i = 0; i < edges; i++) {
    GLAY_SubgridAsk * e = &l->at[count + i];
    e->start = i ? axis->span - 1 : 0;
    e->span = 1;
    e->edges = edges == 1 ? 3 : (uint8_t)(1 + i);
    for (int k = 0; k < 4; k++) {
      e->ask[k] = edges == 1 ? lead + tail : i ? tail : lead;
    }
  }
  l->count = merge(l->at, count + edges);
  *out = l;
  return GLAY_OK;
}

GLAY_SubgridAsks * glay__subgrid_asks_ref(GLAY_SubgridAsks * l) {
  if (l) {
    gcu_atomic_size_fetch_add(&l->refs, 1);
  }
  return l;
}

void glay__subgrid_asks_unref(GLAY_SubgridAsks * l) {
  if (l && gcu_atomic_size_fetch_sub(&l->refs, 1) == 1) {
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

bool glay__subgrid_asks_equal(const GLAY_SubgridAsks * a, const GLAY_SubgridAsks * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    if (ask_cmp(&a->at[i], &b->at[i]) != 0) {
      return false;
    }
    for (int k = 0; k < 4; k++) {
      if (a->at[i].ask[k] != b->at[i].ask[k] || a->at[i].base[k] != b->at[i].base[k]) {
        return false;
      }
    }
  }
  return true;
}
