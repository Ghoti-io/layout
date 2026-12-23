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
 */

#include "region.h"

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "fragment_feed.h"
#include "gen_internal.h"

#include <string.h>

static GLAY_Result region_oom(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a named flow out", NULL);
}

/* ---- the box of a region's part of the flow ---- */

/* What it keeps while the flow is measured: the space must outlive the step that asks. */
typedef struct RegionLocal {
  const GLAY_Allocator * allocator;
  GLAY_ConstraintSpace space;
} RegionLocal;

static void region_release(const GLAY_Mode * mode, void * local) {
  RegionLocal * l = (RegionLocal *)local;
  (void)mode;
  if (l) {
    l->allocator->free_fn(l->allocator->ctx, l);
  }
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
  if (k->flow->root && !l) {
    if (!(l = (RegionLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return region_oom(error);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    glay_space_init(&l->space);
    l->space.flow = s->flow;
    l->space.environment = s->environment;
    l->space.scrollport = s->scrollport;
    glay_step_measure(step, k->flow->root, &l->space);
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
    GLAY_LayoutRefusal ** refusals, size_t * refusal_count, GLAY_OutOfFlow ** out, size_t * count, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  size_t cap = 0;
  GLAY_OofList list;
  GLAY_Result r = GLAY_OK;
  memset(&list, 0, sizeof list);
  for (size_t i = 0; i < o->refusal_count && r == GLAY_OK; i++) {
    r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error);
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
    else if (!k->first && glay__box_position(k->data.props, e->box) == GLAY_POSITION_ABSOLUTE) {
      r = glay__block_refusal_keep(a, refusals, refusal_count, &cap, e->box, "an absolutely positioned box that goes to the first region from a later one",
          "7.Z2b", error);
      e->done = true;
    }
  }
  if (r == GLAY_OK) {
    r = glay__oof_outputs(a, &list, b, out, count, clamped, error);
  }
  glay__oof_free(a, &list);
  return r;
}

static GLAY_Result region_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_RegionRecord * k = (const GLAY_RegionRecord *)mode->ctx;
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_LayoutResult * held = k->shows && k->held != SIZE_MAX ? k->flow->feed.held[k->held] : NULL;
  GLAY_FragmentBuilder * b = NULL;
  GLAY_LayoutOutputs outputs;
  GLAY_LayoutRefusal * refusals = NULL;
  GLAY_OutOfFlow * leaving = NULL;
  GLAY_Dependencies deps;
  GLAY_LayoutResult * res = NULL;
  GLAY_Fragment * f = NULL;
  GLAY_LogicalSize size;
  bool clamped = false;
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return glay__monolith_resume(step, error);
  }
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    return region_measure(k, step, error);
  }
  memset(&outputs, 0, sizeof outputs);
  size.inline_size = s->fixed_inline.kind == GLAY_SIZE_DEFINITE ? s->fixed_inline.value
      : s->available_inline.kind == GLAY_SIZE_DEFINITE          ? s->available_inline.value : glay_unit_zero();
  size.block_size = s->fixed_block.kind == GLAY_SIZE_DEFINITE ? s->fixed_block.value : k->measure;
  if ((r = glay_fragment_builder_create(a, glay_step_box(step), &s->flow, &b, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay_fragment_builder_set_size(b, size, error)) != GLAY_OK) {
    goto fail;
  }
  glay_fragment_builder_set_baselines(b, k->baselines);
  glay__fragment_builder_set_baseline_source(b, k->baseline_source);
  if (held) {
    const GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
    clamped = glay_layout_result_clamped(held);
    if ((r = glay_fragment_builder_add_child(b, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(held)), at, error)) != GLAY_OK ||
        (r = region_leaves(step, k, held, b, &refusals, &outputs.refusal_count, &leaving, &outputs.out_of_flow_count, &clamped, error)) != GLAY_OK) {
      goto fail;
    }
  }
  outputs.refusals = refusals;
  outputs.out_of_flow = leaving;
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, s->fixed_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, s->fixed_block.value);
  glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_INLINE, s->available_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero()); /* (what the flow reads of them, whose layout is not asked for here) */
  glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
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
  a->free_fn(a->ctx, refusals);
  a->free_fn(a->ctx, leaving);
  return r;
}

GLAY_Result glay__region_make(GLAY_Context * c, size_t flow, size_t in, GLAY_RegionRecord ** out, GLAY_Error * error) {
  GLAY_NamedFlow * f = &c->regions.flows[flow];
  GLAY_RegionRecord * k = (GLAY_RegionRecord *)c->a->calloc_fn(c->a->ctx, 1, sizeof *k);
  if (!k) {
    return region_oom(error);
  }
  k->data = c->run_data;
  k->mode = (GLAY_Mode){.name = "region", .step = region_step, .release = region_release, .ctx = k};
  k->flow = f;
  k->first = !f->regions;
  k->held = SIZE_MAX;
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
  const GMARK_CSS_Flow own = gmark_css_computed_flow(glay__block_style_of(box));
  k->box = box;
  k->node = node;
  glay__box_mark_region(box);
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
      out->limited = l->fixed_max.kind == GLAY_SIZE_DEFINITE;
      out->limit = out->limited ? glay_unit_max_of(glay_unit_sub(l->fixed_max.value, l->gutter_block, &l->clamped), glay_unit_zero()) : glay_unit_zero();
    }
  }
  out->percent_block = l->child_percent_block;
  out->scrollport = l->scrollport;
  glay__fragment_builder_set_region(l->builder, out);
  return GLAY_OK;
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

/* Take what region `f` says of itself into the record of its box. */
static GLAY_Result region_read(GLAY_Context * c, const GLAY_Fragment * f, GLAY_Error * error) {
  const GLAY_FragmentRegion * says = glay__fragment_region(f);
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_LogicalRect content;
  bool clamped = false;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * child = glay_fragment_child(f, i);
    const GLAY_Box * box = glay_fragment_box(child);
    const GLAY_Mode * mode = box ? glay_box_mode(box) : NULL;
    if (mode && mode->step == region_step) {
      GLAY_RegionRecord * k = (GLAY_RegionRecord *)glay__mutable(mode->ctx);
      GLAY_Unit beside;
      GLAY_Result r;
      if (!glay__fragment_content(f, &content)) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A region has no content box", "flow-from");
      }
      if ((r = taken_after(&c->props, f, i, &content, &beside, &clamped, error)) != GLAY_OK) {
        return r;
      }
      beside = glay_unit_add(beside, glay_unit_sub(glay_fragment_child_offset(f, i).block_offset, content.offset.block_offset, &clamped), &clamped);
      k->seen = true;
      k->limited = says->limited;
      k->limit = glay_unit_max_of(glay_unit_sub(says->limit, beside, &clamped), zero);
      k->room = glay_unit_max_of(glay_unit_sub(content.size.block_size, beside, &clamped), zero);
      k->width = glay_fragment_size_in(child, glay_fragment_flow(f)).inline_size;
      k->percent_block = says->percent_block;
      k->scrollport = says->scrollport;
      return GLAY_OK;
    }
  }
  return GLAY_OK;
}

/* The fragments still to look into, innermost last. */
typedef struct RegionWalk {
  GLAY_Context * c;
  const GLAY_Fragment ** stack;
  size_t count, cap;
} RegionWalk;

/* Read the regions among the fragments of `top`, which has them only where glay__fragment_region_inside() says so. */
static GLAY_Result regions_read(RegionWalk * w, const GLAY_Fragment * top, GLAY_Error * error) {
  const GLAY_Allocator * a = w->c->a;
  const GLAY_Fragment * f = top;
  w->count = 0;
  while (f) {
    if (glay__fragment_region(f)) {
      GLAY_Result r = region_read(w->c, f, error);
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
  return glay_unit_cmp(a->width, b->width) == 0 && (a->endless && b->endless ? true : glay_unit_cmp(a->height, b->height) == 0) &&
      a->endless == b->endless && a->unforced == b->unforced && a->last == b->last;
}

/* The next region with a fragment, `k` itself among them. */
static GLAY_RegionRecord * seen_from(GLAY_RegionRecord * k) {
  while (k && !k->seen) {
    k = k->next;
  }
  return k;
}

/* Lay the next fragment of the flow out in region `k`, the last of its chain where `room` says so. `spared`: as one that has something in it
   already, so that what has no room goes on whole. */
static GLAY_Result fragment_ask(GLAY_Context * c, GLAY_NamedFlow * f, const GLAY_RegionRecord * k, const GLAY_RegionRoom * room, bool spared,
    const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_BreakToken * from = glay__feed_token(&f->feed);
  const GLAY_Size * percent = &f->regions->percent_block;
  GLAY_ConstraintSpace space;
  GLAY_Result r;
  glay__child_space(&f->flow, room->width, percent, percent, room->width, env, &k->scrollport, &space);
  if ((r = glay__feed_enter(&f->feed, &space, GLAY_FRAGMENTATION_REGION, room->height, room->endless, 0, &c->limits, error)) != GLAY_OK) {
    return r;
  }
  space.fragmentainer.unforced = room->unforced;
  if (spared) {
    const GLAY_Unit least = glay_unit_from_raw(1, NULL);
    space.fragmentainer.block_offset = least;
    space.fragmentainer.block_size = glay_unit_add(space.fragmentainer.block_size, least, NULL);
    space.fragmentainer_start = GLAY_FRAGMENTAINER_NOT_START;
  }
  f->layouts++;
  return from ? glay_resume(f->root, &space, from, &c->limits, c->a, out, error) : glay_layout(f->root, &space, &c->limits, c->a, out, error);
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

/* Lay out the flow's part in region `k`, onto the end of the feed. */
static GLAY_Result region_fill(GLAY_Context * c, GLAY_NamedFlow * f, GLAY_RegionRecord * k, const GLAY_RegionRoom * room,
    const GLAY_Environment * env, GLAY_Error * error) {
  const size_t at = f->feed.count;
  GLAY_LayoutResult * res = NULL;
  bool again = true;
  GLAY_Result r = GLAY_OK;
  while (again) {
    if ((r = fragment_ask(c, f, k, room, false, env, &res, error)) != GLAY_OK) {
      return r;
    }
    r = glay__feed_take(&f->feed, res, c->a, &again, error);
    glay_layout_result_unref(res);
    if (r != GLAY_OK) {
      return r;
    }
  }
  k->held = at;
  if (room->last || room->endless || !sticks_out(f->feed.held[at], room->height)) {
    return GLAY_OK;
  }
  /* "The named flow fragment may be empty (for example if the region is too small to accommodate any content)": what has no room here may
     have it in the next region. */
  glay__feed_keep(&f->feed, at);
  if ((r = fragment_ask(c, f, k, room, true, env, &res, error)) == GLAY_OK) {
    again = false;
    f->feed.entered = false; /* this answer stands */
    r = glay__feed_take(&f->feed, res, c->a, &again, error);
    glay_layout_result_unref(res);
  }
  return r;
}

/* What region `k` is asked with; `last` of the chain. `whole`: its height is still to be found. */
static GLAY_RegionRoom room_of(const GLAY_FlowProps * props, const GLAY_RegionRecord * k, bool last, bool whole) {
  GLAY_RegionRoom room;
  const bool takes_rest = last && !whole &&
      glay__is_keyword(gmark_css_computed_root(glay__block_style_of(k->box), props->region_fragment), "auto");
  memset(&room, 0, sizeof room);
  room.width = k->width;
  room.height = whole ? k->limit : k->room;
  room.endless = takes_rest || (whole && !k->limited);
  room.unforced = room.endless && last;
  room.last = last;
  return room;
}

/* Lay the flow out in the regions of its chain that have a fragment, but for the fragments that stand. */
static GLAY_Result chain_fill(GLAY_Context * c, GLAY_NamedFlow * f, bool whole, const GLAY_Environment * env, GLAY_Error * error) {
  GLAY_Containment contain;
  bool keeps = true, ended = false;
  size_t kept = 0;
  GLAY_Result r;
  for (GLAY_RegionRecord * k = f->regions, * next; k; k = next) {
    bool last;
    GLAY_RegionRoom room;
    next = k->next;
    if (!k->seen || ended || !f->root) {
      k->held = SIZE_MAX;
      k->state = GLAY_REGION_EMPTY;
      memset(&k->asked, 0, sizeof k->asked);
      continue;
    }
    glay__containment_read(&c->props, glay__block_style_of(k->box), &contain);
    /* "The last region in the region chain", or one with layout containment, after which nothing of the flow is. */
    last = contain.layout || !seen_from(next);
    room = room_of(&c->props, k, last, whole);
    if (keeps && (rooms_same(&k->asked, &room) ||
                     /* It had no end, and now ends where its content did. */
                     (!whole && k->asked.endless && !k->asked.unforced && !room.endless && glay_unit_cmp(k->asked.width, room.width) == 0 &&
                         glay_unit_cmp(k->measure, room.height) == 0))) {
      kept = k->held == SIZE_MAX ? kept : k->held + 1;
    }
    else {
      if (keeps) {
        glay__feed_keep(&f->feed, kept);
        keeps = false;
      }
      k->held = SIZE_MAX;
      k->asked = room;
      if (last || room.endless || glay_unit_cmp(room.height, glay_unit_zero()) > 0) { /* (a fragmentainer has 1px at least) */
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
      if (last && (token || (!whole && k->held != SIZE_MAX && flow_end(f->feed.held[k->held], k->room)))) {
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

/* The same, until all is there. With `whole` it is step 2: a region of automatic height has no end. With `renew` nothing of the layout before is
   kept, since a box in the flow changed. */
static GLAY_Result chain_lay(GLAY_Context * c, GLAY_NamedFlow * f, bool whole, bool renew, const GLAY_Environment * env, GLAY_Error * error) {
  size_t from = 0;
  if (renew) {
    chain_forget(f, 0);
  }
  while (from != SIZE_MAX) {
    GLAY_Result r = chain_fill(c, f, whole, env, error);
    /* (What is placed moves nothing, so that step 2 does without.) */
    if (r != GLAY_OK || whole || (r = glay__feed_placed(&f->feed, c->a, &from, error)) != GLAY_OK) {
      return r;
    }
    chain_forget(f, from);
  }
  return GLAY_OK;
}

/* The heights of the regions, from the fragments of step 2. Their boxes are to be laid out again. */
static void measures_take(GLAY_NamedFlow * f) {
  for (GLAY_RegionRecord * k = f->regions; k; k = k->next) {
    k->measure = glay_unit_zero();
    memset(&k->baselines, 0, sizeof k->baselines);
    memset(&k->baseline_source, 0, sizeof k->baseline_source);
    if (k->held != SIZE_MAX) {
      const GLAY_Fragment * part = glay_layout_result_fragment(f->feed.held[k->held]);
      k->measure = glay_fragment_size_in(part, &f->flow).block_size;
      k->baselines = glay_fragment_baselines(part);
      k->baseline_source = glay__fragment_baseline_source(part);
    }
    glay__box_cache_drop_up(k->box);
  }
}

/* Read the regions in the flow's fragments. */
static GLAY_Result flow_read(RegionWalk * w, const GLAY_NamedFlow * f, GLAY_Error * error) {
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
  if ((r = glay__gen_lay_out(w->c, env, false, &res, error)) == GLAY_OK) {
    r = regions_read(w, glay_layout_result_fragment(res), error);
  }
  glay_layout_result_unref(res);
  return r;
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
  for (size_t i = n; i-- > 0;) {
    if ((r = chain_lay(c, &flows[order[i]], true, true, env, error)) != GLAY_OK) {
      return r;
    }
    measures_take(&flows[order[i]]);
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

/* Forget what was found of the flows. */
static void regions_reset(GLAY_Regions * g) {
  for (size_t i = 0; i < g->flow_count; i++) {
    glay__feed_drop(&g->flows[i].feed);
    for (GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      k->seen = k->shows = false;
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
      for (const GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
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
    for (const GLAY_RegionRecord * k = g->flows[i].regions; k; k = k->next) {
      g->facts[n++] = (GLAY_Region){k->node, g->flows[i].name, g->flows[i].scope, place++, k->state};
    }
  }
  g->fact_count = n;
  return GLAY_OK;
}

GLAY_Result glay__regions_lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_Allocator * a = c->a;
  GLAY_Regions * g = &c->regions;
  RegionWalk w;
  size_t * order;
  GLAY_Result r;
  /* A box that changed is one that nothing kept answers for, in a flow as elsewhere: the box around a flow's is in its first region. */
  if ((r = glay__gen_lay_out(c, env, true, out, error)) != GLAY_OK || *out) {
    return r;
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
  if ((r = steps(&w, order, env, out, error)) == GLAY_OK && (r = facts_take(c, error)) != GLAY_OK) {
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
