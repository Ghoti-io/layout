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
 * Inline layout (design.md §12, the inline part). A block container whose children are inline-level boxes lays them
 * out as one paragraph of layout-inline: its text runs and its inline boxes become the paragraph's spans (an inline
 * box's inline-axis margin, border and padding are the edges of the spans it begins and ends at, an empty one is an
 * object), the block container is the root inline box and the strut, and the paragraph is laid out into line boxes as
 * long as its content box. Each line box is a fragment with no box; on it, each inline box with content on that line
 * has a fragment, its border box on that line.
 *
 * Lengths go to layout-inline as CSS pixels in doubles: a computed length exactly, one resolved against the
 * containing block through unit.h. What it gives back is a measure of content, which unit.h's glay_unit_from_measure()
 * turns into a length.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/length.h>

#include "../core/fragment_internal.h"
#include "inline_internal.h"

#include <math.h>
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

static const GMARK_CSS_Value * get(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  return glay__value_single(gmark_css_computed_root(s, id));
}

/* A length in px saturated to the range of the length unit, +/- (2^25 - 1/64) px (design.md §2), setting *clamped
   (when given) when it had to: an infinity (`calc(infinity * 1px)`) or a finite length past the range. A length in
   the range is kept as it is, unrounded, since layout-inline takes lengths finer than 1/64 px. */
static double saturate_px(double px, bool * clamped) {
  double max = glay_unit_to_px(glay_unit_max());
  if (px > max || px < -max) {
    if (clamped) {
      *clamped = true;
    }
    return px > 0 ? max : -max;
  }
  return px;
}

/* A computed length as CSS pixels: markup computes every absolute length to px. Saturated as saturate_px() does. */
static bool px_of(const GMARK_CSS_Value * v, double * out, bool * clamped) {
  if (v && v->kind == GMARK_CSS_VAL_ZERO) {
    *out = 0;
    return true;
  }
  if (v && v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX && v->number == v->number) {
    *out = saturate_px(v->number, clamped);
    return true;
  }
  return false;
}

static bool same(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b) {
  if (!a || !b) {
    return a == b;
  }
  if (a->kind != b->kind || a->number != b->number || a->unit != b->unit || a->child_count != b->child_count ||
      a->text.length != b->text.length || (a->text.length && memcmp(a->text.data, b->text.data, a->text.length) != 0)) {
    return false;
  }
  for (size_t i = 0; i < a->child_count; i++) {
    if (!same(&a->children[i], &b->children[i])) {
      return false;
    }
  }
  return true;
}

/* ---- the modes of inline-level boxes ---- */

static GLAY_Result never_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)step;
  return fail(error, GLAY_ERR_INTERNAL, "An inline-level box was laid out on its own; its block container lays it out",
      mode->name);
}

static void never_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  (void)local;
}

/* ---- the fonts ---- */

typedef struct GLAY_FontSlot {
  char * key; /* NULL: empty */
  size_t key_length;
  uint64_t hash;
  GLAY_FontEntry * entry; /* its own allocation, so that a pointer to it outlives the table's growth */
} GLAY_FontSlot;

typedef struct GLAY_PartSlot {
  const GLAY_Box * box; /* NULL: empty */
  unsigned flags;
} GLAY_PartSlot;

static uint64_t hash_bytes(const char * s, size_t n) {
  uint64_t h = 1469598103934665603ULL;
  for (size_t i = 0; i < n; i++) {
    h ^= (unsigned char)s[i];
    h *= 1099511628211ULL;
  }
  return h;
}

static uint64_t hash_ptr(const void * p) {
  uint64_t x = (uint64_t)(uintptr_t)p;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return x;
}

GLAY_Result glay__inline_env_init(GLAY_InlineEnv * env, const GMARK_CSS_Registry * registry, const GLAY_FlowProps * flow,
    const GLAY_Fonts * fonts, const GLAY_Limits * limits, const GLAY_Allocator * a, GLAY_Error * error) {
  static const struct {
    size_t offset;
    const char * name;
  } names[] = {
      {offsetof(GLAY_InlineProps, font_family), "font-family"},
      {offsetof(GLAY_InlineProps, font_size), "font-size"},
      {offsetof(GLAY_InlineProps, font_weight), "font-weight"},
      {offsetof(GLAY_InlineProps, font_style), "font-style"},
      {offsetof(GLAY_InlineProps, font_width), "font-width"},
      {offsetof(GLAY_InlineProps, line_height), "line-height"},
      {offsetof(GLAY_InlineProps, letter_spacing), "letter-spacing"},
      {offsetof(GLAY_InlineProps, word_spacing), "word-spacing"},
      {offsetof(GLAY_InlineProps, white_space_collapse), "white-space-collapse"},
      {offsetof(GLAY_InlineProps, text_wrap_mode), "text-wrap-mode"},
      {offsetof(GLAY_InlineProps, text_indent), "text-indent"},
      {offsetof(GLAY_InlineProps, text_align_all), "text-align-all"},
      {offsetof(GLAY_InlineProps, text_align_last), "text-align-last"},
      {offsetof(GLAY_InlineProps, alignment_baseline), "alignment-baseline"},
      {offsetof(GLAY_InlineProps, baseline_shift), "baseline-shift"},
      {offsetof(GLAY_InlineProps, box_decoration_break), "box-decoration-break"},
      {offsetof(GLAY_InlineProps, unicode_bidi), "unicode-bidi"},
      {offsetof(GLAY_InlineProps, dominant_baseline), "dominant-baseline"},
      {offsetof(GLAY_InlineProps, baseline_source), "baseline-source"},
      {offsetof(GLAY_InlineProps, font_variant_numeric), "font-variant-numeric"},
  };
  memset(env, 0, sizeof *env);
  env->a = a;
  env->flow = flow;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry, names[i].name, strlen(names[i].name));
    if (id == GMARK_CSS_PROPERTY_NONE) {
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property inline layout reads", names[i].name);
    }
    memcpy((char *)&env->p + names[i].offset, &id, sizeof id);
  }
  if (fonts) {
    if (fonts->size < offsetof(GLAY_Fonts, provider) + sizeof(fonts->provider) || !fonts->match) {
      return fail(error, GLAY_ERR_INVALID, "The fonts table needs its size and a match callback", "fonts");
    }
    env->has_fonts = true;
    env->fonts = *fonts;
  }
  env->max_text_bytes = limits->max_text_bytes;
  env->inline_mode.name = "inline box";
  env->inline_mode.step = never_step;
  env->inline_mode.release = never_release;
  env->text_mode.name = "text run";
  env->text_mode.step = never_step;
  env->text_mode.release = never_release;
  env->atomic_data.props = flow;
  env->atomic_data.inl = env;
  env->atomic_data.independent = true;
  env->atomic_data.atomic = true;
  env->atomic_mode.name = "inline-block";
  env->atomic_mode.step = glay__block_step;
  env->atomic_mode.release = glay__block_release;
  env->atomic_mode.ctx = &env->atomic_data;
  return GLAY_OK;
}

void glay__inline_env_free(GLAY_InlineEnv * env) {
  for (size_t i = 0; i < env->fonts_cap; i++) {
    env->a->free_fn(env->a->ctx, env->fonts_slots[i].key);
    env->a->free_fn(env->a->ctx, env->fonts_slots[i].entry);
  }
  env->a->free_fn(env->a->ctx, env->fonts_slots);
  env->a->free_fn(env->a->ctx, env->parts);
  env->fonts_slots = NULL;
  env->parts = NULL;
  env->fonts_cap = env->fonts_count = env->parts_cap = env->parts_count = 0;
}

GLAY_Result glay__inline_part_mark(GLAY_InlineEnv * env, const GLAY_Box * box, unsigned flags, GLAY_Error * error) {
  if ((env->parts_count + 1) * 2 > env->parts_cap) {
    size_t cap = env->parts_cap ? env->parts_cap * 2 : 16;
    GLAY_PartSlot * s = (GLAY_PartSlot *)env->a->calloc_fn(env->a->ctx, cap, sizeof *s);
    if (!s) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the parts of a split inline box", NULL);
    }
    for (size_t i = 0; i < env->parts_cap; i++) {
      if (env->parts[i].box) {
        size_t j = (size_t)hash_ptr(env->parts[i].box) & (cap - 1);
        while (s[j].box) {
          j = (j + 1) & (cap - 1);
        }
        s[j] = env->parts[i];
      }
    }
    env->a->free_fn(env->a->ctx, env->parts);
    env->parts = s;
    env->parts_cap = cap;
  }
  {
    size_t j = (size_t)hash_ptr(box) & (env->parts_cap - 1);
    while (env->parts[j].box && env->parts[j].box != box) {
      j = (j + 1) & (env->parts_cap - 1);
    }
    if (!env->parts[j].box) {
      env->parts[j].box = box;
      env->parts_count++;
    }
    env->parts[j].flags |= flags;
  }
  return GLAY_OK;
}

unsigned glay__inline_part_flags(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  if (!env->parts_cap) {
    return 0;
  }
  for (size_t j = (size_t)hash_ptr(box) & (env->parts_cap - 1);; j = (j + 1) & (env->parts_cap - 1)) {
    if (!env->parts[j].box) {
      return 0;
    }
    if (env->parts[j].box == box) {
      return env->parts[j].flags;
    }
  }
}

void glay__inline_parts_clear(GLAY_InlineEnv * env) {
  if (env->parts_cap) {
    memset(env->parts, 0, env->parts_cap * sizeof *env->parts);
  }
  env->parts_count = 0;
}

bool glay__inline_level(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Mode * m = glay_box_mode(box);
  return m == &env->inline_mode || m == &env->text_mode || m == &env->atomic_mode;
}

bool glay__inline_atomic(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->atomic_mode;
}

/* The box after `k` in a walk of an inline formatting context: into an inline box (when `into`), never into an atomic
   inline, which holds its own. */
static const GLAY_Box * ifc_next(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * k, bool into) {
  if (into && glay_box_mode(k) == &env->inline_mode && glay_box_first_child(k)) {
    return glay_box_first_child(k);
  }
  while (k != owner && !glay_box_next_sibling(k)) {
    k = glay_box_parent(k);
  }
  return k == owner ? NULL : glay_box_next_sibling(k);
}

const GLAY_Box * glay__inline_next_atom(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after) {
  const GLAY_Box * k = after ? ifc_next(env, owner, after, false) : glay_box_first_child(owner);
  while (k && glay_box_mode(k) != &env->atomic_mode) {
    k = ifc_next(env, owner, k, true);
  }
  return k;
}

bool glay__inline_text(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->text_mode;
}

bool glay__inline_outside_marker(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay__pseudo_marker(glay_box_pseudo(box)) && !glay__inline_level(env, box);
}

bool glay__inline_owner(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  size_t n = 0;
  bool marker = false;
  while (k && glay__inline_outside_marker(env, k)) {
    marker = true;
    k = glay_box_next_sibling(k);
  }
  if (k) {
    return glay__inline_level(env, k);
  }
  if (glay_box_pseudo(box) != GLAY_PSEUDO_NONE && glay_box_text(box, &n) && n > 0) {
    return true;
  }
  /* A list item with nothing in it but its outside marker: the marker makes its one line box (CSS Lists 3, 3.5: "may
     cause the creation of a new line box"; both pinned browsers make one, the corpus's marker-empty-item). */
  return marker;
}

/* The family list, weight, width and slant of `style` as a query (CSS Fonts 4, 5.1), and its serialization as a key.
   `buf` holds the family names, NUL-terminated, `names` points into it. */
typedef struct Query {
  GFNT_FontQuery q;
  char * buf;
  size_t length, cap;
  const char ** names;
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
}

static GFNT_F16Dot16 fixed(double v) {
  return (GFNT_F16Dot16)(v >= 0 ? v * 65536.0 + 0.5 : v * 65536.0 - 0.5);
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

static GLAY_Result query_of(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, Query * k, GLAY_Error * error) {
  const GLAY_Allocator * a = env->a;
  const GMARK_CSS_Value * fam = gmark_css_computed_root(style, env->p.font_family);
  const GMARK_CSS_Value * w = get(style, env->p.font_weight);
  const GMARK_CSS_Value * wd = get(style, env->p.font_width);
  const GMARK_CSS_Value * st = gmark_css_computed_root(style, env->p.font_style);
  size_t count = 0;
  memset(k, 0, sizeof *k);
  gfnt_fontquery_init(&k->q);
  if (!fam || !w || !wd || !st) {
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed font for a style", "font-family");
  }
  if (fam->kind == GMARK_CSS_VAL_LIST && fam->separator == GMARK_CSS_SEP_COMMA) {
    for (size_t i = 0; i < fam->child_count; i++) {
      if (!family_put(a, k, &fam->children[i])) {
        goto oom;
      }
    }
    count = fam->child_count;
  }
  else {
    if (!family_put(a, k, fam)) {
      goto oom;
    }
    count = 1;
  }
  if (w->kind == GMARK_CSS_VAL_NUMBER || w->kind == GMARK_CSS_VAL_INTEGER) {
    k->q.weight = fixed(w->number);
  }
  if (wd->kind == GMARK_CSS_VAL_PERCENTAGE) {
    k->q.width = fixed(wd->number);
  }
  {
    const GMARK_CSS_Value * s0 = st->kind == GMARK_CSS_VAL_LIST && st->child_count ? &st->children[0] : st;
    if (glay__is_keyword(s0, "italic")) {
      k->q.slant = GFNT_SLANT_ITALIC;
    }
    else if (glay__is_keyword(s0, "oblique")) {
      k->q.slant = GFNT_SLANT_OBLIQUE;
      if (st->kind == GMARK_CSS_VAL_LIST && st->child_count > 1 && st->children[1].kind == GMARK_CSS_VAL_DIMENSION) {
        double deg = 0;
        if (gmark_css_unit_to_canonical(st->children[1].unit, st->children[1].number, &deg)) {
          k->q.oblique_angle = fixed(deg);
          k->q.oblique_angle_set = true;
        }
      }
    }
  }
  {
    /* The key: the names, then the numbers. */
    int32_t nums[4];
    nums[0] = k->q.weight;
    nums[1] = k->q.width;
    nums[2] = (int32_t)k->q.slant;
    nums[3] = k->q.oblique_angle_set ? k->q.oblique_angle : INT32_MIN;
    if (!query_put(a, k, nums, sizeof nums)) {
      goto oom;
    }
  }
  k->names = (const char **)a->calloc_fn(a->ctx, count ? count : 1, sizeof *k->names);
  if (!k->names) {
    goto oom;
  }
  {
    size_t at = 0;
    for (size_t i = 0; i < count; i++) {
      k->names[i] = k->buf + at;
      at += strlen(k->buf + at) + 1;
    }
  }
  k->q.families = k->names;
  k->q.family_count = count;
  return GLAY_OK;
oom:
  query_free(a, k);
  memset(k, 0, sizeof *k);
  return fail(error, GLAY_ERR_OOM, "Out of memory making a font query", NULL);
}

/* The faces `style` is set in, from the cache or the table. `*out` NULL: no face matches. */
static GLAY_Result fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
    GLAY_Error * error) {
  const GLAY_Allocator * a = env->a;
  Query k;
  uint64_t h;
  GLAY_FontEntry e;
  GLAY_Result r;
  *out = NULL;
  if (!env->has_fonts) {
    return GLAY_OK;
  }
  if ((r = query_of(env, style, &k, error)) != GLAY_OK) {
    return r;
  }
  h = hash_bytes(k.buf, k.length);
  if (env->fonts_cap) {
    for (size_t j = (size_t)h & (env->fonts_cap - 1); env->fonts_slots[j].key; j = (j + 1) & (env->fonts_cap - 1)) {
      GLAY_FontSlot * s = &env->fonts_slots[j];
      if (s->hash == h && s->key_length == k.length && memcmp(s->key, k.buf, k.length) == 0) {
        query_free(a, &k);
        *out = s->entry->match.count ? s->entry : NULL;
        return GLAY_OK;
      }
    }
  }
  memset(&e, 0, sizeof e);
  if ((r = env->fonts.match(env->fonts.user, &k.q, &e.match, error)) != GLAY_OK) {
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
    if (gfnt_face_units_per_em(e.match.faces[0], &upem, &fe) != GFNT_OK || !upem ||
        gfnt_face_line_metrics(e.match.faces[0], GFNT_LINE_METRICS_FONT, e.match.variations ? e.match.variations[0] : NULL, &m,
            &fe) != GFNT_OK) {
      query_free(a, &k);
      return fail(error, GLAY_ERR_CORRUPT, "A matched face has no line metrics", "fonts");
    }
    e.ascent = (double)m.ascent / upem;
    e.descent = -(double)m.descent / upem;
    e.gap = (double)m.line_gap / upem;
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
    if ((env->fonts_count + 1) * 2 > env->fonts_cap) {
      size_t cap = env->fonts_cap ? env->fonts_cap * 2 : 16;
      GLAY_FontSlot * s = (GLAY_FontSlot *)a->calloc_fn(a->ctx, cap, sizeof *s);
      if (!s) {
        a->free_fn(a->ctx, kept);
        query_free(a, &k);
        return fail(error, GLAY_ERR_OOM, "Out of memory keeping a font match", NULL);
      }
      for (size_t i = 0; i < env->fonts_cap; i++) {
        if (env->fonts_slots[i].key) {
          size_t j = (size_t)env->fonts_slots[i].hash & (cap - 1);
          while (s[j].key) {
            j = (j + 1) & (cap - 1);
          }
          s[j] = env->fonts_slots[i];
        }
      }
      a->free_fn(a->ctx, env->fonts_slots);
      env->fonts_slots = s;
      env->fonts_cap = cap;
    }
    {
      size_t j = (size_t)h & (env->fonts_cap - 1);
      while (env->fonts_slots[j].key) {
        j = (j + 1) & (env->fonts_cap - 1);
      }
      env->fonts_slots[j].key = k.buf; /* the key's bytes move to the slot */
      env->fonts_slots[j].key_length = k.length;
      env->fonts_slots[j].hash = h;
      env->fonts_slots[j].entry = kept;
      env->fonts_count++;
      k.buf = NULL;
      query_free(a, &k);
      *out = kept->match.count ? kept : NULL;
    }
  }
  return GLAY_OK;
}

/* ---- the values: one reader each, which the checks and the layout share ---- */

/* A reader's verdict: all NULL when layout-inline takes the value; else the feature refused and its step; or, for a
   computed value markup cannot give (its grammar and computation hold no such value), the internal error's message and
   the property it names. */
typedef struct Verdict {
  const char * feature;
  const char * step;
  const char * internal;
  const char * field;
} Verdict;

static Verdict ok_verdict(void) {
  Verdict v = {NULL, NULL, NULL, NULL};
  return v;
}

static Verdict refused(const char * feature, const char * step) {
  Verdict v = {feature, step, NULL, NULL};
  return v;
}

static Verdict impossible(const char * message, const char * field) {
  Verdict v = {NULL, NULL, message, field};
  return v;
}

static bool taken(Verdict v) {
  return !v.feature && !v.internal;
}

/* A verdict delivered: ::GLAY_ERR_INTERNAL for an impossible value, else the refusal's answer. */
static GLAY_Result deliver(Verdict v, GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error) {
  if (v.internal) {
    return fail(error, GLAY_ERR_INTERNAL, v.internal, v.field);
  }
  return v.feature ? refuse(user, v.feature, v.step, error) : GLAY_OK;
}

/* `font-size`: a length of zero or more. Its computed value is an absolute length (CSS Fonts 4, `font-size`), which
   markup gives in px, and never negative. A size of zero is taken: its text takes no room and draws nothing, while its
   letter-spacing and word-spacing still add and a line-height given as a length still counts (CSS 2 §10.8: its
   content area is zero tall and the whole line-height is leading). */
static Verdict read_size(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double * out, bool * clamped) {
  if (!px_of(get(s, env->p.font_size), out, clamped) || *out < 0) {
    *out = 16;
    return impossible("markup gave a font-size that is not a length of zero or more", "font-size");
  }
  return ok_verdict();
}

/* `line-height`. A multiple of a size that takes the used line height past the length unit's range is given as the
   saturated length instead, flagged (design.md §2); without a size (`size` < 0) a multiple is kept as it is. */
static Verdict read_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double size,
    GLAYINLINE_LineHeight * out, bool * clamped) {
  const GMARK_CSS_Value * v = get(s, env->p.line_height);
  double px = 0;
  memset(out, 0, sizeof *out);
  if (glay__is_keyword(v, "normal")) {
    return ok_verdict();
  }
  if (v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER) && v->number >= 0) {
    out->kind = GLAYINLINE_LINE_HEIGHT_MULTIPLE;
    out->value = v->number;
    if (size >= 0) {
      double used = size > 0 ? v->number * size : 0; /* a size-0 box's is 0, whatever the multiple, infinity too */
      if (isinf(v->number) || saturate_px(used, NULL) != used) {
        out->kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
        out->value = saturate_px(used, clamped);
      }
    }
    return ok_verdict();
  }
  if (px_of(v, &px, clamped) && px >= 0) {
    out->kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
    out->value = px;
    return ok_verdict();
  }
  /* CSS Inline 3, `line-height`: the computed value is `normal`, a number or a length, never negative; markup
     computes a percentage, and a calculation with one, to px. */
  return impossible("markup gave a line-height that is not normal, a number or a length of zero or more", "line-height");
}

/* `letter-spacing` and `word-spacing`: `normal` or a length-percentage. CSS Text 4 computes either to "an absolute
   length and/or a percentage", the percentage of the used font size: resolved here against `size`, the box's used
   font size, px (so an inherited percentage is of each box's own size). */
static Verdict read_spacing(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id,
    double size, double * out, bool * clamped) {
  const GMARK_CSS_Value * v = get(s, id);
  bool letter = id == env->p.letter_spacing;
  GLAY_Unit basis, u;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool over = false;
  *out = 0;
  if (glay__is_keyword(v, "normal") || px_of(v, out, clamped)) {
    return ok_verdict();
  }
  *out = 0;
  if (!v || !glay_unit_from_px(size, &basis, &over) ||
      glay_length_resolve(v, &basis, &u, &kind, &over, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return impossible(letter ? "markup gave a letter-spacing that is not normal or a length-percentage"
                             : "markup gave a word-spacing that is not normal or a length-percentage",
        letter ? "letter-spacing" : "word-spacing");
  }
  if (over && clamped) {
    *clamped = true;
  }
  *out = glay_unit_to_px(u);
  return ok_verdict();
}

/* `white-space-collapse` with `text-wrap-mode` (the `white-space` shorthand's longhands that layout-inline takes):
   every collapse value goes with either wrap mode. */
typedef struct WhiteSpace {
  GLAYINLINE_WhiteSpaceCollapse collapse;
  bool no_wrap;
} WhiteSpace;

static Verdict read_white_space(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, WhiteSpace * out) {
  static const struct {
    const char * word;
    GLAYINLINE_WhiteSpaceCollapse collapse;
  } words[] = {
      {"collapse", GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE},
      {"discard", GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD},
      {"preserve", GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE},
      {"preserve-breaks", GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS},
      {"preserve-spaces", GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_SPACES},
      {"break-spaces", GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES},
  };
  const GMARK_CSS_Value * c = get(s, env->p.white_space_collapse);
  const GMARK_CSS_Value * m = get(s, env->p.text_wrap_mode);
  out->collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE;
  out->no_wrap = glay__is_keyword(m, "nowrap");
  if (!out->no_wrap && !glay__is_keyword(m, "wrap")) {
    /* CSS Text 4, `text-wrap-mode`: wrap | nowrap. */
    return impossible("markup gave a text-wrap-mode that is not wrap or nowrap", "text-wrap-mode");
  }
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(c, words[i].word)) {
      out->collapse = words[i].collapse;
      return ok_verdict();
    }
  }
  /* CSS Text 4, `white-space-collapse`: one of its six keywords. */
  return impossible("markup gave a white-space-collapse that is not a keyword of it", "white-space-collapse");
}

/* The baseline-shift and alignment-baseline of an inline box (the `vertical-align` shorthand's longhands, CSS Inline
   3, 4), which both apply: one of layout-inline's alignments, and a shift after it, whose length or percentage is
   kept for the caller to resolve. */
typedef struct Shift {
  GLAYINLINE_Alignment align;
  GLAYINLINE_BaselineShift kind;
  const GMARK_CSS_Value * amount; /* for a length or percentage shift */
} Shift;

static Verdict read_shift(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, Shift * out) {
  const GMARK_CSS_Value * ab = get(s, env->p.alignment_baseline);
  const GMARK_CSS_Value * bs = get(s, env->p.baseline_shift);
  memset(out, 0, sizeof *out);
  out->align = GLAYINLINE_ALIGNMENT_BASELINE;
  out->kind = GLAYINLINE_BASELINE_SHIFT_NONE;
  /* CSS Inline 3, 4.1: the baselines layout-inline aligns by are the alphabetic one (`baseline` is the parent's dominant
     baseline, which glay__inline_check_style() lets be only the alphabetic one) and the edges of the parent's content area
     and its middle. The baseline tables of the others (ideographic, central, mathematical) are layout-inline's to give,
     each refused by name until it does. */
  static const struct {
    const char * word;
    const char * feature;
  } others[] = {
      {"ideographic", "alignment-baseline: ideographic"},
      {"central", "alignment-baseline: central"},
      {"mathematical", "alignment-baseline: mathematical"},
      {"hanging", "alignment-baseline: hanging"},
      {"before-edge", "alignment-baseline: before-edge"},
      {"after-edge", "alignment-baseline: after-edge"},
      {"text-before-edge", "alignment-baseline: text-before-edge"},
      {"text-after-edge", "alignment-baseline: text-after-edge"},
  };
  if (glay__is_keyword(ab, "text-top")) {
    out->align = GLAYINLINE_ALIGNMENT_TEXT_TOP;
  }
  else if (glay__is_keyword(ab, "text-bottom")) {
    out->align = GLAYINLINE_ALIGNMENT_TEXT_BOTTOM;
  }
  else if (glay__is_keyword(ab, "middle")) {
    out->align = GLAYINLINE_ALIGNMENT_MIDDLE;
  }
  else if (!glay__is_keyword(ab, "baseline") && !glay__is_keyword(ab, "alphabetic")) {
    for (size_t i = 0; i < sizeof others / sizeof others[0]; i++) {
      if (glay__is_keyword(ab, others[i].word)) {
        return refused(others[i].feature, "1b");
      }
    }
    /* CSS Inline 3, 4.1: the computed value is one of its keywords. */
    return impossible("markup gave an alignment-baseline that is not a keyword of it", "alignment-baseline");
  }
  if (glay__is_keyword(bs, "sub") || glay__is_keyword(bs, "super")) {
    out->kind = glay__is_keyword(bs, "sub") ? GLAYINLINE_BASELINE_SHIFT_SUB : GLAYINLINE_BASELINE_SHIFT_SUPER;
    return ok_verdict();
  }
  /* CSS Inline 3, 4.2: `top` and `bottom` align the top or bottom of the aligned subtree with the line box's (layout-inline's
     TOP and BOTTOM, which take no alignment); `center` its center with the line box's center, which layout-inline has no
     shift for. */
  if (glay__is_keyword(bs, "top") || glay__is_keyword(bs, "bottom")) {
    out->kind = glay__is_keyword(bs, "top") ? GLAYINLINE_BASELINE_SHIFT_TOP : GLAYINLINE_BASELINE_SHIFT_BOTTOM;
    out->align = GLAYINLINE_ALIGNMENT_BASELINE;
    return ok_verdict();
  }
  if (glay__is_keyword(bs, "center")) {
    return refused("vertical-align: center", "1b");
  }
  {
    GLAY_Unit u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool clamped = false;
    if (!bs || glay_length_resolve(bs, NULL, &u, &kind, &clamped, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
      /* CSS Inline 3, 4.2: the computed value is one of its keywords or a computed length-percentage. */
      return impossible("markup gave a baseline-shift that is not a keyword or a length-percentage", "baseline-shift");
    }
    if (kind == GLAY_LENGTH_RESOLVED && glay_unit_cmp(u, glay_unit_zero()) == 0) {
      return ok_verdict();
    }
    out->kind = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    out->amount = bs;
  }
  return ok_verdict();
}

static bool shifted(const Shift * s) {
  return s->align != GLAYINLINE_ALIGNMENT_BASELINE || s->kind != GLAYINLINE_BASELINE_SHIFT_NONE;
}

bool glay__inline_shifted(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  Shift sh;
  return taken(read_shift(env, style, &sh)) && shifted(&sh);
}

/* `dominant-baseline` (CSS Inline 3, 4.1): which baseline of the box its children's `baseline` aligns to, and the line's
   root baseline. layout-inline aligns by the alphabetic baseline, which `auto` is in horizontal text; the others need its
   baseline tables, and each is refused by name until it has them. */
static Verdict read_dominant(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  static const struct {
    const char * word;
    const char * feature;
  } others[] = {
      {"text-bottom", "dominant-baseline: text-bottom"},
      {"ideographic", "dominant-baseline: ideographic"},
      {"middle", "dominant-baseline: middle"},
      {"central", "dominant-baseline: central"},
      {"mathematical", "dominant-baseline: mathematical"},
      {"hanging", "dominant-baseline: hanging"},
      {"text-top", "dominant-baseline: text-top"},
  };
  const GMARK_CSS_Value * v = get(s, env->p.dominant_baseline);
  if (glay__is_keyword(v, "auto") || glay__is_keyword(v, "alphabetic")) {
    return ok_verdict();
  }
  for (size_t i = 0; i < sizeof others / sizeof others[0]; i++) {
    if (glay__is_keyword(v, others[i].word)) {
      return refused(others[i].feature, "1b");
    }
  }
  return impossible("markup gave a dominant-baseline that is not a keyword of it", "dominant-baseline");
}

/* `text-align-all` and `text-align-last` of a block container. */
static Verdict read_align(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_Align * align,
    GLAYINLINE_AlignLast * last) {
  static const struct {
    const char * word;
    GLAYINLINE_Align align;
    GLAYINLINE_AlignLast last;
  } words[] = {
      {"start", GLAYINLINE_ALIGN_START, GLAYINLINE_ALIGN_LAST_START},
      {"end", GLAYINLINE_ALIGN_END, GLAYINLINE_ALIGN_LAST_END},
      {"left", GLAYINLINE_ALIGN_LEFT, GLAYINLINE_ALIGN_LAST_LEFT},
      {"right", GLAYINLINE_ALIGN_RIGHT, GLAYINLINE_ALIGN_LAST_RIGHT},
      {"center", GLAYINLINE_ALIGN_CENTER, GLAYINLINE_ALIGN_LAST_CENTER},
      {"justify", GLAYINLINE_ALIGN_JUSTIFY, GLAYINLINE_ALIGN_LAST_JUSTIFY},
  };
  const GMARK_CSS_Value * all = get(s, env->p.text_align_all);
  const GMARK_CSS_Value * la = get(s, env->p.text_align_last);
  bool found = false;
  *align = GLAYINLINE_ALIGN_START;
  *last = GLAYINLINE_ALIGN_LAST_AUTO;
  for (size_t i = 0; i < sizeof words / sizeof words[0] && !found; i++) {
    if (glay__is_keyword(all, words[i].word)) {
      *align = words[i].align;
      found = true;
    }
  }
  /* CSS Text 4, `text-align-all` and `text-align-last`: markup computes `match-parent` to the parent's value, with `start` and `end` made `left`
     and `right` by the parent's direction, and `justify-all` sets `justify` on both longhands; what is left is the
     `<string>` of table character alignment. */
  if (!found && all && all->kind == GMARK_CSS_VAL_STRING) {
    return refused("text-align: a string (character alignment in a table column)", "7");
  }
  if (!found) {
    return impossible("markup gave a text-align-all that is not a keyword of it or a string", "text-align-all");
  }
  if (glay__is_keyword(la, "auto")) {
    return ok_verdict();
  }
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(la, words[i].word)) {
      *last = words[i].last;
      return ok_verdict();
    }
  }
  return impossible("markup gave a text-align-last that is not a keyword of it", "text-align-last");
}

/* `text-indent`: a length-percentage (against the content box's inline size), `hanging`, `each-line`. */
static Verdict read_indent(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_Unit * basis,
    double * out, bool * hanging, bool * each_line, bool * clamped) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.text_indent);
  const GMARK_CSS_Value * length = NULL;
  *out = 0;
  *hanging = false;
  *each_line = false;
  if (!v) {
    return impossible("markup gave no text-indent", "text-indent");
  }
  if (v->kind == GMARK_CSS_VAL_LIST && v->separator == GMARK_CSS_SEP_SPACE) {
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * c = &v->children[i];
      if (glay__is_keyword(c, "hanging")) {
        *hanging = true;
      }
      else if (glay__is_keyword(c, "each-line")) {
        *each_line = true;
      }
      else {
        length = c;
      }
    }
  }
  else {
    length = v;
  }
  {
    GLAY_Unit u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool over = false;
    double px = 0;
    if (length && px_of(length, &px, clamped)) {
      *out = px;
      return ok_verdict();
    }
    if (!length || glay_length_resolve(length, basis, &u, &kind, &over, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
      /* CSS Text 4, `text-indent`: the computed value is a length-percentage, with any of its keywords. */
      return impossible("markup gave a text-indent that is not a length-percentage with its keywords", "text-indent");
    }
    if (kind == GLAY_LENGTH_RESOLVED) {
      *out = glay_unit_to_px(u);
      if (over && clamped) {
        *clamped = true;
      }
    }
  }
  return ok_verdict();
}

static bool cloned(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  return glay__is_keyword(get(s, env->p.box_decoration_break), "clone");
}

/* ---- the checks ---- */

GLAY_Result glay__inline_check_style(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, bool * settable, GLAY_Error * error) {
  Verdict v[5];
  double size, d;
  GLAYINLINE_LineHeight lh;
  WhiteSpace ws;
  Shift sh;
  const GLAY_FontEntry * fe = NULL;
  GLAY_Result r;
  *settable = false;
  if (!env->has_fonts) {
    return refuse(user, "inline content (no fonts given)", "-", error);
  }
  if ((r = fonts_for(env, style, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return refuse(user, "font-family: no face matches", "-", error);
  }
  v[0] = read_size(env, style, &size, NULL);
  v[1] = read_line_height(env, style, -1, &lh, NULL);
  v[2] = read_spacing(env, style, env->p.letter_spacing, size, &d, NULL);
  v[3] = read_spacing(env, style, env->p.word_spacing, size, &d, NULL);
  v[4] = read_white_space(env, style, &ws);
  for (size_t i = 0; i < 5; i++) {
    if ((r = deliver(v[i], refuse, user, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = deliver(read_shift(env, style, &sh), refuse, user, error)) != GLAY_OK ||
      (r = deliver(read_dominant(env, style), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  *settable = true;
  return GLAY_OK;
}

GLAY_Result glay__inline_check_container(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_InlineRefuseFn refuse, void * user, bool * settable, GLAY_Error * error) {
  GLAYINLINE_Align align;
  GLAYINLINE_AlignLast last;
  double indent;
  bool hanging, each;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  *settable = false;
  if (gmark_css_flow_axis(flow, true) != GMARK_CSS_AXIS_HORIZONTAL) {
    return refuse(user, "inline layout in a vertical writing mode", "3.3", error);
  }
  if ((r = glay__inline_check_style(env, style, refuse, user, settable, error)) != GLAY_OK || !*settable) {
    return r;
  }
  /* CSS Writing Modes 4, 2.2: on a block container, `embed` and `isolate` do nothing (its paragraph is already
     isolated); `bidi-override` and `isolate-override` override its content and `plaintext` sets each paragraph's
     direction from its text, which layout-inline is not asked to do. */
  {
    const GMARK_CSS_Value * ub = get(style, env->p.unicode_bidi);
    if (!(glay__is_keyword(ub, "normal") || glay__is_keyword(ub, "embed") || glay__is_keyword(ub, "isolate")) &&
        (r = refuse(user, "unicode-bidi", "3", error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = deliver(read_align(env, style, &align, &last), refuse, user, error)) != GLAY_OK ||
      (r = deliver(read_indent(env, style, &zero, &indent, &hanging, &each, NULL), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

static double used_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_FontEntry * f,
    double size, bool * clamped);

GLAY_Result glay__inline_check_nested(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * child, bool box, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error) {
  GLAY_Result r;
  /* CSS Writing Modes 4, 2.2: an inline box's embedding or isolation is a bidi control around its content, which the
     paragraph is not given. */
  if (box && !glay__is_keyword(get(child, env->p.unicode_bidi), "normal") &&
      (r = refuse(user, "unicode-bidi", "3", error)) != GLAY_OK) {
    return r;
  }
  /* The paragraph's white space is its block container's: layout-inline sets one for the whole paragraph. */
  if ((!same(get(container, env->p.white_space_collapse), get(child, env->p.white_space_collapse)) ||
          !same(get(container, env->p.text_wrap_mode), get(child, env->p.text_wrap_mode))) &&
      (r = refuse(user, "white-space: an inline box's other than its block container's", "1b", error)) != GLAY_OK) {
    return r;
  }
  if (parent && parent != child) {
    /* An inline box's own line box contribution (its strut, CSS 2 §10.8.1) is made by its own text, which layout-inline
       sets; on a line where it has none, only what is inside it counts. That is the same when what is inside it has its
       font, its line height and its baseline; anything else would be a line box layout-inline cannot make. */
    bool differ = false;
    const GLAY_FontEntry * fp = NULL, * fc = NULL;
    double sp = 0, sc = 0;
    Shift s;
    if ((r = fonts_for(env, parent, &fp, error)) != GLAY_OK || (r = fonts_for(env, child, &fc, error)) != GLAY_OK) {
      return r;
    }
    /* The same face metrics, size and used line height: a bold or italic face of the same metrics is the same box. A
       style with no face is refused where it is checked itself. */
    if (fp && fc) {
      read_size(env, parent, &sp, NULL);
      read_size(env, child, &sc, NULL);
      differ = fp->ascent != fc->ascent || fp->descent != fc->descent || fp->gap != fc->gap || sp != sc ||
               used_line_height(env, parent, fp, sp, NULL) != used_line_height(env, child, fc, sc, NULL);
    }
    if (!differ && taken(read_shift(env, child, &s))) {
      differ = shifted(&s);
    }
    if (differ && (r = refuse(user, "an inline box in another of a different font, line-height or vertical-align", "1b",
                       error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_check_marker(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse, void * user,
    GLAY_Error * error) {
  GLAY_Result r;
  /* A marker's content is one span, its text, so an isolate around it is the isolate around that span, which
     layout-inline opens (CSS Lists 3, 3.1: the UA sheet's `unicode-bidi: isolate`). An embedding or override would be
     too, but reorders what the marker's direction does not, and no sheet sets one: refused as an inline box's is. */
  const GMARK_CSS_Value * ub = get(style, env->p.unicode_bidi);
  if (!glay__is_keyword(ub, "normal") && !glay__is_keyword(ub, "isolate") &&
      (r = refuse(user, "unicode-bidi", "3", error)) != GLAY_OK) {
    return r;
  }
  return glay__inline_check_nested(env, container, parent, style, false, refuse, user, error);
}

GLAY_Result glay__inline_check_atomic(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * container,
    const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * shifted_box, const GMARK_CSS_Computed_Style * style,
    GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error) {
  bool settable = false;
  GLAY_Result r;
  /* Its own: the font its percentage vertical-align and line height are read from, its vertical-align and its dominant
     baseline, which its content inherits. */
  if ((r = glay__inline_check_style(env, style, refuse, user, &settable, error)) != GLAY_OK || !settable) {
    return r;
  }
  /* In a shifted inline box it would move with the box's baseline; on a line where the box has no text of its own,
     layout-inline has nothing that carries that baseline (the box's strut, CSS 2 §10.8.1, is made by its text). */
  if (shifted_box && (r = refuse(user, "an atomic inline in an inline box whose vertical-align moves it", "1b", error)) != GLAY_OK) {
    return r;
  }
  if (parent && parent != container) {
    /* The same reason for the inline box's own line box contribution: it is the block container's strut's only when the
       box has the container's font metrics, size and used line height. */
    const GLAY_FontEntry * fp = NULL, * fc = NULL;
    double sp = 0, sc = 0;
    if ((r = fonts_for(env, parent, &fp, error)) != GLAY_OK || (r = fonts_for(env, container, &fc, error)) != GLAY_OK) {
      return r;
    }
    if (fp && fc) {
      read_size(env, parent, &sp, NULL);
      read_size(env, container, &sc, NULL);
      if ((fp->ascent != fc->ascent || fp->descent != fc->descent || fp->gap != fc->gap || sp != sc ||
              used_line_height(env, parent, fp, sp, NULL) != used_line_height(env, container, fc, sc, NULL)) &&
          (r = refuse(user, "an atomic inline in an inline box of a different font or line-height from its block container's",
               "1b", error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

bool glay__inline_has_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow) {
  const GLAY_FlowProps * fp = env->flow;
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  GLAY_Unit one = glay_unit_from_px_int(1 << 20, NULL);
  bool clamped = false;
  /* Read twice against two bases: a percentage that is not zero is nonzero against one of them. */
  for (int i = 0; i < 2; i++) {
    GLAY_Unit basis = i ? one : glay_unit_zero();
    if (glay__read_padding_border(fp, style, flow, basis, &pad, &bor, &clamped, NULL) != GLAY_OK ||
        glay__read_margins(fp, style, flow, basis, &ms, &me, &bs, &be, &clamped, NULL) != GLAY_OK) {
      return true;
    }
    if (glay_unit_cmp(pad.inline_start, glay_unit_zero()) || glay_unit_cmp(pad.inline_end, glay_unit_zero()) ||
        glay_unit_cmp(bor.inline_start, glay_unit_zero()) || glay_unit_cmp(bor.inline_end, glay_unit_zero()) ||
        glay_unit_cmp(ms.value, glay_unit_zero()) || glay_unit_cmp(me.value, glay_unit_zero())) {
      return true;
    }
  }
  return false;
}

bool glay__inline_collapsible(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const char * text, size_t length) {
  const GMARK_CSS_Value * c = get(style, env->p.white_space_collapse);
  bool spaces = glay__is_keyword(c, "collapse") || glay__is_keyword(c, "discard") || glay__is_keyword(c, "preserve-breaks");
  bool breaks = glay__is_keyword(c, "collapse") || glay__is_keyword(c, "discard");
  if (!spaces) {
    return false;
  }
  /* The document white space characters (CSS Text 3, 4): space, tab, the segment break (line feed), and a carriage
     return, which is treated as a space. */
  for (size_t i = 0; i < length; i++) {
    char ch = text[i];
    if (ch == '\n' ? !breaks : (ch != ' ' && ch != '\t' && ch != '\r')) {
      return false;
    }
  }
  return true;
}

/* ---- the layout ---- */

/* What a paragraph's line fragments keep: the paragraph and its layout, whose runs place the glyphs, and what both
   point into. One reference per line fragment. */
typedef struct Holder {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
  bool laid_out;
  char * text;
  size_t text_length;
  GLAYINLINE_TextSpan * spans;
  GLAYINLINE_InlineObject * objects;
  GFNT_ShapeFeature * features; /* the spans' `font-variant-numeric` features, NUMERIC_MAX for each span; NULL: none */
  GLAYINLINE_TextStyle strut;
} Holder;

static void holder_release(void * p) {
  Holder * h = (Holder *)p;
  if (!h || gcu_atomic_size_fetch_sub(&h->refs, 1) != 1) {
    return;
  }
  if (h->laid_out) {
    glayinline_layout_free(&h->layout);
  }
  glayinline_paragraph_free(h->paragraph);
  h->a->free_fn(h->a->ctx, h->text);
  h->a->free_fn(h->a->ctx, h->spans);
  h->a->free_fn(h->a->ctx, h->objects);
  h->a->free_fn(h->a->ctx, h->features);
  h->a->free_fn(h->a->ctx, h);
}

/* What a line's fragment carries: its paragraph, held, and which line of it it is. */
typedef struct LineRef {
  Holder * h;
  size_t line;
} LineRef;

static void lineref_release(void * p) {
  LineRef * ref = (LineRef *)p;
  Holder * h = ref->h;
  h->a->free_fn(h->a->ctx, ref);
  holder_release(h);
}

const GLAYINLINE_Line * glay__inline_fragment_line(const GLAY_Fragment * fragment, const char ** text, size_t * length) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  if (!ref) {
    return NULL;
  }
  if (text) {
    *text = ref->h->text;
  }
  if (length) {
    *length = ref->h->text_length;
  }
  return &ref->h->layout.lines[ref->line];
}

/* An inline box of the paragraph: an element's inline box, or an inline ::before or ::after. */
typedef struct Elem {
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  size_t parent; /* SIZE_MAX: the root inline box */
  size_t first, last; /* its spans */
  bool object;        /* empty: its one span is an object as long as its edges */
  bool tail;          /* a pseudo-element's inline box: its text follows its children (its ::marker) */
  bool cloned;        /* box-decoration-break: clone */
  bool start_on, end_on; /* its start and end edges are drawn (not the inner side of a split under slice) */
  double ms, me;      /* inline-start and inline-end margins, px */
  double bps, bpe;    /* border and padding at the inline start and end, px */
  double block_before, block_after; /* border and padding at the block start and end, px */
  size_t shift_owner; /* the inline box whose shift moves its baseline: itself or an ancestor; SIZE_MAX none */
  Shift shift;
  const GLAY_FontEntry * font;
  double size;
  double line_height; /* used, px */
  size_t rf, rl;      /* on the line being made: its logically first and last runs, SIZE_MAX none */
} Elem;

typedef struct SpanInfo {
  size_t start, end; /* bytes */
  size_t owner;      /* the innermost inline box, SIZE_MAX the root */
  const GMARK_CSS_Computed_Style * style;
  size_t atom;       /* the atomic inline it holds, SIZE_MAX none */
  const GLAY_Box * marker; /* the outside ::marker whose line box contribution it is, NULL none */
  bool own_shift;    /* an atomic inline set off the baseline of the box it is in */
} SpanInfo;

typedef struct Build {
  GLAY_InlineEnv * env;
  const GLAY_Allocator * a;
  const GMARK_CSS_Flow * flow;
  GLAY_Unit content_inline;
  bool * clamped;
  char * text;
  size_t length, cap;
  SpanInfo * info;
  size_t count, scap;
  Elem * elems;
  size_t ecount, ecap;
  double root_size; /* the block container's font size, px */
  const GMARK_CSS_Computed_Style * root_style;
  const GLAY_InlineAtom * atoms;
  size_t atom_count, atom_next;
  int pass; /* 0: laid out; 1, 2: measured, each atomic inline its min-content or max-content contribution long */
} Build;

/* `p` grown to hold `need` items of `size` (doubling), or `p` unchanged with `*r` set when it cannot be. */
static void * grow(const GLAY_Allocator * a, void * p, size_t * cap, size_t need, size_t size, GLAY_Result * r,
    GLAY_Error * error) {
  size_t c = *cap ? *cap : 16;
  void * q;
  *r = GLAY_OK;
  if (need <= *cap) {
    return p;
  }
  while (c < need) {
    if (c > SIZE_MAX / 2 / size) {
      *r = fail(error, GLAY_ERR_OOM, "An inline formatting context is too large to hold", NULL);
      return p;
    }
    c *= 2;
  }
  q = a->realloc_fn(a->ctx, p, c * size);
  if (!q) {
    *r = fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
    return p;
  }
  *cap = c;
  return q;
}

static GLAY_Result add_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
    GLAY_Error * error) {
  GLAY_Result r;
  if ((uint64_t)b->length + length > b->env->max_text_bytes) {
    return fail(error, GLAY_ERR_LIMIT, "An inline formatting context has more text than the limit allows", "max_text_bytes");
  }
  b->text = (char *)grow(b->a, b->text, &b->cap, b->length + length + 1, 1, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  b->info = (SpanInfo *)grow(b->a, b->info, &b->scap, b->count + 1, sizeof *b->info, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  memcpy(b->text + b->length, text, length);
  b->info[b->count].start = b->length;
  b->info[b->count].end = b->length + length;
  b->info[b->count].owner = owner;
  b->info[b->count].style = style;
  b->info[b->count].atom = SIZE_MAX;
  b->info[b->count].marker = NULL;
  b->info[b->count].own_shift = false;
  b->length += length;
  b->count++;
  return GLAY_OK;
}

/* The used line height, px (CSS 2 §10.8.1; `normal` is the first face's ascent, descent and line gap), saturated
   (design.md §2). */
static double used_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_FontEntry * f,
    double size, bool * clamped) {
  GLAYINLINE_LineHeight lh;
  read_line_height(env, s, size, &lh, clamped);
  if (lh.kind == GLAYINLINE_LINE_HEIGHT_MULTIPLE) {
    return lh.value * size;
  }
  if (lh.kind == GLAYINLINE_LINE_HEIGHT_LENGTH) {
    return lh.value;
  }
  return saturate_px((f->ascent + f->descent + f->gap) * size, clamped);
}

static GLAY_Result enter(Build * b, const GLAY_Box * box, size_t parent, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  GLAY_InlineEnv * env = b->env;
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  unsigned parts = glay__inline_part_flags(env, box);
  Elem * e;
  GLAY_Result r;
  b->elems = (Elem *)grow(b->a, b->elems, &b->ecap, b->ecount + 1, sizeof *b->elems, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  e = &b->elems[b->ecount];
  memset(e, 0, sizeof *e);
  e->box = box;
  e->style = s;
  e->parent = parent;
  e->first = b->count;
  e->rf = e->rl = SIZE_MAX;
  e->cloned = cloned(env, s);
  e->start_on = e->cloned || !(parts & GLAY_PART_PREV);
  e->end_on = e->cloned || !(parts & GLAY_PART_NEXT);
  /* An inline box's inline-axis margins, border and padding take room on its line (CSS 2 §10.3.1: an `auto` margin is
     0); percentages are of the containing block's inline size, the block container's content box. */
  if ((r = glay__read_padding_border(env->flow, s, b->flow, b->content_inline, &pad, &bor, b->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(env->flow, s, b->flow, b->content_inline, &ms, &me, &bs, &be, b->clamped, error)) != GLAY_OK) {
    return r;
  }
  e->ms = glay_unit_to_px(ms.value);
  e->me = glay_unit_to_px(me.value);
  e->bps = glay_unit_to_px(glay_unit_add(pad.inline_start, bor.inline_start, b->clamped));
  e->bpe = glay_unit_to_px(glay_unit_add(pad.inline_end, bor.inline_end, b->clamped));
  e->block_before = glay_unit_to_px(glay_unit_add(pad.block_start, bor.block_start, b->clamped));
  e->block_after = glay_unit_to_px(glay_unit_add(pad.block_end, bor.block_end, b->clamped));
  if ((r = fonts_for(env, s, &e->font, error)) != GLAY_OK) {
    return r;
  }
  if (!e->font) {
    return fail(error, GLAY_ERR_INTERNAL, "An inline box whose font matches no face was generated", "font-family");
  }
  read_size(env, s, &e->size, b->clamped);
  e->line_height = used_line_height(env, s, e->font, e->size, b->clamped);
  read_shift(env, s, &e->shift);
  e->shift_owner = shifted(&e->shift) ? b->ecount : parent == SIZE_MAX ? SIZE_MAX : b->elems[parent].shift_owner;
  b->ecount++;
  return GLAY_OK;
}

static GLAY_Result leave(Build * b, size_t i, GLAY_Error * error) {
  Elem * e = &b->elems[i];
  if (e->tail) {
    /* An inline ::before or ::after: its content is its text, after its ::marker when it is a list item. */
    size_t n = 0;
    const char * t = glay_box_text(e->box, &n);
    GLAY_Result r = t && n ? add_span(b, t, n, e->style, i, error) : GLAY_OK;
    if (r != GLAY_OK) {
      return r;
    }
    e = &b->elems[i];
  }
  if (b->count == e->first) {
    /* Empty: an object as long as its edges, which takes no part in line breaking (it goes where the text around it
       would break), so the box is on the line its place in the text is (CSS 2 §10.8: an empty inline box still has
       its margins, borders, padding and line height). */
    GLAY_Result r = add_span(b, "\xEF\xBF\xBC", 3, e->style, i, error);
    if (r != GLAY_OK) {
      return r;
    }
    b->elems[i].object = true;
  }
  b->elems[i].last = b->count - 1;
  return GLAY_OK;
}

/* The outside ::marker whose list item's first line box is this inline formatting context's first: the list item's own
   (its marker is its first child), or its first in-flow child's when that is the anonymous block box holding the inline
   content it starts with. A first line inside a block-level descendant is that descendant's, which the marker is
   aligned with but does not join (design.md §12, list markers). NULL: none. */
static const GLAY_Box * hosted_marker(const GLAY_InlineEnv * env, const GLAY_Box * owner) {
  const GLAY_Box * k = glay_box_first_child(owner);
  const GLAY_Box * parent = glay_box_parent(owner);
  if (k && glay__inline_outside_marker(env, k)) {
    return k;
  }
  if (glay_box_anonymous(owner) && parent && (k = glay_box_first_child(parent)) != NULL && glay__inline_outside_marker(env, k) &&
      glay_box_next_sibling(k) == owner) {
    return k;
  }
  return NULL;
}

/* Every inline-level box under `owner`, in tree order, as spans. */
static GLAY_Result collect(Build * b, const GLAY_Box * owner, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GLAY_Box * k = glay_box_first_child(owner);
  const GLAY_Box * m = hosted_marker(env, owner);
  size_t cur = SIZE_MAX;
  size_t n = 0;
  const char * t;
  GLAY_Result r;
  if (m && (t = glay_box_text(m, &n)) != NULL && n) {
    /* The outside marker's part in the first line box: an object of no advance, as tall as the marker's own line (CSS
       Lists 3, 3.5: its size "may affect ... the height of its first line box"), at the paragraph's start. */
    if ((r = add_span(b, "\xEF\xBF\xBC", 3, b->root_style, SIZE_MAX, error)) != GLAY_OK) {
      return r;
    }
    b->info[b->count - 1].marker = m;
  }
  while (k) {
    bool descend = false;
    if (glay__inline_outside_marker(env, k)) {
      /* Placed by its list item, outside it (block.c); its line box contribution is the object above. */
    }
    else if (glay__inline_text(env, k)) {
      t = glay_box_text(k, &n);
      if (t && n && (r = add_span(b, t, n, (const GMARK_CSS_Computed_Style *)glay_box_style(k), cur, error)) != GLAY_OK) {
        return r;
      }
    }
    else if (glay_box_mode(k) == &env->atomic_mode) {
      /* An atomic inline (CSS 2 §9.2.2): one object in its paragraph, in the style of the box it is in, its content
         its own. */
      if (b->atom_next >= b->atom_count || b->atoms[b->atom_next].box != k) {
        return fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
      }
      if ((r = add_span(b, "\xEF\xBF\xBC", 3, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, cur, error)) != GLAY_OK) {
        return r;
      }
      b->info[b->count - 1].atom = b->atom_next++;
    }
    else if (glay_box_mode(k) == &env->inline_mode) {
      if ((r = enter(b, k, cur, error)) != GLAY_OK) {
        return r;
      }
      cur = b->ecount - 1;
      if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
        /* An inline ::before, ::after or ::marker: its content is its text, which leave() adds after its children (an
           inline list item ::before's ::marker). */
        b->elems[cur].tail = true;
        descend = glay_box_first_child(k) != NULL;
      }
      else if (glay_box_first_child(k)) {
        descend = true;
      }
      if (!descend) {
        if ((r = leave(b, cur, error)) != GLAY_OK) {
          return r;
        }
        cur = b->elems[cur].parent;
      }
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "A block-level box among inline-level ones", NULL);
    }
    if (descend) {
      k = glay_box_first_child(k);
      continue;
    }
    while (k && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
      if (k == owner) {
        k = NULL;
        break;
      }
      if ((r = leave(b, cur, error)) != GLAY_OK) {
        return r;
      }
      cur = b->elems[cur].parent;
    }
    if (k) {
      k = glay_box_next_sibling(k);
    }
  }
  if (glay_box_pseudo(owner) != GLAY_PSEUDO_NONE && (t = glay_box_text(owner, &n)) != NULL && n) {
    /* A pseudo-element's block box whose content is its text (after its ::marker, when it is a list item). */
    return add_span(b, t, n, (const GMARK_CSS_Computed_Style *)glay_box_style(owner), SIZE_MAX, error);
  }
  return GLAY_OK;
}

/* `font-variant-numeric` (CSS Fonts 4, 6.7): each value its OpenType feature, on for the whole span. At most one of each
   of the figure, spacing and fraction pairs, and ordinal and slashed-zero, so five. */
enum { NUMERIC_MAX = 5 };

static const struct {
  const char * word;
  GFNT_Tag tag;
} numeric_values[] = {
    {"lining-nums", GFNT_TAG('l', 'n', 'u', 'm')},
    {"oldstyle-nums", GFNT_TAG('o', 'n', 'u', 'm')},
    {"proportional-nums", GFNT_TAG('p', 'n', 'u', 'm')},
    {"tabular-nums", GFNT_TAG('t', 'n', 'u', 'm')},
    {"diagonal-fractions", GFNT_TAG('f', 'r', 'a', 'c')},
    {"stacked-fractions", GFNT_TAG('a', 'f', 'r', 'c')},
    {"ordinal", GFNT_TAG('o', 'r', 'd', 'n')},
    {"slashed-zero", GFNT_TAG('z', 'e', 'r', 'o')},
};

/* The values of `font-variant-numeric` in `s`, one bit each by numeric_values[]; 0 for `normal`. */
static unsigned read_numeric(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = get(s, env->p.font_variant_numeric);
  unsigned mask = 0;
  size_t n = v ? (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1) : 0;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    for (size_t j = 0; j < sizeof numeric_values / sizeof numeric_values[0]; j++) {
      if (glay__is_keyword(k, numeric_values[j].word)) {
        mask |= 1u << j;
      }
    }
  }
  return mask;
}

/* The features of `mask` in `out` (NUMERIC_MAX long), and how many. */
static size_t numeric_features(unsigned mask, GFNT_ShapeFeature * out) {
  size_t n = 0;
  for (size_t j = 0; j < sizeof numeric_values / sizeof numeric_values[0] && n < NUMERIC_MAX; j++) {
    if (mask & (1u << j)) {
      out[n].tag = numeric_values[j].tag;
      out[n].value = 1;
      out[n].start = 0;
      out[n].end = GFNT_SHAPE_END;
      n++;
    }
  }
  return n;
}

/* How text in `style` is set, without what depends on its place in the paragraph (edges, shift, features). */
static GLAY_Result text_style(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextStyle * out,
    bool * clamped, GLAY_Error * error) {
  const GLAY_FontEntry * f = NULL;
  GLAY_Result r = fonts_for(env, s, &f, error);
  memset(out, 0, sizeof *out);
  if (r != GLAY_OK) {
    return r;
  }
  if (!f) {
    return fail(error, GLAY_ERR_INTERNAL, "Text whose font matches no face was generated", "font-family");
  }
  out->faces = f->match.faces;
  out->face_count = f->match.count;
  out->face_variations = f->match.variations;
  read_size(env, s, &out->size, clamped);
  read_line_height(env, s, out->size, &out->line_height, clamped);
  read_spacing(env, s, env->p.letter_spacing, out->size, &out->letter_spacing, clamped);
  read_spacing(env, s, env->p.word_spacing, out->size, &out->word_spacing, clamped);
  return GLAY_OK;
}

/* A shift's alignment, selector and value for layout-inline: a length or percentage (of the shifted box's line height,
   CSS Inline 3, 4.3) resolved here. */
static void shift_to(const Build * b, const Elem * e, GLAYINLINE_Alignment * align, GLAYINLINE_BaselineShift * kind,
    double * value, bool * clamped) {
  double parent = e->parent == SIZE_MAX ? b->root_size : b->elems[e->parent].size;
  *align = e->shift.align;
  *kind = e->shift.kind;
  *value = 0;
  /* CSS Inline 3, 4.2 (baseline-shift): sub lowers by the offset for subscripts of the parent's box and super raises
     by the one for superscripts, which, without using the parent's font metrics, are a fifth and a third of the
     parent's used font-size. Given to layout-inline as lengths, because it takes them from the box's own size. */
  if (e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUB || e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUPER) {
    *kind = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    *value = e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUB ? -parent / 5 : parent / 3;
    return;
  }
  if (e->shift.kind == GLAYINLINE_BASELINE_SHIFT_LENGTH) {
    GLAY_Unit basis, u;
    GLAY_LengthKind lk = GLAY_LENGTH_NOT_LENGTH;
    double px = 0;
    if (px_of(e->shift.amount, &px, clamped)) {
      *value = px;
      return;
    }
    if (glay_unit_from_px(e->line_height, &basis, clamped) &&
        glay_length_resolve(e->shift.amount, &basis, &u, &lk, clamped, NULL) == GLAY_OK && lk == GLAY_LENGTH_RESOLVED) {
      *value = glay_unit_to_px(u);
    }
  }
}

static GLAY_Result to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error) {
  GLAY_Result g;
  switch (r) {
  case GLAYINLINE_ERR_OOM:
    g = GLAY_ERR_OOM;
    break;
  case GLAYINLINE_ERR_LIMIT:
    g = GLAY_ERR_LIMIT;
    break;
  case GLAYINLINE_ERR_UNSUPPORTED:
    g = GLAY_ERR_UNSUPPORTED;
    break;
  case GLAYINLINE_ERR_CORRUPT:
  case GLAYINLINE_ERR_FORMAT:
    g = GLAY_ERR_CORRUPT;
    break;
  default:
    g = GLAY_ERR_INTERNAL;
    break;
  }
  return fail(error, g, e->message ? e->message : "layout-inline failed", "layout-inline");
}

static GLAYINLINE_Result one_box(void * ctx, double top, double height, GLAYINLINE_Segment * segments, size_t capacity,
    size_t * count, double * next_top) {
  (void)top;
  (void)height;
  if (!capacity) {
    return GLAYINLINE_ERR_LIMIT;
  }
  /* No floats until step 7: every line box is the content box's inline size. */
  segments[0].start = 0;
  segments[0].width = *(const double *)ctx;
  *count = 1;
  *next_top = 0; /* no hint */
  return GLAYINLINE_OK;
}

static bool even(const GLAYINLINE_LineRun * r) {
  return (r->level & 1) == 0;
}

/* Where the runs of a line are, by span: what the edges at a run's two ends are made of. */
typedef struct LineView {
  const GLAYINLINE_Line * line;
  const SpanInfo * info;
  bool phantom; /* CSS 2 §9.4.2: the line is zero height, and so is every inline box on it */
  double resolution; /* the paragraph's grid step, glayinline_paragraph_resolution() */
} LineView;

/* Whether `r` is the logically first run of its span on the line, and the span begins on it. */
static bool holds_first(const LineView * v, const GLAYINLINE_LineRun * r) {
  const SpanInfo * s = &v->info[r->span];
  if (s->start < v->line->start) {
    return false;
  }
  for (size_t k = 0; k < v->line->run_count; k++) {
    const GLAYINLINE_LineRun * o = &v->line->runs[k];
    if (o->span == r->span && o->start < r->start) {
      return false;
    }
  }
  return true;
}

/* Whether `r` is the logically last run of its span on the line that does not hang, and the span ends on it. */
static bool holds_last(const LineView * v, const GLAYINLINE_LineRun * r) {
  const SpanInfo * s = &v->info[r->span];
  if (s->end > v->line->end || r->hanging) {
    return false;
  }
  for (size_t k = 0; k < v->line->run_count; k++) {
    const GLAYINLINE_LineRun * o = &v->line->runs[k];
    if (o->span == r->span && !o->hanging && o->start > r->start) {
      return false;
    }
  }
  return true;
}

static bool line_first(const LineView * v, const GLAYINLINE_LineRun * r) {
  for (size_t k = 0; k < v->line->run_count; k++) {
    if (v->line->runs[k].start < r->start) {
      return false;
    }
  }
  return true;
}

static bool line_last(const LineView * v, const GLAYINLINE_LineRun * r) {
  if (r->hanging) {
    return false;
  }
  for (size_t k = 0; k < v->line->run_count; k++) {
    if (!v->line->runs[k].hanging && v->line->runs[k].start > r->start) {
      return false;
    }
  }
  return true;
}

/* Whether inline box `x` draws its start edge (its margin, border and padding) at run `r`: where its content begins,
   and, cloned, at the start of every line it continues on (layout-inline's edge_start, clone_edge_start and
   carry_edge_start). */
static bool draws_start(const Elem * x, size_t i, bool hf, bool lf) {
  if (x->object || !x->start_on) {
    return false;
  }
  if (x->first == i) {
    return hf || (lf && x->cloned);
  }
  return x->cloned && lf && x->first < i && i <= x->last;
}

static bool draws_end(const Elem * x, size_t i, bool hl, bool ll) {
  if (x->object || !x->end_on) {
    return false;
  }
  if (x->last == i) {
    return hl || (ll && x->cloned);
  }
  return x->cloned && ll && x->first <= i && i < x->last;
}

/* Whether an edge layout-inline drew, `drawn`, is the one layout composed, `whole`, summed from `terms` boxes' edges.
   layout-inline holds every length on its paragraph's grid (layout-inline's documentation/design.md §3: a length goes
   in as n = round-half-away(v * s) and comes out as n / s, a step of glayinline_paragraph_resolution()), and an edge
   layout gives it is a whole 1/64 px (design.md §12), which is not on that grid in general: 59.796875 px comes back as
   59.8 at a step of 1/100. Each of the lengths a drawn edge is summed from (a span's edge_start, its carry and clone
   edges, the edge_after of each unit the run takes) is rounded once, and each holds at least one of the boxes layout
   counted, so the edge is within half a step a box of layout's sum; past that it is an edge layout did not compose.
   The few ulps a double sum leaves are allowed besides. */
static bool near(double whole, double drawn, size_t terms, double resolution) {
  double d = whole - drawn;
  double m = (whole < 0 ? -whole : whole) + (drawn < 0 ? -drawn : drawn) + 1;
  return (d < 0 ? -d : d) <= (double)terms * resolution / 2 + m * 1e-9;
}

/* Whether a line is phantom (CSS 2 §9.4.2): no text but collapsible white space, no preserved white space, no inline
   box with a nonzero margin, border or padding, no other content. Such a line box is treated as zero height, and as
   not there for margin collapsing. */
static bool phantom(const Build * b, const char * text, const GLAYINLINE_Line * l, GLAYINLINE_WhiteSpaceCollapse ws) {
  /* Preserve-spaces keeps a segment break as a space, which is preserved white space too. */
  bool spaces_kept = ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES ||
      ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_SPACES;
  bool breaks_kept = spaces_kept || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS;
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * r = &l->runs[k];
    const SpanInfo * s = &b->info[r->span];
    if (r->edge_before != 0 || r->edge_after != 0 || s->atom != SIZE_MAX) {
      return false;
    }
    if (s->owner != SIZE_MAX && b->elems[s->owner].object && b->elems[s->owner].first == r->span) {
      const Elem * e = &b->elems[s->owner];
      if ((e->start_on && (e->ms != 0 || e->bps != 0)) || (e->end_on && (e->me != 0 || e->bpe != 0))) {
        return false;
      }
      continue;
    }
    for (size_t i = r->start; i < r->end; i++) {
      char c = text[i];
      if (c == '\n' ? breaks_kept : (c == ' ' || c == '\t' || c == '\r') ? spaces_kept : true) {
        return false;
      }
    }
  }
  return true;
}

/* The fragment of inline box `e` on line `v` (its runs rf and rl found), added to `line_builder`. */
static GLAY_Result box_on_line(Build * b, size_t ei, const LineView * v, double content_px, GLAY_FragmentBuilder * line_builder,
    GLAY_Error * error) {
  const Elem * e = &b->elems[ei];
  const GLAYINLINE_Line * l = v->line;
  const GLAYINLINE_LineRun * rf = &l->runs[e->rf];
  const GLAYINLINE_LineRun * rl = &l->runs[e->rl];
  double start_x, end_x, left, right, y, top, bottom;
  GLAY_FragmentBuilder * fb = NULL;
  GLAY_Fragment * frag = NULL;
  GLAY_LogicalSize size;
  GLAY_LogicalOffset at;
  GLAY_Result r;
  if (e->object) {
    left = rf->pos + (e->start_on ? e->ms : 0);
    right = rf->pos + rf->advance - (e->end_on ? e->me : 0);
    if (!even(rf)) {
      left = rf->pos + (e->end_on ? e->me : 0);
      right = rf->pos + rf->advance - (e->start_on ? e->ms : 0);
    }
  }
  else {
    /* The start side, at its first run: the outer edge of the run's room, less the start edges of the boxes it is in
       that are drawn there, less its own margin when its start edge is drawn there. */
    double trim = 0, whole = 0;
    size_t terms = 0;
    bool hf = holds_first(v, rf), lf = line_first(v, rf);
    for (size_t x = b->info[rf->span].owner; x != SIZE_MAX; x = b->elems[x].parent) {
      const Elem * xe = &b->elems[x];
      if (draws_start(xe, rf->span, hf, lf)) {
        double part = xe->ms + xe->bps;
        size_t up = ei;
        whole += part;
        terms++;
        while (up != SIZE_MAX && up != x) {
          up = b->elems[up].parent;
        }
        if (x == ei) {
          trim += xe->ms;
        }
        else if (up == x) {
          trim += part; /* a box e is in: outside e */
        }
      }
    }
    if (!near(whole, even(rf) ? rf->edge_before : rf->edge_after, terms, v->resolution)) {
      return fail(error, GLAY_ERR_INTERNAL, "layout-inline drew an inline box's start edge where layout did not compose it",
          "layout-inline");
    }
    start_x = even(rf) ? rf->pos - rf->edge_before + trim : rf->pos + rf->advance + rf->edge_after - trim;
    trim = 0;
    whole = 0;
    terms = 0;
    {
      bool hl = holds_last(v, rl), ll = line_last(v, rl);
      for (size_t x = b->info[rl->span].owner; x != SIZE_MAX; x = b->elems[x].parent) {
        const Elem * xe = &b->elems[x];
        if (draws_end(xe, rl->span, hl, ll)) {
          double part = xe->me + xe->bpe;
          size_t up = ei;
          whole += part;
          terms++;
          while (up != SIZE_MAX && up != x) {
            up = b->elems[up].parent;
          }
          if (x == ei) {
            trim += xe->me;
          }
          else if (up == x) {
            trim += part;
          }
        }
      }
      if (!near(whole, even(rl) ? rl->edge_after : rl->edge_before, terms, v->resolution)) {
        return fail(error, GLAY_ERR_INTERNAL, "layout-inline drew an inline box's end edge where layout did not compose it",
            "layout-inline");
      }
    }
    end_x = even(rl) ? rl->pos + rl->advance + rl->edge_after - trim : rl->pos - rl->edge_before + trim;
    left = start_x < end_x ? start_x : end_x;
    right = start_x < end_x ? end_x : start_x;
  }
  if (right < left) {
    right = left;
  }
  /* The block axis: its content area, its font's ascent and descent about its baseline (CSS 2 §10.6.1), and its
     border and padding outside that. Its baseline is the line's root baseline unless it or a box it is in is shifted;
     then it is the baseline layout-inline set the shifted text on. */
  y = l->baseline;
  if (e->shift_owner != SIZE_MAX) {
    for (size_t k = 0; k < l->run_count; k++) {
      const GLAYINLINE_LineRun * run = &l->runs[k];
      size_t o = b->info[run->span].owner;
      if (o != SIZE_MAX && b->elems[o].shift_owner == e->shift_owner && run->glyph_count && !b->info[run->span].own_shift) {
        y = run->glyphs[0].pen_y;
        break;
      }
    }
  }
  top = y - e->font->ascent * e->size - e->block_before;
  bottom = y + e->font->descent * e->size + e->block_after;
  if (v->phantom) {
    /* A phantom line is treated as zero height for placing what is in it (§9.4.2): the inline boxes on it (with no
       edges and no content, or it would not be phantom) are empty rectangles at its top, as both pinned browsers
       measure them. */
    top = bottom = l->box.y;
  }
  if ((r = glay_fragment_builder_create(b->a, e->box, b->flow, &fb, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(right - left, &size.inline_size, b->clamped) ||
      !glay_unit_from_measure(bottom - top, &size.block_size, b->clamped) ||
      !glay_unit_from_measure(b->flow->direction == GMARK_CSS_DIRECTION_RTL ? content_px - right : left, &at.inline_offset,
          b->clamped) ||
      !glay_unit_from_measure(top - l->box.y, &at.block_offset, b->clamped)) {
    glay_fragment_builder_discard(fb);
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an inline box at a position that is not a number", "layout-inline");
  }
  if ((r = glay_fragment_builder_set_size(fb, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  glay_fragment_builder_set_clamped(fb, *b->clamped);
  if ((r = glay_fragment_builder_finish(fb, &frag, error)) != GLAY_OK) {
    return r;
  }
  r = glay_fragment_builder_add_child(line_builder, frag, at, error);
  glay_fragment_unref(frag);
  return r;
}

/* ---- atomic inlines ---- */

/* Whether a style makes its box a scroll container (CSS Overflow 3, 3): `overflow` other than visible or clip in either
   axis. Box generation lets an atomic inline have only `hidden` of those until step 3.6. */
static bool scroll_container(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * x = get(s, env->flow->overflow_x), * y = get(s, env->flow->overflow_y);
  return !(glay__is_keyword(x, "visible") || glay__is_keyword(x, "clip")) ||
      !(glay__is_keyword(y, "visible") || glay__is_keyword(y, "clip"));
}

/* An atomic inline laid out, in its block container's flow (horizontal: inline-axis margins are left and right by its
   direction, block-axis ones top and bottom), px: its physical left margin, its border box's height, its margin box's
   width and height, and its baseline as a distance below the top of its margin box. */
typedef struct AtomBox {
  double left_margin, top_margin;
  double border_height;
  double width, height; /* the margin box: either may be negative (negative margins) */
  double ascent;
} AtomBox;

static void atom_box(const Build * b, const GLAY_InlineAtom * at, AtomBox * out) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  const GMARK_CSS_Flow * own = glay_fragment_flow(at->fragment);
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_Baselines bl = glay_fragment_baselines(at->fragment);
  const GLAY_InlineEnv * env = b->env;
  double ms = glay_unit_to_px(at->margin_inline_start), me = glay_unit_to_px(at->margin_inline_end);
  double baseline;
  bool has = false, scroll = scroll_container(env, s);
  out->left_margin = b->flow->direction == GMARK_CSS_DIRECTION_RTL ? me : ms;
  out->top_margin = glay_unit_to_px(at->margin_block_start);
  out->border_height = glay_unit_to_px(size.block_size);
  out->width = ms + glay_unit_to_px(size.inline_size) + me;
  out->height = out->top_margin + out->border_height + glay_unit_to_px(at->margin_block_end);
  /* CSS Align 3, 9.1: an inline-block's alignment baseline is its last baseline (`baseline-source: auto`), or the
     first or last as `baseline-source` names; its baselines are its content's, its first and last line boxes' or
     in-flow block children's that have them. For legacy reasons, under `auto` a scroll container's last baseline is
     its block-end margin edge (CSS 2 §10.8.1: an inline-block whose overflow is not visible). A box with no baseline in
     the line's axis, an orthogonal one among them (CSS Writing Modes 4, 4.3), has one synthesized from its margin box:
     the alphabetic baseline is its line-under edge, the bottom of its margin box (CSS Inline 3, 4.1). */
  baseline = 0;
  if (gmark_css_flow_axis(own, true) == gmark_css_flow_axis(b->flow, true)) {
    const GMARK_CSS_Value * src = get(s, env->p.baseline_source);
    if (glay__is_keyword(src, "first")) {
      has = bl.has_first;
      baseline = glay_unit_to_px(bl.first);
    }
    else if (glay__is_keyword(src, "last") || !scroll) {
      has = bl.has_last;
      baseline = glay_unit_to_px(bl.last);
    }
  }
  if (!has) {
    out->ascent = out->height;
    return;
  }
  if (scroll) {
    /* CSS Align 3, 9.1: a baseline beyond a scroll container's border box is taken as at its edge. */
    baseline = baseline < 0 ? 0 : baseline > out->border_height ? out->border_height : baseline;
  }
  out->ascent = out->top_margin + baseline;
}

/* The object an atomic inline is in its paragraph, in span style `ts` (the style of the box it is in, already shifted
   as that box is): its advance, ascent and descent (none negative, as layout-inline takes them), its shift, and the
   letter spacing that carries an advance below zero. Its span's `own_shift` is set when it is set off the baseline of
   the box it is in. */
static GLAY_Result atom_object(Build * b, size_t span, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    GLAY_Error * error) {
  const GLAY_InlineAtom * at = &b->atoms[b->info[span].atom];
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  double advance, ascent = 0, descent = 0;
  Elem own;
  GLAY_Result r;
  memset(&own, 0, sizeof own);
  /* An object's own leading is none: its line box contribution is its margin box (CSS 2 §10.8.1). */
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
  ts->line_height.value = 0;
  if (b->pass == 0) {
    AtomBox ab;
    atom_box(b, at, &ab);
    advance = ab.width;
    ascent = ab.ascent;
    descent = ab.height - ab.ascent;
  }
  else {
    advance = glay_unit_to_px(b->pass == 1 ? at->contribution.min_content : at->contribution.max_content);
  }
  ob->advance = advance > 0 ? advance : 0;
  /* A margin box narrower than nothing (negative margins) pulls what follows back: layout-inline's unit is the object's
     advance and its span's letter spacing together. */
  if (advance < 0) {
    ts->letter_spacing += advance;
  }
  ob->break_before = true; /* CSS Text 3, 5.1: a soft wrap opportunity before and after an atomic inline */
  ob->break_after = true;
  ob->break_transparent = false;
  ob->user = (void *)at;
  ob->alignment = ts->alignment;
  ob->baseline_shift = ts->baseline_shift;
  ob->baseline_shift_value = ts->baseline_shift_value;
  /* Its own vertical-align, a percentage of its own line height (CSS Inline 3, 4.2). */
  own.style = s;
  own.parent = b->info[span].owner;
  read_shift(b->env, s, &own.shift);
  if (shifted(&own.shift)) {
    double size = 0;
    if ((r = fonts_for(b->env, s, &own.font, error)) != GLAY_OK) {
      return r;
    }
    if (!own.font) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline whose font matches no face was generated", "font-family");
    }
    read_size(b->env, s, &size, b->clamped);
    own.line_height = used_line_height(b->env, s, own.font, size, b->clamped);
    shift_to(b, &own, &ob->alignment, &ob->baseline_shift, &ob->baseline_shift_value, b->clamped);
    b->info[span].own_shift = true;
  }
  /* A baseline above the margin box's top or below its bottom (negative margins): layout-inline takes the object at an
     edge, the shift moving it back to where its baseline is. Only where the baseline is what aligns it; the other
     alignments place its margin box whatever its baseline is. */
  if (ascent < 0 || descent < 0) {
    double extra = ascent < 0 ? ascent : -descent;
    if (ascent < 0) {
      descent += ascent;
      ascent = 0;
    }
    else {
      ascent += descent;
      descent = 0;
    }
    if (ob->alignment == GLAYINLINE_ALIGNMENT_BASELINE &&
        (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE || ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH)) {
      ob->baseline_shift_value = ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE ? extra : ob->baseline_shift_value + extra;
      ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_LENGTH;
      b->info[span].own_shift = true;
    }
  }
  ob->ascent = ascent > 0 ? ascent : 0;
  ob->descent = descent > 0 ? descent : 0;
  ts->inline_object = ob;
  return GLAY_OK;
}

/* The object an outside ::marker is in its list item's first line box (collect()): no advance, no part in line breaking,
   and the extent of the marker's own line box, which is its text's in its own style: its first face's ascent and
   descent with the half-leading of its used line height on each side (CSS 2 §10.8.1), on the baseline. A line height
   below the content area makes the extent start or end on the wrong side of the baseline (a negative descent):
   layout-inline takes the object at an edge, shifted back to where it is, as atom_object() does. */
static GLAY_Result marker_object(Build * b, size_t span, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b->info[span].marker);
  const GLAY_FontEntry * f = NULL;
  double size = 0, lh, asc, desc, half, ascent, descent;
  GLAY_Result r;
  if ((r = fonts_for(b->env, s, &f, error)) != GLAY_OK) {
    return r;
  }
  if (!f) {
    return fail(error, GLAY_ERR_INTERNAL, "A list marker whose font matches no face was generated", "font-family");
  }
  read_size(b->env, s, &size, b->clamped);
  lh = used_line_height(b->env, s, f, size, b->clamped);
  asc = f->ascent * size;
  desc = f->descent * size;
  half = (lh - (asc + desc)) / 2;
  ascent = asc + half;
  descent = desc + half;
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
  ts->line_height.value = 0;
  ts->letter_spacing = 0;
  ts->word_spacing = 0;
  memset(ob, 0, sizeof *ob);
  ob->advance = 0;
  ob->break_before = false;
  ob->break_after = false;
  ob->break_transparent = true;
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ob->baseline_shift_value = 0;
  if (ascent < 0 || descent < 0) {
    double extra = ascent < 0 ? ascent : -descent;
    if (ascent < 0) {
      descent += ascent;
      ascent = 0;
    }
    else {
      ascent += descent;
      descent = 0;
    }
    ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    ob->baseline_shift_value = extra;
  }
  ob->ascent = ascent > 0 ? ascent : 0;
  ob->descent = descent > 0 ? descent : 0;
  ts->inline_object = ob;
  return GLAY_OK;
}

/* Add the fragment of the atomic inline whose object run `run` is to `line_builder`, where layout-inline put it. */
static GLAY_Result atom_on_line(Build * b, const GLAYINLINE_TextSpan * spans, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const GLAY_InlineAtom * at = &b->atoms[b->info[run->span].atom];
  const GLAYINLINE_InlineObject * ob = spans[run->span].style.inline_object;
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_LogicalOffset where;
  AtomBox ab;
  double left, right, top;
  if (!ob || !run->glyph_count) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline without its object", "layout-inline");
  }
  atom_box(b, at, &ab);
  /* Its run's left edge is its margin box's (layout-inline's object is the margin box), and the object's top is its
     pen position less the ascent it was given. */
  left = run->pos + ab.left_margin;
  right = left + glay_unit_to_px(size.inline_size);
  top = run->glyphs[0].pen_y - ob->ascent + ab.top_margin;
  if (!glay_unit_from_measure(b->flow->direction == GMARK_CSS_DIRECTION_RTL ? content_px - right : left, &where.inline_offset,
          b->clamped) ||
      !glay_unit_from_measure(top - l->box.y, &where.block_offset, b->clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline at a position that is not a number", "layout-inline");
  }
  return glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
}

/* A paragraph made from a block container's inline formatting context: what was collected from its boxes, and the
   layout-inline paragraph made from that. */
typedef struct Para {
  Build b;
  Holder * h;
  GLAYINLINE_ParagraphOptions po;
  WhiteSpace ws;
} Para;

/* Make the paragraph of `box`'s inline formatting context: inline box edge percentages resolve against `edge_basis` and
   text-indent ones against `indent_basis` (NULL: none, which is 0). paragraph_free() it, whether this succeeds or not. */
static GLAY_Result paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass, const GLAY_Allocator * a,
    Para * p, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  Holder * h = NULL;
  GLAYINLINE_Error ie;
  double * cstart = NULL, * cend = NULL;
  GLAY_Result r;
  size_t objects = 0;
  memset(p, 0, sizeof *p);
  p->b.env = env;
  p->b.a = a;
  p->b.flow = flow;
  p->b.content_inline = edge_basis;
  read_size(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &p->b.root_size, clamped);
  p->b.clamped = clamped;
  p->b.root_style = cs;
  p->b.atoms = atoms;
  p->b.atom_count = atom_count;
  p->b.pass = pass;
  if ((r = collect(&p->b, box, error)) != GLAY_OK) {
    goto done;
  }
  if (p->b.atom_next != atom_count) {
    r = fail(error, GLAY_ERR_INTERNAL, "An atomic inline its paragraph does not hold was laid out", NULL);
    goto done;
  }
  h = p->h = (Holder *)a->calloc_fn(a->ctx, 1, sizeof *h);
  if (!h) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
    goto done;
  }
  gcu_atomic_size_init(&h->refs, 1);
  h->a = a;
  h->text = p->b.text;
  h->text_length = p->b.length;
  p->b.text = NULL;
  if (!h->text && !(h->text = (char *)a->calloc_fn(a->ctx, 1, 1))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
    goto done;
  }
  for (size_t i = 0; i < p->b.ecount; i++) {
    objects += p->b.elems[i].object;
  }
  for (size_t i = 0; i < p->b.count; i++) {
    objects += p->b.info[i].marker != NULL;
  }
  objects += atom_count;
  h->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->spans);
  h->objects = (GLAYINLINE_InlineObject *)a->calloc_fn(a->ctx, objects ? objects : 1, sizeof *h->objects);
  cstart = (double *)a->calloc_fn(a->ctx, p->b.count + 1, sizeof *cstart);
  cend = (double *)a->calloc_fn(a->ctx, p->b.count + 1, sizeof *cend);
  if (!h->spans || !h->objects || !cstart || !cend) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
    goto done;
  }
  /* The spans: each one's style, then the edges of the inline boxes that begin and end at it (CSS 2 §10.3.1 and CSS
     Break 3, 5.4: a cloned box's edges at every line it is on, which is what carry and clone are). */
  {
    const GMARK_CSS_Computed_Style * memo = NULL;
    GLAYINLINE_TextStyle base;
    unsigned numeric = 0;
    size_t o = 0;
    memset(&base, 0, sizeof base);
    for (size_t i = 0; i < p->b.count; i++) {
      GLAYINLINE_TextStyle * ts = &h->spans[i].style;
      size_t owner = p->b.info[i].owner;
      if (p->b.info[i].style != memo) {
        if ((r = text_style(env, p->b.info[i].style, &base, clamped, error)) != GLAY_OK) {
          goto done;
        }
        memo = p->b.info[i].style;
        numeric = read_numeric(env, memo);
      }
      h->spans[i].length = p->b.info[i].end - p->b.info[i].start;
      *ts = base;
      if (numeric) {
        if (!h->features &&
            !(h->features = (GFNT_ShapeFeature *)a->calloc_fn(a->ctx, p->b.count * NUMERIC_MAX, sizeof *h->features))) {
          r = fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
          goto done;
        }
        ts->features = &h->features[i * NUMERIC_MAX];
        ts->feature_count = numeric_features(numeric, &h->features[i * NUMERIC_MAX]);
      }
      if (owner != SIZE_MAX && glay__pseudo_marker(glay_box_pseudo(p->b.elems[owner].box)) &&
          glay__is_keyword(get(p->b.elems[owner].style, env->p.unicode_bidi), "isolate")) {
        /* An inside marker's isolate (glay__inline_check_marker()): around its one span, in its own direction. */
        ts->unicode_bidi = GLAYINLINE_UNICODE_BIDI_ISOLATE;
        ts->direction = gmark_css_computed_flow(p->b.elems[owner].style).direction == GMARK_CSS_DIRECTION_RTL
                            ? GLAYINLINE_SPAN_DIRECTION_RTL
                            : GLAYINLINE_SPAN_DIRECTION_LTR;
      }
      if (owner != SIZE_MAX && p->b.elems[owner].shift_owner != SIZE_MAX) {
        shift_to(&p->b, &p->b.elems[p->b.elems[owner].shift_owner], &ts->alignment, &ts->baseline_shift,
            &ts->baseline_shift_value, clamped);
      }
      if (p->b.info[i].atom != SIZE_MAX) {
        if ((r = atom_object(&p->b, i, ts, &h->objects[o++], error)) != GLAY_OK) {
          goto done;
        }
      }
      else if (p->b.info[i].marker) {
        if ((r = marker_object(&p->b, i, ts, &h->objects[o++], error)) != GLAY_OK) {
          goto done;
        }
      }
      else if (owner != SIZE_MAX && p->b.elems[owner].object) {
        const Elem * e = &p->b.elems[owner];
        GLAYINLINE_InlineObject * ob = &h->objects[o++];
        double asc = e->font->ascent * e->size, desc = e->font->descent * e->size;
        double half = (e->line_height - (asc + desc)) / 2;
        ob->advance = (e->start_on ? e->ms + e->bps : 0) + (e->end_on ? e->me + e->bpe : 0);
        /* Its line box contribution is its inline box's: the content area with the half-leading on each side (CSS 2
           §10.8.1), as text of its font would be. */
        ob->ascent = asc + half;
        ob->descent = desc + half;
        ob->alignment = ts->alignment;
        ob->baseline_shift = ts->baseline_shift;
        ob->baseline_shift_value = ts->baseline_shift_value;
        ob->break_transparent = true;
        ts->inline_object = ob;
      }
    }
    for (size_t i = 0; i < p->b.ecount; i++) {
      const Elem * e = &p->b.elems[i];
      double s = e->start_on ? e->ms + e->bps : 0, t = e->end_on ? e->me + e->bpe : 0;
      if (e->object) {
        continue;
      }
      h->spans[e->first].style.edge_start += s;
      h->spans[e->last].style.edge_end += t;
      if (e->cloned) {
        h->spans[e->first].style.clone_edge_start += s;
        h->spans[e->last].style.clone_edge_end += t;
        cstart[e->first + 1] += s;
        cstart[e->last + 1] -= s;
        cend[e->first] += t;
        cend[e->last] -= t;
      }
    }
    {
      double run_s = 0, run_e = 0;
      for (size_t i = 0; i < p->b.count; i++) {
        run_s += cstart[i];
        run_e += cend[i];
        h->spans[i].style.carry_edge_start = run_s;
        h->spans[i].style.carry_edge_end = run_e;
      }
    }
  }
  memset(&p->po, 0, sizeof p->po);
  if ((r = text_style(env, cs, &h->strut, clamped, error)) != GLAY_OK) {
    goto done;
  }
  read_white_space(env, cs, &p->ws);
  {
    bool hanging = false, each = false;
    read_align(env, cs, &p->po.align, &p->po.align_last);
    p->po.justify_last = p->po.align_last == GLAYINLINE_ALIGN_LAST_JUSTIFY;
    read_indent(env, cs, indent_basis, &p->po.text_indent, &hanging, &each, clamped);
    p->po.hanging_indent = hanging;
    p->po.indent_each_line = each;
  }
  p->po.direction = flow->direction == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  p->po.white_space_collapse = p->ws.collapse;
  p->po.no_wrap = p->ws.no_wrap;
  p->po.strut = true; /* the root inline box (CSS 2 §10.8.1: each line box starts with a zero-width inline box of the block's font) */
  p->po.strut_style = &h->strut;
  p->po.font_provider = env->fonts.provider;
  p->po.writing_mode = GLAYINLINE_WRITING_HORIZONTAL_TB;
  memset(&ie, 0, sizeof ie);
  {
    /* A paragraph of no characters still has one span; the root's style sets it. */
    GLAYINLINE_TextSpan none;
    memset(&none, 0, sizeof none);
    none.style = h->strut;
    if (glayinline_paragraph_create(h->text, p->b.length, p->b.count ? h->spans : &none, p->b.count ? p->b.count : 1, &p->po, a,
            &h->paragraph, &ie) != GLAYINLINE_OK) {
      r = to_glay(ie.result, &ie, error);
      goto done;
    }
  }
  r = GLAY_OK;
done:
  a->free_fn(a->ctx, cstart);
  a->free_fn(a->ctx, cend);
  return r;
}

static void paragraph_free(const GLAY_Allocator * a, Para * p) {
  holder_release(p->h);
  p->h = NULL;
  a->free_fn(a->ctx, p->b.text);
  a->free_fn(a->ctx, p->b.info);
  a->free_fn(a->ctx, p->b.elems);
  memset(&p->b, 0, sizeof p->b);
}

GLAY_Result glay__inline_layout(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    GLAY_LogicalOffset origin, const GLAY_InlineAtom * atoms, size_t atom_count, GLAY_FragmentBuilder * builder,
    const GLAY_Allocator * a, GLAY_InlineOut * out, bool * clamped, GLAY_Error * error) {
  Para p;
  Holder * h;
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  double width = glay_unit_to_px(content_inline);
  GLAY_Unit top = glay_unit_zero();
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if ((r = paragraph_make(env, box, flow, content_inline, &content_inline, atoms, atom_count, 0, a, &p, clamped, error)) !=
      GLAY_OK) {
    goto done;
  }
  h = p.h;
  memset(&ie, 0, sizeof ie);
  memset(&fo, 0, sizeof fo);
  fo.boxes = one_box;
  fo.ctx = &width;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  fo.line_base = 0;
  if (glayinline_paragraph_layout_boxes(h->paragraph, &fo, &h->layout, &ie) != GLAYINLINE_OK) {
    r = to_glay(ie.result, &ie, error);
    goto done;
  }
  h->laid_out = true;
  if (h->layout.stopped_by_budget) {
    r = fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
    goto done;
  }
  /* The lines. */
  for (size_t li = 0; li < h->layout.line_count; li++) {
    const GLAYINLINE_Line * l = &h->layout.lines[li];
    LineView v;
    bool ph = phantom(&p.b, h->text, l, p.ws.collapse);
    GLAY_FragmentBuilder * lb = NULL;
    GLAY_Fragment * lf = NULL;
    GLAY_LogicalSize ls;
    GLAY_LogicalOffset at;
    GLAY_Unit height = glay_unit_zero();
    v.line = l;
    v.info = p.b.info;
    v.phantom = ph;
    v.resolution = glayinline_paragraph_resolution(h->paragraph);
    if (!ph && !glay_unit_from_measure(l->box.height, &height, clamped)) {
      r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline");
      goto done;
    }
    if ((r = glay_fragment_builder_create(a, NULL, flow, &lb, error)) != GLAY_OK) {
      goto done;
    }
    {
      LineRef * ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref);
      if (!ref) {
        glay_fragment_builder_discard(lb);
        r = fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
        goto done;
      }
      ref->h = h;
      ref->line = li;
      gcu_atomic_size_fetch_add(&h->refs, 1);
      glay__fragment_builder_attach(lb, ref, lineref_release);
    }
    ls.inline_size = content_inline;
    ls.block_size = height;
    if ((r = glay_fragment_builder_set_size(lb, ls, error)) != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      goto done;
    }
    /* The inline boxes on it: for each, its logically first and last runs. */
    for (size_t k = 0; k < l->run_count; k++) {
      const GLAYINLINE_LineRun * run = &l->runs[k];
      for (size_t x = p.b.info[run->span].owner; x != SIZE_MAX; x = p.b.elems[x].parent) {
        Elem * e = &p.b.elems[x];
        if (e->rf == SIZE_MAX || run->start < l->runs[e->rf].start) {
          e->rf = k;
        }
        if (e->rl == SIZE_MAX || (l->runs[e->rl].hanging && !run->hanging) ||
            (run->hanging == l->runs[e->rl].hanging && run->start > l->runs[e->rl].start)) {
          e->rl = k;
        }
      }
    }
    for (size_t x = 0; x < p.b.ecount && r == GLAY_OK; x++) {
      if (p.b.elems[x].rf != SIZE_MAX) {
        r = box_on_line(&p.b, x, &v, width, lb, error);
      }
    }
    for (size_t x = 0; x < p.b.ecount; x++) {
      p.b.elems[x].rf = p.b.elems[x].rl = SIZE_MAX;
    }
    /* The atomic inlines on it. */
    for (size_t k = 0; k < l->run_count && r == GLAY_OK; k++) {
      if (p.b.info[l->runs[k].span].atom != SIZE_MAX) {
        r = atom_on_line(&p.b, h->spans, l, &l->runs[k], width, lb, error);
      }
    }
    if (r != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      goto done;
    }
    glay_fragment_builder_set_clamped(lb, *clamped);
    if ((r = glay_fragment_builder_finish(lb, &lf, error)) != GLAY_OK) {
      goto done;
    }
    at.inline_offset = origin.inline_offset;
    at.block_offset = glay_unit_add(origin.block_offset, top, clamped);
    r = glay_fragment_builder_add_child(builder, lf, at, error);
    glay_fragment_unref(lf);
    if (r != GLAY_OK) {
      goto done;
    }
    if (!ph) {
      GLAY_Unit base;
      if (!glay_unit_from_measure(l->baseline - l->box.y, &base, clamped)) {
        r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a baseline that is not a number", "layout-inline");
        goto done;
      }
      base = glay_unit_add(at.block_offset, base, clamped);
      if (!out->baselines.has_first) {
        out->baselines.has_first = true;
        out->baselines.first = base;
      }
      out->baselines.has_last = true;
      out->baselines.last = base;
      out->has_lines = true;
    }
    top = glay_unit_add(top, height, clamped);
  }
  out->block_size = top;
  r = GLAY_OK;
done:
  paragraph_free(a, &p);
  return r;
}

/* What one line needs to fit without overflowing: its text, and the indent where the line has one (CSS Text 4,
   `text-indent`: the first line, each line after a forced break under each-line, every other line under hanging),
   never below zero. A line's `last` flag says it ends the paragraph or a forced break, so the line after it begins one. */
static double line_need(const GLAYINLINE_Layout * layout, size_t i, const GLAYINLINE_ParagraphOptions * po) {
  bool begins = i == 0 || (po->indent_each_line && layout->lines[i - 1].last);
  bool indented = begins != po->hanging_indent;
  double need = layout->lines[i].extent + (indented ? po->text_indent : 0);
  return need > 0 ? need : 0;
}

GLAY_Result glay__inline_measure(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, GLAY_Intrinsic * out, bool * clamped,
    GLAY_Error * error) {
  Para p;
  GLAYINLINE_Error ie;
  GLAYINLINE_Layout lay;
  double px[2] = {0, 0};
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  memset(&lay, 0, sizeof lay);
  memset(&ie, 0, sizeof ie);
  memset(&p, 0, sizeof p);
  /* The container's own inline size is what is being found, so a percentage of it is cyclic: an inline box's margin,
     border or padding percentage resolves against zero (CSS Sizing 3, 5.2.1), and a text-indent percentage is treated
     as 0 for the intrinsic sizes (CSS Text 4, `text-indent`). An atomic inline is one unbreakable item (CSS Text 3,
     5.1: a wrap opportunity on each side, none inside), its min-content contribution in the min-content size and its
     max-content one in the max-content size (CSS Sizing 3, 5.1): one paragraph for each when there are any. */
  for (int k = 0; k < 2; k++) {
    if (k == 0 || atom_count) {
      paragraph_free(a, &p);
      if ((r = paragraph_make(env, box, flow, zero, &zero, atoms, atom_count, atom_count ? k + 1 : 0, a, &p, clamped, error)) !=
          GLAY_OK) {
        goto done;
      }
    }
    if (p.po.text_indent == 0) {
      /* layout-inline's own: the widest unbreakable stretch, and the widest line between forced breaks, inline box
         edges and objects counted where they fall. */
      if ((k == 0 ? glayinline_paragraph_min_content(p.h->paragraph, &px[0])
                  : glayinline_paragraph_max_content(p.h->paragraph, &px[1])) != GLAYINLINE_OK) {
        r = fail(error, GLAY_ERR_INTERNAL, "layout-inline refused to measure a paragraph it made", "layout-inline");
        goto done;
      }
      continue;
    }
    /* layout-inline's sizes leave the indent out, and it counts on the lines it is on: lay the paragraph out at zero
       width, where every line holds one unbreakable stretch, and with no limit, where every line ends at a forced break,
       and take the line that needs the most room, its indent included. */
    if (glayinline_paragraph_layout(p.h->paragraph, k == 0 ? 0.0 : GLAYINLINE_UNBOUNDED, &lay, &ie) != GLAYINLINE_OK) {
      r = to_glay(ie.result, &ie, error);
      goto done;
    }
    if (lay.stopped_by_budget) {
      r = fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget measuring a paragraph", "layout-inline");
      goto done;
    }
    for (size_t i = 0; i < lay.line_count; i++) {
      double need = line_need(&lay, i, &p.po);
      px[k] = need > px[k] ? need : px[k];
    }
    glayinline_layout_free(&lay);
    memset(&lay, 0, sizeof lay);
  }
  /* design.md §2, rule 2: a measured size rounds up, so the text it was measured from fits in it. */
  if (!glay_unit_from_measure(px[0], &out->min_content, clamped) || !glay_unit_from_measure(px[1], &out->max_content, clamped)) {
    r = fail(error, GLAY_ERR_INTERNAL, "layout-inline measured a paragraph as not a number", "layout-inline");
    goto done;
  }
  /* Laid out with no limit, no line is narrower than its longest stretch; the rounding keeps that order. */
  out->max_content = glay_unit_max_of(out->max_content, out->min_content);
  r = GLAY_OK;
done:
  glayinline_layout_free(&lay);
  paragraph_free(a, &p);
  return r;
}
