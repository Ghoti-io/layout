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
 * Block step sizing (CSS Rhythmic Sizing 1; design.md §12, "Vertical rhythm"): a block-level box whose outer block size is
 * rounded to a multiple of its `block-step-size`, by margins its parent adds or by padding or content the box adds itself.
 */

#include "../core/box_internal.h"
#include "../core/box_table.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "../core/scale.h"
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "flow_internal.h"

#include <math.h>
#include <string.h>

int64_t glay__rhythm_round(int64_t size, int64_t step, GLAY_StepRound round) {
  int64_t over;
  if (step <= 0) {
    return 0;
  }
  if (round == GLAY_STEP_UP && size <= 0) {
    return step - size; /* no size, or less, takes one step */
  }
  over = size % step;
  over = over < 0 ? over + step : over;
  if (!over) {
    return 0;
  }
  return round == GLAY_STEP_UP || (round == GLAY_STEP_NEAREST && 2 * over >= step) ? step - over : -over;
}

bool glay__rhythm_independent(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->block_step_size);
  return v && !glay__is_keyword(v, "none");
}

GLAY_Result glay__rhythm_line_step(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, double * out, bool * clamped,
    GLAY_Error * error) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->line_height_step);
  GLAY_LengthKind kind;
  GLAY_Unit step;
  GLAY_Result r;
  *out = 0;
  if (!v || (r = glay_length_resolve(v, NULL, glay__used_zoom(style), &step, &kind, clamped, error)) == GLAY_OK) {
    *out = v && kind == GLAY_LENGTH_RESOLVED && glay_unit_cmp(step, glay_unit_zero()) > 0 ? glay_unit_to_px(step) : 0;
    r = GLAY_OK;
  }
  return r;
}

double glay__rhythm_line(double height, double step) {
  /* (As layout-inline rounds: less than half a unit over a multiple is that multiple.) */
  return step > 0 && height > 0 ? ceil((height - GLAY_UNIT_LEAST_PX / 2) / step) * step : height;
}

static GLAY_AlignPosition step_align(const GMARK_CSS_Value * v) {
  /* The space goes on the other side: `start` puts it at the end. */
  return glay__is_keyword(v, "start") ? GLAY_ALIGN_START
      : glay__is_keyword(v, "end")    ? GLAY_ALIGN_END
      : glay__is_keyword(v, "center") ? GLAY_ALIGN_CENTER
                                      : GLAY_ALIGN_NORMAL;
}

GLAY_Result glay__rhythm_read(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Rhythm * out, bool * clamped,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const GMARK_CSS_Value * v;
  const GLAY_Box * parent = glay_box_parent(box);
  const GLAY_TableBoxPart part = glay__box_table(box)->part;
  GLAY_LengthKind kind;
  GLAY_Unit step;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!style || (glay_box_anonymous(box) && part != GLAY_TABLE_BOX_WRAPPER) || glay__box_out_of_flow(box) != GLAY_IN_FLOW ||
      (parent && glay__box_flex_container(parent)) || (part && part != GLAY_TABLE_BOX_WRAPPER &&
      part != GLAY_TABLE_BOX_CAPTION)) {
    return GLAY_OK; /* "Applies to: block-level boxes", here those of a block formatting context */
  }
  v = gmark_css_computed_root(style, props->block_step_size);
  if (!v || glay__is_keyword(v, "none")) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, NULL, glay__used_zoom(style), &step, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED || glay_unit_cmp(step, glay_unit_zero()) <= 0) {
    return GLAY_OK;
  }
  out->step = glay_unit_to_raw(step);
  v = gmark_css_computed_root(style, props->block_step_insert);
  out->insert = glay__is_keyword(v, "padding-box") ? GLAY_STEP_PADDING
      : glay__is_keyword(v, "content-box")         ? GLAY_STEP_CONTENT
                                                   : GLAY_STEP_MARGIN;
  v = gmark_css_computed_root(style, props->block_step_round);
  out->round = glay__is_keyword(v, "down") ? GLAY_STEP_DOWN : glay__is_keyword(v, "nearest") ? GLAY_STEP_NEAREST : GLAY_STEP_UP;
  out->align = step_align(gmark_css_computed_root(style, props->block_step_align));
  if (out->align == GLAY_ALIGN_NORMAL && out->insert == GLAY_STEP_MARGIN) {
    /* "if align-self is start, end, or center, treat as that value, otherwise treat as center": those keywords alone. */
    out->align = step_align(gmark_css_computed_root(style, props->align_self));
  }
  else if (out->align == GLAY_ALIGN_NORMAL) {
    /* What `auto` is for the other two the text leaves open; the working group has it follow `align-content`
       (csswg-drafts issue 11206). */
    GLAY_AlignSafety safety;
    glay__align_content(props, style, &out->align, &safety);
  }
  if (out->align == GLAY_ALIGN_NORMAL) {
    out->align = GLAY_ALIGN_CENTER;
  }
  return GLAY_OK;
}

/* What `extra` puts at the start. */
static int64_t start_part(const GLAY_Rhythm * rhythm, int64_t extra) {
  return rhythm->align == GLAY_ALIGN_START ? 0 : rhythm->align == GLAY_ALIGN_END ? extra : extra / 2;
}

GLAY_Result glay__rhythm_margins(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Unit block_size, GLAY_Unit margins,
    GLAY_Unit * start, GLAY_Unit * end, bool * clamped, GLAY_Error * error) {
  GLAY_Rhythm rhythm;
  GLAY_Result r = glay__rhythm_read(props, box, &rhythm, clamped, error);
  *start = *end = glay_unit_zero();
  if (r == GLAY_OK && rhythm.step && rhythm.insert == GLAY_STEP_MARGIN) {
    const int64_t extra = glay__rhythm_round(glay_unit_to_raw(glay_unit_add(block_size, margins, clamped)), rhythm.step, rhythm.round);
    const int64_t first = start_part(&rhythm, extra);
    *start = glay_unit_from_raw(first, clamped);
    *end = glay_unit_from_raw(extra - first, clamped);
  }
  return r;
}

/* ---- the parent's part: extra margin ---- */

bool glay__rhythm_probes(const BlockLocal * l) {
  return l->rhythm.child == l->child && l->rhythm.probing;
}

GLAY_Result glay__rhythm_ask(BlockLocal * l, GLAY_Error * error) {
  const GLAY_BreakToken * t;
  GLAY_Rhythm rhythm;
  GLAY_Result r;
  l->rhythm.again = false;
  if (l->rhythm.child == l->child) {
    return GLAY_OK;
  }
  memset(&l->rhythm, 0, sizeof l->rhythm);
  l->rhythm.child = l->child;
  if (glay__table_wrap_grid(l)) {
    return GLAY_OK;
  }
  if (l->on_legend) {
    return GLAY_OK; /* (legend_place()) */
  }
  if ((r = glay__rhythm_read(l->data->props, l->child, &rhythm, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  /* "When a box fragments, step sizing is applied per fragment": to what goes on of it too, but not to what only overflows it. */
  t = glay__block_break_resumes(l);
  l->rhythm.on = rhythm.step && rhythm.insert == GLAY_STEP_MARGIN && !(t && glay_break_token_ended(t));
  l->rhythm.probing = l->rhythm.on && !t;
  return GLAY_OK;
}

void glay__rhythm_start(BlockLocal * l, GLAY_Margin * start) {
  if (l->rhythm.child == l->child && l->rhythm.on) {
    l->rhythm.own_start = start->value;
    start->value = glay_unit_add(start->value, l->rhythm.start, &l->clamped);
  }
}

GLAY_Result glay__rhythm_place(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
  const bool cut = glay__block_break_truncates(l);
  GLAY_Unit start, end;
  GLAY_Result r;
  if (l->rhythm.child != l->child || !l->rhythm.on) {
    return GLAY_OK;
  }
  if (t && !glay_break_token_ended(t)) {
    /* What fills its fragmentainer has no other size there, and nothing before it; all that the box is alone does not say so. */
    l->rhythm.again = !glay_break_token_before(t) && glay_unit_cmp(l->rhythm.start, glay_unit_zero()) != 0;
    l->rhythm.start = l->rhythm.again ? glay_unit_zero() : l->rhythm.start;
    return GLAY_OK;
  }
  if ((r = glay__rhythm_margins(l->data->props, l->child, glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size,
           glay_unit_add(cut ? glay_unit_zero() : l->rhythm.own_start, l->child_margin_end, &l->clamped), &start, &end, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (cut) {
    /* "additional spacing cannot be added to margins that are truncated or omitted due to unforced fragmentation breaks [...] all extra
       space [...] must be inserted on the opposite side of the fragment". */
    end = glay_unit_add(start, end, &l->clamped);
    start = glay_unit_zero();
  }
  if (l->rhythm.probing) {
    /* What goes before it says where it starts, and so which floats it is beside: it is found from the box laid out with none
       beside it, and stays, whatever block size they leave it. */
    l->rhythm.start = start;
    l->rhythm.probing = false;
    l->rhythm.again = true;
    return GLAY_OK;
  }
  l->child_margin_end = glay_unit_add(l->child_margin_end,
      glay_unit_sub(glay_unit_add(start, end, &l->clamped), l->rhythm.start, &l->clamped), &l->clamped);
  return GLAY_OK;
}

/* ---- the box's part: extra padding or content ---- */

/* The box's margins as its parent reads them, of the axis its step is in, together. */
static GLAY_Result own_margins(const BlockLocal * l, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r = glay__read_margins(l->data->props, (const GMARK_CSS_Computed_Style *)glay_box_style(box), flow, l->margin_basis, &is, &ie,
      &bs, &be, clamped, error);
  if (r == GLAY_OK) {
    *out = l->brk.from ? be.value : glay_unit_add(bs.value, be.value, clamped); /* (that before it is in its first fragment) */
  }
  return r;
}

GLAY_Unit glay__rhythm_padding(const GLAY_Rhythm * rhythm, int64_t extra, GLAY_Unit * start, GLAY_Unit * end, bool * clamped) {
  int64_t s = glay_unit_to_raw(*start), e = glay_unit_to_raw(*end), first = start_part(rhythm, extra), last = extra - first;
  const GLAY_Unit was = *start;
  /* Padding is not negative: what one side cannot give the other does, and what neither can, the content box. */
  if (s + first < 0) {
    last += s + first;
    first = -s;
  }
  if (e + last < 0) {
    first += e + last;
    last = -e;
    first = s + first < 0 ? -s : first;
  }
  *start = glay_unit_from_raw(s + first, clamped);
  *end = glay_unit_from_raw(e + last, clamped);
  return glay_unit_sub(*start, was, clamped);
}

GLAY_Result glay__rhythm_inside(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_Rhythm * rhythm, bool * clamped,
    GLAY_Error * error) {
  GLAY_Result r = glay__rhythm_read(props, box, rhythm, clamped, error);
  if (r == GLAY_OK && rhythm->insert == GLAY_STEP_MARGIN) {
    rhythm->step = 0;
  }
  return r;
}

/* A table's part of `extra`, for its grid: the padding is that box's, and its rows get the rest. "A table does not have padding" where its
   borders collapse (CSS 2 §17.6.2), so there they get all of it. */
static GLAY_Result table_step(BlockLocal * l, const GLAY_Box * box, GLAY_Rhythm * rhythm, int64_t extra, bool across, bool turned,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  GLAY_TableStep * out = &l->table_step;
  GLAY_Unit * const start = across ? turned ? &out->inline_end : &out->inline_start : &out->block_start;
  GLAY_Unit * const end = across ? turned ? &out->inline_start : &out->inline_end : &out->block_end;
  GLAY_Edges padding, border;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  out->content = glay_unit_from_raw(extra, &l->clamped);
  if (rhythm->insert == GLAY_STEP_PADDING && !glay__is_keyword(gmark_css_computed_root(style, l->data->props->border_collapse), "collapse")) {
    if ((r = glay__read_padding_border(l->data->props, style, &l->flow, l->margin_basis, &padding, &border, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    const GLAY_Unit first = across ? turned ? padding.inline_end : padding.inline_start : padding.block_start;
    const GLAY_Unit last = across ? turned ? padding.inline_start : padding.inline_end : padding.block_end;
    *start = first;
    *end = last;
    (void)glay__rhythm_padding(rhythm, extra, start, end, &l->clamped);
    *start = glay_unit_sub(*start, first, &l->clamped);
    *end = glay_unit_sub(*end, last, &l->clamped);
    out->content = glay_unit_sub(out->content, glay_unit_add(*start, *end, &l->clamped), &l->clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__rhythm_orthogonal(BlockLocal * l, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Error * error) {
  GLAY_Rhythm rhythm;
  GLAY_Unit margins;
  int64_t extra;
  GLAY_Result r;
  if (l->data->atomic || l->data->embedded || !l->orthogonal) {
    return GLAY_OK;
  }
  if ((r = glay__rhythm_inside(l->data->props, box, &rhythm, &l->clamped, error)) != GLAY_OK || !rhythm.step) {
    return r;
  }
  if ((r = own_margins(l, box, flow, &margins, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  extra = glay__rhythm_round(glay_unit_to_raw(glay_unit_add(l->inline_size, margins, &l->clamped)), rhythm.step, rhythm.round);
  l->inline_size = glay_unit_max_of(glay_unit_add(l->inline_size, glay_unit_from_raw(extra, &l->clamped), &l->clamped), glay_unit_zero());
  /* The start of the axis is the containing block's. */
  const bool same = gmark_css_flow_inline_side(&l->flow, false) == gmark_css_flow_block_side(flow, false);
  if (l->data->wrapper) {
    l->step_across = extra != 0;
    return l->step_across ? table_step(l, box, &rhythm, extra, true, !same, error) : GLAY_OK;
  }
  if (rhythm.insert == GLAY_STEP_PADDING) {
    (void)glay__rhythm_padding(&rhythm, extra, same ? &l->padding.inline_start : &l->padding.inline_end,
        same ? &l->padding.inline_end : &l->padding.inline_start, &l->clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__rhythm_box(BlockLocal * l, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit * block_size,
    GLAY_Unit * moved, GLAY_Error * error) {
  GLAY_Rhythm rhythm;
  GLAY_Unit margins, size;
  int64_t extra;
  GLAY_Result r;
  *moved = glay_unit_zero();
  if (l->data->atomic || l->data->embedded || l->orthogonal ||
      (l->data->wrapper && l->stepped) ||
      (l->brk.on && (l->brk.next || l->brk.lines.broke || (l->brk.from && glay_break_token_ended(l->brk.from))))) {
    return GLAY_OK;
  }
  if ((r = glay__rhythm_inside(l->data->props, box, &rhythm, &l->clamped, error)) != GLAY_OK || !rhythm.step ||
      (r = own_margins(l, box, flow, &margins, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  extra = glay__rhythm_round(glay_unit_to_raw(glay_unit_add(*block_size, margins, &l->clamped)), rhythm.step, rhythm.round);
  if (!extra) {
    return GLAY_OK;
  }
  size = glay_unit_max_of(glay_unit_add(*block_size, glay_unit_from_raw(extra, &l->clamped), &l->clamped), glay_unit_zero());
  if (!glay__block_break_takes(l, size)) {
    return GLAY_OK;
  }
  if (l->brk.from) {
    rhythm.align = GLAY_ALIGN_START; /* its start is behind it */
  }
  if (l->data->wrapper) {
    /* Its rows share what they get as they share a `height`: the grid is laid out once more, told of it. */
    l->step_again = true;
    if (l->brk.from) {
      /* Of one that goes on, the last fragment is stepped: its rows were shared out before the first break, and the space goes after
         them, as for any box whose start is behind it. Rounded down, the rows keep what they need. */
      memset(&l->table_step, 0, sizeof l->table_step);
      l->table_step.block_end = glay_unit_max_of(glay_unit_from_raw(extra, &l->clamped), glay_unit_zero());
      return GLAY_OK;
    }
    return table_step(l, box, &rhythm, extra, false, false, error);
  }
  if (rhythm.insert == GLAY_STEP_PADDING) {
    *moved = glay__rhythm_padding(&rhythm, extra, &l->padding.block_start, &l->padding.block_end, &l->clamped);
  }
  else if (l->data->flex) {
    /* The items are aligned and stretched in the block size it has: it is laid out once more, with that. */
    if (!l->stepped) {
      const GLAY_Unit inside = glay_unit_add(glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
          glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped), l->gutter_block, &l->clamped);
      l->step_content = glay_unit_max_of(glay_unit_sub(size, inside, &l->clamped), glay_unit_zero());
      l->step_again = true;
    }
    return GLAY_OK;
  }
  else if (extra > 0 && l->align == GLAY_ALIGN_NORMAL) {
    /* With `align-content` the content is aligned in the box as it now is (align_content()), and content that has less
       room than it had overflows at the end. */
    *moved = glay_unit_from_raw(start_part(&rhythm, extra), &l->clamped);
  }
  *block_size = size;
  return GLAY_OK;
}
