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
 * Lines that end in a mark (CSS Overflow 4; design.md §12): line clamping with the block overflow ellipsis, and
 * `text-overflow`.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/unicode/utf.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* ---- line clamping (CSS Overflow 4, `continue`, `max-lines` and `block-ellipsis`) ---- */

int glay__inline_clamp_meet(ClampCount * c) {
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

void glay__inline_clamp_plan(const Laid * laid, ClampCount c, bool follows, Para ** ep, size_t * eli, bool * found) {
  Para * ps[2] = {laid->first, laid->rest};
  Para * lp = NULL;
  size_t ll = 0;
  *ep = NULL;
  *eli = SIZE_MAX;
  *found = false;
  for (int i = 0; i < 2; i++) {
    for (size_t li = 0; ps[i] && li < ps[i]->h->layout.line_count; li++) {
      if (glay__inline_phantom(&ps[i]->b, ps[i]->h, &ps[i]->h->layout.lines[li])) {
        continue;
      }
      if (glay__inline_line_beside(&ps[i]->h->layout, li)) {
        ll = li;
        continue;
      }
      if (glay__inline_clamp_meet(&c) == CLAMP_FOUND) {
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
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making an ellipsis", NULL);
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
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making an ellipsis", NULL);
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
      before = glay__inline_char_before(t, o);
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

GLAY_Result glay__inline_ellipsis_text(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, GLAYINLINE_WhiteSpaceCollapse ws,
    GLAYINLINE_ContentLanguage lang, char ** out, size_t * length, GLAY_Error * error) {
  return mark_text(env, glay__inline_get(style, env->flow->block_ellipsis), ws, lang, out, length, error);
}

void glay__inline_alone_options(GLAYINLINE_ParagraphOptions * po) {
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

GLAY_Result glay__inline_lay_alone(const GLAY_Allocator * a, GLAYINLINE_TextStyle strut,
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
    return glay__inline_to_glay(lr, &ie, error);
  }
  if (layout->line_count != 1 || !__builtin_isfinite(layout->lines[0].extent) || layout->lines[0].extent < 0) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline set a string of its own on other than one line", "layout-inline");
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
  GLAYINLINE_TextStyle strut = *o->h->strut;
  if (zero) {
    strut.line_height.kind = GLAYINLINE_LINE_HEIGHT_LENGTH; /* "This inline is assigned line-height: 0" */
    strut.line_height.value = 0;
  }
  po.direction = dir;
  glay__inline_alone_options(&po);
  po.unit_of = o->h->paragraph; /* it stands on that paragraph's lines, as far apart as text there */
  return glay__inline_lay_alone(a, strut, &po, text, length, para, layout, advance, error);
}

GLAY_Result glay__inline_mark_advance(const GLAY_Allocator * a, const Para * o, GFNT_BidiDirection dir, const char * text, size_t length,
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

GLAY_Result glay__inline_cut_at(const Para * lp, size_t li, double reserve, size_t * at, GLAY_Error * error) {
  GLAYINLINE_Result lr = glayinline_layout_block_ellipsis_cut(lp->h->paragraph, &lp->h->layout, li, reserve, at);
  if (lr != GLAYINLINE_OK) {
    GLAYINLINE_Error ie;
    memset(&ie, 0, sizeof ie);
    return glay__inline_to_glay(lr, &ie, error);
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
  *cuts = (Cut *)glay__inline_grow(a, *cuts, cap, *n + 1, sizeof **cuts, &r, error);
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
   ellipsis there (glay__inline_ellipsis_make()). (A line that ends at a soft wrap opportunity ends at one layout-inline's cut
   weighs.) Then layout-inline's cut
   (glayinline_layout_block_ellipsis_cut()), "the last soft wrap opportunity ... that would still allow the entire block
   overflow ellipsis to fit on the line, applying [[css-text-4#white-space-rules]] including
   [[css-text-4#white-space-phase-2]] before insertion": the byte before the collapsible spaces that would hang there,
   which in the layout with the ellipsis hang after it; and where no opportunity leaves room, "as if there was a soft wrap
   opportunity around every remaining typographic character unit". */
static GLAY_Result mark_cuts(const GLAY_Allocator * a, const Para * lp, size_t li, double advance, Cut ** cuts, size_t * n,
    GLAY_Error * error) {
  const GLAYINLINE_Line * l = &lp->h->layout.lines[li];
  size_t base = 0, end = l->end, cap = 0;
  bool forced = false;
  GLAY_Result r;
  *n = 0;
  if ((r = glay__inline_cut_at(lp, li, advance, &base, error)) != GLAY_OK) {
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
  if ((r = glay__inline_paragraphs_make(x->env, x->box, x->flow, x->content_inline, &x->content_inline, x->letter_basis, x->atoms, x->atom_count, 0, &pl, mark,
           x->a, x->fl, &o2, &f2, &twin2, clamped, error)) != GLAY_OK) {
    goto failed;
  }
  if (twin2 != *twin) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A paragraph made again had another first line", NULL);
    goto failed;
  }
  /* (The ellipsis on the first line's paragraph ends that line after its box, the break and white space it took in
     included, which is where the first line stops: both paragraphs are stable.) */
  if ((twin2 ? &f2 : &o2)->b.letter.lines > 1 &&
      (r = glay__inline_letter_only_make(twin2 ? &f2 : &o2, glay_unit_to_px(x->content_inline), error)) != GLAY_OK) {
    goto failed;
  }
  if (x->room->letter) {
    glay__inline_letter_lowered(twin2 ? &f2.b.letter : &o2.b.letter, x->room->letter->lowered);
  }
  if (x->room->stop) {
    x->room->stop->length = o2.b.length; /* (the mark is in it) */
  }
  if ((x->room->floats && (r = glay__inline_floats_again(x->room->floats, &o2, error)) != GLAY_OK) ||
      (r = glay__inline_lay_paragraphs(&o2, twin2 && x->begins ? &f2 : NULL, x->room, x->top, laid, error)) != GLAY_OK) {
    goto failed;
  }
  glay__inline_paragraph_free(x->a, o);
  glay__inline_paragraph_free(x->a, f);
  *o = o2;
  *f = f2;
  x->relaid = true;
  /* glay__inline_lay_paragraphs() pointed at the new ones where they were made. */
  laid->first = laid->first ? f : NULL;
  laid->rest = laid->rest ? o : NULL;
  return GLAY_OK;
failed:
  glay__inline_paragraph_free(x->a, &o2);
  glay__inline_paragraph_free(x->a, &f2);
  return r;
}

GLAY_Result glay__inline_ellipsis_make(Relay * x, Para * o, Para * f, bool * twin, Laid * laid, ClampCount count, bool follows,
    Para ** lpp, size_t * lip, bool * found, bool * clamped, GLAY_Error * error) {
  GLAY_InlineEnv * env = x->env;
  const GLAY_Allocator * a = x->a;
  Para * lp = *lpp;
  size_t li = *lip;
  char * text = NULL;
  size_t length = 0, ncuts = 0;
  Cut * cuts = NULL;
  double advance = 0, pre, room;
  bool hold;
  Mark mark;
  GLAY_Result r;
  if ((r = glay__inline_ellipsis_text(env, glay__inline_box_style(x->box), o->po.white_space_collapse, o->h->strut->content_language, &text, &length, error)) !=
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
    glay__inline_clamp_plan(laid, count, follows, lpp, lip, found);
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
      glay__inline_clamp_plan(laid, count, follows, lpp, lip, found);
    }
    goto done;
  }
  /* "If, after displacing content to make room for the ellipsis and inserting the ellipsis, the content would be short enough
     for the line box to fit next to the float, the user agent must not shift the line box down, and must keep it at its
     original position": laid there first, and where the ellipsis does not fit there, again where the line goes without. */
  hold = x->room->floats != NULL;
again:
  if (x->room->floats) {
    x->room->floats->hold = hold ? lp->h->layout.lines[li].start : SIZE_MAX;
    memset(&mark, 0, sizeof mark);
    mark.stable = true;
    if ((r = relay(x, &mark, o, f, twin, laid, clamped, error)) != GLAY_OK) {
      goto done;
    }
    glay__inline_clamp_plan(laid, count, follows, lpp, lip, found);
    lp = *lpp;
    li = *lip;
    if (!lp) {
      goto done;
    }
  }
  /* (Laid out in its line's direction, its bidi paragraph's.) */
  if ((r = glay__inline_mark_advance(a, o, lp->h->layout.lines[li].rtl ? GFNT_BIDI_RTL : GFNT_BIDI_LTR, text, length, &advance, error)) != GLAY_OK) {
    goto done;
  }
  if ((r = mark_cuts(a, lp, li, advance, &cuts, &ncuts, error)) != GLAY_OK) {
    goto done;
  }
  mark.text = text;
  mark.length = length;
  mark.style = glay__inline_box_style(x->box);
  mark.stable = true;
  mark.line_start = lp->h->layout.lines[li].start;
  mark.in_first = lp == f && *twin;
  /* (Its block size without it, as text-fit scaled it; and its room.) */
  pre = glay__inline_line_thickness(x->flow, lp->fit && lp->fit[li] ? &lp->fit[li]->layout.lines[0] : &lp->h->layout.lines[li]);
  room = glay__inline_vertical_flow(x->flow) ? lp->h->layout.lines[li].box.height : lp->h->layout.lines[li].box.width;
  /* The end of the content where the line holds it and the ellipsis, else layout-inline's cut, which always fits. */
  for (size_t c = 0; c < ncuts; c++) {
    mark.at = cuts[c].at;
    mark.spaces = cuts[c].spaces;
    if ((r = relay(x, &mark, o, f, twin, laid, clamped, error)) != GLAY_OK) {
      goto done;
    }
    lp = mark.in_first ? f : o;
    if (hold && c + 1 == ncuts && lp->h->layout.lines[li].extent > room + GLAY_UNIT_LEAST_PX / 2) {
      hold = false;
      a->free_fn(a->ctx, cuts);
      cuts = NULL;
      ncuts = 0;
      goto again;
    }
    if (c + 1 == ncuts || lp->h->layout.lines[li].extent <= room + GLAY_UNIT_LEAST_PX / 2) {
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
  const bool after_break = li ? li <= layout->line_count && layout->lines[li - 1].last : p->after_break;
  return glay__inline_indented(&p->po, p->line_base + li == 0, after_break) ? p->po.text_indent : 0;
}

/* `text-overflow` on `ref`'s line, from layout-inline (glayinline_layout_text_overflow()) as `asked`, with each of
   `atoms` where it is seen: its border box under its transform, its margins about it, and, where `line` is its line's
   fragment at (x, y) in the block container `owner`, under `perspective`. The marks `low` and `high` that are used are
   held by `ref`. */
static GLAY_Result overflow_apply(LineRef * ref, const GLAYINLINE_TextOverflowOptions * asked, const OverflowAtom * atoms,
    size_t atom_count, bool vert, const GLAY_Fragment * line, double x, double y, const GLAY_InlineJudge * judge,
    OverflowMark * low, OverflowMark * high, GLAY_Error * error);

GLAY_Result glay__inline_overflow_line(const Para * p, const Emit * em, const GMARK_CSS_Flow * flow, size_t li, const Holder * lh, size_t idx,
    LineRef * ref, GLAY_FragmentBuilder * line, GLAY_Error * error) {
  const GLAYINLINE_Line * l = &lh->layout.lines[idx];
  /* The line's start edge is at the high end where its inline base direction (GLAYINLINE_Line::rtl, its bidi
     paragraph's under `plaintext`) runs against the axis; a left-to-right line's start edge, line-left, is there where
     that line's direction differs from a left-to-right one's. */
  bool vert = glay__inline_vertical_flow(flow), far = glay__inline_line_far(flow, &p->po, l), left_far = far != l->rtl;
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
    moved = glay_unit_to_px(d.inline_offset) * (glay__inline_far_start(flow) ? -1 : 1);
    if (!f || !ob || !l->runs[k].glyph_count || !glay_fragment_transform(f)) { /* a motion path's is transformed too */
      /* Ellipsing is after relative positioning too: each cluster of a run it moves is seen there. */
      for (size_t g = 0; moved != 0 && g < l->runs[k].glyph_count;) {
        uint32_t cluster = l->runs[k].glyphs[g].cluster;
        GLAYINLINE_ClusterExtent * x;
        if (!ref->moved && !(ref->moved = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, glyphs, sizeof *ref->moved))) {
          return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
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
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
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
  GLAYINLINE_Error ie; /* (layout-inline's text-overflow reports no message: what glay__inline_to_glay() reads is left empty) */
  GLAYINLINE_Result lr;
  GLAY_Result r = GLAY_OK;
  size_t count = 0;
  memset(&ie, 0, sizeof ie);
  if (atom_count || ref->moved_count) {
    if (!(extents = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, atom_count + ref->moved_count, sizeof *extents))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow judges", NULL);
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
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A line judged again does not hold an atomic inline it was made with", NULL);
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
    r = glay__inline_to_glay(lr, &ie, error);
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
      r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding what text-overflow hides", NULL);
      goto done;
    }
    ref->hidden_count = count;
    if ((lr = glayinline_layout_text_overflow(lh->paragraph, &lh->layout, ref->line, &o, NULL, NULL, ref->hidden, count,
             &count)) != GLAYINLINE_OK ||
        count != ref->hidden_count) {
      r = lr != GLAYINLINE_OK ? glay__inline_to_glay(lr, &ie, error)
                              : glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline counted text-overflow's hidden clusters twice differently",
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
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A line to judge again holds nothing to judge it by", NULL);
  }
  a = old->h->a;
  if (!(ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
  }
  ref->h = old->h;
  ref->line = old->line;
  ref->scale = old->scale;
  ref->suppressed = old->suppressed;
  ref->phantom = old->phantom;
  gcu_atomic_size_fetch_add(&ref->h->refs, 1);
  if (old->run_moved) {
    /* What `position: relative` moves the line's text is the line's, whatever the marks it is judged again for. */
    size_t runs = old->h->layout.lines[old->line].run_count;
    if (!(ref->run_moved = (GLAY_LogicalOffset *)a->calloc_fn(a->ctx, runs ? runs : 1, sizeof *ref->run_moved))) {
      glay__inline_lineref_release(ref);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->run_moved, old->run_moved, runs * sizeof *ref->run_moved);
  }
  if (old->ann_moved) {
    size_t annotations = old->h->layout.lines[old->line].annotation_count;
    if (!(ref->ann_moved = (GLAY_LogicalOffset *)a->calloc_fn(a->ctx, annotations ? annotations : 1, sizeof *ref->ann_moved))) {
      glay__inline_lineref_release(ref);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->ann_moved, old->ann_moved, annotations * sizeof *ref->ann_moved);
  }
  if (old->ann_run_moved) {
    size_t runs = glay__inline_line_ann_runs(&old->h->layout.lines[old->line]);
    if (!(ref->ann_run_moved = (GLAY_LogicalOffset *)a->calloc_fn(a->ctx, runs, sizeof *ref->ann_run_moved))) {
      glay__inline_lineref_release(ref);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->ann_run_moved, old->ann_run_moved, runs * sizeof *ref->ann_run_moved);
  }
  if (old->moved_count) {
    if (!(ref->moved = (GLAYINLINE_ClusterExtent *)a->calloc_fn(a->ctx, old->moved_count, sizeof *ref->moved))) {
      glay__inline_lineref_release(ref);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    memcpy(ref->moved, old->moved, old->moved_count * sizeof *ref->moved);
    ref->moved_count = old->moved_count;
  }
  if ((r = overflow_apply(ref, &j->o, j->atoms, j->count,
           gmark_css_flow_axis(glay_fragment_flow(line), true) != GMARK_CSS_AXIS_HORIZONTAL, line, x, y, judge,
           j->low, j->high, error)) != GLAY_OK) {
    glay__inline_lineref_release(ref);
    return r;
  }
  *attachment = ref;
  *release = glay__inline_lineref_release;
  return GLAY_OK;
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
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory making a text-overflow mark", NULL);
  }
  gcu_atomic_size_init(&m->refs, 1);
  m->a = a;
  if ((r = mark_text(env, v, o->po.white_space_collapse, o->h->strut->content_language, &m->text, &m->length, error)) != GLAY_OK ||
      !m->text) {
    glay__inline_overflow_mark_release(m);
    return r;
  }
  if ((r = mark_lay(a, o, dir, m->text, m->length, false, &m->paragraph, &m->layout, &m->advance, error)) != GLAY_OK) {
    glay__inline_overflow_mark_release(m);
    return r;
  }
  *out = m;
  return GLAY_OK;
}

GLAY_Result glay__inline_overflow_marks(const GLAY_InlineEnv * env, const GLAY_Box * box, const Para * o, const GLAY_Allocator * a,
    Emit * em, GLAY_Error * error) {
  const GLAY_Box * owner = box;
  const GMARK_CSS_Computed_Style * s;
  const GMARK_CSS_Value * v[GLAY_OVERFLOW_MARK_SLOTS];
  GLAY_Result r;
  while (owner && glay_box_anonymous(owner)) {
    owner = glay_box_parent(owner);
  }
  if (!owner || !(s = glay__inline_box_style(owner)) || (glay__is_keyword(glay__inline_get(s, env->flow->overflow_x), "visible") &&
                                            glay__is_keyword(glay__inline_get(s, env->flow->overflow_y), "visible"))) {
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
