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
 * Outlines (outline.h): the path a basic shape, a path data string or a rounded rectangle is, as lines, cubic Béziers
 * and elliptical arcs in centre form (SVG 2's implementation notes). Motion paths (motion.c) walk an outline by length;
 * a float's shape (shape_outside.c) asks how far it reaches. Everything is IEEE double arithmetic and Ghoti Math's
 * functions, so an outline has the same bits on every host.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_math.h>
#include <ghoti.io/math/decimal.h>
#include <ghoti.io/math/elementary.h>

#include "outline.h"

#include <float.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* The largest radius an arc keeps as SVG's correction scales it (2^60 px), past which a double's error is hundreds of
   px and the arc is found again from the ratio of its radii; and the least ratio it is then given. */
#define ARC_RADIUS_MAX 1152921504606846976.0
#define ARC_RATIO_MIN (1.0 / 1048576.0)

/* `v` within ±COORD_MAX (NaN is 0), the flag set when it was not. */
double glay__outline_bounded(double v, bool * clamped) {
  if (v >= -GLAY_OUTLINE_COORD_MAX && v <= GLAY_OUTLINE_COORD_MAX) {
    return v;
  }
  *clamped = true;
  return v > GLAY_OUTLINE_COORD_MAX ? GLAY_OUTLINE_COORD_MAX : v < -GLAY_OUTLINE_COORD_MAX ? -GLAY_OUTLINE_COORD_MAX : 0.0;
}

/* The sine and cosine of an angle in degrees, exact at every quarter turn (a box turned 90deg lies on whole units, as
   it would turned by a matrix written out). */
void glay__outline_turn(double degrees, double * s, double * c) {
  double r = gmath_fmod(degrees, 360.0);
  if (r < 0) {
    r += 360.0;
  }
  if (r == 0 || r == 90 || r == 180 || r == 270) {
    *s = r == 90 ? 1.0 : r == 270 ? -1.0 : 0.0;
    *c = r == 0 ? 1.0 : r == 180 ? -1.0 : 0.0;
    return;
  }
  *s = gmath_sin(r * GLAY_OUTLINE_PI / 180.0);
  *c = gmath_cos(r * GLAY_OUTLINE_PI / 180.0);
}

GLAY_OutlineDir glay__outline_unit(double x, double y) {
  double l = glay__outline_hyp(x, y);
  GLAY_OutlineDir d = {1.0, 0.0};
  if (l > 0) {
    d.x = x / l;
    d.y = y / l;
  }
  return d;
}

/* ---- values ---- */

bool glay__outline_is_number(const GMARK_CSS_Value * v) {
  return v &&
      (v->kind == GMARK_CSS_VAL_DIMENSION || v->kind == GMARK_CSS_VAL_PERCENTAGE || v->kind == GMARK_CSS_VAL_NUMBER ||
          v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_ZERO ||
          (v->kind == GMARK_CSS_VAL_FUNCTION && v->math));
}

/* A length or percentage of `basis` (px), in px; `zoom` multiplies a length (CSS Viewport 1). A percentage is resolved
   by markup against the basis as a double: a path's basis (its length, a reference box's diagonal) is no layout unit. */
GLAY_Result glay__outline_length(const GMARK_CSS_Value * v, double basis, double zoom, double * out, bool * clamped,
    const char * field, GLAY_Error * error) {
  GLAY_Unit u;
  GLAY_LengthKind kind;
  GLAY_Result r;
  if (!glay__outline_is_number(v)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a path length that is not one", field);
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    if (!gmark_css_percentage_resolve(v, basis, out)) {
      return fail(error, GLAY_ERR_INTERNAL, "A path percentage did not resolve", field);
    }
    *out = glay__outline_bounded(*out, clamped);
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
      return fail(error, GLAY_ERR_OOM, "Out of memory resolving a calculation", field);
    }
    if (status != GMARK_CSS_OK || !resolved) {
      return fail(error, GLAY_ERR_INTERNAL, "markup refused to resolve a computed path calculation", field);
    }
    *out = glay__outline_bounded(gmark_css_math_clamp(value, v->range_lo, v->range_hi) * zoom, clamped);
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, NULL, zoom, &u, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed path length is not a length", field);
  }
  *out = glay__outline_px(u);
  return GLAY_OK;
}

/* An angle, in degrees. */
GLAY_Result glay__outline_degrees(const GMARK_CSS_Value * v, double * out, const char * field, GLAY_Error * error) {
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
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a path angle that is not one", field);
}

/* The leaves of a computed value, in order: the lists (and blocks) it is made of opened, the commas between list items
   skipped. A math function is a leaf. markup's computed forms nest a value's parts in lists as its grammar groups them;
   what the functions below read is the sequence of keywords and numbers, which the grammar fixes. */

void glay__outline_atoms_start(GLAY_OutlineAtoms * a, const GMARK_CSS_Value * v, size_t n) {
  a->depth = 0;
  a->f[0].v = v;
  a->f[0].n = n;
  a->f[0].i = 0;
}

const GMARK_CSS_Value * glay__outline_atoms_next(GLAY_OutlineAtoms * a) {
  while (a->depth >= 0) {
    GLAY_OutlineAtomFrame * f = &a->f[a->depth];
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

static const GMARK_CSS_Value * atoms_peek(const GLAY_OutlineAtoms * a) {
  GLAY_OutlineAtoms c = *a;
  return glay__outline_atoms_next(&c);
}

bool glay__outline_is_word(const GMARK_CSS_Value * v, const char * word) {
  return v && v->kind == GMARK_CSS_VAL_KEYWORD && glay__is_keyword(v, word);
}

bool glay__outline_is_function(const GMARK_CSS_Value * v, const char * name) {
  size_t n = strlen(name);
  return v && v->kind == GMARK_CSS_VAL_FUNCTION && !v->math && v->text.length == n && memcmp(v->text.data, name, n) == 0;
}

static bool is_token(const GMARK_CSS_Value * v, char c) {
  return v && v->kind == GMARK_CSS_VAL_TOKEN && v->text.length == 1 && v->text.data[0] == c;
}

/* ---- paths ---- */

void glay__outline_init(GLAY_Outline * p, const GLAY_Allocator * a, bool * clamped, const char * field) {
  memset(p, 0, sizeof *p);
  p->a = a;
  p->clamped = clamped;
  p->field = field;
  p->fresh = true;
}

void glay__outline_free(GLAY_Outline * p) {
  if (p->seg) {
    p->a->free_fn(p->a->ctx, p->seg);
  }
  p->seg = NULL;
  p->n = p->cap = 0;
}

static GLAY_Result push(GLAY_Outline * p, const GLAY_OutlineSeg * s, GLAY_Error * error) {
  if (p->n == p->cap) {
    size_t cap = p->cap ? p->cap * 2 : 16;
    GLAY_OutlineSeg * grown;
    if (cap > ((size_t)-1) / sizeof *grown) {
      return fail(error, GLAY_ERR_LIMIT, "A path has too many segments", p->field);
    }
    grown = (GLAY_OutlineSeg *)p->a->realloc_fn(p->a->ctx, p->seg, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory building a path", p->field);
    }
    p->seg = grown;
    p->cap = cap;
  }
  p->seg[p->n] = *s;
  p->seg[p->n].first = p->fresh;
  p->fresh = false;
  p->n++;
  return GLAY_OK;
}

static void path_move(GLAY_Outline * p, double x, double y) {
  x = glay__outline_bounded(x, p->clamped);
  y = glay__outline_bounded(y, p->clamped);
  if (!p->started) {
    p->start_x = x;
    p->start_y = y;
    p->started = true;
  }
  p->cur_x = p->sub_x = x;
  p->cur_y = p->sub_y = y;
  p->ctl = 0;
  p->closed = false;
  p->fresh = true;
}

static GLAY_Result path_line(GLAY_Outline * p, double x, double y, GLAY_Error * error) {
  GLAY_OutlineSeg s;
  memset(&s, 0, sizeof s);
  s.kind = GLAY_OUTLINE_LINE;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.x1 = glay__outline_bounded(x, p->clamped);
  s.y1 = glay__outline_bounded(y, p->clamped);
  p->cur_x = s.x1;
  p->cur_y = s.y1;
  p->ctl = 0;
  p->closed = false;
  return push(p, &s, error);
}

static GLAY_Result path_cubic(
    GLAY_Outline * p, double x1, double y1, double x2, double y2, double x, double y, GLAY_Error * error) {
  GLAY_OutlineSeg s;
  memset(&s, 0, sizeof s);
  s.kind = GLAY_OUTLINE_CUBIC;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.c[0] = glay__outline_bounded(x1, p->clamped);
  s.c[1] = glay__outline_bounded(y1, p->clamped);
  s.c[2] = glay__outline_bounded(x2, p->clamped);
  s.c[3] = glay__outline_bounded(y2, p->clamped);
  s.x1 = glay__outline_bounded(x, p->clamped);
  s.y1 = glay__outline_bounded(y, p->clamped);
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
static GLAY_Result path_quad(GLAY_Outline * p, double qx, double qy, double x, double y, GLAY_Error * error) {
  GLAY_Result r;
  double x0 = p->cur_x, y0 = p->cur_y;
  qx = glay__outline_bounded(qx, p->clamped);
  qy = glay__outline_bounded(qy, p->clamped);
  x = glay__outline_bounded(x, p->clamped);
  y = glay__outline_bounded(y, p->clamped);
  r = path_cubic(p, x0 + 2.0 / 3.0 * (qx - x0), y0 + 2.0 / 3.0 * (qy - y0), x + 2.0 / 3.0 * (qx - x),
      y + 2.0 / 3.0 * (qy - y), x, y, error);
  p->ctl_x = qx;
  p->ctl_y = qy;
  p->ctl = 2;
  return r;
}

void glay__outline_arc_point(const GLAY_OutlineSeg * s, double t, double * x, double * y) {
  double ct = gmath_cos(t), st = gmath_sin(t);
  *x = s->cx + s->rx * ct * s->co - s->ry * st * s->si;
  *y = s->cy + s->rx * ct * s->si + s->ry * st * s->co;
}

/* An arc in centre form from the current point to (x1, y1), which are its ends exactly. */
static GLAY_Result path_arc(GLAY_Outline * p, double cx, double cy, double rx, double ry, double co, double si, double t0,
    double dt, double x1, double y1, GLAY_Error * error) {
  GLAY_OutlineSeg s;
  memset(&s, 0, sizeof s);
  s.kind = GLAY_OUTLINE_ARC;
  s.x0 = p->cur_x;
  s.y0 = p->cur_y;
  s.x1 = glay__outline_bounded(x1, p->clamped);
  s.y1 = glay__outline_bounded(y1, p->clamped);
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
static GLAY_Result path_svg_arc(GLAY_Outline * p, double rx, double ry, double rotation, bool large, bool sweep, double x,
    double y, GLAY_Error * error) {
  double x0 = p->cur_x, y0 = p->cur_y, co, si;
  double hx, hy, xp, yp, lambda, rx_given, ry_given, rx2, ry2, num, den, coef, cxp, cyp, cx, cy, t0, dt;
  if (!(gmath_fabs(rotation) <= DBL_MAX)) {
    rotation = 0; /* path data may write an angle past what a double holds */
  }
  glay__outline_turn(rotation, &si, &co);
  x = glay__outline_bounded(x, p->clamped);
  y = glay__outline_bounded(y, p->clamped);
  if (x == x0 && y == y0) {
    /* "equivalent to omitting the elliptical arc segment entirely" */
    return GLAY_OK;
  }
  rx = glay__outline_bounded(gmath_fabs(rx), p->clamped);
  ry = glay__outline_bounded(gmath_fabs(ry), p->clamped);
  if (rx == 0 || ry == 0) {
    return path_line(p, x, y, error);
  }
  hx = (x0 - x) / 2.0;
  hy = (y0 - y) / 2.0;
  xp = co * hx + si * hy;
  yp = -si * hx + co * hy;
  rx_given = rx;
  ry_given = ry;
  lambda = (xp * xp) / (rx * rx) + (yp * yp) / (ry * ry);
  if (lambda > 1) {
    double k = gmath_sqrt(lambda);
    rx *= k;
    ry *= k;
  }
  if (!(lambda <= DBL_MAX) || rx > ARC_RADIUS_MAX || ry > ARC_RADIUS_MAX) {
    /* A radius whose square vanishes, or two so unlike that scaling them up to reach the end point leaves nothing of
       the arc in a double. Only their ratio counts then: it is held to 2^20, and the larger is what reaches. */
    double big = glay__outline_greater(rx_given, ry_given), need;
    rx = glay__outline_greater(rx_given / big, ARC_RATIO_MIN);
    ry = glay__outline_greater(ry_given / big, ARC_RATIO_MIN);
    need = glay__outline_greater(glay__outline_hyp(xp / rx, yp / ry), big);
    rx *= need;
    ry *= need;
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
    dt -= 2 * GLAY_OUTLINE_PI;
  }
  else if (sweep && dt < 0) {
    dt += 2 * GLAY_OUTLINE_PI;
  }
  return path_arc(p, cx, cy, rx, ry, co, si, t0, dt, x, y, error);
}

/* A closepath: a line back to the subpath's start (zero long if the pen is there), the pen moved there. */
static GLAY_Result path_close(GLAY_Outline * p, GLAY_Error * error) {
  GLAY_Result r = path_line(p, p->sub_x, p->sub_y, error);
  p->closed = true;
  p->fresh = true;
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
GLAY_Result glay__outline_path_data(
    GLAY_Outline * p, const char * s, size_t n, double ox, double oy, double zoom, GLAY_Error * error) {
  Lex x = {s, n, 0};
  GLAY_Result r = GLAY_OK;
  /* A relative moveto that begins the data is from its origin (SVG 2, 9.3.3: "treated as a pair of absolute coordinates"). */
  p->cur_x = ox;
  p->cur_y = oy;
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
          double x1 = p->ctl == 1 ? 2 * p->cur_x - p->ctl_x : p->cur_x,
                 y1 = p->ctl == 1 ? 2 * p->cur_y - p->ctl_y : p->cur_y;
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
          double qx = p->ctl == 2 ? 2 * p->cur_x - p->ctl_x : p->cur_x,
                 qy = p->ctl == 2 ? 2 * p->cur_y - p->ctl_y : p->cur_y;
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

/* ---- the reference box and the starting position ---- */

/* A position's two values in the reference box (percentages of its width and height). */
GLAY_Result glay__outline_position(const GLAY_OutlineFrame * at, const GMARK_CSS_Value * vx, const GMARK_CSS_Value * vy,
    double * x, double * y, GLAY_Error * error) {
  GLAY_Result r;
  if ((r = glay__outline_length(vx, at->rb.w, at->zoom, x, at->clamped, at->field, error)) != GLAY_OK ||
      (r = glay__outline_length(vy, at->rb.h, at->zoom, y, at->clamped, at->field, error)) != GLAY_OK) {
    return r;
  }
  *x = glay__outline_bounded(at->rb.x + *x, at->clamped);
  *y = glay__outline_bounded(at->rb.y + *y, at->clamped);
  return GLAY_OK;
}

/* A position from the atoms: two numbers. */
GLAY_Result glay__outline_atoms_position(
    const GLAY_OutlineFrame * at, GLAY_OutlineAtoms * a, double * x, double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * vx = glay__outline_atoms_next(a);
  const GMARK_CSS_Value * vy = glay__outline_atoms_next(a);
  if (!glay__outline_is_number(vx) || !glay__outline_is_number(vy)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a path position that is not two lengths", at->field);
  }
  return glay__outline_position(at, vx, vy, x, y, error);
}

/* The centre a shape or a ray takes when it has no `at`: the offset starting position, or the reference box's centre. */
void glay__outline_default_center(const GLAY_OutlineFrame * at, double * x, double * y) {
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
static GLAY_Result ellipse_path(GLAY_Outline * p, double cx, double cy, double rx, double ry, GLAY_Error * error) {
  static const double ends[4][2] = {{0, 1}, {-1, 0}, {0, -1}, {1, 0}};
  GLAY_Result r = GLAY_OK;
  cx = glay__outline_bounded(cx, p->clamped);
  cy = glay__outline_bounded(cy, p->clamped);
  path_move(p, cx + rx, cy);
  for (int q = 0; q < 4 && r == GLAY_OK; q++) {
    r = path_arc(p, cx, cy, rx, ry, 1, 0, q * (GLAY_OUTLINE_PI / 2), GLAY_OUTLINE_PI / 2, cx + ends[q][0] * rx,
        cy + ends[q][1] * ry, error);
  }
  return r == GLAY_OK ? path_close(p, error) : r;
}

/* The four distances from (x, y) to the reference box's sides, and to its corners. */
void glay__outline_side_distances(const GLAY_OutlineRect * rb, double x, double y, double side[4], double corner[4]) {
  double l = gmath_fabs(x - rb->x), rgt = gmath_fabs(rb->x + rb->w - x), t = gmath_fabs(y - rb->y),
         b = gmath_fabs(rb->y + rb->h - y);
  side[0] = l;
  side[1] = rgt;
  side[2] = t;
  side[3] = b;
  corner[0] = glay__outline_hyp(l, t);
  corner[1] = glay__outline_hyp(rgt, t);
  corner[2] = glay__outline_hyp(rgt, b);
  corner[3] = glay__outline_hyp(l, b);
}

/* circle() and ellipse(): `<radial-size>`, sized against the reference box as CSS Images sizes a gradient's ending shape
   against its gradient box (CSS Shapes 1, 3.1). */
static GLAY_Result radial_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, bool circle, GLAY_Error * error) {
  const GMARK_CSS_Value * size[2] = {NULL, NULL};
  const GMARK_CSS_Value * v;
  int count = 0;
  double cx, cy, rx = 0, ry = 0, side[4], corner[4];
  bool has_at = false;
  GLAY_OutlineAtoms a;
  GLAY_Result r;
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a))) {
    if (glay__outline_is_word(v, "at")) {
      if ((r = glay__outline_atoms_position(at, &a, &cx, &cy, error)) != GLAY_OK) {
        return r;
      }
      has_at = true;
    }
    else if (count < 2) {
      size[count++] = v;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a circle() or ellipse() layout does not know", at->field);
    }
  }
  if (!has_at) {
    glay__outline_default_center(at, &cx, &cy);
  }
  glay__outline_side_distances(&at->rb, cx, cy, side, corner);
  if (circle) {
    const GMARK_CSS_Value * s = size[0];
    if (count > 1) {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a circle() with two radii", at->field);
    }
    if (!s || glay__outline_is_word(s, "closest-side")) {
      rx = glay__outline_least(side);
    }
    else if (glay__outline_is_word(s, "farthest-side")) {
      rx = glay__outline_most(side);
    }
    else if (glay__outline_is_word(s, "closest-corner")) {
      rx = glay__outline_least(corner);
    }
    else if (glay__outline_is_word(s, "farthest-corner")) {
      rx = glay__outline_most(corner);
    }
    else if ((r = glay__outline_length(s, glay__outline_hyp(at->rb.w, at->rb.h) / gmath_sqrt(2.0), at->zoom, &rx,
                  at->clamped, at->field, error)) != GLAY_OK) {
      return r;
    }
    ry = rx;
  }
  else if (count == 1 &&
      (glay__outline_is_word(size[0], "closest-corner") || glay__outline_is_word(size[0], "farthest-corner"))) {
    /* CSS Images 3, 3.2.1: the ellipse through that corner with the aspect ratio closest-side (farthest-side) gives it. */
    bool far = glay__outline_is_word(size[0], "farthest-corner");
    double ax = far ? glay__outline_greater(side[0], side[1]) : glay__outline_lesser(side[0], side[1]);
    double ay = far ? glay__outline_greater(side[2], side[3]) : glay__outline_lesser(side[2], side[3]);
    double best = far ? glay__outline_most(corner) : glay__outline_least(corner), dx = 0, dy = 0;
    for (int k = 0; k < 4; k++) {
      if (corner[k] == best) {
        dx = side[k == 0 || k == 3 ? 0 : 1];
        dy = side[k < 2 ? 2 : 3];
        break;
      }
    }
    if (ax > 0 && ay > 0) {
      double kf = glay__outline_hyp(dx / ax, dy / ay);
      rx = ax * kf;
      ry = ay * kf;
    }
  }
  else {
    for (int axis = 0; axis < 2; axis++) {
      const GMARK_CSS_Value * s = count == 0 ? NULL : count == 1 ? size[0] : size[axis];
      const double * d = axis == 0 ? side : side + 2;
      double * out = axis == 0 ? &rx : &ry;
      if (!s || glay__outline_is_word(s, "closest-side")) {
        *out = glay__outline_lesser(d[0], d[1]);
      }
      else if (glay__outline_is_word(s, "farthest-side")) {
        *out = glay__outline_greater(d[0], d[1]);
      }
      else if (count == 1) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed an ellipse() with one length radius", at->field);
      }
      else if ((r = glay__outline_length(
                    s, axis == 0 ? at->rb.w : at->rb.h, at->zoom, out, at->clamped, at->field, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return ellipse_path(p, cx, cy, glay__outline_bounded(gmath_fabs(rx), at->clamped),
      glay__outline_bounded(gmath_fabs(ry), at->clamped), error);
}

void glay__outline_move_to(GLAY_Outline * p, double x, double y) {
  path_move(p, x, y);
}

GLAY_Result glay__outline_line_to(GLAY_Outline * p, double x, double y, GLAY_Error * error) {
  return path_line(p, x, y, error);
}

GLAY_Result glay__outline_close(GLAY_Outline * p, GLAY_Error * error) {
  return path_close(p, error);
}

/* A rectangle's outline, its corners rounded by radii[corner][axis] (top-left, top-right, bottom-right, bottom-left;
   horizontal, vertical) reduced as CSS Backgrounds 3, 5.5 "Overlapping Curves" reduces a border's: from the left end
   of the top straight edge, right of its rounded corner, clockwise, then a segment-completing close. A corner with
   either radius zero is square. */
GLAY_Result glay__outline_rounded_rect(
    GLAY_Outline * p, double left, double top, double right, double bottom, double radii[4][2], GLAY_Error * error) {
  double w = right - left, h = bottom - top, f = 1;
  double sums[4] = {
      radii[0][0] + radii[1][0], radii[1][1] + radii[2][1], radii[2][0] + radii[3][0], radii[3][1] + radii[0][1]};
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
          (r = path_arc(p, right - radii[1][0], top + radii[1][1], radii[1][0], radii[1][1], 1, 0, -GLAY_OUTLINE_PI / 2,
               GLAY_OUTLINE_PI / 2, right, top + radii[1][1], error)) != GLAY_OK) ||
      (r = path_line(p, right, bottom - radii[2][1], error)) != GLAY_OK ||
      (radii[2][0] > 0 &&
          (r = path_arc(p, right - radii[2][0], bottom - radii[2][1], radii[2][0], radii[2][1], 1, 0, 0,
               GLAY_OUTLINE_PI / 2, right - radii[2][0], bottom, error)) != GLAY_OK) ||
      (r = path_line(p, left + radii[3][0], bottom, error)) != GLAY_OK ||
      (radii[3][0] > 0 &&
          (r = path_arc(p, left + radii[3][0], bottom - radii[3][1], radii[3][0], radii[3][1], 1, 0, GLAY_OUTLINE_PI / 2,
               GLAY_OUTLINE_PI / 2, left, bottom - radii[3][1], error)) != GLAY_OK) ||
      (r = path_line(p, left, top + radii[0][1], error)) != GLAY_OK ||
      (radii[0][0] > 0 &&
          (r = path_arc(p, left + radii[0][0], top + radii[0][1], radii[0][0], radii[0][1], 1, 0, GLAY_OUTLINE_PI,
               GLAY_OUTLINE_PI / 2, left + radii[0][0], top, error)) != GLAY_OK)) {
    return r;
  }
  return path_close(p, error);
}

/* `border-radius` syntax's values (1 to 4 per axis, as `margin` repeats them) into radii[corner][axis], percentages of
   `w` horizontally and `h` vertically. `n[axis]` values in `v[axis]`; no vertical values copy the horizontal ones. */
static GLAY_Result corner_radii(const GLAY_OutlineFrame * at, const GMARK_CSS_Value * const v[2][4], const int n[2],
    double w, double h, double radii[4][2], GLAY_Error * error) {
  /* top-left, top-right, bottom-right, bottom-left from 1, 2, 3 or 4 values */
  static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  GLAY_Result r;
  for (int axis = 0; axis < 2; axis++) {
    int src = n[1] > 0 ? axis : 0;
    for (int k = 0; k < 4; k++) {
      if (n[src] == 0) {
        radii[k][axis] = 0;
      }
      else if ((r = glay__outline_length(v[src][pick[n[src]][k]], axis == 0 ? w : h, at->zoom, &radii[k][axis], at->clamped,
                    at->field, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

/* inset() (and xywh() and rect(), which markup computes to it). */
static GLAY_Result inset_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * ins[4] = {NULL, NULL, NULL, NULL};
  const GMARK_CSS_Value * rad[2][4];
  int ni = 0, nr[2] = {0, 0}, axis = -1;
  double d[4], radii[4][2], top, right, bottom, left;
  static const int pick[5][4] = {{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  const GMARK_CSS_Value * v;
  GLAY_OutlineAtoms a;
  GLAY_Result r;
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a))) {
    if (glay__outline_is_word(v, "round")) {
      axis = 0;
    }
    else if (is_token(v, '/') && axis == 0) {
      axis = 1;
    }
    else if (axis < 0 && ni < 4 && glay__outline_is_number(v)) {
      ins[ni++] = v;
    }
    else if (axis >= 0 && nr[axis] < 4 && glay__outline_is_number(v)) {
      rad[axis][nr[axis]++] = v;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed an inset() layout does not know", at->field);
    }
  }
  if (ni == 0) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an inset() with no insets", at->field);
  }
  for (int k = 0; k < 4; k++) {
    if ((r = glay__outline_length(ins[pick[ni][k]], k % 2 == 0 ? at->rb.h : at->rb.w, at->zoom, &d[k], at->clamped,
             at->field, error)) != GLAY_OK) {
      return r;
    }
  }
  /* "A pair of insets in either dimension that add up to more than the used dimension ... use the corner-overlap rules
     to proportionally reduce the inset effect to 100%." */
  if (!at->insets_kept && d[0] + d[2] > at->rb.h && d[0] + d[2] > 0) {
    double f = at->rb.h / (d[0] + d[2]);
    d[0] *= f;
    d[2] *= f;
  }
  if (!at->insets_kept && d[1] + d[3] > at->rb.w && d[1] + d[3] > 0) {
    double f = at->rb.w / (d[1] + d[3]);
    d[1] *= f;
    d[3] *= f;
  }
  top = at->rb.y + d[0];
  right = at->rb.x + at->rb.w - d[1];
  bottom = at->rb.y + at->rb.h - d[2];
  left = at->rb.x + d[3];
  if (at->insets_kept) {
    right = glay__outline_greater(right, left);
    bottom = glay__outline_greater(bottom, top);
  }
  /* "All the lengths expressed in percentages are resolved from the used dimensions of the reference box" (CSS Shapes 1). */
  if ((r = corner_radii(at, (const GMARK_CSS_Value * const(*)[4])rad, nr, at->rb.w, at->rb.h, radii, error)) !=
      GLAY_OK) {
    return r;
  }
  return glay__outline_rounded_rect(p, left, top, right, bottom, radii, error);
}

/* polygon(): its vertices in order and back to the first. With `round <length>` each vertex is rounded by an arc of that
   radius tangent to both its sides, the radius clamped at each vertex to "the smaller of tan(angle/2) segment / 2
   evaluated against both vertex line segments" (CSS Shapes 1, 3.1); the path then starts where the first vertex's
   rounding ends, as an inset() starts right of its corner, and ends with that rounding. */
static GLAY_Result polygon_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  double round = 0, *pts = NULL;
  size_t n = 0, cap = 0;
  GLAY_OutlineAtoms a;
  GLAY_Result r = GLAY_OK;
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a)) && r == GLAY_OK) {
    if (glay__outline_is_word(v, "nonzero") || glay__outline_is_word(v, "evenodd")) {
      continue;
    }
    if (glay__outline_is_word(v, "round")) {
      if ((r = glay__outline_length(glay__outline_atoms_next(&a), 0, at->zoom, &round, at->clamped, at->field, error)) !=
          GLAY_OK) {
        break;
      }
      continue;
    }
    if (!glay__outline_is_number(v)) {
      r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() layout does not know", at->field);
      break;
    }
    if (n == cap) {
      size_t grown_cap = cap ? cap * 2 : 16;
      double * grown;
      if (grown_cap > ((size_t)-1) / (2 * sizeof *grown)) {
        r = fail(error, GLAY_ERR_LIMIT, "A polygon() has too many vertices", at->field);
        break;
      }
      grown = (double *)p->a->realloc_fn(p->a->ctx, pts, grown_cap * 2 * sizeof *grown);
      if (!grown) {
        r = fail(error, GLAY_ERR_OOM, "Out of memory reading a polygon()", at->field);
        break;
      }
      pts = grown;
      cap = grown_cap;
    }
    {
      const GMARK_CSS_Value * vy = glay__outline_atoms_next(&a);
      if (!glay__outline_is_number(vy)) {
        r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() vertex that is not two lengths", at->field);
        break;
      }
      r = glay__outline_position(at, v, vy, &pts[2 * n], &pts[2 * n + 1], error);
      n++;
    }
  }
  if (r == GLAY_OK && n == 0) {
    r = fail(error, GLAY_ERR_INTERNAL, "markup computed a polygon() with no vertex", at->field);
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
      double la = glay__outline_hyp(ax, ay), lb = glay__outline_hyp(bx, by), in_x = vx, in_y = vy, out_x = vx, out_y = vy;
      double rad = 0, cx = 0, cy = 0, t0 = 0, dt = 0;
      if (la > 0 && lb > 0) {
        double cosv = (ax * bx + ay * by) / (la * lb);
        double theta = gmath_acos(cosv > 1 ? 1 : cosv < -1 ? -1 : cosv);
        if (theta > 0 && theta < GLAY_OUTLINE_PI) {
          double tn = gmath_tan(theta / 2), dist;
          rad = glay__outline_lesser(round, glay__outline_lesser(tn * la / 2, tn * lb / 2));
          dist = rad / tn;
          in_x = vx + ax / la * dist;
          in_y = vy + ay / la * dist;
          out_x = vx + bx / lb * dist;
          out_y = vy + by / lb * dist;
          {
            double ux = ax / la + bx / lb, uy = ay / la + by / lb, lu = glay__outline_hyp(ux, uy),
                   h = rad / gmath_sin(theta / 2);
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
static GLAY_Result path_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAY_OutlineAtoms a;
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a))) {
    if (v->kind == GMARK_CSS_VAL_STRING) {
      return glay__outline_path_data(p, v->text.data, v->text.length, at->rb.x, at->rb.y, at->zoom, error);
    }
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a path() with no path data", at->field);
}

/* One coordinate of a shape() command's `to` (a position's, or hline's and vline's keyword) or `by`. */
static GLAY_Result shape_coord(const GLAY_OutlineFrame * at, const GMARK_CSS_Value * v, bool horizontal, bool to,
    double from, double * out, GLAY_Error * error) {
  GLAY_Result r;
  double basis = horizontal ? at->rb.w : at->rb.h;
  if (v && v->kind == GMARK_CSS_VAL_KEYWORD) {
    double f;
    if (glay__outline_is_word(v, "center")) {
      f = 0.5;
    }
    else if (horizontal && (glay__outline_is_word(v, "left") || glay__outline_is_word(v, "x-start"))) {
      f = 0;
    }
    else if (horizontal && (glay__outline_is_word(v, "right") || glay__outline_is_word(v, "x-end"))) {
      f = 1;
    }
    else if (!horizontal && (glay__outline_is_word(v, "top") || glay__outline_is_word(v, "y-start"))) {
      f = 0;
    }
    else if (!horizontal && (glay__outline_is_word(v, "bottom") || glay__outline_is_word(v, "y-end"))) {
      f = 1;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() keyword layout does not know", at->field);
    }
    *out = (horizontal ? at->rb.x : at->rb.y) + basis * f;
    return GLAY_OK;
  }
  if ((r = glay__outline_length(v, basis, at->zoom, out, at->clamped, at->field, error)) != GLAY_OK) {
    return r;
  }
  *out += to ? (horizontal ? at->rb.x : at->rb.y) : from;
  return GLAY_OK;
}

/* A shape() control point (CSS Shapes 1, 3.1.1): a pair relative to the command's start, its end or the reference box's
   origin (`from start | end | origin`); without `from`, a `to` command's is a <position> in the reference box and a `by`
   command's is relative to its start. */
static GLAY_Result control_point(const GLAY_OutlineFrame * at, GLAY_OutlineAtoms * a, bool to, double sx, double sy,
    double ex, double ey, double * x, double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * vx = glay__outline_atoms_next(a);
  const GMARK_CSS_Value * vy = glay__outline_atoms_next(a);
  double bx = to ? at->rb.x : sx, by = to ? at->rb.y : sy;
  GLAY_Result r;
  if (!glay__outline_is_number(vx) || !glay__outline_is_number(vy)) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() control point that is not two lengths", at->field);
  }
  if (glay__outline_is_word(atoms_peek(a), "from")) {
    const GMARK_CSS_Value * which;
    (void)glay__outline_atoms_next(a);
    which = glay__outline_atoms_next(a);
    if (glay__outline_is_word(which, "start")) {
      bx = sx;
      by = sy;
    }
    else if (glay__outline_is_word(which, "end")) {
      bx = ex;
      by = ey;
    }
    else if (glay__outline_is_word(which, "origin")) {
      bx = at->rb.x;
      by = at->rb.y;
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() control point layout does not know", at->field);
    }
  }
  if ((r = glay__outline_length(vx, at->rb.w, at->zoom, x, at->clamped, at->field, error)) != GLAY_OK ||
      (r = glay__outline_length(vy, at->rb.h, at->zoom, y, at->clamped, at->field, error)) != GLAY_OK) {
    return r;
  }
  *x += bx;
  *y += by;
  return GLAY_OK;
}

/* A command's end point: `to <position>` or `by <coordinate-pair>`. */
static GLAY_Result end_point(const GLAY_OutlineFrame * at, GLAY_OutlineAtoms * a, const GLAY_Outline * p, bool * to,
    double * x, double * y, GLAY_Error * error) {
  const GMARK_CSS_Value * how = glay__outline_atoms_next(a);
  const GMARK_CSS_Value * vx;
  const GMARK_CSS_Value * vy;
  GLAY_Result r;
  if (!glay__outline_is_word(how, "to") && !glay__outline_is_word(how, "by")) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() command without to or by", at->field);
  }
  *to = glay__outline_is_word(how, "to");
  vx = glay__outline_atoms_next(a);
  vy = glay__outline_atoms_next(a);
  if ((r = shape_coord(at, vx, true, *to, p->cur_x, x, error)) != GLAY_OK ||
      (r = shape_coord(at, vy, false, *to, p->cur_y, y, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* shape(): `from <position>`, then its commands (CSS Shapes 1, 3.1.1), as the path data commands they are. */
static GLAY_Result shape_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAY_OutlineAtoms a;
  GLAY_Result r = GLAY_OK;
  bool started = false;
  glay__outline_atoms_start(&a, fn->children, fn->child_count);
  while ((v = glay__outline_atoms_next(&a)) && r == GLAY_OK) {
    double x, y;
    bool to;
    if (glay__outline_is_word(v, "nonzero") || glay__outline_is_word(v, "evenodd")) {
      continue;
    }
    if (!started) {
      if (!glay__outline_is_word(v, "from")) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() without from", at->field);
      }
      if ((r = glay__outline_atoms_position(at, &a, &x, &y, error)) == GLAY_OK) {
        path_move(p, x, y);
        started = true;
      }
      continue;
    }
    if (glay__outline_is_word(v, "close")) {
      r = path_close(p, error);
    }
    else if (glay__outline_is_word(v, "move") || glay__outline_is_word(v, "line")) {
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) == GLAY_OK) {
        if (glay__outline_is_word(v, "move")) {
          path_move(p, x, y);
        }
        else {
          r = path_line(p, x, y, error);
        }
      }
    }
    else if (glay__outline_is_word(v, "hline") || glay__outline_is_word(v, "vline")) {
      bool h = glay__outline_is_word(v, "hline");
      const GMARK_CSS_Value * how = glay__outline_atoms_next(&a);
      if (!glay__outline_is_word(how, "to") && !glay__outline_is_word(how, "by")) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() line without to or by", at->field);
      }
      if ((r = shape_coord(at, glay__outline_atoms_next(&a), h, glay__outline_is_word(how, "to"), h ? p->cur_x : p->cur_y,
               h ? &x : &y, error)) == GLAY_OK) {
        r = h ? path_line(p, x, p->cur_y, error) : path_line(p, p->cur_x, y, error);
      }
    }
    else if (glay__outline_is_word(v, "curve") || glay__outline_is_word(v, "smooth")) {
      bool curve = glay__outline_is_word(v, "curve");
      double sx = p->cur_x, sy = p->cur_y, c[4];
      int nc = 0;
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) != GLAY_OK) {
        return r;
      }
      if (glay__outline_is_word(atoms_peek(&a), "with")) {
        (void)glay__outline_atoms_next(&a);
        if ((r = control_point(at, &a, to, sx, sy, x, y, &c[0], &c[1], error)) != GLAY_OK) {
          return r;
        }
        nc = 1;
        if (curve && is_token(atoms_peek(&a), '/')) {
          (void)glay__outline_atoms_next(&a);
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
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() curve without a control point", at->field);
      }
    }
    else if (glay__outline_is_word(v, "arc")) {
      const GMARK_CSS_Value * radii[2] = {NULL, NULL};
      int nrad = 0;
      bool sweep = false, large = false;
      double rot = 0, rx, ry;
      if ((r = end_point(at, &a, p, &to, &x, &y, error)) != GLAY_OK) {
        return r;
      }
      for (const GMARK_CSS_Value * w = atoms_peek(&a); w &&
          (glay__outline_is_word(w, "of") || glay__outline_is_word(w, "cw") || glay__outline_is_word(w, "ccw") ||
              glay__outline_is_word(w, "large") || glay__outline_is_word(w, "small") || glay__outline_is_word(w, "rotate"));
          w = atoms_peek(&a)) {
        (void)glay__outline_atoms_next(&a);
        if (glay__outline_is_word(w, "of")) {
          while (nrad < 2 && glay__outline_is_number(atoms_peek(&a))) {
            radii[nrad++] = glay__outline_atoms_next(&a);
          }
        }
        else if (glay__outline_is_word(w, "rotate")) {
          if ((r = glay__outline_degrees(glay__outline_atoms_next(&a), &rot, at->field, error)) != GLAY_OK) {
            return r;
          }
        }
        else {
          sweep = glay__outline_is_word(w, "cw") ? true : glay__outline_is_word(w, "ccw") ? false : sweep;
          large = glay__outline_is_word(w, "large") ? true : glay__outline_is_word(w, "small") ? false : large;
        }
      }
      if (nrad == 0) {
        return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() arc without its radii", at->field);
      }
      if (nrad == 1) {
        /* "If only one <length-percentage> is provided, both radiuses use the provided value ... resolved against the
           direction-agnostic size of the reference box." */
        if ((r = glay__outline_length(radii[0], glay__outline_hyp(at->rb.w, at->rb.h) / gmath_sqrt(2.0), at->zoom, &rx,
                 at->clamped, at->field, error)) != GLAY_OK) {
          return r;
        }
        ry = rx;
      }
      else if ((r = glay__outline_length(radii[0], at->rb.w, at->zoom, &rx, at->clamped, at->field, error)) != GLAY_OK ||
               (r = glay__outline_length(radii[1], at->rb.h, at->zoom, &ry, at->clamped, at->field, error)) != GLAY_OK) {
        return r;
      }
      r = path_svg_arc(p, rx, ry, rot, large, sweep, x, y, error);
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a shape() command layout does not know", at->field);
    }
  }
  if (r == GLAY_OK && !started) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed an empty shape()", at->field);
  }
  return r;
}

static GLAY_Result read_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  if (glay__outline_is_function(fn, "path")) {
    return path_shape(p, at, fn, error);
  }
  if (glay__outline_is_function(fn, "shape")) {
    return shape_shape(p, at, fn, error);
  }
  if (glay__outline_is_function(fn, "circle") || glay__outline_is_function(fn, "ellipse")) {
    return radial_shape(p, at, fn, glay__outline_is_function(fn, "circle"), error);
  }
  if (glay__outline_is_function(fn, "inset")) {
    return inset_shape(p, at, fn, error);
  }
  if (glay__outline_is_function(fn, "polygon")) {
    return polygon_shape(p, at, fn, error);
  }
  return fail(error, GLAY_ERR_INTERNAL, "markup computed a basic shape layout does not know", at->field);
}

/* What the functions above call ::GLAY_ERR_INTERNAL is a value that has no meaning here: a function, a count of radii or a command
   that the properties' grammars do not allow. The value is the caller's style, and no style ends a layout, so it is no shape. */
GLAY_Result glay__outline_basic_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error) {
  GLAY_Error found;
  GLAY_Result r;
  memset(&found, 0, sizeof found);
  r = read_shape(p, at, fn, &found);
  if (r == GLAY_ERR_INTERNAL) {
    const GLAY_Allocator * a = p->a;
    bool * clamped = p->clamped;
    const char * field = p->field;
    glay__outline_free(p);
    glay__outline_init(p, a, clamped, field);
    p->unreadable = true;
    return GLAY_OK;
  }
  if (r != GLAY_OK && error) {
    *error = found;
  }
  return r;
}
