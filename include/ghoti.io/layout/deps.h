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
 * @file deps.h
 *
 * The dependency report: which fields of the constraint space an answer read, and for a
 * size field the interval over which the answer would not change (AL-4's `report`, AL-7's
 * cache key).
 *
 * A mode records each field it reads. A size field read only to compare against a
 * threshold is recorded as an interval ("the available inline size, anywhere at or above
 * 412 px"); any other read of a size is the exact value. An answer is reusable for a new
 * space when every recorded field still holds (glay_deps_admits()).
 *
 * Over-reporting costs a recomputation; under-reporting serves a stale answer, which no
 * later pass finds. So a report is checked against the space it was made for
 * (glay_deps_check(): every interval holds that space's value), the merge of two reports
 * only narrows, and a malformed report admits nothing.
 */

#ifndef GHOTI_IO_GLAY_DEPS_H
#define GHOTI_IO_GLAY_DEPS_H

#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The fields an answer read. Start from glay_deps_init().
 *
 * Bit `f` of `fields` is set when field `f` was read. For a size field, the answer also depends on
 * the size's kind being the same, and, when that kind is definite, on its value lying in
 * `[lo[f], hi[f]]` (inclusive, in raw units).
 */
typedef struct GLAY_Dependencies {
  uint32_t fields;
  GLAY_Unit lo[GLAY_FIELD_SIZE_COUNT];
  GLAY_Unit hi[GLAY_FIELD_SIZE_COUNT];
} GLAY_Dependencies;

/** @brief A report that depends on nothing. */
GLAY_API void glay_deps_init(GLAY_Dependencies * deps);

/**
 * @brief Record that the answer read `field` and depends on its exact value (for a size field, the
 * interval narrows to the single value `at`; for any other field `at` is ignored).
 *
 * @return ::GLAY_OK or ::GLAY_ERR_INVALID for a field outside the enumeration.
 */
GLAY_API GLAY_Result glay_deps_exact(GLAY_Dependencies * deps, GLAY_SpaceField field, GLAY_Unit at);

/**
 * @brief Record that the answer read the size field `field` and holds for a definite value anywhere in
 * `[lo, hi]`. A second record of the same field narrows the interval to the intersection.
 *
 * @return ::GLAY_OK or ::GLAY_ERR_INVALID for a field that is not a size field, or `lo > hi`.
 */
GLAY_API GLAY_Result glay_deps_range(GLAY_Dependencies * deps, GLAY_SpaceField field, GLAY_Unit lo, GLAY_Unit hi);

/** @brief Whether `field` was read. */
GLAY_API bool glay_deps_has(const GLAY_Dependencies * deps, GLAY_SpaceField field);

/** @brief Add `from`'s reads to `into` (both made for the same space): the union of fields, the intersection of intervals. */
GLAY_API void glay_deps_merge(GLAY_Dependencies * into, const GLAY_Dependencies * from);

/**
 * @brief Check a report against the space it was made for: no unknown bits, and every recorded
 * interval holding `key`'s value where that size is definite (so an empty interval, left by two
 * disjoint reads, fails).
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_INTERNAL with `error->field` naming the first field that fails,
 *   because a report that does not hold its own space is a defect of the mode that made it.
 */
GLAY_API GLAY_Result glay_deps_check(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error);

/**
 * @brief Whether an answer made for `key`, reporting `deps`, is the answer for `space` too.
 *
 * Every recorded field must hold: a size field has the same kind as in `key` and, when definite, a
 * value in its interval; any other field is equal to `key`'s. Fields not recorded are not compared.
 * A report that fails glay_deps_check() against `key` admits nothing.
 */
GLAY_API bool glay_deps_admits(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    const GLAY_ConstraintSpace * space);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_DEPS_H
