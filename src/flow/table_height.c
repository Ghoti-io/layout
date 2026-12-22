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
 * The heights and baselines of a table's rows (table_height.h).
 *
 * Arithmetic is in raw layout units of 64 bits: 2^30 rows of the largest height do not overflow it.
 */

#include "table_height.h"
#include "share.h"
#include "../core/error_internal.h"

#include <string.h>

typedef GLAY_TableRowHeight Row;

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static GLAY_Unit larger(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_max_of(a, b);
}

static bool aligned(const GLAY_TableCellHeight * c) {
  return c->align == GLAY_TABLE_ALIGN_BASELINE && !c->empty;
}

/* ---- sharing out a height ---- */

/* Whom an amount goes to, and by what. Each list below is tried in turn until a rule finds a row. */
typedef enum Rule {
  LOOSE_BY_HEIGHT, /* no length, or a percentage beside it */
  AUTO_BY_HEIGHT,  /* no height at all */
  AUTO_EQUALLY,
  FREE_BY_HEIGHT, /* no height other than 0, nor its group */
  FREE_EQUALLY,
  EMPTY_EQUALLY,
  SPANNED_ONLY,
  ALL_BY_HEIGHT,
  ALL_EQUALLY,
  DONE
} Rule;

static const Rule k_spanned_rules[] = {SPANNED_ONLY, DONE};
static const Rule k_span_rules[] = {LOOSE_BY_HEIGHT, ALL_BY_HEIGHT, DONE};
static const Rule k_group_rules[] = {AUTO_BY_HEIGHT, AUTO_EQUALLY, EMPTY_EQUALLY, ALL_BY_HEIGHT, DONE};
static const Rule k_table_rules[] = {FREE_BY_HEIGHT, FREE_EQUALLY, ALL_EQUALLY, DONE};

static uint64_t weight(const Row * r, Rule rule) {
  uint64_t height = (uint64_t)raw(r->height);
  switch (rule) {
  case LOOSE_BY_HEIGHT:
    return r->has_percent || !r->has_length ? height : 0;
  case AUTO_BY_HEIGHT:
    return r->has_percent || r->has_length ? 0 : height;
  case AUTO_EQUALLY:
    return !r->has_percent && !r->has_length;
  case FREE_BY_HEIGHT:
    return r->sized || r->percent ? 0 : height;
  case FREE_EQUALLY:
    return !r->sized && !r->percent;
  case SPANNED_ONLY:
    return r->spanned_only;
  case EMPTY_EQUALLY:
    return !height;
  case ALL_BY_HEIGHT:
    return height;
  default:
    return 1;
  }
}

static void grow(Row * r, uint64_t by) {
  r->height = glay_unit_from_raw(raw(r->height) + (int64_t)by, NULL);
}

/* False when no rule finds a row. */
static bool share_out(Row * rows, size_t n, int64_t extra, const Rule * rules) {
  GLAY_Shares s = {(uint64_t)extra, 0, 0, 0};
  for (; *rules != DONE && !s.total; rules += !s.total) {
    for (size_t i = 0; i < n; i++) {
      s.total += weight(&rows[i], *rules);
    }
  }
  for (size_t i = 0; s.total && i < n; i++) {
    grow(&rows[i], glay__next_share(&s, weight(&rows[i], *rules)));
  }
  return s.total != 0;
}

/* What a percentage of `basis` lacks at a height of `has`. All together are at most 100%, of which `left` are left. */
static uint64_t lacks(GLAY_TablePercent percent, GLAY_TablePercent * left, int64_t basis, int64_t has) {
  GLAY_TablePercent p = percent < *left ? percent : *left;
  *left -= p;
  int64_t asks = glay__table_percent_of(p, basis);
  return asks > has ? (uint64_t)(asks - has) : 0;
}

static int64_t height_of(const Row * rows, size_t n, int64_t spacing) {
  int64_t sum = n ? spacing * (int64_t)(n - 1) : 0;
  for (size_t i = 0; i < n; i++) {
    sum += raw(rows[i].height);
  }
  return sum;
}

/* `extra` to the rows of a group with a height of its own, which is `basis`. */
static void share_in_group(Row * rows, size_t n, int64_t extra, int64_t basis) {
  if (extra <= 0 || !n) {
    return;
  }
  GLAY_TablePercent left = GLAY_TABLE_PERCENT_ALL;
  uint64_t lacking = 0;
  for (size_t i = 0; i < n; i++) {
    lacking += lacks(rows[i].percent, &left, basis, raw(rows[i].height));
  }
  GLAY_Shares s = {lacking < (uint64_t)extra ? lacking : (uint64_t)extra, lacking, 0, 0};
  left = GLAY_TABLE_PERCENT_ALL;
  for (size_t i = 0; lacking && i < n; i++) {
    grow(&rows[i], glay__next_share(&s, lacks(rows[i].percent, &left, basis, raw(rows[i].height))));
  }
  if ((uint64_t)extra > lacking) {
    share_out(rows, n, extra - (int64_t)lacking, k_group_rules);
  }
}

static bool asks(const GLAY_TableHeight * h) {
  return h->kind == GLAY_TABLE_SIZE_LENGTH ? raw(h->length) > 0 : h->kind == GLAY_TABLE_SIZE_PERCENT && h->percent;
}

/* What the percentages of the table's groups, and of the rows in groups without a height, lack. With `s`, give it to
   them. */
static uint64_t share_to_percentages(const GLAY_TableHeightInput * in, int64_t basis, Row * rows, GLAY_Shares * s) {
  uint64_t lacking = 0;
  GLAY_TablePercent groups = GLAY_TABLE_PERCENT_ALL;
  for (size_t g = 0; g < in->group_count; rows += in->groups[g++].rows) {
    const GLAY_TableRowGroup * group = &in->groups[g];
    if (!group->rows) {
      continue;
    }
    if (asks(&group->specified)) {
      if (group->specified.kind == GLAY_TABLE_SIZE_PERCENT) {
        int64_t has = height_of(rows, group->rows, raw(in->spacing));
        uint64_t more = lacks(group->specified.percent, &groups, basis, has);
        lacking += more;
        if (s) {
          int64_t extra = (int64_t)glay__next_share(s, more);
          share_in_group(rows, group->rows, extra, has + extra);
        }
      }
      continue;
    }
    GLAY_TablePercent left = GLAY_TABLE_PERCENT_ALL;
    for (uint32_t i = 0; i < group->rows; i++) {
      uint64_t more = lacks(rows[i].percent, &left, basis, raw(rows[i].height));
      lacking += more;
      if (s) {
        grow(&rows[i], glay__next_share(s, more));
      }
    }
  }
  return lacking;
}

void glay__table_share_height(const GLAY_TableHeightInput * in, GLAY_Unit height, GLAY_TableRowHeight * rows) {
  const size_t n = in->grid->rows;
  const int64_t spacing = raw(in->spacing);
  /* Without the spacing around and between the groups, which one without rows has too. */
  const int64_t basis = raw(height) - spacing * (int64_t)(in->group_count + 1);
  int64_t extra = basis;
  const Row * group = rows;
  for (size_t g = 0; g < in->group_count; group += in->groups[g++].rows) {
    extra -= height_of(group, in->groups[g].rows, spacing);
  }
  if (extra <= 0 || !n) {
    return;
  }
  uint64_t lacking = share_to_percentages(in, basis, rows, NULL);
  if (lacking) {
    GLAY_Shares s = {lacking < (uint64_t)extra ? lacking : (uint64_t)extra, lacking, 0, 0};
    share_to_percentages(in, basis, rows, &s);
  }
  if ((uint64_t)extra > lacking) {
    share_out(rows, n, extra - (int64_t)lacking, k_table_rules);
  }
}

/* ---- what the rows ask for ---- */

static void take_height(const GLAY_TableHeight * h, Row * row) {
  if (h->kind == GLAY_TABLE_SIZE_LENGTH) {
    row->has_length = true;
    row->sized = row->sized || raw(h->length) > 0;
    row->height = larger(row->height, h->length);
  }
  else if (h->kind == GLAY_TABLE_SIZE_PERCENT) {
    row->has_percent = true;
    row->percent = h->percent > row->percent ? h->percent : row->percent;
  }
}

/* From the cells that span it alone. */
static void measure_row(const GLAY_TableHeightInput * in, uint32_t y, Row * row) {
  const GLAY_TableGrid * grid = in->grid;
  const GLAY_TableCellHeight * cells = in->cells;
  memset(row, 0, sizeof *row);
  /* "First the cells that are aligned on their baseline are positioned." */
  for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
    if (aligned(&cells[i])) {
      row->baseline = row->has_baseline ? larger(row->baseline, cells[i].baseline) : cells[i].baseline;
      row->has_baseline = true;
    }
  }
  if (in->rows) {
    take_height(&in->rows[y], row);
  }
  row->spanned_only = grid->first_cell[y] < grid->first_cell[y + 1] && raw(row->height) == 0;
  for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
    if (grid->areas[i].rows > 1 && aligned(&cells[i])) {
      row->height = larger(row->height, row->baseline); /* (a row holds its baseline, as a line box does) */
    }
    else if (grid->areas[i].rows == 1) {
      row->spanned_only = false;
      /* Its top is where the baselines meet; every other cell fits a row that is as tall as it is. */
      GLAY_Unit top = glay__table_cell_shift(&cells[i], row, glay_unit_zero());
      row->height = larger(row->height, glay_unit_add(top, cells[i].height, NULL));
      take_height(&cells[i].specified, row);
    }
  }
}

/* The cells of several rows, by the row they end before and then from the last row they may begin in to the first, so that
   each comes after those inside it. `order` has room for two lists. */
static void sort_spans(const GLAY_TableGrid * g, uint32_t * order, size_t n, size_t * start) {
  for (size_t i = 0, k = 0; i < g->cells; i++) {
    if (g->areas[i].rows > 1) {
      order[k++] = (uint32_t)i;
    }
  }
  for (int digit = 0; digit < 2; digit++) {
    const uint32_t * from = order + (digit ? n : 0);
    uint32_t * to = order + (digit ? 0 : n);
    memset(start, 0, ((size_t)g->rows + 2) * sizeof *start);
    for (int pass = 0; pass < 2; pass++) {
      for (size_t i = 0; i < n; i++) {
        const GLAY_TableArea * at = &g->areas[from[i]];
        uint32_t key = digit ? at->row + at->rows : g->rows - 1 - at->row;
        if (pass) {
          to[start[key]++] = from[i];
        }
        else {
          start[key + 1]++;
        }
      }
      for (size_t y = 1; !pass && y <= g->rows; y++) {
        start[y] += start[y - 1];
      }
    }
  }
}

static GLAY_Result measure_spans(const GLAY_Allocator * a, const GLAY_TableHeightInput * in, Row * rows, size_t * steps,
    GLAY_Error * error) {
  const GLAY_TableGrid * g = in->grid;
  size_t n = 0;
  for (size_t i = 0; i < g->cells; i++) {
    n += g->areas[i].rows > 1;
  }
  if (!n) {
    return GLAY_OK;
  }
  uint32_t * order = (uint32_t *)a->calloc_fn(a->ctx, n, 2 * sizeof *order);
  size_t * start = (size_t *)a->calloc_fn(a->ctx, (size_t)g->rows + 2, sizeof *start);
  GLAY_Result r = GLAY_OK;
  if (!order || !start) {
    r = GLAY_ERR_OOM;
    glay__error_set(error, r, "Out of memory for the heights of a table's rows", NULL);
  }
  else {
    uint64_t spanned = 0;
    sort_spans(g, order, n, start);
    for (size_t i = 0; i < n;) {
      const GLAY_TableArea * at = &g->areas[order[i]];
      int64_t needs = 0;
      if (in->max_steps && (spanned += at->rows) > in->max_steps) {
        r = GLAY_ERR_LIMIT;
        glay__error_set(error, r, "The cells of a table span too many rows together", "max_table_steps");
        break;
      }
      for (; i < n && g->areas[order[i]].row == at->row && g->areas[order[i]].rows == at->rows; i++) {
        const GLAY_TableCellHeight * c = &in->cells[order[i]];
        GLAY_Unit h = c->specified.kind == GLAY_TABLE_SIZE_LENGTH ? larger(c->height, c->specified.length) : c->height;
        needs = raw(h) > needs ? raw(h) : needs;
      }
      int64_t extra = needs - height_of(rows + at->row, at->rows, raw(in->spacing));
      if (extra > 0 && !share_out(rows + at->row + 1, at->rows - 1, extra, k_spanned_rules) &&
          !share_out(rows + at->row, at->rows, extra, k_span_rules)) {
        grow(&rows[at->row + at->rows - 1], (uint64_t)extra);
      }
      *steps += at->rows;
    }
  }
  if (order) {
    a->free_fn(a->ctx, order);
  }
  if (start) {
    a->free_fn(a->ctx, start);
  }
  return r;
}

GLAY_Result glay__table_row_heights(const GLAY_Allocator * allocator, const GLAY_TableHeightInput * in,
    GLAY_TableRowHeight * rows, size_t * steps, GLAY_Error * error) {
  for (uint32_t y = 0; y < in->grid->rows; y++) {
    measure_row(in, y, &rows[y]);
  }
  size_t work = in->grid->rows + in->grid->cells;
  GLAY_Result r = measure_spans(allocator ? allocator : glay_allocator_default(), in, rows, &work, error);
  if (steps) {
    *steps += work;
  }
  if (r != GLAY_OK) {
    return r;
  }
  for (size_t g = 0; g < in->group_count; rows += in->groups[g++].rows) {
    const GLAY_TableRowGroup * group = &in->groups[g];
    if (!asks(&group->specified)) {
      continue;
    }
    for (uint32_t i = 0; i < group->rows; i++) {
      rows[i].sized = true;
    }
    if (group->specified.kind == GLAY_TABLE_SIZE_LENGTH) {
      int64_t height = raw(group->specified.length);
      share_in_group(rows, group->rows, height - height_of(rows, group->rows, raw(in->spacing)), height);
    }
  }
  return GLAY_OK;
}

/* ---- where the content lies ---- */

void glay__table_level_rows(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells, GLAY_TableRowHeight * rows) {
  for (uint32_t y = 0; y < grid->rows; y++) {
    bool any = false;
    for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
      if (aligned(&cells[i])) {
        rows[y].baseline = any ? larger(rows[y].baseline, cells[i].baseline) : cells[i].baseline;
        any = true;
      }
    }
  }
}

GLAY_Unit glay__table_cell_shift(const GLAY_TableCellHeight * cell, const GLAY_TableRowHeight * row, GLAY_Unit extent) {
  if (aligned(cell)) {
    return glay_unit_sub(row->baseline, cell->baseline, NULL);
  }
  GLAY_Unit rest = larger(glay_unit_sub(extent, cell->height, NULL), glay_unit_zero());
  if (cell->align == GLAY_TABLE_ALIGN_MIDDLE) {
    return glay_unit_from_raw(raw(rest) / 2, NULL);
  }
  return cell->align == GLAY_TABLE_ALIGN_BOTTOM ? rest : glay_unit_zero();
}

GLAY_TableRowEdges glay__table_row_baseline(const GLAY_TableGrid * grid, const GLAY_TableCellHeight * cells,
    const GLAY_TableRowHeight * rows, const GLAY_Unit * extents, uint32_t y) {
  GLAY_TableRowEdges edges = {rows[y].baseline, rows[y].baseline};
  if (rows[y].has_baseline) {
    return edges;
  }
  edges.high = edges.low = glay_unit_zero();
  for (uint32_t i = grid->first_cell[y]; i < grid->first_cell[y + 1]; i++) {
    edges.high = i > grid->first_cell[y] ? glay_unit_min_of(edges.high, cells[i].content_start) : cells[i].content_start;
    edges.low = larger(edges.low, glay_unit_sub(extents[i], glay_unit_sub(cells[i].height, cells[i].content_end, NULL), NULL));
  }
  return edges;
}
