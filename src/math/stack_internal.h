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
 * The arithmetic of a stack of elementary math (MathML 4, "Stacks of Characters <mstack>"): in which column every cell of a
 * row is, how wide the columns are, and where rows, lines and carries lie.
 *
 * Coordinates. Columns are numbered to the right from the one that aligns the rows, which is 0. An `x` is from the line-left edge
 * of the stack, whatever the direction, as "the columns of an mstack are always processed left-to-right". A `y` is from its
 * line-over edge, down. A cell is its margin box, by its width and what it has over and under its baseline.
 *
 * Nothing here knows of a box, allocates or fails.
 */

#ifndef GHOTI_IO_GLAY_MATH_STACK_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_STACK_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "enclosure_internal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The furthest a row is moved either way, and the longest line, in columns: as many as an HTML table's cell can span. */
#define GLAY_MATH_STACK_MAX_SHIFT 1000

/** `stackalign`. */
typedef enum GLAY_MathStackAlign {
  GLAY_MATH_STACK_ALIGN_DECIMALPOINT = 0,
  GLAY_MATH_STACK_ALIGN_LEFT,
  GLAY_MATH_STACK_ALIGN_CENTER,
  GLAY_MATH_STACK_ALIGN_RIGHT
} GLAY_MathStackAlign;

/** `charalign`: the side of its column a cell is at. */
typedef enum GLAY_MathStackSide {
  GLAY_MATH_STACK_SIDE_RIGHT = 0,
  GLAY_MATH_STACK_SIDE_LEFT,
  GLAY_MATH_STACK_SIDE_CENTER
} GLAY_MathStackSide;

/** `location`, clockwise from the default. */
typedef enum GLAY_MathCarryPlace {
  GLAY_MATH_CARRY_N = 0,
  GLAY_MATH_CARRY_NE,
  GLAY_MATH_CARRY_E,
  GLAY_MATH_CARRY_SE,
  GLAY_MATH_CARRY_S,
  GLAY_MATH_CARRY_SW,
  GLAY_MATH_CARRY_W,
  GLAY_MATH_CARRY_NW
} GLAY_MathCarryPlace;

typedef enum GLAY_MathStackRowKind {
  GLAY_MATH_STACK_ROW = 0, ///< Digits and what else is a column's.
  GLAY_MATH_STACK_CARRIES, ///< `mscarries`: annotations of the row after it.
  GLAY_MATH_STACK_LINE     ///< `msline`, and the rule under a result.
} GLAY_MathStackRowKind;

typedef struct GLAY_MathStackCell {
  GLAY_Unit width, over, under;
  bool empty;             ///< An empty `mrow`, which is no character: the column is as wide as a "0" where all in it are so.
  GLAY_MathCarryPlace at; ///< Read of a cell of `mscarries` alone.
  /** @name Set by glay__math_stack_place()
   *  @{ */
  GLAY_Unit x;
  GLAY_Unit y; ///< Of its baseline.
  /** @} */
} GLAY_MathStackCell;

typedef struct GLAY_MathStackRow {
  GLAY_MathStackRowKind kind;
  int32_t position; ///< Its own and its groups', at most ::GLAY_MATH_STACK_MAX_SHIFT either way.
  size_t first;     ///< Its cells: from here on.
  size_t count;     ///< So many. Of a line, the columns it spans, 0 for all.
  size_t point;     ///< How many of them are before the decimal point.
  GLAY_Unit over;   ///< The least it has over its baseline; of a line, 0.
  GLAY_Unit under;  ///< And under it; of a line, its thickness.
  GLAY_Unit left, right; ///< How far a line reaches past its columns.
  /** @name Set by glay__math_stack_columns()
   *  @{ */
  int64_t column;   ///< Of its first cell.
  int64_t from, to; ///< Its columns, those its position adds with them: `to` is the one after the last.
  /** @} */
  /** @name Set by glay__math_stack_place()
   *  @{ */
  GLAY_Unit top, bottom; ///< Of the row; of carries, of the band over or under the row they annotate, or of nothing.
  GLAY_Unit baseline;    ///< A line's is its top.
  size_t target;         ///< The row that carries annotate; SIZE_MAX for none.
  /** @} */
} GLAY_MathStackRow;

/** The distances the font gives, and the attributes. */
typedef struct GLAY_MathStackSpaces {
  GLAY_MathStackSide side;
  GLAY_Unit column;                 ///< Between columns, before what carries need is added.
  bool fixed;                       ///< It is a length the author gave: nothing is added.
  GLAY_Unit zero;                   ///< The width of a "0".
  GLAY_Unit row;                    ///< Between rows.
  GLAY_Unit line_over, line_under;  ///< Over a line and under it.
  GLAY_Unit carry_over, carry_under; ///< Between a row and the carries over it, or under it.
  GLAY_Unit raise, lower;           ///< Of the carries at its corners.
} GLAY_MathStackSpaces;

/** The index of `value` in `names`, ASCII case-insensitive, white space around it aside; `count` for none. */
size_t glay__math_named(const char * value, size_t length, const char * const * names, size_t count);
/** An integer of an attribute, a `-` or `+` before its digits allowed, as MathML's `integer` has it, held to ::GLAY_MATH_STACK_MAX_SHIFT
    either way; 0 for what is none. */
int32_t glay__math_stack_integer(const char * value, size_t length);
/** The position of child `index` of a group at `base`: held to the same. */
int32_t glay__math_stack_position(int32_t base, int32_t shift, size_t index, int32_t own);

/** @name An attribute's keyword, ASCII case-insensitive; `*out` as it was, and false, for none of them.
 *  @{ */
bool glay__math_stack_align(const char * value, size_t length, GLAY_MathStackAlign * out);
bool glay__math_stack_side(const char * value, size_t length, GLAY_MathStackSide * out);
bool glay__math_carry_place(const char * value, size_t length, GLAY_MathCarryPlace * out);
/** @} */
/** `charspacing`, in eighteenths of an em: "tight" 0, "medium" ::GLAY_MATH_STACK_SPACING_MEDIUM, "loose" twice that; -1 for none
    of them, which may be a length. */
#define GLAY_MATH_STACK_SPACING_MEDIUM 2
int glay__math_stack_spacing(const char * value, size_t length);
/** `mslinethickness`: below 0 for "thin", above for "thick", 0 for "medium" and for what is none of them. */
int glay__math_line_weight(const char * value, size_t length);
/** The strikes a `crossout` names: of ::GLAY_MathNotations, the four that are strikes. */
GLAY_MathNotations glay__math_crossout(const char * value, size_t length);

typedef enum GLAY_MathStackEdge {
  GLAY_MATH_STACK_BASELINE = 0,
  GLAY_MATH_STACK_AXIS,
  GLAY_MATH_STACK_TOP,
  GLAY_MATH_STACK_BOTTOM,
  GLAY_MATH_STACK_CENTER
} GLAY_MathStackEdge;

/** `align` of `mstack`, as `mtable`'s in MathML 4. */
typedef struct GLAY_MathStackBaseline {
  GLAY_MathStackEdge kind;
  int64_t row; ///< From 1, or from -1 at the bottom; 0 for the whole stack.
} GLAY_MathStackBaseline;
GLAY_MathStackBaseline glay__math_stack_baseline(const char * value, size_t length);
/** The `y` that is the baseline of the whole, which is `height` high; `rows` leaves out a line of the stack's own. `axis`: how
    far the axis is over a baseline. */
GLAY_Unit glay__math_stack_baseline_of(GLAY_MathStackBaseline b, const GLAY_MathStackRow * rows, size_t count, size_t own_line, GLAY_Unit height,
    GLAY_Unit axis, bool * clamped);

/** Put the rows in columns. `*from` and `*to`: all the columns there are, `*to` after the last. */
void glay__math_stack_columns(GLAY_MathStackAlign align, GLAY_MathStackRow * rows, size_t count, int64_t * from, int64_t * to);

/**
 * Place everything, once the columns are known. `x` has an entry for every column, and `widths`; `*width` is of the stack,
 * and `*height` its height, no line's overhang and no carry past a column being in them.
 */
void glay__math_stack_place(const GLAY_MathStackSpaces * s, GLAY_MathStackRow * rows, size_t count, GLAY_MathStackCell * cells, int64_t from,
    int64_t to, GLAY_Unit * widths, GLAY_Unit * x, GLAY_Unit * width, GLAY_Unit * height, bool * clamped);

/** The cell of `row` in `column`, or SIZE_MAX. */
size_t glay__math_stack_cell_at(const GLAY_MathStackRow * row, int64_t column);

/** The line-left edge and the width of a line's columns, its overhangs with them. */
void glay__math_stack_line(const GLAY_MathStackRow * line, int64_t from, const GLAY_Unit * widths, const GLAY_Unit * x, GLAY_Unit all,
    GLAY_Unit * at, GLAY_Unit * width, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_STACK_INTERNAL_H
