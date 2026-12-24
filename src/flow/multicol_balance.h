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
 * How high balanced columns are (multicol_balance.c; design.md section 17): a search among heights, in raw units, that knows of the content only
 * what the columns say of it once they are laid out at one of them.
 */

#ifndef GHOTI_IO_GLAY_MULTICOL_BALANCE_H
#define GHOTI_IO_GLAY_MULTICOL_BALANCE_H

#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The search. */
typedef struct GLAY_Balance {
  int64_t height; ///< The height to lay the columns out at.
  int64_t least;  ///< Nothing less will do.
  int64_t most;   ///< The least height that is known to do; -1: none is.
  int64_t whole;  ///< Every piece between two forced breaks is in one column at this one.
  uint32_t tries; ///< How often it has failed.
  bool below;     ///< Heights under the first one were let in.
  bool first;     ///< The first height that does is taken: one was only refused for a break that something avoids.
} GLAY_Balance;

/** What columns that did not do say of how much is lacking. */
typedef struct GLAY_BalanceLack {
  int64_t shortage; ///< The least that would let something further into one of them; 0 if none says.
  bool anywhere;    ///< A box was cut in one of them where any more room, however little, lets more of it in.
  int64_t tallest;  ///< The tallest box or run of lines in them that no break may divide: not every one is known at the start.
  bool avoided;     ///< What failed is a break that something avoids. Lower columns than what lets a piece of the box after it in
                    ///< would divide that box where nothing in it is before the break, which is the same break in all but name.
} GLAY_BalanceLack;

/**
 * Start.
 *
 * @param reach How far down each piece of the content between two forced breaks reaches, laid out in one column; none negative.
 * @param pieces How many, at least one.
 * @param columns How many columns there are, at least one.
 * @param unbreakable The tallest box or run of lines that no break may divide.
 * @return Whether the height is to be tried. Else it is the one: there is a column for each piece at the most, so that no other break helps.
 */
bool glay__balance_begin(GLAY_Balance * b, const int64_t * reach, size_t pieces, uint64_t columns, int64_t unbreakable);

/**
 * At `height` the content is in the columns, with no break that something avoids.
 *
 * @param lower Nothing less will do, where a break takes something off what is next to it (`text-box-trim`), so that the content's height
 *              shared out over the columns is more than they need; INT64_MAX where none does.
 * @return Whether that is the height; else `height` is the next to try.
 */
bool glay__balance_fits(GLAY_Balance * b, int64_t lower);

/** At `height` it is not. @return Whether `height`, changed, is one that is known to do or is as high as can help; else it is the next to try. */
bool glay__balance_fails(GLAY_Balance * b, const GLAY_BalanceLack * lack);

#ifdef __cplusplus
}
#endif

#endif /* GHOTI_IO_GLAY_MULTICOL_BALANCE_H */
