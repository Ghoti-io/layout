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
 * The boxes of ::first-letter (CSS Pseudo-Elements 4, 2.3; design.md §12): the letter is found in the texts the walk of
 * the styled tree meets, and set aside while the walk is in content it cannot be in.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/run.h>

#include <ghoti.io/unicode/break.h>
#include <ghoti.io/unicode/char.h>
#include <ghoti.io/unicode/enums.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

void glay__gen_fl_cancel(GLAY_Context * c) {
  gmark_css_computed_free(c->fl_style);
  c->fl_style = NULL;
  c->fl_origin = NULL;
  c->fl_moved = false;
  c->fl_punct = NULL;
}

GLAY_Result glay__gen_fl_suspend(GLAY_Context * c, FlState ** out, GLAY_Error * error) {
  FlState * s;
  *out = NULL;
  if (!c->fl_style && !c->fl_punct) {
    return GLAY_OK;
  }
  if (!(s = (FlState *)c->a->malloc_fn(c->a->ctx, sizeof *s))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ::first-letter", NULL);
  }
  s->style = c->fl_style;
  s->origin = c->fl_origin;
  s->version = c->fl_version;
  s->node = c->fl_node;
  s->pseudo = c->fl_pseudo;
  s->frame = c->fl_frame;
  s->moved = c->fl_moved;
  s->punct = c->fl_punct;
  s->punct_skip = c->fl_punct_skip;
  s->punct_place = c->fl_punct_place;
  c->fl_style = NULL;
  c->fl_origin = NULL;
  c->fl_moved = false;
  c->fl_punct = NULL;
  *out = s;
  return GLAY_OK;
}

void glay__gen_fl_resume(GLAY_Context * c, FlState * s) {
  if (!s) {
    return;
  }
  glay__gen_fl_cancel(c);
  c->fl_style = s->style;
  c->fl_origin = s->origin;
  c->fl_version = s->version;
  c->fl_node = s->node;
  c->fl_pseudo = s->pseudo;
  c->fl_frame = s->frame;
  c->fl_moved = s->moved;
  c->fl_punct = s->punct;
  c->fl_punct_skip = s->punct_skip;
  c->fl_punct_place = s->punct_place;
  c->a->free_fn(c->a->ctx, s);
}

/* The typographic character unit (CSS Text 3, 1.4: a grapheme cluster) at byte `at` of `s`: where it ends, with its
   first code point, which classes it, in `*cp`; 0 for ill-formed UTF-8. */
static size_t letter_unit(const char * s, size_t len, size_t at, uint32_t * cp) {
  bool valid = true;
  size_t end = at + guni_utf8_decode(s + at, len - at, cp, &valid);
  while (valid && end < len && !guni_break_at(NULL, s, len, end)) {
    uint32_t more;
    end += guni_utf8_decode(s + end, len - end, &more, &valid);
  }
  return valid ? end : 0;
}

/* A typographic space of the first-letter pattern: Zs, but not U+3000 IDEOGRAPHIC SPACE (CSS Pseudo 4, 3.1). */
static bool typographic_space(uint32_t cp) {
  return cp != 0x3000 && (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)) != 0;
}

/* The punctuation that goes on after a first letter, from byte `at` of `s`: punctuation other than opening punctuation
   and dashes, with the typographic spaces between, but no word separator (CSS Pseudo 4, 3.1; of CSS Text 3's word
   separators the spaces are U+0020 and U+00A0, the others being punctuation). Where the first-letter text then ends,
   `at` for none. */
static size_t letter_following(const char * s, size_t len, size_t at) {
  size_t end = at;
  while (at < len) {
    uint32_t cp;
    size_t next = letter_unit(s, len, at, &cp);
    uint32_t mask = next ? guni_general_category_mask(cp) : 0;
    if ((mask & GUNI_GC_MASK_P) &&
        !(mask & (GUNI_GC_MASK(GUNI_GC_OPEN_PUNCTUATION) | GUNI_GC_MASK(GUNI_GC_DASH_PUNCTUATION)))) {
      end = next;
    }
    else if (!next || !typographic_space(cp) || cp == 0x20 || cp == 0xA0) {
      break;
    }
    at = next;
  }
  return end;
}

/* What `s` begins with, for a ::first-letter (CSS Pseudo 4, 3.1). */
typedef enum FirstText {
  FIRST_BLANK,  /* white space alone, which the letter may come after */
  FIRST_PUNCT,  /* punctuation to its end, which a letter in the text after may follow */
  FIRST_LETTER, /* the first-letter text, from `*start` to `*end` */
  FIRST_NONE    /* something else: no first-letter text */
} FirstText;

/* The first-letter text of `s` in `style`: (Zs|P)* (L|N|S) ((Zs|P−(Ps|Pd))* (P−(Ps|Pd)))?, over typographic
   character units, Zs without U+3000 and, after the letter, without the word separators. The pattern's own spaces before
   the letter follow punctuation; those before any are taken in as both pinned browsers take them (csswg-drafts 9413),
   preserved tabs too, but for the white space that collapses away at the line's start. `punct`: punctuation before `s` waits for its
   letter; else what is before the first-letter text, which begins at `*start`, is passed over. White space that
   collapses is a space there; a preserved tab after punctuation or a preserved segment break is not, and a break before the
   letter ends the first line without one.
   `dutch`: the content language is Dutch, whose initial "ij" is one letter (CSS Pseudo 4, 3.1). */
static FirstText letter_match(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const char * s, size_t len,
    bool punct, bool dutch, size_t * start, size_t * end) {
  size_t at = 0, next = 0;
  uint32_t cp = 0;
  *start = *end = 0;
  while (!punct && at < len) {
    bool control, collapses;
    next = letter_unit(s, len, at, &cp);
    cp = cp == '\r' ? ' ' : cp; /* (glay__inline_text_copy()) */
    control = cp == '\t' || cp == '\n' || cp == '\f';
    if (!next || !(control || (guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)))) {
      break;
    }
    collapses = (control || cp == ' ') && glay__inline_collapsible(&c->inl, style, s + at, 1);
    if (cp == '\n' && !collapses) {
      return FIRST_NONE;
    }
    /* The text begins again after what is no space of it, and after collapsible space that nothing of it is before. */
    if (cp == 0x3000 || (control && cp != '\t' && !collapses) || (collapses && *start == at)) {
      *start = next;
    }
    at = next;
  }
  for (;;) {
    uint32_t mask;
    if (at >= len) {
      return punct ? FIRST_PUNCT : FIRST_BLANK;
    }
    if (!(next = letter_unit(s, len, at, &cp))) {
      return FIRST_NONE;
    }
    cp = cp == '\r' ? ' ' : cp;
    mask = guni_general_category_mask(cp);
    if (mask & GUNI_GC_MASK_P) {
      punct = true;
    }
    else if (mask & (GUNI_GC_MASK_L | GUNI_GC_MASK_N | GUNI_GC_MASK_S)) {
      break;
    }
    else if (!punct || !(typographic_space(cp) || ((cp == '\t' || cp == '\n' || cp == '\f') &&
                                                      glay__inline_collapsible(&c->inl, style, s + at, 1)))) {
      return FIRST_NONE;
    }
    at = next;
  }
  at = next;
  /* "IJ" and "ij", and with the acute accent that stresses it, "Íj́" and "íj́". */
  if (dutch && at < len && (cp == 'i' || cp == 'I' || cp == 0xED || cp == 0xCD)) {
    uint32_t j = 0;
    next = letter_unit(s, len, at, &j);
    if (next && j == (cp == 'i' || cp == 0xED ? (uint32_t)'j' : (uint32_t)'J')) {
      at = next;
    }
  }
  *end = letter_following(s, len, at);
  return FIRST_LETTER;
}

static bool in_dutch(const GLAY_Context * c, GLAY_Node n) {
  GLAY_Lang l = glay__gen_node_lang(c, n);
  return l.tag && l.length >= 2 && (l.tag[0] == 'n' || l.tag[0] == 'N') && (l.tag[1] == 'l' || l.tag[1] == 'L') &&
         (l.length == 2 || l.tag[2] == '-');
}

/* Whether the content language of the block container whose ::first-letter waits is Dutch. */
static bool letter_dutch(const GLAY_Context * c) {
  return in_dutch(c, c->fl_node);
}

bool glay__gen_first_letter_in(GLAY_Context * c, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s, size_t length, size_t * start, size_t * end) {
  return letter_match(c, style, s, length, false, in_dutch(c, n), start, end) == FIRST_LETTER;
}

/* The pending ::first-letter's box where it floats (CSS 2 §5.12.2: "similar to an inline-level element if its 'float'
   property is 'none', otherwise it is similar to a floated element"): a float as any other pseudo-element's is, a block container of the
   letter. `made` holds nothing where the box is refused. */
static GLAY_Result letter_float(GLAY_Context * c, const Place * place, Made * made, bool * ok, GLAY_Error * error) {
  GMARK_CSS_Flow flow = gmark_css_computed_flow(place->container);
  GLAY_Result r = glay__gen_float(c, c->fl_node, c->fl_pseudo, c->fl_style, c->fl_version, &flow, place, made, error);
  *ok = false;
  if (r == GLAY_OK && made->makes_box) {
    GMARK_CSS_Flow own = gmark_css_computed_flow(made->style);
    r = glay__gen_container_check(c, c->fl_node, c->fl_pseudo, made->style, &own, ok, error);
  }
  if (r != GLAY_OK || !*ok) {
    gmark_css_computed_free(made->style);
    memset(made, 0, sizeof *made);
  }
  return r;
}

/* The pending ::first-letter's box, before it is made around text of `style` in `place`: made from that style when it is
   not its element's (CSS Pseudo 4, 3.1: "even if that text is in a descendant", it inherits from the box it is in), and
   checked as an inline box of its style is, or as the float it is (`*made`, letter_float()). `*ok` false: it is not made
   (refused), and the pending ::first-letter is dropped: its text is then ordinary text. */
static GLAY_Result letter_ready(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const Place * place, Made * made, bool * ok,
    GLAY_Error * error) {
  GLAY_Node node = c->fl_node;
  InlineRefusal ir;
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS];
  GLAY_Result r;
  *ok = false;
  memset(made, 0, sizeof *made);
  if (style != c->fl_origin) {
    /* Inside an inline box (or a block box it was looked for in): the letter's box wraps it there and inherits from that
       box, not from its element. */
    if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS)) {
      GMARK_CSS_Computed_Style * in = NULL;
      if ((r = glay__gen_parented_style(c, node, c->fl_pseudo, style, NULL, &in, error)) != GLAY_OK) {
        return r;
      }
      gmark_css_computed_free(c->fl_style);
      c->fl_style = in;
    }
    else if (glay__inline_first_line_props(&c->inl, style, c->fl_origin, ids) > 0 &&
             (r = glay__gen_refuse(c, node, c->fl_pseudo,
                  "::first-letter inside a box whose font or line height is not its element's (the styled tree has no "
                  "style_with_parents to inherit from that box)",
                  "-", error)) != GLAY_OK) {
      return r;
    }
  }
  /* An initial letter does not float: `initial-letter` other than `normal` leaves the `float` of a ::first-letter without
     effect (csswg-drafts issue 8842, resolved). Chromium floats it all the same. */
  if (!glay__is_keyword(gmark_css_computed_root(c->fl_style, c->inl.p.float_), "none") &&
      glay__is_keyword(gmark_css_computed_root(c->fl_style, c->inl.p.initial_letter), "normal")) {
    if ((r = letter_float(c, place, made, ok, error)) != GLAY_OK || !*ok) {
      glay__gen_fl_cancel(c);
    }
    return r;
  }
  /* The box, checked as an inline box of its style is. */
  ir.c = c;
  ir.node = node;
  ir.pseudo = c->fl_pseudo;
  if ((r = glay__gen_inline_element(c, node, c->fl_pseudo, c->fl_style, NULL, place, ok, error)) != GLAY_OK) {
    return r;
  }
  if (!*ok) {
    glay__gen_fl_cancel(c);
    return GLAY_OK;
  }
  *ok = false;
  if ((r = glay__inline_check_initial_letter(&c->inl, c->fl_style, glay__gen_inline_refuse, &ir, error)) != GLAY_OK) {
    return r;
  }
  made->makes_box = true;
  made->mode = &c->inl.inline_mode;
  made->style = c->fl_style;
  made->version = c->fl_version;
  c->fl_style = NULL;
  *ok = true;
  return GLAY_OK;
}

/* The pending ::first-letter's box `made` (letter_ready(), whose reference to the style it takes), holding the `k` bytes of
   `text`, as the last child of `parent` (`*out`). The pending ::first-letter is then done. */
static GLAY_Result letter_build(GLAY_Context * c, GLAY_Box * parent, Made * made, const char * text, size_t k,
    GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * box = NULL;
  GLAY_Node node = c->fl_node;
  GLAY_Pseudo pseudo = c->fl_pseudo;
  GLAY_Result r = glay__gen_append(c, parent, node, pseudo, made, &box, error);
  if (r != GLAY_OK) {
    glay__gen_fl_cancel(c);
    return r;
  }
  *out = box;
  if (made->oof) {
    /* A float is a block container: the letter is a text run in it. */
    if ((r = glay__gen_append_sharing(c, box, node, pseudo, &c->inl.text_mode, (const GMARK_CSS_Computed_Style *)glay_box_style(box),
             glay_box_style_version(box), 0, &box, error)) != GLAY_OK) {
      glay__gen_fl_cancel(c);
      return r;
    }
  }
  glay__gen_fl_cancel(c);
  if ((r = glay__box_set_text(box, text, k, error)) != GLAY_OK) {
    return r;
  }
  glay__gen_text_source(c, box, text, k);
  return GLAY_OK;
}

/* The punctuation waiting in text run `c->fl_punct` has a letter after it, in text `s` of `len` bytes (in `style`) of
   frame `fi`. The first-letter text runs across text nodes. Across elements "the user agent may create the
   ::first-letter pseudo-element ... from one of the elements, or all elements, or simply not create the
   pseudo-element(s)" (CSS Pseudo 4, 3.3); it is made from the first text node, the punctuation's, as both pinned browsers
   make it, in one element too, and the letter stays outside it. The box goes after what is before the punctuation, which
   stays in the run, and this text is a text run after it: `at`, when the text is already one (generated content's,
   glay__gen_first_letter_run()), keeps it. */
static GLAY_Result letter_from_punctuation(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    const char * s, size_t len, uint64_t version, GLAY_Box * at, GLAY_Error * error) {
  GLAY_Box * run = c->fl_punct, * box = NULL;
  Place place = c->fl_punct_place;
  size_t skip = c->fl_punct_skip, n0 = 0, from = 0;
  const char * t = glay_box_text(run, &n0);
  const void * node = NULL;
  char * buf;
  bool ok = false;
  Made made;
  GLAY_Result r;
  c->fl_punct = NULL;
  if (!t || skip >= n0) {
    glay__gen_fl_cancel(c);
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A text run waiting to begin a first letter lost its text", NULL);
  }
  if (!(buf = (char *)c->a->malloc_fn(c->a->ctx, n0 - skip))) {
    glay__gen_fl_cancel(c);
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a first letter", NULL);
  }
  memcpy(buf, t + skip, n0 - skip);
  r = letter_ready(c, (const GMARK_CSS_Computed_Style *)glay_box_style(run), &place, &made, &ok, error);
  if (r == GLAY_OK && ok && (r = glay__box_set_text(run, t, skip, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
  }
  if (r == GLAY_OK && ok && (r = letter_build(c, glay_box_parent(run), &made, buf, n0 - skip, &box, error)) == GLAY_OK) {
    glay__box_move_after(box, run);
    /* It is where it was in its node's data (nothing for generated content's). */
    if (glay_box_text_source(run, &node, &from)) {
      while (glay_box_first_child(box)) {
        box = glay_box_first_child(box);
      }
      glay__box_set_text_source(box, node, from + skip);
    }
  }
  c->a->free_fn(c->a->ctx, buf);
  if (r != GLAY_OK || at) {
    return r; /* (generated content's text stays in its run) */
  }
  return glay__gen_text_append(c, fi, n, style, s, len, version, error);
}

/* Text node `n` of frame `fi` holds the first letter its block's pending ::first-letter takes (CSS Pseudo 4, 3.1): an
   inline box of the ::first-letter's style holding the letter, with the punctuation before and after it, as the first
   child of the box the text goes into, and the rest of the text after it; white space before it is text before it.
   Punctuation after it in another text node stays out of it, and punctuation before it in another one takes it (where the
   first-letter text is in more than one element, 3.3 lets it be made "from one of the elements", and both pinned browsers
   do the same with the text nodes of one: made from the first, letter_from_punctuation()). With no letter after, that punctuation is no first-letter text: "If no qualifying text
   exists, then there is no first-letter text" (3.2).
   `run`, when given, is the text run that already holds the text (generated content's, glay__gen_first_letter_run()), in `*at`:
   it keeps the text before the letter, and the rest goes to a run after the letter's box. */
static GLAY_Result first_letter_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, const Place * at, GLAY_Error * error);

GLAY_Result glay__gen_first_letter(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Error * error) {
  return first_letter_in(c, fi, n, style, s, len, version, NULL, NULL, error);
}

/* All of the text as it is: a text run of frame `fi`, or the run that already holds it. */
static GLAY_Result letter_none(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, GLAY_Error * error) {
  return run ? GLAY_OK : glay__gen_text_append(c, fi, n, style, s, len, version, error);
}

static GLAY_Result first_letter_in(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, uint64_t version, GLAY_Box * run, const Place * at, GLAY_Error * error) {
  GLAY_Box * parent = NULL, * box = NULL, * rest = NULL;
  Place place;
  size_t skip = 0, k = 0, from = 0, end = 0;
  bool ok = false;
  FirstText kind;
  Made made;
  GLAY_Result r;
  while (skip < len && (s[skip] == ' ' || s[skip] == '\t' || s[skip] == '\n' || s[skip] == '\r' || s[skip] == '\f')) {
    skip++;
  }
  /* White space before the letter stays text before it, on its line (where white space that collapses is collapsed
     away at the line's start): the first-letter text is the first text of the pattern "if it is not preceded by any
     other in-flow content (such as images or inline tables)" (CSS Pseudo 4, 3.2), and white space is not other content
     but the start of the same text, as both pinned browsers have it. A preserved segment break in it ends the first
     formatted line before the letter, and a first line with no letter has no first-letter text (3.2's note on an
     empty first line). */
  for (size_t i = 0; i < skip; i++) {
    if (s[i] == '\n' && !glay__inline_collapsible(&c->inl, style, "\n", 1)) {
      glay__gen_fl_cancel(c);
      return letter_none(c, fi, n, style, s, len, version, run, error);
    }
  }
  if (skip == len) {
    /* White space alone (some of it preserved, or the caller would not have asked): the letter may be in the text
       after it, which is still looked in. */
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  kind = letter_match(c, style, s, len, c->fl_punct != NULL, letter_dutch(c), &from, &end);
  if (c->fl_punct) {
    /* Punctuation waits in another text run before this text: a letter here (after more punctuation or none) makes the
       ::first-letter around that punctuation, and this text stays out of it; more punctuation keeps it waiting; anything
       else means there is no first letter. */
    if (kind == FIRST_LETTER) {
      return letter_from_punctuation(c, fi, n, style, s, len, version, run, error);
    }
    if (kind == FIRST_NONE) {
      glay__gen_fl_cancel(c);
    }
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (kind == FIRST_BLANK) {
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (kind == FIRST_NONE) {
    glay__gen_fl_cancel(c);
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  skip = from;
  k = end - from;
  if (kind == FIRST_PUNCT) {
    /* Punctuation alone may begin a first letter whose letter is in another box: it waits for the text after it. */
    if (run) {
      box = run;
    }
    else if ((r = glay__gen_text_run(c, fi, n, style, s, len, version, &box, error)) != GLAY_OK) {
      return r;
    }
    c->fl_punct = box;
    c->fl_punct_skip = skip;
    c->fl_punct_place = run ? *at : glay__gen_place_of(c, fi);
    return GLAY_OK;
  }
  place = run ? *at : glay__gen_place_of(c, fi);
  if ((r = letter_ready(c, style, &place, &made, &ok, error)) != GLAY_OK) {
    return r;
  }
  if (!ok) {
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (run) {
    /* The box, then the rest, after the run, which keeps the white space before the letter (its own text, `s`, read
       to the end before it is cut). */
    parent = glay_box_parent(run);
    if ((r = letter_build(c, parent, &made, s + skip, k, &box, error)) != GLAY_OK) {
      return r;
    }
    glay__box_move_after(box, run);
    if (skip + k < len) {
      if ((r = glay__gen_append_sharing(c, parent, glay_box_node(run), glay_box_pseudo(run), &c->inl.text_mode, style,
               glay_box_style_version(run), 0, &rest, error)) != GLAY_OK ||
          (r = glay__box_set_text(rest, s + skip + k, len - skip - k, error)) != GLAY_OK) {
        return r;
      }
      glay__box_move_after(rest, box);
    }
    return glay__box_set_text(run, s, skip, error);
  }
  if (skip && (r = glay__gen_text_append(c, fi, n, style, s, skip, version, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    glay__gen_fl_cancel(c);
    return r;
  }
  if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
    gmark_css_computed_free(made.style);
    glay__gen_fl_cancel(c);
    return r;
  }
  if ((r = letter_build(c, parent, &made, s + skip, k, &box, error)) != GLAY_OK) {
    return r;
  }
  return skip + k < len ? glay__gen_text_append(c, fi, n, style, s + skip + k, len - skip - k, version, error) : GLAY_OK;
}

GLAY_Result glay__gen_first_letter_run(GLAY_Context * c, GLAY_Box * run, const Place * at, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(run);
  size_t len = 0;
  const char * s = glay_box_text(run, &len);
  if (!s || !len || glay__inline_collapsible(&c->inl, style, s, len)) {
    return GLAY_OK;
  }
  return first_letter_in(c, 0, glay_box_node(run), style, s, len, 0, run, at, error);
}
