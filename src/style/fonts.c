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
 * The caller's fonts, asked once per query (fonts_internal.h).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/layout-inline/layout.h>

#include "../flow/text_internal.h"
#include "fonts_internal.h"

#include <stdint.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

typedef struct GLAY_FontSlot {
  char * key; /* NULL: empty */
  size_t key_length;
  uint64_t hash;
  GLAY_FontEntry * entry; /* its own allocation, so that a pointer to it outlives the table's growth */
} GLAY_FontSlot;

static uint64_t hash_bytes(const char * s, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  for (size_t i = 0; i < n; i++) {
    h ^= (unsigned char)s[i];
    h *= 1099511628211ULL;
  }
  return h;
}

GLAY_Result glay__font_cache_init(GLAY_FontCache * cache, const GLAY_Fonts * fonts, const GLAY_Allocator * a, GLAY_Error * error) {
  memset(cache, 0, sizeof *cache);
  cache->a = a;
  if (fonts) {
    if (fonts->size < offsetof(GLAY_Fonts, provider) + sizeof(fonts->provider) || !fonts->match) {
      return fail(error, GLAY_ERR_INVALID, "The fonts table needs its size and a match callback", "fonts");
    }
    cache->has_fonts = true;
    glay__fonts_copy(&cache->fonts, fonts);
  }
  return GLAY_OK;
}

void glay__font_cache_free(GLAY_FontCache * cache) {
  for (size_t i = 0; i < cache->cap; i++) {
    cache->a->free_fn(cache->a->ctx, cache->slots[i].key);
    cache->a->free_fn(cache->a->ctx, cache->slots[i].entry);
  }
  if (cache->a) {
    cache->a->free_fn(cache->a->ctx, cache->slots);
  }
  cache->slots = NULL;
  cache->cap = cache->count = 0;
}

/* The family list, weight, width and slant as a query (CSS Fonts 4, 5.1), and its serialization as a key. `buf` holds
   the family names, NUL-terminated, `names` points into it. */
typedef struct Query {
  GFNT_FontQuery q;
  char * buf;
  size_t length, cap;
  const char ** names;
  bool * named; /* GFNT_FontQuery::family_named */
  size_t name_cap;
} Query;

static bool query_put(const GLAY_Allocator * a, Query * k, const void * bytes, size_t n) {
  if (k->length + n > k->cap) {
    size_t cap = k->cap ? k->cap : 64;
    char * grown;
    while (cap < k->length + n) {
      if (cap > SIZE_MAX / 2) {
        return false;
      }
      cap *= 2;
    }
    grown = (char *)a->realloc_fn(a->ctx, k->buf, cap);
    if (!grown) {
      return false;
    }
    k->buf = grown;
    k->cap = cap;
  }
  memcpy(k->buf + k->length, bytes, n);
  k->length += n;
  return true;
}

static void query_free(const GLAY_Allocator * a, Query * k) {
  a->free_fn(a->ctx, k->buf);
  a->free_fn(a->ctx, k->names);
  a->free_fn(a->ctx, k->named);
}

static GFNT_F16Dot16 fixed(double v) {
  return (GFNT_F16Dot16)(v >= 0 ? v * 65536.0 + 0.5 : v * 65536.0 - 0.5);
}

/* Whether a family of the computed list is a name, not a generic family's keyword. */
static bool family_named(const GMARK_CSS_Value * f) {
  return f->kind != GMARK_CSS_VAL_KEYWORD;
}

/* One family of the computed list: a string, a sequence of identifiers (joined by spaces), or a generic keyword. */
static bool family_put(const GLAY_Allocator * a, Query * k, const GMARK_CSS_Value * f) {
  if (f->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < f->child_count; i++) {
      if ((i && !query_put(a, k, " ", 1)) || !query_put(a, k, f->children[i].text.data, f->children[i].text.length)) {
        return false;
      }
    }
  }
  else if (!query_put(a, k, f->text.data, f->text.length)) {
    return false;
  }
  return query_put(a, k, "", 1);
}

static GLAY_Result query_of(const GLAY_Allocator * a, const GLAY_FontKey * key, Query * k, GLAY_Error * error) {
  const GMARK_CSS_Value * fam = key->family;
  const GMARK_CSS_Value * each = fam;
  size_t count = 0;
  memset(k, 0, sizeof *k);
  gfnt_fontquery_init(&k->q);
  if (fam->kind == GMARK_CSS_VAL_LIST && fam->separator == GMARK_CSS_SEP_COMMA) {
    for (size_t i = 0; i < fam->child_count; i++) {
      if (!family_put(a, k, &fam->children[i])) {
        goto oom;
      }
    }
    count = fam->child_count;
    each = fam->children;
  }
  else {
    if (!family_put(a, k, fam)) {
      goto oom;
    }
    count = 1;
  }
  if (key->has_weight) {
    k->q.weight = fixed(key->weight);
  }
  if (key->has_width) {
    k->q.width = fixed(key->width);
  }
  if (key->slant != GFNT_SLANT_ROMAN) {
    k->q.slant = key->slant;
    k->q.italic_not_oblique = key->slant == GFNT_SLANT_ITALIC && key->italic_not_oblique;
  }
  if (key->slant == GFNT_SLANT_OBLIQUE && key->oblique_angle_set) {
    k->q.oblique_angle = fixed(key->oblique_angle);
    k->q.oblique_angle_set = true;
  }
  {
    /* The key: the names, then the numbers, then which names are generic. */
    int32_t nums[4];
    nums[0] = k->q.weight;
    nums[1] = k->q.width;
    nums[2] = (int32_t)k->q.slant * 2 + k->q.italic_not_oblique;
    nums[3] = k->q.oblique_angle_set ? k->q.oblique_angle : INT32_MIN;
    if (!query_put(a, k, nums, sizeof nums)) {
      goto oom;
    }
  }
  for (size_t i = 0; i < count; i++) {
    const char named = family_named(&each[i]);
    if (!query_put(a, k, &named, 1)) {
      goto oom;
    }
  }
  {
    /* Then the size the faces are used at, which their line metrics are of. */
    GLAYINLINE_SizeAdjust adjust;
    char how[2];
    glay__text_size_adjust(key->size_adjust, &adjust);
    how[0] = (char)adjust.metric;
    how[1] = (char)adjust.from_font;
    if (!query_put(a, k, how, sizeof how) || !query_put(a, k, &adjust.value, sizeof adjust.value)) {
      goto oom;
    }
  }
  k->names = (const char **)a->calloc_fn(a->ctx, count ? count : 1, sizeof *k->names);
  k->named = (bool *)a->calloc_fn(a->ctx, count ? count : 1, sizeof *k->named);
  if (!k->names || !k->named) {
    goto oom;
  }
  {
    size_t at = 0;
    for (size_t i = 0; i < count; i++) {
      k->names[i] = k->buf + at;
      k->named[i] = family_named(&each[i]);
      at += strlen(k->buf + at) + 1;
    }
  }
  k->q.families = k->names;
  k->q.family_named = k->named;
  k->q.family_count = count;
  return GLAY_OK;
oom:
  query_free(a, k);
  memset(k, 0, sizeof *k);
  return fail(error, GLAY_ERR_OOM, "Out of memory making a font query", NULL);
}

double glay__face_scale(const GFNT_Face * face) {
  return gfnt_face_size_adjust(face) / 65536.0;
}

GLAY_FontLine glay__font_line(const GLAY_FontEntry * f, double size, double dpr) {
  const double step = 1.0 / dpr;
  return (GLAY_FontLine){glayinline_metric_on_grid(f->ascent * size, step), glayinline_metric_on_grid(f->descent * size, step),
      glayinline_metric_on_grid(f->gap * size, step)};
}

GLAY_FontLine glay__font_line_used(const GLAY_FontEntry * f, double used, double dpr) {
  const double step = 1.0 / dpr;
  return (GLAY_FontLine){glayinline_metric_on_grid(f->own_ascent * used, step), glayinline_metric_on_grid(f->own_descent * used, step),
      glayinline_metric_on_grid(f->own_gap * used, step)};
}

GLAY_Result glay__face_factor(const GLAY_FontEntry * f, size_t face, const GMARK_CSS_Value * adjust, bool * found, double * factor,
    GLAY_Error * error) {
  GLAYINLINE_TextStyle style;
  GLAYINLINE_Result got;
  memset(&style, 0, sizeof style);
  *found = false;
  style.faces = f->match.faces;
  style.face_variations = f->match.variations;
  style.face_count = f->match.count;
  style.size = 1.0;
  glay__text_size_adjust(adjust, &style.size_adjust);
  got = glayinline_face_size(&style, face, factor, NULL);
  if (got == GLAYINLINE_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading the size of a font", NULL);
  }
  *found = got == GLAYINLINE_OK;
  return GLAY_OK;
}

double glay__leading_over(double rest, double dpr) {
  const double step = 1.0 / dpr;
  return glayinline_metric_on_grid((rest - step) / 2, step); /* the nearest, halves up, of half a step less */
}

void glay__fonts_copy(GLAY_Fonts * out, const GLAY_Fonts * fonts) {
  memset(out, 0, sizeof *out);
  memcpy(out, fonts, fonts->size < sizeof *out ? fonts->size : sizeof *out);
}

GLAY_Result glay__font_cache_generic(GLAY_FontCache * cache, const char * name, const GLAY_FontEntry ** out, GLAY_Error * error) {
  GMARK_CSS_Value family;
  GLAY_FontKey key;
  memset(&family, 0, sizeof family);
  family.kind = GMARK_CSS_VAL_KEYWORD;
  family.text.data = (char *)name;
  family.text.length = strlen(name);
  memset(&key, 0, sizeof key);
  key.family = &family;
  key.slant = GFNT_SLANT_ROMAN;
  return glay__font_cache_find(cache, &key, out, error);
}

GLAY_Result glay__font_cache_find(GLAY_FontCache * cache, const GLAY_FontKey * key, const GLAY_FontEntry ** out,
    GLAY_Error * error) {
  const GLAY_Allocator * a = cache->a;
  Query k;
  uint64_t h;
  GLAY_FontEntry e;
  GLAY_Result r;
  *out = NULL;
  if (!cache->has_fonts) {
    return GLAY_OK;
  }
  if ((r = query_of(a, key, &k, error)) != GLAY_OK) {
    return r;
  }
  h = hash_bytes(k.buf, k.length);
  if (cache->cap) {
    for (size_t j = (size_t)h & (cache->cap - 1); cache->slots[j].key; j = (j + 1) & (cache->cap - 1)) {
      GLAY_FontSlot * s = &cache->slots[j];
      if (s->hash == h && s->key_length == k.length && memcmp(s->key, k.buf, k.length) == 0) {
        query_free(a, &k);
        *out = s->entry->match.count ? s->entry : NULL;
        return GLAY_OK;
      }
    }
  }
  memset(&e, 0, sizeof e);
  if ((r = cache->fonts.match(cache->fonts.user, &k.q, &e.match, error)) != GLAY_OK) {
    query_free(a, &k);
    return r;
  }
  if (e.match.count && (!e.match.faces || !e.match.faces[0])) {
    query_free(a, &k);
    return fail(error, GLAY_ERR_INVALID, "The fonts table matched faces it did not give", "fonts");
  }
  for (size_t i = 0; i < e.match.count; i++) {
    if (!e.match.faces[i]) {
      query_free(a, &k);
      return fail(error, GLAY_ERR_INVALID, "The fonts table matched faces it did not give", "fonts");
    }
  }
  if (e.match.count) {
    GFNT_LineMetrics m;
    uint16_t upem = 0;
    GFNT_Error fe;
    memset(&fe, 0, sizeof fe);
    e.first = gfnt_first_available_face(e.match.faces, e.match.count);
    if (gfnt_face_units_per_em(e.match.faces[e.first], &upem, &fe) != GFNT_OK || !upem ||
        gfnt_face_line_metrics(e.match.faces[e.first], GFNT_LINE_METRICS_FONT, e.match.variations ? e.match.variations[e.first] : NULL, &m,
            &fe) != GFNT_OK) {
      query_free(a, &k);
      return fail(error, GLAY_ERR_CORRUPT, "A matched face has no line metrics", "fonts");
    }
    /* The descriptor `size-adjust` scales every metric of the face (CSS Fonts 5, "size-adjust"), and the property
       `font-size-adjust` changes the size it is used at, whose metrics a line is made of. A size there is none of (one too
       large) is refused where the text is set. */
    double factor = glay__face_scale(e.match.faces[e.first]);
    if (key->size_adjust) {
      bool found = false;
      double used = 0;
      if ((r = glay__face_factor(&e, e.first, key->size_adjust, &found, &used, error)) != GLAY_OK) {
        query_free(a, &k);
        return r;
      }
      factor = found ? used : factor;
    }
    const double scale = factor / upem;
    const double own = 1.0 / upem;
    e.own_ascent = m.ascent * own;
    e.own_descent = -m.descent * own;
    e.own_gap = m.line_gap * own;
    e.ascent = m.ascent * scale;
    e.descent = -m.descent * scale;
    e.gap = m.line_gap * scale;
  }
  /* Keep it: grow at half full. */
  {
    GLAY_FontEntry * kept = (GLAY_FontEntry *)a->malloc_fn(a->ctx, sizeof *kept);
    if (!kept) {
      query_free(a, &k);
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a font match", NULL);
    }
    *kept = e;
    e.match.faces = NULL;
    if ((cache->count + 1) * 2 > cache->cap) {
      size_t cap = cache->cap ? cache->cap * 2 : 16;
      GLAY_FontSlot * s = (GLAY_FontSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
      if (!s) {
        a->free_fn(a->ctx, kept);
        query_free(a, &k);
        return fail(error, GLAY_ERR_OOM, "Out of memory keeping a font match", NULL);
      }
      for (size_t i = 0; i < cache->cap; i++) {
        if (cache->slots[i].key) {
          size_t j = (size_t)cache->slots[i].hash & (cap - 1);
          while (s[j].key) {
            j = (j + 1) & (cap - 1);
          }
          s[j] = cache->slots[i];
        }
      }
      a->free_fn(a->ctx, cache->slots);
      cache->slots = s;
      cache->cap = cap;
    }
    {
      size_t j = (size_t)h & (cache->cap - 1);
      while (cache->slots[j].key) {
        j = (j + 1) & (cache->cap - 1);
      }
      cache->slots[j].key = k.buf; /* the key's bytes move to the slot */
      cache->slots[j].key_length = k.length;
      cache->slots[j].hash = h;
      cache->slots[j].entry = kept;
      cache->count++;
      k.buf = NULL;
      query_free(a, &k);
      *out = kept->match.count ? kept : NULL;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__font_height(const GLAY_FontEntry * f, bool cap, const GLAY_Allocator * a, bool * found, double * em,
    GLAY_Error * error) {
  double height = 0;
  bool shown = false;
  *found = false;
  if (!f || !f->match.count || !f->match.faces[f->first]) {
    return GLAY_OK;
  }
  /* The number inline layout has for `vertical-align: middle` and `font-size-adjust`. */
  const GLAYINLINE_Result got = glayinline_face_height(f->match.faces[f->first], f->match.variations ? f->match.variations[f->first] : NULL, cap, a,
      &height, &shown, NULL);
  if (got == GLAYINLINE_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a glyph's outline for a font's height", NULL);
  }
  if (got == GLAYINLINE_OK && shown) {
    *em = height;
    *found = true;
  }
  return GLAY_OK; /* (a table that cannot be read says no height) */
}

GLAY_Result glay__font_advance(const GLAY_FontEntry * f, uint32_t cp, bool upright, const GLAY_Allocator * a, bool * found,
    double * em, size_t * at, GLAY_Error * error) {
  *found = false;
  for (size_t i = 0; f && i < f->match.count; i++) {
    const GFNT_Face * face = f->match.faces[i];
    const GFNT_Variation * variation = f->match.variations ? f->match.variations[i] : NULL;
    uint32_t glyph = 0;
    uint16_t upem = 0;
    int32_t adv = 0;
    if (gfnt_face_glyph_for_codepoint(face, cp, &glyph, NULL) != GFNT_OK || !glyph) {
      continue;
    }
    if (gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem) {
      return GLAY_OK; /* the face that renders it cannot say its advance */
    }
    if (upright) {
      GFNT_ShapeOptions so;
      GFNT_ShapedRun run;
      GFNT_Result got;
      memset(&so, 0, sizeof so);
      memset(&run, 0, sizeof run);
      so.variation = variation;
      so.direction = GFNT_DIRECTION_TTB;
      got = gfnt_face_shape(face, &cp, 1, &so, a, &run, NULL);
      if (got == GFNT_ERR_OOM) {
        return fail(error, GLAY_ERR_OOM, "Out of memory shaping a character to measure its vertical advance", NULL);
      }
      if (got != GFNT_OK || run.count != 1 || !run.glyphs[0].glyph) {
        gfnt_shaped_run_free(&run);
        return GLAY_OK; /* not one glyph (`vert` may have put its alternate there): no advance of it alone */
      }
      adv = -run.glyphs[0].y_advance;
      gfnt_shaped_run_free(&run);
    }
    else if (gfnt_face_glyph_advance(face, glyph, variation, &adv, NULL) != GFNT_OK) {
      return GLAY_OK;
    }
    if (adv >= 0) {
      *em = (double)adv / upem;
      *at = i;
      *found = true;
    }
    return GLAY_OK;
  }
  return GLAY_OK;
}
