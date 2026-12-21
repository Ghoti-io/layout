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
 * The arithmetic of `munder`, `mover` and `munderover` (MathML Core, "Underscripts and Overscripts"): the sizes of the
 * children in, the size of the math content and the places of the children out. Nothing here allocates, and nothing fails.
 *
 * Boxes, offsets, saturation and the sizes for min-content and max-content are as scripts_internal.h says. So are the
 * result's ink ascent and descent, which are its ascent and descent.
 *
 * The children are laid out before this is called, those that stretch along the inline axis included. An element whose base
 * has the `movablelimits` property, under `math-style: compact`, is not laid out here but by glay__math_sub_sup().
 */

#ifndef GHOTI_IO_GLAY_MATH_UNDEROVER_INTERNAL_H
#define GHOTI_IO_GLAY_MATH_UNDEROVER_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "scripts_internal.h"

/** The children of an under/over element. */
typedef struct GLAY_MathUnderOverIn {
  GLAY_MathScriptBase base;
  bool base_stretchy_inline;   ///< An embellished operator with the `stretchy` property and an inline stretch axis.
  const GLAY_MathBox * under;  ///< NULL for `mover`.
  const GLAY_MathBox * over;   ///< NULL for `munder`.
  bool accent_under;           ///< The `accentunder` attribute is `true`.
  bool accent;                 ///< The `accent` attribute is `true`.
  bool has_top_accent;         ///< The overscript's margin box has a top accent attachment.
  GLAY_Unit top_accent;        ///< It, from the inline-start edge of that box; not read unless `has_top_accent`.
} GLAY_MathUnderOverIn;

/** The math content of an under/over element. The place of a script that the element does not have is 0. */
typedef struct GLAY_MathUnderOver {
  GLAY_MathBox box;
  GLAY_MathPlace base;
  GLAY_MathPlace under;
  GLAY_MathPlace over;
} GLAY_MathUnderOver;

/**
 * Lay out `munder` (`over` NULL), `mover` (`under` NULL) or `munderover`.
 *
 * The text halves inline sizes. An offset is the exact one rounded down to a ::GLAY_Unit and the inline size the exact one
 * rounded up, each once, so that a child never reaches past the content by a rounding.
 */
void glay__math_under_over(const GLAY_MathUnderOverIn * in, const GLAY_MathConstants * c, GLAY_MathUnderOver * out, bool * clamped);

#endif // GHOTI_IO_GLAY_MATH_UNDEROVER_INTERNAL_H
