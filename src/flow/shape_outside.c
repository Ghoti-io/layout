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
 * The float area of a float with a `shape-outside` (shape_outside.h; CSS Shapes 1, CSS Borders 4's border contour path).
 *
 * **What is asked.** A line asks how far the float area reaches on each side while the block position runs over the line's
 * band. The area is the shape with every point within `shape-margin` of it, clipped to the margin box. Let S be the
 * shape's outline, m the margin and d(q) the distance from the block position q to the band. A disc of radius m about an
 * outline point (p, q) reaches p + sqrt(m^2 - d(q)^2) inside the band, and no point of the area reaches further than some
 * outline point's disc: beside an interior point, at the same block position, the outline is further out. So the extent is
 *
 *     max over the outline of  p + sqrt(m^2 - d(q)^2),   d(q) < m  (d(q) = 0 when m = 0)
 *
 * and no offset curve is ever built. The fill rule does not enter it: crossing the outermost edge leaves a winding number of
 * one, inside by either rule. An outline that encloses nothing still counts by its edges (2, "the shape's edges are still
 * used"), except one with no block extent at all, which "is an empty float area".
 *
 * **How.** The outline is cut into pieces that are monotone in both axes; a tree over the pieces, by block position, leads to the ones that can reach furthest. A line's
 * maximum is a formula, and so is a curve's without a margin (its end, or where it crosses the band's edge). A curve's with a
 * margin is found by branch and bound: a part of the curve lies in the hull of its control points, or the triangle of its end
 * tangents, whose own maximum is a line's, and parts that cannot change the answer in 1/64 px are dropped. Every
 * bound is from above, so stopping early (WORK_MAX) can only leave less room, never more.
 *
 * **Clipping.** What reaches past an edge of the margin box reaches that edge. That is also so where nothing of the shape is
 * between the edges: by the text such a shape, clipped to the margin box, has no area there, but Chromium and Firefox both
 * keep a line out of the whole margin box beside a shape that is wholly beyond it on the line's side.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include "outline.h"
#include "shape_image.h"
#include "shape_outside.h"

#include <float.h>
#include <stdlib.h>
#include <string.h>

/* The steps one question may take on one side: a tree node looked at, or a curve halved. */
#define WORK_MAX 4096
/* Less than this is no overlap, in px: half of the 2^-20 px a length is snapped to. */
#define TOUCH (1.0 / 2097152.0)
/* How finely a box's outline is trimmed where its corners overlap: what is left over is well under TOUCH. */
#define TRIM (TOUCH / 8)
/* A superellipse parameter this large (2^45 as an exponent) draws a corner no double tells from a square one. */
#define K_SQUARE 45.0

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* ---- curves ---- */

typedef struct Pt {
  double x, y;
} Pt;

/* A curve p(u). A line has no parameters: its pieces hold their ends. A cubic's four points are v[0..3]. A conic is v[0] +
   v[1] cos(u)^e + v[2] sin(u)^e: an ellipse with e = 1, and otherwise a quarter of a superellipse (u from 0 to a quarter
   turn) with v[1] and v[2] along the axes. */
typedef enum CurveKind { CURVE_LINE, CURVE_CUBIC, CURVE_CONIC } CurveKind;

typedef struct Curve {
  CurveKind kind;
  Pt v[4];
  double e;
  double err; /* how far a point of it may be off, when that is more than TOUCH; else 0 */
} Curve;

/* A point of a curve. For a conic, (p, q) is its tangent there: the line p a + q b = 1 in the coordinates a along v[1], b
   along v[2]. */
typedef struct At {
  double u;
  Pt pt;
  double p, q;
} At;

/* A curve from a to b, monotone in both axes. */
typedef struct Arc {
  const Curve * c;
  At a, b;
} Arc;

static double axis(Pt p, int k) {
  return k == 0 ? p.x : p.y;
}

static Pt mix(Pt a, Pt b, double f) {
  Pt r = {a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
  return r;
}

static At curve_at(const Curve * c, double u) {
  At r;
  memset(&r, 0, sizeof r);
  r.u = u;
  if (c->kind == CURVE_CUBIC) {
    Pt a = mix(c->v[0], c->v[1], u), b = mix(c->v[1], c->v[2], u), d = mix(c->v[2], c->v[3], u);
    r.pt = mix(mix(a, b, u), mix(b, d, u), u);
  }
  else {
    double a = gmath_cos(u), b = gmath_sin(u);
    r.p = a;
    r.q = b;
    if (c->e != 1) {
      a = a > 0 ? a : 0;
      b = b > 0 ? b : 0;
      r.p = gmath_pow(a, 2 - c->e);
      r.q = gmath_pow(b, 2 - c->e);
      a = gmath_pow(a, c->e);
      b = gmath_pow(b, c->e);
    }
    r.pt.x = c->v[0].x + c->v[1].x * a + c->v[2].x * b;
    r.pt.y = c->v[0].y + c->v[1].y * a + c->v[2].y * b;
  }
  return r;
}

/* An end of a curve whose point is known exactly. */
static At curve_end(const Curve * c, double u, Pt pt) {
  At r = curve_at(c, u);
  r.pt = pt;
  return r;
}

/* The points around the part of a curve from a to b: it lies in their hull. A cubic's are the part's control points, a
   conic's its ends and where its tangents there meet. */
static int curve_hull(const Curve * c, const At * a, const At * b, Pt out[4]) {
  out[0] = a->pt;
  if (c->kind == CURVE_LINE) {
    out[1] = b->pt;
    return 2;
  }
  if (c->kind == CURVE_CUBIC) {
    double s = a->u, t = b->u;
    for (int k = 1; k <= 2; k++) { /* the blossom at (s, s, t) and (s, t, t) */
      double m = k == 1 ? s : t;
      Pt p0 = mix(c->v[0], c->v[1], s), p1 = mix(c->v[1], c->v[2], s), p2 = mix(c->v[2], c->v[3], s);
      out[k] = mix(mix(p0, p1, t), mix(p1, p2, t), m);
    }
    out[3] = b->pt;
    return 4;
  }
  {
    double det = a->p * b->q - b->p * a->q;
    if (gmath_fabs(det) < 1e-9) {
      out[1] = mix(a->pt, b->pt, 0.5); /* as good as straight */
    }
    else {
      double x = (b->q - a->q) / det, y = (a->p - b->p) / det;
      out[1].x = c->v[0].x + c->v[1].x * x + c->v[2].x * y;
      out[1].y = c->v[0].y + c->v[1].y * x + c->v[2].y * y;
      if (c->e != 1) {
        /* The axes are the box's, and the quarter is monotone: a tangent meets inside its ends' box. */
        double lx = glay__outline_lesser(a->pt.x, b->pt.x), hx = glay__outline_greater(a->pt.x, b->pt.x);
        double ly = glay__outline_lesser(a->pt.y, b->pt.y), hy = glay__outline_greater(a->pt.y, b->pt.y);
        out[1].x = glay__outline_lesser(glay__outline_greater(out[1].x, lx), hx);
        out[1].y = glay__outline_lesser(glay__outline_greater(out[1].y, ly), hy);
      }
    }
    out[2] = b->pt;
    return 3;
  }
}

/* Where the monotone `arc` crosses the coordinate `want` on the axis `k` (its ends lie on either side, or on it): the
   crossing is between the two points given back, which agree to 2^-22 px on the other axis. */
static void arc_cross(const Arc * arc, int k, double want, At * lo, At * hi) {
  double fl = axis(arc->a.pt, k) - want, fh = axis(arc->b.pt, k) - want;
  *lo = arc->a;
  *hi = arc->b;
  if (arc->c->kind == CURVE_LINE) {
    double span = fh - fl, f = span != 0 ? -fl / span : 0;
    Pt p = f < 0.5 ? mix(arc->a.pt, arc->b.pt, f) : mix(arc->b.pt, arc->a.pt, 1 - f);
    if (k == 0) {
      p.x = want;
    }
    else {
      p.y = want;
    }
    lo->u = hi->u = arc->a.u + (arc->b.u - arc->a.u) * f;
    lo->pt = hi->pt = p;
    return;
  }
  for (int i = 0, side = 0; i < 100; i++) {
    At m;
    double um, fm, f;
    if (gmath_fabs(axis(hi->pt, 1 - k) - axis(lo->pt, 1 - k)) <= TOUCH / 2 &&
        gmath_fabs(axis(hi->pt, k) - axis(lo->pt, k)) <= TOUCH / 2) {
      return;
    }
    /* The secant, the kept end's weight halved each time it is kept again (the Illinois rule); every fourth step halves. */
    f = i % 4 == 3 || !(fl != fh) ? 0.5 : fl / (fl - fh);
    um = lo->u + (hi->u - lo->u) * f;
    if (um == lo->u || um == hi->u) {
      um = lo->u + (hi->u - lo->u) * 0.5;
      if (um == lo->u || um == hi->u) {
        return;
      }
    }
    m = curve_at(arc->c, um);
    fm = axis(m.pt, k) - want;
    if (fm == 0) {
      *lo = *hi = m;
      return;
    }
    if ((fm < 0) == (axis(arc->a.pt, k) < want)) {
      *lo = m;
      fl = fm;
      fh = side == 1 ? fh / 2 : fh;
      side = 1;
    }
    else {
      *hi = m;
      fh = fm;
      fl = side == 2 ? fl / 2 : fl;
      side = 2;
    }
  }
}

/* An affine change of coordinates: x' = xx x + xy y + x0, y' = yx x + yy y + y0. */
typedef struct Map {
  double xx, xy, x0, yx, yy, y0;
} Map;

static Pt map_pt(const Map * m, Pt p) {
  Pt r = {m->xx * p.x + m->xy * p.y + m->x0, m->yx * p.x + m->yy * p.y + m->y0};
  return r;
}

static Curve map_curve(const Map * m, const Curve * c) {
  Curve r = *c;
  if (c->kind == CURVE_CUBIC) {
    for (int k = 0; k < 4; k++) {
      r.v[k] = map_pt(m, c->v[k]);
    }
  }
  else if (c->kind == CURVE_CONIC) {
    r.v[0] = map_pt(m, c->v[0]);
    for (int k = 1; k <= 2; k++) {
      r.v[k].x = m->xx * c->v[k].x + m->xy * c->v[k].y;
      r.v[k].y = m->yx * c->v[k].x + m->yy * c->v[k].y;
    }
  }
  return r;
}

/* The largest coordinate a curve is computed from. */
static double curve_size(const Curve * c) {
  double r = 0;
  if (c->kind != CURVE_LINE) {
    for (int k = 0; k < (c->kind == CURVE_CUBIC ? 4 : 3); k++) {
      double v = gmath_fabs(c->v[k].x) + gmath_fabs(c->v[k].y);
      r = c->kind == CURVE_CUBIC ? glay__outline_greater(r, v) : r + v;
    }
  }
  return r;
}

/* The parameters strictly between u0 and u1 (u0 < u1) where a curve turns back along an axis, in order. */
static int curve_turns(const Curve * c, double u0, double u1, double out[12]) {
  double found[12];
  int n = 0, kept = 0;
  double slack = (u1 - u0) * 1e-13;
  if (c->kind == CURVE_LINE || (c->kind == CURVE_CONIC && c->e != 1)) {
    return 0;
  }
  for (int k = 0; k < 2; k++) {
    if (c->kind == CURVE_CUBIC) {
      double d0 = axis(c->v[1], k) - axis(c->v[0], k), d1 = axis(c->v[2], k) - axis(c->v[1], k);
      double d2 = axis(c->v[3], k) - axis(c->v[2], k);
      double a = d0 - 2 * d1 + d2, b = 2 * (d1 - d0), disc = b * b - 4 * a * d0;
      if (disc >= 0) {
        double q = -(b + (b < 0 ? -gmath_sqrt(disc) : gmath_sqrt(disc))) / 2;
        if (a != 0) {
          found[n++] = q / a;
        }
        if (q != 0) {
          found[n++] = d0 / q;
        }
      }
    }
    else {
      double t = gmath_atan2(axis(c->v[2], k), axis(c->v[1], k));
      t += gmath_ceil((u0 - t) / GLAY_OUTLINE_PI) * GLAY_OUTLINE_PI;
      for (int i = 0; i < 4 && t < u1; i++, t += GLAY_OUTLINE_PI) {
        found[n++] = t;
      }
    }
  }
  for (int i = 0; i < n; i++) {
    if (found[i] > u0 + slack && found[i] < u1 - slack) {
      int at = kept++;
      for (; at > 0 && out[at - 1] > found[i]; at--) {
        out[at] = out[at - 1];
      }
      out[at] = found[i];
    }
  }
  return kept;
}

/* ---- the corners of a shaped box ---- */

/* What a corner takes away from a box: everything on the corner's side of a chain of up to three curves. The corner's own
   coordinates start at the box's corner and run inward, x along the horizontal edge and y along the vertical one; the
   chain runs from the horizontal edge to the vertical one, x falling and y rising. */
typedef struct Cut {
  Pt corner;
  double sx, sy; /* which way inward is */
  int n;
  Curve curve[3];
  At a[3], b[3];
} Cut;

/* ---- the contour ---- */

/* A piece of the outline, in line-relative coordinates: x along the line from the margin box's line-left edge, y in the
   block direction from its block-start edge. Its a end has the lesser y. */
typedef struct Piece {
  At a, b;
  size_t curve; /* its curve; (size_t)-1 for a line */
  size_t seq;
  bool up;      /* the outline runs from b to a */
} Piece;

#define NO_CURVE ((size_t)-1)
#define CHORDS_MAX 1024

/* The box around the pieces from lo to hi. A node's first child follows it, and its second comes after the first's
   2 (mid - lo) - 1 nodes. */
typedef struct Node {
  double x0, x1, y0, y1;
} Node;

struct GLAY_ShapeContour {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  GLAY_Unit width;     /* the margin box's inline size */
  double w, h;         /* and its inline and block sizes in px, neither less than 0 */
  double margin;
  bool none;           /* its value was no shape (GLAY_Outline::unreadable): there is no contour */
  bool sharp;          /* a polygon: a line of no height has beside it only the sides it crosses, not those that end there */
  Map to_line;         /* from the margin box's physical coordinates */
  GLAY_OutlineRect inner;
  Cut cut[4];
  Curve * curve;
  size_t curves, curve_cap;
  Piece * piece;
  size_t pieces, piece_cap;
  Node * node;
  GLAY_ShapeRows * rows; /* an image's area, and then no pieces */
};

static GLAY_Result grow(const GLAY_Allocator * a, void ** list, size_t * cap, size_t size, GLAY_Error * error) {
  size_t want = *cap ? *cap * 2 : 16;
  void * grown;
  if (want > ((size_t)-1) / size) {
    return fail(error, GLAY_ERR_LIMIT, "A shape has too many segments", "shape-outside");
  }
  grown = a->realloc_fn(a->ctx, *list, want * size);
  if (!grown) {
    return fail(error, GLAY_ERR_OOM, "Out of memory building a float's shape", "shape-outside");
  }
  *list = grown;
  *cap = want;
  return GLAY_OK;
}

static GLAY_Result add_piece(GLAY_ShapeContour * s, size_t curve, const At * a, const At * b, GLAY_Error * error) {
  Piece p;
  GLAY_Result r;
  if (s->pieces == s->piece_cap) {
    void * list = s->piece;
    if ((r = grow(s->a, &list, &s->piece_cap, sizeof *s->piece, error)) != GLAY_OK) {
      return r;
    }
    s->piece = (Piece *)list;
  }
  memset(&p, 0, sizeof p);
  p.a = a->pt.y > b->pt.y ? *b : *a;
  p.b = a->pt.y > b->pt.y ? *a : *b;
  p.curve = curve;
  p.up = a->pt.y > b->pt.y;
  p.seq = s->pieces;
  s->piece[s->pieces++] = p;
  return GLAY_OK;
}

/* A segment of the outline from pa to pb, in line-relative coordinates: the curve `c` from u0 to u1. Nothing is added for
   one that is a point; `*drew` is set by any other. */
static GLAY_Result add_segment(
    GLAY_ShapeContour * s, const Curve * c, double u0, Pt pa, double u1, Pt pb, bool * drew, GLAY_Error * error) {
  double turns[12];
  int n;
  size_t index = NO_CURVE;
  Curve kept;
  At a, b;
  GLAY_Result r;
  if (c->kind == CURVE_LINE) {
    if (pa.x == pb.x && pa.y == pb.y) {
      return GLAY_OK;
    }
    memset(&a, 0, sizeof a);
    a.pt = pa;
    b = a;
    b.u = 1;
    b.pt = pb;
    *drew = true;
    return add_piece(s, NO_CURVE, &a, &b, error);
  }
  if (s->curves == s->curve_cap) {
    void * list = s->curve;
    if ((r = grow(s->a, &list, &s->curve_cap, sizeof *s->curve, error)) != GLAY_OK) {
      return r;
    }
    s->curve = (Curve *)list;
  }
  kept = *c;
  kept.err = curve_size(c) / 1125899906842624.0; /* a few roundings of a 53-bit significand: 2^-50 */
  if (kept.err <= TOUCH) {
    kept.err = 0;
  }
  index = s->curves;
  s->curve[s->curves++] = kept;
  n = u0 < u1 ? curve_turns(c, u0, u1, turns) : curve_turns(c, u1, u0, turns);
  a = curve_end(c, u0, pa);
  for (int k = 0; k <= n; k++) {
    b = k == n ? curve_end(c, u1, pb) : curve_at(c, turns[u0 < u1 ? k : n - 1 - k]);
    if (a.pt.x != b.pt.x || a.pt.y != b.pt.y) {
      *drew = true;
      if ((r = add_piece(s, index, &a, &b, error)) != GLAY_OK) {
        return r;
      }
    }
    a = b;
  }
  return GLAY_OK;
}

/* ---- from an outline ---- */

static bool is_finite(double v) {
  return gmath_fabs(v) <= DBL_MAX;
}

/* A subpath of nothing but points is one point, which a margin makes a disc of. */
static GLAY_Result add_point(GLAY_ShapeContour * s, Pt p, GLAY_Error * error) {
  At a;
  memset(&a, 0, sizeof a);
  a.pt = p;
  return add_piece(s, NO_CURVE, &a, &a, error);
}

/* The outline's segments, every subpath closed ("The UA must close a path with an implicit closepath command"). */
static GLAY_Result add_outline(GLAY_ShapeContour * s, const GLAY_Outline * path, GLAY_Error * error) {
  static const Curve line = {CURVE_LINE, {{0, 0}, {0, 0}, {0, 0}, {0, 0}}, 1, 0};
  Pt start = {0, 0}, end = {0, 0};
  bool drew = false;
  GLAY_Result r;
  for (size_t i = 0; i <= path->n; i++) {
    const GLAY_OutlineSeg * seg = i < path->n ? &path->seg[i] : NULL;
    Pt pa, pb;
    Curve c = line;
    double u0 = 0, u1 = 1;
    if (i > 0 && (!seg || seg->first)) {
      if ((r = add_segment(s, &line, 0, end, 1, start, &drew, error)) != GLAY_OK ||
          (!drew && (r = add_point(s, start, error)) != GLAY_OK)) {
        return r;
      }
    }
    if (!seg) {
      break;
    }
    pa.x = seg->x0;
    pa.y = seg->y0;
    pb.x = seg->x1;
    pb.y = seg->y1;
    pa = map_pt(&s->to_line, pa);
    pb = map_pt(&s->to_line, pb);
    if (seg->first) {
      start = pa;
      drew = false;
    }
    if (seg->kind == GLAY_OUTLINE_CUBIC) {
      c.kind = CURVE_CUBIC;
      c.v[0].x = seg->x0;
      c.v[0].y = seg->y0;
      c.v[1].x = seg->c[0];
      c.v[1].y = seg->c[1];
      c.v[2].x = seg->c[2];
      c.v[2].y = seg->c[3];
      c.v[3].x = seg->x1;
      c.v[3].y = seg->y1;
    }
    else if (seg->kind == GLAY_OUTLINE_ARC) {
      c.v[0].x = seg->cx;
      c.v[0].y = seg->cy;
      c.v[1].x = seg->rx * seg->co;
      c.v[1].y = seg->rx * seg->si;
      c.v[2].x = -seg->ry * seg->si;
      c.v[2].y = seg->ry * seg->co;
      c.kind = CURVE_CONIC;
      u0 = seg->t0;
      u1 = seg->t0 + seg->dt;
      if (!is_finite(curve_size(&c)) || !is_finite(u0) || !is_finite(u1)) {
        c = line; /* no arc a double can hold: its ends still count */
      }
    }
    c = map_curve(&s->to_line, &c);
    if ((r = add_segment(s, &c, u0, pa, u1, pb, &drew, error)) != GLAY_OK) {
      return r;
    }
    end = pb;
  }
  return GLAY_OK;
}

/* ---- from a box's contour (CSS Borders 4, "Computing a contoured path") ---- */

static void cut_add(Cut * cut, const Curve * c, double u0, Pt a, double u1, Pt b) {
  cut->curve[cut->n] = *c;
  cut->a[cut->n] = curve_end(c, u0, a);
  cut->b[cut->n] = curve_end(c, u1, b);
  cut->n++;
}

static void cut_line(Cut * cut, Pt a, Pt b) {
  Curve c;
  memset(&c, 0, sizeof c);
  c.kind = CURVE_LINE;
  c.e = 1;
  if (a.x != b.x || a.y != b.y) {
    cut_add(cut, &c, 0, a, 1, b);
  }
}

static double clamp(double v, double lo, double hi) {
  return v < lo ? lo : v > hi ? hi : v;
}

/* Where the line through p along d meets the line through q along e; p when they are parallel. */
static Pt lines_meet(Pt p, Pt d, Pt q, Pt e) {
  double det = d.x * e.y - d.y * e.x, t;
  if (gmath_fabs(det) < 1e-12 * (gmath_fabs(d.x) + gmath_fabs(d.y)) * (gmath_fabs(e.x) + gmath_fabs(e.y))) {
    return p;
  }
  t = ((q.x - p.x) * e.y - (q.y - p.y) * e.x) / det;
  p.x += d.x * t;
  p.y += d.y * t;
  return p;
}

/* "border-aligned corner clip-out path", in the corner's own coordinates (Cut): `rx` and `ry` are the radii along the
   horizontal and the vertical edge (endRadius and startRadius), `ix` and `iy` the adjusted insets of the vertical and the
   horizontal edge (endInset and startInset), `k` the superellipse parameter. The text works from either edge to the other,
   by corner, and gives the same curve from both; this works from the horizontal one. */
static void corner_cut(Cut * cut, double rx, double ry, double ix, double iy, double k) {
  double half, cp, diff, scp, ecp;
  Pt ns, ne, ts, te, start, end, ms, me;
  GLAY_OutlineDir d;
  cut->n = 0;
  if (!(rx > 0) || !(ry > 0) || k >= K_SQUARE) {
    return;
  }
  if (k <= -K_SQUARE) {
    half = 0;
  }
  else {
    /* "normalized superellipse half corner" */
    double convex = gmath_pow(0.5, 1 / gmath_pow(2, gmath_fabs(k)));
    half = k < 0 ? 1 - convex : convex;
  }
  cp = clamp(half / (gmath_sqrt(2) - 1) - 1 / gmath_sqrt(2), 0, 1);
  diff = clamp(ix - iy, -ry, rx);
  if (k <= 0 && (diff == -ry || diff == rx)) {
    return;
  }
  scp = ecp = cp;
  if (diff != 0) {
    double root = gmath_sqrt(glay__outline_greater(ry * ry + rx * rx - diff * diff, 0));
    double bx = rx * diff + ry * root, by = -ry * diff + rx * root, bevel = (ry * by) / (ry * by + rx * bx);
    scp = k < 0 ? bevel * (2 * cp) : 1 - (1 - bevel) * (2 * (1 - cp));
    ecp = 2 * cp - scp;
  }
  d = glay__outline_unit((1 - scp) * ry, scp * rx);
  ns.x = d.x;
  ns.y = d.y;
  d = glay__outline_unit(ecp * ry, (1 - ecp) * rx);
  ne.x = d.x;
  ne.y = d.y;
  ts.x = ns.y;
  ts.y = -ns.x;
  te.x = -ne.y;
  te.y = ne.x;
  start.x = rx - ix + ns.x * iy;
  start.y = -iy + ns.y * iy;
  end.x = -ix + ne.x * ix;
  end.y = ry - iy + ne.y * ix;
  ms = start;
  me = end;
  if (iy < 0) {
    Pt o = {0, 0}, along = {1, 0};
    ms = lines_meet(start, ts, o, along);
    if (k >= 0) {
      start = ms;
    }
  }
  if (ix < 0) {
    Pt o = {0, 0}, along = {0, 1};
    me = lines_meet(end, te, o, along);
    if (k >= 0) {
      end = me;
    }
  }
  if (!(start.x > end.x) || !(end.y > start.y)) {
    return; /* the insets have passed the curve's center: a square corner is left */
  }
  if (k < 0 && ix < 0 && iy < 0) {
    /* The two straight ends of a concave corner grown far outward cross before they reach its curve. */
    bool wide = -ix >= ry, tall = -iy >= rx;
    if (wide || tall) {
      Pt x = lines_meet(ms, ts, me, te);
      bool on_start = (x.x - ms.x) * (x.x - start.x) <= 0 && (x.y - ms.y) * (x.y - start.y) <= 0;
      bool on_end = (x.x - me.x) * (x.x - end.x) <= 0 && (x.y - me.y) * (x.y - end.y) <= 0;
      if ((wide && on_start) || (tall && on_end)) {
        cut_line(cut, ms, x);
        cut_line(cut, x, me);
        return;
      }
    }
  }
  cut_line(cut, ms, start);
  if (k == 0) {
    cut_line(cut, start, end);
  }
  else if (k <= -K_SQUARE) {
    Pt center = {start.x, end.y}; /* adjustedCornerCenter */
    cut_line(cut, start, center);
    cut_line(cut, center, end);
  }
  else {
    Curve c;
    memset(&c, 0, sizeof c);
    c.kind = CURVE_CONIC;
    if (k > 0 || k <= -1) {
      c.v[0].x = k < 0 ? end.x : start.x;
      c.v[0].y = k < 0 ? start.y : end.y;
      c.v[1].x = start.x - c.v[0].x;
      c.v[1].y = start.y - c.v[0].y;
      c.v[2].x = end.x - c.v[0].x;
      c.v[2].y = end.y - c.v[0].y;
      c.e = 2 / gmath_pow(2, gmath_fabs(k));
    }
    else {
      /* Between a bevel and a scoop: tangentIntersection + v1 (1 - (1 - T)^1/2) + v4 (1 - T^1/2), a quarter of an ellipse
         touching both tangents, about the point across from where they meet. */
      Pt t = lines_meet(start, ts, end, te);
      t.x = clamp(t.x, end.x, start.x);
      t.y = clamp(t.y, start.y, end.y);
      c.v[0].x = start.x + end.x - t.x;
      c.v[0].y = start.y + end.y - t.y;
      c.v[1].x = t.x - end.x;
      c.v[1].y = t.y - end.y;
      c.v[2].x = t.x - start.x;
      c.v[2].y = t.y - start.y;
      c.e = 1;
    }
    cut_add(cut, &c, 0, start, GLAY_OUTLINE_PI / 2, end);
  }
  cut_line(cut, end, me);
  if (!(cut->a[0].pt.x > 0) || !(cut->b[cut->n - 1].pt.y > 0)) {
    cut->n = 0; /* all of it is outside the box */
  }
}

/* How far a cut reaches along the axis `k` at `v` on the other one: the chain's coordinate there. Before the chain begins
   it runs straight on to the edge; after it ends there is nothing. */
static double cut_reach(const Cut * cut, int k, double v) {
  double best = -DBL_MAX;
  for (int i = 0; i < cut->n; i++) {
    int j = k == 0 ? i : cut->n - 1 - i; /* in the order the other axis rises */
    const At * lo = k == 0 ? &cut->a[j] : &cut->b[j];
    const At * hi = k == 0 ? &cut->b[j] : &cut->a[j];
    if (v <= axis(lo->pt, 1 - k)) {
      return i == 0 || v == axis(lo->pt, 1 - k) ? axis(lo->pt, k) : best;
    }
    if (v < axis(hi->pt, 1 - k)) {
      Arc arc;
      At p, q;
      arc.c = &cut->curve[j];
      arc.a = cut->a[j];
      arc.b = cut->b[j];
      arc_cross(&arc, 1 - k, v, &p, &q);
      return (axis(p.pt, k) + axis(q.pt, k)) / 2;
    }
  }
  return best;
}

/* Whether the cut takes away a point of the box (physical coordinates) by more than TRIM. */
static bool cut_has(const Cut * cut, Pt p) {
  double x = (p.x - cut->corner.x) * cut->sx, y = (p.y - cut->corner.y) * cut->sy;
  return cut->n > 0 && x + TRIM < cut_reach(cut, 0, y + TRIM);
}

typedef struct Trim {
  GLAY_ShapeContour * s;
  const Curve * c;
  int work;
  int skip;  /* the cuts it is a side of, by bit */
  bool open; /* a part is being kept, from `from` */
  At from, last;
} Trim;

/* An end that trimming left just outside the box is on its side. */
static void into_box(const GLAY_ShapeContour * s, Pt * p) {
  double x = clamp(p->x, s->inner.x, s->inner.x + s->inner.w), y = clamp(p->y, s->inner.y, s->inner.y + s->inner.h);
  if (gmath_fabs(x - p->x) <= TOUCH && gmath_fabs(y - p->y) <= TOUCH) {
    p->x = x;
    p->y = y;
  }
}

static GLAY_Result trim_end(Trim * t, GLAY_Error * error) {
  bool drew = false;
  Curve c;
  if (!t->open) {
    return GLAY_OK;
  }
  t->open = false;
  into_box(t->s, &t->from.pt);
  into_box(t->s, &t->last.pt);
  c = map_curve(&t->s->to_line, t->c);
  return add_segment(
      t->s, &c, t->from.u, map_pt(&t->s->to_line, t->from.pt), t->last.u, map_pt(&t->s->to_line, t->last.pt), &drew, error);
}

/* Keep what the four cuts leave of the monotone part of a curve from a to b (physical coordinates), inside the box: a part
   whose bounding box is all taken away goes, one no cut or side touches stays, and another is halved. */
static GLAY_Result trim(Trim * t, const At * a, const At * b, int depth, GLAY_Error * error) {
  const GLAY_ShapeContour * s = t->s;
  double x0 = glay__outline_lesser(a->pt.x, b->pt.x), x1 = glay__outline_greater(a->pt.x, b->pt.x);
  double y0 = glay__outline_lesser(a->pt.y, b->pt.y), y1 = glay__outline_greater(a->pt.y, b->pt.y);
  double left = s->inner.x, top = s->inner.y, right = left + s->inner.w, bottom = top + s->inner.h;
  bool gone = x1 < left - TRIM || x0 > right + TRIM || y1 < top - TRIM || y0 > bottom + TRIM;
  bool whole = x0 >= left - TRIM && x1 <= right + TRIM && y0 >= top - TRIM && y1 <= bottom + TRIM;
  GLAY_Result r;
  for (int k = 0; k < 4 && !gone; k++) {
    const Cut * cut = &s->cut[k];
    Pt nearest, furthest;
    if (t->skip & (1 << k)) {
      continue;
    }
    nearest.x = cut->sx > 0 ? x0 : x1;
    nearest.y = cut->sy > 0 ? y0 : y1;
    furthest.x = cut->sx > 0 ? x1 : x0;
    furthest.y = cut->sy > 0 ? y1 : y0;
    if (cut_has(cut, nearest)) {
      whole = false;
      gone = cut_has(cut, furthest);
    }
  }
  if (gone) {
    return trim_end(t, error);
  }
  if (!whole && depth < 40 && t->work > 0) {
    At m;
    t->work--;
    if (t->c->kind == CURVE_LINE) {
      m = *a;
      m.u = (a->u + b->u) / 2;
      m.pt = mix(a->pt, b->pt, 0.5);
    }
    else {
      m = curve_at(t->c, (a->u + b->u) / 2);
    }
    if ((r = trim(t, a, &m, depth + 1, error)) != GLAY_OK) {
      return r;
    }
    return trim(t, &m, b, depth + 1, error);
  }
  if (!t->open) {
    t->open = true;
    t->from = *a;
  }
  t->last = *b;
  return GLAY_OK;
}

/* Add what the box and the cuts not in `skip` leave of a curve from a to b (physical coordinates, a.u < b.u). */
static GLAY_Result add_trimmed(GLAY_ShapeContour * s, const Curve * c, At a, At b, int skip, GLAY_Error * error) {
  double turns[12];
  int n = curve_turns(c, a.u, b.u, turns);
  Trim t;
  GLAY_Result r;
  memset(&t, 0, sizeof t);
  t.s = s;
  t.c = c;
  t.work = WORK_MAX;
  t.skip = skip;
  for (int k = 0; k <= n; k++) {
    At e = k == n ? b : curve_at(c, turns[k]);
    if ((r = trim(&t, &a, &e, 0, error)) != GLAY_OK) {
      return r;
    }
    a = e;
  }
  return trim_end(&t, error);
}

/* The hull of a corner (CSS Borders 4, "normalized inner corner hull"), its radii scaled by `f`. */
static int corner_hull(const Cut * at, double rx, double ry, double k, double f, Pt out[5]) {
  double t = 0;
  int n = 0;
  static const double unit[5][2] = {{1, 1}, {1, 0}, {1, 0}, {0, 1}, {0, 1}}; /* the third and fourth are set below */
  if (k < 0 && k > -K_SQUARE) {
    t = 2 * (1 - gmath_pow(0.5, 1 / gmath_pow(2, -k))); /* where the tangent at the half corner meets the two edges */
  }
  for (int i = 0; i < 5; i++) {
    double x = unit[i][0], y = unit[i][1];
    if (i == 2 || i == 3) {
      if (k >= 0) {
        continue;
      }
      x = i == 2 ? t : 0;
      y = i == 2 ? 0 : t;
    }
    /* (0, 0) of the text's unit square is the curve's center side; its (1, 1) the box's corner */
    out[n].x = at->corner.x + at->sx * rx * f * (1 - x);
    out[n].y = at->corner.y + at->sy * ry * f * (1 - y);
    n++;
  }
  return n;
}

/* Whether two convex polygons overlap by more than touching: no side of either has them on its two sides. */
static bool hulls_overlap(const Pt * a, int na, const Pt * b, int nb) {
  const Pt * poly[2] = {a, b};
  int count[2] = {na, nb};
  for (int w = 0; w < 2; w++) {
    for (int i = 0; i < count[w]; i++) {
      Pt p = poly[w][i], q = poly[w][(i + 1) % count[w]];
      double nx = q.y - p.y, ny = p.x - q.x, lo[2] = {DBL_MAX, DBL_MAX}, hi[2] = {-DBL_MAX, -DBL_MAX};
      double slack = 1e-9 * (gmath_fabs(nx) + gmath_fabs(ny));
      if (nx == 0 && ny == 0) {
        continue;
      }
      for (int v = 0; v < 2; v++) {
        for (int j = 0; j < count[v]; j++) {
          double e = poly[v][j].x * nx + poly[v][j].y * ny;
          lo[v] = glay__outline_lesser(lo[v], e);
          hi[v] = glay__outline_greater(hi[v], e);
        }
      }
      if (hi[0] <= lo[1] + slack || hi[1] <= lo[0] + slack) {
        return false;
      }
    }
  }
  return true;
}

/* The "opposite corner scale factor" of the corners i and i + 2. */
static double opposite_scale(const Cut at[4], double radii[4][2], const double k[4], int i) {
  Pt a[5], b[5];
  double lo = 0, hi = 1;
  int j = i + 2;
  if (!(radii[i][0] > 0 && radii[i][1] > 0 && radii[j][0] > 0 && radii[j][1] > 0)) {
    return 1; /* one of them is a square corner */
  }
  for (int step = 0; step <= 50; step++) {
    double f = step == 0 ? 1 : (lo + hi) / 2;
    int na = corner_hull(&at[i], radii[i][0], radii[i][1], k[i], f, a);
    int nb = corner_hull(&at[j], radii[j][0], radii[j][1], k[j], f, b);
    if (hulls_overlap(a, na, b, nb)) {
      hi = f;
    }
    else if (step == 0) {
      return 1;
    }
    else {
      lo = f;
    }
  }
  return lo;
}

/* "adjusted radius dimension", as the inset it makes of `inset`: the radius less the adjusted one. */
static double adjusted_inset(double coverage, double radius, double inset) {
  double out = -inset, rest;
  if (radius > out || coverage > 1) {
    return inset;
  }
  rest = 1 - radius / out;
  return inset * (1 - rest * rest * rest * (1 - coverage * coverage * coverage));
}

/* The border contour path of the border box `box` with the signed insets `inset` (by side), its corners rounded by `radii`
   (by corner, horizontal and vertical) in the shapes `k`. */
static GLAY_Result add_box(GLAY_ShapeContour * s, const GLAY_OutlineRect * box, const double inset[4], double radii[4][2],
    const double k[4], GLAY_Error * error) {
  static const Curve line = {CURVE_LINE, {{0, 0}, {0, 0}, {0, 0}, {0, 0}}, 1, 0};
  static const int horizontal[4] = {GMARK_CSS_SIDE_LEFT, GMARK_CSS_SIDE_RIGHT, GMARK_CSS_SIDE_RIGHT, GMARK_CSS_SIDE_LEFT};
  static const int vertical[4] = {GMARK_CSS_SIDE_TOP, GMARK_CSS_SIDE_TOP, GMARK_CSS_SIDE_BOTTOM, GMARK_CSS_SIDE_BOTTOM};
  Cut at[4];
  double f = 1;
  GLAY_Result r;
  memset(at, 0, sizeof at);
  s->inner.x = box->x + inset[GMARK_CSS_SIDE_LEFT];
  s->inner.y = box->y + inset[GMARK_CSS_SIDE_TOP];
  s->inner.w = glay__outline_greater(box->w - inset[GMARK_CSS_SIDE_LEFT] - inset[GMARK_CSS_SIDE_RIGHT], 0);
  s->inner.h = glay__outline_greater(box->h - inset[GMARK_CSS_SIDE_TOP] - inset[GMARK_CSS_SIDE_BOTTOM], 0);
  for (int c = 0; c < 4; c++) {
    at[c].sx = c == 0 || c == 3 ? 1 : -1;
    at[c].sy = c < 2 ? 1 : -1;
    at[c].corner.x = c == 0 || c == 3 ? box->x : box->x + box->w;
    at[c].corner.y = c < 2 ? box->y : box->y + box->h;
  }
  /* "The used values of all border radii must be proportionally reduced by multiplying them by the minimum of the opposite
     corner scale factor and the adjacent corner scale factor." */
  for (int c = 0; c < 4; c++) {
    int next = (c + 1) % 4, side = c % 2; /* the top, right, bottom and left sides */
    double sum = radii[c][side] + radii[next][side], length = side == 0 ? box->w : box->h;
    if (sum > length) {
      f = glay__outline_lesser(f, length / sum);
    }
  }
  if (k[0] < 0 || k[1] < 0 || k[2] < 0 || k[3] < 0) {
    f = glay__outline_lesser(f, glay__outline_lesser(opposite_scale(at, radii, k, 0), opposite_scale(at, radii, k, 1)));
  }
  for (int c = 0; c < 4; c++) {
    double rx = radii[c][0] * f, ry = radii[c][1] * f, ix = inset[horizontal[c]], iy = inset[vertical[c]];
    Cut * cut = &s->cut[c];
    *cut = at[c];
    cut->corner.x = c == 0 || c == 3 ? s->inner.x : s->inner.x + s->inner.w;
    cut->corner.y = c < 2 ? s->inner.y : s->inner.y + s->inner.h;
    if (rx > 0 && ry > 0) {
      double coverage = 2 * glay__outline_lesser(rx / box->w, ry / box->h);
      corner_cut(cut, rx, ry, adjusted_inset(coverage, rx, ix), adjusted_inset(coverage, ry, iy), k[c]);
    }
  }
  /* What is left of the four sides, then of the four corners' chains. */
  for (int c = 0; c < 4; c++) {
    const Cut * p = &s->cut[c];
    const Cut * q = &s->cut[(c + 1) % 4];
    int side = c % 2;
    double from = glay__outline_greater(cut_reach(p, side, 0), 0), to = glay__outline_greater(cut_reach(q, side, 0), 0);
    double length = side == 0 ? s->inner.w : s->inner.h;
    At a, b;
    if (from + to > length + TOUCH) {
      continue;
    }
    memset(&a, 0, sizeof a);
    a.pt = p->corner;
    b = a;
    b.u = 1;
    b.pt = q->corner;
    if (side == 0) {
      a.pt.x += p->sx * from;
      b.pt.x += q->sx * to;
    }
    else {
      a.pt.y += p->sy * from;
      b.pt.y += q->sy * to;
    }
    if ((r = add_trimmed(s, &line, a, b, 1 << c | 1 << (c + 1) % 4, error)) != GLAY_OK) {
      return r;
    }
  }
  for (int c = 0; c < 4; c++) {
    const Cut * cut = &s->cut[c];
    Map out = {cut->sx, 0, cut->corner.x, 0, cut->sy, cut->corner.y};
    for (int i = 0; i < cut->n; i++) {
      Curve curve = map_curve(&out, &cut->curve[i]);
      At a = cut->a[i], b = cut->b[i];
      a.pt = map_pt(&out, a.pt);
      b.pt = map_pt(&out, b.pt);
      if ((r = add_trimmed(s, &curve, a, b, 1 << c, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (s->pieces == 0 && s->inner.w == 0 && s->inner.h == 0) {
    return add_point(s, map_pt(&s->to_line, s->cut[0].corner), error);
  }
  return GLAY_OK;
}

static GLAY_Result read_corner(const GMARK_CSS_Value * v, double * k, GLAY_Error * error);

/* A corner's cut as lines, from its end on the horizontal edge to its end on the vertical one, or the other way. */
static GLAY_Result cut_outline(const Cut * cut, bool forward, GLAY_Outline * p, GLAY_Error * error) {
  Map out = {cut->sx, 0, cut->corner.x, 0, cut->sy, cut->corner.y};
  GLAY_Result r = GLAY_OK;
  for (int n = 0; n < cut->n && r == GLAY_OK; n++) {
    int i = forward ? n : cut->n - 1 - n;
    Curve c = map_curve(&out, &cut->curve[i]);
    At a = cut->a[i], b = cut->b[i];
    size_t steps = cut->curve[i].kind == CURVE_LINE ? 1 : CHORDS_MAX / 4;
    a.pt = map_pt(&out, a.pt);
    b.pt = map_pt(&out, b.pt);
    for (size_t j = 0; j <= steps && r == GLAY_OK; j++) {
      double t = (double)(forward ? j : steps - j) / (double)steps;
      Pt at = j == 0 ? (forward ? a.pt : b.pt) : j == steps ? (forward ? b.pt : a.pt) : curve_at(&c, a.u + (b.u - a.u) * t).pt;
      r = glay__outline_line_to(p, at.x, at.y, error);
    }
  }
  return r;
}

bool glay__shape_corners_shaped(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, double radii[4][2],
    double k[4], GLAY_Result * result, GLAY_Error * error) {
  bool shaped = false;
  *result = GLAY_OK;
  for (int c = 0; c < 4; c++) {
    k[c] = 1;
    if (radii[c][0] > 0 && radii[c][1] > 0) {
      if ((*result = read_corner(gmark_css_computed_root(style, props->corner_shape[c]), &k[c], error)) != GLAY_OK) {
        return false;
      }
      shaped = shaped || k[c] != 1;
    }
  }
  return shaped;
}

GLAY_Result glay__shape_box_outline(GLAY_Outline * p, const GLAY_OutlineRect * box, double radii[4][2], const double k[4],
    GLAY_Error * error) {
  Cut cut[4];
  double f = 1;
  GLAY_Result r = GLAY_OK;
  memset(cut, 0, sizeof cut);
  for (int c = 0; c < 4; c++) {
    cut[c].sx = c == 0 || c == 3 ? 1 : -1;
    cut[c].sy = c < 2 ? 1 : -1;
    cut[c].corner.x = c == 0 || c == 3 ? box->x : box->x + box->w;
    cut[c].corner.y = c < 2 ? box->y : box->y + box->h;
  }
  for (int c = 0; c < 4; c++) {
    int next = (c + 1) % 4, side = c % 2;
    double sum = radii[c][side] + radii[next][side], length = side == 0 ? box->w : box->h;
    if (sum > length) {
      f = glay__outline_lesser(f, length / sum);
    }
  }
  if (k[0] < 0 || k[1] < 0 || k[2] < 0 || k[3] < 0) {
    f = glay__outline_lesser(f, glay__outline_lesser(opposite_scale(cut, radii, k, 0), opposite_scale(cut, radii, k, 1)));
  }
  for (int c = 0; c < 4; c++) {
    if (radii[c][0] * f > 0 && radii[c][1] * f > 0) {
      corner_cut(&cut[c], radii[c][0] * f, radii[c][1] * f, 0, 0, k[c]);
    }
  }
  /* Clockwise from the top side's left end, as a rounded rectangle's outline runs. */
  glay__outline_move_to(p, box->x + (cut[0].n ? cut[0].a[0].pt.x : 0), box->y);
  r = glay__outline_line_to(p, box->x + box->w - (cut[1].n ? cut[1].a[0].pt.x : 0), box->y, error);
  if (r == GLAY_OK) {
    r = cut_outline(&cut[1], true, p, error);
  }
  if (r == GLAY_OK) {
    r = glay__outline_line_to(p, box->x + box->w, box->y + box->h - (cut[2].n ? cut[2].b[cut[2].n - 1].pt.y : 0), error);
  }
  if (r == GLAY_OK) {
    r = cut_outline(&cut[2], false, p, error);
  }
  if (r == GLAY_OK) {
    r = glay__outline_line_to(p, box->x + (cut[3].n ? cut[3].a[0].pt.x : 0), box->y + box->h, error);
  }
  if (r == GLAY_OK) {
    r = cut_outline(&cut[3], true, p, error);
  }
  if (r == GLAY_OK) {
    r = glay__outline_line_to(p, box->x, box->y + (cut[0].n ? cut[0].b[cut[0].n - 1].pt.y : 0), error);
  }
  if (r == GLAY_OK) {
    r = cut_outline(&cut[0], false, p, error);
  }
  return r == GLAY_OK ? glay__outline_close(p, error) : r;
}

/* ---- the tree ---- */

static int by_place(const void * x, const void * y) {
  const Piece * a = (const Piece *)x;
  const Piece * b = (const Piece *)y;
  double ma = a->a.pt.y + a->b.pt.y, mb = b->a.pt.y + b->b.pt.y;
  if (ma != mb) {
    return ma < mb ? -1 : 1;
  }
  return a->seq < b->seq ? -1 : a->seq > b->seq ? 1 : 0;
}

/* The nodes over the pieces lo to hi, the first at `node`. */
static void build(const Piece * piece, const Curve * curve, Node * node, size_t lo, size_t hi) {
  if (hi - lo == 1) {
    const Piece * p = &piece[lo];
    node->x0 = glay__outline_lesser(p->a.pt.x, p->b.pt.x);
    node->x1 = glay__outline_greater(p->a.pt.x, p->b.pt.x);
    node->y0 = p->a.pt.y;
    node->y1 = p->b.pt.y;
    if (p->curve != NO_CURVE) {
      double err = curve[p->curve].err;
      node->x0 -= err;
      node->x1 += err;
      node->y0 -= err;
      node->y1 += err;
    }
  }
  else {
    size_t mid = lo + (hi - lo) / 2;
    const Node * l = node + 1;
    const Node * r = node + 2 * (mid - lo);
    build(piece, curve, node + 1, lo, mid);
    build(piece, curve, node + 2 * (mid - lo), mid, hi);
    node->x0 = glay__outline_lesser(l->x0, r->x0);
    node->x1 = glay__outline_greater(l->x1, r->x1);
    node->y0 = glay__outline_lesser(l->y0, r->y0);
    node->y1 = glay__outline_greater(l->y1, r->y1);
  }
}

static GLAY_Result finish(GLAY_ShapeContour * s, GLAY_Error * error) {
  double y0 = DBL_MAX, y1 = -DBL_MAX;
  for (size_t i = 0; i < s->pieces; i++) {
    y0 = glay__outline_lesser(y0, s->piece[i].a.pt.y);
    y1 = glay__outline_greater(y1, s->piece[i].b.pt.y);
  }
  if (s->margin == 0 && y1 - y0 <= TOUCH) {
    s->pieces = 0; /* "If the shape is only a horizontal line, then it is an empty float area" */
  }
  if (s->pieces == 0) {
    return GLAY_OK;
  }
  if (s->pieces > ((size_t)-1) / (2 * sizeof *s->node)) {
    return fail(error, GLAY_ERR_LIMIT, "A shape has too many segments", "shape-outside");
  }
  s->node = (Node *)s->a->malloc_fn(s->a->ctx, 2 * s->pieces * sizeof *s->node);
  if (!s->node) {
    return fail(error, GLAY_ERR_OOM, "Out of memory building a float's shape", "shape-outside");
  }
  if (s->pieces > 1) {
    qsort(s->piece, s->pieces, sizeof *s->piece, by_place);
  }
  build(s->piece, s->curve, s->node, 0, s->pieces);
  return GLAY_OK;
}

/* ---- asking ---- */

/* The furthest the outline reaches toward one side over the band (y0, y1). Positions along the line are multiplied by `sign`, so
   the furthest is always the greatest. */
typedef struct Ask {
  const GLAY_ShapeContour * s;
  double y0, y1;
  bool point; /* the band is the one position y0 */
  double sign;
  bool any;
  double best;
  GLAY_Unit unit; /* `best` as the answer rounds it: what cannot change this is not looked at */
  int work;
} Ask;

/* An end of the area as a length: rounded as every length is, toward zero, so that an end that is on a whole unit but for the
   arithmetic is there and not a unit past it. */
static GLAY_Unit length_of(double v) {
  GLAY_Unit u = glay_unit_zero();
  (void)glay_unit_from_px(v, &u, NULL);
  return u;
}

static bool matters(const Ask * q, double v) {
  return v > q->best && (!q->any || glay_unit_cmp(length_of(v), q->unit) > 0);
}

static void offer(Ask * q, double v) {
  if (v > q->best) {
    q->best = v;
    q->unit = length_of(v);
    q->any = true;
  }
}

/* Whether what lies between the block positions a and b, grown by `m`, is in the band. */
static bool reaches(const Ask * q, double a, double b, double m) {
  if (!(b + m > q->y0 + TOUCH)) {
    return false;
  }
  if (q->point && q->s->sharp) {
    return a - m < q->y0 - TOUCH;
  }
  return q->point ? a - m <= q->y0 + TOUCH : a - m < q->y1 - TOUCH;
}

/* How much further than itself a point at the block position y reaches in the band: sqrt(m^2 - d^2). */
static double lift(const Ask * q, double y) {
  double m = q->s->margin, d = y < q->y0 ? q->y0 - y : y > q->y1 ? y - q->y1 : 0;
  return d < m ? gmath_sqrt((m - d) * (m + d)) : 0;
}

/* The furthest a straight line from a to b reaches: where it leaves the band's reach, an end, or where its slope and the
   disc's agree, d / m = dx / length. */
static double line_reach(const Ask * q, Pt a, Pt b) {
  double m = q->s->margin, dx, dy, lo, hi, y, x;
  a.x *= q->sign;
  b.x *= q->sign;
  if (a.y > b.y) {
    Pt t = a;
    a = b;
    b = t;
  }
  lo = glay__outline_greater(a.y, q->y0 - m);
  hi = glay__outline_lesser(b.y, q->y1 + m);
  if (lo > hi + TOUCH) {
    return -DBL_MAX;
  }
  lo = glay__outline_lesser(lo, hi);
  dx = b.x - a.x;
  dy = b.y - a.y;
  if (!(dy > 0)) {
    return glay__outline_greater(a.x, b.x) + lift(q, a.y);
  }
  y = dx > 0 ? q->y1 : q->y0;
  if (m > 0) {
    y += m * (dx / glay__outline_hyp(dx, dy));
  }
  y = clamp(y, lo, hi);
  x = y - a.y < b.y - y ? a.x + dx * ((y - a.y) / dy) : b.x - dx * ((b.y - y) / dy);
  return x + lift(q, y);
}

/* An upper bound of what a part of a curve reaches. */
static double part_bound(const Ask * q, const Curve * c, const At * a, const At * b) {
  Pt hull[4];
  int n = curve_hull(c, a, b, hull);
  double best = -DBL_MAX;
  for (int i = 0; i < n; i++) {
    for (int j = i + 1; j < n; j++) {
      best = glay__outline_greater(best, line_reach(q, hull[i], hull[j]));
    }
  }
  return best;
}

typedef struct Part {
  At a, b;
  double bound;
} Part;

/* The furthest a monotone curve reaches with a margin, by branch and bound. */
static void curve_reach(Ask * q, const Curve * c, const At * a, const At * b) {
  Part stack[64];
  int n = 1;
  stack[0].a = *a;
  stack[0].b = *b;
  stack[0].bound = part_bound(q, c, a, b);
  for (int e = 0; e < 2; e++) {
    Pt p = e == 0 ? a->pt : b->pt;
    if (reaches(q, p.y, p.y, q->s->margin)) {
      offer(q, p.x * q->sign + lift(q, p.y));
    }
  }
  while (n > 0) {
    Part p = stack[--n], half[2];
    At m;
    double u;
    if (!matters(q, p.bound)) {
      continue;
    }
    u = p.a.u + (p.b.u - p.a.u) / 2;
    if (q->work <= 0 || n + 2 > 64 || gmath_fabs(p.b.u - p.a.u) < 1e-13) {
      offer(q, p.bound);
      continue;
    }
    q->work--;
    m = curve_at(c, u);
    if (reaches(q, m.pt.y, m.pt.y, q->s->margin)) {
      offer(q, m.pt.x * q->sign + lift(q, m.pt.y));
    }
    half[0].a = p.a;
    half[0].b = half[1].a = m;
    half[1].b = p.b;
    for (int k = 0; k < 2; k++) {
      double y0 = glay__outline_lesser(half[k].a.pt.y, half[k].b.pt.y),
             y1 = glay__outline_greater(half[k].a.pt.y, half[k].b.pt.y);
      half[k].bound = reaches(q, y0, y1, q->s->margin)
          ? glay__outline_lesser(p.bound, part_bound(q, c, &half[k].a, &half[k].b))
          : -DBL_MAX;
    }
    /* the likelier half on top */
    for (int k = 0; k < 2; k++) {
      const Part * h = &half[(half[0].bound > half[1].bound) == (k == 0) ? 1 : 0];
      if (h->bound > -DBL_MAX) {
        stack[n++] = *h;
      }
    }
  }
}

static void piece_reach(Ask * q, const Piece * p) {
  const Curve * c = p->curve == NO_CURVE ? NULL : &q->s->curve[p->curve];
  double err = c ? c->err : 0;
  if (!reaches(q, p->a.pt.y, p->b.pt.y, q->s->margin + err)) {
    return;
  }
  if (!c) {
    offer(q, line_reach(q, p->a.pt, p->b.pt));
    return;
  }
  if (err > 0) {
    /* What rounding may have moved the curve by is given away on every side. */
    Ask wide = *q;
    wide.y0 -= err;
    wide.y1 += err;
    offer(q, part_bound(&wide, c, &p->a, &p->b) + err);
    return;
  }
  if (q->s->margin > 0) {
    curve_reach(q, c, &p->a, &p->b);
    return;
  }
  /* The far end, or where the curve leaves the band on the way to it. */
  {
    bool rising = (p->b.pt.x - p->a.pt.x) * q->sign > 0;
    const At * end = rising ? &p->b : &p->a;
    double edge = rising ? q->y1 : q->y0;
    if (rising ? end->pt.y <= edge : end->pt.y >= edge) {
      offer(q, end->pt.x * q->sign);
    }
    else if (rising ? p->a.pt.y >= edge : p->b.pt.y <= edge) {
      offer(q, (rising ? &p->a : &p->b)->pt.x * q->sign); /* it only touches the band */
    }
    else {
      Arc arc;
      At lo, hi;
      arc.c = c;
      arc.a = p->a;
      arc.b = p->b;
      arc_cross(&arc, 1, edge, &lo, &hi);
      offer(q, glay__outline_greater(lo.pt.x * q->sign, hi.pt.x * q->sign));
    }
  }
}

typedef struct Range {
  size_t node, lo, hi;
  double bound;
} Range;

/* An upper bound of what the pieces of a node reach; -DBL_MAX when none is in the band. */
static double node_bound(const Ask * q, const Node * n) {
  double y;
  if (!reaches(q, n->y0, n->y1, q->s->margin)) {
    return -DBL_MAX;
  }
  y = n->y1 < q->y0 ? n->y1 : n->y0 > q->y1 ? n->y0 : q->y0;
  y = y < n->y0 && n->y0 <= q->y1 ? n->y0 : y;
  return (q->sign > 0 ? n->x1 : -n->x0) + lift(q, y);
}

static void outline_reach(Ask * q) {
  const GLAY_ShapeContour * s = q->s;
  Range stack[72];
  int n = 0;
  stack[n].node = stack[n].lo = 0;
  stack[n].hi = s->pieces;
  stack[n].bound = node_bound(q, &s->node[stack[n].node]);
  n++;
  while (n > 0) {
    Range r = stack[--n], half[2];
    size_t mid;
    if (r.bound == -DBL_MAX || !matters(q, r.bound)) {
      continue;
    }
    if (r.hi - r.lo == 1) {
      piece_reach(q, &s->piece[r.lo]);
      continue;
    }
    if (q->work <= 0) {
      offer(q, r.bound);
      continue;
    }
    q->work--;
    mid = r.lo + (r.hi - r.lo) / 2;
    half[0].node = r.node + 1;
    half[0].lo = r.lo;
    half[0].hi = half[1].lo = mid;
    half[1].node = r.node + 2 * (mid - r.lo);
    half[1].hi = r.hi;
    half[0].bound = node_bound(q, &s->node[half[0].node]);
    half[1].bound = node_bound(q, &s->node[half[1].node]);
    /* the likelier half on top */
    if (half[0].bound > half[1].bound) {
      stack[n++] = half[1];
      stack[n++] = half[0];
    }
    else {
      stack[n++] = half[0];
      stack[n++] = half[1];
    }
  }
}

/* How far the area reaches toward line-right (`sign` 1) or line-left (-1) over the band, times `sign`; false when it is not in
   the band. */
static bool side_reach(const GLAY_ShapeContour * s, double y0, double y1, bool point, double sign, double * out, size_t * steps) {
  Ask q;
  memset(&q, 0, sizeof q);
  q.s = s;
  q.y0 = y0;
  q.y1 = y1;
  q.point = point;
  q.sign = sign;
  q.best = -DBL_MAX;
  q.work = WORK_MAX;
  outline_reach(&q);
  *steps += (size_t)(WORK_MAX - q.work);
  *out = q.best * sign;
  return q.any;
}

GLAY_ShapeRoom glay__shape_room(const GLAY_ShapeContour * s, GLAY_Unit start, GLAY_Unit end) {
  GLAY_ShapeRoom room;
  bool point = glay_unit_cmp(end, start) <= 0;
  double y0 = glay_unit_to_px(start), y1 = point ? y0 : glay_unit_to_px(end), left, right;
  memset(&room, 0, sizeof room);
  room.line_left = room.line_right = glay_unit_max_of(s->width, glay_unit_zero());
  /* The area is clipped to the margin box in the block direction too. A line of no height is beside a float only "below the
     top margin edge of the float" (CSS 2, 9.5), so not at that edge. */
  if ((s->pieces == 0 && !s->rows) || (point && (y0 <= 0 || y0 >= s->h))) {
    return room;
  }
  y0 = glay__outline_greater(y0, 0);
  y1 = glay__outline_lesser(y1, s->h);
  if (!point && !(y0 < y1)) {
    return room;
  }
  if (s->rows) {
    if (!glay__shape_rows_reach(s->rows, y0, y1, point, &left, &right, &room.steps)) {
      return room;
    }
  }
  else if (!side_reach(s, y0, y1, point, 1, &right, &room.steps) || !side_reach(s, y0, y1, point, -1, &left, &room.steps)) {
    return room;
  }
  room.any = true;
  left = clamp(left, 0, s->w);
  right = clamp(right, 0, s->w);
  /* From each edge to the area. */
  room.line_left = glay_unit_neg(length_of(-left));
  room.line_right = glay_unit_max_of(glay_unit_sub(s->width, length_of(right), NULL), glay_unit_zero());
  return room;
}

size_t glay__shape_pieces(const GLAY_ShapeContour * contour) {
  return contour->rows ? glay__shape_rows_count(contour->rows) : contour->pieces;
}

/* ---- from a style ---- */

static GLAY_Result find(
    const GMARK_CSS_Registry * registry, const char * name, GMARK_CSS_Property_Id * out, GLAY_Error * error) {
  *out = gmark_css_registry_find_property(registry, name, strlen(name));
  if (*out == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "The registry has no property a float's shape reads", name);
  }
  return GLAY_OK;
}

GLAY_Result glay__shape_props_init(GLAY_ShapeProps * props, const GMARK_CSS_Registry * registry, GLAY_Error * error) {
  static const char * const radius[4] = {"border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius",
      "border-bottom-left-radius"};
  static const char * const shape[4] = {"corner-top-left-shape", "corner-top-right-shape", "corner-bottom-right-shape",
      "corner-bottom-left-shape"};
  GLAY_Result r;
  memset(props, 0, sizeof *props);
  if ((r = find(registry, "shape-outside", &props->shape_outside, error)) != GLAY_OK ||
      (r = find(registry, "shape-inside", &props->shape_inside, error)) != GLAY_OK ||
      (r = find(registry, "shape-padding", &props->shape_padding, error)) != GLAY_OK ||
      (r = find(registry, "shape-margin", &props->shape_margin, error)) != GLAY_OK ||
      (r = find(registry, "shape-image-threshold", &props->shape_image_threshold, error)) != GLAY_OK) {
    return r;
  }
  for (int c = 0; c < 4; c++) {
    if ((r = find(registry, radius[c], &props->border_radius[c], error)) != GLAY_OK ||
        (r = find(registry, shape[c], &props->corner_shape[c], error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

typedef enum ShapeBoxKind { BOX_MARGIN, BOX_BORDER, BOX_HALF_BORDER, BOX_PADDING, BOX_CONTENT } ShapeBoxKind;

/* A computed `shape-outside` or `shape-inside`: its basic shape (NULL without one) and its box, unless it has one that of `*box`;
   false when it is an image. */
static bool read_shape(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** fn, ShapeBoxKind * box) {
  static const struct {
    const char * name;
    ShapeBoxKind kind;
  } boxes[] = {{"margin-box", BOX_MARGIN}, {"border-box", BOX_BORDER}, {"half-border-box", BOX_HALF_BORDER},
      {"padding-box", BOX_PADDING}, {"content-box", BOX_CONTENT}};
  static const char * const shapes[] = {"path", "shape", "circle", "ellipse", "inset", "polygon"};
  size_t n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  const GMARK_CSS_Value * items = v->kind == GMARK_CSS_VAL_LIST ? v->children : v;
  *fn = NULL;
  for (size_t i = 0; i < n; i++) {
    bool known = false;
    for (size_t k = 0; k < sizeof boxes / sizeof boxes[0] && !known; k++) {
      if (glay__outline_is_word(&items[i], boxes[k].name)) {
        *box = boxes[k].kind;
        known = true;
      }
    }
    for (size_t k = 0; k < sizeof shapes / sizeof shapes[0] && !known; k++) {
      if (glay__outline_is_function(&items[i], shapes[k])) {
        *fn = &items[i];
        known = true;
      }
    }
    if (!known) {
      return false;
    }
  }
  return n > 0;
}

bool glay__shape_value_image(const GMARK_CSS_Value * v) {
  const GMARK_CSS_Value * fn;
  ShapeBoxKind box = BOX_MARGIN;
  return !read_shape(v, &fn, &box);
}

GLAY_ShapeKind glay__shape_kind(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, props->shape_outside) : NULL;
  const GMARK_CSS_Value * fn;
  ShapeBoxKind box = BOX_MARGIN;
  if (!v || glay__is_keyword(v, "none")) {
    return GLAY_SHAPE_NONE;
  }
  if (!read_shape(v, &fn, &box)) {
    return GLAY_SHAPE_IMAGE;
  }
  return GLAY_SHAPE_GEOMETRY;
}

/* The superellipse parameter of a computed `corner-*-shape`, `superellipse(K)`: past ±K_SQUARE for an infinity. */
static GLAY_Result read_corner(const GMARK_CSS_Value * v, double * k, GLAY_Error * error) {
  GLAY_OutlineAtoms a;
  const GMARK_CSS_Value * f;
  const GMARK_CSS_Value * n;
  glay__outline_atoms_start(&a, v, v ? 1 : 0);
  f = glay__outline_atoms_next(&a);
  if (glay__outline_is_function(f, "superellipse")) {
    glay__outline_atoms_start(&a, f->children, f->child_count);
    n = glay__outline_atoms_next(&a);
    if (glay__outline_is_word(n, "infinity") || glay__outline_is_word(n, "-infinity")) {
      *k = glay__outline_is_word(n, "infinity") ? 2 * K_SQUARE : -2 * K_SQUARE;
      return GLAY_OK;
    }
    if (n && (n->kind == GMARK_CSS_VAL_NUMBER || n->kind == GMARK_CSS_VAL_INTEGER || n->kind == GMARK_CSS_VAL_ZERO)) {
      *k = clamp(n->number, -2 * K_SQUARE, 2 * K_SQUARE);
      return GLAY_OK;
    }
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a corner shape layout does not know", "corner-shape");
}

/* The line-relative coordinates of the margin box `w` by `h`: the block axis from the side blocks start at, the line from
   the side left-to-right text starts at (CSS Writing Modes 4, line-left). */
static Map line_map(const GMARK_CSS_Flow * flow, double w, double h) {
  GMARK_CSS_Flow ltr = *flow;
  GMARK_CSS_Side block, line;
  Map m = {0, 0, 0, 0, 0, 0};
  ltr.direction = GMARK_CSS_DIRECTION_LTR;
  block = gmark_css_flow_block_side(&ltr, false);
  line = gmark_css_flow_inline_side(&ltr, false);
  if (line == GMARK_CSS_SIDE_TOP || line == GMARK_CSS_SIDE_BOTTOM) {
    m.xy = line == GMARK_CSS_SIDE_TOP ? 1 : -1;
    m.x0 = line == GMARK_CSS_SIDE_TOP ? 0 : h;
    m.yx = block == GMARK_CSS_SIDE_LEFT ? 1 : -1;
    m.y0 = block == GMARK_CSS_SIDE_LEFT ? 0 : w;
  }
  else {
    m.xx = 1;
    m.yy = 1;
  }
  return m;
}

static double px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

GLAY_Result glay__shape_margin(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit basis, double * out,
    bool * clamped, GLAY_Error * error) {
  return glay__outline_length(gmark_css_computed_root(style, props->shape_margin), px(basis), glay__used_zoom(style), out,
      clamped, "shape-margin", error);
}

GLAY_Result glay__shape_padding(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit basis, double * out,
    bool * clamped, GLAY_Error * error) {
  return glay__outline_length(gmark_css_computed_root(style, props->shape_padding), px(basis), glay__used_zoom(style), out,
      clamped, "shape-padding", error);
}

static GLAY_OutlineRect content_box(const GLAY_ShapeBox * box);
static GLAY_ShapeContour * shape_new(const GLAY_Allocator * a, GLAY_Error * error);

/* The margin box the area is clipped to, and the margin round the shape; `*border` is the border box in it. False with nothing
   left of the margin box. */
static GLAY_Result frame(GLAY_ShapeContour * s, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, GLAY_OutlineRect * border, bool * any, bool * clamped, GLAY_Error * error) {
  bool upright;
  double w, h;
  GLAY_Result r;
  *any = false;
  border->x = px(box->margin[GMARK_CSS_SIDE_LEFT]);
  border->y = px(box->margin[GMARK_CSS_SIDE_TOP]);
  border->w = px(box->width);
  border->h = px(box->height);
  w = border->w + border->x + px(box->margin[GMARK_CSS_SIDE_RIGHT]);
  h = border->h + border->y + px(box->margin[GMARK_CSS_SIDE_BOTTOM]);
  s->to_line = line_map(&box->flow, w, h);
  upright = s->to_line.xx != 0;
  s->w = upright ? w : h;
  s->h = upright ? h : w;
  (void)glay_unit_from_px(s->w, &s->width, clamped); /* a sum of lengths: exact */
  if (!(s->w >= 0) || !(s->h > 0)) {
    return GLAY_OK; /* negative margins have left no margin box to clip the shape to */
  }
  if ((r = glay__shape_margin(props, style, box->margin_basis, &s->margin, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!(s->margin > TOUCH)) {
    s->margin = 0;
  }
  *any = true;
  return GLAY_OK;
}

/* The outline of `v`, in the box `kind` where it names none; `border` is the border box in the margin box. */
static GLAY_Result draw(GLAY_ShapeContour * s, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, const GMARK_CSS_Value * v, ShapeBoxKind kind, const GLAY_OutlineRect * of, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * fn = NULL;
  double zoom = glay__used_zoom(style), inset[4];
  const GLAY_OutlineRect border = *of;
  GLAY_Result r;
  if (!v || !read_shape(v, &fn, &kind)) {
    return fail(error, GLAY_ERR_INTERNAL, "A box's shape is asked for that is not a geometry", "shape-outside");
  }
  for (int side = 0; side < 4; side++) {
    double b = px(box->border[side]);
    double g = px(box->gutter[side]);
    inset[side] = kind == BOX_MARGIN ? -px(box->margin[side])
        : kind == BOX_BORDER         ? 0
        : kind == BOX_HALF_BORDER    ? b / 2
        : kind == BOX_PADDING        ? b + g
                                     : b + g + px(box->padding[side]);
  }
  if (fn) {
    GLAY_OutlineFrame at;
    GLAY_Outline path;
    memset(&at, 0, sizeof at);
    at.rb.x = border.x + inset[GMARK_CSS_SIDE_LEFT];
    at.rb.y = border.y + inset[GMARK_CSS_SIDE_TOP];
    at.rb.w = glay__outline_greater(border.w - inset[GMARK_CSS_SIDE_LEFT] - inset[GMARK_CSS_SIDE_RIGHT], 0);
    at.rb.h = glay__outline_greater(border.h - inset[GMARK_CSS_SIDE_TOP] - inset[GMARK_CSS_SIDE_BOTTOM], 0);
    at.zoom = zoom;
    /* CSS Shapes 1 (3.1) reduces insets of more than the box to it; browsers put the shape, of no size, where the top and
       left insets do, which shows with a `shape-margin`. */
    at.insets_kept = true;
    at.clamped = clamped;
    at.field = "shape-outside";
    s->sharp = glay__outline_is_function(fn, "polygon");
    glay__outline_init(&path, s->a, clamped, "shape-outside");
    if ((r = glay__outline_basic_shape(&path, &at, fn, error)) == GLAY_OK && !(s->none = path.unreadable)) {
      r = add_outline(s, &path, error);
    }
    glay__outline_free(&path);
  }
  else {
    double radii[4][2], k[4] = {1, 1, 1, 1};
    for (int c = 0; c < 4; c++) {
      GLAY_OutlineAtoms a;
      const GMARK_CSS_Value * x;
      const GMARK_CSS_Value * y;
      glay__outline_atoms_start(&a, gmark_css_computed_root(style, props->border_radius[c]), 1);
      x = glay__outline_atoms_next(&a);
      y = glay__outline_atoms_next(&a);
      if ((r = glay__outline_length(x, border.w, zoom, &radii[c][0], clamped, "border-radius", error)) != GLAY_OK ||
          (r = glay__outline_length(y ? y : x, border.h, zoom, &radii[c][1], clamped, "border-radius", error)) != GLAY_OK) {
        return r;
      }
      if (radii[c][0] > 0 && radii[c][1] > 0) {
        if ((r = read_corner(gmark_css_computed_root(style, props->corner_shape[c]), &k[c], error)) != GLAY_OK) {
          return r;
        }
      }
    }
    r = add_box(s, &border, inset, radii, k, error);
  }
  return r;
}

static GLAY_Result fill(GLAY_ShapeContour * s, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, bool * clamped, GLAY_Error * error) {
  GLAY_OutlineRect border;
  bool any;
  GLAY_Result r;
  if ((r = frame(s, props, style, box, &border, &any, clamped, error)) != GLAY_OK || !any ||
      (r = draw(s, props, style, box, gmark_css_computed_root(style, props->shape_outside), BOX_MARGIN, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  return finish(s, error);
}

/* ---- an outline as edges ---- */

/* How many chords a curve is drawn with from `u0` to `u1`: a chord over du is off by at most du^2 / 8 of the second derivative. */
static size_t chords(const Curve * c, double u0, double u1) {
  double most = 0, n;
  if (c->kind == CURVE_CONIC && c->e != 1) {
    return CHORDS_MAX / 4; /* a superellipse's corner, whose second derivative has no bound */
  }
  if (c->kind == CURVE_CUBIC) {
    for (int k = 0; k < 2; k++) {
      double x = c->v[k].x - 2 * c->v[k + 1].x + c->v[k + 2].x, y = c->v[k].y - 2 * c->v[k + 1].y + c->v[k + 2].y;
      most = glay__outline_greater(most, 6 * glay__outline_hyp(x, y));
    }
  }
  else if (c->kind == CURVE_CONIC) {
    most = glay__outline_hyp(c->v[1].x, c->v[1].y) + glay__outline_hyp(c->v[2].x, c->v[2].y);
  }
  n = gmath_ceil(gmath_fabs(u1 - u0) * gmath_sqrt(most / (8 * GLAY_SHAPE_CHORD)));
  return n > 1 ? n < CHORDS_MAX ? (size_t)n : CHORDS_MAX : 1;
}

static void edge_put(GLAY_ShapeEdge * at, Pt a, Pt b, bool up) {
  at->x0 = a.x;
  at->y0 = a.y;
  at->x1 = b.x;
  at->y1 = b.y;
  at->up = up;
}

/* Whether the value's basic shape fills by the even-odd rule. (A shape with one outline that does not cross itself may be filled by
   either; a box's outline is put together from its sides and corners in no one direction, so by that one.) */
static bool even_odd(const GMARK_CSS_Value * v) {
  const GMARK_CSS_Value * fn = NULL;
  ShapeBoxKind kind = BOX_MARGIN;
  GLAY_OutlineAtoms a;
  if (!read_shape(v, &fn, &kind) || !fn) {
    return true;
  }
  if (!glay__outline_is_function(fn, "path") && !glay__outline_is_function(fn, "shape") && !glay__outline_is_function(fn, "polygon")) {
    return true;
  }
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  return glay__outline_is_word(glay__outline_atoms_next(&a), "evenodd");
}

GLAY_Result glay__shape_edges(const GLAY_Allocator * a, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, const GMARK_CSS_Value * v, bool content, GLAY_ShapeEdges * out, bool * clamped, GLAY_Error * error) {
  GLAY_ShapeContour * s = shape_new(a, error);
  GLAY_OutlineRect border;
  bool any;
  size_t n = 0;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!s) {
    return GLAY_ERR_OOM;
  }
  if ((r = frame(s, props, style, box, &border, &any, clamped, error)) != GLAY_OK ||
      (r = draw(s, props, style, box, v, content ? BOX_CONTENT : BOX_MARGIN, &border, clamped, error)) != GLAY_OK) {
    glay__shape_unref(s);
    return r;
  }
  out->none = s->none;
  out->even_odd = even_odd(v);
  for (size_t i = 0; i < s->pieces; i++) {
    const Piece * p = &s->piece[i];
    n += p->curve == NO_CURVE ? 1 : chords(&s->curve[p->curve], p->a.u, p->b.u);
    if (n > GLAY_SHAPE_EDGES_MAX) {
      glay__shape_unref(s);
      return fail(error, GLAY_ERR_LIMIT, "The outline text is to flow in has too many segments", "shape-inside");
    }
  }
  if (n && !(out->edge = (GLAY_ShapeEdge *)a->calloc_fn(a->ctx, n, sizeof *out->edge))) {
    glay__shape_unref(s);
    return fail(error, GLAY_ERR_OOM, "Out of memory building a shape text flows in", "shape-inside");
  }
  for (size_t i = 0; i < s->pieces; i++) {
    const Piece * p = &s->piece[i];
    const size_t k = p->curve == NO_CURVE ? 1 : chords(&s->curve[p->curve], p->a.u, p->b.u);
    Pt from = p->a.pt;
    for (size_t j = 1; j <= k; j++) {
      Pt to = j == k ? p->b.pt : curve_at(&s->curve[p->curve], p->a.u + (p->b.u - p->a.u) * (double)j / (double)k).pt;
      edge_put(&out->edge[out->count++], from, to, p->up);
      from = to;
    }
  }
  glay__shape_unref(s);
  return GLAY_OK;
}

GLAY_LogicalRect glay__shape_content(const GLAY_ShapeBox * box, bool * clamped) {
  const double w = px(box->width) + px(box->margin[GMARK_CSS_SIDE_LEFT]) + px(box->margin[GMARK_CSS_SIDE_RIGHT]);
  const double h = px(box->height) + px(box->margin[GMARK_CSS_SIDE_TOP]) + px(box->margin[GMARK_CSS_SIDE_BOTTOM]);
  const Map m = line_map(&box->flow, w, h);
  GLAY_OutlineRect at = content_box(box);
  Pt a = {at.x, at.y}, b = {at.x + at.w, at.y + at.h};
  GLAY_LogicalRect out;
  a = map_pt(&m, a);
  b = map_pt(&m, b);
  memset(&out, 0, sizeof out);
  (void)glay_unit_from_px(glay__outline_lesser(a.x, b.x), &out.offset.inline_offset, clamped);
  (void)glay_unit_from_px(glay__outline_lesser(a.y, b.y), &out.offset.block_offset, clamped);
  (void)glay_unit_from_px(gmath_fabs(b.x - a.x), &out.size.inline_size, clamped);
  (void)glay_unit_from_px(gmath_fabs(b.y - a.y), &out.size.block_size, clamped);
  return out;
}

/* ---- from an image ---- */

/* The content box, in px in the margin box. */
static GLAY_OutlineRect content_box(const GLAY_ShapeBox * box) {
  double in[4];
  GLAY_OutlineRect r;
  for (int side = 0; side < 4; side++) {
    in[side] = px(box->border[side]) + px(box->gutter[side]) + px(box->padding[side]);
  }
  r.x = px(box->margin[GMARK_CSS_SIDE_LEFT]) + in[GMARK_CSS_SIDE_LEFT];
  r.y = px(box->margin[GMARK_CSS_SIDE_TOP]) + in[GMARK_CSS_SIDE_TOP];
  r.w = glay__outline_greater(px(box->width) - in[GMARK_CSS_SIDE_LEFT] - in[GMARK_CSS_SIDE_RIGHT], 0);
  r.h = glay__outline_greater(px(box->height) - in[GMARK_CSS_SIDE_TOP] - in[GMARK_CSS_SIDE_BOTTOM], 0);
  return r;
}

bool glay__shape_image_size(const GLAY_ShapeBox * box, uint64_t most, uint32_t * width, uint32_t * height) {
  GLAY_OutlineRect at = content_box(box);
  double w = glay__outline_greater(gmath_floor(at.w + 0.5), 1), h = glay__outline_greater(gmath_floor(at.h + 0.5), 1);
  double limit = most ? (double)most : 1;
  *width = *height = 0;
  if (!(at.w > 0) || !(at.h > 0)) {
    return false;
  }
  if (w * h > limit) {
    /* Both sides by the same factor, but none below a pixel. */
    double f = gmath_sqrt(limit / w / h);
    double least = glay__outline_lesser(w, h) * f;
    if (least < 1) {
      double other = glay__outline_lesser(glay__outline_greater(w, h), limit);
      w = w < h ? 1 : other;
      h = w == 1 ? other : 1;
    }
    else {
      w = gmath_floor(w * f);
      h = gmath_floor(h * f);
    }
  }
  *width = (uint32_t)w;
  *height = (uint32_t)h;
  return true;
}

static double read_threshold(const GMARK_CSS_Value * v) {
  double t = 0;
  if (v && v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    if (!gmark_css_percentage_resolve(v, 1, &t)) {
      t = 0;
    }
  }
  else if (v && glay__outline_is_number(v)) {
    t = v->number;
  }
  return clamp(t, 0, 1);
}

void glay__shape_pixels(const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box,
    const uint8_t * alpha, uint32_t width, uint32_t height, size_t stride, GLAY_ShapePixels * out) {
  GLAY_OutlineRect at = content_box(box);
  const Map m = line_map(&box->flow, px(box->width) + px(box->margin[GMARK_CSS_SIDE_LEFT]) + px(box->margin[GMARK_CSS_SIDE_RIGHT]),
      px(box->height) + px(box->margin[GMARK_CSS_SIDE_TOP]) + px(box->margin[GMARK_CSS_SIDE_BOTTOM]));
  Pt a = {at.x, at.y}, b = {at.x + at.w, at.y + at.h};
  const bool upright = m.xx != 0;
  a = map_pt(&m, a);
  b = map_pt(&m, b);
  out->alpha = alpha;
  out->row = upright ? (ptrdiff_t)stride : 1;
  out->pixel = upright ? 1 : (ptrdiff_t)stride;
  out->rows = upright ? height : width;
  out->pixels = upright ? width : height;
  /* Where a row or its pixels run against the image's, from its other end. */
  if (b.y < a.y) {
    out->alpha += (ptrdiff_t)(out->rows - 1) * out->row;
    out->row = -out->row;
  }
  if (b.x < a.x) {
    out->alpha += (ptrdiff_t)(out->pixels - 1) * out->pixel;
    out->pixel = -out->pixel;
  }
  out->top = glay__outline_lesser(a.y, b.y);
  out->left = glay__outline_lesser(a.x, b.x);
  out->row_size = gmath_fabs(b.y - a.y) / (double)out->rows;
  out->pixel_size = gmath_fabs(b.x - a.x) / (double)out->pixels;
  out->threshold = read_threshold(gmark_css_computed_root(style, props->shape_image_threshold));
  out->margin = 0;
}

static GLAY_Result fill_image(GLAY_ShapeContour * s, const GLAY_ShapeProps * props, const GMARK_CSS_Computed_Style * style,
    const GLAY_ShapeBox * box, const uint8_t * alpha, uint32_t width, uint32_t height, size_t stride, bool * clamped,
    GLAY_Error * error) {
  GLAY_OutlineRect border;
  GLAY_ShapePixels p;
  bool any;
  GLAY_Result r;
  if ((r = frame(s, props, style, box, &border, &any, clamped, error)) != GLAY_OK || !any || !width || !height || !alpha) {
    return r;
  }
  glay__shape_pixels(props, style, box, alpha, width, height, stride, &p);
  p.margin = s->margin;
  return glay__shape_rows_create(s->a, &p, &s->rows, error);
}

static GLAY_ShapeContour * shape_new(const GLAY_Allocator * a, GLAY_Error * error) {
  GLAY_ShapeContour * s = (GLAY_ShapeContour *)a->malloc_fn(a->ctx, sizeof *s);
  if (!s) {
    (void)fail(error, GLAY_ERR_OOM, "Out of memory building a float's shape", "shape-outside");
    return NULL;
  }
  memset(s, 0, sizeof *s);
  gcu_atomic_size_init(&s->refs, 1);
  s->a = a;
  return s;
}

static GLAY_Result shape_done(GLAY_ShapeContour * s, GLAY_Result r, GLAY_ShapeContour ** out) {
  if (r != GLAY_OK || s->none) {
    glay__shape_unref(s);
    return r;
  }
  *out = s;
  return GLAY_OK;
}

GLAY_Result glay__shape_create(const GLAY_Allocator * allocator, const GLAY_ShapeProps * props,
    const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box, bool * clamped, GLAY_ShapeContour ** out,
    GLAY_Error * error) {
  GLAY_ShapeContour * s = shape_new(allocator, error);
  *out = NULL;
  return s ? shape_done(s, fill(s, props, style, box, clamped, error), out) : GLAY_ERR_OOM;
}

GLAY_Result glay__shape_create_image(const GLAY_Allocator * allocator, const GLAY_ShapeProps * props,
    const GMARK_CSS_Computed_Style * style, const GLAY_ShapeBox * box, const uint8_t * alpha, uint32_t width, uint32_t height,
    size_t stride, bool * clamped, GLAY_ShapeContour ** out, GLAY_Error * error) {
  GLAY_ShapeContour * s = shape_new(allocator, error);
  *out = NULL;
  return s ? shape_done(s, fill_image(s, props, style, box, alpha, width, height, stride, clamped, error), out) : GLAY_ERR_OOM;
}

static GLAY_Result fill_bands(GLAY_ShapeContour * s, const double * reach, size_t count, bool right, GLAY_Error * error) {
  static const Curve line = {CURVE_LINE, {{0, 0}, {0, 0}, {0, 0}, {0, 0}}, 1, 0};
  const double edge = right ? s->w : 0;
  Pt start = {edge, 0}, at = start;
  bool drew = false;
  GLAY_Result r;
  for (size_t i = 0; i < 2 * count + 2; i++) {
    Pt to = start; /* down the far side, across at each band's end, and back along the edge */
    if (i < 2 * count) {
      const size_t band = i / 2;
      to.x = right ? s->w - reach[band] : reach[band];
      to.y = s->h * (double)(band + i % 2) / (double)count;
    }
    else if (i == 2 * count) {
      to.y = s->h;
    }
    if ((r = add_segment(s, &line, 0, at, 1, to, &drew, error)) != GLAY_OK) {
      return r;
    }
    at = to;
  }
  return finish(s, error);
}

GLAY_Result glay__shape_create_bands(const GLAY_Allocator * allocator, double width, double height, const double * reach, size_t count,
    bool right, GLAY_ShapeContour ** out, GLAY_Error * error) {
  GLAY_ShapeContour * s = shape_new(allocator, error);
  *out = NULL;
  if (!s) {
    return GLAY_ERR_OOM;
  }
  s->w = width;
  s->h = height;
  (void)glay_unit_from_px(width, &s->width, NULL);
  return shape_done(s, fill_bands(s, reach, count, right, error), out);
}

/* ---- the same area ---- */

static bool same_at(const At * a, const At * b) {
  return a->u == b->u && a->pt.x == b->pt.x && a->pt.y == b->pt.y && a->p == b->p && a->q == b->q;
}

static bool same_curve(const Curve * a, const Curve * b) {
  bool same = a->kind == b->kind && a->e == b->e && a->err == b->err;
  for (int i = 0; i < 4 && same; i++) {
    same = a->v[i].x == b->v[i].x && a->v[i].y == b->v[i].y;
  }
  return same;
}

bool glay__shape_equal(const GLAY_ShapeContour * a, const GLAY_ShapeContour * b) {
  if (a == b || !a || !b) {
    return a == b;
  }
  /* (What the tree holds follows from the pieces.) */
  if (a->w != b->w || a->h != b->h || a->margin != b->margin || a->sharp != b->sharp ||
      a->curves != b->curves || a->pieces != b->pieces || !glay__shape_rows_equal(a->rows, b->rows)) {
    return false;
  }
  for (size_t i = 0; i < a->curves; i++) {
    if (!same_curve(&a->curve[i], &b->curve[i])) {
      return false;
    }
  }
  for (size_t i = 0; i < a->pieces; i++) {
    const Piece * p = &a->piece[i], * q = &b->piece[i];
    if (!same_at(&p->a, &q->a) || !same_at(&p->b, &q->b) || p->curve != q->curve) {
      return false;
    }
  }
  return true;
}

GLAY_ShapeContour * glay__shape_ref(GLAY_ShapeContour * s) {
  if (s) {
    gcu_atomic_size_fetch_add(&s->refs, 1);
  }
  return s;
}

void glay__shape_unref(GLAY_ShapeContour * s) {
  if (s && gcu_atomic_size_fetch_sub(&s->refs, 1) == 1) {
    const GLAY_Allocator * a = s->a;
    a->free_fn(a->ctx, s->curve);
    a->free_fn(a->ctx, s->piece);
    a->free_fn(a->ctx, s->node);
    glay__shape_rows_free(s->rows);
    a->free_fn(a->ctx, s);
  }
}
