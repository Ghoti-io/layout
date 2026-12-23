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
 * Long division (longdiv_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "longdiv_internal.h"

GLAY_MathDivisionStyle glay__math_division_style(const char * value, size_t length) {
  static const char * const names[] = {"lefttop", "stackedrightright", "mediumstackedrightright", "shortstackedrightright", "righttop",
      "left/\\right", "left)(right", ":right=right", "stackedleftleft", "stackedleftlinetop"};
  const size_t i = glay__math_named(value, length, names, sizeof names / sizeof names[0]);
  return i < sizeof names / sizeof names[0] ? (GLAY_MathDivisionStyle)i : GLAY_MATH_DIVISION_LEFT_TOP;
}

bool glay__math_division_over(GLAY_MathDivisionStyle style) {
  return style == GLAY_MATH_DIVISION_LEFT_TOP || style == GLAY_MATH_DIVISION_RIGHT_TOP || style == GLAY_MATH_DIVISION_STACKED_LEFT_LINE_TOP;
}

void glay__math_division_signs(GLAY_MathDivisionStyle style, uint32_t out[2]) {
  out[0] = out[1] = 0;
  switch (style) {
  case GLAY_MATH_DIVISION_LEFT_TOP: out[0] = 0x27CC; break; /* LONG DIVISION */
  case GLAY_MATH_DIVISION_LEFT_SLASH_RIGHT:
    out[0] = '/';
    out[1] = '\\';
    break;
  case GLAY_MATH_DIVISION_LEFT_PARENTHESIS_RIGHT:
    out[0] = ')';
    out[1] = '(';
    break;
  case GLAY_MATH_DIVISION_COLON_RIGHT_RIGHT:
    out[0] = ':';
    out[1] = '=';
    break;
  default: break;
  }
}

/* Put `p` at `*at`, on the baseline `y`, and go past it. */
static void next(GLAY_MathDivision * d, GLAY_MathDivisionPiece * p, GLAY_Unit y, GLAY_Unit * at, bool * clamped) {
  *at = glay_unit_add(*at, p->before, clamped);
  p->x = *at;
  p->y = y;
  *at = glay_unit_add(glay_unit_add(*at, p->width, clamped), p->after, clamped);
  d->from = glay_unit_min_of(d->from, glay_unit_sub(y, p->over, clamped));
  d->to = glay_unit_max_of(d->to, glay_unit_add(y, p->under, clamped));
}

static void bar(GLAY_MathDivision * d, GLAY_Unit x, GLAY_Unit y, GLAY_Unit width, GLAY_Unit height, bool upright) {
  if (glay_unit_cmp(width, glay_unit_zero()) > 0 && glay_unit_cmp(height, glay_unit_zero()) > 0) {
    d->bars[d->bar_count++] = (GLAY_MathDivisionBar){x, y, width, height, upright};
  }
}

/* The divisor beside an upright rule, on the baseline of the dividend, with a rule under it and in most the result under that. `right`:
   they are right of the stack. */
static void beside(GLAY_MathDivision * d, bool right, bool * clamped) {
  const GLAY_Unit zero = glay_unit_zero(), t = d->thickness;
  const bool over = glay__math_division_over(d->style);
  const GLAY_Unit inner = over ? d->divisor.width : glay_unit_max_of(d->divisor.width, d->result.width);
  const GLAY_Unit room = glay_unit_add(d->pad, inner, clamped); /* with the padding between it and the rule */
  const GLAY_Unit under = glay_unit_add(glay_unit_add(d->baseline, d->divisor.under, clamped), d->gap_over, clamped);
  GLAY_Unit upright, at, start, end;
  if (right) {
    upright = glay_unit_add(d->width, d->pad, clamped);
    at = glay_unit_add(glay_unit_add(upright, t, clamped), d->pad, clamped);
    d->x = zero;
    d->whole = glay_unit_add(at, inner, clamped);
  }
  else {
    upright = room;
    d->x = glay_unit_add(glay_unit_add(upright, t, clamped), d->pad, clamped);
    d->whole = glay_unit_add(d->x, d->width, clamped);
    at = glay_unit_sub(inner, d->divisor.width, clamped); /* each at the rule */
  }
  next(d, &d->divisor, d->baseline, &at, clamped);
  end = glay_unit_add(under, t, clamped);
  if (!over) {
    const GLAY_Unit y = glay_unit_add(glay_unit_add(end, d->gap_under, clamped), d->result.over, clamped);
    at = right ? d->divisor.x : glay_unit_sub(inner, d->result.width, clamped);
    if (glay_unit_cmp(d->result.width, zero) > 0) {
      next(d, &d->result, y, &at, clamped);
      if (d->style != GLAY_MATH_DIVISION_SHORT_STACKED_RIGHT_RIGHT) {
        end = glay_unit_add(y, d->result.under, clamped);
      }
    }
  }
  d->to = glay_unit_max_of(d->to, end);
  start = over ? d->rule : glay_unit_min_of(d->top, glay_unit_sub(d->baseline, d->divisor.over, clamped));
  if (d->style == GLAY_MATH_DIVISION_STACKED_RIGHT_RIGHT || d->style == GLAY_MATH_DIVISION_STACKED_LEFT_LEFT) {
    start = glay_unit_min_of(start, zero);
    end = glay_unit_max_of(end, d->height); /* "the whole stack" */
  }
  if (over) {
    const GLAY_Unit from = right ? d->x : upright;
    bar(d, from, d->rule, glay_unit_sub(d->whole, from, clamped), t, false);
  }
  bar(d, upright, start, t, glay_unit_sub(end, start, clamped), true);
  bar(d, right ? glay_unit_add(upright, t, clamped) : zero, under, room, t, false);
}

void glay__math_division_place(GLAY_MathDivision * d, bool * clamped) {
  GLAY_Unit at = glay_unit_zero();
  d->from = at;
  d->to = d->height;
  d->bar_count = 0;
  switch (d->style) {
  case GLAY_MATH_DIVISION_LEFT_TOP:
    next(d, &d->divisor, d->baseline, &at, clamped);
    next(d, &d->signs[0], glay_unit_add(d->rule, d->signs[0].over, clamped), &at, clamped);
    d->x = at;
    d->whole = glay_unit_add(at, d->width, clamped);
    bar(d, at, d->rule, d->width, d->thickness, false);
    break;
  case GLAY_MATH_DIVISION_LEFT_SLASH_RIGHT:
  case GLAY_MATH_DIVISION_LEFT_PARENTHESIS_RIGHT:
  case GLAY_MATH_DIVISION_COLON_RIGHT_RIGHT: {
    const bool left = d->style != GLAY_MATH_DIVISION_COLON_RIGHT_RIGHT;
    if (left) {
      next(d, &d->divisor, d->baseline, &at, clamped);
      next(d, &d->signs[0], d->baseline, &at, clamped);
    }
    d->x = at;
    at = glay_unit_add(at, d->width, clamped);
    if (!left) {
      next(d, &d->signs[0], d->baseline, &at, clamped);
      next(d, &d->divisor, d->baseline, &at, clamped);
    }
    next(d, &d->signs[1], d->baseline, &at, clamped);
    next(d, &d->result, d->baseline, &at, clamped);
    d->whole = at;
    break;
  }
  case GLAY_MATH_DIVISION_STACKED_LEFT_LEFT:
  case GLAY_MATH_DIVISION_STACKED_LEFT_LINE_TOP: beside(d, false, clamped); break;
  default: beside(d, true, clamped); break;
  }
}
