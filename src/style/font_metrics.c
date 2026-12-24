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
 * markup's font-metric callbacks answered from the caller's fonts (font_metrics.h).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/math.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/layout/font_metrics.h>

#include "fonts_internal.h"

#include <stdint.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

struct GLAY_FontMetrics {
  const GLAY_Allocator * a;
  GLAY_FontCache cache;
  double dpr; /* device pixels per CSS px, of the environment last filled */
  GLAY_Error failure; /* the first failure inside a callback; result GLAY_OK: none */
};

static void note_failure(GLAY_FontMetrics * m, const GLAY_Error * e) {
  if (m->failure.result == GLAY_OK) {
    m->failure = *e;
    if (m->failure.result == GLAY_OK) {
      m->failure.result = GLAY_ERR_INTERNAL;
    }
  }
}

/* The faces of the query's font, or NULL: no family, no face, or a failure (kept). */
static const GLAY_FontEntry * faces_of(GLAY_FontMetrics * m, const GMARK_CSS_Font_Query * q) {
  GLAY_FontKey key;
  const GLAY_FontEntry * out = NULL;
  GLAY_Error e;
  glay__error_set(&e, GLAY_OK, NULL, NULL);
  if (!q->family) {
    return NULL; /* the root's font while the root is being computed: nothing to match */
  }
  memset(&key, 0, sizeof key);
  key.family = q->family;
  key.has_weight = true;
  key.weight = q->weight;
  key.has_width = true;
  key.width = q->width_percent;
  /* As inline layout asks for the faces text is set in (inline.c): `italic`, and `oblique` with its angle where it
     has one (without, the table's to choose); `left` and `right` are not slants a face is matched by. */
  if (q->style == GMARK_CSS_FONT_STYLE_ITALIC) {
    key.slant = GFNT_SLANT_ITALIC;
    key.italic_not_oblique = q->oblique_only;
  }
  else if (q->style == GMARK_CSS_FONT_STYLE_OBLIQUE) {
    key.slant = GFNT_SLANT_OBLIQUE;
    key.oblique_angle_set = q->has_oblique_angle;
    key.oblique_angle = q->has_oblique_angle ? q->oblique_degrees : 0.0;
  }
  if (glay__font_cache_find(&m->cache, &key, &out, &e) != GLAY_OK) {
    note_failure(m, &e);
    return NULL;
  }
  return out;
}

static const GFNT_Variation * variation_of(const GLAY_FontEntry * f, size_t i) {
  return f->match.variations ? f->match.variations[i] : NULL;
}

/* The size face `face` is set at under the query's `font-size-adjust`, over the font size. The units read a font as it is used
   (CSS Values 4), and the property changes the used size and not the computed one (CSS Fonts 5). False: a failure (kept), or no
   such size. */
static bool factor_of(GLAY_FontMetrics * m, const GLAY_FontEntry * f, const GMARK_CSS_Font_Query * q, size_t face, double * factor) {
  GLAY_Error e;
  bool found = false;
  glay__error_set(&e, GLAY_OK, NULL, NULL);
  if (glay__face_factor(f, face, q->size_adjust, &found, factor, &e) != GLAY_OK) {
    note_failure(m, &e);
    return false;
  }
  return found;
}

/* The first available font's x-height or cap height (glay__font_height()), in the ems of the font size; `*found` false: it has
   none. False: a failure (kept). */
static bool face_height(GLAY_FontMetrics * m, const GLAY_FontEntry * f, const GMARK_CSS_Font_Query * q, bool cap, bool * found,
    double * em) {
  GLAY_Error e;
  double factor = 1.0;
  glay__error_set(&e, GLAY_OK, NULL, NULL);
  if (glay__font_height(f, cap, m->a, found, em, &e) != GLAY_OK) {
    note_failure(m, &e);
    return false;
  }
  if (*found) {
    if (!factor_of(m, f, q, f->first, &factor)) {
      return false;
    }
    *em *= factor;
  }
  return true;
}

/* The first listed face's advance of `cp` (glay__font_advance()), in the ems of the font size, or `assumed` where no face has one.
   False: a failure (kept). */
static bool advance_of(GLAY_FontMetrics * m, const GLAY_FontEntry * f, const GMARK_CSS_Font_Query * q, uint32_t cp, bool upright,
    double assumed, double * em) {
  GLAY_Error e;
  bool found = false;
  size_t face = 0;
  double factor = 1.0;
  glay__error_set(&e, GLAY_OK, NULL, NULL);
  if (glay__font_advance(f, cp, upright, m->a, &found, em, &face, &e) != GLAY_OK) {
    note_failure(m, &e);
    return false;
  }
  if (!found) {
    *em = assumed;
    return true;
  }
  if (!factor_of(m, f, q, face, &factor)) {
    return false;
  }
  *em *= factor;
  return true;
}

/* The lines' metrics of the query's font, on whole device pixels as text in the face has them (glay__font_line()). */
static bool line_of(GLAY_FontMetrics * m, const GLAY_FontEntry * f, const GMARK_CSS_Font_Query * q, GLAY_FontLine * out) {
  double factor = 1.0;
  if (!f->match.count) {
    *out = glay__font_line(f, q->size_px, m->dpr);
    return true;
  }
  if (!factor_of(m, f, q, f->first, &factor)) {
    return false;
  }
  *out = glay__font_line_used(f, q->size_px * factor, m->dpr);
  return true;
}

/* A font that was matched and lacks a metric has the value CSS Values 4 (6.1.1) gives for that: it "must be assumed" where the
   metric is "impossible or impractical to determine", so it is an answer. Declined, markup would use the same value and mark it
   as made without the font, which is so only where no face was matched. */
static bool font_metric(void * user, const GMARK_CSS_Font_Query * q, GMARK_CSS_Font_Metric metric, double * px) {
  GLAY_FontMetrics * m = (GLAY_FontMetrics *)user;
  const GLAY_FontEntry * f = faces_of(m, q);
  /* In `vertical-rl` and `vertical-lr`, `upright` sets "0" and U+6C34 upright and `mixed` U+6C34 only; `sideways`, and
     the sideways writing modes, rotate both, so that their advance is the horizontal one (markup's query). */
  bool vertical = q->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL ||
                  q->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR;
  bool zero_upright = vertical && q->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT;
  double em = 0.0;
  bool ok = false, found = false;
  if (f) {
    switch (metric) {
    case GMARK_CSS_METRIC_EX:
      ok = face_height(m, f, q, false, &found, &em);
      if (ok && !found) {
        /* `size-adjust` and `font-size-adjust` scale the assumed height as they do a face's own, in both browsers; the assumed
           advances they do not. */
        double factor = 1.0;
        ok = !f->match.count || factor_of(m, f, q, f->first, &factor);
        em = 0.5 * factor;
      }
      break;
    case GMARK_CSS_METRIC_CAP:
      /* Declined, markup asks for the ascent next (CSS Values 4: "the font's ascent must be used"), which is
         the specification's value and not an assumption: markup marks `cap` only where that is declined too. */
      ok = face_height(m, f, q, true, &found, &em) && found;
      break;
    case GMARK_CSS_METRIC_ASCENT: {
      GLAY_FontLine l;
      if (!(f->ascent >= 0.0) || !line_of(m, f, q, &l)) {
        return false;
      }
      *px = l.ascent;
      return true;
    }
    case GMARK_CSS_METRIC_CH:
      ok = advance_of(m, f, q, 0x30, zero_upright, zero_upright ? 1.0 : 0.5, &em);
      break;
    case GMARK_CSS_METRIC_IC:
      ok = advance_of(m, f, q, 0x6C34, vertical && q->text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS, 1.0, &em);
      break;
    default: break;
    }
  }
  if (!ok) {
    return false; /* markup asks for the ascent (`cap`), or assumes and marks the values made from it */
  }
  *px = em * q->size_px;
  return true;
}

static bool normal_line_height(void * user, const GMARK_CSS_Font_Query * q, double * px) {
  GLAY_FontMetrics * m = (GLAY_FontMetrics *)user;
  const GLAY_FontEntry * f = faces_of(m, q);
  GLAY_FontLine l;
  if (!f || !line_of(m, f, q, &l)) {
    return false;
  }
  /* CSS Values 4, `lh`: "converting normal to an absolute length by using only the metrics of the first available
     font", as inline layout's `normal` (design.md §12). */
  *px = l.ascent + l.descent + l.gap;
  return true;
}

/* `font-size: math` (MathML Core, "The math-depth property"): the OpenType MATH table of the first available font, the
   first face, and its scriptPercentScaleDown and scriptScriptPercentScaleDown at the face's variation. A face without the
   table says so, which is an answer and not a guess; a table the font library cannot read declines, and markup assumes
   (and marks) as for no table. */
static bool math_constants(void * user, const GMARK_CSS_Font_Query * q, GMARK_CSS_Math_Constants * out) {
  static const GFNT_MathConstant which[2] = {GFNT_MATH_SCRIPT_PERCENT_SCALE_DOWN, GFNT_MATH_SCRIPT_SCRIPT_PERCENT_SCALE_DOWN};
  GLAY_FontMetrics * m = (GLAY_FontMetrics *)user;
  const GLAY_FontEntry * f = faces_of(m, q);
  int32_t v[2] = {0, 0};
  if (!f || !f->match.count) {
    return false;
  }
  if (!gfnt_face_has_math(f->match.faces[f->first])) {
    out->has_math_table = false;
    return true;
  }
  for (int i = 0; i < 2; i++) {
    GFNT_Result got = gfnt_face_math_constant(f->match.faces[f->first], variation_of(f, f->first), which[i], &v[i], NULL);
    if (got == GFNT_ERR_OOM) {
      GLAY_Error e;
      glay__error_set(&e, GLAY_ERR_OOM, "Out of memory reading a font's MATH constants", NULL);
      note_failure(m, &e);
      return false;
    }
    if (got != GFNT_OK) {
      return false;
    }
  }
  out->has_math_table = true;
  out->script_percent_scale_down = v[0];
  out->script_script_percent_scale_down = v[1];
  return true;
}

GLAY_Result glay_font_metrics_create(const GLAY_Fonts * fonts, const GLAY_Allocator * allocator, GLAY_FontMetrics ** out,
    GLAY_Error * error) {
  const GLAY_Allocator * a = allocator ? allocator : glay_allocator_default();
  GLAY_FontMetrics * m;
  GLAY_Result r;
  if (!fonts || !out) {
    return fail(error, GLAY_ERR_INVALID, "Font metrics need a fonts table and somewhere to go", fonts ? "out" : "fonts");
  }
  m = (GLAY_FontMetrics *)a->calloc_fn(a->ctx, 1, sizeof *m);
  if (!m) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making font metrics", NULL);
  }
  m->a = a;
  m->dpr = 1.0;
  if ((r = glay__font_cache_init(&m->cache, fonts, a, error)) != GLAY_OK) {
    a->free_fn(a->ctx, m);
    return r;
  }
  *out = m;
  return GLAY_OK;
}

void glay_font_metrics_destroy(GLAY_FontMetrics * metrics) {
  if (!metrics) {
    return;
  }
  glay__font_cache_free(&metrics->cache);
  metrics->a->free_fn(metrics->a->ctx, metrics);
}

GLAY_Result glay_font_metrics_environment(GLAY_FontMetrics * metrics, GMARK_CSS_Environment * env, GLAY_Error * error) {
  if (!metrics || !env) {
    return fail(error, GLAY_ERR_INVALID, "Filling an environment needs the font metrics and the environment",
        metrics ? "env" : "metrics");
  }
  if (env->size < offsetof(GMARK_CSS_Environment, normal_line_height) + sizeof(env->normal_line_height)) {
    return fail(error, GLAY_ERR_INVALID, "The environment's size is too small to hold the font callbacks", "size");
  }
  if (env->user && env->user != metrics) {
    return fail(error, GLAY_ERR_INVALID, "The environment's user is already another's, and every callback is passed it",
        "user");
  }
  env->user = metrics;
  metrics->dpr = env->device_pixel_ratio > 0 && env->device_pixel_ratio <= 1e6 ? env->device_pixel_ratio : 1.0;
  env->font_metric = font_metric;
  env->normal_line_height = normal_line_height;
  if (env->size >= offsetof(GMARK_CSS_Environment, math_constants) + sizeof(env->math_constants)) {
    env->math_constants = math_constants; /* an environment from before markup had it ends short of the field */
  }
  return GLAY_OK;
}

void glay_font_metrics_clear(GLAY_FontMetrics * metrics) {
  if (metrics) {
    memset(&metrics->failure, 0, sizeof metrics->failure);
  }
}

GLAY_Result glay_font_metrics_status(const GLAY_FontMetrics * metrics, GLAY_Error * error) {
  if (!metrics) {
    return fail(error, GLAY_ERR_INVALID, "No font metrics", "metrics");
  }
  if (metrics->failure.result != GLAY_OK && error) {
    *error = metrics->failure;
  }
  return metrics->failure.result;
}

const char * glay_font_metric_feature(uint32_t bit) {
  /* By bit, in GMARK_CSS_Assumed_Metric's order. */
  static const char * const features[] = {
      "ex units without the font's metric",
      "ch units without the font's metric",
      "cap units without the font's metric",
      "ic units without the font's metric",
      "lh units without the font's metric",
      "rex units without the font's metric",
      "rch units without the font's metric",
      "rcap units without the font's metric",
      "ric units without the font's metric",
      "rlh units without the font's metric",
      "font-size: math without the font's MATH constants",
  };
  for (size_t i = 0; i < sizeof features / sizeof features[0]; i++) {
    if (bit == (uint32_t)1 << i) {
      return features[i];
    }
  }
  return NULL;
}
