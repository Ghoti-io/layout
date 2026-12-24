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
 * What the flex algorithm (flex.c) keeps of a container's items and lines, for the pass that breaks it across fragmentainers
 * (flex_break.c).
 */

#ifndef GHOTI_IO_GLAY_FLEX_INTERNAL_H
#define GHOTI_IO_GLAY_FLEX_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "align.h"
#include "flex.h"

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
  GLAY_Unit automatic; /* the container's automatic block size before anything holds it, where `has_automatic` */
  bool has_automatic;
  bool round;        /* the second round, with the collapsed items struts (9.4, step 10) */
  GMARK_CSS_Flow flow;    /* the container's */
  GLAY_AlignKind jdist;   /* `justify-content`: the distributing value, or GLAY_AK_NORMAL */
  GLAY_AlignWhere jwhere; /* where it packs the items otherwise, from the main-start edge */
  bool jsafe;             /* and whether it falls back to the logical start edge where the items overflow */
  bool any_collapsed;
};

/* Whether the item takes no part in this round: it is collapsed, and the round is the one that leaves a strut. */
static inline bool glay__flex_is_out(const GLAY_Flex * f, const FlexItem * it) {
  return f->round && it->collapsed;
}

/* Whether the item's main axis is its own block axis: a column's item, or an orthogonal item in a row. Its main size is then
   its block size, laid out at a cross (inline) size found first (9.2 E); its cross size is its inline size, which is
   fit-content where it is not stretched. The other items' main size is their inline size, and their cross size their block
   size. */
static inline bool glay__flex_iblk(const GLAY_Flex * f, const FlexItem * it) {
  return f->column != it->ortho;
}

/**
 * Make `out` the space that item `it` is laid out in at the border-box inline size `inline_size`, its block size imposed when `block` is not
 * NULL (and then made definite to its content unless `mode` says otherwise), or as its content makes it (CONTENT).
 */
void glay__flex_item_space(const GLAY_Flex * f, GLAY_ModeStep * step, const GLAY_FlexInput * in, const FlexItem * it,
    GLAY_Unit inline_size, const GLAY_Unit * block, GLAY_FlexBlock mode, GLAY_ConstraintSpace * out);

/** Whether the container's block size is definite to its items' percentages (CSS Flexbox 1, 9.8). */
bool glay__flex_container_definite(const GLAY_FlexInput * in);

/** The item that a baseline of the container is taken from where line `line` is its first or last: glay__flex_baseline_item(). */
size_t glay__flex_line_baseline_item(const GLAY_Flex * f, size_t line, bool last, bool * item_last);

/** Put the gaps between the items of line `line` into `gaps` from the `n`th on, along the main axis from `main_start`: how many there
    are then. */
size_t glay__flex_line_gaps(const GLAY_Flex * f, size_t line, GLAY_Unit main_start, GLAY_GapSpan * gaps, size_t n);

/** As glay__flex_item(), of an item whose layout is `result`: a part of it, where it breaks. */
void glay__flex_item_as(const GLAY_Flex * f, size_t index, GLAY_LayoutResult * result, GLAY_FlexPlaced * out);

#endif // GHOTI_IO_GLAY_FLEX_INTERNAL_H
