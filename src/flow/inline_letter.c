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
 * Initial letters (CSS Inline 3, 7; design.md §12): their values, their size and layout, the line boxes beside them and
 * their fragments.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"
#include "shape_outside.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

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
    return glay__inline_ok_verdict();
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
    return glay__inline_impossible("markup gave an initial-letter that is not normal or a size with a sink", "initial-letter");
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
  return glay__inline_ok_verdict();
}

static GLAY_Result initial_limit(const Initial * in, GLAY_Error * error) {
  return in->past ? glay__inline_fail(error, GLAY_ERR_LIMIT, "An initial letter's size or sink is past INT32_MAX lines", "initial-letter") : GLAY_OK;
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
      return glay__inline_impossible("markup gave an initial-letter-align that is not its keywords", "initial-letter-align");
    }
  }
  if (!n) {
    return glay__inline_impossible("markup gave no initial-letter-align", "initial-letter-align");
  }
  return glay__inline_ok_verdict();
}

/* `initial-letter-wrap` (CSS Inline 3, 7.5): none, first, all, grid, or a length the first line moves by. */
static Verdict read_letter_wrap(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_InitialLetterWrap * out) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.initial_letter_wrap);
  *out = GLAYINLINE_INITIAL_LETTER_WRAP_NONE;
  if (glay__is_keyword(v, "none")) {
    return glay__inline_ok_verdict();
  }
  if (glay__is_keyword(v, "first")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_FIRST;
    return glay__inline_ok_verdict();
  }
  if (glay__is_keyword(v, "all")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_ALL;
    return glay__inline_ok_verdict();
  }
  if (glay__is_keyword(v, "grid")) {
    *out = GLAYINLINE_INITIAL_LETTER_WRAP_GRID; /* (its grid: letter_grid()) */
    return glay__inline_ok_verdict();
  }
  {
    /* A length-percentage. "Percentages: relative to logical width of (last fragment of) initial letter" (CSS Inline
       3, `initial-letter-wrap`): resolved once the letter is laid out (letter_wrap_adjust()). */
    GLAY_Unit basis = glay_unit_zero(), u;
    GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
    bool over = false;
    if (v && glay_length_resolve(v, &basis, 1.0, &u, &kind, &over, NULL) == GLAY_OK && kind != GLAY_LENGTH_NOT_LENGTH) {
      *out = GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH;
      return glay__inline_ok_verdict();
    }
  }
  return glay__inline_impossible("markup gave an initial-letter-wrap that is not a keyword of it or a length-percentage", "initial-letter-wrap");
}

/* The length an `initial-letter-wrap` length-percentage moves the first line by, its percentages of `width`, the logical
   width of the initial letter's border box (CSS Inline 3, `initial-letter-wrap`). */
static double letter_wrap_adjust(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, double width, bool * clamped) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.initial_letter_wrap);
  GLAY_Unit basis, u;
  GLAY_LengthKind kind = GLAY_LENGTH_NOT_LENGTH;
  bool over = false;
  if (!glay_unit_from_measure(width, &basis, clamped) ||
      glay_length_resolve(v, &basis, glay__used_zoom(s), &u, &kind, &over, NULL) != GLAY_OK ||
      kind != GLAY_LENGTH_RESOLVED) {
    return 0; /* read_letter_wrap() took only a length-percentage */
  }
  if (over && clamped) {
    *clamped = true;
  }
  return glay_unit_to_px(u);
}

/* `shape-outside` where the letter's wrap reads it: refused for an image whose alpha nothing gives. */
static Verdict read_letter_shape(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, GLAYINLINE_InitialLetterWrap wrap) {
  if ((wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL || wrap == GLAYINLINE_INITIAL_LETTER_WRAP_FIRST) &&
      glay__shape_kind(&env->flow->shape, s) == GLAY_SHAPE_IMAGE && !glay_styled_tree_has(env->tree, GLAY_STYLED_CB_IMAGE_ALPHA)) {
    return (Verdict){"shape-outside: an image, with no image_alpha callback in the styled tree", "-", NULL, NULL};
  }
  return glay__inline_ok_verdict();
}

bool glay__inline_initial_taken(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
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

bool glay__inline_letter_sinks(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s) {
  Initial in;
  Verdict v = read_initial(env, s, &in);
  return !v.feature && !v.internal && in.size > 0 && (in.sink > 1 || in.past);
}

GLAY_Result glay__inline_check_initial_letter(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style,
    GLAY_InlineRefuseFn refuse, void * user, GLAY_Error * error) {
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  GLAY_Result r;
  if ((r = glay__inline_deliver(read_initial(env, style, &in), refuse, user, error)) != GLAY_OK || in.size == 0) {
    return r;
  }
  if ((r = glay__inline_deliver(read_letter_align(env, style, &align, &border_box), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__inline_deliver(read_letter_wrap(env, style, &wrap), refuse, user, error)) != GLAY_OK) {
    return r;
  }
  return glay__inline_deliver(read_letter_shape(env, style, wrap), refuse, user, error);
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

/* The character grid `initial-letter-wrap: grid` lands the exclusion's end edge on, "a multiple of (1ic +
   letter-spacing) as computed on the containing block" (CSS Inline 3), into `L->wrap`, and where `justify-self` puts the
   letter box in what that adds to it ("The 'justify-self' property can then be used to align the initial letter box
   within the exclusion area"). 1ic is U+6C34's advance in the block's fonts, 1em where none says it (CSS Values 4). A
   grid of no size adds nothing. */
static GLAY_Result letter_grid(Build * b, const GMARK_CSS_Computed_Style * s, Letter * L, bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = b->env;
  const GMARK_CSS_Computed_Style * cs = glay__inline_box_style(b->root_box);
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs), own = gmark_css_computed_flow(s);
  const GLAY_FontEntry * fe = NULL;
  double size = 0, em = 1, spacing = 0, found_em = 0, factor = 1;
  size_t face = 0;
  bool found = false, stretch = false;
  GLAY_AlignPosition position;
  GLAY_AlignSafety safety;
  GLAY_Result r;
  if (L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_GRID) {
    return GLAY_OK;
  }
  glay__inline_read_size(env, cs, &size, clamped);
  if ((r = glay__inline_fonts_for(env, cs, &fe, error)) != GLAY_OK ||
      (r = glay__font_advance(fe, 0x6C34,
           (cf.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || cf.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
               cf.text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS,
           env->a, &found, &found_em, &face, error)) != GLAY_OK ||
      (found && (r = glay__face_factor(fe, face, gmark_css_computed_root(cs, env->t.font_size_adjust), &found, &factor, error)) != GLAY_OK)) {
    return r;
  }
  if (found) {
    em = found_em * factor;
  }
  glay__inline_read_spacing(env, cs, env->p.letter_spacing, size, &spacing, clamped);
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
  return free * L->justify - (glay__inline_far_start(flow) ? free : 0);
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
  const GMARK_CSS_Computed_Style * own = glay__inline_box_style(root_box);
  const GLAY_FontEntry * rf = NULL, * of;
  double own_size = root_size, first_pitch, kh = 0, step = 0;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(cs), lflow = gmark_css_computed_flow(letter);
  GLAY_Result r;
  if ((r = glay__inline_fonts_for(env, cs, &rf, error)) != GLAY_OK) {
    return r;
  }
  if (!rf) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A block container whose font matches no face was laid out", "font-family");
  }
  of = rf;
  /* The block's writing mode and text orientation, and the dominant baselines of the body's paragraph and the letter's
     own (CSS Inline 3, 4.1): layout-inline measures each alignment point from its paragraph's dominant baseline, and
     the baselines given and returned are those. */
  memset(&out->frame, 0, sizeof out->frame);
  out->frame.writing_mode = glay__inline_writing_mode(&flow);
  out->frame.text_orientation = glay__inline_text_orientation_of(&flow);
  out->frame.body_baseline = glay__inline_resolved_kind(glay__inline_dominant_of(env, cs), &flow);
  out->frame.letter_baseline = glay__inline_resolved_kind(glay__inline_dominant_of(env, letter), &lflow);
  first_pitch = glay__inline_used_line_height(env, cs, rf, root_size, clamped);
  if (own && own != cs) {
    if ((r = glay__inline_fonts_for(env, own, &of, error)) != GLAY_OK) {
      return r;
    }
    if (!of) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A block container whose font matches no face was laid out", "font-family");
    }
    glay__inline_read_size(env, own, &own_size, clamped);
  }
  out->pitch = own && own != cs ? glay__inline_used_line_height(env, own, of, own_size, clamped) : first_pitch;
  {
    GLAY_Unit grid;
    if ((r = glay__line_grid_spacing(env, root_box, out->pitch, &grid, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (glay_unit_cmp(grid, glay_unit_zero()) > 0) {
      out->pitch = glay_unit_to_px(grid);
    }
  }
  /* The first line's dominant baseline, from the block-start edge of its line box: the root inline box's alphabetic
     one (half the leading and the ascent, or in vertical-lr, whose line-over side faces the block end, the descent),
     less how far the dominant one is toward the line-over side from it in its face. */
  if ((r = glay__inline_baseline_height(env->a, body, out->frame.writing_mode, out->frame.text_orientation, out->frame.body_baseline, &kh,
           error)) != GLAY_OK) {
    return r;
  }
  const GLAY_FontLine rl = glay__font_line(rf, root_size, env->grid);
  const double root_over = glay__leading_over(first_pitch - (rl.ascent + rl.descent), env->grid) + rl.ascent;
  out->first_baseline = glay__inline_over_at_block_start(&flow) ? root_over - kh : first_pitch - root_over + kh;
  /* A line rounded up to its step has half of what that adds before its content, and the letter is on the first line's baseline. */
  if ((r = glay__rhythm_line_step(env->flow, cs, &step, clamped, error)) != GLAY_OK) {
    return r;
  }
  out->first_baseline += (glay__rhythm_line(first_pitch, step) - first_pitch) / 2;
  if (!(out->pitch > 0)) {
    out->pitch = GLAY_UNIT_LEAST_PX; /* layout-inline sizes against a pitch above zero: the least length there is */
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
    return glay__inline_to_glay(lr, &ie, error);
  }
  return GLAY_OK;
}

/* Whether a character of Unicode General Category Zs (a space, a no-break space, an em space) is at byte `at` of `text`. */
static bool space_at(const char * text, size_t length, size_t at) {
  uint32_t cp = 0;
  return at < length && guni_utf8_decode(text + at, length - at, &cp, NULL) &&
         (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR));
}

/* Whether the first typographic character unit after span `span` of `b` (an initial letter's) belongs to Unicode
   General Category Zs (`initial-letter-wrap: first`). */
static bool letter_followed_by_space(const Build * b, size_t span) {
  return space_at(b->text, b->length, b->info[span].end);
}

/* An inline initial letter's layout as its exclusion reads it: its line on the first line of the normal text alone
   (Letter::last_line). */
static GLAYINLINE_Layout letter_line(const Letter * L) {
  GLAYINLINE_Layout v = L->h->layout;
  v.lines += L->last_line;
  v.line_count = 1;
  return v;
}

GLAYINLINE_Result glay__inline_letter_exclusion(const Letter * L, double top, double height, bool first_line, double * width,
    GLAYINLINE_Error * ie) {
  double full;
  if (L->shape && (L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL || (first_line && !L->wrap.followed_by_space))) {
    GLAY_Unit from = glay_unit_zero(), size = glay_unit_zero();
    GLAY_ExclusionRoom room;
    (void)glay_unit_from_measure(top - L->lowered, &from, NULL); /* (its shape is where it was made) */
    (void)glay_unit_from_measure(height, &size, NULL);
    glay__exclusions_line_room(L->shape, from, size, &room, NULL);
    *width = L->shape_right ? -glay_unit_to_px(room.end) : glay_unit_to_px(room.start);
    if (glay_unit_cmp(L->shape_right ? room.end : room.start, L->shape_right ? glay_unit_max() : glay_unit_min()) == 0 || !(*width > 0)) {
      *width = 0; /* (the shape is not in the band, or not past the line's start) */
    }
    return GLAYINLINE_OK;
  }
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

bool glay__inline_letter_varies(const Letter * L) {
  return L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL && (!L->atomic || L->shape);
}

GLAYINLINE_Result glay__inline_letter_lower(const Letter * L, double top, double height, double width, double room, double * next_top) {
  GLAY_LogicalSize line = {glay_unit_zero(), glay_unit_zero()};
  GLAY_LogicalRect content;
  GLAY_Unit from = glay_unit_zero(), next;
  bool clamped = false;
  size_t steps = 0;
  memset(&content, 0, sizeof content);
  (void)glay_unit_from_measure(top - L->lowered, &from, &clamped);
  (void)glay_unit_from_measure(height, &line.block_size, &clamped);
  (void)glay_unit_from_measure(width, &line.inline_size, &clamped);
  (void)glay_unit_from_measure(room, &content.size.inline_size, &clamped);
  if (L->shape_right) {
    content.offset.inline_offset = glay_unit_neg(content.size.inline_size);
  }
  if (!glay__exclusions_line_fit(L->shape, from, &content, line, (size_t)(L->shape_steps < SIZE_MAX ? L->shape_steps : SIZE_MAX), &next, &steps)) {
    return GLAYINLINE_ERR_LIMIT;
  }
  *next_top = glay_unit_cmp(next, from) > 0 ? glay_unit_to_px(next) + L->lowered : top;
  return GLAYINLINE_OK;
}

void glay__inline_letter_lowered(Letter * L, double by) {
  const double d = by - L->lowered;
  L->lowered = by;
  L->baseline += d;
  L->top += d;
  L->raised -= d; /* (the room the first line takes before it is part of the lines it is raised by) */
  L->bottom += d;
  L->box_top += d;
  L->wrap.letter_baseline += d;
}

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
   the margin boxes of any atomic inlines it contains" (CSS Inline 3, Sizing the Initial Letter Box); the outlines are
   letter_ink()'s. */
/* How far physical extent [lo, hi] across a line (a y in a row, an x in a column) reaches from `baseline` toward the
   block start (`*above`) and the block end (`*below`), raising them to it. */
static void reach_from(const GMARK_CSS_Flow * flow, double lo, double hi, double baseline, double * above, double * below) {
  bool start_high = glay__inline_vertical_flow(flow) && gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_RIGHT;
  double up = start_high ? hi - baseline : baseline - lo, down = start_high ? baseline - lo : hi - baseline;
  *above = up > *above ? up : *above;
  *below = down > *below ? down : *below;
}

/* The same for the glyphs' outlines. (What hangs is in a line's ink too, which only makes the box hold more than it must.) */
static void letter_ink(const Para * lp, const Holder * h, size_t first, size_t end, double * above, double * below) {
  for (size_t li = first; li < end && li < h->layout.line_count; li++) {
    const GLAYINLINE_Line * l = &h->layout.lines[li];
    if (!(l->ink.width > 0 && l->ink.height > 0)) {
      continue;
    }
    if (glay__inline_vertical_flow(lp->b.flow)) {
      reach_from(lp->b.flow, l->ink.x, l->ink.x + l->ink.width, l->baseline, above, below);
    }
    else {
      reach_from(lp->b.flow, l->ink.y, l->ink.y + l->ink.height, l->baseline, above, below);
    }
  }
}

static void ann_reach(const GMARK_CSS_Flow * flow, const GLAYINLINE_LineAnnotation * an, size_t n, double baseline, double * above,
    double * below) {
  for (size_t i = 0; i < n; i++) {
    if (glay__inline_vertical_flow(flow)) {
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
      if (glay__inline_vertical_flow(lp->b.flow)) {
        /* Across the column from its pen, its ascent toward the line-over side (glay__inline_over_right()). */
        double pen = run->glyphs[0].pen_x, toward = glay__inline_over_right(lp->b.flow) ? 1 : -1;
        double a1 = pen + toward * run->ascent, a2 = pen - toward * run->descent;
        reach_from(lp->b.flow, a1 < a2 ? a1 : a2, a1 < a2 ? a2 : a1, l->baseline, above, below);
      }
      else {
        double pen = run->glyphs[0].pen_y, up = l->baseline - (pen - run->ascent), down = pen + run->descent - l->baseline;
        *above = up > *above ? up : *above;
        *below = down > *below ? down : *below;
      }
    }
    ann_reach(lp->b.flow, l->annotations, l->annotation_count, l->baseline, above, below);
  }
}

double glay__inline_align_offset(GLAYINLINE_Align align, GLAYINLINE_AlignLast last, bool rtl, double free) {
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

/* What of run `run`, the outermost at one end (`high`: the far one) of a line of an initial letter held by `h`, is outside the
   letter's outlines there, `gap` being from them to the end of its advance: all of it, but for a space or a preserved tab
   kept there, which is content and not a bearing, and only has its letter spacing after it. 0 for an atomic inline. */
static double run_bearing(const Holder * h, const GLAYINLINE_LineRun * run, bool high, double gap) {
  size_t at;
  if (run->object) {
    return 0;
  }
  at = run->glyphs[high ? run->glyph_count - 1 : 0].cluster;
  if (space_at(h->text, h->text_length, at) || (at < h->text_length && h->text[at] == '\t')) {
    return high == !(run->level & 1) ? h->spans[run->span].style.letter_spacing : 0;
  }
  return gap;
}

/* The side bearings of line `l` of an initial letter's content, held by `h`: what its glyphs' advances take beside their
   outlines, on the side of the smaller coordinate along the line (`*low`) and on the other (`*high`), negative where the
   outlines reach past the advance. "Its content box is sized to fit ... The glyph outlines of all the glyphs it contains ... as
   well as the margin boxes of any atomic inlines it contains" (CSS Inline 3, Sizing the Initial Letter Box, in each dimension
   that is automatic), so an automatic content box is its line less these, and its outlines begin where it does: at the start of
   the line, where a letter has no edges there. (Inline Kerning asks that of a box as wide as the advances.) 0 on both where
   nothing has an outline. */
static void letter_bearings(const Build * b, const Holder * h, const GLAYINLINE_Line * l, double * low, double * high) {
  const bool column = glay__inline_vertical_flow(b->flow);
  const GLAYINLINE_LineRun * first = NULL, * last = NULL;
  const double ink = column ? l->ink.y : l->ink.x, size = column ? l->ink.height : l->ink.width;
  *low = *high = 0;
  if (!(l->ink.width > 0 && l->ink.height > 0)) {
    return;
  }
  for (size_t i = 0; i < l->run_count; i++) {
    const GLAYINLINE_LineRun * run = &l->runs[i];
    if (!run->glyph_count || run->hanging) {
      continue; /* (what hangs is not in the line's extent) */
    }
    first = !first || run->pos < first->pos ? run : first;
    last = !last || run->pos + run->advance > last->pos + last->advance ? run : last;
  }
  if (first) {
    *low = run_bearing(h, first, false, ink - first->pos);
    *high = run_bearing(h, last, true, last->pos + last->advance - (ink + size));
  }
}

/* The letter spacing after the last character of line `l` of an initial letter held by `h`, which is between it and the text
   after the letter: it is no part of the letter's box, and follows it but where the letter is sunken (Inline Flow Layout: "any
   'letter-spacing' ... that would normally be introduced by the juxtaposition of the contents of a sunken initial and the
   subsequent contents of the line is suppressed"). */
static double letter_spacing_after(const Holder * h, const GLAYINLINE_Line * l) {
  const GLAYINLINE_LineRun * last = NULL;
  for (size_t i = 0; i < l->run_count; i++) {
    last = l->runs[i].glyph_count && (!last || l->runs[i].start > last->start) ? &l->runs[i] : last;
  }
  return last && !last->object ? h->spans[last->span].style.letter_spacing : 0;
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
  bool far = glay__inline_box_far_start(e), start_on = k == 0 || e->cloned, end_on = e->cloned;
  double ml = far ? (end_on ? e->me : 0) : (start_on ? e->ms : 0), mr = far ? (start_on ? e->ms : 0) : (end_on ? e->me : 0);
  double bl = far ? (end_on ? e->bpe : 0) : (start_on ? e->bps : 0), br = far ? (start_on ? e->bps : 0) : (end_on ? e->bpe : 0);
  double lo = l->offset, hi = l->offset + l->extent, low = 0, high = 0, text;
  GLAY_Unit auto_inline, pb_inline, m_inline, used;
  GLAYINLINE_Align align;
  GLAYINLINE_AlignLast last;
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
    letter_bearings(b, L->mark_cut && k + 1 == L->mark_on ? L->mark_cut : w->h, l, &low, &high);
    lo += low;
    hi -= high;
  }
  text = hi > lo ? hi - lo : 0;
  if (!glay_unit_from_measure(bl + text + br, &auto_inline, clamped) || !glay_unit_from_measure(bl + br, &pb_inline, clamped) ||
      !glay_unit_from_measure(ml + mr, &m_inline, clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
  }
  if ((r = glay__letter_size(b->env->flow, e->style, b->flow, true, &b->letter_basis[0], m_inline, pb_inline, auto_inline, &used, NULL,
           clamped, error)) != GLAY_OK) {
    return r;
  }
  *width = glay_unit_to_px(used);
  if (margins) {
    margins[0] = ml;
    margins[1] = mr;
  }
  glay__inline_read_align(b->env, (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box), &align, &last);
  if (L->auto_inline) {
    /* (The line was broken and aligned with its bearings, which the box has not: it is aligned in the room they leave.) */
    *left = lo - low - bl + glay__inline_align_offset(align, last, L->start_far, low + high);
    *dx = bl - lo;
  }
  else {
    *left = L->line_left + glay__inline_align_offset(align, last, glay__inline_far_start(b->flow), L->line_room - (ml + *width + mr)) + ml;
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
  double ind = 0, room, widest = glay__inline_vertical_flow(b->flow) ? h->layout.height : h->layout.width, outer = 0, outer_left = 0;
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
  glay__inline_read_indent(env, (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box), b->indent_basis, &ind, &hanging, &each, clamped);
  if (hanging) {
    ind = 0;
  }
  /* The inline-start edges of the inline boxes the letter is in, which are before it on its first line, and on each
     after it, each being formatted as if it were the first (glay__inline_letter_only_make()). */
  for (size_t k = e->parent; k != SIZE_MAX; k = b->elems[k].parent) {
    const Elem * o = &b->elems[k];
    outer += o->ms + o->bps;
    outer_left += glay__inline_box_far_start(o) ? 0 : o->ms + o->bps;
  }
  room = __builtin_isinf(b->letter_room) ? INFINITY : b->letter_room - ind - outer;
  room = room > 0 ? room : 0;
  L->line_left = (glay__inline_far_start(b->flow) ? 0 : ind) + outer_left;
  L->line_room = room;
  if (!forced && (!L->auto_inline || one_line <= room + 1e-9)) {
    return GLAY_OK;
  }
  if (!(w = (Para *)b->a->calloc_fn(b->a->ctx, 1, sizeof *w))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making an initial letter", NULL);
  }
  memset(&pl, 0, sizeof pl);
  pl.size = L->size;
  pl.tabs = p->h->strut;
  pl.edges = L->auto_inline;
  pl.block = (const GMARK_CSS_Computed_Style *)glay_box_style(b->root_box);
  memset(&ie, 0, sizeof ie);
  if ((r = glay__inline_paragraph_make(env, e->box, b->flow, b->content_inline, &zero, NULL, b->atoms ? b->atoms + L->atom_first : NULL, L->atom_count,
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
    lr = glay__inline_lay_boxes(&w->b, w->h->paragraph, &fo, &w->h->layout, &ie);
  }
  else {
    lr = glay__inline_lay(&w->b, w->h->paragraph, GLAYINLINE_UNBOUNDED, &w->h->layout, &ie);
  }
  if (lr != GLAYINLINE_OK) {
    r = glay__inline_to_glay(lr, &ie, error);
    goto failed;
  }
  w->h->laid_out = true;
  if (w->h->layout.stopped_by_budget) {
    r = glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying an initial letter out", "layout-inline");
    goto failed;
  }
  if ((n = w->h->layout.line_count) < 2) {
    /* No opportunity in the room its edges leave: one line, past the block's end, as any unbreakable content is. */
    glay__inline_paragraph_free(b->a, w);
    b->a->free_fn(b->a->ctx, w);
    return GLAY_OK;
  }
  /* Its last line, alone and from the left of its own layout, in a line box that holds it on one line. */
  s = w->h->layout.lines[n - 1].start;
  glay__inline_lines_drop(h);
  memset(&fo, 0, sizeof fo);
  lr_room.left = 0;
  lr_room.width = 2 * (widest > 1 ? widest : 1) + 64;
  fo.boxes = letter_room_box;
  fo.ctx = &lr_room;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  fo.start_byte = s;
  if ((lr = glay__inline_lay_boxes(b, h->paragraph, &fo, &h->layout, &ie)) != GLAYINLINE_OK) {
    r = glay__inline_to_glay(lr, &ie, error);
    goto failed;
  }
  h->laid_out = true;
  if (h->layout.line_count == 0 && w->h->layout.lines[n - 1].extent == 0) {
    /* A forced break at the end of its content: its last line is empty, and the normal text starts on it (CSS Inline 3,
       Multi-line Initial Letters), the letter's box there being its edges. layout-inline lays nothing out from the
       paragraph's end, so the last line is the one its content laid out with no limit ends with, which is that empty
       line (it comes after a forced break, so no wrapping changes it). */
    glay__inline_lines_drop(h);
    if ((lr = glay__inline_lay(b, h->paragraph, GLAYINLINE_UNBOUNDED, &h->layout, &ie)) != GLAYINLINE_OK) {
      r = glay__inline_to_glay(lr, &ie, error);
      goto failed;
    }
    h->laid_out = true;
    L->last_line = h->layout.line_count - 1;
  }
  else if (h->layout.line_count != 1) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter's last line was laid out again as more than one", "layout-inline");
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
  glay__inline_paragraph_free(b->a, w);
  b->a->free_fn(b->a->ctx, w);
  return r;
}

/* Whether the letter's line is right to left. */
static bool line_rtl(const Build * b, const GMARK_CSS_Computed_Style * cs) {
  if (glay__inline_bidi_kind(b->env, cs) == GLAYINLINE_UNICODE_BIDI_PLAINTEXT) {
    /* CSS Text 3, 7.3: under `plaintext` a line's start side is its bidi paragraph's, which its first strong character
       decides (UAX #9, P2 and P3): the block's text's, in which the letter is one neutral object. */
    int strong = first_strong(b->text, b->length);
    if (strong >= 0) {
      return strong == 1;
    }
  }
  return gmark_css_flow_used_direction(b->flow) == GMARK_CSS_DIRECTION_RTL;
}

/* The side its line starts at. */
static void letter_start(const Build * b, Letter * L, const GMARK_CSS_Computed_Style * cs) {
  L->shape_right = line_rtl(b, cs);
  L->start_far = glay__inline_far_start(b->flow) != (L->shape_right != (gmark_css_flow_used_direction(b->flow) == GMARK_CSS_DIRECTION_RTL));
}

/* What `shape-outside` and `shape-margin` make of the letter's outline, under a wrap that reads it (CSS Inline 3, 7.7: "If the
   value of shape-outside is not none, shape-outside is used instead of the glyph outline. In both cases, shape-margin is applied
   to expand the outline, and the resulting outline is clipped by the initial letter's margin edges"). Its margin box is `outer`
   along the line, from L->top to L->bottom; its edges are `of`, or an atomic letter's (`of` NULL) its atom's. While the block is measured the letter takes its whole margin box, as a float with a
   shape does. */
static GLAY_Result letter_shape(const Build * b, Letter * L, const GMARK_CSS_Computed_Style * s, const GLAY_Box * box, const GLAY_ShapeBox * of,
    const GLAY_InlineAtom * at, GLAY_Unit outer, bool * clamped, GLAY_Error * error) {
  const GLAY_InlineEnv * env = b->env;
  GLAY_Edges margins = {glay_unit_zero(), glay_unit_zero(), glay_unit_zero(), glay_unit_zero()};
  GLAY_FloatShapeAsk ask = {b->a, env->flow, env->tree, env->max_shape_pixels, box, s, NULL, &margins, b->flow, b->content_inline};
  GLAY_Exclusion x;
  GLAY_Unit bottom;
  bool lacks = false;
  GLAY_Result r;
  memset(&x, 0, sizeof x);
  if (L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_ALL && L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_FIRST) {
    return GLAY_OK;
  }
  if ((r = glay__shape_margin(&env->flow->shape, s, b->content_inline, &L->wrap.shape_margin, clamped, error)) != GLAY_OK || b->pass != 0) {
    return r;
  }
  if (at) {
    ask.fragment = at->fragment;
    margins.inline_start = at->margin_inline_start;
    margins.inline_end = at->margin_inline_end;
    margins.block_start = at->margin_block_start;
    margins.block_end = at->margin_block_end;
  }
  r = at ? glay__float_shape(&ask, &x.shape, &lacks, clamped, error) : glay__box_shape(&ask, of, &x.shape, &lacks, clamped, error);
  if (r != GLAY_OK || !x.shape) {
    return r; /* (`lacks`: refused when the boxes were made, read_letter_shape()) */
  }
  x.side = L->shape_right ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
  x.rect.size.inline_size = outer;
  if (!glay_unit_from_measure(L->top, &x.rect.offset.block_offset, clamped) || !glay_unit_from_measure(L->bottom, &bottom, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
  }
  else {
    if (L->shape_right) {
      x.rect.offset.inline_offset = glay_unit_sub(x.rect.offset.inline_offset, x.rect.size.inline_size, clamped);
    }
    x.rect.size.block_size = glay_unit_sub(bottom, x.rect.offset.block_offset, clamped);
    L->shape_steps = env->max_shape_steps;
    r = glay__exclusions_add(b->a, NULL, &x, &L->shape, error);
  }
  glay__shape_unref(x.shape); /* (the space has its own) */
  return r;
}

GLAY_Result glay__inline_initial_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body, bool * clamped,
    GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  Letter * L = &b->letter;
  const Elem * e = &b->elems[L->elem];
  const GLAY_FontEntry * font = NULL; /* its faces at the size it is set at: `e` is a box of the text it is in */
  LetterFrame fr;
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false, start_over = glay__inline_over_at_block_start(b->flow), trimmed_start = false, trimmed_end = false, exact = false;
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
  if ((r = glay__inline_letter_fonts_for(env, e->style, &font, error)) != GLAY_OK) {
    return r;
  }
  if (!font) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter whose font matches no face was laid out", "font-family");
  }
  read_initial(env, e->style, &in);
  if ((r = initial_limit(&in, error)) != GLAY_OK) {
    return r;
  }
  read_letter_align(env, e->style, &align, &border_box);
  read_letter_wrap(env, e->style, &wrap);
  letter_start(b, L, cs);
  if ((r = letter_frame(env, b->root_box, cs, body, e->style, b->root_size, &fr, clamped, error)) != GLAY_OK) {
    return r;
  }
  pitch = fr.pitch;
  first_baseline = fr.first_baseline;
  if ((r = glay__inline_text_style(env, e->style, &letter, clamped, error)) != GLAY_OK) {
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
    ib.size = content > 0 ? content / (font->ascent + font->descent) : 0;
    ib.baseline = over + drop + e->block_before + glay__inline_line_side(font, ib.size, b->env->grid, start_over);
    ib.extent = (double)in.sink * pitch;
  }
  else if ((lr = glayinline_initial_letter_box_framed(&fr.frame, body, &letter, align, pitch, first_baseline, in.size, in.sink, &ib,
                &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  /* A letter may have no size: its one line's text has none, or its edges fill its border box. Its paragraph is still a letter's,
     which a size of 0 says it is not (Build::letter_size). */
  ib.size = ib.size > 0 ? ib.size : GLAY_LETTER_NO_SIZE;
  for (int sizing = 0;; sizing++) {
    bool trim_start = false, trim_end = false, trial;
    const double grid = env->grid;
    double over_part, under_part;
    const GLAYINLINE_BoxPiece * own = NULL;
    {
      /* Its content area about its own paragraph's dominant baseline, which is what its baseline is (`lh` toward the
         line-over side from its alphabetic one in its face at its used size, glay__inline_baseline_height()); under `border-box` the
         alignment put its alphabetic baseline, found from the box's block-start edge. Every distance here is along the
         block axis from the block-start edge of the first line box (`ascent` toward the block start, `descent` toward
         the block end): in vertical-lr the line-over side, where the font's ascent is, faces the block end. */
      GLAYINLINE_TextStyle at_size = letter;
      double lh = 0, alphabetic = ib.baseline;
      at_size.size = ib.size;
      if (ib.size > GLAY_LETTER_NO_SIZE && (r = glay__inline_baseline_height(b->a, &at_size, fr.frame.writing_mode, glay__inline_text_orientation_of(b->flow),
                              fr.frame.letter_baseline, &lh, error)) != GLAY_OK) {
        return r;
      }
      if (border_box) {
        alphabetic += start_over ? -lh : lh;
      }
      L->ascent = glay__inline_line_side(font, ib.size, b->env->grid, start_over) + (start_over ? -lh : lh);
      L->descent = glay__inline_line_side(font, ib.size, b->env->grid, !start_over) + (start_over ? lh : -lh);
      L->size = ib.size;
      L->baseline = alphabetic;
    }
    /* Its own paragraph: its content, text and the inline boxes it is in, in their styles at that size; its line height
       is not used (7.2). Its boxes are fragments in its own (glay__inline_letter_on_line()). */
    if (!(L->para = (Para *)b->a->calloc_fn(b->a->ctx, 1, sizeof *L->para))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making an initial letter", NULL);
    }
    memset(&pl, 0, sizeof pl);
    pl.size = ib.size;
    pl.tabs = body;
    glay__inline_read_trim(env, e->style, &trim_start, &trim_end);
    /* Under `border-box` a trimmed letter is made first to find what its trimmed content area is of its font size, which
       metrics on whole pixels would not say: that one has a grid too fine to matter. */
    trial = border_box && !sizing && (trim_start || trim_end);
    env->grid = trial ? 1e6 : grid;
    r = glay__inline_paragraph_make(env, e->box, b->flow, b->content_inline, &zero, NULL, b->atoms ? b->atoms + L->atom_first : NULL,
        L->atom_count, b->pass, b->first, &pl, NULL, b->a, L->para, clamped, error);
    env->grid = grid;
    if (r != GLAY_OK) {
      return r;
    }
    h = L->h = L->para->h;
    L->para->h = NULL; /* the letter's to release (glay__inline_paragraph_free()) */
    if ((lr = glay__inline_lay(b, h->paragraph, GLAYINLINE_UNBOUNDED, &h->layout, &ie)) != GLAYINLINE_OK) {
      return glay__inline_to_glay(lr, &ie, error);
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
        const double size = ib.size * (font->ascent + font->descent) * ib.size / (over_part + under_part);
        ib.baseline += glay__inline_line_side(font, size, grid, start_over) - glay__inline_line_side(font, ib.size, grid, start_over);
        ib.size = size;
      }
      glay__inline_paragraph_free(b->a, L->para);
      b->a->free_fn(b->a->ctx, L->para);
      L->para = NULL;
      glay__inline_holder_release(L->h);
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
    trimmed_start = trim_start; /* (the block's sides, whichever is the line's over) */
    trimmed_end = trim_end;
    break;
  }
  ib.baseline = L->baseline;
  if (!border_box && L->size > 0) {
    /* "Its content box is sized to fit both: The specified sink (i.e the space between the over alignment point and the under
       alignment point). The glyph outlines of all the glyphs it contains" (Sizing the Initial Letter Box), and so not its
       content area, whose ascent stands over the capitals of most faces. A side `text-box-trim` trimmed is where that put it. */
    double over = 0, under = 0, up, down, ink_up = 0, ink_down = 0;
    /* A letter sunk further than its size has the room of its sink: from the first line's point to the last's that it sinks to. */
    if ((r = letter_points(body, align, &fr, in.size < (double)in.sink ? (double)in.sink : in.size, &over, &under, error)) != GLAY_OK) {
      return r;
    }
    if (in.size >= (double)in.sink) {
      over -= (in.size - (double)in.sink) * pitch;
      under -= (in.size - (double)in.sink) * pitch;
    }
    up = ib.baseline - over;
    down = under - ib.baseline;
    letter_ink(L->para, h, 0, h->layout.line_count, &ink_up, &ink_down);
    /* "However, if its block-start padding and border are both zero, then its block-start content edge instead coincides with its
       over alignment point exactly, and any content overflowing above that point is ignored for the purpose of layout." (Where the line-over side is the
       block start: no edge there coincides with the over point elsewhere.) */
    exact = start_over && !trimmed_start && e->block_before == 0;
    L->ascent = trimmed_start ? L->ascent : exact || up > ink_up ? up : ink_up;
    L->descent = trimmed_end ? L->descent : down > ink_down ? down : ink_down;
  }
  L->text_width = glay__inline_vertical_flow(b->flow) ? h->layout.height : h->layout.width;
  /* Its margin box: its margins count in both axes here, as the exclusion's (7.5); a percentage is of the containing
     block's inline size. */
  if ((r = glay__read_padding_border(env->flow, e->style, b->flow, b->content_inline, &pad, &bor, clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(env->flow, e->style, b->flow, b->content_inline, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* Its box (Sizing the Initial Letter Box): "if the initial letter's preferred width/preferred height is definite, use
     that value (clamped as required by the min size and max size properties, and handling 'box-sizing' as required) for
     that dimension of the box. Otherwise it is considered to have an automatic size": what holds its glyphs'
     outlines (letter_bearings()), and its alignment points in the block axis (under `border-box`, the span from its over to its under alignment point). Its content
     is at its content box's start in both axes, so the glyphs stay where the alignment put them; under `border-box` its
     line-under border edge is its under alignment point (7.3) and stays there, and the content moves with the box's
     top. Its font size is the alignment's either way ("no layout is required in this calculation"). */
  {
    GLAY_Unit auto_inline, auto_block, pb_inline, pb_block, m_inline, m_block, used_inline, used_block;
    double above = L->ascent, below = L->descent;
    /* Its own line's edges: its start ones where they are drawn there, its end ones always (letter_lines()). */
    double bps = e->bps, ms = e->ms;
    for (int pass = 0; pass < 2; pass++) {
      if (h->layout.line_count > L->last_line) {
        letter_bearings(b, h, &h->layout.lines[L->last_line], &L->bearing_low, &L->bearing_high);
      }
      if (!glay_unit_from_measure(bps + L->text_width - L->bearing_low - L->bearing_high + e->bpe, &auto_inline, clamped) ||
          !glay_unit_from_measure(e->block_before + above + below + e->block_after, &auto_block, clamped) ||
          !glay_unit_from_measure(bps + e->bpe, &pb_inline, clamped) ||
          !glay_unit_from_measure(e->block_before + e->block_after, &pb_block, clamped) ||
          !glay_unit_from_measure(ms + e->me, &m_inline, clamped)) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
      }
      m_block = glay_unit_add(bs.value, be.value, clamped);
      if ((r = glay__letter_size(env->flow, e->style, b->flow, true, &b->letter_basis[0], m_inline, pb_inline, auto_inline,
               &used_inline, &L->auto_inline, clamped, error)) != GLAY_OK) {
        return r;
      }
      L->box_width = glay_unit_to_px(used_inline);
      if (!L->auto_inline) {
        L->bearing_low = L->bearing_high = 0; /* (its content begins at the content edge of a box of its own size) */
      }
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
    above = exact ? L->ascent : above;
    if (!glay_unit_from_measure(e->block_before + above + below + e->block_after, &auto_block, clamped)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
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
    L->start_edges = bps + ms;
  }
  L->top = L->box_top - glay_unit_to_px(bs.value);
  L->raised = in.size > (double)in.sink ? (in.size - (double)in.sink) * pitch : 0;
  L->bottom = L->box_top + L->box_height + glay_unit_to_px(be.value);
  memset(&L->wrap, 0, sizeof L->wrap);
  L->wrap.wrap = wrap;
  L->wrap.letter_baseline = ib.baseline;
  /* The exclusion is the margin box's, measured from the line's start: the glyphs' advance, and what the box adds to it before
     and after them, which their bearings are taken from. */
  L->wrap.margin_start = L->start_edges - (L->start_far ? L->bearing_high : L->bearing_low);
  L->wrap.margin_end = (L->start_on ? e->ms : 0) + L->box_width + e->me - L->wrap.margin_start - L->text_width;
  if (L->auto_inline && in.sink <= 1 && h->layout.line_count > L->last_line) {
    L->wrap.margin_end += letter_spacing_after(h, &h->layout.lines[L->last_line]);
  }
  L->wrap.adjust = wrap == GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH ? letter_wrap_adjust(env, e->style, L->box_width, clamped) : 0;
  /* `first`, and a length, which "behaves the same as first except that the adjustment to the first line is given
     explicitly": whether the first typographic character unit after the letter is a space separator, where both
     behave as `none` (layout-inline's exclusion reads it for both). */
  L->wrap.followed_by_space = letter_followed_by_space(b, e->first);
  {
    /* (Without its start edges on a line that is not the first of its own.) */
    GLAY_Unit none = glay_unit_zero(), inline_size, block_size;
    GLAY_ShapeBox of;
    memset(&of, 0, sizeof of);
    of.flow = *b->flow;
    of.margin_basis = b->content_inline;
    if (!glay_unit_from_measure(L->box_width, &inline_size, clamped) || !glay_unit_from_measure(L->box_height, &block_size, clamped)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
    }
    of.width = glay__inline_vertical_flow(b->flow) ? block_size : inline_size;
    of.height = glay__inline_vertical_flow(b->flow) ? inline_size : block_size;
    glay__physical_edges(b->flow, L->start_on ? ms.value : none, me.value, bs.value, be.value, of.margin);
    glay__physical_edges(b->flow, L->start_on ? pad.inline_start : none, pad.inline_end, pad.block_start, pad.block_end, of.padding);
    glay__physical_edges(b->flow, L->start_on ? bor.inline_start : none, bor.inline_end, bor.block_start, bor.block_end, of.border);
    if ((r = letter_shape(b, L, e->style, e->box, &of, NULL,
             glay_unit_add(glay_unit_add(L->start_on ? ms.value : none, me.value, clamped), inline_size, clamped), clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = letter_grid(b, e->style, L, clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((lr = glay__inline_letter_exclusion(L, 0, pitch, true, &w, &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  L->advance = w;
  return GLAY_OK;
}

GLAY_Result glay__inline_atomic_letter_make(Para * p, const GMARK_CSS_Computed_Style * cs, const GLAYINLINE_TextStyle * body,
    bool * clamped, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_InlineEnv * env = b->env;
  Letter * L = &b->letter;
  const GLAY_InlineAtom * at = &b->atoms[b->info[L->span].atom];
  const GMARK_CSS_Computed_Style * s = glay__inline_box_style(at->box);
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
  L->raised = in.size > (double)in.sink ? (in.size - (double)in.sink) * fr.pitch : 0;
  L->bottom = top + block + mbe;
  L->text_width = width;
  memset(&L->wrap, 0, sizeof L->wrap);
  L->wrap.wrap = wrap;
  L->wrap.letter_baseline = under;
  L->wrap.margin_start = ms;
  L->wrap.margin_end = me;
  L->wrap.adjust = wrap == GLAYINLINE_INITIAL_LETTER_WRAP_LENGTH ? letter_wrap_adjust(env, s, width, clamped) : 0;
  L->wrap.followed_by_space = letter_followed_by_space(b, L->span);
  letter_start(b, L, cs);
  if (b->pass == 0 &&
      (r = letter_shape(b, L, s, at->box, NULL, at,
           glay_unit_add(glay_unit_add(at->margin_inline_start, at->margin_inline_end, clamped),
               glay_fragment_size_in(at->fragment, b->flow).inline_size, clamped),
           clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((r = letter_grid(b, s, L, clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((lr = glay__inline_letter_exclusion(L, 0, fr.pitch, true, &w, &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  L->advance = w;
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
  lp->b.frag_dy = L->baseline - L->box_top - glay__inline_line_axis(lp->b.flow, ll);
  if ((r = glay__inline_boxes_on_line(&lp->b, &lv, 1, width, fb, error)) != GLAY_OK) {
    return r;
  }
  for (size_t k = 0; k < ll->run_count; k++) {
    if (lp->b.info[ll->runs[k].span].atom != SIZE_MAX &&
        (r = glay__inline_atom_on_line(&lp->b, h->spans, ll, &ll->runs[k], width, fb, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__inline_ruby_on_line(&lp->b, h, &lv, width, fb, error)) != GLAY_OK) {
    return r;
  }
  /* The letter's own box moves the whole letter, in its line. */
  return glay__inline_move_relative(&lp->b, b->elems[L->elem].box, fb, error);
}

/* How far past its object's edge its margin box begins, where the line starts at the far side of the axis: the object is only as
   wide as the first line keeps clear of the letter, which is at the line's start (under `grid`, letter_justify()). */
static double letter_past(const Letter * L) {
  return L->start_far && L->wrap.wrap != GLAYINLINE_INITIAL_LETTER_WRAP_GRID
             ? L->advance - (L->wrap.margin_start + L->text_width + L->wrap.margin_end)
             : 0;
}

GLAY_Result glay__inline_letter_on_line(Build * b, const GLAYINLINE_LineRun * run, size_t k, double content_px,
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
    /* Its start margin on the side its own direction names (CSS 2 §8.6), as it was read (glay__inline_enter()), where its start
       edges are on this line (letter_lines()). */
    left = run->pos + (glay__inline_box_far_start(e) ? e->me : (L->start_on ? e->ms : 0)) + letter_past(L);
    dx = (glay__inline_box_far_start(e) ? e->bpe : (L->start_on ? e->bps : 0)) - L->bearing_low;
  }
  else {
    double m[2] = {0, 0};
    if ((r = letter_line_box(b, e, k, &left, &width, &dx, m, b->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (k + 1 == L->mark_on) {
      /* The line a block overflow ellipsis goes on (glay__inline_letter_mark()): the letter's object there is this line's margin
         box, and layout-inline placed it, with the mark after it, as the line's content. */
      left = run->pos + m[0];
    }
  }
  if ((r = glay_fragment_builder_create(b->a, e->box, b->flow, &fb, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(width, &size.inline_size, b->clamped) || !glay_unit_from_measure(height, &size.block_size, b->clamped) ||
      !glay_unit_from_measure((glay__inline_far_start(b->flow) ? content_px - left - width : left) + (last ? letter_justify(b->flow, L) : 0),
          &at.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - line_pos, &at.block_offset, b->clamped)) {
    glay_fragment_builder_discard(fb);
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an initial letter at a position that is not a number", "layout-inline");
  }
  if ((r = glay_fragment_builder_set_size(fb, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if (!(ref = (LineRef *)b->a->calloc_fn(b->a->ctx, 1, sizeof *ref))) {
    glay_fragment_builder_discard(fb);
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding an initial letter", NULL);
  }
  ref->h = h;
  ref->line = li;
  if (li < h->layout.line_count) {
    /* Its baseline is where the alignment put it in its box, and its line begins inside its start edge. */
    const double baseline = h->layout.lines[li].baseline, across = L->baseline - L->box_top;
    const bool column = glay__inline_vertical_flow(b->flow), from_right = column && gmark_css_flow_block_side(b->flow, false) == GMARK_CSS_SIDE_RIGHT;
    ref->x = !column ? dx : (from_right ? height - across : across) - baseline;
    ref->y = column ? dx : across - baseline;
  }
  b->letter.placed = at;
  b->letter.placed_dx = dx;
  b->letter.placed_width = width;
  gcu_atomic_size_fetch_add(&h->refs, 1);
  glay__fragment_builder_attach(fb, ref, glay__inline_lineref_release);
  if (lp && li < h->layout.line_count && (r = letter_content(b, lp, h, li, dx, width, fb, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if ((r = glay__inline_used(b, e->box, fb, margin, error)) != GLAY_OK) {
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

GLAY_Result glay__inline_atomic_letter_on_line(Build * b, const GLAYINLINE_LineRun * run, double content_px,
    double first_top, double line_pos, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const Letter * L = &b->letter;
  const GLAY_InlineAtom * at = &b->atoms[b->info[run->span].atom];
  double left = run->pos + glay_unit_to_px(glay__inline_far_start(b->flow) ? at->margin_inline_end : at->margin_inline_start) + letter_past(L);
  double right = left + L->text_width;
  double top = first_top + L->baseline - L->ascent;
  GLAY_LogicalOffset where;
  if (!glay_unit_from_measure((glay__inline_far_start(b->flow) ? content_px - right : left) + letter_justify(b->flow, L),
          &where.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - line_pos, &where.block_offset, b->clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an initial letter at a position that is not a number", "layout-inline");
  }
  {
    GLAY_Result r = glay_fragment_builder_add_child(line_builder, (GLAY_Fragment *)glay__mutable(at->fragment), where, error);
    if (r == GLAY_OK) {
      glay__inline_atom_used(b, at, line_builder);
    }
    return r;
  }
}

bool glay__inline_letter_displaced(const Para * p) {
  return p->b.letter.on && p->h->mark_end > p->h->mark_start && p->h->mark_end <= p->b.info[p->b.elems[p->b.letter.elem].last].start;
}

/* Whether the content up to byte `end` is on the first line of `l`, laid out up to there. Where a forced break after it ends the
   paragraph and is on that line too (a block overflow ellipsis takes such breaks in), the empty line after the break follows. */
static bool on_one_line(const GLAYINLINE_Layout * l, size_t end) {
  return l->line_count && l->lines[0].end >= end &&
         (l->line_count == 1 || (l->line_count == 2 && l->lines[1].start == l->lines[0].end && l->lines[1].end == l->lines[1].start));
}

GLAY_Result glay__inline_letter_only_make(Para * p, double width, GLAY_Error * error) {
  Letter * L = &p->b.letter;
  const GLAY_Allocator * a = p->b.a;
  Holder * h = p->h;
  const Elem * e = &p->b.elems[L->elem];
  size_t start = p->b.info[e->last].start, end = p->b.info[e->last].end;
  /* Where not even the letter's last line fits beside a block overflow ellipsis, the ellipsis is before the letter and the only
     one on that line: the letter's other lines are without it. */
  size_t first = glay__inline_letter_displaced(p) ? h->mark_end : 0;
  double tallest = 0;
  L->from = start;
  for (int k = 0; k < 2; k++) {
    GLAYINLINE_FlowOptions fo;
    GLAYINLINE_Error ie;
    GLAYINLINE_Result lr;
    LetterRoom room;
    Holder * oh;
    if (k == 1 && start == first) {
      L->only[1] = L->only[0];
      gcu_atomic_size_fetch_add(&L->only[0]->refs, 1);
      break;
    }
    if (!(oh = glay__inline_holder_new(a))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's lines", NULL);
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
    oh->strut = h->strut; /* (the base's, which is held) */
    oh->base = h;
    gcu_atomic_size_fetch_add(&h->refs, 1);
    if (!(oh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count, sizeof *oh->spans))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's lines", NULL);
    }
    memcpy(oh->spans, h->spans, p->b.count * sizeof *oh->spans);
    memset(&fo, 0, sizeof fo);
    memset(&ie, 0, sizeof ie);
    room.left = 0;
    room.width = width > 0 ? width : 0;
    fo.boxes = letter_room_box;
    fo.ctx = &room;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    fo.start_byte = k == 0 ? first : start;
    fo.end_byte = end >= p->b.length ? 0 : end;
    if ((lr = glay__inline_lay_boxes(&p->b, h->paragraph, &fo, &oh->layout, &ie)) != GLAYINLINE_OK) {
      return glay__inline_to_glay(lr, &ie, error);
    }
    oh->laid_out = true;
    if (oh->layout.stopped_by_budget) {
      return glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
    }
    if (!on_one_line(&oh->layout, end)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline broke the line of an initial letter's line", "layout-inline");
    }
    {
      double t = glay__inline_line_thickness(p->b.flow, &oh->layout.lines[0]);
      tallest = t > tallest ? t : tallest;
    }
  }
  {
    double span = L->bottom - (L->top < 0 ? L->top : 0);
    GLAY_Unit grid;
    GLAY_Result r;
    L->step = span > tallest ? span : tallest;
    if ((r = glay__line_grid_spacing(p->b.env, p->b.root_box, L->step, &grid, p->b.clamped, error)) != GLAY_OK) {
      return r;
    }
    L->step = glay_unit_cmp(grid, glay_unit_zero()) > 0 ? glay_unit_to_px(grid) : L->step;
  }
  return GLAY_OK;
}

/* Line `k` of a multi-line initial letter's own paragraph `w` (Letter::wrap_para) laid out again from its start to byte
   `cut`, in the line box its lines are broken in (`left`, `room`), as one line: what a block overflow ellipsis leaves
   of it (glay__inline_letter_mark()). The holder shares `w`'s text, objects and span data, and holds `w`'s. */
static GLAY_Result letter_cut_hold(const GLAY_Allocator * a, Para * w, size_t k, size_t cut, double left, double room, Holder ** out,
    GLAY_Error * error) {
  Holder * h = w->h, * oh;
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  LetterRoom lroom;
  *out = NULL;
  if (!(oh = glay__inline_holder_new(a))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's line", NULL);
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
  oh->strut = h->strut; /* (the base's, which is held) */
  oh->base = h;
  gcu_atomic_size_fetch_add(&h->refs, 1);
  if (!(oh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, w->b.count, sizeof *oh->spans))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying out an initial letter's line", NULL);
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
  if ((lr = glay__inline_lay_boxes(&w->b, h->paragraph, &fo, &oh->layout, &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  oh->laid_out = true;
  if (oh->layout.stopped_by_budget) {
    return glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
  }
  if (!on_one_line(&oh->layout, fo.start_byte)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline broke what a block overflow ellipsis left of an initial letter's line",
        "layout-inline");
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_letter_mark(Relay * x, Para * o, Para * lp, bool twin, size_t j, bool * clamped, GLAY_Error * error) {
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
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A multi-line initial letter's lines were not laid out", NULL);
  }
  wl = &w->h->layout.lines[j];
  if ((r = glay__inline_ellipsis_text(x->env, glay__inline_box_style(x->box), o->po.white_space_collapse, o->h->strut->content_language, &text, &length, error)) !=
          GLAY_OK ||
      !text) {
    return r;
  }
  /* (Laid out in its line's direction, its bidi paragraph's.) */
  if ((r = glay__inline_mark_advance(a, o, L->only[j ? 1 : 0]->layout.lines[0].rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR, text, length, &advance, error)) !=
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
      if ((r = glay__inline_cut_at(w, j, advance + trail, &cut, error)) != GLAY_OK) {
        goto done;
      }
      if (cut <= wl->start || cut >= wl->end) {
        continue; /* (not one character fits: none of it stays; or its end, tried whole) */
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
      glay__inline_holder_release(probe);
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
    mark.style = glay__inline_box_style(x->box);
    mark.stable = true;
    mark.line_start = start;
    mark.in_first = twin;
    mark.letter_line = true;
    mark.letter_advance = ladv;
    memset(&o2, 0, sizeof o2);
    memset(&f2, 0, sizeof f2);
    memset(&pl, 0, sizeof pl);
    pl.room = room;
    if ((r = glay__inline_paragraphs_make(x->env, x->box, x->flow, x->content_inline, &x->content_inline, x->letter_basis, x->atoms, x->atom_count, 0,
             &pl, &mark, a, x->fl, &o2, &f2, &twin2, clamped, error)) != GLAY_OK) {
      glay__inline_paragraph_free(a, &o2);
      glay__inline_paragraph_free(a, &f2);
      goto done;
    }
    mp = twin2 ? &f2 : &o2;
    if (twin2 != twin || mp->b.letter.lines != L->lines || !mp->b.letter.wrap_para || mp->h->mark_start == mp->h->mark_end) {
      glay__inline_paragraph_free(a, &o2);
      glay__inline_paragraph_free(a, &f2);
      r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A paragraph made again with a block overflow ellipsis had another initial letter", NULL);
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
    lr = glay__inline_lay_boxes(&mp->b, mp->h->paragraph, &fo, &mp->h->layout, &ie);
    if (lr == GLAYINLINE_OK) {
      mp->h->laid_out = true;
    }
    if (lr != GLAYINLINE_OK || mp->h->layout.stopped_by_budget || !on_one_line(&mp->h->layout, mp->h->mark_end)) {
      r = lr != GLAYINLINE_OK                ? glay__inline_to_glay(lr, &ie, error)
          : mp->h->layout.stopped_by_budget ? glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline")
                                            : glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline broke the line a block overflow ellipsis goes on",
                                                  "layout-inline");
      glay__inline_paragraph_free(a, &o2);
      glay__inline_paragraph_free(a, &f2);
      goto done;
    }
    fits = mp->h->layout.lines[0].extent <= mp->h->layout.lines[0].box.width + GLAY_UNIT_LEAST_PX / 2;
    if (!fits && c < 2) {
      glay__inline_paragraph_free(a, &o2);
      glay__inline_paragraph_free(a, &f2);
      continue;
    }
    if (!(keep = (Para *)a->calloc_fn(a->ctx, 1, sizeof *keep))) {
      glay__inline_paragraph_free(a, &o2);
      glay__inline_paragraph_free(a, &f2);
      r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a block overflow ellipsis's line", NULL);
      goto done;
    }
    *keep = *mp;
    glay__inline_paragraph_free(a, twin2 ? &o2 : &f2);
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
  r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "No line was made for a block overflow ellipsis", NULL);
done:
  glay__inline_holder_release(probe);
  a->free_fn(a->ctx, text);
  return r;
}

GLAY_Result glay__inline_oof_in_letter(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, size_t * line,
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
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter's paragraph lost an out-of-flow box in it", NULL);
    }
    GLAYINLINE_FlowAnchor place;
    GLAYINLINE_Anchor found;
    size_t of;
    OofQuery q = {.places = &place, .found = &found, .of = &of};
    glay__inline_oof_query_add(&lp, &q, (size_t)(in - lp.b.oofs));
    if ((r = glay__inline_oof_query_ask(lp.h, &q, 0, 1, error)) != GLAY_OK) {
      return r;
    }
    if (!last && found.line + 1 >= L->lines) {
      continue;
    }
    size_t li = last ? L->last_line : found.line;
    if (li >= lp.h->layout.line_count) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter has no line for an out-of-flow box in it", NULL);
    }
    const GLAYINLINE_Line * l = &lp.h->layout.lines[li];
    double width = L->placed_width, dx = L->placed_dx;
    double position = glay__inline_far_start(flow) ? width - found.position : found.position;
    double frag_dy = L->baseline - L->box_top - glay__inline_line_axis(flow, l);
    GLAY_Unit wide, high, down;
    OofPlace pl;
    memset(&pl, 0, sizeof pl);
    *line = last ? L->lines - 1 : found.line;
    if (!glay_unit_from_measure(width, &wide, clamped) || !glay_unit_from_measure(glay__inline_line_thickness(flow, l), &high, clamped) ||
        !glay_unit_from_measure(frag_dy, &down, clamped)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
    }
    if ((r = glay__inline_oof_in_annotation(&lp, in, flow, width, &pl, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (pl.in_annotation) {
      GLAY_Unit shift;
      if (!glay_unit_from_measure(glay__inline_far_start(flow) ? -dx : dx, &shift, clamped)) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter's line as not a number", "layout-inline");
      }
      *rect = pl.rect;
      rect->offset.inline_offset = glay_unit_add(rect->offset.inline_offset, shift, clamped);
    }
    else {
      *rect = glay__inline_oof_rect(in, glay__inline_far_start(flow) ? position - dx : position + dx, wide, high,
          glay__inline_oof_preceded(&lp, l, flow, width, in, position, glay__inline_line_content(&lp, l)), clamped);
    }
    rect->offset.inline_offset = glay_unit_add(rect->offset.inline_offset, L->placed.inline_offset, clamped);
    rect->offset.block_offset = glay_unit_add(glay_unit_add(rect->offset.block_offset, down, clamped),
        L->placed.block_offset, clamped);
    return GLAY_OK;
  }
  return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter has no line for an out-of-flow box in it", NULL);
}

/* Send the out-of-flow boxes that stand on line box `k` of a multi-line initial letter's lines before its last, the
   latest of `builder`'s children, `line` and `height` tall: those in the letter there, and on the first those before the
   letter. */
static GLAY_Result oofs_on_letter_line(const Para * p, Emit * em, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    size_t k, const GLAYINLINE_Line * line, GLAY_Unit height, GLAY_FragmentBuilder * builder, bool * clamped,
    GLAY_Error * error) {
  const Letter * L = &p->b.letter;
  double width = glay_unit_to_px(content_inline);
  size_t content, next = 0;
  OofQuery q;
  GLAY_Result r;
  if (!em->oofs || !p->b.oof_count) {
    return GLAY_OK;
  }
  if ((r = glay__inline_oofs_claims(p, em, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__inline_oof_query_make(p, &q, error)) != GLAY_OK) {
    goto done;
  }
  /* The first line is its own paragraph's one: the block container's from its start to the letter's end. */
  for (size_t i = 0; k == 0 && i < p->b.oof_count; i++) {
    const OofAnchor * an = &p->b.oofs[i];
    if (!em->oof_claimed[i] && !(em->own_floats && glay__box_floats(an->box)) && !an->letter &&
        glay__box_tree_order(an->box, p->b.elems[L->elem].box) < 0) {
      glay__inline_oof_query_add(p, &q, i);
    }
  }
  if (q.count && (r = glay__inline_oof_query_ask(L->only[0], &q, 0, q.count, error)) != GLAY_OK) {
    goto done;
  }
  content = glay__inline_line_content(p, line);
  for (size_t i = 0; i < p->b.oof_count; i++) {
    const OofAnchor * an = &p->b.oofs[i];
    GLAY_LogicalRect rect;
    if (em->oof_claimed[i] || (em->own_floats && glay__box_floats(an->box))) {
      continue;
    }
    if (an->letter) {
      size_t on;
      if ((r = glay__inline_oof_in_letter(p, an, flow, &on, &rect, clamped, error)) != GLAY_OK) {
        goto done;
      }
      if (on != k) {
        continue;
      }
    }
    else if (next < q.count && q.of[next] == i) {
      const GLAYINLINE_Anchor * found = &q.found[next++];
      double pos = glay__inline_far_start(flow) ? width - found->position : found->position;
      rect = glay__inline_oof_rect(an, pos, content_inline, height, glay__inline_oof_preceded(p, line, flow, width, an, pos, content), clamped);
    }
    else {
      continue;
    }
    if ((r = glay__inline_oof_send(p, em, an, flow, glay__fragment_builder_child_count(builder) - 1, 0, rect, clamped,
             error)) != GLAY_OK) {
      goto done;
    }
    em->oof_claimed[i] = true;
  }
done:
  glay__inline_oof_query_free(p, &q);
  return r;
}

GLAY_Result glay__inline_emit_letter_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out, bool * clamped,
    GLAY_Error * error) {
  Letter * L = &p->b.letter;
  double width = glay_unit_to_px(content_inline);
  GLAY_Result r = GLAY_OK;
  const Holder * memo_of = NULL; /* glay__inline_export_axis()'s */
  double memo = 0;
  if (!L->only[0] || !L->only[1] || !L->wrap_para) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A multi-line initial letter's lines were not laid out", NULL);
  }
  for (size_t k = 0; k + 1 < L->lines; k++) {
    /* The line a block overflow ellipsis goes on is its own paragraph's, the mark in (glay__inline_letter_mark()). */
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
    if (!glay_unit_from_measure(glay__inline_line_thickness(flow, l), &height, clamped) ||
        !glay_unit_from_measure(glay__inline_line_thickness(flow, pre_l), &height_pre, clamped) ||
        !glay_unit_from_measure(L->step - glay__inline_line_thickness(flow, l), &gap, clamped)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline");
    }
    if (em->clamping) {
      bool was = em->count.found;
      if (glay__inline_clamp_meet(&em->count) == CLAMP_FOUND && !was) {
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
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    ref->h = lh;
    ref->line = 0;
    gcu_atomic_size_fetch_add(&lh->refs, 1);
    glay__fragment_builder_attach(lb, ref, glay__inline_lineref_release);
    ls.inline_size = content_inline;
    ls.block_size = height;
    if ((r = glay_fragment_builder_set_size(lb, ls, error)) != GLAY_OK) {
      glay_fragment_builder_discard(lb);
      return r;
    }
    r = glay__inline_boxes_on_line(&kp->b, &v, 0, width, lb, error);
    for (size_t j = 0; j < l->run_count && r == GLAY_OK; j++) {
      if (kp->b.info[l->runs[j].span].initial) {
        double pos = glay__inline_line_block_pos(flow, &lh->layout, l);
        r = glay__inline_letter_on_line(&kp->b, &l->runs[j], k, width, pos, pos, lb, error);
      }
      else if (kp->b.info[l->runs[j].span].atom != SIZE_MAX) {
        r = glay__inline_atom_on_line(&kp->b, lh->spans, l, &l->runs[j], width, lb, error);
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
      if ((r = glay__inline_move_relative(&kp->b, kp->b.env->inset_owner, lb, error)) == GLAY_OK &&
          (r = glay__inline_move_runs(&kp->b, kp->b.env->inset_owner, ref, error)) == GLAY_OK) {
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
      if ((r = glay__inline_export_axis(a, flow, lh, l, &memo_of, &memo, &axis, error)) != GLAY_OK) {
        return r;
      }
      if (!glay_unit_from_measure(axis, &base, clamped)) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a baseline that is not a number", "layout-inline");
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

GLAY_Result glay__inline_check_atomic_letter(GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_InlineRefuseFn refuse, void * user,
    bool * built, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * s = glay__inline_box_style(box);
  const GLAY_Box * owner = glay_box_parent(box);
  Initial in;
  GLAYINLINE_InitialLetterAlign align;
  GLAYINLINE_InitialLetterWrap wrap;
  bool border_box = false;
  Verdict v[4];
  GLAY_Result r;
  *built = false;
  while (owner && glay_box_mode(owner) == &env->inline_mode) {
    owner = glay_box_parent(owner);
  }
  if (!s || !owner || !glay__inline_box_style(owner)) {
    return GLAY_OK;
  }
  v[0] = read_initial(env, s, &in);
  v[1] = read_letter_align(env, s, &align, &border_box);
  v[2] = read_letter_wrap(env, s, &wrap);
  v[3] = in.size > 0 ? read_letter_shape(env, s, wrap) : glay__inline_ok_verdict();
  for (int i = 0; i < 4; i++) {
    if ((r = glay__inline_deliver(v[i], refuse, user, error)) != GLAY_OK) {
      return r;
    }
  }
  if (in.size == 0 || v[0].feature || v[0].internal || v[1].feature || v[1].internal || v[2].feature || v[2].internal || v[3].feature) {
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
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic initial letter is in no block container", NULL);
  }
  /* Its root inline box on the first line: the first line's paragraph's (glay__inline_paragraph_make(), set_in()), which the letter
     is on. */
  glay__inline_first_line_of(env, owner, &fl);
  if (fl.style) {
    line = glay__box_line_style(owner);
  }
  ls = (const GMARK_CSS_Computed_Style *)(line ? line : glay_box_style(owner));
  glay__inline_read_size(env, ls, &root_size, clamped);
  if ((r = glay__inline_text_style(env, ls, &body, clamped, error)) != GLAY_OK ||
      (r = letter_frame(env, owner, ls, &body, glay__inline_box_style(box), root_size, &fr, clamped, error)) != GLAY_OK) {
    return r;
  }
  read_initial(env, glay__inline_box_style(box), &in);
  if ((r = initial_limit(&in, error)) != GLAY_OK) {
    return r;
  }
  read_letter_align(env, glay__inline_box_style(box), &align, &border_box);
  /* "its block size is determined as for an inline initial letter with border-box alignment" (Sizing the Initial Letter
     Box): its border box spans the body's over point on the first line to its under point on line `size`, for its
     alignment (letter_points()). */
  if ((r = letter_points(&body, align, &fr, in.size, &over, &under, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(under - over, &border_block->value, clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "An atomic initial letter's block size is not a number", NULL);
  }
  border_block->kind = GLAY_SIZE_DEFINITE;
  return GLAY_OK;
}
