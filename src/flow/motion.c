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
 * Motion paths (design.md §12, "Motion paths"): the offset transform of a box whose `offset-path` is not `none` (Motion
 * Path 1). The path is built from `ray()`, a basic shape (`path()`, `shape()`, `circle()`, `ellipse()`, `inset()` and
 * the rectangles markup computes to it, `polygon()`) or a `<coord-box>` alone, in the border-box coordinates of the
 * box's containing block, as segments: straight lines, cubic Béziers (a quadratic is raised to one) and elliptical arcs
 * in centre form (SVG 2's implementation notes). A distance along it is found by arc length, measured by subdividing
 * each curve until a rigorous bracket of its length is narrow enough (`measure()`); the point there and the path's
 * direction give the translation and the rotation. Everything is IEEE double arithmetic and Ghoti Math's functions, so
 * the result is the same on every host.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include "flow_internal.h"
#include "outline.h"
#include "shape_outside.h"
#include "../style/length_internal.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* The deepest a curve is halved. A piece this deep spans 2^-48 of its curve's parameter. */
#define DEPTH_MAX 48

/* ---- length along a path ---- */

/* The tolerance of measure(): the length of the whole path is found to within `eps`, `eps` being 2^-14 px or 2^-30 of
   the sum of the segments' upper bounds (`upper`), whichever is more. A piece of a curve is accepted when its bracket
   [L, U] (chord, and control polygon or tangent polyline) is no wider than eps * U / upper, or than `budget` (eps over
   the number of pieces measurement starts from) halved for each level it is below them. The first sums over the
   accepted pieces to at most eps (the pieces' polygons are no longer than the curves' own), the second, a binary tree's
   leaves, to at most `budget` for each starting piece: the second catches a cusp, whose pieces stay as bent however
   small. Each piece counts as the middle of its bracket, so the length is within eps of the true one. */
typedef struct Tol {
  double eps, upper, budget;
} Tol;

static bool accept(const Tol * t, double lo, double hi, double budget, int depth) {
  double d = hi - lo;
  return !(d > 0) || d <= t->eps * hi / t->upper || d <= budget || depth >= DEPTH_MAX;
}

/* A walk over a segment's accepted pieces in order: summing their lengths, or stopping at the one where the running sum
   passes `target` (`locate`). */
typedef struct Walk {
  const Tol * t;
  bool locate;
  double target, acc;
  bool found;
  double ua, ub, lo, hi; /* the piece found: its parameters, its bracket */
} Walk;

static bool leaf(Walk * w, double lo, double hi, double ua, double ub) {
  double e = (lo + hi) / 2;
  if (w->locate && w->acc + e > w->target) {
    w->found = true;
    w->ua = ua;
    w->ub = ub;
    w->lo = lo;
    w->hi = hi;
    return true;
  }
  w->acc += e;
  return false;
}

/* A cubic piece q (four points) spanning parameters ua..ub of its segment. */
static bool walk_cubic(Walk * w, const double q[8], double ua, double ub, double budget, int depth) {
  double lo = glay__outline_hyp(q[6] - q[0], q[7] - q[1]);
  double hi = glay__outline_hyp(q[2] - q[0], q[3] - q[1]) + glay__outline_hyp(q[4] - q[2], q[5] - q[3]) +
      glay__outline_hyp(q[6] - q[4], q[7] - q[5]);
  double a[8], b[8], um = (ua + ub) / 2;
  if (accept(w->t, lo, hi, budget, depth)) {
    return leaf(w, lo, hi, ua, ub);
  }
  /* de Casteljau at the middle. */
  for (int k = 0; k < 2; k++) {
    double p01 = (q[k] + q[2 + k]) / 2, p12 = (q[2 + k] + q[4 + k]) / 2, p23 = (q[4 + k] + q[6 + k]) / 2;
    double p012 = (p01 + p12) / 2, p123 = (p12 + p23) / 2, m = (p012 + p123) / 2;
    a[k] = q[k];
    a[2 + k] = p01;
    a[4 + k] = p012;
    a[6 + k] = m;
    b[k] = m;
    b[2 + k] = p123;
    b[4 + k] = p23;
    b[6 + k] = q[6 + k];
  }
  return walk_cubic(w, a, ua, um, budget / 2, depth + 1) || walk_cubic(w, b, um, ub, budget / 2, depth + 1);
}

/* The tangent polyline of an arc piece ta..tb (at most a quarter turn of the ellipse's parameter): from its start to
   where the tangents at its ends meet, then to its end. The arc is convex and inside that triangle, so it is no longer. */
static double arc_upper(const GLAY_OutlineSeg * s, double ta, double tb) {
  double m = (ta + tb) / 2, h = (tb - ta) / 2, ch = gmath_cos(h);
  double lx = s->rx * gmath_cos(m) / ch, ly = s->ry * gmath_sin(m) / ch;
  double tx = s->cx + lx * s->co - ly * s->si, ty = s->cy + lx * s->si + ly * s->co;
  double ax, ay, bx, by;
  glay__outline_arc_point(s, ta, &ax, &ay);
  glay__outline_arc_point(s, tb, &bx, &by);
  return glay__outline_hyp(tx - ax, ty - ay) + glay__outline_hyp(bx - tx, by - ty);
}

static bool walk_arc(Walk * w, const GLAY_OutlineSeg * s, double ta, double tb, double budget, int depth) {
  double ax, ay, bx, by, lo, hi, tm = (ta + tb) / 2;
  glay__outline_arc_point(s, ta, &ax, &ay);
  glay__outline_arc_point(s, tb, &bx, &by);
  lo = glay__outline_hyp(bx - ax, by - ay);
  hi = arc_upper(s, ta, tb);
  if (accept(w->t, lo, hi, budget, depth)) {
    return leaf(w, lo, hi, ta, tb);
  }
  return walk_arc(w, s, ta, tm, budget / 2, depth + 1) || walk_arc(w, s, tm, tb, budget / 2, depth + 1);
}

static bool circular(const GLAY_OutlineSeg * s) {
  return s->kind == GLAY_OUTLINE_ARC && s->rx == s->ry;
}

/* An elliptical arc in at most quarter turns of its parameter. */
static int arc_pieces(const GLAY_OutlineSeg * s) {
  int k = 1;
  while (k < 8 && (double)k * (GLAY_OUTLINE_PI / 2) < gmath_fabs(s->dt)) {
    k++;
  }
  return k;
}

static void cubic_points(const GLAY_OutlineSeg * s, double q[8]) {
  q[0] = s->x0;
  q[1] = s->y0;
  q[2] = s->c[0];
  q[3] = s->c[1];
  q[4] = s->c[2];
  q[5] = s->c[3];
  q[6] = s->x1;
  q[7] = s->y1;
}

/* A bound on a segment's length no smaller than it, and how many pieces measuring it starts from. */
static double seg_upper(const GLAY_OutlineSeg * s, int * roots) {
  switch (s->kind) {
  case GLAY_OUTLINE_LINE:
    return glay__outline_hyp(s->x1 - s->x0, s->y1 - s->y0);
  case GLAY_OUTLINE_CUBIC:
    *roots += 1;
    return glay__outline_hyp(s->c[0] - s->x0, s->c[1] - s->y0) + glay__outline_hyp(s->c[2] - s->c[0], s->c[3] - s->c[1]) +
        glay__outline_hyp(s->x1 - s->c[2], s->y1 - s->c[3]);
  default:
    if (circular(s)) {
      return s->rx * gmath_fabs(s->dt);
    }
    {
      int k = arc_pieces(s);
      double sum = 0;
      for (int i = 0; i < k; i++) {
        sum += arc_upper(s, s->t0 + s->dt * i / k, s->t0 + s->dt * (i + 1) / k);
      }
      *roots += k;
      return sum;
    }
  }
}

/* Walk segment `s`'s pieces (a cubic or a non-circular arc). */
static void walk_seg(Walk * w, const GLAY_OutlineSeg * s) {
  if (s->kind == GLAY_OUTLINE_CUBIC) {
    double q[8];
    cubic_points(s, q);
    (void)walk_cubic(w, q, 0, 1, w->t->budget, 0);
    return;
  }
  {
    int k = arc_pieces(s);
    for (int i = 0; i < k; i++) {
      if (walk_arc(w, s, s->t0 + s->dt * i / k, s->t0 + s->dt * (i + 1) / k, w->t->budget, 0)) {
        return;
      }
    }
  }
}

/* Every segment's length, and the path's (`*total`). */
static double measure(GLAY_Outline * p, Tol * t) {
  int roots = 0;
  double total = 0;
  t->upper = 0;
  for (size_t i = 0; i < p->n; i++) {
    t->upper += seg_upper(&p->seg[i], &roots);
  }
  t->eps = glay__outline_greater(1.0 / 16384.0, t->upper / 1073741824.0);
  t->budget = t->eps / (roots > 0 ? roots : 1);
  for (size_t i = 0; i < p->n; i++) {
    GLAY_OutlineSeg * s = &p->seg[i];
    if (s->kind == GLAY_OUTLINE_LINE) {
      s->len = glay__outline_hyp(s->x1 - s->x0, s->y1 - s->y0);
    }
    else if (circular(s)) {
      s->len = s->rx * gmath_fabs(s->dt);
    }
    else if (!(t->upper > 0)) {
      s->len = 0;
    }
    else {
      Walk w;
      memset(&w, 0, sizeof w);
      w.t = t;
      walk_seg(&w, s);
      s->len = w.acc;
    }
    total += s->len;
  }
  return total;
}

/* The point at parameter u of a segment (a cubic's 0..1, an arc's its angle). */
static void seg_point(const GLAY_OutlineSeg * s, double u, double * x, double * y) {
  if (s->kind == GLAY_OUTLINE_CUBIC) {
    double v = 1 - u, b0 = v * v * v, b1 = 3 * v * v * u, b2 = 3 * v * u * u, b3 = u * u * u;
    *x = b0 * s->x0 + b1 * s->c[0] + b2 * s->c[2] + b3 * s->x1;
    *y = b0 * s->y0 + b1 * s->c[1] + b2 * s->c[3] + b3 * s->y1;
  }
  else {
    glay__outline_arc_point(s, u, x, y);
  }
}

/* The direction a cubic moves in at u: its first derivative that is not zero, with the sign the side it is taken from
   gives it (`side`: -1 coming in to u, 1 going out, 0 through it). Through a cusp (the first derivative zero, the second
   not: the curve comes in along -B'' and goes out along B'') the direction is "between the incoming and outgoing", and
   both of those are opposite: it is taken a quarter turn counter-clockwise on the screen from the outgoing one. */
static GLAY_OutlineDir cubic_direction(const GLAY_OutlineSeg * s, double u, int side) {
  double p0x = s->x0, p0y = s->y0, p1x = s->c[0], p1y = s->c[1], p2x = s->c[2], p2y = s->c[3], p3x = s->x1, p3y = s->y1;
  double v = 1 - u;
  double d1x = 3 * (v * v * (p1x - p0x) + 2 * v * u * (p2x - p1x) + u * u * (p3x - p2x));
  double d1y = 3 * (v * v * (p1y - p0y) + 2 * v * u * (p2y - p1y) + u * u * (p3y - p2y));
  double d2x = 6 * (v * (p2x - 2 * p1x + p0x) + u * (p3x - 2 * p2x + p1x));
  double d2y = 6 * (v * (p2y - 2 * p1y + p0y) + u * (p3y - 2 * p2y + p1y));
  double d3x = 6 * (p3x - 3 * p2x + 3 * p1x - p0x), d3y = 6 * (p3y - 3 * p2y + 3 * p1y - p0y);
  if (d1x != 0 || d1y != 0) {
    return glay__outline_unit(d1x, d1y);
  }
  if (d2x != 0 || d2y != 0) {
    if (side < 0) {
      return glay__outline_unit(-d2x, -d2y);
    }
    if (side > 0) {
      return glay__outline_unit(d2x, d2y);
    }
    return glay__outline_unit(d2y, -d2x);
  }
  return glay__outline_unit(d3x, d3y);
}

static GLAY_OutlineDir arc_direction(const GLAY_OutlineSeg * s, double t) {
  double ct = gmath_cos(t), st = gmath_sin(t), g = s->dt < 0 ? -1.0 : 1.0;
  double dx = (-s->rx * st * s->co - s->ry * ct * s->si) * g, dy = (-s->rx * st * s->si + s->ry * ct * s->co) * g;
  return glay__outline_unit(dx, dy);
}

/* The direction at the start (`end` false) or the end of a segment of nonzero length (SVG 2, "Path directionality"). */
static GLAY_OutlineDir seg_direction(const GLAY_OutlineSeg * s, bool end) {
  switch (s->kind) {
  case GLAY_OUTLINE_LINE:
    return glay__outline_unit(s->x1 - s->x0, s->y1 - s->y0);
  case GLAY_OUTLINE_CUBIC:
    return cubic_direction(s, end ? 1.0 : 0.0, end ? -1 : 1);
  default:
    return arc_direction(s, end ? s->t0 + s->dt : s->t0);
  }
}

/* The point `tau` along segment `s` (0 < tau < s->len), and the direction there. In the piece measure() counted it in
   (spanning ua..ub, bracket [lo, hi]), the length from the piece's start to u is at least the chord to u and at most hi
   less the chord from u to the piece's end; the middle of those is within (hi - lo) / 2 of it, and bisection finds the u
   where that middle is `tau` less what came before the piece. */
static void seg_at(const Tol * t, const GLAY_OutlineSeg * s, double tau, double * x, double * y, GLAY_OutlineDir * dir) {
  if (s->kind == GLAY_OUTLINE_LINE) {
    double f = tau / s->len;
    *x = s->x0 + (s->x1 - s->x0) * f;
    *y = s->y0 + (s->y1 - s->y0) * f;
    *dir = seg_direction(s, false);
    return;
  }
  if (circular(s)) {
    double u = s->t0 + (s->dt < 0 ? -tau : tau) / s->rx;
    glay__outline_arc_point(s, u, x, y);
    *dir = arc_direction(s, u);
    return;
  }
  {
    Walk w;
    double ax, ay, bx, by, lo, hi, want;
    memset(&w, 0, sizeof w);
    w.t = t;
    w.locate = true;
    w.target = tau;
    walk_seg(&w, s);
    if (!w.found) {
      *x = s->x1;
      *y = s->y1;
      *dir = seg_direction(s, true);
      return;
    }
    want = tau - w.acc;
    seg_point(s, w.ua, &ax, &ay);
    seg_point(s, w.ub, &bx, &by);
    /* Bisection on the fraction of the piece, 0 at ua and 1 at ub: an arc drawn with a negative sweep has ub < ua. */
    lo = 0;
    hi = 1;
    for (int i = 0; i < 64; i++) {
      double m = lo + (hi - lo) / 2, u = w.ua + (w.ub - w.ua) * m, mx, my, f;
      if (m <= lo || m >= hi) {
        break;
      }
      seg_point(s, u, &mx, &my);
      f = (glay__outline_hyp(mx - ax, my - ay) + w.hi - glay__outline_hyp(bx - mx, by - my)) / 2;
      if (f < want) {
        lo = m;
      }
      else {
        hi = m;
      }
    }
    {
      double u = lo == 0 ? w.ua : w.ua + (w.ub - w.ua) * lo;
      seg_point(s, u, x, y);
      *dir = s->kind == GLAY_OUTLINE_CUBIC ? cubic_direction(s, u, u == 0 ? 1 : 0) : arc_direction(s, u);
    }
  }
}

/* The point at the used distance `d` (0 <= d <= total) along the path and the path's direction there (SVG 2, "Path directionality"): a distance at a boundary between segments is in the later one, each segment taken
   endpoint-exclusive, so zero-length segments are passed over; at the total length it is the end of the last segment of
   nonzero length; a path of length zero points along the x axis. */
static void path_at(
    const GLAY_Outline * p, const Tol * t, double total, double d, double * x, double * y, GLAY_OutlineDir * dir) {
  double cum = 0;
  if (p->n == 0 || !(total > 0)) {
    *x = p->n ? p->seg[0].x0 : p->start_x;
    *y = p->n ? p->seg[0].y0 : p->start_y;
    *dir = glay__outline_unit(1.0, 0.0);
    return;
  }
  if (d < total) {
    for (size_t i = 0; i < p->n; i++) {
      const GLAY_OutlineSeg * s = &p->seg[i];
      double tau;
      tau = d - cum; /* at least 0, so a segment of no length is passed over */
      if (tau < s->len) {
        if (!(tau > 0)) {
          *x = s->x0;
          *y = s->y0;
          *dir = seg_direction(s, false);
        }
        else {
          seg_at(t, s, tau, x, y, dir);
        }
        return;
      }
      cum += s->len;
    }
  }
  for (size_t i = p->n; i-- > 0;) {
    if (p->seg[i].len > 0) {
      *x = p->seg[i].x1;
      *y = p->seg[i].y1;
      *dir = seg_direction(&p->seg[i], true);
      return;
    }
  }
}

/* ---- the offset transform ---- */

bool glay__motion_any(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->offset_path) : NULL;
  if (!v || glay__is_keyword(v, "none")) {
    return false;
  }
  return true;
}

bool glay__motion_url(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->offset_path) : NULL;
  if (!v || glay__is_keyword(v, "none")) {
    return false;
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    return v->kind == GMARK_CSS_VAL_URL;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (v->children[i].kind == GMARK_CSS_VAL_URL) {
      return true;
    }
  }
  return false;
}

/* The reference box a `<coord-box>` keyword names in the containing block (CSS Box 4, 3.1: a CSS box takes `fill-box` as
   its content box, `stroke-box` and `view-box` as its border box). */
static int coord_box(const GMARK_CSS_Value * v) {
  if (glay__outline_is_word(v, "content-box") || glay__outline_is_word(v, "fill-box")) {
    return GLAY_MOTION_CONTENT_BOX;
  }
  if (glay__outline_is_word(v, "padding-box")) {
    return GLAY_MOTION_PADDING_BOX;
  }
  if (glay__outline_is_word(v, "border-box") || glay__outline_is_word(v, "stroke-box") ||
      glay__outline_is_word(v, "view-box")) {
    return GLAY_MOTION_BORDER_BOX;
  }
  return -1;
}

/* The ray (Motion Path 1, 2.1.1): its origin, angle (a bearing: 0 up, clockwise) and length, and whether it is
   `contain`ed. */
typedef struct Ray {
  double ox, oy, bearing, length;
  bool contain;
} Ray;

/* `offset-distance` along a path of length `basis`. It is a place on a path and not a box's size, so a length keeps its fraction
   and is not cut to a layout unit. One past a layout unit's range is taken as the range's end and flagged, as everywhere. */
static GLAY_Result offset_length(const GMARK_CSS_Value * v, double basis, double zoom, double * out, bool * clamped,
    GLAY_Error * error) {
  if (glay__outline_is_number(v) && v->kind != GMARK_CSS_VAL_PERCENTAGE &&
      !(v->kind == GMARK_CSS_VAL_FUNCTION && (v->flags & GMARK_CSS_VFLAG_MATH_PERCENT) != 0)) {
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    GLAY_Result r = glay__length_px(v, NULL, zoom, out, &kind, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_LENGTH_RESOLVED && *out == *out) {
      GLAY_Unit u;
      bool cut = false;
      if (!glay_unit_from_px(*out, &u, &cut)) {
        return glay__outline_length(v, basis, zoom, out, clamped, "offset-path", error);
      }
      if (cut) {
        *clamped = true;
        *out = glay__outline_px(u);
      }
      return GLAY_OK;
    }
  }
  return glay__outline_length(v, basis, zoom, out, clamped, "offset-path", error);
}

static GLAY_Result read_ray(const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, Ray * ray, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  const GMARK_CSS_Value * size = NULL;
  bool has_at = false, has_angle = false;
  double side[4], corner[4];
  GLAY_OutlineAtoms a;
  GLAY_Result r;
  memset(ray, 0, sizeof *ray);
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a))) {
    if (glay__outline_is_word(v, "contain")) {
      ray->contain = true;
    }
    else if (glay__outline_is_word(v, "at")) {
      if ((r = glay__outline_atoms_position(at, &a, &ray->ox, &ray->oy, error)) != GLAY_OK) {
        return r;
      }
      has_at = true;
    }
    else if (v->kind == GMARK_CSS_VAL_KEYWORD) {
      size = v;
    }
    else if (!has_angle) {
      if ((r = glay__outline_degrees(v, &ray->bearing, "offset-path", error)) != GLAY_OK) {
        return r;
      }
      has_angle = true;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a ray() layout does not know", "offset-path");
    }
  }
  if (!has_at) {
    glay__outline_default_center(at, &ray->ox, &ray->oy);
  }
  glay__outline_side_distances(&at->rb, ray->ox, ray->oy, side, corner);
  if (!size || glay__outline_is_word(size, "closest-side")) {
    ray->length = glay__outline_least(side);
  }
  else if (glay__outline_is_word(size, "farthest-side")) {
    ray->length = glay__outline_most(side);
  }
  else if (glay__outline_is_word(size, "closest-corner")) {
    ray->length = glay__outline_least(corner);
  }
  else if (glay__outline_is_word(size, "farthest-corner")) {
    ray->length = glay__outline_most(corner);
  }
  else if (glay__outline_is_word(size, "sides")) {
    /* The distance to where the ray leaves the box; zero from outside it. From its edge the text says zero too, but both pinned browsers
       go on to where the ray leaves (design.md, "Motion paths"). */
    double dx, dy, best = 0;
    double x0 = at->rb.x, y0 = at->rb.y, x1 = at->rb.x + at->rb.w, y1 = at->rb.y + at->rb.h;
    glay__outline_turn(ray->bearing, &dx, &dy);
    dy = -dy;
    if (ray->ox >= x0 && ray->ox <= x1 && ray->oy >= y0 && ray->oy <= y1) {
      best = GLAY_OUTLINE_COORD_MAX;
      if (dx > 0) {
        best = glay__outline_lesser(best, (x1 - ray->ox) / dx);
      }
      if (dx < 0) {
        best = glay__outline_lesser(best, (x0 - ray->ox) / dx);
      }
      if (dy > 0) {
        best = glay__outline_lesser(best, (y1 - ray->oy) / dy);
      }
      if (dy < 0) {
        best = glay__outline_lesser(best, (y0 - ray->oy) / dy);
      }
    }
    ray->length = best;
  }
  else {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a ray() size layout does not know", "offset-path");
  }
  if (ray->contain) {
    /* "the path's length is reduced by half the width or half the height of the element's border box, whichever is
       larger, and floored at zero" */
    ray->length = glay__outline_greater(ray->length - glay__outline_greater(at->box_w, at->box_h) / 2, 0);
  }
  return GLAY_OK;
}

/* The two values of a computed <position> (a list of two), NULL when it is a keyword. */
static bool position_values(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** x, const GMARK_CSS_Value ** y) {
  GLAY_OutlineAtoms a;
  if (!v || v->kind == GMARK_CSS_VAL_KEYWORD) {
    return false;
  }
  glay__outline_atoms_start(&a, v, 1);
  *x = glay__outline_atoms_next(&a);
  *y = glay__outline_atoms_next(&a);
  return glay__outline_is_number(*x) && glay__outline_is_number(*y);
}

/* The offset transform (Motion Path 1, 2.10) of a box of `style` whose border box is `bw` by `bh` px with its top-left
   corner at (bx, by) in the containing block `frame`, in the box's own coordinates; `parts` its transform-origin and
   reference box. */
static GLAY_Result offset_matrix(const GLAY_MotionFrame * frame, GLAY_Node element, const GMARK_CSS_Computed_Style * style,
    double bx, double by, double bw, double bh, const GLAY_FragmentMotion * parts, double out[16], GLAY_Error * error) {
  const GLAY_FlowProps * props = frame->props;
  bool * clamped = frame->clamped;
  const GMARK_CSS_Value * url = NULL;
  const GMARK_CSS_Value * pv = gmark_css_computed_root(style, props->offset_path);
  const GMARK_CSS_Value * items;
  const GMARK_CSS_Value * shape = NULL;
  const GMARK_CSS_Value * v;
  const GMARK_CSS_Value * vx;
  const GMARK_CSS_Value * vy;
  int box = GLAY_MOTION_BORDER_BOX;
  size_t n;
  double zoom = glay__used_zoom(style), total = 0, d = 0, x = 0, y = 0, rot = 0, ax, ay;
  GLAY_OutlineDir dir = {1.0, 0.0};
  bool closed = false, unbounded = false, rotate_auto = false;
  GLAY_OutlineFrame at;
  GLAY_Outline p;
  Tol tol;
  GLAY_Result r = GLAY_OK;
  memset(out, 0, 16 * sizeof *out);
  out[0] = out[5] = out[10] = out[15] = 1.0;
  if (!pv || glay__is_keyword(pv, "none")) {
    return GLAY_OK;
  }
  n = pv->kind == GMARK_CSS_VAL_LIST ? pv->child_count : 1;
  items = pv->kind == GMARK_CSS_VAL_LIST ? pv->children : pv;
  for (size_t i = 0; i < n; i++) {
    int k = coord_box(&items[i]);
    if (k >= 0) {
      box = k;
    }
    else if (items[i].kind == GMARK_CSS_VAL_FUNCTION) {
      shape = &items[i];
    }
    else if (items[i].kind == GMARK_CSS_VAL_URL) {
      url = &items[i];
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed an offset-path layout does not know", "offset-path");
    }
  }
  if (url && !glay_styled_tree_has(frame->tree, GLAY_STYLED_CB_URL_SHAPE)) {
    return GLAY_OK; /* refused at box generation and laid out as `none` */
  }
  memset(&at, 0, sizeof at);
  at.rb.x = frame->boxes[box][0];
  at.rb.y = frame->boxes[box][1];
  at.rb.w = frame->boxes[box][2];
  at.rb.h = frame->boxes[box][3];
  at.zoom = zoom;
  at.box_w = bw;
  at.box_h = bh;
  at.clamped = clamped;
  at.field = "offset-path";
  /* offset-position (2.6): "normal" gives no offset starting position; "auto" is the box's own top-left corner; a
     <position> is placed in the reference box the coord-box names (design.md §12, "Motion paths"). */
  v = gmark_css_computed_root(style, props->offset_position);
  if (glay__is_keyword(v, "auto")) {
    at.has_start = true;
    at.sx = bx;
    at.sy = by;
  }
  else if (position_values(v, &vx, &vy)) {
    if ((r = glay__outline_position(&at, vx, vy, &at.sx, &at.sy, error)) != GLAY_OK) {
      return r;
    }
    at.has_start = true;
  }
  glay__outline_init(&p, frame->allocator, clamped, "offset-path");
  if (glay__outline_is_function(shape, "ray")) {
    Ray ray;
    double sb, cb;
    if ((r = read_ray(&at, shape, &ray, error)) != GLAY_OK) {
      return r;
    }
    total = ray.length;
    unbounded = !ray.contain;
    v = gmark_css_computed_root(style, props->offset_distance);
    if ((r = offset_length(v, total, zoom, &d, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!unbounded) {
      d = d < 0 ? 0 : d > total ? total : d;
    }
    glay__outline_turn(ray.bearing, &sb, &cb);
    x = glay__outline_bounded(ray.ox + d * sb, clamped);
    y = glay__outline_bounded(ray.oy - d * cb, clamped);
    dir = glay__outline_unit(sb, -cb); /* the bearing less a quarter turn: 0deg points up */
  }
  else {
    if (url) {
      /* "The offset path is the referenced element's equivalent path" (Motion Path 1, 2.3), in the coordinate box. */
      const char * d = NULL;
      size_t length_d = 0;
      *frame->url_read = true;
      if ((r = frame->tree->url_shape(frame->tree->user, element, url->text.data, url->text.length, at.rb.w / zoom,
               at.rb.h / zoom, &d, &length_d, error)) == GLAY_OK) {
        /* A URL that names no shape "behaves as path("m 0 0")". */
        r = d ? glay__outline_path_data(&p, d, length_d, at.rb.x, at.rb.y, zoom, error)
              : glay__outline_path_data(&p, "M 0 0", 5, bx, by, zoom, error);
      }
    }
    else if (!shape) {
      /* A <coord-box> alone: inset(0 round X), X the border-radius of the element establishing the containing block. */
      double radii[4][2];
      memset(radii, 0, sizeof radii);
      if (frame->style) {
        const GMARK_CSS_Property_Id ids[4] = {props->border_radius[0], props->border_radius[1], props->border_radius[2],
            props->border_radius[3]};
        double cz = glay__used_zoom(frame->style);
        for (int k = 0; k < 4; k++) {
          GLAY_OutlineAtoms a;
          const GMARK_CSS_Value * h;
          const GMARK_CSS_Value * w;
          glay__outline_atoms_start(&a, gmark_css_computed_root(frame->style, ids[k]), 1);
          h = glay__outline_atoms_next(&a);
          w = glay__outline_atoms_next(&a);
          if (!w) {
            w = h;
          }
          if ((r = glay__outline_length(h, at.rb.w, cz, &radii[k][0], clamped, "offset-path", error)) != GLAY_OK ||
              (r = glay__outline_length(w, at.rb.h, cz, &radii[k][1], clamped, "offset-path", error)) != GLAY_OK) {
            return r;
          }
        }
      }
      {
        /* The corners as `corner-shape` shapes them (CSS Borders 4, "corner-shape"). */
        double k[4];
        GLAY_Result shaped_result = GLAY_OK;
        if (frame->style && glay__shape_corners_shaped(&props->shape, frame->style, radii, k, &shaped_result, error)) {
          r = glay__shape_box_outline(&p, &at.rb, radii, k, error);
        }
        else if ((r = shaped_result) == GLAY_OK) {
          r = glay__outline_rounded_rect(&p, at.rb.x, at.rb.y, at.rb.x + at.rb.w, at.rb.y + at.rb.h, radii, error);
        }
      }
    }
    else {
      GLAY_OutlineFrame own = at;
      if (glay__outline_is_function(shape, "path")) {
        /* Its coordinates start at the box's own place, as both pinned browsers have it, and not at the reference box's
           corner (design.md §12, "Motion paths"). */
        own.rb.x = bx;
        own.rb.y = by;
      }
      r = glay__outline_basic_shape(&p, &own, shape, error);
    }
    if (r != GLAY_OK || p.unreadable) {
      glay__outline_free(&p);
      return r; /* an unreadable shape is no offset path: the box is not moved */
    }
    /* 2.5: a path() or shape() is a closed loop when its last command closes; every other basic shape is one, and its
       path ends in a close. */
    closed = p.closed;
    memset(&tol, 0, sizeof tol);
    total = measure(&p, &tol);
    v = gmark_css_computed_root(style, props->offset_distance);
    if ((r = offset_length(v, total, zoom, &d, clamped, error)) != GLAY_OK) {
      glay__outline_free(&p);
      return r;
    }
    if (closed) {
      /* "offset distance modulo the total length of the path", non-negative; 0 on a path of length 0 */
      if (total > 0) {
        d = d - total * gmath_floor(d / total);
        if (!(d >= 0) || d >= total) {
          d = 0;
        }
      }
      else {
        d = 0;
      }
    }
    else {
      d = d < 0 ? 0 : d > total ? total : d;
    }
    path_at(&p, &tol, total, d, &x, &y, &dir);
    glay__outline_free(&p);
  }
  /* offset-rotate (2.8): an angle, after `auto` the path's direction there (markup computes `reverse` to `auto 180deg`). */
  v = gmark_css_computed_root(style, props->offset_rotate);
  {
    GLAY_OutlineAtoms a;
    const GMARK_CSS_Value * w;
    glay__outline_atoms_start(&a, v, 1);
    while ((w = glay__outline_atoms_next(&a))) {
      if (glay__outline_is_word(w, "auto")) {
        rotate_auto = true;
      }
      else {
        double deg;
        if ((r = glay__outline_degrees(w, &deg, "offset-path", error)) != GLAY_OK) {
          return r;
        }
        rot += deg;
      }
    }
  }
  /* offset-anchor (2.7): `auto` is transform-origin's point (ox, oy); a <position> is in the box's reference box. */
  ax = parts->ox;
  ay = parts->oy;
  v = gmark_css_computed_root(style, props->offset_anchor);
  if (position_values(v, &vx, &vy)) {
    double rw = glay__outline_px(parts->reference.width), rh = glay__outline_px(parts->reference.height);
    if ((r = glay__outline_length(vx, rw, zoom, &ax, clamped, "offset-path", error)) != GLAY_OK ||
        (r = glay__outline_length(vy, rh, zoom, &ay, clamped, "offset-path", error)) != GLAY_OK) {
      return r;
    }
    ax += glay__outline_px(parts->reference.x);
    ay += glay__outline_px(parts->reference.y);
  }
  /* 2.10: translate the anchor point to the offset position, and rotate the box about it, in the box's own
     coordinates: translate(P - B), rotate, translate(-A), B the box's place in the containing block. */
  {
    double sr, cr, c, s;
    glay__outline_turn(rot, &sr, &cr);
    if (!rotate_auto) {
      dir = glay__outline_unit(1.0, 0.0);
    }
    c = dir.x * cr - dir.y * sr;
    s = dir.y * cr + dir.x * sr;
    out[0] = c;
    out[1] = s;
    out[4] = -s;
    out[5] = c;
    out[12] = glay__outline_bounded(x - bx - (c * ax - s * ay), clamped);
    out[13] = glay__outline_bounded(y - by - (s * ax + c * ay), clamped);
  }
  return GLAY_OK;
}

/* `m` = `a` x `b` (`b` applies first). */
static void multiply(double m[16], const double a[16], const double b[16]) {
  for (int c = 0; c < 4; c++) {
    for (int row = 0; row < 4; row++) {
      double sum = 0;
      for (int k = 0; k < 4; k++) {
        sum += a[k * 4 + row] * b[c * 4 + k];
      }
      m[c * 4 + row] = sum;
    }
  }
}

GLAY_Result glay__motion_place(void * ctx, const GLAY_Fragment * fragment, double x, double y, GLAY_FragmentTransform * out,
    GLAY_Error * error) {
  const GLAY_MotionFrame * frame = (const GLAY_MotionFrame *)ctx;
  const GLAY_FragmentMotion * parts = glay__fragment_motion(fragment);
  const GLAY_Box * box = glay_fragment_box(fragment);
  const GMARK_CSS_Computed_Style * style = box ? (const GMARK_CSS_Computed_Style *)glay_box_style(box) : NULL;
  GLAY_LogicalSize size = glay_fragment_size(fragment);
  double off[16], tmp[16], w, h;
  GLAY_Result r;
  if (!parts || !style) {
    return fail(error, GLAY_ERR_INTERNAL, "A box placed on a motion path has no motion path", "offset-path");
  }
  if (gmark_css_flow_axis(glay_fragment_flow(fragment), true) == GMARK_CSS_AXIS_HORIZONTAL) {
    w = glay__outline_px(size.inline_size);
    h = glay__outline_px(size.block_size);
  }
  else {
    w = glay__outline_px(size.block_size);
    h = glay__outline_px(size.inline_size);
  }
  if ((r = offset_matrix(frame, glay_box_node(box), style, x, y, w, h, parts, off, error)) != GLAY_OK) {
    return r;
  }
  multiply(tmp, parts->pre, off);
  multiply(out->m, tmp, parts->post);
  return GLAY_OK;
}

bool glay__motion_through(const GLAY_Fragment * fragment) {
  const GLAY_Box * box = glay_fragment_box(fragment);
  const GLAY_Mode * mode = box ? glay_box_mode(box) : NULL;
  return !mode || mode->step != glay__block_step;
}
