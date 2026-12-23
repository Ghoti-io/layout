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

/* The areas lines keep out of besides the floats (wrap.h). */

#include <ghoti.io/layout/macros.h>

#include "wrap.h"

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include "../core/error_internal.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

/* Closer than this two positions are one, px: far below a unit, and far above what the arithmetic is off by. */
#define NEAR (1.0 / 1048576.0)

#define PI 3.14159265358979323846

typedef struct Pt {
  double x, y;
} Pt;

/* An edge from `a` to `b`; `a.y` is not after `b.y`. `dir` is what it counts for in a winding number seen from a point to its line-right. */
typedef struct Edge {
  Pt a, b;
  double reach; /* the furthest `b.y` of the subtree this is the root of */
  int dir;
} Edge;

/* Edges in the order of their starts, which is a search tree: the root of a run is its middle. */
typedef struct Edges {
  Edge * at;
  size_t count, cap;
} Edges;

struct GLAY_WrapShape {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  double padding, margin;
  double left, right, top; /* how far its edge reaches along the line, and up */
  Edges edge;    /* the boundary of the area. With no margin what is inside is so by the even-odd rule. */
  Edges outline; /* with a margin: what the area is within that of, or inside */
  bool even_odd; /* the rule of `outline` */
  GLAY_WrapShape * turned[8]; /* itself as it is seen from another writing mode, once it was: glay__wrap_turn(); owned */
};

/* A link, with the `shape` of one box; or with none a view of what its parent is, from `origin` in that. */
struct GLAY_WrapContext {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  GLAY_WrapContext * parent;
  GLAY_WrapShape * shape;
  GLAY_LogicalOffset origin;
  GLAY_LogicalRect rect;
  GLAY_Unit end;           /* below it nothing is kept out of, by this or its parents; glay_unit_min() where nothing is */
  GLAY_Unit reach;         /* (an exclusion's) the same for itself alone */
  bool excluded;           /* it or a parent `excludes` */
  bool holds;              /* (a view's) the box it is given to has the block size `hold` */
  GLAY_Unit hold;
  bool excludes;           /* lines keep out of the shape, not of what is round it in `rect` */
  GLAY_ExclusionSide side; /* and may be on these sides of it */
  const GLAY_Box * within; /* only the content of this inline box does; NULL: all. One link with it, or a parent with it, is `partly` */
  bool partly;
};

typedef struct GLAY_WrapCross {
  double at;
  int dir;
} Cross;

static GLAY_Result fail(GLAY_Error * error, GLAY_Result code, const char * message, const char * field) {
  glay__error_set(error, code, message, field);
  return code;
}

static GLAY_Result spend(GLAY_WrapWork * work, uint64_t steps, GLAY_Error * error) {
  work->steps += steps;
  return work->steps <= work->most
      ? GLAY_OK
      : fail(error, GLAY_ERR_LIMIT, "Finding the room lines have in a shape took too much work", "max_shape_steps");
}

static double lesser(double a, double b) {
  return a < b ? a : b;
}

static double greater(double a, double b) {
  return a > b ? a : b;
}


static GLAY_Result grow(const GLAY_Allocator * a, void ** list, size_t * cap, size_t need, size_t size, GLAY_Error * error) {
  size_t want = *cap ? *cap : 16;
  void * grown;
  if (need <= *cap) {
    return GLAY_OK;
  }
  while (want < need) {
    want *= 2;
  }
  if (!(grown = a->realloc_fn(a->ctx, *list, want * size))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory finding the room lines have in a shape", NULL);
  }
  *list = grown;
  *cap = want;
  return GLAY_OK;
}

/* ---- edges ---- */

static GLAY_Result edges_add(const GLAY_Allocator * a, Edges * e, Pt from, Pt to, int dir, GLAY_Error * error) {
  void * list = e->at;
  GLAY_Result r;
  if (e->count >= GLAY_SHAPE_EDGES_MAX) {
    return fail(error, GLAY_ERR_LIMIT, "The outline text is to flow in has too many segments", "shape-inside");
  }
  if ((r = grow(a, &list, &e->cap, e->count + 1, sizeof *e->at, error)) != GLAY_OK) {
    return r;
  }
  e->at = (Edge *)list;
  memset(&e->at[e->count], 0, sizeof *e->at);
  e->at[e->count].a = from.y <= to.y ? from : to;
  e->at[e->count].b = from.y <= to.y ? to : from;
  e->at[e->count++].dir = from.y <= to.y ? dir : -dir;
  return GLAY_OK;
}

static int by_start(const void * x, const void * y) {
  const Edge * p = (const Edge *)x;
  const Edge * q = (const Edge *)y;
  const double d[5] = {p->a.y - q->a.y, p->a.x - q->a.x, p->b.y - q->b.y, p->b.x - q->b.x, (double)(p->dir - q->dir)};
  for (int i = 0; i < 5; i++) {
    if (d[i] != 0) {
      return d[i] < 0 ? -1 : 1;
    }
  }
  return 0;
}

static double edges_reach(Edge * at, size_t lo, size_t hi) {
  const size_t mid = lo + (hi - lo) / 2;
  if (lo >= hi) {
    return -DBL_MAX;
  }
  at[mid].reach = greater(at[mid].b.y, greater(edges_reach(at, lo, mid), edges_reach(at, mid + 1, hi)));
  return at[mid].reach;
}

static void edges_sort(Edges * e) {
  if (e->count) {
    qsort(e->at, e->count, sizeof *e->at, by_start);
    (void)edges_reach(e->at, 0, e->count);
  }
}

/* A walk over the edges with a part in `lo` to `hi`, both included; the depth of the tree is that of the bits of a size. */
typedef struct Walk {
  const Edges * e;
  double lo, hi;
  size_t from[64], to[64];
  int depth;
  uint64_t steps;
} Walk;

static void walk_begin(Walk * w, const Edges * e, double lo, double hi) {
  w->e = e;
  w->lo = lo;
  w->hi = hi;
  w->from[0] = 0;
  w->to[0] = e->count;
  w->depth = 1;
  w->steps = 1;
}

static const Edge * walk_next(Walk * w) {
  while (w->depth) {
    const size_t lo = w->from[w->depth - 1], hi = w->to[w->depth - 1], mid = lo + (hi - lo) / 2;
    const Edge * at;
    w->depth--;
    if (lo >= hi || (at = &w->e->at[mid])->reach < w->lo) {
      continue;
    }
    w->steps++;
    w->from[w->depth] = lo;
    w->to[w->depth++] = mid;
    if (at->a.y > w->hi) {
      continue;
    }
    w->from[w->depth] = mid + 1;
    w->to[w->depth++] = hi;
    if (at->b.y >= w->lo) {
      return at;
    }
  }
  return NULL;
}

/* Where an edge that is not along the line crosses the block position `y`. */
static double cross_at(const Edge * e, double y) {
  return e->a.x + (e->b.x - e->a.x) * ((y - e->a.y) / (e->b.y - e->a.y));
}

static bool winds(int winding, bool even_odd) {
  return even_odd ? (winding & 1) != 0 : winding != 0;
}

/* How far `p` is from an edge, squared. */
static double distance2(const Edge * e, Pt p) {
  const double dx = e->b.x - e->a.x, dy = e->b.y - e->a.y, l2 = dx * dx + dy * dy;
  double t = l2 > 0 ? ((p.x - e->a.x) * dx + (p.y - e->a.y) * dy) / l2 : 0;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  const double x = e->a.x + t * dx - p.x, y = e->a.y + t * dy - p.y;
  return x * x + y * y;
}

/* ---- the boundary of an outline that may cross itself ---- */

typedef struct Build {
  const GLAY_Allocator * a;
  GLAY_WrapWork * work;
  GLAY_Error * error;
  const Edges * from;
  Edges * out;
  double * cut; /* where the edge looked at is to be cut, from 0 at its start to 1 */
  size_t cuts, cap;
  const Edge * last; /* the edge that was last near the whole of a part asked about: likely near the next too */
} Build;

static GLAY_Result cut_add(Build * b, double t) {
  void * list = b->cut;
  GLAY_Result r;
  if (!(t > 0 && t < 1)) {
    return GLAY_OK;
  }
  if ((r = grow(b->a, &list, &b->cap, b->cuts + 1, sizeof *b->cut, b->error)) == GLAY_OK) {
    b->cut = (double *)list;
    b->cut[b->cuts++] = t;
  }
  return r;
}

static int by_value(const void * x, const void * y) {
  const double a = *(const double *)x, b = *(const double *)y;
  return a < b ? -1 : a > b ? 1 : 0;
}

static Pt along(const Edge * e, double t) {
  Pt p = {e->a.x + (e->b.x - e->a.x) * t, e->a.y + (e->b.y - e->a.y) * t};
  return t <= 0 ? e->a : t >= 1 ? e->b : p;
}

/* Where `e` meets `o`: where they cross, and where an end of `o` lies on `e`. */
static GLAY_Result meet(Build * b, const Edge * e, const Edge * o) {
  const double dx = e->b.x - e->a.x, dy = e->b.y - e->a.y, ex = o->b.x - o->a.x, ey = o->b.y - o->a.y;
  const double l2 = dx * dx + dy * dy, den = dx * ey - dy * ex;
  const double sx = o->a.x - e->a.x, sy = o->a.y - e->a.y;
  const Pt end[2] = {o->a, o->b};
  GLAY_Result r = GLAY_OK;
  if (den != 0) {
    const double t = (sx * ey - sy * ex) / den, u = (sx * dy - sy * dx) / den;
    if (u > 0 && u < 1 && (r = cut_add(b, t)) != GLAY_OK) {
      return r;
    }
  }
  for (int i = 0; i < 2 && r == GLAY_OK; i++) {
    if (distance2(e, end[i]) <= NEAR * NEAR) {
      r = cut_add(b, ((end[i].x - e->a.x) * dx + (end[i].y - e->a.y) * dy) / l2);
    }
  }
  return r;
}

/* Whether what is on one side of `p`, a point of `e`, is inside and what is on the other is not. The edges are counted that a ray from
   `p` across `e` meets, first those beside it and then with those on it. */
static bool divides(const Build * b, const Edge * e, Pt p, bool even_odd, uint64_t * steps) {
  const bool steep = gmath_fabs(e->b.y - e->a.y) >= gmath_fabs(e->b.x - e->a.x);
  int beside = 0, on = 0;
  Walk w;
  const Edge * o;
  walk_begin(&w, b->from, steep ? p.y : -DBL_MAX, p.y + NEAR);
  while ((o = walk_next(&w))) {
    const double lo = steep ? o->a.y : lesser(o->a.x, o->b.x), hi = steep ? o->b.y : greater(o->a.x, o->b.x), at = steep ? p.y : p.x;
    double where, mine;
    int dir;
    if (!(lo <= at && at < hi)) {
      continue;
    }
    if (steep) {
      where = cross_at(o, p.y);
      mine = p.x;
      dir = o->dir;
    }
    else {
      where = o->a.y + (o->b.y - o->a.y) * ((p.x - o->a.x) / (o->b.x - o->a.x));
      mine = p.y;
      dir = o->a.x < o->b.x ? -o->dir : o->dir;
    }
    if (gmath_fabs(where - mine) <= NEAR) {
      on += dir;
    }
    else if (where < mine) {
      beside += dir;
    }
  }
  *steps += w.steps;
  return winds(beside, even_odd) != winds(beside + on, even_odd);
}

/* The parts of the edges that part what is inside from what is not. Of edges that lie on one another the first alone is kept. */
static GLAY_Result boundary(Build * b, bool even_odd) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < b->from->count; i++) {
    const Edge * e = &b->from->at[i];
    const Edge * o;
    uint64_t steps = 0;
    double t = 0;
    Walk w;
    if (e->a.x == e->b.x && e->a.y == e->b.y) {
      continue;
    }
    b->cuts = 0;
    walk_begin(&w, b->from, e->a.y - NEAR, e->b.y + NEAR);
    while ((o = walk_next(&w))) {
      if (o != e && greater(o->a.x, o->b.x) >= lesser(e->a.x, e->b.x) - NEAR && lesser(o->a.x, o->b.x) <= greater(e->a.x, e->b.x) + NEAR &&
          (r = meet(b, e, o)) != GLAY_OK) {
        return r;
      }
    }
    steps += w.steps;
    if (b->cuts) {
      qsort(b->cut, b->cuts, sizeof *b->cut, by_value);
    }
    for (size_t k = 0; k <= b->cuts; k++) {
      const double to = k < b->cuts ? b->cut[k] : 1;
      const Pt p = along(e, t), q = along(e, to);
      if (gmath_fabs(q.x - p.x) <= NEAR && gmath_fabs(q.y - p.y) <= NEAR && !(k == b->cuts && t == 0)) {
        continue; /* (and what follows starts where this does) */
      }
      if (divides(b, e, along(e, t + (to - t) / 2), even_odd, &steps) && (r = edges_add(b->a, b->out, p, q, 1, b->error)) != GLAY_OK) {
        return r;
      }
      t = to;
    }
    if ((r = spend(b->work, steps, b->error)) != GLAY_OK) {
      return r;
    }
  }
  edges_sort(b->out);
  /* Those that lie on one another are now the same but for the rounding, next to each other or near it. */
  size_t n = 0;
  for (size_t i = 0; i < b->out->count; i++) {
    const Edge * e = &b->out->at[i];
    bool same = false;
    for (size_t k = n; k-- > 0 && !same && b->out->at[k].a.y >= e->a.y - NEAR;) {
      const Edge * o = &b->out->at[k];
      b->work->steps++;
      same = (gmath_fabs(o->a.x - e->a.x) <= NEAR && gmath_fabs(o->b.x - e->b.x) <= NEAR && gmath_fabs(o->b.y - e->b.y) <= NEAR) ||
          (gmath_fabs(o->b.y - e->a.y) <= NEAR && gmath_fabs(e->b.y - o->a.y) <= NEAR && gmath_fabs(o->a.x - e->b.x) <= NEAR &&
              gmath_fabs(o->b.x - e->a.x) <= NEAR);
    }
    if (!same) {
      b->out->at[n++] = *e;
    }
    if ((r = spend(b->work, 1, b->error)) != GLAY_OK) {
      return r;
    }
  }
  b->out->count = n;
  edges_sort(b->out);
  return GLAY_OK;
}

/* ---- the boundary of an outline with a margin round it ---- */

/* Whether `p` is in the area: inside the outline, or less than the margin from it. */
static bool in_grown(const Edges * outline, bool even_odd, double margin, Pt p, uint64_t * steps) {
  const double near = greater(margin - NEAR, 0);
  int winding = 0;
  bool in = false;
  const Edge * o;
  Walk w;
  walk_begin(&w, outline, p.y - margin, p.y + margin);
  while (!in && (o = walk_next(&w))) {
    in = distance2(o, p) < near * near;
    if (o->a.y <= p.y && p.y < o->b.y && cross_at(o, p.y) < p.x) {
      winding += o->dir;
    }
  }
  *steps += w.steps;
  return in || winds(winding, even_odd);
}

/* The stretch of `e`, from 0 to 1, that is nearer than `near` to `o`: it is one, as what is that near to an edge is convex. */
static bool stretch_near(const Edge * e, const Edge * o, double near, double * lo, double * hi) {
  const double dx = e->b.x - e->a.x, dy = e->b.y - e->a.y, ex = o->b.x - o->a.x, ey = o->b.y - o->a.y;
  const double a = dx * dx + dy * dy, l2 = ex * ex + ey * ey;
  const Pt end[2] = {o->a, o->b};
  *lo = 1;
  *hi = 0;
  for (int i = 0; i < 2; i++) {
    const double sx = e->a.x - end[i].x, sy = e->a.y - end[i].y;
    const double h = sx * dx + sy * dy, q = h * h - a * (sx * sx + sy * sy - near * near);
    if (q > 0) {
      const double root = gmath_sqrt(q);
      *lo = lesser(*lo, (-h - root) / a);
      *hi = greater(*hi, (-h + root) / a);
    }
  }
  if (l2 > 0) {
    /* Beside the edge itself: between the lines across its ends, and no further from its own than that. */
    const double l = gmath_sqrt(l2);
    const double u0 = ((e->a.x - o->a.x) * ex + (e->a.y - o->a.y) * ey) / l, du = (dx * ex + dy * ey) / l;
    const double v0 = ((e->a.x - o->a.x) * ey - (e->a.y - o->a.y) * ex) / l, dv = (dx * ey - dy * ex) / l;
    double s = 0, t = 1;
    const double bound[2][4] = {{u0, du, 0, l}, {v0, dv, -near, near}};
    for (int i = 0; i < 2; i++) {
      const double from = bound[i][0], by = bound[i][1], least = bound[i][2], most = bound[i][3];
      if (by == 0) {
        if (!(from > least && from < most)) {
          s = 1;
          t = 0;
        }
        continue;
      }
      s = greater(s, by > 0 ? (least - from) / by : (most - from) / by);
      t = lesser(t, by > 0 ? (most - from) / by : (least - from) / by);
    }
    if (s < t) {
      *lo = lesser(*lo, s);
      *hi = greater(*hi, t);
    }
  }
  *lo = greater(*lo, 0);
  *hi = lesser(*hi, 1);
  return *lo < *hi;
}

typedef struct Near {
  double lo, hi;
} Near;

static int by_lo(const void * x, const void * y) {
  const double a = ((const Near *)x)->lo, b = ((const Near *)y)->lo;
  return a < b ? -1 : a > b ? 1 : 0;
}

/* The parts of the segment from `p` to `q`, which is `margin` from an edge, that are that far from every other and not inside. */
static GLAY_Result grown_part(Build * b, bool even_odd, double margin, Pt p, Pt q, Near ** near, size_t * cap) {
  const double close = greater(margin - NEAR, 0);
  Edge e;
  size_t n = 0;
  double t = 0;
  uint64_t steps = 0;
  const Edge * o;
  Walk w;
  GLAY_Result r;
  memset(&e, 0, sizeof e);
  e.a = p;
  e.b = q;
  if (p.x == q.x && p.y == q.y) {
    return GLAY_OK;
  }
  double lo, hi;
  if (b->last && stretch_near(&e, b->last, close, &lo, &hi) && lo <= 0 && hi >= 1) {
    return spend(b->work, 1, b->error);
  }
  walk_begin(&w, b->from, lesser(p.y, q.y) - margin, greater(p.y, q.y) + margin);
  while ((o = walk_next(&w))) {
    void * list = *near;
    if (greater(o->a.x, o->b.x) < lesser(p.x, q.x) - margin || lesser(o->a.x, o->b.x) > greater(p.x, q.x) + margin || !stretch_near(&e, o, close, &lo, &hi)) {
      continue;
    }
    if (lo <= 0 && hi >= 1) {
      b->last = o;
      return spend(b->work, w.steps, b->error);
    }
    if ((r = grow(b->a, &list, cap, n + 1, sizeof **near, b->error)) != GLAY_OK) {
      return r;
    }
    *near = (Near *)list;
    (*near)[n].lo = lo;
    (*near)[n++].hi = hi;
  }
  steps = w.steps;
  if (n) {
    qsort(*near, n, sizeof **near, by_lo);
  }
  for (size_t i = 0; i <= n; i++) {
    const double to = i < n ? (*near)[i].lo : 1;
    if (to > t) {
      const Pt from = along(&e, t), end = along(&e, to);
      if (!in_grown(b->from, even_odd, margin, along(&e, t + (to - t) / 2), &steps) &&
          (r = edges_add(b->a, b->out, from, end, 1, b->error)) != GLAY_OK) {
        return r;
      }
    }
    t = i < n ? greater(t, (*near)[i].hi) : t;
  }
  return spend(b->work, steps, b->error);
}

static int by_point(const void * x, const void * y) {
  const Pt * a = (const Pt *)x;
  const Pt * b = (const Pt *)y;
  return a->y != b->y ? (a->y < b->y ? -1 : 1) : a->x != b->x ? (a->x < b->x ? -1 : 1) : 0;
}

/* A side at the margin on either side of each edge, and round each of its ends a polygon that just holds the circle there. */
static GLAY_Result grown(Build * b, bool even_odd, double margin) {
  const double turns = gmath_ceil(PI / gmath_acos(margin / (margin + GLAY_SHAPE_CHORD)));
  const size_t n = turns < 4 ? 4 : turns < 4096 ? (size_t)turns : 4096;
  const double radius = margin / gmath_cos(PI / (double)n);
  Near * near = NULL;
  Pt * at;
  size_t cap = 0;
  GLAY_Result r = GLAY_OK;
  if (!b->from->count) {
    return GLAY_OK;
  }
  if (!(at = (Pt *)b->a->calloc_fn(b->a->ctx, 2 * b->from->count, sizeof *at))) {
    return fail(b->error, GLAY_ERR_OOM, "Out of memory building a shape text flows in", "shape-inside");
  }
  for (size_t i = 0; i < b->from->count && r == GLAY_OK; i++) {
    const Edge * e = &b->from->at[i];
    const double dx = e->b.x - e->a.x, dy = e->b.y - e->a.y, l = gmath_sqrt(dx * dx + dy * dy);
    for (int side = -1; side <= 1 && l > 0 && r == GLAY_OK; side += 2) {
      const double nx = -dy / l * margin * side, ny = dx / l * margin * side;
      const Pt p = {e->a.x + nx, e->a.y + ny}, q = {e->b.x + nx, e->b.y + ny};
      r = grown_part(b, even_odd, margin, p, q, &near, &cap);
    }
    at[2 * i] = e->a;
    at[2 * i + 1] = e->b;
  }
  qsort(at, 2 * b->from->count, sizeof *at, by_point);
  for (size_t i = 0; i < 2 * b->from->count && r == GLAY_OK; i++) {
    if (!i || by_point(&at[i - 1], &at[i])) {
      const Pt c = at[i];
      Pt p = {c.x + radius, c.y};
      for (size_t k = 1; k <= n && r == GLAY_OK; k++) {
        const double angle = 2 * PI * (double)(k % n) / (double)n;
        const Pt q = {c.x + radius * gmath_cos(angle), c.y + radius * gmath_sin(angle)};
        r = grown_part(b, even_odd, margin, p, q, &near, &cap);
        p = q;
      }
    }
  }
  b->a->free_fn(b->a->ctx, at);
  b->a->free_fn(b->a->ctx, near);
  edges_sort(b->out);
  return r;
}

/* ---- a shape ---- */

static void extent(GLAY_WrapShape * s) {
  for (size_t i = 0; i < s->edge.count; i++) {
    const Edge * e = &s->edge.at[i];
    s->left = i ? lesser(s->left, lesser(e->a.x, e->b.x)) : lesser(e->a.x, e->b.x);
    s->top = i ? lesser(s->top, e->a.y) : e->a.y;
    s->right = i ? greater(s->right, greater(e->a.x, e->b.x)) : greater(e->a.x, e->b.x);
  }
}

GLAY_Result glay__wrap_shape_create(const GLAY_Allocator * a, const GLAY_ShapeEdges * edges, double margin, double padding, GLAY_WrapWork * work,
    GLAY_WrapShape ** out, GLAY_Error * error) {
  GLAY_WrapShape * s = (GLAY_WrapShape *)a->calloc_fn(a->ctx, 1, sizeof *s);
  GLAY_Result r = GLAY_OK;
  Build b;
  *out = NULL;
  if (!s) {
    return fail(error, GLAY_ERR_OOM, "Out of memory building a shape text flows in", "shape-inside");
  }
  gcu_atomic_size_init(&s->refs, 1);
  s->a = a;
  s->padding = padding;
  s->margin = margin > NEAR ? margin : 0;
  s->even_odd = edges->even_odd;
  for (size_t i = 0; i < edges->count && r == GLAY_OK; i++) {
    const GLAY_ShapeEdge * e = &edges->edge[i];
    const Pt p = {e->x0, e->y0}, q = {e->x1, e->y1};
    /* (NaN and what is out of all range is no outline.) */
    if (!(gmath_fabs(p.x) < 1e15 && gmath_fabs(p.y) < 1e15 && gmath_fabs(q.x) < 1e15 && gmath_fabs(q.y) < 1e15)) {
      r = fail(error, GLAY_ERR_LIMIT, "The outline text is to flow in is too large", "shape-inside");
      break;
    }
    r = edges_add(a, &s->outline, p, q, e->up ? -1 : 1, error);
  }
  edges_sort(&s->outline);
  memset(&b, 0, sizeof b);
  b.a = a;
  b.work = work;
  b.error = error;
  b.from = &s->outline;
  b.out = &s->edge;
  if (r == GLAY_OK) {
    if (s->margin > 0) {
      r = grown(&b, s->even_odd, s->margin);
    }
    else if (edges->parted) {
      s->edge = s->outline;
      memset(&s->outline, 0, sizeof s->outline);
    }
    else {
      r = boundary(&b, s->even_odd);
    }
  }
  a->free_fn(a->ctx, b.cut);
  extent(s);
  if (r != GLAY_OK) {
    glay__wrap_shape_unref(s);
    return r;
  }
  if (!(s->margin > 0)) {
    a->free_fn(a->ctx, s->outline.at);
    memset(&s->outline, 0, sizeof s->outline);
  }
  *out = s;
  return GLAY_OK;
}

GLAY_WrapShape * glay__wrap_shape_ref(GLAY_WrapShape * shape) {
  if (shape) {
    gcu_atomic_size_fetch_add(&shape->refs, 1);
  }
  return shape;
}

void glay__wrap_shape_unref(GLAY_WrapShape * shape) {
  if (shape && gcu_atomic_size_fetch_sub(&shape->refs, 1) == 1) {
    const GLAY_Allocator * a = shape->a;
    for (size_t i = 0; i < sizeof shape->turned / sizeof *shape->turned; i++) {
      glay__wrap_shape_unref(shape->turned[i]);
    }
    a->free_fn(a->ctx, shape->edge.at);
    a->free_fn(a->ctx, shape->outline.at);
    a->free_fn(a->ctx, shape);
  }
}

bool glay__wrap_shape_end(const GLAY_WrapShape * shape, double * end) {
  if (!shape->edge.count) {
    return false;
  }
  *end = shape->edge.at[shape->edge.count / 2].reach;
  return true;
}

static bool edges_equal(const Edges * a, const Edges * b) {
  if (a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    if (by_start(&a->at[i], &b->at[i])) {
      return false;
    }
  }
  return true;
}

GLAY_Result glay__wrap_pixels(const GLAY_Allocator * a, const GLAY_ShapePixels * p, GLAY_ShapeEdges * out, GLAY_Error * error) {
  size_t * open = NULL; /* by the start of a pixel: the row the side of the shape there began in, or SIZE_MAX */
  size_t cap = 0;
  GLAY_Result r = GLAY_OK;
  memset(out, 0, sizeof *out);
  out->even_odd = out->parted = true;
  if (!p->rows || !p->pixels) {
    return GLAY_OK;
  }
  if (!(open = (size_t *)a->calloc_fn(a->ctx, p->pixels + 1, sizeof *open))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading the shape of an image", "shape-inside");
  }
  for (size_t i = 0; i <= p->pixels; i++) {
    open[i] = SIZE_MAX;
  }
#define IN(ROW, PIXEL)                                                                                                                      \
  ((ROW) < p->rows && (PIXEL) < p->pixels &&                                                                                                \
      (double)p->alpha[(ptrdiff_t)(ROW) * p->row + (ptrdiff_t)(PIXEL) * p->pixel] / 255.0 > p->threshold)
#define PUT(X0, Y0, X1, Y1)                                                                                                                 \
  do {                                                                                                                                      \
    void * list = out->edge;                                                                                                                \
    if (out->count >= GLAY_SHAPE_EDGES_MAX) {                                                                                               \
      r = fail(error, GLAY_ERR_LIMIT, "The outline text is to flow in has too many segments", "shape-inside");                              \
      goto done;                                                                                                                            \
    }                                                                                                                                       \
    if ((r = grow(a, &list, &cap, out->count + 1, sizeof *out->edge, error)) != GLAY_OK) {                                                  \
      goto done;                                                                                                                            \
    }                                                                                                                                       \
    out->edge = (GLAY_ShapeEdge *)list;                                                                                                     \
    memset(&out->edge[out->count], 0, sizeof *out->edge);                                                                                   \
    out->edge[out->count].x0 = p->left + (double)(X0) * p->pixel_size;                                                                      \
    out->edge[out->count].y0 = p->top + (double)(Y0) * p->row_size;                                                                         \
    out->edge[out->count].x1 = p->left + (double)(X1) * p->pixel_size;                                                                      \
    out->edge[out->count++].y1 = p->top + (double)(Y1) * p->row_size;                                                                       \
  } while (0)
  for (size_t row = 0; row <= p->rows; row++) {
    size_t across = SIZE_MAX;
    for (size_t i = 0; i <= p->pixels; i++) {
      const bool side = IN(row, i) != (i > 0 && IN(row, i - 1));
      const bool top = i < p->pixels && IN(row, i) != (row > 0 && IN(row - 1, i));
      if (side && open[i] == SIZE_MAX) {
        open[i] = row;
      }
      else if (!side && open[i] != SIZE_MAX) {
        PUT(i, open[i], i, row);
        open[i] = SIZE_MAX;
      }
      if (top && across == SIZE_MAX) {
        across = i;
      }
      else if (!top && across != SIZE_MAX) {
        PUT(across, row, i, row);
        across = SIZE_MAX;
      }
    }
  }
#undef PUT
#undef IN
done:
  a->free_fn(a->ctx, open);
  if (r != GLAY_OK) {
    a->free_fn(a->ctx, out->edge);
    memset(out, 0, sizeof *out);
  }
  return r;
}

/* ---- a context ---- */

static GLAY_Result link(const GLAY_Allocator * a, GLAY_WrapContext * parent, GLAY_WrapShape * shape, GLAY_LogicalOffset origin,
    const GLAY_LogicalRect * rect, const GLAY_ExclusionSide * side, GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_Unit end = glay_unit_add(rect->offset.block_offset, rect->size.block_size, NULL);
  GLAY_WrapContext * w = (GLAY_WrapContext *)a->calloc_fn(a->ctx, 1, sizeof *w);
  if (!w) {
    return fail(error, GLAY_ERR_OOM, "Out of memory building a shape text flows in", "shape-inside");
  }
  gcu_atomic_size_init(&w->refs, 1);
  w->a = a;
  w->parent = glay__wrap_ref(parent);
  w->shape = glay__wrap_shape_ref(shape);
  w->origin = origin;
  w->rect = *rect;
  w->excludes = side != NULL;
  w->side = side ? *side : GLAY_EXCLUSION_BOTH;
  w->excluded = side || (parent && parent->excluded);
  w->partly = parent && parent->partly;
  if (side) {
    double reach = 0;
    end = glay_unit_min();
    if (glay__wrap_shape_end(shape, &reach)) {
      (void)glay_unit_from_px(gmath_ceil(reach / GLAY_UNIT_LEAST_PX) * GLAY_UNIT_LEAST_PX, &end, NULL);
      end = glay_unit_add(origin.block_offset, end, NULL);
    }
    w->reach = end;
  }
  w->end = parent ? glay_unit_max_of(end, parent->end) : end;
  *out = w;
  return GLAY_OK;
}

GLAY_Result glay__wrap_create(const GLAY_Allocator * a, GLAY_WrapContext * parent, GLAY_WrapShape * shape, GLAY_LogicalOffset origin,
    const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error) {
  return link(a, parent, shape, origin, rect, NULL, out, error);
}

GLAY_Result glay__wrap_exclude(const GLAY_Allocator * a, GLAY_WrapContext * parent, GLAY_WrapShape * area, GLAY_LogicalOffset origin,
    GLAY_ExclusionSide side, GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_LogicalRect rect;
  memset(&rect, 0, sizeof rect);
  rect.offset = origin;
  return link(a, parent, area, origin, &rect, &side, out, error);
}

void glay__wrap_within(GLAY_WrapContext * wrap, const GLAY_Box * box) {
  wrap->within = box;
  wrap->partly = wrap->partly || box;
}

const GLAY_Box * glay__wrap_next_within(const GLAY_WrapContext ** at) {
  const GLAY_WrapContext * w = *at;
  for (; w && w->partly && !w->within; w = w->parent) {
  }
  *at = w && w->partly ? w->parent : NULL;
  return w && w->partly ? w->within : NULL;
}

/* Seen from `at`, and whose box keeps the block size `hold` where there is one. */
static GLAY_Result view(const GLAY_Allocator * a, GLAY_WrapContext * wrap, GLAY_LogicalOffset at, const GLAY_Unit * hold, GLAY_WrapContext ** out,
    GLAY_Error * error) {
  GLAY_WrapContext * w;
  if (wrap && !wrap->shape) {
    /* One view of what the other is of. */
    at.inline_offset = glay_unit_add(at.inline_offset, wrap->origin.inline_offset, NULL);
    at.block_offset = glay_unit_add(at.block_offset, wrap->origin.block_offset, NULL);
    wrap = wrap->parent;
  }
  if (!(w = (GLAY_WrapContext *)a->calloc_fn(a->ctx, 1, sizeof *w))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory passing on what text wraps around", "wrap-flow");
  }
  gcu_atomic_size_init(&w->refs, 1);
  w->a = a;
  w->parent = glay__wrap_ref(wrap);
  w->origin = at;
  w->holds = hold != NULL;
  w->hold = hold ? *hold : glay_unit_zero();
  w->end = !wrap || glay_unit_cmp(wrap->end, glay_unit_min()) == 0 ? glay_unit_min() : glay_unit_sub(wrap->end, at.block_offset, NULL);
  w->excluded = wrap && wrap->excluded;
  w->partly = wrap && wrap->partly;
  *out = w;
  return GLAY_OK;
}

GLAY_Result glay__wrap_from(const GLAY_Allocator * a, GLAY_WrapContext * wrap, GLAY_LogicalOffset at, GLAY_WrapContext ** out,
    GLAY_Error * error) {
  *out = NULL;
  return wrap ? view(a, wrap, at, NULL, out, error) : GLAY_OK;
}

GLAY_Result glay__wrap_hold(const GLAY_Allocator * a, GLAY_WrapContext * wrap, GLAY_Unit size, GLAY_WrapContext ** out, GLAY_Error * error) {
  const GLAY_LogicalOffset none = {glay_unit_zero(), glay_unit_zero()};
  return view(a, wrap, none, &size, out, error);
}

bool glay__wrap_held(const GLAY_WrapContext * wrap, GLAY_Unit * size) {
  if (!wrap || !wrap->holds) {
    return false;
  }
  *size = wrap->hold;
  return true;
}

GLAY_WrapContext * glay__wrap_outer(GLAY_WrapContext * wrap, size_t links) {
  for (; links && wrap; links--) {
    wrap = wrap->parent;
  }
  return wrap;
}

/* The links of a context, and what to take from their places to have them from where it is seen. */
typedef struct Links {
  const GLAY_WrapContext * at;
  GLAY_LogicalOffset by;
} Links;

/* On to a link, from one a step above it. */
static void links_seek(Links * l) {
  for (; l->at && !l->at->shape; l->at = l->at->parent) {
    l->by.inline_offset = glay_unit_add(l->by.inline_offset, l->at->origin.inline_offset, NULL);
    l->by.block_offset = glay_unit_add(l->by.block_offset, l->at->origin.block_offset, NULL);
  }
}

static Links links_of(const GLAY_WrapContext * wrap) {
  Links l;
  memset(&l, 0, sizeof l);
  l.at = wrap;
  links_seek(&l);
  return l;
}

static void links_next(Links * l) {
  l->at = l->at->parent;
  links_seek(l);
}

static GLAY_LogicalOffset from_there(const Links * l, GLAY_LogicalOffset at) {
  at.inline_offset = glay_unit_sub(at.inline_offset, l->by.inline_offset, NULL);
  at.block_offset = glay_unit_sub(at.block_offset, l->by.block_offset, NULL);
  return at;
}

/* ---- another writing mode ---- */

static Pt turn_point(const GLAY_WrapTurn * t, Pt p) {
  const Pt q = {t->xx * p.x + t->xy * p.y, t->yx * p.x + t->yy * p.y};
  return q;
}

static GLAY_Result turn_edges(const GLAY_Allocator * a, const Edges * from, const GLAY_WrapTurn * t, Edges * to, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < from->count && r == GLAY_OK; i++) {
    r = edges_add(a, to, turn_point(t, from->at[i].a), turn_point(t, from->at[i].b), from->at[i].dir, error);
  }
  edges_sort(to);
  return r;
}

/* `shape` turned: borrowed from it. */
static GLAY_Result turn_shape(GLAY_WrapShape * shape, const GLAY_WrapTurn * t, GLAY_WrapShape ** out, GLAY_Error * error) {
  GLAY_WrapShape ** const kept = &shape->turned[(t->xy ? 4 : 0) + (t->xx + t->xy < 0 ? 2 : 0) + (t->yx + t->yy < 0 ? 1 : 0)];
  GLAY_WrapShape * s;
  GLAY_Result r;
  if (!*kept) {
    if (!(s = (GLAY_WrapShape *)shape->a->calloc_fn(shape->a->ctx, 1, sizeof *s))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory turning a shape text flows in", "writing-mode");
    }
    gcu_atomic_size_init(&s->refs, 1);
    s->a = shape->a;
    s->padding = shape->padding;
    s->margin = shape->margin;
    s->even_odd = shape->even_odd;
    if ((r = turn_edges(s->a, &shape->edge, t, &s->edge, error)) != GLAY_OK || (r = turn_edges(s->a, &shape->outline, t, &s->outline, error)) != GLAY_OK) {
      glay__wrap_shape_unref(s);
      return r;
    }
    extent(s);
    *kept = s;
  }
  *out = *kept;
  return GLAY_OK;
}

static GLAY_LogicalOffset turn_offset(const GLAY_WrapTurn * t, GLAY_LogicalOffset p, GLAY_LogicalOffset corner) {
  const GLAY_Unit x = glay_unit_sub(p.inline_offset, corner.inline_offset, NULL), y = glay_unit_sub(p.block_offset, corner.block_offset, NULL);
  const GLAY_Unit along = t->xy ? y : x, down = t->xy ? x : y, zero = glay_unit_zero();
  const GLAY_LogicalOffset q = {t->xx + t->xy < 0 ? glay_unit_sub(zero, along, NULL) : along, t->yx + t->yy < 0 ? glay_unit_sub(zero, down, NULL) : down};
  return q;
}

GLAY_Result glay__wrap_turn(const GLAY_Allocator * a, GLAY_WrapContext * wrap, const GLAY_WrapTurn * turn, GLAY_LogicalOffset corner,
    GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_WrapContext * made = NULL;
  Links * list;
  size_t count = 0;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  for (Links l = links_of(wrap); l.at; links_next(&l)) {
    count++;
  }
  if (!count) {
    return GLAY_OK;
  }
  if (!(list = (Links *)a->calloc_fn(a->ctx, count, sizeof *list))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory turning what text wraps around", "writing-mode");
  }
  count = 0;
  for (Links l = links_of(wrap); l.at; links_next(&l)) {
    list[count++] = l;
  }
  while (count && r == GLAY_OK) {
    const Links * l = &list[--count];
    GLAY_WrapContext * next = NULL;
    GLAY_WrapShape * shape = NULL;
    GLAY_LogicalOffset end = from_there(l, l->at->rect.offset);
    GLAY_LogicalRect rect;
    rect.offset = turn_offset(turn, end, corner);
    end.inline_offset = glay_unit_add(end.inline_offset, l->at->rect.size.inline_size, NULL);
    end.block_offset = glay_unit_add(end.block_offset, l->at->rect.size.block_size, NULL);
    end = turn_offset(turn, end, corner);
    rect.size.inline_size = glay_unit_sub(glay_unit_max_of(rect.offset.inline_offset, end.inline_offset), glay_unit_min_of(rect.offset.inline_offset, end.inline_offset), NULL);
    rect.size.block_size = glay_unit_sub(glay_unit_max_of(rect.offset.block_offset, end.block_offset), glay_unit_min_of(rect.offset.block_offset, end.block_offset), NULL);
    rect.offset.inline_offset = glay_unit_min_of(rect.offset.inline_offset, end.inline_offset);
    rect.offset.block_offset = glay_unit_min_of(rect.offset.block_offset, end.block_offset);
    if ((r = turn_shape(l->at->shape, turn, &shape, error)) == GLAY_OK) {
      r = link(a, made, shape, turn_offset(turn, from_there(l, l->at->origin), corner), &rect, l->at->excludes ? &l->at->side : NULL, &next, error);
    }
    if (r == GLAY_OK && l->at->within) {
      glay__wrap_within(next, l->at->within);
    }
    glay__wrap_unref(made);
    made = next;
  }
  a->free_fn(a->ctx, list);
  *out = made;
  return r;
}

/* Whether `box`, an inline box or NULL, is `within` or in it. */
static bool is_within(const GLAY_Box * box, const GLAY_Box * within) {
  while (box && box != within && (glay_box_anonymous(box) || glay_box_node(box) != glay_box_node(within) || glay_box_pseudo(box) != glay_box_pseudo(within))) {
    box = glay_box_parent(box);
  }
  return box;
}

GLAY_Result glay__wrap_open(const GLAY_Allocator * a, GLAY_WrapContext * wrap, const GLAY_Box * box, GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_WrapContext * made = NULL;
  const GLAY_WrapContext ** list;
  size_t count = 0;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  if (!wrap || !wrap->partly) {
    *out = glay__wrap_ref(wrap);
    return GLAY_OK;
  }
  for (const GLAY_WrapContext * w = wrap; w; w = w->parent) {
    count++;
  }
  if (!(list = (const GLAY_WrapContext **)a->calloc_fn(a->ctx, count, sizeof *list))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory passing on what text wraps around", "wrap-flow");
  }
  count = 0;
  for (const GLAY_WrapContext * w = wrap; w; w = w->parent) {
    list[count++] = w;
  }
  while (count && r == GLAY_OK) {
    const GLAY_WrapContext * w = list[--count];
    GLAY_WrapContext * next = NULL;
    if (w->within && !is_within(box, w->within)) {
      continue;
    }
    r = w->shape ? link(a, made, w->shape, w->origin, &w->rect, w->excludes ? &w->side : NULL, &next, error)
                 : view(a, made, w->origin, w->holds ? &w->hold : NULL, &next, error);
    glay__wrap_unref(made);
    made = next;
  }
  a->free_fn(a->ctx, list);
  *out = made;
  return r;
}

GLAY_WrapContext * glay__wrap_ref(GLAY_WrapContext * wrap) {
  if (wrap) {
    gcu_atomic_size_fetch_add(&wrap->refs, 1);
  }
  return wrap;
}

void glay__wrap_unref(GLAY_WrapContext * wrap) {
  while (wrap && gcu_atomic_size_fetch_sub(&wrap->refs, 1) == 1) {
    GLAY_WrapContext * parent = wrap->parent;
    glay__wrap_shape_unref(wrap->shape);
    wrap->a->free_fn(wrap->a->ctx, wrap);
    wrap = parent;
  }
}

static bool offset_equal(const GLAY_LogicalOffset * a, const GLAY_LogicalOffset * b) {
  return glay_unit_cmp(a->inline_offset, b->inline_offset) == 0 && glay_unit_cmp(a->block_offset, b->block_offset) == 0;
}

bool glay__wrap_equal(const GLAY_WrapContext * a, const GLAY_WrapContext * b) {
  Links x = links_of(a), y = links_of(b);
  GLAY_Unit p = glay_unit_zero(), q = p;
  if (glay__wrap_held(a, &p) != glay__wrap_held(b, &q) || glay_unit_cmp(p, q) != 0) {
    return false;
  }
  for (; x.at || y.at; links_next(&x), links_next(&y)) {
    GLAY_LogicalOffset o[2], r[2];
    if (x.at == y.at && offset_equal(&x.by, &y.by)) {
      return true;
    }
    a = x.at;
    b = y.at;
    if (!a || !b || a->excludes != b->excludes || a->side != b->side || a->within != b->within) {
      return false;
    }
    o[0] = from_there(&x, a->origin);
    o[1] = from_there(&y, b->origin);
    r[0] = from_there(&x, a->rect.offset);
    r[1] = from_there(&y, b->rect.offset);
    if (!offset_equal(&o[0], &o[1]) || !offset_equal(&r[0], &r[1]) ||
        glay_unit_cmp(a->rect.size.inline_size, b->rect.size.inline_size) != 0 ||
        glay_unit_cmp(a->rect.size.block_size, b->rect.size.block_size) != 0) {
      return false;
    }
    if (a->shape != b->shape && (a->shape->padding != b->shape->padding || a->shape->margin != b->shape->margin ||
                                    a->shape->even_odd != b->shape->even_odd || !edges_equal(&a->shape->edge, &b->shape->edge) ||
                                    !edges_equal(&a->shape->outline, &b->shape->outline))) {
      return false;
    }
  }
  return true;
}

GLAY_Unit glay__wrap_end(const GLAY_WrapContext * wrap) {
  return wrap ? wrap->end : glay_unit_min();
}

GLAY_Result glay__wrap_lower(const GLAY_WrapContext * wrap, GLAY_Unit from, GLAY_WrapWork * work, GLAY_Unit * next, GLAY_Error * error) {
  uint64_t steps = 1;
  *next = glay_unit_add(from, glay_unit_from_px_int(1, NULL), NULL);
  for (Links l = links_of(wrap); l.at && l.at->excluded; links_next(&l), steps++) {
    const GLAY_Unit end = l.at->excludes ? glay_unit_sub(l.at->reach, l.by.block_offset, NULL) : *next;
    if (glay_unit_cmp(end, from) > 0) {
      *next = glay_unit_min_of(*next, end);
    }
  }
  return spend(work, steps, error);
}

/* ---- the room over a band ---- */

/* How far toward line-right (`sign` 1) or line-left (-1) what is `r` from `e` or nearer reaches between the block positions `y0` and `y1`,
   times `sign`; it does reach into the band. The side is a curve that goes out and then back: an arc round the edge's start, the edge's own
   direction, an arc round its end. So it is furthest where it is furthest of all, or at the end of the band nearest to that. */
static double furthest(const Edge * e, double r, double y0, double y1, double sign) {
  const Pt a = {e->a.x * sign, e->a.y}, b = {e->b.x * sign, e->b.y};
  const double dx = b.x - a.x, dy = b.y - a.y, l = gmath_sqrt(dx * dx + dy * dy);
  const double lo = dx > 0 ? b.y : a.y, hi = dx >= 0 ? b.y : a.y; /* where the furthest of all is */
  const double y = y1 < lo ? y1 : y0 > hi ? y0 : greater(lo, y0);
  double nx, ny, d;
  Pt c;
  if (!(dy > 0)) {
    c = dx >= 0 ? b : a;
  }
  else {
    nx = dy / l * r;
    ny = -dx / l * r;
    if (y >= a.y + ny && y <= b.y + ny) {
      return a.x + nx + dx * ((y - a.y - ny) / dy);
    }
    c = y < a.y + ny ? a : b;
  }
  d = r * r - (y - c.y) * (y - c.y);
  return c.x + (d > 0 ? gmath_sqrt(d) : 0);
}

static int by_from(const void * x, const void * y) {
  const double a = ((const GLAY_WrapSpan *)x)->from, b = ((const GLAY_WrapSpan *)y)->from;
  return a < b ? -1 : a > b ? 1 : 0;
}

static int by_cross(const void * x, const void * y) {
  const Cross * a = (const Cross *)x;
  const Cross * b = (const Cross *)y;
  return a->at < b->at ? -1 : a->at > b->at ? 1 : a->dir - b->dir;
}

static GLAY_Result span_add(GLAY_WrapRoom * room, GLAY_WrapSpan ** at, size_t * cap, size_t * n, double from, double to, GLAY_Error * error) {
  void * list = *at;
  GLAY_Result r = grow(room->a, &list, cap, *n + 1, sizeof **at, error);
  if (r == GLAY_OK) {
    *at = (GLAY_WrapSpan *)list;
    (*at)[*n].from = from;
    (*at)[(*n)++].to = to;
  }
  return r;
}

/* In `room->cut`, merged and in order, what lines between `y0` and `y1` (in the shape's coordinates) may not cover, `*count` stretches:
   what is outside of the outermost is not free either, but where they are to keep out of the shape (`outside`). */
static GLAY_Result shape_cuts(const GLAY_WrapShape * s, bool outside, double y0, double y1, GLAY_WrapRoom * room, size_t * count, GLAY_WrapWork * work,
    GLAY_Error * error) {
  const double mid = y0 + (y1 - y0) / 2;
  const bool grown = s->margin > 0;
  const Edge * e;
  size_t n = 0, crosses = 0, m = 0, k = 0;
  uint64_t steps;
  int winding = 0;
  Walk w;
  GLAY_Result r;
  walk_begin(&w, &s->edge, y0 - s->padding, y1 + s->padding);
  while ((e = walk_next(&w))) {
    if (!(e->a.y - s->padding < y1 - NEAR && e->b.y + s->padding > y0 + NEAR)) {
      continue; /* it touches an end of the band */
    }
    if ((r = span_add(room, &room->cut, &room->cut_cap, &n, -furthest(e, s->padding, y0, y1, -1), furthest(e, s->padding, y0, y1, 1), error)) !=
        GLAY_OK) {
      return r;
    }
  }
  steps = w.steps + n;
  if (!grown) {
    walk_begin(&w, &s->edge, mid, mid);
    while ((e = walk_next(&w))) {
      void * list = room->cross;
      if (!(e->a.y <= mid && mid < e->b.y)) {
        continue;
      }
      if ((r = grow(room->a, &list, &room->cross_cap, crosses + 1, sizeof *room->cross, error)) != GLAY_OK) {
        return r;
      }
      room->cross = (Cross *)list;
      room->cross[crosses].at = cross_at(e, mid);
      room->cross[crosses++].dir = e->dir;
    }
    steps += w.steps + crosses;
    if (crosses) {
      qsort(room->cross, crosses, sizeof *room->cross, by_cross);
    }
  }
  if (n) {
    qsort(room->cut, n, sizeof *room->cut, by_from);
  }
  for (size_t i = 0; i < n; i++) {
    const GLAY_WrapSpan next = room->cut[i];
    if (m && next.from <= room->cut[m - 1].to + NEAR) {
      room->cut[m - 1].to = greater(room->cut[m - 1].to, next.to);
      continue;
    }
    if (m) {
      /* What is between has no edge: is it in the area? */
      const Pt p = {room->cut[m - 1].to + (next.from - room->cut[m - 1].to) / 2, mid};
      bool in;
      if (grown) {
        in = in_grown(&s->outline, s->even_odd, s->margin, p, &steps);
      }
      else {
        for (; k < crosses && room->cross[k].at < p.x; k++) {
          winding++;
        }
        in = winds(winding, true);
      }
      if (in == outside) {
        room->cut[m - 1].to = greater(room->cut[m - 1].to, next.to);
        continue;
      }
    }
    room->cut[m++] = next;
  }
  *count = m;
  return spend(work, steps, error);
}

/* The next whole unit at or after a position, and the last at or before one; but one is at a whole unit that is no further past it than a
   chord may take it from its curve. */
#define AT_UNIT (2 * GLAY_SHAPE_CHORD)
static double unit_up(double v) {
  return gmath_ceil((v - AT_UNIT) / GLAY_UNIT_LEAST_PX) * GLAY_UNIT_LEAST_PX;
}

static double unit_down(double v) {
  return gmath_floor((v + AT_UNIT) / GLAY_UNIT_LEAST_PX) * GLAY_UNIT_LEAST_PX;
}

/* What an exclusion whose area is in the `count` stretches of `room->cut` keeps `line` out of, in their place: with the empty sides of it. */
static size_t exclusion_cuts(const GLAY_WrapContext * wrap, const GLAY_WrapLine * line, double dx, GLAY_WrapRoom * room, size_t count) {
  bool left = true, right = true; /* where lines may be */
  if (!count) {
    return 0;
  }
  switch (wrap->side) {
    case GLAY_EXCLUSION_BOTH:
      return count;
    case GLAY_EXCLUSION_INLINE_START:
    case GLAY_EXCLUSION_INLINE_END:
      left = (wrap->side == GLAY_EXCLUSION_INLINE_START) != line->leftward;
      right = !left;
      break;
    case GLAY_EXCLUSION_MINIMUM:
    case GLAY_EXCLUSION_MAXIMUM: {
      /* "The edge of the exclusion with the smallest available space within the flow content's containing block": of the whole area, so that
         all lines beside it are on one side. Of two sides alike it is the start. */
      const double before = greater(wrap->shape->left + dx - line->from, 0), after = greater(line->to - wrap->shape->right - dx, 0);
      left = gmath_fabs(before - after) < NEAR ? !line->leftward : (before < after) == (wrap->side == GLAY_EXCLUSION_MINIMUM);
      right = !left;
      break;
    }
    case GLAY_EXCLUSION_NEITHER:
      left = right = false;
      break;
  }
  room->cut[0].from = left ? room->cut[0].from : -DBL_MAX;
  room->cut[0].to = right ? room->cut[count - 1].to : DBL_MAX;
  return 1;
}

GLAY_Result glay__wrap_room(const GLAY_WrapContext * wrap, const GLAY_WrapLine * line, double top, double size, double from, double to, GLAY_WrapRoom * room,
    GLAY_WrapWork * work, GLAY_Error * error) {
  const double bottom = top + (size > 0 ? size : GLAY_UNIT_LEAST_PX);
  GLAY_Result r;
  room->count = 0;
  if ((r = span_add(room, &room->span, &room->cap, &room->count, from, to, error)) != GLAY_OK) {
    return r;
  }
  for (Links l = links_of(wrap); l.at && room->count; links_next(&l)) {
    const GLAY_LogicalOffset content = from_there(&l, l.at->rect.offset), origin = from_there(&l, l.at->origin);
    const double y = glay_unit_to_px(content.block_offset), x = glay_unit_to_px(content.inline_offset);
    wrap = l.at;
    const double y0 = wrap->excludes ? top : greater(top, y);
    const double y1 = wrap->excludes ? bottom : lesser(bottom, y + glay_unit_to_px(wrap->rect.size.block_size));
    const double left = x, right = x + glay_unit_to_px(wrap->rect.size.inline_size);
    const double dx = glay_unit_to_px(origin.inline_offset), dy = glay_unit_to_px(origin.block_offset);
    size_t cuts = 0, n = 0;
    const GLAY_WrapPart * part = NULL;
    GLAY_WrapSpan * swap;
    if (wrap->within) {
      size_t p = 0;
      while (p < line->parts && line->part[p].box != wrap->within) {
        p++;
      }
      if (p == line->parts) {
        continue;
      }
      part = &line->part[p];
    }
    if (!(y1 - y0 > NEAR) || (!wrap->excludes && !(right > left))) {
      continue;
    }
    if ((r = shape_cuts(wrap->shape, wrap->excludes, y0 - dy, y1 - dy, room, &cuts, work, error)) != GLAY_OK) {
      return r;
    }
    cuts = wrap->excludes ? exclusion_cuts(wrap, line, dx, room, cuts) : cuts;
    for (size_t i = 0; i < room->count; i++) {
      double at = room->span[i].from;
      const double end = room->span[i].to;
      /* The stretches that are not free: from the content box's edge to the end of the first cut, each cut, and from the start of the
         last to the other edge; with no cut at all, the content box. */
      for (size_t k = 0; k < (cuts || wrap->excludes ? cuts : 1) && at < end; k++) {
        double lo = wrap->excludes ? room->cut[k].from + dx : k ? greater(room->cut[k].from + dx, left) : left;
        double hi = wrap->excludes ? room->cut[k].to + dx : k + 1 < cuts ? lesser(room->cut[k].to + dx, right) : right;
        if (part) {
          lo = part->leftward ? lo : greater(lo, part->begin);
          hi = part->leftward ? lesser(hi, part->begin) : hi;
          if (part->leftward ? hi - part->end < GLAY_UNIT_LEAST_PX : part->end - lo < GLAY_UNIT_LEAST_PX) {
            continue;
          }
        }
        if (!(lo < hi) || hi <= at) {
          continue;
        }
        if (lo > at && (r = span_add(room, &room->other, &room->other_cap, &n, at, lesser(lo, end), error)) != GLAY_OK) {
          return r;
        }
        at = greater(at, hi);
      }
      if (at < end && (r = span_add(room, &room->other, &room->other_cap, &n, at, end, error)) != GLAY_OK) {
        return r;
      }
    }
    if ((r = spend(work, room->count + cuts, error)) != GLAY_OK) {
      return r;
    }
    swap = room->span;
    room->span = room->other;
    room->other = swap;
    const size_t cap = room->cap;
    room->cap = room->other_cap;
    room->other_cap = cap;
    room->count = n;
  }
  size_t kept = 0;
  for (size_t i = 0; i < room->count; i++) {
    const GLAY_WrapSpan s = {unit_up(room->span[i].from), unit_down(room->span[i].to)};
    if (s.to > s.from) {
      room->span[kept++] = s;
    }
  }
  room->count = kept;
  return GLAY_OK;
}

void glay__wrap_room_free(GLAY_WrapRoom * room) {
  if (room->a) {
    room->a->free_fn(room->a->ctx, room->span);
    room->a->free_fn(room->a->ctx, room->other);
    room->a->free_fn(room->a->ctx, room->cut);
    room->a->free_fn(room->a->ctx, room->cross);
  }
  memset(room, 0, sizeof *room);
}
