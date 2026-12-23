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
 * Stacks of elementary math (stack_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "stack_internal.h"

#include <string.h>

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static bool is_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static bool same(const char * value, size_t length, const char * name) {
  size_t i = 0;
  for (; i < length && name[i]; i++) {
    const char c = value[i] >= 'A' && value[i] <= 'Z' ? (char)(value[i] - 'A' + 'a') : value[i];
    if (c != name[i]) {
      return false;
    }
  }
  return i == length && !name[i];
}

size_t glay__math_named(const char * value, size_t length, const char * const * names, size_t count) {
  size_t i = 0;
  while (length && is_space(value[0])) {
    value++;
    length--;
  }
  while (length && is_space(value[length - 1])) {
    length--;
  }
  while (i < count && !same(value, length, names[i])) {
    i++;
  }
  return i;
}

static int32_t held(int64_t v) {
  return v > GLAY_MATH_STACK_MAX_SHIFT ? GLAY_MATH_STACK_MAX_SHIFT : v < -GLAY_MATH_STACK_MAX_SHIFT ? -GLAY_MATH_STACK_MAX_SHIFT : (int32_t)v;
}

/* An integer from `value` on, held to `most` either way; `*used` 0 for none. */
static int64_t integer(const char * value, size_t length, int64_t most, size_t * used) {
  size_t i = 0;
  int64_t v = 0;
  bool negative = false, any = false;
  if (length && (value[0] == '-' || value[0] == '+')) {
    negative = value[0] == '-';
    i++;
  }
  for (; i < length && value[i] >= '0' && value[i] <= '9'; i++) {
    any = true;
    v = v * 10 + (value[i] - '0');
    v = v > most ? most : v;
  }
  *used = any ? i : 0;
  return !any ? 0 : negative ? -v : v;
}

int32_t glay__math_stack_integer(const char * value, size_t length) {
  size_t used;
  int64_t v;
  while (length && is_space(value[0])) {
    value++;
    length--;
  }
  while (length && is_space(value[length - 1])) {
    length--;
  }
  v = integer(value, length, GLAY_MATH_STACK_MAX_SHIFT, &used);
  return used == length ? (int32_t)v : 0;
}

int32_t glay__math_stack_position(int32_t base, int32_t shift, size_t index, int32_t own) {
  /* (More steps than this are past the bound from anywhere in it.) */
  const int64_t steps = index > 2 * GLAY_MATH_STACK_MAX_SHIFT ? 2 * GLAY_MATH_STACK_MAX_SHIFT : (int64_t)index;
  return held((int64_t)held((int64_t)base + shift * steps) + own);
}

bool glay__math_stack_align(const char * value, size_t length, GLAY_MathStackAlign * out) {
  static const char * const names[] = {"decimalpoint", "left", "center", "right"};
  const size_t i = glay__math_named(value, length, names, 4);
  if (i < 4) {
    *out = (GLAY_MathStackAlign)i;
  }
  return i < 4;
}

bool glay__math_stack_side(const char * value, size_t length, GLAY_MathStackSide * out) {
  static const char * const names[] = {"right", "left", "center"};
  const size_t i = glay__math_named(value, length, names, 3);
  if (i < 3) {
    *out = (GLAY_MathStackSide)i;
  }
  return i < 3;
}

bool glay__math_carry_place(const char * value, size_t length, GLAY_MathCarryPlace * out) {
  static const char * const names[] = {"n", "ne", "e", "se", "s", "sw", "w", "nw"};
  const size_t i = glay__math_named(value, length, names, 8);
  if (i < 8) {
    *out = (GLAY_MathCarryPlace)i;
  }
  return i < 8;
}

int glay__math_stack_spacing(const char * value, size_t length) {
  static const char * const names[] = {"tight", "medium", "loose"};
  const size_t i = glay__math_named(value, length, names, 3);
  return i < 3 ? (int)i * GLAY_MATH_STACK_SPACING_MEDIUM : -1;
}

int glay__math_line_weight(const char * value, size_t length) {
  static const char * const names[] = {"thin", "medium", "thick"};
  const size_t i = glay__math_named(value, length, names, 3);
  return i < 3 ? (int)i - 1 : 0;
}

GLAY_MathNotations glay__math_crossout(const char * value, size_t length) {
  return glay__math_notations(value, length) & (GLAY_MATH_NOTATION_UPDIAGONALSTRIKE | GLAY_MATH_NOTATION_DOWNDIAGONALSTRIKE |
                                                   GLAY_MATH_NOTATION_VERTICALSTRIKE | GLAY_MATH_NOTATION_HORIZONTALSTRIKE);
}

/* ---- the baseline ---- */

GLAY_MathStackBaseline glay__math_stack_baseline(const char * value, size_t length) {
  static const char * const names[] = {"baseline", "axis", "top", "bottom", "center"};
  GLAY_MathStackBaseline b = {GLAY_MATH_STACK_BASELINE, 0};
  size_t from = 0, to, used, i;
  while (from < length && is_space(value[from])) {
    from++;
  }
  for (to = from; to < length && ((value[to] >= 'a' && value[to] <= 'z') || (value[to] >= 'A' && value[to] <= 'Z')); to++) {
  }
  i = glay__math_named(value + from, to - from, names, 5);
  if (i == 5) {
    return b;
  }
  while (to < length && is_space(value[to])) {
    to++;
  }
  while (length > to && is_space(value[length - 1])) {
    length--;
  }
  b.kind = (GLAY_MathStackEdge)i;
  b.row = integer(value + to, length - to, INT32_MAX, &used);
  if (used != length - to) {
    b.row = 0; /* "When the value of rownumber is out of range or not an integer, it is ignored" */
  }
  return b;
}

GLAY_Unit glay__math_stack_baseline_of(GLAY_MathStackBaseline b, const GLAY_MathStackRow * rows, size_t count, size_t own_line, GLAY_Unit height,
    GLAY_Unit axis, bool * clamped) {
  const int64_t n = (int64_t)count - (own_line < count);
  const int64_t at = b.row < 0 ? n + b.row : b.row - 1;
  const bool whole = b.row == 0 || at < 0 || at >= n;
  const GLAY_MathStackRow * row = whole ? NULL : &rows[at + (own_line < count && (size_t)at >= own_line)];
  const int64_t top = row ? raw(row->top) : 0, bottom = row ? raw(row->bottom) : raw(height);
  const int64_t middle = top + (bottom - top) / 2;
  switch (b.kind) {
  case GLAY_MATH_STACK_TOP: return glay_unit_from_raw(top, clamped);
  case GLAY_MATH_STACK_BOTTOM: return glay_unit_from_raw(bottom, clamped);
  case GLAY_MATH_STACK_AXIS: return row ? row->baseline : glay_unit_from_raw(middle + raw(axis), clamped);
  case GLAY_MATH_STACK_BASELINE: return row ? row->baseline : glay_unit_from_raw(middle, clamped);
  case GLAY_MATH_STACK_CENTER: break;
  }
  return glay_unit_from_raw(middle, clamped);
}

/* ---- columns ---- */

void glay__math_stack_columns(GLAY_MathStackAlign align, GLAY_MathStackRow * rows, size_t count, int64_t * from, int64_t * to) {
  bool any = false;
  *from = *to = 0;
  for (size_t i = 0; i < count; i++) {
    GLAY_MathStackRow * r = &rows[i];
    const int64_t n = (int64_t)r->count, p = r->position, pads = p < 0 ? -p : p;
    r->column = r->from = r->to = 0;
    if (r->kind == GLAY_MATH_STACK_LINE && !r->count) {
      continue; /* "in which case position and stackalign have no effect" */
    }
    /* "as if the requisite number of empty columns were added on the appropriate side" */
    switch (align) {
    case GLAY_MATH_STACK_ALIGN_LEFT: break;
    case GLAY_MATH_STACK_ALIGN_CENTER: r->from = -((n + pads) / 2); break;
    case GLAY_MATH_STACK_ALIGN_RIGHT: r->from = -(n + pads); break;
    case GLAY_MATH_STACK_ALIGN_DECIMALPOINT: r->from = -(int64_t)(r->kind == GLAY_MATH_STACK_LINE ? r->count : r->point) - (p > 0 ? p : 0); break;
    }
    r->to = r->from + n + pads;
    r->column = r->from + (p < 0 ? pads : 0);
    *from = any && *from < r->from ? *from : r->from;
    *to = any && *to > r->to ? *to : r->to;
    any = true;
  }
}

size_t glay__math_stack_cell_at(const GLAY_MathStackRow * row, int64_t column) {
  return row->kind == GLAY_MATH_STACK_LINE || column < row->column || column - row->column >= (int64_t)row->count
      ? SIZE_MAX
      : row->first + (size_t)(column - row->column);
}

/* How far a cell reaches past the left and the right of a column `width` wide. */
static void reach(const GLAY_MathStackSpaces * s, const GLAY_MathStackCell * c, bool carry, GLAY_Unit width, int64_t * left, int64_t * right) {
  const int64_t more = raw(c->width) - raw(width);
  *left = *right = 0;
  if (carry && c->at != GLAY_MATH_CARRY_N && c->at != GLAY_MATH_CARRY_S) {
    *(c->at >= GLAY_MATH_CARRY_SW ? left : right) = raw(c->width);
  }
  else if (more > 0) {
    *left = s->side == GLAY_MATH_STACK_SIDE_RIGHT ? more : s->side == GLAY_MATH_STACK_SIDE_LEFT ? 0 : more / 2;
    *right = more - *left;
  }
}

static bool beside(const GLAY_MathStackCell * c) {
  return c->at != GLAY_MATH_CARRY_N && c->at != GLAY_MATH_CARRY_S;
}

/* What the carries of a row need between two columns so that none is over another, or over a digit it is beside. */
static int64_t needed(const GLAY_MathStackSpaces * s, const GLAY_MathStackRow * r, const GLAY_MathStackCell * cells, int64_t from,
    const GLAY_Unit * widths) {
  int64_t most = 0, before = 0;
  bool before_beside = false, before_empty = true;
  for (size_t i = 0; i <= r->count; i++) {
    const GLAY_MathStackCell * c = i < r->count ? &cells[r->first + i] : NULL;
    const bool empty = !c || c->empty;
    int64_t left = 0, right = 0, sum;
    if (!empty) {
      reach(s, c, true, widths[r->column + (int64_t)i - from], &left, &right);
    }
    /* A carry over its row may lie over a column that has none. */
    sum = (before_beside || !empty ? before : 0) + (!empty && (beside(c) || !before_empty) ? left : 0);
    most = sum > most ? sum : most;
    before = right;
    before_beside = !empty && beside(c);
    before_empty = empty;
  }
  return most;
}

/* ---- rows ---- */

static void wider(GLAY_Unit * to, GLAY_Unit by) {
  *to = glay_unit_max_of(*to, by);
}

/* What the cells of `r` that are at `n` (`south`: `s`) have over and under their baseline; false for none. */
static bool band(const GLAY_MathStackRow * r, const GLAY_MathStackCell * cells, bool all, bool south, GLAY_Unit * over, GLAY_Unit * under) {
  bool any = false;
  for (size_t i = r->first; i < r->first + r->count; i++) {
    if (!cells[i].empty && (all || cells[i].at == (south ? GLAY_MATH_CARRY_S : GLAY_MATH_CARRY_N))) {
      *over = any ? glay_unit_max_of(*over, cells[i].over) : cells[i].over;
      *under = any ? glay_unit_max_of(*under, cells[i].under) : cells[i].under;
      any = true;
    }
  }
  return any;
}

/* The baseline of `r` and its cells `down` from that of what it annotates; `all`: whatever their place. */
static void set_rises(GLAY_MathStackRow * r, GLAY_MathStackCell * cells, bool all, GLAY_MathCarryPlace at, GLAY_Unit down) {
  for (size_t i = r->first; i < r->first + r->count; i++) {
    if (all || cells[i].at == at) {
      cells[i].y = down;
    }
  }
}

/* Carries `r` about a row that has `*over` and `*under`: the row's height grows by them. `nearest`: they are right before it; those
   over other carries are over them whatever their place. `holds`: other carries are over these. */
static void annotate(const GLAY_MathStackSpaces * s, GLAY_MathStackRow * r, GLAY_MathStackCell * cells, bool nearest, bool holds,
    GLAY_Unit * over, GLAY_Unit * under, bool * clamped) {
  GLAY_Unit o = glay_unit_zero(), u = glay_unit_zero();
  bool any;
  if (nearest) {
    for (size_t i = r->first; i < r->first + r->count; i++) {
      GLAY_MathStackCell * c = &cells[i];
      const bool up = c->at == GLAY_MATH_CARRY_NE || c->at == GLAY_MATH_CARRY_NW, down = c->at == GLAY_MATH_CARRY_SE || c->at == GLAY_MATH_CARRY_SW;
      if (beside(c)) {
        c->y = up ? glay_unit_neg(s->raise) : down ? s->lower : glay_unit_zero();
        if (!c->empty) {
          wider(over, glay_unit_sub(c->over, c->y, clamped));
          wider(under, glay_unit_add(c->under, c->y, clamped));
        }
      }
    }
  }
  any = band(r, cells, !nearest, false, &o, &u);
  if (holds) {
    /* "the second row, even if it does not draw, visually uses some (undefined by this specification) amount of space" */
    o = any ? glay_unit_max_of(o, r->over) : r->over;
    u = any ? glay_unit_max_of(u, r->under) : r->under;
    any = true;
  }
  r->baseline = r->top = r->bottom = glay_unit_neg(*over);
  if (any) {
    r->bottom = glay_unit_sub(glay_unit_neg(*over), s->carry_over, clamped);
    r->baseline = glay_unit_sub(r->bottom, u, clamped);
    r->top = glay_unit_sub(r->baseline, o, clamped);
    *over = glay_unit_max_of(*over, glay_unit_neg(r->top));
  }
  set_rises(r, cells, !nearest, GLAY_MATH_CARRY_N, r->baseline);
  if (nearest) {
    GLAY_Unit y = *under;
    o = u = glay_unit_zero();
    if (band(r, cells, false, true, &o, &u)) {
      y = glay_unit_add(glay_unit_add(*under, s->carry_under, clamped), o, clamped);
      wider(under, glay_unit_add(y, u, clamped));
    }
    set_rises(r, cells, false, GLAY_MATH_CARRY_S, y);
  }
}

static void move(GLAY_MathStackRow * r, GLAY_MathStackCell * cells, GLAY_Unit by, bool * clamped) {
  r->top = glay_unit_add(r->top, by, clamped);
  r->bottom = glay_unit_add(r->bottom, by, clamped);
  r->baseline = glay_unit_add(r->baseline, by, clamped);
  if (r->kind != GLAY_MATH_STACK_LINE) {
    for (size_t i = r->first; i < r->first + r->count; i++) {
      cells[i].y = glay_unit_add(cells[i].y, by, clamped);
    }
  }
}

static void place_rows(const GLAY_MathStackSpaces * s, GLAY_MathStackRow * rows, size_t count, GLAY_MathStackCell * cells, GLAY_Unit * height,
    bool * clamped) {
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit y = zero;
  size_t next;
  for (size_t i = 0; i < count; i = next) {
    size_t target = i;
    GLAY_Unit over, under, o = zero, u = zero;
    while (target < count && rows[target].kind == GLAY_MATH_STACK_CARRIES) {
      target++;
    }
    if (target > i && (target == count || rows[target].kind == GLAY_MATH_STACK_LINE)) {
      target--; /* "It is an error for mscarries to be the last element": a row of its own, as over a line */
    }
    next = target + 1;
    GLAY_MathStackRow * t = &rows[target];
    over = t->over;
    under = t->under;
    t->baseline = zero;
    t->target = SIZE_MAX;
    if (t->kind != GLAY_MATH_STACK_LINE) {
      if (band(t, cells, true, false, &o, &u)) {
        wider(&over, o);
        wider(&under, u);
      }
      set_rises(t, cells, true, GLAY_MATH_CARRY_N, zero);
    }
    t->top = glay_unit_neg(over);
    t->bottom = under;
    for (size_t k = target; k > i; k--) {
      rows[k - 1].target = k;
      annotate(s, &rows[k - 1], cells, k == target && t->kind == GLAY_MATH_STACK_ROW, k - 1 > i, &over, &under, clamped);
    }
    if (i) {
      y = glay_unit_add(y, rows[i - 1].kind == GLAY_MATH_STACK_LINE ? s->line_under : t->kind == GLAY_MATH_STACK_LINE ? s->line_over : s->row, clamped);
    }
    y = glay_unit_add(y, over, clamped);
    for (size_t k = i; k < next; k++) {
      move(&rows[k], cells, y, clamped);
    }
    y = glay_unit_add(y, under, clamped);
  }
  *height = y;
}

void glay__math_stack_line(const GLAY_MathStackRow * line, int64_t from, const GLAY_Unit * widths, const GLAY_Unit * x, GLAY_Unit all,
    GLAY_Unit * at, GLAY_Unit * width, bool * clamped) {
  GLAY_Unit right = all;
  *at = glay_unit_zero();
  if (line->count) {
    const int64_t first = line->column - from, last = first + (int64_t)line->count - 1;
    *at = x[first];
    right = glay_unit_add(x[last], widths[last], clamped);
  }
  *at = glay_unit_sub(*at, line->left, clamped);
  *width = glay_unit_max_of(glay_unit_sub(glay_unit_add(right, line->right, clamped), *at, clamped), glay_unit_zero());
}

void glay__math_stack_place(const GLAY_MathStackSpaces * s, GLAY_MathStackRow * rows, size_t count, GLAY_MathStackCell * cells, int64_t from,
    int64_t to, GLAY_Unit * widths, GLAY_Unit * x, GLAY_Unit * width, GLAY_Unit * height, bool * clamped) {
  const size_t columns = (size_t)(to - from);
  const GLAY_Unit none = glay_unit_from_raw(-1, clamped);
  int64_t more = 0;
  GLAY_Unit at = glay_unit_zero(), gap;
  for (size_t c = 0; c < columns; c++) {
    widths[c] = none;
  }
  for (size_t i = 0; i < count; i++) {
    for (size_t k = 0; rows[i].kind == GLAY_MATH_STACK_ROW && k < rows[i].count; k++) {
      const GLAY_MathStackCell * c = &cells[rows[i].first + k];
      if (!c->empty) {
        wider(&widths[rows[i].column + (int64_t)k - from], glay_unit_max_of(c->width, glay_unit_zero()));
      }
    }
  }
  for (size_t c = 0; c < columns; c++) {
    /* "If there is no character in a column, its width is taken to be the width of a 0" */
    widths[c] = raw(widths[c]) < 0 ? s->zero : widths[c];
  }
  for (size_t i = 0; i < count && !s->fixed; i++) {
    if (rows[i].kind == GLAY_MATH_STACK_CARRIES) {
      const int64_t n = needed(s, &rows[i], cells, from, widths);
      more = n > more ? n : more;
    }
  }
  gap = glay_unit_from_raw(raw(s->column) + more, clamped);
  for (size_t c = 0; c < columns; c++) {
    x[c] = at;
    at = glay_unit_add(at, widths[c], clamped);
    if (c + 1 < columns) {
      at = glay_unit_add(at, gap, clamped);
    }
  }
  *width = at;
  for (size_t i = 0; i < count; i++) {
    for (size_t k = 0; rows[i].kind != GLAY_MATH_STACK_LINE && k < rows[i].count; k++) {
      GLAY_MathStackCell * c = &cells[rows[i].first + k];
      const size_t column = (size_t)(rows[i].column + (int64_t)k - from);
      const bool carry = rows[i].kind == GLAY_MATH_STACK_CARRIES;
      const int64_t room = raw(widths[column]) - raw(c->width);
      const int64_t in = carry && beside(c) ? (c->at >= GLAY_MATH_CARRY_SW ? -(int64_t)raw(c->width) : raw(widths[column]))
          : s->side == GLAY_MATH_STACK_SIDE_RIGHT                                                    ? room
          : s->side == GLAY_MATH_STACK_SIDE_LEFT                                                     ? 0
                                                                                                      : room / 2;
      c->x = glay_unit_from_raw(raw(x[column]) + in, clamped);
    }
  }
  place_rows(s, rows, count, cells, height, clamped);
}
