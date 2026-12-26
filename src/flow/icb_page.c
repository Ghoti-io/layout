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
 * The positioned boxes of the initial containing block of a document in pages (design.md section 18).
 *
 * "An absolutely positioned box is positioned relative to its containing block ignoring any fragmentation breaks (as if the flow were
 * continuous)" (CSS Positioned Layout 3, "Fragmenting Absolutely-positioned Elements"). So the page areas are put end to end, and the initial
 * containing block, which is as large as the first of them, is at their start: to positioned_break.c it is a block container that breaks.
 *
 * What is fixed is "with respect to the page area of each page" and "replicated on every page" (2.1), and "user agents must not paginate the
 * content of fixed-positioned boxes": on each page it is laid out whole, in that page's area.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "block_internal.h"
#include "break_internal.h"
#include "wrap_flow.h"

#include <string.h>

typedef struct IcbBoxes {
  BlockLocal l; /* first: what is handed out */
  GLAY_BlockModeData data;
  GLAY_OofPartFn part;    /* what breaks a box that is absolute */
  GLAY_LogicalRect whole; /* the initial containing block, in this page's area */
  const GLAY_WrapSet * set; /* its exclusions, where they are known; */
  void * holder;            /* and what answers what a box of it wraps around */
  GLAY_Result (*wrap)(void * holder, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error);
} IcbBoxes;

static GLAY_Result icb_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  return glay__block_refusal_add(l->allocator, l, box, feature, step, error);
}

/* The answer reads the whole environment and the flow, which every space below is made from. */
static void icb_absorb(void * user, const GLAY_Dependencies * deps) {
  (void)user;
  (void)deps;
}

static GLAY_Result icb_took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  GLAY_ExclusionSide side;
  GLAY_Result r = glay__block_refusals_take(l->allocator, l, res, error);
  if (r != GLAY_OK || !glay__wrap_flow(l->data->props, e->box, &side)) {
    return r;
  }
  const void * whole = l; /* (it is first of one) */
  const IcbBoxes * all = (const IcbBoxes *)whole;
  GLAY_LogicalOffset at;
  if (!all->set || !all->set->count) {
    l->excl.again = true; /* the page is laid out again, round it */
    return GLAY_OK;
  }
  (void)glay__fragment_builder_child(l->builder, glay__fragment_builder_child_count(l->builder) - 1, &at);
  return glay__wrap_set_moved(l->data->props, all->set, e->box, glay_layout_result_fragment(res), at)
      ? glay__block_refusal_add(l->allocator, l, e->box, "an exclusion that the size of a broken containing block moves", "7.Z9", error)
      : GLAY_OK;
}

static GLAY_Result icb_wrap(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error) {
  const IcbBoxes * all = (const IcbBoxes *)user;
  return all->wrap(all->holder, box, rect, out, error);
}

void glay__icb_boxes_wrap(BlockLocal * l, const GLAY_WrapSet * set, void * holder,
    GLAY_Result (*wrap)(void * holder, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error)) {
  void * whole = l;
  IcbBoxes * all = (IcbBoxes *)whole;
  all->set = set;
  all->holder = holder;
  all->wrap = wrap;
  l->solve.wrap = set->count ? icb_wrap : NULL;
}

static GLAY_Result icb_escaped(void * user, GLAY_Error * error) {
  return glay__positioned_known((BlockLocal *)user, error);
}

static void icb_turn(GLAY_OofSolve * s, const GLAY_Oof * e) {
  const IcbBoxes * all = (const IcbBoxes *)s->user;
  if (glay__box_position(s->props, e->box) == GLAY_POSITION_FIXED) {
    memset(&s->cb, 0, sizeof s->cb);
    s->cb.size = all->l.size;
    s->part = NULL;
  }
  else {
    s->cb = all->whole;
    s->part = all->part;
  }
}

GLAY_Result glay__icb_boxes(const GLAY_ViewportData * vd, GLAY_ModeStep * step, GLAY_FragmentBuilder * builder, GLAY_LogicalSize size,
    const GLAY_BreakToken * from, const GLAY_BreakToken * root, GLAY_OofList * oof, const GLAY_OofSolve * solve, BlockLocal ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  IcbBoxes * all = (IcbBoxes *)a->calloc_fn(a->ctx, 1, sizeof *all);
  BlockLocal * l;
  BlockBreak * b;
  GLAY_Result r;
  if (!all) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory placing the positioned boxes of a page", NULL);
  }
  *out = l = &all->l;
  b = &l->brk;
  all->data.props = vd->props;
  all->data.inl = vd->inl;
  l->allocator = a;
  l->data = &all->data;
  l->box = glay_step_box(step);
  l->builder = builder;
  l->flow = solve->flow;
  l->size = size;
  l->oof = *oof;
  memset(oof, 0, sizeof *oof);
  b->on = b->pages = b->icb = b->exact = true;
  b->within = glay_step_space(step)->fragmentainer;
  b->blank = b->within.blank;
  b->cap = b->took = GLAY_BREAK_APPEAL_PERFECT;
  b->from = from;
  b->next = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(root));
  b->was.tall = glay_unit_to_raw(size.block_size);
  b->was.wide = glay_unit_to_raw(size.inline_size);
  if (from) {
    size_t n;
    const void * data = glay_break_token_data(from, &n);
    if (n != sizeof b->was) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "The initial containing block was resumed from another mode's break token", NULL);
    }
    memcpy(&b->was, data, sizeof b->was);
  }
  if ((r = glay__positioned_take(step, l, error)) != GLAY_OK) {
    return r;
  }
  l->solve = *solve;
  l->solve.user = l;
  l->solve.refuse = icb_refuse;
  l->solve.absorb = icb_absorb;
  l->solve.took = icb_took;
  l->solve.escaped = icb_escaped;
  l->solve.turn = icb_turn;
  l->solve.wrap = NULL;
  l->solve.clamped = &l->clamped;
  l->solve.scrolls = false;
  glay__positioned_solve(l, &l->solve);
  l->solve.cb.size.inline_size = glay_unit_from_raw(b->was.wide, NULL);
  all->whole = l->solve.cb;
  all->part = l->solve.part;
  return GLAY_OK;
}

GLAY_Result glay__icb_boxes_run(GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  return glay__oof_run(&l->solve, step, l->builder, &l->oof, waiting, error);
}

GLAY_Result glay__icb_token(BlockLocal * l, GLAY_Error * error) {
  const BlockBreak * b = &l->brk;
  BlockBreakData data = b->was;
  GLAY_BreakTokenInit init;
  data.above = glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->was.above, NULL), l->size.block_size, &l->clamped));
  data.passed = glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->was.passed, NULL), l->size.block_size, &l->clamped));
  data.fragments = b->was.fragments + 1;
  memset(&init, 0, sizeof init);
  init.box = l->box;
  init.data = &data;
  init.data_size = sizeof data;
  init.consumed_block_size = glay_unit_from_raw(data.above, NULL);
  init.finished = init.ended = !b->next;
  if (b->next) {
    init.cause = glay_break_token_cause(b->next);
    init.wish = glay_break_token_wish(b->next);
    init.children = &b->next;
    init.child_count = 1;
  }
  return glay_break_token_create(l->allocator, &init, &l->brk.token, error);
}

GLAY_Result glay__icb_boxes_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_Result r = l->brk.next ? glay__icb_token(l, error) : GLAY_OK;
  if (r == GLAY_OK) {
    r = glay__positioned_every(l, error);
  }
  return r != GLAY_OK ? r : glay__positioned_end(step, l, error);
}

void glay__icb_boxes_free(BlockLocal * l) {
  if (l) {
    const GLAY_Allocator * a = l->allocator;
    glay__positioned_free(a, l);
    glay_break_token_unref(l->brk.next);
    glay_break_token_unref(l->brk.token);
    glay__placed_unref(l->placed_boxes);
    glay__wrap_unref(l->solve.told);
    glay__anchor_free(&l->solve);
    glay__oof_free(a, &l->oof);
    a->free_fn(a->ctx, l->refusals);
    a->free_fn(a->ctx, l);
  }
}
