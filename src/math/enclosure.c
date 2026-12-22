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

#include <ghoti.io/layout/macros.h>

#include "enclosure_internal.h"
#include "font_internal.h"

#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <string.h>

#define SIDES (GLAY_MATH_NOTATION_LEFT | GLAY_MATH_NOTATION_RIGHT | GLAY_MATH_NOTATION_TOP | GLAY_MATH_NOTATION_BOTTOM)

/* ---- names ---- */

/* An arrow: the end that has a head, of the four sides as -1, 0 and 1 to the right and up, and whether the other has one too. */
static const struct {
  const char * name;
  signed char right, up;
  bool both;
} arrows[GLAY_MATH_ARROWS] = {
    {"uparrow", 0, 1, false},
    {"rightarrow", 1, 0, false},
    {"downarrow", 0, -1, false},
    {"leftarrow", -1, 0, false},
    {"northwestarrow", -1, 1, false},
    {"southwestarrow", -1, -1, false},
    {"southeastarrow", 1, -1, false},
    {"northeastarrow", 1, 1, false},
    {"updownarrow", 0, 1, true},
    {"leftrightarrow", 1, 0, true},
    {"northwestsoutheastarrow", 1, -1, true},
    {"northeastsouthwestarrow", 1, 1, true},
};

static const struct {
  const char * name;
  GLAY_MathNotations notations;
} names[] = {
    {"box", SIDES},
    {"actuarial", GLAY_MATH_NOTATION_TOP | GLAY_MATH_NOTATION_RIGHT}, /* "A similar result can be achieved with the value top right" */
    {"madruwb", GLAY_MATH_NOTATION_RIGHT | GLAY_MATH_NOTATION_BOTTOM},
    {"left", GLAY_MATH_NOTATION_LEFT},
    {"right", GLAY_MATH_NOTATION_RIGHT},
    {"top", GLAY_MATH_NOTATION_TOP},
    {"bottom", GLAY_MATH_NOTATION_BOTTOM},
    {"roundedbox", GLAY_MATH_NOTATION_ROUNDEDBOX},
    {"circle", GLAY_MATH_NOTATION_CIRCLE},
    {"phasorangle", GLAY_MATH_NOTATION_PHASORANGLE},
    {"updiagonalstrike", GLAY_MATH_NOTATION_UPDIAGONALSTRIKE},
    {"downdiagonalstrike", GLAY_MATH_NOTATION_DOWNDIAGONALSTRIKE},
    {"verticalstrike", GLAY_MATH_NOTATION_VERTICALSTRIKE},
    {"horizontalstrike", GLAY_MATH_NOTATION_HORIZONTALSTRIKE},
    {"longdiv", GLAY_MATH_NOTATION_LONGDIV},
    {"radical", GLAY_MATH_NOTATION_RADICAL},
};

static bool white(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/* Whether the `length` bytes at `s` are `name`, which is in lower case. */
static bool is(const char * s, size_t length, const char * name) {
  size_t i = 0;
  for (; i < length && name[i]; i++) {
    const char c = s[i] >= 'A' && s[i] <= 'Z' ? (char)(s[i] - 'A' + 'a') : s[i];
    if (c != name[i]) {
      return false;
    }
  }
  return i == length && !name[i];
}

GLAY_MathNotations glay__math_notations(const char * value, size_t length) {
  GLAY_MathNotations out = 0;
  for (size_t i = 0; i < length;) {
    size_t end = i;
    if (white(value[i])) {
      i++;
      continue;
    }
    while (end < length && !white(value[end])) {
      end++;
    }
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++) {
      if (is(value + i, end - i, names[k].name)) {
        out |= names[k].notations;
      }
    }
    for (size_t k = 0; k < GLAY_MATH_ARROWS; k++) {
      if (is(value + i, end - i, arrows[k].name)) {
        out |= (GLAY_MathNotations)1 << (GLAY_MATH_NOTATION_ARROWS_SHIFT + k);
      }
    }
    i = end;
  }
  return out;
}

/* ---- strokes ---- */

/* The strokes as they are made. Everything is a raw length in 64 bits, where no sum of a few can overflow. */
typedef struct Making {
  GLAY_MathStroke * out;
  size_t count;
  int64_t left, right, over, under; /* the edges of what is held: `right` from the line-left edge too, `under` a rise */
  bool * clamped;
} Making;

static int64_t raw(GLAY_Unit u) {
  return glay_unit_to_raw(u);
}

static int64_t larger(int64_t a, int64_t b) {
  return a > b ? a : b;
}

static int64_t smaller(int64_t a, int64_t b) {
  return a < b ? a : b;
}

/* Half of `v`, towards the line-left and the line-under side. */
static int64_t half(int64_t v) {
  return v >= 0 ? v / 2 : -((1 - v) / 2);
}

static GLAY_MathStroke * stroke(Making * m, GLAY_MathStrokeKind kind) {
  GLAY_MathStroke * s = &m->out[m->count++];
  memset(s, 0, sizeof *s);
  s->kind = kind;
  return s;
}

/* The rectangle between the edges; a bar with no area is none. */
static GLAY_MathStroke * rect(Making * m, GLAY_MathStrokeKind kind, int64_t left, int64_t over, int64_t right, int64_t under) {
  GLAY_MathStroke * s;
  if (right <= left || over <= under) {
    return NULL;
  }
  s = stroke(m, kind);
  s->x = glay_unit_from_raw(left, m->clamped);
  s->rise = glay_unit_from_raw(over, m->clamped);
  s->inline_size = glay_unit_from_raw(right - left, m->clamped);
  s->block_size = glay_unit_from_raw(over - under, m->clamped);
  return s;
}

static void upright(GLAY_MathStroke * bar) {
  if (bar) {
    bar->upright = true;
  }
}

/* There is room for the rectangle. */
static void hold(Making * m, int64_t left, int64_t over, int64_t right, int64_t under) {
  m->left = smaller(m->left, left);
  m->over = larger(m->over, over);
  m->right = larger(m->right, right);
  m->under = smaller(m->under, under);
}

static void line(Making * m, int64_t x, int64_t rise, int64_t x1, int64_t rise1) {
  GLAY_MathStroke * s;
  if (x == x1 && rise == rise1) {
    return;
  }
  s = stroke(m, GLAY_MATH_STROKE_LINE);
  s->x = glay_unit_from_raw(x, m->clamped);
  s->rise = glay_unit_from_raw(rise, m->clamped);
  s->x1 = glay_unit_from_raw(x1, m->clamped);
  s->rise1 = glay_unit_from_raw(rise1, m->clamped);
}

/* The two strokes of the head at (x, rise) of an arrow that comes from (from_x, from_rise): each at 30 degrees to it, and as
   long as `pad` or half the arrow, the shorter. */
static void head(Making * m, int64_t x, int64_t rise, int64_t from_x, int64_t from_rise, int64_t pad) {
  const double dx = (double)(from_x - x), dy = (double)(from_rise - rise), length = gmath_hypot(dx, dy);
  const double cosine = gmath_sqrt(3) / 2, sine = 0.5;
  double reach = (double)pad;
  if (!(length > 0)) {
    return;
  }
  if (reach > length / 2) {
    reach = length / 2;
  }
  for (int side = -1; side <= 1; side += 2) {
    const double ax = (dx * cosine - side * dy * sine) / length * reach, ay = (dy * cosine + side * dx * sine) / length * reach;
    line(m, x, rise, x + raw(glay__math_px(ax * GLAY_UNIT_LEAST_PX, m->clamped)),
        rise + raw(glay__math_px(ay * GLAY_UNIT_LEAST_PX, m->clamped)));
  }
}

/* The four sides of one box, each of the length of its side. The box itself is one stroke, and where two sides meet the
   corner is one side's, so that nothing is painted twice in a color that is not opaque. */
static void sides(Making * m, GLAY_MathNotations n, int64_t width, int64_t a, int64_t d, int64_t pi, int64_t pb, int64_t t) {
  const int64_t left = -pi - t, right = width + pi + t, over = a + pb + t, under = -d - pb - t;
  const int64_t top = n & GLAY_MATH_NOTATION_TOP ? over - t : over, bottom = n & GLAY_MATH_NOTATION_BOTTOM ? under + t : under;
  if ((n & SIDES) == SIDES) {
    (void)rect(m, GLAY_MATH_STROKE_ROUND, left, over, right, under);
    hold(m, left, over, right, under);
    return;
  }
  if (n & GLAY_MATH_NOTATION_TOP) {
    (void)rect(m, GLAY_MATH_STROKE_BAR, left, over, right, over - t);
    hold(m, left, over, right, over - t);
  }
  if (n & GLAY_MATH_NOTATION_BOTTOM) {
    (void)rect(m, GLAY_MATH_STROKE_BAR, left, under + t, right, under);
    hold(m, left, under + t, right, under);
  }
  if (n & GLAY_MATH_NOTATION_LEFT) {
    upright(rect(m, GLAY_MATH_STROKE_BAR, left, top, left + t, bottom));
    hold(m, left, over, left + t, under);
  }
  if (n & GLAY_MATH_NOTATION_RIGHT) {
    upright(rect(m, GLAY_MATH_STROKE_BAR, right - t, top, right, bottom));
    hold(m, right - t, over, right, under);
  }
}

/* `v` times the square root of 2, up. */
static int64_t root2(int64_t v) {
  const int64_t million = 1000000, sum = v * 1414214; /* the root is 1.41421356...; v is under 2^34 */
  return (sum + million - 1) / million;
}

/* The ellipse whose inside goes through the corners of the contents, or is the padding from their sides where that is more. */
static void circle(Making * m, int64_t width, int64_t a, int64_t d, int64_t pi, int64_t pb, int64_t t) {
  const int64_t w = larger(root2(width), width + 2 * pi) + 2 * t, h = larger(root2(a + d), a + d + 2 * pb) + 2 * t;
  const int64_t left = half(width - w), over = half(a - d + h);
  GLAY_MathStroke * s = rect(m, GLAY_MATH_STROKE_ROUND, left, over, left + w, over - h);
  if (s) {
    s->radius_inline = glay_unit_from_raw((w + 1) / 2, m->clamped);
    s->radius_block = glay_unit_from_raw((h + 1) / 2, m->clamped);
  }
  hold(m, left, over, left + w, over - h);
}

/* The rounded box, whose inner corners are quarters of the ellipse about the corner of the contents that the paddings give. */
static void rounded(Making * m, int64_t width, int64_t a, int64_t d, int64_t pi, int64_t pb, int64_t t) {
  const int64_t left = -pi - t, right = width + pi + t, over = a + pb + t, under = -d - pb - t;
  GLAY_MathStroke * s = rect(m, GLAY_MATH_STROKE_ROUND, left, over, right, under);
  if (s) {
    s->radius_inline = glay_unit_from_raw(pi + t, m->clamped);
    s->radius_block = glay_unit_from_raw(pb + t, m->clamped);
  }
  hold(m, left, over, right, under);
}

/* The angle: a line under the contents from its corner, which is `pi` and the stroke before them, and one from there to
   their line-over side. */
static void phasor(Making * m, int64_t width, int64_t a, int64_t d, int64_t pi, int64_t pb, int64_t t, bool rtl) {
  const int64_t under = -d - pb - t, run = pi + t;
  const int64_t left = rtl ? 0 : -run, right = rtl ? width + run : width;
  const int64_t foot = rtl ? right - half(t) : left + half(t), top = rtl ? width + half(t) : -half(t);
  (void)rect(m, GLAY_MATH_STROKE_BAR, left, under + t, right, under);
  line(m, foot, under + half(t), top, a - half(t));
  hold(m, left, a, right, under);
}

size_t glay__math_enclosure(const GLAY_MathEnclosing * e, GLAY_MathNotations notations, GLAY_MathStroke * out, GLAY_MathRoom * room,
    bool * clamped) {
  const int64_t width = larger(raw(e->inline_size), 0), t = raw(e->thickness);
  const int64_t pi = larger(raw(e->pad_inline), 0), pb = larger(raw(e->pad_block), 0);
  int64_t a = raw(e->ascent), d = raw(e->descent);
  Making m;
  memset(&m, 0, sizeof m);
  memset(room, 0, sizeof *room);
  if (t <= 0) {
    return 0;
  }
  if (a + d < 0) {
    d = -a; /* (a margin can make contents of less than no height) */
  }
  m.out = out;
  m.clamped = clamped;
  m.right = width;
  m.over = a;
  m.under = -d;
  if (notations & SIDES) {
    sides(&m, notations, width, a, d, pi, pb, t);
  }
  if (notations & GLAY_MATH_NOTATION_ROUNDEDBOX) {
    rounded(&m, width, a, d, pi, pb, t);
  }
  if (notations & GLAY_MATH_NOTATION_CIRCLE) {
    circle(&m, width, a, d, pi, pb, t);
  }
  if (notations & GLAY_MATH_NOTATION_PHASORANGLE) {
    phasor(&m, width, a, d, pi, pb, t, e->rtl);
  }
  if (notations & GLAY_MATH_NOTATION_UPDIAGONALSTRIKE) {
    line(&m, 0, -d, width, a);
  }
  if (notations & GLAY_MATH_NOTATION_DOWNDIAGONALSTRIKE) {
    line(&m, 0, a, width, -d);
  }
  if ((notations & GLAY_MATH_NOTATION_VERTICALSTRIKE) && a + d > 0) {
    upright(rect(&m, GLAY_MATH_STROKE_BAR, half(width - t), a, half(width - t) + t, -d));
  }
  if ((notations & GLAY_MATH_NOTATION_HORIZONTALSTRIKE) && width > 0) {
    (void)rect(&m, GLAY_MATH_STROKE_BAR, 0, half(a - d + t), width, half(a - d + t) - t);
  }
  for (size_t k = 0; k < GLAY_MATH_ARROWS; k++) {
    if (notations & ((GLAY_MathNotations)1 << (GLAY_MATH_NOTATION_ARROWS_SHIFT + k))) {
      /* From one side of the contents to the other through their middle, or from corner to corner. */
      const int64_t x1 = arrows[k].right > 0 ? width : arrows[k].right < 0 ? 0 : half(width), x0 = width - x1;
      const int64_t y1 = arrows[k].up > 0 ? a : arrows[k].up < 0 ? -d : half(a - d), y0 = a - d - y1;
      const int64_t bx = arrows[k].right ? x0 : x1, by = arrows[k].up ? y0 : y1;
      line(&m, bx, by, x1, y1);
      head(&m, x1, y1, bx, by, pi);
      if (arrows[k].both) {
        head(&m, bx, by, x1, y1, pi);
      }
    }
  }
  room->left = glay_unit_from_raw(-m.left, clamped);
  room->right = glay_unit_from_raw(m.right - width, clamped);
  room->over = glay_unit_from_raw(m.over - a, clamped);
  room->under = glay_unit_from_raw(-d - m.under, clamped);
  return m.count;
}
