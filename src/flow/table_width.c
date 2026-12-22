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
 * The widths of a table's columns (table_width.h).
 *
 * A width is shared out in one place, distribute_auto(), for the table and for a cell that spans several columns alike.
 * Arithmetic is in raw layout units of 64 bits: 2^30 columns of the largest length do not overflow it.
 */

#include "table_width.h"
#include "share.h"
#include "../core/error_internal.h"

#include <string.h>

typedef GLAY_TableColumnMeasure Column;

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static GLAY_Unit unit(int64_t v) {
  return glay_unit_from_raw(v, NULL);
}

static GLAY_Unit larger(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_max_of(a, b);
}

GLAY_TablePercent glay__table_percent(double percentage) {
  if (!(percentage > 0)) {
    return 0;
  }
  return percentage < 1e6 ? (GLAY_TablePercent)(percentage * 4294967296.0 + 0.5) : (GLAY_TablePercent)1000000 << 32;
}

int64_t glay__table_percent_of(GLAY_TablePercent percent, int64_t of) {
  return (int64_t)glay__mul_div64((uint64_t)of, percent, GLAY_TABLE_PERCENT_ALL >> 8, GLAY_TABLE_PERCENT_ALL);
}

/* ---- sharing out a width ---- */

/* The four sizing-guesses of a column: min-content, min-content-percentage, min-content-specified, max-content. */
static int64_t guess(const Column * c, int which, int64_t assignable) {
  if (which && c->percent) {
    int64_t p = glay__table_percent_of(c->percent, assignable), min = raw(c->min);
    return p > min ? p : min;
  }
  return raw(!c->percent && which >= (c->constrained ? 2 : 3) ? c->max : c->min);
}

/* "Distributing excess width to columns": the weight of a column by each of the rules, tried in turn. */
static uint64_t excess_weight(const Column * c, int rule) {
  switch (rule) {
  case 0:
    return !c->constrained && c->originates && !c->percent ? (uint64_t)raw(c->max) : 0;
  case 1:
    return !c->constrained && c->originates && !c->percent;
  case 2:
    return c->constrained && !c->percent ? (uint64_t)raw(c->max) : 0;
  case 3:
    return c->percent;
  case 4:
    return c->originates;
  default:
    return 1;
  }
}

/* `contents`: for the max-content width of cells without a length of their own. What they have over goes to the columns with
   a percentage and not to those with a length, where there are no others (both browsers). */
static void distribute_auto(const Column * columns, size_t n, int64_t assignable, bool contents, GLAY_Unit * widths) {
  int64_t sum[4] = {0, 0, 0, 0};
  for (size_t i = 0; i < n; i++) {
    for (int g = 0; g < 4; g++) {
      sum[g] += guess(&columns[i], g, assignable);
    }
  }
  int below = 0;
  while (below < 3 && sum[below + 1] <= assignable) {
    below++;
  }
  GLAY_Shares s = {0, 0, 0, 0};
  int rule = 0;
  if (assignable > sum[below]) {
    s.amount = (uint64_t)(assignable - sum[below]);
    if (below < 3) {
      s.total = (uint64_t)(sum[below + 1] - sum[below]);
    }
  }
  for (; s.amount && !s.total; rule += !s.total) {
    for (size_t i = 0; i < n; i++) {
      s.total = glay__sum64(s.total, excess_weight(&columns[i], contents && (rule == 2 || rule == 3) ? 5 - rule : rule));
    }
  }
  for (size_t i = 0; i < n; i++) {
    int64_t base = guess(&columns[i], below, assignable);
    uint64_t weight = below < 3 ? (uint64_t)(guess(&columns[i], below + 1, assignable) - base) : excess_weight(&columns[i], contents && (rule == 2 || rule == 3) ? 5 - rule : rule);
    widths[i] = unit(base + (int64_t)glay__next_share(&s, weight));
  }
}

/* "In this case, the simpler rules that follow apply instead". */
static void distribute_fixed(const Column * columns, size_t n, int64_t assignable, GLAY_Unit * widths) {
  int64_t lengths = 0, parts = 0, offsets = 0;
  uint64_t percents = 0, autos = 0;
  for (size_t i = 0; i < n; i++) {
    lengths += raw(columns[i].max);
    offsets += raw(columns[i].offsets);
    parts += glay__table_percent_of(columns[i].percent, assignable);
    percents = glay__sum64(percents, columns[i].percent);
    autos += !columns[i].percent && !columns[i].constrained;
  }
  int64_t rest = assignable > lengths ? assignable - lengths : 0;
  GLAY_Shares aside = {(uint64_t)(offsets < rest ? offsets : rest), (uint64_t)offsets, 0, 0};
  rest -= (int64_t)aside.amount;
  /* "they are instead to be resolved relative to their percentage value such that the sum of columns width meets the
     assignable table width exactly" */
  bool scaled = parts >= rest;
  GLAY_Shares s = {(uint64_t)(scaled ? rest : rest - parts), 0, 0, 0};
  s.total = scaled ? percents : autos ? autos : lengths ? (uint64_t)lengths : percents ? percents : n;
  for (size_t i = 0; i < n; i++) {
    const Column * c = &columns[i];
    int64_t base = raw(c->max) + (int64_t)glay__next_share(&aside, (uint64_t)raw(c->offsets)) + (scaled ? 0 : glay__table_percent_of(c->percent, assignable));
    uint64_t weight = scaled ? c->percent : autos ? !c->percent && !c->constrained :
        lengths ? (uint64_t)raw(c->max) : percents ? c->percent : 1;
    widths[i] = unit(base + (int64_t)glay__next_share(&s, weight));
  }
}

void glay__table_distribute(const GLAY_TableColumnMeasure * columns, size_t count, GLAY_Unit assignable, bool fixed,
    GLAY_Unit * widths) {
  int64_t width = raw(larger(assignable, glay_unit_zero()));
  if (fixed) {
    distribute_fixed(columns, count, width, widths);
  }
  else if (count) {
    distribute_auto(columns, count, width, false, widths);
  }
}

/* ---- measures ---- */

/* `width` held to its bounds, where `min-width` wins. */
static GLAY_Unit bounded(const GLAY_TableSize * s, GLAY_Unit width) {
  return larger(s->min_width, glay_unit_min_of(s->max_width, width));
}

/* "outer min-content" and "outer max-content" of a cell; `constrained` where its columns all are. One with a length of
   its own counts as in a constrained column however many it spans. */
static GLAY_Unit outer_min(const GLAY_TableCellWidth * c) {
  return glay_unit_add(bounded(&c->size, c->min_content), c->offsets, NULL);
}

static GLAY_Unit outer_max(const GLAY_TableCellWidth * c, bool constrained) {
  GLAY_Unit width = c->min_content;
  if (c->size.kind == GLAY_TABLE_SIZE_LENGTH) {
    width = larger(width, c->size.width);
  }
  else if (!constrained) {
    width = c->only_min ? width : larger(width, c->max_content);
  }
  return glay_unit_add(bounded(&c->size, width), c->offsets, NULL);
}

/* What a column box, or a group for want of a width of its columns, asks of a column. */
static void measure_box(const GLAY_TableSize * s, Column * c) {
  GLAY_Unit width = s->kind == GLAY_TABLE_SIZE_LENGTH ? s->width : glay_unit_zero();
  c->min = larger(c->min, s->min_width);
  c->max = larger(c->max, larger(c->min, bounded(s, width)));
  c->constrained = c->constrained || s->kind == GLAY_TABLE_SIZE_LENGTH;
  if (s->kind == GLAY_TABLE_SIZE_PERCENT && s->percent > c->percent) {
    c->percent = s->percent;
  }
}

/* Cells that span the same columns, and the most any of them asks for. */
typedef struct Span {
  uint32_t first, count;
  uint32_t asked; /* their number before columns were merged, which is the order the spans are taken in */
  int64_t min;    /* without the spacing they span, as is `max` */
  int64_t max[2]; /* of the cells whose width is a length, and of the others */
  GLAY_TablePercent percent;
} Span;

typedef struct Measure {
  const GLAY_TableWidthInput * in;
  Column * out;
  Column * next;      /* what the spans of one length give, which they do not see of one another */
  Column * grown;     /* of a span's columns, with their part of its min-content width */
  GLAY_Unit * widths; /* of a span's columns */
  Span * spans;
  size_t span_count, steps;
} Measure;

/* The spans, by the columns their cells ask for and then by their first column. False when memory runs out. */
static bool collect_spans(const GLAY_Allocator * a, Measure * m) {
  const GLAY_TableGrid * g = m->in->grid;
  size_t n = 0;
  uint32_t longest = g->columns;
  for (size_t i = 0; i < g->cells; i++) {
    n += g->areas[i].span > 1;
    longest = g->areas[i].span > longest ? g->areas[i].span : longest;
  }
  if (!n) {
    return true;
  }
  /* A radix sort of two digits: the column, then the length. */
  uint32_t * order = (uint32_t *)a->calloc_fn(a->ctx, n, 2 * sizeof *order);
  size_t * start = (size_t *)a->calloc_fn(a->ctx, (size_t)longest + 2, sizeof *start);
  m->spans = (Span *)a->calloc_fn(a->ctx, n, sizeof *m->spans);
  bool ok = order && start && m->spans;
  if (ok) {
    size_t k = 0;
    for (size_t i = 0; i < g->cells; i++) {
      if (g->areas[i].span > 1) {
        order[k++] = (uint32_t)i;
      }
    }
    for (int digit = 0; digit < 2; digit++) {
      const uint32_t * from = order + (digit ? n : 0);
      uint32_t * to = order + (digit ? 0 : n);
      memset(start, 0, ((size_t)longest + 2) * sizeof *start);
      for (size_t i = 0; i < n; i++) {
        const GLAY_TableArea * at = &g->areas[from[i]];
        start[(digit ? at->span : at->column) + 1]++;
      }
      for (size_t c = 1; c <= longest; c++) {
        start[c] += start[c - 1];
      }
      for (size_t i = 0; i < n; i++) {
        const GLAY_TableArea * at = &g->areas[from[i]];
        to[start[digit ? at->span : at->column]++] = from[i];
      }
    }
    bool constrained = false;
    for (size_t i = 0; i < n; i++) {
      const GLAY_TableArea * at = &g->areas[order[i]];
      Span * s = m->span_count ? &m->spans[m->span_count - 1] : NULL;
      if (!s || s->first != at->column || s->count != at->columns || s->asked != at->span) {
        s = &m->spans[m->span_count++];
        s->first = at->column;
        s->count = at->columns;
        s->asked = at->span;
        constrained = true;
        for (uint32_t c = 0; c < at->columns && constrained; c++, m->steps++) {
          constrained = m->out[at->column + c].constrained;
        }
      }
      const GLAY_TableCellWidth * cell = &m->in->cells[order[i]];
      int64_t spacing = raw(m->in->spacing) * (at->columns - 1);
      int64_t min = raw(outer_min(cell)) - spacing, max = raw(outer_max(cell, constrained)) - spacing;
      s->min = min > s->min ? min : s->min;
      int64_t * const most = &s->max[cell->size.kind != GLAY_TABLE_SIZE_LENGTH];
      *most = max > *most ? max : *most;
      if (cell->size.kind == GLAY_TABLE_SIZE_PERCENT && cell->size.percent > s->percent) {
        s->percent = cell->size.percent;
      }
    }
  }
  if (order) {
    a->free_fn(a->ctx, order);
  }
  if (start) {
    a->free_fn(a->ctx, start);
  }
  return ok;
}

/* The contributions of one span, from the measures "based on cells of span up to N-1", into `next`. */
static void contribute(Measure * m, const Span * s) {
  const Column * c = m->out + s->first;
  Column * next = m->next + s->first;
  int64_t min = 0;
  uint64_t percent = 0, wide = 0, without = 0;
  for (uint32_t i = 0; i < s->count; i++) {
    min += raw(c[i].min);
    percent = glay__sum64(percent, c[i].percent);
    if (!c[i].percent) {
      wide += (uint64_t)raw(c[i].max);
      without++;
    }
  }
  memcpy(m->grown, c, s->count * sizeof *c);
  m->steps += s->count;
  if (s->min > min) {
    distribute_auto(c, s->count, s->min, false, m->widths);
    m->steps += s->count;
    for (uint32_t i = 0; i < s->count; i++) {
      next[i].min = larger(next[i].min, m->widths[i]);
      m->grown[i].min = larger(c[i].min, m->widths[i]);
      m->grown[i].max = larger(c[i].max, m->widths[i]);
    }
  }
  /* Even when the columns are wide enough together: one with a percentage may get more than it has. */
  for (int contents = 0; contents < 2; contents++) {
    distribute_auto(contents ? m->grown : c, s->count, s->max[contents], contents, m->widths);
    m->steps += s->count;
    for (uint32_t i = 0; i < s->count; i++) {
      next[i].max = larger(next[i].max, m->widths[i]);
    }
  }
  if (s->percent > percent && without) {
    GLAY_Shares shares = {s->percent - percent, wide ? wide : without, 0, 0};
    for (uint32_t i = 0; i < s->count; i++) {
      if (!c[i].percent) {
        uint64_t p = glay__next_share(&shares, wide ? (uint64_t)raw(c[i].max) : 1);
        next[i].percent = p > next[i].percent ? p : next[i].percent;
      }
    }
  }
}

/* What the columns take over from `next`. Doing it twice does nothing. */
static void take_over(Measure * m, const Span * s) {
  for (uint32_t i = s->first; i < s->first + s->count; i++) {
    Column * c = &m->out[i];
    c->min = larger(c->min, m->next[i].min);
    c->max = larger(larger(c->max, m->next[i].max), c->min);
    c->percent = c->percent ? c->percent : m->next[i].percent;
  }
  m->steps += s->count;
}

/* A table without columns may have no array. */
static void clear(Column * columns, uint32_t count) {
  if (count) {
    memset(columns, 0, count * sizeof *columns);
  }
}

/* From the column boxes and the cells of one column. */
static void measure_narrow(const GLAY_TableWidthInput * in, Column * out) {
  const GLAY_TableGrid * g = in->grid;
  clear(out, g->columns);
  for (uint32_t c = 0; c < g->columns; c++) {
    if (g->column_box[c] != GLAY_TABLE_NONE) {
      const GLAY_TableColumnWidth * box = &in->boxes[g->column_box[c]];
      measure_box(&box->own, &out[c]);
      if (box->own.kind == GLAY_TABLE_SIZE_AUTO) {
        measure_box(&box->group, &out[c]);
      }
    }
  }
  for (size_t i = 0; i < g->cells; i++) {
    Column * c = &out[g->areas[i].column];
    c->originates = true;
    if (g->areas[i].span == 1) {
      const GLAY_TableSize * s = &in->cells[i].size;
      c->constrained = c->constrained || s->kind == GLAY_TABLE_SIZE_LENGTH;
      c->min = larger(c->min, outer_min(&in->cells[i]));
      if (s->kind == GLAY_TABLE_SIZE_PERCENT && s->percent > c->percent) {
        c->percent = s->percent;
      }
    }
  }
  for (size_t i = 0; i < g->cells; i++) {
    if (g->areas[i].span == 1) {
      Column * c = &out[g->areas[i].column];
      c->max = larger(c->max, outer_max(&in->cells[i], c->constrained));
    }
  }
}

GLAY_Result glay__table_measure(const GLAY_Allocator * allocator, const GLAY_TableWidthInput * in,
    GLAY_TableColumnMeasure * out, size_t * steps, GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  const uint32_t n = in->grid->columns;
  Measure m;
  memset(&m, 0, sizeof m);
  m.in = in;
  m.out = out;
  measure_narrow(in, out);
  for (uint32_t c = 0; c < n; c++) {
    out[c].max = larger(out[c].max, out[c].min);
  }
  bool ok = collect_spans(a, &m);
  if (ok && m.span_count) {
    m.next = (Column *)a->calloc_fn(a->ctx, n, sizeof *m.next);
    m.grown = (Column *)a->calloc_fn(a->ctx, n, sizeof *m.grown);
    m.widths = (GLAY_Unit *)a->calloc_fn(a->ctx, n, sizeof *m.widths);
    ok = m.next && m.grown && m.widths;
  }
  if (ok && m.span_count) {
    for (size_t i = 0, end; i < m.span_count; i = end) {
      for (end = i; end < m.span_count && m.spans[end].asked == m.spans[i].asked; end++) {
        contribute(&m, &m.spans[end]);
      }
      for (size_t k = i; k < end; k++) {
        take_over(&m, &m.spans[k]);
      }
    }
  }
  void * const taken[] = {m.spans, m.next, m.grown, m.widths};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
  if (steps) {
    *steps += m.steps + in->grid->cells + n;
  }
  if (!ok) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory for the widths of a table's columns", NULL);
    return GLAY_ERR_OOM;
  }
  /* "100% minus the sum of the intrinsic percentage width of all prior columns" */
  GLAY_TablePercent left = GLAY_TABLE_PERCENT_ALL;
  for (uint32_t c = 0; c < n; c++) {
    out[c].percent = out[c].percent < left ? out[c].percent : left;
    left -= out[c].percent;
  }
  return GLAY_OK;
}

void glay__table_measure_fixed(const GLAY_TableWidthInput * in, GLAY_TableColumnMeasure * out) {
  const GLAY_TableGrid * g = in->grid;
  clear(out, g->columns);
  for (uint32_t c = 0; c < g->columns; c++) {
    if (g->column_box[c] != GLAY_TABLE_NONE) {
      const GLAY_TableSize * s = &in->boxes[g->column_box[c]].own;
      if (s->kind != GLAY_TABLE_SIZE_AUTO) {
        GLAY_TableSize whole = *s; /* neither browser holds it to its `max-width` */
        whole.max_width = glay_unit_max();
        measure_box(&whole, &out[c]);
        /* A percentage of 0 is a width specified all the same, and one of nothing. */
        out[c].constrained = !out[c].percent;
        out[c].min = out[c].max = out[c].percent ? glay_unit_zero() : out[c].max;
      }
    }
  }
  for (size_t i = 0; i < g->cells; i++) {
    out[g->areas[i].column].originates = true;
  }
  for (size_t i = 0; g->rows && i < g->first_cell[1]; i++) {
    const GLAY_TableArea * at = &g->areas[i];
    const GLAY_TableSize * s = &in->cells[i].size;
    if (s->kind == GLAY_TABLE_SIZE_AUTO) {
      continue;
    }
    bool beside = s->kind == GLAY_TABLE_SIZE_PERCENT && at->columns == 1 && !in->cells[i].border_box;
    bool percent = s->kind == GLAY_TABLE_SIZE_PERCENT && s->percent;
    int64_t width = 0;
    if (s->kind == GLAY_TABLE_SIZE_LENGTH) {
      width = raw(glay_unit_add(bounded(s, s->width), in->cells[i].offsets, NULL)) - raw(in->spacing) * (at->columns - 1);
    }
    GLAY_Shares shares = {percent ? s->percent : width > 0 ? (uint64_t)width : 0, at->columns, 0, 0};
    for (uint32_t c = at->column; c < at->column + at->columns; c++) {
      uint64_t share = glay__next_share(&shares, 1);
      if (!out[c].constrained && !out[c].percent) {
        out[c].percent = percent ? share : 0;
        out[c].constrained = !percent;
        out[c].offsets = beside ? larger(in->cells[i].offsets, glay_unit_zero()) : glay_unit_zero();
        out[c].min = out[c].max = percent ? glay_unit_zero() : unit((int64_t)share);
      }
    }
  }
}

/* The least width of which `size` is the percentage: glay__table_percent_of() turned round. */
static uint64_t whole(int64_t size, GLAY_TablePercent percent) {
  return glay__mul_div64((uint64_t)size, GLAY_TABLE_PERCENT_ALL, percent - 1 - (percent >> 6), percent);
}

static bool sized(const GLAY_TableSize * s) {
  return raw(s->min_width) > 0 || (s->kind == GLAY_TABLE_SIZE_LENGTH && raw(s->width) > 0) ||
      (s->kind == GLAY_TABLE_SIZE_PERCENT && s->percent);
}

bool glay__table_column_sized(const GLAY_TableColumnWidth * box) {
  return sized(&box->own) || (box->own.kind == GLAY_TABLE_SIZE_AUTO && sized(&box->group));
}

GLAY_TableSum glay__table_sum(const GLAY_TableColumnMeasure * columns, size_t count, bool percentages) {
  int64_t min = 0, max = 0, rest = 0;
  uint64_t least = 0;
  GLAY_TablePercent left = GLAY_TABLE_PERCENT_ALL;
  for (size_t i = 0; i < count; i++) {
    const Column * c = &columns[i];
    min += raw(c->min);
    max += raw(c->max);
    if (!percentages) {
      continue;
    }
    if (c->percent) {
      uint64_t of = whole(raw(c->max), c->percent);
      least = of > least ? of : least;
      left = left > c->percent ? left - c->percent : 0;
    }
    else {
      rest += raw(c->max);
    }
  }
  if (rest) {
    uint64_t of = left ? whole(rest, left) : UINT64_MAX;
    least = of > least ? of : least;
  }
  GLAY_TableSum sum = {unit(min), least > INT64_MAX ? glay_unit_max() : larger(unit((int64_t)least), unit(max))};
  return sum;
}

GLAY_Unit glay__table_used_width(const GLAY_TableUsedWidth * in) {
  GLAY_Unit width = in->has_width ? in->width : glay_unit_min_of(in->grid_max, in->available);
  width = glay_unit_min_of(width, in->max_width);
  return larger(larger(width, in->min_width), larger(in->caption_min, in->grid_min));
}

/* ---- places ---- */

GLAY_Unit glay__table_place(const GLAY_Unit * sizes, size_t count, GLAY_Unit start, GLAY_Unit spacing,
    GLAY_TableTrack * tracks) {
  GLAY_Unit at = count ? glay_unit_add(start, spacing, NULL) : start;
  for (size_t i = 0; i < count; i++) {
    GLAY_TableTrack * t = &tracks[i];
    t->start = at;
    t->size = t->collapsed ? glay_unit_zero() : sizes[i];
    if (!t->collapsed) {
      at = glay_unit_add(glay_unit_add(at, t->size, NULL), spacing, NULL);
    }
  }
  return at;
}

void glay__table_extent(const GLAY_TableTrack * tracks, size_t first, size_t count, GLAY_Unit spacing, GLAY_Unit * start,
    GLAY_Unit * size) {
  const GLAY_TableTrack * last = &tracks[first + count - 1];
  /* A collapsed track starts where the next visible one would, a spacing after the last. */
  GLAY_Unit end = last->collapsed ? glay_unit_sub(last->start, spacing, NULL) : glay_unit_add(last->start, last->size, NULL);
  *start = tracks[first].start;
  *size = larger(glay_unit_sub(end, *start, NULL), glay_unit_zero());
}
