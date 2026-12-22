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
#include <ghoti.io/font/outline.h>
#include <ghoti.io/layout-inline/layout.h>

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
    nums[2] = (int32_t)k->q.slant;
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
    /* `size-adjust` scales every metric of the face (CSS Fonts 5, "size-adjust"), as layout-inline has the size it is set at. */
    const double scale = glay__face_scale(e.match.faces[e.first]) / upem;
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
  const GFNT_Face * face;
  const GFNT_Variation * variation;
  const GFNT_Os2 * os2 = NULL;
  GFNT_Outline * outline = NULL;
  GFNT_Box box;
  GFNT_Result fr;
  uint16_t upem = 0;
  uint32_t glyph = 0;
  int64_t height;
  bool flat;
  *found = false;
  if (!f || !f->match.count || !f->match.faces[f->first]) {
    return GLAY_OK;
  }
  face = f->match.faces[f->first];
  variation = f->match.variations ? f->match.variations[f->first] : NULL;
  if (gfnt_face_units_per_em(face, &upem, NULL) != GFNT_OK || !upem) {
    return GLAY_OK;
  }
  if (gfnt_face_os2(face, &os2, NULL) == GFNT_OK && os2 && os2->version >= 2) {
    int16_t base = cap ? os2->cap_height : os2->x_height;
    int32_t v = 0;
    /* Zero is the field's "not set"; a negative height is no height. */
    if (base > 0 && gfnt_face_mvar_value(face, cap ? GFNT_TAG('c', 'p', 'h', 't') : GFNT_TAG('x', 'h', 'g', 't'), base,
                        variation, &v, NULL) == GFNT_OK && v >= 0) {
      *em = (double)v / upem;
      *found = true;
      return GLAY_OK;
    }
  }
  /* CSS Values 4, `ex` and `cap`: "If reliable font metrics are not available, UAs may determine the x-height from the
     height of a lowercase glyph." The glyph is the "x" that the height is named for, and "H" for the cap height, as in
     both browsers. A face without an "x" is measured by the section's own heuristic, "o" less its overshoot. */
  flat = gfnt_face_glyph_for_codepoint(face, cap ? 0x48 : 0x78, &glyph, NULL) == GFNT_OK && glyph;
  if (!flat && (cap || gfnt_face_glyph_for_codepoint(face, 0x6F, &glyph, NULL) != GFNT_OK || !glyph)) {
    return GLAY_OK;
  }
  fr = gfnt_face_glyph_outline(face, glyph, variation, a, &outline, NULL);
  if (fr == GFNT_ERR_OOM) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a glyph's outline for a font's height", NULL);
  }
  if (fr != GFNT_OK) {
    return GLAY_OK; /* an outline this build cannot read: the height cannot be determined */
  }
  fr = gfnt_outline_bounds(outline, &box);
  gfnt_outline_destroy(outline);
  if (fr != GFNT_OK || gfnt_box_is_empty(&box)) {
    return GLAY_OK;
  }
  /* 26.6 font units: the top, less the overshoot below the baseline of a round glyph. */
  height = (int64_t)box.y_max + (!flat && box.y_min < 0 ? (int64_t)box.y_min : 0);
  if (height <= 0) {
    return GLAY_OK;
  }
  *em = (double)height / 64.0 / upem;
  *found = true;
  return GLAY_OK;
}

GLAY_Result glay__font_advance(const GLAY_FontEntry * f, uint32_t cp, bool upright, const GLAY_Allocator * a, bool * found,
    double * em, GLAY_Error * error) {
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
      *em = (double)adv / upem * glay__face_scale(face);
      *found = true;
    }
    return GLAY_OK;
  }
  return GLAY_OK;
}
