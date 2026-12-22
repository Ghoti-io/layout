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

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/color.h>
#include <ghoti.io/font/svg.h>
#include <ghoti.io/font/metrics.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* A `br`'s text: U+2029, a forced line break under every white-space-collapse (CSS Text 3, "Forced Line Breaking": the
   BK and NL classes), and, as a segment break a paragraph keeps is, a forced bidi paragraph break (CSS Writing Modes 4,
   2.4: "bidi type B"), which U+2028 (type WS) is not. */
#define FORCED_BREAK "\xE2\x80\xA9"
#define FORCED_BREAK_BYTES 3

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static const GMARK_CSS_Value * get(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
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
  return fail(error, GLAY_ERR_INTERNAL, "An inline-level box was laid out on its own; its block container lays it out",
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
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property inline layout reads", names[i].name);
    }
    memcpy((char *)&env->p + names[i].offset, &id, sizeof id);
  }
  if (fonts) {
    if (fonts->size < offsetof(GLAY_Fonts, provider) + sizeof(fonts->provider) || !fonts->match) {
      return fail(error, GLAY_ERR_INVALID, "The fonts table needs its size and a match callback", "fonts");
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
    (void)glay__hyphenation_init(&env->hyph, NULL, 0, a, NULL);
  }
  env->max_text_bytes = limits->max_text_bytes;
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
  glay__hyphenation_free(&env->hyph);
  guni_sa_dictionary_free(env->sa_dict);
  env->sa_dict = NULL;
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
      size_t length = 0;
      const char * tag = env->tree->lang(env->tree->user, n, &length);
      if (tag && length) {
        out.tag = tag;
        out.length = length;
      }
      return out;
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
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-line style", NULL);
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
  return m == &env->inline_mode || m == &env->text_mode || m == &env->atomic_mode || m == &env->atomic_flex_mode || m == &env->atomic_grid_mode || m == &env->break_mode;
}

bool glay__inline_atomic(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->atomic_mode || glay_box_mode(box) == &env->atomic_flex_mode || glay_box_mode(box) == &env->atomic_grid_mode;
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
  while (k && glay_box_mode(k) != &env->atomic_mode && glay_box_mode(k) != &env->atomic_flex_mode && glay_box_mode(k) != &env->atomic_grid_mode) {
    k = ifc_next(env, owner, k, true);
  }
  return k;
}

bool glay__inline_text(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->text_mode;
}

bool glay__inline_break(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return glay_box_mode(box) == &env->break_mode;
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
      !glay__box_flex_container(k);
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

const GLAY_Box * glay__inline_last_line_child(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * k = glay__inflow_first(box), * last = NULL;
  if (glay__inline_owner(env, box)) {
    return NULL;
  }
  for (; k; k = glay__inflow_next(k)) {
    if (!glay__inline_outside_marker(env, k)) {
      last = k;
    }
  }
  return last && same_context_block(env, last) ? last : NULL;
}

bool glay__inline_decorates(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? get(style, env->p.text_decoration_line) : NULL;
  return v && !glay__is_keyword(v, "none");
}

bool glay__inline_initial_letter(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = style ? get(style, env->p.initial_letter) : NULL;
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
    return fail(error, GLAY_ERR_INTERNAL, "markup has no computed font for a style", "font-family");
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

/* The faces `style` is set in, from the cache or the table. `*out` NULL: no face matches. */
static GLAY_Result fonts_for(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAY_FontEntry ** out,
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
  return glay__font_cache_find(&env->fonts_cache, &k, out, error);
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
  if (!px_of(oget(env, s, env->p.font_size), gmark_css_computed_effective_zoom(s), out, clamped) || *out < 0) {
    *out = 16;
    return impossible("markup gave a font-size that is not a length of zero or more", "font-size");
  }
  return ok_verdict();
}

/* `line-height`. A multiple of a size that takes the used line height past the length unit's range is given as the
   saturated length instead, flagged (design.md §2); without a size (`size` < 0) a multiple is kept as it is. */
static Verdict read_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double size,
    GLAYINLINE_LineHeight * out, bool * clamped) {
  const GMARK_CSS_Value * v = oget(env, s, env->p.line_height);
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
      if (__builtin_isinf(v->number) || saturate_px(used, NULL) != used) {
        out->kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
        out->value = saturate_px(used, clamped);
      }
    }
    return ok_verdict();
  }
  if (px_of(v, gmark_css_computed_effective_zoom(s), &px, clamped) && px >= 0) {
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
  const GMARK_CSS_Value * v = oget(env, s, id);
  bool letter = id == env->p.letter_spacing;
  GLAY_Unit basis, u;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool over = false;
  *out = 0;
  if (glay__is_keyword(v, "normal") || px_of(v, gmark_css_computed_effective_zoom(s), out, clamped)) {
    return ok_verdict();
  }
  *out = 0;
  if (!v || !glay_unit_from_px(size, &basis, &over) ||
      glay_length_resolve(v, &basis, gmark_css_computed_effective_zoom(s), &u, &kind, &over, NULL) != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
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
  /* CSS Inline 3, 4.2.2: `baseline` is the parent's dominant baseline, and each <baseline-metric> puts the box's baseline
     of that kind on its parent's of the same kind (3.1's metrics, layout-inline's from each face's own, Appendix A.2;
     an atomic inline's from its box, A.3, atom_object()). `text-before-edge` and `text-after-edge` are the legacy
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
    return impossible("markup gave an alignment-baseline that is not a keyword of it", "alignment-baseline");
  }
  if (glay__is_keyword(bs, "sub") || glay__is_keyword(bs, "super")) {
    out->kind = glay__is_keyword(bs, "sub") ? GLAYINLINE_BASELINE_SHIFT_SUB : GLAYINLINE_BASELINE_SHIFT_SUPER;
    return ok_verdict();
  }
  /* CSS Inline 3, 4.2: the line-relative values: `top` and `bottom` align the top or bottom of the aligned subtree with the
     line box's, and `center` its center with the line box's center (layout-inline's shifts of those names, which take no
     alignment). */
  if (glay__is_keyword(bs, "top") || glay__is_keyword(bs, "bottom") || glay__is_keyword(bs, "center")) {
    /* CSS Ruby 1, "Styling Ruby Boxes": on ruby bases, ruby containers and ruby annotations "the line-relative shift
       values of vertical-align [...] must be ignored (treated as zero)". */
    GLAY_RubyRole role = glay__ruby_role_of(env->flow, s);
    if (role == GLAY_RUBY_CONTAINER || role == GLAY_RUBY_BASE || role == GLAY_RUBY_TEXT) {
      return ok_verdict();
    }
    out->kind = glay__is_keyword(bs, "top")      ? GLAYINLINE_BASELINE_SHIFT_TOP
                : glay__is_keyword(bs, "bottom") ? GLAYINLINE_BASELINE_SHIFT_BOTTOM
                                                 : GLAYINLINE_BASELINE_SHIFT_CENTER;
    out->align = GLAYINLINE_ALIGNMENT_BASELINE;
    return ok_verdict();
  }
  {
    GLAY_Unit u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool clamped = false;
    if (!bs || glay_length_resolve(bs, NULL, 1.0, &u, &kind, &clamped, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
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

/* Whether a shift is one a box or object is raised or lowered by a length (a length, a percentage of its line height,
   sub or super, all lengths to layout-inline, shift_to()), from its parent's baseline. */
static bool by_length(const Shift * s) {
  return s->align == GLAYINLINE_ALIGNMENT_BASELINE &&
         (s->kind == GLAYINLINE_BASELINE_SHIFT_LENGTH || s->kind == GLAYINLINE_BASELINE_SHIFT_SUB ||
             s->kind == GLAYINLINE_BASELINE_SHIFT_SUPER);
}

bool glay__inline_shifted(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  Shift sh;
  return taken(read_shift(env, style, &sh)) && shifted(&sh);
}

/* `dominant-baseline` (CSS Inline 3, 4.1), its computed keyword as layout-inline's value: which baseline a box's text,
   and the boxes and atomic inlines in it that `vertical-align` does not say otherwise of, are aligned by, and for a
   block container the baseline of its root inline box and of each line (GLAYINLINE_Line::baseline). `auto` is resolved
   by layout-inline from the writing mode and the box's own text-orientation (3.1). Every keyword is laid out; a value
   that is none is markup's fault, refused where the style is checked (read_dominant()). */
static GLAYINLINE_DominantBaseline dominant_of(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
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
  const GMARK_CSS_Value * v = get(s, env->p.dominant_baseline);
  for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
    if (glay__is_keyword(v, words[i].word)) {
      return words[i].kind;
    }
  }
  return GLAYINLINE_DOMINANT_BASELINE_AUTO;
}

static Verdict read_dominant(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = get(s, env->p.dominant_baseline);
  if (glay__is_keyword(v, "auto") || dominant_of(env, s) != GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return ok_verdict();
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
    if (length && px_of(length, gmark_css_computed_effective_zoom(s), &px, clamped)) {
      *out = px;
      return ok_verdict();
    }
    if (!length || glay_length_resolve(length, basis, gmark_css_computed_effective_zoom(s), &u, &kind, &over, NULL) != GLAY_OK || kind == GLAY_LENGTH_NOT_LENGTH) {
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

/* `initial-letter` (CSS Inline 3, 7.2): `normal` (size 0), or the size in lines and the sink, the line whose baseline the
   letter sits on (`drop`, and none given, is the size's whole part; `raise` is 1). */
typedef struct Initial {
  double size;
  size_t sink;
  bool past; /* the size or the sink is past INT32_MAX lines, which initial_limit() reports */
} Initial;

static bool number_of(const GMARK_CSS_Value * v) {
  return v && (v->kind == GMARK_CSS_VAL_NUMBER || v->kind == GMARK_CSS_VAL_INTEGER);
}

static Verdict read_initial(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, Initial * out) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.initial_letter);
  const GMARK_CSS_Value * size = NULL, * sink = NULL;
  size_t n = v ? (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1) : 0;
  out->size = 0;
  out->sink = 0;
  out->past = false;
  if (glay__is_keyword(v, "normal")) {
    return ok_verdict();
  }
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * c = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (number_of(c) && !size) {
      size = c;
    }
    else if (!sink && (number_of(c) || glay__is_keyword(c, "drop") || glay__is_keyword(c, "raise"))) {
      sink = c;
    }
    else {
      size = NULL;
      break;
    }
  }
  /* CSS Inline 3, 7.2: `normal`, or a size of at least 1 with an optional sink of at least 1 or `drop` or `raise`. */
  if (!size || !(size->number >= 1) || (sink && number_of(sink) && !(sink->number >= 1))) {
    return impossible("markup gave an initial-letter that is not normal or a size with a sink", "initial-letter");
  }
  out->size = size->number;
  {
    double lines = !sink || glay__is_keyword(sink, "drop") ? floor(size->number)
                   : glay__is_keyword(sink, "raise")       ? 1
                                                           : sink->number;
    /* layout-inline counts lines in a size_t and places the letter in doubles: one bound on every target, for a size
       that calc() made infinite too. */
    out->past = !(size->number <= (double)INT32_MAX && lines <= (double)INT32_MAX);
    out->sink = out->past ? 0 : (size_t)(int32_t)lines; /* (32 bits: x87 is not used, check-no-x87) */
  }
  return ok_verdict();
}

static GLAY_Result initial_limit(const Initial * in, GLAY_Error * error) {
  return in->past ? fail(error, GLAY_ERR_LIMIT, "An initial letter's size or sink is past INT32_MAX lines", "initial-letter") : GLAY_OK;
}

/* `initial-letter-align` (CSS Inline 3, 7.3): the alignment, and whether the letter's border box is what is aligned. */
static Verdict read_letter_align(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_InitialLetterAlign * out,
    bool * border_box) {
  static const struct {
    const char * word;
    GLAYINLINE_InitialLetterAlign align;
  } words[] = {
      {"alphabetic", GLAYINLINE_INITIAL_LETTER_ALIGN_ALPHABETIC},
      {"ideographic", GLAYINLINE_INITIAL_LETTER_ALIGN_IDEOGRAPHIC},
      {"hanging", GLAYINLINE_INITIAL_LETTER_ALIGN_HANGING},
      {"leading", GLAYINLINE_INITIAL_LETTER_ALIGN_LEADING},
  };
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.initial_letter_align);
  size_t n = v ? (v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1) : 0;
  *out = GLAYINLINE_INITIAL_LETTER_ALIGN_ALPHABETIC;
  *border_box = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * c = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    bool found = false;
    if (glay__is_keyword(c, "border-box")) {
      *border_box = true;
      continue;
    }
    for (size_t j = 0; j < sizeof words / sizeof words[0] && !found; j++) {
      if (glay__is_keyword(c, words[j].word)) {
        *out = words[j].align;
        found = true;
      }
    }
    if (!found) {
      return impossible("markup gave an initial-letter-align that is not its keywords", "initial-letter-align");
    }
  }
  if (!n) {
    return impossible("markup gave no initial-letter-align", "initial-letter-align");
  }
  return ok_verdict();
}

/* `initial-letter-wrap` (CSS Inline 3, 7.5): none, first, all, grid, or a length the first line moves by. */
static Verdict read_letter_wrap(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_InitialLetterWrap * out) {
  const GMARK_CSS_Value * v = get(s, env->p.initial_letter_wrap);
  *out = GLAYINLINE_INITIAL_LETTER_WRAP_NONE;
  if (glay__is_keyword(v, "none")) {
    return ok_verdict();
  }
  if (glay__is_keyword(v, "first")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_FIRST;
    return ok_verdict();
  }
  if (glay__is_keyword(v, "all")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_ALL;
    return ok_verdict();
  }
  if (glay__is_keyword(v, "grid")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_GRID; /* (its grid: letter_grid()) */
    return ok_verdict();
  }
  {
    /* A length-percentage. "Percentages: relative to logical width of (last fragment of) initial letter" (CSS Inline
       3, `initial-letter-wrap`): resolved once the letter is laid out (letter_wrap_adjust()). */
    GLAY_Unit basis = glay_unit_zero(), u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool over = false;
    if (v && glay_length_resolve(v, &basis, 1.0, &u, &kind, &over, NULL) == GLAY_OK && kind != GLAY_LENGTH_NOT_LENGTH) {
      *out = GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH;
      return ok_verdict();
    }
  }
  return impossible("markup gave an initial-letter-wrap that is not a keyword of it or a length-percentage", "initial-letter-wrap");
}

/* The length an `initial-letter-wrap` length-percentage moves the first line by, its percentages of `width`, the logical
   width of the initial letter's border box (CSS Inline 3, `initial-letter-wrap`). */
static double letter_wrap_adjust(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double width, bool * clamped) {
  const GMARK_CSS_Value * v = get(s, env->p.initial_letter_wrap);
  GLAY_Unit basis, u;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool over = false;
  if (!glay_unit_from_measure(width, &basis, clamped) ||
      glay_length_resolve(v, &basis, gmark_css_computed_effective_zoom(s), &u, &kind, &over, NULL) != GLAY_OK ||
      kind != GLAY_LENGTH_RESOLVED) {
    return 0; /* read_letter_wrap() took only a length-percentage */
  }
  if (over && clamped) {
    *clamped = true;
  }
  return glay_unit_to_px(u);
}

/* Whether a style's initial letter is laid out as one: set, and each of its values taken. One that box generation
   refused is laid out as an ordinary ::first-letter, which is what the reporting form gives. */
static bool initial_taken(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  Verdict v[3];
  v[0] = read_initial(env, s, &in);
  if (v[0].feature || v[0].internal || in.size == 0) {
    return false;
  }
  v[1] = read_letter_align(env, s, &align, &border_box);
  v[2] = read_letter_wrap(env, s, &wrap);
  return !v[1].feature && !v[1].internal && !v[2].feature && !v[2].internal;
}

/* `text-box-trim` (CSS Inline 3, 6.1) of a block container: whether its first line box is trimmed at its start and its
   last at its end. */
static void read_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool * start, bool * end) {
  const GMARK_CSS_Value * v = get(s, env->p.text_box_trim);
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

/* `line-fit-edge` (CSS Inline 3, 4.1): `leading`, or a <text-edge> with both edges. */
static Verdict line_fit(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextEdge * over,
    GLAYINLINE_TextEdge * under) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->t.line_fit_edge);
  *over = *under = GLAYINLINE_TEXT_EDGE_LEADING;
  if (glay__is_keyword(v, "leading") || text_edge(v, over, under)) {
    return ok_verdict();
  }
  *over = *under = GLAYINLINE_TEXT_EDGE_LEADING;
  return impossible("markup gave a line-fit-edge that is not leading or one or two edges", "line-fit-edge");
}

/* `text-box-edge` (CSS Inline 3, 6.2): `auto`, which "uses the value of 'line-fit-edge', interpreting 'leading' (the
   initial value) as 'text'", or a <text-edge>. */
static Verdict read_edge(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextEdge * over,
    GLAYINLINE_TextEdge * under) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(s, env->p.text_box_edge);
  *over = *under = GLAYINLINE_TEXT_EDGE_AUTO;
  if (glay__is_keyword(v, "auto")) {
    Verdict fit = line_fit(env, s, over, under);
    if (*over == GLAYINLINE_TEXT_EDGE_LEADING) {
      *over = *under = GLAYINLINE_TEXT_EDGE_TEXT;
    }
    return fit;
  }
  if (text_edge(v, over, under)) {
    return ok_verdict();
  }
  *over = *under = GLAYINLINE_TEXT_EDGE_AUTO;
  return impossible("markup gave a text-box-edge that is not auto or one or two edges", "text-box-edge");
}

GLAY_Result glay__inline_check_initial_letter(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style,
    GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error) {
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  GLAY_Result r;
  if ((r = deliver(read_initial(env, style, &in), refuse, user, error)) != GLAY_OK || in.size == 0) {
    return r;
  }
  if ((r = deliver(read_letter_align(env, style, &align, &border_box), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  return deliver(read_letter_wrap(env, style, &wrap), refuse, user, error);
}

GLAY_Result glay__inline_check_text_box(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAY_InlineRefuseFn refuse,
    void * user, GLAY_Error * error) {
  GLAYINLINE_TextEdge over, under;
  return deliver(read_edge(env, style, &over, &under), refuse, user, error);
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

static bool cloned(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  return glay__is_keyword(get(s, env->p.box_decoration_break), "clone");
}

/* ---- writing modes and bidi ---- */

/* Whether a flow's lines are columns (CSS Writing Modes 4, 3.1: the inline axis is vertical). */
static bool vertical_flow(const GMARK_CSS_Flow * f) {
  return gmark_css_flow_axis(f, true) != GMARK_CSS_AXIS_HORIZONTAL;
}

/* Whether a flow's inline-start side is its right or its bottom side, against the physical axis layout-inline's
   positions grow along (x in a row, y in a column): right to left in a row, bottom to top in a column. */
static bool far_start(const GMARK_CSS_Flow * f) {
  GMARK_CSS_Side s = gmark_css_flow_inline_side(f, false);
  return s == GMARK_CSS_SIDE_RIGHT || s == GMARK_CSS_SIDE_BOTTOM;
}

/* far_start() of line `l` of a paragraph made with `po` in flow `f`: a line's inline base direction is the paragraph's
   but under `unicode-bidi: plaintext`, where it is its bidi paragraph's (CSS Text 3, 7.3; GLAYINLINE_Line::rtl), and the
   other direction has its start on the other side. */
static bool line_far(const GMARK_CSS_Flow * f, const GLAYINLINE_ParagraphOptions * po, const GLAYINLINE_Line * l) {
  return far_start(f) != (l->rtl != (po->direction == GFNT_BIDI_RTL));
}

/* Whether the dominant baseline of vertical text in `f` is central (CSS Inline 3, 3.1: `dominant-baseline: auto` is
   central in vertical-rl and vertical-lr under mixed or upright, and alphabetic under sideways and in the sideways
   modes). */
static bool central_flow(const GMARK_CSS_Flow * f) {
  return (f->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || f->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
         f->text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
}

/* `dominant-baseline: auto` resolved in a flow of writing mode `wm` and text orientation `to` (CSS Inline 3, 4.1:
   central in a vertical writing mode under mixed and upright, alphabetic in a horizontal one and under sideways, which
   the sideways modes are); `middle` is the central baseline under upright. Any other kind is itself. */
static GLAYINLINE_DominantBaseline resolved_kind(GLAYINLINE_DominantBaseline kind, const GMARK_CSS_Flow * f) {
  bool upright = f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT && vertical_flow(f);
  if (kind == GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return central_flow(f) ? GLAYINLINE_DOMINANT_BASELINE_CENTRAL : GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC;
  }
  if (kind == GLAYINLINE_DOMINANT_BASELINE_MIDDLE && upright) {
    return GLAYINLINE_DOMINANT_BASELINE_CENTRAL;
  }
  return kind;
}

/* Where a box with no baseline set in its line's axis, `height` thick across the line, has its baseline of kind `kind`
   (CSS Inline 3, Appendix A.3): `*over` from it to its line-over margin edge and `*under` to its line-under one. The
   under-edge baselines (text-under, ideographic-under, alphabetic) are at its line-under margin edge, the central,
   math and x-middle ones halfway, and the over-edge ones (text-over, hanging) at its line-over margin edge. */
static void synthesized_baseline(GLAYINLINE_DominantBaseline kind, double height, double * over, double * under) {
  switch (kind) {
  case GLAYINLINE_DOMINANT_BASELINE_CENTRAL:
  case GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL:
  case GLAYINLINE_DOMINANT_BASELINE_MIDDLE:
    *over = height / 2;
    *under = height / 2;
    return;
  case GLAYINLINE_DOMINANT_BASELINE_HANGING:
  case GLAYINLINE_DOMINANT_BASELINE_TEXT_TOP:
    *over = 0;
    *under = height;
    return;
  default: /* alphabetic, ideographic, text-bottom */
    *over = height;
    *under = 0;
    return;
  }
}

/* Whether a column's line-over side is its right one: in every vertical writing mode but sideways-lr, whose line-over
   side is its left (CSS Writing Modes 4, 6.4). layout-inline's ascents are toward it: a column's GLAYINLINE_Line::ascent
   is to its right, and an object's or box piece's ascent toward the line's (sideways-lr is laid out as sideways-rl and
   turned half a turn). */
static bool over_right(const GMARK_CSS_Flow * f) {
  return f->writing_mode != GMARK_CSS_WRITING_MODE_SIDEWAYS_LR;
}

/* Whether the line-over side is the block-start side: in a row, and in every column but vertical-lr's (CSS Writing
   Modes 4, 6.4), whose line-over side (the right) faces its block end. */
static bool over_at_block_start(const GMARK_CSS_Flow * f) {
  return !vertical_flow(f) || (gmark_css_flow_block_side(f, false) == GMARK_CSS_SIDE_LEFT) != over_right(f);
}

/* `text-box-trim` on an inline box of style `s` (CSS Inline 3, 6.1): the sides of its content area trimmed to its
   `text-box-edge`, layout-inline's line-over and line-under ones. Block-start is over unless the flow's lines face the
   other way (over_at_block_start()). Under `none`, and on a side not trimmed, the content edges stay the text's. */
static void box_trim(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    GLAYINLINE_InlineBox * x) {
  GLAYINLINE_TextEdge over, under;
  bool start = false, end = false, start_over = over_at_block_start(flow);
  x->content_over = x->content_under = GLAYINLINE_TEXT_EDGE_AUTO;
  read_trim(env, s, &start, &end);
  if ((!start && !end) || !taken(read_edge(env, s, &over, &under))) {
    return; /* (an edge markup cannot give is refused where the style is checked) */
  }
  if (start_over ? start : end) {
    x->content_over = over;
  }
  if (start_over ? end : start) {
    x->content_under = under;
  }
}

static GLAYINLINE_WritingMode inline_writing_mode(const GMARK_CSS_Flow * f) {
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

/* A block container's or span's `text-orientation` as layout-inline's paragraph value (CSS Writing Modes 4, 5.1). */
static GLAYINLINE_TextOrientation text_orientation_of(const GMARK_CSS_Flow * f) {
  return f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT    ? GLAYINLINE_ORIENT_UPRIGHT
         : f->text_orientation == GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS ? GLAYINLINE_ORIENT_SIDEWAYS
                                                                      : GLAYINLINE_ORIENT_MIXED;
}

/* A computed `unicode-bidi` as layout-inline's span value (CSS Writing Modes 4, 2.2): an inline box's in layout-inline's
   tree (box_fill(); a ruby box's is ruby_bidi()'s), an initial letter's on its spans, and the block container's. */
static GLAYINLINE_UnicodeBidi bidi_kind(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = get(s, env->p.unicode_bidi);
  return glay__is_keyword(v, "embed")            ? GLAYINLINE_UNICODE_BIDI_EMBED
         : glay__is_keyword(v, "isolate")        ? GLAYINLINE_UNICODE_BIDI_ISOLATE
         : glay__is_keyword(v, "bidi-override")  ? GLAYINLINE_UNICODE_BIDI_OVERRIDE
         : glay__is_keyword(v, "isolate-override") ? GLAYINLINE_UNICODE_BIDI_ISOLATE_OVERRIDE
         : glay__is_keyword(v, "plaintext")      ? GLAYINLINE_UNICODE_BIDI_PLAINTEXT
                                                 : GLAYINLINE_UNICODE_BIDI_NORMAL;
}

/* A box's `unicode-bidi` in layout-inline's tree: bidi_kind()'s, but for a ruby box (CSS Ruby 1, 3.5), on which isolation
   is forced: `isolate` or `isolate-override` (or `plaintext`, which isolates too), read here so that it is one whatever
   markup gave. In a paragraph that is not bidirectional (`bidi` false: Build::bidi) an isolate orders nothing
   differently (UAX #9: every level stays even and every run left to right) and a ruby box's is `normal`: layout-inline
   lets an annotation overhang text beside its ruby only at the ruby's embedding level, and its overhang is the UA's to
   decide (CSS Ruby 1, 5.1), which is kept where isolation changes no order. */
static GLAYINLINE_UnicodeBidi ruby_bidi(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool bidi) {
  const GMARK_CSS_Value * v = get(s, env->p.unicode_bidi);
  if (glay__ruby_role_of(env->flow, s) == GLAY_RUBY_NONE) {
    return bidi_kind(env, s);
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

/* The direction a box's embedding, override or isolate opens in: its used direction (`ltr` under upright). */
static GLAYINLINE_SpanDirection span_direction(const GMARK_CSS_Computed_Style * s) {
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
      (r = deliver(read_dominant(env, style), refuse, user, error)) != GLAY_OK ||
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
     direction from its text (paragraph_make()). What an inline box's own value would do inside one of those is the
     box tree's bidi check (context.c). */
  /* Lines in columns (CSS Writing Modes 4, 3): layout-inline measures each run and box of a column about its own
     dominant baseline and aligns it by its parent's, as in a row (CSS Inline 3, 3.1 and 4); text-box-trim trims the
     first and last columns on their block-start and block-end sides (glayinline_text_box_trim()), text-fit scales
     along the column, and the line height quirks are given to it as in a row. */
  (void)flow;
  if ((r = deliver(read_align(env, style, &align, &last), refuse, user, error)) != GLAY_OK ||
      (r = deliver(read_indent(env, style, &zero, &indent, &hanging, &each, NULL), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

static double used_line_height(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GLAY_FontEntry * f,
    double size, bool * clamped);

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
  /* In a row or a column alike, layout-inline aligns its object by the baseline layout gives it (atom_object(): its
     content's, or one synthesized from its margin box, CSS Inline 3, Appendix A.3) on its parent's, shifted as its own
     vertical-align and the boxes it is in say, and layout places it where layout-inline put it (atom_on_line()). A
     baseline of its content of another kind than layout keeps is refused where it is laid out (emit_lines()). */
  (void)container;
  (void)parent;
  (void)shifted_box;
  return GLAY_OK;
}

/* Whether a style's inline-axis border or padding, and with `margins` its margins, are nonzero at either end. */
static bool inline_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool margins) {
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
    if (glay_unit_cmp(pad.inline_start, glay_unit_zero()) || glay_unit_cmp(pad.inline_end, glay_unit_zero()) ||
        glay_unit_cmp(bor.inline_start, glay_unit_zero()) || glay_unit_cmp(bor.inline_end, glay_unit_zero()) ||
        (margins && (glay_unit_cmp(ms.value, glay_unit_zero()) || glay_unit_cmp(me.value, glay_unit_zero())))) {
      return true;
    }
  }
  return false;
}

bool glay__inline_has_edges(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow) {
  return inline_edges(env, style, flow, true);
}

bool glay__inline_quirk_applies(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  GMARK_CSS_Flow flow;
  if (!env->line_quirks) {
    return false;
  }
  flow = gmark_css_computed_flow(style);
  return !inline_edges(env, style, &flow, false);
}

bool glay__inline_cloned(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return cloned(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box));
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
/* What a span of a paragraph is (glay__inline_run_view()). */
typedef struct SpanMeta {
  size_t start, end;
  uint8_t kind; /* a GLAY_InlineSpanKind */
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style; /* the style its text is set in, a box's (so it lasts as they do); NULL: none, or a
                                             `display: contents` element's, whose style lasts only as long as the build */
} SpanMeta;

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
  GLAY_TextStore store; /* what the span styles' text properties point to (features, locations, annotations) */
  GLAYINLINE_TextStyle strut;
  GLAYINLINE_InlineBox * boxes; /* the paragraph's inline boxes (Build::tree), in the options; NULL none */
  size_t box_count;
  /* The decorating boxes of each span (glay__inline_run_decorations()): span i's are decos[deco_start[i]] up to
     decos[deco_start[i + 1]]. NULL: none at all. */
  GLAY_InlineDecoration * decos;
  size_t * deco_start;
  size_t deco_spans; /* how many spans deco_start covers */
  /* For each span, the text run's box it is, NULL where it is no box's text: what a line's text is hit and painted as
     (glay__inline_text_runs()). NULL for a paragraph layout makes for itself (a mark, a letter, an annotation). */
  const GLAY_Box ** span_boxes;
  size_t span_box_count;
  /* For each span, what it is and its box (glay__inline_run_view()), and where it begins and ends in `text`: the bytes of
     the text of a text run are those of the run's box's text. NULL for a paragraph layout makes for itself. */
  struct SpanMeta * meta;
  size_t meta_count;
  bool first_line; /* the paragraph is the block's first line's, set in its ::first-line (Build::first) */
  /* For each of the paragraph's annotations, the box of the ruby annotation and of its annotation container (NULL where
     it has none, or for an emphasis mark); NULL where it has no annotations (ruby_make()). */
  const GLAY_Box ** ann_box, ** ann_container;
  /* A line laid again at its `text-fit` factor (fit_lines()): the paragraph's holder, held, whose text, objects,
     decorations and span data this one's point into; this one owns only its paragraph, layout and spans. NULL: none. */
  struct Holder * base;
  /* For each of the paragraph's annotations (GLAYINLINE_ParagraphOptions::annotations), the index of its ruby
     annotation in Build::ruby, SIZE_MAX for an emphasis mark (ruby_make()); NULL when it has no ruby. */
  size_t * ruby_of;
  size_t ruby_of_count;
  /* The block overflow ellipsis's bytes in `text` (ellipsis_make()); equal: none. */
  size_t mark_start, mark_end;
  /* Each leader()'s string laid out, one copy (leader_object()). */
  struct Leader * leaders;
  size_t leader_count, leader_cap;
} Holder;

/* A leader()'s string (CSS Generated Content 3, leaders) as a paragraph of its own, one line: what each copy draws. */
typedef struct Leader {
  size_t byte; /* its object's U+FFFC in the line's paragraph */
  char * text;
  size_t length;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
} Leader;

static void holder_release(void * p) {
  Holder * h = (Holder *)p;
  if (!h || gcu_atomic_size_fetch_sub(&h->refs, 1) != 1) {
    return;
  }
  if (h->laid_out) {
    glayinline_layout_free(&h->layout);
  }
  glayinline_paragraph_free(h->paragraph);
  if (h->base) {
    h->a->free_fn(h->a->ctx, h->spans);
    h->a->free_fn(h->a->ctx, h->boxes);
    holder_release(h->base);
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
  h->a->free_fn(h->a->ctx, h->spans);
  h->a->free_fn(h->a->ctx, h->boxes);
  h->a->free_fn(h->a->ctx, h->objects);
  glay__text_store_free(&h->store);
  h->a->free_fn(h->a->ctx, h->decos);
  h->a->free_fn(h->a->ctx, h->deco_start);
  h->a->free_fn(h->a->ctx, (void *)h->span_boxes);
  h->a->free_fn(h->a->ctx, h->meta);
  h->a->free_fn(h->a->ctx, (void *)h->ann_box);
  h->a->free_fn(h->a->ctx, (void *)h->ann_container);
  h->a->free_fn(h->a->ctx, h);
}

/* A `text-overflow` mark (CSS Overflow 4) laid out: its text as a paragraph of its own (mark_lay()), one line. Shared by
   the line fragments it marks, one reference each. */
typedef struct OverflowMark {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * a;
  char * text;
  size_t length;
  GLAYINLINE_Paragraph * paragraph;
  GLAYINLINE_Layout layout;
  double advance;
} OverflowMark;

static void overflow_mark_release(OverflowMark * m) {
  if (!m || gcu_atomic_size_fetch_sub(&m->refs, 1) != 1) {
    return;
  }
  glayinline_layout_free(&m->layout);
  glayinline_paragraph_free(m->paragraph);
  m->a->free_fn(m->a->ctx, m->text);
  m->a->free_fn(m->a->ctx, m);
}

/* What a line's fragment carries: its paragraph, held, and which line of it it is; and where `text-overflow` marks it,
   what it does at each edge (low: the smaller coordinate along the line), each edge's mark held, and the clusters it
   hides (owned). */
typedef struct LineRef {
  Holder * h;
  size_t line;
  GLAYINLINE_TextOverflowEdge low, high;
  OverflowMark * low_mark, * high_mark;
  GLAYINLINE_HiddenCluster * hidden;
  size_t hidden_count;
  /* The clusters `position: relative` moves along the line, where the line is marked (owned). */
  GLAYINLINE_ClusterExtent * moved;
  size_t moved_count;
  /* How far `position: relative` moves each run's text (CSS Positioned Layout 3, 3.3), one per run of the line, in the
     line's flow; NULL where none is moved. */
  GLAY_LogicalOffset * run_moved;
  GLAY_LogicalOffset * ann_moved; /* and each ruby annotation's, one per annotation of the line; NULL likewise */
  struct OverflowJudged * judged; /* a line judged again where it is placed (overflow_judge()); owned */
  bool suppressed; /* the line is visually suppressed (a line clamp's, or after a block ellipsis's) */
  bool phantom;    /* CSS 2 §9.4.2 */
} LineRef;

/* An atomic inline of a line that `text-overflow` judges by where it is seen: its cluster, and where the line put its
   margin box, along it. */
typedef struct OverflowAtom {
  const GLAY_Box * box;
  const GLAY_Fragment * fragment; /* as laid out; kept by the block's atoms while its line is made */
  size_t start;
  double at, advance;
} OverflowAtom;

/* What a line is judged again from: what layout-inline was asked, the marks either edge would take, and the atomic
   inlines whose transforms move them. */
typedef struct OverflowJudged {
  GLAYINLINE_TextOverflowOptions o;
  OverflowMark * low, * high;
  size_t count;
  OverflowAtom atoms[];
} OverflowJudged;

static void lineref_release(void * p) {
  LineRef * ref = (LineRef *)p;
  Holder * h = ref->h;
  overflow_mark_release(ref->low_mark);
  overflow_mark_release(ref->high_mark);
  if (ref->judged) {
    overflow_mark_release(ref->judged->low);
    overflow_mark_release(ref->judged->high);
    h->a->free_fn(h->a->ctx, ref->judged);
  }
  h->a->free_fn(h->a->ctx, ref->hidden);
  h->a->free_fn(h->a->ctx, ref->moved);
  h->a->free_fn(h->a->ctx, ref->run_moved);
  h->a->free_fn(h->a->ctx, ref->ann_moved);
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

bool glay__inline_fragment_mark(const GLAY_Fragment * fragment, size_t * start, size_t * end) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l;
  if (!h || h->mark_start == h->mark_end) {
    return false;
  }
  l = &ref->h->layout.lines[ref->line];
  if (l->start > h->mark_start || l->end < h->mark_end) {
    return false;
  }
  if (start) {
    *start = h->mark_start;
  }
  if (end) {
    *end = h->mark_end;
  }
  return true;
}

const GLAYINLINE_Line * glay__inline_fragment_leader(const GLAY_Fragment * fragment, size_t byte, const char ** text,
    size_t * length) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  for (size_t i = 0; h && i < h->leader_count; i++) {
    if (h->leaders[i].byte == byte) {
      if (text) {
        *text = h->leaders[i].text;
      }
      if (length) {
        *length = h->leaders[i].length;
      }
      return &h->leaders[i].layout.lines[0];
    }
  }
  return NULL;
}

bool glay__inline_fragment_text_overflow(const GLAY_Fragment * fragment, GLAY_InlineTextOverflow * out) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const OverflowMark * marks[2];
  GLAY_InlineOverflowMark * edges[2];
  memset(out, 0, sizeof *out);
  if (!ref || !(ref->low.marked || ref->high.marked)) {
    return false;
  }
  marks[0] = ref->low.marked ? ref->low_mark : NULL;
  marks[1] = ref->high.marked ? ref->high_mark : NULL;
  edges[0] = &out->low;
  edges[1] = &out->high;
  for (int i = 0; i < 2; i++) {
    if (marks[i]) {
      edges[i]->marked = true;
      edges[i]->pos = i ? ref->high.mark_pos : ref->low.mark_pos;
      edges[i]->line = &marks[i]->layout.lines[0];
      edges[i]->text = marks[i]->text;
      edges[i]->length = marks[i]->length;
    }
  }
  out->hidden = ref->hidden;
  out->hidden_count = ref->hidden_count;
  return true;
}

const GLAYINLINE_Line * glay__inline_fragment_letter(const GLAY_Fragment * fragment, const char ** text, size_t * length) {
  const GLAY_Box * b = glay_fragment_box(fragment);
  /* (A box's fragment carries a line only where it is an initial letter's: letter_on_line().) */
  const LineRef * ref = b ? (const LineRef *)glay__fragment_attachment(fragment) : NULL;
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

/* How far `moved[j]` (LineRef::run_moved, LineRef::ann_moved) is, physically (x toward the right, y down), as the line's
   flow has it. */
static void displacement(const GLAY_LogicalOffset * moved, const GMARK_CSS_Flow * flow, size_t j, double * dx, double * dy) {
  double along = 0, across = 0;
  if (moved) {
    /* The line's flow's offset as a physical one: toward its inline end and its block end. */
    along = (far_start(flow) ? -1 : 1) * glay_unit_to_px(moved[j].inline_offset);
    across = glay_unit_to_px(moved[j].block_offset);
  }
  if (!vertical_flow(flow)) {
    *dx = along;
    *dy = across;
  }
  else {
    *dx = gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? across : -across;
    *dy = along;
  }
}

/* Run `j`'s rectangle in the line fragment's physical px, before it is moved: along the line its advance, across it its
   face's ascent and descent about the baseline it is set on (halved about a central one). */
static void run_rect(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l, const GLAYINLINE_LineRun * run, double * x,
    double * y, double * w, double * ht) {
  if (!vertical_flow(flow)) {
    /* In a row a glyph's pen is on its run's alphabetic baseline, shifts included. */
    *x = run->pos;
    *w = run->advance;
    *y = (run->glyph_count ? run->glyphs[0].pen_y : l->baseline) - l->box.y - run->ascent;
    *ht = run->ascent + run->descent;
  }
  else {
    double axis = (run->glyph_count ? run->glyphs[0].pen_x : l->baseline) - l->box.x, over = run->ascent, under = run->descent;
    if (central_flow(flow)) {
      over = under = (run->ascent + run->descent) / 2;
    }
    if (run->combined) { /* laid across the column: it stands on the column's axis */
      axis = l->baseline - l->box.x;
    }
    *x = axis - (over_right(flow) ? under : over);
    *w = over + under;
    *y = run->pos;
    *ht = run->advance;
  }
}

void glay__inline_text_runs(const GLAY_Fragment * fragment, GLAY_InlineTextRunFn fn, void * ctx) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? ref->h : NULL;
  const GMARK_CSS_Flow * flow;
  const GLAYINLINE_Line * l;
  if (!h || !h->span_boxes) {
    return;
  }
  flow = glay_fragment_flow(fragment);
  l = &h->layout.lines[ref->line];
  for (size_t j = 0; j < l->run_count; j++) {
    const GLAYINLINE_LineRun * run = &l->runs[j];
    const GLAY_Box * box = run->span < h->span_box_count ? h->span_boxes[run->span] : NULL;
    double x, y, w, ht, dx, dy;
    if (!box || !run->glyph_count || run->ellipsis || run->hyphen) {
      continue;
    }
    run_rect(flow, l, run, &x, &y, &w, &ht);
    displacement(ref->run_moved, flow, j, &dx, &dy);
    fn(ctx, box, x + dx, y + dy, w, ht);
  }
}

bool glay__inline_line_view(const GLAY_Fragment * fragment, GLAY_InlineLineView * out) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  memset(out, 0, sizeof *out);
  if (!ref || !h->meta) {
    return false;
  }
  out->line = &ref->h->layout.lines[ref->line];
  out->text = ref->h->text;
  out->length = ref->h->text_length;
  out->first_line = h->first_line;
  out->suppressed = ref->suppressed;
  out->phantom = ref->phantom;
  out->annotation_count = h->ruby_of_count;
  return true;
}

bool glay__inline_run_view(const GLAY_Fragment * fragment, size_t j, GLAY_InlineRunView * out) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l;
  const GLAYINLINE_LineRun * run;
  const GMARK_CSS_Flow * flow;
  memset(out, 0, sizeof *out);
  if (!ref || !h->meta) {
    return false;
  }
  l = &ref->h->layout.lines[ref->line];
  if (j >= l->run_count) {
    return false;
  }
  run = &l->runs[j];
  flow = glay_fragment_flow(fragment);
  out->run = run;
  if (run->ellipsis) {
    out->kind = GLAY_INLINE_SPAN_TRUNCATION;
  }
  else if (run->hyphen) {
    out->kind = GLAY_INLINE_SPAN_HYPHEN;
  }
  else if (run->span < h->meta_count) {
    out->kind = (GLAY_InlineSpanKind)h->meta[run->span].kind;
    out->box = h->meta[run->span].box;
    out->style = h->meta[run->span].style;
    out->span_start = h->meta[run->span].start;
    out->span_end = h->meta[run->span].end;
  }
  else {
    out->kind = GLAY_INLINE_SPAN_OTHER;
  }
  run_rect(flow, l, run, &out->x, &out->y, &out->width, &out->height);
  displacement(ref->run_moved, flow, j, &out->dx, &out->dy);
  /* Where the run's own origin is: a row's line box begins at its top, a column's at its left. */
  out->origin_x = vertical_flow(flow) ? l->box.x : 0;
  out->origin_y = vertical_flow(flow) ? 0 : l->box.y;
  return true;
}

bool glay__inline_annotation_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineAnnotationView * out) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l;
  memset(out, 0, sizeof *out);
  if (!ref || !h->meta) {
    return false;
  }
  l = &ref->h->layout.lines[ref->line];
  if (i >= l->annotation_count) {
    return false;
  }
  out->annotation = &l->annotations[i];
  {
    size_t index = l->annotations[i].annotation_index;
    if (index < h->ruby_of_count && h->ann_box) {
      out->box = out->last = h->ann_box[index];
      out->container = h->ann_container[index];
    }
    if (out->annotation->part_count) {
      index = out->annotation->parts[out->annotation->part_count - 1].annotation_index;
      if (index < h->ruby_of_count && h->ann_box && h->ann_box[index]) {
        out->last = h->ann_box[index];
      }
    }
  }
  {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(fragment);
    out->origin_x = vertical_flow(flow) ? l->box.x : 0;
    out->origin_y = vertical_flow(flow) ? 0 : l->box.y;
    out->x = out->annotation->box.x - out->origin_x;
    out->y = out->annotation->box.y - out->origin_y;
    out->width = out->annotation->box.width;
    out->height = out->annotation->box.height;
    displacement(ref->ann_moved, flow, i, &out->dx, &out->dy);
  }
  return true;
}

bool glay__inline_span_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineSpanView * out) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  memset(out, 0, sizeof *out);
  if (!h || !h->meta || i >= h->meta_count) {
    return false;
  }
  out->kind = (GLAY_InlineSpanKind)h->meta[i].kind;
  out->box = h->meta[i].box;
  out->start = h->meta[i].start;
  out->end = h->meta[i].end;
  return true;
}

size_t glay__inline_span_count(const GLAY_Fragment * fragment) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  return h && h->meta ? h->meta_count : 0;
}

static GLAY_Result to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error);

GLAY_Result glay__inline_decoration_layout(const GLAY_Fragment * fragment, size_t start, size_t end,
    GLAYINLINE_DecorationLine kind, double offset, double thickness, GLAYINLINE_DecorationSkipInk skip_ink,
    GLAYINLINE_DecorationLayout * out, GLAY_Error * error) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  if (!ref) {
    return fail(error, GLAY_ERR_INVALID, "The fragment is not a line's", "fragment");
  }
  memset(&ie, 0, sizeof ie);
  lr = glayinline_paragraph_decoration_layout(ref->h->paragraph, &ref->h->layout, start, end, kind, offset, thickness,
      skip_ink, out, &ie);
  return lr == GLAYINLINE_OK ? GLAY_OK : to_glay(lr, &ie, error);
}

size_t glay__inline_run_of_byte(const GLAY_Fragment * fragment, size_t byte) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const GLAYINLINE_Line * l;
  if (!ref) {
    return SIZE_MAX;
  }
  l = &ref->h->layout.lines[ref->line];
  for (size_t j = 0; j < l->run_count; j++) {
    if (!l->runs[j].ellipsis && !l->runs[j].hyphen && l->runs[j].start <= byte && byte < l->runs[j].end) {
      return j;
    }
  }
  return SIZE_MAX;
}

const GLAY_InlineDecoration * glay__inline_run_decorations(const GLAY_Fragment * fragment, size_t run, size_t * count) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const GLAYINLINE_Line * l;
  size_t span;
  *count = 0;
  if (!ref || !ref->h->deco_start) {
    return NULL;
  }
  l = &ref->h->layout.lines[ref->line];
  if (run >= l->run_count || (span = l->runs[run].span) >= ref->h->deco_spans) {
    return NULL;
  }
  *count = ref->h->deco_start[span + 1] - ref->h->deco_start[span];
  return *count ? &ref->h->decos[ref->h->deco_start[span]] : NULL;
}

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

/* ---- ruby (CSS Ruby 1; the structure is ruby.c's) ---- */

/* A base a spanning annotation is over: where its column begins (in ruby_verdict_at(), its base's index in the plan;
   then a span of the paragraph, or a byte of the text of the annotation it is nested in) and the base's own
   `ruby-align`. */
typedef struct RubyCol {
  size_t at;
  GLAYINLINE_AnnotationAlign align;
} RubyCol;

/* An out-of-flow box in a ruby annotation's text: where it stands in that text, as glayinline_layout_annotation_anchor()
   is asked. */
typedef struct AnnOof {
  const GLAY_Box * box;
  size_t at;     /* byte offset in the annotation's text */
  size_t in;     /* 1 + the index of the innermost box of the annotation's that holds it; 0: none */
  size_t before; /* how many of the annotation's boxes begin before it */
} AnnOof;

/* One ruby annotation of a paragraph, as layout-inline takes it (ruby_make()), with the boxes whose fragments it gives
   (ruby_on_line()). */
typedef struct RubyAnn {
  const GLAY_Box * box;       /* the annotation box; NULL: an anonymous annotation, which has no fragment */
  const GLAY_Box * container; /* its annotation container box; NULL: an anonymous one */
  const GMARK_CSS_Computed_Style * style; /* its text's */
  size_t base_first, base_last; /* its bases, in its plan */
  size_t span_first, span_end;  /* the spans of those bases, [first, end) (collect()) */
  char * text;                  /* its text, white space processed; owned */
  size_t length;
  GLAYINLINE_AnnotationPosition position;
  GLAYINLINE_AnnotationAlign align;
  GLAYINLINE_AnnotationAlign base_align; /* its bases' own ruby-align, where `base_align_set` (it is not `align`) */
  bool base_align_set;
  bool merge, merge_auto;       /* its level's ruby-merge: merge, auto */
  RubyCol * cols;               /* over more than one base: each base's column; owned */
  size_t col_count;
  size_t plan;                  /* which ruby of the paragraph it is in (ruby_collect()) */
  size_t segment, level;        /* in its plan */
  size_t base_elem, base_anon;  /* its base's box (ruby_collect()): Elem, or anonymous box; SIZE_MAX none */
  const GMARK_CSS_Computed_Style * parent_style; /* its annotation container's (an anonymous one's: the ruby's) */
  GLAYINLINE_RubyOverhang overhang;
  bool hidden;                  /* `visibility: collapse` (CSS Ruby 1, 2.4), or its text is its base's (ruby_same_text()) */
  bool own_text;                /* its text is not its base's, whatever layout-inline finds (ruby_same_text()) */
  bool white_space;             /* inter-annotation white space (GLAY_RubyAnnotation::white_space) */
  bool emphasis;                /* emphasis marks over some of its text (its spans' styles'), its last children in
                                   layout-inline */
  /* The annotations of the rubies nested in it (CSS Ruby 1, 2.2), layout-inline's children of it, in order of their
     base ranges; owned. */
  struct RubyAnn * children;
  size_t child_count;
  size_t start, end;            /* a nested one's: its bases' bytes in its parent's text */
  size_t in_box;                /* a nested one's: 1 + the index of the box of its parent's its first base's text is in */
  size_t on_box;                 /* a nested one's: its base_box, 1 + the index of its base's box; 0: none */
  /* Its content as layout-inline's annotation holds it (ann_content()): the spans of its text, and the boxes over it,
     each after the box it is in; owned. */
  struct AnnSpan * spans;
  size_t span_count;
  struct AnnBox * boxes;
  size_t box_count;
  AnnOof * oofs; /* the out-of-flow boxes in its text; owned */
  size_t oof_count;
} RubyAnn;

/* A box over an annotation's text (GLAYINLINE_Annotation::boxes): the annotation box itself, an inline box in it, a
   nested ruby's ruby container, base container or base box, or an anonymous box round text whose white space is other
   than the box it is in says (a `display: contents` element's, which generates no box: CSS Text 3, 4.1.1 and 5.1 read
   white space per box, and layout-inline per box too). */
typedef enum AnnBoxKind {
  ANN_BOX_OWN,    /* the annotation box */
  ANN_BOX_INLINE, /* an inline box in it */
  ANN_BOX_RUBY,   /* a nested ruby's ruby container */
  ANN_BOX_BC,     /* its base container: no margin, border or padding (CSS Ruby 1, "Styling Ruby Boxes") */
  ANN_BOX_BASE,   /* a base of it */
  ANN_BOX_ANON    /* anonymous: no edges, no strut, no fragment. Round text whose white space is other than its box's, or
                     a nested ruby's anonymous ruby container, base container or base */
} AnnBoxKind;

typedef struct AnnBox {
  const GLAY_Box * box; /* NULL: ANN_BOX_ANON */
  const GMARK_CSS_Computed_Style * style;
  AnnBoxKind kind;
  size_t parent;        /* 1 + the index of the box it is in; 0: none */
  size_t start, end;    /* its bytes of the text */
  WhiteSpace ws;
} AnnBox;

/* A span of an annotation's text (GLAYINLINE_Annotation::spans): text in its style, a forced line break's segment break,
   or an atomic inline's U+FFFC in the style of the box it is in. */
typedef struct AnnSpan {
  size_t start, end;
  const GMARK_CSS_Computed_Style * style;
  size_t box;            /* 1 + the index of the innermost box it is in; 0: none */
  const GLAY_Box * atom; /* an atomic inline's box; NULL: text */
  size_t atom_index;     /* that atomic inline's among Build::atoms (ruby_collect()); SIZE_MAX not found */
  bool own_shift;        /* its object is set off the baseline of the box it is in (atom_object()) */
  bool empty;            /* the U+FFFC of an empty base of a nested ruby: an object of no advance (empty_bases()) */
  const GLAYINLINE_InlineObject * object; /* its object as layout-inline was given it (ruby_desc()); NULL none */
} AnnSpan;

/* Releases what annotation `x` owns (its text, its nested annotations, its spans and boxes), leaving it empty. */
static void ruby_ann_free(const GLAY_Allocator * a, RubyAnn * x) {
  for (size_t i = 0; i < x->child_count; i++) {
    ruby_ann_free(a, &x->children[i]);
  }
  a->free_fn(a->ctx, x->children);
  a->free_fn(a->ctx, x->cols);
  a->free_fn(a->ctx, x->spans);
  a->free_fn(a->ctx, x->boxes);
  a->free_fn(a->ctx, x->text);
  a->free_fn(a->ctx, x->oofs);
  x->oofs = NULL;
  x->oof_count = 0;
  x->children = NULL;
  x->cols = NULL;
  x->col_count = 0;
  x->spans = NULL;
  x->boxes = NULL;
  x->text = NULL;
  x->child_count = x->span_count = x->box_count = x->length = 0;
}

/* The character of UTF-8 text `t` that ends at `end` (0 at its start). */
static uint32_t char_before(const char * t, size_t end) {
  uint32_t cp = 0;
  size_t k;
  if (!end) {
    return 0;
  }
  k = end - 1;
  while (k && ((unsigned char)t[k] & 0xC0) == 0x80) {
    k--;
  }
  guni_utf8_decode(t + k, end - k, &cp, NULL);
  return cp;
}

/* Whether spaces and tabs collapse under `c` (CSS Text 3, 4.1.1). */
static bool spaces_collapse(GLAYINLINE_WhiteSpaceCollapse c) {
  return c == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS || c == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE;
}

/* An annotation's text with its forced line breaks converted (in place; the new length in `*n`). CSS Ruby 1, 2.2:
   "Convert all forced line breaks inside ruby annotations (regardless of 'white-space' value) as defined for collapsible
   segment breaks in CSS Text Level 3 § 4.1.2". A br is one, held in the text as a segment break (glay__ruby_text()),
   and so is a segment break the white space of the box it is in keeps. layout-inline sets each character under the
   white space of the box it is in (GLAYINLINE_InlineBox::white_space_collapse, ruby_desc()): where that is `discard` it
   drops every segment break as it does in the paragraph, and nothing is left to do here. Elsewhere each run of segment
   breaks is one (CSS Text 3, 4.1.1 phase I: a collapsible segment break after another is removed); "Any sequence of
   collapsible spaces and tabs immediately preceding or following a segment break is removed", each space or tab
   collapsible as the white space of the box it is in says (`collapse` and `preserve-breaks`; under `collapse` this is
   the text layout-inline would make of it, so it is made here whichever of the two it is under); and the break is made
   a space, or removed by the rule layout-inline applies to every segment break (glayinline_segment_break_removed(), in
   the annotation's content language `lang`), or removed at the annotation's start or end, where it is a collapsible
   space at the start or end of its line (phase II). `mode` (n long): each byte's white-space-collapse, kept in step
   with the text made (each byte of it the mode it came from, a break's space its break's); NULL: `s`'s for all. */
static Verdict ruby_space(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_ContentLanguage lang, char * t,
    size_t * n, size_t * map, GLAYINLINE_WhiteSpaceCollapse * mode) {
  WhiteSpace ws;
  Verdict v = read_white_space(env, s, &ws);
  size_t o = 0, i = 0, n0 = *n;
  /* `map` (n + 1 long, or NULL): where each byte, and the end, is in the text made. */
  for (size_t k = 0; map && k <= n0; k++) {
    map[k] = k;
  }
  if (!taken(v)) {
    return v;
  }
  while (i < *n) {
    GLAYINLINE_WhiteSpaceCollapse mi = mode ? mode[i] : ws.collapse;
    uint32_t after = 0;
    if ((t[i] != '\n' && t[i] != '\r') || mi == GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD) {
      if (map) {
        map[i] = o;
      }
      if (mode) {
        mode[o] = mi;
      }
      t[o++] = t[i++];
      continue;
    }
    size_t run = i; /* the run of breaks, and the white space they collapse with, from `run` to `i` */
    while (i < *n) {
      GLAYINLINE_WhiteSpaceCollapse mk = mode ? mode[i] : ws.collapse;
      bool brk = (t[i] == '\n' || t[i] == '\r') && mk != GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD;
      if (!brk && !(spaces_collapse(mk) && (t[i] == ' ' || t[i] == '\t'))) {
        break;
      }
      i++;
    }
    while (o && (t[o - 1] == ' ' || t[o - 1] == '\t') && spaces_collapse(mode ? mode[o - 1] : ws.collapse)) {
      o--;
    }
    if (map) {
      /* What begins at the run begins with the space it becomes; what begins inside it, after that space. */
      map[run] = o;
    }
    if (i < *n) {
      guni_utf8_decode(t + i, *n - i, &after, NULL);
    }
    if (o && i < *n && !glayinline_segment_break_removed(char_before(t, o), after, lang)) {
      if (mode) {
        mode[o] = mi;
      }
      t[o++] = ' ';
    }
    for (size_t k = run + 1; map && k < i; k++) {
      map[k] = o;
    }
  }
  *n = o;
  if (map) {
    /* The spaces removed before a break begin where the break's space does: what begins at one is no later than what
       follows it. */
    map[n0] = o;
    for (size_t k = n0; k-- > 0;) {
      map[k] = map[k] > map[k + 1] ? map[k + 1] : map[k];
    }
  }
  return ok_verdict();
}


static const GMARK_CSS_Computed_Style * box_style(const GLAY_Box * b) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(b);
}

/* A ruby box's style: on the first formatted line (`line`), its style there as box generation made it (gen_line.c,
   first_line_styles(): inherited from the ::first-line), where it has one (set_in()); else its own. */
static const GMARK_CSS_Computed_Style * style_on(bool line, const GLAY_Box * b) {
  const void * l = line ? glay__box_line_style(b) : NULL;
  return l ? (const GMARK_CSS_Computed_Style *)l : box_style(b);
}

/* The ruby container's style: its box's, or for an anonymous one its parent's (an anonymous box inherits it). */
static const GMARK_CSS_Computed_Style * ruby_style(const GLAY_RubyPlan * plan, bool line) {
  return style_on(line, plan->ruby ? plan->ruby : glay_box_parent(plan->first));
}

/* A base's style (an anonymous base's is its parent's), and an annotation's text's (an anonymous one's, its
   container's), and the style of a level's annotation container. */
static const GMARK_CSS_Computed_Style * base_style(const GLAY_RubyPlan * plan, const GLAY_RubyBase * base, bool line) {
  return base->kind == GLAY_RUBY_BASE_BOX ? style_on(line, base->first)
         : base->container               ? style_on(line, base->container)
                                         : ruby_style(plan, line);
}

static const GMARK_CSS_Computed_Style * annotation_style(const GLAY_RubyPlan * plan, const GLAY_RubyAnnotation * a, bool line) {
  return a->box ? style_on(line, a->box) : a->container ? style_on(line, a->container) : ruby_style(plan, line);
}

static const GMARK_CSS_Computed_Style * level_style(const GLAY_RubyPlan * plan, const GLAY_RubyAnnotation * a, bool line) {
  return a->container ? style_on(line, a->container) : ruby_style(plan, line);
}

static Verdict read_ruby_align(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_AnnotationAlign * out) {
  const GMARK_CSS_Value * v = get(s, env->p.ruby_align);
  *out = glay__is_keyword(v, "start")           ? GLAYINLINE_ANNOTATION_ALIGN_START
         : glay__is_keyword(v, "center")        ? GLAYINLINE_ANNOTATION_ALIGN_CENTER
         : glay__is_keyword(v, "space-between") ? GLAYINLINE_ANNOTATION_ALIGN_SPACE_BETWEEN
                                                : GLAYINLINE_ANNOTATION_ALIGN_SPACE_AROUND;
  if (!glay__is_keyword(v, "space-around") && *out == GLAYINLINE_ANNOTATION_ALIGN_SPACE_AROUND) {
    /* CSS Ruby 1, `ruby-align`: start | center | space-between | space-around. */
    return impossible("markup gave a ruby-align that is not a keyword of it", "ruby-align");
  }
  return ok_verdict();
}

/* `ruby-position` (CSS Ruby 1, 4.1): [ alternate || [ over | under ] ] | inter-character. `inter-character` is `over`
   in a vertical writing mode; in a horizontal one it makes inter-character annotations (4.1.1), each set vertical-rl
   in a column of its own right of its base, which layout-inline lays out (GLAYINLINE_LineAnnotation::vertical). */
static Verdict read_ruby_position(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool vertical,
    GLAYINLINE_AnnotationPosition * out) {
  const GMARK_CSS_Value * v = get(s, env->p.ruby_position);
  bool alt = false, over = false, under = false, inter = false, other = false;
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; v && i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "alternate")) {
      alt = true;
    }
    else if (glay__is_keyword(k, "over")) {
      over = true;
    }
    else if (glay__is_keyword(k, "under")) {
      under = true;
    }
    else if (glay__is_keyword(k, "inter-character")) {
      inter = true;
    }
    else {
      other = true;
    }
  }
  if (!v || other || (over && under) || (inter && (alt || over || under)) || !(alt || over || under || inter)) {
    return impossible("markup gave a ruby-position that is not a value of it", "ruby-position");
  }
  *out = inter && !vertical          ? GLAYINLINE_ANNOTATION_INTER_CHARACTER
         : inter || (over && !alt) ? GLAYINLINE_ANNOTATION_OVER
         : under && !alt         ? GLAYINLINE_ANNOTATION_UNDER
         : under                 ? GLAYINLINE_ANNOTATION_ALTERNATE_UNDER
                                 : GLAYINLINE_ANNOTATION_ALTERNATE;
  return ok_verdict();
}

/* Whether a style's ruby-merge merges (`merge` or `auto`), and its ruby-overhang. */
static Verdict read_ruby_level(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool * merges, bool * automatic,
    GLAYINLINE_RubyOverhang * overhang) {
  const GMARK_CSS_Value * m = get(s, env->p.ruby_merge), * o = get(s, env->p.ruby_overhang);
  if (!glay__is_keyword(m, "separate") && !glay__is_keyword(m, "merge") && !glay__is_keyword(m, "auto")) {
    return impossible("markup gave a ruby-merge that is not a keyword of it", "ruby-merge");
  }
  /* CSS Ruby 1, `ruby-overhang`: auto | spaces (`none` is a legacy alias of `spaces`, which markup writes as it). */
  if (!glay__is_keyword(o, "auto") && !glay__is_keyword(o, "spaces") && !glay__is_keyword(o, "none")) {
    return impossible("markup gave a ruby-overhang that is not a keyword of it", "ruby-overhang");
  }
  /* CSS Ruby 1, 4.2: `merge` sets a level's annotations as one; `auto` leaves it to the UA, and layout-inline merges
     them where any is wider than its base (GLAYINLINE_Annotation::merge_auto). */
  *merges = !glay__is_keyword(m, "separate");
  *automatic = glay__is_keyword(m, "auto");
  /* `auto` leaves "whether, how much, and under which conditions to overhang" to the UA, as long as the overhang causes
     no "collisions between the neighboring content and the ruby container's annotation boxes or its overlapped base's
     contents" (CSS Ruby 1, 5.1). layout-inline's GLAYINLINE_RUBY_OVERHANG_AUTO hangs each side by at most half a
     character of the annotation (the 0.5ic of JIS X 4051 that section names) or half the neighbor, and never over a
     space, an object, annotated text, a bidirectional level change, a line's edge or text that reaches further toward the
     ruby than the base does, which is Chromium's limit. `spaces` may overlap adjacent spaces only, and AUTO hangs over
     none, so it is laid out as no overhang, which that value allows. */
  *overhang = glay__is_keyword(o, "auto") ? GLAYINLINE_RUBY_OVERHANG_AUTO : GLAYINLINE_RUBY_OVERHANG_NONE;
  return ok_verdict();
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

/* The direction of the first strong character of `t`, what an isolate holds passed over (UAX #9, P2): 1 right to left,
   0 left to right, -1 none. */
static int first_strong(const char * t, size_t n) {
  size_t isolates = 0;
  for (size_t i = 0; t && i < n;) {
    uint32_t cp = 0;
    size_t m = guni_utf8_decode(t + i, n - i, &cp, NULL);
    GUNI_BidiClass k = guni_bidi_class(cp);
    i += m ? m : 1;
    if (k == GUNI_BIDI_LRI || k == GUNI_BIDI_RLI || k == GUNI_BIDI_FSI) {
      isolates++;
    }
    else if (k == GUNI_BIDI_PDI) {
      isolates -= isolates ? 1 : 0;
    }
    else if (!isolates && (k == GUNI_BIDI_L || k == GUNI_BIDI_R || k == GUNI_BIDI_AL)) {
      return k != GUNI_BIDI_L;
    }
  }
  return -1;
}

/* ---- an annotation's content: its text, its boxes and atomic inlines, and the rubies nested in it ---- */

typedef struct RubyBuf {
  char * t;
  size_t n, cap;
} RubyBuf;

static GLAY_Result buf_put(const GLAY_InlineEnv * env, RubyBuf * b, const char * t, size_t n, GLAY_Error * error) {
  if (n > SIZE_MAX - 1 - b->n || (uint64_t)(b->n + n) > env->max_text_bytes) {
    return fail(error, GLAY_ERR_LIMIT, "A ruby annotation has more text than the limit allows", "max_text_bytes");
  }
  if (b->n + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap : 32;
    char * grown;
    while (cap < b->n + n + 1) {
      cap = cap > SIZE_MAX / 2 ? b->n + n + 1 : cap * 2;
    }
    if (!(grown = (char *)env->a->realloc_fn(env->a->ctx, b->t, cap))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a ruby annotation", NULL);
    }
    b->t = grown;
    b->cap = cap;
  }
  memcpy(b->t + b->n, t, n);
  b->n += n;
  b->t[b->n] = 0;
  return GLAY_OK;
}

static GLAY_Result ruby_verdict_at(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, bool line, RubyAnn * out, unsigned depth,
    double * extent, Verdict * v, GLAY_Error * error);

/* Whether two styles set a ruby annotation's text alike (read_white_space()): the same, or `collapse` and
   `preserve-breaks`, which differ only in whether a segment break is a forced break, and in annotation text a forced
   break is a collapsible segment break whatever its white-space (CSS Ruby 1, 2.2, "Suppress line breaks"; ruby_space(),
   and layout-inline converts it alike), the spaces around it removed under either. */
static bool white_space_same(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * a, const GMARK_CSS_Computed_Style * b) {
  WhiteSpace wa, wb;
  read_white_space(env, a, &wa);
  read_white_space(env, b, &wb);
  bool loose_a = wa.collapse == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE || wa.collapse == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS;
  bool loose_b = wb.collapse == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE || wb.collapse == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS;
  return wa.no_wrap == wb.no_wrap && (wa.collapse == wb.collapse || (loose_a && loose_b));
}

/* What an annotation's content is being made into (ann_content()). */
typedef struct AnnMake {
  RubyBuf text;
  RubyAnn * kids;
  size_t kid_count, kid_cap;
  AnnBox * boxes;
  size_t box_count, box_cap;
  AnnSpan * spans;
  size_t span_count, span_cap;
  AnnOof * oofs;
  size_t oof_count, oof_cap;
  double extent; /* the most a nested ruby's annotations take, both sides together */
  bool line;     /* in the first formatted line's styles (style_on()) */
  unsigned depth;
  const GMARK_CSS_Computed_Style * as; /* the annotation's text's style */
} AnnMake;

/* Text `t` (`n` bytes, not 0) in style `style`, in box `box` (1 + its index; 0: none), an atomic inline's U+FFFC where
   `atom` is its box: a span of the annotation's text. */
static GLAY_Result span_put(const GLAY_InlineEnv * env, AnnMake * m, const char * t, size_t n, const GMARK_CSS_Computed_Style * style,
    size_t box, const GLAY_Box * atom, GLAY_Error * error) {
  GLAY_Result r = buf_put(env, &m->text, t, n, error);
  AnnSpan * s;
  if (r != GLAY_OK) {
    return r;
  }
  m->spans = (AnnSpan *)grow(env->a, m->spans, &m->span_cap, m->span_count + 1, sizeof *m->spans, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  s = &m->spans[m->span_count++];
  memset(s, 0, sizeof *s);
  s->start = m->text.n - n;
  s->end = m->text.n;
  s->style = style;
  s->box = box;
  s->atom = atom;
  s->atom_index = SIZE_MAX;
  return GLAY_OK;
}

/* Out-of-flow box `k` at byte `at` of the annotation's text, in box `cur`. */
static GLAY_Result oof_put(const GLAY_InlineEnv * env, AnnMake * m, const GLAY_Box * k, size_t at, size_t cur,
    GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  AnnOof * o;
  m->oofs = (AnnOof *)grow(env->a, m->oofs, &m->oof_cap, m->oof_count + 1, sizeof *m->oofs, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  o = &m->oofs[m->oof_count++];
  o->box = k;
  o->at = at;
  o->in = cur;
  o->before = m->box_count;
  return GLAY_OK;
}

/* The out-of-flow boxes from sibling `k` on to the next in-flow one, where the annotation's text has got to. */
static GLAY_Result ann_oofs(const GLAY_InlineEnv * env, AnnMake * m, const GLAY_Box * k, size_t cur, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (; k && r == GLAY_OK; k = glay_box_next_sibling(k)) {
    if (glay__inline_outside_marker(env, k)) {
      continue;
    }
    if (!glay__box_out_of_flow(k)) {
      break;
    }
    r = oof_put(env, m, k, m->text.n, cur, error);
  }
  return r;
}

/* A box of kind `kind` beginning here, in box `parent` (1 + its index; 0: none), 1 + its index in `*out`; the caller
   ends it. Its white space is its style's (a value refused is refused where it is set, glay__inline_check_style()). */
static GLAY_Result box_put(const GLAY_InlineEnv * env, AnnMake * m, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    AnnBoxKind kind, size_t parent, size_t * out, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  AnnBox * x;
  m->boxes = (AnnBox *)grow(env->a, m->boxes, &m->box_cap, m->box_count + 1, sizeof *m->boxes, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  x = &m->boxes[m->box_count];
  memset(x, 0, sizeof *x);
  x->box = box;
  x->style = style;
  x->kind = kind;
  x->parent = parent;
  x->start = x->end = m->text.n;
  read_white_space(env, style, &x->ws);
  *out = ++m->box_count;
  return GLAY_OK;
}

/* Whether a computed value reads a percentage. */
static bool value_percent(const GMARK_CSS_Value * v) {
  if (!v) {
    return false;
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE || (v->flags & GMARK_CSS_VFLAG_MATH_PERCENT) != 0) {
    return true;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    if (value_percent(&v->children[i])) {
      return true;
    }
  }
  return false;
}

/* Whether a box of style `s` inside an inter-character annotation reads that annotation's box for a size: a percentage
   margin or padding, and for an atomic inline (`atom`) a percentage or a stretch in a preferred, minimum or maximum
   size. The annotation is "laid out exactly like inline blocks" (CSS Ruby 1, "Inter-character Ruby Layout"), so it is
   their containing block, and its height is its content's and its base's, which layout-inline finds after it is given
   the atomic inlines' sizes and the boxes' edges. */
static bool reads_column(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool atom) {
  const GLAY_FlowProps * fp = env->flow;
  const GMARK_CSS_Property_Id sizes[] = {fp->width, fp->height, fp->min_width, fp->min_height, fp->max_width, fp->max_height};
  for (int i = 0; i < 4; i++) {
    if (value_percent(get(s, fp->margin[i])) || value_percent(get(s, fp->padding[i]))) {
      return true;
    }
  }
  for (size_t i = 0; atom && i < sizeof sizes / sizeof sizes[0]; i++) {
    GLAY_SizeValue v;
    GLAY_Error ignored;
    memset(&ignored, 0, sizeof ignored);
    if (glay__read_size(s, sizes[i], &v, &ignored) == GLAY_OK &&
        (v.kind == GLAY_SV_STRETCH || v.kind == GLAY_SV_STRETCH_FN || v.kind == GLAY_SV_CONTAIN || value_percent(v.value))) {
      return true;
    }
  }
  return false;
}

/* Whether inline box `a` is ruby annotation text that stands in a column. */
static bool column_text(const GLAY_InlineEnv * env, const GLAY_Box * a, GLAY_RubyRole * role) {
  const GLAY_Box * level;
  const GMARK_CSS_Computed_Style * s;
  GMARK_CSS_Flow f;
  GLAYINLINE_AnnotationPosition pos;
  *role = glay__ruby_role(env, a);
  level = *role == GLAY_RUBY_TEXT ? glay_box_parent(a) : *role == GLAY_RUBY_TEXT_CONTAINER ? a : NULL;
  s = level ? (const GMARK_CSS_Computed_Style *)glay_box_style(level) : NULL;
  if (!s) {
    return false;
  }
  f = gmark_css_computed_flow(s);
  return taken(read_ruby_position(env, s, vertical_flow(&f), &pos)) && pos == GLAYINLINE_ANNOTATION_INTER_CHARACTER;
}

/* The nearest such box from `from` up through the inline boxes; NULL for none. */
static const GLAY_Box * column_around(const GLAY_InlineEnv * env, const GLAY_Box * from) {
  const GLAY_Box * x, * found = NULL;
  uint64_t epoch;
  if (!from || glay_box_mode(from) != &env->inline_mode) {
    return NULL;
  }
  epoch = glay__box_epoch(from);
  for (x = from; x && glay_box_mode(x) == &env->inline_mode; x = glay_box_parent(x)) {
    const GLAY_AncestorMemo * m = glay__box_memo(x);
    GLAY_RubyRole role;
    if (m->column_epoch == epoch) {
      found = m->column;
      break;
    }
    if (column_text(env, x, &role)) {
      found = x;
      break;
    }
  }
  for (const GLAY_Box * y = from; y != x; y = glay_box_parent(y)) {
    GLAY_AncestorMemo * m = glay__box_memo(y);
    m->column_epoch = epoch;
    m->column = found;
  }
  return found;
}

bool glay__inline_in_column(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  return box && column_around(env, glay_box_parent(box));
}

const GLAY_Box * glay__inline_column_of(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GLAY_Box * key = NULL, * below = NULL;
  for (const GLAY_Box * a = box ? column_around(env, glay_box_parent(box)) : NULL; a;
       a = column_around(env, glay_box_parent(a))) {
    /* The outermost annotation: the `rt`, where the container round it is its own. */
    if (!(glay__ruby_role(env, a) == GLAY_RUBY_TEXT_CONTAINER && below && glay_box_parent(below) == a && key == below)) {
      key = a;
    }
    below = a;
  }
  return key;
}

bool glay__inline_reads_column(const GLAY_InlineEnv * env, const GLAY_Box * box) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  bool atom = glay_box_mode(box) == &env->atomic_mode || glay_box_mode(box) == &env->atomic_flex_mode || glay_box_mode(box) == &env->atomic_grid_mode;
  if (!s || glay__inline_text(env, box) || (atom && glay__box_replaced(box) && glay__box_replaced(box)->anonymous)) {
    return false;
  }
  return reads_column(env, s, atom) && glay__inline_in_column(env, box);
}

bool glay__inline_reads_columns(const GLAY_InlineEnv * env, const GLAY_Box * owner) {
  const GLAY_Box * k = glay__inflow_first(owner);
  while (k) {
    const GLAY_Box * next = glay_box_mode(k) == &env->inline_mode ? glay__inflow_first(k) : NULL;
    if (glay__inline_reads_column(env, k)) {
      return true;
    }
    while (!next && k != owner) {
      next = glay__inflow_next(k);
      k = next ? k : glay_box_parent(k);
    }
    k = next;
  }
  return false;
}

/* Text `t` of a text run in style `s`, in box `cur`: a span of its own, inside an anonymous box of its own where its
   white space is other than the box's (a `display: contents` element's, which its text inherits). */
static GLAY_Result text_put(GLAY_InlineEnv * env, AnnMake * m, const char * t, size_t n, const GMARK_CSS_Computed_Style * s,
    size_t cur, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = cur ? m->boxes[cur - 1].style : m->as;
  size_t x;
  GLAY_Result r;
  if (white_space_same(env, s, cs)) {
    return span_put(env, m, t, n, s, cur, NULL, error);
  }
  if ((r = box_put(env, m, NULL, s, ANN_BOX_ANON, cur, &x, error)) != GLAY_OK || (r = span_put(env, m, t, n, s, x, NULL, error)) != GLAY_OK) {
    return r;
  }
  m->boxes[x - 1].end = m->text.n;
  return GLAY_OK;
}

/* The segment of base `i` of `plan`, which has one base container, its own or an anonymous one, for every base in it:
   the annotations of one level are one row past all of them (css-ruby-1, "Block-axis Interlinear Layout"), and
   layout-inline tells a ruby's bases by their boxes' parent. SIZE_MAX for a segment with no annotation, which needs no
   container. */
static size_t base_segment(const GLAY_RubyPlan * plan, size_t i) {
  size_t segment = plan->bases[i].segment;
  for (size_t j = 0; j < plan->annotation_count; j++) {
    if (plan->annotations[j].segment == segment && !plan->annotations[j].white_space) {
      return segment;
    }
  }
  return SIZE_MAX;
}

static GLAY_Result nested_put(GLAY_InlineEnv * env, const GLAY_Box * k, const GLAY_Box * end, size_t cur, AnnMake * m, Verdict * v,
    GLAY_Error * error);

/* Content `first` to `last` (to the end when NULL) in box `cur` (1 + its index; 0: the annotation's own text, of an
   anonymous annotation) into `m`, in tree order: text runs, forced line breaks (CSS Ruby 1, 2.2: converted by the
   annotation's white space processing, ann_content()), atomic inlines, inline boxes and the content in them, and nested
   rubies. */
static GLAY_Result content_walk(GLAY_InlineEnv * env, AnnMake * m, const GLAY_Box * first, const GLAY_Box * last, size_t cur,
    Verdict * v, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  /* An inline box's content is walked in this loop, not by a call, so that any depth of them takes no more of the C
     stack (design.md §1): `cur` is the open box, and its `parent` the one it is in, down to `base`. */
  const size_t base = cur;
  const GLAY_Box * k = first;
  *v = ok_verdict();
  for (;;) {
    size_t n = 0, x;
    const char * t;
    if (!k) {
      if (cur == base) {
        return GLAY_OK;
      }
      /* The open box's content is done. An inline ::before or ::after: its text follows its children (collect_run()). */
      x = cur;
      k = m->boxes[x - 1].box;
      if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE && (t = glay_box_text(k, &n)) != NULL && n &&
          ((r = text_put(env, m, t, n, style_on(m->line, k), x, error)) != GLAY_OK || !taken(*v))) {
        return r;
      }
      m->boxes[x - 1].end = m->text.n;
      cur = m->boxes[x - 1].parent;
      if (!(cur == base && k == last) && (r = ann_oofs(env, m, glay_box_next_sibling(k), cur, error)) != GLAY_OK) {
        return r;
      }
      k = cur == base && k == last ? NULL : glay__inflow_next(k);
      continue;
    }
    const GMARK_CSS_Computed_Style * cs = cur ? m->boxes[cur - 1].style : m->as;
    const GMARK_CSS_Computed_Style * s = style_on(m->line, k);
    const GLAY_Box * end = k;
    if (glay__inline_break(env, k)) {
      /* A forced line break: one segment break, in the style of the box it is in. */
      r = span_put(env, m, "\n", 1, cs, cur, NULL, error);
    }
    else if (glay__inline_text(env, k)) {
      if ((t = glay_box_text(k, &n)) != NULL && n) {
        r = text_put(env, m, t, n, s, cur, error);
      }
    }
    else if (glay_box_mode(k) == &env->atomic_mode || glay_box_mode(k) == &env->atomic_flex_mode || glay_box_mode(k) == &env->atomic_grid_mode) {
      /* An atomic inline: an object in the annotation's text, in the style of the box it is in, its content its own;
         its track grows to hold it where it reaches further, as Chromium's does. In an inter-character annotation, a
         vertical-rl column, its object is made in the column's axes (atom_object()). */
      r = span_put(env, m, "\xEF\xBF\xBC", 3, cs, cur, k, error);
    }
    else if (glay_box_mode(k) == &env->inline_mode) {
      if (glay__ruby_nested(env, k, last, &end)) {
        r = nested_put(env, k, end, cur, m, v, error);
        k = end;
      }
      else if ((r = box_put(env, m, k, s, ANN_BOX_INLINE, cur, &x, error)) == GLAY_OK) {
        cur = x;
        if ((r = ann_oofs(env, m, glay_box_first_child(k), cur, error)) != GLAY_OK) {
          return r;
        }
        k = glay__inflow_first(k);
        continue;
      }
    }
    if (r != GLAY_OK || !taken(*v)) {
      return r;
    }
    if (!(cur == base && k == last) && (r = ann_oofs(env, m, glay_box_next_sibling(k), cur, error)) != GLAY_OK) {
      return r;
    }
    k = cur == base && k == last ? NULL : glay__inflow_next(k);
  }
}

/* The nested ruby of boxes `k` to `end` in box `cur` of an annotation (CSS Ruby 1, 2.2: a ruby container, or the
   anonymous one around internal ruby boxes the annotation does not hold properly): its bases' content added to the
   annotation's, its annotations the annotation's children over the bytes of their bases, and its ruby container, base
   containers and bases boxes over theirs. layout-inline lays an annotation's content out as a paragraph of its own, its
   children that paragraph's annotations, and grows the annotation's track by them, which is the annotation container
   containing "the base and annotation containers of descendant ruby containers" (CSS Ruby 1, "Block-axis Interlinear
   Layout"). Its children are over ranges of that text, so no base is empty. */
static GLAY_Result nested_put(GLAY_InlineEnv * env, const GLAY_Box * k, const GLAY_Box * end, size_t cur, AnnMake * m, Verdict * v,
    GLAY_Error * error) {
  GLAY_RubyPlan np;
  RubyAnn * na = NULL;
  size_t * bs = NULL, * in_box = NULL; /* each base's text, and the box it is in */
  double extent = 0;
  size_t rb = cur, bc = 0, seg = SIZE_MAX;
  const GLAY_Box * bc_box = NULL;
  const GMARK_CSS_Computed_Style * rs;
  size_t * seg_box = NULL; /* each segment's base container, 1 + its index in m->boxes */
  GLAY_Result r;
  *v = ok_verdict();
  if (m->depth >= 63) {
    /* layout-inline holds annotations 64 deep. */
    return fail(error, GLAY_ERR_LIMIT, "Ruby is nested deeper than layout-inline's annotations go", NULL);
  }
  r = glay__ruby_role(env, k) == GLAY_RUBY_CONTAINER ? glay__ruby_plan(env, k, NULL, &np, error)
                                                    : glay__ruby_plan_run(env, k, end, &np, error);
  if (r != GLAY_OK) {
    goto done;
  }
  if ((np.annotation_count && !(na = (RubyAnn *)env->a->calloc_fn(env->a->ctx, np.annotation_count, sizeof *na))) ||
      !(bs = (size_t *)env->a->calloc_fn(env->a->ctx, 3 * np.base_count + 2, sizeof *bs)) ||
      !(seg_box = (size_t *)env->a->calloc_fn(env->a->ctx, np.segment_count + 1, sizeof *seg_box))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory laying out a nested ruby", NULL);
    goto done;
  }
  if ((r = ruby_verdict_at(env, &np, m->line, na, m->depth + 1, &extent, v, error)) != GLAY_OK || !taken(*v)) {
    goto done;
  }
  /* Its ruby container and base containers are inline boxes in the annotation (CSS Ruby 1, "Styling Ruby Boxes"), each in
     its own style, a ruby container with its own edges; set off the baseline, refused as any box in an annotation is. */
  in_box = bs + 2 * np.base_count + 1;
  /* The anonymous boxes are those of the paragraph's ruby (ruby_collect()), in their parent's style: a box for the ruby
     container, each segment's base container and each base that has none of its own, so that every annotation has its
     base's box to stand against (GLAYINLINE_Annotation::base_box). */
  if (np.ruby) {
    rs = style_on(m->line, np.ruby);
    if ((r = box_put(env, m, np.ruby, rs, ANN_BOX_RUBY, cur, &rb, error)) != GLAY_OK) {
      goto done;
    }
  }
  else {
    rs = cur ? m->boxes[cur - 1].style : m->as;
    if ((r = box_put(env, m, NULL, rs, ANN_BOX_ANON, cur, &rb, error)) != GLAY_OK) {
      goto done;
    }
  }
  for (size_t i = 0; i < np.base_count; i++) {
    const GLAY_RubyBase * base = &np.bases[i];
    size_t in, x, sg = base_segment(&np, i);
    if (base->container != bc_box || sg != seg) {
      if (bc) {
        m->boxes[bc - 1].end = m->text.n;
      }
      bc_box = base->container;
      seg = sg;
      bc = 0;
      if (bc_box) {
        if ((r = box_put(env, m, bc_box, style_on(m->line, bc_box), ANN_BOX_BC, rb, &bc, error)) != GLAY_OK) {
          goto done;
        }
      }
      else if (sg != SIZE_MAX && (r = box_put(env, m, NULL, rs, ANN_BOX_ANON, rb, &bc, error)) != GLAY_OK) {
        goto done;
      }
      if (sg != SIZE_MAX && sg < np.segment_count) {
        seg_box[sg] = bc;
      }
    }
    in = bc ? bc : rb;
    in_box[i] = in;
    bs[2 * i] = m->text.n;
    if (base->kind == GLAY_RUBY_BASE_SPACE) {
      if ((r = content_walk(env, m, base->first, base->last, in, v, error)) != GLAY_OK || !taken(*v)) {
        goto done;
      }
    }
    else if (base->kind == GLAY_RUBY_BASE_BOX) {
      if ((r = box_put(env, m, base->first, style_on(m->line, base->first), ANN_BOX_BASE, in, &x, error)) != GLAY_OK) {
        goto done;
      }
      in_box[i] = x;
      if ((r = ann_oofs(env, m, glay_box_first_child(base->first), x, error)) != GLAY_OK) {
        goto done;
      }
      if (glay__inflow_first(base->first) &&
          ((r = content_walk(env, m, glay__inflow_first(base->first), NULL, x, v, error)) != GLAY_OK || !taken(*v))) {
        goto done;
      }
      m->boxes[x - 1].end = m->text.n;
    }
    else {
      if ((r = box_put(env, m, NULL, m->boxes[in - 1].style, ANN_BOX_ANON, in, &x, error)) != GLAY_OK) {
        goto done;
      }
      in_box[i] = x;
      if (base->kind != GLAY_RUBY_BASE_EMPTY &&
          ((r = content_walk(env, m, base->first, base->last, x, v, error)) != GLAY_OK || !taken(*v))) {
        goto done;
      }
      m->boxes[x - 1].end = m->text.n;
    }
    bs[2 * i + 1] = m->text.n;
  }
  if (bc) {
    m->boxes[bc - 1].end = m->text.n;
  }
  m->boxes[rb - 1].end = m->text.n;
  /* The nested ruby's out-of-flow boxes that no base's content holds and no annotation does stand where the next base
     after them begins, or where the last ends (as the paragraph's, ruby_oofs()). */
  for (const GLAY_Box * top = k; top && r == GLAY_OK; top = top == end ? NULL : glay_box_next_sibling(top)) {
    const GLAY_Box * w = top;
    while (w && r == GLAY_OK) {
      GLAY_RubyRole role = glay__ruby_role(env, w);
      if (glay__box_out_of_flow(w)) {
        bool met = false;
        for (size_t i = 0; i < m->oof_count && !met; i++) {
          met = m->oofs[i].box == w;
        }
        if (!met) {
          size_t at = m->text.n;
          for (size_t i = 0; i < np.base_count; i++) {
            if (np.bases[i].first && glay__box_tree_order(w, np.bases[i].first) < 0) {
              at = bs[2 * i];
              break;
            }
          }
          r = oof_put(env, m, w, at, rb, error);
        }
      }
      else if (role != GLAY_RUBY_TEXT && role != GLAY_RUBY_TEXT_CONTAINER && glay_box_first_child(w)) {
        w = glay_box_first_child(w);
        continue;
      }
      while (w != top && !glay_box_next_sibling(w)) {
        w = glay_box_parent(w);
      }
      w = w == top ? NULL : glay_box_next_sibling(w);
    }
  }
  if (r != GLAY_OK) {
    goto done;
  }
  m->kids = (RubyAnn *)grow(env->a, m->kids, &m->kid_cap, m->kid_count + np.annotation_count, sizeof *m->kids, &r, error);
  if (r != GLAY_OK) {
    goto done;
  }
  for (size_t j = 0; j < np.annotation_count; j++) {
    na[j].start = bs[2 * na[j].base_first];
    na[j].end = bs[2 * na[j].base_last + 1];
    na[j].in_box = in_box[na[j].base_first];
    na[j].plan = m->kid_count - j; /* one id for the annotations of this nested ruby (merge_levels()) */
    for (size_t c = 0; c < na[j].col_count; c++) {
      na[j].cols[c].at = bs[2 * na[j].cols[c].at];
    }
    /* Its base's box: its base's, or over several bases its segment's base container; inter-annotation white space
       stands against none. */
    na[j].on_box = na[j].white_space ? 0
                   : na[j].base_first == na[j].base_last ? na[j].in_box
                   : na[j].segment < np.segment_count ? seg_box[na[j].segment] : 0;
    m->kids[m->kid_count++] = na[j];
    memset(&na[j], 0, sizeof na[j]);
  }
  m->extent = extent > m->extent ? extent : m->extent;
done:
  for (size_t j = 0; na && j < np.annotation_count; j++) {
    ruby_ann_free(env->a, &na[j]);
  }
  env->a->free_fn(env->a->ctx, na);
  env->a->free_fn(env->a->ctx, bs);
  env->a->free_fn(env->a->ctx, seg_box);
  glay__ruby_plan_free(env, &np);
  return r;
}

/* A nested ruby's base with no text in its annotation's (an anonymous empty one, CSS Ruby 1, 2.3.2, or one its
   annotation's white space processing removed): an object of no advance in it, as an empty base of the paragraph is
   (ann_desc()), which its annotations are over. */
static GLAY_Result empty_bases(const GLAY_InlineEnv * env, AnnMake * m, GLAY_Error * error) {
  static const char object[] = "\xEF\xBF\xBC";
  for (size_t i = 0; i < m->kid_count; i++) {
    RubyAnn * k = &m->kids[i];
    size_t pos = k->start, in = k->in_box, at = 0;
    AnnSpan s;
    GLAY_Result r;
    if (k->start < k->end) {
      continue;
    }
    if ((r = buf_put(env, &m->text, object, 3, error)) != GLAY_OK) {
      return r;
    }
    memmove(m->text.t + pos + 3, m->text.t + pos, m->text.n - 3 - pos);
    memcpy(m->text.t + pos, object, 3);
    /* What is at or past the place moves past the object, but the boxes round it, which hold it, and the other
       annotations of its base, which are over it. */
    for (size_t j = 0; j < m->span_count; j++) {
      AnnSpan * x = &m->spans[j];
      x->end += x->end > pos ? 3 : 0;
      x->start += x->start >= pos ? 3 : 0;
    }
    for (size_t j = 0; j < m->box_count; j++) {
      AnnBox * x = &m->boxes[j];
      bool round = false;
      for (size_t b = in; b && !round; b = m->boxes[b - 1].parent) {
        round = b == j + 1;
      }
      if (round) {
        x->end += 3;
      }
      else {
        x->end += x->end > pos ? 3 : 0;
        x->start += x->start >= pos ? 3 : 0;
      }
    }
    for (size_t j = 0; j < m->oof_count; j++) {
      m->oofs[j].at += m->oofs[j].at > pos ? 3 : 0;
    }
    for (size_t j = 0; j < m->kid_count; j++) {
      RubyAnn * o = &m->kids[j];
      if (o->start == pos && o->end == pos && o->in_box == in) {
        o->end += 3;
      }
      else {
        o->end += o->end > pos ? 3 : 0;
        o->start += o->start >= pos ? 3 : 0;
      }
      /* A column past the object moves past it, as does one after the empty base's own, which begins where it does. */
      for (size_t c = 0, began = 0; c < o->col_count; c++) {
        size_t was = o->cols[c].at;
        o->cols[c].at += was > pos || (was == pos && began) ? 3 : 0;
        began = was == pos;
      }
    }
    while (at < m->span_count && m->spans[at].start < pos) {
      at++;
    }
    r = GLAY_OK;
    m->spans = (AnnSpan *)grow(env->a, m->spans, &m->span_cap, m->span_count + 1, sizeof *m->spans, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    memset(&s, 0, sizeof s);
    s.start = pos;
    s.end = pos + 3;
    s.style = in ? m->boxes[in - 1].style : m->as;
    s.box = in;
    s.atom_index = SIZE_MAX;
    s.empty = true;
    memmove(&m->spans[at + 1], &m->spans[at], (m->span_count - at) * sizeof s);
    m->spans[at] = s;
    m->span_count++;
  }
  return GLAY_OK;
}

/* Annotation content `first` to `last` (to the end when NULL; ruby.c's plan) of annotation box `own` (NULL: an
   anonymous annotation) as layout-inline takes it, in style `as` and language `lang`, into `o`: its text,
   white space processed (ruby_space(); NULL when empty), its spans and boxes over that text (the annotation box first,
   its inline boxes, nested rubies' boxes, and anonymous boxes of white space of their own), the annotations of the
   rubies nested in it as its children, and in `*extent` the most room those annotations take across the line. */
static GLAY_Result ann_content(GLAY_InlineEnv * env, const GLAY_Box * own, const GLAY_Box * first, const GLAY_Box * last, bool line,
    const GMARK_CSS_Computed_Style * as, GLAYINLINE_ContentLanguage lang, unsigned depth,
    RubyAnn * o, double * extent, Verdict * v, GLAY_Error * error) {
  AnnMake m;
  size_t * map = NULL;
  GLAYINLINE_WhiteSpaceCollapse * mode = NULL;
  const GLAY_FontEntry * fe = NULL;
  size_t cur = 0;
  double size = 0;
  WhiteSpace aws;
  GLAY_Result r = GLAY_OK;
  memset(&m, 0, sizeof m);
  m.line = line;
  m.depth = depth;
  m.as = as;
  *v = ok_verdict();
  *extent = 0;
  read_white_space(env, as, &aws);
  if ((r = fonts_for(env, as, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (fe) {
    read_size(env, as, &size, NULL);
  }
  /* The annotation box itself, over all its text. */
  /* (An anonymous annotation's text is in an anonymous box, which holds its white space where it merges with
     annotations of other white space.) */
  if ((r = box_put(env, &m, own, as, own ? ANN_BOX_OWN : ANN_BOX_ANON, 0, &cur, error)) != GLAY_OK) {
    goto done;
  }
  if (own && (r = ann_oofs(env, &m, glay_box_first_child(own), cur, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = content_walk(env, &m, first, last, cur, v, error)) != GLAY_OK || !taken(*v)) {
    goto done;
  }
  if (cur) {
    m.boxes[cur - 1].end = m.text.n;
  }
  if (m.text.n) {
    size_t n0 = m.text.n, kept = 0;
    if (!(map = (size_t *)env->a->calloc_fn(env->a->ctx, n0 + 1, sizeof *map)) ||
        !(mode = (GLAYINLINE_WhiteSpaceCollapse *)env->a->calloc_fn(env->a->ctx, n0, sizeof *mode))) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory holding a ruby annotation", NULL);
      goto done;
    }
    /* Each byte under the white space of the box it is in (CSS Text 3, 4.1.1). */
    for (size_t i = 0; i < m.span_count; i++) {
      GLAYINLINE_WhiteSpaceCollapse c = m.spans[i].box ? m.boxes[m.spans[i].box - 1].ws.collapse : aws.collapse;
      for (size_t k = m.spans[i].start; k < m.spans[i].end; k++) {
        mode[k] = c;
      }
    }
    if (!taken(*v = ruby_space(env, as, lang, m.text.t, &m.text.n, map, mode))) {
      goto done;
    }
    for (size_t i = 0; i < m.kid_count; i++) {
      m.kids[i].start = map[m.kids[i].start];
      m.kids[i].end = map[m.kids[i].end];
      for (size_t c = 0; c < m.kids[i].col_count; c++) {
        m.kids[i].cols[c].at = map[m.kids[i].cols[c].at];
      }
    }
    for (size_t i = 0; i < m.box_count; i++) {
      m.boxes[i].start = map[m.boxes[i].start];
      m.boxes[i].end = map[m.boxes[i].end];
    }
    for (size_t i = 0; i < m.oof_count; i++) {
      m.oofs[i].at = map[m.oofs[i].at];
    }
    /* A span the processing emptied is none (layout-inline's spans have length); an object's character stays. */
    for (size_t i = 0; i < m.span_count; i++) {
      AnnSpan s = m.spans[i];
      s.start = map[s.start];
      s.end = map[s.end];
      if (s.end > s.start) {
        m.spans[kept++] = s;
      }
    }
    m.span_count = kept;
  }
  else {
    m.span_count = 0;
  }
  if ((r = empty_bases(env, &m, error)) != GLAY_OK) {
    goto done;
  }
  /* Ordered by base range (a stable insertion sort keeps a base's levels in order), and as layout-inline takes an
     annotation's ruby children: over a range of its text, and disjoint from or the same as each other's, which the
     plan's pairing gives (a spanning annotation over bases another level annotates one by one is refused there). */
  for (size_t i = 1; i < m.kid_count; i++) {
    RubyAnn t = m.kids[i];
    size_t k = i;
    while (k > 0 && m.kids[k - 1].start > t.start) {
      m.kids[k] = m.kids[k - 1];
      k--;
    }
    m.kids[k] = t;
  }
  /* Emphasis marks over its text (CSS Text Decoration 4, 3): those of each span of text, by its own style. */
  o->emphasis = false;
  for (size_t i = 0; i < m.span_count && !o->emphasis; i++) {
    GLAYINLINE_Annotation one;
    o->emphasis = !m.spans[i].atom && !m.spans[i].empty && glay__text_emphasis(&env->t, m.spans[i].style, &one);
  }
  o->text = m.text.n ? m.text.t : NULL;
  o->length = m.text.n;
  if (!m.text.n) {
    env->a->free_fn(env->a->ctx, m.text.t);
  }
  m.text.t = NULL;
  o->children = m.kids;
  o->child_count = m.kid_count;
  o->spans = m.spans;
  o->span_count = m.span_count;
  o->boxes = m.boxes;
  o->box_count = m.box_count;
  o->oofs = m.oofs;
  o->oof_count = m.oof_count;
  m.oofs = NULL;
  m.kids = NULL;
  m.kid_count = 0;
  m.spans = NULL;
  m.boxes = NULL;
  *extent = m.extent;
done:
  for (size_t i = 0; i < m.kid_count; i++) {
    ruby_ann_free(env->a, &m.kids[i]);
  }
  env->a->free_fn(env->a->ctx, m.kids);
  env->a->free_fn(env->a->ctx, m.spans);
  env->a->free_fn(env->a->ctx, m.boxes);
  env->a->free_fn(env->a->ctx, m.oofs);
  env->a->free_fn(env->a->ctx, m.text.t);
  env->a->free_fn(env->a->ctx, map);
  env->a->free_fn(env->a->ctx, mode);
  return r;
}

/* Whether the bases annotation `a` of `plan` spans have one `ruby-align`, in `*one`. */
static Verdict spanned_align(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, bool line, const GLAY_RubyAnnotation * a,
    GLAYINLINE_AnnotationAlign * one, bool * differ) {
  bool set = false;
  *differ = false;
  for (size_t j = a->base_first; j <= a->base_last; j++) {
    GLAYINLINE_AnnotationAlign x;
    Verdict v;
    if (plan->bases[j].kind == GLAY_RUBY_BASE_SPACE) {
      continue;
    }
    if (!taken(v = read_ruby_align(env, base_style(plan, &plan->bases[j], line), &x))) {
      return v;
    }
    *differ = *differ || (set && x != *one);
    *one = set ? *one : x;
    set = true;
  }
  return ok_verdict();
}

/* The merging levels among annotations `anns` (`n` of them, as layout-inline's in `out`, their bases' ranges of
   `text` set, the siblings of a level next to one another): a level of more than one is made alike in what layout-inline
   takes from each and compares (its annotation_mergeable()): the first's text style, the strut of the merged
   annotation's track, and its white space; broken as none of them may be; and in its track the most edges of any. Each
   keeps its own styles in its spans and boxes. A merged run is aligned and justified by the annotation container's
   `ruby-align` and `text-justify`, and one that stays apart by each annotation's own (CSS Ruby 1, "Inline-axis
   Interlinear Layout"); under `merge` they are ordered by the container's `direction` (3.5). A level of one under
   `merge` is marked to merge too, with nothing: "When the computed value of 'ruby-merge' on the annotation container is
   'merge', hiding is disabled" (2.4), which layout-inline heeds of a merging annotation. A spanning one keeps its
   columns (set_columns(), which makes none for a merging annotation) unless its text is its base's, the one layout-inline
   would hide. */
static void merge_levels(const GLAY_InlineEnv * env, const RubyAnn * anns, size_t n, const char * text,
    GLAYINLINE_Annotation * out) {
  for (size_t i = 0; i < n; i++) {
    const RubyAnn * a = &anns[i];
    size_t count = 0;
    bool first = true, group = true;
    double over = 0, under = 0;
    if (!a->merge && !a->merge_auto) {
      continue;
    }
    for (size_t k = 0; k < n; k++) {
      if (anns[k].plan == a->plan && anns[k].segment == a->segment && anns[k].level == a->level) {
        first = first && k >= i;
        count++;
        group = group && out[k].group_break;
        over = out[k].edge_over > over ? out[k].edge_over : over;
        under = out[k].edge_under > under ? out[k].edge_under : under;
      }
    }
    if (count < 2) {
      bool alone = a->merge && !a->white_space &&
                   (a->col_count < 2 || (a->length == out[i].base_end - out[i].base_start &&
                                            !memcmp(a->text, text + out[i].base_start, a->length)));
      out[i].merge = alone;
      out[i].merge_auto = false;
    }
    if ((count < 2 && !out[i].merge) || !first) {
      continue;
    }
    for (size_t k = i + 1; k < n; k++) {
      if (anns[k].plan != a->plan || anns[k].segment != a->segment || anns[k].level != a->level) {
        continue;
      }
      out[k].style = out[i].style;
      out[k].has_white_space = out[i].has_white_space;
      out[k].white_space_collapse = out[i].white_space_collapse;
      out[k].no_wrap = out[i].no_wrap;
    }
    for (size_t k = i; k < n; k++) {
      GMARK_CSS_Flow flow;
      if (anns[k].plan != a->plan || anns[k].segment != a->segment || anns[k].level != a->level) {
        continue;
      }
      out[k].group_break = group;
      out[k].edge_over = over;
      out[k].edge_under = under;
      out[k].has_merged_align = true;
      out[k].merged_align = out[k].align;
      read_ruby_align(env, anns[k].parent_style, &out[k].merged_align);
      out[k].has_merged_text_justify = true;
      out[k].merged_text_justify = glay__text_justify(&env->t, anns[k].parent_style);
      if (anns[k].merge) {
        flow = gmark_css_computed_flow(anns[k].parent_style);
        out[k].style.direction =
            gmark_css_flow_used_direction(&flow) == GMARK_CSS_DIRECTION_RTL ? GLAYINLINE_SPAN_DIRECTION_RTL
                                                                            : GLAYINLINE_SPAN_DIRECTION_LTR;
      }
    }
  }
}

/* The columns of spanning annotation `a`, its base range laid out in `x` (its `at`s bytes of that text): one for each
   base it is over that holds text, white space between bases included (a column of the pairing), each placing its
   share of what the annotation is longer than them by its own
   `ruby-align` (CSS Ruby 1, "Column sizing": "distributed equally among the spanned columns"). None for one base, or
   a merging annotation, whose columns
   layout-inline makes of its siblings'. */
static GLAY_Result set_columns(Holder * h, const RubyAnn * a, const size_t * at, GLAYINLINE_Annotation * x,
    GLAY_Error * error) {
  GLAYINLINE_RubyColumn * c;
  size_t n = 0, from = x->base_start;
  if (a->col_count < 2 || x->merge || x->merge_auto) {
    return GLAY_OK;
  }
  if (!(c = (GLAYINLINE_RubyColumn *)glay__text_store_alloc(&h->store, a->col_count * sizeof *c))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < a->col_count; i++) {
    size_t to = i + 1 < a->col_count ? at[i + 1] : x->base_end;
    if (to > from) {
      c[n].length = to - from;
      c[n++].align = a->cols[i].align;
      from = to;
    }
  }
  x->columns = c;
  x->column_count = n;
  return GLAY_OK;
}

/* The text of the sibling boxes `first` to `last` and what is in them, in tree order, a nested ruby's annotations included,
   added to `text` (NULL: only counted) at `*length`: not what `display: none` leaves out, which has no box, nor an
   out-of-flow box's. `*nested` is set where some of it is a nested annotation's. */
static void ruby_text(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last, char * text, size_t * length, bool * nested) {
  const GLAY_Box * b = first, * in = NULL; /* the outermost nested annotation or annotation container `b` is in */
  while (b) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
    bool run = glay_box_text_source(b, NULL, NULL) || glay_box_anonymous(b); /* its style is its parent's */
    GLAY_Position position = s && !run ? glay__position(env->flow, s) : GLAY_POSITION_STATIC;
    const GLAY_Box * next = NULL;
    if (position != GLAY_POSITION_ABSOLUTE && position != GLAY_POSITION_FIXED) {
      GLAY_RubyRole role = glay__ruby_role(env, b);
      size_t n = 0;
      const char * t = glay_box_text(b, &n);
      if (!in && (role == GLAY_RUBY_TEXT || role == GLAY_RUBY_TEXT_CONTAINER)) {
        in = b;
      }
      if (t && n) {
        if (text) {
          memcpy(text + *length, t, n);
        }
        *length += n;
        *nested = *nested || in;
      }
      next = glay_box_first_child(b);
    }
    while (!next) {
      if (b == in) {
        in = NULL;
      }
      if (b == last) {
        return;
      }
      if (!(next = glay_box_next_sibling(b)) && !(b = glay_box_parent(b))) {
        return;
      }
    }
    b = next;
  }
}

/* Whether annotation `a` has "the exact same text content as its base" (CSS Ruby 1, "Hiding Annotations") where either
   holds the text of a nested ruby's annotation (`*nested`), which layout-inline, given the bases' text alone, does not
   see. The section does not say whether that text is content of what it is nested in; it is, as in the DOM. */
static GLAY_Result ruby_same_text(const GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, const GLAY_RubyAnnotation * a, bool * nested,
    bool * same, GLAY_Error * error) {
  char * text[2] = {NULL, NULL};
  size_t length[2] = {0, 0};
  GLAY_Result r = GLAY_OK;
  *nested = *same = false;
  for (int pass = 0; pass < 2; pass++) {
    length[0] = length[1] = 0;
    for (size_t j = a->base_first; !a->empty && j <= a->base_last && j < plan->base_count; j++) {
      const GLAY_RubyBase * base = &plan->bases[j];
      if (base->first) {
        ruby_text(env, base->first, base->kind == GLAY_RUBY_BASE_BOX || !base->last ? base->first : base->last, text[0], &length[0], nested);
      }
    }
    if (a->first) {
      ruby_text(env, a->first, a->last ? a->last : a->first, text[1], &length[1], nested);
    }
    if (pass || !*nested || length[0] != length[1]) {
      break;
    }
    for (int i = 0; i < 2; i++) {
      if (!(text[i] = (char *)env->a->calloc_fn(env->a->ctx, length[i], 1))) {
        r = fail(error, GLAY_ERR_OOM, "Out of memory comparing a ruby's texts", NULL);
        goto done;
      }
    }
  }
  *same = *nested && text[0] && text[1] && memcmp(text[0], text[1], length[0]) == 0;
done:
  env->a->free_fn(env->a->ctx, text[0]);
  env->a->free_fn(env->a->ctx, text[1]);
  return r;
}

/* The verdict on a planned ruby (glay__inline_ruby_check()), and, when `out` is given (plan->annotation_count long),
   each annotation as layout-inline takes it, its text allocated (the caller frees each). */
static GLAY_Result ruby_verdict_at(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, bool line, RubyAnn * out, unsigned depth,
    double * extent, Verdict * v, GLAY_Error * error) {
  RubyAnn held; /* the annotation being read */
  const GMARK_CSS_Computed_Style * rs;
  const GLAY_Box * at;
  GMARK_CSS_Flow rflow;
  bool vertical;
  GLAY_Result r = GLAY_OK;
  memset(&held, 0, sizeof held);
  *v = ok_verdict();
  *extent = 0;
  if ((r = glay__ruby_plan_check(plan, error)) != GLAY_OK) {
    return r;
  }
  rs = ruby_style(plan, line);
  at = plan->ruby ? plan->ruby : plan->first;
  rflow = gmark_css_computed_flow(rs);
  vertical = vertical_flow(&rflow);
  /* The ruby container and its base containers are inline boxes around the bases, in layout-inline's tree
     (ruby_collect()), their edges and vertical-align their own; margin, border and padding do not apply to a base
     container or an annotation container (CSS Ruby 1, "Styling Ruby Boxes"), which are laid out without them. An
     annotation container's vertical-align has nothing to move it against: it is stacked on its base container, sized to
     its annotations' margin boxes ("Block-axis Interlinear Layout", whose Issue 4987 leaves open what vertical-align does
     to ruby boxes), so it is read as moving nothing. An annotation is an inline box but for line-height and `top` and
     `bottom` (read_shift()), a box over its text in layout-inline (ann_content()), with its edges and its own
     vertical-align (ruby_desc()). */
  /* Each annotation: its text, its properties, and per segment the room its levels take on each side. */
  {
    size_t seg = SIZE_MAX;
    double side[2] = {0, 0}, level_extent = 0, worst[2] = {0, 0};
    int prev_side = -1, level_side = 0;
    size_t level = SIZE_MAX;
    for (size_t i = 0; i <= plan->annotation_count; i++) {
      const GLAY_RubyAnnotation * a = i < plan->annotation_count ? &plan->annotations[i] : NULL;
      const GMARK_CSS_Computed_Style * as, * ls;
      const GLAY_FontEntry * afe = NULL;
      GLAYINLINE_AnnotationPosition pos = GLAYINLINE_ANNOTATION_OVER;
      GLAYINLINE_AnnotationAlign align, balign;
      GLAYINLINE_RubyOverhang overhang = GLAYINLINE_RUBY_OVERHANG_NONE; /* set by read_ruby_level(), which GCC cannot always see */
      bool merges = false, merge_auto = false, hidden = false, own_text = false, emphasis = false;
      double asize = 0, nested = 0;
      if (!a || a->segment != seg || a->level != level) {
        /* A level ends: its room on its side. */
        if (level != SIZE_MAX && level_side < 2) {
          side[level_side] += level_extent;
        }
        level_extent = 0;
        if (!a || a->segment != seg) {
          for (int s = 0; s < 2; s++) {
            worst[s] = side[s] > worst[s] ? side[s] : worst[s];
            side[s] = 0;
          }
          prev_side = -1;
        }
      }
      if (!a) {
        break;
      }
      as = annotation_style(plan, a, line);
      ls = level_style(plan, a, line);
      if (!taken(*v = read_ruby_position(env, ls, vertical, &pos)) || !taken(*v = read_ruby_level(env, ls, &merges, &merge_auto, &overhang)) ||
          !taken(*v = read_ruby_align(env, as, &align))) {
        goto deliver;
      }
      /* Its first base's own ruby-align (layout-inline's base_align; over more than one base each has its column,
         set_columns()). */
      {
        bool differ = false;
        balign = align;
        if (!taken(*v = spanned_align(env, plan, line, a, &balign, &differ))) {
          goto deliver;
        }
      }
      {
        const GMARK_CSS_Value * vis = get(as, env->p.visibility);
        /* CSS Ruby 1, 2.4: "If an annotation has 'visibility: collapse', it is hidden", as is one whose text is its
           base's, which layout-inline finds itself (auto-hidden). */
        hidden = glay__is_keyword(vis, "collapse");
        if (!a->white_space) {
          bool nested_text = false, same = false;
          if ((r = ruby_same_text(env, plan, a, &nested_text, &same, error)) != GLAY_OK) {
            goto deliver;
          }
          hidden = hidden || (nested_text && same);
          own_text = nested_text && !same;
        }
        /* "When the computed value of 'ruby-merge' on the annotation container is 'merge', hiding is disabled" (2.4);
           under `auto` it is left enabled, as recommended where the layout is like `separate`'s. */
        hidden = hidden && !(merges && !merge_auto);
      }
      /* Its text, white space processed. None is an empty annotation, which layout-inline sets as nothing along the
         line with its track over the base (CSS Ruby 1, 3.1.2 sizes an empty annotation container as one). */
      if ((r = ann_content(env, a->box, a->first, a->last, line, as,
               glay__content_language(glay__inline_lang(env, a->box ? a->box : a->container ? a->container : at)), depth,
               &held, &nested, v, error)) != GLAY_OK ||
          !taken(*v)) {
        goto deliver;
      }
      /* Emphasis marks over the annotation's own text (the sheet's `rt { text-emphasis: none }` aside), each span's by
         its own style: its children in layout-inline (ruby_desc()), which grow its track by them as by a nested ruby's
         annotations. */
      emphasis = held.emphasis;
      if ((r = fonts_for(env, as, &afe, error)) != GLAY_OK) {
        goto deliver;
      }
      if (!afe) {
        r = fail(error, GLAY_ERR_INTERNAL, "A ruby annotation whose font matches no face was generated", "font-family");
        goto deliver;
      }
      read_size(env, as, &asize, NULL);
      /* Its side (layout-inline's resolution of `alternate`, by level). */
      if (a->segment != seg || a->level != level) {
        seg = a->segment;
        level = a->level;
        /* An inter-character level is in the line, in columns beside its bases (CSS Ruby 1, 4.1.1): no room across it,
           and no side for an alternating level after it to alternate from. */
        level_side = pos == GLAYINLINE_ANNOTATION_INTER_CHARACTER                              ? 2
                     : pos == GLAYINLINE_ANNOTATION_OVER                                       ? 0
                     : pos == GLAYINLINE_ANNOTATION_UNDER                                      ? 1
                     : prev_side >= 0                                                          ? 1 - prev_side
                     : pos == GLAYINLINE_ANNOTATION_ALTERNATE_UNDER                            ? 1
                                                                                               : 0;
        prev_side = level_side < 2 ? level_side : prev_side;
      }
      /* (Inter-character annotations are always separate: CSS Ruby 1, 4.2.) */
      merges = merges && level_side != 2;
      if (!a->white_space) {
        /* CSS Ruby 1, "Block-axis Interlinear Layout": an annotation container is sized "to contain exactly all of its
           ruby annotations' margin boxes", which inter-annotation white space is not. */
        /* (The marks at half its size in its first face, emphasis_make(); beside a nested ruby's annotations, which
           layout-inline sets them outside of.) */
        const GLAY_FontLine al = glay__font_line(afe, asize, env->dpr);
        double e = (al.ascent + al.descent) * (emphasis ? 1.5 : 1) + nested;
        level_extent = e > level_extent ? e : level_extent;
      }
      if (out) {
        RubyAnn * o = &out[i];
        o->box = a->box;
        o->container = a->container;
        o->style = as;
        o->base_first = a->base_first;
        o->base_last = a->base_last;
        /* `alternate` resolved by level (css-ruby-1, ruby-position: from "the previous level of interlinear annotation"
           of the ruby segment): layout-inline's takes the levels of one byte range, which a spanning level over bases
           annotated one by one is not. */
        o->position = level_side == 2 ? GLAYINLINE_ANNOTATION_INTER_CHARACTER
                      : level_side    ? GLAYINLINE_ANNOTATION_UNDER
                                      : GLAYINLINE_ANNOTATION_OVER;
        o->align = align;
        o->base_align = balign;
        o->base_align_set = balign != align;
        o->parent_style = a->container ? style_on(line, a->container) : rs;
        o->segment = a->segment;
        o->level = a->level;
        o->merge = merges && !merge_auto;
        o->merge_auto = merges && merge_auto;
        o->overhang = overhang;
        o->hidden = hidden;
        o->own_text = own_text;
        o->white_space = a->white_space;
        o->emphasis = emphasis;
        o->text = held.text;
        o->length = held.length;
        o->children = held.children;
        o->child_count = held.child_count;
        o->spans = held.spans;
        o->span_count = held.span_count;
        o->boxes = held.boxes;
        o->box_count = held.box_count;
        o->oofs = held.oofs;
        o->oof_count = held.oof_count;
        memset(&held, 0, sizeof held);
        /* Over more than one base, a column for each and for the white space between them, itself a column in the
           pairing (CSS Ruby 1, 2.3), which the annotation spans. */
        o->col_count = a->base_last > a->base_first ? a->base_last - a->base_first + 1 : 0;
        if (o->col_count) {
          GLAYINLINE_AnnotationAlign last = balign;
          if (!(o->cols = (RubyCol *)env->a->calloc_fn(env->a->ctx, o->col_count, sizeof *o->cols))) {
            r = fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
            goto deliver;
          }
          for (size_t j = a->base_first; j <= a->base_last; j++) {
            RubyCol * c = &o->cols[j - a->base_first];
            if (plan->bases[j].kind != GLAY_RUBY_BASE_SPACE) {
              read_ruby_align(env, base_style(plan, &plan->bases[j], line), &last);
            }
            c->at = j;
            c->align = last;
          }
        }
      }
      ruby_ann_free(env->a, &held);
    }
    /* CSS Ruby 1, 3.6: where the annotations, both sides together, are taller than the ruby container's line-height
       leaves room for, leading is added "such that if a block consisted of three lines each containing ruby identical
       to this, none of the ruby containers would overlap", without naming the side; layout-inline stands them in the
       half-leading and adds the rest, R - 2h for R of annotations over a half-leading h (h negative included), on the
       annotations' side, the "appropriate side(s)" the section allows. */
    *extent = worst[0] + worst[1];
  }
  /* CSS Ruby 1, 3.5: the ruby container and its internal boxes are isolates (ruby_bidi()), its segments ordered by its
     direction and its bases by their base container's, which layout-inline keeps as columns (each base its own box,
     ruby_collect()); an annotation's text is laid out in its own direction (ruby_desc()). */
  return GLAY_OK;
deliver:
  ruby_ann_free(env->a, &held);
  return r;
}

static GLAY_Result ruby_verdict(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, bool line, RubyAnn * out, Verdict * v,
    GLAY_Error * error) {
  double extent;
  return ruby_verdict_at(env, plan, line, out, 0, &extent, v, error);
}

GLAY_Result glay__inline_ruby_check(GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, GLAY_InlineRefuseFn refuse, void * user,
    bool * ok, GLAY_Error * error) {
  Verdict v;
  /* On every line, and on the first formatted line in its styles there (ruby_collect() lays it out in the first line's
     paragraph in those), so that the first line's paragraph meets nothing refused. */
  GLAY_Result r = ruby_verdict(env, plan, false, NULL, &v, error);
  *ok = false;
  if (r != GLAY_OK) {
    return r;
  }
  if (taken(v) && (r = ruby_verdict(env, plan, true, NULL, &v, error)) != GLAY_OK) {
    return r;
  }
  *ok = taken(v);
  return deliver(v, refuse, user, error);
}

/* An inline box of the paragraph: an element's inline box, or an inline ::before or ::after. */
typedef struct Elem {
  const GLAY_Box * box;
  const GMARK_CSS_Computed_Style * style;
  size_t parent; /* SIZE_MAX: the root inline box */
  size_t first, last; /* its spans */
  bool empty;         /* empty and one of layout-inline's boxes, with no span: it stands at byte `at` of the text */
  size_t at;
  bool tail;          /* a pseudo-element's inline box: its text follows its children (its ::marker) */
  bool cloned;        /* box-decoration-break: clone */
  bool start_on, end_on; /* its start and end edges are drawn (not the inner side of a split under slice) */
  double ms, me;      /* inline-start and inline-end margins, px */
  double bps, bpe;    /* border and padding at the inline start and end, px */
  double block_before, block_after; /* border and padding at the block start and end, px */
  Shift shift;
  const GLAY_FontEntry * font;
  double size;
  double line_height; /* used, px */
  size_t rf, rl;      /* on the line being made: its logically first and last runs, SIZE_MAX none */
  bool on_line;       /* on the line being made: it, or a box in it, has a piece there (GLAYINLINE_Line::boxes) */
  bool initial;       /* a ::first-letter with `initial-letter`: its text is laid out on its own (Letter) */
  bool stretch;       /* `inline-sizing: stretch`: its margin box fills its line box in the block axis */
  double mbs, mbe;    /* with `stretch`, its block-start and block-end margins, px */
  size_t tree;        /* 1 + its index among the paragraph's inline boxes (boxes_make()); 0 none */
  /* 1 + the index of its piece after the block overflow ellipsis, where the ellipsis is inserted inside it and splits
     it in two (boxes_make()): `tree` is then the piece before it. 0 none. */
  size_t tree2;
  size_t in;          /* the innermost `display: contents` element it is in, inside its parent (Contents); SIZE_MAX none */
  /* This box of the element is its first one, and its last: not a part of it split around a block (or a `::first-line`
     twin's rest), which has no start, or no end, of the element's (`wrap-before`, `wrap-after`, `white-space-trim`). */
  bool first_piece, last_piece;
} Elem;

typedef struct SpanInfo {
  size_t start, end; /* bytes */
  size_t owner;      /* the innermost inline box, SIZE_MAX the root */
  const GMARK_CSS_Computed_Style * style;
  size_t atom;       /* the atomic inline it holds, SIZE_MAX none */
  const GLAY_Box * marker; /* the outside ::marker whose line box contribution it is, NULL none */
  bool own_shift;    /* an object set off the baseline of the box it is in (object_extent()) */
  const GLAY_Box * box; /* where its decorations are found from: its text run's box, or its own inline box; NULL none */
  bool own;          /* `box` is its own inline box (its decoration counts), not a text run's (whose parent's does) */
  bool initial;      /* the object an initial letter is in its line */
  bool brk;          /* a forced line break's segment break (glay__inline_break()) */
  bool ruby_empty;   /* an anonymous empty ruby base (CSS Ruby 1, 2.3.2): an object of no advance */
  bool leader;       /* a leader() (CSS Generated Content 3): an object, its string the box's text */
  bool mark;         /* the block overflow ellipsis's text (Mark) */
  GLAYINLINE_WhiteSpaceCollapse ws; /* the white-space-collapse its characters are laid out under (paragraph_make()) */
  size_t in;         /* the innermost `display: contents` element it is in, inside its owner (Contents); SIZE_MAX none */
} SpanInfo;

/* A `display: contents` element (or pseudo-element) among a paragraph's inline content (CSS Display 3, 2.5: it generates
   no box, its children and pseudo-elements standing in its place). What is in it inherits from it, its text included
   (CSS Cascade 4, 3: a text node's style is its parent element's), so its text is set in its style already
   (add_span()). But white space is treated as the inline box that holds it says (CSS Text 3, 4.1.1 and 5.1: and a line
   may break between two characters only as their nearest common ancestor's text-wrap-mode allows), and layout-inline
   reads that pair per box, so an element whose pair is other than what it is in is a box of layout-inline's of its
   own (`own`, boxes_make()) over its content, generating nothing: no edges, no strut, no shift, no control, the
   metrics of the box it is in. Elements and spans in it say which is innermost (Elem::in, SpanInfo::in), inside the
   box they are in. */
typedef struct Contents {
  GLAY_Node node;
  GLAY_Pseudo pseudo;
  size_t owner;      /* the Elem it is in, SIZE_MAX the root inline box */
  size_t parent;     /* the Contents it is in inside `owner`, SIZE_MAX none */
  size_t first, end; /* its spans */
  size_t efirst;     /* the first Elem made inside it (the count of Elems when it began) */
  bool known;        /* its white space was read (`ws`); false: it is the box it is in's */
  WhiteSpace ws;
  bool own;          /* a box of its own in layout-inline's tree (boxes_make()) */
  GMARK_CSS_Computed_Style * style; /* its computed style, retained (contents_free()); NULL none */
  size_t tree, tree2; /* as an Elem's */
  size_t parent_box;  /* the parent of its last piece made (boxes_make()) */
} Contents;

/* An initial letter (CSS Inline 3, 7): a ::first-letter with `initial-letter`, laid out as its own one-line paragraph at
   the size layout-inline gives, an object of its margin box's advance and no height in the first line, and kept clear
   of by the lines its margin box reaches. Or an atomic initial letter (Initial Letter Layout), an atomic inline laid
   out by its block container, placed so. Lengths px; block positions below the top of the first line box. */
typedef struct Letter {
  bool on;
  bool atomic;           /* an atomic initial letter: its span is `span`, its box laid out as an atomic inline's */
  size_t elem;           /* an inline initial letter's Elem */
  size_t span;           /* an atomic initial letter's span */
  struct Holder * h;     /* its paragraph, laid out */
  struct Para * para;    /* an inline initial letter's paragraph, its boxes' (paragraph_make()); its holder is `h` */
  double size;           /* the font size it is set at */
  double ascent, descent; /* its content area about its baseline, its font's */
  double baseline;
  double top, bottom;    /* its margin box */
  double text_width;     /* its glyphs' advance */
  /* An inline initial letter's border box (initial_make()): its inline and block sizes, and its top below the top of the
     first line box. */
  double box_width, box_height, box_top;
  double advance;        /* its margin box's inline size, its object's advance */
  GLAYINLINE_InitialLetterWrapOptions wrap;
  double justify;        /* under `wrap: grid`, where `justify-self` puts the letter in its room: 0 start, 1 end */
  /* The letter's fragment last placed (letter_on_line()): where in its line, where the letter's line begins along it,
     and its width. */
  GLAY_LogicalOffset placed;
  double placed_dx, placed_width;
  /* An inline initial letter's atomic inlines, `atom_count` of its block container's from `atom_first` (collect_run()),
     which its own paragraph lays out. */
  size_t atom_first, atom_count;
  /* A multi-line initial letter (CSS Inline 3, Multi-line Initial Letters; letter_lines()): `lines` of them, 1 for a
     letter on one line. The lines before the last are `wrap_para`'s, each on a line box of its own, the next line box
     `step` px below the one before; the last is `h`'s one line, on the first line of the normal text, which everything
     above describes. `start_on`: its inline-start edges are drawn on that line (the first, or under
     `box-decoration-break: clone`). `auto_inline`: its preferred inline size is automatic, so each line's box fits its
     own content. `line_left` and `line_room`: the line box each line is broken in, as if it were the first, px. `need`:
     the most room a line before the last needs, as line_need() counts it (measured). */
  size_t lines;
  struct Para * wrap_para;
  double step;
  bool start_on, auto_inline;
  double line_left, line_room;
  double need;
  double start_edges; /* its inline-start margin, border and padding where they are on its last line, else 0 */
  double kern;        /* its kern there (letter_kern()), an inset of its margin box on the line's start side */
  bool kern_far;      /* that side is the far one of the axis layout-inline's positions grow along */
  size_t last_line;   /* the line of `h`'s layout that is its line on the first line of the normal text (0 but where
                         that line is empty, letter_lines()) */
  /* The line boxes of its lines before the last (letter_only_make()): the block container's paragraph laid out from its
     start to the letter's end (`only[0]`, the first's) and from the letter's start (`only[1]`, the others'; the same
     holder where nothing is before the letter), one line each; the paragraph's lines then begin at the letter (`from`). */
  struct Holder * only[2];
  size_t from;
  /* A block overflow ellipsis on one of those line boxes (letter_mark()): 1 + that line (0: none). Of the letter the
     line box is laid out for: `mark_para`, the block container's paragraph made again with the mark in, its holder laid
     out to that one line (owned). Of that paragraph's own letter: `mark_cut`, the letter's line there as the mark left
     it where it displaced the end of it (one line of `wrap_para`'s, held; NULL: the whole line stays), and
     `mark_drops`, where it displaced the whole of it, so that no fragment of the letter is on that line. */
  size_t mark_on;
  struct Para * mark_para;
  struct Holder * mark_cut;
  bool mark_drops;
} Letter;

/* CSS Overflow 4's block overflow ellipsis laid out as content (ellipsis_make()): its text put into the paragraph at byte
   `at` of the text without it, an inline box of its own whose parent is the root inline box, in the style `style` (the
   ordinary root inline box's, never the ::first-line's). `text` NULL: no mark, only `stable`. `stable`: the paragraph is
   broken as `text-wrap-style: stable`, as the lines a block overflow ellipsis goes on are. */
typedef struct Mark {
  const char * text;
  size_t length;
  size_t at;
  const GMARK_CSS_Computed_Style * style;
  bool stable;
  size_t clamp_end;  /* with no text: the end of the last line a clamp keeps, which `balance` rebalances up to; or 0 */
  size_t line_start; /* the first byte of the line it goes on, in the text without it */
  bool in_first;     /* that line is the first line's paragraph's (Para), not the ordinary one's */
  /* The bytes right after it that end its line as they would have without it: collapsible white space that ended the
     content kept on the line, which phase 2 removes there (mark_at()), and a forced break that ended the line. Its
     inline box takes them in, and the line ends after it. */
  size_t spaces;
  /* The line box of a multi-line initial letter's line before its last that it goes on (letter_mark()): the letter's
     object is that line's margin box, `letter_advance` px, not the last line's exclusion. */
  bool letter_line;
  double letter_advance;
} Mark;

/* An absolutely or fixed positioned box among a paragraph's inline boxes: it is no part of the paragraph (absolute.c),
   which is only asked where it would have stood (CSS Positioned Layout 3, 3.1). */
typedef struct OofAnchor {
  const GLAY_Box * box;
  size_t at;              /* byte offset in the paragraph's text */
  size_t owner;           /* the innermost inline box, SIZE_MAX the root */
  bool letter;            /* it is in an inline initial letter, whose own paragraph says where it would have stood */
} OofAnchor;

typedef struct Build {
  GLAY_InlineEnv * env;
  const GLAY_Allocator * a;
  const GMARK_CSS_Flow * flow;
  GLAY_Unit content_inline;
  bool * clamped;
  /* While an inter-character annotation's content is made, whose writing mode is vertical-rl (CSS Ruby 1, 4.1), `flow`
     is that column's and `block_flow` the block container's, which its atomic inlines' margins are in; NULL otherwise. */
  const GMARK_CSS_Flow * block_flow;
  GMARK_CSS_Flow column;
  /* An inline initial letter's own paragraph (initial_make()) when above zero: the font size every box and run in it is
     set at, the letter's used one (CSS Inline 3, 7.2); its first Elem is the letter, whose edges are its fragment's. */
  double letter_size;
  /* In that paragraph made to be broken into the letter's lines (letter_lines()): the letter's own inline-axis margin,
     border and padding are its first box's, as any inline box's are. */
  bool letter_edges;
  /* In a block container's paragraph: how long the lines of its initial letter may be, px (INFINITY: no limit), and what
     a text-indent percentage resolves against (NULL: 0). */
  double letter_room;
  const GLAY_Unit * indent_basis;
  double frag_dx, frag_dy; /* where its line's origin is in the letter's fragment, px (letter_on_line()) */
  /* What an inline initial letter's percentage width and height resolve against, its containing block's inline and
     block sizes (initial_make()): indefinite while the block is measured (CSS Sizing 3, 5.2.1, the cyclic case). */
  GLAY_Size letter_basis[2];
  char * text;
  size_t length, cap;
  SpanInfo * info;
  size_t count, scap;
  Elem * elems;
  size_t ecount, ecap;
  double root_size; /* the block container's font size, px */
  OofAnchor * oofs; /* in the order of the text */
  size_t oof_count, oof_cap;
  const GMARK_CSS_Computed_Style * root_style;
  const GLAY_InlineAtom * atoms;
  size_t atom_count, atom_next;
  /* The atomic inlines in the annotations of the ruby being collected (ruby_collect()), and their twins restyled for the
     first line: among the block container's in tree order, but laid out in their annotations, not met by collect_run(),
     which passes over them (atom_pass()). */
  const GLAY_Box ** ann_atoms;
  size_t ann_atom_count, ann_atom_cap;
  int pass; /* 0: laid out; 1, 2: measured, each atomic inline its min-content or max-content contribution long */
  Letter letter;
  const struct FirstLine * first; /* the first formatted line's ::first-line, when this is its paragraph; NULL otherwise */
  const GLAY_Box * root_box;      /* the block container */
  RubyAnn * ruby;                 /* the ruby annotations, in the order their rubies are met */
  size_t ruby_count, ruby_cap;
  /* In an inter-character annotation's column: what a percentage margin or padding of a box in it resolves against, its
     content box's height (0: not yet known, the cyclic case), and the annotation's own style, whose own edges are of
     the block container's width. */
  GLAY_Unit column_basis;
  const GMARK_CSS_Computed_Style * column_own;
  /* The anonymous ruby boxes given layout-inline's tree (ruby_collect()), in document order, a parent before its
     children. */
  struct AnonBox * anon;
  size_t anon_count, anon_cap;
  size_t * tree_elem;             /* each of layout-inline's inline boxes' Elem (boxes_make()); NULL none */
  const GMARK_CSS_Computed_Style ** tree_style; /* each of those boxes' style (boxes_make()) */
  size_t tree_count;
  const Mark * mark;              /* the block overflow ellipsis to put in the text; NULL none */
  size_t mark_span;               /* its span once it is put there; SIZE_MAX not yet */
  size_t mark_split;              /* the first half of the span it split, SIZE_MAX none (mark_finish()) */
  size_t mark_box;                /* its inline box's index among layout-inline's (boxes_make()) */
  size_t space_split;             /* the first half of the span split where Mark::spaces end, SIZE_MAX none */
  Contents * contents;            /* the `display: contents` elements, in the order they begin */
  size_t ccount, ccap;
  size_t * open;                  /* those whose content is being collected, innermost last */
  size_t ocount, ocap;
  size_t * tree_contents;         /* each of layout-inline's inline boxes' Contents, SIZE_MAX none (boxes_make()) */
  /* The paragraph is bidirectional (boxes_make()): a right-to-left direction on its block container or an inline box in
     it, or a character the bidirectional algorithm reorders by in its text (bidi_text()). */
  bool bidi;
} Build;

static GLAY_Result push_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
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

/* A span of the paragraph's text, with the block overflow ellipsis put in before it or, at its byte, inside it, where it
   is due. An object's character (U+FFFC) is never divided: the ellipsis goes after it. */
static GLAY_Result add_span(Build * b, const char * text, size_t length, const GMARK_CSS_Computed_Style * style, size_t owner,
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
    return add_span(b, text + cut, length - cut, style, owner, error);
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
    return add_span(b, text, length, style, owner, error);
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

/* How far text of `size` px in the first face of `f` reaches over its alphabetic baseline (`over`) or under it. */
static double line_side(const GLAY_FontEntry * f, double size, double dpr, bool over) {
  const GLAY_FontLine l = glay__font_line(f, size, dpr);
  return over ? l.ascent : l.descent;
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
  const GLAY_FontLine l = glay__font_line(f, size, env->dpr);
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
  b->contents = (Contents *)grow(b->a, b->contents, &b->ccap, b->ccount + 1, sizeof *b->contents, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  b->open = (size_t *)grow(b->a, b->open, &b->ocap, b->ocount + 1, sizeof *b->open, &r, error);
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
  if ((r = env->tree->style(env->tree->user, node, pseudo, &style, &version, error)) != GLAY_OK) {
    return r;
  }
  if (style) {
    /* (A value refused is refused where it is set, on what is in it, glay__inline_check_style(); it is then not read.) */
    c->known = taken(read_white_space(env, style, &c->ws));
    c->style = style;
  }
  b->open[b->ocount++] = b->ccount++;
  return GLAY_OK;
}

/* The `display: contents` elements box `k` is in inside the nearest box it is in that has a node (CSS Display 3, 2.5: in
   the flat tree, between its node and that box's), from the innermost: how many, and the `want`th of them in `out`.
   A `display: contents` pseudo-element's text run is in that pseudo-element, and a pseudo-element's box in its
   originating element. SIZE_MAX: not known (an anonymous box, or one in a pseudo-element's box), which changes none. */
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
  /* (Those inside a box that has ended ended with it, leave().) */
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
  return !b->letter.on && initial_taken(b->env, s) &&
         (glay__pseudo_first_letter(glay_box_pseudo(box)) || glay__inline_initial_applies(b->env, box));
}

static GLAY_Result enter(Build * b, const GLAY_Box * box, size_t parent, GLAY_Error * error) {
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
  e->in = b->ocount && b->contents[b->open[b->ocount - 1]].owner == parent ? b->open[b->ocount - 1] : SIZE_MAX;
  e->cloned = cloned(env, s);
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
  if ((r = fonts_for(env, s, &e->font, error)) != GLAY_OK) {
    return r;
  }
  if (!e->font) {
    return fail(error, GLAY_ERR_INTERNAL, "An inline box whose font matches no face was generated", "font-family");
  }
  read_size(env, s, &e->size, b->clamped);
  e->line_height = used_line_height(env, s, e->font, e->size, b->clamped);
  read_shift(env, s, &e->shift);
  if (b->letter_size > 0) {
    /* In an initial letter's own paragraph every box is at the letter's used size, its line height not used. CSS Inline
       3, Font Sizing of Initial Letters calculates one "font size used for sizing the initial letter contents", and
       "These used font size calculations do not affect the computed font-size, and therefore have no effect on the
       computation of em length values", then asks "What about inheritance to descendants?" (ISSUE 4988). The reading
       built: the contents are sized at that one used size, a descendant's included whatever its own computed font-size,
       which, like the letter's, still resolves its `em` lengths. The letter's own edges are its fragment's. */
    e->size = b->letter_size;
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

static GLAY_Result leave(Build * b, size_t i, GLAY_Error * error) {
  Elem * e = &b->elems[i];
  while (b->ocount && b->contents[b->open[b->ocount - 1]].owner == i) {
    contents_close(b);
  }
  if (e->initial) {
    /* An initial letter: one object in its line, its text laid out on its own (initial_make()). */
    GLAY_Result r = add_span(b, "\xEF\xBF\xBC", 3, e->style, i, error);
    if (r != GLAY_OK) {
      return r;
    }
    b->info[b->count - 1].initial = true;
    b->elems[i].last = b->count - 1;
    return GLAY_OK;
  }
  if (e->tail) {
    /* An inline ::before or ::after: its content is its text, after its ::marker when it is a list item. */
    size_t n = 0;
    const char * t = glay_box_text(e->box, &n);
    GLAY_Result r = t && n ? add_span(b, t, n, e->style, i, error) : GLAY_OK;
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

static GLAY_Result collect_run(Build * b, const GLAY_Box * k, const GLAY_Box * last, size_t cur, const GLAY_Box * plain,
    GLAY_Error * error);

/* An anonymous ruby box (CSS Ruby 1, 2.2): a ruby container, base container or base that the box tree has no box for.
   layout-inline places an annotation against its base's
   box and gives the annotations of one level over the bases of one box one track (GLAYINLINE_Annotation::base_box), so
   each base, each segment's base container and each ruby container is a box there: an anonymous one has no edges, no
   strut and no vertical-align of its own, in its parent's style (anonymous boxes inherit, CSS 2 §9.2.1.1), and no
   fragment. It holds spans [sf, se); its parent is Elem `parent_elem` (SIZE_MAX: the root inline box), inside that
   Elem's Contents `in` (SIZE_MAX none), or the anonymous box `parent_anon` where that is not SIZE_MAX. */
typedef struct AnonBox {
  size_t parent_elem, parent_anon, in;
  size_t sf, se;
  const GMARK_CSS_Computed_Style * style;
  size_t tree, tree2; /* as Elem's */
  size_t parent_box;  /* the parent of its last piece made (boxes_make()) */
  unsigned trim;      /* not a ruby box but one round an atomic inline with `white-space-trim` (atom_wrap()): its bits */
} AnonBox;

/* `white-space-trim` of `s` (CSS Text 4, #white-space-trim) as layout-inline's bits. */
static unsigned trim_bits(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  const GMARK_CSS_Value * v = get(s, env->t.white_space_trim);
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

static GLAY_Result anon_put(Build * b, size_t parent_elem, size_t parent_anon, const GMARK_CSS_Computed_Style * style,
    size_t * out, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  b->anon = (AnonBox *)grow(b->a, b->anon, &b->anon_cap, b->anon_count + 1, sizeof *b->anon, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  /* Made while another anonymous box of the same element is being filled (a ruby, or an atomic inline's box, in an
     anonymous base): in that box. One being filled has no end yet. */
  for (size_t i = 0; i < b->anon_count && parent_anon == SIZE_MAX; i++) {
    size_t k = b->anon_count - 1 - i;
    if (b->anon[k].parent_elem == parent_elem && b->anon[k].se == b->anon[k].sf && b->anon[k].sf <= b->count) {
      parent_anon = k;
    }
  }
  memset(&b->anon[b->anon_count], 0, sizeof *b->anon);
  b->anon[b->anon_count].parent_elem = parent_elem;
  b->anon[b->anon_count].parent_anon = parent_anon;
  b->anon[b->anon_count].in =
      b->ocount && b->contents[b->open[b->ocount - 1]].owner == parent_elem ? b->open[b->ocount - 1] : SIZE_MAX;
  b->anon[b->anon_count].sf = b->anon[b->anon_count].se = b->count;
  b->anon[b->anon_count].style = style;
  *out = b->anon_count++;
  return GLAY_OK;
}

/* Where a ruby base's or base container's box is: Elem `elem`, or anonymous box `anon` (SIZE_MAX: not there). */
typedef struct RubyBox {
  size_t elem, anon;
} RubyBox;

/* The atomic inlines of annotation `a` and the annotations nested in it, and their twins restyled for the first line
   (gen_line.c, line_twin()), added to b->ann_atoms. */
static GLAY_Result ann_atoms_put(Build * b, const RubyAnn * a, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < a->span_count && r == GLAY_OK; i++) {
    const GLAY_Box * k = a->spans[i].atom, * twin;
    if (!k) {
      continue;
    }
    twin = glay__box_line_twin(k);
    b->ann_atoms = (const GLAY_Box **)grow(b->a, b->ann_atoms, &b->ann_atom_cap, b->ann_atom_count + 2, sizeof *b->ann_atoms, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    b->ann_atoms[b->ann_atom_count++] = k;
    if (twin) {
      b->ann_atoms[b->ann_atom_count++] = twin;
    }
  }
  for (size_t i = 0; i < a->child_count && r == GLAY_OK; i++) {
    r = ann_atoms_put(b, &a->children[i], error);
  }
  return r;
}

/* Past the atomic inlines next in tree order that are in the annotations of the ruby being collected (b->ann_atoms). */
static void atom_pass(Build * b) {
  while (b->atom_next < b->atom_count) {
    bool in = false;
    for (size_t i = 0; i < b->ann_atom_count && !in; i++) {
      in = b->ann_atoms[i] == b->atoms[b->atom_next].box;
    }
    if (!in) {
      return;
    }
    b->atom_next++;
  }
}

/* Each atomic inline of annotation `a` and the annotations nested in it found among b->atoms `from` to `to` (the ruby's,
   which it laid out in tree order): its twin restyled for the first line in the first line's paragraph, else itself, as
   collect_run() takes a base's. */
static GLAY_Result ann_atoms_find(Build * b, RubyAnn * a, size_t from, size_t to, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < a->span_count; i++) {
    AnnSpan * s = &a->spans[i];
    const GLAY_Box * twin;
    size_t j = from;
    if (!s->atom) {
      continue;
    }
    twin = glay__box_line_twin(s->atom);
    while (j < to && b->atoms[j].box != s->atom) {
      j++;
    }
    if (j == to || (twin && (j + 1 >= to || b->atoms[j + 1].box != twin))) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
    }
    s->atom_index = twin && b->first ? j + 1 : j;
  }
  for (size_t i = 0; i < a->child_count && r == GLAY_OK; i++) {
    r = ann_atoms_find(b, &a->children[i], from, to, error);
  }
  return r;
}

/* `white-space-trim: discard-before` and `discard-after` of atomic inline `k`, about to be added in Elem `cur`: the
   collapsible white space outside it goes (CSS Text 4). layout-inline takes them of an inline box, so it is given one
   round the object alone, with no edges, strut or control of its own, its index in `*out` for the caller to end. An
   anonymous replaced element's style is its pseudo-element's, whose own box's they are. */
static GLAY_Result atom_wrap(Build * b, const GLAY_Box * k, size_t cur, size_t * out, GLAY_Error * error) {
  unsigned trim = trim_bits(b->env, box_style(k)) &
                  (unsigned)(GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_BEFORE | GLAYINLINE_WHITE_SPACE_TRIM_DISCARD_AFTER);
  GLAY_Result r;
  if (!trim || (glay__box_replaced(k) && glay__box_replaced(k)->anonymous)) {
    return GLAY_OK;
  }
  if ((r = anon_put(b, cur, SIZE_MAX, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, out, error)) != GLAY_OK) {
    return r;
  }
  b->anon[*out].trim = trim;
  return GLAY_OK;
}

static GLAY_Result note_oof(Build * b, const GLAY_Box * box, size_t cur, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  OofAnchor * o;
  b->oofs = (OofAnchor *)grow(b->a, b->oofs, &b->oof_cap, b->oof_count + 1, sizeof *b->oofs, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  o = &b->oofs[b->oof_count++];
  o->box = box;
  o->letter = false;
  o->at = b->length;
  o->owner = cur;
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
    if ((r = note_oof(b, k, cur, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The out-of-flow boxes anywhere under inline initial letter `box`, whose content is not this paragraph's text but the
   letter's own (initial_make()). */
static GLAY_Result note_letter_oofs(Build * b, const GLAY_Box * box, size_t cur, GLAY_Error * error) {
  const GLAY_Box * k = glay_box_first_child(box);
  GLAY_Result r;
  while (k) {
    if (glay__box_out_of_flow(k)) {
      if ((r = note_oof(b, k, cur, error)) != GLAY_OK) {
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

/* The out-of-flow boxes of a ruby: those its bases hold are noted as their content is collected; each other one stands
   where the next base after it begins, or where the last ends. One in an annotation's text is noted so too, and placed
   in the annotation (oofs_resolve()). `roots` to `last` are the ruby's boxes, `from` its first span and
   `noted` the out-of-flow boxes noted before it. The new ones end in the order of the text. */
static GLAY_Result ruby_oofs(Build * b, const GLAY_Box * root, const GLAY_Box * last, size_t cur, size_t from, size_t noted,
    GLAY_Error * error) {
  GLAY_Result r;
  for (const GLAY_Box * top = root; top; top = top == last ? NULL : glay_box_next_sibling(top)) {
    const GLAY_Box * k = top;
    while (k) {
      if (glay__box_out_of_flow(k)) {
        bool met = false;
        for (size_t i = 0; i < b->oof_count && !met; i++) {
          met = b->oofs[i].box == k;
        }
        if (!met) {
          size_t at = b->length, i = from;
          for (; i < b->count; i++) {
            if (b->info[i].box && glay__box_tree_order(k, b->info[i].box) < 0) {
              at = b->info[i].start;
              break;
            }
          }
          if ((r = note_oof(b, k, cur, error)) != GLAY_OK) {
            return r;
          }
          b->oofs[b->oof_count - 1].at = at;
        }
      }
      else if (!glay__inline_atomic(b->env, k) && glay_box_first_child(k)) {
        /* (An atomic inline's own come from its layout.) */
        k = glay_box_first_child(k);
        continue;
      }
      while (k != top && !glay_box_next_sibling(k)) {
        k = glay_box_parent(k);
      }
      k = k == top ? NULL : glay_box_next_sibling(k);
    }
  }
  for (size_t i = noted + 1; i < b->oof_count; i++) {
    OofAnchor an = b->oofs[i];
    size_t k = i;
    for (; k > noted && (b->oofs[k - 1].at > an.at ||
                            (b->oofs[k - 1].at == an.at && glay__box_tree_order(b->oofs[k - 1].box, an.box) > 0));
         k--) {
      b->oofs[k] = b->oofs[k - 1];
    }
    b->oofs[k] = an;
  }
  return GLAY_OK;
}

/* A ruby as layout-inline's ruby (CSS Ruby 1, 3): its container `ruby`, or (`ruby` NULL) the anonymous one around the run
   that `first` begins, in inline box `cur`. Its base level is the paragraph's spans, inside the container's inline box
   and its base containers' as the plan has them (an anonymous empty base an object of no advance), and its annotations
   are kept (b->ruby) for ruby_make(). `*laid` false: box generation refused it (glay__inline_ruby_check(), whose
   verdict this is), and it is laid out as the inline boxes it is made of. `*end`: the last box it took. */
static GLAY_Result ruby_collect(Build * b, const GLAY_Box * ruby, const GLAY_Box * first, size_t cur, bool * laid,
    const GLAY_Box ** end, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  size_t oof_from = b->oof_count, span_from = b->count;
  GLAY_RubyPlan plan;
  RubyAnn * anns = NULL;
  size_t * spans = NULL; /* each base's spans: [spans[2i], spans[2i + 1]) */
  RubyBox * where = NULL; /* each base's box, then each segment's base container's */
  size_t atom_from = 0;   /* the first of its atomic inlines among b->atoms */
  Verdict v;
  GLAY_Result r;
  *laid = false;
  if ((r = glay__ruby_plan(env, ruby, first, &plan, error)) != GLAY_OK) {
    goto done;
  }
  if (plan.annotation_count && !(anns = (RubyAnn *)b->a->calloc_fn(b->a->ctx, plan.annotation_count, sizeof *anns))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  /* Laid out as ruby in both paragraphs or in neither: refused on the first formatted line in its styles there, it is
     refused on every line (glay__inline_ruby_check()). The annotations are kept in this paragraph's styles. */
  if ((r = ruby_verdict(env, &plan, false, b->first ? NULL : anns, &v, error)) != GLAY_OK || !taken(v) ||
      (r = ruby_verdict(env, &plan, true, b->first ? anns : NULL, &v, error)) != GLAY_OK || !taken(v)) {
    goto done;
  }
  if (!(spans = (size_t *)b->a->calloc_fn(b->a->ctx, 2 * plan.base_count + 2, sizeof *spans))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  if (!(where = (RubyBox *)b->a->calloc_fn(b->a->ctx, plan.base_count + plan.segment_count + 1, sizeof *where))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  /* The atomic inlines in its annotations are its block container's, in tree order among its bases': its bases take
     theirs in turn, passing over these (atom_pass()), and these are found among the ruby's once its bases are taken. */
  atom_from = b->atom_next;
  b->ann_atom_count = 0;
  for (size_t i = 0; i < plan.annotation_count && r == GLAY_OK; i++) {
    r = ann_atoms_put(b, &anns[i], error);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  {
    const GMARK_CSS_Computed_Style * rs = ruby_style(&plan, b->first != NULL);
    RubyBox * seg_box = where + plan.base_count; /* each segment's base container */
    size_t owner = cur, bc = SIZE_MAX, ruby_anon = SIZE_MAX, seg = SIZE_MAX, seg_anon = SIZE_MAX;
    const GLAY_Box * bc_box = NULL;
    if (ruby) {
      if ((r = enter(b, ruby, cur, error)) != GLAY_OK) {
        goto done;
      }
      owner = b->ecount - 1;
    }
    /* An anonymous ruby container: an anonymous box. */
    if (!ruby && (r = anon_put(b, cur, SIZE_MAX, rs, &ruby_anon, error)) != GLAY_OK) {
      goto done;
    }
    for (size_t i = 0; i < plan.base_count; i++) {
      const GLAY_RubyBase * base = &plan.bases[i];
      size_t in, s = SIZE_MAX, first_elem;
      s = base_segment(&plan, i);
      if (base->container != bc_box || s != seg) {
        if (bc_box && (r = leave(b, bc, error)) != GLAY_OK) {
          goto done;
        }
        if (seg_anon != SIZE_MAX) {
          b->anon[seg_anon].se = b->count;
        }
        bc_box = base->container;
        seg = s;
        seg_anon = SIZE_MAX;
        if (bc_box) {
          if ((r = enter(b, bc_box, owner, error)) != GLAY_OK) {
            goto done;
          }
          bc = b->ecount - 1;
          /* Margin, border and padding do not apply to a base container (CSS Ruby 1, "Styling Ruby Boxes"). */
          b->elems[bc].ms = b->elems[bc].me = b->elems[bc].bps = b->elems[bc].bpe = 0;
          b->elems[bc].block_before = b->elems[bc].block_after = b->elems[bc].mbs = b->elems[bc].mbe = 0;
        }
        /* Each segment's base container: an anonymous one is an anonymous box. */
        if (s != SIZE_MAX && !bc_box &&
            (r = anon_put(b, ruby_anon != SIZE_MAX ? SIZE_MAX : owner, ruby_anon, rs, &seg_anon, error)) != GLAY_OK) {
          goto done;
        }
        if (s != SIZE_MAX && s < plan.segment_count) {
          seg_box[s].elem = seg_anon == SIZE_MAX ? bc : SIZE_MAX;
          seg_box[s].anon = seg_anon;
        }
      }
      in = bc_box ? bc : owner;
      spans[2 * i] = b->count;
      first_elem = b->ecount;
      where[i].elem = where[i].anon = SIZE_MAX;
      /* An anonymous base that is no white space (an empty one's object included): a box of its own over its spans, in
         its parent's style, made before them so that a box round an atomic inline in it (atom_wrap()) comes inside. */
      if (base->kind != GLAY_RUBY_BASE_SPACE && base->kind != GLAY_RUBY_BASE_BOX) {
        size_t k;
        if ((r = anon_put(b, bc_box ? bc : owner, seg_anon != SIZE_MAX ? seg_anon : bc_box ? SIZE_MAX : ruby_anon,
                 bc_box ? b->elems[bc].style : rs, &k, error)) != GLAY_OK) {
          goto done;
        }
        where[i].anon = k;
      }
      if (base->kind == GLAY_RUBY_BASE_EMPTY) {
        if ((r = add_span(b, "\xEF\xBF\xBC", 3, in == SIZE_MAX ? b->root_style : b->elems[in].style, in, error)) != GLAY_OK) {
          goto done;
        }
        b->info[b->count - 1].ruby_empty = true;
      }
      else {
        r = collect_run(b, base->first, base->kind == GLAY_RUBY_BASE_BOX ? base->first : base->last, in,
            base->kind == GLAY_RUBY_BASE_BOX ? base->first : NULL, error);
        if (r != GLAY_OK) {
          goto done;
        }
        /* A base box that holds no text (`<rb></rb>`): an object of no advance in it, as in an anonymous empty one, for
           its column to stand on. */
        if (base->kind == GLAY_RUBY_BASE_BOX && b->count == spans[2 * i] && first_elem < b->ecount &&
            b->elems[first_elem].box == base->first) {
          if ((r = add_span(b, "\xEF\xBF\xBC", 3, b->elems[first_elem].style, first_elem, error)) != GLAY_OK) {
            goto done;
          }
          b->info[b->count - 1].ruby_empty = true;
          b->elems[first_elem].empty = false;
          b->elems[first_elem].first = spans[2 * i];
          b->elems[first_elem].last = b->count - 1;
        }
      }
      spans[2 * i + 1] = b->count;
      if (base->kind == GLAY_RUBY_BASE_SPACE) {
        continue;
      }
      if (where[i].anon != SIZE_MAX) {
        b->anon[where[i].anon].sf = spans[2 * i];
        b->anon[where[i].anon].se = spans[2 * i + 1];
      }
      else if (base->kind == GLAY_RUBY_BASE_BOX && first_elem < b->ecount && b->elems[first_elem].box == base->first) {
        where[i].elem = first_elem;
      }
      else {
        /* A base box that made no element of its own: an anonymous one in its place. */
        const GMARK_CSS_Computed_Style * st = bc_box ? b->elems[bc].style : rs;
        size_t k;
        if ((r = anon_put(b, bc_box ? bc : owner, seg_anon != SIZE_MAX ? seg_anon : bc_box ? SIZE_MAX : ruby_anon, st, &k, error)) !=
            GLAY_OK) {
          goto done;
        }
        b->anon[k].sf = spans[2 * i];
        b->anon[k].se = spans[2 * i + 1];
        where[i].anon = k;
      }
    }
    if (bc_box && (r = leave(b, bc, error)) != GLAY_OK) {
      goto done;
    }
    if (seg_anon != SIZE_MAX) {
      b->anon[seg_anon].se = b->count;
    }
    if (ruby && (r = leave(b, owner, error)) != GLAY_OK) {
      goto done;
    }
    if (ruby_anon != SIZE_MAX) {
      b->anon[ruby_anon].se = b->count;
    }
  }
  atom_pass(b);
  b->ann_atom_count = 0;
  for (size_t i = 0; i < plan.annotation_count && r == GLAY_OK; i++) {
    r = ann_atoms_find(b, &anns[i], atom_from, b->atom_next, error);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  b->ruby = (RubyAnn *)grow(b->a, b->ruby, &b->ruby_cap, b->ruby_count + plan.annotation_count, sizeof *b->ruby, &r, error);
  if (r != GLAY_OK) {
    goto done;
  }
  for (size_t i = 0; i < plan.annotation_count; i++) {
    RubyAnn * a = &anns[i];
    a->plan = b->ruby_count;
    a->span_first = spans[2 * a->base_first];
    a->span_end = spans[2 * a->base_last + 1];
    for (size_t c = 0; c < a->col_count; c++) {
      a->cols[c].at = spans[2 * a->cols[c].at];
    }
    /* Its base's box: its base's, or over several bases its segment's base container (layout-inline's base_box). Inter-
       annotation white space stands against none. */
    a->base_elem = a->base_anon = SIZE_MAX;
    if (!a->white_space && a->base_first == a->base_last) {
      a->base_elem = where[a->base_first].elem;
      a->base_anon = where[a->base_first].anon;
    }
    else if (!a->white_space && a->segment < plan.segment_count) {
      a->base_elem = where[plan.base_count + a->segment].elem;
      a->base_anon = where[plan.base_count + a->segment].anon;
    }
    if (a->span_end == a->span_first) {
      r = fail(error, GLAY_ERR_INTERNAL, "A ruby base holds no text", NULL);
      goto done;
    }
  }
  for (size_t i = 0; i < plan.annotation_count; i++) {
    b->ruby[b->ruby_count++] = anns[i];
    memset(&anns[i], 0, sizeof anns[i]);
  }
  *laid = true;
  *end = ruby ? ruby : plan.last;
  {
    /* (A principal box's children are all its ruby's.) */
    const GLAY_Box * p = ruby ? NULL : glay_box_parent(first);
    bool principal = p && (glay__ruby_principal(env, p) || glay__ruby_role(env, p) == GLAY_RUBY_PRINCIPAL);
    if ((r = ruby_oofs(b, principal ? glay_box_first_child(p) : ruby ? ruby : first, principal ? NULL : *end, cur, span_from,
             oof_from, error)) != GLAY_OK) {
      goto done;
    }
  }
done:
  b->ann_atom_count = 0;
  for (size_t i = 0; anns && i < plan.annotation_count; i++) {
    ruby_ann_free(b->a, &anns[i]);
  }
  b->a->free_fn(b->a->ctx, anns);
  b->a->free_fn(b->a->ctx, spans);
  b->a->free_fn(b->a->ctx, where);
  glay__ruby_plan_free(env, &plan);
  return r;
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

/* Every inline-level box of the run of siblings `k` to `last` (to the end when NULL), in inline box `cur`, and inside
   them, in tree order, as spans. `plain`: a ruby base box laid out as the inline box it is, which a misparented one
   would otherwise begin its own anonymous ruby again (ruby_collect()). */
static GLAY_Result collect_run(Build * b, const GLAY_Box * k, const GLAY_Box * last, size_t cur, const GLAY_Box * plain,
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
         `display: contents` element too: what holds it is that box, CSS Inline 3, 4.6). */
      if ((r = add_span(b, FORCED_BREAK, FORCED_BREAK_BYTES, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, cur, error)) != GLAY_OK) {
        return r;
      }
      b->info[b->count - 1].box = k;
      b->info[b->count - 1].brk = true;
    }
    else if (glay__inline_text(env, k) && glay__box_leader(k)) {
      if ((r = add_span(b, "\xEF\xBF\xBC", 3, set_in(b, k), cur, error)) != GLAY_OK) {
        return r;
      }
      b->info[b->count - 1].box = k;
      b->info[b->count - 1].leader = true;
    }
    else if (glay__inline_text(env, k)) {
      t = glay_box_text(k, &n);
      if (t && n) {
        if ((r = add_span(b, t, n, set_in(b, k), cur, error)) != GLAY_OK) {
          return r;
        }
        b->info[b->count - 1].box = k;
      }
    }
    else if (glay_box_mode(k) == &env->atomic_mode || glay_box_mode(k) == &env->atomic_flex_mode || glay_box_mode(k) == &env->atomic_grid_mode) {
      /* An atomic inline (CSS 2 §9.2.2): one object in its paragraph, in the style of the box it is in, its content
         its own. */
      size_t use;
      const GLAY_Box * twin = glay__box_line_twin(k);
      atom_pass(b);
      use = b->atom_next;
      if (b->atom_next >= b->atom_count || b->atoms[b->atom_next].box != k ||
          (twin && (b->atom_next + 1 >= b->atom_count || b->atoms[b->atom_next + 1].box != twin))) {
        return fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
      }
      size_t wrap = SIZE_MAX;
      if ((r = atom_wrap(b, k, cur, &wrap, error)) != GLAY_OK ||
          (r = add_span(b, "\xEF\xBF\xBC", 3, cur == SIZE_MAX ? b->root_style : b->elems[cur].style, cur, error)) != GLAY_OK) {
        return r;
      }
      if (wrap != SIZE_MAX) {
        b->anon[wrap].se = b->count;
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
        if ((r = ruby_collect(b, role == GLAY_RUBY_CONTAINER ? k : NULL, k, cur, &laid, &end, error)) != GLAY_OK) {
          return r;
        }
        k = end;
      }
      if (!laid) {
        if ((r = enter(b, k, cur, error)) != GLAY_OK) {
          return r;
        }
        cur = b->ecount - 1;
        if (b->elems[cur].initial) {
          /* An initial letter: its content is its own paragraph (initial_make()), which lays out the atomic inlines in it,
             the next of the block container's in tree order (a box restyled for the first line among them). */
          atom_pass(b);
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
          if ((r = ruby_collect(b, NULL, glay__inflow_first(k), cur, &held, &end, error)) != GLAY_OK) {
            return r;
          }
          descend = !held;
          if (held) {
            b->elems[cur].tail = glay_box_pseudo(k) != GLAY_PSEUDO_NONE;
          }
        }
        else if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
          /* An inline ::before, ::after or ::marker: its content is its text, which leave() adds after its children (an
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
          if ((r = leave(b, cur, error)) != GLAY_OK) {
            return r;
          }
          cur = b->elems[cur].parent;
        }
      }
    }
    else {
      return fail(error, GLAY_ERR_INTERNAL, "A block-level box among inline-level ones", NULL);
    }
    if (descend) {
      k = glay__inflow_first(k);
      continue;
    }
    /* On to the next box: the next sibling, or up out of the inline boxes that end here; the run ends at `last`. */
    for (;;) {
      if (!(glay_box_parent(k) == top && k == last) && (r = note_oofs(b, glay_box_next_sibling(k), cur, error)) != GLAY_OK) {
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
      if ((r = leave(b, cur, error)) != GLAY_OK) {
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
    if ((r = add_span(b, "\xEF\xBF\xBC", 3, b->root_style, SIZE_MAX, error)) != GLAY_OK) {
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
    if ((r = ruby_collect(b, NULL, glay__inflow_first(owner), SIZE_MAX, &held, &end, error)) != GLAY_OK) {
      return r;
    }
    if (!held && (r = collect_run(b, glay__inflow_first(owner), NULL, SIZE_MAX, NULL, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = collect_run(b, glay__inflow_first(owner), NULL, SIZE_MAX, NULL, error)) != GLAY_OK) {
    return r;
  }
  while (b->ocount) {
    contents_close(b);
  }
  if (glay_box_pseudo(owner) != GLAY_PSEUDO_NONE && (t = glay_box_text(owner, &n)) != NULL && n) {
    /* A pseudo-element's block box whose content is its text (after its ::marker, when it is a list item). */
    if ((r = add_span(b, t, n, set_in(b, owner), SIZE_MAX, error)) != GLAY_OK) {
      return r;
    }
    b->info[b->count - 1].box = owner;
    b->info[b->count - 1].own = true;
  }
  return GLAY_OK;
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
  out->metrics_step = 1.0 / env->dpr; /* as glay__font_line() has them (design.md §12, "Font metrics on device pixels") */
  read_size(env, s, &out->size, clamped);
  read_line_height(env, s, out->size, &out->line_height, clamped);
  read_spacing(env, s, env->p.letter_spacing, out->size, &out->letter_spacing, clamped);
  read_spacing(env, s, env->p.word_spacing, out->size, &out->word_spacing, clamped);
  /* CSS Inline 3, 4.1: a span's text is aligned by its own computed dominant baseline, and a box's content by the box's;
     the span or box itself by its parent's (layout-inline's GLAYINLINE_TextStyle::dominant_baseline). */
  out->dominant_baseline = dominant_of(env, s);
  return GLAY_OK;
}

static GLAY_Result to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error);

/* How far the first face of style `ts` has its baseline of kind `kind` above its alphabetic baseline, px (negative below
   it), in a paragraph of writing mode `wm` and text orientation `to`: layout-inline's reading of the face's baseline
   table and Appendix A.2's stand-ins (CSS Inline 3, 3.1), taken from it, not made again here. It is the
   GLAYINLINE_Layout::dominant_baseline_height of a one-character paragraph in that style with that dominant baseline,
   which is how far a line's baseline is above the root inline box's alphabetic one. */
static GLAY_Result baseline_height(const GLAY_Allocator * a, const GLAYINLINE_TextStyle * ts, GLAYINLINE_WritingMode wm,
    GLAYINLINE_TextOrientation to, GLAYINLINE_DominantBaseline kind, double * out, GLAY_Error * error) {
  static const char text[] = "0";
  GLAYINLINE_ParagraphOptions po;
  GLAYINLINE_TextSpan span;
  GLAYINLINE_Paragraph * para = NULL;
  GLAYINLINE_Layout layout;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  *out = 0;
  if (kind == GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC) {
    return GLAY_OK;
  }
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
    return to_glay(lr, &ie, error);
  }
  if ((lr = glayinline_paragraph_layout(para, GLAYINLINE_UNBOUNDED, &layout, &ie)) != GLAYINLINE_OK) {
    glayinline_paragraph_free(para);
    return to_glay(lr, &ie, error);
  }
  *out = layout.dominant_baseline_height;
  glayinline_layout_free(&layout);
  glayinline_paragraph_free(para);
  if (!__builtin_isfinite(*out)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a baseline height that is not a number", "layout-inline");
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
    return fail(error, GLAY_ERR_OOM, "Out of memory naming a font family", NULL);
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
  if ((r = fonts_for(env, s, &all, error)) != GLAY_OK) {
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
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a span's alternates", NULL);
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
        return fail(error, GLAY_ERR_OOM, "Out of memory setting a span's alternates", NULL);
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

/* The text properties of a span style `ts` set by text_style() from `s`, for text in `lang` (text.c): its features (with
   `font-variant-numeric`, and the alternates `@font-feature-values` names), language, locations, capitals, transform and
   spacing, pointing into `store`. */
static GLAY_Result text_props(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAY_Lang lang, GLAYINLINE_TextStyle * ts,
    GLAY_TextStore * store, GLAY_Error * error) {
  GLAY_TextAlternates al;
  bool lost; /* refused by alternates_check(); the span is then set without the values */
  GLAY_Result r = alternates_of(env, s, store, &al, &lost, error);
  if (r != GLAY_OK) {
    return r;
  }
  return glay__text_span(&env->t, s, oget(env, s, env->p.font_variant_numeric), &al, lang, ts, store, error);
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

/* A shift's alignment, selector and value for layout-inline: a length or percentage (of the shifted box's line height,
   CSS Inline 3, 4.3) resolved here. */
static double parent_size(const Build * b, const Elem * e) {
  return e->parent == SIZE_MAX ? b->root_size : b->elems[e->parent].size;
}

/* `parent`: the font size of the box it is in, px (parent_size()). */
static void shift_to(const Elem * e, double parent, GLAYINLINE_Alignment * align, GLAYINLINE_BaselineShift * kind,
    double * value, bool * clamped) {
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
    if (px_of(e->shift.amount, gmark_css_computed_effective_zoom(e->style), &px, clamped)) {
      *value = px;
      return;
    }
    if (glay_unit_from_px(e->line_height, &basis, clamped) &&
        glay_length_resolve(e->shift.amount, &basis, gmark_css_computed_effective_zoom(e->style), &u, &lk, clamped, NULL) == GLAY_OK && lk == GLAY_LENGTH_RESOLVED) {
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
  g = fail(error, g, e->message ? e->message : "layout-inline failed", "layout-inline");
  if (error) {
    error->layout_inline = *e;
  }
  return g;
}

/* A line box's block size: its height in a row, its width in a column. */
static double line_thickness(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l) {
  return vertical_flow(flow) ? l->box.width : l->box.height;
}

/* Where a line's dominant baseline is, as a distance from its block-start edge (layout-inline's `baseline`, its y in
   a row and its x in a column): with `dominant-baseline: auto`, the alphabetic baseline of a row, the central axis of a
   column of mixed or upright text, and the alphabetic baseline of a sideways column (CSS Inline 3, 3.1). */
static double line_axis(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l);

/* A physical position across line `l` (a y in a row, an x in a column) as a distance from the line's block-start edge. */
static double from_block_start(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l, double at) {
  if (!vertical_flow(flow)) {
    return at - l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? at - l->box.x : l->box.x + l->box.width - at;
}

/* Where line `l` of holder `h` has the baseline its block container exports (CSS Align 3, 9.1: a block container's first
   and last baselines are its first and last line boxes'), as a distance from the line's block-start edge. Layout keeps
   one baseline of a box, the one a parent aligns it by under `dominant-baseline: auto` in the box's own writing mode
   (atom_box(), atom_object()): the root inline box's alphabetic baseline in a row and in a sideways column, its central
   one in a column of mixed or upright text (CSS Inline 3, 4.1). The line's own baseline is the paragraph's dominant
   one (line_axis()), which may be another: the root's alphabetic baseline is GLAYINLINE_Layout::dominant_baseline_height
   from it toward the glyphs' feet (the line-under side: down in a row, away from over_right()'s side in a column), and
   its central one that far from the alphabetic one as layout-inline measures the strut's face (baseline_height()), kept
   in `*memo` for the holder `*memo_of` (a holder is shared and not written here). */
static GLAY_Result export_axis(const GLAY_Allocator * a, const GMARK_CSS_Flow * flow, const Holder * h, const GLAYINLINE_Line * l,
    const Holder ** memo_of, double * memo, double * out, GLAY_Error * error) {
  double dbh = h->layout.dominant_baseline_height, toward_over, alpha;
  if (!vertical_flow(flow)) {
    *out = from_block_start(flow, l, l->baseline + dbh);
    return GLAY_OK;
  }
  toward_over = over_right(flow) ? 1 : -1;
  alpha = l->baseline - toward_over * dbh;
  if (!central_flow(flow)) {
    *out = from_block_start(flow, l, alpha);
    return GLAY_OK;
  }
  if (h->layout.dominant_baseline == GLAYINLINE_DOMINANT_BASELINE_CENTRAL) {
    *out = line_axis(flow, l);
    return GLAY_OK;
  }
  if (*memo_of != h) {
    GLAY_Result r = baseline_height(a, &h->strut, inline_writing_mode(flow), text_orientation_of(flow),
        GLAYINLINE_DOMINANT_BASELINE_CENTRAL, memo, error);
    if (r != GLAY_OK) {
      return r;
    }
    *memo_of = h;
  }
  *out = from_block_start(flow, l, alpha + toward_over * *memo);
  return GLAY_OK;
}

/* Where line `l` of `lay` begins in the block axis, in the block positions layout-inline was given
   (GLAYINLINE_FlowOptions::top, and those GLAYINLINE_LineBoxFn is asked of): its top in a row; in a column, its left
   where the block start is the left, and where it is the right, how far its right is from the right of the stack of
   lines, which is the layout's width (layout-inline puts the first box's right edge that far from it). */
static double line_block_pos(const GMARK_CSS_Flow * flow, const GLAYINLINE_Layout * lay, const GLAYINLINE_Line * l) {
  if (!vertical_flow(flow)) {
    return l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? l->box.x : lay->width - (l->box.x + l->box.width);
}

static double line_axis(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l) {
  if (!vertical_flow(flow)) {
    return l->baseline - l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? l->baseline - l->box.x
                                                                       : l->box.x + l->box.width - l->baseline;
}

/* Where the runs of a line are, by span: what the edges at a run's two ends are made of. */
typedef struct LineView {
  const GLAYINLINE_Line * line;
  const SpanInfo * info;
  const GLAYINLINE_TextSpan * spans; /* the spans the line was laid out from (an object's own shift) */
  const char * text;                 /* the text they were laid out from */
  bool phantom; /* CSS 2 §9.4.2: the line is zero height, and so is every inline box on it */
  double resolution; /* the paragraph's grid step, glayinline_paragraph_resolution() */
  double scale;      /* the line's text-fit factor: 1, or the scale its text was laid again at */
  /* How far the line's baseline is above the root inline box's alphabetic one (its layout's
     GLAYINLINE_Layout::dominant_baseline_height): 0 under an alphabetic dominant baseline. */
  double dbh;
  /* The line's box pieces by box, so that finding one box's takes no walk over every piece: `piece_first[box]` is one
     more than the index of layout-inline box `box`'s first piece on the line, 0 none, and `piece_next[k]` the same of
     the next piece of piece k's box, in the line's order. Made by boxes_on_line(); NULL in other views. */
  const size_t * piece_first;
  const size_t * piece_next;
} LineView;

/* Whether a line is phantom (CSS 2 §9.4.2): no text but collapsible white space, no preserved white space, no inline
   box with a nonzero margin, border or padding, no other content. Such a line box is treated as zero height, and as
   not there for margin collapsing. */
/* Whether piece `pc` of Elem `e`'s inline box holds the box's start edge, and its end edge: not on the side where the
   block overflow ellipsis splits the box (boxes_make()), unless it is cloned. */
static bool piece_start(const Elem * e, const GLAYINLINE_BoxPiece * pc) {
  return pc->start_edge && (e->cloned || pc->box + 1 != e->tree2);
}

static bool piece_end(const Elem * e, const GLAYINLINE_BoxPiece * pc) {
  return pc->end_edge && (e->cloned || !e->tree2 || pc->box + 1 != e->tree);
}

static bool phantom(const Build * b, const char * text, const GLAYINLINE_Line * l) {
  for (size_t k = 0; k < l->box_count; k++) {
    /* An empty box with edges has no run: its piece has them. */
    const GLAYINLINE_BoxPiece * pc = &l->boxes[k];
    size_t x = pc->box < b->tree_count ? b->tree_elem[pc->box] : SIZE_MAX;
    const Elem * e = x != SIZE_MAX ? &b->elems[x] : NULL;
    if (e && ((piece_start(e, pc) && (e->ms != 0 || e->bps != 0)) || (piece_end(e, pc) && (e->me != 0 || e->bpe != 0)))) {
      return false;
    }
  }
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * r = &l->runs[k];
    const SpanInfo * s = &b->info[r->span];
    if (r->edge_before != 0 || r->edge_after != 0 || s->atom != SIZE_MAX || s->leader) {
      return false;
    }
    /* Each span's white space is its box's. Preserve-spaces keeps a segment break as a space, which is preserved white
       space too. */
    GLAYINLINE_WhiteSpaceCollapse ws = s->ws;
    bool spaces_kept = ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES ||
                       ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_SPACES;
    bool breaks_kept = spaces_kept || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS;
    for (size_t i = r->start; i < r->end; i++) {
      char c = text[i];
      if (c == '\n' ? breaks_kept : (c == ' ' || c == '\t' || c == '\r') ? spaces_kept : true) {
        return false;
      }
    }
  }
  return true;
}

static GLAY_Result box_fragment(Build * b, const Elem * e, double left, double right, double top, double bottom, double origin,
    double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

/* The y of the alphabetic baseline of inline box `ei` on line `v`, a box that is not one of layout-inline's (a box
   that is gives its place itself, GLAYINLINE_BoxPiece: box_on_line()): the pen of a run in the box, its own or a
   descendant's that nothing between moves, is its baseline (GLAYINLINE_PlacedGlyph::pen_y, the run's alphabetic one).
   Without one on the line: the root's alphabetic baseline where neither the box nor a box it is in is shifted; else a
   run of a descendant whose boxes between are raised or lowered by lengths, less what they add up to. A line of none
   of these (no glyph of the box's on it) has the root's alphabetic baseline. Only an initial letter's box is not one of
   layout-inline's (in_tree()), and nothing in a letter is shifted (letter_sized()). */
static double tree_baseline(const Build * b, size_t ei, const LineView * v) {
  const GLAYINLINE_Line * l = v->line;
  double by = 0;
  bool have = false, moved = false;
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    const SpanInfo * si = &b->info[run->span];
    double up = 0;
    bool exact = true, usable = true, mine = false;
    if (!run->glyph_count) {
      continue;
    }
    if (si->own_shift) {
      /* An object set off its box's baseline: by a length, or it says nothing of the box's. */
      const GLAYINLINE_InlineObject * ob = v->spans[run->span].style.inline_object;
      usable = ob && ob->alignment == GLAYINLINE_ALIGNMENT_BASELINE && ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH;
      up = usable ? ob->baseline_shift_value : 0;
      exact = false;
    }
    for (size_t x = si->owner; x != SIZE_MAX && usable; x = b->elems[x].parent) {
      const Elem * xe = &b->elems[x];
      if (x == ei) {
        mine = true;
        break;
      }
      if (xe->tree && shifted(&xe->shift)) {
        GLAYINLINE_Alignment al;
        GLAYINLINE_BaselineShift kind;
        double value = 0;
        bool clamped = false;
        usable = by_length(&xe->shift);
        shift_to(xe, parent_size(b, xe), &al, &kind, &value, &clamped);
        up += value;
        exact = false;
      }
    }
    if (!mine || !usable) {
      continue;
    }
    if (exact) {
      return run->glyphs[0].pen_y;
    }
    if (!have) {
      by = run->glyphs[0].pen_y + up;
      have = true;
    }
  }
  for (size_t x = ei; x != SIZE_MAX && !moved; x = b->elems[x].parent) {
    moved = shifted(&b->elems[x].shift);
  }
  /* (The root's alphabetic baseline: in a row, below the line's dominant one by LineView::dbh.) */
  return have && moved ? by : l->baseline + v->dbh;
}

/* Whether inline box `e`'s inline-start side is at the far end of the line (right in a row, bottom in a column): its own
   direction names the side (CSS 2 §8.6), as layout-inline places its edges (GLAYINLINE_InlineBox::direction). */
static bool box_far_start(const Elem * e) {
  GMARK_CSS_Flow f = gmark_css_computed_flow(e->style);
  return far_start(&f);
}

/* Where a stretch from `lo` to `hi` along horizontal line `l` ends before the first inter-character annotation column
   layout-inline spliced into it; and (inter_character_cut()) where a piece of inline box `e` there does. CSS Ruby 1,
   "Inter-character Ruby Layout": each such annotation "is placed immediately to the right of the relevant ruby base",
   into the base level, so a ruby container and a base container hold it, and a base and the boxes in it do not;
   layout-inline puts the column after its base's rightmost unit, in that unit's room, which the boxes of that unit take
   in. */
static double column_cut(const GLAYINLINE_Line * l, double lo, double hi) {
  double cut = hi;
  for (size_t j = 0; j < l->annotation_count; j++) {
    const GLAYINLINE_LineAnnotation * la = &l->annotations[j];
    double c = la->box.x;
    if (la->kind == GLAYINLINE_ANNOTATION_RUBY && la->vertical && c > lo + 1.0 / 128 && c < cut &&
        la->box.x + la->box.width <= hi + 1.0 / 128) {
      cut = c;
    }
  }
  return cut;
}

static double inter_character_cut(const Build * b, const Elem * e, const GLAYINLINE_Line * l, double lo, double hi) {
  GLAY_RubyRole role = glay__ruby_role_of(b->env->flow, e->style);
  return role == GLAY_RUBY_CONTAINER || role == GLAY_RUBY_BASE_CONTAINER ? hi : column_cut(l, lo, hi);
}

/* The fragments of inline box `e` on line `v` (its runs rf and rl found, or its pieces on the line), added to
   `line_builder`. */
static GLAY_Result box_on_line(Build * b, size_t ei, const LineView * v, double content_px,
    GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const Elem * e = &b->elems[ei];
  const GLAYINLINE_Line * l = v->line;
  const GMARK_CSS_Flow * flow = b->flow;
  bool vert = vertical_flow(flow), high = box_far_start(e);
  double left = 0, right = 0, y, top = 0, bottom = 0;
  /* The block positions below are layout-inline's (y, in a row) or from the line's block-start edge (in a column). */
  double origin = vert ? 0 : l->box.y;
  GLAY_Result r = GLAY_OK;
  if (right < left) {
    right = left;
  }
  /* The block axis: its content area, its font's ascent and descent about its baseline (CSS 2 §10.6.1), and its
     border and padding outside that. Its baseline is the line's root baseline unless it or a box it is in is shifted;
     then it is the baseline layout-inline set the shifted text on. */
  y = l->baseline;
  if (vert) {
    /* In a column (CSS Inline 3, 3.1): its content area about its own dominant baseline, where layout-inline put the
       box (its piece's baseline, ascent toward the column's right edge and descent toward its left, measured from the
       box's own dominant baseline). Every box in a column is one of layout-inline's (an initial letter's, the one box
       that is not, is refused in a column). */
    double right_x = 0, left_x = 0;
    bool piece = e->tree && v->piece_first[e->tree - 1];
    if (piece) {
      const GLAYINLINE_BoxPiece * own = &l->boxes[v->piece_first[e->tree - 1] - 1];
      right_x = own->baseline + own->ascent;
      left_x = own->baseline - own->descent;
    }
    if (!piece) {
      return fail(error, GLAY_ERR_INTERNAL, "An inline box in a column has no piece on a line it is on", "layout-inline");
    }
    if (gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT) {
      top = left_x - l->box.x - e->block_before;
      bottom = right_x - l->box.x + e->block_after;
    }
    else {
      top = l->box.x + l->box.width - right_x - e->block_before;
      bottom = l->box.x + l->box.width - left_x + e->block_after;
    }
  }
  else {
    /* In a row: one of layout-inline's boxes is where it put its piece on the line, its content area about its own
       dominant baseline (GLAYINLINE_BoxPiece: whatever moved it, its own vertical-align or a box's it is in, and whatever
       its baseline is). Another (an object standing for a box) has its font's
       ascent and descent about its alphabetic baseline, found from its content's glyphs (tree_baseline()). */
    bool piece = e->tree && v->piece_first[e->tree - 1];
    if (piece) {
      const GLAYINLINE_BoxPiece * own = &l->boxes[v->piece_first[e->tree - 1] - 1];
      top = own->baseline - own->ascent - e->block_before;
      bottom = own->baseline + own->descent + e->block_after;
    }
    if (!piece) {
      y = tree_baseline(b, ei, v);
      const GLAY_FontLine fl = glay__font_line(e->font, e->size * v->scale, b->env->dpr);
      top = y - fl.ascent - e->block_before;
      bottom = y + fl.descent + e->block_after;
    }
  }
  if (e->stretch) {
    /* CSS Inline 3, 6.1 `inline-sizing: stretch`: the box's margin box fills its line box in the block axis, its
       content area what its block-axis margins, border and padding leave of it (none, where they leave nothing). It
       does not change the line box, which is made before the box is sized (layout-inline's
       glayinline_layout_inline_box_rects() sizes it the same way). */
    top = origin + e->mbs;
    bottom = origin + line_thickness(flow, l) - e->mbe;
    if (bottom < top + e->block_before + e->block_after) {
      bottom = top + e->block_before + e->block_after;
    }
  }
  if (v->phantom) {
    /* A phantom line is treated as zero height for placing what is in it (§9.4.2): the inline boxes on it (with no
       edges and no content, or it would not be phantom) are empty rectangles at its top, as both pinned browsers
       measure them. */
    top = bottom = origin;
  }
  /* One of layout-inline's boxes (in_tree()): a fragment for each piece of it on the line (CSS 2 §9.10 and §8.6, CSS
     Writing Modes 4, 2.4.5), which runs outside the edges drawn there; its border box is that less the margin of each. */
  size_t one = e->tree ? v->piece_first[e->tree - 1] : 0;
  size_t two = e->tree2 ? v->piece_first[e->tree2 - 1] : 0;
  while ((one || two) && r == GLAY_OK) {
    size_t * first = !two || (one && one < two) ? &one : &two; /* the two boxes' pieces, in the line's order */
    const GLAYINLINE_BoxPiece * pc = &l->boxes[*first - 1];
    double lo = pc->pos, hi = pc->pos + pc->size;
    *first = v->piece_next[*first - 1];
    if (!vert) {
      hi = inter_character_cut(b, e, l, lo, hi);
    }
    /* (an edge narrower than nothing, a negative margin, adds nothing to a piece's extent: the piece ends at the
       content there, the border and padding inside its border box) */
    if (piece_start(e, pc)) {
      const double in = e->ms + e->bps < 0 ? -e->bps : e->ms;
      *(high ? &hi : &lo) += high ? -in : in;
    }
    if (piece_end(e, pc)) {
      const double in = e->me + e->bpe < 0 ? -e->bpe : e->me;
      *(high ? &lo : &hi) += high ? in : -in;
    }
    if (hi < lo) {
      hi = lo;
    }
    r = box_fragment(b, e, lo, hi, top, bottom, origin, content_px, line_builder, error);
  }
  return r;
}

/* Give the builder of the fragment of inline box `box` its used padding, and get its used margins (CSS 2 §10.3.1: an
   `auto` one is 0; percentages of the containing block's inline size), by physical side. */
static GLAY_Result inline_used(Build * b, const GLAY_Box * box, GLAY_FragmentBuilder * fb, GLAY_Unit margin[4],
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  GMARK_CSS_Flow own;
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  GLAY_Unit basis, padding[4];
  GLAY_Result r;
  memset(margin, 0, 4 * sizeof *margin);
  if (!s) {
    return GLAY_OK;
  }
  own = gmark_css_computed_flow(s);
  basis = glay__inline_in_column(b->env, box) && s != b->column_own ? b->column_basis : b->content_inline;
  if ((r = glay__read_padding_border(b->env->flow, s, &own, basis, &pad, &bor, b->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(b->env->flow, s, &own, basis, &ms, &me, &bs, &be, b->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__physical_edges(&own, pad.inline_start, pad.inline_end, pad.block_start, pad.block_end, padding);
  glay__fragment_builder_set_padding(fb, padding);
  glay__physical_edges(&own, ms.value, me.value, bs.value, be.value, margin);
  return GLAY_OK;
}

/* Record on the last child of `line_builder`, atomic inline `at`, the margins it was placed with. */
static void atom_used(const Build * b, const GLAY_InlineAtom * at, GLAY_FragmentBuilder * line_builder) {
  GLAY_Unit margin[4];
  glay__physical_edges(b->flow, at->margin_inline_start, at->margin_inline_end, at->margin_block_start,
      at->margin_block_end, margin);
  glay__fragment_builder_set_child_margins(line_builder, glay__fragment_builder_child_count(line_builder) - 1, margin);
}

/* One fragment of `box` on a line: `left` to `right` along it, `top` to `bottom` across it (from `origin`). */
static GLAY_Result frag_of(Build * b, const GLAY_Box * box, double left, double right, double top, double bottom, double origin,
    double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = b->flow;
  GLAY_FragmentBuilder * fb = NULL;
  GLAY_Fragment * frag = NULL;
  GLAY_LogicalSize size;
  GLAY_LogicalOffset at;
  GLAY_Unit margin[4];
  GLAY_Result r;
  if ((r = glay_fragment_builder_create(b->a, box, b->flow, &fb, error)) != GLAY_OK) {
    return r;
  }
  /* In an initial letter's own paragraph, its line is where the letter's content is in its fragment (letter_on_line()). */
  left += b->frag_dx;
  right += b->frag_dx;
  top += b->frag_dy;
  bottom += b->frag_dy;
  if (!glay_unit_from_measure(right - left, &size.inline_size, b->clamped) ||
      !glay_unit_from_measure(bottom - top, &size.block_size, b->clamped) ||
      !glay_unit_from_measure(far_start(flow) ? content_px - right : left, &at.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - origin, &at.block_offset, b->clamped)) {
    glay_fragment_builder_discard(fb);
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an inline box at a position that is not a number", "layout-inline");
  }
  if ((r = glay_fragment_builder_set_size(fb, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if ((r = inline_used(b, box, fb, margin, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  glay_fragment_builder_set_clamped(fb, *b->clamped);
  if ((r = glay_fragment_builder_finish(fb, &frag, error)) != GLAY_OK) {
    return r;
  }
  r = glay_fragment_builder_add_child(line_builder, frag, at, error);
  glay_fragment_unref(frag);
  if (r == GLAY_OK) {
    glay__fragment_builder_set_child_margins(line_builder, glay__fragment_builder_child_count(line_builder) - 1, margin);
  }
  return r;
}

/* One fragment of inline box `e` on a line. */
static GLAY_Result box_fragment(Build * b, const Elem * e, double left, double right, double top, double bottom, double origin,
    double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  return frag_of(b, e->box, left, right, top, bottom, origin, content_px, line_builder, error);
}

/* ---- ruby on a line ---- */

/* Placing a line's ruby boxes (ruby_on_line()): the line, and the annotation containers met, each the union of its
   annotations' boxes. */
typedef struct RubyLine {
  Build * b;
  const GLAYINLINE_Line * l;
  bool vert, left;
  double origin, content_px;
  GLAY_FragmentBuilder * lb;
  struct {
    const GLAY_Box * box;
    double lo, hi, top, bottom;
  } * cs;
  size_t cn, ccap;
} RubyLine;

/* An annotation's physical box as along the line (`lo` to `hi`) and across it, from the line's block-start side in a
   column (box_on_line()). */
static void ann_rect(const RubyLine * o, const GLAYINLINE_Rect * r, double * lo, double * hi, double * top, double * bottom) {
  const GLAYINLINE_Line * l = o->l;
  if (!o->vert) {
    *lo = r->x;
    *hi = r->x + r->width;
    *top = r->y;
    *bottom = r->y + r->height;
  }
  else {
    *lo = r->y;
    *hi = r->y + r->height;
    *top = o->left ? r->x - l->box.x : l->box.x + l->box.width - (r->x + r->width);
    *bottom = *top + r->width;
  }
}

/* Whether annotation `la`'s text runs across the line rather than along it: an inter-character annotation, a column
   across a horizontal line (CSS Ruby 1, "Inter-character Ruby Layout"). The rubies nested in it are placed along its
   text, which is across the line there. */
static bool ann_across(const RubyLine * o, const GLAYINLINE_LineAnnotation * la) {
  return la->vertical && !o->vert;
}

/* Box `r` of an annotation nested in `la` (or `la`'s own, `nested` false), along `la`'s text (`*lo` to `*hi`) and across
   it (`*top` to `*bottom`, from the side its track starts): ann_rect()'s, its axes exchanged where `la`'s text runs across
   the line. An annotation nested in a column is in that column too (layout-inline sets the rubies nested in an
   annotation in the annotation's writing mode). */
static void ann_axes(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GLAYINLINE_Rect * r, double * lo, double * hi,
    double * top, double * bottom) {
  if (!ann_across(o, la)) {
    ann_rect(o, r, lo, hi, top, bottom);
    return;
  }
  ann_rect(o, r, top, bottom, lo, hi);
}

/* The fragment of `box` in annotation `la`'s axes (ann_axes()): along its text `lo` to `hi`, across it `top` to `bottom`. */
static GLAY_Result ann_frag(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GLAY_Box * box, double lo, double hi,
    double top, double bottom, GLAY_Error * error) {
  if (ann_across(o, la)) {
    return frag_of(o->b, box, top, bottom, lo, hi, o->origin, o->content_px, o->lb, error);
  }
  return frag_of(o->b, box, lo, hi, top, bottom, o->origin, o->content_px, o->lb, error);
}

/* An annotation's own content area across its text: its track (`top` to `bottom`, in ann_axes()) less the annotations
   of the rubies nested in it, which layout-inline grows it by on their sides. */
static void ann_own(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, double * top, double * bottom) {
  double t = *top, u = *bottom;
  for (size_t pass = 0; pass < la->child_count; pass++) {
    for (size_t c = 0; c < la->child_count; c++) {
      double lo, hi, ct, cb;
      ann_axes(o, la, &la->children[c].box, &lo, &hi, &ct, &cb);
      if (ct <= t + 1.0 / 128 && cb > t && cb < u) {
        t = cb;
      }
      else if (cb >= u - 1.0 / 128 && ct < u && ct > t) {
        u = ct;
      }
    }
  }
  *top = t;
  *bottom = u;
}

/* The base container content box an inter-character annotation `a`'s container coincides with, on a horizontal line:
   `*lo` to `*hi` (holding its column on entry) widened over its bases' runs, and `*top` to `*bottom` their content
   area, their ascent and descent about their baseline. */
static void inter_character_container(const RubyLine * o, const RubyAnn * a, double * lo, double * hi, double * top,
    double * bottom) {
  const GLAYINLINE_Line * l = o->l;
  bool found = false;
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    double y;
    if (run->span < a->span_first || run->span >= a->span_end || run->hanging) {
      continue;
    }
    *lo = run->pos < *lo ? run->pos : *lo;
    *hi = run->pos + run->advance > *hi ? run->pos + run->advance : *hi;
    if (!found) {
      /* (Every base's text is in its ruby container's font and on its baseline, else refused: base_verdict().) */
      y = run->glyph_count ? run->glyphs[0].pen_y : l->baseline;
      *top = y - run->ascent;
      *bottom = y + run->descent;
      found = true;
    }
  }
}

static GLAY_Result container_add(RubyLine * o, const GLAY_Box * box, double lo, double hi, double top, double bottom,
    GLAY_Error * error);

/* container_add() in annotation `la`'s axes (ann_axes()). */
static GLAY_Result ann_container_add(RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GLAY_Box * box, double lo, double hi,
    double top, double bottom, GLAY_Error * error) {
  if (ann_across(o, la)) {
    return container_add(o, box, top, bottom, lo, hi, error);
  }
  return container_add(o, box, lo, hi, top, bottom, error);
}

static GLAY_Result container_add(RubyLine * o, const GLAY_Box * box, double lo, double hi, double top, double bottom,
    GLAY_Error * error) {
  size_t c = 0;
  GLAY_Result r = GLAY_OK;
  while (c < o->cn && o->cs[c].box != box) {
    c++;
  }
  if (c == o->cn) {
    o->cs = grow(o->b->a, o->cs, &o->ccap, o->cn + 1, sizeof *o->cs, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    o->cs[c].box = box;
    o->cs[c].lo = lo;
    o->cs[c].hi = hi;
    o->cs[c].top = top;
    o->cs[c].bottom = bottom;
    o->cn++;
    return GLAY_OK;
  }
  o->cs[c].lo = lo < o->cs[c].lo ? lo : o->cs[c].lo;
  o->cs[c].hi = hi > o->cs[c].hi ? hi : o->cs[c].hi;
  o->cs[c].top = top < o->cs[c].top ? top : o->cs[c].top;
  o->cs[c].bottom = bottom > o->cs[c].bottom ? bottom : o->cs[c].bottom;
  return GLAY_OK;
}

/* The extent along annotation `la`'s text of its glyphs that set bytes `start` to `end` of its text (a run may set more
   than that), each its pen's advance: in `*lo` and `*hi`; false when none is on the line. In a column the pen is along
   it (`pen_y`), in a column across a row (inter-character) too. */
static bool runs_over(const GLAYINLINE_LineAnnotation * la, size_t start, size_t end, double * lo, double * hi) {
  bool any = false;
  for (size_t k = 0; k < la->run_count; k++) {
    const GLAYINLINE_LineRun * run = &la->runs[k];
    if (run->start >= end || run->end <= start || run->hanging) {
      continue;
    }
    for (size_t g = 0; g < run->glyph_count; g++) {
      const GLAYINLINE_PlacedGlyph * gl = &run->glyphs[g];
      double pen = la->vertical ? gl->pen_y : gl->pen_x;
      double e = pen + gl->advance, a = e < pen ? e : pen, b = e < pen ? pen : e;
      if (gl->cluster < start || gl->cluster >= end) {
        continue;
      }
      *lo = any && *lo < a ? *lo : a;
      *hi = any && *hi > b ? *hi : b;
      any = true;
    }
  }
  return any;
}

/* An inline box's inline-axis margins, border and padding, and its block-axis border and padding, in its own writing mode
   and direction (CSS 2 §8.6), px; percentages of the block container's content box's inline size, as enter() reads
   them. */
typedef struct AnnEdges {
  double ms, me;   /* inline-start and inline-end margins */
  double bps, bpe; /* border and padding at the inline start and end */
  double before, after; /* border and padding at the block start and end */
  double mbs, mbe;      /* block-start and block-end margins */
} AnnEdges;

static GMARK_CSS_Flow edge_flow(const GMARK_CSS_Computed_Style * s, bool column) {
  GMARK_CSS_Flow own = gmark_css_computed_flow(s);
  if (column) {
    own.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  }
  return own;
}

/* Box `s`'s edges as its annotation's line has them: in an inter-character annotation (`column`) vertical-rl's sides,
   which is every element's writing mode there but one directly in its annotation container, which keeps the container's
   (CSS Ruby 1, 4.1, the `rtc` note) and whose physical sides are the same ones. */
static GLAY_Result ann_box_edges(Build * b, const GMARK_CSS_Computed_Style * s, bool column, AnnEdges * out,
    GLAY_Error * error) {
  GMARK_CSS_Flow own = edge_flow(s, column);
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  GLAY_Result r;
  GLAY_Unit basis = column && s != b->column_own ? b->column_basis : b->content_inline;
  memset(out, 0, sizeof *out);
  if ((r = glay__read_padding_border(b->env->flow, s, &own, basis, &pad, &bor, b->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(b->env->flow, s, &own, basis, &ms, &me, &bs, &be, b->clamped, error)) != GLAY_OK) {
    return r;
  }
  out->ms = glay_unit_to_px(ms.value);
  out->me = glay_unit_to_px(me.value);
  out->bps = glay_unit_to_px(glay_unit_add(pad.inline_start, bor.inline_start, b->clamped));
  out->bpe = glay_unit_to_px(glay_unit_add(pad.inline_end, bor.inline_end, b->clamped));
  out->before = glay_unit_to_px(glay_unit_add(pad.block_start, bor.block_start, b->clamped));
  out->after = glay_unit_to_px(glay_unit_add(pad.block_end, bor.block_end, b->clamped));
  out->mbs = glay_unit_to_px(bs.value);
  out->mbe = glay_unit_to_px(be.value);
  return GLAY_OK;
}

/* ann_box_edges() as a box of annotation `la` stands on the line: in an inter-character annotation, a column across a
   row, the side across it that is measured from first (ann_axes()) is the physical left, which is vertical-rl's block
   end. */
static GLAY_Result placed_edges(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GMARK_CSS_Computed_Style * s,
    AnnEdges * out, GLAY_Error * error) {
  bool column = ann_across(o, la);
  GLAY_Result r = ann_box_edges(o->b, s, column, out, error);
  if (r == GLAY_OK && column) {
    double t = out->before, m = out->mbs;
    out->before = out->after;
    out->after = t;
    out->mbs = out->mbe;
    out->mbe = m;
  }
  return r;
}

/* Piece `pc` of a box over annotation `la`'s text, along its text (`*lo` to `*hi`, outside the edges drawn there) and
   across it its content area, its own font's ascent and descent about its baseline (ann_axes()): in a column its pen is
   across the column, its ascent toward the right (box_on_line()). */
static void piece_axes(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GLAYINLINE_BoxPiece * pc, double * lo, double * hi,
    double * top, double * bottom) {
  GLAYINLINE_Rect r;
  if (!la->vertical) {
    r.x = pc->pos;
    r.width = pc->size;
    r.y = pc->baseline - pc->ascent;
    r.height = pc->ascent + pc->descent;
  }
  else {
    r.y = pc->pos;
    r.height = pc->size;
    r.x = pc->baseline - pc->descent;
    r.width = pc->ascent + pc->descent;
  }
  ann_axes(o, la, &r, lo, hi, top, bottom);
}

/* Inline-axis margins `ms` and `me` taken off a box's extent along its text, `*lo` to `*hi`, on the sides its own
   direction names (`start`, `end`: the edges are drawn there). */
static void margins_off(const GMARK_CSS_Computed_Style * s, bool column, double ms, double me, bool start, bool end,
    double * lo, double * hi) {
  GMARK_CSS_Flow f = edge_flow(s, column);
  bool high = far_start(&f);
  if (start) {
    *(high ? hi : lo) += high ? -ms : ms;
  }
  if (end) {
    *(high ? lo : hi) += high ? me : -me;
  }
  if (*hi < *lo) {
    *hi = *lo;
  }
}

static GLAY_Result atom_place(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

static GLAY_Result atom_place_column(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob,
    const GLAYINLINE_Line * l, const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder,
    GLAY_Error * error);

/* The inline boxes and atomic inlines of annotation `a` laid out as `la`, whose pieces `pf` to `pf + pn` are `a`'s (all
   of them, or its part's of a merged annotation): an inline box's fragment for each piece, outside its margins, across
   its text its content area with its block-axis border and padding outside that (as box_on_line()); an atomic inline's
   where layout-inline put its object, as one in the paragraph (atom_place()). Its own box is ann_on_line()'s and its
   nested rubies' nested_on_line()'s. */
static GLAY_Result ann_content_on_line(RubyLine * o, const GLAYINLINE_LineAnnotation * la, const RubyAnn * a, size_t pf, size_t pn,
    GLAY_Error * error) {
  Build * b = o->b;
  GLAY_Result r = GLAY_OK;
  for (size_t k = pf; k < pf + pn && k < la->box_count && r == GLAY_OK; k++) {
    const GLAYINLINE_BoxPiece * pc = &la->boxes[k];
    const AnnBox * x = pc->box < a->box_count ? &a->boxes[pc->box] : NULL;
    double lo, hi, top, bottom;
    AnnEdges e;
    if (!x || x->kind != ANN_BOX_INLINE) {
      continue;
    }
    if ((r = placed_edges(o, la, x->style, &e, error)) != GLAY_OK) {
      return r;
    }
    piece_axes(o, la, pc, &lo, &hi, &top, &bottom);
    margins_off(x->style, ann_across(o, la), e.ms, e.me, pc->start_edge, pc->end_edge, &lo, &hi);
    top -= e.before;
    bottom += e.after;
    r = ann_frag(o, la, x->box, lo, hi, top, bottom, error);
  }
  for (size_t k = 0; k < la->run_count && r == GLAY_OK; k++) {
    const GLAYINLINE_LineRun * run = &la->runs[k];
    if (!run->object) {
      continue;
    }
    for (size_t i = 0; i < a->span_count && r == GLAY_OK; i++) {
      const AnnSpan * sp = &a->spans[i];
      if (sp->atom && sp->atom_index < b->atom_count && sp->object && (const void *)&b->atoms[sp->atom_index] == run->object) {
        r = ann_across(o, la)
                ? atom_place_column(b, &b->atoms[sp->atom_index], sp->object, o->l, run, o->content_px, o->lb, error)
                : atom_place(b, &b->atoms[sp->atom_index], sp->object, o->l, run, o->content_px, o->lb, error);
      }
    }
  }
  return r;
}

/* The piece of box `i` of annotation `a` among `la`'s pieces; NULL none on the line. */
static const GLAYINLINE_BoxPiece * ann_piece(const GLAYINLINE_LineAnnotation * la, size_t pf, size_t pn, size_t i) {
  for (size_t k = pf; k < pf + pn && k < la->box_count; k++) {
    if (la->boxes[k].box == i) {
      return &la->boxes[k];
    }
  }
  return NULL;
}

/* Annotation `a`'s own box along its text, `*lo` to `*hi` holding its column on entry (or a merged annotation's part's
   text, `part`, whose pieces are `pf` to `pf + pn`): its margin box spans its column (CSS Ruby 1, 3.1.1), so its
   border box is that less its inline-axis margins; a part's is its piece's, where it has one on the line, less them. */
static GLAY_Result own_along(RubyLine * o, const GLAYINLINE_LineAnnotation * la, const RubyAnn * a, bool part, size_t pf, size_t pn,
    double * lo, double * hi, GLAY_Error * error) {
  const GLAYINLINE_BoxPiece * pc;
  AnnEdges e;
  GLAY_Result r;
  if (!a->box_count || a->boxes[0].kind != ANN_BOX_OWN) {
    return GLAY_OK;
  }
  if ((r = placed_edges(o, la, a->boxes[0].style, &e, error)) != GLAY_OK) {
    return r;
  }
  pc = part ? ann_piece(la, pf, pn, 0) : NULL;
  if (pc) {
    double t, u;
    piece_axes(o, la, pc, lo, hi, &t, &u);
    margins_off(a->boxes[0].style, ann_across(o, la), e.ms, e.me, pc->start_edge, pc->end_edge, lo, hi);
  }
  else {
    margins_off(a->boxes[0].style, ann_across(o, la), e.ms, e.me, true, true, lo, hi);
  }
  return GLAY_OK;
}

/* Where the text of annotation `anns[i]` begins in the text of the merged annotation it is a part of: layout-inline
   sets a level's annotations as one text, each sibling's after those before it (merge_levels() lists them in order).
   A line's runs and nested annotations give their bytes in that whole text, on a divided annotation's later lines
   too. */
static size_t merged_start(const RubyAnn * anns, size_t i) {
  size_t at = 0;
  for (size_t k = 0; k < i; k++) {
    if (anns[k].plan == anns[i].plan && anns[k].segment == anns[i].segment && anns[k].level == anns[i].level) {
      at += anns[k].length;
    }
  }
  return at;
}

/* Whether child `lj` of a line's annotation is one of annotation `a`'s own, `a`'s text beginning at byte `toff` of that
   annotation's: it names its place among `a`'s. */
static bool own_child(const GLAYINLINE_LineAnnotation * lj, const RubyAnn * a, size_t toff) {
  return lj->base_start >= toff && lj->base_end <= toff + a->length && lj->annotation_index < a->child_count;
}

/* The boxes of the rubies nested in annotation `a`, laid out as `la`, or where `a` is a part of a merged annotation,
   in `la`, whose pieces `from` to `from + count` are `a`'s and whose text holds `a`'s from byte `toff`: its own content area
   `top` to `bottom` across its text (ann_axes(): across the line, or along it where `la` is a column across a row):
   their ruby container, base container and base boxes over the runs of its text that are theirs, across it their
   content area where layout-inline put them (each its own font's, with a ruby container's block-axis border and padding
   outside that), as an inline box's is; and their annotations, as the paragraph's are (ruby_on_line()), over their bases
   in its text, with the content of each. Every extent is read along and across `la`'s text, so in an inter-character
   annotation the nested rubies are placed down its column and their annotations beside it. A merged annotation's
   children are every part's, each over its own part's text and naming its place among that part's own. */
static GLAY_Result nested_on_line(RubyLine * o, const GLAYINLINE_LineAnnotation * la, const RubyAnn * a, size_t from,
    size_t count, size_t toff, double top, double bottom, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < a->box_count && r == GLAY_OK; i++) {
    const AnnBox * x = &a->boxes[i];
    const GLAYINLINE_BoxPiece * pc = ann_piece(la, from, count, i);
    double lo, hi, t = top, u = bottom;
    if ((x->kind != ANN_BOX_RUBY && x->kind != ANN_BOX_BC && x->kind != ANN_BOX_BASE) ||
        !runs_over(la, toff + x->start, toff + x->end, &lo, &hi)) {
      continue;
    }
    if (pc) {
      AnnEdges e;
      double plo, phi;
      if ((r = placed_edges(o, la, x->style, &e, error)) != GLAY_OK) {
        return r;
      }
      if (x->kind == ANN_BOX_BC) {
        memset(&e, 0, sizeof e); /* (CSS Ruby 1, "Styling Ruby Boxes": none applies to a base container) */
      }
      piece_axes(o, la, pc, &plo, &phi, &t, &u);
      margins_off(x->style, ann_across(o, la), e.ms, e.me, pc->start_edge, pc->end_edge, &plo, &phi);
      lo = plo < lo ? plo : lo;
      hi = phi > hi ? phi : hi;
      t -= e.before;
      u += e.after;
    }
    /* And the columns of its bases: an annotation over them that is wider than they are widens them (3.1.1). */
    for (size_t j = 0; j < la->child_count; j++) {
      const GLAYINLINE_LineAnnotation * lj = &la->children[j];
      double jl, jh, jt, jb;
      /* (A merged one's text is in its columns, which its bases' boxes already span.) */
      if (lj->kind != GLAYINLINE_ANNOTATION_RUBY || lj->part_count || !own_child(lj, a, toff) ||
          a->children[lj->annotation_index].start < x->start || a->children[lj->annotation_index].end > x->end) {
        continue;
      }
      ann_axes(o, la, &lj->box, &jl, &jh, &jt, &jb);
      lo = jl < lo ? jl : lo;
      hi = jh > hi ? jh : hi;
    }
    r = ann_frag(o, la, x->box, lo, hi, t, u, error);
  }
  for (size_t i = 0; i < la->child_count && r == GLAY_OK; i++) {
    const GLAYINLINE_LineAnnotation * lc = &la->children[i];
    size_t parts = lc->part_count ? lc->part_count : 1;
    if (lc->base_start < toff || lc->base_end > toff + a->length) {
      continue; /* another part's */
    }
    for (size_t q = 0; q < parts && lc->kind == GLAYINLINE_ANNOTATION_RUBY && r == GLAY_OK; q++) {
      /* The whole annotation, or a merged one's part, as ruby_on_line() gives ann_on_line() those of the paragraph. */
      bool part = lc->part_count != 0;
      size_t index = part ? lc->parts[q].annotation_index : lc->annotation_index;
      size_t pf = part ? lc->parts[q].box_first : 0, pn = part ? lc->parts[q].box_count : lc->box_count;
      const RubyAnn * ca;
      double lo, hi, ctop, cbottom, own_top, own_bottom, text_lo, text_hi;
      if (index >= a->child_count) {
        continue;
      }
      ca = &a->children[index];
      ann_axes(o, la, part ? &lc->parts[q].box : &lc->box, &lo, &hi, &ctop, &cbottom);
      text_lo = lo;
      text_hi = hi;
      {
        double rl, rh;
        const GLAYINLINE_BoxPiece * base = ca->on_box ? ann_piece(la, from, count, ca->on_box - 1) : NULL;
        if (runs_over(la, toff + ca->start, toff + ca->end, &rl, &rh)) {
          lo = rl < lo ? rl : lo;
          hi = rh > hi ? rh : hi;
        }
        if (base) {
          /* Its base's box's margin box, as a paragraph's ruby's column holds it (ann_on_line()). */
          double t2, u2;
          piece_axes(o, la, base, &rl, &rh, &t2, &u2);
          lo = rl < lo ? rl : lo;
          hi = rh > hi ? rh : hi;
        }
      }
      for (size_t j = 0; j < la->child_count; j++) {
        const GLAYINLINE_LineAnnotation * lj = &la->children[j];
        double jl, jh, jt, jb;
        if (j == i || lj->kind != GLAYINLINE_ANNOTATION_RUBY || lj->part_count || !own_child(lj, a, toff) ||
            a->children[lj->annotation_index].start != ca->start || a->children[lj->annotation_index].end != ca->end) {
          continue;
        }
        ann_axes(o, la, &lj->box, &jl, &jh, &jt, &jb);
        lo = jl < lo ? jl : lo;
        hi = jh > hi ? jh : hi;
      }
      own_top = ctop;
      own_bottom = cbottom;
      ann_own(o, lc, &own_top, &own_bottom);
      if (ca->box) {
        /* (A part of a merged annotation is as long as its text in the track, which is not its own base's column.) */
        double flo = part ? text_lo : lo, fhi = part ? text_hi : hi, atop = own_top, abottom = own_bottom;
        const GLAYINLINE_BoxPiece * pc = part ? ann_piece(lc, pf, pn, 0) : NULL;
        r = own_along(o, lc, ca, part, pf, pn, &flo, &fhi, error);
        if (r == GLAY_OK && pc && ca->box_count && ca->boxes[0].kind == ANN_BOX_OWN) {
          /* Its own content area in the track, as a part of one of the paragraph's (ann_on_line()). */
          AnnEdges e;
          double blo, bhi;
          if ((r = placed_edges(o, lc, ca->boxes[0].style, &e, error)) == GLAY_OK) {
            piece_axes(o, lc, pc, &blo, &bhi, &atop, &abottom);
            atop -= e.before;
            abottom += e.after;
          }
        }
        if (r == GLAY_OK) {
          r = ann_frag(o, la, ca->box, flo, fhi, atop, abottom, error);
        }
      }
      if (r == GLAY_OK && ca->container) {
        r = ann_container_add(o, la, ca->container, lo, hi, ctop, cbottom, error);
      }
      if (r == GLAY_OK) {
        r = ann_content_on_line(o, lc, ca, pf, pn, error);
      }
      if (r == GLAY_OK) {
        r = nested_on_line(o, lc, ca, part ? pf : 0, part ? pn : lc->box_count,
            part ? merged_start(a->children, index) : 0, own_top, own_bottom, error);
      }
    }
  }
  return r;
}

/* Whether annotation `a` and the line's annotation `lj` (or one of its parts, where it is merged) are over the same
   bases. */
static bool same_bases(const Build * b, const Holder * h, const GLAYINLINE_LineAnnotation * lj, const RubyAnn * a) {
  size_t parts = lj->part_count ? lj->part_count : 1;
  for (size_t q = 0; q < parts; q++) {
    size_t index = lj->part_count ? lj->parts[q].annotation_index : lj->annotation_index;
    const RubyAnn * aj;
    if (index >= h->ruby_of_count || h->ruby_of[index] == SIZE_MAX) {
      continue;
    }
    aj = &b->ruby[h->ruby_of[index]];
    if (aj != a && aj->span_first == a->span_first && aj->span_end == a->span_end) {
      return true;
    }
  }
  return false;
}

/* The margin box of annotation `a`'s base's box along the line, over all its pieces: false where it has none here. */
static bool base_margin_box(const RubyLine * o, const RubyAnn * a, double * lo, double * hi) {
  const Build * b = o->b;
  const GLAYINLINE_Line * l = o->l;
  bool found = false;
  for (size_t k = 0; k < l->box_count; k++) {
    const GLAYINLINE_BoxPiece * pc = &l->boxes[k];
    if ((a->base_elem != SIZE_MAX && (pc->box + 1 == b->elems[a->base_elem].tree || pc->box + 1 == b->elems[a->base_elem].tree2)) ||
        (a->base_anon != SIZE_MAX && (pc->box + 1 == b->anon[a->base_anon].tree || pc->box + 1 == b->anon[a->base_anon].tree2))) {
      double rl = pc->pos, rh = o->vert ? pc->pos + pc->size : column_cut(l, rl, pc->pos + pc->size);
      *lo = !found || rl < *lo ? rl : *lo;
      *hi = !found || rh > *hi ? rh : *hi;
      found = true;
    }
  }
  return found;
}

/* Whether the line's annotation `lj`, over the same bases as `a`, stands in a wider column than `a`'s: `a` is a nested
   ruby's, and `lj` the ruby's around it, whose base has margins, borders or padding about the nested one that the nested
   column keeps out of (CSS Ruby 1, 3.1.1). */
static bool outer_column(const RubyLine * o, const Holder * h, const GLAYINLINE_LineAnnotation * lj, const RubyAnn * a) {
  size_t index = lj->part_count ? lj->parts[0].annotation_index : lj->annotation_index;
  double lo = 0, hi = 0, jl = 0, jh = 0;
  return index < h->ruby_of_count && h->ruby_of[index] != SIZE_MAX && base_margin_box(o, a, &lo, &hi) &&
         base_margin_box(o, &o->b->ruby[h->ruby_of[index]], &jl, &jh) && (jl < lo - 1.0 / 64 || jh > hi + 1.0 / 64);
}

/* Annotation `a`'s fragments on the line: its text in `box` of the line's annotation `la` (all of it, or its part of a
   merged one, `part`, whose pieces are `pf` to `pf + pn` of `la`'s), its annotation box over its bases' column, the boxes
   and atomic inlines in it, and its container. */
static GLAY_Result ann_on_line(RubyLine * o, const Holder * h, const GLAYINLINE_LineAnnotation * la, const GLAYINLINE_Rect * box,
    const RubyAnn * a, bool part, size_t pf, size_t pn, size_t toff, GLAY_Error * error) {
  Build * b = o->b;
  const GLAYINLINE_Line * l = o->l;
  double lo, hi, top, bottom, own_top, own_bottom, text_lo, text_hi;
  GLAY_Result r = GLAY_OK;
  ann_rect(o, box, &lo, &hi, &top, &bottom);
  text_lo = lo;
  text_hi = hi;
  /* An inter-character annotation is a column of its own beside its base (CSS Ruby 1, 4.1.1: not "part of the same
     column as the base"): its box is the one layout-inline gives it. */
  for (size_t k = 0; !(la->vertical && !o->vert) && k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    /* (Not the block overflow ellipsis, which goes between a divided base's pieces and is no base's.) */
    if (run->span >= a->span_first && run->span < a->span_end && !run->hanging && !b->info[run->span].mark) {
      /* (Its bases' runs without the inter-character columns spliced in after them: "An interlinear level on the same
         base is placed over the base without the columns", layout-inline.) */
      double rl = run->pos, rh = o->vert ? run->pos + run->advance : column_cut(l, rl, run->pos + run->advance);
      lo = rl < lo ? rl : lo;
      hi = rh > hi ? rh : hi;
    }
  }
  /* Its base's box, whose margin box its column holds (CSS Ruby 1, 3.1.1): the box's piece reaches over its edges. */
  {
    double rl = 0, rh = 0;
    if (!(la->vertical && !o->vert) && base_margin_box(o, a, &rl, &rh)) {
      lo = rl < lo ? rl : lo;
      hi = rh > hi ? rh : hi;
    }
  }
  /* And the other annotations of the same bases: an annotation of another level that hangs past the runs widens the
     column this one spans too. */
  for (size_t j = 0; j < l->annotation_count; j++) {
    const GLAYINLINE_LineAnnotation * lj = &l->annotations[j];
    if (lj == la || (la->vertical && !o->vert) || (lj->vertical && !o->vert) || lj->kind != GLAYINLINE_ANNOTATION_RUBY ||
        !same_bases(b, h, lj, a) || outer_column(o, h, lj, a)) {
      continue;
    }
    for (size_t q = 0; q < (lj->part_count ? lj->part_count : 1); q++) {
      double jl, jh, jt, jb;
      if (lj->part_count) {
        const RubyAnn * aj = lj->parts[q].annotation_index < h->ruby_of_count &&
                                     h->ruby_of[lj->parts[q].annotation_index] != SIZE_MAX
                                 ? &b->ruby[h->ruby_of[lj->parts[q].annotation_index]]
                                 : NULL;
        if (!aj || aj->span_first != a->span_first || aj->span_end != a->span_end) {
          continue;
        }
      }
      ann_rect(o, lj->part_count ? &lj->parts[q].box : &lj->box, &jl, &jh, &jt, &jb);
      lo = jl < lo ? jl : lo;
      hi = jh > hi ? jh : hi;
    }
  }
  /* Its own content area across its text: across the line, or along it for an inter-character annotation, whose
     column the annotations of the rubies nested in it widen beside their bases (ann_axes()). A merged annotation's track
     is grown by every part's nested ones, which every part's own area is within. */
  own_top = ann_across(o, la) ? lo : top;
  own_bottom = ann_across(o, la) ? hi : bottom;
  ann_own(o, la, &own_top, &own_bottom);
  if (a->box) {
    /* (A part of a merged annotation is as long as its text in the track, which is not its own base's column.) */
    double flo = part ? text_lo : lo, fhi = part ? text_hi : hi;
    double alo = ann_across(o, la) ? top : flo, ahi = ann_across(o, la) ? bottom : fhi;
    r = own_along(o, la, a, part, pf, pn, &alo, &ahi, error);
    if (r == GLAY_OK) {
      /* Across its text its border box: its track (its margin box) less its block-axis margins. */
      AnnEdges e;
      memset(&e, 0, sizeof e);
      if (a->box_count && a->boxes[0].kind == ANN_BOX_OWN) {
        r = placed_edges(o, la, a->boxes[0].style, &e, error);
      }
      if (r == GLAY_OK) {
        double atop = part && ann_across(o, la) ? text_lo : own_top + e.mbs;
        double abottom = part && ann_across(o, la) ? text_hi : own_bottom - e.mbe;
        const GLAYINLINE_BoxPiece * pc = ann_piece(la, pf, pn, 0);
        /* (An inter-character annotation is laid out "exactly like inline blocks" (CSS Ruby 1): its box is its column,
           as wide as the widest of what it holds.) */
        if (a->box_count && a->boxes[0].kind == ANN_BOX_OWN && pc && !ann_across(o, la)) {
          /* Across its text it is as an inline box is: its content area about its own baseline, with its border and
             padding, wherever its vertical-align puts it in its track and whatever content taller than it grows the
             track by. */
          double blo, bhi;
          piece_axes(o, la, pc, &blo, &bhi, &atop, &abottom);
          atop -= e.before;
          abottom += e.after;
        }
        r = ann_frag(o, la, a->box, alo, ahi, atop, abottom, error);
      }
    }
  }
  if (r == GLAY_OK) {
    r = ann_content_on_line(o, la, a, pf, pn, error);
  }
  if (r == GLAY_OK && a->container) {
    if (la->vertical && !o->vert) {
      /* "The ruby annotation container box of an inter-character annotation is sized and placed so that its content
         box coincides exactly with that of the ruby base container box" (CSS Ruby 1, "Inter-character Ruby Layout"):
         along the line its bases and their columns, across it their content area. */
      inter_character_container(o, a, &lo, &hi, &top, &bottom);
    }
    r = container_add(o, a->container, lo, hi, top, bottom, error);
  }
  if (r == GLAY_OK) {
    r = nested_on_line(o, la, a, part ? pf : 0, part ? pn : la->box_count, toff, own_top, own_bottom, error);
  }
  return r;
}

static void column_enter(Build * b, const RubyAnn * a);

/* The fragments of the ruby annotation boxes and annotation container boxes on line `v` (CSS Ruby 1, 3.1): an
   annotation box spans its column, the extent along the line of its bases' runs there (which hold the room its text
   takes past them, layout-inline's reservation) and of its text, and across the line its text's content area; an
   annotation container box holds its annotations' boxes, and the rubies nested in them ("an annotation container
   contains the base and annotation containers of descendant ruby containers", CSS Ruby 1, "Block-axis Interlinear
   Layout"). */
static GLAY_Result ruby_on_line(Build * b, const Holder * h, const LineView * v, double content_px, GLAY_FragmentBuilder * lb,
    GLAY_Error * error) {
  const GLAYINLINE_Line * l = v->line;
  RubyLine o;
  GLAY_Result r = GLAY_OK;
  if (!b->ruby_count || !h->ruby_of || v->phantom) {
    return GLAY_OK;
  }
  memset(&o, 0, sizeof o);
  o.b = b;
  o.l = l;
  o.vert = vertical_flow(b->flow);
  o.left = gmark_css_flow_block_side(b->flow, false) == GMARK_CSS_SIDE_LEFT;
  o.origin = o.vert ? 0 : l->box.y;
  o.content_px = content_px;
  o.lb = lb;
  for (size_t i = 0; i < l->annotation_count && r == GLAY_OK; i++) {
    const GLAYINLINE_LineAnnotation * la = &l->annotations[i];
    if (la->vertical && !o.vert && la->annotation_index < h->ruby_of_count && h->ruby_of[la->annotation_index] != SIZE_MAX) {
      column_enter(b, &b->ruby[h->ruby_of[la->annotation_index]]);
    }
    /* A merged annotation (CSS Ruby 1, 4.2, `ruby-merge: merge`, or `auto` where layout-inline merged) is its
       siblings' text set in one track: each sibling's annotation box is its part of the track, along the line where
       its text is and across it the track's thickness, and its container spans all of them (layout-inline's
       GLAYINLINE_LineAnnotation::parts). */
    size_t parts = la->part_count ? la->part_count : 1;
    if (la->kind != GLAYINLINE_ANNOTATION_RUBY) {
      continue;
    }
    for (size_t q = 0; q < parts && r == GLAY_OK; q++) {
      size_t index = la->part_count ? la->parts[q].annotation_index : la->annotation_index;
      const GLAYINLINE_Rect * box = la->part_count ? &la->parts[q].box : &la->box;
      if (index >= h->ruby_of_count || h->ruby_of[index] == SIZE_MAX) {
        continue;
      }
      r = ann_on_line(&o, h, la, box, &b->ruby[h->ruby_of[index]], la->part_count != 0,
          la->part_count ? la->parts[q].box_first : 0, la->part_count ? la->parts[q].box_count : la->box_count,
          la->part_count ? merged_start(b->ruby, h->ruby_of[index]) : 0, error);
    }
  }
  for (size_t c = 0; c < o.cn && r == GLAY_OK; c++) {
    r = frag_of(b, o.cs[c].box, o.cs[c].lo, o.cs[c].hi, o.cs[c].top, o.cs[c].bottom, o.origin, content_px, lb, error);
  }
  b->a->free_fn(b->a->ctx, o.cs);
  return r;
}

/* ---- atomic inlines ---- */

/* An atomic inline laid out, in its block container's flow (horizontal: inline-axis margins are left and right by its
   direction, block-axis ones top and bottom), px: its physical left margin, its border box's height, its margin box's
   width and height, and its baseline as a distance below the top of its margin box. */
typedef struct AtomBox {
  double left_margin, top_margin;
  double border_height;
  double width, height; /* the margin box: either may be negative (negative margins) */
  double ascent;
  /* Its baseline set in the line's axis (CSS Inline 3, 3.3; CSS Align 3, 9.1): none, which A.3 synthesizes from its
     margin box (`ascent` is then its block-end margin edge's); one generated from a line box, `ascent` its baseline of
     the kind layout exports (export_axis()) and `source` the style of that line's root inline box, from whose face the
     others are found; or one whose baselines are all at `ascent` (a scroll container's block-end margin edge, a
     replaced element's own baseline). */
  enum { ATOM_SET_NONE, ATOM_SET_LINE, ATOM_SET_FLAT } set;
  const GMARK_CSS_Computed_Style * source;
} AtomBox;

/* An atomic inline's margins, px, as their sides are called in `b->flow`: its own block container's, or an
   inter-character annotation's column (Build::block_flow). */
typedef struct AtomMargins {
  double start, end, before, after;
} AtomMargins;

static AtomMargins atom_margins(const Build * b, const GLAY_InlineAtom * at) {
  AtomMargins m = {glay_unit_to_px(at->margin_inline_start), glay_unit_to_px(at->margin_inline_end),
      glay_unit_to_px(at->margin_block_start), glay_unit_to_px(at->margin_block_end)};
  if (b->block_flow) {
    /* (The column's inline start and end are only ever summed, so they are its top and bottom whatever its direction.) */
    bool left_is_end = far_start(b->block_flow);
    double left = left_is_end ? m.end : m.start, right = left_is_end ? m.start : m.end;
    AtomMargins c = {m.before, m.after, right, left};
    return c;
  }
  return m;
}

static void atom_box(const Build * b, const GLAY_InlineAtom * at, AtomBox * out) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  const GMARK_CSS_Flow * own = glay_fragment_flow(at->fragment);
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_Baselines bl = glay_fragment_baselines(at->fragment);
  GLAY_BaselineSource bs = glay__fragment_baseline_source(at->fragment);
  const GMARK_CSS_Computed_Style * source = NULL;
  const GLAY_InlineEnv * env = b->env;
  AtomMargins m = atom_margins(b, at);
  double ms = m.start, me = m.end;
  double baseline;
  /* A scroll container as its block mode laid it out (CSS Overflow 3, 3): not one whose overflow went to the viewport. */
  const GLAY_FragmentScroll * sc = glay_fragment_scroll(at->fragment);
  /* A fieldset's overflow is its anonymous content box's (HTML, 15.3.13): its baselines are its content's. */
  bool has = false, scroll = sc && sc->scroll_container && !glay__box_fieldset(at->box);
  out->left_margin = far_start(b->flow) ? me : ms;
  out->top_margin = m.before;
  out->border_height = glay_unit_to_px(size.block_size);
  out->width = ms + glay_unit_to_px(size.inline_size) + me;
  out->height = out->top_margin + out->border_height + m.after;
  /* CSS Align 3, 9.1: an inline-block's alignment baseline is its last baseline (`baseline-source: auto`), or the
     first or last as `baseline-source` names; its baselines are its content's, its first and last line boxes' or
     in-flow block children's that have them. For legacy reasons, under `auto` a scroll container's last baseline is
     its block-end margin edge (CSS 2 §10.8.1: an inline-block whose overflow is not visible). A box with no baseline in
     the line's axis, an orthogonal one among them (CSS Writing Modes 4, 4.3), has one synthesized from its margin box:
     the alphabetic baseline is its line-under edge, the bottom of its margin box (CSS Inline 3, 4.1). */
  baseline = 0;
  if (gmark_css_flow_axis(own, true) == gmark_css_flow_axis(b->flow, true)) {
    const GMARK_CSS_Value * src = get(s, env->p.baseline_source);
    /* `auto` takes the first baseline set of an `inline-flex` or `inline-grid` (CSS Flexbox 1, 8.5; CSS Grid 2,
       #grid-baselines; CSS Inline 3, `baseline-source`). */
    bool flex = glay_box_mode(at->box) == &env->atomic_flex_mode || glay_box_mode(at->box) == &env->atomic_grid_mode;
    if (glay__is_keyword(src, "first") || (flex && !glay__is_keyword(src, "last"))) {
      has = bl.has_first;
      baseline = glay_unit_to_px(bl.first);
      source = bs.first;
    }
    else if (glay__is_keyword(src, "last") || !scroll) {
      has = bl.has_last;
      baseline = glay_unit_to_px(bl.last);
      source = bs.last;
    }
    else {
      /* The scroll container's legacy last baseline set: every baseline at its block-end margin edge. */
      out->set = ATOM_SET_FLAT;
      out->source = NULL;
      out->ascent = out->height;
      return;
    }
  }
  out->set = !has ? ATOM_SET_NONE : source ? ATOM_SET_LINE : ATOM_SET_FLAT;
  out->source = source;
  if (!has) {
    out->ascent = out->height;
    return;
  }
  if (scroll) {
    /* CSS Align 3, 9.1: a baseline beyond a scroll container's border box is taken as at its edge. */
    baseline = baseline < 0 ? 0 : baseline > out->border_height ? out->border_height : baseline;
  }
  /* Its baselines are block offsets in its own flow, from its own block-start edge: in a column whose block start is
     the other side (a vertical-lr box in vertical-rl text), from the far edge. */
  if (gmark_css_flow_block_side(own, false) != gmark_css_flow_block_side(b->flow, false)) {
    baseline = out->border_height - baseline;
  }
  out->ascent = out->top_margin + baseline;
}

GLAY_Result glay__inline_marker_offset(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * item, GLAY_BaselineSource at,
    GLAY_BaselineSource marker, double * out, bool * clamped, GLAY_Error * error) {
  GMARK_CSS_Flow f = gmark_css_computed_flow(item);
  GLAYINLINE_DominantBaseline k = resolved_kind(dominant_of(env, item), &f);
  const GMARK_CSS_Computed_Style * src[2] = {at.first, marker.first};
  double e[2] = {0, 0};
  *out = 0;
  for (int i = 0; i < 2; i++) {
    GMARK_CSS_Flow sf;
    GLAYINLINE_DominantBaseline kept;
    GLAYINLINE_TextStyle ts;
    double hw = 0, hk = 0;
    GLAY_Result r;
    if (!src[i]) {
      continue;
    }
    sf = gmark_css_computed_flow(src[i]);
    kept = resolved_kind(GLAYINLINE_DOMINANT_BASELINE_AUTO, &sf);
    if (k == kept) {
      continue;
    }
    if ((r = text_style(env, src[i], &ts, clamped, error)) != GLAY_OK ||
        (r = baseline_height(env->a, &ts, inline_writing_mode(&sf), text_orientation_of(&sf), k, &hw, error)) != GLAY_OK ||
        (r = baseline_height(env->a, &ts, inline_writing_mode(&sf), text_orientation_of(&sf), kept, &hk, error)) != GLAY_OK) {
      return r;
    }
    /* Toward the line-over side, which is the block start but in vertical-lr. */
    e[i] = (over_at_block_start(&f) ? -1 : 1) * (hw - hk);
  }
  *out = e[0] - e[1];
  return GLAY_OK;
}

/* Object `ob`'s extent about its baseline, `ascent` above it and `descent` below, either of which may be negative: an
   extent that starts or ends on the wrong side of the baseline (an atomic inline's baseline outside its margin box, or
   an inline box's or a marker's line box contribution where its line height is below its content area's, CSS 2
   §10.8.1). layout-inline takes neither below zero, so the object is taken at the edge that is on the baseline's other side, and its shift
   moves it back by what that changed: the extent is where it was. Only where the baseline is what aligns it, by its
   alignment and a length shift (sub, super and percentages are lengths by now, shift_to()); the other alignments
   (text-top, text-bottom, middle, and the line box's top, center and bottom) place the extent whatever its baseline is.
   `*own_shift` is set when it is moved. */
static void object_extent(bool * own_shift, double ascent, double descent, GLAYINLINE_InlineObject * ob) {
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
      *own_shift = true;
    }
  }
  ob->ascent = ascent > 0 ? ascent : 0;
  ob->descent = descent > 0 ? descent : 0;
}

/* The style of the box span `span` is in: its innermost inline box's, or the root inline box's. */
static const GMARK_CSS_Computed_Style * span_parent(const Build * b, size_t span) {
  size_t owner = b->info[span].owner;
  return owner != SIZE_MAX ? b->elems[owner].style : b->root_style;
}

/* The font size of the box span `span` is in, px. */
static double span_parent_size(const Build * b, size_t span) {
  size_t owner = b->info[span].owner;
  return owner != SIZE_MAX ? b->elems[owner].size : b->root_size;
}

/* The baseline an atomic inline in a box of style `ps` is aligned by under `vertical-align: baseline` (CSS Inline 3,
   4.2.2: its parent's dominant baseline, the box it is in or the block container's), resolved. */
static GLAYINLINE_DominantBaseline atom_parent_kind(const Build * b, const GMARK_CSS_Computed_Style * ps) {
  GMARK_CSS_Flow pf = gmark_css_computed_flow(ps);
  /* (An anonymous annotation box in a column is vertical-rl with no style of its own to say so.) */
  if (b->block_flow) {
    pf.writing_mode = b->flow->writing_mode;
  }
  return resolved_kind(dominant_of(b->env, ps), &pf);
}

/* An alignment that names a baseline as layout-inline's dominant baseline kind; AUTO for the others (`baseline`, the
   edges and `middle`). */
static GLAYINLINE_DominantBaseline alignment_kind(GLAYINLINE_Alignment a) {
  switch (a) {
  case GLAYINLINE_ALIGNMENT_ALPHABETIC:
    return GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC;
  case GLAYINLINE_ALIGNMENT_IDEOGRAPHIC:
    return GLAYINLINE_DOMINANT_BASELINE_IDEOGRAPHIC;
  case GLAYINLINE_ALIGNMENT_CENTRAL:
    return GLAYINLINE_DOMINANT_BASELINE_CENTRAL;
  case GLAYINLINE_ALIGNMENT_MATHEMATICAL:
    return GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL;
  case GLAYINLINE_ALIGNMENT_HANGING:
    return GLAYINLINE_DOMINANT_BASELINE_HANGING;
  default:
    return GLAYINLINE_DOMINANT_BASELINE_AUTO;
  }
}

/* An object in a box of style `ps` (in span style `ts`, its parent's) aligned by baseline kind `named` of its parent, not its
   parent's dominant kind `k` (AUTO: it is aligned by `k`): layout-inline aligns an object by the point its ascent is
   measured from on its parent's dominant baseline, so the alignment becomes `baseline`, raised by how far the parent's
   baseline of kind `named` is above its dominant one in the parent's first face, as layout-inline reads it
   (baseline_height()). The object's ascent is then the caller's to measure from its own baseline of kind `named`. A
   shift to the line box's edge takes no alignment. `*own_shift` is set when it is moved. */
static GLAY_Result named_to_shift(Build * b, const GMARK_CSS_Computed_Style * ps, bool * own_shift, const GLAYINLINE_TextStyle * ts,
    GLAYINLINE_DominantBaseline k, GLAYINLINE_DominantBaseline named, GLAYINLINE_InlineObject * ob, GLAY_Error * error) {
  GMARK_CSS_Flow pf = gmark_css_computed_flow(ps);
  double hn = 0, hk = 0;
  GLAY_Result r;
  if (named == GLAYINLINE_DOMINANT_BASELINE_AUTO) {
    return GLAY_OK;
  }
  if ((r = baseline_height(b->a, ts, inline_writing_mode(b->flow), text_orientation_of(&pf), named, &hn, error)) != GLAY_OK ||
      (r = baseline_height(b->a, ts, inline_writing_mode(b->flow), text_orientation_of(&pf), k, &hk, error)) != GLAY_OK) {
    return r;
  }
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  if (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_NONE || ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH) {
    ob->baseline_shift_value = (ob->baseline_shift == GLAYINLINE_BASELINE_SHIFT_LENGTH ? ob->baseline_shift_value : 0) + hn - hk;
    ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_LENGTH;
    *own_shift = true;
  }
  return GLAY_OK;
}

/* `wrap-before` or `wrap-after` of `s` (CSS Text 4, #wrap-before). */
static GLAYINLINE_WrapBreak wrap_break(const GMARK_CSS_Computed_Style * s, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = get(s, id);
  return glay__is_keyword(v, "avoid")        ? GLAYINLINE_WRAP_BREAK_AVOID
         : glay__is_keyword(v, "avoid-line") ? GLAYINLINE_WRAP_BREAK_AVOID_LINE
         : glay__is_keyword(v, "avoid-flex") ? GLAYINLINE_WRAP_BREAK_AVOID_FLEX
         : glay__is_keyword(v, "line")       ? GLAYINLINE_WRAP_BREAK_LINE
         : glay__is_keyword(v, "flex")       ? GLAYINLINE_WRAP_BREAK_FLEX
                                             : GLAYINLINE_WRAP_BREAK_AUTO;
}

/* The object atomic inline `at` is in its paragraph (or annotation), in span style `ts` (the style of the box it is in,
   `ps`, of font size `psize` px, already shifted as that box is): its advance, ascent and descent (none negative, as
   layout-inline takes them), its shift, and the letter spacing that carries an advance below zero. `*own_shift` is set
   when it is set off the baseline of the box it is in. */
static GLAY_Result atom_object(Build * b, const GLAY_InlineAtom * at, const GMARK_CSS_Computed_Style * ps, double psize,
    bool * own_shift, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(at->box);
  double advance, ascent = 0, descent = 0;
  AtomBox ab;
  Elem own;
  GLAY_Result r;
  memset(&own, 0, sizeof own);
  memset(&ab, 0, sizeof ab);
  /* An object's own leading is none: its line box contribution is its margin box (CSS 2 §10.8.1). */
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
  ts->line_height.value = 0;
  /* (A column's atomic inline laid out is its box, down and across the column, in a measure too.) */
  bool real = b->pass == 0 || (b->block_flow && b->env->columns && at->fragment);
  if (real) {
    atom_box(b, at, &ab);
    advance = ab.width;
  }
  else {
    advance = glay_unit_to_px(b->pass == 1 ? at->contribution.min_content : at->contribution.max_content);
  }
  if (!real && b->block_flow) {
    /* A contribution is its width, which in a column is across it; its length down it adds nothing to the line. */
    ascent = descent = advance / 2;
    advance = 0;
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
  /* (An anonymous replaced element's style is its pseudo-element's, whose own box's `wrap-before` and `wrap-after` are.) */
  if (!glay__box_replaced(at->box) || !glay__box_replaced(at->box)->anonymous) {
    ob->wrap_before = wrap_break(s, b->env->t.wrap_before);
    ob->wrap_after = wrap_break(s, b->env->t.wrap_after);
  }
  ob->user = (void *)at;
  ob->alignment = ts->alignment;
  ob->baseline_shift = ts->baseline_shift;
  ob->baseline_shift_value = ts->baseline_shift_value;
  /* Its own vertical-align, a percentage of its own line height (CSS Inline 3, 4.2). */
  own.style = s;
  if (glay__box_replaced(at->box) && glay__box_replaced(at->box)->anonymous) {
    /* An anonymous replaced element (an image among generated content, a marker image): its vertical-align is the initial
       value, baseline, whatever the pseudo-element's style it shares says. */
    memset(&own.shift, 0, sizeof own.shift);
    own.shift.align = GLAYINLINE_ALIGNMENT_BASELINE;
    own.shift.kind = GLAYINLINE_BASELINE_SHIFT_NONE;
  }
  else {
    read_shift(b->env, s, &own.shift);
  }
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
    shift_to(&own, psize, &ob->alignment, &ob->baseline_shift, &ob->baseline_shift_value, b->clamped);
    *own_shift = true;
  }
  if (real) {
    /* The baseline it is aligned by (CSS Inline 3, 4.2.2): its baseline of its parent's dominant kind on its parent's
       dominant baseline (`baseline`), or of the kind alignment-baseline names on its parent's of that kind. layout-inline
       aligns an object by the point its ascent is measured from, on its parent's dominant baseline, so the object is
       given that baseline of its own as that point, measured toward the line-over side (in a column the right, but the
       left in sideways-lr: over_right()), and a named alignment becomes `baseline` raised by how far its parent's
       baseline of that kind is above its dominant one (in the parent's first face, as layout-inline reads it:
       baseline_height()). A shift to the line box's edge takes no alignment. */
    GLAYINLINE_DominantBaseline k = atom_parent_kind(b, ps), named = alignment_kind(ob->alignment), want;
    double over = ab.ascent, under = ab.height - ab.ascent;
    if (named != GLAYINLINE_DOMINANT_BASELINE_AUTO && resolved_kind(named, b->flow) == k) {
      ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
      named = GLAYINLINE_DOMINANT_BASELINE_AUTO;
    }
    want = named != GLAYINLINE_DOMINANT_BASELINE_AUTO ? named : k;
    if (ab.set != ATOM_SET_NONE && !over_at_block_start(b->flow)) {
      /* Its block-start margin edge is on the line-under side (vertical-lr). */
      over = ab.height - ab.ascent;
      under = ab.ascent;
    }
    if (ab.set == ATOM_SET_NONE) {
      /* No baseline set in the line's axis (a replaced element, an orthogonal box, one with no line): synthesized from
         its margin box (Appendix A.3). */
      synthesized_baseline(want, ab.height, &over, &under);
    }
    else if (ab.set == ATOM_SET_LINE) {
      /* A set generated from a line box (CSS Align 3, 9.1): from the dominant baseline and the face of that line's root
         inline box (ab.source). layout exports its baseline of the kind its `auto` resolves to (export_axis()); the one
         wanted is as far from that as the face has it. */
      GMARK_CSS_Flow sf = gmark_css_computed_flow(ab.source);
      GLAYINLINE_DominantBaseline kept = resolved_kind(GLAYINLINE_DOMINANT_BASELINE_AUTO, &sf);
      if (want != kept) {
        GLAYINLINE_TextStyle sts;
        double hw = 0, hk = 0;
        if ((r = text_style(b->env, ab.source, &sts, b->clamped, error)) != GLAY_OK ||
            (r = baseline_height(b->a, &sts, inline_writing_mode(&sf), text_orientation_of(&sf), want, &hw, error)) != GLAY_OK ||
            (r = baseline_height(b->a, &sts, inline_writing_mode(&sf), text_orientation_of(&sf), kept, &hk, error)) != GLAY_OK) {
          return r;
        }
        over -= hw - hk;
        under += hw - hk;
      }
    }
    /* (ATOM_SET_FLAT: every baseline of its set is where `ascent` is.) */
    if ((r = named_to_shift(b, ps, own_shift, ts, k, named, ob, error)) != GLAY_OK) {
      return r;
    }
    ascent = over;
    descent = under;
  }
  /* A baseline above the margin box's top or below its bottom (negative margins): taken at an edge, the shift moving it
     back (object_extent()). */
  object_extent(own_shift, ascent, descent, ob);
  ts->inline_object = ob;
  return GLAY_OK;
}

/* The object an outside ::marker is in its list item's first line box (collect()): no advance, no part in line breaking,
   and the extent of the marker's own line box, which is its text's in its own style: its first face's ascent and
   descent with the half-leading of its used line height on each side (CSS 2 §10.8.1), on the baseline. A line height
   below the content area makes the extent start or end on the wrong side of the baseline (a negative descent):
   layout-inline takes the object at an edge, shifted back to where it is (object_extent()). A marker image (an
   anonymous replaced element in the marker, on its baseline with its bottom margin edge, CSS 2 §10.8.1) is in that
   line box too: its height raises the extent above the baseline to it. */
/* A leader() (CSS Generated Content 3, leaders) as layout-inline's leader object: it "takes part in the line's height"
   as the text of its box would, so its extent is its font's content area with the half-leading (CSS 2 §10.8.1), from
   the baseline its box's text stands on; its advance, one copy of its string, is leaders_shape()'s. */
static GLAY_Result leader_object(Build * b, size_t span, const GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GMARK_CSS_Computed_Style * s = b->info[span].style;
  const GLAY_FontEntry * fe = NULL;
  double size = ts->size, lh, asc, desc, half, kh = 0;
  GMARK_CSS_Flow sf;
  GLAY_Result r;
  if (ts->box_bounds) {
    /* In a `display: contents` element, whose text takes the bounds of the box it is in (CSS Display 3, 2.5). */
    size_t owner = b->info[span].owner;
    s = owner == SIZE_MAX ? b->root_style : b->elems[owner].style;
    read_size(env, s, &size, clamped);
  }
  if ((r = fonts_for(env, s, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return fail(error, GLAY_ERR_INTERNAL, "A leader whose font matches no face was generated", "font-family");
  }
  lh = used_line_height(env, s, fe, size, clamped);
  asc = glay__font_line(fe, size, env->dpr).ascent;
  desc = glay__font_line(fe, size, env->dpr).descent;
  half = glay__leading_over(lh - (asc + desc), env->dpr);
  sf = gmark_css_computed_flow(s);
  if ((r = baseline_height(env->a, ts, inline_writing_mode(b->flow), text_orientation_of(&sf), resolved_kind(dominant_of(env, s), &sf),
           &kh, error)) != GLAY_OK) {
    return r;
  }
  memset(ob, 0, sizeof *ob);
  ob->leader = true;
  ob->alignment = ts->alignment;
  ob->baseline_shift = ts->baseline_shift;
  ob->baseline_shift_value = ts->baseline_shift_value;
  object_extent(&b->info[span].own_shift, asc + half - kh, lh - asc - half + kh, ob);
  return GLAY_OK;
}

static GLAY_Result marker_object(Build * b, size_t span, GLAYINLINE_TextStyle * ts, GLAYINLINE_InlineObject * ob,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(b->info[span].marker);
  const GLAY_FontEntry * f = NULL;
  double size = 0, lh, asc, desc, half, ascent, descent, image = 0;
  GLAY_Result r;
  for (const GLAY_Box * k = glay__inflow_first(b->info[span].marker); k; k = glay__inflow_next(k)) {
    if (glay__box_replaced(k)) {
      /* Its size does not depend on the marker's (an anonymous replaced element is sized by the default sizing
         algorithm alone, glay__replaced_size()), so no containing block size is given. */
      GLAY_ReplacedSpace sp;
      GLAY_LogicalSize used;
      memset(&sp, 0, sizeof sp);
      sp.cb_flow = gmark_css_computed_flow(s);
      if ((r = glay__replaced_size(b->env->flow, k, &sp, &used, b->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (glay_unit_to_px(used.block_size) > image) {
        image = glay_unit_to_px(used.block_size);
      }
    }
  }
  if ((r = fonts_for(b->env, s, &f, error)) != GLAY_OK) {
    return r;
  }
  if (!f) {
    return fail(error, GLAY_ERR_INTERNAL, "A list marker whose font matches no face was generated", "font-family");
  }
  read_size(b->env, s, &size, b->clamped);
  lh = used_line_height(b->env, s, f, size, b->clamped);
  asc = glay__font_line(f, size, b->env->dpr).ascent;
  desc = glay__font_line(f, size, b->env->dpr).descent;
  half = glay__leading_over(lh - (asc + desc), b->env->dpr);
  {
    /* The object is aligned by its parent's dominant baseline (CSS Inline 3, 4.2.2), which layout-inline puts on the
       line's: the extent is measured from the marker's baseline of that kind, `kh` above its alphabetic one in its first
       face as layout-inline reads the face (baseline_height(): the central baseline of a column of mixed or upright
       text is halfway between the face's ideographic baselines where it has them, Appendix A.2). An image in it is
       aligned by its own baseline of that kind, synthesized from its box (Appendix A.3): its bottom on the alphabetic
       one, its middle on the central one. */
    GLAYINLINE_DominantBaseline k = atom_parent_kind(b, span_parent(b, span));
    GMARK_CSS_Flow mf = gmark_css_computed_flow(s);
    GLAYINLINE_TextStyle own; /* the marker's text in its own style and size, which its extent is (`ts` is its span's) */
    double kh = 0, io = 0, iu = 0;
    if ((r = text_style(b->env, s, &own, b->clamped, error)) != GLAY_OK ||
        (r = baseline_height(b->a, &own, inline_writing_mode(b->flow), text_orientation_of(&mf), k, &kh, error)) != GLAY_OK) {
      return r;
    }
    ascent = asc + half - kh;
    descent = lh - asc - half + kh;
    if (image > 0) {
      /* (The line box of the two is their union: an image on the alphabetic baseline reaches it from above, whatever
         a line height below the content area leaves of the text's.) */
      synthesized_baseline(k, image, &io, &iu);
      ascent = io > ascent ? io : ascent;
      descent = iu > descent ? iu : descent;
    }
  }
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
  object_extent(&b->info[span].own_shift, ascent, descent, ob);
  ts->inline_object = ob;
  return GLAY_OK;
}

/* Add the fragment of atomic inline `at`, whose object `ob` is run `run` of line `l` (or of an annotation on it), to
   `line_builder`, where layout-inline put it. */
static GLAY_Result atom_place(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  GLAY_LogicalOffset where;
  AtomBox ab;
  double left, right, top;
  if (!ob || !run->glyph_count) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline without its object", "layout-inline");
  }
  atom_box(b, at, &ab);
  /* Its glyph's position along the line is its margin box's left (or top) edge (layout-inline's object is the margin
     box; not the run's, before which a spread ruby base can put room), and the object's top is its pen position less the
     ascent it was given. In a column the pen is across the column at the point layout-inline
     aligned it at, shifts and the box it is in included (GLAYINLINE_PlacedGlyph::pen_x), its ascent toward the line-over
     side (over_right()), and its block position is measured from the line's block-start edge. */
  left = (vertical_flow(b->flow) ? run->glyphs[0].y : run->glyphs[0].x) + ab.left_margin;
  right = left + glay_unit_to_px(size.inline_size);
  if (vertical_flow(b->flow)) {
    double pen = run->glyphs[0].pen_x;
    double lo = over_right(b->flow) ? pen + ob->ascent - ab.height : pen - ob->ascent; /* its margin box's left */
    top = gmark_css_flow_block_side(b->flow, false) == GMARK_CSS_SIDE_LEFT ? lo - l->box.x
                                                                           : l->box.x + l->box.width - (lo + ab.height);
    top += ab.top_margin;
  }
  else {
    top = run->glyphs[0].pen_y - ob->ascent + ab.top_margin - l->box.y;
  }
  /* In an initial letter's own paragraph, its line is where the letter's content is in its fragment (letter_content()). */
  left += b->frag_dx;
  right += b->frag_dx;
  top += b->frag_dy;
  if (!glay_unit_from_measure(far_start(b->flow) ? content_px - right : left, &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top, &where.block_offset, b->clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      atom_used(b, at, line_builder);
    }
    return r;
  }
}

/* atom_place() for an atomic inline in an inter-character annotation, a vertical-rl column across row `l`: its run
   starts at its margin box's top, and its pen is across the column at the point it is aligned at, its ascent toward the
   right. `b->flow` is the row's. */
static GLAY_Result atom_place_column(Build * b, const GLAY_InlineAtom * at, const GLAYINLINE_InlineObject * ob,
    const GLAYINLINE_Line * l, const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder,
    GLAY_Error * error) {
  GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
  AtomMargins m = atom_margins(b, at); /* the row's: its block start is the top */
  GLAY_LogicalOffset where;
  double left, right, top, width, margin_left, margin_right;
  if (!ob || !run->glyph_count) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline without its object", "layout-inline");
  }
  margin_left = far_start(b->flow) ? m.end : m.start;
  margin_right = far_start(b->flow) ? m.start : m.end;
  width = glay_unit_to_px(size.inline_size);
  left = run->glyphs[0].pen_x + ob->ascent - (margin_left + width + margin_right) + margin_left + b->frag_dx;
  right = left + width;
  top = run->glyphs[0].y + m.before - l->box.y + b->frag_dy;
  if (!glay_unit_from_measure(far_start(b->flow) ? content_px - right : left, &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top, &where.block_offset, b->clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an atomic inline at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      atom_used(b, at, line_builder);
    }
    return r;
  }
}

/* Add the fragment of the atomic inline whose object run `run` is to `line_builder`, where layout-inline put it. */
static GLAY_Result atom_on_line(Build * b, const GLAYINLINE_TextSpan * spans, const GLAYINLINE_Line * l,
    const GLAYINLINE_LineRun * run, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  return atom_place(b, &b->atoms[b->info[run->span].atom], spans[run->span].style.inline_object, l, run, content_px, line_builder,
      error);
}

/* The ::first-lines on an inline formatting context's first line: those box generation kept of the boxes whose first
   formatted line it is (CSS Pseudo 4, 2.3), up the chain glay__inline_first_line_child() walks down from the outermost,
   `top`. They nest inside the innermost block, `inner` (the formatting context's box or the block it is anonymous in):
   "the same order as their originating elements", the line's contents "within the innermost". `style` is the nearest's;
   `decorates`, whether any of them decorates. */
typedef struct FirstLine {
  const GMARK_CSS_Computed_Style * style; /* NULL: none */
  const GLAY_Box * inner, * top;
  bool decorates;
} FirstLine;

static void first_line_of(const GLAY_InlineEnv * env, const GLAY_Box * x, FirstLine * out) {
  memset(out, 0, sizeof *out);
  for (const GLAY_Box * a = x; a;) {
    const GLAY_Box * parent = glay_box_parent(a);
    const GMARK_CSS_Computed_Style * f = glay_box_anonymous(a) ? NULL : glay__inline_first_line_get(env, a);
    if (!out->inner && !glay_box_anonymous(a)) {
      out->inner = a;
    }
    if (f) {
      out->style = out->style ? out->style : f;
      out->top = a;
      out->decorates = out->decorates || glay__inline_decorates(env, f);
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
   containing block's `text-box-edge`. */
typedef struct Trim {
  bool start, end;
  GLAYINLINE_TextEdge over, under;
} Trim;

static void trims_of(const GLAY_InlineEnv * env, const GLAY_Box * x, Trim * out) {
  memset(out, 0, sizeof *out);
  for (int side = 0; side < 2; side++) {
    for (const GLAY_Box * a = x; a;) {
      const GLAY_Box * parent = glay_box_parent(a);
      if (!glay_box_anonymous(a)) {
        const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(a);
        bool start, end;
        read_trim(env, s, &start, &end);
        if (side == 0 ? start : end) {
          *(side == 0 ? &out->start : &out->end) = true;
          break;
        }
        if (!block_edge_zero(env, s, side == 0)) {
          break;
        }
      }
      if (!parent || (side == 0 ? glay__inline_first_line_child(env, parent) : glay__inline_last_line_child(env, parent)) != a) {
        break;
      }
      a = parent;
    }
  }
  if (out->start || out->end) {
    read_edge(env, (const GMARK_CSS_Computed_Style *)glay_box_style(x), &out->over, &out->under);
  }
}

/* A paragraph made from a block container's inline formatting context: what was collected from its boxes, and the
   layout-inline paragraph made from that. */
typedef struct Para {
  Build b;
  Holder * h;
  GLAYINLINE_ParagraphOptions po;
  WhiteSpace ws;
  /* CSS Text 5 `text-fit` (fit_lines()): each line's factor and, where it is not 1, the line laid again at it (one line,
     its holder's). NULL: no line is scaled. */
  double * factor;
  Holder ** fit;
  size_t fit_count;
  /* The flow it was laid out in (lay_paragraphs()): from `start_byte` to `end_byte` (0: its end), its first line the
     block's line `line_base`, from `top`; `after_break`: the line before that one ended at a forced break. */
  size_t start_byte, end_byte, line_base;
  bool after_break;
  double top;
  /* Of the lines the calls it continues placed, how many ended at hyphenation points, one after another, up to its first
     (GLAYINLINE_FlowOptions::hyphenated_lines_before: where `hyphenate-limit-lines` counts from). */
  size_t hyph_before;
  /* CSS Overflow 4 `block-ellipsis` (ellipsis_make()): its lines from `tail_after` on are what the block overflow
     ellipsis displaced and the rest, after the ellipsis's line, all visually suppressed. SIZE_MAX: none. And the line
     the ellipsis is on (SIZE_MAX: none), with its block size as it was laid without it (Emit::top_pre). */
  size_t tail_after;
  size_t ellipsis_line;
  double ellipsis_pre;
} Para;

static Holder * holder_new(const GLAY_Allocator * a) {
  Holder * h = (Holder *)a->calloc_fn(a->ctx, 1, sizeof *h);
  if (h) {
    gcu_atomic_size_init(&h->refs, 1);
    h->a = a;
    h->store.a = a;
  }
  return h;
}

/* The character grid `initial-letter-wrap: grid` lands the exclusion's end edge on, "a multiple of (1ic +
   letter-spacing) as computed on the containing block" (CSS Inline 3), into `L->wrap`, and where `justify-self` puts the
   letter box in what that adds to it ("The 'justify-self' property can then be used to align the initial letter box
   within the exclusion area"). 1ic is U+6C34's advance in the block's fonts, 1em where none says it (CSS Values 4). A
   grid of no size adds nothing. */
static GLAY_Result letter_grid(Build * b, const GMARK_CSS_Computed_Style * s, Letter * L, bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GMARK_CSS_Computed_Style * cs = box_style(b->root_box);
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs), own = gmark_css_computed_flow(s);
  const GLAY_FontEntry * fe = NULL;
  double size = 0, em = 1, spacing = 0, found_em = 0;
  bool found = false, stretch = false;
  GLAY_AlignPosition position;
  GLAY_AlignSafety safety;
  GLAY_Result r;
  if (L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_GRID) {
    return GLAY_OK;
  }
  read_size(env, cs, &size, clamped);
  if ((r = fonts_for(env, cs, &fe, error)) != GLAY_OK ||
      (r = glay__font_advance(fe, 0x6C34,
           (cf.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || cf.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
               cf.text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS,
           env->a, &found, &found_em, error)) != GLAY_OK) {
    return r;
  }
  if (found) {
    em = found_em;
  }
  read_spacing(env, cs, env->p.letter_spacing, size, &spacing, clamped);
  L->wrap.grid = em * size + spacing;
  if (!(L->wrap.grid > 0)) {
    L->wrap.wrap = GLAYINLINE_INITIAL_LETTER_WRAP_NONE;
  }
  glay__justify_self(env->flow, s, cs, &cf, &own, &position, &safety, &stretch);
  L->justify = position == GLAY_ALIGN_CENTER ? 0.5 : position == GLAY_ALIGN_END ? 1 : 0;
  return GLAY_OK;
}

/* How far along the line, in its logical coordinates, the letter box of a grid letter is moved from the line-left end of
   the room its line gives it, its margin box's width grown to the grid: by `justify-self` from its start. */
static double letter_justify(const GMARK_CSS_Flow * flow, const Letter * L) {
  double free = L->advance - (L->wrap.margin_start + L->text_width + L->wrap.margin_end);
  if (L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_GRID || !(free > 0)) {
    return 0;
  }
  return free * L->justify - (far_start(flow) ? free : 0);
}

/* What an initial letter in block container `root_box` is set against (CSS Inline 3, 7.2 and 7.3), its root inline box
   being in style `cs` at `root_size` on the first line (its own, or the ::first-line's). The
   letter's over and under alignment points "are matched to corresponding over and under points of the root inline box"
   (7.3, Alignment of Initial Letters), whose fragment on the first line is the ::first-line's where one styles it (CSS
   Pseudo 4, 2.4: "Setting line-height on ::first-line inherits to the fragment of the root inline box that wraps the
   contents of the first line"): the first baseline and the alignment points are that fragment's. The lines it spans are paced
   by "the 'line-height' of the containing block" (Font Sizing of Initial Letters), the block's own, which the
   ::first-line does not change, and it is shifted by "(sink - 1) x 'line-height' of containing block" below the first
   baseline (Block-axis Positioning). Lengths px, the baseline below the top of the first line box. */
typedef struct LetterFrame {
  double pitch;          /* above zero */
  double first_baseline; /* not negative */
  /* The writing mode and the body's and letter's dominant baselines layout-inline measures the points in (its
     glayinline_initial_letter_*_framed()). */
  GLAYINLINE_InitialLetterFrame frame;
} LetterFrame;

static GLAY_Result letter_frame(GLAY_InlineEnv * env, const GLAY_Box * root_box, const GMARK_CSS_Computed_Style * cs,
    const GLAYINLINE_TextStyle * body, const GMARK_CSS_Computed_Style * letter, double root_size, LetterFrame * out,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * own = box_style(root_box);
  const GLAY_FontEntry * rf = NULL, * of;
  double own_size = root_size, first_pitch, kh = 0;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(cs), lflow = gmark_css_computed_flow(letter);
  GLAY_Result r;
  if ((r = fonts_for(env, cs, &rf, error)) != GLAY_OK) {
    return r;
  }
  if (!rf) {
    return fail(error, GLAY_ERR_INTERNAL, "A block container whose font matches no face was laid out", "font-family");
  }
  of = rf;
  /* The block's writing mode and text orientation, and the dominant baselines of the body's paragraph and the letter's
     own (CSS Inline 3, 4.1): layout-inline measures each alignment point from its paragraph's dominant baseline, and
     the baselines given and returned are those. */
  memset(&out->frame, 0, sizeof out->frame);
  out->frame.writing_mode = inline_writing_mode(&flow);
  out->frame.text_orientation = text_orientation_of(&flow);
  out->frame.body_baseline = resolved_kind(dominant_of(env, cs), &flow);
  out->frame.letter_baseline = resolved_kind(dominant_of(env, letter), &lflow);
  first_pitch = used_line_height(env, cs, rf, root_size, clamped);
  if (own && own != cs) {
    if ((r = fonts_for(env, own, &of, error)) != GLAY_OK) {
      return r;
    }
    if (!of) {
      return fail(error, GLAY_ERR_INTERNAL, "A block container whose font matches no face was laid out", "font-family");
    }
    read_size(env, own, &own_size, clamped);
  }
  out->pitch = own && own != cs ? used_line_height(env, own, of, own_size, clamped) : first_pitch;
  /* The first line's dominant baseline, from the block-start edge of its line box: the root inline box's alphabetic
     one (half the leading and the ascent, or in vertical-lr, whose line-over side faces the block end, the descent),
     less how far the dominant one is toward the line-over side from it in its face. */
  if ((r = baseline_height(env->a, body, out->frame.writing_mode, out->frame.text_orientation, out->frame.body_baseline, &kh,
           error)) != GLAY_OK) {
    return r;
  }
  const GLAY_FontLine rl = glay__font_line(rf, root_size, env->dpr);
  const double root_over = glay__leading_over(first_pitch - (rl.ascent + rl.descent), env->dpr) + rl.ascent;
  out->first_baseline = over_at_block_start(&flow) ? root_over - kh : first_pitch - root_over + kh;
  if (!(out->pitch > 0)) {
    out->pitch = 1.0 / 64; /* layout-inline sizes against a pitch above zero: the least length there is */
  }
  if (out->first_baseline < 0) {
    out->first_baseline = 0;
  }
  return GLAY_OK;
}

/* The root inline box's alignment points for `align` (CSS Inline 3, 7.3) for a letter spanning `lines` lines of frame
   `fr`, the root inline box set as `body` on the first line: `*over` its over point on the first line and `*under` its
   under point on line `lines`, each below the top of the first line box. layout-inline's, which its own sizing of an
   inline letter's glyphs uses: the cap height and the alphabetic baseline, the ideographic character face's edges, the
   hanging and alphabetic baselines, or the half-leading edges. Where layout aligns the letter itself: an atomic letter,
   and any letter's border box. */
static GLAY_Result letter_points(const GLAYINLINE_TextStyle * body, GLAYINLINE_InitialLetterAlign align, const LetterFrame * fr,
    double lines, double * over, double * under, GLAY_Error * error) {
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  memset(&ie, 0, sizeof ie);
  if ((lr = glayinline_initial_letter_alignment_points_framed(&fr->frame, body, align, fr->pitch, fr->first_baseline, lines, over, under, &ie)) !=
      GLAYINLINE_OK) {
    return to_glay(lr, &ie, error);
  }
  return GLAY_OK;
}

/* Whether the first typographic character unit after span `span` of `b` (an initial letter's) belongs to Unicode
   General Category Zs: a space or a no-break space (`initial-letter-wrap: first`). */
static bool letter_followed_by_space(const Build * b, size_t span) {
  size_t after = b->info[span].end;
  return after < b->length && (b->text[after] == ' ' || (after + 1 < b->length && (unsigned char)b->text[after] == 0xC2 &&
                                                            (unsigned char)b->text[after + 1] == 0xA0));
}

/* An inline initial letter's layout as its exclusion reads it: its line on the first line of the normal text alone
   (Letter::last_line). */
static GLAYINLINE_Layout letter_line(const Letter * L) {
  GLAYINLINE_Layout v = L->h->layout;
  v.lines += L->last_line;
  v.line_count = 1;
  return v;
}

/* How far an initial letter's exclusion reaches from the start of a line beside the band [top, top + height) below the
   first line box's top, on the first line or another (CSS Inline 3, `initial-letter-wrap`). An inline initial letter's
   is layout-inline's, from its own layout. An atomic initial letter's is its margin box (`none`), on the first line
   moved by a length, which "behaves the same as first except that the adjustment to the first line is given
   explicitly", so not where a space follows the letter, where `first` "behaves as none". `all`, and `first` where no
   space follows, fit the lines to "the initial letter's glyph outline", which the text does not define for an atomic
   inline: the reading built takes its margin box as that outline, as Sizing the Initial Letter Box counts "the margin
   boxes of any atomic inlines it contains" with "the glyph outlines of all the glyphs it contains". `shape-margin`
   expands it and "the resulting outline is clipped by the initial letter's margin edges", so both are the margin box,
   as `none` is. */
static GLAYINLINE_Result letter_exclusion(const Letter * L, double top, double height, bool first_line, double * width,
    GLAYINLINE_Error * ie) {
  double full;
  if (!L->atomic) {
    GLAYINLINE_Layout v = letter_line(L);
    return glayinline_initial_letter_exclusion(&v, &L->wrap, top, height, first_line, width, ie);
  }
  full = L->wrap.margin_start + L->text_width + L->wrap.margin_end;
  if (first_line && L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH && !L->wrap.followed_by_space) {
    full += L->wrap.adjust;
  }
  if (L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_GRID) {
    full = ceil(full / L->wrap.grid - 1e-9) * L->wrap.grid;
  }
  *width = full > 0 ? full : 0;
  return GLAYINLINE_OK;
}

/* What paragraph_make() is told of initial letters: for a block container's paragraph, how long its letter's lines may be
   (`room`, px; INFINITY: no limit); for an initial letter's own (`size` above zero), the size its content is set at, and
   whether the letter's own inline-axis edges take room on its lines (`edges`: it is made to be broken into them). */
typedef struct ParaLetter {
  double size;
  bool edges;
  double room;
  const GMARK_CSS_Computed_Style * block; /* with `edges`: the block container's style, whose alignment its lines take */
} ParaLetter;

static GLAY_Result paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const FirstLine * first, const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, Para * p, bool * clamped,
    GLAY_Error * error);
static void alone_options(GLAYINLINE_ParagraphOptions * po);
static GLAY_Result lay_alone(const GLAY_Allocator * a, GLAYINLINE_TextStyle strut, const GLAYINLINE_ParagraphOptions * options,
    const char * text, size_t length, GLAYINLINE_Paragraph ** para, GLAYINLINE_Layout * layout, double * advance,
    GLAY_Error * error);
static void paragraph_free(const GLAY_Allocator * a, Para * p);

/* The line box each line of a multi-line initial letter is broken in (letter_lines()): the one the block's first line
   would be in, every time. */
typedef struct LetterRoom {
  double left, width;
} LetterRoom;

static GLAYINLINE_Result letter_room_box(void * ctx, double top, double height, GLAYINLINE_Segment * segments, size_t capacity,
    size_t * count, double * next_top) {
  const LetterRoom * room = (const LetterRoom *)ctx;
  (void)top;
  (void)height;
  if (!capacity) {
    return GLAYINLINE_ERR_LIMIT;
  }
  segments[0].start = room->left;
  segments[0].width = room->width;
  *count = room->width > 0 ? 1 : 0; /* (no room: one stretch overflows where it is) */
  *next_top = 0;
  return GLAYINLINE_OK;
}

/* How far the content of an initial letter's lines `first` to `end` of `lp` (its own paragraph, held by `h`) reaches
   above and below their baselines, raising `*above` and `*below` to it: the margin boxes of the atomic inlines in it,
   and its ruby and emphasis tracks. Its content box fits "The glyph outlines of all the glyphs it contains ... as well as
   the margin boxes of any atomic inlines it contains" (CSS Inline 3, Sizing the Initial Letter Box); its own glyphs are
   held by its content area (initial_make()). */
/* How far physical extent [lo, hi] across a line (a y in a row, an x in a column) reaches from `baseline` toward the
   block start (`*above`) and the block end (`*below`), raising them to it. */
static void reach_from(const GMARK_CSS_Flow * flow, double lo, double hi, double baseline, double * above, double * below) {
  bool start_high = vertical_flow(flow) && gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_RIGHT;
  double up = start_high ? hi - baseline : baseline - lo, down = start_high ? baseline - lo : hi - baseline;
  *above = up > *above ? up : *above;
  *below = down > *below ? down : *below;
}

static void ann_reach(const GMARK_CSS_Flow * flow, const GLAYINLINE_LineAnnotation * an, size_t n, double baseline, double * above,
    double * below) {
  for (size_t i = 0; i < n; i++) {
    if (vertical_flow(flow)) {
      reach_from(flow, an[i].box.x, an[i].box.x + an[i].box.width, baseline, above, below);
    }
    else {
      double up = baseline - an[i].box.y, down = an[i].box.y + an[i].box.height - baseline;
      *above = up > *above ? up : *above;
      *below = down > *below ? down : *below;
    }
    ann_reach(flow, an[i].children, an[i].child_count, baseline, above, below);
  }
}

static void letter_reach(const Para * lp, const Holder * h, size_t first, size_t end, double * above, double * below) {
  for (size_t li = first; li < end && li < h->layout.line_count; li++) {
    const GLAYINLINE_Line * l = &h->layout.lines[li];
    for (size_t k = 0; k < l->run_count; k++) {
      const GLAYINLINE_LineRun * run = &l->runs[k];
      const GLAYINLINE_InlineObject * ob = h->spans[run->span].style.inline_object;
      if (lp->b.info[run->span].atom == SIZE_MAX || !ob || !run->glyph_count) {
        continue;
      }
      if (vertical_flow(lp->b.flow)) {
        /* Across the column from its pen, its ascent toward the line-over side (over_right()). */
        double pen = run->glyphs[0].pen_x, toward = over_right(lp->b.flow) ? 1 : -1;
        double a1 = pen + toward * ob->ascent, a2 = pen - toward * ob->descent;
        reach_from(lp->b.flow, a1 < a2 ? a1 : a2, a1 < a2 ? a2 : a1, l->baseline, above, below);
      }
      else {
        double pen = run->glyphs[0].pen_y, up = l->baseline - (pen - ob->ascent), down = pen + ob->descent - l->baseline;
        *above = up > *above ? up : *above;
        *below = down > *below ? down : *below;
      }
    }
    ann_reach(lp->b.flow, l->annotations, l->annotation_count, l->baseline, above, below);
  }
}

/* Where text aligned by `align` (for a line that ends at a forced break: `last`, CSS Text 3, `text-align-last`) puts
   something `free` px short of its line, from the line's left, in a line whose start is its right where `rtl`. A
   justified line with nothing to stretch is aligned to its start. */
static double align_offset(GLAYINLINE_Align align, GLAYINLINE_AlignLast last, bool rtl, double free) {
  switch (last) {
    case GLAYINLINE_ALIGN_LAST_START: align = GLAYINLINE_ALIGN_START; break;
    case GLAYINLINE_ALIGN_LAST_END: align = GLAYINLINE_ALIGN_END; break;
    case GLAYINLINE_ALIGN_LAST_LEFT: align = GLAYINLINE_ALIGN_LEFT; break;
    case GLAYINLINE_ALIGN_LAST_RIGHT: align = GLAYINLINE_ALIGN_RIGHT; break;
    case GLAYINLINE_ALIGN_LAST_CENTER: align = GLAYINLINE_ALIGN_CENTER; break;
    case GLAYINLINE_ALIGN_LAST_JUSTIFY: align = GLAYINLINE_ALIGN_START; break;
    default: break;
  }
  switch (align) {
    case GLAYINLINE_ALIGN_END: return rtl ? 0 : free;
    case GLAYINLINE_ALIGN_RIGHT: return free;
    case GLAYINLINE_ALIGN_CENTER: return free / 2;
    case GLAYINLINE_ALIGN_LEFT: return 0;
    default: return rtl ? free : 0; /* start, and justify */
  }
}

/* How far an inline initial letter's margin box is kerned on its inline-start side for line `l` of its content (CSS
   Inline 3, Inline Kerning): "If the initial letter is a non-atomic inline with an automatic inline size and zero
   padding and borders, its margin box is kerned (negatively inset) by the distance from the start edge of its content
   box to the point in the content that would have been placed at the start edge of the line box if it were not an
   initial letter (i.e. the distance between its glyph bounding box and its start side bearing). This inset is
   effectively an additional inline-start margin on the box." So the glyphs' outlines start where the box's content
   would: `l`'s ink box against where its glyphs' advances begin, on the side the block's first line starts at
   (Letter::kern_far). Negative where the outlines reach past the pen, which moves the
   box in. 0 where the conditions do not hold, or the line has no outline or begins with an atomic inline, which has no
   side bearing. */
static double letter_kern(const Build * b, const Elem * e, const GLAYINLINE_Line * l) {
  const Letter * L = &b->letter;
  const bool column = vertical_flow(b->flow), far = L->kern_far;
  const GLAYINLINE_LineRun * start = NULL;
  double pen = 0, ink;
  if (!L->auto_inline || e->bps != 0 || e->bpe != 0 || e->block_before != 0 || e->block_after != 0 ||
      !(l->ink.width > 0 && l->ink.height > 0)) {
    return 0;
  }
  for (size_t i = 0; i < l->run_count; i++) {
    /* Where the run's advance begins and ends, its edge with the smaller coordinate first, whichever way it reads. */
    const GLAYINLINE_LineRun * run = &l->runs[i];
    double at = run->pos + (far ? run->advance : 0);
    if (run->glyph_count && (!start || (far ? at > pen : at < pen))) {
      pen = at;
      start = run;
    }
  }
  if (!start || start->object) {
    return 0;
  }
  ink = column ? l->ink.y + (far ? l->ink.height : 0) : l->ink.x + (far ? l->ink.width : 0);
  return far ? pen - ink : ink - pen;
}

/* Line `k` of a multi-line initial letter `L` before its last (letter_lines()), the letter's Elem being `e` in its block
   container's paragraph `b`: its border box's left and inline size in its line box, px, from the left of the block's
   content box; and where its own paragraph's line `k` begins in its content box (`*dx`, as Build::frag_dx). Its edges
   are an inline box's broken across lines: its start ones on its first line and its end ones on its last, or under
   `box-decoration-break: clone` on each (CSS Break 3, 5.4). Its inline size is its content's, as any letter's automatic
   size is (Sizing the Initial Letter Box; its min and max sizes hold it), or its definite one. Where it is automatic its
   place is where the line box's alignment put it (Inline Flow Layout: an initial letter takes part in its line's
   alignment and justification), its content being the line; where it is definite, the box is aligned in it as a whole
   (a line before the last ends at a forced break: `text-align-last`). `margins`, where not NULL, receives its margins on
   the left and on the right. On the line a block overflow ellipsis goes on, its line is what the mark left of it
   (Letter::mark_cut). */
static GLAY_Result letter_line_box(const Build * b, const Elem * e, size_t k, double * left, double * width, double * dx,
    double * margins, bool * clamped, GLAY_Error * error) {
  const Letter * L = &b->letter;
  const Para * w = L->wrap_para;
  const GLAYINLINE_Line * l = L->mark_cut && k + 1 == L->mark_on ? &L->mark_cut->layout.lines[0] : &w->h->layout.lines[k];
  const Elem * root = &w->b.elems[0];
  bool far = box_far_start(e), start_on = k == 0 || e->cloned, end_on = e->cloned;
  double ml = far ? (end_on ? e->me : 0) : (start_on ? e->ms : 0), mr = far ? (start_on ? e->ms : 0) : (end_on ? e->me : 0);
  double bl = far ? (end_on ? e->bpe : 0) : (start_on ? e->bps : 0), br = far ? (start_on ? e->bps : 0) : (end_on ? e->bpe : 0);
  double lo = l->offset, hi = l->offset + l->extent, text, kern;
  GLAY_Unit auto_inline, pb_inline, m_inline, used;
  GLAY_Result r;
  if (L->auto_inline) {
    /* Its pieces on the line, outside the edges drawn there (its own box is its paragraph's first). */
    bool any = false;
    for (size_t j = 0; j < l->box_count; j++) {
      const GLAYINLINE_BoxPiece * pc = &l->boxes[j];
      if (pc->box + 1 != root->tree) {
        continue;
      }
      lo = any && lo < pc->pos ? lo : pc->pos;
      hi = any && hi > pc->pos + pc->size ? hi : pc->pos + pc->size;
      any = true;
    }
    lo += ml + bl;
    hi -= mr + br;
  }
  text = hi > lo ? hi - lo : 0;
  if (!glay_unit_from_measure(bl + text + br, &auto_inline, clamped) || !glay_unit_from_measure(bl + br, &pb_inline, clamped) ||
      !glay_unit_from_measure(ml + mr, &m_inline, clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
  }
  if ((r = glay__letter_size(b->env->flow, e->style, b->flow, true, &b->letter_basis[0], m_inline, pb_inline, auto_inline, &used, NULL,
           clamped, error)) != GLAY_OK) {
    return r;
  }
  *width = glay_unit_to_px(used);
  kern = start_on ? letter_kern(b, e, l) : 0;
  if (margins) {
    margins[0] = ml - (L->kern_far ? 0 : kern);
    margins[1] = mr - (L->kern_far ? kern : 0);
  }
  if (L->auto_inline) {
    /* (The line was broken with the margin unkerned: the box and its content move by the kern together.) */
    *left = lo - bl + (L->kern_far ? kern : -kern);
    *dx = bl - lo;
  }
  else {
    GLAYINLINE_Align align;
    GLAYINLINE_AlignLast last;
    read_align(b->env, (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box), &align, &last);
    *left = L->line_left + align_offset(align, last, far_start(b->flow), L->line_room - (ml + *width + mr)) + ml;
    *dx = bl - l->offset;
  }
  return GLAY_OK;
}

/* CSS Inline 3, Multi-line Initial Letters: "If an initial letter is too long to fit on one line, it wraps (according to
   the usual text-wrapping rules), each line filled and formatted exactly as if it were the first line and the initial
   letter too long to fit any subsequent normal text. Any normal text after the initial letter starts on its last line,
   affected exactly as if that line were the first line." Letter `L` (Elem `e` of the block container's paragraph `b`),
   its own paragraph laid out with no limit (`L->h`, `one_line` px wide with its edges), is broken into lines here where
   its margin box is wider than the first line's room and its text has somewhere to wrap, or where a forced line break
   is in it: in the line box the first line is in (the content box less the first line's text-indent), every time, by
   its own paragraph made again with its inline-axis edges as an inline box's (`wrap_para`), and aligned there as the
   block's lines are. A letter of a definite inline size is its box whatever its text, which no wrapping makes fit: it
   is broken only where its content forces it. Its last line is then laid out again alone in `L->h`, which the letter's
   place in the first line of the normal text, its exclusion and its fragment there are made from; the lines before it
   are each on a line box of its own (letter_only_lines()). */
static GLAY_Result letter_lines(Para * p, const Elem * e, double one_line, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  Letter * L = &b->letter;
  Holder * h = L->h;
  Para * w = NULL;
  double ind = 0, room, widest = vertical_flow(b->flow) ? h->layout.height : h->layout.width, outer = 0, outer_left = 0;
  bool hanging = false, each = false, forced = h->layout.line_count > 1;
  GLAY_Unit zero = glay_unit_zero();
  ParaLetter pl;
  GLAYINLINE_FlowOptions fo;
  LetterRoom lr_room;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  GLAY_Result r;
  size_t n, s;
  L->lines = 1;
  L->last_line = 0;
  L->start_on = true;
  L->need = 0;
  /* The first line's indent (CSS Text 3, `text-indent`: not under `hanging`), which every line of the letter's is
     indented by, each being formatted as the first line. */
  read_indent(env, (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box), b->indent_basis, &ind, &hanging, &each, clamped);
  if (hanging) {
    ind = 0;
  }
  /* The inline-start edges of the inline boxes the letter is in, which are before it on its first line, and on each
     after it, each being formatted as if it were the first (letter_only_make()). */
  for (size_t k = e->parent; k != SIZE_MAX; k = b->elems[k].parent) {
    const Elem * o = &b->elems[k];
    outer += o->ms + o->bps;
    outer_left += box_far_start(o) ? 0 : o->ms + o->bps;
  }
  room = __builtin_isinf(b->letter_room) ? INFINITY : b->letter_room - ind - outer;
  room = room > 0 ? room : 0;
  L->line_left = (far_start(b->flow) ? 0 : ind) + outer_left;
  L->line_room = room;
  if (h->layout.line_count) {
    one_line -= letter_kern(b, e, &h->layout.lines[0]);
  }
  if (!forced && (!L->auto_inline || one_line <= room + 1e-9)) {
    return GLAY_OK;
  }
  if (!(w = (Para *)b->a->calloc_fn(b->a->ctx, 1, sizeof *w))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making an initial letter", NULL);
  }
  memset(&pl, 0, sizeof pl);
  pl.size = L->size;
  pl.edges = L->auto_inline;
  pl.block = (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box);
  memset(&ie, 0, sizeof ie);
  if ((r = paragraph_make(env, e->box, b->flow, b->content_inline, &zero, NULL, b->atoms ? b->atoms + L->atom_first : NULL, L->atom_count,
           b->pass, b->first, &pl, NULL, b->a, w, clamped, error)) != GLAY_OK) {
    goto failed;
  }
  if (L->auto_inline && !__builtin_isinf(room)) {
    memset(&fo, 0, sizeof fo);
    lr_room.left = L->line_left;
    lr_room.width = room;
    fo.boxes = letter_room_box;
    fo.ctx = &lr_room;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    lr = glayinline_paragraph_layout_boxes(w->h->paragraph, &fo, &w->h->layout, &ie);
  }
  else {
    lr = glayinline_paragraph_layout(w->h->paragraph, GLAYINLINE_UNBOUNDED, &w->h->layout, &ie);
  }
  if (lr != GLAYINLINE_OK) {
    r = to_glay(lr, &ie, error);
    goto failed;
  }
  w->h->laid_out = true;
  if (w->h->layout.stopped_by_budget) {
    r = fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying an initial letter out", "layout-inline");
    goto failed;
  }
  if ((n = w->h->layout.line_count) < 2) {
    /* No opportunity in the room its edges leave: one line, past the block's end, as any unbreakable content is. */
    paragraph_free(b->a, w);
    b->a->free_fn(b->a->ctx, w);
    return GLAY_OK;
  }
  /* Its last line, alone and from the left of its own layout, in a line box that holds it on one line. */
  s = w->h->layout.lines[n - 1].start;
  glayinline_layout_free(&h->layout);
  h->laid_out = false;
  memset(&fo, 0, sizeof fo);
  lr_room.left = 0;
  lr_room.width = 2 * (widest > 1 ? widest : 1) + 64;
  fo.boxes = letter_room_box;
  fo.ctx = &lr_room;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  fo.start_byte = s;
  if ((lr = glayinline_paragraph_layout_boxes(h->paragraph, &fo, &h->layout, &ie)) != GLAYINLINE_OK) {
    r = to_glay(lr, &ie, error);
    goto failed;
  }
  h->laid_out = true;
  if (h->layout.line_count == 0 && w->h->layout.lines[n - 1].extent == 0) {
    /* A forced break at the end of its content: its last line is empty, and the normal text starts on it (CSS Inline 3,
       Multi-line Initial Letters), the letter's box there being its edges. layout-inline lays nothing out from the
       paragraph's end, so the last line is the one its content laid out with no limit ends with, which is that empty
       line (it comes after a forced break, so no wrapping changes it). */
    glayinline_layout_free(&h->layout);
    h->laid_out = false;
    if ((lr = glayinline_paragraph_layout(h->paragraph, GLAYINLINE_UNBOUNDED, &h->layout, &ie)) != GLAYINLINE_OK) {
      r = to_glay(lr, &ie, error);
      goto failed;
    }
    h->laid_out = true;
    L->last_line = h->layout.line_count - 1;
  }
  else if (h->layout.line_count != 1) {
    r = fail(error, GLAY_ERR_INTERNAL, "An initial letter's last line was laid out again as more than one", "layout-inline");
    goto failed;
  }
  L->lines = n;
  L->wrap_para = w;
  L->start_on = e->cloned;
  /* What measuring needs: the most room a line before the last takes, its indent included (line_need()). */
  for (size_t k = 0; k + 1 < n; k++) {
    double left = 0, width = 0, dx = 0, margins[2] = {0, 0}, need;
    if ((r = letter_line_box(b, e, k, &left, &width, &dx, margins, clamped, error)) != GLAY_OK) {
      return r; /* (`w` is the letter's now) */
    }
    need = margins[0] + width + margins[1] + ind + outer;
    L->need = need > L->need ? need : L->need;
  }
  return GLAY_OK;
failed:
  paragraph_free(b->a, w);
  b->a->free_fn(b->a->ctx, w);
  return r;
}

/* The initial letter of a paragraph (Build::letter, found by enter()): its size and place from layout-inline, against
   the body's line pitch and first baseline, which are its root inline box's (CSS Inline 3, 7.2: the lines are the
   containing block's); its own paragraph laid out; its margin box; and its advance in its line. `border-box` alignment
   (7.3) is layout's: the letter's border box spans the body's cap height on the first line to the baseline of the last
   it spans, and its font size is what makes its content area fill the rest. */
static GLAY_Result initial_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body, bool * clamped,
    GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  Letter * L = &b->letter;
  const Elem * e = &b->elems[L->elem];
  LetterFrame fr;
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false, start_over = over_at_block_start(b->flow);
  double pitch, first_baseline, w = 0;
  GLAYINLINE_TextStyle letter;
  GLAYINLINE_InitialLetterBox ib;
  GLAYINLINE_Error ie;
  ParaLetter pl;
  GLAY_Unit zero = glay_unit_zero();
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  GLAY_Edges pad, bor;
  GLAY_Margin ms, me, bs, be;
  Holder * h;
  GLAY_Result r;
  memset(&ie, 0, sizeof ie);
  read_initial(env, e->style, &in);
  if ((r = initial_limit(&in, error)) != GLAY_OK) {
    return r;
  }
  read_letter_align(env, e->style, &align, &border_box);
  read_letter_wrap(env, e->style, &wrap);
  L->kern_far = far_start(b->flow);
  if (bidi_kind(env, cs) == GLAYINLINE_UNICODE_BIDI_PLAINTEXT) {
    /* CSS Text 3, 7.3: under `plaintext` a line's start side is its bidi paragraph's, which its first strong character
       decides (UAX #9, P2 and P3): the block's text's, in which the letter is one neutral object. */
    int strong = first_strong(b->text, b->length);
    if (strong >= 0) {
      L->kern_far = far_start(b->flow) != ((strong == 1) != (gmark_css_flow_used_direction(b->flow) == GMARK_CSS_DIRECTION_RTL));
    }
  }
  if ((r = letter_frame(env, b->root_box, cs, body, e->style, b->root_size, &fr, clamped, error)) != GLAY_OK) {
    return r;
  }
  pitch = fr.pitch;
  first_baseline = fr.first_baseline;
  if ((r = text_style(env, e->style, &letter, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (border_box) {
    /* "If its size is greater than or equal to its sink", its under alignment is met on line `sink`; if less, its over
       alignment on the first line (CSS Inline 3, Block-axis Positioning). */
    double over = 0, under = 0, content, drop = in.size < (double)in.sink ? 0 : ((double)in.sink - in.size) * pitch;
    if ((r = letter_points(body, align, &fr, in.size, &over, &under, error)) != GLAY_OK) {
      return r;
    }
    content = under - over - e->block_before - e->block_after;
    ib.size = content > 0 ? content / (e->font->ascent + e->font->descent) : 0;
    ib.baseline = over + drop + e->block_before + line_side(e->font, ib.size, b->env->dpr, start_over);
    ib.extent = (double)in.sink * pitch;
  }
  else if ((lr = glayinline_initial_letter_box_framed(&fr.frame, body, &letter, align, pitch, first_baseline, in.size, in.sink, &ib,
                &ie)) != GLAYINLINE_OK) {
    return to_glay(lr, &ie, error);
  }
  for (int sizing = 0;; sizing++) {
    bool trim_start = false, trim_end = false, trial;
    const double dpr = env->dpr;
    double over_part, under_part;
    const GLAYINLINE_BoxPiece * own = NULL;
    {
      /* Its content area about its own paragraph's dominant baseline, which is what its baseline is (`lh` toward the
         line-over side from its alphabetic one in its face at its used size, baseline_height()); under `border-box` the
         alignment put its alphabetic baseline, found from the box's block-start edge. Every distance here is along the
         block axis from the block-start edge of the first line box (`ascent` toward the block start, `descent` toward
         the block end): in vertical-lr the line-over side, where the font's ascent is, faces the block end. */
      GLAYINLINE_TextStyle at_size = letter;
      double lh = 0, alphabetic = ib.baseline;
      at_size.size = ib.size;
      if (ib.size > 0 && (r = baseline_height(b->a, &at_size, fr.frame.writing_mode, text_orientation_of(b->flow),
                              fr.frame.letter_baseline, &lh, error)) != GLAY_OK) {
        return r;
      }
      if (border_box) {
        alphabetic += start_over ? -lh : lh;
      }
      L->ascent = line_side(e->font, ib.size, b->env->dpr, start_over) + (start_over ? -lh : lh);
      L->descent = line_side(e->font, ib.size, b->env->dpr, !start_over) + (start_over ? lh : -lh);
      L->size = ib.size;
      L->baseline = alphabetic;
    }
    /* Its own paragraph: its content, text and the inline boxes it is in, in their styles at that size; its line height
       is not used (7.2). Its boxes are fragments in its own (letter_on_line()). */
    if (!(L->para = (Para *)b->a->calloc_fn(b->a->ctx, 1, sizeof *L->para))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory making an initial letter", NULL);
    }
    memset(&pl, 0, sizeof pl);
    pl.size = ib.size;
    read_trim(env, e->style, &trim_start, &trim_end);
    /* Under `border-box` a trimmed letter is made first to find what its trimmed content area is of its font size, which
       metrics on whole pixels would not say: that one has a grid too fine to matter. */
    trial = border_box && !sizing && (trim_start || trim_end);
    env->dpr = trial ? 1e6 : dpr;
    r = paragraph_make(env, e->box, b->flow, b->content_inline, &zero, NULL, b->atoms ? b->atoms + L->atom_first : NULL,
        L->atom_count, b->pass, b->first, &pl, NULL, b->a, L->para, clamped, error);
    env->dpr = dpr;
    if (r != GLAY_OK) {
      return r;
    }
    h = L->h = L->para->h;
    L->para->h = NULL; /* the letter's to release (paragraph_free()) */
    if ((lr = glayinline_paragraph_layout(h->paragraph, GLAYINLINE_UNBOUNDED, &h->layout, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
    h->laid_out = true;
    /* `text-box-trim` on the letter's box, an inline box, trims its content box "to match its content edge to the metric
       specified by 'text-box-edge'" (CSS Inline 3, `text-box-trim`): its own box in its paragraph has that content area. */
    for (size_t k = 0; (trim_start || trim_end) && !own && h->layout.line_count && k < h->layout.lines[0].box_count; k++) {
      if (L->para->b.ecount && h->layout.lines[0].boxes[k].box + 1 == L->para->b.elems[0].tree) {
        own = &h->layout.lines[0].boxes[k];
      }
    }
    over_part = own ? own->ascent : 0;
    under_part = own ? own->descent : 0;
    if (trial) {
      /* Under `border-box` the box's edges are its alignment points (7.3): the trimmed content area spans from one to
         the other, so its font size is the one at which it does. */
      if (over_part + under_part > 0 && ib.size > 0) {
        const double size = ib.size * (e->font->ascent + e->font->descent) * ib.size / (over_part + under_part);
        ib.baseline += line_side(e->font, size, dpr, start_over) - line_side(e->font, ib.size, dpr, start_over);
        ib.size = size;
      }
      paragraph_free(b->a, L->para);
      b->a->free_fn(b->a->ctx, L->para);
      L->para = NULL;
      holder_release(L->h);
      L->h = NULL;
      continue;
    }
    if (!own) {
      break;
    }
    if (border_box) {
      /* (Its content box keeps its block-start edge.) */
      L->baseline += (start_over ? over_part : under_part) - L->ascent;
    }
    L->ascent = start_over ? over_part : under_part;
    L->descent = start_over ? under_part : over_part;
    break;
  }
  ib.baseline = L->baseline;
  L->text_width = vertical_flow(b->flow) ? h->layout.height : h->layout.width;
  /* Its margin box: its margins count in both axes here, as the exclusion's (7.5); a percentage is of the containing
     block's inline size. */
  if ((r = glay__read_padding_border(env->flow, e->style, b->flow, b->content_inline, &pad, &bor, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(env->flow, e->style, b->flow, b->content_inline, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* Its box (Sizing the Initial Letter Box): "if the initial letter's preferred width/preferred height is definite, use
     that value (clamped as required by the min size and max size properties, and handling 'box-sizing' as required) for
     that dimension of the box. Otherwise it is considered to have an automatic size": its glyphs' advance, and its
     content area at its used size (under `border-box`, the span from its over to its under alignment point). Its content
     is at its content box's start in both axes, so the glyphs stay where the alignment put them; under `border-box` its
     line-under border edge is its under alignment point (7.3) and stays there, and the content moves with the box's
     top. Its font size is the alignment's either way ("no layout is required in this calculation"). */
  {
    GLAY_Unit auto_inline, auto_block, pb_inline, pb_block, m_inline, m_block, used_inline, used_block;
    double above = L->ascent, below = L->descent;
    /* Its own line's edges: its start ones where they are drawn there, its end ones always (letter_lines()). */
    double bps = e->bps, ms = e->ms;
    for (int pass = 0; pass < 2; pass++) {
      if (!glay_unit_from_measure(bps + L->text_width + e->bpe, &auto_inline, clamped) ||
          !glay_unit_from_measure(e->block_before + above + below + e->block_after, &auto_block, clamped) ||
          !glay_unit_from_measure(bps + e->bpe, &pb_inline, clamped) ||
          !glay_unit_from_measure(e->block_before + e->block_after, &pb_block, clamped) ||
          !glay_unit_from_measure(ms + e->me, &m_inline, clamped)) {
        return fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
      }
      m_block = glay_unit_add(bs.value, be.value, clamped);
      if ((r = glay__letter_size(env->flow, e->style, b->flow, true, &b->letter_basis[0], m_inline, pb_inline, auto_inline,
               &used_inline, &L->auto_inline, clamped, error)) != GLAY_OK) {
        return r;
      }
      L->box_width = glay_unit_to_px(used_inline);
      if (pass == 1) {
        break;
      }
      if ((r = letter_lines(p, e, ms + L->box_width + e->me, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (L->lines == 1) {
        break;
      }
      /* Broken into lines: its last is its box on the first line of the normal text, which its own content sizes, and
         every line shares one content height, the tallest content of any line's (atomic inlines' margin boxes, ruby). */
      L->text_width = h->layout.lines[L->last_line].extent;
      if (!L->start_on) {
        bps = ms = 0;
      }
      letter_reach(L->wrap_para, L->wrap_para->h, 0, L->lines - 1, &above, &below);
    }
    letter_reach(L->para, h, L->last_line, L->last_line + 1, &above, &below);
    if (!glay_unit_from_measure(e->block_before + above + below + e->block_after, &auto_block, clamped)) {
      return fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
    }
    if ((r = glay__letter_size(env->flow, e->style, b->flow, false, &b->letter_basis[1], m_block, pb_block, auto_block, &used_block,
             NULL, clamped, error)) != GLAY_OK) {
      return r;
    }
    L->box_height = glay_unit_to_px(used_block);
    if (border_box) {
      L->box_top = ib.baseline + L->descent + e->block_after - L->box_height;
      ib.baseline = L->baseline = L->box_top + e->block_before + above;
    }
    else {
      L->box_top = ib.baseline - above - e->block_before;
    }
    L->kern = L->start_on && h->layout.line_count > L->last_line ? letter_kern(b, e, &h->layout.lines[L->last_line]) : 0;
    L->start_edges = bps + ms;
  }
  L->top = L->box_top - glay_unit_to_px(bs.value);
  L->bottom = L->box_top + L->box_height + glay_unit_to_px(be.value);
  memset(&L->wrap, 0, sizeof L->wrap);
  L->wrap.wrap = wrap;
  L->wrap.letter_baseline = ib.baseline;
  /* The exclusion is the margin box's: the glyphs' advance and what the box's own inline size adds to it after them. */
  L->wrap.margin_start = L->start_edges - L->kern; /* (the exclusion is measured from the line's start) */
  L->wrap.margin_end = (L->box_width - (L->start_on ? e->bps : 0) - L->text_width) + e->me;
  L->wrap.adjust = wrap == GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH ? letter_wrap_adjust(env, e->style, L->box_width, clamped) : 0;
  /* `first`, and a length, which "behaves the same as first except that the adjustment to the first line is given
     explicitly": whether the first typographic character unit after the letter is a space separator, where both
     behave as `none` (layout-inline's exclusion reads it for both). */
  L->wrap.followed_by_space = letter_followed_by_space(b, e->first);
  if ((r = letter_grid(b, e->style, L, clamped, error)) != GLAY_OK) {
    return r;
  }
  {
    GLAYINLINE_Layout v = letter_line(L);
    if ((lr = glayinline_initial_letter_exclusion(&v, &L->wrap, 0, pitch, true, &w, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
  }
  L->advance = w;
  return GLAY_OK;
}

/* An atomic initial letter (CSS Inline 3, Initial Letter Layout: "the sizing of the box ... and layout of the contents
   within the box follows the usual rules: it is primarily the positioning of the box which is special"), its span
   b->letter.span: its block container laid it out (block_place.c), its automatic block size the letter's
   (glay__inline_letter_block()). Its alignment points are "its over and under content-box edges", or under `border-box`
   its border edges (7.3), and it is "positioned to satisfy its under alignment, and then shifted by (sink - 1) x
   'line-height' of containing block" (Block-axis Positioning): its under point on the body's under point for its
   `initial-letter-align` on the first line, `sink - 1` lines lower (letter_points()). In its line it is an object as wide as its exclusion on the first line, of no height, as an inline initial
   letter is. Measured (pass 1 or 2), its advance is its contribution, and its block size the automatic one: a measure
   reads only the advance and whether it reaches past its line. */
static GLAY_Result atomic_letter_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body,
    bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  Letter * L = &b->letter;
  const GLAY_InlineAtom * at = &b->atoms[b->info[L->span].atom];
  const GMARK_CSS_Computed_Style * s = box_style(at->box);
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  LetterFrame fr;
  double over = 0, span_under = 0, under, width, block, ms = 0, me = 0, mbs = 0, mbe = 0, pb_start = 0, pb_end = 0, top, w = 0;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  GLAY_Result r;
  memset(&ie, 0, sizeof ie);
  read_initial(env, s, &in);
  if ((r = initial_limit(&in, error)) != GLAY_OK) {
    return r;
  }
  read_letter_align(env, s, &align, &border_box);
  read_letter_wrap(env, s, &wrap);
  if ((r = letter_frame(env, b->root_box, cs, body, s, b->root_size, &fr, clamped, error)) != GLAY_OK ||
      (r = letter_points(body, align, &fr, in.size, &over, &span_under, error)) != GLAY_OK) {
    return r;
  }
  if (b->pass == 0) {
    GLAY_LogicalSize size = glay_fragment_size_in(at->fragment, b->flow);
    width = glay_unit_to_px(size.inline_size);
    block = glay_unit_to_px(size.block_size);
    ms = glay_unit_to_px(at->margin_inline_start);
    me = glay_unit_to_px(at->margin_inline_end);
    mbs = glay_unit_to_px(at->margin_block_start);
    mbe = glay_unit_to_px(at->margin_block_end);
  }
  else {
    width = glay_unit_to_px(b->pass == 1 ? at->contribution.min_content : at->contribution.max_content);
    block = span_under - over;
  }
  if (!border_box) {
    /* Its content box's edges are the alignment points: its border and padding hang beyond them. */
    GLAY_Edges pad, bor;
    if ((r = glay__read_padding_border(env->flow, s, b->flow, b->content_inline, &pad, &bor, clamped, error)) != GLAY_OK) {
      return r;
    }
    pb_start = glay_unit_to_px(glay_unit_add(pad.block_start, bor.block_start, clamped));
    pb_end = glay_unit_to_px(glay_unit_add(pad.block_end, bor.block_end, clamped));
  }
  if (in.size < (double)in.sink) {
    /* Less than its sink: its over point is the body's on the first line. */
    top = over - pb_start;
    under = top + block - pb_end;
  }
  else {
    /* Its under point is the body's on line `sink`, `size - sink` lines above the one its span ends on. */
    under = span_under - (in.size - (double)in.sink) * fr.pitch;
    top = under + pb_end - block;
  }
  L->size = 0;
  L->baseline = under;
  L->ascent = under - top;
  L->descent = top + block - under;
  L->top = top - mbs;
  L->bottom = top + block + mbe;
  L->text_width = width;
  memset(&L->wrap, 0, sizeof L->wrap);
  L->wrap.wrap = wrap;
  L->wrap.letter_baseline = under;
  L->wrap.margin_start = ms;
  L->wrap.margin_end = me;
  L->wrap.adjust = wrap == GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH ? letter_wrap_adjust(env, s, width, clamped) : 0;
  L->wrap.followed_by_space = letter_followed_by_space(b, L->span);
  if ((r = letter_grid(b, s, L, clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((lr = letter_exclusion(L, 0, fr.pitch, true, &w, &ie)) != GLAYINLINE_OK) {
    return to_glay(lr, &ie, error);
  }
  L->advance = w;
  return GLAY_OK;
}

/* The decorating boxes of every span (glay__inline_run_decorations()): from the box its text is in up through the block
   containers it is in, each whose `text-decoration-line` is not `none` (CSS Text Decoration 4, 2.1: a decoration
   propagates to all in-flow children and through inline boxes), to the nearest atomic inline, whose ancestors' do not
   reach its content. An anonymous box shares its parent's style and a text run's box its element's, which are counted
   at their own boxes. On the first formatted line each ::first-line that decorates is one, inside the innermost block
   (first_line_of()), innermost first. */
static GLAY_Result deco_add(const GLAY_Allocator * a, Holder * h, size_t * total, size_t * cap, GLAY_InlineDecoration d,
    GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  if (*total == *cap) {
    h->decos = (GLAY_InlineDecoration *)grow(a, h->decos, cap, *total + 1, sizeof *h->decos, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  h->decos[(*total)++] = d;
  return GLAY_OK;
}

static GLAY_Result decorations_make(Para * p, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  const GLAY_Allocator * a = b->a;
  size_t total = 0, cap = 0;
  if (!(h->deco_start = (size_t *)a->calloc_fn(a->ctx, b->count + 2, sizeof *h->deco_start))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory recording decorations", NULL);
  }
  h->deco_spans = b->count;
  for (size_t i = 0; i < b->count; i++) {
    const GLAY_Box * k = b->info[i].box;
    h->deco_start[i] = total;
    if (k && !b->info[i].own) {
      k = glay_box_parent(k);
    }
    for (; k; k = glay_box_parent(k)) {
      const GMARK_CSS_Computed_Style * ks = (const GMARK_CSS_Computed_Style *)glay_box_style(k);
      GLAY_InlineDecoration d;
      if (b->first && b->first->decorates && k == b->first->inner) {
        for (const GLAY_Box * f = k;; f = glay_box_parent(f)) {
          const GMARK_CSS_Computed_Style * fs = glay_box_anonymous(f) ? NULL : glay__inline_first_line_get(b->env, f);
          if (fs && glay__inline_decorates(b->env, fs)) {
            GLAY_Result r;
            d.box = f;
            d.style = fs;
            d.first_line = true;
            if ((r = deco_add(a, h, &total, &cap, d, error)) != GLAY_OK) {
              return r;
            }
          }
          if (f == b->first->top) {
            break;
          }
        }
      }
      if (!glay_box_anonymous(k) && !glay__inline_text(b->env, k) && glay__inline_decorates(b->env, ks)) {
        GLAY_Result r;
        d.box = k;
        d.style = ks;
        d.first_line = false;
        if ((r = deco_add(a, h, &total, &cap, d, error)) != GLAY_OK) {
          return r;
        }
      }
      if (glay__inline_atomic(b->env, k) || glay__box_out_of_flow(k)) {
        break; /* decorations propagate to neither (CSS Text Decoration 4, 2.1) */
      }
    }
  }
  h->deco_start[b->count] = total;
  return GLAY_OK;
}

/* Make the paragraph of `box`'s inline formatting context: inline box edge percentages resolve against `edge_basis` and
   text-indent ones against `indent_basis` (NULL: none, which is 0). `first` is the ::first-line whose styles are in
   effect when this is the first line's paragraph, NULL otherwise. paragraph_free() it, whether this succeeds or not. */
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
   presentation. NULL leaves layout-inline's choice by character alone. A failure to ask is kept for paragraph_make(). */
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
      return fail(error, GLAY_ERR_OOM, "Out of memory making the word-list segmenter for Thai, Lao, Khmer and Myanmar text", NULL);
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
      return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's emphasis marks", NULL);
    }
  }
  p->po.annotations = out;
  p->po.annotation_count = n;
  return GLAY_OK;
}

/* The object of an empty ruby base (CSS Ruby 1, 2.3.2) in a box of style `s`: no advance of its own (its column is its
   annotation's, which layout-inline reserves), and the content area of the box it is in, which its annotation stands
   against (3.1.2: an empty base container is sized as if it held one empty base). It takes no part in breaking. */
static GLAY_Result empty_base_object(Build * b, const GMARK_CSS_Computed_Style * s, GLAYINLINE_InlineObject * ob, bool * clamped,
    GLAY_Error * error) {
  const GLAY_FontEntry * fe = NULL;
  double size = 0;
  GLAY_Result r = fonts_for(b->env, s, &fe, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return fail(error, GLAY_ERR_INTERNAL, "A ruby whose font matches no face was generated", "font-family");
  }
  read_size(b->env, s, &size, clamped);
  memset(ob, 0, sizeof *ob);
  ob->ascent = line_side(fe, size, b->env->dpr, true);
  ob->descent = line_side(fe, size, b->env->dpr, false);
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ob->break_transparent = true;
  return GLAY_OK;
}

/* `ts`, a box of an annotation in style `s` and at size `size` whose parent box's is `parent`: set off its baseline by
   its vertical-align, as an inline box of the paragraph is (read_shift(), shift_to()). */
static void ann_shift(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double size, double parent,
    GLAYINLINE_TextStyle * ts, bool * clamped) {
  Elem e;
  const GLAY_FontEntry * fe = NULL;
  GLAY_Error ignored;
  memset(&e, 0, sizeof e);
  memset(&ignored, 0, sizeof ignored);
  if (!taken(read_shift(env, s, &e.shift))) {
    return; /* (refused where the style is checked) */
  }
  e.style = s;
  if (fonts_for((GLAY_InlineEnv *)env, s, &fe, &ignored) == GLAY_OK && fe) {
    e.line_height = used_line_height(env, s, fe, size, clamped);
  }
  shift_to(&e, parent, &ts->alignment, &ts->baseline_shift, &ts->baseline_shift_value, clamped);
}

/* A span or box of an annotation's content (ann_content()) in style `s` and language `lang`, as layout-inline takes it
   (`ts`): its line height is its content area (line-height does not apply to an annotation, CSS Ruby 1, "Styling Ruby
   Boxes", whose content stands in its content area, ruby_verdict_at()), on its baseline. */
static GLAY_Result ann_style(Para * p, const GMARK_CSS_Computed_Style * s, GLAY_Lang lang, GLAYINLINE_TextStyle * ts, bool * clamped,
    GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  const GLAY_FontEntry * fe = NULL;
  GLAY_Result r;
  if ((r = text_style(env, s, ts, clamped, error)) != GLAY_OK || (r = text_props(env, s, lang, ts, &p->h->store, error)) != GLAY_OK ||
      (r = fonts_for(env, s, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return fail(error, GLAY_ERR_INTERNAL, "Ruby annotation content whose font matches no face was generated", "font-family");
  }
  if (b->letter_size > 0) {
    ts->size = b->letter_size; /* (in an initial letter, at its used size, as ruby_desc() sets the annotation) */
  }
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
  ts->line_height.value = line_side(fe, ts->size, b->env->dpr, true) + line_side(fe, ts->size, b->env->dpr, false);
  ts->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ts->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ts->baseline_shift_value = 0;
  /* `line-fit-edge` is an inline box's, and so its spans' (CSS Inline 3, 4.1). */
  line_fit(env, s, &ts->line_fit_over, &ts->line_fit_under);
  return GLAY_OK;
}

/* The column of annotation box `box` in `columns`; NULL none. */
static GLAY_InlineColumn * column_find(const GLAY_InlineColumns * columns, const GLAY_Box * box) {
  for (size_t i = 0; columns && i < columns->count; i++) {
    if (columns->at[i].box == box) {
      return &columns->at[i];
    }
  }
  return NULL;
}

/* The language of box `i` (1 + its index; 0: none) of annotation `a`: its element's, or the annotation's. */
static GLAY_Lang ann_lang(const Build * b, const RubyAnn * a, size_t i) {
  while (i && !a->boxes[i - 1].box) {
    i = a->boxes[i - 1].parent;
  }
  return glay__inline_lang(b->env, i ? a->boxes[i - 1].box : a->box ? a->box : a->container ? a->container : b->root_box);
}

/* The text rules of style `s` in paragraph `p`: `auto` hyphenation is manual where no span has patterns. */
static void rules_of(const Para * p, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextRules * out) {
  glay__text_rules(&p->b.env->t, s, &p->h->strut, out);
  if (out->hyphens == GLAYINLINE_HYPHENS_AUTO && !p->po.hyphenator.points) {
    out->hyphens = GLAYINLINE_HYPHENS_MANUAL;
  }
}

/* The text rules of annotation `a`'s boxes `bx`, as text_rules_make()'s of the paragraph's: an annotation is laid out
   as a paragraph of its own with the base paragraph's settings, so each box whose style's rules are other than what it
   is in (the outermost: the base paragraph's) has its own. */
static GLAY_Result ann_text_rules(Para * p, const RubyAnn * a, GLAYINLINE_InlineBox * bx, GLAY_Error * error) {
  Holder * h = p->h;
  GLAYINLINE_TextRules root;
  const GLAYINLINE_TextRules ** in;
  if (!a->box_count) {
    return GLAY_OK;
  }
  if (!(in = (const GLAYINLINE_TextRules **)glay__text_store_alloc(&h->store, a->box_count * sizeof *in))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's text rules", NULL);
  }
  rules_of(p, p->b.root_style, &root);
  for (size_t k = 0; k < a->box_count; k++) {
    const GLAYINLINE_TextRules * up = bx[k].parent ? in[bx[k].parent - 1] : &root;
    GLAYINLINE_TextRules own;
    in[k] = up;
    rules_of(p, a->boxes[k].style, &own);
    if (!glay__text_rules_equal(&own, up)) {
      GLAYINLINE_TextRules * kept = (GLAYINLINE_TextRules *)glay__text_store_alloc(&h->store, sizeof *kept);
      if (!kept) {
        return fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's text rules", NULL);
      }
      *kept = own;
      bx[k].text_rules = in[k] = kept;
    }
  }
  return GLAY_OK;
}

/* Annotation `a`'s content as layout-inline's (ann_content()): its spans, each text in its own style or an atomic
   inline's object (atom_object(), in the style of the box it is in, its object kept in the span for its fragment), and
   its boxes, each in its own style with its own white space, unicode-bidi (a nested ruby's boxes are isolates, CSS Ruby
   1, 3.5: ruby_bidi()) and inline-axis edges (none on a base container, CSS Ruby 1, "Styling Ruby Boxes"; none on an
   anonymous box of white space, which has no strut either). */
static GLAY_Result ann_desc(Para * p, RubyAnn * a, GLAYINLINE_Annotation * x, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAY_InlineEnv * env = b->env;
  GLAYINLINE_TextSpan * sp;
  GLAYINLINE_InlineObject * obs;
  GLAYINLINE_InlineBox * bx = NULL;
  size_t atoms = 0, o = 0;
  GLAY_Result r;
  if (!a->span_count || !a->length || a->white_space) {
    return GLAY_OK; /* (inter-annotation white space is white space alone, in `x`'s style, of no room across, ruby_desc()) */
  }
  for (size_t i = 0; i < a->span_count; i++) {
    atoms += a->spans[i].atom != NULL || a->spans[i].empty;
  }
  sp = (GLAYINLINE_TextSpan *)glay__text_store_alloc(&h->store, a->span_count * sizeof *sp);
  obs = (GLAYINLINE_InlineObject *)glay__text_store_alloc(&h->store, (atoms ? atoms : 1) * sizeof *obs);
  if (a->box_count) {
    bx = (GLAYINLINE_InlineBox *)glay__text_store_alloc(&h->store, a->box_count * sizeof *bx);
  }
  if (!sp || !obs || (a->box_count && !bx)) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's content", NULL);
  }
  for (size_t i = 0; i < a->span_count; i++) {
    AnnSpan * s = &a->spans[i];
    sp[i].length = s->end - s->start;
    if ((r = ann_style(p, s->style, ann_lang(b, a, s->box), &sp[i].style, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (s->atom) {
      double psize = 0;
      if (s->atom_index >= b->atom_count) {
        return fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
      }
      read_size(env, s->style, &psize, clamped);
      s->own_shift = false;
      if ((r = atom_object(b, &b->atoms[s->atom_index], s->style, psize, &s->own_shift, &sp[i].style, &obs[o], error)) != GLAY_OK) {
        return r;
      }
      s->object = &obs[o++];
    }
    else if (s->empty) {
      if ((r = empty_base_object(b, s->style, &obs[o], clamped, error)) != GLAY_OK) {
        return r;
      }
      sp[i].style.inline_object = &obs[o++];
    }
  }
  for (size_t i = 0; i < a->box_count; i++) {
    const AnnBox * y = &a->boxes[i];
    GLAYINLINE_InlineBox * z = &bx[i];
    GMARK_CSS_Flow f = gmark_css_computed_flow(y->style);
    z->parent = y->parent;
    z->start = y->start;
    z->end = y->end;
    if ((r = ann_style(p, y->style, ann_lang(b, a, i + 1), &z->style, clamped, error)) != GLAY_OK) {
      return r;
    }
    z->direction = gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
    z->has_white_space = true;
    z->white_space_collapse = y->ws.collapse;
    z->no_wrap = y->ws.no_wrap;
    if (y->kind == ANN_BOX_ANON) {
      z->no_strut = true;
      continue;
    }
    if ((z->style.unicode_bidi = ruby_bidi(env, y->style, b->bidi)) != GLAYINLINE_UNICODE_BIDI_NORMAL) {
      z->style.direction = span_direction(y->style);
    }
    {
      /* Off its parent's baseline by its vertical-align (the anonymous box of a `display: contents` element's white
         space, above, has none); the annotation's own box's parent is its annotation container. */
      double psize = 0;
      read_size(env, y->parent ? a->boxes[y->parent - 1].style : a->parent_style, &psize, clamped);
      ann_shift(env, y->style, z->style.size, psize, &z->style, clamped);
    }
    box_trim(env, y->style, b->flow, z);
    if (y->kind != ANN_BOX_BC) {
      AnnEdges e;
      if ((r = ann_box_edges(b, y->style, b->block_flow != NULL, &e, error)) != GLAY_OK) {
        return r;
      }
      z->edge_start = e.ms + e.bps;
      z->edge_end = e.me + e.bpe;
      z->clone = cloned(env, y->style);
      {
        bool start_over = over_at_block_start(b->flow);
        z->margin_over = start_over ? e.mbs : e.mbe;
        z->margin_under = start_over ? e.mbe : e.mbs;
        z->edge_over = z->margin_over + (start_over ? e.before : e.after);
        z->edge_under = z->margin_under + (start_over ? e.after : e.before);
      }
    }
  }
  if ((r = ann_text_rules(p, a, bx, error)) != GLAY_OK) {
    return r;
  }
  x->spans = sp;
  x->span_count = a->span_count;
  x->boxes = bx;
  x->box_count = a->box_count;
  if (a->position == GLAYINLINE_ANNOTATION_INTER_CHARACTER && b->block_flow) {
    /* The column is as long as layout finds it to be (glay__inline_column_heights()): an empty box with no strut at the
       end of its text, whose edge makes up the difference. */
    const GLAY_InlineColumn * c = column_find(env->columns, a->box ? a->box : a->container);
    if (c && c->pad != 0) {
      GLAYINLINE_InlineBox * z = (GLAYINLINE_InlineBox *)glay__text_store_alloc(&h->store, (a->box_count + 1) * sizeof *z);
      if (!z) {
        return fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's column", NULL);
      }
      if (a->box_count) {
        memcpy(z, bx, a->box_count * sizeof *z);
      }
      memset(&z[a->box_count], 0, sizeof *z);
      z[a->box_count].start = z[a->box_count].end = a->length;
      z[a->box_count].style = x->style;
      z[a->box_count].no_strut = true;
      z[a->box_count].edge_start = c->pad;
      x->boxes = z;
      x->box_count = a->box_count + 1;
    }
  }
  return GLAY_OK;
}

/* Ruby annotation `a` as layout-inline's (ruby_make()), but for its base range, and its nested rubies' annotations as its
   children, over their ranges of its text. */
static GLAY_Result ruby_desc(Para * p, RubyAnn * a, GLAYINLINE_Annotation * x, bool * clamped, GLAY_Error * error);

static GLAY_Result ruby_desc_in(Para * p, RubyAnn * a, GLAYINLINE_Annotation * x, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAY_InlineEnv * env = b->env;
  const GLAY_FontEntry * fe = NULL;
  double size = 0;
  GLAY_Result r;
  memset(x, 0, sizeof *x);
  x->kind = GLAYINLINE_ANNOTATION_RUBY;
  x->position = a->position;
  if ((r = text_style(env, a->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = text_props(env, a->style, glay__inline_lang(env, a->box ? a->box : a->container ? a->container : b->root_box),
           &x->style, &h->store, error)) != GLAY_OK ||
      (r = fonts_for(env, a->style, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return fail(error, GLAY_ERR_INTERNAL, "A ruby annotation whose font matches no face was generated", "font-family");
  }
  read_size(env, a->style, &size, clamped);
  if (b->letter_size > 0) {
    /* In an initial letter, set at its used size, as everything in it is (enter()). */
    size = x->style.size = b->letter_size;
  }
  x->style.line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
  /* Inter-annotation white space takes no room across its level (ruby_verdict()). */
  x->style.line_height.value = a->white_space ? 0 : line_side(fe, size, env->dpr, true) + line_side(fe, size, env->dpr, false);
  /* The annotation container's strut, on its track's baseline; the annotation's own vertical-align is its box's,
     which holds its text (ann_desc()). */
  x->style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  x->style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  x->style.baseline_shift_value = 0;
  if (a->box_count && a->boxes[0].kind == ANN_BOX_OWN) {
    /* Its annotation container holds its margin box (CSS Ruby 1, "Block-axis Interlinear Layout"). */
    AnnEdges e;
    bool start_over = over_at_block_start(b->flow);
    if ((r = ann_box_edges(b, a->boxes[0].style, b->block_flow != NULL, &e, error)) != GLAY_OK) {
      return r;
    }
    x->edge_over = start_over ? e.mbs + e.before : e.mbe + e.after;
    x->edge_under = start_over ? e.mbe + e.after : e.mbs + e.before;
  }
  if (!a->white_space) {
    /* Set in its own direction (CSS Ruby 1, 3.5: it is ordered with its base by its base container's direction, which
       layout-inline does with the base's box, and its own text is laid out in its own inline base direction). */
    x->style.direction = span_direction(a->style);
  }
  {
    /* Its own white-space-collapse and text-wrap-mode (CSS Text 3, 4.1.1 and 5.1: the box that holds the text says),
       its `rt`'s or, for an anonymous annotation, its container's (CSS Ruby 1, Appendix A.1 gives both `nowrap`); an
       annotation that does not wrap stays whole over the first piece of a base a forced break divides (CSS Ruby 1,
       "Breaking Within Bases"). */
    WhiteSpace w;
    read_white_space(env, a->style, &w);
    x->has_white_space = true;
    x->white_space_collapse = w.collapse;
    x->no_wrap = w.no_wrap;
  }
  x->text = a->text;
  x->text_length = a->length;
  if ((r = ann_desc(p, a, x, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* CSS Ruby 1, 4.3: under space-around and space-between an annotation narrower than its column is spread at its
     justification opportunities (its own `text-justify`, the UA sheet's `ruby` on rt, Appendix A.1), and centered
     where it has none. */
  x->has_text_justify = true;
  x->text_justify = glay__text_justify(&env->t, a->style);
  x->align = a->align;
  x->base_align = a->base_align;
  x->base_align_set = a->base_align_set;
  x->merge = a->merge;
  x->merge_auto = a->merge_auto;
  x->overhang = a->overhang;
  x->hidden = a->hidden;
  x->own_text = a->own_text;
  x->white_space = a->white_space;
  /* Not broken across lines (ruby_make()), but where a forced line break in its bases breaks it: then layout-inline
     divides it at the soft wrap opportunity in it nearest each piece's share of the bases, or keeps it whole on the first
     piece where it has none, and widens each piece of the bases to its piece of it (CSS Ruby 1, "Breaking Within
     Bases"). */
  x->group_break = true;
  for (size_t k = a->span_first; k < a->span_end && k < b->count; k++) {
    /* (A `br` breaks it as a segment break the base's white space keeps does.) */
    x->group_break = x->group_break && !b->info[k].brk &&
                     !(b->info[k].end > b->info[k].start && b->info[k].end <= h->text_length &&
                       memchr(h->text + b->info[k].start, '\n', b->info[k].end - b->info[k].start));
  }
  if (a->child_count || a->emphasis) {
    size_t marks = 0, n;
    GLAYINLINE_Annotation * kids, one;
    /* Its emphasis marks: one child over each run of its spans of text in one style that has them (CSS Text Decoration
       4, 3), as emphasis_make() makes the paragraph's; an atomic inline and a forced break take none. */
    for (size_t i = 0; a->emphasis && i < a->span_count; i++) {
      const AnnSpan * sp = &a->spans[i];
      if (!sp->atom && !sp->empty && glay__text_emphasis(&env->t, sp->style, &one) &&
          !(i && !a->spans[i - 1].atom && a->spans[i - 1].style == sp->style && a->spans[i - 1].end == sp->start)) {
        marks++;
      }
    }
    n = a->child_count + marks;
    kids = n ? (GLAYINLINE_Annotation *)glay__text_store_alloc(&h->store, n * sizeof *kids) : NULL;
    if (n && !kids) {
      return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
    }
    for (size_t i = 0; i < a->child_count; i++) {
      if ((r = ruby_desc(p, &a->children[i], &kids[i], clamped, error)) != GLAY_OK) {
        return r;
      }
      kids[i].base_start = a->children[i].start;
      kids[i].base_end = a->children[i].end;
      kids[i].base_box = a->children[i].on_box;
    }
    merge_levels(env, a->children, a->child_count, a->text, kids);
    for (size_t i = 0; i < a->child_count; i++) {
      size_t * at = (size_t *)glay__text_store_alloc(&h->store, (a->children[i].col_count + 1) * sizeof *at);
      if (!at) {
        return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
      }
      for (size_t c = 0; c < a->children[i].col_count; c++) {
        at[c] = a->children[i].cols[c].at;
      }
      if ((r = set_columns(h, &a->children[i], at, &kids[i], error)) != GLAY_OK) {
        return r;
      }
    }
    marks = a->child_count;
    for (size_t i = 0; a->emphasis && i < a->span_count; i++) {
      const AnnSpan * sp = &a->spans[i];
      GLAYINLINE_Annotation * e;
      if (sp->atom || sp->empty || !glay__text_emphasis(&env->t, sp->style, &one)) {
        continue;
      }
      if (i && !a->spans[i - 1].atom && a->spans[i - 1].style == sp->style && a->spans[i - 1].end == sp->start) {
        kids[marks - 1].base_end = sp->end; /* (the same marks go on) */
        continue;
      }
      /* Over its text, set as a span's are (emphasis_make()), in its style at half its size, its line height normal. */
      e = &kids[marks++];
      *e = one;
      e->base_start = sp->start;
      e->base_end = sp->end;
      if ((r = ann_style(p, sp->style, ann_lang(b, a, sp->box), &e->style, clamped, error)) != GLAY_OK) {
        return r;
      }
      e->style.direction = x->style.direction;
      e->style.size = e->style.size / 2;
      e->style.letter_spacing = 0;
      e->style.word_spacing = 0;
      e->style.line_height.kind = GLAYINLINE_LINE_HEIGHT_NORMAL;
      e->style.line_height.value = 0;
    }
    x->children = kids;
    x->child_count = marks;
  }
  return GLAY_OK;
}

/* Enter the column of annotation `a`, whose box is `key` in Build::env->columns. */
static void column_enter(Build * b, const RubyAnn * a) {
  const GLAY_InlineColumn * c = column_find(b->env->columns, a->box ? a->box : a->container);
  b->column_basis = c ? c->basis : glay_unit_zero();
  b->column_own = a->box_count && a->boxes[0].kind == ANN_BOX_OWN ? a->boxes[0].style : NULL;
}

/* ruby_desc_in() in the flow `a`'s content is in: an inter-character annotation's is vertical-rl (CSS Ruby 1, 4.1,
   "This forces the computed value of 'writing-mode' of the ruby annotation children ... to be vertical-rl"), and so is
   everything nested in it. */
static GLAY_Result ruby_desc(Para * p, RubyAnn * a, GLAYINLINE_Annotation * x, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_Result r;
  if (a->position != GLAYINLINE_ANNOTATION_INTER_CHARACTER || b->block_flow) {
    return ruby_desc_in(p, a, x, clamped, error);
  }
  b->block_flow = b->flow;
  b->column = *b->flow;
  b->column.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  b->flow = &b->column;
  column_enter(b, a);
  r = ruby_desc_in(p, a, x, clamped, error);
  b->flow = b->block_flow;
  b->block_flow = NULL;
  return r;
}

/* The text of spans [sf, se): where there are none (`<ruby><b></b></ruby>`, an empty `display: contents` element),
   an empty range where the next span starts, or at the end of the text. */
static void spans_text(const Build * b, size_t sf, size_t se, size_t * start, size_t * end) {
  *start = sf < b->count ? b->info[sf].start : b->length;
  *end = se > sf ? b->info[se - 1].end : *start;
}

/* The paragraph's ruby annotations (CSS Ruby 1, 3) as layout-inline's, after its emphasis marks (emphasis_make()), all
   in order of their base ranges (the levels on one base in their order, which a stable sort keeps): each over the bytes
   of its bases' spans, in its own style but for the line height, which does not apply to an annotation (CSS Ruby 1,
   3.3), so its track is its content area. A base is broken across lines only by a forced line break in it (`group_break`,
   ruby_desc()): CSS Ruby 1, 3.4.2 allows breaking inside one at a soft wrap opportunity and does not require it. */
static GLAY_Result ruby_make(Para * p, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  size_t ne = p->po.annotation_count, n = ne + b->ruby_count;
  GLAYINLINE_Annotation * out;
  size_t * of, * key;
  GLAY_Result r;
  if (!b->ruby_count) {
    return GLAY_OK;
  }
  out = (GLAYINLINE_Annotation *)glay__text_store_alloc(&h->store, n * sizeof *out);
  of = (size_t *)glay__text_store_alloc(&h->store, n * sizeof *of);
  if (!out || !of) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < ne; i++) {
    out[i] = p->po.annotations[i];
    of[i] = SIZE_MAX;
  }
  key = (size_t *)b->a->calloc_fn(b->a->ctx, n, sizeof *key);
  if (!key) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < ne; i++) {
    key[i] = out[i].base_start;
  }
  for (size_t j = 0; j < b->ruby_count; j++) {
    RubyAnn * a = &b->ruby[j];
    GLAYINLINE_Annotation * x = &out[ne + j];
    size_t first = j; /* the first annotation of its merging level */
    if ((r = ruby_desc(p, a, x, clamped, error)) != GLAY_OK) {
      b->a->free_fn(b->a->ctx, key);
      return r;
    }
    spans_text(b, a->span_first, a->span_end, &x->base_start, &x->base_end);
    of[ne + j] = j;
    /* Its base's box: none where the block overflow ellipsis divides it (a box in two pieces, neither covering the
       base), where layout-inline stands it against the base's text as it does without one. */
    if (a->base_elem != SIZE_MAX && !b->elems[a->base_elem].tree2) {
      x->base_box = b->elems[a->base_elem].tree;
    }
    else if (a->base_anon != SIZE_MAX && !b->anon[a->base_anon].tree2) {
      x->base_box = b->anon[a->base_anon].tree;
    }
    /* A merging level's annotations are next to one another in layout-inline's list (merge_levels()). */
    for (size_t k = 0; (a->merge || a->merge_auto) && k < j; k++) {
      const RubyAnn * o = &b->ruby[k];
      if (o->plan == a->plan && o->segment == a->segment && o->level == a->level) {
        first = k;
        break;
      }
    }
    key[ne + j] = first == j ? x->base_start : b->info[b->ruby[first].span_first].start;
  }
  merge_levels(b->env, b->ruby, b->ruby_count, h->text, out + ne);
  for (size_t j = 0; j < b->ruby_count; j++) {
    const RubyAnn * a = &b->ruby[j];
    size_t * at = (size_t *)glay__text_store_alloc(&h->store, (a->col_count + 1) * sizeof *at);
    if (!at) {
      b->a->free_fn(b->a->ctx, key);
      return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
    }
    for (size_t c = 0; c < a->col_count; c++) {
      at[c] = b->info[a->cols[c].at].start;
    }
    if ((r = set_columns(h, a, at, &out[ne + j], error)) != GLAY_OK) {
      b->a->free_fn(b->a->ctx, key);
      return r;
    }
  }
  /* Stable, by base range, a merging level by its first's (insertion: a paragraph's annotations are few, and nearly in
     order). */
  for (size_t i = 1; i < n; i++) {
    GLAYINLINE_Annotation t = out[i];
    size_t to = of[i], tk = key[i], k = i;
    while (k > 0 && key[k - 1] > tk) {
      out[k] = out[k - 1];
      of[k] = of[k - 1];
      key[k] = key[k - 1];
      k--;
    }
    out[k] = t;
    of[k] = to;
    key[k] = tk;
  }
  b->a->free_fn(b->a->ctx, key);
  p->po.annotations = out;
  p->po.annotation_count = n;
  h->ruby_of = of;
  h->ruby_of_count = n;
  if (n && (!(h->ann_box = (const GLAY_Box **)b->a->calloc_fn(b->a->ctx, n, sizeof *h->ann_box)) ||
               !(h->ann_container = (const GLAY_Box **)b->a->calloc_fn(b->a->ctx, n, sizeof *h->ann_container)))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < n; i++) {
    if (of[i] != SIZE_MAX) {
      h->ann_box[i] = b->ruby[of[i]].box;
      h->ann_container[i] = b->ruby[of[i]].container;
    }
  }
  return GLAY_OK;
}

/* The paragraph's inline boxes as layout-inline's tree (GLAYINLINE_ParagraphOptions::boxes): each element's inline box
   over the bytes of its spans, its parent the nearest box it is in, set in its own style (its strut, CSS 2 §10.8.1,
   which counts on every line holding some of its content), shifted by its own vertical-align from its parent's baseline
   (CSS Inline 3, 4), which its content's spans do not carry, and with its inline-axis margin, border and padding at
   each end it is drawn at (CSS 2 §10.3.1; CSS Break 3, 5.4: `clone` draws both on every line). Not one: an initial letter, whose object is in its line with
   no height (CSS Inline 3, 7.4) and its text laid out on its own. A box of forced breaks alone is an object as long as
   its edges (leave()), and its box has none of its own. */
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
   used (CSS Inline 3, 7.2), and none set off its baseline. Any other paragraph's is as it is. */
static void letter_sized(const Para * p, GLAYINLINE_TextStyle * ts) {
  if (p->b.letter_size > 0) {
    ts->size = p->b.letter_size;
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
  x->wrap_inside = glay__is_keyword(get(e->style, env->t.wrap_inside), "avoid") ? GLAYINLINE_WRAP_INSIDE_AVOID : GLAYINLINE_WRAP_INSIDE_AUTO;
  x->wrap_before = e->first_piece ? wrap_break(e->style, env->t.wrap_before) : GLAYINLINE_WRAP_BREAK_AUTO;
  x->wrap_after = e->last_piece ? wrap_break(e->style, env->t.wrap_after) : GLAYINLINE_WRAP_BREAK_AUTO;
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
  if ((r = text_style(env, e->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = text_props(env, e->style, glay__inline_lang(env, e->box), &x->style, &p->h->store, error)) != GLAY_OK) {
    return r;
  }
  letter_sized(p, &x->style);
  line_fit(env, e->style, &x->style.line_fit_over, &x->style.line_fit_under);
  /* Its `unicode-bidi`, in its used direction, round all its content (CSS Writing Modes 4, 2.2): nested in its parent
     box's, and opened again after a paragraph break inside it, by layout-inline. */
  if ((x->style.unicode_bidi = ruby_bidi(env, e->style, b->bidi)) != GLAYINLINE_UNICODE_BIDI_NORMAL) {
    x->style.direction = span_direction(e->style);
  }
  if (shifted(&e->shift)) {
    shift_to(e, parent_size(b, e), &x->style.alignment, &x->style.baseline_shift, &x->style.baseline_shift_value, clamped);
  }
  /* The line height calculation quirk (the Quirks Mode Standard §3.3; design.md §12, "The line height quirks"): a box
     with no inline-axis border or padding (its margins are not among the text's conditions) acts "as if the box had a
     'line-height' of zero" for the line height calculation on a line where it holds no text, read as contributing
     nothing: its strut is not counted (layout-inline's `no_strut`), while its style still places it and what it holds
     (its shift, and the metrics its children are aligned against). On a line where it holds text of its own that text
     is set in its style, so the text counts all the strut would. */
  x->no_strut = !e->initial && glay__inline_quirk_applies(env, e->style);
  /* Its margin, border and padding over and under, which `line-fit-edge` other than `leading` counts in its layout bounds
     and a ruby on it stands outside (CSS Inline 3, 4.1; CSS Ruby 1, "Block-axis Interlinear Layout"). */
  {
    bool start_over = over_at_block_start(b->flow);
    x->margin_over = start_over ? e->mbs : e->mbe;
    x->margin_under = start_over ? e->mbe : e->mbs;
    x->edge_over = x->margin_over + (start_over ? e->block_before : e->block_after);
    x->edge_under = x->margin_under + (start_over ? e->block_after : e->block_before);
  }
  box_controls(env, e, x);
  box_trim(env, e->style, b->flow, x);
  x->edge_start = e->start_on ? e->ms + e->bps : 0;
  x->edge_end = e->end_on ? e->me + e->bpe : 0;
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
    else if (!taken(read_white_space(env, outer, &w))) {
      continue; /* refused where it is set */
    }
    if (c->end <= c->first) {
      c->own = false;
      continue;
    }
    c->own = c->known && (c->ws.collapse != w.collapse || c->ws.no_wrap != w.no_wrap);
    if (c->style) {
      glay__text_rules(&env->t, c->style, &p->h->strut, &mine);
      glay__text_rules(&env->t, outer, &p->h->strut, &theirs);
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

/* The parent, in pass `pass`, of a box whose parent would otherwise be `parent` (a tree index + 1) and whose spans are
   `sf` to `se` (`sf` == `se`: empty there): the innermost anonymous ruby box already made in that parent that holds
   those spans. A `display: contents` element's box goes inside an anonymous box that holds all it does (and its text
   is then treated as its own white space says: anon_emit()). */
static size_t anon_holder(const Build * b, size_t parent, size_t sf, size_t se, int pass) {
  for (size_t k = 0; k < b->anon_count; k++) {
    const AnonBox * a = &b->anon[k];
    size_t piece = piece_of(pass, a->tree, a->tree2);
    if (piece && piece != parent && a->parent_box == parent && a->sf <= sf && (sf == se ? sf < a->se : se <= a->se)) {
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
  spans_text(b, a->sf, a->se, &x->start, &x->end);
  if ((r = text_style(b->env, a->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = text_props(b->env, a->style, glay__inline_lang(b->env, b->root_box), &x->style, &h->store, error)) != GLAY_OK) {
    return r;
  }
  letter_sized(p, &x->style);
  line_fit(b->env, a->style, &x->style.line_fit_over, &x->style.line_fit_under);
  x->direction = gmark_css_flow_used_direction(&f) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  x->white_space_trim = a->trim;
  /* Isolated, in its own direction (CSS Ruby 1, 3.5: isolation is forced on every internal ruby box and the ruby
     container, an anonymous one's `unicode-bidi` being the initial `normal`); on its parent's baseline; no strut of
     its own, its parent's being the same; and no white space of its own (paragraph_make()): what it holds is
     treated as its own element says, and a line breaks between two characters as their nearest common ancestor
     element's text-wrap-mode allows (CSS Text 4, #white-space-wrapping), which an anonymous box is not. */
  x->style.unicode_bidi = b->bidi && !a->trim ? GLAYINLINE_UNICODE_BIDI_ISOLATE : GLAYINLINE_UNICODE_BIDI_NORMAL; /* (ruby_bidi()) */
  x->style.direction = b->bidi && !a->trim ? span_direction(a->style) : GLAYINLINE_SPAN_DIRECTION_PARAGRAPH;
  x->style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  x->style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  x->style.baseline_shift_value = 0;
  x->no_strut = true;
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
  x->parent = c->parent_box = anon_holder(b, elem_piece(b, c->owner, c->parent, pass), c->first, c->end, pass);
  spans_text(b, c->first, c->end, &x->start, &x->end);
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

/* The anonymous boxes and `display: contents` elements' boxes of pass `pass` not yet made that go before Elem `i`
   (SIZE_MAX: all that are left): anonymous boxes that begin before it, or where it begins and not inside it, and
   Contents begun before it; each in the order they begin, and of two that begin together the one that holds the
   other first (a Contents with the same spans as an anonymous box inside it). */
static GLAY_Result loose_flush(Para * p, size_t i, int pass, size_t * g, size_t m, size_t mbe, bool * clamped,
    GLAY_Error * error) {
  Build * b = &p->b;
  const Elem * e = i != SIZE_MAX ? &b->elems[i] : NULL;
  size_t k = 0;
  GLAY_Result r;
  for (;;) {
    const AnonBox * a = NULL;
    const Contents * c = NULL;
    for (; k < b->anon_count; k++) {
      a = &b->anon[k];
      if (pass_takes(pass, anon_side(a, m)) && !(pass == 1 ? a->tree2 : a->tree) &&
          (!e || a->sf < e->first || (a->sf == e->first && !elem_around(b, i, a)))) {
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
    if (c && (!a || c->first < a->sf || (c->first == a->sf && c->end > a->se))) {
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
   paragraph_make()'s, once the box it is in has its own. The anonymous ruby boxes (AnonBox) go among them where they
   begin, a box inside one being its child. */
static GLAY_Result boxes_make(Para * p, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAY_InlineEnv * env = b->env;
  size_t n = 0, m = b->mark_span, mbe = 0;
  GLAY_Result r;
  contents_own(p);
  /* (The text is the holder's by now: paragraph_make().) */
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
    b->anon[k].tree = b->anon[k].tree2 = 0;
    n += 1 + (anon_side(&b->anon[k], m) == MARK_AROUND);
  }
  n += m != SIZE_MAX;
  if (!n) {
    return GLAY_OK;
  }
  if (!(h->boxes = (GLAYINLINE_InlineBox *)b->a->calloc_fn(b->a->ctx, n, sizeof *h->boxes)) ||
      !(b->tree_elem = (size_t *)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_elem)) ||
      !(b->tree_contents = (size_t *)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_contents)) ||
      !(b->tree_style = (const GMARK_CSS_Computed_Style **)b->a->calloc_fn(b->a->ctx, n, sizeof *b->tree_style))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph's inline boxes", NULL);
  }
  /* 0: the boxes before the ellipsis and the first pieces of those around it; 1: the ellipsis's box and the second
     pieces; 2: the boxes after it. */
  for (int pass = 0; pass < 3; pass++) {
    size_t g = 0;
    if (pass == 1 && m != SIZE_MAX) {
      GLAYINLINE_InlineBox * x = &h->boxes[h->box_count];
      GMARK_CSS_Flow f = gmark_css_computed_flow(b->mark->style);
      x->parent = 0;
      x->start = b->info[m].start;
      x->end = mbe = b->info[m].end + b->mark->spaces;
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
      if ((r = loose_flush(p, i, pass, &g, m, mbe, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!in_tree(env, e) || !pass_takes(pass, side)) {
        continue;
      }
      x = &h->boxes[h->box_count];
      x->parent = anon_holder(b, elem_piece(b, e->parent, e->in, pass), e->first, e->empty ? e->first : e->last + 1, pass);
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
          x->wrap_before = GLAYINLINE_WRAP_BREAK_AUTO;
          x->white_space_trim &= ~TRIM_AT_START;
        }
        else {
          x->end = b->info[m].start;
          x->edge_end = e->cloned ? x->edge_end : 0;
          x->wrap_after = GLAYINLINE_WRAP_BREAK_AUTO;
          x->white_space_trim &= ~TRIM_AT_END;
        }
      }
      b->tree_elem[h->box_count] = i;
      b->tree_contents[h->box_count] = SIZE_MAX;
      b->tree_style[h->box_count] = e->style;
      *(second ? &e->tree2 : &e->tree) = ++h->box_count;
    }
    if ((r = loose_flush(p, SIZE_MAX, pass, &g, m, mbe, clamped, error)) != GLAY_OK) {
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
    return fail(error, GLAY_ERR_OOM, "Out of memory choosing a paragraph's hyphenation patterns", NULL);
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
   box has its parent's. */
static GLAY_Result text_rules_make(Para * p, const GMARK_CSS_Computed_Style * ls, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  GLAYINLINE_TextRules root;
  const GLAYINLINE_TextRules ** in;
  if (!h->box_count) {
    return GLAY_OK;
  }
  if (!(in = (const GLAYINLINE_TextRules **)glay__text_store_alloc(&h->store, h->box_count * sizeof *in))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's inline boxes' text rules", NULL);
  }
  rules_of(p, ls, &root);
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
    rules_of(p, s, &own);
    if (!glay__text_rules_equal(&own, up)) {
      GLAYINLINE_TextRules * kept = (GLAYINLINE_TextRules *)glay__text_store_alloc(&h->store, sizeof *kept);
      if (!kept) {
        return fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's inline boxes' text rules", NULL);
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
    for (const GLAY_Box * k = glay__inflow_first(parent); k && k != b; k = glay__inflow_next(k)) {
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
    h->leaders = (Leader *)grow(a, h->leaders, &h->leader_cap, h->leader_count + 1, sizeof *h->leaders, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    l = &h->leaders[h->leader_count];
    memset(l, 0, sizeof *l);
    t = glay_box_text(b->info[i].box, &n);
    if (!(l->text = (char *)a->malloc_fn(a->ctx, n ? n : 1))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping a leader's string", NULL);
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
    alone_options(&po);
    po.white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES;
    if ((r = lay_alone(a, strut, &po, l->text, l->length, &l->paragraph, &l->layout, &ob->advance, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result paragraph_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const FirstLine * first, const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, Para * p, bool * clamped,
    GLAY_Error * error) {
  double letter_size = pl ? pl->size : 0;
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
  read_size(env, ls, &p->b.root_size, clamped);
  p->b.clamped = clamped;
  p->b.root_style = ls;
  p->b.root_box = box;
  p->b.atoms = atoms;
  p->b.atom_count = atom_count;
  p->b.pass = pass;
  p->b.letter_size = letter_size;
  p->b.letter_edges = pl && pl->edges;
  p->b.letter_room = pl && letter_size == 0 ? pl->room : INFINITY;
  p->b.indent_basis = indent_basis;
  if (letter_size > 0) {
    /* An initial letter's own paragraph: the letter is its first box, and holds no initial letter of its own (CSS
       Inline 3, Applicability: the boxes in it are not first-most). */
    p->b.letter.on = true;
    r = collect_run(&p->b, box, box, SIZE_MAX, NULL, error);
    while (r == GLAY_OK && p->b.ocount) {
      contents_close(&p->b);
    }
  }
  else {
    r = collect(&p->b, box, error);
  }
  if (r == GLAY_OK) {
    r = mark_finish(&p->b, error);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  if (p->b.atom_next != atom_count) {
    r = fail(error, GLAY_ERR_INTERNAL, "An atomic inline its paragraph does not hold was laid out", NULL);
    goto done;
  }
  h = p->h = holder_new(a);
  if (!h) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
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
    r = fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph", NULL);
    goto done;
  }
  p->b.text = NULL;
  for (size_t i = 0; i < p->b.count; i++) {
    objects += p->b.info[i].marker != NULL || p->b.info[i].initial || p->b.info[i].ruby_empty || p->b.info[i].leader;
  }
  objects += atom_count;
  h->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->spans);
  h->objects = (GLAYINLINE_InlineObject *)a->calloc_fn(a->ctx, objects ? objects : 1, sizeof *h->objects);
  h->span_boxes = (const GLAY_Box **)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->span_boxes);
  h->meta = (SpanMeta *)a->calloc_fn(a->ctx, p->b.count ? p->b.count : 1, sizeof *h->meta);
  h->meta_count = p->b.count;
  h->first_line = p->b.first != NULL;
  if (!h->spans || !h->objects || !h->span_boxes || !h->meta) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory building a paragraph", NULL);
    goto done;
  }
  /* The root inline box's style, the strut's; an initial letter is sized against it. */
  if ((r = text_style(env, ls, &h->strut, clamped, error)) != GLAY_OK ||
      (r = text_props(env, ls, glay__inline_lang(env, box), &h->strut, &h->store, error)) != GLAY_OK) {
    goto done;
  }
  letter_sized(p, &h->strut);
  if (p->b.letter.on && letter_size == 0) {
    /* The text is the paragraph's own (collect() put the letter's object in it), which the letter's span reads. */
    p->b.text = h->text;
    r = p->b.letter.atomic ? atomic_letter_make(p, ls, &h->strut, clamped, error) : initial_make(p, ls, &h->strut, clamped, error);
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
        if ((r = text_style(env, p->b.info[i].style, &base, clamped, error)) != GLAY_OK ||
            (r = text_props(env, p->b.info[i].style, lang, &base, &h->store, error)) != GLAY_OK) {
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
        read_size(env, bs, &size, clamped);
        read_line_height(env, bs, size, &lh, clamped);
        ts->box_bounds = lh.kind != GLAYINLINE_LINE_HEIGHT_NORMAL;
      }
      /* `line-padding` is the innermost inline box's (CSS Text 4, #line-padding), and `line-fit-edge` an inline box's
         "and so for the spans in one", the root inline box's being leading (CSS Inline 3, 4.1). */
      {
        const GLAYINLINE_TextStyle * from = owner == SIZE_MAX ? &h->strut : NULL;
        GLAYINLINE_TextStyle * of = &ts[0];
        const GMARK_CSS_Computed_Style * os = owner == SIZE_MAX ? p->b.root_style : p->b.elems[owner].style;
        of->line_padding = from ? from->line_padding : glay__text_line_padding(&env->t, os);
        of->line_fit_over = of->line_fit_under = GLAYINLINE_TEXT_EDGE_LEADING;
        if (owner != SIZE_MAX) {
          line_fit(env, os, &of->line_fit_over, &of->line_fit_under);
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
        GLAYINLINE_UnicodeBidi k = bidi_kind(env, p->b.elems[x].style);
        if (k != GLAYINLINE_UNICODE_BIDI_NORMAL) {
          ts->unicode_bidi = k;
          ts->direction = span_direction(p->b.elems[x].style);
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
      if (vertical_flow(flow)) {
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
        r = atom_object(&p->b, &p->b.atoms[p->b.info[i].atom], span_parent(&p->b, i), span_parent_size(&p->b, i),
            &p->b.info[i].own_shift, ts, &h->objects[o++], error);
        if (r != GLAY_OK) {
          goto done;
        }
      }
      else if (p->b.info[i].marker) {
        r = marker_object(&p->b, i, ts, &h->objects[o++], error);
        if (r != GLAY_OK) {
          goto done;
        }
      }
      else if (p->b.info[i].leader) {
        if ((r = leader_object(&p->b, i, ts, &h->objects[o++], clamped, error)) != GLAY_OK) {
          goto done;
        }
        ts->inline_object = &h->objects[o - 1];
      }
      else if (p->b.info[i].ruby_empty) {
        if ((r = empty_base_object(&p->b, p->b.info[i].style, &h->objects[o], clamped, error)) != GLAY_OK) {
          goto done;
        }
        ts->inline_object = &h->objects[o++];
      }
    }
  }
  if ((r = boxes_make(p, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = decorations_make(p, error)) != GLAY_OK) {
    goto done;
  }
  memset(&p->po, 0, sizeof p->po);
  p->po.boxes = h->boxes;
  p->po.box_count = h->box_count;
  read_white_space(env, ls, &p->ws);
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
        read_white_space(env, p->b.elems[si->owner].style, &w);
      }
      si->ws = w.collapse;
    }
    for (size_t k = 0; k < h->box_count; k++) {
      WhiteSpace w;
      if (p->b.tree_contents[k] != SIZE_MAX) {
        w = p->b.contents[p->b.tree_contents[k]].ws;
      }
      else if (p->b.tree_style[k]) {
        read_white_space(env, p->b.tree_style[k], &w);
      }
      else {
        continue; /* an anonymous ruby box's is its parent's (anon_emit()) */
      }
      h->boxes[k].has_white_space = true;
      h->boxes[k].white_space_collapse = w.collapse;
      h->boxes[k].no_wrap = w.no_wrap;
    }
  }
  {
    bool hanging = false, each = false;
    /* (An initial letter broken into lines is aligned in them as its block container's lines are: `text-align` applies
       to block containers, and the letter's own value, inherited or not, does nothing.) */
    read_align(env, pl && pl->edges && pl->block ? pl->block : cs, &p->po.align, &p->po.align_last);
    p->po.justify_last = p->po.align_last == GLAYINLINE_ALIGN_LAST_JUSTIFY;
    read_indent(env, cs, indent_basis, &p->po.text_indent, &hanging, &each, clamped);
    p->po.hanging_indent = hanging;
    p->po.indent_each_line = each;
  }
  /* CSS Writing Modes 4, 2.2: the block container's `direction`, and its `unicode-bidi`, which on a block does something
     only as an override (round the text of each of its bidi paragraphs) or as `plaintext` (each bidi paragraph's
     direction found from its own text by UAX #9 P2 and P3, and each line's from its paragraph, CSS Text 3, 7.3:
     GLAYINLINE_Line::rtl). Under `text-orientation: upright` the used direction is `ltr` and every character is strong
     left to right (5.1), where `plaintext` finds left to right as `normal` does. */
  p->po.direction = gmark_css_flow_used_direction(flow) == GMARK_CSS_DIRECTION_RTL ? GFNT_BIDI_RTL : GFNT_BIDI_LTR;
  p->po.unicode_bidi = bidi_kind(env, cs);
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
  p->po.strut_style = &h->strut;
  p->po.font_provider = env->fonts.provider;
  if (env->has_fonts) {
    p->po.presentation_provider.ctx = env;
    p->po.presentation_provider.face_for = presentation_face;
  }
  /* CSS Writing Modes 4, 3 and 5.1: the block container's writing mode and text orientation (the latter only matters in
     a vertical mode; a span's own is set on the span above). */
  p->po.writing_mode = inline_writing_mode(flow);
  p->po.device_pixel_ratio = env->dpr;
  /* css-ruby-1: `line-height` does not apply to an annotation, and the browsers hold it and the base it stands over each to
     the em box, where the face's content area is more (GLAYINLINE_ParagraphOptions::ruby_em_leading). */
  p->po.ruby_em_leading = true;
  p->po.text_orientation = text_orientation_of(flow);
  /* CSS Inline 3, 4.1: the block container's dominant baseline, its root inline box's and each line's. */
  p->po.dominant_baseline = dominant_of(env, cs);
  /* The text properties a paragraph takes (text.c): its block container's; the hyphenation patterns each span's language's
     (hyphenators_make()). */
  {
    GLAY_TextZone * zone = (GLAY_TextZone *)glay__text_store_alloc(&h->store, sizeof *zone);
    if (!zone) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory making a paragraph's hyphenation zone", NULL);
      goto done;
    }
    glay__text_paragraph(&env->t, cs, ls, &h->strut, zone, &p->po);
  }
  /* A `display: contents` element's box (boxes_make()) generates nothing: the style of the box it is in, whose metrics
     what is in it is aligned against, unshifted on that box's baseline, with no control of its own. */
  for (size_t k = 0; k < h->box_count; k++) {
    if (p->b.tree_contents[k] != SIZE_MAX) {
      GLAYINLINE_InlineBox * x = &h->boxes[k];
      x->style = x->parent ? h->boxes[x->parent - 1].style : h->strut;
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
    /* Laid out as `stable` (ellipsis_make()); with the mark in, a balanced paragraph is layout-inline's to break as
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
  if ((r = emphasis_make(p, error)) != GLAY_OK || (r = ruby_make(p, clamped, error)) != GLAY_OK) {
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
  {
    /* A paragraph of no characters still has one span; the root's style sets it. */
    GLAYINLINE_TextSpan none;
    memset(&none, 0, sizeof none);
    none.style = h->strut;
    if ((lr = glayinline_paragraph_create(h->text, p->b.length, p->b.count ? h->spans : &none, p->b.count ? p->b.count : 1, &p->po, a,
            &h->paragraph, &ie)) != GLAYINLINE_OK) {
      r = to_glay(lr, &ie, error);
      goto done;
    }
  }
  if (env->presentation_failed != GLAY_OK) {
    r = fail(error, env->presentation_failed, "The fonts table could not be asked for the generic family emoji", "fonts");
    env->presentation_failed = GLAY_OK;
    goto done;
  }
  if (env->sa_failed) {
    /* The segmenter ran out of memory while the paragraph was made (its provider is read then and not after), and
       answered "no break" for the rest of the run: a paragraph missing breaks is not laid out. */
    env->sa_failed = false;
    r = fail(error, GLAY_ERR_OOM, "Out of memory segmenting Thai, Lao, Khmer or Myanmar text into words", NULL);
    goto done;
  }
  r = GLAY_OK;
done:
  return r;
}

static void paragraph_free(const GLAY_Allocator * a, Para * p) {
  if (p->b.letter.para) {
    paragraph_free(a, p->b.letter.para);
    a->free_fn(a->ctx, p->b.letter.para);
    p->b.letter.para = NULL;
  }
  if (p->b.letter.wrap_para) {
    paragraph_free(a, p->b.letter.wrap_para);
    a->free_fn(a->ctx, p->b.letter.wrap_para);
    p->b.letter.wrap_para = NULL;
  }
  holder_release(p->b.letter.only[0]);
  holder_release(p->b.letter.only[1]);
  holder_release(p->b.letter.mark_cut);
  if (p->b.letter.mark_para) {
    paragraph_free(a, p->b.letter.mark_para);
    a->free_fn(a->ctx, p->b.letter.mark_para);
  }
  for (size_t i = 0; p->fit && i < p->fit_count; i++) {
    holder_release(p->fit[i]);
  }
  a->free_fn(a->ctx, p->fit);
  a->free_fn(a->ctx, p->factor);
  p->fit = NULL;
  p->factor = NULL;
  p->fit_count = 0;
  holder_release(p->h);
  p->h = NULL;
  holder_release(p->b.letter.h);
  p->b.letter.h = NULL;
  a->free_fn(a->ctx, p->b.text);
  a->free_fn(a->ctx, p->b.info);
  a->free_fn(a->ctx, p->b.elems);
  a->free_fn(a->ctx, p->b.tree_elem);
  a->free_fn(a->ctx, p->b.tree_contents);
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
    ruby_ann_free(a, &p->b.ruby[i]);
  }
  a->free_fn(a->ctx, p->b.ruby);
  memset(&p->b, 0, sizeof p->b);
}

/* The line boxes a paragraph is laid into: the content box's inline size, less an initial letter's exclusion beside the
   lines its margin box reaches after the first (the first holds the letter itself). Block positions are layout-inline's,
   the first line box's top being `first_top`. */
typedef struct Room {
  double width;
  const Letter * letter; /* NULL: none */
  double first_top;
  bool started; /* the first line box has been asked for, and `first_top` is its top as layout-inline holds it */
  bool rtl;
  size_t from; /* where the paragraphs' lines begin: a multi-line initial letter's start (Letter::from), else 0 */
} Room;

static GLAYINLINE_Result room_box(void * ctx, double top, double height, GLAYINLINE_Segment * segments, size_t capacity,
    size_t * count, double * next_top) {
  const Room * room = (const Room *)ctx;
  double take = 0, hint = 0; /* (0: no hint) */
  if (!capacity) {
    return GLAYINLINE_ERR_LIMIT;
  }
  if (!room->started) {
    /* The first box asked for is the first line's, at the flow's top as layout-inline holds it: in its own units,
       which a top that is not a whole number of them is rounded to. Every later line is measured from that, so that a
       first line rounded down or up is not taken for one after it. */
    ((Room *)ctx)->started = true;
    ((Room *)ctx)->first_top = top;
  }
  if (room->letter && room->letter->on && top > room->first_top) {
    double rel = top - room->first_top;
    if (rel < room->letter->bottom && rel + height > room->letter->top) {
      GLAYINLINE_Error ie;
      GLAYINLINE_Result r;
      memset(&ie, 0, sizeof ie);
      /* layout-inline asks of an empty band too (a line of no height): the letter beside its top. */
      if ((r = letter_exclusion(room->letter, rel, height > 0 ? height : 1.0 / 64, false, &take, &ie)) != GLAYINLINE_OK) {
        return r;
      }
      take = take < 0 ? 0 : take > room->width ? room->width : take;
      if (take >= room->width) {
        /* No room beside it: a line goes on below, where there is some, as one beside a float does (CSS 2 §9.5). Under
           `none`, `grid`, a length and `first` (all but the first line, which is not asked here), and for an atomic letter,
           the exclusion beside every band it reaches is its margin box, so that is below it; under `all` its outline's
           reach changes from band to band, and the first band with room is found a unit at a time. */
        double t = room->letter->bottom;
        if (!room->letter->atomic && room->letter->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL) {
          for (t = rel + 1.0 / 64; t < room->letter->bottom; t += 1.0 / 64) {
            double w = 0;
            if ((r = letter_exclusion(room->letter, t, height > 0 ? height : 1.0 / 64, false, &w, &ie)) != GLAYINLINE_OK) {
              return r;
            }
            if (w < room->width) {
              break;
            }
          }
        }
        *count = 0; /* a stretch of no width is no segment */
        *next_top = room->first_top + t;
        return GLAYINLINE_OK;
      }
      /* Room beside it, which may be too short for what comes next: "If a shortened line box is too small to contain any
         content, then the line box is shifted downward ... until either some content fits or there are no more floats"
         (CSS 2 §9.5). The room is the same down to where the exclusion changes: the letter's margin box's bottom, or
         under `all` where its outline's reach does. */
      {
        double t = room->letter->bottom;
        if (!room->letter->atomic && room->letter->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL) {
          for (t = rel + 1.0 / 64; t < room->letter->bottom; t += 1.0 / 64) {
            double w = 0;
            if ((r = letter_exclusion(room->letter, t, height > 0 ? height : 1.0 / 64, false, &w, &ie)) != GLAYINLINE_OK) {
              return r;
            }
            w = w < 0 ? 0 : w > room->width ? room->width : w;
            if (w != take) {
              break;
            }
          }
        }
        hint = room->first_top + t;
      }
    }
  }
  /* No floats until step 7: every other line box is the content box's inline size. */
  segments[0].start = room->rtl ? 0 : take;
  segments[0].width = room->width - take;
  *count = 1;
  *next_top = hint;
  return GLAYINLINE_OK;
}

/* The lines of a block container's inline formatting context, as layout-inline laid them out: one paragraph, or with a
   ::first-line the first line's (`first`, its one line) and the ordinary one's from where it stopped. */
typedef struct Laid {
  Para * first;       /* NULL: none */
  Para * rest;        /* NULL: none (the first line's paragraph held all the text) */
} Laid;

/* Of the lines of `l`, how many ended at hyphenation points one after another up to its last (a line with a hyphen run;
   GLAYINLINE_ParagraphOptions::hyphenate_limit_lines): GLAYINLINE_FlowOptions::hyphenated_lines_before for a flow that
   goes on after them. */
static size_t hyphen_run(const GLAYINLINE_Layout * l) {
  size_t run = 0;
  for (size_t k = l->line_count; k-- > 0; run++) {
    bool hyphen = false;
    for (size_t j = 0; j < l->lines[k].run_count && !hyphen; j++) {
      hyphen = l->lines[k].runs[j].hyphen;
    }
    if (!hyphen) {
      return run;
    }
  }
  return run;
}

/* Lay `o` (and `f`, the first line's twin, when given) out into `room` from `top`; the first line's paragraph's line ends
   at byte `stop` when that is not 0 (the block overflow ellipsis on it, ellipsis_make()). */
static GLAY_Result lay_paragraphs(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error) {
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  memset(&ie, 0, sizeof ie);
  memset(&fo, 0, sizeof fo);
  memset(out, 0, sizeof *out);
  fo.boxes = room_box;
  fo.ctx = room;
  fo.top = top;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  room->first_top = top;
  room->started = false;
  /* After a multi-line initial letter's lines before its last, from the letter, its last line being the first line
     (letter_only_make()). */
  fo.start_byte = room->from;
  o->start_byte = room->from;
  o->end_byte = o->line_base = o->hyph_before = 0;
  o->after_break = false;
  o->top = top;
  if (f) {
    f->start_byte = room->from;
    f->end_byte = f->line_base = f->hyph_before = 0;
    f->after_break = false;
    f->top = top;
  }
  if (!f) {
    if ((lr = glayinline_paragraph_layout_boxes(o->h->paragraph, &fo, &o->h->layout, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
    o->h->laid_out = true;
    out->rest = o;
  }
  else {
    /* CSS Pseudo 4, 2.4: the first line in its own style, as long as it is in that style. layout-inline chooses where it
       stops (greedy, or with the ordinary paragraph's balance or pretty), and the ordinary paragraph goes on from there
       as its second line. */
    size_t stop = 0;
    if ((lr = glayinline_first_line_stop(f->h->paragraph, o->h->paragraph, &fo, &stop, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
    if (stop >= f->b.length || stop <= room->from) {
      if ((lr = glayinline_paragraph_layout_boxes(f->h->paragraph, &fo, &f->h->layout, &ie)) != GLAYINLINE_OK) {
        return to_glay(lr, &ie, error);
      }
      f->h->laid_out = true;
      out->first = f;
    }
    else {
      GLAYINLINE_FlowOptions ff = fo;
      ff.end_byte = stop;
      f->end_byte = stop;
      if ((lr = glayinline_paragraph_layout_boxes(f->h->paragraph, &ff, &f->h->layout, &ie)) != GLAYINLINE_OK) {
        return to_glay(lr, &ie, error);
      }
      f->h->laid_out = true;
      out->first = f;
      if (f->h->layout.stopped_by_budget) {
        return fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
      }
      fo.start_byte = stop;
      fo.line_base = f->h->layout.line_count;
      fo.hyphenated_lines_before = hyphen_run(&f->h->layout);
      /* Below the first line's paragraph's lines: their block sizes after the top (in a column layout-inline's x is not
         the flow's block position; it is measured from the paragraph's far edge in vertical-rl). */
      fo.top = top;
      for (size_t k = 0; k < f->h->layout.line_count; k++) {
        fo.top += line_thickness(o->b.flow, &f->h->layout.lines[k]);
      }
      o->start_byte = fo.start_byte;
      o->line_base = fo.line_base;
      o->hyph_before = fo.hyphenated_lines_before;
      o->after_break = f->h->layout.line_count && f->h->layout.lines[f->h->layout.line_count - 1].last;
      o->top = fo.top;
      if ((lr = glayinline_paragraph_layout_boxes(o->h->paragraph, &fo, &o->h->layout, &ie)) != GLAYINLINE_OK) {
        return to_glay(lr, &ie, error);
      }
      o->h->laid_out = true;
      out->rest = o;
    }
  }
  if ((out->first && out->first->h->layout.stopped_by_budget) || (out->rest && out->rest->h->layout.stopped_by_budget)) {
    return fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
  }
  return GLAY_OK;
}

/* One line of `p` (`li`, `l`) laid again at its text-fit factor `*factor`, as a paragraph of its own: the same text in
   the same spans at their sizes times the factor (an inline object keeps its own; the strut's is scaled with the text,
   being the root inline box's font), laid as a flow of one line from the line's first byte to its last into the same room,
   with the paragraph's alignment, justification included, applied to it there (glayinline_layout_text_fit()). The
   factor fills the room exactly in real arithmetic, and the glyph advances at the scaled size are on layout-inline's grid,
   so the text can come out a grid step over and wrap: the factor then comes down by a thousandth until it is one line. */
static GLAY_Result fit_line(Para * p, size_t li, const GLAYINLINE_Line * l, Room * room, double * factor, Holder ** out,
    GLAY_Error * error) {
  Holder * h = p->h;
  const GLAY_Allocator * a = h->a;
  GLAYINLINE_ParagraphOptions po = p->po;
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK;
  Holder * fh;
  *out = NULL;
  for (int attempt = 0; attempt < 16; attempt++) {
    double f = *factor;
    if (!(fh = holder_new(a))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
    }
    fh->text = h->text;
    fh->text_length = h->text_length;
    fh->objects = h->objects;
    fh->decos = h->decos;
    fh->deco_start = h->deco_start;
    fh->deco_spans = h->deco_spans;
    fh->span_boxes = h->span_boxes;
    fh->span_box_count = h->span_box_count;
    fh->base = h;
    gcu_atomic_size_fetch_add(&h->refs, 1);
    if (!(fh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count, sizeof *fh->spans))) {
      holder_release(fh);
      return fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
    }
    memcpy(fh->spans, h->spans, p->b.count * sizeof *fh->spans);
    for (size_t i = 0; i < p->b.count; i++) {
      if (!fh->spans[i].style.inline_object) {
        fh->spans[i].style.size *= f;
      }
    }
    fh->strut = h->strut;
    fh->strut.size *= f;
    po.strut_style = &fh->strut;
    if (h->box_count) {
      if (!(fh->boxes = (GLAYINLINE_InlineBox *)a->calloc_fn(a->ctx, h->box_count, sizeof *fh->boxes))) {
        holder_release(fh);
        return fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
      }
      memcpy(fh->boxes, h->boxes, h->box_count * sizeof *fh->boxes);
      for (size_t i = 0; i < h->box_count; i++) {
        fh->boxes[i].style.size *= f;
      }
      fh->box_count = h->box_count;
      po.boxes = fh->boxes;
    }
    memset(&ie, 0, sizeof ie);
    if ((lr = glayinline_paragraph_create(fh->text, p->b.length, fh->spans, p->b.count, &po, a, &fh->paragraph, &ie)) !=
        GLAYINLINE_OK) {
      holder_release(fh);
      return to_glay(lr, &ie, error);
    }
    memset(&fo, 0, sizeof fo);
    fo.boxes = room_box;
    fo.ctx = room;
    fo.top = l->box.y;
    fo.start_byte = l->start;
    fo.end_byte = l->end >= p->b.length ? 0 : l->end;
    fo.line_base = p->line_base + li;
    /* No GLAYINLINE_FlowOptions::hyphenated_lines_before: the line ends where the paragraph, under its
       hyphenate-limit-lines, ended it, and a count could only forbid that end, which the paragraph already kept. */
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    if ((lr = glayinline_paragraph_layout_boxes(fh->paragraph, &fo, &fh->layout, &ie)) != GLAYINLINE_OK) {
      holder_release(fh);
      return to_glay(lr, &ie, error);
    }
    fh->laid_out = true;
    if (fh->layout.stopped_by_budget) {
      holder_release(fh);
      return fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
    }
    if (fh->layout.line_count == 1) {
      *out = fh;
      return GLAY_OK;
    }
    holder_release(fh);
    *factor = f * 0.999;
  }
  return fail(error, GLAY_ERR_INTERNAL, "layout-inline did not set a text-fit line on one line at its factor", "layout-inline");
}

/* CSS Text 5 `text-fit` on the block container `cs`, measured on `p`, one of its paragraphs as lay_paragraphs() laid it:
   each line's factor from layout-inline (`p->factor`, `*on` true; false where text-fit is off), measured on the paragraph
   laid without justification in the same flow (a justified line has used its room). Off where the room depends on the
   block position: with an initial letter (and floats, from step 7). */
static GLAY_Result fit_measure(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * cs, Para * p, Room * room,
    GLAYINLINE_TextFitScope * scope_out, bool * on, GLAY_Error * error) {
  Holder * h = p->h;
  const GLAY_Allocator * a = h->a;
  GLAYINLINE_TextFitMode mode;
  GLAYINLINE_TextFitScope scope;
  double limit = 0;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK;
  GLAYINLINE_Paragraph * plain = NULL;
  GLAYINLINE_Layout plain_layout;
  const GLAYINLINE_Paragraph * mp = h->paragraph;
  const GLAYINLINE_Layout * ml = &h->layout;
  size_t n = h->layout.line_count, count = 0;
  GLAY_Result r = GLAY_OK;
  *on = false;
  if (!glay__text_fit(&env->t, cs, &mode, &scope, &limit) || !n || !p->b.count || room->letter) {
    return GLAY_OK;
  }
  *scope_out = scope;
  memset(&ie, 0, sizeof ie);
  memset(&plain_layout, 0, sizeof plain_layout);
  if (p->po.align == GLAYINLINE_ALIGN_JUSTIFY) {
    GLAYINLINE_ParagraphOptions po = p->po;
    GLAYINLINE_FlowOptions fo;
    po.align = GLAYINLINE_ALIGN_START;
    po.align_last = GLAYINLINE_ALIGN_LAST_AUTO;
    po.justify_last = false;
    memset(&fo, 0, sizeof fo);
    fo.boxes = room_box;
    fo.ctx = room;
    fo.top = p->top;
    fo.start_byte = p->start_byte;
    fo.end_byte = p->end_byte;
    fo.line_base = p->line_base;
    fo.hyphenated_lines_before = p->hyph_before;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    if ((lr = glayinline_paragraph_create(h->text, p->b.length, h->spans, p->b.count, &po, a, &plain, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
    if ((lr = glayinline_paragraph_layout_boxes(plain, &fo, &plain_layout, &ie)) != GLAYINLINE_OK) {
      glayinline_paragraph_free(plain);
      return to_glay(lr, &ie, error);
    }
    if (plain_layout.line_count != n) {
      r = fail(error, GLAY_ERR_INTERNAL, "layout-inline broke a paragraph's lines differently without justification", "layout-inline");
      goto done;
    }
    mp = plain;
    ml = &plain_layout;
  }
  if (!(p->factor = (double *)a->calloc_fn(a->ctx, n, sizeof *p->factor)) ||
      !(p->fit = (Holder **)a->calloc_fn(a->ctx, n, sizeof *p->fit))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory fitting a paragraph's lines", NULL);
    goto done;
  }
  p->fit_count = n;
  if ((lr = glayinline_layout_text_fit(mp, ml, mode, scope, limit, p->factor, n, &count)) != GLAYINLINE_OK) {
    r = to_glay(lr, &ie, error);
    goto done;
  }
  if (count != n) {
    r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a text-fit factor count other than the line count", "layout-inline");
    goto done;
  }
  *on = true;
done:
  if (plain) {
    glayinline_layout_free(&plain_layout);
    glayinline_paragraph_free(plain);
  }
  return r;
}

/* Each line of `p` whose factor (fit_measure()) is not 1 laid again at it (fit_line()). */
static GLAY_Result fit_apply(Para * p, Room * room, GLAY_Error * error) {
  Holder * h = p->h;
  const GLAY_Allocator * a = h->a;
  bool any = false;
  GLAY_Result r = GLAY_OK;
  for (size_t li = 0; li < p->fit_count && r == GLAY_OK; li++) {
    const GLAYINLINE_Line * l = &h->layout.lines[li];
    if (p->factor[li] == 1 || !(p->factor[li] > 0) || l->start >= l->end || phantom(&p->b, h->text, l)) {
      p->factor[li] = 1; /* a factor of 0 (fixed parts overflow) has no text to set: it is left as laid */
      continue;
    }
    r = fit_line(p, li, l, room, &p->factor[li], &p->fit[li], error);
    any = true;
  }
  if (r == GLAY_OK && !any) {
    a->free_fn(a->ctx, p->fit);
    a->free_fn(a->ctx, p->factor);
    p->fit = NULL;
    p->factor = NULL;
    p->fit_count = 0;
  }
  return r;
}

/* CSS Text 5 `text-fit` on the block container `cs` of the lines `laid` holds: its first line's paragraph, when it has a
   ::first-line, and the ordinary one. The two are one block's lines: under `consistent` "all lines in the container are
   scaled with a single scaling factor", the smallest of both; under `per-line` the first line is not scaled where it is
   the block's last or ends at a forced break, which layout-inline reads from its line, laid to where the ordinary
   paragraph goes on. */
static GLAY_Result fit_lines(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * cs, const Laid * laid, Room * room,
    GLAY_Error * error) {
  Para * ps[2] = {laid->first, laid->rest};
  bool on[2] = {false, false};
  GLAYINLINE_TextFitScope scope = GLAYINLINE_TEXT_FIT_CONSISTENT;
  double least = INFINITY;
  GLAY_Result r;
  for (int i = 0; i < 2; i++) {
    if (ps[i] && (r = fit_measure(env, cs, ps[i], room, &scope, &on[i], error)) != GLAY_OK) {
      return r;
    }
  }
  if (scope == GLAYINLINE_TEXT_FIT_CONSISTENT) {
    for (int i = 0; i < 2; i++) {
      for (size_t li = 0; on[i] && li < ps[i]->fit_count; li++) {
        least = ps[i]->factor[li] < least ? ps[i]->factor[li] : least;
      }
    }
    for (int i = 0; i < 2; i++) {
      for (size_t li = 0; on[i] && li < ps[i]->fit_count; li++) {
        ps[i]->factor[li] = least;
      }
    }
  }
  for (int i = 0; i < 2; i++) {
    if (on[i] && (r = fit_apply(ps[i], room, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The fragments of the inline boxes on line `v` of paragraph `b` (held by `h`), from Elem `from` on, added to
   `line_builder`: for each, its logically first and last runs, and the boxes with a piece on it and those they are in
   (an empty box has no run). An initial letter's are its own (letter_on_line()). */
static GLAY_Result boxes_on_line(Build * b, const LineView * v, size_t from, double content_px,
    GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const GLAYINLINE_Line * l = v->line;
  GLAY_Result r = GLAY_OK;
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    for (size_t x = b->info[run->span].owner; x != SIZE_MAX; x = b->elems[x].parent) {
      Elem * e = &b->elems[x];
      if (e->rf == SIZE_MAX || run->start < l->runs[e->rf].start) {
        e->rf = k;
      }
      if (e->rl == SIZE_MAX || (l->runs[e->rl].hanging && !run->hanging) ||
          (run->hanging == l->runs[e->rl].hanging && run->start > l->runs[e->rl].start)) {
        e->rl = k;
      }
    }
  }
  for (size_t k = 0; k < l->box_count; k++) {
    size_t x = l->boxes[k].box < b->tree_count ? b->tree_elem[l->boxes[k].box] : SIZE_MAX;
    for (; x != SIZE_MAX && !b->elems[x].on_line; x = b->elems[x].parent) {
      b->elems[x].on_line = true;
    }
  }
  LineView indexed = *v;
  size_t * pieces = NULL;
  if (l->box_count || b->tree_count) {
    if (l->box_count > SIZE_MAX / sizeof *pieces - b->tree_count ||
        !(pieces = (size_t *)b->a->calloc_fn(b->a->ctx, b->tree_count + l->box_count, sizeof *pieces))) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory placing a line's inline boxes", NULL);
    }
    else {
      size_t * next = pieces + b->tree_count;
      for (size_t k = l->box_count; k-- > 0;) {
        if (l->boxes[k].box < b->tree_count) {
          next[k] = pieces[l->boxes[k].box];
          pieces[l->boxes[k].box] = k + 1;
        }
      }
      indexed.piece_first = pieces;
      indexed.piece_next = next;
    }
  }
  for (size_t x = from; x < b->ecount && r == GLAY_OK; x++) {
    const Elem * e = &b->elems[x];
    if ((e->rf != SIZE_MAX || e->on_line) && !e->initial) {
      r = box_on_line(b, x, &indexed, content_px, line_builder, error);
    }
  }
  b->a->free_fn(b->a->ctx, pieces);
  for (size_t x = 0; x < b->ecount; x++) {
    b->elems[x].rf = b->elems[x].rl = SIZE_MAX;
    b->elems[x].on_line = false;
  }
  return r;
}

/* The nearest sticky inline box around `box`, inside `stop`; NULL for none. */
static const GLAY_Box * sticky_around(const Build * b, const GLAY_Box * stop, const GLAY_Box * box, uint64_t pass) {
  const GLAY_Box * up = glay_box_parent(box), * x, * found = NULL;
  for (x = up; x && x != stop && glay__inline_level(b->env, x); x = glay_box_parent(x)) {
    const GLAY_AncestorMemo * m = glay__box_memo(x);
    if (m->sticky_pass == pass) {
      found = m->sticky;
      break;
    }
    if (!glay_box_anonymous(x) &&
        glay__position(b->env->flow, (const GMARK_CSS_Computed_Style *)glay_box_style(x)) == GLAY_POSITION_STICKY) {
      found = x;
      break;
    }
  }
  for (const GLAY_Box * y = up; y != x; y = glay_box_parent(y)) {
    GLAY_AncestorMemo * m = glay__box_memo(y);
    m->sticky_pass = pass;
    m->sticky = found;
  }
  return found;
}

/* Marks child `i` of the line `fb`, of `box`, where it or an inline box it is in is sticky: its own constraint, and the
   shift of the innermost sticky inline box around it, whose fragment on the line came before it. The children before it
   have noted their indices at their boxes under `pass`. */
static GLAY_Result mark_line_sticky(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, size_t i,
    const GLAY_Box * box, uint64_t pass, GLAY_Error * error) {
  GLAY_Result r;
  const GLAY_Box * around = sticky_around(b, stop, box, pass);
  GLAY_AncestorMemo * m;
  if (around && glay__box_memo(around)->at_pass == pass &&
      (r = glay__fragment_builder_follow_sticky(fb, i, glay__box_memo(around)->at, error)) != GLAY_OK) {
    return r;
  }
  m = glay__box_memo(box);
  m->at_pass = pass;
  m->at = i;
  /* A text run's style is its element's, none of whose box properties are its own. */
  return glay_box_anonymous(box) || glay_box_mode(box) == &b->env->text_mode ? GLAY_OK
      : glay__mark_sticky(b->env->flow, b->a, (const GMARK_CSS_Computed_Style *)glay_box_style(box), b->env->inset.flow,
            b->env->inset.inline_size, glay_box_mode(box) == &b->env->inline_mode, fb, i, NULL, b->clamped, error);
}

/* The fragments `fb` holds that `position: relative` moves (CSS Positioned Layout 3, 3.3): each by its box's insets and
   those of the inline boxes it is in, up to `stop`. The text of a moved inline box goes with it. */
static GLAY_Result move_relative(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, GLAY_Error * error) {
  uint64_t pass = 0;
  for (size_t i = 0; i < glay__fragment_builder_child_count(fb); i++) {
    GLAY_LogicalOffset at, d = {glay_unit_zero(), glay_unit_zero()};
    const GLAY_Box * box = glay_fragment_box(glay__fragment_builder_child(fb, i, &at));
    GLAY_Result r;
    if (!box) {
      continue;
    }
    if (!pass) {
      pass = glay__box_new_pass(box);
    }
    if ((r = glay__relative_chain(b->env->flow, b->env, box, stop, &b->env->inset, pass, &d, b->clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_move_child(fb, i, d, b->clamped);
    if (!glay_box_anonymous(box) && glay_box_style(box)) {
      GLAY_Unit inset[4];
      unsigned sides = 0;
      if ((r = glay__used_relative_insets(b->env->flow, (const GMARK_CSS_Computed_Style *)glay_box_style(box),
               &b->env->inset, &sides, inset, b->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (sides) {
        glay__fragment_builder_set_child_insets(fb, i, sides, inset);
      }
    }
    if ((r = mark_line_sticky(b, stop, fb, i, box, pass, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The offsets `position: relative` gives the text of line `ref` (CSS Positioned Layout 3, 3.3), up to `stop`. */
static GLAY_Result move_runs(const Build * b, const GLAY_Box * stop, LineRef * ref, GLAY_Error * error) {
  const Holder * h = ref->h;
  const GLAYINLINE_Line * l;
  uint64_t pass = 0;
  if (!h->span_boxes) {
    return GLAY_OK;
  }
  l = &h->layout.lines[ref->line];
  for (size_t j = 0; j < l->run_count; j++) {
    GLAY_LogicalOffset d = {glay_unit_zero(), glay_unit_zero()};
    const GLAY_Box * box = l->runs[j].span < h->span_box_count ? h->span_boxes[l->runs[j].span] : NULL;
    GLAY_Result r;
    if (!box && h->meta && l->runs[j].span < h->meta_count && h->meta[l->runs[j].span].kind == GLAY_INLINE_SPAN_LEADER) {
      box = h->meta[l->runs[j].span].box; /* a leader's copies are text of its box's, moved with it */
    }
    if (!box) {
      continue;
    }
    if (!pass) {
      pass = glay__box_new_pass(box);
    }
    if ((r = glay__relative_chain(b->env->flow, b->env, box, stop, &b->env->inset, pass, &d, b->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!glay_unit_cmp(d.inline_offset, glay_unit_zero()) && !glay_unit_cmp(d.block_offset, glay_unit_zero())) {
      continue;
    }
    if (!ref->run_moved &&
        !(ref->run_moved = (GLAY_LogicalOffset *)h->a->calloc_fn(h->a->ctx, l->run_count, sizeof *ref->run_moved))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    ref->run_moved[j] = d;
  }
  /* A ruby annotation is moved by its own box and those it is in, which its base's box is not one of. */
  for (size_t i = 0; i < l->annotation_count; i++) {
    const Holder * own = h->base ? h->base : h;
    GLAY_LogicalOffset d = {glay_unit_zero(), glay_unit_zero()};
    size_t index = l->annotations[i].annotation_index;
    const GLAY_Box * box = l->annotations[i].kind == GLAYINLINE_ANNOTATION_RUBY && own->ann_box && index < own->ruby_of_count
                               ? (own->ann_box[index] ? own->ann_box[index] : own->ann_container[index])
                               : NULL;
    GLAY_Result r;
    if (!box) {
      continue;
    }
    if (!pass) {
      pass = glay__box_new_pass(box);
    }
    if ((r = glay__relative_chain(b->env->flow, b->env, box, stop, &b->env->inset, pass, &d, b->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!glay_unit_cmp(d.inline_offset, glay_unit_zero()) && !glay_unit_cmp(d.block_offset, glay_unit_zero())) {
      continue;
    }
    if (!ref->ann_moved &&
        !(ref->ann_moved = (GLAY_LogicalOffset *)h->a->calloc_fn(h->a->ctx, l->annotation_count, sizeof *ref->ann_moved))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    ref->ann_moved[i] = d;
  }
  return GLAY_OK;
}

/* The content of line `li` of an initial letter's own paragraph `lp` (held by `h`) in the letter's fragment `fb`, `width`
   px wide: the inline boxes it is in, each a fragment in its own (CSS Inline 3, 7: "All properties that apply to an
   inline box also apply to an inline initial letter"; their backgrounds and edges are theirs), the atomic inlines and
   the ruby annotations in it. The line's origin is at `dx` along it in the fragment and, in the block axis, where the
   letter's baseline is. Its own box, the paragraph's first, is the fragment. */
static GLAY_Result letter_content(const Build * b, Para * lp, Holder * h, size_t li, double dx, double width, GLAY_FragmentBuilder * fb,
    GLAY_Error * error) {
  const Letter * L = &b->letter;
  const GLAYINLINE_Line * ll = &h->layout.lines[li];
  LineView lv;
  GLAY_Result r;
  memset(&lv, 0, sizeof lv);
  lv.line = ll;
  lv.info = lp->b.info;
  lv.spans = h->spans;
  lv.text = h->text;
  lv.resolution = glayinline_paragraph_resolution(h->paragraph ? h->paragraph : h->base->paragraph);
  lv.scale = 1;
  lv.dbh = h->layout.dominant_baseline_height;
  lp->b.clamped = b->clamped;
  lp->b.frag_dx = dx;
  lp->b.frag_dy = L->baseline - L->box_top - line_axis(lp->b.flow, ll);
  if ((r = boxes_on_line(&lp->b, &lv, 1, width, fb, error)) != GLAY_OK) {
    return r;
  }
  for (size_t k = 0; k < ll->run_count; k++) {
    if (lp->b.info[ll->runs[k].span].atom != SIZE_MAX &&
        (r = atom_on_line(&lp->b, h->spans, ll, &ll->runs[k], width, fb, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = ruby_on_line(&lp->b, h, &lv, width, fb, error)) != GLAY_OK) {
    return r;
  }
  /* The letter's own box moves the whole letter, in its line. */
  return move_relative(&lp->b, b->elems[L->elem].box, fb, error);
}

/* The fragment of an initial letter's line `k` (its lines, Letter::lines; the last is on the first line of the normal
   text, its object run `run` there; the others are each on a line box of their own, letter_only_lines()), on a line
   whose block position is `line_pos` (line_block_pos()) and whose letter's lines begin at `line_top`: its border box,
   where its baseline was put on that line as on the first, carrying its own paragraph's line. */
static GLAY_Result letter_on_line(Build * b, const GLAYINLINE_LineRun * run, size_t k, double content_px,
    double line_top, double line_pos, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const Letter * L = &b->letter;
  const Elem * e = &b->elems[L->elem];
  bool last = k + 1 >= L->lines;
  double left = 0, width = L->box_width, dx = 0;
  double top = line_top + L->box_top;
  double height = L->box_height;
  bool cut = !last && L->mark_cut && k + 1 == L->mark_on;
  Para * lp = last ? L->para : L->wrap_para;
  Holder * h = last ? L->h : cut ? L->mark_cut : L->wrap_para->h;
  size_t li = last ? L->last_line : cut ? 0 : k;
  GLAY_FragmentBuilder * fb = NULL;
  GLAY_Fragment * frag = NULL;
  GLAY_LogicalSize size;
  GLAY_LogicalOffset at;
  GLAY_Unit margin[4];
  LineRef * ref;
  GLAY_Result r;
  if (last) {
    /* Its start margin on the side its own direction names (CSS 2 §8.6), as it was read (enter()), where its start
       edges are on this line (letter_lines()). */
    left = run->pos + (box_far_start(e) ? e->me : (L->start_on ? e->ms : 0)) - (L->kern_far ? 0 : L->kern);
    dx = box_far_start(e) ? e->bpe : (L->start_on ? e->bps : 0);
  }
  else {
    double m[2] = {0, 0};
    if ((r = letter_line_box(b, e, k, &left, &width, &dx, m, b->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (k + 1 == L->mark_on) {
      /* The line a block overflow ellipsis goes on (letter_mark()): the letter's object there is this line's margin
         box, and layout-inline placed it, with the mark after it, as the line's content. */
      left = run->pos + m[0];
    }
  }
  if ((r = glay_fragment_builder_create(b->a, e->box, b->flow, &fb, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(width, &size.inline_size, b->clamped) || !glay_unit_from_measure(height, &size.block_size, b->clamped) ||
      !glay_unit_from_measure((far_start(b->flow) ? content_px - left - width : left) + (last ? letter_justify(b->flow, L) : 0),
          &at.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - line_pos, &at.block_offset, b->clamped)) {
    glay_fragment_builder_discard(fb);
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an initial letter at a position that is not a number", "layout-inline");
  }
  if ((r = glay_fragment_builder_set_size(fb, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if (!(ref = (LineRef *)b->a->calloc_fn(b->a->ctx, 1, sizeof *ref))) {
    glay_fragment_builder_discard(fb);
    return fail(error, GLAY_ERR_OOM, "Out of memory holding an initial letter", NULL);
  }
  ref->h = h;
  ref->line = li;
  b->letter.placed = at;
  b->letter.placed_dx = dx;
  b->letter.placed_width = width;
  gcu_atomic_size_fetch_add(&h->refs, 1);
  glay__fragment_builder_attach(fb, ref, lineref_release);
  if (lp && li < h->layout.line_count && (r = letter_content(b, lp, h, li, dx, width, fb, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if ((r = inline_used(b, e->box, fb, margin, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  glay_fragment_builder_set_clamped(fb, *b->clamped);
  if ((r = glay_fragment_builder_finish(fb, &frag, error)) != GLAY_OK) {
    return r;
  }
  r = glay_fragment_builder_add_child(line_builder, frag, at, error);
  glay_fragment_unref(frag);
  if (r == GLAY_OK) {
    glay__fragment_builder_set_child_margins(line_builder, glay__fragment_builder_child_count(line_builder) - 1, margin);
  }
  return r;
}

/* The fragment of an atomic initial letter (its object run `run` on the first line, whose block position is `line_pos`,
   line_block_pos()): its border box where atomic_letter_make() put it, its start margin on the side the line's direction names, as atom_on_line() places an
   atomic inline. */
static GLAY_Result atomic_letter_on_line(Build * b, const GLAYINLINE_LineRun * run, double content_px,
    double first_top, double line_pos, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const Letter * L = &b->letter;
  const GLAY_InlineAtom * at = &b->atoms[b->info[run->span].atom];
  double left = run->pos + glay_unit_to_px(far_start(b->flow) ? at->margin_inline_end : at->margin_inline_start);
  double right = left + L->text_width;
  double top = first_top + L->baseline - L->ascent;
  GLAY_LogicalOffset where;
  if (!glay_unit_from_measure((far_start(b->flow) ? content_px - right : left) + letter_justify(b->flow, L),
          &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - line_pos, &where.block_offset, b->clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an initial letter at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      atom_used(b, at, line_builder);
    }
    return r;
  }
}

/* ---- line clamping (CSS Overflow 4, `continue`, `max-lines` and `block-ellipsis`) ---- */

/* A line clamp counted through an inline formatting context's lines: what is left of the space's `lines` and `skip`
   (GLAY_LineClamp), the opportunities met before the clamp point, whether it was found, and whether a line has been met. Clamp
   opportunities lie "between consecutive line boxes" (CSS Overflow 4, "clamp opportunities"); a phantom line is not
   there (CSS 2 §9.4.2, "as if it did not exist"), so it is never met. */
typedef struct ClampCount {
  uint32_t lines, skip, passed;
  bool found, have_prev;
} ClampCount;

enum { CLAMP_LINE, CLAMP_PASSED, CLAMP_FOUND };

/* A line that is not phantom, met in order: CLAMP_FOUND when the clamp point is the opportunity before it (or before
   an earlier line: it and every line after it are suppressed), CLAMP_PASSED when there is one and it was passed (once
   the lines are counted out, an opportunity is the clamp point unless `skip` passes it), else CLAMP_LINE; the line then
   counts. The one predicate clamp_plan() and emit_lines() both count with, so the line the ellipsis goes on is the one
   before the line emission suppresses first; block.c counts the opportunities between boxes the same way. */
static int clamp_meet(ClampCount * c) {
  int what = CLAMP_LINE;
  if (c->found) {
    return CLAMP_FOUND;
  }
  if (c->have_prev) {
    if (c->lines == 0 && c->skip == 0) {
      c->found = true;
      return CLAMP_FOUND;
    }
    if (c->lines == 0) {
      c->skip--;
    }
    c->passed++;
    what = CLAMP_PASSED;
  }
  c->have_prev = true;
  if (c->lines) {
    c->lines--;
  }
  return what;
}

/* What emit_lines() does besides placing the lines: the clamp count and what it measures, and `text-overflow`. */
typedef struct Emit {
  bool clamping;
  ClampCount count;
  GLAY_Unit top_pre;      /* the running block position with each line as laid before a block overflow ellipsis */
  GLAY_Unit prev_end;     /* the block-end edge of the last line met, as placed */
  GLAY_Unit prev_end_pre; /* and before its ellipsis (which may shrink it, and "must not cause a reevaluation") */
  GLAY_Unit reach;        /* at the clamp point: prev_end_pre, and prev_end */
  GLAY_Unit clamp_end;
  /* Whether clamp_plan() found the clamp point among these lines; and, where it did not, the block position at which the
     lines of content a block overflow ellipsis displaced begin, where the content ends (`tail_cut`). */
  bool plan_found, tail_cut;
  GLAY_Unit tail_top;
  /* `text-overflow` of the box whose lines these are (CSS Overflow 4: an anonymous block's is its block container's): the
     mark of each slot (GLAY_OverflowMarkSlot), where that box clips, laid out left to right ([0]) and right to left
     ([1]), the direction of the line it marks (held; NULL: none, or not made, as a line of that direction is not laid
     out); `marked`, whether any slot has one. */
  OverflowMark * marks[GLAY_OVERFLOW_MARK_SLOTS][2];
  bool marked;
  /* Out-of-flow boxes: where they go (NULL: nowhere), which the paragraphs before have placed, and whether the ordinary
     paragraph's lines follow the first line's (which then leaves what is past its own lines to it). */
  GLAY_OofList * oofs;
  bool * oof_claimed;
  bool rest_follows;
} Emit;

/* Where the clamp count puts the clamp point among the lines of `laid` and which line the block overflow ellipsis goes
   on (`*ep` and `*eli`; NULL: none). CSS Overflow 4, `block-ellipsis`: it affects "a line box that immediately precedes
   ... a clamp point when both participate in the same independent formatting context", "ignoring any intervening ...
   element closing boundaries": the line before a clamp point between two lines, or the last line here when the clamp
   point is the next opportunity after this formatting context (`follows`: an in-flow box comes after it in the line-clamp
   container, nothing in flow lies between, and the count is spent). */
static void clamp_plan(const Laid * laid, ClampCount c, bool follows, Para ** ep, size_t * eli, bool * found) {
  Para * ps[2] = {laid->first, laid->rest};
  Para * lp = NULL;
  size_t ll = 0;
  *ep = NULL;
  *eli = SIZE_MAX;
  *found = false;
  for (int i = 0; i < 2; i++) {
    for (size_t li = 0; ps[i] && li < ps[i]->h->layout.line_count; li++) {
      if (phantom(&ps[i]->b, ps[i]->h->text, &ps[i]->h->layout.lines[li])) {
        continue;
      }
      if (clamp_meet(&c) == CLAMP_FOUND) {
        *ep = lp;
        *eli = ll;
        *found = true;
        return;
      }
      lp = ps[i];
      ll = li;
    }
  }
  if (follows && c.lines == 0 && c.skip == 0 && lp) {
    *ep = lp;
    *eli = ll;
  }
}

/* The bytes of the forced line break at the start of the `n` bytes at `s`, 0 where there is none: a line feed or a carriage
   return, which a string has from an escape, or what UAX #14 breaks a line after whatever the white space (its classes BK
   and NL: U+000B, U+000C, U+0085, U+2028 and U+2029; CSS Text 3, 5.1). */
static size_t forced_break_at(const char * s, size_t n) {
  const unsigned char * u = (const unsigned char *)s;
  if (n >= 1 && u[0] >= 0x0A && u[0] <= 0x0D) {
    return 1;
  }
  if (n >= 2 && u[0] == 0xC2 && u[1] == 0x85) {
    return 2;
  }
  return n >= 3 && u[0] == 0xE2 && u[1] == 0x80 && (u[2] == 0xA8 || u[2] == 0xA9) ? 3 : 0;
}

/* The text of a mark CSS Overflow 4 sets in place of content, the block overflow ellipsis (`block-ellipsis`) or a
   `text-overflow` mark, whose value is `v`, in `*out` (owned, NULL for none: `no-ellipsis` or the empty string): U+2026
   for `ellipsis`, or the `<string>` with "all forced line breaks inside the specified string (regardless of
   'white-space' value) ... collapsed, as defined for collapsible segment breaks" (both properties say so; CSS Text 3,
   4.1.1 and 4.1.3: consecutive segment breaks are one; under white space `ws` that collapses, the spaces and tabs around
   one go; then it is removed or made a space by the rule layout-inline applies to every segment break,
   glayinline_segment_break_removed(), in the content language `lang` of the root inline box it is in). */
static GLAY_Result mark_text(const GLAY_InlineEnv * env, const GMARK_CSS_Value * v, GLAYINLINE_WhiteSpaceCollapse ws,
    GLAYINLINE_ContentLanguage lang, char ** out, size_t * length, GLAY_Error * error) {
  const GLAY_Allocator * a = env->a;
  bool collapse = ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS ||
                  ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD;
  size_t n, o = 0;
  char * t;
  *out = NULL;
  *length = 0;
  if (glay__is_keyword(v, "ellipsis")) {
    if (!(t = (char *)a->calloc_fn(a->ctx, 4, 1))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory making an ellipsis", NULL);
    }
    memcpy(t, "\xE2\x80\xA6", 3);
    *out = t;
    *length = 3;
    return GLAY_OK;
  }
  if (!v || v->kind != GMARK_CSS_VAL_STRING || !v->text.length) {
    return GLAY_OK;
  }
  n = v->text.length;
  if (!(t = (char *)a->calloc_fn(a->ctx, n + 1, 1))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making an ellipsis", NULL);
  }
  for (size_t i = 0; i < n;) {
    const char * s = v->text.data;
    if (!forced_break_at(s + i, n - i)) {
      t[o++] = s[i++];
      continue;
    }
    {
      uint32_t before = 0, after = 0;
      size_t j = i, step;
      while (j < n && ((step = forced_break_at(s + j, n - j)) != 0 || (collapse && (s[j] == ' ' || s[j] == '\t')))) {
        j += step ? step : 1;
      }
      if (collapse) {
        while (o && (t[o - 1] == ' ' || t[o - 1] == '\t')) {
          o--;
        }
      }
      /* The characters on either side. */
      before = char_before(t, o);
      if (j < n) {
        guni_utf8_decode(s + j, n - j, &after, NULL);
      }
      i = j;
      if (!glayinline_segment_break_removed(before, after, lang)) {
        t[o++] = ' ';
      }
    }
  }
  if (!o) {
    a->free_fn(a->ctx, t);
    return GLAY_OK;
  }
  *out = t;
  *length = o;
  return GLAY_OK;
}

/* The block overflow ellipsis of `style` (CSS Overflow 4, `block-ellipsis`), its text as mark_text() gives it. */
static GLAY_Result ellipsis_text(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAYINLINE_WhiteSpaceCollapse ws,
    GLAYINLINE_ContentLanguage lang, char ** out, size_t * length, GLAY_Error * error) {
  return mark_text(env, get(style, env->flow->block_ellipsis), ws, lang, out, length, error);
}

/* A paragraph's options `po` made those of a string laid out alone, unbroken: none of the block's. */
static void alone_options(GLAYINLINE_ParagraphOptions * po) {
  po->unicode_bidi = GLAYINLINE_UNICODE_BIDI_NORMAL; /* (the block's override or plaintext is not the mark's: it is isolated) */
  po->align = GLAYINLINE_ALIGN_START;
  po->align_last = GLAYINLINE_ALIGN_LAST_AUTO;
  po->justify_last = false;
  po->max_lines = 0;
  po->ellipsis = NULL;
  po->overflow_ellipsis = false;
  po->boxes = NULL;
  po->box_count = 0;
  po->block_ellipsis_box = 0;
  po->block_ellipsis_line_start = 0;
  po->text_indent = 0;
  po->hanging_indent = false;
  po->indent_each_line = false;
  po->hanging_punctuation = 0;
  po->annotations = NULL;
  po->annotation_count = 0;
  po->no_wrap = true; /* "an unbreakable string" */
  po->text_wrap_style = GLAYINLINE_TEXT_WRAP_AUTO;
  po->clamp_end = 0;
  po->text_group_align = GLAYINLINE_TEXT_GROUP_ALIGN_NONE;
  po->text_group_space = 0;
  po->white_space_trim = GLAYINLINE_WHITE_SPACE_TRIM_NONE;
}

/* `text` as a paragraph of its own in the style `strut` under `options`, as wide as its content, in `*para` and
   `*layout` (one line, `*advance` long; the caller frees both, whatever this returns). */
static GLAY_Result lay_alone(const GLAY_Allocator * a, GLAYINLINE_TextStyle strut,
    const GLAYINLINE_ParagraphOptions * options, const char * text, size_t length, GLAYINLINE_Paragraph ** para,
    GLAYINLINE_Layout * layout, double * advance, GLAY_Error * error) {
  GLAYINLINE_ParagraphOptions po = *options;
  GLAYINLINE_TextSpan span;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  double mc = 0;
  memset(&ie, 0, sizeof ie);
  *para = NULL;
  memset(layout, 0, sizeof *layout);
  memset(&span, 0, sizeof span);
  span.length = length;
  span.style = strut;
  po.strut_style = &strut;
  if ((lr = glayinline_paragraph_create(text, length, &span, 1, &po, a, para, &ie)) != GLAYINLINE_OK ||
      (lr = glayinline_paragraph_max_content(*para, &mc)) != GLAYINLINE_OK ||
      (lr = glayinline_paragraph_layout(*para, mc, layout, &ie)) != GLAYINLINE_OK) {
    return to_glay(lr, &ie, error);
  }
  if (layout->line_count != 1 || !__builtin_isfinite(layout->lines[0].extent) || layout->lines[0].extent < 0) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline set a string of its own on other than one line", "layout-inline");
  }
  *advance = layout->lines[0].extent;
  return GLAY_OK;
}

/* A mark CSS Overflow 4 sets, `text`, laid out as a paragraph of its own in the style of the root inline box of the
   ordinary paragraph `o` (never the ::first-line's), as one unbreakable piece in direction `dir`, in `*para` and
   `*layout` (one line, `*advance` long; the caller frees both, whatever this returns). The block overflow ellipsis is
   "an anonymous inline whose parent is the block container's root inline box", its line height zero (`zero`); a
   `text-overflow` mark "is styled and baseline-aligned according to the block". */
static GLAY_Result mark_lay(const GLAY_Allocator * a, const Para * o, GFNT_BidiDirection dir, const char * text, size_t length, bool zero,
    GLAYINLINE_Paragraph ** para, GLAYINLINE_Layout * layout, double * advance, GLAY_Error * error) {
  GLAYINLINE_ParagraphOptions po = o->po;
  GLAYINLINE_TextStyle strut = o->h->strut;
  if (zero) {
    strut.line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH; /* "This inline is assigned line-height: 0" */
    strut.line_height.value = 0;
  }
  po.direction = dir;
  alone_options(&po);
  return lay_alone(a, strut, &po, text, length, para, layout, advance, error);
}

/* The advance of the block overflow ellipsis `text` (CSS Overflow 4, `block-ellipsis`), laid out by mark_lay() with its
   line height zero. */
static GLAY_Result mark_advance(const GLAY_Allocator * a, const Para * o, GFNT_BidiDirection dir, const char * text, size_t length,
    double * advance, GLAY_Error * error) {
  GLAYINLINE_Paragraph * para = NULL;
  GLAYINLINE_Layout layout;
  GLAY_Result r = mark_lay(a, o, dir, text, length, true, &para, &layout, advance, error);
  glayinline_layout_free(&layout);
  glayinline_paragraph_free(para);
  return r;
}

/* The byte to put the block overflow ellipsis at, for the cut `at` on the line of `lp` that starts at `start`: before the
   collapsible white space that ends the content kept on the line ("applying [[css-text-4#white-space-rules]] including
   [[css-text-4#white-space-phase-2]] before insertion", CSS Overflow 4 `block-ellipsis`: phase 2 removes it at the end of
   the line), which then begins what the ellipsis displaces. White space that is preserved stays before it. */
static size_t mark_at(const Para * lp, size_t start, size_t at) {
  const Build * b = &lp->b;
  const char * t = lp->h->text;
  size_t k = b->count;
  while (at > start) {
    char c = t[at - 1];
    while (k > 0 && b->info[k - 1].start >= at) {
      k--;
    }
    if (k == 0 || b->info[k - 1].end < at || b->info[k - 1].atom != SIZE_MAX || b->info[k - 1].marker || b->info[k - 1].initial) {
      break;
    }
    GLAYINLINE_WhiteSpaceCollapse w = b->info[k - 1].ws;
    bool space = c == ' ' || c == '\t';
    if (!((space && (w == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE || w == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS ||
                        w == GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD)) ||
            ((c == '\n' || c == '\r') && (w == GLAYINLINE_WHITE_SPACE_COLLAPSE_COLLAPSE || w == GLAYINLINE_WHITE_SPACE_COLLAPSE_DISCARD)))) {
      break;
    }
    at--;
  }
  return at;
}

/* The bytes of the forced line break that ends at `end` of `t`, after `start`: a segment break, or a `br`'s; else 0. */
static size_t break_before(const char * t, size_t start, size_t end) {
  if (end > start && (t[end - 1] == '\n' || t[end - 1] == '\r')) {
    return 1;
  }
  return end >= start + FORCED_BREAK_BYTES && !memcmp(t + end - FORCED_BREAK_BYTES, FORCED_BREAK, FORCED_BREAK_BYTES)
             ? FORCED_BREAK_BYTES
             : 0;
}

static GLAY_Result cut_at(const Para * lp, size_t li, double reserve, size_t * at, GLAY_Error * error) {
  GLAYINLINE_Result lr = glayinline_layout_block_ellipsis_cut(lp->h->paragraph, &lp->h->layout, li, reserve, at);
  if (lr != GLAYINLINE_OK) {
    GLAYINLINE_Error ie;
    memset(&ie, 0, sizeof ie);
    return to_glay(lr, &ie, error);
  }
  return GLAY_OK;
}

/* A place for the block overflow ellipsis: the byte to put it at, and the bytes of collapsible white space after it
   (Mark::spaces). */
typedef struct Cut {
  size_t at, spaces;
} Cut;

/* The place before the collapsible white space that ends the content before byte `x`, with what follows it to byte
   `end` (that white space, and a forced break that ends the line). */
static GLAY_Result cut_push(const GLAY_Allocator * a, const Para * lp, size_t start, size_t x, size_t end, Cut ** cuts, size_t * n,
    size_t * cap, GLAY_Error * error) {
  GLAY_Result r;
  size_t at = mark_at(lp, start, x);
  *cuts = (Cut *)grow(a, *cuts, cap, *n + 1, sizeof **cuts, &r, error);
  if (r == GLAY_OK) {
    (*cuts)[*n].at = at;
    (*cuts)[*n].spaces = end - at;
    (*n)++;
  }
  return r;
}

/* The places the block overflow ellipsis of `advance` may go on line `li` of `lp` (laid out without it), in `*cuts`
   (allocated by `a`), each a byte to put it at (mark_at()) and the white space after it; the last of them fits. The
   ellipsis displaces content only "as necessary": first, where a forced break ends the line, the end of the line's
   content before it and before the white space that hangs there, which it takes in with the break (Mark::spaces) so
   that the line still ends there; that is no soft wrap opportunity, and whether it fits is the line laid out with the
   ellipsis there (ellipsis_make()). (A line that ends at a soft wrap opportunity ends at one layout-inline's cut
   weighs.) Then layout-inline's cut
   (glayinline_layout_block_ellipsis_cut()), "the last soft wrap opportunity ... that would still allow the entire block
   overflow ellipsis to fit on the line, applying [[css-text-4#white-space-rules]] including
   [[css-text-4#white-space-phase-2]] before insertion": the byte before the collapsible spaces that would hang there,
   which in the layout with the ellipsis hang after it. */
static GLAY_Result mark_cuts(const GLAY_Allocator * a, const Para * lp, size_t li, double advance, Cut ** cuts, size_t * n,
    GLAY_Error * error) {
  const GLAYINLINE_Line * l = &lp->h->layout.lines[li];
  size_t base = 0, end = l->end, cap = 0;
  bool forced = false;
  GLAY_Result r;
  *n = 0;
  if ((r = cut_at(lp, li, advance, &base, error)) != GLAY_OK) {
    return r;
  }
  for (size_t width; (width = break_before(lp->h->text, l->start, end)) && mark_at(lp, l->start, end) == end;) {
    end -= width;
    forced = true;
  }
  for (bool moved = forced; moved;) {
    moved = false;
    for (size_t k = 0; k < l->run_count; k++) {
      const GLAYINLINE_LineRun * run = &l->runs[k];
      if (run->hanging && run->start < end && run->end >= end && run->start >= l->start) {
        end = run->start;
        moved = true;
      }
    }
  }
  if (forced && end >= base) {
    /* (At layout-inline's cut too: there it still takes the break in.) */
    if ((r = cut_push(a, lp, l->start, end, l->end, cuts, n, &cap, error)) != GLAY_OK || end == base) {
      return r;
    }
  }
  return cut_push(a, lp, l->start, base, base, cuts, n, &cap, error);
}


static GLAY_Result paragraphs_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, FirstLine * fl, Para * o, Para * f, bool * twin, bool * clamped,
    GLAY_Error * error);

static GLAY_Result letter_only_make(Para * p, double width, GLAY_Error * error);

/* What the block overflow ellipsis's layout needs of the inline layout: the inputs paragraphs_make() takes again, and
   what lay_paragraphs() gave. */
typedef struct Relay {
  GLAY_InlineEnv * env;
  const GLAY_Box * box;
  const GMARK_CSS_Flow * flow;
  GLAY_Unit content_inline;
  const GLAY_Size * letter_basis;
  const GLAY_InlineAtom * atoms;
  size_t atom_count;
  const GLAY_Allocator * a;
  FirstLine * fl;
  Room * room;
  double top;
  bool relaid; /* the paragraphs were made again (relay()) */
} Relay;

/* `o` and `f` (the first line's, `*twin`) made again with `mark` and laid out into `laid`; on success they replace the
   ones passed, which are freed. */
static GLAY_Result relay(Relay * x, const Mark * mark, Para * o, Para * f, bool * twin, Laid * laid, bool * clamped,
    GLAY_Error * error) {
  Para o2, f2;
  ParaLetter pl;
  bool twin2 = false;
  GLAY_Result r;
  memset(&o2, 0, sizeof o2);
  memset(&f2, 0, sizeof f2);
  memset(&pl, 0, sizeof pl);
  pl.room = glay_unit_to_px(x->content_inline);
  if ((r = paragraphs_make(x->env, x->box, x->flow, x->content_inline, &x->content_inline, x->letter_basis, x->atoms, x->atom_count, 0, &pl, mark,
           x->a, x->fl, &o2, &f2, &twin2, clamped, error)) != GLAY_OK) {
    goto failed;
  }
  if (twin2 != *twin) {
    r = fail(error, GLAY_ERR_INTERNAL, "A paragraph made again had another first line", NULL);
    goto failed;
  }
  /* (The ellipsis on the first line's paragraph ends that line after its box, the break and white space it took in
     included, which is where the first line stops: both paragraphs are stable.) */
  if ((twin2 ? &f2 : &o2)->b.letter.lines > 1 &&
      (r = letter_only_make(twin2 ? &f2 : &o2, glay_unit_to_px(x->content_inline), error)) != GLAY_OK) {
    goto failed;
  }
  if ((r = lay_paragraphs(&o2, twin2 ? &f2 : NULL, x->room, x->top, laid, error)) != GLAY_OK) {
    goto failed;
  }
  paragraph_free(x->a, o);
  paragraph_free(x->a, f);
  *o = o2;
  *f = f2;
  x->relaid = true;
  /* lay_paragraphs() pointed at the new ones where they were made. */
  laid->first = laid->first ? f : NULL;
  laid->rest = laid->rest ? o : NULL;
  return GLAY_OK;
failed:
  paragraph_free(x->a, &o2);
  paragraph_free(x->a, &f2);
  return r;
}

/* The block overflow ellipsis (CSS Overflow 4, `block-ellipsis`) on line `li` of `lp` (the paragraph `o`, or its first
   line's `f`), laid out as content: the text laid out as `stable` without it (its lines made again so where they were
   not: "layout must first be computed as if 'text-wrap-style' were set to 'stable'"), layout-inline gives the byte of
   "the last soft wrap opportunity that would still allow the entire block overflow ellipsis to fit" on that line
   (glayinline_layout_block_ellipsis_cut(): those of `overflow-wrap` and `nowrap` set aside), the ellipsis's text is put
   in at that byte as an inline box of its own, a child of the root inline box in its style, isolated and of line height
   zero (Mark, boxes_make()), and the paragraphs are laid out again with it: the line ends after it, and what it
   displaced and the rest are on lines after it, "as if wrapping", which emit_lines() suppresses (Para::tail_after).
   Alignment, justification, hanging punctuation, a text-fit factor and an initial letter take it as the content it is.
   `*lpp` and `*lip` are where it went. A ruby base is broken only by a forced line break in it (ruby_desc()), and the
   ellipsis on the line that break ends goes inside the base, which layout-inline lays its annotation out without
   (the mark takes none of the base's width, alignment room or share of the annotation's division); its runs are no
   base's here either (ann_on_line()). */
static GLAY_Result ellipsis_make(Relay * x, Para * o, Para * f, bool * twin, Laid * laid, ClampCount count, bool follows,
    Para ** lpp, size_t * lip, bool * found, bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = x->env;
  const GLAY_Allocator * a = x->a;
  Para * lp = *lpp;
  size_t li = *lip;
  char * text = NULL;
  size_t length = 0, ncuts = 0;
  Cut * cuts = NULL;
  double advance = 0, pre, room;
  Mark mark;
  GLAY_Result r;
  if ((r = ellipsis_text(env, box_style(x->box), o->po.white_space_collapse, o->h->strut.content_language, &text, &length, error)) !=
          GLAY_OK ||
      (!text && o->po.text_wrap_style != GLAYINLINE_TEXT_WRAP_BALANCE)) {
    return r;
  }
  memset(&mark, 0, sizeof mark);
  if (o->po.text_wrap_style != GLAYINLINE_TEXT_WRAP_AUTO && o->po.text_wrap_style != GLAYINLINE_TEXT_WRAP_STABLE) {
    mark.stable = true;
    if ((r = relay(x, &mark, o, f, twin, laid, clamped, error)) != GLAY_OK) {
      goto done;
    }
    clamp_plan(laid, count, follows, lpp, lip, found);
    lp = *lpp;
    li = *lip;
    if (!lp) {
      goto done; /* (laid out as stable, the clamp point is past the last line) */
    }
  }
  if (!text) {
    /* `balance` with no ellipsis (`block-ellipsis: no-ellipsis`, or an empty string): laid out as `stable`, the lines the
       clamp keeps are then rebalanced, up to the byte they end at (GLAYINLINE_ParagraphOptions::clamp_end). The first
       line's paragraph has one line, which is as it is. */
    if (lp == o) {
      mark.stable = false;
      mark.clamp_end = lp->h->layout.lines[li].end;
      if ((r = relay(x, &mark, o, f, twin, laid, clamped, error)) != GLAY_OK) {
        goto done;
      }
      clamp_plan(laid, count, follows, lpp, lip, found);
    }
    goto done;
  }
  /* (Laid out in its line's direction, its bidi paragraph's.) */
  if ((r = mark_advance(a, o, lp->h->layout.lines[li].rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR, text, length, &advance, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = mark_cuts(a, lp, li, advance, &cuts, &ncuts, error)) != GLAY_OK) {
    goto done;
  }
  mark.text = text;
  mark.length = length;
  mark.style = box_style(x->box);
  mark.stable = true;
  mark.line_start = lp->h->layout.lines[li].start;
  mark.in_first = lp == f && *twin;
  /* (Its block size without it, as text-fit scaled it; and its room.) */
  pre = line_thickness(x->flow, lp->fit && lp->fit[li] ? &lp->fit[li]->layout.lines[0] : &lp->h->layout.lines[li]);
  room = vertical_flow(x->flow) ? lp->h->layout.lines[li].box.height : lp->h->layout.lines[li].box.width;
  /* The end of the content where the line holds it and the ellipsis, else layout-inline's cut, which always fits. */
  for (size_t c = 0; c < ncuts; c++) {
    mark.at = cuts[c].at;
    mark.spaces = cuts[c].spaces;
    if ((r = relay(x, &mark, o, f, twin, laid, clamped, error)) != GLAY_OK) {
      goto done;
    }
    lp = mark.in_first ? f : o;
    if (c + 1 == ncuts || lp->h->layout.lines[li].extent <= room + 1.0 / 128) {
      break;
    }
  }
  /* Its line, in the paragraph laid again, and what follows it there and after it. */
  lp = mark.in_first ? f : o;
  lp->tail_after = li + 1;
  lp->ellipsis_line = li;
  lp->ellipsis_pre = pre;
  if (mark.in_first) {
    o->tail_after = 0;
  }
  *lpp = lp;
done:
  a->free_fn(a->ctx, cuts);
  a->free_fn(a->ctx, text);
  return r;
}

/* The `text-indent` layout-inline applied to line `li` of `p` (as glayinline_lay_indent_band() does): the paragraph's
   first line of the block, and with `each-line` each after a forced break; or under `hanging` every other line. */
static double line_indent(const Para * p, size_t li) {
  const GLAYINLINE_Layout * layout = &p->h->layout;
  bool begins = p->line_base + li == 0 ||
                (p->po.indent_each_line && (li ? li <= layout->line_count && layout->lines[li - 1].last : p->after_break));
  return begins != p->po.hanging_indent ? p->po.text_indent : 0;
}

/* `text-overflow` on `ref`'s line, from layout-inline (glayinline_layout_text_overflow()) as `asked`, with each of
   `atoms` where it is seen: its border box under its transform, its margins about it, and, where `line` is its line's
   fragment at (x, y) in the block container `owner`, under `perspective`. The marks `low` and `high` that are used are
   held by `ref`. */
static GLAY_Result overflow_apply(LineRef * ref, const GLAYINLINE_TextOverflowOptions * asked, const OverflowAtom * atoms,
    size_t atom_count, bool vert, const GLAY_Fragment * line, double x, double y, const GLAY_InlineJudge * judge,
    OverflowMark * low, OverflowMark * high, GLAY_Error * error);

/* CSS Overflow 4, `text-overflow`, on line `idx` of `lh` (line `li` of `p`), whose fragment carries `ref`: where the box
   clips (`em` holds a mark), the mark at an edge the line's content overflows, beside what is left of it, and the clusters
   it hides, from layout-inline (glayinline_layout_text_overflow()), recorded in `ref`. "Ellipsing only affects rendering
   and must not affect layout": nothing moves. The visible area is the line box ("inline content overflows its line box
   edge"); the start edge is the low one unless the inline base direction runs against the axis positions grow along. */
static GLAY_Result overflow_line(const Para * p, const Emit * em, const GMARK_CSS_Flow * flow, size_t li, const Holder * lh, size_t idx,
    LineRef * ref, GLAY_FragmentBuilder * line, GLAY_Error * error) {
  const GLAYINLINE_Line * l = &lh->layout.lines[idx];
  /* The line's start edge is at the high end where its inline base direction (GLAYINLINE_Line::rtl, its bidi
     paragraph's under `plaintext`) runs against the axis; a left-to-right line's start edge, line-left, is there where
     that line's direction differs from a left-to-right one's. */
  bool vert = vertical_flow(flow), far = line_far(flow, &p->po, l), left_far = far != l->rtl;
  double indent = line_indent(p, li);
  OverflowMark * left = em->marks[GLAY_OVERFLOW_MARK_LEFT][l->rtl], * right = em->marks[GLAY_OVERFLOW_MARK_RIGHT][l->rtl];
  OverflowMark * end = em->marks[GLAY_OVERFLOW_MARK_END][l->rtl];
  OverflowMark * low = left_far ? right : left, * high = left_far ? left : right;
  GLAYINLINE_TextOverflowOptions o;
  const GLAY_Allocator * a = lh->a;
  if (end) {
    /* One value: the end edge's (a value has the two line-relative slots or this one). */
    *(far ? &low : &high) = end;
  }
  memset(&o, 0, sizeof o);
  /* layout-inline's line box is the band the line was laid into, narrowed by the line's indent at its start edge
     (and in sideways-lr turned with the line's content, from the band's far end: its long side from 0). The indent is
     inside the line box (CSS Text 3, 8.1): put back. */
  if (flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR) {
    o.low = 0;
    o.high = l->box.height;
  }
  else {
    o.low = vert ? l->box.y : l->box.x;
    o.high = o.low + (vert ? l->box.height : l->box.width);
  }
  if (far) {
    o.high += indent;
  }
  else {
    o.low -= indent;
  }
  o.low_mark = low != NULL;
  o.low_advance = low ? low->advance : 0;
  o.high_mark = high != NULL;
  o.high_advance = high ? high->advance : 0;
  /* "Ellipsing occurs after relative positioning and other graphical transformations": a transform moves an atomic
     inline, and one on an offset path is placed once its block is laid out. The line is judged by where each is seen,
     and again by the block, which has its perspective and its motion paths (glay__inline_judge_overflow()). */
  size_t glyphs = 0;
  for (size_t k = 0; k < l->run_count; k++) {
    glyphs += l->runs[k].glyph_count;
  }
  uint64_t pass = 0;
  for (size_t k = 0; k < l->run_count; k++) {
    size_t atom = p->b.info[l->runs[k].span].atom;
    const GLAY_Fragment * f = atom != SIZE_MAX ? p->b.atoms[atom].fragment : NULL;
    const GLAYINLINE_InlineObject * ob = lh->spans[l->runs[k].span].style.inline_object;
    const GLAY_Box * box = atom != SIZE_MAX ? p->b.atoms[atom].box : p->b.info[l->runs[k].span].box;
    GLAY_LogicalOffset d = {glay_unit_zero(), glay_unit_zero()};
    double moved = 0;
    GLAY_Result r;
    if (box && !pass) {
      pass = glay__box_new_pass(box);
    }
    if (box &&
        (r = glay__relative_chain(p->b.env->flow, p->b.env, box, p->b.env->inset_owner, &p->b.env->inset, pass, &d,
             p->b.clamped, error)) != GLAY_OK) {
      return r;
    }
    moved = glay_unit_to_px(d.inline_offset) * (far_start(flow) ? -1 : 1);
    if (!f || !ob || !l->runs[k].glyph_count || !glay_fragment_transform(f)) { /* a motion path's is transformed too */
      /* Ellipsing is after relative positioning too: each cluster of a run it moves is seen there. */
      for (size_t g = 0; moved != 0 && g < l->runs[k].glyph_count;) {
        uint32_t cluster = l->runs[k].glyphs[g].cluster;
        GLAYINLINE_ClusterExtent * x;
        if (!ref->moved && !(ref->moved = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, glyphs, sizeof *ref->moved))) {
          return fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
        }
        x = &ref->moved[ref->moved_count++];
        x->start = cluster;
        x->low = HUGE_VAL;
        x->high = -HUGE_VAL;
        for (; g < l->runs[k].glyph_count && l->runs[k].glyphs[g].cluster == cluster; g++) {
          const GLAYINLINE_PlacedGlyph * gl = &l->runs[k].glyphs[g];
          double pen = (vert ? gl->pen_y : gl->pen_x) + moved, end = pen + gl->advance;
          double lo = pen < end ? pen : end, hi = pen < end ? end : pen;
          x->low = lo < x->low ? lo : x->low;
          x->high = hi > x->high ? hi : x->high;
        }
      }
      continue;
    }
    if (!ref->judged) {
      if (!(ref->judged = (OverflowJudged *)a->calloc_fn(a->ctx, 1, sizeof *ref->judged + l->run_count * sizeof(OverflowAtom)))) {
        return fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
      }
    }
    OverflowAtom * x = &ref->judged->atoms[ref->judged->count++];
    x->box = p->b.atoms[atom].box;
    x->fragment = f;
    x->start = l->runs[k].glyphs[0].cluster;
    x->at = (vert ? l->runs[k].glyphs[0].y : l->runs[k].glyphs[0].x) + moved;
    x->advance = ob->advance;
  }
  if (ref->judged) {
    ref->judged->o = o;
    ref->judged->low = low;
    ref->judged->high = high;
    if (low) {
      gcu_atomic_size_fetch_add(&low->refs, 1);
    }
    if (high) {
      gcu_atomic_size_fetch_add(&high->refs, 1);
    }
    glay__fragment_builder_set_judge(line);
  }
  return overflow_apply(ref, &o, ref->judged ? ref->judged->atoms : NULL, ref->judged ? ref->judged->count : 0, vert, NULL, 0, 0,
      NULL, low, high, error);
}

static GLAY_Result overflow_apply(LineRef * ref, const GLAYINLINE_TextOverflowOptions * asked, const OverflowAtom * atoms,
    size_t atom_count, bool vert, const GLAY_Fragment * line, double x, double y, const GLAY_InlineJudge * judge,
    OverflowMark * low, OverflowMark * high, GLAY_Error * error) {
  const Holder * lh = ref->h;
  const GLAY_Allocator * a = lh->a;
  GLAYINLINE_TextOverflowOptions o = *asked;
  GLAYINLINE_ClusterExtent * extents = NULL;
  GLAYINLINE_Error ie; /* (layout-inline's text-overflow reports no message: what to_glay() reads is left empty) */
  GLAYINLINE_Result lr;
  GLAY_Result r = GLAY_OK;
  size_t count = 0;
  memset(&ie, 0, sizeof ie);
  if (atom_count || ref->moved_count) {
    if (!(extents = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, atom_count + ref->moved_count, sizeof *extents))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
    }
    for (size_t k = 0; k < atom_count; k++) {
      const GLAY_Fragment * f = line ? NULL : atoms[k].fragment;
      double cx = 0, cy = 0, seen[4], start, length;
      /* Placed, it is its line's child (a copy, where an offset path placed it). */
      for (size_t i = 0; line && i < glay_fragment_child_count(line); i++) {
        const GLAY_Fragment * c = glay_fragment_child(line, i);
        if (glay_fragment_box(c) == atoms[k].box) {
          f = c;
          glay__fragment_child_origin(line, i, &cx, &cy);
          cx += x;
          cy += y;
          break;
        }
      }
      if (!f) {
        r = fail(error, GLAY_ERR_INTERNAL, "A line judged again does not hold an atomic inline it was made with", NULL);
        goto done;
      }
      extents[k].start = atoms[k].start;
      extents[k].low = extents[k].high = atoms[k].at; /* (all of it behind the viewer: nothing is seen) */
      if (glay__fragment_seen(f, cx, cy, judge ? judge->perspective : NULL, judge ? judge->owner : NULL, seen)) {
        GLAY_LogicalSize size = glay_fragment_size(f);
        bool across = gmark_css_flow_axis(glay_fragment_flow(f), true) == GMARK_CSS_AXIS_HORIZONTAL;
        GLAY_Unit w = across ? size.inline_size : size.block_size, h = across ? size.block_size : size.inline_size;
        start = vert ? seen[1] - cy : seen[0] - cx;
        length = glay_unit_to_px(vert ? h : w);
        extents[k].low = atoms[k].at + start;
        extents[k].high = atoms[k].at + atoms[k].advance + ((vert ? seen[3] - cy : seen[2] - cx) - length);
        if (extents[k].high < extents[k].low) {
          extents[k].high = extents[k].low;
        }
      }
    }
    for (size_t k = 0; k < ref->moved_count; k++) {
      extents[atom_count + k] = ref->moved[k];
    }
    o.extents = extents;
    o.extent_count = atom_count + ref->moved_count;
  }
  if ((lr = glayinline_layout_text_overflow(lh->paragraph, &lh->layout, ref->line, &o, &ref->low, &ref->high, NULL, 0, &count)) !=
      GLAYINLINE_OK) {
    r = to_glay(lr, &ie, error);
    goto done;
  }
  if (ref->low.marked) {
    gcu_atomic_size_fetch_add(&low->refs, 1);
    ref->low_mark = low;
  }
  if (ref->high.marked) {
    gcu_atomic_size_fetch_add(&high->refs, 1);
    ref->high_mark = high;
  }
  if ((ref->low.marked || ref->high.marked) && count) {
    if (!(ref->hidden = (GLAYINLINE_HiddenCluster *)a->calloc_fn(a->ctx, count, sizeof *ref->hidden))) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow hides", NULL);
      goto done;
    }
    ref->hidden_count = count;
    if ((lr = glayinline_layout_text_overflow(lh->paragraph, &lh->layout, ref->line, &o, NULL, NULL, ref->hidden, count,
             &count)) != GLAYINLINE_OK ||
        count != ref->hidden_count) {
      r = lr != GLAYINLINE_OK ? to_glay(lr, &ie, error)
                              : fail(error, GLAY_ERR_INTERNAL, "layout-inline counted text-overflow's hidden clusters twice differently",
                                    "layout-inline");
    }
  }
done:
  a->free_fn(a->ctx, extents);
  return r;
}

GLAY_Result glay__inline_judge_overflow(void * ctx, const GLAY_Fragment * line, double x, double y, void ** attachment,
    void (**release)(void * attachment), GLAY_Error * error) {
  const GLAY_InlineJudge * judge = (const GLAY_InlineJudge *)ctx;
  const LineRef * old = (const LineRef *)glay__fragment_attachment(line);
  const OverflowJudged * j = old ? old->judged : NULL;
  const GLAY_Allocator * a;
  LineRef * ref;
  GLAY_Result r;
  if (!j) {
    return fail(error, GLAY_ERR_INTERNAL, "A line to judge again holds nothing to judge it by", NULL);
  }
  a = old->h->a;
  if (!(ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
  }
  ref->h = old->h;
  ref->line = old->line;
  ref->suppressed = old->suppressed;
  ref->phantom = old->phantom;
  gcu_atomic_size_fetch_add(&ref->h->refs, 1);
  if (old->run_moved) {
    /* What `position: relative` moves the line's text is the line's, whatever the marks it is judged again for. */
    size_t runs = old->h->layout.lines[old->line].run_count;
    if (!(ref->run_moved = (GLAY_LogicalOffset *)a->calloc_fn(a->ctx, runs ? runs : 1, sizeof *ref->run_moved))) {
      lineref_release(ref);
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->run_moved, old->run_moved, runs * sizeof *ref->run_moved);
  }
  if (old->ann_moved) {
    size_t annotations = old->h->layout.lines[old->line].annotation_count;
    if (!(ref->ann_moved = (GLAY_LogicalOffset *)a->calloc_fn(a->ctx, annotations ? annotations : 1, sizeof *ref->ann_moved))) {
      lineref_release(ref);
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->ann_moved, old->ann_moved, annotations * sizeof *ref->ann_moved);
  }
  if (old->moved_count) {
    if (!(ref->moved = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, old->moved_count, sizeof *ref->moved))) {
      lineref_release(ref);
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->moved, old->moved, old->moved_count * sizeof *ref->moved);
    ref->moved_count = old->moved_count;
  }
  if ((r = overflow_apply(ref, &j->o, j->atoms, j->count,
           gmark_css_flow_axis(glay_fragment_flow(line), true) != GMARK_CSS_AXIS_HORIZONTAL, line, x, y, judge,
           j->low, j->high, error)) != GLAY_OK) {
    lineref_release(ref);
    return r;
  }
  *attachment = ref;
  *release = lineref_release;
  return GLAY_OK;
}

/* The line boxes of a multi-line initial letter's lines before its last (letter_lines()), in `p`, the paragraph whose first
   line holds the letter: each is laid out "exactly as if it were the first line" (CSS Inline 3, Multi-line Initial
   Letters) and holds the letter's line and nothing after it, "the initial letter too long to fit any subsequent normal
   text". The first is the paragraph from its start to the letter's end, so what is before the letter (an outside
   marker, the start of an inline box it is in) is on it; the others, and the paragraph's own lines, begin at the
   letter, the last of them being the first line of the normal text, as if it were the first line. Each is a line of
   layout-inline's, its block size what its content and strut make it. The next is below the margin box of the letter's
   line on the one before, a line beside it having no room (as a line beside a float that leaves none goes below it,
   CSS 2 §9.5), and at least a line box's height below: `L->step` px. A raised letter moves each line down as it does
   the first (7.4). */
static GLAY_Result letter_only_make(Para * p, double width, GLAY_Error * error) {
  Letter * L = &p->b.letter;
  const GLAY_Allocator * a = p->b.a;
  Holder * h = p->h;
  const Elem * e = &p->b.elems[L->elem];
  size_t start = p->b.info[e->last].start, end = p->b.info[e->last].end;
  double tallest = 0;
  L->from = start;
  for (int k = 0; k < 2; k++) {
    GLAYINLINE_FlowOptions fo;
    GLAYINLINE_Error ie;
    GLAYINLINE_Result lr;
    LetterRoom room;
    Holder * oh;
    if (k == 1 && start == 0) {
      L->only[1] = L->only[0];
      gcu_atomic_size_fetch_add(&L->only[0]->refs, 1);
      break;
    }
    if (!(oh = holder_new(a))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's lines", NULL);
    }
    L->only[k] = oh;
    oh->text = h->text;
    oh->text_length = h->text_length;
    oh->objects = h->objects;
    oh->decos = h->decos;
    oh->deco_start = h->deco_start;
    oh->deco_spans = h->deco_spans;
    oh->ruby_of = h->ruby_of;
    oh->ruby_of_count = h->ruby_of_count;
    oh->strut = h->strut;
    oh->base = h;
    gcu_atomic_size_fetch_add(&h->refs, 1);
    if (!(oh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count, sizeof *oh->spans))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's lines", NULL);
    }
    memcpy(oh->spans, h->spans, p->b.count * sizeof *oh->spans);
    memset(&fo, 0, sizeof fo);
    memset(&ie, 0, sizeof ie);
    room.left = 0;
    room.width = width > 0 ? width : 0;
    fo.boxes = letter_room_box;
    fo.ctx = &room;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    fo.start_byte = k == 0 ? 0 : start;
    fo.end_byte = end >= p->b.length ? 0 : end;
    if ((lr = glayinline_paragraph_layout_boxes(h->paragraph, &fo, &oh->layout, &ie)) != GLAYINLINE_OK) {
      return to_glay(lr, &ie, error);
    }
    oh->laid_out = true;
    if (oh->layout.stopped_by_budget) {
      return fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
    }
    if (oh->layout.line_count != 1 || oh->layout.lines[0].end < end) {
      return fail(error, GLAY_ERR_INTERNAL, "layout-inline broke the line of an initial letter's line", "layout-inline");
    }
    {
      double t = line_thickness(p->b.flow, &oh->layout.lines[0]);
      tallest = t > tallest ? t : tallest;
    }
  }
  {
    double span = L->bottom - (L->top < 0 ? L->top : 0);
    L->step = span > tallest ? span : tallest;
  }
  return GLAY_OK;
}

/* Line `k` of a multi-line initial letter's own paragraph `w` (Letter::wrap_para) laid out again from its start to byte
   `cut`, in the line box its lines are broken in (`left`, `room`), as one line: what a block overflow ellipsis leaves
   of it (letter_mark()). The holder shares `w`'s text, objects and span data, and holds `w`'s. */
static GLAY_Result letter_cut_hold(const GLAY_Allocator * a, Para * w, size_t k, size_t cut, double left, double room, Holder ** out,
    GLAY_Error * error) {
  Holder * h = w->h, * oh;
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  LetterRoom lroom;
  *out = NULL;
  if (!(oh = holder_new(a))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's line", NULL);
  }
  *out = oh;
  oh->text = h->text;
  oh->text_length = h->text_length;
  oh->objects = h->objects;
  oh->decos = h->decos;
  oh->deco_start = h->deco_start;
  oh->deco_spans = h->deco_spans;
  oh->ruby_of = h->ruby_of;
  oh->ruby_of_count = h->ruby_of_count;
  oh->strut = h->strut;
  oh->base = h;
  gcu_atomic_size_fetch_add(&h->refs, 1);
  if (!(oh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, w->b.count, sizeof *oh->spans))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's line", NULL);
  }
  memcpy(oh->spans, h->spans, w->b.count * sizeof *oh->spans);
  memset(&fo, 0, sizeof fo);
  memset(&ie, 0, sizeof ie);
  lroom.left = left;
  lroom.width = room > 0 ? room : 0;
  fo.boxes = letter_room_box;
  fo.ctx = &lroom;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  fo.start_byte = h->layout.lines[k].start;
  fo.end_byte = cut >= w->b.length ? 0 : cut;
  if ((lr = glayinline_paragraph_layout_boxes(h->paragraph, &fo, &oh->layout, &ie)) != GLAYINLINE_OK) {
    return to_glay(lr, &ie, error);
  }
  oh->laid_out = true;
  if (oh->layout.stopped_by_budget) {
    return fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
  }
  if (oh->layout.line_count != 1) {
    return fail(error, GLAY_ERR_INTERNAL, "layout-inline broke what a block overflow ellipsis left of an initial letter's line",
        "layout-inline");
  }
  return GLAY_OK;
}

/* CSS Overflow 4's block overflow ellipsis on line box `j` of a multi-line initial letter's lines before its last
   (letter_only_make()), whose only content is the letter's line `j` (nothing but collapsible spaces can be before a
   letter, and a line's start drops them): the line before a clamp point among them. The paragraph is `lp` (the first line's where `twin`, else the ordinary `o`).
   The mark is "wrapped in an anonymous inline whose parent is the block container's root inline box", in the ordinary
   root inline box's style, "placed after any remaining content": after the letter's fragment, outside the letter and
   the inline boxes it is in, which are split there as at any ellipsis (boxes_make()). The user agent "makes room as
   necessary ... by displacing content from the end of the line as if wrapping, until the last soft wrap opportunity
   that would still allow the entire block overflow ellipsis to fit": the letter's line is the line's content, broken
   by the usual rules (Multi-line Initial Letters), so it is its text that is displaced. In order, the first that fits
   the line box: the whole of the letter's line; the letter's line to layout-inline's cut in it (a letter of a definite
   width is that wide whatever its text, so its cut fits only where the whole did); and none of it, the
   line then holding "a strut styled according to the root inline box" and the mark. The block container's paragraph
   is made again with the mark in (Mark::letter_line: the letter's object is that line's margin box) and laid out from
   the line box's start to the mark's end (`L->mark_para`). */
static GLAY_Result letter_mark(Relay * x, Para * o, Para * lp, bool twin, size_t j, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = x->a;
  Letter * L = &lp->b.letter;
  const Elem * e = &lp->b.elems[L->elem];
  Para * w = L->wrap_para;
  const GLAYINLINE_Line * wl;
  char * text = NULL;
  size_t length = 0;
  size_t start = lp->b.info[e->last].start, end = lp->b.info[e->last].end;
  double advance = 0, room = glay_unit_to_px(x->content_inline), trail = 0;
  Holder * probe = NULL;
  GLAY_Result r;
  if (!w || j + 1 >= L->lines || !L->only[j ? 1 : 0]) {
    return fail(error, GLAY_ERR_INTERNAL, "A multi-line initial letter's lines were not laid out", NULL);
  }
  wl = &w->h->layout.lines[j];
  if ((r = ellipsis_text(x->env, box_style(x->box), o->po.white_space_collapse, o->h->strut.content_language, &text, &length, error)) !=
          GLAY_OK ||
      !text) {
    return r;
  }
  /* (Laid out in its line's direction, its bidi paragraph's.) */
  if ((r = mark_advance(a, o, L->only[j ? 1 : 0]->layout.lines[0].rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR, text, length, &advance, error)) !=
      GLAY_OK) {
    goto done;
  }
  /* What else the line holds after the letter's line: the end edges of the inline boxes it is in, where each line has
     them (`box-decoration-break: clone`). */
  for (size_t k = e->parent; k != SIZE_MAX; k = lp->b.elems[k].parent) {
    const Elem * q = &lp->b.elems[k];
    trail += q->cloned ? q->me + q->bpe : 0;
  }
  for (int c = 0; c < 3; c++) {
    Mark mark;
    Para o2, f2, * mp, * keep;
    bool twin2 = false, fits;
    size_t cut = 0;
    GLAYINLINE_FlowOptions fo;
    GLAYINLINE_Error ie;
    GLAYINLINE_Result lr;
    LetterRoom lroom;
    ParaLetter pl;
    double ladv = 0;
    if (c == 1) {
      if ((r = cut_at(w, j, advance + trail, &cut, error)) != GLAY_OK) {
        goto done;
      }
      if (cut <= wl->start || cut >= wl->end) {
        continue; /* (no opportunity in it: none of it stays; or its end, tried whole) */
      }
      if ((r = letter_cut_hold(a, w, j, cut, L->line_left, L->line_room, &probe, error)) != GLAY_OK) {
        goto done;
      }
      L->mark_cut = probe;
      L->mark_on = j + 1;
    }
    if (c < 2) {
      double left = 0, width = 0, dx = 0, m[2] = {0, 0};
      r = letter_line_box(&lp->b, e, j, &left, &width, &dx, m, clamped, error);
      L->mark_cut = NULL;
      L->mark_on = 0;
      holder_release(probe);
      probe = NULL;
      if (r != GLAY_OK) {
        goto done;
      }
      ladv = m[0] + width + m[1];
    }
    memset(&mark, 0, sizeof mark);
    mark.text = text;
    mark.length = length;
    mark.at = c < 2 ? end : start;
    mark.style = box_style(x->box);
    mark.stable = true;
    mark.line_start = start;
    mark.in_first = twin;
    mark.letter_line = true;
    mark.letter_advance = ladv;
    memset(&o2, 0, sizeof o2);
    memset(&f2, 0, sizeof f2);
    memset(&pl, 0, sizeof pl);
    pl.room = room;
    if ((r = paragraphs_make(x->env, x->box, x->flow, x->content_inline, &x->content_inline, x->letter_basis, x->atoms, x->atom_count, 0,
             &pl, &mark, a, x->fl, &o2, &f2, &twin2, clamped, error)) != GLAY_OK) {
      paragraph_free(a, &o2);
      paragraph_free(a, &f2);
      goto done;
    }
    mp = twin2 ? &f2 : &o2;
    if (twin2 != twin || mp->b.letter.lines != L->lines || !mp->b.letter.wrap_para || mp->h->mark_start == mp->h->mark_end) {
      paragraph_free(a, &o2);
      paragraph_free(a, &f2);
      r = fail(error, GLAY_ERR_INTERNAL, "A paragraph made again with a block overflow ellipsis had another initial letter", NULL);
      goto done;
    }
    memset(&fo, 0, sizeof fo);
    memset(&ie, 0, sizeof ie);
    lroom.left = 0;
    lroom.width = room > 0 ? room : 0;
    fo.boxes = letter_room_box;
    fo.ctx = &lroom;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    fo.start_byte = start;
    fo.end_byte = mp->h->mark_end >= mp->b.length ? 0 : mp->h->mark_end;
    lr = glayinline_paragraph_layout_boxes(mp->h->paragraph, &fo, &mp->h->layout, &ie);
    if (lr == GLAYINLINE_OK) {
      mp->h->laid_out = true;
    }
    if (lr != GLAYINLINE_OK || mp->h->layout.stopped_by_budget || mp->h->layout.line_count != 1 ||
        mp->h->layout.lines[0].end < mp->h->mark_end) {
      r = lr != GLAYINLINE_OK                ? to_glay(lr, &ie, error)
          : mp->h->layout.stopped_by_budget ? fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline")
                                            : fail(error, GLAY_ERR_INTERNAL, "layout-inline broke the line a block overflow ellipsis goes on",
                                                  "layout-inline");
      paragraph_free(a, &o2);
      paragraph_free(a, &f2);
      goto done;
    }
    fits = mp->h->layout.lines[0].extent <= mp->h->layout.lines[0].box.width + 1.0 / 128;
    if (!fits && c < 2) {
      paragraph_free(a, &o2);
      paragraph_free(a, &f2);
      continue;
    }
    if (!(keep = (Para *)a->calloc_fn(a->ctx, 1, sizeof *keep))) {
      paragraph_free(a, &o2);
      paragraph_free(a, &f2);
      r = fail(error, GLAY_ERR_OOM, "Out of memory holding a block overflow ellipsis's line", NULL);
      goto done;
    }
    *keep = *mp;
    paragraph_free(a, twin2 ? &o2 : &f2);
    L->mark_para = keep;
    L->mark_on = j + 1;
    L->mark_drops = c == 2;
    keep->b.letter.mark_on = j + 1;
    keep->b.letter.mark_drops = c == 2;
    if (c == 1) {
      /* Its line as the mark leaves it, from its own paragraph (the same text as `w`'s). */
      Letter * K = &keep->b.letter;
      r = letter_cut_hold(a, K->wrap_para, j, cut, K->line_left, K->line_room, &K->mark_cut, error);
    }
    goto done;
  }
  r = fail(error, GLAY_ERR_INTERNAL, "No line was made for a block overflow ellipsis", NULL);
done:
  holder_release(probe);
  a->free_fn(a->ctx, text);
  return r;
}

/* Each line of `p`'s layout a fragment, a child of `builder` at `*top` below `origin`, on from there. Under a line clamp
   (`em`), the lines after the clamp point are laid out and marked visually suppressed, and what the clamp needs measured
   is (Emit). */
/* ---- where out-of-flow boxes would have stood (CSS Positioned Layout 3, 3.1) ---- */

double glay__inline_static_offset(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Unit content_inline, bool first_line, bool * clamped) {
  GLAYINLINE_Align align = GLAYINLINE_ALIGN_START;
  GLAYINLINE_AlignLast last = GLAYINLINE_ALIGN_LAST_AUTO;
  bool hanging = false, each = false, rtl = gmark_css_flow_used_direction(flow) == GMARK_CSS_DIRECTION_RTL;
  double indent = 0, width = glay_unit_to_px(content_inline), off;
  /* (What either refuses, the box's own content is refused for.) */
  (void)read_align(env, style, &align, &last);
  (void)read_indent(env, style, &content_inline, &indent, &hanging, &each, clamped);
  if (first_line == hanging) {
    indent = 0;
  }
  off = align_offset(align, last, rtl, width - indent);
  return rtl ? width - off : indent + off;
}

/* The box of layout-inline's array an out-of-flow box is in: its innermost inline box's piece, 0 none. */
static size_t oof_tree_box(const Para * p, const OofAnchor * an) {
  for (size_t x = an->owner; x != SIZE_MAX; x = p->b.elems[x].parent) {
    const Elem * e = &p->b.elems[x];
    if (e->tree2 && p->b.mark_span < p->b.count && an->at > p->b.info[p->b.mark_span].start) {
      return e->tree2;
    }
    if (e->tree) {
      return e->tree;
    }
  }
  return 0;
}

/* Where one of a paragraph's out-of-flow boxes is: on line `line` (the count of lines: below the last), `pos` px from
   the content box's inline start. */
typedef struct OofPlace {
  size_t line; /* SIZE_MAX: not these lines' */
  double pos;
  bool in_annotation;    /* in a ruby annotation's text: `rect` is its static-position rectangle, from its line */
  bool in_letter;        /* in the initial letter on line `line`: oof_in_letter() says where once the letter is placed */
  GLAY_LogicalRect rect;
} OofPlace;

static GLAY_Result oof_query(const Holder * h, size_t at, size_t box, size_t before, GLAYINLINE_Anchor * out,
    GLAY_Error * error) {
  const GLAYINLINE_Paragraph * q = h->paragraph ? h->paragraph : h->base->paragraph;
  GLAYINLINE_Result r = glayinline_layout_anchor(q, &h->layout, at, box, before, out);
  if (r != GLAYINLINE_OK) {
    GLAYINLINE_Error ie;
    memset(&ie, 0, sizeof ie);
    return to_glay(r, &ie, error);
  }
  return GLAY_OK;
}

/* How many of the paragraph's boxes begin before out-of-flow box `an`, which box `box` of them (1 + its index; 0:
   none) holds: what places the empty ones where `an` is (glayinline_layout_anchor()). The boxes are in document order,
   and only an empty element's edges can be on either side of it there. */
static size_t oof_boxes_before(const Para * p, const OofAnchor * an, size_t box) {
  size_t before = box;
  for (size_t i = 0; i < p->b.ecount; i++) {
    const Elem * e = &p->b.elems[i];
    if (e->empty && e->tree > before && e->at == an->at && glay__box_tree_order(e->box, an->box) < 0) {
      before = e->tree;
    }
  }
  return before;
}

/* `box` among the out-of-flow boxes of annotation `a` and those nested in it: its entry, and the annotation's index
   path below `a` in `path` from `depth`, the path's length in `*length`. NULL: it is in none of them. */
static const AnnOof * ann_oof_find(const RubyAnn * a, const GLAY_Box * box, size_t * path, size_t depth, size_t * length,
    const RubyAnn ** in) {
  for (size_t i = 0; i < a->oof_count; i++) {
    if (a->oofs[i].box == box) {
      *length = depth;
      *in = a;
      return &a->oofs[i];
    }
  }
  for (size_t i = 0; i < a->child_count && depth < 64; i++) {
    const AnnOof * found;
    path[depth] = i;
    if ((found = ann_oof_find(&a->children[i], box, path, depth + 1, length, in)) != NULL) {
      return found;
    }
  }
  return NULL;
}

/* A length of layout-inline's as layout's, saturating. */
static GLAY_Unit oof_measure(double v, bool * clamped) {
  GLAY_Unit u;
  if (!glay_unit_from_measure(v, &u, clamped)) {
    *clamped = true;
    return glay_unit_zero();
  }
  return u;
}

/* The static-position rectangle of out-of-flow box `an` in a ruby annotation's text, where `an` is in one: its line in
   `out->line`, the rectangle from that line in `out->rect`: where it would stand along the annotation's text, between the
   line-over and line-under sides of the annotation's track (CSS Positioned Layout 3, the static-position rectangle of
   inline layout: those of the line box that would have held it; both pinned browsers put its top at the annotation's
   baseline instead). A block-level box's is the same, as ruby inlinifies what its annotations hold (CSS Ruby 1,
   box fix-up). `out` is unchanged where `an` is in no annotation, or its annotation is on no line. */
static GLAY_Result oof_in_annotation(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, double width,
    OofPlace * out, bool * clamped, GLAY_Error * error) {
  const Holder * h = p->h;
  const AnnOof * entry = NULL;
  const RubyAnn * in = NULL;
  size_t path[65], depth = 0;
  GLAYINLINE_Anchor found;
  const Holder * lh = h;
  bool column = vertical_flow(flow);
  for (size_t i = 0; i < h->ruby_of_count && !entry; i++) {
    if (h->ruby_of[i] != SIZE_MAX && h->ruby_of[i] < p->b.ruby_count) {
      path[0] = i;
      entry = ann_oof_find(&p->b.ruby[h->ruby_of[i]], an->box, path, 1, &depth, &in);
    }
  }
  if (!entry) {
    return GLAY_OK;
  }
  /* An annotation with no text is given layout-inline no boxes (ann_desc()). */
  bool bare = !in->span_count || !in->length || in->white_space;
  for (int again = 0; again < 2; again++) {
    const GLAYINLINE_Paragraph * q = lh->paragraph ? lh->paragraph : lh->base->paragraph;
    GLAYINLINE_Result r = glayinline_layout_annotation_anchor(q, &lh->layout, path, depth, bare ? 0 : entry->at,
        bare ? 0 : entry->in, bare ? 0 : entry->before, &found);
    if (r != GLAYINLINE_OK) {
      GLAYINLINE_Error ie;
      memset(&ie, 0, sizeof ie);
      return to_glay(r, &ie, error);
    }
    if (!found.shown || found.line >= h->layout.line_count || !p->fit || !p->fit[found.line] || lh != h) {
      break;
    }
    lh = p->fit[found.line]; /* the line as text-fit laid it again */
  }
  if (!found.shown || found.line >= h->layout.line_count) {
    return GLAY_OK;
  }
  const GLAYINLINE_Line * l = &lh->layout.lines[lh == h ? found.line : 0];
  double along = column ? found.box.y : found.box.x, length = column ? found.box.height : found.box.width;
  double thickness = column ? found.box.width : found.box.height;
  double across = from_block_start(flow, l,
      !column ? found.box.y : gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? found.box.x
                                                                                        : found.box.x + found.box.width);
  memset(&out->rect, 0, sizeof out->rect);
  if (found.vertical != column) {
    /* An inter-character annotation: a column in a row, the position down it. */
    out->rect.offset.inline_offset = oof_measure(far_start(flow) ? width - (along + length) : along, clamped);
    out->rect.offset.block_offset = oof_measure(found.position - l->box.y, clamped);
    out->rect.size.inline_size = oof_measure(length, clamped);
  }
  else {
    out->rect.offset.inline_offset = oof_measure(far_start(flow) ? width - found.position : found.position, clamped);
    out->rect.offset.block_offset = oof_measure(across, clamped);
    out->rect.size.block_size = oof_measure(thickness, clamped);
  }
  out->line = found.line;
  out->in_annotation = true;
  return GLAY_OK;
}

static GLAY_Result oof_in_letter(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, size_t * line,
    GLAY_LogicalRect * rect, bool * clamped, GLAY_Error * error);

/* Which of the out-of-flow boxes are sent, made when first asked for. */
static GLAY_Result oofs_claims(const Para * p, Emit * em, GLAY_Error * error) {
  if (!em->oof_claimed &&
      !(em->oof_claimed = (bool *)p->b.a->calloc_fn(p->b.a->ctx, p->b.oof_count, sizeof *em->oof_claimed))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory placing out-of-flow boxes", NULL);
  }
  return GLAY_OK;
}

/* The line of `p`'s layout the initial letter's object is on. */
static size_t letter_object_line(const Para * p) {
  const Holder * h = p->h;
  for (size_t li = 0; li < h->layout.line_count; li++) {
    for (size_t k = 0; k < h->layout.lines[li].run_count; k++) {
      if (p->b.info[h->layout.lines[li].runs[k].span].initial) {
        return li;
      }
    }
  }
  return SIZE_MAX;
}

/* Where each of `p`'s out-of-flow boxes that no paragraph before it has placed stands. */
static GLAY_Result oofs_resolve(Para * p, Emit * em, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, OofPlace ** out,
    bool * clamped, GLAY_Error * error) {
  const Holder * h = p->h;
  size_t n = h->layout.line_count;
  double width = glay_unit_to_px(content_inline);
  OofPlace * at;
  GLAY_Result r;
  *out = NULL;
  if (!em->oofs || !p->b.oof_count) {
    return GLAY_OK;
  }
  if ((r = oofs_claims(p, em, error)) != GLAY_OK) {
    return r;
  }
  if (!(at = (OofPlace *)p->b.a->calloc_fn(p->b.a->ctx, p->b.oof_count, sizeof *at))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory placing out-of-flow boxes", NULL);
  }
  *out = at;
  for (size_t k = 0; k < p->b.oof_count; k++) {
    const OofAnchor * an = &p->b.oofs[k];
    size_t box = oof_tree_box(p, an), line;
    GLAYINLINE_Anchor found;
    at[k].line = SIZE_MAX;
    if (em->oof_claimed[k] || (em->rest_follows && an->at > p->end_byte)) {
      continue;
    }
    if (an->letter && p->b.letter.on && !p->b.letter.atomic) {
      size_t on;
      GLAY_LogicalRect unplaced;
      if ((r = oof_in_letter(p, an, flow, &on, &unplaced, clamped, error)) != GLAY_OK) {
        return r;
      }
      at[k].line = letter_object_line(p);
      at[k].in_letter = true;
      if (on + 1 < p->b.letter.lines || at[k].line == SIZE_MAX) {
        /* (Those on the letter's earlier lines are emit_letter_lines()'s, sent with them.) */
        return fail(error, GLAY_ERR_INTERNAL, "An initial letter's line with an out-of-flow box was not laid out", NULL);
      }
    }
    else if (an->at < p->start_byte) {
      return fail(error, GLAY_ERR_INTERNAL, "An out-of-flow box before a multi-line initial letter was not sent", NULL);
    }
    else if (!n) {
      at[k].line = 0;
      at[k].pos = glay__inline_static_offset(p->b.env, p->b.root_style, flow, content_inline, true, clamped);
    }
    else {
      size_t before = oof_boxes_before(p, an, box);
      if ((r = oof_query(h, an->at, box, before, &found, error)) != GLAY_OK) {
        return r;
      }
      line = found.line;
      if (line >= n) {
        if (em->rest_follows) {
          continue;
        }
        at[k].pos = glay__inline_static_offset(p->b.env, p->b.root_style, flow, content_inline, false, clamped);
      }
      else {
        if (p->fit && p->fit[line] && (r = oof_query(p->fit[line], an->at, box, before, &found, error)) != GLAY_OK) {
          return r;
        }
        at[k].pos = far_start(flow) ? width - found.position : found.position;
        if (!found.shown) {
          /* (No paragraph here has a line limit: the block layout clamps lines itself.) */
          return fail(error, GLAY_ERR_INTERNAL, "layout-inline cut short a line that no limit was set on", "layout-inline");
        }
      }
      at[k].line = line;
      if ((r = oof_in_annotation(p, an, flow, width, &at[k], clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    em->oof_claimed[k] = true;
  }
  return GLAY_OK;
}

/* Send out-of-flow box `an` on its way, its static-position rectangle `rect` from child `child` of the block container's
   builder, or from its border box after `after` children. The relative insets of the inline boxes it is in move it. */
static GLAY_Result oof_send(const Para * p, Emit * em, const OofAnchor * an, const GMARK_CSS_Flow * flow,
    size_t child, size_t after, GLAY_LogicalRect rect, bool * clamped, GLAY_Error * error) {
  const GLAY_InlineEnv * env = p->b.env;
  GLAY_Oof e;
  GLAY_Result r;
  if ((r = glay__relative_chain(env->flow, env, an->box, env->inset_owner, &env->inset, glay__box_new_pass(an->box),
           &rect.offset, clamped, error)) != GLAY_OK) {
    return r;
  }
  memset(&e, 0, sizeof e);
  e.box = an->box;
  e.rect = rect;
  e.static_flow = *flow;
  e.child = child;
  e.after = after;
  return glay__oof_add(p->b.a, em->oofs, &e, error);
}

/* The static-position rectangle of `an` on a line `height` tall: of an inline-level box, across the line at `pos`; of a
   block-level one, across the content box, at the line's top, or its bottom where something precedes it there
   (`below`), the line it would have broken. */
static GLAY_LogicalRect oof_rect(const OofAnchor * an, double pos, GLAY_Unit content_inline, GLAY_Unit height, bool below,
    bool * clamped) {
  GLAY_LogicalRect rect;
  memset(&rect, 0, sizeof rect);
  if (glay__box_out_of_flow(an->box) == GLAY_OOF_WAS_BLOCK) {
    rect.offset.block_offset = below ? height : glay_unit_zero();
    rect.size.inline_size = content_inline;
  }
  else {
    if (!glay_unit_from_measure(pos, &rect.offset.inline_offset, clamped)) {
      rect.offset.inline_offset = glay_unit_zero();
      *clamped = true;
    }
    rect.size.block_size = height;
  }
  return rect;
}

/* Whether content of line `l` comes before byte `at`, so that a block there would start below the line. */
static bool oof_preceded(const Para * p, const GLAYINLINE_Line * l, const GMARK_CSS_Flow * flow, double width,
    size_t at, double pos) {
  double start = far_start(flow) ? width - l->offset - l->extent : l->offset;
  if (fabs(pos - start) > 1.0 / 128) {
    return true;
  }
  for (size_t k = 0; k < l->run_count; k++) {
    /* (An atomic inline of no size is content all the same.) */
    if (l->runs[k].start < at && (l->runs[k].advance > 0 || p->b.info[l->runs[k].span].atom != SIZE_MAX)) {
      return true;
    }
  }
  return false;
}

/* Where out-of-flow box `an`, in the inline initial letter of `p`, would have stood: the hypothetical box in the
   letter's own inline formatting (CSS Positioned Layout 3, 3.1; neither pinned browser makes an initial letter of
   content that holds one). The letter's line it is on in `*line`, its static-position rectangle in `*rect`, from the
   line that holds the letter's fragment (Letter::placed). */
static GLAY_Result oof_in_letter(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, size_t * line,
    GLAY_LogicalRect * rect, bool * clamped, GLAY_Error * error) {
  const Letter * L = &p->b.letter;
  GLAY_Result r;
  for (int last = L->lines > 1 ? 0 : 1; last < 2; last++) {
    Para lp = last ? *L->para : *L->wrap_para; /* (read, not owned) */
    lp.h = last ? L->h : L->wrap_para->h;
    lp.fit = NULL;
    const OofAnchor * in = NULL;
    for (size_t i = 0; i < lp.b.oof_count && !in; i++) {
      in = lp.b.oofs[i].box == an->box ? &lp.b.oofs[i] : NULL;
    }
    if (!in) {
      return fail(error, GLAY_ERR_INTERNAL, "An initial letter's paragraph lost an out-of-flow box in it", NULL);
    }
    size_t box = oof_tree_box(&lp, in), before = oof_boxes_before(&lp, in, box);
    GLAYINLINE_Anchor found;
    if ((r = oof_query(lp.h, in->at, box, before, &found, error)) != GLAY_OK) {
      return r;
    }
    if (!last && found.line + 1 >= L->lines) {
      continue;
    }
    size_t li = last ? L->last_line : found.line;
    if (li >= lp.h->layout.line_count) {
      return fail(error, GLAY_ERR_INTERNAL, "An initial letter has no line for an out-of-flow box in it", NULL);
    }
    const GLAYINLINE_Line * l = &lp.h->layout.lines[li];
    double width = L->placed_width, dx = L->placed_dx;
    double position = far_start(flow) ? width - found.position : found.position;
    double frag_dy = L->baseline - L->box_top - line_axis(flow, l);
    GLAY_Unit wide, high, down;
    OofPlace pl;
    memset(&pl, 0, sizeof pl);
    *line = last ? L->lines - 1 : found.line;
    if (!glay_unit_from_measure(width, &wide, clamped) || !glay_unit_from_measure(line_thickness(flow, l), &high, clamped) ||
        !glay_unit_from_measure(frag_dy, &down, clamped)) {
      return fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
    }
    if ((r = oof_in_annotation(&lp, in, flow, width, &pl, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (pl.in_annotation) {
      GLAY_Unit shift;
      if (!glay_unit_from_measure(far_start(flow) ? -dx : dx, &shift, clamped)) {
        return fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
      }
      *rect = pl.rect;
      rect->offset.inline_offset = glay_unit_add(rect->offset.inline_offset, shift, clamped);
    }
    else {
      *rect = oof_rect(in, far_start(flow) ? position - dx : position + dx, wide, high,
          oof_preceded(&lp, l, flow, width, in->at, position), clamped);
    }
    rect->offset.inline_offset = glay_unit_add(rect->offset.inline_offset, L->placed.inline_offset, clamped);
    rect->offset.block_offset = glay_unit_add(glay_unit_add(rect->offset.block_offset, down, clamped),
        L->placed.block_offset, clamped);
    return GLAY_OK;
  }
  return fail(error, GLAY_ERR_INTERNAL, "An initial letter has no line for an out-of-flow box in it", NULL);
}

static GLAY_Result emit_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    const Room * room, GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out,
    bool * clamped, GLAY_Error * error) {
  Holder * h = p->h;
  double width = glay_unit_to_px(content_inline);
  GLAY_Result r = GLAY_OK;
  size_t n = h->layout.line_count;
  const Holder * memo_of = NULL; /* export_axis()'s */
  double memo = 0;
  OofPlace * places = NULL;
  size_t next_oof = 0;
  if ((r = oofs_resolve(p, em, flow, content_inline, &places, clamped, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t li = 0; li < n; li++) {
    /* A line text-fit scaled is its own paragraph's one line (fit_lines()); the lines after a block overflow ellipsis's
       are what it displaced and the rest (ellipsis_make()). */
    bool tail = li >= p->tail_after;
    Holder * lh = p->fit && p->fit[li] ? p->fit[li] : h;
    size_t idx = lh == h ? li : 0;
    const GLAYINLINE_Line * l = &lh->layout.lines[idx];
    LineView v;
    bool ph = phantom(&p->b, h->text, l), suppressed = false;
    GLAY_FragmentBuilder * lb = NULL;
    GLAY_Fragment * lf = NULL;
    LineRef * held = NULL;
    GLAY_LogicalSize ls;
    GLAY_LogicalOffset at;
    GLAY_LogicalRect flat;
    GLAY_Unit height = glay_unit_zero(), height_pre = glay_unit_zero();
    memset(&flat, 0, sizeof flat);
    v.line = l;
    v.info = p->b.info;
    v.spans = lh->spans;
    v.text = lh->text;
    v.phantom = ph;
    v.resolution = glayinline_paragraph_resolution(lh->paragraph);
    v.scale = lh == h ? 1 : p->factor[li];
    v.dbh = lh->layout.dominant_baseline_height;
    if (!ph && (!glay_unit_from_measure(line_thickness(flow, l), &height, clamped) ||
                   !glay_unit_from_measure(li == p->ellipsis_line ? p->ellipsis_pre : line_thickness(flow, l), &height_pre, clamped))) {
      { r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline"); goto done; }
    }
    if (room->letter) {
      /* A line beside an initial letter that left it no room was moved past it toward the block end (room_box()): the
         lines are stacked here, so the gap layout-inline left before it is added. Only a letter leaves one. */
      const GLAYINLINE_Line * own = &h->layout.lines[li];
      double above = li ? line_block_pos(flow, &h->layout, &h->layout.lines[li - 1]) + line_thickness(flow, &h->layout.lines[li - 1])
                        : p->top;
      double at_pos = line_block_pos(flow, &h->layout, own);
      GLAY_Unit gap;
      if (at_pos - above > 1.0 / 128) {
        if (!glay_unit_from_measure(at_pos - above, &gap, clamped)) {
          { r = fail(error, GLAY_ERR_INTERNAL, "layout-inline placed a line at a position that is not a number", "layout-inline"); goto done; }
        }
        *top = glay_unit_add(*top, gap, clamped);
      }
    }
    if (tail) {
      /* Displaced content is not counted: where the clamp point follows the ellipsis's line, it is here; where it is
         the next opportunity after this formatting context, the content ends before these lines. */
      if (em->plan_found && !em->count.found) {
        em->count.found = true;
        em->reach = em->prev_end_pre;
        em->clamp_end = em->prev_end;
      }
      if (!em->plan_found && !em->tail_cut) {
        em->tail_cut = true;
        em->tail_top = *top;
      }
    }
    else if (em->clamping && !ph) {
      bool was = em->count.found;
      if (clamp_meet(&em->count) == CLAMP_FOUND && !was) {
        /* The clamp point: the content ends at the block-end edge of the line before it. */
        em->reach = em->prev_end_pre;
        em->clamp_end = em->prev_end;
      }
    }
    suppressed = (em->clamping && em->count.found) || tail;
    if ((r = glay_fragment_builder_create(a, NULL, flow, &lb, error)) != GLAY_OK) {
      goto done;
    }
    {
      LineRef * ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref);
      held = ref; /* the fragment owns it; `held` is for the offsets of its text, below */
      if (!ref) {
        glay_fragment_builder_discard(lb);
        { r = fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL); goto done; }
      }
      ref->h = lh;
      ref->line = idx;
      ref->suppressed = suppressed;
      ref->phantom = ph;
      gcu_atomic_size_fetch_add(&lh->refs, 1);
      glay__fragment_builder_attach(lb, ref, lineref_release);
      /* CSS Overflow 4, `text-overflow`: where the box clips, a mark in place of what overflows an edge whose value puts
         one. A line suppressed or with nothing on it has none. */
      if (!ph && !suppressed && em->marked &&
          (r = overflow_line(p, em, flow, li, lh, idx, ref, lb, error)) != GLAY_OK) {
        glay_fragment_builder_discard(lb);
        goto done;
      }
    }
    if (!ph && !suppressed) {
      /* The room left on the line before alignment, justification and group alignment, which `text-group-align` takes
         the least of (CSS Text 4): none where the content overflows. */
      GLAY_Unit left = glay_unit_zero();
      if (l->remaining > 0 && !glay_unit_from_px(l->remaining, &left, clamped)) {
        { r = fail(error, GLAY_ERR_INTERNAL, "A line's remaining room is not a number", NULL); goto done; }
      }
      out->line_room = out->has_line_room ? glay_unit_min_of(out->line_room, left) : left;
      out->has_line_room = true;
    }
    ls.inline_size = content_inline;
    ls.block_size = height;
    if ((r = glay_fragment_builder_set_size(lb, ls, error)) != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      goto done;
    }
    r = boxes_on_line(&p->b, &v, 0, width, lb, error);
    /* The atomic inlines on it, and the initial letter. */
    for (size_t k = 0; k < l->run_count && r == GLAY_OK; k++) {
      if (p->b.info[l->runs[k].span].initial && p->b.letter.on) {
        double pos = line_block_pos(flow, &lh->layout, l);
        r = p->b.letter.atomic ? atomic_letter_on_line(&p->b, &l->runs[k], width, room->first_top, pos, lb, error)
                               : letter_on_line(&p->b, &l->runs[k], p->b.letter.lines - 1, width, room->first_top, pos, lb, error);
      }
      else if (p->b.info[l->runs[k].span].atom != SIZE_MAX) {
        r = atom_on_line(&p->b, lh->spans, l, &l->runs[k], width, lb, error);
      }
    }
    if (r == GLAY_OK) {
      r = ruby_on_line(&p->b, h, &v, width, lb, error);
    }
    if (r == GLAY_OK) {
      /* The line's scrollable overflow (CSS Overflow 3, 2.2): the line box, its text's extent along it (which may
         pass the line box's end), and what each inline box and atomic inline on it adds. */
      GLAY_LogicalRect ov, tx, bare;
      ov.offset.inline_offset = glay_unit_zero();
      ov.offset.block_offset = glay_unit_zero();
      ov.size = ls;
      flat = ov;
      bare = ov;
      /* What it holds as layout placed it, before any transform or relative offset: the in-flow content a scroll
         container's end padding goes past (block.c). Scrollable overflow takes each where it is moved to. */
      glay__fragment_builder_children_inflow(lb, &flat, clamped);
      r = move_relative(&p->b, p->b.env->inset_owner, lb, error);
      if (r == GLAY_OK) {
        r = move_runs(&p->b, p->b.env->inset_owner, held, error);
      }
      glay__fragment_builder_children_overflow(lb, &ov, clamped);
      if (!ph && l->extent > 0 &&
          glay_unit_from_measure(far_start(flow) ? width - l->offset - l->extent : l->offset, &tx.offset.inline_offset, clamped) &&
          glay_unit_from_measure(l->extent, &tx.size.inline_size, clamped)) {
        tx.offset.block_offset = glay_unit_zero();
        tx.size.block_size = height;
        glay__logical_rect_union(&ov, &tx, clamped);
        glay__logical_rect_union(&flat, &tx, clamped);
        glay__logical_rect_union(&bare, &tx, clamped);
      }
      /* Its own extent, without what is on it: a perspective or a 3D rendering context of the block container it is in
         reaches the transformed atomic inlines on it past it (fragment.c). */
      glay__fragment_builder_set_bare(lb, bare);
      /* A block overflow ellipsis is in-flow content of its line, in its extent ("If any part of the block overflow
         ellipsis overflows, it is treated as scrollable overflow"). */
      glay__fragment_builder_set_inflow(lb, flat);
      if (r == GLAY_OK) {
        r = glay_fragment_builder_set_overflow(lb, ov, error);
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
    at.block_offset = glay_unit_add(origin.block_offset, *top, clamped);
    r = glay_fragment_builder_add_child(builder, lf, at, error);
    glay_fragment_unref(lf);
    if (r == GLAY_OK && suppressed) {
      r = glay_fragment_builder_suppress_child(builder, glay__fragment_builder_child_count(builder) - 1, error);
    }
    if (r != GLAY_OK) {
      goto done;
    }
    while (places && next_oof < p->b.oof_count && (places[next_oof].line == SIZE_MAX || places[next_oof].line <= li)) {
      const OofAnchor * an = &p->b.oofs[next_oof];
      const OofPlace * pl = &places[next_oof++];
      if (pl->line == li) {
        size_t child = glay__fragment_builder_child_count(builder) - 1;
        bool below = !ph && !pl->in_annotation && !pl->in_letter && oof_preceded(p, l, flow, width, an->at, pl->pos);
        GLAY_LogicalRect rect = pl->in_annotation ? pl->rect : oof_rect(an, pl->pos, content_inline, height, below, clamped);
        size_t on;
        if (pl->in_letter && (r = oof_in_letter(p, an, flow, &on, &rect, clamped, error)) != GLAY_OK) {
          goto done;
        }
        if ((r = oof_send(p, em, an, flow, child, 0, rect, clamped, error)) != GLAY_OK) {
          goto done;
        }
      }
    }
    if (!ph && !suppressed) {
      GLAY_Unit base;
      double axis = 0;
      if ((r = export_axis(a, flow, lh, l, &memo_of, &memo, &axis, error)) != GLAY_OK) {
        goto done;
      }
      if (!glay_unit_from_measure(axis, &base, clamped)) {
        { r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a baseline that is not a number", "layout-inline"); goto done; }
      }
      base = glay_unit_add(at.block_offset, base, clamped);
      if (!out->baselines.has_first) {
        out->baselines.has_first = true;
        out->baselines.first = base;
        out->baseline_source.first = p->b.root_style;
      }
      out->baselines.has_last = true;
      out->baselines.last = base;
      out->baseline_source.last = p->b.root_style;
      out->has_lines = true;
    }
    *top = glay_unit_add(*top, height, clamped);
    em->top_pre = glay_unit_add(em->top_pre, height_pre, clamped);
    if (!ph && !suppressed) {
      em->prev_end = *top;
      em->prev_end_pre = em->top_pre;
    }
  }
  /* What stands below the last line, after a forced break that ends it, or on no line at all. */
  for (; places && next_oof < p->b.oof_count; next_oof++) {
    const OofAnchor * an = &p->b.oofs[next_oof];
    GLAY_LogicalRect rect;
    if (places[next_oof].line == SIZE_MAX) {
      continue;
    }
    rect = oof_rect(an, places[next_oof].pos, content_inline, glay_unit_zero(), false, clamped);
    rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, origin.inline_offset, clamped);
    rect.offset.block_offset = glay_unit_add(origin.block_offset, *top, clamped);
    if ((r = oof_send(p, em, an, flow, SIZE_MAX, glay__fragment_builder_child_count(builder), rect,
             clamped, error)) != GLAY_OK) {
      goto done;
    }
  }
  r = GLAY_OK;
done:
  p->b.a->free_fn(p->b.a->ctx, places);
  return r;
}

/* Send the out-of-flow boxes that stand on line box `k` of a multi-line initial letter's lines before its last, the
   latest of `builder`'s children, `line` and `height` tall: those in the letter there, and on the first those before the
   letter. */
static GLAY_Result oofs_on_letter_line(const Para * p, Emit * em, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    size_t k, const GLAYINLINE_Line * line, GLAY_Unit height, GLAY_FragmentBuilder * builder, bool * clamped,
    GLAY_Error * error) {
  const Letter * L = &p->b.letter;
  double width = glay_unit_to_px(content_inline);
  GLAY_Result r;
  if (!em->oofs || !p->b.oof_count) {
    return GLAY_OK;
  }
  if ((r = oofs_claims(p, em, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < p->b.oof_count; i++) {
    const OofAnchor * an = &p->b.oofs[i];
    GLAY_LogicalRect rect;
    if (em->oof_claimed[i]) {
      continue;
    }
    if (an->letter) {
      size_t on;
      if ((r = oof_in_letter(p, an, flow, &on, &rect, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (on != k) {
        continue;
      }
    }
    else if (k == 0 && glay__box_tree_order(an->box, p->b.elems[L->elem].box) < 0) {
      /* The first line is its own paragraph's one: the block container's from its start to the letter's end. */
      size_t box = oof_tree_box(p, an);
      GLAYINLINE_Anchor found;
      if ((r = oof_query(L->only[0], an->at, box, oof_boxes_before(p, an, box), &found, error)) != GLAY_OK) {
        return r;
      }
      double pos = far_start(flow) ? width - found.position : found.position;
      rect = oof_rect(an, pos, content_inline, height, oof_preceded(p, line, flow, width, an->at, pos), clamped);
    }
    else {
      continue;
    }
    if ((r = oof_send(p, em, an, flow, glay__fragment_builder_child_count(builder) - 1, 0, rect, clamped,
             error)) != GLAY_OK) {
      return r;
    }
    em->oof_claimed[i] = true;
  }
  return GLAY_OK;
}

/* The line boxes of a multi-line initial letter's lines before its last (letter_only_make()), from `*top`, each a line
   fragment holding its line of the letter (letter_on_line()) and what is before the letter on the first, each `step` px
   below the one before; the lines of `p`, the paragraph whose first line holds the letter, follow (emit_lines()). They
   are line boxes as any are: a clamp opportunity is between two of them, they give the first baseline, and a line clamp
   suppresses those after its clamp point. */
static GLAY_Result emit_letter_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out, bool * clamped,
    GLAY_Error * error) {
  Letter * L = &p->b.letter;
  double width = glay_unit_to_px(content_inline);
  GLAY_Result r = GLAY_OK;
  const Holder * memo_of = NULL; /* export_axis()'s */
  double memo = 0;
  if (!L->only[0] || !L->only[1] || !L->wrap_para) {
    return fail(error, GLAY_ERR_INTERNAL, "A multi-line initial letter's lines were not laid out", NULL);
  }
  for (size_t k = 0; k + 1 < L->lines; k++) {
    /* The line a block overflow ellipsis goes on is its own paragraph's, the mark in (letter_mark()). */
    Para * kp = k + 1 == L->mark_on && L->mark_para ? L->mark_para : p;
    Holder * lh = kp != p ? kp->h : L->only[k == 0 ? 0 : 1];
    const GLAYINLINE_Line * l = &lh->layout.lines[0];
    const GLAYINLINE_Line * pre_l = &L->only[k == 0 ? 0 : 1]->layout.lines[0];
    LineView v;
    GLAY_FragmentBuilder * lb = NULL;
    GLAY_Fragment * lf = NULL;
    GLAY_LogicalSize ls;
    GLAY_LogicalOffset at;
    GLAY_LogicalRect ov, flat;
    GLAY_Unit height, height_pre, gap;
    LineRef * ref;
    bool suppressed;
    /* (Its block size as laid out without the mark, which "must not cause a reevaluation" of the clamp point.) */
    if (!glay_unit_from_measure(line_thickness(flow, l), &height, clamped) ||
        !glay_unit_from_measure(line_thickness(flow, pre_l), &height_pre, clamped) ||
        !glay_unit_from_measure(L->step - line_thickness(flow, l), &gap, clamped)) {
      return fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline");
    }
    if (em->clamping) {
      bool was = em->count.found;
      if (clamp_meet(&em->count) == CLAMP_FOUND && !was) {
        em->reach = em->prev_end_pre;
        em->clamp_end = em->prev_end;
      }
    }
    suppressed = em->clamping && em->count.found;
    memset(&v, 0, sizeof v);
    v.line = l;
    v.info = kp->b.info;
    v.spans = lh->spans;
    v.text = lh->text;
    v.resolution = glayinline_paragraph_resolution(kp->h->paragraph);
    v.scale = 1;
    v.dbh = lh->layout.dominant_baseline_height;
    if ((r = glay_fragment_builder_create(a, NULL, flow, &lb, error)) != GLAY_OK) {
      return r;
    }
    if (!(ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref))) {
      glay_fragment_builder_discard(lb);
      return fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    ref->h = lh;
    ref->line = 0;
    gcu_atomic_size_fetch_add(&lh->refs, 1);
    glay__fragment_builder_attach(lb, ref, lineref_release);
    ls.inline_size = content_inline;
    ls.block_size = height;
    if ((r = glay_fragment_builder_set_size(lb, ls, error)) != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      return r;
    }
    r = boxes_on_line(&kp->b, &v, 0, width, lb, error);
    for (size_t j = 0; j < l->run_count && r == GLAY_OK; j++) {
      if (kp->b.info[l->runs[j].span].initial) {
        double pos = line_block_pos(flow, &lh->layout, l);
        r = letter_on_line(&kp->b, &l->runs[j], k, width, pos, pos, lb, error);
      }
      else if (kp->b.info[l->runs[j].span].atom != SIZE_MAX) {
        r = atom_on_line(&kp->b, lh->spans, l, &l->runs[j], width, lb, error);
      }
    }
    if (r == GLAY_OK) {
      ov.offset.inline_offset = glay_unit_zero();
      ov.offset.block_offset = glay_unit_zero();
      ov.size = ls;
      flat = ov;
      glay__fragment_builder_set_bare(lb, ov);
      glay__fragment_builder_children_inflow(lb, &flat, clamped);
      glay__fragment_builder_set_inflow(lb, flat);
      if ((r = move_relative(&kp->b, kp->b.env->inset_owner, lb, error)) == GLAY_OK &&
          (r = move_runs(&kp->b, kp->b.env->inset_owner, ref, error)) == GLAY_OK) {
        glay__fragment_builder_children_overflow(lb, &ov, clamped);
        r = glay_fragment_builder_set_overflow(lb, ov, error);
      }
    }
    if (r != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      return r;
    }
    glay_fragment_builder_set_clamped(lb, *clamped);
    if ((r = glay_fragment_builder_finish(lb, &lf, error)) != GLAY_OK) {
      return r;
    }
    at.inline_offset = origin.inline_offset;
    at.block_offset = glay_unit_add(origin.block_offset, *top, clamped);
    r = glay_fragment_builder_add_child(builder, lf, at, error);
    glay_fragment_unref(lf);
    if (r == GLAY_OK && suppressed) {
      r = glay_fragment_builder_suppress_child(builder, glay__fragment_builder_child_count(builder) - 1, error);
    }
    if (r == GLAY_OK) {
      r = oofs_on_letter_line(p, em, flow, content_inline, k, l, height, builder, clamped, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    if (!suppressed) {
      GLAY_Unit base;
      double axis = 0;
      if ((r = export_axis(a, flow, lh, l, &memo_of, &memo, &axis, error)) != GLAY_OK) {
        return r;
      }
      if (!glay_unit_from_measure(axis, &base, clamped)) {
        return fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a baseline that is not a number", "layout-inline");
      }
      base = glay_unit_add(at.block_offset, base, clamped);
      if (!out->baselines.has_first) {
        out->baselines.has_first = true;
        out->baselines.first = base;
        out->baseline_source.first = p->b.root_style;
      }
      out->baselines.has_last = true;
      out->baselines.last = base;
      out->baseline_source.last = p->b.root_style;
      out->has_lines = true;
    }
    *top = glay_unit_add(*top, height, clamped);
    em->top_pre = glay_unit_add(em->top_pre, height_pre, clamped);
    if (!suppressed) {
      em->prev_end = *top;
      em->prev_end_pre = em->top_pre;
    }
    /* The next line box is below the letter's margin box on this one. */
    *top = glay_unit_add(*top, gap, clamped);
    em->top_pre = glay_unit_add(em->top_pre, glay_unit_sub(glay_unit_add(gap, height, clamped), height_pre, clamped), clamped);
  }
  return GLAY_OK;
}

/* The first and last paragraphs of `laid` that have a line that is not phantom, and that line. */
static const Para * first_real(const Laid * laid) {
  const Para * ps[2] = {laid->first, laid->rest};
  for (int i = 0; i < 2; i++) {
    if (ps[i] && ps[i]->h->laid_out) {
      for (size_t k = 0; k < ps[i]->h->layout.line_count; k++) {
        if (!phantom(&ps[i]->b, ps[i]->h->text, &ps[i]->h->layout.lines[k])) {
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
        if (!phantom(&ps[i]->b, ps[i]->h->text, &ps[i]->h->layout.lines[k])) {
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

/* The paragraphs of `box`'s inline formatting context: the ordinary one, `o`, and when a ::first-line styles its first
   line, that line's, `f` (`*twin` then true). Both paragraph_free() whatever this returns. */
static GLAY_Result paragraphs_make(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit edge_basis,
    const GLAY_Unit * indent_basis, const GLAY_Size * letter_basis, const GLAY_InlineAtom * atoms, size_t atom_count, int pass,
    const ParaLetter * pl, const Mark * mark, const GLAY_Allocator * a, FirstLine * fl, Para * o, Para * f, bool * twin, bool * clamped,
    GLAY_Error * error) {
  GLAY_Result r;
  memset(f, 0, sizeof *f);
  *twin = false;
  first_line_of(env, box, fl);
  if ((r = paragraph_make(env, box, flow, edge_basis, indent_basis, letter_basis, atoms, atom_count, pass, NULL, pl, mark, a, o, clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (!fl->style || !o->b.length) {
    return GLAY_OK;
  }
  /* The first line's paragraph: the same text, each box in its style on the first line (set_in()). */
  r = paragraph_make(env, box, flow, edge_basis, indent_basis, letter_basis, atoms, atom_count, pass, fl, pl, mark, a, f, clamped, error);
  *twin = true;
  return r;
}

/* A `text-overflow` mark of value `v` for the lines of the ordinary paragraph `o`: its text (mark_text(), under the
   paragraph's white space), laid out by mark_lay() in direction `dir`, the bidi paragraph's of the lines it marks ("treated
   as if they were wrapped in an anonymous inline with 'unicode-bidi: isolate' which inherits 'direction' from the bidi
   paragraph"). NULL where the string is left empty. */
static GLAY_Result overflow_mark_make(const GLAY_InlineEnv * env, const Para * o, const GMARK_CSS_Value * v, GFNT_BidiDirection dir,
    const GLAY_Allocator * a, OverflowMark ** out, GLAY_Error * error) {
  OverflowMark * m;
  GLAY_Result r;
  *out = NULL;
  if (!(m = (OverflowMark *)a->calloc_fn(a->ctx, 1, sizeof *m))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory making a text-overflow mark", NULL);
  }
  gcu_atomic_size_init(&m->refs, 1);
  m->a = a;
  if ((r = mark_text(env, v, o->po.white_space_collapse, o->h->strut.content_language, &m->text, &m->length, error)) != GLAY_OK ||
      !m->text) {
    overflow_mark_release(m);
    return r;
  }
  if ((r = mark_lay(a, o, dir, m->text, m->length, false, &m->paragraph, &m->layout, &m->advance, error)) != GLAY_OK) {
    overflow_mark_release(m);
    return r;
  }
  *out = m;
  return GLAY_OK;
}

/* `text-overflow` of the lines of `box` (Emit), whose ordinary paragraph is `o`: an anonymous block's is its block
   container's ("anonymous block boxes ... take their value from their non-anonymous block container", CSS Overflow 4),
   and it applies "to block containers" that clip ("overflow other than visible"). Its marks are laid out once for every
   line of its direction: the block's, and under `unicode-bidi: plaintext`, where a line takes its bidi paragraph's (CSS
   Text 3, 7.3), the other too. */
static GLAY_Result overflow_marks(const GLAY_InlineEnv * env, const GLAY_Box * box, const Para * o, const GLAY_Allocator * a,
    Emit * em, GLAY_Error * error) {
  const GLAY_Box * owner = box;
  const GMARK_CSS_Computed_Style * s;
  const GMARK_CSS_Value * v[GLAY_OVERFLOW_MARK_SLOTS];
  GLAY_Result r;
  while (owner && glay_box_anonymous(owner)) {
    owner = glay_box_parent(owner);
  }
  if (!owner || !(s = box_style(owner)) || (glay__is_keyword(get(s, env->flow->overflow_x), "visible") &&
                                            glay__is_keyword(get(s, env->flow->overflow_y), "visible"))) {
    return GLAY_OK;
  }
  glay__text_overflow_marks(env->flow, s, v);
  for (int k = 0; k < GLAY_OVERFLOW_MARK_SLOTS; k++) {
    for (int rtl = 0; rtl < 2 && v[k]; rtl++) {
      if (rtl != (o->po.direction == GFNT_BIDI_RTL) && o->po.unicode_bidi != GLAYINLINE_UNICODE_BIDI_PLAINTEXT) {
        continue;
      }
      if ((r = overflow_mark_make(env, o, v[k], rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR, a, &em->marks[k][rtl], error)) != GLAY_OK) {
        return r;
      }
      em->marked = em->marked || em->marks[k][rtl];
    }
  }
  return GLAY_OK;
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
  if ((r = paragraphs_make(env, box, flow, width, &width, letter_basis, atoms, atom_count, pass, &pl, NULL, a, &fl, &p, &q, &twin,
           clamped, error)) != GLAY_OK) {
    goto done;
  }
  {
    const Letter * letter = twin ? &q.b.letter : &p.b.letter;
    room.width = glay_unit_to_px(width);
    room.letter = letter->on ? letter : NULL;
    room.rtl = far_start(flow);
    if (letter->on && letter->lines > 1) {
      if ((r = letter_only_make(twin ? &q : &p, glay_unit_to_px(width), error)) != GLAY_OK) {
        goto done;
      }
      room.from = letter->from;
    }
  }
  if ((r = lay_paragraphs(&p, twin ? &q : NULL, &room, 0, &laid, error)) != GLAY_OK) {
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
        c = column_find(columns, key);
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
            r = fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's inter-character columns", NULL);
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
            if ((r = ann_box_edges(&pp->b, ra->boxes[0].style, true, &e, error)) != GLAY_OK) {
              goto done;
            }
            edges = e.ms + e.bps + e.bpe + e.me;
          }
          edges = la->box.height - edges;
          if (!glay_unit_from_measure(edges > 0 ? edges : 0, &c->basis, clamped)) {
            r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a column height that is not a number", "layout-inline");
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
  paragraph_free(a, &p);
  paragraph_free(a, &q);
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
  const double half = 1.0 / 128; /* half a unit of layout-inline's */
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

GLAY_Result glay__inline_layout(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    const GLAY_Size * percent_block, GLAY_LogicalOffset origin, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_LineClamp * clamp,
    const GLAY_TextGroup * group, GLAY_FragmentBuilder * builder, GLAY_OofList * oofs,
    const GLAY_Allocator * a, GLAY_InlineOut * out, bool * clamped,
    GLAY_Error * error) {
  Para p, q;
  FirstLine fl;
  Trim tr;
  Room room;
  Laid laid;
  Emit em;
  bool twin = false, clamp_found = false;
  double shift = 0, trim_start = 0, trim_end = 0, pre_height = 0;
  size_t pre = 0;         /* a multi-line initial letter's lines before its last */
  size_t letter_kept = 0; /* of its line boxes before its last, how many are before a clamp point among or right after them (0: none) */
  const Letter * letter;
  GLAY_Unit top = glay_unit_zero(), lift;
  ParaLetter pl;
  GLAY_Size letter_basis[2];
  GLAY_Result r;
  memset(out, 0, sizeof *out);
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
  if ((r = paragraphs_make(env, box, flow, content_inline, &content_inline, letter_basis, atoms, atom_count, 0, &pl, NULL, a, &fl, &p, &q, &twin,
           clamped, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = overflow_marks(env, box, &p, a, &em, error)) != GLAY_OK) {
    goto done;
  }
  /* The initial letter is the first line's: a raised one (its margin box above the first line box's top) moves every
     line down to keep it inside the block (CSS Inline 3, 7.4). */
  letter = twin ? &q.b.letter : &p.b.letter;
  if (twin) {
  }
  memset(&room, 0, sizeof room);
  room.width = glay_unit_to_px(content_inline);
  room.letter = letter->on ? letter : NULL;
  room.rtl = far_start(flow);
  if (letter->on && letter->top < 0) {
    shift = -letter->top;
  }
  if (letter->on && letter->lines > 1) {
    /* A multi-line initial letter (letter_lines()): its lines before its last are line boxes of their own, and the
       paragraph's lines begin at its last, that many steps down. */
    if ((r = letter_only_make(twin ? &q : &p, glay_unit_to_px(content_inline), error)) != GLAY_OK) {
      goto done;
    }
    room.from = letter->from;
    pre = letter->lines - 1;
    pre_height = (double)pre * letter->step;
  }
  if ((r = lay_paragraphs(&p, twin ? &q : NULL, &room, shift + pre_height, &laid, error)) != GLAY_OK) {
    goto done;
  }
  if (room.letter && p.po.unicode_bidi == GLAYINLINE_UNICODE_BIDI_PLAINTEXT) {
    /* Under `unicode-bidi: plaintext` the first line's inline base direction is its bidi paragraph's (CSS Text 3, 7.3),
       which its text decides whatever the room: where that puts its start on the other side from the block's, the
       initial letter, at the start of its line, takes its room there, and the lines are laid out again. */
    const Para * fp = laid.first ? laid.first : laid.rest;
    if (fp && fp->h->layout.line_count && line_far(flow, &p.po, &fp->h->layout.lines[0]) != room.rtl) {
      room.rtl = !room.rtl;
      if (laid.first) {
        glayinline_layout_free(&laid.first->h->layout);
        laid.first->h->laid_out = false;
      }
      if (laid.rest) {
        glayinline_layout_free(&laid.rest->h->layout);
        laid.rest->h->laid_out = false;
      }
      if ((r = lay_paragraphs(&p, twin ? &q : NULL, &room, shift + pre_height, &laid, error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  /* text-fit (CSS Text 5), over the first line's paragraph and the ordinary one. */
  if ((r = fit_lines(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &laid, &room, error)) != GLAY_OK) {
    goto done;
  }
  if (laid.first) {
  }
  if (laid.rest) {
  }
  /* A line clamp (CSS Overflow 4): where its clamp point falls among these lines, and the block overflow ellipsis. */
  if (clamp && clamp->active) {
    Para * ep = NULL;
    size_t eli = SIZE_MAX;
    ClampCount c;
    em.clamping = true;
    em.count.lines = clamp->lines;
    em.count.skip = clamp->skip;
    /* A multi-line initial letter's lines before its last are line boxes before these (emit_letter_lines()). Where the
       clamp point follows one, the line the block overflow ellipsis goes on holds only the letter's line. */
    c = em.count;
    for (size_t k = 0; k < pre && !clamp_found; k++) {
      if ((clamp_found = clamp_meet(&c) == CLAMP_FOUND)) {
        letter_kept = k; /* its lines from the k-th on are suppressed */
      }
    }
    if (!clamp_found) {
      clamp_plan(&laid, c, clamp->follows, &ep, &eli, &clamp_found);
    }
    if (pre && clamp_found && !ep) {
      /* Before the clamp point: `letter_kept` of its line boxes, or all of them where it is the opportunity after the
         last (before the first line of the normal text, which holds the letter's last line). The block overflow
         ellipsis goes on the last of them (letter_mark()). */
      Relay x;
      letter_kept = letter_kept ? letter_kept : pre;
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
      if ((r = letter_mark(&x, &p, twin ? &q : &p, twin, letter_kept - 1, clamped, error)) != GLAY_OK) {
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
      x.relaid = false;
      if ((r = ellipsis_make(&x, &p, &q, &twin, &laid, c, clamp->follows, &ep, &eli, &clamp_found, clamped, error)) != GLAY_OK) {
        goto done;
      }
      em.plan_found = clamp_found;
      /* The lines made again: text-fit over them, the ellipsis's line with it. */
      if (x.relaid && (r = fit_lines(env, (const GMARK_CSS_Computed_Style *)glay_box_style(box), &laid, &room, error)) != GLAY_OK) {
        goto done;
      }
    }
  }
  /* text-box-trim (CSS Inline 3, 6.1): the first line box's over side and the last's under side, measured against the
     root inline box's font on that line (layout-inline's). */
  trims_of(env, box, &tr);
  if (tr.start || tr.end) {
    const Para * fp = first_real(&laid), * lp = last_real(&laid);
    GLAYINLINE_Error ie;
    GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
    double ts = 0, te = 0;
    memset(&ie, 0, sizeof ie);
    if (tr.start && fp) {
      /* A first or last line text-fit scaled is trimmed by its own paragraph's one line and strut; the first line of a
         multi-line initial letter is its own line box (letter_only_make()). */
      const Holder * th = pre ? letter->only[0] : fp->fit && fp->fit[0] ? fp->fit[0] : fp->h;
      if ((lr = glayinline_text_box_trim(&th->layout, &th->strut, tr.over, tr.under, &ts, &te, &ie)) != GLAYINLINE_OK) {
        r = to_glay(lr, &ie, error);
        goto done;
      }
      trim_start = ts;
    }
    /* Where a clamp point is among the lines, the last line box of the container is after it, suppressed: the last line
       before it is not trimmed. */
    if (tr.end && lp && !clamp_found) {
      const Holder * th = lp->fit && lp->fit[lp->fit_count - 1] ? lp->fit[lp->fit_count - 1] : lp->h;
      if ((lr = glayinline_text_box_trim(&th->layout, &th->strut, tr.over, tr.under, &ts, &te, &ie)) != GLAYINLINE_OK) {
        r = to_glay(lr, &ie, error);
        goto done;
      }
      trim_end = te;
    }
  }
  if (!glay_unit_from_measure(shift - trim_start, &top, clamped)) {
    r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
    goto done;
  }
  em.top_pre = em.prev_end = em.prev_end_pre = top;
  em.oofs = oofs;
  em.rest_follows = laid.first && laid.rest;
  if (pre && (r = emit_letter_lines(twin ? &q : &p, flow, content_inline, origin, builder, a, &top, &em, out, clamped, error)) != GLAY_OK) {
    goto done;
  }
  if ((laid.first && (r = emit_lines(laid.first, flow, content_inline, origin, &room, builder, a, &top, &em, out, clamped, error)) != GLAY_OK) ||
      (laid.rest && (r = emit_lines(laid.rest, flow, content_inline, origin, &room, builder, a, &top, &em, out, clamped, error)) != GLAY_OK)) {
    goto done;
  }
  if (em.count.found != clamp_found) {
    r = fail(error, GLAY_ERR_INTERNAL, "The line clamp's two counts through the lines disagree", NULL);
    goto done;
  }
  if (em.tail_cut) {
    top = em.tail_top;
  }
  if (!glay_unit_from_measure(trim_end, &lift, clamped)) {
    r = fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
    goto done;
  }
  top = glay_unit_sub(top, lift, clamped);
  if (letter->on) {
    /* A letter that reaches below the last line: the block holds it. Its exclusion of the blocks after it, as a float's,
       is step 7's. */
    GLAY_Unit bottom;
    /* (Its last kept line's, where a clamp point is among its lines: the one the block overflow ellipsis is on, unless
       the mark displaced all of the letter's line there, and then none where that is its first.) */
    size_t shown = letter_kept && letter->mark_drops ? letter_kept - 1 : letter_kept;
    double last_top = shift + (letter_kept ? (double)(shown ? shown - 1 : 0) * letter->step : pre_height);
    if ((!letter_kept || shown) && glay_unit_from_measure(last_top + letter->bottom, &bottom, clamped)) {
      if (glay_unit_cmp(bottom, top) > 0) {
        top = bottom;
      }
      /* Its line is before the clamp point (letter_kept, else its last is on the first line of the normal text, which a
         clamp point between lines always follows). */
      if (em.count.found && glay_unit_cmp(bottom, em.reach) > 0) {
        em.reach = bottom;
      }
      if (em.count.found && glay_unit_cmp(bottom, em.clamp_end) > 0) {
        em.clamp_end = bottom;
      }
    }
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
  memset(&env->group, 0, sizeof env->group);
  for (int k = 0; k < GLAY_OVERFLOW_MARK_SLOTS; k++) {
    overflow_mark_release(em.marks[k][0]);
    overflow_mark_release(em.marks[k][1]);
  }
  a->free_fn(a->ctx, em.oof_claimed);
  paragraph_free(a, &p);
  paragraph_free(a, &q);
  return r;
}

/* What line `i` of `layout` needs to fit without overflowing: its text, and the indent where the line has one (CSS Text 4,
   `text-indent`: the first line, each line after a forced break under each-line, every other line under hanging),
   never below zero. `first` says it is the paragraph's first line and `after_break` that the line before it ended at a
   forced break (its `last` flag), so it begins one. */
static double line_need(const GLAYINLINE_Line * l, bool first, bool after_break, const GLAYINLINE_ParagraphOptions * po) {
  bool begins = first || (po->indent_each_line && after_break);
  bool indented = begins != po->hanging_indent;
  double need = l->extent + (indented ? po->text_indent : 0);
  return need > 0 ? need : 0;
}

GLAY_Result glay__inline_measure(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, GLAY_Intrinsic * out,
    bool * clamped, GLAY_Error * error) {
  Para p, q;
  FirstLine fl;
  bool twin = false;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  GLAYINLINE_Layout lay;
  double px[2] = {0, 0};
  GLAY_Unit zero = glay_unit_zero();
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
      paragraph_free(a, &p);
      paragraph_free(a, &q);
      memset(&pl, 0, sizeof pl);
      pl.room = k == 0 ? 0 : INFINITY;
      if ((r = paragraphs_make(env, box, flow, zero, &zero, letter_basis, atoms, atom_count, atom_count ? k + 1 : 0, &pl, NULL, a, &fl, &p, &q, &twin,
               clamped, error)) != GLAY_OK) {
        goto done;
      }
    }
    const Letter * L = twin ? &q.b.letter : &p.b.letter;
    /* The widest stretch after the first line's (the letter's own), which an initial letter's lines hold beside it. */
    double rest = 0;
    if (!twin && p.po.text_indent == 0 && !(k == 0 && L->on)) {
      /* layout-inline's own: the widest unbreakable stretch, and the widest line between forced breaks, inline box
         edges and objects counted where they fall. */
      if ((k == 0 ? glayinline_paragraph_min_content(p.h->paragraph, &px[0])
                  : glayinline_paragraph_max_content(p.h->paragraph, &px[1])) != GLAYINLINE_OK) {
        r = fail(error, GLAY_ERR_INTERNAL, "layout-inline refused to measure a paragraph it made", "layout-inline");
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
      memset(&room, 0, sizeof room);
      memset(&laid, 0, sizeof laid);
      room.width = k == 0 ? 0.0 : GLAYINLINE_UNBOUNDED;
      if (!twin) {
        if ((lr = glayinline_paragraph_layout(p.h->paragraph, room.width, &p.h->layout, &ie)) != GLAYINLINE_OK) {
          r = to_glay(lr, &ie, error);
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
            r = fail(error, GLAY_ERR_INTERNAL, "layout-inline refused to measure a paragraph it made", "layout-inline");
            goto done;
          }
          room.width = (wt > wo ? wt : wo) + 1;
        }
        if ((r = lay_paragraphs(&p, &q, &room, 0, &laid, error)) != GLAY_OK) {
          goto done;
        }
      }
      if ((laid.first && laid.first->h->layout.stopped_by_budget) || (laid.rest && laid.rest->h->layout.stopped_by_budget)) {
        r = fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget measuring a paragraph", "layout-inline");
        goto done;
      }
      for (int j = 0; j < 2; j++) {
        const Para * pp = j == 0 ? laid.first : laid.rest;
        for (size_t i = 0; pp && i < pp->h->layout.line_count; i++) {
          const GLAYINLINE_Line * l = &pp->h->layout.lines[i];
          double need = line_need(l, first, prev && prev->last, &p.po);
          px[k] = need > px[k] ? need : px[k];
          if (!first) {
            rest = need > rest ? need : rest;
          }
          prev = l;
          first = false;
        }
      }
      if (laid.first) {
        glayinline_layout_free(&laid.first->h->layout);
        laid.first->h->laid_out = false;
      }
      if (laid.rest) {
        glayinline_layout_free(&laid.rest->h->layout);
        laid.rest->h->laid_out = false;
      }
    }
    if (k == 0 && L->on && L->bottom - L->top > 0) {
      /* An initial letter keeps the lines its margin box reaches after the first clear of it (CSS Inline 3, 7.5, the
         exclusion of `initial-letter-wrap: none`; the other wraps take less): laid out at zero width, the first line
         holds the letter and what no break parts from it, and each later line one stretch, any of which can be the
         line beside it. The letter is counted once: the stretches beside it are the later lines', not the first's. */
      double beside = L->advance + rest;
      px[0] = beside > px[0] ? beside : px[0];
    }
    if (L->on && L->lines > 1) {
      /* A multi-line initial letter's lines before its last, each on a line box of its own (letter_lines()). */
      px[k] = L->need > px[k] ? L->need : px[k];
    }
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
  paragraph_free(a, &q);
  return r;
}

GLAY_Result glay__inline_check_atomic_letter(GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_InlineRefuseFn refuse, void * user,
    bool * built, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = box_style(box);
  const GLAY_Box * owner = glay_box_parent(box);
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  Verdict v[3];
  GLAY_Result r;
  *built = false;
  while (owner && glay_box_mode(owner) == &env->inline_mode) {
    owner = glay_box_parent(owner);
  }
  if (!s || !owner || !box_style(owner)) {
    return GLAY_OK;
  }
  v[0] = read_initial(env, s, &in);
  v[1] = read_letter_align(env, s, &align, &border_box);
  v[2] = read_letter_wrap(env, s, &wrap);
  for (int i = 0; i < 3; i++) {
    if ((r = deliver(v[i], refuse, user, error)) != GLAY_OK) {
      return r;
    }
  }
  if (in.size == 0 || v[0].feature || v[0].internal || v[1].feature || v[1].internal || v[2].feature || v[2].internal) {
    return GLAY_OK;
  }
  *built = true;
  return GLAY_OK;
}

GLAY_Result glay__inline_letter_block(GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_Size * border_block, bool * clamped,
    GLAY_Error * error) {
  const GLAY_Box * owner = glay_box_parent(box);
  const GMARK_CSS_Computed_Style * ls;
  const void * line = NULL;
  FirstLine fl;
  GLAYINLINE_TextStyle body;
  LetterFrame fr;
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  bool border_box = false;
  double root_size = 0, over = 0, under = 0;
  GLAY_Result r;
  border_block->kind = GLAY_SIZE_INDEFINITE;
  border_block->value = glay_unit_zero();
  if (!env || !glay__box_atomic_letter(box)) {
    return GLAY_OK;
  }
  while (owner && glay_box_mode(owner) == &env->inline_mode) {
    owner = glay_box_parent(owner);
  }
  if (!owner) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic initial letter is in no block container", NULL);
  }
  /* Its root inline box on the first line: the first line's paragraph's (paragraph_make(), set_in()), which the letter
     is on. */
  first_line_of(env, owner, &fl);
  if (fl.style) {
    line = glay__box_line_style(owner);
  }
  ls = (const GMARK_CSS_Computed_Style *)(line ? line : glay_box_style(owner));
  read_size(env, ls, &root_size, clamped);
  if ((r = text_style(env, ls, &body, clamped, error)) != GLAY_OK ||
      (r = letter_frame(env, owner, ls, &body, box_style(box), root_size, &fr, clamped, error)) != GLAY_OK) {
    return r;
  }
  read_initial(env, box_style(box), &in);
  if ((r = initial_limit(&in, error)) != GLAY_OK) {
    return r;
  }
  read_letter_align(env, box_style(box), &align, &border_box);
  /* "its block size is determined as for an inline initial letter with border-box alignment" (Sizing the Initial Letter
     Box): its border box spans the body's over point on the first line to its under point on line `size`, for its
     alignment (letter_points()). */
  if ((r = letter_points(&body, align, &fr, in.size, &over, &under, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(under - over, &border_block->value, clamped)) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic initial letter's block size is not a number", NULL);
  }
  border_block->kind = GLAY_SIZE_DEFINITE;
  return GLAY_OK;
}

uint8_t glay__inline_text_group(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = get(style, env->t.text_group_align);
  return (uint8_t)(glay__is_keyword(v, "start")    ? GLAY_TEXT_GROUP_START
                   : glay__is_keyword(v, "end")    ? GLAY_TEXT_GROUP_END
                   : glay__is_keyword(v, "left")   ? GLAY_TEXT_GROUP_LEFT
                   : glay__is_keyword(v, "right")  ? GLAY_TEXT_GROUP_RIGHT
                   : glay__is_keyword(v, "center") ? GLAY_TEXT_GROUP_CENTER
                                                   : GLAY_TEXT_GROUP_NONE);
}
