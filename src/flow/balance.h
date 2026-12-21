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
 * Balancing flex items into a given number of lines (CSS Flexbox 2, "Balancing Flex Items").
 */

#ifndef GHOTI_IO_GLAY_FLOW_BALANCE_H
#define GHOTI_IO_GLAY_FLOW_BALANCE_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What may happen just before an item. */
#define GLAY_BREAK_MAY 0
#define GLAY_BREAK_AVOID 1
#define GLAY_BREAK_FORCE 2

/* Divide `n` items into exactly `lines` contiguous, non-empty lines, minimising the sum of the squares of the lines' lengths'
   differences from the line limit (which is the sum of the squares of the lengths: the total is fixed by the number of lines),
   a line's length being its items' sizes and the gaps between them. A line longer than `limit` (none where `limit` is
   negative) holds one item only. Of equally good divisions, the one with the most items on the first line, then on the second,
   and so on. `size[i]` is at least 0; `brk[i]`, for i from 1, is a GLAY_BREAK_* value (`brk` may be NULL); a break that is to
   be avoided is made only where no division of `lines` lines exists without it. `lines` is at least the number of lines
   filling each line in turn makes, and at most `n`. `starts[k]` gets the first item of line k.

   Time O(n log n log L), L the mean line length in the unit; memory O(n). */
bool glay__balance(const GLAY_Allocator * a, size_t n, const int64_t * size, const uint8_t * brk, int64_t gap, int64_t limit,
    size_t lines, size_t * starts);

#endif
