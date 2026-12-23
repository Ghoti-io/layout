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
 * A computed length-percentage to a length (length.h). Every percentage is resolved by
 * `markup`; nothing here multiplies by one. A computed length is unscaled (CSS Viewport 1,
 * "The zoom property"): its used value is pre-multiplied by the element's effective zoom,
 * and a percentage is not.
 */

#include "length_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_math.h>

#include <math.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message) {
  glay__error_set(error, result, message, NULL);
  return result;
}

/* A calculation's lengths are unscaled and its percentages are of a scaled basis. Its value is resolved against the
   basis divided by the zoom, then multiplied by it: a computed calculation is a sum, product, comparison or stepping of
   lengths whose result is a length, which scales with every length in it, so the product is the calculation of the
   zoomed lengths and the basis itself. What a division leaves inexact is under the 2^-20 px a computed length is
   snapped to (glay_unit_from_px()). */
static GLAY_Result resolve_math(const GMARK_CSS_Value * value, const GLAY_Unit * basis, double zoom, double * out,
    GLAY_LengthKind * kind, GLAY_Error * error) {
  GMARK_CSS_Math_Env env;
  double px = 0.0;
  bool resolved = false;
  GMARK_CSS_Status status;
  memset(&env, 0, sizeof env);
  if (basis) {
    env.has_percent_basis = true;
    env.percent_basis = glay_unit_to_px(*basis) / zoom; // exact before the division: a multiple of 1/64 is a double
  }
  status = gmark_css_math_resolve(value->math, &env, NULL, &px, &resolved);
  if (status == GMARK_CSS_E_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory resolving a calculation");
  }
  if (status != GMARK_CSS_OK) {
    return fail(error, GLAY_ERR_INTERNAL, "markup refused to resolve a computed calculation");
  }
  if (!resolved) {
    if (!basis && (value->flags & GMARK_CSS_VFLAG_MATH_PERCENT) != 0) {
      *kind = GLAY_LENGTH_NEEDS_BASIS;
      return GLAY_OK;
    }
    return fail(error, GLAY_ERR_INTERNAL, "A computed calculation holds a term only the cascade could resolve");
  }
  // Values 4, 10.12: a top-level calculation is range-checked where it is used (NaN is 0, an infinity the nearer bound).
  px = gmark_css_math_clamp(px, value->range_lo, value->range_hi);
  *out = px * zoom;
  *kind = GLAY_LENGTH_RESOLVED;
  return GLAY_OK;
}

GLAY_Result glay__length_px(const GMARK_CSS_Value * value, const GLAY_Unit * basis, double zoom, double * out,
    GLAY_LengthKind * kind, GLAY_Error * error) {
  if (!value || !out || !kind) {
    return fail(error, GLAY_ERR_INVALID, "glay_length_resolve needs a value, an output and a kind");
  }
  if (!(zoom > 0) || !__builtin_isfinite(zoom)) {
    return fail(error, GLAY_ERR_INVALID, "glay_length_resolve needs a positive finite zoom");
  }
  if (value->math) {
    return resolve_math(value, basis, zoom, out, kind, error);
  }
  switch (value->kind) {
  case GMARK_CSS_VAL_ZERO:
    *out = 0;
    *kind = GLAY_LENGTH_RESOLVED;
    return GLAY_OK;
  case GMARK_CSS_VAL_DIMENSION:
    if (value->unit != GMARK_CSS_UNIT_PX) {
      return fail(error, GLAY_ERR_INTERNAL, "A computed length is not in px");
    }
    *out = value->number * zoom;
    *kind = GLAY_LENGTH_RESOLVED;
    return GLAY_OK;
  case GMARK_CSS_VAL_PERCENTAGE:
    if (!basis) {
      *kind = GLAY_LENGTH_NEEDS_BASIS;
      return GLAY_OK;
    }
    if (!gmark_css_percentage_resolve(value, glay_unit_to_px(*basis), out)) {
      return fail(error, GLAY_ERR_INTERNAL, "markup refused to resolve a computed percentage");
    }
    *kind = GLAY_LENGTH_RESOLVED;
    return GLAY_OK;
  default:
    *kind = GLAY_LENGTH_NOT_LENGTH;
    return GLAY_OK;
  }
}

GLAY_Result glay_length_resolve(const GMARK_CSS_Value * value, const GLAY_Unit * basis, double zoom, GLAY_Unit * out,
    GLAY_LengthKind * kind, bool * clamped, GLAY_Error * error) {
  double px = 0;
  GLAY_LengthKind is = GLAY_LENGTH_NOT_LENGTH;
  GLAY_Unit u;
  GLAY_Result r;
  if (!value || !out || !kind) {
    return fail(error, GLAY_ERR_INVALID, "glay_length_resolve needs a value, an output and a kind");
  }
  if ((r = glay__length_px(value, basis, zoom, &px, &is, error)) != GLAY_OK) {
    return r;
  }
  if (is == GLAY_LENGTH_RESOLVED) {
    if (!glay_unit_from_px(px, &u, clamped)) {
      return fail(error, GLAY_ERR_INTERNAL, "A computed length is NaN");
    }
    *out = u;
  }
  *kind = is;
  return GLAY_OK;
}
