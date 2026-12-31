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
 * The line boxes a paragraph is laid into (design.md §12): the room each line has, and the lines `text-fit` lays again.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout-inline/layout.h>

#include "../core/fragment_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <string.h>

/* The answer layout-inline gave, in layout's terms: what stopped it while it placed a float first. */
static GLAY_Result flow_failed(const Room * room, GLAYINLINE_Result lr, const GLAYINLINE_Error * ie, GLAY_Error * error) {
  return room->floats && room->floats->failed != GLAY_OK ? room->floats->failed : glay__inline_to_glay(lr, ie, error);
}

/* How far in from the start of the room the lines of `laid` have the initial letter is, floats aside. */
static double letter_inset(const Room * room, const Laid * laid) {
  const Para * p = laid->first ? laid->first : laid->rest;
  if (p && p->h->layout.line_count) {
    const GLAYINLINE_Line * l = &p->h->layout.lines[0];
    for (size_t k = 0; k < l->run_count; k++) {
      if (p->b.info[l->runs[k].span].initial) {
        double at = room->rtl ? room->width - l->runs[k].pos - room->letter->advance : l->runs[k].pos;
        return at - (room->floats ? room->floats->letter_at : 0);
      }
    }
  }
  return room->text_indent;
}

static double letter_take(const Room * room, double w) {
  /* "Subsequent lines affected by the exclusion are shortened as usual, possibly more or less than otherwise depending on the resulting
     position of the initial letter" (CSS Inline 3, "Edge Effects: Indentation and Hanging Punctuation"). */
  w = w > 0 ? w + room->letter_indent : 0;
  return w < 0 ? 0 : w > room->width ? room->width : w;
}

/* Beside the initial letter, the band `height` high at `rel` below the top of its line: what it takes of the room there, and below which
   position it takes something else (0: it is not beside the band). */
static GLAYINLINE_Result letter_band(const Room * room, double rel, double height, double * take, double * until) {
  const Letter * L = room->letter;
  const bool varies = glay__inline_letter_varies(L);
  GLAYINLINE_Error ie;
  GLAYINLINE_Result r;
  double w = 0;
  bool none;
  *take = *until = 0;
  if (!(rel < L->bottom && rel + height > L->top)) {
    return GLAYINLINE_OK;
  }
  /* layout-inline asks of an empty band too (a line of no height): the letter beside its top. */
  height = height > 0 ? height : GLAY_UNIT_LEAST_PX;
  memset(&ie, 0, sizeof ie);
  if ((r = glay__inline_letter_exclusion(L, rel, height, false, &w, &ie)) != GLAYINLINE_OK) {
    return r;
  }
  *take = letter_take(room, w);
  /* No room beside it: a line goes on below, where there is some, as one beside a float does (CSS 2 §9.5). Room beside it, which may be
     too short for what comes next: "If a shortened line box is too small to contain any content, then the line box is shifted downward
     ... until either some content fits or there are no more floats". Under `none`, `grid`, a length and `first` (all but the first
     line, which is not asked here), and for an atomic letter, the exclusion beside every band it reaches is its margin box, so that is
     below it; under `all` its outline's reach changes from band to band, and that is found a unit at a time. */
  none = *take >= room->width;
  *until = L->bottom;
  if (varies && !L->shape) {
    for (double t = rel + GLAY_UNIT_LEAST_PX; t < L->bottom; t += GLAY_UNIT_LEAST_PX) {
      if ((r = glay__inline_letter_exclusion(L, t, height, false, &w, &ie)) != GLAYINLINE_OK) {
        return r;
      }
      w = letter_take(room, w);
      if (none ? w < room->width : w != *take) {
        *until = t;
        break;
      }
    }
  }
  return varies && L->shape && none ? glay__inline_letter_lower(L, rel, height, 0, room->width - room->letter_indent, until) : GLAYINLINE_OK;
}

/* The nearer of two positions below `top`; 0 where neither is. */
static double nearer(double top, double a, double b) {
  a = a > top ? a : 0;
  b = b > top ? b : 0;
  return !(a > 0) || (b > 0 && b < a) ? b : a;
}

static GLAYINLINE_Result room_lower(void * ctx, double top, double height, double width, double * next_top);

/* The room beside an initial letter with floats round its paragraph or in it. */
static GLAYINLINE_Result letter_and_floats(LineFloats * f, const Room * room, double top, double height, GLAYINLINE_Segment * segments,
    size_t capacity, size_t * count, double * next_top) {
  double take = 0, until = 0, below = 0, lo, hi;
  if (!f->letter_ended || top <= f->letter_top) {
    *count = glay__inline_floats_letter_room(f, top, height, &segments[0].start, &segments[0].width, &below) ? 1 : 0;
    *next_top = below;
    return f->failed == GLAY_OK ? GLAYINLINE_OK : GLAYINLINE_ERR_LIMIT;
  }
  GLAYINLINE_Result r = letter_band(room, top - f->letter_top, height, &take, &until);
  if (r != GLAYINLINE_OK) {
    return r;
  }
  glay__inline_floats_room(f, top, height, &segments[0].start, &segments[0].width, &below);
  lo = segments[0].start;
  hi = lo + segments[0].width;
  if (take > 0) {
    take += f->letter_at;
    lo = !room->rtl && take > lo ? take : lo;
    hi = room->rtl && room->width - take < hi ? room->width - take : hi;
  }
  if (f->io->wrap) {
    /* The pieces of what the letter and the floats leave; with none, where there is one. */
    *next_top = 0;
    if ((r = glay__inline_floats_pieces(f, top, height, lo, hi > lo ? hi - lo : 0, segments, capacity, count)) != GLAYINLINE_OK || *count) {
      return r;
    }
    return room_lower((void *)room, top, height, 0, next_top);
  }
  *next_top = nearer(top, until > 0 ? f->letter_top + until : 0, below);
  *count = hi > lo || !(*next_top > 0) ? 1 : 0; /* (there is room somewhere below) */
  segments[0].start = lo;
  segments[0].width = hi > lo ? hi - lo : 0;
  return GLAYINLINE_OK;
}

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
  if (room->letter && room->floats) {
    return letter_and_floats(room->floats, room, top, height, segments, capacity, count, next_top);
  }
  if (room->letter && top > room->first_top) {
    double until = 0;
    GLAYINLINE_Result r = letter_band(room, top - room->first_top, height, &take, &until);
    if (r != GLAYINLINE_OK) {
      return r;
    }
    hint = until > 0 ? room->first_top + until : 0;
    if (until > 0 && take >= room->width) {
      *count = 0; /* a stretch of no width is no segment */
      *next_top = hint;
      return GLAYINLINE_OK;
    }
  }
  segments[0].start = room->rtl ? 0 : take;
  segments[0].width = room->width - take;
  *count = 1;
  if (room->floats && room->stop && !room->stop->exact && room->floats->ended != SIZE_MAX && top + height - room->floats->lift > room->stop->limit) {
    /* A line past the first that does not end in the fragmentainer is not in it, nor beside its floats, but for what goes on of them in the
       next one, which begins with the first of these lines. */
    glay__inline_floats_next_room(room->floats, top, room->stop->fits_end, &segments[0].start, &segments[0].width, &hint);
    hint = segments[0].width > 0 ? hint : 0;
  }
  else if (room->floats) {
    bool cross = glay__inline_floats_room(room->floats, top, height, &segments[0].start, &segments[0].width, &hint);
    if (!(segments[0].width > 0) && hint > 0) {
      /* No room at all: layout-inline goes to the hint before it has a piece to ask a place for. */
      const double other = hint;
      GLAYINLINE_Result r;
      hint = 0;
      if ((r = glay__inline_floats_lower(room->floats, top, height, 0, 0, &hint)) != GLAYINLINE_OK) {
        return r;
      }
      if (cross) {
        /* Not even what takes no width fits between floats that cross, as it does where they leave exactly none. */
        hint = hint > top ? hint : other;
        *count = hint > top ? 0 : 1;
      }
    }
    if (room->floats->io->wrap && segments[0].width > 0) {
      GLAYINLINE_Result r = glay__inline_floats_pieces(room->floats, top, height, segments[0].start, segments[0].width, segments, capacity, count);
      hint = 0;
      if (r == GLAYINLINE_OK && !*count) {
        r = glay__inline_floats_lower(room->floats, top, height, 0, 0, &hint);
      }
      if (r != GLAYINLINE_OK) {
        return r;
      }
    }
  }
  for (size_t i = 0; *count && i < room->shift_count; i++) {
    const LineShift * s = &room->shifts[i];
    const double half = GLAY_UNIT_LEAST_PX / 2;
    if (top >= s->top - half && top < s->bottom - half) {
      const double by = s->by < segments[0].width ? s->by : segments[0].width;
      segments[0].width -= by;
      segments[0].start += room->upward ? by : 0;
      break;
    }
  }
  *next_top = hint;
  return GLAYINLINE_OK;
}

/* Where a line goes that needs `width` and does not fit at `top`. Beside an initial letter it is where
   its exclusion ends, but under `all`, whose shape is another in every band. */
static GLAYINLINE_Result room_lower(void * ctx, double top, double height, double width, double * next_top) {
  const Room * room = (const Room *)ctx;
  if (room->letter && room->floats) {
    LineFloats * f = room->floats;
    double take = 0, until = 0, to = top;
    GLAYINLINE_Result r;
    if (!f->letter_ended || top <= f->letter_top) {
      return glay__inline_floats_lower(f, top, height > room->letter->bottom ? height : room->letter->bottom, width, 0, next_top);
    }
    if ((r = letter_band(room, top - f->letter_top, height, &take, &until)) != GLAYINLINE_OK ||
        (r = glay__inline_floats_lower(f, top, height, width, take > 0 ? f->letter_at + take : 0, &to)) != GLAYINLINE_OK) {
      return r;
    }
    if (until > 0 && room->letter->shape && glay__inline_letter_varies(room->letter) &&
        (r = glay__inline_letter_lower(room->letter, top - f->letter_top, height, width, room->width - f->letter_at - room->letter_indent, &until)) != GLAYINLINE_OK) {
      return r;
    }
    to = nearer(top, to, until > 0 ? f->letter_top + until : 0);
    *next_top = to > 0 ? to : top;
    return GLAYINLINE_OK;
  }
  if (room->letter) {
    double rel = top - room->first_top;
    *next_top = top;
    if (!(rel > 0) || !(rel < room->letter->bottom)) {
      return GLAYINLINE_OK;
    }
    if (glay__inline_letter_varies(room->letter)) {
      GLAYINLINE_Result r = glay__inline_letter_lower(room->letter, rel, height, width, room->width - room->letter_indent, next_top);
      *next_top += room->first_top;
      return r;
    }
    *next_top = room->first_top + room->letter->bottom;
    return GLAYINLINE_OK;
  }
  return glay__inline_floats_lower(((const Room *)ctx)->floats, top, height, width, 0, next_top);
}

/* Of the lines of `l`, how many ended at hyphenation points one after another up to its last (a line with a hyphen run;
   GLAYINLINE_ParagraphOptions::hyphenate_limit_lines): GLAYINLINE_FlowOptions::hyphenated_lines_before for a flow that
   goes on after them. */
size_t glay__inline_hyphen_run(const GLAYINLINE_Layout * l) {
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

/* What layout-inline tells of the flow: its floats, and the end of each line. */
static GLAYINLINE_Result room_event(void * ctx, const GLAYINLINE_FlowEvent * event, GLAYINLINE_FlowAnswer * answer) {
  Room * room = (Room *)ctx;
  LineStop * s = room->stop;
  if (room->floats) {
    GLAYINLINE_Result r = glay__inline_floats_event(ctx, event, answer);
    if (r != GLAYINLINE_OK) {
      return r;
    }
  }
  if (s && event->kind == GLAYINLINE_FLOW_EVENT_LINE_END) {
    const size_t n = s->base + event->box;
    if (event->box == 1) {
      s->began = s->start;
      s->fits = s->fits < s->base ? s->fits : s->base; /* (a flow may be laid more than once) */
    }
    if (s->fits + 1 == n && event->top <= s->limit && !(room->floats && s->began >= room->floats->barred)) {
      s->fits = n;
      s->fits_end = event->top;
    }
    s->began = event->end;
    /* (One that ends the text ends the flow, which may add an empty line after a last break; a flow told to end after that
       line adds none, and the empty one is left for the flow that goes on.) */
    s->stopped = answer->stop = (event->end < s->length || s->exact) && glay__inline_stops(s, n, event->top);
  }
  return GLAYINLINE_OK;
}

/* Where a line goes that is broken and measured: down to the line grid. */
static GLAYINLINE_Result room_snap(void * ctx, double top, double height, double baseline, double * next_top) {
  (void)height;
  return glay__inline_floats_snap(((const Room *)ctx)->floats, top, baseline, next_top);
}

static GLAY_Result lay_once(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error) {
  GLAYINLINE_FlowOptions fo;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr = GLAYINLINE_OK; /* the call's own result: a failure is not always recorded in `ie` */
  memset(&ie, 0, sizeof ie);
  memset(&fo, 0, sizeof fo);
  memset(out, 0, sizeof *out);
  fo.boxes = room_box;
  fo.container_width = room->width == GLAYINLINE_UNBOUNDED ? 0 : room->width;
  fo.ctx = room;
  fo.max_segments = room->floats && room->floats->io->wrap ? GLAYINLINE_SEGMENTS_MAX : 0;
  fo.top = top;
  fo.policy = GLAYINLINE_FLOW_PROGRESS;
  fo.balance_heights = true; /* (CSS balances lines of any heights: this flow may be asked for a box twice.) */
  if (room->stop) {
    room->stop->base = room->stop->fits = 0;
    room->stop->fits_end = top;
    room->stop->stopped = false;
    room->stop->start = room->from;
    fo.on_event = room_event;
    fo.fragment = room->fragment;
  }
  fo.line_ends = room->ends;
  fo.line_end_count = room->end_count;
  if (room->floats) {
    fo.anchors = room->floats->anchors;
    fo.anchor_count = room->floats->io->count;
    fo.on_event = room_event;
    fo.lower = room_lower;
    fo.snap = room->floats->io->snap.kind ? room_snap : NULL;
    room->floats->ended = SIZE_MAX;
    room->floats->start = room->from;
    room->floats->letter_rtl = room->rtl;
    room->floats->letter_indent = room->letter_indent;
    room->floats->text_indent = room->text_indent;
    GLAY_Result r = glay__inline_floats_restart(room->floats, error);
    if (r != GLAY_OK) {
      return r;
    }
    fo.anchors += room->floats->above;
    fo.anchor_count -= room->floats->above;
    room->floats->letter_ended = false;
  }
  if (room->letter && room->letter->shape) {
    fo.lower = room_lower;
  }
  if (room->floats && room->floats->clear) {
    fo.top = glay__inline_floats_first(room->floats, top);
  }
  room->first_top = fo.top;
  room->started = false;
  /* After a multi-line initial letter's lines before its last, from the letter, its last line being the first line
     (glay__inline_letter_only_make()). */
  fo.start_byte = o->start_byte = room->from;
  fo.line_base = o->line_base = room->lines_before;
  fo.hyphenated_lines_before = o->hyph_before = room->hyphens_before;
  o->end_byte = 0;
  o->after_break = room->after_break;
  o->top = top;
  if (f) {
    f->start_byte = room->from;
    f->end_byte = f->line_base = f->hyph_before = 0;
    f->after_break = false;
    f->top = top;
  }
  if (!f) {
    /* Lines that only the width and the direction decide are shared between paragraphs alike (inline_share.c). They are laid
       from the top: only floats and an initial letter begin them lower. */
    const bool plain = !room->floats && !room->stop && !room->end_count && !room->letter && !room->shift_count && !room->from &&
        !room->lines_before && !room->hyphens_before && fo.top == 0;
    GLAY_InlineEnv * env = o->b.env;
    if (plain && glay__inline_lines_take(env, o->h, room->width, room->rtl)) {
      if (o->h->layout.clamped) {
        *o->b.clamped = true;
      }
    }
    else {
      if ((lr = glay__inline_lay_boxes(&o->b, o->h->paragraph, &fo, &o->h->layout, &ie)) != GLAYINLINE_OK) {
        return flow_failed(room, lr, &ie, error);
      }
      o->h->laid_out = true;
      if (plain) {
        glay__inline_lines_offer(env, o->h, room->width, room->rtl);
      }
    }
    out->rest = o;
  }
  else {
    /* CSS Pseudo 4, 2.4: the first line in its own style, as long as it is in that style. layout-inline chooses where it
       stops (greedy, or with the ordinary paragraph's balance or pretty), and the ordinary paragraph goes on from there
       as its second line. */
    size_t stop = 0;
    if (room->end_count) {
      stop = room->ends[0];
    }
    else if ((lr = glayinline_first_line_stop(f->h->paragraph, o->h->paragraph, &fo, &stop, &ie)) != GLAYINLINE_OK) {
      return flow_failed(room, lr, &ie, error);
    }
    else if (room->floats) {
      /* Choosing the stop laid lines, which met floats and placed what they met: the lines that are kept start as it did. */
      GLAY_Result r = glay__inline_floats_restart(room->floats, error);
      if (r != GLAY_OK) {
        return r;
      }
      room->floats->ended = SIZE_MAX;
      room->floats->letter_ended = false;
      room->started = false;
      if (room->stop) {
        room->stop->base = room->stop->fits = 0;
        room->stop->fits_end = top;
        room->stop->stopped = false;
        room->stop->start = room->from;
      }
    }
    if (stop >= f->b.length || stop <= room->from) {
      if ((lr = glay__inline_lay_boxes(&f->b, f->h->paragraph, &fo, &f->h->layout, &ie)) != GLAYINLINE_OK) {
        return flow_failed(room, lr, &ie, error);
      }
      f->h->laid_out = true;
      out->first = f;
    }
    else {
      GLAYINLINE_FlowOptions ff = fo;
      ff.end_byte = stop;
      ff.line_ends = NULL;
      ff.line_end_count = 0;
      f->end_byte = stop;
      if ((lr = glay__inline_lay_boxes(&f->b, f->h->paragraph, &ff, &f->h->layout, &ie)) != GLAYINLINE_OK) {
        return flow_failed(room, lr, &ie, error);
      }
      f->h->laid_out = true;
      out->first = f;
      if (f->h->layout.stopped_by_budget) {
        return glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
      }
      if (room->stop) {
        if (room->stop->stopped) {
          return GLAY_OK;
        }
        room->stop->base = glay__inline_line_boxes(&f->h->layout);
        room->stop->start = stop;
      }
      if (room->end_count) {
        fo.line_ends = room->end_count > 1 ? room->ends + 1 : NULL;
        fo.line_end_count = room->end_count - 1;
      }
      fo.start_byte = stop;
      fo.line_base = glay__inline_line_boxes(&f->h->layout);
      fo.hyphenated_lines_before = glay__inline_hyphen_run(&f->h->layout);
      /* Below the first line's paragraph's lines: their block sizes after the top (in a column layout-inline's x is not
         the flow's block position; it is measured from the paragraph's far edge in vertical-rl). */
      fo.top = top;
      for (size_t k = 0; k < f->h->layout.line_count; k++) {
        fo.top += glay__inline_line_thickness(o->b.flow, &f->h->layout.lines[k]);
      }
      o->top = fo.top;
      if (room->floats) {
        /* (Floats may have pushed it down, and a break that ends it may clear some.) */
        o->top = room->floats->bottom;
        fo.top = room->floats->next;
      }
      o->start_byte = fo.start_byte;
      o->line_base = fo.line_base;
      o->hyph_before = fo.hyphenated_lines_before;
      o->after_break = f->h->layout.line_count && f->h->layout.lines[f->h->layout.line_count - 1].last;
      if ((lr = glay__inline_lay_boxes(&o->b, o->h->paragraph, &fo, &o->h->layout, &ie)) != GLAYINLINE_OK) {
        return flow_failed(room, lr, &ie, error);
      }
      o->h->laid_out = true;
      out->rest = o;
    }
  }
  if ((out->first && out->first->h->layout.stopped_by_budget) || (out->rest && out->rest->h->layout.stopped_by_budget)) {
    return glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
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
    if (!(fh = glay__inline_holder_new(a))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
    }
    fh->text = h->text;
    fh->text_length = h->text_length;
    fh->objects = h->objects;
    fh->decos = h->decos;
    fh->deco_start = h->deco_start;
    fh->deco_spans = h->deco_spans;
    fh->span_boxes = h->span_boxes;
    fh->span_box_count = h->span_box_count;
    fh->base = h->base ? h->base : h;
    gcu_atomic_size_fetch_add(&fh->base->refs, 1);
    if (!(fh->spans = (GLAYINLINE_TextSpan *)a->calloc_fn(a->ctx, p->b.count + 1, sizeof *fh->spans))) {
      glay__inline_holder_release(fh);
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
    }
    memcpy(fh->spans, h->spans, p->b.count * sizeof *fh->spans);
    for (size_t i = 0; i < p->b.count; i++) {
      if (!fh->spans[i].style.inline_object) {
        fh->spans[i].style.size *= f;
        if (fh->spans[i].style.letter_spacing_scales) fh->spans[i].style.letter_spacing *= f;
        if (fh->spans[i].style.word_spacing_scales) fh->spans[i].style.word_spacing *= f;
      }
    }
    fh->strut = &fh->spans[p->b.count].style;
    *fh->strut = *h->strut;
    fh->strut->size *= f;
    po.strut_style = fh->strut;
    if (h->box_count) {
      if (!(fh->boxes = (GLAYINLINE_InlineBox *)a->calloc_fn(a->ctx, h->box_count, sizeof *fh->boxes))) {
        glay__inline_holder_release(fh);
        return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory laying a line again at its text-fit factor", NULL);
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
      glay__inline_holder_release(fh);
      return glay__inline_to_glay(lr, &ie, error);
    }
    glay__inline_paragraph_made(&p->b, fh->paragraph);
    memset(&fo, 0, sizeof fo);
    fo.boxes = room_box;
    fo.container_width = room->width == GLAYINLINE_UNBOUNDED ? 0 : room->width;
    fo.ctx = room;
    fo.top = l->box.y;
    fo.start_byte = l->start;
    fo.end_byte = l->end >= p->b.length ? 0 : l->end;
    fo.line_base = p->line_base + li;
    /* No GLAYINLINE_FlowOptions::hyphenated_lines_before: the line ends where the paragraph, under its
       hyphenate-limit-lines, ended it, and a count could only forbid that end, which the paragraph already kept. */
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    if ((lr = glay__inline_lay_boxes(&p->b, fh->paragraph, &fo, &fh->layout, &ie)) != GLAYINLINE_OK) {
      glay__inline_holder_release(fh);
      return glay__inline_to_glay(lr, &ie, error);
    }
    fh->laid_out = true;
    if (fh->layout.stopped_by_budget) {
      glay__inline_holder_release(fh);
      return glay__inline_fail(error, GLAY_ERR_LIMIT, "layout-inline ran out of its budget laying a paragraph out", "layout-inline");
    }
    /* A last line that ends at a forced break has an empty line after it, which this flow, to the paragraph's end, makes
       again; it is the paragraph's next line, and not a wrap. */
    if (fh->layout.line_count == 1 || (fh->layout.line_count == 2 && fh->layout.lines[1].start >= l->end)) {
      *out = fh;
      return GLAY_OK;
    }
    glay__inline_holder_release(fh);
    *factor = f * 0.999;
  }
  return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline did not set a text-fit line on one line at its factor", "layout-inline");
}

/* lay_once(), with the first line in the ::first-line's style (`f`) only where it is the block's first formatted line. MathML Core, "CSS
   styling": elements whose display is `block math` or `inline math` "do not contribute a first formatted line ... to their ancestors",
   so a line with nothing but formulas on it is none, and is laid out as any other. Neither pinned browser does so yet;
   web-platform-tests holds it (mathml/relations/css-styling/first-line-first-letter-pseudo-elements-003). */
static GLAY_Result lay_first(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error) {
  const GLAY_Result r = lay_once(o, f, room, top, out, error);
  if (r != GLAY_OK || !out->first || !f->h->layout.line_count || !glay__inline_only_math(&f->b, f->h, &f->h->layout.lines[0])) {
    return r;
  }
  for (int i = 0; i < 2; i++) {
    Para * p = i ? out->rest : out->first;
    if (p) {
      glay__inline_lines_drop(p->h);
    }
  }
  return lay_once(o, NULL, room, top, out, error);
}

static GLAY_Result lay_paragraphs(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error) {
  GLAY_Result r;
  double inset;
  room->letter_indent = room->text_indent;
  if ((r = lay_first(o, f, room, top, out, error)) != GLAY_OK || !room->letter || (inset = letter_inset(room, out)) == room->letter_indent) {
    return r;
  }
  /* The first line's alignment moves the letter as an indent does, and what is beside it below that line with it. Where the first line is
     does not depend on that: once more is enough. */
  room->letter_indent = inset;
  if ((out->first ? out->first->h->layout.line_count : 0) + (out->rest ? out->rest->h->layout.line_count : 0) < 2) {
    if (room->floats) {
      room->floats->letter_indent = inset;
    }
    return GLAY_OK;
  }
  for (int i = 0; i < 2; i++) {
    Para * p = i ? out->rest : out->first;
    if (p) {
      glay__inline_lines_drop(p->h);
    }
  }
  return lay_first(o, f, room, top, out, error);
}

GLAY_Result glay__inline_lay_paragraphs(Para * o, Para * f, Room * room, double top, Laid * out, GLAY_Error * error) {
  for (int round = 0;; round++) {
    const GLAY_Result r = lay_paragraphs(o, f, room, top, out, error);
    if (r != GLAY_OK || !room->floats || !glay__inline_floats_parts(room->floats, out, round)) {
      return r;
    }
    glay__inline_unlay(out);
  }
}

/* CSS Text 5 `text-fit` on the block container `cs`, measured on `p`, one of its paragraphs as glay__inline_lay_paragraphs() laid it:
   each line's factor from layout-inline (`p->factor`, `*on` true; false where text-fit is off), measured on the paragraph
   laid without justification in the same flow (a justified line has used its room). Off where the room depends on the
   block position (glay__inline_fit_lines()). */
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
  if (!glay__text_fit(&env->t, cs, &mode, &scope, &limit) || !n || !p->b.count) {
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
    fo.container_width = room->width == GLAYINLINE_UNBOUNDED ? 0 : room->width;
    fo.ctx = room;
    fo.top = p->top;
    fo.start_byte = p->start_byte;
    fo.end_byte = p->end_byte;
    fo.line_base = p->line_base;
    fo.hyphenated_lines_before = p->hyph_before;
    fo.policy = GLAYINLINE_FLOW_PROGRESS;
    if ((lr = glayinline_paragraph_create(h->text, p->b.length, h->spans, p->b.count, &po, a, &plain, &ie)) != GLAYINLINE_OK) {
      return glay__inline_to_glay(lr, &ie, error);
    }
    glay__inline_paragraph_made(&p->b, plain);
    if ((lr = glay__inline_lay_boxes(&p->b, plain, &fo, &plain_layout, &ie)) != GLAYINLINE_OK) {
      glayinline_paragraph_free(plain);
      return glay__inline_to_glay(lr, &ie, error);
    }
    if (plain_layout.line_count != n) {
      r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline broke a paragraph's lines differently without justification", "layout-inline");
      goto done;
    }
    mp = plain;
    ml = &plain_layout;
  }
  if (!(p->factor = (double *)a->calloc_fn(a->ctx, n, sizeof *p->factor)) ||
      !(p->fit = (Holder **)a->calloc_fn(a->ctx, n, sizeof *p->fit))) {
    r = glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory fitting a paragraph's lines", NULL);
    goto done;
  }
  p->fit_count = n;
  if ((lr = glayinline_layout_text_fit(mp, ml, mode,
           scope == GLAYINLINE_TEXT_FIT_CONSISTENT ? GLAYINLINE_TEXT_FIT_PER_LINE_ALL : scope, limit, p->factor, n, &count)) != GLAYINLINE_OK) {
    r = glay__inline_to_glay(lr, &ie, error);
    goto done;
  }
  if (count != n) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a text-fit factor count other than the line count", "layout-inline");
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
    if (p->factor[li] == 1 || !(p->factor[li] > 0) || l->start >= l->end || glay__inline_phantom(&p->b, h, l)) {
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

GLAY_Result glay__inline_fit_lines(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * cs, const Laid * laid, Room * room,
    GLAY_Error * error) {
  Para * ps[2] = {laid->first, laid->rest};
  bool on[2] = {false, false};
  GLAYINLINE_TextFitScope scope = GLAYINLINE_TEXT_FIT_CONSISTENT;
  double least = INFINITY, limit = 0;
  GLAYINLINE_TextFitMode mode;
  Room plain = *room, * const outer = room;
  GLAY_Result r;
  if (!glay__text_fit(&env->t, cs, &mode, &scope, &limit)) {
    return GLAY_OK;
  }
  /* "If any feature is active that would cause the inline size of the line box to change based on its block-axis position
     (such as float or initial-letter), scaling is disabled for the block" (CSS Text 5, `text-fit`): a float that ends below
     the top of the lines is one, whether or not they reach it, since scaled lines reach another way. */
  if (room->fit < 0) {
    return GLAY_OK;
  }
  if (room->letter || (room->floats && glay__inline_floats_below(room->floats))) {
    room->fit = -1; /* also of the lines in later fragments, which are not beside it */
    return GLAY_OK;
  }
  plain.floats = NULL;
  room = &plain;
  for (int i = 0; i < 2; i++) {
    if (ps[i] && (r = fit_measure(env, cs, ps[i], room, &scope, &on[i], error)) != GLAY_OK) {
      return r;
    }
  }
  if (scope == GLAYINLINE_TEXT_FIT_CONSISTENT) {
    for (int i = 0; i < 2; i++) {
      for (size_t li = 0; on[i] && li < ps[i]->fit_count; li++) {
        /* (A line treated as not existing, as what follows a last forced break is, is no line box to be scaled.) */
        if (!glay__inline_phantom(&ps[i]->b, ps[i]->h, &ps[i]->h->layout.lines[li])) {
          least = ps[i]->factor[li] < least ? ps[i]->factor[li] : least;
        }
      }
    }
    if (outer->fit > 0) {
      least = outer->fit; /* the lines are not all here */
    }
    else if (on[0] || on[1]) {
      outer->fit = least;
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
