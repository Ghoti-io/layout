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
 * Floats (float_internal.h; design.md §12, "Floats"): their side, their size and CSS 2 §9.5.1's placement.
 */

#include "float_internal.h"
#include "../core/error_internal.h"

#include <string.h>

/* Whether a flow's inline start is line-right. Upright vertical text is left to right whatever its `direction` (CSS
   Writing Modes 4, 5.1). */
static bool runs_leftward(const GMARK_CSS_Flow * flow) {
  return gmark_css_flow_used_direction(flow) == GMARK_CSS_DIRECTION_RTL;
}

GLAY_ContextFrame glay__context_frame(const GMARK_CSS_Flow * flow, GLAY_LogicalOffset bfc_offset, GLAY_Unit inline_size) {
  GLAY_ContextFrame f;
  f.at = bfc_offset;
  f.inline_size = inline_size;
  f.mirrored = runs_leftward(flow);
  return f;
}

/* An inline offset counted from the box's other edge: its own inverse. */
static void turn(const GLAY_ContextFrame * frame, GLAY_LogicalRect * rect, bool * clamped) {
  if (frame->mirrored) {
    rect->offset.inline_offset = glay_unit_sub(glay_unit_sub(frame->inline_size, rect->offset.inline_offset, clamped),
        rect->size.inline_size, clamped);
  }
}

GLAY_LogicalRect glay__context_from_box(const GLAY_ContextFrame * frame, GLAY_LogicalRect rect, bool * clamped) {
  turn(frame, &rect, clamped);
  rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, frame->at.inline_offset, clamped);
  rect.offset.block_offset = glay_unit_add(rect.offset.block_offset, frame->at.block_offset, clamped);
  return rect;
}

GLAY_LogicalRect glay__context_to_box(const GLAY_ContextFrame * frame, GLAY_LogicalRect rect, bool * clamped) {
  rect.offset.inline_offset = glay_unit_sub(rect.offset.inline_offset, frame->at.inline_offset, clamped);
  rect.offset.block_offset = glay_unit_sub(rect.offset.block_offset, frame->at.block_offset, clamped);
  turn(frame, &rect, clamped);
  return rect;
}

static GLAY_ExclusionSide other(GLAY_ExclusionSide side) {
  return side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
}

bool glay__float_side(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, GLAY_ExclusionSide * side) {
  GLAY_ExclusionSide start = runs_leftward(cb) ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
  if (glay__is_keyword(value, "left")) {
    *side = GLAY_EXCLUSION_INLINE_START;
  }
  else if (glay__is_keyword(value, "right")) {
    *side = GLAY_EXCLUSION_INLINE_END;
  }
  /* CSS Page Floats 3: where the float reference is a line box, "block-start behaves like inline-start" and "block-end behaves like inline-end"; "top" and
     "bottom" are "block-start or inline-start" and "block-end or inline-end" by the writing mode, so they come to the same. */
  else if (glay__is_keyword(value, "inline-start") || glay__is_keyword(value, "block-start") || glay__is_keyword(value, "top")) {
    *side = start;
  }
  else if (glay__is_keyword(value, "inline-end") || glay__is_keyword(value, "block-end") || glay__is_keyword(value, "bottom")) {
    *side = other(start);
  }
  else {
    return false;
  }
  return true;
}

/* Whether the physical `side` is one of the flow's two end sides. */
static bool at_end(const GMARK_CSS_Flow * flow, GMARK_CSS_Side side) {
  return gmark_css_flow_block_side(flow, true) == side || gmark_css_flow_inline_side(flow, true) == side;
}

bool glay__clear_sides(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, unsigned * sides) {
  GLAY_ExclusionSide side = runs_leftward(cb) ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
  if (glay__is_keyword(value, "none")) {
    *sides = 0;
    return true;
  }
  if (glay__is_keyword(value, "both") || glay__is_keyword(value, "both-inline") || glay__is_keyword(value, "both-block") || glay__is_keyword(value, "all")) {
    *sides = GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END;
    return true;
  }
  if (glay__is_keyword(value, "block-end") || (glay__is_keyword(value, "top") && at_end(cb, GMARK_CSS_SIDE_TOP)) ||
      (glay__is_keyword(value, "bottom") && at_end(cb, GMARK_CSS_SIDE_BOTTOM))) {
    side = other(side);
  }
  else if (!glay__is_keyword(value, "block-start") && !glay__is_keyword(value, "top") && !glay__is_keyword(value, "bottom") &&
      !glay__float_side(value, cb, &side)) {
    return false;
  }
  *sides = side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
  return true;
}

GLAY_Result glay__float_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    const GLAY_Intrinsic * sizes, GLAY_Unit * border_box, bool * needs, bool * clamped, GLAY_Error * error) {
  GLAY_Size cb;
  cb.kind = GLAY_SIZE_DEFINITE;
  cb.value = cb_inline;
  return glay__fit_inline_size(props, box, style, flow, &cb, &cb, block_basis, block_avail, 0, NULL, NULL, cb_inline, sizes, false,
      border_box, needs, clamped, error);
}

GLAY_Result glay__float_margins(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, GLAY_Edges * out, bool * clamped, GLAY_Error * error) {
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r = glay__box_read_margins(props, box, style, flow, cb_inline, &is, &ie, &bs, &be, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  out->inline_start = is.value; /* 0 for `auto` */
  out->inline_end = ie.value;
  out->block_start = bs.value;
  out->block_end = be.value;
  return GLAY_OK;
}

GLAY_LogicalSize glay__float_margin_box(GLAY_LogicalSize border_box, const GLAY_Edges * margins, bool * clamped) {
  border_box.inline_size = glay_unit_add(border_box.inline_size,
      glay_unit_add(margins->inline_start, margins->inline_end, clamped), clamped);
  border_box.block_size = glay_unit_add(border_box.block_size,
      glay_unit_add(margins->block_start, margins->block_end, clamped), clamped);
  return border_box;
}

GLAY_LogicalOffset glay__float_border_offset(GLAY_LogicalOffset margin_box, const GLAY_Edges * margins, bool * clamped) {
  margin_box.inline_offset = glay_unit_add(margin_box.inline_offset, margins->inline_start, clamped);
  margin_box.block_offset = glay_unit_add(margin_box.block_offset, margins->block_start, clamped);
  return margin_box;
}

void glay__float_position(const GLAY_ExclusionSpace * space, const GLAY_FloatPlace * place, GLAY_Exclusion * out,
    size_t * visits, bool * clamped) {
  GLAY_ExclusionFit fit;
  GLAY_ExclusionRoom room;
  GLAY_Unit start, end;
  const bool wide = glay_unit_cmp(place->size.inline_size, glay_unit_zero()) > 0;
  fit.side = place->side;
  fit.inline_start = place->inline_start;
  fit.inline_end = place->inline_end;
  fit.size = place->size;
  /* A float wider than its containing block needs that block free of floats, and no more: it sticks out over a float
     beside the block. Rules 3 and 7 would put it below; Chromium and Firefox do not. */
  fit.size.inline_size = glay_unit_min_of(fit.size.inline_size, glay_unit_sub(place->inline_end, place->inline_start, NULL));
  /* No float before this one starts below it (rule 5), so what is beside its top is all that is ever beside it. */
  fit.size.block_size = glay_unit_zero();
  fit.top = glay_unit_max_of(place->top, glay__exclusions_last_top(space));
  fit.top = glay_unit_max_of(fit.top, glay__exclusions_end(space, place->clear));
  /* CSS Inline 3, "Interaction with floats": an inline-start float that originates in lines after an initial letter's first "must
     clear the initial letter". One on the other side may stand beside it. */
  fit.top = glay_unit_max_of(fit.top,
      glay__exclusions_letters_end(space, place->side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END));
  out->side = place->side;
  out->shape = NULL;
  out->letter = false;
  out->rect.size = place->size;
  /* One without a width goes anywhere, also where floats leave less than nothing, as in Chromium and Firefox. */
  out->rect.offset.block_offset = wide ? glay__exclusions_fit(space, &fit, visits) : fit.top;
  glay__exclusions_room(space, out->rect.offset.block_offset, glay_unit_zero(), &room, visits);
  start = glay_unit_max_of(place->inline_start, room.start);
  end = glay_unit_min_of(place->inline_end, room.end);
  if (!wide && glay_unit_cmp(end, start) < 0) {
    /* There it is at the containing block's inline-start end of the room, whichever its side. */
    start = place->mirrored ? end : start;
    end = start;
  }
  out->rect.offset.inline_offset =
      place->side == GLAY_EXCLUSION_INLINE_START ? start : glay_unit_sub(end, place->size.inline_size, clamped);
}

/* The place for the float at `y`, in one of the `room`'s pieces, from its own side on. */
static bool place_at(const GLAY_ExclusionSpace * space, const GLAY_FloatPlace * place, const GLAY_WrapRoom * room, GLAY_Unit y, GLAY_Exclusion * out,
    size_t * visits, bool * clamped) {
  const bool start = place->side == GLAY_EXCLUSION_INLINE_START;
  for (size_t i = 0; i < room->count; i++) {
    const GLAY_WrapSpan * s = &room->span[start ? i : room->count - 1 - i];
    GLAY_FloatPlace p = *place;
    if (!glay_unit_from_measure(s->from, &p.inline_start, clamped) || !glay_unit_from_measure(s->to, &p.inline_end, clamped)) {
      return false;
    }
    p.top = y;
    if (glay_unit_cmp(place->size.inline_size, glay_unit_sub(p.inline_end, p.inline_start, clamped)) > 0) {
      continue;
    }
    glay__float_position(space, &p, out, visits, clamped);
    if (glay_unit_cmp(out->rect.offset.block_offset, y) == 0) {
      return true;
    }
  }
  return false;
}

GLAY_Result glay__float_position_around(const GLAY_Allocator * a, const GLAY_ExclusionSpace * space, const GLAY_WrapContext * wrap,
    const GLAY_FloatPlace * place, GLAY_Exclusion * out, size_t * visits, GLAY_WrapWork * work, bool * clamped, GLAY_Error * error) {
  const GLAY_WrapLine line = {glay_unit_to_px(place->inline_start), glay_unit_to_px(place->inline_end), place->mirrored, NULL, 0};
  const GLAY_Unit end = glay__wrap_end(wrap), zero = glay_unit_zero();
  GLAY_FloatPlace below = *place;
  GLAY_WrapRoom room;
  GLAY_Unit y;
  bool found = false;
  GLAY_Result r = GLAY_OK;
  glay__float_position(space, place, out, visits, clamped);
  if (!wrap || glay_unit_cmp(place->size.inline_size, zero) <= 0 || glay_unit_cmp(place->size.block_size, zero) <= 0) {
    return GLAY_OK;
  }
  memset(&room, 0, sizeof room);
  room.a = a;
  y = out->rect.offset.block_offset;
  while (!found && r == GLAY_OK && glay_unit_cmp(y, end) < 0) {
    GLAY_Unit high = place->size.block_size;
    if (place->divided && glay_unit_cmp(y, place->end) < 0) {
      high = glay_unit_min_of(high, glay_unit_sub(place->end, y, clamped));
    }
    if ((r = glay__wrap_room(wrap, &line, glay_unit_to_px(y), glay_unit_to_px(high), line.from, line.to, &room, work, error)) ==
            GLAY_OK &&
        !(found = place_at(space, place, &room, y, out, visits, clamped))) {
      r = glay__wrap_lower(wrap, y, work, &y, error);
    }
  }
  glay__wrap_room_free(&room);
  if (r == GLAY_OK && !found) {
    below.top = glay_unit_max_of(y, place->top);
    glay__float_position(space, &below, out, visits, clamped);
  }
  return r;
}

GLAY_Result glay__float_add(const GLAY_Limits * limits, const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * placed, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  if ((uint64_t)glay_exclusions_count(space) >= limits->max_floats) {
    glay__error_set(error, GLAY_ERR_LIMIT, "A formatting context has more floats than the limit allows", "max_floats");
    return GLAY_ERR_LIMIT;
  }
  return glay__exclusions_add(allocator, space, placed, out, error);
}
