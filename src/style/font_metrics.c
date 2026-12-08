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
 * markup's font-metric callbacks answered from the caller's fonts, and the record of what they declined
 * (font_metrics.h).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/layout/font_metrics.h>

#include "fonts_internal.h"

#include <stdint.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
  return result;
}

typedef struct Slot {
  const void * element; /* NULL: empty */
  unsigned assumed, fell_back;
} Slot;

struct GLAY_FontMetrics {
  const GLAY_Allocator * a;
  GLAY_FontCache cache;
  Slot * slots;
  size_t cap, count;
  unsigned root_assumed, root_fell_back; /* the root units', asked with no element */
  GLAY_Error failure;                    /* the first failure inside a callback; result GLAY_OK: none */
};

static size_t slot_hash(const void * p, size_t cap) {
  uint64_t x = (uint64_t)(uintptr_t)p;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return (size_t)x & (cap - 1);
}

static const Slot * slot_find(const GLAY_FontMetrics * m, const void * element) {
  if (!m->cap) {
    return NULL;
  }
  for (size_t j = slot_hash(element, m->cap);; j = (j + 1) & (m->cap - 1)) {
    if (!m->slots[j].element) {
      return NULL;
    }
    if (m->slots[j].element == element) {
      return &m->slots[j];
    }
  }
}

static void note_failure(GLAY_FontMetrics * m, const GLAY_Error * e) {
  if (m->failure.result == GLAY_OK) {
    m->failure = *e;
    if (m->failure.result == GLAY_OK) {
      m->failure.result = GLAY_ERR_INTERNAL;
    }
  }
}

/* Record a decline (`fallback` false) or the specification's fallback of `unit` for `element`. Out of memory is kept
   as the failure: the record is then incomplete, and a context fails on it. */
static void record(GLAY_FontMetrics * m, const void * element, GLAY_FontMetricUnit unit, bool fallback) {
  unsigned bit = GLAY_FONT_METRIC_BIT(unit);
  size_t j;
  if (!element) {
    *(fallback ? &m->root_fell_back : &m->root_assumed) |= bit;
    return;
  }
  if ((m->count + 1) * 2 > m->cap) {
    size_t cap = m->cap ? m->cap * 2 : 32;
    Slot * s = (Slot *)m->a->calloc_fn(m->a->ctx, cap, sizeof *s);
    if (!s) {
      GLAY_Error e = {GLAY_ERR_OOM, "Out of memory recording a declined font metric", NULL};
      note_failure(m, &e);
      return;
    }
    for (size_t i = 0; i < m->cap; i++) {
      if (m->slots[i].element) {
        size_t k = slot_hash(m->slots[i].element, cap);
        while (s[k].element) {
          k = (k + 1) & (cap - 1);
        }
        s[k] = m->slots[i];
      }
    }
    m->a->free_fn(m->a->ctx, m->slots);
    m->slots = s;
    m->cap = cap;
  }
  j = slot_hash(element, m->cap);
  while (m->slots[j].element && m->slots[j].element != element) {
    j = (j + 1) & (m->cap - 1);
  }
  if (!m->slots[j].element) {
    m->slots[j].element = element;
    m->count++;
  }
  *(fallback ? &m->slots[j].fell_back : &m->slots[j].assumed) |= bit;
}

/* The faces of the query's font, or NULL: no family, no face, or a failure (kept). */
static const GLAY_FontEntry * faces_of(GLAY_FontMetrics * m, const GMARK_CSS_Font_Query * q) {
  GLAY_FontKey key;
  const GLAY_FontEntry * out = NULL;
  GLAY_Error e = {GLAY_OK, NULL, NULL};
  if (!q->family) {
    return NULL; /* the root's font while the root is being computed: nothing to match */
  }
  memset(&key, 0, sizeof key);
  key.family = q->family;
  key.has_weight = true;
  key.weight = q->weight;
  key.has_width = true;
  key.width = q->width_percent;
  /* markup's query has `italic` for both `italic` and `oblique`, and the angle of `oblique <angle>` only: an
     `oblique` with no angle reads as `italic` here. */
  if (q->italic) {
    if (q->oblique_degrees != 0.0) {
      key.slant = GFNT_SLANT_OBLIQUE;
      key.oblique_angle_set = true;
      key.oblique_angle = q->oblique_degrees;
    }
    else {
      key.slant = GFNT_SLANT_ITALIC;
    }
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

/* An OS/2 height of the first face (`sxHeight` or `sCapHeight`, version 2 and later), at its variation, in ems.
   False: the face has none. */
static bool os2_height(const GLAY_FontEntry * f, bool cap, double * em) {
  const GFNT_Face * face = f->match.faces[0];
  const GFNT_Os2 * os2 = NULL;
  uint16_t upem = 0;
  int32_t v = 0;
  int16_t base;
  if (gfnt_face_os2(face, &os2, NULL) != GFNT_OK || !os2 || os2->version < 2 ||
      gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem) {
    return false;
  }
  base = cap ? os2->cap_height : os2->x_height;
  if (base <= 0) {
    return false; /* zero is the field's "not set"; a negative height is no height */
  }
  if (gfnt_face_mvar_value(face, cap ? GFNT_TAG('c', 'p', 'h', 't') : GFNT_TAG('x', 'h', 'g', 't'), base,
          variation_of(f, 0), &v, NULL) != GFNT_OK || v < 0) {
    return false;
  }
  *em = (double)v / upem;
  return true;
}

/* The horizontal advance of `cp` in the first listed face that maps it, in ems. False: none does. */
static bool advance_of(const GLAY_FontEntry * f, uint32_t cp, double * em) {
  for (size_t i = 0; i < f->match.count; i++) {
    const GFNT_Face * face = f->match.faces[i];
    uint32_t glyph = 0;
    uint16_t upem = 0;
    int32_t adv = 0;
    if (gfnt_face_glyph_for_codepoint(face, cp, &glyph, NULL) != GFNT_OK || !glyph) {
      continue;
    }
    if (gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem ||
        gfnt_face_glyph_advance(face, glyph, variation_of(f, i), &adv, NULL) != GFNT_OK || adv < 0) {
      return false; /* the face that renders it cannot say its advance */
    }
    *em = (double)adv / upem;
    return true;
  }
  return false;
}

static bool font_metric(void * user, const GMARK_CSS_Font_Query * q, GMARK_CSS_Font_Metric metric, double * px) {
  GLAY_FontMetrics * m = (GLAY_FontMetrics *)user;
  const GLAY_FontEntry * f = faces_of(m, q);
  GLAY_FontMetricUnit unit;
  double em = 0.0;
  bool ok = false;
  switch (metric) {
  case GMARK_CSS_METRIC_EX: unit = GLAY_FONT_METRIC_EX; break;
  case GMARK_CSS_METRIC_CH: unit = GLAY_FONT_METRIC_CH; break;
  case GMARK_CSS_METRIC_CAP: case GMARK_CSS_METRIC_ASCENT: unit = GLAY_FONT_METRIC_CAP; break;
  case GMARK_CSS_METRIC_IC: unit = GLAY_FONT_METRIC_IC; break;
  default:
    return false; /* a metric this build does not know: markup assumes, and nothing here can record which unit */
  }
  if (f) {
    switch (metric) {
    case GMARK_CSS_METRIC_EX: ok = os2_height(f, false, &em); break;
    case GMARK_CSS_METRIC_CAP:
      /* Declined, markup asks for the ascent next (CSS Values 4: "the font's ascent must be used"), which records. */
      if (!os2_height(f, true, &em)) {
        return false;
      }
      ok = true;
      break;
    case GMARK_CSS_METRIC_ASCENT:
      em = f->ascent;
      ok = em >= 0.0;
      break;
    case GMARK_CSS_METRIC_CH:
      /* "0" set upright advances in the block-ward direction, which needs `vmtx`. */
      ok = !q->upright && advance_of(f, 0x30, &em);
      break;
    case GMARK_CSS_METRIC_IC:
      /* U+6C34 is set upright in any vertical writing mode but `sideways`, which the query cannot tell apart. */
      ok = !q->vertical && !q->upright && advance_of(f, 0x6C34, &em);
      break;
    default: break;
    }
  }
  if (!ok) {
    record(m, q->element, unit, false);
    return false;
  }
  if (metric == GMARK_CSS_METRIC_ASCENT) {
    record(m, q->element, unit, true);
  }
  *px = em * q->size_px;
  return true;
}

static bool normal_line_height(void * user, const GMARK_CSS_Font_Query * q, double * px) {
  GLAY_FontMetrics * m = (GLAY_FontMetrics *)user;
  const GLAY_FontEntry * f = faces_of(m, q);
  if (!f) {
    record(m, q->element, GLAY_FONT_METRIC_LH, false);
    return false;
  }
  /* CSS Values 4, `lh`: "converting normal to an absolute length by using only the metrics of the first available
     font", as inline layout's `normal` (design.md §12). */
  *px = (f->ascent + f->descent + f->gap) * q->size_px;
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
  metrics->a->free_fn(metrics->a->ctx, metrics->slots);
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
  env->font_metric = font_metric;
  env->normal_line_height = normal_line_height;
  return GLAY_OK;
}

unsigned glay_font_metrics_assumed(const GLAY_FontMetrics * metrics, const void * element) {
  const Slot * s;
  if (!metrics) {
    return 0;
  }
  if (!element) {
    return metrics->root_assumed;
  }
  s = slot_find(metrics, element);
  return s ? s->assumed : 0;
}

unsigned glay_font_metrics_fell_back(const GLAY_FontMetrics * metrics, const void * element) {
  const Slot * s;
  if (!metrics) {
    return 0;
  }
  if (!element) {
    return metrics->root_fell_back;
  }
  s = slot_find(metrics, element);
  return s ? s->fell_back : 0;
}

void glay_font_metrics_clear(GLAY_FontMetrics * metrics) {
  if (!metrics) {
    return;
  }
  if (metrics->cap) {
    memset(metrics->slots, 0, metrics->cap * sizeof *metrics->slots);
  }
  metrics->count = 0;
  metrics->root_assumed = metrics->root_fell_back = 0;
  memset(&metrics->failure, 0, sizeof metrics->failure);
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

const char * glay_font_metric_feature(GLAY_FontMetricUnit unit, bool root) {
  static const char * const local[GLAY_FONT_METRIC_COUNT] = {
      "ex units without the font's metric",
      "ch units without the font's metric",
      "cap units without the font's metric",
      "ic units without the font's metric",
      "lh units without the font's metric",
  };
  static const char * const rooted[GLAY_FONT_METRIC_COUNT] = {
      "rex units without the font's metric",
      "rch units without the font's metric",
      "rcap units without the font's metric",
      "ric units without the font's metric",
      "rlh units without the font's metric",
  };
  if ((unsigned)unit >= (unsigned)GLAY_FONT_METRIC_COUNT) {
    return NULL;
  }
  return root ? rooted[unit] : local[unit];
}
