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
 * One quantity shared out in proportion to others, in integers: the arithmetic under the widths and heights of a table
 * (table_width.c, table_height.c) and the flexible lengths of a flex line (flex.c).
 */

#ifndef GHOTI_IO_GLAY_SHARE_H
#define GHOTI_IO_GLAY_SHARE_H

#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An unsigned 128-bit integer. */
typedef struct GLAY_Wide {
  uint64_t hi, lo;
} GLAY_Wide;

static inline GLAY_Wide glay__wide_add(GLAY_Wide a, GLAY_Wide b) {
  GLAY_Wide s;
  s.lo = a.lo + b.lo;
  s.hi = a.hi + b.hi + (s.lo < a.lo);
  return s;
}

static inline GLAY_Wide glay__wide_sub(GLAY_Wide a, GLAY_Wide b) {
  GLAY_Wide d;
  d.lo = a.lo - b.lo;
  d.hi = a.hi - b.hi - (a.lo < b.lo);
  return d;
}

static inline GLAY_Wide glay__wide_mul(uint64_t a, uint64_t b) {
  uint64_t al = a & 0xffffffffu, ah = a >> 32, bl = b & 0xffffffffu, bh = b >> 32;
  uint64_t ll = al * bl, lh = al * bh, hl = ah * bl;
  uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);
  GLAY_Wide p;
  p.lo = (mid << 32) | (ll & 0xffffffffu);
  p.hi = ah * bh + (lh >> 32) + (hl >> 32) + (mid >> 32);
  return p;
}

static inline bool glay__wide_ge(GLAY_Wide a, GLAY_Wide b) {
  return a.hi > b.hi || (a.hi == b.hi && a.lo >= b.lo);
}

/** floor(a / b) with `b` > 0, or the largest number of 64 bits. */
static inline uint64_t glay__wide_div(GLAY_Wide a, GLAY_Wide b) {
  if (!a.hi && !b.hi) {
    return a.lo / b.lo;
  }
  /* Long division, a bit at a time; the remainder never exceeds `a`. The first 64 steps would only move `a.hi` into the
     remainder, or find a quotient that is too large. */
  GLAY_Wide rem = {0, a.hi};
  if (glay__wide_ge(rem, b)) {
    return UINT64_MAX;
  }
  uint64_t q = 0;
  for (int bit = 63; bit >= 0; bit--) {
    rem.hi = (rem.hi << 1) | (rem.lo >> 63);
    rem.lo = (rem.lo << 1) | ((a.lo >> bit) & 1);
    q <<= 1;
    if (glay__wide_ge(rem, b)) {
      rem = glay__wide_sub(rem, b);
      q |= 1;
    }
  }
  return q;
}

/** a + b, or the largest number there is. */
static inline uint64_t glay__sum64(uint64_t a, uint64_t b) {
  return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

/** floor((a * b + add) / c) with `c` > 0 and nothing lost on the way, or the largest number there is. */
static inline uint64_t glay__mul_div64(uint64_t a, uint64_t b, uint64_t add, uint64_t c) {
  if (!(a >> 31) && !(b >> 32) && !(add >> 63)) {
    return (a * b + add) / c;
  }
  GLAY_Wide more = {0, add}, by = {0, c};
  return glay__wide_div(glay__wide_add(glay__wide_mul(a, b), more), by);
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

#endif // GHOTI_IO_GLAY_SHARE_H
