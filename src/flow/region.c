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
 * The layout of named flows in their region chains (region.h; CSS Regions 1, "Regions Visual Formatting Steps").
 *
 * A region has an anonymous box for its part of the flow, whose mode is here: as wide as block layout makes it, and as high as the flow's
 * fragment was found to be. The flow itself is a tree of its own, laid out from here through its chain, a fragmentainer for each region.
 * In turn, each step with what the one before it found:
 *
 * 1. the document, and in it the flows that have regions, outer ones first, with nothing in any region: how wide the regions are, and which
 *    have a limited height;
 * 2. the flows, inner ones first: how high each region's part is;
 * 3. the document and the flows again, outer ones first, with the regions that high: what each has room for;
 * 4. the flows with regions once more, inner ones first, and the document, with the fragments in their regions.
 *
 * In the last step every box is as large as in the third, so nothing that was found changes.
 *
 * What lines keep out of and are to be on (CSS Exclusions 1, CSS Line Grid 1) is seen from where a region is. Each layout of the document says what
 * is round its regions, and the flows are laid out with that. Where the last one has a region elsewhere, steps 2 to 4 are done again from there.
 */

#include "placed.h"
#include "region.h"

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "fragment_feed.h"
#include "gen_fragments.h"
#include "gen_internal.h"
#include "region_break.h"
#include "region_tree.h"

#include <string.h>

static GLAY_Result region_oom(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a named flow out", NULL);
}

/* ---- the box of a region's part of the flow ---- */

/* What it keeps while the flow is measured or laid out in a fragmentainer: the space must outlive the step that asks. */
typedef struct RegionLocal {
  const GLAY_Allocator * allocator;
  GLAY_ConstraintSpace space;
  GLAY_RegionPart part;
} RegionLocal;

static void region_release(const GLAY_Mode * mode, void * local) {
  RegionLocal * l = (RegionLocal *)local;
  (void)mode;
  if (l) {
    glay__region_part_free(&l->part);
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

/* The root of the boxes that are for region `k`; NULL: the flow has none. */
static const GLAY_Box * root_of(const GLAY_RegionRecord * k) {
  return glay__gen_flow_root(k->flow, k->tree == SIZE_MAX ? 0 : k->tree);
}

/* "The min-content and max-content inline sizes" of the box "are those of the whole flow", whichever region it is in. */
static GLAY_Result region_measure(const GLAY_RegionRecord * k, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  RegionLocal * l = (RegionLocal *)*glay_step_local(step);
  GLAY_Unit least = glay_unit_zero(), most = glay_unit_zero();
  GLAY_MeasureResult * out = NULL;
  GLAY_Dependencies deps;
  bool clamped = false;
  GLAY_Result r;
  glay_deps_init(&deps);
  if (root_of(k) && !l) {
    if (!(l = (RegionLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return region_oom(error);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    glay_space_init(&l->space);
    l->space.flow = s->flow;
    l->space.environment = s->environment;
    l->space.scrollport = s->scrollport;
    glay_step_measure(step, root_of(k), &l->space);
    return GLAY_OK;
  }
  if (l) {
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    least = glay_measure_result_min_content(res);
    most = glay_measure_result_max_content(res);
    clamped = glay_measure_result_clamped(res);
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
    region_release(NULL, l); /* a mode holds nothing when it answers */
    *glay_step_local(step) = NULL;
  }
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if ((r = glay_measure_result_create(a, least, most, clamped, &deps, s, &out, error)) == GLAY_OK) {
    glay_step_answer_measure(step, out);
  }
  return r;
}

/* What the flow's fragment `res`, child 0 of `b`, has that a box outside the region is to place, for the region to pass on. */
static GLAY_Result region_leaves(GLAY_ModeStep * step, const GLAY_RegionRecord * k, const GLAY_LayoutResult * res, const GLAY_FragmentBuilder * b,
    bool elsewhere, GLAY_LayoutRefusal ** refusals, size_t * refusal_count, GLAY_OutOfFlow ** out, size_t * count, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  size_t cap = *refusal_count;
  GLAY_OofList list;
  GLAY_Result r = GLAY_OK;
  memset(&list, 0, sizeof list);
  for (size_t i = 0; i < o->refusal_count && r == GLAY_OK; i++) {
    r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error);
  }
  if (r == GLAY_OK && k->spans) {
    r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, k->box, "column-span in a region with columns", "7.Z2b", error);
  }
  if (r == GLAY_OK && k->columns && glay__multicol_rows(k->data.props, glay__block_style_of(k->box))) {
    r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, k->box, "column-height or column-wrap in a region", "7.Z2b", error);
  }
  if (r == GLAY_OK && elsewhere) {
    r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, k->box, "a divided region that does not end where it did undivided", "7.Z2b", error);
  }
  if (r == GLAY_OK) {
    r = glay__oof_take(a, &list, res, &glay_step_space(step)->flow, 0, clamped, error);
  }
  for (size_t i = 0; i < list.count && r == GLAY_OK; i++) {
    GLAY_Oof * e = &list.items[i];
    if (glay__box_holds_region(e->box)) {
      r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, e->box, "a region in a positioned box that its named flow does not contain",
          "7.Z2b", error);
      e->done = true;
    }
    else if (!k->first && !k->flow->own && glay__box_position(k->data.props, e->box) == GLAY_POSITION_ABSOLUTE) {
      r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, e->box, "an absolutely positioned box that goes to the first region from a later one",
          "7.Z2b", error); /* (what contains a fragment box, which is no CSS Region, is the same for all of an element's) */
      e->done = true;
    }
  }
  if (r == GLAY_OK) {
    r = glay__oof_outputs(a, &list, b, out, count, clamped, error);
  }
  glay__oof_free(a, &list);
  return r;
}

/* What a region's box answers. */
/** How often the flows are laid out again for where their regions came to be. */
#define ROUNDS 8

struct GLAY_RegionAround {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_WrapContext * wrap;
  GLAY_LineGrid lines;
  bool parted; /* the box is in a fragmentainer, where it lays its part of the flow out itself */
};

static GLAY_RegionAround * around_ref(const GLAY_RegionAround * around) {
  GLAY_RegionAround * a = (GLAY_RegionAround *)glay__mutable(around);
  if (a) {
    gcu_atomic_size_fetch_add(&a->refs, 1);
  }
  return a;
}

static void around_unref(void * around) {
  GLAY_RegionAround * a = (GLAY_RegionAround *)around;
  if (a && gcu_atomic_size_fetch_sub(&a->refs, 1) == 1) {
    glay__wrap_unref(a->wrap);
    a->allocator->free_fn(a->allocator->ctx, a);
  }
}

static bool around_same(const GLAY_RegionAround * a, const GLAY_RegionAround * b) {
  return a == b || (a && b && glay__line_grid_same(&a->lines, &b->lines) && glay__wrap_equal(a->wrap, b->wrap));
}

/* Tell the flow, in `out`, what is round its box in `s`. (It is not told as a box in the context of the region: both are from its border box.) */
static void around_tell(const GLAY_ConstraintSpace * s, GLAY_ConstraintSpace * out) {
  out->wrap = s->wrap;
  out->line_grid = glay__line_grid_at(&s->line_grid, glay_unit_zero());
  out->line_grid.end = glay_unit_zero();
}

/* Whether `around` is what is round the box in `s`. */
static bool around_is(const GLAY_RegionAround * around, const GLAY_ConstraintSpace * s) {
  GLAY_ConstraintSpace now;
  around_tell(s, &now);
  return around ? glay__line_grid_same(&around->lines, &now.line_grid) && glay__wrap_equal(around->wrap, now.wrap) : !s->wrap && !s->line_grid.active;
}

/* Keep what is round the box in `s` with its fragment, for the chain to lay the flow out in. */
static GLAY_Result around_keep(const GLAY_Allocator * a, const GLAY_ConstraintSpace * s, GLAY_FragmentBuilder * b, GLAY_Error * error) {
  GLAY_ConstraintSpace told;
  GLAY_RegionAround * n;
  if (!s->wrap && !s->line_grid.active) {
    return GLAY_OK;
  }
  if (!(n = (GLAY_RegionAround *)a->calloc_fn(a->ctx, 1, sizeof *n))) {
    return region_oom(error);
  }
  around_tell(s, &told);
  gcu_atomic_size_init(&n->refs, 1);
  n->allocator = a;
  n->wrap = glay__wrap_ref(told.wrap);
  n->lines = told.line_grid;
  n->parted = s->fragmentainer.kind != GLAY_FRAGMENTATION_NONE;
  glay__fragment_builder_attach(b, n, around_unref);
  return GLAY_OK;
}

typedef struct RegionAnswer {
  GLAY_Unit high;
  const GLAY_LayoutResult * part; /* the flow's fragment it shows; NULL: none */
  const GLAY_LayoutResult * laid; /* the one laid out for where the box is, shown or not; NULL: it is as its chain was filled */
  bool parted;                    /* it is in a fragmentainer, */
  bool before;                    /* and does not begin here, */
  bool goes_on;                   /* or goes on after it */
  GLAY_BreakPoint * last;         /* where a break could be in its last fragment, as a point in the flow */
  bool elsewhere;                 /* the part does not end where it did undivided */
  bool empty;                     /* nothing of the flow's content is in it */
  bool ends;                      /* where it ends was found with nothing round it */
  uint32_t parts;                 /* fragments of the box before this one that show some of the flow */
} RegionAnswer;

/* The token of an answer that is not the last. */
static GLAY_Result region_token(GLAY_ModeStep * step, const RegionAnswer * as, GLAY_FragmentBuilder * b, GLAY_Error * error) {
  const GLAY_BreakToken * was = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  const GLAY_BreakToken * t = as->part ? glay_fragment_break_token(glay_layout_result_fragment(as->part)) : NULL;
  GLAY_BreakToken * inner = (GLAY_BreakToken *)glay__mutable(t), * token = NULL;
  const uint32_t parts = as->parts + 1;
  GLAY_BreakTokenInit init;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.box = glay_step_box(step);
  init.before = as->before;
  if (t) {
    init.cause = glay_break_token_cause(t);
    init.wish = glay_break_token_wish(t);
  }
  if (!as->before) {
    init.consumed_block_size = glay_unit_add(was ? glay_break_token_consumed_block_size(was) : glay_unit_zero(), as->high, NULL);
    init.children = &inner;
    init.child_count = t ? 1 : 0;
    init.data = t ? &parts : NULL;
    init.data_size = t ? sizeof parts : 0;
  }
  if ((r = glay_break_token_create(glay_step_allocator(step), &init, &token, error)) == GLAY_OK) {
    glay_fragment_builder_set_break_token(b, token);
    glay_break_token_unref(token);
  }
  return r;
}

static GLAY_Result region_answer(const GLAY_RegionRecord * k, GLAY_ModeStep * step, const RegionAnswer * as, GLAY_Error * error) {
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_LayoutOutputs * o = as->part && as->parted && !as->empty ? glay_layout_result_outputs(as->part) : NULL;
  GLAY_FragmentBuilder * b = NULL;
  GLAY_LayoutOutputs outputs;
  GLAY_LayoutRefusal * refusals = NULL;
  GLAY_OutOfFlow * leaving = NULL;
  GLAY_BreakPoint * point = NULL, * best = NULL;
  GLAY_Dependencies deps;
  GLAY_LayoutResult * res = NULL;
  GLAY_Fragment * f = NULL;
  GLAY_LogicalSize size;
  bool clamped = false;
  size_t cap = 0;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  size.inline_size = s->fixed_inline.kind == GLAY_SIZE_DEFINITE ? s->fixed_inline.value
      : s->available_inline.kind == GLAY_SIZE_DEFINITE          ? s->available_inline.value : glay_unit_zero();
  size.block_size = as->before ? glay_unit_zero() : as->high;
  if ((r = glay_fragment_builder_create(a, glay_step_box(step), &s->flow, &b, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay_fragment_builder_set_size(b, size, error)) != GLAY_OK || ((as->before || as->goes_on) && (r = region_token(step, as, b, error)) != GLAY_OK) ||
      (r = around_keep(a, s, b, error)) != GLAY_OK) {
    goto fail;
  }
  if (as->laid) {
    glay_fragment_builder_set_baselines(b, glay_fragment_baselines(glay_layout_result_fragment(as->laid)));
    glay__fragment_builder_set_baseline_source(b, glay__fragment_baseline_source(glay_layout_result_fragment(as->laid)));
    outputs.snap = glay_layout_result_outputs(as->laid)->snap;
  }
  else {
    glay_fragment_builder_set_baselines(b, k->baselines);
    glay__fragment_builder_set_baseline_source(b, k->baseline_source);
    outputs.snap = k->snap;
  }
  if ((k->lost == GLAY_TOKEN_OTHER &&
          (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_box_parent(glay_step_box(step)),
               "contents with other boxes, or lines of other text, in a fragment box than in the one before it", "7.Z1c", error)) != GLAY_OK) ||
      (k->lost == GLAY_TOKEN_KEPT &&
          (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_box_parent(glay_step_box(step)),
               "a positioned box that goes on in a fragment box whose contents have other styles", "7.Z1c", error)) != GLAY_OK) ||
      ((s->wrap && k->unsettled) &&
          (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_step_box(step), "a box whose place in a wrapping context does not settle", "7.Z9",
               error)) != GLAY_OK) ||
      ((s->line_grid.active && k->unsettled) &&
          (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_step_box(step),
               "line-grid: a box whose place in its line grid does not settle", "7.Z9", error)) != GLAY_OK)) {
    goto fail;
  }
  if (as->part && !as->before) {
    const GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
    clamped = glay_layout_result_clamped(as->part);
    if (((s->wrap && as->ends) &&
            (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_step_box(step), "a region with an end in a fragmentainer, in a wrapping context",
                 "7.Z9", error)) != GLAY_OK) ||
        ((s->line_grid.active && as->ends) &&
            (r = glay__block_refusal_keep(a, &refusals, &outputs.refusal_count, &cap, glay_step_box(step), "line-grid: a region with an end in a fragmentainer",
                 "7.Z9", error)) != GLAY_OK)) {
      goto fail;
    }
    if ((r = glay_fragment_builder_add_child(b, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(as->part)), at, error)) != GLAY_OK ||
        (r = region_leaves(step, k, as->part, b, as->elsewhere, &refusals, &outputs.refusal_count, &leaving, &outputs.out_of_flow_count, &clamped, error)) != GLAY_OK) {
      goto fail;
    }
  }
  if (o && !as->before && !as->goes_on && glay_fragment_break_token(glay_layout_result_fragment(as->part))) {
    outputs.tallest_unbreakable = o->tallest_unbreakable; /* (its break is the region's end, and none around it) */
    best = as->last;
  }
  else if (o) {
    outputs.break_appeal = o->break_appeal;
    outputs.has_shortage = o->has_shortage;
    outputs.shortage = o->shortage;
    outputs.cut_anywhere = o->cut_anywhere;
    outputs.avoided = o->avoided;
    outputs.few_widows = o->few_widows;
    outputs.tallest_unbreakable = o->tallest_unbreakable;
    best = o->best_break;
  }
  else if (as->goes_on) {
    outputs.break_appeal = GLAY_BREAK_APPEAL_PERFECT;
    outputs.cut_anywhere = true;
  }
  if (best) {
    if ((r = glay_break_point_create(a, glay_step_box(step), GLAY_BREAK_INSIDE_CHILD, 0, glay_break_point_appeal(best), best, &point, error)) != GLAY_OK) {
      goto fail;
    }
    outputs.best_break = point;
  }
  if (o) {
    outputs.clamp = o->clamp;
    outputs.placed = as->elsewhere ? NULL : o->placed;
  }
  outputs.refusals = refusals;
  outputs.out_of_flow = leaving;
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, s->fixed_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, s->fixed_block.value);
  glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_INLINE, s->available_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_WRAP, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_LINE_GRID, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero()); /* (what the flow reads of them, whose layout is not asked for here) */
  glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_STOP_AT, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_LINE_CLAMP, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_PLACED, glay_unit_zero());
  glay_fragment_builder_set_clamped(b, clamped);
  r = glay_fragment_builder_finish(b, &f, error);
  b = NULL;
  if (r == GLAY_OK && (r = glay_layout_result_create(a, f, &outputs, &deps, s, &res, error)) == GLAY_OK) {
    glay_step_answer_layout(step, res);
  }
  glay_fragment_unref(f);
fail:
  if (b) {
    glay_fragment_builder_discard(b);
  }
  glay_break_point_unref(point);
  a->free_fn(a->ctx, refusals);
  glay__oof_outputs_free(a, leaving, outputs.out_of_flow_count);
  return r;
}

/* The box in a fragmentainer while nothing is in it: as high as its part of the flow is, and divided wherever the fragmentainer ends. */
static GLAY_Result region_slice(const GLAY_RegionRecord * k, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Fragmentainer * in = &s->fragmentainer;
  const GLAY_BreakToken * was = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  const GLAY_Unit zero = glay_unit_zero(), left = glay_unit_sub(in->block_size, in->block_offset, NULL);
  RegionAnswer as;
  memset(&as, 0, sizeof as);
  as.parted = true;
  as.high = glay_unit_max_of(glay_unit_sub(k->measure, was ? glay_break_token_consumed_block_size(was) : zero, NULL), zero);
  if (!in->endless && glay_unit_cmp(as.high, left) > 0) {
    as.goes_on = true;
    if (glay_unit_cmp(left, zero) > 0) {
      as.high = left;
    }
    else if (!was && s->fragmentainer_start == GLAY_FRAGMENTAINER_NOT_START) {
      as.before = true;
    }
    else {
      as.high = glay_unit_min_of(as.high, glay__least_progress(s->environment));
    }
  }
  return region_answer(k, step, &as, error);
}

static void flow_space(const GLAY_NamedFlow * f, const GLAY_RegionRecord * k, GLAY_Unit width, const GLAY_Environment * env, GLAY_ConstraintSpace * out) {
  const GLAY_Size * percent = &f->regions->percent_block;
  /* (Fragment boxes whose contents have styles of their own may differ in their direction.) */
  const GMARK_CSS_Flow own = k->tree == SIZE_MAX ? f->flow : k->own;
  glay__child_space(&own, width, percent, percent, width, env, &k->scrollport, out);
}

/* The box in a fragmentainer that may divide it (region_break.h). */
static GLAY_Result region_part(const GLAY_RegionRecord * k, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_LayoutResult * whole = k->flow->feed.held[k->held_end - 1];
  RegionLocal * l = (RegionLocal *)*glay_step_local(step);
  GLAY_RegionPartNext next = GLAY_REGION_PART_AGAIN;
  RegionAnswer as;
  GLAY_Result r;
  memset(&as, 0, sizeof as);
  as.parted = true;
  if (!l) {
    const GLAY_BreakToken * from = k->begins;
    const GLAY_BreakToken * own = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
    bool none;
    if ((r = glay__region_same_place(a, from, glay_fragment_break_token(glay_layout_result_fragment(whole)), &none, error)) != GLAY_OK) {
      return r;
    }
    if (!own && from && !none && s->fragmentainer_start == GLAY_FRAGMENTAINER_NOT_START &&
        glay_unit_cmp(s->fragmentainer.block_offset, s->fragmentainer.block_size) >= 0) {
      /* No room is left after what comes before it. The flow is not asked: what goes on is at the top of a fragmentainer everywhere else, and
         takes some of it. */
      as.before = true;
      return region_answer(k, step, &as, error);
    }
    if (!(l = (RegionLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return region_oom(error);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    flow_space(k->flow, k, k->width, s->environment, &l->part.space);
    around_tell(s, &l->part.space);
    glay__region_part_begin(&l->part, s, own, from, whole, &k->asked, from && none);
    /* What the chain found of positioned boxes, and what the context around the region did. */
    l->part.placed = glay__placed_ref(k->flow->feed.placed);
    if ((r = glay__placed_join(a, &l->part.placed, s->placed, NULL, error)) != GLAY_OK) {
      return r;
    }
    l->part.space.placed = l->part.placed;
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if ((r = glay__region_part_take(&l->part, k->data.props, a, res, &next, error)) != GLAY_OK) {
      return r;
    }
    as.part = next == GLAY_REGION_PART_WHOLE ? whole : res;
    as.high = glay_fragment_size_in(glay_layout_result_fragment(as.part), &s->flow).block_size;
    as.before = next == GLAY_REGION_PART_MOVES;
    as.empty = l->part.empty;
    as.ends = l->part.to || !k->asked.endless || k->asked.lines;
    as.goes_on = next == GLAY_REGION_PART_GOES_ON;
    as.parts = l->part.parts;
    /* (A positioned box that begins before this region, of a containing block that does, is not for the context around it.) */
    as.elsewhere = next == GLAY_REGION_PART_ELSEWHERE ||
        /* (A row, or an anchor, has another place in what the region is divided into than the chain had it.) */
        ((as.goes_on || l->part.begun) && glay__placed_beside(k->flow->feed.placed)) ||
        (next != GLAY_REGION_PART_WHOLE && glay__placed_back(glay_layout_result_outputs(res)->placed) > as.parts);
  }
  if (next == GLAY_REGION_PART_AGAIN) {
    k->flow->layouts++;
    if (l->part.from) {
      glay_step_resume(step, k->shown, &l->part.space, l->part.from);
    }
    else {
      glay_step_layout(step, k->shown, &l->part.space);
    }
    return GLAY_OK;
  }
  if (!as.empty && (next == GLAY_REGION_PART_DONE || next == GLAY_REGION_PART_WHOLE) && glay_fragment_break_token(glay_layout_result_fragment(as.part)) &&
      (r = glay__region_part_last(&l->part, k->data.props, a, as.part, &as.last, error)) != GLAY_OK) {
    return r;
  }
  as.laid = as.part;
  r = region_answer(k, step, &as, error);
  glay_break_point_unref(as.last);
  if (r == GLAY_OK) {
    region_release(NULL, l); /* a mode holds nothing when it answers */
    *glay_step_local(step) = NULL;
  }
  return r;
}

/* The box where something else is round it than where its part of the flow was laid out: that part here, so that it is as high as it is here, for
   the boxes round it to settle as they do round any other. */
static GLAY_Result region_there(const GLAY_RegionRecord * k, GLAY_ModeStep * step, bool shows, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  RegionLocal * l = (RegionLocal *)*glay_step_local(step);
  RegionAnswer as;
  GLAY_Result r;
  if (!l) {
    const GLAY_BreakToken * from = k->begins;
    if (!(l = (RegionLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return region_oom(error);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    l->space = k->space;
    l->space.placed = k->flow->feed.placed;
    l->space.stop_at = NULL;
    around_tell(glay_step_space(step), &l->space);
    k->flow->layouts++;
    if (from) {
      glay_step_resume(step, k->shown, &l->space, from);
    }
    else {
      glay_step_layout(step, k->shown, &l->space);
    }
    return GLAY_OK;
  }
  memset(&as, 0, sizeof as);
  as.high = glay_fragment_size_in(glay_layout_result_fragment(glay_step_child_layout(step)), &glay_step_space(step)->flow).block_size;
  as.laid = glay_step_child_layout(step);
  as.part = shows ? as.laid : NULL;
  if ((r = region_answer(k, step, &as, error)) == GLAY_OK) {
    region_release(NULL, l); /* a mode holds nothing when it answers */
    *glay_step_local(step) = NULL;
  }
  return r;
}

static GLAY_Result region_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_RegionRecord * k = (const GLAY_RegionRecord *)mode->ctx;
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const bool shows = k->shows && k->held != SIZE_MAX;
  RegionAnswer as;
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    return region_measure(k, step, error);
  }
  if (s->fragmentainer.kind != GLAY_FRAGMENTATION_NONE) {
    return shows ? region_part(k, step, error) : region_slice(k, step, error);
  }
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return glay__monolith_resume(step, error);
  }
  if (k->held != SIZE_MAX && k->open && (*glay_step_local(step) || !around_is(k->told, s) || !around_is(k->sized, s))) {
    return region_there(k, step, shows, error);
  }
  memset(&as, 0, sizeof as);
  as.high = s->fixed_block.kind == GLAY_SIZE_DEFINITE ? s->fixed_block.value : k->measure;
  as.part = shows ? k->flow->feed.held[k->held] : NULL;
  return region_answer(k, step, &as, error);
}

bool glay__region_content(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  return mode && mode->step == region_step;
}

GLAY_Result glay__region_make(GLAY_Context * c, size_t flow, size_t in, uint64_t number, GLAY_RegionRecord ** out, GLAY_Error * error) {
  GLAY_NamedFlow * f = &c->regions.flows[flow];
  GLAY_RegionRecord * k = (GLAY_RegionRecord *)c->a->calloc_fn(c->a->ctx, 1, sizeof *k);
  if (!k) {
    return region_oom(error);
  }
  k->data = c->run_data;
  k->mode = (GLAY_Mode){.name = "region", .step = region_step, .release = region_release, .ctx = k};
  k->flow = f;
  k->first = !f->regions;
  k->number = number;
  k->prev = f->last_region;
  k->held = k->tree = SIZE_MAX;
  if (f->last_region) {
    f->last_region->next = k;
  }
  else {
    f->regions = k;
  }
  f->last_region = k;
  if (in != GLAY_NO_FLOW) {
    c->regions.flows[in].holds_regions = true;
  }
  *out = k;
  return GLAY_OK;
}

GLAY_Result glay__region_place(GLAY_Context * c, GLAY_RegionRecord * k, GLAY_Box * box, GLAY_Node node, GLAY_Error * error) {
  GLAY_Box * region = glay__multicol_around(glay_box_parent(box));
  const GMARK_CSS_Flow own = glay__box_principal(region) ? c->icb_flow : gmark_css_computed_flow(glay__block_style_of(box));
  k->box = box;
  k->node = node;
  k->pseudo = glay_box_pseudo(region);
  k->own = own;
  if (k->flow->own) {
    glay__box_mark_fragment_box(region);
  }
  else {
    glay__box_mark_region(region);
  }
  if (k->first) {
    k->flow->flow = own;
    return GLAY_OK;
  }
  return own.writing_mode == k->flow->flow.writing_mode ? GLAY_OK
      : glay__gen_refuse(c, node, GLAY_PSEUDO_NONE, "a region of another writing mode than the first of its named flow", "7.Z2b", error);
}

void glay__region_records_free(const GLAY_Allocator * a, GLAY_NamedFlow * f) {
  glay__feed_free(&f->feed, a);
  for (GLAY_RegionRecord * k = f->regions, * next; k; k = next) {
    next = k->next;
    around_unref(k->around);
    around_unref(k->told);
    around_unref(k->sized);
    glay_break_token_unref(k->begins);
    a->free_fn(a->ctx, k);
  }
  f->regions = f->last_region = NULL;
}

/* ---- what the layout of a region says ---- */

GLAY_Result glay__region_report(BlockLocal * l, GLAY_Error * error) {
  GLAY_FragmentRegion * out = (GLAY_FragmentRegion *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *out);
  if (!out) {
    return region_oom(error);
  }
  out->limited = glay__block_height_limit(l, &out->limit);
  out->contained = l->contain_block;
  out->definite = l->content_block.kind == GLAY_SIZE_DEFINITE;
  out->least = glay_unit_max_of(glay_unit_sub(l->min_block, l->gutter_block, &l->clamped), glay_unit_zero());
  if (l->flex_item && l->content_block.kind == GLAY_SIZE_DEFINITE && glay__box_out_of_flow(l->box) == GLAY_IN_FLOW) {
    /* A flex or a grid container stretches, grows or shrinks an item by what is in all of them, and that is still to be found: a height it gives
       in place of an automatic one is no limit. A `max-height` is. */
    const GLAY_FlowProps * props = l->data->props;
    GLAY_SizeValue height;
    GLAY_Result r = glay__read_size(glay__block_style_of(l->box), gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? props->height : props->width,
        &height, error);
    if (r != GLAY_OK) {
      l->allocator->free_fn(l->allocator->ctx, out);
      return r;
    }
    if (height.kind != GLAY_SV_LENGTH) {
      out->definite = false;
      out->imposed = true;
      out->limited = l->fixed_max.kind == GLAY_SIZE_DEFINITE;
      out->limit = out->limited ? glay_unit_max_of(glay_unit_sub(l->fixed_max.value, l->gutter_block, &l->clamped), glay_unit_zero()) : glay_unit_zero();
    }
  }
  out->columns = l->columns_used;
  out->percent_block = l->child_percent_block;
  out->scrollport = l->scrollport;
  glay__fragment_builder_set_region(l->builder, out);
  return GLAY_OK;
}

/* The record of region `box`; NULL: it has no box for its flow. */
static GLAY_RegionRecord * record_of(const GLAY_Box * box) {
  const GLAY_Box * flow = glay__multicol_flow(box), * k = glay_box_first_child(flow ? flow : box);
  while (k && !glay__region_content(k)) {
    k = glay_box_next_sibling(k);
  }
  return k ? (GLAY_RegionRecord *)glay__mutable(glay_box_mode(k)->ctx) : NULL;
}

GLAY_GenWithin * glay__region_within(const GLAY_Box * root) {
  /* (What is around a flow's root is the content of its first region.) */
  const GLAY_Box * at = glay_box_parent(root);
  const GLAY_RegionRecord * k = at && glay__region_content(at) ? (const GLAY_RegionRecord *)glay_box_mode(at)->ctx : NULL;
  return !k || k->tree == SIZE_MAX || k->flow->trees[k->tree].plain ? NULL : k->flow->trees[k->tree].as;
}

const GLAY_Box * glay__region_flex(const GLAY_Box * box) {
  const GLAY_RegionRecord * k = record_of(box);
  return k && k->number && glay__box_flex_container(root_of(k)) ? root_of(k) : NULL;
}

bool glay__region_clamped(const GLAY_Box * box) {
  const GLAY_RegionRecord * k = record_of(box);
  return k && k->number;
}

bool glay__region_later(const GLAY_Box * box) {
  const GLAY_RegionRecord * k = glay__box_region(box) ? record_of(box) : NULL;
  return k && k->number && k->prev && k->prev->number && k->prev->node == k->node;
}

uint64_t glay__region_number(const GLAY_Box * box) {
  const GLAY_RegionRecord * k = glay__box_region(box) ? record_of(box) : NULL;
  return k ? k->number : 0;
}

const GLAY_Box * glay__region_shown(const GLAY_Box * box) {
  const GLAY_RegionRecord * k = glay__box_region(box) ? record_of(box) : NULL;
  return k && k->number ? root_of(k) : NULL;
}

const GLAY_Box * glay_box_fragment_content(const GLAY_Box * box) {
  return box ? glay__region_shown(box) : NULL;
}

bool glay__region_grid_child(const GLAY_Box * box, const GLAY_Box * child) {
  const GLAY_Box * root = glay__region_flex(box);
  return root && glay_box_parent(child) == root && glay__block_break_grid(root);
}

/* How much of the block size of region `f` what is in flow after child `at`, the box of its flow, takes. */
static GLAY_Result taken_after(const GLAY_FlowProps * props, const GLAY_Fragment * f, size_t at, const GLAY_LogicalRect * content, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const GLAY_Unit zero = glay_unit_zero(), from = glay_unit_add(glay_fragment_child_offset(f, at).block_offset,
      glay_fragment_size_in(glay_fragment_child(f, at), flow).block_size, clamped);
  GLAY_Unit end = from, side[4];
  *out = zero;
  for (size_t i = at + 1; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const GLAY_UsedEdges * used = glay__fragment_child_used(f, i);
    GLAY_Unit bottom = glay_unit_add(glay_fragment_child_offset(f, i).block_offset, glay_fragment_size_in(k, flow).block_size, clamped);
    if (!box || glay__box_out_of_flow(box) || glay__box_floats(box) || glay_box_parent(box) != glay_fragment_box(f)) {
      continue;
    }
    if (!glay_box_anonymous(box)) {
      const GLAY_InsetBasis basis = {flow, content->size.inline_size, {GLAY_SIZE_INDEFINITE, zero}};
      GLAY_LogicalOffset moved = {zero, zero};
      GLAY_Result r = glay__relative_offset(props, glay__block_style_of(box), &basis, &moved, clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      bottom = glay_unit_sub(bottom, moved.block_offset, clamped);
    }
    if (used && used->has_margin) {
      glay__physical_edges(flow, zero, zero, zero, glay_unit_from_raw(1, NULL), side);
      for (int j = 0; j < 4; j++) {
        bottom = glay_unit_cmp(side[j], zero) ? glay_unit_add(bottom, used->margin[j], clamped) : bottom;
      }
    }
    end = bottom;
  }
  *out = glay_unit_sub(end, from, clamped);
  return GLAY_OK;
}

/* What stands before and after the box of `k` in `f`, whose content box is `content`, where a fragment of it is there. */
static GLAY_Result beside_take(const GLAY_FlowProps * props, GLAY_RegionRecord * k, const GLAY_Fragment * f, const GLAY_LogicalRect * content,
    bool * clamped, GLAY_Error * error) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * child = glay_fragment_child(f, i);
    if (glay_fragment_box(child) == k->box) {
      const GLAY_BreakToken * t = glay_fragment_break_token(child);
      GLAY_Unit after = glay_unit_zero();
      GLAY_Result r = t ? GLAY_OK : taken_after(props, f, i, content, &after, clamped, error);
      k->after = glay_unit_add(k->after, after, clamped);
      if (!t || !glay_break_token_before(t)) {
        k->before = glay_unit_add(k->before, glay_unit_sub(glay_fragment_child_offset(f, i).block_offset, content->offset.block_offset, clamped), clamped);
        k->width = glay_fragment_size_in(child, glay_fragment_flow(f)).inline_size;
        if (!k->placed) {
          k->placed = true;
          around_unref(k->around);
          k->around = around_ref((const GLAY_RegionAround *)glay__fragment_attachment(child));
        }
      }
      return r;
    }
  }
  return GLAY_OK;
}

/* Take what region `f` says of itself into the record of its box. Where a break divides the region that is one of its fragments, in any
   order: together they have the room, and the first of them, whose rest is highest, the limit. */
static GLAY_Result region_read(GLAY_Context * c, uint32_t reading, const GLAY_Fragment * f, GLAY_Error * error) {
  const GLAY_FragmentRegion * says = glay__fragment_region(f);
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_RegionRecord * k = record_of(glay_fragment_box(f));
  GLAY_LogicalRect content;
  bool clamped = false;
  if (!k) {
    return GLAY_OK;
  }
  if (!glay__fragment_content(f, &content)) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A region has no content box", "flow-from");
  }
  if (!k->seen || k->reading != reading) {
    k->seen = true;
    k->reading = reading;
    k->limited = says->limited;
    k->definite = says->definite;
    k->contained = says->contained;
    k->imposed = says->imposed;
    k->least = says->least;
    k->placed = false;
    k->all = k->width = k->before = k->after = zero;
    k->percent_block = says->percent_block;
    k->scrollport = says->scrollport;
  }
  k->columns = says->columns;
  if (glay__multicol_flow(glay_fragment_box(f))) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * column = glay_fragment_child(f, i);
      const GLAY_LogicalRect own = {{zero, zero}, glay_fragment_size_in(column, glay_fragment_flow(f))};
      GLAY_Result r = glay_fragment_box(column) == glay_box_parent(k->box) ? beside_take(&c->props, k, column, &own, &clamped, error) : GLAY_OK;
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  else {
    GLAY_Result r = beside_take(&c->props, k, f, &content, &clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  k->all = glay_unit_add(k->all, content.size.block_size, &clamped);
  k->limit = says->limit;
  k->room = k->all;
  if (!k->columns) {
    const GLAY_Unit beside = glay_unit_add(k->before, k->after, &clamped);
    k->limit = glay_unit_max_of(glay_unit_sub(says->limit, beside, &clamped), zero);
    k->room = glay_unit_max_of(glay_unit_sub(k->all, beside, &clamped), zero);
  }
  return GLAY_OK;
}

/* The fragments still to look into, innermost last. */
typedef struct RegionWalk {
  GLAY_Context * c;
  const GLAY_Fragment ** stack;
  size_t count, cap;
  uint32_t reading; /* counts them, from 1 */
} RegionWalk;

/* Read the regions among the fragments of `top`, which has them only where glay__fragment_region_inside() says so. */
static GLAY_Result regions_read(RegionWalk * w, const GLAY_Fragment * top, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  const GLAY_Fragment * f = top;
  w->count = 0;
  while (f) {
    if (glay__fragment_region(f)) {
      GLAY_Result r = region_read(w->c, w->reading, f, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
    for (size_t i = 0; glay__fragment_region_inside(f) && i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      if (!glay__fragment_region_inside(k)) {
        continue;
      }
      if (w->count == w->cap) {
        const size_t cap = w->cap ? w->cap * 2 : 32;
        const GLAY_Fragment ** grown = (const GLAY_Fragment **)a->realloc_fn(a->ctx, (void *)w->stack, cap * sizeof *grown);
        if (!grown) {
          return region_oom(error);
        }
        w->stack = grown;
        w->cap = cap;
      }
      w->stack[w->count++] = k;
    }
    f = w->count ? w->stack[--w->count] : NULL;
  }
  return GLAY_OK;
}

/* ---- the flows ---- */

static bool rooms_same(const GLAY_RegionRoom * a, const GLAY_RegionRoom * b) {
  return glay__fragment_within_same(&a->within, &b->within) && glay_unit_cmp(a->width, b->width) == 0 && (a->endless && b->endless ? true : glay_unit_cmp(a->height, b->height) == 0) &&
      a->endless == b->endless && a->unforced == b->unforced && a->last == b->last && a->columns == b->columns && a->discards == b->discards && a->lines == b->lines &&
      glay_unit_cmp(a->before, b->before) == 0 && glay_unit_cmp(a->after, b->after) == 0;
}

/* The next region with a fragment, `k` itself among them. */
static GLAY_RegionRecord * seen_from(GLAY_RegionRecord * k) {
  while (k && !k->seen) {
    k = k->next;
  }
  return k;
}

/* Lay the next fragment of the flow out in region `k`, the last of its chain where `room` says so, or in column `column` of it (SIZE_MAX: it has
   none, or this is what they do not hold). `spared`: as one that has something in it already, so that what has no room goes on whole. */
static GLAY_Result fragment_ask(GLAY_Context * c, GLAY_NamedFlow * f, GLAY_RegionRecord * k, const GLAY_RegionRoom * room, size_t column, bool spared,
    const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_BreakToken * from = glay__feed_token(&f->feed) == k->met ? k->begins : glay__feed_token(&f->feed);
  GLAY_ConstraintSpace space;
  GLAY_Result r;
  flow_space(f, k, room->width, env, &space);
  if (k->told) {
    space.wrap = k->told->wrap;
    space.line_grid = k->told->lines;
  }
  if (column != SIZE_MAX) {
    const GLAY_Unit high = (uint64_t)column + 1 == room->columns ? glay_unit_max_of(glay_unit_sub(room->height, room->after, NULL), glay_unit_zero()) : room->height;
    if ((r = glay__feed_enter(&f->feed, &space, GLAY_FRAGMENTATION_COLUMN, high, false,
             room->unforced ? 0 : GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION), &c->limits, error)) != GLAY_OK) {
      return r;
    }
    if (!column && glay_unit_cmp(room->before, glay_unit_zero()) > 0) {
      space.fragmentainer.block_offset = room->before;
      space.fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_EDGES;
    }
  }
  else {
    if ((r = glay__feed_enter(&f->feed, &space, GLAY_FRAGMENTATION_REGION, room->height, room->endless || room->columns, 0, &c->limits, error)) != GLAY_OK) {
      return r;
    }
    space.fragmentainer.unforced = room->unforced;
  }
  if (room->lines) {
    space.line_clamp.active = space.line_clamp.breaks = true;
    space.line_clamp.lines = room->lines;
  }
  if (room->endless && !room->columns) {
    k->open = true;
    k->space = space;
  }
  space.fragmentainer.within = room->within;
  space.fragmentainer.spanners = k->columns && !k->spans; /* (to know whether there is one) */
  if (spared) {
    const GLAY_Unit least = glay_unit_from_raw(1, NULL);
    space.fragmentainer.block_offset = least;
    space.fragmentainer.block_size = glay_unit_add(space.fragmentainer.block_size, least, NULL);
    space.fragmentainer_start = GLAY_FRAGMENTAINER_NOT_START;
  }
  /* (A containing block ends with what is not shown of it, as in a box that discards. A fragment box with that style is the last there is.) */
  space.fragmentainer.discards = glay__continue_discard(&c->props, glay__block_style_of(k->box)) && (column == SIZE_MAX || (uint64_t)column + 1 == room->columns);
  f->layouts++;
  return from ? glay_resume(k->shown, &space, from, &c->limits, c->a, out, error) : glay_layout(k->shown, &space, &c->limits, c->a, out, error);
}

/* Whether what is in flow in `res` goes past `height`. */
static bool flow_end(const GLAY_LayoutResult * res, GLAY_Unit height) {
  const GLAY_LogicalRect in = glay__fragment_inflow(glay_layout_result_fragment(res));
  return glay_unit_cmp(glay_unit_add(in.offset.block_offset, in.size.block_size, NULL), height) > 0;
}

/* Whether something in `res` that no break divides goes past the end of its region: a fragmentainer takes at least one thing. */
static bool sticks_out(const GLAY_LayoutResult * res, GLAY_Unit height) {
  return glay_unit_cmp(glay_layout_result_outputs(res)->tallest_unbreakable, height) > 0 && flow_end(res, height);
}

/* The box that `t` goes on before; NULL: it goes on in one. */
static const GLAY_Box * goes_on_before(const GLAY_BreakToken * t) {
  while (t && !glay_break_token_before(t)) {
    const size_t n = glay_break_token_child_count(t);
    t = n ? glay_break_token_child(t, n - 1) : NULL;
  }
  return t ? glay_break_token_box(t) : NULL;
}

/* Lay out one more fragment of the flow in region `k`, onto the end of the feed; `column` as for fragment_ask(). `*full`: what comes next has no room
   in the region at all. */
static GLAY_Result fragment_take(GLAY_Context * c, GLAY_NamedFlow * f, GLAY_RegionRecord * k, const GLAY_RegionRoom * room, size_t column,
    const GLAY_Environment * env, bool * full, GLAY_Error * error) {
  const size_t at = f->feed.count;
  const GLAY_Unit high = glay_unit_sub(room->height, column == SIZE_MAX || column ? glay_unit_zero() : room->before, NULL);
  GLAY_LayoutResult * res = NULL;
  const GLAY_Box * spanner = NULL;
  bool again = true;
  GLAY_Result r = GLAY_OK;
  *full = false;
  while (again) {
    if ((r = fragment_ask(c, f, k, room, column, false, env, &res, error)) != GLAY_OK) {
      return r;
    }
    r = glay__feed_take(&f->feed, res, c->a, &again, error);
    glay_layout_result_unref(res);
    if (r != GLAY_OK) {
      return r;
    }
    if (!again && !k->spans && glay__feed_token(&f->feed) && glay_break_token_cause(glay__feed_token(&f->feed)) == GLAY_BREAK_CAUSE_SPANNER) {
      k->spans = again = true; /* it is refused, and what is here is laid out as if it did not span them */
      spanner = goes_on_before(glay__feed_token(&f->feed));
      glay__feed_keep(&f->feed, at);
    }
  }
  if (spanner && goes_on_before(glay__feed_token(&f->feed)) == spanner) {
    k->spans = false; /* it is not in this one */
  }
  /* (A fragment box is there because something was left over for it, and it takes some of that, as a column does.) */
  if (k->number || room->last || room->endless || !sticks_out(f->feed.held[at], high)) {
    return GLAY_OK;
  }
  /* "The named flow fragment may be empty (for example if the region is too small to accommodate any content)": what has no room here may
     have it in the next region. */
  glay__feed_keep(&f->feed, at);
  if ((r = fragment_ask(c, f, k, room, column, true, env, &res, error)) == GLAY_OK) {
    again = false;
    f->feed.entered = false; /* this answer stands */
    *full = true;
    r = glay__feed_take(&f->feed, res, c->a, &again, error);
    glay_layout_result_unref(res);
  }
  return r;
}

/* Find where in its boxes region `k` goes on, which is where the feed ends. */
static GLAY_Result region_begin(GLAY_Context * c, const GLAY_NamedFlow * f, GLAY_RegionRecord * k, GLAY_Error * error) {
  const GLAY_BreakToken * t = glay__feed_token(&f->feed);
  GLAY_Result r = GLAY_OK;
  glay_break_token_unref(k->begins);
  k->begins = NULL;
  k->met = t;
  k->lost = GLAY_TOKEN_FOUND;
  k->shown = root_of(k);
  if (t && glay_break_token_box(t) != k->shown) {
    GLAY_TokenLost lost = GLAY_TOKEN_FOUND;
    r = glay__region_token_in(c, t, k->shown, &k->begins, &lost, error);
    k->lost = (uint8_t)lost;
    if (lost) {
      k->shown = glay_break_token_box(t);
    }
  }
  if (t && !k->begins) {
    k->begins = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
  }
  return r;
}

/* Lay out the flow's part in region `k`, onto the end of the feed. */
static GLAY_Result region_fill(GLAY_Context * c, GLAY_NamedFlow * f, GLAY_RegionRecord * k, const GLAY_RegionRoom * room,
    const GLAY_Environment * env, GLAY_Error * error) {
  const size_t at = f->feed.count;
  bool full = false;
  GLAY_Result r = region_begin(c, f, k, error);
  if (r != GLAY_OK) {
    return r;
  }
  k->over = k->spans = false;
  if (!room->columns || room->endless) {
    r = fragment_take(c, f, k, room, SIZE_MAX, env, &full, error);
  }
  else {
    /* Its columns, as high as they can be: what they hold is the region's. (They are balanced once it is known what that is.) */
    bool open = true;
    for (size_t i = 0; r == GLAY_OK && open && !full && (uint64_t)i < room->columns; i++) {
      const GLAY_BreakToken * t;
      if ((r = fragment_take(c, f, k, room, i, env, &full, error)) == GLAY_OK) {
        t = glay__feed_token(&f->feed);
        open = t && !(glay_break_token_wish(t).force & GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION));
      }
    }
    if (r == GLAY_OK && room->unforced && glay__feed_token(&f->feed)) {
      /* "if a multicol region is the last usable region ... then the multicol region must follow the overflow column rules": it has the rest too. */
      k->over = true;
      r = fragment_take(c, f, k, room, SIZE_MAX, env, &full, error);
    }
  }
  k->held = at;
  k->held_end = f->feed.count;
  return r;
}

/* What fragment box `k` says to the root of its flow: how high the flex or grid container that is is, with `first`, as high as if it were that
   box itself; or, where the box `takes_rest` and is a line-clamp container, that the root clamps in its place what is left of the flow. */
static GLAY_FragmentWithin within_of(const GLAY_FlowProps * props, const GLAY_RegionRecord * k, bool first, bool last, bool whole) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(k->box);
  GLAY_FragmentWithin in;
  memset(&in, 0, sizeof in);
  in.given = first && glay__box_flex_container(root_of(k));
  in.clamps = last && k->number && !k->columns && !glay__box_flex_container(root_of(k)) && glay__line_clamp_container(props, style);
  if (!in.given && !in.clamps) {
    return in;
  }
  if (in.clamps) {
    glay__max_lines(props, style, &in.lines, &in.automatic);
    in.automatic = in.automatic && !k->contained;
  }
  in.definite = k->definite || (k->imposed && !whole);
  in.limited = !in.definite && k->limited;
  in.least = !in.definite ? k->least : k->definite ? k->limit : k->room;
  in.most = in.limited ? k->limit : glay_unit_zero();
  return in;
}

/* What region `k` is asked with; `last` of the chain. `whole`: its height is still to be found. */
static GLAY_RegionRoom room_of(const GLAY_FlowProps * props, const GLAY_RegionRecord * k, bool last, bool whole) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(k->box);
  GLAY_RegionRoom room;
  /* A fragment box that is one for its style, or has `continue: discard`, takes no more than it holds; where it is the last there is, what is
     left over asks for another. */
  const bool divides = k->number && (glay__gen_fragments_on(props, style) || glay__continue_discard(props, style));
  const bool discards = !k->number && glay__continue_discard(props, style);
  const bool takes_rest = last && !whole && !discards &&
      (k->number ? !divides : glay__is_keyword(gmark_css_computed_root(style, props->region_fragment), "auto"));
  memset(&room, 0, sizeof room);
  room.width = k->width;
  room.discards = discards;
  if (divides || (discards && !k->columns)) {
    /* "'max-lines' ... applies to fragmentation containers" that `continue` makes: "forces a region break after its Nth descendant in-flow line
       box" (CSS Overflow 4). */
    bool automatic;
    glay__max_lines(props, style, &room.lines, &automatic);
  }
  room.last = last;
  if (k->columns || discards) {
    /* It is as high as its columns come to be, so it has a limit or none; nothing found of its height changes what is in it. */
    room.columns = k->columns;
    room.endless = !k->limited;
    room.height = k->limited ? (whole ? k->limit : k->room) : glay_unit_zero();
    room.unforced = takes_rest;
    room.before = k->limited ? k->before : glay_unit_zero();
    room.after = k->limited ? k->after : glay_unit_zero();
    return room;
  }
  room.height = whole ? k->limit : k->room;
  room.endless = takes_rest || (whole && !k->limited);
  room.unforced = room.endless && last && !divides;
  return room;
}

/* Lay the flow out in the regions of its chain that have a fragment, but for the fragments that stand. */
static GLAY_Result chain_fill(GLAY_Context * c, GLAY_NamedFlow * f, bool whole, const GLAY_Environment * env, GLAY_Error * error) {
  GLAY_Containment contain;
  bool keeps = true, ended = false, first = true;
  size_t kept = 0;
  GLAY_Result r;
  f->left = false;
  for (GLAY_RegionRecord * k = f->regions, * next; k; k = next) {
    bool last, divided;
    GLAY_RegionRoom room;
    next = k->next;
    k->leaves = false;
    if (!k->seen || ended || !root_of(k)) {
      k->held = SIZE_MAX;
      k->state = GLAY_REGION_EMPTY;
      memset(&k->asked, 0, sizeof k->asked);
      continue;
    }
    glay__containment_read(&c->props, glay__block_style_of(k->box), &contain);
    /* "The last region in the region chain", or one with layout containment or that discards what it has no room for, after which nothing
       of the flow is. */
    last = contain.layout || glay__continue_discard(&c->props, glay__block_style_of(k->box)) || !seen_from(next);
    /* What a fragment box has no room for goes into another of the same element, whatever regions are after it. */
    divided = k->number && glay__gen_fragments_on(&c->props, glay__block_style_of(k->box)) && (!next || next->node != k->node);
    last = last || divided;
    room = room_of(&c->props, k, last, whole);
    room.within = !first && f->within.given ? f->within : within_of(&c->props, k, first, last, whole);
    if (first) {
      f->within = room.within;
      first = false;
    }
    if (keeps && around_same(k->told, k->around) && (rooms_same(&k->asked, &room) ||
                     /* It had no end, and now ends where its content did. */
                     (!whole && k->asked.endless && !k->asked.unforced && !room.endless && glay_unit_cmp(k->asked.width, room.width) == 0 &&
                         glay_unit_cmp(k->measure, room.height) == 0))) {
      kept = k->held == SIZE_MAX ? kept : k->held_end;
    }
    else {
      if (keeps) {
        glay__feed_keep(&f->feed, kept);
        keeps = false;
      }
      k->held = SIZE_MAX;
      k->asked = room;
      around_unref(k->told);
      k->told = around_ref(k->around);
      if (k->number || last || room.endless || glay_unit_cmp(room.height, glay_unit_zero()) > 0) { /* (a fragmentainer has 1px at least) */
        if ((r = region_fill(c, f, k, &room, env, error)) != GLAY_OK) {
          return r;
        }
        kept = f->feed.count;
      }
    }
    k->state = GLAY_REGION_FIT;
    if (kept) {
      const GLAY_BreakToken * token = glay_fragment_break_token(glay_layout_result_fragment(f->feed.held[kept - 1]));
      ended = !token;
      f->left = token != NULL;
      k->leaves = divided && token;
      if (last && (token || (!whole && k->held != SIZE_MAX && (k->columns ? k->over : flow_end(f->feed.held[k->held], k->room))))) {
        k->state = GLAY_REGION_OVERSET;
      }
    }
    ended = ended || last;
  }
  if (keeps) {
    glay__feed_keep(&f->feed, kept);
  }
  return GLAY_OK;
}

/* The regions with fragment `from` of the flow or a later one are to be filled again. */
static void chain_forget(GLAY_NamedFlow * f, size_t from) {
  for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
    if (k->held != SIZE_MAX && k->held >= from) {
      memset(&k->asked, 0, sizeof k->asked);
      k->held = SIZE_MAX;
    }
  }
}

static bool positioned(const void * user, const GLAY_Box * box) {
  (void)user;
  return glay__box_out_of_flow(box) && !glay__box_floats(box);
}

/* Lay out what no region of the chain shows, "as if the flow was going to continue in a subsequent CSS Region" (CSS Regions 1, `region-fragment`): a
   containing block that goes on there has its end there, and boxes of it that begin in a region. It is one fragment, after those of the regions. */
static GLAY_Result rest_lay(GLAY_Context * c, GLAY_NamedFlow * f, const GLAY_Environment * env, GLAY_Error * error) {
  const GLAY_RegionRecord * last = NULL;
  GLAY_RegionRecord rest;
  GLAY_RegionRoom room;
  bool full;
  for (const GLAY_RegionRecord * k = f->regions; k; k = k->next) {
    last = k->held != SIZE_MAX ? k : last;
  }
  if (!last || glay__continue_discard(&c->props, glay__block_style_of(last->box)) || !glay__feed_token(&f->feed) || !glay__box_any(last->shown, positioned, NULL)) {
    return GLAY_OK;
  }
  memset(&room, 0, sizeof room);
  room.width = last->width;
  room.last = room.endless = room.unforced = true;
  rest = *last; /* (what the region itself was asked with stays, and nothing is round what is nowhere) */
  rest.told = NULL;
  return fragment_take(c, f, &rest, &room, SIZE_MAX, env, &full, error);
}

/* The same, until all is there. With `whole` it is step 2: a region of automatic height has no end. With `renew` nothing of the layout before is
   kept, since a box in the flow changed. */
static GLAY_Result chain_lay(GLAY_Context * c, GLAY_NamedFlow * f, bool whole, bool renew, const GLAY_Environment * env, GLAY_Error * error) {
  size_t from = 0;
  if (renew) {
    chain_forget(f, 0);
  }
  while (from != SIZE_MAX) {
    GLAY_Result r = chain_fill(c, f, whole, env, error);
    const size_t shown = f->feed.count;
    /* (What is placed moves nothing, so that step 2 does without.) */
    if (r != GLAY_OK || whole || (r = rest_lay(c, f, env, error)) != GLAY_OK || (r = glay__feed_placed(&f->feed, c->a, &from, error)) != GLAY_OK) {
      return r;
    }
    glay__feed_keep(&f->feed, shown);
    chain_forget(f, from);
  }
  return GLAY_OK;
}

/* The heights of the regions, from the fragments of step 2. Their boxes are to be laid out again. */
static void measures_take(GLAY_NamedFlow * f) {
  for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
    k->measure = glay_unit_zero();
    around_unref(k->sized);
    k->sized = around_ref(k->told);
    memset(&k->baselines, 0, sizeof k->baselines);
    memset(&k->baseline_source, 0, sizeof k->baseline_source);
    memset(&k->snap, 0, sizeof k->snap);
    if (k->held != SIZE_MAX) {
      const GLAY_Fragment * part = glay_layout_result_fragment(f->feed.held[k->held]);
      k->measure = glay_fragment_size_in(part, &f->flow).block_size;
      k->baselines = glay_fragment_baselines(part);
      k->baseline_source = glay__fragment_baseline_source(part);
      k->snap = glay_layout_result_outputs(f->feed.held[k->held])->snap;
    }
    glay__box_cache_drop_up(k->box);
  }
}

/* Read the regions in the flow's fragments. */
static GLAY_Result flow_read(RegionWalk * w, const GLAY_NamedFlow * f, GLAY_Error * error) {
  w->reading++;
  for (size_t i = 0; i < f->feed.count; i++) {
    GLAY_Result r = regions_read(w, glay_layout_result_fragment(f->feed.held[i]), error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* No region has a fragment until one is met. */
static void regions_unsee(GLAY_Regions * g) {
  for (size_t i = 0; i < g->flow_count; i++) {
    for (GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      k->seen = false;
    }
  }
}

/* The document, and what it says of its regions. */
static GLAY_Result document_read(RegionWalk * w, const GLAY_Environment * env, GLAY_Error * error) {
  GLAY_LayoutResult * res = NULL;
  GLAY_Result r;
  regions_unsee(&w->c->regions);
  w->reading++;
  if ((r = glay__gen_lay_out(w->c, env, false, &res, error)) == GLAY_OK) {
    r = regions_read(w, glay_layout_result_fragment(res), error);
  }
  glay_layout_result_unref(res);
  return r;
}

/* Steps 2 to 4, with the flows in `order` and the regions where they were last seen. */
static GLAY_Result flows_lay(RegionWalk * w, const size_t * order, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_Context * c = w->c;
  GLAY_NamedFlow * flows = c->regions.flows;
  const size_t n = c->regions.flow_count;
  GLAY_Result r;
  for (size_t i = n; i-- > 0;) {
    if ((r = chain_lay(c, &flows[order[i]], true, true, env, error)) != GLAY_OK) {
      return r;
    }
    measures_take(&flows[order[i]]);
    for (GLAY_RegionRecord * k = flows[order[i]].regions; k; k = k->next) {
      k->shows = glay__multicol_flow(glay__multicol_around(glay_box_parent(k->box))) != NULL; /* how high columns are is found from what is in them */
    }
  }
  if ((r = document_read(w, env, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < n; i++) {
    GLAY_NamedFlow * f = &flows[order[i]];
    if ((r = chain_lay(c, f, false, false, env, error)) != GLAY_OK || (f->holds_regions && (r = flow_read(w, f, error)) != GLAY_OK)) {
      return r;
    }
  }
  for (size_t i = n; i-- > 0;) {
    GLAY_NamedFlow * f = &flows[order[i]];
    if (f->holds_regions && (r = chain_lay(c, f, false, true, env, error)) != GLAY_OK) {
      return r;
    }
    for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
      k->shows = true;
      glay__box_cache_drop_up(k->box);
    }
  }
  return glay__gen_lay_out(c, env, false, out, error);
}

/* Whether some region of document `res`, which shows what is in each, is not where its part of the flow was laid out for. */
static GLAY_Result regions_moved(RegionWalk * w, const GLAY_LayoutResult * res, bool * moved, GLAY_Error * error) {
  GLAY_Regions * g = &w->c->regions;
  bool any = false;
  GLAY_Result r;
  *moved = false;
  for (size_t i = 0; i < g->flow_count; i++) {
    for (const GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      any = any || k->around || k->told;
    }
  }
  if (!any) {
    return GLAY_OK; /* (nothing is round any, so no more is looked at) */
  }
  regions_unsee(g);
  w->reading++;
  if ((r = regions_read(w, glay_layout_result_fragment(res), error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < g->flow_count; i++) {
    bool other = false; /* one before had another part of the flow where the heights were measured, so that this has */
    for (GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      const bool holds = k->held != SIZE_MAX;
      k->unsettled = k->seen && !(k->around && k->around->parted) &&
          ((holds && !around_same(k->around, k->told)) || (other && (holds || glay_unit_cmp(k->measure, glay_unit_zero()) != 0)));
      other = other || (holds && !around_same(k->sized, k->told));
      *moved = *moved || k->unsettled;
    }
  }
  return GLAY_OK;
}

/* The steps (above), with the flows in `order`. */
static GLAY_Result steps(RegionWalk * w, const size_t * order, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_Context * c = w->c;
  GLAY_NamedFlow * flows = c->regions.flows;
  const size_t n = c->regions.flow_count;
  GLAY_Result r;
  if ((r = document_read(w, env, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < n; i++) {
    GLAY_NamedFlow * f = &flows[order[i]];
    if (f->holds_regions && ((r = chain_lay(c, f, true, true, env, error)) != GLAY_OK || (r = flow_read(w, f, error)) != GLAY_OK)) {
      return r;
    }
  }
  for (int round = 0;; round++) {
    bool moved;
    if ((r = flows_lay(w, order, env, out, error)) != GLAY_OK || ((r = regions_moved(w, *out, &moved, error)) == GLAY_OK && !moved)) {
      return r;
    }
    glay_layout_result_unref(*out);
    *out = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    if (round == ROUNDS) {
      break;
    }
    for (size_t i = 0; i < n; i++) {
      for (GLAY_RegionRecord * k = flows[i].regions; k; k = k->next) {
        k->shows = k->unsettled = false;
        glay__box_cache_drop_up(k->box);
      }
    }
  }
  /* Where they do not come to rest: as they are, and those that moved are refused by name. */
  for (size_t i = n; i-- > 0;) {
    GLAY_NamedFlow * f = &flows[order[i]];
    if (f->holds_regions && (r = chain_lay(c, f, false, true, env, error)) != GLAY_OK) {
      return r;
    }
    for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
      glay__box_cache_drop_up(k->box);
    }
  }
  return glay__gen_lay_out(c, env, false, out, error);
}

/* Forget what was found of the flows. */
static void regions_reset(GLAY_Regions * g) {
  for (size_t i = 0; i < g->flow_count; i++) {
    glay__feed_drop(&g->flows[i].feed);
    for (GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      k->seen = k->shows = k->unsettled = k->open = false;
      around_unref(k->around);
      around_unref(k->told);
      around_unref(k->sized);
      k->around = k->told = k->sized = NULL;
      k->held = SIZE_MAX;
      k->measure = glay_unit_zero();
      k->state = GLAY_REGION_EMPTY;
      memset(&k->asked, 0, sizeof k->asked);
      memset(&k->baselines, 0, sizeof k->baselines);
      memset(&k->baseline_source, 0, sizeof k->baseline_source);
      glay__box_cache_drop_up(k->box);
    }
  }
}

/* What glay_context_regions() says. */
static GLAY_Result facts_take(GLAY_Context * c, GLAY_Error * error) {
  GLAY_Regions * g = &c->regions;
  size_t n = 0;
  if (!g->facts) {
    for (size_t i = 0; i < g->flow_count; i++) {
      for (const GLAY_RegionRecord * k = g->flows[i].own ? NULL : g->flows[i].regions; k; k = k->next) {
        n++;
      }
    }
    if (!n) {
      return GLAY_OK;
    }
    if (!(g->facts = (GLAY_Region *)c->a->calloc_fn(c->a->ctx, n, sizeof *g->facts))) {
      return region_oom(error);
    }
  }
  n = 0;
  for (size_t i = 0; i < g->flow_count; i++) {
    size_t place = 0;
    for (const GLAY_RegionRecord * k = g->flows[i].own ? NULL : g->flows[i].regions; k; k = k->next) {
      g->facts[n++] = (GLAY_Region){k->node, g->flows[i].name, g->flows[i].scope, place++, k->state, k->pseudo};
    }
  }
  g->fact_count = n;
  return GLAY_OK;
}

GLAY_Result glay__regions_lay_out(GLAY_Context * c, const GLAY_Environment * env, bool * again, GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = c->a;
  GLAY_Regions * g = &c->regions;
  RegionWalk w;
  size_t * order;
  GLAY_Result r;
  /* A box that changed is one that nothing kept answers for, in a flow as elsewhere: the box around a flow's is in its first region. */
  *again = false;
  if ((r = glay__gen_lay_out(c, env, true, out, error)) != GLAY_OK || *out) {
    return r;
  }
  glay__gen_fragments_begin(c, again);
  if (*again) {
    return GLAY_OK;
  }
  if (!(order = (size_t *)a->malloc_fn(a->ctx, (g->flow_count ? g->flow_count : 1) * sizeof *order))) {
    return region_oom(error);
  }
  for (size_t i = 0; i < g->flow_count; i++) {
    order[g->flows[i].place] = i;
    g->flows[i].layouts = 0;
  }
  memset(&w, 0, sizeof w);
  w.c = c;
  regions_reset(g);
  g->fact_count = 0;
  if ((r = steps(&w, order, env, out, error)) == GLAY_OK && ((r = glay__gen_fragments_judge(c, again, error)) != GLAY_OK || *again || (r = facts_take(c, error)) != GLAY_OK)) {
    glay_layout_result_unref(*out);
    *out = NULL;
  }
  if (r != GLAY_OK) {
    regions_reset(g);
  }
  a->free_fn(a->ctx, (void *)w.stack);
  a->free_fn(a->ctx, order);
  return r;
}
