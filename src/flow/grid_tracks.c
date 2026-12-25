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
 * The explicit grid (CSS Grid 2, 7): the computed `grid-template-columns` and `-rows`, `grid-template-areas` and
 * `grid-auto-*` values read into a GLAY_GridAxis per axis, `repeat()` expanded and its auto repetitions counted
 * (grid.h). markup validated the syntax; the values are trees of lists, `[]` blocks of line names, track sizes and
 * `repeat()` functions, read here by what each node is, however deep the lists about it go.
 */

#include "grid.h"

#include <stdlib.h>
#include <string.h>

#include "../core/error_internal.h"

#include <ghoti.io/layout/length.h>

/* The most nesting of lists a value is read to: markup's are a handful deep. */
#define MAX_NESTING 16

static GLAY_Result tracks_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* The values of a list, flattened: every node that is not a list, in order. */
typedef struct Flat {
  const GMARK_CSS_Value ** at;
  size_t count, capacity;
} Flat;

static GLAY_Result flat_add(const GLAY_Allocator * a, Flat * f, const GMARK_CSS_Value * v, int depth, GLAY_Error * error) {
  if (!v) {
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    if (depth > MAX_NESTING) {
      return tracks_fail(error, GLAY_ERR_INTERNAL, "A grid value nests deeper than layout reads", "grid");
    }
    for (size_t i = 0; i < v->child_count; i++) {
      GLAY_Result r = flat_add(a, f, &v->children[i], depth + 1, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_TOKEN) {
    return GLAY_OK; /* a comma */
  }
  if (f->count == f->capacity) {
    size_t cap = f->capacity ? f->capacity * 2 : 16;
    const GMARK_CSS_Value ** n = cap > SIZE_MAX / sizeof *n ? NULL
                                                           : (const GMARK_CSS_Value **)a->calloc_fn(a->ctx, cap, sizeof *n);
    if (!n) {
      return tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
    }
    if (f->count) {
      memcpy(n, f->at, f->count * sizeof *n);
    }
    a->free_fn(a->ctx, f->at);
    f->at = n;
    f->capacity = cap;
  }
  f->at[f->count++] = v;
  return GLAY_OK;
}

static bool is_block(const GMARK_CSS_Value * v) {
  return v->kind == GMARK_CSS_VAL_BLOCK;
}

static uint8_t breadth(const GMARK_CSS_Value * v) {
  if (v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_FR) {
    return GLAY_BREADTH_FLEX;
  }
  if (glay__is_keyword(v, "auto")) {
    return GLAY_BREADTH_AUTO;
  }
  if (glay__is_keyword(v, "min-content")) {
    return GLAY_BREADTH_MIN_CONTENT;
  }
  if (glay__is_keyword(v, "max-content")) {
    return GLAY_BREADTH_MAX_CONTENT;
  }
  return GLAY_BREADTH_LENGTH;
}

/* Add the sizing function `v` names to `axis`, its index in `*index`. */
static GLAY_Result sizing_add(const GLAY_Allocator * a, GLAY_GridAxis * axis, const GMARK_CSS_Value * v, uint32_t * index,
    GLAY_Error * error) {
  GLAY_GridSizing s;
  memset(&s, 0, sizeof s);
  if (v && glay__is_function(v, "minmax")) {
    Flat args = {NULL, 0, 0};
    GLAY_Result r = GLAY_OK;
    for (size_t i = 0; r == GLAY_OK && i < v->child_count; i++) {
      r = flat_add(a, &args, &v->children[i], 0, error);
    }
    if (r == GLAY_OK && args.count != 2) {
      r = tracks_fail(error, GLAY_ERR_INTERNAL, "A minmax() track without two sizes", "grid");
    }
    if (r == GLAY_OK) {
      s.min = args.at[0];
      s.max = args.at[1];
      s.min_kind = breadth(s.min);
      s.max_kind = breadth(s.max);
    }
    a->free_fn(a->ctx, args.at);
    if (r != GLAY_OK) {
      return r;
    }
  }
  else if (v && glay__is_function(v, "fit-content") && v->child_count) {
    s.fit_content = true;
    s.min_kind = GLAY_BREADTH_AUTO;
    s.max = &v->children[0];
    s.max_kind = GLAY_BREADTH_LENGTH;
  }
  else if (v) {
    const uint8_t k = breadth(v);
    s.min = s.max = v;
    /* A <flex> alone is minmax(auto, <flex>) (7.2.3). */
    s.min_kind = k == GLAY_BREADTH_FLEX ? (uint8_t)GLAY_BREADTH_AUTO : k;
    s.max_kind = k;
  }
  else {
    s.min_kind = s.max_kind = GLAY_BREADTH_AUTO;
  }
  if (axis->sizing_count == axis->sizing_capacity) {
    size_t cap = axis->sizing_capacity ? axis->sizing_capacity * 2 : 8;
    GLAY_GridSizing * n =
        cap > SIZE_MAX / sizeof *n ? NULL : (GLAY_GridSizing *)a->calloc_fn(a->ctx, cap, sizeof *n);
    if (!n) {
      return tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
    }
    if (axis->sizing_count) {
      memcpy(n, axis->sizing, axis->sizing_count * sizeof *n);
    }
    a->free_fn(a->ctx, axis->sizing);
    axis->sizing = n;
    axis->sizing_capacity = cap;
  }
  *index = (uint32_t)axis->sizing_count;
  axis->sizing[axis->sizing_count++] = s;
  return GLAY_OK;
}

const GLAY_GridSizing * glay__grid_sizing(const GLAY_GridAxis * axis, int64_t index) {
  if (index >= 0 && index < (int64_t)axis->template_tracks) {
    return &axis->sizing[axis->track[index]];
  }
  /* 7.6: the pattern repeats forward from the last explicitly sized track, and backward from the first. */
  const int64_t n = axis->automatic_count;
  const int64_t at = index < 0 ? index : index - axis->template_tracks;
  return &axis->sizing[axis->automatic[(at % n + n) % n]];
}

/* The line names in a `[]` block, on line `line`. */
static GLAY_Result block_names(const GLAY_Allocator * a, GLAY_GridAxis * axis, const GMARK_CSS_Value * block, int32_t line,
    uint64_t limit, GLAY_Error * error) {
  Flat idents = {NULL, 0, 0};
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < block->child_count; i++) {
    r = flat_add(a, &idents, &block->children[i], 0, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < idents.count; i++) {
    const GMARK_CSS_Value * v = idents.at[i];
    if ((v->kind == GMARK_CSS_VAL_CUSTOM_IDENT || v->kind == GMARK_CSS_VAL_KEYWORD) && v->text.length) {
      r = glay__grid_names_add(a, &axis->lines.names, v->text.data, v->text.length, line, limit, error);
    }
  }
  a->free_fn(a->ctx, idents.at);
  return r;
}

/* The size of a track for counting repetitions: the max track sizing function where definite, else the min, floored by
   the min where both are; false where neither is. */
static bool counted_size(const GLAY_GridSizing * s, const GLAY_Unit * basis, double zoom, int64_t * out, bool * clamped) {
  GLAY_Unit sizes[2];
  bool has[2] = {false, false};
  const GMARK_CSS_Value * v[2] = {s->min_kind == GLAY_BREADTH_LENGTH ? s->min : NULL,
      s->max_kind == GLAY_BREADTH_LENGTH && !s->fit_content ? s->max : NULL};
  for (int i = 0; i < 2; i++) {
    GLAY_LengthKind kind;
    GLAY_Error ignored;
    has[i] = v[i] && glay_length_resolve(v[i], basis, zoom, &sizes[i], &kind, clamped, &ignored) == GLAY_OK &&
             kind == GLAY_LENGTH_RESOLVED;
  }
  if (!has[0] && !has[1]) {
    return false;
  }
  int64_t n = has[1] ? glay_unit_to_raw(sizes[1]) : glay_unit_to_raw(sizes[0]);
  if (has[0] && glay_unit_to_raw(sizes[0]) > n) {
    n = glay_unit_to_raw(sizes[0]);
  }
  *out = n;
  return true;
}

/* 7.2.3.2, repeat-to-fill: how often the `count` tracks of `repeated` go beside the `fixed` other tracks, whose sizes
   sum to `others`. */
static uint64_t repetitions(const GLAY_GridAxis * axis, const uint32_t * repeated, size_t count, int64_t fixed,
    int64_t others, const GLAY_GridRoom * room, double zoom, bool others_known, bool * unsized, bool * clamped) {
  const GLAY_Unit * basis = room->has_size ? &room->size : room->has_max ? &room->max : room->has_min ? &room->min : NULL;
  int64_t each = 0;
  if (!basis || !others_known) {
    return 1;
  }
  for (size_t i = 0; i < count; i++) {
    int64_t size;
    if (!counted_size(&axis->sizing[repeated[i]], basis, zoom, &size, clamped)) {
      if (!room->hypothetical) {
        *unsized = true;
        continue;
      }
      size = glay_unit_to_raw(room->hypothetical[i]);
    }
    each += size;
  }
  if (*unsized) {
    return 1;
  }
  /* "the UA must floor the track size to a UA-specified value to avoid division by zero": 1px. */
  if (each < GLAY_UNIT_PER_PX * (int64_t)count) {
    each = GLAY_UNIT_PER_PX * (int64_t)count;
  }
  const int64_t gap = glay_unit_to_raw(room->gap), period = each + gap * (int64_t)count;
  const int64_t base = others + gap * (fixed - 1); /* with n repetitions the grid is base + n * period */
  const int64_t space = (int64_t)glay_unit_to_raw(*basis) - base;
  int64_t n = space / period;
  if (!room->has_size && !room->has_max && n * period < space) {
    n++; /* the smallest that fulfills a minimum */
  }
  return n < 1 ? 1 : (uint64_t)n;
}

/* A track list being read: its flattened nodes, and the sizing index of each track node. */
typedef struct List {
  Flat nodes;
  uint32_t * sizing;
  size_t tracks;
  const GMARK_CSS_Value * count; /* a repeat()'s count */
} List;

static void list_free(const GLAY_Allocator * a, List * l) {
  a->free_fn(a->ctx, l->nodes.at);
  a->free_fn(a->ctx, l->sizing);
}

/* Read `l->nodes`' track sizes (every node that is neither names nor a repeat()), from node `from`. */
static GLAY_Result list_sizes(const GLAY_Allocator * a, GLAY_GridAxis * axis, List * l, size_t from, GLAY_Error * error) {
  if (l->nodes.count && !(l->sizing = (uint32_t *)a->calloc_fn(a->ctx, l->nodes.count, sizeof *l->sizing))) {
    return tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
  }
  for (size_t i = from; i < l->nodes.count; i++) {
    const GMARK_CSS_Value * v = l->nodes.at[i];
    if (!is_block(v) && !glay__is_function(v, "repeat")) {
      GLAY_Result r = sizing_add(a, axis, v, &l->sizing[i], error);
      if (r != GLAY_OK) {
        return r;
      }
      l->tracks++;
    }
  }
  return GLAY_OK;
}

/* Append the tracks and names of `l`'s nodes from `from`, the next track at `*at`. */
static GLAY_Result expand(const GLAY_Allocator * a, GLAY_GridAxis * axis, const List * l, size_t from, uint32_t * at,
    uint64_t limit, GLAY_Error * error) {
  for (size_t i = from; i < l->nodes.count; i++) {
    if (is_block(l->nodes.at[i])) {
      GLAY_Result r = block_names(a, axis, l->nodes.at[i], (int32_t)*at, limit, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
    else {
      axis->track[(*at)++] = l->sizing[i];
    }
  }
  return GLAY_OK;
}

static GLAY_Result read_template(const GLAY_Allocator * a, GLAY_GridAxis * axis, const GMARK_CSS_Value * value,
    const GLAY_GridRoom * room, double zoom, uint64_t max_tracks, uint64_t max_cells, GLAY_Error * error) {
  List top;
  List * inner = NULL;
  size_t inner_count = 0;
  uint64_t total = 0, auto_reps = 0;
  uint32_t at = 0;
  size_t auto_at = SIZE_MAX, used = 0;
  bool clamped = false;
  GLAY_Result r;
  memset(&top, 0, sizeof top);
  if ((r = flat_add(a, &top.nodes, value, 0, error)) != GLAY_OK) {
    goto done;
  }
  if (!top.nodes.count || glay__is_keyword(top.nodes.at[0], "none")) {
    goto done;
  }
  if (glay__is_keyword(top.nodes.at[0], "subgrid")) {
    axis->subgrid = true;
    goto done;
  }
  if ((r = list_sizes(a, axis, &top, 0, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t i = 0; i < top.nodes.count; i++) {
    inner_count += glay__is_function(top.nodes.at[i], "repeat") ? 1 : 0;
  }
  if (inner_count && !(inner = (List *)a->calloc_fn(a->ctx, inner_count, sizeof *inner))) {
    r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
    goto done;
  }
  total = top.tracks;
  for (size_t i = 0; i < top.nodes.count; i++) {
    const GMARK_CSS_Value * f = top.nodes.at[i];
    if (!glay__is_function(f, "repeat")) {
      continue;
    }
    List * l = &inner[used++];
    for (size_t k = 0; r == GLAY_OK && k < f->child_count; k++) {
      r = flat_add(a, &l->nodes, &f->children[k], 0, error);
    }
    if (r != GLAY_OK) {
      goto done;
    }
    if (l->nodes.count < 2) {
      r = tracks_fail(error, GLAY_ERR_INTERNAL, "A repeat() without a count and tracks", "grid");
      goto done;
    }
    l->count = l->nodes.at[0];
    if ((r = list_sizes(a, axis, l, 1, error)) != GLAY_OK) {
      goto done;
    }
    if (l->count->kind == GMARK_CSS_VAL_KEYWORD) {
      auto_at = used - 1;
    }
    else if (l->count->kind == GMARK_CSS_VAL_INTEGER || l->count->kind == GMARK_CSS_VAL_NUMBER) {
      const double n = l->count->number;
      const uint64_t times = n >= (double)max_tracks ? max_tracks + 1 : n > 1.0 ? (uint64_t)n : 1;
      total += times * (uint64_t)l->tracks; /* both at most the input's size or the track limit */
    }
    else {
      r = tracks_fail(error, GLAY_ERR_INTERNAL, "markup computed a repeat() count layout does not know", "grid");
      goto done;
    }
    if (total > max_tracks) {
      r = tracks_fail(error, GLAY_ERR_LIMIT, "A grid has more tracks than the limit allows", "max_grid_tracks");
      goto done;
    }
  }
  if (auto_at != SIZE_MAX) {
    const List * l = &inner[auto_at];
    int64_t others = 0;
    bool known = true;
    const GLAY_Unit * basis = room->has_size ? &room->size : room->has_max ? &room->max : room->has_min ? &room->min : NULL;
    uint32_t * repeated = (uint32_t *)a->calloc_fn(a->ctx, l->nodes.count, sizeof *repeated);
    size_t n = 0;
    if (!repeated) {
      r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
      goto done;
    }
    for (size_t i = 1; i < l->nodes.count; i++) {
      if (!is_block(l->nodes.at[i])) {
        repeated[n++] = l->sizing[i];
      }
    }
    /* The sizes of the tracks beside the auto repetition, each repeat() times over. */
    for (size_t i = 0, k = 0; i < top.nodes.count; i++) {
      const List * list = &top;
      size_t from = i, to = i + 1;
      uint64_t times = 1;
      if (glay__is_function(top.nodes.at[i], "repeat")) {
        list = &inner[k++];
        if (list == l) {
          continue;
        }
        from = 1;
        to = list->nodes.count;
        times = (uint64_t)list->count->number;
      }
      int64_t sum = 0;
      for (size_t j = from; j < to; j++) {
        int64_t size;
        if (is_block(list->nodes.at[j])) {
          continue;
        }
        if (counted_size(&axis->sizing[list->sizing[j]], basis, zoom, &size, &clamped)) {
          sum += size;
        }
        else {
          known = false;
        }
      }
      others += sum * (int64_t)times;
    }
    bool unsized = false;
    auto_reps = room->repeats ? room->repeats
                              : repetitions(axis, repeated, n, (int64_t)total, others, room, zoom, known, &unsized, &clamped);
    axis->intrinsic_repeat = unsized ? (uint32_t)n : 0;
    a->free_fn(a->ctx, repeated);
    if (auto_reps > max_tracks || total + auto_reps * n > max_tracks) {
      r = tracks_fail(error, GLAY_ERR_LIMIT, "A grid has more tracks than the limit allows", "max_grid_tracks");
      goto done;
    }
    total += auto_reps * n;
  }
  if (total && !(axis->track = (uint32_t *)a->calloc_fn(a->ctx, (size_t)total, sizeof *axis->track))) {
    r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
    goto done;
  }
  used = 0;
  for (size_t i = 0; i < top.nodes.count; i++) {
    const GMARK_CSS_Value * v = top.nodes.at[i];
    if (is_block(v)) {
      r = block_names(a, axis, v, (int32_t)at, max_cells, error);
    }
    else if (glay__is_function(v, "repeat")) {
      const List * l = &inner[used];
      const bool automatic = used == auto_at;
      const uint64_t times = automatic ? auto_reps : l->count->number > 1.0 ? (uint64_t)l->count->number : 1;
      used++;
      if (automatic) {
        axis->auto_repeat = true;
        axis->repeats = (uint32_t)times;
        axis->repeat_from = at;
      }
      if (automatic && glay__is_keyword(l->count, "auto-fit")) {
        axis->fit_from = at;
        axis->fit_to = at + (uint32_t)(times * l->tracks);
      }
      for (uint64_t k = 0; r == GLAY_OK && k < times; k++) {
        r = expand(a, axis, l, 1, &at, max_cells, error);
      }
    }
    else {
      axis->track[at++] = top.sizing[i];
    }
    if (r != GLAY_OK) {
      goto done;
    }
  }
  axis->template_tracks = at;
done:
  for (size_t i = 0; inner && i < inner_count; i++) {
    list_free(a, &inner[i]);
  }
  a->free_fn(a->ctx, inner);
  list_free(a, &top);
  return r;
}

static bool emit_names(const Flat * idents, bool (*emit)(void * user, const char * name, size_t length), void * user) {
  for (size_t i = 0; i < idents->count; i++) {
    const GMARK_CSS_Value * v = idents->at[i];
    if ((v->kind == GMARK_CSS_VAL_CUSTOM_IDENT || v->kind == GMARK_CSS_VAL_KEYWORD) && v->text.length &&
        !emit(user, v->text.data, v->text.length)) {
      return false;
    }
  }
  return true;
}

/* The nodes of a list from `from`, their names and tracks. */
static GLAY_Result walk_nodes(const GLAY_Allocator * a, const Flat * nodes, size_t from, size_t to,
    bool (*emit)(void * user, const char * name, size_t length), void * user, GLAY_Error * error) {
  for (size_t i = from; i < to; i++) {
    bool on = true;
    if (is_block(nodes->at[i])) {
      Flat idents = {NULL, 0, 0};
      GLAY_Result r = GLAY_OK;
      for (size_t k = 0; r == GLAY_OK && k < nodes->at[i]->child_count; k++) {
        r = flat_add(a, &idents, &nodes->at[i]->children[k], 0, error);
      }
      on = r != GLAY_OK || emit_names(&idents, emit, user);
      a->free_fn(a->ctx, idents.at);
      if (r != GLAY_OK) {
        return r;
      }
    }
    else {
      on = emit(user, NULL, 0);
    }
    if (!on) {
      return tracks_fail(error, GLAY_ERR_OOM, "Out of memory writing a grid's tracks", NULL);
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__grid_template_walk(const GLAY_Allocator * a, const GMARK_CSS_Value * value, uint32_t listed,
    bool (*emit)(void * user, const char * name, size_t length), void * user, GLAY_Error * error) {
  Flat top = {NULL, 0, 0};
  GLAY_Result r = flat_add(a, &top, value, 0, error);
  uint64_t fixed = 0; /* the tracks outside an automatic repetition */
  for (int pass = 0; r == GLAY_OK && listed && pass < 2; pass++) {
    for (size_t i = 0; r == GLAY_OK && i < top.count; i++) {
      Flat inner = {NULL, 0, 0};
      uint64_t tracks = 0, times;
      if (!glay__is_function(top.at[i], "repeat")) {
        fixed += !pass && !is_block(top.at[i]);
        r = pass ? walk_nodes(a, &top, i, i + 1, emit, user, error) : r;
        continue;
      }
      for (size_t k = 0; r == GLAY_OK && k < top.at[i]->child_count; k++) {
        r = flat_add(a, &inner, &top.at[i]->children[k], 0, error);
      }
      for (size_t k = 1; r == GLAY_OK && k < inner.count; k++) {
        tracks += !is_block(inner.at[k]);
      }
      if (r == GLAY_OK && tracks) { /* (a computed repeat() always has a track) */
        const GMARK_CSS_Value * n = inner.at[0];
        const bool automatic = n->kind == GMARK_CSS_VAL_KEYWORD;
        /* (the layout that found `listed` tracks held every count to the limit) */
        times = !automatic ? (n->number > 1.0 ? (uint64_t)n->number : 1) : pass && listed > fixed ? (listed - fixed) / tracks : 0;
        fixed += !pass && !automatic ? times * tracks : 0;
        for (uint64_t k = 0; r == GLAY_OK && pass && k < times; k++) {
          r = walk_nodes(a, &inner, 1, inner.count, emit, user, error);
        }
      }
      a->free_fn(a->ctx, inner.at);
    }
  }
  a->free_fn(a->ctx, top.at);
  return r;
}

static bool emit_block(const GLAY_Allocator * a, const GMARK_CSS_Value * block,
    bool (*emit)(void * user, const char * name, size_t length), void * user, GLAY_Result * r, GLAY_Error * error) {
  Flat idents = {NULL, 0, 0};
  *r = GLAY_OK;
  for (size_t k = 0; *r == GLAY_OK && k < block->child_count; k++) {
    *r = flat_add(a, &idents, &block->children[k], 0, error);
  }
  if (*r == GLAY_OK && (!emit_names(&idents, emit, user) || !emit(user, NULL, 0))) {
    *r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a subgrid's line names", NULL);
  }
  a->free_fn(a->ctx, idents.at);
  return *r == GLAY_OK;
}

GLAY_Result glay__grid_line_names(const GLAY_Allocator * a, const GMARK_CSS_Value * value, uint32_t lines,
    bool (*emit)(void * user, const char * name, size_t length), void * user, uint32_t * listed, GLAY_Error * error) {
  Flat top = {NULL, 0, 0};
  GLAY_Result r = flat_add(a, &top, value, 0, error);
  uint64_t named = 0; /* by all but the automatic repetition */
  uint32_t at = 0;
  for (int pass = 0; r == GLAY_OK && pass < (lines ? 2 : 1); pass++) {
    for (size_t i = 0; r == GLAY_OK && i < top.count && (!pass || at < lines); i++) {
      if (is_block(top.at[i])) {
        named += !pass;
        at += pass && emit_block(a, top.at[i], emit, user, &r, error);
        continue;
      }
      if (!glay__is_function(top.at[i], "repeat")) {
        continue; /* `subgrid` itself */
      }
      Flat inner = {NULL, 0, 0};
      for (size_t k = 0; r == GLAY_OK && k < top.at[i]->child_count; k++) {
        r = flat_add(a, &inner, &top.at[i]->children[k], 0, error);
      }
      if (r == GLAY_OK && inner.count > 1) {
        const GMARK_CSS_Value * n = inner.at[0];
        const uint64_t blocks = inner.count - 1;
        uint64_t times = 0;
        if (n->kind == GMARK_CSS_VAL_INTEGER || n->kind == GMARK_CSS_VAL_NUMBER) {
          times = n->number >= 1e6 ? 1000000 : n->number > 1.0 ? (uint64_t)n->number : 1;
          named += pass ? 0 : times * blocks;
          named = named > UINT32_MAX / 2 ? UINT32_MAX / 2 : named;
        }
        else if (n->kind == GMARK_CSS_VAL_KEYWORD) {
          times = pass && lines > named ? (lines - named) / blocks : 0;
        }
        else {
          r = tracks_fail(error, GLAY_ERR_INTERNAL, "markup computed a repeat() count layout does not know", "grid");
        }
        for (uint64_t k = 0; r == GLAY_OK && pass && k < times * blocks && at < lines; k++) {
          at += emit_block(a, inner.at[1 + (size_t)(k % blocks)], emit, user, &r, error);
        }
      }
      a->free_fn(a->ctx, inner.at);
    }
  }
  *listed = (uint32_t)named;
  a->free_fn(a->ctx, top.at);
  return r;
}

/* ---- grid-template-areas (7.3) ---- */

typedef struct Cell {
  const char * name;
  uint32_t length, row, column;
} Cell;

static int cell_cmp(const void * a, const void * b) {
  const Cell * x = (const Cell *)a, * y = (const Cell *)b;
  const int c = memcmp(x->name, y->name, x->length < y->length ? x->length : y->length);
  return c ? c : x->length < y->length ? -1 : x->length > y->length ? 1 : 0;
}

/* Read the area strings: the areas' extent, and the `name-start` and `name-end` lines of each (7.3.3). */
static GLAY_Result read_areas(const GLAY_Allocator * a, const GMARK_CSS_Value * value, uint64_t max_tracks,
    uint64_t max_cells, GLAY_GridAxis axis[2], uint32_t extent[2], GLAY_Error * error) {
  Flat rows = {NULL, 0, 0};
  Cell * cells = NULL;
  size_t count = 0, capacity = 0;
  uint32_t width = 0, height = 0;
  GLAY_Result r;
  extent[0] = extent[1] = 0;
  if ((r = flat_add(a, &rows, value, 0, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t i = 0; i < rows.count; i++) {
    const GMARK_CSS_Value * s = rows.at[i];
    uint32_t column = 0;
    if (s->kind != GMARK_CSS_VAL_STRING) {
      continue; /* `none` */
    }
    for (size_t p = 0; p < s->text.length;) {
      const unsigned char c = (unsigned char)s->text.data[p];
      size_t q = p + 1;
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
        p = q;
        continue;
      }
      if (c == '.') {
        while (q < s->text.length && s->text.data[q] == '.') {
          q++;
        }
      }
      else {
        while (q < s->text.length && !strchr(" \t\n\r\f.", s->text.data[q])) {
          q++;
        }
        if (count == capacity) {
          size_t cap = capacity ? capacity * 2 : 16;
          Cell * n = cap > SIZE_MAX / sizeof *n ? NULL : (Cell *)a->calloc_fn(a->ctx, cap, sizeof *n);
          if (!n) {
            r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's areas", NULL);
            goto done;
          }
          if (count) {
            memcpy(n, cells, count * sizeof *n);
          }
          a->free_fn(a->ctx, cells);
          cells = n;
          capacity = cap;
        }
        cells[count].name = s->text.data + p;
        cells[count].length = (uint32_t)(q - p);
        cells[count].row = height;
        cells[count].column = column;
        count++;
      }
      column++;
      p = q;
    }
    width = column > width ? column : width;
    height++;
    if (width > max_tracks || height > max_tracks) {
      r = tracks_fail(error, GLAY_ERR_LIMIT, "A grid has more tracks than the limit allows", "max_grid_tracks");
      goto done;
    }
    if (count > max_cells) {
      r = tracks_fail(error, GLAY_ERR_LIMIT, "A grid has more cells than the limit allows", "max_grid_cells");
      goto done;
    }
  }
  extent[0] = width;
  extent[1] = height;
  if (count) {
    size_t bytes = 0, distinct = 0;
    qsort(cells, count, sizeof *cells, cell_cmp);
    for (size_t i = 0; i < count; i++) {
      if (!i || cell_cmp(&cells[i - 1], &cells[i]) != 0) {
        bytes += 2 * (size_t)cells[i].length + sizeof "-start" + sizeof "-end";
        distinct++;
      }
    }
    for (int x = 0; x < 2; x++) {
      /* Each axis keeps its own names. */
      if (!(axis[x].strings = (char *)a->calloc_fn(a->ctx, bytes, 1)) ||
          !(axis[x].areas = (GLAY_SubgridName *)a->calloc_fn(a->ctx, distinct, sizeof *axis[x].areas))) {
        r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's areas", NULL);
        goto done;
      }
    }
    char * out[2] = {axis[0].strings, axis[1].strings};
    for (size_t i = 0; i < count;) {
      uint32_t from[2] = {cells[i].column, cells[i].row}, to[2] = {cells[i].column + 1, cells[i].row + 1};
      size_t j = i + 1;
      for (; j < count && cell_cmp(&cells[i], &cells[j]) == 0; j++) {
        const uint32_t at[2] = {cells[j].column, cells[j].row};
        for (int x = 0; x < 2; x++) {
          from[x] = at[x] < from[x] ? at[x] : from[x];
          to[x] = at[x] + 1 > to[x] ? at[x] + 1 : to[x];
        }
      }
      for (int x = 0; x < 2; x++) {
        axis[x].areas[axis[x].area_count++] =
            (GLAY_SubgridName){cells[i].name, cells[i].length, (int32_t)from[x], (int32_t)to[x]};
        for (int end = 0; end < 2; end++) {
          const char * suffix = end ? "-end" : "-start";
          const size_t n = cells[i].length, m = strlen(suffix);
          memcpy(out[x], cells[i].name, n);
          memcpy(out[x] + n, suffix, m);
          if ((r = glay__grid_names_add(a, &axis[x].lines.names, out[x], n + m, (int32_t)(end ? to[x] : from[x]), max_cells,
                   error)) != GLAY_OK) {
            goto done;
          }
          axis[x].lines.names.at[axis[x].lines.names.count - 1].implicit = true;
          out[x] += n + m;
        }
      }
      i = j;
    }
  }
done:
  a->free_fn(a->ctx, rows.at);
  a->free_fn(a->ctx, cells);
  return r;
}

GLAY_Result glay__grid_axes_read(const GLAY_Allocator * a, const GMARK_CSS_Value * const template_value[2],
    const GMARK_CSS_Value * const auto_value[2], const GMARK_CSS_Value * areas_value, const GLAY_GridRoom room[2],
    double zoom, uint64_t max_tracks, uint64_t max_cells, GLAY_GridAxis axis[2], GLAY_Error * error) {
  uint32_t areas[2] = {0, 0};
  GLAY_Result r = GLAY_OK;
  memset(axis, 0, 2 * sizeof *axis);
  for (int x = 0; x < 2; x++) {
    Flat automatic = {NULL, 0, 0};
    if ((r = read_template(a, &axis[x], template_value[x], &room[x], zoom, max_tracks, max_cells, error)) != GLAY_OK) {
      return r;
    }
    r = flat_add(a, &automatic, auto_value[x], 0, error);
    const size_t n = automatic.count ? automatic.count : 1;
    if (r == GLAY_OK && !(axis[x].automatic = (uint32_t *)a->calloc_fn(a->ctx, n, sizeof *axis[x].automatic))) {
      r = tracks_fail(error, GLAY_ERR_OOM, "Out of memory reading a grid's tracks", NULL);
    }
    for (size_t i = 0; r == GLAY_OK && i < n; i++) {
      r = sizing_add(a, &axis[x], automatic.count ? automatic.at[i] : NULL, &axis[x].automatic[i], error);
    }
    axis[x].automatic_count = (uint32_t)n;
    a->free_fn(a->ctx, automatic.at);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (areas_value && (r = read_areas(a, areas_value, max_tracks, max_cells, axis, areas, error)) != GLAY_OK) {
    return r;
  }
  for (int x = 0; x < 2; x++) {
    /* 7.1: the explicit grid is as large as the larger of the track list and the areas. */
    axis[x].lines.explicit_tracks = axis[x].template_tracks > areas[x] ? axis[x].template_tracks : areas[x];
    glay__grid_names_sort(&axis[x].lines.names);
  }
  return GLAY_OK;
}

void glay__grid_axis_free(const GLAY_Allocator * a, GLAY_GridAxis * axis) {
  glay__grid_names_free(a, &axis->lines.names);
  a->free_fn(a->ctx, axis->sizing);
  a->free_fn(a->ctx, axis->track);
  a->free_fn(a->ctx, axis->automatic);
  a->free_fn(a->ctx, axis->strings);
  a->free_fn(a->ctx, axis->areas);
  memset(axis, 0, sizeof *axis);
}
