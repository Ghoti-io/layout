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
 * The alignment axes of a table's columns: `text-align` by a string (CSS Text 4, "Character-based Alignment in a Table Column").
 * What a cell's lines have to the two sides of the axis is measured in the cell (inline_character.c); here the cells of a column are
 * put on one.
 *
 * A column's axis lies as far from its line-right edge as the cell with the most to the right of its character needs, its padding
 * and border counted. That is `right`, the only keyword there is beside a string: where the column is wider than its aligned contents
 * they are slid to its right edge together, and a cell that spans columns aligns with the rightmost of them. The column's max-content
 * width holds the most to the left of the axis beside the most to its right: every aligned cell asks for as much, a cell of several
 * columns for its own part to the left. The min-content width is what it is without: a narrower column than the max-content one has its
 * lines on the axis as far as their cells have room.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "table_internal.h"

#include <string.h>

/* Whether lines of this flow read toward low positions: their right is another edge than that of lines beside them that do not. */
static bool upward(const GMARK_CSS_Flow * flow) {
  return flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR;
}

GLAY_Result glay__table_characters_read(const GLAY_Allocator * a, const GLAY_FlowProps * props, GLAY_TableColumns * c, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &c->boxes;
  GLAY_TableCharacters * out = &c->characters;
  for (size_t i = 0; i < b->cell_count; i++) {
    const GMARK_CSS_Value * v = gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(b->cells[i]), props->text_align_all);
    if (!v || v->kind != GMARK_CSS_VAL_STRING) {
      continue;
    }
    const GMARK_CSS_Flow flow = glay__table_cell_flow(b->cells[i], &c->flow);
    if (gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(&c->flow, true) || upward(&flow) != upward(&c->flow)) {
      continue;
    }
    if (!out->asks &&
        (!(out->asks = (bool *)a->calloc_fn(a->ctx, b->cell_count, sizeof *out->asks)) ||
            !(out->sides = (GLAY_CharacterSides *)a->calloc_fn(a->ctx, b->cell_count, sizeof *out->sides)) ||
            !(out->most = (GLAY_CharacterSides *)a->calloc_fn(a->ctx, c->grid.columns, sizeof *out->most)))) {
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory for the alignment characters of a table", NULL);
      return GLAY_ERR_OOM;
    }
    out->asks[i] = true;
  }
  return GLAY_OK;
}

void glay__table_characters_free(const GLAY_Allocator * a, GLAY_TableCharacters * c) {
  void * const taken[] = {c->asks, c->sides, c->most};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
  memset(c, 0, sizeof *c);
}

/* The column whose axis a cell is aligned with: the rightmost it spans. */
static GLAY_CharacterSides * column_of(const GLAY_TableColumns * c, size_t cell) {
  const GLAY_TableArea * at = &c->grid.areas[cell];
  return &c->characters.most[c->flow.direction == GMARK_CSS_DIRECTION_RTL ? at->column : at->column + at->columns - 1];
}

/* What the cell has from its line-left edge to the axis. */
static GLAY_Unit left_of(const GLAY_TableColumns * c, size_t cell) {
  const GLAY_TableCellWidth * w = &c->cells[cell];
  return glay_unit_add(c->characters.sides[cell].left, glay_unit_sub(w->offsets, w->line_right, NULL), NULL);
}

void glay__table_characters_align(GLAY_TableColumns * c) {
  const GLAY_TableCharacters * k = &c->characters;
  if (!k->asks) {
    return;
  }
  memset(k->most, 0, c->grid.columns * sizeof *k->most);
  for (size_t i = 0; i < c->grid.cells; i++) {
    if (!k->asks[i] || !k->sides[i].aligned) {
      continue;
    }
    GLAY_CharacterSides * m = column_of(c, i);
    const GLAY_Unit right = glay_unit_add(k->sides[i].right, c->cells[i].line_right, NULL);
    m->right = m->aligned ? glay_unit_max_of(m->right, right) : right;
    m->aligned = true;
    if (c->grid.areas[i].columns == 1) {
      m->left = glay_unit_max_of(m->left, left_of(c, i));
    }
  }
  for (size_t i = 0; i < c->grid.cells; i++) {
    if (k->asks[i] && k->sides[i].aligned) {
      const GLAY_CharacterSides * m = column_of(c, i);
      const GLAY_Unit left = c->grid.areas[i].columns == 1 ? m->left : left_of(c, i);
      GLAY_TableCellWidth * w = &c->cells[i];
      w->max_content = glay_unit_max_of(w->max_content, glay_unit_sub(glay_unit_add(left, m->right, NULL), w->offsets, NULL));
    }
  }
}

GLAY_CharacterAxis glay__table_character_axis(const GLAY_TableColumns * c, size_t cell) {
  GLAY_CharacterAxis out;
  memset(&out, 0, sizeof out);
  if (c->characters.asks && c->characters.asks[cell] && c->characters.sides[cell].aligned) {
    out.active = true;
    out.distance = column_of(c, cell)->right;
  }
  return out;
}
