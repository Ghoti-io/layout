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
 *
 * Its parts (paragraph_internal.h): inline_room.c, the line boxes; inline_lines.c, their fragments; inline_clamp.c, the
 * lines that end in a mark; and inline_ruby.c, inline_letter.c and inline_atoms.c.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/color.h>
#include <ghoti.io/font/svg.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

const GMARK_CSS_Value * glay__inline_get(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  return glay__value_single(gmark_css_computed_root(s, id));
}

static const GMARK_CSS_Value * oroot(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  (void)env;
  return gmark_css_computed_root(s, id);
}

static const GMARK_CSS_Value * oget(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  return glay__value_single(oroot(env, s, id));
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

/* A computed length as CSS pixels: markup computes every absolute length to px, unscaled, and `zoom` (the effective zoom
   of the element whose value it is, CSS Viewport 1) multiplies it. Saturated as saturate_px() does. */
static bool px_of(const GMARK_CSS_Value * v, double zoom, double * out, bool * clamped) {
  if (v && v->kind == GMARK_CSS_VAL_ZERO) {
    *out = 0;
    return true;
  }
  if (v && v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX && v->number == v->number) {
    *out = saturate_px(v->number * zoom, clamped);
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
  return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An inline-level box was laid out on its own; its block container lays it out",
      mode->name);
}

static void never_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  (void)local;
}

/* ---- the fonts ---- */

typedef struct GLAY_PartSlot {
  const GLAY_Box * box; /* NULL: empty */
  unsigned flags;
} GLAY_PartSlot;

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
      {offsetof(GLAY_InlineProps, content), "content"}, {offsetof(GLAY_InlineProps, list_style_type), "list-style-type"},
      {offsetof(GLAY_InlineProps, white_space_collapse), "white-space-collapse"},
      {offsetof(GLAY_InlineProps, text_wrap_mode), "text-wrap-mode"},
      {offsetof(GLAY_InlineProps, color), "color"}, {offsetof(GLAY_InlineProps, text_shadow), "text-shadow"},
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
      {offsetof(GLAY_InlineProps, text_box_trim), "text-box-trim"},
      {offsetof(GLAY_InlineProps, text_box_edge), "text-box-edge"},
      {offsetof(GLAY_InlineProps, initial_letter), "initial-letter"},
      {offsetof(GLAY_InlineProps, initial_letter_align), "initial-letter-align"},
      {offsetof(GLAY_InlineProps, initial_letter_wrap), "initial-letter-wrap"},
      {offsetof(GLAY_InlineProps, text_decoration_line), "text-decoration-line"},
      {offsetof(GLAY_InlineProps, float_), "float"},
      {offsetof(GLAY_InlineProps, position), "position"},
      {offsetof(GLAY_InlineProps, ruby_position), "ruby-position"},
      {offsetof(GLAY_InlineProps, ruby_align), "ruby-align"},
      {offsetof(GLAY_InlineProps, ruby_merge), "ruby-merge"},
      {offsetof(GLAY_InlineProps, ruby_overhang), "ruby-overhang"},
      {offsetof(GLAY_InlineProps, visibility), "visibility"},
  };
  memset(env, 0, sizeof *env);
  env->a = a;
  env->flow = flow;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
    GMARK_CSS_Property_Id id = gmark_css_registry_find_property(registry, names[i].name, strlen(names[i].name));
    if (id == GMARK_CSS_PROPERTY_NONE) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property inline layout reads", names[i].name);
    }
    memcpy((char *)&env->p + names[i].offset, &id, sizeof id);
  }
  if (fonts) {
    if (fonts->size < offsetof(GLAY_Fonts, provider) + sizeof(fonts->provider) || !fonts->match) {
      return glay__inline_fail(error, GLAY_ERR_INVALID, "The fonts table needs its size and a match callback", "fonts");
    }
    env->has_fonts = true;
    glay__fonts_copy(&env->fonts, fonts);
  }
  {
    GLAY_Result r = glay__font_cache_init(&env->fonts_cache, fonts, a, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  {
    GLAY_Result r = glay__text_props_init(&env->t, registry, error);
    if (r != GLAY_OK) {
      glay__font_cache_free(&env->fonts_cache);
      return r;
    }
    env->t.advances = &env->advances;
    (void)glay__hyphenation_init(&env->hyph, NULL, 0, a, NULL);
  }
  env->max_text_bytes = limits->max_text_bytes;
  env->max_math_glyphs = (uint32_t)limits->max_math_glyphs; /* at most 2^24 */
  env->max_shape_pixels = limits->max_shape_pixels;
  env->max_shape_steps = limits->max_shape_steps;
  env->inline_mode.name = "inline box";
  env->inline_mode.step = never_step;
  env->inline_mode.release = never_release;
  env->text_mode.name = "text run";
  env->text_mode.step = never_step;
  env->text_mode.release = never_release;
  env->break_mode.name = "forced line break";
  env->break_mode.step = never_step;
  env->break_mode.release = never_release;
  env->atomic_data.props = flow;
  env->atomic_data.inl = env;
  env->atomic_data.independent = true;
  env->atomic_data.atomic = true;
  env->atomic_mode.name = "inline-block";
  env->atomic_mode.step = glay__block_step;
  env->atomic_mode.release = glay__block_release;
  env->atomic_mode.ctx = &env->atomic_data;
  env->atomic_flex_data = env->atomic_data;
  env->atomic_flex_data.flex = true;
  env->atomic_flex_mode = env->atomic_mode;
  env->atomic_flex_mode.name = "inline-flex";
  env->atomic_flex_mode.ctx = &env->atomic_flex_data;
  env->atomic_grid_data = env->atomic_flex_data;
  env->atomic_grid_data.grid = true;
  env->atomic_grid_mode = env->atomic_flex_mode;
  env->atomic_grid_mode.name = "inline-grid";
  env->atomic_grid_mode.ctx = &env->atomic_grid_data;
  return GLAY_OK;
}

void glay__inline_env_free(GLAY_InlineEnv * env) {
  glay__inline_kept_clear(env);
  glay__hyphenation_free(&env->hyph);
  guni_sa_dictionary_free(env->sa_dict);
  env->sa_dict = NULL;
  glay__math_constructions_free(env);
  glay__font_cache_free(&env->fonts_cache);
  env->a->free_fn(env->a->ctx, env->parts);
  env->parts = NULL;
  env->parts_cap = env->parts_count = 0;
  glay__inline_first_lines_clear(env);
  env->a->free_fn(env->a->ctx, env->first_lines);
  env->first_lines = NULL;
  env->first_lines_cap = 0;
}

GLAY_Lang glay__inline_lang(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  GLAY_Lang out = {NULL, 0};
  if (!env->tree || !glay_styled_tree_has(env->tree, GLAY_STYLED_CB_LANG)) {
    return out;
  }
  for (; box; box = glay_box_parent(box)) {
    GLAY_Node n = glay_box_node(box);
    if (n && env->tree->kind(env->tree->user, n) == GLAY_NODE_ELEMENT) {
      return glay__lang_of(env->langs, env->tree, n);
    }
  }
  return out;
}

/* ---- the ::first-line styles of the box tree ---- */

typedef struct GLAY_FirstLineSlot {
  const GLAY_Box * box; /* NULL: empty */
  const GMARK_CSS_Computed_Style * style;
} GLAY_FirstLineSlot;

GLAY_Result glay__inline_first_line_put(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error) {
  size_t j;
  if ((env->first_lines_count + 1) * 2 > env->first_lines_cap) {
    size_t cap = env->first_lines_cap ? env->first_lines_cap * 2 : 16;
    GLAY_FirstLineSlot * s = (GLAY_FirstLineSlot *)env->a->calloc_fn(env->a->ctx, cap, sizeof *s);
    if (!s) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-line style", NULL);
    }
    for (size_t i = 0; i < env->first_lines_cap; i++) {
      if (env->first_lines[i].box) {
        size_t k = (size_t)hash_ptr(env->first_lines[i].box) & (cap - 1);
        while (s[k].box) {
          k = (k + 1) & (cap - 1);
        }
        s[k] = env->first_lines[i];
      }
    }
    env->a->free_fn(env->a->ctx, env->first_lines);
    env->first_lines = s;
    env->first_lines_cap = cap;
  }
  j = (size_t)hash_ptr(box) & (env->first_lines_cap - 1);
  while (env->first_lines[j].box && env->first_lines[j].box != box) {
    j = (j + 1) & (env->first_lines_cap - 1);
  }
  if (env->first_lines[j].box) {
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(env->first_lines[j].style));
  }
  else {
    env->first_lines[j].box = box;
    env->first_lines_count++;
  }
  env->first_lines[j].style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(style));
  return GLAY_OK;
}

const GMARK_CSS_Computed_Style * glay__inline_first_line_get(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  if (!env->first_lines_count) {
    return NULL;
  }
  for (size_t j = (size_t)hash_ptr(box) & (env->first_lines_cap - 1);; j = (j + 1) & (env->first_lines_cap - 1)) {
    if (!env->first_lines[j].box) {
      return NULL;
    }
    if (env->first_lines[j].box == box) {
      return env->first_lines[j].style;
    }
  }
}

void glay__inline_first_lines_clear(GLAY_InlineEnv * env) {
  for (size_t j = 0; j < env->first_lines_cap; j++) {
    if (env->first_lines[j].box) {
      gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(env->first_lines[j].style));
    }
  }
  if (env->first_lines_cap) {
    memset(env->first_lines, 0, env->first_lines_cap * sizeof *env->first_lines);
  }
  env->first_lines_count = 0;
}

GLAY_Result glay__inline_part_mark(GLAY_InlineEnv * env, const GLAY_Box * box, unsigned flags, GLAY_Error * error) {
  if ((env->parts_count + 1) * 2 > env->parts_cap) {
    size_t cap = env->parts_cap ? env->parts_cap * 2 : 16;
    GLAY_PartSlot * s = (GLAY_PartSlot *)env->a->calloc_fn(env->a->ctx, cap, sizeof *s);
    if (!s) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping the parts of a split inline box", NULL);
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

/* Take slot `j` out of a table of `cap` slots with open addressing: what was pushed past it moves back. */
#define FORGET(table, cap, j)                                                                                          \
  do {                                                                                                                 \
    size_t hole_ = (j);                                                                                                \
    for (size_t k_ = (hole_ + 1) & ((cap) - 1); (table)[k_].box; k_ = (k_ + 1) & ((cap) - 1)) {                         \
      const size_t home_ = (size_t)hash_ptr((table)[k_].box) & ((cap) - 1);                                            \
      if (((k_ - home_) & ((cap) - 1)) >= ((k_ - hole_) & ((cap) - 1))) {                                              \
        (table)[hole_] = (table)[k_];                                                                                  \
        hole_ = k_;                                                                                                    \
      }                                                                                                                \
    }                                                                                                                  \
    memset(&(table)[hole_], 0, sizeof (table)[hole_]);                                                                 \
  } while (0)

void glay__inline_forget(GLAY_InlineEnv * env, const GLAY_Box * box) {
  if (glay__inline_first_line_get(env, box)) {
    size_t j = (size_t)hash_ptr(box) & (env->first_lines_cap - 1);
    while (env->first_lines[j].box != box) {
      j = (j + 1) & (env->first_lines_cap - 1);
    }
    gmark_css_computed_free((GMARK_CSS_Computed_Style *)glay__mutable(env->first_lines[j].style));
    FORGET(env->first_lines, env->first_lines_cap, j);
    env->first_lines_count--;
  }
  if (glay__inline_part_flags(env, box)) {
    size_t j = (size_t)hash_ptr(box) & (env->parts_cap - 1);
    while (env->parts[j].box != box) {
      j = (j + 1) & (env->parts_cap - 1);
    }
    FORGET(env->parts, env->parts_cap, j);
    env->parts_count--;
  }
  glay__inline_kept_forget(env, box);
}

bool glay__inline_level(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Mode * m = glay_box_mode(box);
  return m == &env->inline_mode || m == &env->text_mode || m == &env->atomic_mode || m == &env->atomic_flex_mode || m == &env->atomic_grid_mode ||
         m == &env->atomic_table_mode || m == &env->atomic_math_mode || m == &env->atomic_frameset_mode || m == &env->break_mode;
}

bool glay__inline_atomic(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Mode * m = glay_box_mode(box);
  return m == &env->atomic_mode || m == &env->atomic_flex_mode || m == &env->atomic_grid_mode || m == &env->atomic_table_mode ||
         m == &env->atomic_math_mode || m == &env->atomic_frameset_mode;
}

bool glay__inline_frameset(const GLAY_InlineEnv * env, const GLAY_Mode * mode) {
  return mode == &env->atomic_frameset_mode;
}

/* The box after `k` in a walk of an inline formatting context: into an inline box (when `into`), never into an atomic
   inline, which holds its own. */
static const GLAY_Box * ifc_next(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * k, bool into) {
  if (into && glay_box_mode(k) == &env->inline_mode && glay__inflow_first(k)) {
    return glay__inflow_first(k);
  }
  while (k != owner && !glay__inflow_next(k)) {
    k = glay_box_parent(k);
  }
  return k == owner ? NULL : glay__inflow_next(k);
}

const GLAY_Box * glay__inline_next_atom(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after) {
  const GLAY_Box * k = after ? ifc_next(env, owner, after, false) : glay__inflow_first(owner);
  while (k && !glay__inline_atomic(env, k)) {
    k = ifc_next(env, owner, k, true);
  }
  return k;
}

const GLAY_Box * glay__inline_next_float(const GLAY_InlineEnv * env, const GLAY_Box * owner, const GLAY_Box * after) {
  const GLAY_Box * k = after ? after : owner;
  do {
    const GLAY_Box * in = k == owner || (glay_box_mode(k) == &env->inline_mode && !glay__box_out_of_flow(k)) ? glay_box_first_child(k) : NULL;
    if (in) {
      k = in;
      continue;
    }
    while (k != owner && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == owner ? NULL : glay_box_next_sibling(k);
  } while (k && !glay__box_floats(k));
  return k;
}

bool glay__inline_text(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->text_mode;
}

bool glay__inline_break(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->break_mode;
}

/* Whether the text of the ::marker `style` is one of the symbols of CSS Counter Styles 3, 6.3, which a browser may draw as a shape: it is
   no text whose letters and words are spaced, as in both pinned browsers. */
static size_t symbol_marker(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  static const char * const kSymbols[] = {"disc", "circle", "square", "disclosure-open", "disclosure-closed"};
  const GMARK_CSS_Value * type = glay__value_single(gmark_css_computed_root(style, env->p.list_style_type));
  if (!glay__is_keyword(gmark_css_computed_root(style, env->p.content), "normal") || !type || type->kind == GMARK_CSS_VAL_STRING ||
      !type->text.data) {
    return 0; /* (a counter style's name is an identifier, and these five are predefined and never the author's) */
  }
  for (size_t i = 0; i < sizeof kSymbols / sizeof kSymbols[0]; i++) {
    if (type->text.length == strlen(kSymbols[i]) && memcmp(type->text.data, kSymbols[i], type->text.length) == 0) {
      return i + 1;
    }
  }
  return 0;
}

/* A marker whose symbol is drawn as a shape (`disc`, `circle`, `square`, in a row): its text stays, for what reads it, and is made as wide as
   Chromium's box for the shape, which is what the text after an inside marker stands by (the side, 1px and 1em) and what an outside marker's
   shape is placed from (2/3 of the ascent and 8px). The width is the space's. */
static GLAY_Result symbol_shape(Para * p, size_t i, size_t type, SpanMeta * m, GLAYINLINE_TextStyle * ts, GLAY_Error * error) {
  static const uint32_t kChar[] = {0x2022, 0x25E6, 0x25AA};
  static const char * const kText[] = {"\xE2\x80\xA2", "\xE2\x97\xA6", "\xE2\x96\xAA"};
  const GLAY_InlineEnv * env = p->b.env;
  const SpanInfo * si = &p->b.info[i];
  const GLAY_FontEntry * f = NULL;
  GLAY_Result r;
  double ascent, width, natural;
  int two;
  if (type > 3 || si->end - si->start < 3 || memcmp(p->h->text + si->start, kText[type - 1], 3) != 0) {
    return GLAY_OK; /* (an image in its place) */
  }
  if ((r = glay__inline_fonts_in(&p->b, si->style, &f, error)) != GLAY_OK || !f) {
    return r;
  }
  ascent = floor(glay__inline_line_side(f, ts->size, env->grid, true) + 0.5);
  if (!(ascent > 0 && ascent < 1e6)) {
    return GLAY_OK;
  }
  m->symbol = (uint8_t)type;
  m->symbol_outside = glay__inline_outside_marker(env, si->box);
  m->symbol_ascent = ascent;
  two = (int)ascent * 2 / 3;
  width = m->symbol_outside ? two + 8 : (two + 1) / 2 + 1 + ts->size; /* (the 1 and the 8 are device px at any ratio or zoom, as Chromium has them) */
  natural = glay__text_char_advance(ts, kChar[type - 1]);
  if (m->symbol_outside) {
    /* The symbol takes the whole width and the space after it none: a space narrower than nothing would not narrow the box. */
    ts->letter_spacing = width - natural;
    ts->letter_spacing_scales = false;
    ts->word_spacing = -glay__text_char_advance(ts, 0x20) - ts->letter_spacing;
    ts->word_spacing_scales = false;
  }
  else {
    ts->word_spacing = width - natural - glay__text_char_advance(ts, 0x20) - 2 * ts->letter_spacing;
    ts->word_spacing_scales = false;
  }
  return GLAY_OK;
}

bool glay__inline_outside_marker(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay__pseudo_marker(glay_box_pseudo(box)) && !glay__inline_level(env, box);
}

bool glay__inline_initial_applies(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  /* CSS Inline 3, Applicability: "any inline-level box ... that is the first child of its parent box and whose ancestors
     (if any) that are descendants of its containing block are all first-child inline boxes that have a computed
     'initial-letter' value of normal". An outside marker is placed outside its list item, not in its line. */
  for (const GLAY_Box * k = box;;) {
    const GLAY_Box * parent = glay_box_parent(k);
    const GLAY_Box * first = parent ? glay__inflow_first(parent) : NULL;
    while (first && first != k && glay__inline_outside_marker(env, first)) {
      first = glay__inflow_next(first);
    }
    if (first != k) {
      return false;
    }
    if (glay_box_mode(parent) != &env->inline_mode) {
      return true;
    }
    if (glay__inline_initial_letter(env, (const GMARK_CSS_Computed_Style *)glay_box_style(parent))) {
      return false;
    }
    k = parent;
  }
}

bool glay__inline_starts_with_letter(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay__inflow_first(box);
  while (k) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(k);
    const GLAY_Box * in = NULL;
    size_t n = 0;
    const char * text = glay_box_text(k, &n);
    if (!glay__inline_outside_marker(env, k)) {
      if (!glay__inline_level(env, k)) {
        return false;
      }
      if (s && !glay_box_anonymous(k) && glay__inline_initial_taken(env, s) &&
          (glay__pseudo_first_letter(glay_box_pseudo(k)) || glay__inline_initial_applies(env, k))) {
        return true;
      }
      if (glay_box_mode(k) != &env->inline_mode) {
        return false;
      }
      for (size_t i = 0; i < n; i++) {
        if (!strchr(" \t\n\r\f", text[i])) {
          return false;
        }
      }
      in = glay__inflow_first(k);
    }
    /* (Nothing yet: what is after it, or after the inline boxes it ends.) */
    for (; !in && k != box; k = glay_box_parent(k)) {
      in = glay__inflow_next(k);
    }
    k = in;
  }
  return false;
}

bool glay__inline_owner(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay__inflow_first(box);
  size_t n = 0;
  bool marker = false;
  while (k && glay__inline_outside_marker(env, k)) {
    marker = true;
    k = glay__inflow_next(k);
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

/* Whether a box is a block container in the block formatting context of its parent: a block box's mode (block.c's),
   one that establishes an independent formatting context for its contents included, an anonymous block box among them.
   A flow root takes part in its parent's block formatting context as any block box does; what does not is a box laid
   out by another formatting context (CSS Pseudo 4, 2.3's note: "does not itself participate in a block formatting
   context"; CSS Inline 3, 6.1: text-box-trim does not "propagate through, flex, grid, or table formatting contexts"). */
static bool same_context_block(const GLAY_InlineEnv * env, const GLAY_Box * k) {
  const GLAY_Mode * m = glay_box_mode(k);
  return !glay__inline_level(env, k) && !glay__inline_outside_marker(env, k) && m && m->step == glay__block_step &&
      !glay__box_flex_container(k) && !glay__box_math(k);
}

static bool inline_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool margins, bool start, bool end);

/* Whether `k` is an anonymous block round inline content that makes no line box but phantom ones (glay__inline_phantom()'s rule, told
   from the boxes): what is left of an inline box before and after a block in it, most often. Such a line box "must be
   treated as not existing for any other layout or rendering purpose" (CSS Inline 3), so no first or last formatted line is there.
   With no piece of a box broken around a block in it, it is a block-level child like any other, and one without a line: its
   container has no first formatted line then (CSS Pseudo-Elements 4, 2.1.1). */
bool glay__inline_without_lines(const GLAY_InlineEnv * env, const GLAY_Box * k) {
  bool piece = false;
  if (!glay_box_anonymous(k) || !glay__inline_owner(env, k)) {
    return false;
  }
  for (const GLAY_Box * b = glay__inflow_first(k); b; b = ifc_next(env, k, b, true)) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    if (glay__inline_text(env, b)) {
      size_t n = 0;
      const char * text = glay_box_text(b, &n);
      if (n && !glay__inline_collapsible(env, s, text, n)) {
        return false;
      }
    }
    else if (glay_box_mode(b) == &env->inline_mode) {
      const unsigned part = glay__inline_part_flags(env, b);
      const GMARK_CSS_Flow flow = gmark_css_computed_flow(s);
      piece = piece || (part & (GLAY_PART_PREV | GLAY_PART_NEXT));
      if (inline_edges(env, s, &flow, true, !(part & GLAY_PART_PREV) || glay__inline_style_cloned(env, s),
              !(part & GLAY_PART_NEXT) || glay__inline_style_cloned(env, s))) {
        return false;
      }
    }
    else {
      return false;
    }
  }
  return piece;
}

bool glay__inline_no_line_of(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay__inline_outside_marker(env, box) || glay__inline_without_lines(env, box);
}

/* Where the first formatted line of `box` is for `text-box-trim`: glay__inline_first_line_child(), and in a block that comes first in an
   inline box, which a ::first-line does not reach in either pinned browser. */
const GLAY_Box * glay__inline_first_trim_child(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay__inflow_first(box);
  if (glay__inline_owner(env, box)) {
    return NULL;
  }
  while (k && glay__inline_no_line_of(env, k)) {
    k = glay__inflow_next(k);
  }
  return k && same_context_block(env, k) ? k : NULL;
}

const GLAY_Box * glay__inline_first_line_child(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay__inflow_first(box);
  if (glay__inline_owner(env, box)) {
    return NULL;
  }
  while (k && glay__inline_outside_marker(env, k)) {
    k = glay__inflow_next(k); /* placed outside its list item, not in its flow */
  }
  return k && same_context_block(env, k) ? k : NULL;
}

/* Whether `box`, an anonymous block box, comes after something else in the flow of the block container it is in. */
static bool later_block(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box), * k = glay__inflow_first(parent);
  const GLAY_Mode * m = glay_box_mode(parent);
  if (!m || m->step != glay__block_step || glay__box_flex_container(parent)) {
    return false;
  }
  while (k && k != box && glay__inline_outside_marker(env, k)) {
    k = glay__inflow_next(k);
  }
  return k && k != box && same_context_block(env, box);
}

/* The other end, for `hanging-punctuation: last`: `box` is an anonymous block box with more of its element's lines after it, in
   a later sibling. What makes no line box is passed over, as for the first (glay__inline_no_line_of()). */
static bool earlier_block(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box), * k = glay__inflow_next(box);
  const GLAY_Mode * m = glay_box_mode(parent);
  if (!m || m->step != glay__block_step || glay__box_flex_container(parent) || !same_context_block(env, box)) {
    return false;
  }
  while (k && glay__inline_no_line_of(env, k)) {
    k = glay__inflow_next(k);
  }
  return k != NULL;
}

bool glay__inline_indented(const GLAYINLINE_ParagraphOptions * po, bool first, bool after_break) {
  return ((first && (!po->first_line_is_later || po->indent_each_line)) || (po->indent_each_line && after_break)) != po->hanging_indent;
}

bool glay__inline_last_line_child(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box), * k = glay__inflow_next(box);
  while (k && glay__inline_no_line_of(env, k)) {
    k = glay__inflow_next(k);
  }
  return !k && parent && !glay__box_out_of_flow(box) && !glay__inline_without_lines(env, box) && same_context_block(env, box) &&
      !glay__inline_owner(env, parent);
}

bool glay__inline_decorates(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? glay__inline_get(style, env->p.text_decoration_line) : NULL;
  return v && !glay__is_keyword(v, "none");
}

bool glay__inline_initial_letter(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? glay__inline_get(style, env->p.initial_letter) : NULL;
  return v && !glay__is_keyword(v, "normal");
}

/* The family list, weight, width and slant of `style` as a query (CSS Fonts 4, 5.1). */
static GLAY_Result key_of(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_FontKey * k,
    GLAY_Error * error) {
  const GMARK_CSS_Value * fam = oroot(env, style, env->p.font_family);
  const GMARK_CSS_Value * w = oget(env, style, env->p.font_weight);
  const GMARK_CSS_Value * wd = oget(env, style, env->p.font_width);
  const GMARK_CSS_Value * st = oroot(env, style, env->p.font_style);
  memset(k, 0, sizeof *k);
  k->slant = GFNT_SLANT_ROMAN;
  if (!fam || !w || !wd || !st) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "markup has no computed font for a style", "font-family");
  }
  k->family = fam;
  if (w->kind == GMARK_CSS_VAL_NUMBER || w->kind == GMARK_CSS_VAL_INTEGER) {
    k->has_weight = true;
    k->weight = w->number;
  }
  if (wd->kind == GMARK_CSS_VAL_PERCENTAGE) {
    k->has_width = true;
    k->width = wd->number;
  }
  {
    const GMARK_CSS_Value * s0 = st->kind == GMARK_CSS_VAL_LIST && st->child_count ? &st->children[0] : st;
    if (glay__is_keyword(s0, "italic")) {
      k->slant = GFNT_SLANT_ITALIC;
      /* CSS Fonts 4, `font-synthesis-style`: under `oblique-only` obliques "must not be used as fallback if italic is specified"
         (csswg-drafts 9390 resolved it for those a family has as for those that are made). */
      k->italic_not_oblique = glay__is_keyword(oroot(env, style, env->t.font_synthesis_style), "oblique-only");
    }
    else if (glay__is_keyword(s0, "oblique")) {
      k->slant = GFNT_SLANT_OBLIQUE;
      if (st->kind == GMARK_CSS_VAL_LIST && st->child_count > 1 && st->children[1].kind == GMARK_CSS_VAL_DIMENSION) {
        double deg = 0;
        if (gmark_css_unit_to_canonical(st->children[1].unit, st->children[1].number, &deg)) {
          k->oblique_angle = deg;
          k->oblique_angle_set = true;
        }
      }
    }
  }
  return GLAY_OK;
}

/* The faces of `style`; with `adjusted`, their line metrics at the size its font-size-adjust has them used at. */
static GLAY_Result fonts_of(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, bool adjusted, const GLAY_FontEntry ** out,
    GLAY_Error * error) {
  GLAY_FontKey k;
  GLAY_Result r;
  *out = NULL;
  if (!env->has_fonts) {
    return GLAY_OK;
  }
  if ((r = key_of(env, style, &k, error)) != GLAY_OK) {
    return r;
  }
  k.size_adjust = adjusted ? gmark_css_computed_root(style, env->t.font_size_adjust) : NULL;
  return glay__font_cache_find(&env->fonts_cache, &k, out, error);
}

GLAY_Result glay__inline_fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
    GLAY_Error * error) {
  return fonts_of(env, style, true, out, error);
}

GLAY_Result glay__inline_letter_fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
    GLAY_Error * error) {
  return fonts_of(env, style, false, out, error);
}

GLAY_Result glay__inline_fonts_in(const Build * b, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out, GLAY_Error * error) {
  return fonts_of(b->env, style, !(b->letter_size > 0), out, error);
}

/* ---- the values: one reader each, which the checks and the layout share ---- */

Verdict glay__inline_ok_verdict(void) {
  Verdict v = {NULL, NULL, NULL, NULL};
  return v;
}

Verdict glay__inline_impossible(const char * message, const char * field) {
  Verdict v = {NULL, NULL, message, field};
  return v;
}

bool glay__inline_taken(Verdict v) {
  return !v.feature && !v.internal;
}

GLAY_Result glay__inline_deliver(Verdict v, GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error) {
  if (v.internal) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, v.internal, v.field);
  }
  return v.feature ? refuse(user, v.feature, v.step, error) : GLAY_OK;
}

Verdict glay__inline_read_size(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double * out, bool * clamped) {
  if (!px_of(oget(env, s, env->p.font_size), glay__used_zoom(s), out, clamped) || *out < 0) {
    *out = 16;
    return glay__inline_impossible("markup gave a font-size that is not a length of zero or more", "font-size");
  }
  return glay__inline_ok_verdict();
}

/* `line-height`. A multiple of a size that takes the used line height past the length unit's range is given as the
   saturated length instead, flagged (design.md §2); without a size (`size` < 0) a multiple is kept as it is. */
static Verdict read_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double size,
    GLAYINLINE_LineHeight * out, bool * clamped) {
  const GMARK_CSS_Value * v = oget(env, s, env->p.line_height);
  double px = 0;
  memset(out, 0, sizeof *out);
  if (glay__is_keyword(v, "normal")) {
    return glay__inline_ok_verdict();
  }
  out->step = 1.0 / GLAY_UNIT_PER_PX; /* a used line height is a length of layout's (design.md §12, "Line heights") */
  if (v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER) && v->number >= 0) {
    out->kind = GLAYINLINE_LINE_HEIGHT_MULTIPLE;
    out->value = v->number;
    if (size >= 0) {
      double used = size > 0 ? v->number * size : 0; /* a size-0 box's is 0, whatever the multiple, infinity too */
      if (__builtin_isinf(v->number) || saturate_px(used, NULL) != used) {
        out->kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
        out->value = saturate_px(used, clamped);
      }
    }
    return glay__inline_ok_verdict();
  }
  if (px_of(v, glay__used_zoom(s), &px, clamped) && px >= 0) {
    out->kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
    out->value = px;
    return glay__inline_ok_verdict();
  }
  /* CSS Inline 3, `line-height`: the computed value is `normal`, a number or a length, never negative; markup
     computes a percentage, and a calculation with one, to px. */
  return glay__inline_impossible("markup gave a line-height that is not normal, a number or a length of zero or more", "line-height");
}

Verdict glay__inline_read_spacing(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id,
    double size, double * out, bool * clamped) {
  const GMARK_CSS_Value * v = oget(env, s, id);
  bool letter = id == env->p.letter_spacing;
  GLAY_Unit basis, u;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool over = false;
  *out = 0;
  if (glay__is_keyword(v, "normal") || px_of(v, glay__used_zoom(s), out, clamped)) {
    return glay__inline_ok_verdict();
  }
  *out = 0;
  if (!v || !glay_unit_from_px(size, &basis, &over) ||
      glay_length_resolve(v, &basis, glay__used_zoom(s), &u, &kind, &over, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return glay__inline_impossible(letter ? "markup gave a letter-spacing that is not normal or a length-percentage"
                             : "markup gave a word-spacing that is not normal or a length-percentage",
        letter ? "letter-spacing" : "word-spacing");
  }
  if (over && clamped) {
    *clamped = true;
  }
  *out = glay_unit_to_px(u);
  return glay__inline_ok_verdict();
}

/* Whether the spacing `id` gave, `value` at `size`, is proportional to the size, as a percentage is (CSS Text 5,
   `text-fit`: what is scaled with the text): twice the size gives twice the spacing. */
static bool spacing_scales(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id,
    double size, double value) {
  double twice = 0;

  if (value == 0) return false;
  glay__inline_read_spacing(env, s, id, 2 * size, &twice, NULL);
  return fabs(twice - 2 * value) <= fabs(value) / 8;
}

Verdict glay__inline_read_white_space(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, WhiteSpace * out) {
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
  const GMARK_CSS_Value * c = glay__inline_get(s, env->p.white_space_collapse);
  const GMARK_CSS_Value * m = glay__inline_get(s, env->p.text_wrap_mode);
  out->collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE;
  out->no_wrap = glay__is_keyword(m, "nowrap");
  if (!out->no_wrap && !glay__is_keyword(m, "wrap")) {
    /* CSS Text 4, `text-wrap-mode`: wrap | nowrap. */
    return glay__inline_impossible("markup gave a text-wrap-mode that is not wrap or nowrap", "text-wrap-mode");
  }
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(c, words[i].word)) {
      out->collapse = words[i].collapse;
      return glay__inline_ok_verdict();
    }
  }
  /* CSS Text 4, `white-space-collapse`: one of its six keywords. */
  return glay__inline_impossible("markup gave a white-space-collapse that is not a keyword of it", "white-space-collapse");
}

Verdict glay__inline_read_shift(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, Shift * out) {
  const GMARK_CSS_Value * ab = glay__inline_get(s, env->p.alignment_baseline);
  const GMARK_CSS_Value * bs = glay__inline_get(s, env->p.baseline_shift);
  /* CSS Inline 3, 4.2.2: `baseline` is the parent's dominant baseline, and each <baseline-metric> puts the box's baseline
     of that kind on its parent's of the same kind (3.1's metrics, layout-inline's from each face's own, Appendix A.2;
     an atomic inline's from its box, A.3, glay__inline_atom_object()). `text-before-edge` and `text-after-edge` are the legacy
     aliases of `text-top` and `text-bottom` (#alignment-baseline-svg-legacy). */
  static const struct {
    const char * word;
    GLAYINLINE_Alignment align;
  } words[] = {
      {"baseline", GLAYINLINE_ALIGNMENT_BASELINE},
      {"alphabetic", GLAYINLINE_ALIGNMENT_ALPHABETIC},
      {"ideographic", GLAYINLINE_ALIGNMENT_IDEOGRAPHIC},
      {"central", GLAYINLINE_ALIGNMENT_CENTRAL},
      {"mathematical", GLAYINLINE_ALIGNMENT_MATHEMATICAL},
      {"hanging", GLAYINLINE_ALIGNMENT_HANGING},
      {"middle", GLAYINLINE_ALIGNMENT_MIDDLE},
      {"text-top", GLAYINLINE_ALIGNMENT_TEXT_TOP},
      {"text-bottom", GLAYINLINE_ALIGNMENT_TEXT_BOTTOM},
      {"text-before-edge", GLAYINLINE_ALIGNMENT_TEXT_TOP},
      {"text-after-edge", GLAYINLINE_ALIGNMENT_TEXT_BOTTOM},
  };
  bool found = false;
  memset(out, 0, sizeof *out);
  out->align = GLAYINLINE_ALIGNMENT_BASELINE;
  out->kind = GLAYINLINE_BASELINE_SHIFT_NONE;
  for (size_t i = 0; i < sizeof words / sizeof words[0] && !found; i++) {
    if (glay__is_keyword(ab, words[i].word)) {
      out->align = words[i].align;
      found = true;
    }
  }
  if (!found) {
    /* CSS Inline 3, 4.2.2: the computed value is one of its keywords. */
    return glay__inline_impossible("markup gave an alignment-baseline that is not a keyword of it", "alignment-baseline");
  }
  if (glay__is_keyword(bs, "sub") || glay__is_keyword(bs, "super")) {
    out->kind = glay__is_keyword(bs, "sub") ? GLAYINLINE_BASELINE_SHIFT_SUB : GLAYINLINE_BASELINE_SHIFT_SUPER;
    return glay__inline_ok_verdict();
  }
  /* CSS Inline 3, 4.2: the line-relative values: `top` and `bottom` align the top or bottom of the aligned subtree with the
     line box's, and `center` its center with the line box's center (layout-inline's shifts of those names, which take no
     alignment). */
  if (glay__is_keyword(bs, "top") || glay__is_keyword(bs, "bottom") || glay__is_keyword(bs, "center")) {
    /* CSS Ruby 1, "Styling Ruby Boxes": on ruby bases, ruby containers and ruby annotations "the line-relative shift
       values of vertical-align [...] must be ignored (treated as zero)". */
    GLAY_RubyRole role = glay__ruby_role_of(env->flow, s);
    if (role == GLAY_RUBY_CONTAINER || role == GLAY_RUBY_BASE || role == GLAY_RUBY_TEXT) {
      return glay__inline_ok_verdict();
    }
    out->kind = glay__is_keyword(bs, "top")      ? GLAYINLINE_BASELINE_SHIFT_TOP
                : glay__is_keyword(bs, "bottom") ? GLAYINLINE_BASELINE_SHIFT_BOTTOM
                                                 : GLAYINLINE_BASELINE_SHIFT_CENTER;
    out->align = GLAYINLINE_ALIGNMENT_BASELINE;
    return glay__inline_ok_verdict();
  }
  {
    GLAY_Unit u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool clamped = false;
    if (!bs || glay_length_resolve(bs, NULL, 1.0, &u, &kind, &clamped, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
      /* CSS Inline 3, 4.2: the computed value is one of its keywords or a computed length-percentage. */
      return glay__inline_impossible("markup gave a baseline-shift that is not a keyword or a length-percentage", "baseline-shift");
    }
    if (kind == GLAY_LENGTH_RESOLVED && glay_unit_cmp(u, glay_unit_zero()) == 0) {
      return glay__inline_ok_verdict();
    }
    out->kind = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    out->amount = bs;
  }
  return glay__inline_ok_verdict();
}

bool glay__inline_shift_moves(const Shift * s) {
  return s->align != GLAYINLINE_ALIGNMENT_BASELINE || s->kind != GLAYINLINE_BASELINE_SHIFT_NONE;
}

bool glay__inline_shifted(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  Shift sh;
  return glay__inline_taken(glay__inline_read_shift(env, style, &sh)) && glay__inline_shift_moves(&sh);
}

GLAYINLINE_DominantBaseline glay__inline_dominant_of(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  static const struct {
    const char * word;
    GLAYINLINE_DominantBaseline kind;
  } words[] = {
      {"alphabetic", GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC},
      {"ideographic", GLAYINLINE_DOMINANT_BASELINE_IDEOGRAPHIC},
      {"middle", GLAYINLINE_DOMINANT_BASELINE_MIDDLE},
      {"central", GLAYINLINE_DOMINANT_BASELINE_CENTRAL},
      {"mathematical", GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL},
      {"hanging", GLAYINLINE_DOMINANT_BASELINE_HANGING},
      {"text-top", GLAYINLINE_DOMINANT_BASELINE_TEXT_TOP},
      {"text-bottom", GLAYINLINE_DOMINANT_BASELINE_TEXT_BOTTOM},
  };
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.dominant_baseline);
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(v, words[i].word)) {
      return words[i].kind;
    }
  }
  return GLAYINLINE_DOMINANT_BASELINE_AUTO;
}

static Verdict read_dominant(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.dominant_baseline);
  if (glay__is_keyword(v, "auto") || glay__inline_dominant_of(env, s) != GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return glay__inline_ok_verdict();
  }
  return glay__inline_impossible("markup gave a dominant-baseline that is not a keyword of it", "dominant-baseline");
}

Verdict glay__inline_read_align(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_Align * align,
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
  const GMARK_CSS_Value * all = glay__inline_get(s, env->p.text_align_all);
  const GMARK_CSS_Value * la = glay__inline_get(s, env->p.text_align_last);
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
    /* "if it is not given, it defaults to `right`", and the grammar leaves no keyword to give. What of a cell's lines stands on its
       column's axis is moved there from the right (inline_character.c). */
    *align = GLAYINLINE_ALIGN_RIGHT;
    found = true;
  }
  if (!found) {
    return glay__inline_impossible("markup gave a text-align-all that is not a keyword of it or a string", "text-align-all");
  }
  if (glay__is_keyword(la, "auto")) {
    return glay__inline_ok_verdict();
  }
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(la, words[i].word)) {
      *last = words[i].last;
      return glay__inline_ok_verdict();
    }
  }
  return glay__inline_impossible("markup gave a text-align-last that is not a keyword of it", "text-align-last");
}

Verdict glay__inline_read_indent(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_Unit * basis,
    double * out, bool * hanging, bool * each_line, bool * clamped) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.text_indent);
  const GMARK_CSS_Value * length = NULL;
  *out = 0;
  *hanging = false;
  *each_line = false;
  if (!v) {
    return glay__inline_impossible("markup gave no text-indent", "text-indent");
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
    if (length && px_of(length, glay__used_zoom(s), &px, clamped)) {
      *out = px;
      return glay__inline_ok_verdict();
    }
    if (!length || glay_length_resolve(length, basis, glay__used_zoom(s), &u, &kind, &over, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
      /* CSS Text 4, `text-indent`: the computed value is a length-percentage, with any of its keywords. */
      return glay__inline_impossible("markup gave a text-indent that is not a length-percentage with its keywords", "text-indent");
    }
    if (kind == GLAY_LENGTH_RESOLVED) {
      *out = glay_unit_to_px(u);
      if (over && clamped) {
        *clamped = true;
      }
    }
  }
  return glay__inline_ok_verdict();
}

void glay__inline_read_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool * start, bool * end) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.text_box_trim);
  *start = glay__is_keyword(v, "trim-start") || glay__is_keyword(v, "trim-both");
  *end = glay__is_keyword(v, "trim-end") || glay__is_keyword(v, "trim-both");
}

/* A <text-edge> (CSS Inline 3, 4.1): an over edge with an under edge (one keyword is both when it can be, else the
   under edge is `text`). False where `v` is not one. */
static bool text_edge(const GMARK_CSS_Value * v, GLAYINLINE_TextEdge * over, GLAYINLINE_TextEdge * under) {
  static const struct {
    const char * word;
    GLAYINLINE_TextEdge edge;
    bool over, under;
  } words[] = {
      {"text", GLAYINLINE_TEXT_EDGE_TEXT, true, true},
      {"cap", GLAYINLINE_TEXT_EDGE_CAP, true, false},
      {"ex", GLAYINLINE_TEXT_EDGE_EX, true, false},
      {"ideographic", GLAYINLINE_TEXT_EDGE_IDEOGRAPHIC, true, true},
      {"ideographic-ink", GLAYINLINE_TEXT_EDGE_IDEOGRAPHIC_INK, true, true},
      {"alphabetic", GLAYINLINE_TEXT_EDGE_ALPHABETIC, false, true},
  };
  size_t n = v ? (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1) : 0;
  if (n < 1 || n > 2) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * c = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    bool found = false;
    for (size_t j = 0; j < sizeof words / sizeof words[0] && !found; j++) {
      if (glay__is_keyword(c, words[j].word) && (i == 0 ? words[j].over : words[j].under)) {
        if (i == 0) {
          *over = words[j].edge;
          *under = words[j].under ? words[j].edge : GLAYINLINE_TEXT_EDGE_TEXT;
        }
        else {
          *under = words[j].edge;
        }
        found = true;
      }
    }
    if (!found) {
      return false;
    }
  }
  return true;
}

Verdict glay__inline_line_fit(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextEdge * over,
    GLAYINLINE_TextEdge * under) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->t.line_fit_edge);
  *over = *under = GLAYINLINE_TEXT_EDGE_LEADING;
  if (glay__is_keyword(v, "leading") || text_edge(v, over, under)) {
    return glay__inline_ok_verdict();
  }
  *over = *under = GLAYINLINE_TEXT_EDGE_LEADING;
  return glay__inline_impossible("markup gave a line-fit-edge that is not leading or one or two edges", "line-fit-edge");
}

/* `text-box-edge` (CSS Inline 3, 6.2): `auto`, which "uses the value of 'line-fit-edge', interpreting 'leading' (the
   initial value) as 'text'", or a <text-edge>. */
static Verdict read_edge(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextEdge * over,
    GLAYINLINE_TextEdge * under) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.text_box_edge);
  *over = *under = GLAYINLINE_TEXT_EDGE_AUTO;
  if (glay__is_keyword(v, "auto")) {
    Verdict fit = glay__inline_line_fit(env, s, over, under);
    if (*over == GLAYINLINE_TEXT_EDGE_LEADING) {
      *over = *under = GLAYINLINE_TEXT_EDGE_TEXT;
    }
    return fit;
  }
  if (text_edge(v, over, under)) {
    return glay__inline_ok_verdict();
  }
  *over = *under = GLAYINLINE_TEXT_EDGE_AUTO;
  return glay__inline_impossible("markup gave a text-box-edge that is not auto or one or two edges", "text-box-edge");
}

GLAY_Result glay__inline_check_text_box(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error) {
  GLAYINLINE_TextEdge over, under;
  return glay__inline_deliver(read_edge(env, style, &over, &under), refuse, user, error);
}

size_t glay__inline_first_line_props(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * first,
    const GMARK_CSS_Computed_Style * origin, GMARK_CSS_Property_Id * ids) {
  const GMARK_CSS_Property_Id all[GLAY_FIRST_LINE_PROPS - GLAY_TEXT_FIRST_LINE_PROPS] = {env->p.font_family, env->p.font_size, env->p.font_weight,
      env->p.font_style, env->p.font_width, env->p.line_height, env->p.letter_spacing, env->p.word_spacing,
      env->p.font_variant_numeric, env->p.white_space_collapse, env->p.text_wrap_mode, env->p.color, env->p.text_shadow};
  size_t n = 0;
  for (size_t i = 0; i < GLAY_FIRST_LINE_PROPS - GLAY_TEXT_FIRST_LINE_PROPS; i++) {
    if (!same(gmark_css_computed_root(first, all[i]), gmark_css_computed_root(origin, all[i]))) {
      ids[n++] = all[i];
    }
  }
  return n + glay__text_first_line_props(&env->t, first, origin, ids + n);
}

bool glay__inline_style_cloned(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  return glay__is_keyword(glay__inline_get(s, env->p.box_decoration_break), "clone");
}

/* ---- writing modes and bidi ---- */

bool glay__inline_vertical_flow(const GMARK_CSS_Flow * f) {
  return gmark_css_flow_axis(f, true) != GMARK_CSS_AXIS_HORIZONTAL;
}

bool glay__inline_far_start(const GMARK_CSS_Flow * f) {
  GMARK_CSS_Side s = gmark_css_flow_inline_side(f, false);
  return s == GMARK_CSS_SIDE_RIGHT || s == GMARK_CSS_SIDE_BOTTOM;
}

bool glay__inline_line_far(const GMARK_CSS_Flow * f, const GLAYINLINE_ParagraphOptions * po, const GLAYINLINE_Line * l) {
  return glay__inline_far_start(f) != (l->rtl != (po->direction == GFNT_BIDI_RTL));
}

bool glay__inline_central_flow(const GMARK_CSS_Flow * f) {
  return (f->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || f->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
         f->text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
}

GLAYINLINE_DominantBaseline glay__inline_resolved_kind(GLAYINLINE_DominantBaseline kind, const GMARK_CSS_Flow * f) {
  bool upright = f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT && glay__inline_vertical_flow(f);
  if (kind == GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return glay__inline_central_flow(f) ? GLAYINLINE_DOMINANT_BASELINE_CENTRAL : GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC;
  }
  if (kind == GLAYINLINE_DOMINANT_BASELINE_MIDDLE && upright) {
    return GLAYINLINE_DOMINANT_BASELINE_CENTRAL;
  }
  return kind;
}

bool glay__inline_over_right(const GMARK_CSS_Flow * f) {
  return f->writing_mode != GMARK_CSS_WRITING_MODE_SIDEWAYS_LR;
}

bool glay__inline_over_at_block_start(const GMARK_CSS_Flow * f) {
  return !glay__inline_vertical_flow(f) || (gmark_css_flow_block_side(f, false) == GMARK_CSS_SIDE_LEFT) != glay__inline_over_right(f);
}

void glay__inline_box_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    GLAYINLINE_InlineBox * x) {
  GLAYINLINE_TextEdge over, under;
  bool start = false, end = false, start_over = glay__inline_over_at_block_start(flow);
  x->content_over = x->content_under = GLAYINLINE_TEXT_EDGE_AUTO;
  glay__inline_read_trim(env, s, &start, &end);
  if ((!start && !end) || !glay__inline_taken(read_edge(env, s, &over, &under))) {
    return; /* (an edge markup cannot give is refused where the style is checked) */
  }
  if (start_over ? start : end) {
    x->content_over = over;
  }
  if (start_over ? end : start) {
    x->content_under = under;
  }
}

GLAYINLINE_WritingMode glay__inline_writing_mode(const GMARK_CSS_Flow * f) {
  switch (f->writing_mode) {
  case GMARK_CSS_WRITING_MODE_VERTICAL_RL:
    return GLAYINLINE_WRITING_VERTICAL_RL;
  case GMARK_CSS_WRITING_MODE_VERTICAL_LR:
    return GLAYINLINE_WRITING_VERTICAL_LR;
  case GMARK_CSS_WRITING_MODE_SIDEWAYS_RL:
    return GLAYINLINE_WRITING_SIDEWAYS_RL;
  case GMARK_CSS_WRITING_MODE_SIDEWAYS_LR:
    return GLAYINLINE_WRITING_SIDEWAYS_LR;
  default:
    return GLAYINLINE_WRITING_HORIZONTAL_TB;
  }
}

GLAYINLINE_TextOrientation glay__inline_text_orientation_of(const GMARK_CSS_Flow * f) {
  return f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT    ? GLAYINLINE_ORIENT_UPRIGHT
         : f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS ? GLAYINLINE_ORIENT_SIDEWAYS
                                                                      : GLAYINLINE_ORIENT_MIXED;
}

GLAYINLINE_UnicodeBidi glay__inline_bidi_kind(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.unicode_bidi);
  return glay__is_keyword(v, "embed")            ? GLAYINLINE_UNICODE_BIDI_EMBED
         : glay__is_keyword(v, "isolate")        ? GLAYINLINE_UNICODE_BIDI_ISOLATE
         : glay__is_keyword(v, "bidi-override")  ? GLAYINLINE_UNICODE_BIDI_OVERRIDE
         : glay__is_keyword(v, "isolate-override") ? GLAYINLINE_UNICODE_BIDI_ISOLATE_OVERRIDE
         : glay__is_keyword(v, "plaintext")      ? GLAYINLINE_UNICODE_BIDI_PLAINTEXT
                                                 : GLAYINLINE_UNICODE_BIDI_NORMAL;
}

GLAYINLINE_UnicodeBidi glay__inline_ruby_bidi(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool bidi) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.unicode_bidi);
  if (glay__ruby_role_of(env->flow, s) == GLAY_RUBY_NONE) {
    return glay__inline_bidi_kind(env, s);
  }
  if (!bidi) {
    return GLAYINLINE_UNICODE_BIDI_NORMAL;
  }
  return glay__is_keyword(v, "plaintext")                                                      ? GLAYINLINE_UNICODE_BIDI_PLAINTEXT
         : glay__is_keyword(v, "bidi-override") || glay__is_keyword(v, "isolate-override") ? GLAYINLINE_UNICODE_BIDI_ISOLATE_OVERRIDE
                                                                                              : GLAYINLINE_UNICODE_BIDI_ISOLATE;
}

/* Whether a style's used direction is right to left. */
static bool rtl_style(const GMARK_CSS_Computed_Style * s) {
  GMARK_CSS_Flow f;
  if (!s) {
    return false;
  }
  f = gmark_css_computed_flow(s);
  return gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL;
}

GLAYINLINE_SpanDirection glay__inline_span_direction(const GMARK_CSS_Computed_Style * s) {
  GMARK_CSS_Flow f = gmark_css_computed_flow(s);
  return gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GLAYINLINE_SPAN_DIRECTION_RTL
                                                                       : GLAYINLINE_SPAN_DIRECTION_LTR;
}

/* ---- the checks ---- */

static GLAY_Result alternates_check(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error);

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
  if ((r = glay__inline_fonts_for(env, style, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return refuse(user, "font-family: no face matches", "-", error);
  }
  v[0] = glay__inline_read_size(env, style, &size, NULL);
  v[1] = read_line_height(env, style, -1, &lh, NULL);
  v[2] = glay__inline_read_spacing(env, style, env->p.letter_spacing, size, &d, NULL);
  v[3] = glay__inline_read_spacing(env, style, env->p.word_spacing, size, &d, NULL);
  v[4] = glay__inline_read_white_space(env, style, &ws);
  for (size_t i = 0; i < 5; i++) {
    if ((r = glay__inline_deliver(v[i], refuse, user, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__inline_deliver(glay__inline_read_shift(env, style, &sh), refuse, user, error)) != GLAY_OK ||
      (r = glay__inline_deliver(read_dominant(env, style), refuse, user, error)) != GLAY_OK ||
      (r = glay__text_check_span(&env->t, style, refuse, user, error)) != GLAY_OK ||
      (r = alternates_check(env, style, refuse, user, error)) != GLAY_OK) {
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
  if ((r = glay__inline_check_style(env, style, refuse, user, settable, error)) != GLAY_OK || !*settable) {
    return r;
  }
  /* CSS Writing Modes 4, 2.2: on a block container, `embed` and `isolate` do nothing (its paragraph is already
     isolated); `bidi-override` and `isolate-override` override its content and `plaintext` sets each paragraph's
     direction from its text (glay__inline_paragraph_make()). What an inline box's own value would do inside one of those is the
     box tree's bidi check (context.c). */
  /* Lines in columns (CSS Writing Modes 4, 3): layout-inline measures each run and box of a column about its own
     dominant baseline and aligns it by its parent's, as in a row (CSS Inline 3, 3.1 and 4); text-box-trim trims the
     first and last columns on their block-start and block-end sides (glayinline_text_box_trim()), text-fit scales
     along the column, and the line height quirks are given to it as in a row. */
  (void)flow;
  if ((r = glay__inline_deliver(glay__inline_read_align(env, style, &align, &last), refuse, user, error)) != GLAY_OK ||
      (r = glay__inline_deliver(glay__inline_read_indent(env, style, &zero, &indent, &hanging, &each, NULL), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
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
  /* In a row or a column alike, layout-inline aligns its object by the baseline layout gives it (glay__inline_atom_object(): its
     content's, or one synthesized from its margin box, CSS Inline 3, Appendix A.3) on its parent's, shifted as its own
     vertical-align and the boxes it is in say, and layout places it where layout-inline put it (glay__inline_atom_on_line()). A
     baseline of its content of another kind than layout keeps is refused where it is laid out (glay__inline_emit_lines()). */
  (void)container;
  (void)parent;
  (void)shifted_box;
  return GLAY_OK;
}

/* Whether a style's inline-axis border or padding, and with `margins` its margins, are nonzero at its inline start (where `start`)
   or at its inline end (where `end`). */
static bool inline_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool margins, bool start, bool end) {
  const GLAY_FlowProps * fp = env->flow;
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  GLAY_Unit one = glay_unit_from_px_int(1 << 20, NULL);
  bool clamped = false;
  /* Read twice against two bases: a percentage that is not zero is nonzero against one of them. */
  for (int i = 0; i < 2; i++) {
    GLAY_Unit basis = i ? one : glay_unit_zero();
    if (glay__read_padding_border(fp, style, flow, basis, &pad, &bor, &clamped, NULL) != GLAY_OK ||
        (margins && glay__read_margins(fp, style, flow, basis, &ms, &me, &bs, &be, &clamped, NULL) != GLAY_OK)) {
      return true;
    }
    if (start && (glay_unit_cmp(pad.inline_start, glay_unit_zero()) || glay_unit_cmp(bor.inline_start, glay_unit_zero()) ||
                     (margins && glay_unit_cmp(ms.value, glay_unit_zero())))) {
      return true;
    }
    if (end && (glay_unit_cmp(pad.inline_end, glay_unit_zero()) || glay_unit_cmp(bor.inline_end, glay_unit_zero()) ||
                   (margins && glay_unit_cmp(me.value, glay_unit_zero())))) {
      return true;
    }
  }
  return false;
}

bool glay__inline_has_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow) {
  return inline_edges(env, style, flow, true, true, true);
}

bool glay__inline_quirk_applies(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Flow flow;
  if (!env->line_quirks) {
    return false;
  }
  flow = gmark_css_computed_flow(style);
  return !inline_edges(env, style, &flow, false, true, true);
}

bool glay__inline_cloned(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay__inline_style_cloned(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box));
}

bool glay__inline_collapsible(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const char * text, size_t length) {
  const GMARK_CSS_Value * c = glay__inline_get(style, env->p.white_space_collapse);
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

void glay__inline_holder_release(void * p) {
  Holder * h = (Holder *)p;
  if (!h || gcu_atomic_size_fetch_sub(&h->refs, 1) != 1) {
    return;
  }
  if (h->lines_of) {
    glay__inline_holder_release(h->lines_of);
  }
  else if (h->laid_out) {
    glayinline_layout_free(&h->layout);
  }
  h->a->free_fn(h->a->ctx, h->lent);
  while (h->old_lines) {
    OldLines * old = h->old_lines;
    h->old_lines = old->next;
    glayinline_layout_free(&old->layout);
    h->a->free_fn(h->a->ctx, old);
  }
  if (h->again) {
    glay__inline_holder_release(h->base);
    h->a->free_fn(h->a->ctx, h);
    return;
  }
  if (h->lender) {
    glay__inline_holder_release(h->lender);
  }
  else {
    glayinline_paragraph_free(h->paragraph);
  }
  if (h->base) {
    h->a->free_fn(h->a->ctx, h->spans);
    h->a->free_fn(h->a->ctx, h->boxes);
    glay__inline_holder_release(h->base);
    h->a->free_fn(h->a->ctx, h);
    return;
  }
  for (size_t i = 0; i < h->leader_count; i++) {
    glayinline_layout_free(&h->leaders[i].layout);
    glayinline_paragraph_free(h->leaders[i].paragraph);
    h->a->free_fn(h->a->ctx, h->leaders[i].text);
  }
  h->a->free_fn(h->a->ctx, h->leaders);
  h->a->free_fn(h->a->ctx, h->text);
  if (!h->lender) {
    h->a->free_fn(h->a->ctx, h->spans);
    h->a->free_fn(h->a->ctx, h->boxes);
  }
  h->a->free_fn(h->a->ctx, (void *)h->box_of);
  h->a->free_fn(h->a->ctx, h->objects);
  glay__text_store_free(&h->store);
  h->a->free_fn(h->a->ctx, h->decos);
  h->a->free_fn(h->a->ctx, h->deco_start);
  h->a->free_fn(h->a->ctx, (void *)h->span_boxes);
  h->a->free_fn(h->a->ctx, h->meta);
  h->a->free_fn(h->a->ctx, h->oofs);
  h->a->free_fn(h->a->ctx, (void *)h->ann_box);
  h->a->free_fn(h->a->ctx, (void *)h->ann_container);
  h->a->free_fn(h->a->ctx, h);
}

void * glay__inline_grow(const GLAY_Allocator * a, void * p, size_t * cap, size_t need, size_t size, GLAY_Result * r,
    GLAY_Error * error) {
  size_t c = *cap ? *cap : 16;
  void * q;
  *r = GLAY_OK;
  if (need <= *cap) {
    return p;
  }
  while (c < need) {
    if (c > SIZE_MAX / 2 / size) {
      *r = glay__inline_fail(error, GLAY_ERR_OOM, "An inline formatting context is too large to hold", NULL);
      return p;
    }
    c *= 2;
  }
  q = a->realloc_fn(a->ctx, p, c * size);
  if (!q) {
    *r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
    return p;
  }
  *cap = c;
  return q;
}

/* Whether text holds a character the bidirectional algorithm reorders by: a right-to-left or Arabic letter, an Arabic
   number, or an explicit embedding, override or isolate. */
static bool bidi_text(const char * t, size_t n) {
  for (size_t i = 0; t && i < n;) {
    uint32_t cp = 0;
    size_t m = guni_utf8_decode(t + i, n - i, &cp, NULL);
    GUNI_BidiClass k = guni_bidi_class(cp);
    i += m ? m : 1;
    if (k == GUNI_BIDI_R || k == GUNI_BIDI_AL || k == GUNI_BIDI_AN || k == GUNI_BIDI_LRE || k == GUNI_BIDI_RLE ||
        k == GUNI_BIDI_LRO || k == GUNI_BIDI_RLO || k == GUNI_BIDI_PDF || k == GUNI_BIDI_LRI || k == GUNI_BIDI_RLI ||
        k == GUNI_BIDI_FSI || k == GUNI_BIDI_PDI) {
      return true;
    }
  }
  return false;
}

void glay__inline_text_copy(char * to, const char * text, size_t length) {
  for (size_t i = 0; i < length; i++) {
    to[i] = text[i] == '\r' ? ' ' : text[i];
  }
}

static GLAY_Result push_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
    GLAY_Error * error) {
  GLAY_Result r;
  if ((uint64_t)b->length + length > b->env->max_text_bytes) {
    return glay__inline_fail(error, GLAY_ERR_LIMIT, "An inline formatting context has more text than the limit allows", "max_text_bytes");
  }
  b->text = (char *)glay__inline_grow(b->a, b->text, &b->cap, b->length + length + 1, 1, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  b->info = (SpanInfo *)glay__inline_grow(b->a, b->info, &b->scap, b->count + 1, sizeof *b->info, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  glay__inline_text_copy(b->text + b->length, text, length);
  b->info[b->count].start = b->length;
  b->info[b->count].end = b->length + length;
  b->info[b->count].owner = owner;
  b->info[b->count].style = style;
  b->info[b->count].atom = SIZE_MAX;
  b->info[b->count].marker = NULL;
  b->info[b->count].own_shift = false;
  b->info[b->count].box = NULL;
  b->info[b->count].own = false;
  b->info[b->count].initial = false;
  b->info[b->count].brk = false;
  b->info[b->count].ruby_empty = false;
  b->info[b->count].leader = false;
  b->info[b->count].mark = false;
  b->info[b->count].in = b->ocount && b->contents[b->open[b->ocount - 1]].owner == owner ? b->open[b->ocount - 1] : SIZE_MAX;
  b->length += length;
  b->count++;
  return GLAY_OK;
}

/* The block overflow ellipsis's text, a span of its own in the root inline box (its own inline box is boxes_make()'s). */
static GLAY_Result mark_put(Build * b, GLAY_Error * error) {
  GLAY_Result r = push_span(b, b->mark->text, b->mark->length, b->mark->style, SIZE_MAX, error);
  if (r == GLAY_OK) {
    b->mark_span = b->count - 1;
    b->info[b->mark_span].mark = true;
    b->info[b->mark_span].in = SIZE_MAX;
  }
  return r;
}

/* Whether the block overflow ellipsis is still to be put by its byte. */
static bool mark_free(const Build * b) {
  return b->mark && b->mark->text && b->mark_span == SIZE_MAX;
}

/* Whether the block overflow ellipsis goes in before what comes next: it is still to be put, and the text so far reaches
   its byte. */
static bool mark_due(const Build * b) {
  return mark_free(b) && b->length >= b->mark->at;
}

GLAY_Result glay__inline_add_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
    GLAY_Error * error) {
  GLAY_Result r;
  if (mark_free(b) && b->mark->at > b->length &&
      b->mark->at < b->length + length &&
      !(length == 3 && memcmp(text, "\xEF\xBF\xBC", 3) == 0)) {
    size_t cut = b->mark->at - b->length;
    if ((r = push_span(b, text, cut, style, owner, error)) != GLAY_OK) {
      return r;
    }
    b->mark_split = b->count - 1;
    if ((r = mark_put(b, error)) != GLAY_OK) {
      return r;
    }
    return glay__inline_add_span(b, text + cut, length - cut, style, owner, error);
  }
  if (b->mark_span != SIZE_MAX && b->space_split == SIZE_MAX && b->mark->spaces) {
    /* (A span the white space after the ellipsis ends inside is two, so its inline box can end there.) */
    size_t end = b->info[b->mark_span].end + b->mark->spaces;
    if (end > b->length && end < b->length + length) {
      size_t cut = end - b->length;
      if ((r = push_span(b, text, cut, style, owner, error)) != GLAY_OK) {
        return r;
      }
      b->space_split = b->count - 1;
      return push_span(b, text + cut, length - cut, style, owner, error);
    }
  }
  if (mark_due(b)) {
    if ((r = mark_put(b, error)) != GLAY_OK) {
      return r;
    }
    return glay__inline_add_span(b, text, length, style, owner, error);
  }
  return push_span(b, text, length, style, owner, error);
}

/* After the content: the block overflow ellipsis at the end of the text, where it is due there, and the first half of a
   span it split given what was set on the span after it was added (its box, and the rest but its bytes). */
static GLAY_Result mark_finish(Build * b, GLAY_Error * error) {
  if (b->mark && b->mark->text && b->mark_span == SIZE_MAX) {
    GLAY_Result r = mark_put(b, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (b->space_split != SIZE_MAX) {
    SpanInfo s = b->info[b->space_split + 1];
    s.start = b->info[b->space_split].start;
    s.end = b->info[b->space_split].end;
    b->info[b->space_split] = s;
  }
  if (b->mark_split != SIZE_MAX) {
    SpanInfo s = b->info[b->mark_split + 2];
    s.start = b->info[b->mark_split].start;
    s.end = b->info[b->mark_split].end;
    b->info[b->mark_split] = s;
  }
  return GLAY_OK;
}

double glay__inline_line_side(const GLAY_FontEntry * f, double size, double dpr, bool over) {
  const GLAY_FontLine l = glay__font_line(f, size, dpr);
  return over ? l.ascent : l.descent;
}

double glay__inline_used_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_FontEntry * f,
    double size, bool * clamped) {
  GLAYINLINE_LineHeight lh;
  read_line_height(env, s, size, &lh, clamped);
  if (lh.kind != GLAYINLINE_LINE_HEIGHT_NORMAL) {
    return glayinline_line_height_used(lh, size);
  }
  const GLAY_FontLine l = glay__font_line(f, size, env->grid);
  return saturate_px(l.ascent + l.descent + l.gap, clamped);
}

/* The style `box` is set in: in the first line's paragraph (b->first), its style on that line as box generation made it
   (gen_line.c, first_line_styles(): inherited from the ::first-line), where it has one; else its own. */
static const GMARK_CSS_Computed_Style * set_in(const Build * b, const GLAY_Box * box) {
  const void * l = b->first ? glay__box_line_style(box) : NULL;
  return (const GMARK_CSS_Computed_Style *)(l ? l : glay_box_style(box));
}

/* The Contents begun last ends here. */
static void contents_close(Build * b) {
  b->contents[b->open[--b->ocount]].end = b->count;
}

/* `display: contents` element (or pseudo-element) `node` begins here, inside Elem `owner`; its white space is read from
   its own style, which no box carries. */
static GLAY_Result contents_open(Build * b, GLAY_Node node, GLAY_Pseudo pseudo, size_t owner, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  GMARK_CSS_Computed_Style * style = NULL;
  uint64_t version = 0;
  Contents * c;
  GLAY_Result r;
  b->contents = (Contents *)glay__inline_grow(b->a, b->contents, &b->ccap, b->ccount + 1, sizeof *b->contents, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  b->open = (size_t *)glay__inline_grow(b->a, b->open, &b->ocap, b->ocount + 1, sizeof *b->open, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  c = &b->contents[b->ccount];
  memset(c, 0, sizeof *c);
  c->node = node;
  c->pseudo = pseudo;
  c->owner = owner;
  c->parent = b->ocount && b->contents[b->open[b->ocount - 1]].owner == owner ? b->open[b->ocount - 1] : SIZE_MAX;
  c->first = b->count;
  c->end = SIZE_MAX;
  c->efirst = b->ecount;
  if ((r = glay__gen_style_at(env->context, b->root_box, node, pseudo, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (style) {
    /* (A value refused is refused where it is set, on what is in it, glay__inline_check_style(); it is then not read.) */
    c->known = glay__inline_taken(glay__inline_read_white_space(env, style, &c->ws));
    c->style = style;
  }
  b->open[b->ocount++] = b->ccount++;
  return GLAY_OK;
}

/* The `display: contents` elements box `k` is in inside the nearest box it is in that has a node (CSS Display 3, 2.5: in
   the flat tree, between its node and that box's), from the innermost: how many, and the `want`th of them in `out`.
   A `display: contents` pseudo-element's text run is in that pseudo-element, and a pseudo-element's box in its
   originating element, but for a marker group's and a scroll button's, which go beside their scroll container's (CSS Overflow 5).
   SIZE_MAX: not known (an anonymous box, or one in a pseudo-element's box), which changes none. */
static size_t contents_chain(const Build * b, const GLAY_Box * k, size_t want, GLAY_Node * out, GLAY_Pseudo * out_pseudo) {
  const GLAY_StyledTree * t = b->env->tree;
  const GLAY_Box * up = glay_box_parent(k);
  GLAY_Node stop, n = glay_box_node(k);
  size_t count = 0;
  while (up && !glay_box_node(up)) {
    up = glay_box_parent(up);
  }
  if (!n || !up || glay_box_pseudo(up) != GLAY_PSEUDO_NONE) {
    return SIZE_MAX;
  }
  stop = glay_box_node(up);
  if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
    if (glay__inline_text(b->env, k)) {
      if (count == want) {
        *out = n;
        *out_pseudo = glay_box_pseudo(k);
      }
      count++;
    }
    else if (glay__pseudo_beside(glay_box_pseudo(k))) {
      n = t->parent(t->user, n);
    }
  }
  else if (!(glay__inline_text(b->env, k) && t->kind(t->user, n) == GLAY_NODE_ELEMENT)) {
    /* (A text run of an element's own, a `wbr`'s, is in that element, as a `display: contents` element's text is.) */
    n = t->parent(t->user, n);
  }
  for (; n && n != stop; n = t->parent(t->user, n)) {
    if (count == want) {
      *out = n;
      *out_pseudo = GLAY_PSEUDO_NONE;
    }
    count++;
  }
  return n ? count : SIZE_MAX;
}

/* Bring the Contents being collected inside Elem `cur` in line with those box `k` is in (contents_chain()): the ones it is
   not in end, and the ones it is in that have not begun begin. */
static GLAY_Result contents_sync(Build * b, const GLAY_Box * k, size_t cur, GLAY_Error * error) {
  size_t d = contents_chain(b, k, SIZE_MAX, NULL, NULL), base = b->ocount, j = 0;
  GLAY_Result r;
  if (d == SIZE_MAX) {
    return GLAY_OK;
  }
  /* (Those inside a box that has ended ended with it, glay__inline_leave().) */
  while (base > 0 && b->contents[b->open[base - 1]].owner == cur) {
    base--;
  }
  for (; base + j < b->ocount && j < d; j++) {
    GLAY_Node n = NULL;
    GLAY_Pseudo ps = GLAY_PSEUDO_NONE;
    const Contents * c = &b->contents[b->open[base + j]];
    (void)contents_chain(b, k, d - 1 - j, &n, &ps);
    if (c->node != n || c->pseudo != ps) {
      break;
    }
  }
  while (b->ocount > base + j) {
    contents_close(b);
  }
  for (; j < d; j++) {
    GLAY_Node n = NULL;
    GLAY_Pseudo ps = GLAY_PSEUDO_NONE;
    (void)contents_chain(b, k, d - 1 - j, &n, &ps);
    if ((r = contents_open(b, n, ps, cur, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether entering inline box `box`, in style `s`, makes it the paragraph's initial letter: a ::first-letter with its text
   (CSS Pseudo 4, 3), or an inline box first-most in its block container (CSS Inline 3, Applicability), whatever its
   content; one per paragraph. */
static bool begins_initial(const Build * b, const GLAY_Box * box, const GMARK_CSS_Computed_Style * s) {
  return !b->letter.on && glay__inline_initial_taken(b->env, s) &&
         (glay__pseudo_first_letter(glay_box_pseudo(box)) || glay__inline_initial_applies(b->env, box));
}

GLAY_Result glay__inline_enter(Build * b, const GLAY_Box * box, size_t parent, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = set_in(b, box);
  GLAY_InlineEnv * env = b->env;
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  unsigned parts = glay__inline_part_flags(env, box);
  Elem * e;
  GLAY_Result r;
  /* The block overflow ellipsis due here goes before the box, in the root inline box rather than inside this one. */
  if (mark_due(b) && (r = mark_put(b, error)) != GLAY_OK) {
    return r;
  }
  b->elems = (Elem *)glay__inline_grow(b->a, b->elems, &b->ecap, b->ecount + 1, sizeof *b->elems, &r, error);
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
  e->in = b->ocount && b->contents[b->open[b->ocount - 1]].owner == parent ? b->open[b->ocount - 1] : SIZE_MAX;
  e->cloned = glay__inline_style_cloned(env, s);
  e->first_piece = !(parts & GLAY_PART_PREV);
  e->last_piece = !(parts & GLAY_PART_NEXT);
  e->start_on = e->cloned || e->first_piece;
  e->end_on = e->cloned || e->last_piece;
  /* An inline box's inline-axis margins, border and padding take room on its line (CSS 2 §10.3.1: an `auto` margin is
     0); percentages are of the containing block's inline size, the block container's content box. Its start and end
     are its own direction's (CSS 2 §8.6), which its writing mode, the block container's, does not change. */
  {
    GMARK_CSS_Flow own = gmark_css_computed_flow(s);
    if ((r = glay__read_padding_border(env->flow, s, &own, b->content_inline, &pad, &bor, b->clamped, error)) != GLAY_OK ||
        (r = glay__read_margins(env->flow, s, &own, b->content_inline, &ms, &me, &bs, &be, b->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  e->ms = glay_unit_to_px(ms.value);
  e->me = glay_unit_to_px(me.value);
  e->bps = glay_unit_to_px(glay_unit_add(pad.inline_start, bor.inline_start, b->clamped));
  e->bpe = glay_unit_to_px(glay_unit_add(pad.inline_end, bor.inline_end, b->clamped));
  e->block_before = glay_unit_to_px(glay_unit_add(pad.block_start, bor.block_start, b->clamped));
  e->block_after = glay_unit_to_px(glay_unit_add(pad.block_end, bor.block_end, b->clamped));
  e->stretch = glay__text_stretch(&env->t, s);
  e->mbs = glay_unit_to_px(bs.value);
  e->mbe = glay_unit_to_px(be.value);
  if ((r = glay__inline_fonts_in(b, s, &e->font, error)) != GLAY_OK) {
    return r;
  }
  if (!e->font) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An inline box whose font matches no face was generated", "font-family");
  }
  glay__inline_read_size(env, s, &e->size, b->clamped);
  e->line_height = glay__inline_used_line_height(env, s, e->font, e->size, b->clamped);
  glay__inline_read_shift(env, s, &e->shift);
  if (b->letter_size > 0) {
    /* In an initial letter's own paragraph every box is at the letter's used size, its line height not used. CSS Inline
       3, Font Sizing of Initial Letters calculates one "font size used for sizing the initial letter contents", and
       "These used font size calculations do not affect the computed font-size, and therefore have no effect on the
       computation of em length values", then asks "What about inheritance to descendants?" (ISSUE 4988). The reading
       built: the contents are sized at that one used size, a descendant's included whatever its own computed font-size,
       which, like the letter's, still resolves its `em` lengths. The letter's own edges are its fragment's. */
    e->size = glay__letter_set_size(b->letter_size);
    if (b->ecount == 0) {
      /* The letter's own edges are its fragments'; broken into lines, its inline-axis ones take room on them. */
      if (!b->letter_edges) {
        e->ms = e->me = e->bps = e->bpe = 0;
      }
      e->block_before = e->block_after = e->mbs = e->mbe = 0;
    }
  }
  e->initial = begins_initial(b, box, s);
  if (e->initial) {
    b->letter.on = true;
    b->letter.elem = b->ecount;
  }
  b->ecount++;
  return GLAY_OK;
}

GLAY_Result glay__inline_leave(Build * b, size_t i, GLAY_Error * error) {
  Elem * e = &b->elems[i];
  while (b->ocount && b->contents[b->open[b->ocount - 1]].owner == i) {
    contents_close(b);
  }
  if (e->initial) {
    /* An initial letter: one object in its line, its text laid out on its own (glay__inline_initial_make()). It has no box
       there (in_tree()); a sunken one has one round the object that takes the white space after it (atom_wrap()). */
    size_t wrap = SIZE_MAX;
    GLAY_Result r = GLAY_OK;
    if (glay__inline_letter_sinks(b->env, e->style)) {
      r = glay__inline_anon_put(b, e->parent, SIZE_MAX, e->parent == SIZE_MAX ? b->root_style : b->elems[e->parent].style, &wrap, error);
    }
    if (r != GLAY_OK || (r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, e->style, i, error)) != GLAY_OK) {
      return r;
    }
    if (wrap != SIZE_MAX) {
      b->anon[wrap].trim = (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER;
      b->anon[wrap].se = b->count;
      b->anon[wrap].closed = true;
    }
    b->info[b->count - 1].initial = true;
    b->elems[i].last = b->count - 1;
    return GLAY_OK;
  }
  if (e->tail) {
    /* An inline ::before or ::after: its content is its text, after its ::marker when it is a list item. */
    size_t n = 0;
    const char * t = glay_box_text(e->box, &n);
    GLAY_Result r = t && n ? glay__inline_add_span(b, t, n, e->style, i, error) : GLAY_OK;
    if (r != GLAY_OK) {
      return r;
    }
    if (t && n) {
      b->info[b->count - 1].box = b->elems[i].box;
      b->info[b->count - 1].own = true;
    }
    e = &b->elems[i];
  }
  if (b->count == e->first) {
    /* Empty: one of layout-inline's boxes with no text (in_tree()), which keeps its place in the text, its edges taking
       room there and its strut counting on that line (CSS 2 §10.8: an empty inline box still has its margins, borders,
       padding and line height), but for one the line height calculation quirk sets aside, whose strut does not count
       (box_fill()); it still makes the struts of the boxes it is in count there, as their content on that line. */
    b->elems[i].empty = true;
    b->elems[i].at = b->length;
    return GLAY_OK;
  }
  b->elems[i].last = b->count - 1;
  return GLAY_OK;
}

/* The outside ::marker whose list item's first line box is this inline formatting context's first: the list item's own
   (its marker is its first child), or its first in-flow child's when that is the anonymous block box holding the inline
   content it starts with. A first line inside a block-level descendant is that descendant's, which the marker is
   aligned with but does not join (design.md §12, list markers). NULL: none. */
static const GLAY_Box * hosted_marker(const GLAY_InlineEnv * env, const GLAY_Box * owner) {
  const GLAY_Box * k = glay__inflow_first(owner);
  const GLAY_Box * parent = glay_box_parent(owner);
  if (k && glay__inline_outside_marker(env, k)) {
    return k;
  }
  if (glay_box_anonymous(owner) && parent && (k = glay__inflow_first(parent)) != NULL && glay__inline_outside_marker(env, k) &&
      glay__inflow_next(k) == owner) {
    return k;
  }
  return NULL;
}

/* `white-space-trim` of `s` (CSS Text 4, #white-space-trim) as layout-inline's bits. */
static unsigned trim_bits(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->t.white_space_trim);
  size_t n = v ? (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1) : 0;
  unsigned bits = 0;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    bits |= glay__is_keyword(k, "discard-before")  ? (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_BEFORE
            : glay__is_keyword(k, "discard-after") ? (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER
            : glay__is_keyword(k, "discard-inner") ? (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER
                                                   : 0u;
  }
  return bits;
}

/* `white-space-trim: discard-before` and `discard-after` of atomic inline `k`, about to be added in Elem `cur`: the
   collapsible white space outside it goes (CSS Text 4). layout-inline takes them of an inline box, so it is given one
   round the object alone, with no edges, strut or control of its own, its index in `*out` for the caller to end. The
   property applies to inline boxes and block containers, so of the atomic inlines to an inline block alone: not to a
   replaced element, a flex or grid container or a table. A sunken initial letter's has `discard-after` whatever its
   style says. */
static GLAY_Result atom_wrap(Build * b, const GLAY_Box * k, size_t cur, size_t * out, GLAY_Error * error) {
  unsigned trim = glay_box_mode(k) == &b->env->atomic_mode && !glay__box_replaced(k)
                      ? trim_bits(b->env, glay__inline_box_style(k)) &
                            (unsigned)(GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_BEFORE | GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER)
                      : 0u;
  GLAY_Result r;
  if (glay__box_atomic_letter(k) && !b->letter.on && glay__inline_letter_sinks(b->env, glay__inline_box_style(k))) {
    trim |= (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER;
  }
  if (!trim) {
    return GLAY_OK;
  }
  if ((r = glay__inline_anon_put(b, cur, SIZE_MAX, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, out, error)) != GLAY_OK) {
    return r;
  }
  b->anon[*out].trim = trim;
  return GLAY_OK;
}

GLAY_Result glay__inline_note_oof(Build * b, const GLAY_Box * box, size_t cur, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  OofAnchor * o;
  b->oofs = (OofAnchor *)glay__inline_grow(b->a, b->oofs, &b->oof_cap, b->oof_count + 1, sizeof *b->oofs, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  o = &b->oofs[b->oof_count++];
  o->box = box;
  o->letter = false;
  o->at = b->length;
  o->owner = cur;
  o->elems = b->ecount;
  if (cur != SIZE_MAX && glay__box_abspos(box)) {
    b->elems[cur].holds = true;
  }
  return GLAY_OK;
}

/* The out-of-flow boxes from sibling `k` on to the next in-flow one, where the paragraph has got to. */
static GLAY_Result note_oofs(Build * b, const GLAY_Box * k, size_t cur, GLAY_Error * error) {
  GLAY_Result r;
  for (; k; k = glay_box_next_sibling(k)) {
    if (glay__inline_outside_marker(b->env, k)) {
      continue;
    }
    if (!glay__box_out_of_flow(k)) {
      break;
    }
    if ((r = glay__inline_note_oof(b, k, cur, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The out-of-flow boxes anywhere under inline initial letter `box`, whose content is not this paragraph's text but the
   letter's own (glay__inline_initial_make()). */
static GLAY_Result note_letter_oofs(Build * b, const GLAY_Box * box, size_t cur, GLAY_Error * error) {
  const GLAY_Box * k = glay_box_first_child(box);
  GLAY_Result r;
  while (k) {
    if (glay__box_out_of_flow(k)) {
      if ((r = glay__inline_note_oof(b, k, cur, error)) != GLAY_OK) {
        return r;
      }
      b->oofs[b->oof_count - 1].letter = true;
    }
    else if (glay_box_mode(k) == &b->env->inline_mode && glay_box_first_child(k)) {
      k = glay_box_first_child(k);
      continue;
    }
    while (k != box && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == box ? NULL : glay_box_next_sibling(k);
  }
  return GLAY_OK;
}

/* Whether `x` is `top` or in it (a box restyled for the first line is in the box its original is in). */
static bool box_within(const GLAY_Box * x, const GLAY_Box * top) {
  for (; x; x = glay_box_parent(x)) {
    if (x == top) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__inline_collect_run(Build * b, const GLAY_Box * k, const GLAY_Box * last, size_t cur, const GLAY_Box * plain,
    GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GLAY_Box * top = k ? glay_box_parent(k) : NULL;
  size_t n = 0;
  const char * t;
  GLAY_Result r;
  while (k) {
    bool descend = false;
    GLAY_RubyRole role = glay__ruby_role(env, k);
    if (!glay__inline_outside_marker(env, k) && (r = contents_sync(b, k, cur, error)) != GLAY_OK) {
      return r;
    }
    if (glay__inline_outside_marker(env, k)) {
      /* Placed by its list item, outside it (block_place.c); its line box contribution is the object above. */
    }
    else if (glay__inline_break(env, k)) {
      /* A forced line break, in the style of the box it is in, as that box's own text would be (in a
         `display: contents` element too: what holds it is that box, CSS Inline 3, 4.6); under the line height quirks in its own. */
      const GMARK_CSS_Computed_Style * broken = env->line_quirks ? (const GMARK_CSS_Computed_Style *)glay_box_style(k)
                                                : cur == SIZE_MAX ? b->root_style : b->elems[cur].style;
      if ((r = glay__inline_add_span(b, FORCED_BREAK, FORCED_BREAK_BYTES, broken, cur, error)) != GLAY_OK) {
        return r;
      }
      b->info[b->count - 1].box = k;
      b->info[b->count - 1].brk = true;
    }
    else if (glay__inline_text(env, k) && glay__box_leader(k)) {
      if ((r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, set_in(b, k), cur, error)) != GLAY_OK) {
        return r;
      }
      b->info[b->count - 1].box = k;
      b->info[b->count - 1].leader = true;
    }
    else if (glay__inline_text(env, k)) {
      t = glay_box_text(k, &n);
      if (env->math_shown && n == 3 && !memcmp(t, "\xE2\x81\xA2", 3)) {
        t = env->math_shown;
        n = env->math_shown_length;
      }
      if (t && n) {
        if ((r = glay__inline_add_span(b, t, n, set_in(b, k), cur, error)) != GLAY_OK) {
          return r;
        }
        b->info[b->count - 1].box = k;
      }
    }
    else if (glay__inline_atomic(env, k)) {
      /* An atomic inline (CSS 2 §9.2.2): one object in its paragraph, in the style of the box it is in, its content
         its own. */
      size_t use;
      const GLAY_Box * twin = glay__box_line_twin(k);
      glay__inline_atom_pass(b);
      use = b->atom_next;
      if (b->atom_next >= b->atom_count || b->atoms[b->atom_next].box != k ||
          (twin && (b->atom_next + 1 >= b->atom_count || b->atoms[b->atom_next + 1].box != twin))) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
      }
      size_t wrap = SIZE_MAX;
      if ((r = atom_wrap(b, k, cur, &wrap, error)) != GLAY_OK ||
          (r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, cur, error)) != GLAY_OK) {
        return r;
      }
      if (wrap != SIZE_MAX) {
        b->anon[wrap].se = b->count;
        b->anon[wrap].closed = true;
      }
      /* On the first formatted line, its twin restyled for it (gen_line.c, line_twin()); on the others, itself. */
      b->atom_next += twin ? 2 : 1;
      b->info[b->count - 1].atom = twin && b->first ? use + 1 : use;
      if (glay__box_atomic_letter(k) && !b->letter.on) {
        /* An atomic initial letter (box generation found it first-most, every value taken): placed as the letter. */
        b->letter.on = true;
        b->letter.atomic = true;
        b->letter.span = b->count - 1;
        b->info[b->count - 1].initial = true;
      }
    }
    else if (glay_box_mode(k) == &env->inline_mode) {
      bool laid = false;
      if (k != plain && (role == GLAY_RUBY_CONTAINER || glay__ruby_run_start(env, k)) && !glay__ruby_in_annotation(env, k) &&
          !(role == GLAY_RUBY_CONTAINER && begins_initial(b, k, set_in(b, k)))) {
        /* A ruby container, or the first of a run of internal ruby boxes an anonymous one wraps (CSS Ruby 1, 2.2). A
           container that is the initial letter is laid out as the ruby it is in the letter's own paragraph, as any
           other content of a letter is, not in this one. */
        const GLAY_Box * end = k;
        if ((r = glay__inline_ruby_collect(b, role == GLAY_RUBY_CONTAINER ? k : NULL, k, cur, &laid, &end, error)) != GLAY_OK) {
          return r;
        }
        k = end;
      }
      if (!laid) {
        if ((r = glay__inline_enter(b, k, cur, error)) != GLAY_OK) {
          return r;
        }
        cur = b->ecount - 1;
        if (b->elems[cur].initial) {
          /* An initial letter: its content is its own paragraph (glay__inline_initial_make()), which lays out the atomic inlines in it,
             the next of the block container's in tree order (a box restyled for the first line among them). */
          glay__inline_atom_pass(b);
          b->letter.atom_first = b->atom_next;
          while (b->atom_next < b->atom_count && box_within(b->atoms[b->atom_next].box, k)) {
            b->atom_next++;
          }
          b->letter.atom_count = b->atom_next - b->letter.atom_first;
          if ((r = note_letter_oofs(b, k, cur, error)) != GLAY_OK) {
            return r;
          }
        }
        else if (role == GLAY_RUBY_PRINCIPAL && glay__inflow_first(k)) {
          /* A run-in ruby's principal box: its children are its anonymous ruby container's (CSS Ruby 1, 2.1.2). */
          const GLAY_Box * end = NULL;
          bool held = false;
          if ((r = glay__inline_ruby_collect(b, NULL, glay__inflow_first(k), cur, &held, &end, error)) != GLAY_OK) {
            return r;
          }
          descend = !held;
          if (held) {
            b->elems[cur].tail = glay_box_pseudo(k) != GLAY_PSEUDO_NONE;
          }
        }
        else if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
          /* An inline ::before, ::after or ::marker: its content is its text, which glay__inline_leave() adds after its children (an
             inline list item ::before's ::marker). */
          b->elems[cur].tail = true;
          descend = glay__inflow_first(k) != NULL;
        }
        else if (glay__inflow_first(k)) {
          descend = true;
        }
        /* (Out-of-flow boxes before its first in-flow one, or all of them in a box with none.) */
        if (!b->elems[cur].initial && !(role == GLAY_RUBY_PRINCIPAL && !descend) &&
            (r = note_oofs(b, glay_box_first_child(k), cur, error)) != GLAY_OK) {
          return r;
        }
        if (!descend) {
          if ((r = glay__inline_leave(b, cur, error)) != GLAY_OK) {
            return r;
          }
          cur = b->elems[cur].parent;
        }
      }
    }
    else {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A block-level box among inline-level ones", NULL);
    }
    if (descend) {
      k = glay__inflow_first(k);
      continue;
    }
    /* On to the next box: the next sibling, or up out of the inline boxes that end here; the run ends at `last`. */
    for (;;) {
      /* (What follows an outside marker is noted: note_oofs() passes over one, and began before it, in collect().) */
      if (!(glay_box_parent(k) == top && k == last) && !glay__inline_outside_marker(env, k) &&
          (r = note_oofs(b, glay_box_next_sibling(k), cur, error)) != GLAY_OK) {
        return r;
      }
      if (glay_box_parent(k) == top) {
        k = k == last ? NULL : glay__inflow_next(k);
        break;
      }
      if (glay__inflow_next(k)) {
        k = glay__inflow_next(k);
        break;
      }
      k = glay_box_parent(k);
      if ((r = glay__inline_leave(b, cur, error)) != GLAY_OK) {
        return r;
      }
      cur = b->elems[cur].parent;
    }
  }
  return GLAY_OK;
}

/* Every inline-level box under `owner`, in tree order, as spans. */
static GLAY_Result collect(Build * b, const GLAY_Box * owner, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GLAY_Box * m = hosted_marker(env, owner);
  size_t n = 0;
  const char * t;
  GLAY_Result r;
  if (m && (((t = glay_box_text(m, &n)) != NULL && n) || glay__inflow_first(m))) {
    /* The outside marker's part in the first line box: an object of no advance, as tall as the marker's own line (CSS
       Lists 3, 3.5: its size "may affect ... the height of its first line box"), at the paragraph's start. A marker
       with an image holds it and its text as children. */
    if ((r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, b->root_style, SIZE_MAX, error)) != GLAY_OK) {
      return r;
    }
    b->info[b->count - 1].marker = m;
  }
  if ((r = note_oofs(b, glay_box_first_child(owner), SIZE_MAX, error)) != GLAY_OK) {
    return r;
  }
  if (glay__ruby_principal(env, owner) && glay__inflow_first(owner)) {
    /* A block ruby's principal box: its children are its anonymous ruby container's (CSS Ruby 1, 2.1.2), laid out as
       the inline boxes they are where it is refused. */
    const GLAY_Box * end = NULL;
    bool held = false;
    if ((r = glay__inline_ruby_collect(b, NULL, glay__inflow_first(owner), SIZE_MAX, &held, &end, error)) != GLAY_OK) {
      return r;
    }
    if (!held && (r = glay__inline_collect_run(b, glay__inflow_first(owner), NULL, SIZE_MAX, NULL, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = glay__inline_collect_run(b, glay__inflow_first(owner), NULL, SIZE_MAX, NULL, error)) != GLAY_OK) {
    return r;
  }
  while (b->ocount) {
    contents_close(b);
  }
  if (glay_box_pseudo(owner) != GLAY_PSEUDO_NONE && (t = glay_box_text(owner, &n)) != NULL && n) {
    /* A pseudo-element's block box whose content is its text (after its ::marker, when it is a list item). */
    if ((r = glay__inline_add_span(b, t, n, set_in(b, owner), SIZE_MAX, error)) != GLAY_OK) {
      return r;
    }
    b->info[b->count - 1].box = owner;
    b->info[b->count - 1].own = true;
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_text_style(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextStyle * out,
    bool * clamped, GLAY_Error * error) {
  const GLAY_FontEntry * f = NULL;
  GLAY_Result r = glay__inline_fonts_for(env, s, &f, error);
  memset(out, 0, sizeof *out);
  if (r != GLAY_OK) {
    return r;
  }
  if (!f) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "Text whose font matches no face was generated", "font-family");
  }
  out->faces = f->match.faces;
  out->face_count = f->match.count;
  out->face_variations = f->match.variations;
  {
    /* What the faces do not tell apart, a face made bold or oblique among them: shaping breaks where it changes, as in both browsers. */
    GLAY_FontKey k;
    if ((r = key_of(env, s, &k, error)) != GLAY_OK) {
      return r;
    }
    out->requested_weight = k.has_weight ? k.weight : 0;
    out->requested_width = k.has_width ? k.width : 0;
    out->requested_slant = k.slant == GFNT_SLANT_ITALIC ? 1000 : k.slant == GFNT_SLANT_OBLIQUE ? k.oblique_angle_set ? k.oblique_angle : 14 : 0;
  }
  if (f->match.features && f->match.feature_counts) {
    out->face_features = f->match.features; /* the rules' alone, until glay__text_span() adds the style's */
    out->face_feature_counts = f->match.feature_counts;
  }
  out->metrics_step = 1.0 / env->grid; /* as glay__font_line() has them (design.md §12, "Font metrics on device pixels") */
  glay__inline_read_size(env, s, &out->size, clamped);
  read_line_height(env, s, out->size, &out->line_height, clamped);
  glay__inline_read_spacing(env, s, env->p.letter_spacing, out->size, &out->letter_spacing, clamped);
  glay__inline_read_spacing(env, s, env->p.word_spacing, out->size, &out->word_spacing, clamped);
  out->letter_spacing_scales = spacing_scales(env, s, env->p.letter_spacing, out->size, out->letter_spacing);
  /* The face is set at whole 64ths of a px, rounded down, as Chromium does; what is a multiple of the font size above is of the computed one.
     A line that just fits there fits here. */
  const double set_at = floor((double)(float)out->size * GLAY_UNIT_PER_PX) / GLAY_UNIT_PER_PX;
  if (!env->exact_size && set_at != out->size && out->line_height.kind == GLAYINLINE_LINE_HEIGHT_MULTIPLE) {
    out->line_height.value = glayinline_line_height_used(out->line_height, out->size);
    out->line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
  }
  if (!env->exact_size) {
    out->size = set_at;
  }
  out->word_spacing_scales = spacing_scales(env, s, env->p.word_spacing, out->size, out->word_spacing);
  /* CSS Inline 3, 4.1: a span's text is aligned by its own computed dominant baseline, and a box's content by the box's;
     the span or box itself by its parent's (layout-inline's GLAYINLINE_TextStyle::dominant_baseline). */
  out->dominant_baseline = glay__inline_dominant_of(env, s);
  return GLAY_OK;
}

GLAY_Result glay__inline_baseline_height(const GLAY_Allocator * a, const GLAYINLINE_TextStyle * ts, GLAYINLINE_WritingMode wm,
    GLAYINLINE_TextOrientation to, GLAYINLINE_DominantBaseline kind, double * out, GLAY_Error * error) {
  static const char text[] = "0";
  GLAYINLINE_ParagraphOptions po;
  GLAYINLINE_TextSpan span;
  GLAYINLINE_Paragraph * para = NULL;
  GLAYINLINE_Layout layout;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  *out = 0;
  memset(&po, 0, sizeof po);
  memset(&span, 0, sizeof span);
  memset(&ie, 0, sizeof ie);
  span.length = sizeof text - 1;
  span.style = *ts;
  span.style.inline_object = NULL;
  span.style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  span.style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  span.style.baseline_shift_value = 0;
  span.style.dominant_baseline = kind;
  po.writing_mode = wm;
  po.text_orientation = to;
  po.dominant_baseline = kind;
  po.no_wrap = true;
  po.strut_style = &span.style;
  if ((lr = glayinline_paragraph_create(text, span.length, &span, 1, &po, a, &para, &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  if ((lr = glayinline_paragraph_layout(para, GLAYINLINE_UNBOUNDED, &layout, &ie)) != GLAYINLINE_OK) {
    glayinline_paragraph_free(para);
    return glay__inline_to_glay(lr, &ie, error);
  }
  *out = layout.dominant_baseline_height;
  glayinline_layout_free(&layout);
  glayinline_paragraph_free(para);
  if (!__builtin_isfinite(*out)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a baseline height that is not a number", "layout-inline");
  }
  return GLAY_OK;
}

/* The features the functional values of `font-variant-alternates` select (CSS Fonts 4, 6.8), "defined for a given
   set of font families but ignored if fallback occurs, since the font family name would be different", and never for a
   generic family. layout-inline shapes each face of a span with its own list, so each face takes those of the family
   that gives it: each family of `font-family` is asked alone for its faces, and a face of the span is the first
   family's that gives it (GLAY_Fonts::match). A face no family gives, and one a fallback provider adds, takes none. */
/* The most distinct features glay__text_alternates() sets: salt, ss01 to ss99, cv01 to cv99, swsh, cswh, ornm and nalt. */
enum { ALTERNATES_MAX = 204 };

static bool same_features(const GFNT_ShapeFeature * a, size_t an, const GFNT_ShapeFeature * b, size_t bn) {
  if (an != bn) {
    return false;
  }
  for (size_t i = 0; i < an; i++) {
    if (a[i].tag != b[i].tag || a[i].value != b[i].value) {
      return false;
    }
  }
  return true;
}

/* The features one family `fam` (an entry of the computed `font-family`) selects for `s`, in `out`. */
static GLAY_Result family_alternates(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Value * fam,
    GFNT_ShapeFeature * out, size_t * n, GLAY_Error * error) {
  const GMARK_CSS_Feature_Values * values = NULL;
  char * name = NULL;
  size_t length = 0;
  uint64_t version = 0;
  GLAY_Result r;
  *n = 0;
  if (fam->kind == GMARK_CSS_VAL_KEYWORD) {
    return GLAY_OK; /* a generic family: "These values never apply to generic font families" */
  }
  /* The name as the computed value holds it: a string, or identifiers joined by single spaces (CSS Fonts 4, 5.1). */
  if (fam->kind == GMARK_CSS_VAL_LIST) {
    for (size_t i = 0; i < fam->child_count; i++) {
      length += fam->children[i].text.length + (i > 0);
    }
  }
  else {
    length = fam->text.length;
  }
  if (!length) {
    return GLAY_OK;
  }
  if (!(name = (char *)env->a->malloc_fn(env->a->ctx, length))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory naming a font family", NULL);
  }
  if (fam->kind == GMARK_CSS_VAL_LIST) {
    size_t at = 0;
    for (size_t i = 0; i < fam->child_count; i++) {
      if (i) {
        name[at++] = ' ';
      }
      if (fam->children[i].text.length) {
        memcpy(name + at, fam->children[i].text.data, fam->children[i].text.length);
      }
      at += fam->children[i].text.length;
    }
  }
  else {
    memcpy(name, fam->text.data, length);
  }
  r = env->tree->feature_values(env->tree->user, name, length,
      gmark_css_computed_declaration_context(s, env->p.font_family), &values, &version, error);
  env->a->free_fn(env->a->ctx, name);
  if (r != GLAY_OK) {
    return r;
  }
  env->feature_values_read = true;
  env->feature_values_version = version;
  *n = glay__text_alternates(&env->t, s, values, out, ALTERNATES_MAX);
  return GLAY_OK;
}

/* `s`'s alternates through @font-feature-values for the faces of its span, in `out`, what it points to from `store`:
   one list where every face takes the same and no fallback provider can add a face that takes none, else one per face.
   None where `s` names none, or the styled tree has no `feature_values`, or `*lost` (alternates_check(), which refuses
   both): set true where a family that selects values gives, asked alone, a face the span's list does not hold. A table
   that gives new face objects to each query and one whose list leaves a family's face out answer alike, and in either
   the values would be dropped unsaid. */
static GLAY_Result alternates_of(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAY_TextStore * store,
    GLAY_TextAlternates * out, bool * lost, GLAY_Error * error) {
  const GLAY_FontEntry * all = NULL;
  const GFNT_Face * const * faces;
  const GFNT_ShapeFeature ** each;
  size_t * each_count;
  bool * assigned;
  const GMARK_CSS_Value * list;
  size_t face_count, count;
  bool is_list, same = true;
  GLAY_FontKey k;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  *lost = false;
  if (!glay__text_alternates_named(&env->t, s) || !glay_styled_tree_has(env->tree, GLAY_STYLED_CB_FEATURE_VALUES)) {
    return GLAY_OK;
  }
  if ((r = glay__inline_fonts_for(env, s, &all, error)) != GLAY_OK) {
    return r;
  }
  if (!all || !all->match.count) {
    return GLAY_OK;
  }
  /* The table's own arrays, which outlive the cache's entry. */
  faces = all->match.faces;
  face_count = all->match.count;
  each = (const GFNT_ShapeFeature **)glay__text_store_alloc(store, face_count * sizeof *each);
  each_count = (size_t *)glay__text_store_alloc(store, face_count * sizeof *each_count);
  assigned = (bool *)glay__text_store_alloc(store, face_count * sizeof *assigned);
  if (!each || !each_count || !assigned) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a span's alternates", NULL);
  }
  if ((r = key_of(env, s, &k, error)) != GLAY_OK) {
    return r;
  }
  list = k.family;
  is_list = list->kind == GMARK_CSS_VAL_LIST && list->separator == GMARK_CSS_SEP_COMMA;
  count = is_list ? list->child_count : 1;
  for (size_t i = 0; i < count; i++) {
    const GMARK_CSS_Value * fam = is_list ? &list->children[i] : list;
    const GLAY_FontEntry * fe = NULL;
    GFNT_ShapeFeature mine[ALTERNATES_MAX];
    GFNT_ShapeFeature * kept = NULL;
    const GFNT_Face * const * its;
    size_t its_count, n = 0;
    k.family = fam;
    if ((r = glay__font_cache_find(&env->fonts_cache, &k, &fe, error)) != GLAY_OK) {
      return r;
    }
    if (!fe || !fe->match.count) {
      continue; /* no face of it: none of the span's glyphs is set in it */
    }
    its = fe->match.faces;
    its_count = fe->match.count;
    if ((r = family_alternates(env, s, fam, mine, &n, error)) != GLAY_OK) {
      return r;
    }
    if (n) {
      if (!(kept = (GFNT_ShapeFeature *)glay__text_store_alloc(store, n * sizeof *kept))) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a span's alternates", NULL);
      }
      memcpy(kept, mine, n * sizeof *kept);
      for (size_t j = 0; j < its_count; j++) {
        size_t f = 0;
        while (f < face_count && faces[f] != its[j]) {
          f++;
        }
        if (f == face_count) {
          *lost = true;
          return GLAY_OK;
        }
      }
    }
    for (size_t j = 0; j < its_count; j++) {
      for (size_t f = 0; f < face_count; f++) {
        if (!assigned[f] && faces[f] == its[j]) {
          assigned[f] = true;
          each[f] = kept;
          each_count[f] = n;
          break;
        }
      }
    }
  }
  for (size_t f = 1; f < face_count; f++) {
    same = same && same_features(each[0], each_count[0], each[f], each_count[f]);
  }
  /* A face the fallback provider adds belongs to no family the list names, so it takes no named alternates. */
  if (same && !(env->fonts.provider.font_for && each_count[0])) {
    out->every = each[0];
    out->every_count = each_count[0];
  }
  else {
    out->each = each;
    out->each_count = each_count;
  }
  return GLAY_OK;
}

/* The check of `style`'s alternates (alternates_of()): refused for the caller where there is no `feature_values`, and
   where a family's values cannot be told to its faces (the font table's to give). */
static GLAY_Result alternates_check(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error) {
  GLAY_TextStore store;
  GLAY_TextAlternates al;
  bool lost = false;
  GLAY_Result r;
  if (!glay__text_alternates_named(&env->t, style)) {
    return GLAY_OK;
  }
  if (!glay_styled_tree_has(env->tree, GLAY_STYLED_CB_FEATURE_VALUES)) {
    return refuse(user, "font-variant-alternates: a value named by @font-feature-values (the styled tree has no feature_values)",
        "-", error);
  }
  memset(&store, 0, sizeof store);
  store.a = env->a;
  r = alternates_of(env, style, &store, &al, &lost, error);
  glay__text_store_free(&store);
  if (r == GLAY_OK && lost) {
    return refuse(user,
        "font-variant-alternates: a face a family gives alone is not in its list's faces (GLAY_Fonts::match gives the "
        "same face object in both)",
        "-", error);
  }
  return r;
}

GLAY_Result glay__inline_text_props(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAY_Lang lang, GLAYINLINE_TextStyle * ts,
    GLAY_TextStore * store, GLAY_Error * error) {
  GLAY_TextAlternates al;
  bool lost; /* refused by alternates_check(); the span is then set without the values */
  const GLAY_FontEntry * f = NULL;
  GLAY_Result r = alternates_of(env, s, store, &al, &lost, error);
  if (r != GLAY_OK || (r = glay__inline_fonts_for(env, s, &f, error)) != GLAY_OK) {
    return r;
  }
  if (!f) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "Text whose font matches no face was generated", "font-family");
  }
  return glay__text_span(&env->t, s, oget(env, s, env->p.font_variant_numeric), &al, lang, &f->match, ts, store, error);
}

/* Whether span `si` is the text of a text node of the tree that holds a single character: `text-transform: math-auto`
   acts "on text nodes containing a single character" (MathML Core, "The math-auto transform"), and layout-inline on any
   span of one character. A span of a pseudo-element's text, of what an element shows in place of its content, or of
   one character of a text node with more (a ::first-letter's, or what a block overflow ellipsis left) is none. A node of
   one character is one span (nothing divides a character), so the span is all of it. */
static GLAY_Result single_character_node(const GLAY_InlineEnv * env, const SpanInfo * si, bool * whole, GLAY_Error * error) {
  const GLAY_Box * k = si->box;
  GLAY_Node n = k ? glay_box_node(k) : NULL;
  const char * t = NULL;
  size_t length = 0;
  uint64_t version = 0;
  uint32_t cp = 0;
  GLAY_Result r;
  *whole = false;
  if (!n || si->own || !glay__inline_text(env, k) || env->tree->kind(env->tree->user, n) != GLAY_NODE_TEXT) {
    return GLAY_OK;
  }
  if ((r = env->tree->text(env->tree->user, n, &t, &length, &version, error)) != GLAY_OK) {
    return r;
  }
  *whole = length && guni_utf8_decode(t, length, &cp, NULL) == length;
  return GLAY_OK;
}

double glay__inline_parent_size(const Build * b, const Elem * e) {
  return e->parent == SIZE_MAX ? b->root_size : b->elems[e->parent].size;
}

void glay__inline_shift_to(const Elem * e, double parent, GLAYINLINE_Alignment * align, GLAYINLINE_BaselineShift * kind,
    double * value, bool * clamped) {
  *align = e->shift.align;
  *kind = e->shift.kind;
  *value = 0;
  /* CSS Inline 3, 4.2 (baseline-shift): sub lowers by "the offset appropriate for subscripts of the parent's box" and
     super raises by the one for superscripts, which the text leaves to the user agent. As Chromium has them: a fifth and
     a third of the parent's used font-size, that size to the nearest 1/64 px and the share down to one, and one device px
     more, which neither `zoom` nor the device pixel ratio scales. Given to layout-inline as lengths, because it takes them from the box's own size. */
  if (e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUB || e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUPER) {
    *kind = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    bool sub = e->shift.kind == GLAYINLINE_BASELINE_SHIFT_SUB;
    double by = floor(floor(parent * GLAY_UNIT_PER_PX + 0.5) / (sub ? 5 : 3)) / GLAY_UNIT_PER_PX + 1;
    *value = sub ? -by : by;
    return;
  }
  if (e->shift.kind == GLAYINLINE_BASELINE_SHIFT_LENGTH) {
    GLAY_Unit basis, u;
    GLAY_LengthKind lk = GLAY_LENGTH_NOT_LENGTH;
    double px = 0;
    if (px_of(e->shift.amount, glay__used_zoom(e->style), &px, clamped)) {
      *value = px;
      return;
    }
    if (glay_unit_from_px(e->line_height, &basis, clamped) &&
        glay_length_resolve(e->shift.amount, &basis, glay__used_zoom(e->style), &u, &lk, clamped, NULL) == GLAY_OK && lk == GLAY_LENGTH_RESOLVED) {
      *value = glay_unit_to_px(u);
    }
  }
}

GLAY_Result glay__inline_to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error) {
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
  g = glay__inline_fail(error, g, e->message ? e->message : "layout-inline failed", "layout-inline");
  if (error) {
    error->layout_inline = *e;
  }
  return g;
}

void glay__inline_first_line_of(const GLAY_InlineEnv * env, const GLAY_Box * x, FirstLine * out) {
  memset(out, 0, sizeof *out);
  for (const GLAY_Box * a = x; a;) {
    const GLAY_Box * parent = glay_box_parent(a);
    /* (The root of the flow that an element with fragment boxes has its content in has the element's.) */
    const bool own = !glay_box_anonymous(a) || glay__box_flow_root(a);
    const GMARK_CSS_Computed_Style * f = own ? glay__inline_first_line_get(env, a) : NULL;
    if (!out->inner && own) {
      out->inner = a;
    }
    if (f) {
      out->style = f;
      out->of = a;
      out->decorates = glay__inline_decorates(env, f);
      break;
    }
    if (!parent || glay__inline_first_line_child(env, parent) != a) {
      break;
    }
    a = parent;
  }
}

/* Whether a style's block-start (or block-end) border and padding are both zero, as far as it can be told without the
   containing block: a percentage that is not zero counts. */
static bool block_edge_zero(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool start) {
  GMARK_CSS_Flow flow = gmark_css_computed_flow(s);
  GLAY_Edges pad, bor;
  GLAY_Unit one = glay_unit_from_px_int(1 << 20, NULL);
  bool clamped = false;
  for (int i = 0; i < 2; i++) {
    if (glay__read_padding_border(env->flow, s, &flow, i ? one : glay_unit_zero(), &pad, &bor, &clamped, NULL) != GLAY_OK) {
      return false;
    }
    if (glay_unit_cmp(start ? pad.block_start : pad.block_end, glay_unit_zero()) ||
        glay_unit_cmp(start ? bor.block_start : bor.block_end, glay_unit_zero())) {
      return false;
    }
  }
  return true;
}

/* The trims of an inline formatting context's lines (CSS Inline 3, 6.1): its first line is trimmed at its over side when
   it is the first formatted line of a block container whose `text-box-trim` says so (itself, or a box up the chain with
   no block-start border or padding between), its last line likewise at its under side; to the edges of the line's
   containing block's `text-box-edge`. With `clamped`, a clamp point (CSS Overflow 4) is right after a line of the context, or after
   its last: what follows in the line-clamp container is suppressed and is no box's last line, so that line is the last one of every
   box it is in, up to that container. */
static void trims_of(const GLAY_InlineEnv * env, const GLAY_Box * x, bool clamped, Trim * out) {
  memset(out, 0, sizeof *out);
  for (int side = 0; side < 2; side++) {
    bool cut = clamped && side == 1;
    for (const GLAY_Box * a = x; a;) {
      const GLAY_Box * parent = glay_box_parent(a);
      if (!glay_box_anonymous(a)) {
        const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(a);
        bool start, end;
        glay__inline_read_trim(env, s, &start, &end);
        if (side == 0 ? start : end) {
          *(side == 0 ? &out->start : &out->end) = true;
          break;
        }
        if (!block_edge_zero(env, s, side == 0)) {
          break;
        }
        cut = cut && !glay__line_clamp_container(env->flow, s);
      }
      if (cut && parent) {
        a = parent;
        continue;
      }
      if (!parent || !(side == 0 ? glay__inline_first_trim_child(env, parent) == a : glay__inline_last_line_child(env, a))) {
        break;
      }
      a = parent;
    }
  }
  read_edge(env, (const GMARK_CSS_Computed_Style *)glay_box_style(x), &out->over, &out->under);
}

/* Whether a line of `x` next to a break, at its start or its `end`, is trimmed there: "whether trimming is applied per fragment ... is
   determined by box-decoration-break" (CSS Inline 3, 6.1), of the box that asks for it. Every box round the line goes on over
   the break, with no edge there unless it is cloned. `whole`: `x` itself does not, but begins after it, or ends before it.
   A multi-column container is not broken by its columns: what it asks for is "of every column" of it. With boxes that span them it
   is as in Firefox: of every column of its first row at the start and of its last at the end. CSS Inline 3 leaves that open (its issue 11363). */
static bool trims_at_break(const GLAY_InlineEnv * env, const GLAY_Box * x, bool end, bool whole) {
  for (const GLAY_Box * a = x; a; a = glay_box_parent(a)) {
    if (!glay_box_anonymous(a)) {
      const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(a);
      const bool cloned = glay__inline_style_cloned(env, s);
      bool at[2];
      glay__inline_read_trim(env, s, &at[0], &at[1]);
      if (at[end]) {
        return cloned && !whole; /* (of its own first and last line trims_of() knows) */
      }
      if ((cloned || whole) && !block_edge_zero(env, s, !end)) {
        return false;
      }
    }
    else if (glay_box_parent(a) && glay__multicol_flow(glay_box_parent(a)) == a) {
      bool at[2];
      glay__inline_read_trim(env, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(a)), &at[0], &at[1]);
      return at[end] && !(end ? env->before_spanner : env->after_spanner); /* (of a `whole` one trims_of() knows the same) */
    }
    if (!glay_box_parent(a) || !same_context_block(env, a)) {
      return false;
    }
    whole = whole && (end ? glay__inline_last_line_child(env, a) : glay__inline_first_trim_child(env, glay_box_parent(a)) == a);
  }
  return false;
}

bool glay__inline_trims_before_break(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return trims_at_break(env, box, true, false);
}

bool glay__inline_trims_after_break(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return trims_at_break(env, box, false, true);
}

Holder * glay__inline_holder_new(const GLAY_Allocator * a) {
  Holder * h = (Holder *)a->calloc_fn(a->ctx, 1, sizeof *h);
  if (h) {
    gcu_atomic_size_init(&h->refs, 1);
    h->a = a;
    h->store.a = a;
  }
  return h;
}

/* The decorating boxes of every span (glay__inline_run_decorations()): from the box its text is in up through the block
   containers it is in, each whose `text-decoration-line` is not `none` (CSS Text Decoration 4, 2.1: a decoration
   propagates to all in-flow children and through inline boxes), to the nearest atomic inline, whose ancestors' do not
   reach its content. An anonymous box shares its parent's style and a text run's box its element's, which are counted
   at their own boxes. On the first formatted line its ::first-line, where that decorates, is one, inside the innermost block
   (glay__inline_first_line_of()). */
static GLAY_Result deco_add(const GLAY_Allocator * a, Holder * h, size_t * total, size_t * cap, GLAY_InlineDecoration d,
    GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (*total == *cap) {
    h->decos = (GLAY_InlineDecoration *)glay__inline_grow(a, h->decos, cap, *total + 1, sizeof *h->decos, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  h->decos[(*total)++] = d;
  return GLAY_OK;
}

/* Whether no box round `k` decorates what is in it (CSS Text Decoration 4, 2.1: decorations "are not propagated to floating and absolutely
   positioned descendants", nor to an outside ::marker, which is out of flow as they are, CSS Lists 3, 3.5; for a `table` in quirks mode the
   Quirks Mode Standard, 3.11, as in Firefox and not in Chromium). */
static bool decorations_end(const GLAY_InlineEnv * env, const GLAY_Box * k) {
  return glay__inline_atomic(env, k) || glay__box_out_of_flow(k) || glay__inline_outside_marker(env, k) || (glay__box_html(k)->table && !glay_box_anonymous(k));
}

/* What a decoration reaches `box` from: the inline box that a block-level box broke, else the box it is in: a decoration of an inline box is
   "propagated to any in-flow block-level boxes that split the inline" (CSS 2 16.3.1; CSS Text Decoration 4, 2.1). */
static const GLAY_Box * decorated_from(const GLAY_Box * box) {
  const GLAY_Box * split = glay__box_split_in(box);
  return split ? split : glay_box_parent(box);
}

/* The nearest of `box` and the boxes round it that decorates what is in it; NULL for none. Each box the walk passes keeps
   the answer, so that asking from every text of a deep page walks it once. */
static const GLAY_Box * decorating(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * x, * found = NULL;
  const uint64_t epoch = glay__box_epoch(box);
  for (x = box; x; x = decorated_from(x)) {
    const GLAY_AncestorMemo * m = glay__box_memo(x);
    if (m->decorated_epoch == epoch) {
      found = m->decorated;
      break;
    }
    if (!glay_box_anonymous(x) && !glay__inline_text(env, x) && glay__inline_decorates(env, (const GMARK_CSS_Computed_Style *)glay_box_style(x))) {
      found = x;
      break;
    }
    if (decorations_end(env, x)) {
      x = decorated_from(x);
      break;
    }
  }
  for (const GLAY_Box * y = box; y && y != x; y = decorated_from(y)) {
    GLAY_AncestorMemo * m = glay__box_memo(y);
    m->decorated_epoch = epoch;
    m->decorated = found;
  }
  return found;
}

/* Whether `k` is one of the boxes from `from` up to `block`, without it. */
static bool in_block(const GLAY_Box * k, const GLAY_Box * from, const GLAY_Box * block) {
  for (const GLAY_Box * x = from; x && x != block; x = glay_box_parent(x)) {
    if (x == k) {
      return true;
    }
  }
  return false;
}

static GLAY_Result decorations_make(Para * p, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  const GLAY_Allocator * a = b->a;
  const bool each = b->first && b->first->decorates;
  size_t total = 0, cap = 0;
  if (!(h->deco_start = (size_t *)a->calloc_fn(a->ctx, b->count + 2, sizeof *h->deco_start))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory recording decorations", NULL);
  }
  h->deco_spans = b->count;
  for (size_t i = 0; i < b->count; i++) {
    const GLAY_Box * k = b->info[i].box;
    h->deco_start[i] = total;
    const GLAY_Box * block = k;
    if (k && !b->info[i].own) {
      k = glay_box_parent(k);
    }
    while (block && glay__inline_level(b->env, block) && !(block != b->info[i].box && glay__inline_atomic(b->env, block))) {
      block = glay_box_parent(block);
    }
    /* A ::first-line that decorates is met at a box of its own, so there every box is looked at. */
    for (; k && (each || (k = decorating(b->env, k)) != NULL); k = decorated_from(k)) {
      const GMARK_CSS_Computed_Style * ks = (const GMARK_CSS_Computed_Style *)glay_box_style(k);
      GLAY_InlineDecoration d;
      if (b->first && b->first->decorates && k == b->first->inner) {
        GLAY_Result r;
        d.box = b->first->of;
        d.style = b->first->style;
        d.first_line = true;
        d.font_box = NULL;
        d.underline_right = glay__underline_right(glay__inline_lang(b->env, d.box));
        if ((r = deco_add(a, h, &total, &cap, d, error)) != GLAY_OK) {
          return r;
        }
      }
      /* (A table's grid has the style of its wrapper, which its captions are in too.) */
      if (!glay_box_anonymous(k) && glay__box_table(k)->part != GLAY_TABLE_BOX_GRID && !glay__inline_text(b->env, k) && glay__inline_decorates(b->env, ks)) {
        GLAY_Result r;
        d.box = k;
        d.style = ks;
        d.first_line = false;
        d.font_box = in_block(k, b->info[i].box, block) ? k : block;
        d.underline_right = glay__underline_right(glay__inline_lang(b->env, k));
        if ((r = deco_add(a, h, &total, &cap, d, error)) != GLAY_OK) {
          return r;
        }
      }
      if (decorations_end(b->env, k)) {
        break;
      }
    }
  }
  h->deco_start[b->count] = total;
  return GLAY_OK;
}

/* ---- line breaks inside SA runs ---- */

/* The segmenter's allocator: the context's, noting a failure (glay__inline_env::sa_failed). */
static void * sa_malloc(void * ctx, size_t size) {
  GLAY_InlineEnv * env = (GLAY_InlineEnv *)ctx;
  void * p = env->a->malloc_fn(env->a->ctx, size);
  env->sa_failed = env->sa_failed || !p;
  return p;
}

static void * sa_calloc(void * ctx, size_t n, size_t size) {
  GLAY_InlineEnv * env = (GLAY_InlineEnv *)ctx;
  void * p = env->a->calloc_fn(env->a->ctx, n, size);
  env->sa_failed = env->sa_failed || !p;
  return p;
}

static void * sa_realloc(void * ctx, void * old, size_t size) {
  GLAY_InlineEnv * env = (GLAY_InlineEnv *)ctx;
  void * p = env->a->realloc_fn(env->a->ctx, old, size);
  env->sa_failed = env->sa_failed || !p;
  return p;
}

static void sa_free(void * ctx, void * p) {
  GLAY_InlineEnv * env = (GLAY_InlineEnv *)ctx;
  env->a->free_fn(env->a->ctx, p);
}

/* Whether `text` holds a character of line breaking class SA (UAX #14: Thai, Lao, Khmer, Myanmar and the other scripts
   whose words only a dictionary finds). */
static bool holds_sa(const char * text, size_t length) {
  for (size_t i = 0; i < length;) {
    uint32_t cp = 0;
    size_t n = guni_utf8_decode(text + i, length - i, &cp, NULL);
    if ((unsigned char)text[i] >= 0xE0 && guni_line_break(cp) == GUNI_LB_SA) {
      return true;
    }
    i += n ? n : 1;
  }
  return false;
}

/* Whether `face` draws `cp` in the presentation asked: with color glyphs for emoji, without for text. */
static bool presents(const GFNT_Face * face, uint32_t cp, bool emoji) {
  uint32_t g = 0;
  bool color = gfnt_face_has_color_layers(face) || gfnt_face_has_svg(face) || gfnt_face_has_table(face, GFNT_TAG('C', 'B', 'D', 'T')) ||
               gfnt_face_has_table(face, GFNT_TAG('s', 'b', 'i', 'x'));
  return color == emoji && gfnt_face_glyph_for_codepoint(face, cp, &g, NULL) == GFNT_OK && g != 0;
}

/* layout-inline's question for a face in a presentation (CSS Fonts 4, `font-variant-emoji`: fallback "must take the
   presentation preference of these 'appended' variation selectors into account"): the table's own answer, else for an
   emoji presentation the faces of the generic family `emoji`, else the fallback provider's face where it is of that
   presentation. NULL leaves layout-inline's choice by character alone. A failure to ask is kept for glay__inline_paragraph_make(). */
static const GFNT_Face * presentation_face(void * ctx, uint32_t cp, GFNT_Tag script, GFNT_Tag language, const GFNT_Face * primary,
    GLAYINLINE_Presentation presentation) {
  GLAY_InlineEnv * env = (GLAY_InlineEnv *)ctx;
  bool emoji = presentation == GLAYINLINE_PRESENTATION_EMOJI;
  const GFNT_Face * f;
  if (env->fonts.presentation) {
    f = env->fonts.presentation(env->fonts.user, cp, script, language, primary, emoji);
    if (f && presents(f, cp, emoji)) {
      return f;
    }
  }
  else if (emoji) {
    const GLAY_FontEntry * e = NULL;
    GLAY_Error error;
    GLAY_Result r;
    memset(&error, 0, sizeof error);
    if ((r = glay__font_cache_generic(&env->fonts_cache, "emoji", &e, &error)) != GLAY_OK) {
      env->presentation_failed = r;
      return NULL;
    }
    for (size_t i = 0; e && i < e->match.count; i++) {
      if (presents(e->match.faces[i], cp, emoji)) {
        return e->match.faces[i];
      }
    }
  }
  f = env->fonts.provider.font_for ? env->fonts.provider.font_for(env->fonts.provider.ctx, cp, script, language, primary) : NULL;
  return f && presents(f, cp, emoji) ? f : NULL;
}

/* The break provider a paragraph of `text` is made with (CSS Text 3, 5.1: the UA breaks such text by words, which needs
   a dictionary): the caller's, or the context's own segmenter, made the first time a paragraph holds an SA character and
   given to every paragraph from then on. Zeroed: no SA character has been seen, so none is needed. */
static GLAY_Result sa_provider(GLAY_InlineEnv * env, const char * text, size_t length, GUNI_BreakProvider * out,
    GLAY_Error * error) {
  memset(out, 0, sizeof *out);
  if (env->sa_given) {
    out->ctx = env->sa_given_user;
    out->sa_break_at = env->sa_given;
    return GLAY_OK;
  }
  if (!env->sa_dict && holds_sa(text, length)) {
    env->sa_alloc.ctx = env;
    env->sa_alloc.malloc_fn = sa_malloc;
    env->sa_alloc.calloc_fn = sa_calloc;
    env->sa_alloc.realloc_fn = sa_realloc;
    env->sa_alloc.free_fn = sa_free;
    if (!(env->sa_dict = guni_sa_dictionary_create(&env->sa_alloc))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making the word-list segmenter for Thai, Lao, Khmer and Myanmar text", NULL);
    }
    env->sa_made++;
  }
  if (env->sa_dict) {
    *out = guni_sa_dictionary_provider(env->sa_dict);
  }
  return GLAY_OK;
}

/* The emphasis marks of the paragraph (CSS Text Decoration 4, 3): an annotation over each span of text whose
   `text-emphasis-style` is not `none`, its marks at half the span's font size (3.1: "the font size of emphasis marks is
   50% of the font size of the text they emphasize"), in the span's faces. The objects (atomic inlines, markers, initial
   letters, empty inline boxes) take none: an atomic inline is not text, and the others have no characters. */
static GLAY_Result emphasis_make(Para * p, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAYINLINE_Annotation * out = NULL, one;
  size_t n = 0;
  for (size_t pass = 0; pass < 2; pass++) {
    n = 0;
    for (size_t i = 0; i < b->count; i++) {
      const GLAYINLINE_TextStyle * ts = &h->spans[i].style;
      /* (Marks at half a size of zero draw nothing and take no room; layout-inline takes no such annotation.) */
      if (ts->inline_object || ts->size <= 0 || b->info[i].end == b->info[i].start || b->info[i].brk ||
          !glay__text_emphasis(&b->env->t, b->info[i].style, &one)) {
        continue;
      }
      if (out) {
        one.base_start = b->info[i].start;
        one.base_end = b->info[i].end;
        one.style = *ts;
        one.style.size = ts->size / 2;
        one.style.letter_spacing = 0;
        one.style.word_spacing = 0;
        one.style.line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
        one.style.line_height.value = 0;
        one.style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
        one.style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
        one.style.baseline_shift_value = 0;
        out[n] = one;
      }
      n++;
    }
    if (!n) {
      return GLAY_OK;
    }
    if (!out && !(out = (GLAYINLINE_Annotation *)glay__text_store_alloc(&h->store, n * sizeof *out))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's emphasis marks", NULL);
    }
  }
  p->po.annotations = out;
  p->po.annotation_count = n;
  return GLAY_OK;
}

/* The paragraph's inline boxes as layout-inline's tree (GLAYINLINE_ParagraphOptions::boxes): each element's inline box
   over the bytes of its spans, its parent the nearest box it is in, set in its own style (its strut, CSS 2 §10.8.1,
   which counts on every line holding some of its content), shifted by its own vertical-align from its parent's baseline
   (CSS Inline 3, 4), which its content's spans do not carry, and with its inline-axis margin, border and padding at
   each end it is drawn at (CSS 2 §10.3.1; CSS Break 3, 5.4: `clone` draws both on every line). Not one: an initial letter, whose object is in its line with
   no height (CSS Inline 3, 7.4) and its text laid out on its own. A box of forced breaks alone is an object as long as
   its edges (glay__inline_leave()), and its box has none of its own. */
/* Whether inline box `e` is one of layout-inline's boxes (GLAYINLINE_InlineBox): all but an initial letter, which is
   laid out on its own. Under the line height quirks a box the line height calculation quirk sets aside is one too, its
   strut not counted (box_fill()), so that its shift, its `unicode-bidi`, its white space and the metrics its children
   are aligned against (CSS Inline 3, 4: `text-top`, `middle` and the rest name the parent's) are its own, as in
   no-quirks mode. */
static bool in_tree(const GLAY_InlineEnv * env, const Elem * e) {
  (void)env;
  return !e->initial;
}

/* A style in an initial letter's own paragraph (Build::letter_size): at the letter's used size, its line height not
   used (CSS Inline 3, 7.2), and none set off its baseline. That size is the one its glyphs are to have, so `font-size-adjust`
   does not change it again. Any other paragraph's is as it is. */
static void letter_sized(const Para * p, GLAYINLINE_TextStyle * ts) {
  if (p->b.letter_size > 0) {
    ts->size = glay__letter_set_size(p->b.letter_size);
    glay__text_size_adjust(NULL, &ts->size_adjust);
    ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
    ts->line_height.value = 0;
  }
}


/* What of `white-space-trim` is at an element's start, and what at its end: a part of it has only its own end's. */
#define TRIM_AT_START ((unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_BEFORE | (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER_START)
#define TRIM_AT_END ((unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER | (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER_END)

/* The line breaking and white space controls of Elem `e`'s box `x` (CSS Text 4: `wrap-inside`, which holds in every part of
   it, and `wrap-before`, `wrap-after` and `white-space-trim`, at the ends of the element this part has). */
static void box_controls(const GLAY_InlineEnv * env, const Elem * e, GLAYINLINE_InlineBox * x) {
  unsigned trim = trim_bits(env, e->style);
  x->wrap_inside = glay__is_keyword(glay__inline_get(e->style, env->t.wrap_inside), "avoid") ? GLAYINLINE_WRAP_INSIDE_AVOID : GLAYINLINE_WRAP_INSIDE_AUTO;
  x->wrap_before = e->first_piece ? glay__inline_wrap_break(e->style, env->t.wrap_before) : GLAYINLINE_WRAP_BREAK_AUTO;
  x->wrap_after = e->last_piece ? glay__inline_wrap_break(e->style, env->t.wrap_after) : GLAYINLINE_WRAP_BREAK_AUTO;
  x->white_space_trim = trim & ((e->first_piece ? TRIM_AT_START : 0u) | (e->last_piece ? TRIM_AT_END : 0u));
}

/* Elem `e`'s inline box for layout-inline, `x`, but for its parent and range. */
static GLAY_Result box_fill(Para * p, const Elem * e, GLAYINLINE_InlineBox * x, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  GLAY_Result r;
  {
    /* Its own direction names the sides its edges are on (CSS 2 §8.6). */
    GMARK_CSS_Flow f = gmark_css_computed_flow(e->style);
    x->direction = gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  }
  if ((r = glay__inline_text_style(env, e->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = glay__inline_text_props(env, e->style, glay__inline_lang(env, e->box), &x->style, &p->h->store, error)) != GLAY_OK) {
    return r;
  }
  letter_sized(p, &x->style);
  glay__inline_line_fit(env, e->style, &x->style.line_fit_over, &x->style.line_fit_under);
  /* Its `unicode-bidi`, in its used direction, round all its content (CSS Writing Modes 4, 2.2): nested in its parent
     box's, and opened again after a paragraph break inside it, by layout-inline. */
  if ((x->style.unicode_bidi = glay__inline_ruby_bidi(env, e->style, b->bidi)) != GLAYINLINE_UNICODE_BIDI_NORMAL) {
    x->style.direction = glay__inline_span_direction(e->style);
  }
  if (glay__inline_shift_moves(&e->shift)) {
    glay__inline_shift_to(e, glay__inline_parent_size(b, e), &x->style.alignment, &x->style.baseline_shift, &x->style.baseline_shift_value, clamped);
  }
  /* The line height calculation quirk (the Quirks Mode Standard §3.3; design.md §12, "The line height quirks"): a box
     with no inline-axis border or padding (its margins are not among the text's conditions) acts "as if the box had a
     'line-height' of zero" for the line height calculation on a line where it holds no text, read as contributing
     nothing: its strut is not counted (layout-inline's `no_strut`), while its style still places it and what it holds
     (its shift, and the metrics its children are aligned against). On a line where it holds text of its own that text
     is set in its style, so the text counts all the strut would. */
  x->no_strut = !e->initial && glay__inline_quirk_applies(env, e->style);
  /* Empty and where a line is broken, it is on the next line for what is positioned in it, as both browsers have it. */
  x->holds_positioned = e->holds;
  /* Its margin, border and padding over and under, which `line-fit-edge` other than `leading` counts in its layout bounds
     and a ruby on it stands outside (CSS Inline 3, 4.1; CSS Ruby 1, "Block-axis Interlinear Layout"). */
  {
    bool start_over = glay__inline_over_at_block_start(b->flow);
    x->margin_over = start_over ? e->mbs : e->mbe;
    x->margin_under = start_over ? e->mbe : e->mbs;
    x->edge_over = x->margin_over + (start_over ? e->block_before : e->block_after);
    x->edge_under = x->margin_under + (start_over ? e->block_after : e->block_before);
  }
  box_controls(env, e, x);
  glay__inline_box_trim(env, e->style, b->flow, x);
  x->edge_start = e->start_on ? e->ms + e->bps : 0;
  x->edge_end = e->end_on ? e->me + e->bpe : 0;
  x->edge_start_cancels = e->start_on && x->edge_start == 0 && e->ms != 0;
  x->edge_end_cancels = e->end_on && x->edge_end == 0 && e->me != 0;
  x->clone = e->cloned;
  return GLAY_OK;
}

/* Where an Elem is against the block overflow ellipsis's span `m`: before it, around it, or after it. */
typedef enum MarkSide { MARK_BEFORE, MARK_AROUND, MARK_AFTER } MarkSide;

static MarkSide mark_side(const Build * b, const Elem * e, size_t m) {
  if (m == SIZE_MAX) {
    return MARK_BEFORE;
  }
  if (e->empty) {
    return e->at <= b->info[m].start ? MARK_BEFORE : MARK_AFTER;
  }
  return e->last < m ? MARK_BEFORE : e->first > m ? MARK_AFTER : MARK_AROUND;
}

/* Where Contents `c` is against the block overflow ellipsis's span `m`, as mark_side() for an Elem (one with a box of its
   own has spans). */
static MarkSide contents_side(const Contents * c, size_t m) {
  return m == SIZE_MAX || c->end - 1 < m ? MARK_BEFORE : c->first > m ? MARK_AFTER : MARK_AROUND;
}

/* The nearest Contents at or above `c` inside its Elem that is a box of its own (boxes_make()); SIZE_MAX none. */
static size_t contents_box(const Build * b, size_t c) {
  while (c != SIZE_MAX && !b->contents[c].own) {
    c = b->contents[c].parent;
  }
  return c;
}

/* Whether a `display: contents` element is a box of layout-inline's of its own (Contents): it has content, and its white
   space or the text rules a box takes (glay__text_rules()) are other than what it is in, the nearest such element's
   around it inside the same box or that box's (the root inline box's, its block container's); or it is directly in the
   root inline box under the line height quirks, whose strut layout-inline does not count, so that its text has a box
   whose layout bounds it takes (GLAYINLINE_TextStyle::box_bounds). */
static void contents_own(Para * p) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  for (size_t i = 0; i < b->ccount; i++) {
    Contents * c = &b->contents[i];
    size_t up = contents_box(b, c->parent);
    const GMARK_CSS_Computed_Style * outer = up != SIZE_MAX ? b->contents[up].style
                                             : c->owner == SIZE_MAX ? b->root_style
                                                                    : b->elems[c->owner].style;
    WhiteSpace w;
    GLAYINLINE_TextRules mine, theirs;
    if (up != SIZE_MAX) {
      w = b->contents[up].ws;
    }
    else if (!glay__inline_taken(glay__inline_read_white_space(env, outer, &w))) {
      continue; /* refused where it is set */
    }
    if (c->end <= c->first) {
      c->own = false;
      continue;
    }
    c->own = c->known && (c->ws.collapse != w.collapse || c->ws.no_wrap != w.no_wrap);
    if (c->style) {
      glay__text_rules(&env->t, c->style, glay__inline_tab_strut(p), &mine);
      glay__text_rules(&env->t, outer, glay__inline_tab_strut(p), &theirs);
      c->own = c->own || !glay__text_rules_equal(&mine, &theirs);
    }
    c->own = c->own || (env->line_quirks && up == SIZE_MAX && c->owner == SIZE_MAX);
  }
}

/* Where anonymous box `k` is against the block overflow ellipsis's span `m`, as mark_side(). */
static MarkSide anon_side(const AnonBox * k, size_t m) {
  if (m == SIZE_MAX) {
    return MARK_BEFORE;
  }
  return k->se <= m ? MARK_BEFORE : k->sf > m ? MARK_AFTER : MARK_AROUND;
}

/* Whether pass `pass` of boxes_make() makes a piece of a box on side `side` of the ellipsis. */
static bool pass_takes(int pass, MarkSide side) {
  return pass == 0 ? side != MARK_AFTER : pass == 1 ? side == MARK_AROUND : side == MARK_AFTER;
}

/* The index + 1 of the piece of a box made in pass `pass` that what follows in it is in (0: the root inline box). */
static size_t piece_of(int pass, size_t tree, size_t tree2) {
  return pass > 0 && tree2 ? tree2 : tree;
}

/* The tree index + 1 of the nearest of layout-inline's boxes that what is directly in Elem `up` and inside its
   Contents `in` (SIZE_MAX none) is in, in pass `pass`: the nearest Contents that is a box of its own, else the nearest
   Elem that is one of layout-inline's (0: the root inline box). */
static size_t elem_piece(const Build * b, size_t up, size_t in, int pass) {
  in = contents_box(b, in);
  if (in != SIZE_MAX) {
    return piece_of(pass, b->contents[in].tree, b->contents[in].tree2);
  }
  while (up != SIZE_MAX && !b->elems[up].tree) {
    in = contents_box(b, b->elems[up].in);
    if (in != SIZE_MAX) {
      return piece_of(pass, b->contents[in].tree, b->contents[in].tree2);
    }
    up = b->elems[up].parent;
  }
  return up == SIZE_MAX ? 0 : piece_of(pass, b->elems[up].tree, b->elems[up].tree2);
}

/* Whether Elem `x` is Elem `top` or inside it. */
static bool elem_within(const Build * b, size_t x, size_t top) {
  for (; x != SIZE_MAX; x = b->elems[x].parent) {
    if (x == top) {
      return true;
    }
  }
  return false;
}

/* Whether Elem `i` is around anonymous box `k`: the Elem its outermost anonymous ancestor is in is `i` or in it. */
static bool elem_around(const Build * b, size_t i, const AnonBox * k) {
  while (k->parent_anon != SIZE_MAX) {
    k = &b->anon[k->parent_anon];
  }
  return k->parent_elem != SIZE_MAX && elem_within(b, k->parent_elem, i);
}

/* Whether anonymous box `a` was made in the content of `display: contents` element `g` (of Build::contents), so that
   `g`'s box goes round it even where both hold the same spans. */
static bool made_in(const Build * b, const AnonBox * a, size_t g) {
  size_t c = a->in;
  while (c != SIZE_MAX && c != g) {
    c = b->contents[c].parent;
  }
  return c != SIZE_MAX;
}

/* The parent, in pass `pass`, of a box whose parent would otherwise be `parent` (a tree index + 1) and whose spans are
   `sf` to `se` (`sf` == `se`: empty there): the innermost anonymous ruby box already made in that parent that holds
   those spans. A `display: contents` element's box goes inside an anonymous box that holds all it does (and its text
   is then treated as its own white space says: anon_emit()). */
static size_t anon_holder(const Build * b, size_t parent, size_t sf, size_t se, size_t contents, int pass) {
  size_t from = 0;
  for (size_t to = b->anon_count; from < to;) { /* the first that one round `sf` can be */
    size_t mid = from + (to - from) / 2;
    if (b->anon[mid].furthest <= sf) {
      from = mid + 1;
    }
    else {
      to = mid;
    }
  }
  for (size_t k = from; k < b->anon_count && b->anon[k].least <= sf; k++) {
    const AnonBox * a = &b->anon[k];
    size_t piece = piece_of(pass, a->tree, a->tree2);
    if (piece && piece != parent && a->parent_box == parent && a->sf <= sf && (sf == se ? sf < a->se : se <= a->se) &&
        (contents == SIZE_MAX || !made_in(b, a, contents))) {
      parent = piece;
    }
  }
  return parent;
}

/* Anonymous box `k`'s piece for pass `pass` (boxes_make()), `mbe` the end of the ellipsis's box. */
static GLAY_Result anon_emit(Para * p, size_t k, int pass, size_t m, size_t mbe, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  AnonBox * a = &b->anon[k];
  GLAYINLINE_InlineBox * x = &h->boxes[h->box_count];
  MarkSide side = anon_side(a, m);
  bool second = pass > 0 && side == MARK_AROUND;
  GMARK_CSS_Flow f = gmark_css_computed_flow(a->style);
  GLAY_Result r;
  x->parent = a->parent_anon != SIZE_MAX
                  ? piece_of(pass, b->anon[a->parent_anon].tree, b->anon[a->parent_anon].tree2)
                  : elem_piece(b, a->parent_elem, a->in, pass);
  /* Inside the innermost `display: contents` element's box made in that parent that holds more than it. */
  for (size_t g = 0; g < b->ccount; g++) {
    const Contents * c = &b->contents[g];
    size_t piece = piece_of(pass, c->tree, c->tree2);
    if (piece && piece != x->parent && c->parent_box == x->parent && c->first <= a->sf && a->se <= c->end &&
        (c->first < a->sf || a->se < c->end)) {
      x->parent = piece;
    }
  }
  a->parent_box = x->parent;
  glay__inline_spans_text(b, a->sf, a->se, &x->start, &x->end);
  if ((r = glay__inline_text_style(b->env, a->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = glay__inline_text_props(b->env, a->style, glay__inline_lang(b->env, b->root_box), &x->style, &h->store, error)) != GLAY_OK) {
    return r;
  }
  letter_sized(p, &x->style);
  glay__inline_line_fit(b->env, a->style, &x->style.line_fit_over, &x->style.line_fit_under);
  x->direction = gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  x->white_space_trim = a->trim;
  /* Isolated, in its own direction (CSS Ruby 1, 3.5: isolation is forced on every internal ruby box and the ruby
     container, an anonymous one's `unicode-bidi` being the initial `normal`); on its parent's baseline; no strut of
     its own, its parent's being the same; and no white space of its own (glay__inline_paragraph_make()): what it holds is
     treated as its own element says, and a line breaks between two characters as their nearest common ancestor
     element's text-wrap-mode allows (CSS Text 4, #white-space-wrapping), which an anonymous box is not. */
  x->style.unicode_bidi = b->bidi && !a->trim ? GLAYINLINE_UNICODE_BIDI_ISOLATE : GLAYINLINE_UNICODE_BIDI_NORMAL; /* (glay__inline_ruby_bidi()) */
  x->style.direction = b->bidi && !a->trim ? glay__inline_span_direction(a->style) : GLAYINLINE_SPAN_DIRECTION_PARAGRAPH;
  x->style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  x->style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  x->style.baseline_shift_value = 0;
  x->no_strut = true;
  if (a->first_line) {
    /* A box like any other: it has a strut, is aligned in the root inline box, and isolates nothing. */
    Elem e;
    memset(&e, 0, sizeof e);
    e.style = a->style;
    if ((r = glay__inline_fonts_in(b, a->style, &e.font, error)) != GLAY_OK) {
      return r;
    }
    glay__inline_read_size(b->env, a->style, &e.size, clamped);
    e.line_height = e.font ? glay__inline_used_line_height(b->env, a->style, e.font, e.size, clamped) : 0;
    glay__inline_read_shift(b->env, a->style, &e.shift);
    glay__inline_shift_to(&e, b->root_size, &x->style.alignment, &x->style.baseline_shift, &x->style.baseline_shift_value, clamped);
    x->style.unicode_bidi = GLAYINLINE_UNICODE_BIDI_NORMAL;
    x->style.direction = GLAYINLINE_SPAN_DIRECTION_PARAGRAPH;
    x->no_strut = false;
  }
  if (pass > 0 && m != SIZE_MAX) {
    x->start = x->start > mbe ? x->start : mbe;
    x->end = x->end > mbe ? x->end : mbe;
  }
  if (side == MARK_AROUND && !second) {
    x->end = b->info[m].start;
  }
  b->tree_elem[h->box_count] = SIZE_MAX;
  b->tree_contents[h->box_count] = SIZE_MAX;
  b->tree_style[h->box_count] = NULL;
  *(second ? &a->tree2 : &a->tree) = ++h->box_count;
  return GLAY_OK;
}

/* Contents `g`'s box for pass `pass` (boxes_make()). */
static void contents_emit(Para * p, size_t g, int pass, size_t m, size_t mbe) {
  Build * b = &p->b;
  Holder * h = p->h;
  Contents * c = &b->contents[g];
  GLAYINLINE_InlineBox * x = &h->boxes[h->box_count];
  bool second = pass > 0 && contents_side(c, m) == MARK_AROUND;
  x->parent = c->parent_box = anon_holder(b, elem_piece(b, c->owner, c->parent, pass), c->first, c->end, g, pass);
  glay__inline_spans_text(b, c->first, c->end, &x->start, &x->end);
  x->no_strut = true;
  if (pass > 0 && m != SIZE_MAX) {
    x->start = x->start > mbe ? x->start : mbe;
    x->end = x->end > mbe ? x->end : mbe;
  }
  if (contents_side(c, m) == MARK_AROUND && !second) {
    x->end = b->info[m].start;
  }
  b->tree_elem[h->box_count] = SIZE_MAX;
  b->tree_contents[h->box_count] = g;
  b->tree_style[h->box_count] = NULL;
  *(second ? &c->tree2 : &c->tree) = ++h->box_count;
}

/* Whether anonymous box `a` is one that pass `pass` makes a piece of and has not yet. */
static bool anon_due(const AnonBox * a, int pass, size_t m) {
  return pass_takes(pass, anon_side(a, m)) && !(pass == 1 ? a->tree2 : a->tree);
}

/* Whether anonymous box `a`, which begins at the span Elem `i` does, goes before it: not where the Elem is around it, nor
   where the Elem is an empty one that began before it. */
static bool anon_first(const Build * b, size_t i, const AnonBox * a) {
  return !elem_around(b, i, a) && !(b->elems[i].empty && i < a->elems);
}

/* The anonymous boxes and `display: contents` elements' boxes of pass `pass` not yet made that go before Elem `i`
   (SIZE_MAX: all that are left): anonymous boxes that begin before it, or where it begins and first (anon_first()), and
   Contents begun before it; each in the order they begin, and of two that begin together the one that holds the
   other first (a Contents with the same spans as an anonymous box inside it, unless the box was made in its content). `g` and `from` are how far the pass is:
   every Contents and every anonymous box before them is made or not one of the pass's. */
static GLAY_Result loose_flush(Para * p, size_t i, int pass, size_t * g, size_t * from, size_t m, size_t mbe,
    bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  const Elem * e = i != SIZE_MAX ? &b->elems[i] : NULL;
  size_t k;
  GLAY_Result r;
  while (*from < b->anon_count && !anon_due(&b->anon[*from], pass, m)) {
    ++*from;
  }
  k = *from;
  for (;;) {
    const AnonBox * a = NULL;
    const Contents * c = NULL;
    for (; k < b->anon_count; k++) {
      a = &b->anon[k];
      if (e && a->least > e->first) {
        k = b->anon_count; /* none from here on begins by then */
        break;
      }
      if (anon_due(a, pass, m) && (!e || a->sf < e->first || (a->sf == e->first && anon_first(b, i, a)))) {
        break;
      }
    }
    a = k < b->anon_count ? &b->anon[k] : NULL;
    for (; *g < b->ccount && (!e || b->contents[*g].efirst <= i); ++*g) {
      c = &b->contents[*g];
      if (c->own && pass_takes(pass, contents_side(c, m))) {
        break;
      }
    }
    c = *g < b->ccount && (!e || b->contents[*g].efirst <= i) ? &b->contents[*g] : NULL;
    if (!a && !c) {
      return GLAY_OK;
    }
    if (c && (!a || c->first < a->sf || (c->first == a->sf && (c->end > a->se || made_in(b, a, (size_t)(c - b->contents)))))) {
      contents_emit(p, (*g)++, pass, m, mbe);
    }
    else if ((r = anon_emit(p, k++, pass, m, mbe, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
}

/* layout-inline's inline boxes (Build::tree_elem), in document order, a parent before its children. The block overflow
   ellipsis's span is a box of its own, a child of the root inline box, in its own style (Mark); a box it is inserted
   inside is two pieces, the one before it without its end edge and the one after without its start edge (as a box
   broken across lines is, a cloned one keeping both), and the ellipsis's box goes between the boxes before it and
   the pieces after it. The ellipsis's box also takes in the collapsible white space and the forced break after it
   that ended the content kept on its line (Mark::spaces), so that they end the line as they would have (CSS Overflow 4:
   "applying ... [[css-text-4#white-space-phase-2]] before insertion"; the ellipsis displaces content only as
   necessary) and are not at the start of the next; whatever box they are in begins, or is empty, after them. Their
   text keeps its own style. A `display: contents` element that is a box of its own (Contents, contents_own()) goes
   before the first Elem in it, round its spans, a child of the box it is in (Build::tree_contents); its style is
   glay__inline_paragraph_make()'s, once the box it is in has its own. The anonymous ruby boxes (AnonBox) go among them where they
   begin, a box inside one being its child. */
static GLAY_Result boxes_make(Para * p, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAY_InlineEnv * env = b->env;
  size_t n = 0, m = b->mark_span, mbe = 0;
  GLAY_Result r;
  contents_own(p);
  /* (The text is the holder's by now: glay__inline_paragraph_make().) */
  b->bidi = bidi_text(h->text, h->text_length) || rtl_style(b->root_style);
  for (size_t i = 0; i < b->ecount; i++) {
    Elem * e = &b->elems[i];
    b->bidi = b->bidi || rtl_style(e->style);
    e->tree = e->tree2 = 0;
    n += in_tree(env, e) ? 1 + (mark_side(b, e, m) == MARK_AROUND) : 0;
  }
  for (size_t i = 0; i < b->ccount; i++) {
    Contents * c = &b->contents[i];
    c->tree = c->tree2 = 0;
    n += c->own ? 1 + (contents_side(c, m) == MARK_AROUND) : 0;
  }
  for (size_t k = 0; k < b->anon_count; k++) {
    AnonBox * a = &b->anon[k];
    a->tree = a->tree2 = 0;
    a->furthest = k && b->anon[k - 1].furthest > a->se ? b->anon[k - 1].furthest : a->se;
    n += 1 + (anon_side(a, m) == MARK_AROUND);
  }
  for (size_t k = b->anon_count, least = SIZE_MAX; k-- > 0;) {
    b->anon[k].least = least = b->anon[k].sf < least ? b->anon[k].sf : least;
  }
  n += m != SIZE_MAX;
  if (!n) {
    return GLAY_OK;
  }
  if (!(h->boxes = (GLAYINLINE_InlineBox *)b->a->calloc_fn(b->a->ctx, n, sizeof *h->boxes)) ||
      !(h->box_of = (const GLAY_Box **)b->a->calloc_fn(b->a->ctx, n, sizeof *h->box_of)) ||
      !(b->tree_elem = (size_t *)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_elem)) ||
      !(b->tree_contents = (size_t *)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_contents)) ||
      !(b->tree_style = (const GMARK_CSS_Computed_Style **)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_style))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph's inline boxes", NULL);
  }
  /* 0: the boxes before the ellipsis and the first pieces of those around it; 1: the ellipsis's box and the second
     pieces; 2: the boxes after it. */
  for (int pass = 0; pass < 3; pass++) {
    size_t g = 0, from = 0;
    if (pass == 1 && m != SIZE_MAX) {
      GLAYINLINE_InlineBox * x = &h->boxes[h->box_count];
      GMARK_CSS_Flow f = gmark_css_computed_flow(b->mark->style);
      x->parent = 0;
      x->start = b->info[m].start;
      x->end = mbe = b->info[m].end + b->mark->spaces;
      b->mark_end = mbe; /* kept: `mark` is its maker's, which may be gone when the boxes are asked about */
      x->direction = gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
      x->style = h->spans[m].style;
      b->tree_elem[h->box_count] = SIZE_MAX;
      b->tree_contents[h->box_count] = SIZE_MAX;
      b->tree_style[h->box_count] = b->mark->style;
      b->mark_box = h->box_count++;
    }
    for (size_t i = 0; i < b->ecount; i++) {
      Elem * e = &b->elems[i];
      MarkSide side = mark_side(b, e, m);
      GLAYINLINE_InlineBox * x;
      bool second = pass > 0 && side == MARK_AROUND;
      if ((r = loose_flush(p, i, pass, &g, &from, m, mbe, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!in_tree(env, e) || !pass_takes(pass, side)) {
        continue;
      }
      x = &h->boxes[h->box_count];
      x->parent = anon_holder(b, elem_piece(b, e->parent, e->in, pass), e->first, e->empty ? e->first : e->last + 1, SIZE_MAX, pass);
      x->start = e->empty ? e->at : b->info[e->first].start;
      x->end = e->empty ? e->at : b->info[e->last].end;
      if ((r = box_fill(p, e, x, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (pass > 0 && m != SIZE_MAX) {
        /* What follows the ellipsis's box, which ends after the white space and forced break it took in. */
        x->start = x->start > mbe ? x->start : mbe;
        x->end = x->end > mbe ? x->end : mbe;
      }
      if (side == MARK_AROUND) {
        if (second) {
          x->edge_start = e->cloned ? x->edge_start : 0;
          x->edge_start_cancels = e->cloned && x->edge_start_cancels;
          x->wrap_before = GLAYINLINE_WRAP_BREAK_AUTO;
          x->white_space_trim &= ~TRIM_AT_START;
        }
        else {
          x->end = b->info[m].start;
          x->edge_end = e->cloned ? x->edge_end : 0;
          x->edge_end_cancels = e->cloned && x->edge_end_cancels;
          x->wrap_after = GLAYINLINE_WRAP_BREAK_AUTO;
          x->white_space_trim &= ~TRIM_AT_END;
        }
      }
      b->tree_elem[h->box_count] = i;
      h->box_of[h->box_count] = e->box;
      b->tree_contents[h->box_count] = SIZE_MAX;
      b->tree_style[h->box_count] = e->style;
      *(second ? &e->tree2 : &e->tree) = ++h->box_count;
    }
    if ((r = loose_flush(p, SIZE_MAX, pass, &g, &from, m, mbe, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  b->tree_count = h->box_count;
  return GLAY_OK;
}

/* The hyphenation patterns of a paragraph's languages, as the one hyphenator layout-inline asks (hyphenators_make()):
   one entry for each set of patterns a span of it is broken by, its index + 1 the span's hyphenation key. */
typedef struct HyphLang {
  const GLAYINLINE_PatternHyphenator * patterns; /* NULL: none for its language */
  GLAYINLINE_Hyphenator h;                       /* their callback; zeroed for none */
} HyphLang;

typedef struct HyphLangs {
  const HyphLang * each;
  size_t count;
} HyphLangs;

/* layout-inline's question, which word of which span may break where: the patterns of that span's key. */
static GLAYINLINE_Result lang_points(void * ctx, const char * word, size_t length, GFNT_Tag key, uint8_t * allowed) {
  const HyphLangs * l = (const HyphLangs *)ctx;
  const HyphLang * e = key && key <= l->count ? &l->each[key - 1] : NULL;
  return e && e->h.points ? e->h.points(e->h.ctx, word, length, 0, allowed) : GLAYINLINE_OK;
}

/* Whether text `t` (`n` bytes) could hold a word layout-inline asks a hyphenator about, "a stretch of letters and
   combining marks within one span" of two or more: two such characters anywhere in it (taken widely, so that no span a
   hyphenator is asked about is passed over). */
static bool word_chars(const char * t, size_t n) {
  size_t count = 0;
  for (size_t i = 0; t && i < n;) {
    uint32_t cp = 0;
    size_t m = guni_utf8_decode(t + i, n - i, &cp, NULL);
    i += m ? m : 1;
    if ((guni_general_category_mask(cp) & (GUNI_GC_MASK_L | GUNI_GC_MASK_M)) != 0 && ++count >= 2) {
      return true;
    }
  }
  return false;
}

/* Under `hyphens: auto` on the root inline box's style `ls` or on any span, the hyphenator of paragraph `p`, whose root
   inline box is `box`: each span's words broken by the patterns of its own content language (CSS Text 4, #hyphenation:
   "the content language ... determines the hyphenation dictionary"), or not at all where none were given for it (that
   element's style is refused for it, step `-`, context.c). Each span names its patterns to the hyphenator by its
   hyphenation key, which two languages of one OpenType language system, or a `font-language-override`, do not confuse.
   With no patterns for any span the paragraph is hyphenated by hand only, as `manual`. */
static GLAY_Result hyphenators_make(Para * p, const GMARK_CSS_Computed_Style * ls, const GLAY_Box * box, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAY_InlineEnv * env = b->env;
  HyphLang * each;
  HyphLangs * l;
  size_t n = 0;
  bool any = false, automatic = glay__text_hyphenates(&env->t, ls);
  for (size_t i = 0; i < b->count && !automatic; i++) {
    automatic = glay__text_hyphenates(&env->t, b->info[i].style);
  }
  if (!automatic) {
    return GLAY_OK;
  }
  each = (HyphLang *)glay__text_store_alloc(&h->store, (b->count ? b->count : 1) * sizeof *each);
  l = (HyphLangs *)glay__text_store_alloc(&h->store, sizeof *l);
  if (!each || !l) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory choosing a paragraph's hyphenation patterns", NULL);
  }
  for (size_t i = 0; i < b->count; i++) {
    GLAYINLINE_TextStyle * ts = &h->spans[i].style;
    size_t owner = b->info[i].owner, k = 0;
    const GLAYINLINE_PatternHyphenator * ph;
    if (ts->inline_object || !word_chars(h->text + b->info[i].start, b->info[i].end - b->info[i].start)) {
      continue;
    }
    ph = glay__hyphenation_for(&env->hyph, glay__inline_lang(env, owner != SIZE_MAX ? b->elems[owner].box : box));
    while (k < n && each[k].patterns != ph) {
      k++;
    }
    if (k == n) {
      memset(&each[n], 0, sizeof each[n]);
      each[n].patterns = ph;
      if (ph) {
        each[n].h = glayinline_pattern_hyphenator_callback(ph);
        any = true;
      }
      n++;
    }
    ts->hyphenation_key = (uint32_t)(k + 1);
  }
  memset(&p->po.hyphenator, 0, sizeof p->po.hyphenator);
  if (any) {
    l->each = each;
    l->count = n;
    if (glay__text_hyphenates(&env->t, ls)) {
      p->po.hyphens = GLAYINLINE_HYPHENS_AUTO;
    }
    p->po.hyphenator.ctx = l;
    p->po.hyphenator.points = lang_points;
  }
  return GLAY_OK;
}

/* What layout-inline takes per inline box and CSS sets per element (CSS Text 4: `line-break`, `word-break`,
   `overflow-wrap`, `hyphens`, `hyphenate-limit-chars`, `tab-size`, `hanging-punctuation`, `text-justify`): each box's
   own where it is other than what the box it is in has, the root's being `ls`'s (the paragraph's). An anonymous ruby
   box has its parent's. A ::first-letter's `tab-size` is that of the box it is in: CSS Pseudo 4, 3.4 lists "any typesetting
   properties that apply to inline elements", and neither pinned browser applies that one. */
static GLAY_Result text_rules_make(Para * p, const GMARK_CSS_Computed_Style * ls, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAYINLINE_TextRules root;
  const GLAYINLINE_TextRules ** in;
  if (!h->box_count) {
    return GLAY_OK;
  }
  if (!(in = (const GLAYINLINE_TextRules **)glay__text_store_alloc(&h->store, h->box_count * sizeof *in))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's inline boxes' text rules", NULL);
  }
  glay__inline_rules_of(p, ls, &root);
  root.tab_width = p->po.tab_width;
  for (size_t k = 0; k < h->box_count; k++) {
    GLAYINLINE_InlineBox * x = &h->boxes[k];
    const GLAYINLINE_TextRules * up = x->parent ? in[x->parent - 1] : &root;
    const GMARK_CSS_Computed_Style * s =
        b->tree_contents[k] != SIZE_MAX ? b->contents[b->tree_contents[k]].style : b->tree_style[k];
    GLAYINLINE_TextRules own;
    in[k] = up;
    if (!s) {
      continue;
    }
    glay__inline_rules_of(p, s, &own);
    if (b->tree_contents[k] == SIZE_MAX && b->tree_elem[k] != SIZE_MAX &&
        glay__pseudo_first_letter(glay_box_pseudo(b->elems[b->tree_elem[k]].box))) {
      own.tab_width = up->tab_width;
    }
    if (!glay__text_rules_equal(&own, up)) {
      GLAYINLINE_TextRules * kept = (GLAYINLINE_TextRules *)glay__text_store_alloc(&h->store, sizeof *kept);
      if (!kept) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's inline boxes' text rules", NULL);
      }
      *kept = own;
      x->text_rules = in[k] = kept;
    }
  }
  return GLAY_OK;
}

/* The `white-space-trim: discard-inner` of paragraph box `box` and the block boxes around it (CSS Text 4: "for block
   containers this value directs UAs to discard all whitespace at the beginning of the element" through a segment break,
   "as well as ... at the end of the element"): each element's start, where `box` is the first of what is in it, and its
   end, where it is the last. Its `discard-before` and `discard-after` are outside it, where a block's edges leave no
   collapsible white space. An atomic inline's content is its own; an outside marker's text is in no element's. */
static unsigned block_trim(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  unsigned open = (unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER, bits = 0;
  if (glay__inline_outside_marker(env, box)) {
    return 0;
  }
  for (const GLAY_Box * b = box; b && open; b = glay_box_parent(b)) {
    const GLAY_Box * parent = glay_box_parent(b);
    if (!glay_box_anonymous(b)) {
      bits |= trim_bits(env, (const GMARK_CSS_Computed_Style *)glay_box_style(b)) & open;
    }
    if (!parent || glay__inline_atomic(env, b) || glay__box_out_of_flow(b)) {
      break;
    }
    if (glay__inflow_next(b)) {
      open &= ~(unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER_END;
    }
    /* (No further than the first that is one: each paragraph of a block asks.) */
    for (const GLAY_Box * k = glay__inflow_first(parent); k && k != b && (open & GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER_START);
         k = glay__inflow_next(k)) {
      if (!glay__inline_outside_marker(env, k)) {
        open &= ~(unsigned)GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_INNER_START;
      }
    }
  }
  return bits;
}

/* Each leader()'s string laid out alone in its span's style, one copy of it, which gives its object the advance
   (GLAYINLINE_InlineObject::leader) and its line's fragments the glyphs each copy draws (glay__inline_fragment_leader()).
   "Line break characters in the leader string must be ignored. White space in the leader string follows normal CSS
   rules" (CSS Generated Content 3): under white space that collapses, a run of spaces and tabs is one space, and what
   remains keeps its width, so that `leader(space)` is a space wide. */
static GLAY_Result leaders_shape(Para * p, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  const GLAY_Allocator * a = h->a;
  for (size_t i = 0; i < b->count; i++) {
    const char * t;
    size_t n = 0, o = 0;
    GLAYINLINE_ParagraphOptions po = p->po;
    GLAYINLINE_TextStyle strut = h->spans[i].style;
    GMARK_CSS_Flow sf;
    GLAYINLINE_InlineObject * ob = (GLAYINLINE_InlineObject *)strut.inline_object;
    Leader * l;
    GLAY_Result r = GLAY_OK;
    bool collapses;
    if (!b->info[i].leader) {
      continue;
    }
    h->leaders = (Leader *)glay__inline_grow(a, h->leaders, &h->leader_cap, h->leader_count + 1, sizeof *h->leaders, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    l = &h->leaders[h->leader_count];
    memset(l, 0, sizeof *l);
    t = glay_box_text(b->info[i].box, &n);
    if (!(l->text = (char *)a->malloc_fn(a->ctx, n ? n : 1))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping a leader's string", NULL);
    }
    h->leader_count++;
    collapses = b->info[i].ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE ||
                b->info[i].ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS ||
                b->info[i].ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD;
    for (size_t k = 0; k < n; k++) {
      bool space = collapses && (t[k] == ' ' || t[k] == '\t');
      if (!space) {
        l->text[o++] = t[k];
      }
      else if (!o || l->text[o - 1] != ' ') {
        l->text[o++] = ' ';
      }
    }
    l->length = o;
    l->byte = b->info[i].start;
    strut.inline_object = NULL;
    strut.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
    strut.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
    strut.baseline_shift_value = 0;
    strut.box_bounds = false;
    strut.line_padding = 0;
    sf = gmark_css_computed_flow(b->info[i].style);
    po.direction = gmark_css_flow_used_direction(&sf) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
    glay__inline_alone_options(&po);
    po.white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES;
    if ((r = glay__inline_lay_alone(a, strut, &po, l->text, l->length, &l->paragraph, &l->layout, &ob->advance, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const FirstLine * first, const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, Para * p, bool * clamped,
    GLAY_Error * error) {
  double letter_size = pl ? pl->size : 0, outdent = 0;
  const GMARK_CSS_Computed_Style * cs = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  Holder * h = NULL;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  GLAY_Result r;
  size_t objects = 0;
  const GMARK_CSS_Computed_Style * ls; /* the root inline box's: its own, or on the first line the ::first-line's */
  memset(p, 0, sizeof *p);
  p->b.env = env;
  p->tail_after = p->ellipsis_line = SIZE_MAX;
  p->b.a = a;
  p->b.flow = flow;
  p->b.content_inline = edge_basis;
  p->b.letter_basis[0].kind = p->b.letter_basis[1].kind = GLAY_SIZE_INDEFINITE;
  if (letter_basis) {
    p->b.letter_basis[0] = letter_basis[0];
    p->b.letter_basis[1] = letter_basis[1];
  }
  p->b.first = first;
  p->b.mark = mark;
  p->b.mark_span = p->b.mark_split = p->b.mark_box = p->b.space_split = SIZE_MAX;
  ls = set_in(&p->b, box);
  glay__inline_read_size(env, ls, &p->b.root_size, clamped);
  p->b.clamped = clamped;
  p->b.root_style = ls;
  p->b.root_box = box;
  p->b.atoms = atoms;
  p->b.atom_count = atom_count;
  p->b.pass = pass;
  p->b.letter_size = letter_size;
  p->b.tabs = letter_size > 0 ? pl->tabs : NULL;
  p->b.letter_edges = pl && pl->edges;
  p->b.letter_room = pl && letter_size == 0 ? pl->room : INFINITY;
  p->b.indent_basis = indent_basis;
  if (letter_size > 0) {
    /* An initial letter's own paragraph: the letter is its first box, and holds no initial letter of its own (CSS
       Inline 3, Applicability: the boxes in it are not first-most). */
    p->b.letter.on = true;
    r = glay__inline_collect_run(&p->b, box, box, SIZE_MAX, NULL, error);
    while (r == GLAY_OK && p->b.ocount) {
      contents_close(&p->b);
    }
  }
  else {
    /* CSS Pseudo 4, 3.2: the inline layout properties apply to `::first-line`, which is an inline box round what is on the
       line (the fictional tag sequence). Only its shift needs the box: the rest of its style is the root inline box's.
       Firefox shifts the line, Chromium does not. */
    size_t wrap = SIZE_MAX;
    r = first && glay__inline_shifted(env, ls) ? glay__inline_anon_put(&p->b, SIZE_MAX, SIZE_MAX, ls, &wrap, error) : GLAY_OK;
    if (r == GLAY_OK) {
      r = collect(&p->b, box, error);
    }
    if (r == GLAY_OK && wrap != SIZE_MAX) {
      p->b.anon[wrap].se = p->b.count;
      p->b.anon[wrap].closed = true;
      p->b.anon[wrap].first_line = true;
    }
  }
  if (r == GLAY_OK) {
    r = mark_finish(&p->b, error);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  if (p->b.atom_next != atom_count) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic inline its paragraph does not hold was laid out", NULL);
    goto done;
  }
  h = p->h = glay__inline_holder_new(a);
  if (!h) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
    goto done;
  }
  h->text = p->b.text;
  h->text_length = p->b.length;
  if (p->b.mark_span != SIZE_MAX) {
    h->mark_start = p->b.info[p->b.mark_span].start;
    h->mark_end = p->b.info[p->b.mark_span].end;
  }
  p->b.text = NULL;
  if (!h->text && !(h->text = (char *)a->calloc_fn(a->ctx, 1, 1))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
    goto done;
  }
  p->b.text = NULL;
  for (size_t i = 0; i < p->b.count; i++) {
    objects += p->b.info[i].marker != NULL || p->b.info[i].initial || p->b.info[i].ruby_empty || p->b.info[i].leader;
  }
  objects += atom_count;
  /* The strut's style is that of one more span, after the rest: a paragraph that shares another's (inline_share.c) lets all
     of them go at once. */
  h->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, (p->b.count ? p->b.count : 1) + 1, sizeof *h->spans);
  h->objects = (GLAYINLINE_InlineObject *)a->calloc_fn(a->ctx, objects ? objects : 1, sizeof *h->objects);
  h->span_boxes = (const GLAY_Box **)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->span_boxes);
  h->meta = (SpanMeta *)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->meta);
  h->meta_count = p->b.count;
  h->first_line = p->b.first != NULL;
  if (p->b.oof_count && (h->oofs = (LineOof *)a->calloc_fn(a->ctx, p->b.oof_count, sizeof *h->oofs)) != NULL) {
    for (h->oof_count = 0; h->oof_count < p->b.oof_count; h->oof_count++) {
      h->oofs[h->oof_count] = (LineOof){p->b.oofs[h->oof_count].box, p->b.oofs[h->oof_count].at};
    }
  }
  if (!h->spans || !h->objects || !h->span_boxes || !h->meta || h->oof_count != p->b.oof_count) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
    goto done;
  }
  h->strut = &h->spans[p->b.count ? p->b.count : 1].style;
  /* The root inline box's style, the strut's; an initial letter is sized against it. */
  if ((r = glay__inline_text_style(env, ls, h->strut, clamped, error)) != GLAY_OK ||
      (r = glay__inline_text_props(env, ls, glay__inline_lang(env, box), h->strut, &h->store, error)) != GLAY_OK) {
    goto done;
  }
  if (p->b.first) {
    const GLAY_FontEntry * fe = NULL;
    if ((r = glay__inline_fonts_in(&p->b, ls, &fe, error)) != GLAY_OK) {
      goto done;
    }
    if (fe) {
      h->first_ascent = glay__inline_line_side(fe, h->strut->size, env->grid, true);
      h->first_wrapped = p->b.anon_count && p->b.anon[0].first_line;
      h->first_descent = glay__inline_line_side(fe, h->strut->size, env->grid, false);
    }
  }
  letter_sized(p, h->strut);
  if (p->b.letter.on && letter_size == 0) {
    /* The text is the paragraph's own (collect() put the letter's object in it), which the letter's span reads. */
    p->b.text = h->text;
    r = p->b.letter.atomic ? glay__inline_atomic_letter_make(p, ls, h->strut, clamped, error) : glay__inline_initial_make(p, ls, h->strut, clamped, error);
    p->b.text = NULL;
    if (r != GLAY_OK) {
      goto done;
    }
  }
  /* The spans: each one's style; the inline boxes they are in, with their edges, are boxes_make()'s. */
  {
    const GMARK_CSS_Computed_Style * memo = NULL;
    GLAY_Lang memo_lang = {NULL, 0};
    GLAYINLINE_TextStyle base;
    size_t o = 0;
    memset(&base, 0, sizeof base);
    for (size_t i = 0; i < p->b.count; i++) {
      GLAYINLINE_TextStyle * ts = &h->spans[i].style;
      size_t owner = p->b.info[i].owner;
      GLAY_Lang lang = glay__inline_lang(env, owner != SIZE_MAX ? p->b.elems[owner].box : box);
      if (p->b.info[i].style != memo || lang.tag != memo_lang.tag || lang.length != memo_lang.length) {
        if ((r = glay__inline_text_style(env, p->b.info[i].style, &base, clamped, error)) != GLAY_OK ||
            (r = glay__inline_text_props(env, p->b.info[i].style, lang, &base, &h->store, error)) != GLAY_OK) {
          goto done;
        }
        memo = p->b.info[i].style;
        memo_lang = lang;
      }
      h->spans[i].length = p->b.info[i].end - p->b.info[i].start;
      {
        const SpanInfo * si = &p->b.info[i];
        SpanMeta * m = &h->meta[i];
        /* The text of a box that is its own inline box (a `::before`, a `::first-letter`, a marker inside) is that box's
           text as a text run's is its own: painted, hit and moved with the box. */
        bool text_of_own = si->own && si->box && si->end > si->start && !si->marker && si->atom == SIZE_MAX && !si->mark &&
                           !si->leader && !si->initial && !si->ruby_empty && !si->brk;
        if ((!si->own || text_of_own) && !si->marker && si->atom == SIZE_MAX && !si->mark) {
          h->span_boxes[i] = si->box;
          h->span_box_count = i + 1;
        }
        m->start = si->start;
        m->end = si->end;
        m->style = si->in == SIZE_MAX && si->atom == SIZE_MAX && !si->marker && !si->mark ? si->style : NULL;
        m->box = si->atom != SIZE_MAX ? p->b.atoms[si->atom].box : si->marker ? si->marker : si->box;
        m->kind = si->mark ? GLAY_INLINE_SPAN_BLOCK_ELLIPSIS : si->marker ? GLAY_INLINE_SPAN_MARKER
                : si->atom != SIZE_MAX ? GLAY_INLINE_SPAN_ATOMIC : si->leader ? GLAY_INLINE_SPAN_LEADER
                : si->initial ? GLAY_INLINE_SPAN_INITIAL_LETTER
                : text_of_own ? (glay_box_pseudo(si->box) == GLAY_PSEUDO_MARKER ? GLAY_INLINE_SPAN_MARKER : GLAY_INLINE_SPAN_TEXT)
                : si->own || si->ruby_empty || si->brk ? GLAY_INLINE_SPAN_OTHER : GLAY_INLINE_SPAN_TEXT;
      }
      *ts = base;
      h->meta[i].symbol = 0;
      if (p->b.info[i].box && glay__pseudo_marker(glay_box_pseudo(p->b.info[i].box))) {
        const size_t type = symbol_marker(env, p->b.info[i].style);
        if (type) {
          ts->letter_spacing = 0;
          ts->word_spacing = 0;
          if (!glay__inline_vertical_flow(flow) && (r = symbol_shape(p, i, type, &h->meta[i], ts, error)) != GLAY_OK) {
            goto done;
          }
        }
      }
      letter_sized(p, ts);
      /* CSS Display 3, 2.5: a `display: contents` element's text is directly in the box the element is in, whose layout
         bounds it takes, whatever its own font, where that box's line height is not `normal` (CSS Inline 3, 4.6: there
         they are "derived solely from metrics of its first available font"; under `normal` they are those of the fonts
         of its glyphs, the text's among them). */
      ts->box_bounds = false;
      if (p->b.info[i].in != SIZE_MAX && p->b.info[i].atom == SIZE_MAX && !p->b.info[i].marker && !p->b.info[i].mark) {
        const GMARK_CSS_Computed_Style * bs = owner == SIZE_MAX ? p->b.root_style : p->b.elems[owner].style;
        GLAYINLINE_LineHeight lh;
        double size = 0;
        glay__inline_read_size(env, bs, &size, clamped);
        read_line_height(env, bs, size, &lh, clamped);
        ts->box_bounds = lh.kind != GLAYINLINE_LINE_HEIGHT_NORMAL;
      }
      /* `line-padding` is the innermost inline box's (CSS Text 4, #line-padding), and `line-fit-edge` an inline box's
         "and so for the spans in one", the root inline box's being leading (CSS Inline 3, 4.1). */
      {
        const GLAYINLINE_TextStyle * from = owner == SIZE_MAX ? h->strut : NULL;
        GLAYINLINE_TextStyle * of = &ts[0];
        const GMARK_CSS_Computed_Style * os = owner == SIZE_MAX ? p->b.root_style : p->b.elems[owner].style;
        of->line_padding = from ? from->line_padding : glay__text_line_padding(&env->t, os);
        of->line_fit_over = of->line_fit_under = GLAYINLINE_TEXT_EDGE_LEADING;
        if (owner != SIZE_MAX) {
          glay__inline_line_fit(env, os, &of->line_fit_over, &of->line_fit_under);
        }
      }
      if ((unsigned)ts->text_transform & (unsigned)GLAYINLINE_TEXT_TRANSFORM_MATH_AUTO) {
        bool whole = false;
        if ((r = single_character_node(env, &p->b.info[i], &whole, error)) != GLAY_OK) {
          goto done;
        }
        if (!whole) {
          ts->text_transform =
              (GLAYINLINE_TextTransform)((unsigned)ts->text_transform & ~(unsigned)GLAYINLINE_TEXT_TRANSFORM_MATH_AUTO);
        }
      }
      /* CSS Writing Modes 4, 2.2: an inline box's embedding, override or isolate is its box's in layout-inline's tree,
         round all its content (box_fill()). An inline box left out of the tree (an initial letter's, in_tree()) has its
         control round the span's text instead: the span's nearest such box below the nearest one in the tree. An atomic
         inline's own value is its own content's: its object is in the box it is in. */
      for (size_t x = owner; x != SIZE_MAX && !in_tree(env, &p->b.elems[x]); x = p->b.elems[x].parent) {
        GLAYINLINE_UnicodeBidi k = glay__inline_bidi_kind(env, p->b.elems[x].style);
        if (k != GLAYINLINE_UNICODE_BIDI_NORMAL) {
          ts->unicode_bidi = k;
          ts->direction = glay__inline_span_direction(p->b.elems[x].style);
          break;
        }
      }
      if (p->b.info[i].mark) {
        /* The block overflow ellipsis: "an anonymous inline ... assigned unicode-bidi: isolate, with the same embedding
           level as the bidi paragraph", and "line-height: 0" (CSS Overflow 4, `block-ellipsis`). */
        ts->unicode_bidi = GLAYINLINE_UNICODE_BIDI_ISOLATE;
        ts->direction = GLAYINLINE_SPAN_DIRECTION_PARAGRAPH;
        ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
        ts->line_height.value = 0;
      }
      /* CSS Writing Modes 4, 5.1: `text-orientation` is the span's own (an inline box may set it). */
      if (glay__inline_vertical_flow(flow)) {
        GMARK_CSS_Flow sf = gmark_css_computed_flow(p->b.info[i].style);
        ts->text_orientation = sf.text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT    ? GLAYINLINE_SPAN_ORIENT_UPRIGHT
                               : sf.text_orientation == GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS ? GLAYINLINE_SPAN_ORIENT_SIDEWAYS
                                                                                            : GLAYINLINE_SPAN_ORIENT_MIXED;
      }
      if (p->b.info[i].initial) {
        /* An initial letter, inline or atomic: in its line as wide as its margin box's exclusion, and no taller than
           nothing (CSS Inline 3, 7.4: it does not add to the height of the line it is in). */
        GLAYINLINE_InlineObject * ob = &h->objects[o++];
        memset(ob, 0, sizeof *ob);
        ob->advance = p->b.mark && p->b.mark->letter_line ? p->b.mark->letter_advance : p->b.letter.advance;
        ob->advance = ob->advance > 0 ? ob->advance : 0;
        ob->break_before = false;
        ob->break_after = false;
        ob->break_transparent = false;
        ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
        ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
        ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
        ts->line_height.value = 0;
        ts->letter_spacing = 0;
        ts->word_spacing = 0;
        ts->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
        ts->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
        ts->baseline_shift_value = 0;
        ts->inline_object = ob;
      }
      else if (p->b.info[i].atom != SIZE_MAX) {
        /* Its own style, not the first line's: its content is not the line's. */
        r = glay__inline_atom_object(&p->b, &p->b.atoms[p->b.info[i].atom], glay__inline_span_parent(&p->b, i), glay__inline_span_parent_size(&p->b, i),
            &p->b.info[i].own_shift, ts, &h->objects[o++], error);
        if (r != GLAY_OK) {
          goto done;
        }
      }
      else if (p->b.info[i].marker) {
        r = glay__inline_marker_object(&p->b, i, ts, &h->objects[o++], error);
        if (r != GLAY_OK) {
          goto done;
        }
      }
      else if (p->b.info[i].leader) {
        if ((r = glay__inline_leader_object(&p->b, i, ts, &h->objects[o++], clamped, error)) != GLAY_OK) {
          goto done;
        }
        ts->inline_object = &h->objects[o - 1];
      }
      else if (p->b.info[i].ruby_empty) {
        glay__inline_empty_base_object(&h->objects[o]);
        ts->inline_object = &h->objects[o++];
      }
    }
  }
  if ((r = boxes_make(p, clamped, error)) != GLAY_OK) {
    goto done;
  }
  glay__inline_note_boxes(&p->b);
  if ((r = decorations_make(p, error)) != GLAY_OK) {
    goto done;
  }
  memset(&p->po, 0, sizeof p->po);
  p->po.boxes = h->boxes;
  p->po.box_count = h->box_count;
  glay__inline_read_white_space(env, ls, &p->ws);
  /* MathML Core: `white-space` "is treated as nowrap on all MathML elements". What wraps is what that is taken to change:
     spaces the author preserves stay, as in both pinned browsers (the corpus's math-token-white-space). */
  const bool no_wrap = glay__math_text_owner(box);
  p->ws.no_wrap = p->ws.no_wrap || no_wrap;
  /* A textarea's value keeps its white space whatever `white-space-collapse` says, as in both pinned browsers: only
     `break-spaces` has its own effect. The computed value stays the author's. It holds text alone, so no span has a
     value of its own. */
  if (glay__box_textarea(box) && p->ws.collapse != GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES) {
    p->ws.collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE;
  }
  {
    /* Each inline box has its own white-space-collapse and text-wrap-mode, and the root inline box the block
       container's (CSS Text 3, 4.1.1 and 5.1). A span's characters are its innermost inline box's, or the innermost
       `display: contents` element's in it that is a box of its own (contents_own()), which is every one whose pair is
       other than what it is in. */
    for (size_t i = 0; i < p->b.count; i++) {
      SpanInfo * si = &p->b.info[i];
      WhiteSpace w = p->ws;
      size_t in = contents_box(&p->b, si->in);
      if (in != SIZE_MAX) {
        w = p->b.contents[in].ws;
      }
      else if (si->owner != SIZE_MAX) {
        glay__inline_read_white_space(env, p->b.elems[si->owner].style, &w);
      }
      si->ws = w.collapse;
    }
    for (size_t k = 0; k < h->box_count; k++) {
      WhiteSpace w;
      if (p->b.tree_contents[k] != SIZE_MAX) {
        w = p->b.contents[p->b.tree_contents[k]].ws;
      }
      else if (p->b.tree_style[k]) {
        glay__inline_read_white_space(env, p->b.tree_style[k], &w);
      }
      else {
        continue; /* an anonymous ruby box's is its parent's (anon_emit()) */
      }
      h->boxes[k].has_white_space = true;
      h->boxes[k].white_space_collapse = w.collapse;
      h->boxes[k].no_wrap = w.no_wrap || no_wrap;
    }
  }
  {
    bool hanging = false, each = false;
    /* (An initial letter broken into lines is aligned in them as its block container's lines are: `text-align` applies
       to block containers, and the letter's own value, inherited or not, does nothing.) */
    glay__inline_read_align(env, pl && pl->edges && pl->block ? pl->block : cs, &p->po.align, &p->po.align_last);
    p->po.justify_last = p->po.align_last == GLAYINLINE_ALIGN_LAST_JUSTIFY;
    glay__inline_read_indent(env, cs, indent_basis, &p->po.text_indent, &hanging, &each, clamped);
    if (glay__inline_outside_marker(env, box)) {
      /* No property but those CSS Pseudo-Elements 4 lists applies to a ::marker, and the list item's own indent, which it inherits, is of
         the item's line: both pinned browsers have `::marker { text-indent: 0 !important }`. */
      p->po.text_indent = 0;
      hanging = each = false;
      /* The item's `text-align` does not reach the marker's lines either, in both of them. Firefox sets the lines to the item's side and
         Chromium to the marker's own start, which is the initial value. */
      p->po.align = GLAYINLINE_ALIGN_START;
      p->po.align_last = GLAYINLINE_ALIGN_LAST_AUTO;
      p->po.justify_last = false;
    }
    p->po.hanging_indent = hanging;
    p->po.indent_each_line = each;
    /* "The first line of an anonymous block box is only affected if it is the first child of its parent element" (CSS Text 3, 8.1).
       An anonymous flex or grid item is no such box: it is in no block container. */
    p->po.first_line_is_later = glay_box_anonymous(box) && glay_box_parent(box) && later_block(env, box);
    p->po.last_line_is_earlier = glay_box_anonymous(box) && glay_box_parent(box) && earlier_block(env, box);
  }
  /* CSS Writing Modes 4, 2.2: the block container's `direction`, and its `unicode-bidi`, which on a block does something
     only as an override (round the text of each of its bidi paragraphs) or as `plaintext` (each bidi paragraph's
     direction found from its own text by UAX #9 P2 and P3, and each line's from its paragraph, CSS Text 3, 7.3:
     GLAYINLINE_Line::rtl). Under `text-orientation: upright` the used direction is `ltr` and every character is strong
     left to right (5.1), where `plaintext` finds left to right as `normal` does. */
  p->po.direction = gmark_css_flow_used_direction(flow) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  p->po.unicode_bidi = glay__inline_bidi_kind(env, cs);
  p->po.white_space_collapse = p->ws.collapse;
  p->po.no_wrap = p->ws.no_wrap;
  p->po.white_space_trim = block_trim(env, box);
  if (env->group.align != GLAY_TEXT_GROUP_NONE && !glay__inline_outside_marker(env, box)) {
    /* (GLAY_TextGroupAlign is in layout-inline's order.) */
    p->po.text_group_align = (GLAYINLINE_TextGroupAlign)env->group.align;
    p->po.text_group_space = glay_unit_to_px(env->group.space);
  }
  /* The root inline box (CSS 2 §10.8.1: each line box starts with a zero-width inline box of the block's font), except
     under the blocks ignore line-height quirk (the Quirks Mode Standard, 3.3 and 3.4): there the block container's
     line-height is ignored for the minimal height of its line boxes, so the root inline box counts on a line only
     through text of its own there, whose spans carry its style (design.md §12, "The line height quirks"). */
  p->po.strut = !env->line_quirks;
  /* Under the same quirks only what stays on a line counts towards its height: collapsible white space removed at its
     start or end (CSS Text 3, 4.1.2) adds nothing, neither its own line height nor the struts of the boxes it is in
     (design.md §12, "The line height quirks"). */
  p->po.removed_space_no_height = env->line_quirks;
  /* And a `<br>` counts, by its own line height, only where it is alone in its box: both browsers after a word; alone, Chromium and the tests of
     the web platform (Firefox gives such a line its block's line height). */
  p->po.lone_break_height = env->line_quirks;
  if (!(letter_size > 0) && (r = glay__rhythm_line_step(env->flow, cs, &p->po.line_height_step, clamped, error)) != GLAY_OK) {
    /* (An initial letter's own is no line of the block's: a box in it aligned to its line's `top` would move with the step.) */
    goto done;
  }
  p->po.strut_style = h->strut;
  p->po.font_provider = env->fonts.provider;
  if (env->has_fonts) {
    p->po.presentation_provider.ctx = env;
    p->po.presentation_provider.face_for = presentation_face;
  }
  /* CSS Writing Modes 4, 3 and 5.1: the block container's writing mode and text orientation (the latter only matters in
     a vertical mode; a span's own is set on the span above). */
  p->po.writing_mode = glay__inline_writing_mode(flow);
  p->po.css_px_per_unit = 1.0 / env->ratio;
  p->po.device_pixel_ratio = env->ratio * env->grid;
  /* Tab stops are "from the starting content edge" of the block container (CSS Text 3, 4.1.2), whatever a float or an indent takes. */
  p->po.tabs_from_container = true;
  /* A width is whole units, the text's is exact: a box of 15ch is as wide as fifteen of them less the part of a unit it was cut by, and
     holds them. */
  p->po.fit_tolerance = 1.0 / GLAY_UNIT_PER_PX;
  /* css-ruby-1: `line-height` does not apply to an annotation, and the browsers hold it and the base it stands over each to
     the em box, where the face's content area is more (GLAYINLINE_ParagraphOptions::ruby_em_leading). */
  p->po.ruby_em_leading = true;
  p->po.text_orientation = glay__inline_text_orientation_of(flow);
  /* CSS Inline 3, 4.1: the block container's dominant baseline, its root inline box's and each line's. */
  p->po.dominant_baseline = glay__inline_dominant_of(env, cs);
  /* The text properties a paragraph takes (text.c): its block container's; the hyphenation patterns each span's language's
     (hyphenators_make()). */
  {
    GLAY_TextZone * zone = (GLAY_TextZone *)glay__text_store_alloc(&h->store, sizeof *zone);
    if (!zone) {
      r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making a paragraph's hyphenation zone", NULL);
      goto done;
    }
    glay__text_paragraph(&env->t, cs, ls, glay__inline_tab_strut(p), zone, &p->po);
    if (glay__pseudo_first_letter(glay_box_pseudo(box)) && glay_box_parent(box)) {
      /* `tab-size` has no effect on a ::first-letter, as in both pinned browsers (text_rules_make()). */
      GLAYINLINE_TextRules outer;
      glay__text_rules(&env->t, set_in(&p->b, glay_box_parent(box)), glay__inline_tab_strut(p), &outer);
      p->po.tab_width = outer.tab_width;
    }
  }
  /* A `display: contents` element's box (boxes_make()) generates nothing: the style of the box it is in, whose metrics
     what is in it is aligned against, unshifted on that box's baseline, with no control of its own. */
  for (size_t k = 0; k < h->box_count; k++) {
    if (p->b.tree_contents[k] != SIZE_MAX) {
      GLAYINLINE_InlineBox * x = &h->boxes[k];
      x->style = x->parent ? h->boxes[x->parent - 1].style : *h->strut;
      x->direction = x->parent ? h->boxes[x->parent - 1].direction : (p->po.direction == GFNT_BIDI_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR);
      x->style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
      x->style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
      x->style.baseline_shift_value = 0;
      x->style.unicode_bidi = GLAYINLINE_UNICODE_BIDI_NORMAL;
      x->style.direction = GLAYINLINE_SPAN_DIRECTION_PARAGRAPH;
      x->style.inline_object = NULL;
    }
  }
  if (mark && mark->stable &&
      !(p->po.text_wrap_style == GLAYINLINE_TEXT_WRAP_BALANCE && p->b.mark_box != SIZE_MAX && (first != NULL) == mark->in_first)) {
    /* Laid out as `stable` (glay__inline_ellipsis_make()); with the mark in, a balanced paragraph is layout-inline's to break as
       stable and rebalance what it keeps (css-overflow-4: "the remaining content must be rebalanced"). */
    p->po.text_wrap_style = GLAYINLINE_TEXT_WRAP_STABLE;
  }
  if (mark && mark->clamp_end && (first != NULL) == mark->in_first) {
    p->po.clamp_end = mark->clamp_end;
  }
  if (p->b.mark_box != SIZE_MAX && (first != NULL) == mark->in_first) {
    p->po.block_ellipsis_box = p->b.mark_box + 1;
    p->po.block_ellipsis_line_start = mark->line_start;
  }
  if ((r = hyphenators_make(p, ls, box, error)) != GLAY_OK || (r = text_rules_make(p, ls, error)) != GLAY_OK) {
    goto done;
  }
  if (letter_size > 0) {
    /* An initial letter's lines are not indented: the block's indent, which the letter inherits, is the line boxes' it is
       in (letter_lines() puts each line in one as if it were the first). Its text begins at the left of its own layout,
       which its fragment places; only the paragraph broken into its lines takes the block's alignment, its lines being
       aligned in their line boxes as the block's are. */
    p->po.text_indent = 0;
    if (!p->b.letter_edges) {
      p->po.align = GLAYINLINE_ALIGN_LEFT;
      p->po.align_last = GLAYINLINE_ALIGN_LAST_LEFT;
      p->po.justify_last = false;
    }
  }
  if ((r = emphasis_make(p, error)) != GLAY_OK || (r = glay__inline_ruby_make(p, clamped, error)) != GLAY_OK) {
    goto done;
  }
  /* `word-break: manual` breaks SA text only where the author put a break (CSS Text 4, #word-break-property), so
     layout-inline asks no provider for it, and none is made for it. */
  if (p->po.word_break != GLAYINLINE_WORD_BREAK_MANUAL &&
      (r = sa_provider(env, h->text, p->b.length, &p->po.sa_break_provider, error)) != GLAY_OK) {
    goto done;
  }
  env->sa_failed = false;
  env->presentation_failed = GLAY_OK;
  if ((r = leaders_shape(p, error)) != GLAY_OK) {
    goto done;
  }
  memset(&ie, 0, sizeof ie);
  /* In no room each line is to hold one stretch: a negative indent would make some for the next beside it. */
  outdent = pl && pl->every_break && p->po.text_indent < 0 ? p->po.text_indent : 0;
  if (outdent < 0) {
    p->po.text_indent = 0;
  }
  {
    /* A paragraph of no characters still has one span; the root's style sets it. */
    GLAYINLINE_TextSpan none;
    memset(&none, 0, sizeof none);
    none.style = *h->strut;
    /* A paragraph alike that has been shaped is used again (inline_share.c). */
    const bool shares = p->b.count && h->text_length && !env->presentation_failed && !env->sa_failed;
    if (shares && glay__inline_shaped_take(env, h, p->b.count, &p->po)) {
      p->po.boxes = h->boxes;
      p->po.strut_style = h->strut;
    }
    else {
      if ((lr = glayinline_paragraph_create(h->text, p->b.length, p->b.count ? h->spans : &none, p->b.count ? p->b.count : 1, &p->po, a,
              &h->paragraph, &ie)) != GLAYINLINE_OK) {
        r = glay__inline_to_glay(lr, &ie, error);
        goto done;
      }
      if (shares && env->presentation_failed == GLAY_OK && !env->sa_failed && !glay__inline_shaped_keep(env, h, p->b.count, &p->po)) {
        r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping a paragraph to share", NULL);
        goto done;
      }
    }
    glay__inline_paragraph_made(&p->b, h->paragraph);
    /* What is added to a line's extent from here on. */
    p->po.text_indent = outdent < 0 ? outdent : glayinline_paragraph_text_indent(h->paragraph);
  }
  if (env->presentation_failed != GLAY_OK) {
    r = glay__inline_fail(error, env->presentation_failed, "The fonts table could not be asked for the generic family emoji", "fonts");
    env->presentation_failed = GLAY_OK;
    goto done;
  }
  if (env->sa_failed) {
    /* The segmenter ran out of memory while the paragraph was made (its provider is read then and not after), and
       answered "no break" for the rest of the run: a paragraph missing breaks is not laid out. */
    env->sa_failed = false;
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory segmenting Thai, Lao, Khmer or Myanmar text into words", NULL);
    goto done;
  }
  r = GLAY_OK;
done:
  return r;
}

GLAY_Result glay__inline_paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const FirstLine * first, const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, Para * p, bool * clamped,
    GLAY_Error * error) {
  const bool outer = env->exact_size;
  env->exact_size = glay__math_text_owner(box);
  const GLAY_Result r = paragraph_make(env, box, flow, edge_basis, indent_basis, letter_basis, atoms, atom_count, pass, first, pl, mark, a, p, clamped, error);
  env->exact_size = outer;
  return r;
}

void glay__inline_unfit(const GLAY_Allocator * a, Para * p) {
  for (size_t i = 0; p->fit && i < p->fit_count; i++) {
    glay__inline_holder_release(p->fit[i]);
  }
  a->free_fn(a->ctx, p->fit);
  a->free_fn(a->ctx, p->factor);
  a->free_fn(a->ctx, p->gaps);
  p->gaps = NULL;
  p->fit = NULL;
  p->factor = NULL;
  p->fit_count = 0;
}

void glay__inline_paragraph_free(const GLAY_Allocator * a, Para * p) {
  if (p->b.letter.para) {
    glay__inline_paragraph_free(a, p->b.letter.para);
    a->free_fn(a->ctx, p->b.letter.para);
    p->b.letter.para = NULL;
  }
  glay_exclusions_unref(p->b.letter.shape);
  p->b.letter.shape = NULL;
  if (p->b.letter.wrap_para) {
    glay__inline_paragraph_free(a, p->b.letter.wrap_para);
    a->free_fn(a->ctx, p->b.letter.wrap_para);
    p->b.letter.wrap_para = NULL;
  }
  glay__inline_holder_release(p->b.letter.only[0]);
  glay__inline_holder_release(p->b.letter.only[1]);
  glay__inline_holder_release(p->b.letter.mark_cut);
  if (p->b.letter.mark_para) {
    glay__inline_paragraph_free(a, p->b.letter.mark_para);
    a->free_fn(a->ctx, p->b.letter.mark_para);
  }
  glay__inline_unfit(a, p);
  glay__inline_holder_release(p->h);
  p->h = NULL;
  glay__inline_holder_release(p->b.letter.h);
  p->b.letter.h = NULL;
  a->free_fn(a->ctx, p->b.text);
  a->free_fn(a->ctx, p->b.info);
  a->free_fn(a->ctx, p->b.elems);
  a->free_fn(a->ctx, p->b.tree_elem);
  a->free_fn(a->ctx, p->b.tree_contents);
  a->free_fn(a->ctx, p->b.line_room);
  for (size_t i = 0; i < p->b.ccount; i++) {
    gmark_css_computed_free(p->b.contents[i].style);
  }
  a->free_fn(a->ctx, p->b.contents);
  a->free_fn(a->ctx, p->b.open);
  a->free_fn(a->ctx, p->b.tree_style);
  a->free_fn(a->ctx, p->b.anon);
  a->free_fn(a->ctx, p->b.ann_atoms);
  a->free_fn(a->ctx, p->b.oofs);
  for (size_t i = 0; i < p->b.ruby_count; i++) {
    glay__inline_ruby_ann_free(a, &p->b.ruby[i]);
  }
  a->free_fn(a->ctx, p->b.ruby);
  memset(&p->b, 0, sizeof p->b);
}

/* The first and last paragraphs of `laid` that have a line that is not phantom, and that line. */
static const Para * first_real(const Laid * laid) {
  const Para * ps[2] = {laid->first, laid->rest};
  for (int i = 0; i < 2; i++) {
    if (ps[i] && ps[i]->h->laid_out) {
      for (size_t k = 0; k < ps[i]->h->layout.line_count; k++) {
        if (!glay__inline_phantom(&ps[i]->b, ps[i]->h, &ps[i]->h->layout.lines[k])) {
          return ps[i];
        }
      }
    }
  }
  return NULL;
}

static const Para * last_real(const Laid * laid) {
  const Para * ps[2] = {laid->rest, laid->first};
  for (int i = 0; i < 2; i++) {
    if (ps[i] && ps[i]->h->laid_out) {
      for (size_t k = 0; k < ps[i]->h->layout.line_count; k++) {
        if (!glay__inline_phantom(&ps[i]->b, ps[i]->h, &ps[i]->h->layout.lines[k])) {
          return ps[i];
        }
      }
    }
  }
  return NULL;
}

/* `s`, or an indefinite size where it is NULL. */
static GLAY_Size definite_or_not(const GLAY_Size * s) {
  GLAY_Size out;
  if (s) {
    return *s;
  }
  memset(&out, 0, sizeof out);
  out.kind = GLAY_SIZE_INDEFINITE;
  return out;
}

GLAY_Result glay__inline_paragraphs_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, FirstLine * fl, Para * o, Para * f, bool * twin, bool * clamped,
    GLAY_Error * error) {
  GLAY_Result r;
  memset(f, 0, sizeof *f);
  *twin = false;
  glay__inline_first_line_of(env, box, fl);
  if ((r = glay__inline_paragraph_make(env, box, flow, edge_basis, indent_basis, letter_basis, atoms, atom_count, pass, NULL, pl, mark, a, o, clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (!fl->style || !o->b.length) {
    return GLAY_OK;
  }
  /* The first line's paragraph: the same text, each box in its style on the first line (set_in()). */
  r = glay__inline_paragraph_make(env, box, flow, edge_basis, indent_basis, letter_basis, atoms, atom_count, pass, fl, pl, mark, a, f, clamped, error);
  *twin = true;
  return r;
}

/* Lay the paragraphs of `box` out `width` wide and take each inter-character annotation's column height from its line:
   a column not yet in `columns` is added (`add`), with its height and its percentage basis; one there has it in `got`. */
static GLAY_Result columns_run(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, int pass, GLAY_InlineColumns * columns, bool add,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error) {
  Para p, q;
  FirstLine fl;
  Room room;
  Laid laid;
  ParaLetter pl;
  GLAY_Size letter_basis[2];
  GLAY_InlineColumns * outer = env->columns;
  bool twin = false;
  GLAY_Result r;
  memset(&p, 0, sizeof p);
  memset(&q, 0, sizeof q);
  memset(&pl, 0, sizeof pl);
  memset(&room, 0, sizeof room);
  pl.room = glay_unit_to_px(width);
  letter_basis[0].kind = GLAY_SIZE_DEFINITE;
  letter_basis[0].value = width;
  letter_basis[1] = definite_or_not(percent_block);
  env->columns = columns;
  if ((r = glay__inline_paragraphs_make(env, box, flow, width, &width, letter_basis, atoms, atom_count, pass, &pl, NULL, a, &fl, &p, &q, &twin,
           clamped, error)) != GLAY_OK) {
    goto done;
  }
  {
    const Letter * letter = twin ? &q.b.letter : &p.b.letter;
    room.width = glay_unit_to_px(width);
    room.letter = letter->on ? letter : NULL;
    room.text_indent = glay__inline_indented(&p.po, true, false) ? p.po.text_indent : 0;
    room.rtl = glay__inline_far_start(flow);
    if (letter->on && letter->lines > 1) {
      if ((r = glay__inline_letter_only_make(twin ? &q : &p, glay_unit_to_px(width), error)) != GLAY_OK) {
        goto done;
      }
      room.from = letter->from;
    }
  }
  if ((r = glay__inline_lay_paragraphs(&p, twin ? &q : NULL, &room, 0, &laid, error)) != GLAY_OK) {
    goto done;
  }
  for (int j = 0; j < 2; j++) {
    Para * pp = j == 0 ? laid.first : laid.rest;
    for (size_t li = 0; pp && li < pp->h->layout.line_count; li++) {
      const GLAYINLINE_Line * l = &pp->h->layout.lines[li];
      for (size_t i = 0; i < l->annotation_count; i++) {
        const GLAYINLINE_LineAnnotation * la = &l->annotations[i];
        const RubyAnn * ra;
        const GLAY_Box * key;
        GLAY_InlineColumn * c;
        if (la->kind != GLAYINLINE_ANNOTATION_RUBY || la->position != GLAYINLINE_ANNOTATION_INTER_CHARACTER ||
            la->annotation_index >= pp->h->ruby_of_count || pp->h->ruby_of[la->annotation_index] == SIZE_MAX) {
          continue;
        }
        ra = &pp->b.ruby[pp->h->ruby_of[la->annotation_index]];
        key = ra->box ? ra->box : ra->container;
        c = glay__inline_column_find(columns, key);
        if (c) {
          c->got = la->box.height;
          continue;
        }
        if (!add) {
          continue;
        }
        if (columns->count == columns->cap) {
          size_t cap = columns->cap ? columns->cap * 2 : 4;
          GLAY_InlineColumn * grown = (GLAY_InlineColumn *)a->realloc_fn(a->ctx, columns->at, cap * sizeof *grown);
          if (!grown) {
            r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's inter-character columns", NULL);
            goto done;
          }
          columns->at = grown;
          columns->cap = cap;
        }
        c = &columns->at[columns->count];
        memset(c, 0, sizeof *c);
        c->box = key;
        c->height = c->got = la->box.height;
        {
          /* The content box's height: the column less the annotation's own edges, which lie along it. */
          double edges = 0;
          if (ra->box_count && ra->boxes[0].kind == ANN_BOX_OWN) {
            AnnEdges e;
            pp->b.column_own = ra->boxes[0].style;
            if ((r = glay__inline_ann_box_edges(&pp->b, ra->boxes[0].style, true, &e, error)) != GLAY_OK) {
              goto done;
            }
            edges = e.ms + e.bps + e.bpe + e.me;
          }
          edges = la->box.height - edges;
          if (!glay_unit_from_measure(edges > 0 ? edges : 0, &c->basis, clamped)) {
            r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a column height that is not a number", "layout-inline");
            goto done;
          }
        }
        columns->count++;
      }
    }
  }
  r = GLAY_OK;
done:
  env->columns = outer;
  glay__inline_paragraph_free(a, &p);
  glay__inline_paragraph_free(a, &q);
  return r;
}

GLAY_Result glay__inline_column_heights(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, int pass, GLAY_InlineColumns * columns,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error) {
  columns->count = 0;
  return columns_run(env, box, flow, width, percent_block, atoms, atom_count, pass, columns, true, a, clamped, error);
}

/* Set each column's GLAY_InlineColumn::pad, so that with its percentages resolved it is the height they resolved
   against: the annotation is "laid out exactly like inline blocks" (CSS Ruby 1, "Inter-character Ruby Layout"), whose
   automatic size is found with its percentages cyclic, and content then longer overflows it (CSS Sizing 3, 5.2.1).
   layout-inline makes a column as long as the longer of its content and its base, so content longer is taken back off
   its end, and content that would leave the column shorter is made up, the content's length read from a second run
   with every such column made longer than its base. At most two runs. */
static GLAY_Result columns_pin(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit width,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, GLAY_InlineColumns * columns,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error) {
  const double half = GLAY_UNIT_LEAST_PX / 2; /* half a unit of layout-inline's */
  bool shorter = false;
  GLAY_Result r;
  for (size_t i = 0; i < columns->count; i++) {
    columns->at[i].pad = 0;
    columns->at[i].probe = false;
  }
  if ((r = columns_run(env, box, flow, width, percent_block, atoms, atom_count, 0, columns, false, a, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < columns->count; i++) {
    GLAY_InlineColumn * c = &columns->at[i];
    if (c->got > c->height + half) {
      c->pad = c->height - c->got;
    }
    else if (c->got < c->height - half) {
      c->pad = c->height;
      c->probe = shorter = true;
    }
  }
  if (!shorter) {
    return GLAY_OK;
  }
  if ((r = columns_run(env, box, flow, width, percent_block, atoms, atom_count, 0, columns, false, a, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < columns->count; i++) {
    GLAY_InlineColumn * c = &columns->at[i];
    if (c->probe) {
      c->pad = c->height - (c->got - c->height);
    }
  }
  return GLAY_OK;
}

/* `laid`'s lines given up, to be laid again. */
void glay__inline_unlay(const Laid * laid) {
  Para * ps[2] = {laid->first, laid->rest};
  for (int i = 0; i < 2; i++) {
    if (ps[i]) {
      glay__inline_unfit(ps[i]->h->a, ps[i]);
      glay__inline_lines_drop(ps[i]->h);
    }
  }
}

/* How much of the first line of `laid` is room its ruby and emphasis marks take before its content, at the line's block-start side. */
static double first_marks(const GMARK_CSS_Flow * flow, const Laid * laid) {
  const Para * p = laid->first ? laid->first : laid->rest;
  const GLAYINLINE_Line * l = p && p->h->layout.line_count ? &p->h->layout.lines[0] : NULL;
  /* (A column's ascent is its right side, whichever its line-over side is.) */
  const bool under = glay__inline_vertical_flow(flow) && gmark_css_flow_block_side(flow, false) != GMARK_CSS_SIDE_RIGHT;
  return !l ? 0 : under ? l->annotation_under : l->annotation_over;
}

/* What `text-box-trim` takes off the first line's over side. One text-fit scaled is trimmed by its own paragraph's one line
   and strut; `letter`, not NULL: a multi-line initial letter's first line, its own line box (glay__inline_letter_only_make()). */
static GLAY_Result trim_first(const Trim * tr, const Laid * laid, const Holder * letter, double * out, GLAY_Error * error) {
  const Para * fp = first_real(laid);
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  double under = 0;
  *out = 0;
  if (!fp) {
    return GLAY_OK;
  }
  letter = letter ? letter : fp->fit && fp->fit[0] ? fp->fit[0] : fp->h;
  memset(&ie, 0, sizeof ie);
  lr = glayinline_text_box_trim(&letter->layout, letter->strut, tr->over, tr->under, out, &under, &ie);
  return lr == GLAYINLINE_OK ? GLAY_OK : glay__inline_to_glay(lr, &ie, error);
}

/* And what it takes off the last line's under side. Where a clamp point is after line `eli` of `ep` (NULL: none is), that is the last
   line: what is suppressed after it "does not affect layout" (CSS Overflow 4, `continue`). */
GLAY_Result glay__inline_trim_line(const Trim * tr, const Para * p, size_t li, double * over, double * under, GLAY_Error * error) {
  const Holder * h = p->fit && p->fit[li] ? p->fit[li] : p->h;
  GLAYINLINE_Layout one = h->layout;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  if (h == p->h) {
    one.lines += li;
    one.line_count = 1;
  }
  memset(&ie, 0, sizeof ie);
  lr = glayinline_text_box_trim(&one, h->strut, tr->over, tr->under, over, under, &ie);
  return lr == GLAYINLINE_OK ? GLAY_OK : glay__inline_to_glay(lr, &ie, error);
}

GLAY_Result glay__inline_trim_last(const Trim * tr, const Laid * laid, const Para * ep, size_t eli, double * out, GLAY_Error * error) {
  const Para * lp = ep ? ep : last_real(laid);
  size_t last;
  double over = 0;
  *out = 0;
  if (!lp) {
    return GLAY_OK;
  }
  last = ep ? eli : lp->h->layout.line_count - 1;
  while (!ep && last && glay__inline_phantom(&lp->b, lp->h, &lp->h->layout.lines[last])) {
    last--;
  }
  return glay__inline_trim_line(tr, lp, last, &over, out, error);
}

/* In a cell whose column aligns a character, move the lines there are to the column's axis: they are laid once more with what is found. */
static GLAY_Result align_characters(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, Para * p, Para * first, Room * room,
    double top, Laid * laid, bool * clamped, GLAY_Error * error) {
  if (!env->character_axis.active) {
    return GLAY_OK;
  }
  const GLAY_Result r = glay__inline_character_shifts(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), flow, laid, room, clamped, error);
  if (r != GLAY_OK || !room->shift_count) {
    return r;
  }
  glay__inline_unlay(laid);
  return glay__inline_lay_paragraphs(p, first, room, top, laid, error);
}

GLAY_Result glay__inline_layout(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    const GLAY_Size * percent_block, GLAY_LogicalOffset origin, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_LineClamp * clamp,
    const GLAY_TextGroup * group, GLAY_FragmentBuilder * builder, GLAY_OofList * oofs, GLAY_InlineFloats * floats,
    GLAY_LineBreaks * breaks, const GLAY_Allocator * a, GLAY_InlineOut * out, bool * clamped, GLAY_Error * error) {
  Para p, q;
  FirstLine fl;
  Trim tr;
  Room room;
  Laid laid;
  Emit em;
  bool twin = false, clamp_found = false, letter_out = false, parted = false; /* the last line before a break is trimmed */
  Para * ep = NULL; /* the last line before a clamp point: its paragraph, and its index in it */
  size_t eli = SIZE_MAX;
  double shift = 0, trim_start = 0, trim_end = 0, pre_height = 0;
  double above_letter = 0, marks = 0; /* what floats before a multi-line initial letter move it down by; first_marks() */
  double snapped = 0; /* and what the line grid does, and the floats where that puts it */
  size_t pre = 0;         /* a multi-line initial letter's lines before its last */
  size_t letter_kept = 0; /* of its line boxes before its last, how many are before a clamp point among or right after them (0: none) */
  Letter * letter;
  GLAY_Unit top = glay_unit_zero(), lift;
  ParaLetter pl;
  GLAY_Size letter_basis[2];
  LineFloats lf;
  LineBreaking lines;
  ClampCount count; /* a clamp's, as it stands at the first line of the paragraphs */
  const bool begins = !breaks || !breaks->from || !breaks->from->byte; /* the paragraph's first line, and what goes with it, is here */
  bool taken = false, relaid = false;
  Para * first;
  GLAY_Result r;
  memset(&lf, 0, sizeof lf);
  memset(&room, 0, sizeof room);
  memset(&lines, 0, sizeof lines);
  memset(out, 0, sizeof *out);
  memset(&p, 0, sizeof p);
  memset(&q, 0, sizeof q);
  memset(&em, 0, sizeof em);
  q.tail_after = q.ellipsis_line = SIZE_MAX;
  letter_basis[0].kind = GLAY_SIZE_DEFINITE;
  letter_basis[0].value = content_inline;
  letter_basis[1] = definite_or_not(percent_block);
  memset(&pl, 0, sizeof pl);
  pl.room = glay_unit_to_px(content_inline);
  env->group = *group;
  if (env->columns && env->columns->count &&
      (r = columns_pin(env, box, flow, content_inline, percent_block, atoms, atom_count, env->columns, a, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if (breaks && !env->columns &&
      (r = glay__inline_kept_take(env, box, flow, &content_inline, percent_block, atoms, atom_count, a, &fl, &p, &q, &twin, &lines, &taken, clamped, error)) !=
          GLAY_OK) {
    goto done;
  }
  if (!taken && (r = glay__inline_paragraphs_make(env, box, flow, content_inline, &content_inline, letter_basis, atoms, atom_count, 0, &pl, NULL, a, &fl, &p,
                     &q, &twin, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = glay__inline_overflow_marks(env, box, &p, a, &em, error)) != GLAY_OK) {
    goto done;
  }
  /* The initial letter is the first line's: a raised one (its margin box above the first line box's top) moves every
     line down to keep it inside the block (CSS Inline 3, 7.4). */
  letter = twin ? &q.b.letter : &p.b.letter;
  first = twin && begins ? &q : NULL;
  memset(&room, 0, sizeof room);
  room.width = glay_unit_to_px(content_inline);
  room.letter = letter->on && begins ? letter : NULL;
  room.text_indent = glay__inline_indented(&p.po, true, false) ? p.po.text_indent : 0;
  room.rtl = glay__inline_far_start(flow);
  if (room.letter) {
    shift = glay__inline_letter_over(letter);
  }
  if (room.letter && letter->lines > 1) {
    /* A multi-line initial letter (letter_lines()): its lines before its last are line boxes of their own, and the
       paragraph's lines begin at its last, that many steps down. */
    if ((r = glay__inline_letter_only_make(twin ? &q : &p, glay_unit_to_px(content_inline), error)) != GLAY_OK) {
      goto done;
    }
    room.from = letter->from;
    pre = letter->lines - 1;
    pre_height = (double)pre * letter->step;
  }
  if (floats) {
    if ((r = glay__inline_floats_begin(&lf, floats, &p, flow, a, clamped, error)) != GLAY_OK) {
      goto done;
    }
    if (floats->snap.kind && (r = glay__line_grid_line(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), p.h->strut, flow, &floats->snap,
                                  clamped, error)) != GLAY_OK) {
      goto done;
    }
    room.floats = lf.space || floats->wrap || floats->count || lf.clear_count || floats->snap.kind ? &lf : NULL;
    lf.letter = room.letter;
    lf.letter_rtl = room.rtl;
    if (room.floats && pre) {
      double down = 0;
      if ((r = glay__inline_floats_above_letter(&lf, room.from, 0, shift + pre_height + letter->bottom, &down, error)) != GLAY_OK) {
        goto done;
      }
      shift += down;
      above_letter = down;
    }
  }
  /* (`text-box-trim` raises the lines beside the floats by what it takes off the first, which the floats have a say in: laid
     until the two agree, a few times at most, since each can undo the other.) */
  trims_of(env, box, false, &tr);
  if (breaks && !begins) {
    tr.start = trims_at_break(env, box, false, false);
  }
  else if ((breaks || env->after_break) && !tr.start && trims_at_break(env, box, false, true)) {
    if (breaks) {
      breaks->reads_first = true;
    }
    tr.start = env->after_break;
  }
  parted = breaks && trims_at_break(env, box, true, false);
  if (!tr.end && env->before_break) {
    tr.end = trims_at_break(env, box, true, true);
  }
  memset(&count, 0, sizeof count);
  if (clamp && clamp->active) {
    em.clamping = true;
    em.count.lines = clamp->lines;
    em.count.skip = clamp->breaks ? UINT32_MAX : clamp->skip;
    if (clamp->breaks && clamp->lines <= pre) {
      em.count.lines = (uint32_t)pre + 1; /* (the caller refuses it) */
      if (breaks) {
        breaks->in_letter = true;
      }
    }
    /* (A point right after the last line of the fragment before was met there, where no break is taken at one.) */
    /* A multi-line initial letter's lines before its last are line boxes before these (glay__inline_emit_letter_lines()). Where the
       clamp point follows one, the line the block overflow ellipsis goes on holds only the letter's line. */
    count = em.count;
    for (size_t k = 0; k < pre && !clamp_found; k++) {
      if ((clamp_found = glay__inline_clamp_meet(&count) == CLAMP_FOUND)) {
        letter_kept = k; /* its lines from the k-th on are suppressed */
      }
    }
  }
  if (breaks && em.clamping && clamp->breaks) {
    breaks->most = count.lines;
  }
  if (breaks) {
    GLAYINLINE_TextFitMode mode;
    GLAYINLINE_TextFitScope scope;
    double limit = 0;
    const bool one = glay__text_fit(&env->t, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &mode, &scope, &limit) &&
        scope == GLAYINLINE_TEXT_FIT_CONSISTENT;
    lines.parted = parted;
    lines.starts = trims_at_break(env, box, false, false);
    lines.trim = lines.parted || lines.starts ? &tr : NULL;
    breaks->trims = lines.trim != NULL;
    if ((r = glay__inline_breaking_begin(&lines, breaks, &p, &room, content_inline, em.clamping && !clamp->breaks ? &count : NULL, one, a, error)) != GLAY_OK) {
      goto done;
    }
  }
  for (int tries = 0, moves = 0;; tries++) {
    if ((r = glay__inline_lay_paragraphs(&p, first, &room, shift + pre_height, &laid, error)) != GLAY_OK) {
      goto done;
    }
    if (room.letter && tries < 4 && (marks = first_marks(flow, &laid)) != letter->lowered) {
      /* The room the first line's ruby and emphasis marks take before it is over the line and the letter beside it both, and is
         a raised letter's own room as far as that goes: the letter is where the line without them would have it (CSS Inline 3,
         7.4: aligned to that line, "not affected by line height inconsistencies"), and the lines are laid out again round it. */
      glay__inline_letter_lowered(letter, marks);
      shift = above_letter + snapped + glay__inline_letter_over(letter);
      glay__inline_unlay(&laid);
      continue;
    }
    if (pre && floats->snap.kind && lf.letter_top > shift + pre_height + GLAY_UNIT_LEAST_PX / 2) {
      /* The lines of a multi-line letter are a whole number of the grid's apart, so that all go down by what its last does. */
      const double by = lf.letter_top - (shift + pre_height);
      double down = 0;
      if (moves++ == GLAY_LINE_GRID_MOVES) {
        r = glay__inline_fail(error, GLAY_ERR_LIMIT, "The lines of an initial letter were moved to their line grid too often", "initial-letter");
        goto done;
      }
      if ((r = glay__inline_floats_above_letter(&lf, room.from, above_letter + snapped + by,
               shift - above_letter - snapped + pre_height + letter->bottom, &down, error)) != GLAY_OK) {
        goto done;
      }
      snapped += by + down;
      shift += by + down;
      glay__inline_unlay(&laid);
      tries--;
      continue;
    }
    if (!room.floats || !tr.start || tries == 4) {
      break;
    }
    if ((r = trim_first(&tr, &laid, pre ? letter->only[0] : NULL, &trim_start, error)) != GLAY_OK) {
      goto done;
    }
    if (trim_start == lf.lift) {
      break;
    }
    lf.lift = trim_start;
    shift -= snapped;
    snapped = 0;
    glay__inline_unlay(&laid);
  }
  if (room.letter && p.po.unicode_bidi == GLAYINLINE_UNICODE_BIDI_PLAINTEXT) {
    /* Under `unicode-bidi: plaintext` the first line's inline base direction is its bidi paragraph's (CSS Text 3, 7.3),
       which its text decides whatever the room: where that puts its start on the other side from the block's, the
       initial letter, at the start of its line, takes its room there, and the lines are laid out again. */
    const Para * fp = laid.first ? laid.first : laid.rest;
    if (fp && fp->h->layout.line_count && glay__inline_line_far(flow, &p.po, &fp->h->layout.lines[0]) != room.rtl) {
      room.rtl = !room.rtl;
      glay__inline_unlay(&laid);
      if ((r = glay__inline_lay_paragraphs(&p, first, &room, shift + pre_height, &laid, error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  /* Before a break is chosen: a line gives up no more than is left on it, so it ends where it did. */
  if ((r = align_characters(env, box, flow, &p, first, &room, shift + pre_height, &laid, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if (breaks) {
    for (bool again = true;;) {
      double ts = 0, te = 0;
      Para * bp = NULL;
      size_t bli = 0;
      /* text-fit first, since it makes the lines higher or lower. */
      if ((r = glay__inline_fit_lines(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &laid, &room, error)) != GLAY_OK) {
        goto done;
      }
      if (em.clamping && !clamp->breaks) {
        bool found;
        glay__inline_clamp_plan(&laid, count, clamp->follows, &bp, &bli, &found);
      }
      if (tr.start && (r = trim_first(&tr, &laid, pre ? letter->only[0] : NULL, &ts, error)) != GLAY_OK) {
        goto done;
      }
      if (bp) {
        Trim at; /* the last line before the clamp point is trimmed as the last */
        trims_of(env, box, true, &at);
        if (at.end && (r = glay__inline_trim_last(&at, &laid, bp, bli, &te, error)) != GLAY_OK) {
          goto done;
        }
      }
      else if (tr.end && (r = glay__inline_trim_last(&tr, &laid, NULL, 0, &te, error)) != GLAY_OK) {
        goto done;
      }
      if (!glay_unit_from_measure(shift + pre_height - ts, &top, clamped) || !glay_unit_from_measure(te, &lift, clamped)) {
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
        goto done;
      }
      if ((r = glay__inline_fit_snap(flow, &laid, room.floats, top, error)) != GLAY_OK) {
        goto done;
      }
      if ((r = glay__inline_breaking_choose(&lines, &laid, flow, &room, top, lift, &again, clamped, error)) != GLAY_OK || breaks->push) {
        goto done;
      }
      if (lines.none) {
        if (room.floats && (r = glay__inline_floats_emit(&p, &lf, false, SIZE_MAX, builder, error)) != GLAY_OK) {
          goto done;
        }
        out->block_size = glay_unit_zero();
        goto done;
      }
      if (!again) {
        break;
      }
      glay__inline_unlay(&laid);
      glay__inline_character_free(env->a, &room); /* (what was found is for the lines there were) */
      if ((r = glay__inline_lay_paragraphs(&p, first, &room, shift + pre_height, &laid, error)) != GLAY_OK ||
          (r = align_characters(env, box, flow, &p, first, &room, shift + pre_height, &laid, clamped, error)) != GLAY_OK) {
        goto done;
      }
    }
    if ((r = glay__inline_breaking_end(&lines, &laid, &room, error)) != GLAY_OK) {
      goto done;
    }
    tr.end = breaks->broke ? parted : tr.end;
    if (!breaks->broke) {
      /* What is made again for a clamp's ellipsis goes to the text's end, and its lines are no longer those that were chosen. */
      room.stop = NULL;
      if (begins) {
        room.fit = 0;
      }
      if (lines.cut) {
        room.ends = NULL;
        room.end_count = 0;
      }
    }
  }
  /* text-fit (CSS Text 5), over the first line's paragraph and the ordinary one. */
  if (!breaks && (r = glay__inline_fit_lines(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &laid, &room, error)) != GLAY_OK) {
    goto done;
  }
  if (floats) {
    GLAYINLINE_TextFitMode mode;
    GLAYINLINE_TextFitScope scope;
    double limit = 0;
    /* (One that ends below the lines turns it off without being beside them.) */
    floats->reads = floats->reads || glay__text_fit(&env->t, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &mode, &scope, &limit);
  }
  /* A line clamp (CSS Overflow 4): where its clamp point falls among these lines, and the block overflow ellipsis. */
  if (em.clamping) {
    /* (Before a region break it goes on the last line there is, where the count ends with that. The line is not the last of its block,
       so the trims below are those of a break.) */
    const bool follows = clamp->breaks || clamp->follows;
    if (!clamp_found && !(clamp->breaks && !clamp->ellipsis)) {
      count.skip = clamp->breaks ? 0 : count.skip;
      glay__inline_clamp_plan(&laid, count, follows, &ep, &eli, &clamp_found);
    }
    if (pre && clamp_found && !ep) {
      /* Before the clamp point: `letter_kept` of its line boxes, or all of them where it is the opportunity after the
         last (before the first line of the normal text, which holds the letter's last line). The block overflow
         ellipsis goes on the last of them (glay__inline_letter_mark()). */
      Relay x;
      letter_kept = letter_kept ? letter_kept : pre;
      /* (The first line of the normal text is not shown, and its ruby moves nothing.) */
      glay__inline_letter_lowered(letter, 0);
      shift = above_letter + glay__inline_letter_over(letter);
      memset(&x, 0, sizeof x);
      x.env = env;
      x.box = box;
      x.flow = flow;
      x.content_inline = content_inline;
      x.letter_basis = letter_basis;
      x.atoms = atoms;
      x.atom_count = atom_count;
      x.a = a;
      x.fl = &fl;
      x.room = &room;
      x.top = shift + pre_height;
      x.begins = begins;
      if ((r = glay__inline_letter_mark(&x, &p, twin ? &q : &p, twin, letter_kept - 1, clamped, error)) != GLAY_OK) {
        goto done;
      }
    }
    em.plan_found = clamp_found;
    if (ep) {
      Relay x;
      x.env = env;
      x.box = box;
      x.flow = flow;
      x.content_inline = content_inline;
      x.letter_basis = letter_basis;
      x.atoms = atoms;
      x.atom_count = atom_count;
      x.a = a;
      x.fl = &fl;
      x.room = &room;
      x.top = shift + pre_height;
      x.begins = begins;
      x.relaid = false;
      if ((r = glay__inline_ellipsis_make(&x, &p, &q, &twin, &laid, count, follows, &ep, &eli, &clamp_found, clamped, error)) != GLAY_OK) {
        goto done;
      }
      em.plan_found = clamp_found;
      relaid = x.relaid;
      /* The lines made again: text-fit over them, the ellipsis's line with it. */
      if (x.relaid && (r = glay__inline_fit_lines(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &laid, &room, error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  if (ep && !clamp->breaks) {
    const bool start = tr.start;
    trims_of(env, box, true, &tr);
    tr.start = start;
  }
  /* text-box-trim (CSS Inline 3, 6.1): the first line box's over side and the last's under side, measured against the
     root inline box's font on that line (layout-inline's). */
  if (tr.start || tr.end) {
    if (tr.start && (r = trim_first(&tr, &laid, pre ? letter->only[0] : NULL, &trim_start, error)) != GLAY_OK) {
      goto done;
    }
    /* (Where a clamp point is among a multi-line initial letter's own lines, `ep` is NULL, and none is trimmed.) */
    if (tr.end && (ep || !clamp_found) && (r = glay__inline_trim_last(&tr, &laid, ep, eli, &trim_end, error)) != GLAY_OK) {
      goto done;
    }
  }
  if (!glay_unit_from_measure(shift - trim_start, &top, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
    goto done;
  }
  if (room.floats) {
    /* White space after a last break is on a line of its own, which is none. */
    const Para * lp = laid.rest ? laid.rest : laid.first;
    const size_t lines = lp ? lp->h->layout.line_count : 0;
    if (lines && glay__inline_phantom(&lp->b, lp->h, &lp->h->layout.lines[lines - 1])) {
      glay__inline_floats_last_phantom(&lf);
    }
    if ((r = glay__inline_floats_trim_end(&lf, trim_end)) != GLAY_OK) {
      goto done;
    }
  }
  if ((r = glay__inline_fit_snap(flow, &laid, room.floats, top, error)) != GLAY_OK) {
    goto done;
  }
  em.top_pre = em.prev_end = em.prev_end_pre = top;
  em.oofs = oofs;
  em.own_floats = floats != NULL;
  em.rest_follows = laid.first && laid.rest;
  em.begins_at = begins ? 0 : room.from;
  em.goes_on_at = breaks && breaks->broke ? breaks->to.byte : SIZE_MAX;
  if (pre && (r = glay__inline_emit_letter_lines(twin ? &q : &p, flow, content_inline, origin, builder, a, &top, &em, out, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if (laid.first && (r = glay__inline_emit_lines(laid.first, flow, content_inline, origin, &room, builder, a, &top, &em, out, clamped, error)) != GLAY_OK) {
    goto done;
  }
  em.rest_follows = false;
  if (laid.rest && (r = glay__inline_emit_lines(laid.rest, flow, content_inline, origin, &room, builder, a, &top, &em, out, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if (em.count.found != clamp_found) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "The line clamp's two counts through the lines disagree", NULL);
    goto done;
  }
  if (em.tail_cut) {
    top = em.tail_top;
  }
  if (!glay_unit_from_measure(trim_end, &lift, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
    goto done;
  }
  if (clamp_found) {
    em.reach = glay_unit_sub(em.reach, lift, clamped);
    em.clamp_end = glay_unit_sub(em.clamp_end, lift, clamped);
  }
  else {
    top = glay_unit_sub(top, lift, clamped);
  }
  if (room.letter) {
    /* "Its exclusion area continues into any subsequent blocks" (CSS Inline 3, "Short paragraphs with initial letters"): the block ends with
       its lines, and what starts a formatting context holds the letter (glay__block_floats_end()). Where there is no such context to
       tell, or a clamp point is right after it, this block does. */
    GLAY_Unit bottom;
    /* (Its last kept line's, where a clamp point is among its lines or after its last: the one the block overflow ellipsis is
       on, unless the mark displaced all of the letter's line there, and then none where that is its first.) */
    bool whole = !letter_kept && !glay__inline_letter_displaced(twin ? &q : &p);
    size_t shown = !letter_kept ? pre : letter->mark_drops ? letter_kept - 1 : letter_kept;
    double last_top = shift + (whole ? pre_height : (double)(shown ? shown - 1 : 0) * letter->step);
    if (!room.floats) {
      lf.lift = trim_start;
      lf.letter_top = last_top;
      lf.letter_rtl = room.rtl; /* (`plaintext` may have turned it) */
      lf.letter_indent = room.letter_indent;
    }
    else if (whole) {
      last_top = lf.letter_top;
    }
    letter_out = floats && !em.count.found && !floats->suppressed;
    if ((whole || shown) && glay_unit_from_measure(last_top + letter->bottom, &bottom, clamped)) {
      if (!letter_out && glay_unit_cmp(bottom, top) > 0) {
        top = bottom;
      }
      /* Its line is before the clamp point (among those `shown`, else its last is on the first line of the normal text, which a
         clamp point between lines always follows). */
      if (em.count.found && glay_unit_cmp(bottom, em.reach) > 0) {
        em.reach = bottom;
      }
      if (em.count.found && glay_unit_cmp(bottom, em.clamp_end) > 0) {
        em.clamp_end = bottom;
      }
    }
  }
  if (room.floats) {
    if (!breaks || !breaks->broke) {
      top = glay_unit_max_of(top, glay__inline_floats_cleared(&lf)); /* (else what is cleared is before the next line, wherever that is) */
    }
    if ((r = glay__inline_floats_emit(laid.rest ? laid.rest : laid.first, &lf, em.clamping && !clamp->breaks, em.cut ? em.cut_from : SIZE_MAX, builder,
             error)) != GLAY_OK) {
      goto done;
    }
  }
  if (letter_out && (r = glay__inline_floats_letter(&lf, error)) != GLAY_OK) {
    goto done;
  }
  if (snapped > 0 && glay_unit_from_measure(snapped, &lift, clamped)) {
    floats->snap.moved = glay_unit_add(floats->snap.moved, lift, clamped);
  }
  out->block_size = top;
  if (em.clamping) {
    out->clamp.found = em.count.found;
    out->clamp.lines = em.count.found ? 0 : em.count.lines;
    out->clamp.skip = em.count.found ? 0 : em.count.skip;
    out->clamp.passed = em.count.passed;
    out->clamp.reach = em.reach;
    out->clamp_end = em.clamp_end;
  }
  r = GLAY_OK;
done:
  glay__inline_character_free(a, &room);
  memset(&env->group, 0, sizeof env->group);
  for (int k = 0; k < GLAY_OVERFLOW_MARK_SLOTS; k++) {
    glay__inline_overflow_mark_release(em.marks[k][0]);
    glay__inline_overflow_mark_release(em.marks[k][1]);
  }
  a->free_fn(a->ctx, em.oof_claimed);
  if (floats) {
    env->float_steps += floats->steps;
  }
  glay__inline_floats_free(&lf);
  if (r == GLAY_OK && breaks && !relaid && (breaks->broke || breaks->push || breaks->from)) { /* (one made again has the ellipsis in it) */
    glay__inline_kept_put(env, box, flow, content_inline, percent_block, atoms, atom_count, a, &fl, &p, &q, twin, &lines, *clamped);
  }
  glay__inline_breaking_free(&lines);
  glay__inline_paragraph_free(a, &p);
  glay__inline_paragraph_free(a, &q);
  return r;
}

/* What line `i` of `layout` needs to fit without overflowing: its text, and the indent where the line has one (CSS Text 4,
   `text-indent`: the first line, each line after a forced break under each-line, every other line under hanging),
   never below zero. `first` says it is the paragraph's first line and `after_break` that the line before it ended at a
   forced break (its `last` flag), so it begins one. */
static double line_need(const GLAYINLINE_Line * l, bool first, bool after_break, const GLAYINLINE_ParagraphOptions * po) {
  double need = l->extent + (glay__inline_indented(po, first, after_break) ? po->text_indent : 0);
  return need > 0 ? need : 0;
}

bool glay__inline_ends_at_break(const char * text, const GLAYINLINE_Line * l) {
  const size_t n = l->end - l->start;
  return (n && text[l->end - 1] == '\n') ||
         (n >= FORCED_BREAK_BYTES && memcmp(text + l->end - FORCED_BREAK_BYTES, FORCED_BREAK, FORCED_BREAK_BYTES) == 0);
}

/* The floats of a paragraph as its max-content size meets them, line by line. */
typedef struct LineSums {
  const GLAY_FloatSize * floats;
  size_t count, next; /* `next`: how many of them lines have had */
  size_t anchor;      /* where in Build::oofs the next one is looked for */
  double lead[2];     /* what floats before the paragraph take beside its first line; then zero */
} LineSums;

/* The most room the floats of `p` that the text meets before byte `end` take side by side, after those of the lines before: all
   that are left for SIZE_MAX. A float with `clear` goes below those it clears, which leave it their room. */
static double line_floats(LineSums * s, const Para * p, size_t end) {
  double side[2] = {s->lead[0], s->lead[1]}, most = side[0] + side[1];
  s->lead[0] = s->lead[1] = 0;
  for (; s->next < s->count && s->anchor < p->b.oof_count; s->anchor++) {
    const OofAnchor * an = &p->b.oofs[s->anchor];
    if (!glay__box_floats(an->box)) {
      continue;
    }
    if (an->at >= end) {
      break;
    }
    const GLAY_FloatSize * f = &s->floats[s->next++];
    if (f->clear & GLAY_EXCLUSION_SIDE_START) {
      side[0] = 0;
    }
    if (f->clear & GLAY_EXCLUSION_SIDE_END) {
      side[1] = 0;
    }
    side[f->side == GLAY_EXCLUSION_INLINE_START ? 0 : 1] += glay_unit_to_px(f->width);
    most = side[0] + side[1] > most ? side[0] + side[1] : most;
  }
  return most;
}

/* What a cell's text, the paragraphs `p` and with a ::first-line `q`, has to the sides of its column's alignment axis: laid with no limit,
   where every line ends at a forced break. */
static GLAY_Result character_sides(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, Para * p, Para * q,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  Room room;
  Laid laid;
  double w[2] = {0, 0};
  size_t length;
  GLAY_Result r;
  if (!glay__inline_character(env, style, &length)) {
    return GLAY_OK;
  }
  GLAYINLINE_Result lr = glayinline_paragraph_max_content(p->h->paragraph, &w[0]);
  if (lr == GLAYINLINE_OK && q) {
    lr = glayinline_paragraph_max_content(q->h->paragraph, &w[1]);
  }
  if (lr != GLAYINLINE_OK) {
    GLAYINLINE_Error ie;
    memset(&ie, 0, sizeof ie);
    return glay__inline_to_glay(lr, &ie, error);
  }
  memset(&room, 0, sizeof room);
  memset(&laid, 0, sizeof laid);
  room.width = (w[1] > w[0] ? w[1] : w[0]) + 1 + (p->po.text_indent > 0 ? p->po.text_indent : 0);
  room.rtl = glay__inline_far_start(flow);
  if ((r = glay__inline_lay_paragraphs(p, q, &room, 0, &laid, error)) != GLAY_OK) {
    return r;
  }
  r = glay__inline_character_sides(env, style, flow, &laid, env->character_sides, clamped, error);
  glay__inline_unlay(&laid);
  return r;
}

GLAY_Result glay__inline_measure(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_FloatSize * floats, size_t float_count,
    const GLAY_Unit lead[2], const GLAY_Allocator * a, GLAY_Intrinsic * out, bool * clamped, GLAY_Error * error) {
  Para p, q;
  FirstLine fl;
  bool twin = false;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  GLAYINLINE_Layout lay;
  double px[2] = {0, 0};
  GLAY_Unit zero = glay_unit_zero();
  const bool beside = float_count || glay_unit_cmp(lead[0], zero) != 0 || glay_unit_cmp(lead[1], zero) != 0;
  GLAY_Size letter_basis[2];
  ParaLetter pl;
  GLAY_Result r;
  memset(&lay, 0, sizeof lay);
  memset(&ie, 0, sizeof ie);
  memset(&p, 0, sizeof p);
  memset(&q, 0, sizeof q);
  letter_basis[0].kind = GLAY_SIZE_INDEFINITE;
  letter_basis[0].value = zero;
  letter_basis[1] = definite_or_not(percent_block);
  /* The container's own inline size is what is being found, so a percentage of it is cyclic: an inline box's margin,
     border or padding percentage resolves against zero (CSS Sizing 3, 5.2.1), and a text-indent percentage is treated
     as 0 for the intrinsic sizes (CSS Text 4, `text-indent`). An atomic inline is one unbreakable item (CSS Text 3,
     5.1: a wrap opportunity on each side, none inside), its min-content contribution in the min-content size and its
     max-content one in the max-content size (CSS Sizing 3, 5.1): one paragraph for each when there are any. */
  for (int k = 0; k < 2; k++) {
    /* (At max-content an initial letter is on one line; at min-content it breaks at every opportunity.) */
    if (k == 0 || atom_count || p.b.letter.on || q.b.letter.on) {
      glay__inline_paragraph_free(a, &p);
      glay__inline_paragraph_free(a, &q);
      memset(&pl, 0, sizeof pl);
      pl.room = k == 0 ? 0 : INFINITY;
      pl.every_break = k == 0;
      if ((r = glay__inline_paragraphs_make(env, box, flow, zero, &zero, letter_basis, atoms, atom_count, atom_count ? k + 1 : 0, &pl, NULL, a, &fl, &p, &q, &twin,
               clamped, error)) != GLAY_OK) {
        goto done;
      }
    }
    const Letter * L = twin ? &q.b.letter : &p.b.letter;
    if (!twin && p.po.text_indent == 0 && !(k == 0 && L->on) && !(k == 1 && beside)) {
      /* layout-inline's own: the widest unbreakable stretch, and the widest line between forced breaks, inline box
         edges and objects counted where they fall. */
      if ((k == 0 ? glayinline_paragraph_min_content(p.h->paragraph, &px[0])
                  : glayinline_paragraph_max_content(p.h->paragraph, &px[1])) != GLAYINLINE_OK) {
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline refused to measure a paragraph it made", "layout-inline");
        goto done;
      }
    }
    else {
      /* layout-inline's sizes leave the indent out, and know nothing of a first line in another style: lay the
         paragraph out at zero width, where every line holds one unbreakable stretch, and with no limit, where every line
         ends at a forced break (the first line in its own style), and take the line that needs the most room, its indent
         included. */
      Room room;
      Laid laid;
      const GLAYINLINE_Line * prev = NULL;
      bool first = true;
      LineSums sums = {floats, k == 1 ? float_count : 0, 0, 0, {k == 1 ? glay_unit_to_px(lead[0]) : 0, k == 1 ? glay_unit_to_px(lead[1]) : 0}};
      memset(&room, 0, sizeof room);
      memset(&laid, 0, sizeof laid);
      room.width = k == 0 ? 0.0 : GLAYINLINE_UNBOUNDED;
      if (!twin) {
        if ((lr = glay__inline_lay(&p.b, p.h->paragraph, room.width, &p.h->layout, &ie)) != GLAYINLINE_OK) {
          r = glay__inline_to_glay(lr, &ie, error);
          goto done;
        }
        p.h->laid_out = true;
        laid.rest = &p;
      }
      else {
        if (k == 1) {
          /* No line of either paragraph is wider than its own max-content width, so at the wider of the two every line
             ends at a forced break (layout-inline takes no unbounded box). */
          double wt = 0, wo = 0;
          if (glayinline_paragraph_max_content(p.h->paragraph, &wo) != GLAYINLINE_OK ||
              glayinline_paragraph_max_content(q.h->paragraph, &wt) != GLAYINLINE_OK) {
            r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline refused to measure a paragraph it made", "layout-inline");
            goto done;
          }
          room.width = (wt > wo ? wt : wo) + 1;
        }
        if ((r = glay__inline_lay_paragraphs(&p, &q, &room, 0, &laid, error)) != GLAY_OK) {
          goto done;
        }
      }
      if ((laid.first && laid.first->h->layout.stopped_by_budget) || (laid.rest && laid.rest->h->layout.stopped_by_budget)) {
        r = glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget measuring a paragraph", "layout-inline");
        goto done;
      }
      for (int j = 0; j < 2; j++) {
        const Para * pp = j == 0 ? laid.first : laid.rest;
        for (size_t i = 0; pp && i < pp->h->layout.line_count; i++) {
          const GLAYINLINE_Line * l = &pp->h->layout.lines[i];
          double need = line_need(l, first, prev && prev->last, &p.po);
          /* (At max-content each line ends at a forced break, and the last where the text does. What follows a break that ends
             the text is on no line.) */
          const bool open = l->end == p.h->text_length && !glay__inline_ends_at_break(p.h->text, l);
          need += line_floats(&sums, &p, open ? SIZE_MAX : l->end);
          px[k] = need > px[k] ? need : px[k];
          prev = l;
          first = false;
        }
      }
      {
        const double after = line_floats(&sums, &p, SIZE_MAX);
        px[k] = after > px[k] ? after : px[k];
      }
      if (laid.first) {
        glay__inline_lines_drop(laid.first->h);
      }
      if (laid.rest) {
        glay__inline_lines_drop(laid.rest->h);
      }
    }
    if (L->on && L->lines > 1) {
      /* A multi-line initial letter's lines before its last, each on a line box of its own (letter_lines()). */
      px[k] = L->need > px[k] ? L->need : px[k];
    }
  }
  if (env->character_sides && (r = character_sides(env, box, flow, &p, twin ? &q : NULL, clamped, error)) != GLAY_OK) {
    goto done;
  }
  /* design.md §2, rule 2: a measured size rounds up, so the text it was measured from fits in it. */
  if (!glay_unit_from_measure(px[0], &out->min_content, clamped) || !glay_unit_from_measure(px[1], &out->max_content, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline measured a paragraph as not a number", "layout-inline");
    goto done;
  }
  /* Laid out with no limit, no line is narrower than its longest stretch; the rounding keeps that order. */
  out->max_content = glay_unit_max_of(out->max_content, out->min_content);
  r = GLAY_OK;
done:
  glayinline_layout_free(&lay);
  glay__inline_paragraph_free(a, &p);
  glay__inline_paragraph_free(a, &q);
  return r;
}

uint8_t glay__inline_text_group(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = glay__inline_get(style, env->t.text_group_align);
  return (uint8_t)(glay__is_keyword(v, "start")    ? GLAY_TEXT_GROUP_START
                   : glay__is_keyword(v, "end")    ? GLAY_TEXT_GROUP_END
                   : glay__is_keyword(v, "left")   ? GLAY_TEXT_GROUP_LEFT
                   : glay__is_keyword(v, "right")  ? GLAY_TEXT_GROUP_RIGHT
                   : glay__is_keyword(v, "center") ? GLAY_TEXT_GROUP_CENTER
                                                   : GLAY_TEXT_GROUP_NONE);
}
