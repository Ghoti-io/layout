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
 * Floats, `clear` and clearance in block layout (CSS 2 §9.5, §8.3.1; design.md §12, "Floats"). A block container places
 * the floats among its block-level children and hands the exclusion space from child to child. Where a box starts is
 * settled by the margins before its first content, so a box whose margins may still grow places its floats at an
 * estimate, and is laid out once more where that was wrong.
 */

#include "../core/box_internal.h"
#include "block_internal.h"
#include "exclusion.h"
#include "float_internal.h"
#include "shape_outside.h"

#include <string.h>

static void strut_add(GLAY_MarginStrut * into, const GLAY_MarginStrut * more) {
  into->positive = glay_unit_max_of(into->positive, more->positive);
  into->negative = glay_unit_min_of(into->negative, more->negative);
}

/* Where a box starts whose margins `strut` begin at `base`, no higher than its clearance puts it. `*held`: at that. */
static GLAY_Unit resolve(BlockLocal * l, GLAY_Unit base, const GLAY_MarginStrut * strut, bool has_clear, GLAY_Unit clear_to,
    bool * held) {
  GLAY_Unit at = glay_unit_add(base, glay_margin_strut_sum(strut), &l->clamped);
  bool low = has_clear && glay_unit_cmp(at, clear_to) < 0;
  if (held) {
    *held = low;
  }
  return low ? clear_to : at;
}

/* Where this box starts, were `inside` the margins of its content that join its own. */
static GLAY_Unit own_start(BlockLocal * l, const GLAY_MarginStrut * inside) {
  BlockFloats * f = &l->floats;
  GLAY_MarginStrut all = f->given;
  if (f->settled) {
    return f->top;
  }
  strut_add(&all, inside);
  return resolve(l, f->state.margin_base, &all, f->state.has_clear, f->state.clear_to, NULL);
}

GLAY_Unit glay__block_starts_at(BlockLocal * l, const GLAY_MarginStrut * inside) {
  return own_start(l, inside);
}

bool glay__block_settle(BlockLocal * l, const GLAY_MarginStrut * inside) {
  BlockFloats * f = &l->floats;
  GLAY_Unit at = own_start(l, inside);
  if (f->settled) {
    return true;
  }
  f->settled = true;
  f->top = at;
  f->frame.at.block_offset = at;
  if (f->state.settle_only || glay__block_break_clip_moved(l, at) || (f->has_estimate && (f->estimates_differ || glay_unit_cmp(f->estimate, at) != 0))) {
    f->stopped = true;
    f->stopped_strut = *inside;
    return false;
  }
  return true;
}

void glay__block_floats_begin(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockFloats * f = &l->floats;
  GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
  f->limits = glay_step_limits(step);
  if (l->independent) {
    f->settled = true;
  }
  else {
    f->space = glay_exclusions_ref(space->exclusions);
    f->state = space->float_state;
    f->given = space->margin_strut;
    f->adjoining = l->leading ? f->state.adjoining : 0;
    at.inline_offset = space->bfc_offset.inline_offset;
    if (space->bfc_settled) {
      f->settled = f->told = true;
      f->top = at.block_offset = space->bfc_offset.block_offset;
    }
  }
  f->frame = glay__context_frame(&l->flow, at, l->inline_size);
  if (!f->settled && !l->leading) {
    GLAY_MarginStrut none = {glay_unit_zero(), glay_unit_zero()};
    (void)glay__block_settle(l, &none);
  }
}

void glay__block_text_floats_drop(const GLAY_Allocator * a, GLAY_InlineFloat * text, GLAY_LayoutResult ** held, size_t count) {
  for (size_t i = 0; held && i < count; i++) {
    glay_layout_result_unref(held[i]);
  }
  for (size_t i = 0; text && i < count; i++) {
    glay__shape_unref(text[i].shape);
  }
  a->free_fn(a->ctx, held);
  a->free_fn(a->ctx, text);
}

void glay__block_floats_free(const GLAY_Allocator * a, BlockLocal * l) {
  BlockFloats * f = &l->floats;
  glay_exclusions_unref(f->space);
  glay__block_text_floats_drop(a, f->text, f->held, f->count);
  f->space = NULL;
  f->held = NULL;
  f->text = NULL;
}

/* A block offset of this box in its formatting context. */
static GLAY_Unit in_context(BlockLocal * l, GLAY_Unit own) {
  return glay_unit_add(own_start(l, &l->strut), own, &l->clamped);
}

/* A band of block offsets in this box whose floats its answer depends on; an empty one is the position `from` alone. */
static void band_add(BlockLocal * l, GLAY_Unit from, GLAY_Unit to) {
  BlockFloats * f = &l->floats;
  to = glay_unit_max_of(to, glay_unit_add(from, glay_unit_from_raw(1, NULL), &l->clamped));
  f->band_from = f->has_band ? glay_unit_min_of(f->band_from, from) : from;
  f->band_to = f->has_band ? glay_unit_max_of(f->band_to, to) : to;
  f->has_band = true;
}

/* The content box in the context, at its first line's height. */
static GLAY_LogicalRect content_in_context(BlockLocal * l) {
  GLAY_LogicalRect r;
  r.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  r.offset.block_offset = glay__block_content_block_start(l);
  r.size.inline_size = l->content_inline;
  r.size.block_size = glay_unit_zero();
  l->floats.frame.at.block_offset = own_start(l, &l->strut);
  return glay__context_from_box(&l->floats.frame, r, &l->clamped);
}

/* What starts at `from` in this box and is `size` high: does a float stand in the content box beside it, or, given `box`,
   a border box in the context, in that? */
static bool narrowed(BlockLocal * l, GLAY_Unit from, GLAY_Unit size, const GLAY_LogicalRect * box) {
  GLAY_LogicalRect content = content_in_context(l);
  GLAY_Unit start = content.offset.inline_offset;
  GLAY_Unit end = glay_unit_add(start, content.size.inline_size, &l->clamped);
  GLAY_ExclusionRoom room;
  band_add(l, from, glay_unit_add(from, size, &l->clamped));
  if (!l->floats.space) {
    return false;
  }
  if (box) {
    start = glay_unit_min_of(start, box->offset.inline_offset);
    end = glay_unit_max_of(end, glay_unit_add(box->offset.inline_offset, box->size.inline_size, &l->clamped));
  }
  glay__exclusions_room(l->floats.space, in_context(l, from), size, &room, NULL);
  return glay_unit_cmp(room.start, start) > 0 || glay_unit_cmp(room.end, end) < 0;
}

/* ---- a child's place among the floats ---- */

/* Whether `box`'s content is in this box's block formatting context. */
bool glay__block_shares_context(const GLAY_Box * box) {
  const GLAY_Mode * m = glay_box_mode(box);
  return m && m->step == glay__block_step && !glay__box_replaced(box) && !((const GLAY_BlockModeData *)m->ctx)->independent;
}

/* The child has clearance: this box's own start is settled without the child's margins, which no longer join it. False
   when this box stops there. */
static bool separate(BlockLocal * l) {
  if (!glay__block_settle(l, &l->strut)) {
    return false;
  }
  if (l->leading) {
    l->leading_strut = l->strut;
    l->leading = false;
    l->pos = glay_unit_zero();
  }
  l->placed = true;
  l->floats.adjoining = 0;
  memset(&l->strut, 0, sizeof l->strut);
  return true;
}

/* The next box to be placed is `box`: the first after the last content, unless one before it is. */
static void tail_next(BlockLocal * l, const GLAY_Box * box) {
  BlockFloats * f = &l->floats;
  if (box == f->trim_from) {
    f->trimming = true;
    memset(&l->strut, 0, sizeof l->strut);
  }
  if (!f->tail) {
    f->tail = box;
    f->tail_floats = glay_exclusions_count(f->space);
  }
}

bool glay__block_tail_trims(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  if (!l->trim_end || l->leading || f->trim_from || !f->tail || glay_exclusions_count(f->space) == f->tail_floats ||
      (glay_unit_cmp(l->strut.positive, glay_unit_zero()) == 0 && glay_unit_cmp(l->strut.negative, glay_unit_zero()) == 0)) {
    return false;
  }
  f->trim_again = true;
  return true;
}

bool glay__block_child_trimmed(const BlockLocal * l) {
  return (l->trim_start && !l->placed) || l->floats.trimming || glay__block_break_cuts_all(l);
}

GLAY_WrapContext * glay__block_wrap_context(BlockLocal * l) {
  const GLAY_LogicalRect content = content_in_context(l);
  return glay__block_wrap_at(l, &content);
}

static void child_floats(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  GLAY_ConstraintSpace * space = &l->child_space;
  GLAY_LogicalRect box;
  bool trimmed, own_clear = false;
  unsigned sides = 0;
  GLAY_Unit end = glay_unit_min(), letters = glay__exclusions_letters_end(f->space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END);
  if (l->on_legend) {
    return;
  }
  if (!f->again && !f->beside.on) {
    tail_next(l, l->child);
  }
  trimmed = glay__block_child_trimmed(l);
  box.offset.inline_offset = l->child_inline_offset;
  box.offset.block_offset = glay_unit_zero();
  box.size.inline_size = l->child_space.fixed_inline.kind == GLAY_SIZE_DEFINITE ? l->child_space.fixed_inline.value : glay_unit_zero();
  box.size.block_size = glay_unit_zero();
  space->bfc_offset.inline_offset = glay__context_from_box(&f->frame, box, &l->clamped).offset.inline_offset;
  space->exclusions = f->space;
  if (f->beside.on) {
    /* A formatting context root: it reads none of what follows. */
    space->bfc_settled = true;
    space->bfc_offset.block_offset = f->beside.y;
    return;
  }
  if (!f->again) {
    memset(ask, 0, sizeof *ask);
    ask->strut = l->strut;
    if (!trimmed) {
      glay_margin_strut_append(&ask->strut, l->child_margin_start);
    }
    if (!glay_box_anonymous(l->child) && !glay__block_break_resumes(l)) {
      (void)glay__clear_sides(gmark_css_computed_root(glay__block_style_of(l->child), l->data->props->clear), &l->flow, &sides);
    }
    if (sides) {
      f->reads = true;
      /* A block's `clear` clears an initial letter too, a float's does not (CSS Inline 3, "Clearing Initial Letters"). */
      end = glay_unit_max_of(glay__exclusions_end(f->space, sides), glay__exclusions_letters_end(f->space, sides));
    }
    if (glay_unit_cmp(letters, glay_unit_min()) != 0 &&
        (!glay__block_shares_context(l->child) || (l->data->inl && glay__inline_starts_with_letter(l->data->inl, l->child)))) {
      /* "If the subsequent block starts with an initial letter, establishes an independent formatting context, or specifies 'clear' ...
         then it must clear the previous block's initial letter." */
      f->reads = true;
      end = glay_unit_max_of(end, letters);
    }
    own_clear = glay_unit_cmp(end, glay_unit_min()) != 0;
    if (l->leading) {
      ask->base = f->state.margin_base;
      strut_add(&ask->strut, &f->given);
      /* Clearance above this box holds what starts it too; of two, the lower. */
      ask->has_clear = f->state.has_clear;
      ask->clear_to = f->state.clear_to;
      if (own_clear && ask->has_clear && glay_unit_cmp(ask->clear_to, end) >= 0) {
        own_clear = false;
      }
    }
    else {
      ask->base = glay_unit_add(glay_unit_add(f->top, glay__block_content_block_start(l), &l->clamped), l->pos, &l->clamped);
    }
    if (own_clear &&
        ((l->leading && (sides & f->adjoining)) ||
            (trimmed && glay_unit_cmp(resolve(l, ask->base, &ask->strut, ask->has_clear, ask->clear_to, NULL), end) < 0))) {
      /* A float that starts where the margins before the child end moves with them, so no margin of the child's takes it past
         the float: it has clearance, whatever its margins are (CSS 2 §9.5.2). A trimmed child's margins do not move it. */
      if (!separate(l)) {
        return;
      }
      ask->settled = ask->cleared = true;
      ask->top = end;
    }
    else {
      if (own_clear) {
        ask->has_clear = ask->own_clear = true;
        ask->clear_to = end;
      }
      ask->top = resolve(l, ask->base, &ask->strut, ask->has_clear, ask->clear_to, NULL);
      ask->settled = trimmed;
      if (l->leading && f->settled && !own_clear) {
        /* This box starts where the child does, and was told where: margins still to come may have a part in it. */
        ask->settled = true;
        ask->top = f->top;
      }
    }
  }
  space->margin_strut = ask->strut;
  space->float_state.margin_base = ask->base;
  space->float_state.adjoining = l->leading ? (uint8_t)f->adjoining : 0;
  space->bfc_settled = ask->settled;
  if (ask->settled) {
    space->bfc_offset.block_offset = ask->top;
    return;
  }
  space->bfc_offset.block_offset = resolve(l, ask->base, &ask->strut, false, glay_unit_zero(), NULL);
  space->float_state.has_clear = ask->has_clear;
  space->float_state.clear_to = ask->has_clear ? ask->clear_to : glay_unit_zero();
  /* What this box has placed at an estimate decides whether the child is laid out here at all; and the lines in a shape of this box's
     are where it starts, which the child's margins say. */
  space->float_state.settle_only = l->leading && !f->settled && (f->state.settle_only || f->has_estimate || l->wrap.shape || l->excl.set.count || glay__line_grid_moves(l));
}

void glay__block_child_floats(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  child_floats(l);
  if (l->on_legend) {
    glay__block_line_tell(l, l->child);
    l->child_space.wrap = glay__wrap_told(&l->excl.told, l->child);
  }
  if (l->on_legend || f->stopped || !(glay__block_wraps(l) || l->lines.now.active)) {
    return;
  }
  if (l->leading && !f->settled && !glay__block_shares_context(l->child) && (l->wrap.shape || l->excl.set.count || glay__line_grid_moves(l))) {
    /* What it wraps around, or the line grid, is where this box is, which the child's margin has a part in. */
    GLAY_MarginStrut inside = l->strut;
    if (!glay__block_child_trimmed(l)) {
      glay_margin_strut_append(&inside, l->child_margin_start);
    }
    if (!glay__block_settle(l, &inside)) {
      return;
    }
  }
  const GLAY_Unit top =
      f->beside.on ? f->beside.y : ask->settled ? ask->top : resolve(l, ask->base, &ask->strut, ask->has_clear, ask->clear_to, NULL);
  glay__block_wrap_child(l, top);
  glay__line_grid_child(l, top);
}

void glay__block_ask_lower(BlockLocal * l, GLAY_Unit top) {
  BlockAsk * ask = &l->floats.ask;
  (void)separate(l); /* (this box's start is settled: it stops nowhere) */
  ask->cleared = ask->settled = true;
  ask->top = top;
  /* No margin puts it there, though one of a box in it that found no room may be how much lower this is: the one is not to be taken for
     the other (beside_unsettles()). */
  ask->base = top;
  memset(&ask->strut, 0, sizeof ask->strut);
  l->floats.again = true;
}

static bool reads_floats(const GLAY_Dependencies * deps) {
  return glay_deps_has(deps, GLAY_FIELD_EXCLUSIONS) && !(deps->loose & (1u << GLAY_FIELD_EXCLUSIONS));
}

/* The child was told that it starts where the margin of a formatting context root in it puts it, and the root does not fit
   there: neither starts there, and the child's start is without that margin. This box's too, where the child starts it. */
static GLAY_Result resettle(BlockLocal * l, const GLAY_LayoutOutputs * o, bool trimmed, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  GLAY_MarginStrut all = ask->strut;
  bool held;
  if (ask->resettled) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box told where it starts settled that again", NULL);
  }
  ask->resettled = true;
  if (l->leading) {
    f->stopped_strut = l->strut;
    if (!trimmed) {
      glay_margin_strut_append(&f->stopped_strut, l->child_margin_start);
      strut_add(&f->stopped_strut, &o->start_margin_strut);
    }
    f->stopped = true;
    return GLAY_OK;
  }
  strut_add(&all, &o->start_margin_strut);
  if (!ask->cleared || ask->own_clear) {
    ask->top = resolve(l, ask->base, &all, ask->has_clear, ask->clear_to, &held);
  }
  f->again = true;
  return GLAY_OK;
}

/* The answer to a root whose place is sought: `*done` where that is found, else it is to be laid out again. */
static GLAY_Result beside_settles(BlockLocal * l, const GLAY_LayoutResult * res, bool * done, GLAY_Error * error);

GLAY_Result glay__block_child_settles(BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_Dependencies * deps = glay_layout_result_deps(res);
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  bool trimmed = glay__block_child_trimmed(l), open, beside = false;
  *place = f->beside.found = false;
  if (f->beside.on) {
    bool done;
    GLAY_Result r = beside_settles(l, res, &done, error);
    if (r != GLAY_OK || !done) {
      return r;
    }
    beside = true;
    if (f->beside.pushed) {
      *place = true;
      return GLAY_OK;
    }
  }
  if (f->again) {
    f->again = false;
    if (o->settled_only) {
      return resettle(l, o, trimmed, error);
    }
  }
  else {
    GLAY_MarginStrut inside = l->strut;
    if (!trimmed) {
      glay_margin_strut_append(&inside, l->child_margin_start);
      strut_add(&inside, &o->start_margin_strut);
    }
    if (!ask->settled) {
      GLAY_MarginStrut all = ask->strut;
      bool held;
      strut_add(&all, &o->start_margin_strut);
      ask->top = resolve(l, ask->base, &all, ask->has_clear, ask->clear_to, &held);
      ask->cleared = held && ask->own_clear;
    }
    open = o->collapsed_through && !ask->cleared && l->leading && !f->settled;
    if (open) {
      /* The child ends where it starts, and that moves with the margins still to come, and its floats with it. */
      if (o->has_float_estimate) {
        glay__block_estimate(l, o->float_estimate);
        f->estimates_differ = f->estimates_differ || o->float_estimates_differ;
      }
    }
    else {
      if (ask->cleared ? !f->ask.settled && !separate(l) : l->leading && !glay__block_settle(l, &inside)) {
        return GLAY_OK;
      }
      if (o->settled_only ||
          (o->has_float_estimate && (o->float_estimates_differ || glay_unit_cmp(o->float_estimate, ask->top) != 0))) {
        ask->settled = f->again = true;
        return GLAY_OK;
      }
    }
    if (l->leading && o->collapsed_through) {
      f->adjoining |= o->adjoining_floats;
    }
  }
  *place = true;
  ask->at = glay_unit_sub(ask->top, own_start(l, &l->strut), &l->clamped);
  if (l->leading) {
    ask->at = glay_unit_zero(); /* (this box starts where the child does) */
  }
  if (beside) {
    return GLAY_OK;
  }
  if (!glay__block_shares_context(l->child)) {
    GLAY_LogicalRect box;
    box.size = glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow);
    box.offset.inline_offset = l->child_inline_offset;
    box.offset.block_offset = ask->at;
    f->frame.at.block_offset = own_start(l, &l->strut);
    box = glay__context_from_box(&f->frame, box, &l->clamped);
    if (narrowed(l, ask->at, box.size.block_size, &box)) {
      f->reads = true;
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A formatting context root was placed under a float", NULL);
    }
    return GLAY_OK;
  }
  if (reads_floats(deps)) {
    f->reads = true;
    glay_exclusions_unref(f->space);
    f->space = glay_exclusions_ref(o->exclusions);
  }
  else if (glay_deps_has(deps, GLAY_FIELD_EXCLUSIONS)) {
    /* The band is of the start its space estimated, widened by the margins its content can move it by. */
    band_add(l, glay_unit_sub(glay_unit_add(ask->at, deps->clear_from, &l->clamped), o->start_margin_strut.negative, &l->clamped),
        glay_unit_sub(glay_unit_add(ask->at, deps->clear_to, &l->clamped), o->start_margin_strut.positive, &l->clamped));
  }
  return GLAY_OK;
}

void glay__block_estimate(BlockLocal * l, GLAY_Unit at) {
  BlockFloats * f = &l->floats;
  if (f->has_estimate) {
    f->estimates_differ = f->estimates_differ || glay_unit_cmp(f->estimate, at) != 0;
    return;
  }
  f->has_estimate = true;
  f->estimate = at;
}

/* ---- a formatting context root beside floats (CSS 2 §9.5) ---- */

/* The room at the start tried, over the block size known. */
static void beside_room(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  BlockBeside * b = &f->beside;
  GLAY_LogicalRect content = content_in_context(l);
  GLAY_Unit start = content.offset.inline_offset, end = glay_unit_add(start, content.size.inline_size, &l->clamped);
  GLAY_Unit width = content.size.inline_size;
  GLAY_ExclusionRoom room, at;
  glay__exclusions_room(f->space, b->y, b->high, &room, &f->steps);
  at = room;
  if (glay_unit_cmp(b->high, glay_unit_zero()) > 0) {
    glay__exclusions_room(f->space, b->y, glay_unit_zero(), &at, &f->steps);
  }
  b->narrow = glay_unit_cmp(room.start, start) > 0 || glay_unit_cmp(room.end, end) < 0;
  /* Floats of the two sides that pass one another leave nothing, and one that is wider than the content box leaves nothing at
     the root's own top, which one that goes on has behind it (both browsers). */
  b->closed = (!glay__block_break_resumes(l) && glay_unit_cmp(glay_unit_min_of(at.end, end), glay_unit_max_of(at.start, start)) < 0) ||
      (glay_unit_cmp(room.start, glay_unit_min()) != 0 && glay_unit_cmp(room.end, glay_unit_max()) != 0 &&
          glay_unit_cmp(room.end, room.start) < 0);
  b->lo = glay_unit_cmp(room.start, glay_unit_min()) == 0 ? room.start : glay_unit_sub(room.start, start, &l->clamped);
  b->hi = glay_unit_cmp(room.end, glay_unit_max()) == 0 ? room.end : glay_unit_sub(room.end, start, &l->clamped);
  if (f->frame.mirrored) {
    GLAY_Unit lo = b->lo;
    b->lo = glay_unit_cmp(b->hi, glay_unit_max()) == 0 ? glay_unit_min() : glay_unit_sub(width, b->hi, &l->clamped);
    b->hi = glay_unit_cmp(lo, glay_unit_min()) == 0 ? glay_unit_max() : glay_unit_sub(width, lo, &l->clamped);
  }
  b->from = glay_unit_max_of(b->lo, glay_unit_zero());
  b->to = glay_unit_max_of(glay_unit_min_of(b->hi, width), b->from);
}

/* Where this box starts with the margin of the root it leads with, or without it. */
static GLAY_Unit start_with(BlockLocal * l, bool margin) {
  BlockFloats * f = &l->floats;
  GLAY_MarginStrut all = f->given;
  strut_add(&all, &l->strut);
  if (margin && !glay__block_child_trimmed(l)) {
    glay_margin_strut_append(&all, l->child_margin_start);
  }
  return resolve(l, f->state.margin_base, &all, f->state.has_clear, f->state.clear_to, NULL);
}

/* Whether this box was told the start it has with the root's margin, and has another without: it stops, to be told that. */
static bool beside_unsettles(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  if (!f->told || glay_unit_cmp(start_with(l, true), f->top) != 0 || glay_unit_cmp(start_with(l, false), f->top) == 0) {
    return false;
  }
  f->stopped = true;
  f->stopped_strut = l->strut;
  return true;
}

void glay__block_beside_begin(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  BlockBeside * b = &f->beside;
  if (l->on_legend || b->on || glay__rhythm_probes(l) || !glay_exclusions_count(f->space) || (glay_box_anonymous(l->child) && !glay__table_wrapper(l->child)) ||
      glay__block_shares_context(l->child)) {
    return;
  }
  l->child_inline_offset = glay_unit_zero();
  memset(&l->child_space, 0, sizeof l->child_space);
  glay__block_child_floats(l);
  if (f->stopped) {
    return;
  }
  if (l->leading && !f->settled && (f->state.settle_only || f->has_estimate)) {
    /* The floats this box has placed move with the root's margin: the place is sought among them where they end up. */
    GLAY_MarginStrut inside = l->strut;
    if (!glay__block_child_trimmed(l)) {
      glay_margin_strut_append(&inside, l->child_margin_start);
    }
    if (!glay__block_settle(l, &inside)) {
      return;
    }
  }
  memset(b, 0, sizeof *b);
  b->on = true;
  b->y = f->ask.top;
  if (l->leading && f->told && !f->ask.cleared && glay_unit_cmp(start_with(l, true), f->top) != 0) {
    /* This box was told the start without the root's margin, the root having had no place at the one with it. That margin
       joins none of this box's, also where the root has its place at once now. */
    b->pushed = true;
    (void)separate(l); /* (settled: it stops nowhere) */
    b->y = f->top;
  }
  beside_room(l);
}

GLAY_Unit glay__block_beside_room(BlockLocal * l, const GLAY_Margin * ms, const GLAY_Margin * me) {
  const BlockBeside * b = &l->floats.beside;
  GLAY_Unit from = glay_unit_max_of(b->from, ms->value);
  GLAY_Unit to = glay_unit_min_of(b->to, glay_unit_sub(l->content_inline, me->value, &l->clamped));
  return glay_unit_sub(to, from, &l->clamped);
}

GLAY_Result glay__block_beside_count(BlockLocal * l, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  GLAY_InlineEnv * env = l->data->inl;
  if (env) {
    env->float_steps += f->steps;
    env->root_steps += f->steps;
    f->steps = 0;
    if (env->root_steps > f->limits->max_float_steps) {
      return glay__block_fail(error, GLAY_ERR_LIMIT, "The boxes beside floats took too many steps to place", "max_float_steps");
    }
  }
  return GLAY_OK;
}

/* glay__exclusions_fit(), past what the last search has shown to hold no place. */
static GLAY_Unit beside_seek(BlockFloats * f, GLAY_ExclusionFit * next) {
  const GLAY_ExclusionFit * s = &f->sought;
  GLAY_Unit from = next->top, to;
  const bool known = f->has_sought && s->side == next->side && glay_unit_cmp(next->size.inline_size, s->size.inline_size) >= 0 &&
      glay_unit_cmp(next->size.block_size, s->size.block_size) >= 0 && glay_unit_cmp(next->inline_start, s->inline_start) >= 0 &&
      glay_unit_cmp(next->inline_end, s->inline_end) <= 0 && glay_unit_cmp(from, s->top) >= 0 && glay_unit_cmp(from, f->sought_to) < 0;
  if (known) {
    next->top = f->sought_to;
  }
  to = glay__exclusions_fit(f->space, next, &f->steps);
  if (!known || glay_unit_cmp(to, f->sought_to) > 0) {
    if (known) {
      from = glay_unit_cmp(next->size.inline_size, s->size.inline_size) == 0 && glay_unit_cmp(next->size.block_size, s->size.block_size) == 0 &&
              glay_unit_cmp(next->inline_start, s->inline_start) == 0 && glay_unit_cmp(next->inline_end, s->inline_end) == 0 ? s->top : from;
    }
    f->sought = *next;
    f->sought.top = from;
    f->sought_to = to;
    f->has_sought = true;
  }
  return to;
}

bool glay__block_beside_fits(BlockLocal * l, const BlockBesideFit * fit) {
  BlockFloats * f = &l->floats;
  BlockBeside * b = &f->beside;
  GLAY_Unit room = glay_unit_sub(b->to, b->from, &l->clamped), zero = glay_unit_zero(), need = fit->width;
  GLAY_Unit margins = glay_unit_add(fit->ms.value, fit->me.value, &l->clamped);
  GLAY_ExclusionRoom at;
  GLAY_ExclusionFit next;
  GLAY_LogicalRect content;
  if (!b->narrow) {
    return true;
  }
  b->offset = glay_unit_add(glay_unit_max_of(b->from, fit->ms.value), fit->shift, &l->clamped);
  if (!b->closed && glay_unit_cmp(fit->width, room) <= 0 &&
      (!fit->automatic || glay_unit_cmp(glay_unit_add(room, margins, &l->clamped), zero) >= 0) && glay_unit_cmp(b->offset, b->lo) >= 0 &&
      glay_unit_cmp(glay_unit_add(b->offset, fit->width, &l->clamped), glay_unit_max_of(b->hi, b->from)) <= 0) {
    return true;
  }
  if (!b->pushed) {
    b->pushed = true;
    if (l->leading) {
      /* The root's margin does not join this box's, which starts without it, and the root is sought from there. */
      if (beside_unsettles(l) || !separate(l)) {
        return false;
      }
      b->y = f->top;
      b->high = zero;
      beside_room(l);
      return false;
    }
  }
  if (fit->automatic) {
    need = glay_unit_max_of(need, glay_unit_sub(zero, margins, &l->clamped));
  }
  content = content_in_context(l);
  /* (What fills the fragmentainer would from anywhere lower, so that only where it starts matters.) */
  glay__exclusions_room(f->space, b->y, b->fills && !fit->fixed ? zero : b->high, &at, &f->steps);
  next.side = f->frame.mirrored ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
  next.top = glay_unit_add(glay_unit_max_of(at.same_to, b->y), glay_unit_from_raw(1, NULL), &l->clamped);
  next.inline_start = content.offset.inline_offset;
  next.inline_end = glay_unit_add(next.inline_start, content.size.inline_size, &l->clamped);
  /* (One wider than the content box fits where no float reaches into that.) */
  next.size.inline_size = glay_unit_min_of(need, content.size.inline_size);
  if (!fit->fixed) {
    b->high = zero;
  }
  next.size.block_size = b->high;
  b->y = beside_seek(f, &next);
  beside_room(l);
  return false;
}

static GLAY_Result beside_settles(BlockLocal * l, const GLAY_LayoutResult * res, bool * done, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  BlockBeside * b = &f->beside;
  GLAY_Unit high = glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size;
  *done = false;
  f->again = false;
  b->fills = l->brk.on && glay_fragment_break_token(glay_layout_result_fragment(res)) &&
      glay_unit_cmp(glay_unit_add(b->y, high, &l->clamped), l->brk.end) >= 0;
  if (glay_unit_cmp(high, b->high) > 0) {
    const BlockBeside was = *b;
    b->high = high;
    beside_room(l);
    if (b->narrow != was.narrow || b->closed != was.closed ||
        (b->narrow && (glay_unit_cmp(b->lo, was.lo) != 0 || glay_unit_cmp(b->hi, was.hi) != 0))) {
      /* It is so high that it reaches a float which leaves it less. */
      if (++b->rounds > f->limits->max_restarts) {
        return glay__block_fail(error, GLAY_ERR_LIMIT, "A box beside floats was laid out again more often than the restart limit", "max_restarts");
      }
      f->again = true;
      return GLAY_OK;
    }
  }
  GLAY_Result r = glay__block_beside_count(l, error);
  if (r != GLAY_OK) {
    return r;
  }
  if ((l->child_orthogonal || glay__block_child_narrower(l, glay_layout_result_fragment(res))) &&
      !glay__block_beside_extent(l, glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size)) {
    f->again = !f->stopped;
    return GLAY_OK;
  }
  *done = b->found = true;
  b->on = false;
  if (b->narrow || b->pushed) {
    f->reads = true;
  }
  if (b->pushed) {
    BlockAsk * ask = &f->ask;
    (void)separate(l); /* (this box's start is settled: it stops nowhere) */
    ask->cleared = ask->settled = true;
    ask->top = b->y;
    ask->at = glay_unit_sub(ask->top, own_start(l, &l->strut), &l->clamped);
  }
  else {
    band_add(l, glay_unit_sub(b->y, own_start(l, &l->strut), &l->clamped),
        glay_unit_add(glay_unit_sub(b->y, own_start(l, &l->strut), &l->clamped), b->high, &l->clamped));
  }
  return GLAY_OK;
}

/* ---- the floats themselves ---- */

/* Where a float met among this box's block-level children goes (CSS 2 §9.5.1), its margin box being of `size`: no higher than where the
   next block would be. That is never above the content box or an earlier block (rules 4 and 5) but after a negative margin, where the
   text leaves a float's place undefined. `*top`: that. */
static GLAY_Result float_where(GLAY_ModeStep * step, BlockLocal * l, GLAY_ExclusionSide side, unsigned clear, GLAY_LogicalSize size, GLAY_Unit * top,
    GLAY_Exclusion * put, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  const GLAY_LogicalRect content = content_in_context(l);
  GLAY_WrapWork work = {0, glay_step_limits(step)->max_shape_steps};
  GLAY_FloatPlace place;
  memset(&place, 0, sizeof place);
  place.side = side;
  place.clear = clear;
  place.top = content.offset.block_offset;
  if (!l->leading) {
    place.top = glay_unit_add(glay_unit_add(place.top, l->pos, &l->clamped), glay_margin_strut_sum(&l->strut), &l->clamped);
  }
  place.inline_start = content.offset.inline_offset;
  place.inline_end = glay_unit_add(content.offset.inline_offset, content.size.inline_size, &l->clamped);
  place.size = size;
  place.mirrored = f->frame.mirrored;
  *top = place.top;
  place.divided = glay__block_break_float_divided(l, &place.top, &place.end);
  return glay__float_position_around(l->allocator, f->space, glay__block_wraps(l) ? glay__block_wrap_moved(l, glay__block_wrap_context(l)) : NULL, &place, put, NULL,
      &work, &l->clamped, error);
}

/* The side the current child floats to, what it clears, and its margins: what goes on after a break has its first one behind it. */
static GLAY_Result float_style(BlockLocal * l, GLAY_InlineFloat * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  const bool goes_on = glay__block_break_float_on(l) && glay__block_break_resumes(l);
  GLAY_Result r;
  if (!l->data->inl || !glay__float_side(gmark_css_computed_root(cs, l->data->inl->p.float_), &l->flow, &out->side)) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float goes to no side", "float");
  }
  out->clear = 0;
  if (!goes_on) {
    (void)glay__clear_sides(gmark_css_computed_root(cs, l->data->props->clear), &l->flow, &out->clear);
  }
  if ((r = glay__float_margins(l->data->props, l->child, cs, &l->flow, l->content_inline, &out->margins, &l->clamped, error)) == GLAY_OK && goes_on) {
    out->margins.block_start = glay_unit_zero();
  }
  return r;
}

/* A float in a fragmentainer is told where in it it is: its top does not depend on its height. */
static GLAY_Result float_ask_there(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit inline_size, GLAY_Error * error) {
  GLAY_InlineFloat one;
  GLAY_LogicalSize size = {inline_size, glay_unit_zero()};
  GLAY_Exclusion put;
  GLAY_Unit top;
  GLAY_Result r;
  memset(&one, 0, sizeof one);
  if ((r = float_style(l, &one, error)) != GLAY_OK) {
    return r;
  }
  if (l->floats.asking) {
    glay__block_break_float_ask(step, l, l->floats.text[l->floats.asking - 1].edge, one.margins.block_start);
    return GLAY_OK;
  }
  if ((r = float_where(step, l, one.side, one.clear, glay__float_margin_box(size, &one.margins, &l->clamped), &top, &put, error)) != GLAY_OK) {
    return r;
  }
  glay__block_break_float_ask(step, l, put.rect.offset.block_offset, one.margins.block_start);
  return GLAY_OK;
}

GLAY_Result glay__block_float_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_Box * box,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(box);
  GMARK_CSS_Flow cf;
  GLAY_Size cb_inline;
  GLAY_Unit inline_size;
  bool needs = false, orthogonal;
  GLAY_Result r;
  if (!cs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float has no style", NULL);
  }
  l->child = box; /* what a measure asks for */
  const bool table = glay__table_wrapper(box);
  cf = glay__block_flow_of(box, &l->flow);
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  if (glay__box_replaced(box)) {
    /* As an inline replaced element (CSS 2 §10.3.6, §10.6.2). */
    GLAY_ReplacedSpace sp = glay__block_replaced_space(l);
    GLAY_LogicalSize used;
    if ((r = glay__replaced_size(props, box, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    inline_size = used.inline_size;
    orthogonal = false;
  }
  else if (orthogonal) {
    if ((r = glay__block_orthogonal_child_size(props, step, l, cs, &cb_inline, NULL, false, &inline_size, &needs, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    if ((r = table ? glay__block_fit_table(props, l, &cb_inline, &l->content_block, &inline_size, &needs, error)
                   : glay__float_inline_size(props, box, cs, &l->flow, l->content_inline, &l->child_percent_block, &l->content_block,
             l->child_sized ? &l->child_sizes : NULL, &inline_size, &needs, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (needs) {
      glay__block_ask_measure(step, l, &cb_inline);
    }
  }
  if (needs) {
    *glay_step_state(step) = BLOCK_FLOAT_MEASURED;
    return GLAY_OK;
  }
  const GLAY_Size percent_block = glay__box_replaced(box) ? glay__block_replaced_space(l).percent_block : l->child_percent_block;
  glay__child_space(&l->flow, l->content_inline, &percent_block, &l->content_block, inline_size,
      glay_step_space(step)->environment, &l->scrollport, &l->child_space);
  l->child_space.content_inline = true;
  l->child_space.table_captions = table ? l->child_captions : glay_unit_zero();
  if (orthogonal) {
    /* The space is in this box's flow: the float's own inline size is its block-axis size here. */
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  glay__block_line_tell(l, box);
  l->child_space.wrap = glay__wrap_told(&l->excl.told, box);
  *glay_step_state(step) = BLOCK_FLOAT_LAID_OUT;
  if (glay__block_break_float_on(l)) {
    return float_ask_there(step, l, inline_size, error);
  }
  glay_step_layout(step, box, &l->child_space);
  return GLAY_OK;
}

/* Take the layout `res` of a float, whose sides and margins are in `out`: what it takes to place it. */
static GLAY_Result float_read(const GLAY_BlockModeData * data, const GLAY_Limits * limits, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_InlineFloat * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  GLAY_Result r;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  out->box = l->child;
  out->fragment = glay_layout_result_fragment(res);
  l->child_sized = false;
  {
    GLAY_FloatShapeAsk ask = {l->allocator, data->props, data->inl->tree, limits->max_shape_pixels, l->child, cs, out->fragment, &out->margins, &l->flow,
        l->content_inline};
    bool lacks = false;
    if ((r = glay__float_shape(&ask, &out->shape, &lacks, &l->clamped, error)) != GLAY_OK || !lacks) {
      return r;
    }
    return glay__block_refusal_add(l->allocator, l, l->child, "shape-outside: an image, with no image_alpha callback in the styled tree", "-", error);
  }
}

/* Whether the floats in the box are clipped where a line-clamp container's content ends. (One that breaks instead, `continue: discard`, clips
   none.) */
static bool clips(const BlockLocal * l) {
  return l->clamp.active && !l->clamp.breaks;
}

/* Place a float met among this box's block-level children, `goes_on` in the next fragmentainer where that is said. */
static GLAY_Result float_place(GLAY_ModeStep * step, BlockLocal * l, const GLAY_InlineFloat * fl, const GLAY_LayoutResult * res, bool goes_on,
    GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  GLAY_LogicalRect box;
  GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  const GLAY_Unit shown = glay__block_break_float_on(l) ? glay__block_break_shown(l) : glay_unit_zero();
  GLAY_ExclusionSpace * after = NULL;
  GLAY_Unit top;
  GLAY_Exclusion put;
  GLAY_LogicalOffset at;
  GLAY_Unit margin[4], inset[4];
  unsigned sides = 0;
  size_t index;
  GLAY_Result r;
  f->reads = true;
  if ((r = float_where(step, l, fl->side, fl->clear, glay__float_margin_box(glay_fragment_size_in(fl->fragment, &l->flow), &fl->margins, &l->clamped),
           &top, &put, error)) != GLAY_OK) {
    return r;
  }
  /* (One that is not divided has as much of it before this page.) */
  put.rect.offset.block_offset = glay_unit_sub(put.rect.offset.block_offset, shown, &l->clamped);
  put.shape = fl->shape;
  if ((r = glay__float_add(glay_step_limits(step), l->allocator, f->space, &put, &after, error)) != GLAY_OK) {
    return r;
  }
  glay_exclusions_unref(f->space);
  f->space = after;
  if (goes_on) {
    after = NULL;
    const GLAY_ExclusionRest rest = {glay__block_break_float_left(l, res, glay_unit_add(put.rect.offset.block_offset, put.rect.size.block_size, &l->clamped)), glay__exclusion_edge(&put)};
    if ((r = glay__exclusions_rest(l->allocator, f->space, fl->side, rest, &after, error)) != GLAY_OK) {
      return r;
    }
    glay_exclusions_unref(f->space);
    f->space = after;
  }
  if (l->leading) {
    if (!f->settled) {
      glay__block_estimate(l, top);
    }
    if (glay_unit_cmp(glay_unit_add(put.rect.offset.block_offset, put.rect.size.block_size, &l->clamped), top) > 0) {
      f->adjoining |= fl->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
    }
  }
  box = glay__context_to_box(&f->frame, put.rect, &l->clamped);
  if (!clips(l)) { /* (In a line-clamp container it is no part of the scrollable overflow.) */
    /* Its margin box, before any relative positioning, is content of this box that a scroll container has its padding after
       (CSS Overflow 3, 2.2), as an in-flow child's is. */
    GLAY_Unit end = glay_unit_add(box.offset.block_offset, box.size.block_size, &l->clamped);
    glay__block_inflow_reach(l, glay_unit_add(box.offset.inline_offset, box.size.inline_size, &l->clamped), end);
    l->trail_reach = glay_unit_max_of(l->trail_reach, end);
  }
  at = glay__float_border_offset(box.offset, &fl->margins, &l->clamped);
  if ((r = glay__block_float_at(l, fl->box, res, at, error)) != GLAY_OK) {
    return r;
  }
  /* (One of the box's lines that goes on is placed here: the inline boxes it is in move it too.) */
  if ((r = glay__relative_chain(l->data->props, l->data->inl, fl->box, l->box, &basis, glay__box_new_pass(fl->box), &at, &l->clamped, error)) != GLAY_OK ||
      (r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(fl->fragment), at, error)) != GLAY_OK) {
    return r;
  }
  index = glay__fragment_builder_child_count(l->builder) - 1;
  if (glay_unit_cmp(shown, glay_unit_zero()) > 0) {
    glay__fragment_builder_set_child_again(l->builder, index);
  }
  glay__physical_edges(&l->flow, fl->margins.inline_start, fl->margins.inline_end, fl->margins.block_start, fl->margins.block_end, margin);
  glay__fragment_builder_set_child_margins(l->builder, index, margin);
  /* In a line-clamp container it is clipped, and one after the clamp point suppressed (CSS Overflow 4). Not where the content is discarded:
     there a break divides it. */
  if (clips(l)) {
    glay__fragment_builder_set_child_clamped(l->builder, index);
  }
  if (l->clamp_found && (r = glay_fragment_builder_suppress_child(l->builder, index, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__used_relative_insets(l->data->props, glay__block_style_of(fl->box), &basis, &sides, inset, &l->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sides) {
    glay__fragment_builder_set_child_insets(l->builder, index, sides, inset);
  }
  if ((r = glay__mark_sticky(l->data->props, l->allocator, glay__block_style_of(fl->box), &l->flow, l->content_inline, false,
           l->builder, index, NULL, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  return glay__block_oof_from_child(l, res, error);
}

/* The same of one in the box's lines: held for them, or, where they have put it, what the fragmentainer makes of it. */
static GLAY_Result text_float_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_InlineFloat * one, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  const size_t at = f->asking ? f->asking - 1 : f->at;
  GLAY_InlineFloat * to = &f->text[at];
  GLAY_Result r;
  if (f->asking) {
    const BlockFloatFate fate = glay__block_break_float_judge(l, res, to->edge, &one->margins, &one->lacks);
    if (fate == BLOCK_FLOAT_AGAIN) {
      l->child = NULL; /* (it is the next one wanted still) */
      return GLAY_OK;
    }
    one->asked = true;
    one->asked_at = one->edge = to->edge;
    one->late = fate == BLOCK_FLOAT_LATER;
    one->goes_on = fate == BLOCK_FLOAT_GOES_ON;
    glay_break_point_unref(l->brk.float_stop);
    l->brk.float_stop = NULL;
    l->brk.float_moved = false;
  }
  if ((r = float_read(data, glay_step_limits(step), l, res, one, error)) != GLAY_OK) {
    glay__shape_unref(one->shape);
    return r;
  }
  glay__block_break_float_kind(l, one);
  one->whole = f->asking ? to->whole
                         : glay__float_margin_box(glay_fragment_size_in(one->fragment, &l->flow), &one->margins, &l->clamped).block_size;
  glay__shape_unref(to->shape);
  *to = *one;
  glay_layout_result_unref(f->held[at]);
  f->held[at] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  if (!f->asking) {
    f->at++;
  }
  f->asking = 0;
  l->child = NULL;
  return GLAY_OK;
}

bool glay__block_text_float_wanted(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  for (size_t i = f->first; f->rounds && i < f->count; i++) {
    if (f->text[i].wanted) {
      f->asking = i + 1;
      return true;
    }
  }
  return false;
}

GLAY_Result glay__block_float_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  BlockFloats * f = &l->floats;
  BlockFloatFate fate = BLOCK_FLOAT_HERE;
  GLAY_InlineFloat one;
  GLAY_Result r;
  if (!res) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float answered with no layout", NULL);
  }
  memset(&one, 0, sizeof one);
  if ((r = float_style(l, &one, error)) != GLAY_OK) {
    return r;
  }
  if (l->ifc && !glay__block_break_float_kept(l)) {
    return text_float_laid_out(data, step, l, res, &one, error);
  }
  if (glay__block_break_float_on(l)) {
    GLAY_Exclusion put;
    GLAY_Unit top, lacks;
    if ((r = float_where(step, l, one.side, one.clear,
             glay__float_margin_box(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow), &one.margins, &l->clamped), &top, &put, error)) != GLAY_OK) {
      return r;
    }
    if (l->leading && !f->settled) {
      glay__block_estimate(l, top);
    }
    fate = glay__block_break_float_judge(l, res, put.rect.offset.block_offset, &one.margins, &lacks);
    if (fate == BLOCK_FLOAT_AGAIN) {
      return GLAY_OK;
    }
    if ((r = glay__block_break_float(l, res, put.rect.offset.block_offset, one.side, &one.margins, fate, error)) != GLAY_OK ||
        fate == BLOCK_FLOAT_LATER) {
      return r;
    }
  }
  if ((r = float_read(data, glay_step_limits(step), l, res, &one, error)) != GLAY_OK) {
    return r;
  }
  tail_next(l, l->child);
  r = float_place(step, l, &one, res, fate == BLOCK_FLOAT_GOES_ON, error);
  glay__shape_unref(one.shape); /* (the space has its own) */
  if (r != GLAY_OK) {
    return r;
  }
  return glay__block_break_float_next(l, error);
}

GLAY_Result glay__block_text_floats_find(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  BlockFloats * f = &l->floats;
  size_t n = 0;
  for (const GLAY_Box * k = glay__inline_next_float(data->inl, l->box, NULL); k; k = glay__inline_next_float(data->inl, l->box, k)) {
    n++;
  }
  if (!n) {
    return GLAY_OK;
  }
  if (f->text) {
    f->first = l->brk.from ? l->brk.lines_were.floats : 0;
    f->at = f->count; /* they are laid out, but for those that are wanted elsewhere */
    return GLAY_OK;
  }
  f->text = (GLAY_InlineFloat *)a->calloc_fn(a->ctx, n, sizeof *f->text);
  f->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *f->held);
  if (!f->text || !f->held) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's floats", NULL);
  }
  f->count = n;
  if (l->brk.from) {
    /* Those in the fragments before are not laid out again. */
    f->at = f->first = l->brk.lines_were.floats;
    if (f->first > n) {
      return glay__block_fail(error, GLAY_ERR_INVALID, "The break token is of other floats", NULL);
    }
  }
  n = 0;
  for (const GLAY_Box * k = glay__inline_next_float(data->inl, l->box, NULL); k; k = glay__inline_next_float(data->inl, l->box, k)) {
    f->text[n++].box = k;
  }
  return GLAY_OK;
}

GLAY_InlineFloats glay__block_text_floats(GLAY_ModeStep * step, BlockLocal * l) {
  BlockFloats * f = &l->floats;
  GLAY_InlineFloats out;
  memset(&out, 0, sizeof out);
  out.content = content_in_context(l); /* (which brings the frame up to date) */
  out.frame = f->frame;
  out.before = f->space;
  out.wrap = glay__block_wrap_moved(l, glay__block_wrap_at(l, &out.content));
  out.floats = f->text;
  out.count = out.placed = f->count;
  out.first = f->first;
  out.limits = glay_step_limits(step);
  out.suppressed = l->clamp.active && l->clamp_found;
  return out;
}

GLAY_Result glay__block_text_floats_oofs(BlockLocal * l, size_t placed, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  size_t from = glay__fragment_builder_child_count(l->builder) - (placed - f->first);
  for (size_t i = f->first; i < placed; i++) {
    const GLAY_Result r = glay__oof_take(l->allocator, &l->oof, f->held[i], &l->flow, from + (i - f->first), &l->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

void glay__block_text_floats_take(BlockLocal * l, const GLAY_InlineFloats * floats, bool has_lines, GLAY_Unit size) {
  BlockFloats * f = &l->floats;
  GLAY_Unit from = glay__block_content_block_start(l);
  f->reads = f->reads || floats->reads || f->count > f->first;
  if (floats->after) {
    glay_exclusions_unref(f->space);
    f->space = floats->after;
  }
  if (floats->placed > f->first && !clips(l)) {
    glay__block_inflow_reach(l, floats->reach.inline_offset, floats->reach.block_offset);
  }
  if (has_lines) {
    if (glay__block_settle(l, &l->strut)) {
      band_add(l, from, glay_unit_add(from, size, &l->clamped));
    }
    return;
  }
  /* A paragraph of phantom lines only, or of floats only, has no height, but its lines still keep beside the floats that
     are where it starts: its answer holds only where none reaches there. */
  band_add(l, from, from);
  for (size_t i = f->first; i < floats->placed && l->leading; i++) {
    const GLAY_InlineFloat * fl = &f->text[i];
    if (!f->settled) {
      glay__block_estimate(l, floats->content.offset.block_offset);
    }
    if (glay_unit_cmp(glay__float_margin_box(glay_fragment_size_in(fl->fragment, &l->flow), &fl->margins, &l->clamped).block_size,
            glay_unit_zero()) > 0) {
      f->adjoining |= fl->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
    }
  }
}

bool glay__block_has_float(const GLAY_BlockModeData * data, const GLAY_Box * box, bool text) {
  if (text) {
    return glay__inline_next_float(data->inl, box, NULL) != NULL;
  }
  for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
    if (glay__box_floats(k)) {
      return true;
    }
  }
  return false;
}

GLAY_Unit glay__block_static_room(BlockLocal * l, GLAY_Unit at, GLAY_Unit * start) {
  BlockFloats * f = &l->floats;
  GLAY_LogicalRect line = content_in_context(l);
  GLAY_Unit from = line.offset.inline_offset, to = glay_unit_add(from, line.size.inline_size, &l->clamped);
  GLAY_ExclusionRoom room;
  *start = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  band_add(l, at, at);
  if (!f->space) {
    return l->content_inline;
  }
  line.offset.block_offset = in_context(l, at);
  if (l->leading && !f->settled) {
    f->reads = true;
    glay__block_estimate(l, line.offset.block_offset);
  }
  glay__exclusions_line_room(f->space, line.offset.block_offset, glay_unit_zero(), &room, NULL);
  room.start = glay_unit_max_of(room.start, from);
  room.end = glay_unit_min_of(room.end, to);
  if (glay_unit_cmp(room.start, from) == 0 && glay_unit_cmp(room.end, to) == 0) {
    return l->content_inline;
  }
  f->reads = true;
  if (glay_unit_cmp(room.end, room.start) < 0) {
    return l->content_inline; /* No room: at the start of the content box, as a paragraph's (inline_float.c). */
  }
  line.offset.inline_offset = room.start;
  line.size.inline_size = glay_unit_sub(room.end, room.start, &l->clamped);
  *start = glay__context_to_box(&f->frame, line, &l->clamped).offset.inline_offset;
  return line.size.inline_size;
}

GLAY_Unit glay__block_marker_room(BlockLocal * l, const GLAY_ExclusionSpace * before, GLAY_Unit at, GLAY_Unit size, bool end_side) {
  BlockFloats * f = &l->floats;
  GLAY_ExclusionRoom room;
  if (l->independent || !f->settled) {
    return glay_unit_zero();
  }
  band_add(l, at, glay_unit_add(at, size, &l->clamped));
  if (!before) {
    return glay_unit_zero();
  }
  const GLAY_LogicalRect content = content_in_context(l);
  const GLAY_Unit from = content.offset.inline_offset, to = glay_unit_add(from, content.size.inline_size, &l->clamped);
  GLAY_Unit taken;
  glay__exclusions_line_room(before, glay_unit_add(f->top, at, &l->clamped), size, &room, NULL);
  /* (The context's line-left and line-right edges; the box's inline start may be either.) */
  taken = f->frame.mirrored != end_side ? glay_unit_sub(to, glay_unit_min_of(room.end, to), &l->clamped)
                                        : glay_unit_sub(glay_unit_max_of(room.start, from), from, &l->clamped);
  f->reads = f->reads || glay_unit_cmp(taken, glay_unit_zero()) != 0;
  return end_side ? glay_unit_sub(glay_unit_zero(), taken, &l->clamped) : taken;
}

/* ---- the box's answer ---- */

GLAY_Unit glay__block_floats_end(BlockLocal * l, GLAY_Unit content) {
  const unsigned both = GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END;
  GLAY_Unit end = l->clamp_root ? glay_unit_min() : glay__exclusions_end(l->floats.space, both);
  if (!l->clamp_root || !l->clamp_found) {
    /* (An initial letter is content, which such a container holds where all of it is before the clamp point.) */
    end = glay_unit_max_of(end, glay__exclusions_letters_end(l->floats.space, both));
  }
  /* (A line-clamp container does not grow to hold its floats: CSS Overflow 4, they "do not introduce any clearance that
     would make the line-clamp container increase its height", and its automatic block size leaves out "any clipped float".) */
  if (!l->independent || glay_unit_cmp(end, glay_unit_min()) == 0) {
    return content;
  }
  return glay_unit_max_of(content, glay_unit_sub(end, glay__block_content_block_start(l), &l->clamped));
}

void glay__block_floats_answer(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps) {
  BlockFloats * f = &l->floats;
  glay_deps_exact(deps, GLAY_FIELD_WRAP, glay_unit_zero());
  glay__line_grid_answer(l, out, deps);
  if (l->independent) {
    return;
  }
  f->reads = f->reads || l->wrap.now; /* (what its lines keep out of is at places in the context) */
  if (!f->reads && !f->stopped && f->has_band) {
    GLAY_Dependencies band;
    glay_deps_init(&band);
    glay_deps_clear_band(&band, glay_unit_add(f->band_from, out->start_margin_strut.negative, &l->clamped),
        glay_unit_add(f->band_to, out->start_margin_strut.positive, &l->clamped));
    if (glay_deps_check(&band, space, NULL) == GLAY_OK) {
      glay_deps_merge(deps, &band);
    }
    else {
      f->reads = true;
    }
  }
  if (f->reads || f->stopped) {
    glay_deps_exact(deps, GLAY_FIELD_EXCLUSIONS, glay_unit_zero());
    glay_deps_exact(deps, GLAY_FIELD_BFC_OFFSET, glay_unit_zero());
    glay_deps_exact(deps, GLAY_FIELD_MARGIN_STRUT, glay_unit_zero());
    out->exclusions = f->space;
    out->has_bfc_block_offset = f->settled;
    out->bfc_block_offset = f->settled ? f->top : glay_unit_zero();
    out->adjoining_floats = out->collapsed_through ? (uint8_t)f->adjoining : 0;
    out->has_float_estimate = !f->settled && f->has_estimate;
    out->float_estimate = f->estimate;
    out->float_estimates_differ = f->estimates_differ;
  }
}
