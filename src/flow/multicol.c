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
 * Multi-column containers (multicol_internal.h): how many columns, how wide and where (CSS Multi-column 1, 3.4), and the layout of the
 * container's column flow in them, one after another.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/length.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "align.h"
#include "block_internal.h"
#include "break_internal.h"
#include "column_notes.h"
#include "page_internal.h"
#include "flex.h"
#include "fragment_feed.h"
#include "gaps.h"
#include "inline_internal.h"
#include "multicol_balance.h"
#include "multicol_internal.h"
#include "region.h"

/* ---- the boxes ---- */

void glay__multicol_modes_init(GLAY_MulticolModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->data.anonymous = modes->data.independent = modes->data.columns = true;
  modes->flow = (GLAY_Mode){.name = "column flow", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->data};
}

bool glay__multicol_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_count)), "auto") ||
      !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_height)), "auto") ||
      !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_width)), "auto");
}

bool glay__multicol_rows(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * high = glay__value_single(gmark_css_computed_root(style, props->column_height));
  return (high && !glay__is_keyword(high, "auto")) || glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_wrap)), "wrap");
}

static bool is_flow(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  return mode && mode->step == glay__block_step && ((const GLAY_BlockModeData *)mode->ctx)->columns;
}

const GLAY_Box * glay__multicol_flow(const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  while (k && (glay__pseudo_marker(glay_box_pseudo(k)) || glay__box_legend(k))) {
    k = glay_box_next_sibling(k);
  }
  return k && is_flow(k) ? k : NULL;
}

GLAY_Box * glay__multicol_around(GLAY_Box * box) {
  return box && is_flow(box) ? glay_box_parent(box) : box;
}

/* ---- what spans the columns ---- */

bool glay__column_span_all(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_span)), "all");
}

/* Whether what is directly in `box` is block-level. */
static bool holds_blocks(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  const GLAY_BlockModeData * data = mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
  return data && !data->flex && !data->math && !glay__box_replaced(box) && !(data->inl && glay__inline_owner(data->inl, box));
}

/* Whether an inline box that `box` was split out of is a containing block for fixed-position boxes. */
static bool split_in_fixed(const GLAY_FlowProps * props, const GLAY_Box * box) {
  for (const GLAY_Box * s = glay__box_split_in(box); s && glay_box_mode(s) && glay_box_mode(s)->step != glay__block_step; s = glay_box_parent(s)) {
    if (!glay_box_anonymous(s)) {
      bool absolute, fixed;
      glay__oof_contains(props, s, true, &absolute, &fixed);
      if (fixed) {
        return true;
      }
    }
  }
  return false;
}

/* "in the block formatting context of" the container, and "not inside" what is a containing block for fixed-position boxes: whether that is so of
   what is in `box`, as far as it lies with `box`. What no break divides has no row of columns end in it. */
static bool lets_span(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(box));
  bool absolute, fixed;
  if (!glay__block_shares_context(box) || !holds_blocks(box) || glay__break_never(props, &flow, NULL, box) || split_in_fixed(props, box)) {
    return false;
  }
  glay__oof_contains(props, box, false, &absolute, &fixed);
  return !fixed;
}

/* The flow that `box` spans the columns of, if it is in any: a container's column flow, or the root of a named flow. NULL: it spans none. */
static const GLAY_Box * spans_in(const GLAY_FlowProps * props, const GLAY_Box * box) {
  if ((glay_box_anonymous(box) && !glay__table_wrapper(box)) || !glay__column_span_all(props, glay__block_style_of(box)) ||
      glay__box_floats(box) || glay__box_out_of_flow(box) || glay__box_legend(box) || split_in_fixed(props, box)) {
    return NULL;
  }
  for (const GLAY_Box * p = glay_box_parent(box); p; p = glay_box_parent(p)) {
    if (is_flow(p) || glay__box_flow_root(p)) {
      return p;
    }
    if (!lets_span(props, p)) {
      return NULL;
    }
  }
  return NULL;
}

bool glay__multicol_spans(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_Box * flow = spans_in(props, box);
  const GLAY_Box * around = flow && is_flow(flow) ? glay_box_parent(flow) : NULL;
  return around && holds_blocks(flow) && glay__multicol_on(props, glay__block_style_of(around));
}

bool glay__multicol_spans_region(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_Box * flow = spans_in(props, box);
  return flow && !is_flow(flow);
}

/* The first box in `flow`, in the tree's order, that spans its columns: from `at` on, or, unless `inside`, from what follows that; NULL: none does. */
static const GLAY_Box * spanner_from(const GLAY_FlowProps * props, const GLAY_Box * flow, const GLAY_Box * at, bool inside) {
  for (const GLAY_Box * b = at;;) {
    const GLAY_Box * next = NULL;
    if (inside && b != flow && glay__multicol_spans(props, b)) {
      return b;
    }
    if (inside && holds_blocks(b) && (b == flow || (!glay__box_floats(b) && !glay__box_out_of_flow(b) && glay__block_shares_context(b)))) {
      next = glay_box_first_child(b);
    }
    while (!next) {
      if (b == flow) {
        return NULL;
      }
      next = glay_box_next_sibling(b);
      b = next ? b : glay_box_parent(b);
    }
    b = next;
    inside = true;
  }
}

const GLAY_Box * glay__multicol_spanner(const GLAY_FlowProps * props, const GLAY_Box * flow, const GLAY_Box * after) {
  return spanner_from(props, flow, after ? after : flow, !after);
}

/* The box that spans the columns and is what a flow that goes on from `t` has next: NULL where something before it is still to be laid out,
   which is what `t` goes on with first, and where there is none. */
static const GLAY_Box * spanner_next(const GLAY_BreakToken * t) {
  while (t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_SPANNER) {
    if (glay_break_token_before(t)) {
      return glay_break_token_box(t);
    }
    t = glay_break_token_child_count(t) ? glay_break_token_child(t, 0) : NULL; /* (a flow beside this one, a float say, ends in the columns first) */
  }
  return NULL;
}

/* Whether `box` is the root of a flow other than `flow`. */
static bool own_flow(const GLAY_Box * flow, const GLAY_Box * box) {
  return box != flow && (is_flow(box) || glay__box_flow_root(box));
}

/* The first that the flow has still before it where it goes on from `t`: NULL for its start. `spanned`: past the one `t` is before. */
static const GLAY_Box * spanner_after(const GLAY_FlowProps * props, const GLAY_Box * flow, const GLAY_BreakToken * t, bool spanned) {
  const GLAY_Box * done = spanned ? spanner_next(t) : NULL;
  if (done) {
    return spanner_from(props, flow, done, false);
  }
  /* (What a region goes on with is of a flow that is elsewhere in the tree, and a container in these columns with a flow of its own: nothing in
     either spans these.) */
  while (t && glay_break_token_child_count(t) && !own_flow(flow, glay_break_token_box(glay_break_token_child(t, 0)))) {
    t = glay_break_token_child(t, 0);
  }
  /* (Of a box whose content has ended, and only its height is left, what is in it has been.) */
  return spanner_from(props, flow, t ? glay_break_token_box(t) : flow, !t || glay_break_token_before(t) || !glay_break_token_finished(t));
}

/* ---- the columns ---- */

struct GLAY_Multicol {
  int64_t room;             /* the content box's inline size, */
  int64_t gap;              /* the used `column-gap`, */
  uint64_t count;           /* the used `column-count`, and */
  GLAY_Unit width;          /* the used `column-width`, each in raw units but the last */
  bool justified;           /* `justify-content` places the columns, which are no wider than their `column-width` */
  bool set;                 /* those above are known */
  bool finding;             /* the content is laid out with no limit, to find its tallest column: `tallest` so far */
  bool limited;             /* the columns are `height` high; else there is one, as high as its content */
  /* `continue: discard`: nothing of the flow is rendered after the last of the `count` columns, but where an outer context has made it that. */
  bool discards;
  bool cut;                 /* which is known of one in what is left of an outer fragmentainer: it is laid out as the last */
  uint32_t lines;           /* a region break is forced after so many (UINT32_MAX: `max-lines` forces none) */
  bool marked;              /* the last column is laid out with the block overflow ellipsis on its last line, where it is to have it: */
  uint32_t marked_line;     /* the line of it, of those counted, */
  bool balanced;            /* `column-fill` is not `auto`: `height` is the least that the content has room at in `count` columns, */
  bool capped;              /* and no more than `most`, */
  bool trying;              /* and is still being looked for */
  bool passed_avoided;      /* at this height a column passed over a break that something avoids, */
  int64_t passed_short;     /* for want of so much, at the least; 0: of none said */
  GLAY_Balance balance;
  GLAY_Unit tallest, height, most;
  /* In a fragmentainer of an outer context: "the multi-column line" ends where that does, and the rest is in another one in the next (8.2). */
  bool over;                /* nothing of the flow is left for this fragment of the container */
  bool bounded;             /* what is left of the outer fragmentainer limits the columns, not the container's own height; */
  bool filling;             /* they are tried at that height first: only what then ends in them is balanced */
  bool filled;              /* and what is balanced had room in them so */
  bool stops;               /* the flow goes on in the next fragmentainer, though not all columns there may be are used */
  GLAY_BreakAppeal poorest; /* of the breaks in the row that were kept, there being none better */
  bool ruled;               /* a column breaks against a rule, or holds an undivided box taller than itself */
  bool yields;              /* so the columns from there on leave that to the next outer fragmentainer (GLAY_Fragmentainer::yields) */
  /* "A multi-column line ... is ended by a spanner": the columns are in rows, one under another, and between them what spans the columns, each
     a child of the container's. This is the row in hand. */
  const GLAY_Box * spanner; /* what ends it, by the tree; NULL: it is the last */
  GLAY_BreakToken * from;   /* where the flow goes on in it; a reference; NULL: at its start */
  bool spanned;             /* which is after a box that spans the columns */
  bool follows;             /* or a row that is */
  bool spanning;            /* and that box is being laid out, */
  bool slice;               /* or only what overflows one that has ended in an earlier fragmentainer: it is beside what follows that */
  const GLAY_Box ** above;  /* the positioned boxes that began in a row above it and go on in it, by address: they make it no higher */
  size_t above_count;
  GLAY_BreakWish wish;      /* what break is asked for before that */
  GLAY_Unit top;            /* where the row starts in the content box */
  /* CSS Multi-column 2: `column-height`, and with `column-wrap: wrap` a definite height of the container, sets how high a row is, and the rows
     are `row_gap` apart. What spans the columns, and the columns beside it, share such a row; what is too high for one goes on across the next. */
  bool wraps;               /* columns past the used count are in another row, below */
  bool kept;                /* the rows have a set height, */
  int64_t high;             /* that, in raw units, */
  int64_t row_gap;          /* the used `row-gap`, and */
  int64_t row_top;          /* where the one that `top` is in starts */
  bool below;               /* the row in hand is right under another one */
  bool leaves;              /* the row that what spans the columns goes into is in the next outer fragmentainer */
  uint64_t before;          /* how many columns are in the rows above */
  size_t breaks;            /* how many forced breaks there are up to the one that ends the row, whose columns are balanced; 0: none does */
  bool gap_due;             /* a row gap is above what comes next, */
  GLAY_GapSpan above_it;    /* that, in the content box, */
  uint64_t gap_count;       /* and how many there are up to it */
  bool trial;               /* no room is left for it: whether there is anything to put in it is to be found */
  GLAY_ColumnRow * rows;    /* those so far, for the gaps in them */
  size_t row_count, row_cap;
  GLAY_Feed feed;           /* the fragments so far */
  /* Footnotes at the foot of the columns (column_notes.h): those of each column held, and the room that the next one is laid out in where
     its footnotes take some of it. */
  GLAY_ColumnNotes * noted;
  size_t noted_cap;
  bool noting;
  GLAY_Unit note_room;
  uint64_t note_tries;
  GLAY_ColumnRest carried;   /* what the rows above left of their footnotes, */
  size_t alone;              /* how many columns of this row after the fed ones hold footnotes alone, */
  GLAY_Fragment * last_fed;  /* and the last column that was placed: a reference */
  GLAY_WrapContext * wrap;  /* what the one asked for wraps around */
};

static GLAY_Result multicol_oom(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a multi-column container out", NULL);
}

void glay__multicol_free(const GLAY_Allocator * a, GLAY_Multicol * m) {
  if (m) {
    glay__feed_free(&m->feed, a);
    for (size_t i = 0; i < m->noted_cap; i++) {
      glay__column_notes_clear(a, &m->noted[i]);
    }
    a->free_fn(a->ctx, m->noted);
    glay__column_rest_clear(&m->carried);
    glay_fragment_unref(m->last_fed);
    glay__wrap_unref(m->wrap);
    glay_break_token_unref(m->from);
    a->free_fn(a->ctx, m->rows);
    a->free_fn(a->ctx, (void *)m->above);
    a->free_fn(a->ctx, m);
  }
}

/* The used `column-gap`: `normal` is 1em (CSS Box Alignment 3, 8.1), and a percentage of an indefinite `basis` 0. */
static GLAY_Result gap_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_Unit * basis, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->column_gap));
  if (v && !glay__is_keyword(v, "normal")) {
    return glay__flex_gap(style, props->column_gap, basis, out, clamped, error);
  }
  GLAY_LengthKind kind;
  *out = glay_unit_zero();
  v = glay__value_single(gmark_css_computed_root(style, props->font_size));
  return v ? glay_length_resolve(v, NULL, glay__used_zoom(style), out, &kind, clamped, error) : GLAY_OK;
}

/* `column-count`; 0 for `auto`. */
static uint64_t count_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_count)), "auto")
             ? 0 : glay__inline_break_count(style, props->column_count);
}

/* `column-width` where it is not `auto` (`*has`), at least 1px. Its grammar has lengths alone. */
static GLAY_Result width_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * has, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  GLAY_Result r = glay__read_size(style, props->column_width, &sv, error);
  *has = r == GLAY_OK && sv.kind == GLAY_SV_LENGTH;
  *out = glay_unit_zero();
  if (!*has) {
    return r;
  }
  if ((r = glay_length_resolve(sv.value, NULL, sv.zoom, out, &kind, clamped, error)) == GLAY_OK) {
    *out = glay_unit_max_of(*out, glay_unit_from_px_int(1, NULL));
  }
  return r;
}

/* Where column `k` starts, from the start of the first: k (U + gap) / N to the nearest unit, so that columns that overflow do not drift from
   those that do not. Columns that are aligned, and those the gaps leave no room, are a width and a gap apart. */
static int64_t column_start(const GLAY_Multicol * m, uint64_t k) {
  const int64_t n = (int64_t)m->count, all = m->room + m->gap, i = (int64_t)k;
  if (m->justified || all <= n * m->gap) {
    return i * (glay_unit_to_raw(m->width) + m->gap);
  }
  return i / n * all + (i % n * all + n / 2) / n;
}

/* The rows: whether they wrap, and how high they are where that is set. */
static GLAY_Result rows_find(BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GMARK_CSS_Value * wrap = glay__value_single(gmark_css_computed_root(style, props->column_wrap));
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->row_gap));
  const bool definite = l->content_block.kind == GLAY_SIZE_DEFINITE && !l->cell;
  GLAY_Unit gap = glay_unit_zero(), high = l->content_block.value;
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  GLAY_SizeValue sv;
  GLAY_Result r = glay__read_size(style, props->column_height, &sv, error);
  if (r != GLAY_OK) {
    return r;
  }
  /* "If 'column-height' is not 'auto' behaves as the value 'wrap' otherwise acts as 'nowrap'". */
  m->wraps = glay__is_keyword(wrap, "wrap") || (sv.kind == GLAY_SV_LENGTH && !glay__is_keyword(wrap, "nowrap"));
  m->kept = sv.kind == GLAY_SV_LENGTH || (m->wraps && definite);
  if (sv.kind == GLAY_SV_LENGTH && (r = glay_length_resolve(sv.value, NULL, sv.zoom, &high, &kind, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  m->high = glay_unit_to_raw(glay_unit_max_of(high, glay_unit_zero()));
  if (v && !glay__is_keyword(v, "normal")) {
    r = glay__flex_gap(style, props->row_gap, definite ? &l->content_block.value : NULL, &gap, &l->clamped, error);
  }
  else if ((v = glay__value_single(gmark_css_computed_root(style, props->font_size))) != NULL) {
    r = glay_length_resolve(v, NULL, glay__used_zoom(style), &gap, &kind, &l->clamped, error); /* 1em, as between two columns */
  }
  m->row_gap = glay_unit_to_raw(gap);
  return r;
}

/* Rows are one under another, and what is above the gap that ends at `end` ends at `at`: whether it is in the gap, which is none then. */
static void gap_note(BlockLocal * l, GLAY_Multicol * m, int64_t at, int64_t end) {
  m->gap_due = m->wraps && at <= end - m->row_gap;
  m->gap_count += m->gap_due;
  m->above_it = (GLAY_GapSpan){glay_unit_from_raw(end - m->row_gap, &l->clamped), glay_unit_from_raw(end, &l->clamped)};
}

/* The row of a set height that `at` is in: `row_top` is its start, and where `at` is in the gap before it, that is where `*at` goes. (At the end
   of a row it is in none, which `open` says: what has no height is still in that one, and so is what does not wrap.) */
static void row_find(BlockLocal * l, GLAY_Multicol * m, int64_t * at, bool open) {
  const int64_t step = m->high + m->row_gap; /* (each is no more than a unit holds) */
  if (*at > m->row_top + m->high || (!open && m->high && *at == m->row_top + m->high)) {
    m->row_top += step ? (*at - m->row_top) / step * step : *at - m->row_top;
    if (*at >= m->row_top + m->high && (m->high || *at > m->row_top)) {
      m->row_top += step;
      gap_note(l, m, *at, m->row_top);
    }
  }
  *at = *at > m->row_top ? *at : m->row_top;
}

/* The used count and width (CSS Multi-column 1, 3.4). */
static GLAY_Result columns_find(BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_FlexAlign align = glay__align_read(gmark_css_computed_root(style, props->justify_content));
  uint64_t count = count_of(props, style);
  bool has;
  GLAY_Unit gap, width;
  GLAY_Result r;
  if ((r = gap_of(props, style, &l->content_inline, &gap, &l->clamped, error)) != GLAY_OK ||
      (r = width_of(props, style, &has, &width, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  m->room = glay_unit_to_raw(l->content_inline);
  if (glay__multicol_on(props, style) && (r = rows_find(l, m, error)) != GLAY_OK) {
    return r;
  }
  if (!glay__multicol_on(props, style)) {
    m->count = 1;
    m->width = l->content_inline;
    m->set = true;
    return GLAY_OK;
  }
  m->gap = glay_unit_to_raw(gap);
  if (has) {
    const int64_t fit = (m->room + m->gap) / (glay_unit_to_raw(width) + m->gap);
    const uint64_t most = fit > 1 ? (uint64_t)fit : 1;
    count = count && count < most ? count : most;
  }
  m->count = count ? count : 1; /* (`column-height` alone) */
  count = m->count;
  if (has && align.kind != GLAY_AK_NORMAL && align.kind != GLAY_AK_STRETCH) {
    /* CSS Box Alignment 3, 5.1.2: the columns are not stretched, and what they leave is distributed (columns_place()). */
    m->justified = true;
    m->width = glay_unit_min_of(width, l->content_inline);
  }
  else {
    const int64_t left = m->room - ((int64_t)count - 1) * m->gap;
    m->width = glay_unit_from_raw(left > 0 ? left / (int64_t)count : 0, &l->clamped);
  }
  m->set = true;
  return GLAY_OK;
}

/* The columns are as high as that. A cell's is its content's, whose `height` is the least its row is; and so is that of a box with size containment
   and an automatic height (both pinned browsers). */
bool glay__block_height_limit(BlockLocal * l, GLAY_Unit * out) {
  const GLAY_Unit most = l->has_max ? glay_unit_max_of(glay_unit_sub(glay_unit_max_of(l->max_block, l->min_block), l->gutter_block, &l->clamped), glay_unit_zero())
                                    : glay_unit_zero();
  if (l->cell) {
    return false;
  }
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    *out = l->content_block.value;
    return true;
  }
  *out = most;
  return l->has_max;
}

static int by_address(const void * a, const void * b) {
  const uintptr_t x = (uintptr_t)*(const GLAY_Box * const *)a, y = (uintptr_t)*(const GLAY_Box * const *)b;
  return (x > y) - (x < y);
}

/* Whether `box` is a positioned one that began in a row above. */
static bool is_above(const GLAY_Multicol * m, const GLAY_Box * box) {
  return m->above_count && bsearch(&box, m->above, m->above_count, sizeof *m->above, by_address) != NULL;
}

/* The positioned boxes that go on after `t`: into `m->above`, or with `all` whether each is there and no other is still to begin. */
static GLAY_Result above_read(BlockLocal * l, GLAY_Multicol * m, const GLAY_BreakToken * t, bool * all, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_BreakToken ** stack = NULL;
  size_t count = 0, cap = 0, room = 0;
  GLAY_Result r = GLAY_OK;
  while (t && r == GLAY_OK) {
    const size_t n = glay_break_token_child_count(t);
    const GLAY_Box * box;
    if (all) {
      *all = *all && !glay__positioned_awaits(t);
    }
    for (size_t i = 0; r == GLAY_OK && (box = glay__positioned_open(t, i)) != NULL; i++) {
      if (all) {
        *all = *all && is_above(m, box);
      }
      else {
        if (m->above_count == room) {
          const size_t more = room ? room * 2 : 4;
          const GLAY_Box ** grown = (const GLAY_Box **)a->realloc_fn(a->ctx, (void *)m->above, more * sizeof *grown);
          if (!grown) {
            r = multicol_oom(error);
            break;
          }
          m->above = grown;
          room = more;
        }
        m->above[m->above_count++] = box;
      }
    }
    if (r == GLAY_OK && n > cap - count) {
      const size_t more = cap * 2 > count + n ? cap * 2 : count + n;
      const GLAY_BreakToken ** grown = (const GLAY_BreakToken **)a->realloc_fn(a->ctx, (void *)stack, more * sizeof *grown);
      if (!grown) {
        r = multicol_oom(error);
        break;
      }
      stack = grown;
      cap = more;
    }
    for (size_t i = 0; r == GLAY_OK && i < n; i++) {
      stack[count++] = glay_break_token_child(t, i);
    }
    t = count && (!all || *all) ? stack[--count] : NULL;
  }
  a->free_fn(a->ctx, (void *)stack);
  if (!all && m->above_count > 1) {
    qsort(m->above, m->above_count, sizeof *m->above, by_address);
  }
  return r;
}

/* How far down the content of `f`, a fragment of the column flow, reaches, what overflows a box in it with it unless that clips, and with
   `positioned` what a box in it contains that is out of the flow: the boxes in one that is not divided are its own. Not what is left of one that began
   above the box that spans the columns before this row, which makes the row no higher (both browsers). `*rides`, where asked for: what reaches
   down there is a float that begins here, or an item in a later row of a grid that does, or is in one. */
typedef struct Reached {
  const GLAY_Fragment * f;
  GLAY_Unit top;
  size_t next;
  bool rides;
} Reached;

static GLAY_Result reach_of(BlockLocal * l, const GLAY_Fragment * f, bool positioned, const GLAY_Multicol * m, GLAY_Unit * out, bool * rides, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_FlowProps * props = l->data->props;
  Reached * stack = NULL;
  size_t count = 0, cap = 0;
  GLAY_Result r = GLAY_OK;
  GLAY_Unit reach = glay_fragment_size_in(f, &l->flow).block_size;
  Reached at = {f, glay_unit_zero(), 0, false};
  bool lowest = false;
  for (;;) {
    if (at.next == glay_fragment_child_count(at.f)) {
      if (!count) {
        break;
      }
      at = stack[--count];
      continue;
    }
    const size_t i = at.next++;
    const GLAY_Fragment * k = glay_fragment_child(at.f, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const bool own = box != NULL; /* else a line */
    GLAY_Unit top = glay_unit_add(at.top, glay_fragment_child_offset(at.f, i).block_offset, &l->clamped);
    if (own && ((!positioned && glay__box_abspos(box)) || glay_fragment_child_suppressed(at.f, i))) {
      continue;
    }
    if (own && is_above(m, box)) {
      continue;
    }
    if (own && !glay_box_anonymous(box)) {
      /* Where the flow put it: `position: relative` moves nothing but the box. */
      GLAY_LogicalRect content;
      GLAY_InsetBasis basis = {&l->flow, glay_unit_zero(), {GLAY_SIZE_INDEFINITE, glay_unit_zero()}};
      GLAY_LogicalOffset moved = {glay_unit_zero(), glay_unit_zero()};
      const GLAY_Box * split = glay__box_split_in(box);
      if (glay__fragment_content(at.f, &content)) {
        basis.inline_size = content.size.inline_size;
      }
      if ((r = glay__relative_offset(props, glay__block_style_of(box), &basis, &moved, &l->clamped, error)) != GLAY_OK ||
          (split && (r = glay__relative_chain(props, l->data->inl, split, glay_fragment_box(at.f), &basis, glay__box_new_pass(split), &moved,
                         &l->clamped, error)) != GLAY_OK)) {
        break;
      }
      top = glay_unit_sub(top, moved.block_offset, &l->clamped);
    }
    const GLAY_Unit low = glay_unit_add(top, glay_fragment_size_in(k, &l->flow).block_size, &l->clamped);
    const bool with = at.rides || (own && glay_fragment_part(k) != GLAY_FRAGMENT_CONTINUED &&
        (glay__box_floats(box) || (glay_fragment_part(at.f) == GLAY_FRAGMENT_CONTINUED && glay_box_parent(box) && glay__block_break_grid(glay_box_parent(box)))));
    lowest = glay_unit_cmp(low, reach) > 0 ? with : lowest || (with && glay_unit_cmp(low, reach) == 0); /* (a box around it is as low) */
    reach = glay_unit_max_of(reach, low);
    if (!own || !glay_fragment_child_count(k) || glay__break_never(props, &l->flow, &l->brk.within, box)) {
      continue;
    }
    const GLAY_FragmentScroll * scroll = glay_fragment_scroll(k);
    if (scroll && (glay_flow_inline_is_horizontal(glay_fragment_flow(k)) == glay_flow_inline_is_horizontal(&l->flow) ? scroll->block_axis : scroll->inline_axis) != GLAY_OVERFLOW_VISIBLE) {
      continue; /* what it clips needs no room (both browsers) */
    }
    if (count == cap) {
      const size_t more = cap ? cap * 2 : 16;
      Reached * grown = (Reached *)a->realloc_fn(a->ctx, stack, more * sizeof *stack);
      if (!grown) {
        r = multicol_oom(error);
        break;
      }
      stack = grown;
      cap = more;
    }
    stack[count++] = at;
    at = (Reached){k, top, 0, with};
  }
  a->free_fn(a->ctx, stack);
  *out = reach;
  if (rides) {
    *rides = lowest;
  }
  return r;
}

static bool takes_rest(const GLAY_ModeStep * step, const GLAY_Multicol * m);

static GLAY_Result noted_room(const GLAY_Allocator * a, GLAY_Multicol * m, size_t at, GLAY_Error * error) {
  if (at >= m->noted_cap) {
    const size_t cap = 2 * m->noted_cap > at + 1 ? 2 * m->noted_cap : at + 4;
    GLAY_ColumnNotes * grown = (GLAY_ColumnNotes *)a->realloc_fn(a->ctx, m->noted, cap * sizeof *grown);
    if (!grown) {
      return multicol_oom(error);
    }
    memset(grown + m->noted_cap, 0, (cap - m->noted_cap) * sizeof *grown);
    m->noted = grown;
    m->noted_cap = cap;
  }
  return GLAY_OK;
}

/* The flow of the row has ended, and its footnotes or page floats have not: they go on in the columns that are left of the used count, which hold
   nothing else. */
static GLAY_Result columns_alone(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const uint64_t most = glay_step_limits(step)->max_columns, columns = m->count < most ? m->count : most;
  GLAY_ColumnNoteHook * hook = l->data->column_notes;
  GLAY_Result r = GLAY_OK;
  m->alone = 0;
  while (r == GLAY_OK && hook && hook->env && m->limited && m->feed.count && !m->wraps && (uint64_t)(m->feed.count + m->alone) < columns &&
         glay__multicol_on(l->data->props, glay__block_style_of(l->box))) {
    const size_t at = m->feed.count + m->alone;
    GLAY_Unit next = m->height, added;
    bool more = true;
    if ((r = noted_room(l->allocator, m, at, error)) != GLAY_OK) {
      break;
    }
    glay__column_notes_clear(l->allocator, &m->noted[at]);
    const GLAY_ColumnAt where = {l->column_flow, m->feed.held, at, m->feed.count, (size_t)columns, true, !m->trying && !m->finding};
    while (r == GLAY_OK && more) {
      r = glay__column_float_next(hook, &where, m->noted, m->width, m->height, true, &m->noted[at], &added, &more, &l->clamped, error);
    }
    const bool noted = m->noted[at - 1].rest.count != 0;
    if (r != GLAY_OK || (!noted && !m->noted[at].float_count && !m->noted[at].float_deferred)) {
      break;
    }
    if (noted) {
      const GLAY_Unit floated = glay_unit_add(m->noted[at].float_top, m->noted[at].float_foot, &l->clamped);
      r = glay__column_notes(hook, l->column_flow, NULL, m->width, glay_unit_max_of(glay_unit_sub(m->height, floated, &l->clamped), glay__least_progress(hook->env)),
          true, true, &m->noted[at - 1].rest, m->height, NULL, 0, &m->noted[at], &next, &l->clamped, error);
    }
    m->alone++;
  }
  return r;
}

/* The last column that was taken may have page floats and footnotes: find them, and whether it is to be laid out again with less room for them. */
static GLAY_Result column_noted(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * again, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_ColumnNoteHook * hook = l->data->column_notes;
  const size_t at = m->feed.count - 1;
  const GLAY_Unit room = m->noting ? m->note_room : m->height;
  GLAY_Unit next = room, added = glay_unit_zero();
  size_t * taken = NULL, count = 0;
  GLAY_Result r = GLAY_OK;
  bool more = false;
  *again = false;
  if (!hook || !hook->env || !glay__multicol_on(l->data->props, glay__block_style_of(l->box))) {
    return GLAY_OK;
  }
  if ((r = noted_room(a, m, at, error)) != GLAY_OK) {
    return r;
  }
  const bool limited = m->limited && !takes_rest(step, m);
  if (!m->noting) {
    glay__column_notes_clear(a, &m->noted[at]);
  }
  /* The page floats first, one at a time, the column being laid out again after each. */
  const uint64_t most = glay_step_limits(step)->max_columns;
  const GLAY_ColumnAt where = {l->column_flow, m->feed.held, at, m->feed.count, (size_t)(m->count < most ? m->count : most),
      !glay__feed_token(&m->feed), limited && !m->trying && !m->finding && !m->wraps};
  if ((r = glay__column_float_next(hook, &where, m->noted, m->width, m->height, limited, &m->noted[at], &added, &more, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (more) {
    glay__column_notes_reset(a, &m->noted[at]);
    glay__feed_keep(&m->feed, at);
    m->noting = true;
    m->note_room = limited ? glay_unit_max_of(glay_unit_sub(room, added, &l->clamped), glay__least_progress(hook->env)) : m->height;
    *again = true;
    return GLAY_OK;
  }
  for (size_t i = 0; i < at; i++) {
    count += m->noted[i].count;
  }
  if (count && !(taken = (size_t *)a->malloc_fn(a->ctx, count * sizeof *taken))) {
    return multicol_oom(error);
  }
  for (size_t i = 0, k = 0; i < at; i++) {
    for (size_t j = 0; j < m->noted[i].count; j++) {
      taken[k++] = m->noted[i].names[j];
    }
  }
  glay__column_notes_reset(a, &m->noted[at]);
  const GLAY_Unit floated = glay_unit_add(m->noted[at].float_top, m->noted[at].float_foot, &l->clamped);
  r = glay__column_notes(hook, l->column_flow, glay_layout_result_fragment(m->feed.held[at]), m->width,
      glay_unit_max_of(glay_unit_sub(m->height, floated, &l->clamped), glay__least_progress(hook->env)), limited, limited && !m->trying && !m->finding,
      at ? &m->noted[at - 1].rest : &m->carried, room, taken, count, &m->noted[at], &next, &l->clamped, error);
  a->free_fn(a->ctx, taken);
  if (r == GLAY_OK && glay_unit_cmp(next, room) < 0 && m->note_tries++ < glay_step_limits(step)->max_restarts) {
    glay__column_notes_reset(a, &m->noted[at]);
    glay__feed_keep(&m->feed, at);
    m->noting = true;
    m->note_room = next;
    *again = true;
    return GLAY_OK;
  }
  m->noting = false;
  m->note_tries = 0;
  return r;
}

/* The last column there may be takes everything that is left, and overflows. */
static bool takes_rest(const GLAY_ModeStep * step, const GLAY_Multicol * m) {
  return m->limited && !m->trying && !m->bounded && m->before + m->feed.count + 1 >= glay_step_limits(step)->max_columns;
}

/* How much of the row in hand has been, where the flow goes on in the next fragmentainer from `t`: columns of it, if it is not what they began with. */
static int64_t row_used(const GLAY_Multicol * m, const GLAY_BreakToken * t) {
  const int64_t top = glay_unit_to_raw(m->top);
  return !m->kept || !t || t == m->from ? 0 : top + glay_unit_to_raw(m->height) - m->row_top;
}

/* The flow goes on in the next fragmentainer: from `t`, or from its start where that is NULL. */
static GLAY_Result outside_stop(GLAY_ModeStep * step, BlockLocal * l, const GLAY_BreakToken * t, GLAY_BreakAppeal appeal, GLAY_BreakWish wish,
    GLAY_Error * error) {
  BlockBreak * b = &l->brk;
  l->multicol_goes_on.begun = t != NULL;
  l->multicol_goes_on.follows = l->multicol->follows;
  l->multicol_goes_on.spanned = t != NULL && t == l->multicol->from && l->multicol->spanned;
  l->multicol_goes_on.used = row_used(l->multicol, t);
  l->multicol_goes_on.high = l->multicol->high;
  l->multicol_goes_on.row_gaps = l->multicol->gap_count;
  b->mode_data = &l->multicol_goes_on;
  b->mode_size = sizeof l->multicol_goes_on;
  b->mode_forced = wish.force != 0;
  b->mode_wish = wish;
  b->stopped = b->exact = true;
  glay__block_break_took(glay_step_space(step), l, appeal, wish.force != 0, NULL);
  return t ? glay__block_break_beside(l, t, error) : GLAY_OK;
}

/* What `w`, in the columns of a container, asks for of the contexts around it. */
static GLAY_BreakWish wish_outside(GLAY_BreakWish w) {
  const uint8_t own = GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN);
  w.force = (uint8_t)((w.force & ~(own | GLAY_BREAK_COLUMN_AROUND | GLAY_BREAK_NEAREST)) | (w.force & GLAY_BREAK_COLUMN_AROUND ? own : 0));
  w.avoid = (uint8_t)((w.avoid & ~(own | GLAY_BREAK_COLUMN_AROUND)) | (w.avoid & GLAY_BREAK_COLUMN_AROUND ? own : 0));
  return w;
}

/* The contexts around the columns of a container in `outer`, as bits. */
static uint8_t enclosing(const GLAY_Fragmentainer * outer, GLAY_FragmentationKind own) {
  const bool columns = own == GLAY_FRAGMENTATION_COLUMN && outer->kind == GLAY_FRAGMENTATION_COLUMN;
  return (uint8_t)((outer->enclosing & ~GLAY_BREAK_COLUMN_AROUND) | GLAY_FRAGMENTATION_BIT(outer->kind) | (columns ? GLAY_BREAK_COLUMN_AROUND : 0));
}

/* Whether a break is forced in what flows through the columns, or the regions, of the container. */
static bool forced_in_columns(const BlockLocal * l, bool columns) {
  const GLAY_FragmentationKind own = columns ? GLAY_FRAGMENTATION_COLUMN : GLAY_FRAGMENTATION_REGION;
  const GLAY_Fragmentainer inner = {.kind = own, .enclosing = enclosing(&l->brk.within, own),
      .paged = glay__fragmentainer_paged(&l->brk.within)};
  return glay__break_forces(l->data->props, &l->flow, &inner, l->column_flow);
}

/* What a break that ends the last column forces of the contexts around the container, a page say; 0: nothing. */
static uint8_t forced_outside(const BlockLocal * l, const GLAY_Multicol * m) {
  const GLAY_FragmentationKind own = glay__multicol_on(l->data->props, glay__block_style_of(l->box)) ? GLAY_FRAGMENTATION_COLUMN : GLAY_FRAGMENTATION_REGION;
  const GLAY_BreakToken * t = l->brk.on && !m->feed.again ? glay__feed_token(&m->feed) : NULL;
  return !m->feed.count || !t || glay_break_token_cause(t) != GLAY_BREAK_CAUSE_FORCED ? 0
      : (uint8_t)(glay_break_token_wish(t).force & enclosing(&l->brk.within, own) &
                     ~GLAY_FRAGMENTATION_BIT(own));
}

/* How many of the columns so far end at a forced break. */
static size_t breaks_in(const GLAY_Multicol * m) {
  size_t n = 0;
  for (size_t i = 0; i < m->feed.count; i++) {
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(m->feed.held[i]));
    n += t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED;
  }
  return n;
}

/* What is to be in this row of columns is all in those so far. */
static bool row_ended(const BlockLocal * l, const GLAY_Multicol * m) {
  return (m->breaks && m->feed.count && !m->feed.again && breaks_in(m) >= m->breaks) || glay__feed_ended(&m->feed) || (m->feed.count && !m->feed.again && spanner_next(glay__feed_token(&m->feed))) || forced_outside(l, m);
}

/* The flow is laid out, as far as it is rendered here. */
static bool flow_ended(const BlockLocal * l, const GLAY_Multicol * m) {
  return m->stops || row_ended(l, m) || ((m->discards || (m->bounded && !m->finding && !m->trying) || (m->wraps && !m->trying && (!m->finding || !m->filled))) && !m->feed.again &&
          (uint64_t)m->feed.count >= m->count);
}

/* Whether what of the flow is left after the last column is not rendered: "breaks applying to other fragmentation contexts (such as pagination of
   this box itself) do not cause any content to be discarded" (CSS Overflow 4). */
static bool discards_rest(const BlockLocal * l, const GLAY_Multicol * m) {
  const GLAY_BreakToken * t = glay__feed_token(&m->feed);
  return m->discards && t && !forced_outside(l, m) && glay_break_token_cause(t) != GLAY_BREAK_CAUSE_SPANNER &&
      (!m->bounded || glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED);
}

/* Whether `f` is an anonymous block that has only line boxes "treated as not existing". */
static bool no_line_in(const GLAY_Fragment * f, const GLAY_Box * box) {
  const size_t n = glay_fragment_child_count(f);
  for (size_t i = 0; i < n; i++) {
    if (glay_fragment_box(glay_fragment_child(f, i)) || !glay__inline_line_phantom(glay_fragment_child(f, i))) {
      return false;
    }
  }
  return n && glay_box_anonymous(box);
}

/* Whether the line that ends `f`, a fragment of the column flow, is right before the break that ends it, and its block container has a block
   overflow ellipsis: "Ignoring any intervening absolutely positioned elements or element closing boundaries, this property affects a line box
   that immediately precedes a region break ... when both participate in the same independent formatting context" (CSS Overflow 4). */
static bool ends_with_line(const BlockLocal * l, const GLAY_Fragment * f) {
  for (;;) {
    const GLAY_Fragment * last = NULL;
    const GLAY_Box * box = NULL;
    for (size_t i = glay_fragment_child_count(f); i-- > 0 && !last;) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      box = glay_fragment_box(k);
      if (box ? !glay__box_out_of_flow(box) && !glay__pseudo_marker(glay_box_pseudo(box)) && !no_line_in(k, box) : !glay__inline_line_phantom(k)) {
        last = k;
      }
    }
    if (!last) {
      return false;
    }
    if (!box) {
      const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(glay__block_style_of(glay_fragment_box(f)), l->data->props->block_ellipsis));
      return glay__is_keyword(v, "ellipsis") || (v && v->kind == GMARK_CSS_VAL_STRING && v->text.length);
    }
    if (glay__region_content(box)) { /* its one child is of the flow it shows */
      if (!glay_fragment_child_count(last)) {
        return false;
      }
      f = glay_fragment_child(last, 0);
      continue;
    }
    const GLAY_Mode * mode = glay_box_mode(box);
    const GLAY_BlockModeData * data = mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
    if (!data || data->independent || data->flex || data->math || glay__box_floats(box) || glay__box_replaced(box)) {
      return false;
    }
    f = last;
  }
}

/* The used count is of regions: whether the last of them is to be laid out once more, for its ellipsis; not while a height is looked for. */
static bool mark_wanted(const BlockLocal * l, GLAY_Multicol * m) {
  const GLAY_LayoutResult * res = m->feed.count ? m->feed.held[m->feed.count - 1] : NULL;
  if (!discards_rest(l, m) || m->marked || m->trying || (m->balanced && m->finding) || !flow_ended(l, m) || !ends_with_line(l, glay_layout_result_fragment(res))) {
    return false;
  }
  m->marked_line = m->lines - glay_layout_result_outputs(res)->clamp.lines;
  return m->marked_line > 0;
}

/* Where the columns of the row start. */
static GLAY_LogicalOffset columns_origin(BlockLocal * l, const GLAY_Multicol * m) {
  const GLAY_LogicalOffset at = {glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped),
      glay_unit_add(glay__block_content_block_start(l), m->top, &l->clamped)};
  return at;
}

/* Where `justify-content` has the first of `columns`, and what it adds between two: of the used count at the least, columns that hold
   nothing among them. */
static void columns_spread(const BlockLocal * l, const GLAY_Multicol * m, size_t columns, int64_t * lead, int64_t * between) {
  *lead = *between = 0;
  if (m->justified) {
    const GLAY_FlexAlign align = glay__align_read(gmark_css_computed_root(glay__block_style_of(l->box), l->data->props->justify_content));
    const GLAY_AlignAxis axis = {false, l->flow.direction == GMARK_CSS_DIRECTION_RTL ? -1 : 1, false};
    const int64_t n = (int64_t)(columns > m->count ? columns : m->count);
    const int64_t free = m->room - n * glay_unit_to_raw(m->width) - (n - 1) * m->gap;
    if (!glay__align_gutters(align.kind, free, n, lead, between)) {
      *lead = glay__align_shift(&align, &axis, free);
    }
  }
}

/* The next column is told what is round its place, and where the line grid is from there: both go on from the box the columns are in. */
static GLAY_Result column_tell(const GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const uint64_t most = glay_step_limits(step)->max_columns;
  const size_t k = (uint64_t)m->feed.count < most ? m->feed.count : (size_t)most - 1;
  GLAY_LogicalRect rect = {columns_origin(l, m), {m->width, m->limited ? m->height : glay_unit_zero()}};
  int64_t lead, between;
  for (size_t i = k; i < m->feed.count; i++) {
    rect.offset.block_offset = glay_unit_add(rect.offset.block_offset,
        glay_fragment_size_in(glay_layout_result_fragment(m->feed.held[i]), &l->flow).block_size, &l->clamped);
  }
  l->child_space.line_grid = glay__line_grid_in(l, rect.offset.block_offset);
  glay__wrap_unref(m->wrap);
  m->wrap = NULL;
  const GLAY_ColumnNotes * noted = m->noting && (size_t)m->feed.count < m->noted_cap ? &m->noted[m->feed.count] : NULL;
  if (!glay__block_wraps(l)) {
    if (noted && glay_unit_cmp(noted->float_across, glay_unit_zero()) > 0) {
      const GLAY_Result r = glay__floats_wrap(l->data->column_notes->c, noted->floats, noted->float_count, NULL, m->width, m->note_room, &m->wrap, error);
      l->child_space.wrap = m->wrap;
      return r;
    }
    return GLAY_OK;
  }
  columns_spread(l, m, 0, &lead, &between);
  rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, glay_unit_from_raw(column_start(m, k) + (int64_t)k * between + lead, &l->clamped), &l->clamped);
  GLAY_Result r = glay__block_wrap_into(l, l->column_flow, glay__block_wrap_moved(l, glay__block_wrap_context(l)), &rect, &m->wrap, error);
  if (r == GLAY_OK && noted && glay_unit_cmp(noted->float_across, glay_unit_zero()) > 0) {
    GLAY_WrapContext * more = NULL;
    r = glay__floats_wrap(l->data->column_notes->c, noted->floats, noted->float_count, m->wrap, m->width, m->note_room, &more, error);
    glay__wrap_unref(m->wrap);
    m->wrap = more;
  }
  l->child_space.wrap = m->wrap;
  return r;
}

static GLAY_Result column_ask(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_BreakToken * from = glay__feed_token(&m->feed);
  GLAY_Result r;
  glay__child_space(&l->flow, m->width, &l->child_percent_block, &l->child_available_block, m->width, space->environment, &l->scrollport,
      &l->child_space);
  if (!m->feed.placed) {
    m->feed.placed = glay__placed_ref(l->columns_placed ? l->columns_placed : space->placed); /* what an outer flow has found of boxes in this one */
  }
  if ((m->finding || m->limited) &&
      (r = glay__feed_enter(&m->feed, &l->child_space, glay__multicol_on(l->data->props, glay__block_style_of(l->box)) ? GLAY_FRAGMENTATION_COLUMN : GLAY_FRAGMENTATION_REGION, m->noting ? m->note_room : m->height, m->finding || takes_rest(step, m),
           enclosing(&space->fragmentainer, glay__multicol_on(l->data->props, glay__block_style_of(l->box)) ? GLAY_FRAGMENTATION_COLUMN : GLAY_FRAGMENTATION_REGION), glay_step_limits(step), error)) != GLAY_OK) {
    return r;
  }
  if (m->finding || m->limited) {
    l->child_space.fragmentainer.spanned = m->spanned && !m->feed.count;
    l->child_space.fragmentainer.spanners = m->spanner || l->child_space.fragmentainer.spanned;
    l->child_space.fragmentainer.spanner = m->spanner;
    l->child_space.fragmentainer.before_spanner = m->spanner != NULL;
    l->child_space.fragmentainer.after_spanner = m->follows;
    l->child_space.fragmentainer.yields = m->yields;
  }
  if (m->discards && (m->finding || m->limited)) {
    const bool last = (uint64_t)m->feed.count + 1 == m->count, marked = m->marked && last;
    l->child_space.fragmentainer.discards = last && (!m->bounded || m->cut);
    l->child_space.line_clamp.active = l->child_space.line_clamp.breaks = true;
    l->child_space.line_clamp.lines = marked ? m->marked_line : m->lines;
    l->child_space.line_clamp.ellipsis = marked;
    l->child_space.line_clamp.keeps = marked && m->marked_line < m->lines;
  }
  if ((r = column_tell(step, l, m, error)) != GLAY_OK) {
    return r;
  }
  *glay_step_state(step) = GLAY_MULTICOL_ASKED;
  if (from) {
    glay_step_resume(step, l->column_flow, &l->child_space, from);
  }
  else {
    glay_step_layout(step, l->column_flow, &l->child_space);
  }
  return GLAY_OK;
}

/* A fragment of the flow was laid out: it is held, or is to be asked for again. */
static GLAY_Result column_take(BlockLocal * l, GLAY_Multicol * m, const GLAY_LayoutResult * res, GLAY_Error * error) {
  bool again;
  GLAY_Result r;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__feed_take(&m->feed, res, l->allocator, &again, error)) != GLAY_OK || again) {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
    if (again) {
      /* The column breaks at a better place, before what would have had room but for the break that something avoids, or for a little more
         room: at the better place it does not say so any more. */
      const int64_t more = o->has_shortage ? glay_unit_to_raw(o->shortage) : 0;
      m->passed_avoided = m->passed_avoided || o->avoided;
      m->passed_short = more && (!m->passed_short || more < m->passed_short) ? more : m->passed_short;
    }
    return r;
  }
  return GLAY_OK;
}

/* The footnotes of column `i` of those held; NULL: it has none. */
static const GLAY_ColumnNotes * notes_of(const GLAY_Multicol * m, size_t i) {
  return i < m->noted_cap && i < m->feed.count + m->alone && (m->noted[i].count || m->noted[i].area || m->noted[i].float_count) ? &m->noted[i] : NULL;
}

static GLAY_Unit notes_extent(const GLAY_Multicol * m, size_t i) {
  const GLAY_ColumnNotes * n = notes_of(m, i);
  bool clamped = false;
  return n ? glay_unit_add(glay_unit_add(n->float_top, n->float_foot, &clamped), n->extent, &clamped) : glay_unit_zero();
}

/* The columns are to be so high as `balance` has it, which is tried first unless `known`; no higher than the container lets them be, where
   that is what it comes to and content is left over, for columns past the used count. */
static void balance_try(BlockLocal * l, GLAY_Multicol * m, bool known) {
  m->noting = false;
  m->alone = 0;
  m->trying = !known;
  m->passed_avoided = false;
  m->passed_short = 0;
  m->height = glay_unit_from_raw(m->balance.height, &l->clamped);
  if (m->capped && glay_unit_cmp(m->height, m->most) >= 0) {
    m->height = m->most;
    m->trying = false;
  }
  m->limited = true;
  glay__feed_drop(&m->feed);
}

/* The content is laid out in columns without an end, one for each piece of it between two forced breaks. */
static GLAY_Result balance_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const uint64_t most = glay_step_limits(step)->max_columns;
  int64_t * reach = (int64_t *)a->malloc_fn(a->ctx, m->feed.count * sizeof *reach);
  int64_t beside = 0;
  size_t pieces = 0;
  GLAY_Unit unbreakable = glay_unit_zero();
  GLAY_Result r = reach ? GLAY_OK : multicol_oom(error);
  for (size_t i = 0; r == GLAY_OK && i < m->feed.count; i++) {
    GLAY_Unit one;
    /* What is positioned in the columns is content that they are to hold, in both browsers; the text does not say. */
    r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), true, m, &one, NULL, error);
    reach[i] = r == GLAY_OK ? glay_unit_to_raw(glay_unit_add(one, notes_extent(m, i), &l->clamped)) : 0;
    if (i && glay_break_token_positioned(glay_fragment_break_token(glay_layout_result_fragment(m->feed.held[i - 1])))) {
      /* The flow has ended: this is beside it, in columns that it may need too, so it is no piece to share out. */
      beside = beside > reach[i] ? beside : reach[i];
    }
    else {
      pieces++;
    }
    unbreakable = glay_unit_max_of(unbreakable, glay_layout_result_outputs(m->feed.held[i])->tallest_unbreakable);
  }
  if (r == GLAY_OK) {
    const bool open = glay__balance_begin(&m->balance, reach, pieces, m->count < most ? m->count : most, glay_unit_to_raw(unbreakable));
    if (beside > m->balance.whole) {
      m->balance.whole = beside;
      if (!open) {
        m->balance.height = m->balance.least = beside;
      }
    }
    m->finding = false;
    balance_try(l, m, !open);
  }
  a->free_fn(a->ctx, reach);
  return r;
}

/* A column was laid out at a height that is tried. `*again`: the content starts anew, at another or for good. (What is only left of positioned
   boxes from a row above goes on in columns past the used count, and is no reason for higher ones.) */
static GLAY_Result balance_judge(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * again, GLAY_Error * error) {
  const uint64_t most = glay_step_limits(step)->max_columns, columns = m->count < most ? m->count : most;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(m->feed.held[m->feed.count - 1]);
  const GLAY_BreakToken * token = glay__feed_token(&m->feed);
  bool open = token && !row_ended(l, m);
  if (open && m->above_count && (uint64_t)m->feed.count >= columns && glay_break_token_positioned(token)) {
    bool only = true;
    const GLAY_Result r = above_read(l, m, token, &only, error);
    if (r != GLAY_OK) {
      return r;
    }
    open = !only;
  }
  /* "while honoring forced breaks, 'widows' and 'orphans', and other properties": but `widows` that cannot be met beside `orphans` makes no
     column higher in either browser. Nor does it where the first column ends and it has no room in one so low; past that it does in
     Chromium. */
  const bool avoided = open && o->avoided;
  const bool bad = open && (o->break_appeal < GLAY_BREAK_APPEAL_WIDOWS || avoided || (m->feed.count > 1 && o->few_widows));
  /* A footnote that has no room under what of the column stays with it is as what no break divides. */
  GLAY_Unit needs = o->tallest_unbreakable;
  for (size_t i = 0; i < m->feed.count; i++) {
    const GLAY_ColumnNotes * n = notes_of(m, i);
    needs = n ? glay_unit_max_of(needs, glay_unit_max_of(n->needs, n->float_tall)) : needs;
    const GLAY_Unit floated = n ? glay_unit_add(n->float_top, n->float_foot, &l->clamped) : glay_unit_zero();
    if (glay_unit_cmp(floated, glay_unit_zero()) > 0) {
      needs = glay_unit_max_of(needs, glay_unit_add(floated, glay_fragment_size_in(glay_layout_result_fragment(m->feed.held[i]), &l->flow).block_size,
          &l->clamped));
    }
  }
  const bool tall = glay_unit_cmp(needs, m->height) > 0; /* (a table's or a flex container's row was not asked before) */
  bool trims = false;
  *again = false;
  if (open && !bad && !tall && (uint64_t)m->feed.count < columns) {
    return GLAY_OK;
  }
  if (!open && !tall) {
    int64_t lower = 0;
    for (size_t i = 0; i < m->feed.count; i++) {
      const GLAY_LayoutOutputs * of = glay_layout_result_outputs(m->feed.held[i]);
      trims = trims || of->trims_breaks;
      lower = glay_unit_to_raw(of->tallest_unbreakable) > lower ? glay_unit_to_raw(of->tallest_unbreakable) : lower;
    }
    if (glay__balance_fits(&m->balance, trims ? lower : INT64_MAX)) {
      m->trying = false;
      return GLAY_OK;
    }
    balance_try(l, m, false);
  }
  else {
    GLAY_BalanceLack lack = {.shortage = m->passed_short, .tallest = glay_unit_to_raw(needs), .avoided = m->passed_avoided || avoided};
    for (size_t i = 0; i < m->feed.count; i++) {
      const GLAY_LayoutOutputs * of = glay_layout_result_outputs(m->feed.held[i]);
      const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(m->feed.held[i]));
      if (of->has_shortage && (!lack.shortage || glay_unit_to_raw(of->shortage) < lack.shortage)) {
        lack.shortage = glay_unit_to_raw(of->shortage);
      }
      lack.anywhere = lack.anywhere || of->cut_anywhere || (!of->has_shortage && t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_ROOM);
    }
    if (m->balance.tries >= glay_step_limits(step)->max_restarts) {
      return glay__block_fail(error, GLAY_ERR_LIMIT, "Columns were balanced more often than the restart limit", "max_restarts");
    }
    balance_try(l, m, glay__balance_fails(&m->balance, &lack));
  }
  *again = true;
  return GLAY_OK;
}

/* Where the gap after column `k` of a row is, across the columns. */
static GLAY_GapSpan gap_where(const void * ctx, const GLAY_ColumnRow * row, size_t k) {
  BlockLocal * l = (BlockLocal *)glay__mutable(ctx);
  const GLAY_Multicol * m = l->multicol;
  const GLAY_Unit first = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  const int64_t end = column_start(m, k) + (int64_t)k * row->between + row->lead + glay_unit_to_raw(m->width);
  const int64_t start = column_start(m, k + 1) + (int64_t)(k + 1) * row->between + row->lead;
  return (GLAY_GapSpan){glay_unit_add(first, glay_unit_from_raw(end, &l->clamped), &l->clamped),
                        glay_unit_add(first, glay_unit_from_raw(start, &l->clamped), &l->clamped)};
}

/* Note a row for the gaps in it. */
static GLAY_Result row_note(BlockLocal * l, GLAY_Multicol * m, GLAY_ColumnRow row, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  if (m->gap_due) {
    const GLAY_Unit start = glay__block_content_block_start(l);
    row.under = true;
    row.gap = (GLAY_GapSpan){glay_unit_add(start, m->above_it.start, &l->clamped), glay_unit_add(start, m->above_it.end, &l->clamped)};
    row.number = (size_t)m->gap_count - 1;
    m->gap_due = false;
  }
  else if (row.spanner && m->row_count && m->rows[m->row_count - 1].spanner) {
    m->rows[m->row_count - 1].along.end = row.along.end;
    return GLAY_OK;
  }
  if (m->row_count == m->row_cap) {
    const size_t cap = m->row_cap > SIZE_MAX / (2 * sizeof row) ? 0 : m->row_cap ? m->row_cap * 2 : 2;
    GLAY_ColumnRow * grown = cap ? (GLAY_ColumnRow *)a->realloc_fn(a->ctx, m->rows, cap * sizeof *grown) : NULL;
    if (!grown) {
      return multicol_oom(error);
    }
    m->rows = grown;
    m->row_cap = cap;
  }
  m->rows[m->row_count++] = row;
  return GLAY_OK;
}

/* Whether the row ends before a box that spans the columns and has nothing in it: such boxes meet, or the first starts the container. `*parts`: a
   box that is around both would have an empty fragment there, which it has not. */
static bool row_empty(const GLAY_Multicol * m, bool * parts) {
  const GLAY_LayoutResult * res = m->feed.held[0];
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  bool around = false;
  *parts = false;
  if (m->feed.count != 1 || !spanner_next(glay_fragment_break_token(f)) || glay_unit_to_raw(glay_fragment_size(f).block_size)) {
    return false;
  }
  while (glay_fragment_child_count(f)) {
    const GLAY_Fragment * k = glay_fragment_child(f, 0);
    const GLAY_BreakToken * t = glay_fragment_break_token(k);
    if (glay_fragment_child_count(f) > 1 || !t || glay_break_token_cause(t) != GLAY_BREAK_CAUSE_SPANNER || glay_fragment_part(k) != GLAY_FRAGMENT_CONTINUED) {
      return false;
    }
    around = true;
    f = k;
  }
  *parts = around && !glay_layout_result_outputs(res)->out_of_flow_count;
  return true;
}

/* Whether the columns are as high as what is in them, and not as the container says. */
static bool high_by_content(const BlockLocal * l, const GMARK_CSS_Computed_Style * style) {
  return glay__multicol_on(l->data->props, style) && (l->cell || l->content_block.kind != GLAY_SIZE_DEFINITE);
}

/* Put the page floats of the column at `column`, whose content is `content` high. It ends where its room does, or where its content and floats do
   where it has no end; the floats at its foot are against that, above the footnotes there. */
static GLAY_Result floats_place(BlockLocal * l, const GLAY_Multicol * m, const GLAY_ColumnNotes * notes, GLAY_LogicalOffset column, GLAY_Unit content,
    GLAY_Error * error) {
  const GLAY_Unit zero = glay_unit_zero(), above = notes->top ? notes->extent : zero;
  const GLAY_Unit ends = m->limited && !m->finding ? glay_unit_sub(m->height, notes->top ? zero : notes->extent, &l->clamped)
      : glay_unit_add(content, glay_unit_add(glay_unit_add(notes->float_top, notes->float_foot, &l->clamped), above, &l->clamped), &l->clamped);
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < notes->float_count; i++) {
    const GLAY_FloatLaid * one = &notes->floats[i];
    const GLAY_Fragment * shown = glay_layout_result_fragment(one->laid);
    const GLAY_Unit foot = glay_unit_sub(ends, one->side ? notes->float_foot : one->at, &l->clamped);
    const GLAY_Unit down = one->foot ? glay_unit_sub(foot, one->extent, &l->clamped)
        : glay_unit_add(above, one->side ? notes->float_top : one->at, &l->clamped);
    const GLAY_Unit along = l->flow.direction == GMARK_CSS_DIRECTION_RTL ? glay_unit_neg(one->line) : one->line;
    const GLAY_LogicalOffset to = {glay_unit_add(column.inline_offset, along, &l->clamped), glay_unit_add(column.block_offset, down, &l->clamped)};
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(shown), to, error)) == GLAY_OK) {
      r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, false, false, error);
      glay__block_inflow_reach(l, glay_unit_add(to.inline_offset, m->width, &l->clamped),
          glay_unit_add(to.block_offset, glay_fragment_size_in(shown, &l->flow).block_size, &l->clamped));
    }
  }
  return r;
}

/* All fragments of a row are there: put them side by side. `last`: no row is under it. */
static GLAY_Result columns_place(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool last, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const uint64_t most = glay_step_limits(step)->max_columns;
  const size_t columns = (uint64_t)m->feed.count < most ? m->feed.count : (size_t)most;
  const GLAY_Unit zero = glay_unit_zero();
  const GLAY_LogicalOffset origin = columns_origin(l, m);
  GLAY_Unit high = zero, stacked = zero;
  int64_t lead, between;
  GLAY_Result r;
  bool parts;
  const bool empty = row_empty(m, &parts);
  if (parts) {
    return glay__block_refusals_take(l->allocator, l, m->feed.held[0], error);
  }
  columns_spread(l, m, columns + m->alone, &lead, &between);
  if (glay__block_wraps(l) && m->justified && columns > m->count) {
    /* Those past the used count move the others, which were told of a place without them. */
    int64_t was[2];
    columns_spread(l, m, 0, &was[0], &was[1]);
    if ((was[0] != lead || was[1] != between) &&
        (r = glay__block_refusal_add(l->allocator, l, l->box, "columns that move in a wrapping context", "7.Z9", error)) != GLAY_OK) {
      return r;
    }
  }
  l->child = l->column_flow;
  l->child_used_start = l->child_used_end = l->child_margin_start = l->child_margin_end = zero;
  for (size_t i = 0; i < m->feed.count; i++) {
    const GLAY_LayoutResult * res = m->feed.held[i];
    const GLAY_Fragment * f = glay_layout_result_fragment(res);
    const GLAY_LogicalSize size = glay_fragment_size_in(f, &l->flow);
    const GLAY_Baselines lines = glay_fragment_baselines(f);
    const GLAY_BaselineSource source = glay__fragment_baseline_source(f);
    const size_t k = i < columns ? i : columns - 1; /* what forced breaks divide in the last column there may be is one under another */
    GLAY_LogicalOffset at = origin;
    at.inline_offset = glay_unit_add(at.inline_offset, glay_unit_from_raw(column_start(m, k) + (int64_t)k * between + lead, &l->clamped), &l->clamped);
    if (i < columns) {
      stacked = zero;
    }
    at.block_offset = glay_unit_add(at.block_offset, stacked, &l->clamped);
    stacked = glay_unit_add(stacked, size.block_size, &l->clamped);
    const GLAY_ColumnNotes * notes = notes_of(m, i);
    high = glay_unit_max_of(high, glay_unit_add(stacked, notes_extent(m, i), &l->clamped));
    high = glay_unit_max_of(high, notes ? notes->float_tall : zero);
    const GLAY_LogicalOffset column = at;
    if (notes) {
      at.block_offset = glay_unit_add(at.block_offset, glay_unit_add(notes->float_top, notes->top ? notes->extent : zero, &l->clamped), &l->clamped);
    }
    l->clamped = l->clamped || glay_layout_result_clamped(res);
    if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK ||
        (r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), at, error)) != GLAY_OK ||
        (r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, false, false, error)) != GLAY_OK ||
        (r = glay__block_oof_from_child(l, res, error)) != GLAY_OK) {
      return r;
    }
    glay__block_inflow_reach(l, glay_unit_add(at.inline_offset, size.inline_size, &l->clamped), glay_unit_add(at.block_offset, size.block_size, &l->clamped));
    if (notes && (r = floats_place(l, m, notes, column, size.block_size, error)) != GLAY_OK) {
      return r;
    }
    if (notes && notes->area) {
      const GLAY_LogicalSize area = glay_fragment_size_in(notes->area, &l->flow);
      GLAY_LogicalOffset to = {glay_unit_add(column.inline_offset, notes->at.inline_offset, &l->clamped),
          glay_unit_add(column.block_offset, notes->at.block_offset, &l->clamped)};
      if ((r = glay_fragment_builder_add_child(l->builder, notes->area, to, error)) != GLAY_OK ||
          (r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, false, false, error)) != GLAY_OK) {
        return r;
      }
      glay__block_inflow_reach(l, glay_unit_add(to.inline_offset, area.inline_size, &l->clamped), glay_unit_add(to.block_offset, area.block_size, &l->clamped));
    }
    for (size_t k2 = 0; notes && k2 < notes->refusal_count; k2++) {
      if ((r = glay__block_refusal_add(l->allocator, l, l->box, notes->refusals[k2].feature, notes->refusals[k2].step, error)) != GLAY_OK) {
        return r;
      }
    }    /* CSS Box Alignment 3, 9.1: the highest first baseline of the columns, and the lowest last one. */
    if (lines.has_first) {
      const GLAY_Unit first = glay_unit_add(at.block_offset, lines.first, &l->clamped);
      if (!l->baselines.has_first || glay_unit_cmp(first, l->baselines.first) < 0) {
        l->baselines.has_first = true;
        l->baselines.first = first;
        l->baseline_source.first = source.first;
      }
    }
    if (lines.has_last) {
      const GLAY_Unit last = glay_unit_add(at.block_offset, lines.last, &l->clamped);
      if (!l->baselines.has_last || glay_unit_cmp(last, l->baselines.last) > 0) {
        l->baselines.has_last = true;
        l->baselines.last = last;
        l->baseline_source.last = source.last;
      }
    }
  }
  for (size_t i = m->feed.count; i < m->feed.count + m->alone; i++) { /* columns of footnotes alone, each as high as the others */
    const GLAY_ColumnNotes * notes = notes_of(m, i);
    if (notes) {
      GLAY_LogicalOffset column = origin;
      column.inline_offset = glay_unit_add(column.inline_offset, glay_unit_from_raw(column_start(m, i) + (int64_t)i * between + lead, &l->clamped), &l->clamped);
      if ((r = floats_place(l, m, notes, column, zero, error)) != GLAY_OK) {
        return r;
      }
      high = glay_unit_max_of(high, m->height);
    }
    if (!notes || !notes->area) {
      for (size_t k2 = 0; notes && k2 < notes->refusal_count; k2++) {
        if ((r = glay__block_refusal_add(l->allocator, l, l->box, notes->refusals[k2].feature, notes->refusals[k2].step, error)) != GLAY_OK) {
          return r;
        }
      }
      continue;
    }
    const GLAY_LogicalSize area = glay_fragment_size_in(notes->area, &l->flow);
    GLAY_LogicalOffset to = {glay_unit_add(origin.inline_offset, glay_unit_from_raw(column_start(m, i) + (int64_t)i * between + lead, &l->clamped), &l->clamped),
        origin.block_offset};
    to.inline_offset = glay_unit_add(to.inline_offset, notes->at.inline_offset, &l->clamped);
    to.block_offset = glay_unit_add(to.block_offset, notes->at.block_offset, &l->clamped);
    if ((r = glay_fragment_builder_add_child(l->builder, notes->area, to, error)) != GLAY_OK ||
        (r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, false, false, error)) != GLAY_OK) {
      return r;
    }
    glay__block_inflow_reach(l, glay_unit_add(to.inline_offset, area.inline_size, &l->clamped), glay_unit_add(to.block_offset, area.block_size, &l->clamped));
    for (size_t k2 = 0; k2 < notes->refusal_count; k2++) {
      if ((r = glay__block_refusal_add(l->allocator, l, l->box, notes->refusals[k2].feature, notes->refusals[k2].step, error)) != GLAY_OK) {
        return r;
      }
    }
    high = glay_unit_max_of(high, m->height);
  }
  if (m->feed.count) { /* what the last column left goes on: in the row under, or at the next page */
    const size_t at = m->feed.count + m->alone - 1;
    if (at < m->noted_cap) {
      glay__column_rest_move(&m->carried, &m->noted[at].rest);
    }
    glay_fragment_unref(m->last_fed);
    m->last_fed = glay_fragment_ref((GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(m->feed.held[m->feed.count - 1])));
  }
  if (m->balanced || (m->spanned && glay_unit_to_raw(m->tallest))) {
    /* What margins and gaps lost at the breaks is left at the end of the columns, and what overflows a box in them is in them. */
    high = glay_unit_max_of(high, m->height);
  }
  else if (glay__multicol_on(l->data->props, style)) {
    /* "Out-of-flow descendants of a multi-column container do affect ... the block-size of the multi-column container", and what
       overflows a box in the columns does in both browsers: also of a box that ended in an earlier fragmentainer (Chromium). */
    for (size_t i = 0; i < m->feed.count; i++) {
      GLAY_Unit reach;
      if ((r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), true, m, &reach, NULL, error)) != GLAY_OK) {
        return r;
      }
      high = glay_unit_max_of(high, m->limited ? glay_unit_min_of(reach, m->height) : reach);
      if (notes_of(m, i) && m->limited) {
        high = glay_unit_max_of(high, m->height); /* the footnotes are at the column's foot, where it ends */
      }
    }
  }
  if (last && m->kept) {
    /* "If there is not enough content to fill a row of columns at the set size, empty space is left." After what spans the columns there is no other
       row for nothing, and that overflows the last one where it ends in the gap under it. */
    const int64_t top = glay_unit_to_raw(m->top), pos = glay_unit_to_raw(l->pos);
    if (m->spanned && m->feed.count == 1 && !glay__feed_token(&m->feed) && !glay_unit_to_raw(high) && top == m->row_top && top > 0) {
      l->child = NULL;
      l->pos = glay_unit_from_raw(pos < top ? top - m->row_gap : pos, &l->clamped);
      memset(&l->strut, 0, sizeof l->strut);
      return GLAY_OK;
    }
    high = glay_unit_from_raw(m->row_top + m->high - top, &l->clamped);
  }
  else if (!last && m->capped) {
    high = glay_unit_min_of(high, m->height); /* what no break divides overflows columns that the container lets be no higher (Chromium) */
  }
  if (l->brk.on && !l->brk.within.endless && (m->kept || (m->feed.count <= columns && high_by_content(l, style)))) {
    /* What no break divides and has no room in the outer fragmentainer overflows the columns, and they are no higher for it; nor is a row of a set height. */
    high = glay_unit_min_of(high, glay_unit_max_of(glay_unit_sub(glay__block_break_left(l), m->top, &l->clamped), zero));
  }
  l->child = NULL;
  if (last && l->trim_end && m->spanned && m->feed.count == 1 && !glay__feed_token(&m->feed) && !glay_unit_to_raw(high) &&
      !glay_fragment_child_count(glay_layout_result_fragment(m->feed.held[0]))) {
    return GLAY_OK; /* what spans the columns is the last thing there is, and its margin the one that is trimmed */
  }
  if (empty) {
    return GLAY_OK; /* the margins of what spans the columns before and after it adjoin */
  }
  l->pos = glay_unit_add(m->top, high, &l->clamped);
  memset(&l->strut, 0, sizeof l->strut);
  l->placed = true;
  l->leading = false;
  l->brk.trims = false; /* what follows the row is not at the fragmentainer's start, wherever the row began */
  if (glay__gaps_wanted(l->data->props, style)) {
    if (last && l->content_block.kind == GLAY_SIZE_DEFINITE && !l->cell && !m->kept) {
      /* The columns of the last row are as high as the container is, in this fragmentainer. */
      GLAY_Unit rest = glay_unit_sub(l->content_block.value, m->top, &l->clamped);
      if (l->brk.on && !l->brk.within.endless) {
        rest = glay_unit_min_of(rest, glay_unit_sub(glay__block_break_left(l), m->top, &l->clamped));
      }
      high = glay_unit_max_of(rest, high);
    }
    return !glay_unit_to_raw(high) && !m->wraps ? GLAY_OK
        : row_note(l, m,
              (GLAY_ColumnRow){.along = {origin.block_offset, glay_unit_add(origin.block_offset, high, &l->clamped)}, .lead = lead, .between = between, .columns = columns + m->alone},
              error);
  }
  return GLAY_OK;
}

/* ---- in a fragmentainer of an outer context ---- */

/* The next box in which the container goes on besides its columns: the rest of those that span the columns, which are in order, and the last of
   which may be before the flow goes on. Whether there is one: it is the container's child then. */
static bool spanner_resume(BlockLocal * l, GLAY_Multicol * m) {
  const GLAY_BreakToken * t = l->brk.from;
  for (; t && l->brk.at < glay_break_token_child_count(t); l->brk.at++) {
    const GLAY_BreakToken * k = glay_break_token_child(t, l->brk.at);
    if (glay_break_token_box(k) != l->column_flow) {
      m->spanning = true;
      m->slice = glay_break_token_ended(k);
      l->child = glay_break_token_box(k);
      glay__block_break_at(l);
      return true;
    }
  }
  return false;
}

/* Where the container goes on, after the fragmentainers before this one. */
static GLAY_Result outside_resume(BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_BreakToken * t = l->brk.from;
  MulticolBreakData was;
  size_t size;
  const void * data = glay_break_token_data(t, &size);
  m->over = size == sizeof(BlockBreakData);
  if (m->over) {
    spanner_resume(l, m); /* (its columns do not) */
    return GLAY_OK;
  }
  if (size != sizeof was) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A multi-column container was resumed from another mode's break token", NULL);
  }
  memcpy(&was, data, sizeof was);
  m->spanned = was.spanned != 0;
  m->follows = was.follows != 0;
  m->lines = was.lines;
  m->row_top = -was.used;
  m->high = was.high;
  m->gap_count = was.row_gaps;
  for (size_t i = 0; was.begun && i < glay_break_token_child_count(t); i++) {
    const GLAY_BreakToken * k = glay_break_token_child(t, i);
    if (glay_break_token_box(k) == l->column_flow) {
      m->from = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(k));
    }
  }
  spanner_resume(l, m);
  return GLAY_OK;
}

/* Whether `t` is what is left of a positioned box, where rows have a set height: in an outer context it takes one row of each fragmentainer, as
   high as any there has room to be, and makes no others (Chromium). */
static bool rest_takes_row(const GLAY_Multicol * m, const GLAY_BreakToken * t) {
  return m->kept && t && glay_break_token_positioned(t);
}

/* The height the row may have in what is left of the outer fragmentainer. `*stops`: it is not in this one. */
static void outside_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * stops) {
  const GLAY_BreakPoint * at = glay_step_space(step)->stop_at;
  if (!l->brk.within.endless) {
    const GLAY_Unit left = glay_unit_max_of(glay_unit_sub(glay__block_break_left(l), m->top, &l->clamped), glay_unit_zero());
    m->bounded = !m->limited || glay_unit_cmp(left, m->height) < 0;
    if (m->bounded) {
      m->height = left;
      m->limited = m->filling = true;
      m->trial = (l->brk.placed || !l->brk.from) && glay_unit_cmp(left, glay_unit_zero()) == 0; /* (or none below the container's start edges) */
    }
  }
  if (at && glay_break_point_box(at) == l->box && glay_break_point_place(at) == GLAY_BREAK_BEFORE_CHILD && glay_break_point_index(at) == l->brk.index) {
    /* A better break than a poor one in the row was not to be had, if it is the first (row_judge()). */
    m->ruled = !l->brk.placed;
    *stops = *stops || l->brk.placed;
  }
}

/* A column was laid out in what is left of the outer fragmentainer. Where it breaks against a rule, or holds an undivided box taller than
   itself, and the next fragmentainer would have more room, the flow goes on there: "a break before it", as anywhere. The first column has none
   before it in the row, so the row does, and where nothing is above that the container (`*moves`). A later one is asked for again without it:
   what is beside it goes on in the row, up to the used count of columns, as flows beside each other break apart from each other (Chromium;
   Firefox moves the container). Where that is no answer the row ends before the column. Once a row has such a break, for want of a
   better one, another that is no worse does not end it (Chromium). */
static GLAY_Result row_judge(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * stops, bool * moves, GLAY_Error * error) {
  const GLAY_LayoutResult * res = m->feed.held[m->feed.count - 1];
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_BreakToken * t = glay__feed_token(&m->feed);
  const bool ruled = t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_ROOM && o->break_appeal != GLAY_BREAK_APPEAL_WIDOWS &&
      glay__break_better(m->poorest, o->break_appeal); /* (too few `widows` alone are borne, as in balanced columns: both browsers) */
  bool tall = glay_unit_cmp(o->tallest_unbreakable, m->height) > 0, rides = false;
  *stops = *moves = false;
  if (tall || (ruled && m->yields)) {
    /* (It may be what the next column begins with, or what a rule alone keeps together, lines say, and is broken against it.) */
    GLAY_Unit reach;
    const GLAY_Result r = reach_of(l, glay_layout_result_fragment(res), false, m, &reach, &rides, error);
    if (r != GLAY_OK) {
      return r;
    }
    tall = tall && glay_unit_cmp(reach, m->height) > 0;
  }
  if (!tall && !ruled) {
    return GLAY_OK;
  }
  l->brk.exact = true;
  if (rides && m->yields && (l->brk.placed || glay__block_break_may_move(glay_step_space(step), l))) {
    /* No break is as good before a float, or a row of a grid that has begun, at the start of a column: the one before this row is better, or
       before the container (both browsers; before anything else Chromium takes the break in the row). */
    *stops = l->brk.placed;
    l->brk.push = *moves = !*stops;
  }
  else if (m->feed.count > 1) {
    if (glay_unit_cmp(m->height, l->brk.within.block_size) < 0) {
      glay__feed_keep(&m->feed, m->feed.count - 1);
      m->stops = m->yields;
      m->yields = true;
    }
  }
  else if (l->brk.placed) {
    *stops = true;
  }
  else if (glay__block_break_may_move(glay_step_space(step), l) && (tall || !m->ruled)) {
    if (!tall) {
      glay__block_break_passed(l, 0, o->break_appeal, NULL); /* what it would be here, for a box around it that has no better break before this one */
    }
    l->brk.push = *moves = true;
  }
  else if (ruled) {
    m->poorest = o->break_appeal;
  }
  return GLAY_OK;
}

/* The columns of a row are placed: what they say of breaks, and, unless a box that spans the columns comes `next`, what of the flow is left for
   the next fragmentainer. `*stops`: some is. */
static GLAY_Result outside_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, const GLAY_Box * next, bool * stops, GLAY_Error * error) {
  const GLAY_BreakToken * t = next || discards_rest(l, m) ? NULL : glay__feed_token(&m->feed);
  const uint8_t forced = forced_outside(l, m);
  GLAY_BreakAppeal appeal = GLAY_BREAK_APPEAL_PERFECT;
  BlockBreak * b = &l->brk;
  bool goes_on, rest;
  m->bounded = m->bounded || (!b->within.endless && rest_takes_row(m, t));
  goes_on = t && (m->bounded || forced);
  rest = goes_on && glay_break_token_positioned(t); /* the container ends here, and is not what goes on */
  for (size_t i = 0; i < m->feed.count; i++) {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(m->feed.held[i]);
    b->tallest = glay_unit_max_of(b->tallest, o->tallest_unbreakable);
    b->trims_breaks = b->trims_breaks || o->trims_breaks;
    if (goes_on && !rest) {
      appeal = o->break_appeal < appeal ? o->break_appeal : appeal;
      b->cut_anywhere = b->cut_anywhere || o->cut_anywhere;
      b->avoided = b->avoided || o->avoided;
      b->few_widows = b->few_widows || o->few_widows;
      if (o->has_shortage) {
        glay__block_break_short(l, o->shortage);
      }
    }
  }
  if (b->placed) {
    glay__block_break_passed(l, b->index, GLAY_BREAK_APPEAL_PERFECT, NULL); /* between it and what spans the columns above it */
  }
  b->placed = true;
  b->before = l->column_flow;
  b->index++;
  b->exact = b->exact || next || m->from || (m->bounded && !m->balanced);
  if (rest) {
    l->multicol_goes_on.begun = true;
    l->multicol_goes_on.follows = l->multicol->follows;
    l->multicol_goes_on.used = 0;
    l->multicol_goes_on.high = m->high;
    l->multicol_goes_on.row_gaps = m->gap_count;
    b->mode_data = &l->multicol_goes_on;
    b->mode_size = sizeof l->multicol_goes_on;
    return glay__block_break_beside(l, t, error);
  }
  *stops = goes_on;
  return goes_on ? outside_stop(step, l, t, appeal, forced ? wish_outside(glay_break_token_wish(t)) : (GLAY_BreakWish){0, 0, 0}, error) : GLAY_OK;
}

/* ---- the rows ---- */

/* The flow has ended, or the row of it: whether columns are to be laid out again for positioned boxes that begin in an earlier one than could
   say where. Those of a containing block that began in an earlier row are for the container to be laid out again, and once an earlier
   fragment of it is there for whoever lays that out. (What is counted is the fragments of the containing block, which a container in these
   columns may divide into more than there are of them.) */
static GLAY_Result placed_again(const GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  size_t from = SIZE_MAX;
  for (size_t i = 0; i < m->feed.count; i++) {
    const size_t back = glay__placed_back(glay_layout_result_outputs(m->feed.held[i])->placed);
    size_t row = SIZE_MAX;
    GLAY_Result r = GLAY_OK;
    if (back <= i) {
      r = glay__fragmentainer_placed(l->allocator, m->feed.held[i], i, &m->feed.placed, &from, error);
    }
    else if (!l->brk.from) {
      if (!l->columns_placed) {
        l->columns_placed = glay__placed_ref(glay_step_space(step)->placed); /* (beside what the flow around has found) */
      }
      r = glay__fragmentainer_placed(l->allocator, m->feed.held[i], i, &l->columns_placed, &row, error);
      l->columns_again = true;
    }
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (!l->columns_again) {
    glay__feed_keep(&m->feed, from);
  }
  return GLAY_OK;
}

GLAY_BreakWish glay__multicol_wish(const BlockLocal * l) {
  return l->multicol ? l->multicol->wish : (GLAY_BreakWish){0, 0, 0};
}

/* Everything that is in this fragment of the container is placed. */
static GLAY_Result content_end(BlockLocal * l, GLAY_Multicol * m, const GLAY_Limits * limits, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  GLAY_Result r = GLAY_OK;
  l->child = NULL;
  l->placed = true;
  l->leading = false;
  if (m->carried.count && m->last_fed && l->data->column_notes && (r = glay__column_rest_out(l->data->column_notes, m->last_fed, &m->carried, error)) != GLAY_OK) {
    return r;
  }
  l->columns_used = glay__multicol_on(l->data->props, style) ? m->count : 0;
  l->multicol_goes_on.lines = m->lines;
  if (m->lines != UINT32_MAX && m->feed.count) {
    const uint32_t left = glay_layout_result_outputs(m->feed.held[m->feed.count - 1])->clamp.lines;
    l->multicol_goes_on.lines = left ? left : 1; /* (only a flow beside the lines may go on after the last of them) */
  }
  if (!m->over && glay__gaps_wanted(l->data->props, style)) {
    GLAY_FragmentGaps * gaps = NULL;
    const GLAY_Unit inline_start = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    const uint64_t most = limits->max_columns;
    if ((r = glay__gaps_columns(l->allocator, m->rows, m->row_count, m->count < most ? (size_t)m->count : (size_t)most,
             (GLAY_GapSpan){inline_start, glay_unit_add(inline_start, l->content_inline, &l->clamped)}, (size_t)m->gap_count, gap_where, l, limits->max_grid_cells,
             &gaps, error)) == GLAY_OK) {
      glay__fragment_builder_set_gaps(l->builder, gaps);
    }
  }
  if (r == GLAY_OK) {
    glay__multicol_free(l->allocator, m);
    l->multicol = NULL;
  }
  return r;
}

/* Begin the row of columns that `from` begins, under what is placed. `*stops`: it is not in this fragmentainer, nor is anything after it. */
static GLAY_Result row_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * stops, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const bool columns = glay__multicol_on(props, style);
  *stops = false;
  glay__feed_drop(&m->feed);
  m->alone = 0;
  m->feed.from = m->from;
  m->above_count = 0;
  l->allocator->free_fn(l->allocator->ctx, (void *)m->above);
  m->above = NULL;
  if (m->spanned && m->from) {
    const GLAY_Result r = above_read(l, m, m->from, NULL, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  m->finding = m->balanced = m->capped = m->trying = m->passed_avoided = m->bounded = m->filling = m->stops = m->ruled = m->yields = m->trial = m->marked = m->cut = m->filled = false;
  m->passed_short = 0;
  m->breaks = 0;
  m->poorest = GLAY_BREAK_APPEAL_PERFECT;
  m->tallest = glay_unit_zero();
  m->top = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
  if (!m->below) {
    m->spanner = columns ? spanner_after(props, l->column_flow, m->from, m->spanned) : NULL; /* (else it is still to come) */
  }
  /* (Of a box that has ended only what overflows it is left, in columns as high as there is room for.) */
  m->limited = !(l->brk.from && glay_break_token_ended(l->brk.from)) && glay__block_height_limit(l, &m->height);
  if (m->kept) {
    int64_t top = glay_unit_to_raw(m->top);
    row_find(l, m, &top, false);
    m->top = glay_unit_from_raw(top, &l->clamped);
    m->height = glay_unit_from_raw(m->row_top + m->high - top, &l->clamped);
    m->limited = true;
  }
  else if (m->limited && !m->wraps) {
    m->height = glay_unit_max_of(glay_unit_sub(m->height, m->top, &l->clamped), glay_unit_zero());
  }
  if (l->brk.on) {
    if (m->below && m->kept && !l->brk.within.endless && glay_unit_cmp(glay_unit_sub(glay__block_break_left(l), m->top, &l->clamped), m->height) < 0) {
      /* A row under another one that has no room is the next fragmentainer's. (The first one, and one under what spans the columns, begins here.) */
      glay__block_break_short(l, glay_unit_sub(glay_unit_add(m->top, m->height, &l->clamped), glay__block_break_left(l), &l->clamped));
      l->pos = glay_unit_min_of(l->pos, glay__block_break_left(l)); /* (nor has what is left of the gap above it) */
      *stops = true;
    }
    else {
      outside_begin(step, l, m, stops);
    }
    if (*stops) {
      return outside_stop(step, l, m->from, GLAY_BREAK_APPEAL_PERFECT, (GLAY_BreakWish){0, 0, 0}, error);
    }
  }
  /* (`continue: discard` alone makes no columns, which `column-fill` is of.) A row that something under it ends is balanced whatever that is: "the
     content that precedes it is balanced". */
  m->balanced = columns && (m->spanner || !glay__is_keyword(gmark_css_computed_root(style, props->column_fill), "auto") ||
      (l->brk.on && l->brk.within.endless && !l->brk.within.unforced && !m->limited)); /* (what a balanced context around it is to share out: with
      an end they would fill it. Where nothing goes on after it there is nothing to share.) */
  if (l->brk.from && glay_break_token_ended(l->brk.from)) {
    m->balanced = false; /* only what is positioned is left */
  }
  if (m->bounded) {
    /* (`filling`) */
  }
  else if (m->wraps && m->kept) {
    m->filling = true;
  }
  else if (m->balanced) {
    m->capped = m->limited;
    m->most = m->height;
    m->limited = false;
    m->finding = true;
  }
  else if (!m->kept && !(l->brk.on && !l->brk.within.endless) && (!m->limited || l->content_block.kind != GLAY_SIZE_DEFINITE) &&
      (m->from || m->lines != UINT32_MAX || forced_in_columns(l, columns))) {
    /* CSS Multi-column 1, 7: columns of an automatic height are as high as what is in them needs, and the forced breaks say what is. In a
       fragmentainer of a context around, they are as high as there is room for, to the page's end or a `max-height`, once there is a second one
       (both browsers). */
    m->finding = true;
  }
  return GLAY_OK;
}

/* The row is whole and placed, and the flow goes on from `t`: in another row, under it. */
static GLAY_Result row_next(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, const GLAY_BreakToken * t, bool * more, GLAY_Error * error) {
  bool stops;
  GLAY_BreakToken * own = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
  m->before += m->feed.count;
  glay__feed_drop(&m->feed);
  glay_break_token_unref(m->from);
  m->from = own;
  m->spanned = false;
  m->below = true;
  if (m->kept) {
    m->row_top += m->high + m->row_gap;
    gap_note(l, m, m->row_top - m->row_gap, m->row_top);
    l->pos = glay_unit_from_raw(m->row_top, &l->clamped);
  }
  else {
    const int64_t end = glay_unit_to_raw(l->pos);
    gap_note(l, m, end, end + m->row_gap);
    l->pos = glay_unit_from_raw(end + m->row_gap, &l->clamped);
  }
  const GLAY_Result r = row_begin(step, l, m, &stops, error);
  *more = r == GLAY_OK && !stops;
  return r == GLAY_OK && stops ? content_end(l, m, glay_step_limits(step), error) : r;
}

/* The row is whole: place it, and go on to what spans the columns under it, which is the container's child then, or to the row under it
   (`*more`), or end. */
static GLAY_Result row_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * more, GLAY_Error * error) {
  const GLAY_BreakToken * t = glay__feed_token(&m->feed);
  const GLAY_Box * next = spanner_next(t);
  bool stops = false, parts;
  const bool empty = row_empty(m, &parts);
  GLAY_Result r = next || !t ? columns_alone(step, l, m, error) : GLAY_OK;
  r = r != GLAY_OK ? r : columns_place(step, l, m, !next, error);
  if (r != GLAY_OK || (l->brk.on && !empty && (r = outside_end(step, l, m, next, &stops, error)) != GLAY_OK)) {
    return r;
  }
  if (!next && !stops && t && m->wraps && !m->bounded && !discards_rest(l, m)) {
    return row_next(step, l, m, t, more, error);
  }
  if (!next || stops) {
    return content_end(l, m, glay_step_limits(step), error);
  }
  m->below = false;
  m->wish = wish_outside(glay_break_token_wish(t));
  t = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
  glay__feed_drop(&m->feed);
  glay_break_token_unref(m->from);
  m->from = (GLAY_BreakToken *)glay__mutable(t);
  m->spanned = false;
  m->spanning = true;
  l->child = next;
  l->child_sized = false;
  return GLAY_OK;
}

bool glay__multicol_spanner_moves(BlockLocal * l, const GLAY_LayoutResult * res) {
  GLAY_Multicol * m = l->multicol;
  int64_t at = glay_unit_to_raw(l->pos);
  if (!m || !m->spanning || !m->kept || !m->wraps) {
    return false;
  }
  row_find(l, m, &at, true);
  if (at == glay_unit_to_raw(l->pos)) {
    GLAY_MarginStrut before = l->strut;
    glay_margin_strut_append(&before, l->child_margin_start);
    const int64_t size = glay_unit_to_raw(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).block_size);
    if (at == m->row_top || at + glay_unit_to_raw(glay_margin_strut_sum(&before)) + size <= m->row_top + m->high) {
      return false;
    }
    m->row_top += m->high + m->row_gap;
    gap_note(l, m, at, m->row_top);
  }
  if (l->brk.on && !l->brk.within.endless && glay_unit_to_raw(glay__block_break_left(l)) < m->row_top + m->high) {
    glay__block_break_short(l, glay_unit_from_raw(m->row_top + m->high - glay_unit_to_raw(glay__block_break_left(l)), &l->clamped));
    m->leaves = true;
    l->child = NULL;
    return true;
  }
  l->pos = glay_unit_from_raw(m->row_top, &l->clamped);
  memset(&l->strut, 0, sizeof l->strut);
  return true;
}

/* The box that spans the columns is placed, or as much of it as there is room for. `*stops`: the rest, or what follows it, is for the next fragmentainer. */
static GLAY_Result spanner_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * stops, GLAY_Error * error) {
  const bool slice = m->slice;
  if (m->leaves) {
    *stops = true;
    m->spanning = false;
    return outside_stop(step, l, m->from, GLAY_BREAK_APPEAL_PERFECT, (GLAY_BreakWish){0, 0, 0}, error);
  }
  m->spanning = m->slice = false;
  if (slice) {
    if (!spanner_resume(l, m)) {
      l->pos = l->brk.after;
      *stops = m->over;
    }
    return GLAY_OK;
  }
  *stops = l->brk.on && l->brk.stopped;
  if (glay__gaps_wanted(l->data->props, glay__block_style_of(l->box))) {
    const GLAY_Unit start = glay__block_content_block_start(l);
    const GLAY_GapSpan along = {m->row_count ? m->rows[m->row_count - 1].along.end : start, glay_unit_add(start, l->pos, &l->clamped)};
    const GLAY_Result r = row_note(l, m, (GLAY_ColumnRow){.along = along, .spanner = true}, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (!*stops) {
    m->spanned = m->follows = true;
    return GLAY_OK;
  }
  l->multicol_goes_on.begun = true;
  l->multicol_goes_on.follows = l->multicol->follows;
  l->multicol_goes_on.spanned = false;
  l->multicol_goes_on.used = 0;
  l->multicol_goes_on.high = l->multicol->high;
  l->multicol_goes_on.row_gaps = l->multicol->gap_count;
  l->brk.mode_data = &l->multicol_goes_on;
  l->brk.mode_size = sizeof l->multicol_goes_on;
  return glay__block_break_beside(l, m->from, error);
}

GLAY_Result glay__multicol_content(GLAY_ModeStep * step, BlockLocal * l, bool * asked, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_Multicol * m = l->multicol;
  bool stops = false;
  GLAY_Result r;
  if (!m) {
    if (!(m = l->multicol = (GLAY_Multicol *)a->calloc_fn(a->ctx, 1, sizeof *m))) {
      return multicol_oom(error);
    }
    if ((r = columns_find(l, m, error)) != GLAY_OK || (l->brk.from && (r = outside_resume(l, m, error)) != GLAY_OK)) {
      return r;
    }
    m->discards = glay__continue_discard(l->data->props, glay__block_style_of(l->box));
    m->lines = m->lines ? m->lines : UINT32_MAX; /* (what those before this fragment left of them) */
    if (m->discards && !l->brk.from && !glay__multicol_on(l->data->props, glay__block_style_of(l->box))) {
      /* ("'max-lines' has no effect when applied to multi-column containers".) */
      bool automatic;
      glay__max_lines(l->data->props, glay__block_style_of(l->box), &m->lines, &automatic);
      m->lines = m->lines ? m->lines : UINT32_MAX;
    }
    if (m->spanning) {
      return GLAY_OK;
    }
    if (m->over) {
      l->pos = glay_unit_zero(); /* nothing is left */
      return content_end(l, m, glay_step_limits(step), error);
    }
    r = row_begin(step, l, m, &stops, error);
  }
  else if (m->spanning) {
    if ((r = spanner_end(step, l, m, &stops, error)) == GLAY_OK && !stops && !m->spanning) {
      r = row_begin(step, l, m, &stops, error);
    }
    if (r == GLAY_OK && m->spanning) {
      return GLAY_OK;
    }
  }
  else {
    r = column_take(l, m, glay_step_child_layout(step), error);
    if (r == GLAY_OK && m->feed.count && !m->feed.again) {
      bool again = false;
      if ((r = column_noted(step, l, m, &again, error)) == GLAY_OK && again) {
        *asked = true;
        return column_ask(step, l, m, error);
      }
    }
  }
  if (r != GLAY_OK || stops) {
    return r != GLAY_OK ? r : content_end(l, m, glay_step_limits(step), error);
  }
  if (m->trial && m->feed.count && !m->feed.again) {
    const GLAY_Fragment * f = glay_layout_result_fragment(m->feed.held[0]);
    m->trial = false;
    if (glay_unit_to_raw(glay_fragment_size(f).block_size) || !row_ended(l, m)) {
      glay__feed_drop(&m->feed);
      if ((r = outside_stop(step, l, m->from, GLAY_BREAK_APPEAL_PERFECT, (GLAY_BreakWish){0, 0, 0}, error)) != GLAY_OK) {
        return r;
      }
      return content_end(l, m, glay_step_limits(step), error);
    }
  }
  if (mark_wanted(l, m)) {
    m->marked = true;
    glay__feed_keep(&m->feed, m->feed.count - 1);
  }
  if (m->filling && m->feed.count && !m->feed.again) {
    bool moves;
    if (!m->bounded) {
      stops = moves = false; /* (the row under it is no other place for what has no room in it) */
    }
    else if ((r = row_judge(step, l, m, &stops, &moves, error)) != GLAY_OK) {
      return r;
    }
    if (moves) {
      glay__multicol_free(a, m);
      l->multicol = NULL;
      return GLAY_OK;
    }
    if (stops) {
      r = outside_stop(step, l, m->from, GLAY_BREAK_APPEAL_PERFECT, (GLAY_BreakWish){0, 0, 0}, error);
      return r != GLAY_OK ? r : content_end(l, m, glay_step_limits(step), error);
    }
    if (flow_ended(l, m)) {
      m->filling = false;
      const bool cut = !m->stops && discards_rest(l, m);
      const GLAY_BreakToken * t = glay__feed_token(&m->feed);
      if (m->wraps && t && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED && breaks_in(m) == m->feed.count) {
        m->breaks = m->feed.count; /* (a row that forced breaks alone divide is balanced, as the last one is: Chromium) */
      }
      if (m->balanced && !m->stops && (cut || row_ended(l, m))) {
        m->capped = m->finding = m->filled = true;
        m->most = m->height;
        m->limited = false;
        glay__feed_drop(&m->feed);
      }
      else if (cut && l->content_block.kind != GLAY_SIZE_DEFINITE) {
        m->finding = true; /* the container ends with it, as high as it is */
        glay__feed_drop(&m->feed);
      }
    }
  }
  if (m->finding && flow_ended(l, m) && ((r = placed_again(step, l, m, error)) != GLAY_OK || l->columns_again)) {
    return r; /* what is positioned counts */
  }
  if (m->balanced && m->finding && flow_ended(l, m)) {
    if ((r = balance_begin(step, l, m, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (m->trying && m->feed.count && !m->feed.again) {
    bool again;
    if ((r = balance_judge(step, l, m, &again, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (m->finding && flow_ended(l, m)) {
    const bool columns = glay__multicol_on(l->data->props, glay__block_style_of(l->box)); /* (else a box with `continue: discard`) */
    for (size_t i = 0; i < m->feed.count; i++) {
      GLAY_Unit reach;
      if ((r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), columns, m, &reach, NULL, error)) != GLAY_OK) {
        return r;
      }
      m->tallest = glay_unit_max_of(m->tallest, glay_unit_add(reach, notes_extent(m, i), &l->clamped));
    }
    if (m->limited && glay_unit_cmp(m->height, m->tallest) < 0) {
      m->marked = false; /* the content may end elsewhere */
    }
    m->height = m->limited ? glay_unit_min_of(m->height, m->tallest) : m->tallest;
    m->limited = true;
    m->finding = false;
    glay__feed_drop(&m->feed);
  }
  if (mark_wanted(l, m)) {
    m->marked = true;
    glay__feed_keep(&m->feed, m->feed.count - 1);
  }
  if (m->bounded && !m->cut && !m->finding && !m->filling && !m->trying && !m->stops && flow_ended(l, m) && discards_rest(l, m)) {
    m->cut = true;
    glay__feed_keep(&m->feed, m->feed.count - 1);
  }
  if (m->limited && !m->finding && !m->filling && flow_ended(l, m) && ((r = placed_again(step, l, m, error)) != GLAY_OK || l->columns_again)) {
    return r;
  }
  if (flow_ended(l, m)) {
    bool more = false;
    if ((r = row_end(step, l, m, &more, error)) != GLAY_OK || !more) {
      return r;
    }
  }
  *asked = true;
  return column_ask(step, l, m, error);
}

/* ---- the measure ---- */

GLAY_Result glay__multicol_sizes(BlockLocal * l, GLAY_Error * error) {
  /* Neither draft says what these are (CSS Multi-column 1 leaves it to CSS Sizing 3, which leaves it open): what both pinned browsers do. */
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_Intrinsic own = l->acc;
  if (!glay__multicol_on(props, style)) {
    return GLAY_OK; /* "this content is taken into account": all of it (CSS Overflow 4, `continue: discard`) */
  }
  const uint64_t given = count_of(props, style);
  const int64_t count = given ? (int64_t)given : 1;
  GLAY_Unit gap, width;
  bool has;
  GLAY_Result r;
  if ((r = gap_of(props, style, NULL, &gap, &l->clamped, error)) != GLAY_OK ||
      (r = width_of(props, style, &has, &width, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  const int64_t gaps = (count - 1) * glay_unit_to_raw(gap);
  const int64_t least = glay_unit_to_raw(own.min_content), most = glay_unit_to_raw(glay_unit_max_of(own.max_content, width));
  const int64_t sums[2] = {least > (INT64_MAX - gaps) / count ? INT64_MAX : least * count + gaps, most > (INT64_MAX - gaps) / count ? INT64_MAX : most * count + gaps};
  l->acc.min_content = has ? glay_unit_min_of(width, own.min_content) : glay_unit_from_raw(sums[0], &l->clamped);
  l->acc.max_content = glay_unit_from_raw(sums[1], &l->clamped);
  return GLAY_OK;
}
