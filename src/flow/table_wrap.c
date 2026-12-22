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
 * The table wrapper box: the captions and the grid in it, and the table's parts that are positioned (table_internal.h).
 *
 * The grid is as wide as the wrapper, which has no padding or border: those of the table are the grid's. The parent finds
 * that width (flow_internal.h, glay__table_inline_size()), so a wrapper is laid out in the parents that do, and refused
 * by name in the others. Captions are not laid out yet.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "inline_internal.h"
#include "table_internal.h"

/* Whether the box's parent places it by the size of a table: a block container does, of its in-flow block-level children. */
static bool placed(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  const GLAY_Mode * m = parent ? glay_box_mode(parent) : NULL;
  return m && m->step == glay__block_step && !((const GLAY_BlockModeData *)m->ctx)->flex &&
      !((const GLAY_BlockModeData *)m->ctx)->grid && !glay__box_floats(box) && !glay__inline_atomic(data->inl, box);
}

static GLAY_Result answer(const GLAY_BlockModeData * data, GLAY_ModeStep * step, const GLAY_LayoutResult * grid, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(grid);
  GLAY_Fragment * inner = (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(grid));
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(box));
  const GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
  GLAY_LayoutOutputs outputs = *o;
  GLAY_LayoutRefusal * refusals = NULL;
  size_t count = 0, capacity = 0;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_OofList oof = {NULL, 0, 0};
  GLAY_FragmentBuilder * builder = NULL;
  GLAY_Fragment * fragment = NULL;
  GLAY_LayoutResult * out = NULL;
  const GLAY_LogicalSize size = glay_fragment_size_in(inner, &flow);
  bool clamped = glay_fragment_clamped(inner), absolute = false, fixed = false;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < o->refusal_count; i++) {
    r = glay__block_refusal_keep(a, &refusals, &count, &capacity, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step,
        error);
  }
  for (const GLAY_Box * k = glay_box_next_sibling(glay_box_first_child(box)); r == GLAY_OK && k; k = glay_box_next_sibling(k)) {
    r = glay__block_refusal_keep(a, &refusals, &count, &capacity, k, "layout of the caption of a table", "7.T5", error);
  }
  if (r == GLAY_OK && o->out_of_flow_count) {
    glay__oof_contains(data->props, box, false, &absolute, &fixed);
    if (absolute || fixed) {
      r = glay__block_refusal_keep(a, &refusals, &count, &capacity, box, "a table that contains positioned boxes", "7.T5", error);
    }
  }
  if (r == GLAY_OK && glay__box_abspos(box)) {
    r = glay__block_refusal_keep(a, &refusals, &count, &capacity, box, "layout of an absolutely positioned table", "7.T5", error);
  }
  else if (r == GLAY_OK && !placed(data, box)) {
    r = glay__block_refusal_keep(a, &refusals, &count, &capacity, box, "layout of a table that is not a block in flow", "7.T6",
        error);
  }
  if (r == GLAY_OK && data->quirks) {
    r = glay__block_refusal_keep(a, &refusals, &count, &capacity, box, "a table in quirks mode", "7.T6", error);
  }
  if (r == GLAY_OK && (r = glay_fragment_builder_create(a, box, &flow, &builder, error)) == GLAY_OK &&
      (r = glay__oof_take(a, &oof, grid, &flow, 0, &clamped, error)) == GLAY_OK &&
      (r = glay_fragment_builder_set_size(builder, size, error)) == GLAY_OK &&
      (r = glay_fragment_builder_add_child(builder, inner, at, error)) == GLAY_OK &&
      (r = glay__table_set_transforms(data->props, box, &flow, size, builder, &clamped, error)) == GLAY_OK &&
      (r = glay__oof_outputs(a, &oof, builder, &escaped, &outputs.out_of_flow_count, &clamped, error)) == GLAY_OK) {
    /* "The table-root box (not the table-wrapper box) is used when doing baseline vertical alignment." */
    glay_fragment_builder_set_baselines(builder, glay_fragment_baselines(inner));
    glay_fragment_builder_set_clamped(builder, clamped);
    r = glay_fragment_builder_finish(builder, &fragment, error);
    builder = NULL;
  }
  if (r == GLAY_OK) {
    outputs.out_of_flow = escaped;
    outputs.refusals = refusals;
    outputs.refusal_count = count;
    /* It read what the grid read, of the same space. */
    r = glay_layout_result_create(a, fragment, &outputs, glay_layout_result_deps(grid), glay_step_space(step), &out, error);
    glay_fragment_unref(fragment);
  }
  if (builder) {
    glay_fragment_builder_discard(builder);
  }
  glay__oof_free(a, &oof);
  if (escaped) {
    a->free_fn(a->ctx, escaped);
  }
  if (refusals) {
    a->free_fn(a->ctx, refusals);
  }
  if (r == GLAY_OK) {
    glay_step_answer_layout(step, out);
  }
  return r;
}

GLAY_Result glay__table_wrap_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Box * grid = glay_box_first_child(glay_step_box(step));
  const bool measuring = glay_step_op(step) == GLAY_OP_MEASURE;
  uint32_t * state = glay_step_state(step);
  if (*state == 0) {
    *state = 1;
    if (measuring) {
      glay_step_measure(step, grid, glay_step_space(step));
    }
    else if (glay_step_op(step) == GLAY_OP_LAYOUT) {
      glay_step_layout(step, grid, glay_step_space(step));
    }
    else {
      return glay__monolith_resume(step, error);
    }
    return GLAY_OK;
  }
  if (measuring) {
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      glay__error_set(error, GLAY_ERR_INTERNAL, "A table answered a measure with no sizes", NULL);
      return GLAY_ERR_INTERNAL;
    }
    glay_step_answer_measure(step, glay_measure_result_ref((GLAY_MeasureResult *)glay__mutable(res)));
    return GLAY_OK;
  }
  if (!glay_step_child_layout(step)) {
    glay__error_set(error, GLAY_ERR_INTERNAL, "A table answered with no layout", NULL);
    return GLAY_ERR_INTERNAL;
  }
  return answer((const GLAY_BlockModeData *)mode->ctx, step, glay_step_child_layout(step), error);
}
