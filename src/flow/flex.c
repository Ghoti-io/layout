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
 * CSS Flexible Box Layout 1, 9: one line of a left-to-right, horizontal-tb row (flex.h).
 */

#include "flex.h"

#include "../core/box_internal.h"
#include "../core/error_internal.h"

#include <ghoti.io/layout/length.h>

/* Flex factors are kept in 1/65536, held to 32768, so that factor times a size in units fits 63 bits. */
#define FACTOR_ONE 65536
#define FACTOR_MAX ((uint64_t)32768 * FACTOR_ONE)

typedef struct FlexItem {
  const GLAY_Box * box;
  uint64_t grow, shrink;      /* factors, in 1/FACTOR_ONE */
  GLAY_Unit ms, me, bs, be;   /* used margins */
  GLAY_Unit pb_inline, pb_block;
  GLAY_Unit base;             /* the flex base size, content box */
  GLAY_Unit min, max;         /* used min and max main sizes, content box */
  bool has_max;
  GLAY_Unit hyp, target;      /* content box */
  int violation;              /* this round: -1 a max violation, 1 a min violation */
  bool frozen;
  bool stretch;               /* align-self: stretch applies */
  GLAY_Unit min_block, max_block; /* border box, of a stretched item */
  bool has_max_block;
  GLAY_Unit min_content, max_content; /* border box, measured */
  bool measured;
  GLAY_LayoutResult * result;
  GLAY_Unit cross;            /* the border-box block size */
} FlexItem;

typedef enum FlexPhase { FLEX_SIZES, FLEX_LAYOUT, FLEX_STRETCH } FlexPhase;

struct GLAY_Flex {
  FlexItem * items;
  size_t count;
  size_t next;       /* the item the phase is at */
  FlexPhase phase;
  bool asked;
  GLAY_ConstraintSpace space; /* alive until the item's answer comes back */
  GLAY_Unit line;    /* the line's cross size */
};

static GLAY_Result flex_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

void glay__flex_free(const GLAY_Allocator * a, GLAY_Flex * f) {
  if (!f) {
    return;
  }
  for (size_t i = 0; i < f->count; i++) {
    glay_layout_result_unref(f->items[i].result);
  }
  a->free_fn(a->ctx, f->items);
  a->free_fn(a->ctx, f);
}

size_t glay__flex_count(const GLAY_Flex * f) {
  return f ? f->count : 0;
}

void glay__flex_item(const GLAY_Flex * f, size_t index, GLAY_FlexPlaced * out) {
  const FlexItem * it = &f->items[index];
  bool clamped = false;
  GLAY_Unit at = glay_unit_zero();
  for (size_t i = 0; i < index; i++) {
    const FlexItem * p = &f->items[i];
    GLAY_Unit outer = glay_unit_add(glay_unit_add(p->target, p->pb_inline, &clamped), glay_unit_add(p->ms, p->me, &clamped), &clamped);
    at = glay_unit_add(at, outer, &clamped);
  }
  out->box = it->box;
  out->result = it->result;
  out->inline_offset = glay_unit_add(at, it->ms, &clamped);
  out->block_offset = it->bs;
  out->margin[0] = it->ms;
  out->margin[1] = it->me;
  out->margin[2] = it->bs;
  out->margin[3] = it->be;
}

static const GLAY_Box * next_item(const GLAY_Box * b) {
  while (b && glay__box_out_of_flow(b) != GLAY_IN_FLOW) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

/* A flex factor, a computed <number>. */
static uint64_t factor(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, uint64_t initial) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  double d;
  if (!v || (v->kind != GMARK_CSS_VAL_NUMBER && v->kind != GMARK_CSS_VAL_INTEGER && v->kind != GMARK_CSS_VAL_ZERO)) {
    return initial;
  }
  d = v->kind == GMARK_CSS_VAL_ZERO ? 0.0 : v->number;
  if (!(d > 0.0)) {
    return 0;
  }
  if (d >= 32768.0) {
    return FACTOR_MAX;
  }
  return (uint64_t)(d * FACTOR_ONE + 0.5);
}

/* A length-percentage size of `sv` as a content-box size: `*definite` false where it is not a length, or is a
   percentage with no basis. */
static GLAY_Result length_of(const GLAY_SizeValue * sv, const GLAY_Unit * basis, bool border_box, GLAY_Unit pb,
    GLAY_Unit * out, bool * definite, bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  *definite = false;
  if (sv->kind != GLAY_SV_LENGTH || sv->calc) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(sv->value, basis, sv->zoom, out, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return GLAY_OK;
  }
  if (border_box) {
    *out = glay_unit_sub(*out, pb, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  *definite = true;
  return GLAY_OK;
}

static bool scroll_overflow(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[2] = {props->overflow_x, props->overflow_y};
  for (int i = 0; i < 2; i++) {
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, ids[i]));
    if (v && !glay__is_keyword(v, "visible") && !glay__is_keyword(v, "clip")) {
      return true;
    }
  }
  return false;
}

/* What an item's flex base size and automatic minimum read of its style, besides what its measure gives. */
typedef struct ItemSizes {
  GLAY_Unit basis, width, min, max;
  bool has_basis, has_width, has_min, has_max;
  bool auto_min; /* min-width: auto, of a box that is not a scroll container */
  bool needs_measure;
} ItemSizes;

/* Read item `it`'s edges and sizes. An anonymous item's style is its container's, none of whose box properties are
   its own: it takes the initial values. */
static GLAY_Result item_read(const GLAY_FlexInput * in, FlexItem * it, ItemSizes * s, GLAY_Error * error) {
  const GLAY_FlowProps * props = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_SizeValue sv;
  bool bb;
  GLAY_Result r;
  memset(s, 0, sizeof *s);
  if (!style) {
    return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item has no style", NULL);
  }
  it->grow = 0;
  it->shrink = FACTOR_ONE;
  it->pb_inline = it->pb_block = it->ms = it->me = it->bs = it->be = glay_unit_zero();
  it->min_block = glay_unit_zero();
  it->has_max_block = false;
  if (glay_box_anonymous(it->box)) {
    it->stretch = true;
    s->auto_min = true;
    s->needs_measure = true;
    return GLAY_OK;
  }
  it->grow = factor(style, props->flex_grow, 0);
  it->shrink = factor(style, props->flex_shrink, FACTOR_ONE);
  if ((r = glay__read_padding_border(props, style, &in->flow, in->inner_main, &padding, &border, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, &in->flow, in->inner_main, &ms, &me, &bs, &be, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  it->ms = ms.value;
  it->me = me.value;
  it->bs = bs.value;
  it->be = be.value;
  it->pb_inline = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
      glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped);
  it->pb_block = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
      glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
  bb = glay__border_box(props, style);
  if ((r = glay__read_size(style, props->width, &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, &in->inner_main, bb, it->pb_inline, &s->width, &s->has_width, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  {
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->flex_basis));
    if (!v) {
      return flex_fail(error, GLAY_ERR_INTERNAL, "markup has no computed flex-basis", "flex-basis");
    }
    if (!glay__is_keyword(v, "content")) {
      if ((r = glay__read_size(style, props->flex_basis, &sv, error)) != GLAY_OK) {
        return r;
      }
      if (sv.kind == GLAY_SV_LENGTH) {
        if ((r = length_of(&sv, &in->inner_main, bb, it->pb_inline, &s->basis, &s->has_basis, in->clamped, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        /* `auto` is the width property's value (7.2.1). */
        s->has_basis = s->has_width;
        s->basis = s->width;
      }
    }
  }
  if ((r = glay__read_size(style, props->min_width, &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, &in->inner_main, bb, it->pb_inline, &s->min, &s->has_min, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  s->auto_min = sv.kind == GLAY_SV_AUTO && !scroll_overflow(props, style);
  if ((r = glay__read_size(style, props->max_width, &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, &in->inner_main, bb, it->pb_inline, &s->max, &s->has_max, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  s->needs_measure = !s->has_basis || s->auto_min;
  /* The cross axis: `stretch` (and `normal`, which behaves as it here) applies to an item whose height is `auto`
     (8.3); box generation refuses auto margins. */
  {
    const GMARK_CSS_Computed_Style * parent =
        (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box));
    const GMARK_CSS_Value * align = glay__value_single(gmark_css_computed_root(style, props->align_self));
    if (align && glay__is_keyword(align, "auto") && parent) {
      align = glay__value_single(gmark_css_computed_root(parent, props->align_items));
    }
    it->stretch = !align || !(glay__is_keyword(align, "flex-start") || glay__is_keyword(align, "flow-start") ||
                                glay__is_keyword(align, "start") ||
                                glay__is_keyword(align, "self-start"));
  }
  if ((r = glay__read_size(style, props->height, &sv, error)) != GLAY_OK) {
    return r;
  }
  it->stretch = it->stretch && sv.kind == GLAY_SV_AUTO;
  if (it->stretch) {
    const GLAY_Unit * basis = in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL;
    GLAY_Unit v;
    bool definite;
    if ((r = glay__read_size(style, props->min_height, &sv, error)) != GLAY_OK ||
        (r = length_of(&sv, basis, bb, it->pb_block, &v, &definite, in->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (definite) {
      it->min_block = glay_unit_add(v, it->pb_block, in->clamped);
    }
    if ((r = glay__read_size(style, props->max_height, &sv, error)) != GLAY_OK ||
        (r = length_of(&sv, basis, bb, it->pb_block, &v, &definite, in->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (definite) {
      it->max_block = glay_unit_add(v, it->pb_block, in->clamped);
      it->has_max_block = true;
    }
  }
  return GLAY_OK;
}

/* The flex base size, the used min and max, and the hypothetical main size (9.2; 4.5 for the automatic minimum). */
static void item_base(const FlexItem * measured, const ItemSizes * s, FlexItem * it, bool * clamped) {
  GLAY_Unit min_content = glay_unit_zero(), max_content = glay_unit_zero(), min = glay_unit_zero();
  if (measured->measured) {
    min_content = glay_unit_max_of(glay_unit_sub(measured->min_content, it->pb_inline, clamped), glay_unit_zero());
    max_content = glay_unit_max_of(glay_unit_sub(measured->max_content, it->pb_inline, clamped), glay_unit_zero());
  }
  it->base = s->has_basis ? s->basis : max_content;
  it->has_max = s->has_max;
  it->max = s->max;
  if (s->has_min) {
    min = s->min;
  }
  else if (s->auto_min) {
    /* The content-based minimum size: the min-content size, capped by a definite width (the specified size
       suggestion) and by a definite max-width. */
    min = min_content;
    if (s->has_width) {
      min = glay_unit_min_of(min, s->width);
    }
    if (s->has_max) {
      min = glay_unit_min_of(min, s->max);
    }
  }
  it->min = min;
  it->hyp = it->base;
  if (it->has_max) {
    it->hyp = glay_unit_min_of(it->hyp, it->max);
  }
  it->hyp = glay_unit_max_of(it->hyp, it->min);
}

/* An unsigned 128-bit integer, for the shares of free space (design.md §14: exact, with a named rounding). */
typedef struct Wide {
  uint64_t hi, lo;
} Wide;

static Wide wide_add(Wide a, Wide b) {
  Wide s;
  s.lo = a.lo + b.lo;
  s.hi = a.hi + b.hi + (s.lo < a.lo);
  return s;
}

static Wide wide_mul(uint64_t a, uint64_t b) {
  uint64_t al = a & 0xffffffffu, ah = a >> 32, bl = b & 0xffffffffu, bh = b >> 32;
  uint64_t ll = al * bl, lh = al * bh, hl = ah * bl, hh = ah * bh;
  uint64_t mid = (ll >> 32) + (lh & 0xffffffffu) + (hl & 0xffffffffu);
  Wide p;
  p.lo = (mid << 32) | (ll & 0xffffffffu);
  p.hi = hh + (lh >> 32) + (hl >> 32) + (mid >> 32);
  return p;
}

static bool wide_ge(Wide a, Wide b) {
  return a.hi > b.hi || (a.hi == b.hi && a.lo >= b.lo);
}

static Wide wide_sub(Wide a, Wide b) {
  Wide d;
  d.lo = a.lo - b.lo;
  d.hi = a.hi - b.hi - (a.lo < b.lo);
  return d;
}

/* magnitude * factor / total, factor <= total: the quotient is at most magnitude. Halves round up when `nearest`,
   else it is truncated. */
static uint64_t share(uint64_t magnitude, Wide factor, Wide total, bool nearest) {
  /* factor and total are below 2^95 (2^26 items of factors below 2^62), magnitude below 2^31. */
  Wide product = wide_mul(magnitude, factor.lo);
  product.hi += magnitude * factor.hi;
  if (nearest) {
    Wide half = {total.hi >> 1, (total.lo >> 1) | (total.hi << 63)};
    product = wide_add(product, half);
  }
  Wide rem = {0, 0};
  uint64_t q = 0;
  for (int bit = 127; bit >= 0; bit--) {
    uint64_t in = bit >= 64 ? (product.hi >> (bit - 64)) & 1 : (product.lo >> bit) & 1;
    rem.hi = (rem.hi << 1) | (rem.lo >> 63);
    rem.lo = (rem.lo << 1) | in;
    q <<= 1;
    if (wide_ge(rem, total)) {
      rem = wide_sub(rem, total);
      q |= 1;
    }
  }
  return q;
}

/* An item's factor in the shares: flex-grow, or the scaled flex shrink factor (flex-shrink times the base size). */
static Wide item_factor(const FlexItem * it, bool growing) {
  Wide w = {0, growing ? it->grow : it->shrink * (uint64_t)glay_unit_to_raw(it->base)};
  return w;
}

/* The inner main size less the outer sizes of the items: frozen ones at their target, the rest at their base. */
static GLAY_Unit free_space(const GLAY_Flex * f, GLAY_Unit inner, bool * clamped) {
  GLAY_Unit rest = inner;
  for (size_t i = 0; i < f->count; i++) {
    const FlexItem * it = &f->items[i];
    rest = glay_unit_sub(rest, it->frozen ? it->target : it->base, clamped);
    rest = glay_unit_sub(rest, it->pb_inline, clamped);
    rest = glay_unit_sub(rest, glay_unit_add(it->ms, it->me, clamped), clamped);
  }
  return rest;
}

/* CSS Flexbox 1, 9.7, resolving the flexible lengths. */
static void resolve(GLAY_Flex * f, GLAY_Unit inner, bool * clamped) {
  GLAY_Unit outer = glay_unit_zero(), initial;
  bool growing;
  for (size_t i = 0; i < f->count; i++) {
    const FlexItem * it = &f->items[i];
    outer = glay_unit_add(outer, glay_unit_add(it->hyp, it->pb_inline, clamped), clamped);
    outer = glay_unit_add(outer, glay_unit_add(it->ms, it->me, clamped), clamped);
  }
  growing = glay_unit_cmp(outer, inner) < 0;
  for (size_t i = 0; i < f->count; i++) {
    FlexItem * it = &f->items[i];
    int side = glay_unit_cmp(it->base, it->hyp);
    it->frozen = (growing ? it->grow : it->shrink) == 0 || (growing ? side > 0 : side < 0);
    it->target = it->frozen ? it->hyp : it->base;
  }
  initial = free_space(f, inner, clamped);
  for (;;) {
    Wide total = {0, 0};
    uint64_t factors = 0; /* the sum of the flex factors, saturating at one: what matters is whether it is below */
    GLAY_Unit remaining, violation = glay_unit_zero();
    bool negative;
    uint64_t left;
    size_t unfrozen = 0;
    for (size_t i = 0; i < f->count; i++) {
      const FlexItem * it = &f->items[i];
      uint64_t x;
      if (it->frozen) {
        continue;
      }
      unfrozen++;
      x = growing ? it->grow : it->shrink;
      factors = x >= FACTOR_ONE || factors + x >= FACTOR_ONE ? FACTOR_ONE : factors + x;
      total = wide_add(total, item_factor(it, growing));
    }
    if (!unfrozen) {
      return;
    }
    remaining = free_space(f, inner, clamped);
    if (factors < FACTOR_ONE) {
      /* The sum of the factors is below one: only that part of the initial free space is shared. */
      GLAY_Unit part = glay_unit_mul_div(initial, (int32_t)factors, FACTOR_ONE, GLAY_ROUND_ZERO, clamped);
      int64_t p = glay_unit_to_raw(part), m = glay_unit_to_raw(remaining);
      if ((p < 0 ? -p : p) < (m < 0 ? -m : m)) {
        remaining = part;
      }
    }
    negative = glay_unit_cmp(remaining, glay_unit_zero()) < 0;
    left = (uint64_t)(negative ? -(int64_t)glay_unit_to_raw(remaining) : (int64_t)glay_unit_to_raw(remaining));
    for (size_t i = 0; i < f->count; i++) {
      FlexItem * it = &f->items[i];
      Wide mine;
      GLAY_Unit part = glay_unit_zero(), unclamped;
      if (it->frozen) {
        continue;
      }
      mine = item_factor(it, growing);
      if (total.hi || total.lo) {
        /* In item order, each takes its share of what remains: growing rounds to the nearest unit, halves up, and
           shrinking truncates what is removed (design.md §14). */
        uint64_t q = share(left, mine, total, growing && !negative);
        part = glay_unit_from_raw((int64_t)q, clamped);
        left -= q;
        total = wide_sub(total, mine);
      }
      unclamped = negative ? glay_unit_sub(it->base, part, clamped) : glay_unit_add(it->base, part, clamped);
      it->target = unclamped;
      if (it->has_max) {
        it->target = glay_unit_min_of(it->target, it->max);
      }
      it->target = glay_unit_max_of(glay_unit_max_of(it->target, it->min), glay_unit_zero());
      it->violation = glay_unit_cmp(it->target, unclamped);
      violation = glay_unit_add(violation, glay_unit_sub(it->target, unclamped, clamped), clamped);
    }
    {
      int sign = glay_unit_cmp(violation, glay_unit_zero());
      for (size_t i = 0; i < f->count; i++) {
        FlexItem * it = &f->items[i];
        if (!it->frozen && (sign == 0 || (sign > 0 ? it->violation > 0 : it->violation < 0))) {
          it->frozen = true;
        }
      }
    }
  }
}

static GLAY_Result flex_start(GLAY_Flex ** state, GLAY_ModeStep * step, const GLAY_FlexInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * b;
  size_t n = 0;
  GLAY_Flex * f = (GLAY_Flex *)a->calloc_fn(a->ctx, 1, sizeof *f);
  if (!f) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  *state = f;
  for (b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    n++;
  }
  if ((uint64_t)n > glay_step_limits(step)->max_flex_items) {
    return flex_fail(error, GLAY_ERR_LIMIT, "A flex container has more items than the limit allows", "max_flex_items");
  }
  if (n && !(f->items = (FlexItem *)a->calloc_fn(a->ctx, n, sizeof *f->items))) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  f->count = n;
  n = 0;
  for (b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    f->items[n++].box = b;
  }
  return GLAY_OK;
}

/* Ask for item `it`'s layout at its target main size, its block size imposed when `stretched` is not NULL. */
static void item_layout(GLAY_Flex * f, GLAY_ModeStep * step, const GLAY_FlexInput * in, const FlexItem * it,
    const GLAY_Unit * stretched) {
  glay__child_space(&in->flow, in->inner_main, in->percent_block, in->content_block,
      glay_unit_add(it->target, it->pb_inline, in->clamped), glay_step_space(step)->environment, in->scrollport, &f->space);
  if (stretched) {
    f->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    f->space.fixed_block.value = *stretched;
  }
  f->asked = true;
  glay_step_layout(step, it->box, &f->space);
}

static GLAY_Result item_answer(GLAY_Flex * f, GLAY_ModeStep * step, const GLAY_FlexInput * in, FlexItem * it,
    GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  if (!res) {
    return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item answered with no layout", NULL);
  }
  in->absorb(in->user, glay_layout_result_deps(res));
  glay_layout_result_unref(it->result);
  it->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  it->cross = glay_fragment_size_in(glay_layout_result_fragment(res), &in->flow).block_size;
  f->asked = false;
  return GLAY_OK;
}

GLAY_Result glay__flex_run(GLAY_Flex ** state, GLAY_ModeStep * step, const GLAY_FlexInput * in, bool * waiting,
    GLAY_Error * error) {
  GLAY_Flex * f;
  GLAY_Result r;
  *waiting = false;
  if (!*state && (r = flex_start(state, step, in, error)) != GLAY_OK) {
    return r;
  }
  f = *state;
  if (f->phase == FLEX_SIZES) {
    while (f->next < f->count) {
      FlexItem * it = &f->items[f->next];
      ItemSizes s;
      if ((r = item_read(in, it, &s, error)) != GLAY_OK) {
        return r;
      }
      if (f->asked) {
        const GLAY_MeasureResult * res = glay_step_child_measure(step);
        if (!res) {
          return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item answered a measure with no sizes", NULL);
        }
        in->absorb(in->user, glay_measure_result_deps(res));
        it->min_content = glay_measure_result_min_content(res);
        it->max_content = glay_measure_result_max_content(res);
        it->measured = true;
        *in->clamped = *in->clamped || glay_measure_result_clamped(res);
        f->asked = false;
      }
      else if (s.needs_measure) {
        GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
        glay__measure_space(&in->flow, &indefinite, in->percent_block, in->content_block,
            glay_step_space(step)->environment, in->scrollport, &f->space);
        /* The item's percentage paddings are of the container's inline size, which is known. */
        f->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
        f->space.percent_inline.value = in->inner_main;
        f->asked = true;
        *waiting = true;
        glay_step_measure(step, it->box, &f->space);
        return GLAY_OK;
      }
      item_base(it, &s, it, in->clamped);
      f->next++;
    }
    resolve(f, in->inner_main, in->clamped);
    f->phase = FLEX_LAYOUT;
    f->next = 0;
  }
  if (f->phase == FLEX_LAYOUT) {
    while (f->next < f->count) {
      FlexItem * it = &f->items[f->next];
      if (!f->asked) {
        item_layout(f, step, in, it, NULL);
        *waiting = true;
        return GLAY_OK;
      }
      if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
      f->next++;
    }
    /* 9.4: the line's cross size. A single line in a container of definite size has that size; else the largest
       outer hypothetical cross size, held to the container's min and max. */
    if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
      f->line = in->content_block->value;
    }
    else {
      f->line = glay_unit_zero();
      for (size_t i = 0; i < f->count; i++) {
        const FlexItem * it = &f->items[i];
        f->line = glay_unit_max_of(f->line,
            glay_unit_add(it->cross, glay_unit_add(it->bs, it->be, in->clamped), in->clamped));
      }
      if (in->has_max) {
        f->line = glay_unit_min_of(f->line, in->max_block);
      }
      f->line = glay_unit_max_of(f->line, in->min_block);
    }
    f->phase = FLEX_STRETCH;
    f->next = 0;
  }
  while (f->next < f->count) {
    FlexItem * it = &f->items[f->next];
    if (f->asked) {
      if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
    }
    else if (it->stretch) {
      /* 9.4, step 11: laid out again at the stretched size, which is definite to its content (9.8). */
      GLAY_Unit v = glay_unit_sub(f->line, glay_unit_add(it->bs, it->be, in->clamped), in->clamped);
      if (it->has_max_block) {
        v = glay_unit_min_of(v, it->max_block);
      }
      v = glay_unit_max_of(glay_unit_max_of(v, it->min_block), it->pb_block);
      item_layout(f, step, in, it, &v);
      *waiting = true;
      return GLAY_OK;
    }
    f->next++;
  }
  return GLAY_OK;
}
