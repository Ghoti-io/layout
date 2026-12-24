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
 * The text of ruby annotations as painting needs it (design.md §12): which box each run of it is of, what decorates it
 * and how far `position: relative` moves it.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>

#include "../core/box_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <stdint.h>
#include <string.h>

/* What decorates the text of box `box` in an annotation, innermost first, and how many; `out` NULL only counts. "When specified
   on or propagated to a ruby container, the decorations are propagated only to the ruby base" (CSS Text Decoration 4,
   2.1): the way up ends where it would leave an annotation, or an annotation container, for its ruby. */
static size_t decorating(const GLAY_InlineEnv * env, const GLAY_Box * box, GLAY_InlineDecoration * out) {
  size_t count = 0;
  /* A pseudo-element's box holds its text itself. */
  for (const GLAY_Box * k = glay__inline_text(env, box) ? glay_box_parent(box) : box; k; k = glay_box_parent(k)) {
    const GMARK_CSS_Computed_Style * s = (const GMARK_CSS_Computed_Style *)glay_box_style(k);
    const GLAY_Box * up = glay_box_parent(k);
    const GLAY_RubyRole role = glay__ruby_role(env, k);
    if (!glay_box_anonymous(k) && glay__inline_decorates(env, s)) {
      if (out) {
        out[count].box = k;
        out[count].style = s;
        out[count].first_line = false;
        out[count].font_box = k;
        out[count].underline_right = glay__underline_right(glay__inline_lang(env, k));
      }
      count++;
    }
    if (role == GLAY_RUBY_TEXT_CONTAINER || (role == GLAY_RUBY_TEXT && !(up && glay__ruby_role(env, up) == GLAY_RUBY_TEXT_CONTAINER))) {
      break;
    }
  }
  return count;
}

GLAY_Result glay__inline_ann_text_make(Para * p, const RubyAnn * anns, size_t i, size_t index, AnnText * out, GLAY_Error * error) {
  Build * b = &p->b;
  GLAY_TextStore * store = &p->h->store;
  const RubyAnn * a = &anns[i];
  AnnPiece * pieces = NULL;
  char * bytes = NULL;
  memset(out, 0, sizeof *out);
  out->index = index;
  out->length = a->length;
  out->plan = a->plan;
  out->segment = a->segment;
  out->level = a->level;
  out->from = a->merge || a->merge_auto ? glay__inline_ruby_merged_start(anns, a->plan, i) : 0;
  if ((a->length && !(bytes = (char *)glay__text_store_alloc(store, a->length))) ||
      (a->span_count && !(pieces = (AnnPiece *)glay__text_store_alloc(store, a->span_count * sizeof *pieces))) ||
      (a->box_count && !(out->boxes = (const GLAY_Box **)glay__text_store_alloc(store, a->box_count * sizeof *out->boxes))) ||
      (a->child_count && !(out->children = (AnnText *)glay__text_store_alloc(store, a->child_count * sizeof *out->children)))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ruby annotation's text", NULL);
  }
  if (a->length) {
    memcpy(bytes, a->text, a->length);
  }
  out->bytes = bytes;
  for (size_t k = 0; k < a->box_count; k++) {
    out->boxes[k] = a->boxes[k].box;
  }
  out->box_count = a->box_count;
  for (size_t k = 0; k < a->span_count; k++) {
    const AnnSpan * s = &a->spans[k];
    AnnPiece * q = &pieces[k];
    memset(q, 0, sizeof *q);
    q->start = s->start;
    q->end = s->end;
    q->box = s->of;
    q->kind = (uint8_t)(s->atom ? GLAY_INLINE_SPAN_ATOMIC : s->of ? GLAY_INLINE_SPAN_TEXT : GLAY_INLINE_SPAN_OTHER);
    if (q->kind != GLAY_INLINE_SPAN_TEXT) {
      continue;
    }
    if (k && pieces[k - 1].kind == q->kind && glay_box_parent(q->box) == glay_box_parent(pieces[k - 1].box) && glay__inline_text(b->env, q->box) &&
        glay__inline_text(b->env, pieces[k - 1].box)) {
      q->decos = pieces[k - 1].decos;
      q->deco_count = pieces[k - 1].deco_count;
      continue;
    }
    if ((q->deco_count = decorating(b->env, q->box, NULL)) != 0) {
      GLAY_InlineDecoration * d = (GLAY_InlineDecoration *)glay__text_store_alloc(store, q->deco_count * sizeof *d);
      if (!d) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping a ruby annotation's text", NULL);
      }
      (void)decorating(b->env, q->box, d);
      q->decos = d;
    }
  }
  out->pieces = pieces;
  out->count = a->span_count;
  for (size_t k = 0; k < a->child_count; k++) {
    GLAY_Result r = glay__inline_ann_text_make(p, a->children, k, k, &out->children[k], error);
    if (r != GLAY_OK) {
      return r;
    }
    out->child_count = k + 1;
  }
  return GLAY_OK;
}

size_t glay__inline_ann_run_count(const GLAYINLINE_LineAnnotation * la) {
  size_t n = 0;
  if (la->kind == GLAYINLINE_ANNOTATION_RUBY) {
    n = la->run_count;
    for (size_t i = 0; i < la->child_count; i++) {
      n += glay__inline_ann_run_count(&la->children[i]);
    }
  }
  return n;
}

size_t glay__inline_line_ann_runs(const GLAYINLINE_Line * l) {
  size_t n = 0;
  for (size_t i = 0; i < l->annotation_count; i++) {
    n += glay__inline_ann_run_count(&l->annotations[i]);
  }
  return n;
}

/* Of the annotations `among` (`n` of them) the one whose text holds byte `at` of `la`'s, laid out from the one it names: that one, or where a level
   was merged into `la` its sibling. */
static const AnnText * text_at(const AnnText * among, size_t n, const GLAYINLINE_LineAnnotation * la, size_t at, size_t * from) {
  const AnnText * own = la->annotation_index < n ? &among[la->annotation_index] : NULL, * found = own;
  *from = 0;
  if (!own || !la->part_count) {
    return own;
  }
  for (size_t i = 0; i < n; i++) {
    const AnnText * t = &among[i];
    /* The last that begins at or before it: a text may be empty, and what stands for no text is at the end of one. */
    if (t->length && t->plan == own->plan && t->segment == own->segment && t->level == own->level && t->from <= at &&
        (!found->length || found->from > at || t->from >= found->from)) {
      found = t;
    }
  }
  *from = found->from;
  return found;
}

static bool run_in(const AnnText * among, size_t n, const GLAYINLINE_LineAnnotation * la, size_t index, AnnRun * out) {
  if (index < la->run_count) {
    out->track = la;
    out->run = &la->runs[index];
    out->text = text_at(among, n, la, out->run->start, &out->from);
    for (size_t k = 0; out->text && k < out->text->count; k++) {
      const AnnPiece * q = &out->text->pieces[k];
      if (out->from + q->start <= out->run->start) {
        out->piece = q; /* (a hyphen's run is at the end of the text it follows) */
      }
    }
    return true;
  }
  index -= la->run_count;
  for (size_t i = 0; i < la->child_count; i++) {
    const GLAYINLINE_LineAnnotation * lj = &la->children[i];
    const size_t count = glay__inline_ann_run_count(lj);
    if (index < count) {
      size_t from;
      const AnnText * in = text_at(among, n, la, lj->base_start, &from);
      return in && run_in(in->children, in->child_count, lj, index, out);
    }
    index -= count;
  }
  return false;
}

bool glay__inline_ann_run(const Holder * h, const GLAYINLINE_LineAnnotation * la, size_t index, AnnRun * out) {
  memset(out, 0, sizeof *out);
  return h->ann_text && la->kind == GLAYINLINE_ANNOTATION_RUBY && run_in(h->ann_text, h->ruby_of_count, la, index, out);
}
