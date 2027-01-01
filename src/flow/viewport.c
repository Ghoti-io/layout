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
 * The initial containing block (design.md §12): the root element's box in it, the viewport's scrollbars, the top layer and
 * the out-of-flow boxes the viewport contains.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flow_internal.h"
#include "block_internal.h"
#include "break_internal.h"
#include "float_internal.h"
#include "inline_internal.h"
#include "wrap_flow.h"

#include <stdint.h>
#include <string.h>

/* ---- the initial containing block ---- */

typedef struct ViewportLocal {
  const GLAY_Allocator * allocator;
  GLAY_FragmentBuilder * builder;
  GLAY_ConstraintSpace child_space;
  GLAY_LogicalOffset root_at;
  GLAY_LogicalOffset root_placed; /* root_at, moved by the root's `position: relative` */
  GLAY_Unit root_inline_end, root_block_end; /* the root's inline-end and block-end margins, as specified */
  GLAY_Unit root_margin[4];                  /* its used margins, physical */
  GMARK_CSS_Flow flow;
  /* The viewport's overflow (CSS Overflow 3, 3.3), its scrollbars shown and their gutters, and the initial containing
     block, which is its scrollport: the viewport less the gutters. */
  GLAY_OverflowUsed ov;
  bool inline_bar, block_bar;
  GLAY_Edges gutter;
  GLAY_LogicalSize icb;
  GLAY_LogicalSize port;      /* the viewport less the gutters, which `icb` is but where the environment locks it (CSS Sizing 4) */
  GLAY_Scrollport scrollport; /* the viewport, or where a document is laid out in a rectangle that, as the root's spaces carry it (glay__block_orthogonal_available()) */
  GLAY_BreakPoint * best;       /* a better break than the one taken, or NULL */
  GLAY_LayoutResult * root_res; /* held until the answer is made */
  bool clamped;
  bool embedded; /* GLAY_ViewportData::embedded */
  /* In a page the block is the page area, and nothing scrolls. `from`: the root's token, NULL where it begins; `whole`: no break may
     divide the root, of which `shown` is on earlier pages. */
  bool paged, whole;
  bool unpaged; /* a page's document laid out without one, to find where the exclusions are */
  const GLAY_BreakToken * from;
  GLAY_Unit shown;
  bool positioned_root; /* the root is absolutely or fixed positioned: placed as the other such boxes are */
  GLAY_MotionFrame motion; /* the initial containing block's boxes, for their offset paths */
  /* The boxes whose containing block is the initial containing block or the viewport: being laid out (`solving`), and
     what the tree's layouts refused. */
  GLAY_OofList oof;
  GLAY_OofSolve solve;
  bool solving;
  BlockLocal * boxes; /* in pages those that are on this one (icb_page.c), and `oof` is empty */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  /* The exclusions the initial containing block is the containing block of (wrap_flow.h): those found in this laying, or those of the one
     before, which this one keeps, its content `wrap`ping around them; the next of them to lay out again, and whether it was asked for. */
  const GLAY_FlowProps * props;
  GLAY_WrapSet found, set;
  GLAY_ContextFrame frame;
  GLAY_WrapContext * wrap;
  GLAY_WrapContext * told; /* the root, or the exclusion asked for */
  size_t next;
  bool asked;
  /* The initial containing block's line grid (CSS Line Grid 1), made from the root's style once a box reads one; and how far down it the
     root's `box-snap` has moved the root, in so many moves. */
  GLAY_LineGrid grid;
  GLAY_Unit root_end; /* the space `box-snap` puts at the root's end */
  GLAY_Unit lowered;
  GLAY_Unit kept, kept_end; /* one of the places it was moved to, glay__round_kept(), as BlockLineGrid::kept_to is, */
  bool kept_free;
  bool once;          /* and it was again, so that none settles: it is moved once more from where it was */
  bool stepped;       /* and before that by what `block-step-size` puts in its block-start margin, which is found */
  GLAY_Unit step;
  uint32_t moves;
} ViewportLocal;

static void viewport_free(ViewportLocal * l) {
  glay_fragment_builder_discard(l->builder);
  glay_layout_result_unref(l->root_res);
  glay__wrap_set_free(&l->found);
  glay__wrap_set_free(&l->set);
  glay__wrap_unref(l->wrap);
  glay__wrap_unref(l->told);
  glay__wrap_unref(l->solve.told);
  glay_break_point_unref(l->best);
  glay__icb_boxes_free(l->boxes);
  glay__anchor_free(&l->solve);
  glay__oof_free(l->allocator, &l->oof);
  l->allocator->free_fn(l->allocator->ctx, l->refusals);
  l->allocator->free_fn(l->allocator->ctx, l);
}

static GLAY_Result viewport_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  ViewportLocal * l = (ViewportLocal *)user;
  return glay__block_refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

/* The viewport's answer reads the whole environment and the flow, which every space below it is made from. */
static void viewport_absorb(void * user, const GLAY_Dependencies * deps) {
  (void)user;
  (void)deps;
}

static GLAY_Result viewport_refusals(ViewportLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r;
  for (size_t i = 0; i < o->refusal_count; i++) {
    if ((r = glay__block_refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, o->refusals[i].box,
             o->refusals[i].feature, o->refusals[i].step, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

static GLAY_Result viewport_took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  ViewportLocal * l = (ViewportLocal *)user;
  GLAY_ExclusionSide side;
  GLAY_Result r = viewport_refusals(l, res, error);
  if (r != GLAY_OK || l->set.count || l->paged || !glay__wrap_flow(l->props, e->box, &side)) {
    return r; /* (in pages icb_page.c sees them) */
  }
  return glay__wrap_set_note(l->allocator, l->props, &l->found, e->box, NULL, res, glay__fragment_builder_child_count(l->builder) - 1, error);
}

/* What `box`, with its border box at `rect`, wraps around of `wrap`. */
static GLAY_Result viewport_into(ViewportLocal * l, const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LogicalRect * rect,
    GLAY_WrapContext ** out, GLAY_Error * error) {
  return glay__wrap_into(l->allocator, l->props, &l->frame, &l->flow, box, wrap, rect, out, &l->clamped, error);
}

static GLAY_Result viewport_wrap(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error) {
  ViewportLocal * l = (ViewportLocal *)user;
  /* In pages an exclusion is laid out as any other box, and wraps around what is painted over it. */
  const GLAY_WrapItem * own = l->set.fragmented ? glay__wrap_set_find(&l->set, box) : NULL;
  return viewport_into(l, box, own ? glay__wrap_set_over(&l->set, l->wrap, (size_t)(own - l->set.item)) : l->wrap, rect, out, error);
}

/* A box the initial containing block has at `offset` on its offset path, if it has one (Motion Path 1), whose containing block it is:
   viewport_frame(). `*out` is a new reference, to the placed copy or to `f`. */
static GLAY_Result viewport_moved(ViewportLocal * l, const GLAY_Fragment * f, GLAY_LogicalOffset offset, GLAY_Fragment ** out,
    GLAY_Error * error) {
  const bool horizontal = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  const GLAY_LogicalRect own = {offset, glay_fragment_size_in(f, &l->flow)};
  GLAY_PhysicalRect at;
  memset(&at, 0, sizeof at);
  if (glay_logical_to_physical(&l->flow, horizontal ? l->icb.inline_size : l->icb.block_size, horizontal ? l->icb.block_size : l->icb.inline_size,
          &own, &at, &l->clamped) != GLAY_OK) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "The viewport's flow is outside markup's enumerations", NULL);
  }
  return glay__fragment_place(f, glay_unit_to_px(at.x), glay_unit_to_px(at.y), glay__motion_through, glay__motion_place, &l->motion, out, error);
}

/* The exclusions kept, in the places they had; each asked for again where others are over it: `*waiting` for one. */
static GLAY_Result viewport_settle(GLAY_ModeStep * step, ViewportLocal * l, bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  if (l->set.fragmented) {
    return GLAY_OK;
  }
  for (size_t i = 0; !l->next && !l->asked && i < l->set.count; i++) {
    if (l->set.item[i].placed == SIZE_MAX && (r = glay__wrap_set_place(&l->set, i, l->builder, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!l->next && !l->asked) {
    glay__wrap_set_have(&l->set, &l->oof, 0);
  }
  for (; l->next < l->set.count; l->next++) {
    const GLAY_WrapItem * it = &l->set.item[l->next];
    const GLAY_LayoutResult * res = it->res;
    GLAY_WrapContext * over = NULL;
    if (l->asked) {
      res = glay_step_child_layout(step);
      l->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "An exclusion answered with no layout", "wrap-flow");
      }
      GLAY_Fragment * moved = NULL;
      if ((r = viewport_moved(l, glay_layout_result_fragment(res), it->rect.offset, &moved, error)) != GLAY_OK) {
        return r;
      }
      glay__fragment_builder_replace_child(l->builder, it->placed, moved);
      glay_fragment_unref(moved);
    }
    else if ((r = viewport_into(l, it->box, glay__wrap_set_over(&l->set, l->wrap, l->next), &it->rect, &over, error)) != GLAY_OK) {
      return r;
    }
    else if (over && glay_unit_cmp(glay__wrap_end(over), glay_unit_zero()) > 0) {
      glay__wrap_unref(l->told);
      l->told = NULL;
      r = glay__wrap_hold(l->allocator, over, glay__wrap_block_size(&l->flow, it->box, it->rect.size), &l->told, error);
      glay__wrap_unref(over);
      if (r != GLAY_OK) {
        return r;
      }
      l->child_space = *glay_layout_result_key(it->res);
      l->child_space.environment = glay_step_space(step)->environment;
      l->child_space.wrap = l->told;
      l->asked = *waiting = true;
      glay_step_layout(step, it->box, &l->child_space);
      return GLAY_OK;
    }
    glay__wrap_unref(over);
    const size_t had = l->oof.count;
    if ((r = viewport_refusals(l, res, error)) != GLAY_OK ||
        (r = glay__oof_take(l->allocator, &l->oof, res, &l->flow, it->placed, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__wrap_set_have(&l->set, &l->oof, had);
  }
  return GLAY_OK;
}

/* All is laid out as if nothing were to wrap around the exclusions found: what is to, for the next laying. */
static GLAY_Result viewport_exclude(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, GLAY_Error * error) {
  const GLAY_LogicalOffset origin = {glay_unit_zero(), glay_unit_zero()};
  const GLAY_Box * lacks;
  GLAY_WrapHolder h;
  GLAY_Result r;
  memset(&h, 0, sizeof h);
  h.props = vd->props;
  h.tree = vd->inl ? vd->inl->tree : NULL;
  h.limits = glay_step_limits(step);
  h.box = glay_step_box(step);
  h.flow = l->flow;
  h.cb_inline = l->icb.inline_size;
  h.clamped = &l->clamped;
  if ((r = glay__wrap_set_ready(&l->found, &h, &l->builder, &lacks, error)) != GLAY_OK) {
    return r;
  }
  if (lacks) {
    return glay__block_fail(error, GLAY_ERR_UNSUPPORTED, "shape-outside: an image, with no image_alpha callback in the styled tree", "shape-outside");
  }
  l->set = l->found;
  memset(&l->found, 0, sizeof l->found);
  l->frame = glay__context_frame(&l->flow, origin, l->icb.inline_size);
  /* (What is wrapped around from outside: the page floats at a page's sides.) */
  glay__wrap_unref(l->wrap);
  l->wrap = NULL;
  return glay__wrap_set_context(l->props, &l->set, &l->frame, glay_step_space(step)->wrap, &l->wrap, error);
}

void glay__viewport_release(const GLAY_Mode * mode, void * local) {
  ViewportLocal * l = (ViewportLocal *)local;
  (void)mode;
  if (l) {
    viewport_free(l);
  }
}

/* The initial containing block for the scrollbars shown: the viewport's size (CSS 2 §10.1), in the root's writing mode,
   less the gutters (the scrollbars are outside it). An orthogonal flow's fallback is the whole viewport, the scrollbars'
   room included, as both pinned browsers have it. */
static void viewport_icb(ViewportLocal * l, const GLAY_Environment * env) {
  GLAY_Unit zero = glay_unit_zero();
  bool horizontal = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  glay__overflow_gutters(&l->ov, &l->flow, l->inline_bar, l->block_bar, &l->gutter);
  l->port.inline_size = horizontal ? glay__viewport_width(env) : glay__viewport_height(env);
  l->port.block_size = horizontal ? glay__viewport_height(env) : glay__viewport_width(env);
  l->scrollport.inline_size.kind = GLAY_SIZE_DEFINITE;
  l->scrollport.inline_size.value = l->port.inline_size;
  l->scrollport.block_size.kind = GLAY_SIZE_DEFINITE;
  l->scrollport.block_size.value = l->port.block_size;
  l->icb = l->port;
  if (env->lock_icb_width) {
    *(horizontal ? &l->icb.inline_size : &l->icb.block_size) = glay__device(env->icb_width, glay__device_pixel_ratio(env));
  }
  if (env->lock_icb_height) {
    *(horizontal ? &l->icb.block_size : &l->icb.inline_size) = glay__device(env->icb_height, glay__device_pixel_ratio(env));
  }
  GLAY_LogicalSize * const sizes[2] = {&l->port, &l->icb};
  for (int i = 0; i < 2; i++) {
    sizes[i]->inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(sizes[i]->inline_size, l->gutter.inline_start, &l->clamped),
        l->gutter.inline_end, &l->clamped), zero);
    sizes[i]->block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(sizes[i]->block_size, l->gutter.block_start, &l->clamped),
        l->gutter.block_end, &l->clamped), zero);
  }
}

/* Ask for the root's layout in l->child_space: on a page, as one that begins at root_at in it. */
static void viewport_lay(GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_BreakPoint * at = space->stop_at;
  *glay_step_state(step) = 1;
  l->child_space.placed = space->placed; /* those that begin on an earlier page than the one that found them */
  if (!l->paged || l->whole) {
    glay_step_layout(step, root, &l->child_space);
    return;
  }
  l->child_space.fragmentainer = space->fragmentainer;
  l->child_space.fragmentainer.followed = false;
  l->child_space.fragmentainer.block_offset = l->root_at.block_offset;
  l->child_space.fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_EDGES; /* its margins are cut here */
  l->child_space.stop_at = at && glay_break_point_place(at) == GLAY_BREAK_INSIDE_CHILD ? glay_break_point_inner(at) : NULL;
  if (l->from && !glay_break_token_before(l->from)) {
    glay_step_resume(step, root, &l->child_space, l->from);
  }
  else {
    glay_step_layout(step, root, &l->child_space);
  }
}

/* Ask for the root: its layout in the initial containing block, or first its measure when an intrinsic keyword in its
   inline size reads it, or a table's size does (`have` its sizes once measured). `shown`: only find the place of a table that
   collapsed columns made as wide as that. */
static GLAY_Result viewport_ask(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root,
    const GLAY_MeasureResult * have, const GLAY_Unit * shown, GLAY_Error * error) {
  const GLAY_FlowProps * props = vd->props;
  const GMARK_CSS_Computed_Style * rs = glay__block_style_of(root);
  uint32_t * state = glay_step_state(step);
  GLAY_InlineUsed used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Size block, inl;
  GLAY_AlignPosition at;
  GLAY_AlignSafety safety;
  bool needs = false, fit, floats;
  GLAY_ExclusionSide side = GLAY_EXCLUSION_INLINE_START;
  const bool table = glay__table_wrapper(root);
  GLAY_TableIntrinsic sizes;
  GLAY_Unit captions = glay_unit_zero();
  GLAY_Result r;
  if (have) {
    sizes.sizes.min_content = glay_measure_result_min_content(have);
    sizes.sizes.max_content = glay_measure_result_max_content(have);
    sizes.automatic = glay__measure_result_table_automatic(have);
    sizes.edges = glay__measure_result_table_edges(have);
    captions = glay__measure_result_table_captions(have);
  }
  if (!rs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "The root box has no style", NULL);
  }
  block.kind = GLAY_SIZE_DEFINITE;
  block.value = l->icb.block_size;
  if (l->embedded) {
    /* The root's border box is the fixed containing block: placed at its start, its sizes imposed. */
    memset(&l->root_at, 0, sizeof l->root_at);
    memset(&l->root_placed, 0, sizeof l->root_placed);
    l->root_inline_end = l->root_block_end = glay_unit_zero();
    glay__child_space(&l->flow, l->icb.inline_size, &block, &block, l->icb.inline_size, glay_step_space(step)->environment,
        &l->scrollport, &l->child_space);
    l->child_space.fixed_block = block;
    *state = 1;
    glay_step_layout(step, root, &l->child_space);
    return GLAY_OK;
  }
  if ((r = glay__read_margins(props, rs, &l->flow, l->icb.inline_size, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (l->from && !glay_break_token_before(l->from)) {
    bs.value = glay_unit_neg(l->shown); /* it goes on, or a slice of it does */
  }
  else if (l->from) {
    /* It had no room on the page before, perhaps for its margin alone, which the break truncates; and could not begin on any page
       where one longer than the page were kept. */
    const GMARK_CSS_Value * v = gmark_css_computed_root(rs, props->margin_break);
    if (!(v && glay__is_keyword(v, "keep")) || glay_unit_cmp(bs.value, l->icb.block_size) >= 0) {
      bs.value = glay_unit_zero();
    }
  }
  {
    /* The root has no parent: `auto` is normal (CSS Box Alignment 3, 6.1), and any other value aligns it in the initial
       containing block. */
    GMARK_CSS_Flow rf = gmark_css_computed_flow(rs);
    if ((r = glay__block_child_justify(props, NULL, &l->flow, rs, &rf, is, ie, &at, &safety, &fit, error)) != GLAY_OK) {
      return r;
    }
  }
  /* A root that floats is as wide as its content (CSS 2 §10.3.5), and nothing aligns it. */
  floats = vd->inl && glay__float_side(gmark_css_computed_root(rs, vd->inl->p.float_), &l->flow, &side);
  if (floats) {
    at = GLAY_ALIGN_NORMAL;
    fit = true;
  }
  /* A replaced root (its `content` one image) is as wide as its content, not stretched: "`normal` behaves as `start`" for a replaced
     box (CSS Box Alignment 3, 6.1). */
  fit = fit || (glay__box_replaced(root) != NULL && at == GLAY_ALIGN_NORMAL);
  inl.kind = GLAY_SIZE_DEFINITE;
  inl.value = l->icb.inline_size;
  if (table) {
    needs = !have && !shown;
    if (!needs) {
      if (shown) {
        used.border_box = *shown;
      }
      else if ((r = glay__table_inline_size(props, root, &l->flow, &inl, &inl, &block, &block, 0, inl.value, inl.value,
               at != GLAY_ALIGN_NORMAL && !fit, &sizes, &used.border_box, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      glay__solve_inline_margins(l->icb.inline_size, used.border_box, is, ie, &used.margin_start, &used.margin_end, &l->clamped);
    }
  }
  else if ((r = glay__block_inline_size(props, rs, &l->flow, l->icb.inline_size, &block, &block, 0, fit, have ? &sizes.sizes : NULL, NULL,
                &used, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    glay__measure_space(&l->flow, &inl, &block, &block, glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    *state = 2;
    glay_step_measure(step, root, &l->child_space);
    return GLAY_OK;
  }
  if (at != GLAY_ALIGN_NORMAL) {
    used.margin_start = glay__block_justify(at, safety, l->icb.inline_size, is, ie, used.border_box, &l->clamped);
  }
  if (floats) {
    /* The only float of its formatting context, at the start of the initial containing block (§9.5.1). */
    GLAY_LogicalOffset origin = {glay_unit_zero(), glay_unit_zero()};
    GLAY_ContextFrame frame = glay__context_frame(&l->flow, origin, l->icb.inline_size);
    GLAY_FloatPlace place;
    GLAY_Exclusion put;
    GLAY_Edges margins;
    memset(&margins, 0, sizeof margins);
    margins.inline_start = is.value; /* (`auto` is 0) */
    margins.inline_end = ie.value;
    memset(&place, 0, sizeof place);
    place.side = side;
    place.inline_end = l->icb.inline_size;
    place.size.inline_size = used.border_box;
    place.size = glay__float_margin_box(place.size, &margins, &l->clamped);
    glay__float_position(NULL, &place, &put, NULL, &l->clamped);
    used.margin_start = glay__float_border_offset(glay__context_to_box(&frame, put.rect, &l->clamped).offset, &margins, &l->clamped)
                            .inline_offset;
  }
  /* "Margins of the root element's box do not collapse" (§8.3.1): it is placed at its margins. */
  l->root_at.inline_offset = used.margin_start;
  l->root_at.block_offset = glay_unit_add(glay_unit_add(bs.value, l->step, &l->clamped), l->lowered, &l->clamped);
  l->root_placed = l->root_at;
  {
    GLAY_InsetBasis basis = {&l->flow, l->icb.inline_size, block};
    if ((r = glay__relative_offset(props, rs, &basis, &l->root_placed, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  l->root_inline_end = ie.value;
  l->root_block_end = be.value;
  glay__physical_edges(&l->flow, glay__block_used_start_margin(is, used.margin_start),
      glay__block_end_margin(at, l->icb.inline_size, is, ie, used.border_box, used.margin_start, &l->clamped), bs.value, be.value,
      l->root_margin);
  if (shown) {
    return GLAY_OK;
  }
  glay__child_space(&l->flow, l->icb.inline_size, &block, &block, used.border_box, glay_step_space(step)->environment,
      &l->scrollport, &l->child_space);
  l->child_space.table_captions = captions;
  if (props->line_grids && vd->inl) {
    if (!l->grid.active && (r = glay__line_grid_make(vd->inl, rs, &l->flow, &l->grid, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    l->child_space.line_grid = glay__line_grid_at(&l->grid, l->root_at.block_offset);
    l->child_space.line_grid.end = l->root_end;
  }
  if (l->wrap) {
    const GLAY_LogicalRect rect = {l->root_at, {used.border_box, glay_unit_zero()}}; /* (its height decides nothing of what is round it) */
    glay__wrap_unref(l->told);
    l->told = NULL;
    if ((r = viewport_wrap(l, root, &rect, &l->told, error)) != GLAY_OK) {
      return r;
    }
    l->child_space.wrap = l->told;
  }
  viewport_lay(step, l, root);
  return GLAY_OK;
}

/* Grow `extent`, from the scroll origin, to the ends of `r`. */
static void extend(GLAY_LogicalSize * extent, const GLAY_LogicalRect * r, bool * clamped) {
  extent->inline_size = glay_unit_max_of(extent->inline_size, glay_unit_add(r->offset.inline_offset, r->size.inline_size, clamped));
  extent->block_size = glay_unit_max_of(extent->block_size, glay_unit_add(r->offset.block_offset, r->size.block_size, clamped));
}

/* The initial containing block's boxes as an offset path in it names them: all its own rectangle. */
static GLAY_Result viewport_frame(const GLAY_ViewportData * vd, ViewportLocal * l, GLAY_Error * error) {
  GLAY_LogicalRect icb;
  GLAY_PhysicalRect p;
  GLAY_Unit w, h;
  if (gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    w = l->icb.inline_size;
    h = l->icb.block_size;
  }
  else {
    w = l->icb.block_size;
    h = l->icb.inline_size;
  }
  memset(&l->motion, 0, sizeof l->motion);
  l->motion.props = vd->props;
  l->motion.allocator = l->allocator;
  l->motion.tree = vd->inl->tree;
  l->motion.url_read = &vd->inl->url_shape_read;
  l->motion.clamped = &l->clamped;
  icb.offset.inline_offset = glay_unit_zero();
  icb.offset.block_offset = glay_unit_zero();
  icb.size = l->icb;
  memset(&p, 0, sizeof p);
  if (glay_logical_to_physical(&l->flow, w, h, &icb, &p, &l->clamped) != GLAY_OK) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "The viewport's flow is outside markup's enumerations", NULL);
  }
  for (int k = 0; k < GLAY_MOTION_BOXES; k++) {
    glay__block_frame_box(&p, l->motion.boxes[k]);
  }
  return GLAY_OK;
}

/* The root box on its offset path. */
static GLAY_Result viewport_place_root(const GLAY_ViewportData * vd, ViewportLocal * l, const GLAY_Fragment * rf,
    GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_Result r;
  if (l->embedded) {
    *out = glay_fragment_ref((GLAY_Fragment *)glay__mutable(rf));
    return GLAY_OK;
  }
  if ((r = viewport_frame(vd, l, error)) != GLAY_OK) {
    return r;
  }
  return viewport_moved(l, rf, l->root_placed, out, error);
}

/* The boxes the initial containing block and the viewport contain are laid out from here: the initial containing block
   is the absolutely positioned boxes', and the viewport, or an embedded layout's rectangle, the fixed ones'. */
static GLAY_Result viewport_solving(const GLAY_ViewportData * vd, ViewportLocal * l, const GLAY_Box * root,
    const GLAY_Environment * env, GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  GLAY_Result r;
  if ((r = viewport_frame(vd, l, error)) != GLAY_OK) {
    return r;
  }
  glay__anchor_free(s);
  memset(s, 0, sizeof *s);
  s->props = vd->props;
  s->allocator = l->allocator;
  s->holder_box = root;
  s->max_options = glay__box_tree_max_options(glay__box_tree(root));
  s->max_layouts = glay__box_tree_max_layouts(glay__box_tree(root));
  s->tree = vd->inl ? vd->inl->tree : NULL;
  s->inline_mode = vd->inl ? &vd->inl->inline_mode : NULL;
  s->flow = l->flow;
  s->holder = l->icb;
  s->cb.size = l->icb;
  s->scrollport = &l->scrollport;
  s->fixed_size = !l->embedded && (env->lock_icb_width || env->lock_icb_height) ? &l->port : NULL;
  s->environment = env;
  s->absolute = s->fixed = true;
  s->scrolls = !l->embedded;
  s->viewport = !l->embedded;
  s->motion = &l->motion;
  s->user = l;
  s->refuse = viewport_refuse;
  s->absorb = viewport_absorb;
  s->took = viewport_took;
  s->wrap = viewport_wrap;
  s->lines_env = vd->inl;
  s->lines = l->grid; /* (its lines_box is none: the root's parent) */
  s->clamped = &l->clamped;
  l->solving = true;
  return GLAY_OK;
}

/* The margin boxes of the root element's fragment boxes, in `round` at `at`, as far as they go inline: from the origin into `*out`, whose block
   size stays. The margins are as specified, as those of the one box of a root element are. */
static GLAY_Result viewport_inline_ends(ViewportLocal * l, const GLAY_FlowProps * props, const GLAY_Fragment * round, GLAY_LogicalOffset at, GLAY_LogicalRect * out,
    GLAY_Error * error) {
  for (size_t i = 0; i < glay_fragment_child_count(round); i++) {
    const GLAY_Fragment * f = glay_fragment_child(round, i);
    const GLAY_Unit from = glay_unit_add(at.inline_offset, glay_fragment_child_offset(round, i).inline_offset, &l->clamped);
    GLAY_Unit end = glay_unit_add(from, glay_fragment_size_in(f, &l->flow).inline_size, &l->clamped);
    GLAY_Margin is, ie, bs, be;
    const GLAY_Result r = glay__read_margins(props, glay__block_style_of(glay_fragment_box(f)), &l->flow, l->icb.inline_size, &is, &ie, &bs, &be, &l->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    end = glay_unit_add(end, ie.value, &l->clamped);
    out->size.inline_size = glay_unit_max_of(out->size.inline_size, end);
  }
  return GLAY_OK;
}

/* The boxes of the top layer, the initial containing block's beside the root's (CSS Positioned Layout 4): absolutely or
   fixed positioned, their static position the block's start. */
static GLAY_Result viewport_top(ViewportLocal * l, const GLAY_Box * root, GLAY_Error * error) {
  for (const GLAY_Box * b = glay_box_next_sibling(root); b; b = glay_box_next_sibling(b)) {
    GLAY_Oof e;
    GLAY_Result r;
    memset(&e, 0, sizeof e);
    e.box = b;
    e.rect.size.inline_size = l->icb.inline_size;
    e.static_flow = l->flow;
    e.child = SIZE_MAX;
    if ((r = glay__oof_add(l->allocator, &l->oof, &e, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* A positioned root: no part of any flow, it is the first box the initial containing block lays out as one it contains,
   its static position the block's start. */
static GLAY_Result viewport_positioned_root(const GLAY_ViewportData * vd, ViewportLocal * l, const GLAY_Box * root,
    const GLAY_Environment * env, GLAY_Error * error) {
  GLAY_Oof e;
  GLAY_Result r;
  if ((r = viewport_solving(vd, l, root, env, error)) != GLAY_OK) {
    return r;
  }
  memset(&e, 0, sizeof e);
  e.box = root;
  e.rect.size.inline_size = l->icb.inline_size;
  e.static_flow = l->flow;
  e.child = SIZE_MAX;
  l->positioned_root = true;
  if ((r = glay__oof_add(l->allocator, &l->oof, &e, error)) != GLAY_OK) {
    return r;
  }
  return viewport_top(l, root, error);
}

/* Begin a page: its area is the initial containing block. `*lay`: the root is to be laid out in it. */
static GLAY_Result viewport_page(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root, bool * lay,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_BreakToken * t = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  l->icb.inline_size = space->available_inline.value;
  l->icb.block_size = space->available_block.value;
  l->port = l->icb;
  l->scrollport.inline_size = space->available_inline;
  l->scrollport.block_size = space->available_block;
  *lay = root != NULL;
  if (!root) {
    return GLAY_OK;
  }
  if (t && glay_break_token_child_count(t) && (glay_break_token_child_count(t) != 1 || glay_break_token_box(glay_break_token_child(t, 0)) != root)) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "The initial containing block was resumed from another mode's break token", NULL);
  }
  if (space->fragmentainer.blank || glay__box_out_of_flow(root) != GLAY_IN_FLOW || (t && !glay_break_token_child_count(t))) {
    *lay = false; /* it is one of the positioned boxes, or they alone go on */
    return GLAY_OK;
  }
  l->from = t ? glay_break_token_child(t, 0) : NULL;
  l->whole = glay__break_never(vd->props, &l->flow, &space->fragmentainer, root);
  if (l->whole && l->from) {
    l->shown = glay_break_token_consumed_block_size(l->from);
  }
  return GLAY_OK;
}

/* The page's content is laid out, `frag` being the root's at `top`, NULL where none of it is here: the boxes that the initial containing block
   contains follow. */
static GLAY_Result viewport_boxes(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root, const GLAY_Fragment * frag,
    GLAY_Unit top, GLAY_Error * error) {
  const GLAY_BreakToken * from = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  const GLAY_Unit left = glay_unit_sub(l->icb.block_size, top, &l->clamped);
  GLAY_BreakToken * t = frag ? glay_break_token_ref((GLAY_BreakToken *)glay__mutable(glay_fragment_break_token(frag))) : NULL;
  GLAY_Result r;
  if (frag && l->whole && glay_unit_cmp(glay_fragment_size_in(frag, &l->flow).block_size, left) > 0) {
    /* What is not divided is shown in slices, as in a block container (CSS Fragmentation 3, 4.4). */
    GLAY_BreakTokenInit init;
    memset(&init, 0, sizeof init);
    init.box = root;
    init.ended = true;
    init.consumed_block_size = left;
    if ((r = glay_break_token_create(l->allocator, &init, &t, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!from && glay__box_out_of_flow(root) != GLAY_IN_FLOW) {
    r = viewport_positioned_root(vd, l, root, glay_step_space(step)->environment, error);
  }
  else {
    l->positioned_root = !frag;
    r = viewport_solving(vd, l, root, glay_step_space(step)->environment, error);
    r = r != GLAY_OK || from ? r : viewport_top(l, root, error);
  }
  if (r == GLAY_OK) {
    r = glay__icb_boxes(vd, step, l->builder, l->icb, from, t, &l->oof, &l->solve, &l->boxes, error);
  }
  if (r == GLAY_OK) {
    glay__icb_boxes_wrap(l->boxes, &l->set, l, viewport_wrap);
  }
  glay_break_token_unref(t);
  return r;
}

/* They are laid out: what they come to is the page's. */
static GLAY_Result viewport_boxes_end(GLAY_ModeStep * step, ViewportLocal * l, GLAY_Error * error) {
  BlockLocal * b = l->boxes;
  GLAY_Result r = glay__icb_boxes_end(step, b, error);
  if (r != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < b->refusal_count; i++) {
    if ((r = viewport_refuse(l, b->refusals[i].box, b->refusals[i].feature, b->refusals[i].step, error)) != GLAY_OK) {
      return r;
    }
  }
  l->clamped = l->clamped || b->clamped;
  if (b->brk.token) {
    glay_fragment_builder_set_break_token(l->builder, b->brk.token);
  }
  return GLAY_OK;
}

/* The layout begins, l->paged and l->unpaged saying how: `*asked` where the root or its sizes are asked for. */
static GLAY_Result viewport_begin(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root, bool * asked,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Environment * env = space->environment;
  uint32_t * state = glay_step_state(step);
  GLAY_Result r;
  *asked = false;
  if (l->paged) {
    l->embedded = false;
  }
  else if (l->unpaged) {
    /* The first page's area, as often as there are pages (design.md section 18), with nothing that scrolls. */
    l->embedded = false;
    l->icb.inline_size = space->available_inline.value;
    l->icb.block_size = space->available_block.value;
    l->port = l->icb;
    l->scrollport.inline_size = space->available_inline;
    l->scrollport.block_size = space->available_block;
  }
  else if (l->embedded) {
    /* The containing block is the space's rectangle: no viewport overflow propagates to it (`l->ov` is zeroed,
       visible, with no scrollbars). */
    l->icb.inline_size = space->available_inline.value;
    l->icb.block_size = space->available_block.value;
    l->port = l->icb;
    l->scrollport.inline_size = space->available_inline;
    l->scrollport.block_size = space->available_block;
  }
  else {
    glay__overflow_read_viewport(vd->props, vd->style, !root ? NULL : glay__block_style_of(glay__box_root_element(glay_step_box(step))), env,
        &l->ov);
    l->inline_bar = glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
    l->block_bar = glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
    viewport_icb(l, env);
  }
  if (l->paged) {
    bool lay;
    if ((r = viewport_page(vd, step, l, root, &lay, error)) != GLAY_OK) {
      return r;
    }
    if (lay) {
      *asked = true;
      return viewport_ask(vd, step, l, root, NULL, NULL, error);
    }
    if (root) {
      *state = 1;
      return viewport_boxes(vd, step, l, root, NULL, glay_unit_zero(), error);
    }
  }
  else if (root) {
    if (!l->embedded && glay__box_out_of_flow(root) != GLAY_IN_FLOW) {
      *state = 1;
      return viewport_positioned_root(vd, l, root, env, error);
    }
    *asked = true;
    return viewport_ask(vd, step, l, root, NULL, NULL, error);
  }
  return GLAY_OK;
}

/* Drop what one laying made, for another: the exclusions and what wraps around them stay. */
static GLAY_Result viewport_drop(ViewportLocal * l, const GLAY_Box * box, GLAY_Error * error) {
  l->next = 0;
  l->lowered = l->step = glay_unit_zero();
  l->stepped = false;
  l->moves = 0;
  l->once = false;
  glay_fragment_builder_discard(l->builder);
  l->builder = NULL;
  glay_layout_result_unref(l->root_res);
  l->root_res = NULL;
  glay__anchor_free(&l->solve);
  l->solve.anchors = NULL;
  glay__oof_free(l->allocator, &l->oof);
  glay__icb_boxes_free(l->boxes);
  l->boxes = NULL;
  glay_break_point_unref(l->best);
  l->best = NULL;
  l->from = NULL;
  l->whole = l->positioned_root = false;
  l->shown = glay_unit_zero();
  l->refusal_count = 0;
  l->solving = false;
  return glay_fragment_builder_create(l->allocator, box, &l->flow, &l->builder, error);
}

/* In pages the exclusions are found by laying the document out without them: from there to the page. */
static GLAY_Result viewport_to_page(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root, bool * asked,
    GLAY_Error * error) {
  const GLAY_BreakToken * t = glay_step_op(step) == GLAY_OP_RESUME ? glay_step_break_token(step) : NULL;
  GLAY_Result r;
  l->unpaged = false;
  l->paged = true;
  l->set.fragmented = l->set.pages = l->set.count > 0;
  if (t) {
    size_t size;
    const void * data = glay_break_token_data(t, &size);
    BlockBreakData was;
    if (size != sizeof was) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "The initial containing block was resumed from another mode's break token", NULL);
    }
    memcpy(&was, data, sizeof was);
    l->set.passed = glay_unit_from_raw(was.passed, NULL);
  }
  glay__wrap_unref(l->wrap);
  l->wrap = NULL;
  if ((r = glay__wrap_set_context(l->props, &l->set, &l->frame, glay_step_space(step)->wrap, &l->wrap, error)) != GLAY_OK ||
      (r = viewport_drop(l, glay_step_box(step), error)) != GLAY_OK) {
    return r;
  }
  *glay_step_state(step) = 0;
  return viewport_begin(vd, step, l, root, asked, error);
}

/* A page found an exclusion that it did not know of: again, from where they are found. */
static GLAY_Result viewport_to_unpaged(const GLAY_ViewportData * vd, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root, bool * asked,
    GLAY_Error * error) {
  GLAY_Result r;
  glay__box_note_excludes(glay_step_box(step), true);
  l->paged = false;
  l->unpaged = true;
  if ((r = viewport_drop(l, glay_step_box(step), error)) != GLAY_OK) {
    return r;
  }
  *glay_step_state(step) = 0;
  return viewport_begin(vd, step, l, root, asked, error);
}

GLAY_Result glay__viewport_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_ViewportData * vd = (const GLAY_ViewportData *)mode->ctx;
  const GLAY_FlowProps * props = vd->props;
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_Box * root = glay_box_first_child(box);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  ViewportLocal * l = (ViewportLocal *)*local;
  const GLAY_Environment * env = space->environment;
  GLAY_LogicalRect area;
  GLAY_LogicalSize content;
  GLAY_FragmentScroll sc;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_MEASURE || (glay_step_op(step) == GLAY_OP_RESUME && space->fragmentainer.kind != GLAY_FRAGMENTATION_PAGE)) {
    return glay__block_fail(error, GLAY_ERR_UNSUPPORTED, "The initial containing block is only laid out", "initial containing block");
  }
  if (!env) {
    return glay__block_fail(error, GLAY_ERR_INVALID, "The initial containing block needs the environment's viewport", "environment");
  }
  if (*state == 0) {
    l = (ViewportLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory starting the initial containing block", NULL);
    }
    l->allocator = a;
    l->props = props;
    *local = l;
    l->wrap = glay__wrap_ref(space->wrap);
    l->flow = space->flow;
    if ((r = glay_fragment_builder_create(a, box, &l->flow, &l->builder, error)) != GLAY_OK) {
      return r;
    }
    l->embedded = vd->embedded;
    l->paged = space->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE;
    if (l->paged && glay__box_excludes(box)) {
      l->paged = false;
      l->unpaged = true;
    }
    bool asked;
    if ((r = viewport_begin(vd, step, l, root, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
  }
  else if (*state == 2) {
    /* The root's min-content and max-content sizes, which an intrinsic keyword in its inline size reads. Its report
       needs no carrying: the viewport's answer reads the whole environment and the flow, which the root's spaces are
       made from. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "The root box answered a measure with no sizes", NULL);
    }
    viewport_absorb(l, glay_measure_result_deps(res));
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    return viewport_ask(vd, step, l, root, res, NULL, error);
  }
  if (*state == 1 && !l->solving) {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    GLAY_Fragment * rf = NULL;
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "The root box answered with no layout", NULL);
    }
    const GLAY_Unit size = glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size;
    if (glay__table_wrapper(root) && !l->embedded && glay_unit_cmp(size, l->child_space.fixed_inline.value) < 0 &&
        (r = viewport_ask(vd, step, l, root, NULL, &size, error)) != GLAY_OK) {
      return r;
    }
    if ((l->grid.active || l->wrap) && !l->embedded && !l->stepped) {
      /* What its `block-step-size` puts before it says where it is in the grid, and what is round it: it is told, and that stays. */
      GLAY_Unit after;
      l->stepped = true;
      if ((r = glay__rhythm_margins(props, root, glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size,
               glay_unit_add(l->root_at.block_offset, l->root_block_end, &l->clamped), &l->step, &after, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (glay_unit_cmp(l->step, glay_unit_zero()) != 0) {
        return viewport_ask(vd, step, l, root, NULL, NULL, error);
      }
    }
    if (l->grid.active && !l->embedded) {
      GLAY_Unit to = l->root_at.block_offset, end = l->root_end;
      bool settled;
      if ((r = glay__line_grid_move(props, vd->inl, root, res, &l->flow, &l->grid, &to, &end, &settled, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!settled) {
        const bool free = glay_unit_cmp(glay__wrap_end(l->wrap), glay_unit_add(to, l->frame.at.block_offset, &l->clamped)) <= 0;
        const GLAY_Unit in_line = free ? glay__line_grid_at(&l->grid, to).offset : to;
        if (!l->once && l->moves && free == l->kept_free && glay_unit_cmp(in_line, l->kept) == 0 && glay_unit_cmp(end, l->kept_end) == 0) {
          l->once = true;
          l->moves = 0;
          l->lowered = l->root_end = glay_unit_zero();
          return viewport_ask(vd, step, l, root, NULL, NULL, error);
        }
        l->moves++;
        if (!l->once && l->moves > GLAY_LINE_GRID_MOVES) {
          if ((r = viewport_refuse(l, root, "box-snap: a box that no place in the grid settles", "7.Z9", error)) != GLAY_OK) {
            return r;
          }
        }
        else if (!l->once || l->moves == 1) {
          if (glay__round_kept(l->moves)) {
            l->kept = in_line;
            l->kept_free = free;
            l->kept_end = end;
          }
          l->lowered = glay_unit_add(l->lowered, glay_unit_sub(to, l->root_at.block_offset, &l->clamped), &l->clamped);
          l->root_end = end;
          return viewport_ask(vd, step, l, root, NULL, NULL, error);
        }
      }
    }
    if (l->paged && glay_fragment_break_token(glay_layout_result_fragment(res))) {
      l->root_block_end = glay_unit_zero(); /* its end edges are on a later page */
    }
    if (!l->embedded && !l->from && !(l->paged && glay_fragment_break_token(glay_layout_result_fragment(res)))) {
      /* Its outer block size may be rounded, by margins it is given here. */
      GLAY_Unit start, end, side[4];
      const GLAY_Unit had = glay_unit_add(l->step, l->lowered, &l->clamped);
      if ((r = glay__rhythm_margins(props, root, glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size,
               glay_unit_add(glay_unit_sub(l->root_at.block_offset, had, &l->clamped), l->root_block_end, &l->clamped), &start, &end,
               &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (l->stepped) {
        end = glay_unit_sub(glay_unit_add(start, end, &l->clamped), l->step, &l->clamped);
        start = glay_unit_zero(); /* (it is there) */
      }
      l->root_at.block_offset = glay_unit_add(l->root_at.block_offset, start, &l->clamped);
      l->root_placed.block_offset = glay_unit_add(l->root_placed.block_offset, start, &l->clamped);
      l->root_block_end = glay_unit_add(l->root_block_end, end, &l->clamped);
      glay__physical_edges(&l->flow, glay_unit_zero(), glay_unit_zero(), glay_unit_add(start, l->step, &l->clamped), end, side);
      for (int i = 0; i < 4; i++) {
        l->root_margin[i] = glay_unit_add(l->root_margin[i], side[i], &l->clamped);
      }
    }
    if ((r = viewport_place_root(vd, l, glay_layout_result_fragment(res), &rf, error)) != GLAY_OK) {
      return r;
    }
    r = glay_fragment_builder_add_child(l->builder, rf, l->root_placed, error);
    glay_fragment_unref(rf);
    if (r == GLAY_OK && glay_unit_cmp(l->shown, glay_unit_zero()) > 0) {
      glay__fragment_builder_set_child_again(l->builder, 0);
    }
    if (r == GLAY_OK) {
      GLAY_InsetBasis basis = {&l->flow, l->icb.inline_size, {GLAY_SIZE_DEFINITE, l->icb.block_size}};
      GLAY_Unit inset[4];
      unsigned sides = 0;
      glay__fragment_builder_set_child_margins(l->builder, 0, l->root_margin);
      r = glay__used_relative_insets(props, glay__block_style_of(root), &basis, &sides, inset, &l->clamped, error);
      if (r == GLAY_OK && sides) {
        glay__fragment_builder_set_child_insets(l->builder, 0, sides, inset);
      }
    }
    if (r == GLAY_OK && !l->embedded) {
      r = glay__mark_sticky(props, l->allocator, glay__block_style_of(root), &l->flow, l->icb.inline_size, false, l->builder, 0, NULL, &l->clamped, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    l->root_res = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    /* What the root's layout refused is the tree's, and what it propagated is contained here: the initial containing
       block is the absolutely positioned boxes', and the viewport, or an embedded layout's rectangle, the fixed ones'. */
    if ((r = viewport_refusals(l, res, error)) != GLAY_OK ||
        (r = glay__oof_take(a, &l->oof, res, &l->flow, 0, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (l->paged) {
      if ((r = viewport_boxes(vd, step, l, root, glay_layout_result_fragment(res), l->root_at.block_offset, error)) != GLAY_OK ||
          (r = glay__placed_join(a, &l->boxes->placed_boxes, glay_layout_result_outputs(res)->placed, NULL, error)) != GLAY_OK) {
        return r;
      }
      if (glay__fragmentainer_better(res) && /* (where it ends, no positioned box moves it to an earlier break) */
          (r = glay_break_point_create(a, box, GLAY_BREAK_INSIDE_CHILD, 0, glay_break_point_appeal(glay_layout_result_outputs(res)->best_break),
               glay_layout_result_outputs(res)->best_break, &l->best, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = viewport_solving(vd, l, root, env, error)) != GLAY_OK || (r = viewport_top(l, root, error)) != GLAY_OK) {
      return r;
    }
    else if (l->oof.count && !l->set.count && !l->embedded &&
        (r = glay__wrap_set_note(a, props, &l->found, root, NULL, res, 0, error)) != GLAY_OK) {
      /* It is itself an exclusion to the boxes that are beside it in the initial containing block. */
      return r;
    }
  }
  /* What the viewport scrolls over is the initial containing block itself where the root generates no box. */
  area.offset.inline_offset = zero;
  area.offset.block_offset = zero;
  area.size = l->port;
  memset(&content, 0, sizeof content);
  while (l->solving) {
    const GLAY_Fragment * rf;
    GLAY_LogicalOffset at;
    GLAY_LogicalRect contrib, margin;
    GLAY_LogicalOffset start = {zero, zero};
    bool again = false, waiting = false;
    bool shows = glay_unit_cmp(l->ov.thickness, zero) > 0;
    area.offset.inline_offset = zero;
    area.offset.block_offset = zero;
    area.size = l->port;
    memset(&content, 0, sizeof content);
    if (l->next < l->set.count && ((r = viewport_settle(step, l, &waiting, error)) != GLAY_OK || waiting)) {
      return r;
    }
    if (l->boxes && ((r = glay__icb_boxes_run(step, l->boxes, &waiting, error)) != GLAY_OK || waiting)) {
      return r;
    }
    if (l->boxes && l->boxes->excl.again && !l->set.count) {
      bool asked;
      if ((r = viewport_to_unpaged(vd, step, l, root, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      continue;
    }
    if (l->boxes && (r = viewport_boxes_end(step, l, error)) != GLAY_OK) {
      return r;
    }
    if (l->oof.count && ((r = glay__oof_run(&l->solve, step, l->builder, &l->oof, &waiting, error)) != GLAY_OK || waiting)) {
      return r;
    }
    /* The viewport's scrollable overflow (CSS Overflow 3, 3.3): the initial containing block, what the root adds unless
       its border box is wholly before the scroll origin, the initial containing block's start, and the root's margin
       box, its in-flow content (the viewport has no padding); and what each box it is the containing block of adds, but a
       fixed one, which does not scroll with it. */
    for (size_t i = 0; i < glay__fragment_builder_child_count(l->builder); i++) {
      const GLAY_Fragment * f = glay__fragment_builder_child(l->builder, i, &at);
      if (!glay__fragment_builder_child_fixed(l->builder, i) &&
          !glay__fragment_unreachable(f, at, &l->flow, l->port, start, &l->clamped) &&
          glay__fragment_contribution(f, at, &l->flow, l->port, NULL, &contrib, &l->clamped)) {
        glay__logical_rect_union(&area, &contrib, &l->clamped);
        extend(&content, &contrib, &l->clamped);
      }
    }
    if (!l->positioned_root) {
      rf = glay__fragment_builder_child(l->builder, 0, &at);
      margin.size.inline_size = glay_unit_max_of(glay_unit_add(glay_unit_add(l->root_at.inline_offset,
          glay_fragment_size_in(rf, &l->flow).inline_size, &l->clamped), l->root_inline_end, &l->clamped), zero);
      margin.size.block_size = glay_unit_max_of(glay_unit_add(glay_unit_add(l->root_at.block_offset,
          glay_fragment_size_in(rf, &l->flow).block_size, &l->clamped), l->root_block_end, &l->clamped), zero);
      margin.offset.inline_offset = zero;
      margin.offset.block_offset = zero;
      glay__logical_rect_union(&area, &margin, &l->clamped);
      extend(&content, &margin, &l->clamped);
      if (glay__box_roots(root)) {
        /* (Its boxes' block-end margins are in the box round them.) */
        if ((r = viewport_inline_ends(l, props, rf, at, &margin, error)) != GLAY_OK) {
          return r;
        }
        glay__logical_rect_union(&area, &margin, &l->clamped);
        extend(&content, &margin, &l->clamped);
      }
    }
    if (shows && glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO && !l->inline_bar &&
        glay_unit_cmp(glay_unit_add(area.offset.inline_offset, area.size.inline_size, &l->clamped), l->port.inline_size) > 0) {
      l->inline_bar = again = true;
    }
    if (shows && glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO && !l->block_bar &&
        glay_unit_cmp(glay_unit_add(area.offset.block_offset, area.size.block_size, &l->clamped), l->port.block_size) > 0) {
      l->block_bar = again = true;
    }
    if (again) {
      /* The exclusions are to be found in the narrower one. */
      glay__wrap_set_free(&l->found);
      glay__wrap_set_free(&l->set);
      glay__wrap_unref(l->wrap);
      l->wrap = glay__wrap_ref(glay_step_space(step)->wrap);
    }
    else if (l->found.count) {
      if ((r = viewport_exclude(vd, step, l, error)) != GLAY_OK) {
        return r;
      }
      again = true;
    }
    if (l->unpaged) {
      bool asked;
      if (!l->set.count) {
        glay__box_note_excludes(box, false);
      }
      if ((r = viewport_to_page(vd, step, l, root, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      continue;
    }
    if (again) {
      /* An `auto` scrollbar shows: the root is laid out again in the narrower initial containing block. Or it is laid out around what was
         found to be wrapped around. */
      l->next = 0;
      l->lowered = l->step = glay_unit_zero();
      l->stepped = false;
      l->moves = 0;
      l->once = false;
      glay_fragment_builder_discard(l->builder);
      l->builder = NULL;
      glay_layout_result_unref(l->root_res);
      l->root_res = NULL;
      glay__anchor_free(&l->solve);
      l->solve.anchors = NULL;
      glay__oof_free(a, &l->oof);
      l->refusal_count = 0;
      l->solving = false;
      if ((r = glay_fragment_builder_create(a, box, &l->flow, &l->builder, error)) != GLAY_OK) {
        return r;
      }
      viewport_icb(l, env);
      for (size_t i = 0; !l->positioned_root && i < l->set.count; i++) {
        if (l->set.item[i].box == root) {
          /* It stays where it is, as the first child, and is laid out again if others are over it. */
          l->root_res = glay_layout_result_ref(l->set.item[i].res);
          if ((r = glay__wrap_set_place(&l->set, i, l->builder, error)) != GLAY_OK || (r = viewport_solving(vd, l, root, env, error)) != GLAY_OK ||
              (r = viewport_top(l, root, error)) != GLAY_OK) {
            return r;
          }
        }
      }
      if (l->root_res) {
        continue;
      }
      if (!l->positioned_root) {
        return viewport_ask(vd, step, l, root, NULL, NULL, error);
      }
      /* The positioned root again, as the first box of the narrower block. */
      if ((r = viewport_positioned_root(vd, l, root, env, error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    break;
  }
  memset(&sc, 0, sizeof sc);
  sc.inline_axis = glay__overflow_inline(&l->ov, &l->flow);
  sc.block_axis = glay__overflow_block(&l->ov, &l->flow);
  sc.scroll_container = true;
  sc.scrollport.offset.inline_offset = zero;
  sc.scrollport.offset.block_offset = zero;
  sc.scrollport.size = l->port;
  sc.clip = sc.scrollport;
  sc.content_extent = content;
  sc.gutter_inline_start = l->gutter.inline_start;
  sc.gutter_inline_end = l->gutter.inline_end;
  sc.gutter_block_start = l->gutter.block_start;
  sc.gutter_block_end = l->gutter.block_end;
  sc.inline_scrollbar = l->inline_bar && glay_unit_cmp(l->ov.thickness, zero) > 0;
  sc.block_scrollbar = l->block_bar && glay_unit_cmp(l->ov.thickness, zero) > 0;
  {
    GLAY_Fragment * frag = NULL;
    GLAY_LayoutResult * out = NULL;
    GLAY_LayoutOutputs outputs;
    GLAY_Dependencies deps;
    memset(&outputs, 0, sizeof outputs);
    if ((r = glay_fragment_builder_set_size(l->builder, l->port, error)) != GLAY_OK ||
        (r = glay_fragment_builder_set_overflow(l->builder, area, error)) != GLAY_OK ||
        (glay_step_op(step) == GLAY_OP_RESUME && (r = glay_fragment_builder_set_part(l->builder, GLAY_FRAGMENT_CONTINUED, zero, error)) != GLAY_OK) ||
        (!l->embedded && !l->paged && (r = glay_fragment_builder_set_scroll(l->builder, &sc, error)) != GLAY_OK)) {
      return r;
    }
    glay_fragment_builder_set_clamped(l->builder, l->clamped);
    r = glay_fragment_builder_finish(l->builder, &frag, error);
    l->builder = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_deps_init(&deps);
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
    if (l->paged) {
      glay_deps_exact(&deps, GLAY_FIELD_FRAGMENTAINER, zero);
      glay_deps_exact(&deps, GLAY_FIELD_FRAGMENTAINER_START, zero);
      glay_deps_exact(&deps, GLAY_FIELD_STOP_AT, zero);
      glay_deps_exact(&deps, GLAY_FIELD_PLACED, zero);
      outputs.best_break = l->best;
      outputs.placed = l->boxes ? l->boxes->placed_boxes : NULL;
    }
    if (l->embedded || l->paged) {
      glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_INLINE, space->available_inline.value);
      glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_BLOCK, space->available_block.value);
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
    }
    outputs.refusals = l->refusals;
    outputs.refusal_count = l->refusal_count;
    r = glay_layout_result_create(a, frag, &outputs, &deps, space, &out, error);
    glay_fragment_unref(frag);
    viewport_free(l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
  }
  return GLAY_OK;
}
