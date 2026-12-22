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

/* The side `left` names: the inline start of a left-to-right flow in every writing mode, and upright vertical text is
   left to right whatever its `direction` (CSS Writing Modes 4, 5.1). */
static GLAY_ExclusionSide line_left(const GMARK_CSS_Flow * cb) {
  bool vertical = cb->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || cb->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR;
  bool ltr = cb->direction == GMARK_CSS_DIRECTION_LTR ||
      (vertical && cb->text_orientation == GMARK_CSS_TEXT_ORIENTATION_UPRIGHT);
  return ltr ? GLAY_EXCLUSION_INLINE_START : GLAY_EXCLUSION_INLINE_END;
}

bool glay__float_side(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, GLAY_ExclusionSide * side) {
  GLAY_ExclusionSide left = line_left(cb);
  if (glay__is_keyword(value, "left")) {
    *side = left;
  }
  else if (glay__is_keyword(value, "right")) {
    *side = left == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_INLINE_END : GLAY_EXCLUSION_INLINE_START;
  }
  else if (glay__is_keyword(value, "inline-start")) {
    *side = GLAY_EXCLUSION_INLINE_START;
  }
  else if (glay__is_keyword(value, "inline-end")) {
    *side = GLAY_EXCLUSION_INLINE_END;
  }
  else {
    return false;
  }
  return true;
}

bool glay__clear_sides(const GMARK_CSS_Value * value, const GMARK_CSS_Flow * cb, unsigned * sides) {
  GLAY_ExclusionSide side;
  if (glay__is_keyword(value, "none")) {
    *sides = 0;
  }
  else if (glay__is_keyword(value, "both")) {
    *sides = GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END;
  }
  else if (glay__float_side(value, cb, &side)) {
    *sides = side == GLAY_EXCLUSION_INLINE_START ? GLAY_EXCLUSION_SIDE_START : GLAY_EXCLUSION_SIDE_END;
  }
  else {
    return false;
  }
  return true;
}

GLAY_Result glay__float_inline_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Flow * flow, GLAY_Unit cb_inline, const GLAY_Size * block_basis, const GLAY_Size * block_avail,
    const GLAY_Intrinsic * sizes, GLAY_Unit * border_box, bool * needs, bool * clamped, GLAY_Error * error) {
  GLAY_Size cb;
  cb.kind = GLAY_SIZE_DEFINITE;
  cb.value = cb_inline;
  return glay__fit_inline_size(props, box, style, flow, &cb, &cb, block_basis, block_avail, NULL, NULL, cb_inline, sizes, false,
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
  fit.side = place->side;
  fit.inline_start = place->inline_start;
  fit.inline_end = place->inline_end;
  fit.size = place->size;
  /* No float before this one starts below it (rule 5), so what is beside its top is all that is ever beside it. */
  fit.size.block_size = glay_unit_zero();
  fit.top = glay_unit_max_of(place->top, glay__exclusions_last_top(space));
  fit.top = glay_unit_max_of(fit.top, glay__exclusions_end(space, place->clear));
  out->side = place->side;
  out->shape = NULL;
  out->rect.size = place->size;
  out->rect.offset.block_offset = glay__exclusions_fit(space, &fit, visits);
  glay__exclusions_room(space, out->rect.offset.block_offset, glay_unit_zero(), &room, visits);
  if (place->side == GLAY_EXCLUSION_INLINE_START) {
    out->rect.offset.inline_offset = glay_unit_max_of(place->inline_start, room.start);
  }
  else {
    out->rect.offset.inline_offset = glay_unit_sub(glay_unit_min_of(place->inline_end, room.end), place->size.inline_size, clamped);
  }
}

GLAY_Result glay__float_add(const GLAY_Limits * limits, const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * placed, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  if ((uint64_t)glay_exclusions_count(space) >= limits->max_floats) {
    glay__error_set(error, GLAY_ERR_LIMIT, "A formatting context has more floats than the limit allows", "max_floats");
    return GLAY_ERR_LIMIT;
  }
  return glay__exclusions_add(allocator, space, placed, out, error);
}
