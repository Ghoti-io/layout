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
 * Floats in a paragraph and beside it (design.md §12, "Floats"): the room they leave each line, where the paragraph's own go
 * as its lines are laid (CSS 2 §9.5.1), and `clear` on a forced break. layout-inline says when a line meets one
 * (GLAYINLINE_FlowOptions::anchors); the answers here are given in its px along the lines and across them, and kept in the
 * block formatting context's units.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "exclusion.h"
#include "float_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <math.h>
#include <string.h>

/* The block position `at` of the flow, in the context. */
static GLAY_Unit in_context(const LineFloats * f, double at) {
  GLAY_Unit u = glay_unit_zero();
  if (!glay_unit_from_measure(at - f->lift, &u, f->clamped)) {
    *f->clamped = true;
  }
  return glay_unit_add(f->io->content.offset.block_offset, u, f->clamped);
}

/* And back. */
static double in_flow(const LineFloats * f, GLAY_Unit at) {
  return glay_unit_to_px(at) - glay_unit_to_px(f->io->content.offset.block_offset) + f->lift;
}

static GLAY_Unit content_end(const LineFloats * f) {
  return glay_unit_add(f->io->content.offset.inline_offset, f->io->content.size.inline_size, f->clamped);
}

bool glay__inline_floats_reach(const GLAY_InlineFloats * io, GLAY_Unit size, bool * clamped) {
  GLAY_ExclusionRoom room;
  if (!io->before) {
    return false;
  }
  glay__exclusions_line_room(io->before, io->content.offset.block_offset, size, &room, NULL);
  return glay_unit_cmp(room.start, io->content.offset.inline_offset) > 0 ||
         glay_unit_cmp(room.end, glay_unit_add(io->content.offset.inline_offset, io->content.size.inline_size, clamped)) < 0;
}

/* The breaks of `p` with `clear` on them, in the order of the text. */
static GLAY_Result find_clears(LineFloats * f, const Para * p, GLAY_Error * error) {
  size_t cap = 0;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < p->b.count; i++) {
    unsigned sides = p->b.info[i].brk ? glay__box_break_clear(p->b.info[i].box) : 0;
    if (!sides) {
      continue;
    }
    f->clears = (BreakClear *)glay__inline_grow(f->a, f->clears, &cap, f->clear_count + 1, sizeof *f->clears, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    f->clears[f->clear_count].start = p->b.info[i].start;
    f->clears[f->clear_count].end = p->b.info[i].end;
    f->clears[f->clear_count++].sides = sides;
  }
  return GLAY_OK;
}

/* Where the text meets each float. */
static GLAY_Result find_anchors(LineFloats * f, const Para * p, GLAY_Error * error) {
  size_t n = 0, e = 0, begun = 0;
  for (size_t k = 0; k < p->b.oof_count; k++) {
    const OofAnchor * an = &p->b.oofs[k];
    GLAYINLINE_FlowAnchor * at;
    if (!glay__box_floats(an->box)) {
      continue;
    }
    if (n >= f->io->count || f->io->floats[n].box != an->box || !f->io->floats[n].fragment) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A float in text its block container did not lay out", NULL);
    }
    /* The paragraph's boxes are in document order, and `begun` counts those begun before the float. */
    for (; e < an->elems; e++) {
      begun = p->b.elems[e].tree > begun ? p->b.elems[e].tree : begun;
    }
    at = &f->anchors[n++];
    at->offset = an->at;
    at->box = glay__inline_oof_tree_box(p, an);
    at->boxes_before = begun > at->box ? begun : at->box;
  }
  if (n != f->io->count) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A float in text the paragraph did not meet", NULL);
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_floats_begin(LineFloats * f, GLAY_InlineFloats * io, const Para * p, const GMARK_CSS_Flow * flow,
    const GLAY_Allocator * a, bool * clamped, GLAY_Error * error) {
  GLAY_Result r;
  memset(f, 0, sizeof *f);
  f->io = io;
  f->a = a;
  f->clamped = clamped;
  f->error = error;
  f->flow = flow;
  f->far = glay__inline_far_start(flow);
  f->space = io->before ? glay_exclusions_ref(io->before) : NULL;
  f->ended = SIZE_MAX;
  f->under = f->under_now = SIZE_MAX;
  f->hold = SIZE_MAX;
  f->stays = glay__is_keyword(gmark_css_computed_root(p->b.root_style, p->b.env->p.text_wrap_mode), "nowrap");
  if ((r = find_clears(f, p, error)) != GLAY_OK || !io->count) {
    return r;
  }
  f->anchors = (GLAYINLINE_FlowAnchor *)a->calloc_fn(a->ctx, io->count, sizeof *f->anchors);
  f->places = (LineFloat *)a->calloc_fn(a->ctx, io->count, sizeof *f->places);
  if (!f->anchors || !f->places) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing a paragraph's floats", NULL);
  }
  return find_anchors(f, p, error);
}

/* The floats from the `from`th on have no place. */
static void take_back(LineFloats * f, size_t from) {
  for (; f->placed > from; f->placed--) {
    LineFloat * at = &f->places[f->placed - 1];
    glay_exclusions_unref(f->space);
    f->space = at->before;
    at->before = NULL;
  }
}

GLAY_Result glay__inline_floats_again(LineFloats * f, const Para * p, GLAY_Error * error) {
  GLAY_Result r;
  take_back(f, 0);
  f->a->free_fn(f->a->ctx, f->clears);
  f->clears = NULL;
  f->clear_count = 0;
  f->under = f->under_now = SIZE_MAX;
  if ((r = find_clears(f, p, error)) != GLAY_OK || !f->io->count) {
    return r;
  }
  return find_anchors(f, p, error);
}

/* Whether the line being laid stays beside the floats whatever its content takes. */
static bool line_stays(const LineFloats * f) {
  return f->stays || (f->hold != SIZE_MAX && (f->ended == SIZE_MAX ? f->start : f->ended) == f->hold);
}

void glay__inline_floats_free(LineFloats * f) {
  if (!f->a) {
    return;
  }
  for (size_t i = 0; i < f->placed; i++) {
    glay_exclusions_unref(f->places[i].before);
  }
  glay_exclusions_unref(f->space);
  f->a->free_fn(f->a->ctx, f->clears);
  f->a->free_fn(f->a->ctx, f->anchors);
  f->a->free_fn(f->a->ctx, f->places);
  memset(f, 0, sizeof *f);
}

/* What a place a line is tried in counts for in `max_shape_steps`, beyond the search for it: the line is broken there again. */
#define LOWER_COST 64

GLAYINLINE_Result glay__inline_floats_lower(LineFloats * f, double top, double height, double width, double * next_top) {
  GLAY_LogicalSize line = {glay_unit_zero(), glay_unit_zero()};
  GLAY_Unit from = in_context(f, top), next;
  size_t steps = 0;
  bool found;
  if (line_stays(f)) {
    return GLAYINLINE_OK;
  }
  if (!glay_unit_from_measure(height, &line.block_size, f->clamped) || !glay_unit_from_measure(width, &line.inline_size, f->clamped)) {
    *f->clamped = true;
  }
  f->io->reads = true;
  found = glay__exclusions_line_fit(f->space, from, &f->io->content, line,
      (size_t)(f->io->shape_steps < f->io->limits->max_shape_steps ? f->io->limits->max_shape_steps - f->io->shape_steps : 0), &next, &steps);
  f->io->steps += steps;
  f->io->shape_steps += steps + LOWER_COST;
  if (!found) {
    f->failed = glay__inline_fail(f->error, GLAY_ERR_LIMIT, "Finding where a line fits beside a float's shape took too much work", "max_shape_steps");
    return GLAYINLINE_ERR_LIMIT;
  }
  if (glay_unit_cmp(next, from) > 0) {
    *next_top = in_flow(f, next);
  }
  return GLAYINLINE_OK;
}

bool glay__inline_floats_room(LineFloats * f, double top, double height, double * start, double * width, double * below) {
  GLAY_Unit from = f->io->content.offset.inline_offset, to = content_end(f), size = glay_unit_zero();
  GLAY_ExclusionRoom room;
  double full = glay_unit_to_px(f->io->content.size.inline_size), lo = 0, hi = full;
  bool cross, stays = line_stays(f);
  if (!glay_unit_from_measure(height, &size, f->clamped)) {
    *f->clamped = true;
  }
  glay__exclusions_line_room(f->space, in_context(f, top), size, &room, &f->io->steps);
  if (glay_unit_cmp(room.start, from) > 0) {
    lo = glay_unit_to_px(glay_unit_sub(stays ? room.start : glay_unit_min_of(room.start, to), from, f->clamped));
    f->io->reads = true;
  }
  if (glay_unit_cmp(room.end, to) < 0) {
    hi = glay_unit_to_px(glay_unit_sub(stays ? room.end : glay_unit_max_of(room.end, from), from, f->clamped));
    f->io->reads = true;
  }
  if (f->far != f->io->frame.mirrored) {
    /* layout-inline measures along the line from the other side than the context does. */
    double was = lo;
    lo = full - hi;
    hi = full - was;
  }
  cross = hi < lo;
  if (cross && stays) {
    /* Where the floats at the line's start end, however far that is. */
    if (f->far) {
      lo = hi;
    }
    else {
      hi = lo;
    }
  }
  else if (cross) {
    /* No room at all, between floats that cross: a line goes below them, and a static position, which CSS 2 §10.3.7 lets a
       user agent guess, is the start of the content box. */
    lo = hi = f->far ? full : 0;
  }
  *start = lo;
  *width = hi - lo;
  /* Where the room is another: what does not fit here is tried there (CSS 2 §9.5). */
  *below = !stays && (lo > 0 || hi < full) && glay_unit_cmp(room.same_to, glay_unit_max()) < 0
               ? in_flow(f, room.same_to) + GLAY_UNIT_LEAST_PX
               : 0;
  return cross;
}

static GLAY_Result place(LineFloats * f, size_t i, double top, const GLAYINLINE_FlowEvent * beside, bool * placed) {
  const GLAY_InlineFloat * fl = &f->io->floats[i];
  GLAY_ExclusionSpace * after = NULL;
  GLAY_FloatPlace p;
  GLAY_Exclusion put;
  GLAY_Unit above;
  GLAY_Result r;
  memset(&p, 0, sizeof p);
  p.side = fl->side;
  p.clear = fl->clear;
  /* Where `text-box-trim` puts the line above the content box, the room the float takes begins at that box (rule 4 of
     §9.5.1), and the float itself is drawn that much higher, "aligned with the top of the current line box" (§9.5): both
     pinned browsers do that. */
  p.top = glay_unit_max_of(in_context(f, top), f->io->content.offset.block_offset);
  above = glay_unit_sub(p.top, in_context(f, top), f->clamped);
  p.inline_start = f->io->content.offset.inline_offset;
  p.inline_end = content_end(f);
  p.size = glay__float_margin_box(glay_fragment_size_in(fl->fragment, f->flow), &fl->margins, f->clamped);
  p.mirrored = f->io->frame.mirrored;
  glay__float_position(f->space, &p, &put, &f->io->steps, f->clamped);
  put.shape = fl->shape;
  if (beside) {
    /* "If there is not enough horizontal room for the float, it is shifted downward until either it fits or there are no more
       floats present" (§9.5): beside what is on the line before it, or below the line. */
    double outer = glay_unit_to_px(p.size.inline_size);
    if (glay_unit_cmp(put.rect.offset.block_offset, p.top) != 0 || beside->used > beside->room || beside->used + outer > beside->room) {
      return GLAY_OK;
    }
  }
  if (i != f->placed) {
    return glay__inline_fail(f->error, GLAY_ERR_INTERNAL, "A paragraph's floats were met out of order", "layout-inline");
  }
  if ((r = glay__float_add(f->io->limits, f->a, f->space, &put, &after, f->error)) != GLAY_OK) {
    return r;
  }
  f->places[i].before = f->space;
  f->places[i].box = put.rect;
  f->places[i].box.offset.block_offset = glay_unit_sub(put.rect.offset.block_offset, above, f->clamped);
  f->space = after;
  f->placed++;
  *placed = true;
  return GLAY_OK;
}

/* The line that ends at byte `end` is done: what is after a break that clears starts below the floats it clears (§9.5.2). */
static double line_ended(LineFloats * f, size_t end, double top) {
  size_t lo = 0, hi = f->clear_count;
  if (f->ended == end && top >= f->next) {
    return top; /* the empty line after a last break: no line here */
  }
  f->ended = end;
  f->bottom = f->next = top;
  f->under = f->under_now;
  f->under_now = SIZE_MAX;
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    if (f->clears[mid].end < end) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  if (lo < f->clear_count && f->clears[lo].start < end) {
    GLAY_Unit to = glay__exclusions_end(f->space, f->clears[lo].sides);
    f->sides = f->clears[lo].sides;
    f->io->reads = true;
    if (glay_unit_cmp(to, in_context(f, top)) > 0) {
      f->next = in_flow(f, to);
    }
  }
  return f->next;
}

GLAYINLINE_Result glay__inline_floats_event(void * ctx, const GLAYINLINE_FlowEvent * event, GLAYINLINE_FlowAnswer * answer) {
  LineFloats * f = ((Room *)ctx)->floats;
  bool placed = false;
  GLAY_Result r = GLAY_OK;
  f->io->steps++;
  switch (event->kind) {
    case GLAYINLINE_FLOW_EVENT_MET:
      r = place(f, event->anchor, event->top, event->leading ? NULL : event, &placed);
      answer->placed = placed;
      break;
    case GLAYINLINE_FLOW_EVENT_BELOW:
      f->under_now = f->under_now < event->anchor ? f->under_now : event->anchor;
      r = place(f, event->anchor, event->top, NULL, &placed);
      break;
    case GLAYINLINE_FLOW_EVENT_DROPPED:
      f->under_now = SIZE_MAX;
      take_back(f, event->anchor);
      break;
    case GLAYINLINE_FLOW_EVENT_LINE_END:
      answer->next_top = line_ended(f, event->end, event->top);
      break;
  }
  f->failed = r;
  return r == GLAY_OK ? GLAYINLINE_OK : GLAYINLINE_ERR_LIMIT;
}

bool glay__inline_floats_below(LineFloats * f) {
  GLAY_Unit end = glay__exclusions_end(f->space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END);
  f->io->reads = true;
  return f->io->count || glay_unit_cmp(end, f->io->content.offset.block_offset) > 0;
}

GLAY_Result glay__inline_floats_trim_end(LineFloats * f, double trim) {
  size_t end = f->placed;
  if (trim == 0 || f->under >= end) {
    return GLAY_OK;
  }
  take_back(f, f->under);
  for (size_t i = f->under; i < end; i++) {
    bool placed = false;
    GLAY_Result r = place(f, i, f->bottom - trim, NULL, &placed);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (f->next > f->bottom) {
    f->next = in_flow(f, glay__exclusions_end(f->space, f->sides));
  }
  return GLAY_OK;
}

GLAY_Unit glay__inline_floats_cleared(const LineFloats * f) {
  return f->ended != SIZE_MAX && f->next > f->bottom
             ? glay_unit_sub(in_context(f, f->next), f->io->content.offset.block_offset, f->clamped)
             : glay_unit_min();
}

GLAY_Result glay__inline_floats_emit(const Para * p, LineFloats * f, bool clamped, size_t cut, GLAY_FragmentBuilder * builder,
    GLAY_Error * error) {
  uint64_t pass = 0;
  if (f->placed != f->io->count) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A float in text was given no place", "layout-inline");
  }
  for (size_t i = 0; i < f->placed; i++) {
    const GLAY_InlineFloat * fl = &f->io->floats[i];
    GLAY_LogicalRect box = glay__context_to_box(&f->io->frame, f->places[i].box, f->clamped);
    GLAY_LogicalOffset at = glay__float_border_offset(box.offset, &fl->margins, f->clamped), end;
    GLAY_Unit margin[4];
    size_t index = glay__fragment_builder_child_count(builder);
    GLAY_Result r;
    if ((r = glay_fragment_builder_add_child(builder, (GLAY_Fragment *)glay__mutable(fl->fragment), at, error)) != GLAY_OK) {
      return r;
    }
    glay__physical_edges(f->flow, fl->margins.inline_start, fl->margins.inline_end, fl->margins.block_start, fl->margins.block_end, margin);
    glay__fragment_builder_set_child_margins(builder, index, margin);
    /* In a line-clamp container it is clipped, and one after the clamp point suppressed (CSS Overflow 4): "any out-of-flow
       boxes in between are considered to be after the clamp opportunity", so one where a suppressed line starts too. */
    if (clamped) {
      glay__fragment_builder_set_child_clamped(builder, index);
    }
    if (f->anchors[i].offset >= cut && (r = glay_fragment_builder_suppress_child(builder, index, error)) != GLAY_OK) {
      return r;
    }
    end.inline_offset = glay_unit_add(box.offset.inline_offset, box.size.inline_size, f->clamped);
    end.block_offset = glay_unit_add(box.offset.block_offset, box.size.block_size, f->clamped);
    f->io->reach.inline_offset = i ? glay_unit_max_of(f->io->reach.inline_offset, end.inline_offset) : end.inline_offset;
    f->io->reach.block_offset = i ? glay_unit_max_of(f->io->reach.block_offset, end.block_offset) : end.block_offset;
    /* An inline box it is in moves it too, as it does what is on the line. */
    if ((r = glay__inline_move_child(&p->b, p->b.env->inset_owner, builder, index, &pass, error)) != GLAY_OK) {
      return r;
    }
  }
  f->io->after = f->space ? glay_exclusions_ref(f->space) : NULL;
  return GLAY_OK;
}
