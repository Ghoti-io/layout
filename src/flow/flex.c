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

#include "../core/scale.h"
#include "flex.h"
#include "wrap_flow.h"

#include <stdlib.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "align.h"
#include "balance.h"
#include "share.h"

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
  GLAY_Unit blk_at;           /* and the inline size (border box) that layout was at */
  bool blk_is_result;         /* and `result` is that layout still (no other has been asked of it since) */
  bool blk_measured;
  bool cross_known;           /* a column item's used cross (inline) size, border box, in `cross` */
  bool cross_fit;             /* and is its fit-content size, which its line's cross size may change (9.4, step 11) */
  bool cross_again;           /* and it was measured again at this round's used main size */
  bool cross_line;            /* its preferred, min or max cross size is `stretch` or `fit-content`: its line's cross size may change it too */
  GLAY_LayoutResult * result;
  GLAY_Unit cross;            /* the border-box cross size */
  GLAY_Unit pos;              /* from the main-start edge to its margin box's main-start edge */
  size_t line;                /* the line it is on */
  size_t doc;                 /* its place in document order */
  int64_t order;              /* its `order` */
  uint8_t wbefore, wafter;    /* `wrap-before` and `wrap-after`: 0 auto, 1 avoid a break there, 2 force a flex line break */
  bool collapsed;             /* `visibility: collapse` (4.4) */
  bool ortho;                 /* its inline axis is its container's block axis (CSS Writing Modes 4, 7.3): its main size is its inline size in a column and its block size in a row, the other way round from a column's item */
  bool flipped;               /* its block-start edge is its container's cross-end edge, so its baselines are measured from that edge */
  GLAY_Unit strut;            /* the cross size of its line in the first round, once it is collapsed */
  GLAY_Unit cross_hyp;        /* a column item's cross size before any stretch */
  GLAY_AlignWhere calign;     /* where it lies in its line's cross axis when it does not take the whole line, in flex terms */
  bool csafe;                 /* and falls back to the logical start edge of the line where it overflows it */
  uint8_t cbase;              /* 1: it is in its line's first-baseline group, 2: its last-baseline group, 0: neither */
  GLAY_Unit bfirst, blast;    /* a row item's baselines from the block-start edge of its border box, once it is laid out */
  bool scroll_block;          /* it is a scroll container in its block axis: its baselines are clamped, and its last is its end edge's */
  GLAY_Unit within;           /* the logical cross offset of its margin box's logical-start edge within its line */
  bool replaced;              /* a replaced element: its automatic minimum is the smaller of its suggestions (4.5) */
  bool cross_def;             /* its cross size is definite (its own, or a stretch that fills a single line of definite size, 9.8) */
  GLAY_Unit cross_def_bb;     /* and is this, border box, held to its min and max cross sizes */
  bool ratio_main_valid;      /* it has a preferred aspect ratio and a definite cross size: */
  GLAY_Unit ratio_main_bb;    /* its main size through the ratio, border box (the transferred size suggestion, 4.5; the base size, 9.2 B) */
  bool has_ratio;             /* it has a preferred aspect ratio (a replaced one's cannot be told without a cross size) */
  GLAY_Unit cmain_lo, cmain_hi; /* its min and max cross sizes through the ratio (4.5, the content size suggestion), border box */
  bool has_cmain_hi;
  bool cmax_content;          /* its max cross size is `min-content` and the like: its content height, which is its size laid out at an automatic height */
  bool cross_from_main;       /* a column item whose cross size is automatic and is not a single line's: with a ratio, it follows its main size (9.4, step 7) */
  bool main_pref_def;         /* its preferred main size is definite: */
  GLAY_Unit main_pref_bb;     /* that size held to its min and max, border box */
  GLAY_Ratio ratio;
  bool ratio_border;
  bool table;                 /* a table: never narrower than `inl_min`, and what is between its wrapper's edges and its content's counts as padding */
  GLAY_Unit automatic;        /* its max-content size where its width is `auto` */
  GLAY_Unit captions_need;    /* how wide its captions need it */
  GLAY_TableEdges edges;      /* its borders in the collapsed model */
  GLAY_Unit captions;         /* how high its captions are, as last laid out */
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

static GLAY_Baselines item_own_baselines(const GLAY_Flex * f, const FlexItem * it);
static GLAY_Unit main_margins(const GLAY_Flex * f, const FlexItem * it, bool * clamped);
static GLAY_Unit ratio_main(const GLAY_Flex * f, const FlexItem * it, GLAY_Unit cross, bool * clamped);
static bool ratio_from_cross(const GLAY_Flex * f, const FlexItem * it);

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
  bool balance;        /* `flex-wrap: balance` */
  uint64_t min_lines;  /* `flex-line-count`, where the container is multi-line; else 1 */
  int cl;            /* the index into `m` of the logical cross-start margin */
  GLAY_Unit main_gap, cross_gap;
  GLAY_Unit cross_inner; /* the container's inner cross size once known */
  GLAY_Unit lines_total;  /* the sum of the lines' cross sizes and the gaps between them */
  const GLAY_Unit * line_room; /* set while an item's cross size is found again at its line's (9.4, step 11): the available space */
  GLAY_Unit cross_extent; /* the cross size of a row container of automatic height: its lines' (9.4, step 15), 0 otherwise */
  bool round;        /* the second round, with the collapsed items struts (9.4, step 10) */
  GMARK_CSS_Flow flow;    /* the container's */
  GLAY_AlignKind jdist;   /* `justify-content`: the distributing value, or GLAY_AK_NORMAL */
  GLAY_AlignWhere jwhere; /* where it packs the items otherwise, from the main-start edge */
  bool jsafe;             /* and whether it falls back to the logical start edge where the items overflow */
  bool any_collapsed;
};

/* Whether the item takes no part in this round: it is collapsed, and the round is the one that leaves a strut. */
static bool is_out(const GLAY_Flex * f, const FlexItem * it) {
  return f->round && it->collapsed;
}

/* Whether the item's main axis is its own block axis: a column's item, or an orthogonal item in a row. Its main size is then
   its block size, laid out at a cross (inline) size found first (9.2 E); its cross size is its inline size, which is
   fit-content where it is not stretched. The other items' main size is their inline size, and their cross size their block
   size. */
static bool iblk(const GLAY_Flex * f, const FlexItem * it) {
  return f->column != it->ortho;
}

/* Whether the container's cross size is definite to the items it stretches: a column's always is (its inline size), a row's where
   its block size is. */
static bool cross_definite(const GLAY_Flex * f, const GLAY_FlexInput * in) {
  return f->column || in->content_block->kind == GLAY_SIZE_DEFINITE;
}

/* An item's laid-out extent along the container's main axis (an item whose main axis is its block axis: its block size) and
   along its cross axis, border box. */
static GLAY_Unit main_extent(const GLAY_Flex * f, const GLAY_Fragment * fr, const GMARK_CSS_Flow * flow) {
  GLAY_LogicalSize size = glay_fragment_size_in(fr, flow);
  return f->column ? size.block_size : size.inline_size;
}

static GLAY_Unit cross_extent(const GLAY_Flex * f, const GLAY_Fragment * fr, const GMARK_CSS_Flow * flow) {
  GLAY_LogicalSize size = glay_fragment_size_in(fr, flow);
  return f->column ? size.inline_size : size.block_size;
}

/* The room the cross size of an item that has its block axis for its main axis fits into, border box, before its margins: the
   container's inline size for a column; for a row it is its block size, where the item is orthogonal (7.3.1). */
static GLAY_Unit cross_room(const GLAY_Flex * f, const GLAY_FlexInput * in) {
  return f->column ? in->content_inline : in->ortho_room;
}

/* The available space in the cross axis, of a multi-line container whose `flex-line-count` is N: what is left of a definite
   size less N - 1 gaps, divided by N (CSS Flexbox 2, "Minimum Flex Lines"). N is the property's value, whatever the number of
   lines. An indefinite size, and the one a column is measured at to find its cross size, is left alone (both as Chromium). */
static GLAY_Unit per_line(const GLAY_Flex * f, const GLAY_FlexInput * in, GLAY_Unit room) {
  bool definite = f->column ? !in->inline_indefinite : in->content_block->kind == GLAY_SIZE_DEFINITE;
  int64_t left;
  if (f->min_lines <= 1 || !definite) {
    return room;
  }
  left = (int64_t)glay_unit_to_raw(room) - (int64_t)(f->min_lines - 1) * glay_unit_to_raw(f->cross_gap);
  return glay_unit_from_raw(left > 0 ? left / (int64_t)f->min_lines : 0, in->clamped);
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

void glay__flex_reversed(const GLAY_Flex * f, bool * inline_axis, bool * block_axis) {
  *inline_axis = f->column ? f->wrap_reverse : f->reverse;
  *block_axis = f->column ? f->reverse : f->wrap_reverse;
}

size_t glay__flex_count(const GLAY_Flex * f) {
  return f ? f->count : 0;
}

void glay__flex_item(const GLAY_Flex * f, size_t index, GLAY_FlexPlaced * out) {
  const FlexItem * it = &f->items[index];
  bool clamped = false;
  const FlexLine * ln = &f->lines[it->line];
  GLAY_Unit start = glay_unit_add(it->pos, it->m[f->ms], &clamped), main, cross;
  cross = glay_unit_add(glay_unit_add(ln->cpos, it->within, &clamped), it->m[f->cl], &clamped);
  if (f->reverse) {
    /* Laid out from the main-start edge, which is the logical end edge. */
    main = glay_unit_sub(glay_unit_sub(f->inner, start, &clamped), glay_unit_add(it->target, it->pb_main, &clamped), &clamped);
  }
  else {
    main = start;
  }
  out->box = it->box;
  out->result = it->result;
  out->baselines = item_own_baselines(f, it);
  out->inline_offset = f->column ? cross : main;
  out->block_offset = f->column ? main : cross;
  for (int i = 0; i < 4; i++) {
    out->margin[i] = it->m[i];
  }
}

static const GLAY_Box * next_item(const GLAY_FlexInput * in, const GLAY_Box * b) {
  while (b && (glay__box_out_of_flow(b) != GLAY_IN_FLOW || glay__box_legend(b) || (in->wrapped && glay__wrap_items_skip(in->wrapped, b)))) {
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

/* Whether the item is a scroll container in the main axis, the one axis whose overflow the automatic minimum size reads
   (CSS Flexbox 1, 4.5: "for main-axis scroll containers the automatic minimum size is zero"); `clip` and `visible` are
   non-scrollable (CSS Overflow 3, "non-scrollable overflow value"). `main_inline` says the main axis is the container's
   inline axis, which `flow` (the container's) maps to a physical axis. */
bool glay__scroll_overflow(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    bool main_inline) {
  GMARK_CSS_Property_Id id = gmark_css_flow_axis(flow, main_inline) == GMARK_CSS_AXIS_HORIZONTAL ? props->overflow_x : props->overflow_y;
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  if (v && glay__is_keyword(v, "visible")) {
    return glay__overflow_scrolls(props, style); /* `auto` beside a scrollable value */
  }
  return v && !glay__is_keyword(v, "clip");
}

/* What an item's flex base size and automatic minimum read of its style, besides what its measure gives. */
typedef struct ItemSizes {
  GLAY_Unit basis, pref, min, max, cross_pref;
  bool has_basis, has_pref, has_min, has_max, has_cross_pref;
  bool auto_min;      /* min size: auto, of a box that is not a scroll container */
  bool fit;           /* a legacy row's item whose content base is fitted (legacy_fit()), */
  GLAY_Unit fit_room; /* into this room, content box */
  bool needs_content; /* its content's main size is read: a content basis, or an automatic minimum */
  bool needs_fit;     /* a column item whose inline size is its fit-content size */
  bool border_box;    /* `box-sizing: border-box` */
  bool basis_kw;      /* the flex basis is a keyword (or a calc-size() of one) that depends on the item's sizes */
  bool basis_content; /* the flex basis is an intrinsic keyword of the block axis (a column item's), which is `content` */
  bool calc_pref, calc_min; /* the preferred or the min size is a calc-size() whose basis is automatic: put through it once the automatic size is known */
  GLAY_SizeValue calc_pref_sv, calc_min_sv;
  bool cmin_kw, cmax_kw;    /* a row item's min or max height is an intrinsic keyword: its content height, once laid out */
  bool measure_inline;      /* a keyword of the inline axis reads the item's min-content and max-content sizes */
  bool measure_block;       /* a keyword of a column item's block axis reads its content height */
  GLAY_Unit captions;       /* the part of the main axis's padding and border that is a table's captions, which `border-box` leaves out */
  bool has_pct;             /* the main axis's percentage basis, for a calc-size()'s percentages */
  GLAY_Unit pct;
} ItemSizes;

/* The content-box size `content` put through the calc-size() `sv` of the main axis whose basis is automatic. */
static GLAY_Result calc_of(const ItemSizes * s, const GLAY_SizeValue * sv, GLAY_Unit content, GLAY_Unit pb, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  GLAY_Unit v;
  pb = glay_unit_sub(pb, s->captions, clamped);
  GLAY_Result r = glay__calc_size(sv, s->border_box ? glay_unit_add(content, pb, clamped) : content, s->has_pct ? &s->pct : NULL, &v,
      clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  *out = glay_unit_max_of(s->border_box ? glay_unit_sub(v, pb, clamped) : v, glay_unit_zero());
  return GLAY_OK;
}

/* What one sizing property of an item resolves to (CSS Sizing 3 and 4, applied to a flex item). */
typedef struct SizeRead {
  bool has;      /* `value` is its content-box size */
  GLAY_Unit value;
  bool content;  /* it is an intrinsic keyword of a block axis whose size only the item's own layout gives: it acts as `auto` */
  bool unresolved_stretch; /* `stretch` or `stretch()` with nothing to fit into: it behaves as the property's initial value, a min size as 0 */
} SizeRead;

/* Whether the percentages and `stretch` of an item's inline size, where the container has no height of its own, are of the room its
   automatic one fits into: an orthogonal item's are (CSS Writing Modes 4, 7.3.1), as in a block container. */
static bool has_fallback(const GLAY_FlexInput * in, const FlexItem * it) {
  return it->ortho && glay_unit_cmp(in->ortho_room, glay_unit_zero()) > 0;
}

/* Resolve the sizing value `sv` of one axis of item `it` (`which`: 0 the preferred size or the flex basis, 1 the min, 2 the max).
   `main` says it is the main axis; `basis` is what its percentages resolve against (NULL: none); `pb` is the item's padding and
   border in it. A keyword of the inline axis reads the item's measured min-content and max-content sizes (`s->measure_inline`
   says so while they are not there yet, and `*out` has nothing); one of a column item's block axis reads its content height
   (`s->measure_block`). In a row item's block axis (the cross axis) an intrinsic keyword is its content height, which only the
   item's own layout gives: it acts as `auto` there, and `s->cmin_kw` and `s->cmax_kw` say a min or max one is to be applied
   once it is laid out. `stretch` fits the margin box into the container's inner size in that axis, where that is definite. */
static GLAY_Result size_read(const GLAY_Flex * f, const GLAY_FlexInput * in, const FlexItem * it, ItemSizes * s,
    const GLAY_SizeValue * sv, int which, bool main, const GLAY_Unit * basis, GLAY_Unit pb, SizeRead * out, GLAY_Error * error) {
  bool axis_inline = main ? !f->column : f->column;
  bool * clamped = in->clamped;
  GLAY_Unit margins = main ? main_margins(f, it, clamped) : glay_unit_add(it->m[f->cs], it->m[f->ce], clamped);
  GLAY_Unit bv = glay_unit_zero(), room = glay_unit_zero(), mn, mx, v;
  bool room_def, have = false;
  /* (`box-sizing: border-box` is the table's border box, which its captions are outside of) */
  const GLAY_Unit own_pb = it->table && axis_inline == it->ortho ? glay_unit_sub(pb, it->captions, clamped) : pb;
  GLAY_LengthKind kind;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (sv->kind == GLAY_SV_NONE) {
    return GLAY_OK;
  }
  if (sv->kind == GLAY_SV_AUTO) {
    if (sv->calc && which == 0) {
      s->calc_pref = true;
      s->calc_pref_sv = *sv;
    }
    else if (sv->calc && which == 1) {
      s->calc_min = true;
      s->calc_min_sv = *sv;
    }
    return GLAY_OK;
  }
  {
    bool cross = axis_inline == f->column; /* the container's cross axis, which `flex-line-count` divides */
    if (axis_inline) {
      room_def = !in->inline_indefinite;
      room = in->content_inline;
    }
    else {
      room_def = in->content_block->kind == GLAY_SIZE_DEFINITE;
      room = room_def ? in->content_block->value : glay_unit_zero();
      if (!room_def && has_fallback(in, it)) {
        room_def = true;
        room = in->ortho_room;
      }
    }
    if (cross && f->line_room) {
      room_def = true;
      room = glay_unit_sub(*f->line_room, margins, clamped);
    }
    else if (room_def) {
      room = glay_unit_sub(cross ? per_line(f, in, room) : room, margins, clamped);
    }
  }
  room = glay_unit_max_of(glay_unit_sub(room, pb, clamped), glay_unit_zero());
  if (sv->kind == GLAY_SV_LENGTH) {
    if ((r = glay_length_resolve(sv->value, basis, sv->zoom, &bv, &kind, clamped, error)) != GLAY_OK) {
      return r;
    }
    if (kind != GLAY_LENGTH_RESOLVED) {
      return GLAY_OK;
    }
    if (s->border_box) {
      bv = glay_unit_sub(bv, own_pb, clamped);
    }
    have = true;
  }
  else if (glay__size_is_stretch(sv->kind) || sv->kind == GLAY_SV_FIT_CONTENT_FN) {
    GLAY_Unit lim = room;
    bool lim_def = room_def;
    if (sv->kind == GLAY_SV_STRETCH_FN || sv->kind == GLAY_SV_FIT_CONTENT_FN) {
      /* The margin box is fitted into L. */
      if ((r = glay_length_resolve(sv->value, basis, sv->zoom, &v, &kind, clamped, error)) != GLAY_OK) {
        return r;
      }
      lim_def = kind == GLAY_LENGTH_RESOLVED;
      lim = lim_def ? glay_unit_max_of(glay_unit_sub(glay_unit_sub(v, margins, clamped), pb, clamped), glay_unit_zero())
                    : glay_unit_zero();
    }
    if (sv->kind != GLAY_SV_FIT_CONTENT_FN) {
      if (!lim_def) {
        out->unresolved_stretch = true;
        return GLAY_OK;
      }
      bv = lim;
      have = true;
    }
    else if (!lim_def) {
      /* CSS Sizing 4: an argument with no basis makes a preferred size fit-content, a min size min-content, a max size max-content. */
      GLAY_SizeValue as = *sv;
      as.kind = which == 0 ? GLAY_SV_FIT_CONTENT : which == 1 ? GLAY_SV_MIN_CONTENT : GLAY_SV_MAX_CONTENT;
      return size_read(f, in, it, s, &as, which, main, basis, pb, out, error);
    }
    else {
      room = lim;
      room_def = true;
    }
  }
  if (!have) {
    /* An intrinsic keyword (or fit-content(L), whose room is `room`). */
    if (axis_inline != it->ortho) {
      /* The item's inline axis (the container's block axis, for an orthogonal item). */
      if (!it->inl_measured) {
        s->measure_inline = true;
        return GLAY_OK;
      }
      mn = glay_unit_max_of(glay_unit_sub(it->inl_min, pb, clamped), glay_unit_zero());
      mx = glay_unit_max_of(glay_unit_sub(it->inl_max, pb, clamped), glay_unit_zero());
      bv = sv->kind == GLAY_SV_MIN_CONTENT ? mn : sv->kind == GLAY_SV_MAX_CONTENT ? mx
           : (room_def ? glay_unit_min_of(mx, glay_unit_max_of(mn, room)) : mx);
    }
    else if (main) {
      /* A column item's block axis: min-content, max-content and fit-content are the content height. */
      if (!it->blk_measured) {
        s->measure_block = true;
        return GLAY_OK;
      }
      /* With a preferred aspect ratio it is the used width through it, and not the content's (CSS Sizing 4, 5.1). */
      bv = glay_unit_max_of(glay_unit_sub(ratio_from_cross(f, it) ? ratio_main(f, it, it->cross, clamped) : it->blk_content,
                                pb, clamped), glay_unit_zero());
    }
    else {
      /* A row item's block axis: only its own layout gives its content height, and its own layout reads a calc-size() of it
         (block.c), so the item has no preferred size here and is not stretched. */
      out->content = true;
      if (!sv->calc) {
        if (which == 1) {
          s->cmin_kw = true;
        }
        else if (which == 2) {
          s->cmax_kw = true;
        }
      }
      return GLAY_OK;
    }
    have = true;
  }
  if (sv->calc) {
    GLAY_Unit size = s->border_box ? glay_unit_add(bv, own_pb, clamped) : bv;
    if ((r = glay__calc_size(sv, size, basis, &v, clamped, error)) != GLAY_OK) {
      return r;
    }
    bv = s->border_box ? glay_unit_sub(v, own_pb, clamped) : v;
  }
  out->has = true;
  out->value = glay_unit_max_of(bv, glay_unit_zero());
  return GLAY_OK;
}

static bool main_is_inline(const GLAY_Flex * f) {
  return !f->column;
}

/* Resolve how item `it` is aligned in its line's cross axis: its `align-self`, `auto` being its container's `align-items` (an
   anonymous item's is always that). `stretch` and `normal` stretch an item whose cross size is `auto` and which has no
   `auto` cross margin (item_read() settles that); one that does not is at the cross-start edge. A baseline value puts a
   row's item in a baseline group, and a column's, whose inline axis is not its main axis, at its fallback alignment. */
static void item_cross_align(const GLAY_Flex * f, const GLAY_FlexInput * in, FlexItem * it, const GMARK_CSS_Computed_Style * style,
    const GMARK_CSS_Computed_Style * parent) {
  const GLAY_FlowProps * props = in->props;
  GLAY_FlexAlign a = {GLAY_AK_AUTO, GLAY_ALIGN_DEFAULT};
  GLAY_AlignAxis axis = {f->wrap_reverse, 0, false};
  bool safe;
  it->flipped = false;
  if (style) {
    a = glay__align_read(gmark_css_computed_root(style, props->align_self));
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    /* An orthogonal item's side along the container's cross axis is its own along the other axis. */
    axis.self_flipped = glay__flow_start_side(&own, it->ortho ? f->column : !f->column) != glay__flow_start_side(&in->flow, !f->column);
    /* The item's block-start edge against the container's cross-start: a row's parallel item, or a column's orthogonal one, whose
       block axis is the cross axis. */
    it->flipped = f->column == it->ortho && glay__flow_start_side(&own, true) != glay__flow_start_side(&in->flow, !f->column);
  }
  if (glay__legacy_box(props, parent)) {
    /* A legacy box aligns every item by its `-webkit-box-align`; `align-self` has no effect. */
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(parent, props->box_align));
    a.kind = v && glay__is_keyword(v, "start")      ? GLAY_AK_FLOW_START
             : v && glay__is_keyword(v, "end")      ? GLAY_AK_FLOW_END
             : v && glay__is_keyword(v, "center")   ? GLAY_AK_CENTER
             : v && glay__is_keyword(v, "baseline") ? GLAY_AK_BASELINE
                                                    : GLAY_AK_STRETCH;
    a.safety = GLAY_ALIGN_DEFAULT;
  }
  if (a.kind == GLAY_AK_AUTO) {
    a = parent ? glay__align_read(gmark_css_computed_root(parent, props->align_items)) : (GLAY_FlexAlign){GLAY_AK_NORMAL, GLAY_ALIGN_DEFAULT};
  }
  it->stretch = a.kind == GLAY_AK_NORMAL || a.kind == GLAY_AK_STRETCH || a.kind == GLAY_AK_AUTO;
  it->cbase = 0;
  if (a.kind == GLAY_AK_BASELINE || a.kind == GLAY_AK_LAST_BASELINE) {
    /* In a row the baseline is the item's block-axis one. In a column the cross axis is the item's inline axis, where a box has no
       baseline: the items of a line share a group all the same (CSS Align 3, 9.1, "baseline-sharing group"), start-aligned
       and flush with the line's cross-start edge (first) or cross-end edge (last), as both pinned browsers do
       (flex-baseline-column-fallback). */
    it->cbase = a.kind == GLAY_AK_BASELINE ? 1 : 2;
  }
  it->calign = glay__align_where(&a, &axis, &safe);
  it->csafe = safe;
}

/* The main size, border box, that `cross` (border box) gives an item with preferred aspect ratio `it->ratio` (CSS Sizing 4, 5.1:
   the content boxes, or the border boxes for a `<ratio>` alone under border-box sizing). */
static GLAY_Unit ratio_main(const GLAY_Flex * f, const FlexItem * it, GLAY_Unit cross, bool * clamped) {
  int32_t num = f->column ? it->ratio.h : it->ratio.w, den = f->column ? it->ratio.w : it->ratio.h;
  if (it->ratio_border) {
    /* (of a table's border box, which its captions are outside of) */
    const GLAY_Unit captions = it->table && it->ortho != f->column ? it->captions : glay_unit_zero();
    return glay_unit_max_of(glay_unit_add(glay_unit_mul_div(cross, num, den, GLAY_ROUND_ZERO, clamped), captions, clamped), it->pb_main);
  }
  return glay_unit_add(glay_unit_mul_div(glay_unit_max_of(glay_unit_sub(cross, it->pb_cross, clamped), glay_unit_zero()), num, den,
                           GLAY_ROUND_ZERO, clamped), it->pb_main, clamped);
}

/* Whether a column's item has its content height from its used width, through its ratio (9.2 E): that a box is no lower than its
   content is its automatic minimum (CSS Sizing 4, 5.3), which `min-height` turns off, and no part of its flex base size. */
static bool ratio_from_cross(const GLAY_Flex * f, const FlexItem * it) {
  return f->column && !it->ortho && it->has_ratio && !it->replaced && it->cross_known;
}

/* An item's definite cross size and, where it has a preferred aspect ratio, its main size through it (CSS Flexbox 1, 9.2 B and
   4.5). The cross size is definite where its own preferred cross size is, or where it stretches to fill a single line of a
   container whose cross size is (9.8); it is held to its min and max cross sizes. */
static GLAY_Result item_ratio(const GLAY_Flex * f, const GLAY_FlexInput * in, FlexItem * it, const ItemSizes * s, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  bool * clamped = in->clamped;
  GLAY_Unit v = glay_unit_zero();
  GLAY_Result r;
  it->replaced = glay__box_replaced(it->box) != NULL;
  it->cross_from_main = f->column && !s->has_cross_pref && (!it->stretch || f->wrap);
  it->cross_def = it->ratio_main_valid = it->has_ratio = false;
  if (s->has_cross_pref) {
    v = glay_unit_add(s->cross_pref, it->pb_cross, clamped);
    it->cross_def = true;
  }
  else if (it->stretch && !f->wrap) {
    if (f->column) {
      v = in->content_inline;
      it->cross_def = true;
    }
    else if (in->content_block->kind == GLAY_SIZE_DEFINITE) {
      v = in->content_block->value;
      it->cross_def = true;
    }
    if (it->cross_def) {
      v = glay_unit_sub(glay_unit_sub(v, it->m[f->cs], clamped), it->m[f->ce], clamped);
    }
  }
  if (it->cross_def) {
    if (it->has_cmax) {
      v = glay_unit_min_of(v, it->cmax);
    }
    it->cross_def_bb = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
  }
  if (!it->replaced) {
    it->has_ratio = glay__aspect_ratio(in->props, style, &in->flow, &it->ratio, &it->ratio_border);
    if (it->has_ratio && it->cross_def) {
      it->ratio_main_bb = ratio_main(f, it, it->cross_def_bb, clamped);
      it->ratio_main_valid = true;
    }
  }
  else if (it->cross_def) {
    GLAY_Size pi = {in->inline_indefinite ? GLAY_SIZE_INDEFINITE : GLAY_SIZE_DEFINITE, in->content_inline};
    if ((r = glay__replaced_through_ratio(in->props, it->box, &in->flow, &pi, in->percent_block, !f->column, false,
             it->cross_def_bb, &it->has_ratio, &it->ratio_main_bb, clamped, error)) != GLAY_OK) {
      return r;
    }
    it->ratio_main_valid = it->has_ratio;
  }
  /* The content size suggestion holds the item's content to its min and max cross sizes carried through the ratio. */
  it->cmain_lo = glay_unit_zero();
  it->has_cmain_hi = false;
  for (int k = 0; k < 2; k++) {
    GLAY_Unit c = k == 0 ? it->cmin : it->cmax, out = glay_unit_zero();
    bool has = false;
    if (k == 0 ? glay_unit_cmp(it->cmin, it->pb_cross) <= 0 : !it->has_cmax) {
      continue;
    }
    if (!it->replaced) {
      if (it->has_ratio) {
        out = ratio_main(f, it, c, clamped);
        has = true;
      }
    }
    else {
      GLAY_Size pi = {in->inline_indefinite ? GLAY_SIZE_INDEFINITE : GLAY_SIZE_DEFINITE, in->content_inline};
      if ((r = glay__replaced_through_ratio(in->props, it->box, &in->flow, &pi, in->percent_block, !f->column, false, c, &has,
               &out, clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    if (has && k == 0) {
      it->cmain_lo = out;
    }
    else if (has) {
      it->cmain_hi = out;
      it->has_cmain_hi = true;
    }
  }
  return GLAY_OK;
}

/* Whether a cross size of this kind depends on the space there is in the cross axis, which is the item's line's in the end (9.4,
   step 11). `inl`: the cross axis is the item's inline axis; `fit-content` is the content height in the other one. */
static bool fits_line(GLAY_SizeValueKind kind, bool inl) {
  return kind == GLAY_SV_STRETCH || (inl && kind == GLAY_SV_FIT_CONTENT);
}

/* A legacy box's row fits the content size of an item whose `width` and `flex-basis` are `auto` into the container's
   inline size less the item's margins, as a block's shrink-to-fit width is (both pinned browsers for `width`; `content`
   and `max-content` bases are the max-content size, as Chromium). Under a container being measured there is no room to fit. */
static void legacy_fit(const GLAY_Flex * f, const GLAY_FlexInput * in, const FlexItem * it, ItemSizes * s) {
  if (f->column || it->ortho || in->inline_indefinite) {
    return;
  }
  s->fit = true;
  s->fit_room = glay_unit_sub(glay_unit_sub(glay_unit_sub(in->content_inline, it->m[0], in->clamped), it->m[1], in->clamped),
      it->pb_main, in->clamped);
}

/* A table is never narrower than its content and its captions need: the least cross size of one whose inline size that is. */
static void table_least(const GLAY_Flex * f, FlexItem * it) {
  if (it->inl_measured && iblk(f, it)) {
    it->cmin = glay_unit_max_of(it->cmin, it->inl_min);
  }
}

/* Read item `it`'s edges and sizes. An anonymous item's style is its container's, none of whose box properties are
   its own: it takes the initial values. */
static GLAY_Result item_read(const GLAY_Flex * f, const GLAY_FlexInput * in, FlexItem * it, ItemSizes * s, GLAY_Error * error) {
  const GLAY_FlowProps * props = in->props;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(it->box);
  const GLAY_Unit * inline_basis = in->inline_indefinite ? NULL : &in->content_inline;
  const GLAY_Unit * block_basis = in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL;
  const GLAY_Unit * main_basis, * cross_basis;
  GLAY_Edges padding, border;
  GLAY_Margin m[4];
  GLAY_SizeValue sv;
  bool bb;
  GLAY_Result r;
  SizeRead rd;
  memset(s, 0, sizeof *s);
  if (!style) {
    return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item has no style", NULL);
  }
  it->grow = 0;
  it->shrink = FACTOR_ONE;
  it->ortho = false;
  it->table = glay__table_wrapper(it->box);
  if (!glay_box_anonymous(it->box) && !glay__box_replaced(it->box)) {
    /* A replaced element is sized in its container's axes whatever its own writing mode (replaced.c). */
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    it->ortho = gmark_css_flow_axis(&own, true) != gmark_css_flow_axis(&in->flow, true);
  }
  if (!block_basis && has_fallback(in, it)) {
    block_basis = &in->ortho_room;
  }
  main_basis = main_is_inline(f) ? inline_basis : block_basis;
  cross_basis = main_is_inline(f) ? block_basis : inline_basis;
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
    item_cross_align(f, in, it, NULL, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box)));
    s->auto_min = true;
    if (glay__legacy_box(props, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box)))) {
      /* A legacy box's anonymous item: `-webkit-box-flex` 0, no automatic minimum, a row's base fitted. */
      it->shrink = 0;
      s->auto_min = false;
      legacy_fit(f, in, it, s);
    }
    s->needs_content = true;
    s->needs_fit = iblk(f, it) && (it->table || !it->stretch || f->wrap || !cross_definite(f, in));
    if (it->table) {
      table_least(f, it);
    }
    return GLAY_OK;
  }
  {
    const GMARK_CSS_Value * vis = glay__value_single(gmark_css_computed_root(style, props->visibility));
    /* (a legacy box's items do not collapse, as Chromium) */
    it->collapsed = vis && glay__is_keyword(vis, "collapse") &&
                    !glay__legacy_box(props, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box)));
  }
  it->scroll_block = glay__scroll_overflow(props, style, &in->flow, false) && !glay__box_fieldset(it->box); /* (its content box scrolls) */
  const bool legacy = glay__legacy_box(props, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box)));
  /* A legacy box's items grow and shrink by `-webkit-box-flex` alone; `flex-grow` and `flex-shrink` have no effect. */
  it->grow = factor(style, legacy ? props->box_flex : props->flex_grow, 0);
  it->shrink = legacy ? it->grow : factor(style, props->flex_shrink, FACTOR_ONE);
  bool fits = false; /* `flex-basis: auto`, whose content size a legacy row fits */
  /* (in the trial run of 9.9.2 the percentages of the size being found are cyclic: zero) */
  GLAY_Unit edge_basis = in->sizes_only ? glay_unit_zero() : in->content_inline;
  if ((r = glay__read_padding_border(props, style, &in->flow, edge_basis, &padding, &border, in->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, style, &in->flow, edge_basis, &m[0], &m[1], &m[2], &m[3], in->clamped, error)) != GLAY_OK) {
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
    if (it->table) {
      /* All that is between the wrapper's edges and the table's content edges is the item's border and padding (CSS Flexbox 1, 4), its
         captions too. */
      GLAY_Unit * const own_inline = it->ortho ? &pbk : &pi, * const own_block = it->ortho ? &pi : &pbk;
      if (it->inl_measured && it->edges.collapsed) {
        *own_inline = it->edges.inline_edges;
        *own_block = it->edges.block_edges;
      }
      *own_block = glay_unit_add(*own_block, it->captions, in->clamped);
    }
    it->pb_main = main_is_inline(f) ? pi : pbk;
    it->pb_cross = main_is_inline(f) ? pbk : pi;
  }
  bb = glay__border_box(props, style);
  s->border_box = bb;
  s->captions = it->table && iblk(f, it) ? it->captions : glay_unit_zero();
  s->has_pct = main_basis != NULL;
  s->pct = main_basis ? *main_basis : glay_unit_zero();
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 0), &sv, error)) != GLAY_OK ||
      (r = size_read(f, in, it, s, &sv, 0, true, main_basis, it->pb_main, &rd, error)) != GLAY_OK) {
    return r;
  }
  s->pref = rd.value;
  s->has_pref = rd.has;
  s->basis_kw = sv.kind != GLAY_SV_LENGTH; /* (of `flex-basis: auto`) */
  {
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->flex_basis));
    if (!v) {
      return flex_fail(error, GLAY_ERR_INTERNAL, "markup has no computed flex-basis", "flex-basis");
    }
    if (!glay__is_keyword(v, "content")) {
      bool calc_pref = s->calc_pref;
      GLAY_SizeValue calc_pref_sv = s->calc_pref_sv;
      if ((r = glay__read_size(style, props->flex_basis, &sv, error)) != GLAY_OK) {
        return r;
      }
      if (sv.kind != GLAY_SV_AUTO || sv.calc) {
        /* A flex-basis is the main size property's values (7.2.1): a length, a keyword or a calc-size(). */
        if (sv.kind == GLAY_SV_AUTO) {
          /* calc-size(auto, ...): the content size put through it, as the main size's would be. */
          s->basis_content = true;
          s->calc_pref = true;
          s->calc_pref_sv = sv;
        }
        else {
          if ((r = size_read(f, in, it, s, &sv, 0, true, main_basis, it->pb_main, &rd, error)) != GLAY_OK) {
            return r;
          }
          s->has_basis = rd.has;
          s->basis = rd.value;
          s->basis_kw = sv.kind != GLAY_SV_LENGTH;
          /* A basis that does not resolve is `content` (a percentage of nothing, 9.2: cyclic; a column item's intrinsic keyword is
             its content height), except a `stretch` with nothing to fit into, which is `auto`. */
          s->basis_content = !rd.has && !rd.unresolved_stretch;
          if (rd.unresolved_stretch) {
            s->has_basis = s->has_pref;
            s->basis = s->pref;
          }
          /* A column item's intrinsic basis is its content height, which is what `content` is. */
          s->calc_pref = calc_pref;
          s->calc_pref_sv = calc_pref_sv;
        }
      }
      else {
        /* `auto` is the main size property's value (7.2.1). */
        fits = legacy && !s->has_pref && !s->calc_pref;
        s->has_basis = s->has_pref;
        s->basis = s->pref;
      }
    }
  }
  it->basis_definite = s->has_basis;
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 1), &sv, error)) != GLAY_OK ||
      (r = size_read(f, in, it, s, &sv, 1, true, main_basis, it->pb_main, &rd, error)) != GLAY_OK) {
    return r;
  }
  s->min = rd.value;
  s->has_min = rd.has;
  /* An automatic minimum (4.5) is `auto`'s, and not a `stretch`'s with nothing to fit into, which is 0 (CSS Sizing 3,
     "Stretch-fit Sizing"); an intrinsic keyword of the block axis is the item's content height, which is not held to its
     specified or max size (it is the automatic size, CSS Sizing 3). */
  /* A legacy box's items have no automatic minimum (both pinned browsers, webkit-box-item-shrink). */
  s->auto_min = !legacy && sv.kind == GLAY_SV_AUTO &&
                !glay__scroll_overflow(props, style, &in->flow, main_is_inline(f));
  if (fits) {
    legacy_fit(f, in, it, s);
  }
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, main_is_inline(f), 2), &sv, error)) != GLAY_OK ||
      (r = size_read(f, in, it, s, &sv, 2, true, main_basis, it->pb_main, &rd, error)) != GLAY_OK) {
    return r;
  }
  s->max = rd.value;
  s->has_max = rd.has;
  s->needs_content = !s->has_basis || s->auto_min || s->calc_pref || s->calc_min || s->measure_inline || s->measure_block ||
      it->table; /* (its borders, its captions and the least it can be are its content's to say) */
  /* The cross axis: `stretch` (and `normal`, which behaves as it here) applies to an item whose cross size is `auto`
     and neither of whose cross margins is `auto` (8.3). */
  {
    item_cross_align(f, in, it, style, (const GMARK_CSS_Computed_Style *)glay_box_style(glay_box_parent(it->box)));
  }
  if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 0), &sv, error)) != GLAY_OK ||
      (r = size_read(f, in, it, s, &sv, 0, false, cross_basis, it->pb_cross, &rd, error)) != GLAY_OK) {
    return r;
  }
  it->cross_line = fits_line(sv.kind, iblk(f, it));
  s->cross_pref = rd.value;
  s->has_cross_pref = rd.has;
  /* `stretch` applies to an item whose cross size is `auto`: not to a keyword's, nor a calc-size()'s. */
  it->stretch = it->stretch && sv.kind == GLAY_SV_AUTO && !sv.calc && !it->m_auto[f->cs] && !it->m_auto[f->ce];
  if (it->m_auto[f->cs] || it->m_auto[f->ce]) {
    it->cbase = 0; /* an `auto` cross margin leaves align-self nothing to do (8.3) */
  }
  {
    if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 1), &sv, error)) != GLAY_OK ||
        (r = size_read(f, in, it, s, &sv, 1, false, cross_basis, it->pb_cross, &rd, error)) != GLAY_OK) {
      return r;
    }
    if (rd.has) {
      it->cmin = glay_unit_add(rd.value, it->pb_cross, in->clamped);
    }
    it->cross_line = it->cross_line || fits_line(sv.kind, iblk(f, it));
    if ((r = glay__read_size(style, glay__axis_property(props, &in->flow, !main_is_inline(f), 2), &sv, error)) != GLAY_OK ||
        (r = size_read(f, in, it, s, &sv, 2, false, cross_basis, it->pb_cross, &rd, error)) != GLAY_OK) {
      return r;
    }
    if (rd.has) {
      it->cmax = glay_unit_add(rd.value, it->pb_cross, in->clamped);
      it->has_cmax = true;
    }
    it->cross_line = it->cross_line || fits_line(sv.kind, iblk(f, it));
  }
  it->cmax_content = s->cmax_kw;
  s->needs_fit = iblk(f, it) && ((!s->has_cross_pref && (!it->stretch || f->wrap || !cross_definite(f, in))) || s->measure_inline || it->table);
  if (it->table) {
    table_least(f, it);
  }
  if ((r = item_ratio(f, in, it, s, error)) != GLAY_OK) {
    return r;
  }
  /* A base size through the ratio is not of the content's layout: a definite flex basis (9.8). A column's item has one from
     its fit-content width too (both pinned browsers). */
  it->basis_definite = it->basis_definite || (!s->has_basis && (it->ratio_main_valid || (f->column && it->has_ratio && !it->replaced)));
  it->main_pref_def = s->has_pref;
  if (s->has_pref) {
    GLAY_Unit v = s->has_max ? glay_unit_min_of(s->pref, s->max) : s->pref;
    v = s->has_min ? glay_unit_max_of(v, s->min) : v;
    it->main_pref_bb = glay_unit_add(v, it->pb_main, in->clamped);
  }
  return GLAY_OK;
}

/* A column item's used cross (inline) size, border box (9.4 step 7 and 9.8): its definite width, else the container's
   inline size less its margins when it stretches, else its fit-content size; held to its min and max width. */
static void item_cross_size(const GLAY_Flex * f, const GLAY_FlexInput * in, const ItemSizes * s, FlexItem * it) {
  GLAY_Unit avail = f->line_room ? *f->line_room : per_line(f, in, cross_room(f, in)), c;
  bool * clamped = in->clamped;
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
  else if (it->stretch && (f->line_room || (!f->wrap && cross_definite(f, in)))) {
    c = avail;
  }
  else {
    c = glay_unit_min_of(it->table ? it->automatic : it->inl_max, glay_unit_max_of(it->inl_min, avail));
    it->cross_fit = true;
  }
  if (it->has_cmax) {
    c = glay_unit_min_of(c, it->cmax);
  }
  c = glay_unit_max_of(glay_unit_max_of(c, it->cmin), it->pb_cross);
  it->cross = c;
  it->cross_hyp = c;
  it->cross_known = true;
}

/* A content-based main size `v` (content box) of an item with a preferred aspect ratio, held to the item's min and max cross
   sizes carried through the ratio (CSS Sizing 4, 5.4; 4.5 for the content size suggestion). */
static GLAY_Unit content_held(const FlexItem * it, GLAY_Unit v, bool * clamped) {
  if (it->has_cmain_hi) {
    v = glay_unit_min_of(v, glay_unit_max_of(glay_unit_sub(it->cmain_hi, it->pb_main, clamped), glay_unit_zero()));
  }
  return glay_unit_max_of(v, glay_unit_max_of(glay_unit_sub(it->cmain_lo, it->pb_main, clamped), glay_unit_zero()));
}

/* The flex base size, the used min and max, and the hypothetical main size (9.2; 4.5 for the automatic minimum).
   `content` is what the item's content makes of its main size, border box, where it was asked. */
static GLAY_Result item_base(const GLAY_Flex * f, const FlexItem * measured, const ItemSizes * s, FlexItem * it, bool column, bool * clamped,
    GLAY_Error * error) {
  GLAY_Result r;
  GLAY_Unit min_content = glay_unit_zero(), max_content = glay_unit_zero(), min = glay_unit_zero(), own_content;
  if (column && measured->blk_measured) {
    min_content = max_content = glay_unit_max_of(glay_unit_sub(measured->blk_content, it->pb_main, clamped), glay_unit_zero());
  }
  else if (!column && measured->inl_measured) {
    min_content = glay_unit_max_of(glay_unit_sub(measured->inl_min, it->pb_main, clamped), glay_unit_zero());
    max_content = glay_unit_max_of(glay_unit_sub(measured->inl_max, it->pb_main, clamped), glay_unit_zero());
  }
  own_content = min_content;
  /* 9.2 B: a content basis and a definite cross size of an item with a preferred aspect ratio: the size the ratio gives. */
  if (it->ratio_main_valid && !s->has_pref) {
    /* An automatic main size with a preferred aspect ratio and a definite cross size: its min-content and max-content sizes
       are that size through the ratio (CSS Sizing 4, 5.1), not those of its content alone. */
    min_content = max_content = glay_unit_max_of(glay_unit_sub(it->ratio_main_bb, it->pb_main, clamped), glay_unit_zero());
  }
  it->base = s->has_basis ? s->basis
             : it->ratio_main_valid ? glay_unit_max_of(glay_unit_sub(it->ratio_main_bb, it->pb_main, clamped), glay_unit_zero())
                                    : it->replaced ? max_content : content_held(it, max_content, clamped);
  if (column && !s->has_basis && !s->fit && !it->ratio_main_valid && ratio_from_cross(f, it)) {
    it->base = glay_unit_max_of(glay_unit_sub(ratio_main(f, it, it->cross, clamped), it->pb_main, clamped), glay_unit_zero());
  }
  if (!s->has_basis && !it->ratio_main_valid && s->fit) {
    it->base = glay_unit_max_of(min_content, glay_unit_min_of(max_content, s->fit_room));
    it->base = it->replaced ? it->base : content_held(it, it->base, clamped);
  }
  if (!s->has_basis && s->calc_pref && !it->ratio_main_valid &&
      (r = calc_of(s, &s->calc_pref_sv, it->base, it->pb_main, &it->base, clamped, error)) != GLAY_OK) {
    return r;
  }
  it->has_max = s->has_max;
  it->max = s->max;
  if (s->has_min) {
    min = s->min;
  }
  else if (s->auto_min) {
    /* 4.5, the content-based minimum size: the content size suggestion (the min-content size, held to the min and max cross
       sizes through the ratio), with the transferred size suggestion (a ratio and a definite preferred cross size): the smaller
       of the two for a replaced element, the larger for the rest; capped by the specified size suggestion (a definite
       preferred main size) and by a definite max main size. */
    /* The min-content size of an automatic main size through the ratio is that size, and for an item that is not replaced no less
       than its content's (CSS Sizing 4, 5.3). */
    GLAY_Unit content = it->replaced ? min_content : glay_unit_max_of(min_content, own_content);
    if (it->replaced && it->ratio_main_valid && s->has_pref) {
      /* The suggestion is the min-content size, which a specified main size does not give: with a ratio and a definite cross size
         (its own or a stretch's, 9.8) that size is the cross size through the ratio, as it is for an automatic main size above. Only a
         replaced item's: the web-platform-tests' flex-minimum-width-flex-items-013 and flexbox-min-width-auto-002a to c. */
      content = glay_unit_max_of(glay_unit_sub(it->ratio_main_bb, it->pb_main, clamped), glay_unit_zero());
    }
    content = content_held(it, content, clamped);
    min = content;
    if (s->has_cross_pref && it->ratio_main_valid) {
      GLAY_Unit transferred = glay_unit_max_of(glay_unit_sub(it->ratio_main_bb, it->pb_main, clamped), glay_unit_zero());
      min = it->replaced ? glay_unit_min_of(content, transferred) : glay_unit_max_of(content, transferred);
    }
    if (s->has_pref) {
      min = glay_unit_min_of(min, s->pref);
    }
    if (s->has_max) {
      min = glay_unit_min_of(min, s->max);
    }
    if (s->calc_min && (r = calc_of(s, &s->calc_min_sv, min, it->pb_main, &min, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if (it->table) {
    min = glay_unit_max_of(min, own_content);
  }
  it->min = min;
  it->hyp = it->base;
  if (it->has_max) {
    it->hyp = glay_unit_min_of(it->hyp, it->max);
  }
  it->hyp = glay_unit_max_of(it->hyp, it->min);
  return GLAY_OK;
}

/* magnitude * factor / total, factor <= total: the quotient is at most magnitude. Halves round up when `nearest`,
   else it is truncated (design.md §14: exact, with a named rounding). */
static uint64_t share(uint64_t magnitude, GLAY_Wide factor, GLAY_Wide total, bool nearest) {
  /* factor and total are below 2^95 (2^26 items of factors below 2^62), magnitude below 2^31. */
  GLAY_Wide product = glay__wide_mul(magnitude, factor.lo);
  product.hi += magnitude * factor.hi;
  if (nearest) {
    GLAY_Wide half = {total.hi >> 1, (total.lo >> 1) | (total.hi << 63)};
    product = glay__wide_add(product, half);
  }
  return glay__wide_div(product, total);
}

/* An item's factor in the shares: flex-grow, or the scaled flex shrink factor (flex-shrink times the base size). */
static GLAY_Wide item_factor(const FlexItem * it, bool growing) {
  GLAY_Wide w = {0, growing ? it->grow : it->shrink * (uint64_t)glay_unit_to_raw(it->base)};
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
    GLAY_Wide total = {0, 0};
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
      total = glay__wide_add(total, item_factor(it, growing));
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
      GLAY_Wide mine;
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
        total = glay__wide_sub(total, mine);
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


/* floor(a / 2) of an integer that may be negative, or its ceiling where `up` (the position that is floored is the one measured
   from the other edge: in a reversed axis the exact offset from the main-start edge is rounded up). */
static int64_t half_floor(int64_t a, bool up) {
  int64_t r = a >= 0 ? a / 2 : -((-a + 1) / 2);
  return up && (a & 1) ? r + 1 : r;
}

/* Share the free space out to the main-axis `auto` margins (9.5), or else to `justify-content` (CSS Box Alignment 3, 4 and 5),
   and find where each item's margin box begins, from the main-start edge. */
static void place_main(GLAY_Flex * f, const FlexLine * ln, bool * clamped) {
  GLAY_Unit used = ln->gaps, free;
  int64_t autos = 0, k = 0, space, lead = 0, n = 0, d = 0;
  GLAY_AlignKind dist = f->jdist;
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    const FlexItem * it = &f->items[i];
    if (is_out(f, it)) {
      continue;
    }
    used = glay_unit_add(used, glay_unit_add(it->target, it->pb_main, clamped), clamped);
    used = glay_unit_add(used, main_margins(f, it, clamped), clamped);
    autos += (it->m_auto[f->ms] ? 1 : 0) + (it->m_auto[f->me] ? 1 : 0);
    n++;
  }
  free = glay_unit_sub(f->inner, used, clamped);
  space = glay_unit_to_raw(free);
  if (space <= 0) {
    autos = 0; /* overflowing boxes ignore their auto margins */
  }
  if (!autos) {
    /* `justify-content`: the auto margins took the free space, if there was any and they were there to take it. A
       distributing value that has nothing to distribute falls back (8.4): `space-between` to flex-start, the other two to a
       safe center; `safe` puts what overflows at the logical start edge, which is the main-end edge of a reversed one. */
    GLAY_AlignWhere where = f->jwhere;
    bool safe = f->jsafe;
    if (dist != GLAY_AK_NORMAL && space < 0) {
      where = dist == GLAY_AK_BETWEEN ? GLAY_AT_START : GLAY_AT_CENTER;
      safe = dist != GLAY_AK_BETWEEN;
      dist = GLAY_AK_NORMAL;
    }
    if (safe && space < 0) {
      lead = f->reverse ? space : 0;
    }
    else if (where == GLAY_AT_END) {
      lead = space;
    }
    else if (where == GLAY_AT_CENTER) {
      lead = half_floor(space, f->reverse);
    }
    if (dist != GLAY_AK_NORMAL) {
      lead = 0;
    }
  }
  else {
    dist = GLAY_AK_NORMAL;
  }
  used = glay_unit_from_raw(lead, clamped);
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
    if (is_out(f, it)) {
      it->pos = used;
      continue;
    }
    /* The exact position of a distributed item, floored: the free space shared out before it. */
    it->pos = glay_unit_add(used, glay_unit_from_raw(dist != GLAY_AK_NORMAL ? glay__align_distribute(dist, space, n, d, f->reverse) : 0, clamped), clamped);
    d++;
    used = glay_unit_add(used, glay_unit_add(it->target, it->pb_main, clamped), clamped);
    used = glay_unit_add(used, main_margins(f, it, clamped), clamped);
    used = glay_unit_add(used, f->main_gap, clamped);
  }
}

/* The distances from item `it`'s baseline (its first, or its last) to the edges of its margin box in the cross axis: `*ds` to the
   cross-start edge and `*de` to the cross-end edge (flex terms: the logical end edge is the cross-start one in a wrap-reverse
   container). A baseline is measured from the logical block-start edge of the border box. */
static void base_dists(const GLAY_Flex * f, const FlexItem * it, bool last, GLAY_Unit * ds, GLAY_Unit * de, bool * clamped) {
  GLAY_Unit outer = glay_unit_add(it->cross, glay_unit_add(it->m[f->cl], it->m[f->cl + 1], clamped), clamped);
  GLAY_Unit own = last ? it->blast : it->bfirst;
  /* A baseline is measured from the item's own block-start edge: where that is the container's cross-end edge (a parallel box
     of the opposite block direction), from the cross-start edge it is the border box's size less that. */
  GLAY_Unit from_start = glay_unit_add(it->m[f->cl], it->flipped ? glay_unit_sub(it->cross, own, clamped) : own, clamped);
  GLAY_Unit from_end = glay_unit_sub(outer, from_start, clamped);
  *ds = f->wrap_reverse ? from_end : from_start;
  *de = f->wrap_reverse ? from_start : from_end;
}

/* The baseline groups of one line: the largest distance from a baseline to the cross-start edge and to the cross-end edge, in
   its first-baseline group and in its last-baseline group (a group with no item has none). Items that are out of the round are
   left out. */
typedef struct BaseGroups {
  bool has[2];
  GLAY_Unit ds[2], de[2];
} BaseGroups;

/* The baseline-sharing group an item is in (CSS Align 3, 9.2): boxes of one block flow direction and one baseline preference,
   or of opposite directions and opposite preferences, share a group. Group 0 is the first-baseline items of the container's
   direction and the last-baseline items of the opposite one, flush with the cross-start edge; group 1, the others, with the
   cross-end edge. */
static int group_of(const FlexItem * it) {
  return (it->cbase == 2) != it->flipped;
}

static BaseGroups line_groups(const GLAY_Flex * f, const FlexLine * ln, bool * clamped) {
  BaseGroups g;
  memset(&g, 0, sizeof g);
  for (size_t i = ln->first; i < ln->first + ln->count; i++) {
    const FlexItem * it = &f->items[i];
    GLAY_Unit ds, de;
    int k;
    if (!it->cbase || is_out(f, it)) {
      continue;
    }
    k = group_of(it);
    base_dists(f, it, it->cbase == 2, &ds, &de, clamped);
    g.ds[k] = g.has[k] ? glay_unit_max_of(g.ds[k], ds) : ds;
    g.de[k] = g.has[k] ? glay_unit_max_of(g.de[k], de) : de;
    g.has[k] = true;
  }
  return g;
}

/* Share each item's free cross space out to its `auto` cross margins (9.6, step 13), then place the items in their lines per
   `align-self` (9.4, step 12): a baseline group is flush with the cross-start edge of the line (first) or its cross-end edge
   (last), and any other item is where its value puts it, `safe` falling back to the logical start edge. */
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
  for (size_t l = 0; l < f->line_count; l++) {
    const FlexLine * ln = &f->lines[l];
    BaseGroups g = line_groups(f, ln, clamped);
    for (size_t i = ln->first; i < ln->first + ln->count; i++) {
      FlexItem * it = &f->items[i];
      GLAY_Unit outer = glay_unit_add(it->cross, glay_unit_add(it->m[f->cl], it->m[f->cl + 1], clamped), clamped), free, coff;
      int64_t space;
      if (is_out(f, it)) {
        continue;
      }
      free = glay_unit_sub(ln->cross, outer, clamped);
      space = glay_unit_to_raw(free);
      coff = glay_unit_zero();
      if (it->cbase) {
        GLAY_Unit ds, de;
        int k = group_of(it);
        base_dists(f, it, it->cbase == 2, &ds, &de, clamped);
        coff = !k ? glay_unit_sub(g.ds[k], ds, clamped)
                                : glay_unit_sub(glay_unit_sub(ln->cross, glay_unit_sub(g.de[k], de, clamped), clamped), outer, clamped);
      }
      else if (it->m_auto[f->cs] || it->m_auto[f->ce]) {
        coff = glay_unit_zero();
      }
      else if (it->csafe && space < 0) {
        /* `safe`: what overflows lies at the start edge of the line, the logical one. */
        it->within = glay_unit_zero();
        continue;
      }
      else if (it->calign == GLAY_AT_END) {
        coff = free;
      }
      else if (it->calign == GLAY_AT_CENTER) {
        coff = glay_unit_from_raw(half_floor(space, f->wrap_reverse), clamped);
      }
      it->within = f->wrap_reverse ? glay_unit_sub(glay_unit_sub(ln->cross, coff, clamped), outer, clamped) : coff;
    }
  }
}

/* A gap (CSS Box Alignment 3, 8): `normal` is zero in a flex container; a percentage is of the content box in that axis, and
   zero where that is indefinite. */
GLAY_Result glay__flex_gap(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id, const GLAY_Unit * basis,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, id));
  GLAY_LengthKind kind;
  GLAY_Result r;
  *out = glay_unit_zero();
  if (!v || glay__is_keyword(v, "normal")) {
    return GLAY_OK;
  }
  if ((r = glay_length_resolve(v, basis, glay__used_zoom(style), out, &kind, clamped, error)) != GLAY_OK) {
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

/* The main size of an item as balancing counts it: its outer hypothetical main size, not below zero. */
static int64_t balance_size(const GLAY_Flex * f, const FlexItem * it, bool * clamped) {
  GLAY_Unit v = glay_unit_add(glay_unit_add(it->hyp, it->pb_main, clamped), main_margins(f, it, clamped), clamped);
  return glay_unit_to_raw(glay_unit_max_of(v, glay_unit_zero()));
}

/* CSS Flexbox 2, "Balancing Flex Items": as many lines as filling each in turn made (and at least `flex-line-count`, but no
   more than there are items), the items divided among them to make the lines as even as can be. The collapsed items of the
   second round are no items here; they go with the line of the item before them. A forced break is kept, and an avoided one
   is made only where the lines cannot be had without it. */
static GLAY_Result balance_lines(GLAY_Flex * f, const GLAY_FlexInput * in, const GLAY_Allocator * a, const GLAY_Unit * avail,
    GLAY_Error * error) {
  bool * clamped = in->clamped;
  int64_t * size = NULL;
  uint8_t * brk = NULL;
  size_t * at = NULL, * starts = NULL;
  size_t n = 0, lines;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; i < f->count; i++) {
    n += !is_out(f, &f->items[i]);
  }
  lines = f->line_count;
  if (f->min_lines > lines) {
    lines = f->min_lines < n ? (size_t)f->min_lines : n;
  }
  if (lines <= 1 || lines > n) {
    return GLAY_OK; /* one line, or lines of collapsed items alone: what filling made stands */
  }
  size = (int64_t *)a->calloc_fn(a->ctx, n, sizeof *size);
  brk = (uint8_t *)a->calloc_fn(a->ctx, n, sizeof *brk);
  at = (size_t *)a->calloc_fn(a->ctx, n, sizeof *at);
  starts = (size_t *)a->calloc_fn(a->ctx, lines, sizeof *starts);
  if (size && brk && at && starts) {
    size_t k = 0;
    for (size_t i = 0; i < f->count; i++) {
      const FlexItem * it = &f->items[i];
      if (is_out(f, it)) {
        continue;
      }
      if (k) {
        const FlexItem * prev = &f->items[at[k - 1]];
        brk[k] = prev->wafter == 2 || it->wbefore == 2 ? GLAY_BREAK_FORCE
                 : prev->wafter == 1 || it->wbefore == 1 ? GLAY_BREAK_AVOID
                                                        : GLAY_BREAK_MAY;
      }
      size[k] = balance_size(f, it, clamped);
      at[k++] = i;
    }
  }
  if (!size || !brk || !at || !starts ||
      !glay__balance(a, n, size, brk, glay_unit_to_raw(f->main_gap), avail ? glay_unit_to_raw(*avail) : -1, lines, starts)) {
    r = flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  else {
    f->line_count = lines;
    for (size_t l = 0; l < lines; l++) {
      FlexLine * ln = &f->lines[l];
      size_t first = l ? at[starts[l]] : 0, end = l + 1 < lines ? at[starts[l + 1]] : f->count;
      memset(ln, 0, sizeof *ln);
      ln->first = first;
      ln->count = end - first;
      for (size_t i = first; i < end; i++) {
        const FlexItem * it = &f->items[i];
        if (is_out(f, it)) {
          continue;
        }
        if (ln->live++) {
          ln->gaps = glay_unit_add(ln->gaps, f->main_gap, clamped);
          ln->outer = glay_unit_add(ln->outer, f->main_gap, clamped);
        }
        ln->outer = glay_unit_add(ln->outer,
            glay_unit_add(glay_unit_add(it->hyp, it->pb_main, clamped), main_margins(f, it, clamped), clamped), clamped);
      }
    }
  }
  a->free_fn(a->ctx, size);
  a->free_fn(a->ctx, brk);
  a->free_fn(a->ctx, at);
  a->free_fn(a->ctx, starts);
  return r;
}

/* 9.3: collect the items into lines. A single-line container has one line; else a line takes items while their outer
   hypothetical main sizes and the gaps between them fit the container's inner main size, and at least one item. */
static GLAY_Result collect_lines(GLAY_Flex * f, const GLAY_FlexInput * in, const GLAY_Allocator * a, GLAY_Error * error) {
  bool has_avail = false;
  GLAY_Unit avail = glay_unit_zero();
  bool * clamped = in->clamped;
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
    /* A balancing container counts its lines with each item's size floored at zero (CSS Flexbox 2, 9.3). */
    outer = f->balance ? glay_unit_max_of(outer, glay_unit_zero()) : outer;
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
              GLAY_Unit size = glay_unit_add(glay_unit_add(q->hyp, q->pb_main, clamped), main_margins(f, q, clamped), clamped);
              ln->outer = glay_unit_add(ln->outer, f->balance ? glay_unit_max_of(size, glay_unit_zero()) : size, clamped);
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
  if (f->balance) {
    GLAY_Result r = balance_lines(f, in, a, has_avail ? &avail : NULL, error);
    if (r != GLAY_OK) {
      return r;
    }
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
  bool last = false, baseline = false;
  *safe = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "safe")) {
      *safe = true;
    }
    else if (glay__is_keyword(k, "last")) {
      last = true;
    }
    else if (glay__is_keyword(k, "last baseline")) {
      baseline = last = true;
    }
    else if (glay__is_keyword(k, "baseline") || glay__is_keyword(k, "first")) {
      baseline = true;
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
  if (baseline) {
    /* The lines are not in a shared alignment context, so the fallback alignment is used (CSS Box Alignment 3, 6.1): `safe
       end`, the container's own edge, for the last baseline. For the first the text has `safe start`, and both pinned
       browsers have `flex-start`, which is another edge under `wrap-reverse` and is not safe; it is that here. */
    *safe = last;
    out = last && !f->wrap_reverse ? AC_FEND : AC_FSTART;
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
    if (safe) {
      /* `safe` falls back to `start` (CSS Box Alignment 3, 4.4), the container's own start edge, which wrap-reverse makes
         the far one (both pinned browsers do so): also for `flex-start`, which is that far edge's opposite there. */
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

/* The container's axes: which of an item's four logical margins lie at its main and cross edges. */
uint64_t glay__flex_line_count(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id property) {
  const GMARK_CSS_Value * v = style ? glay__value_single(gmark_css_computed_root(style, property)) : NULL;
  if (v && (v->kind == GMARK_CSS_VAL_INTEGER || v->kind == GMARK_CSS_VAL_NUMBER) && v->number > 1) {
    /* More lines than a container may have items change nothing but the space, which is nothing by then. */
    return v->number < (double)((uint64_t)1 << 26) ? (uint64_t)v->number : (uint64_t)1 << 26;
  }
  return 1;
}

uint64_t glay__flex_balanced_minimum(const GMARK_CSS_Computed_Style * style, const GLAY_FlowProps * props) {
  const GMARK_CSS_Value * w = style ? glay__value_single(gmark_css_computed_root(style, props->flex_wrap)) : NULL;
  size_t words = w && w->kind == GMARK_CSS_VAL_LIST ? w->child_count : (w ? 1 : 0);
  for (size_t i = 0; i < words; i++) {
    if (glay__is_keyword(w->kind == GMARK_CSS_VAL_LIST ? &w->children[i] : w, "balance")) {
      return glay__flex_line_count(style, props->flex_line_count);
    }
  }
  return 1;
}

static void flex_axes(GLAY_Flex * f, const GLAY_FlexInput * in) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  const bool legacy = glay__legacy_box(in->props, style);
  f->flow = in->flow;
  glay__flex_direction(in->props, style, &f->column, &f->reverse);
  /* The main axis is the inline axis of a row and the block axis of a column; the cross-start edge is the logical one. */
  f->ms = f->column ? 2 : 0;
  f->me = f->ms + 1;
  if (f->reverse) {
    f->ms = f->me;
    f->me = f->ms - 1;
  }
  {
    /* A legacy box has one line: `flex-wrap` has no effect on it. */
    const GMARK_CSS_Value * w = style && !legacy ? glay__value_single(gmark_css_computed_root(style, in->props->flex_wrap)) : NULL;
    size_t words = w && w->kind == GMARK_CSS_VAL_LIST ? w->child_count : (w ? 1 : 0);
    f->wrap_reverse = f->wrap = f->balance = false;
    for (size_t i = 0; i < words; i++) {
      const GMARK_CSS_Value * k = w->kind == GMARK_CSS_VAL_LIST ? &w->children[i] : w;
      f->wrap_reverse = f->wrap_reverse || glay__is_keyword(k, "wrap-reverse");
      f->balance = f->balance || glay__is_keyword(k, "balance");
      f->wrap = f->wrap || glay__is_keyword(k, "wrap");
    }
    f->wrap = f->wrap || f->wrap_reverse || f->balance; /* `balance` alone is multi-line, as `wrap balance` */
  }
  f->min_lines = f->wrap ? glay__flex_line_count(style, in->props->flex_line_count) : 1;
  f->cl = f->column ? 0 : 2;
  f->cs = f->cl;
  f->ce = f->cs + 1;
  if (f->wrap_reverse) {
    /* The cross-start edge is the logical end one (5.2). */
    f->cs = f->ce;
    f->ce = f->cl;
  }
}

/* `justify-content`, resolved to the main axis in flex terms: where it puts the items (`jwhere`, `jsafe`) and how it spaces
   them (`jdist`). */
static void flex_justify(GLAY_Flex * f, const GLAY_FlexInput * in) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  if (glay__legacy_box(in->props, style)) {
    /* `-webkit-box-pack`, in flex terms: `start` and `end` follow the direction; `justify` is `space-between`. */
    const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, in->props->box_pack));
    f->jwhere = v && glay__is_keyword(v, "end")      ? GLAY_AT_END
                : v && glay__is_keyword(v, "center") ? GLAY_AT_CENTER
                                                     : GLAY_AT_START;
    f->jdist = v && glay__is_keyword(v, "justify") ? GLAY_AK_BETWEEN : GLAY_AK_NORMAL;
    f->jsafe = false;
    return;
  }
  GLAY_FlexAlign ja = glay__align_read(style ? glay__value_single(gmark_css_computed_root(style, in->props->justify_content)) : NULL);
  GLAY_AlignAxis ax = {f->reverse, 0, false};
  if (!f->column) {
    ax.left = in->flow.direction == GMARK_CSS_DIRECTION_RTL ? -1 : 1; /* the line-left side */
  }
  else if (gmark_css_flow_axis(&in->flow, false) == GMARK_CSS_AXIS_HORIZONTAL) {
    ax.left = glay__flow_start_side(&in->flow, true) == 0 ? 1 : -1; /* the physical left side */
  }
  f->jwhere = glay__align_where(&ja, &ax, &f->jsafe);
  f->jdist = ja.kind == GLAY_AK_BETWEEN || ja.kind == GLAY_AK_AROUND || ja.kind == GLAY_AK_EVENLY ? ja.kind : GLAY_AK_NORMAL;
}

void glay__flex_static_align(const GLAY_FlexInput * in, const GLAY_Box * child, int * main, int * cross, bool * column, bool * safe) {
  GLAY_Flex f;
  FlexItem it;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(child);
  const GMARK_CSS_Computed_Style * parent = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  GLAY_AlignWhere where;
  memset(&f, 0, sizeof f);
  memset(&it, 0, sizeof it);
  flex_axes(&f, in);
  flex_justify(&f, in);
  it.box = child;
  item_cross_align(&f, in, &it, style, parent);
  if (it.cbase) {
    /* An absolutely positioned box is in no baseline-sharing group: the container's `start` or `end` (not the box's own, which
       CSS Box Alignment 3's `self-start` and `self-end` are), as both pinned browsers have it (alignment(), absolute.c). */
    const GLAY_FlexAlign fallback = {it.cbase == 1 ? GLAY_AK_START : GLAY_AK_END, GLAY_ALIGN_DEFAULT};
    const GLAY_AlignAxis axis = {f.wrap_reverse, 0, false};
    it.calign = glay__align_where(&fallback, &axis, &it.csafe);
  }
  /* A sole item: `space-between` is flex-start, the other distributions a safe center (8.2). */
  where = f.jwhere;
  /* `justify-content` is taken unsafe here, the distributions' safe fallback included (both pinned browsers). */
  *safe = it.csafe;
  if (f.jdist != GLAY_AK_NORMAL) {
    where = f.jdist == GLAY_AK_BETWEEN ? GLAY_AT_START : GLAY_AT_CENTER;
  }
  *column = f.column;
  *main = where == GLAY_AT_CENTER ? 0 : (where == GLAY_AT_END) != f.reverse ? 1 : -1;
  *cross = it.calign == GLAY_AT_CENTER ? 0 : (it.calign == GLAY_AT_END) != f.wrap_reverse ? 1 : -1;
}

static GLAY_Result flex_start(GLAY_Flex ** state, GLAY_ModeStep * step, const GLAY_FlexInput * in, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * b;
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(in->box);
  size_t n = 0;
  GLAY_Flex * f = (GLAY_Flex *)a->calloc_fn(a->ctx, 1, sizeof *f);
  if (!f) {
    return flex_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
  }
  *state = f;
  flex_axes(f, in);
  flex_justify(f, in);
  {
    GLAY_Unit inl = glay_unit_zero(), blk = glay_unit_zero();
    GLAY_Result r;
    /* A percentage gap in the block axis resolves against the box's own block size when that is definite to its content, which is
       the percentage basis (a size its flex container imposes without making it definite is not a basis, CSS Flexbox 1, 9.8). */
    const GLAY_Unit * block_basis = in->percent_block->kind == GLAY_SIZE_DEFINITE ? &in->percent_block->value : NULL;
    /* In the trial run for the container's own max-content cross size one of that size is cyclic, and zero (both pinned browsers). */
    const GLAY_Unit inline_basis = in->sizes_only ? glay_unit_zero() : in->content_inline;
    if (style && ((r = glay__flex_gap(style, in->props->column_gap, &inline_basis, &inl, in->clamped, error)) != GLAY_OK ||
                     (r = glay__flex_gap(style, in->props->row_gap, block_basis, &blk, in->clamped, error)) != GLAY_OK)) {
      return r;
    }
    f->main_gap = f->column ? blk : inl;
    f->cross_gap = f->column ? inl : blk;
  }
  for (b = next_item(in, glay_box_first_child(in->box)); b; b = next_item(in, glay_box_next_sibling(b))) {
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
  for (b = next_item(in, glay_box_first_child(in->box)); b; b = next_item(in, glay_box_next_sibling(b))) {
    FlexItem * it = &f->items[n];
    it->box = b;
    it->doc = n++;
    /* `order`: an anonymous item's style is its container's, whose `order` is not its own (it is 0). A legacy box orders
       by `-webkit-box-ordinal-group`, whose initial value, an anonymous item's too, is 1. */
    const bool legacy = glay__legacy_box(in->props, style);
    it->order = legacy ? 1 : 0;
    if (!glay_box_anonymous(b)) {
      const GMARK_CSS_Value * o = glay__value_single(gmark_css_computed_root(
          (const GMARK_CSS_Computed_Style *)glay_box_style(b), legacy ? in->props->box_ordinal_group : in->props->order));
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

/* 9.4, step 7: the used cross size of a column item with a preferred aspect ratio whose cross size is `auto` and which does
   not stretch to a single line is its used main size `main` (border box) carried through the ratio, held to its min and max cross sizes. */
static GLAY_Result item_cross_from_main(const GLAY_FlexInput * in, FlexItem * it, GLAY_Unit main, GLAY_Error * error) {
  bool * clamped = in->clamped;
  GLAY_Unit v = glay_unit_zero();
  bool has = false;
  GLAY_Result r;
  if (!it->cross_from_main) {
    return GLAY_OK;
  }
  if (in->sizes_only) {
    /* The container's intrinsic cross size is of its items' contributions (9.9.2): what the ratio makes of a specified main
       size, and not of the size the item is flexed to. */
    if (!it->main_pref_def) {
      return GLAY_OK;
    }
    main = it->main_pref_bb;
  }
  if (!it->replaced) {
    has = it->has_ratio;
    if (has) {
      int32_t num = it->ratio.w, den = it->ratio.h; /* column: width from height */
      v = it->ratio_border ? glay_unit_max_of(glay_unit_mul_div(main, num, den, GLAY_ROUND_ZERO, clamped), it->pb_cross)
                           : glay_unit_add(glay_unit_mul_div(glay_unit_max_of(glay_unit_sub(main, it->pb_main, clamped), glay_unit_zero()),
                                               num, den, GLAY_ROUND_ZERO, clamped), it->pb_cross, clamped);
    }
  }
  else {
    GLAY_Size pi = {in->inline_indefinite ? GLAY_SIZE_INDEFINITE : GLAY_SIZE_DEFINITE, in->content_inline};
    if ((r = glay__replaced_through_ratio(in->props, it->box, &in->flow, &pi, in->percent_block, false, true, main, &has, &v,
             clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if (!has) {
    return GLAY_OK;
  }
  if (it->has_cmax) {
    v = glay_unit_min_of(v, it->cmax);
  }
  it->cross = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
  it->cross_fit = false; /* and does not change with its line's (9.4, step 11) */
  return GLAY_OK;
}

/* Whether the container's block size is definite to its items' percentages (9.8, 1). */
static bool container_definite(const GLAY_FlexInput * in) {
  return in->content_block->kind == GLAY_SIZE_DEFINITE && in->percent_block->kind == GLAY_SIZE_DEFINITE;
}

/* The block size a row item that will be stretched has already while its contributions are measured: in a single line of
   definite height, that height less its margins, held to its min and max, definite for its content's percentages (CSS
   Flexbox 1, 9.8). False where it is not such an item (read by item_read()). */
static bool measured_stretch(const GLAY_Flex * f, const GLAY_FlexInput * in, const FlexItem * it, GLAY_Unit * out) {
  GLAY_Unit v;
  if (iblk(f, it) || it->ortho || !it->stretch || f->wrap || !container_definite(in)) {
    return false;
  }
  v = glay_unit_sub(glay_unit_sub(in->content_block->value, it->m[f->cs], in->clamped), it->m[f->ce], in->clamped);
  if (it->has_cmax) {
    v = glay_unit_min_of(v, it->cmax);
  }
  *out = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
  return true;
}

/* Ask for item `it`'s layout at the border-box inline size `inline_size`, its block size imposed when `block` is not
   NULL (and then made definite to its content unless `mode` says otherwise), or as its content makes it (CONTENT). */
static void item_layout(GLAY_Flex * f, GLAY_ModeStep * step, const GLAY_FlexInput * in, const FlexItem * it,
    GLAY_Unit inline_size, const GLAY_Unit * block, GLAY_FlexBlock mode) {
  glay__child_space(&in->flow, in->content_inline, in->percent_block, in->content_block, inline_size,
      glay_step_space(step)->environment, in->scrollport, &f->space);
  if (it->ortho) {
    /* The space is in the container's flow: an orthogonal item's own inline size is its block-axis one, and the block size
       it is given lies in the container's inline axis (block.c, glay__block_begin()). */
    f->space.fixed_block = f->space.fixed_inline;
    f->space.fixed_inline.kind = block ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
    f->space.fixed_inline.value = block ? *block : glay_unit_zero();
  }
  else if (block) {
    f->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    f->space.fixed_block.value = *block;
  }
  if (in->sizes_only) {
    f->space.percent_inline.value = glay_unit_zero(); /* cyclic, as at the measure below */
  }
  /* (A row's keeps the main size it was flexed to, whatever columns collapse: both browsers.) */
  f->space.table_captions = !it->table ? glay_unit_zero() : f->column || iblk(f, it) ? it->captions_need : inline_size;
  f->space.flex_block = (uint8_t)mode;
  f->space.content_inline = iblk(f, it) && !it->stretch; /* a cross size, which its content gives */
  f->asked = mode == GLAY_FLEX_BLOCK_CONTENT ? ASK_CONTENT_LAYOUT : ASK_LAYOUT;
  f->space.wrap = in->wrapped ? glay__wrap_told(in->wrapped->told, it->box) : NULL;
  glay_step_layout(step, it->box, &f->space);
}

/* An item's own baselines, from its border box's block-start edge (`has_*` false where it has none): clamped into the border box
   where it is a scroll container, which also has a last baseline, at its block-end margin edge (CSS Align 3, 9.1: "if the
   position of a scroll container's first/last baseline is outside its border edge, that baseline's position is clamped to the
   border edge", and the legacy last baseline of a block-axis scroll container). */
static GLAY_Baselines item_own_baselines(const GLAY_Flex * f, const FlexItem * it) {
  const GLAY_Fragment * fr = glay_layout_result_fragment(it->result);
  GLAY_Baselines b = glay_fragment_baselines(fr);
  if (it->ortho) {
    /* An orthogonal item's baselines lie along the container's inline axis: it has none in the container's block axis, and
       one is synthesized from its border box (CSS Align 3, 9.1). */
    memset(&b, 0, sizeof b);
    return b;
  }
  if (it->scroll_block) {
    GLAY_Unit size = glay_fragment_size_in(fr, &f->flow).block_size;
    if (b.has_first) {
      b.first = glay_unit_min_of(glay_unit_max_of(b.first, glay_unit_zero()), size);
    }
    if (b.has_last) {
      b.last = glay_unit_min_of(glay_unit_max_of(b.last, glay_unit_zero()), size);
    }
  }
  return b;
}

/* The baselines of a row item that is laid out: its own, or where it has none one synthesized from the border box (CSS Align 3,
   9.1). */
static void item_baselines(const GLAY_Flex * f, const GLAY_FlexInput * in, FlexItem * it) {
  GLAY_Baselines b = item_own_baselines(f, it);
  GLAY_Unit size = glay_fragment_size_in(glay_layout_result_fragment(it->result), &in->flow).block_size;
  GLAY_Unit synth = glay__synthesized_item_baseline(&in->flow, size, in->clamped);
  it->bfirst = b.has_first ? b.first : synth;
  it->blast = b.has_last ? b.last : synth;
}

/* The item's own sizes, as measured. */
static void item_measured(FlexItem * it, const GLAY_MeasureResult * res) {
  it->inl_min = glay_measure_result_min_content(res);
  it->inl_max = glay_measure_result_max_content(res);
  if (it->table) {
    it->automatic = glay__measure_result_table_automatic(res);
    it->captions_need = glay__measure_result_table_captions(res);
    it->edges = glay__measure_result_table_edges(res);
  }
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
  it->blk_is_result = f->asked == ASK_CONTENT_LAYOUT;
  if (it->table) {
    it->captions = glay__table_captions_size(glay_layout_result_fragment(res), in->clamped);
  }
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
      bool ib;
      if ((r = item_read(f, in, it, &s, error)) != GLAY_OK) {
        return r;
      }
      ib = iblk(f, it);
      if (f->asked == ASK_INLINE_MEASURE) {
        const GLAY_MeasureResult * res = glay_step_child_measure(step);
        if (!res) {
          return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item answered a measure with no sizes", NULL);
        }
        in->absorb(in->user, glay_measure_result_deps(res));
        item_measured(it, res);
        {
          /* A replaced item with a ratio and no natural size and an automatic inline size (an `svg` root with a `viewBox`, an image of
             a ratio alone) has no content width to give: where its container's inline size is known it takes the space there is (the
             constraint equation of CSS 2 §10.3.2, whose suggestion for it is the containing block's width); both pinned browsers
             (flex-ratio-only-image-items, and the web-platform-tests' svg-root-as-flex-item pages for the `svg` root). */
          const GLAY_BoxReplaced * rep = glay__box_replaced(it->box);
          bool auto_inline = f->column ? !s.has_cross_pref : !s.has_pref;
          if (rep && auto_inline && !in->inline_indefinite && !rep->content.has_natural_width && !rep->content.has_natural_height &&
              rep->content.has_natural_ratio) {
            GLAY_Unit lo = f->column ? it->pb_cross : it->pb_main;
            it->inl_max = glay_unit_sub(f->column ? per_line(f, in, in->content_inline) : in->content_inline, f->column ? glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped) : main_margins(f, it, in->clamped),
                in->clamped);
            if (!f->column) {
              /* Its min and max cross sizes carried through the ratio hold that width (the transferred sizes of CSS Sizing 4, 5.4). */
              if (it->has_cmain_hi) {
                it->inl_max = glay_unit_min_of(it->inl_max, it->cmain_hi);
              }
              it->inl_max = glay_unit_max_of(it->inl_max, it->cmain_lo);
            }
            it->inl_max = glay_unit_max_of(it->inl_max, lo);
            /* An `svg` root's automatic width is 100%, which a min-content size does not count (a compressible replaced element); an
               image's min-content size is the same space. */
            it->inl_min = rep->svg_root ? lo : it->inl_max;
          }
        }
        it->inl_measured = true;
        *in->clamped = *in->clamped || glay_measure_result_clamped(res);
        f->asked = ASK_NONE;
        /* A keyword of the inline axis reads what was just measured. */
        if ((r = item_read(f, in, it, &s, error)) != GLAY_OK) {
          return r;
        }
      }
      else if (f->asked == ASK_CONTENT_LAYOUT) {
        if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
          return r;
        }
        it->blk_content = main_extent(f, glay_layout_result_fragment(it->result), &in->flow);
        it->blk_measured = true;
        if ((r = item_read(f, in, it, &s, error)) != GLAY_OK) {
          return r;
        }
      }
      if (((!ib && s.needs_content) || (ib && s.needs_fit)) && !it->inl_measured) {
        /* Its inline contributions: a row item's main size, a column item's fit-content cross size. */
        GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
        glay__measure_space(&in->flow, &indefinite, in->percent_block, in->content_block,
            glay_step_space(step)->environment, in->scrollport, &f->space);
        /* The item's percentage paddings are of the container's inline size, which is known. */
        f->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
        /* Not in the trial run for the container's own max-content cross size (9.9.2), whose size they would be percentages
           of: they are cyclic there, and zero (CSS Sizing 3, 5.2.1; Chromium). */
        f->space.percent_inline.value = in->sizes_only ? glay_unit_zero() : in->content_inline;
        /* A column item's inline sizes are for its cross size: its main-axis (block) sizes do not carry through its ratio into
           them (CSS Flexbox 1, 9.2 E: the flex base size is not influenced by a specified min-height). */
        f->space.flex_block = ib ? GLAY_FLEX_BLOCK_CONTENT : GLAY_FLEX_BLOCK_NONE;
        {
          GLAY_Unit stretched;
          if (measured_stretch(f, in, it, &stretched)) {
            f->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
            f->space.fixed_block.value = stretched;
          }
        }
        f->asked = ASK_INLINE_MEASURE;
        *waiting = true;
        glay_step_measure(step, it->box, &f->space);
        return GLAY_OK;
      }
      if (ib && !it->cross_known) {
        item_cross_size(f, in, &s, it);
      }
      if (ib && s.needs_content && !it->blk_measured) {
        /* Its content's block size at its cross size (9.2, E). */
        it->blk_at = it->cross;
        item_layout(f, step, in, it, it->cross, NULL, GLAY_FLEX_BLOCK_CONTENT);
        *waiting = true;
        return GLAY_OK;
      }
      if ((r = item_base(f, it, &s, it, ib, in->clamped, error)) != GLAY_OK) {
        return r;
      }
      f->next++;
    }
    for (size_t i = 0; i < f->count; i++) {
      f->any_collapsed = f->any_collapsed || f->items[i].collapsed;
    }
    f->phase = FLEX_MAIN;
  }
again:
  if (f->phase == FLEX_MAIN) {
    if ((r = collect_lines(f, in, glay_step_allocator(step), error)) != GLAY_OK) {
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
    for (size_t i = 0; i < f->count; i++) {
      f->items[i].cross_again = false;
    }
    f->phase = FLEX_LAYOUT;
    f->next = 0;
  }
  if (f->phase == FLEX_LAYOUT) {
    while (f->next < f->count) {
      FlexItem * it = &f->items[f->next];
      bool reuse = false, ib = iblk(f, it);
      if (f->asked == ASK_INLINE_MEASURE) {
        const GLAY_MeasureResult * res = glay_step_child_measure(step);
        ItemSizes fit;
        if (!res) {
          return flex_fail(error, GLAY_ERR_INTERNAL, "A flex item answered a measure with no sizes", NULL);
        }
        in->absorb(in->user, glay_measure_result_deps(res));
        item_measured(it, res);
        *in->clamped = *in->clamped || glay_measure_result_clamped(res);
        f->asked = ASK_NONE;
        memset(&fit, 0, sizeof fit);
        item_cross_size(f, in, &fit, it);
      }
      if (f->asked == ASK_NONE && ib && it->cross_fit && !it->cross_again && !it->replaced && !in->sizes_only &&
          (it->basis_definite || container_definite(in)) && glay__box_block_dependent(it->box)) {
        /* 9.4, step 7: the hypothetical cross size is found "with the used main size", which is definite here (9.8), so what a
           percentage of it makes of the content counts in the item's fit-content width. */
        GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
        it->cross_again = true;
        glay__measure_space(&in->flow, &indefinite, in->percent_block, in->content_block,
            glay_step_space(step)->environment, in->scrollport, &f->space);
        f->space.percent_inline.kind = GLAY_SIZE_DEFINITE;
        f->space.percent_inline.value = in->content_inline;
        f->space.fixed_block.kind = GLAY_SIZE_DEFINITE;
        f->space.fixed_block.value = glay_unit_add(it->target, it->pb_main, in->clamped);
        f->asked = ASK_INLINE_MEASURE;
        *waiting = true;
        glay_step_measure(step, it->box, &f->space);
        return GLAY_OK;
      }
      if (f->asked == ASK_NONE) {
        if (ib) {
          /* Laid out at its used main size, definite to its content where its container's main size or its flex basis is. */
          GLAY_Unit block = glay_unit_add(it->target, it->pb_main, in->clamped);
          if ((r = item_cross_from_main(in, it, block, error)) != GLAY_OK) {
            return r;
          }
          /* The layout of its content, at this inline size, was at this block size already: where nothing below it reads that
             size through a percentage, imposing it changes nothing, and the layout stands. This is what keeps a nest of flex
             containers linear in its depth, where each laid its items out twice. */
          reuse = it->blk_measured && it->blk_is_result && glay_unit_cmp(block, it->blk_content) == 0 &&
                  glay_unit_cmp(it->cross, it->blk_at) == 0 && !glay__box_block_dependent(it->box);
          if (!reuse) {
            item_layout(f, step, in, it, it->cross, &block,
                it->basis_definite || !f->column || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
          }
        }
        else {
          item_layout(f, step, in, it, glay_unit_add(it->target, it->pb_main, in->clamped), NULL, GLAY_FLEX_BLOCK_NONE);
        }
        if (!reuse) {
          *waiting = true;
          return GLAY_OK;
        }
      }
      if (!reuse && (r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
      if (!ib) {
        it->cross = cross_extent(f, glay_layout_result_fragment(it->result), &in->flow);
        if (it->table && !f->round) {
          /* Its limits are the grid's, and the captions come on top. */
          it->cmin = glay_unit_cmp(it->cmin, glay_unit_zero()) > 0 ? glay_unit_add(it->cmin, it->captions, in->clamped) : it->cmin;
          it->cmax = glay_unit_add(it->cmax, it->captions, in->clamped);
          it->pb_cross = glay_unit_add(it->pb_cross, it->captions, in->clamped);
          if (it->stretch) {
            it->cmin = glay_unit_max_of(it->cmin, it->cross); /* (it was laid out at an automatic height: its rows need that) */
          }
        }
        if (it->cmax_content && !it->has_cmax) {
          /* `max-height: min-content` and the like: the item's content height, which its layout at an automatic height gave. */
          it->cmax = it->cross;
          it->has_cmax = true;
        }
      }
      if (!f->column) {
        /* A row's baseline items: an orthogonal one has none along the cross axis, and one is synthesized from its border box. */
        if (it->cbase) {
          item_baselines(f, in, it);
        }
      }
      else if (it->cbase && it->ortho && glay_fragment_baselines(glay_layout_result_fragment(it->result)).has_first) {
        /* An orthogonal item of a column has its baselines along the cross axis, and takes part by them (CSS Flexbox 1, 8.3),
           measured from its own block-start edge (`flipped` says which side that is). */
        GLAY_Baselines b = glay_fragment_baselines(glay_layout_result_fragment(it->result));
        it->bfirst = b.first;
        it->blast = b.has_last ? b.last : b.first;
      }
      else if (it->cbase) {
        /* The baseline of a column's item in its cross axis, which is its inline axis, is its physical left (top) edge, for the first and
           the last baseline alike: the members of a group are aligned there and the group, as wide as the widest of them, is flush
           with the line's cross-start (first) or cross-end (last) edge (both pinned browsers, flex-baseline-column-fallback; the
           right-to-left case shows it is the physical side and not the inline start). Measured from the logical start edge. */
        int side = glay__flow_start_side(&in->flow, false);
        it->flipped = false;
        it->bfirst = it->blast = (side == 1 || side == 3) ? it->cross : glay_unit_zero();
        if ((in->flow.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || in->flow.writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
            in->flow.text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS) {
          /* A vertical container's baseline is the central one: the middle of the border box (both pinned browsers). */
          it->bfirst = it->blast = glay_unit_mul_div(it->cross, 1, 2, GLAY_ROUND_ZERO, in->clamped);
        }
      }
      f->next++;
    }
    /* 9.4, steps 8 to 15: the lines' cross sizes, the container's, and where the lines lie. */
    for (size_t l = 0; l < f->line_count; l++) {
      FlexLine * ln = &f->lines[l];
      BaseGroups g = line_groups(f, ln, in->clamped);
      ln->cross = glay_unit_zero();
      for (size_t i = ln->first; i < ln->first + ln->count; i++) {
        const FlexItem * it = &f->items[i];
        if (is_out(f, it) || it->cbase) {
          continue;
        }
        ln->cross = glay_unit_max_of(ln->cross,
            glay_unit_add(it->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped), in->clamped));
      }
      /* 9.4, step 8: the baseline items count as the most they hang above and below their baseline. */
      for (int k = 0; k < 2; k++) {
        if (g.has[k]) {
          ln->cross = glay_unit_max_of(ln->cross, glay_unit_add(g.ds[k], g.de[k], in->clamped));
        }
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
        f->lines_total = ln->cross;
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
          f->cross_extent = ln->cross;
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
        f->cross_extent = cross;
      }
      f->cross_inner = cross;
      f->lines_total = total;
      align_lines(f, in, total, cross);
    }
    if (f->any_collapsed && !f->round) {
      /* 9.4, step 10: note the cross size of each collapsed item's line as its strut, and restart with the collapsed items
         at zero main size, the lines collected again, and everything after that without them. */
      for (size_t i = 0; i < f->count; i++) {
        FlexItem * it = &f->items[i];
        /* (all four sides: a column's main-axis margins are the block-axis pair) */
        for (int k = 0; k < 4; k++) {
          if (it->m_auto[k]) {
            it->m[k] = glay_unit_zero();
          }
        }
        if (iblk(f, it)) {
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
    if (in->sizes_only) {
      f->next = f->count;
      return GLAY_OK;
    }
  }
  while (f->next < f->count) {
    FlexItem * it = &f->items[f->next];
    const FlexLine * ln = &f->lines[it->line];
    bool ib = iblk(f, it);
    if (f->asked != ASK_NONE) {
      if ((r = item_answer(f, step, in, it, error)) != GLAY_OK) {
        return r;
      }
      if (!ib) {
        it->cross = cross_extent(f, glay_layout_result_fragment(it->result), &in->flow);
      }
    }
    else if (it->cross_line && (f->wrap || !cross_definite(f, in))) {
      /* 9.4, step 11: its cross size is found again with the line's as the available space (its main size stands). */
      GLAY_Flex at = *f;
      FlexItem again = *it;
      ItemSizes s;
      GLAY_Unit main = glay_unit_add(it->target, it->pb_main, in->clamped);
      at.line_room = &ln->cross;
      if ((r = item_read(&at, in, &again, &s, error)) != GLAY_OK) {
        return r;
      }
      if (ib) {
        item_cross_size(&at, in, &s, &again);
        if (glay_unit_cmp(again.cross, it->cross) != 0) {
          it->cross = again.cross;
          item_layout(f, step, in, it, it->cross, &main,
              it->basis_definite || !f->column || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
          *waiting = true;
          return GLAY_OK;
        }
      }
      else {
        /* Its own layout reads the keywords, against the block size offered here. */
        GLAY_FlexInput line = *in;
        GLAY_Size room;
        GLAY_Unit v = glay_unit_sub(ln->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped), in->clamped);
        room.kind = GLAY_SIZE_DEFINITE;
        room.value = ln->cross;
        line.content_block = &room;
        if (again.has_cmax) {
          v = glay_unit_min_of(v, again.cmax);
        }
        v = glay_unit_max_of(glay_unit_max_of(v, again.cmin), it->pb_cross);
        item_layout(f, step, &line, it, main, it->stretch ? &v : NULL, GLAY_FLEX_BLOCK_NONE);
        *waiting = true;
        return GLAY_OK;
      }
    }
    else if (ib && it->cross_fit && !it->stretch && f->wrap) {
      /* 9.4, step 11: an item whose cross size depends on the space there is takes its line's cross size for it (its main
         size stands). */
      GLAY_Unit v = ln->cross;
      for (int k = 0; k < 2; k++) {
        int side = k ? f->ce : f->cs;
        if (!it->m_auto[side]) {
          v = glay_unit_sub(v, it->m[side], in->clamped);
        }
      }
      v = glay_unit_min_of(it->table ? it->automatic : it->inl_max, glay_unit_max_of(it->inl_min, glay_unit_max_of(v, glay_unit_zero())));
      if (it->has_cmax) {
        v = glay_unit_min_of(v, it->cmax);
      }
      v = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
      if (glay_unit_cmp(v, it->cross) != 0) {
        GLAY_Unit block = glay_unit_add(it->target, it->pb_main, in->clamped);
        it->cross = v;
        item_layout(f, step, in, it, v, &block,
            it->basis_definite || !f->column || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
        *waiting = true;
        return GLAY_OK;
      }
    }
    else if (it->stretch) {
      /* 9.4, step 11: laid out again at the stretched size, which is definite to its content (9.8). */
      GLAY_Unit v = glay_unit_sub(ln->cross, glay_unit_add(it->m[f->cs], it->m[f->ce], in->clamped), in->clamped);
      if (it->has_cmax) {
        v = glay_unit_min_of(v, it->cmax);
      }
      v = glay_unit_max_of(glay_unit_max_of(v, it->cmin), it->pb_cross);
      if (!ib) {
        if (glay_unit_cmp(v, it->cross) == 0 && !glay__box_block_dependent(it->box)) {
          /* The size it stretches to is the one it has, and nothing below it reads it through a percentage: its layout stands
             (see above). */
          f->next++;
          continue;
        }
        item_layout(f, step, in, it, glay_unit_add(it->target, it->pb_main, in->clamped), &v, GLAY_FLEX_BLOCK_NONE);
        *waiting = true;
        return GLAY_OK;
      }
      if (glay_unit_cmp(v, it->cross) != 0) {
        /* A column item whose width is the line's: its content's block size may change with it, but its own is imposed. */
        GLAY_Unit block = glay_unit_add(it->target, it->pb_main, in->clamped);
        it->cross = v;
        item_layout(f, step, in, it, v, &block,
            it->basis_definite || !f->column || container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE);
        *waiting = true;
        return GLAY_OK;
      }
    }
    f->next++;
  }
  place_cross(f, in->clamped);
  return GLAY_OK;
}

GLAY_Unit glay__flex_lines_total(const GLAY_Flex * f) {
  return f->lines_total;
}

GLAY_Unit glay__flex_cross_extent(const GLAY_Flex * f) {
  return f ? f->cross_extent : glay_unit_zero();
}

size_t glay__flex_baseline_item(const GLAY_Flex * f, bool last, bool * item_last) {
  size_t first = 0, end;
  *item_last = last;
  if (!f || !f->count) {
    return (size_t)-1;
  }
  if (f->column) {
    /* The cross-axis baseline set: the startmost (endmost) item's, of the startmost (endmost) line where the column wraps,
       which a reversed column's last (first) is. */
    const FlexLine * ln = &f->lines[last != f->wrap_reverse ? f->line_count - 1 : 0];
    return last != f->reverse ? ln->first + ln->count - 1 : ln->first;
  }
  {
    /* Reordered with the direction taken into account (css-flexbox-1, flex-baselines): the first item of a reversed row is the
       one at the main-end side, which is also where both browsers read it. */
    /* The main-axis baseline set: the startmost (endmost) line's, the last line of a wrap-reverse container for the first
       baseline (its cross-start edge is the logical end one). */
    const FlexLine * ln = &f->lines[last != f->wrap_reverse ? f->line_count - 1 : 0];
    first = ln->first;
    end = ln->first + ln->count;
    for (int pass = 0; pass < 2; pass++) {
      for (size_t k = 0; k < ln->count; k++) {
        size_t i = (last != f->reverse) ? end - 1 - k : first + k;
        const FlexItem * it = &f->items[i];
        /* Pass 0: the items that take part in baseline alignment of the wanted kind; pass 1: of the other. */
        if (pass == 0 && it->cbase == (last ? 2 : 1)) {
          *item_last = last;
          return i;
        }
        if (pass == 1 && it->cbase == (last ? 1 : 2)) {
          *item_last = !last;
          return i;
        }
      }
    }
    /* Then the startmost (endmost) item of the line, from which one is synthesized where it has none. The text takes the
       first (last) item that has one; both pinned browsers do this, and csswg-drafts 7641 resolved for it. */
    return (last != f->reverse) ? end - 1 : first;
  }
}

GLAY_Result glay__flex_measure_stretch(const GLAY_FlexInput * in, const GLAY_Box * item, GLAY_Size * block,
    GLAY_Error * error) {
  GLAY_Flex f;
  FlexItem it;
  ItemSizes s;
  GLAY_Result r;
  memset(&f, 0, sizeof f);
  memset(&it, 0, sizeof it);
  flex_axes(&f, in);
  it.box = item;
  if ((r = item_read(&f, in, &it, &s, error)) != GLAY_OK) {
    return r;
  }
  if (measured_stretch(&f, in, &it, &block->value)) {
    block->kind = GLAY_SIZE_DEFINITE;
  }
  return GLAY_OK;
}

GLAY_Result glay__flex_contribution(const GLAY_FlexInput * in, const GLAY_Box * item, const GLAY_Intrinsic * outer,
    const GLAY_Intrinsic * sizes, const GLAY_FlexTable * table, GLAY_Intrinsic * out, GLAY_Error * error) {
  GLAY_Flex f;
  FlexItem it, measured;
  ItemSizes s;
  GLAY_Unit margins, lo[2];
  GLAY_Intrinsic own;
  bool content_basis;
  GLAY_Result r;
  bool * clamped = in->clamped;
  memset(&f, 0, sizeof f);
  memset(&it, 0, sizeof it);
  memset(&measured, 0, sizeof measured);
  flex_axes(&f, in);
  it.box = item;
  if (table) {
    it.edges = table->edges;
    it.captions = table->captions;
  }
  if ((r = item_read(&f, in, &it, &s, error)) != GLAY_OK) {
    return r;
  }
  margins = glay_unit_add(it.m[0], it.m[1], clamped);
  if (!sizes) {
    /* A replaced item has no measure of its own: its contributions less its margins are its sizes. */
    own.min_content = glay_unit_sub(outer->min_content, margins, clamped);
    own.max_content = glay_unit_sub(outer->max_content, margins, clamped);
    sizes = &own;
  }
  /* A keyword of the item's inline axis reads those sizes (and its margins, read above, are needed to fit one). */
  it.inl_min = sizes->min_content;
  it.inl_max = it.automatic = sizes->max_content; /* (as a contribution the percentages of a table's columns do not count) */
  it.inl_measured = true;
  /* (an orthogonal item's content size along this container's inline axis is its block size, as a column item's is) */
  it.blk_content = sizes->max_content;
  it.blk_measured = true;
  if ((r = item_read(&f, in, &it, &s, error)) != GLAY_OK) {
    return r;
  }
  /* The item's sizes under each constraint, content box: where its content is asked for, what the measure gave. */
  measured.inl_min = sizes->min_content;
  measured.inl_max = measured.automatic = sizes->max_content;
  measured.inl_measured = true;
  measured.blk_content = sizes->max_content;
  measured.blk_measured = true;
  if ((r = item_base(&f, &measured, &s, &it, it.ortho, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* CSS Flexbox 1, 9.9.1: a contribution is capped by the flex base size where the item cannot grow, floored by it where
     it cannot shrink, and then held to the item's min and max main size. Three things the text says here neither pinned browser
     does, and layout follows them (csswg-drafts issues 14652 and 8884): a preferred size counts even where the content is larger,
     as in CSS Sizing 3; a flex base size that comes of the content (`content`, a keyword, a cyclic percentage) neither caps nor
     floors; and none does for the min-content contribution in a row that wraps. */
  lo[0] = outer->min_content;
  lo[1] = outer->max_content;
  content_basis = !s.has_basis || s.basis_kw;
  for (int i = 0; i < 2; i++) {
    const bool flexed = !content_basis && (i == 1 || !in->wraps);
    GLAY_Unit c = glay_unit_sub(glay_unit_sub(lo[i], margins, clamped), it.pb_main, clamped);
    if (it.ratio_main_valid && !s.has_pref) {
      /* An automatic main size with a preferred aspect ratio and a definite cross size is that size through the ratio. */
      c = glay_unit_max_of(glay_unit_sub(it.ratio_main_bb, it.pb_main, clamped), glay_unit_zero());
    }
    if (flexed && !it.grow) {
      c = glay_unit_min_of(c, it.base);
    }
    if (flexed && !it.shrink) {
      c = glay_unit_max_of(c, it.base);
    }
    if (it.has_max) {
      c = glay_unit_min_of(c, it.max);
    }
    c = glay_unit_max_of(c, it.min);
    lo[i] = glay_unit_add(glay_unit_add(c, it.pb_main, clamped), margins, clamped);
  }
  out->min_content = lo[0];
  out->max_content = in->wraps ? lo[1] : glay_unit_max_of(lo[1], lo[0]);
  return GLAY_OK;
}

/* ---- gaps (CSS Gap Decorations 1) ---- */

GLAY_Result glay__flex_gaps(const GLAY_Flex * f, const GLAY_Allocator * a, GLAY_Unit inline_start, GLAY_Unit block_start,
    GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_Unit main_start = f->column ? block_start : inline_start, cross_start = f->column ? inline_start : block_start;
  bool clamped = false; /* (what saturates here has saturated in the items' own places) */
  GLAY_GapLine * lines = NULL;
  GLAY_GapSpan * gaps = NULL;
  GLAY_Result r = GLAY_ERR_OOM;
  size_t n = 0;
  *out = NULL;
  if (!f->line_count || !f->count) {
    return GLAY_OK;
  }
  if (!(lines = (GLAY_GapLine *)a->calloc_fn(a->ctx, f->line_count, sizeof *lines)) ||
      !(gaps = (GLAY_GapSpan *)a->calloc_fn(a->ctx, f->count, sizeof *gaps))) {
    glay__error_set(error, r, "Out of memory recording a container's gaps", NULL);
    goto done;
  }
  for (size_t l = 0; l < f->line_count; l++) {
    const FlexLine * ln = &f->lines[l];
    const FlexItem * last = NULL;
    lines[l].cross.start = glay_unit_add(cross_start, ln->cpos, &clamped);
    lines[l].cross.end = glay_unit_add(lines[l].cross.start, ln->cross, &clamped);
    lines[l].first = n;
    lines[l].number = n;
    lines[l].line = l;
    for (size_t i = ln->first; i < ln->first + ln->count; i++) {
      const FlexItem * it = &f->items[i];
      if (is_out(f, it)) {
        continue;
      }
      if (last) {
        /* Between the items' margin boxes, from the main-start edge. */
        GLAY_Unit from = glay_unit_add(last->pos, glay_unit_add(glay_unit_add(last->target, last->pb_main, &clamped),
                                                      main_margins(f, last, &clamped), &clamped), &clamped);
        GLAY_Unit to = it->pos;
        if (f->reverse) {
          const GLAY_Unit t = glay_unit_sub(f->inner, from, &clamped);
          from = glay_unit_sub(f->inner, to, &clamped);
          to = t;
        }
        gaps[n].start = glay_unit_add(main_start, from, &clamped);
        gaps[n++].end = glay_unit_add(main_start, to, &clamped);
      }
      last = it;
    }
    lines[l].count = n - lines[l].first;
  }
  {
    const GLAY_GapSpan main = {main_start, glay_unit_add(main_start, f->inner, &clamped)};
    r = glay__gaps_flex(a, lines, f->line_count, gaps, main, f->column, f->wrap_reverse, out, error);
  }
done:
  a->free_fn(a->ctx, lines);
  a->free_fn(a->ctx, gaps);
  return r;
}
