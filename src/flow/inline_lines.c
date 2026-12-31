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
 * The fragments of a paragraph's lines (design.md §12): what a line's fragment keeps for paint and the CSSOM, the inline
 * boxes on a line, relative offsets, and where out-of-flow boxes would have stood.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout-inline/layout.h>
#include <ghoti.io/layout/box.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Whether a shift is one a box or object is raised or lowered by a length (a length, a percentage of its line height,
   sub or super, all lengths to layout-inline, glay__inline_shift_to()), from its parent's baseline. */
static bool by_length(const Shift * s) {
  return s->align == GLAYINLINE_ALIGNMENT_BASELINE &&
         (s->kind == GLAYINLINE_BASELINE_SHIFT_LENGTH || s->kind == GLAYINLINE_BASELINE_SHIFT_SUB ||
             s->kind == GLAYINLINE_BASELINE_SHIFT_SUPER);
}

void glay__inline_overflow_mark_release(OverflowMark * m) {
  if (!m || gcu_atomic_size_fetch_sub(&m->refs, 1) != 1) {
    return;
  }
  glayinline_layout_free(&m->layout);
  glayinline_paragraph_free(m->paragraph);
  m->a->free_fn(m->a->ctx, m->text);
  m->a->free_fn(m->a->ctx, m);
}

void glay__inline_lineref_release(void * p) {
  LineRef * ref = (LineRef *)p;
  Holder * h = ref->h;
  glay__inline_overflow_mark_release(ref->low_mark);
  glay__inline_overflow_mark_release(ref->high_mark);
  if (ref->judged) {
    glay__inline_overflow_mark_release(ref->judged->low);
    glay__inline_overflow_mark_release(ref->judged->high);
    h->a->free_fn(h->a->ctx, ref->judged);
  }
  h->a->free_fn(h->a->ctx, ref->hidden);
  h->a->free_fn(h->a->ctx, ref->moved);
  h->a->free_fn(h->a->ctx, ref->run_moved);
  h->a->free_fn(h->a->ctx, ref->ann_moved);
  h->a->free_fn(h->a->ctx, ref->ann_run_moved);
  h->a->free_fn(h->a->ctx, ref);
  glay__inline_holder_release(h);
}

/* The line whose text `fragment` is: a line box's, or an initial letter's box's own (glay__inline_letter_on_line(); no other
   box's fragment carries one). NULL for any other. */
static const LineRef * text_ref(const GLAY_Fragment * fragment) {
  return (const LineRef *)glay__fragment_attachment(fragment);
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

bool glay__inline_line_phantom(const GLAY_Fragment * line) {
  const LineRef * ref = (const LineRef *)glay__fragment_attachment(line);
  return ref && ref->phantom;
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
  /* (A box's fragment carries a line only where it is an initial letter's: glay__inline_letter_on_line().) */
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

bool glay__inline_fragment_letter_origin(const GLAY_Fragment * fragment, double * x, double * y) {
  const LineRef * ref = glay_fragment_box(fragment) ? (const LineRef *)glay__fragment_attachment(fragment) : NULL;
  *x = ref ? ref->x : 0;
  *y = ref ? ref->y : 0;
  return ref != NULL;
}

/* How far `moved[j]` (LineRef::run_moved, LineRef::ann_moved, LineRef::ann_run_moved) is, physically (x toward the right, y down), as the line's
   flow has it. */
static void displacement(const GLAY_LogicalOffset * moved, const GMARK_CSS_Flow * flow, size_t j, double * dx, double * dy) {
  double along = 0, across = 0;
  if (moved) {
    /* The line's flow's offset as a physical one: toward its inline end and its block end. */
    along = (glay__inline_far_start(flow) ? -1 : 1) * glay_unit_to_px(moved[j].inline_offset);
    across = glay_unit_to_px(moved[j].block_offset);
  }
  if (!glay__inline_vertical_flow(flow)) {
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
  if (!glay__inline_vertical_flow(flow)) {
    /* In a row a glyph's pen is on its run's alphabetic baseline, shifts included. */
    *x = run->pos;
    *w = run->advance;
    *y = (run->glyph_count ? run->glyphs[0].pen_y : l->baseline) - l->box.y - run->ascent;
    *ht = run->ascent + run->descent;
  }
  else {
    double axis = (run->glyph_count ? run->glyphs[0].pen_x : l->baseline) - l->box.x, over = run->ascent, under = run->descent;
    if (glay__inline_central_flow(flow)) {
      over = under = (run->ascent + run->descent) / 2;
    }
    if (run->combined) { /* laid across the column: it stands on the column's axis */
      axis = l->baseline - l->box.x;
    }
    *x = axis - (glay__inline_over_right(flow) ? under : over);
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

bool glay__inline_line_marked(const GLAY_Fragment * fragment) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  const GLAYINLINE_Line * l;
  if (!ref || ref->suppressed) {
    return false;
  }
  if (ref->low.marked || ref->high.marked || glay__inline_fragment_mark(fragment, NULL, NULL)) {
    return true;
  }
  l = &ref->h->layout.lines[ref->line];
  for (size_t j = 0; j < l->run_count; j++) {
    if (l->runs[j].leader_count) {
      return true;
    }
  }
  return false;
}

bool glay__inline_atomic_hidden(const GLAY_Fragment * fragment, const GLAY_Box * box) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : (const LineRef *)glay__fragment_attachment(fragment);
  for (size_t i = 0; ref && box && i < ref->hidden_count; i++) {
    GLAY_InlineRunView v;
    if (glay__inline_run_view(fragment, ref->hidden[i].run, &v) &&
        v.kind == GLAY_INLINE_SPAN_ATOMIC && v.box == box) {
      return true;
    }
  }
  return false;
}

bool glay__inline_line_view(const GLAY_Fragment * fragment, GLAY_InlineLineView * out) {
  const LineRef * ref = text_ref(fragment);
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

double glay__inline_box_shift(const GLAY_Fragment * fragment, const GLAY_Box * box) {
  const LineRef * ref = text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l = ref ? &ref->h->layout.lines[ref->line] : NULL;
  bool shifted = false;
  if (!h || !h->box_of) {
    return 0;
  }
  for (size_t k = 0; k < l->box_count && !shifted; k++) {
    shifted = l->boxes[k].baseline != l->baseline;
  }
  for (const GLAY_Box * at = box; shifted && at; at = glay_box_parent(at)) {
    for (size_t k = 0; k < l->box_count; k++) {
      if (l->boxes[k].box < h->box_count && h->box_of[l->boxes[k].box] == at) {
        return l->boxes[k].baseline - l->baseline;
      }
    }
  }
  return 0;
}

/* What is taken from the coordinates of line `l`'s paragraph to give a place in `fragment`: a line box is where the line's is
   across it, and an initial letter's paragraph begins inside the letter's box (LineRef::x, LineRef::y). */
static void text_origin(const GLAY_Fragment * fragment, const LineRef * ref, const GLAYINLINE_Line * l, double * x, double * y) {
  const bool column = glay__inline_vertical_flow(glay_fragment_flow(fragment)), letter = glay_fragment_box(fragment) != NULL;
  *x = letter ? -ref->x : column ? l->box.x : 0;
  *y = letter ? -ref->y : column ? 0 : l->box.y;
}

bool glay__inline_run_view(const GLAY_Fragment * fragment, size_t j, GLAY_InlineRunView * out) {
  const LineRef * ref = text_ref(fragment);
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
    /* The box whose text it ends: the one its hyphenation point is in. */
    out->kind = GLAY_INLINE_SPAN_HYPHEN;
    if (run->span < h->meta_count) {
      out->box = h->meta[run->span].box;
      out->style = h->meta[run->span].style;
    }
  }
  else if (run->span < h->meta_count) {
    out->kind = (GLAY_InlineSpanKind)h->meta[run->span].kind;
    out->box = h->meta[run->span].box;
    out->style = h->meta[run->span].style;
    out->span_start = h->meta[run->span].start;
    out->span_end = h->meta[run->span].end;
    out->symbol = run->start <= out->span_start && run->end > out->span_start ? h->meta[run->span].symbol : 0;
    out->symbol_outside = h->meta[run->span].symbol_outside;
    out->symbol_ascent = h->meta[run->span].symbol_ascent;
  }
  else {
    out->kind = GLAY_INLINE_SPAN_OTHER;
  }
  run_rect(flow, l, run, &out->x, &out->y, &out->width, &out->height);
  if (glay__inline_vertical_flow(flow) && glay__inline_central_flow(flow) && !run->combined) {
    /* run_rect() centers on the pen, which is on the alphabetic baseline. */
    out->central = (glay__inline_over_right(flow) ? 1 : -1) * ref->h->layout.dominant_baseline_height;
  }
  displacement(ref->run_moved, flow, j, &out->dx, &out->dy);
  /* Where the run's own origin is: a row's line box begins at its top, a column's at its left. */
  text_origin(fragment, ref, l, &out->origin_x, &out->origin_y);
  out->x += (glay__inline_vertical_flow(flow) ? l->box.x : 0) - out->origin_x;
  out->y += (glay__inline_vertical_flow(flow) ? 0 : l->box.y) - out->origin_y;
  return true;
}

bool glay__inline_first_line_box(const GLAY_Fragment * fragment, double * x, double * y, double * width, double * height) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l;
  double over, under, rise;
  if (!ref || !h->first_line || !(h->first_ascent + h->first_descent > 0) || ref->phantom || ref->suppressed) {
    return false;
  }
  l = &ref->h->layout.lines[ref->line];
  if (!(l->extent > 0)) {
    return false;
  }
  /* The content area of its font, about the root inline box's baseline: in a column the dominant one, which stands `rise` over the
     alphabetic one the ascent and the descent are measured from. */
  rise = ref->h->layout.dominant_baseline_height;
  over = h->first_ascent * ref->scale - rise;
  under = h->first_descent * ref->scale + rise;
  /* The background goes with the text where the style shifts the line (Firefox). */
  double shift = 0;
  for (size_t k = 0; h->first_wrapped && k < l->box_count; k++) {
    if (l->boxes[k].box == 0) {
      shift = l->boxes[k].baseline - l->baseline;
      break;
    }
  }
  if (glay__inline_vertical_flow(glay_fragment_flow(fragment))) {
    *x = l->baseline + shift - (glay__inline_over_right(glay_fragment_flow(fragment)) ? under : over) - l->box.x;
    *y = l->offset;
    *width = over + under;
    *height = l->extent;
  }
  else {
    *x = l->offset;
    *y = l->baseline + shift - over - l->box.y;
    *width = l->extent;
    *height = over + under;
  }
  return true;
}

bool glay__inline_first_line(const GLAY_Fragment * fragment) {
  const LineRef * ref = glay_fragment_box(fragment) ? NULL : text_ref(fragment);
  return ref && (ref->h->base ? ref->h->base : ref->h)->first_line && !ref->phantom && !ref->suppressed;
}

const GLAY_Box * glay__inline_line_out_of_flow(const GLAY_Fragment * fragment, size_t * at) {
  const LineRef * ref = text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l = ref ? &ref->h->layout.lines[ref->line] : NULL;
  /* The text's last line has what stands at its end, but for after a line break: that begins a line. */
  const bool last = l && l->end == h->text_length && !glay__inline_ends_at_break(h->text, l);
  while (l && *at < h->oof_count) {
    const LineOof * o = &h->oofs[(*at)++];
    if (o->at >= l->start && (o->at < l->end || (last && o->at == l->end))) {
      return o->box;
    }
  }
  return NULL;
}

bool glay__inline_annotation_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineAnnotationView * out) {
  const LineRef * ref = text_ref(fragment);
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
      out->box = h->ann_box[index];
      out->container = h->ann_container[index];
      out->run_count = glay__inline_ann_run_count(out->annotation);
    }
  }
  {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(fragment);
    text_origin(fragment, ref, l, &out->origin_x, &out->origin_y);
    out->x = out->annotation->box.x - out->origin_x;
    out->y = out->annotation->box.y - out->origin_y;
    out->width = out->annotation->box.width;
    out->height = out->annotation->box.height;
    displacement(ref->ann_moved, flow, i, &out->dx, &out->dy);
  }
  return true;
}

bool glay__inline_annotation_run_view(const GLAY_Fragment * fragment, size_t i, size_t j, GLAY_InlineAnnotationRunView * out) {
  const LineRef * ref = text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l;
  GLAYINLINE_Line own;
  GMARK_CSS_Flow flow;
  AnnRun a;
  size_t base = 0;
  memset(out, 0, sizeof *out);
  if (!ref || !h->meta) {
    return false;
  }
  l = &ref->h->layout.lines[ref->line];
  if (i >= l->annotation_count || !glay__inline_ann_run(h, &l->annotations[i], j, &a)) {
    return false;
  }
  out->track = a.track;
  out->run.run = a.run;
  out->run.kind = a.run->hyphen ? GLAY_INLINE_SPAN_HYPHEN : a.piece ? (GLAY_InlineSpanKind)a.piece->kind : GLAY_INLINE_SPAN_OTHER;
  if (a.piece) {
    out->run.box = a.piece->box;
    out->run.span_start = a.from + a.piece->start;
    out->run.span_end = a.from + a.piece->end;
    out->bytes = a.text->bytes + a.piece->start;
    out->decorations = a.piece->decos;
    out->decoration_count = a.piece->deco_count;
  }
  /* An inter-character annotation's text is a column in a row. */
  flow = *glay_fragment_flow(fragment);
  if (a.track->vertical && !glay__inline_vertical_flow(&flow)) {
    flow.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  }
  memset(&own, 0, sizeof own);
  own.baseline = a.track->vertical ? a.track->box.x + a.track->box.width / 2 : a.track->box.y + a.track->box.height;
  run_rect(&flow, &own, a.run, &out->run.x, &out->run.y, &out->run.width, &out->run.height);
  text_origin(fragment, ref, l, &out->run.origin_x, &out->run.origin_y);
  out->run.x -= out->run.origin_x;
  out->run.y -= out->run.origin_y;
  for (size_t k = 0; ref->ann_run_moved && k < i; k++) {
    base += glay__inline_ann_run_count(&l->annotations[k]);
  }
  displacement(ref->ann_run_moved, glay_fragment_flow(fragment), base + j, &out->run.dx, &out->run.dy);
  {
    size_t first = 0, last = a.track->run_count;
    while (first < last && !a.track->runs[first].glyph_count) {
      first++;
    }
    while (last > first && !a.track->runs[last - 1].glyph_count) {
      last--;
    }
    if (first < last) {
      out->room_before = a.run == &a.track->runs[first] ? a.track->room_before : 0;
      out->room_after = a.run == &a.track->runs[last - 1] ? a.track->room_after : 0;
    }
  }
  return true;
}

double glay__inline_annotation_box_shift(const GLAY_Fragment * fragment, size_t i, size_t j, const GLAY_Box * box) {
  const LineRef * ref = text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  const GLAYINLINE_Line * l = ref ? &ref->h->layout.lines[ref->line] : NULL;
  size_t first = 0;
  AnnRun a;
  if (!l || !h->meta || i >= l->annotation_count || !glay__inline_ann_run(h, &l->annotations[i], j, &a) || !a.text) {
    return 0;
  }
  /* The pieces that are of its own text's boxes: all of them, or a merged track's part's. */
  size_t end = a.track->box_count;
  for (size_t k = 0; k < a.track->part_count; k++) {
    const GLAYINLINE_AnnotationPart * part = &a.track->parts[k];
    if (part->annotation_index == a.text->index) {
      first = part->box_first;
      end = part->box_first + part->box_count;
    }
  }
  for (const GLAY_Box * at = box; at; at = glay_box_parent(at)) {
    for (size_t k = first; k < end && k < a.track->box_count; k++) {
      const GLAYINLINE_BoxPiece * pc = &a.track->boxes[k];
      if (pc->box < a.text->box_count && a.text->boxes[pc->box] == at) {
        return pc->baseline - a.track->boxes[first].baseline;
      }
    }
  }
  return 0;
}

bool glay__inline_span_view(const GLAY_Fragment * fragment, size_t i, GLAY_InlineSpanView * out) {
  const LineRef * ref = text_ref(fragment);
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
  const LineRef * ref = text_ref(fragment);
  const Holder * h = ref ? (ref->h->base ? ref->h->base : ref->h) : NULL;
  return h && h->meta ? h->meta_count : 0;
}

GLAY_Result glay__inline_decoration_layout(const GLAY_Fragment * fragment, size_t start, size_t end,
    GLAYINLINE_DecorationLine kind, double offset, double thickness, GLAYINLINE_DecorationSkipInk skip_ink,
    GLAYINLINE_DecorationLayout * out, GLAY_Error * error) {
  const LineRef * ref = text_ref(fragment);
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  if (!ref) {
    return glay__inline_fail(error, GLAY_ERR_INVALID, "The fragment is not a line's", "fragment");
  }
  memset(&ie, 0, sizeof ie);
  lr = glayinline_paragraph_decoration_layout(ref->h->paragraph, &ref->h->layout, start, end, kind, offset, thickness,
      skip_ink, out, &ie);
  return lr == GLAYINLINE_OK ? GLAY_OK : glay__inline_to_glay(lr, &ie, error);
}

size_t glay__inline_run_of_byte(const GLAY_Fragment * fragment, size_t byte) {
  const LineRef * ref = text_ref(fragment);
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
  const LineRef * ref = text_ref(fragment);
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

double glay__inline_line_thickness(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l) {
  return glay__inline_vertical_flow(flow) ? l->box.width : l->box.height;
}

/* A physical position across line `l` (a y in a row, an x in a column) as a distance from the line's block-start edge. */
static double from_block_start(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l, double at) {
  if (!glay__inline_vertical_flow(flow)) {
    return at - l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? at - l->box.x : l->box.x + l->box.width - at;
}

GLAY_Result glay__inline_export_axis(const GLAY_Allocator * a, const GMARK_CSS_Flow * flow, const Holder * h, const GLAYINLINE_Line * l,
    const Holder ** memo_of, double * memo, double * out, GLAY_Error * error) {
  const GLAYINLINE_DominantBaseline wanted = glay__inline_vertical_flow(flow) && glay__inline_central_flow(flow)
      ? GLAYINLINE_DOMINANT_BASELINE_CENTRAL : GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC;
  /* Toward the over side, in the line's own coordinate. */
  const double toward_over = glay__inline_vertical_flow(flow) && glay__inline_over_right(flow) ? 1 : -1;
  if (h->layout.dominant_baseline == wanted) {
    *out = from_block_start(flow, l, l->baseline);
    return GLAY_OK;
  }
  if (*memo_of != h) {
    GLAY_Result r = glay__inline_baseline_height(a, &h->strut, glay__inline_writing_mode(flow), glay__inline_text_orientation_of(flow),
        wanted, memo, error);
    if (r != GLAY_OK) {
      return r;
    }
    *memo_of = h;
  }
  *out = from_block_start(flow, l, l->baseline + toward_over * (*memo - h->layout.dominant_baseline_height));
  return GLAY_OK;
}

double glay__inline_line_block_pos(const GMARK_CSS_Flow * flow, const GLAYINLINE_Layout * lay, const GLAYINLINE_Line * l) {
  if (!glay__inline_vertical_flow(flow)) {
    return l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? l->box.x : lay->width - (l->box.x + l->box.width);
}

double glay__inline_line_axis(const GMARK_CSS_Flow * flow, const GLAYINLINE_Line * l) {
  if (!glay__inline_vertical_flow(flow)) {
    return l->baseline - l->box.y;
  }
  return gmark_css_flow_block_side(flow, false) == GMARK_CSS_SIDE_LEFT ? l->baseline - l->box.x
                                                                       : l->box.x + l->box.width - l->baseline;
}

/* Whether piece `pc` of Elem `e`'s inline box holds the box's start edge, and its end edge: not on the side where a block
   breaks the box (`start_on` and `end_on`) or the block overflow ellipsis splits it (boxes_make()), unless it is cloned. */
static bool piece_start(const Elem * e, const GLAYINLINE_BoxPiece * pc) {
  return pc->start_edge && e->start_on && (e->cloned || pc->box + 1 != e->tree2);
}

static bool piece_end(const Elem * e, const GLAYINLINE_BoxPiece * pc) {
  return pc->end_edge && e->end_on && (e->cloned || !e->tree2 || pc->box + 1 != e->tree);
}

/* glay__inline_phantom(), of the line without its formulas where `no_math`. */
static bool nothing_on(const Build * b, const Holder * h, const GLAYINLINE_Line * l, bool no_math) {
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
    const bool formula = no_math && s->atom != SIZE_MAX && glay__box_math(b->atoms[s->atom].box);
    if (r->edge_before != 0 || r->edge_after != 0 || (s->atom != SIZE_MAX && !formula) || s->leader) {
      return false;
    }
    if (formula) {
      continue; /* (its text is the character that stands for it) */
    }
    /* Each span's white space is its box's. Preserve-spaces keeps a segment break as a space, which is preserved white
       space too. What `white-space-trim` discards of it is not preserved. */
    GLAYINLINE_WhiteSpaceCollapse ws = s->ws;
    bool spaces_kept = ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_BREAK_SPACES ||
                       ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_SPACES;
    bool breaks_kept = spaces_kept || ws == GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE_BREAKS;
    for (size_t i = r->start; i < r->end; i++) {
      char c = h->text[i];
      if ((c == '\n' ? breaks_kept : (c == ' ' || c == '\t' || c == '\r') ? spaces_kept : true) &&
          !glayinline_paragraph_space_removed(h->paragraph, i)) {
        return false;
      }
    }
  }
  return true;
}

bool glay__inline_phantom(const Build * b, const Holder * h, const GLAYINLINE_Line * l) {
  return nothing_on(b, h, l, false);
}

bool glay__inline_only_math(const Build * b, const Holder * h, const GLAYINLINE_Line * l) {
  return nothing_on(b, h, l, true) && !nothing_on(b, h, l, false);
}

static GLAY_Result box_fragment(Build * b, const Elem * e, const LineView * v, const GLAYINLINE_BoxPiece * pc, double left,
    double right, double top, double bottom, double origin, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error);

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
      if (xe->tree && glay__inline_shift_moves(&xe->shift)) {
        GLAYINLINE_Alignment al;
        GLAYINLINE_BaselineShift kind;
        double value = 0;
        bool clamped = false;
        usable = by_length(&xe->shift);
        glay__inline_shift_to(xe, glay__inline_parent_size(b, xe), &al, &kind, &value, &clamped);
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
    moved = glay__inline_shift_moves(&b->elems[x].shift);
  }
  /* (The root's alphabetic baseline: in a row, below the line's dominant one by LineView::dbh.) */
  return have && moved ? by : l->baseline + v->dbh;
}

bool glay__inline_box_far_start(const Elem * e) {
  GMARK_CSS_Flow f = gmark_css_computed_flow(e->style);
  return glay__inline_far_start(&f);
}

static int cut_order(const void * x, const void * y) {
  const struct ColumnCut * a = (const struct ColumnCut *)x, * b = (const struct ColumnCut *)y;
  return a->left < b->left ? -1 : a->left > b->left;
}

GLAY_Result glay__inline_column_cuts(const Build * b, const GLAYINLINE_Line * l, ColumnCuts * out, GLAY_Error * error) {
  size_t n = 0;
  memset(out, 0, sizeof *out);
  for (size_t j = 0; j < l->annotation_count; j++) {
    n += l->annotations[j].kind == GLAYINLINE_ANNOTATION_RUBY && l->annotations[j].vertical;
  }
  if (!n) {
    return GLAY_OK;
  }
  out->at = (struct ColumnCut *)b->a->calloc_fn(b->a->ctx, n, sizeof *out->at);
  if (!out->at) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing a line's ruby", NULL);
  }
  for (size_t j = 0; j < l->annotation_count; j++) {
    const GLAYINLINE_LineAnnotation * la = &l->annotations[j];
    if (la->kind == GLAYINLINE_ANNOTATION_RUBY && la->vertical) {
      out->at[out->count].left = la->box.x;
      out->at[out->count++].right = la->box.x + la->box.width;
    }
  }
  if (out->count > 1) {
    qsort(out->at, out->count, sizeof *out->at, cut_order);
  }
  return GLAY_OK;
}

double glay__inline_column_cut(const ColumnCuts * cuts, double lo, double hi) {
  size_t at = 0, to = cuts->count;
  while (at < to) {
    const size_t mid = at + (to - at) / 2;
    if (cuts->at[mid].left > lo + GLAY_UNIT_LEAST_PX / 2) {
      to = mid;
    }
    else {
      at = mid + 1;
    }
  }
  for (; at < cuts->count && cuts->at[at].left < hi; at++) {
    if (cuts->at[at].right <= hi + GLAY_UNIT_LEAST_PX / 2) {
      return cuts->at[at].left;
    }
  }
  return hi;
}

static double inter_character_cut(const Build * b, const Elem * e, const ColumnCuts * cuts, double lo, double hi) {
  GLAY_RubyRole role = glay__ruby_role_of(b->env->flow, e->style);
  return role == GLAY_RUBY_CONTAINER || role == GLAY_RUBY_BASE_CONTAINER ? hi : glay__inline_column_cut(cuts, lo, hi);
}

/* The fragments of inline box `e` on line `v` (its runs rf and rl found, or its pieces on the line), added to
   `line_builder`. */
static GLAY_Result box_on_line(Build * b, size_t ei, const LineView * v, double content_px,
    GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const Elem * e = &b->elems[ei];
  const GLAYINLINE_Line * l = v->line;
  const GMARK_CSS_Flow * flow = b->flow;
  bool vert = glay__inline_vertical_flow(flow), high = glay__inline_box_far_start(e);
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
      return GLAY_OK; /* nothing of it but white space that a soft wrap collapsed: no fragment here, as in a row */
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
      const GLAY_FontLine fl = glay__font_line(e->font, e->size * v->scale, b->env->grid);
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
    bottom = origin + glay__inline_line_thickness(flow, l) - e->mbe;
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
      hi = inter_character_cut(b, e, v->cuts, lo, hi);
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
    r = box_fragment(b, e, v, pc, lo, hi, top, bottom, origin, content_px, line_builder, error);
  }
  return r;
}

GLAY_Result glay__inline_used(Build * b, const GLAY_Box * box, GLAY_FragmentBuilder * fb, GLAY_Unit margin[4],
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

void glay__inline_atom_used(const Build * b, const GLAY_InlineAtom * at, GLAY_FragmentBuilder * line_builder) {
  GLAY_Unit margin[4];
  glay__physical_edges(b->flow, at->margin_inline_start, at->margin_inline_end, at->margin_block_start,
      at->margin_block_end, margin);
  glay__fragment_builder_set_child_margins(line_builder, glay__fragment_builder_child_count(line_builder) - 1, margin);
}

/* glay__inline_frag_of() of a box of whose length `hung_left` and `hung_right` are what hangs there. */
static GLAY_Result frag_of(Build * b, const GLAY_Box * box, double left, double right, double top, double bottom, double origin,
    double content_px, double hung_left, double hung_right, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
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
  /* In an initial letter's own paragraph, its line is where the letter's content is in its fragment (glay__inline_letter_on_line()). */
  left += b->frag_dx;
  right += b->frag_dx;
  top += b->frag_dy;
  bottom += b->frag_dy;
  if (!glay__inline_position(right - left, &size.inline_size, b->clamped) ||
      !glay_unit_from_measure(bottom - top, &size.block_size, b->clamped) ||
      !glay__inline_position(glay__inline_far_start(flow) ? content_px - right : left, &at.inline_offset, b->clamped) ||
      !glay_unit_from_measure(top - origin, &at.block_offset, b->clamped)) {
    glay_fragment_builder_discard(fb);
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed an inline box at a position that is not a number", "layout-inline");
  }
  if ((r = glay_fragment_builder_set_size(fb, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(fb);
    return r;
  }
  if (hung_left > 0 || hung_right > 0) {
    /* "An overflowing hanging glyph should typically be considered ink overflow" (CSS Text 3, 8.1): no scrollable overflow. */
    GLAY_LogicalRect rect = {{glay_unit_zero(), glay_unit_zero()}, size};
    GLAY_Unit from_start, from_end;
    if (!glay_unit_from_measure(glay__inline_far_start(flow) ? hung_right : hung_left, &from_start, b->clamped) ||
        !glay_unit_from_measure(glay__inline_far_start(flow) ? hung_left : hung_right, &from_end, b->clamped)) {
      glay_fragment_builder_discard(fb);
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline measured a hanging space that is not a number", "layout-inline");
    }
    rect.offset.inline_offset = glay_unit_min_of(from_start, size.inline_size);
    rect.size.inline_size = glay_unit_max_of(
        glay_unit_sub(glay_unit_sub(size.inline_size, from_start, b->clamped), from_end, b->clamped), glay_unit_zero());
    if ((r = glay_fragment_builder_set_overflow(fb, rect, error)) != GLAY_OK) {
      glay_fragment_builder_discard(fb);
      return r;
    }
  }
  if ((r = glay__inline_used(b, box, fb, margin, error)) != GLAY_OK) {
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

GLAY_Result glay__inline_frag_of(Build * b, const GLAY_Box * box, double left, double right, double top, double bottom, double origin,
    double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  return frag_of(b, box, left, right, top, bottom, origin, content_px, 0, 0, line_builder, error);
}

static int hung_order(const void * x, const void * y) {
  const struct HungRun * a = (const struct HungRun *)x, * b = (const struct HungRun *)y;
  return a->lo < b->lo ? -1 : a->lo > b->lo;
}

/* The spaces that hang on line `l`, `out->at` to be freed. */
static GLAY_Result hung_runs(const Build * b, const GLAYINLINE_Line * l, HungRuns * out, GLAY_Error * error) {
  size_t n = 0;
  memset(out, 0, sizeof *out);
  for (size_t k = 0; k < l->run_count; k++) {
    n += l->runs[k].hanging;
  }
  if (!n) {
    return GLAY_OK;
  }
  out->at = (struct HungRun *)b->a->calloc_fn(b->a->ctx, n, sizeof *out->at);
  if (!out->at) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing a line's hanging spaces", NULL);
  }
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    if (run->hanging) {
      out->at[out->count].lo = run->pos;
      out->at[out->count++].hi = run->pos + run->advance;
    }
  }
  if (out->count > 1) {
    qsort(out->at, out->count, sizeof *out->at, hung_order);
  }
  for (size_t k = 0; k < out->count; k++) {
    out->at[k].furthest = k && out->at[k - 1].furthest > out->at[k].hi ? out->at[k - 1].furthest : out->at[k].hi;
  }
  return GLAY_OK;
}

/* How much of `lo` to `hi` along line `v` is spaces that hang, at its left or its right as the line's direction has them. The
   first of them that reaches past `lo` is found by halves. */
static void hung_in(const LineView * v, double lo, double hi, double * left, double * right) {
  const HungRuns * runs = v->hung;
  double hung = 0;
  size_t k = 0, end = runs->count;
  while (k < end) {
    const size_t mid = k + (end - k) / 2;
    if (runs->at[mid].furthest > lo) {
      end = mid;
    }
    else {
      k = mid + 1;
    }
  }
  for (; k < runs->count && runs->at[k].lo < hi; k++) {
    if (runs->at[k].hi > lo) {
      hung += (runs->at[k].hi < hi ? runs->at[k].hi : hi) - (runs->at[k].lo > lo ? runs->at[k].lo : lo);
    }
  }
  *left = v->line->rtl ? hung : 0;
  *right = v->line->rtl ? 0 : hung;
}

/* The fragment of piece `pc` of inline box `e` on a line. */
static GLAY_Result box_fragment(Build * b, const Elem * e, const LineView * v, const GLAYINLINE_BoxPiece * pc, double left,
    double right, double top, double bottom, double origin, double content_px, GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  double hung_left, hung_right;
  hung_in(v, left, right, &hung_left, &hung_right);
  hung_left += pc->hung_low;
  hung_right += pc->hung_high;
  return frag_of(b, e->box, left, right, top, bottom, origin, content_px, hung_left, hung_right, line_builder, error);
}

static int index_order(const void * x, const void * y) {
  const size_t a = *(const size_t *)x, b = *(const size_t *)y;
  return a < b ? -1 : a > b;
}

/* What is met on a line is noted at the Elems and pieces met and taken back there: a paragraph has as many lines as its
   length makes, and a look at all its boxes for each would cost the square of it. */
GLAY_Result glay__inline_boxes_on_line(Build * b, const LineView * v, size_t from, double content_px,
    GLAY_FragmentBuilder * line_builder, GLAY_Error * error) {
  const GLAYINLINE_Line * l = v->line;
  GLAY_Result r = GLAY_OK;
  LineView indexed = *v;
  size_t * first, * next = NULL, * met;
  size_t met_count = 0;
  ColumnCuts cuts;
  HungRuns hung;
  if (!b->ecount) {
    return GLAY_OK;
  }
  if ((!b->line_room &&
          (b->tree_count > SIZE_MAX / sizeof *b->line_room - b->ecount ||
              !(b->line_room = (size_t *)b->a->calloc_fn(b->a->ctx, b->tree_count + b->ecount, sizeof *b->line_room)))) ||
      (l->box_count && !(next = (size_t *)b->a->calloc_fn(b->a->ctx, l->box_count, sizeof *next)))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing a line's inline boxes", NULL);
  }
  if ((r = glay__inline_column_cuts(b, l, &cuts, error)) != GLAY_OK) {
    b->a->free_fn(b->a->ctx, next);
    return r;
  }
  if ((r = hung_runs(b, l, &hung, error)) != GLAY_OK) {
    b->a->free_fn(b->a->ctx, cuts.at);
    b->a->free_fn(b->a->ctx, next);
    return r;
  }
  first = b->line_room;
  met = first + b->tree_count;
  for (size_t k = 0; k < l->run_count; k++) {
    const GLAYINLINE_LineRun * run = &l->runs[k];
    for (size_t x = b->info[run->span].owner; x != SIZE_MAX; x = b->elems[x].parent) {
      Elem * e = &b->elems[x];
      if (e->rf == SIZE_MAX) {
        met[met_count++] = x;
      }
      if (e->rf == SIZE_MAX || run->start < l->runs[e->rf].start) {
        e->rf = k;
      }
      if (e->rl == SIZE_MAX || (l->runs[e->rl].hanging && !run->hanging) ||
          (run->hanging == l->runs[e->rl].hanging && run->start > l->runs[e->rl].start)) {
        e->rl = k;
      }
    }
  }
  for (size_t k = l->box_count; k-- > 0;) {
    size_t box = l->boxes[k].box;
    if (box >= b->tree_count) {
      continue;
    }
    next[k] = first[box];
    first[box] = k + 1;
    for (size_t x = b->tree_elem[box]; x != SIZE_MAX && !b->elems[x].on_line; x = b->elems[x].parent) {
      b->elems[x].on_line = true;
      if (b->elems[x].rf == SIZE_MAX) {
        met[met_count++] = x;
      }
    }
  }
  indexed.piece_first = first;
  indexed.piece_next = next;
  indexed.cuts = &cuts;
  indexed.hung = &hung;
  if (met_count > 1) {
    qsort(met, met_count, sizeof *met, index_order);
  }
  for (size_t i = 0; i < met_count && r == GLAY_OK; i++) {
    if (met[i] >= from && !b->elems[met[i]].initial) {
      r = box_on_line(b, met[i], &indexed, content_px, line_builder, error);
    }
  }
  for (size_t i = 0; i < met_count; i++) {
    b->elems[met[i]].rf = b->elems[met[i]].rl = SIZE_MAX;
    b->elems[met[i]].on_line = false;
  }
  for (size_t k = 0; k < l->box_count; k++) {
    if (l->boxes[k].box < b->tree_count) {
      first[l->boxes[k].box] = 0;
    }
  }
  b->a->free_fn(b->a->ctx, hung.at);
  b->a->free_fn(b->a->ctx, cuts.at);
  b->a->free_fn(b->a->ctx, next);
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

/* Child `i` of `fb` moved by what is relatively positioned of its box and the inline boxes it is in. */
GLAY_Result glay__inline_move_child(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, size_t i, uint64_t * pass,
    GLAY_Error * error) {
  GLAY_LogicalOffset at, d = {glay_unit_zero(), glay_unit_zero()};
  const GLAY_Box * box = glay_fragment_box(glay__fragment_builder_child(fb, i, &at));
  GLAY_Result r;
  if (!box) {
    return GLAY_OK;
  }
  if (!*pass) {
    *pass = glay__box_new_pass(box);
  }
  if ((r = glay__relative_chain(b->env->flow, b->env, box, stop, &b->env->inset, *pass, &d, b->clamped, error)) != GLAY_OK) {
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
  return mark_line_sticky(b, stop, fb, i, box, *pass, error);
}

GLAY_Result glay__inline_move_relative(const Build * b, const GLAY_Box * stop, GLAY_FragmentBuilder * fb, GLAY_Error * error) {
  uint64_t pass = 0;
  for (size_t i = 0; i < glay__fragment_builder_child_count(fb); i++) {
    GLAY_Result r = glay__inline_move_child(b, stop, fb, i, &pass, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_move_runs(const Build * b, const GLAY_Box * stop, LineRef * ref, GLAY_Error * error) {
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
    else if (box && h->meta && l->runs[j].span < h->meta_count && h->meta[l->runs[j].span].kind == GLAY_INLINE_SPAN_OTHER) {
      /* A forced line break's box has the style of the box it is in, whose offset would count twice from the break's own. */
      size_t length = 0;
      const char * text = glay_box_text(box, &length);
      if (text && length == 1 && text[0] == '\n') {
        box = glay_box_parent(box);
      }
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
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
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
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
    }
    ref->ann_moved[i] = d;
  }
  /* And each run of its text by the boxes that run is in, up from its own. */
  for (size_t i = 0, base = 0; i < l->annotation_count; i++) {
    const Holder * own = h->base ? h->base : h;
    const size_t count = glay__inline_ann_run_count(&l->annotations[i]);
    for (size_t j = 0; j < count; j++) {
      GLAY_LogicalOffset d = {glay_unit_zero(), glay_unit_zero()};
      AnnRun run;
      GLAY_Result r;
      if (!glay__inline_ann_run(own, &l->annotations[i], j, &run) || !run.piece || !run.piece->box) {
        continue;
      }
      if (!pass) {
        pass = glay__box_new_pass(run.piece->box);
      }
      if ((r = glay__relative_chain(b->env->flow, b->env, run.piece->box, stop, &b->env->inset, pass, &d, b->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!glay_unit_cmp(d.inline_offset, glay_unit_zero()) && !glay_unit_cmp(d.block_offset, glay_unit_zero())) {
        continue;
      }
      if (!ref->ann_run_moved &&
          !(ref->ann_run_moved = (GLAY_LogicalOffset *)h->a->calloc_fn(h->a->ctx, glay__inline_line_ann_runs(l), sizeof *ref->ann_run_moved))) {
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL);
      }
      ref->ann_run_moved[base + j] = d;
    }
    base += count;
  }
  return GLAY_OK;
}

/* ---- where out-of-flow boxes would have stood (CSS Positioned Layout 3, 3.1) ---- */

double glay__inline_static_offset(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Unit content_inline, bool first_line, bool * clamped) {
  GLAYINLINE_Align align = GLAYINLINE_ALIGN_START;
  GLAYINLINE_AlignLast last = GLAYINLINE_ALIGN_LAST_AUTO;
  bool hanging = false, each = false, rtl = gmark_css_flow_used_direction(flow) == GMARK_CSS_DIRECTION_RTL;
  double indent = 0, width = glay_unit_to_px(content_inline), off;
  /* (What either refuses, the box's own content is refused for.) */
  (void)glay__inline_read_align(env, style, &align, &last);
  (void)glay__inline_read_indent(env, style, &content_inline, &indent, &hanging, &each, clamped);
  if (first_line == hanging) {
    indent = 0;
  }
  off = glay__inline_align_offset(align, last, rtl, width - indent);
  return rtl ? width - off : indent + off;
}

size_t glay__inline_oof_tree_box(const Para * p, const OofAnchor * an) {
  /* Between the ellipsis and the end of the white space or forced break its box took in, past which every box of the
     content begins (boxes_make()): in the ellipsis's box, on the line that ends with it. */
  if (p->b.mark_span < p->b.count && an->at > p->b.info[p->b.mark_span].start &&
      an->at < p->b.mark_end) {
    return p->b.mark_box + 1;
  }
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

GLAY_Result glay__inline_oof_query_make(const Para * p, OofQuery * q, GLAY_Error * error) {
  const GLAY_Allocator * a = p->b.a;
  memset(q, 0, sizeof *q);
  q->places = (GLAYINLINE_FlowAnchor *)a->calloc_fn(a->ctx, p->b.oof_count, sizeof *q->places);
  q->found = (GLAYINLINE_Anchor *)a->calloc_fn(a->ctx, p->b.oof_count, sizeof *q->found);
  q->of = (size_t *)a->calloc_fn(a->ctx, p->b.oof_count, sizeof *q->of);
  return q->places && q->found && q->of ? GLAY_OK
                                        : glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing out-of-flow boxes", NULL);
}

void glay__inline_oof_query_free(const Para * p, OofQuery * q) {
  const GLAY_Allocator * a = p->b.a;
  a->free_fn(a->ctx, q->places);
  a->free_fn(a->ctx, q->found);
  a->free_fn(a->ctx, q->of);
  memset(q, 0, sizeof *q);
}

void glay__inline_oof_query_add(const Para * p, OofQuery * q, size_t k) {
  const OofAnchor * an = &p->b.oofs[k];
  const size_t box = glay__inline_oof_tree_box(p, an);
  GLAYINLINE_FlowAnchor * place = &q->places[q->count];
  place->offset = an->at;
  place->box = box;
  place->boxes_before = glay__inline_oof_boxes_before(p, an, box);
  q->of[q->count++] = k;
}

GLAY_Result glay__inline_oof_query_ask(const Holder * h, OofQuery * q, size_t from, size_t count, GLAY_Error * error) {
  const GLAYINLINE_Paragraph * paragraph = h->paragraph ? h->paragraph : h->base->paragraph;
  GLAYINLINE_Result r = glayinline_layout_anchors(paragraph, &h->layout, q->places + from, count, q->found + from);
  if (r != GLAYINLINE_OK) {
    GLAYINLINE_Error ie;
    memset(&ie, 0, sizeof ie);
    return glay__inline_to_glay(r, &ie, error);
  }
  return GLAY_OK;
}

size_t glay__inline_oof_boxes_before(const Para * p, const OofAnchor * an, size_t box) {
  const size_t bare = an->elems ? p->b.elems[an->elems - 1].bare : 0;
  const Elem * e = bare ? &p->b.elems[bare - 1] : NULL;
  return e && e->at == an->at && e->tree > box ? e->tree : box;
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

GLAY_Result glay__inline_oof_in_annotation(const Para * p, const OofAnchor * an, const GMARK_CSS_Flow * flow, double width,
    OofPlace * out, bool * clamped, GLAY_Error * error) {
  const Holder * h = p->h;
  const AnnOof * entry = NULL;
  const RubyAnn * in = NULL;
  size_t path[65], depth = 0;
  GLAYINLINE_Anchor found;
  const Holder * lh = h;
  bool column = glay__inline_vertical_flow(flow);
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
      return glay__inline_to_glay(r, &ie, error);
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
    out->rect.offset.inline_offset = oof_measure(glay__inline_far_start(flow) ? width - (along + length) : along, clamped);
    out->rect.offset.block_offset = oof_measure(found.position - l->box.y, clamped);
    out->rect.size.inline_size = oof_measure(length, clamped);
  }
  else {
    out->rect.offset.inline_offset = oof_measure(glay__inline_far_start(flow) ? width - found.position : found.position, clamped);
    out->rect.offset.block_offset = oof_measure(across, clamped);
    out->rect.size.block_size = oof_measure(thickness, clamped);
  }
  out->line = found.line;
  out->in_annotation = true;
  return GLAY_OK;
}

GLAY_Result glay__inline_oofs_claims(const Para * p, Emit * em, GLAY_Error * error) {
  if (!em->oof_claimed &&
      !(em->oof_claimed = (bool *)p->b.a->calloc_fn(p->b.a->ctx, p->b.oof_count, sizeof *em->oof_claimed))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing out-of-flow boxes", NULL);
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

/* Where on a line that is not there, of `p` with no lines (`first`) or below its last, a box of no size would stand. */
static double no_line_offset(const Para * p, const Room * room, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, bool first,
    bool * clamped) {
  double start, width, below;
  GLAY_Unit left;
  if (!room->floats) {
    return glay__inline_static_offset(p->b.env, p->b.root_style, flow, content_inline, first, clamped);
  }
  glay__inline_floats_room(room->floats, first ? p->top : room->floats->next, 0, &start, &width, &below);
  if (room->floats->io->wrap && width > 0) {
    /* In the piece a line there would begin in; what a line would be, with none, is a guess (CSS 2 §10.3.7). */
    GLAYINLINE_Segment piece;
    if (glay__inline_floats_first_piece(room->floats, first ? p->top : room->floats->next, start, width, room->rtl, &piece)) {
      start = piece.start;
      width = piece.width;
    }
  }
  if (!glay_unit_from_px(width, &left, clamped)) {
    left = content_inline;
  }
  return (glay__inline_far_start(flow) ? glay_unit_to_px(content_inline) - start - width : start) +
         glay__inline_static_offset(p->b.env, p->b.root_style, flow, left, first, clamped);
}

/* Where each of `p`'s out-of-flow boxes that no paragraph before it has placed stands. */
static GLAY_Result oofs_resolve(Para * p, Emit * em, const Room * room, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, OofPlace ** out,
    bool * clamped, GLAY_Error * error) {
  const Holder * h = p->h;
  size_t n = h->layout.line_count;
  double width = glay_unit_to_px(content_inline);
  OofPlace * at;
  OofQuery q;
  GLAY_Result r;
  *out = NULL;
  if (!em->oofs || !p->b.oof_count) {
    return GLAY_OK;
  }
  if ((r = glay__inline_oofs_claims(p, em, error)) != GLAY_OK) {
    return r;
  }
  if (!(at = (OofPlace *)p->b.a->calloc_fn(p->b.a->ctx, p->b.oof_count, sizeof *at))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing out-of-flow boxes", NULL);
  }
  *out = at;
  if ((r = glay__inline_oof_query_make(p, &q, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t k = 0; k < p->b.oof_count; k++) {
    const OofAnchor * an = &p->b.oofs[k];
    at[k].line = SIZE_MAX;
    if (em->oof_claimed[k] || (em->rest_follows && an->at > p->end_byte) || (em->own_floats && glay__box_floats(an->box)) ||
        an->at < em->begins_at || an->at >= em->goes_on_at) {
      continue;
    }
    if (an->letter && p->b.letter.on && !p->b.letter.atomic) {
      size_t on;
      GLAY_LogicalRect unplaced;
      if ((r = glay__inline_oof_in_letter(p, an, flow, &on, &unplaced, clamped, error)) != GLAY_OK) {
        goto done;
      }
      at[k].line = letter_object_line(p);
      at[k].in_letter = true;
      if (on + 1 < p->b.letter.lines || at[k].line == SIZE_MAX) {
        /* (Those on the letter's earlier lines are glay__inline_emit_letter_lines()'s, sent with them.) */
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "An initial letter's line with an out-of-flow box was not laid out", NULL);
        goto done;
      }
    }
    else if (an->at < p->start_byte) {
      r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "An out-of-flow box before a multi-line initial letter was not sent", NULL);
      goto done;
    }
    else if (!n) {
      at[k].line = 0;
      at[k].pos = no_line_offset(p, room, flow, content_inline, true, clamped);
    }
    else {
      glay__inline_oof_query_add(p, &q, k);
      continue;
    }
    em->oof_claimed[k] = true;
  }
  if (q.count && (r = glay__inline_oof_query_ask(h, &q, 0, q.count, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t i = 0; i < q.count; i++) {
    at[q.of[i]].line = q.found[i].line;
  }
  /* Those on a line that text-fit laid again are where that has them. */
  for (size_t i = 0, end; p->fit && i < q.count; i = end) {
    const size_t line = q.found[i].line;
    for (end = i + 1; end < q.count && q.found[end].line == line; end++) {
    }
    if (line < n && p->fit[line] && (r = glay__inline_oof_query_ask(p->fit[line], &q, i, end - i, error)) != GLAY_OK) {
      goto done;
    }
  }
  for (size_t i = 0; i < q.count; i++) {
    const GLAYINLINE_Anchor * found = &q.found[i];
    const size_t k = q.of[i];
    if (at[k].line >= n) {
      if (em->rest_follows) {
        at[k].line = SIZE_MAX;
        continue;
      }
      at[k].pos = no_line_offset(p, room, flow, content_inline, false, clamped);
    }
    else {
      at[k].pos = glay__inline_far_start(flow) ? width - found->position : found->position;
      if (!found->shown) {
        /* (No paragraph here has a line limit: the block layout clamps lines itself.) */
        r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline cut short a line that no limit was set on", "layout-inline");
        goto done;
      }
    }
    if ((r = glay__inline_oof_in_annotation(p, &p->b.oofs[k], flow, width, &at[k], clamped, error)) != GLAY_OK) {
      goto done;
    }
    em->oof_claimed[k] = true;
  }
done:
  glay__inline_oof_query_free(p, &q);
  return r;
}

GLAY_Result glay__inline_oof_send(const Para * p, Emit * em, const OofAnchor * an, const GMARK_CSS_Flow * flow,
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

GLAY_LogicalRect glay__inline_oof_rect(const OofAnchor * an, double pos, GLAY_Unit content_inline, GLAY_Unit height, bool below,
    bool * clamped) {
  GLAY_LogicalRect rect;
  memset(&rect, 0, sizeof rect);
  if (glay__box_out_of_flow(an->box) == GLAY_OOF_WAS_BLOCK) {
    rect.offset.block_offset = below ? height : glay_unit_zero();
    rect.size.inline_size = content_inline;
  }
  else {
    if (!glay__inline_position(pos, &rect.offset.inline_offset, clamped)) {
      rect.offset.inline_offset = glay_unit_zero();
      *clamped = true;
    }
    rect.size.block_size = height;
  }
  return rect;
}

static bool start_edged(const Elem * e) {
  return e->start_on && (e->ms != 0 || e->bps != 0);
}

void glay__inline_note_boxes(Build * b) {
  for (size_t i = 0; i < b->ecount; i++) {
    Elem * e = &b->elems[i];
    const bool edged = e->tree && (start_edged(e) || (e->empty && e->end_on && (e->me != 0 || e->bpe != 0)));
    e->edged = edged ? i + 1 : i ? b->elems[i - 1].edged : 0;
    e->bare = e->tree && e->empty ? i + 1 : i ? b->elems[i - 1].bare : 0;
  }
}

/* Whether an edge of an inline box that is not zero is on line `l` before `an`: the start edge of a box begun before it, or
   the end edge of an empty one that does not hold it. A line box of "no inline elements with non-zero margins, padding, or
   borders", and of nothing else, does not exist (CSS 2, 9.4.2); so such an edge makes a line that a block after it breaks,
   also where the margin takes back what the border and padding add. */
static bool edge_before(const Para * p, const GLAYINLINE_Line * l, const OofAnchor * an) {
  size_t i = an->elems ? p->b.elems[an->elems - 1].edged : 0;
  while (i) {
    const Elem * e = &p->b.elems[i - 1];
    const GLAY_Box * in = glay_box_parent(an->box);
    if ((e->empty ? e->at : p->b.info[e->first].start) < l->start) {
      return false; /* and so do those before it */
    }
    if (start_edged(e)) {
      return true;
    }
    while (in && in != e->box) {
      in = glay_box_parent(in);
    }
    if (!in) {
      return true;
    }
    i = i > 1 ? p->b.elems[i - 2].edged : 0;
  }
  return false;
}

size_t glay__inline_line_content(const Para * p, const GLAYINLINE_Line * l) {
  size_t first = SIZE_MAX;
  for (size_t k = 0; k < l->run_count; k++) {
    /* (An atomic inline of no size is content all the same.) */
    if (l->runs[k].start < first && (l->runs[k].advance > 0 || p->b.info[l->runs[k].span].atom != SIZE_MAX)) {
      first = l->runs[k].start;
    }
  }
  return first;
}

bool glay__inline_oof_preceded(const Para * p, const GLAYINLINE_Line * l, const GMARK_CSS_Flow * flow, double width,
    const OofAnchor * an, double pos, size_t content) {
  double start = glay__inline_far_start(flow) ? width - l->offset - l->extent : l->offset;
  if (fabs(pos - start) > GLAY_UNIT_LEAST_PX / 2) {
    return true;
  }
  return content < an->at || edge_before(p, l, an);
}

bool glay__inline_line_beside(const GLAYINLINE_Layout * lay, size_t li) {
  /* (Outside a flow every line has the box and the segment 0.) */
  return li > 0 && li < lay->line_count && lay->lines[li].box_index == lay->lines[li - 1].box_index && lay->lines[li].segment != lay->lines[li - 1].segment;
}

size_t glay__inline_line_boxes(const GLAYINLINE_Layout * lay) {
  size_t n = 0;
  for (size_t li = 0; li < lay->line_count; li++) {
    n += !glay__inline_line_beside(lay, li);
  }
  return n;
}

bool glay__inline_line_gap(const Para * p, const GMARK_CSS_Flow * flow, const Room * room, size_t li, bool phantom, GLAY_Unit * gap,
    bool * clamped) {
  const GLAYINLINE_Layout * lay = &p->h->layout;
  size_t first = li; /* of the parts of the line */
  *gap = glay_unit_zero();
  if (p->gaps) {
    *gap = p->gaps[li];
    return true;
  }
  /* The first part of a line with something on it has it, and the others are where that is. */
  if (phantom && glay__inline_line_beside(lay, li + 1)) {
    return true;
  }
  while (glay__inline_line_beside(lay, first)) {
    if (!glay__inline_phantom(&p->b, p->h, &lay->lines[--first])) {
      return true;
    }
  }
  if (room->letter || (room->floats && !phantom)) {
    const double above = first ? glay__inline_line_block_pos(flow, lay, &lay->lines[first - 1]) + glay__inline_line_thickness(flow, &lay->lines[first - 1])
                               : p->top;
    const double at = glay__inline_line_block_pos(flow, lay, &lay->lines[li]);
    if (room->floats && room->floats->io->snap.kind) {
      /* A line on the grid is there to the unit, whatever the heights of those before it add up to. */
      GLAY_Unit from;
      if (!glay_unit_from_measure(at - room->floats->lift, gap, clamped) || !glay_unit_from_measure(above - room->floats->lift, &from, clamped)) {
        return false;
      }
      *gap = glay_unit_sub(*gap, from, clamped);
      return true;
    }
    if (at - above > GLAY_UNIT_LEAST_PX / 2) {
      return glay_unit_from_measure(at - above, gap, clamped);
    }
  }
  return true;
}

GLAY_Result glay__inline_emit_lines(Para * p, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline, GLAY_LogicalOffset origin,
    const Room * room, GLAY_FragmentBuilder * builder, const GLAY_Allocator * a, GLAY_Unit * top, Emit * em, GLAY_InlineOut * out,
    bool * clamped, GLAY_Error * error) {
  Holder * h = p->h;
  double width = glay_unit_to_px(content_inline);
  GLAY_Result r = GLAY_OK;
  size_t n = h->layout.line_count;
  const Holder * memo_of = NULL; /* glay__inline_export_axis()'s */
  double memo = 0;
  OofPlace * places = NULL;
  size_t next_oof = 0;
  GLAY_Unit below;
  if ((r = oofs_resolve(p, em, room, flow, content_inline, &places, clamped, error)) != GLAY_OK) {
    goto done;
  }
  for (size_t li = 0; li < n; li++) {
    /* A line text-fit scaled is its own paragraph's one line (glay__inline_fit_lines()); the lines after a block overflow ellipsis's
       are what it displaced and the rest (glay__inline_ellipsis_make()). */
    bool tail = li >= p->tail_after;
    Holder * lh = p->fit && p->fit[li] ? p->fit[li] : h;
    size_t idx = lh == h ? li : 0;
    const GLAYINLINE_Line * l = &lh->layout.lines[idx];
    LineView v;
    bool ph = glay__inline_phantom(&p->b, h, l), suppressed = false;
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
    if (!ph && (!glay_unit_from_measure(glay__inline_line_thickness(flow, l), &height, clamped) ||
                   !glay_unit_from_measure(li == p->ellipsis_line ? p->ellipsis_pre : glay__inline_line_thickness(flow, l), &height_pre, clamped))) {
      { r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline"); goto done; }
    }
    {
      GLAY_Unit gap;
      if (!glay__inline_line_gap(p, flow, room, li, ph, &gap, clamped)) {
        { r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed a line at a position that is not a number", "layout-inline"); goto done; }
      }
      *top = glay_unit_add(*top, gap, clamped);
      em->top_pre = glay_unit_add(em->top_pre, gap, clamped);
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
    else if (em->clamping && !ph && !glay__inline_line_beside(&h->layout, li)) {
      bool was = em->count.found;
      if (glay__inline_clamp_meet(&em->count) == CLAMP_FOUND && !was) {
        /* The clamp point: the content ends at the block-end edge of the line before it. */
        em->reach = em->prev_end_pre;
        em->clamp_end = em->prev_end;
      }
    }
    suppressed = (em->clamping && em->count.found) || tail;
    if (suppressed && !em->cut) {
      em->cut = true;
      em->cut_from = h->layout.lines[li].start;
    }
    if ((r = glay_fragment_builder_create(a, NULL, flow, &lb, error)) != GLAY_OK) {
      goto done;
    }
    {
      LineRef * ref = (LineRef *)a->calloc_fn(a->ctx, 1, sizeof *ref);
      held = ref; /* the fragment owns it; `held` is for the offsets of its text, below */
      if (!ref) {
        glay_fragment_builder_discard(lb);
        { r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory holding a line", NULL); goto done; }
      }
      ref->h = lh;
      ref->line = idx;
      ref->scale = v.scale;
      ref->suppressed = suppressed;
      ref->phantom = ph;
      gcu_atomic_size_fetch_add(&lh->refs, 1);
      glay__fragment_builder_attach(lb, ref, glay__inline_lineref_release);
      /* CSS Overflow 4, `text-overflow`: where the box clips, a mark in place of what overflows an edge whose value puts
         one. A line suppressed or with nothing on it has none. */
      if (!ph && !suppressed && em->marked &&
          (r = glay__inline_overflow_line(p, em, flow, li, lh, idx, ref, lb, error)) != GLAY_OK) {
        glay_fragment_builder_discard(lb);
        goto done;
      }
    }
    if (!ph && !suppressed) {
      /* The room left on the line before alignment, justification and group alignment, which `text-group-align` takes
         the least of (CSS Text 4): none where the content overflows. */
      GLAY_Unit left = glay_unit_zero();
      if (l->remaining > 0 && !glay_unit_from_px(l->remaining, &left, clamped)) {
        { r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "A line's remaining room is not a number", NULL); goto done; }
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
    r = glay__inline_boxes_on_line(&p->b, &v, 0, width, lb, error);
    /* The atomic inlines on it, and the initial letter. */
    for (size_t k = 0; k < l->run_count && r == GLAY_OK; k++) {
      if (p->b.info[l->runs[k].span].initial && p->b.letter.on) {
        double pos = glay__inline_line_block_pos(flow, &lh->layout, l);
        /* (Beside floats, or on a line grid, its line may be further down than the lines begin.) */
        const double from = room->floats ? room->floats->letter_top : room->first_top;
        r = p->b.letter.atomic ? glay__inline_atomic_letter_on_line(&p->b, &l->runs[k], width, from, pos, lb, error)
                               : glay__inline_letter_on_line(&p->b, &l->runs[k], p->b.letter.lines - 1, width, from, pos, lb, error);
      }
      else if (p->b.info[l->runs[k].span].atom != SIZE_MAX) {
        r = glay__inline_atom_on_line(&p->b, lh->spans, l, &l->runs[k], width, lb, error);
      }
    }
    if (r == GLAY_OK) {
      r = glay__inline_ruby_on_line(&p->b, h, &v, width, lb, error);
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
      r = glay__inline_move_relative(&p->b, p->b.env->inset_owner, lb, error);
      if (r == GLAY_OK) {
        r = glay__inline_move_runs(&p->b, p->b.env->inset_owner, held, error);
      }
      glay__fragment_builder_children_overflow(lb, &ov, clamped);
      if (!ph && l->extent > 0 &&
          glay_unit_from_measure(glay__inline_far_start(flow) ? width - l->offset - l->extent : l->offset, &tx.offset.inline_offset, clamped) &&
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
    size_t content = 0;
    bool content_known = false;
    while (places && next_oof < p->b.oof_count && (places[next_oof].line == SIZE_MAX || places[next_oof].line <= li)) {
      const OofAnchor * an = &p->b.oofs[next_oof];
      const OofPlace * pl = &places[next_oof++];
      if (pl->line == li) {
        size_t child = glay__fragment_builder_child_count(builder) - 1;
        if (!content_known) {
          content = glay__inline_line_content(p, l);
          content_known = true;
        }
        bool below = !ph && !pl->in_annotation && !pl->in_letter && glay__inline_oof_preceded(p, l, flow, width, an, pl->pos, content);
        GLAY_LogicalRect rect = pl->in_annotation ? pl->rect : glay__inline_oof_rect(an, pl->pos, content_inline, height, below, clamped);
        size_t on;
        if (ph && room->floats && li + 1 == n && !em->rest_follows) {
          /* The empty line after a last break is below what the break clears, though no line stands there. */
          rect.offset.block_offset = glay_unit_add(rect.offset.block_offset,
              glay_unit_max_of(glay_unit_sub(glay__inline_floats_cleared(room->floats), *top, clamped), glay_unit_zero()), clamped);
        }
        if (pl->in_letter && (r = glay__inline_oof_in_letter(p, an, flow, &on, &rect, clamped, error)) != GLAY_OK) {
          goto done;
        }
        if ((r = glay__inline_oof_send(p, em, an, flow, child, 0, rect, clamped, error)) != GLAY_OK) {
          goto done;
        }
      }
    }
    if (!ph && !suppressed) {
      GLAY_Unit base;
      double axis = 0;
      if ((r = glay__inline_export_axis(a, flow, lh, l, &memo_of, &memo, &axis, error)) != GLAY_OK) {
        goto done;
      }
      if (!glay_unit_from_measure(axis, &base, clamped)) {
        { r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a baseline that is not a number", "layout-inline"); goto done; }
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
    if (!ph && !suppressed) {
      em->prev_end = glay_unit_add(*top, height, clamped);
      em->prev_end_pre = glay_unit_add(em->top_pre, height_pre, clamped);
    }
    if (!glay__inline_line_beside(&h->layout, li + 1)) {
      *top = glay_unit_add(*top, height, clamped);
      em->top_pre = glay_unit_add(em->top_pre, height_pre, clamped);
    }
  }
  /* What stands below the last line, after a forced break that ends it, or on no line at all. */
  below = *top;
  if (room->floats && !em->rest_follows) {
    below = glay_unit_max_of(below, glay__inline_floats_cleared(room->floats));
  }
  for (; places && next_oof < p->b.oof_count; next_oof++) {
    const OofAnchor * an = &p->b.oofs[next_oof];
    GLAY_LogicalRect rect;
    if (places[next_oof].line == SIZE_MAX) {
      continue;
    }
    rect = glay__inline_oof_rect(an, places[next_oof].pos, content_inline, glay_unit_zero(), false, clamped);
    rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, origin.inline_offset, clamped);
    rect.offset.block_offset = glay_unit_add(origin.block_offset, below, clamped);
    if ((r = glay__inline_oof_send(p, em, an, flow, SIZE_MAX, glay__fragment_builder_child_count(builder), rect,
             clamped, error)) != GLAY_OK) {
      goto done;
    }
  }
  r = GLAY_OK;
done:
  p->b.a->free_fn(p->b.a->ctx, places);
  return r;
}
