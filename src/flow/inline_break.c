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
 * The lines of a paragraph across fragmentainers (design.md section 16): how many stay before a break (CSS Fragmentation 3, 4.4,
 * `orphans` and `widows`), and where the rest goes on.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>

#include "break_internal.h"
#include "../core/box_internal.h"
#include "inline_internal.h"
#include "paragraph_internal.h"

#include <stdint.h>
#include <string.h>

bool glay__inline_stops(const LineStop * s, size_t n, double end) {
  if (s->exact) {
    return n >= s->exact;
  }
  /* Past the last line that fits, `widows` asks for so many more, or for as many as a fragmentainer holds: where more than
     that are left, the last ones are fewer than it, or have no room together (glay__inline_breaking_choose()). */
  return n >= s->least && n >= s->fits + s->more && (n - s->fits >= s->widows || end - s->fits_end > s->full);
}

uint32_t glay__inline_break_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, id);
  return !v || !(v->number >= 1) ? 1 : v->number >= 2147483647.0 ? 2147483647u : (uint32_t)v->number;
}

/* Whether `text-wrap` chooses the lines of `p` together, so that a part of them laid by itself would be others. */
static bool chosen(const Para * p) {
  return p->po.text_wrap_style == GLAYINLINE_TEXT_WRAP_BALANCE || p->po.text_wrap_style == GLAYINLINE_TEXT_WRAP_PRETTY;
}

static bool grow(LineBreaking * k, size_t need, GLAY_Error * error) {
  GLAY_Result r;
  k->bottoms = (GLAY_Unit *)glay__inline_grow(k->a, k->bottoms, &k->bottom_cap, need, sizeof *k->bottoms, &r, error);
  if (r == GLAY_OK) {
    k->ends = (size_t *)glay__inline_grow(k->a, k->ends, &k->end_cap, need, sizeof *k->ends, &r, error);
  }
  if (r == GLAY_OK) {
    k->places = (size_t *)glay__inline_grow(k->a, k->places, &k->place_cap, need, sizeof *k->places, &r, error);
  }
  if (r == GLAY_OK && k->trim) {
    k->cuts = (GLAY_Unit *)glay__inline_grow(k->a, k->cuts, &k->cut_cap, need, sizeof *k->cuts, &r, error);
  }
  if (r == GLAY_OK && k->trim) {
    k->heads = (GLAY_Unit *)glay__inline_grow(k->a, k->heads, &k->head_cap, need, sizeof *k->heads, &r, error);
  }
  return r == GLAY_OK;
}

static void set_free(LineBreaking * k) {
  k->a->free_fn(k->a->ctx, k->set);
  k->set = NULL;
  k->set_count = 0;
}

/* The ends of the lines of `laid`, chosen together from byte `from` on. */
static GLAY_Result set_make(LineBreaking * k, const Laid * laid, size_t from, GLAY_Error * error) {
  const GLAYINLINE_Layout * of[2] = {laid->first ? &laid->first->h->layout : NULL, laid->rest ? &laid->rest->h->layout : NULL};
  const size_t n = (of[0] ? of[0]->line_count : 0) + (of[1] ? of[1]->line_count : 0);
  size_t last = 0;
  set_free(k);
  k->set_byte = from;
  if (n && !(k->set = (size_t *)k->a->calloc_fn(k->a->ctx, n, sizeof *k->set))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory keeping where lines end", NULL);
  }
  for (int i = 0; i < 2; i++) {
    for (size_t li = 0; of[i] && li < of[i]->line_count; li++) {
      if (of[i]->lines[li].end > last) { /* (none for the empty line after a last break) */
        k->set[k->set_count++] = last = of[i]->lines[li].end;
      }
    }
  }
  return GLAY_OK;
}

/* The lines after byte `from` are to end as the set does. */
static void set_follow(const LineBreaking * k, Room * room, size_t from) {
  size_t lo = 0, hi = k->set_count;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (k->set[mid] <= from) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  room->ends = k->set ? k->set + lo : NULL;
  room->end_count = k->set_count - lo;
}

/* The box that a span's text or object is of; NULL: none is. */
static const GLAY_Box * span_box(const Build * b, const SpanInfo * s) {
  if (s->atom != SIZE_MAX) {
    /* (On the first line it can be the twin that comes after the box itself.) */
    const GLAY_Box * box = b->atoms[s->atom].box;
    return s->atom && glay__box_line_twin(b->atoms[s->atom - 1].box) == box ? b->atoms[s->atom - 1].box : box;
  }
  return s->own || s->mark ? NULL : s->box;
}

/* Say in which box's text `to->byte` is. */
static void place_say(const Build * b, GLAY_LinesData * to) {
  size_t lo = 0, hi = b->count, first;
  to->at = NULL;
  to->at_byte = 0;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (b->info[mid].end <= to->byte) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  if (lo == b->count || !(to->at = span_box(b, &b->info[lo]))) {
    return;
  }
  for (first = lo; first && span_box(b, &b->info[first - 1]) == to->at; first--) {
  }
  to->at_byte = to->byte - (uint32_t)b->info[first].start;
}

/* And find that place. */
static bool place_find(const Build * b, GLAY_LinesData * from) {
  for (size_t i = 0; from->at && i < b->count; i++) {
    if (span_box(b, &b->info[i]) == from->at) {
      from->byte = (uint32_t)b->info[i].start + from->at_byte;
      return from->byte < b->length;
    }
  }
  return false;
}

GLAY_Result glay__inline_breaking_begin(LineBreaking * k, GLAY_LineBreaks * io, Para * p, Room * room, GLAY_Unit content_inline,
    const ClampCount * clamp, bool whole, const GLAY_Allocator * a, GLAY_Error * error) {
  const GLAY_LinesData * from = io->from;
  const GLAY_InlineEnv * env = p->b.env;
  const GMARK_CSS_Computed_Style * style = p->b.root_box ? (const GMARK_CSS_Computed_Style *)glay_box_style(p->b.root_box) : NULL;
  LineStop * s = &k->stop;
  k->a = a;
  k->io = io;
  k->width = glay_unit_to_raw(content_inline);
  k->orphans = glay__inline_break_count(style, env->flow->orphans);
  k->orphans = k->orphans > io->lines_before ? k->orphans - io->lines_before : 1;
  k->widows = glay__inline_break_count(style, env->flow->widows);
  k->chosen = chosen(p) && !room->floats && !room->letter;
  k->clamping = clamp != NULL;
  if (clamp) {
    k->clamp = *clamp;
  }
  io->broke = io->few_widows = false;
  if (from && from->byte == GLAY_LINES_MOVED) {
    k->moved = *from;
    if (!place_find(&p->b, &k->moved)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "Lines go on in a box that their text does not have", NULL);
    }
    io->from = from = &k->moved;
  }
  if (from) {
    if (from->byte > p->b.length || (from->byte == p->b.length && from->byte && !from->clear) || from->met < from->floats || (from->byte == 0 && !from->met && !from->clear && !from->shown)) {
      return glay__inline_fail(error, GLAY_ERR_INVALID, "The break token is of another text", NULL);
    }
    if (room->floats) {
      glay__inline_floats_resume(room->floats, from->met, from->clear);
    }
  }
  if (from && from->byte) {
    room->from = from->byte;
    room->lines_before = from->lines;
    room->hyphens_before = from->hyphens;
    room->after_break = from->after_break != 0;
    memcpy(&room->fit, from->fit, sizeof room->fit);
  }
  s->limit = (glay_unit_to_px(io->room) + 2 * GLAY_UNIT_LEAST_PX) / (room->fit > 0 ? room->fit : 1); /* (of lines before they are scaled) */
  s->widows = k->widows;
  s->least = from && from->byte ? 1 : k->orphans; /* those stand together, which io->tallest tells */
  s->more = 1;
  s->length = p->b.length;
  s->full = glay_unit_to_px(io->full);
  if (from && k->chosen && from->set_size == k->width) {
    /* The lines were chosen with those before the break: they are found as they were, where they are not kept, and followed. */
    if (!k->set || k->set_byte != from->set_byte) {
      Room was = *room;
      Laid laid;
      GLAY_Result r;
      was.stop = NULL;
      was.from = from->set_byte;
      was.lines_before = from->set_lines;
      was.hyphens_before = from->set_hyphens;
      was.after_break = from->set_after_break != 0;
      if ((r = glay__inline_lay_paragraphs(p, NULL, &was, 0, &laid, error)) != GLAY_OK ||
          (r = set_make(k, &laid, from->set_byte, error)) != GLAY_OK) {
        return r;
      }
      glay__inline_unlay(&laid);
    }
    set_follow(k, room, from->byte);
    k->followed = true;
  }
  /* Lines that are chosen are laid to the end, for all of them are chosen together. */
  room->stop = (k->chosen && !k->followed) || (whole && !(from && from->byte)) ? NULL : s;
  return GLAY_OK;
}

/* Where each line ends, as glay__inline_emit_lines() stacks them, and whether the text ends with them. */
static GLAY_Result measure(LineBreaking * k, const Laid * laid, const GMARK_CSS_Flow * flow, const Room * room, GLAY_Unit top, bool * all,
    bool * clamped, GLAY_Error * error) {
  ClampCount count = k->clamp;
  const Para * ps[2] = {laid->first, laid->rest};
  const GLAYINLINE_Layout * last = NULL;
  size_t n = 0, length = 0, seen = 0;
  for (int i = 0; i < 2; i++) {
    const GLAYINLINE_Layout * lay = ps[i] ? &ps[i]->h->layout : NULL;
    bool counted = false; /* a part of the line before `li` is one of the lines */
    for (size_t li = 0; lay && li < lay->line_count; li++) {
      const GLAYINLINE_Line * l = &lay->lines[li];
      GLAY_Unit gap, high;
      if (!glay__inline_line_beside(lay, li)) {
        counted = false;
        seen++;
      }
      if (glay__inline_phantom(&ps[i]->b, ps[i]->h, l)) {
        continue; /* (the empty line after a last break, the only one, or white space beside a float that lets nothing else in) */
      }
      if (k->clamping && !glay__inline_line_beside(lay, li) && glay__inline_clamp_meet(&count) == CLAMP_FOUND) {
        /* What follows the clamp point is not seen and takes no room: to the breaks the text ends here. */
        k->count = n;
        *all = k->cut = true;
        return GLAY_OK;
      }
      if (counted) {
        k->ends[n - 1] = l->end;
        continue;
      }
      counted = true;
      /* A line with none of the text, after the line that has its end (an empty inline box with edges after a forced
         break), goes where that line goes: nothing could go on from between the two. */
      const bool tail = n && l->start >= ps[i]->b.length;
      n -= tail;
      if (!grow(k, n + 1, error)) {
        return GLAY_ERR_OOM;
      }
      if (!glay__inline_line_gap(ps[i], flow, room, li, false, &gap, clamped) ||
          !glay_unit_from_measure(glay__inline_line_thickness(flow, ps[i]->fit && ps[i]->fit[li] ? &ps[i]->fit[li]->layout.lines[0] : l), &high, clamped)) {
        return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a place that is not a number", "layout-inline");
      }
      if (!n && !tail) {
        k->first = glay_unit_add(top, gap, clamped);
        k->gap = room->floats && !room->letter && glay_unit_cmp(gap, glay_unit_zero()) > 0;
      }
      top = glay_unit_add(glay_unit_add(top, gap, clamped), high, clamped);
      k->bottoms[n] = top;
      if (k->trim) {
        double cut = 0, head = 0;
        GLAY_Result r = glay__inline_trim_line(k->trim, ps[i], li, &head, &cut, error);
        if (r != GLAY_OK) {
          return r;
        }
        if (!glay_unit_from_measure(k->parted ? cut : 0, &k->cuts[n], clamped) || (!tail && !glay_unit_from_measure(k->starts ? head : 0, &k->heads[n], clamped))) {
          return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a trim that is not a number", "layout-inline");
        }
      }
      k->places[n] = seen;
      k->ends[n++] = l->end;
    }
    if (lay) {
      last = lay;
      length = ps[i]->b.length;
    }
  }
  k->count = n;
  *all = !last || last->next_byte >= length;
  return GLAY_OK;
}

/* Where the first `n` lines end. (What `text-box-trim` takes off the first is above the content box, and has no room.) */
static GLAY_Unit bottom(const LineBreaking * k, size_t n, GLAY_Unit top) {
  return n ? k->bottoms[n - 1] : glay_unit_max_of(top, glay_unit_zero());
}

/* Where line `n` ends if a break is after it. */
static GLAY_Unit bottom_at(const LineBreaking * k, size_t n, bool * clamped) {
  return k->trim ? glay_unit_sub(k->bottoms[n], k->cuts[n], clamped) : k->bottoms[n];
}

/* Where line `n` begins if it is the first in its fragmentainer. */
static GLAY_Unit top_at(const LineBreaking * k, size_t n, GLAY_Unit top, bool * clamped) {
  return n && n < k->count && k->trim ? glay_unit_add(bottom(k, n, top), k->heads[n], clamped) : bottom(k, n, top);
}

/* How high the lines from `from` up to `to` are, in a fragmentainer of their own. */
static GLAY_Unit height(const LineBreaking * k, size_t from, size_t to, GLAY_Unit top, bool * clamped) {
  return glay_unit_sub(bottom(k, to, top), top_at(k, from, top, clamped), clamped);
}

/* The tallest piece no break divides: a line, or those `orphans` or `widows` hold together. Fewer than both ask for are not one piece:
   `widows` is dropped. */
static void tallest(LineBreaking * k, GLAY_Unit top, bool begins, bool all, size_t widows, bool * clamped) {
  GLAY_LineBreaks * io = k->io;
  const size_t n = k->count;
  size_t head = !begins ? 1 : k->orphans < k->beside ? k->beside : k->orphans, tail = widows;
  GLAY_Unit most = glay_unit_zero();
  head = head < n ? head : n;
  tail = tail < n ? tail : n;
  if (all && begins && head + tail > n) {
    tail = 0;
  }
  for (size_t i = head; i < n; i++) {
    most = glay_unit_max_of(most, glay_unit_sub(bottom_at(k, i, clamped), top_at(k, i, top, clamped), clamped));
  }
  if (head) {
    most = glay_unit_max_of(most, glay_unit_sub(bottom_at(k, head - 1, clamped), bottom(k, 0, top), clamped));
  }
  if (all) { /* (else more lines follow, and the last of these is one of those above) */
    most = glay_unit_max_of(most, height(k, n - tail, n, top, clamped));
  }
  io->tallest = most;
}

/* The box is to begin in the next fragmentainer, for want of room for its first `lines` lines. */
static void moves(LineBreaking * k, size_t lines, bool * clamped) {
  GLAY_LineBreaks * io = k->io;
  io->push = true;
  if (k->count) {
    lines = lines < k->count ? lines : k->count;
    io->shortage = glay_unit_sub(bottom_at(k, lines ? lines - 1 : 0, clamped), io->room, clamped);
    io->has_shortage = glay_unit_cmp(io->shortage, glay_unit_zero()) > 0;
  }
}

/* No line stays: all go on as they were to, and with `floats` those before the first one stay. */
static void none(LineBreaking * k, Room * room, bool floats, GLAY_BreakAppeal appeal) {
  GLAY_LineBreaks * io = k->io;
  k->none = io->broke = true;
  io->appeal = appeal;
  if (io->from) {
    io->to = *io->from;
  }
  else {
    memset(&io->to, 0, sizeof io->to);
    io->to.set_size = -1;
  }
  if (room->floats) {
    glay__inline_floats_alone(room->floats, floats, glay_unit_to_px(k->first));
    io->to.floats = (uint32_t)room->floats->placed;
    io->to.met = (uint32_t)room->floats->met;
  }
}

GLAY_Result glay__inline_breaking_choose(LineBreaking * k, const Laid * laid, const GMARK_CSS_Flow * flow, Room * room, GLAY_Unit top,
    GLAY_Unit trim_end, bool * again, bool * clamped, GLAY_Error * error) {
  GLAY_LineBreaks * io = k->io;
  const GLAY_LinesData * from = io->from;
  const size_t before = from ? from->lines : 0;
  const bool begins = !from || !from->byte;
  size_t fit = 0, n, stay, orphans = k->orphans, widows, left;
  bool all;
  GLAY_Result r;
  *again = false;
  if (k->settled) {
    return GLAY_OK;
  }
  if ((r = measure(k, laid, flow, room, top, &all, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (all && k->count) {
    k->bottoms[k->count - 1] = glay_unit_sub(k->bottoms[k->count - 1], trim_end, clamped);
    if (k->trim) {
      k->cuts[k->count - 1] = glay_unit_zero();
    }
  }
  while (fit < k->count && glay_unit_cmp(bottom_at(k, fit, clamped), io->room) <= 0 &&
         !(room->floats && (fit ? k->ends[fit - 1] : room->from) >= room->floats->barred)) {
    fit++;
  }
  if (!all && (fit == k->count || !(k->count - fit >= k->widows || glay_unit_cmp(height(k, fit, k->count, top, clamped), io->full) > 0))) {
    k->stop.more = k->stop.more * 2 + k->widows; /* (what `text-box-trim` takes off lets more in than was looked for) */
    *again = true;
    return GLAY_OK;
  }
  n = k->count;
  /* Where `widows` cannot be met, as those lines have no room together even in a fragmentainer of their own (of this one's
     size, the only one that is known), it is dropped, and does not make the fragments before the last one shorter. */
  widows = all && glay_unit_cmp(height(k, n > k->widows ? n - k->widows : 0, n, top, clamped), io->full) <= 0 ? k->widows : 1;
  if (begins && room->letter) {
    /* "avoid breaks between lines alongside an initial letter" (CSS Inline 3, 7.9.2): as `orphans` does. */
    while (k->beside < k->count && glay_unit_to_px(bottom(k, k->beside, top)) + GLAY_UNIT_LEAST_PX / 2 < room->letter->bottom + glay_unit_to_px(top)) {
      k->beside++;
    }
    orphans = orphans < k->beside ? k->beside : orphans;
    if (!glay_unit_from_measure(room->letter->bottom + glay_unit_to_px(top), &io->letter, clamped)) {
      return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave an initial letter a place that is not a number", "layout-inline");
    }
  }
  tallest(k, top, begins, all, widows, clamped);
  if (!io->stop && !io->stays && glay_unit_cmp(io->letter, io->room) > 0) {
    /* The letter is monolithic (7.9.2), and may be longer than its lines are: it goes on whole, and they with it. At the start of a
       fragmentainer it overflows ("truncated or sliced"), and the lines beside it break by their own rules. */
    io->push = io->movable;
    if (!io->push) {
      none(k, room, false, io->yields ? GLAY_BREAK_APPEAL_PERFECT : GLAY_BREAK_APPEAL_LAST_RESORT);
    }
    io->shortage = glay_unit_sub(io->letter, io->room, clamped);
    io->has_shortage = true;
    return GLAY_OK;
  }
  if (io->most && !io->stop && fit >= io->most && n > io->most) {
    /* "The 'widows', 'orphans', and 'break-inside' properties do not affect the position of the forced region break introduced by the
       'max-lines' property" (CSS Overflow 4). */
    stay = io->most;
    io->forced = true;
    goto broke;
  }
  left = all ? (n > widows ? n - widows : 0) : fit; /* as many may stay for `widows` */
  if (io->stop) {
    stay = io->stop > before ? io->stop - before : 1;
    io->appeal = GLAY_BREAK_APPEAL_PERFECT;
  }
  else if (all && fit == n) {
    stay = n;
    if (room->floats && (n ? k->ends[n - 1] : room->from) >= room->floats->barred) {
      /* No line is left, but what its last break clears goes on, and the box does until that has ended. */
      if (!n) {
        none(k, room, true, GLAY_BREAK_APPEAL_PERFECT);
        return GLAY_OK;
      }
      goto broke;
    }
  }
  else if (!fit) {
    if (k->gap || (room->floats && room->from >= room->floats->barred)) {
      /* "Between the content edge of a block container box and the outer edges of its child content ... if there is a (non-zero) gap
         between them" (CSS Fragmentation 3, 4.1, class C): below the floats that keep the line off. */
      none(k, room, true, GLAY_BREAK_APPEAL_PERFECT);
      return GLAY_OK;
    }
    if (!io->stays) {
      if (io->movable) {
        moves(k, orphans, clamped);
      }
      else {
        none(k, room, false, io->yields ? GLAY_BREAK_APPEAL_PERFECT : GLAY_BREAK_APPEAL_LAST_RESORT);
      }
      return GLAY_OK;
    }
    stay = 1;
  }
  else {
    stay = fit < left ? fit : left;
    if (stay < orphans && k->gap) {
      none(k, room, true, GLAY_BREAK_APPEAL_PERFECT);
      return GLAY_OK;
    }
    if (stay < orphans && io->movable) {
      moves(k, fit < orphans ? orphans : n, clamped); /* the break before the box is better, */
      if (n > 1) { /* but where that is avoided: rule 3 is dropped first (CSS Fragmentation 3, 4.4) */
        const size_t least = orphans < fit ? orphans : fit;
        io->best = before + (stay > least ? stay : least < n ? least : n - 1);
        io->best_appeal = io->best - before < orphans ? GLAY_BREAK_APPEAL_ORPHANS : GLAY_BREAK_APPEAL_WIDOWS;
      }
      return GLAY_OK;
    }
    if (stay < orphans) {
      /* No break inside meets both. Where this one stays all the same, `orphans` counts for more: CSS Fragmentation 3, 4.5,
         drops the two together, and web-platform-tests' widows-orphans-018 keeps the lines at the start. */
      const size_t least = orphans < fit ? orphans : fit;
      stay = stay < least ? least : stay;
      stay = stay ? stay : 1;
    }
  }
  k->sliced = io->kind == GLAY_FRAGMENTATION_PAGE && !fit && stay == 1 && glay_unit_cmp(bottom_at(k, 0, clamped), glay_unit_add(io->room, io->beyond, clamped)) > 0;
  if (k->sliced && all && n == 1) {
    k->settled = io->broke = true;
    io->appeal = GLAY_BREAK_APPEAL_PERFECT;
    return GLAY_OK;
  }
  if (!all && stay >= n) {
    k->stop.more = k->stop.more * 2 + stay; /* what follows may be no line at all, but the empty one after a last break */
    *again = true;
    return GLAY_OK;
  }
  /* The best break in it that it passes, whether it is taken or not. */
  {
    size_t best = fit < left ? fit : left;
    io->best = 0;
    if (best >= orphans && best) {
      io->best_appeal = GLAY_BREAK_APPEAL_PERFECT;
      io->best = before + best;
    }
    else if (fit && n > 1) {
      best = best > (orphans < fit ? orphans : fit) ? best : orphans < fit ? orphans : fit;
      best = best < n ? best : n - 1;
      io->best_appeal = best < orphans ? GLAY_BREAK_APPEAL_ORPHANS : GLAY_BREAK_APPEAL_WIDOWS;
      io->best = before + best;
    }
  }
  if (all && stay >= n) {
    k->settled = true;
    if (k->cut && room->stop) {
      room->stop = NULL; /* the lines after the clamp point are there, all of them */
      *again = true;
    }
    return GLAY_OK;
  }
broke:
  io->broke = true;
  if (io->forced || (all && stay == n)) {
    io->appeal = GLAY_BREAK_APPEAL_PERFECT;
  }
  else {
    io->few_widows = all && widows < k->widows && n - stay < k->widows;
    io->appeal = stay < orphans ? GLAY_BREAK_APPEAL_ORPHANS : !all || n - stay >= widows ? GLAY_BREAK_APPEAL_PERFECT : GLAY_BREAK_APPEAL_WIDOWS;
  }
  if (!glay__break_better(io->best_appeal, io->appeal)) {
    io->best = 0;
  }
  {
    /* The room that would let one line more stay, or, where `widows` holds lines back, all of them. */
    const size_t to = stay < fit ? n : fit + 1;
    if (to <= k->count) {
      io->shortage = glay_unit_sub(bottom_at(k, to - 1, clamped), io->room, clamped);
      io->has_shortage = glay_unit_cmp(io->shortage, glay_unit_zero()) > 0;
    }
  }
  memset(&io->to, 0, sizeof io->to);
  io->to.set_size = -1;
  if (k->chosen) {
    if (k->followed) {
      io->to.set_byte = from->set_byte;
      io->to.set_lines = from->set_lines;
      io->to.set_hyphens = from->set_hyphens;
      io->to.set_after_break = from->set_after_break;
    }
    else {
      const Para * p = laid->rest ? laid->rest : laid->first;
      io->to.set_byte = (uint32_t)p->start_byte;
      io->to.set_lines = (uint32_t)p->line_base;
      io->to.set_hyphens = (uint32_t)p->hyph_before;
      io->to.set_after_break = p->after_break;
      if ((r = set_make(k, laid, p->start_byte, error)) != GLAY_OK) {
        return r;
      }
      set_follow(k, room, room->from);
    }
    io->to.set_size = k->width;
  }
  /* Laid once more, to end there: the line before a break may be another (`hyphenate-limit-last`), and nothing after it is
     placed. */
  memset(&k->stop, 0, sizeof k->stop);
  k->stop.length = laid->rest ? laid->rest->b.length : laid->first->b.length;
  k->stop.exact = k->places[stay - 1];
  k->stay = stay;
  k->next = k->ends[stay - 1];
  room->stop = &k->stop;
  room->fragment = io->kind != GLAY_FRAGMENTATION_PAGE ? GLAYINLINE_FRAGMENT_COLUMN
      : io->spread                                      ? GLAYINLINE_FRAGMENT_SPREAD
                                                        : GLAYINLINE_FRAGMENT_PAGE;
  k->settled = *again = true;
  return GLAY_OK;
}

GLAY_Result glay__inline_breaking_end(LineBreaking * k, const Laid * laid, const Room * room, GLAY_Error * error) {
  GLAY_LineBreaks * io = k->io;
  const Para * p = laid->rest ? laid->rest : laid->first;
  const GLAYINLINE_Layout * lay = &p->h->layout;
  size_t lines = glay__inline_line_boxes(lay) + (laid->rest && laid->first ? glay__inline_line_boxes(&laid->first->h->layout) : 0), run, last = lay->line_count;
  if (!io->broke) {
    return GLAY_OK;
  }
  if (k->sliced) {
    /* What does not fit of a line that no page holds is on the next ones (CSS Fragmentation 3, 4.4, lets a UA slice it): each has the
       line whole, as much higher as was shown before. */
    if (io->from) {
      io->to = *io->from;
    }
    else {
      memset(&io->to, 0, sizeof io->to);
      io->to.set_size = -1;
    }
    io->to.shown = glay_unit_to_raw(glay_unit_add(io->room, io->beyond, NULL));
    return GLAY_OK;
  }
  /* Where only what the last break clears is still to come, the text has ended, and the empty line after that break is no line. */
  const bool ended = lay->next_byte == p->b.length && room->floats && room->floats->barred <= lay->next_byte;
  if (ended && last > 1 && glay__inline_phantom(&p->b, p->h, &lay->lines[last - 1])) {
    lines--;
    last--;
  }
  if (lines != k->stop.exact || (lay->next_byte >= p->b.length && !ended) || lay->next_byte <= room->from) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline did not end a flow where it was told to", "layout-inline");
  }
  run = glay__inline_hyphen_run(lay);
  if (run == lay->line_count) {
    run += p->hyph_before;
  }
  memcpy(io->to.fit, &room->fit, sizeof io->to.fit);
  io->to.byte = (uint32_t)lay->next_byte;
  place_say(&p->b, &io->to);
  io->to.lines = (uint32_t)(room->lines_before + k->stay);
  io->to.hyphens = (uint32_t)run;
  io->to.after_break = lay->lines[last - 1].last;
  io->to.floats = (uint32_t)(room->floats ? room->floats->placed : 0);
  io->to.met = (uint32_t)(room->floats ? room->floats->met : 0);
  io->to.clear = room->floats && room->floats->barred <= lay->next_byte ? room->floats->owed : 0;
  if (lay->next_byte != k->next) {
    /* `hyphenate-limit-last` took something off the last line, and the lines after it are not those that were seen. */
    io->to.set_size = -1;
  }
  return GLAY_OK;
}

/* ---- the paragraph, kept from one fragment to the next ---- */

/* A paragraph that broke. Making one costs its whole text, which each of its fragments would do again. It is kept while one
   layout goes on, during which neither boxes nor styles change, and never in a token: that holds a place in a text, and is
   as good without. */
struct KeptParagraph {
  const GLAY_Box * box;
  Para p, q;
  bool twin, clamped, has_percent;
  FirstLine first;
  GMARK_CSS_Flow flow;
  GLAY_Unit content_inline;
  GLAY_Size percent;
  size_t * set; /* LineBreaking::set */
  size_t set_count, set_byte;
  GLAY_InlineAtom * atoms; /* with a reference to each fragment, whose address is thus no other's */
  size_t atom_count;
};

static void kept_free(const GLAY_Allocator * a, struct KeptParagraph * k) {
  if (!k) {
    return;
  }
  for (size_t i = 0; i < k->atom_count; i++) {
    glay_fragment_unref((GLAY_Fragment *)glay__mutable(k->atoms[i].fragment));
  }
  a->free_fn(a->ctx, k->atoms);
  a->free_fn(a->ctx, k->set);
  glay__inline_paragraph_free(a, &k->p);
  glay__inline_paragraph_free(a, &k->q);
  a->free_fn(a->ctx, k);
}

void glay__inline_kept_clear(GLAY_InlineEnv * env) {
  for (size_t i = 0; i < env->kept_count; i++) {
    kept_free(env->a, env->kept[i]);
  }
  env->kept_count = 0;
  glay__inline_shaped_clear(env);
}

void glay__inline_kept_forget(GLAY_InlineEnv * env, const GLAY_Box * box) {
  for (size_t i = env->kept_count; i-- > 0;) {
    if (env->kept[i]->box == box) {
      kept_free(env->a, env->kept[i]);
      env->kept_count--;
      memmove(&env->kept[i], &env->kept[i + 1], (env->kept_count - i) * sizeof(env->kept[0]));
    }
  }
}

static bool same_unit(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_cmp(a, b) == 0;
}

static bool same_atoms(const GLAY_InlineAtom * a, const GLAY_InlineAtom * b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    if (a[i].box != b[i].box || a[i].fragment != b[i].fragment || !same_unit(a[i].margin_inline_start, b[i].margin_inline_start) ||
        !same_unit(a[i].margin_inline_end, b[i].margin_inline_end) || !same_unit(a[i].margin_block_start, b[i].margin_block_start) ||
        !same_unit(a[i].margin_block_end, b[i].margin_block_end)) {
      return false;
    }
  }
  return true;
}

/* A holder of the same paragraph for another layout of it: the lines of the last one are held by their fragments. */
static bool hold_again(const GLAY_Allocator * a, Para * p) {
  Holder * h, * base;
  if (!p->h) {
    return true;
  }
  if (!(h = glay__inline_holder_new(a))) {
    return false;
  }
  base = p->h->base ? p->h->base : p->h;
  *h = *base;
  gcu_atomic_size_init(&h->refs, 1);
  memset(&h->layout, 0, sizeof h->layout);
  h->laid_out = false;
  memset(&h->laid_for, 0, sizeof h->laid_for);
  h->lines_of = NULL;
  h->lent = h->old_lines = NULL;
  h->base = base;
  h->again = true;
  gcu_atomic_size_fetch_add(&base->refs, 1);
  glay__inline_holder_release(p->h);
  p->h = h;
  return true;
}

static void point_to(Para * p, const GMARK_CSS_Flow * flow, const GLAY_Unit * content_inline, const FirstLine * first,
    const GLAY_InlineAtom * atoms, bool * clamped) {
  p->b.flow = flow;
  p->b.indent_basis = content_inline;
  p->b.first = p->b.first ? first : NULL;
  p->b.atoms = atoms;
  p->b.clamped = clamped;
}

GLAY_Result glay__inline_kept_take(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, const GLAY_Unit * content_inline,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, FirstLine * first, Para * p,
    Para * q, bool * twin, LineBreaking * lines, bool * taken, bool * clamped, GLAY_Error * error) {
  struct KeptParagraph * k = NULL;
  *taken = false;
  for (size_t i = 0; a == env->a && i < env->kept_count; i++) {
    if (env->kept[i]->box == box) {
      k = env->kept[i];
      env->kept_count--;
      memmove(&env->kept[i], &env->kept[i + 1], (env->kept_count - i) * sizeof(env->kept[0]));
      break;
    }
  }
  if (!k) {
    return GLAY_OK;
  }
  if (!same_unit(k->content_inline, *content_inline) || memcmp(&k->flow, flow, sizeof *flow) != 0 || k->has_percent != (percent_block != NULL) ||
      (percent_block &&
          (k->percent.kind != percent_block->kind ||
              (percent_block->kind == GLAY_SIZE_DEFINITE && !same_unit(k->percent.value, percent_block->value)))) ||
      k->atom_count != atom_count || !same_atoms(k->atoms, atoms, atom_count)) {
    kept_free(a, k);
    return GLAY_OK;
  }
  if (!hold_again(a, &k->p) || !hold_again(a, &k->q)) {
    kept_free(a, k);
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory going on with a paragraph", NULL);
  }
  *first = k->first;
  *p = k->p;
  *q = k->q;
  *twin = k->twin;
  *clamped = *clamped || k->clamped;
  lines->a = a;
  lines->set = k->set;
  lines->set_count = k->set_count;
  lines->set_byte = k->set_byte;
  k->set = NULL;
  memset(&k->p, 0, sizeof k->p);
  memset(&k->q, 0, sizeof k->q);
  kept_free(a, k);
  point_to(p, flow, content_inline, first, atoms, clamped);
  point_to(q, flow, content_inline, first, atoms, clamped);
  env->kept_uses++;
  *taken = true;
  return GLAY_OK;
}

void glay__inline_kept_put(GLAY_InlineEnv * env, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit content_inline,
    const GLAY_Size * percent_block, const GLAY_InlineAtom * atoms, size_t atom_count, const GLAY_Allocator * a, const FirstLine * first,
    Para * p, Para * q, bool twin, LineBreaking * lines, bool clamped) {
  struct KeptParagraph * k;
  /* (What a column of ruby or an initial letter adds to a paragraph is of the layout it was made in.) */
  glay__inline_unfit(a, p);
  glay__inline_unfit(a, q);
  if (a != env->a || !p->h || env->columns || p->b.letter.on || q->b.letter.on ||
      !(k = (struct KeptParagraph *)a->calloc_fn(a->ctx, 1, sizeof *k))) {
    return; /* without it the next fragment makes its own */
  }
  if (atom_count && !(k->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, atom_count, sizeof *k->atoms))) {
    a->free_fn(a->ctx, k);
    return;
  }
  for (size_t i = 0; i < atom_count; i++) {
    k->atoms[i] = atoms[i];
    k->atoms[i].fragment = atoms[i].fragment ? glay_fragment_ref((GLAY_Fragment *)glay__mutable(atoms[i].fragment)) : NULL;
  }
  k->atom_count = atom_count;
  k->box = box;
  k->flow = *flow;
  k->content_inline = content_inline;
  k->has_percent = percent_block != NULL;
  if (percent_block) {
    k->percent = *percent_block;
  }
  k->first = *first;
  k->set = lines->set;
  k->set_count = lines->set_count;
  k->set_byte = lines->set_byte;
  lines->set = NULL;
  k->twin = twin;
  k->clamped = clamped;
  k->p = *p;
  k->q = *q;
  memset(p, 0, sizeof *p);
  memset(q, 0, sizeof *q);
  if (env->kept_count == GLAY_KEPT_PARAGRAPHS) {
    kept_free(a, env->kept[0]);
    env->kept_count--;
    memmove(&env->kept[0], &env->kept[1], env->kept_count * sizeof(env->kept[0]));
  }
  env->kept[env->kept_count++] = k;
}

void glay__inline_breaking_free(LineBreaking * k) {
  if (k->a) {
    k->a->free_fn(k->a->ctx, k->ends);
    k->a->free_fn(k->a->ctx, k->places);
    k->a->free_fn(k->a->ctx, k->bottoms);
    k->a->free_fn(k->a->ctx, k->cuts);
    k->a->free_fn(k->a->ctx, k->heads);
    k->a->free_fn(k->a->ctx, k->set);
  }
}
