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
 * The float area of an image (shape_image.h). A line beside a float asks only how far the area reaches along it, so of each
 * row of pixels the outermost two are enough. Rows next to one another with the same pixel are one run. A question over a band of rows is the maximum, over the runs, of where the pixel ends plus how
 * far the margin carries it at that distance in rows; a tree of the runs' maxima leads to it.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/math/basic.h>

#include "shape_image.h"

#include <float.h>
#include <string.h>

#define WORK_MAX 4096
/* Less than this is no overlap, in px (as in shape_outside.c), and the slack a count of pixels is taken with. */
#define TOUCH (1.0 / 2097152.0)

/* Rows from `first` to `last` whose pixel reaches `v`: toward line-right for a right end, and with the sign turned toward
   line-left for a left one. */
typedef struct Run {
  int64_t first, last;
  double v;
} Run;

/* Which pixel of a row: the outermost on each side. */
enum { LEFT, RIGHT, LISTS };

typedef struct List {
  Run * run;
  size_t count;
  double * most; /* the greatest `v` under each node: a node's first child follows it, its second after the first's */
} List;

struct GLAY_ShapeRows {
  const GLAY_Allocator * a;
  double top, row_size, pixel_size, margin;
  List list[LISTS];
};

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory reading an image's shape", "shape-outside");
  return GLAY_ERR_OOM;
}

static double build(List * l, size_t node, size_t lo, size_t hi) {
  double most = l->run[lo].v;
  if (hi - lo > 1) {
    size_t mid = lo + (hi - lo) / 2;
    double a = build(l, node + 1, lo, mid), b = build(l, node + 2 * (mid - lo), mid, hi);
    most = a > b ? a : b;
  }
  l->most[node] = most;
  return most;
}

/* One row's pixel of a list, the rows coming in order. */
static void put(List * l, int64_t row, double v) {
  Run * last = l->count ? &l->run[l->count - 1] : NULL;
  if (last && last->last == row - 1 && last->v == v) {
    last->last = row;
    return;
  }
  l->run[l->count].first = l->run[l->count].last = row;
  l->run[l->count++].v = v;
}

GLAY_Result glay__shape_rows_create(const GLAY_Allocator * a, const GLAY_ShapePixels * p, GLAY_ShapeRows ** out, GLAY_Error * error) {
  GLAY_ShapeRows * s;
  int above = 255;
  *out = NULL;
  for (int v = 0; v < 256; v++) {
    if (v > p->threshold * 255) {
      above = v - 1;
      break;
    }
  }
  if (!(s = (GLAY_ShapeRows *)a->calloc_fn(a->ctx, 1, sizeof *s))) {
    return oom(error);
  }
  s->a = a;
  s->top = p->top;
  s->row_size = p->row_size;
  s->pixel_size = p->pixel_size;
  s->margin = p->margin;
  for (int k = 0; k < LISTS; k++) {
    if (p->rows && !(s->list[k].run = (Run *)a->calloc_fn(a->ctx, p->rows, sizeof(Run)))) {
      glay__shape_rows_free(s);
      return oom(error);
    }
  }
  for (size_t i = 0; i < p->rows; i++) {
    const uint8_t * row = p->alpha + (ptrdiff_t)i * p->row;
#define SET(j) (row[(ptrdiff_t)(j) * p->pixel] > above)
    size_t j = 0;
    while (j < p->pixels && !SET(j)) {
      j++;
    }
    if (j < p->pixels) {
      put(&s->list[LEFT], (int64_t)i, -(p->left + (double)j * p->pixel_size));
      for (j = p->pixels; !SET(j - 1);) {
        j--;
      }
      put(&s->list[RIGHT], (int64_t)i, p->left + (double)j * p->pixel_size);
    }
#undef SET
  }
  for (int k = 0; k < LISTS; k++) {
    List * l = &s->list[k];
    if (l->count) {
      Run * less = (Run *)a->realloc_fn(a->ctx, l->run, l->count * sizeof(Run));
      l->run = less ? less : l->run;
      if (!(l->most = (double *)a->calloc_fn(a->ctx, 2 * l->count - 1, sizeof(double)))) {
        glay__shape_rows_free(s);
        return oom(error);
      }
      (void)build(l, 0, 0, l->count);
    }
  }
  *out = s;
  return GLAY_OK;
}

void glay__shape_rows_free(GLAY_ShapeRows * s) {
  if (s) {
    for (int k = 0; k < LISTS; k++) {
      s->a->free_fn(s->a->ctx, s->list[k].run);
      s->a->free_fn(s->a->ctx, s->list[k].most);
    }
    s->a->free_fn(s->a->ctx, s);
  }
}

/* How far the margin carries a pixel at a distance of `rows`, in whole pixels; below zero for not at all. */
static double carry(const GLAY_ShapeRows * s, int64_t rows) {
  double d = (double)rows * s->row_size, m = s->margin;
  if (rows == 0) {
    d = 0;
  }
  else if (d > m) {
    return -1;
  }
  return gmath_floor(gmath_sqrt((m - d) * (m + d)) / s->pixel_size + TOUCH) * s->pixel_size;
}

/* The greatest reach of the runs of `k` over the rows from `a` to `b`, when it is above `least`. */
static bool most(const GLAY_ShapeRows * s, int k, int64_t a, int64_t b, double least, double * out, size_t * steps) {
  struct {
    size_t node, lo, hi;
  } stack[2 * 64 + 2];
  const List * l = &s->list[k];
  double best = least;
  int n = 0, work = WORK_MAX;
  if (!l->count) {
    return false;
  }
  stack[n].node = stack[n].lo = 0;
  stack[n++].hi = l->count;
  while (n) {
    size_t node = stack[--n].node, lo = stack[n].lo, hi = stack[n].hi, mid = lo + (hi - lo) / 2;
    int64_t first = l->run[lo].first, last = l->run[hi - 1].last;
    double on = carry(s, last < a ? a - last : first > b ? first - b : 0);
    work--;
    if (on < 0 || !(l->most[node] + on > best)) {
      continue;
    }
    if (hi - lo == 1 || work <= 0) {
      best = l->most[node] + on;
      continue;
    }
    /* The nearer half last, to be looked at first. */
    for (int second = 0; second < 2; second++) {
      bool upper = second == (l->run[mid].first <= b);
      stack[n].node = upper ? node + 2 * (mid - lo) : node + 1;
      stack[n].lo = upper ? mid : lo;
      stack[n++].hi = upper ? hi : mid;
    }
  }
  *steps += (size_t)(WORK_MAX - work);
  *out = best;
  return best > least;
}

bool glay__shape_rows_reach(const GLAY_ShapeRows * s, double y0, double y1, bool point, double * left, double * right, size_t * steps) {
  int64_t a = (int64_t)gmath_floor((y0 - s->top) / s->row_size + TOUCH);
  int64_t b = point ? a : (int64_t)gmath_ceil((y1 - s->top) / s->row_size - TOUCH) - 1;
  double l = 0, r = 0;
  bool any;
  if (b < a) {
    b = a;
  }
  any = most(s, RIGHT, a, b, -DBL_MAX, &r, steps) && most(s, LEFT, a, b, -DBL_MAX, &l, steps);
  *left = -l;
  *right = r;
  return any;
}

bool glay__shape_rows_equal(const GLAY_ShapeRows * a, const GLAY_ShapeRows * b) {
  if (!a || !b) {
    return a == b;
  }
  if (a->top != b->top || a->row_size != b->row_size || a->pixel_size != b->pixel_size || a->margin != b->margin) {
    return false;
  }
  for (int k = 0; k < LISTS; k++) {
    if (a->list[k].count != b->list[k].count) {
      return false;
    }
    for (size_t i = 0; i < a->list[k].count; i++) {
      const Run * x = &a->list[k].run[i], * y = &b->list[k].run[i];
      if (x->first != y->first || x->last != y->last || x->v != y->v) {
        return false;
      }
    }
  }
  return true;
}

size_t glay__shape_rows_count(const GLAY_ShapeRows * s) {
  size_t n = 0;
  for (int k = 0; k < LISTS; k++) {
    n += s->list[k].count;
  }
  return n;
}
