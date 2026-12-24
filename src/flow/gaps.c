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
 * The record of a container's gaps (gaps.h).
 */

#include "gaps.h"

#include "../core/error_internal.h"

#include <stdlib.h>
#include <string.h>

static GLAY_Result gaps_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static bool draws(const GMARK_CSS_Value * v, int depth) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_KEYWORD) {
    return !glay__is_keyword(v, "none") && !glay__is_keyword(v, "hidden") && !glay__is_keyword(v, "auto"); /* (`repeat(auto, ...)`) */
  }
  for (size_t i = 0; depth < 8 && i < v->child_count; i++) {
    if (draws(&v->children[i], depth + 1)) {
      return true;
    }
  }
  return false;
}

bool glay__gaps_wanted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return style && (draws(gmark_css_computed_root(style, props->rule_style[0]), 0) ||
                      draws(gmark_css_computed_root(style, props->rule_style[1]), 0));
}

/* ---- the record's one allocation ---- */

typedef struct Record {
  GLAY_FragmentGaps * out;
  GLAY_Gap * gaps[2];
  GLAY_GapJunction * junctions;
  GLAY_GapRun * runs;
} Record;

static GLAY_Result record_make(const GLAY_Allocator * a, GLAY_GapContainer container, size_t columns, size_t rows,
    size_t junctions, size_t runs, Record * rec, GLAY_Error * error) {
  /* Every part is a struct whose alignment is a pointer's or less, and whose size is a multiple of its alignment: laid
     out from the strictest down they need no padding between them. */
  const size_t sizes[4] = {sizeof(GLAY_FragmentGaps), sizeof(GLAY_Gap), sizeof(GLAY_GapJunction), sizeof(GLAY_GapRun)};
  const size_t counts[4] = {1, columns + rows, junctions, runs};
  size_t at[4], total = 0;
  _Static_assert(_Alignof(GLAY_FragmentGaps) >= _Alignof(GLAY_Gap) && _Alignof(GLAY_Gap) >= _Alignof(GLAY_GapJunction) &&
          _Alignof(GLAY_GapJunction) >= _Alignof(GLAY_GapRun),
      "the parts are laid out without padding");
  for (int i = 0; i < 4; i++) {
    at[i] = total;
    if (counts[i] > (SIZE_MAX - total) / sizes[i]) {
      return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
    }
    total += counts[i] * sizes[i];
  }
  char * base = (char *)a->calloc_fn(a->ctx, 1, total);
  if (!base) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  rec->out = (GLAY_FragmentGaps *)(void *)base;
  rec->gaps[0] = (GLAY_Gap *)(void *)(base + at[1]);
  rec->gaps[1] = rec->gaps[0] + columns;
  rec->junctions = (GLAY_GapJunction *)(void *)(base + at[2]);
  rec->runs = (GLAY_GapRun *)(void *)(base + at[3]);
  rec->out->container = container;
  rec->out->gaps[0] = rec->gaps[0];
  rec->out->gaps[1] = rec->gaps[1];
  rec->out->count[0] = rec->out->total[0] = columns; /* (a container that breaks says how many it has itself) */
  rec->out->count[1] = rec->out->total[1] = rows;
  return GLAY_OK;
}

/* A gap of axis `x` (GLAY_GapAxis) as wide as `across` that runs along `along`. */
static void set_gap(GLAY_Gap * g, int x, GLAY_GapSpan across, GLAY_GapSpan along) {
  bool clamped = false;
  const GLAY_Unit width = glay_unit_sub(across.end, across.start, &clamped);
  const GLAY_Unit length = glay_unit_sub(along.end, along.start, &clamped);
  g->rect.offset.inline_offset = x == GLAY_GAP_COLUMN ? across.start : along.start;
  g->rect.offset.block_offset = x == GLAY_GAP_COLUMN ? along.start : across.start;
  g->rect.size.inline_size = x == GLAY_GAP_COLUMN ? width : length;
  g->rect.size.block_size = x == GLAY_GAP_COLUMN ? length : width;
  g->before = (GLAY_GapJunction){along.start, along.start, GLAY_GAP_NONE};
  g->after = (GLAY_GapJunction){along.end, along.end, GLAY_GAP_NONE};
}

/* ---- grid ---- */

/* An item beside or across gutter `gap` starts (or ends) at segment `at`. */
typedef struct Edge {
  uint32_t gap, at;
  uint8_t which; /* the bit's index: 0 crossed, 1 before, 2 after */
  int8_t step;
} Edge;

static int by_edge(const void * a, const void * b) {
  const Edge * x = (const Edge *)a, * y = (const Edge *)b;
  if (x->gap != y->gap) {
    return x->gap < y->gap ? -1 : 1;
  }
  return x->at < y->at ? -1 : x->at > y->at;
}

/* The gutters of one axis an item touches: the ones it lies across, and one on each side. */
static size_t touched(const GLAY_GapArea * area, int x, size_t gutters) {
  return (size_t)(area->end[x] - area->start[x] - 1) + (area->start[x] > 0) + (area->end[x] <= gutters);
}

static size_t put_edges(Edge * edges, size_t n, const GLAY_GapArea * area, int x, uint32_t gap, uint8_t which) {
  edges[n++] = (Edge){gap, area->start[1 - x], which, 1};
  edges[n++] = (Edge){gap, area->end[1 - x], which, -1};
  return n;
}

/* The runs of axis `x`'s gutters, each of `segments` segments, from the sorted edges. */
static size_t make_runs(GLAY_Gap * gaps, size_t count, size_t segments, const Edge * edges, size_t edge_count,
    GLAY_GapRun * runs) {
  size_t e = 0, n = 0;
  for (size_t i = 0; i < count; i++) {
    size_t inside[3] = {0, 0, 0};
    GLAY_GapRun * first = &runs[n], * last = NULL;
    size_t at = 0;
    while (at < segments) {
      unsigned flags;
      size_t next;
      for (; e < edge_count && edges[e].gap == i && edges[e].at == at; e++) {
        inside[edges[e].which] += (size_t)(ptrdiff_t)edges[e].step;
      }
      next = e < edge_count && edges[e].gap == i ? edges[e].at : segments;
      flags = inside[0] ? (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER
                        : (inside[1] ? (unsigned)GLAY_GAP_BEFORE : 0u) | (inside[2] ? (unsigned)GLAY_GAP_AFTER : 0u);
      if (last && last->flags == flags) {
        last->end = next;
      }
      else {
        last = &runs[n++];
        last->end = next;
        last->flags = flags;
      }
      at = next;
    }
    while (e < edge_count && edges[e].gap == i) {
      e++; /* the ends at the last track */
    }
    gaps[i].runs = first;
    gaps[i].run_count = (size_t)(&runs[n] - first);
  }
  return n;
}

GLAY_Result glay__gaps_grid(const GLAY_Allocator * a, const GLAY_GapSpan * const gutters[2], const size_t count[2],
    size_t rows_before, const GLAY_GapSpan extent[2], const GLAY_GapArea * areas, size_t area_count, uint64_t limit, GLAY_FragmentGaps ** out,
    GLAY_Error * error) {
  GLAY_Result r;
  Record rec;
  Edge * edges = NULL;
  size_t sides[2] = {0, 0}, n = 0;
  *out = NULL;
  for (size_t i = 0; i < area_count; i++) {
    sides[0] += touched(&areas[i], 0, count[0]);
    sides[1] += touched(&areas[i], 1, count[1]);
    if ((uint64_t)sides[0] + sides[1] > limit || sides[0] + sides[1] > SIZE_MAX / (4 * sizeof *edges)) {
      return gaps_fail(error, GLAY_ERR_LIMIT, "The items of a grid lie beside more gaps than the limit allows", "max_grid_cells");
    }
  }
  /* A run starts at an edge or at its gap's start. */
  const size_t most = sides[0] > sides[1] ? sides[0] : sides[1];
  if (most && !(edges = (Edge *)a->malloc_fn(a->ctx, most * 2 * sizeof *edges))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  if ((r = record_make(a, GLAY_GAPS_GRID, count[0], count[1], count[0] + count[1],
           count[0] + count[1] + 2 * (sides[0] + sides[1]), &rec, error)) != GLAY_OK) {
    a->free_fn(a->ctx, edges);
    return r;
  }
  /* Every column gap meets the same row gaps, and the other way round. */
  GLAY_GapJunction * met[2] = {rec.junctions, rec.junctions + count[1]};
  for (int x = 0; x < 2; x++) {
    size_t m = 0;
    for (size_t i = 0; i < count[1 - x]; i++) {
      met[x][i] = (GLAY_GapJunction){gutters[1 - x][i].start, gutters[1 - x][i].end, i};
    }
    for (size_t i = 0; i < count[x]; i++) {
      set_gap(&rec.gaps[x][i], x, gutters[x][i], extent[1 - x]);
      rec.gaps[x][i].number = x == GLAY_GAP_ROW ? rows_before + i : i;
      rec.gaps[x][i].junctions = met[x];
      rec.gaps[x][i].junction_count = count[1 - x];
    }
    for (size_t i = 0; count[x] && i < area_count; i++) {
      const GLAY_GapArea * it = &areas[i];
      if (it->start[x] > 0) {
        m = put_edges(edges, m, it, x, it->start[x] - 1, 2);
      }
      for (uint32_t t = it->start[x]; t + 1 < it->end[x]; t++) {
        m = put_edges(edges, m, it, x, t, 0);
      }
      if (it->end[x] <= count[x]) {
        m = put_edges(edges, m, it, x, it->end[x] - 1, 1);
      }
    }
    if (m) {
      qsort(edges, m, sizeof *edges, by_edge);
    }
    n += make_runs(rec.gaps[x], count[x], count[1 - x] + 1, edges, m, rec.runs + n);
  }
  a->free_fn(a->ctx, edges);
  *out = rec.out;
  return GLAY_OK;
}

/* ---- columns ---- */

/* How many of `rows` from the first on have their columns in the same places, what spans them between two of those among them. `*after`: with what
   follows them and is of none. */
static size_t rows_alike(const GLAY_ColumnRow * rows, size_t count, size_t * after) {
  const GLAY_ColumnRow * of = rows->spanner ? NULL : rows;
  size_t n = 1, i = 1;
  for (; i < count; i++) {
    if (!rows[i].spanner) {
      if (of && (rows[i].lead != of->lead || rows[i].between != of->between)) {
        break;
      }
      of = &rows[i];
      n = i + 1;
    }
    else if (rows[i].under) {
      n = i + 1; /* (the gaps go on to the row gap above it) */
    }
  }
  *after = i;
  return n;
}

/* Where row `i` of `n` is: what spans the columns takes all that is between the two rows, or row gaps, that it is between. */
static GLAY_GapSpan row_along(const GLAY_ColumnRow * rows, size_t n, size_t i) {
  GLAY_GapSpan s = rows[i].along;
  if (rows[i].spanner) {
    s.start = rows[i].under ? rows[i].gap.end : i ? rows[i - 1].along.end : s.start;
    s.end = i + 1 == n ? s.end : rows[i + 1].under ? rows[i + 1].gap.start : rows[i + 1].along.start;
  }
  return s;
}

static unsigned beside(const GLAY_ColumnRow * row, size_t k) {
  return row->spanner ? (unsigned)GLAY_GAP_CROSSED | GLAY_GAP_BEFORE | GLAY_GAP_AFTER
                      : (k < row->columns ? (unsigned)GLAY_GAP_BEFORE : 0u) | (k + 1 < row->columns ? (unsigned)GLAY_GAP_AFTER : 0u);
}

/* Whether something else than beside the gap before it is beside gap `k`, in one of the rows. */
static bool differs(const GLAY_ColumnRow * rows, size_t n, size_t k) {
  for (size_t i = 0; k && i < n; i++) {
    if (!rows[i].spanner && (rows[i].columns == k || rows[i].columns == k + 1)) {
      return true;
    }
  }
  return !k;
}

/* What is beside a row gap, a column at a time: `inner` + 1 of them, those above it and those below. */
static GLAY_GapRun * row_runs(const GLAY_ColumnRow * above, const GLAY_ColumnRow * below, size_t inner, GLAY_GapRun * run) {
  const size_t most = inner + 1, a = above->spanner || above->columns > most ? most : above->columns,
               b = below->spanner || below->columns > most ? most : below->columns, both = a < b ? a : b, one = a < b ? b : a;
  if (both) {
    *run++ = (GLAY_GapRun){both, (unsigned)GLAY_GAP_BEFORE | GLAY_GAP_AFTER};
  }
  if (one > both) {
    *run++ = (GLAY_GapRun){one, a > b ? GLAY_GAP_BEFORE : GLAY_GAP_AFTER};
  }
  return run;
}

GLAY_Result glay__gaps_columns(const GLAY_Allocator * a, const GLAY_ColumnRow * rows, size_t row_count, size_t count, GLAY_GapSpan across,
    size_t row_total, GLAY_ColumnGapFn where, const void * ctx, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const size_t inner = count ? count - 1 : 0;
  Record rec;
  GLAY_Result r;
  size_t gaps = 0, junctions = 0, most = inner, at = 0, under = 0, first = 0;
  uint64_t runs = 0, work = 0;
  *out = NULL;
  while (first < row_count && rows[first].spanner && !(first + 1 < row_count && rows[first + 1].under)) {
    first++; /* (nothing is between two columns before the first row of them) */
  }
  for (size_t i = first, n, all; i < row_count; i += all) {
    size_t widest = 0;
    n = rows_alike(rows + i, row_count - i, &all);
    for (size_t k = i; k < i + n; k++) {
      const size_t over = !rows[k].spanner && rows[k].columns > inner + 1 ? rows[k].columns - 1 - inner : 0;
      widest = !rows[k].spanner && rows[k].columns > widest ? rows[k].columns : widest;
      gaps += over;
      runs += over ? 1 : 0;
      most = inner + over > most ? inner + over : most;
      if (k > i && rows[k].under) {
        under++;
        runs += 2;
        junctions += under == 1 ? inner : 0;
      }
    }
    gaps += inner;
    junctions += n - 1;
    /* Past the widest row nothing is beside any gap, and they share what is said of the first. */
    work += (uint64_t)(widest < inner ? widest + 1 : inner) * n;
    if (work > limit || gaps > limit) {
      return gaps_fail(error, GLAY_ERR_LIMIT, "The gaps between columns change more often than the limit allows", "max_grid_cells");
    }
    for (size_t k = 0; k < inner && k <= widest; k++) {
      runs += differs(rows + i, n, k) ? n : 0;
    }
  }
  if ((r = record_make(a, GLAY_GAPS_MULTICOL, gaps, under, junctions, (size_t)runs, &rec, error)) != GLAY_OK) {
    return r;
  }
  GLAY_GapJunction * met = rec.junctions, * crossed = NULL;
  GLAY_GapRun * run = rec.runs;
  under = 0;
  for (size_t i = first, n, all; i < row_count; i += all) {
    const GLAY_ColumnRow * row = rows + i;
    const GLAY_GapRun * shared = NULL;
    size_t shared_count = 0;
    n = rows_alike(row, row_count - i, &all);
    const GLAY_GapJunction * mine = met;
    const GLAY_ColumnRow * placed = row;
    const size_t base = at;
    for (size_t k = 1; placed->spanner && k < n; k++) {
      placed = &row[k];
    }
    for (size_t k = 0; k + 1 < n; k++) {
      const GLAY_GapSpan here = row_along(row, n, k), next = row_along(row, n, k + 1);
      *met++ = (GLAY_GapJunction){here.end, next.start, GLAY_GAP_NONE};
      if (row[k + 1].under) {
        GLAY_Gap * g = &rec.gaps[1][under];
        met[-1] = (GLAY_GapJunction){row[k + 1].gap.start, row[k + 1].gap.end, under++};
        set_gap(g, GLAY_GAP_ROW, row[k + 1].gap, across);
        g->number = row[k + 1].number;
        g->runs = run;
        run = row_runs(&row[k], &row[k + 1], inner, run);
        g->run_count = (size_t)(run - g->runs);
        g->junction_count = inner; /* (all rows that wrap are alike: these are the gaps of every one of them) */
      }
    }
    for (size_t k = 0; k < inner; k++) {
      GLAY_Gap * g = &rec.gaps[0][at++];
      set_gap(g, GLAY_GAP_COLUMN, where(ctx, placed, k), (GLAY_GapSpan){row_along(row, n, 0).start, row_along(row, n, n - 1).end});
      g->number = k;
      g->junctions = n > 1 ? mine : NULL;
      g->junction_count = n - 1;
      if (!shared || differs(row, n, k)) {
        shared = run;
        for (size_t t = 0; t < n; t++) {
          *run++ = (GLAY_GapRun){t + 1, beside(&row[t], k)};
        }
        shared_count = (size_t)(run - shared);
      }
      g->runs = shared;
      g->run_count = shared_count;
    }
    if (under && !crossed) {
      crossed = met;
      for (size_t k = 0; k < inner; k++) {
        const GLAY_LogicalRect * rect = &rec.gaps[0][base + k].rect;
        bool clamped = false;
        *met++ = (GLAY_GapJunction){rect->offset.inline_offset, glay_unit_add(rect->offset.inline_offset, rect->size.inline_size, &clamped), base + k};
      }
      for (size_t k = 0; k < rec.out->count[1]; k++) {
        rec.gaps[1][k].junctions = inner ? crossed : NULL;
      }
    }
    for (size_t t = 0; t < n; t++) {
      const GLAY_GapRun * both = run;
      if (row[t].spanner) {
        continue;
      }
      if (row[t].columns > inner + 1) {
        *run++ = (GLAY_GapRun){1, GLAY_GAP_BEFORE | GLAY_GAP_AFTER};
      }
      for (size_t k = inner; k + 1 < row[t].columns; k++) {
        GLAY_Gap * g = &rec.gaps[0][at++];
        set_gap(g, GLAY_GAP_COLUMN, where(ctx, &row[t], k), row[t].along);
        g->number = k;
        g->runs = both;
        g->run_count = 1;
      }
    }
  }
  rec.out->total[0] = most;
  rec.out->total[1] = row_total;
  *out = rec.out;
  return GLAY_OK;
}

/* ---- flex ---- */

static int by_start(const void * a, const void * b) {
  const GLAY_GapSpan * x = (const GLAY_GapSpan *)a, * y = (const GLAY_GapSpan *)b;
  const int32_t p = glay_unit_to_raw(x->start), q = glay_unit_to_raw(y->start);
  return p < q ? -1 : p > q;
}

GLAY_Result glay__gaps_flex(const GLAY_Allocator * a, const GLAY_GapLine * lines, size_t line_count,
    const GLAY_GapSpan * gaps, GLAY_GapSpan main, bool column, bool reversed, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  /* The gaps between items are column gaps where the main axis is the inline axis. */
  const int item = column ? GLAY_GAP_ROW : GLAY_GAP_COLUMN, line = 1 - item;
  const size_t item_gaps = line_count ? lines[line_count - 1].first + lines[line_count - 1].count : 0;
  const size_t line_gaps = line_count ? line_count - 1 : 0;
  GLAY_Result r;
  Record rec;
  GLAY_GapSpan * met = NULL;
  size_t n = 0;
  *out = NULL;
  if (item_gaps > SIZE_MAX / (4 * sizeof(GLAY_Gap)) || line_gaps > SIZE_MAX / (4 * sizeof(GLAY_Gap))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  /* A line's gaps are met by the gap before the line and by the one after it. */
  if (line_gaps && item_gaps && !(met = (GLAY_GapSpan *)a->malloc_fn(a->ctx, item_gaps * sizeof *met))) {
    return gaps_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  if ((r = record_make(a, GLAY_GAPS_FLEX, item == 0 ? item_gaps : line_gaps, item == 0 ? line_gaps : item_gaps,
           line_gaps ? 2 * item_gaps : 0, item_gaps + line_gaps, &rec, error)) != GLAY_OK) {
    a->free_fn(a->ctx, met);
    return r;
  }
  for (size_t i = 0; i < item_gaps + line_gaps; i++) {
    rec.runs[i].end = 1;
  }
  for (size_t l = 0; l < line_gaps; l++) {
    const GLAY_GapLine * low = &lines[reversed ? l + 1 : l], * high = &lines[reversed ? l : l + 1];
    GLAY_Gap * g = &rec.gaps[line][l];
    GLAY_GapJunction * first = &rec.junctions[n];
    size_t m = 0, made = 0;
    set_gap(g, line, (GLAY_GapSpan){low->cross.end, high->cross.start}, main);
    g->number = lines[l].line;
    for (int side = 0; side < 2; side++) {
      const GLAY_GapLine * ln = side ? high : low;
      for (size_t i = 0; i < ln->count; i++) {
        met[m++] = gaps[ln->first + i];
      }
    }
    if (m) {
      qsort(met, m, sizeof *met, by_start); /* (a negative margin can put a later gap before an earlier one) */
    }
    for (size_t i = 0; i < m; i++) {
      const GLAY_Unit s = glay_unit_max_of(met[i].start, main.start), e = glay_unit_min_of(met[i].end, main.end);
      if (glay_unit_to_raw(s) > glay_unit_to_raw(e)) {
        continue; /* outside the content box, where no line gap reaches */
      }
      if (made && glay_unit_to_raw(s) <= glay_unit_to_raw(first[made - 1].end)) {
        first[made - 1].end = glay_unit_max_of(first[made - 1].end, e);
      }
      else {
        first[made++] = (GLAY_GapJunction){s, e, GLAY_GAP_NONE};
      }
    }
    g->junctions = first;
    g->junction_count = made;
    g->runs = &rec.runs[item_gaps + l];
    g->run_count = 1;
    rec.runs[item_gaps + l].end = made + 1;
    n += made;
  }
  for (size_t l = 0; l < line_count; l++) {
    /* The line gaps that touch it, by where they are. */
    const size_t lower = reversed ? l : l - 1, upper = reversed ? l - 1 : l; /* (l - 1 at 0 is past every gap) */
    for (size_t i = 0; i < lines[l].count; i++) {
      const size_t at = lines[l].first + i;
      GLAY_Gap * g = &rec.gaps[item][at];
      set_gap(g, item, gaps[at], lines[l].cross);
      g->number = lines[l].number + i;
      g->runs = &rec.runs[at];
      g->run_count = 1;
      if (lower < line_gaps) {
        g->before.start = lines[reversed ? l + 1 : l - 1].cross.end;
        g->before.crossing = lower;
      }
      if (upper < line_gaps) {
        g->after.end = lines[reversed ? l - 1 : l + 1].cross.start;
        g->after.crossing = upper;
      }
    }
  }
  a->free_fn(a->ctx, met);
  *out = rec.out;
  return GLAY_OK;
}
