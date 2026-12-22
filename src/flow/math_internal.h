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
 * Formulas as their files share them (design.md section 20): what box generation makes of MathML's elements (gen_math.c)
 * and the modes that lay the boxes out, over the arithmetic of src/math/, which sees no box. What a box is in its formula
 * is kept on the box (GLAY_BoxMath, box_math.h).
 */

#ifndef GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H
#define GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "../core/box_math.h"
#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The modes of the boxes of a formula. A layout context holds one of these. */
typedef struct GLAY_MathModes {
  GLAY_BlockModeData data; ///< What the modes point to: the properties, inline layout's data and the document's quirks.
  GLAY_Mode row;           ///< `math`, the grouping elements and an anonymous `mrow` box (math.c).
  GLAY_Mode token;         ///< `mi`, `mn`, `ms` and `mtext` (math_token.c).
  GLAY_Mode op;            ///< `mo` (math_operator.c).
  GLAY_Mode space;         ///< `mspace` and `mpadded` (math_fraction.c).
  GLAY_Mode fraction;      ///< `mfrac` (math_fraction.c).
  GLAY_Mode radical;       ///< `msqrt` and `mroot` (math_radical.c).
  GLAY_Mode scripts;       ///< The scripted elements (math_scripts.c).
  GLAY_Mode table;         ///< `mtable`: a table placed on the math axis (math_table.c).
} GLAY_MathModes;

/** Set the modes up. `base` is the data of an independent block box of the context; `modes` must not move afterwards. */
void glay__math_modes_init(GLAY_MathModes * modes, const GLAY_BlockModeData * base);

/** @name The modes' steps
 *  @{ */
GLAY_Result glay__math_token_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_operator_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_space_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_fraction_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_radical_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_scripts_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
GLAY_Result glay__math_table_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
/** @} */

/** What an element of the MathML namespace is laid out as. An unknown one is a row, as are `math` and the grouping
    elements (MathML Core, "Unknown elements"). */
GLAY_MathElement glay__math_element(const char * name);

/** Whether the style's `math-style` is `compact`; `normal` is what a formula set by itself has. */
bool glay__math_style_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** Whether its `math-shift` is `compact`: superscripts are raised less. */
bool glay__math_shift_compact(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FLOW_MATH_INTERNAL_H
