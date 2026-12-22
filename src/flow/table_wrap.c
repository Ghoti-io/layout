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
 * The table wrapper box: the captions and the grid in it (table_internal.h).
 *
 * "The table wrapper box is a block container" (CSS Tables 3, "Table structure"), so block.c lays it out, with what is here:
 * which child comes next, and what the grid is told. The wrapper has no padding, border or size of its own, since those of
 * the table are the grid's; the transforms, the containment and the positioned boxes of the table's style are the
 * wrapper's; and its offsets are what its parent places the wrapper by, so nothing moves the grid in it.
 *
 * - The captions above the grid come first, in the order of the tree, then the grid, then those below it ("in all cases,
 *   they are in tree order"). The sides are those of the table's block axis, whatever a caption's own writing mode is.
 * - The parent finds the wrapper's width from its sizes (flow_internal.h, glay__table_inline_size()), which the captions'
 *   min-content contributions are in; the grid is as wide as the wrapper, and the captions are block-level boxes in it.
 * - The table's `height` is the grid's, and the captions come on top; but a height that fits the table into its containing
 *   block fits the wrapper, so the grid has what the captions leave. Their block size is then found first, in a pass of
 *   their own.
 *
 * A wrapper is refused by name in the parents that do not find its width.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "inline_internal.h"
#include "table_internal.h"

/* Whether the box's parent places it by the size of a table: a block container and a flex container do. */
static bool placed(const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  const GLAY_Mode * m = parent ? glay_box_mode(parent) : NULL;
  return m && !(m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->grid);
}

static bool below(const GLAY_FlowProps * props, const GLAY_Box * caption) {
  return glay__is_keyword(gmark_css_computed_root(glay__block_style_of(caption), props->caption_side), "bottom");
}

GLAY_Unit glay__table_captions_size(const GLAY_Fragment * wrapper, bool * clamped) {
  for (size_t i = 0; i < glay_fragment_child_count(wrapper); i++) {
    const GLAY_Fragment * grid = glay_fragment_child(wrapper, i);
    const GLAY_Box * box = glay_fragment_box(grid);
    if (box && glay__box_table(box)->part == GLAY_TABLE_BOX_GRID) {
      return glay_unit_sub(glay_fragment_size(wrapper).block_size, glay_fragment_size(grid).block_size, clamped);
    }
  }
  return glay_unit_zero();
}

bool glay__table_wrap_grid(const BlockLocal * l) {
  return l->data->wrapper && l->child && glay__box_table(l->child)->part == GLAY_TABLE_BOX_GRID;
}

/* Whether the grid's height is what a room leaves: the table's `height`, `min-height` or `max-height` stretches, or its
   containing block has an `auto` one fill it. */
static bool fits(const BlockLocal * l, const GLAY_ConstraintSpace * space) {
  const GLAY_Size * room = l->orthogonal ? &space->available_inline : &space->available_block;
  const GLAY_Size * imposed = l->orthogonal ? &space->fixed_inline : &space->fixed_block;
  if (glay_box_anonymous(l->box) || (room->kind != GLAY_SIZE_DEFINITE && imposed->kind != GLAY_SIZE_DEFINITE)) {
    return false;
  }
  if (l->flex_item && imposed->kind == GLAY_SIZE_DEFINITE) {
    return true;
  }
  for (int i = 0; i < 3; i++) {
    GLAY_SizeValue size;
    const GMARK_CSS_Property_Id property = glay__axis_property(l->data->props, &l->flow, false, i);
    if (glay__box_read_size(l->box, glay__block_style_of(l->box), property, &size, NULL) == GLAY_OK &&
        ((room->kind == GLAY_SIZE_DEFINITE && glay__size_is_stretch(size.kind)) ||
            (i == 0 && size.kind == GLAY_SV_AUTO && imposed->kind == GLAY_SIZE_DEFINITE))) {
      return true;
    }
  }
  return false;
}

void glay__table_wrap_next(GLAY_ModeStep * step, BlockLocal * l, bool first) {
  const GLAY_FlowProps * props = l->data->props;
  const GLAY_Box * grid = glay_box_first_child(l->box);
  const GLAY_Box * b = first || glay__table_wrap_grid(l) ? glay_box_next_sibling(grid) : glay_box_next_sibling(l->child);
  bool under = !first && (glay__table_wrap_grid(l) || below(props, l->child));
  if (first && b && !l->counted) {
    l->counting = fits(l, glay_step_space(step));
  }
  for (;;) {
    while (b && below(props, b) != under) {
      b = glay_box_next_sibling(b);
    }
    if (b || under) {
      break;
    }
    if (!l->counting) {
      b = grid;
      break;
    }
    /* No margins meet across the grid. */
    l->pos = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
    l->strut = (GLAY_MarginStrut){0};
    under = true;
    b = glay_box_next_sibling(grid);
  }
  l->child = b;
  if (!b && l->counting) {
    l->captions = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
  }
}

void glay__table_wrap_ask(GLAY_ModeStep * step, BlockLocal * l, bool measuring) {
  /* It is the grid that reads the table's sizes, against the space the wrapper was given. */
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  if (measuring) {
    *glay_step_state(step) = 2;
    l->child_space = *space;
    glay_step_measure(step, l->child, &l->child_space);
    return;
  }
  l->child_orthogonal = false;
  l->child_margin_start = l->child_margin_end = l->child_margin_inline_end = glay_unit_zero();
  l->child_used_start = l->child_used_end = l->child_inline_offset = glay_unit_zero();
  glay__block_child_floats(l);
  l->child_space = *space;
  if (glay__box_abspos(l->box)) {
    /* One that is positioned keeps the size it was positioned with, whatever columns collapse (both browsers). */
    l->child_space.table_captions = l->inline_size;
  }
  if (l->counted) {
    GLAY_Size * const rooms[2] = {l->orthogonal ? &l->child_space.available_inline : &l->child_space.available_block,
        l->orthogonal ? &l->child_space.fixed_inline : &l->child_space.fixed_block};
    for (int i = 0; i < 2; i++) {
      rooms[i]->value = glay_unit_max_of(glay_unit_sub(rooms[i]->value, l->captions, &l->clamped), glay_unit_zero());
    }
  }
  glay_step_layout(step, l->child, &l->child_space);
}

GLAY_Result glay__table_wrap_keep(BlockLocal * l, const GLAY_Dependencies * deps, GLAY_Error * error) {
  if (!l->grid_deps && !(l->grid_deps = (GLAY_Dependencies *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *l->grid_deps))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying out a table", NULL);
  }
  *l->grid_deps = *deps;
  return GLAY_OK;
}

void glay__table_wrap_narrow(BlockLocal * l, GLAY_Unit size) {
  if (glay_unit_cmp(size, l->inline_size) >= 0) {
    return;
  }
  l->narrow = l->inline_size = l->content_inline = size;
  l->narrowing = !l->narrowed && glay__fragment_builder_child_count(l->builder) > 0;
}

void glay__table_wrap_reads(const BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Dependencies * into) {
  const GLAY_SpaceField room = l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK;
  const GLAY_SpaceField imposed = l->orthogonal ? GLAY_FIELD_FIXED_INLINE : GLAY_FIELD_FIXED_BLOCK;
  GLAY_Dependencies read;
  if (!l->grid_deps) {
    return;
  }
  read = *l->grid_deps;
  if (glay__box_abspos(l->box)) {
    read.fields &= ~(1u << (unsigned)GLAY_FIELD_TABLE_CAPTIONS); /* (its own size, which it has from other fields) */
  }
  if (l->counted) {
    /* It was given less room than the wrapper. */
    read.fields &= ~((1u << (unsigned)room) | (1u << (unsigned)imposed));
    glay_deps_exact(&read, imposed, l->orthogonal ? space->fixed_inline.value : space->fixed_block.value);
    glay_deps_exact(&read, room, l->orthogonal ? space->available_inline.value : space->available_block.value);
  }
  glay_deps_merge(into, &read);
}

/* What is not laid out yet of a table. */
static GLAY_Result refuse(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  BlockLocal * l = (BlockLocal *)*glay_step_local(step);
  const GLAY_Box * box = glay_step_box(step);
  GLAY_Result r = GLAY_OK;
  if (!glay__box_abspos(box) && !placed(box)) {
    r = glay__block_refusal_add(a, l, box, "layout of a table that is not a block in flow", "7.T6", error);
  }
  return r == GLAY_OK && data->quirks ? glay__block_refusal_add(a, l, box, "a table in quirks mode", "7.T6", error) : r;
}

GLAY_Result glay__table_wrap_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const bool layout = glay_step_op(step) == GLAY_OP_LAYOUT;
  GLAY_Result r;
  if (!layout && glay_step_op(step) != GLAY_OP_MEASURE) {
    return glay__monolith_resume(step, error);
  }
  if (layout && *glay_step_local(step) && (r = refuse((const GLAY_BlockModeData *)mode->ctx, step, error)) != GLAY_OK) {
    return r;
  }
  return glay__block_step(mode, step, error);
}
