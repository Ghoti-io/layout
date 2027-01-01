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

/*
 * A flex container across fragmentainers (CSS Flexbox 1, "Fragmenting Flex Layout"; design.md section 16). The algorithm of
 * flex.c runs once, in no fragmentainer, and what it finds is the record that all the container's break tokens share. The pass
 * here cuts that picture: it goes from one row to the next, and changes what it finds in two ways only. A gap at a break goes
 * (CSS Gap Decorations 1, "In all cases, the gap disappears when it coincides with a fragmentation break"), and what a
 * break makes longer moves what comes after it. Nothing is flexed or aligned again: "grid, flex, and table fragmentation align
 * globally before fragments are created" (csswg-drafts 6812, resolved).
 *
 * A container whose main axis is the inline one is one flow, whose rows are its lines. One whose main axis is the block one
 * has a flow for each line, side by side, in which each item is a row. Rows are counted from top to bottom, as they lie.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>
#include <stdlib.h>

#include "block_internal.h"
#include "break_internal.h"
#include "flex_internal.h"
#include "row_break.h"

/* ---- the record ---- */

static void record_ref(void * record) {
  gcu_atomic_size_fetch_add(&((RowRecord *)record)->refs, 1);
}

RowRecord * glay__row_record_ref(RowRecord * record) {
  record_ref(record);
  return record;
}

static void record_unref(void * record) {
  RowRecord * r = (RowRecord *)record;
  if (gcu_atomic_size_fetch_sub(&r->refs, 1) == 1) {
    if (r->picture) {
      r->kind->free(r->allocator, r->picture);
    }
    r->allocator->free_fn(r->allocator->ctx, r);
  }
}

void glay__row_record_unref(RowRecord * record) {
  record_unref(record);
}

static size_t flows_of(const GLAY_FlexBreak * b);

void glay__flex_break_free(const GLAY_Allocator * a, GLAY_FlexBreak * b) {
  if (!b) {
    return;
  }
  for (size_t i = 0; i < b->here_count; i++) {
    glay_layout_result_unref(b->here[i].result);
  }
  for (size_t i = 0; i < b->placed_count; i++) {
    glay_layout_result_unref(b->placed[i].result);
  }
  for (size_t i = 0; i < b->open_count; i++) {
    glay_break_token_unref(b->open[i].token);
  }
  for (size_t i = 0; i < b->span_count; i++) {
    glay_layout_result_unref(b->spans[i].result);
  }
  glay_break_point_unref(b->back);
  for (size_t i = 0; b->lanes && i < flows_of(b); i++) {
    glay_break_point_unref(b->lanes[i].best_in);
    glay_break_point_unref(b->lanes[i].limit_in);
  }
  a->free_fn(a->ctx, b->here);
  glay__subgrid_unref(b->tell);
  a->free_fn(a->ctx, b->spans);
  a->free_fn(a->ctx, b->placed);
  a->free_fn(a->ctx, b->open);
  a->free_fn(a->ctx, b->rows);
  a->free_fn(a->ctx, b->flows);
  a->free_fn(a->ctx, b->lanes);
  a->free_fn(a->ctx, b->later);
  a->free_fn(a->ctx, b->data);
  a->free_fn(a->ctx, b->keeps);
  if (b->record) {
    record_unref(b->record);
  }
  a->free_fn(a->ctx, b);
}

/* `list` with room for one more of `size` bytes; NULL when there is no memory, and the old one stays. */
static void * grown(const GLAY_Allocator * a, void * list, size_t count, size_t * cap, size_t size, GLAY_Error * error) {
  if (count == *cap) {
    const size_t n = *cap ? *cap * 2 : 8;
    list = n > SIZE_MAX / size ? NULL : a->realloc_fn(a->ctx, list, n * size);
    if (!list) {
      glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
      return NULL;
    }
    *cap = n;
  }
  return list;
}

/* ---- the picture ---- */

static size_t flows_of(const GLAY_FlexBreak * b) {
  return b->record->kind->flows(b->record->picture);
}

static size_t rows_of(const GLAY_FlexBreak * b, size_t flow) {
  return b->record->kind->rows(b->record->picture, flow);
}

/* How many items begin in a row, or end in it. */
static size_t row_items(const GLAY_FlexBreak * b, size_t flow, size_t row, bool ending) {
  return b->record->kind->items(b->record->picture, flow, row, ending);
}

static GLAY_RowFacts facts_of(const GLAY_FlexBreak * b, size_t item) {
  GLAY_RowFacts is;
  memset(&is, 0, sizeof is);
  b->record->kind->facts(b->record->picture, b->fixed_line, item, &is);
  return is;
}

/* The `index`th of them. */
static size_t row_item(const GLAY_FlexBreak * b, size_t flow, size_t row, bool ending, size_t index) {
  return b->record->kind->item(b->record->picture, flow, row, ending, index);
}

/* An item over several rows, or a subgrid of one, which goes on with them. */
static bool spans(const RowItem * k) {
  return k->is.rows > 1 || k->is.shares;
}

/* Where a row lies: a line, or the margin box of a column's item. */
static void row_at(const GLAY_FlexBreak * b, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end) {
  b->record->kind->row(b->record->picture, flow, row, start, end);
}

static GLAY_Unit high_of(const BlockLocal * l, const GLAY_LayoutResult * result) {
  return glay_fragment_size_in(glay_layout_result_fragment(result), &l->flow).block_size;
}

/* How far down an item laid out whole to `result` reaches from its start, with what overflows it. */
static GLAY_Unit reach_of(const BlockLocal * l, const GLAY_LayoutResult * result, bool divides) {
  const GLAY_Fragment * fr = glay_layout_result_fragment(result);
  const GLAY_Unit high = high_of(l, result);
  if (!divides || glay_fragment_scroll(fr)) {
    return high;
  }
  const GLAY_LogicalRect o = glay_fragment_overflow(fr);
  return glay_unit_max_of(high, glay_unit_add(o.offset.block_offset, o.size.block_size, NULL));
}

/* ---- asking ---- */

/* Where the line grid is from an item at `top`. */
static GLAY_LineGrid grid_at(BlockLocal * l, GLAY_Unit top) {
  return glay__line_grid_in(l, glay_unit_add(glay__block_content_block_start(l), top, &l->clamped));
}

/* Whether `result`, an item's, was laid out on a line grid that is elsewhere from `top`, where this fragment has it. */
static bool grid_moved(BlockLocal * l, const GLAY_RowFacts * is, const GLAY_LayoutResult * result, GLAY_Unit top) {
  return (l->brk.from || glay_unit_cmp(top, is->start) != 0) && glay_deps_has(glay_layout_result_deps(result), GLAY_FIELD_LINE_GRID) &&
      glay_unit_cmp(grid_at(l, top).offset, glay_layout_result_key(result)->line_grid.offset) != 0;
}

/* The space of an item, as the picture has it; one that gives is at least down to `bottom`. */
static void item_space(GLAY_ModeStep * step, BlockLocal * l, const void * in, const RowItem * k, GLAY_Unit bottom) {
  GLAY_FlexBreak * b = l->flex_break;
  b->record->kind->space(step, l, in, b->record->picture, k->item, &b->space);
  if (b->space.line_grid.active && glay_unit_cmp(grid_at(l, k->top).offset, b->space.line_grid.offset) != 0 &&
      (l->brk.from || glay_unit_cmp(k->top, k->is.start) != 0)) {
    b->space.line_grid = grid_at(l, k->top);
  }
  if (spans(k)) {
    if (k->is.stretches) {
      b->space.percent_block = b->space.fixed_block;
      b->space.flex_block = GLAY_FLEX_BLOCK_REST;
      b->space.fixed_block.value = k->part;
    }
  }
  else if (k->is.gives) {
    /* Percentages in it are of its size in the picture. */
    b->space.percent_block = b->space.flex_block == GLAY_FLEX_BLOCK_NONE ? b->space.fixed_block : (GLAY_Size){GLAY_SIZE_INDEFINITE, glay_unit_zero()};
    b->space.flex_block = GLAY_FLEX_BLOCK_LEAST;
    b->space.fixed_block.value = glay_unit_max_of(glay_unit_sub(glay_unit_sub(bottom, k->is.below, &l->clamped), k->top, &l->clamped), glay_unit_zero());
  }
  else if (k->cut) {
    b->space.percent_block = b->space.fixed_block;
    b->space.flex_block = GLAY_FLEX_BLOCK_REST; /* no more of it is to come but what overflows it */
    b->space.fixed_block.value = glay_unit_max_of(glay_unit_sub(bottom, k->top, &l->clamped), glay_unit_zero());
  }
}

/* Whether something in `box`, an item, asks for or against a break in a way that only a layout in a fragmentainer tells: it forces one, or it
   is in a container of several lines or a grid, whose first and last rows are not known before. */
static bool asks_inside(const BlockLocal * l, const GLAY_Box * box) {
  const GLAY_FlowProps * props = l->data->props;
  const GLAY_Box * k = box;
  if (glay__break_forces(props, &l->flow, &l->brk.within, box)) {
    return true;
  }
  while (k) {
    const GLAY_Box * child = glay_box_first_child(k);
    if (child && glay__box_flex_container(k) && (glay__block_break_grid(k) || !glay__flex_end_box(props, k, false, NULL))) {
      for (const GLAY_Box * it = child; it; it = glay_box_next_sibling(it)) {
        if (glay__break_wish_at(props, &l->flow, &l->brk.within, it, false).avoid || glay__break_wish_at(props, &l->flow, &l->brk.within, it, true).avoid) {
          return true;
        }
      }
    }
    if (child) {
      k = child;
      continue;
    }
    while (k != box && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == box ? NULL : glay_box_next_sibling(k);
  }
  return false;
}

bool glay__row_item_overfull(const GLAY_LayoutResult * result) {
  const GLAY_Fragment * fr = glay_layout_result_fragment(result);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(fr);
  const GLAY_Unit high = glay_fragment_size(fr).block_size;
  const GLAY_LogicalRect all = glay_fragment_overflow(fr);
  if (glay_unit_cmp(glay_unit_add(all.offset.block_offset, all.size.block_size, NULL), high) <= 0) {
    return false;
  }
  for (size_t i = glay_fragment_child_count(fr); i-- > 0;) {
    const GLAY_Fragment * k = glay_fragment_child(fr, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const GLAY_UsedEdges * used = glay__fragment_child_used(fr, i);
    if ((box && glay__box_out_of_flow(box) && !glay__box_floats(box)) || (used && used->insets)) {
      continue; /* (one that is moved leaves its place as it was) */
    }
    if (glay_unit_cmp(glay_unit_add(glay_fragment_child_offset(fr, i).block_offset, glay_fragment_size_in(k, flow).block_size, NULL), high) > 0) {
      return true;
    }
  }
  return false;
}

/* Whether a break before the row is possible here: something is before it. */
static bool may_stop(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  return b->any || b->aligned || glay__block_break_may_move(glay_step_space(step), l);
}

/* Whether an item that has no room here begins in the next fragment by itself: there is space above it in its row, where a break is
   possible too (CSS Fragmentation 3, 4.1, class C): what alignment leaves, and the item's own margin, which that text counts to the item,
   but both pinned browsers to the space. A grid's row rather goes with it, if it has not begun (both pinned browsers). */
static bool spaced(GLAY_ModeStep * step, BlockLocal * l, const RowItem * k) {
  const GLAY_FlexBreak * b = l->flex_break;
  return !b->single && (b->begun || (k->is.spaced && !(b->record->kind->moves && may_stop(step, l))));
}

/* Whether item `k` stays with the container, whose given block size ends in this fragmentainer, and so overflows, as what begins a block
   does. It is the very first item alone: one beside it that has no room moves the container (Chromium; the text has the container move
   where "none of its flex items fit", and says nothing of some). A grid moves with its first row (Chromium; Firefox divides no row). */
static GLAY_Size held(const GLAY_ConstraintSpace * space, BlockLocal * l, const RowItem * k) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Size none = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Size h;
  if (b->record->kind->moves || b->stage != ASK || b->flow || b->flows[b->flow].row || b->begun || b->any || k->from) {
    return none;
  }
  for (const RowItem * i = b->here; i != k; i++) {
    if (!i->is.out) {
      return none;
    }
  }
  h = glay__block_break_held(space, l);
  return h.kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(h.value, glay_unit_zero()) >= 0 ? h : none;
}

/* Whether the column yields what item `k` begins with (GLAY_Fragmentainer::yields): in a line that nothing is before the item alone, and
   those beside it stay. A grid's row goes whole. */
static bool yields(const BlockLocal * l, const RowItem * k) {
  const GLAY_FlexBreak * b = l->flex_break;
  return l->brk.within.yields && !k->from && !k->again && !k->leads && b->stage == ASK && !b->record->kind->moves;
}

static void ask(GLAY_ModeStep * step, BlockLocal * l, const void * in, const RowItem * k, GLAY_Unit bottom) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakPoint * at = glay_step_space(step)->stop_at;
  item_space(step, l, in, k, bottom);
  if (b->tell) {
    b->space.subgrid = b->tell;
  }
  b->space.fragmentainer = l->brk.within;
  b->space.placed = glay_step_space(step)->placed;
  b->space.fragmentainer.block_offset = glay_unit_add(b->above, k->top, &l->clamped);
  b->space.fragmentainer.spanners = b->space.fragmentainer.spanned = false;
  b->space.fragmentainer.spanner = NULL;
  b->space.fragmentainer.yields = l->brk.within.yields && (k->from || yields(l, k));
  b->space.fragmentainer.contained = l->brk.within.contained && b->stage == ASK && !b->any && !b->begun && !b->flows[b->flow].row;
  b->space.fragmentainer_start = !k->from && glay_unit_cmp(b->space.fragmentainer.block_offset, glay_unit_zero()) > 0 &&
          !k->again && !k->leads && b->stage == ASK && (may_stop(step, l) || spaced(step, l, k)) ? GLAY_FRAGMENTAINER_NOT_START : GLAY_FRAGMENTAINER_AFTER_EDGES;
  b->space.fragmentainer_held = held(glay_step_space(step), l, k);
  if (at && b->stage == ASK && glay_break_point_place(at) == GLAY_BREAK_INSIDE_CHILD && b->flows[b->flow].row == glay_break_point_index(at)) {
    b->space.stop_at = glay_break_point_inner(at);
  }
  if (b->back) {
    b->space.stop_at = b->back;
  }
  b->asked = true;
  if (k->from) {
    glay_step_resume(step, k->is.box, &b->space, k->from);
  }
  else {
    glay_step_layout(step, k->is.box, &b->space);
  }
}

static const GLAY_BreakToken * token_of(const GLAY_LayoutResult * result) {
  return result ? glay_fragment_break_token(glay_layout_result_fragment(result)) : NULL;
}

/* An item goes on: its content does, or its own size. */
static bool goes_on(const RowItem * k) {
  const GLAY_BreakToken * t = token_of(k->result);
  return k->sliced || (t && !glay_break_token_ended(t));
}

/* ---- placing ---- */

/* `from`: a fragment before had some of it. */
static GLAY_Result put(BlockLocal * l, size_t item, GLAY_LayoutResult * result, GLAY_Unit top, bool from, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_RowFacts facts = facts_of(b, item);
  Placed * list = (Placed *)grown(l->allocator, b->placed, b->placed_count, &b->placed_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->placed = list;
  if (grid_moved(l, &facts, result, top)) {
    const GLAY_Result r = glay__block_refusal_add(l->allocator, l, facts.box, "line-grid: a flex or grid item whose place in its line grid a break changes", "7.Z9", error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  list[b->placed_count++] = (Placed){item, glay_layout_result_ref(result), top,
      from && glay_fragment_part(glay_layout_result_fragment(result)) == GLAY_FRAGMENT_FIRST};
  return GLAY_OK;
}

/* `past`: its rows are over. */
static GLAY_Result keep_open(BlockLocal * l, size_t item, const GLAY_BreakToken * token, bool past, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  Open * list = (Open *)grown(l->allocator, b->open, b->open_count, &b->open_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->open = list;
  list[b->open_count++] = (Open){item, glay_break_token_ref((GLAY_BreakToken *)glay__mutable(token)), past || glay_break_token_ended(token)};
  return GLAY_OK;
}

/* What the current row has more than its parent's row here, or in the picture: of a gap, and at its start. */
static GLAY_Unit took(const GLAY_FlexBreak * b) {
  return glay_unit_sub(b->more, b->lost, NULL);
}

/* The current row has a part here, down to `bottom`. */
static GLAY_Result put_row(BlockLocal * l, GLAY_Unit bottom, GLAY_Unit low, bool on, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  Row * list = (Row *)grown(l->allocator, b->rows, b->row_count, &b->row_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->rows = list;
  /* Where an item that no break divides reaches past the fragmentainer, the rules between the items of its line go with it, and what of
     the line the next fragment has, down to there, has none (web-platform-tests flex-gap-decorations-fragmentation-012). */
  list[b->row_count++] = (Row){b->flows[b->flow].flow, b->flows[b->flow].row, glay_unit_max_of(b->top, glay_unit_zero()), bottom, low, on, b->begun, took(b),
      b->begun ? glay_unit_min_of(b->ruled, bottom) : glay_unit_zero(), on ? glay_unit_max_of(bottom, b->flow_over) : bottom};
  return GLAY_OK;
}

/* The token of an item that begins in a later fragment, or of one that is sliced, of which `consumed` is here. */
static GLAY_Result mark(BlockLocal * l, size_t item, bool before, GLAY_Unit consumed, bool past, GLAY_Error * error) {
  GLAY_BreakTokenInit init;
  GLAY_BreakToken * t = NULL;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.box = facts_of(l->flex_break, item).box;
  init.before = before;
  init.consumed_block_size = before ? glay_unit_zero() : glay_unit_max_of(consumed, glay_unit_zero());
  if ((r = glay_break_token_create(l->allocator, &init, &t, error)) == GLAY_OK) {
    r = keep_open(l, item, t, past, error);
    glay_break_token_unref(t);
  }
  return r;
}

static void here_clear(GLAY_FlexBreak * b) {
  for (size_t i = 0; i < b->here_count; i++) {
    glay_layout_result_unref(b->here[i].result);
  }
  b->here_count = b->here_at = 0;
}

/* Leave out what the flow has from the given place in the lists on. */
static void take_back(GLAY_FlexBreak * b, size_t placed, size_t open, size_t rows) {
  b->row_count = rows;
  while (b->placed_count > placed) {
    glay_layout_result_unref(b->placed[--b->placed_count].result);
  }
  while (b->open_count > open) {
    glay_break_token_unref(b->open[--b->open_count].token);
  }
}

static bool several(const GLAY_FlexBreak * b) {
  return b->single && flows_of(b) > 1;
}

/* Where the flow is as it stops before a row: the rest of the fragmentainer is left blank. One with no end has none to leave, and what was
   placed is all there is. */
static GLAY_Unit stops_before(const BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  if (!l->brk.within.endless) {
    return b->room;
  }
  return b->row_count && b->rows[b->row_count - 1].flow == b->flows[b->flow].flow ? b->rows[b->row_count - 1].bottom : b->at;
}

/* A break at row `row` is in the items that go on over it: as good as `appeal`, or less for them. */
static GLAY_BreakAppeal appeal_over(const GLAY_FlexBreak * b, size_t row, GLAY_BreakAppeal appeal) {
  for (size_t i = 0; i < b->span_count; i++) {
    const RowItem * k = &b->spans[i];
    if (k->avoids && !k->over && k->is.row + k->is.rows > row && appeal > GLAY_BREAK_APPEAL_AVOIDED) {
      appeal = GLAY_BREAK_APPEAL_AVOIDED;
    }
  }
  return appeal;
}

/* What the gap before the current row has past the end of the fragmentainer, where the row is to begin the next fragment and an item is over
   the gap. The gap goes all the same (csswg-drafts 13362, closed without a change on 2026-01-28), and the row takes the rest of it, so that
   the item is as long as it was: "expand", as was said there. Chromium does, and web-platform-tests have it; Firefox has the item shorter. */
static int32_t gap_left(const BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  const GLAY_Unit past = glay_unit_sub(b->top, b->room, NULL);
  GLAY_Unit from, to, start, end;
  if (!b->any) {
    return glay_unit_to_raw(b->more); /* it began this fragment, and goes on to begin the next */
  }
  if (b->single || !at->row || glay_unit_cmp(past, glay_unit_zero()) <= 0) {
    return 0;
  }
  for (size_t i = 0, n = b->record->kind->count(b->record->picture); i < n; i++) {
    const GLAY_RowFacts is = facts_of(b, i);
    if (is.rows > 1 && is.row < at->row && is.row + is.rows > at->row) {
      row_at(b, at->flow, at->row - 1, &from, &to);
      row_at(b, at->flow, at->row, &start, &end);
      return glay_unit_to_raw(glay_unit_max_of(glay_unit_min_of(past, glay_unit_sub(start, to, NULL)), glay_unit_zero()));
    }
  }
  return 0;
}

/* ---- flows that items cross ---- */

/* The flows of the item that is the row `row` of flow `flow`. */
static void crossed(const GLAY_FlexBreak * b, size_t flow, size_t row, size_t * item, size_t * from, size_t * count) {
  *item = row_item(b, flow, row, false, 0);
  b->record->kind->crosses(b->record->picture, *item, from, count);
}

static size_t row_in(const GLAY_FlexBreak * b, size_t item, size_t flow) {
  return b->record->kind->row_in(b->record->picture, item, flow);
}

/* The flows as the fragment begins them, and nothing of them placed. */
static void lanes_begin(GLAY_FlexBreak * b) {
  for (size_t i = 0; i < flows_of(b); i++) {
    LaneState * n = &b->lanes[i];
    const uint32_t limit = n->limit;
    const GLAY_BreakAppeal appeal = n->limit_appeal;
    GLAY_BreakPoint * in = n->limit_in;
    glay_break_point_unref(n->best_in);
    memset(n, 0, sizeof *n);
    n->at = SIZE_MAX;
    n->row = (uint32_t)rows_of(b, i);
    n->limit = limit;
    n->limit_appeal = appeal;
    n->limit_in = in;
  }
  for (size_t i = 0; i < b->flow_count; i++) {
    const FlowAt * at = &b->flows[i];
    LaneState * n = &b->lanes[at->flow];
    n->at = i;
    n->from = *at;
    n->row = at->row;
    n->resumed = b->continued || at->row || at->begun || at->at;
    n->end = glay_unit_from_raw(at->begun ? 0 : at->at, NULL);
  }
  b->swept = 0;
}

/* The flows of the current row stop before it, or in it, as `at` says of the current one. */
static void lanes_stop(GLAY_FlexBreak * b, FlowAt at) {
  size_t item, from, count;
  crossed(b, at.flow, at.row, &item, &from, &count);
  for (size_t i = from; i < from + count; i++) {
    LaneState * n = &b->lanes[i];
    if (n->at != SIZE_MAX && !n->stopped) {
      FlowAt * to = &b->flows[n->at];
      *to = at;
      to->flow = (uint32_t)i;
      to->row = (uint32_t)row_in(b, item, i);
      n->stopped = true;
    }
  }
}

/* Whether a flow of the current row passed a better point than a break of `appeal` here: then the walk begins again, to stop there. */
static bool lanes_back(GLAY_FlexBreak * b, size_t flow, size_t row, GLAY_BreakAppeal appeal) {
  size_t item, from, count;
  bool back = false;
  crossed(b, flow, row, &item, &from, &count);
  for (size_t i = from; i < from + count; i++) {
    LaneState * n = &b->lanes[i];
    if (!n->stopped && n->has_best && glay__break_better(n->best, appeal) && n->best_row < n->limit) {
      n->limit = n->best_row;
      n->limit_appeal = n->best;
      glay_break_point_unref(n->limit_in);
      n->limit_in = n->best_in ? glay_break_point_ref(n->best_in) : NULL;
      back = true;
    }
  }
  if (back) {
    take_back(b, b->base_placed, b->base_open, b->base_rows);
    b->child = b->base_child;
    b->end = b->base_end;
    b->most_over = b->base_over;
    b->took = GLAY_BREAK_APPEAL_PERFECT;
    b->forced = b->leads = b->blocked = b->first_blocked = b->bare = false;
    memset(&b->wish, 0, sizeof b->wish);
    memset(&b->last, 0, sizeof b->last);
    for (size_t i = 0; i < b->flow_count; i++) {
      /* (the token's records, which lanes_stop() wrote over) */
      b->flows[i] = b->lanes[b->flows[i].flow].from;
    }
    lanes_begin(b);
  }
  return back;
}

/* The flow stops: at its row `row`, which goes on as `at` says. */
static void stop(GLAY_ModeStep * step, BlockLocal * l, FlowAt at, GLAY_BreakAppeal appeal, bool forced, GLAY_BreakPoint * inner) {
  GLAY_FlexBreak * b = l->flex_break;
  const int32_t up = b->flows[b->flow].up;
  if (!several(b)) {
    appeal = forced ? appeal : appeal_over(b, at.row, appeal);
    glay__block_break_took(glay_step_space(step), l, appeal, forced, inner);
  }
  else if (b->across) {
    if (!forced && lanes_back(b, at.flow, at.row, appeal)) {
      b->stage = NEXT_FLOW;
      return;
    }
    b->took = appeal < b->took ? appeal : b->took;
  }
  else {
    if (!forced && b->has_best && glay__break_better(b->best, appeal)) {
      /* Flows side by side break apart from each other, so each goes back to its own best point. */
      take_back(b, b->best_placed, b->best_open, b->best_rows);
      at = (FlowAt){at.flow, b->best_row, 0, 0, 0, 0, 0, 0};
      b->at = b->best_end;
      appeal = b->best;
    }
    b->took = appeal < b->took ? appeal : b->took;
  }
  b->forced = b->forced || forced;
  {
    const GLAY_Unit past = glay_unit_sub(glay_unit_max_of(b->flow_over, b->begun && !b->single ? b->ruled : glay_unit_zero()), b->room, &l->clamped);
    at.over = glay_unit_to_raw(glay_unit_max_of(past, glay_unit_zero()));
  }
  at.up = at.begun ? up : 0;
  b->end = glay_unit_max_of(b->end, b->at);
  if (b->across) {
    lanes_stop(b, at);
  }
  else {
    b->later[b->later_count++] = at;
    b->flow++;
  }
  b->stage = NEXT_FLOW;
}

/* How good a break before the current row is. Between two lines one that is avoided is taken all the same where no better one was passed in the
   container and something in the second that no break divides crosses the end (`past`: it begins there instead): neither pinned browser moves the
   container for that, as they move a column. A grid's rows are taken apart so in either case. */
static GLAY_BreakAppeal appeal_before(BlockLocal * l, bool past) {
  const GLAY_FlexBreak * b = l->flex_break;
  l->brk.avoided = l->brk.avoided || b->avoid;
  if (!b->avoid || (!b->single && !(past && !glay__block_break_grid(l->box)) && !(l->brk.passed && l->brk.best_appeal > GLAY_BREAK_APPEAL_AVOIDED))) {
    return GLAY_BREAK_APPEAL_PERFECT;
  }
  return GLAY_BREAK_APPEAL_AVOIDED;
}

/* Whether a point in the item of the current row may be gone back to. Lines side by side go back to their own points alone. Neither pinned
   browser goes back into a line where the break after it is avoided. */
static bool points_in(const GLAY_FlexBreak * b) {
  const FlowAt * at = &b->flows[b->flow];
  return !several(b) && (b->single || at->row + 1 == rows_of(b, at->flow));
}

/* A break point was passed: before the current row. */
static void passed(BlockLocal * l, uint32_t row) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakAppeal appeal = appeal_over(b, row, b->avoid ? GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT);
  if (!b->any || b->begun) {
    return;
  }
  if (!several(b)) {
    glay__block_break_passed(l, row, appeal, NULL);
  }
  else if (b->across) {
    size_t item, from, count;
    crossed(b, b->flows[b->flow].flow, row, &item, &from, &count);
    for (size_t i = from; i < from + count; i++) {
      LaneState * n = &b->lanes[i];
      if (n->any && (!n->has_best || appeal >= n->best)) {
        n->has_best = true;
        n->best = appeal;
        n->best_row = (uint32_t)row_in(b, item, i);
        glay_break_point_unref(n->best_in);
        n->best_in = NULL;
      }
    }
  }
  else if (!b->has_best || appeal >= b->best) {
    b->has_best = true;
    b->best = appeal;
    b->best_row = row;
    b->best_placed = b->placed_count;
    b->best_open = b->open_count;
    b->best_rows = b->row_count;
    b->best_end = b->at;
  }
}

static void wish_add(GLAY_BreakWish * all, const GLAY_BreakWish * w) {
  all->force |= w->force;
  all->avoid |= w->avoid;
  all->side = w->side ? w->side : all->side;
}

/* A break point was passed inside the current row's item: every lane it is in may go back to it, and stops in the item there. An item
   beside it in no lane of its own has no such point, so this is for the walk of lanes alone, where a row is one item. */
static void passed_in_lanes(BlockLocal * l, uint32_t row, GLAY_BreakPoint * inner) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakAppeal appeal = glay_break_point_appeal(inner);
  size_t item, from, count;
  crossed(b, b->flows[b->flow].flow, row, &item, &from, &count);
  for (size_t i = from; i < from + count; i++) {
    LaneState * n = &b->lanes[i];
    if (n->at != SIZE_MAX && (!n->has_best || appeal >= n->best)) {
      n->has_best = true;
      n->best = appeal;
      n->best_row = (uint32_t)row_in(b, item, i);
      glay_break_point_unref(n->best_in);
      n->best_in = glay_break_point_ref(inner);
    }
  }
}

static GLAY_BreakWish wish_above(BlockLocal * l, size_t flow, size_t row, bool upper, bool lower);

/* Whether a break after `item` is avoided in one of the lanes it is in: then the points in it are wanted, to go back to. */
static bool avoided_after(BlockLocal * l, size_t item, uint32_t kind) {
  const GLAY_FlexBreak * b = l->flex_break;
  size_t from, count;
  b->record->kind->crosses(b->record->picture, item, &from, &count);
  for (size_t i = from; i < from + count; i++) {
    const size_t next = row_in(b, item, i) + 1;
    if (next < rows_of(b, i) && (wish_above(l, i, next, true, true).avoid & GLAY_FRAGMENTATION_BIT(kind))) {
      return true;
    }
  }
  return false;
}

/* What the break values that meet above row `row` ask for: by where the items lie, also in a reversed container (both pinned browsers). */
static GLAY_BreakWish wish_in(BlockLocal * l, size_t flow, size_t row, bool upper, bool lower) {
  const GLAY_FlexBreak * b = l->flex_break;
  GLAY_BreakWish all = {0, 0, 0};
  for (int side = 0; side < 2; side++) {
    const size_t at = side ? row : row - 1;
    if (!(side ? lower : upper)) {
      continue;
    }
    for (size_t i = 0, n = row_items(b, flow, at, !side); i < n; i++) {
      const GLAY_RowFacts is = facts_of(b, row_item(b, flow, at, !side, i));
      GLAY_BreakWish w;
      if (is.out) {
        continue;
      }
      w = glay__break_wish_at(l->data->props, &l->flow, &l->brk.within, is.box, side == 0);
      wish_add(&all, &w);
    }
  }
  return all;
}

/* The same of an item in several flows: of what meets above it in each. */
static GLAY_BreakWish wish_above(BlockLocal * l, size_t flow, size_t row, bool upper, bool lower) {
  const GLAY_FlexBreak * b = l->flex_break;
  GLAY_BreakWish all = {0, 0, 0};
  size_t item, from, count;
  if (!b->across || !lower || row >= rows_of(b, flow)) {
    return wish_in(l, flow, row, upper, lower);
  }
  crossed(b, flow, row, &item, &from, &count);
  for (size_t i = from; i < from + count; i++) {
    const size_t at = row_in(b, item, i);
    const GLAY_BreakWish w = wish_in(l, i, at, upper && at, true);
    wish_add(&all, &w);
  }
  return all;
}

/* Begin the walk of the next flow. */
static void flow_begin(GLAY_FlexBreak * b) {
  const FlowAt * at = &b->flows[b->flow];
  b->begun = at->begun != 0;
  b->more = glay_unit_from_raw(at->more, NULL);
  b->resumed = at->row || at->begun || at->at;
  b->any = b->avoid = b->has_best = false;
  b->flow_over = glay_unit_zero();
  b->ruled = at->begun ? glay_unit_from_raw(at->over, NULL) : glay_unit_zero();
  memset(&b->below, 0, sizeof b->below);
  b->aligned = !at->row && !at->begun && at->at > 0;
  if (at->begun) {
    GLAY_Unit start, end, high;
    row_at(b, at->flow, at->row, &start, &end);
    high = glay_unit_add(glay_unit_sub(end, start, NULL), b->more, NULL);
    /* "progress is recorded as a percentage" (CSS Fragmentation 3, 5.1) */
    b->at = glay_unit_neg(glay_unit_to_raw(high) == at->of || at->at >= at->of ? glay_unit_add(high, glay_unit_from_raw(at->at - at->of, NULL), NULL)
                                                                              : glay_unit_mul_div(high, at->at, at->of, GLAY_ROUND_UP, NULL));
  }
  else {
    b->at = glay_unit_from_raw(at->at, NULL);
  }
}

/* Begin the next item that is to be placed, or note that the flows are walked. */
static void lanes_next(GLAY_FlexBreak * b) {
  const size_t all = b->record->kind->count(b->record->picture);
  const GLAY_Unit gap = b->record->kind->between(b->record->picture);
  b->stage = NEXT_FLOW;
  while (b->swept < all) {
    const size_t item = b->record->kind->swept(b->record->picture, b->swept++);
    size_t from, count, lead = SIZE_MAX;
    bool open = false, stopped = false, limited = false;
    GLAY_BreakPoint * in = NULL; /* where this item is to break, for a lane that goes back into it */
    b->record->kind->crosses(b->record->picture, item, &from, &count);
    for (size_t i = from; i < from + count; i++) {
      LaneState * n = &b->lanes[i];
      const size_t row = row_in(b, item, i);
      if (n->at == SIZE_MAX || n->row > row) {
        continue;
      }
      open = true;
      stopped = stopped || n->stopped;
      limited = limited || row > n->limit || (row == n->limit && !n->limit_in);
      in = row == n->limit && n->limit_in ? n->limit_in : in;
      if (lead == SIZE_MAX || row > row_in(b, item, lead)) {
        lead = i;
      }
    }
    if (!open) {
      continue;
    }
    if (limited || stopped) {
      for (size_t i = from; i < from + count; i++) {
        LaneState * n = &b->lanes[i];
        if (n->at == SIZE_MAX || n->stopped) {
          continue;
        }
        const size_t row = row_in(b, item, i);
        if (row >= n->limit && !(row == n->limit && n->limit_in)) {
          b->took = n->limit_appeal < b->took ? n->limit_appeal : b->took;
          b->end = glay_unit_max_of(b->end, b->room);
        }
        b->flows[n->at] = (FlowAt){(uint32_t)i, (uint32_t)row, 0, 0, 0, 0, 0, 0};
        n->stopped = true;
      }
      continue;
    }
    b->flow = b->lanes[lead].at;
    b->flows[b->flow] = b->lanes[lead].from;
    b->flows[b->flow].row = (uint32_t)row_in(b, item, lead);
    if (b->flows[b->flow].row != b->lanes[lead].from.row) {
      b->flows[b->flow].begun = 0; /* (the token's record is of its first row here) */
      b->flows[b->flow].at = b->flows[b->flow].of = b->flows[b->flow].over = b->flows[b->flow].more = 0;
      b->flows[b->flow].up = b->lanes[lead].from.up;
    }
    flow_begin(b);
    if (!b->begun) {
      /* It is after what is before it in each of its flows, as they are here, and as far past that as in the picture. */
      GLAY_Unit start, end, most = glay_unit_zero(), pictured = glay_unit_zero(), alone = glay_unit_zero();
      bool any = false, first = true, resumed = false;
      row_at(b, lead, b->flows[b->flow].row, &start, &end);
      for (size_t i = from; i < from + count; i++) {
        const LaneState * n = &b->lanes[i];
        if (n->at == SIZE_MAX) {
          continue;
        }
        resumed = resumed || n->resumed;
        if (n->any) {
          const GLAY_Unit here = glay_unit_sub(glay_unit_add(n->end, gap, NULL), glay_unit_from_raw(n->from.up, NULL), NULL);
          const GLAY_Unit there = glay_unit_add(n->pictured, gap, NULL);
          most = any ? glay_unit_max_of(most, here) : here;
          pictured = any ? glay_unit_max_of(pictured, there) : there;
          any = true;
        }
        else if (n->resumed) {
          alone = first ? n->end : glay_unit_max_of(alone, n->end);
          first = false;
        }
      }
      if (any) {
        b->at = glay_unit_add(most, glay_unit_sub(start, pictured, NULL), NULL);
        b->at = first ? b->at : glay_unit_max_of(b->at, alone);
      }
      else {
        b->at = resumed ? alone : start;
      }
      b->any = any;
      b->resumed = b->resumed || resumed;
    }
    for (size_t i = from; i < from + count; i++) {
      const LaneState * n = &b->lanes[i];
      if (n->at != SIZE_MAX) {
        b->any = b->any || n->any;
        b->flow_over = glay_unit_max_of(b->flow_over, n->flow_over);
        wish_add(&b->below, &n->below);
      }
    }
    if (in) {
      glay_break_point_unref(b->back);
      b->back = glay_break_point_ref(in);
    }
    b->stage = NEXT_ROW;
    return;
  }
  b->later_count = 0;
  for (size_t i = 0; i < flows_of(b); i++) {
    const LaneState * n = &b->lanes[i];
    if (n->at != SIZE_MAX && n->stopped) {
      b->later[b->later_count++] = b->flows[n->at];
    }
  }
  b->flow = b->flow_count;
  b->stage = SPANS_END;
}

/* The current row is placed: its flows go on from it. */
static void lanes_past(GLAY_FlexBreak * b) {
  size_t item, from, count;
  GLAY_Unit start, end;
  const size_t flow = b->flows[b->flow].flow, at_row = b->flows[b->flow].row;
  crossed(b, flow, at_row, &item, &from, &count);
  row_at(b, flow, at_row, &start, &end);
  for (size_t i = from; i < from + count; i++) {
    LaneState * n = &b->lanes[i];
    if (n->at == SIZE_MAX) {
      continue;
    }
    n->row = (uint32_t)row_in(b, item, i) + 1;
    n->any = true;
    n->end = b->at;
    n->pictured = end;
    n->flow_over = b->flow_over;
    n->below = b->below;
    n->from.begun = 0;
    n->from.up = 0;
    if (n->row >= rows_of(b, i)) {
      wish_add(&b->last, &b->below);
    }
  }
  b->end = glay_unit_max_of(b->end, b->at);
  b->stage = NEXT_FLOW;
}

/* "discard: Margins adjoining a fragmentation break are always truncated" (CSS Fragmentation 4, 5.2). `auto`, which cuts a block's,
   cuts none here: "we will not truncate margins at any break when aligning globally" (csswg-drafts 6812, resolved). */
static bool discards(const BlockLocal * l, const GLAY_Box * box) {
  const GMARK_CSS_Value * v = glay_box_anonymous(box) && !glay__table_wrapper(box) ? NULL
      : gmark_css_computed_root(glay__block_style_of(box), l->data->props->margin_break);
  return v && glay__is_keyword(v, "discard");
}

/* ---- items over several rows ---- */

static GLAY_Result answer(GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out, GLAY_Error * error);

/* ---- rows that are shared with a subgrid (CSS Grid 2, #subgrids; subgrid.h) ---- */

/* A row has one break, whoever's items are in it. The subgrid is asked at the first of its rows that is here, and places those that it
   can. The rows are then placed one after another, each as long as it is in the subgrid too; one that is longer here than the subgrid
   had it is told to it, and it is asked again with that. Rows grow at a break only, so that is seldom, and at most once a row. */

/* Which of its rows are here; NULL: it shares none, or nothing of it is here. */
static const GLAY_SubgridRows * said_of(const RowItem * k) {
  return k->is.shares && k->result ? glay__fragment_rows(glay_layout_result_fragment(k->result)) : NULL;
}

/* Where row `row` is among those; NULL: it is none of them. */
static const GLAY_SubgridRow * said_row(const RowItem * k, const GLAY_SubgridRows * said, size_t row, bool * last) {
  const size_t first = said ? k->is.row + said->from : 0;
  if (!said || row < first || row - first >= said->count || row - k->is.row >= said->own) {
    return NULL;
  }
  *last = row - first + 1 == said->count;
  return &said->at[row - first];
}

/* The subgrids that are here so far: those of earlier rows, and those that begin in this one. */
static RowItem * share_at(GLAY_FlexBreak * b, size_t index) {
  RowItem * k = index < b->span_count ? &b->spans[index] : &b->here[index - b->span_count];
  return k->is.shares ? k : NULL;
}

static void row_lines(const GLAY_FlexBreak * b, size_t row, int64_t * above, int64_t * below) {
  *above = *below = 0;
  if (b->record->kind->lines) {
    b->record->kind->lines(b->record->picture, row, above, below);
  }
}

/* A row as the subgrid `k` is told of it. */
static GLAY_SubgridRow line_row(const GLAY_FlexBreak * b, const RowItem * k, size_t row, bool began, GLAY_Unit top, GLAY_Unit low) {
  int64_t above, below;
  const int64_t from = glay_unit_to_raw(k->top);
  row_lines(b, row, &above, &below);
  return (GLAY_SubgridRow){began ? 0 : glay_unit_to_raw(top) - above - from, glay_unit_to_raw(low) + below - from, 0};
}

/* Where a row that ends at `low` and took `more` of a gap ends in the subgrid `k`: it takes that only where an item of its own is over the gap,
   as Chromium has it (no text says; Firefox has every row without it). */
static GLAY_Unit shared_low(BlockLocal * l, const RowItem * k, size_t row, GLAY_Unit low, GLAY_Unit more) {
  bool last = false;
  const GLAY_SubgridRow * at = said_row(k, said_of(k), row, &last);
  return glay_unit_add(glay_unit_sub(low, more, &l->clamped), glay_unit_from_raw(at ? at->more : 0, NULL), &l->clamped);
}

/* Whether the subgrid `k`, of the answer `said`, breaks by itself where the last row it shares is. */
static bool ends_alone(const RowItem * k, const GLAY_SubgridRows * said) {
  return said && k->is.rows >= said->own;
}

/* Where its own rows end then. */
static GLAY_Unit alone_low(BlockLocal * l, const RowItem * k, const GLAY_SubgridRows * said) {
  const GLAY_SubgridRow * at = &said->at[said->count - 1];
  return glay_unit_add(k->top, glay_unit_from_raw(at->end + at->more, NULL), &l->clamped);
}

/* Whether that row goes on in the subgrid too: not where only what it took is past the end. */
static bool shared_on(BlockLocal * l, const RowItem * k, size_t row, GLAY_Unit low, GLAY_Unit more) {
  return glay_unit_cmp(more, glay_unit_zero()) == 0 || glay_unit_cmp(shared_low(l, k, row, low, more), l->flex_break->room) > 0;
}

/* What the subgrid is to be told: the rows placed so far, with the current one if that is `open`. `*out` is NULL where it is not at
   the same rows as the container. From its row `own` on it is told of none. */
static GLAY_Result told_rows(BlockLocal * l, const RowItem * k, bool open, uint32_t own, GLAY_SubgridRows ** out, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_SubgridRows * said = said_of(k);
  const size_t last = k->is.row + k->is.rows - 1, now = open ? b->flows[b->flow].row : 0;
  size_t first = 0, count = 0;
  GLAY_SubgridRows * r;
  *out = NULL;
  while (first < b->row_count && b->rows[first].row < k->is.row) {
    first++;
  }
  count = b->row_count - first;
  while (count && (b->rows[first + count - 1].row > last || b->rows[first + count - 1].row - k->is.row >= own)) {
    count--;
  }
  if (!said || !(count + open) || (count ? b->rows[first].row : now) != k->is.row + said->from) {
    return GLAY_OK;
  }
  if (!(r = glay__subgrid_rows_create(l->allocator, (uint32_t)(count + open)))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a subgrid", NULL);
  }
  r->from = said->from;
  for (size_t i = 0; i < count; i++) {
    const Row * at = &b->rows[first + i];
    r->at[i] = line_row(b, k, at->row, at->began, at->top, glay_unit_sub(at->low, at->more, &l->clamped));
    r->on = at->on && shared_on(l, k, at->row, at->low, at->more);
  }
  if (open) {
    r->at[count] = line_row(b, k, now, b->begun, b->top, glay_unit_sub(b->bottom, took(b), &l->clamped));
    r->on = b->goes_on && shared_on(l, k, now, b->bottom, took(b));
  }
  r->own = own;
  r->ends = own == UINT32_MAX && (r->on || (!open && k->is.row + said->from + count <= last));
  *out = r;
  return GLAY_OK;
}

/* Ask the subgrid with those rows, of which this takes the reference. */
static GLAY_Result ask_told(GLAY_ModeStep * step, BlockLocal * l, const void * in, RowItem * k, GLAY_SubgridRows * rows, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  if (rows) {
    item_space(step, l, in, k, glay_unit_zero());
    b->tell = glay__subgrid_with_rows(l->allocator, b->space.subgrid, rows);
    glay__subgrid_rows_unref(rows);
    if (!b->tell) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a subgrid", NULL);
    }
  }
  ask(step, l, in, k, glay_unit_zero());
  return GLAY_OK;
}

/* The current row's end is known: tell it the subgrids that have it elsewhere. */
static GLAY_Result row_sync(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const size_t row = b->flows[b->flow].row;
  for (; b->sync_at < b->span_count + b->here_count; b->sync_at++) {
    RowItem * k = share_at(b, b->sync_at);
    const GLAY_SubgridRow * at;
    GLAY_SubgridRows * rows;
    bool last = false;
    GLAY_Result r;
    if (b->asked) {
      GLAY_LayoutResult * res;
      if ((r = answer(step, l, &res, error)) != GLAY_OK) {
        return r;
      }
      glay_layout_result_unref(k->result);
      k->result = glay_layout_result_ref(res);
      continue;
    }
    /* What a row of one took that the other did not leaves the next rows of both where their own end (Chromium; no text says). */
    uint32_t own = k && k->result && said_of(k) ? said_of(k)->own : UINT32_MAX;
    bool parts = false;
    at = k ? said_row(k, said_of(k), row, &last) : NULL;
    if (at && at->more != glay_unit_to_raw(took(b)) && row + 1 < k->is.row + k->is.rows && own > row + 1 - k->is.row) {
      own = (uint32_t)(row + 1 - k->is.row);
      parts = true;
    }
    if (!at || (!parts &&
        at->end == line_row(b, k, row, b->begun, b->top, glay_unit_sub(b->bottom, took(b), &l->clamped)).end && (last && said_of(k)->on) == (b->goes_on && shared_on(l, k, row, b->bottom, took(b))))) {
      continue;
    }
    if ((r = told_rows(l, k, true, own, &rows, error)) != GLAY_OK) {
      return r;
    }
    if (rows) {
      *asked = true;
      return ask_told(step, l, in, k, rows, error);
    }
  }
  return GLAY_OK;
}

static bool rows_shared(const GLAY_FlexBreak * b) {
  return b->record->kind->shared && b->record->kind->shared(b->record->picture);
}

/* In a subgrid: what its parent says of row `row`. */
static void row_told(const GLAY_ConstraintSpace * space, BlockLocal * l, size_t row, GLAY_Unit * start) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_SubgridRows * told = rows_shared(b) && space->subgrid ? space->subgrid->rows : NULL;
  const GLAY_SubgridRow * at = NULL;
  int64_t above, below;
  b->has_low = b->low_on = b->low_ends = false;
  b->lost = glay_unit_zero();
  if (told && told->own < b->own) {
    b->own = told->own;
  }
  if (!rows_shared(b) || row >= b->own) {
    return;
  }
  row_lines(b, row, &above, &below);
  if (told && row >= told->from) {
    row -= told->from;
    b->low_ends = row >= told->count && told->ends;
    at = row < told->count ? &told->at[row] : NULL;
  }
  if (l->brk.from && !b->any && !b->begun && glay_unit_cmp(b->at, glay_unit_zero()) == 0 && (!at || at->start <= 0)) {
    /* After a break it is as high as it was, whatever a wider gap of its own has inside the parent's row, or a narrower one above it (both
       browsers). */
    b->lost = glay_unit_from_raw(above + (at ? at->start : 0), NULL);
    if (glay_unit_cmp(b->lost, glay_unit_zero()) != 0) {
      b->own = b->flows[b->flow].row + 1; /* the rows after it are as far from it as its own gaps are (Chromium) */
    }
  }
  else if (at) {
    *start = glay_unit_sub(glay_unit_from_raw(at->start + above, NULL), glay__block_content_block_start(l), &l->clamped);
  }
  if (at) {
    b->has_low = true;
    b->low_on = told->on && row + 1 == told->count;
    b->low = glay_unit_sub(glay_unit_from_raw(at->end - below, NULL), glay__block_content_block_start(l), &l->clamped);
    b->low = glay_unit_add(b->low, took(b), &l->clamped);
  }
}

/* A row of a subgrid whose gap is narrower than its parent's starts above that row, and there may be room for its start alone. It begins here,
   and the subgrid breaks by itself from it on (Chromium). */
static void row_early(BlockLocal * l, size_t row) {
  GLAY_FlexBreak * b = l->flex_break;
  int64_t above, below;
  if (!rows_shared(b) || row >= b->own || b->begun || !b->any || b->has_low || glay_unit_cmp(b->top, b->room) >= 0) {
    return;
  }
  row_lines(b, row, &above, &below);
  if (above < 0 && glay_unit_cmp(glay_unit_sub(b->top, glay_unit_from_raw(above, NULL), &l->clamped), b->room) >= 0) {
    b->low_ends = false;
    b->own = (uint32_t)row;
  }
}

/* The other way round, row `row` starts past the end though its parent's row begins here: the subgrid alone breaks before it (Chromium). */
static void row_late(BlockLocal * l, size_t row) {
  GLAY_FlexBreak * b = l->flex_break;
  int64_t above, below;
  if (!rows_shared(b) || row >= b->own) {
    return;
  }
  row_lines(b, row, &above, &below);
  if (above > 0 && glay_unit_cmp(glay_unit_sub(b->top, glay_unit_from_raw(above, NULL), &l->clamped), b->room) < 0) {
    b->own = (uint32_t)row;
  }
}

/* A row of a subgrid whose gap is narrower than its parent's ends below that row, and may alone be past the end of the fragmentainer. It goes
   on, and the subgrid breaks by itself from it on (Chromium). */
static void row_alone(BlockLocal * l, size_t row) {
  GLAY_FlexBreak * b = l->flex_break;
  int64_t above, below;
  if (!rows_shared(b) || row >= b->own || glay_unit_cmp(b->bottom, b->room) <= 0) {
    return;
  }
  row_lines(b, row, &above, &below);
  if (below < 0 && glay_unit_cmp(glay_unit_add(b->bottom, glay_unit_from_raw(below, NULL), &l->clamped), b->room) <= 0) {
    b->goes_on = true;
    b->own = (uint32_t)row;
  }
}

GLAY_Result glay__rows_shared_here(BlockLocal * l, GLAY_SubgridRows ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  const int64_t content = glay_unit_to_raw(glay__block_content_block_start(l));
  *out = NULL;
  if (!b->record->kind->shared || !b->record->kind->shared(b->record->picture) || !b->row_count) {
    return GLAY_OK;
  }
  GLAY_SubgridRows * r = glay__subgrid_rows_create(l->allocator, (uint32_t)b->row_count);
  if (!r) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a subgrid", NULL);
  }
  r->from = b->rows[0].row;
  for (size_t i = 0; i < b->row_count; i++) {
    const Row * at = &b->rows[i];
    int64_t above, below;
    row_lines(b, at->row, &above, &below);
    r->at[i].start = at->began ? 0 : glay_unit_to_raw(at->top) - above + content;
    r->at[i].end = glay_unit_to_raw(glay_unit_sub(at->low, at->more, &l->clamped)) + below + content;
    r->at[i].more = glay_unit_to_raw(at->more);
    r->on = at->on;
  }
  r->ends = b->later_count != 0;
  r->own = b->own;
  *out = r;
  return GLAY_OK;
}

/* One of them is known as far as its first row here is: it is placed when all of its rows here are. */
static GLAY_Result span_add(BlockLocal * l, const RowItem * k, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  RowItem * list = (RowItem *)grown(l->allocator, b->spans, b->span_count, &b->span_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->spans = list;
  list[b->span_count] = *k;
  list[b->span_count].avoids = !glay_box_anonymous(k->is.box) &&
      (glay__break_inside(l->data->props, glay__block_style_of(k->is.box)) & GLAY_FRAGMENTATION_BIT(l->brk.within.kind));
  if (k->result) {
    glay_layout_result_ref(k->result);
  }
  b->span_count++;
  return GLAY_OK;
}

/* How high one is to be here, where its last row ends at `end`: down to the end of the fragmentainer where that is further. */
static void span_part(BlockLocal * l, RowItem * k, GLAY_Unit end) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Unit bottom = glay_unit_sub(end, k->is.below, &l->clamped);
  k->on = glay_unit_cmp(end, b->room) > 0;
  k->part = glay_unit_max_of(glay_unit_sub(bottom, k->top, &l->clamped), glay_unit_zero());
  if (k->on) {
    /* (By the least there is past it, so that it goes on as its rows do.) */
    k->part = glay_unit_max_of(k->part, glay_unit_add(glay_unit_sub(b->room, k->top, &l->clamped), glay_unit_from_raw(1, NULL), &l->clamped));
  }
}

/* Where the last row of one ends if nothing makes the rows longer, `at` being where row `row` begins. */
static GLAY_Unit span_end(const BlockLocal * l, const RowItem * k, size_t row, GLAY_Unit at) {
  const GLAY_FlexBreak * b = l->flex_break;
  GLAY_Unit from, to, start, end;
  row_at(b, 0, row, &from, &to);
  row_at(b, 0, k->is.row + k->is.rows - 1, &start, &end);
  return glay_unit_add(at, glay_unit_add(glay_unit_sub(end, from, NULL), b->more, NULL), NULL);
}

static uint32_t child_item(const BlockLocal * l, size_t child) {
  size_t size = 0;
  const char * data = (const char *)glay_break_token_data(l->brk.from, &size);
  FlexBreakData head;
  uint32_t item;
  memcpy(&head, data, sizeof head);
  memcpy(&item, data + sizeof head + head.flows * sizeof(FlowAt) + child * sizeof item, sizeof item);
  return item;
}

/* The answer to a question that is not a row's. */
static GLAY_Result answer(GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_LayoutResult * res = (GLAY_LayoutResult *)glay__mutable(glay_step_child_layout(step));
  l->flex_break->asked = false;
  glay__subgrid_unref(l->flex_break->tell);
  l->flex_break->tell = NULL;
  if (!res) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "An item of a container that breaks answered with no layout", NULL);
  }
  glay__block_flex_absorb(l, glay_layout_result_deps(res));
  *out = res;
  return GLAY_OK;
}

/* Where the picture let item `item` go (GLAY_ContextOptions::release_pages), it is laid out again, as the picture laid it, before
   the walk reads its layout: `*asked` when it has to be asked. */
static GLAY_Result load(GLAY_ModeStep * step, BlockLocal * l, const void * in, size_t item, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_RowKind * kind = b->record->kind;
  if (!kind->held || kind->held(b->record->picture, item)) {
    return GLAY_OK;
  }
  if (b->loading) {
    GLAY_LayoutResult * res = (GLAY_LayoutResult *)glay__mutable(glay_step_child_layout(step));
    b->loading = false;
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An item of a container that breaks answered with no layout", NULL);
    }
    glay__block_flex_absorb(l, glay_layout_result_deps(res));
    if (!kind->take(b->record->picture, item, res)) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An item of a grid laid again for its page is not as it was", NULL);
    }
    return GLAY_OK;
  }
  kind->space(step, l, in, b->record->picture, item, &b->space);
  glay_step_layout(step, facts_of(b, item).box, &b->space);
  b->loading = true;
  *asked = true;
  return GLAY_OK;
}

/* The items that begin in the current row. */
static GLAY_Result row_load(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0, n = row_items(b, at->flow, at->row, false); r == GLAY_OK && !*asked && i < n; i++) {
    r = load(step, l, in, row_item(b, at->flow, at->row, false, i), asked, error);
  }
  return r;
}

/* Those that go on from the fragment before, which are first among the token's children after what overflows. */
static GLAY_Result spans_on(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakToken * from = l->brk.from;
  const size_t children = from ? glay_break_token_child_count(from) : 0;
  const FlowAt * at = &b->flows[b->flow];
  for (; b->child < children; b->child++) {
    const GLAY_BreakToken * t = glay_break_token_child(from, b->child);
    const char * feature, * at_step;
    GLAY_Unit start, end;
    GLAY_Result r;
    RowItem k;
    memset(&k, 0, sizeof k);
    k.item = child_item(l, b->child);
    k.is = facts_of(b, k.item);
    if (!spans(&k)) {
      break;
    }
    if (!b->asked) {
      if ((r = load(step, l, in, k.item, asked, error)) != GLAY_OK || *asked) {
        return r;
      }
      k.is = facts_of(b, k.item);
    }
    if (glay_break_token_before(t)) {
      row_at(b, 0, at->row, &start, &end);
      k.natural = glay_unit_add(b->at, glay_unit_sub(k.is.start, start, &l->clamped), &l->clamped);
      k.top = glay_unit_max_of(k.natural, glay_unit_zero());
    }
    else {
      k.from = t;
    }
    span_part(l, &k, span_end(l, &k, at->row, b->at));
    if (b->asked) {
      GLAY_LayoutResult * res;
      if ((r = answer(step, l, &res, error)) != GLAY_OK) {
        return r;
      }
      k.result = res;
    }
    else if (!k.from && glay_unit_cmp(k.top, b->room) >= 0) {
      k.waits = true;
    }
    else if (glay__block_break_divides(l, k.is.box, &feature, &at_step)) {
      ask(step, l, in, &k, glay_unit_zero());
      *asked = true;
      return GLAY_OK;
    }
    else {
      k.top = k.from ? glay_unit_neg(glay_break_token_consumed_block_size(t)) : k.top;
      k.result = k.is.result;
    }
    if ((r = span_add(l, &k, error)) != GLAY_OK) {
      return r;
    }
  }
  b->stage = NEXT_ROW;
  return GLAY_OK;
}

/* Whether the item over several rows of grid lanes is over although its rows are not: the break is before one of them, with nothing of
   that row here, and the item is as long as it was before anything moved the rows to come. Those push nothing into a fragment they are
   not in, as Chromium and web-platform-tests have it (CSS Grid 3 has the grid axis break "more like" a grid and says no more; a grid's
   item goes on to where its rows end). `*end` is where it ends. */
static bool ends_before(const BlockLocal * l, const RowItem * k, GLAY_Unit * end) {
  const GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * next = &b->later[0];
  const GLAY_Grid * grid = glay__block_grid(l);
  GLAY_Unit from, to, start, last;
  if (!grid || glay__grid_lanes_axis(grid) != 2 || b->later_count != 1 || next->begun || next->row <= k->is.row || k->from || k->is.shares || !k->result || l->brk.within.endless) {
    return false;
  }
  for (size_t i = b->row_count; i > 0; i--) {
    const Row * at = &b->rows[i - 1];
    if (at->flow == next->flow && at->row + 1 == next->row) {
      row_at(b, at->flow, at->row, &from, &to);
      row_at(b, at->flow, k->is.row + k->is.rows - 1, &start, &last);
      *end = glay_unit_add(at->bottom, glay_unit_sub(last, to, NULL), NULL);
      return glay_unit_cmp(*end, b->room) <= 0;
    }
  }
  return false;
}

/* All rows that are here are placed: so are the items over several of them, each as high as its rows are here. "Do not include items that
   span rows in this decision" (CSS Grid 2, "Sample Fragmentation Algorithm"): what of one is longer overflows them. */
static GLAY_Result spans_end(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  for (; b->span_at < b->span_count; b->span_at++) {
    RowItem * k = &b->spans[b->span_at];
    const size_t last = k->is.row + k->is.rows - 1;
    bool over = !b->later_count || b->later[0].row > last;
    const char * feature, * at_step;
    const bool divides = glay__block_break_divides(l, k->is.box, &feature, &at_step);
    GLAY_Unit end = b->at, whole;
    GLAY_Result r;
    if (!over && ends_before(l, k, &whole)) {
      over = true;
      end = whole;
    }
    if (b->asked) {
      GLAY_LayoutResult * res;
      if ((r = answer(step, l, &res, error)) != GLAY_OK) {
        return r;
      }
      glay_layout_result_unref(k->result);
      k->result = glay_layout_result_ref(res);
    }
    else {
      const GLAY_SubgridRows * said = said_of(k);
      const bool own = ends_alone(k, said);
      if (own) {
        /* It ends where its own rows do. */
        over = !said->on && !said->ends;
        end = over && said->count ? alone_low(l, k, said) : end;
      }
      for (size_t i = own ? 0 : b->row_count; i > 0; i--) {
        const Row * at = &b->rows[i - 1];
        if (at->row == last && k->is.shares && glay_unit_cmp(at->more, glay_unit_zero()) != 0) {
          over = !at->on || !shared_on(l, k, last, at->low, at->more);
          end = over ? shared_low(l, k, last, at->low, at->more) : end;
          break;
        }
        if (at->row == last && over) {
          end = at->bottom;
          break;
        }
      }
      if (!over && !l->brk.within.endless) {
        end = glay_unit_add(glay_unit_max_of(end, b->room), glay_unit_from_raw(1, NULL), &l->clamped);
      }
      if (k->result && divides && k->is.stretches) {
        const GLAY_Unit was = k->part;
        const bool on = k->on;
        span_part(l, k, end);
        /* (Rows that end past the fragmentainer, for what overflows it, have no other fragment.) */
        if (over && k->on) {
          k->on = false;
          k->part = glay_unit_max_of(glay_unit_sub(glay_unit_sub(end, k->is.below, &l->clamped), k->top, &l->clamped), glay_unit_zero());
        }
        GLAY_SubgridRows * rows = NULL;
        if (k->is.shares && (r = told_rows(l, k, false, said ? said->own : UINT32_MAX, &rows, error)) != GLAY_OK) {
          return r;
        }
        if (on != k->on || (!on && glay_unit_cmp(was, k->part) != 0) || (rows && !own && !glay__subgrid_rows_equal(rows, said_of(k)))) {
          *asked = true;
          return ask_told(step, l, in, k, rows, error);
        }
        glay__subgrid_rows_unref(rows);
      }
    }
    if (k->result && !divides) {
      const GLAY_Unit bottom = glay_unit_add(k->top, high_of(l, k->result), &l->clamped);
      k->sliced = l->brk.pages && glay_unit_cmp(bottom, b->room) > 0;
      if (feature && glay_unit_cmp(bottom, b->room) > 0 && (r = glay__block_refusal_add(l->allocator, l, k->is.box, feature, at_step, error)) != GLAY_OK) {
        return r;
      }
    }
    if (k->result && (r = put(l, k->item, k->result, k->top, k->from != NULL, error)) != GLAY_OK) {
      return r;
    }
    if (k->waits || k->sliced) {
      r = mark(l, k->item, k->waits, glay_unit_sub(b->room, k->top, &l->clamped), over, error);
    }
    else {
      const GLAY_BreakToken * t = token_of(k->result);
      r = t ? keep_open(l, k->item, t, over, error) : GLAY_OK;
    }
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* `avoid`, of the current row, is of the break before the container where nothing of that is before the row. */
static void avoid_start(const GLAY_ConstraintSpace * space, BlockLocal * l, uint8_t avoid) {
  GLAY_FlexBreak * b = l->flex_break;
  if (l->brk.from || b->flows[b->flow].row) {
    return;
  }
  l->brk.start_wish.avoid |= l->brk.within.contained ? 0 : avoid;
  /* What alignment leaves before the row is a gap, where a break is allowed whatever is avoided (4.1, class C); in a flex container both
     browsers break the row's text all the same. */
  b->leads_avoid = b->leads_avoid || (!(b->aligned && glay__block_break_grid(l->box)) && (avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind)));
}

/* Whether the item of a column that is the row at `at` has a start margin. */
static bool row_led(const GLAY_FlexBreak * b, const FlowAt * at) {
  return row_items(b, at->flow, at->row, false) && glay_unit_cmp(facts_of(b, row_item(b, at->flow, at->row, false, 0)).above, glay_unit_zero()) > 0;
}

/* Row `row` of the flow is about to be placed: stop before it, or list its items. */
static GLAY_Result row_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  FlowAt * at = &b->flows[b->flow];
  GLAY_Unit start, end;
  size_t n;
  bool as_is = !b->begun, ask_points = false;
  row_at(b, at->flow, at->row, &start, &end);
  b->high = glay_unit_add(glay_unit_sub(end, start, &l->clamped), b->more, &l->clamped);
  as_is = as_is && glay_unit_cmp(b->more, glay_unit_zero()) == 0;
  {
    GLAY_Unit told = b->at;
    row_told(space, l, at->row, &told);
    if (b->has_low && !b->begun) {
      b->at = told;
    }
  }
  b->top = b->at;
  row_early(l, at->row);
  if (b->low_ends && !b->begun && b->any) {
    /* The parent breaks before the row. */
    b->at = stops_before(l);
    stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0, gap_left(l), 0, 0}, GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    return GLAY_OK;
  }
  for (size_t i = 0; i < b->span_count && !b->begun && b->any; i++) {
    /* A subgrid breaks before it. */
    const RowItem * k = &b->spans[i];
    const GLAY_SubgridRows * said = said_of(k);
    if (said && said->ends && at->row - k->is.row < said->own && at->row < k->is.row + k->is.rows && at->row >= k->is.row + said->from + said->count) {
      b->at = stops_before(l);
      stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0, gap_left(l), 0, 0}, glay_layout_result_outputs(k->result)->break_appeal, false, NULL);
      return GLAY_OK;
    }
    as_is = as_is && !(k->is.shares && at->row < k->is.row + k->is.rows);
  }
  as_is = as_is && !b->has_low;
  if (!b->begun && (!b->resumed || b->any || (b->aligned && !l->brk.from))) {
    /* The break before a first row is the container's; one it wraps to is known only here. */
    GLAY_BreakWish w = wish_above(l, at->flow, at->row, at->row != 0, true);
    wish_add(&w, &b->below);
    for (size_t i = 0; i < b->span_count; i++) {
      const RowItem * k = &b->spans[i];
      if (k->result && k->is.row + k->is.rows == at->row) {
        wish_add(&w, &glay_layout_result_outputs(k->result)->break_after);
      }
    }
    avoid_start(space, l, w.avoid);
    b->leads_avoid = b->leads_avoid && !at->row;
    b->avoid = at->row && (w.avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind));
    if (glay__break_wish_here(&l->brk.within, &w)) {
      if (at->row) {
        b->at = stops_before(l);
        b->wish = w;
        stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0, gap_left(l), 0, 0}, GLAY_BREAK_APPEAL_PERFECT, true, NULL);
        return GLAY_OK;
      }
      if (!l->brk.within.contained && glay__block_break_may_move(space, l)) {
        l->brk.start_wish = w;
        l->brk.push = l->brk.exact = true;
        return GLAY_OK;
      }
      if (at->flow && b->single && !l->brk.from && (b->aligned || row_led(b, at))) {
        /* The first item of a later line of a column, and a gap above it: the line breaks there as well (Chromium). */
        b->at = stops_before(l);
        b->wish = w;
        stop(step, l, (FlowAt){at->flow, 0, 0, at->at, 0, 0, 0, 0}, GLAY_BREAK_APPEAL_PERFECT, true, NULL);
        return GLAY_OK;
      }
    }
  }
  if (space->stop_at && !b->begun && glay_break_point_place(space->stop_at) == GLAY_BREAK_BEFORE_ROW && glay_break_point_index(space->stop_at) == at->row && b->any) {
    stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0, gap_left(l), 0, 0}, GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    return GLAY_OK;
  }
  /* (An item of a column lane, whose negative margin lifts its box above where its margin box was placed, begins where
     its box does.) */
  GLAY_Unit begins = b->top;
  if (b->record->kind->across && !b->begun && row_items(b, at->flow, at->row, false) == 1) {
    GLAY_RowFacts facts;
    b->record->kind->facts(b->record->picture, false, b->record->kind->item(b->record->picture, at->flow, at->row, false, 0), &facts);
    if (glay_unit_cmp(facts.above, glay_unit_zero()) < 0) {
      begins = glay_unit_add(b->top, facts.above, &l->clamped);
    }
  }
  if (!b->begun && glay_unit_cmp(begins, b->room) >= 0 && (glay_unit_cmp(b->high, glay_unit_zero()) > 0 || glay_unit_cmp(begins, b->room) > 0) &&
      glay_unit_cmp(glay_unit_add(b->above, b->top, &l->clamped), glay_unit_zero()) > 0) {
    /* It begins past the end of the fragmentainer. What is before it is a gap, which goes, but for the space alignment leaves before
       the first. */
    const bool lead = !at->row;
    row_late(l, at->row);
    glay__block_break_short(l, glay_unit_sub(glay_unit_add(b->top, b->high, &l->clamped), b->room, &l->clamped));
    b->leads = b->leads || lead;
    b->at = b->room;
    stop(step, l, (FlowAt){at->flow, at->row, 0, lead ? glay_unit_to_raw(glay_unit_sub(b->top, b->room, &l->clamped)) : 0, 0, gap_left(l), 0, 0},
        appeal_before(l, true), false, NULL);
    return GLAY_OK;
  }
  here_clear(b);
  n = row_items(b, at->flow, at->row, false);
  for (size_t i = 0; i < n; i++) {
    const size_t children = l->brk.from ? glay_break_token_child_count(l->brk.from) : 0;
    const GLAY_BreakToken * t = b->begun && b->child < children ? glay_break_token_child(l->brk.from, b->child) : NULL;
    GLAY_Unit from;
    GLAY_Unit cut = glay_unit_zero();
    RowItem k, * list;
    memset(&k, 0, sizeof k);
    k.item = row_item(b, at->flow, at->row, false, i);
    k.is = facts_of(b, k.item);
    if (b->begun && spans(&k)) {
      continue; /* spans_on() */
    }
    from = k.is.start;
    if (b->begun) {
      for (size_t c = b->base_child; b->across && c < children; c++) {
        /* (Flows walked together take up their items in another order than the token has them in.) */
        t = glay_break_token_child(l->brk.from, c);
        if (glay_break_token_box(t) == k.is.box) {
          break;
        }
      }
      if (t && glay_break_token_box(t) == k.is.box) {
        b->child++;
        k.from = glay_break_token_before(t) ? NULL : t;
      }
      else {
        k.over = true;
      }
    }
    if (!(b->begun && b->single) && !k.from && !k.over && discards(l, k.is.box) && !b->any && (b->resumed || glay_unit_cmp(b->above, glay_unit_zero()) <= 0) && glay_unit_cmp(k.is.above, glay_unit_zero()) > 0 &&
        glay_unit_cmp(glay_unit_sub(glay_unit_add(b->top, glay_unit_sub(from, start, &l->clamped), &l->clamped), k.is.above, &l->clamped), glay_unit_zero()) <= 0) {
      /* The margin adjoins the break. A line is as high as it was; a column goes up. */
      if (b->single) {
        b->top = glay_unit_sub(start, from, &l->clamped);
      }
      else {
        cut = k.is.above;
      }
    }
    k.natural = glay_unit_add(b->top, glay_unit_sub(from, start, &l->clamped), &l->clamped);
    /* (After an item that repeated its edges a row may begin above the fragment; one that begins it has a margin before it there.) */
    k.top = b->begun || (!b->any && glay_unit_cmp(b->top, glay_unit_zero()) < 0) ? glay_unit_max_of(k.natural, glay_unit_zero()) : k.natural;
    k.top = glay_unit_max_of(glay_unit_sub(k.top, cut, &l->clamped), glay_unit_min_of(k.top, glay_unit_zero()));
    if (k.from) {
      k.top = glay_unit_zero();
    }
    if (spans(&k)) {
      span_part(l, &k, span_end(l, &k, at->row, b->top));
    }
    {
      const char * feature, * at_step;
      const bool divides = glay__block_break_divides(l, k.is.box, &feature, &at_step);
      const GLAY_Unit reach = glay_unit_add(k.top, reach_of(l, k.is.result, divides), &l->clamped);
      /* Where a break after it may turn out to be avoided, the points in the item are wanted, which only it knows. */
      ask_points = divides && n == 1 && points_in(b) && !spans(&k) && !b->span_count && !k.is.out &&
          (at->row + 1 == rows_of(b, at->flow) ||
              (wish_above(l, at->flow, at->row + 1, true, true).avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind)));
      ask_points = ask_points || (divides && b->across && avoided_after(l, k.item, space->fragmentainer.kind));
      as_is = as_is && (glay_unit_cmp(reach, b->room) <= 0 || k.is.out) &&
          !(b->record->forces && asks_inside(l, k.is.box));
      l->brk.needed = glay_unit_max_of(l->brk.needed, glay_unit_add(reach, glay__block_content_block_start(l), &l->clamped));
      if (!divides) {
        l->brk.tallest = glay_unit_max_of(l->brk.tallest, high_of(l, k.is.result));
      }
    }
    list = (RowItem *)grown(l->allocator, b->here, b->here_count, &b->here_cap, sizeof *list, error);
    if (!list) {
      return GLAY_ERR_OOM;
    }
    b->here = list;
    list[b->here_count++] = k;
  }
  for (size_t i = 0; i < b->here_count; i++) {
    as_is = as_is && !b->here[i].is.shares && !grid_moved(l, &b->here[i].is, b->here[i].is.result, b->here[i].top);
  }
  as_is = as_is && glay_unit_cmp(glay_unit_add(b->top, b->high, &l->clamped), b->room) <= 0;
  l->brk.exact = l->brk.exact || !as_is;
  if (as_is && !ask_points && !(b->across && b->back) && !(space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_INSIDE_CHILD && glay_break_point_index(space->stop_at) == at->row)) {
    /* All of it has room. */
    passed(l, at->row);
    GLAY_Result r;
    for (size_t i = 0; i < b->here_count; i++) {
      RowItem * k = &b->here[i];
      if (spans(k)) {
        k->result = glay_layout_result_ref(k->is.result);
        r = span_add(l, k, error);
      }
      else {
        r = put(l, k->item, k->is.result, k->top, k->from != NULL, error);
      }
      if (r != GLAY_OK) {
        return r;
      }
    }
    b->at = glay_unit_add(b->top, b->high, &l->clamped);
    memset(&b->below, 0, sizeof b->below);
    if ((r = put_row(l, b->at, b->at, false, error)) != GLAY_OK) {
      return r;
    }
    b->goes_on = false;
    here_clear(b);
    b->stage = DONE; /* (of the row) */
    return GLAY_OK;
  }
  b->bottom = b->has_low ? b->low : glay_unit_add(b->top, b->high, &l->clamped);
  b->stage = ASK;
  return GLAY_OK;
}

/* An item that begins here has no room for anything of it. True: it begins in the next fragment, and the row stays. */
static bool no_room(GLAY_ModeStep * step, BlockLocal * l, RowItem * k) {
  GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  GLAY_Unit lead = glay_unit_zero();
  glay_layout_result_unref(k->result);
  k->result = NULL;
  if (spaced(step, l, k) || (!b->single && !may_stop(step, l)) || (b->begun && spans(k))) { /* (a line that nothing is before gains nothing by going) */
    b->bare = b->bare || (!b->begun && !spaced(step, l, k));
    k->waits = true;
    return true;
  }
  /* The row goes. A column item's margin stays before the break as far as it has room there (csswg-drafts 6812: "we will not truncate
     margins at any break when aligning globally"). */
  if (b->single) {
    lead = glay_unit_max_of(glay_unit_sub(b->top, b->room, &l->clamped), glay_unit_neg(glay_unit_max_of(k->is.above, glay_unit_zero())));
    lead = glay_unit_min_of(lead, glay_unit_zero());
  }
  b->blocked = b->blocked || !b->any;
  /* The start margin of its first item keeps a column here, as alignment does (both browsers). */
  const bool led = b->aligned || (b->single && !b->any && !at->row && glay_unit_cmp(k->is.above, glay_unit_zero()) > 0);
  b->first_blocked = b->first_blocked || (b->single && !b->any && !at->row && !led);
  b->leads = b->leads || led;
  here_clear(b);
  b->at = b->room;
  stop(step, l, (FlowAt){at->flow, at->row, 0, glay_unit_to_raw(lead), 0, gap_left(l), 0, 0},
      !may_stop(step, l) ? GLAY_BREAK_APPEAL_LAST_RESORT : appeal_before(l, false), false, NULL);
  return false;
}

/* Item `k` begins with a break that its own layout found to be forced. True: the row goes for it, or the container. False: nothing is
   before the row, so there is no point to break at. */
static bool goes_for(GLAY_ModeStep * step, BlockLocal * l, const GLAY_BreakWish * wish) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  if (b->begun || (!b->any && (l->brk.within.contained || !glay__block_break_may_move(space, l)))) {
    return false;
  }
  l->brk.exact = true;
  if (!b->any) {
    l->brk.start_wish = *wish;
    l->brk.push = true;
    return true;
  }
  here_clear(b);
  b->at = b->room;
  b->wish = *wish;
  stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0, gap_left(l), 0, 0}, GLAY_BREAK_APPEAL_PERFECT, true, NULL);
  return true;
}

/* Whether only the end margins of items are past the end of the fragmentainer, in a row that ends there: the last one, or one before a forced
   break, where "adjoining margins before the break are truncated" (CSS Fragmentation 3, 5.2). They overflow it, and what is after the row
   begins the next one (after the last both browsers have it so; in a grid Chromium has the row go on). */
static bool ends_in_margin(BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  bool found = false;
  if (b->record->kind->moves) {
    return false;
  }
  if (at->row + 1 != rows_of(b, at->flow)) {
    GLAY_BreakWish w = wish_above(l, at->flow, at->row + 1, true, true);
    for (size_t i = 0; i < b->here_count; i++) {
      if (b->here[i].result) {
        wish_add(&w, &glay_layout_result_outputs(b->here[i].result)->break_after);
      }
    }
    if (!glay__break_wish_here(&l->brk.within, &w)) {
      return false;
    }
  }
  for (size_t i = 0; i < b->here_count; i++) {
    const RowItem * k = &b->here[i];
    GLAY_Unit bottom;
    if (!k->result) {
      continue;
    }
    bottom = glay_unit_add(k->top, high_of(l, k->result), &l->clamped);
    if (glay_unit_cmp(bottom, b->room) > 0) {
      return false;
    }
    found = found || glay_unit_cmp(glay_unit_add(bottom, k->is.below, &l->clamped), b->bottom) >= 0;
  }
  return found;
}

/* Ask the row's items one after another: `*asked` when one was. */
static GLAY_Result row_ask(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  for (; b->here_at < b->here_count; b->here_at++) {
    RowItem * k = &b->here[b->here_at];
    const char * feature, * at_step;
    const bool divides = glay__block_break_divides(l, k->is.box, &feature, &at_step);
    if (b->asked) {
      const GLAY_LayoutResult * res = glay_step_child_layout(step);
      const GLAY_BreakToken * t = token_of(res);
      const GLAY_LayoutOutputs * o;
      b->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "An item of a container that breaks answered with no layout", NULL);
      }
      glay__block_flex_absorb(l, glay_layout_result_deps(res));
      o = glay_layout_result_outputs(res);
      glay_break_point_unref(b->back); /* (it has been answered) */
      b->back = NULL;
      l->brk.tallest = glay_unit_max_of(l->brk.tallest, o->tallest_unbreakable);
      l->brk.cut_anywhere = l->brk.cut_anywhere || o->cut_anywhere;
      l->brk.trims_breaks = l->brk.trims_breaks || o->trims_breaks;
      l->brk.avoided = l->brk.avoided || o->avoided;
      avoid_start(glay_step_space(step), l, o->break_before.avoid);
      l->brk.few_widows = l->brk.few_widows || o->few_widows;
      if (o->has_shortage) {
        glay__block_break_short(l, o->shortage);
      }
      if (t && glay_break_token_before(t) && o->break_before.force) {
        const GLAY_BreakWish wish = o->break_before;
        if (goes_for(step, l, &wish)) {
          return GLAY_OK;
        }
        k->leads = true;
        ask(step, l, in, k, b->bottom);
        *asked = true;
        return GLAY_OK;
      }
      if (k->again) {
        /* Text that `orphans` or `widows` alone keeps together breaks rather than leave its line (both pinned browsers). */
        const GLAY_Unit left = glay_unit_sub(b->room, k->top, &l->clamped);
        /* (So does one in which a container would have to hold nothing.) */
        if (!t || !glay_fragment_child_count(glay_layout_result_fragment(res)) || glay_unit_cmp(reach_of(l, res, true), left) > 0 ||
            (k->rather && o->break_appeal == GLAY_BREAK_APPEAL_LAST_RESORT)) {
          if (k->rather) {
            if (!no_room(step, l, k)) {
              return GLAY_OK;
            }
            continue;
          }
          k->waits = true;
          continue;
        }
      }
      else if (t && glay_break_token_before(t) && (spaced(step, l, k) || (b->avoid && b->any && !b->begun) || b->leads_avoid)) {
        /* Rule 3 is the first to be dropped, or one that is avoided is as good in the item as before its row (Chromium). */
        k->rather = !spaced(step, l, k);
        k->again = true;
        ask(step, l, in, k, b->bottom);
        *asked = true;
        return GLAY_OK;
      }
      if (t && (glay_break_token_before(t) || (yields(l, k) && !may_stop(step, l) && o->break_appeal != GLAY_BREAK_APPEAL_PERFECT))) {
        if (!no_room(step, l, k)) {
          return GLAY_OK;
        }
        continue;
      }
      if (t && !k->back && (b->here_count > 1 || b->span_count || several(b)) && glay__fragmentainer_better(res) &&
          glay_break_point_appeal(glay__fragmentainer_better(res)) > o->break_appeal) {
        /* Items side by side break apart from each other, so each goes back to its own best point: one for all of them has no name. */
        b->back = glay_break_point_ref(glay__fragmentainer_better(res));
        k->back = true;
        ask(step, l, in, k, b->bottom);
        *asked = true;
        return GLAY_OK;
      }
      k->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
      continue;
    }
    if (k->over) {
      continue;
    }
    if (k->is.out) {
      k->top = k->natural;
      k->result = glay_layout_result_ref(k->is.result); /* collapsed: it is where its line begins */
      continue;
    }
    if (!divides) {
      /* It is placed as it is, where it has room or nothing is before it. On a page the rest of it is on the next ones. */
      const GLAY_Unit high = high_of(l, k->is.result);
      const GLAY_Unit top = k->from ? k->natural : k->top;
      const GLAY_Unit bottom = glay_unit_add(top, high, &l->clamped);
      if (!k->from && glay_unit_cmp(top, b->room) >= 0 && glay_unit_cmp(high, glay_unit_zero()) > 0 && !b->single && !b->record->kind->moves) {
        k->waits = true;
        continue;
      }
      const bool stays = glay_unit_cmp(top, b->room) <= 0 && held(glay_step_space(step), l, k).kind == GLAY_SIZE_DEFINITE;
      if (!stays && glay_unit_cmp(bottom, b->room) > 0 && !k->from && (yields(l, k) || glay_unit_cmp(glay_unit_add(b->above, top, &l->clamped), glay_unit_zero()) > 0)) {
        GLAY_Result r;
        glay__block_break_short(l, glay_unit_sub(bottom, b->room, &l->clamped));
        if (feature && (r = glay__block_refusal_add(l->allocator, l, k->is.box, feature, at_step, error)) != GLAY_OK) {
          return r;
        }
        if (!no_room(step, l, k)) {
          return GLAY_OK;
        }
        continue;
      }
      k->top = top;
      k->result = glay_layout_result_ref(k->is.result);
      k->sliced = l->brk.pages && glay_unit_cmp(bottom, b->room) > 0;
      if (feature && glay_unit_cmp(bottom, b->room) > 0) {
        GLAY_Result r = glay__block_refusal_add(l->allocator, l, k->is.box, feature, at_step, error);
        if (r != GLAY_OK) {
          return r;
        }
      }
      continue;
    }
    if (!k->from && glay_unit_cmp(k->top, b->room) >= 0 && glay_unit_cmp(glay_unit_add(b->above, k->top, &l->clamped), glay_unit_zero()) > 0 &&
        glay_unit_cmp(glay_unit_add(k->top, reach_of(l, k->is.result, true), &l->clamped), b->room) > 0) {
      /* It begins past the end, for its margin or by alignment, or at the end with something in it. */
      if ((b->single || b->record->kind->moves) && !no_room(step, l, k)) {
        return GLAY_OK;
      }
      k->waits = true;
      glay__block_break_short(l,
          glay_unit_sub(glay_unit_add(k->top, reach_of(l, k->is.result, true), &l->clamped), b->room, &l->clamped));
      continue;
    }
    ask(step, l, in, k, b->bottom);
    *asked = true;
    return GLAY_OK;
  }
  /* How long the row is, and whether it ends here. */
  {
    GLAY_Unit most = glay_unit_zero(), over = glay_unit_zero(), done = glay_unit_zero();
    b->part_end = l->brk.within.endless ? b->top : b->room;
    bool overflows = false, rest = false;
    b->goes_on = false;
    for (size_t i = 0; i < b->here_count; i++) {
      const RowItem * k = &b->here[i];
      GLAY_Unit bottom, past;
      if (!k->is.keeps) {
        /* It overflows its row, and makes it no longer. But a row that it reaches the end of, past the fragmentainer, ends there. */
        if (k->result && !k->is.out && !spans(k) && !k->sliced && glay_unit_cmp(b->bottom, b->room) > 0) {
          bottom = glay_unit_min_of(glay_unit_add(k->top, high_of(l, k->result), &l->clamped), b->bottom);
          if (glay_unit_cmp(bottom, b->room) > 0) {
            overflows = overflows || !goes_on(k) || glay_unit_cmp(bottom, b->bottom) == 0;
            over = glay_unit_max_of(over, bottom);
            done = glay_unit_max_of(done, bottom);
          }
        }
        continue;
      }
      b->goes_on = b->goes_on || k->waits || goes_on(k);
      rest = rest || k->waits || (goes_on(k) && !(k->is.gives && !k->is.shares && !k->sliced && glay_break_token_finished(token_of(k->result)) &&
          !glay_break_token_child_count(token_of(k->result)))); /* (what overflows a part of it may go on too) */
      if (!k->result || k->is.out) {
        continue;
      }
      bottom = glay_unit_add(k->top, high_of(l, k->result), &l->clamped);
      if (l->brk.within.endless) {
        b->part_end = glay_unit_max_of(b->part_end, bottom);
      }
      if (!k->sliced && glay_unit_cmp(bottom, b->room) > 0) {
        /* The container's part is as long, whether the item ends here or goes on after something in it that did not. (Of one that is sliced
           only the slice is here.) */
        overflows = overflows || !goes_on(k);
        over = glay_unit_max_of(over, bottom);
        done = goes_on(k) ? glay_unit_max_of(done, bottom) : done;
        if (!goes_on(k)) {
          b->flow_over = glay_unit_max_of(b->flow_over, bottom);
          b->most_over = glay_unit_max_of(b->most_over, bottom);
        }
      }
      /* It makes the row longer by as much as it is longer than in the picture, less the room it had under it there. */
      if (b->single && glay_unit_cmp(glay__break_repeated(k->from), glay_unit_zero()) > 0) {
        /* What follows it in a column begins as if it repeated no edges, and may overlap them, or begin above this fragment (both pinned
           browsers). The container holds all of it. */
        b->end = glay_unit_max_of(b->end, goes_on(k) ? bottom : glay_unit_add(bottom, k->is.below, &l->clamped));
        bottom = glay_unit_sub(bottom, glay__break_repeated(k->from), &l->clamped);
      }
      past = glay_unit_sub(bottom, glay_unit_add(k->natural, glay_unit_sub(k->is.end, k->is.start, &l->clamped), &l->clamped), &l->clamped);
      past = glay_unit_min_of(past, glay_unit_sub(glay_unit_add(bottom, k->is.below, &l->clamped), b->bottom, &l->clamped));
      most = glay_unit_max_of(most, past);
    }
    b->bottom = glay_unit_add(b->bottom, most, &l->clamped);
    if (overflows && b->goes_on && !rest && !b->single) {
      /* The line ends where its longest item does, past the fragmentainer. An item that would go on only to be as long as that ends here. */
      b->goes_on = false;
      for (size_t i = 0; i < b->here_count; i++) {
        b->here[i].cut = goes_on(&b->here[i]);
      }
    }
    for (size_t i = 0; i < b->span_count + b->here_count; i++) {
      const RowItem * k = share_at(b, i);
      const size_t row = b->flows[b->flow].row;
      bool last = false;
      const GLAY_SubgridRow * at = k ? said_row(k, said_of(k), row, &last) : NULL;
      if (at) {
        int64_t above, below;
        row_lines(b, row, &above, &below);
        b->bottom = glay_unit_max_of(b->bottom, glay_unit_add(glay_unit_add(k->top, glay_unit_from_raw(at->end - below, NULL), &l->clamped), took(b), &l->clamped));
        b->goes_on = b->goes_on || (last && said_of(k)->on);
      }
      else if (k && row + 1 == k->is.row + k->is.rows && ends_alone(k, said_of(k))) {
        /* What is after the parent's rows is after all that the subgrid has made longer. (In Chromium it is laid over that.) */
        const GLAY_SubgridRows * said = said_of(k);
        b->goes_on = b->goes_on || said->on || said->ends;
        b->bottom = said->count && !said->on && !said->ends ? glay_unit_max_of(b->bottom, alone_low(l, k, said)) : b->bottom;
      }
      b->goes_on = b->goes_on || (k && k->waits && k->is.row == row);
    }
    b->goes_on = b->goes_on || b->low_on;
    row_alone(l, b->flows[b->flow].row);
    if (b->single && !b->goes_on && !overflows && glay_unit_cmp(b->bottom, b->room) > 0 && discards(l, b->here[0].is.box)) {
      b->bottom = b->room; /* only its margin is past the end, and what is after it is after the break */
    }
    if (!b->goes_on && !overflows && glay_unit_cmp(b->bottom, b->room) > 0 && !b->has_low) {
      b->goes_on = !ends_in_margin(l); /* what is left of it is blank */
      glay__block_break_short(l, glay_unit_sub(b->bottom, b->room, &l->clamped)); /* (what would have held it all) */
    }
    for (size_t i = 0; i < b->here_count && overflows && !b->goes_on; i++) {
      /* One stretched to a row of a given height, which ends here, does too. */
      RowItem * k = &b->here[i];
      k->cut = k->cut || (!k->is.keeps && k->is.stretches && k->result && !k->is.out && !spans(k) && goes_on(k) &&
          glay_unit_cmp(glay_unit_add(k->top, high_of(l, k->result), &l->clamped), b->room) <= 0);
    }
    for (size_t i = 0; i < b->here_count; i++) {
      done = b->here[i].waits ? glay_unit_max_of(done, over) : done; /* it is below as much of the line as is here (both browsers) */
    }
    b->part_done = glay_unit_max_of(b->part_end, done);
    if (glay_unit_cmp(over, b->room) > 0) {
      b->end = glay_unit_max_of(b->end, over);
    }
  }
  b->here_at = 0;
  b->stage = STRETCH;
  return GLAY_OK;
}

/* Ask the stretched items that end above their row's end once more: "the used value of the cross size property ... is the length
   necessary to make the cross size of the item's margin box as close to the same size as the line as possible" (CSS Flexbox 1, 8.3). One in
   a row that goes on goes on with it. */
static GLAY_Result row_stretch(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  /* (Where the fragmentainer has an end, by the least there is past it, so that the item goes on as the row does.) */
  const GLAY_Unit past = l->brk.within.endless ? b->part_end : glay_unit_add(b->part_end, glay_unit_from_raw(1, NULL), &l->clamped);
  if (b->single) {
    return GLAY_OK;
  }
  for (; b->here_at < b->here_count; b->here_at++) {
    RowItem * k = &b->here[b->here_at];
    const char * feature, * at_step;
    GLAY_Unit bottom;
    if (b->asked) {
      const GLAY_LayoutResult * res = glay_step_child_layout(step);
      b->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "An item of a container that breaks answered with no layout", NULL);
      }
      glay__block_flex_absorb(l, glay_layout_result_deps(res));
      glay_layout_result_unref(k->result);
      k->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
      continue;
    }
    if (glay_unit_cmp(b->more, glay_unit_zero()) > 0 && k->result && k->is.stretches && !k->is.gives && !k->is.out && !spans(k) && !goes_on(k) &&
        !glay__table_wrapper(k->is.box) && glay_unit_cmp(glay_unit_add(k->top, high_of(l, k->result), &l->clamped), glay_unit_sub(b->bottom, k->is.below, &l->clamped)) < 0) {
      k->cut = true; /* a row of a given height, too, takes what is left of a gap */
    }
    if (!k->result || !k->is.stretches || (goes_on(k) && !k->cut) || (!k->is.gives && !k->cut) || !glay__block_break_divides(l, k->is.box, &feature, &at_step)) {
      continue;
    }
    /* (A row that ends below the fragmentainer, where something in it overflows that, has no other fragment for the rest of this one.) */
    bottom = b->goes_on ? past : glay_unit_min_of(glay_unit_sub(b->bottom, k->is.below, &l->clamped), b->room);
    if (!k->cut && glay_unit_cmp(glay_unit_add(k->top, high_of(l, k->result), &l->clamped), bottom) >= 0) {
      continue;
    }
    ask(step, l, in, k, bottom);
    *asked = true;
    return GLAY_OK;
  }
  return GLAY_OK;
}

/* The row is known: place what of it is here. */
static GLAY_Result row_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  GLAY_BreakAppeal appeal = GLAY_BREAK_APPEAL_PERFECT;
  GLAY_BreakPoint * inner = NULL;
  const GLAY_BreakToken * forced = NULL;
  GLAY_Result r;
  passed(l, at->row);
  memset(&b->below, 0, sizeof b->below);
  if (b->bare && !b->any && !b->resumed) {
    appeal = GLAY_BREAK_APPEAL_LAST_RESORT; /* there was no point to break at before what waits */
  }
  if ((r = put_row(l, b->goes_on ? b->part_end : b->bottom, b->bottom, b->goes_on, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < b->here_count; i++) {
    RowItem * k = &b->here[i];
    const GLAY_BreakToken * t = token_of(k->result);
    if (spans(k)) {
      if (t) {
        const GLAY_LayoutOutputs * o = glay_layout_result_outputs(k->result);
        appeal = b->goes_on && !k->again && o->break_appeal < appeal ? o->break_appeal : appeal;
      }
      if ((r = span_add(l, k, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (k->result && (r = put(l, k->item, k->result, k->top, k->from != NULL, error)) != GLAY_OK) {
      return r;
    }
    if (k->waits || k->sliced) {
      if ((r = mark(l, k->item, k->waits, glay_unit_sub(b->room, k->top, &l->clamped), !b->goes_on, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (k->result && k->result != k->is.result) {
      const GLAY_LayoutOutputs * o = glay_layout_result_outputs(k->result);
      wish_add(&b->below, &o->break_after);
      if (t) {
        appeal = (!k->again || k->rather) && o->break_appeal < appeal ? o->break_appeal : appeal; /* (no better break was to be had for it) */
        forced = !forced && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED ? t : forced;
      }
      /* A point in one of several items side by side would have to name one in each. One that ends here, in a row that goes on, has none
         to go back to. */
      inner = (t || !b->goes_on) && b->here_count == 1 && !b->span_count && !several(b) ? o->best_break : NULL;
      if (!t && b->across && o->best_break) {
        passed_in_lanes(l, at->row, o->best_break);
      }
    }
    if (t && (r = keep_open(l, k->item, t, !b->goes_on, error)) != GLAY_OK) {
      return r;
    }
  }
  if (b->goes_on) {
    const GLAY_Unit done = glay_unit_sub(b->part_done, b->top, &l->clamped);
    if (forced) {
      b->wish = glay_break_token_wish(forced);
    }
    b->at = b->part_end;
    stop(step, l, (FlowAt){at->flow, at->row, 1, glay_unit_to_raw(done), glay_unit_to_raw(b->high), glay_unit_to_raw(b->more), 0, 0}, appeal, forced != NULL, inner);
  }
  else {
    if (inner && points_in(b)) {
      glay__block_break_passed(l, at->row, glay_break_point_appeal(inner), inner);
    }
    b->at = b->bottom;
    b->stage = DONE;
  }
  here_clear(b);
  return GLAY_OK;
}

/* On to the next row, as far below the last one as in the picture. */
static void row_next(BlockLocal * l) {
  GLAY_FlexBreak * b = l->flex_break;
  FlowAt * at = &b->flows[b->flow];
  b->any = true;
  b->begun = b->aligned = false;
  b->more = glay_unit_zero();
  if (at->row + 1 < rows_of(b, at->flow)) {
    GLAY_Unit from, to, start, end;
    row_at(b, at->flow, at->row, &from, &to);
    row_at(b, at->flow, at->row + 1, &start, &end);
    b->end = glay_unit_max_of(b->end, b->at);
    b->at = glay_unit_add(b->at, glay_unit_sub(start, to, &l->clamped), &l->clamped);
    /* (What another line of the column reached past a fragmentainer by: the container is that much further on.) */
    b->at = glay_unit_sub(b->at, glay_unit_from_raw(at->up, NULL), &l->clamped);
    at->up = 0;
    at->row++;
    b->stage = NEXT_ROW;
    return;
  }
  b->end = glay_unit_max_of(b->end, b->at);
  wish_add(&b->last, &b->below);
  b->flow++;
  b->stage = NEXT_FLOW;
}

/* ---- the container ---- */

/* What goes on of items that have ended, or whose rows have, which overflows them: flows parallel to the rows, first in the token. */
static GLAY_Result overflowing(GLAY_ModeStep * step, BlockLocal * l, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakToken * from = l->brk.from;
  size_t size = 0;
  const char * data = from ? (const char *)glay_break_token_data(from, &size) : NULL;
  FlexBreakData head;
  memset(&head, 0, sizeof head);
  if (data && size >= sizeof head) {
    memcpy(&head, data, sizeof head);
  }
  for (; b->child < head.past && b->child < glay_break_token_child_count(from); b->child++) {
    const GLAY_BreakToken * t = glay_break_token_child(from, b->child);
    const char * feature, * at_step;
    GLAY_Result r;
    RowItem k;
    memset(&k, 0, sizeof k);
    k.item = child_item(l, b->child);
    if (!b->asked && ((r = load(step, l, in, k.item, asked, error)) != GLAY_OK || *asked)) {
      return r;
    }
    k.is = facts_of(b, k.item);
    k.from = glay_break_token_before(t) ? NULL : t;
    if (!glay__block_break_divides(l, k.is.box, &feature, &at_step)) {
      const GLAY_Unit top = k.from ? glay_unit_neg(glay_break_token_consumed_block_size(t)) : glay_unit_zero();
      if ((r = put(l, k.item, k.is.result, top, k.from != NULL, error)) != GLAY_OK) {
        return r;
      }
      if (l->brk.pages && glay_unit_cmp(glay_unit_add(top, high_of(l, k.is.result), &l->clamped), b->room) > 0 &&
          (r = mark(l, k.item, false, glay_unit_sub(b->room, top, &l->clamped), true, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (!b->asked) {
      k.part = glay_unit_zero(); /* its rows have ended, and it is as high as what of them is here: what it holds overflows */
      ask(step, l, in, &k, glay_unit_zero());
      *asked = true;
      return GLAY_OK;
    }
    {
      GLAY_LayoutResult * res;
      const GLAY_BreakToken * on;
      if ((r = answer(step, l, &res, error)) != GLAY_OK) {
        return r;
      }
      on = token_of(res);
      if ((r = put(l, k.item, res, glay_unit_zero(), k.from != NULL, error)) != GLAY_OK || (on && (r = keep_open(l, k.item, on, true, error)) != GLAY_OK)) {
        return r;
      }
    }
  }
  b->stage = NEXT_FLOW;
  if (b->across) {
    /* In a later part every flow that goes on was stopped in an earlier one: it goes on at the top, wherever in the picture
       what it goes on with lies (`fill-reverse` begins a lane low). */
    b->continued = l->brk.from != NULL;
    b->base_placed = b->placed_count;
    b->base_open = b->open_count;
    b->base_rows = b->row_count;
    b->base_child = b->child;
    b->base_end = b->end;
    b->base_over = b->most_over;
    lanes_begin(b);
  }
  return GLAY_OK;
}

/* Where the container is in its fragmentainer, and which of its flows go on. */
static GLAY_Result begin(GLAY_ModeStep * step, BlockLocal * l, const void * in, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  const GLAY_BreakToken * from = l->brk.from;
  size_t size = 0;
  const char * data = from ? (const char *)glay_break_token_data(from, &size) : NULL;
  size_t n = flows_of(b);
  const GLAY_Unit least = glay__least_progress(glay_step_space(step)->environment);
  b->room = glay__block_break_left(l);
  if (!from && !(glay__block_break_grid(l->box) && glay_unit_cmp(l->brk.cloned.start, glay_unit_zero()) == 0)) {
    /* A start padding that is longer than the fragmentainer overflows it, and the first row begins the next one, as a block's content does.
       A grid's is divided (glay__block_break_size()). Both as Chromium. */
    b->room = glay_unit_max_of(b->room, glay_unit_zero());
  }
  b->above = glay_unit_sub(l->brk.within.block_size, b->room, &l->clamped);
  if (from && glay_unit_cmp(b->room, least) < 0 && glay_unit_cmp(b->above, l->brk.cloned.start) <= 0) {
    b->room = least; /* (its repeated edges leave none: it goes on by the least a fragmentainer is high) */
  }
  b->took = GLAY_BREAK_APPEAL_PERFECT;
  b->own = UINT32_MAX;
  b->single = b->record->kind->single(b->record->picture);
  b->fixed_line = b->record->kind->fixed(step, l, in, b->record->picture);
  if (from) {
    FlexBreakData head;
    memset(&head, 0, sizeof head);
    if (size >= sizeof head) {
      memcpy(&head, data, sizeof head);
      if (size != sizeof head + head.flows * sizeof(FlowAt) + head.items * sizeof(uint32_t)) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A flex container was resumed from another mode's break token", NULL);
      }
    }
    b->own = size >= sizeof head ? head.own : UINT32_MAX;
    n = head.flows; /* (none for one that its row alone keeps going) */
  }
  if (n && (!(b->flows = (FlowAt *)a->calloc_fn(a->ctx, n, sizeof *b->flows)) || !(b->later = (FlowAt *)a->calloc_fn(a->ctx, n, sizeof *b->later)))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
  }
  b->flow_count = n;
  if (from && n) {
    memcpy(b->flows, data + sizeof(FlexBreakData), n * sizeof *b->flows);
  }
  for (size_t i = 0; !from && i < n; i++) {
    GLAY_Unit start, end;
    b->flows[i].flow = (uint32_t)i;
    row_at(b, i, 0, &start, &end);
    b->flows[i].at = glay_unit_to_raw(start);
  }
  b->across = n && b->record->kind->across && b->record->kind->across(b->record->picture);
  if (b->across && !(b->lanes = (LaneState *)a->calloc_fn(a->ctx, flows_of(b), sizeof *b->lanes))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a grid lanes container", NULL);
  }
  for (size_t i = 0; b->across && i < flows_of(b); i++) {
    b->lanes[i].limit = UINT32_MAX;
  }
  b->stage = OVERFLOWING;
  return GLAY_OK;
}

static int by_item(const void * x, const void * y) {
  const size_t a = ((const Placed *)x)->item, b = ((const Placed *)y)->item;
  return a < b ? -1 : a > b;
}

/* All flows are walked: what the container's token holds, where it goes on. */
static GLAY_Result finish(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  FlexBreakData head;
  size_t size, at, ended = 0;
  bool begun = false;
  GLAY_Result r;
  for (size_t i = 0; i < b->later_count; i++) {
    begun = begun || b->later[i].begun;
  }
  /* The first item of one line of a column is enough, whatever the others have placed (both pinned browsers). */
  if (!l->brk.from && b->flow_count && glay__block_break_may_move(space, l) &&
      (b->first_blocked || (b->later_count == b->flow_count && !b->placed_count && !begun && (b->blocked || !b->single) &&
          !((b->single || b->record->kind->moves) && b->leads) && !(b->record->kind->moves && b->row_count) && !b->forced))) {
    /* "If ... none of its flex items fit in the remaining space on the page, the entire fragment is moved to the next page." A column
       that only its alignment puts lower stays all the same (both pinned browsers). */
    l->brk.push = l->brk.exact = true;
    return GLAY_OK;
  }
  if (several(b) && b->later_count) {
    glay__block_break_took(space, l, b->took, b->forced, NULL);
  }
  /* What no break divides reaches past the fragmentainer in one line of a column: the container has its part that long, and the other
     lines go on from there (both pinned browsers). */
  if (b->single && !b->record->kind->moves && glay_unit_cmp(b->most_over, b->room) > 0) {
    const int32_t past = glay_unit_to_raw(glay_unit_sub(b->most_over, b->room, &l->clamped));
    for (size_t i = 0; i < b->later_count; i++) {
      if (b->later[i].begun && !b->later[i].over) {
        b->later[i].up = (int32_t)glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->later[i].up, NULL), glay_unit_from_raw(past, NULL), &l->clamped));
      }
    }
  }
  if (b->record->kind->moves && b->placed_count > 1) {
    qsort(b->placed, b->placed_count, sizeof *b->placed, by_item); /* they may lie over one another: their order is that they are painted in */
  }
  /* A grid sized its items as they would be unbroken and then laid them in the fragmentainer, and each keeps both: twice the text of a long document. Only the last, which is the
     fragment's, stays. Here and not where the picture is freed, which may be while the boxes are being destroyed. */
  for (size_t i = 0; b->record->kind->moves && i < b->placed_count; i++) {
    glay__box_forget_earlier(facts_of(b, b->placed[i].item).box);
  }
  /* The token keeps the picture for the pages to come. Where pages are let go, it keeps no item's layout with it: this page's are in
     its fragments, and an item of a later one is laid out again there (load()). */
  if (l->data->props->release_pages && l->brk.pages && b->later_count && b->record->kind->let_go) {
    b->record->kind->let_go(b->record->picture);
  }
  l->pos = b->end;
  l->brk.stopped = b->later_count != 0;
  if (l->brk.stopped) {
    l->brk.exact = true;
  }
  l->brk.mode_forced = b->forced;
  l->brk.mode_wish = b->wish;
  memset(&head, 0, sizeof head);
  head.flows = (uint32_t)b->later_count;
  head.items = (uint32_t)b->open_count;
  head.own = b->own;
  for (size_t i = 0; i < b->open_count; i++) {
    head.past += b->open[i].past;
  }
  size = sizeof head + b->later_count * sizeof(FlowAt) + b->open_count * sizeof(uint32_t);
  if (!(b->data = (char *)a->calloc_fn(a->ctx, 1, size))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory for a flex container's break token", NULL);
  }
  memcpy(b->data, &head, sizeof head);
  if (b->later_count) {
    memcpy(b->data + sizeof head, b->later, b->later_count * sizeof(FlowAt));
  }
  at = sizeof head + b->later_count * sizeof(FlowAt);
  /* Those of items whose rows are over first, then those over several rows, then those of the rows that go on. */
  for (int pass = 0; pass < 3; pass++) {
    for (size_t i = 0; i < b->open_count; i++) {
      const uint32_t item = (uint32_t)b->open[i].item;
      if (pass != (b->open[i].past ? 0 : spans(&(RowItem){.is = facts_of(b, item)}) ? 1 : 2)) {
        continue;
      }
      memcpy(b->data + at + ended * sizeof item, &item, sizeof item);
      ended++;
      if ((r = glay__block_break_beside(l, b->open[i].token, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  l->brk.mode_data = b->data;
  l->brk.mode_size = size;
  l->brk.mode_record = b->record;
  l->brk.mode_record_ref = record_ref;
  l->brk.mode_record_unref = record_unref;
  if (!b->later_count) {
    /* What its last rows ask of the point after it, which its parent could not read before their items were known. */
    for (size_t i = 0; i < flows_of(b); i++) {
      const GLAY_BreakWish w = wish_above(l, i, rows_of(b, i), true, false);
      wish_add(&l->brk.end_wish, &w);
    }
    wish_add(&l->brk.end_wish, &b->last);
    for (size_t i = 0; i < b->span_count; i++) {
      const RowItem * k = &b->spans[i];
      if (k->result && k->is.row + k->is.rows == rows_of(b, 0)) {
        wish_add(&l->brk.end_wish, &glay_layout_result_outputs(k->result)->break_after);
      }
    }
  }
  return GLAY_OK;
}

/* Find the picture: the one of the token, or a new one. */
static GLAY_Result picture(GLAY_ModeStep * step, BlockLocal * l, const GLAY_RowKind * kind, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  RowRecord * r = l->brk.from ? (RowRecord *)glay__mutable(glay_break_token_record(l->brk.from)) : NULL;
  void * made = NULL;
  GLAY_Result result;
  if (r && !b->remaking && r->box == l->box && glay_unit_cmp(r->content_inline, l->content_inline) == 0) {
    record_ref(r);
    b->record = r;
    return GLAY_OK;
  }
  b->remaking = true;
  if ((result = kind->run(step, l, in, r ? r->picture : NULL, &made, asked, error)) != GLAY_OK || *asked) {
    return result;
  }
  if (!(r = (RowRecord *)a->calloc_fn(a->ctx, 1, sizeof *r))) {
    kind->free(a, made);
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = a;
  r->kind = kind;
  r->picture = made;
  r->content_inline = l->content_inline;
  r->box = l->box;
  b->record = r;
  for (size_t i = 0, n = kind->count(made); i < n && !(r->forces && r->forced_at_start); i++) {
    const GLAY_Box * item = facts_of(b, i).box;
    const GMARK_CSS_Computed_Style * style = glay_box_anonymous(item) ? NULL : glay__block_style_of(item);
    r->forces = r->forces || asks_inside(l, item);
    r->forced_at_start = r->forced_at_start || r->forces || glay__break_wish(l->data->props, style, false).force ||
        glay__break_wish(l->data->props, style, true).force;
  }
  return GLAY_OK;
}

GLAY_Result glay__rows_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_RowKind * kind, const void * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  GLAY_Result r = GLAY_OK;
  if (!b) {
    if (!(b = l->flex_break = (GLAY_FlexBreak *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *b))) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
    }
  }
  if (!b->record) {
    if ((r = picture(step, l, kind, in, asked, error)) != GLAY_OK || *asked || (r = begin(step, l, in, error)) != GLAY_OK) {
      return r;
    }
  }
  l->brk.exact = l->brk.exact || b->record->forced_at_start;
  while (r == GLAY_OK && !*asked) {
    switch (b->stage) {
    case OVERFLOWING:
      r = overflowing(step, l, in, asked, error);
      break;
    case NEXT_FLOW:
      if (b->across && b->flow != b->flow_count) {
        lanes_next(b);
        break;
      }
      if (b->flow == b->flow_count) {
        b->stage = SPANS_END;
        break;
      }
      flow_begin(b);
      b->stage = SPANS_ON;
      break;
    case SPANS_ON:
      r = spans_on(step, l, in, asked, error);
      break;
    case SPANS_END:
      if ((r = spans_end(step, l, in, asked, error)) == GLAY_OK && !*asked) {
        return finish(step, l, error);
      }
      break;
    case NEXT_ROW:
      if ((r = row_load(step, l, in, asked, error)) != GLAY_OK || *asked) {
        break;
      }
      if ((r = row_begin(step, l, error)) == GLAY_OK && l->brk.push) {
        return GLAY_OK;
      }
      break;
    case ASK:
      if ((r = row_ask(step, l, in, asked, error)) == GLAY_OK && l->brk.push) {
        return GLAY_OK;
      }
      break;
    case STRETCH:
      if ((r = row_stretch(step, l, in, asked, error)) == GLAY_OK && !*asked) {
        b->sync_at = 0;
        b->stage = SYNC;
      }
      break;
    case SYNC:
      if ((r = row_sync(step, l, in, asked, error)) == GLAY_OK && !*asked) {
        r = row_end(step, l, error);
      }
      break;
    case DONE:
      if (b->across) {
        lanes_past(b);
        break;
      }
      row_next(l);
      break;
    }
  }
  return r;
}

/* ---- the picture of a flex container ---- */

typedef struct FlexPicture {
  GLAY_Flex * flex;
  size_t * gaps;    /* the number of the first gap between items of each line */
  size_t gap_count; /* and how many there are */
  bool definite;    /* the container's block size is definite to what is in it (CSS Flexbox 1, 9.8) */
} FlexPicture;

static const GLAY_Flex * flex_of(const void * picture) {
  return ((const FlexPicture *)picture)->flex;
}

static void flex_free(const GLAY_Allocator * a, void * picture) {
  FlexPicture * p = (FlexPicture *)picture;
  glay__flex_free(a, p->flex);
  a->free_fn(a->ctx, p->gaps);
  a->free_fn(a->ctx, p);
}

static bool flex_single(const void * picture) {
  return flex_of(picture)->column;
}

static bool flex_fixed(GLAY_ModeStep * step, const BlockLocal * l, const void * in, const void * picture) {
  const GLAY_Flex * f = flex_of(picture);
  return !f->column && !f->wrap && ((const GLAY_FlexInput *)in)->content_block->kind == GLAY_SIZE_DEFINITE &&
      !(l->flex_item && glay_step_space(step)->flex_block == GLAY_FLEX_BLOCK_LEAST);
}

static size_t flex_count(const void * picture) {
  return flex_of(picture)->count;
}

static size_t flex_flows(const void * picture) {
  const GLAY_Flex * f = flex_of(picture);
  return f->column ? f->line_count : f->line_count != 0;
}

static size_t flex_rows(const void * picture, size_t flow) {
  const GLAY_Flex * f = flex_of(picture);
  return f->column ? f->lines[flow].count : f->line_count;
}

static const FlexLine * line_of(const GLAY_Flex * f, size_t flow, size_t row) {
  return &f->lines[f->column ? flow : f->wrap_reverse ? f->line_count - 1 - row : row];
}

static size_t flex_items(const void * picture, size_t flow, size_t row, bool ending) {
  (void)ending; /* each is in one row */
  const GLAY_Flex * f = flex_of(picture);
  return f->column ? 1 : line_of(f, flow, row)->count;
}

static size_t flex_item(const void * picture, size_t flow, size_t row, bool ending, size_t index) {
  (void)ending;
  const GLAY_Flex * f = flex_of(picture);
  const FlexLine * ln = line_of(f, flow, row);
  return !f->column ? ln->first + index : f->reverse ? ln->first + ln->count - 1 - row : ln->first + row;
}

static void flex_facts(const void * picture, bool fixed, size_t item, GLAY_RowFacts * out) {
  const GLAY_Flex * f = flex_of(picture);
  const FlexItem * it = &f->items[item];
  /* An indefinite `flex-basis`, as `content`, is the size and the height is not, unless the column's own height is definite (both
     pinned browsers). */
  const bool sized = it->main_pref_def && (it->basis_definite || ((const FlexPicture *)picture)->definite);
  GLAY_FlexPlaced p;
  glay__flex_item(f, item, &p);
  out->box = it->box;
  out->result = it->result;
  out->start = p.block_offset;
  out->end = glay_unit_add(p.block_offset, glay_fragment_size_in(glay_layout_result_fragment(p.result), &f->flow).block_size, NULL);
  out->above = p.margin[2];
  out->below = p.margin[3];
  out->out = glay__flex_is_out(f, it);
  out->rows = 1;
  out->keeps = true;
  out->stretches = it->stretch;
  /* (Nor one that is shorter than its content.) */
  out->gives = !it->table && !it->ortho && !it->collapsed &&
      (f->column ? !sized && it->blk_measured && glay_unit_cmp(glay_unit_add(it->target, it->pb_main, NULL), it->blk_content) >= 0
                 : it->stretch && !fixed && !glay__row_item_overfull(it->result));
  out->spaced = !f->column && (glay_unit_cmp(it->within, glay_unit_zero()) > 0 || glay_unit_cmp(it->m[2], glay_unit_zero()) > 0);
}

/* Where a row lies: a line, or the margin box of a column's item. */
static void flex_row(const void * picture, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end) {
  const GLAY_Flex * f = flex_of(picture);
  if (f->column) {
    GLAY_RowFacts is;
    flex_facts(picture, false, flex_item(picture, flow, row, false, 0), &is);
    *start = glay_unit_sub(is.start, is.above, NULL);
    *end = glay_unit_add(is.end, is.below, NULL);
    return;
  }
  const FlexLine * ln = line_of(f, flow, row);
  *start = ln->cpos;
  *end = glay_unit_add(ln->cpos, ln->cross, NULL);
}

static void flex_space(GLAY_ModeStep * step, BlockLocal * l, const void * input, const void * picture, size_t item, GLAY_ConstraintSpace * out) {
  const GLAY_FlexInput * in = (const GLAY_FlexInput *)input;
  const GLAY_Flex * f = flex_of(picture);
  const FlexItem * it = &f->items[item];
  const FlexLine * ln = &f->lines[it->line];
  const GLAY_Unit main = glay_unit_add(it->target, it->pb_main, &l->clamped);
  GLAY_FlexInput line = *in;
  GLAY_Size room = {GLAY_SIZE_DEFINITE, ln->cross};
  if (glay__flex_iblk(f, it)) {
    /* (A table that is as high as its rows is as high as what a break makes of them.) */
    const bool own = it->table && f->column && it->blk_measured && glay_unit_cmp(main, it->blk_content) == 0;
    glay__flex_item_space(f, step, in, it, it->cross, own ? NULL : &main,
        it->basis_definite || !f->column || glay__flex_container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE, out);
  }
  else {
    if (it->cross_line) {
      line.content_block = &room; /* (as the picture was made: CSS Flexbox 1, 9.4, step 11) */
    }
    glay__flex_item_space(f, step, &line, it, main, it->stretch ? &it->cross : NULL, GLAY_FLEX_BLOCK_NONE, out);
  }
  glay__wrap_items_tell(in->wrapped, it->box, out);
}

/* In a fragmentainer of another width "the used sizes ... are recalculated" (CSS Fragmentation 3, 5.1). The lines that have begun keep
   their items; the others are collected again. */
static GLAY_Result keep_lines(BlockLocal * l, const GLAY_Flex * f, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  FlexBreakData head;
  FlowAt at;
  size_t size = 0;
  const char * data = (const char *)glay_break_token_data(l->brk.from, &size);
  if (!f->wrap || !f->count || !data || size < sizeof head) {
    return GLAY_OK;
  }
  memcpy(&head, data, sizeof head);
  memset(&at, 0, sizeof at);
  at.row = f->line_count ? (uint32_t)(f->line_count - 1) : 0; /* (where only what overflows goes on) */
  if (head.flows && size >= sizeof head + sizeof at) {
    memcpy(&at, data + sizeof head, sizeof at);
  }
  if (!(b->keeps = (uint8_t *)l->allocator->calloc_fn(l->allocator->ctx, f->count, 1))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
  }
  for (size_t i = 0; i < f->line_count; i++) {
    const size_t row = f->wrap_reverse ? f->line_count - 1 - i : i;
    /* (All the lines of a column have begun, and even lines are even only together.) */
    if (f->column || f->balance || row < at.row || (row == at.row && (at.begun || !head.flows))) {
      for (size_t k = 0; k < f->lines[i].count; k++) {
        b->keeps[f->lines[i].first + k] = k ? GLAY_FLEX_KEEP_GOES_ON : GLAY_FLEX_KEEP_STARTS;
      }
    }
  }
  return GLAY_OK;
}

static GLAY_Result flex_run(GLAY_ModeStep * step, BlockLocal * l, const void * in, const void * was, void ** picture, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  GLAY_FlexInput with = *(const GLAY_FlexInput *)in;
  FlexPicture * p;
  GLAY_Result r;
  if (was && !l->flex && (r = keep_lines(l, flex_of(was), error)) != GLAY_OK) {
    return r;
  }
  with.keeps = b->keeps;
  if ((r = glay__flex_run(&l->flex, step, &with, asked, error)) != GLAY_OK || *asked) {
    return r;
  }
  const GLAY_Flex * f = l->flex;
  if (!(p = (FlexPicture *)a->calloc_fn(a->ctx, 1, sizeof *p)) || (f->line_count && !(p->gaps = (size_t *)a->calloc_fn(a->ctx, f->line_count, sizeof *p->gaps)))) {
    a->free_fn(a->ctx, p);
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex or grid container", NULL);
  }
  p->flex = l->flex;
  p->definite = glay__flex_container_definite(&with);
  l->flex = NULL;
  for (size_t i = 0, n = 0; i < f->line_count; i++) {
    const FlexLine * ln = &f->lines[i];
    size_t live = 0;
    p->gaps[i] = n;
    for (size_t k = ln->first; k < ln->first + ln->count; k++) {
      live += !glay__flex_is_out(f, &f->items[k]);
    }
    p->gap_count = n += live ? live - 1 : 0;
  }
  *picture = p;
  return GLAY_OK;
}

static const GLAY_RowKind kFlexRows = {false, flex_run, flex_free, flex_single, flex_fixed, flex_count, flex_flows, flex_rows, flex_items, flex_item, flex_row, flex_facts,
    flex_space, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

GLAY_Result glay__flex_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  return glay__rows_break(step, l, &kFlexRows, in, asked, error);
}

const GLAY_Flex * glay__flex_break_flex(const BlockLocal * l) {
  return flex_of(l->flex_break->record->picture);
}

size_t glay__flex_break_count(const BlockLocal * l) {
  return l->flex_break->placed_count;
}

size_t glay__flex_break_item(const BlockLocal * l, size_t index, GLAY_FlexPlaced * out) {
  const Placed * p = &l->flex_break->placed[index];
  glay__flex_item_as(flex_of(l->flex_break->record->picture), p->item, p->result, out);
  out->block_offset = p->top;
  out->again = p->again;
  return p->item;
}

size_t glay__flex_break_baseline_item(const BlockLocal * l, bool last, bool * item_last) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = flex_of(b->record->picture);
  const uint32_t line = f->line_count ? (uint32_t)(last != f->wrap_reverse ? f->line_count - 1 : 0) : 0;
  *item_last = last;
  if (!f->column) {
    /* Of the first line that is here, or the last. */
    const Row * w = b->row_count ? &b->rows[last ? b->row_count - 1 : 0] : NULL;
    return w ? glay__flex_line_baseline_item(f, f->wrap_reverse ? f->line_count - 1 - w->row : w->row, last, item_last) : (size_t)-1;
  }
  for (size_t i = 0; i < b->row_count; i++) {
    const Row * w = &b->rows[last ? b->row_count - 1 - i : i];
    if (w->flow == line) {
      return row_item(b, w->flow, w->row, false, 0);
    }
  }
  return (size_t)-1;
}

GLAY_Result glay__flex_break_gaps(BlockLocal * l, GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  const FlexPicture * p = (const FlexPicture *)b->record->picture;
  const GLAY_Flex * f = p->flex;
  const GLAY_Allocator * a = l->allocator;
  const size_t count = f->column ? f->line_count : b->row_count;
  GLAY_GapLine * lines = NULL;
  GLAY_GapSpan * gaps = NULL, main;
  GLAY_Result r = GLAY_OK;
  size_t n = 0;
  *out = NULL;
  if (!count || !f->count) {
    return GLAY_OK;
  }
  if (!(lines = (GLAY_GapLine *)a->calloc_fn(a->ctx, count, sizeof *lines)) || !(gaps = (GLAY_GapSpan *)a->calloc_fn(a->ctx, f->count, sizeof *gaps))) {
    r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
    goto done;
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_GapLine * g = &lines[i];
    if (!f->column) {
      const Row * w = &b->rows[f->wrap_reverse ? count - 1 - i : i];
      g->line = f->wrap_reverse ? f->line_count - 1 - w->row : w->row;
      g->cross = (GLAY_GapSpan){glay_unit_add(block_start, glay_unit_max_of(w->top, w->ruled), &l->clamped), glay_unit_add(block_start, w->reach, &l->clamped)};
      g->number = p->gaps[g->line];
      g->first = n;
      n = glay__flex_line_gaps(f, g->line, inline_start, gaps, n);
    }
    else {
      const FlexLine * ln = &f->lines[i];
      const Row * was = NULL;
      size_t live = 0;
      g->line = i;
      g->first = n;
      g->cross.start = glay_unit_add(inline_start, ln->cpos, &l->clamped);
      g->cross.end = glay_unit_add(g->cross.start, ln->cross, &l->clamped);
      /* Between the items that are here, in their order: along a reversed column the rows go the other way. */
      for (size_t k = 0; k < b->row_count; k++) {
        const Row * w = &b->rows[f->reverse ? b->row_count - 1 - k : k];
        const size_t item = w->flow == i ? row_item(b, w->flow, w->row, false, 0) : 0;
        if (w->flow != i || glay__flex_is_out(f, &f->items[item])) {
          continue;
        }
        if (was) {
          const Row * up = f->reverse ? w : was, * down = f->reverse ? was : w;
          gaps[n++] = (GLAY_GapSpan){glay_unit_add(block_start, up->bottom, &l->clamped), glay_unit_add(block_start, down->top, &l->clamped)};
        }
        else {
          for (size_t q = ln->first; q < item; q++) {
            live += !glay__flex_is_out(f, &f->items[q]);
          }
          g->number = p->gaps[i] + live;
        }
        was = w;
      }
    }
    g->count = n - g->first;
  }
  if (f->column) {
    /* (With what no break divides reaching past a fragmentainer, the container's part, and the gaps between its lines, are that long.) */
    GLAY_Unit high = b->later_count ? glay_unit_max_of(b->room, b->most_over) : l->pos;
    if (!b->later_count && l->content_block.kind == GLAY_SIZE_DEFINITE) {
      high = glay_unit_min_of(l->content_block.value, b->room);
    }
    main = (GLAY_GapSpan){block_start, glay_unit_add(block_start, high, &l->clamped)};
  }
  else {
    main = (GLAY_GapSpan){inline_start, glay_unit_add(inline_start, f->inner, &l->clamped)};
  }
  r = glay__gaps_flex(a, lines, count, gaps, main, f->column, f->wrap_reverse, out, error);
  if (r == GLAY_OK) {
    (*out)->total[f->column ? GLAY_GAP_ROW : GLAY_GAP_COLUMN] = p->gap_count;
    (*out)->total[f->column ? GLAY_GAP_COLUMN : GLAY_GAP_ROW] = f->line_count - 1;
  }
done:
  a->free_fn(a->ctx, lines);
  a->free_fn(a->ctx, gaps);
  return r;
}

bool glay__flex_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out) {
  size_t size = 0;
  const char * data = (const char *)glay_break_token_data(token, &size);
  FlexBreakData head;
  FlowAt at;
  if (!data || size < sizeof head) {
    return false;
  }
  memcpy(&head, data, sizeof head);
  if (index >= head.flows) {
    return false;
  }
  memcpy(&at, data + sizeof head + index * sizeof at, sizeof at);
  *out = (GLAY_RowPlace){at.flow, at.row, at.begun != 0, at.begun ? at.at : 0};
  return true;
}
