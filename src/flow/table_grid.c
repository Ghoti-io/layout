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
 * Forming a table (table_grid.h).
 *
 * The only question that is not a sum is HTML's step "Cells": the first column at or after a position that no cell from
 * an earlier row covers in this row, which table_slots.h answers.
 */

#include "table_grid.h"
#include "table_slots.h"
#include "../core/error_internal.h"

#include <string.h>

/* The most columns the arithmetic here is good for, whatever limit is asked for. */
#define COLUMNS_MAX ((uint64_t)1 << 30)

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* `n` items of `size` bytes, zeroed; at least one, so that NULL is always a failure. */
static void * take(const GLAY_Allocator * a, size_t n, size_t size) {
  return a->calloc_fn(a->ctx, n ? n : 1, size);
}

static void drop(const GLAY_Allocator * a, void * p) {
  if (p) {
    a->free_fn(a->ctx, p);
  }
}

static uint32_t larger(uint32_t a, uint32_t b) {
  return a > b ? a : b;
}

/* The column boxes' columns, their number and the box of each of them in `*boxes`. */
static GLAY_Result define_columns(const GLAY_Allocator * a, const GLAY_TableGridInput * in, uint64_t limit, uint64_t * width,
    uint32_t ** boxes, GLAY_Error * error) {
  uint64_t n = 0;
  for (size_t i = 0; i < in->column_count; i++) {
    uint32_t span = larger(in->columns[i].span, 1);
    if (span > in->max_span) {
      return fail(error, GLAY_ERR_LIMIT, "A table column spans more columns than max_table_span", "span");
    }
    if ((n += span) > limit) {
      return fail(error, GLAY_ERR_LIMIT, "A table has more columns than max_table_cells", "span");
    }
  }
  if (!(*boxes = (uint32_t *)take(a, (size_t)n, sizeof **boxes))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for a table's columns", NULL);
  }
  *width = 0;
  for (size_t i = 0; i < in->column_count; i++) {
    for (uint32_t k = larger(in->columns[i].span, 1); k; k--) {
      (*boxes)[(*width)++] = (uint32_t)i;
    }
  }
  return GLAY_OK;
}

/* HTML's "algorithm for processing rows", for all of them. `*width` grows with the cells. */
static GLAY_Result place_cells(const GLAY_TableGridInput * in, GLAY_TableGrid * g, GLAY_TableSlots * taken,
    uint64_t limit, uint64_t * width, GLAY_Error * error) {
  size_t cell = 0, group_end = 0;
  for (size_t y = 0; y < in->row_count; y++) {
    if (y == group_end) {
      while (group_end < in->row_count && in->rows[group_end].group == in->rows[y].group) {
        group_end++;
      }
    }
    g->first_cell[y] = (uint32_t)cell;
    uint32_t x = 0;
    for (uint32_t k = in->rows[y].cells; k; k--, cell++) {
      uint32_t columns = larger(in->cells[cell].columns, 1), rows = in->cells[cell].rows;
      if (columns > in->max_span || rows > in->max_span) {
        return fail(error, GLAY_ERR_LIMIT, "A table cell spans more than max_table_span", columns > in->max_span ? "colspan" : "rowspan");
      }
      /* CSS 2 17.5, rule 6: "A cell box cannot extend beyond the last row box of a table or row group". */
      if (!rows || rows > group_end - y) {
        rows = (uint32_t)(group_end - y);
      }
      x = glay__table_slots_free_from(taken, x, (uint32_t)y);
      uint64_t end = (uint64_t)x + columns;
      if (end > limit) {
        return fail(error, GLAY_ERR_LIMIT, "A table has more columns than max_table_cells", "colspan");
      }
      if (rows > 1) {
        if (!glay__table_slots_reach(taken, (uint32_t)end)) {
          return fail(error, GLAY_ERR_OOM, "Out of memory for a table's slots", NULL);
        }
        glay__table_slots_cover(taken, x, (uint32_t)end, (uint32_t)y + rows);
      }
      GLAY_TableArea * area = &g->areas[cell];
      area->row = (uint32_t)y;
      area->column = x;
      area->rows = rows;
      area->columns = columns;
      *width = end > *width ? end : *width;
      x = (uint32_t)end;
    }
  }
  g->first_cell[in->row_count] = (uint32_t)cell;
  return GLAY_OK;
}

/* Merge columns (GLAY_TableMerge). Two neighbors are covered by the same cells exactly when no cell begins at the second
   and none ends before it. */
static GLAY_Result merge_columns(const GLAY_Allocator * a, const GLAY_TableGridInput * in, GLAY_TableGrid * g,
    uint64_t defined, const uint32_t * boxes, uint64_t width, GLAY_Error * error) {
  /* Of each column: whether it is kept, then its number. One more, so that a cell may end at the last. */
  uint32_t * number = (uint32_t *)take(a, (size_t)width + 1, sizeof *number);
  if (!number) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for a table's columns", NULL);
  }
  number[0] = 1;
  for (size_t i = 0; i < g->cells; i++) {
    number[g->areas[i].column] = 1;
    if (in->merge == GLAY_TABLE_MERGE_SAME_CELLS) {
      number[g->areas[i].column + g->areas[i].columns] = 1;
    }
  }
  for (uint64_t x = 0; x < width; x++) {
    if (in->merge == GLAY_TABLE_MERGE_NONE || (x < defined && !in->columns[boxes[x]].merges)) {
      number[x] = 1;
    }
  }
  uint32_t kept = 0;
  for (uint64_t x = 0; x < width; x++) {
    kept += number[x];
    number[x] = kept - 1;
  }
  g->columns = kept;
  if (!(g->column_box = (uint32_t *)take(a, kept, sizeof *g->column_box))) {
    drop(a, number);
    return fail(error, GLAY_ERR_OOM, "Out of memory for a table's columns", NULL);
  }
  for (uint64_t x = width; x--;) {
    g->column_box[number[x]] = x < defined ? boxes[x] : GLAY_TABLE_NONE;
  }
  for (size_t i = 0; i < g->cells; i++) {
    GLAY_TableArea * area = &g->areas[i];
    uint32_t last = number[area->column + area->columns - 1];
    area->column = number[area->column];
    area->columns = last - area->column + 1;
  }
  drop(a, number);
  return GLAY_OK;
}

GLAY_Result glay__table_grid(const GLAY_Allocator * allocator, const GLAY_TableGridInput * in, GLAY_TableGrid * out,
    size_t * steps, GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  uint64_t limit = in->max_cells < COLUMNS_MAX ? in->max_cells : COLUMNS_MAX;
  uint64_t cells = 0;
  for (size_t y = 0; y < in->row_count; y++) {
    cells += in->rows[y].cells;
  }
  if (cells != in->cell_count) {
    return fail(error, GLAY_ERR_INVALID, "The cells of a table's rows do not add up to its cells", "cell_count");
  }
  if (cells > limit || in->row_count > COLUMNS_MAX) {
    return fail(error, GLAY_ERR_LIMIT, "A table has more cells than max_table_cells", NULL);
  }
  GLAY_TableGrid g;
  memset(&g, 0, sizeof g);
  g.rows = (uint32_t)in->row_count;
  g.cells = in->cell_count;
  GLAY_TableSlots taken;
  memset(&taken, 0, sizeof taken);
  taken.allocator = a;
  uint32_t * boxes = NULL;
  uint64_t defined = 0;
  GLAY_Result r = define_columns(a, in, limit, &defined, &boxes, error);
  if (r == GLAY_OK) {
    g.areas = (GLAY_TableArea *)take(a, g.cells, sizeof *g.areas);
    g.first_cell = (uint32_t *)take(a, (size_t)g.rows + 1, sizeof *g.first_cell);
    if (!g.areas || !g.first_cell) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory for a table's cells", NULL);
    }
  }
  uint64_t width = defined;
  if (r == GLAY_OK) {
    r = place_cells(in, &g, &taken, limit, &width, error);
  }
  if (r == GLAY_OK) {
    r = merge_columns(a, in, &g, defined, boxes, width, error);
  }
  if (steps) {
    *steps += taken.steps;
  }
  glay__table_slots_free(&taken);
  drop(a, boxes);
  if (r != GLAY_OK) {
    glay__table_grid_free(a, &g);
    return r;
  }
  *out = g;
  return GLAY_OK;
}

void glay__table_grid_free(const GLAY_Allocator * allocator, GLAY_TableGrid * grid) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  drop(a, grid->areas);
  drop(a, grid->first_cell);
  drop(a, grid->column_box);
  memset(grid, 0, sizeof *grid);
}
