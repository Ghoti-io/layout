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
 * The collapsed borders of a table as its boxes give them and take them (table_internal.h): it reads the borders of the
 * table and its parts, hands them to the arithmetic of table_border.h, and turns what comes back into the halves the boxes
 * are laid out with and the record a painter reads (`table.h`).
 *
 * The four sides are those of the table's writing mode and direction for every part, whatever a cell's own is.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "table_internal.h"

#include <stdlib.h>
#include <string.h>

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory for the borders of a table", NULL);
  return GLAY_ERR_OOM;
}

/* The physical side of a ::GLAY_TableSide. */
static GMARK_CSS_Side physical(const GMARK_CSS_Flow * flow, GLAY_TableSide side) {
  switch (side) {
  case GLAY_TABLE_BLOCK_START: return gmark_css_flow_block_side(flow, false);
  case GLAY_TABLE_BLOCK_END: return gmark_css_flow_block_side(flow, true);
  case GLAY_TABLE_INLINE_END: return gmark_css_flow_inline_side(flow, true);
  default: return gmark_css_flow_inline_side(flow, false);
  }
}

static GLAY_TableBorderStyle style_of(const GMARK_CSS_Value * v) {
  static const char * const names[] = {
      [GLAY_TABLE_BORDER_NONE] = "none",
      [GLAY_TABLE_BORDER_INSET] = "inset",
      [GLAY_TABLE_BORDER_GROOVE] = "groove",
      [GLAY_TABLE_BORDER_OUTSET] = "outset",
      [GLAY_TABLE_BORDER_RIDGE] = "ridge",
      [GLAY_TABLE_BORDER_DOTTED] = "dotted",
      [GLAY_TABLE_BORDER_DASHED] = "dashed",
      [GLAY_TABLE_BORDER_SOLID] = "solid",
      [GLAY_TABLE_BORDER_DOUBLE] = "double",
      [GLAY_TABLE_BORDER_HIDDEN] = "hidden",
  };
  for (int i = GLAY_TABLE_BORDER_INSET; i <= GLAY_TABLE_BORDER_HIDDEN; i++) {
    if (glay__is_keyword(v, names[i])) {
      return (GLAY_TableBorderStyle)i;
    }
  }
  return GLAY_TABLE_BORDER_NONE;
}

/* The borders of a box; those of none (NULL) and of an anonymous one are `none`. */
static GLAY_Result read_borders(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    GLAY_TableBorders * out, bool * clamped, GLAY_Error * error) {
  GLAY_Edges padding, border;
  memset(out, 0, sizeof *out);
  if (!box || glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const GLAY_Result r = glay__read_padding_border(props, style, flow, glay_unit_zero(), &padding, &border, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  const GLAY_Unit width[4] = {
      [GLAY_TABLE_BLOCK_START] = border.block_start,
      [GLAY_TABLE_INLINE_END] = border.inline_end,
      [GLAY_TABLE_BLOCK_END] = border.block_end,
      [GLAY_TABLE_INLINE_START] = border.inline_start,
  };
  for (int s = 0; s < 4; s++) {
    out->side[s].width = width[s];
    out->side[s].style = style_of(gmark_css_computed_root(style, props->border_style[physical(flow, (GLAY_TableSide)s)]));
  }
  return GLAY_OK;
}

static GLAY_Result read_all(const GLAY_FlowProps * props, const GLAY_Box * const * boxes, size_t count,
    const GMARK_CSS_Flow * flow, GLAY_TableBorders * out, bool * clamped, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    r = read_borders(props, boxes[i], flow, &out[i], clamped, error);
  }
  return r;
}

/* The column boxes and their groups. A group that holds no column has its place among the columns: it is a column without
   borders, in a group with them. */
static GLAY_Result read_columns(const GLAY_FlowProps * props, const GLAY_TableColumns * c, GLAY_TableBorders * columns,
    GLAY_TableBorders * groups, uint32_t * group_of, bool * clamped, GLAY_Error * error) {
  const GLAY_Box * last = NULL;
  uint32_t count = 0;
  for (size_t i = 0; i < c->boxes.column_count; i++) {
    const GLAY_Box * box = c->boxes.columns[i];
    const bool alone = glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN_GROUP;
    const GLAY_Box * group = alone ? box : glay_box_parent(box);
    GLAY_Result r;
    group_of[i] = GLAY_TABLE_NONE;
    if (!alone && (r = read_borders(props, box, &c->flow, &columns[i], clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!group || glay__box_table(group)->part != GLAY_TABLE_BOX_COLUMN_GROUP) {
      continue;
    }
    if (group != last) {
      last = group;
      if ((r = read_borders(props, group, &c->flow, &groups[count++], clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    group_of[i] = count - 1;
  }
  return GLAY_OK;
}

/* The slots as they were before columns were merged. A column merged into one before it is 0 wide, and its borders count
   and are painted (both browsers); one after the last that is kept is none (Chromium; Firefox has its borders too).
   `*track_line` is the line in the grid of each line there. The first cells of the rows are the grid's own. */
static GLAY_Result unmerged(const GLAY_Allocator * a, const GLAY_TableColumns * c, GLAY_TableGrid * out, uint32_t ** track_line) {
  const GLAY_TableGrid * g = &c->grid;
  const uint32_t columns = g->first_column[g->columns - 1] + 1;
  *out = *g;
  out->columns = columns;
  out->areas = (GLAY_TableArea *)a->calloc_fn(a->ctx, g->cells + 1, sizeof *out->areas);
  out->column_box = (uint32_t *)a->calloc_fn(a->ctx, columns, sizeof *out->column_box);
  *track_line = (uint32_t *)a->calloc_fn(a->ctx, (size_t)columns + 1, sizeof **track_line);
  if (!out->areas || !out->column_box || !*track_line) {
    return GLAY_ERR_OOM;
  }
  for (size_t i = 0; i < g->cells; i++) {
    GLAY_TableArea * at = &out->areas[i];
    *at = g->areas[i];
    at->column = g->first_column[at->column];
    at->columns = at->span < columns - at->column ? at->span : columns - at->column;
  }
  uint32_t x = 0;
  for (size_t i = 0; i < c->boxes.column_count; i++) {
    const uint32_t span = glay__box_table(c->boxes.columns[i])->columns;
    for (uint32_t k = span ? span : 1; k && x < columns; k--) {
      out->column_box[x++] = (uint32_t)i;
    }
  }
  while (x < columns) {
    out->column_box[x++] = GLAY_TABLE_NONE;
  }
  for (uint32_t m = 0, line = 0; line <= columns; line++) {
    m += m < g->columns && line == g->first_column[m]; /* the columns begun by here */
    (*track_line)[line] = line == columns ? g->columns : line == g->first_column[m - 1] ? m - 1 : m;
  }
  return GLAY_OK;
}

GLAY_Result glay__table_borders_read(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_Box * grid,
    const GLAY_Limits * limits, GLAY_TableColumns * c, bool * clamped, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &c->boxes;
  GLAY_TableBorderInput in;
  GLAY_TableGrid wide;
  uint32_t * track_line = NULL;
  GLAY_Result r;
  memset(&in, 0, sizeof in);
  memset(&wide, 0, sizeof wide);
  const size_t boxes = b->cell_count + b->row_count + b->group_count + 2 * b->column_count;
  GLAY_TableBorders * all = (GLAY_TableBorders *)a->calloc_fn(a->ctx, boxes + 1, sizeof *all);
  uint32_t * column_group = (uint32_t *)a->calloc_fn(a->ctx, b->column_count + 1, sizeof *column_group);
  if (!all || !column_group) {
    r = oom(error);
    goto done;
  }
  GLAY_TableBorders * const cells = all, * const rows = cells + b->cell_count, * const groups = rows + b->row_count;
  GLAY_TableBorders * const columns = groups + b->group_count, * const column_groups = columns + b->column_count;
  if ((r = read_borders(props, grid, &c->flow, &in.table, clamped, error)) != GLAY_OK ||
      (r = read_all(props, b->cells, b->cell_count, &c->flow, cells, clamped, error)) != GLAY_OK ||
      (r = read_all(props, b->rows, b->row_count, &c->flow, rows, clamped, error)) != GLAY_OK ||
      (r = read_all(props, b->groups, b->group_count, &c->flow, groups, clamped, error)) != GLAY_OK ||
      (r = read_columns(props, c, columns, column_groups, column_group, clamped, error)) != GLAY_OK) {
    goto done;
  }
  const uint32_t n = c->grid.columns;
  const bool merged = n && c->grid.first_column[n - 1] + 1 > n;
  if (merged && unmerged(a, c, &wide, &track_line) != GLAY_OK) {
    r = oom(error);
    goto done;
  }
  in.grid = merged ? &wide : &c->grid;
  in.cells = cells;
  in.rows = rows;
  in.row_groups = groups;
  in.row_group = b->group_of_row;
  in.columns = columns;
  in.column_groups = column_groups;
  in.column_group = column_group;
  in.max_steps = limits->max_table_steps;
  in.max_edges = limits->max_table_cells < SIZE_MAX ? (size_t)limits->max_table_cells : SIZE_MAX;
  r = glay__table_collapse(a, &in, &c->borders, NULL, error);
  for (size_t i = 0; r == GLAY_OK && merged && i < c->borders.edge_count; i++) {
    GLAY_TableEdge * e = &c->borders.edges[i];
    if (i < c->borders.row_edges) {
      e->from = track_line[e->from];
      e->to = track_line[e->to];
    }
    else {
      e->line = track_line[e->line];
    }
  }
done:
  if (wide.areas) {
    a->free_fn(a->ctx, wide.areas);
  }
  if (wide.column_box) {
    a->free_fn(a->ctx, wide.column_box);
  }
  if (track_line) {
    a->free_fn(a->ctx, track_line);
  }
  if (all) {
    a->free_fn(a->ctx, all);
  }
  if (column_group) {
    a->free_fn(a->ctx, column_group);
  }
  return r;
}

GLAY_CellBorders glay__table_cell_borders(const GLAY_TableColumns * c, size_t cell) {
  GLAY_CellBorders out;
  memset(&out, 0, sizeof out);
  out.collapsed = c->collapsed;
  for (int s = 0; c->collapsed && s < 4; s++) {
    out.width[physical(&c->flow, (GLAY_TableSide)s)] = c->borders.cells[cell].width[s];
  }
  return out;
}

void glay__table_take_edges(const GLAY_TableColumns * c, GLAY_Edges * padding, GLAY_Edges * border) {
  if (c->collapsed) {
    const GLAY_Unit * width = c->borders.table.width;
    memset(padding, 0, sizeof *padding);
    border->block_start = width[GLAY_TABLE_BLOCK_START];
    border->inline_end = width[GLAY_TABLE_INLINE_END];
    border->block_end = width[GLAY_TABLE_BLOCK_END];
    border->inline_start = width[GLAY_TABLE_INLINE_START];
  }
}

/* Whose border a piece is. */
static const GLAY_Box * owner(const GLAY_TableColumns * c, const GLAY_Box * grid, const uint32_t * column_of_group,
    const GLAY_TableEdge * e) {
  switch (e->origin) {
  case GLAY_TABLE_OF_CELL: return c->boxes.cells[e->index];
  case GLAY_TABLE_OF_ROW: return c->boxes.rows[e->index];
  case GLAY_TABLE_OF_ROW_GROUP: return c->boxes.groups[e->index];
  case GLAY_TABLE_OF_COLUMN: return c->boxes.columns[e->index];
  case GLAY_TABLE_OF_COLUMN_GROUP: {
    const GLAY_Box * box = c->boxes.columns[column_of_group[e->index]];
    return glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN_GROUP ? box : glay_box_parent(box);
  }
  default: return grid;
  }
}

/* Where line `n` of `count` tracks is: the start of the track after it. */
static GLAY_Unit line_at(const GLAY_TableTrack * tracks, uint32_t count, uint32_t n) {
  return n < count ? tracks[n].start : glay_unit_add(tracks[count - 1].start, tracks[count - 1].size, NULL);
}

/* Of each column group read_columns() counted, its first column box. */
static void first_columns(const GLAY_TableColumns * c, uint32_t * out) {
  const GLAY_Box * last = NULL;
  for (size_t i = 0; i < c->boxes.column_count; i++) {
    const GLAY_Box * box = c->boxes.columns[i];
    const GLAY_Box * group = glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN_GROUP ? box : glay_box_parent(box);
    if (group && group != last && glay__box_table(group)->part == GLAY_TABLE_BOX_COLUMN_GROUP) {
      last = group;
      *out++ = (uint32_t)i;
    }
  }
}

/* A table's record and its pieces, in one allocation that is freed by the address of the first. */
typedef struct Record {
  GLAY_FragmentTable table;
  GLAY_TableBorderPiece pieces[];
} Record;

/* The order the pieces are drawn in, a later one over an earlier: from row to row, in each from column to column, and what goes down
   from a crossing before what goes across. Chromium's, seen where borders that are not opaque tie for a crossing and where they are
   too wide for their tracks. */
typedef struct Turn {
  size_t band;
  uint32_t row, column;
  bool across;
  size_t piece;
} Turn;

static int by_turn(const void * a, const void * b) {
  const Turn * x = (const Turn *)a, * y = (const Turn *)b;
  if (x->band != y->band) {
    return x->band < y->band ? -1 : 1;
  }
  if (x->row != y->row) {
    return x->row < y->row ? -1 : 1;
  }
  if (x->column != y->column) {
    return x->column < y->column ? -1 : 1;
  }
  return x->across != y->across ? (x->across ? 1 : -1) : x->piece < y->piece ? -1 : x->piece > y->piece;
}

/* Where a stretch of a line lies, before what a crossing adds or takes at its two ends. */
typedef struct Stretch {
  GLAY_Unit first, last;     /* where the lines are that it goes from and to, or the band's edge where one is not in the band */
  bool from_here, to_here;   /* whether they are */
} Stretch;

/* What is made of a record so far. */
typedef struct Making {
  const GLAY_TableColumns * c;
  const GLAY_Box * grid;
  uint32_t * groups;
  GLAY_TableBorderPiece * made;
  Turn * turns;
  size_t n, line;            /* how many pieces, and before those of the line it is at */
  bool * clamped;
} Making;

/* The ends of a band. */
static void band_ends(const GLAY_TableBand * b, GLAY_Unit * start, GLAY_Unit * end) {
  *start = b->from < b->to ? b->rows[0].start : b->start;
  *end = b->from < b->to ? line_at(b->rows, b->to - b->from, b->to - b->from) : b->start;
}

/* Where line `n` of the rows is in the band it is in. */
static GLAY_Unit row_line(const GLAY_TableBand * b, uint32_t n) {
  return b->from < b->to ? line_at(b->rows, b->to - b->from, n - b->from) : b->start;
}

/* Whether the table is broken at line `n` of the rows, which is in the band: a line that a row was divided at is none of it. */
static bool cut_at_start(const GLAY_TableBand * b, uint32_t n) {
  return b->cut_before && !b->begun && n == b->from;
}

static bool cut_at_end(const GLAY_TableBand * b, uint32_t n) {
  return b->cut_after && !b->goes_on && n == b->to;
}

/* Of the edges from `low` to `high`, the one on `line` that ends at `at`, or that begins there; `high` if there is none. */
static size_t edge_at(const GLAY_TableCollapsed * b, size_t low, size_t high, uint32_t line, uint32_t at, bool ends) {
  const size_t none = high;
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    const GLAY_TableEdge * e = &b->edges[middle];
    if (e->line < line || (e->line == line && (ends ? e->to : e->from) < at)) {
      low = middle + 1;
    }
    else {
      high = middle;
    }
  }
  return low < none && b->edges[low].line == line && (ends ? b->edges[low].to : b->edges[low].from) == at ? low : none;
}

/* Give the crossing of row line `y`, at which the table is broken, and column line `x` to one of the borders on this side of the
   break: the column border on the other is not there to have it (Chromium). `e`, a copy of edge `i`, takes what it has. */
static void meet_at_cut(const GLAY_TableCollapsed * b, uint32_t y, uint32_t x, bool above, size_t i, GLAY_TableEdge * e) {
  const size_t found[3] = {edge_at(b, 0, b->row_edges, y, x, true), edge_at(b, 0, b->row_edges, y, x, false),
      edge_at(b, b->row_edges, b->edge_count, x, y, above)};
  const size_t none[3] = {b->row_edges, b->row_edges, b->edge_count};
  GLAY_TableEdge copies[3], * arms[3];
  for (int k = 0; k < 3; k++) {
    arms[k] = NULL;
    if (found[k] != none[k]) {
      copies[k] = b->edges[found[k]];
      arms[k] = &copies[k];
    }
  }
  glay__table_meet(arms[0], arms[1], above ? arms[2] : NULL, above ? NULL : arms[2]);
  for (int k = 0; k < 3; k++) {
    if (arms[k] && found[k] == i) {
      const bool ends = k == 0 || (k == 2 && above);
      *(ends ? &e->to_offset : &e->from_offset) = ends ? copies[k].to_offset : copies[k].from_offset;
      *(ends ? &e->to_lap : &e->from_lap) = ends ? copies[k].to_lap : copies[k].from_lap;
    }
  }
}

/* Make the piece of edge `i` in a band, if it has one there. */
static void make_piece(Making * m, const GLAY_TableBand * band, size_t at_band, size_t i) {
  const GLAY_TableColumns * c = m->c;
  const GLAY_TableCollapsed * b = &c->borders;
  GLAY_TableEdge own = b->edges[i];
  const GLAY_TableEdge * e = &own;
  const bool on_row = i < b->row_edges;
  const bool first_cut = cut_at_start(band, on_row ? own.line : own.from), last_cut = cut_at_end(band, on_row ? own.line : own.to);
  /* What only touches the break is on the other side of it. */
  if (!on_row && (cut_at_start(band, own.to) || cut_at_end(band, own.from))) {
    return;
  }
  if (on_row && (first_cut || last_cut)) {
    meet_at_cut(b, own.line, own.from, last_cut, i, &own);
    meet_at_cut(b, own.line, own.to, last_cut, i, &own);
  }
  else {
    if (first_cut) {
      meet_at_cut(b, own.from, own.line, false, i, &own);
    }
    if (last_cut) {
      meet_at_cut(b, own.to, own.line, true, i, &own);
    }
  }
  bool * clamped = m->clamped;
  Stretch s = {glay_unit_zero(), glay_unit_zero(), true, true};
  GLAY_Unit start, end, at;
  band_ends(band, &start, &end);
  if (on_row) {
    s.first = line_at(c->tracks, c->grid.columns, e->from);
    s.last = line_at(c->tracks, c->grid.columns, e->to);
    at = row_line(band, e->line);
  }
  else {
    s.from_here = e->from >= band->from && (e->from > band->from || !band->begun);
    s.to_here = e->to <= band->to && (e->to < band->to || !band->goes_on);
    s.first = s.from_here ? row_line(band, e->from) : start;
    s.last = s.to_here && e->to >= band->from ? row_line(band, e->to) : end;
    at = line_at(c->tracks, c->grid.columns, e->line);
  }
  at = glay_unit_sub(at, glay__table_half_before(e->width), clamped);
  GLAY_Unit from = s.from_here ? glay_unit_add(s.first, e->from_offset, clamped) : s.first;
  GLAY_Unit to = s.to_here ? glay_unit_add(s.last, e->to_offset, clamped) : s.last;
  GLAY_Unit width = e->width;
  /* A crossing it paints is as long before its line as after it, also where the column between its lines has no width since
     it is merged into the one before: a corner would be left open otherwise, and Chromium does so there alone. */
  if (on_row && !glay_unit_cmp(s.first, s.last) && glay_unit_cmp(e->to_offset, glay_unit_zero()) > 0) {
    from = glay_unit_min_of(from, glay_unit_sub(s.last, e->to_offset, clamped));
  }
  /* Where the table is broken at a line, each side has its half of what is drawn there (Chromium). */
  GLAY_Unit * low = on_row ? &at : &from, cut_end = on_row ? glay_unit_add(at, width, clamped) : to;
  if (band->cut_before) {
    *low = glay_unit_max_of(*low, start);
  }
  if (band->cut_after) {
    cut_end = glay_unit_min_of(cut_end, end);
  }
  if (on_row) {
    width = glay_unit_sub(cut_end, at, clamped);
    if (glay_unit_cmp(width, glay_unit_zero()) <= 0) {
      return;
    }
  }
  else {
    to = cut_end;
  }
  /* The one before it on the line gives way to a crossing that reaches back, and it to one that reached on. */
  for (; m->n > m->line; m->n--) {
    GLAY_TableBorderPiece * p = &m->made[m->n - 1];
    const GLAY_Unit begins = on_row ? p->rect.offset.inline_offset : p->rect.offset.block_offset;
    GLAY_Unit * size = on_row ? &p->rect.size.inline_size : &p->rect.size.block_size;
    if (glay_unit_cmp(e->from_offset, glay_unit_zero()) >= 0 && glay_unit_cmp(e->to_offset, glay_unit_zero()) <= 0) {
      from = glay_unit_max_of(from, glay_unit_add(begins, *size, clamped));
    }
    *size = glay_unit_min_of(*size, glay_unit_sub(from, begins, clamped));
    if (glay_unit_cmp(*size, glay_unit_zero()) > 0) {
      break;
    }
  }
  if (glay_unit_cmp(to, from) <= 0) {
    return; /* between crossings that leave nothing */
  }
  const GLAY_Unit length = glay_unit_sub(to, from, clamped);
  const uint32_t row = on_row ? e->line : e->from;
  m->turns[m->n] = (Turn){at_band, row > band->from ? row : band->from, on_row ? e->from : e->line, on_row, m->n};
  GLAY_TableBorderPiece * p = &m->made[m->n++];
  p->rect.offset.inline_offset = on_row ? from : at;
  p->rect.offset.block_offset = on_row ? at : from;
  p->rect.size.inline_size = on_row ? length : width;
  p->rect.size.block_size = on_row ? width : length;
  p->box = owner(c, m->grid, m->groups, e);
  p->side = physical(&c->flow, e->side);
  /* What goes down is drawn as far as the break also where it does not have the crossing there, since only a half is left of the border
     that has it (Chromium). */
  if (!on_row && first_cut) {
    p->start_lap = glay_unit_sub(from, start, clamped);
  }
  /* (They are counted from where it is drawn, which may be further from the crossing than it was cut.) */
  else if (s.from_here && glay_unit_cmp(e->from_lap, glay_unit_zero()) > 0) {
    p->start_lap = glay_unit_sub(from, glay_unit_sub(glay_unit_add(s.first, e->from_offset, clamped), e->from_lap, clamped), clamped);
  }
  if (!on_row && last_cut) {
    p->end_lap = glay_unit_sub(end, to, clamped);
  }
  else if (s.to_here && glay_unit_cmp(e->to_lap, glay_unit_zero()) > 0) {
    p->end_lap = e->to_lap;
  }
}

/* The first of the edges from `low` to `high`, all of one axis in the order of their lines, whose line is `line` or after it. */
static size_t line_from(const GLAY_TableCollapsed * b, size_t low, size_t high, uint32_t line) {
  while (low < high) {
    const size_t at = low + (high - low) / 2;
    if (b->edges[at].line < line) {
      low = at + 1;
    }
    else {
      high = at;
    }
  }
  return low;
}

/* Make the pieces of a band; with `m->made` NULL, count at most how many. */
static size_t make_band(Making * m, const GLAY_TableBand * band, size_t at_band) {
  const GLAY_TableCollapsed * b = &m->c->borders;
  const uint32_t top = band->from + (band->begun ? 1 : 0), low = band->to + (band->goes_on ? 0 : 1); /* the lines from `top` on, before `low` */
  size_t count = 0;
  const size_t from = line_from(b, 0, b->row_edges, top), to = low > top ? line_from(b, from, b->row_edges, low) : from;
  for (size_t i = from; i < to; i++, count++) {
    if (m->made) {
      m->line = i == from || b->edges[i - 1].line != b->edges[i].line ? m->n : m->line;
      make_piece(m, band, at_band, i);
    }
  }
  for (size_t i = b->row_edges; i < b->edge_count;) {
    const uint32_t line = b->edges[i].line;
    const size_t next = line_from(b, i, b->edge_count, line + 1);
    /* Of this line's, which do not overlap, the first that comes down to the band. */
    size_t high = next;
    while (i < high) {
      const size_t at = i + (high - i) / 2;
      if (b->edges[at].to < band->from || (b->edges[at].to == band->from && band->begun)) {
        i = at + 1;
      }
      else {
        high = at;
      }
    }
    m->line = m->n;
    for (; i < next && (b->edges[i].from < band->to || (b->edges[i].from == band->to && !band->goes_on)); i++, count++) {
      if (m->made) {
        make_piece(m, band, at_band, i);
      }
    }
    i = next;
  }
  return count;
}

GLAY_Result glay__table_record(const GLAY_Allocator * a, const GLAY_TableColumns * c, const GLAY_Box * grid,
    const GLAY_TableBand * bands, size_t band_count, GLAY_FragmentTable ** out, bool * clamped, GLAY_Error * error) {
  const GLAY_TableCollapsed * b = &c->borders;
  Making m = {c, grid, NULL, NULL, NULL, 0, 0, clamped};
  size_t most = 0;
  *out = NULL;
  if (!c->collapsed) {
    return GLAY_OK;
  }
  for (size_t i = 0; i < band_count; i++) {
    most += make_band(&m, &bands[i], i);
  }
  Record * t = (Record *)a->calloc_fn(a->ctx, 1, sizeof *t + most * sizeof *t->pieces);
  m.groups = (uint32_t *)a->calloc_fn(a->ctx, c->boxes.column_count + 1, sizeof *m.groups);
  m.made = (GLAY_TableBorderPiece *)a->calloc_fn(a->ctx, most + 1, sizeof *m.made);
  m.turns = (Turn *)a->calloc_fn(a->ctx, most + 1, sizeof *m.turns);
  if (!t || !m.groups || !m.made || !m.turns) {
    void * const taken[] = {t, m.groups, m.made, m.turns};
    for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
      if (taken[i]) {
        a->free_fn(a->ctx, taken[i]);
      }
    }
    return oom(error);
  }
  first_columns(c, m.groups);
  for (size_t i = 0; i < band_count; i++) {
    make_band(&m, &bands[i], i);
  }
  if (m.n) {
    qsort(m.turns, m.n, sizeof *m.turns, by_turn);
  }
  for (size_t i = 0; i < m.n; i++) {
    t->pieces[i] = m.made[m.turns[i].piece];
  }
  a->free_fn(a->ctx, m.groups);
  a->free_fn(a->ctx, m.made);
  a->free_fn(a->ctx, m.turns);
  t->table.collapsed = t->table.has_border = true;
  for (int s = 0; s < 4; s++) {
    /* (Its halves at the edges in the block axis are where they are drawn.) */
    const bool none = s == GLAY_TABLE_BLOCK_START ? !band_count || bands[0].begun || bands[0].cut_before
        : s == GLAY_TABLE_BLOCK_END && (!band_count || bands[band_count - 1].goes_on || bands[band_count - 1].cut_after);
    t->table.border[physical(&c->flow, (GLAY_TableSide)s)] = none ? glay_unit_zero() : b->table.width[s];
  }
  t->table.borders = m.n ? t->pieces : NULL;
  t->table.border_count = m.n;
  *out = &t->table;
  return GLAY_OK;
}
