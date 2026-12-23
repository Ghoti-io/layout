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
 * What a block box does for CSS Exclusions 1 (block_internal.h; design.md section 12, "Exclusions"): its own exclusions, and passing on what
 * its content wraps around to the boxes in it that have a formatting context of their own.
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "block_internal.h"
#include "flow_internal.h"
#include "wrap_flow.h"

#include <string.h>

/* How often a box is told again what is round it because its place moved: its place is found from its size, and that from its place. */
#define MOVES 32
#define UNSETTLED "a box whose place in a wrapping context does not settle", "7.Z9"

static bool same_rect(const GLAY_LogicalRect * a, const GLAY_LogicalRect * b) {
  return glay_unit_cmp(a->offset.inline_offset, b->offset.inline_offset) == 0 && glay_unit_cmp(a->offset.block_offset, b->offset.block_offset) == 0 &&
      glay_unit_cmp(a->size.inline_size, b->size.inline_size) == 0 && glay_unit_cmp(a->size.block_size, b->size.block_size) == 0;
}

bool glay__block_wraps(const BlockLocal * l) {
  return l->wrap.now || l->wrap.shape || l->excl.set.count;
}

GLAY_Result glay__block_wrap_into(BlockLocal * l, const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LogicalRect * rect,
    GLAY_WrapContext ** out, GLAY_Error * error) {
  return glay__wrap_into(l->allocator, l->data->props, &l->floats.frame, &l->flow, box, wrap, rect, out, &l->clamped, error);
}

/* ---- a block-level child ---- */

void glay__block_wrap_child(BlockLocal * l, GLAY_Unit top) {
  BlockWrap * w = &l->wrap;
  GLAY_ConstraintSpace * space = &l->child_space;
  GLAY_WrapContext * wrap;
  GLAY_LogicalRect rect;
  GLAY_Result r;
  space->wrap = NULL;
  if (!glay__block_wraps(l)) {
    return;
  }
  wrap = glay__block_wrap_moved(l, glay__block_wrap_context(l));
  if (glay__block_shares_context(l->child)) {
    space->wrap = glay__wrap_through(l->data->props, l->child) ? wrap : NULL;
    return;
  }
  rect.offset.inline_offset = l->child_inline_offset;
  rect.offset.block_offset = glay_unit_sub(top, l->floats.frame.at.block_offset, &l->clamped);
  rect.size.inline_size = space->fixed_inline.kind == GLAY_SIZE_DEFINITE ? space->fixed_inline.value : glay_unit_zero();
  rect.size.block_size = glay_unit_zero();
  if (w->moved == l->child) {
    /* Where it was found to be, and of what size. */
    rect.offset.inline_offset = w->there.offset.inline_offset;
    rect.size = w->there.size;
  }
  glay__wrap_unref(w->child);
  w->child = NULL;
  if ((r = glay__block_wrap_into(l, l->child, wrap, &rect, &w->child, NULL)) != GLAY_OK) {
    w->lost = r;
  }
  space->wrap = w->child;
}

GLAY_Result glay__block_wrap_child_there(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_LogicalOffset at, bool * place, GLAY_Error * error) {
  BlockWrap * w = &l->wrap;
  GLAY_WrapContext * now = NULL;
  GLAY_LogicalRect rect;
  GLAY_Result r;
  if (!glay__block_wraps(l) || glay__block_shares_context(l->child)) {
    return GLAY_OK;
  }
  rect.offset = at;
  rect.size = glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow);
  r = glay__block_wrap_into(l, l->child, glay__block_wrap_moved(l, glay__block_wrap_context(l)), &rect, &now, error);
  const bool same = r != GLAY_OK || glay__wrap_equal(now, glay_layout_result_key(res)->wrap);
  glay__wrap_unref(now);
  if (same) {
    return r;
  }
  if (w->moved != l->child) {
    w->moved = l->child;
    w->moves = 0;
  }
  if (w->once == l->child && w->moves) {
    return GLAY_OK;
  }
  if ((r = glay__line_grid_again(l->data->inl, l->floats.limits, w->moves, error)) != GLAY_OK) {
    return r;
  }
  w->there = rect;
  if (w->moves && same_rect(&w->kept, &rect)) {
    /* From the start, and then no more than once: what is in it goes round what is where it was without that, wherever it is then. */
    w->once = l->child;
    w->moved = NULL;
  }
  else if (++w->moves > MOVES) {
    return glay__block_refusal_add(l->allocator, l, l->child, UNSETTLED, error);
  }
  else if (glay__round_kept(w->moves)) {
    w->kept = rect;
  }
  l->floats.ask.settled = l->floats.again = true;
  *place = false;
  return GLAY_OK;
}

/* ---- what is told where its line grid is ---- */

void glay__block_line_tell(BlockLocal * l, const GLAY_Box * box) {
  const struct GLAY_WrapToldBox * at = glay__wrap_told_box(&l->excl.told, box);
  l->child_space.line_grid = glay__line_grid_in(l, glay__block_content_block_start(l));
  if (at && l->child_space.line_grid.active) {
    l->child_space.line_grid.offset = at->line.line;
    l->child_space.line_grid.end = at->line.end;
  }
}

static GLAY_Result line_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, GLAY_Unit top, GLAY_WrapContext * told,
    GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  const struct GLAY_WrapToldBox * was = glay__wrap_told_box(&e->told, box);
  const GLAY_LineGrid grid = glay__line_grid_in(l, glay_unit_zero()), * key = &glay_layout_result_key(res)->line_grid;
  GLAY_LineTold line;
  memset(&line, 0, sizeof line);
  if (was) {
    line = was->line;
    line.off = line.odd = false;
    if (e->told_by == GLAY_ITEMS_PLAIN) {
      line.placed = false; /* what it did the last time says nothing of it */
    }
  }
  if (grid.active && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_LINE_GRID)) {
    if (glay__line_grid_next(&line, &grid, key->offset, key->end, &glay_layout_result_outputs(res)->snap, top,
            glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size, &l->clamped)) {
      e->items_again = e->lines_again = true;
    }
  }
  else if (!told) {
    return GLAY_OK;
  }
  return glay__wrap_told_add(l->allocator, &e->telling, box, told, &line, error);
}

GLAY_Result glay__block_line_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, GLAY_Unit top, GLAY_Error * error) {
  return line_at(l, box, res, top, NULL, error);
}

GLAY_Result glay__block_float_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, GLAY_LogicalOffset at, GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  const GLAY_LogicalRect rect = {at, glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow)};
  GLAY_WrapContext * told = NULL;
  GLAY_Result r = GLAY_OK;
  if (glay__block_wraps(l)) {
    r = glay__block_wrap_into(l, box, glay__block_wrap_moved(l, glay__block_wrap_context(l)), &rect, &told, error);
  }
  if (r == GLAY_OK) {
    e->items_again = e->items_again || !glay__wrap_equal(told, glay__wrap_told(&e->told, box));
    r = line_at(l, box, res, at.block_offset, told, error);
  }
  glay__wrap_unref(told);
  return r;
}

/* ---- the items of a flex or grid container ---- */

GLAY_Result glay__block_item_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, const GLAY_LogicalRect * rect,
    GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  GLAY_WrapContext * told = NULL;
  GLAY_Result r;
  if (glay__block_wraps(l)) {
    /* A rendered legend that is an exclusion is laid out here again, with its height, for the border is where it is. */
    const GLAY_WrapItem * own = glay__wrap_set_find(&e->set, box);
    GLAY_WrapContext * wrap = glay__block_wrap_context(l);
    if ((r = glay__block_wrap_into(l, box, own ? glay__wrap_outer(wrap, (size_t)(own - e->set.item) + 1) : wrap, rect, &told, error)) != GLAY_OK) {
      return r;
    }
    if (own && told) {
      GLAY_WrapContext * held = NULL;
      r = glay__wrap_hold(l->allocator, told, glay__wrap_block_size(&l->flow, box, own->rect.size), &held, error);
      glay__wrap_unref(told);
      if (r != GLAY_OK) {
        return r;
      }
      told = held;
    }
  }
  e->items_again = e->items_again || !glay__wrap_equal(told, glay__wrap_told(&e->told, box));
  r = line_at(l, box, res, rect->offset.block_offset, told, error);
  glay__wrap_unref(told);
  return r;
}

/* Start telling them anew, `by` one of the ways (GLAY_ITEMS_TOGETHER). */
static void items_anew(BlockLocal * l, uint8_t by) {
  BlockExclusions * e = &l->excl;
  for (size_t i = 0; i < e->telling.count; i++) {
    /* (They go on from where they are, with nothing at their ends.) */
    GLAY_LineTold * t = &e->telling.at[i].line;
    const GLAY_LineGrid grid = glay__line_grid_in(l, glay_unit_zero());
    const GLAY_Unit top = t->top;
    const bool placed = t->placed;
    memset(t, 0, sizeof *t);
    if (placed) {
      t->top = t->next = top;
      t->line = glay__line_grid_at(&grid, top).offset;
    }
  }
  glay__wrap_told_free(l->allocator, &e->kept);
  e->rounds = 0;
  e->told_by = by;
}

/* Of those that are not where they were told they are, all but the lowest are told the same again: so what it does then is its own doing. */
static void items_alone(BlockExclusions * e) {
  struct GLAY_WrapToldBox * one = NULL;
  for (size_t i = 0; i < e->telling.count; i++) {
    struct GLAY_WrapToldBox * t = &e->telling.at[i];
    const int over = !one || !t->line.off ? 1 : glay_unit_cmp(t->line.top, one->line.top);
    if (t->line.off && (!one || over > 0 || (over == 0 && t->order > one->order))) {
      one = t;
    }
  }
  for (size_t i = 0; i < e->telling.count; i++) {
    struct GLAY_WrapToldBox * t = &e->telling.at[i];
    const struct GLAY_WrapToldBox * was = glay__wrap_told_box(&e->told, t->box);
    if (t != one && t->line.off && was) {
      t->line.line = was->line.line;
      t->line.end = was->line.end;
      t->line.next = was->line.next;
    }
  }
}

GLAY_Result glay__block_items_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  /* What moves an item moves what is after it, so that one more settles with each round at the least where they are in a column. */
  const uint64_t most = glay_step_limits(step)->max_restarts;
  if (!e->items_again) {
    return GLAY_OK;
  }
  if (e->lines_again) {
    const GLAY_Result r = glay__line_grid_again(l->data->inl, glay_step_limits(step), (uint32_t)e->rounds, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (e->once && e->rounds) {
    e->items_again = e->lines_again = false; /* they are told of where they were without that, wherever they are then */
    return GLAY_OK;
  }
  glay__wrap_told_sort(&e->telling);
  /* (The box's own content is placed after what is in it, which was not reached.) */
  const struct GLAY_WrapToldBox * own = glay__wrap_told_box(&e->told, l->box);
  if (own && !glay__wrap_told_box(&e->telling, l->box)) {
    const GLAY_Result r = glay__wrap_told_add(l->allocator, &e->telling, l->box, NULL, &own->line, error);
    glay__wrap_told_sort(&e->telling);
    if (r != GLAY_OK) {
      return r;
    }
  }
  /* (Boxes that a line grid moves have an answer though these rounds do not find it: css-line-grid-1, "Interacting with other alignments".) */
  e->lined = e->lined || e->lines_again;
  if (e->rounds && !e->lined && glay__wrap_told_equal(&e->telling, &e->kept)) {
    glay__wrap_told_free(l->allocator, &e->telling);
    e->rounds = 0;
    e->once = true;
    return GLAY_OK;
  }
  if (e->lines_again && e->told_by != GLAY_ITEMS_ALONE) {
    bool odd = false;
    for (size_t i = 0; i < e->telling.count && e->told_by == GLAY_ITEMS_TOGETHER; i++) {
      odd = odd || e->telling.at[i].line.odd;
    }
    if (odd) {
      items_anew(l, GLAY_ITEMS_PLAIN);
      return GLAY_OK;
    }
    if (e->rounds >= most || (e->rounds >= MOVES && e->rounds >= e->telling.count + 2) ||
        (e->told_by == GLAY_ITEMS_PLAIN && e->rounds && glay__wrap_told_equal(&e->telling, &e->kept))) {
      items_anew(l, GLAY_ITEMS_ALONE);
      return GLAY_OK;
    }
  }
  if (e->lines_again && e->told_by == GLAY_ITEMS_ALONE) {
    items_alone(e);
  }
  if (++e->rounds > most || (e->rounds > MOVES && e->rounds / (e->told_by == GLAY_ITEMS_ALONE ? 4 : 1) > e->telling.count + 2)) {
    e->items_again = false;
    return e->lined ? glay__block_refusal_add(l->allocator, l, l->box, "line-grid: a box whose place in its line grid does not settle", "7.Z9", error)
                    : glay__block_refusal_add(l->allocator, l, l->box, UNSETTLED, error);
  }
  if (glay__round_kept(e->rounds)) {
    glay__wrap_told_free(l->allocator, &e->kept);
    for (size_t i = 0; i < e->telling.count; i++) {
      const struct GLAY_WrapToldBox * t = &e->telling.at[i];
      const GLAY_Result r = glay__wrap_told_add(l->allocator, &e->kept, t->box, t->wrap, &t->line, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  return GLAY_OK;
}

/* ---- the box's own exclusions ---- */

GLAY_Result glay__block_excl_note(BlockLocal * l, const GLAY_Box * box, const GLAY_Box * within, const GLAY_LayoutResult * res, GLAY_Error * error) {
  GLAY_ExclusionSide side;
  if (l->data->wrapper || l->excl.set.count || !glay__wrap_flow(l->data->props, box, &side)) {
    return GLAY_OK;
  }
  if (l->brk.on) {
    return glay__block_refusal_add(l->allocator, l, box, "an exclusion in a fragmentainer", "7.B4", error);
  }
  return glay__wrap_set_note(l->allocator, l->data->props, &l->excl.found, box, within, res, glay__fragment_builder_child_count(l->builder) - 1, error);
}

/* An exclusion laid out: in its place, with what it says and what escapes it. */
static GLAY_Result settled(BlockLocal * l, const GLAY_WrapItem * it, const GLAY_LayoutResult * res, GLAY_Error * error) {
  GLAY_Result r;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  if (res != it->res) {
    glay__fragment_builder_replace_child(l->builder, it->placed, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)));
  }
  const size_t had = l->oof.count;
  r = glay__oof_take(l->allocator, &l->oof, res, &l->flow, it->placed, &l->clamped, error);
  glay__wrap_set_have(&l->excl.set, &l->oof, had);
  return r;
}

GLAY_Result glay__block_excl_settle(GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  GLAY_WrapContext * wrap;
  GLAY_Result r;
  *waiting = false;
  if (!e->set.count) {
    return GLAY_OK;
  }
  if (e->asked) {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An exclusion answered with no layout", "wrap-flow");
    }
    e->asked = false;
    if ((r = settled(l, &e->set.item[e->next++], res, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    glay__wrap_set_have(&e->set, &l->oof, 0);
    for (size_t i = 0; i < e->set.count; i++) {
      if (e->set.item[i].placed == SIZE_MAX && (r = glay__wrap_set_place(&e->set, i, l->builder, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  wrap = glay__block_wrap_context(l);
  for (; e->next < e->set.count; e->next++) {
    const GLAY_WrapItem * it = &e->set.item[e->next];
    if (it->box == l->legend) {
      continue; /* (it is) */
    }
    GLAY_WrapContext * over = NULL;
    GLAY_WrapContext * held = NULL;
    GLAY_WrapContext * open = NULL;
    if ((r = glay__wrap_open(l->allocator, glay__wrap_outer(wrap, e->next + 1), it->within, &open, error)) == GLAY_OK) {
      r = glay__block_wrap_into(l, it->box, open, &it->rect, &over, error);
    }
    glay__wrap_unref(open);
    if (r != GLAY_OK) {
      return r;
    }
    if (over && glay_unit_cmp(glay__wrap_end(over), glay_unit_zero()) > 0) {
      r = glay__wrap_hold(l->allocator, over, glay__wrap_block_size(&l->flow, it->box, it->rect.size), &held, error);
      glay__wrap_unref(over);
      if (r != GLAY_OK) {
        return r;
      }
      glay__wrap_unref(l->wrap.child);
      l->wrap.child = held;
      l->child_space = *glay_layout_result_key(it->res);
      l->child_space.environment = glay_step_space(step)->environment;
      l->child_space.wrap = held;
      e->asked = *waiting = true;
      *glay_step_state(step) = BLOCK_EXCLUSION_LAID_OUT;
      glay_step_layout(step, it->box, &l->child_space);
      return GLAY_OK;
    }
    glay__wrap_unref(over);
    if ((r = settled(l, it, it->res, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__block_excl_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  const GLAY_Box * lacks;
  GLAY_WrapHolder h;
  GLAY_Result r;
  if (e->set.count) {
    return GLAY_OK; /* A box whose containing block is further up is laid out there: "A box inherits its containing block's wrapping context". */
  }
  glay__box_note_excludes(l->box, e->found.count > 0);
  if (!e->found.count) {
    e->looked = e->again = e->bare; /* it has none any more, and is laid out with what is round it */
    e->bare = false;
    return GLAY_OK;
  }
  e->again = true;
  if (!e->bare && (glay__block_wraps(l) || l->wrap.held)) {
    e->bare = true; /* what it is without the rest comes first */
    glay__wrap_set_free(&e->found);
    return GLAY_OK;
  }
  memset(&h, 0, sizeof h);
  h.props = l->data->props;
  h.tree = l->data->inl ? l->data->inl->tree : NULL;
  h.limits = glay_step_limits(step);
  h.box = l->box;
  h.flow = l->flow;
  h.cb_inline = l->content_inline;
  h.clamped = &l->clamped;
  if ((r = glay__wrap_set_ready(&e->found, &h, &l->builder, &lacks, error)) != GLAY_OK) {
    return r;
  }
  if (lacks && (r = glay__block_refusal_add(l->allocator, l, lacks, "shape-outside: an image, with no image_alpha callback in the styled tree", "-",
                    error)) != GLAY_OK) {
    return r;
  }
  e->set = e->found;
  memset(&e->found, 0, sizeof e->found);
  e->bare = false;
  return GLAY_OK;
}

BlockExclusions glay__block_excl_next(BlockLocal * l, bool bars) {
  BlockExclusions * e = &l->excl;
  BlockExclusions next;
  memset(&next, 0, sizeof next);
  if (bars) {
    return next; /* its content box is another: from the start */
  }
  next.bare = e->bare;
  next.looked = e->looked;
  next.set = e->set;
  memset(&e->set, 0, sizeof e->set);
  for (size_t i = 0; i < next.set.count; i++) {
    next.set.item[i].placed = SIZE_MAX;
  }
  if (!e->again) {
    GLAY_WrapTold * told = e->items_again ? &e->telling : &e->told;
    next.told = *told;
    memset(told, 0, sizeof *told);
    next.rounds = e->rounds;
    next.once = e->once;
    next.lined = e->lined;
    next.told_by = e->told_by;
    next.kept = e->kept;
    memset(&e->kept, 0, sizeof e->kept);
  }
  return next;
}

GLAY_Result glay__block_excl_slot(BlockLocal * l, bool items, GLAY_Error * error) {
  BlockExclusions * e = &l->excl;
  for (size_t i = 0; items && i < e->set.count; i++) {
    /* As many of its items are before it as were. */
    if (e->set.item[i].placed == SIZE_MAX && glay__box_out_of_flow(e->set.item[i].box) == GLAY_IN_FLOW &&
        e->set.item[i].child == glay__fragment_builder_child_count(l->builder)) {
      GLAY_Result r = glay__wrap_set_place(&e->set, i, l->builder, error);
      if (r != GLAY_OK) {
        return r;
      }
      i = SIZE_MAX; /* from the first again, for the next place */
    }
  }
  return GLAY_OK;
}

bool glay__block_excl_held(const BlockLocal * l, size_t child) {
  for (size_t i = 0; i < l->excl.set.count; i++) {
    if (l->excl.set.item[i].placed == child) {
      return true;
    }
  }
  return false;
}

void glay__block_excl_free(const GLAY_Allocator * a, BlockExclusions * e) {
  glay__wrap_set_free(&e->found);
  glay__wrap_set_free(&e->set);
  glay__wrap_told_free(a, &e->told);
  glay__wrap_told_free(a, &e->telling);
  glay__wrap_told_free(a, &e->kept);
  memset(e, 0, sizeof *e);
}
