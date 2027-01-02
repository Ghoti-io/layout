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
 * The children of a block container (design.md §12): the space each is asked in, the atomic inlines and the lines of its
 * inline formatting context, its out-of-flow boxes and outside marker, and where each goes, margins collapsed.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "block_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "region.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static GLAY_MarginStrut strut_join(GLAY_MarginStrut a, const GLAY_MarginStrut * b) {
  glay_margin_strut_append(&a, b->positive);
  glay_margin_strut_append(&a, b->negative);
  return a;
}

/* What the child about to be laid out is told besides its sizes: an anonymous block in a cell, the cell's length; and the clamp
   it counts (GLAY_LineClamp): none for one after the clamp point, or one that
   establishes an independent formatting context, whose line boxes the container's count does not reach ("Independent
   formatting contexts are skipped", CSS Overflow 4: a flow root, an orthogonal or replaced box). */
static void tell_child(BlockLocal * l, GLAY_ConstraintSpace * cs) {
  const GLAY_Mode * m = glay_box_mode(l->child);
  if (m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->anonymous) {
    cs->cell_length = l->cell_length;
  }
  memset(&cs->line_clamp, 0, sizeof cs->line_clamp);
  if (l->clamp.active && l->clamp.breaks && glay__region_content(l->child)) {
    cs->line_clamp = l->clamp; /* (what a region shows of its flow is in the region's own formatting context) */
    return;
  }
  if (!l->clamp.active || l->clamp_found || l->child_orthogonal || glay__box_replaced(l->child) || !m ||
      m->step != glay__block_step || ((const GLAY_BlockModeData *)m->ctx)->independent) {
    return;
  }
  cs->line_clamp = l->clamp;
  const GLAY_Box * next = glay__block_in_flow(glay_box_next_sibling(l->child));
  while (next && glay__inline_without_lines(l->data->inl, next)) { /* the end of an inline box that the child splits */
    next = glay__block_in_flow(glay_box_next_sibling(next));
  }
  cs->line_clamp.follows = next || l->clamp.follows;
}

/* A fieldset's overflow is its anonymous content box's (HTML, 15.3.13), so it is no scroll container to the baselines
   taken from it, which are its content's (both pinned browsers). */
static bool fieldset_box(const GLAY_Box * b) {
  return b && glay__box_fieldset(b);
}

GLAY_Result glay__block_column_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  if (!env) {
    return glay__block_fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
        "environment");
  }
  *out = glay__viewport_width(env);
  l->reads_environment = true;
  l->reads_scrollport = true;
  if (l->scrollport.inline_size.kind == GLAY_SIZE_DEFINITE) {
    *out = glay_unit_min_of(*out, l->scrollport.inline_size.value);
  }
  return GLAY_OK;
}

GLAY_Result glay__block_orthogonal_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  bool have = false;
  /* (A box that goes on with nothing left of its own to lay says 0, and what is in it keeps the size it was made at before.) */
  if (l->content_block.kind == GLAY_SIZE_DEFINITE && !(l->brk.from && glay_unit_cmp(l->content_block.value, glay_unit_zero()) == 0)) {
    *out = l->content_block.value;
    return GLAY_OK;
  }
  if (l->data->columns && space->available_block.kind == GLAY_SIZE_DEFINITE) {
    *out = space->available_block.value; /* a column flow's containing block is the container's content box, */
    l->reads_available = true;
    return GLAY_OK;
  }
  if (l->data->columns && l->brk.on && !l->brk.within.endless) {
    *out = l->brk.within.block_size; /* whose `max-height` its columns have */
    l->brk.exact = have = true;
  }
  if (l->fixed_max.kind == GLAY_SIZE_DEFINITE) {
    *out = glay_unit_max_of(glay_unit_sub(l->fixed_max.value, l->gutter_block, &l->clamped), glay_unit_zero());
    have = true;
  }
  if (!l->ov.scroll) {
    l->reads_scrollport = true; /* what it read decides the answer, whether or not it found a size there */
    if (l->scrollport.block_size.kind == GLAY_SIZE_DEFINITE) {
      *out = have ? glay_unit_min_of(*out, l->scrollport.block_size.value) : l->scrollport.block_size.value;
      have = true;
    }
  }
  if (!env) {
    return glay__block_fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
        "environment");
  }
  {
    GLAY_Unit icb = gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? glay__viewport_width(env) : glay__viewport_height(env);
    *out = have ? glay_unit_min_of(*out, icb) : icb;
    l->reads_environment = true;
  }
  return GLAY_OK;
}

uint8_t glay__block_child_joined(const BlockLocal * l) {
  if (!l->joined || l->data->flex || l->data->math || glay__box_out_of_flow(l->child) != GLAY_IN_FLOW ||
      (l->data->inl && glay__inline_level(l->data->inl, l->child))) {
    return 0;
  }
  return l->joined;
}

void glay__block_ask_measure(GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * cb_inline) {
  glay__measure_space(&l->flow, cb_inline, &l->child_percent_block, &l->child_available_block, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  l->child_space.stretch_joined = glay__block_child_joined(l);
  if (glay_box_anonymous(l->child)) {
    l->child_space.exclusions = l->lead;
  }
  if (l->flex_measure && !l->flex_sum) {
    /* A column's items' inline sizes are cross sizes: their main-axis (block) sizes do not reach them through a ratio (flex.c). */
    l->child_space.flex_block = GLAY_FLEX_BLOCK_CONTENT;
  }
  *glay_step_state(step) = 2;
  glay_step_measure(step, l->child, &l->child_space);
}

void glay__block_take_sizes(BlockLocal * l, const GLAY_MeasureResult * res) {
  glay__block_absorb(l, glay_measure_result_deps(res));
  l->child_sizes.min_content = glay_measure_result_min_content(res);
  l->child_sizes.max_content = glay_measure_result_max_content(res);
  l->child_automatic = glay__measure_result_table_automatic(res);
  l->child_captions = glay__measure_result_table_captions(res);
  l->child_edges = glay__measure_result_table_edges(res);
  l->child_sized = true;
  l->clamped = l->clamped || glay_measure_result_clamped(res);
}

GLAY_Result glay__block_fit_table(const GLAY_FlowProps * props, BlockLocal * l, const GLAY_Size * cb_inline,
    const GLAY_Size * block_available, GLAY_Unit * border_box, bool * needs, GLAY_Error * error) {
  const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
  *needs = !l->child_sized;
  return *needs ? GLAY_OK
                : glay__table_inline_size(props, l->child, &l->flow, cb_inline, cb_inline, &l->child_percent_block, block_available, 0,
                      cb_inline->value, cb_inline->value, false, &sizes, border_box, &l->clamped, error);
}

GMARK_CSS_Flow glay__block_flow_of(const GLAY_Box * box, const GMARK_CSS_Flow * around) {
  GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(box));
  if (glay__box_principal(box)) {
    flow.writing_mode = around->writing_mode;
    flow.direction = around->direction;
  }
  return flow;
}

GLAY_Result glay__block_orthogonal_child_size(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l,
    const GMARK_CSS_Computed_Style * cs, const GLAY_Size * cb_inline, const GLAY_Size * letter, bool column,
    GLAY_Unit * own_inline, bool * asked, GLAY_Error * error) {
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
  GLAY_Unit available;
  GLAY_Size basis;
  bool needs = false;
  GLAY_Result r;
  const bool table = glay__table_wrapper(l->child);
  *asked = false;
  if (table && !l->child_sized) {
    glay__block_ask_measure(step, l, cb_inline);
    *asked = true;
    return GLAY_OK;
  }
  /* In an inter-character annotation (`column`), whose height is its content's and which never wraps, a vertical atomic
     inline's containing block is as long as it needs: its automatic size is its max-content size, whatever this box's
     own block size (glay__block_column_available()). */
  if (column) {
    available = glay_unit_from_px_int(COLUMN_EXTENT, NULL);
  }
  else if ((r = glay__block_orthogonal_available(l, glay_step_space(step), &available, error)) != GLAY_OK) {
    return r;
  }
  basis = l->content_block;
  if (basis.kind != GLAY_SIZE_DEFINITE) {
    basis.kind = GLAY_SIZE_DEFINITE;
    basis.value = available;
  }
  if (table) {
    const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
    return glay__table_inline_size(props, l->child, &cf, cb_inline, &basis, cb_inline, cb_inline, glay__block_child_joined(l),
        available, available, false, &sizes, own_inline, &l->clamped, error);
  }
  if ((r = glay__fit_inline_size(props, NULL, cs, &cf, cb_inline, &basis, cb_inline, cb_inline, glay__block_child_joined(l), NULL,
           letter, available, l->child_sized ? &l->child_sizes : NULL, false, own_inline, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    glay__block_ask_measure(step, l, cb_inline);
    *asked = true;
  }
  return GLAY_OK;
}

/* The HTML Standard's "align descendants" (Rendering, "Alignment"; glay__box_html()): a block-level box whose inline margins
   are both other than `auto` and over-constrained, the end one forced larger by CSS 2 §10.3.3, is moved to the line-left,
   the center or the line-right of its containing block instead. Line-left is inline-start in a left-to-right containing
   block (CSS Writing Modes 4, 6.2). `*margin_start` is the used inline-start margin, changed when the rule applies. */
static void html_align(const BlockLocal * l, const GLAY_Box * child, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit border_box,
    GLAY_Unit * margin_start, bool * clamped) {
  GLAY_HtmlAlign al = glay__box_html(child)->aligned;
  GLAY_Unit leftover;
  bool ltr = l->flow.direction != GMARK_CSS_DIRECTION_RTL;
  if (al == GLAY_HTML_ALIGN_NONE || ms.is_auto || me.is_auto) {
    return;
  }
  leftover = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), border_box,
      clamped);
  if (glay_unit_cmp(leftover, glay_unit_zero()) <= 0) {
    return;
  }
  if (al == GLAY_HTML_ALIGN_CENTER) {
    *margin_start = glay_unit_add(ms.value, glay_unit_mul_div(leftover, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
  }
  else if ((al == GLAY_HTML_ALIGN_LEFT) == ltr) {
    *margin_start = ms.value;
  }
  else {
    *margin_start = glay_unit_add(ms.value, leftover, clamped);
  }
}

GLAY_Unit glay__block_justify(GLAY_AlignPosition position, GLAY_AlignSafety safety, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me,
    GLAY_Unit extent, bool * clamped) {
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit free_space = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), extent, clamped);
  bool positive = glay_unit_cmp(free_space, zero) > 0;
  if (positive && (ms.is_auto || me.is_auto)) {
    if (ms.is_auto && me.is_auto) {
      return glay_unit_add(ms.value, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
    }
    return ms.is_auto ? glay_unit_add(ms.value, free_space, clamped) : ms.value;
  }
  if ((!positive && safety == GLAY_ALIGN_SAFE) || position == GLAY_ALIGN_START) {
    return ms.value;
  }
  if (position == GLAY_ALIGN_END) {
    return glay_unit_add(ms.value, free_space, clamped);
  }
  return glay_unit_add(ms.value, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
}

GLAY_Unit glay__block_used_start_margin(GLAY_Margin ms, GLAY_Unit solved) {
  return ms.is_auto ? solved : ms.value;
}

GLAY_Unit glay__block_end_margin(GLAY_AlignPosition position, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit extent,
    GLAY_Unit start, bool * clamped) {
  GLAY_Unit free_space = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), extent, clamped);
  if (!me.is_auto) {
    return me.value;
  }
  if (position == GLAY_ALIGN_NORMAL) {
    return glay_unit_sub(glay_unit_sub(cb, extent, clamped), start, clamped);
  }
  if (glay_unit_cmp(free_space, glay_unit_zero()) > 0) {
    return ms.is_auto ? glay_unit_sub(free_space, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped)
                      : free_space;
  }
  return me.value;
}

GLAY_Result glay__block_child_justify(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Computed_Style * cs, const GMARK_CSS_Flow * cf, GLAY_Margin is, GLAY_Margin ie,
    GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * fit, GLAY_Error * error) {
  bool stretch;
  GLAY_SizeValue size;
  GLAY_Result r;
  glay__justify_self(props, cs, parent, cb_flow, cf, position, safety, &stretch);
  *fit = *position != GLAY_ALIGN_NORMAL;
  if (stretch && !cs) {
    *position = GLAY_ALIGN_START;
    *fit = false;
  }
  else if (stretch) {
    if ((r = glay__read_size(cs, glay__axis_property(props, cb_flow, true, 0), &size, error)) != GLAY_OK) {
      return r;
    }
    *position = GLAY_ALIGN_START;
    *fit = size.kind != GLAY_SV_AUTO || is.is_auto || ie.is_auto;
  }
  return GLAY_OK;
}

/* The parent whose `justify-items` the in-flow child's `justify-self: auto` takes: this box, or none for a child that an
   inline box holds. Its parent box is the inline box, to which `justify-items` does not apply, so `auto` is normal. */
static const GMARK_CSS_Computed_Style * justify_parent(const GLAY_ModeStep * step, const BlockLocal * l) {
  return glay__box_split_in(l->child) ? NULL : glay__block_style_of(glay_step_box(step));
}

/* A replaced box's space in this box: the containing block's content box for its percentages and its stretch. */
GLAY_ReplacedSpace glay__block_replaced_space(const BlockLocal * l) {
  GLAY_ReplacedSpace sp;
  memset(&sp, 0, sizeof sp);
  sp.cb_flow = l->flow;
  sp.percent_inline.kind = GLAY_SIZE_DEFINITE;
  sp.percent_inline.value = l->content_inline;
  sp.percent_block = l->cell_length.kind == GLAY_SIZE_DEFINITE ? l->cell_length : l->child_percent_block;
  sp.available_inline = sp.percent_inline;
  sp.available_block = l->child_available_block;
  sp.stretch_joined = glay__block_child_joined(l);
  return sp;
}

/* Where a cell's alignment axis is, from the line-right edge of its content box. */
static GLAY_CharacterAxis content_axis(const GLAY_ModeStep * step, BlockLocal * l) {
  GLAY_CharacterAxis out = glay_step_space(step)->character_axis;
  if (out.active) {
    const GLAY_Unit edges = l->flow.direction == GMARK_CSS_DIRECTION_RTL
        ? glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped)
        : glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped);
    out.distance = glay_unit_sub(out.distance, edges, &l->clamped);
  }
  return out;
}

/* Ask for the child, told of the floats, unless that shows this box that it goes no further. */
static void ask_layout(GLAY_ModeStep * step, BlockLocal * l) {
  l->child_space.stretch_joined = glay__block_child_joined(l);
  if (l->cell && glay__math_cell_row(l->child)) {
    l->child_space.character_axis = content_axis(step, l);
  }
  if (glay__rhythm_probes(l)) {
    glay_step_layout(step, l->child, &l->child_space);
    return;
  }
  if (glay__block_break_resumes(l)) {
    l->child_margin_start = glay_unit_zero(); /* its start is behind it */
  }
  else if (l->brk.on && !l->clamp_found) {
    glay__block_break_cut(l);
  }
  glay__block_child_floats(l);
  if (l->floats.stopped) {
    return;
  }
  if (l->brk.on && !l->clamp_found) {
    glay__block_break_ask(step, l);
    return;
  }
  glay__block_break_pass(glay_step_space(step), l);
  glay_step_layout(step, l->child, &l->child_space);
}

/* Where the root `width` wide goes between the floats and the margins it has: as in a containing block with that room, by its
   auto margins, `justify-self` or HTML's alignment. */
static GLAY_Unit beside_shift(BlockLocal * l, const GLAY_Margin * ms, const GLAY_Margin * me, GLAY_AlignPosition at,
    GLAY_AlignSafety safety, GLAY_Unit width) {
  const GLAY_Unit room = glay__block_beside_room(l, ms, me);
  GLAY_Margin s = {ms->is_auto, glay_unit_zero()}, e = {me->is_auto, glay_unit_zero()};
  GLAY_Unit start, end;
  if (at != GLAY_ALIGN_NORMAL && !ms->is_auto && !me->is_auto) {
    /* CSS leaves open how a margin that a float lies over counts here. Chromium, the one browser that aligns the box, shares
       out what the floats, both margins whole and the box leave, from the first place the box may start at. */
    const BlockBeside * b = &l->floats.beside;
    const GLAY_Unit margins = glay_unit_add(ms->value, me->value, &l->clamped);
    return glay__block_justify(at, safety, glay_unit_sub(glay_unit_sub(b->to, b->from, &l->clamped), margins, &l->clamped), s, e, width, &l->clamped);
  }
  glay__solve_inline_margins(room, width, s, e, &start, &end, &l->clamped);
  html_align(l, l->child, room, s, e, width, &start, &l->clamped);
  return start;
}

bool glay__block_beside_extent(BlockLocal * l, GLAY_Unit extent) {
  if (!l->floats.beside.narrow) {
    return true;
  }
  const BlockBesideFit f = {l->child_ms, l->child_me, extent,
      beside_shift(l, &l->child_ms, &l->child_me, l->child_justify, l->child_justify_safety, extent), false, false};
  return glay__block_beside_fits(l, &f);
}

/* A block-level replaced child (CSS 2 §10.3.4): its size as an inline replaced element's (glay__replaced_size()), then its
   inline margins by the rules of a non-replaced block-level box; whatever its own writing mode, it is sized in this box's
   axes, so it is never placed as an orthogonal flow is. */
static GLAY_Result ask_replaced(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  GLAY_ReplacedSpace sp = glay__block_replaced_space(l);
  GLAY_LogicalSize used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Unit ms, me;
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
  GLAY_AlignPosition at;
  GLAY_AlignSafety safety;
  bool fit;
  GLAY_Result r;
  if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK ||
      (r = glay__block_child_justify(props, justify_parent(step, l), &l->flow, cs, &cf, is, ie, &at, &safety, &fit, error)) != GLAY_OK) {
    return r;
  }
  glay__rhythm_start(l, &bs);
  /* A stretch that applies sizes the box to fill (glay__block_child_justify()), and the box is then where the start puts it. */
  sp.stretch_inline = at != GLAY_ALIGN_NORMAL && !fit;
  l->child_margin_start = bs.value;
  glay__block_beside_begin(l);
  for (;;) {
    if (l->floats.stopped) {
      return GLAY_OK;
    }
    if (l->floats.beside.on && l->floats.beside.narrow) {
      /* What it stretches to is the room between the floats, its margins aside. */
      sp.available_inline.value = glay_unit_add(glay_unit_max_of(glay__block_beside_room(l, &is, &ie), glay_unit_zero()),
          glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
    }
    else {
      sp.available_inline = sp.percent_inline;
    }
    if ((r = glay__replaced_size(props, l->child, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!l->floats.beside.on) {
      break;
    }
    BlockBesideFit f = {is, ie, used.inline_size, beside_shift(l, &is, &ie, at, safety, used.inline_size), false, false};
    if (l->floats.beside.narrow && glay_unit_cmp(glay_unit_add(is.value, ie.value, &l->clamped), glay_unit_zero()) < 0) {
      /* Whether it fills the room matters only where negative margins can take that away: it does if more room makes it wider. */
      GLAY_ReplacedSpace wider = sp;
      GLAY_LogicalSize more;
      wider.available_inline.value = glay_unit_add(sp.available_inline.value, l->content_inline, &l->clamped);
      wider.available_inline.value = glay_unit_max_of(wider.available_inline.value, l->content_inline);
      if ((r = glay__replaced_size(props, l->child, &wider, &more, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      f.automatic = glay_unit_cmp(more.inline_size, used.inline_size) > 0;
    }
    const bool there = glay__block_beside_fits(l, &f);
    if ((r = glay__block_beside_count(l, error)) != GLAY_OK) {
      return r;
    }
    if (there) {
      break;
    }
  }
  glay__solve_inline_margins(l->content_inline, used.inline_size, is, ie, &ms, &me, &l->clamped);
  if (at != GLAY_ALIGN_NORMAL) {
    ms = glay__block_justify(at, safety, l->content_inline, is, ie, used.inline_size, &l->clamped);
  }
  else {
    html_align(l, l->child, l->content_inline, is, ie, used.inline_size, &ms, &l->clamped);
  }
  l->child_orthogonal = false;
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  l->child_margin_inline_end = ie.value;
  if (l->floats.beside.on && l->floats.beside.narrow) {
    ms = l->floats.beside.offset;
    at = GLAY_ALIGN_NORMAL; /* (an `auto` margin's used value is all that is beside the box, a float too: csswg-drafts issue 9174) */
  }
  l->child_used_start = glay__block_used_start_margin(is, ms);
  l->child_used_end = glay__block_end_margin(at, l->content_inline, is, ie, used.inline_size, ms, &l->clamped);
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
      &l->clamped);
  glay__child_space(&l->flow, l->content_inline, &sp.percent_block, &l->child_available_block, used.inline_size,
      glay_step_space(step)->environment, &l->scrollport, &l->child_space);
  /* (What its own `stretch` fills, beside floats the room there.) */
  l->child_space.available_inline.value = glay_unit_max_of(sp.available_inline.value, glay_unit_zero());
  if (sp.stretch_inline) {
    /* Its own layout cannot know it was stretched: it is given the block size too. */
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = used.block_size;
  }
  ask_layout(step, l);
  return GLAY_OK;
}

/* In a cell's first pass, whether the percentages of a child are of 0, where those of the others are automatic: its
   `height` has one, and it scrolls (CSS Tables 3, "Row layout": `auto` or `scroll`, not `hidden`; a percentage of
   `max-height` alone is no limit, in both browsers). */
static GLAY_Result of_nothing(const GLAY_FlowProps * props, const BlockLocal * l, const GMARK_CSS_Computed_Style * style, bool * out,
    GLAY_Error * error) {
  GLAY_SizeValue size;
  GLAY_LengthKind kind;
  GLAY_Unit v;
  bool clamped = false;
  GLAY_Result r = GLAY_OK;
  *out = false;
  if (!style || !l->cell || l->cell_scroller.kind != GLAY_SIZE_DEFINITE) {
    return GLAY_OK;
  }
  const GMARK_CSS_Value * o[2] = {gmark_css_computed_root(style, props->overflow_x), gmark_css_computed_root(style, props->overflow_y)};
  if ((glay__is_keyword(o[0], "auto") || glay__is_keyword(o[0], "scroll") || glay__is_keyword(o[1], "auto") ||
          glay__is_keyword(o[1], "scroll")) &&
      (r = glay__box_read_size(l->child, style, glay__axis_property(props, &l->flow, false, 0), &size, error)) == GLAY_OK &&
      size.kind == GLAY_SV_LENGTH && (r = glay_length_resolve(size.value, NULL, size.zoom, &v, &kind, &clamped, error)) == GLAY_OK) {
    *out = kind != GLAY_LENGTH_RESOLVED;
  }
  return r;
}

GLAY_Result glay__block_ask_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  GLAY_InlineUsed used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Size cb_inline;
  GLAY_AlignPosition justify_at;
  GLAY_AlignSafety justify_safety;
  const bool table = glay__table_wrapper(l->child);
  bool needs = false, fit, nothing;
  GLAY_Result r = of_nothing(props, l, cs, &nothing, error);
  const GLAY_Size * percent_block = nothing ? &l->cell_scroller : &l->child_percent_block;
  if (r != GLAY_OK) {
    return r;
  }
  if (!cs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block-level box has no style", NULL);
  }
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  *glay_step_state(step) = 1;
  if ((r = glay__rhythm_ask(l, error)) != GLAY_OK) {
    return r;
  }
  if (glay__table_wrap_grid(l)) {
    glay__table_wrap_ask(step, l, false);
    return GLAY_OK;
  }
  if (glay_box_anonymous(l->child) && !table) {
    /* An anonymous block box (CSS 2 §9.2.1.1) has no margins, border or padding of its own, and an `auto` width: it
       fills the content box, in this box's flow. */
    l->child_orthogonal = false;
    l->child_margin_start = glay_unit_zero();
    l->child_margin_end = glay_unit_zero();
    l->child_margin_inline_end = glay_unit_zero();
    l->child_inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->child_available_block, l->content_inline,
        glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    tell_child(l, &l->child_space);
    l->child_space.text_group = l->group;
    ask_layout(step, l);
    return GLAY_OK;
  }
  if (glay__box_replaced(l->child)) {
    return ask_replaced(props, step, l, error);
  }
  {
    GMARK_CSS_Flow cf = glay__block_flow_of(l->child, &l->flow);
    l->child_orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
    if (l->child_orthogonal) {
      /* CSS Writing Modes 4, 7.3: sized in its own writing mode, against this box's block size, then positioned in
         this box's, where its margins (and its auto inline margins, once its extent is known) are this box's sides. */
      GLAY_Unit own_inline;
      bool asked, stretch = false;
      if ((r = glay__block_orthogonal_child_size(props, step, l, cs, &cb_inline, NULL, false, &own_inline, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &l->child_ms, &l->child_me, &bs, &be, &l->clamped,
               error)) != GLAY_OK) {
        return r;
      }
      {
        bool fit;
        if ((r = glay__block_child_justify(props, justify_parent(step, l), &l->flow, cs, &cf, l->child_ms, l->child_me, &l->child_justify, &l->child_justify_safety,
                 &fit, error)) != GLAY_OK) {
          return r;
        }
        if (l->data->wrapper) {
          l->child_justify = GLAY_ALIGN_NORMAL; /* (as below) */
        }
        stretch = l->child_justify != GLAY_ALIGN_NORMAL && !fit;
      }
      glay__rhythm_start(l, &bs);
      l->child_margin_start = bs.value;
      l->child_margin_end = be.value;
      l->child_margin_inline_end = l->child_me.value;
      glay__block_beside_begin(l);
      if (l->floats.stopped) {
        return GLAY_OK;
      }
      glay__child_space(&l->flow, l->content_inline, percent_block, &l->child_available_block, own_inline,
          glay_step_space(step)->environment, &l->scrollport, &l->child_space);
      /* The space is in this box's flow: the child's own inline size is its block-axis size here. A stretch that
         applies fills this box's inline axis with the child's block size, which its own layout sizes: a fixed size in
         this inline axis tells it so (glay__block_begin()). */
      l->child_space.content_inline = true;
      l->child_space.table_captions = table ? l->child_captions : glay_unit_zero();
      l->child_space.fixed_block = l->child_space.fixed_inline;
      l->child_space.fixed_inline.kind = stretch ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
      l->child_space.fixed_inline.value = !stretch ? glay_unit_zero()
          : l->floats.beside.on && l->floats.beside.narrow ? glay_unit_max_of(glay__block_beside_room(l, &l->child_ms, &l->child_me), glay_unit_zero())
                                                           : l->content_inline;
      if (l->floats.beside.on && l->floats.beside.narrow) {
        /* (What its own `stretch` fills there: the room, its margins aside.) */
        l->child_space.available_inline.value = glay_unit_max_of(glay_unit_zero(),
            glay_unit_add(glay_unit_max_of(glay__block_beside_room(l, &l->child_ms, &l->child_me), glay_unit_zero()),
                glay_unit_add(l->child_ms.value, l->child_me.value, &l->clamped), &l->clamped));
      }
      ask_layout(step, l);
      return GLAY_OK;
    }
  }
  if (table && !l->child_sized) {
    /* Whatever its width, a table is never narrower than its columns: its sizes first. */
    glay__block_ask_measure(step, l, &cb_inline);
    return GLAY_OK;
  }
  if ((r = table ? glay__table_margins(props, l->child, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)
                 : glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  {
    GMARK_CSS_Flow cf = glay__block_flow_of(l->child, &l->flow);
    /* A flex or grid fieldset's `justify-items` aligns its items, of which its rendered legend is none (both pinned
       browsers). */
    if ((r = glay__block_child_justify(props, l->on_legend && l->data->flex ? NULL : justify_parent(step, l), &l->flow, glay_box_anonymous(l->child) ? NULL : cs,
             &cf, is, ie, &justify_at, &justify_safety, &fit, error)) != GLAY_OK) {
      return r;
    }
    if (l->data->wrapper) {
      justify_at = GLAY_ALIGN_NORMAL; /* a caption's `justify-self` does nothing, nor does `align` around its table (both browsers) */
      fit = false;
    }
  }
  glay__rhythm_start(l, &bs);
  /* A rendered legend's automatic inline size is its fit-content size (HTML, 15.3.13), and a button's ("Button layout"). */
  fit = fit || glay__box_legend(l->child) || glay__box_html(l->child)->button;
  if (table) {
    l->child_ms = is;
    l->child_me = ie;
    l->child_justify = justify_at;
    l->child_justify_safety = justify_safety;
  }
  {
    const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
    l->child_margin_start = bs.value;
    glay__block_beside_begin(l);
    for (;;) {
      BlockBesideFit f;
      GLAY_SizeValue width;
      if (l->floats.stopped) {
        return GLAY_OK;
      }
      if (table) {
        /* What it fits into is the room beside the floats, its margins aside. A stretch that applies fills that, as an `auto` width
           of another box does. */
        const GLAY_Unit room = !l->floats.beside.on || !l->floats.beside.narrow ? l->content_inline
            : glay_unit_add(glay_unit_max_of(glay__block_beside_room(l, &is, &ie), glay_unit_zero()), glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
        if ((r = glay__table_inline_size(props, l->child, &l->flow, &cb_inline, &cb_inline, percent_block, &l->child_available_block,
                 glay__block_child_joined(l), room, room, justify_at != GLAY_ALIGN_NORMAL && !fit, &sizes, &used.border_box, &l->clamped, error)) != GLAY_OK) {
          return r;
        }
        glay__solve_inline_margins(l->content_inline, used.border_box, is, ie, &used.margin_start, &used.margin_end, &l->clamped);
        if (!l->floats.beside.on || !l->floats.beside.narrow) {
          break;
        }
        f = (BlockBesideFit){is, ie, used.border_box, beside_shift(l, &is, &ie, justify_at, justify_safety, used.border_box), false, false};
        const bool there = glay__block_beside_fits(l, &f);
        if ((r = glay__block_beside_count(l, error)) != GLAY_OK) {
          return r;
        }
        if (there) {
          break;
        }
        continue;
      }
      if ((r = glay__block_inline_size(props, cs, &l->flow, l->content_inline, percent_block, &l->child_available_block,
               glay__block_child_joined(l), fit, l->child_sized ? &l->child_sizes : NULL, NULL, &used, &needs, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (needs || !l->floats.beside.on || !l->floats.beside.narrow) {
        break;
      }
      if ((r = glay__beside_inline_size(props, cs, &l->flow, l->content_inline, glay_unit_max_of(glay__block_beside_room(l, &is, &ie), glay_unit_zero()),
               percent_block, &l->child_available_block, glay__block_child_joined(l), fit,
               l->child_sized ? &l->child_sizes : NULL, &used.border_box, &needs, &l->clamped, error)) != GLAY_OK ||
          (r = glay__box_read_size(l->child, cs, glay__axis_property(props, &l->flow, true, 0), &width, error)) != GLAY_OK) {
        return r;
      }
      f.ms = is;
      f.me = ie;
      f.width = used.border_box;
      f.shift = beside_shift(l, &is, &ie, justify_at, justify_safety, used.border_box);
      f.automatic = (width.kind == GLAY_SV_AUTO && !fit) || width.kind == GLAY_SV_STRETCH;
      f.fixed = width.kind == GLAY_SV_LENGTH;
      const bool there = needs || glay__block_beside_fits(l, &f);
      if ((r = glay__block_beside_count(l, error)) != GLAY_OK) {
        return r;
      }
      if (there) {
        break;
      }
    }
  }
  if (needs) {
    /* An intrinsic size keyword: the child's min-content and max-content sizes first (CSS Sizing 3, intrinsic sizes). */
    glay__block_ask_measure(step, l, &cb_inline);
    return GLAY_OK;
  }
  /* A flex or grid container that goes on keeps the inline size it had beside floats, floats or none where it goes on: it is laid
     out once, and then divided (CSS Flexbox 1, 12; both pinned browsers). A block beside floats takes the room of each fragment.
     A box of either kind whose positioned boxes alone go on keeps its place along the line, as they do: they are placed from it as
     if nothing broke (CSS Positioned Layout 3, "Fragmenting Absolutely-positioned Elements"; both pinned browsers). */
  const bool beside = l->floats.beside.on && l->floats.beside.narrow;
  GLAY_Unit kept = used.border_box, kept_start = glay_unit_zero();
  bool positioned = false, held = false, keeps = false;
  if (l->brk.on) {
    const GLAY_Mode * m = glay_box_mode(l->child);
    const GLAY_BlockModeData * d = m && m->step == glay__block_step ? (const GLAY_BlockModeData *)m->ctx : NULL;
    keeps = d && (d->flex || d->grid);
    held = glay__block_break_narrowed(l, &kept, &kept_start, &positioned);
    if (held && keeps && glay_unit_cmp(kept, used.border_box) != 0) {
      used.border_box = kept;
      glay__solve_inline_margins(l->content_inline, used.border_box, is, ie, &used.margin_start, &used.margin_end, &l->clamped);
    }
  }
  /* §10.6.3: an `auto` block-axis margin of a block-level box in normal flow is zero. */
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  l->child_margin_inline_end = ie.value;
  if (justify_at != GLAY_ALIGN_NORMAL) {
    used.margin_start = glay__block_justify(justify_at, justify_safety, l->content_inline, is, ie, used.border_box, &l->clamped);
  }
  else if (!l->data->wrapper) {
    html_align(l, l->child, l->content_inline, is, ie, used.border_box, &used.margin_start, &l->clamped);
  }
  if (beside) {
    used.margin_start = l->floats.beside.offset;
    justify_at = GLAY_ALIGN_NORMAL; /* (as in ask_replaced()) */
  }
  else if (held && positioned) {
    used.margin_start = kept_start;
    justify_at = GLAY_ALIGN_NORMAL;
  }
  if (l->brk.on && (beside || held)) {
    l->brk.narrowed_box = l->child;
    l->brk.narrowed = used.border_box;
    l->brk.narrowed_start = used.margin_start;
  }
  l->child_used_start = glay__block_used_start_margin(is, used.margin_start);
  l->child_used_end = glay__block_end_margin(justify_at, l->content_inline, is, ie, used.border_box, used.margin_start, &l->clamped);
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped),
      used.margin_start, &l->clamped);
  {
    /* The body element fills the html element's content box (§3.7), whose other children are offered it as it is. */
    const GLAY_Mode * m = glay_box_mode(l->child);
    bool body = m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->fill == GLAY_FILL_BODY;
    glay__child_space(&l->flow, l->content_inline, percent_block,
        body || l->data->fill != GLAY_FILL_HTML ? &l->child_available_block : &l->content_block, used.border_box, glay_step_space(step)->environment, &l->scrollport,
        &l->child_space);
  }
  tell_child(l, &l->child_space);
  l->child_space.text_group = l->group;
  l->child_space.content_inline = fit;
  l->child_space.table_captions = table ? l->child_captions : glay_unit_zero();
  ask_layout(step, l);
  return GLAY_OK;
}

/* ---- atomic inlines (CSS 2 §9.2.2, §10.3.9) ---- */

GLAY_Result glay__block_atoms_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * box = glay_step_box(step);
  size_t n = 0;
  for (const GLAY_Box * k = glay__inline_next_atom(data->inl, box, NULL); k; k = glay__inline_next_atom(data->inl, box, k)) {
    n += glay__box_line_twin(k) ? 2 : 1;
  }
  l->atom_count = 0;
  l->atom = 0;
  l->columns.count = 0;
  l->columns_found = l->columns_laying = false;
  l->reads_columns = glay__inline_reads_columns(data->inl, box);
  if (!n) {
    return GLAY_OK;
  }
  l->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, n, sizeof *l->atoms);
  l->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *l->held);
  if (!l->atoms || !l->held) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's atomic inlines", NULL);
  }
  l->atom_count = n;
  n = 0;
  for (const GLAY_Box * k = glay__inline_next_atom(data->inl, box, NULL); k; k = glay__inline_next_atom(data->inl, box, k)) {
    l->atoms[n++].box = k;
    if (glay__box_line_twin(k)) {
      l->atoms[n++].box = glay__box_line_twin(k);
    }
  }
  return GLAY_OK;
}

/* Whether atomic inline `k` of this box's paragraph is in an inter-character annotation's column, a vertical-rl flow in
   this horizontal one. */
static bool atom_in_column(const GLAY_BlockModeData * data, const BlockLocal * l, const GLAY_Box * k) {
  return gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL && glay__inline_in_column(data->inl, k);
}

/* The percentage basis atomic inline `k` of a column that reads it has: its column's content height once found, the
   cyclic case before. */
static GLAY_Size column_basis(const GLAY_BlockModeData * data, const BlockLocal * l, const GLAY_Box * k) {
  const GLAY_Box * key = glay__inline_column_of(data->inl, k);
  GLAY_Size basis;
  basis.kind = GLAY_SIZE_INDEFINITE;
  basis.value = glay_unit_zero();
  for (size_t i = 0; l->columns_found && i < l->columns.count; i++) {
    if (l->columns.at[i].box == key) {
      basis.kind = GLAY_SIZE_DEFINITE;
      basis.value = l->columns.at[i].basis;
    }
  }
  return basis;
}

/* glay__block_atom_ask() for an atomic inline that reads its inter-character annotation box (CSS Ruby 1: the annotation is laid out
   "exactly like inline blocks", so it is its containing block): its space is in the column's flow, its inline size the
   column's height, its block size, the column's width, its content's. A horizontal one is an orthogonal flow there, whose
   width's percentages are of the fallback its automatic width fits into (glay__block_column_available(); CSS Writing Modes 4,
   7.3.1). */
static GLAY_Result atom_ask_column(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * letter,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(k);
  const GLAY_Environment * environment = glay_step_space(step)->environment;
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs), column = l->flow;
  GLAY_Size height = column_basis(data, l, k), none;
  GLAY_Unit bb = glay_unit_zero(), available, fallback;
  const bool table = glay__table_wrapper(k);
  const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
  bool needs = false, orthogonal;
  GLAY_Result r;
  column.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  none.kind = GLAY_SIZE_INDEFINITE;
  none.value = glay_unit_zero();
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&column, true);
  available = height.kind == GLAY_SIZE_DEFINITE ? height.value : glay_unit_from_px_int(COLUMN_EXTENT, NULL);
  if ((r = glay__block_column_available(l, glay_step_space(step), &fallback, error)) != GLAY_OK) {
    return r;
  }
  if (glay__box_replaced(k)) {
    GLAY_ReplacedSpace sp;
    GLAY_LogicalSize used;
    memset(&sp, 0, sizeof sp);
    sp.cb_flow = column;
    sp.percent_inline = height;
    sp.percent_block = none;
    sp.available_inline = height;
    if (height.kind != GLAY_SIZE_DEFINITE) {
      /* The cyclic case: its max-content contribution's size. */
      sp.available_inline.kind = GLAY_SIZE_MAX_CONTENT;
      sp.contribution = 2;
    }
    sp.available_block = none;
    sp.letter_block = *letter;
    if ((r = glay__replaced_size(props, k, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    bb = used.inline_size;
    orthogonal = false;
  }
  else {
    GLAY_Size width = none;
    if (!orthogonal && height.kind != GLAY_SIZE_DEFINITE) {
      /* The cyclic case (CSS Sizing 3, 5.2.1): its max-content contribution, which takes a percentage or a stretch of its
         height as its initial value, less its margins. */
      GLAY_Intrinsic c;
      GLAY_Margin is, ie, bs, be;
      if (table) {
        needs = !l->child_sized;
        if (!needs && (r = glay__table_contribution(props, k, &column, &none, &none, &none, 0, &sizes, &c, &l->clamped, error)) != GLAY_OK) {
          return r;
        }
      }
      else if ((r = glay__inline_contribution(props, cs, &column, &none, &none, &none, 0, letter, l->child_sized ? &l->child_sizes : NULL, &c, &needs,
                    &l->clamped, glay__box_compressible(k), error)) != GLAY_OK) {
        return r;
      }
      /* (Where the contribution reads the child's intrinsic sizes and they are not measured yet, `c` is not written.) */
      if (!needs) {
        if ((r = glay__table_margins(props, k, &column, glay_unit_zero(), &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
          return r;
        }
        bb = glay_unit_max_of(glay_unit_sub(c.max_content, glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped),
            glay_unit_zero());
      }
    }
    else {
      if (orthogonal) {
        width.kind = GLAY_SIZE_DEFINITE;
        width.value = fallback;
        available = fallback;
      }
      const GLAY_Size * const basis = orthogonal ? &width : &height, * const across = orthogonal ? &height : &none;
      if (table) {
        needs = !l->child_sized;
        if (!needs && (r = glay__table_inline_size(props, k, &cf, &height, basis, across, across, 0, available, available, false, &sizes, &bb,
                           &l->clamped, error)) != GLAY_OK) {
          return r;
        }
      }
      else if ((r = glay__fit_inline_size(props, NULL, cs, &cf, &height, basis, across, across, 0, letter, NULL, available,
                    l->child_sized ? &l->child_sizes : NULL, false, &bb, &needs, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (needs) {
    l->child = k;
    glay__measure_space(&column, &height, &none, &none, environment, &l->scrollport, &l->child_space);
    *glay_step_state(step) = 4;
    glay_step_measure(step, k, &l->child_space);
    return GLAY_OK;
  }
  glay__child_space(&column, glay_unit_zero(), &none, &none, bb, environment, &l->scrollport, &l->child_space);
  l->child_space.percent_inline = l->child_space.available_inline = height;
  l->child_space.table_captions = table ? l->child_captions : glay_unit_zero();
  if (orthogonal) {
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

GLAY_Result glay__block_atom_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(k);
  GLAY_Size cb_inline, letter;
  GLAY_Unit bb;
  bool needs = false, orthogonal, column;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  if (!cs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  /* An atomic initial letter's automatic block size (CSS Inline 3, Sizing the Initial Letter Box), which its ratio reads. */
  if ((r = glay__inline_letter_block(data->inl, k, &letter, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  cf = gmark_css_computed_flow(cs);
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
  l->child = k; /* what a measure asks for */
  const bool table = glay__table_wrapper(k);
  if (l->reads_columns && atom_in_column(data, l, k) && glay__inline_reads_column(data->inl, k)) {
    return atom_ask_column(data, step, l, &letter, error);
  }
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  column = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL && glay__inline_in_column(data->inl, k);
  if (column && !orthogonal && (r = glay__block_column_available(l, glay_step_space(step), &cb_inline.value, error)) != GLAY_OK) {
    return r;
  }
  if (glay__box_replaced(k)) {
    /* An inline replaced element (CSS 2 §10.3.2, §10.6.2): sized in this box's axes whatever its own writing mode. */
    GLAY_ReplacedSpace sp = glay__block_replaced_space(l);
    GLAY_LogicalSize used;
    sp.letter_block = letter;
    if (column && l->columns_laying) {
      /* A measure has no content width: the one a replaced element of a column is laid out in is its fallback. */
      sp.percent_inline.value = sp.available_inline.value = cb_inline.value;
    }
    if ((r = glay__replaced_size(props, k, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    bb = used.inline_size;
    orthogonal = false;
  }
  else if (orthogonal) {
    bool asked = false;
    if ((r = glay__block_orthogonal_child_size(props, step, l, cs, &cb_inline, &letter, column, &bb, &asked, error)) != GLAY_OK) {
      return r;
    }
    needs = asked;
  }
  else if ((r = table ? glay__block_fit_table(props, l, &cb_inline, &l->child_available_block, &bb, &needs, error)
                      : glay__fit_inline_size(props, NULL, cs, &l->flow, &cb_inline, &cb_inline, &l->child_percent_block, &l->child_available_block,
                            0, &letter, NULL, cb_inline.value,
                            l->child_sized ? &l->child_sizes : NULL, false, &bb, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  else if (needs) {
    glay__block_ask_measure(step, l, &cb_inline);
  }
  if (needs) {
    *glay_step_state(step) = 4;
    return GLAY_OK;
  }
  const GLAY_Size percent_block = glay__box_replaced(l->child) ? glay__block_replaced_space(l).percent_block : l->child_percent_block;
  glay__child_space(&l->flow, l->content_inline, &percent_block, &l->child_available_block, bb,
      glay_step_space(step)->environment, &l->scrollport, &l->child_space);
  l->child_space.content_inline = true;
  l->child_space.table_captions = table ? l->child_captions : glay_unit_zero();
  if (orthogonal) {
    /* The space is in this box's flow: the atomic inline's own inline size is its block-axis size here. */
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  glay__block_line_tell(l, k);
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

GLAY_Result glay__block_atom_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  GLAY_InlineAtom * at = &l->atoms[l->atom];
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r;
  if (!res) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered with no layout", NULL);
  }
  if (glay__inline_atom_unstyled(at->box) || (glay__box_math(at->box) && glay_box_anonymous(at->box))) {
    /* The margins of an anonymous replaced element, table, or row of a formula, are their initial value, 0, whatever the style
       it shares says. */
    memset(&is, 0, sizeof is);
    ie = bs = be = is;
  }
  else if ((r = glay__read_margins(props, glay__block_style_of(at->box), &l->flow,
                l->reads_columns && atom_in_column(data, l, at->box) && glay__inline_reads_column(data->inl, at->box)
                    ? column_basis(data, l, at->box).value
                    : l->content_inline,
                &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  glay_layout_result_unref(l->held[l->atom]);
  l->held[l->atom] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  at->fragment = glay_layout_result_fragment(res);
  at->margin_inline_start = is.value;
  at->margin_inline_end = ie.value;
  at->margin_block_start = bs.value;
  at->margin_block_end = be.value;
  l->child_sized = false;
  l->atom++;
  return GLAY_OK;
}

/* ---- out-of-flow boxes (CSS Positioned Layout 3; absolute.c) ---- */

/* Note out-of-flow box `box`, met at block offset `at` of the content box, on its way to its containing block. The
   static-position rectangle is as wide as the content box, at the position the box would have had in the flow, and of no
   height (CSS Positioned Layout 3, 3.1). `why` non-NULL: that position is not known. */
static GLAY_Result oof_note(BlockLocal * l, const GLAY_Box * box, GLAY_Unit at, GLAY_Error * error) {
  GLAY_Oof e;
  memset(&e, 0, sizeof e);
  e.box = box;
  e.rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  e.rect.offset.block_offset = at;
  e.rect.size.inline_size = l->content_inline;
  e.static_flow = l->flow;
  e.child = SIZE_MAX;
  e.after = glay__fragment_builder_child_count(l->builder);
  return glay__oof_add(l->allocator, &l->oof, &e, error);
}

GLAY_Result glay__block_in_flow_noting(BlockLocal * l, const GLAY_Box * b, const GLAY_Box ** next, GLAY_Error * error) {
  GLAY_Result r;
  for (; b; b = glay_box_next_sibling(b)) {
    GLAY_OutOfFlowBox kind = glay__box_out_of_flow(b);
    if (glay__box_legend(b)) {
      continue;
    }
    GLAY_Unit at = glay__block_content_block_start(l);
    if (glay__pseudo_marker(glay_box_pseudo(b))) {
      continue;
    }
    if (kind == GLAY_IN_FLOW && glay__wrap_set_find(&l->excl.set, b)) {
      /* "All exclusion boxes in that wrapping context are removed from the normal flow." */
      if ((r = glay__wrap_set_place(&l->excl.set, (size_t)(glay__wrap_set_find(&l->excl.set, b) - l->excl.set.item), l->builder, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (kind == GLAY_IN_FLOW || kind == GLAY_OOF_FLOAT) {
      break;
    }
    if (!l->leading) {
      at = glay_unit_add(glay_unit_add(at, l->pos, &l->clamped), glay_margin_strut_sum(&l->strut), &l->clamped);
    }
    if ((r = oof_note(l, b, at, error)) != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_OOF_WAS_INLINE && l->data->inl) {
      GLAY_Oof * e = &l->oof.items[l->oof.count - 1];
      GLAY_Unit start, pos, room = glay__block_static_room(l, at, &start);
      if (!glay__inline_position(glay__inline_static_offset(l->data->inl, glay__block_style_of(l->box), &l->flow, room, !l->past_first,
                                      &l->clamped),
              &pos, &l->clamped)) {
        pos = glay_unit_zero();
        l->clamped = true;
      }
      e->rect.offset.inline_offset = glay_unit_add(start, pos, &l->clamped);
      e->rect.size.inline_size = glay_unit_zero();
    }
  }
  *next = b;
  return GLAY_OK;
}

/* Whether an inline box is the containing block of a box of that kind in it. */
static bool inline_contains(const GLAY_FlowProps * props, const GLAY_Box * box, bool fixed_box) {
  bool absolute, fixed;
  glay__oof_contains(props, box, true, &absolute, &fixed);
  return fixed_box ? fixed : absolute;
}

bool glay__table_part_contains(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_TableBoxPart part = glay__box_table(box)->part;
  bool absolute, fixed;
  if ((part != GLAY_TABLE_BOX_ROW && part != GLAY_TABLE_BOX_ROW_GROUP && part != GLAY_TABLE_BOX_HEADER_GROUP &&
          part != GLAY_TABLE_BOX_FOOTER_GROUP) || glay_box_anonymous(box)) {
    return false;
  }
  glay__oof_contains(props, box, false, &absolute, &fixed);
  if (!absolute) {
    return false; /* (what contains fixed boxes contains absolute ones) */
  }
  /* (Of a header or a footer that is repeated, the grid keeps them: nothing of them reaches the wrapper.) */
  return true;
}

/* Whether `box`, in the table wrapper of `data`, is a part of the grid that the parts above are looked for in. */
static bool table_inner(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  const GLAY_TableBoxPart part = data->wrapper && box ? glay__box_table(box)->part : GLAY_TABLE_BOX_NONE;
  return part == GLAY_TABLE_BOX_GRID || part == GLAY_TABLE_BOX_ROW_GROUP || part == GLAY_TABLE_BOX_HEADER_GROUP ||
      part == GLAY_TABLE_BOX_FOOTER_GROUP || part == GLAY_TABLE_BOX_ROW;
}

/* The inline box that is the containing block of out-of-flow box `box`, below block container `owner`: the nearest
   inline box it is in that makes one, the inline boxes a block it is in was split out of among them. In a table's wrapper it may be a row or a row group instead
   (glay__table_part_contains()). NULL none. */
static const GLAY_Box * inline_cb_of(const GLAY_BlockModeData * data, const GLAY_Box * box, const GLAY_Box * owner,
    bool fixed_box) {
  for (const GLAY_Box * a = box; a && a != owner; a = glay_box_parent(a)) {
    if (a != box && !glay_box_anonymous(a) && glay_box_mode(a) == &data->inl->inline_mode &&
        inline_contains(data->props, a, fixed_box)) {
      return a;
    }
    if (a != box && data->wrapper && glay__table_part_contains(data->props, a)) {
      bool absolute, fixed;
      glay__oof_contains(data->props, a, false, &absolute, &fixed);
      if (!fixed_box || fixed) {
        return a;
      }
    }
    for (const GLAY_Box * x = glay__box_split_in(a); x && x != owner; x = glay_box_parent(x)) {
      if (!glay_box_anonymous(x) && glay_box_mode(x) == &data->inl->inline_mode &&
          inline_contains(data->props, x, fixed_box)) {
        return x;
      }
    }
  }
  return NULL;
}

/* The fragments of an inline box in a block container's lines, its own and those of the parts a block broke it into:
   the start-most edges of the first one's line and the end-most of the last one's, in the inline direction of the box
   (CSS Positioned Layout 3, 2.1), in the container's flow. */
typedef struct InlineCB {
  const GLAY_Box * box;
  bool rtl;                                   /* its start is the far end of the container's inline axis */
  bool found, shown;                          /* a piece; and one on a line that is not suppressed */
  const GLAY_Fragment * line;                 /* the line of the last piece met */
  const GLAY_Fragment * first_line;
  GLAY_Unit start, block_start, end, block_end;
} InlineCB;

struct GLAY_InlinePieces {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_InlinePieces * before;
  size_t count, cap;
  InlineCB * items;
};

static void inline_cb_piece(InlineCB * cb, const GLAY_Fragment * line, GLAY_Unit inline_offset, GLAY_Unit block_offset,
    GLAY_LogicalSize size, bool * clamped) {
  GLAY_Unit far = glay_unit_add(inline_offset, size.inline_size, clamped);
  GLAY_Unit start = cb->rtl ? far : inline_offset, end = cb->rtl ? inline_offset : far;
  GLAY_Unit bottom = glay_unit_add(block_offset, size.block_size, clamped);
  if (!cb->found) {
    cb->first_line = line;
  }
  if (!cb->found || (line == cb->first_line &&
                        (cb->rtl ? glay_unit_cmp(start, cb->start) > 0 : glay_unit_cmp(start, cb->start) < 0))) {
    cb->start = start;
  }
  if (line == cb->first_line && (!cb->found || glay_unit_cmp(block_offset, cb->block_start) < 0)) {
    cb->block_start = block_offset;
  }
  if (!cb->found || line != cb->line ||
      (cb->rtl ? glay_unit_cmp(end, cb->end) < 0 : glay_unit_cmp(end, cb->end) > 0)) {
    cb->end = end;
  }
  if (!cb->found || line != cb->line || glay_unit_cmp(bottom, cb->block_end) > 0) {
    cb->block_end = bottom;
  }
  cb->found = true;
  cb->line = line;
}

/* Whether `box` is a sticky inline box of this container's lines. */
static bool sticky_inline(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  return !glay_box_anonymous(box) && glay_box_mode(box) == &data->inl->inline_mode &&
      glay__position(data->props, glay__block_style_of(box)) == GLAY_POSITION_STICKY;
}

/* Marks child `index` of the fragment being built, the block placed, as a piece of each sticky inline box it broke:
   it moves with that box's pieces on the lines (CSS Positioned Layout 3, 3.4), an outer box's before an inner's. */
static GLAY_Result mark_split_sticky(BlockLocal * l, size_t index, GLAY_Error * error) {
  /* (The box round a frameset is anonymous, and the frameset in it is what the inline boxes broke round.) */
  const GLAY_Box * in = glay__frameset_whole(glay_box_mode(l->child)) && glay_box_anonymous(l->child) ? glay_box_first_child(l->child) : l->child;
  const GLAY_Box * split = glay_box_anonymous(in) || l->column_flow ? NULL : glay__box_split_in(in);
  size_t count = 0;
  for (const GLAY_Box * x = split; l->data->inl && x && x != l->box; x = glay_box_parent(x)) {
    count += sticky_inline(l->data, x);
  }
  while (count--) {
    const GLAY_Box * x = split;
    GLAY_Result r;
    /* The outermost one left: `count` sticky boxes are inside it. */
    for (size_t inside = count;; x = glay_box_parent(x)) {
      if (sticky_inline(l->data, x) && !inside--) {
        break;
      }
    }
    if ((r = glay__mark_sticky(l->data->props, l->allocator, glay__block_style_of(x), &l->flow, l->content_inline, true, l->builder,
             index, x, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether fragment box `b` is inline box `box` or another part of it. */
static bool same_inline_box(const GLAY_Box * b, const GLAY_Box * box, const GLAY_Mode * mode) {
  return b == box || (b && !glay_box_anonymous(b) && glay_box_mode(b) == mode && glay_box_node(b) == glay_box_node(box) &&
                         glay_box_pseudo(b) == glay_box_pseudo(box));
}

/* The pieces of `cb->box` in the lines of `f`, a line box, an anonymous block of them or an initial letter's box (which
   holds the fragments of the boxes in the letter), whose border box is at
   (`x`, `y`) in the container's flow. */
/* The fragments of lines still to look in for an inline box's pieces: a stack, so that no depth of inline boxes takes C
   stack. */
typedef struct InlineCBAt {
  const GLAY_Fragment * f;
  GLAY_Unit x, y;
  bool suppressed;
  size_t i;
} InlineCBAt;

typedef struct InlineCBStack {
  InlineCBAt * items;
  size_t count, capacity;
} InlineCBStack;

static bool inline_cb_push(const GLAY_Allocator * a, InlineCBStack * s, InlineCBAt at) {
  if (s->count == s->capacity) {
    size_t capacity = s->capacity ? s->capacity * 2 : 16;
    InlineCBAt * grown = (InlineCBAt *)a->realloc_fn(a->ctx, s->items, capacity * sizeof *grown);
    if (!grown) {
      return false;
    }
    s->items = grown;
    s->capacity = capacity;
  }
  s->items[s->count++] = at;
  return true;
}

static GLAY_Result inline_cb_in(const GLAY_Allocator * a, InlineCBStack * s, InlineCB * cb, const GLAY_BlockModeData * data,
    const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit x, GLAY_Unit y, bool suppressed, bool * clamped,
    GLAY_Error * error) {
  InlineCBAt first = {f, x, y, suppressed, 0};
  s->count = 0;
  bool ok = inline_cb_push(a, s, first);
  while (ok && s->count) {
    InlineCBAt * in = &s->items[s->count - 1];
    size_t i = in->i++;
    if (i == glay_fragment_child_count(in->f)) {
      s->count--;
      continue;
    }
    const GLAY_Fragment * c = glay_fragment_child(in->f, i);
    const GLAY_Box * box = glay_fragment_box(c);
    GLAY_LogicalOffset at = glay_fragment_child_offset(in->f, i);
    InlineCBAt child = {c, glay_unit_add(in->x, at.inline_offset, clamped), glay_unit_add(in->y, at.block_offset, clamped),
        in->suppressed || glay_fragment_child_suppressed(in->f, i), 0};
    if (same_inline_box(box, cb->box, &data->inl->inline_mode)) {
      inline_cb_piece(cb, in->f, child.x, child.y, glay_fragment_size_in(c, flow), clamped);
      cb->shown = cb->shown || !child.suppressed;
    }
    else if (!box || glay_box_anonymous(box) || glay_box_mode(box) == &data->inl->inline_mode || table_inner(data, box)) {
      ok = inline_cb_push(a, s, child); /* (`in` may move) */
    }
  }
  if (!ok) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory finding an inline containing block", NULL);
    return GLAY_ERR_OOM;
  }
  return GLAY_OK;
}

GLAY_InlinePieces * glay__inline_pieces_ref(GLAY_InlinePieces * p) {
  if (p) {
    gcu_atomic_size_fetch_add(&p->refs, 1);
  }
  return p;
}

void glay__inline_pieces_unref(GLAY_InlinePieces * p) {
  while (p && gcu_atomic_size_fetch_sub(&p->refs, 1) == 1) {
    GLAY_InlinePieces * before = p->before;
    p->allocator->free_fn(p->allocator->ctx, p->items);
    p->allocator->free_fn(p->allocator->ctx, p);
    p = before;
  }
}

/* The box after `box` in the order of the tree, with `into` one in it, as long as it is in `top`; NULL: none. */
static const GLAY_Box * next_in(const GLAY_Box * box, const GLAY_Box * top, bool into) {
  if (into && glay_box_first_child(box)) {
    return glay_box_first_child(box);
  }
  while (box != top && !glay_box_next_sibling(box)) {
    box = glay_box_parent(box);
  }
  return box == top ? NULL : glay_box_next_sibling(box);
}

bool glay__inline_boxes_contain(const BlockLocal * l) {
  const GLAY_BlockModeData * data = l->data;
  if (!data->inl || (data->anonymous && !data->columns && !data->wrapper)) {
    return false;
  }
  for (const GLAY_Box * k = glay_box_first_child(l->box); k;) {
    const bool holds = glay_box_anonymous(k), is_inline = !holds && glay_box_mode(k) == &data->inl->inline_mode;
    if (glay__box_split_in(k)) {
      return true; /* a block among the parts of an inline box, which may be the containing block of what is in it */
    }
    if (is_inline && (inline_contains(data->props, k, false) || inline_contains(data->props, k, true))) {
      for (const GLAY_Box * in = glay_box_first_child(k); in; in = next_in(in, k, true)) {
        if (glay__box_abspos(in)) {
          return true;
        }
      }
      k = next_in(k, l->box, false);
      continue;
    }
    if (table_inner(data, k) && glay__table_part_contains(data->props, k)) {
      for (const GLAY_Box * in = glay_box_first_child(k); in; in = next_in(in, k, true)) {
        if (glay__box_abspos(in)) {
          return true;
        }
      }
    }
    /* (A cell contains its own, or passes them to its row, which the lines above look in.) */
    k = next_in(k, l->box, holds || is_inline || (table_inner(data, k) && glay__box_table(k)->part != GLAY_TABLE_BOX_ROW));
  }
  return false;
}

bool glay__grid_rows_named(const BlockLocal * l) {
  const GLAY_Grid * grid = glay__block_grid(l);
  for (const GLAY_Box * k = grid ? glay_box_first_child(l->box) : NULL; k; k = next_in(k, l->box, true)) {
    if (glay__box_abspos(k) && glay__grid_abspos_rows(grid, l->data->props, k)) {
      return true;
    }
  }
  return false;
}

/* The entry of `box` in `p`, made where it has none; NULL out of memory. */
static InlineCB * pieces_of(GLAY_InlinePieces * p, const GLAY_BlockModeData * data, const GMARK_CSS_Flow * flow, const GLAY_Box * box) {
  InlineCB * cb;
  for (size_t i = p->count; i-- > 0;) {
    if (same_inline_box(box, p->items[i].box, &data->inl->inline_mode)) {
      return &p->items[i];
    }
  }
  if (p->count == p->cap) {
    const size_t cap = p->cap ? p->cap * 2 : 4;
    InlineCB * grown = (InlineCB *)p->allocator->realloc_fn(p->allocator->ctx, p->items, cap * sizeof *grown);
    if (!grown) {
      return NULL;
    }
    p->items = grown;
    p->cap = cap;
  }
  cb = &p->items[p->count++];
  memset(cb, 0, sizeof *cb);
  cb->box = box;
  cb->rtl = gmark_css_flow_used_direction(flow) != gmark_css_computed_flow(glay__block_style_of(box)).direction;
  return cb;
}

GLAY_Result glay__inline_pieces_note(BlockLocal * l, GLAY_InlinePieces * before, GLAY_Unit up, GLAY_InlinePieces ** out, GLAY_Error * error) {
  const GLAY_BlockModeData * data = l->data;
  const GLAY_Allocator * a = l->allocator;
  GLAY_InlinePieces * p = NULL;
  InlineCBStack s = {NULL, 0, 0};
  bool ok = true;
  *out = NULL;
  for (size_t k = 0; ok && l->brk.inline_oofs && k < glay__fragment_builder_child_count(l->builder); k++) {
    GLAY_LogicalOffset from;
    const GLAY_Fragment * line = glay__fragment_builder_child(l->builder, k, &from);
    if (glay_fragment_box(line) && !glay_box_anonymous(glay_fragment_box(line)) && !table_inner(data, glay_fragment_box(line))) {
      continue;
    }
    ok = inline_cb_push(a, &s, (InlineCBAt){line, from.inline_offset, glay_unit_add(from.block_offset, up, &l->clamped),
        glay__fragment_builder_child_suppressed(l->builder, k), 0});
    while (ok && s.count) {
      InlineCBAt * in = &s.items[s.count - 1];
      const size_t i = in->i++;
      if (i == glay_fragment_child_count(in->f)) {
        s.count--;
        continue;
      }
      const GLAY_Fragment * c = glay_fragment_child(in->f, i);
      const GLAY_Box * box = glay_fragment_box(c);
      const GLAY_LogicalOffset at = glay_fragment_child_offset(in->f, i);
      const bool holds = !box || glay_box_anonymous(box), is_inline = !holds && glay_box_mode(box) == &data->inl->inline_mode;
      const InlineCBAt child = {c, glay_unit_add(in->x, at.inline_offset, &l->clamped), glay_unit_add(in->y, at.block_offset, &l->clamped),
          in->suppressed || glay_fragment_child_suppressed(in->f, i), 0};
      const bool part = table_inner(data, box);
      if ((is_inline && (inline_contains(data->props, box, false) || inline_contains(data->props, box, true))) ||
          (part && glay__table_part_contains(data->props, box))) {
        if (!p && (p = (GLAY_InlinePieces *)a->calloc_fn(a->ctx, 1, sizeof *p))) {
          gcu_atomic_size_init(&p->refs, 1);
          p->allocator = a;
        }
        InlineCB * cb = p ? pieces_of(p, data, &l->flow, box) : NULL;
        if (!(ok = cb != NULL)) {
          break;
        }
        inline_cb_piece(cb, in->f, child.x, child.y, glay_fragment_size_in(c, &l->flow), &l->clamped);
        cb->shown = cb->shown || !child.suppressed;
      }
      if (holds || is_inline || part) {
        ok = inline_cb_push(a, &s, child); /* (`in` may move) */
      }
    }
  }
  a->free_fn(a->ctx, s.items);
  if (!ok) {
    glay__inline_pieces_unref(p);
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory finding the inline containing blocks of a fragment", NULL);
  }
  if (p) {
    p->before = glay__inline_pieces_ref(before);
  }
  *out = p ? p : glay__inline_pieces_ref(before);
  return GLAY_OK;
}

/* Begin `cb` with what the fragments before this one had of its box. */
static void pieces_begin(BlockLocal * l, InlineCB * cb) {
  GLAY_Unit down;
  const GLAY_Mode * mode = &l->data->inl->inline_mode;
  for (const GLAY_InlinePieces * p = glay__positioned_pieces(l, &down); p; p = p->before) {
    for (size_t i = 0; i < p->count; i++) {
      const InlineCB * was = &p->items[i];
      if (!same_inline_box(was->box, cb->box, mode)) {
        continue;
      }
      if (!cb->found) {
        cb->end = was->end;
        cb->block_end = glay_unit_add(was->block_end, down, &l->clamped);
      }
      cb->start = was->start;
      cb->block_start = glay_unit_add(was->block_start, down, &l->clamped);
      cb->found = true;
      cb->shown = cb->shown || was->shown;
    }
  }
}

/* Find the containing blocks that are inline boxes among this container's out-of-flow boxes. */
static GLAY_Result oof_inline_cbs(const GLAY_BlockModeData * data, const GLAY_Box * owner, BlockLocal * l, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  InlineCBStack stack = {NULL, 0, 0};
  for (size_t i = 0; r == GLAY_OK && data->inl && (!data->anonymous || data->columns || data->wrapper) && i < l->oof.count; i++) {
    GLAY_Oof * e = &l->oof.items[i];
    const GLAY_Box * inline_box;
    const GMARK_CSS_Computed_Style * style;
    GLAY_Edges padding, border;
    InlineCB cb;
    GLAY_Unit low, size, height;
    if (e->done || e->cb_set || e->ahead || (e->inline_cb && !e->cb_open) ||
        !(inline_box = inline_cb_of(data, e->box, owner,
              glay__position(data->props, glay__block_style_of(e->box)) == GLAY_POSITION_FIXED))) {
      continue;
    }
    style = glay__block_style_of(inline_box);
    memset(&cb, 0, sizeof cb);
    cb.box = inline_box;
    cb.rtl = gmark_css_flow_used_direction(&l->flow) != gmark_css_computed_flow(style).direction;
    if (l->brk.on) {
      if (glay__block_break_goes_on(l) && !l->brk.within.discards) {
        e->cb_open = e->inline_cb = true; /* where the last piece is, all of them are looked at once */
        e->cb_box = inline_box;
        continue;
      }
      e->cb_open = false;
      pieces_begin(l, &cb);
    }
    for (size_t k = 0; k < glay__fragment_builder_child_count(l->builder); k++) {
      GLAY_LogicalOffset at;
      const GLAY_Fragment * c = glay__fragment_builder_child(l->builder, k, &at);
      const GLAY_Box * box = glay_fragment_box(c);
      if (r == GLAY_OK && (!box || glay_box_anonymous(box) || table_inner(data, box))) {
        r = inline_cb_in(l->allocator, &stack, &cb, data, c, &l->flow, at.inline_offset, at.block_offset,
            glay__fragment_builder_child_suppressed(l->builder, k), &l->clamped, error);
      }
    }
    if (r != GLAY_OK) {
      break;
    }
    if (!cb.found) {
      /* One in a ruby annotation with no text of its own has no fragment: it is empty there, as tall as the line that
         would hold what is in it, at that box's static position. */
      GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
      if (e->child != SIZE_MAX) {
        (void)glay__fragment_builder_child(l->builder, e->child, &at);
      }
      cb.start = cb.end = glay_unit_add(at.inline_offset, e->rect.offset.inline_offset, &l->clamped);
      cb.block_start = glay_unit_add(at.block_offset, e->rect.offset.block_offset, &l->clamped);
      cb.block_end = glay_unit_add(cb.block_start, e->rect.size.block_size, &l->clamped);
      cb.shown = true;
    }
    /* A row and a row group have no padding, and their borders are no part of them: all of it is the containing block. */
    const bool in_table = glay__box_table(inline_box)->part != GLAY_TABLE_BOX_NONE;
    memset(&padding, 0, sizeof padding);
    memset(&border, 0, sizeof border);
    if (!in_table && (r = glay__read_padding_border(data->props, style, &l->flow, l->content_inline, &padding, &border, &l->clamped,
                          error)) != GLAY_OK) {
      break;
    }
    /* Its padding box: what CSS 2 §10.1 and both browsers take, where css-position-3 says content edges. */
    cb.start = cb.rtl ? glay_unit_sub(cb.start, border.inline_end, &l->clamped)
                      : glay_unit_add(cb.start, border.inline_start, &l->clamped);
    cb.end = cb.rtl ? glay_unit_add(cb.end, border.inline_start, &l->clamped)
                    : glay_unit_sub(cb.end, border.inline_end, &l->clamped);
    cb.block_start = glay_unit_add(cb.block_start, border.block_start, &l->clamped);
    cb.block_end = glay_unit_sub(cb.block_end, border.block_end, &l->clamped);
    size = glay_unit_max_of(cb.rtl ? glay_unit_sub(cb.start, cb.end, &l->clamped)
                                   : glay_unit_sub(cb.end, cb.start, &l->clamped),
        glay_unit_zero());
    low = cb.rtl ? glay_unit_sub(cb.start, size, &l->clamped) : cb.start;
    height = glay_unit_max_of(glay_unit_sub(cb.block_end, cb.block_start, &l->clamped), glay_unit_zero());
    e->inline_cb = true;
    e->cb_box = inline_box;
    e->sticky = NULL;
    for (const GLAY_Box * x = inline_box; x && x != owner && !e->sticky; x = glay_box_parent(x)) {
      e->sticky = sticky_inline(data, x) ? x : NULL;
    }
    e->suppressed = !cb.shown;
    e->cb.offset.inline_offset = low;
    e->cb.offset.block_offset = cb.block_start;
    e->cb.size.inline_size = size;
    e->cb.size.block_size = height;
    if (l->brk.on) {
      const GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
      GLAY_LogicalOffset moved = {glay_unit_zero(), glay_unit_zero()};
      /* (A row is where it was moved to in the table's fragments already.) */
      if (!in_table && (r = glay__relative_chain(data->props, data->inl, inline_box, owner, &basis, glay__box_new_pass(inline_box), &moved,
                            &l->clamped, error)) != GLAY_OK) {
        break;
      }
      e->cb_moved = moved;
      e->cb.offset.inline_offset = glay_unit_sub(e->cb.offset.inline_offset, moved.inline_offset, &l->clamped);
      e->cb.offset.block_offset = glay_unit_sub(e->cb.offset.block_offset, moved.block_offset, &l->clamped);
      e->rect.offset.inline_offset = glay_unit_sub(e->rect.offset.inline_offset, moved.inline_offset, &l->clamped);
      e->rect.offset.block_offset = glay_unit_sub(e->rect.offset.block_offset, moved.block_offset, &l->clamped);
    }
    e->cb_flow = l->flow;
    e->cb_flow.direction = gmark_css_computed_flow(style).direction;
  }
  l->allocator->free_fn(l->allocator->ctx, stack.items);
  return r;
}

GLAY_Result glay__block_oof_from_child(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  return glay__oof_take(l->allocator, &l->oof, res, &l->flow, glay__fragment_builder_child_count(l->builder) - 1, &l->clamped,
      error);
}

static GLAY_Result oof_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  return glay__block_refusal_add(l->allocator, l, box, feature, step, error);
}

/* What escapes a positioned box can be contained by an inline box here, as that box is itself. */
static GLAY_Result oof_escaped(void * user, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  const GLAY_Result r = l->brk.on ? glay__positioned_known(l, error) : GLAY_OK;
  return r != GLAY_OK ? r : oof_inline_cbs(l->data, l->box, l, error);
}

static void oof_absorb(void * user, const GLAY_Dependencies * deps) {
  glay__block_absorb((BlockLocal *)user, deps);
}

static GLAY_Result oof_took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  GLAY_Result r = glay__block_refusals_take(l->allocator, l, res, error);
  if (r != GLAY_OK) {
    return r;
  }
  return glay__block_excl_note(l, e->box, e->inline_cb ? e->cb_box : NULL, res, error);
}

GLAY_Result glay__block_oof_wrap(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  GLAY_WrapContext * wrap = glay__block_wraps(l) ? glay__block_wrap_context(l) : NULL;
  const GLAY_WrapContext * at = wrap;
  GLAY_WrapContext * open = NULL;
  GLAY_Result r;
  if (!glay__wrap_next_within(&at)) {
    return glay__block_wrap_into(l, box, wrap, rect, out, error);
  }
  r = glay__wrap_open(l->allocator, wrap, inline_cb_of(l->data, box, l->box, glay__box_position(l->data->props, box) == GLAY_POSITION_FIXED), &open, error);
  if (r == GLAY_OK) {
    r = glay__block_wrap_into(l, box, open, rect, out, error);
  }
  glay__wrap_unref(open);
  return r;
}

GLAY_LogicalRect glay__block_inflow_rect(BlockLocal * l, GLAY_LogicalOffset from) {
  GLAY_LogicalRect r;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit ie = glay_unit_add(l->inflow_inline_end, l->padding.inline_end, &l->clamped);
  GLAY_Unit be = glay_unit_add(l->inflow_block_end, l->padding.block_end, &l->clamped);
  if (l->has_item_reach) {
    ie = glay_unit_max_of(ie, l->item_reach[0]);
    be = glay_unit_max_of(be, l->item_reach[1]);
  }
  r.offset = from;
  r.size.inline_size = glay_unit_max_of(glay_unit_sub(ie, from.inline_offset, &l->clamped), zero);
  r.size.block_size = glay_unit_max_of(glay_unit_sub(be, from.block_offset, &l->clamped), zero);
  return r;
}

GLAY_Result glay__block_oof_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  glay__anchor_free(s);
  memset(s, 0, sizeof *s);
  if (l->brk.on && (r = glay__positioned_take(step, l, error)) != GLAY_OK) {
    return r;
  }
  if (!l->oof.count) {
    return GLAY_OK;
  }
  if (glay__block_styled(data, glay_step_box(step)) && !data->embedded) {
    glay__oof_contains(data->props, glay_step_box(step), false, &s->absolute, &s->fixed);
  }
  if ((r = oof_inline_cbs(data, glay_step_box(step), l, error)) != GLAY_OK) {
    return r;
  }
  s->props = data->props;
  s->allocator = l->allocator;
  s->holder_box = glay_step_box(step);
  s->max_options = glay__box_tree_max_options(glay__box_tree(glay_step_box(step)));
  s->max_layouts = glay__box_tree_max_layouts(glay__box_tree(glay_step_box(step)));
  s->tree = data->inl ? data->inl->tree : NULL;
  s->inline_mode = data->inl ? &data->inl->inline_mode : NULL;
  s->flow = l->flow;
  s->holder = l->size;
  s->cb.offset.inline_offset = l->border.inline_start;
  s->cb.offset.block_offset = glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped);
  s->cb.size.inline_size = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(l->size.inline_size, l->border.inline_start, &l->clamped), l->border.inline_end, &l->clamped),
      zero);
  s->cb.size.block_size = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(l->size.block_size, l->fs_growth, &l->clamped),
                                      l->border.block_start, &l->clamped),
                        l->border.block_end, &l->clamped),
          l->gutter_block, &l->clamped),
      zero);
  s->round = l->gutter;
  s->round.block_end = glay_unit_add(s->round.block_end, l->fs_growth, &l->clamped);
  s->scrollport = &l->scrollport;
  s->environment = glay_step_space(step)->environment;
  s->scrolls = l->ov.scroll;
  if (data->grid) {
    s->grid = glay__block_grid(l);
    s->grid_origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    s->grid_origin.block_offset = glay__block_content_block_start(l);
  }
  if (s->scrolls) {
    /* The scrollable containing block: the padding box, grown to the in-flow content and the end padding past it
       (css-position-4, "Scrollable Containing Block"). */
    s->extent = s->cb;
    s->has_extent = true;
    if (l->has_inflow) {
      GLAY_LogicalRect in = glay__block_inflow_rect(l, s->cb.offset);
      glay__logical_rect_union(&s->extent, &in, &l->clamped);
    }
  }
  s->user = l;
  s->refuse = oof_refuse;
  s->absorb = oof_absorb;
  s->took = oof_took;
  s->escaped = oof_escaped;
  s->wrap = glay__block_oof_wrap;
  s->lines_env = data->inl;
  s->lines = glay__line_grid_in(l, zero);
  s->lines_box = s->holder_box;
  s->clamped = &l->clamped;
  glay__positioned_solve(l, s);
  return GLAY_OK;
}

GLAY_Result glay__block_content_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  if (l->legend && !l->legend_done) {
    l->on_legend = true;
    l->child = l->legend; /* first, since its size is the block-start border's (legend_place()) */
    return GLAY_OK;
  }
  if (l->brk.from && l->brk.was.overhangs) {
    GLAY_Result r = glay__block_break_overhangs_resume(l, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (l->brk.from && !l->column_flow && (glay_break_token_finished(l->brk.from) || (!data->math && (!data->inl || !glay__inline_owner(data->inl, glay_step_box(step)))))) {
    size_t n = glay_break_token_child_count(l->brk.from);
    l->child = n ? glay_break_token_box(glay_break_token_child(l->brk.from, 0)) : NULL;
    glay__block_break_at(l);
    return GLAY_OK;
  }
  if (data->flex || l->column_flow) {
    l->child = NULL; /* its items are flex.c's (flex_content()), its columns multicol.c's */
    return GLAY_OK;
  }
  if (data->math && glay__math_arranged(glay_step_box(step))) {
    return glay__math_kids_find(data, step, l, false, error);
  }
  if (data->math) {
    GLAY_Result r = glay__math_operator_draw(data, step, l, error);
    if (r != GLAY_OK || l->math_drawn) {
      return r;
    }
  }
  if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
    /* An inline formatting context (CSS 2 §9.4.2): its atomic inlines laid out, then its lines, in one go. */
    l->ifc = true;
    l->child = NULL;
    GLAY_Result r = glay__block_atoms_find(data, step, l, error);
    if (r == GLAY_OK && (r = glay__block_text_floats_find(data, l, error)) == GLAY_OK && l->brk.from && glay_break_token_child_count(l->brk.from)) {
      l->child = glay_break_token_box(glay_break_token_child(l->brk.from, 0)); /* the floats that go on come before the lines */
    }
    return r;
  }
  if (data->wrapper) {
    glay__table_wrap_next(step, l, true);
    return GLAY_OK;
  }
  return glay__block_in_flow_noting(l, glay_box_first_child(glay_step_box(step)), &l->child, error);
}

GLAY_Result glay__block_place_marker(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_Fragment * mf = glay_layout_result_fragment(l->marker_res);
  GLAY_LogicalSize size = glay_fragment_size_in(mf, &l->flow);
  GLAY_Baselines mb = glay_fragment_baselines(mf);
  const GMARK_CSS_Value * side = gmark_css_computed_root(glay__block_style_of(box), data->props->marker_side);
  GLAY_LogicalOffset at;
  bool end_side = false;
  if (glay__is_keyword(side, "match-parent")) {
    /* The parent element's directionality: the parent box's (an anonymous block box's is its parent's). The root's
       parent is the initial containing block, which is no element: the root's own. */
    const GLAY_Box * parent = glay_box_parent(box);
    while (parent && glay_box_anonymous(parent) && glay_box_parent(parent)) {
      parent = glay_box_parent(parent);
    }
    if (parent && glay_box_parent(parent) && glay__block_style_of(parent)) {
      end_side = gmark_css_computed_flow(glay__block_style_of(parent)).direction != l->flow.direction;
    }
  }
  at.inline_offset = end_side ? l->inline_size : glay_unit_sub(glay_unit_zero(), size.inline_size, &l->clamped);
  if (l->baselines.has_first) {
    /* Aligned on the item's dominant baseline by its own of that kind, not by the one each exports. */
    double move = 0;
    GLAY_Unit by;
    GLAY_Result r = glay__inline_marker_offset(data->inl, glay__block_style_of(box), l->baseline_source, glay__fragment_baseline_source(mf),
        &move, &l->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (!glay_unit_from_measure(move, &by, &l->clamped)) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A list marker's baseline was measured as not a number", "layout-inline");
    }
    at.block_offset = glay_unit_add(glay_unit_sub(l->baselines.first, mb.has_first ? mb.first : glay_unit_zero(), &l->clamped), by,
        &l->clamped);
    /* Beside the floats that come before the item, as its lines are. CSS 2, 12.5 leaves the position there undefined, and
       both pinned browsers move the marker by what those floats take of the item's content box, and by none of its own;
       where the floats end above the marker of a tall line it is Chromium that leaves it at the item's edge. */
    at.inline_offset = glay_unit_add(at.inline_offset, glay__block_marker_room(l, glay_step_space(step)->exclusions, at.block_offset,
        size.block_size, end_side), &l->clamped);
  }
  else {
    at.block_offset = glay__block_content_block_start(l);
  }
  {
    /* ::marker takes no margin properties (CSS Lists 3, 3.1.1): its used margins are 0. */
    GLAY_Unit margin[4] = {0};
    GLAY_Result r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(mf), at, error);
    if (r == GLAY_OK) {
      glay__fragment_builder_set_child_margins(l->builder, glay__fragment_builder_child_count(l->builder) - 1, margin);
    }
    return r;
  }
}

void glay__block_inflow_reach(BlockLocal * l, GLAY_Unit inline_end, GLAY_Unit block_end) {
  if (!l->has_inflow) {
    l->has_inflow = true;
    l->inflow_inline_end = inline_end;
    l->inflow_block_end = block_end;
    return;
  }
  l->inflow_inline_end = glay_unit_max_of(l->inflow_inline_end, inline_end);
  l->inflow_block_end = glay_unit_max_of(l->inflow_block_end, block_end);
}

/* A line box placed at `at` (in this box's flow) as in-flow content: its block extent, and along it what it holds, its
   overflow (its text's extent and what its inline boxes and atomic inlines add, inline_lines.c) as layout placed it, before
   any transform: a transformed atomic inline adds its projected box to the scrollable overflow (its contribution), and
   the end padding is not added past that (both pinned browsers, the corpus's transform-end-padding). */
static void inflow_line(BlockLocal * l, const GLAY_Fragment * line, GLAY_LogicalOffset at) {
  GLAY_LogicalSize ls = glay_fragment_size_in(line, &l->flow);
  GLAY_LogicalRect o = glay__fragment_inflow(line);
  GLAY_Unit ie = glay_unit_add(at.inline_offset, glay_unit_add(o.offset.inline_offset, o.size.inline_size, &l->clamped), &l->clamped);
  glay__block_inflow_reach(l, ie, glay_unit_add(at.block_offset, ls.block_size, &l->clamped));
}

void glay__block_atom_column_next(const GLAY_BlockModeData * data, BlockLocal * l, bool all) {
  while (l->atom < l->atom_count && !(atom_in_column(data, l, l->atoms[l->atom].box) &&
                                         (all || glay__inline_reads_column(data->inl, l->atoms[l->atom].box)))) {
    l->atom++;
  }
}

GLAY_Result glay__block_columns_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit width, int pass,
    GLAY_Error * error) {
  GLAY_Result r = glay__inline_column_heights(data->inl, glay_step_box(step), &l->flow, width, &l->child_percent_block, l->atoms,
      l->atom_count, pass, &l->columns, glay_step_allocator(step), &l->clamped, error);
  l->columns_found = true;
  l->atom = 0;
  return r;
}

/* A line box in the box with `room` left on it, among those `text-group-align` takes together. */
static void line_room_take(BlockLocal * l, GLAY_Unit room) {
  l->line_room = l->has_line_room ? glay_unit_min_of(l->line_room, room) : room;
  l->has_line_room = true;
}

/* A fragment's physical size. */
static GLAY_Result physical_extent(const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit * width, GLAY_Unit * height,
    bool * clamped, GLAY_Error * error) {
  GLAY_LogicalRect r;
  GLAY_PhysicalRect p;
  GLAY_Result result;
  memset(&r, 0, sizeof r);
  r.size = glay_fragment_size_in(f, flow);
  if ((result = glay_logical_to_physical(flow, glay_unit_zero(), glay_unit_zero(), &r, &p, clamped)) != GLAY_OK) {
    return glay__block_fail(error, result, "A fragment's size would not turn into a physical one", NULL);
  }
  *width = p.width;
  *height = p.height;
  return GLAY_OK;
}

/* A fragment being searched: its next child, and where it is in the line, physical px. */
typedef struct Seek {
  const GLAY_Fragment * f;
  size_t next;
  double x, y;
} Seek;

/* Where the fragment of atomic inline `want` is in line fragment `line` of a box in `flow`: `*found`, and its offset in the line in
   `*at`. It can be any depth down, in the fragments of ruby and initial letters, and in one of another writing mode. */
static GLAY_Result find_atom(const BlockLocal * l, const GLAY_Fragment * line, const GLAY_Box * want, bool * found,
    GLAY_LogicalOffset * at, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  Seek first = {line, 0, 0, 0}, * stack = &first, * grown = NULL;
  size_t depth = 1, cap = 1;
  GLAY_Result r = GLAY_OK;
  *found = false;
  while (depth && !*found && r == GLAY_OK) {
    Seek * s = &stack[depth - 1];
    double x = 0, y = 0;
    const GLAY_Fragment * c;
    const GLAY_Box * box;
    if (s->next >= glay_fragment_child_count(s->f)) {
      depth--;
      continue;
    }
    c = glay_fragment_child(s->f, s->next);
    glay__fragment_child_origin(s->f, s->next++, &x, &y);
    x += s->x;
    y += s->y;
    box = glay_fragment_box(c);
    if (box == want) {
      GLAY_PhysicalRect p;
      GLAY_Unit width, height;
      if (!glay_unit_from_measure(x, &p.x, clamped) || !glay_unit_from_measure(y, &p.y, clamped)) {
        r = glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline's position is not a number", NULL);
      }
      else if ((r = physical_extent(c, &l->flow, &p.width, &p.height, clamped, error)) == GLAY_OK &&
          (r = physical_extent(line, &l->flow, &width, &height, clamped, error)) == GLAY_OK) {
        *at = glay__logical_in(&l->flow, width, height, &p, clamped).offset;
        *found = true;
      }
    }
    else if (glay_fragment_child_count(c) && (!box || !l->data->inl || !glay__inline_atomic(l->data->inl, box))) {
      if (depth == cap) {
        Seek * bigger = cap > SIZE_MAX / 2 / sizeof *bigger ? NULL
            : (Seek *)a->malloc_fn(a->ctx, 2 * cap * sizeof *bigger);
        if (!bigger) {
          r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory finding an atomic inline", NULL);
          break;
        }
        memcpy(bigger, stack, depth * sizeof *bigger);
        a->free_fn(a->ctx, grown);
        stack = grown = bigger;
        cap *= 2;
      }
      stack[depth++] = (Seek){c, 0, x, y};
    }
  }
  a->free_fn(a->ctx, grown);
  return r;
}

static int box_order(const void * a, const void * b) {
  return glay__box_tree_order(((const GLAY_Oof *)a)->box, ((const GLAY_Oof *)b)->box);
}

/* The out-of-flow boxes that escape the atomic inlines on the lines: their static-position rectangles go where the lines
   put the atomic inline. Those of an atomic inline's twin for the first line, or of the box it twins, that is not on a
   line are the other's. */
static GLAY_Result oof_from_atoms(BlockLocal * l, GLAY_Error * error) {
  GLAY_Result r;
  for (size_t k = 0; k < l->atom_count; k++) {
    const GLAY_LayoutOutputs * o = l->held[k] ? glay_layout_result_outputs(l->held[k]) : NULL;
    bool found = false, twinned;
    if (!o || !o->out_of_flow_count) {
      continue;
    }
    for (size_t i = 0; i < glay__fragment_builder_child_count(l->builder) && !found; i++) {
      GLAY_LogicalOffset line_at, at;
      const GLAY_Fragment * line = glay__fragment_builder_child(l->builder, i, &line_at);
      size_t from = l->oof.count;
      bool here;
      if ((r = find_atom(l, line, l->atoms[k].box, &here, &at, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!here) {
        continue;
      }
      found = true;
      if ((r = glay__oof_take(l->allocator, &l->oof, l->held[k], &l->flow, i, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      for (size_t j = from; j < l->oof.count; j++) {
        GLAY_Oof * e = &l->oof.items[j];
        e->rect.offset.inline_offset = glay_unit_add(e->rect.offset.inline_offset, at.inline_offset, &l->clamped);
        e->rect.offset.block_offset = glay_unit_add(e->rect.offset.block_offset, at.block_offset, &l->clamped);
      }
    }
    twinned = (k && glay__box_line_twin(l->atoms[k - 1].box) == l->atoms[k].box) ||
        (k + 1 < l->atom_count && glay__box_line_twin(l->atoms[k].box) == l->atoms[k + 1].box);
    if (!found && !twinned && l->brk.on && !l->atoms[k].unshown && (l->brk.from || l->brk.lines.broke)) {
      continue; /* its line is in another fragment, which takes them */
    }
    if (!found && !twinned && !(l->atoms[k].unshown && l->brk.from)) { /* (one that none shows is taken by the first fragment) */
      /* One no line shows (in a ruby annotation that is hidden, CSS Ruby 1, 2.4) has nowhere it would have stood: the
         static position is a guess (CSS 2 §10.3.7), the start of the content box. */
      size_t from = l->oof.count;
      if ((r = glay__oof_take(l->allocator, &l->oof, l->held[k], &l->flow, SIZE_MAX, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      for (size_t j = from; j < l->oof.count; j++) {
        GLAY_Oof * e = &l->oof.items[j];
        e->rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
        e->rect.offset.block_offset = glay__block_content_block_start(l);
        e->rect.size.inline_size = e->rect.size.block_size = glay_unit_zero();
      }
    }
  }
  return GLAY_OK;
}

/* Whether the lines put a float where it has to be asked for again (GLAY_InlineFloat::wanted): then the box is laid out again round the answer. */
static GLAY_Result lines_want(GLAY_ModeStep * step, BlockLocal * l, const GLAY_InlineFloats * floats, GLAY_Error * error) {
  BlockFloats * f = &l->floats;
  for (size_t i = floats->first; floats->bounded && i < floats->count && !f->text_again; i++) {
    f->text_again = f->text[i].wanted;
  }
  if (!f->text_again) {
    return GLAY_OK;
  }
  glay_exclusions_unref(floats->after);
  if (f->rounds >= glay_step_limits(step)->max_restarts) {
    return glay__block_fail(error, GLAY_ERR_LIMIT, "A paragraph's floats were asked for in other places more often than the restart limit", "max_restarts");
  }
  return GLAY_OK;
}

/* Where the floats are, and the atomic inlines that read the line grid, which only the lines say. */
static GLAY_Result lines_from_atoms(BlockLocal * l, size_t placed, GLAY_Error * error) {
  const GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  const BlockFloats * f = &l->floats;
  const size_t children = glay__fragment_builder_child_count(l->builder), floats = placed - f->first, count = l->atom_count + floats;
  uint64_t pass = 0;
  size_t line = 0; /* where the last one is: they are mostly in order */
  GLAY_Result r = GLAY_OK;
  const bool grid = l->lines.meets && glay__line_grid_in(l, glay_unit_zero()).active, wraps = glay__block_wraps(l);
  if (!grid && !wraps) {
    return GLAY_OK;
  }
  for (size_t k = grid ? 0 : l->atom_count; k < count && r == GLAY_OK; k++) {
    const size_t i = k - l->atom_count; /* (of a float) */
    const GLAY_Box * box = k < l->atom_count ? l->atoms[k].box : f->text[f->first + i].box;
    const GLAY_LayoutResult * res = k < l->atom_count ? l->held[k] : f->held[f->first + i];
    GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()}, in = at, moved = at;
    bool found = k >= l->atom_count;
    if (!res || !((grid && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_LINE_GRID)) || (found && wraps))) {
      continue;
    }
    if (found) {
      (void)glay__fragment_builder_child(l->builder, children - floats + i, &at);
    }
    for (size_t n = 0; n < children && !found; n++, line = found ? line : (line + 1) % children) {
      if ((r = find_atom(l, glay__fragment_builder_child(l->builder, line, &at), box, &found, &in, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    if (!found) {
      continue; /* (no line shows it) */
    }
    pass = pass ? pass : glay__box_new_pass(box);
    if ((r = glay__relative_chain(l->data->props, l->data->inl, box, l->box, &basis, pass, &moved, &l->clamped, error)) == GLAY_OK) {
      at.block_offset = glay_unit_sub(glay_unit_add(at.block_offset, in.block_offset, &l->clamped), moved.block_offset, &l->clamped);
      at.inline_offset = glay_unit_sub(at.inline_offset, moved.inline_offset, &l->clamped);
      r = k >= l->atom_count ? glay__block_float_at(l, box, res, at, error) : glay__block_line_at(l, box, res, at.block_offset, error);
    }
  }
  return r;
}

/* The atomic inlines in the lines placed here that run past the page's end further than their line does, which lays claim to pages of
   its own (CSS Fragmentation 3, 4.4: what is monolithic may be sliced; both pinned browsers). A line that runs past the end itself is
   sliced whole, and has what is in it with it. */
static GLAY_Result overhangs_from_atoms(BlockLocal * l, GLAY_Error * error) {
  const size_t children = glay__fragment_builder_child_count(l->builder);
  size_t line = 0; /* where the last one is: they are mostly in order */
  if (l->clamp_found || l->brk.uncut || glay__overflow_block(&l->ov, &l->flow) != GLAY_OVERFLOW_VISIBLE) {
    return GLAY_OK;
  }
  for (size_t k = 0; k < l->atom_count; k++) {
    GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()}, in = at;
    const GLAY_Fragment * f = l->held[k] ? glay_layout_result_fragment(l->held[k]) : NULL;
    GLAY_LogicalRect all;
    bool found = false;
    GLAY_Result r;
    if (!f) {
      continue;
    }
    const GLAY_LogicalSize size = glay_fragment_size_in(f, &l->flow);
    const GLAY_LogicalSize basis = {l->content_inline, l->brk.end};
    /* (Only one that something overflows can run past its line.) */
    if (!glay__fragment_contribution(f, at, &l->flow, basis, NULL, &all, &l->clamped) ||
        glay_unit_cmp(glay_unit_add(all.offset.block_offset, all.size.block_size, &l->clamped), size.block_size) <= 0) {
      continue;
    }
    for (size_t n = 0; n < children && !found; n++, line = found ? line : (line + 1) % children) {
      const GLAY_Fragment * row = glay__fragment_builder_child(l->builder, line, &at);
      if (glay_fragment_box(row)) {
        continue; /* a float */
      }
      if ((r = find_atom(l, row, l->atoms[k].box, &found, &in, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (found && glay_unit_cmp(glay_unit_add(glay_unit_add(glay__block_starts_at(l, &l->strut), at.block_offset, &l->clamped),
                                     glay_fragment_size_in(row, &l->flow).block_size, &l->clamped),
                       l->brk.end) > 0) {
        break;
      }
      if (found) {
        in.block_offset = glay_unit_add(in.block_offset, at.block_offset, &l->clamped);
        in.inline_offset = glay_unit_add(in.inline_offset, at.inline_offset, &l->clamped);
        if ((r = glay__block_break_overhang(l, f, in, error)) != GLAY_OK) {
          return r;
        }
      }
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__block_lay_inline(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  size_t oofs = l->oof.count;
  GLAY_InlineOut io;
  GLAY_InlineFloats floats = glay__block_text_floats(step, l);
  GLAY_LogicalOffset origin;
  GLAY_Unit shown = glay_unit_zero();
  GLAY_Result r = glay__line_grid_lines(l, &floats, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (l->brk.on) {
    if (!glay__block_break_lines(step, l)) {
      l->child = NULL;
      return GLAY_OK;
    }
    if (l->brk.lines.from) {
      /* The first line may be one that earlier pages show in part. */
      shown = glay_unit_from_raw(l->brk.lines.from->shown, NULL);
      floats.content.offset.block_offset = glay_unit_sub(floats.content.offset.block_offset, shown, &l->clamped);
    }
    glay__block_break_floats(l, &floats);
  }
  origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  origin.block_offset = glay_unit_sub(glay__block_content_block_start(l), shown, &l->clamped);
  data->inl->columns = l->reads_columns ? &l->columns : NULL;
  data->inl->inset_owner = glay_step_box(step);
  data->inl->inset.flow = &l->flow;
  data->inl->inset.inline_size = l->content_inline;
  data->inl->inset.block_size = l->inset_block;
  if (l->cell) {
    data->inl->character_axis = content_axis(step, l);
  }
  if (data->math && (r = glay__math_shown_set(data, glay_step_space(step), l->box, error)) != GLAY_OK) {
    return r;
  }
  glay__block_break_edges(glay_step_space(step), l);
  const size_t lines_at = glay__fragment_builder_child_count(l->builder);
  r = glay__inline_layout(data->inl, glay_step_box(step), &l->flow, l->content_inline, &l->child_percent_block, origin, l->atoms, l->atom_count,
           l->clamp.active && !l->clamp_found ? &l->clamp : NULL, &l->group, l->builder, &l->oof, &floats,
           l->brk.on ? &l->brk.lines : NULL, glay_step_allocator(step), &io, &l->clamped, error);
  data->inl->columns = NULL;
  data->inl->after_break = data->inl->before_break = false;
  data->inl->after_spanner = data->inl->before_spanner = false;
  data->inl->math_shown = NULL;
  memset(&data->inl->character_axis, 0, sizeof data->inl->character_axis);
  if (r != GLAY_OK) {
    return r;
  }
  if ((r = lines_want(step, l, &floats, error)) != GLAY_OK || l->floats.text_again) {
    return r;
  }
  glay__line_grid_lined(l, &floats);
  if (l->brk.lines.push) {
    l->brk.push = l->brk.exact = true;
    return GLAY_OK;
  }
  l->brk.stopped = l->brk.stopped || l->brk.lines.broke;
  /* Where all that is here of the lines is the rest of one that a page's end sliced, nothing is placed after the slice: the margin of what
     follows is cut as at any break, as after what is left of a sliced box (both pinned browsers). */
  if (glay_unit_cmp(shown, glay_unit_zero()) > 0 && !l->brk.lines.broke && glay__fragment_builder_child_count(l->builder) == lines_at + 1) {
    l->brk.slice_last = true;
  }
  if (l->brk.lines.in_letter &&
      (r = glay__block_refusal_add(l->allocator, l, l->box, "a region break beside an initial letter that is several lines high", "7.Z9", error)) != GLAY_OK) {
    goto fail;
  }
  if (l->brk.on && (r = glay__block_break_floats_placed(l, &floats, error)) != GLAY_OK) {
    goto fail;
  }
  if ((r = oof_from_atoms(l, error)) != GLAY_OK || (r = glay__block_text_floats_oofs(l, floats.placed, error)) != GLAY_OK ||
      (r = lines_from_atoms(l, floats.placed, error)) != GLAY_OK) {
    goto fail;
  }
  bool in_order = true; /* as they mostly are, which one pass over neighbors tells */
  for (size_t i = oofs + 1; i < l->oof.count && in_order; i++) {
    in_order = box_order(&l->oof.items[i - 1], &l->oof.items[i]) <= 0;
  }
  if (!in_order) {
    qsort(l->oof.items + oofs, l->oof.count - oofs, sizeof *l->oof.items, box_order);
  }
  if (l->brk.on && (r = overhangs_from_atoms(l, error)) != GLAY_OK) {
    goto fail;
  }
  io.block_size = glay_unit_max_of(glay_unit_sub(io.block_size, shown, &l->clamped), glay_unit_zero());
  /* (Text that has ended goes on without a line where its last break clears floats that do: it is as high as that takes.) */
  const bool high = io.has_lines || (l->brk.from && glay_unit_cmp(io.block_size, glay_unit_zero()) > 0);
  glay__block_text_floats_take(l, &floats, high, io.block_size);
  if ((r = glay__block_break_floats_mark(l, error)) != GLAY_OK) {
    return r;
  }
  if (l->floats.stopped) {
    return GLAY_OK;
  }
  if (io.has_line_room) {
    line_room_take(l, io.line_room);
  }
  /* A clamp point at the container's start is before all of its lines: they are suppressed, as children after one are. */
  if (l->clamp.active && l->clamp_found) {
    for (size_t i = lines_at; i < glay__fragment_builder_child_count(l->builder); i++) {
      if ((r = glay_fragment_builder_suppress_child(l->builder, i, error)) != GLAY_OK) {
        goto fail;
      }
    }
  }
  for (size_t i = 0; i < glay__fragment_builder_child_count(l->builder); i++) {
    GLAY_LogicalOffset at;
    const GLAY_Fragment * line = glay__fragment_builder_child(l->builder, i, &at);
    if (!glay__fragment_builder_child_suppressed(l->builder, i) && !glay_fragment_box(line)) { /* (a float has a box, a line none) */
      inflow_line(l, line, at);
    }
  }
  if (glay_unit_cmp(shown, glay_unit_zero()) > 0) {
    /* (The first line is the one that earlier pages show in part; a float before it has a box.) */
    GLAY_LogicalOffset at;
    size_t i = lines_at;
    while (i < glay__fragment_builder_child_count(l->builder) && glay_fragment_box(glay__fragment_builder_child(l->builder, i, &at))) {
      i++;
    }
    glay__fragment_builder_set_child_again(l->builder, i);
  }
  if (high) {
    if (l->leading) {
      l->leading_strut = l->strut;
      l->leading = false;
    }
    l->placed = true;
    l->pos = io.block_size;
    memset(&l->strut, 0, sizeof l->strut);
  }
  l->baselines = io.baselines;
  l->baseline_source = io.baseline_source;
  if (l->clamp.active && !l->clamp_found) {
    l->clamp_passed += io.clamp.passed;
    if (io.clamp.found) {
      /* The clamp point is between two of its lines: the content ends at the last line before it. */
      l->clamp_found = true;
      l->pos = io.clamp_end;
      l->clamp_shrink = glay_unit_max_of(glay_unit_sub(io.clamp.reach, io.clamp_end, &l->clamped), glay_unit_zero());
      glay__block_clamp_snap(l);
    }
    else {
      l->clamp.lines = io.clamp.lines;
      l->clamp.skip = io.clamp.skip;
    }
  }
  l->child = NULL;
  return GLAY_OK;
fail:
  glay_exclusions_unref(floats.after);
  return r;
}

GLAY_Result glay__block_record_used(BlockLocal * l, size_t index, bool trimmed, bool through, GLAY_Error * error) {
  GLAY_Unit margin[4], inset[4];
  GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  unsigned sides = 0;
  const GLAY_Unit cut = l->child_margin_cut;
  GLAY_Result r;
  l->past_first = true;
  l->child_margin_cut = glay_unit_zero();
  if (glay_box_anonymous(l->child) || glay__table_wrap_grid(l)) {
    l->last_inflow = SIZE_MAX;
    return GLAY_OK;
  }
  glay__physical_edges(&l->flow, l->child_used_start, l->child_used_end, trimmed ? glay_unit_zero() : l->child_margin_start,
      trimmed && through ? glay_unit_zero() : l->child_margin_end, margin);
  glay__fragment_builder_set_child_margins(l->builder, index, margin);
  glay__fragment_builder_cut_child_margin(l->builder, index, cut);
  l->last_inflow = index;
  if ((r = glay__used_relative_insets(l->data->props, glay__block_style_of(l->child), &basis, &sides, inset, &l->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sides) {
    glay__fragment_builder_set_child_insets(l->builder, index, sides, inset);
  }
  return GLAY_OK;
}

bool glay__block_child_narrower(const BlockLocal * l, const GLAY_Fragment * f) {
  return glay__table_wrapper(l->child) && !l->child_orthogonal && l->child_space.fixed_inline.kind == GLAY_SIZE_DEFINITE &&
         glay_unit_cmp(glay_fragment_size_in(f, &l->flow).inline_size, l->child_space.fixed_inline.value) < 0;
}

GLAY_Result glay__block_place(GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Unit content_start = glay__block_content_block_start(l);
  GLAY_MarginStrut before;
  GLAY_LogicalOffset at;
  bool suppressed = l->clamp_found; /* it follows the clamp point */
  bool trimmed = false;
  bool counted = l->clamp.active && !l->clamp_found && l->child_space.line_clamp.active;
  bool place;
  const bool grid = glay__table_wrap_grid(l);
  GLAY_ExclusionSpace * around;
  GLAY_Result r = glay__rhythm_place(l, res, error);
  if (r != GLAY_OK || l->rhythm.again) {
    return r;
  }
  if (l->column_flow && glay__multicol_spanner_moves(l, res)) {
    l->rhythm.again = true;
    return GLAY_OK;
  }
  if (l->child_orthogonal || glay__block_child_narrower(l, f)) {
    GLAY_Unit ms, me, extent = glay_fragment_size_in(f, &l->flow).inline_size;
    glay__solve_inline_margins(l->content_inline, extent, l->child_ms, l->child_me, &ms, &me, &l->clamped);
    (void)me;
    if (l->child_justify != GLAY_ALIGN_NORMAL) {
      ms = glay__block_justify(l->child_justify, l->child_justify_safety, l->content_inline, l->child_ms, l->child_me, extent, &l->clamped);
    }
    else if (!l->child_orthogonal && !l->data->wrapper) {
      html_align(l, l->child, l->content_inline, l->child_ms, l->child_me, extent, &ms, &l->clamped);
    }
    l->child_used_start = glay__block_used_start_margin(l->child_ms, ms);
    l->child_used_end = glay__block_end_margin(l->child_justify, l->content_inline, l->child_ms, l->child_me, extent, ms, &l->clamped);
    l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
        &l->clamped);
  }
  /* Where it goes elsewhere for what is asked after that, its floats and letters were nowhere. */
  around = glay_exclusions_ref(l->floats.space);
  if ((r = glay__block_child_settles(l, res, &place, error)) != GLAY_OK || !place) {
    glay_exclusions_unref(around);
    return r;
  }
  if ((l->child_orthogonal || glay__block_child_narrower(l, f)) && l->floats.beside.found && l->floats.beside.narrow) {
    /* Between floats, where its margins under them do not say. */
    const GLAY_Unit ms = l->floats.beside.offset, extent = glay_fragment_size_in(f, &l->flow).inline_size;
    l->child_used_start = glay__block_used_start_margin(l->child_ms, ms);
    l->child_used_end = glay__block_end_margin(GLAY_ALIGN_NORMAL, l->content_inline, l->child_ms, l->child_me, extent, ms, &l->clamped);
    l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
        &l->clamped);
  }
  {
    const GLAY_LogicalOffset there = {l->child_inline_offset, l->floats.ask.at};
    r = glay__block_wrap_child_there(l, res, there, &place, error);
  }
  if (r == GLAY_OK && place) {
    r = glay__line_grid_box(l, res, &place, error);
  }
  if (r != GLAY_OK || !place) {
    glay_exclusions_unref(l->floats.space);
    l->floats.space = around;
    return r;
  }
  glay_exclusions_unref(around);
  glay__line_grid_placed(l, res);
  if (l->brk.on && !suppressed && ((r = glay__block_break_child(step, l, res, &place, error)) != GLAY_OK || !place)) {
    return r;
  }
  before = l->strut; /* (none, where the child has clearance) */
  glay__block_absorb(l, glay_layout_result_deps(res));
  if (grid && (r = glay__table_wrap_keep(l, glay_layout_result_deps(res), error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  /* Its line boxes, unless it begins a formatting context of its own or follows the clamp point. */
  if (o->has_line_room && !suppressed) {
    line_room_take(l, o->line_room);
  }
  if (l->clamp.active && !l->clamp_found &&
      (glay_unit_cmp(l->child_margin_start, glay_unit_zero()) < 0 || glay_unit_cmp(l->child_margin_end, glay_unit_zero()) < 0 ||
          (counted && o->clamp.negative_margins))) {
    l->clamp_negative = true;
  }
  if (glay__block_child_trimmed(l)) {
    /* CSS Box 4, 4.1: margin-trim discards "The block-start margin of a block-level first child, when trimming at the
       block-start edge" and "Any margin collapsed with these margins": its descendants' that collapse with it, and,
       until something that does not collapse through is placed, every later margin collapsing with them. This box's
       own margin is not trimmed. At the block end, the margins after the last content, once it is known to be that. */
    trimmed = true;
  }
  else {
    glay_margin_strut_append(&before, l->child_margin_start);
    before = strut_join(before, &o->start_margin_strut);
  }
  if (l->leading) {
    /* The margins so far collapse with this box's own block-start margin: they are outside it, and the
       child's border box starts at this box's (§8.3.1: "the top border edge of the box is defined to be the
       same as the parent's"). */
    at.block_offset = content_start;
  }
  else if (l->floats.ask.cleared) {
    at.block_offset = l->floats.ask.at;
  }
  else if (o->collapsed_through && glay__block_break_resumes(l)) {
    at.block_offset = glay_unit_add(content_start, l->pos, &l->clamped); /* its start margins are behind it */
  }
  else {
    at.block_offset = glay_unit_add(glay_unit_add(content_start, l->pos, &l->clamped), glay_margin_strut_sum(&before),
        &l->clamped);
  }
  at.inline_offset = l->child_inline_offset;
  if (l->data->wrapper) {
    /* "The table-root box (not the table-wrapper box) is used when doing baseline vertical alignment." */
    if (grid) {
      glay__table_wrap_narrow(l, glay_fragment_size_in(f, &l->flow).inline_size);
      l->baselines = glay_fragment_baselines(f);
      l->baselines.first = glay_unit_add(l->baselines.first, at.block_offset, &l->clamped);
      l->baselines.last = glay_unit_add(l->baselines.last, at.block_offset, &l->clamped);
    }
  }
  else if (!l->child_orthogonal && glay_fragment_flow(f)->writing_mode == l->flow.writing_mode) {
    /* CSS Align 3, 9.1: a block container's first baseline is its first in-flow child's that has one, its last the
       last such child's. An orthogonal child has none in this axis, and one whose block axis runs the other way
       (vertical-lr in vertical-rl) gives none here either. A scroll container's lines are clipped: its
       baselines are clamped into its border box. The legacy rule of #baseline-export, that one that is a block container
       has its block-end margin edge for its last, is an inline-block's of `baseline-source: auto` alone, as both pinned
       browsers have it: for every other use its last is that of its content, and it has none without a line. */
    GLAY_Baselines cb = glay_fragment_baselines(f);
    GLAY_BaselineSource cs = glay__fragment_baseline_source(f), * to = &l->baseline_source;
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
    const bool flex = glay__box_flex_container(glay_fragment_box(f));
    if (sc && sc->scroll_container && !fieldset_box(glay_fragment_box(f))) {
      GLAY_Unit size = glay_fragment_size_in(f, &l->flow).block_size;
      cb.first = glay_unit_min_of(glay_unit_max_of(cb.first, glay_unit_zero()), size);
      cb.last = glay_unit_min_of(glay_unit_max_of(cb.last, glay_unit_zero()), size);
      cs.auto_set = GLAY_BASELINE_AUTO_APART;
      cs.auto_at = glay_unit_add(size, l->child_margin_end, &l->clamped);
      cs.auto_last = NULL;
    }
    if (glay__table_wrapper(l->child)) {
      cs.auto_set = GLAY_BASELINE_AUTO_NONE;
    }
    else if (flex && cb.has_first) {
      cs.auto_set = GLAY_BASELINE_AUTO_APART;
      cs.auto_at = cb.first;
      cs.auto_last = cs.first;
    }
    if (cb.has_first && !l->baselines.has_first) {
      l->baselines.has_first = true;
      l->baselines.first = glay_unit_add(at.block_offset, cb.first, &l->clamped);
      to->first = cs.first;
    }
    if (cs.auto_set == GLAY_BASELINE_AUTO_APART) {
      to->auto_set = GLAY_BASELINE_AUTO_APART;
      to->auto_at = glay_unit_add(at.block_offset, cs.auto_at, &l->clamped);
      to->auto_last = cs.auto_last;
    }
    else if (cb.has_last && cs.auto_set == GLAY_BASELINE_AUTO_LAST) {
      to->auto_set = GLAY_BASELINE_AUTO_LAST;
    }
    else if (cb.has_last && to->auto_set == GLAY_BASELINE_AUTO_LAST) {
      /* A table's: the one before it is kept, if there is one. */
      to->auto_set = l->baselines.has_last ? GLAY_BASELINE_AUTO_APART : GLAY_BASELINE_AUTO_NONE;
      to->auto_at = l->baselines.last;
      to->auto_last = to->last;
    }
    if (cb.has_last) {
      l->baselines.has_last = true;
      l->baselines.last = glay_unit_add(at.block_offset, cb.last, &l->clamped);
      to->last = cs.last;
    }
  }
  if (o->collapsed_through) {
    /* The child's own margins collapse together, and with everything adjoining them: it is placed as if it
       had a bottom border, and the strut carries on past it (§8.3.1). */
    if (l->floats.ask.cleared) {
      /* Its clearance is above its own block-start margin, which collapses with its end margin and with the margins after
         it, but not with this box's end margin (§8.3.1). */
      l->pos = glay_unit_sub(glay_unit_sub(at.block_offset, content_start, &l->clamped), glay_margin_strut_sum(&before), &l->clamped);
      l->floats.end_held = true;
    }
    l->strut = before;
    if (!trimmed) {
      glay_margin_strut_append(&l->strut, l->child_margin_end);
    }
  }
  else {
    GLAY_Unit start = glay_unit_sub(at.block_offset, content_start, &l->clamped);
    if (l->leading) {
      l->leading_strut = before;
      l->leading = false;
    }
    l->placed = true;
    l->floats.end_held = false;
    l->pos = glay_unit_add(start, glay_fragment_size_in(f, &l->flow).block_size, &l->clamped);
    l->strut = o->end_margin_strut;
    glay_margin_strut_append(&l->strut, l->child_margin_end);
    if (glay__box_roots(glay_step_box(step))) {
      l->pos = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
      memset(&l->strut, 0, sizeof l->strut);
    }
  }
  if (!o->collapsed_through) {
    l->trail_empty = SIZE_MAX;
    l->floats.tail = NULL;
  }
  else if (l->trail_empty == SIZE_MAX) {
    l->trail_empty = glay__fragment_builder_child_count(l->builder);
    l->trail_reach = l->inflow_block_end;
    l->trail_margin = l->child_margin_end;
  }
  else {
    l->trail_margin = glay_unit_max_of(l->trail_margin, l->child_margin_end);
  }
  if (glay_box_anonymous(l->child)) {
    /* An anonymous block box is no content of its own: its line boxes are this box's in-flow content (but those after a
       clamp point). */
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      GLAY_LogicalOffset lo = glay_fragment_child_offset(f, i);
      if (glay_fragment_child_suppressed(f, i)) {
        continue;
      }
      lo.inline_offset = glay_unit_add(lo.inline_offset, at.inline_offset, &l->clamped);
      lo.block_offset = glay_unit_add(lo.block_offset, at.block_offset, &l->clamped);
      inflow_line(l, glay_fragment_child(f, i), lo);
    }
  }
  else {
    /* An in-flow child's margin box, its margins as specified (CSS Overflow 3, 2.2). */
    GLAY_LogicalSize fs = glay_fragment_size_in(f, &l->flow);
    GLAY_Unit end = glay_unit_add(glay_unit_add(at.block_offset, fs.block_size, &l->clamped), l->child_margin_end, &l->clamped);
    if (!trimmed && !l->trim_end) {
      /* Its end margin collapses with those adjoining it (§8.3.1), those of its own last content and, where it collapses
         through, those before it: the content's end is where they put it together (both pinned browsers). */
      end = glay_unit_add(glay_unit_add(content_start, l->pos, &l->clamped), glay_margin_strut_sum(&l->strut), &l->clamped);
    }
    glay__block_inflow_reach(l,
        glay_unit_add(glay_unit_add(at.inline_offset, fs.inline_size, &l->clamped), l->child_margin_inline_end, &l->clamped), end);
  }
  {
    /* `position: relative` moves the fragment from where the flow put it (`at`, which the margins, baselines and in-flow
       reach above are of): the box's own insets, and those of the inline boxes it breaks. */
    GLAY_LogicalOffset moved = at;
    if (!glay_box_anonymous(l->child) && !grid) {
      GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
      const GLAY_Box * split = l->column_flow ? NULL : glay__box_split_in(l->child); /* (what spans the columns is out of it: both browsers) */
      if (split && !l->split_pass) {
        l->split_pass = glay__box_new_pass(split);
      }
      if ((r = glay__relative_offset(l->data->props, glay__block_style_of(l->child), &basis, &moved, &l->clamped, error)) != GLAY_OK ||
          (split &&
              (r = glay__relative_chain(l->data->props, l->data->inl, split, l->box, &basis, l->split_pass, &moved,
                  &l->clamped, error)) != GLAY_OK)) {
        return r;
      }
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_child_shift(l->builder, glay__fragment_builder_child_count(l->builder) - 1, glay_unit_sub(moved.block_offset, at.block_offset, &l->clamped));
    if ((r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, trimmed, o->collapsed_through, error)) != GLAY_OK ||
        (r = mark_split_sticky(l, glay__fragment_builder_child_count(l->builder) - 1, error)) != GLAY_OK ||
        (!glay_box_anonymous(l->child) && !grid &&
            (r = glay__mark_sticky(l->data->props, l->allocator, glay__block_style_of(l->child), &l->flow, l->content_inline, false, l->builder,
                 glay__fragment_builder_child_count(l->builder) - 1, NULL, &l->clamped, error)) != GLAY_OK)) {
      return r;
    }
  }
  if ((r = glay__block_oof_from_child(l, res, error)) != GLAY_OK || (r = glay__block_excl_note(l, l->child, NULL, res, error)) != GLAY_OK) {
    return r;
  }
  if (glay_unit_cmp(glay__block_break_shown(l), glay_unit_zero()) > 0) {
    glay__fragment_builder_set_child_again(l->builder, glay__fragment_builder_child_count(l->builder) - 1);
    glay__fragment_builder_set_child_sliced(l->builder, glay__fragment_builder_child_count(l->builder) - 1);
  }
  if (suppressed) {
    return glay_fragment_builder_suppress_child(l->builder, glay__fragment_builder_child_count(l->builder) - 1, error);
  }
  if (counted) {
    /* What the child did with the clamp: its lines and opportunities counted, or the clamp point inside it. */
    l->clamp_passed += o->clamp.passed;
    if (o->clamp.found) {
      l->clamp_found = true;
      l->clamp_from = glay__fragment_builder_child_count(l->builder);
      l->clamp_shrink = glay_unit_max_of(glay_unit_sub(o->clamp.reach, glay_fragment_size_in(f, &l->flow).block_size, &l->clamped),
          glay_unit_zero());
      glay__block_clamp_snap(l);
    }
    else {
      l->clamp.lines = o->clamp.lines;
      l->clamp.skip = o->clamp.skip;
    }
  }
  l->clamp_any = true;
  return GLAY_OK;
}
