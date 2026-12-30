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
 * Ruby in inline layout (CSS Ruby 1; design.md §12): the content of the annotations and the verdict on a planned ruby
 * (ruby.c), the paragraph's ruby made for layout-inline, and the fragments of the annotations on a line.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/markup/css/css_registry.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- ruby (CSS Ruby 1; the structure is ruby.c's) ---- */

void glay__inline_ruby_ann_free(const GLAY_Allocator * a, RubyAnn * x) {
  for (size_t i = 0; i < x->child_count; i++) {
    glay__inline_ruby_ann_free(a, &x->children[i]);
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

uint32_t glay__inline_char_before(const char * t, size_t end) {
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
   space at the start or end of its line (phase II). Inter-annotation white space (2.2 step 6) is between two annotations
   and at neither end of a line: `sides`, not NULL for it, are the characters the annotations on either side of it end and
   begin with (0: none), which its breaks are read against. `mode` (n long): each byte's white-space-collapse, kept in step
   with the text made (each byte of it the mode it came from, a break's space its break's); NULL: `s`'s for all. */
static Verdict ruby_space(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_ContentLanguage lang, char * t,
    size_t * n, const uint32_t * sides, size_t * map, GLAYINLINE_WhiteSpaceCollapse * mode) {
  WhiteSpace ws;
  Verdict v = glay__inline_read_white_space(env, s, &ws);
  size_t o = 0, i = 0, n0 = *n;
  /* `map` (n + 1 long, or NULL): where each byte, and the end, is in the text made. */
  for (size_t k = 0; map && k <= n0; k++) {
    map[k] = k;
  }
  if (!glay__inline_taken(v)) {
    return v;
  }
  while (i < *n) {
    GLAYINLINE_WhiteSpaceCollapse mi = mode ? mode[i] : ws.collapse;
    uint32_t after = sides ? sides[1] : 0;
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
    if ((sides || (o && i < *n)) &&
        !glayinline_segment_break_removed(o || !sides ? glay__inline_char_before(t, o) : sides[0], after, lang)) {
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
  return glay__inline_ok_verdict();
}


const GMARK_CSS_Computed_Style * glay__inline_box_style(const GLAY_Box * b) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(b);
}

/* A ruby box's style: on the first formatted line (`line`), its style there as box generation made it (gen_line.c,
   first_line_styles(): inherited from the ::first-line), where it has one (set_in()); else its own. */
static const GMARK_CSS_Computed_Style * style_on(bool line, const GLAY_Box * b) {
  const void * l = line ? glay__box_line_style(b) : NULL;
  return l ? (const GMARK_CSS_Computed_Style *)l : glay__inline_box_style(b);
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
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.ruby_align);
  *out = glay__is_keyword(v, "start")           ? GLAYINLINE_ANNOTATION_ALIGN_START
         : glay__is_keyword(v, "center")        ? GLAYINLINE_ANNOTATION_ALIGN_CENTER
         : glay__is_keyword(v, "space-between") ? GLAYINLINE_ANNOTATION_ALIGN_SPACE_BETWEEN
                                                : GLAYINLINE_ANNOTATION_ALIGN_SPACE_AROUND;
  if (!glay__is_keyword(v, "space-around") && *out == GLAYINLINE_ANNOTATION_ALIGN_SPACE_AROUND) {
    /* CSS Ruby 1, `ruby-align`: start | center | space-between | space-around. */
    return glay__inline_impossible("markup gave a ruby-align that is not a keyword of it", "ruby-align");
  }
  return glay__inline_ok_verdict();
}

/* `ruby-position` (CSS Ruby 1, 4.1): [ alternate || [ over | under ] ] | inter-character. `inter-character` is `over`
   in a vertical writing mode; in a horizontal one it makes inter-character annotations (4.1.1), each set vertical-rl
   in a column of its own right of its base, which layout-inline lays out (GLAYINLINE_LineAnnotation::vertical). */
static Verdict read_ruby_position(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool vertical,
    GLAYINLINE_AnnotationPosition * out) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.ruby_position);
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
    return glay__inline_impossible("markup gave a ruby-position that is not a value of it", "ruby-position");
  }
  *out = inter && !vertical          ? GLAYINLINE_ANNOTATION_INTER_CHARACTER
         : inter || (over && !alt) ? GLAYINLINE_ANNOTATION_OVER
         : under && !alt         ? GLAYINLINE_ANNOTATION_UNDER
         : under                 ? GLAYINLINE_ANNOTATION_ALTERNATE_UNDER
                                 : GLAYINLINE_ANNOTATION_ALTERNATE;
  return glay__inline_ok_verdict();
}

/* Whether a style's ruby-merge merges (`merge` or `auto`), and its ruby-overhang. */
static Verdict read_ruby_level(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, bool * merges, bool * automatic,
    GLAYINLINE_RubyOverhang * overhang) {
  const GMARK_CSS_Value * m = glay__inline_get(s, env->p.ruby_merge), * o = glay__inline_get(s, env->p.ruby_overhang);
  if (!glay__is_keyword(m, "separate") && !glay__is_keyword(m, "merge") && !glay__is_keyword(m, "auto")) {
    return glay__inline_impossible("markup gave a ruby-merge that is not a keyword of it", "ruby-merge");
  }
  /* CSS Ruby 1, `ruby-overhang`: auto | spaces (`none` is a legacy alias of `spaces`, which markup writes as it). */
  if (!glay__is_keyword(o, "auto") && !glay__is_keyword(o, "spaces") && !glay__is_keyword(o, "none")) {
    return glay__inline_impossible("markup gave a ruby-overhang that is not a keyword of it", "ruby-overhang");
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
     none; it is GLAYINLINE_RUBY_OVERHANG_SPACES, over all the blank room next to the base. */
  *overhang = glay__is_keyword(o, "auto") ? GLAYINLINE_RUBY_OVERHANG_AUTO : GLAYINLINE_RUBY_OVERHANG_SPACES;
  return glay__inline_ok_verdict();
}

/* ---- an annotation's content: its text, its boxes and atomic inlines, and the rubies nested in it ---- */

typedef struct RubyBuf {
  char * t;
  size_t n, cap;
} RubyBuf;

static GLAY_Result buf_put(const GLAY_InlineEnv * env, RubyBuf * b, const char * t, size_t n, GLAY_Error * error) {
  if (n > SIZE_MAX - 1 - b->n || (uint64_t)(b->n + n) > env->max_text_bytes) {
    return glay__inline_fail(error, GLAY_ERR_LIMIT, "A ruby annotation has more text than the limit allows", "max_text_bytes");
  }
  if (b->n + n + 1 > b->cap) {
    size_t cap = b->cap ? b->cap : 32;
    char * grown;
    while (cap < b->n + n + 1) {
      cap = cap > SIZE_MAX / 2 ? b->n + n + 1 : cap * 2;
    }
    if (!(grown = (char *)env->a->realloc_fn(env->a->ctx, b->t, cap))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a ruby annotation", NULL);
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

/* Whether two styles set a ruby annotation's text alike (glay__inline_read_white_space()): the same, or `collapse` and
   `preserve-breaks`, which differ only in whether a segment break is a forced break, and in annotation text a forced
   break is a collapsible segment break whatever its white-space (CSS Ruby 1, 2.2, "Suppress line breaks"; ruby_space(),
   and layout-inline converts it alike), the spaces around it removed under either. */
static bool white_space_same(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * a, const GMARK_CSS_Computed_Style * b) {
  WhiteSpace wa, wb;
  glay__inline_read_white_space(env, a, &wa);
  glay__inline_read_white_space(env, b, &wb);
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
   `atom` is its box: a span of the annotation's text, which is `of`'s. */
static GLAY_Result span_put(const GLAY_InlineEnv * env, AnnMake * m, const char * t, size_t n, const GMARK_CSS_Computed_Style * style,
    size_t box, const GLAY_Box * of, const GLAY_Box * atom, GLAY_Error * error) {
  GLAY_Result r = buf_put(env, &m->text, t, n, error);
  AnnSpan * s;
  if (r != GLAY_OK) {
    return r;
  }
  m->spans = (AnnSpan *)glay__inline_grow(env->a, m->spans, &m->span_cap, m->span_count + 1, sizeof *m->spans, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  s = &m->spans[m->span_count++];
  memset(s, 0, sizeof *s);
  s->start = m->text.n - n;
  s->end = m->text.n;
  s->style = style;
  s->box = box;
  s->of = of;
  s->atom = atom;
  s->atom_index = SIZE_MAX;
  return GLAY_OK;
}

/* Out-of-flow box `k` at byte `at` of the annotation's text, in box `cur`. */
static GLAY_Result oof_put(const GLAY_InlineEnv * env, AnnMake * m, const GLAY_Box * k, size_t at, size_t cur,
    GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  AnnOof * o;
  m->oofs = (AnnOof *)glay__inline_grow(env->a, m->oofs, &m->oof_cap, m->oof_count + 1, sizeof *m->oofs, &r, error);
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
  m->boxes = (AnnBox *)glay__inline_grow(env->a, m->boxes, &m->box_cap, m->box_count + 1, sizeof *m->boxes, &r, error);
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
  glay__inline_read_white_space(env, style, &x->ws);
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
    if (value_percent(glay__inline_get(s, fp->margin[i])) || value_percent(glay__inline_get(s, fp->padding[i]))) {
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
  return glay__inline_taken(read_ruby_position(env, s, glay__inline_vertical_flow(&f), &pos)) && pos == GLAYINLINE_ANNOTATION_INTER_CHARACTER;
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
  bool atom = glay__inline_atomic(env, box);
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

/* Text `t` of box `of`, a text run in style `s`, in box `cur`: a span of its own, inside an anonymous box of its own where its
   white space is other than the box's (a `display: contents` element's, which its text inherits). */
static GLAY_Result text_put(GLAY_InlineEnv * env, AnnMake * m, const char * t, size_t n, const GMARK_CSS_Computed_Style * s,
    size_t cur, const GLAY_Box * of, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = cur ? m->boxes[cur - 1].style : m->as;
  size_t x;
  GLAY_Result r;
  if (white_space_same(env, s, cs)) {
    return span_put(env, m, t, n, s, cur, of, NULL, error);
  }
  if ((r = box_put(env, m, NULL, s, ANN_BOX_ANON, cur, &x, error)) != GLAY_OK || (r = span_put(env, m, t, n, s, x, of, NULL, error)) != GLAY_OK) {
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
  *v = glay__inline_ok_verdict();
  for (;;) {
    size_t n = 0, x;
    const char * t;
    if (!k) {
      if (cur == base) {
        return GLAY_OK;
      }
      /* The open box's content is done. An inline ::before or ::after: its text follows its children (glay__inline_collect_run()). */
      x = cur;
      k = m->boxes[x - 1].box;
      if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE && (t = glay_box_text(k, &n)) != NULL && n &&
          ((r = text_put(env, m, t, n, style_on(m->line, k), x, k, error)) != GLAY_OK || !glay__inline_taken(*v))) {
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
      r = span_put(env, m, "\n", 1, cs, cur, k, NULL, error);
    }
    else if (glay__inline_text(env, k)) {
      if ((t = glay_box_text(k, &n)) != NULL && n) {
        r = text_put(env, m, t, n, s, cur, k, error);
      }
    }
    else if (glay__inline_atomic(env, k)) {
      /* An atomic inline: an object in the annotation's text, in the style of the box it is in, its content its own;
         its track grows to hold it where it reaches further, as Chromium's does. In an inter-character annotation, a
         vertical-rl column, its object is made in the column's axes (glay__inline_atom_object()). */
      r = span_put(env, m, "\xEF\xBF\xBC", 3, cs, cur, k, k, error);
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
    if (r != GLAY_OK || !glay__inline_taken(*v)) {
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
  *v = glay__inline_ok_verdict();
  if (m->depth >= 63) {
    /* layout-inline holds annotations 64 deep. */
    return glay__inline_fail(error, GLAY_ERR_LIMIT, "Ruby is nested deeper than layout-inline's annotations go", NULL);
  }
  r = glay__ruby_role(env, k) == GLAY_RUBY_CONTAINER ? glay__ruby_plan(env, k, NULL, &np, error)
                                                    : glay__ruby_plan_run(env, k, end, &np, error);
  if (r != GLAY_OK) {
    goto done;
  }
  if ((np.annotation_count && !(na = (RubyAnn *)env->a->calloc_fn(env->a->ctx, np.annotation_count, sizeof *na))) ||
      !(bs = (size_t *)env->a->calloc_fn(env->a->ctx, 3 * np.base_count + 2, sizeof *bs)) ||
      !(seg_box = (size_t *)env->a->calloc_fn(env->a->ctx, np.segment_count + 1, sizeof *seg_box))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out a nested ruby", NULL);
    goto done;
  }
  if ((r = ruby_verdict_at(env, &np, m->line, na, m->depth + 1, &extent, v, error)) != GLAY_OK || !glay__inline_taken(*v)) {
    goto done;
  }
  /* Its ruby container and base containers are inline boxes in the annotation (CSS Ruby 1, "Styling Ruby Boxes"), each in
     its own style, a ruby container with its own edges; set off the baseline, refused as any box in an annotation is. */
  in_box = bs + 2 * np.base_count + 1;
  /* The anonymous boxes are those of the paragraph's ruby (glay__inline_ruby_collect()), in their parent's style: a box for the ruby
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
      if ((r = content_walk(env, m, base->first, base->last, in, v, error)) != GLAY_OK || !glay__inline_taken(*v)) {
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
          ((r = content_walk(env, m, glay__inflow_first(base->first), NULL, x, v, error)) != GLAY_OK || !glay__inline_taken(*v))) {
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
          ((r = content_walk(env, m, base->first, base->last, x, v, error)) != GLAY_OK || !glay__inline_taken(*v))) {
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
  m->kids = (RubyAnn *)glay__inline_grow(env->a, m->kids, &m->kid_cap, m->kid_count + np.annotation_count, sizeof *m->kids, &r, error);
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
    glay__inline_ruby_ann_free(env->a, &na[j]);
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
      else if (j + 1 > in) { /* (one before the base, empty where the base begins, stays before it) */
        x->end += x->end > pos || x->start >= pos ? 3 : 0;
        x->start += x->start >= pos ? 3 : 0;
      }
    }
    for (size_t j = 0; j < m->oof_count; j++) {
      AnnOof * x = &m->oofs[j];
      x->at += x->at > pos || (x->at == pos && x->in > in) ? 3 : 0; /* (in a box after the base's: with it) */
    }
    for (size_t j = 0; j < m->kid_count; j++) {
      RubyAnn * o = &m->kids[j];
      if (o->start == pos && o->end == pos && o->in_box == in) {
        o->end += 3;
      }
      else {
        o->end += o->end > pos || o->start >= pos ? 3 : 0; /* (an empty base's after this one too) */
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
    m->spans = (AnnSpan *)glay__inline_grow(env->a, m->spans, &m->span_cap, m->span_count + 1, sizeof *m->spans, &r, error);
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
   white space processed (ruby_space(), with `sides`; NULL when empty), its spans and boxes over that text (the annotation box first,
   its inline boxes, nested rubies' boxes, and anonymous boxes of white space of their own), the annotations of the
   rubies nested in it as its children, and in `*extent` the most room those annotations take across the line. */
static GLAY_Result ann_content(GLAY_InlineEnv * env, const GLAY_Box * own, const GLAY_Box * first, const GLAY_Box * last, bool line,
    const GMARK_CSS_Computed_Style * as, GLAYINLINE_ContentLanguage lang, const uint32_t * sides, unsigned depth,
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
  *v = glay__inline_ok_verdict();
  *extent = 0;
  glay__inline_read_white_space(env, as, &aws);
  if ((r = glay__inline_fonts_for(env, as, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (fe) {
    glay__inline_read_size(env, as, &size, NULL);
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
  if ((r = content_walk(env, &m, first, last, cur, v, error)) != GLAY_OK || !glay__inline_taken(*v)) {
    goto done;
  }
  /* A ::before or ::after that is the annotation box holds its text itself, after its children, as an inline one does. */
  if (own && glay_box_pseudo(own) != GLAY_PSEUDO_NONE) {
    size_t n = 0;
    const char * t = glay_box_text(own, &n);
    if (t && n && (r = text_put(env, &m, t, n, as, cur, own, error)) != GLAY_OK) {
      goto done;
    }
  }
  if (cur) {
    m.boxes[cur - 1].end = m.text.n;
  }
  if (m.text.n) {
    size_t n0 = m.text.n, kept = 0;
    if (!(map = (size_t *)env->a->calloc_fn(env->a->ctx, n0 + 1, sizeof *map)) ||
        !(mode = (GLAYINLINE_WhiteSpaceCollapse *)env->a->calloc_fn(env->a->ctx, n0, sizeof *mode))) {
      r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a ruby annotation", NULL);
      goto done;
    }
    /* Each byte under the white space of the box it is in (CSS Text 3, 4.1.1). */
    for (size_t i = 0; i < m.span_count; i++) {
      GLAYINLINE_WhiteSpaceCollapse c = m.spans[i].box ? m.boxes[m.spans[i].box - 1].ws.collapse : aws.collapse;
      for (size_t k = m.spans[i].start; k < m.spans[i].end; k++) {
        mode[k] = c;
      }
    }
    if (!glay__inline_taken(*v = ruby_space(env, as, lang, m.text.t, &m.text.n, sides, map, mode))) {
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
    glay__inline_ruby_ann_free(env->a, &m.kids[i]);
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
    if (!glay__inline_taken(v = read_ruby_align(env, base_style(plan, &plan->bases[j], line), &x))) {
      return v;
    }
    *differ = *differ || (set && x != *one);
    *one = set ? *one : x;
    set = true;
  }
  return glay__inline_ok_verdict();
}

/* The merging levels among annotations `anns` (`n` of them, as layout-inline's in `out`, their bases' ranges of
   `text` set, the siblings of a level next to one another): a level of more than one is made alike in what layout-inline
   takes from each and compares (its annotation_mergeable()): the first's text style, the strut of the merged
   annotation's track, and its white space; and in its track the most edges of any. Each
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
    bool first = true;
    double over = 0, under = 0;
    if (!a->merge && !a->merge_auto) {
      continue;
    }
    /* (A ruby's annotations are together, from the one RubyAnn::plan names.) */
    for (size_t k = a->plan; k < n && anns[k].plan == a->plan; k++) {
      if (anns[k].segment == a->segment && anns[k].level == a->level) {
        first = first && k >= i;
        count++;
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
    for (size_t k = i + 1; k < n && anns[k].plan == a->plan; k++) {
      if (anns[k].segment != a->segment || anns[k].level != a->level) {
        continue;
      }
      out[k].style = out[i].style;
      out[k].has_white_space = out[i].has_white_space;
      out[k].white_space_collapse = out[i].white_space_collapse;
      out[k].no_wrap = out[i].no_wrap;
    }
    for (size_t k = i; k < n && anns[k].plan == a->plan; k++) {
      GMARK_CSS_Flow flow;
      if (anns[k].segment != a->segment || anns[k].level != a->level) {
        continue;
      }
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
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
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

/* The last box of annotation `a`'s content, which a NULL GLAY_RubyAnnotation::last leaves to run to the end. */
static const GLAY_Box * annotation_last(const GLAY_RubyAnnotation * a) {
  const GLAY_Box * b = a->last ? a->last : a->first;
  while (!a->last && glay_box_next_sibling(b)) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

/* The text of the sibling boxes `first` to `last` and what is in them, in tree order, a nested ruby's annotations included,
   added to `text` (NULL: only counted) at `*length`: not what `display: none` leaves out, which has no box, nor an
   out-of-flow box's. `*nested` is set where some of it is a nested annotation's, or an atomic inline is there, and `*some`
   where some of it is not white space. */
static void ruby_text(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last, char * text, size_t * length, bool * nested,
    bool * some) {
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
          glay__inline_text_copy(text + *length, t, n);
        }
        *length += n;
        *nested = *nested || in;
        for (size_t i = 0; i < n && !*some; i++) {
          *some = t[i] != ' ' && t[i] != '\t' && t[i] != '\n' && t[i] != '\r' && t[i] != '\f';
        }
      }
      *nested = *nested || glay__inline_atomic(env, b);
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
   holds the text of a nested ruby's annotation or an atomic inline (`*nested`), which layout-inline, given the bases' text
   alone, does not see: every atomic inline is U+FFFC there. The section does not say whether a nested ruby's text is content of
   what it is nested in; it is, as in the DOM. Nor does it speak of a base and an annotation without any text, two pictures.
   The browsers part there (Firefox takes no text for the same text, Chromium hides nothing); it is shown: the rule is for an
   annotation that repeats its base's text, and there is none to repeat. */
static GLAY_Result ruby_same_text(const GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, const GLAY_RubyAnnotation * a, bool * nested,
    bool * same, GLAY_Error * error) {
  char * text[2] = {NULL, NULL};
  size_t length[2] = {0, 0};
  GLAY_Result r = GLAY_OK;
  bool some = false;
  *nested = *same = false;
  for (int pass = 0; pass < 2; pass++) {
    length[0] = length[1] = 0;
    for (size_t j = a->base_first; !a->empty && j <= a->base_last && j < plan->base_count; j++) {
      const GLAY_RubyBase * base = &plan->bases[j];
      if (base->first) {
        ruby_text(env, base->first, base->kind == GLAY_RUBY_BASE_BOX || !base->last ? base->first : base->last, text[0], &length[0], nested, &some);
      }
    }
    if (a->first) {
      ruby_text(env, a->first, annotation_last(a), text[1], &length[1], nested, &some);
    }
    if (pass || !*nested || !some || length[0] != length[1]) {
      break;
    }
    for (int i = 0; i < 2; i++) {
      if (!(text[i] = (char *)env->a->calloc_fn(env->a->ctx, length[i], 1))) {
        r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory comparing a ruby's texts", NULL);
        goto done;
      }
    }
  }
  *same = *nested && some && text[0] && text[1] && memcmp(text[0], text[1], length[0]) == 0;
done:
  env->a->free_fn(env->a->ctx, text[0]);
  env->a->free_fn(env->a->ctx, text[1]);
  return r;
}

/* The character that is not white space nearest the end (`end`) or the start of the text of the sibling boxes `first` to
   `last` (to the last when NULL), as its line holds it: an atomic inline is U+FFFC, and a nested ruby's annotations are
   in no line of it. 0: none. */
static uint32_t facing_char(const GLAY_InlineEnv * env, const GLAY_Box * first, const GLAY_Box * last, bool end) {
  const GLAY_Box * const top = first ? glay_box_parent(first) : NULL;
  const GLAY_Box * b = first;
  uint32_t found = 0;
  while (b) {
    const GLAY_Box * next = NULL;
    GLAY_RubyRole role = glay__ruby_role(env, b);
    if (glay__inline_atomic(env, b)) {
      found = 0xFFFC;
    }
    else if (role != GLAY_RUBY_TEXT && role != GLAY_RUBY_TEXT_CONTAINER) {
      size_t n = 0, i = 0;
      const char * t = glay_box_text(b, &n);
      while (t && i < n) {
        uint32_t cp = 0;
        i += guni_utf8_decode(t + i, n - i, &cp, NULL);
        if (cp != ' ' && cp != '\t' && cp != '\n' && cp != '\r') {
          found = cp;
          if (!end) {
            break;
          }
        }
      }
      next = glay__inflow_first(b);
    }
    if (found && !end) {
      break;
    }
    while (!next) {
      if (b == last || (!(next = glay__inflow_next(b)) && (!(b = glay_box_parent(b)) || b == top))) {
        return found;
      }
    }
    b = next;
  }
  return found;
}

/* What the annotations on either side of inter-annotation white space `i` of `plan`, in its level, end and begin with. */
static void white_space_sides(const GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, size_t i, uint32_t sides[2]) {
  const GLAY_RubyAnnotation * a = &plan->annotations[i];
  sides[0] = sides[1] = 0;
  for (int s = 0; s < 2; s++) {
    const GLAY_RubyAnnotation * n = s ? (i + 1 < plan->annotation_count ? a + 1 : NULL) : (i ? a - 1 : NULL);
    if (n && n->segment == a->segment && n->level == a->level) {
      sides[s] = facing_char(env, n->first, n->last, !s);
    }
  }
}

/* Whether annotation `i` of `plan` holds white space alone and has annotations of its level both before and after it:
   the annotations of a level are one line (CSS Ruby 1, "Interlinear Ruby Layout"), so its space is in the middle of
   that line and is not collapsed away as one at a line's start or end is. It is set as inter-annotation white space is,
   which no base's text hides ("Hiding Annotations"). */
static bool blank_within_level(const GLAY_InlineEnv * env, const GLAY_RubyPlan * plan, size_t i) {
  const GLAY_RubyAnnotation * a = &plan->annotations[i];
  size_t length = 0;
  bool nested = false, some = false;
  if (!a->first || i == 0 || a[-1].segment != a->segment || a[-1].level != a->level || i + 1 >= plan->annotation_count ||
      a[1].segment != a->segment || a[1].level != a->level) {
    return false;
  }
  ruby_text(env, a->first, annotation_last(a), NULL, &length, &nested, &some);
  return length && !nested && !some;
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
  *v = glay__inline_ok_verdict();
  *extent = 0;
  if ((r = glay__ruby_plan_check(plan, error)) != GLAY_OK) {
    return r;
  }
  rs = ruby_style(plan, line);
  at = plan->ruby ? plan->ruby : plan->first;
  rflow = gmark_css_computed_flow(rs);
  vertical = glay__inline_vertical_flow(&rflow);
  /* The ruby container and its base containers are inline boxes around the bases, in layout-inline's tree
     (glay__inline_ruby_collect()), their edges and vertical-align their own; margin, border and padding do not apply to a base
     container or an annotation container (CSS Ruby 1, "Styling Ruby Boxes"), which are laid out without them. An
     annotation container's vertical-align has nothing to move it against: it is stacked on its base container, sized to
     its annotations' margin boxes ("Block-axis Interlinear Layout", whose Issue 4987 leaves open what vertical-align does
     to ruby boxes), so it is read as moving nothing. An annotation is an inline box but for line-height and `top` and
     `bottom` (glay__inline_read_shift()), a box over its text in layout-inline (ann_content()), with its edges and its own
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
      uint32_t sides[2];
      bool blank = false; /* blank_within_level() */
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
      if (!glay__inline_taken(*v = read_ruby_position(env, ls, vertical, &pos)) || !glay__inline_taken(*v = read_ruby_level(env, ls, &merges, &merge_auto, &overhang)) ||
          !glay__inline_taken(*v = read_ruby_align(env, as, &align))) {
        goto deliver;
      }
      /* Its first base's own ruby-align (layout-inline's base_align; over more than one base each has its column,
         set_columns()). */
      {
        bool differ = false;
        balign = align;
        if (!glay__inline_taken(*v = spanned_align(env, plan, line, a, &balign, &differ))) {
          goto deliver;
        }
      }
      {
        const GMARK_CSS_Value * vis = glay__inline_get(as, env->p.visibility);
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
      blank = !a->white_space && blank_within_level(env, plan, i);
      if (a->white_space || blank) {
        white_space_sides(env, plan, i, sides);
      }
      if ((r = ann_content(env, a->box, a->first, a->last, line, as,
               glay__content_language(glay__inline_lang(env, a->box ? a->box : a->container ? a->container : at)),
               a->white_space || blank ? sides : NULL, depth,
               &held, &nested, v, error)) != GLAY_OK ||
          !glay__inline_taken(*v)) {
        goto deliver;
      }
      /* Emphasis marks over the annotation's own text (the sheet's `rt { text-emphasis: none }` aside), each span's by
         its own style: its children in layout-inline (ruby_desc()), which grow its track by them as by a nested ruby's
         annotations. */
      emphasis = held.emphasis;
      if ((r = glay__inline_fonts_for(env, as, &afe, error)) != GLAY_OK) {
        goto deliver;
      }
      if (!afe) {
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A ruby annotation whose font matches no face was generated", "font-family");
        goto deliver;
      }
      glay__inline_read_size(env, as, &asize, NULL);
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
        const GLAY_FontLine al = glay__font_line(afe, asize, env->grid);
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
        o->white_space = a->white_space || blank;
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
            r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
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
      glay__inline_ruby_ann_free(env->a, &held);
    }
    /* CSS Ruby 1, 3.6: where the annotations, both sides together, are taller than the ruby container's line-height
       leaves room for, leading is added "such that if a block consisted of three lines each containing ruby identical
       to this, none of the ruby containers would overlap", without naming the side; layout-inline stands them in the
       half-leading and adds the rest, R - 2h for R of annotations over a half-leading h (h negative included), on the
       annotations' side, the "appropriate side(s)" the section allows. */
    *extent = worst[0] + worst[1];
  }
  /* CSS Ruby 1, 3.5: the ruby container and its internal boxes are isolates (glay__inline_ruby_bidi()), its segments ordered by its
     direction and its bases by their base container's, which layout-inline keeps as columns (each base its own box,
     glay__inline_ruby_collect()); an annotation's text is laid out in its own direction (ruby_desc()). */
  return GLAY_OK;
deliver:
  glay__inline_ruby_ann_free(env->a, &held);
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
  /* On every line, and on the first formatted line in its styles there (glay__inline_ruby_collect() lays it out in the first line's
     paragraph in those), so that the first line's paragraph meets nothing refused. */
  GLAY_Result r = ruby_verdict(env, plan, false, NULL, &v, error);
  *ok = false;
  if (r != GLAY_OK) {
    return r;
  }
  if (glay__inline_taken(v) && (r = ruby_verdict(env, plan, true, NULL, &v, error)) != GLAY_OK) {
    return r;
  }
  *ok = glay__inline_taken(v);
  return glay__inline_deliver(v, refuse, user, error);
}

GLAY_Result glay__inline_anon_put(Build * b, size_t parent_elem, size_t parent_anon, const GMARK_CSS_Computed_Style * style,
    size_t * out, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  b->anon = (AnonBox *)glay__inline_grow(b->a, b->anon, &b->anon_cap, b->anon_count + 1, sizeof *b->anon, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  /* Made while another anonymous box of the same element is being filled (a ruby, or an atomic inline's box, in an
     anonymous base): in that box. One being filled is not closed yet. */
  for (size_t * at = &b->anon_open; *at && parent_anon == SIZE_MAX;) {
    AnonBox * k = &b->anon[*at - 1];
    if (k->closed) {
      *at = k->open_before; /* filled: no longer one to look at */
      continue;
    }
    if (k->parent_elem == parent_elem) {
      parent_anon = *at - 1;
    }
    at = &k->open_before;
  }
  memset(&b->anon[b->anon_count], 0, sizeof *b->anon);
  b->anon[b->anon_count].parent_elem = parent_elem;
  b->anon[b->anon_count].parent_anon = parent_anon;
  b->anon[b->anon_count].in =
      b->ocount && b->contents[b->open[b->ocount - 1]].owner == parent_elem ? b->open[b->ocount - 1] : SIZE_MAX;
  b->anon[b->anon_count].sf = b->anon[b->anon_count].se = b->count;
  b->anon[b->anon_count].style = style;
  b->anon[b->anon_count].open_before = b->anon_open;
  b->anon[b->anon_count].elems = b->ecount;
  *out = b->anon_count++;
  b->anon_open = b->anon_count;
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
    b->ann_atoms = (const GLAY_Box **)glay__inline_grow(b->a, b->ann_atoms, &b->ann_atom_cap, b->ann_atom_count + 2, sizeof *b->ann_atoms, &r, error);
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

void glay__inline_atom_pass(Build * b) {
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
   glay__inline_collect_run() takes a base's. */
static GLAY_Result ann_atoms_find(Build * b, RubyAnn * a, bool unshown, size_t from, size_t to, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  unshown = unshown || a->hidden; /* (with what is nested in it) */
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
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
    }
    s->atom_index = twin && b->first ? j + 1 : j;
    if (unshown) {
      GLAY_InlineAtom * at = (GLAY_InlineAtom *)glay__mutable(b->atoms);
      at[j].unshown = true;
      if (twin) {
        at[j + 1].unshown = true;
      }
    }
  }
  for (size_t i = 0; i < a->child_count && r == GLAY_OK; i++) {
    r = ann_atoms_find(b, &a->children[i], unshown, from, to, error);
  }
  return r;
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
          /* (Nor after one of these that is after it, before the object of a base that has no text.) */
          for (size_t j = noted; j < b->oof_count; j++) {
            if (b->oofs[j].at < at && glay__box_tree_order(k, b->oofs[j].box) < 0) {
              at = b->oofs[j].at;
            }
          }
          if ((r = glay__inline_note_oof(b, k, cur, error)) != GLAY_OK) {
            return r;
          }
          b->oofs[b->oof_count - 1].at = at;
          /* (Of the boxes the ruby has, those that begin before it.) */
          for (size_t e = b->ecount; e > 0 && b->elems[e - 1].box && glay__box_tree_order(k, b->elems[e - 1].box) < 0; e--) {
            b->oofs[b->oof_count - 1].elems = e - 1;
          }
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

GLAY_Result glay__inline_ruby_collect(Build * b, const GLAY_Box * ruby, const GLAY_Box * first, size_t cur, bool * laid,
    const GLAY_Box ** end, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  size_t oof_from = b->oof_count, span_from = b->count;
  GLAY_RubyPlan plan;
  RubyAnn * anns = NULL;
  size_t * spans = NULL; /* each base's spans: [spans[2i], spans[2i + 1]) */
  size_t * over = NULL;  /* how many annotations are over each base, in the same memory */
  RubyBox * where = NULL; /* each base's box, then each segment's base container's */
  size_t atom_from = 0;   /* the first of its atomic inlines among b->atoms */
  const size_t ann_from = b->ann_atom_count; /* how many of b->ann_atoms are of the rubies it is in */
  Verdict v;
  GLAY_Result r;
  *laid = false;
  if ((r = glay__ruby_plan(env, ruby, first, &plan, error)) != GLAY_OK) {
    goto done;
  }
  if (plan.annotation_count && !(anns = (RubyAnn *)b->a->calloc_fn(b->a->ctx, plan.annotation_count, sizeof *anns))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  /* Laid out as ruby in both paragraphs or in neither: refused on the first formatted line in its styles there, it is
     refused on every line (glay__inline_ruby_check()). The annotations are kept in this paragraph's styles. */
  if ((r = ruby_verdict(env, &plan, false, b->first ? NULL : anns, &v, error)) != GLAY_OK || !glay__inline_taken(v) ||
      (r = ruby_verdict(env, &plan, true, b->first ? anns : NULL, &v, error)) != GLAY_OK || !glay__inline_taken(v)) {
    goto done;
  }
  if (!(spans = (size_t *)b->a->calloc_fn(b->a->ctx, 3 * plan.base_count + 3, sizeof *spans))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  over = spans + 2 * plan.base_count + 2;
  for (size_t i = 0; i < plan.annotation_count; i++) {
    over[plan.annotations[i].base_first]++;
    over[plan.annotations[i].base_last + 1]--;
  }
  for (size_t i = 1; i < plan.base_count; i++) {
    over[i] += over[i - 1];
  }
  if (!(where = (RubyBox *)b->a->calloc_fn(b->a->ctx, plan.base_count + plan.segment_count + 1, sizeof *where))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out a ruby", NULL);
    goto done;
  }
  /* The atomic inlines in its annotations are its block container's, in tree order among its bases': its bases take
     theirs in turn, passing over these (glay__inline_atom_pass()), and these are found among the ruby's once its bases are taken. A
     ruby in a base adds its own to those of the rubies it is in, and takes them away again. */
  atom_from = b->atom_next;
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
      if ((r = glay__inline_enter(b, ruby, cur, error)) != GLAY_OK) {
        goto done;
      }
      owner = b->ecount - 1;
    }
    /* An anonymous ruby container: an anonymous box. */
    if (!ruby && (r = glay__inline_anon_put(b, cur, SIZE_MAX, rs, &ruby_anon, error)) != GLAY_OK) {
      goto done;
    }
    for (size_t i = 0; i < plan.base_count; i++) {
      const GLAY_RubyBase * base = &plan.bases[i];
      size_t in, s = SIZE_MAX, first_elem;
      s = base_segment(&plan, i);
      if (base->container != bc_box || s != seg) {
        if (bc_box && (r = glay__inline_leave(b, bc, error)) != GLAY_OK) {
          goto done;
        }
        if (seg_anon != SIZE_MAX) {
          b->anon[seg_anon].se = b->count;
          b->anon[seg_anon].closed = true;
        }
        bc_box = base->container;
        seg = s;
        seg_anon = SIZE_MAX;
        if (bc_box) {
          if ((r = glay__inline_enter(b, bc_box, owner, error)) != GLAY_OK) {
            goto done;
          }
          bc = b->ecount - 1;
          /* Margin, border and padding do not apply to a base container (CSS Ruby 1, "Styling Ruby Boxes"). */
          b->elems[bc].ms = b->elems[bc].me = b->elems[bc].bps = b->elems[bc].bpe = 0;
          b->elems[bc].block_before = b->elems[bc].block_after = b->elems[bc].mbs = b->elems[bc].mbe = 0;
        }
        /* Each segment's base container: an anonymous one is an anonymous box. */
        if (s != SIZE_MAX && !bc_box &&
            (r = glay__inline_anon_put(b, ruby_anon != SIZE_MAX ? SIZE_MAX : owner, ruby_anon, rs, &seg_anon, error)) != GLAY_OK) {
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
        if ((r = glay__inline_anon_put(b, bc_box ? bc : owner, seg_anon != SIZE_MAX ? seg_anon : bc_box ? SIZE_MAX : ruby_anon,
                 bc_box ? b->elems[bc].style : rs, &k, error)) != GLAY_OK) {
          goto done;
        }
        where[i].anon = k;
      }
      if (base->kind == GLAY_RUBY_BASE_EMPTY) {
        if ((r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, in == SIZE_MAX ? b->root_style : b->elems[in].style, in, error)) != GLAY_OK) {
          goto done;
        }
        b->info[b->count - 1].ruby_empty = true;
      }
      else {
        r = glay__inline_collect_run(b, base->first, base->kind == GLAY_RUBY_BASE_BOX ? base->first : base->last, in,
            base->kind == GLAY_RUBY_BASE_BOX ? base->first : NULL, error);
        if (r != GLAY_OK) {
          goto done;
        }
        /* An anonymous base of boxes that hold no text (`<ruby><b></b><rt>`): an empty one's object too, for what is
           over it to stand on. */
        if (base->kind == GLAY_RUBY_BASE_ANON && b->count == spans[2 * i] && over[i]) {
          if ((r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, in == SIZE_MAX ? b->root_style : b->elems[in].style, in, error)) != GLAY_OK) {
            goto done;
          }
          b->info[b->count - 1].ruby_empty = true;
        }
        /* A base box that holds no text (`<rb></rb>`): an object of no advance in it, as in an anonymous empty one, for
           its column to stand on. */
        if (base->kind == GLAY_RUBY_BASE_BOX && b->count == spans[2 * i] && first_elem < b->ecount &&
            b->elems[first_elem].box == base->first) {
          if ((r = glay__inline_add_span(b, "\xEF\xBF\xBC", 3, b->elems[first_elem].style, first_elem, error)) != GLAY_OK) {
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
        b->anon[where[i].anon].closed = true;
      }
      else if (base->kind == GLAY_RUBY_BASE_BOX && first_elem < b->ecount && b->elems[first_elem].box == base->first) {
        where[i].elem = first_elem;
      }
      else {
        /* A base box that made no element of its own: an anonymous one in its place. */
        const GMARK_CSS_Computed_Style * st = bc_box ? b->elems[bc].style : rs;
        size_t k;
        if ((r = glay__inline_anon_put(b, bc_box ? bc : owner, seg_anon != SIZE_MAX ? seg_anon : bc_box ? SIZE_MAX : ruby_anon, st, &k, error)) !=
            GLAY_OK) {
          goto done;
        }
        b->anon[k].sf = spans[2 * i];
        b->anon[k].se = spans[2 * i + 1];
        b->anon[k].closed = true;
        where[i].anon = k;
      }
    }
    if (bc_box && (r = glay__inline_leave(b, bc, error)) != GLAY_OK) {
      goto done;
    }
    if (seg_anon != SIZE_MAX) {
      b->anon[seg_anon].se = b->count;
      b->anon[seg_anon].closed = true;
    }
    if (ruby && (r = glay__inline_leave(b, owner, error)) != GLAY_OK) {
      goto done;
    }
    if (ruby_anon != SIZE_MAX) {
      b->anon[ruby_anon].se = b->count;
      b->anon[ruby_anon].closed = true;
    }
  }
  glay__inline_atom_pass(b);
  b->ann_atom_count = ann_from;
  for (size_t i = 0; i < plan.annotation_count && r == GLAY_OK; i++) {
    r = ann_atoms_find(b, &anns[i], false, atom_from, b->atom_next, error);
  }
  if (r != GLAY_OK) {
    goto done;
  }
  b->ruby = (RubyAnn *)glay__inline_grow(b->a, b->ruby, &b->ruby_cap, b->ruby_count + plan.annotation_count, sizeof *b->ruby, &r, error);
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
      r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A ruby base holds no text", NULL);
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
  b->ann_atom_count = ann_from;
  for (size_t i = 0; anns && i < plan.annotation_count; i++) {
    glay__inline_ruby_ann_free(b->a, &anns[i]);
  }
  b->a->free_fn(b->a->ctx, anns);
  b->a->free_fn(b->a->ctx, spans);
  b->a->free_fn(b->a->ctx, where);
  glay__ruby_plan_free(env, &plan);
  return r;
}

/* ---- ruby on a line ---- */

/* Placing a line's ruby boxes (glay__inline_ruby_on_line()): the line, and the annotation containers met, each the union of its
   annotations' boxes. */
typedef struct RubyLine {
  Build * b;
  const GLAYINLINE_Line * l;
  bool vert, left;
  double origin, content_px;
  GLAY_FragmentBuilder * lb;
  struct RubyContainer {
    const GLAY_Box * box;
    double lo, hi, top, bottom;
    size_t seq; /* its place among them as they were met */
  } * cs;
  size_t cn, ccap;
  /* What an annotation is found over without a look at the whole line: its runs by span, its box pieces by box, and
     its ruby annotations, or their parts, by the spans of their bases (ruby_line_index()). */
  struct RubyAt {
    size_t at, end, i, part; /* what it is found by (`end` the spans' for an annotation), and which it is */
  } * runs, * pieces, * anns;
  size_t run_count, piece_count, ann_count;
  ColumnCuts cuts;
} RubyLine;

static int ruby_at_order(const void * x, const void * y) {
  const struct RubyAt * a = (const struct RubyAt *)x, * b = (const struct RubyAt *)y;
  if (a->at != b->at) {
    return a->at < b->at ? -1 : 1;
  }
  if (a->end != b->end) {
    return a->end < b->end ? -1 : 1;
  }
  if (a->i != b->i) {
    return a->i < b->i ? -1 : 1;
  }
  return a->part < b->part ? -1 : a->part > b->part;
}

/* The first of `list` that is not before (`at`, `end`). */
static size_t ruby_at_find(const struct RubyAt * list, size_t count, size_t at, size_t end) {
  size_t lo = 0;
  while (lo < count) {
    const size_t mid = lo + (count - lo) / 2;
    if (list[mid].at < at || (list[mid].at == at && list[mid].end < end)) {
      lo = mid + 1;
    }
    else {
      count = mid;
    }
  }
  return lo;
}

static void ruby_line_free(RubyLine * o) {
  const GLAY_Allocator * a = o->b->a;
  a->free_fn(a->ctx, o->cs);
  a->free_fn(a->ctx, o->runs);
  a->free_fn(a->ctx, o->pieces);
  a->free_fn(a->ctx, o->anns);
  a->free_fn(a->ctx, o->cuts.at);
}

static GLAY_Result ruby_line_index(RubyLine * o, const Holder * h, GLAY_Error * error) {
  const GLAY_Allocator * a = o->b->a;
  const GLAYINLINE_Line * l = o->l;
  size_t parts = 0;
  for (size_t j = 0; j < l->annotation_count; j++) {
    parts += l->annotations[j].part_count ? l->annotations[j].part_count : 1;
  }
  o->runs = (struct RubyAt *)a->calloc_fn(a->ctx, l->run_count + 1, sizeof *o->runs);
  o->pieces = (struct RubyAt *)a->calloc_fn(a->ctx, l->box_count + 1, sizeof *o->pieces);
  o->anns = (struct RubyAt *)a->calloc_fn(a->ctx, parts + 1, sizeof *o->anns);
  if (!o->runs || !o->pieces || !o->anns) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing a line's ruby", NULL);
  }
  for (size_t k = 0; k < l->run_count; k++) {
    if (!l->runs[k].hanging) {
      o->runs[o->run_count].at = l->runs[k].span;
      o->runs[o->run_count++].i = k;
    }
  }
  for (size_t k = 0; k < l->box_count; k++) {
    o->pieces[o->piece_count].at = l->boxes[k].box + 1;
    o->pieces[o->piece_count++].i = k;
  }
  for (size_t j = 0; j < l->annotation_count; j++) {
    const GLAYINLINE_LineAnnotation * lj = &l->annotations[j];
    for (size_t q = 0; q < (lj->part_count ? lj->part_count : 1); q++) {
      const size_t index = lj->part_count ? lj->parts[q].annotation_index : lj->annotation_index;
      struct RubyAt * at = &o->anns[o->ann_count];
      if (lj->kind != GLAYINLINE_ANNOTATION_RUBY || index >= h->ruby_of_count || h->ruby_of[index] == SIZE_MAX) {
        continue;
      }
      at->at = o->b->ruby[h->ruby_of[index]].span_first;
      at->end = o->b->ruby[h->ruby_of[index]].span_end;
      at->i = j;
      at->part = q;
      o->ann_count++;
    }
  }
  if (o->run_count > 1) {
    qsort(o->runs, o->run_count, sizeof *o->runs, ruby_at_order);
  }
  if (o->piece_count > 1) {
    qsort(o->pieces, o->piece_count, sizeof *o->pieces, ruby_at_order);
  }
  if (o->ann_count > 1) {
    qsort(o->anns, o->ann_count, sizeof *o->anns, ruby_at_order);
  }
  return glay__inline_column_cuts(o->b, l, &o->cuts, error);
}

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
    return glay__inline_frag_of(o->b, box, top, bottom, lo, hi, o->origin, o->content_px, o->lb, error);
  }
  return glay__inline_frag_of(o->b, box, lo, hi, top, bottom, o->origin, o->content_px, o->lb, error);
}

/* An annotation's own content area across its text: its track (`top` to `bottom`, in ann_axes()) less the annotations
   of the rubies nested in it, which layout-inline grows it by on their sides. */
static void ann_own(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, double * top, double * bottom) {
  double t = *top, u = *bottom;
  for (size_t pass = 0; pass < la->child_count; pass++) {
    for (size_t c = 0; c < la->child_count; c++) {
      double lo, hi, ct, cb;
      ann_axes(o, la, &la->children[c].box, &lo, &hi, &ct, &cb);
      if (ct <= t + GLAY_UNIT_LEAST_PX / 2 && cb > t && cb < u) {
        t = cb;
      }
      else if (cb >= u - GLAY_UNIT_LEAST_PX / 2 && ct < u && ct > t) {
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
  for (size_t k = ruby_at_find(o->runs, o->run_count, a->span_first, 0); k < o->run_count && o->runs[k].at < a->span_end; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[o->runs[k].i];
    double y;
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
  GLAY_Result r = GLAY_OK;
  o->cs = glay__inline_grow(o->b->a, o->cs, &o->ccap, o->cn + 1, sizeof *o->cs, &r, error);
  if (r != GLAY_OK) {
    return r;
  }
  o->cs[o->cn].box = box;
  o->cs[o->cn].lo = lo;
  o->cs[o->cn].hi = hi;
  o->cs[o->cn].top = top;
  o->cs[o->cn].bottom = bottom;
  o->cs[o->cn].seq = o->cn;
  o->cn++;
  return GLAY_OK;
}

static int container_box_order(const void * x, const void * y) {
  const struct RubyContainer * a = (const struct RubyContainer *)x, * b = (const struct RubyContainer *)y;
  const uintptr_t p = (uintptr_t)a->box, q = (uintptr_t)b->box;
  if (p != q) {
    return p < q ? -1 : 1;
  }
  return a->seq < b->seq ? -1 : a->seq > b->seq;
}

static int container_seq_order(const void * x, const void * y) {
  const struct RubyContainer * a = (const struct RubyContainer *)x, * b = (const struct RubyContainer *)y;
  return a->seq < b->seq ? -1 : a->seq > b->seq;
}

/* Each container once, as wide as all that was added to it, in the order they were first met. */
static void containers_unite(RubyLine * o) {
  size_t n = 0;
  if (o->cn < 2) {
    return;
  }
  qsort(o->cs, o->cn, sizeof *o->cs, container_box_order);
  for (size_t c = 1; c < o->cn; c++) {
    struct RubyContainer * into = &o->cs[n], * x = &o->cs[c];
    if (into->box != x->box) {
      o->cs[++n] = *x;
      continue;
    }
    into->lo = x->lo < into->lo ? x->lo : into->lo;
    into->hi = x->hi > into->hi ? x->hi : into->hi;
    into->top = x->top < into->top ? x->top : into->top;
    into->bottom = x->bottom > into->bottom ? x->bottom : into->bottom;
  }
  o->cn = n + 1;
  qsort(o->cs, o->cn, sizeof *o->cs, container_seq_order);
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

static GMARK_CSS_Flow edge_flow(const GMARK_CSS_Computed_Style * s, bool column) {
  GMARK_CSS_Flow own = gmark_css_computed_flow(s);
  if (column) {
    own.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  }
  return own;
}

GLAY_Result glay__inline_ann_box_edges(Build * b, const GMARK_CSS_Computed_Style * s, bool column, AnnEdges * out,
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

/* glay__inline_ann_box_edges() as a box of annotation `la` stands on the line: in an inter-character annotation, a column across a
   row, the side across it that is measured from first (ann_axes()) is the physical left, which is vertical-rl's block
   end. */
static GLAY_Result placed_edges(const RubyLine * o, const GLAYINLINE_LineAnnotation * la, const GMARK_CSS_Computed_Style * s,
    AnnEdges * out, GLAY_Error * error) {
  bool column = ann_across(o, la);
  GLAY_Result r = glay__inline_ann_box_edges(o->b, s, column, out, error);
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
  bool high = glay__inline_far_start(&f);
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

/* The inline boxes and atomic inlines of annotation `a` laid out as `la`, whose pieces `pf` to `pf + pn` are `a`'s (all
   of them, or its part's of a merged annotation): an inline box's fragment for each piece, outside its margins, across
   its text its content area with its block-axis border and padding outside that (as box_on_line()); an atomic inline's
   where layout-inline put its object, as one in the paragraph (glay__inline_atom_place()). Its own box is ann_on_line()'s and its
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
      /* (By what the paragraph was made with: one kept from the fragment before has its atomic inlines in another array since.) */
      if (sp->atom && sp->atom_index < b->atom_count && sp->object && sp->object->user == run->object) {
        r = ann_across(o, la)
                ? glay__inline_atom_place_column(b, &b->atoms[sp->atom_index], sp->object, o->l, run, o->content_px, o->lb, error)
                : glay__inline_atom_place(b, &b->atoms[sp->atom_index], sp->object, o->l, run, o->content_px, o->lb, error);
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
   too. `from` is not after the first of its ruby's. */
size_t glay__inline_ruby_merged_start(const RubyAnn * anns, size_t from, size_t i) {
  size_t at = 0;
  for (size_t k = from; k < i; k++) {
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
   outside that), as an inline box's is; and their annotations, as the paragraph's are (glay__inline_ruby_on_line()), over their bases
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
      /* The whole annotation, or a merged one's part, as glay__inline_ruby_on_line() gives ann_on_line() those of the paragraph. */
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
            part ? glay__inline_ruby_merged_start(a->children, 0, index) : 0, own_top, own_bottom, error);
      }
    }
  }
  return r;
}

/* The margin box of annotation `a`'s base's box along the line, over all its pieces: false where it has none here. */
static bool base_margin_box(const RubyLine * o, const RubyAnn * a, double * lo, double * hi) {
  const Build * b = o->b;
  size_t trees[4] = {0, 0, 0, 0};
  bool found = false;
  if (a->base_elem != SIZE_MAX) {
    trees[0] = b->elems[a->base_elem].tree;
    trees[1] = b->elems[a->base_elem].tree2;
  }
  if (a->base_anon != SIZE_MAX) {
    trees[2] = b->anon[a->base_anon].tree;
    trees[3] = b->anon[a->base_anon].tree2;
  }
  for (size_t t = 0; t < 4; t++) {
    for (size_t k = trees[t] ? ruby_at_find(o->pieces, o->piece_count, trees[t], 0) : o->piece_count;
         k < o->piece_count && o->pieces[k].at == trees[t]; k++) {
      const GLAYINLINE_BoxPiece * pc = &o->l->boxes[o->pieces[k].i];
      double rl = pc->pos, rh = o->vert ? pc->pos + pc->size : glay__inline_column_cut(&o->cuts, rl, pc->pos + pc->size);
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
         base_margin_box(o, &o->b->ruby[h->ruby_of[index]], &jl, &jh) && (jl < lo - GLAY_UNIT_LEAST_PX || jh > hi + GLAY_UNIT_LEAST_PX);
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
  for (size_t k = la->vertical && !o->vert ? o->run_count : ruby_at_find(o->runs, o->run_count, a->span_first, 0);
       k < o->run_count && o->runs[k].at < a->span_end; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[o->runs[k].i];
    /* (Not the block overflow ellipsis, which goes between a divided base's pieces and is no base's.) */
    if (!b->info[run->span].mark) {
      /* (Its bases' runs without the inter-character columns spliced in after them: "An interlinear level on the same
         base is placed over the base without the columns", layout-inline.) */
      double rl = run->pos, rh = o->vert ? run->pos + run->advance : glay__inline_column_cut(&o->cuts, rl, run->pos + run->advance);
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
  for (size_t k = la->vertical && !o->vert ? o->ann_count : ruby_at_find(o->anns, o->ann_count, a->span_first, a->span_end), to;
       k < o->ann_count && o->anns[k].at == a->span_first && o->anns[k].end == a->span_end; k = to) {
    /* (Those of one annotation, its parts, are together.) */
    const GLAYINLINE_LineAnnotation * lj = &l->annotations[o->anns[k].i];
    bool other = false;
    for (to = k; to < o->ann_count && o->anns[to].i == o->anns[k].i && o->anns[to].at == a->span_first &&
                 o->anns[to].end == a->span_end; to++) {
      const size_t index = lj->part_count ? lj->parts[o->anns[to].part].annotation_index : lj->annotation_index;
      other = other || &b->ruby[h->ruby_of[index]] != a;
    }
    if (lj == la || (lj->vertical && !o->vert) || !other || outer_column(o, h, lj, a)) {
      continue;
    }
    for (size_t q = k; q < to; q++) {
      double jl, jh, jt, jb;
      ann_rect(o, lj->part_count ? &lj->parts[o->anns[q].part].box : &lj->box, &jl, &jh, &jt, &jb);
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

GLAY_Result glay__inline_ruby_on_line(Build * b, const Holder * h, const LineView * v, double content_px, GLAY_FragmentBuilder * lb,
    GLAY_Error * error) {
  const GLAYINLINE_Line * l = v->line;
  RubyLine o;
  GLAY_Result r = GLAY_OK;
  if (!b->ruby_count || !h->ruby_of || v->phantom || !l->annotation_count) {
    return GLAY_OK;
  }
  memset(&o, 0, sizeof o);
  o.b = b;
  o.l = l;
  o.vert = glay__inline_vertical_flow(b->flow);
  o.left = gmark_css_flow_block_side(b->flow, false) == GMARK_CSS_SIDE_LEFT;
  o.origin = o.vert ? 0 : l->box.y;
  o.content_px = content_px;
  o.lb = lb;
  r = ruby_line_index(&o, h, error);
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
          la->part_count ? glay__inline_ruby_merged_start(b->ruby, b->ruby[h->ruby_of[index]].plan, h->ruby_of[index]) : 0, error);
    }
  }
  containers_unite(&o);
  for (size_t c = 0; c < o.cn && r == GLAY_OK; c++) {
    r = glay__inline_frag_of(b, o.cs[c].box, o.cs[c].lo, o.cs[c].hi, o.cs[c].top, o.cs[c].bottom, o.origin, content_px, lb, error);
  }
  ruby_line_free(&o);
  return r;
}

void glay__inline_empty_base_object(GLAYINLINE_InlineObject * ob) {
  memset(ob, 0, sizeof *ob);
  ob->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ob->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ob->break_transparent = true;
  ob->as_text = true;
}

/* `ts`, a box of an annotation in style `s` and at size `size` whose parent box's is `parent`: set off its baseline by
   its vertical-align, as an inline box of the paragraph is (glay__inline_read_shift(), glay__inline_shift_to()). */
static void ann_shift(const Build * b, const GMARK_CSS_Computed_Style * s, double size, double parent, GLAYINLINE_TextStyle * ts,
    bool * clamped) {
  const GLAY_InlineEnv * env = b->env;
  Elem e;
  const GLAY_FontEntry * fe = NULL;
  GLAY_Error ignored;
  memset(&e, 0, sizeof e);
  memset(&ignored, 0, sizeof ignored);
  if (!glay__inline_taken(glay__inline_read_shift(env, s, &e.shift))) {
    return; /* (refused where the style is checked) */
  }
  e.style = s;
  if (glay__inline_fonts_in(b, s, &fe, &ignored) == GLAY_OK && fe) {
    e.line_height = glay__inline_used_line_height(env, s, fe, size, clamped);
  }
  glay__inline_shift_to(&e, parent, &ts->alignment, &ts->baseline_shift, &ts->baseline_shift_value, clamped);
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
  if ((r = glay__inline_text_style(env, s, ts, clamped, error)) != GLAY_OK || (r = glay__inline_text_props(env, s, lang, ts, &p->h->store, error)) != GLAY_OK ||
      (r = glay__inline_fonts_in(b, s, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "Ruby annotation content whose font matches no face was generated", "font-family");
  }
  if (b->letter_size > 0) {
    ts->size = glay__letter_set_size(b->letter_size); /* (in an initial letter, at its used size, as ruby_desc() sets the annotation) */
    glay__text_size_adjust(NULL, &ts->size_adjust);
  }
  ts->line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
  ts->line_height.value = glay__inline_line_side(fe, ts->size, b->env->grid, true) + glay__inline_line_side(fe, ts->size, b->env->grid, false);
  ts->alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  ts->baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  ts->baseline_shift_value = 0;
  /* `line-fit-edge` is an inline box's, and so its spans' (CSS Inline 3, 4.1). */
  glay__inline_line_fit(env, s, &ts->line_fit_over, &ts->line_fit_under);
  return GLAY_OK;
}

GLAY_InlineColumn * glay__inline_column_find(const GLAY_InlineColumns * columns, const GLAY_Box * box) {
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

/* The style whose space the stops of a preserved tab are counted in: the block container's (CSS Text 4, #tab-size-property: "the
   advance width of the space character ... of the nearest block container ancestor"), which an initial letter is not. */
const GLAYINLINE_TextStyle * glay__inline_tab_strut(const Para * p) {
  return p->b.tabs ? p->b.tabs : &p->h->strut;
}

void glay__inline_rules_of(const Para * p, const GMARK_CSS_Computed_Style * s, GLAYINLINE_TextRules * out) {
  glay__text_rules(&p->b.env->t, s, glay__inline_tab_strut(p), out);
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
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's text rules", NULL);
  }
  glay__inline_rules_of(p, p->b.root_style, &root);
  for (size_t k = 0; k < a->box_count; k++) {
    const GLAYINLINE_TextRules * up = bx[k].parent ? in[bx[k].parent - 1] : &root;
    GLAYINLINE_TextRules own;
    in[k] = up;
    glay__inline_rules_of(p, a->boxes[k].style, &own);
    if (!glay__text_rules_equal(&own, up)) {
      GLAYINLINE_TextRules * kept = (GLAYINLINE_TextRules *)glay__text_store_alloc(&h->store, sizeof *kept);
      if (!kept) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's text rules", NULL);
      }
      *kept = own;
      bx[k].text_rules = in[k] = kept;
    }
  }
  return GLAY_OK;
}

/* Annotation `a`'s content as layout-inline's (ann_content()): its spans, each text in its own style or an atomic
   inline's object (glay__inline_atom_object(), in the style of the box it is in, its object kept in the span for its fragment), and
   its boxes, each in its own style with its own white space, unicode-bidi (a nested ruby's boxes are isolates, CSS Ruby
   1, 3.5: glay__inline_ruby_bidi()) and inline-axis edges (none on a base container, CSS Ruby 1, "Styling Ruby Boxes"; none on an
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
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's content", NULL);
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
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic inline its block container did not lay out", NULL);
      }
      glay__inline_read_size(env, s->style, &psize, clamped);
      s->own_shift = false;
      if ((r = glay__inline_atom_object(b, &b->atoms[s->atom_index], s->style, psize, &s->own_shift, &sp[i].style, &obs[o], error)) != GLAY_OK) {
        return r;
      }
      s->object = &obs[o++];
    }
    else if (s->empty) {
      glay__inline_empty_base_object(&obs[o]);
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
    if ((z->style.unicode_bidi = glay__inline_ruby_bidi(env, y->style, b->bidi)) != GLAYINLINE_UNICODE_BIDI_NORMAL) {
      z->style.direction = glay__inline_span_direction(y->style);
    }
    {
      /* Off its parent's baseline by its vertical-align (the anonymous box of a `display: contents` element's white
         space, above, has none); the annotation's own box's parent is its annotation container. */
      double psize = 0;
      glay__inline_read_size(env, y->parent ? a->boxes[y->parent - 1].style : a->parent_style, &psize, clamped);
      ann_shift(b, y->style, z->style.size, psize, &z->style, clamped);
    }
    glay__inline_box_trim(env, y->style, b->flow, z);
    if (y->kind != ANN_BOX_BC) {
      AnnEdges e;
      if ((r = glay__inline_ann_box_edges(b, y->style, b->block_flow != NULL, &e, error)) != GLAY_OK) {
        return r;
      }
      z->edge_start = e.ms + e.bps;
      z->edge_end = e.me + e.bpe;
      z->clone = glay__inline_style_cloned(env, y->style);
      {
        bool start_over = glay__inline_over_at_block_start(b->flow);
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
    const GLAY_InlineColumn * c = glay__inline_column_find(env->columns, a->box ? a->box : a->container);
    if (c && c->pad != 0) {
      GLAYINLINE_InlineBox * z = (GLAYINLINE_InlineBox *)glay__text_store_alloc(&h->store, (a->box_count + 1) * sizeof *z);
      if (!z) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a ruby annotation's column", NULL);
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

/* Ruby annotation `a` as layout-inline's (glay__inline_ruby_make()), but for its base range, and its nested rubies' annotations as its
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
  if ((r = glay__inline_text_style(env, a->style, &x->style, clamped, error)) != GLAY_OK ||
      (r = glay__inline_text_props(env, a->style, glay__inline_lang(env, a->box ? a->box : a->container ? a->container : b->root_box),
           &x->style, &h->store, error)) != GLAY_OK ||
      (r = glay__inline_fonts_in(b, a->style, &fe, error)) != GLAY_OK) {
    return r;
  }
  if (!fe) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A ruby annotation whose font matches no face was generated", "font-family");
  }
  glay__inline_read_size(env, a->style, &size, clamped);
  if (b->letter_size > 0) {
    /* In an initial letter, set at its used size, as everything in it is (glay__inline_enter()). */
    size = x->style.size = glay__letter_set_size(b->letter_size);
    glay__text_size_adjust(NULL, &x->style.size_adjust);
  }
  x->style.line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH;
  /* Inter-annotation white space takes no room across its level (ruby_verdict()). */
  x->style.line_height.value = a->white_space ? 0 : glay__inline_line_side(fe, size, env->grid, true) + glay__inline_line_side(fe, size, env->grid, false);
  /* The annotation container's strut, on its track's baseline; the annotation's own vertical-align is its box's,
     which holds its text (ann_desc()). */
  x->style.alignment = GLAYINLINE_ALIGNMENT_BASELINE;
  x->style.baseline_shift = GLAYINLINE_BASELINE_SHIFT_NONE;
  x->style.baseline_shift_value = 0;
  if (a->box_count && a->boxes[0].kind == ANN_BOX_OWN) {
    /* Its annotation container holds its margin box (CSS Ruby 1, "Block-axis Interlinear Layout"). */
    AnnEdges e;
    bool start_over = glay__inline_over_at_block_start(b->flow);
    if ((r = glay__inline_ann_box_edges(b, a->boxes[0].style, b->block_flow != NULL, &e, error)) != GLAY_OK) {
      return r;
    }
    x->edge_over = start_over ? e.mbs + e.before : e.mbe + e.after;
    x->edge_under = start_over ? e.mbe + e.after : e.mbs + e.before;
  }
  if (!a->white_space) {
    /* Set in its own direction (CSS Ruby 1, 3.5: it is ordered with its base by its base container's direction, which
       layout-inline does with the base's box, and its own text is laid out in its own inline base direction). */
    x->style.direction = glay__inline_span_direction(a->style);
  }
  {
    /* Its own white-space-collapse and text-wrap-mode (CSS Text 3, 4.1.1 and 5.1: the box that holds the text says),
       its `rt`'s or, for an anonymous annotation, its container's (CSS Ruby 1, Appendix A.1 gives both `nowrap`); an
       annotation that does not wrap stays whole over the first piece of a base a forced break divides (CSS Ruby 1,
       "Breaking Within Bases"). */
    WhiteSpace w;
    glay__inline_read_white_space(env, a->style, &w);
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
     justification opportunities (its own `text-justify`, the initial `auto`: markup's sheet leaves out Appendix A.1's
     `ruby`, as browsers do), and centered where it has none. */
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
  /* Broken across lines with its base (CSS Ruby 1, "Breaking Within Bases"): at a soft wrap opportunity in the base where
     every annotation over it has one in it, which under the UA sheet's `rt { white-space: nowrap }` none has, and at a forced
     line break in it always. layout-inline sees to that: it divides the annotation at the opportunity in it nearest each
     piece's share of the base, or keeps it whole on the first piece where it has none, and widens each piece of the base
     to its piece of it. */
  x->group_break = false;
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
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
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
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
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
  const GLAY_InlineColumn * c = glay__inline_column_find(b->env->columns, a->box ? a->box : a->container);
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

void glay__inline_spans_text(const Build * b, size_t sf, size_t se, size_t * start, size_t * end) {
  *start = sf < b->count ? b->info[sf].start : b->length;
  *end = se > sf ? b->info[se - 1].end : *start;
}

/* An annotation being put in its paragraph's order: by where its base is, then as they were made. */
typedef struct AnnKey {
  size_t at, made, of;
  GLAYINLINE_Annotation annotation;
} AnnKey;

static int ann_order(const void * x, const void * y) {
  const AnnKey * a = (const AnnKey *)x, * b = (const AnnKey *)y;
  if (a->at != b->at) {
    return a->at < b->at ? -1 : 1;
  }
  return a->made < b->made ? -1 : a->made > b->made;
}

GLAY_Result glay__inline_ruby_make(Para * p, bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  Holder * h = p->h;
  size_t ne = p->po.annotation_count, n = ne + b->ruby_count;
  GLAYINLINE_Annotation * out;
  size_t * of;
  AnnKey * key;
  GLAY_Result r;
  if (!b->ruby_count) {
    return GLAY_OK;
  }
  out = (GLAYINLINE_Annotation *)glay__text_store_alloc(&h->store, n * sizeof *out);
  of = (size_t *)glay__text_store_alloc(&h->store, n * sizeof *of);
  if (!out || !of) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < ne; i++) {
    out[i] = p->po.annotations[i];
    of[i] = SIZE_MAX;
  }
  key = (AnnKey *)b->a->calloc_fn(b->a->ctx, n, sizeof *key);
  if (!key) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  for (size_t i = 0; i < ne; i++) {
    key[i].at = out[i].base_start;
  }
  for (size_t j = 0; j < b->ruby_count; j++) {
    RubyAnn * a = &b->ruby[j];
    GLAYINLINE_Annotation * x = &out[ne + j];
    size_t first = j; /* the first annotation of its merging level */
    if ((r = ruby_desc(p, a, x, clamped, error)) != GLAY_OK) {
      b->a->free_fn(b->a->ctx, key);
      return r;
    }
    glay__inline_spans_text(b, a->span_first, a->span_end, &x->base_start, &x->base_end);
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
    for (size_t k = a->plan; (a->merge || a->merge_auto) && k < j; k++) { /* (its ruby's first, RubyAnn::plan) */
      const RubyAnn * o = &b->ruby[k];
      if (o->segment == a->segment && o->level == a->level) {
        first = k;
        break;
      }
    }
    key[ne + j].at = first == j ? x->base_start : b->info[b->ruby[first].span_first].start;
  }
  merge_levels(b->env, b->ruby, b->ruby_count, h->text, out + ne);
  for (size_t j = 0; j < b->ruby_count; j++) {
    const RubyAnn * a = &b->ruby[j];
    size_t * at = (size_t *)glay__text_store_alloc(&h->store, (a->col_count + 1) * sizeof *at);
    if (!at) {
      b->a->free_fn(b->a->ctx, key);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
    }
    for (size_t c = 0; c < a->col_count; c++) {
      at[c] = b->info[a->cols[c].at].start;
    }
    if ((r = set_columns(h, a, at, &out[ne + j], error)) != GLAY_OK) {
      b->a->free_fn(b->a->ctx, key);
      return r;
    }
  }
  /* By base range, a merging level by its first's, those at one place in the order they were made. */
  for (size_t i = 0; i < n; i++) {
    key[i].made = i;
    key[i].annotation = out[i];
    key[i].of = of[i];
  }
  if (n > 1) {
    qsort(key, n, sizeof *key, ann_order);
  }
  for (size_t i = 0; i < n; i++) {
    out[i] = key[i].annotation;
    of[i] = key[i].of;
  }
  b->a->free_fn(b->a->ctx, key);
  p->po.annotations = out;
  p->po.annotation_count = n;
  h->ruby_of = of;
  h->ruby_of_count = n;
  if (n && (!(h->ann_box = (const GLAY_Box **)b->a->calloc_fn(b->a->ctx, n, sizeof *h->ann_box)) ||
               !(h->ann_container = (const GLAY_Box **)b->a->calloc_fn(b->a->ctx, n, sizeof *h->ann_container)) ||
               !(h->ann_text = (AnnText *)glay__text_store_alloc(&h->store, n * sizeof *h->ann_text)))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory setting a paragraph's ruby", NULL);
  }
  memset(h->ann_text, 0, n * sizeof *h->ann_text);
  for (size_t i = 0; i < n; i++) {
    if (of[i] != SIZE_MAX) {
      h->ann_box[i] = b->ruby[of[i]].box;
      h->ann_container[i] = b->ruby[of[i]].container;
      if ((r = glay__inline_ann_text_make(p, b->ruby, of[i], i, &h->ann_text[i], error)) != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}
