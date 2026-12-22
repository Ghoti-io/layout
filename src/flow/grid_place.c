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
 * Grid item placement (CSS Grid 2, 8.3 to 8.5) over data alone: line numbers, names and spans in, grid areas out
 * (grid.h).
 *
 * The occupied cells are a bitmap, one bit a cell, grown as the implicit grid grows. Dense packing restarts its search at
 * the start of the grid for each item, which is quadratic in the items; but cells are only ever added, so a position
 * found unfit for a span stays unfit, and each search resumes where the last search for the same span ended. The work
 * of searching and marking is counted and held to a multiple of the cell limit.
 */

#include "grid.h"

#include <stdlib.h>
#include <string.h>

#include "../core/error_internal.h"

static GLAY_Result place_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* ---- line names ---- */

GLAY_Result glay__grid_names_add(const GLAY_Allocator * a, GLAY_GridNames * names, const char * name, size_t length,
    int32_t line, uint64_t limit, GLAY_Error * error) {
  if (names->count == names->capacity) {
    size_t cap = names->capacity ? names->capacity * 2 : 16;
    GLAY_GridName * n;
    if ((uint64_t)names->count >= limit) {
      return place_fail(error, GLAY_ERR_LIMIT, "A grid has more named lines than the cell limit allows", "max_grid_cells");
    }
    if (cap > SIZE_MAX / sizeof *n || !(n = (GLAY_GridName *)a->calloc_fn(a->ctx, cap, sizeof *n))) {
      return place_fail(error, GLAY_ERR_OOM, "Out of memory keeping a grid's line names", NULL);
    }
    if (names->count) {
      memcpy(n, names->at, names->count * sizeof *n);
    }
    a->free_fn(a->ctx, names->at);
    names->at = n;
    names->capacity = cap;
  }
  names->at[names->count].name = name;
  names->at[names->count].length = (uint32_t)length;
  names->at[names->count].line = line;
  names->at[names->count].implicit = false;
  names->count++;
  return GLAY_OK;
}

static int name_cmp(const void * a, const void * b) {
  const GLAY_GridName * x = (const GLAY_GridName *)a, * y = (const GLAY_GridName *)b;
  int c = memcmp(x->name, y->name, x->length < y->length ? x->length : y->length);
  if (c == 0 && x->length != y->length) {
    c = x->length < y->length ? -1 : 1;
  }
  if (c == 0 && x->line != y->line) {
    c = x->line < y->line ? -1 : 1;
  }
  return c;
}

/* The same, with an author's name before an area's of the same line, which is then the one dropped. */
static int name_order(const void * a, const void * b) {
  const int c = name_cmp(a, b);
  return c ? c : (int)((const GLAY_GridName *)a)->implicit - (int)((const GLAY_GridName *)b)->implicit;
}

void glay__grid_names_sort(GLAY_GridNames * names) {
  size_t kept = 0;
  if (names->count < 2) {
    return;
  }
  qsort(names->at, names->count, sizeof *names->at, name_order);
  for (size_t i = 0; i < names->count; i++) {
    if (!kept || name_cmp(&names->at[kept - 1], &names->at[i]) != 0) {
      names->at[kept++] = names->at[i];
    }
  }
  names->count = kept;
}

void glay__grid_names_free(const GLAY_Allocator * a, GLAY_GridNames * names) {
  a->free_fn(a->ctx, names->at);
  memset(names, 0, sizeof *names);
}

/* `entry`'s name against `name` followed by `suffix`. */
static int name_against(const GLAY_GridName * entry, const char * name, size_t length, const char * suffix) {
  const size_t tail = strlen(suffix), whole = length + tail;
  const size_t n = entry->length < length ? entry->length : length;
  int c = memcmp(entry->name, name, n);
  if (c == 0 && entry->length > length) {
    const size_t m = entry->length - length < tail ? entry->length - length : tail;
    c = memcmp(entry->name + length, suffix, m);
  }
  if (c == 0 && entry->length != whole) {
    c = entry->length < whole ? -1 : 1;
  }
  return c;
}

/* The entries of `name` + `suffix`: [*from, *to), their lines ascending. */
static void name_range(const GLAY_GridNames * names, const char * name, size_t length, const char * suffix, size_t * from,
    size_t * to) {
  size_t lo = 0, hi = names->count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (name_against(&names->at[mid], name, length, suffix) < 0) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  *from = lo;
  hi = names->count;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (name_against(&names->at[mid], name, length, suffix) <= 0) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  *to = lo;
}

/* ---- line-based placement (8.3) ---- */

/* The line a `<integer> <custom-ident>?` contributes: the nth (of that name), counting from the end of the explicit grid
   where negative; "if not enough lines with that name exist, all implicit grid lines are assumed to have that name". */
static int64_t nth_line(const GLAY_GridLines * lines, int64_t n, const char * name, size_t length) {
  const int64_t last = lines->explicit_tracks;
  size_t from, to;
  if (!name) {
    return n > 0 ? n - 1 : last + 1 + n;
  }
  name_range(&lines->names, name, length, "", &from, &to);
  const int64_t have = (int64_t)(to - from);
  if (n > 0) {
    return n <= have ? lines->names.at[from + (size_t)n - 1].line : last + (n - have);
  }
  return -n <= have ? lines->names.at[to - (size_t)-n].line : -(-n - have);
}

/* The line `span` lines (of that name) from `at`, endward or startward; the implicit lines on the side of the explicit
   grid searched toward are assumed to have the name. */
static int64_t span_line(const GLAY_GridLines * lines, int64_t at, int64_t n, const char * name, size_t length, bool forward) {
  const int64_t last = lines->explicit_tracks;
  size_t from, to, lo, hi;
  if (!name) {
    return forward ? at + n : at - n;
  }
  name_range(&lines->names, name, length, "", &from, &to);
  /* The first of the name's lines past `at` (forward) or at or past it (backward). */
  lo = from;
  hi = to;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (lines->names.at[mid].line < at + (forward ? 1 : 0)) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  if (forward) {
    const int64_t have = (int64_t)(to - lo);
    return n <= have ? lines->names.at[lo + (size_t)n - 1].line : (at > last ? at : last) + (n - have);
  }
  const int64_t have = (int64_t)(lo - from);
  return n <= have ? lines->names.at[lo - (size_t)n].line : (at < 0 ? at : 0) - (n - have);
}

/* An item's placement in one axis: [start, end) lines where `definite`, else a span to be placed. */
typedef struct Range {
  bool definite;
  int64_t start, end; /* definite */
  int64_t span;       /* else */
  bool clamped;       /* it was cut at the limits of a grid */
} Range;

/* A bare `<custom-ident>`: the first line of the area edge's name, else `1 <custom-ident>`. */
static GLAY_GridLine read_ident(const GLAY_GridLines * lines, GLAY_GridLine g, const char * suffix) {
  size_t from, to;
  if (g.kind != GLAY_GRID_LINE_IDENT) {
    return g;
  }
  g.kind = GLAY_GRID_LINE_NUMBER;
  name_range(&lines->names, g.name, g.length, suffix, &from, &to);
  if (to > from) {
    g.n = (int64_t)lines->names.at[from].line + 1;
    g.name = NULL;
  }
  else {
    g.n = 1;
  }
  return g;
}

static Range resolve(const GLAY_GridLines * lines, GLAY_GridLine s, GLAY_GridLine e) {
  const int64_t beyond = lines->fixed ? 0 : GLAY_GRID_LINE_LIMIT;
  const int64_t low = -beyond, high = (int64_t)lines->explicit_tracks + beyond;
  const int64_t most = (int64_t)lines->explicit_tracks + 2 * GLAY_GRID_LINE_LIMIT;
  Range r = {false, 0, 0, 1, false};
  s = read_ident(lines, s, "-start");
  e = read_ident(lines, e, "-end");
  if (s.kind == GLAY_GRID_LINE_SPAN && e.kind == GLAY_GRID_LINE_SPAN) {
    e.kind = GLAY_GRID_LINE_AUTO;
  }
  /* Held so that no sum below overflows; past the clamp, every value places alike. */
  s.n = s.n > 2 * most ? 2 * most : s.n < -2 * most ? -2 * most : s.n;
  e.n = e.n > 2 * most ? 2 * most : e.n < -2 * most ? -2 * most : e.n;
  if (s.kind != GLAY_GRID_LINE_NUMBER && e.kind != GLAY_GRID_LINE_NUMBER) {
    const GLAY_GridLine * span = s.kind == GLAY_GRID_LINE_SPAN ? &s : e.kind == GLAY_GRID_LINE_SPAN ? &e : NULL;
    /* "If the placement contains only a span for a named line, replace it with a span of 1." */
    r.span = span && !span->name ? (span->n < most ? span->n : most) : 1;
    r.span = lines->fixed && r.span > high ? high : r.span;
    return r;
  }
  r.definite = true;
  if (s.kind == GLAY_GRID_LINE_NUMBER) {
    r.start = nth_line(lines, s.n, s.name, s.length);
  }
  if (e.kind == GLAY_GRID_LINE_NUMBER) {
    r.end = nth_line(lines, e.n, e.name, e.length);
  }
  if (s.kind == GLAY_GRID_LINE_NUMBER && e.kind == GLAY_GRID_LINE_NUMBER) {
    if (r.start > r.end) {
      const int64_t t = r.start;
      r.start = r.end;
      r.end = t;
    }
    else if (r.start == r.end) {
      r.end = r.start + 1;
    }
  }
  else if (s.kind == GLAY_GRID_LINE_NUMBER) {
    r.end = e.kind == GLAY_GRID_LINE_SPAN ? span_line(lines, r.start, e.n, e.name, e.length, true) : r.start + 1;
  }
  else {
    r.start = s.kind == GLAY_GRID_LINE_SPAN ? span_line(lines, r.end, s.n, s.name, s.length, false) : r.end - 1;
  }
  /* #overlarge-grids: clamp the area to the limited grid. */
  r.clamped = !lines->fixed && (r.start < low || r.end > high);
  if (r.start >= high) {
    r.start = high - 1;
    r.end = high;
  }
  else if (r.end <= low) {
    r.start = low;
    r.end = low + 1;
  }
  else {
    r.start = r.start < low ? low : r.start;
    r.end = r.end > high ? high : r.end;
  }
  return r;
}

void glay__grid_abspos_lines(const GLAY_GridLines * lines, GLAY_GridLine s, GLAY_GridLine e, int64_t first,
    int64_t last, bool has[2], int64_t at[2]) {
  GLAY_GridLine line[2] = {read_ident(lines, s, "-start"), read_ident(lines, e, "-end")};
  /* The text does not say whether a line that does not exist becomes `auto` before or after conflicting lines are put in
     order (8.3.1); both pinned browsers put them in order first, and give the second of two equal lines a span of 1. */
  for (int i = 0; i < 2; i++) {
    /* Held so that no sum overflows: past every track there can be, all lines are alike. */
    const int64_t most = 4 * GLAY_GRID_LINE_LIMIT;
    line[i].n = line[i].n > most ? most : line[i].n < -most ? -most : line[i].n;
    has[i] = line[i].kind == GLAY_GRID_LINE_NUMBER;
    at[i] = has[i] ? nth_line(lines, line[i].n, line[i].name, line[i].length) : 0;
  }
  for (int i = 0; i < 2; i++) {
    if (line[i].kind == GLAY_GRID_LINE_SPAN && line[1 - i].kind == GLAY_GRID_LINE_NUMBER) {
      at[i] = span_line(lines, at[1 - i], line[i].n, line[i].name, line[i].length, i == 1);
      has[i] = true;
      break;
    }
  }
  if (has[0] && has[1]) {
    if (at[0] > at[1]) {
      const int64_t t = at[0];
      at[0] = at[1];
      at[1] = t;
    }
    at[1] += at[0] == at[1];
  }
  for (int i = 0; i < 2; i++) {
    has[i] = has[i] && at[i] >= first && at[i] <= last;
  }
}

/* ---- the occupied cells ---- */

typedef struct Cells {
  const GLAY_Allocator * a;
  uint64_t * bits;
  size_t rows, words;       /* rows and words a row allocated */
  uint64_t work, budget;
  uint64_t max_tracks, max_cells;
  int64_t width, height;    /* the implicit grid so far, minor and major */
  GLAY_Error * error;
} Cells;

static GLAY_Result charge(Cells * g, uint64_t n) {
  g->work += n;
  return g->work > g->budget
             ? place_fail(g->error, GLAY_ERR_LIMIT, "Placing a grid's items takes more work than the cell limit allows",
                   "max_grid_cells")
             : GLAY_OK;
}

/* Make the grid at least `width` by `height`. */
static GLAY_Result grow(Cells * g, int64_t width, int64_t height) {
  width = width > g->width ? width : g->width;
  height = height > g->height ? height : g->height;
  if ((uint64_t)width > g->max_tracks || (uint64_t)height > g->max_tracks) {
    return place_fail(g->error, GLAY_ERR_LIMIT, "A grid has more tracks than the limit allows", "max_grid_tracks");
  }
  if (height && (uint64_t)width > g->max_cells / (uint64_t)height) {
    return place_fail(g->error, GLAY_ERR_LIMIT, "A grid has more cells than the limit allows", "max_grid_cells");
  }
  g->width = width;
  g->height = height;
  return GLAY_OK;
}

/* Give the bitmap room for the cells below `height` and left of `width`. */
static GLAY_Result reserve(Cells * g, int64_t width, int64_t height) {
  size_t words = (size_t)((width + 63) / 64), rows = (size_t)height;
  uint64_t * bits;
  if (words <= g->words && rows <= g->rows) {
    return GLAY_OK;
  }
  words = words > g->words ? (words > 2 * g->words ? words : 2 * g->words) : g->words;
  rows = rows > g->rows ? (rows > 2 * g->rows ? rows : 2 * g->rows) : g->rows;
  if (rows > SIZE_MAX / sizeof *bits / words ||
      !(bits = (uint64_t *)g->a->calloc_fn(g->a->ctx, rows * words, sizeof *bits))) {
    return place_fail(g->error, GLAY_ERR_OOM, "Out of memory placing a grid's items", NULL);
  }
  for (size_t i = 0; i < g->rows; i++) {
    memcpy(bits + i * words, g->bits + i * g->words, g->words * sizeof *bits);
  }
  g->a->free_fn(g->a->ctx, g->bits);
  g->bits = bits;
  g->words = words;
  g->rows = rows;
  return charge(g, rows * words / 8);
}

/* The bits of word `i` of a row that lie in [from, to). */
static uint64_t window(size_t i, int64_t from, int64_t to) {
  const int64_t base = (int64_t)i * 64;
  uint64_t m = ~(uint64_t)0;
  if (from > base) {
    m &= ~(uint64_t)0 << (from - base);
  }
  if (to < base + 64) {
    m &= ~(uint64_t)0 >> (base + 64 - to);
  }
  return m;
}

static GLAY_Result mark(Cells * g, int64_t r, int64_t h, int64_t c, int64_t w) {
  GLAY_Result res;
  if ((res = grow(g, c + w, r + h)) != GLAY_OK || (res = reserve(g, c + w, r + h)) != GLAY_OK ||
      (res = charge(g, (uint64_t)h * (uint64_t)(w / 64 + 1))) != GLAY_OK) {
    return res;
  }
  for (int64_t y = r; y < r + h; y++) {
    for (size_t i = (size_t)(c / 64); i <= (size_t)((c + w - 1) / 64); i++) {
      g->bits[(size_t)y * g->words + i] |= window(i, c, c + w);
    }
  }
  return GLAY_OK;
}

/* The highest occupied column of [c, c + w) in the first of the rows [r, r + h) that has one, in `*column` and `*row`;
   false in `*occupied` when they are all free. Every start up to `*column` would cover it. */
static GLAY_Result conflict(Cells * g, int64_t r, int64_t h, int64_t c, int64_t w, bool * occupied, int64_t * row,
    int64_t * column) {
  const int64_t end = c + w < (int64_t)g->words * 64 ? c + w : (int64_t)g->words * 64;
  uint64_t seen = 1;
  *occupied = false;
  for (int64_t y = r; y < r + h && y < (int64_t)g->rows && c < end; y++) {
    for (size_t i = (size_t)((end - 1) / 64) + 1; i-- > (size_t)(c / 64);) {
      const uint64_t set = g->bits[(size_t)y * g->words + i] & window(i, c, end);
      seen++;
      if (set) {
        int top = 63;
        while (!(set >> top & 1)) {
          top--;
        }
        *occupied = true;
        *row = y;
        *column = (int64_t)i * 64 + top;
        return charge(g, seen);
      }
    }
  }
  return charge(g, seen + (uint64_t)h);
}

/* ---- where a dense search for a span last ended ---- */

typedef struct Memo {
  uint64_t key, span; /* 0 key: empty */
  int64_t row, column;
} Memo;

static Memo * memo_find(Memo * table, size_t size, uint64_t key, uint64_t span) {
  uint64_t h = (key * 0x9E3779B97F4A7C15u) ^ (span * 0xC2B2AE3D27D4EB4Fu);
  for (size_t i = (size_t)(h >> 32) & (size - 1);; i = (i + 1) & (size - 1)) {
    if (!table[i].key || (table[i].key == key && table[i].span == span)) {
      return &table[i];
    }
  }
}

/* ---- the auto-placement algorithm (8.5) ---- */

GLAY_Result glay__grid_place(const GLAY_Allocator * a, const GLAY_GridLines lines[2], const GLAY_GridItemLines * items,
    size_t count, bool column_flow, bool dense, uint64_t max_tracks, uint64_t max_cells, GLAY_GridArea * areas,
    GLAY_GridExtent * extent, GLAY_Error * error) {
  /* The minor axis is the one auto-placement fills first: the columns in row flow. */
  const int minor = column_flow ? 1 : 0, major = 1 - minor;
  Range * ranges = NULL;
  int64_t * cursor = NULL;
  Memo * memo = NULL;
  size_t memo_size = 0;
  Cells g;
  int64_t low[2] = {0, 0}, high[2], widest = count ? 1 : 0; /* a grid with no items has its explicit tracks alone */
  GLAY_Result r = GLAY_OK;
  memset(&g, 0, sizeof g);
  extent->clamped = false;
  g.a = a;
  g.error = error;
  g.max_tracks = max_tracks;
  g.max_cells = max_cells;
  g.budget = max_cells * 4 + (uint64_t)count * 256 + 4096;
  high[0] = lines[0].explicit_tracks;
  high[1] = lines[1].explicit_tracks;
  if (count) {
    for (memo_size = 4; memo_size < 2 * count && memo_size <= SIZE_MAX / 4;) {
      memo_size *= 2;
    }
    ranges = (Range *)a->calloc_fn(a->ctx, count, 2 * sizeof *ranges);
    memo = dense ? (Memo *)a->calloc_fn(a->ctx, memo_size, sizeof *memo) : NULL;
    if (!ranges || (dense && !memo)) {
      r = place_fail(error, GLAY_ERR_OOM, "Out of memory placing a grid's items", NULL);
      goto done;
    }
  }
  /* Step 1: what is definite, and how far it reaches. */
  for (size_t i = 0; i < count; i++) {
    for (int x = 0; x < 2; x++) {
      Range * g1 = &ranges[2 * i + (size_t)x];
      *g1 = resolve(&lines[x], items[i].start[x], items[i].end[x]);
      extent->clamped = extent->clamped || g1->clamped;
      if (g1->definite) {
        low[x] = g1->start < low[x] ? g1->start : low[x];
        high[x] = g1->end > high[x] ? g1->end : high[x];
      }
      else if (x == minor) {
        widest = g1->span > widest ? g1->span : widest;
      }
    }
  }
  if ((r = grow(&g, high[minor] - low[minor], high[major] - low[major])) != GLAY_OK) {
    goto done;
  }
  for (size_t i = 0; i < count; i++) {
    const Range * mi = &ranges[2 * i + (size_t)minor], * ma = &ranges[2 * i + (size_t)major];
    for (int x = 0; x < 2; x++) {
      const Range * g1 = &ranges[2 * i + (size_t)x];
      if (g1->definite) {
        areas[i].start[x] = (int32_t)(g1->start - low[x]);
        areas[i].end[x] = (int32_t)(g1->end - low[x]);
      }
    }
    if (mi->definite && ma->definite &&
        (r = mark(&g, ma->start - low[major], ma->end - ma->start, mi->start - low[minor], mi->end - mi->start)) != GLAY_OK) {
      goto done;
    }
  }
  /* Step 2: the items locked to a row. */
  if (count && !dense && g.height &&
      !(cursor = (int64_t *)a->calloc_fn(a->ctx, (size_t)g.height, sizeof *cursor))) {
    r = place_fail(error, GLAY_ERR_OOM, "Out of memory placing a grid's items", NULL);
    goto done;
  }
  for (size_t i = 0; i < count; i++) {
    const Range * mi = &ranges[2 * i + (size_t)minor], * ma = &ranges[2 * i + (size_t)major];
    Memo * m = NULL;
    if (mi->definite || !ma->definite) {
      continue;
    }
    const int64_t y = ma->start - low[major], h = ma->end - ma->start, w = mi->span;
    int64_t c = dense ? 0 : cursor[y];
    if (dense) {
      m = memo_find(memo, memo_size, (uint64_t)y << 2 | 1, (uint64_t)h << 32 | (uint64_t)w);
      c = m->key ? m->column : 0;
    }
    for (;;) {
      bool occupied;
      int64_t row, column;
      if ((r = conflict(&g, y, h, c, w, &occupied, &row, &column)) != GLAY_OK) {
        goto done;
      }
      if (!occupied) {
        break;
      }
      c = column + 1;
    }
    areas[i].start[minor] = (int32_t)c;
    areas[i].end[minor] = (int32_t)(c + w);
    if ((r = mark(&g, y, h, c, w)) != GLAY_OK) {
      goto done;
    }
    if (dense) {
      m->key = (uint64_t)y << 2 | 1;
      m->span = (uint64_t)h << 32 | (uint64_t)w;
      m->column = c;
    }
    else {
      cursor[y] = c + w;
    }
  }
  /* Step 3: the implicit grid's columns. */
  if ((r = grow(&g, widest, g.height)) != GLAY_OK) {
    goto done;
  }
  /* Step 4: the rest. */
  {
    int64_t at_row = 0, at_column = 0;
    for (size_t i = 0; i < count; i++) {
      const Range * mi = &ranges[2 * i + (size_t)minor], * ma = &ranges[2 * i + (size_t)major];
      Memo * m = NULL;
      int64_t y, c = 0, h, w;
      uint64_t key = 0, span = 0;
      if (ma->definite) {
        continue;
      }
      h = ma->span;
      w = mi->definite ? mi->end - mi->start : mi->span;
      if (mi->definite) {
        c = mi->start - low[minor];
        if (dense) {
          key = (uint64_t)c << 2 | 2;
        }
        else {
          at_row += c < at_column ? 1 : 0;
          at_column = c;
        }
      }
      else {
        key = 3;
      }
      if (dense) {
        span = (uint64_t)h << 32 | (uint64_t)w;
        m = memo_find(memo, memo_size, key, span);
        y = m->key ? m->row : 0;
        c = mi->definite ? c : m->key ? m->column : 0;
      }
      else {
        y = at_row;
        c = mi->definite ? c : at_column;
      }
      for (;;) {
        bool occupied;
        int64_t row, column;
        if (!mi->definite && c + w > g.width) {
          y++;
          c = 0;
        }
        if ((r = grow(&g, g.width, y + h)) != GLAY_OK ||
            (r = conflict(&g, y, h, c, w, &occupied, &row, &column)) != GLAY_OK) {
          goto done;
        }
        if (!occupied) {
          break;
        }
        if (mi->definite) {
          y = row + 1;
        }
        else {
          c = column + 1;
        }
      }
      areas[i].start[minor] = (int32_t)c;
      areas[i].end[minor] = (int32_t)(c + w);
      areas[i].start[major] = (int32_t)y;
      areas[i].end[major] = (int32_t)(y + h);
      if ((r = mark(&g, y, h, c, w)) != GLAY_OK) {
        goto done;
      }
      if (dense) {
        m->key = key;
        m->span = span;
        m->row = y;
        m->column = c;
      }
      else {
        at_row = y;
        at_column = c;
      }
    }
  }
  extent->tracks[minor] = (uint32_t)g.width;
  extent->tracks[major] = (uint32_t)g.height;
  extent->before[0] = (uint32_t)-low[0];
  extent->before[1] = (uint32_t)-low[1];
  for (int x = 0; x < 2; x++) {
    /* An item auto-placed past the tracks of a subgridded axis is clamped to them as any other. */
    const int32_t end = (int32_t)lines[x].explicit_tracks;
    if (!lines[x].fixed) {
      continue;
    }
    for (size_t i = 0; i < count; i++) {
      areas[i].start[x] = areas[i].start[x] < end ? areas[i].start[x] : end - 1;
      areas[i].end[x] = areas[i].end[x] < end ? areas[i].end[x] : end;
    }
    extent->tracks[x] = (uint32_t)end;
  }
done:
  a->free_fn(a->ctx, g.bits);
  a->free_fn(a->ctx, ranges);
  a->free_fn(a->ctx, cursor);
  a->free_fn(a->ctx, memo);
  return r;
}
