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
 * @file length.h
 *
 * A computed length or length-percentage from `markup` to a length (design.md §2.1).
 *
 * A computed `<length-percentage>` reaches layout in one of four forms: a length in px,
 * the zero of `<zero>`, a percentage, or a calculation that kept its tree because it
 * mixes a percentage with a length (`calc(50% - 3px)`). Each is resolved here and only
 * here, and always by `markup`'s own arithmetic: a percentage through
 * gmark_css_percentage_resolve() and a calculation through gmark_css_math_resolve(),
 * both of which round the product once. `p / 100 * basis` computed in a `double` misses
 * a 1/64 boundary at the tie, so no other file of this library multiplies by a
 * percentage (`tools/check-percent.sh`). The px value then becomes a length by the rule
 * for a computed length: snapped to 2^-20 px, truncated toward zero to 1/64, saturated.
 *
 * A calculation is range-checked as a top-level calculation is (Values 4, 10.12) against
 * its slot's range before it becomes a length, so `calc(10px - 50%)` in a property that
 * takes no negative value is 0 there, and NaN is 0.
 *
 * A computed length is unscaled: `zoom` (CSS Viewport 1) multiplies it, and the lengths
 * inside a calculation, before it becomes a length. A percentage is not multiplied: it
 * is of a basis that is already a used length ("'zoom' has no effect on <length>
 * property values with computed values that are auto or <percentage>").
 */

#ifndef GHOTI_IO_GLAY_LENGTH_H
#define GHOTI_IO_GLAY_LENGTH_H

#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_value.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a computed value turned out to be. */
typedef enum GLAY_LengthKind {
  GLAY_LENGTH_RESOLVED = 0, ///< A length; the output holds it.
  GLAY_LENGTH_NEEDS_BASIS,  ///< A percentage, alone or in a calculation, and no basis was given: the property's rule for an indefinite basis applies (often `auto`).
  GLAY_LENGTH_NOT_LENGTH    ///< Not a length at all (a keyword such as `auto` or `none`): the caller's to interpret.
} GLAY_LengthKind;

/**
 * @brief Resolve a computed length-percentage against a basis.
 *
 * @param value A computed value, as gmark_css_computed_root() gives it. Not NULL.
 * @param basis The length a percentage is of, or NULL when the basis is indefinite.
 * @param zoom What a computed length is multiplied by: the effective zoom of the element whose value it is
 *   (gmark_css_computed_effective_zoom()) times the device pixel ratio (gmark_css_computed_device_pixel_ratio()) for a
 *   length in device px, as `basis` then is; 1 for none. Positive and finite.
 * @param out Receives the length; written only with ::GLAY_LENGTH_RESOLVED. Not NULL.
 * @param kind Receives what the value was; written on success. Not NULL.
 * @param clamped Set to true when the length saturated; never cleared. NULL is allowed.
 * @param error NULL, or filled on failure.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (a NULL argument, a zoom that is not positive and finite); ::GLAY_ERR_OOM (the
 *   calculation's walk); ::GLAY_ERR_INTERNAL (a computed length in a unit other than px,
 *   or a calculation that still holds something only the cascade could resolve: neither
 *   is a computed value, so `markup` and this library disagree about one).
 */
GLAY_API GLAY_Result glay_length_resolve(const GMARK_CSS_Value * value, const GLAY_Unit * basis,
    double zoom, GLAY_Unit * out, GLAY_LengthKind * kind, bool * clamped, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_LENGTH_H
