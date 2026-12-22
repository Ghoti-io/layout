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

bool glay__block_settle(BlockLocal * l, const GLAY_MarginStrut * inside) {
  BlockFloats * f = &l->floats;
  GLAY_Unit at = own_start(l, inside);
  if (f->settled) {
    return true;
  }
  f->settled = true;
  f->top = at;
  f->frame.at.block_offset = at;
  if (f->state.settle_only || (f->has_estimate && (f->estimates_differ || glay_unit_cmp(f->estimate, at) != 0))) {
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
      f->settled = true;
      f->top = at.block_offset = space->bfc_offset.block_offset;
    }
  }
  f->frame = glay__context_frame(&l->flow, at, l->inline_size);
  if (!f->settled && !l->leading) {
    GLAY_MarginStrut none = {glay_unit_zero(), glay_unit_zero()};
    (void)glay__block_settle(l, &none);
  }
}

void glay__block_floats_free(const GLAY_Allocator * a, BlockLocal * l) {
  BlockFloats * f = &l->floats;
  glay_exclusions_unref(f->space);
  for (size_t i = 0; f->held && i < f->count; i++) {
    glay_layout_result_unref(f->held[i]);
  }
  for (size_t i = 0; f->text && i < f->count; i++) {
    glay__shape_unref(f->text[i].shape);
  }
  a->free_fn(a->ctx, f->held);
  a->free_fn(a->ctx, f->text);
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
  return (l->trim_start && !l->placed) || l->floats.trimming;
}

void glay__block_child_floats(BlockLocal * l) {
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  GLAY_ConstraintSpace * space = &l->child_space;
  GLAY_LogicalRect box;
  bool trimmed, own_clear = false;
  unsigned sides = 0;
  GLAY_Unit end = glay_unit_min();
  if (l->on_legend) {
    return;
  }
  if (!f->again) {
    tail_next(l, l->child);
  }
  trimmed = glay__block_child_trimmed(l);
  box.offset.inline_offset = l->child_inline_offset;
  box.offset.block_offset = glay_unit_zero();
  box.size.inline_size = l->child_space.fixed_inline.kind == GLAY_SIZE_DEFINITE ? l->child_space.fixed_inline.value : glay_unit_zero();
  box.size.block_size = glay_unit_zero();
  space->bfc_offset.inline_offset = glay__context_from_box(&f->frame, box, &l->clamped).offset.inline_offset;
  space->exclusions = f->space;
  if (!f->again) {
    memset(ask, 0, sizeof *ask);
    ask->strut = l->strut;
    if (!trimmed) {
      glay_margin_strut_append(&ask->strut, l->child_margin_start);
    }
    if (!glay_box_anonymous(l->child)) {
      (void)glay__clear_sides(gmark_css_computed_root(glay__block_style_of(l->child), l->data->props->clear), &l->flow, &sides);
    }
    if (sides) {
      f->reads = true;
      end = glay__exclusions_end(f->space, sides);
      own_clear = glay_unit_cmp(end, glay_unit_min()) != 0;
    }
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
  /* What this box has placed at an estimate decides whether the child is laid out here at all. */
  space->float_state.settle_only = l->leading && !f->settled && (f->state.settle_only || f->has_estimate);
}

static bool reads_floats(const GLAY_Dependencies * deps) {
  return glay_deps_has(deps, GLAY_FIELD_EXCLUSIONS) && !(deps->loose & (1u << GLAY_FIELD_EXCLUSIONS));
}

GLAY_Result glay__block_child_settles(BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_Dependencies * deps = glay_layout_result_deps(res);
  BlockFloats * f = &l->floats;
  BlockAsk * ask = &f->ask;
  bool trimmed = glay__block_child_trimmed(l), open;
  *place = false;
  if (f->again) {
    f->again = false;
    if (o->settled_only) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box told where it starts settled that again", NULL);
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
  if (!glay__block_shares_context(l->child)) {
    GLAY_LogicalRect box;
    box.size = glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow);
    box.offset.inline_offset = l->child_inline_offset;
    box.offset.block_offset = ask->at;
    f->frame.at.block_offset = own_start(l, &l->strut);
    box = glay__context_from_box(&f->frame, box, &l->clamped);
    if (narrowed(l, ask->at, box.size.block_size, &box)) {
      f->reads = true;
      return glay__box_table(l->child)->part == GLAY_TABLE_BOX_WRAPPER
          ? glay__block_refusal_add(l->allocator, l, l->child, "a table beside a float", "7.T6", error)
          : glay__block_refusal_add(l->allocator, l, l->child, "a formatting context beside a float", "7.F4", error);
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

/* ---- the floats themselves ---- */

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
  cf = gmark_css_computed_flow(cs);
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
    if ((r = glay__float_inline_size(props, box, cs, &l->flow, l->content_inline, &l->child_percent_block, &l->content_block,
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
  if (orthogonal) {
    /* The space is in this box's flow: the float's own inline size is its block-axis size here. */
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  *glay_step_state(step) = BLOCK_FLOAT_LAID_OUT;
  glay_step_layout(step, box, &l->child_space);
  return GLAY_OK;
}

/* Take the layout `res` of a float: what it takes to place it. */
static GLAY_Result float_read(const GLAY_BlockModeData * data, const GLAY_Limits * limits, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_InlineFloat * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  GLAY_Result r;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  memset(out, 0, sizeof *out);
  out->box = l->child;
  out->fragment = glay_layout_result_fragment(res);
  if (!data->inl || !glay__float_side(gmark_css_computed_root(cs, data->inl->p.float_), &l->flow, &out->side)) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float goes to no side", "float");
  }
  (void)glay__clear_sides(gmark_css_computed_root(cs, data->props->clear), &l->flow, &out->clear);
  l->child_sized = false;
  if ((r = glay__float_margins(data->props, l->child, cs, &l->flow, l->content_inline, &out->margins, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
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

/* Place a float met among this box's block-level children (CSS 2 §9.5.1): no higher than where the next block would be. That
   is never above the content box or an earlier block (rules 4 and 5) but after a negative margin, where the text leaves a
   float's place undefined. */
static GLAY_Result float_place(GLAY_ModeStep * step, BlockLocal * l, const GLAY_InlineFloat * fl, const GLAY_LayoutResult * res,
    GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  GLAY_LogicalRect content = content_in_context(l), box;
  GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  GLAY_ExclusionSpace * after = NULL;
  GLAY_FloatPlace place;
  GLAY_Exclusion put;
  GLAY_LogicalOffset at;
  GLAY_Unit margin[4], inset[4];
  unsigned sides = 0;
  size_t index;
  GLAY_Result r;
  f->reads = true;
  if (l->clamp.active && (r = glay__block_refusal_add(l->allocator, l, fl->box, "a float in a line clamp", "7.F5", error)) != GLAY_OK) {
    return r;
  }
  memset(&place, 0, sizeof place);
  place.side = fl->side;
  place.clear = fl->clear;
  place.top = content.offset.block_offset;
  if (!l->leading) {
    place.top = glay_unit_add(glay_unit_add(place.top, l->pos, &l->clamped), glay_margin_strut_sum(&l->strut), &l->clamped);
  }
  place.inline_start = content.offset.inline_offset;
  place.inline_end = glay_unit_add(content.offset.inline_offset, content.size.inline_size, &l->clamped);
  place.size = glay__float_margin_box(glay_fragment_size_in(fl->fragment, &l->flow), &fl->margins, &l->clamped);
  glay__float_position(f->space, &place, &put, NULL, &l->clamped);
  put.shape = fl->shape;
  if ((r = glay__float_add(glay_step_limits(step), l->allocator, f->space, &put, &after, error)) != GLAY_OK) {
    return r;
  }
  glay_exclusions_unref(f->space);
  f->space = after;
  if (l->leading) {
    if (!f->settled) {
      glay__block_estimate(l, place.top);
    }
    if (glay_unit_cmp(glay_unit_add(put.rect.offset.block_offset, put.rect.size.block_size, &l->clamped), place.top) > 0) {
      f->adjoining |= fl->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
    }
  }
  box = glay__context_to_box(&f->frame, put.rect, &l->clamped);
  {
    /* Its margin box, before any relative positioning, is content of this box that a scroll container has its padding after
       (CSS Overflow 3, 2.2), as an in-flow child's is. */
    GLAY_Unit end = glay_unit_add(box.offset.block_offset, box.size.block_size, &l->clamped);
    glay__block_inflow_reach(l, glay_unit_add(box.offset.inline_offset, box.size.inline_size, &l->clamped), end);
    l->trail_reach = glay_unit_max_of(l->trail_reach, end);
  }
  at = glay__float_border_offset(box.offset, &fl->margins, &l->clamped);
  if ((r = glay__relative_offset(l->data->props, glay__block_style_of(fl->box), &basis, &at, &l->clamped, error)) != GLAY_OK ||
      (r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(fl->fragment), at, error)) != GLAY_OK) {
    return r;
  }
  index = glay__fragment_builder_child_count(l->builder) - 1;
  glay__physical_edges(&l->flow, fl->margins.inline_start, fl->margins.inline_end, fl->margins.block_start, fl->margins.block_end, margin);
  glay__fragment_builder_set_child_margins(l->builder, index, margin);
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

GLAY_Result glay__block_float_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  BlockFloats * f = &l->floats;
  GLAY_InlineFloat one;
  GLAY_Result r;
  if (!res) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float answered with no layout", NULL);
  }
  if ((r = float_read(data, glay_step_limits(step), l, res, &one, error)) != GLAY_OK) {
    return r;
  }
  if (l->ifc) {
    f->text[f->at] = one;
    f->held[f->at++] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    l->child = NULL;
    return GLAY_OK;
  }
  tail_next(l, l->child);
  r = float_place(step, l, &one, res, error);
  glay__shape_unref(one.shape); /* (the space has its own) */
  if (r != GLAY_OK) {
    return r;
  }
  return glay__block_in_flow_noting(l, glay_box_next_sibling(l->child), &l->child, error);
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
  f->text = (GLAY_InlineFloat *)a->calloc_fn(a->ctx, n, sizeof *f->text);
  f->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *f->held);
  if (!f->text || !f->held) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's floats", NULL);
  }
  f->count = n;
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
  out.floats = f->text;
  out.count = f->count;
  out.limits = glay_step_limits(step);
  return out;
}

GLAY_Result glay__block_text_floats_oofs(BlockLocal * l, const GLAY_InlineFloats * floats, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  size_t from = glay__fragment_builder_child_count(l->builder) - (floats->refused ? 0 : f->count);
  for (size_t i = 0; i < f->count && !floats->refused; i++) {
    GLAY_Result r = glay__oof_take(l->allocator, &l->oof, f->held[i], &l->flow, from + i, &l->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__block_text_floats_take(BlockLocal * l, const GLAY_InlineFloats * floats, bool has_lines, GLAY_Unit size, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  GLAY_Unit from = glay__block_content_block_start(l);
  GLAY_Result r;
  f->reads = f->reads || floats->reads || f->count != 0;
  if (floats->after) {
    glay_exclusions_unref(f->space);
    f->space = floats->after;
  }
  if (floats->refused) {
    r = floats->refused == GLAY_INLINE_FLOATS_BY_LETTER
            ? glay__block_refusal_add(l->allocator, l, l->box, "a float beside an initial letter", "7.F5", error)
            : glay__block_refusal_add(l->allocator, l, l->box, "a float in a line clamp", "7.F5", error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (f->count && !floats->refused) {
    glay__block_inflow_reach(l, floats->reach.inline_offset, floats->reach.block_offset);
  }
  if (has_lines) {
    if (glay__block_settle(l, &l->strut)) {
      band_add(l, from, glay_unit_add(from, size, &l->clamped));
    }
    return GLAY_OK;
  }
  for (size_t i = 0; i < f->count && l->leading; i++) {
    const GLAY_InlineFloat * fl = &f->text[i];
    if (!f->settled) {
      glay__block_estimate(l, floats->content.offset.block_offset);
    }
    if (glay_unit_cmp(glay__float_margin_box(glay_fragment_size_in(fl->fragment, &l->flow), &fl->margins, &l->clamped).block_size,
            glay_unit_zero()) > 0) {
      f->adjoining |= fl->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
    }
  }
  return GLAY_OK;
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

/* ---- the box's answer ---- */

GLAY_Unit glay__block_floats_end(BlockLocal * l, GLAY_Unit content) {
  GLAY_Unit end = glay__exclusions_end(l->floats.space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END);
  if (!l->independent || glay_unit_cmp(end, glay_unit_min()) == 0) {
    return content;
  }
  return glay_unit_max_of(content, glay_unit_sub(end, glay__block_content_block_start(l), &l->clamped));
}

void glay__block_floats_answer(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps) {
  BlockFloats * f = &l->floats;
  if (l->independent) {
    return;
  }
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
