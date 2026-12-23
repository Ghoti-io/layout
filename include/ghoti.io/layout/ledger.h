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
 * @file ledger.h
 *
 * The property ledger (design.md §9): every property of markup's pinned CSS, classified by what layout
 * does with it. It is generated from markup's pin and a hand-kept set of rules, and a gate fails when
 * the pin gains a property the rules do not classify, so no property is silently ignored.
 *
 * A property is one of: read by layout (::GLAY_PROPERTY_LAYOUT); passed into layout-inline's style,
 * which decides it (::GLAY_PROPERTY_INLINE); drawing only, layout-paint's (::GLAY_PROPERTY_PAINT);
 * read by neither (::GLAY_PROPERTY_NONE, whose note says whose it is); or a shorthand markup expands
 * (::GLAY_PROPERTY_SHORTHAND). An alias carries its target's entry and names it. A layout or inline
 * entry names the planned steps (design.md §9) that build it, `?` when none does yet, or `out` when it is ruled out of
 * scope (refused by name for good); until it is implemented, a
 * value other than its initial one is refused by name. An implemented entry carries its saturation
 * and rounding classes (design.md §2).
 *
 * The ledger is the denominator of the conformance figures: a refused property stays in it.
 */

#ifndef GHOTI_IO_GLAY_LEDGER_H
#define GHOTI_IO_GLAY_LEDGER_H

#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What layout does with a property. */
typedef enum GLAY_PropertyRole {
  GLAY_PROPERTY_LAYOUT = 1, ///< Layout reads its computed value.
  GLAY_PROPERTY_INLINE,     ///< Layout passes it into layout-inline's style; layout-inline decides it.
  GLAY_PROPERTY_PAINT,      ///< No effect on geometry; layout-paint's.
  GLAY_PROPERTY_NONE,       ///< Neither layout nor painting reads it.
  GLAY_PROPERTY_SHORTHAND   ///< Expanded by markup; its longhands are classified.
} GLAY_PropertyRole;

/** @brief How an implemented property's lengths saturate (design.md §2). Unset until it is implemented. */
typedef enum GLAY_SaturationClass {
  GLAY_SATURATION_UNSET = 0,    ///< Not implemented.
  GLAY_SATURATION_NOT_A_LENGTH, ///< Its value is not a length; nothing saturates.
  GLAY_SATURATION_SATURATE      ///< Its arithmetic saturates and sets the fragment's `clamped` flag; a length read only to measure a timeline (cssom.h) has no fragment to flag.
} GLAY_SaturationClass;

/** @brief The rounding of an implemented property's arithmetic (design.md §2). Unset until it is implemented. */
typedef enum GLAY_RoundingClass {
  GLAY_ROUNDING_UNSET = 0,    ///< Not implemented.
  GLAY_ROUNDING_NOT_A_LENGTH, ///< Its value is not a length.
  GLAY_ROUNDING_ZERO,         ///< Toward zero (::GLAY_ROUND_ZERO).
  GLAY_ROUNDING_UP,           ///< Toward +infinity (::GLAY_ROUND_UP).
  GLAY_ROUNDING_DOWN,         ///< Toward -infinity (::GLAY_ROUND_DOWN).
  GLAY_ROUNDING_NEAREST       ///< To the nearest, a half away from zero (::GLAY_ROUND_NEAREST).
} GLAY_RoundingClass;

/** @brief One property's entry. Every string is static and NUL-terminated. */
typedef struct GLAY_PropertyEntry {
  const char * name;               ///< The property, lower case.
  const char * module;             ///< The pin's module it is defined in (`css-box`).
  GLAY_PropertyRole role;          ///< What layout does with it.
  const char * steps;              ///< The planned steps that build it (`3,6`, or a slice of step 7, `7.F2`), `?` for none yet, `out` for ruled out of scope, `-` for no step.
  const char * paint_steps;        ///< The planned steps at which layout-paint draws it (`5b`, `7.PT2`), `?` or `out` as for `steps`, `-` when layout-paint
                                   ///< does not read it. Set for every paint entry; for a layout or inline entry, its drawing half (opacity: 4, then 5b).
  const char * alias_of;           ///< For an alias, its target; else NULL.
  bool implemented;                ///< Whether layout implements it; false means refused by name.
  bool reads_length;               ///< Whether its grammar reaches `<length>` or `<percentage>` anywhere, inside a function (a gradient) included.
  GLAY_SaturationClass saturation; ///< Set exactly when implemented.
  GLAY_RoundingClass rounding;     ///< Set exactly when implemented.
  const char * note;               ///< Why, where it is not obvious; NULL for none.
} GLAY_PropertyEntry;

/**
 * @brief The number of entries: every property of the pin this library was generated against.
 * @return The count.
 */
GLAY_API size_t glay_property_ledger_count(void);

/**
 * @brief An entry by index, in the byte order of the names.
 * @param index Below glay_property_ledger_count().
 * @return The entry, or NULL for an index out of range.
 */
GLAY_API const GLAY_PropertyEntry * glay_property_ledger_at(size_t index);

/**
 * @brief An entry by name.
 * @param name The property's name, lower case; it need not be NUL-terminated. May be NULL only when
 *   `length` is 0.
 * @param length Its length in bytes.
 * @return The entry, or NULL for a name the pin does not have.
 */
GLAY_API const GLAY_PropertyEntry * glay_property_ledger_find(const char * name, size_t length);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_LEDGER_H
