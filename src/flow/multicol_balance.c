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
 * How high balanced columns are (multicol_balance.h). "The shortest column height possible" (CSS Multi-column 1, 7.1) is found from below: from
 * the content's height shared out among the columns, up by as much as the columns say is lacking.
 */

#include "multicol_balance.h"

/* So many heights are tried upward. After that the search halves what is left between the heights that did not do and one that does, so
   that content whose columns lack a little more each time costs no more than so many layouts and one for each bit of a height. */
enum { UPWARD = 16 };

static int64_t max_of(int64_t a, int64_t b) {
  return a > b ? a : b;
}

/* Whether columns of `height` are enough of them for as much content as there is, wherever it breaks. */
static bool enough(const int64_t * reach, size_t pieces, uint64_t columns, int64_t height) {
  uint64_t need = 0;
  for (size_t i = 0; i < pieces; i++) {
    need += reach[i] > 0 ? (uint64_t)((reach[i] - 1) / height) + 1 : 1;
    if (need > columns) {
      return false;
    }
  }
  return true;
}

bool glay__balance_begin(GLAY_Balance * b, const int64_t * reach, size_t pieces, uint64_t columns, int64_t unbreakable) {
  int64_t low = 1;
  *b = (GLAY_Balance){.most = -1};
  for (size_t i = 0; i < pieces; i++) {
    b->whole = max_of(b->whole, reach[i]);
  }
  b->height = b->least = b->whole;
  if (pieces >= columns || !b->whole) {
    return false;
  }
  for (int64_t high = b->whole; low < high;) {
    const int64_t mid = low + (high - low) / 2;
    if (enough(reach, pieces, columns, mid)) {
      high = mid;
    }
    else {
      low = mid + 1;
    }
  }
  b->height = b->least = max_of(low, unbreakable);
  b->whole = max_of(b->whole, b->height);
  return true;
}

bool glay__balance_fits(GLAY_Balance * b, int64_t lower) {
  b->most = b->height;
  if (!b->tries && !b->below && max_of(lower, 1) < b->height) {
    b->below = true;
    b->height = b->least = max_of(lower, 1);
    return false;
  }
  if (b->most <= b->least || (b->first && b->tries <= UPWARD)) {
    return true;
  }
  b->height = b->least + (b->most - b->least) / 2;
  return false;
}

bool glay__balance_fails(GLAY_Balance * b, const GLAY_BalanceLack * lack) {
  const int64_t room = (b->whole = max_of(b->whole, lack->tallest)) - b->height; /* a height above `whole` changes nothing */
  const int64_t taller = lack->tallest - b->height; /* where it is, what else is lacking may not be */
  const int64_t more = taller > 0 ? taller : lack->shortage > 0 && lack->shortage < room ? lack->shortage : room;
  /* Up to what would let something further in, the columns break where they did. */
  const bool exact = taller > 0 || (lack->shortage > 0 && (lack->avoided || !lack->anywhere));
  if (room <= 0) {
    return true;
  }
  b->least = b->height + (exact ? more : 1);
  b->tries++;
  b->first = b->first || lack->avoided;
  if (b->most < 0) {
    b->height = b->tries <= UPWARD ? b->height + more : b->whole;
    return b->height >= b->whole && b->least >= b->whole;
  }
  if (b->least >= b->most) {
    b->height = b->most;
    return true;
  }
  b->height = exact && b->tries <= UPWARD ? b->least : b->least + (b->most - b->least) / 2;
  return false;
}
