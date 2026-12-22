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
  c->fl_more = NULL;
  while (c->fl_nest_count) {
    gmark_css_computed_free(c->fl_nest[--c->fl_nest_count].style);
  }
}

GLAY_Result glay__gen_fl_suspend(GLAY_Context * c, FlState ** out, GLAY_Error * error) {
  FlState * s;
  *out = NULL;
  if (!c->fl_style && !c->fl_punct && !c->fl_more) {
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
  s->nest = c->fl_nest;
  s->nest_count = c->fl_nest_count;
  s->nest_cap = c->fl_nest_cap;
  s->punct = c->fl_punct;
  s->punct_skip = c->fl_punct_skip;
  s->punct_place = c->fl_punct_place;
  s->more = c->fl_more;
  s->more_outer = c->fl_more_outer;
  s->more_style = c->fl_more_style;
  c->fl_style = NULL;
  c->fl_origin = NULL;
  c->fl_moved = false;
  c->fl_nest = NULL;
  c->fl_nest_count = c->fl_nest_cap = 0;
  c->fl_punct = NULL;
  c->fl_more = NULL;
  *out = s;
  return GLAY_OK;
}

void glay__gen_fl_resume(GLAY_Context * c, FlState * s) {
  if (!s) {
    return;
  }
  glay__gen_fl_cancel(c);
  c->a->free_fn(c->a->ctx, c->fl_nest);
  c->fl_style = s->style;
  c->fl_origin = s->origin;
  c->fl_version = s->version;
  c->fl_node = s->node;
  c->fl_pseudo = s->pseudo;
  c->fl_frame = s->frame;
  c->fl_moved = s->moved;
  c->fl_nest = s->nest;
  c->fl_nest_count = s->nest_count;
  c->fl_nest_cap = s->nest_cap;
  c->fl_punct = s->punct;
  c->fl_punct_skip = s->punct_skip;
  c->fl_punct_place = s->punct_place;
  c->fl_more = s->more;
  c->fl_more_outer = s->more_outer;
  c->fl_more_style = s->more_style;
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

/* The first-letter text of `s` in `style`: (P (Zs|P)*)? (L|N|S) ((Zs|P−(Ps|Pd))* (P−(Ps|Pd)))?, over typographic
   character units, Zs without U+3000 and, after the letter, without the word separators. `punct`: punctuation before
   `s` waits for its letter, so white space at its start is between the two; else it is before the first-letter text,
   which begins at `*start`. White space that collapses is a space there; a preserved segment break or tab is not.
   `dutch`: the content language is Dutch, whose initial "ij" is one letter (CSS Pseudo 4, 3.1). */
static FirstText letter_match(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const char * s, size_t len,
    bool punct, bool dutch, size_t * start, size_t * end) {
  size_t at = 0, next = 0;
  uint32_t cp = 0;
  *start = *end = 0;
  while (!punct && at < len) {
    if (!(next = letter_unit(s, len, at, &cp)) ||
        !((guni_general_category_mask(cp) & GUNI_GC_MASK(GUNI_GC_SPACE_SEPARATOR)) || cp == '\t' || cp == '\n' ||
            cp == '\r' || cp == '\f')) {
      break;
    }
    at = next;
  }
  *start = at;
  for (;;) {
    uint32_t mask;
    if (at >= len) {
      return punct ? FIRST_PUNCT : FIRST_BLANK;
    }
    if (!(next = letter_unit(s, len, at, &cp))) {
      return FIRST_NONE;
    }
    mask = guni_general_category_mask(cp);
    if (mask & GUNI_GC_MASK_P) {
      punct = true;
    }
    else if (mask & (GUNI_GC_MASK_L | GUNI_GC_MASK_N | GUNI_GC_MASK_S)) {
      break;
    }
    else if (!punct || !(typographic_space(cp) || ((cp == '\t' || cp == '\n' || cp == '\r' || cp == '\f') &&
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

/* Whether the content language of the block container whose ::first-letter waits is Dutch. */
static bool letter_dutch(const GLAY_Context * c) {
  GLAY_Lang l = glay__gen_node_lang(c, c->fl_node);
  return l.tag && l.length >= 2 && (l.tag[0] == 'n' || l.tag[0] == 'N') && (l.tag[1] == 'l' || l.tag[1] == 'L') &&
         (l.length == 2 || l.tag[2] == '-');
}

GLAY_Result glay__gen_letter_more(GLAY_Context * c, size_t fi, const GMARK_CSS_Computed_Style * style, const char * s,
    size_t len, size_t * taken, GLAY_Error * error) {
  GLAY_Box * box = c->fl_more, * outer = c->fl_more_outer, * target = NULL;
  size_t n0 = 0, end;
  const char * t;
  char * buf;
  GLAY_Result r;
  *taken = 0;
  c->fl_more = NULL;
  if ((r = glay__gen_inline_target(c, fi, &target, error)) != GLAY_OK) {
    return r;
  }
  if (target != glay_box_parent(outer) || glay__inflow_next(outer) || (const void *)style != c->fl_more_style ||
      !(end = letter_following(s, len, 0))) {
    return GLAY_OK;
  }
  t = glay_box_text(box, &n0);
  if (!t || !(buf = (char *)c->a->malloc_fn(c->a->ctx, n0 + end))) {
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a first letter", NULL);
  }
  memcpy(buf, t, n0);
  memcpy(buf + n0, s, end);
  r = glay__box_set_text(box, buf, n0 + end, error);
  c->a->free_fn(c->a->ctx, buf);
  glay__box_set_text_source(box, NULL, 0); /* its text is now the data of two nodes */
  *taken = end;
  if (end == len) {
    c->fl_more = box;
  }
  return r;
}

/* The pending ::first-letter's box, before it is made around text of `style` in `place`: made from that style when it is
   not its element's (CSS Pseudo 4, 3.1: "even if that text is in a descendant", it inherits from the box it is in), and
   checked as an inline box of its style is. `*ok` false: it is not made (refused), and the pending ::first-letter is
   dropped: its text is then ordinary text. */
static GLAY_Result letter_ready(GLAY_Context * c, const GMARK_CSS_Computed_Style * style, const Place * place, bool * ok,
    GLAY_Error * error) {
  GLAY_Node node = c->fl_node;
  InlineRefusal ir;
  GMARK_CSS_Property_Id ids[GLAY_FIRST_LINE_PROPS];
  GLAY_Result r;
  *ok = false;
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
  if (!glay__is_keyword(gmark_css_computed_root(c->fl_style, c->inl.p.float_), "none") &&
      (r = glay__gen_refuse(c, node, c->fl_pseudo, "::first-letter: float", "7.F5", error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__inline_check_initial_letter(&c->inl, c->fl_style, glay__gen_inline_refuse, &ir, error)) != GLAY_OK) {
    return r;
  }
  if (c->fl_nest_count && !glay_styled_tree_has(c->tree, GLAY_STYLED_CB_STYLE_WITH_PARENTS)) {
    glay__gen_fl_cancel(c);
    return glay__gen_refuse(c, node, c->fl_pseudo,
        "::first-letter inside another block's ::first-letter (the styled tree has no style_with_parents to nest them)", "-",
        error);
  }
  *ok = true;
  return GLAY_OK;
}

/* The pending ::first-letter's box, ready (letter_ready()), holding the `k` bytes of `text`, as the last child of `parent`
   (`*out`), with the ::first-letters of the blocks inside its element nested in it, each made from the one around it
   (CSS Pseudo 4, 3.2; markup's recipe: `parent` the one around it and no first-line parent) and checked as the outermost
   is. Only the innermost can be the initial letter, the others having `initial-letter: normal`. The pending
   ::first-letter is then done. */
static GLAY_Result letter_build(GLAY_Context * c, GLAY_Box * parent, const Place * place, const char * text, size_t k,
    const void * more, GLAY_Box ** out, GLAY_Error * error) {
  GLAY_Box * box = NULL;
  InlineRefusal ir;
  Made made;
  bool ok = false;
  GLAY_Result r;
  memset(&made, 0, sizeof made);
  made.makes_box = true;
  made.mode = &c->inl.inline_mode;
  made.style = c->fl_style;
  made.version = c->fl_version;
  c->fl_style = NULL;
  if ((r = glay__gen_append(c, parent, c->fl_node, c->fl_pseudo, &made, &box, error)) != GLAY_OK) {
    glay__gen_fl_cancel(c);
    return r;
  }
  *out = box;
  ir.c = c;
  for (size_t j = 0; j < c->fl_nest_count; j++) {
    GMARK_CSS_Computed_Style * in = NULL;
    GLAY_Node nn = c->fl_nest[j].node;
    GLAY_Pseudo np = c->fl_nest[j].pseudo;
    GLAY_Box * inner = NULL;
    if ((r = glay__gen_parented_style(c, nn, np, (const GMARK_CSS_Computed_Style *)glay_box_style(box), NULL, &in, error)) !=
        GLAY_OK) {
      glay__gen_fl_cancel(c);
      return r;
    }
    ir.node = nn;
    ir.pseudo = np;
    if ((r = glay__gen_inline_element(c, nn, np, in, NULL, place, &ok, error)) != GLAY_OK ||
        (ok && !glay__is_keyword(gmark_css_computed_root(in, c->inl.p.float_), "none") &&
            (r = glay__gen_refuse(c, nn, np, "::first-letter: float", "7.F5", error)) != GLAY_OK) ||
        (ok && (r = glay__inline_check_initial_letter(&c->inl, in, glay__gen_inline_refuse, &ir, error)) != GLAY_OK)) {
      gmark_css_computed_free(in);
      glay__gen_fl_cancel(c);
      return r;
    }
    if (!ok) {
      gmark_css_computed_free(in);
      break; /* refused: the letter goes in the boxes made so far */
    }
    memset(&made, 0, sizeof made);
    made.makes_box = true;
    made.mode = &c->inl.inline_mode;
    made.style = in;
    made.version = c->fl_nest[j].version;
    if ((r = glay__gen_append(c, box, nn, np, &made, &inner, error)) != GLAY_OK) {
      glay__gen_fl_cancel(c);
      return r;
    }
    box = inner;
  }
  glay__gen_fl_cancel(c);
  if (more) {
    c->fl_more = box;
    c->fl_more_outer = *out;
    c->fl_more_style = more;
  }
  if ((r = glay__box_set_text(box, text, k, error)) != GLAY_OK) {
    return r;
  }
  glay__gen_text_source(c, box, text, k);
  return GLAY_OK;
}

/* The punctuation waiting in text run `c->fl_punct` has a letter after it, in text `s` of `len` bytes (in `style`) of
   frame `fi`. In the same element, the run's last box, the first-letter text is the punctuation and this text's letter
   (and what follows it), as it would be in one text node. In another box the first-letter text runs across boxes, and
   "the user agent may create the ::first-letter pseudo-element ... from one of the elements, or all elements, or simply
   not create the pseudo-glay__gen_element(s)" (CSS Pseudo 4, 3.3): it is made from the first, the punctuation's, as both pinned
   browsers make it, and the letter stays outside it. Either way the box goes after the white space before the
   punctuation, which stays in the run, and this text, or what the box does not take of it, is a text run after it:
   `at`, when the text is already one (generated content's, glay__gen_first_letter_run()), keeps it. */
static GLAY_Result letter_from_punctuation(GLAY_Context * c, size_t fi, GLAY_Node n, const GMARK_CSS_Computed_Style * style,
    const char * s, size_t len, uint64_t version, GLAY_Box * at, GLAY_Error * error) {
  GLAY_Box * run = c->fl_punct, * box = NULL, * target = NULL;
  Place place = c->fl_punct_place;
  size_t skip = c->fl_punct_skip, n0 = 0, k, taken = 0;
  const char * t = glay_box_text(run, &n0);
  char * buf;
  bool ok = false, same;
  GLAY_Result r;
  c->fl_punct = NULL;
  if (!t || skip >= n0) {
    glay__gen_fl_cancel(c);
    return glay__gen_fail(error, GLAY_ERR_INTERNAL, "A text run waiting to begin a first letter lost its text", NULL);
  }
  if (!at && (r = glay__gen_inline_target(c, fi, &target, error)) != GLAY_OK) {
    glay__gen_fl_cancel(c);
    return r;
  }
  /* Generated content's run is never the next of the same style: one pseudo-element's text is one run, but where an
     image parts it. */
  same = !at && target == glay_box_parent(run) && !glay__inflow_next(run) && (const void *)style == glay_box_style(run);
  if (!(buf = (char *)c->a->malloc_fn(c->a->ctx, n0 - skip + len))) {
    glay__gen_fl_cancel(c);
    return glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a first letter", NULL);
  }
  memcpy(buf, t + skip, n0 - skip);
  k = n0 - skip;
  if (same) {
    size_t from = 0;
    memcpy(buf + k, s, len);
    if (letter_match(c, style, buf, n0 - skip + len, false, letter_dutch(c), &from, &k) != FIRST_LETTER ||
        from || k <= n0 - skip) {
      c->a->free_fn(c->a->ctx, buf);
      glay__gen_fl_cancel(c);
      return glay__gen_fail(error, GLAY_ERR_INTERNAL, "Punctuation and a letter made no first letter", NULL);
    }
    taken = k - (n0 - skip);
  }
  r = letter_ready(c, (const GMARK_CSS_Computed_Style *)glay_box_style(run), &place, &ok, error);
  if (r == GLAY_OK && ok && (r = glay__box_set_text(run, t, skip, error)) == GLAY_OK &&
      (r = letter_build(c, glay_box_parent(run), &place, buf, k, taken == len ? (const void *)style : NULL, &box,
           error)) == GLAY_OK) {
    glay__box_move_after(box, run);
  }
  c->a->free_fn(c->a->ctx, buf);
  if (r != GLAY_OK) {
    return r;
  }
  if (!ok) {
    taken = 0;
  }
  if (at) {
    return GLAY_OK; /* its text stays in its run */
  }
  return taken < len ? glay__gen_text_append(c, fi, n, style, s + taken, len - taken, version, error) : GLAY_OK;
}

/* Text node `n` of frame `fi` holds the first letter its block's pending ::first-letter takes (CSS Pseudo 4, 3.1): an
   inline box of the ::first-letter's style holding the letter, with the punctuation before and after it, as the first
   child of the box the text goes into, and the rest of the text after it; white space before it is text before it.
   Punctuation after it in another element stays out of it, and punctuation before it in another element takes it (the
   first-letter text is in more than one element, and 3.3 lets it be made "from one of the elements": made from the first,
   letter_from_punctuation()). With no letter after, that punctuation is no first-letter text: "If no qualifying text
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
    if ((s[i] == '\n' || s[i] == '\r') && !glay__inline_collapsible(&c->inl, style, "\n", 1)) {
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
  if ((r = letter_ready(c, style, &place, &ok, error)) != GLAY_OK) {
    return r;
  }
  if (!ok) {
    return letter_none(c, fi, n, style, s, len, version, run, error);
  }
  if (run) {
    /* The box, then the rest, after the run, which keeps the white space before the letter (its own text, `s`, read
       to the end before it is cut). */
    parent = glay_box_parent(run);
    if ((r = letter_build(c, parent, &place, s + skip, k, NULL, &box, error)) != GLAY_OK) {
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
    glay__gen_fl_cancel(c);
    return r;
  }
  if ((r = glay__gen_inline_target(c, fi, &parent, error)) != GLAY_OK) {
    glay__gen_fl_cancel(c);
    return r;
  }
  if ((r = letter_build(c, parent, &place, s + skip, k, skip + k == len ? (const void *)style : NULL, &box,
           error)) != GLAY_OK) {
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
