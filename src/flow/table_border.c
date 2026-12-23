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
 * The collapsed borders of a table (table_border.h).
 *
 * First every line is walked from end to end. The boxes that meet at a place of it are few: at most one cell before the
 * line and one after it, the row, group or column on each side, and the table; so the best is found by looking at all.
 * What wins becomes a run, as long as the same border goes on. Then the runs are cut where they cross.
 *
 * The places of a line inside a cell that spans it are what table_slots.h has covered.
 */

#include "table_border.h"
#include "table_slots.h"
#include "../core/error_internal.h"

#include <string.h>

typedef GLAY_TableEdge Edge;

typedef struct Edges {
  Edge * at;
  size_t count, room;
} Edges;

/* Cells by the line one of their sides is on. */
typedef struct Sides {
  uint32_t * first; /* of each line, and one more */
  uint32_t * cell;
} Sides;

typedef struct Work {
  const GLAY_Allocator * a;
  const GLAY_TableBorderInput * in;
  const GLAY_TableGrid * g;
  GLAY_TableUsedBorders * cells; /* whole widths until the end */
  GLAY_Unit outer[4];            /* the same of the table */
  Edges row_runs, column_runs, row_edges, column_edges;
  uint32_t * owner; /* of each column edge, its run */
  size_t owner_room;
  size_t steps;
  GLAY_Error * error;
} Work;

static GLAY_Result out_of_memory(const Work * w) {
  glay__error_set(w->error, GLAY_ERR_OOM, "Out of memory for a table's borders", NULL);
  return GLAY_ERR_OOM;
}

static void * take(const Work * w, size_t n, size_t size) {
  return w->a->calloc_fn(w->a->ctx, n ? n : 1, size);
}

static void drop(const GLAY_Allocator * a, void * p) {
  if (p) {
    a->free_fn(a->ctx, p);
  }
}

/* The half of a width before its line, and the one after it. */
GLAY_Unit glay__table_half_before(GLAY_Unit width) {
  return glay_unit_from_raw(glay_unit_to_raw(width) / 2, NULL);
}

static GLAY_Unit half_after(GLAY_Unit width) {
  return glay_unit_sub(width, glay__table_half_before(width), NULL);
}

static GLAY_Result push(const Work * w, Edges * list, const Edge * e, size_t others) {
  if (list->count + others >= w->in->max_edges) {
    glay__error_set(w->error, GLAY_ERR_LIMIT, "A table's borders are in too many pieces", "max_table_cells");
    return GLAY_ERR_LIMIT;
  }
  if (list->count == list->room) {
    size_t room = list->room ? list->room * 2 : 16;
    Edge * at = (Edge *)w->a->realloc_fn(w->a->ctx, list->at, room * sizeof *at);
    if (!at) {
      return out_of_memory(w);
    }
    list->at = at;
    list->room = room;
  }
  list->at[list->count++] = *e;
  return GLAY_OK;
}

/* ---- who wins ---- */

/* CSS 2 17.6.2.1, rules 1 to 3: whether `a` beats `b` by more than its origin. The style decides last, and `none` is the
   lowest and `hidden` the highest of them; so only a width that counts is looked at before. */
static int compare(const GLAY_TableBorder * a, const GLAY_TableBorder * b) {
  int ends = (a->style == GLAY_TABLE_BORDER_HIDDEN) - (b->style == GLAY_TABLE_BORDER_HIDDEN);
  if (!ends && a->style != GLAY_TABLE_BORDER_NONE && a->style != GLAY_TABLE_BORDER_HIDDEN) {
    ends = glay_unit_cmp(a->width, b->width);
  }
  return ends ? ends : (a->style > b->style) - (a->style < b->style);
}

/* Give a border its say. They come in the order of rule 4, so that an equal one does not win. */
static void consider(Edge * best, const GLAY_TableBorders * boxes, GLAY_TableOrigin origin, uint32_t index, GLAY_TableSide side) {
  if (!boxes || index == GLAY_TABLE_NONE) {
    return;
  }
  const GLAY_TableBorder * b = &boxes[index].side[side];
  GLAY_TableBorder has = {best->width, best->style};
  if (compare(b, &has) > 0) {
    best->width = b->width;
    best->style = b->style;
    best->origin = origin;
    best->index = index;
    best->side = side;
  }
}

/* The boxes of one kind on the two sides of a line: only one that ends or begins there has a border on it. */
static void consider_pair(Edge * best, const GLAY_TableBorders * boxes, GLAY_TableOrigin origin, uint32_t before,
    uint32_t after, GLAY_TableSide end, GLAY_TableSide start) {
  if (before != after) {
    consider(best, boxes, origin, before, end);
    consider(best, boxes, origin, after, start);
  }
}

static uint32_t group_of(const uint32_t * groups, uint32_t of) {
  return groups && of != GLAY_TABLE_NONE ? groups[of] : GLAY_TABLE_NONE;
}

/* ---- walking a line ---- */

/* The cells with a side on the line, in the order they begin along it. */
typedef struct Walk {
  const uint32_t * cell; /* NULL for the cells from `next` on */
  size_t next, end;
  uint32_t * here;       /* those at the place the walk is at: more than one where cells overlap */
  size_t count;
} Walk;

typedef struct Line {
  bool row;        /* a row line */
  uint32_t at, length, last; /* `last` is the number of the table's far line */
  Walk before, after;
} Line;

static uint32_t sooner(uint32_t a, uint32_t b) {
  return a < b ? a : b;
}

/* Go on to the place `p`. `*next` comes down to the next place where this side of the line has other cells. */
static void walk_to(Work * w, bool row, Walk * k, uint32_t p, uint32_t * next) {
  size_t still = 0;
  for (size_t i = 0; i < k->count; i++) {
    const GLAY_TableArea * at = &w->g->areas[k->here[i]];
    if ((row ? at->column + at->columns : at->row + at->rows) > p) {
      k->here[still++] = k->here[i];
    }
  }
  w->steps += k->count;
  k->count = still;
  for (; k->next < k->end; k->next++) {
    const uint32_t cell = k->cell ? k->cell[k->next] : (uint32_t)k->next;
    const uint32_t from = row ? w->g->areas[cell].column : w->g->areas[cell].row;
    if (from > p) {
      *next = sooner(*next, from);
      break;
    }
    k->here[k->count++] = cell;
    w->steps++;
  }
  for (size_t i = 0; i < k->count; i++) {
    const GLAY_TableArea * at = &w->g->areas[k->here[i]];
    *next = sooner(*next, row ? at->column + at->columns : at->row + at->rows);
  }
}

/* The borders of the cells on one side. "Add to the set S ... sorted by cell in RowStart/ColumnStart order" (CSS Tables 3):
   of equal ones the first cell's. */
static void consider_cells(const Work * w, const Walk * k, GLAY_TableSide side, Edge * best) {
  for (size_t i = 0; i < k->count; i++) {
    const GLAY_TableBorder * b = &w->in->cells[k->here[i]].side[side];
    GLAY_TableBorder has = {best->width, best->style};
    if (b->style != GLAY_TABLE_BORDER_NONE && k->here[i] < best->index && !compare(b, &has)) {
      best->style = GLAY_TABLE_BORDER_NONE; /* and so gives way */
    }
    consider(best, w->in->cells, GLAY_TABLE_OF_CELL, k->here[i], side);
  }
}

static void widen(GLAY_Unit * width, GLAY_Unit by) {
  *width = glay_unit_max_of(*width, by);
}

static void widen_cells(Work * w, const Walk * k, GLAY_TableSide side, GLAY_Unit by) {
  for (size_t i = 0; i < k->count; i++) {
    widen(&w->cells[k->here[i]].width[side], by);
  }
}

/* Every border at the place `p` of the line but the cells'. The columns of one column box have a border each, those of a
   column group have one together. */
static void consider_tracks(const Work * w, const Line * l, uint32_t p, Edge * best) {
  const GLAY_TableBorderInput * in = w->in;
  bool outer = !l->at || l->at == l->last;
  if (l->row) {
    uint32_t above = l->at ? l->at - 1 : GLAY_TABLE_NONE, below = l->at < l->last ? l->at : GLAY_TABLE_NONE;
    consider_pair(best, in->rows, GLAY_TABLE_OF_ROW, above, below, GLAY_TABLE_BLOCK_END, GLAY_TABLE_BLOCK_START);
    consider_pair(best, in->row_groups, GLAY_TABLE_OF_ROW_GROUP, group_of(in->row_group, above),
        group_of(in->row_group, below), GLAY_TABLE_BLOCK_END, GLAY_TABLE_BLOCK_START);
    if (outer) {
      GLAY_TableSide side = l->at ? GLAY_TABLE_BLOCK_END : GLAY_TABLE_BLOCK_START;
      uint32_t box = w->g->column_box[p];
      consider(best, in->columns, GLAY_TABLE_OF_COLUMN, box, side);
      consider(best, in->column_groups, GLAY_TABLE_OF_COLUMN_GROUP, group_of(in->column_group, box), side);
      consider(best, &in->table, GLAY_TABLE_OF_TABLE, 0, side);
    }
    return;
  }
  GLAY_TableSide side = l->at ? GLAY_TABLE_INLINE_END : GLAY_TABLE_INLINE_START;
  if (outer) {
    consider(best, in->rows, GLAY_TABLE_OF_ROW, p, side);
    consider(best, in->row_groups, GLAY_TABLE_OF_ROW_GROUP, group_of(in->row_group, p), side);
  }
  uint32_t before = l->at ? w->g->column_box[l->at - 1] : GLAY_TABLE_NONE;
  uint32_t after = l->at < l->last ? w->g->column_box[l->at] : GLAY_TABLE_NONE;
  consider(best, in->columns, GLAY_TABLE_OF_COLUMN, before, GLAY_TABLE_INLINE_END);
  consider(best, in->columns, GLAY_TABLE_OF_COLUMN, after, GLAY_TABLE_INLINE_START);
  consider_pair(best, in->column_groups, GLAY_TABLE_OF_COLUMN_GROUP, group_of(in->column_group, before),
      group_of(in->column_group, after), GLAY_TABLE_INLINE_END, GLAY_TABLE_INLINE_START);
  if (outer) {
    consider(best, &in->table, GLAY_TABLE_OF_TABLE, 0, side);
  }
}

/* Find the runs of a line. `covered` has the places inside a cell that lies on both sides of it, which have no border. */
static GLAY_Result walk_line(Work * w, Line * l, GLAY_TableSlots * covered, Edges * runs, size_t others) {
  const GLAY_TableSide end = l->row ? GLAY_TABLE_BLOCK_END : GLAY_TABLE_INLINE_END;
  const GLAY_TableSide start = l->row ? GLAY_TABLE_BLOCK_START : GLAY_TABLE_INLINE_START;
  const bool outer = !l->at || l->at == l->last;
  /* Whether anything can be there where no cell has a side: on a line within the table the same border all along. */
  bool alone = outer;
  if (!outer) {
    Edge any;
    memset(&any, 0, sizeof any);
    consider_tracks(w, l, 0, &any);
    alone = any.style != GLAY_TABLE_BORDER_NONE;
  }
  uint32_t open_from = 0, open_to = 0;
  for (uint32_t p = 0, next; p < l->length; p = next) {
    w->steps++;
    next = outer ? p + 1 : l->length;
    walk_to(w, l->row, &l->before, p, &next);
    walk_to(w, l->row, &l->after, p, &next);
    if (w->steps > w->in->max_steps) {
      glay__error_set(w->error, GLAY_ERR_LIMIT, "Too many cells of a table overlap", "max_table_steps");
      return GLAY_ERR_LIMIT;
    }
    if (!l->before.count && !l->after.count && !alone) {
      continue;
    }
    if (!outer) {
      if (open_to <= p) {
        open_from = glay__table_slots_free_from(covered, p, l->at);
        open_to = glay__table_slots_covered_from(covered, open_from, l->at);
      }
      next = sooner(next, p < open_from ? open_from : open_to);
      if (p < open_from) {
        continue;
      }
    }
    Edge best;
    memset(&best, 0, sizeof best);
    consider_cells(w, &l->before, end, &best);
    consider_cells(w, &l->after, start, &best);
    consider_tracks(w, l, p, &best);
    if (best.style == GLAY_TABLE_BORDER_NONE || best.style == GLAY_TABLE_BORDER_HIDDEN ||
        glay_unit_cmp(best.width, glay_unit_zero()) <= 0) {
      continue;
    }
    widen_cells(w, &l->before, end, best.width);
    widen_cells(w, &l->after, start, best.width);
    if (outer) {
      widen(&w->outer[l->at ? end : start], best.width);
    }
    const bool broken = best.style == GLAY_TABLE_BORDER_DASHED || best.style == GLAY_TABLE_BORDER_DOTTED;
    Edge * run = runs->count && !broken ? &runs->at[runs->count - 1] : NULL;
    if (run && run->line == l->at && run->to == p && run->origin == best.origin && run->index == best.index &&
        run->side == best.side) {
      run->to = next;
      continue;
    }
    best.line = l->at;
    for (uint32_t from = p; from < next; from = best.to) {
      best.from = from;
      best.to = broken ? from + 1 : next;
      GLAY_Result r = push(w, runs, &best, others);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

typedef enum Key { BY_COLUMN, BY_COLUMN_END, BY_ROW_END } Key;

/* The cells by a key, those of one key in the order of `from` (NULL for their own). False when memory runs out. */
static bool sort_cells(const Work * w, Key key, const uint32_t * from, Sides * out) {
  const GLAY_TableGrid * g = w->g;
  size_t lines = (size_t)(key == BY_ROW_END ? g->rows : g->columns) + 1;
  out->first = (uint32_t *)take(w, lines + 1, sizeof *out->first);
  out->cell = (uint32_t *)take(w, g->cells, sizeof *out->cell);
  if (!out->first || !out->cell) {
    return false;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < g->cells; i++) {
      uint32_t cell = from ? from[i] : (uint32_t)i;
      const GLAY_TableArea * at = &g->areas[cell];
      uint32_t k = key == BY_COLUMN ? at->column : key == BY_ROW_END ? at->row + at->rows : at->column + at->columns;
      if (!pass) {
        out->first[k + 1]++;
      }
      else {
        out->cell[out->first[k]++] = cell;
      }
    }
    /* The counts become starts; and starts moved up by their own cells, the next ones' starts, move back. */
    for (size_t k = 1; !pass && k <= lines; k++) {
      out->first[k] += out->first[k - 1];
    }
  }
  memmove(out->first + 1, out->first, lines * sizeof *out->first);
  out->first[0] = 0;
  return true;
}

static Walk walk(const Sides * s, uint32_t line, uint32_t * here) {
  Walk k = {s->cell, s->first[line], s->first[line + 1], here, 0};
  return k;
}

static GLAY_Result find_runs(Work * w) {
  const GLAY_TableGrid * g = w->g;
  Sides column, column_end, row_end;
  memset(&column, 0, sizeof column);
  memset(&column_end, 0, sizeof column_end);
  memset(&row_end, 0, sizeof row_end);
  GLAY_TableSlots covered, across; /* by the cells of the rows above, and by those of the columns before */
  memset(&covered, 0, sizeof covered);
  memset(&across, 0, sizeof across);
  covered.allocator = across.allocator = w->a;
  GLAY_Result r = GLAY_OK;
  uint32_t * here = (uint32_t *)take(w, g->cells, 2 * sizeof *here), * there = here ? here + g->cells : NULL;
  if (!here || !sort_cells(w, BY_COLUMN, NULL, &column) || !sort_cells(w, BY_COLUMN_END, NULL, &column_end) ||
      !sort_cells(w, BY_ROW_END, column.cell, &row_end) || !glay__table_slots_reach(&covered, g->columns) ||
      !glay__table_slots_reach(&across, g->rows)) {
    r = out_of_memory(w);
  }
  for (uint32_t y = 0; r == GLAY_OK && y <= g->rows; y++) {
    Line l = {true, y, g->columns, g->rows, walk(&row_end, y, here), {NULL, 0, 0, there, 0}};
    if (y < g->rows) {
      l.after.next = g->first_cell[y];
      l.after.end = g->first_cell[y + 1];
    }
    r = walk_line(w, &l, &covered, &w->row_runs, 0);
    for (size_t i = y < g->rows ? g->first_cell[y] : l.after.end; i < l.after.end; i++) {
      const GLAY_TableArea * at = &g->areas[i];
      if (at->rows > 1) {
        glay__table_slots_cover(&covered, at->column, at->column + at->columns, at->row + at->rows);
      }
    }
  }
  for (uint32_t x = 0; r == GLAY_OK && x <= g->columns; x++) {
    Line l = {false, x, g->rows, g->columns, walk(&column_end, x, here), walk(&column, x, there)};
    r = walk_line(w, &l, &across, &w->column_runs, w->row_runs.count);
    for (uint32_t i = column.first[x]; i < column.first[x + 1]; i++) {
      const GLAY_TableArea * at = &g->areas[column.cell[i]];
      if (at->columns > 1) {
        glay__table_slots_cover(&across, at->row, at->row + at->rows, x + at->columns);
      }
    }
  }
  w->steps += covered.steps + across.steps + g->cells + g->rows + g->columns;
  glay__table_slots_free(&covered);
  glay__table_slots_free(&across);
  drop(w->a, here);
  drop(w->a, column.first);
  drop(w->a, column.cell);
  drop(w->a, column_end.first);
  drop(w->a, column_end.cell);
  drop(w->a, row_end.first);
  drop(w->a, row_end.cell);
  return r;
}

/* ---- crossings ---- */

/* Whether `a` paints a crossing rather than `b`. */
static bool paints(const Edge * a, const Edge * b) {
  if (!a || !b) {
    return a != NULL;
  }
  static const int rank[4] = {2, 1, 0, 3}; /* block-start, inline-end, block-end, inline-start */
  GLAY_TableBorder x = {a->width, a->style}, y = {b->width, b->style};
  int by = compare(&x, &y);
  if (by) {
    return by > 0;
  }
  if (a->origin != b->origin) {
    return a->origin < b->origin;
  }
  return a->index != b->index ? a->index < b->index : rank[a->side] < rank[b->side];
}

/* A piece of the column run `owner` is done. */
static GLAY_Result push_column(Work * w, const Edge * e, uint32_t owner) {
  GLAY_Result r = push(w, &w->column_edges, e, w->row_edges.count);
  if (r == GLAY_OK && w->column_edges.room != w->owner_room) {
    uint32_t * at = (uint32_t *)w->a->realloc_fn(w->a->ctx, w->owner, w->column_edges.room * sizeof *at);
    if (!at) {
      return out_of_memory(w);
    }
    w->owner = at;
    w->owner_room = w->column_edges.room;
  }
  if (r == GLAY_OK) {
    w->owner[w->column_edges.count - 1] = owner;
  }
  return r;
}

/* Whether neither of two borders wins a crossing: they are of one box, as wide and of one style. */
static bool tie(const Edge * a, const Edge * b) {
  const GLAY_TableBorder x = {a->width, a->style}, y = {b->width, b->style};
  return a->origin == b->origin && a->index == b->index && !compare(&x, &y);
}

/* The arms on one line at a crossing, which reaches `before` and `after` of the point. `won`: the crossing is of the border
   `winner` on this line, which `first_wins` says is the first; else it is of one on the other, and both give way. */
typedef struct Arms {
  Edge * first, * second; /* NULL: none. The same: one run that goes on through the point */
  GLAY_Unit before, after;
  const Edge * winner;
  bool won, first_wins;
} Arms;

/* Where the first ends and the second begins. For one run, `*piece` is set to what of it is before the point and the run goes on
   with the rest: the caller has the piece put where it belongs. */
static bool part_arms(const Arms * m, uint32_t at, Edge * piece) {
  const GLAY_Unit width = glay_unit_add(m->before, m->after, NULL);
  const GLAY_Unit beyond = m->after, short_of = glay_unit_neg(m->before);
  const bool one = m->first && m->first == m->second;
  /* (The winner is read before it is changed.) */
  const bool first_ties = m->first && tie(m->first, m->winner), second_ties = m->second && tie(m->second, m->winner);
  Edge * first = m->first, * second = m->second;
  if (one) {
    *piece = *first;
    piece->to = at;
    first = piece;
    second->from = at;
  }
  if (first) {
    const bool has = m->won && m->first_wins;
    first->to_offset = has ? beyond : short_of;
    first->to_lap = !has && first_ties ? width : glay_unit_zero();
  }
  if (second) {
    const bool has = m->won && !m->first_wins;
    second->from_offset = has ? short_of : beyond;
    second->from_lap = !has && second_ties ? width : glay_unit_zero();
  }
  return one;
}

/* What the four borders that meet at a crossing, those that are not NULL, have of it. */
static void meet(Edge * left, Edge * right, Edge * up, Edge * down, Edge * winner, Arms * lying, Arms * upright) {
  const GLAY_Unit tall = glay_unit_max_of(left ? left->width : glay_unit_zero(), right ? right->width : glay_unit_zero());
  const GLAY_Unit wide = glay_unit_max_of(up ? up->width : glay_unit_zero(), down ? down->width : glay_unit_zero());
  const bool left_wins = !paints(right, left), up_wins = !paints(down, up);
  const bool row_wins = !paints(up_wins ? up : down, left_wins ? left : right);
  *winner = row_wins ? *(left_wins ? left : right) : *(up_wins ? up : down);
  *lying = (Arms){left, right, glay__table_half_before(wide), half_after(wide), winner, row_wins, left_wins};
  *upright = (Arms){up, down, glay__table_half_before(tall), half_after(tall), winner, !row_wins, up_wins};
}

void glay__table_meet(GLAY_TableEdge * left, GLAY_TableEdge * right, GLAY_TableEdge * up, GLAY_TableEdge * down) {
  Edge winner, none;
  Arms lying, upright;
  if (!left && !right && !up && !down) {
    return;
  }
  meet(left, right, up, down, &winner, &lying, &upright);
  part_arms(&lying, 0, &none);
  part_arms(&upright, 0, &none);
}

/* Where the row run `row` meets a column run at `x`. `next` is the row run after it if that goes on from there. */
static GLAY_Result cross(Work * w, Edge * row, Edge * next, uint32_t x, uint32_t up_run, uint32_t down_run) {
  Edge * left = x > row->from ? row : NULL, * right = x < row->to ? row : next;
  Edge * up = up_run == GLAY_TABLE_NONE ? NULL : &w->column_runs.at[up_run];
  Edge * down = down_run == GLAY_TABLE_NONE ? NULL : &w->column_runs.at[down_run];
  Edge winner;
  Arms lying, upright;
  meet(left, right, up, down, &winner, &lying, &upright);
  Edge piece;
  GLAY_Result r = GLAY_OK;
  if (part_arms(&upright, row->line, &piece)) {
    r = push_column(w, &piece, up_run);
  }
  if (part_arms(&lying, x, &piece) && r == GLAY_OK) {
    r = push(w, &w->row_edges, &piece, w->column_edges.count);
  }
  return r;
}

/* Cut the runs where they cross, into row_edges and column_edges. */
static GLAY_Result cut_runs(Work * w) {
  const uint32_t rows = w->g->rows, columns = w->g->columns;
  Edge * const on_rows = w->row_runs.at, * const on_columns = w->column_runs.at;
  const size_t count = w->column_runs.count;
  /* The column runs by where they begin; and of each column line, the last to have begun, and the one before that. */
  uint32_t * first = (uint32_t *)take(w, (size_t)rows + 2, sizeof *first);
  uint32_t * order = (uint32_t *)take(w, count, sizeof *order);
  uint32_t * last = (uint32_t *)take(w, ((size_t)columns + 1) * 2, sizeof *last);
  GLAY_TableSlots active; /* the column lines with a run at a row line, its ends included */
  memset(&active, 0, sizeof active);
  active.allocator = w->a;
  GLAY_Result r = GLAY_OK;
  if (!first || !order || !last || !glay__table_slots_reach(&active, columns + 1)) {
    r = out_of_memory(w);
  }
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    first[on_columns[i].from + 1]++;
  }
  for (uint32_t y = 0; r == GLAY_OK && y <= rows; y++) {
    first[y + 1] += first[y];
  }
  for (size_t i = 0; r == GLAY_OK && i < count; i++) {
    order[first[on_columns[i].from]++] = (uint32_t)i;
  }
  size_t begun = 0, i = 0;
  for (uint32_t y = 0; r == GLAY_OK && y <= rows; y++) {
    for (; begun < first[y]; begun++) { /* `first` has moved on to the end of each */
      const Edge * e = &on_columns[order[begun]];
      last[2 * (size_t)e->line + 1] = last[2 * (size_t)e->line];
      last[2 * (size_t)e->line] = order[begun] + 1;
      glay__table_slots_cover(&active, e->line, e->line + 1, e->to + 1);
    }
    for (; r == GLAY_OK && i < w->row_runs.count && on_rows[i].line == y; i++) {
      Edge * e = &on_rows[i];
      const uint32_t end = e->to;
      Edge * next = i + 1 < w->row_runs.count && e[1].line == y && e[1].from == end ? &e[1] : NULL;
      /* The run before has seen to the point they share. */
      uint32_t x = e->from + (i && e[-1].line == y && e[-1].to == e->from);
      while (r == GLAY_OK && (x = glay__table_slots_covered_from(&active, x, y)) <= end) {
        /* The run numbers are one more than they are, so that 0 is none. */
        uint32_t down = last[2 * (size_t)x] - 1, up = down;
        if (on_columns[down].from == y) {
          up = last[2 * (size_t)x + 1] - 1;
          up = up != GLAY_TABLE_NONE && on_columns[up].to == y ? up : GLAY_TABLE_NONE;
        }
        else if (on_columns[down].to == y) {
          down = GLAY_TABLE_NONE;
        }
        r = cross(w, e, next, x, up, down);
        x++;
      }
      if (r == GLAY_OK) {
        r = push(w, &w->row_edges, e, w->column_edges.count);
      }
    }
  }
  for (size_t k = 0; r == GLAY_OK && k < count; k++) {
    r = push_column(w, &on_columns[k], (uint32_t)k);
  }
  w->steps += active.steps + count + rows + columns;
  glay__table_slots_free(&active);
  drop(w->a, first);
  drop(w->a, order);
  drop(w->a, last);
  return r;
}

/* All pieces into one array: those of the row lines are in order; those of a column run came in order, but between
   others'. */
static GLAY_Result gather(Work * w, GLAY_TableCollapsed * out) {
  const size_t rows = w->row_edges.count, columns = w->column_edges.count, runs = w->column_runs.count;
  size_t * first = (size_t *)take(w, runs + 1, sizeof *first);
  out->edges = (Edge *)take(w, rows + columns, sizeof *out->edges);
  if (!first || !out->edges) {
    drop(w->a, first);
    return out_of_memory(w);
  }
  if (rows) {
    memcpy(out->edges, w->row_edges.at, rows * sizeof *out->edges);
  }
  for (size_t i = 0; i < columns; i++) {
    first[w->owner[i] + 1]++;
  }
  for (size_t k = 0; k < runs; k++) {
    first[k + 1] += first[k];
  }
  for (size_t i = 0; i < columns; i++) {
    out->edges[rows + first[w->owner[i]]++] = w->column_edges.at[i];
  }
  drop(w->a, first);
  out->row_edges = rows;
  out->edge_count = rows + columns;
  return GLAY_OK;
}

GLAY_Result glay__table_collapse(const GLAY_Allocator * allocator, const GLAY_TableBorderInput * in,
    GLAY_TableCollapsed * out, size_t * steps, GLAY_Error * error) {
  Work w;
  memset(&w, 0, sizeof w);
  w.a = allocator ? allocator : glay_allocator_default();
  w.in = in;
  w.g = in->grid;
  w.error = error;
  GLAY_TableCollapsed c;
  memset(&c, 0, sizeof c);
  c.cells = w.cells = (GLAY_TableUsedBorders *)take(&w, w.g->cells, sizeof *w.cells);
  GLAY_Result r = c.cells ? GLAY_OK : out_of_memory(&w);
  if (r == GLAY_OK && w.g->rows && w.g->columns) {
    r = find_runs(&w);
    if (r == GLAY_OK) {
      r = cut_runs(&w);
    }
  }
  if (r == GLAY_OK) {
    r = gather(&w, &c);
  }
  /* The start sides of a cell come after their lines and its end sides before; the table's are the other way round. */
  for (size_t i = 0; r == GLAY_OK && i < w.g->cells; i++) {
    GLAY_Unit * width = c.cells[i].width;
    width[GLAY_TABLE_BLOCK_START] = half_after(width[GLAY_TABLE_BLOCK_START]);
    width[GLAY_TABLE_INLINE_START] = half_after(width[GLAY_TABLE_INLINE_START]);
    width[GLAY_TABLE_BLOCK_END] = glay__table_half_before(width[GLAY_TABLE_BLOCK_END]);
    width[GLAY_TABLE_INLINE_END] = glay__table_half_before(width[GLAY_TABLE_INLINE_END]);
  }
  c.table.width[GLAY_TABLE_BLOCK_START] = glay__table_half_before(w.outer[GLAY_TABLE_BLOCK_START]);
  c.table.width[GLAY_TABLE_INLINE_START] = glay__table_half_before(w.outer[GLAY_TABLE_INLINE_START]);
  c.table.width[GLAY_TABLE_BLOCK_END] = half_after(w.outer[GLAY_TABLE_BLOCK_END]);
  c.table.width[GLAY_TABLE_INLINE_END] = half_after(w.outer[GLAY_TABLE_INLINE_END]);
  if (steps) {
    *steps += w.steps;
  }
  drop(w.a, w.row_runs.at);
  drop(w.a, w.column_runs.at);
  drop(w.a, w.row_edges.at);
  drop(w.a, w.column_edges.at);
  drop(w.a, w.owner);
  if (r != GLAY_OK) {
    glay__table_collapsed_free(w.a, &c);
    return r;
  }
  *out = c;
  return GLAY_OK;
}

void glay__table_collapsed_free(const GLAY_Allocator * allocator, GLAY_TableCollapsed * collapsed) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  drop(a, collapsed->cells);
  drop(a, collapsed->edges);
  memset(collapsed, 0, sizeof *collapsed);
}
