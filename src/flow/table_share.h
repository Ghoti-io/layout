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
 * One quantity shared out in proportion to others, in integers: the arithmetic under table_width.c.
 */

#ifndef GHOTI_IO_GLAY_TABLE_SHARE_H
#define GHOTI_IO_GLAY_TABLE_SHARE_H

#include <ghoti.io/layout/macros.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** a + b, or the largest number there is. */
static inline uint64_t glay__sum64(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

/** floor((a * b + add) / c) with `c` > 0 and nothing lost on the way, or the largest number there is. */
static inline uint64_t glay__mul_div64(uint64_t a, uint64_t b, uint64_t add, uint64_t c) {
  if (!(a >> 31) && !(b >> 32) && !(add >> 63)) {
    return (a * b + add) / c;
  }
  uint64_t al = a & 0xffffffffu, ah = a >> 32, bl = b & 0xffffffffu, bh = b >> 32;
  uint64_t ll = al * bl, lh = al * bh, hl = ah * bl;
  uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);
  uint64_t lo = (mid << 32) | (ll & 0xffffffffu), hi = ah * bh + (lh >> 32) + (hl >> 32) + (mid >> 32);
  lo += add;
  hi += lo < add;
  if (!hi) {
    return lo / c;
  }
  if (hi >= c) {
    return UINT64_MAX;
  }
  /* Long division, a bit at a time: `hi` is the remainder, always below `c`. */
  for (int i = 0; i < 64; i++) {
    uint64_t carry = hi >> 63;
    hi = (hi << 1) | (lo >> 63);
    lo <<= 1;
    if (carry || hi >= c) {
      hi -= c;
      lo |= 1;
    }
  }
  return lo;
}

/**
 * An amount being shared out. Every share ends at the floor of its exact end, so the shares add up to the amount
 * whatever the weights, and each is within a unit of its own.
 */
typedef struct GLAY_Shares {
  uint64_t amount;
  uint64_t total; ///< Of the weights; nothing is shared out when it is 0.
  uint64_t weight, given; ///< So far.
} GLAY_Shares;

/** The next share. The weights given must add up to `total`. */
static inline uint64_t glay__next_share(GLAY_Shares * s, uint64_t weight) {
  if (!weight || !s->total) {
    return 0;
  }
  s->weight = glay__sum64(s->weight, weight);
  uint64_t end = glay__mul_div64(s->amount, s->weight, 0, s->total), share = end - s->given;
  s->given = end;
  return share;
}

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_TABLE_SHARE_H
