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

#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_math.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/decimal.h>
#include <ghoti.io/math/elementary.h>

#include "flow_internal.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

#define PI 3.14159265358979323846
/* The largest coordinate a path keeps, in px: 2^30, past which it is clamped (and the box's clamped flag set). */
#define COORD_MAX 1073741824.0
/* The deepest a curve is halved. A piece this deep spans 2^-48 of its curve's parameter. */
#define DEPTH_MAX 48

static double lesser(double a, double b) {
  return b < a ? b : a;
}

static double greater(double a, double b) {
  return b > a ? b : a;
}

/* `v` within ±COORD_MAX (NaN is 0), the flag set when it was not. */
static double bounded(double v, bool * clamped) {
  if (v >= -COORD_MAX && v <= COORD_MAX) {
    return v;
  }
  *clamped = true;
  return v > COORD_MAX ? COORD_MAX : v < -COORD_MAX ? -COORD_MAX : 0.0;
}

static double hyp(double x, double y) {
  return gmath_sqrt(x * x + y * y);
}

/* The sine and cosine of an angle in degrees, exact at every quarter turn (a box turned 90deg lies on whole units, as
   it would turned by a matrix written out). */
static void turn(double degrees, double * s, double * c) {
  double r = gmath_fmod(degrees, 360.0);
  if (r < 0) {
    r += 360.0;
  }
  if (r == 0 || r == 90 || r == 180 || r == 270) {
    *s = r == 90 ? 1.0 : r == 270 ? -1.0 : 0.0;
    *c = r == 0 ? 1.0 : r == 180 ? -1.0 : 0.0;
    return;
  }
  *s = gmath_sin(r * PI / 180.0);
  *c = gmath_cos(r * PI / 180.0);
}

/* A direction: a unit vector, the x axis for a zero one. */
typedef struct Dir {
  double x, y;
} Dir;

static Dir unit(double x, double y) {
  double l = hyp(x, y);
  Dir d = {1.0, 0.0};
  if (l > 0) {
    d.x = x / l;
    d.y = y / l;
  }
  return d;
}

static double px(GLAY_Unit u) {
  return (double)glay_unit_to_raw(u) / 64.0;
}

/* ---- values ---- */

static bool is_number(const GMARK_CSS_Value * v) {
  return v && (v->kind == GMARK_CSS_VAL_DIMENSION || v->kind == GMARK_CSS_VAL_PERCENTAGE || v->kind == GMARK_CSS_VAL_NUMBER ||
                  v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_ZERO ||
                  (v->kind == GMARK_CSS_VAL_FUNCTION && v->math));
}

/* A length or percentage of `basis` (px), in px; `zoom` multiplies a length (CSS Viewport 1). A percentage is resolved
   by markup against the basis as a double: a path's basis (its length, a reference box's diagonal) is no layout unit. */
static GLAY_Result length(const GMARK_CSS_Value * v, double basis, double zoom, double * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_Unit u;
  GLAY_LengthKind kind;
  GLAY_Result r;
  if (!is_number(v)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a motion path length that is not one", "offset-path");
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    if (!gmark_css_percentage_resolve(v, basis, out)) {
      return fail(error, GLAY_ERR_INTERNAL, "A motion path percentage did not resolve", "offset-path");
    }
    *out = bounded(*out, clamped);
    return GLAY_OK;
  }
  if (v->kind == GMARK_CSS_VAL_FUNCTION && (v->flags & GMARK_CSS_VFLAG_MATH_PERCENT) != 0) {
    GMARK_CSS_Math_Env env;
    GMARK_CSS_Status status;
    bool resolved = false;
    double value = 0;
    memset(&env, 0, sizeof env);
    env.has_percent_basis = true;
    env.percent_basis = basis / zoom;
    status = gmark_css_math_resolve(v->math, &env, NULL, &value, &resolved);
    if (status == GMARK_CSS_E_OOM) {
      return fail(error, GLAY_ERR_OOM, "Out of memory resolving a calculation", "offset-path");
    }
    if (status != GMARK_CSS_OK || !resolved) {
      return fail(error, GLAY_ERR_INTERNAL, "markup refused to resolve a computed motion path calculation", "offset-path");
    }
    *out = bounded(gmark_css_math_clamp(value, v->range_lo, v->range_hi) * zoom, clamped);
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, NULL, zoom, &u, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed motion path length is not a length", "offset-path");
  }
  *out = px(u);
  return GLAY_OK;
}

/* An angle, in degrees. */
static GLAY_Result degrees(const GMARK_CSS_Value * v, double * out, GLAY_Error * error) {
  if (v && v->kind == GMARK_CSS_VAL_DIMENSION && gmark_css_unit_to_canonical(v->unit, v->number, out)) {
    return GLAY_OK;
  }
  if (v && (v->kind == GMARK_CSS_VAL_ZERO || v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER)) {
    *out = v->number;
    return GLAY_OK;
  }
  if (v && v->kind == GMARK_CSS_VAL_FUNCTION && v->math) {
    bool resolved = false;
    if (gmark_css_math_resolve(v->math, NULL, NULL, out, &resolved) == GMARK_CSS_OK && resolved) {
      *out = gmark_css_math_clamp(*out, v->range_lo, v->range_hi);
      return GLAY_OK;
    }
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a motion path angle that is not one", "offset-path");
}

/* The leaves of a computed value, in order: the lists (and blocks) it is made of opened, the commas between list items
   skipped. A math function is a leaf. markup's computed forms nest a value's parts in lists as its grammar groups them;
   what the functions below read is the sequence of keywords and numbers, which the grammar fixes. */
typedef struct Frame {
  const GMARK_CSS_Value * v;
  size_t n, i;
} Frame;

typedef struct Atoms {
  Frame f[16];
  int depth;
} Atoms;

static void atoms_start(Atoms * a, const GMARK_CSS_Value * v, size_t n) {
  a->depth = 0;
  a->f[0].v = v;
  a->f[0].n = n;
  a->f[0].i = 0;
}

static const GMARK_CSS_Value * atoms_next(Atoms * a) {
  while (a->depth >= 0) {
    Frame * f = &a->f[a->depth];
    const GMARK_CSS_Value * v;
    if (f->i >= f->n) {
      a->depth--;
      continue;
    }
    v = &f->v[f->i++];
    if (v->kind == GMARK_CSS_VAL_LIST || v->kind == GMARK_CSS_VAL_BLOCK) {
      if (a->depth + 1 < (int)(sizeof a->f / sizeof a->f[0])) {
        a->depth++;
        a->f[a->depth].v = v->children;
        a->f[a->depth].n = v->child_count;
        a->f[a->depth].i = 0;
      }
      continue;
    }
    if (v->kind == GMARK_CSS_VAL_TOKEN && v->text.length == 1 && v->text.data[0] == ',') {
      continue;
    }
    return v;
  }
  return NULL;
}

static const GMARK_CSS_Value * atoms_peek(const Atoms * a) {
  Atoms c = *a;
  return atoms_next(&c);
}

static bool is_word(const GMARK_CSS_Value * v, const char * word) {
  return v && v->kind == GMARK_CSS_VAL_KEYWORD && glay__is_keyword(v, word);
}

static bool is_function(const GMARK_CSS_Value * v, const char * name) {
  size_t n = strlen(name);
  return v && v->kind == GMARK_CSS_VAL_FUNCTION && !v->math && v->text.length == n && memcmp(v->text.data, name, n) == 0;
}

static bool is_token(const GMARK_CSS_Value * v, char c) {
  return v && v->kind == GMARK_CSS_VAL_TOKEN && v->text.length == 1 && v->text.data[0] == c;
}

/* ---- paths ---- */

typedef enum SegKind { SEG_LINE, SEG_CUBIC, SEG_ARC } SegKind;

/* One segment, from (x0, y0) to (x1, y1). A cubic's control points are c[0..3]; an arc is the ellipse of centre (cx,
   cy), radii rx and ry, rotated by the angle whose cosine and sine are co and si, from parameter t0 through dt (radians,
   positive clockwise on the screen, as SVG's "positive-angle direction" is). `len` is its length as measure() found it. */
typedef struct Seg {
  SegKind kind;
  double x0, y0, x1, y1;
  double c[4];
  double cx, cy, rx, ry, co, si, t0, dt;
  double len;
} Seg;

typedef struct Path {
  const GLAY_Allocator * a;
  Seg * seg;
  size_t n, cap;
  double start_x, start_y; /* the first moveto: the point a path with no segment is at */
  bool started;
  bool closed;             /* its last command closes its subpath (Motion Path 1, 2.5) */
  double cur_x, cur_y, sub_x, sub_y;
  double ctl_x, ctl_y;     /* the previous segment's last control point, for a smooth curve */
  int ctl;                 /* which: 0 none, 1 a cubic's, 2 a quadratic's */
  bool * clamped;
} Path;

static void path_init(Path * p, const GLAY_Allocator * a, bool * clamped) {
  memset(p, 0, sizeof *p);
  p->a = a;
  p->clamped = clamped;
}

static void path_free(Path * p) {
  if (p->seg) {
    p->a->free_fn(p->a->ctx, p->seg);
  }
  p->seg = NULL;
  p->n = p->cap = 0;
}

static GLAY_Result push(Path * p, const Seg * s, GLAY_Error * error) {
  if (p->n == p->cap) {
    size_t cap = p->cap ? p->cap * 2 : 16;
    Seg * grown;
    if (cap > ((size_t)-1) / sizeof *grown) {
      return fail(error, GLAY_ERR_LIMIT, "A motion path has too many segments", "offset-path");
    }
    grown = (Seg *)p->a->realloc_fn(p->a->ctx, p->seg, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory building a motion path", "offset-path");
    }
    p->seg = grown;
    p->cap = cap;
  }
  p->seg[p->n++] = *s;
  return GLAY_OK;
}

static void path_move(Path * p, double x, double y) {
  x = bounded(x, p->clamped);
  y = bounded(y, p->clamped);
  if (!p->started) {
    p->start_x = x;
    p->start_y = y;
    p->started = true;
  }
  p->cur_x = p->sub_x = x;
  p->cur_y = p->sub_y = y;
  p->ctl = 0;
  p->closed = false;
}

static GLAY_Result path_line(Path * p, double x, double y, GLAY_Error * error) {
  Seg s;
  memset(&s, 0, sizeof s);
  s.kind = SEG_LINE;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.x1 = bounded(x, p->clamped);
  s.y1 = bounded(y, p->clamped);
  p->cur_x = s.x1;
  p->cur_y = s.y1;
  p->ctl = 0;
  p->closed = false;
  return push(p, &s, error);
}

static GLAY_Result path_cubic(Path * p, double x1, double y1, double x2, double y2, double x, double y, GLAY_Error * error) {
  Seg s;
  memset(&s, 0, sizeof s);
  s.kind = SEG_CUBIC;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.c[0] = bounded(x1, p->clamped);
  s.c[1] = bounded(y1, p->clamped);
  s.c[2] = bounded(x2, p->clamped);
  s.c[3] = bounded(y2, p->clamped);
  s.x1 = bounded(x, p->clamped);
  s.y1 = bounded(y, p->clamped);
  p->cur_x = s.x1;
  p->cur_y = s.y1;
  p->ctl_x = s.c[2];
  p->ctl_y = s.c[3];
  p->ctl = 1;
  p->closed = false;
  return push(p, &s, error);
}

/* A quadratic Bézier, raised to the cubic that is the same curve: its control points two thirds of the way from each
   end to the quadratic's. */
static GLAY_Result path_quad(Path * p, double qx, double qy, double x, double y, GLAY_Error * error) {
  GLAY_Result r;
  double x0 = p->cur_x, y0 = p->cur_y;
  qx = bounded(qx, p->clamped);
  qy = bounded(qy, p->clamped);
  x = bounded(x, p->clamped);
  y = bounded(y, p->clamped);
  r = path_cubic(p, x0 + 2.0 / 3.0 * (qx - x0), y0 + 2.0 / 3.0 * (qy - y0), x + 2.0 / 3.0 * (qx - x), y + 2.0 / 3.0 * (qy - y), x, y,
      error);
  p->ctl_x = qx;
  p->ctl_y = qy;
  p->ctl = 2;
  return r;
}

static void arc_point(const Seg * s, double t, double * x, double * y) {
  double ct = gmath_cos(t), st = gmath_sin(t);
  *x = s->cx + s->rx * ct * s->co - s->ry * st * s->si;
  *y = s->cy + s->rx * ct * s->si + s->ry * st * s->co;
}

/* An arc in centre form from the current point to (x1, y1), which are its ends exactly. */
static GLAY_Result path_arc(Path * p, double cx, double cy, double rx, double ry, double co, double si, double t0, double dt,
    double x1, double y1, GLAY_Error * error) {
  Seg s;
  memset(&s, 0, sizeof s);
  s.kind = SEG_ARC;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.x1 = bounded(x1, p->clamped);
  s.y1 = bounded(y1, p->clamped);
  s.cx = cx;
  s.cy = cy;
  s.rx = rx;
  s.ry = ry;
  s.co = co;
  s.si = si;
  s.t0 = t0;
  s.dt = dt;
  p->cur_x = s.x1;
  p->cur_y = s.y1;
  p->ctl = 0;
  p->closed = false;
  return push(p, &s, error);
}

/* The signed angle from (ux, uy) to (vx, vy). */
static double angle_between(double ux, double uy, double vx, double vy) {
  return gmath_atan2(ux * vy - uy * vx, ux * vx + uy * vy);
}

/* SVG 2's elliptical arc from the current point to (x, y), with its out-of-range parameters corrected (SVG 2, "Out-of-range
   elliptical arc parameters") and converted to centre form (SVG 2, implementation notes, "Conversion from endpoint to
   center parameterization"). */
static GLAY_Result path_svg_arc(Path * p, double rx, double ry, double rotation, bool large, bool sweep, double x, double y,
    GLAY_Error * error) {
  double x0 = p->cur_x, y0 = p->cur_y, co, si;
  double hx, hy, xp, yp, lambda, rx2, ry2, num, den, coef, cxp, cyp, cx, cy, t0, dt;
  turn(rotation, &si, &co);
  x = bounded(x, p->clamped);
  y = bounded(y, p->clamped);
  if (x == x0 && y == y0) {
    /* "equivalent to omitting the elliptical arc segment entirely" */
    return GLAY_OK;
  }
  rx = bounded(gmath_fabs(rx), p->clamped);
  ry = bounded(gmath_fabs(ry), p->clamped);
  if (rx == 0 || ry == 0) {
    return path_line(p, x, y, error);
  }
  hx = (x0 - x) / 2.0;
  hy = (y0 - y) / 2.0;
  xp = co * hx + si * hy;
  yp = -si * hx + co * hy;
  lambda = (xp * xp) / (rx * rx) + (yp * yp) / (ry * ry);
  if (lambda > 1) {
    double k = gmath_sqrt(lambda);
    rx *= k;
    ry *= k;
  }
  rx2 = rx * rx;
  ry2 = ry * ry;
  num = rx2 * ry2 - rx2 * yp * yp - ry2 * xp * xp;
  den = rx2 * yp * yp + ry2 * xp * xp;
  coef = num > 0 && den > 0 ? gmath_sqrt(num / den) : 0.0;
  if (large == sweep) {
    coef = -coef;
  }
  cxp = coef * rx * yp / ry;
  cyp = -coef * ry * xp / rx;
  cx = co * cxp - si * cyp + (x0 + x) / 2.0;
  cy = si * cxp + co * cyp + (y0 + y) / 2.0;
  t0 = angle_between(1, 0, (xp - cxp) / rx, (yp - cyp) / ry);
  dt = angle_between((xp - cxp) / rx, (yp - cyp) / ry, (-xp - cxp) / rx, (-yp - cyp) / ry);
  if (!sweep && dt > 0) {
    dt -= 2 * PI;
  }
  else if (sweep && dt < 0) {
    dt += 2 * PI;
  }
  return path_arc(p, cx, cy, rx, ry, co, si, t0, dt, x, y, error);
}

/* A closepath: a line back to the subpath's start (zero long if the pen is there), the pen moved there. */
static GLAY_Result path_close(Path * p, GLAY_Error * error) {
  GLAY_Result r = path_line(p, p->sub_x, p->sub_y, error);
  p->closed = true;
  return r;
}

/* ---- path data (SVG 2, "The grammar for path data") ---- */

typedef struct Lex {
  const char * s;
  size_t n, i;
} Lex;

static bool is_wsp(char c) {
  return c == 0x9 || c == 0x20 || c == 0xA || c == 0xC || c == 0xD;
}

static void skip_wsp(Lex * x) {
  while (x->i < x->n && is_wsp(x->s[x->i])) {
    x->i++;
  }
}

/* comma_wsp? */
static void comma_wsp(Lex * x) {
  skip_wsp(x);
  if (x->i < x->n && x->s[x->i] == ',') {
    x->i++;
    skip_wsp(x);
  }
}

static bool number_starts(const Lex * x) {
  char c;
  if (x->i >= x->n) {
    return false;
  }
  c = x->s[x->i];
  return (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-';
}

/* The longest number at the cursor ("M 0.6.5" is 0.6 then .5, "M 100-200" is 100 then -200). */
static bool number(Lex * x, double * out) {
  size_t used = 0;
  unsigned flags = 0;
  if (x->i >= x->n || gmath_decimal_parse(x->s + x->i, x->n - x->i, out, &used, &flags) != GMATH_OK) {
    return false;
  }
  x->i += used;
  return true;
}

static bool flag(Lex * x, bool * out) {
  if (x->i < x->n && (x->s[x->i] == '0' || x->s[x->i] == '1')) {
    *out = x->s[x->i] == '1';
    x->i++;
    return true;
  }
  return false;
}

/* Up to `count` numbers of one command's argument group, comma_wsp? between. */
static bool numbers(Lex * x, double * out, int count) {
  for (int k = 0; k < count; k++) {
    if (k > 0) {
      comma_wsp(x);
    }
    if (!number(x, &out[k])) {
      return false;
    }
  }
  return true;
}

/* A path data string, its numbers in px multiplied by `zoom` (CSS Viewport 1: zoom applies to "values inside of path()
   strings"), its coordinates in the reference box whose top-left corner is (ox, oy). Markup refuses a path() whose data
   is not in SVG's grammar (Shapes 1: such a string "causes the entire path() to be invalid"), so the data here is in
   it: a moveto first, whole argument groups, and numbers that may run together. Were it not, the reading would stop
   where it failed, with what came before kept. */
static GLAY_Result path_data(Path * p, const char * s, size_t n, double ox, double oy, double zoom, GLAY_Error * error) {
  Lex x = {s, n, 0};
  GLAY_Result r = GLAY_OK;
  skip_wsp(&x);
  while (x.i < x.n && r == GLAY_OK) {
    char c = x.s[x.i];
    char lc = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    bool rel = c >= 'a' && c <= 'z';
    if (lc == 0 || !strchr("mzlhvcsqta", lc)) {
      break;
    }
    x.i++;
    if (lc == 'z') {
      r = path_close(p, error);
      skip_wsp(&x);
      continue;
    }
    skip_wsp(&x);
    for (bool again = true; again && r == GLAY_OK;) {
      double v[7];
      double bx = rel ? p->cur_x : ox, by = rel ? p->cur_y : oy;
      bool ok = true;
      switch (lc) {
      case 'm':
        if ((ok = numbers(&x, v, 2))) {
          path_move(p, bx + v[0] * zoom, by + v[1] * zoom);
          lc = 'l'; /* "subsequent pairs are treated as implicit lineto commands" */
        }
        break;
      case 'l':
        if ((ok = numbers(&x, v, 2))) {
          r = path_line(p, bx + v[0] * zoom, by + v[1] * zoom, error);
        }
        break;
      case 'h':
        if ((ok = numbers(&x, v, 1))) {
          r = path_line(p, bx + v[0] * zoom, p->cur_y, error);
        }
        break;
      case 'v':
        if ((ok = numbers(&x, v, 1))) {
          r = path_line(p, p->cur_x, by + v[0] * zoom, error);
        }
        break;
      case 'c':
        if ((ok = numbers(&x, v, 6))) {
          r = path_cubic(p, bx + v[0] * zoom, by + v[1] * zoom, bx + v[2] * zoom, by + v[3] * zoom, bx + v[4] * zoom,
              by + v[5] * zoom, error);
        }
        break;
      case 's':
        if ((ok = numbers(&x, v, 4))) {
          /* The first control point is the reflection of the previous cubic's second, or the current point. */
          double x1 = p->ctl == 1 ? 2 * p->cur_x - p->ctl_x : p->cur_x, y1 = p->ctl == 1 ? 2 * p->cur_y - p->ctl_y : p->cur_y;
          r = path_cubic(p, x1, y1, bx + v[0] * zoom, by + v[1] * zoom, bx + v[2] * zoom, by + v[3] * zoom, error);
        }
        break;
      case 'q':
        if ((ok = numbers(&x, v, 4))) {
          r = path_quad(p, bx + v[0] * zoom, by + v[1] * zoom, bx + v[2] * zoom, by + v[3] * zoom, error);
        }
        break;
      case 't':
        if ((ok = numbers(&x, v, 2))) {
          double qx = p->ctl == 2 ? 2 * p->cur_x - p->ctl_x : p->cur_x, qy = p->ctl == 2 ? 2 * p->cur_y - p->ctl_y : p->cur_y;
          r = path_quad(p, qx, qy, bx + v[0] * zoom, by + v[1] * zoom, error);
        }
        break;
      default: { /* 'a' */
        bool large = false, sweep = false;
        /* the flags are one digit each and need no separator after them ("a 50 50 0 1150 0") */
        ok = numbers(&x, v, 3);
        if (ok) {
          comma_wsp(&x);
          ok = flag(&x, &large);
        }
        if (ok) {
          comma_wsp(&x);
          ok = flag(&x, &sweep);
        }
        if (ok) {
          comma_wsp(&x);
          ok = numbers(&x, v + 3, 2);
        }
        if (ok) {
          r = path_svg_arc(p, v[0] * zoom, v[1] * zoom, v[2], large, sweep, bx + v[3] * zoom, by + v[4] * zoom, error);
        }
        break;
      }
      }
      if (!ok) {
        return r;
      }
      comma_wsp(&x);
      again = number_starts(&x); /* another argument group of the same command */
    }
  }
  return r;
}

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
  double lo = hyp(q[6] - q[0], q[7] - q[1]);
  double hi = hyp(q[2] - q[0], q[3] - q[1]) + hyp(q[4] - q[2], q[5] - q[3]) + hyp(q[6] - q[4], q[7] - q[5]);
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
static double arc_upper(const Seg * s, double ta, double tb) {
  double m = (ta + tb) / 2, h = (tb - ta) / 2, ch = gmath_cos(h);
  double lx = s->rx * gmath_cos(m) / ch, ly = s->ry * gmath_sin(m) / ch;
  double tx = s->cx + lx * s->co - ly * s->si, ty = s->cy + lx * s->si + ly * s->co;
  double ax, ay, bx, by;
  arc_point(s, ta, &ax, &ay);
  arc_point(s, tb, &bx, &by);
  return hyp(tx - ax, ty - ay) + hyp(bx - tx, by - ty);
}

static bool walk_arc(Walk * w, const Seg * s, double ta, double tb, double budget, int depth) {
  double ax, ay, bx, by, lo, hi, tm = (ta + tb) / 2;
  arc_point(s, ta, &ax, &ay);
  arc_point(s, tb, &bx, &by);
  lo = hyp(bx - ax, by - ay);
  hi = arc_upper(s, ta, tb);
  if (accept(w->t, lo, hi, budget, depth)) {
    return leaf(w, lo, hi, ta, tb);
  }
  return walk_arc(w, s, ta, tm, budget / 2, depth + 1) || walk_arc(w, s, tm, tb, budget / 2, depth + 1);
}

static bool circular(const Seg * s) {
  return s->kind == SEG_ARC && s->rx == s->ry;
}

/* An elliptical arc in at most quarter turns of its parameter. */
static int arc_pieces(const Seg * s) {
  int k = 1;
  while (k < 8 && (double)k * (PI / 2) < gmath_fabs(s->dt)) {
    k++;
  }
  return k;
}

static void cubic_points(const Seg * s, double q[8]) {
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
static double seg_upper(const Seg * s, int * roots) {
  switch (s->kind) {
  case SEG_LINE:
    return hyp(s->x1 - s->x0, s->y1 - s->y0);
  case SEG_CUBIC:
    *roots += 1;
    return hyp(s->c[0] - s->x0, s->c[1] - s->y0) + hyp(s->c[2] - s->c[0], s->c[3] - s->c[1]) + hyp(s->x1 - s->c[2], s->y1 - s->c[3]);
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
static void walk_seg(Walk * w, const Seg * s) {
  if (s->kind == SEG_CUBIC) {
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
static double measure(Path * p, Tol * t) {
  int roots = 0;
  double total = 0;
  t->upper = 0;
  for (size_t i = 0; i < p->n; i++) {
    t->upper += seg_upper(&p->seg[i], &roots);
  }
  t->eps = greater(1.0 / 16384.0, t->upper / 1073741824.0);
  t->budget = t->eps / (roots > 0 ? roots : 1);
  for (size_t i = 0; i < p->n; i++) {
    Seg * s = &p->seg[i];
    if (s->kind == SEG_LINE) {
      s->len = hyp(s->x1 - s->x0, s->y1 - s->y0);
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
static void seg_point(const Seg * s, double u, double * x, double * y) {
  if (s->kind == SEG_CUBIC) {
    double v = 1 - u, b0 = v * v * v, b1 = 3 * v * v * u, b2 = 3 * v * u * u, b3 = u * u * u;
    *x = b0 * s->x0 + b1 * s->c[0] + b2 * s->c[2] + b3 * s->x1;
    *y = b0 * s->y0 + b1 * s->c[1] + b2 * s->c[3] + b3 * s->y1;
  }
  else {
    arc_point(s, u, x, y);
  }
}

/* The direction a cubic moves in at u: its first derivative that is not zero, with the sign the side it is taken from
   gives it (`side`: -1 coming in to u, 1 going out, 0 through it). Through a cusp (the first derivative zero, the second
   not: the curve comes in along -B'' and goes out along B'') the direction is "between the incoming and outgoing", and
   both of those are opposite: it is taken a quarter turn counter-clockwise on the screen from the outgoing one. */
static Dir cubic_direction(const Seg * s, double u, int side) {
  double p0x = s->x0, p0y = s->y0, p1x = s->c[0], p1y = s->c[1], p2x = s->c[2], p2y = s->c[3], p3x = s->x1, p3y = s->y1;
  double v = 1 - u;
  double d1x = 3 * (v * v * (p1x - p0x) + 2 * v * u * (p2x - p1x) + u * u * (p3x - p2x));
  double d1y = 3 * (v * v * (p1y - p0y) + 2 * v * u * (p2y - p1y) + u * u * (p3y - p2y));
  double d2x = 6 * (v * (p2x - 2 * p1x + p0x) + u * (p3x - 2 * p2x + p1x));
  double d2y = 6 * (v * (p2y - 2 * p1y + p0y) + u * (p3y - 2 * p2y + p1y));
  double d3x = 6 * (p3x - 3 * p2x + 3 * p1x - p0x), d3y = 6 * (p3y - 3 * p2y + 3 * p1y - p0y);
  if (d1x != 0 || d1y != 0) {
    return unit(d1x, d1y);
  }
  if (d2x != 0 || d2y != 0) {
    if (side < 0) {
      return unit(-d2x, -d2y);
    }
    if (side > 0) {
      return unit(d2x, d2y);
    }
    return unit(d2y, -d2x);
  }
  return unit(d3x, d3y);
}

static Dir arc_direction(const Seg * s, double t) {
  double ct = gmath_cos(t), st = gmath_sin(t), g = s->dt < 0 ? -1.0 : 1.0;
  double dx = (-s->rx * st * s->co - s->ry * ct * s->si) * g, dy = (-s->rx * st * s->si + s->ry * ct * s->co) * g;
  return unit(dx, dy);
}

/* The direction at the start (`end` false) or the end of a segment of nonzero length (SVG 2, "Path directionality"). */
static Dir seg_direction(const Seg * s, bool end) {
  switch (s->kind) {
  case SEG_LINE:
    return unit(s->x1 - s->x0, s->y1 - s->y0);
  case SEG_CUBIC:
    return cubic_direction(s, end ? 1.0 : 0.0, end ? -1 : 1);
  default:
    return arc_direction(s, end ? s->t0 + s->dt : s->t0);
  }
}

/* The point `tau` along segment `s` (0 < tau < s->len), and the direction there. In the piece measure() counted it in
   (spanning ua..ub, bracket [lo, hi]), the length from the piece's start to u is at least the chord to u and at most hi
   less the chord from u to the piece's end; the middle of those is within (hi - lo) / 2 of it, and bisection finds the u
   where that middle is `tau` less what came before the piece. */
static void seg_at(const Tol * t, const Seg * s, double tau, double * x, double * y, Dir * dir) {
  if (s->kind == SEG_LINE) {
    double f = tau / s->len;
    *x = s->x0 + (s->x1 - s->x0) * f;
    *y = s->y0 + (s->y1 - s->y0) * f;
    *dir = seg_direction(s, false);
    return;
  }
  if (circular(s)) {
    double u = s->t0 + (s->dt < 0 ? -tau : tau) / s->rx;
    arc_point(s, u, x, y);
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
      f = (hyp(mx - ax, my - ay) + w.hi - hyp(bx - mx, by - my)) / 2;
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
      *dir = s->kind == SEG_CUBIC ? cubic_direction(s, u, u == 0 ? 1 : 0) : arc_direction(s, u);
    }
  }
}

/* The point at the used distance `d` (0 <= d <= total) along the path and the path's direction there (SVG 2, "Path directionality"): a distance at a boundary between segments is in the later one, each segment taken
   endpoint-exclusive, so zero-length segments are passed over; at the total length it is the end of the last segment of
   nonzero length; a path of length zero points along the x axis. */
static void path_at(const Path * p, const Tol * t, double total, double d, double * x, double * y, Dir * dir) {
  double cum = 0;
  if (p->n == 0 || !(total > 0)) {
    *x = p->n ? p->seg[0].x0 : p->start_x;
    *y = p->n ? p->seg[0].y0 : p->start_y;
    *dir = unit(1.0, 0.0);
    return;
  }
  if (d < total) {
    for (size_t i = 0; i < p->n; i++) {
      const Seg * s = &p->seg[i];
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

/* ---- the reference box and the starting position ---- */

typedef struct Rect {
  double x, y, w, h;
} Rect;

/* What a path is built in: the reference box, the box's offset starting position (Motion Path 1, 2.6) when it has one,
   the box's zoom, and its border box. */
typedef struct Where {
  Rect rb;
  bool has_start;
  double sx, sy;
  double zoom;
  double box_w, box_h;
  bool * clamped;
} Where;

/* A position's two values in the reference box (percentages of its width and height). */
static GLAY_Result position(const Where * at, const GMARK_CSS_Value * vx, const GMARK_CSS_Value * vy, double * x, double * y,
    GLAY_Error * error) {
  GLAY_Result r;
  if ((r = length(vx, at->rb.w, at->zoom, x, at->clamped, error)) != GLAY_OK ||
      (r = length(vy, at->rb.h, at->zoom, y, at->clamped, error)) != GLAY_OK) {
    return r;
  }
  *x = bounded(at->rb.x + *x, at->clamped);
  *y = bounded(at->rb.y + *y, at->clamped);
  return GLAY_OK;
}

/* A position from the atoms: two numbers. */
static GLAY_Result atoms_position(const Where * at, Atoms * a, double * x, double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * vx = atoms_next(a);
  const GMARK_CSS_Value * vy = atoms_next(a);
  if (!is_number(vx) || !is_number(vy)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a motion path position that is not two lengths", "offset-path");
  }
  return position(at, vx, vy, x, y, error);
}

/* The centre a shape or a ray takes when it has no `at`: the offset starting position, or the reference box's centre. */
static void default_centre(const Where * at, double * x, double * y) {
  if (at->has_start) {
    *x = at->sx;
    *y = at->sy;
  }
  else {
    *x = at->rb.x + at->rb.w / 2;
    *y = at->rb.y + at->rb.h / 2;
  }
}

/* ---- basic shapes (Motion Path 1, 3, "Equivalent Paths") ---- */

/* An ellipse's outline from its rightmost point, four quarter arcs clockwise, then a segment-completing close. */
static GLAY_Result ellipse_path(Path * p, double cx, double cy, double rx, double ry, GLAY_Error * error) {
  static const double ends[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
  GLAY_Result r = GLAY_OK;
  cx = bounded(cx, p->clamped);
  cy = bounded(cy, p->clamped);
  path_move(p, cx + rx, cy);
  for (int q = 0; q < 4 && r == GLAY_OK; q++) {
    r = path_arc(p, cx, cy, rx, ry, 1, 0, q * (PI / 2), PI / 2, cx + ends[q][0] * rx, cy + ends[q][1] * ry, error);
  }
  return r == GLAY_OK ? path_close(p, error) : r;
}

/* The four distances from (x, y) to the reference box's sides, and to its corners. */
static void side_distances(const Rect * rb, double x, double y, double side[4], double corner[4]) {
  double l = gmath_fabs(x - rb->x), rgt = gmath_fabs(rb->x + rb->w - x), t = gmath_fabs(y - rb->y), b = gmath_fabs(rb->y + rb->h - y);
  side[0] = l;
  side[1] = rgt;
  side[2] = t;
  side[3] = b;
  corner[0] = hyp(l, t);
  corner[1] = hyp(rgt, t);
  corner[2] = hyp(rgt, b);
  corner[3] = hyp(l, b);
}

static double least(const double v[4]) {
  return lesser(lesser(v[0], v[1]), lesser(v[2], v[3]));
}

static double most(const double v[4]) {
  return greater(greater(v[0], v[1]), greater(v[2], v[3]));
}

/* circle() and ellipse(): `<radial-size>`, sized against the reference box as CSS Images sizes a gradient's ending shape
   against its gradient box (CSS Shapes 1, 3.1). */
static GLAY_Result radial_shape(Path * p, const Where * at, const GMARK_CSS_Value * fn, bool circle, GLAY_Error * error) {
  const GMARK_CSS_Value * size[2] = {NULL, NULL};
  const GMARK_CSS_Value * v;
  int count = 0;
  double cx, cy, rx = 0, ry = 0, side[4], corner[4];
  bool has_at = false;
  Atoms a;
  GLAY_Result r;
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a))) {
    if (is_word(v, "at")) {
      if ((r = atoms_position(at, &a, &cx, &cy, error)) != GLAY_OK) {
        return r;
      }
      has_at = true;
    }
    else if (count < 2) {
      size[count++] = v;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a circle() or ellipse() layout does not know", "offset-path");
    }
  }
  if (!has_at) {
    default_centre(at, &cx, &cy);
  }
  side_distances(&at->rb, cx, cy, side, corner);
  if (circle) {
    const GMARK_CSS_Value * s = size[0];
    if (count > 1) {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a circle() with two radii", "offset-path");
    }
    if (!s || is_word(s, "closest-side")) {
      rx = least(side);
    }
    else if (is_word(s, "farthest-side")) {
      rx = most(side);
    }
    else if (is_word(s, "closest-corner")) {
      rx = least(corner);
    }
    else if (is_word(s, "farthest-corner")) {
      rx = most(corner);
    }
    else if ((r = length(s, hyp(at->rb.w, at->rb.h) / gmath_sqrt(2.0), at->zoom, &rx, at->clamped, error)) != GLAY_OK) {
      return r;
    }
    ry = rx;
  }
  else if (count == 1 && (is_word(size[0], "closest-corner") || is_word(size[0], "farthest-corner"))) {
    /* CSS Images 3, 3.2.1: the ellipse through that corner with the aspect ratio closest-side (farthest-side) gives it. */
    bool far = is_word(size[0], "farthest-corner");
    double ax = far ? greater(side[0], side[1]) : lesser(side[0], side[1]);
    double ay = far ? greater(side[2], side[3]) : lesser(side[2], side[3]);
    double best = far ? most(corner) : least(corner), dx = 0, dy = 0;
    for (int k = 0; k < 4; k++) {
      if (corner[k] == best) {
        dx = side[k == 0 || k == 3 ? 0 : 1];
        dy = side[k < 2 ? 2 : 3];
        break;
      }
    }
    if (ax > 0 && ay > 0) {
      double kf = hyp(dx / ax, dy / ay);
      rx = ax * kf;
      ry = ay * kf;
    }
  }
  else {
    for (int axis = 0; axis < 2; axis++) {
      const GMARK_CSS_Value * s = count == 0 ? NULL : count == 1 ? size[0] : size[axis];
      const double * d = axis == 0 ? side : side + 2;
      double * out = axis == 0 ? &rx : &ry;
      if (!s || is_word(s, "closest-side")) {
        *out = lesser(d[0], d[1]);
      }
      else if (is_word(s, "farthest-side")) {
        *out = greater(d[0], d[1]);
      }
      else if (count == 1) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed an ellipse() with one length radius", "offset-path");
      }
      else if ((r = length(s, axis == 0 ? at->rb.w : at->rb.h, at->zoom, out, at->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return ellipse_path(p, cx, cy, bounded(gmath_fabs(rx), at->clamped), bounded(gmath_fabs(ry), at->clamped), error);
}

/* A rectangle's outline, its corners rounded by radii[corner][axis] (top-left, top-right, bottom-right, bottom-left;
   horizontal, vertical) reduced as CSS Backgrounds 3, 5.5 "Overlapping Curves" reduces a border's: from the left end
   of the top straight edge, right of its rounded corner, clockwise, then a segment-completing close. A corner with
   either radius zero is square. */
static GLAY_Result rounded_rect(Path * p, double left, double top, double right, double bottom, double radii[4][2],
    GLAY_Error * error) {
  double w = right - left, h = bottom - top, f = 1;
  double sums[4] = {radii[0][0] + radii[1][0], radii[1][1] + radii[2][1], radii[2][0] + radii[3][0], radii[3][1] + radii[0][1]};
  double lens[4] = {w, h, w, h};
  GLAY_Result r;
  for (int k = 0; k < 4; k++) {
    if (sums[k] > 0 && lens[k] / sums[k] < f) {
      f = lens[k] / sums[k];
    }
  }
  for (int k = 0; k < 4; k++) {
    if (!(radii[k][0] > 0) || !(radii[k][1] > 0)) {
      radii[k][0] = radii[k][1] = 0;
    }
    else if (f < 1) {
      radii[k][0] *= f;
      radii[k][1] *= f;
    }
  }
  path_move(p, left + radii[0][0], top);
  if ((r = path_line(p, right - radii[1][0], top, error)) != GLAY_OK ||
      (radii[1][0] > 0 &&
          (r = path_arc(p, right - radii[1][0], top + radii[1][1], radii[1][0], radii[1][1], 1, 0, -PI / 2, PI / 2, right,
               top + radii[1][1], error)) != GLAY_OK) ||
      (r = path_line(p, right, bottom - radii[2][1], error)) != GLAY_OK ||
      (radii[2][0] > 0 &&
          (r = path_arc(p, right - radii[2][0], bottom - radii[2][1], radii[2][0], radii[2][1], 1, 0, 0, PI / 2,
               right - radii[2][0], bottom, error)) != GLAY_OK) ||
      (r = path_line(p, left + radii[3][0], bottom, error)) != GLAY_OK ||
      (radii[3][0] > 0 &&
          (r = path_arc(p, left + radii[3][0], bottom - radii[3][1], radii[3][0], radii[3][1], 1, 0, PI / 2, PI / 2, left,
               bottom - radii[3][1], error)) != GLAY_OK) ||
      (r = path_line(p, left, top + radii[0][1], error)) != GLAY_OK ||
      (radii[0][0] > 0 &&
          (r = path_arc(p, left + radii[0][0], top + radii[0][1], radii[0][0], radii[0][1], 1, 0, PI, PI / 2, left + radii[0][0],
               top, error)) != GLAY_OK)) {
    return r;
  }
  return path_close(p, error);
}

/* `border-radius` syntax's values (1 to 4 per axis, as `margin` repeats them) into radii[corner][axis], percentages of
   `w` horizontally and `h` vertically. `n[axis]` values in `v[axis]`; no vertical values copy the horizontal ones. */
static GLAY_Result corner_radii(const Where * at, const GMARK_CSS_Value * const v[2][4], const int n[2], double w, double h,
    double radii[4][2], GLAY_Error * error) {
  /* top-left, top-right, bottom-right, bottom-left from 1, 2, 3 or 4 values */
  static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  GLAY_Result r;
  for (int axis = 0; axis < 2; axis++) {
    int src = n[1] > 0 ? axis : 0;
    for (int k = 0; k < 4; k++) {
      if (n[src] == 0) {
        radii[k][axis] = 0;
      }
      else if ((r = length(v[src][pick[n[src]][k]], axis == 0 ? w : h, at->zoom, &radii[k][axis], at->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

/* inset() (and xywh() and rect(), which markup computes to it). */
static GLAY_Result inset_shape(Path * p, const Where * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * ins[4] = {NULL, NULL, NULL, NULL};
  const GMARK_CSS_Value * rad[2][4];
  int ni = 0, nr[2] = {0, 0}, axis = -1;
  double d[4], radii[4][2], top, right, bottom, left;
  static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  const GMARK_CSS_Value * v;
  Atoms a;
  GLAY_Result r;
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a))) {
    if (is_word(v, "round")) {
      axis = 0;
    }
    else if (is_token(v, '/') && axis == 0) {
      axis = 1;
    }
    else if (axis < 0 && ni < 4 && is_number(v)) {
      ins[ni++] = v;
    }
    else if (axis >= 0 && nr[axis] < 4 && is_number(v)) {
      rad[axis][nr[axis]++] = v;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed an inset() layout does not know", "offset-path");
    }
  }
  if (ni == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an inset() with no insets", "offset-path");
  }
  for (int k = 0; k < 4; k++) {
    if ((r = length(ins[pick[ni][k]], k % 2 == 0 ? at->rb.h : at->rb.w, at->zoom, &d[k], at->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  /* "A pair of insets in either dimension that add up to more than the used dimension ... use the corner-overlap rules
     to proportionally reduce the inset effect to 100%." */
  if (d[0] + d[2] > at->rb.h && d[0] + d[2] > 0) {
    double f = at->rb.h / (d[0] + d[2]);
    d[0] *= f;
    d[2] *= f;
  }
  if (d[1] + d[3] > at->rb.w && d[1] + d[3] > 0) {
    double f = at->rb.w / (d[1] + d[3]);
    d[1] *= f;
    d[3] *= f;
  }
  top = at->rb.y + d[0];
  right = at->rb.x + at->rb.w - d[1];
  bottom = at->rb.y + at->rb.h - d[2];
  left = at->rb.x + d[3];
  if ((r = corner_radii(at, (const GMARK_CSS_Value * const(*)[4])rad, nr, right - left, bottom - top, radii, error)) != GLAY_OK) {
    return r;
  }
  return rounded_rect(p, left, top, right, bottom, radii, error);
}

/* polygon(): its vertices in order and back to the first. With `round <length>` each vertex is rounded by an arc of that
   radius tangent to both its sides, the radius clamped at each vertex to "the smaller of tan(angle/2) segment / 2
   evaluated against both vertex line segments" (CSS Shapes 1, 3.1); the path then starts where the first vertex's
   rounding ends, as an inset() starts right of its corner, and ends with that rounding. */
static GLAY_Result polygon_shape(Path * p, const Where * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  double round = 0, *pts = NULL;
  size_t n = 0, cap = 0;
  Atoms a;
  GLAY_Result r = GLAY_OK;
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a)) && r == GLAY_OK) {
    if (is_word(v, "nonzero") || is_word(v, "evenodd")) {
      continue;
    }
    if (is_word(v, "round")) {
      if ((r = length(atoms_next(&a), 0, at->zoom, &round, at->clamped, error)) != GLAY_OK) {
        break;
      }
      continue;
    }
    if (!is_number(v)) {
      r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() layout does not know", "offset-path");
      break;
    }
    if (n == cap) {
      size_t grown_cap = cap ? cap * 2 : 16;
      double * grown;
      if (grown_cap > ((size_t)-1) / (2 * sizeof *grown)) {
        r = fail(error, GLAY_ERR_LIMIT, "A polygon() has too many vertices", "offset-path");
        break;
      }
      grown = (double *)p->a->realloc_fn(p->a->ctx, pts, grown_cap * 2 * sizeof *grown);
      if (!grown) {
        r = fail(error, GLAY_ERR_OOM, "Out of memory reading a polygon()", "offset-path");
        break;
      }
      pts = grown;
      cap = grown_cap;
    }
    {
      const GMARK_CSS_Value * vy = atoms_next(&a);
      if (!is_number(vy)) {
        r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() vertex that is not two lengths", "offset-path");
        break;
      }
      r = position(at, v, vy, &pts[2 * n], &pts[2 * n + 1], error);
      n++;
    }
  }
  if (r == GLAY_OK && n == 0) {
    r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() with no vertex", "offset-path");
  }
  if (r == GLAY_OK && !(round > 0)) {
    path_move(p, pts[0], pts[1]);
    for (size_t i = 1; i < n && r == GLAY_OK; i++) {
      r = path_line(p, pts[2 * i], pts[2 * i + 1], error);
    }
    if (r == GLAY_OK) {
      r = path_close(p, error);
    }
  }
  else if (r == GLAY_OK) {
    /* Each vertex's rounding: where it starts (in) and ends (out), its centre, radius and sweep; none for a vertex
       whose sides are zero long, or that turns not at all or all the way back. */
    for (size_t step = 0; step <= n && r == GLAY_OK; step++) {
      size_t i = step % n;
      double vx = pts[2 * i], vy = pts[2 * i + 1];
      double ax = pts[2 * ((i + n - 1) % n)] - vx, ay = pts[2 * ((i + n - 1) % n) + 1] - vy;
      double bx = pts[2 * ((i + 1) % n)] - vx, by = pts[2 * ((i + 1) % n) + 1] - vy;
      double la = hyp(ax, ay), lb = hyp(bx, by), in_x = vx, in_y = vy, out_x = vx, out_y = vy;
      double rad = 0, cx = 0, cy = 0, t0 = 0, dt = 0;
      if (la > 0 && lb > 0) {
        double cosv = (ax * bx + ay * by) / (la * lb);
        double theta = gmath_acos(cosv > 1 ? 1 : cosv < -1 ? -1 : cosv);
        if (theta > 0 && theta < PI) {
          double tn = gmath_tan(theta / 2), dist;
          rad = lesser(round, lesser(tn * la / 2, tn * lb / 2));
          dist = rad / tn;
          in_x = vx + ax / la * dist;
          in_y = vy + ay / la * dist;
          out_x = vx + bx / lb * dist;
          out_y = vy + by / lb * dist;
          {
            double ux = ax / la + bx / lb, uy = ay / la + by / lb, lu = hyp(ux, uy), h = rad / gmath_sin(theta / 2);
            cx = vx + ux / lu * h;
            cy = vy + uy / lu * h;
          }
          t0 = gmath_atan2(in_y - cy, in_x - cx);
          dt = angle_between(in_x - cx, in_y - cy, out_x - cx, out_y - cy);
        }
      }
      if (step == 0) {
        path_move(p, out_x, out_y);
        continue;
      }
      r = path_line(p, in_x, in_y, error);
      if (r == GLAY_OK && rad > 0) {
        r = path_arc(p, cx, cy, rad, rad, 1, 0, t0, dt, out_x, out_y, error);
      }
    }
    if (r == GLAY_OK) {
      r = path_close(p, error);
    }
  }
  if (pts) {
    p->a->free_fn(p->a->ctx, pts);
  }
  return r;
}

/* path(): its data string. */
static GLAY_Result path_shape(Path * p, const Where * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  Atoms a;
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a))) {
    if (v->kind == GMARK_CSS_VAL_STRING) {
      return path_data(p, v->text.data, v->text.length, at->rb.x, at->rb.y, at->zoom, error);
    }
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a path() with no path data", "offset-path");
}

/* One coordinate of a shape() command's `to` (a position's, or hline's and vline's keyword) or `by`. */
static GLAY_Result shape_coord(const Where * at, const GMARK_CSS_Value * v, bool horizontal, bool to, double from, double * out,
    GLAY_Error * error) {
  GLAY_Result r;
  double basis = horizontal ? at->rb.w : at->rb.h;
  if (v && v->kind == GMARK_CSS_VAL_KEYWORD) {
    double f;
    if (is_word(v, "center")) {
      f = 0.5;
    }
    else if (horizontal && (is_word(v, "left") || is_word(v, "x-start"))) {
      f = 0;
    }
    else if (horizontal && (is_word(v, "right") || is_word(v, "x-end"))) {
      f = 1;
    }
    else if (!horizontal && (is_word(v, "top") || is_word(v, "y-start"))) {
      f = 0;
    }
    else if (!horizontal && (is_word(v, "bottom") || is_word(v, "y-end"))) {
      f = 1;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() keyword layout does not know", "offset-path");
    }
    *out = (horizontal ? at->rb.x : at->rb.y) + basis * f;
    return GLAY_OK;
  }
  if ((r = length(v, basis, at->zoom, out, at->clamped, error)) != GLAY_OK) {
    return r;
  }
  *out += to ? (horizontal ? at->rb.x : at->rb.y) : from;
  return GLAY_OK;
}

/* A shape() control point (CSS Shapes 1, 3.1.1): a pair relative to the command's start, its end or the reference box's
   origin (`from start | end | origin`); without `from`, a `to` command's is a <position> in the reference box and a `by`
   command's is relative to its start. */
static GLAY_Result control_point(const Where * at, Atoms * a, bool to, double sx, double sy, double ex, double ey, double * x,
    double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * vx = atoms_next(a);
  const GMARK_CSS_Value * vy = atoms_next(a);
  double bx = to ? at->rb.x : sx, by = to ? at->rb.y : sy;
  GLAY_Result r;
  if (!is_number(vx) || !is_number(vy)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() control point that is not two lengths", "offset-path");
  }
  if (is_word(atoms_peek(a), "from")) {
    const GMARK_CSS_Value * which;
    (void)atoms_next(a);
    which = atoms_next(a);
    if (is_word(which, "start")) {
      bx = sx;
      by = sy;
    }
    else if (is_word(which, "end")) {
      bx = ex;
      by = ey;
    }
    else if (is_word(which, "origin")) {
      bx = at->rb.x;
      by = at->rb.y;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() control point layout does not know", "offset-path");
    }
  }
  if ((r = length(vx, at->rb.w, at->zoom, x, at->clamped, error)) != GLAY_OK ||
      (r = length(vy, at->rb.h, at->zoom, y, at->clamped, error)) != GLAY_OK) {
    return r;
  }
  *x += bx;
  *y += by;
  return GLAY_OK;
}

/* A command's end point: `to <position>` or `by <coordinate-pair>`. */
static GLAY_Result end_point(const Where * at, Atoms * a, const Path * p, bool * to, double * x, double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * how = atoms_next(a);
  const GMARK_CSS_Value * vx;
  const GMARK_CSS_Value * vy;
  GLAY_Result r;
  if (!is_word(how, "to") && !is_word(how, "by")) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() command without to or by", "offset-path");
  }
  *to = is_word(how, "to");
  vx = atoms_next(a);
  vy = atoms_next(a);
  if ((r = shape_coord(at, vx, true, *to, p->cur_x, x, error)) != GLAY_OK ||
      (r = shape_coord(at, vy, false, *to, p->cur_y, y, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* shape(): `from <position>`, then its commands (CSS Shapes 1, 3.1.1), as the path data commands they are. */
static GLAY_Result shape_shape(Path * p, const Where * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  Atoms a;
  GLAY_Result r = GLAY_OK;
  bool started = false;
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a)) && r == GLAY_OK) {
    double x, y;
    bool to;
    if (is_word(v, "nonzero") || is_word(v, "evenodd")) {
      continue;
    }
    if (!started) {
      if (!is_word(v, "from")) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() without from", "offset-path");
      }
      if ((r = atoms_position(at, &a, &x, &y, error)) == GLAY_OK) {
        path_move(p, x, y);
        started = true;
      }
      continue;
    }
    if (is_word(v, "close")) {
      r = path_close(p, error);
    }
    else if (is_word(v, "move") || is_word(v, "line")) {
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) == GLAY_OK) {
        if (is_word(v, "move")) {
          path_move(p, x, y);
        }
        else {
          r = path_line(p, x, y, error);
        }
      }
    }
    else if (is_word(v, "hline") || is_word(v, "vline")) {
      bool h = is_word(v, "hline");
      const GMARK_CSS_Value * how = atoms_next(&a);
      if (!is_word(how, "to") && !is_word(how, "by")) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() line without to or by", "offset-path");
      }
      if ((r = shape_coord(at, atoms_next(&a), h, is_word(how, "to"), h ? p->cur_x : p->cur_y, h ? &x : &y, error)) == GLAY_OK) {
        r = h ? path_line(p, x, p->cur_y, error) : path_line(p, p->cur_x, y, error);
      }
    }
    else if (is_word(v, "curve") || is_word(v, "smooth")) {
      bool curve = is_word(v, "curve");
      double sx = p->cur_x, sy = p->cur_y, c[4];
      int nc = 0;
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) != GLAY_OK) {
        return r;
      }
      if (is_word(atoms_peek(&a), "with")) {
        (void)atoms_next(&a);
        if ((r = control_point(at, &a, to, sx, sy, x, y, &c[0], &c[1], error)) != GLAY_OK) {
          return r;
        }
        nc = 1;
        if (curve && is_token(atoms_peek(&a), '/')) {
          (void)atoms_next(&a);
          if ((r = control_point(at, &a, to, sx, sy, x, y, &c[2], &c[3], error)) != GLAY_OK) {
            return r;
          }
          nc = 2;
        }
      }
      if (curve && nc == 2) {
        r = path_cubic(p, c[0], c[1], c[2], c[3], x, y, error);
      }
      else if (curve && nc == 1) {
        r = path_quad(p, c[0], c[1], x, y, error);
      }
      else if (!curve && nc == 1) {
        /* A smooth cubic: the first control point reflects the previous cubic's second. */
        double x1 = p->ctl == 1 ? 2 * sx - p->ctl_x : sx, y1 = p->ctl == 1 ? 2 * sy - p->ctl_y : sy;
        r = path_cubic(p, x1, y1, c[0], c[1], x, y, error);
      }
      else if (!curve) {
        double qx = p->ctl == 2 ? 2 * sx - p->ctl_x : sx, qy = p->ctl == 2 ? 2 * sy - p->ctl_y : sy;
        r = path_quad(p, qx, qy, x, y, error);
      }
      else {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() curve without a control point", "offset-path");
      }
    }
    else if (is_word(v, "arc")) {
      const GMARK_CSS_Value * radii[2] = {NULL, NULL};
      int nrad = 0;
      bool sweep = false, large = false;
      double rot = 0, rx, ry;
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) != GLAY_OK) {
        return r;
      }
      for (const GMARK_CSS_Value * w = atoms_peek(&a); w && (is_word(w, "of") || is_word(w, "cw") || is_word(w, "ccw") ||
                                                       is_word(w, "large") || is_word(w, "small") || is_word(w, "rotate"));
           w = atoms_peek(&a)) {
        (void)atoms_next(&a);
        if (is_word(w, "of")) {
          while (nrad < 2 && is_number(atoms_peek(&a))) {
            radii[nrad++] = atoms_next(&a);
          }
        }
        else if (is_word(w, "rotate")) {
          if ((r = degrees(atoms_next(&a), &rot, error)) != GLAY_OK) {
            return r;
          }
        }
        else {
          sweep = is_word(w, "cw") ? true : is_word(w, "ccw") ? false : sweep;
          large = is_word(w, "large") ? true : is_word(w, "small") ? false : large;
        }
      }
      if (nrad == 0) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() arc without its radii", "offset-path");
      }
      if (nrad == 1) {
        /* "If only one <length-percentage> is provided, both radiuses use the provided value ... resolved against the
           direction-agnostic size of the reference box." */
        if ((r = length(radii[0], hyp(at->rb.w, at->rb.h) / gmath_sqrt(2.0), at->zoom, &rx, at->clamped, error)) != GLAY_OK) {
          return r;
        }
        ry = rx;
      }
      else if ((r = length(radii[0], at->rb.w, at->zoom, &rx, at->clamped, error)) != GLAY_OK ||
               (r = length(radii[1], at->rb.h, at->zoom, &ry, at->clamped, error)) != GLAY_OK) {
        return r;
      }
      r = path_svg_arc(p, rx, ry, rot, large, sweep, x, y, error);
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() command layout does not know", "offset-path");
    }
  }
  if (r == GLAY_OK && !started) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an empty shape()", "offset-path");
  }
  return r;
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
  if (is_word(v, "content-box") || is_word(v, "fill-box")) {
    return GLAY_MOTION_CONTENT_BOX;
  }
  if (is_word(v, "padding-box")) {
    return GLAY_MOTION_PADDING_BOX;
  }
  if (is_word(v, "border-box") || is_word(v, "stroke-box") || is_word(v, "view-box")) {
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

static GLAY_Result read_ray(const Where * at, const GMARK_CSS_Value * fn, Ray * ray, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  const GMARK_CSS_Value * size = NULL;
  bool has_at = false, has_angle = false;
  double side[4], corner[4];
  Atoms a;
  GLAY_Result r;
  memset(ray, 0, sizeof *ray);
  atoms_start(&a, fn->children, fn->child_count);
  while ((v = atoms_next(&a))) {
    if (is_word(v, "contain")) {
      ray->contain = true;
    }
    else if (is_word(v, "at")) {
      if ((r = atoms_position(at, &a, &ray->ox, &ray->oy, error)) != GLAY_OK) {
        return r;
      }
      has_at = true;
    }
    else if (v->kind == GMARK_CSS_VAL_KEYWORD) {
      size = v;
    }
    else if (!has_angle) {
      if ((r = degrees(v, &ray->bearing, error)) != GLAY_OK) {
        return r;
      }
      has_angle = true;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a ray() layout does not know", "offset-path");
    }
  }
  if (!has_at) {
    default_centre(at, &ray->ox, &ray->oy);
  }
  side_distances(&at->rb, ray->ox, ray->oy, side, corner);
  if (!size || is_word(size, "closest-side")) {
    ray->length = least(side);
  }
  else if (is_word(size, "farthest-side")) {
    ray->length = most(side);
  }
  else if (is_word(size, "closest-corner")) {
    ray->length = least(corner);
  }
  else if (is_word(size, "farthest-corner")) {
    ray->length = most(corner);
  }
  else if (is_word(size, "sides")) {
    /* The distance to where the ray leaves the box; zero from its edge or outside it. */
    double dx, dy, best = 0;
    double x0 = at->rb.x, y0 = at->rb.y, x1 = at->rb.x + at->rb.w, y1 = at->rb.y + at->rb.h;
    turn(ray->bearing, &dx, &dy);
    dy = -dy;
    if (ray->ox > x0 && ray->ox < x1 && ray->oy > y0 && ray->oy < y1) {
      best = COORD_MAX;
      if (dx > 0) {
        best = lesser(best, (x1 - ray->ox) / dx);
      }
      if (dx < 0) {
        best = lesser(best, (x0 - ray->ox) / dx);
      }
      if (dy > 0) {
        best = lesser(best, (y1 - ray->oy) / dy);
      }
      if (dy < 0) {
        best = lesser(best, (y0 - ray->oy) / dy);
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
    ray->length = greater(ray->length - greater(at->box_w, at->box_h) / 2, 0);
  }
  return GLAY_OK;
}

/* The two values of a computed <position> (a list of two), NULL when it is a keyword. */
static bool position_values(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** x, const GMARK_CSS_Value ** y) {
  Atoms a;
  if (!v || v->kind == GMARK_CSS_VAL_KEYWORD) {
    return false;
  }
  atoms_start(&a, v, 1);
  *x = atoms_next(&a);
  *y = atoms_next(&a);
  return is_number(*x) && is_number(*y);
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
  double zoom = gmark_css_computed_effective_zoom(style), total = 0, d = 0, x = 0, y = 0, rot = 0, ax, ay;
  Dir dir = {1.0, 0.0};
  bool closed = false, unbounded = false, rotate_auto = false;
  Where at;
  Path p;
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
  /* offset-position (2.6): "normal" gives no offset starting position; "auto" is the box's own top-left corner; a
     <position> is placed in the reference box the coord-box names (design.md §12, "Motion paths"). */
  v = gmark_css_computed_root(style, props->offset_position);
  if (glay__is_keyword(v, "auto")) {
    at.has_start = true;
    at.sx = bx;
    at.sy = by;
  }
  else if (position_values(v, &vx, &vy)) {
    if ((r = position(&at, vx, vy, &at.sx, &at.sy, error)) != GLAY_OK) {
      return r;
    }
    at.has_start = true;
  }
  path_init(&p, frame->allocator, clamped);
  if (is_function(shape, "ray")) {
    Ray ray;
    double sb, cb;
    if ((r = read_ray(&at, shape, &ray, error)) != GLAY_OK) {
      return r;
    }
    total = ray.length;
    unbounded = !ray.contain;
    v = gmark_css_computed_root(style, props->offset_distance);
    if ((r = length(v, total, zoom, &d, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!unbounded) {
      d = d < 0 ? 0 : d > total ? total : d;
    }
    turn(ray.bearing, &sb, &cb);
    x = bounded(ray.ox + d * sb, clamped);
    y = bounded(ray.oy - d * cb, clamped);
    dir = unit(sb, -cb); /* the bearing less a quarter turn: 0deg points up */
  }
  else {
    if (url) {
      /* "The offset path is the referenced element's equivalent path" (Motion Path 1, 2.3), in the coordinate box. */
      const char * d = NULL;
      size_t length_d = 0;
      *frame->url_read = true;
      if ((r = frame->tree->url_shape(frame->tree->user, element, url->text.data, url->text.length, at.rb.w / zoom,
               at.rb.h / zoom, &d, &length_d, error)) == GLAY_OK) {
        r = path_data(&p, d, length_d, at.rb.x, at.rb.y, zoom, error);
      }
    }
    else if (!shape) {
      /* A <coord-box> alone: inset(0 round X), X the border-radius of the element establishing the containing block. */
      double radii[4][2];
      memset(radii, 0, sizeof radii);
      if (frame->style) {
        const GMARK_CSS_Property_Id ids[4] = {props->border_radius[0], props->border_radius[1], props->border_radius[2],
            props->border_radius[3]};
        double cz = gmark_css_computed_effective_zoom(frame->style);
        for (int k = 0; k < 4; k++) {
          Atoms a;
          const GMARK_CSS_Value * h;
          const GMARK_CSS_Value * w;
          atoms_start(&a, gmark_css_computed_root(frame->style, ids[k]), 1);
          h = atoms_next(&a);
          w = atoms_next(&a);
          if (!w) {
            w = h;
          }
          if ((r = length(h, at.rb.w, cz, &radii[k][0], clamped, error)) != GLAY_OK ||
              (r = length(w, at.rb.h, cz, &radii[k][1], clamped, error)) != GLAY_OK) {
            return r;
          }
        }
      }
      r = rounded_rect(&p, at.rb.x, at.rb.y, at.rb.x + at.rb.w, at.rb.y + at.rb.h, radii, error);
    }
    else if (is_function(shape, "path")) {
      r = path_shape(&p, &at, shape, error);
    }
    else if (is_function(shape, "shape")) {
      r = shape_shape(&p, &at, shape, error);
    }
    else if (is_function(shape, "circle") || is_function(shape, "ellipse")) {
      r = radial_shape(&p, &at, shape, is_function(shape, "circle"), error);
    }
    else if (is_function(shape, "inset")) {
      r = inset_shape(&p, &at, shape, error);
    }
    else if (is_function(shape, "polygon")) {
      r = polygon_shape(&p, &at, shape, error);
    }
    else {
      r = fail(error, GLAY_ERR_INTERNAL, "markup computed an offset-path shape layout does not know", "offset-path");
    }
    if (r != GLAY_OK) {
      path_free(&p);
      return r;
    }
    /* 2.5: a path() or shape() is a closed loop when its last command closes; every other basic shape is one, and its
       path ends in a close. */
    closed = p.closed;
    memset(&tol, 0, sizeof tol);
    total = measure(&p, &tol);
    v = gmark_css_computed_root(style, props->offset_distance);
    if ((r = length(v, total, zoom, &d, clamped, error)) != GLAY_OK) {
      path_free(&p);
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
    path_free(&p);
  }
  /* offset-rotate (2.8): an angle, after `auto` the path's direction there (markup computes `reverse` to `auto 180deg`). */
  v = gmark_css_computed_root(style, props->offset_rotate);
  {
    Atoms a;
    const GMARK_CSS_Value * w;
    atoms_start(&a, v, 1);
    while ((w = atoms_next(&a))) {
      if (is_word(w, "auto")) {
        rotate_auto = true;
      }
      else {
        double deg;
        if ((r = degrees(w, &deg, error)) != GLAY_OK) {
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
    double rw = px(parts->reference.width), rh = px(parts->reference.height);
    if ((r = length(vx, rw, zoom, &ax, clamped, error)) != GLAY_OK || (r = length(vy, rh, zoom, &ay, clamped, error)) != GLAY_OK) {
      return r;
    }
    ax += px(parts->reference.x);
    ay += px(parts->reference.y);
  }
  /* 2.10: translate the anchor point to the offset position, and rotate the box about it, in the box's own
     coordinates: translate(P - B), rotate, translate(-A), B the box's place in the containing block. */
  {
    double sr, cr, c, s;
    turn(rot, &sr, &cr);
    if (!rotate_auto) {
      dir = unit(1.0, 0.0);
    }
    c = dir.x * cr - dir.y * sr;
    s = dir.y * cr + dir.x * sr;
    out[0] = c;
    out[1] = s;
    out[4] = -s;
    out[5] = c;
    out[12] = bounded(x - bx - (c * ax - s * ay), clamped);
    out[13] = bounded(y - by - (s * ax + c * ay), clamped);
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
    w = px(size.inline_size);
    h = px(size.block_size);
  }
  else {
    w = px(size.block_size);
    h = px(size.inline_size);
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
