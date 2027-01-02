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

#include "../core/scale.h"
#include "../core/error_internal.h"
#include "text_internal.h"

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/face.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/font/shape.h>
#include <ghoti.io/font/variation.h>
#include <ghoti.io/markup/css/css_math.h>
#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/utf.h>

#include "flow_internal.h"

#include <ghoti.io/layout/length.h>

#include <stdint.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

GLAY_Result glay__text_props_init(GLAY_TextProps * t, const GMARK_CSS_Registry * registry, GLAY_Error * error) {
  static const struct {
    size_t offset;
    const char * name;
  } names[] = {
#define P(field, name) {offsetof(GLAY_TextProps, field), name}
      P(font_feature_settings, "font-feature-settings"), P(font_kerning, "font-kerning"), P(math_depth, "math-depth"),
      P(font_language_override, "font-language-override"), P(font_optical_sizing, "font-optical-sizing"),
      P(font_size_adjust, "font-size-adjust"), P(font_synthesis_weight, "font-synthesis-weight"),
      P(font_synthesis_style, "font-synthesis-style"), P(font_synthesis_small_caps, "font-synthesis-small-caps"),
      P(font_synthesis_position, "font-synthesis-position"), P(font_variant_alternates, "font-variant-alternates"),
      P(font_variant_caps, "font-variant-caps"), P(font_variant_east_asian, "font-variant-east-asian"),
      P(font_variant_emoji, "font-variant-emoji"), P(font_variant_ligatures, "font-variant-ligatures"),
      P(font_variant_position, "font-variant-position"), P(font_variation_settings, "font-variation-settings"),
      P(hyphens, "hyphens"), P(hyphenate_character, "hyphenate-character"), P(hyphenate_limit_chars, "hyphenate-limit-chars"),
      P(hyphenate_limit_last, "hyphenate-limit-last"), P(hyphenate_limit_lines, "hyphenate-limit-lines"),
      P(hyphenate_limit_zone, "hyphenate-limit-zone"), P(line_break, "line-break"), P(word_break, "word-break"),
      P(overflow_wrap, "overflow-wrap"), P(tab_size, "tab-size"), P(text_transform, "text-transform"),
      P(text_justify, "text-justify"), P(text_wrap_style, "text-wrap-style"), P(text_autospace, "text-autospace"),
      P(text_autospace_size, "text-autospace-size"),
      P(text_spacing_trim, "text-spacing-trim"), P(white_space_trim, "white-space-trim"),
      P(word_space_transform, "word-space-transform"), P(wrap_before, "wrap-before"), P(wrap_after, "wrap-after"),
      P(wrap_inside, "wrap-inside"), P(text_group_align, "text-group-align"), P(line_padding, "line-padding"),
      P(line_fit_edge, "line-fit-edge"), P(text_emphasis_style, "text-emphasis-style"),
      P(text_emphasis_position, "text-emphasis-position"), P(text_emphasis_skip, "text-emphasis-skip"), P(writing_mode, "writing-mode"),
      P(text_combine_upright, "text-combine-upright"), P(inline_sizing, "inline-sizing"), P(text_fit, "text-fit"),
      P(hanging_punctuation, "hanging-punctuation"), P(text_align_all, "text-align-all"), P(text_align_last, "text-align-last"),
#undef P
  };
  memset(t, 0, sizeof *t);
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry, names[i].name, strlen(names[i].name));
    if (id == GMARK_CSS_PROPERTY_NONE) {
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a text property layout reads", names[i].name);
    }
    memcpy((char *)t + names[i].offset, &id, sizeof id);
  }
  return GLAY_OK;
}

/* ---- values ---- */

static const GMARK_CSS_Value * root(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  return s ? gmark_css_computed_root(s, id) : NULL;
}

/* Whether keyword `word` is anywhere in `v` (itself, or an item of a list, at any depth). */
static bool has(const GMARK_CSS_Value * v, const char * word) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      if (has(&v->children[i], word)) {
        return true;
      }
    }
    return false;
  }
  return glay__is_keyword(v, word);
}

/* `v` as one keyword: `word` when it is that keyword alone (or a list of one item that is). */
static bool is(const GMARK_CSS_Value * v, const char * word) {
  return glay__is_keyword(glay__value_single(v), word);
}

/* Two computed values equal, as markup writes them (kind, keyword, number, unit, text, children). */
static bool same(const GMARK_CSS_Value * a, const GMARK_CSS_Value * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->kind != b->kind || a->child_count != b->child_count || a->number != b->number || a->unit != b->unit ||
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

/* The largest `text-autospace-size`, in ic: layout-inline holds it in 16.16. */
#define AUTOSPACE_SIZE_MAX 32766.0

static bool number(const GMARK_CSS_Value * v, double * out) {
  if (v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER)) {
    *out = v->number;
    return true;
  }
  if (v && v->kind == GMARK_CSS_VAL_ZERO) {
    *out = 0;
    return true;
  }
  return false;
}

static bool px(const GMARK_CSS_Value * v, double * out) {
  double d = 0;
  if (v && v->kind == GMARK_CSS_VAL_ZERO) {
    *out = 0;
    return true;
  }
  if (v && v->kind == GMARK_CSS_VAL_DIMENSION && gmark_css_unit_to_canonical(v->unit, v->number, &d)) {
    *out = d;
    return true;
  }
  return false;
}

/* A 4-character tag from a string value (`"liga"`), padded with spaces; 0 for anything else. */
static GFNT_Tag tag_of(const GMARK_CSS_Value * v) {
  unsigned char c[4] = {' ', ' ', ' ', ' '};
  if (!v || v->kind != GMARK_CSS_VAL_STRING || v->text.length == 0 || v->text.length > 4) {
    return 0;
  }
  for (size_t i = 0; i < v->text.length; i++) {
    c[i] = (unsigned char)v->text.data[i];
    if (c[i] < 0x20 || c[i] > 0x7e) {
      return 0;
    }
  }
  return GFNT_TAG(c[0], c[1], c[2], c[3]);
}

/* ---- the language ---- */

/* The primary language subtag of `lang`, lowercased into `out` (at most 8 letters and a NUL); false for none. */
static bool primary(GLAY_Lang lang, char out[9]) {
  size_t n = 0;
  if (!lang.tag) {
    return false;
  }
  while (n < lang.length && n < 8 && lang.tag[n] != '-' && lang.tag[n] != '_') {
    char ch = lang.tag[n];
    out[n] = ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch;
    n++;
  }
  out[n] = '\0';
  return n > 0;
}

/* The language-specific case mappings: SpecialCasing.txt's (Turkish and Azeri, and Lithuanian), Dutch `ij` and Greek
   capitals, which both pinned browsers have. */
static GLAYINLINE_CaseTailoring tailoring(GLAY_Lang lang) {
  char p[9];
  if (!primary(lang, p)) {
    return GLAYINLINE_CASE_TAILORING_NONE;
  }
  if (strcmp(p, "tr") == 0 || strcmp(p, "az") == 0) {
    return GLAYINLINE_CASE_TAILORING_TURKIC;
  }
  if (strcmp(p, "nl") == 0) {
    return GLAYINLINE_CASE_TAILORING_DUTCH;
  }
  if (strcmp(p, "el") == 0) {
    return GLAYINLINE_CASE_TAILORING_GREEK;
  }
  return strcmp(p, "lt") == 0 ? GLAYINLINE_CASE_TAILORING_LITHUANIAN : GLAYINLINE_CASE_TAILORING_NONE;
}

/* The script subtag of `lang`, lowercased into `out`: the first of four letters after the language and its extended
   language subtags, which have three. False where it states none. */
static bool stated_script(GLAY_Lang lang, char out[5]) {
  size_t at = 0;
  for (bool first = true; lang.tag && at < lang.length; first = false) {
    size_t n = 0;
    bool letters = true;
    for (; at + n < lang.length && lang.tag[at + n] != '-' && lang.tag[at + n] != '_'; n++) {
      const char ch = lang.tag[at + n], low = ch >= 'A' && ch <= 'Z' ? (char)(ch - 'A' + 'a') : ch;
      letters = letters && low >= 'a' && low <= 'z';
      if (n < 4) {
        out[n] = low;
      }
    }
    if (!first && letters && n == 4) {
      out[4] = '\0';
      return true;
    }
    if (!first && !(letters && n == 3)) {
      return false;
    }
    at += n + 1;
  }
  return false;
}

/* The writing system a stated script subtag is of (css-text-3, Appendix F): it, and not the language's usual one, is what
   the conventions follow. Han with neither form named is taken as the language writes it, and as Traditional for a
   language that is not Chinese (the appendix's own example, `ko-Hani`). */
static GLAYINLINE_ContentLanguage script_content(const char * script, GFNT_Tag language) {
  static const struct {
    char script[5];
    GLAYINLINE_ContentLanguage content;
  } systems[] = {
      {"hans", GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED}, {"hant", GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL},
      {"hanb", GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL}, {"bopo", GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL},
      {"jpan", GLAYINLINE_CONTENT_LANGUAGE_JAPANESE}, {"hrkt", GLAYINLINE_CONTENT_LANGUAGE_JAPANESE},
      {"hira", GLAYINLINE_CONTENT_LANGUAGE_JAPANESE}, {"kana", GLAYINLINE_CONTENT_LANGUAGE_JAPANESE},
      {"kore", GLAYINLINE_CONTENT_LANGUAGE_KOREAN}, {"hang", GLAYINLINE_CONTENT_LANGUAGE_KOREAN},
      {"jamo", GLAYINLINE_CONTENT_LANGUAGE_KOREAN},
  };
  if (strcmp(script, "hani") == 0) {
    return language == GFNT_TAG('Z', 'H', 'S', ' ') ? GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED
                                                    : GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL;
  }
  for (size_t i = 0; i < sizeof systems / sizeof systems[0]; i++) {
    if (strcmp(script, systems[i].script) == 0) {
      return systems[i].content;
    }
  }
  return GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;
}

/* The OpenType language system a BCP 47 tag selects (font's table) and its writing system, where that is a CJK one. */
static void lang_tags(GLAY_Lang lang, GFNT_Tag * ot, GLAYINLINE_ContentLanguage * content) {
  GFNT_Tag script = 0, language = 0;
  bool found = false;
  *ot = 0;
  *content = GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;
  if (!lang.tag || lang.length == 0 || gfnt_language_from_bcp47(lang.tag, lang.length, &script, &language, &found) != GFNT_OK) {
    return;
  }
  *ot = language;
  char stated[5];
  if (stated_script(lang, stated)) {
    *content = script_content(stated, language);
  }
  else if (language == GFNT_TAG('J', 'A', 'N', ' ')) {
    *content = GLAYINLINE_CONTENT_LANGUAGE_JAPANESE;
  }
  else if (language == GFNT_TAG('K', 'O', 'R', ' ')) {
    *content = GLAYINLINE_CONTENT_LANGUAGE_KOREAN;
  }
  else if (language == GFNT_TAG('Z', 'H', 'S', ' ')) {
    *content = GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;
  }
  else if (language == GFNT_TAG('Z', 'H', 'T', ' ') || language == GFNT_TAG('Z', 'H', 'H', ' ')) {
    *content = GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL;
  }
}

bool glay__underline_right(GLAY_Lang lang) {
  char p[9];
  return primary(lang, p) && (strcmp(p, "ja") == 0 || strcmp(p, "ko") == 0 || strcmp(p, "mn") == 0);
}

GLAYINLINE_ContentLanguage glay__content_language(GLAY_Lang lang) {
  GFNT_Tag ot;
  GLAYINLINE_ContentLanguage content;
  lang_tags(lang, &ot, &content);
  return content;
}

/* ---- hyphenation patterns ---- */

typedef struct GLAY_HyphEntry {
  char * language;
  size_t length;
  GLAYINLINE_PatternHyphenator * h;
} GLAY_HyphEntry;

GLAY_Result glay__hyphenation_init(GLAY_Hyphenation * h, const GLAY_HyphenationPatterns * patterns, size_t count,
    const GLAY_Allocator * a, GLAY_Error * error) {
  memset(h, 0, sizeof *h);
  h->a = a;
  if (!count) {
    return GLAY_OK;
  }
  if (!patterns) {
    return fail(error, GLAY_ERR_INVALID, "A count of hyphenation patterns with no patterns", "hyphenation");
  }
  if (count > SIZE_MAX / sizeof *h->items || !(h->items = (GLAY_HyphEntry *)a->calloc_fn(a->ctx, count, sizeof *h->items))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory keeping the hyphenation patterns", NULL);
  }
  for (size_t i = 0; i < count; i++) {
    const GLAY_HyphenationPatterns * p = &patterns[i];
    GLAY_HyphEntry * e = &h->items[i];
    GLAYINLINE_Error ie;
    GLAYINLINE_Result r;
    size_t n = p->language ? strlen(p->language) : 0;
    if (!n || !p->patterns || !p->patterns_length || (p->exceptions_length && !p->exceptions)) {
      glay__hyphenation_free(h);
      return fail(error, GLAY_ERR_INVALID, "A hyphenation entry needs a language and its patterns", "hyphenation");
    }
    if (!(e->language = (char *)a->malloc_fn(a->ctx, n + 1))) {
      glay__hyphenation_free(h);
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping the hyphenation patterns", NULL);
    }
    memcpy(e->language, p->language, n + 1);
    e->length = n;
    h->count = i + 1;
    memset(&ie, 0, sizeof ie);
    if ((r = glayinline_pattern_hyphenator_create(p->patterns, p->patterns_length, p->exceptions ? p->exceptions : "",
             p->exceptions_length, NULL, &e->h, &ie)) != GLAYINLINE_OK) {
      glay__hyphenation_free(h);
      return r == GLAYINLINE_ERR_OOM ? fail(error, GLAY_ERR_OOM, "Out of memory building a hyphenator", NULL)
                                     : fail(error, GLAY_ERR_INVALID, "layout-inline refused a language's hyphenation patterns",
                                           "hyphenation");
    }
  }
  return GLAY_OK;
}

void glay__hyphenation_free(GLAY_Hyphenation * h) {
  for (size_t i = 0; i < h->count; i++) {
    glayinline_pattern_hyphenator_free(h->items[i].h);
    h->a->free_fn(h->a->ctx, h->items[i].language);
  }
  if (h->a) {
    h->a->free_fn(h->a->ctx, h->items);
  }
  h->items = NULL;
  h->count = 0;
}

static bool lower_eq(char a, char b) {
  a = a >= 'A' && a <= 'Z' ? (char)(a - 'A' + 'a') : a;
  b = b >= 'A' && b <= 'Z' ? (char)(b - 'A' + 'a') : b;
  return a == b;
}

const GLAYINLINE_PatternHyphenator * glay__hyphenation_for(const GLAY_Hyphenation * h, GLAY_Lang lang) {
  const GLAY_HyphEntry * best = NULL;
  if (!h || !lang.tag) {
    return NULL;
  }
  for (size_t i = 0; i < h->count; i++) {
    const GLAY_HyphEntry * e = &h->items[i];
    bool match = e->length <= lang.length && (e->length == lang.length || lang.tag[e->length] == '-');
    for (size_t k = 0; match && k < e->length; k++) {
      match = lower_eq(e->language[k], lang.tag[k]);
    }
    if (match && (!best || e->length > best->length)) {
      best = e;
    }
  }
  return best ? best->h : NULL;
}

/* ---- the store ---- */

void * glay__text_store_alloc(GLAY_TextStore * s, size_t bytes) {
  void * p;
  if (s->count == s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 8;
    void ** grown = (void **)s->a->realloc_fn(s->a->ctx, s->blocks, cap * sizeof *grown);
    if (!grown) {
      return NULL;
    }
    s->blocks = grown;
    s->cap = cap;
  }
  if (!(p = s->a->calloc_fn(s->a->ctx, 1, bytes ? bytes : 1))) {
    return NULL;
  }
  s->blocks[s->count++] = p;
  return p;
}

void glay__text_store_free(GLAY_TextStore * s) {
  if (!s->a) {
    return;
  }
  for (size_t i = 0; i < s->count; i++) {
    s->a->free_fn(s->a->ctx, s->blocks[i]);
  }
  s->a->free_fn(s->a->ctx, s->blocks);
  s->blocks = NULL;
  s->count = s->cap = 0;
}

/* ---- the checks ---- */

#define REFUSE(feature, step)                                                                                          \
  do {                                                                                                                 \
    GLAY_Result r_ = refuse(user, feature, step, error);                                                               \
    if (r_ != GLAY_OK) {                                                                                               \
      return r_;                                                                                                       \
    }                                                                                                                  \
  } while (0)

GLAY_Result glay__text_check_span(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, GLAY_TextRefuseFn refuse,
    void * user, GLAY_Error * error) {
  /* CSS Fonts 4, 6.8: the functional values of font-variant-alternates name feature values through the family's
     @font-feature-values, which inline layout resolves with the faces (inline.c, alternates_check()). */
  if (has(root(s, t->text_autospace), "punctuation")) {
    REFUSE("text-autospace: punctuation (the pinned text defines it only by a reference outside the pin)", "out");
  }
  /* text-emphasis-style: the marks' room in the line is checked against the font (inline.c, emphasis_check()); its
     text-emphasis-skip is the annotation's (glay__text_emphasis()). */
  return GLAY_OK;
}

/* The largest length layout keeps (design.md §2), px: a longer one saturates to it. */
#define LENGTH_MAX 33554431.984375

/* `hyphenate-limit-zone` of `s` as layout-inline takes it (CSS Text 4, #hyphenate-limit-zone: a <length-percentage> whose
   percentage "refers to length of the line box"): a length, px, scaled by the element's zoom as every computed length is
   (CSS Viewport 1), plus a fraction of the line's width. False where the value is not that sum with both parts not
   negative: a calculation that compares, steps or otherwise bends its percentage (min(), max(), clamp(), round(), ...),
   or one that subtracts, is no length plus a fraction of each line's width, which is all layout-inline takes. A part
   past what layout-inline holds saturates: a length at layout's largest, or a fraction at 1, leaves no line room the
   zone does not cover, as any larger one does. Such a calculation is given to layout-inline as a function instead
   (zone_of_line()). */
static bool zone_of(const GMARK_CSS_Value * v, double zoom, double * length, double * fraction) {
  double len = 0, frac = 0;
  *length = *fraction = 0;
  v = glay__value_single(v);
  if (!v) {
    return false;
  }
  if (v->math) {
    const GMARK_CSS_Math_Node * n = v->math->root;
    const GMARK_CSS_Math_Node * const * kids = n ? &n : NULL;
    size_t count = n ? 1 : 0;
    if (!n || v->math->has_symbols) {
      return false;
    }
    if (n->op == GMARK_CSS_MATH_SUM) {
      kids = n->kids;
      count = n->kid_count;
    }
    for (size_t i = 0; i < count; i++) {
      const GMARK_CSS_Math_Node * k = kids[i];
      if (k->op == GMARK_CSS_MATH_DIMENSION && k->unit == GMARK_CSS_UNIT_PX) {
        len += k->value + k->value_lo;
      }
      else if (k->op == GMARK_CSS_MATH_PERCENT) {
        /* The percentage as a factor, resolved by markup against a basis of 1 (design.md §2.1). The simplified sum
           holds one percentage at most, and its remainder (value_lo) is below what a fraction of a line's width can
           show. */
        GMARK_CSS_Value pct;
        double f = 0;
        memset(&pct, 0, sizeof pct);
        pct.kind = GMARK_CSS_VAL_PERCENTAGE;
        pct.number = k->value;
        if (!gmark_css_percentage_resolve(&pct, 1, &f)) {
          return false;
        }
        frac += f;
      }
      else {
        return false;
      }
    }
  }
  else if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    /* The percentage as a factor: markup's resolution against a basis of 1 (design.md §2.1). */
    if (!gmark_css_percentage_resolve(v, 1, &frac)) {
      return false;
    }
  }
  else if (!px(v, &len)) {
    return false;
  }
  len *= zoom;
  if (!(len >= 0) || !(frac >= 0)) {
    return false;
  }
  *length = len > LENGTH_MAX ? LENGTH_MAX : len;
  *fraction = frac > 1 ? 1 : frac;
  return true;
}

/* A zone that is no length plus a fraction of a line's width, `min(8px, 10%)`: layout-inline's question for the zone of
   a line `width` px wide (GLAYINLINE_ParagraphOptions::hyphenate_limit_zone_of), the calculation resolved against it. It
   "must be resolved to a length in the range [0,infinity]", which a result below 0 is not: layout-inline reads it as 0. */
static double zone_of_line(void * ctx, double width) {
  const GLAY_TextZone * z = (const GLAY_TextZone *)ctx;
  GLAY_Unit basis, out;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool clamped = false;
  if (!glay_unit_from_px(width, &basis, &clamped) ||
      glay_length_resolve(z->value, &basis, z->zoom, &out, &kind, &clamped, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return 0;
  }
  return glay_unit_to_px(out);
}

GLAY_Result glay__text_check_hyphens(const GLAY_TextProps * t, const GLAY_Hyphenation * hyph, const GMARK_CSS_Computed_Style * s,
    GLAY_Lang lang, GLAY_TextRefuseFn refuse, void * user, GLAY_Error * error) {
  /* CSS Text 4, #hyphenation: `auto` breaks words where the content language's rules allow; the caller supplies those rules, and
     text in a language it gave none for is not hyphenated, which is reported (the caller's fonts and data decide it).
     Text whose content language is unknown is hyphenated by hand only and nothing is missing: CSS Text 3, 6.1, has a
     UA hyphenate automatically "only" text "for which the content language is known". */
  if (is(root(s, t->hyphens), "auto") && lang.tag && lang.length && !glay__hyphenation_for(hyph, lang)) {
    REFUSE("hyphens: auto in a language no hyphenation patterns were given for", "-");
  }
  return GLAY_OK;
}

bool glay__text_fit(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextFitMode * mode,
    GLAYINLINE_TextFitScope * scope, double * limit) {
  /* CSS Text 5, `text-fit`: [ none | grow | shrink ] [ consistent | per-line | per-line-all ]? <percentage>?. An omitted
     scope is consistent, and an omitted percentage no limit (layout-inline's 0). */
  const GMARK_CSS_Value * v = root(s, t->text_fit);
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  *mode = has(v, "grow") ? GLAYINLINE_TEXT_FIT_GROW : has(v, "shrink") ? GLAYINLINE_TEXT_FIT_SHRINK : GLAYINLINE_TEXT_FIT_NONE;
  *scope = has(v, "per-line-all") ? GLAYINLINE_TEXT_FIT_PER_LINE_ALL
           : has(v, "per-line")   ? GLAYINLINE_TEXT_FIT_PER_LINE
                                  : GLAYINLINE_TEXT_FIT_CONSISTENT;
  *limit = 0;
  for (size_t i = 0; v && i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    double f = 0;
    /* The percentage as a factor: markup's resolution against a basis of 1 (design.md §2.1). */
    if (k->kind == GMARK_CSS_VAL_PERCENTAGE && gmark_css_percentage_resolve(k, 1, &f) && f > 0 && f < 1e7) {
      *limit = f;
    }
  }
  return *mode != GLAYINLINE_TEXT_FIT_NONE;
}

bool glay__text_hyphenates(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  return is(root(s, t->hyphens), "auto");
}

/* The text properties read per span, which a ::first-line could set (CSS Pseudo 4, 2.4: the font properties and
   `text-transform`), that the first line's paragraph is not made with (context.c, block_pseudos()). */
size_t glay__text_first_line_props(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * first,
    const GMARK_CSS_Computed_Style * origin, GMARK_CSS_Property_Id * ids) {
  /* The inherited text properties that apply to text, and so to the first line (CSS Pseudo 4, 2.4): each is a span's or
     an inline box's own in layout-inline, and the root's the paragraph's (glay__text_paragraph()), so the first line's
     paragraph takes it from the styles on that line as it takes the font. `text-wrap-style` and the block containers'
     `hyphenate-limit-zone`, `-lines` and `-last` apply to no inline element, and so not to a ::first-line. */
  const GMARK_CSS_Property_Id all[GLAY_TEXT_FIRST_LINE_PROPS] = {t->font_feature_settings, t->font_kerning,
      t->font_language_override, t->font_optical_sizing, t->font_size_adjust, t->font_synthesis_small_caps,
      t->font_synthesis_position, t->font_variant_caps, t->font_variant_east_asian, t->font_variant_ligatures,
      t->font_variant_position, t->font_variant_alternates, t->font_variation_settings, t->text_transform,
      t->text_emphasis_style, t->text_emphasis_position, t->font_variant_emoji, t->hyphenate_character,
      t->word_space_transform, t->line_padding, t->line_fit_edge, t->text_emphasis_skip, t->text_autospace, t->text_autospace_size,
      t->text_spacing_trim, t->line_break, t->word_break, t->overflow_wrap, t->hyphens, t->hyphenate_limit_chars,
      t->tab_size, t->hanging_punctuation, t->text_justify, t->font_synthesis_style};
  size_t n = 0;
  for (size_t i = 0; i < GLAY_TEXT_FIRST_LINE_PROPS; i++) {
    if (!same(root(first, all[i]), root(origin, all[i]))) {
      ids[n++] = all[i];
    }
  }
  return n;
}

/* ---- a span ---- */

/* The features of a span, each tag once (a later setting of a tag replaces the earlier: CSS Fonts 4, 7.2's precedence is
   the order they are set in), in `f`, which has room for every distinct tag its sources can set (features_cap()). */
typedef struct Features {
  GFNT_ShapeFeature * f;
  size_t n;
  size_t cap;
} Features;

static void feature(Features * fs, GFNT_Tag tag, uint32_t value) {
  for (size_t i = 0; i < fs->n; i++) {
    if (fs->f[i].tag == tag) {
      /* In the later place: `kern` and the kerning font-kerning asks for are two tags for one feature. */
      memmove(&fs->f[i], &fs->f[i + 1], (fs->n - i - 1) * sizeof *fs->f);
      fs->n--;
      break;
    }
  }
  if (fs->n < fs->cap) { /* always: the cap counts every tag a source can set */
    fs->f[fs->n].tag = tag;
    fs->f[fs->n].value = value;
    fs->f[fs->n].start = 0;
    fs->f[fs->n].end = GFNT_SHAPE_END;
    fs->n++;
  }
}

static const struct {
  const char * word;
  GFNT_Tag tag;
  uint32_t value;
} keyword_features[] = {
    /* font-variant-ligatures (CSS Fonts 4, 6.4) */
    {"common-ligatures", GFNT_TAG('l', 'i', 'g', 'a'), 1},
    {"common-ligatures", GFNT_TAG('c', 'l', 'i', 'g'), 1},
    {"no-common-ligatures", GFNT_TAG('l', 'i', 'g', 'a'), 0},
    {"no-common-ligatures", GFNT_TAG('c', 'l', 'i', 'g'), 0},
    {"discretionary-ligatures", GFNT_TAG('d', 'l', 'i', 'g'), 1},
    {"no-discretionary-ligatures", GFNT_TAG('d', 'l', 'i', 'g'), 0},
    {"historical-ligatures", GFNT_TAG('h', 'l', 'i', 'g'), 1},
    {"no-historical-ligatures", GFNT_TAG('h', 'l', 'i', 'g'), 0},
    {"contextual", GFNT_TAG('c', 'a', 'l', 't'), 1},
    {"no-contextual", GFNT_TAG('c', 'a', 'l', 't'), 0},
    /* font-variant-numeric (#font-variant-numeric-prop) */
    {"lining-nums", GFNT_TAG('l', 'n', 'u', 'm'), 1},
    {"oldstyle-nums", GFNT_TAG('o', 'n', 'u', 'm'), 1},
    {"proportional-nums", GFNT_TAG('p', 'n', 'u', 'm'), 1},
    {"tabular-nums", GFNT_TAG('t', 'n', 'u', 'm'), 1},
    {"diagonal-fractions", GFNT_TAG('f', 'r', 'a', 'c'), 1},
    {"stacked-fractions", GFNT_TAG('a', 'f', 'r', 'c'), 1},
    {"ordinal", GFNT_TAG('o', 'r', 'd', 'n'), 1},
    {"slashed-zero", GFNT_TAG('z', 'e', 'r', 'o'), 1},
    /* font-variant-east-asian (#font-variant-east-asian-prop) */
    {"jis78", GFNT_TAG('j', 'p', '7', '8'), 1},
    {"jis83", GFNT_TAG('j', 'p', '8', '3'), 1},
    {"jis90", GFNT_TAG('j', 'p', '9', '0'), 1},
    {"jis04", GFNT_TAG('j', 'p', '0', '4'), 1},
    {"simplified", GFNT_TAG('s', 'm', 'p', 'l'), 1},
    {"traditional", GFNT_TAG('t', 'r', 'a', 'd'), 1},
    {"full-width", GFNT_TAG('f', 'w', 'i', 'd'), 1},
    {"proportional-width", GFNT_TAG('p', 'w', 'i', 'd'), 1},
    {"ruby", GFNT_TAG('r', 'u', 'b', 'y'), 1},
    /* font-variant-alternates (#font-variant-alternates-prop) */
    {"historical-forms", GFNT_TAG('h', 'i', 's', 't'), 1},
};

/* Each keyword of `v` (a list or one) that keyword_features[] names, its features. */
static void keywords(Features * fs, const GMARK_CSS_Value * v) {
  size_t n;
  if (!v) {
    return;
  }
  n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    for (size_t j = 0; j < sizeof keyword_features / sizeof keyword_features[0]; j++) {
      if (glay__is_keyword(k, keyword_features[j].word)) {
        feature(fs, keyword_features[j].tag, keyword_features[j].value);
      }
    }
  }
}

bool glay__text_alternates_named(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = root(s, t->font_variant_alternates);
  size_t n;
  if (!v) {
    return false;
  }
  n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (k->kind == GMARK_CSS_VAL_FUNCTION) {
      return true;
    }
  }
  return false;
}

/* The feature type of a font-variant-alternates function (CSS Fonts 4, 6.8), or GMARK_CSS_FEATURE_TYPE_COUNT. */
static GMARK_CSS_Feature_Type alternate_type(const GMARK_CSS_Value * f) {
  static const struct {
    const char * name;
    GMARK_CSS_Feature_Type type;
  } types[] = {{"stylistic", GMARK_CSS_FEATURE_STYLISTIC}, {"styleset", GMARK_CSS_FEATURE_STYLESET},
      {"character-variant", GMARK_CSS_FEATURE_CHARACTER_VARIANT}, {"swash", GMARK_CSS_FEATURE_SWASH},
      {"ornaments", GMARK_CSS_FEATURE_ORNAMENTS}, {"annotation", GMARK_CSS_FEATURE_ANNOTATION}};
  for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
    /* markup holds a function's name in lowercase (CSS Syntax 3: function names are ASCII case-insensitive). */
    if (f->text.data && strlen(types[i].name) == f->text.length && memcmp(f->text.data, types[i].name, f->text.length) == 0) {
      return types[i].type;
    }
  }
  return GMARK_CSS_FEATURE_TYPE_COUNT;
}

/* The values `name` (case-sensitive, #font-feature-values-syntax) has for `type` in `values`, or NULL. */
static const GMARK_CSS_Feature_Value * named_value(const GMARK_CSS_Feature_Values * values, GMARK_CSS_Feature_Type type,
    const GMARK_CSS_String * name) {
  for (size_t i = 0; values && i < values->value_count[type]; i++) {
    const GMARK_CSS_Feature_Value * fv = &values->values[type][i];
    if (fv->name.length == name->length && name->data && memcmp(fv->name.data, name->data, name->length) == 0) {
      return fv;
    }
  }
  return NULL;
}

/* A tag `aa` followed by the two digits of `n` (1 to 99): `ss01`, `cv12`. */
static GFNT_Tag numbered(char a, char b, uint32_t n) {
  return GFNT_TAG(a, b, (char)('0' + n / 10), (char)('0' + n % 10));
}

static void alternate_add(GFNT_ShapeFeature * out, size_t cap, size_t * n, GFNT_Tag tag, uint32_t value) {
  for (size_t i = 0; i < *n; i++) {
    if (out[i].tag == tag) {
      out[i].value = value;
      return;
    }
  }
  if (*n < cap) {
    out[*n].tag = tag;
    out[*n].value = value;
    out[*n].start = 0;
    out[*n].end = GFNT_SHAPE_END;
    ++*n;
  }
}

/* One name of a font-variant-alternates function of `type`, through `values` (CSS Fonts 4, 6.8: salt, ssNN, cvNN,
   swsh and cswh, ornm, nalt; #multi-value-features: a styleset name enables each of its sets, 1 to 99, and a
   character-variant name's first value is the variant, 1 to 99, its second the value it is set to, 1 when absent). A
   name with a count of values its type does not take is a syntax error there, and selects nothing. */
static void alternate_name(const GMARK_CSS_Feature_Values * values, GMARK_CSS_Feature_Type type, const GMARK_CSS_Value * name,
    GFNT_ShapeFeature * out, size_t cap, size_t * n) {
  const GMARK_CSS_Feature_Value * fv;
  if (name->kind != GMARK_CSS_VAL_CUSTOM_IDENT && name->kind != GMARK_CSS_VAL_KEYWORD) {
    return;
  }
  if (!(fv = named_value(values, type, &name->text)) || !fv->value_count) {
    return;
  }
  switch (type) {
  case GMARK_CSS_FEATURE_STYLESET:
    for (size_t i = 0; i < fv->value_count; i++) {
      if (fv->values[i] >= 1 && fv->values[i] <= 99) {
        alternate_add(out, cap, n, numbered('s', 's', fv->values[i]), 1);
      }
    }
    return;
  case GMARK_CSS_FEATURE_CHARACTER_VARIANT:
    if (fv->value_count <= 2 && fv->values[0] >= 1 && fv->values[0] <= 99) {
      alternate_add(out, cap, n, numbered('c', 'v', fv->values[0]), fv->value_count == 2 ? fv->values[1] : 1);
    }
    return;
  default:
    break;
  }
  if (fv->value_count != 1) {
    return;
  }
  switch (type) {
  case GMARK_CSS_FEATURE_STYLISTIC:
    alternate_add(out, cap, n, GFNT_TAG('s', 'a', 'l', 't'), fv->values[0]);
    break;
  case GMARK_CSS_FEATURE_SWASH:
    alternate_add(out, cap, n, GFNT_TAG('s', 'w', 's', 'h'), fv->values[0]);
    alternate_add(out, cap, n, GFNT_TAG('c', 's', 'w', 'h'), fv->values[0]);
    break;
  case GMARK_CSS_FEATURE_ORNAMENTS:
    alternate_add(out, cap, n, GFNT_TAG('o', 'r', 'n', 'm'), fv->values[0]);
    break;
  case GMARK_CSS_FEATURE_ANNOTATION:
    alternate_add(out, cap, n, GFNT_TAG('n', 'a', 'l', 't'), fv->values[0]);
    break;
  default:
    break;
  }
}

/* Each name in a function's arguments (a comma-separated list for styleset() and character-variant()). */
static void alternate_args(const GMARK_CSS_Feature_Values * values, GMARK_CSS_Feature_Type type, const GMARK_CSS_Value * arg,
    GFNT_ShapeFeature * out, size_t cap, size_t * n) {
  if (arg->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < arg->child_count; i++) {
      alternate_args(values, type, &arg->children[i], out, cap, n);
    }
    return;
  }
  alternate_name(values, type, arg, out, cap, n);
}

size_t glay__text_alternates(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Feature_Values * values,
    GFNT_ShapeFeature * out, size_t cap) {
  const GMARK_CSS_Value * v = root(s, t->font_variant_alternates);
  size_t n = 0, count;
  if (!v || !values) {
    return 0;
  }
  count = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < count; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    GMARK_CSS_Feature_Type type;
    if (k->kind != GMARK_CSS_VAL_FUNCTION || (type = alternate_type(k)) == GMARK_CSS_FEATURE_TYPE_COUNT) {
      continue;
    }
    for (size_t j = 0; j < k->child_count; j++) {
      alternate_args(values, type, &k->children[j], out, cap, &n);
    }
  }
  return n;
}

/* Whether lines of text set from `s` are justified between its letters: not every line has to be, and shaping is before the
   lines are known. */
static bool justified_between_letters(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  return glay__text_justify(t, s) == GLAYINLINE_JUSTIFY_INTER_CHARACTER &&
      (is(root(s, t->text_align_all), "justify") || is(root(s, t->text_align_last), "justify"));
}

/* The features in the order of CSS Fonts 4, 7.2: the defaults (the shaper's), then `rule`, those the face's `@font-face`
   rule sets, then those `font-kerning` and `font-variant-*` imply, then what spacing disables, then `font-feature-settings`. */
static void features_of(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GFNT_ShapeFeature * rule,
    size_t rule_count, const GMARK_CSS_Value * numeric,
    const GFNT_ShapeFeature * alternates, size_t alternate_count, double letter_spacing, Features * fs) {
  const GMARK_CSS_Value * v;
  fs->n = 0;
  /* font-kerning (#font-kerning-prop): `auto`, a default, kerns what has proportional widths, so not Han, kana and Hangul, as
     Firefox; Chromium kerns those too, and gives them no proportional widths under `normal`. */
  v = root(s, t->font_kerning);
  if (is(v, "auto")) {
    feature(fs, GFNT_FEATURE_KERNING, GFNT_KERNING_AUTO);
  }
  for (size_t i = 0; i < rule_count; i++) {
    feature(fs, rule[i].tag, rule[i].value);
  }
  if (is(v, "normal")) {
    feature(fs, GFNT_FEATURE_KERNING, 1);
  }
  else if (is(v, "none")) {
    feature(fs, GFNT_FEATURE_KERNING, 0);
  }
  v = root(s, t->font_variant_ligatures);
  if (is(v, "none")) {
    static const GFNT_Tag all[] = {GFNT_TAG('l', 'i', 'g', 'a'), GFNT_TAG('c', 'l', 'i', 'g'), GFNT_TAG('d', 'l', 'i', 'g'),
        GFNT_TAG('h', 'l', 'i', 'g'), GFNT_TAG('c', 'a', 'l', 't')};
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) {
      feature(fs, all[i], 0);
    }
  }
  else {
    keywords(fs, v);
  }
  keywords(fs, numeric);
  keywords(fs, root(s, t->font_variant_east_asian));
  keywords(fs, root(s, t->font_variant_alternates));
  for (size_t i = 0; i < alternate_count; i++) {
    feature(fs, alternates[i].tag, alternates[i].value);
  }
  /* Not CSS's: the forms for scripts, and for scripts of scripts from the second level on (OpenType, "ssty"). The author's
     settings below may take them away, as in Firefox. */
  if (t->ssty) {
    double depth = 0;
    if (number(glay__value_single(root(s, t->math_depth)), &depth) && depth >= 1) {
      feature(fs, GFNT_TAG('s', 's', 't', 'y'), depth >= 2 ? 2 : 1);
    }
  }
  /* 7.2, after `font-variant-*`: a non-zero `letter-spacing` disables the optional ligatures, those
     `font-variant-ligatures` asks for among them (CSS Text 3, 8.2: the user agent should not apply optional ligatures
     between letters spaced apart, "due to either justification or a non-zero value of 'letter-spacing'"). */
  if (letter_spacing != 0 || justified_between_letters(t, s)) {
    feature(fs, GFNT_TAG('l', 'i', 'g', 'a'), 0);
    feature(fs, GFNT_TAG('c', 'l', 'i', 'g'), 0);
    feature(fs, GFNT_TAG('d', 'l', 'i', 'g'), 0);
    feature(fs, GFNT_TAG('h', 'l', 'i', 'g'), 0);
  }
  /* font-feature-settings (#font-feature-settings-prop): `normal`, or a list of [<string> <integer>?|on|off]. */
  v = root(s, t->font_feature_settings);
  if (v && v->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < v->child_count; i++) {
      const GMARK_CSS_Value * item = &v->children[i];
      const GMARK_CSS_Value * name = item->kind == GMARK_CSS_VAL_LIST ? (item->child_count ? &item->children[0] : NULL) : item;
      const GMARK_CSS_Value * value = item->kind == GMARK_CSS_VAL_LIST && item->child_count > 1 ? &item->children[1] : NULL;
      GFNT_Tag tag = tag_of(name);
      double n = 1;
      if (!tag) {
        continue; /* markup refuses an invalid tag at parse time */
      }
      if (value && glay__is_keyword(value, "off")) {
        n = 0;
      }
      else if (value && !glay__is_keyword(value, "on") && !number(value, &n)) {
        n = 1;
      }
      feature(fs, tag, n < 0 ? 0 : n > 0xffff ? 0xffff : (uint32_t)(int32_t)n);
    }
  }
}

/* The location of face `face` (at `given`, the caller's, or NULL for its default) with the axes `settings` names set
   (user coordinates; `optical` the size `opsz` takes unless the settings name it, or < 0 for none): `*out` the given
   location when nothing applies to the face's axes, else a new one from `store`. `place` is `given` in user coordinates, or NULL where
   the caller did not say. */
static GLAY_Result locate(const GFNT_Face * face, const GFNT_Variation * given, const GFNT_F16Dot16 * place,
    const GMARK_CSS_Value * settings, double optical,
    GLAY_TextStore * store, const GFNT_Variation ** out, GLAY_Error * error) {
  size_t axes = 0, applied = 0;
  GFNT_F16Dot16 * user;
  GFNT_F2Dot14 * norm;
  bool * set;
  GFNT_Variation * var;
  *out = given;
  if (!gfnt_face_is_variable(face) || gfnt_face_axis_count(face, &axes, NULL) != GFNT_OK || axes == 0) {
    return GLAY_OK;
  }
  if (axes > 4096) {
    return fail(error, GLAY_ERR_LIMIT, "A face has more axes of variation than layout reads", "font-variation-settings");
  }
  user = (GFNT_F16Dot16 *)glay__text_store_alloc(store, axes * sizeof *user);
  norm = (GFNT_F2Dot14 *)glay__text_store_alloc(store, axes * sizeof *norm);
  set = (bool *)glay__text_store_alloc(store, axes * sizeof *set);
  var = (GFNT_Variation *)glay__text_store_alloc(store, sizeof *var);
  if (!user || !norm || !set || !var) {
    return fail(error, GLAY_ERR_OOM, "Out of memory locating a face", NULL);
  }
  for (size_t i = 0; i < axes; i++) {
    GFNT_Axis axis;
    double want = 0;
    bool wanted = false;
    if (gfnt_face_axis_at(face, i, &axis, NULL) != GFNT_OK) {
      return fail(error, GLAY_ERR_INTERNAL, "The font library could not read a face's axis of variation", "font-variation-settings");
    }
    user[i] = place ? place[i] : axis.def;
    /* CSS Fonts 4, #font-optical-sizing-def: `font-optical-sizing: auto` sets `opsz` to the used font size in CSS px; then
       `font-variation-settings` sets the axes it names, a later setting of one axis replacing an earlier. */
    if (axis.tag == GFNT_TAG('o', 'p', 's', 'z') && optical >= 0) {
      want = optical;
      wanted = true;
    }
    if (settings && settings->kind == GMARK_CSS_VAL_LIST) {
      for (size_t k = 0; k < settings->child_count; k++) {
        const GMARK_CSS_Value * item = &settings->children[k];
        double n = 0;
        if (item->kind == GMARK_CSS_VAL_LIST && item->child_count == 2 && tag_of(&item->children[0]) == axis.tag &&
            number(&item->children[1], &n)) {
          want = n;
          wanted = true;
        }
      }
    }
    if (wanted) {
      /* To 16.16, the nearest (ties away from zero), saturated to its range. */
      double fixed = want * 65536.0;
      fixed = fixed > 2147483647.0 ? 2147483647.0 : fixed < -2147483647.0 ? -2147483647.0 : fixed;
      user[i] = (GFNT_F16Dot16)(fixed >= 0 ? (int32_t)(fixed + 0.5) : -(int32_t)(-fixed + 0.5));
      set[i] = true;
      applied++;
    }
  }
  if (!applied) {
    return GLAY_OK;
  }
  if (gfnt_face_normalize(face, user, axes, norm, axes, NULL) != GFNT_OK) {
    return fail(error, GLAY_ERR_INTERNAL, "The font library could not normalize a face's location", "font-variation-settings");
  }
  /* Without the place, an axis the settings leave keeps the caller's coordinate: right where each axis is normalized on its own, which
     is so but for `avar` version 2. */
  for (size_t i = 0; i < axes; i++) {
    if (!set[i] && !place) {
      norm[i] = given && given->coords && i < given->count ? given->coords[i] : 0;
    }
  }
  var->coords = norm;
  var->count = axes;
  var->delta_rounding = given ? given->delta_rounding : GFNT_DELTA_ROUND_HALF_UP;
  *out = var;
  return GLAY_OK;
}

/* font-size-adjust (CSS Fonts 4, #font-size-adjust-prop): none, or a metric (ex-height when omitted) and a number or from-font. */
void glay__text_size_adjust(const GMARK_CSS_Value * v, GLAYINLINE_SizeAdjust * out) {
  memset(out, 0, sizeof *out);
  if (v && !is(v, "none")) {
    double n = 0;
    out->metric = has(v, "cap-height")   ? GLAYINLINE_SIZE_ADJUST_CAP_HEIGHT
                  : has(v, "ch-width")   ? GLAYINLINE_SIZE_ADJUST_CH_WIDTH
                  : has(v, "ic-width")   ? GLAYINLINE_SIZE_ADJUST_IC_WIDTH
                  : has(v, "ic-height")  ? GLAYINLINE_SIZE_ADJUST_IC_HEIGHT
                                         : GLAYINLINE_SIZE_ADJUST_EX_HEIGHT;
    out->from_font = has(v, "from-font");
    if (!out->from_font) {
      const GMARK_CSS_Value * last = v->kind == GMARK_CSS_VAL_LIST && v->child_count ? &v->children[v->child_count - 1] : v;
      out->value = number(last, &n) && n >= 0 ? n : 0;
    }
  }
}

/* The location of face `i` of `ts`, whose faces are `match`'s, in the style. An `opsz` the face's rule sets stands before automatic optical
   sizing: CSS Fonts 4, "Feature and variation precedence", has the sizing after the rule's settings, and both browsers do not. The
   optical size is in CSS px, and the text is set in device px: at a device pixel ratio of 2 a font of 16px is set at 32 and is still
   one of 16px to its `opsz` axis (both browsers). */
static GLAY_Result located(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GLAYINLINE_TextStyle * ts,
    const GLAY_FontMatch * match, size_t i, GLAY_TextStore * store, const GFNT_Variation ** out, GLAY_Error * error) {
  const bool own = match->faces == ts->faces, fixed = own && match->optical_size_set && match->optical_size_set[i];
  return locate(ts->faces[i], ts->face_variations ? ts->face_variations[i] : ts->variation, own && match->axes ? match->axes[i] : NULL,
      root(s, t->font_variation_settings), !fixed && is(root(s, t->font_optical_sizing), "auto") ? glay__in_css_px(ts->size, s) : -1,
      store, out, error);
}

GLAY_Result glay__text_first_font(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GLAYINLINE_TextStyle * ts,
    const GLAY_FontMatch * match, GLAY_TextStore * store, const GFNT_Variation ** variation, double * size, GLAY_Error * error) {
  GLAYINLINE_TextStyle first = *ts;
  GLAYINLINE_Error e;
  GLAYINLINE_Result got;
  const size_t at = gfnt_first_available_face(ts->faces, ts->face_count);
  GLAY_Result r = located(t, s, ts, match, at, store, variation, error);
  if (r != GLAY_OK) {
    return r;
  }
  first.faces = ts->faces + at;
  first.face_count = 1;
  first.face_variations = NULL;
  first.variation = *variation;
  glay__text_size_adjust(root(s, t->font_size_adjust), &first.size_adjust);
  if ((got = glayinline_first_font_size(&first, size, &e)) != GLAYINLINE_OK) {
    return got == GLAYINLINE_ERR_OOM ? fail(error, GLAY_ERR_OOM, "Out of memory reading the size of a font", NULL)
                                     : fail(error, GLAY_ERR_INTERNAL, "layout-inline refused the font of a style it takes text in", "font-size-adjust");
  }
  return GLAY_OK;
}

static GLAYINLINE_TextSpacingValues spacing_of(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  GLAYINLINE_TextSpacingValues out;
  glay__text_spacing(t, s, &out);
  return out;
}

void glay__text_spacing(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextSpacingValues * out) {
  const GMARK_CSS_Value * a = root(s, t->text_autospace), * m = root(s, t->text_spacing_trim);
  memset(out, 0, sizeof *out);
  out->text_autospace_set = true;
  out->text_spacing_trim_set = true;
  /* CSS Text 4, #text-autospace-property: `normal` and `auto` (the user agent's choice, which is its `normal`) are ideograph-alpha and
     ideograph-numeric. */
  if (has(a, "no-autospace")) {
    out->text_autospace = GLAYINLINE_TEXT_AUTOSPACE_NONE;
  }
  else if (has(a, "ideograph-alpha") && !has(a, "ideograph-numeric")) {
    out->text_autospace = GLAYINLINE_TEXT_AUTOSPACE_ALPHA;
  }
  else if (has(a, "ideograph-numeric") && !has(a, "ideograph-alpha")) {
    out->text_autospace = GLAYINLINE_TEXT_AUTOSPACE_NUMERIC;
  }
  else {
    out->text_autospace = GLAYINLINE_TEXT_AUTOSPACE_NORMAL;
  }
  out->text_autospace_replace = has(a, "replace");
  out->text_autospace_size_set = number(root(s, t->text_autospace_size), &out->text_autospace_size);
  if (out->text_autospace_size_set && out->text_autospace_size > AUTOSPACE_SIZE_MAX) {
    out->text_autospace_size = AUTOSPACE_SIZE_MAX; /* (a number past what layout-inline holds is as large as one can be) */
  }
  /* 6.4: the single keywords, or the three positions (omitted ones trim-start, trim-adjacent, allow-end). */
  if (is(m, "normal") || is(m, "auto")) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_NORMAL;
  }
  else if (is(m, "space-all")) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_SPACE_ALL;
  }
  else if (is(m, "trim-both")) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_TRIM_BOTH;
  }
  else if (is(m, "trim-all")) {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_TRIM_ALL;
  }
  else {
    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_POSITIONS;
    out->text_spacing_trim_start = has(m, "space-start")   ? GLAYINLINE_TRIM_START_SPACE
                                   : has(m, "space-first") ? GLAYINLINE_TRIM_START_SPACE_FIRST
                                                           : GLAYINLINE_TRIM_START_TRIM;
    out->text_spacing_trim_adjacent = has(m, "space-adjacent") ? GLAYINLINE_TRIM_ADJACENT_SPACE : GLAYINLINE_TRIM_ADJACENT_TRIM;
    out->text_spacing_trim_end = has(m, "trim-end")    ? GLAYINLINE_TRIM_END_TRIM
                                 : has(m, "space-end") ? GLAYINLINE_TRIM_END_SPACE
                                                       : GLAYINLINE_TRIM_END_ALLOW;
  }
}

/* How many bytes of a `hyphenate-character` string `s` (`n` bytes of UTF-8) are shown: all of it, or where it holds more
   than the 8 characters layout-inline takes, the longest start of it made of whole grapheme clusters that holds at most
   8. CSS Text 4, #hyphenate-character: "The UA may truncate the used value to a limited number of typographic character
   units; it must not truncate only part of a typographic character unit." A first cluster of more than 8 characters
   leaves nothing, which shows no hyphen and still breaks there, as the empty string does. A string that is not
   well-formed UTF-8 (markup gives none) is kept to before its first ill-formed sequence, on the same terms. */
static size_t hyphen_string(const char * s, size_t n) {
  size_t keep = 0, count = 0;
  for (size_t i = 0; s && i < n;) {
    uint32_t cp = 0;
    bool valid = true;
    size_t m = guni_utf8_decode(s + i, n - i, &cp, &valid);
    if (!valid || !m || ++count > 8) {
      break;
    }
    i += m;
    if (i == n || guni_break_at(NULL, s, n, i)) {
      keep = i;
    }
  }
  return keep;
}

/* `word-space-transform` (CSS Text 4, #word-space-transform-property) as layout-inline's bits. */
static unsigned word_space_of(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = root(s, t->word_space_transform);
  return (has(v, "space") ? (unsigned)GLAYINLINE_WORD_SPACE_TRANSFORM_SPACE : 0u) |
         (has(v, "ideographic-space") ? (unsigned)GLAYINLINE_WORD_SPACE_TRANSFORM_IDEOGRAPHIC_SPACE : 0u) |
         (has(v, "auto-phrase") ? (unsigned)GLAYINLINE_WORD_SPACE_TRANSFORM_AUTO_PHRASE : 0u);
}

/* `line-padding` (CSS Text 4, #line-padding), an absolute length: px, scaled by the element's zoom as every computed
   length is (CSS Viewport 1), saturated at layout's largest (design.md §2). */
double glay__text_line_padding(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  double n = 0;
  if (!px(glay__value_single(root(s, t->line_padding)), &n)) {
    return 0;
  }
  n *= glay__used_zoom(s);
  return n > LENGTH_MAX ? LENGTH_MAX : n < -LENGTH_MAX ? -LENGTH_MAX : n;
}

/* Room enough on the stack for the features of most spans (more than this takes the store). */
#define FEATURES_ON_STACK 96

/* The features a face of a span set from `s` is shaped with, its rule's and its family's alternates among them, from `store`. */
static GLAY_Result span_features(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GFNT_ShapeFeature * rule,
    size_t rule_count, const GMARK_CSS_Value * numeric,
    const GFNT_ShapeFeature * alternates, size_t alternate_count, double letter_spacing, GLAY_TextStore * store,
    const GFNT_ShapeFeature ** out, size_t * count, GLAY_Error * error) {
  Features fs;
  const GMARK_CSS_Value * v = root(s, t->font_feature_settings);
  /* Room for a tag from every setting features_of() makes: four for letter-spacing, `kern`, `ssty`, five for
     `font-variant-ligatures: none`, one for each keyword_features[] entry, each of the rule's, each alternate and each entry of
     font-feature-settings. */
  fs.cap = 11 + sizeof keyword_features / sizeof keyword_features[0] + rule_count + alternate_count +
           (v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 0);
  fs.n = 0;
  /* The store keeps what is used, not the room for the most there could be: a span of a long document has one list, mostly empty. */
  GFNT_ShapeFeature local[FEATURES_ON_STACK];
  fs.f = local;
  if (fs.cap > FEATURES_ON_STACK && !(fs.f = (GFNT_ShapeFeature *)glay__text_store_alloc(store, fs.cap * sizeof *fs.f))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a span's features", NULL);
  }
  features_of(t, s, rule, rule_count, numeric, alternates, alternate_count, letter_spacing, &fs);
  if (fs.f == local && fs.n) {
    if (!(fs.f = (GFNT_ShapeFeature *)glay__text_store_alloc(store, fs.n * sizeof *fs.f))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory setting a span's features", NULL);
    }
    memcpy(fs.f, local, fs.n * sizeof *fs.f);
  }
  *out = fs.n ? fs.f : NULL;
  *count = fs.n;
  return GLAY_OK;
}

GLAY_Result glay__text_span(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Value * numeric,
    const GLAY_TextAlternates * alternates, GLAY_Lang lang, const GLAY_FontMatch * match, GLAYINLINE_TextStyle * ts,
    GLAY_TextStore * store, GLAY_Error * error) {
  const GMARK_CSS_Value * v;
  GLAYINLINE_ContentLanguage content;
  GFNT_Tag ot;
  GLAY_Result r;
  const GFNT_ShapeFeature * const * rules = ts->face_features; /* what glay__inline_text_style() took from the match */
  const size_t * rule_counts = ts->face_feature_counts;
  if ((r = span_features(t, s, NULL, 0, numeric, alternates ? alternates->every : NULL, alternates ? alternates->every_count : 0,
           ts->letter_spacing, store, &ts->features, &ts->feature_count, error)) != GLAY_OK) {
    return r;
  }
  if (ts->face_count && (rules || (alternates && alternates->each))) {
    /* A list for each face; `features` above, with neither a rule's nor alternates each its own, is what a fallback provider's faces take. */
    const GFNT_ShapeFeature ** each = (const GFNT_ShapeFeature **)glay__text_store_alloc(store, ts->face_count * sizeof *each);
    size_t * counts = (size_t *)glay__text_store_alloc(store, ts->face_count * sizeof *counts);
    if (!each || !counts) {
      return fail(error, GLAY_ERR_OOM, "Out of memory setting a span's features", NULL);
    }
    for (size_t i = 0; i < ts->face_count; i++) {
      const bool own = alternates && alternates->each;
      if ((r = span_features(t, s, rules ? rules[i] : NULL, rules ? rule_counts[i] : 0, numeric,
               own ? alternates->each[i] : alternates ? alternates->every : NULL,
               own ? alternates->each_count[i] : alternates ? alternates->every_count : 0, ts->letter_spacing, store,
               &each[i], &counts[i], error)) != GLAY_OK) {
        return r;
      }
    }
    ts->face_features = each;
    ts->face_feature_counts = counts;
  }
  /* The language: the content language's (for the shaper's language system, the CJK rules, the case mappings), with
     `font-language-override` replacing the language system (CSS Fonts 4, #font-language-override-prop). */
  lang_tags(lang, &ot, &content);
  ts->content_language = content;
  ts->case_tailoring = tailoring(lang);
  v = root(s, t->font_language_override);
  ts->language = v && v->kind == GMARK_CSS_VAL_STRING ? tag_of(v) : ot;
  /* Each face's location. */
  {
    const GFNT_Variation ** each = NULL;
    bool any = false;
    if (ts->face_count) {
      if (!(each = (const GFNT_Variation **)glay__text_store_alloc(store, ts->face_count * sizeof *each))) {
        return fail(error, GLAY_ERR_OOM, "Out of memory locating a span's faces", NULL);
      }
    }
    for (size_t i = 0; i < ts->face_count; i++) {
      const GFNT_Variation * given = ts->face_variations ? ts->face_variations[i] : ts->variation;
      if ((r = located(t, s, ts, match, i, store, &each[i], error)) != GLAY_OK) {
        return r;
      }
      any = any || each[i] != given;
    }
    if (any) {
      ts->face_variations = each;
      ts->variation = NULL;
    }
  }
  /* font-variant-caps and -position (CSS Fonts 4, #font-variant-caps-prop, #font-variant-position-prop), synthesized where the face lacks them unless font-synthesis says not. */
  v = root(s, t->font_variant_caps);
  ts->caps = is(v, "small-caps")        ? GFNT_CAPS_SMALL
             : is(v, "all-small-caps")  ? GFNT_CAPS_ALL_SMALL
             : is(v, "petite-caps")     ? GFNT_CAPS_PETITE
             : is(v, "all-petite-caps") ? GFNT_CAPS_ALL_PETITE
             : is(v, "unicase")         ? GFNT_CAPS_UNICASE
             : is(v, "titling-caps")    ? GFNT_CAPS_TITLING
                                        : GFNT_CAPS_NORMAL;
  v = root(s, t->font_variant_position);
  ts->position = is(v, "sub") ? GFNT_POSITION_SUB : is(v, "super") ? GFNT_POSITION_SUPER : GFNT_POSITION_NORMAL;
  ts->forbid_synthesis = (is(root(s, t->font_synthesis_small_caps), "none") ? GFNT_SYNTHESIS_NO_SMALL_CAPS : 0u) |
                         (is(root(s, t->font_synthesis_position), "none") ? GFNT_SYNTHESIS_NO_POSITION : 0u);
  glay__text_size_adjust(root(s, t->font_size_adjust), &ts->size_adjust);
  /* font-variant-emoji (CSS Fonts 4, #font-variant-emoji-prop): layout-inline presents the Emoji Presentation
     Participating Code Points as if the selector followed each, and picks among the span's faces by it. */
  v = root(s, t->font_variant_emoji);
  ts->font_variant_emoji = is(v, "text")      ? GLAYINLINE_FONT_VARIANT_EMOJI_TEXT
                           : is(v, "emoji")   ? GLAYINLINE_FONT_VARIANT_EMOJI_EMOJI
                           : is(v, "unicode") ? GLAYINLINE_FONT_VARIANT_EMOJI_UNICODE
                                              : GLAYINLINE_FONT_VARIANT_EMOJI_NORMAL;
  /* hyphenate-character (CSS Text 4, #hyphenate-character): `auto` is layout-inline's NULL; a string, as hyphen_string()
     keeps it. */
  ts->hyphenate_character = NULL;
  v = glay__value_single(root(s, t->hyphenate_character));
  if (v && v->kind == GMARK_CSS_VAL_STRING) {
    size_t n = hyphen_string(v->text.data, v->text.length);
    char * copy = (char *)glay__text_store_alloc(store, n + 1);
    if (!copy) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a span's hyphenate-character", NULL);
    }
    if (n) {
      memcpy(copy, v->text.data, n);
    }
    copy[n] = '\0';
    ts->hyphenate_character = copy;
  }
  /* text-transform (CSS Text 4, 2.1). `math-auto` (MathML Core, "The math-auto transform") combines with nothing: it
     applies to a text node of a single character, which a span stands for only where it is the whole of one (inline.c,
     single_character_node()). */
  v = root(s, t->text_transform);
  {
    unsigned tt = 0;
    tt |= has(v, "capitalize") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_CAPITALIZE
          : has(v, "uppercase") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_UPPERCASE
          : has(v, "lowercase") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_LOWERCASE
                                : 0u;
    tt |= has(v, "full-width") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_FULL_WIDTH : 0u;
    tt |= has(v, "full-size-kana") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_FULL_SIZE_KANA : 0u;
    tt |= has(v, "math-auto") ? (unsigned)GLAYINLINE_TEXT_TRANSFORM_MATH_AUTO : 0u;
    ts->text_transform = (GLAYINLINE_TextTransform)tt;
    /* The language's case mappings are for a case transform; layout-inline takes a tailoring only with one. */
    if (!(tt & (unsigned)GLAYINLINE_TEXT_TRANSFORM_CASE_MASK)) {
      ts->case_tailoring = GLAYINLINE_CASE_TAILORING_NONE;
    }
  }
  /* text-combine-upright (CSS Writing Modes 4, #text-combine-upright): no effect in horizontal text, which layout-inline knows. */
  v = root(s, t->text_combine_upright);
  ts->text_combine_upright = is(v, "all") ? GLAYINLINE_TEXT_COMBINE_ALL : has(v, "digits") ? GLAYINLINE_TEXT_COMBINE_DIGITS
                                                                                         : GLAYINLINE_TEXT_COMBINE_NONE;
  ts->combine_digits = 0;
  if (ts->text_combine_upright == GLAYINLINE_TEXT_COMBINE_DIGITS && v->kind == GMARK_CSS_VAL_LIST && v->child_count > 1) {
    double n = 2;
    if (number(&v->children[1], &n) && n >= 2 && n <= 4) {
      ts->combine_digits = (unsigned)n;
    }
  }
  ts->spacing = spacing_of(t, s);
  ts->word_space_transform = word_space_of(t, s);
  ts->line_padding = glay__text_line_padding(t, s);
  return GLAY_OK;
}

/* ---- the paragraph ---- */

/* The advance of the character `sp` of `ts`, px (0 when it cannot be had): in the first of its faces that has it, at the size that face is
   set at. */
static double char_advance(GLAY_Advances * cache, const GLAYINLINE_TextStyle * ts, uint32_t sp);

double glay__text_char_advance(const GLAYINLINE_TextStyle * ts, uint32_t sp) {
  return char_advance(NULL, ts, sp);
}

/* What `o` and the rest ask `face` for, as a slot's key; false where it has more than a slot holds. */
static bool advance_key(const GFNT_Face * face, uint32_t cp, const GFNT_ShapeOptions * o, GLAY_Advance * key) {
  const size_t coords = o->variation ? o->variation->count : 0;
  if (o->feature_count > GLAY_ADVANCE_FEATURES || coords > GLAY_ADVANCE_COORDS || (coords && !o->variation->coords)) {
    return false;
  }
  memset(key, 0, sizeof *key); /* (padding is compared too) */
  key->face = face;
  key->cp = cp;
  key->value_count = (uint32_t)o->feature_count;
  for (size_t i = 0; i < o->feature_count; i++) {
    key->values[i][0] = o->features[i].tag;
    key->values[i][1] = o->features[i].value;
    key->ranges[i][0] = o->features[i].start;
    key->ranges[i][1] = o->features[i].end;
  }
  /* (No coordinates and no location are the default both; a rounding with no coordinate rounds nothing.) */
  key->coord_count = (uint32_t)coords;
  for (size_t i = 0; i < coords; i++) {
    key->coords[i] = o->variation->coords[i];
  }
  if (coords) {
    key->rounding = o->variation->delta_rounding;
  }
  return true;
}

static double char_advance(GLAY_Advances * cache, const GLAYINLINE_TextStyle * ts, uint32_t sp) {
  uint16_t upem = 0;
  GFNT_ShapeOptions o;
  GFNT_ShapedRun run;
  double adv = 0, size = 0;
  uint32_t glyph = 0;
  size_t at = 0;
  if (!ts || !ts->face_count) {
    return 0;
  }
  while (at < ts->face_count && (gfnt_face_glyph_for_codepoint(ts->faces[at], sp, &glyph, NULL) != GFNT_OK || !glyph)) {
    at++;
  }
  if (at == ts->face_count) {
    at = gfnt_first_available_face(ts->faces, ts->face_count);
  }
  if (gfnt_face_units_per_em(ts->faces[at], &upem, NULL) != GFNT_OK || !upem) {
    return 0;
  }
  memset(&o, 0, sizeof o);
  memset(&run, 0, sizeof run);
  o.features = ts->face_features ? ts->face_features[at] : ts->features;
  o.feature_count = ts->face_features ? ts->face_feature_counts[at] : ts->feature_count;
  o.variation = ts->face_variations ? ts->face_variations[at] : ts->variation;
  GLAY_Advance key;
  GLAY_Advance * kept = NULL;
  const bool keyed = cache && advance_key(ts->faces[at], sp, &o, &key);
  for (size_t i = 0; keyed && !kept && i < GLAY_ADVANCE_SLOTS; i++) {
    if (!memcmp(&cache->slot[i], &key, offsetof(GLAY_Advance, advance))) {
      kept = &cache->slot[i];
    }
  }
  if (kept) {
    adv = kept->advance;
  }
  else {
    if (gfnt_face_shape(ts->faces[at], &sp, 1, &o, NULL, &run, NULL) != GFNT_OK) {
      return 0;
    }
    for (size_t i = 0; i < run.count; i++) {
      adv += run.glyphs[i].x_advance;
    }
    gfnt_shaped_run_free(&run);
    if (keyed) {
      key.advance = adv;
      memcpy(&cache->slot[cache->next++ % GLAY_ADVANCE_SLOTS], &key, sizeof key); /* (its padding with it) */
    }
  }
  /* At the size the face is set at, as the spaces of the text are. */
  return glayinline_face_size(ts, at, &size, NULL) == GLAYINLINE_OK ? adv * size / upem : 0;
}

/* text-justify (CSS Text 4, #text-justify-property): auto is the user agent's, which layout-inline's AUTO is (Chromium's).
   `no-compress` beside a value is that value, and alone `auto` (the grammar's `[ auto | none | inter-word |
   inter-character | ruby ] || no-compress`): it says no justification may reduce spacing, which none of layout-inline's
   does. */
GLAYINLINE_Justify glay__text_justify(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = root(s, t->text_justify);
  return has(v, "none")              ? GLAYINLINE_JUSTIFY_NONE
         : has(v, "inter-word")      ? GLAYINLINE_JUSTIFY_INTER_WORD
         : has(v, "inter-character") ? GLAYINLINE_JUSTIFY_INTER_CHARACTER
         : has(v, "ruby")            ? GLAYINLINE_JUSTIFY_RUBY
                                     : GLAYINLINE_JUSTIFY_AUTO;
}

/* The text properties that apply to text and so to each inline box (GLAYINLINE_TextRules), of `s`; `strut` is the root
   inline box's span style, whose space a `tab-size` number counts in (CSS Text 4, #tab-size-property: "the block
   container's" spaces). */
void glay__text_rules(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GLAYINLINE_TextStyle * strut,
    GLAYINLINE_TextRules * out) {
  const GMARK_CSS_Value * v;
  memset(out, 0, sizeof *out);
  /* line-break (CSS Text 4, #line-break-property): `auto` is the user agent's, its `normal`. */
  v = root(s, t->line_break);
  out->line_break = is(v, "strict")     ? GLAYINLINE_LINE_BREAK_STRICT
                   : is(v, "loose")    ? GLAYINLINE_LINE_BREAK_LOOSE
                   : is(v, "anywhere") ? GLAYINLINE_LINE_BREAK_ANYWHERE
                                       : GLAYINLINE_LINE_BREAK_NORMAL;
  v = root(s, t->word_break);
  out->word_break = is(v, "break-all")     ? GLAYINLINE_WORD_BREAK_BREAK_ALL
                   : is(v, "keep-all")    ? GLAYINLINE_WORD_BREAK_KEEP_ALL
                   : is(v, "keep-hangul") ? GLAYINLINE_WORD_BREAK_KEEP_HANGUL
                   : is(v, "break-word")  ? GLAYINLINE_WORD_BREAK_BREAK_WORD
                   : is(v, "auto-phrase") ? GLAYINLINE_WORD_BREAK_AUTO_PHRASE
                   : is(v, "manual")      ? GLAYINLINE_WORD_BREAK_MANUAL
                                          : GLAYINLINE_WORD_BREAK_NORMAL;
  v = root(s, t->overflow_wrap);
  out->overflow_wrap = is(v, "anywhere")     ? GLAYINLINE_OVERFLOW_WRAP_ANYWHERE
                      : is(v, "break-word") ? GLAYINLINE_OVERFLOW_WRAP_BREAK_WORD
                                            : GLAYINLINE_OVERFLOW_WRAP_NORMAL;
  /* hyphens and hyphenate-limit-chars (CSS Text 4, #hyphenation): `auto` limits are the user agent's, 5, 2 and 2 as Chromium has them.
     The computed value holds the third, which an author may omit (it is then the second). Under `auto` the hyphenator is each span's language's, and the value is manual where no span has patterns, which
     the caller sets (inline.c, hyphenators_make()). */
  v = root(s, t->hyphens);
  out->hyphens = is(v, "none")   ? GLAYINLINE_HYPHENS_NONE
                 : is(v, "auto") ? GLAYINLINE_HYPHENS_AUTO
                                 : GLAYINLINE_HYPHENS_MANUAL;
  v = root(s, t->hyphenate_limit_chars);
  {
    double limit[3] = {5, 2, 2}, n = 0;
    size_t count = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
    for (size_t i = 0; i < count && i < 3; i++) {
      const GMARK_CSS_Value * k = v && v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
      if (number(k, &n) && n >= 0) {
        limit[i] = n;
      }
    }
    out->hyphenate_limit_word = (size_t)limit[0];
    out->hyphenate_limit_before = (size_t)limit[1];
    out->hyphenate_limit_after = (size_t)limit[2];
  }
  out->justify = glay__text_justify(t, s);
  /* hanging-punctuation (CSS Text 4, #hanging-punctuation-property). */
  v = root(s, t->hanging_punctuation);
  out->hanging_punctuation = (has(v, "first") ? (unsigned)GLAYINLINE_HANGING_FIRST : 0u) |
                            (has(v, "last") ? (unsigned)GLAYINLINE_HANGING_LAST : 0u) |
                            (has(v, "force-end") ? (unsigned)GLAYINLINE_HANGING_FORCE_END : 0u) |
                            (has(v, "allow-end") ? (unsigned)GLAYINLINE_HANGING_ALLOW_END : 0u);
  /* tab-size (CSS Text 4, #tab-size-property): a number of the block container's spaces (with its letter- and
     word-spacing), or a length; either saturated at layout's largest length (design.md §2), as a spacing past it is. */
  v = glay__value_single(root(s, t->tab_size));
  {
    double n = 0;
    if (px(v, &n)) {
      out->tab_width = n * glay__used_zoom(s); /* unscaled, as every computed length (CSS Viewport 1) */
    }
    else if (number(v, &n)) {
      out->tab_width = n * (char_advance(t->advances, strut, 0x20) + (strut ? strut->letter_spacing + strut->word_spacing : 0));
    }
    if (out->tab_width > LENGTH_MAX) {
      out->tab_width = LENGTH_MAX;
    }
    /* A width of 0 is layout-inline's eight spaces: a tab-size of 0 is the smallest it takes instead. */
    if (out->tab_width <= 0) {
      out->tab_width = 1.0 / 1024;
    }
  }
}

bool glay__text_rules_equal(const GLAYINLINE_TextRules * a, const GLAYINLINE_TextRules * b) {
  return a->line_break == b->line_break && a->word_break == b->word_break && a->overflow_wrap == b->overflow_wrap &&
         a->hyphens == b->hyphens && a->hyphenate_limit_word == b->hyphenate_limit_word &&
         a->hyphenate_limit_before == b->hyphenate_limit_before && a->hyphenate_limit_after == b->hyphenate_limit_after &&
         a->tab_width == b->tab_width && a->hanging_punctuation == b->hanging_punctuation && a->justify == b->justify;
}

void glay__text_paragraph(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Computed_Style * line,
    const GLAYINLINE_TextStyle * strut, GLAY_TextZone * zone, GLAYINLINE_ParagraphOptions * po) {
  const GMARK_CSS_Value * v;
  GLAYINLINE_TextRules rules;
  glay__text_rules(t, line, strut, &rules);
  po->line_break = rules.line_break;
  po->word_break = rules.word_break;
  po->overflow_wrap = rules.overflow_wrap;
  /* (`auto` here is manual until hyphenators_make() finds a span with patterns.) */
  po->hyphens = rules.hyphens == GLAYINLINE_HYPHENS_AUTO ? GLAYINLINE_HYPHENS_MANUAL : rules.hyphens;
  po->hyphenate_limit_word = rules.hyphenate_limit_word;
  po->hyphenate_limit_before = rules.hyphenate_limit_before;
  po->hyphenate_limit_after = rules.hyphenate_limit_after;
  po->tab_width = rules.tab_width;
  po->hanging_punctuation = rules.hanging_punctuation;
  po->justify = rules.justify;
  po->word_space_transform = word_space_of(t, line);
  v = root(s, t->text_wrap_style);
  po->text_wrap_style = is(v, "balance")                 ? GLAYINLINE_TEXT_WRAP_BALANCE
                        : is(v, "stable")                ? GLAYINLINE_TEXT_WRAP_STABLE
                        : is(v, "pretty")                ? GLAYINLINE_TEXT_WRAP_PRETTY
                        : is(v, "avoid-short-last-line") ? GLAYINLINE_TEXT_WRAP_AVOID_SHORT_LAST_LINE
                                                         : GLAYINLINE_TEXT_WRAP_AUTO;
  /* hyphenate-limit-zone, -lines and -last (CSS Text 4, 6.4), which apply to block containers: the paragraph's. What break ends its last line is
     Room::fragment. */
  if (!zone_of(root(s, t->hyphenate_limit_zone), glay__used_zoom(s), &po->hyphenate_limit_zone,
          &po->hyphenate_limit_zone_fraction)) {
    po->hyphenate_limit_zone = po->hyphenate_limit_zone_fraction = 0;
    zone->value = glay__value_single(root(s, t->hyphenate_limit_zone));
    zone->zoom = glay__used_zoom(s);
    po->hyphenate_limit_zone_of = zone_of_line;
    po->hyphenate_limit_zone_ctx = zone;
  }
  {
    double n = 0;
    /* An <integer [0,infinity]>, or `no-limit`; a count past what a size_t holds limits nothing more than its largest. */
    if (number(glay__value_single(root(s, t->hyphenate_limit_lines)), &n) && n >= 0) {
      po->hyphenate_limit_lines_given = true;
      po->hyphenate_limit_lines = n < (double)SIZE_MAX ? (size_t)n : SIZE_MAX;
    }
  }
  v = root(s, t->hyphenate_limit_last);
  po->hyphenate_limit_last = is(v, "always")   ? GLAYINLINE_HYPHENATE_LIMIT_LAST_ALWAYS
                             : is(v, "column") ? GLAYINLINE_HYPHENATE_LIMIT_LAST_COLUMN
                             : is(v, "page")   ? GLAYINLINE_HYPHENATE_LIMIT_LAST_PAGE
                             : is(v, "spread") ? GLAYINLINE_HYPHENATE_LIMIT_LAST_SPREAD
                                               : GLAYINLINE_HYPHENATE_LIMIT_LAST_NONE;
  /* The spacing defaults: the block container's own, which each span overrides with its element's. */
  {
    GLAYINLINE_TextSpacingValues sv;
    glay__text_spacing(t, s, &sv);
    po->text_autospace = sv.text_autospace;
    po->text_autospace_replace = sv.text_autospace_replace;
    po->text_autospace_size = sv.text_autospace_size;
    po->text_autospace_size_set = sv.text_autospace_size_set;
    po->text_spacing_trim = sv.text_spacing_trim;
    po->text_spacing_trim_start = sv.text_spacing_trim_start;
    po->text_spacing_trim_adjacent = sv.text_spacing_trim_adjacent;
    po->text_spacing_trim_end = sv.text_spacing_trim_end;
  }
}

bool glay__text_emphasis(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s, GLAYINLINE_Annotation * out) {
  const GMARK_CSS_Value * v = root(s, t->text_emphasis_style), * pos = root(s, t->text_emphasis_position);
  memset(out, 0, sizeof *out);
  if (!v || is(v, "none")) {
    return false;
  }
  out->kind = GLAYINLINE_ANNOTATION_EMPHASIS;
  /* CSS Text Decoration 4, #text-emphasis-style-property: a mark is centered on the character it marks. */
  out->align = GLAYINLINE_ANNOTATION_ALIGN_CENTER;
  /* CSS Text Decoration 4, #text-emphasis-position-property: over or under in a horizontal typographic mode (horizontal-tb
     and the sideways modes), right or left (right when omitted) in vertical-rl and vertical-lr, whose line-over side is the
     right one. */
  {
    const GMARK_CSS_Value * wm = root(s, t->writing_mode);
    bool vertical = wm && (is(wm, "vertical-rl") || is(wm, "vertical-lr"));
    out->position = has(pos, vertical ? "left" : "under") ? GLAYINLINE_ANNOTATION_UNDER : GLAYINLINE_ANNOTATION_OVER;
  }
  /* #text-emphasis-skip: `spaces || punctuation || symbols || narrow`, each keyword one of layout-inline's bits (its 0,
     the initial value, is the same as `spaces punctuation`). */
  {
    const GMARK_CSS_Value * k = root(s, t->text_emphasis_skip);
    out->emphasis_skip = (has(k, "spaces") ? (unsigned)GLAYINLINE_EMPHASIS_SKIP_SPACES : 0u) |
                         (has(k, "punctuation") ? (unsigned)GLAYINLINE_EMPHASIS_SKIP_PUNCTUATION : 0u) |
                         (has(k, "symbols") ? (unsigned)GLAYINLINE_EMPHASIS_SKIP_SYMBOLS : 0u) |
                         (has(k, "narrow") ? (unsigned)GLAYINLINE_EMPHASIS_SKIP_NARROW : 0u);
  }
  {
    const GMARK_CSS_Value * one = glay__value_single(v);
    if (one && one->kind == GMARK_CSS_VAL_STRING) {
      out->mark_kind = GLAYINLINE_EMPHASIS_MARK_STRING;
      out->text = one->text.data;
      out->text_length = one->text.length;
      out->filled = true;
      return out->text_length > 0;
    }
  }
  out->filled = !has(v, "open");
  out->mark_kind = has(v, "dot")            ? GLAYINLINE_EMPHASIS_MARK_DOT
                   : has(v, "circle")       ? GLAYINLINE_EMPHASIS_MARK_CIRCLE
                   : has(v, "double-circle") ? GLAYINLINE_EMPHASIS_MARK_DOUBLE_CIRCLE
                   : has(v, "triangle")     ? GLAYINLINE_EMPHASIS_MARK_TRIANGLE
                   : has(v, "sesame")       ? GLAYINLINE_EMPHASIS_MARK_SESAME
                                            : GLAYINLINE_EMPHASIS_MARK_DEFAULT;
  return true;
}

bool glay__text_stretch(const GLAY_TextProps * t, const GMARK_CSS_Computed_Style * s) {
  return is(root(s, t->inline_sizing), "stretch");
}
