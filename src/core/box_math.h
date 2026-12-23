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
 * What the box tree keeps of a box of a formula (design.md section 20).
 */

#ifndef GHOTI_IO_GLAY_BOX_MATH_H
#define GHOTI_IO_GLAY_BOX_MATH_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/box.h>

#include "../math/embellish_internal.h"

/** What an element of MathML is laid out as. */
typedef enum GLAY_MathElement {
  GLAY_MATH_ELEMENT_ROW = 0, ///< `math`, a grouping element, an unknown one, or an anonymous `mrow` box.
  GLAY_MATH_ELEMENT_TOKEN,   ///< `mi`, `mn`, `ms`, `mtext`.
  GLAY_MATH_ELEMENT_OPERATOR,
  GLAY_MATH_ELEMENT_SPACE,
  GLAY_MATH_ELEMENT_PADDED,
  GLAY_MATH_ELEMENT_FRACTION,
  GLAY_MATH_ELEMENT_SQRT,
  GLAY_MATH_ELEMENT_ROOT,
  GLAY_MATH_ELEMENT_SUB,
  GLAY_MATH_ELEMENT_SUP,
  GLAY_MATH_ELEMENT_SUBSUP,
  GLAY_MATH_ELEMENT_UNDER,
  GLAY_MATH_ELEMENT_OVER,
  GLAY_MATH_ELEMENT_UNDEROVER,
  GLAY_MATH_ELEMENT_MULTISCRIPTS,
  GLAY_MATH_ELEMENT_ENCLOSE, ///< `menclose`, where the caller asks for it (::GLAY_MATH_EXTENSION_MENCLOSE).
  GLAY_MATH_ELEMENT_TABLE,   ///< `mtable`.
  /** @name Elementary math, where the caller asks for it (::GLAY_MATH_EXTENSION_ELEMENTARY)
   * A part of a stack is laid out by the stack, as a table's rows are by the table, and is anything but a row only there.
   *  @{ */
  GLAY_MATH_ELEMENT_STACK,         ///< `mstack`.
  GLAY_MATH_ELEMENT_LONG_DIVISION, ///< `mlongdiv`.
  GLAY_MATH_ELEMENT_STACK_GROUP,   ///< `msgroup`: the first of the parts.
  GLAY_MATH_ELEMENT_STACK_ROW,     ///< `msrow`.
  GLAY_MATH_ELEMENT_STACK_STYLE,   ///< An `mstyle` in a row, whose children are the row's.
  GLAY_MATH_ELEMENT_STACK_NUMBER,  ///< An `mn` in a row: its children are its digits, each an anonymous token.
  GLAY_MATH_ELEMENT_STACK_CARRIES, ///< `mscarries`.
  GLAY_MATH_ELEMENT_STACK_CARRY,   ///< An `mscarry` in one: its child is an anonymous row.
  GLAY_MATH_ELEMENT_STACK_LINE     ///< `msline`: the last.
  /** @} */
} GLAY_MathElement;

/** What box generation finds of a box of a formula. */
typedef struct GLAY_BoxMath {
  GLAY_MathElement element;
  GLAY_MathBoxKind kind; ///< What the definitions of embellished operators and space-like boxes take it for.
  bool centered;         ///< A `math` element that is `block math`: a formula set by itself, in the middle of its box.
  bool formula;          ///< A `math` element, which spaces its operators even where it is itself an embellished one.
  GLAY_MathEmbellishment embellishment; ///< A core operator in it is a `GLAY_Box`.
  const GLAY_Box * decimal_point; ///< The nearest `mstyle` it is in, or is, that has a `decimalpoint`; NULL without, and where no stack is laid out as one.
  uint8_t children;      ///< Of an `mlongdiv`, while its boxes are made: those of a formula, up to 2.
  bool result_over;      ///< Of an `mlongdiv`: the second is a row of the stack.
} GLAY_BoxMath;

/** Keep a copy of `math` as the box's, before it has a child: the box is laid out by a math mode. ::GLAY_ERR_OOM leaves it as it was. */
GLAY_Result glay__box_set_math(GLAY_Box * box, const GLAY_BoxMath * math, GLAY_Error * error);
/** The box's own record, which a change in the formula updates in place; NULL for a box of no formula. */
GLAY_BoxMath * glay__box_math(const GLAY_Box * box);

#endif // GHOTI_IO_GLAY_BOX_MATH_H
