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
 * Which slots along a line of a table are covered (table_slots.c). A table is walked line by line, row after row or
 * column after column, and this keeps for each slot of the line the first line at which it is free again. It is a tree,
 * so that covering a range of slots, and finding the next one that is or is not covered, each cost the logarithm of the
 * number of slots, however many cells reach into the line.
 */

#ifndef GHOTI_IO_GLAY_TABLE_SLOTS_H
#define GHOTI_IO_GLAY_TABLE_SLOTS_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** No slot. */
#define GLAY_TABLE_NO_SLOT UINT32_MAX

struct GLAY_TableSlotNode;

/** Start with every member zero but the allocator; free with glay__table_slots_free(). */
typedef struct GLAY_TableSlots {
  const GLAY_Allocator * allocator;
  struct GLAY_TableSlotNode * nodes;
  uint32_t capacity; ///< The slots there is room for: a power of two, or 0.
  size_t steps;      ///< The nodes looked at, over all calls.
} GLAY_TableSlots;

/** Make room for `slots` slots (at most 2^30), the new ones free. False when memory runs out, and nothing changed. */
bool glay__table_slots_reach(GLAY_TableSlots * s, uint32_t slots);

/** Cover the slots [from, to), which there is room for, up to the line `until`, not included. */
void glay__table_slots_cover(GLAY_TableSlots * s, uint32_t from, uint32_t to, uint32_t until);

/** The first slot at or after `from` that is free in `line`. One past the room there is always is. */
uint32_t glay__table_slots_free_from(GLAY_TableSlots * s, uint32_t from, uint32_t line);

/** The first slot at or after `from` that is covered in `line`, or ::GLAY_TABLE_NO_SLOT. */
uint32_t glay__table_slots_covered_from(GLAY_TableSlots * s, uint32_t from, uint32_t line);

void glay__table_slots_free(GLAY_TableSlots * s);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_SLOTS_H
