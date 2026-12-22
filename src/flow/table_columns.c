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
 * The columns of a table as its boxes give them (table_internal.h): it reads the sizing properties of the cells, columns
 * and column groups and hands them to the arithmetic of table_grid.h and table_width.h. No layout runs here; table.c
 * measures the cells.
 *
 * What a cell's or a column's `width` may be, where the browsers agree and the text is not of one mind with them:
 *
 * - a length, a calculated one too;
 * - a percentage, and a calculation that comes to one: `calc(20% + 0px)` is `20%`;
 * - anything else is `auto`: a calculation of a percentage and a length, and the intrinsic keywords. The text has a
 *   keyword constrain the column, and neither browser does;
 * - but in auto mode `min-content`, of a cell's `width` or `max-width`, makes its max-content width its min-content one, as in the
 *   text and Firefox; Chromium has it `auto`.
 *
 * The `height` of cells, rows and row groups is read the same way, and both browsers have the calculation of a percentage
 * and a length `auto` there too.
 *
 * A column with a `min-width` of its own takes neither the `min-width` nor the percentage of its group, and one of
 * `width: 0%` takes its group's width, in auto mode.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/length.h>

#include "../core/box_internal.h"
#include "table_internal.h"

#include <string.h>

/* The max-content width, in pixels, of a table that takes any width it is given: Chromium's number. */
#define AS_WIDE_AS_LIKED 1000000

static const GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(box);
}

static GLAY_Unit larger(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_max_of(a, b);
}

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory for the columns of a table", NULL);
  return GLAY_ERR_OOM;
}

/* Whether the calculation `v`, which has a percentage in it, is that percentage alone: in proportion to what it is of. */
static GLAY_Result calculated_percentage(const GLAY_SizeValue * sv, bool * is, GLAY_TablePercent * out, GLAY_Error * error) {
  static const int32_t px[2] = {1 << 10, 1 << 24};
  GLAY_Unit at[3];
  *is = false;
  for (int i = 0; i < 3; i++) {
    const GLAY_Unit basis = i < 2 ? glay_unit_from_px_int(px[i], NULL) : glay_unit_zero();
    GLAY_LengthKind kind;
    const GLAY_Result r = glay_length_resolve(sv->value, &basis, sv->zoom, &at[i], &kind, NULL, error);
    if (r != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
      return r;
    }
  }
  const double small = glay_unit_to_px(at[0]) / px[0], large = glay_unit_to_px(at[1]) / px[1];
  /* The small one is rounded to a layout unit, 1/64 px in 1024. A percentage of 200 and more saturates in the large one, and
     no column gets more than 100. */
  *is = glay_unit_cmp(at[2], glay_unit_zero()) == 0 && (large >= 1.9 ? small >= 1.9 : small - large < 2e-5 && large - small < 2e-5);
  /* `large` is off by up to 2^-31. Rounded so that a `calc(30% + 0px)` and a `30%` are the same: a span shares out what its
     percentage is more than its columns'. */
  *out = glay__table_percent((double)(uint64_t)((large > 0 ? large : 0) * 1e8 + .5) / 1e6);
  return GLAY_OK;
}

typedef GLAY_TableHeight Value; /* `auto` for `none` and for what the file's head says counts as it */

GLAY_Result glay__table_read_value(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property, GLAY_TableHeight * out,
    bool * clamped, GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_LengthKind kind;
  GLAY_Result r = glay__read_size(style, property, &sv, error);
  memset(out, 0, sizeof *out);
  if (r != GLAY_OK || sv.kind != GLAY_SV_LENGTH) {
    return r;
  }
  if ((r = glay_length_resolve(sv.value, NULL, sv.zoom, &out->length, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind == GLAY_LENGTH_RESOLVED) {
    out->kind = GLAY_TABLE_SIZE_LENGTH;
    if (sv.calc && (r = glay__calc_size(&sv, out->length, NULL, &out->length, clamped, error)) != GLAY_OK) {
      return r;
    }
    out->length = larger(out->length, glay_unit_zero());
  }
  else if (!sv.calc && sv.value->kind == GMARK_CSS_VAL_PERCENTAGE) {
    out->kind = GLAY_TABLE_SIZE_PERCENT;
    out->percent = glay__table_percent(sv.value->number);
  }
  else if (!sv.calc) {
    bool is;
    if ((r = calculated_percentage(&sv, &is, &out->percent, error)) != GLAY_OK) {
      return r;
    }
    out->kind = is ? GLAY_TABLE_SIZE_PERCENT : GLAY_TABLE_SIZE_AUTO;
  }
  return GLAY_OK;
}

static GLAY_TableSize automatic_size(void) {
  GLAY_TableSize s;
  memset(&s, 0, sizeof s);
  s.max_width = glay_unit_max();
  return s;
}

/* The three properties of a part of a table along the table's inline axis. `within` is what of a length is not the
   content's: the padding and borders under `box-sizing: border-box`. */
static GLAY_Result read_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit within,
    GLAY_TableSize * out, bool * clamped, GLAY_Error * error) {
  Value v[3];
  *out = automatic_size();
  if (glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  for (int i = 0; i < 3; i++) {
    const GLAY_Result r = glay__table_read_value(style_of(box), glay__axis_property(props, flow, true, i), &v[i], clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    v[i].length = larger(glay_unit_sub(v[i].length, within, clamped), glay_unit_zero());
  }
  out->kind = v[0].kind;
  out->width = v[0].length;
  out->percent = v[0].percent;
  if (v[0].kind == GLAY_TABLE_SIZE_PERCENT && v[2].kind == GLAY_TABLE_SIZE_PERCENT && v[2].percent < out->percent) {
    out->percent = v[2].percent;
  }
  out->min_width = v[1].length; /* 0 for a percentage */
  if (v[2].kind == GLAY_TABLE_SIZE_LENGTH) {
    out->max_width = v[2].length;
  }
  return GLAY_OK;
}

/* A cell, but for its contents. Percentages of its padding count as 0 in its measures. */
static GLAY_Result read_cell(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    const GLAY_CellBorders * borders, GLAY_TableCellWidth * out, bool * clamped, GLAY_Error * error) {
  GLAY_Edges padding, border;
  const bool rtl = flow->direction == GMARK_CSS_DIRECTION_RTL;
  GLAY_Result r;
  if (glay_box_anonymous(box)) {
    out->size = automatic_size();
    memset(&border, 0, sizeof border);
    glay__take_cell_borders(borders, flow, &border);
    out->offsets = glay_unit_add(border.inline_start, border.inline_end, clamped);
    out->line_right = rtl ? border.inline_start : border.inline_end;
    return GLAY_OK;
  }
  if ((r = glay__read_padding_border(props, style_of(box), flow, glay_unit_zero(), &padding, &border, clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  glay__take_cell_borders(borders, flow, &border);
  out->offsets = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, clamped),
      glay_unit_add(border.inline_start, border.inline_end, clamped), clamped);
  out->line_right = rtl ? glay_unit_add(padding.inline_start, border.inline_start, clamped)
                        : glay_unit_add(padding.inline_end, border.inline_end, clamped);
  out->border_box = glay__border_box(props, style_of(box));
  out->nowrap = glay__box_html(box)->nowrap;
  for (int i = 0; i < 3; i += 2) {
    GLAY_SizeValue sv;
    if ((r = glay__read_size(style_of(box), glay__axis_property(props, flow, true, i), &sv, error)) != GLAY_OK) {
      return r;
    }
    out->only_min = out->only_min || (sv.kind == GLAY_SV_MIN_CONTENT && !sv.calc);
  }
  return read_size(props, box, flow, out->border_box ? out->offsets : glay_unit_zero(), &out->size, clamped, error);
}

/* The border model and `border-spacing`: one length, or the horizontal one and the vertical one; of a vertical table, whose
   inline axis the first is of all the same (both browsers). */
static GLAY_Result read_spacing(const GLAY_FlowProps * props, const GLAY_Box * grid, GLAY_TableColumns * out, bool * clamped,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = style_of(grid);
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->border_spacing);
  GLAY_Unit * const to[2] = {&out->spacing, &out->row_spacing};
  out->collapsed = glay__is_keyword(gmark_css_computed_root(style, props->border_collapse), "collapse");
  if (out->collapsed) {
    return GLAY_OK; /* There is no spacing in this model (CSS 2, 17.6.2). */
  }
  const bool two = v && v->kind == GMARK_CSS_VAL_LIST && v->child_count > 1;
  for (size_t i = 0; v && i < 2; i++) {
    GLAY_LengthKind kind;
    const GLAY_Result r = glay_length_resolve(two ? &v->children[i] : glay__value_single(v), NULL,
        glay__used_zoom(style), to[i], &kind, clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    *to[i] = kind == GLAY_LENGTH_RESOLVED ? larger(*to[i], glay_unit_zero()) : glay_unit_zero();
  }
  return GLAY_OK;
}

/* "In fixed mode": `table-layout: fixed` and a `width` that is neither `auto` nor `max-content`. */
static GLAY_Result read_mode(const GLAY_FlowProps * props, const GLAY_Box * grid, GLAY_TableColumns * out, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = style_of(grid);
  GLAY_SizeValue sv;
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  GLAY_Unit ignored;
  GLAY_Result r;
  if (glay_box_anonymous(grid) || !glay__is_keyword(gmark_css_computed_root(style, props->table_layout), "fixed")) {
    return GLAY_OK; /* (`table-layout` is not inherited) */
  }
  if ((r = glay__read_size(style, glay__axis_property(props, &out->flow, true, 0), &sv, error)) != GLAY_OK) {
    return r;
  }
  out->fixed = sv.kind != GLAY_SV_AUTO && sv.kind != GLAY_SV_MAX_CONTENT;
  if (sv.kind == GLAY_SV_LENGTH &&
      (r = glay_length_resolve(sv.value, NULL, sv.zoom, &ignored, &kind, NULL, error)) != GLAY_OK) {
    return r;
  }
  out->percentage = kind == GLAY_LENGTH_NEEDS_BASIS;
  return GLAY_OK;
}

GLAY_Result glay__table_columns_read(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_Box * grid,
    const GMARK_CSS_Flow * flow, const GLAY_Limits * limits, GLAY_TableColumns * out, bool * clamped, GLAY_Error * error) {
  GLAY_Result r;
  uint64_t steps = 0;
  memset(out, 0, sizeof *out);
  out->flow = *flow;
  if ((r = read_mode(props, grid, out, error)) != GLAY_OK || (r = read_spacing(props, grid, out, clamped, error)) != GLAY_OK ||
      (r = glay__table_boxes(a, grid, limits->max_table_cells, &out->boxes, error)) != GLAY_OK) {
    return r;
  }
  GLAY_TableBoxes * const b = &out->boxes;
  if (b->column_count &&
      !(out->sizes = (GLAY_TableColumnWidth *)a->calloc_fn(a->ctx, b->column_count, sizeof *out->sizes))) {
    return oom(error);
  }
  for (size_t i = 0; i < b->column_count; i++) {
    const GLAY_Box * group = glay_box_parent(b->columns[i]);
    out->sizes[i].group = automatic_size();
    if ((r = read_size(props, b->columns[i], &out->flow, glay_unit_zero(), &out->sizes[i].own, clamped, error)) != GLAY_OK ||
        (group && glay__box_table(group)->part == GLAY_TABLE_BOX_COLUMN_GROUP &&
            (r = read_size(props, group, &out->flow, glay_unit_zero(), &out->sizes[i].group, clamped, error)) != GLAY_OK)) {
      return r;
    }
    if (!out->fixed && out->sizes[i].own.kind == GLAY_TABLE_SIZE_PERCENT && !out->sizes[i].own.percent) {
      out->sizes[i].own.kind = GLAY_TABLE_SIZE_AUTO; /* so its group's width counts */
    }
    if (glay_unit_cmp(out->sizes[i].own.min_width, glay_unit_zero()) > 0) {
      /* A column with a `min-width` of its own has nothing of its group's `min-width` and percentage. */
      out->sizes[i].group.min_width = glay_unit_zero();
      if (out->sizes[i].group.kind == GLAY_TABLE_SIZE_PERCENT) {
        out->sizes[i].group.kind = GLAY_TABLE_SIZE_AUTO;
      }
    }
    b->sized[i] = glay__table_column_sized(&out->sizes[i]);
  }
  if ((r = glay__table_boxes_grid(a, b, out->fixed, limits->max_table_cells, limits->max_table_span, &out->grid, error)) !=
      GLAY_OK) {
    return r;
  }
  if (out->collapsed && (r = glay__table_borders_read(a, props, grid, limits, out, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (b->cell_count && !(out->cells = (GLAY_TableCellWidth *)a->calloc_fn(a->ctx, b->cell_count, sizeof *out->cells))) {
    return oom(error);
  }
  if ((r = glay__table_characters_read(a, props, out, error)) != GLAY_OK) {
    return r;
  }
  const size_t read = !out->fixed ? b->cell_count : out->grid.rows ? out->grid.first_cell[1] : 0;
  for (size_t i = 0; i < (out->characters.asks ? b->cell_count : read); i++) {
    if (i >= read && !out->characters.asks[i]) {
      continue;
    }
    const GLAY_CellBorders borders = glay__table_cell_borders(out, i);
    if ((r = read_cell(props, b->cells[i], &out->flow, &borders, &out->cells[i], clamped, error)) != GLAY_OK) {
      return r;
    }
    steps += i < read && out->grid.areas[i].columns > 1 ? out->grid.areas[i].columns : 0;
  }
  if (steps > limits->max_table_steps) {
    glay__error_set(error, GLAY_ERR_LIMIT, "The cells of a table span too many columns together", "max_table_steps");
    return GLAY_ERR_LIMIT;
  }
  const uint32_t n = out->grid.columns;
  if (n && (!(out->measures = (GLAY_TableColumnMeasure *)a->calloc_fn(a->ctx, n, sizeof *out->measures)) ||
               !(out->widths = (GLAY_Unit *)a->calloc_fn(a->ctx, n, sizeof *out->widths)) ||
               !(out->tracks = (GLAY_TableTrack *)a->calloc_fn(a->ctx, n, sizeof *out->tracks)))) {
    return oom(error);
  }
  return GLAY_OK;
}

void glay__table_columns_free(const GLAY_Allocator * a, GLAY_TableColumns * c) {
  void * const taken[] = {c->cells, c->sizes, c->measures, c->widths, c->tracks};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
  glay__table_characters_free(a, &c->characters);
  glay__table_collapsed_free(a, &c->borders);
  glay__table_grid_free(a, &c->grid);
  glay__table_boxes_free(a, &c->boxes);
  memset(c, 0, sizeof *c);
}

size_t glay__table_columns_measured(const GLAY_TableColumns * c) {
  return c->fixed ? 0 : c->grid.cells;
}

static GLAY_TableWidthInput input(const GLAY_TableColumns * c) {
  const GLAY_TableWidthInput in = {&c->grid, c->cells, c->sizes, c->spacing};
  return in;
}

static GLAY_Result measure(const GLAY_Allocator * a, GLAY_TableColumns * c, GLAY_Error * error) {
  const GLAY_TableWidthInput in = input(c);
  if (!c->grid.columns) {
    return GLAY_OK;
  }
  glay__table_characters_align(c);
  if (c->fixed) {
    glay__table_measure_fixed(&in, c->measures);
    return GLAY_OK;
  }
  return glay__table_measure(a, &in, c->measures, NULL, error);
}

/* The spacing around and between the columns: none in a table without a column. */
static GLAY_Unit all_spacing(const GLAY_TableColumns * c) {
  return c->grid.columns ? glay_unit_mul_div(c->spacing, (int32_t)c->grid.columns + 1, 1, GLAY_ROUND_ZERO, NULL)
                         : glay_unit_zero();
}

GLAY_Result glay__table_columns_intrinsic(const GLAY_Allocator * a, GLAY_TableColumns * c, GLAY_Unit edges,
    GLAY_TableIntrinsic * out, GLAY_Error * error) {
  const GLAY_Unit around = glay_unit_add(edges, all_spacing(c), NULL);
  const GLAY_Result r = measure(a, c, error);
  if (r != GLAY_OK) {
    return r;
  }
  const uint32_t n = c->grid.columns;
  out->sizes.min_content = glay_unit_add(glay__table_sum(c->measures, n, false).min, around, NULL);
  out->sizes.max_content = glay_unit_add(glay__table_sum(c->measures, n, false).max, around, NULL);
  out->automatic = c->fixed ? out->sizes.max_content : glay_unit_add(glay__table_sum(c->measures, n, true).max, around, NULL);
  if (c->fixed && c->percentage) {
    /* A percentage of a size being found is as good as any width to a table in fixed mode, which takes what it is given (both
       browsers). */
    out->sizes.max_content = out->automatic = larger(out->sizes.min_content, glay_unit_from_px_int(AS_WIDE_AS_LIKED, NULL));
  }
  return GLAY_OK;
}

GLAY_Result glay__table_columns_place(const GLAY_Allocator * a, GLAY_TableColumns * c, GLAY_Unit width, GLAY_Unit start,
    GLAY_Error * error) {
  const GLAY_Result r = measure(a, c, error);
  if (r != GLAY_OK || !c->grid.columns) {
    return r;
  }
  glay__table_distribute(c->measures, c->grid.columns, larger(glay_unit_sub(width, all_spacing(c), NULL), glay_unit_zero()),
      c->fixed, c->widths);
  (void)glay__table_place(c->widths, c->grid.columns, start, c->spacing, c->tracks);
  return GLAY_OK;
}
