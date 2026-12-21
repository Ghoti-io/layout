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
 * The arithmetic of `msub`, `msup`, `msubsup` and `mmultiscripts` (MathML Core, "Subscripts and Superscripts" and
 * "Prescripts and Tensor Indices"): the sizes of the children in, the size of the math content and the places of the
 * children out. Nothing here allocates, and nothing fails.
 *
 * Boxes and coordinates are as row_internal.h says: a child is its margin box, and an inline offset is from the inline-start
 * edge of the math content, whatever `direction` is (glay__math_from_left() asks for that).
 *
 * The ink ascent and descent of the result are its ascent and descent ("in other cases, they just match normal ascent and
 * descent"), and it has neither an italic correction nor a top accent attachment, since the text gives it none.
 *
 * Sums are made in 64 bits and saturate once, where they leave: `clamped` is OR-ed into then, as in unit.h. An inline size
 * is what the text's formula gives, and so is negative where negative margins or a damaged font make it so.
 *
 * For a min-content or a max-content inline size the text uses the formulas of layout with the children's min-content or
 * max-content sizes in them. So it does here: pass those as `inline_size`, and read only the result's.
 *
 *     glay__math_sub_sup(&base, &sub, NULL, &constants, false, &out, &clamped);    // msub
 *
 *     glay__math_multi_begin(&m, &base, &constants, compact);                      // mmultiscripts
 *     for each pair, in the order of the children: glay__math_multi_measure(&m, is_prescript, &sub, &sup);
 *     glay__math_multi_end(&m, &out, &clamped);
 *     for each pair, in the order of the children:
 *       glay__math_multi_place(&m, is_prescript, &sub, &sup, &sub_place, &sup_place, &clamped);
 */

#ifndef GHOTI_IO_GLAY_MATH_SCRIPTS_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_SCRIPTS_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "font_internal.h"
#include "row_internal.h"

#include <stdbool.h>
#include <stdint.h>

/** The first child, and what a script asks of it. */
typedef struct GLAY_MathScriptBase {
  GLAY_MathBox box;
  bool large_op; ///< It is an embellished operator with the `largeop` property.
} GLAY_MathScriptBase;

/** The math content of a scripted element. The place of a script that the element does not have is 0. */
typedef struct GLAY_MathScripts {
  GLAY_MathBox box;
  GLAY_MathPlace base;  ///< Also that of the `mprescripts` box.
  GLAY_MathPlace sub;   ///< Its rise is -SubShift. For `mmultiscripts` that alone, which every subscript has.
  GLAY_MathPlace super; ///< Its rise is SuperShift. The same.
} GLAY_MathScripts;

/** An `mmultiscripts` in the making: constant in size, however many scripts there are. Its members are scripts.c's. */
typedef struct GLAY_MathMulti {
  const GLAY_MathConstants * c;
  GLAY_MathScriptBase base;
  bool compact;
  bool has_sub, has_super, has_post;
  int64_t sub_shift, super_shift;                               ///< The greatest of any pair.
  int64_t sub_ascent, sub_descent, super_ascent, super_descent; ///< The greatest of any script.
  int64_t before;  ///< What the prescripts take, before the base.
  int64_t after;   ///< What the postscripts measured so far take, from the base's inline-end edge.
  int64_t extent;  ///< How far any postscript reaches past that edge, with the space after it.
  int64_t pre_at;  ///< Where the next prescript pair is placed.
  int64_t post_at; ///< Where the next postscript pair is placed, from the base's inline-end edge.
} GLAY_MathMulti;

/**
 * Lay out one base with a subscript, a superscript or both: `msub` (`super` NULL), `msup` (`sub` NULL) or `msubsup`.
 * `compact` is the element's own computed `math-shift: compact`.
 */
void glay__math_sub_sup(const GLAY_MathScriptBase * base, const GLAY_MathBox * sub, const GLAY_MathBox * super,
    const GLAY_MathConstants * c, bool compact, GLAY_MathScripts * out, bool * clamped);

/** Begin an `mmultiscripts` element. `c` must outlive `m`. */
void glay__math_multi_begin(GLAY_MathMulti * m, const GLAY_MathScriptBase * base, const GLAY_MathConstants * c, bool compact);

/**
 * Take in one subscript/superscript pair: the prescripts in the order of the children, and the postscripts in theirs; the
 * two lists may be mixed. The order counts, since a script may reach further than the pairs after it.
 */
void glay__math_multi_measure(
    GLAY_MathMulti * m, bool prescript, const GLAY_MathBox * sub, const GLAY_MathBox * super);

/** The math content, once every pair is measured. */
void glay__math_multi_end(const GLAY_MathMulti * m, GLAY_MathScripts * out, bool * clamped);

/**
 * The places of the next pair, once every pair is measured, in the order in which they were. The boxes are those
 * given to glay__math_multi_measure().
 */
void glay__math_multi_place(GLAY_MathMulti * m, bool prescript, const GLAY_MathBox * sub, const GLAY_MathBox * super,
    GLAY_MathPlace * sub_place, GLAY_MathPlace * super_place, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_SCRIPTS_INTERNAL_H
