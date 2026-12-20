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
 * CSS Flexible Box Layout 1, 9: one line, in every flex direction, writing mode and direction (flex.h).
 *
 * Everything is kept in the container's logical axes: a row's main axis is its inline axis, a column's its block axis,
 * and the main-start edge is the logical start edge unless the direction is a reverse one. Margins are kept as the four
 * logical ones, and `ms`, `me`, `cs` and `ce` say which of them lie at the main and cross edges.
 */

#include "flex.h"

#include <stdlib.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"

#include <ghoti.io/layout/length.h>

/* Flex factors are kept in 1/65536, held to 32768, so that factor times a size in units fits 63 bits. */
#define FACTOR_ONE 65536
#define FACTOR_MAX ((uint64_t)32768 * FACTOR_ONE)

typedef struct FlexItem {
  const GLAY_Box * box;
  uint64_t grow, shrink;      /* factors, in 1/FACTOR_ONE */
  GLAY_Unit m[4];             /* used margins, logical: inline start, inline end, block start, block end */
  bool m_auto[4];             /* which of them are `auto` (their value is 0 until the free space is shared out) */
  GLAY_Unit pb_main, pb_cross; /* the padding and border in each axis */
  bool basis_definite;        /* its used flex basis is definite (9.8) */
  GLAY_Unit base;             /* the flex base size, content box */
  GLAY_Unit min, max;         /* used min and max main sizes, content box */
  bool has_max;
  GLAY_Unit hyp, target;      /* content box */
  int violation;              /* this round: -1 a max violation, 1 a min violation */
  bool frozen;
  bool stretch;               /* align-self: stretch applies */
  GLAY_Unit cmin, cmax;       /* min and max cross sizes, border box */
  bool has_cmax;
  GLAY_Unit inl_min, inl_max; /* inline min- and max-content contributions, border box, as measured */
  bool inl_measured;
  GLAY_Unit blk_content;      /* a column item's block size at its cross size, border box, as laid out */
  bool blk_measured;
  bool cross_known;           /* a column item's used cross (inline) size, border box, in `cross` */
  GLAY_LayoutResult * result;
  GLAY_Unit cross;            /* the border-box cross size */
  GLAY_Unit pos;              /* from the main-start edge to its margin box's main-start edge */
  size_t line;                /* the line it is on */
  size_t doc;                 /* its place in document order */
  int64_t order;              /* its `order` */
  uint8_t wbefore, wafter;    /* `wrap-before` and `wrap-after`: 0 auto, 1 avoid a break there, 2 force a flex line break */
  bool collapsed;             /* `visibility: collapse` (4.4) */
  GLAY_Unit strut;            /* the cross size of its line in the first round, once it is collapsed */
  GLAY_Unit cross_hyp;        /* a column item's cross size before any stretch */
  bool align_flex_start;      /* aligned at the cross-start edge (flex-start): else, when it does not stretch, at the logical start */
} FlexItem;

/* A flex line (9.3): `count` consecutive items from `first`. */
typedef struct FlexLine {
  size_t first, count, live; /* its items, and those of them that take part in this round */
  GLAY_Unit gaps;  /* the main gaps between its items */
  GLAY_Unit outer; /* the sum of its items' outer hypothetical main sizes and the gaps */
  GLAY_Unit cross; /* its cross size */
  GLAY_Unit cpos;  /* the logical cross offset of its margin box's logical-start edge in the content box */
} FlexLine;

typedef enum FlexPhase { FLEX_SIZES, FLEX_MAIN, FLEX_LAYOUT, FLEX_STRETCH } FlexPhase;

/* What the algorithm waits for. */
typedef enum FlexAsk { ASK_NONE, ASK_INLINE_MEASURE, ASK_CONTENT_LAYOUT, ASK_LAYOUT } FlexAsk;

struct GLAY_Flex {
  FlexItem * items;
  size_t count;
  size_t next;       /* the item the phase is at */
  FlexPhase phase;
  FlexAsk asked;
  bool column, reverse;
  int ms, me, cs, ce; /* the indices into `m` of the main-start, main-end, cross-start and cross-end margins */
  GLAY_ConstraintSpace space; /* alive until the item's answer comes back */
  GLAY_Unit inner;   /* the container's inner main size */
  FlexLine * lines;
  size_t line_count;
  bool wrap, wrap_reverse;
  int cl;            /* the index into `m` of the logical cross-start margin */
  GLAY_Unit main_gap, cross_gap;
  GLAY_Unit cross_inner; /* the container's inner cross size once known */
  bool round;        /* the second round, with the collapsed items struts (9.4, step 10) */
  bool any_collapsed;
};

/* Whether the item takes no part in this round: it is collapsed, and the round is the one that leaves a strut. */
static bool is_out(const GLAY_Flex * f, const FlexItem * it) {
  return f->round && it->collapsed;
}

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
  a->free_fn(a->ctx, f->lines);
  a->free_fn(a->ctx, f);
}

size_t glay__flex_count(const GLAY_Flex * f) {
  return f ? f->count : 0;
}

bool glay__flex_baselines_flipped(const GLAY_Flex * f) {
  return f && f->column && f->reverse;
}

void glay__flex_item(const GLAY_Flex * f, size_t index, GLAY_FlexPlaced * out) {
  const FlexItem * it = &f->items[index];
  bool clamped = false;
  const FlexLine * ln = &f->lines[it->line];
  GLAY_Unit start = glay_unit_add(it->pos, it->m[f->ms], &clamped), main, cross;
  {
    /* Within its line it is at the cross-start edge (flex-start) unless it stretches or has an auto margin: then the line
       is its margin box's. In a wrap-reverse container that edge is the logical end. */
    GLAY_Unit within = glay_unit_zero();
    if (f->wrap_reverse && it->align_flex_start && !it->stretch) {
      GLAY_Unit outer = glay_unit_add(it->cross, glay_unit_add(it->m[f->cl], it->m[f->cl + 1], &clamped), &clamped);
      within = glay_unit_max_of(glay_unit_sub(ln->cross, outer, &clamped), glay_unit_zero());
    }
    cross = glay_unit_add(glay_unit_add(ln->cpos, within, &clamped), it->m[f->cl], &clamped);
  }
  if (f->reverse) {
    /* Laid out from the main-start edge, which is the logical end edge. */
    main = glay_unit_sub(glay_unit_sub(f->inner, start, &clamped), glay_unit_add(it->target, it->pb_main, &clamped), &clamped);
  }
  else {
    main = start;
  }
  out->box = it->box;
  out->result = it->result;
  out->inline_offset = f->column ? cross : main;
  out->block_offset = f->column ? main : cross;
  for (int i = 0; i < 4; i++) {
    out->margin[i] = it->m[i];
  }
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

/* Whether the item is a scroll container in the main axis, the one axis whose overflow the automatic minimum size reads
   (CSS Flexbox 1, 4.5: "for main-axis scroll containers the automatic minimum size is zero"); `clip` and `visible` are
   non-scrollable (CSS Overflow 3, "non-scrollable overflow value"). `main_inline` says the main axis is the container's
   inline axis, which `flow` (the container's, and the item's: orthogonal items are refused) maps to a physical axis. */
static bool scroll_overflow(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool main_inline) {
  GMARK_CSS_Property_Id id = gmark_css_flow_axis(flow, main_inline) == GMARK_CSS_AXIS_HORIZONTAL ? props->overflow_x : props->overflow_y;
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  return v && !glay__is_keyword(v, "visible") && !glay__is_keyword(v, "clip");
}

/* What an item's flex base size and automatic minimum read of its style, besides what its measure gives. */
typedef struct ItemSizes {
  GLAY_Unit basis, pref, min, max, cross_pref;
  bool has_basis, has_pref, has_min, has_max, has_cross_pref;
  bool auto_min;      /* min size: auto, of a box that is not a scroll container */
  bool needs_content; /* its content's main size is read: a content basis, or an automatic minimum */
  bool needs_fit;     /* a column item whose inline size is its fit-content size */
} ItemSizes;

static bool main_is_inline(const GLAY_Flex * f) {
  return !f->column;
}

/* Whether a self-alignment value that is not `stretch` or `normal` puts the item at the cross-start edge (the only
   other values built, context.c), so that it is not stretched. */
static bool aligns_at_start(const GMARK_CSS_Value * align) {
  return align && (glay__is_keyword(align, "flex-start") || glay__is_keyword(align, "flow-start") ||
                      glay__is_keyword(align, "start") || glay__is_keyword(align, "self-start"));
}

/* Whether an item that does not stretch lies at the cross-start edge of its line, which is the edge of `flex-start`
   (computed as `flow-start`) and of `normal`; `start` and `self-start` are the logical edge, the other one in a wrap-reverse
   container. */
static bool aligns_flex_start(const GMARK_CSS_Value * align) {
  return !(align && (glay__is_keyword(align, "start") || glay__is_keyword(align, "self-start")));
}

/* Read item `it`'s edges and sizes. An anonymous item's style is its container's, none of whose box properties are
   its own: it takes the initial values. */
static GLAY_Result item_read(const GLAY_Flex * f, const GLAY_FlexInput * in, FlexItem * it, ItemSizes * s, GLAY_Error * error) {
  const GLAY_FlowProps * props = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Unit * main_basis = main_is_inline(f) ? &in->content_inline
                                                    : (in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL);
  const GLAY_Unit * cross_basis = main_is_inline(f) ? (in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL)
                                                     : &in->content_inline;
  GLAY_Edges padding, border;
  GLAY_Margin m[4];
  GLAY_SizeValue sv;
  bool bb;
  GLAY_Result r;
  memset(s, 0, sizeof *s);
  if (!style) {
    return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item has no style", NULL);
  }
  it->grow = 0;
  it->shrink = FACTOR_ONE;
  it->pb_main = it->pb_cross = glay_unit_zero();
  for (int i = 0; i < 4; i++) {
    it->m[i] = glay_unit_zero();
    it->m_auto[i] = false;
  }
  it->cmin = glay_unit_zero();
  it->cmax = glay_unit_zero();
  it->has_cmax = false;
  it->basis_definite = false;
  if (glay_box_anonymous(it->box)) {
    /* An anonymous item is aligned as its container aligns its items. */
    const GMARK_CSS_Computed_Style * parent = (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box));
    const GMARK_CSS_Value * pa = parent ? glay__value_single(gmark_css_computed_root(parent, props->align_items)) : NULL;
    it->stretch = !aligns_at_start(pa);
    it->align_flex_start = aligns_flex_start(pa);
    s->auto_min = true;
    s->needs_content = true;
    s->needs_fit = f->column && (!it->stretch || f->wrap);
    return GLAY_OK;
  }
  {
    const GMARK_CSS_Value * vis = glay__value_single(gmark_css_computed_root(style, props->visibility));
    it->collapsed = vis && glay__is_keyword(vis, "collapse");
  }
  it->grow = factor(style, props->flex_grow, 0);
  it->shrink = factor(style, props->flex_shrink, FACTOR_ONE);
  if ((r = glay__read_padding_border(props, style, &in->flow, in->content_inline, &padding, &border, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, &in->flow, in->content_inline, &m[0], &m[1], &m[2], &m[3], in->clamped, error)) != GLAY_OK) {
    return r;
  }
  for (int i = 0; i < 4; i++) {
    it->m[i] = m[i].value;
    it->m_auto[i] = m[i].is_auto;
  }
  {
    GLAY_Unit pi = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, in->clamped),
        glay_unit_add(border.inline_start, border.inline_end, in->clamped), in->clamped);
    GLAY_Unit pbk = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, in->clamped),
        glay_unit_add(border.block_start, border.block_end, in->clamped), in->clamped);
    it->pb_main = main_is_inline(f) ? pi : pbk;
    it->pb_cross = main_is_inline(f) ? pbk : pi;
  }
  bb = glay__border_box(props, style);
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 0), &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, main_basis, bb, it->pb_main, &s->pref, &s->has_pref, in->clamped, error)) != GLAY_OK) {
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
        if ((r = length_of(&sv, main_basis, bb, it->pb_main, &s->basis, &s->has_basis, in->clamped, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        /* `auto` is the main size property's value (7.2.1). */
        s->has_basis = s->has_pref;
        s->basis = s->pref;
      }
    }
  }
  it->basis_definite = s->has_basis;
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 1), &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, main_basis, bb, it->pb_main, &s->min, &s->has_min, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  s->auto_min = sv.kind == GLAY_SV_AUTO && !scroll_overflow(props, style, &in->flow, main_is_inline(f));
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 2), &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, main_basis, bb, it->pb_main, &s->max, &s->has_max, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  s->needs_content = !s->has_basis || s->auto_min;
  /* The cross axis: `stretch` (and `normal`, which behaves as it here) applies to an item whose cross size is `auto`
     and neither of whose cross margins is `auto` (8.3). */
  {
    const GMARK_CSS_Computed_Style * parent =
        (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box));
    const GMARK_CSS_Value * align = glay__value_single(gmark_css_computed_root(style, props->align_self));
    if (align && glay__is_keyword(align, "auto") && parent) {
      align = glay__value_single(gmark_css_computed_root(parent, props->align_items));
    }
    it->stretch = !aligns_at_start(align);
    it->align_flex_start = aligns_flex_start(align);
  }
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 0), &sv, error)) != GLAY_OK ||
      (r = length_of(&sv, cross_basis, bb, it->pb_cross, &s->cross_pref, &s->has_cross_pref, in->clamped, error)) != GLAY_OK) {
    return r;
  }
  it->stretch = it->stretch && sv.kind == GLAY_SV_AUTO && !it->m_auto[f->cs] && !it->m_auto[f->ce];
  {
    GLAY_Unit v;
    bool definite;
    if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 1), &sv, error)) != GLAY_OK ||
        (r = length_of(&sv, cross_basis, bb, it->pb_cross, &v, &definite, in->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (definite) {
      it->cmin = glay_unit_add(v, it->pb_cross, in->clamped);
    }
    if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 2), &sv, error)) != GLAY_OK ||
        (r = length_of(&sv, cross_basis, bb, it->pb_cross, &v, &definite, in->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (definite) {
      it->cmax = glay_unit_add(v, it->pb_cross, in->clamped);
      it->has_cmax = true;
    }
  }
  s->needs_fit = f->column && !s->has_cross_pref && (!it->stretch || f->wrap);
  return GLAY_OK;
}

/* A column item's used cross (inline) size, border box (9.4 step 7 and 9.8): its definite width, else the container's
   inline size less its margins when it stretches, else its fit-content size; held to its min and max width. */
static void item_cross_size(const GLAY_Flex * f, const GLAY_FlexInput * in, const ItemSizes * s, FlexItem * it) {
  GLAY_Unit avail = in->content_inline, c;
  bool * clamped = in->clamped;
  (void)f;
  if (!it->m_auto[f->cs]) {
    avail = glay_unit_sub(avail, it->m[f->cs], clamped);
  }
  if (!it->m_auto[f->ce]) {
    avail = glay_unit_sub(avail, it->m[f->ce], clamped);
  }
  avail = glay_unit_max_of(avail, glay_unit_zero());
  if (s->has_cross_pref) {
    c = glay_unit_add(s->cross_pref, it->pb_cross, clamped);
  }
  else if (it->stretch && !f->wrap) {
    c = avail;
  }
  else {
    c = glay_unit_min_of(it->inl_max, glay_unit_max_of(it->inl_min, avail));
  }
  if (it->has_cmax) {
    c = glay_unit_min_of(c, it->cmax);
  }
  c = glay_unit_max_of(glay_unit_max_of(c, it->cmin), it->pb_cross);
  it->cross = c;
  it->cross_hyp = c;
  it->cross_known = true;
}

/* The flex base size, the used min and max, and the hypothetical main size (9.2; 4.5 for the automatic minimum).
   `content` is what the item's content makes of its main size, border box, where it was asked. */
static void item_base(const FlexItem * measured, const ItemSizes * s, FlexItem * it, bool column, bool * clamped) {
  GLAY_Unit min_content = glay_unit_zero(), max_content = glay_unit_zero(), min = glay_unit_zero();
  if (column && measured->blk_measured) {
    min_content = max_content = glay_unit_max_of(glay_unit_sub(measured->blk_content, it->pb_main, clamped), glay_unit_zero());
  }
  else if (!column && measured->inl_measured) {
    min_content = glay_unit_max_of(glay_unit_sub(measured->inl_min, it->pb_main, clamped), glay_unit_zero());
    max_content = glay_unit_max_of(glay_unit_sub(measured->inl_max, it->pb_main, clamped), glay_unit_zero());
  }
  it->base = s->has_basis ? s->basis : max_content;
  it->has_max = s->has_max;
  it->max = s->max;
  if (s->has_min) {
    min = s->min;
  }
  else if (s->auto_min) {
    /* The content-based minimum size: the min-content size, capped by a definite preferred size (the specified size
       suggestion) and by a definite max size. */
    min = min_content;
    if (s->has_pref) {
      min = glay_unit_min_of(min, s->pref);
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

/* An item's margins along the main axis (an `auto` one is 0 here). */
static GLAY_Unit main_margins(const GLAY_Flex * f, const FlexItem * it, bool * clamped) {
  return glay_unit_add(it->m[f->ms], it->m[f->me], clamped);
}

/* The inner main size less the outer sizes of the items: frozen ones at their target, the rest at their base. */
static GLAY_Unit free_space(const GLAY_Flex * f, const FlexLine * ln, GLAY_Unit inner, bool * clamped) {
  GLAY_Unit rest = glay_unit_sub(inner, ln->gaps, clamped);
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    const FlexItem * it = &f->items[i];
    if (is_out(f, it)) {
      continue;
    }
    rest = glay_unit_sub(rest, it->frozen ? it->target : it->base, clamped);
    rest = glay_unit_sub(rest, it->pb_main, clamped);
    rest = glay_unit_sub(rest, main_margins(f, it, clamped), clamped);
  }
  return rest;
}

/* The sum of the items' outer hypothetical main sizes. */
static GLAY_Unit hypothetical_outer(const GLAY_Flex * f, const FlexLine * ln, bool * clamped) {
  GLAY_Unit outer = ln->gaps;
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    const FlexItem * it = &f->items[i];
    if (is_out(f, it)) {
      continue;
    }
    outer = glay_unit_add(outer, glay_unit_add(it->hyp, it->pb_main, clamped), clamped);
    outer = glay_unit_add(outer, main_margins(f, it, clamped), clamped);
  }
  return outer;
}

/* CSS Flexbox 1, 9.7, resolving the flexible lengths. */
static void resolve(GLAY_Flex * f, const FlexLine * ln, GLAY_Unit inner, bool * clamped) {
  GLAY_Unit initial;
  const size_t end_item = ln->first + ln->count;
  bool growing = glay_unit_cmp(hypothetical_outer(f, ln, clamped), inner) < 0;
  for (size_t i = ln->first; i < end_item; i++) {
    FlexItem * it = &f->items[i];
    int side = glay_unit_cmp(it->base, it->hyp);
    it->frozen = is_out(f, it) || (growing ? it->grow : it->shrink) == 0 || (growing ? side > 0 : side < 0);
    it->target = is_out(f, it) ? glay_unit_zero() : it->frozen ? it->hyp : it->base;
  }
  initial = free_space(f, ln, inner, clamped);
  for (;;) {
    Wide total = {0, 0};
    uint64_t factors = 0; /* the sum of the flex factors, saturating at one: what matters is whether it is below */
    GLAY_Unit remaining, violation = glay_unit_zero();
    bool negative;
    uint64_t left;
    size_t unfrozen = 0;
    for (size_t i = ln->first; i < end_item; i++) {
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
    remaining = free_space(f, ln, inner, clamped);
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
    for (size_t i = ln->first; i < end_item; i++) {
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
      for (size_t i = ln->first; i < end_item; i++) {
        FlexItem * it = &f->items[i];
        if (!it->frozen && (sign == 0 || (sign > 0 ? it->violation > 0 : it->violation < 0))) {
          it->frozen = true;
        }
      }
    }
  }
}


/* Share the free space out to the main-axis `auto` margins (9.5), and find where each item's margin box begins. */
static void place_main(GLAY_Flex * f, const FlexLine * ln, bool * clamped) {
  GLAY_Unit used = ln->gaps, free;
  int64_t autos = 0, k = 0, space;
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    const FlexItem * it = &f->items[i];
    if (is_out(f, it)) {
      continue;
    }
    used = glay_unit_add(used, glay_unit_add(it->target, it->pb_main, clamped), clamped);
    used = glay_unit_add(used, main_margins(f, it, clamped), clamped);
    autos += (it->m_auto[f->ms] ? 1 : 0) + (it->m_auto[f->me] ? 1 : 0);
  }
  free = glay_unit_sub(f->inner, used, clamped);
  space = glay_unit_to_raw(free);
  if (space <= 0) {
    autos = 0; /* overflowing boxes ignore their auto margins */
  }
  used = glay_unit_zero();
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    FlexItem * it = &f->items[i];
    const int sides[2] = {f->ms, f->me};
    for (int s = 0; s < 2; s++) {
      if (it->m_auto[sides[s]] && autos) {
        /* Equal shares: the differences of the running totals, each rounded to the nearest unit as Chromium's is (the
           text leaves a unit that does not divide to the implementation, design.md section 14). */
        int64_t share = (space * (k + 1) * 2 + autos) / (2 * autos) - (space * k * 2 + autos) / (2 * autos);
        it->m[sides[s]] = glay_unit_from_raw(share, clamped);
        k++;
      }
    }
    it->pos = used;
    if (is_out(f, it)) {
      continue;
    }
    used = glay_unit_add(used, glay_unit_add(it->target, it->pb_main, clamped), clamped);
    used = glay_unit_add(used, main_margins(f, it, clamped), clamped);
    used = glay_unit_add(used, f->main_gap, clamped);
  }
}

/* Share each item's free cross space out to its `auto` cross margins (9.6, step 13). */
static void place_cross(GLAY_Flex * f, bool * clamped) {
  for (size_t i = 0; i < f->count; i++) {
    FlexItem * it = &f->items[i];
    bool as = it->m_auto[f->cs], ae = it->m_auto[f->ce];
    GLAY_Unit outer, free;
    int64_t space;
    if (!as && !ae) {
      continue;
    }
    outer = glay_unit_add(it->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], clamped), clamped);
    free = glay_unit_sub(f->lines[it->line].cross, outer, clamped);
    space = glay_unit_to_raw(free);
    if (space <= 0) {
      continue; /* overflowing boxes ignore their auto margins */
    }
    if (as && ae) {
      it->m[f->cs] = glay_unit_from_raw(space / 2, clamped);
      it->m[f->ce] = glay_unit_from_raw(space - space / 2, clamped);
    }
    else {
      it->m[as ? f->cs : f->ce] = free;
    }
  }
}

/* A gap (CSS Box Alignment 3, 8): `normal` is zero in a flex container; a percentage is of the content box in that axis, and
   zero where that is indefinite. */
static GLAY_Result gap_of(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GLAY_Unit * basis,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  GLAY_LengthKind kind;
  GLAY_Result r;
  *out = glay_unit_zero();
  if (!v || glay__is_keyword(v, "normal")) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, basis, gmark_css_computed_effective_zoom(style), out, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    *out = glay_unit_zero();
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  return GLAY_OK;
}

/* `wrap-before` or `wrap-after` (CSS Text 4, #wrap-before) of a flex item: `flex` forces a flex line break there; `avoid` and
   `avoid-flex` suppress one unless nothing else in the line can break; `line` and `avoid-line` are for inline-level boxes. */
static uint8_t wrap_break(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  const GMARK_CSS_Value * v = style ? glay__value_single(gmark_css_computed_root(style, id)) : NULL;
  if (v && glay__is_keyword(v, "flex")) {
    return 2;
  }
  if (v && (glay__is_keyword(v, "avoid") || glay__is_keyword(v, "avoid-flex"))) {
    return 1;
  }
  return 0;
}

static int item_order_cmp(const void * a, const void * b) {
  const FlexItem * x = (const FlexItem *)a;
  const FlexItem * y = (const FlexItem *)b;
  if (x->order != y->order) {
    return x->order < y->order ? -1 : 1;
  }
  return x->doc < y->doc ? -1 : (x->doc > y->doc ? 1 : 0);
}

/* 9.3: collect the items into lines. A single-line container has one line; else a line takes items while their outer
   hypothetical main sizes and the gaps between them fit the container's inner main size, and at least one item. */
static GLAY_Result collect_lines(GLAY_Flex * f, const GLAY_FlexInput * in, GLAY_Error * error) {
  bool has_avail = false;
  GLAY_Unit avail = glay_unit_zero();
  bool * clamped = in->clamped;
  (void)error;
  if (!f->column) {
    has_avail = true;
    avail = in->content_inline;
  }
  else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
    has_avail = true;
    avail = in->content_block->value;
  }
  else if (in->has_max) {
    has_avail = true;
    avail = in->max_block;
  }
  f->line_count = 0;
  for (size_t i = 0; i < f->count; i++) {
    FlexItem * it = &f->items[i];
    GLAY_Unit outer = is_out(f, it) ? glay_unit_zero()
                                    : glay_unit_add(glay_unit_add(it->hyp, it->pb_main, clamped), main_margins(f, it, clamped), clamped);
    FlexLine * ln = f->line_count ? &f->lines[f->line_count - 1] : NULL;
    if (ln && ln->live && f->wrap && !is_out(f, it)) {
      const FlexItem * prev = &f->items[i - 1];
      bool forced = prev->wafter == 2 || it->wbefore == 2;
      bool full = has_avail &&
          glay_unit_cmp(glay_unit_add(glay_unit_add(ln->outer, f->main_gap, clamped), outer, clamped), avail) > 0;
      if (full && !forced && (prev->wafter == 1 || it->wbefore == 1)) {
        /* The break that is needed is one `wrap-after` or `wrap-before` asks to avoid: break at the last place in the
           line that is not avoided, if there is one, and the items after it go on the next line (CSS Text 4). */
        for (size_t k = i - 1; k > ln->first; k--) {
          if (f->items[k - 1].wafter != 1 && f->items[k].wbefore != 1) {
            ln->count = k - ln->first;
            ln->live = 0;
            ln->outer = glay_unit_zero();
            ln->gaps = glay_unit_zero();
            for (size_t j = ln->first; j < k; j++) {
              const FlexItem * q = &f->items[j];
              if (is_out(f, q)) {
                continue;
              }
              if (ln->live++) {
                ln->gaps = glay_unit_add(ln->gaps, f->main_gap, clamped);
                ln->outer = glay_unit_add(ln->outer, f->main_gap, clamped);
              }
              ln->outer = glay_unit_add(ln->outer,
                  glay_unit_add(glay_unit_add(glay_unit_add(q->hyp, q->pb_main, clamped), main_margins(f, q, clamped), clamped), glay_unit_zero(), clamped), clamped);
            }
            i = k - 1; /* the loop goes on from item k, which starts a line */
            ln = NULL;
            it = NULL;
            break;
          }
        }
        if (!it) {
          /* start the next line at k: `i` is k - 1 and the loop increments it */
          FlexLine * fresh = &f->lines[f->line_count++];
          memset(fresh, 0, sizeof *fresh);
          fresh->first = i + 1;
          continue;
        }
      }
      if (forced || full) {
        ln = NULL;
      }
    }
    if (!ln) {
      ln = &f->lines[f->line_count++];
      memset(ln, 0, sizeof *ln);
      ln->first = i;
    }
    if (!is_out(f, it)) {
      if (ln->live++) {
        ln->gaps = glay_unit_add(ln->gaps, f->main_gap, clamped);
        ln->outer = glay_unit_add(ln->outer, f->main_gap, clamped);
      }
      ln->outer = glay_unit_add(ln->outer, outer, clamped);
    }
    ln->count++;
    it->line = f->line_count - 1;
  }
  /* A line's items know it. */
  for (size_t l = 0; l < f->line_count; l++) {
    for (size_t j = f->lines[l].first; j < f->lines[l].first + f->lines[l].count; j++) {
      f->items[j].line = l;
    }
  }
  return GLAY_OK;
}

typedef enum AlignContent { AC_STRETCH, AC_FSTART, AC_FEND, AC_CENTER, AC_BETWEEN, AC_AROUND, AC_EVENLY } AlignContent;

/* Read `align-content` of a multi-line container (css-flexbox-1 8.4 with css-align-3 5.1): the value, and whether it is
   `safe`. `start` and `end` are the container's own edges, so they follow `wrap-reverse` (the cross-start edge is the
   logical end). Baseline values are refused by context.c. */
static AlignContent read_align_content(const GLAY_Flex * f, const GLAY_FlexInput * in, bool * safe) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const GMARK_CSS_Value * v = style ? gmark_css_computed_root(style, in->props->align_content) : NULL;
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  AlignContent out = AC_STRETCH;
  *safe = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "safe")) {
      *safe = true;
    }
    else if (glay__is_keyword(k, "flow-start") || glay__is_keyword(k, "flex-start")) {
      out = AC_FSTART;
    }
    else if (glay__is_keyword(k, "flow-end") || glay__is_keyword(k, "flex-end")) {
      out = AC_FEND;
    }
    else if (glay__is_keyword(k, "start")) {
      out = f->wrap_reverse ? AC_FEND : AC_FSTART;
    }
    else if (glay__is_keyword(k, "end")) {
      out = f->wrap_reverse ? AC_FSTART : AC_FEND;
    }
    else if (glay__is_keyword(k, "center")) {
      out = AC_CENTER;
    }
    else if (glay__is_keyword(k, "space-between")) {
      out = AC_BETWEEN;
    }
    else if (glay__is_keyword(k, "space-around")) {
      out = AC_AROUND;
    }
    else if (glay__is_keyword(k, "space-evenly")) {
      out = AC_EVENLY;
    }
  }
  return out;
}

/* floor(a * b / c) of non-negative integers. */
static int64_t scaled_floor(int64_t a, int64_t b, int64_t c) {
  /* a is below 2^31 and b at most the number of lines plus one, which `max_flex_items` holds below 2^26. */
  return (a * b) / c;
}

/* a * b / c of non-negative integers, rounded to the nearest, halves up. */
static int64_t scaled_nearest(int64_t a, int64_t b, int64_t c) {
  return (2 * a * b + c) / (2 * c);
}

/* 9.4, steps 9 and 16: stretch the lines (align-content: stretch, the initial value), then place them. `total` is the
   lines' cross sizes and the gaps between them, `cross` the container's inner cross size. */
static void align_lines(GLAY_Flex * f, const GLAY_FlexInput * in, GLAY_Unit total, GLAY_Unit cross) {
  bool * clamped = in->clamped;
  bool safe;
  AlignContent ac = read_align_content(f, in, &safe);
  int64_t free = (int64_t)glay_unit_to_raw(cross) - glay_unit_to_raw(total);
  int64_t n = (int64_t)f->line_count, lead = 0, between = 0; /* between: the extra space after line k is computed per line */
  GLAY_Unit offset;
  if (!n) {
    return;
  }
  if (free < 0) {
    /* The fallbacks of the distributing values (8.4); `safe` puts an overflowing subject at the start. */
    if (ac == AC_STRETCH || ac == AC_BETWEEN) {
      ac = AC_FSTART;
    }
    else if (ac == AC_AROUND || ac == AC_EVENLY) {
      ac = AC_CENTER;
      safe = true;
    }
    if (safe && ac != AC_FSTART) {
      /* `safe` falls back to `start` (CSS Box Alignment 3, 4.4), the container's own start edge, which wrap-reverse makes
         the far one (both pinned browsers do so). */
      ac = f->wrap_reverse ? AC_FEND : AC_FSTART;
    }
  }
  else if (ac == AC_BETWEEN && n == 1) {
    ac = AC_FSTART;
  }
  if (ac == AC_STRETCH) {
    for (int64_t k = 0; k < n; k++) {
      /* Chromium rounds each running total to the nearest unit, halves up (design.md section 14); the text leaves a unit
         that does not divide to the implementation. */
      int64_t extra = scaled_nearest(free, k + 1, n) - scaled_nearest(free, k, n);
      f->lines[k].cross = glay_unit_add(f->lines[k].cross, glay_unit_from_raw(extra, clamped), clamped);
    }
    free = 0;
  }
  switch (ac) {
  case AC_FEND:
    lead = free;
    break;
  case AC_CENTER:
    lead = free / 2;
    break;
  default:
    break;
  }
  (void)between;
  offset = glay_unit_from_raw(lead, clamped);
  for (int64_t k = 0; k < n; k++) {
    FlexLine * ln = &f->lines[k];
    GLAY_Unit extra = glay_unit_zero(), at;
    if (ac == AC_BETWEEN) {
      extra = glay_unit_from_raw(scaled_floor(free, k, n - 1), clamped);
    }
    else if (ac == AC_AROUND) {
      extra = glay_unit_from_raw(scaled_floor(free, 2 * k + 1, 2 * n), clamped);
    }
    else if (ac == AC_EVENLY) {
      extra = glay_unit_from_raw(scaled_floor(free, k + 1, n + 1), clamped);
    }
    /* `at` is the line's offset from the cross-start edge; the lines are one after another with a gap between. */
    at = glay_unit_add(glay_unit_add(offset, extra, clamped), glay_unit_zero(), clamped);
    ln->cpos = at; /* flex coordinates for now */
    offset = glay_unit_add(glay_unit_add(offset, ln->cross, clamped), f->cross_gap, clamped);
  }
  if (f->wrap_reverse) {
    for (int64_t k = 0; k < n; k++) {
      FlexLine * ln = &f->lines[k];
      ln->cpos = glay_unit_sub(glay_unit_sub(cross, ln->cpos, clamped), ln->cross, clamped);
    }
  }
}

static GLAY_Result flex_start(GLAY_Flex ** state, GLAY_ModeStep * step, const GLAY_FlexInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * b;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const GMARK_CSS_Value * dir = style ? glay__value_single(gmark_css_computed_root(style, in->props->flex_direction)) : NULL;
  size_t n = 0;
  GLAY_Flex * f = (GLAY_Flex *)a->calloc_fn(a->ctx, 1, sizeof *f);
  if (!f) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  *state = f;
  f->column = dir && (glay__is_keyword(dir, "column") || glay__is_keyword(dir, "column-reverse"));
  f->reverse = dir && (glay__is_keyword(dir, "row-reverse") || glay__is_keyword(dir, "column-reverse"));
  /* The main axis is the inline axis of a row and the block axis of a column; the cross-start edge is the logical one. */
  f->ms = f->column ? 2 : 0;
  f->me = f->ms + 1;
  if (f->reverse) {
    f->ms = f->me;
    f->me = f->ms - 1;
  }
  {
    const GMARK_CSS_Value * w = style ? glay__value_single(gmark_css_computed_root(style, in->props->flex_wrap)) : NULL;
    f->wrap_reverse = w && glay__is_keyword(w, "wrap-reverse");
    f->wrap = f->wrap_reverse || (w && glay__is_keyword(w, "wrap"));
  }
  f->cl = f->column ? 0 : 2;
  f->cs = f->cl;
  f->ce = f->cs + 1;
  if (f->wrap_reverse) {
    /* The cross-start edge is the logical end one (5.2). */
    f->cs = f->ce;
    f->ce = f->cl;
  }
  {
    GLAY_Unit inl = glay_unit_zero(), blk = glay_unit_zero();
    GLAY_Result r;
    const GLAY_Unit * block_basis = in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL;
    if (style && ((r = gap_of(style, in->props->column_gap, &in->content_inline, &inl, in->clamped, error)) != GLAY_OK ||
                     (r = gap_of(style, in->props->row_gap, in->content_block->kind == GLAY_SIZE_DEFINITE ? &in->content_block->value : block_basis,
                          &blk, in->clamped, error)) != GLAY_OK)) {
      return r;
    }
    f->main_gap = f->column ? blk : inl;
    f->cross_gap = f->column ? inl : blk;
  }
  for (b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    n++;
  }
  if ((uint64_t)n > glay_step_limits(step)->max_flex_items) {
    return flex_fail(error, GLAY_ERR_LIMIT, "A flex container has more items than the limit allows", "max_flex_items");
  }
  if (n && !(f->items = (FlexItem *)a->calloc_fn(a->ctx, n, sizeof *f->items))) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  if (n && !(f->lines = (FlexLine *)a->calloc_fn(a->ctx, n, sizeof *f->lines))) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  f->count = n;
  n = 0;
  for (b = next_item(glay_box_first_child(in->box)); b; b = next_item(glay_box_next_sibling(b))) {
    FlexItem * it = &f->items[n];
    it->box = b;
    it->doc = n++;
    /* `order`: an anonymous item's style is its container's, whose `order` is not its own (it is 0). */
    if (!glay_box_anonymous(b)) {
      const GMARK_CSS_Value * o =
          glay__value_single(gmark_css_computed_root((const GMARK_CSS_Computed_Style *)glay_box_style(b), in->props->order));
      const GMARK_CSS_Computed_Style * bs = (const GMARK_CSS_Computed_Style *)glay_box_style(b);
      if (o && (o->kind == GMARK_CSS_VAL_INTEGER || o->kind == GMARK_CSS_VAL_NUMBER)) {
        it->order = (int64_t)o->number;
      }
      it->wbefore = wrap_break(bs, in->props->wrap_before);
      it->wafter = wrap_break(bs, in->props->wrap_after);
    }
  }
  /* 5.4: the items are laid out, and painted, in order-modified document order. */
  if (f->count > 1) {
    qsort(f->items, f->count, sizeof *f->items, item_order_cmp);
  }
  return GLAY_OK;
}

/* Whether the container's block size is definite to its items' percentages (9.8, 1). */
static bool container_definite(const GLAY_FlexInput * in) {
  return in->content_block->kind == GLAY_SIZE_DEFINITE && in->percent_block->kind == GLAY_SIZE_DEFINITE;
}

/* Ask for item `it`'s layout at the border-box inline size `inline_size`, its block size imposed when `block` is not
   NULL (and then made definite to its content unless `mode` says otherwise), or as its content makes it (CONTENT). */
static void item_layout(GLAY_Flex * f, GLAY_ModeStep * step, const GLAY_FlexInput * in, const FlexItem * it,
    GLAY_Unit inline_size, const GLAY_Unit * block, GLAY_FlexBlock mode) {
  glay__child_space(&in->flow, in->content_inline, in->percent_block, in->content_block, inline_size,
      glay_step_space(step)->environment, in->scrollport, &f->space);
  if (block) {
    f->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    f->space.fixed_block.value = *block;
  }
  f->space.flex_block = (uint8_t)mode;
  f->asked = mode == GLAY_FLEX_BLOCK_CONTENT ? ASK_CONTENT_LAYOUT : ASK_LAYOUT;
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
  f->asked = ASK_NONE;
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
      if ((r = item_read(f, in, it, &s, error)) != GLAY_OK) {
        return r;
      }
      if (f->asked == ASK_INLINE_MEASURE) {
        const GLAY_MeasureResult * res = glay_step_child_measure(step);
        if (!res) {
          return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item answered a measure with no sizes", NULL);
        }
        in->absorb(in->user, glay_measure_result_deps(res));
        it->inl_min = glay_measure_result_min_content(res);
        it->inl_max = glay_measure_result_max_content(res);
        it->inl_measured = true;
        *in->clamped = *in->clamped || glay_measure_result_clamped(res);
        f->asked = ASK_NONE;
      }
      else if (f->asked == ASK_CONTENT_LAYOUT) {
        if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
          return r;
        }
        it->blk_content = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).block_size;
        it->blk_measured = true;
      }
      if (((!f->column && s.needs_content) || (f->column && s.needs_fit)) && !it->inl_measured) {
        /* Its inline contributions: a row item's main size, a column item's fit-content cross size. */
        GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
        glay__measure_space(&in->flow, &indefinite, in->percent_block, in->content_block,
            glay_step_space(step)->environment, in->scrollport, &f->space);
        /* The item's percentage paddings are of the container's inline size, which is known. */
        f->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
        f->space.percent_inline.value = in->content_inline;
        f->asked = ASK_INLINE_MEASURE;
        *waiting = true;
        glay_step_measure(step, it->box, &f->space);
        return GLAY_OK;
      }
      if (f->column && !it->cross_known) {
        item_cross_size(f, in, &s, it);
      }
      if (f->column && s.needs_content && !it->blk_measured) {
        /* Its content's block size at its cross size (9.2, E). */
        item_layout(f, step, in, it, it->cross, NULL, GLAY_FLEX_BLOCK_CONTENT);
        *waiting = true;
        return GLAY_OK;
      }
      item_base(it, &s, it, f->column, in->clamped);
      f->next++;
    }
    for (size_t i = 0; i < f->count; i++) {
      f->any_collapsed = f->any_collapsed || f->items[i].collapsed;
    }
    f->phase = FLEX_MAIN;
  }
again:
  if (f->phase == FLEX_MAIN) {
    if ((r = collect_lines(f, in, error)) != GLAY_OK) {
      return r;
    }
    if (!f->column) {
      f->inner = in->content_inline;
    }
    else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
      f->inner = in->content_block->value;
    }
    else {
      /* 9.2, step 3: the largest sum of the lines' hypothetical main sizes, held to the container's min and max. */
      f->inner = glay_unit_zero();
      for (size_t l = 0; l < f->line_count; l++) {
        f->inner = glay_unit_max_of(f->inner, f->lines[l].outer);
      }
      if (in->has_max) {
        f->inner = glay_unit_min_of(f->inner, in->max_block);
      }
      f->inner = glay_unit_max_of(f->inner, in->min_block);
    }
    for (size_t l = 0; l < f->line_count; l++) {
      resolve(f, &f->lines[l], f->inner, in->clamped);
      place_main(f, &f->lines[l], in->clamped);
    }
    f->phase = FLEX_LAYOUT;
    f->next = 0;
  }
  if (f->phase == FLEX_LAYOUT) {
    while (f->next < f->count) {
      FlexItem * it = &f->items[f->next];
      if (f->asked == ASK_NONE) {
        if (f->column) {
          /* Laid out at its used main size, definite to its content where its container's main size or its flex basis is. */
          GLAY_Unit block = glay_unit_add(it->target, it->pb_main, in->clamped);
          item_layout(f, step, in, it, it->cross, &block,
              it->basis_definite || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
        }
        else {
          item_layout(f, step, in, it, glay_unit_add(it->target, it->pb_main, in->clamped), NULL, GLAY_FLEX_BLOCK_NONE);
        }
        *waiting = true;
        return GLAY_OK;
      }
      if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
      if (!f->column) {
        it->cross = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).block_size;
      }
      f->next++;
    }
    /* 9.4, steps 8 to 15: the lines' cross sizes, the container's, and where the lines lie. */
    for (size_t l = 0; l < f->line_count; l++) {
      FlexLine * ln = &f->lines[l];
      ln->cross = glay_unit_zero();
      for (size_t i = ln->first; i < ln->first + ln->count; i++) {
        const FlexItem * it = &f->items[i];
        if (is_out(f, it)) {
          continue;
        }
        ln->cross = glay_unit_max_of(ln->cross,
            glay_unit_add(it->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped), in->clamped));
      }
    }
    if (f->any_collapsed && f->round) {
      /* 9.4, step 10: a line is at least as tall as the strut of each collapsed item in it. */
      for (size_t i = 0; i < f->count; i++) {
        const FlexItem * it = &f->items[i];
        if (it->collapsed) {
          f->lines[it->line].cross = glay_unit_max_of(f->lines[it->line].cross, it->strut);
        }
      }
    }
    if (!f->wrap) {
      /* A single line in a container of definite cross size has that size; else the largest outer cross size, held to the
         container's min and max. */
      if (f->line_count) {
        FlexLine * ln = &f->lines[0];
        if (f->column) {
          ln->cross = in->content_inline;
        }
        else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
          ln->cross = in->content_block->value;
        }
        else {
          if (in->has_max) {
            ln->cross = glay_unit_min_of(ln->cross, in->max_block);
          }
          ln->cross = glay_unit_max_of(ln->cross, in->min_block);
        }
      }
    }
    else {
      GLAY_Unit total = glay_unit_zero(), cross;
      for (size_t l = 0; l < f->line_count; l++) {
        total = glay_unit_add(total, f->lines[l].cross, in->clamped);
        if (l) {
          total = glay_unit_add(total, f->cross_gap, in->clamped);
        }
      }
      if (f->column) {
        cross = in->content_inline;
      }
      else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
        cross = in->content_block->value;
      }
      else {
        cross = total;
        if (in->has_max) {
          cross = glay_unit_min_of(cross, in->max_block);
        }
        cross = glay_unit_max_of(cross, in->min_block);
      }
      f->cross_inner = cross;
      align_lines(f, in, total, cross);
    }
    if (f->any_collapsed && !f->round) {
      /* 9.4, step 10: note the cross size of each collapsed item's line as its strut, and restart with the collapsed items
         at zero main size, the lines collected again, and everything after that without them. */
      for (size_t i = 0; i < f->count; i++) {
        FlexItem * it = &f->items[i];
        for (int k = 0; k < 4; k++) {
          if (it->m_auto[k]) {
            it->m[k] = glay_unit_zero();
          }
        }
        if (f->column) {
          it->cross = it->cross_hyp;
        }
        if (it->collapsed) {
          it->strut = f->lines[it->line].cross;
          it->base = it->hyp = it->min = it->max = it->target = glay_unit_zero();
          it->has_max = true;
          it->grow = it->shrink = 0;
          for (int k = 0; k < 4; k++) {
            it->m[k] = glay_unit_zero();
            it->m_auto[k] = false;
          }
        }
      }
      f->round = true;
      f->phase = FLEX_MAIN;
      f->next = 0;
      f->asked = ASK_NONE;
      goto again;
    }
    f->phase = FLEX_STRETCH;
    f->next = 0;
  }
  while (f->next < f->count) {
    FlexItem * it = &f->items[f->next];
    const FlexLine * ln = &f->lines[it->line];
    if (f->asked != ASK_NONE) {
      if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
      if (!f->column) {
        it->cross = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).block_size;
      }
    }
    else if (it->stretch) {
      /* 9.4, step 11: laid out again at the stretched size, which is definite to its content (9.8). */
      GLAY_Unit v = glay_unit_sub(ln->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped), in->clamped);
      if (it->has_cmax) {
        v = glay_unit_min_of(v, it->cmax);
      }
      v = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
      if (!f->column) {
        item_layout(f, step, in, it, glay_unit_add(it->target, it->pb_main, in->clamped), &v, GLAY_FLEX_BLOCK_NONE);
        *waiting = true;
        return GLAY_OK;
      }
      if (glay_unit_cmp(v, it->cross) != 0) {
        /* A column item whose width is the line's: its content's block size may change with it, but its own is imposed. */
        GLAY_Unit block = glay_unit_add(it->target, it->pb_main, in->clamped);
        it->cross = v;
        item_layout(f, step, in, it, v, &block,
            it->basis_definite || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
        *waiting = true;
        return GLAY_OK;
      }
    }
    f->next++;
  }
  place_cross(f, in->clamped);
  return GLAY_OK;
}
