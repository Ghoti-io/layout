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
 * Balancing flex items into lines (balance.h).
 *
 * The cost of a line is convex in its length, so the cost of the segment of items (i, k] satisfies the quadrangle inequality
 * and the lengths a line may have are limited by a bound that moves only forward. The division into exactly N lines is found
 * by giving each line a price and searching for the price at which the cheapest division has N lines (the "aliens" search);
 * each priced problem is a shortest path solved backwards with a queue of the best next breaks, each valid for a range of
 * starts that a binary search finds.
 */

#include "balance.h"

#include <string.h>

/* An unsigned 128-bit value: the sum of squares of lengths, and the prices of lines. */
typedef struct Big {
  uint64_t hi, lo;
} Big;

static Big big_add(Big a, Big b) {
  Big s;
  s.lo = a.lo + b.lo;
  s.hi = a.hi + b.hi + (s.lo < a.lo);
  return s;
}

static Big big_sub(Big a, Big b) {
  Big d;
  d.lo = a.lo - b.lo;
  d.hi = a.hi - b.hi - (a.lo < b.lo);
  return d;
}

static int big_cmp(Big a, Big b) {
  if (a.hi != b.hi) {
    return a.hi < b.hi ? -1 : 1;
  }
  return a.lo < b.lo ? -1 : (a.lo > b.lo ? 1 : 0);
}

static Big big_half(Big a) {
  Big h = {a.hi >> 1, (a.lo >> 1) | (a.hi << 63)};
  return h;
}

static Big big_square(uint64_t a) {
  uint64_t l = a & 0xffffffffu, h = a >> 32, ll = l * l, lh = l * h, hh = h * h;
  uint64_t mid = (ll >> 32) + 2 * (lh & 0xffffffffu);
  Big p;
  p.lo = (mid << 32) | (ll & 0xffffffffu);
  p.hi = hh + 2 * (lh >> 32) + (mid >> 32);
  return p;
}

/* One entry of the queue: the next break `k`, the best for every start up to `top`. */
typedef struct Cand {
  uint32_t k, top;
} Cand;

typedef struct Paths {
  size_t m;            /* the number of pieces: the break positions are 0 to m */
  const uint64_t * p;  /* p[i]: the sizes and gaps before break position i */
  const uint32_t * lim; /* the lowest break position a line ending at break position k may start at */
  uint64_t gap;
  Cand * queue;
} Paths;

/* A priced solution: for each break position the cheapest cost from it to the end, its number of lines, and the furthest
   next break of a cheapest path. */
typedef struct Solution {
  Big * f;
  uint32_t * count;
  uint32_t * far_next;
} Solution;

static Big path_value(const Paths * p, const Solution * s, Big price, size_t i, size_t k) {
  return big_add(big_add(big_square(p->p[k] - p->p[i] - p->gap), price), s->f[k]);
}

/* Whether next break `j` (< `k`) is strictly better than `k` from start `i`. It is, where `k` is out of reach: that makes the
   set of starts for which it holds a run from 0 up. */
static bool beats(const Paths * p, const Solution * s, Big price, bool most, size_t j, size_t k, size_t i) {
  int c;
  if (i < p->lim[k]) {
    return true;
  }
  c = big_cmp(path_value(p, s, price, i, j), path_value(p, s, price, i, k));
  if (c) {
    return c < 0;
  }
  return most ? s->count[j] > s->count[k] : s->count[j] < s->count[k];
}

/* Solve with each line priced `price`; of equally cheap paths the fewest lines, or the most where `most`. */
static void solve(const Paths * p, Solution * s, Big price, bool most) {
  size_t head = 0, tail = 0;
  Cand * q = p->queue;
  memset(&s->f[p->m], 0, sizeof s->f[p->m]);
  s->count[p->m] = 0;
  s->far_next[p->m] = (uint32_t)p->m;
  for (size_t i = p->m; i-- > 0;) {
    size_t j = i + 1, best;
    size_t top = i;
    bool add = true;
    /* The new next break j: it takes over from the ones it beats wherever they were the best. */
    while (tail > head) {
      size_t at = q[tail - 1].top < i ? q[tail - 1].top : i;
      if (!beats(p, s, price, most, j, q[tail - 1].k, at)) {
        break;
      }
      tail--;
    }
    if (tail > head) {
      size_t lo = 0, hi = q[tail - 1].top < i ? q[tail - 1].top : i; /* beats() is false at hi */
      if (!beats(p, s, price, most, j, q[tail - 1].k, 0)) {
        add = false;
      }
      else {
        while (hi - lo > 1) {
          size_t mid = lo + (hi - lo) / 2;
          if (beats(p, s, price, most, j, q[tail - 1].k, mid)) {
            lo = mid;
          }
          else {
            hi = mid;
          }
        }
        top = lo;
      }
    }
    if (add) {
      q[tail].k = (uint32_t)j;
      q[tail].top = (uint32_t)top;
      tail++;
    }
    while (tail - head > 1 && q[head + 1].top >= i) {
      head++;
    }
    best = q[head].k;
    s->f[i] = path_value(p, s, price, i, best);
    s->count[i] = s->count[best] + 1;
    s->far_next[i] = (uint32_t)best;
  }
}

/* The fewest lines that hold the pieces: each line as long as it can be. */
static size_t fewest(const Paths * p) {
  size_t lines = 0;
  for (size_t i = 0, k = 1; i < p->m; lines++) {
    while (k < p->m && p->lim[k + 1] <= i) {
      k++;
    }
    i = k;
    k = i + 1;
  }
  return lines;
}

/* Fill the break positions `q` (0 to m), their prefix lengths and reaches. Items from a position that is not a break one
   are glued to the piece before. */
static size_t pieces(size_t n, const int64_t * size, const uint8_t * brk, int64_t gap, int64_t limit, unsigned shift,
    bool avoid, uint32_t * q, uint64_t * p, uint32_t * lim) {
  size_t m = 0, first = 0, forced = 0;
  uint64_t sum = 0, g = (uint64_t)gap >> shift, cap = limit < 0 ? UINT64_MAX : (uint64_t)limit >> shift;
  q[0] = 0;
  p[0] = 0;
  for (size_t i = 0; i < n; i++) {
    sum += ((uint64_t)size[i] >> shift) + g;
    if (i + 1 == n || !brk || brk[i + 1] != GLAY_BREAK_AVOID || !avoid) {
      q[++m] = (uint32_t)(i + 1);
      p[m] = sum;
    }
  }
  lim[0] = 0;
  for (size_t k = 1; k <= m; k++) {
    /* A line may not hold a forced break, nor, unless it is one piece, be longer than the limit. */
    if (k > 1 && brk && brk[q[k - 1]] == GLAY_BREAK_FORCE) {
      forced = k - 1;
    }
    while (first < k - 1 && p[k] - p[first] - g > cap) {
      first++;
    }
    lim[k] = (uint32_t)(first > forced ? first : forced);
  }
  return m;
}

bool glay__balance(const GLAY_Allocator * a, size_t n, const int64_t * size, const uint8_t * brk, int64_t gap, int64_t limit,
    size_t lines, size_t * starts) {
  uint32_t * q = NULL;
  uint64_t * p = NULL;
  uint32_t * lim = NULL;
  Solution few = {NULL, NULL, NULL}, many = {NULL, NULL, NULL};
  Paths paths = {0, NULL, NULL, 0, NULL};
  unsigned shift = 0;
  uint64_t total = 0;
  bool ok = false;
  Big lo = {0, 0}, hi = {0, 0}, one = {0, 1};
  if (lines <= 1 || lines >= n) {
    for (size_t k = 0; k < lines; k++) {
      starts[k] = k;
    }
    return true;
  }
  /* Lengths so large that the prices would not fit 128 bits (more than any box can be) are coarsened. */
  for (size_t i = 0; i < n; i++) {
    total += (uint64_t)size[i] + (uint64_t)gap;
  }
  while ((total >> shift) >= (uint64_t)1 << 47) {
    shift++;
  }
  q = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *q);
  p = (uint64_t *)a->calloc_fn(a->ctx, n + 1, sizeof *p);
  lim = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *lim);
  paths.queue = (Cand *)a->calloc_fn(a->ctx, n + 1, sizeof *paths.queue);
  few.f = (Big *)a->calloc_fn(a->ctx, n + 1, sizeof *few.f);
  few.count = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *few.count);
  few.far_next = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *few.far_next);
  many.f = (Big *)a->calloc_fn(a->ctx, n + 1, sizeof *many.f);
  many.count = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *many.count);
  many.far_next = (uint32_t *)a->calloc_fn(a->ctx, n + 1, sizeof *many.far_next);
  if (!q || !p || !lim || !paths.queue || !few.f || !few.count || !few.far_next || !many.f || !many.count || !many.far_next) {
    goto done;
  }
  paths.p = p;
  paths.lim = lim;
  paths.gap = (uint64_t)gap >> shift;
  paths.m = pieces(n, size, brk, gap, limit, shift, true, q, p, lim);
  if (paths.m < lines || fewest(&paths) > lines) {
    paths.m = pieces(n, size, brk, gap, limit, shift, false, q, p, lim);
  }
  /* The least price at which the cheapest division has no more than `lines` lines. Start at the square of the mean length,
     which is near it, and bracket it from there. */
  hi = big_square((total >> shift) / lines + 1);
  for (;;) {
    solve(&paths, &few, hi, false);
    if (few.count[0] <= lines) {
      break;
    }
    lo = big_add(hi, one);
    hi = big_add(hi, hi);
  }
  while (big_cmp(lo, hi) < 0) {
    Big mid = big_add(lo, big_half(big_sub(hi, lo)));
    solve(&paths, &few, mid, false);
    if (few.count[0] <= lines) {
      hi = mid;
    }
    else {
      lo = big_add(mid, one);
    }
  }
  solve(&paths, &few, hi, false);
  solve(&paths, &many, hi, true);
  {
    size_t i = 0;
    for (size_t k = 0; k < lines; k++) {
      size_t rest = lines - k - 1, j, low, high;
      starts[k] = q[i];
      /* The furthest next break of a cheapest path that leaves exactly `rest` lines for what follows. */
      low = i + 1;
      high = paths.m;
      while (low < high) {
        size_t mid = low + (high - low + 1) / 2;
        if (many.count[mid] >= rest) {
          low = mid;
        }
        else {
          high = mid - 1;
        }
      }
      j = few.far_next[i] < low ? few.far_next[i] : low;
      while (j > i + 1 && !(j <= paths.m && i >= lim[j] && few.count[j] <= rest && many.count[j] >= rest &&
                                big_cmp(path_value(&paths, &few, hi, i, j), few.f[i]) == 0)) {
        j--;
      }
      i = j;
    }
    ok = i == paths.m;
  }
done:
  a->free_fn(a->ctx, q);
  a->free_fn(a->ctx, p);
  a->free_fn(a->ctx, lim);
  a->free_fn(a->ctx, paths.queue);
  a->free_fn(a->ctx, few.f);
  a->free_fn(a->ctx, few.count);
  a->free_fn(a->ctx, few.far_next);
  a->free_fn(a->ctx, many.f);
  a->free_fn(a->ctx, many.count);
  a->free_fn(a->ctx, many.far_next);
  return ok;
}
