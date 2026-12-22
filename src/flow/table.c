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
 * The table grid box and its parts: their modes (table_internal.h).
 *
 * The grid measures its cells, finds its columns from them (table_columns.c) and lays each cell out as wide as the columns
 * it spans. The rows are not built yet: the cells of a row are put beside each other and the rows below one another, each
 * as tall as its tallest cell, which the layout says it has not laid out.
 */

#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "table_internal.h"

#include <string.h>

/* What a step waits for (glay_step_state()). */
enum { BEGIN, CELL_MEASURED, CELL_TRIED, CELL_LAID_OUT };

typedef struct GridLocal {
  const GLAY_Allocator * allocator;
  GLAY_TableColumns columns;
  GLAY_Edges padding, border;
  GLAY_Unit edges;                    /* the two of them in the inline axis */
  bool orthogonal;                    /* to the space it is given */
  GLAY_Scrollport scrollport;         /* in its own flow */
  bool reads_environment, reads_scrollport, clamped;
  size_t measured;                    /* how many cells are to be measured, */
  bool only_across;                   /* and of those the ones across the table alone */
  size_t cell;                        /* the one being measured or laid out */
  GLAY_Unit * lengths;                /* of each cell across the table's inline axis, its own inline size; 0 for the others.
                                         Made with the first */
  GLAY_ConstraintSpace child_space;   /* alive until the child's answer comes back */
  GLAY_FragmentBuilder * builder;
  GLAY_Unit content, position, row;   /* the content box's inline size, and where the row begins and how tall it is */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  GLAY_OofList oof;
} GridLocal;

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message) {
  glay__error_set(error, result, message, NULL);
  return result;
}

static GLAY_Result refuse(GridLocal * l, const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  return glay__block_refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

static void grid_free(const GLAY_Allocator * a, GridLocal * l) {
  if (!l) {
    return;
  }
  glay__table_columns_free(a, &l->columns);
  glay__oof_free(a, &l->oof);
  if (l->builder) {
    glay_fragment_builder_discard(l->builder);
  }
  if (l->refusals) {
    a->free_fn(a->ctx, l->refusals);
  }
  if (l->lengths) {
    a->free_fn(a->ctx, l->lengths);
  }
  a->free_fn(a->ctx, l);
}

static void grid_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    grid_free(((GridLocal *)local)->allocator, (GridLocal *)local);
  }
}

static GLAY_Result grid_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Unit basis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : glay_unit_zero();
  GLAY_Result r = glay__table_columns_read(l->allocator, props, box, glay_step_limits(step), &l->columns, &l->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  const GMARK_CSS_Flow * flow = &l->columns.flow;
  if (!glay_box_anonymous(box) && (r = glay__read_padding_border(props, glay__block_style_of(box), flow, basis, &l->padding,
                                       &l->border, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  l->edges = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  l->orthogonal = gmark_css_flow_axis(flow, true) != gmark_css_flow_axis(&space->flow, true);
  l->scrollport = space->scrollport;
  if (l->orthogonal) {
    l->scrollport.inline_size = space->scrollport.block_size;
    l->scrollport.block_size = space->scrollport.inline_size;
  }
  l->measured = glay__table_columns_measured(&l->columns);
  if (glay_step_op(step) == GLAY_OP_LAYOUT && l->columns.fixed) {
    /* No width of fixed mode is read off a cell, but one across the table has an inline size to be found. */
    l->measured = l->columns.grid.cells;
    l->only_across = true;
  }
  return GLAY_OK;
}

static void absorb(GridLocal * l, const GLAY_Dependencies * deps) {
  l->reads_environment = l->reads_environment || glay_deps_has(deps, GLAY_FIELD_ENVIRONMENT);
  l->reads_scrollport = l->reads_scrollport || glay_deps_has(deps, GLAY_FIELD_SCROLLPORT);
}

static bool across(const GridLocal * l, const GLAY_Box * cell) {
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(cell));
  return gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(&l->columns.flow, true);
}

/* The room a cell's inline size fits into where it lies across the table's: no row has a height yet, so it is the
   scrollport's or the initial containing block's (CSS Writing Modes 4, 7.3.1). */
static GLAY_Result across_room(GridLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "An orthogonal cell's automatic inline size needs the environment's viewport");
  }
  l->reads_environment = l->reads_scrollport = true;
  *out = gmark_css_flow_axis(&l->columns.flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? env->viewport_width : env->viewport_height;
  if (l->scrollport.block_size.kind == GLAY_SIZE_DEFINITE) {
    *out = glay_unit_min_of(*out, l->scrollport.block_size.value);
  }
  return GLAY_OK;
}

static void ask_measure(GLAY_ModeStep * step, GridLocal * l) {
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  glay__measure_space(&l->columns.flow, &indefinite, &indefinite, &indefinite, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  *glay_step_state(step) = CELL_MEASURED;
  glay_step_measure(step, l->columns.boxes.cells[l->cell], &l->child_space);
}

/* A cell across the table's inline axis: its own inline size, from its min-content and max-content sizes `sizes` (NULL: not
   known), then a layout at that, whose block size is what the cell asks of its columns. */
static GLAY_Result try_across(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const GLAY_Intrinsic * sizes,
    GLAY_Error * error) {
  const GLAY_Box * cell = l->columns.boxes.cells[l->cell];
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(cell));
  GLAY_Unit room, length;
  bool needs = false;
  GLAY_Result r;
  if (!l->lengths && !(l->lengths = (GLAY_Unit *)a->calloc_fn(a->ctx, l->columns.boxes.cell_count, sizeof *l->lengths))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the cells of a table");
  }
  if ((r = across_room(l, glay_step_space(step), &room, error)) != GLAY_OK ||
      (r = glay__fit_inline_size(props, NULL, glay__block_style_of(cell), &flow, &indefinite, &indefinite, &indefinite, &indefinite,
           0, NULL, NULL, room, sizes, false, &length, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l);
    return GLAY_OK;
  }
  l->lengths[l->cell] = length;
  glay__measure_space(&l->columns.flow, &indefinite, &indefinite, &indefinite, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
  l->child_space.fixed_block.value = length;
  *glay_step_state(step) = CELL_TRIED;
  glay_step_layout(step, cell, &l->child_space);
  return GLAY_OK;
}

/* Ask for what is not known yet of the cells from `cell` on; `*asked` false once there is nothing. */
static GLAY_Result measure_next(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, bool * asked,
    GLAY_Error * error) {
  while (l->only_across && l->cell < l->measured && !across(l, l->columns.boxes.cells[l->cell])) {
    l->cell++;
  }
  *asked = l->cell < l->measured;
  if (!*asked) {
    return GLAY_OK;
  }
  if (across(l, l->columns.boxes.cells[l->cell])) {
    return try_across(props, step, l, NULL, error);
  }
  ask_measure(step, l);
  return GLAY_OK;
}

/* What the cell being measured holds, from its border box. */
static void cell_contents(GridLocal * l, GLAY_Unit min, GLAY_Unit max) {
  GLAY_TableCellWidth * c = &l->columns.cells[l->cell++];
  c->min_content = glay_unit_max_of(glay_unit_sub(min, c->offsets, &l->clamped), glay_unit_zero());
  c->max_content = glay_unit_max_of(glay_unit_sub(max, c->offsets, &l->clamped), c->min_content);
}

static GLAY_Result answer_measure(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_TableIntrinsic own;
  GLAY_Dependencies deps;
  GLAY_MeasureResult * out = NULL;
  GLAY_Result r = glay__table_columns_intrinsic(l->allocator, &l->columns, l->edges, &own, error);
  if (r != GLAY_OK) {
    return r;
  }
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (!glay_box_anonymous(box) && glay__inline_padding_needs_basis(props, glay__block_style_of(box), &l->columns.flow)) {
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  }
  if (l->reads_environment) {
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  if (l->reads_scrollport) {
    glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  }
  if ((r = glay_measure_result_create(l->allocator, own.sizes.min_content, own.sizes.max_content, l->clamped, &deps, space, &out,
           error)) != GLAY_OK) {
    return r;
  }
  glay__measure_result_set_table_automatic(out, own.automatic);
  glay_step_answer_measure(step, out);
  return GLAY_OK;
}

static bool collapsed(const GLAY_FlowProps * props, const GLAY_Box * box) {
  return !glay_box_anonymous(box) &&
         glay__is_keyword(gmark_css_computed_root(glay__block_style_of(box), props->visibility), "collapse");
}

static GLAY_Result refuse_collapsed(const GLAY_FlowProps * props, GridLocal * l, const GLAY_Box * const * boxes, size_t count,
    GLAY_Error * error) {
  for (size_t i = 0; i < count; i++) {
    /* (a column's group, where it has one, for the first of its columns) */
    const GLAY_Box * group = boxes[i] ? glay_box_parent(boxes[i]) : NULL;
    const bool in = group && glay__box_table(group)->part == GLAY_TABLE_BOX_COLUMN_GROUP;
    const GLAY_Box * at = boxes[i] && collapsed(props, boxes[i]) ? boxes[i] : in && collapsed(props, group) ? group : NULL;
    if (at) {
      return refuse(l, at, "visibility: collapse of a row or a column", "7.T5", error);
    }
  }
  return GLAY_OK;
}

/* The columns are known: place them. */
static GLAY_Result layout_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Size * given = l->orthogonal ? &space->fixed_block : &space->fixed_inline;
  const GLAY_TableBoxes * b = &l->columns.boxes;
  GLAY_Result r;
  if (given->kind != GLAY_SIZE_DEFINITE) {
    return fail(error, GLAY_ERR_INTERNAL, "A table was laid out without its used inline size");
  }
  l->content = glay_unit_max_of(glay_unit_sub(given->value, l->edges, &l->clamped), glay_unit_zero());
  if ((r = glay__table_columns_place(l->allocator, &l->columns, l->content,
           glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), error)) != GLAY_OK ||
      (r = refuse_collapsed(props, l, b->columns, b->column_count, error)) != GLAY_OK ||
      (r = refuse_collapsed(props, l, b->rows, b->row_count, error)) != GLAY_OK ||
      (r = refuse_collapsed(props, l, b->groups, b->group_count, error)) != GLAY_OK ||
      (b->row_count && (r = refuse(l, glay_step_box(step), "the rows of a table", "7.T3", error)) != GLAY_OK)) {
    return r;
  }
  l->position = glay_unit_add(glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped),
      l->columns.grid.columns ? l->columns.row_spacing : glay_unit_zero(), &l->clamped);
  l->cell = 0;
  return glay_fragment_builder_create(l->allocator, glay_step_box(step), &l->columns.flow, &l->builder, error);
}

static uint32_t row_of(const GridLocal * l, size_t cell) {
  return l->columns.grid.areas[cell].row;
}

static void ask_layout(GLAY_ModeStep * step, GridLocal * l) {
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GLAY_TableArea * at = &l->columns.grid.areas[l->cell];
  const GLAY_Unit spacing = l->columns.spacing;
  GLAY_Unit start, width;
  glay__table_extent(l->columns.tracks, at->column, at->columns, spacing, &start, &width);
  /* A percentage of a cell's padding is of the row: what the spacing at the two edges leaves of the table (both browsers). */
  const GLAY_Unit row = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(l->content, spacing, &l->clamped), spacing, &l->clamped), glay_unit_zero());
  glay__child_space(&l->columns.flow, row, &indefinite, &indefinite, width, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  if (l->lengths && across(l, l->columns.boxes.cells[l->cell])) {
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = l->lengths[l->cell];
  }
  *glay_step_state(step) = CELL_LAID_OUT;
  glay_step_layout(step, l->columns.boxes.cells[l->cell], &l->child_space);
}

static GLAY_Result place_cell(GridLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_TableArea * at = &l->columns.grid.areas[l->cell];
  GLAY_Fragment * f = (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res));
  GLAY_LogicalOffset offset;
  GLAY_Unit width;
  GLAY_Result r = GLAY_OK;
  absorb(l, glay_layout_result_deps(res));
  l->clamped = l->clamped || glay_fragment_clamped(f);
  for (size_t i = 0; r == GLAY_OK && i < o->refusal_count; i++) {
    r = refuse(l, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error);
  }
  if (r != GLAY_OK || (r = glay__oof_take(l->allocator, &l->oof, res, &l->columns.flow, glay__fragment_builder_child_count(l->builder),
                           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &offset.inline_offset, &width);
  offset.block_offset = l->position;
  l->row = glay_unit_max_of(l->row, glay_fragment_size_in(f, &l->columns.flow).block_size);
  if ((r = glay_fragment_builder_add_child(l->builder, f, offset, error)) != GLAY_OK) {
    return r;
  }
  l->cell++;
  if (l->cell == l->columns.grid.cells || row_of(l, l->cell) != row_of(l, l->cell - 1)) {
    l->position = glay_unit_add(glay_unit_add(l->position, l->row, &l->clamped), l->columns.row_spacing, &l->clamped);
    l->row = glay_unit_zero();
  }
  return GLAY_OK;
}

static GLAY_Result answer_layout(GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Allocator * a = l->allocator;
  GLAY_LogicalSize size;
  GLAY_LayoutOutputs outputs;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_Fragment * fragment = NULL;
  GLAY_LayoutResult * out = NULL;
  GLAY_Dependencies deps;
  GLAY_Unit padding[4];
  GLAY_Result r;
  size.inline_size = glay_unit_add(l->content, l->edges, &l->clamped);
  size.block_size = glay_unit_add(l->position, glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
  memset(&outputs, 0, sizeof outputs);
  glay__physical_edges(&l->columns.flow, l->padding.inline_start, l->padding.inline_end, l->padding.block_start,
      l->padding.block_end, padding);
  glay__fragment_builder_set_padding(l->builder, padding);
  if ((r = glay_fragment_builder_set_size(l->builder, size, error)) != GLAY_OK ||
      (r = glay__oof_outputs(a, &l->oof, l->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay_fragment_builder_set_clamped(l->builder, l->clamped);
  r = glay_fragment_builder_finish(l->builder, &fragment, error);
  l->builder = NULL;
  if (r == GLAY_OK) {
    outputs.out_of_flow = escaped;
    outputs.refusals = l->refusals;
    outputs.refusal_count = l->refusal_count;
    glay_deps_init(&deps);
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, space->fixed_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
    if (l->reads_environment) {
      glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
    }
    if (l->reads_scrollport) {
      glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
    }
    r = glay_layout_result_create(a, fragment, &outputs, &deps, space, &out, error);
    glay_fragment_unref(fragment);
  }
  if (escaped) {
    a->free_fn(a->ctx, escaped);
  }
  if (r == GLAY_OK) {
    glay_step_answer_layout(step, out);
  }
  return r;
}

static GLAY_Result grid_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_FlowProps * props = ((const GLAY_BlockModeData *)mode->ctx)->props;
  void ** local = glay_step_local(step);
  GridLocal * l = (GridLocal *)*local;
  const GLAY_Allocator * a = glay_step_allocator(step);
  const bool measuring = glay_step_op(step) == GLAY_OP_MEASURE;
  bool asked = false;
  GLAY_Result r = GLAY_OK;
  if (!measuring && glay_step_op(step) != GLAY_OP_LAYOUT) {
    return glay__monolith_resume(step, error);
  }
  switch (*glay_step_state(step)) {
  case BEGIN:
    if (!(l = (GridLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
    }
    l->allocator = a;
    *local = l;
    r = grid_begin(props, step, l, error);
    break;
  case CELL_MEASURED: {
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered a measure with no sizes");
    }
    absorb(l, glay_measure_result_deps(res));
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    if (across(l, l->columns.boxes.cells[l->cell])) {
      const GLAY_Intrinsic sizes = {glay_measure_result_min_content(res), glay_measure_result_max_content(res)};
      return try_across(props, step, l, &sizes, error);
    }
    cell_contents(l, glay_measure_result_min_content(res), glay_measure_result_max_content(res));
    break;
  }
  case CELL_TRIED: {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
    }
    absorb(l, glay_layout_result_deps(res));
    const GLAY_Unit width = glay_fragment_size_in(glay_layout_result_fragment(res), &l->columns.flow).inline_size;
    cell_contents(l, width, width);
    break;
  }
  default: {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
    }
    r = place_cell(l, res, error);
    break;
  }
  }
  if (r != GLAY_OK) {
    return r;
  }
  if (!l->builder) {
    if ((r = measure_next(props, step, l, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
    if (measuring) {
      r = answer_measure(props, step, l, error);
    }
    else {
      r = layout_begin(props, step, l, error);
    }
  }
  if (r == GLAY_OK && !measuring) {
    if (l->cell < l->columns.grid.cells) {
      ask_layout(step, l);
      return GLAY_OK;
    }
    r = answer_layout(step, l, error);
  }
  if (r == GLAY_OK) {
    *local = NULL;
    grid_free(a, l);
  }
  return r;
}

static GLAY_Result part_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return glay__unbuilt(error, "layout of a part of a table", "7.T3");
}

void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->wrapper = (GLAY_Mode){.name = "table wrapper", .step = glay__table_wrap_step, .ctx = &modes->data};
  modes->grid = (GLAY_Mode){.name = "table", .step = grid_step, .release = grid_release, .ctx = &modes->data};
  modes->cell = (GLAY_Mode){.name = "table cell", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->data};
  modes->caption = modes->cell;
  modes->caption.name = "table caption";
  modes->anonymous_data = *base;
  modes->anonymous_data.anonymous = true;
  modes->anonymous_cell = modes->cell;
  modes->anonymous_cell.name = "anonymous table cell";
  modes->anonymous_cell.ctx = &modes->anonymous_data;
  modes->part = (GLAY_Mode){.name = "part of a table", .step = part_step, .ctx = &modes->data};
}
