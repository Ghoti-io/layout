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
#include "shape_outside.h"
#include "wrap.h"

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

GLAYINLINE_Result glay__inline_floats_snap(LineFloats * f, double top, double baseline, double * next_top) {
  const GLAY_Unit at = in_context(f, top);
  GLAY_Unit to = glay_unit_zero(), shift;
  if (!glay_unit_from_measure(baseline, &to, f->clamped)) {
    return GLAYINLINE_ERR_INVALID;
  }
  GLAY_LineSnap * snap = &f->io->snap;
  shift = glay__line_grid_line_shift(snap, glay_unit_add(at, to, f->clamped), f->clamped);
  if (!snap->settled) {
    snap->from = snap->asked ? snap->from : at;
    snap->asked = true;
    snap->settled = glay_unit_cmp(shift, glay_unit_zero()) <= 0;
    snap->moved = glay_unit_sub(at, snap->from, f->clamped);
  }
  if (glay_unit_cmp(shift, glay_unit_zero()) > 0) {
    *next_top = in_flow(f, glay_unit_add(at, shift, f->clamped));
  }
  return GLAYINLINE_OK;
}

GLAY_Result glay__inline_fit_snap(const GMARK_CSS_Flow * flow, const Laid * laid, LineFloats * f, GLAY_Unit top, GLAY_Error * error) {
  Para * ps[2] = {laid->first, laid->rest};
  GLAY_LineSnap * snap = f ? &f->io->snap : NULL;
  if (!snap || !snap->kind || !((ps[0] && ps[0]->fit) || (ps[1] && ps[1]->fit))) {
    return GLAY_OK;
  }
  snap->asked = snap->settled = false;
  top = glay_unit_add(f->io->content.offset.block_offset, top, f->clamped);
  for (int i = 0; i < 2; i++) {
    Para * p = ps[i];
    const size_t n = p ? p->h->layout.line_count : 0;
    if (!n) {
      continue;
    }
    f->a->free_fn(f->a->ctx, p->gaps);
    if (!(p->gaps = (GLAY_Unit *)f->a->calloc_fn(f->a->ctx, n, sizeof *p->gaps))) {
      return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory placing scaled lines on a line grid", NULL);
    }
    for (size_t li = 0; li < n; li++) {
      const bool scaled = p->fit && p->fit[li];
      const GLAYINLINE_Line * l = scaled ? &p->fit[li]->layout.lines[0] : &p->h->layout.lines[li];
      GLAY_Unit high, down;
      if (glay__inline_phantom(&p->b, p->h, &p->h->layout.lines[li])) {
        continue;
      }
      if (!glay_unit_from_measure(glay__inline_line_thickness(flow, l), &high, f->clamped) ||
          !glay_unit_from_measure(glay__inline_line_axis(flow, l), &down, f->clamped)) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a place that is not a number", "layout-inline");
      }
      p->gaps[li] = glay__line_grid_scaled_shift(snap, glay_unit_add(top, down, f->clamped), scaled ? p->factor[li] : 1, f->clamped);
      if (!snap->settled) {
        snap->from = top;
        snap->moved = p->gaps[li];
        snap->asked = snap->settled = true;
      }
      top = glay_unit_add(glay_unit_add(top, p->gaps[li], f->clamped), high, f->clamped);
    }
  }
  return GLAY_OK;
}

static GLAY_Unit content_end(const LineFloats * f) {
  return glay_unit_add(f->io->content.offset.inline_offset, f->io->content.size.inline_size, f->clamped);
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
    if (n >= f->io->count || f->io->floats[n].box != an->box || (n >= f->first && !f->io->floats[n].fragment)) {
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

/* ---- inline boxes with exclusions of their own ---- */

/* An exclusion whose containing block is an inline box keeps out "the inline flow content descended from" that, and nothing else. The lines are
   the block container's, and layout-inline asks for the room of a line before its content is known: so they are laid first as if none of it were
   there, and then with the areas in force from where the text before the box ended on its first line, to where its own ends on its last. */

/* An edge of the box's text: the line it was last on, by the byte that begins at, and where on that. */
typedef struct PartEdge {
  size_t band; /* SIZE_MAX: none */
  double at;
  bool leftward; /* the line's text goes to its left */
} PartEdge;

struct InlinePart {
  const GLAY_Box * box;
  size_t first, end; /* its text */
  PartEdge from, to;
  size_t whole;      /* every line that begins at this byte or after it, and has the box's text or may have, is kept out of them all along; SIZE_MAX: none */
};

/* So many boxes are looked through for one counted step. */
#define LOOKS_A_STEP 64

/* How often lines are laid again for where the box's text begins and ends. Text that is not at rest then goes to and fro between two places, as a word does
   that is half in the box. */
enum { PART_ROUNDS = 8 };

static bool same_part(const GLAY_Box * a, const GLAY_Box * b) {
  return a == b || (glay_box_node(a) == glay_box_node(b) && glay_box_pseudo(a) == glay_box_pseudo(b));
}

static GLAY_Result find_parts(LineFloats * f, const Para * p, GLAY_Error * error) {
  const GLAY_WrapContext * at = f->io->wrap;
  size_t count = 0;
  while (glay__wrap_next_within(&at)) {
    count++;
  }
  if (!count) {
    return GLAY_OK;
  }
  f->parts = (struct InlinePart *)f->a->calloc_fn(f->a->ctx, count, sizeof *f->parts);
  f->part = (GLAY_WrapPart *)f->a->calloc_fn(f->a->ctx, count, sizeof *f->part);
  if (!f->parts || !f->part) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory finding what wraps around an exclusion", "wrap-flow");
  }
  at = f->io->wrap;
  for (const GLAY_Box * box; (box = glay__wrap_next_within(&at));) {
    struct InlinePart * part = &f->parts[f->part_count];
    bool had = false;
    f->io->steps += 1 + (f->part_count + p->b.ecount) / LOOKS_A_STEP;
    for (size_t i = 0; i < f->part_count && !had; i++) {
      had = f->parts[i].box == box;
    }
    for (size_t e = 0; e < p->b.ecount && !had; e++) {
      const Elem * el = &p->b.elems[e];
      if (!el->empty && el->box && same_part(el->box, box)) {
        part->box = box;
        part->first = p->b.info[el->first].start;
        part->end = p->b.info[el->last].end;
        part->from.band = part->to.band = part->whole = SIZE_MAX;
        f->part_count += part->end > part->first;
        had = true;
      }
    }
  }
  return GLAY_OK;
}

/* Where the text before byte `byte` ends on the line that holds the last of it. */
static PartEdge part_edge(const GMARK_CSS_Flow * flow, const Laid * laid, size_t byte) {
  PartEdge e = {SIZE_MAX, 0, false};
  const Para * ps[2] = {laid->first, laid->rest};
  for (int i = 0; i < 2 && e.band == SIZE_MAX; i++) {
    const GLAYINLINE_Layout * l = ps[i] ? &ps[i]->h->layout : NULL;
    size_t lo = 0, hi = l ? l->line_count : 0;
    const size_t count = hi;
    while (lo < hi) { /* the first that ends at it or after it */
      const size_t mid = lo + (hi - lo) / 2;
      if (l->lines[mid].end < byte) {
        lo = mid + 1;
      }
      else {
        hi = mid;
      }
    }
    if (lo == count || l->lines[lo].start >= byte) {
      continue;
    }
    const GLAYINLINE_Line * at = &l->lines[lo];
    const bool far = glay__inline_line_far(flow, &ps[i]->po, at);
    double begin = far ? -INFINITY : INFINITY, used = 0;
    for (size_t k = 0; k < at->run_count; k++) {
      const GLAYINLINE_LineRun * run = &at->runs[k];
      const double edge = far ? run->pos + run->advance + run->edge_after : run->pos - run->edge_before;
      begin = (far ? edge > begin : edge < begin) ? edge : begin;
      used += run->start < byte ? run->advance + run->edge_before + run->edge_after : 0;
    }
    while (lo && l->lines[lo - 1].box_index == at->box_index) {
      lo--;
    }
    e.band = l->lines[lo].start;
    e.leftward = far;
    e.at = !at->run_count ? 0 : far ? begin - used : begin + used;
  }
  return e;
}

static bool edge_equal(const PartEdge * a, const PartEdge * b) {
  return a->band == b->band && (a->band == SIZE_MAX || (fabs(a->at - b->at) < GLAY_UNIT_LEAST_PX / 2 && a->leftward == b->leftward));
}

bool glay__inline_floats_parts(LineFloats * f, const Laid * laid, int round) {
  bool again = false;
  for (size_t i = 0; i < f->part_count; i++) {
    struct InlinePart * p = &f->parts[i];
    const PartEdge from = part_edge(f->flow, laid, p->first), to = part_edge(f->flow, laid, p->end);
    if (p->whole != SIZE_MAX || (edge_equal(&from, &p->from) && edge_equal(&to, &p->to))) {
      continue;
    }
    again = true;
    if (round == PART_ROUNDS) {
      p->whole = from.band == SIZE_MAX ? 0 : from.band < p->from.band ? from.band : p->from.band;
    }
    p->from = from;
    p->to = to;
  }
  return again;
}

/* Where the content of each may be on the line that begins at byte `band`, in px from the context's line-left. */
static size_t parts_on(LineFloats * f, size_t band) {
  const double content = glay_unit_to_px(f->io->content.offset.inline_offset), full = glay_unit_to_px(f->io->content.size.inline_size);
  const bool turned = f->far != f->io->frame.mirrored;
  size_t n = 0;
  for (size_t i = 0; i < f->part_count; i++) {
    const struct InlinePart * p = &f->parts[i];
    const bool whole = p->whole != SIZE_MAX && band >= p->whole;
    double begin = 0, end = 0;
    if (band >= p->end || (band < p->first && band != p->from.band && !whole)) {
      continue;
    }
    /* (A line's way is that of its edges; where it has none, the box has all of it.) */
    const bool leftward = !whole && (band < p->first ? p->from.leftward : band == p->to.band && p->to.leftward);
    begin = !whole && band < p->first ? p->from.at : leftward ? INFINITY : -INFINITY;
    end = !whole && band == p->to.band ? p->to.at : leftward ? -INFINITY : INFINITY;
    f->part[n].box = p->box;
    f->part[n].leftward = leftward != turned;
    f->part[n].begin = turned ? content + full - begin : content + begin;
    f->part[n++].end = turned ? content + full - end : content + end;
  }
  return n;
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
  f->wrapped.a = a;
  f->space = io->before ? glay_exclusions_ref(io->before) : NULL;
  f->ended = SIZE_MAX;
  f->under = f->under_now = SIZE_MAX;
  f->hold = f->barred = SIZE_MAX;
  f->first = f->placed = f->above = f->met = f->lead = f->asked = io->first;
  f->ended_placed = io->first;
  f->shut = f->put_off = glay__exclusions_barred(io->before);
  f->stays = glay__is_keyword(gmark_css_computed_root(p->b.root_style, p->b.env->p.text_wrap_mode), "nowrap");
  if ((r = find_clears(f, p, error)) != GLAY_OK || (r = find_parts(f, p, error)) != GLAY_OK || !io->count) {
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
    f->io->floats[f->placed - 1].wanted = false;
    f->gone[f->io->floats[f->placed - 1].side == GLAY_EXCLUSION_INLINE_END] -= f->io->floats[f->placed - 1].goes_on;
  }
  f->put_off = f->shut || (f->put_off && from > f->placed);
  f->lead = f->lead < f->placed ? f->lead : f->placed;
}

GLAY_Result glay__inline_floats_again(LineFloats * f, const Para * p, GLAY_Error * error) {
  GLAY_Result r;
  take_back(f, f->first);
  f->ended_placed = f->first;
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
  for (size_t i = f->first; i < f->placed; i++) {
    glay_exclusions_unref(f->places[i].before);
  }
  glay_exclusions_unref(f->space);
  glay__wrap_room_free(&f->wrapped);
  f->a->free_fn(f->a->ctx, f->parts);
  f->a->free_fn(f->a->ctx, f->part);
  f->a->free_fn(f->a->ctx, f->clears);
  f->a->free_fn(f->a->ctx, f->anchors);
  f->a->free_fn(f->a->ctx, f->places);
  memset(f, 0, sizeof *f);
}

/* What a place a line is tried in counts for in `max_shape_steps`, beyond the search for it: the line is broken there again. */
#define LOWER_COST 64

/* The side of the context the paragraph's lines start at, where its initial letter is. */
static GLAY_ExclusionSide letter_side(const LineFloats * f) {
  return f->letter_rtl == (f->far != f->io->frame.mirrored) ? GLAY_EXCLUSION_INLINE_START : GLAY_EXCLUSION_INLINE_END;
}

/* The pieces of the line's room from `from` to `to` that what it is wrapped in leaves over the band, the room and the pieces in px from the
   context's line-left. */
static GLAYINLINE_Result wrapped(LineFloats * f, double top, double height, double from, double to) {
  GLAY_WrapWork work = {f->io->shape_steps, f->io->limits->max_shape_steps};
  const double content = glay_unit_to_px(f->io->content.offset.inline_offset);
  const GLAY_WrapLine line = {content, content + glay_unit_to_px(f->io->content.size.inline_size), f->io->frame.mirrored, f->part,
      f->part_count ? parts_on(f, f->ended == SIZE_MAX ? f->start : f->ended) : 0};
  GLAY_Result r = glay__wrap_room(f->io->wrap, &line, top, height, from, to, &f->wrapped, &work, f->error);
  f->io->steps += (size_t)(work.steps - f->io->shape_steps);
  f->io->shape_steps = (size_t)work.steps;
  if (r != GLAY_OK) {
    f->failed = r;
    return r == GLAY_ERR_LIMIT ? GLAYINLINE_ERR_LIMIT : GLAYINLINE_ERR_OOM;
  }
  return GLAYINLINE_OK;
}

/* Where a line `line` large goes that starts at `from` and does not fit there: the first whole number of CSS px down at which a piece of
   its room beside the floats in `content` is as wide as it needs over its whole height, as beside a float's shape
   (glay__exclusions_line_fit()). Below all that it is wrapped in, the floats alone decide. */
static GLAYINLINE_Result wrapped_lower(LineFloats * f, GLAY_Unit from, const GLAY_LogicalRect * content, GLAY_LogicalSize line, GLAY_Unit * next,
    bool * below) {
  const GLAY_Unit end = glay__wrap_end(f->io->wrap);
  const GLAY_Unit left = content->offset.inline_offset, right = glay_unit_add(left, content->size.inline_size, f->clamped);
  const double need = glay_unit_to_px(line.inline_size);
  GLAY_Unit at = from;
  *below = glay_unit_cmp(from, end) >= 0;
  while (!*below) {
    GLAY_ExclusionRoom room;
    GLAY_Unit lo, hi;
    GLAYINLINE_Result r;
    GLAY_WrapWork work = {f->io->shape_steps, f->io->limits->max_shape_steps};
    GLAY_Result found = glay__wrap_lower(f->io->wrap, at, &work, &at, f->error);
    f->io->shape_steps = (size_t)work.steps;
    if (found != GLAY_OK) {
      f->failed = found;
      return GLAYINLINE_ERR_LIMIT;
    }
    if (glay_unit_cmp(at, end) >= 0) {
      at = end;
      *below = true;
    }
    glay__exclusions_line_room(f->space, at, line.block_size, &room, &f->io->steps);
    lo = glay_unit_max_of(room.start, left);
    hi = glay_unit_min_of(room.end, right);
    f->io->shape_steps++;
    if (glay_unit_cmp(hi, lo) <= 0) {
      continue;
    }
    if ((r = wrapped(f, glay_unit_to_px(at), glay_unit_to_px(line.block_size), glay_unit_to_px(lo), glay_unit_to_px(hi))) != GLAYINLINE_OK) {
      return r;
    }
    for (size_t i = 0; i < f->wrapped.count; i++) {
      if (f->wrapped.span[i].to - f->wrapped.span[i].from >= need) {
        *next = at;
        *below = false;
        return GLAYINLINE_OK;
      }
    }
  }
  *next = at;
  return GLAYINLINE_OK;
}

/* The piece the line starts in, `*count` 0 for none that is `need` wide or for no need to look; false where the search failed. */
static bool letter_piece(LineFloats * f, double top, double height, double start, double width, double need, GLAYINLINE_Segment * out, size_t * count) {
  const double content = glay_unit_to_px(f->io->content.offset.inline_offset), full = glay_unit_to_px(f->io->content.size.inline_size);
  const bool turned = f->far != f->io->frame.mirrored;
  const double from = content + (turned ? full - start - width : start);
  *count = 0;
  if (wrapped(f, glay_unit_to_px(in_context(f, top)), height, from, from + width) != GLAYINLINE_OK) {
    return false;
  }
  f->io->reads = true;
  for (size_t i = 0; i < f->wrapped.count && !*count; i++) {
    /* The line begins at the far side of layout-inline's measure where it is set right to left. */
    const GLAY_WrapSpan * s = &f->wrapped.span[turned == f->letter_rtl ? i : f->wrapped.count - 1 - i];
    if (s->to - s->from >= need) {
      out->start = turned ? full - (s->to - content) : s->from - content;
      out->width = s->to - s->from;
      *count = 1;
    }
  }
  return true;
}

bool glay__inline_floats_first_piece(LineFloats * f, double top, double start, double width, bool rtl, GLAYINLINE_Segment * piece) {
  size_t n = 0;
  f->letter_rtl = rtl;
  return letter_piece(f, top, 0, start, width, 0, piece, &n) && n;
}

GLAYINLINE_Result glay__inline_floats_pieces(LineFloats * f, double top, double height, double start, double width, GLAYINLINE_Segment * segments,
    size_t capacity, size_t * count) {
  const double content = glay_unit_to_px(f->io->content.offset.inline_offset), full = glay_unit_to_px(f->io->content.size.inline_size);
  const bool turned = f->far != f->io->frame.mirrored; /* (as in glay__inline_floats_room()) */
  const double from = content + (turned ? full - start - width : start);
  GLAYINLINE_Result r;
  *count = 0;
  if ((r = wrapped(f, glay_unit_to_px(in_context(f, top)), height, from, from + width)) != GLAYINLINE_OK) {
    return r;
  }
  f->io->reads = true;
  if (f->wrapped.count > capacity) {
    f->failed = glay__inline_fail(f->error, GLAY_ERR_LIMIT, "A shape leaves a line too many pieces", "shape-inside");
    return GLAYINLINE_ERR_LIMIT;
  }
  for (size_t i = 0; i < f->wrapped.count; i++) {
    const GLAY_WrapSpan * s = &f->wrapped.span[turned ? f->wrapped.count - 1 - i : i];
    segments[i].start = turned ? full - (s->to - content) : s->from - content;
    segments[i].width = s->to - s->from;
  }
  *count = f->wrapped.count;
  return GLAYINLINE_OK;
}

GLAYINLINE_Result glay__inline_floats_lower(LineFloats * f, double top, double height, double width, double taken, double * next_top) {
  GLAY_LogicalSize line = {glay_unit_zero(), glay_unit_zero()};
  GLAY_LogicalRect content = f->io->content;
  GLAY_Unit from = in_context(f, top), next;
  size_t steps = 0;
  bool found, below = true;
  if (line_stays(f)) {
    if (!f->io->wrap) {
      return GLAYINLINE_OK;
    }
    width = 0; /* it goes no lower for its width, but where a shape leaves no room at all there is no line */
  }
  if (!glay_unit_from_measure(height, &line.block_size, f->clamped) || !glay_unit_from_measure(width, &line.inline_size, f->clamped)) {
    *f->clamped = true;
  }
  f->io->reads = true;
  if (taken > 0) {
    /* What the letter takes is no room either. */
    GLAY_Unit by = glay_unit_zero();
    (void)glay_unit_from_measure(taken, &by, f->clamped);
    content.size.inline_size = glay_unit_sub(content.size.inline_size, by, f->clamped);
    if (letter_side(f) == GLAY_EXCLUSION_INLINE_START) {
      content.offset.inline_offset = glay_unit_add(content.offset.inline_offset, by, f->clamped);
    }
  }
  if (f->io->wrap) {
    GLAYINLINE_Result r = wrapped_lower(f, from, &content, line, &next, &below);
    if (r != GLAYINLINE_OK) {
      return r;
    }
    if (!below || line_stays(f)) {
      *next_top = in_flow(f, next);
      return GLAYINLINE_OK;
    }
    /* At `next`, the first position below it all, it does not fit beside the floats either. */
    top = in_flow(f, next);
    *next_top = glay_unit_cmp(next, from) > 0 ? top : *next_top;
    from = next;
  }
  found = glay__exclusions_line_fit(f->space, from, &content, line,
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

/* What `room`, in the context, leaves of a line. */
static bool line_between(LineFloats * f, GLAY_ExclusionRoom room, double * start, double * width, double * below) {
  GLAY_Unit from = f->io->content.offset.inline_offset, to = content_end(f);
  double full = glay_unit_to_px(f->io->content.size.inline_size), lo = 0, hi = full;
  bool cross, stays = line_stays(f);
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

bool glay__inline_floats_room(LineFloats * f, double top, double height, double * start, double * width, double * below) {
  GLAY_Unit size = glay_unit_zero();
  GLAY_ExclusionRoom room;
  if (!glay_unit_from_measure(height, &size, f->clamped)) {
    *f->clamped = true;
  }
  glay__exclusions_line_room(f->space, in_context(f, top), size, &room, &f->io->steps);
  return line_between(f, room, start, width, below);
}

void glay__inline_floats_next_room(LineFloats * f, double top, double begins, double * start, double * width, double * below) {
  const GLAY_Unit edge = in_context(f, begins);
  GLAY_ExclusionRoom room;
  if (!glay__exclusions_go_on(f->space)) {
    return;
  }
  glay__exclusions_next_room(f->space, glay_unit_sub(in_context(f, top), edge, f->clamped), &room);
  if (glay_unit_cmp(room.same_to, glay_unit_max()) < 0) {
    room.same_to = glay_unit_add(room.same_to, edge, f->clamped);
    (void)line_between(f, room, start, width, below);
  }
}

bool glay__inline_floats_letter_room(LineFloats * f, double top, double height, double * start, double * width, double * below) {
  const Letter * L = f->letter;
  const double full = glay_unit_to_px(f->io->content.size.inline_size);
  const bool at_start = letter_side(f) == GLAY_EXCLUSION_INLINE_START;
  GLAY_Unit from = f->io->content.offset.inline_offset, to = content_end(f), y, size = glay_unit_zero(), wide = glay_unit_zero();
  GLAY_ExclusionFit fit;
  GLAY_ExclusionRoom room;
  double at, lo, hi;
  if (!glay_unit_from_measure(L->bottom - L->top, &size, f->clamped) || !glay_unit_from_measure(L->advance + f->text_indent, &wide, f->clamped)) {
    *f->clamped = true;
  }
  fit.side = letter_side(f);
  fit.top = in_context(f, top + L->top);
  fit.inline_start = from;
  fit.inline_end = to;
  fit.size.inline_size = wide;
  fit.size.block_size = size;
  y = glay__exclusions_fit(f->space, &fit, &f->io->steps);
  f->letter_ended = false;
  f->letter_top = top;
  f->letter_at = 0;
  if (glay_unit_cmp(y, fit.top) > 0) {
    f->io->reads = true;
    *below = top + glay_unit_to_px(glay_unit_sub(y, fit.top, f->clamped));
    return false;
  }
  glay__inline_floats_room(f, top, height, start, width, below);
  if (f->io->wrap) {
    /* The line and the letter are in one piece of what the shape leaves over the height of both. */
    const double over = L->top < 0 ? L->top : 0, high = (L->bottom > height ? L->bottom : height) - over;
    const double need = L->advance + f->text_indent;
    GLAYINLINE_Segment piece[1];
    double next = top;
    size_t n = 0;
    const double at_from = *start, at_wide = *width;
    if (!letter_piece(f, top + over, high, at_from, at_wide, need, &piece[0], &n)) {
      return false;
    }
    if (!n) {
      if (glay__inline_floats_lower(f, top + over, high, need, 0, &next) != GLAYINLINE_OK) {
        return false;
      }
      next -= over;
      if (next > top) {
        *below = next;
        return false;
      }
    }
    else {
      *start = piece[0].start;
      *width = piece[0].width;
      *below = 0;
    }
  }
  glay__exclusions_room(f->space, fit.top, size, &room, &f->io->steps);
  lo = *start;
  hi = *start + *width;
  /* The line starts where the letter does: beside every float along the letter's height, and beside their margin boxes. */
  at = f->letter_rtl ? full - hi : lo;
  if (at_start ? glay_unit_cmp(room.start, from) > 0 : glay_unit_cmp(room.end, to) < 0) {
    double past = glay_unit_to_px(at_start ? glay_unit_sub(room.start, from, f->clamped) : glay_unit_sub(to, room.end, f->clamped));
    f->io->reads = true;
    at = past > at ? past : at;
  }
  f->letter_at = at;
  lo = f->letter_rtl ? lo : at;
  hi = f->letter_rtl ? full - at : hi;
  *start = lo;
  *width = hi > lo ? hi - lo : 0;
  return true;
}

/* The letter's margin box in the context, and with `outline` what its glyphs' outline or its `shape-outside` leaves of it for the
   lines of the blocks after it. */
static GLAY_Result letter_exclusion(const LineFloats * f, bool outline, GLAY_Exclusion * x, GLAY_Error * error) {
  /* Bands the outline is read in: a CSS px each, as lines beside a shape are placed by, and more for a very tall letter. */
  enum { BANDS = 4096 };
  const Letter * L = f->letter;
  const GLAY_Exclusion * shape = L->shape ? glay_exclusions_at(L->shape, 0) : NULL;
  const double high = L->bottom - L->top;
  Letter box = *L;
  GLAYINLINE_Error ie;
  GLAYINLINE_Result lr;
  GLAY_Unit at = glay_unit_zero(), top = glay_unit_zero(), bottom = glay_unit_zero();
  double width = 0;
  memset(x, 0, sizeof *x);
  memset(&ie, 0, sizeof ie);
  x->letter = true;
  x->side = letter_side(f);
  if (L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL || L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_FIRST) {
    box.wrap.wrap = GLAYINLINE_INITIAL_LETTER_WRAP_NONE;
  }
  if (!(high > 0)) {
    return GLAY_OK; /* (it reaches no line) */
  }
  if ((lr = glay__inline_letter_exclusion(&box, L->top, high, false, &width, &ie)) != GLAYINLINE_OK) {
    return glay__inline_to_glay(lr, &ie, error);
  }
  if (!glay_unit_from_measure(width, &x->rect.size.inline_size, f->clamped) || !glay_unit_from_measure(f->letter_at + f->letter_indent, &at, f->clamped) ||
      !glay_unit_from_measure(f->letter_top + L->top - f->lift, &top, f->clamped) ||
      !glay_unit_from_measure(f->letter_top + L->bottom - f->lift, &bottom, f->clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline sized an initial letter as not a number", "layout-inline");
  }
  if (shape && L->wrap.wrap == GLAYINLINE_INITIAL_LETTER_WRAP_ALL) {
    /* (`shape` is where the letter is in a line that starts at 0, its area with it.) */
    x->rect.size.inline_size = shape->rect.size.inline_size;
    at = glay_unit_add(at,
        L->shape_right ? glay_unit_neg(glay_unit_add(shape->rect.offset.inline_offset, shape->rect.size.inline_size, f->clamped))
                       : shape->rect.offset.inline_offset,
        f->clamped);
  }
  x->rect.offset.inline_offset = x->side == GLAY_EXCLUSION_INLINE_START
      ? glay_unit_add(f->io->content.offset.inline_offset, at, f->clamped)
      : glay_unit_sub(glay_unit_sub(content_end(f), at, f->clamped), x->rect.size.inline_size, f->clamped);
  x->rect.offset.block_offset = glay_unit_add(f->io->content.offset.block_offset, top, f->clamped);
  x->rect.size.block_size = glay_unit_sub(bottom, top, f->clamped);
  if (!outline || !glay__inline_letter_varies(L)) {
    return GLAY_OK;
  }
  if (shape) {
    x->shape = glay__shape_ref(shape->shape);
    return GLAY_OK;
  }
  const size_t count = high >= BANDS ? BANDS : (size_t)ceil(high);
  double * reach = (double *)f->a->calloc_fn(f->a->ctx, count, sizeof *reach);
  GLAY_Result r = GLAY_OK;
  if (!reach) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory reading an initial letter's outline", NULL);
  }
  for (size_t i = 0; i < count && r == GLAY_OK; i++) {
    if ((lr = glay__inline_letter_exclusion(L, L->top + high * (double)i / (double)count, high / (double)count, false, &reach[i], &ie)) !=
        GLAYINLINE_OK) {
      r = glay__inline_to_glay(lr, &ie, error);
    }
    reach[i] = reach[i] < 0 ? 0 : reach[i] > width ? width : reach[i];
  }
  if (r == GLAY_OK) {
    r = glay__shape_create_bands(f->a, width, high, reach, count, x->side == GLAY_EXCLUSION_INLINE_END, &x->shape, error);
  }
  f->a->free_fn(f->a->ctx, reach);
  return r;
}

GLAY_Result glay__inline_floats_letter(LineFloats * f, GLAY_Error * error) {
  GLAY_ExclusionSpace * after = NULL;
  GLAY_Exclusion x;
  GLAY_Result r = letter_exclusion(f, true, &x, error);
  if (r != GLAY_OK) {
    return r;
  }
  r = glay__float_add(f->io->limits, f->a, f->space, &x, &after, error);
  glay__shape_unref(x.shape);
  if (r == GLAY_OK) {
    glay_exclusions_unref(f->io->after); /* (the floats alone: glay__inline_floats_emit()) */
    f->io->after = after;
    f->io->reads = true;
  }
  return r;
}

/* The sides with a float that has a place and is not all here, or one before the paragraph that is not. */
static unsigned going_on(const LineFloats * f) {
  return glay__exclusions_go_on(f->io->before) | (f->gone[0] ? GLAY_EXCLUSION_SIDE_START : 0) | (f->gone[1] ? GLAY_EXCLUSION_SIDE_END : 0);
}

/* Whether the float whose margin box would be `box` is put off to the next fragmentainer; else what of that box is here. */
static bool bounds(const LineFloats * f, GLAY_InlineFloat * fl, GLAY_LogicalRect * box) {
  const GLAY_Unit edge = box->offset.block_offset, bottom = f->io->end, zero = glay_unit_zero();
  const GLAY_Unit margins = glay_unit_add(edge, box->size.block_size, f->clamped);
  /* One that may be divided is as high as its border box, a whole one as its margin box where that is less (both browsers). */
  const GLAY_Unit end = glay_unit_sub(margins, fl->breaks ? fl->margins.block_end : glay_unit_max_of(fl->margins.block_end, zero), f->clamped);
  const GLAY_Unit reach = glay_unit_max_of(edge, glay_unit_max_of(end, margins));
  const bool over = glay_unit_cmp(reach, bottom) > 0; /* (its end margin needs room too) */
  fl->edge = edge;
  if (glay_unit_cmp(edge, bottom) >= 0 && glay_unit_cmp(edge, f->io->begin) > 0 && going_on(f)) {
    fl->lacks = zero;
    return true; /* below one that goes on is not here, whatever a negative margin would pull up */
  }
  if (fl->asked && glay_unit_cmp(edge, fl->asked_at) == 0) {
    return fl->late;
  }
  fl->goes_on = false;
  if (fl->asked || (fl->breaks && (over || fl->forces))) {
    /* (What it has now is of another place: until the answer it is as high as there is room.) */
    const GLAY_Unit all = fl->breaks ? glay_unit_add(edge, fl->whole, f->clamped) : margins;
    fl->wanted = true;
    box->size.block_size = glay_unit_sub(glay_unit_min_of(all, glay_unit_max_of(bottom, edge)), edge, f->clamped);
    return false;
  }
  if (over && glay_unit_cmp(edge, f->io->begin) > 0 && !(fl->cut && glay_unit_cmp(edge, bottom) < 0)) {
    fl->lacks = glay_unit_sub(reach, bottom, f->clamped);
    return true;
  }
  fl->goes_on = glay_unit_cmp(end, bottom) > 0 && f->io->pages && !fl->breaks;
  if (fl->goes_on) {
    fl->margins.block_end = glay_unit_min_of(fl->margins.block_end, zero);
    box->size.block_size = glay_unit_sub(glay_unit_add(end, fl->margins.block_end, f->clamped), edge, f->clamped);
  }
  return false;
}

/* Float `i`, met at `top`: `beside` what is on its line, or (NULL) with nothing before it; or `under` that line. */
static GLAY_Result place(LineFloats * f, size_t i, double top, const GLAYINLINE_FlowEvent * beside, bool under, bool * placed) {
  GLAY_ExclusionSpace * with = NULL;
  GLAY_ExclusionSpace * after = NULL;
  GLAY_InlineFloat * fl = &f->io->floats[i];
  GLAY_FloatPlace p;
  GLAY_Exclusion put;
  GLAY_Unit above, high, shown;
  GLAY_Result r;
  if (f->put_off) {
    return GLAY_OK; /* "The outer top of a floating box may not be higher than the outer top of any ... earlier" one: rule 5 of §9.5.1 */
  }
  if (f->letter && !f->letter_ended && !under) {
    /* The line a raised initial letter is in begins at the letter's margin box, or the lines it is raised by, and a float on it
       there too. */
    top -= glay__inline_letter_over(f->letter);
  }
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
  p.divided = f->io->bounded && fl->breaks;
  p.end = f->io->end;
  shown = p.size.block_size;
  p.size.block_size = p.divided ? fl->whole : shown;
  high = p.top;
  if (f->letter && (f->letter_ended || under)) {
    /* It is below the initial letter's own line: "that float must clear the initial letter" (CSS Inline 3, "Interaction with floats"),
       or on the other side keep beside it. */
    GLAY_Exclusion x;
    if ((r = letter_exclusion(f, false, &x, f->error)) != GLAY_OK || (r = glay__exclusions_add(f->a, f->space, &x, &with, f->error)) != GLAY_OK) {
      return r;
    }
  }
  /* Below a letter that ends beside this line is as high as it can be, and no reason to go below the line. */
  high = glay_unit_max_of(high, glay__exclusions_letters_end(with ? with : f->space,
      p.side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END));
  {
    GLAY_WrapWork work = {f->io->shape_steps, f->io->limits->max_shape_steps};
    r = glay__float_position_around(f->a, with ? with : f->space, f->io->wrap, &p, &put, &f->io->steps, &work, f->clamped, f->error);
    f->io->shape_steps = (size_t)work.steps;
  }
  glay_exclusions_unref(with);
  if (r != GLAY_OK) {
    return r;
  }
  put.shape = fl->shape;
  put.rect.size.block_size = shown;
  if (beside) {
    /* "If there is not enough horizontal room for the float, it is shifted downward until either it fits or there are no more
       floats present" (§9.5): beside what is on the line before it, or below the line. */
    double outer = glay_unit_to_px(p.size.inline_size);
    if (glay_unit_cmp(put.rect.offset.block_offset, high) != 0 || beside->used > beside->room || beside->used + outer > beside->room) {
      return GLAY_OK;
    }
  }
  if (i != f->placed) {
    return glay__inline_fail(f->error, GLAY_ERR_INTERNAL, "A paragraph's floats were met out of order", "layout-inline");
  }
  fl->wanted = false;
  if (f->io->bounded && bounds(f, fl, &put.rect)) {
    f->put_off = true;
    f->asked = i;
    f->put_sides = 0;
    f->io->lacks = fl->lacks;
    return GLAY_OK;
  }
  f->gone[fl->side == GLAY_EXCLUSION_INLINE_END] += fl->goes_on;
  if ((r = glay__float_add(f->io->limits, f->a, f->space, &put, &after, f->error)) != GLAY_OK) {
    return r;
  }
  if (fl->goes_on) {
    /* (No more of it is here than has room.) */
    const GLAY_Unit here = glay_unit_sub(f->io->end, put.rect.offset.block_offset, f->clamped);
    const GLAY_Unit left = glay_unit_sub(fl->breaks ? fl->whole : put.rect.size.block_size, here, f->clamped);
    const GLAY_ExclusionRest rest = {glay_unit_max_of(left, glay_unit_from_raw(1, NULL)), glay__exclusion_edge(&put)};
    GLAY_ExclusionSpace * more = NULL;
    r = glay__exclusions_rest(f->a, after, fl->side, rest, &more, f->error);
    glay_exclusions_unref(after);
    if (r != GLAY_OK) {
      return r;
    }
    after = more;
  }
  if (!beside && !under && f->ended == SIZE_MAX) {
    f->lead = i + 1;
  }
  f->places[i].before = f->space;
  f->places[i].box = put.rect;
  f->places[i].box.offset.block_offset = glay_unit_sub(put.rect.offset.block_offset, above, f->clamped);
  f->space = after;
  f->placed++;
  *placed = true;
  return GLAY_OK;
}

static unsigned side_of(const GLAY_InlineFloat * fl) {
  return fl->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
}

/* The line that starts at byte `end` clears the floats at `sides` that the text met by byte `met`: where one is put off, or goes on, it goes
   with it, and all after it. */
static void bar(LineFloats * f, size_t met, size_t end, unsigned sides) {
  if (f->barred != SIZE_MAX) {
    return;
  }
  if (sides & going_on(f)) {
    f->barred = end;
    f->owed = sides;
    return;
  }
  if (!f->put_off) {
    return;
  }
  for (; f->asked < f->io->count && f->anchors[f->asked].offset <= met; f->asked++) {
    f->put_sides |= side_of(&f->io->floats[f->asked]);
  }
  if (f->put_sides & sides) {
    f->barred = end;
    f->owed = sides;
  }
}

/* The line that ends at byte `end` is done: what is after a break that clears starts below the floats it clears (§9.5.2). */
static double line_ended(LineFloats * f, size_t end, double top) {
  size_t lo = 0, hi = f->clear_count;
  if (f->ended == end && top >= f->next) {
    return top; /* the empty line after a last break: no line here */
  }
  f->before = (LineEnd){f->ended, f->bottom, f->next, f->sides, f->clearing, f->under, f->ended_placed};
  f->ended_placed = f->placed;
  f->ended = end;
  f->clearing = false;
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
    f->clearing = true;
    f->io->reads = true;
    if (glay_unit_cmp(to, in_context(f, top)) > 0) {
      f->next = in_flow(f, to);
    }
    bar(f, f->clears[lo].start, end, f->clears[lo].sides);
  }
  return f->next;
}

GLAYINLINE_Result glay__inline_floats_event(void * ctx, const GLAYINLINE_FlowEvent * event, GLAYINLINE_FlowAnswer * answer) {
  LineFloats * f = ((Room *)ctx)->floats;
  bool placed = false;
  GLAY_Result r = GLAY_OK;
  f->io->steps++;
  if (event->kind == GLAYINLINE_FLOW_EVENT_MET || event->kind == GLAYINLINE_FLOW_EVENT_BELOW) {
    f->met = f->above + event->anchor + 1;
  }
  switch (event->kind) {
    case GLAYINLINE_FLOW_EVENT_MET:
      r = place(f, f->above + event->anchor, event->top, event->leading ? NULL : event, false, &placed);
      answer->placed = placed;
      break;
    case GLAYINLINE_FLOW_EVENT_BELOW:
      f->under_now = f->under_now < f->above + event->anchor ? f->under_now : f->above + event->anchor;
      r = place(f, f->above + event->anchor, event->top, NULL, true, &placed);
      break;
    case GLAYINLINE_FLOW_EVENT_DROPPED:
      f->under_now = SIZE_MAX;
      take_back(f, f->above + event->anchor);
      f->met = f->met < f->above + event->anchor ? f->met : f->above + event->anchor;
      break;
    case GLAYINLINE_FLOW_EVENT_LINE_END:
      answer->next_top = line_ended(f, event->end, event->top);
      f->letter_ended = true;
      break;
  }
  f->failed = r;
  return r == GLAY_OK ? GLAYINLINE_OK : GLAYINLINE_ERR_LIMIT;
}

bool glay__inline_floats_below(LineFloats * f) {
  GLAY_Unit end = glay__exclusions_end(f->space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END);
  f->io->reads = true;
  end = glay_unit_max_of(end, glay__wrap_end(f->io->wrap));
  return f->io->count || glay_unit_cmp(end, f->io->content.offset.block_offset) > 0;
}

GLAY_Result glay__inline_floats_trim_end(LineFloats * f, double trim) {
  size_t end = f->placed;
  if (trim == 0) {
    return GLAY_OK;
  }
  if (f->under < end) {
    take_back(f, f->under);
  }
  for (size_t i = f->under; i < end; i++) {
    bool placed = false;
    GLAY_Result r = place(f, i, f->bottom - trim, NULL, true, &placed);
    if (r != GLAY_OK) {
      return r;
    }
  }
  /* What a last break clears is met by the trimmed end, which may be above floats the line reached past. */
  f->bottom = f->next = f->bottom - trim;
  if (f->clearing) {
    const double to = in_flow(f, glay__exclusions_end(f->space, f->sides));
    f->next = to > f->bottom ? to : f->bottom;
  }
  return GLAY_OK;
}

void glay__inline_floats_last_phantom(LineFloats * f) {
  if (f->ended == SIZE_MAX || f->before.at == SIZE_MAX || f->before.at == f->ended) {
    return; /* the only line, or the empty one after a last break, which line_ended() did not take */
  }
  f->ended = f->before.at;
  f->bottom = f->before.bottom;
  f->next = f->before.next;
  f->sides = f->before.sides;
  f->clearing = f->before.clearing;
  f->under = f->under < f->before.under ? f->under : f->before.under;
  /* A float met on the line that is none goes below the line before it, and moves with that line's trimmed end. */
  f->under = f->under < f->before.placed ? f->under : f->before.placed;
}

GLAY_Unit glay__inline_floats_cleared(const LineFloats * f) {
  return f->ended != SIZE_MAX && f->next > f->bottom
             ? glay_unit_sub(in_context(f, f->next), f->io->content.offset.block_offset, f->clamped)
             : f->clear ? f->cleared : glay_unit_min(); /* (what the fragment before owed, where no line is left) */
}

GLAY_Result glay__inline_floats_emit(const Para * p, LineFloats * f, bool clamped, size_t cut, GLAY_FragmentBuilder * builder,
    GLAY_Error * error) {
  uint64_t pass = 0;
  if (f->placed != f->io->count && !f->io->bounded) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A float in text was given no place", "layout-inline");
  }
  f->io->placed = f->placed;
  f->io->put_off = f->put_off;
  for (size_t i = f->first; i < f->placed; i++) {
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
    f->io->reach.inline_offset = i > f->first ? glay_unit_max_of(f->io->reach.inline_offset, end.inline_offset) : end.inline_offset;
    f->io->reach.block_offset = i > f->first ? glay_unit_max_of(f->io->reach.block_offset, end.block_offset) : end.block_offset;
    /* An inline box it is in moves it too, as it does what is on the line. */
    if ((r = glay__inline_move_child(&p->b, p->b.env->inset_owner, builder, index, &pass, error)) != GLAY_OK) {
      return r;
    }
  }
  f->io->after = f->space ? glay_exclusions_ref(f->space) : NULL;
  return GLAY_OK;
}

GLAY_Result glay__inline_floats_restart(LineFloats * f, GLAY_Error * error) {
  take_back(f, f->first);
  f->ended_placed = f->first;
  f->put_off = f->shut;
  f->barred = SIZE_MAX;
  f->owed = 0;
  f->io->snap.asked = f->io->snap.settled = false; /* (the lines are laid from the first) */
  while (f->placed < f->above) {
    bool placed = false;
    GLAY_Result r = place(f, f->placed, 0, NULL, false, &placed);
    if (r != GLAY_OK) {
      return r;
    }
    if (f->put_off) {
      break;
    }
    if (!placed) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "A float above a paragraph's lines was given no place", NULL);
    }
  }
  f->lead = f->placed;
  f->met = f->above;
  return GLAY_OK;
}

void glay__inline_floats_resume(LineFloats * f, size_t met, unsigned clear) {
  f->above = f->met = met < f->io->count ? met : f->io->count;
  f->clear = clear;
}

double glay__inline_floats_first(LineFloats * f, double top) {
  GLAY_Unit to;
  if (!f->clear) {
    return top;
  }
  f->io->reads = true;
  for (size_t i = f->placed; i < f->above && f->barred == SIZE_MAX; i++) {
    if (f->clear & side_of(&f->io->floats[i])) {
      f->barred = f->start;
      f->owed = f->clear;
    }
  }
  if ((f->clear & going_on(f)) && f->barred == SIZE_MAX) {
    f->barred = f->start;
    f->owed = f->clear;
  }
  to = glay__exclusions_end(f->space, f->clear);
  f->cleared = glay_unit_sub(to, f->io->content.offset.block_offset, f->clamped);
  return glay_unit_cmp(to, in_context(f, top)) > 0 ? in_flow(f, to) : top;
}

void glay__inline_floats_alone(LineFloats * f, bool kept, double first) {
  const GLAY_Unit line = in_context(f, first);
  while (kept && f->lead > f->above && glay_unit_cmp(f->places[f->lead - 1].box.offset.block_offset, line) >= 0) {
    f->lead--; /* (it is on that line, which something else keeps down: what a break clears) */
  }
  take_back(f, kept ? f->lead : f->first);
  f->met = f->above > f->placed ? f->above : f->placed;
  f->put_off = f->put_off || (kept && f->placed < f->above);
}

GLAY_Result glay__inline_floats_above_letter(LineFloats * f, size_t from, double top, double height, double * down, GLAY_Error * error) {
  GLAY_Result r;
  GLAY_ExclusionFit fit;
  GLAY_Unit y;
  memset(&fit, 0, sizeof fit);
  *down = 0;
  /* The floats before the letter are at the top; its lines are as wide as the content box, so "it is shifted ... downward until ... there
     are no more floats present". */
  while (f->above < f->io->count && f->anchors[f->above].offset <= from) { /* (from f->first on) */
    f->above++;
  }
  if ((r = glay__inline_floats_restart(f, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(height, &fit.size.block_size, f->clamped)) {
    *f->clamped = true;
  }
  fit.side = letter_side(f);
  fit.top = in_context(f, top);
  fit.inline_start = f->io->content.offset.inline_offset;
  fit.inline_end = content_end(f);
  fit.size.inline_size = f->io->content.size.inline_size;
  y = glay__exclusions_fit(f->space, &fit, &f->io->steps);
  if (glay_unit_cmp(y, fit.top) > 0) {
    f->io->reads = true;
    *down = glay_unit_to_px(glay_unit_sub(y, fit.top, f->clamped));
  }
  return GLAY_OK;
}
