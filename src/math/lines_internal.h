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
 * @internal
 *
 * Lines of a formula (MathML 4, "Linebreaking of Expressions"): which breaks are taken, where each line goes, and how far apart they
 * are. As row_internal.h, it knows of no box tree, style or fragment, and allocates nothing.
 *
 * A formula laid out on one line is taken apart. Its leaves are the boxes that stay whole, in the order they are read in, each with its
 * place on the one line; between two leaves there may be a break. A line starts where its first leaf does and ends where its last one
 * does, so the space beside an operator that a line starts or ends with goes.
 */

#ifndef GHOTI_IO_GLAY_MATH_LINES_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_LINES_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stddef.h>

/** A place to break at, the better the greater. */
typedef enum GLAY_MathBreakKind {
  GLAY_MATH_BREAK_NONE = 0, ///< No place to break at.
  GLAY_MATH_BREAK_BAD,      ///< Where no other fits.
  GLAY_MATH_BREAK_PLAIN,
  GLAY_MATH_BREAK_GOOD,     ///< Before any that is not.
  GLAY_MATH_BREAK_FORCED
} GLAY_MathBreakKind;

/** A box of the formula that is never broken. */
typedef struct GLAY_MathLeaf {
  GLAY_Unit x;               ///< Its inline-start edge on the one line.
  GLAY_Unit inline_size;
  GLAY_Unit ascent, descent; ///< Read by glay__math_lines_stack() only.
  GLAY_MathBreakKind before; ///< The break between the leaf before and this one. Not read of the first.
  bool repeats;              ///< At that break the leaf before is on both lines.
  bool follows;              ///< The break is made by the leaf before, which ends its line, and not by this one, which starts one.
  GLAY_Unit more;            ///< What the leaf is wider by where a break it makes is taken: at one it shows what it stands for.
} GLAY_MathLeaf;

/** Where a line is set, `indentalign` in the direction of the formula. */
typedef enum GLAY_MathIndentAlign {
  GLAY_MATH_INDENT_AUTO = 0,
  GLAY_MATH_INDENT_START,
  GLAY_MATH_INDENT_CENTER,
  GLAY_MATH_INDENT_END,
  GLAY_MATH_INDENT_LEAF,    ///< It starts where the leaf `leaf` does, which is on a line before.
  GLAY_MATH_INDENT_LEAF_END ///< It ends where that does: the left side of both, right-to-left.
} GLAY_MathIndentAlign;

/** How a line is indented. */
typedef struct GLAY_MathIndent {
  GLAY_MathIndentAlign align;
  size_t leaf;
  GLAY_Unit shift; ///< Towards the inline end.
} GLAY_MathIndent;

/** Which line of a formula it is, which says which attributes indent it. */
typedef enum GLAY_MathLinePlace {
  GLAY_MATH_LINE_FIRST = 0, ///< The only one too.
  GLAY_MATH_LINE_MIDDLE,
  GLAY_MATH_LINE_LAST       ///< The second of two too.
} GLAY_MathLinePlace;

/** Asked of a line that starts at the break before the leaf `at`, or at the start of the formula where that is 0. */
typedef GLAY_Result (*GLAY_MathIndentOf)(void * user, size_t at, GLAY_MathLinePlace place, GLAY_MathIndent * out, GLAY_Error * error);

/** A line: the leaves `first` to `end`, which it does not have. */
typedef struct GLAY_MathLine {
  size_t at;             ///< The break it starts at: `first`, or the leaf after it where that is on both lines.
  size_t first, end;
  GLAY_Unit x;           ///< Where it starts, from the start of the room, or where `grouped` from that of the group.
  bool grouped;          ///< It is set flush with the others that are.
  GLAY_Unit inline_size;
  GLAY_Unit more;        ///< What its first leaf is wider by than on the one line: how much further on the others are.
  GLAY_Unit baseline;    ///< glay__math_lines_stack(): from the line-over edge of the first line.
  GLAY_Unit ascent, descent; ///< The same: of its highest and its lowest leaf.
} GLAY_MathLine;

/** What lines are made in. */
typedef struct GLAY_MathRoom {
  bool bounded;    ///< False: there is room for everything, and only a forced break is taken. `inline_size` is not read.
  bool automatic;  ///< Breaks that are not forced may be taken.
  GLAY_Unit inline_size;
  size_t from;     ///< The break the first of these lines starts at, after others that are not among them; 0: the start of the formula.
} GLAY_MathRoom;

/**
 * Break a formula of `count` leaves into lines, of which there is one at least where there is a leaf from GLAY_MathRoom::from on. `lines` has room for `count` of them.
 *
 * Each line is as long as the room lets it: it ends at the last break that fits, of the best kind that does, and where none fits at the first
 * there is. An indent with which the first piece of a line does not fit is dropped, whatever fits then ("a renderer may ignore the values of
 * these attributes"); in a room without bounds none is. Linear in `count`.
 */
GLAY_Result glay__math_lines_break(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathRoom * room, GLAY_MathIndentOf indent, void * user,
    GLAY_MathLine * lines, size_t * line_count, bool * clamped, GLAY_Error * error);

/** The inline size that holds the lines: that of the group, `*group`, and with it that of every other line and its shift. */
GLAY_Unit glay__math_lines_size(const GLAY_MathLine * lines, size_t count, GLAY_Unit * group, bool * clamped);

/**
 * Stack the lines, `space[i]` between line `i` and the one before (`space[0]` is not read): the ascent of the first and the distance from its
 * baseline to the line-under edge of the last.
 */
void glay__math_lines_stack(const GLAY_MathLeaf * leaves, GLAY_MathLine * lines, size_t count, const GLAY_Unit * space, GLAY_Unit * ascent,
    GLAY_Unit * descent, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_LINES_INTERNAL_H
