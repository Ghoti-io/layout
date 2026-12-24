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
 * The fragments of the parts of a stack (math_internal.h): one for each, in one another as their boxes are, so that a row has the
 * background, the transform and the positioned boxes that are its own. A part has no padding, borders or margins, as a table's row
 * has none.
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "block_internal.h"
#include "math_internal.h"
#include "math_items.h"
#include "table_internal.h"

#define NONE SIZE_MAX

static GLAY_InsetBasis basis_of(const BlockLocal * l) {
  return (GLAY_InsetBasis){&l->flow, l->content_inline, l->inset_block};
}

static GLAY_LogicalOffset less(BlockLocal * l, GLAY_LogicalOffset a, GLAY_LogicalOffset b) {
  a.inline_offset = glay_unit_sub(a.inline_offset, b.inline_offset, &l->clamped);
  a.block_offset = glay_unit_sub(a.block_offset, b.block_offset, &l->clamped);
  return a;
}

static GLAY_LogicalOffset start_of(const GLAY_MathStackParts * ps, size_t part) {
  const GLAY_LogicalOffset own = {glay_unit_zero(), glay_unit_zero()};
  return part == NONE ? own : ps->parts[part].rect.offset;
}

/* The items in the order of their parts, and the out-of-flow boxes found in parts with these. */
static GLAY_Result begin(BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_MathStackParts * ps = l->math_parts;
  size_t kept = 0, at = 0;
  GLAY_Result r;
  if (ps->item_count) {
    GLAY_MathItem * sorted = (GLAY_MathItem *)a->calloc_fn(a->ctx, ps->item_count, sizeof *sorted);
    size_t * put = (size_t *)a->calloc_fn(a->ctx, ps->count + 1, sizeof *put);
    if (!sorted || !put) {
      a->free_fn(a->ctx, sorted);
      a->free_fn(a->ctx, put);
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory drawing a stack of elementary math", NULL);
      return GLAY_ERR_OOM;
    }
    for (size_t i = 0; i < ps->item_count; i++) {
      put[ps->item_part[i]]++;
    }
    for (size_t p = 0; p < ps->count; p++) {
      const size_t n = put[p];
      ps->parts[p].first_item = put[p] = at;
      at += n;
    }
    for (size_t i = 0; i < ps->item_count; i++) {
      sorted[put[ps->item_part[i]]++] = ps->items[i];
    }
    a->free_fn(a->ctx, put);
    a->free_fn(a->ctx, ps->items);
    ps->items = sorted;
  }
  for (size_t i = 0; i < l->oof.count; i++) {
    GLAY_Oof e = l->oof.items[i];
    const size_t part = i < ps->oof_count ? ps->oof_part[i] : NONE;
    if (part == NONE) {
      l->oof.items[kept++] = e;
      continue;
    }
    e.rect.offset = less(l, e.rect.offset, start_of(ps, part));
    if ((r = glay__oof_add(a, &ps->parts[part].oof, &e, error)) != GLAY_OK) {
      return r;
    }
  }
  l->oof.count = kept;
  ps->in = NONE;
  ps->begun = true;
  return GLAY_OK;
}

static GLAY_Result refuse(void * user, const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  return glay__block_refusal_add(l->allocator, l, box, feature, step, error);
}

static void absorb(void * user, const GLAY_Dependencies * deps) {
  glay__block_absorb((BlockLocal *)user, deps);
}

static GLAY_Result took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  GLAY_ExclusionSide side;
  const GLAY_Result r = glay__block_refusals_take(l->allocator, l, res, error);
  return r == GLAY_OK && glay__wrap_flow(l->solve.props, e->box, &side)
      ? refuse(user, e->box, "an exclusion whose containing block is a part of a stack of elementary math", "7.Z9", error)
      : r;
}

/* Lay out and place the positioned boxes in `p` that it contains, as a table's row does (table.c). */
static GLAY_Result contain(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_MathStackPart * p, bool * waiting,
    GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  GLAY_Result r;
  *waiting = false;
  if (!p->oof.count) {
    return GLAY_OK;
  }
  if (*glay_step_state(step) != BLOCK_MATH_CONTAINED) {
    memset(s, 0, sizeof *s);
    glay__oof_contains(data->props, p->box, false, &s->absolute, &s->fixed);
    if (!s->absolute && !s->fixed) {
      return GLAY_OK;
    }
    s->props = data->props;
    s->allocator = l->allocator;
    s->holder_box = p->box;
    s->max_options = glay__box_tree_max_options(glay__box_tree(p->box));
    s->max_layouts = glay__box_tree_max_layouts(glay__box_tree(p->box));
    s->tree = data->inl ? data->inl->tree : NULL;
    s->inline_mode = data->inl ? &data->inl->inline_mode : NULL;
    s->flow = l->flow;
    s->holder = s->cb.size = p->rect.size;
    s->scrollport = &l->scrollport;
    s->environment = glay_step_space(step)->environment;
    s->user = l;
    s->refuse = refuse;
    s->absorb = absorb;
    s->took = took;
    s->clamped = &l->clamped;
  }
  if ((r = glay__oof_run(s, step, p->builder, &p->oof, waiting, error)) != GLAY_OK) {
    return r;
  }
  *glay_step_state(step) = *waiting ? BLOCK_MATH_CONTAINED : 5; /* (5: a child of the box answered) */
  if (!*waiting) {
    glay__anchor_free(s);
    memset(s, 0, sizeof *s);
  }
  return GLAY_OK;
}

/* Put the finished part `p` in `builder`, whose fragment is at `in`. */
static GLAY_Result put(const GLAY_BlockModeData * data, BlockLocal * l, const GLAY_MathStackPart * p, const GLAY_LayoutResult * res,
    GLAY_FragmentBuilder * builder, GLAY_OofList * oof, GLAY_LogicalOffset in, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(p->box);
  const GLAY_InsetBasis basis = basis_of(l);
  const size_t index = glay__fragment_builder_child_count(builder);
  GLAY_LogicalOffset at = less(l, p->rect.offset, in);
  GLAY_Unit inset[4];
  unsigned sides = 0;
  GLAY_Result r;
  if ((r = glay__relative_offset(data->props, style, &basis, &at, &l->clamped, error)) != GLAY_OK ||
      (r = glay__used_relative_insets(data->props, style, &basis, &sides, inset, &l->clamped, error)) != GLAY_OK ||
      (r = glay__oof_take(l->allocator, oof, res, &l->flow, index, &l->clamped, error)) != GLAY_OK ||
      (r = glay_fragment_builder_add_child(builder, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)), at, error)) != GLAY_OK) {
    return r;
  }
  if (sides) {
    glay__fragment_builder_set_child_insets(builder, index, sides, inset);
  }
  return glay__mark_sticky(data->props, l->allocator, style, &l->flow, basis.inline_size, false, builder, index, NULL, &l->clamped, error);
}

/* Finish the innermost part, but for a box it contains that is waited for. */
static GLAY_Result part_end(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_MathStackParts * ps = l->math_parts;
  GLAY_MathStackPart * p = &ps->parts[ps->in];
  const size_t end = ps->in + 1 < ps->count ? ps->parts[ps->in + 1].first_item : ps->item_count;
  GLAY_FragmentMath * math = NULL;
  GLAY_LayoutOutputs outputs;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_Fragment * f = NULL;
  GLAY_LayoutResult * res = NULL;
  GLAY_Dependencies deps;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  if ((r = contain(data, step, l, p, waiting, error)) != GLAY_OK || *waiting) {
    return r;
  }
  if (end > p->first_item) {
    if ((r = glay__math_items_make(a, ps->items + p->first_item, end - p->first_item, &math, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_math(p->builder, math);
  }
  if ((r = glay__table_set_transforms(data->props, p->box, &l->flow, p->rect.size, p->builder, &l->clamped, error)) != GLAY_OK ||
      (r = glay__oof_outputs(a, &p->oof, p->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay_fragment_builder_set_clamped(p->builder, l->clamped);
  r = glay_fragment_builder_finish(p->builder, &f, error);
  p->builder = NULL;
  if (r == GLAY_OK) {
    outputs.out_of_flow = escaped;
    glay_deps_init(&deps);
    r = glay_layout_result_create(a, f, &outputs, &deps, glay_step_space(step), &res, error);
    glay_fragment_unref(f);
  }
  glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
  if (r == GLAY_OK) {
    GLAY_MathStackPart * in = p->parent == NONE ? NULL : &ps->parts[p->parent];
    r = put(data, l, p, res, in ? in->builder : l->builder, in ? &in->oof : &l->oof, start_of(ps, p->parent), error);
    glay_layout_result_unref(res);
  }
  ps->in = p->parent;
  return r;
}

static GLAY_Result part_begin(BlockLocal * l, GLAY_Error * error) {
  GLAY_MathStackParts * ps = l->math_parts;
  GLAY_MathStackPart * p = &ps->parts[ps->next];
  const GLAY_Result r = glay_fragment_builder_create(l->allocator, p->box, &l->flow, &p->builder, error);
  ps->in = ps->next++;
  return r != GLAY_OK ? r : glay_fragment_builder_set_size(p->builder, p->rect.size, error);
}

/* The next child, in the part that is begun. */
static GLAY_Result kid_put(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error) {
  GLAY_MathStackParts * ps = l->math_parts;
  const size_t kid = ps->kid++;
  const GLAY_LogicalOffset at = glay__math_place_of(l, kid);
  GLAY_MathStackPart * in = ps->in == NONE ? NULL : &ps->parts[ps->in];
  GLAY_FragmentBuilder * const builder = l->builder;
  const GLAY_OofList oof = l->oof;
  GLAY_Result r;
  if (!in) {
    return glay__math_put(data, l, kid, at, start_of(ps, NONE), error);
  }
  l->builder = in->builder;
  l->oof = in->oof;
  r = glay__math_put(data, l, kid, at, in->rect.offset, error);
  in->oof = l->oof;
  l->builder = builder;
  l->oof = oof;
  return r;
}

GLAY_Result glay__math_stack_put(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  GLAY_MathStackParts * ps = l->math_parts;
  GLAY_Result r = ps->begun ? GLAY_OK : begin(l, error);
  *waiting = false;
  while (r == GLAY_OK && !*waiting) {
    const bool part = ps->next < ps->count && ps->parts[ps->next].first_kid <= ps->kid;
    const size_t in = part ? ps->parts[ps->next].parent : ps->kid < l->atom_count ? l->kids[ps->kid].part : NONE;
    if (ps->in != in) {
      r = part_end(data, step, l, waiting, error);
    }
    else if (part) {
      r = part_begin(l, error);
    }
    else if (ps->kid < l->atom_count) {
      r = kid_put(data, l, error);
    }
    else {
      l->last_inflow = SIZE_MAX;
      return GLAY_OK;
    }
  }
  return r;
}
