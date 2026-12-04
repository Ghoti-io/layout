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
 * @file unit.h
 *
 * The unit layout computes in: integers of 1/64 CSS pixel in a signed 32-bit
 * value, saturating at the 32-bit range and saying so.
 *
 * A length is a ::GLAY_Unit, a struct and not a bare integer, so that a raw
 * `+` on two lengths does not compile; every operation that produces a length
 * is one of the functions here, and each saturates and ORs into a caller's
 * `clamped` flag when it had to. `tools/check-unit-ops.sh` fails when a source
 * file reaches into the value other than through them. The value of 64 is
 * assumed nowhere outside this file.
 *
 * The range is +/- (2^25 - 1/64) px, that is +/- INT32_MAX units; INT32_MIN is
 * never produced, so that negation cannot overflow. Rounding is stated at each
 * function: a specified length truncates toward zero, a content measure rounds
 * up, and the arithmetic between them names its mode.
 *
 * Nothing here calls libm; the conversions from a `double` are exact scalings
 * by a power of two and integer arithmetic.
 */

#ifndef GHOTI_IO_GLAY_UNIT_H
#define GHOTI_IO_GLAY_UNIT_H

#include <ghoti.io/layout/macros.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A length in 1/64 CSS pixel. Use the functions below; do not read `raw` elsewhere. */
typedef struct GLAY_Unit {
  int32_t raw; ///< Units of 1/64 px, never INT32_MIN.
} GLAY_Unit;

/** @brief Units per CSS pixel. */
#define GLAY_UNIT_PER_PX 64
/** @brief The largest length, 2^25 - 1/64 px. */
#define GLAY_UNIT_MAX_RAW INT32_MAX
/**
 * @brief Bits below a pixel that a `double` is snapped to before it is rounded to the unit.
 *
 * A computed length from a `double` computation carries error of a few ulps, far below
 * 2^-20 px in the range; snapping to 2^-20 first keeps a value that is mathematically a
 * multiple of 1/64 from being truncated a unit short or rounded a unit long.
 */
#define GLAY_UNIT_SNAP_BITS 20

/** @brief How a quotient is rounded to an integer. */
typedef enum GLAY_Round {
  GLAY_ROUND_ZERO = 0,  ///< Toward zero: a specified length, a percentage, the default.
  GLAY_ROUND_UP,        ///< Toward +infinity: a content measure.
  GLAY_ROUND_DOWN,      ///< Toward -infinity.
  GLAY_ROUND_NEAREST    ///< To the nearest, a half away from zero.
} GLAY_Round;

/** @cond INTERNAL */
#if defined(__GNUC__) || defined(__clang__)
#define GLAY_UNIT_INLINE static inline __attribute__((unused))
#else
#define GLAY_UNIT_INLINE static inline
#endif

/** Saturate an exact integer to the range, setting *clamped when it changed. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_saturate_(int64_t v, bool * clamped) {
  GLAY_Unit u;
  if (v > (int64_t)GLAY_UNIT_MAX_RAW) {
    if (clamped) *clamped = true;
    u.raw = GLAY_UNIT_MAX_RAW;
  }
  else if (v < -(int64_t)GLAY_UNIT_MAX_RAW) {
    if (clamped) *clamped = true;
    u.raw = -GLAY_UNIT_MAX_RAW;
  }
  else {
    u.raw = (int32_t)v;
  }
  return u;
}

/** Divide n by d (d > 0), rounding as asked. */
GLAY_UNIT_INLINE int64_t glay_unit_div_(int64_t n, int64_t d, GLAY_Round mode) {
  int64_t q = n / d;
  int64_t r = n % d;
  switch (mode) {
  case GLAY_ROUND_ZERO:
    break;
  case GLAY_ROUND_UP:
    if (r > 0) q++;
    break;
  case GLAY_ROUND_DOWN:
    if (r < 0) q--;
    break;
  case GLAY_ROUND_NEAREST: {
    int64_t a = r < 0 ? -r : r;
    if (a >= d - a) q += (n < 0 ? -1 : 1);
    break;
  }
  }
  return q;
}
/** @endcond */

/** @brief The zero length. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_zero(void) {
  GLAY_Unit u = {0};
  return u;
}

/** @brief The largest length. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_max(void) {
  GLAY_Unit u = {GLAY_UNIT_MAX_RAW};
  return u;
}

/** @brief The smallest length, the negative of the largest. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_min(void) {
  GLAY_Unit u = {-GLAY_UNIT_MAX_RAW};
  return u;
}

/** @brief A length from a count of 1/64 px, saturated. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_from_raw(int64_t raw, bool * clamped) {
  return glay_unit_saturate_(raw, clamped);
}

/** @brief The count of 1/64 px; for comparing recorded integers, never for arithmetic. */
GLAY_UNIT_INLINE int32_t glay_unit_to_raw(GLAY_Unit u) {
  return u.raw;
}

/** @brief A whole number of pixels, saturated. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_from_px_int(int32_t px, bool * clamped) {
  return glay_unit_saturate_((int64_t)px * GLAY_UNIT_PER_PX, clamped);
}

/** @brief The length as a `double` of pixels; exact, since a multiple of 1/64 is representable. */
GLAY_UNIT_INLINE double glay_unit_to_px(GLAY_Unit u) {
  return (double)u.raw / (double)GLAY_UNIT_PER_PX;
}

/** @brief -1, 0 or 1 as `a` is less than, equal to or greater than `b`. */
GLAY_UNIT_INLINE int glay_unit_cmp(GLAY_Unit a, GLAY_Unit b) {
  return (a.raw > b.raw) - (a.raw < b.raw);
}

/** @brief The larger of two lengths. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_max_of(GLAY_Unit a, GLAY_Unit b) {
  return a.raw >= b.raw ? a : b;
}

/** @brief The smaller of two lengths. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_min_of(GLAY_Unit a, GLAY_Unit b) {
  return a.raw <= b.raw ? a : b;
}

/** @brief Saturating sum; sets *clamped if the exact sum was out of range. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_add(GLAY_Unit a, GLAY_Unit b, bool * clamped) {
  return glay_unit_saturate_((int64_t)a.raw + (int64_t)b.raw, clamped);
}

/** @brief Saturating difference; sets *clamped if the exact difference was out of range. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_sub(GLAY_Unit a, GLAY_Unit b, bool * clamped) {
  return glay_unit_saturate_((int64_t)a.raw - (int64_t)b.raw, clamped);
}

/** @brief The negative; always exact, since the range is symmetric. */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_neg(GLAY_Unit a) {
  GLAY_Unit u = {-a.raw};
  return u;
}

/**
 * @brief `a * b / c` in a 64-bit intermediate, rounded once as asked, saturated once.
 *
 * For a percentage (`b`/`c` its numerator and denominator), an aspect ratio, a flex or
 * grid share. `b` and `c` are 32-bit so that the product cannot overflow the
 * intermediate. `c == 0` saturates to the sign of `a * b` (zero if that is zero) and
 * sets *clamped, since CSS leaves a division by zero to the value's own rule and a
 * result must still be deterministic.
 */
GLAY_UNIT_INLINE GLAY_Unit glay_unit_mul_div(GLAY_Unit a, int32_t b, int32_t c, GLAY_Round mode, bool * clamped) {
  int64_t n = (int64_t)a.raw * (int64_t)b;
  int64_t d = (int64_t)c;
  if (d == 0) {
    if (n == 0) return glay_unit_zero();
    if (clamped) *clamped = true;
    return n > 0 ? glay_unit_max() : glay_unit_min();
  }
  if (d < 0) {
    n = -n;
    d = -d;
  }
  return glay_unit_saturate_(glay_unit_div_(n, d, mode), clamped);
}

/**
 * @brief A computed length in px (a `double`) to a length, as a specified length is.
 *
 * The value is snapped to 2^-20 px (nearest, a half away from zero), then truncated
 * toward zero to 1/64 px, then saturated. An infinity saturates and sets *clamped.
 *
 * @return false, with *out untouched, for NaN; true otherwise.
 */
GLAY_UNIT_INLINE bool glay_unit_from_px(double v, GLAY_Unit * out, bool * clamped) {
  const double scale = (double)((int64_t)1 << GLAY_UNIT_SNAP_BITS);
  double s;
  int64_t t;
  if (v != v) return false;
  s = v * scale;
  if (s >= 4611686018427387904.0) { // 2^62: far past the range, and the cast below would be undefined
    if (clamped) *clamped = true;
    *out = glay_unit_max();
    return true;
  }
  if (s <= -4611686018427387904.0) {
    if (clamped) *clamped = true;
    *out = glay_unit_min();
    return true;
  }
  t = (int64_t)s; // truncation toward zero, exact
  {
    double frac = s - (double)t; // exact: both have the same exponent range
    if (frac >= 0.5) t++;
    else if (frac <= -0.5) t--;
  }
  *out = glay_unit_saturate_(glay_unit_div_(t, (int64_t)1 << (GLAY_UNIT_SNAP_BITS - 6), GLAY_ROUND_ZERO), clamped);
  return true;
}

/**
 * @brief A content measure in px (a `double`) to a length, as a measure of content is.
 *
 * Snapped to 2^-20 px as above, then rounded **up** to 1/64 px, then saturated, so that a
 * box sized to its text is never narrower than the text's exact advances.
 *
 * @return false, with *out untouched, for NaN; true otherwise.
 */
GLAY_UNIT_INLINE bool glay_unit_from_measure(double v, GLAY_Unit * out, bool * clamped) {
  const double scale = (double)((int64_t)1 << GLAY_UNIT_SNAP_BITS);
  double s;
  int64_t t;
  if (v != v) return false;
  s = v * scale;
  if (s >= 4611686018427387904.0) {
    if (clamped) *clamped = true;
    *out = glay_unit_max();
    return true;
  }
  if (s <= -4611686018427387904.0) {
    if (clamped) *clamped = true;
    *out = glay_unit_min();
    return true;
  }
  t = (int64_t)s;
  {
    double frac = s - (double)t;
    if (frac >= 0.5) t++;
    else if (frac <= -0.5) t--;
  }
  *out = glay_unit_saturate_(glay_unit_div_(t, (int64_t)1 << (GLAY_UNIT_SNAP_BITS - 6), GLAY_ROUND_UP), clamped);
  return true;
}

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_UNIT_H
