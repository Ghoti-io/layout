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
 * size field the interval over which the answer would not change (design.md §4: the
 * cache key).
 *
 * Its lengths are in device px, as the space's are.
 *
 * A mode records each field it reads. A size field read only to compare against a
 * threshold is recorded as an interval ("the available inline size, anywhere at or above
 * 412 px"); any other read of a size is the exact value. The room left in a fragmentainer and
 * the floats beside a box can be recorded by the one question asked of them. An answer is reusable for a new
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
 *
 * Bit `f` of `loose`, set only with that of `fields`, says that the answer asked no more of the field than one question:
 * of ::GLAY_FIELD_FRAGMENTAINER whether `room` is left (glay_deps_room()), of ::GLAY_FIELD_EXCLUSIONS whether any
 * reaches the band from `clear_from` to `clear_to` (glay_deps_clear_band()), of ::GLAY_FIELD_LINE_GRID where the box is
 * between two of its lines (glay_deps_whole_lines()).
 */
typedef struct GLAY_Dependencies {
  uint32_t fields;
  uint32_t loose;
  GLAY_Unit lo[GLAY_FIELD_SIZE_COUNT];
  GLAY_Unit hi[GLAY_FIELD_SIZE_COUNT];
  GLAY_Unit room;
  GLAY_Unit clear_from;
  GLAY_Unit clear_to;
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

/**
 * @brief Record that the answer reached no break and holds wherever `needed` is left of the fragmentainer from the box's
 * block start: in a fragmentainer of any size with that much left that stands to pages as the key's does (a page, one
 * inside a page, or neither, no fragmentainer at all being neither) and that has an end if the key's has one.
 *
 * It is for an answer that read nothing else of ::GLAY_ConstraintSpace::fragmentainer. One that did (a forced break or a
 * box spanning the columns in it, whose effect the context's kind decides) records the field exactly, and an exact read
 * stands whichever comes first. A second record keeps the greater room. A box that takes over a child's report adds
 * the child's offset to the child's room first.
 */
GLAY_API void glay_deps_room(GLAY_Dependencies * deps, GLAY_Unit needed);

/**
 * @brief Record that the answer met no exclusion and holds wherever none takes up a position from `from` to before `to`,
 * block offsets from the box's border-box start as the space's `bfc_offset` has it. An empty band asks nothing of the
 * exclusions. ::GLAY_FIELD_BFC_OFFSET is not read by this alone: the box may lie anywhere the band is clear.
 *
 * An exact read of the exclusions stands whichever comes first, and a second band widens the first to hold both. A box
 * that takes over a child's report moves the child's band by the child's offset first.
 */
GLAY_API void glay_deps_clear_band(GLAY_Dependencies * deps, GLAY_Unit from, GLAY_Unit to);

/**
 * @brief Record that the answer holds wherever the box is as far from the line before it of its line grid, in a block formatting
 * context it shares: where ::GLAY_ConstraintSpace::bfc_offset, and the places it is an estimate from unless it is settled, are moved by so
 * many whole lines of the grid.
 *
 * It is for an answer that has no place in the context in it, so none that read the exclusions exactly. An exact read of the field
 * stands whichever comes first.
 */
GLAY_API void glay_deps_whole_lines(GLAY_Dependencies * deps);

/** @brief Whether `field` was read. */
GLAY_API bool glay_deps_has(const GLAY_Dependencies * deps, GLAY_SpaceField field);

/** @brief Add `from`'s reads to `into` (both made for the same space): the union of fields, the intersection of intervals; a field is loose only where neither read it exactly. */
GLAY_API void glay_deps_merge(GLAY_Dependencies * into, const GLAY_Dependencies * from);

/**
 * @brief Check a report against the space it was made for: no unknown bits, and every recorded
 * interval holding `key`'s value where that size is definite (so an empty interval, left by two
 * disjoint reads, fails), and every loose read true of it.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_INTERNAL with `error->field` naming the first field that fails,
 *   because a report that does not hold its own space is a defect of the mode that made it.
 */
GLAY_API GLAY_Result glay_deps_check(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error);

/**
 * @brief Whether an answer made for `key`, reporting `deps`, is the answer for `space` too.
 *
 * Every recorded field must hold: a size field has the same kind as in `key` and, when definite, a
 * value in its interval; any other field is equal to `key`'s, or where its read was loose the question asked of it has
 * the same answer. Fields not recorded are not compared.
 * A report that fails glay_deps_check() against `key` admits nothing.
 */
GLAY_API bool glay_deps_admits(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    const GLAY_ConstraintSpace * space);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_DEPS_H
