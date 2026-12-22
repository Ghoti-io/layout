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
 * The block formatting context (design.md §12): a block container whose children are block-level boxes in
 * normal flow, and the initial containing block that holds the root element's box.
 *
 * **The parent places; the child sizes its block axis.** A parent solves each child's inline size and inline
 * margins (CSS 2 §10.3.3) and gives the child its border-box inline size as the space's fixed inline size. The
 * child computes its block size (§10.6.3, §10.7) and lays out its own children. The parent then places it.
 *
 * **Margins collapse by struts, relative to the parent (§8.3.1).** A box reports the margins of its content
 * that collapse through its block-start edge and through its block-end edge, and whether its own two margins
 * collapse together. Its own margins are its parent's to add, so a box's result does not depend on the margins
 * above it, and a sibling's margin change does not invalidate it. With no floats and no clearance (step 7), where
 * a box's border box lands in its formatting context changes nothing inside it, so the space's BFC offset and
 * margin strut are not read here; step 7 reads them, and reports that it does.
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/length.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "balance.h"
#include "flex.h"
#include "grid.h"
#include "flow_internal.h"
#include "inline_internal.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static const GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(box);
}

/* A block-axis sizing value against the containing block's block size (`basis` NULL: indefinite), as a
   content-box size. `*definite` is false for `auto`, `none` (the max), a refused value (read as its initial
   value), and a percentage of an indefinite block size, which CSS 2 §10.5 and §10.7 make `auto`, `0` (the min)
   and `none` (the max): the caller supplies those. The intrinsic keywords are the caller's too (`*content`): in the
   block axis of a block container, `min-content`, `max-content`, `fit-content` and `fit-content()` are its content's
   block size (CSS Sizing 3: "for a box's block size, unless otherwise specified, this is equivalent to its automatic
   size"; the corpus's sizing-block-axis-keywords, ruled). `stretch` fits the margin box to `available` (the containing
   block's content box, NULL: indefinite, where it is the initial value), `margins` the box's block-axis margins with
   `auto` as zero; `stretch(L)` to L. */
/* A content-box size `*out` put through `sv`'s calc-size() (CSS Sizing 4, 7.2), whose `size` is in the property's box-sizing
   terms; percentages of `basis` (NULL: of zero). Floored at zero. Nothing without a calc-size(). */
GLAY_Result glay__calc_content(const GLAY_SizeValue * sv, const GLAY_Unit * basis, bool border_box, GLAY_Unit pb,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  GLAY_Unit v;
  GLAY_Result r;
  if (!sv->calc) {
    return GLAY_OK;
  }
  if ((r = glay__calc_size(sv, border_box ? glay_unit_add(*out, pb, clamped) : *out, basis, &v, clamped, error)) != GLAY_OK) {
    return r;
  }
  *out = glay_unit_max_of(border_box ? glay_unit_sub(v, pb, clamped) : v, glay_unit_zero());
  return GLAY_OK;
}

GLAY_Result glay__block_axis(const GLAY_SizeValue * sv, const GLAY_Unit * basis, const GLAY_Unit * available, GLAY_Unit margins,
    bool border_box, GLAY_Unit pb, GLAY_Unit * out, bool * definite, bool * content, bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  *definite = false;
  if (content) {
    *content = glay__size_is_intrinsic(sv->kind);
  }
  if (sv->kind == GLAY_SV_STRETCH || sv->kind == GLAY_SV_CONTAIN || sv->kind == GLAY_SV_STRETCH_FN) {
    GLAY_Unit outer;
    if (sv->kind == GLAY_SV_STRETCH_FN) {
      if ((r = glay_length_resolve(sv->value, basis, sv->zoom, &outer, &kind, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (kind == GLAY_LENGTH_NEEDS_BASIS) {
        return GLAY_OK;
      }
      if (kind != GLAY_LENGTH_RESOLVED) {
        return fail(error, GLAY_ERR_INTERNAL, "A block-axis stretch() argument is not a length", NULL);
      }
    }
    else if (available) {
      outer = *available;
    }
    else {
      return GLAY_OK;
    }
    *out = glay_unit_max_of(glay_unit_sub(glay_unit_sub(outer, margins, clamped), pb, clamped), glay_unit_zero());
    *definite = true;
    return glay__calc_content(sv, basis, border_box, pb, out, clamped, error);
  }
  if (sv->kind != GLAY_SV_LENGTH) {
    return GLAY_OK;
  }
  r = glay_length_resolve(sv->value, basis, sv->zoom, out, &kind, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (kind == GLAY_LENGTH_NEEDS_BASIS) {
    return GLAY_OK;
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A block-axis sizing value is not a length", NULL);
  }
  if (border_box) {
    *out = glay_unit_sub(*out, pb, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  *definite = true;
  return glay__calc_content(sv, basis, border_box, pb, out, clamped, error);
}

/* Whether a sizing value is a length-percentage with a percentage in it. */
static bool needs_basis(const GLAY_SizeValue * sv) {
  GLAY_Unit out;
  GLAY_LengthKind kind;
  bool clamped = false;
  if (sv->kind != GLAY_SV_LENGTH) {
    return false;
  }
  return glay_length_resolve(sv->value, NULL, sv->zoom, &out, &kind, &clamped, NULL) == GLAY_OK && kind == GLAY_LENGTH_NEEDS_BASIS;
}

static bool is_zero(GLAY_Unit u) {
  return glay_unit_cmp(u, glay_unit_zero()) == 0;
}

static GLAY_MarginStrut strut_join(GLAY_MarginStrut a, const GLAY_MarginStrut * b) {
  glay_margin_strut_append(&a, b->positive);
  glay_margin_strut_append(&a, b->negative);
  return a;
}

/* What a box had placed when its clamp point was found (BlockLocal::snap): finish() lays the box out from it. */
typedef struct ClampSnap {
  GLAY_Unit pos;
  GLAY_MarginStrut strut, leading_strut;
  bool leading, placed;
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  bool has_inflow;
  GLAY_Unit inflow_inline_end, inflow_block_end;
  size_t trail_empty, last_inflow;
  GLAY_Unit trail_reach, trail_margin;
} ClampSnap;

/* A line-clamp container's search for its automatic clamp point (CSS Overflow 4, `max-lines: auto`; clamp_decide()).
   Phase 0 is its first pass: its line-based clamp point, or with none a count of its opportunities. Then it is laid out
   with the clamp point at opportunity `next`, `lo` being the last known to fit and `hi` the first known not to (or the
   count, which does not), by halves, or one by one where its content has a negative margin; then once more at `lo`. */
typedef struct ClampSearch {
  int phase;     /* 0: the first pass; 1: searching; 2: the last pass */
  bool linear;
  uint32_t lo, hi, next;
} ClampSearch;

typedef struct BlockLocal {
  const GLAY_Allocator * allocator; /* what the local was made with, for glay__block_release() */
  /* A fieldset (HTML, 15.3.13): its rendered legend, NULL for none; whether the legend is the
     child being laid out or measured; the border width its style gives its block-start side, which `border.block_start`
     holds until the legend is placed; how much more room the legend takes there (the spill); the min-height of an
     automatic block size, which the box takes and its anonymous content box does not, and what it grew the box by. */
  const GLAY_Box * legend;
  bool fieldset, on_legend, legend_done;
  GLAY_Unit fs_border, fs_spill, fs_min, fs_growth;
  GLAY_Unit fs_legend_offset; /* the legend fragment's block offset, which align-content leaves where it is */
  GLAY_Flex * flex;                 /* a flex container's content (flex.c) */
  GLAY_Grid * grid;                 /* a grid container's content (grid.c) */
  bool flex_item;                   /* a flex container's child */
  GLAY_Unit ortho_room;             /* the room an orthogonal flex item's inline size fits into, once one was found */
  bool ortho_room_scanned;
  GLAY_FragmentBuilder * builder;
  GLAY_ConstraintSpace child_space; /* alive until the child's answer comes back */
  const GLAY_Box * child;
  uint64_t split_pass;             /* keys glay__relative_chain() up the inline boxes its children were split out of */
  const GLAY_BlockModeData * data; /* the mode's */
  const GLAY_Box * box;
  /* The containing block its children's and its lines' relative insets resolve their block-axis percentages against:
     this box's content box, and for an anonymous block box, which percentages pass over, its containing block's. */
  GLAY_Size inset_block;
  bool child_sized;        /* the child has been measured: `child_sizes` are its min-content and max-content sizes */
  GLAY_Intrinsic child_sizes;
  GLAY_Intrinsic acc;      /* measuring: the largest min-content and max-content contributions so far */
  bool flex_sum;           /* measuring a flex container whose main axis is its inline axis: contributions are summed (9.9) */
  bool flex_wrap;          /* and it wraps: its min-content is its largest min-content contribution */
  bool flex_trial;         /* and it is a column that wraps: its max-content is the sum of its lines' cross sizes, found by running the algorithm (9.9.2) */
  bool flex_measure;       /* measuring a flex container: its items' contributions are adjusted by their flexibility (9.9.1) */
  GLAY_FlexInput flex_in;  /* what the adjustment reads of the container */
  GLAY_Size flex_indef;    /* an indefinite size, for the percentages of the items */
  size_t flex_items;       /* the items summed so far */
  GLAY_Unit flex_gap;      /* the gap between them */
  uint64_t flex_min_lines; /* a balancing row with a `flex-line-count` above 1: that count, and */
  int64_t * flex_sizes;    /* the max-content contributions of its items, which its max-content size balances into lines */
  bool reads_environment;  /* an orthogonal child's available space fell back on the initial containing block, here or
                              in a descendant whose space this box passed its environment to */
  bool child_orthogonal;   /* the child's inline axis is this box's block axis (CSS Writing Modes 4, 7.3) */
  GLAY_Margin child_ms, child_me; /* an orthogonal child's inline margins, solved once its extent is known */
  GLAY_AlignPosition child_justify; /* and its justify-self (its automatic size there is its block size, content-sized) */
  GLAY_AlignSafety child_justify_safety;
  GLAY_Unit child_inline_offset;
  GLAY_Unit child_margin_start; /* the child's block-start and block-end margins, in this box's flow */
  GLAY_Unit child_margin_end;
  GLAY_Unit child_used_start, child_used_end; /* the used values its inline margins answer there, `auto` ones solved */
  size_t last_inflow; /* the fragment child that is the last in-flow element box placed; SIZE_MAX for none */
  GMARK_CSS_Flow flow;    /* the box's own (used) flow */
  bool orthogonal;        /* its inline axis is its containing block's block axis */
  GLAY_Unit inline_size;  /* border box */
  GLAY_Unit content_inline;
  GLAY_Edges padding, border;
  GLAY_Size content_block; /* the content-box block size when definite */
  GLAY_Size child_percent_block;   /* what a child's block-axis percentages resolve against */
  GLAY_Size child_available_block; /* the block size this box's content box offers a child (the fill quirks read it) */
  bool fill;                       /* a fill quirk applies to this box (Quirks Mode Standard §3.6, §3.7) */
  GLAY_Unit fill_size;             /* its filled border-box block size */
  bool reads_available;            /* the space's available block size decided something (a basis, the fill) */
  bool height_auto;        /* `height` behaves as auto (§10.5: auto, or a percentage of an indefinite size; an intrinsic keyword) */
  bool min_block_content;  /* `min-height` is an intrinsic keyword: the content's block size */
  bool max_block_content;  /* `max-height` is an intrinsic keyword: the content's block size */
  /* A calc-size() whose basis is the content's block size (CSS Sizing 4, 7): of the height, the min-height and the
     max-height (`calc` NULL: none), its percentages of `calc_basis` (of zero unless `has_calc_basis`), its `size` a
     border box when `calc_bb`. */
  GLAY_SizeValue content_calc[3];
  bool has_calc_basis;
  GLAY_Unit calc_basis;
  bool calc_bb;
  bool height_zero;        /* `height` is a length that is zero */
  bool ratio_basis;        /* the box has a preferred aspect ratio, which gives its inline size the content block size */
  GLAY_Unit ratio_size;    /* `ratio_size`: its automatic block size, as a content keyword reads it */
  bool ratio_block;        /* the block size is ratio-dependent (CSS Sizing 4, 5.2), `content_block` its definite size */
  bool ratio_floor;        /* its automatic minimum is its content's block size, capped by its max (CSS Sizing 4, 5.3) */
  GLAY_Unit min_block, max_block;
  bool has_max;
  bool independent;
  bool top_adjoins;    /* the block-start margin can collapse with the content's */
  bool leading;        /* nothing that stops the collapsing has been placed, and the top adjoins */
  bool placed;         /* a child that does not collapse through has been placed */
  GLAY_MarginStrut strut;   /* the margins adjoining the next child */
  bool trim_start, trim_end; /* margin-trim */
  /* The first of the in-flow children after the last that does not collapse through (SIZE_MAX: none); the in-flow
     content's block-end reach before it (zero, the box's block start, when there was none: inside its padding box, which
     a scrollable overflow holds anyway), and the largest block-end margin of those children. */
  size_t trail_empty;
  GLAY_Unit trail_reach, trail_margin;
  GLAY_MarginStrut leading_strut;
  GLAY_Unit pos;       /* the content block offset after the last placed child's border box */
  GLAY_Baselines baselines; /* the first and last baselines found so far, as block offsets in this box */
  GLAY_BaselineSource baseline_source; /* what generated their sets (fragment_internal.h) */
  /* An inline formatting context's atomic inlines (CSS 2 §9.2.2), in paragraph order, each laid out (its result held)
     or measured before the paragraph is; `atom` is the one being asked for. */
  GLAY_InlineAtom * atoms;
  GLAY_LayoutResult ** held;
  size_t atom_count, atom;
  /* A paragraph with percentages or stretches in an inter-character annotation (glay__inline_reads_columns()): its atomic
     inlines are first laid out with them cyclic, the columns' heights found, and those that read a column laid out
     again with them resolved (`columns_found`). */
  GLAY_InlineColumns columns;
  bool reads_columns, columns_found, columns_laying; /* (a measure's: past the contributions) */
  bool ifc; /* the box lays out an inline formatting context */
  /* A list item's outside ::marker (CSS Lists 3, 3.5): laid out before its content, held, and placed beside the
     principal box once the first line box's baseline is known. */
  const GLAY_Box * marker;
  GLAY_LayoutResult * marker_res;
  /* Overflow (CSS Overflow 3): the used values, the scrollbars shown (`scroll`, or `auto` once its content was found
     to overflow its scrollport, which lays the box out again), and the gutters they and `scrollbar-gutter` take between
     the border and the padding. `content_inline` and `content_block` are the scrollport's content box, inside them. */
  GLAY_OverflowUsed ov;
  bool inline_bar, block_bar;
  GLAY_Edges gutter;
  GLAY_Unit margin_basis; /* what percentages in the box's own padding are of, and in its margins */
  GLAY_Unit gutter_block; /* the block-axis gutters together: in the content box's block size, not the scrollport's */
  /* The in-flow content's margin boxes' inline-end and block-end edges, in the box's coordinates: a scroll container's
     scrollable overflow reaches its end padding past them (CSS Overflow 3, 2.2). */
  bool has_inflow;
  GLAY_Unit inflow_inline_end, inflow_block_end;
  GLAY_Unit child_margin_inline_end; /* the child's inline-end margin as specified (auto as zero), in this box's flow */
  /* The nearest scroll container above this box's children (CSS Writing Modes 4, 7.3.1), in this box's flow, as their
     spaces carry it: this box's own scrollport when it is a scroll container, else the one its space gave. */
  GLAY_Scrollport scrollport;
  bool reads_scrollport;    /* an orthogonal flow's fallback read the scrollport the space gave, here or below */
  /* Containment (CSS Containment 2, 3): size containment in each axis sizes the box as if it had no content but one of
     its `contain-intrinsic-*` size (CSS Sizing 4, 5.2), in the box's content box; layout containment gives it no
     baseline. Its paint containment is in `ov`, and its independence in `independent`. */
  bool contain_inline, contain_block, contain_layout, contain_paint;
  GLAY_Unit cis_inline, cis_block;
  bool has_item_reach;
  GLAY_Unit item_reach[2]; /* where the margin areas of a grid's items end, whose `inflow_*` is its tracks' end (inflow_rect()) */
  bool empty_inline, empty_block; /* and has no contain-intrinsic size there: a grid container's is that of its tracks */
  /* Measuring: whether an `auto` scrollbar that scrolls the block axis shows at the box's max-content and min-content
     sizes, whose gutters (`bar_gutter`, in the inline axis) they then hold (measure_scrollbar()); `trial` is how far that
     has got (0 not started, 1 laid out at the max-content size, 2 at the min-content size, 3 done). */
  uint8_t trial;
  bool bar_at_max, bar_at_min;
  GLAY_Unit bar_gutter;
  bool clamped;
  /* CSS Text 4, `text-group-align`: the group alignment the box's line boxes and in-flow children have, its own
     (`group_own`) or its space's, none in a box that begins a formatting context of its own; and the least room left on
     those line boxes. A box with its own is laid out once to find that room, and again (`group_again`) with it. */
  GLAY_TextGroup group;
  bool group_own, group_found, group_again;
  bool has_line_room;
  GLAY_Unit line_room;
  /* Line clamping (CSS Overflow 4; design.md §12, "Line clamping"): the clamp counted through the box's content, its
     space's or, as a line-clamp container, its own pass's (`active` false: none counts here), and what it found. Once the
     clamp point is found, what the box had placed is kept (`snap`), and the children after it are laid out, placed and
     suppressed; finish() lays the box out as if they were not there. */
  GLAY_LineClamp clamp;
  bool clamp_root;          /* the box is a line-clamp container */
  uint32_t clamp_passed;    /* the opportunities met before the clamp point */
  bool clamp_negative;      /* a later opportunity can leave it smaller: an in-flow block-level box in it has a negative
                               block-axis margin, or it is cut to a max-height, which drops its last child's margin */
  bool clamp_found;         /* the clamp point is in the box */
  bool clamp_any;           /* an in-flow child has been placed: an opportunity lies before the next */
  size_t clamp_from;        /* the first of the builder's children that follows the clamp point */
  GLAY_Unit clamp_shrink;   /* what a block overflow ellipsis took off the content before the clamp point */
  ClampSnap snap;
  ClampSearch search;       /* a line-clamp container's search for its automatic clamp point, kept from pass to pass */
  bool clamp_again;         /* the search lays the box out again */
  /* What the layouts in the box refused once geometry was known (GLAY_LayoutRefusal): its own and its children's. */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  /* `align-content` (CSS Box Alignment 3, 5.1): where the content goes in the content box, and, in a block-axis scroll
     container, how far before its scrollport the scrolling area then reaches (5.3). */
  GLAY_AlignPosition align;
  GLAY_AlignSafety align_safety;
  GLAY_Unit align_reach;
  /* A flex container's axes laid out in reverse, inline then block, and where its items' margin boxes start in each:
     what a reversed scroll container reaches back to (overflow_finish()). */
  bool from_end[2];
  GLAY_Unit items_start[2];
  /* The out-of-flow boxes met in the box and passed up to it, and, once its size is known (`finishing`), the ones it is
     the containing block of being laid out, with what finish() had computed. */
  GLAY_OofList oof;
  GLAY_OofSolve solve;
  bool finishing;
  GLAY_LayoutOutputs outputs;
  GLAY_LogicalSize size;
} BlockLocal;

/* Where the content box starts in the block axis: inside the border, a block-start scrollbar gutter (the vertical
   scrollbar of a box in vertical-rl or sideways-rl, by default, glay__overflow_gutters()) and the padding. */
static GLAY_Unit content_block_start(BlockLocal * l) {
  return glay_unit_add(glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped), l->padding.block_start,
      &l->clamped);
}

static void block_free(const GLAY_Allocator * a, BlockLocal * l) {
  if (l) {
    glay_fragment_builder_discard(l->builder);
    glay__flex_free(a, l->flex);
    glay__grid_free(a, l->grid);
    for (size_t i = 0; l->held && i < l->atom_count; i++) {
      glay_layout_result_unref(l->held[i]);
    }
    a->free_fn(a->ctx, l->held);
    a->free_fn(a->ctx, l->flex_sizes);
    a->free_fn(a->ctx, l->columns.at);
    a->free_fn(a->ctx, l->atoms);
    glay_layout_result_unref(l->marker_res);
    glay__anchor_free(&l->solve);
    l->solve.anchors = NULL;
    glay__oof_free(a, &l->oof);
    a->free_fn(a->ctx, l->refusals);
    a->free_fn(a->ctx, l);
  }
}

/* ---- what a layout refuses (GLAY_LayoutRefusal) ---- */

/* Keep a refusal, once for each box and feature. */
static GLAY_Result refusal_keep(const GLAY_Allocator * a, GLAY_LayoutRefusal ** items, size_t * count, size_t * capacity,
    const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  for (size_t i = 0; i < *count; i++) {
    if ((*items)[i].box == box && strcmp((*items)[i].feature, feature) == 0) {
      return GLAY_OK;
    }
  }
  if (*count == *capacity) {
    size_t cap = *capacity ? *capacity * 2 : 4;
    GLAY_LayoutRefusal * n = (GLAY_LayoutRefusal *)a->calloc_fn(a->ctx, cap, sizeof *n);
    if (!n) {
      return fail(error, GLAY_ERR_OOM, "Out of memory keeping what a layout refused", NULL);
    }
    if (*count) {
      memcpy(n, *items, *count * sizeof *n);
    }
    a->free_fn(a->ctx, *items);
    *items = n;
    *capacity = cap;
  }
  (*items)[*count].box = box;
  (*items)[*count].feature = feature;
  (*items)[*count].step = step;
  (*count)++;
  return GLAY_OK;
}

const char glay__diag_grid_clamped[] = "a grid larger than the furthest supported line";

static GLAY_Result refusal_add(const GLAY_Allocator * a, BlockLocal * l, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  return refusal_keep(a, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

/* Keep what a child's layout refused. */
static GLAY_Result refusals_take(const GLAY_Allocator * a, BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r;
  for (size_t i = 0; i < o->refusal_count; i++) {
    if ((r = refusal_add(a, l, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* ---- line clamping (CSS Overflow 4) ---- */

static const GLAY_Box * in_flow(const GLAY_Box * b);

/* Keep what the box has placed: the clamp point was found. */
static void clamp_snap(BlockLocal * l) {
  l->snap.pos = l->pos;
  l->snap.strut = l->strut;
  l->snap.leading_strut = l->leading_strut;
  l->snap.leading = l->leading;
  l->snap.placed = l->placed;
  l->snap.baselines = l->baselines;
  l->snap.baseline_source = l->baseline_source;
  l->snap.has_inflow = l->has_inflow;
  l->snap.inflow_inline_end = l->inflow_inline_end;
  l->snap.inflow_block_end = l->inflow_block_end;
  l->snap.trail_empty = l->trail_empty;
  l->snap.last_inflow = l->last_inflow;
  l->snap.trail_reach = l->trail_reach;
  l->snap.trail_margin = l->trail_margin;
}

/* An opportunity between two of the box's in-flow children, or at a line-clamp container's start: counted as the lines of
   an inline formatting context count theirs (inline.c, clamp_meet()). True when it is the clamp point. */
static bool clamp_opportunity(BlockLocal * l, size_t children) {
  if (!l->clamp.active || l->clamp_found) {
    return false;
  }
  if (l->clamp.lines == 0 && l->clamp.skip == 0) {
    clamp_snap(l);
    l->clamp_found = true;
    l->clamp_from = children;
    return true;
  }
  if (l->clamp.lines == 0) {
    l->clamp.skip--;
  }
  l->clamp_passed++;
  return false;
}

/* The clamp the child about to be laid out counts (GLAY_LineClamp): none for one after the clamp point, or one that
   establishes an independent formatting context, whose line boxes the container's count does not reach ("Independent
   formatting contexts are skipped", CSS Overflow 4: a flow root, an orthogonal or replaced box). */
static void clamp_child_space(BlockLocal * l, GLAY_ConstraintSpace * cs) {
  const GLAY_Mode * m = glay_box_mode(l->child);
  memset(&cs->line_clamp, 0, sizeof cs->line_clamp);
  if (!l->clamp.active || l->clamp_found || l->child_orthogonal || glay__box_replaced(l->child) || !m ||
      m->step != glay__block_step || ((const GLAY_BlockModeData *)m->ctx)->independent) {
    return;
  }
  cs->line_clamp = l->clamp;
  cs->line_clamp.follows = in_flow(glay_box_next_sibling(l->child)) != NULL || l->clamp.follows;
}

bool glay__box_flex_container(const GLAY_Box * box) {
  const GLAY_Mode * m = box ? glay_box_mode(box) : NULL;
  return m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->flex;
}

void glay__block_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    block_free(((BlockLocal *)local)->allocator, (BlockLocal *)local);
  }
}

/* The first box from `b` on that this mode lays out in flow: a list item's outside ::marker is not in flow (CSS Lists 3,
   3.5), and is laid out and placed by the list item itself (marker_ask(), place_marker()). An inside one is an inline
   box, never a block container's child here. Nor is an absolutely or fixed positioned box (absolute.c). */
/* A fieldset's overflow is its anonymous content box's (HTML, 15.3.13), so it is no scroll container to the baselines
   taken from it, which are its content's (both pinned browsers). */
static bool fieldset_box(const GLAY_Box * b) {
  return b && glay__box_fieldset(b);
}

static const GLAY_Box * in_flow(const GLAY_Box * b) {
  while (b && (glay__pseudo_marker(glay_box_pseudo(b)) || glay__box_out_of_flow(b) || glay__box_legend(b))) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

/* What an answer read beyond what this box derived its child's space from: the environment, which the space passes on
   as it is. */
static void absorb(BlockLocal * l, const GLAY_Dependencies * deps) {
  if (glay_deps_has(deps, GLAY_FIELD_ENVIRONMENT)) {
    l->reads_environment = true;
  }
  /* The scrollport its children's spaces carry is the space's, passed on, unless this box is a scroll container, whose
     own is of its style alone (lengths, its padding, border and gutters). */
  if (glay_deps_has(deps, GLAY_FIELD_SCROLLPORT) && !l->ov.scroll) {
    l->reads_scrollport = true;
  }
}

/* The height given an atomic inline of an inter-character annotation, in px: more than any content's. */
#define COLUMN_EXTENT (1 << 22)

/* The width an atomic inline of an inter-character annotation that is horizontal fits into: the annotation, its
   containing block, is as wide as its content, so its automatic size is an orthogonal flow's fallback (CSS Writing
   Modes 4, 7.3.1), the nearest scrollport's width or the initial containing block's. */
static GLAY_Result column_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
        "environment");
  }
  *out = env->viewport_width;
  l->reads_environment = true;
  l->reads_scrollport = true;
  if (l->scrollport.inline_size.kind == GLAY_SIZE_DEFINITE) {
    *out = glay_unit_min_of(*out, l->scrollport.inline_size.value);
  }
  return GLAY_OK;
}

/* The space an orthogonal child's automatic inline size fits into (CSS Writing Modes 4, 7.3.1 and 7.3.2): this box's
   content block size if that is definite (the available inline space; 7.3.3: the special sizing "triggers ... when
   their available inline space is infinite", and both pinned browsers fit a child into a definite size larger than the
   initial containing block), else the smallest of its max-height floored by its min-height if that is fixed, the
   nearest ancestor scrollport's inner size if that is fixed (else its max floored by its min), and the initial
   containing block's size in that axis. This box's content block size is its scrollport's inner size when it is a
   scroll container (its gutters are out of it); then this box is the nearest scrollport, whose candidate is the first,
   and the space's is not read. Further down the space carries the nearest one (::GLAY_Scrollport); above every scroll
   container it is the viewport's, which is the initial containing block: CSS 2 §10.1 gives it "the dimensions of the
   viewport", and §11.1.1 takes "any space taken up by the scrollbars" out of the containing block of the box that has
   them, which for the root's overflow is the viewport (CSS Overflow 3, 3.3); CSS Values 4 reduces the viewport units
   "in accordance with the initial containing block" when the root forces its scrollbars. So the viewport passes its
   scrollport, the viewport less the gutters of the scrollbars it shows (viewport_icb()), to the root. Both pinned
   browsers take the whole viewport here even where the root forces its scrollbars, against the text and against
   their own initial containing block (the corpus's wm-orthogonal-viewport-scroll, ruled against both). The
   environment's viewport size is the last candidate, for a box laid out with no viewport above it. Where the
   containing block's block size is indefinite this is also what the child's inline-axis percentages resolve against
   (orthogonal_child_size()). */
static GLAY_Result orthogonal_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  bool have = false;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    *out = l->content_block.value;
    return GLAY_OK;
  }
  if (l->has_max) {
    *out = glay_unit_max_of(glay_unit_sub(glay_unit_max_of(l->max_block, l->min_block), l->gutter_block, &l->clamped),
        glay_unit_zero());
    have = true;
  }
  if (!l->ov.scroll) {
    l->reads_scrollport = true; /* what it read decides the answer, whether or not it found a size there */
    if (l->scrollport.block_size.kind == GLAY_SIZE_DEFINITE) {
      *out = have ? glay_unit_min_of(*out, l->scrollport.block_size.value) : l->scrollport.block_size.value;
      have = true;
    }
  }
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
        "environment");
  }
  {
    GLAY_Unit icb = gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? env->viewport_width : env->viewport_height;
    *out = have ? glay_unit_min_of(*out, icb) : icb;
    l->reads_environment = true;
  }
  return GLAY_OK;
}

/* Ask for the child to be measured, in this box's flow, against `cb_inline` (its containing block's inline size, as this
   box knows it). */
static void ask_measure(GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * cb_inline) {
  glay__measure_space(&l->flow, cb_inline, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  if (l->flex_measure && !l->flex_sum) {
    /* A column's items' inline sizes are cross sizes: their main-axis (block) sizes do not reach them through a ratio (flex.c). */
    l->child_space.flex_block = GLAY_FLEX_BLOCK_CONTENT;
  }
  *glay_step_state(step) = 2;
  glay_step_measure(step, l->child, &l->child_space);
}

/* The border-box inline size, in its own flow, of an orthogonal child: `*asked` when it had to be measured first. Its
   inline-axis percentages (its inline size, min and max) are of this box's content block size, and where that is
   indefinite of the fallback (CSS Writing Modes 4, 7.3.1: "a percentage of the containing block's inline size cannot be
   defined ... In these cases, an additional constraint is used as a fallback"; both pinned browsers resolve them so).
   The child reads none of them itself: its inline size arrives fixed. `letter`, an atomic initial letter's span
   (glay__inline_letter_block(); NULL or indefinite: none), lies in this box's block axis, which is the child's inline
   axis: an automatic inline size is that span (CSS Inline 3, Sizing the Initial Letter Box). */
static GLAY_Result orthogonal_child_size(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l,
    const GMARK_CSS_Computed_Style * cs, const GLAY_Size * cb_inline, const GLAY_Size * letter, bool column,
    GLAY_Unit * own_inline, bool * asked, GLAY_Error * error) {
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
  GLAY_Unit available;
  GLAY_Size basis;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  /* In an inter-character annotation (`column`), whose height is its content's and which never wraps, a vertical atomic
     inline's containing block is as long as it needs: its automatic size is its max-content size, whatever this box's
     own block size (column_available()). */
  if (column) {
    available = glay_unit_from_px_int(COLUMN_EXTENT, NULL);
  }
  else if ((r = orthogonal_available(l, glay_step_space(step), &available, error)) != GLAY_OK) {
    return r;
  }
  basis = l->content_block;
  if (basis.kind != GLAY_SIZE_DEFINITE) {
    basis.kind = GLAY_SIZE_DEFINITE;
    basis.value = available;
  }
  if ((r = glay__fit_inline_size(props, NULL, cs, &cf, cb_inline, &basis, cb_inline, cb_inline, NULL, letter, available,
           l->child_sized ? &l->child_sizes : NULL, false, own_inline, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l, cb_inline);
    *asked = true;
  }
  return GLAY_OK;
}

/* The HTML Standard's "align descendants" (Rendering, "Alignment"; glay__box_html()): a block-level box whose inline margins
   are both other than `auto` and over-constrained, the end one forced larger by CSS 2 §10.3.3, is moved to the line-left,
   the center or the line-right of its containing block instead. Line-left is inline-start in a left-to-right containing
   block (CSS Writing Modes 4, 6.2). `*margin_start` is the used inline-start margin, changed when the rule applies. */
static void html_align(const BlockLocal * l, const GLAY_Box * child, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit border_box,
    GLAY_Unit * margin_start, bool * clamped) {
  GLAY_HtmlAlign al = glay__box_html(child)->aligned;
  GLAY_Unit leftover;
  bool ltr = l->flow.direction != GMARK_CSS_DIRECTION_RTL;
  if (al == GLAY_HTML_ALIGN_NONE || ms.is_auto || me.is_auto) {
    return;
  }
  leftover = glay_unit_sub(glay_unit_sub(glay_unit_sub(l->content_inline, ms.value, clamped), me.value, clamped), border_box,
      clamped);
  if (glay_unit_cmp(leftover, glay_unit_zero()) <= 0) {
    return;
  }
  if (al == GLAY_HTML_ALIGN_CENTER) {
    *margin_start = glay_unit_add(ms.value, glay_unit_mul_div(leftover, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
  }
  else if ((al == GLAY_HTML_ALIGN_LEFT) == ltr) {
    *margin_start = ms.value;
  }
  else {
    *margin_start = glay_unit_add(ms.value, leftover, clamped);
  }
}

/* CSS Box Alignment 3, 6.1, block-level boxes: the used inline-start margin of a box whose `justify-self` is not normal,
   its margin box (`extent` and its margins, `auto` as zero) aligned in the containing block's content box (`cb`). "auto
   margins ... take precedence over justify-self": they absorb positive free space as CSS 2 §10.3.3 shares it. The
   over-constrained rule of §10.3.3 is ignored, so the used margins are as specified. With no overflow position the
   alignment is unsafe: 4.4.3's "smart" default is not built, and "UAs that have not implemented the smart default
   behavior must behave as safe for align-content on block containers and unsafe otherwise". */
static GLAY_Unit justify(GLAY_AlignPosition position, GLAY_AlignSafety safety, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me,
    GLAY_Unit extent, bool * clamped) {
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit free_space = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), extent, clamped);
  bool positive = glay_unit_cmp(free_space, zero) > 0;
  if (positive && (ms.is_auto || me.is_auto)) {
    if (ms.is_auto && me.is_auto) {
      return glay_unit_add(ms.value, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
    }
    return ms.is_auto ? glay_unit_add(ms.value, free_space, clamped) : ms.value;
  }
  if ((!positive && safety == GLAY_ALIGN_SAFE) || position == GLAY_ALIGN_START) {
    return ms.value;
  }
  if (position == GLAY_ALIGN_END) {
    return glay_unit_add(ms.value, free_space, clamped);
  }
  return glay_unit_add(ms.value, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped);
}

/* What a child's inline margins answer as used values (cssom.c): an `auto` one is what layout solved it to, and any
   other is its own value, percentages resolved, wherever alignment or an over-constrained equation put the box. That is
   what both pinned browsers answer; CSS 2 §10.3.3 would recalculate the end margin of an over-constrained equation
   (documentation/design.md, section 13). Neither function moves anything. */
static GLAY_Unit used_start_margin(GLAY_Margin ms, GLAY_Unit solved) {
  return ms.is_auto ? solved : ms.value;
}

/* The end one, for a child of border-box size `extent` placed with the start margin `start`: an `auto` one is, in normal
   block layout, what is left of the containing block (negative where the box is wider than it), and under another
   `justify-self` its share of the positive free space (justify()). */
static GLAY_Unit end_margin(GLAY_AlignPosition position, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit extent,
    GLAY_Unit start, bool * clamped) {
  GLAY_Unit free_space = glay_unit_sub(glay_unit_sub(glay_unit_sub(cb, ms.value, clamped), me.value, clamped), extent, clamped);
  if (!me.is_auto) {
    return me.value;
  }
  if (position == GLAY_ALIGN_NORMAL) {
    return glay_unit_sub(glay_unit_sub(cb, extent, clamped), start, clamped);
  }
  if (glay_unit_cmp(free_space, glay_unit_zero()) > 0) {
    return ms.is_auto ? glay_unit_sub(free_space, glay_unit_mul_div(free_space, 1, 2, GLAY_ROUND_ZERO, clamped), clamped)
                      : free_space;
  }
  return me.value;
}

/* A child's used justify-self, from its parent's justify-items for `auto` (`parent` NULL for the root: normal): a position other than normal aligns it
   (justify()). `stretch` fills the containing block where it applies ("When the box's computed width/height is auto and
   neither of its margins ... are auto"), as the automatic size does, and is then start-aligned, which is where the
   filled box is; otherwise it "falls back to flow-start". `*fit` is set where the automatic inline size is fit-content:
   for every value but normal and a stretch that applies. */
static GLAY_Result child_justify(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Computed_Style * cs, const GMARK_CSS_Flow * cf, GLAY_Margin is, GLAY_Margin ie,
    GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * fit, GLAY_Error * error) {
  bool stretch;
  GLAY_SizeValue size;
  GLAY_Result r;
  glay__justify_self(props, cs, parent, cb_flow, cf, position, safety, &stretch);
  *fit = *position != GLAY_ALIGN_NORMAL;
  if (stretch) {
    if ((r = glay__read_size(cs, glay__axis_property(props, cb_flow, true, 0), &size, error)) != GLAY_OK) {
      return r;
    }
    *position = GLAY_ALIGN_START;
    *fit = size.kind != GLAY_SV_AUTO || is.is_auto || ie.is_auto;
  }
  return GLAY_OK;
}

/* The parent whose `justify-items` the in-flow child's `justify-self: auto` takes: this box, or none for a child that an
   inline box holds. Its parent box is the inline box, to which `justify-items` does not apply, so `auto` is normal. */
static const GMARK_CSS_Computed_Style * justify_parent(const GLAY_ModeStep * step, const BlockLocal * l) {
  return glay__box_split_in(l->child) ? NULL : style_of(glay_step_box(step));
}

/* A replaced box's space in this box: the containing block's content box for its percentages and its stretch. */
static GLAY_ReplacedSpace replaced_space(const BlockLocal * l) {
  GLAY_ReplacedSpace sp;
  memset(&sp, 0, sizeof sp);
  sp.cb_flow = l->flow;
  sp.percent_inline.kind = GLAY_SIZE_DEFINITE;
  sp.percent_inline.value = l->content_inline;
  sp.percent_block = l->child_percent_block;
  sp.available_inline = sp.percent_inline;
  sp.available_block = l->content_block;
  return sp;
}

/* A block-level replaced child (CSS 2 §10.3.4): its size as an inline replaced element's (glay__replaced_size()), then its
   inline margins by the rules of a non-replaced block-level box; whatever its own writing mode, it is sized in this box's
   axes, so it is never placed as an orthogonal flow is. */
static GLAY_Result ask_replaced(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = style_of(l->child);
  GLAY_ReplacedSpace sp = replaced_space(l);
  GLAY_LogicalSize used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Unit ms, me;
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
  GLAY_AlignPosition at;
  GLAY_AlignSafety safety;
  bool fit;
  GLAY_Result r;
  if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK ||
      (r = child_justify(props, justify_parent(step, l), &l->flow, cs, &cf, is, ie, &at, &safety, &fit, error)) != GLAY_OK) {
    return r;
  }
  /* A stretch that applies sizes the box to fill (child_justify()), and the box is then where the start puts it. */
  sp.stretch_inline = at != GLAY_ALIGN_NORMAL && !fit;
  if ((r = glay__replaced_size(props, l->child, &sp, &used, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__solve_inline_margins(l->content_inline, used.inline_size, is, ie, &ms, &me, &l->clamped);
  if (at != GLAY_ALIGN_NORMAL) {
    ms = justify(at, safety, l->content_inline, is, ie, used.inline_size, &l->clamped);
  }
  else {
    html_align(l, l->child, is, ie, used.inline_size, &ms, &l->clamped);
  }
  l->child_orthogonal = false;
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  l->child_margin_inline_end = ie.value;
  l->child_used_start = used_start_margin(is, ms);
  l->child_used_end = end_margin(at, l->content_inline, is, ie, used.inline_size, ms, &l->clamped);
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
      &l->clamped);
  glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, used.inline_size,
      glay_step_space(step)->environment, &l->scrollport, &l->child_space);
  if (sp.stretch_inline) {
    /* Its own layout cannot know it was stretched: it is given the block size too. */
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = used.block_size;
  }
  glay_step_layout(step, l->child, &l->child_space);
  return GLAY_OK;
}

/* Solve the next child's inline axis and block margins, and ask for it: its layout, or first its measure, when its
   inline size reads its min-content or max-content size. */
static GLAY_Result ask_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = style_of(l->child);
  GLAY_InlineUsed used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Size cb_inline;
  GLAY_AlignPosition justify_at;
  GLAY_AlignSafety justify_safety;
  bool needs = false, fit;
  GLAY_Result r;
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "A block-level box has no style", NULL);
  }
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  *glay_step_state(step) = 1;
  if (glay_box_anonymous(l->child)) {
    /* An anonymous block box (CSS 2 §9.2.1.1) has no margins, border or padding of its own, and an `auto` width: it
       fills the content box, in this box's flow. */
    l->child_orthogonal = false;
    l->child_margin_start = glay_unit_zero();
    l->child_margin_end = glay_unit_zero();
    l->child_margin_inline_end = glay_unit_zero();
    l->child_inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, l->content_inline,
        glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    clamp_child_space(l, &l->child_space);
    l->child_space.text_group = l->group;
    glay_step_layout(step, l->child, &l->child_space);
    return GLAY_OK;
  }
  if (glay__box_replaced(l->child)) {
    return ask_replaced(props, step, l, error);
  }
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    l->child_orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
    if (l->child_orthogonal) {
      /* CSS Writing Modes 4, 7.3: sized in its own writing mode, against this box's block size, then positioned in
         this box's, where its margins (and its auto inline margins, once its extent is known) are this box's sides. */
      GLAY_Unit own_inline;
      bool asked, stretch = false;
      if ((r = orthogonal_child_size(props, step, l, cs, &cb_inline, NULL, false, &own_inline, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &l->child_ms, &l->child_me, &bs, &be, &l->clamped,
               error)) != GLAY_OK) {
        return r;
      }
      {
        bool fit;
        if ((r = child_justify(props, justify_parent(step, l), &l->flow, cs, &cf, l->child_ms, l->child_me, &l->child_justify, &l->child_justify_safety,
                 &fit, error)) != GLAY_OK) {
          return r;
        }
        stretch = l->child_justify != GLAY_ALIGN_NORMAL && !fit;
      }
      l->child_margin_start = bs.value;
      l->child_margin_end = be.value;
      l->child_margin_inline_end = l->child_me.value;
      glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, own_inline,
          glay_step_space(step)->environment, &l->scrollport, &l->child_space);
      /* The space is in this box's flow: the child's own inline size is its block-axis size here. A stretch that
         applies fills this box's inline axis with the child's block size, which its own layout sizes: a fixed size in
         this inline axis tells it so (begin()). */
      l->child_space.content_inline = true;
      l->child_space.fixed_block = l->child_space.fixed_inline;
      l->child_space.fixed_inline.kind = stretch ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
      l->child_space.fixed_inline.value = stretch ? l->content_inline : glay_unit_zero();
        glay_step_layout(step, l->child, &l->child_space);
      return GLAY_OK;
    }
  }
  if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    /* A flex or grid fieldset's `justify-items` aligns its items, of which its rendered legend is none (both pinned
       browsers). */
    if ((r = child_justify(props, l->on_legend && l->data->flex ? NULL : justify_parent(step, l), &l->flow, cs, &cf, is,
             ie, &justify_at, &justify_safety, &fit, error)) != GLAY_OK) {
      return r;
    }
  }
  /* A rendered legend's automatic inline size is its fit-content size (HTML, 15.3.13). */
  fit = fit || l->on_legend;
  if ((r = glay__block_inline_size(props, cs, &l->flow, l->content_inline, &l->child_percent_block, &l->content_block, fit,
           l->child_sized ? &l->child_sizes : NULL, NULL, &used, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    /* An intrinsic size keyword: the child's min-content and max-content sizes first (CSS Sizing 3, intrinsic sizes). */
    ask_measure(step, l, &cb_inline);
    return GLAY_OK;
  }
  /* §10.6.3: an `auto` block-axis margin of a block-level box in normal flow is zero. */
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  l->child_margin_inline_end = ie.value;
  if (justify_at != GLAY_ALIGN_NORMAL) {
    used.margin_start = justify(justify_at, justify_safety, l->content_inline, is, ie, used.border_box, &l->clamped);
  }
  else {
    html_align(l, l->child, is, ie, used.border_box, &used.margin_start, &l->clamped);
  }
  l->child_used_start = used_start_margin(is, used.margin_start);
  l->child_used_end = end_margin(justify_at, l->content_inline, is, ie, used.border_box, used.margin_start, &l->clamped);
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped),
      used.margin_start, &l->clamped);
  {
    /* The body element fills this box's content box (§3.7); every other child is offered the content box as it is. */
    const GLAY_Mode * m = glay_box_mode(l->child);
    bool body = m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->fill == GLAY_FILL_BODY;
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block,
        body ? &l->child_available_block : &l->content_block, used.border_box, glay_step_space(step)->environment, &l->scrollport,
        &l->child_space);
  }
  clamp_child_space(l, &l->child_space);
  l->child_space.text_group = l->group;
  l->child_space.content_inline = fit;
  glay_step_layout(step, l->child, &l->child_space);
  return GLAY_OK;
}

/* ---- atomic inlines (CSS 2 §9.2.2, §10.3.9) ---- */

/* Find the atomic inlines of the box's inline formatting context, in the order its paragraph holds them, each followed by
   its twin for the first formatted line when it has one (glay__box_line_twin()), which is laid out as it is. */
static GLAY_Result atoms_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * box = glay_step_box(step);
  size_t n = 0;
  for (const GLAY_Box * k = glay__inline_next_atom(data->inl, box, NULL); k; k = glay__inline_next_atom(data->inl, box, k)) {
    n += glay__box_line_twin(k) ? 2 : 1;
  }
  l->atom_count = 0;
  l->atom = 0;
  l->columns.count = 0;
  l->columns_found = l->columns_laying = false;
  l->reads_columns = glay__inline_reads_columns(data->inl, box);
  if (!n) {
    return GLAY_OK;
  }
  l->atoms = (GLAY_InlineAtom *)a->calloc_fn(a->ctx, n, sizeof *l->atoms);
  l->held = (GLAY_LayoutResult **)a->calloc_fn(a->ctx, n, sizeof *l->held);
  if (!l->atoms || !l->held) {
    return fail(error, GLAY_ERR_OOM, "Out of memory holding a paragraph's atomic inlines", NULL);
  }
  l->atom_count = n;
  n = 0;
  for (const GLAY_Box * k = glay__inline_next_atom(data->inl, box, NULL); k; k = glay__inline_next_atom(data->inl, box, k)) {
    l->atoms[n++].box = k;
    if (glay__box_line_twin(k)) {
      l->atoms[n++].box = glay__box_line_twin(k);
    }
  }
  return GLAY_OK;
}

/* Whether atomic inline `k` of this box's paragraph is in an inter-character annotation's column, a vertical-rl flow in
   this horizontal one. */
static bool atom_in_column(const GLAY_BlockModeData * data, const BlockLocal * l, const GLAY_Box * k) {
  return gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL && glay__inline_in_column(data->inl, k);
}

/* The percentage basis atomic inline `k` of a column that reads it has: its column's content height once found, the
   cyclic case before. */
static GLAY_Size column_basis(const GLAY_BlockModeData * data, const BlockLocal * l, const GLAY_Box * k) {
  const GLAY_Box * key = glay__inline_column_of(data->inl, k);
  GLAY_Size basis;
  basis.kind = GLAY_SIZE_INDEFINITE;
  basis.value = glay_unit_zero();
  for (size_t i = 0; l->columns_found && i < l->columns.count; i++) {
    if (l->columns.at[i].box == key) {
      basis.kind = GLAY_SIZE_DEFINITE;
      basis.value = l->columns.at[i].basis;
    }
  }
  return basis;
}

/* atom_ask() for an atomic inline that reads its inter-character annotation box (CSS Ruby 1: the annotation is laid out
   "exactly like inline blocks", so it is its containing block): its space is in the column's flow, its inline size the
   column's height, its block size, the column's width, its content's. A horizontal one is an orthogonal flow there, whose
   width's percentages are of the fallback its automatic width fits into (column_available(); CSS Writing Modes 4,
   7.3.1). */
static GLAY_Result atom_ask_column(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * letter,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = style_of(k);
  const GLAY_Environment * environment = glay_step_space(step)->environment;
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs), column = l->flow;
  GLAY_Size height = column_basis(data, l, k), none;
  GLAY_Unit bb = glay_unit_zero(), available, fallback;
  bool needs = false, orthogonal;
  GLAY_Result r;
  column.writing_mode = GMARK_CSS_WRITING_MODE_VERTICAL_RL;
  none.kind = GLAY_SIZE_INDEFINITE;
  none.value = glay_unit_zero();
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&column, true);
  available = height.kind == GLAY_SIZE_DEFINITE ? height.value : glay_unit_from_px_int(COLUMN_EXTENT, NULL);
  if ((r = column_available(l, glay_step_space(step), &fallback, error)) != GLAY_OK) {
    return r;
  }
  if (glay__box_replaced(k)) {
    GLAY_ReplacedSpace sp;
    GLAY_LogicalSize used;
    memset(&sp, 0, sizeof sp);
    sp.cb_flow = column;
    sp.percent_inline = height;
    sp.percent_block = none;
    sp.available_inline = height;
    if (height.kind != GLAY_SIZE_DEFINITE) {
      /* The cyclic case: its max-content contribution's size. */
      sp.available_inline.kind = GLAY_SIZE_MAX_CONTENT;
      sp.contribution = 2;
    }
    sp.available_block = none;
    sp.letter_block = *letter;
    if ((r = glay__replaced_size(props, k, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    bb = used.inline_size;
    orthogonal = false;
  }
  else {
    GLAY_Size width = none;
    if (!orthogonal && height.kind != GLAY_SIZE_DEFINITE) {
      /* The cyclic case (CSS Sizing 3, 5.2.1): its max-content contribution, which takes a percentage or a stretch of its
         height as its initial value, less its margins. */
      GLAY_Intrinsic c;
      GLAY_Margin is, ie, bs, be;
      if ((r = glay__inline_contribution(props, cs, &column, &none, &none, letter, l->child_sized ? &l->child_sizes : NULL, &c, &needs,
               &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      /* (Where the contribution reads the child's intrinsic sizes and they are not measured yet, `c` is not written.) */
      if (!needs) {
        if ((r = glay__read_margins(props, cs, &column, glay_unit_zero(), &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
          return r;
        }
        bb = glay_unit_max_of(glay_unit_sub(c.max_content, glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped),
            glay_unit_zero());
      }
    }
    else {
      if (orthogonal) {
        width.kind = GLAY_SIZE_DEFINITE;
        width.value = fallback;
        available = fallback;
      }
      if ((r = glay__fit_inline_size(props, NULL, cs, &cf, &height, orthogonal ? &width : &height, orthogonal ? &height : &none,
               orthogonal ? &height : &none, letter, NULL, available, l->child_sized ? &l->child_sizes : NULL, false, &bb, &needs,
               &l->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (needs) {
    l->child = k;
    glay__measure_space(&column, &height, &none, &none, environment, &l->scrollport, &l->child_space);
    *glay_step_state(step) = 4;
    glay_step_measure(step, k, &l->child_space);
    return GLAY_OK;
  }
  glay__child_space(&column, glay_unit_zero(), &none, &none, bb, environment, &l->scrollport, &l->child_space);
  l->child_space.percent_inline = l->child_space.available_inline = height;
  if (orthogonal) {
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

/* Ask for the current atomic inline's layout, or first its measure when its inline size reads its intrinsic sizes. Its
   automatic inline size is shrink-to-fit (CSS 2 §10.3.9), into this box's content box; percentages are of that (CSS 2
   §10.3.9, §10.5: its containing block is this box's content box). An orthogonal one (CSS Writing Modes 4, 7.3) is
   sized in its own writing mode against this box's block size, as an orthogonal block child is. */
static GLAY_Result atom_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = style_of(k);
  GLAY_Size cb_inline, letter;
  GLAY_Unit bb;
  bool needs = false, orthogonal, column;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  /* An atomic initial letter's automatic block size (CSS Inline 3, Sizing the Initial Letter Box), which its ratio reads. */
  if ((r = glay__inline_letter_block(data->inl, k, &letter, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  cf = gmark_css_computed_flow(cs);
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
  l->child = k; /* what a measure asks for */
  if (l->reads_columns && atom_in_column(data, l, k) && glay__inline_reads_column(data->inl, k)) {
    return atom_ask_column(data, step, l, &letter, error);
  }
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  column = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL && glay__inline_in_column(data->inl, k);
  if (column && !orthogonal && (r = column_available(l, glay_step_space(step), &cb_inline.value, error)) != GLAY_OK) {
    return r;
  }
  if (glay__box_replaced(k)) {
    /* An inline replaced element (CSS 2 §10.3.2, §10.6.2): sized in this box's axes whatever its own writing mode. */
    GLAY_ReplacedSpace sp = replaced_space(l);
    GLAY_LogicalSize used;
    sp.letter_block = letter;
    if (column && l->columns_laying) {
      /* A measure has no content width: the one a replaced element of a column is laid out in is its fallback. */
      sp.percent_inline.value = sp.available_inline.value = cb_inline.value;
    }
    if ((r = glay__replaced_size(props, k, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    bb = used.inline_size;
    orthogonal = false;
  }
  else if (orthogonal) {
    bool asked = false;
    if ((r = orthogonal_child_size(props, step, l, cs, &cb_inline, &letter, column, &bb, &asked, error)) != GLAY_OK) {
      return r;
    }
    needs = asked;
  }
  else if ((r = glay__fit_inline_size(props, NULL, cs, &l->flow, &cb_inline, &cb_inline, &l->child_percent_block, &l->content_block,
                &letter, NULL, cb_inline.value,
                l->child_sized ? &l->child_sizes : NULL, false, &bb, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  else if (needs) {
    ask_measure(step, l, &cb_inline);
  }
  if (needs) {
    *glay_step_state(step) = 4;
    return GLAY_OK;
  }
  glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, bb,
      glay_step_space(step)->environment, &l->scrollport, &l->child_space);
  l->child_space.content_inline = true;
  if (orthogonal) {
    /* The space is in this box's flow: the atomic inline's own inline size is its block-axis size here. */
    l->child_space.fixed_block = l->child_space.fixed_inline;
    l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
    l->child_space.fixed_inline.value = glay_unit_zero();
  }
  *glay_step_state(step) = 5;
  glay_step_layout(step, k, &l->child_space);
  return GLAY_OK;
}

/* The current atomic inline's layout came back: hold it, with its margins in this box's flow (`auto` is 0, §10.3.9 and
   §10.6.6). */
static GLAY_Result atom_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  GLAY_InlineAtom * at = &l->atoms[l->atom];
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r;
  if (!res) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered with no layout", NULL);
  }
  if (glay__box_replaced(at->box) && glay__box_replaced(at->box)->anonymous) {
    /* An anonymous replaced element's margins are their initial value, 0, whatever the style it shares says. */
    memset(&is, 0, sizeof is);
    ie = bs = be = is;
  }
  else if ((r = glay__read_margins(props, style_of(at->box), &l->flow,
                l->reads_columns && atom_in_column(data, l, at->box) && glay__inline_reads_column(data->inl, at->box)
                    ? column_basis(data, l, at->box).value
                    : l->content_inline,
                &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  absorb(l, glay_layout_result_deps(res));
  if ((r = refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  glay_layout_result_unref(l->held[l->atom]);
  l->held[l->atom] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  at->fragment = glay_layout_result_fragment(res);
  at->margin_inline_start = is.value;
  at->margin_inline_end = ie.value;
  at->margin_block_start = bs.value;
  at->margin_block_end = be.value;
  l->child_sized = false;
  l->atom++;
  return GLAY_OK;
}

/* ---- list markers (CSS Lists 3, 3.5) ---- */

/* The box's outside ::marker: its first child when that is one, NULL otherwise. */
static const GLAY_Box * outside_marker(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  return data->inl && k && glay__inline_outside_marker(data->inl, k) ? k : NULL;
}

/* Ask for the outside marker's min-content and max-content sizes: it is a block container sized to its content, its
   max-content size (it is not wrapped: the CSS Lists 3 UA sheet's `white-space: pre`, and a marker string is one
   line however narrow the list item is, as both pinned browsers keep it). */
static void marker_ask(GLAY_ModeStep * step, BlockLocal * l) {
  GLAY_Size indefinite;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  *glay_step_state(step) = 8;
  glay_step_measure(step, l->marker, &l->child_space);
}

/* ---- out-of-flow boxes (CSS Positioned Layout 3; absolute.c) ---- */

/* Note out-of-flow box `box`, met at block offset `at` of the content box, on its way to its containing block. The
   static-position rectangle is as wide as the content box, at the position the box would have had in the flow, and of no
   height (CSS Positioned Layout 3, 3.1). `why` non-NULL: that position is not known. */
static GLAY_Result oof_note(BlockLocal * l, const GLAY_Box * box, GLAY_Unit at, GLAY_Error * error) {
  GLAY_Oof e;
  memset(&e, 0, sizeof e);
  e.box = box;
  e.rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  e.rect.offset.block_offset = at;
  e.rect.size.inline_size = l->content_inline;
  e.static_flow = l->flow;
  e.child = SIZE_MAX;
  e.after = glay__fragment_builder_child_count(l->builder);
  return glay__oof_add(l->allocator, &l->oof, &e, error);
}

/* The next in-flow box from `b` on, noting the out-of-flow ones passed over: each one's static position is where the
   flow is now (CSS 2 §10.3.7 and §10.6.4). One that was inline-level would have been on a line of its own, which
   `text-align` and the first line's `text-indent` place it on. */
static GLAY_Result in_flow_noting(BlockLocal * l, const GLAY_Box * b, const GLAY_Box ** next, GLAY_Error * error) {
  GLAY_Result r;
  for (; b; b = glay_box_next_sibling(b)) {
    GLAY_OutOfFlowBox kind = glay__box_out_of_flow(b);
    if (glay__box_legend(b)) {
      continue;
    }
    GLAY_Unit at = content_block_start(l);
    if (glay__pseudo_marker(glay_box_pseudo(b))) {
      continue;
    }
    if (kind == GLAY_IN_FLOW) {
      break;
    }
    if (!l->leading) {
      at = glay_unit_add(glay_unit_add(at, l->pos, &l->clamped), glay_margin_strut_sum(&l->strut), &l->clamped);
    }
    if ((r = oof_note(l, b, at, error)) != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_OOF_WAS_INLINE && l->data->inl) {
      GLAY_Oof * e = &l->oof.items[l->oof.count - 1];
      GLAY_Unit pos;
      if (!glay_unit_from_measure(glay__inline_static_offset(l->data->inl, style_of(l->box), &l->flow, l->content_inline,
                                      l->leading, &l->clamped),
              &pos, &l->clamped)) {
        pos = glay_unit_zero();
        l->clamped = true;
      }
      e->rect.offset.inline_offset = glay_unit_add(e->rect.offset.inline_offset, pos, &l->clamped);
      e->rect.size.inline_size = glay_unit_zero();
    }
  }
  *next = b;
  return GLAY_OK;
}

/* Whether an inline box is the containing block of a box of that kind in it. */
static bool inline_contains(const GLAY_FlowProps * props, const GLAY_Box * box, bool fixed_box) {
  bool absolute, fixed;
  glay__oof_contains(props, box, true, &absolute, &fixed);
  return fixed_box ? fixed : absolute;
}

/* The inline box that is the containing block of out-of-flow box `box`, below block container `owner`: the nearest
   inline box it is in that makes one, the inline boxes a block it is in was split out of among them. NULL none. */
static const GLAY_Box * inline_cb_of(const GLAY_BlockModeData * data, const GLAY_Box * box, const GLAY_Box * owner,
    bool fixed_box) {
  for (const GLAY_Box * a = box; a && a != owner; a = glay_box_parent(a)) {
    if (a != box && !glay_box_anonymous(a) && glay_box_mode(a) == &data->inl->inline_mode &&
        inline_contains(data->props, a, fixed_box)) {
      return a;
    }
    for (const GLAY_Box * x = glay__box_split_in(a); x && x != owner; x = glay_box_parent(x)) {
      if (!glay_box_anonymous(x) && glay_box_mode(x) == &data->inl->inline_mode &&
          inline_contains(data->props, x, fixed_box)) {
        return x;
      }
    }
  }
  return NULL;
}

/* The fragments of an inline box in a block container's lines, its own and those of the parts a block broke it into:
   the start-most edges of the first one's line and the end-most of the last one's, in the inline direction of the box
   (CSS Positioned Layout 3, 2.1), in the container's flow. */
typedef struct InlineCB {
  const GLAY_Box * box;
  bool rtl;                                   /* its start is the far end of the container's inline axis */
  bool found, shown;                          /* a piece; and one on a line that is not suppressed */
  const GLAY_Fragment * line;                 /* the line of the last piece met */
  const GLAY_Fragment * first_line;
  GLAY_Unit start, block_start, end, block_end;
} InlineCB;

static void inline_cb_piece(InlineCB * cb, const GLAY_Fragment * line, GLAY_Unit inline_offset, GLAY_Unit block_offset,
    GLAY_LogicalSize size, bool * clamped) {
  GLAY_Unit far = glay_unit_add(inline_offset, size.inline_size, clamped);
  GLAY_Unit start = cb->rtl ? far : inline_offset, end = cb->rtl ? inline_offset : far;
  GLAY_Unit bottom = glay_unit_add(block_offset, size.block_size, clamped);
  if (!cb->found) {
    cb->first_line = line;
  }
  if (!cb->found || (line == cb->first_line &&
                        (cb->rtl ? glay_unit_cmp(start, cb->start) > 0 : glay_unit_cmp(start, cb->start) < 0))) {
    cb->start = start;
  }
  if (line == cb->first_line && (!cb->found || glay_unit_cmp(block_offset, cb->block_start) < 0)) {
    cb->block_start = block_offset;
  }
  if (!cb->found || line != cb->line ||
      (cb->rtl ? glay_unit_cmp(end, cb->end) < 0 : glay_unit_cmp(end, cb->end) > 0)) {
    cb->end = end;
  }
  if (!cb->found || line != cb->line || glay_unit_cmp(bottom, cb->block_end) > 0) {
    cb->block_end = bottom;
  }
  cb->found = true;
  cb->line = line;
}

/* Whether `box` is a sticky inline box of this container's lines. */
static bool sticky_inline(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  return !glay_box_anonymous(box) && glay_box_mode(box) == &data->inl->inline_mode &&
      glay__position(data->props, style_of(box)) == GLAY_POSITION_STICKY;
}

/* Marks child `index` of the fragment being built, the block placed, as a piece of each sticky inline box it broke:
   it moves with that box's pieces on the lines (CSS Positioned Layout 3, 3.4), an outer box's before an inner's. */
static GLAY_Result mark_split_sticky(BlockLocal * l, size_t index, GLAY_Error * error) {
  const GLAY_Box * split = glay_box_anonymous(l->child) ? NULL : glay__box_split_in(l->child);
  size_t count = 0;
  for (const GLAY_Box * x = split; l->data->inl && x && x != l->box; x = glay_box_parent(x)) {
    count += sticky_inline(l->data, x);
  }
  while (count--) {
    const GLAY_Box * x = split;
    GLAY_Result r;
    /* The outermost one left: `count` sticky boxes are inside it. */
    for (size_t inside = count;; x = glay_box_parent(x)) {
      if (sticky_inline(l->data, x) && !inside--) {
        break;
      }
    }
    if ((r = glay__mark_sticky(l->data->props, l->allocator, style_of(x), &l->flow, l->content_inline, true, l->builder,
             index, x, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* Whether fragment box `b` is inline box `box` or another part of it. */
static bool same_inline_box(const GLAY_Box * b, const GLAY_Box * box, const GLAY_Mode * mode) {
  return b == box || (b && !glay_box_anonymous(b) && glay_box_mode(b) == mode && glay_box_node(b) == glay_box_node(box) &&
                         glay_box_pseudo(b) == glay_box_pseudo(box));
}

/* The pieces of `cb->box` in the lines of `f`, a line box, an anonymous block of them or an initial letter's box (which
   holds the fragments of the boxes in the letter), whose border box is at
   (`x`, `y`) in the container's flow. */
/* The fragments of lines still to look in for an inline box's pieces: a stack, so that no depth of inline boxes takes C
   stack. */
typedef struct InlineCBAt {
  const GLAY_Fragment * f;
  GLAY_Unit x, y;
  bool suppressed;
  size_t i;
} InlineCBAt;

typedef struct InlineCBStack {
  InlineCBAt * items;
  size_t count, capacity;
} InlineCBStack;

static bool inline_cb_push(const GLAY_Allocator * a, InlineCBStack * s, InlineCBAt at) {
  if (s->count == s->capacity) {
    size_t capacity = s->capacity ? s->capacity * 2 : 16;
    InlineCBAt * grown = (InlineCBAt *)a->realloc_fn(a->ctx, s->items, capacity * sizeof *grown);
    if (!grown) {
      return false;
    }
    s->items = grown;
    s->capacity = capacity;
  }
  s->items[s->count++] = at;
  return true;
}

static GLAY_Result inline_cb_in(const GLAY_Allocator * a, InlineCBStack * s, InlineCB * cb, const GLAY_BlockModeData * data,
    const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit x, GLAY_Unit y, bool suppressed, bool * clamped,
    GLAY_Error * error) {
  InlineCBAt first = {f, x, y, suppressed, 0};
  s->count = 0;
  bool ok = inline_cb_push(a, s, first);
  while (ok && s->count) {
    InlineCBAt * in = &s->items[s->count - 1];
    size_t i = in->i++;
    if (i == glay_fragment_child_count(in->f)) {
      s->count--;
      continue;
    }
    const GLAY_Fragment * c = glay_fragment_child(in->f, i);
    const GLAY_Box * box = glay_fragment_box(c);
    GLAY_LogicalOffset at = glay_fragment_child_offset(in->f, i);
    InlineCBAt child = {c, glay_unit_add(in->x, at.inline_offset, clamped), glay_unit_add(in->y, at.block_offset, clamped),
        in->suppressed || glay_fragment_child_suppressed(in->f, i), 0};
    if (same_inline_box(box, cb->box, &data->inl->inline_mode)) {
      inline_cb_piece(cb, in->f, child.x, child.y, glay_fragment_size_in(c, flow), clamped);
      cb->shown = cb->shown || !child.suppressed;
    }
    else if (!box || glay_box_anonymous(box) || glay_box_mode(box) == &data->inl->inline_mode) {
      ok = inline_cb_push(a, s, child); /* (`in` may move) */
    }
  }
  if (!ok) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory finding an inline containing block", NULL);
    return GLAY_ERR_OOM;
  }
  return GLAY_OK;
}

/* Find the containing blocks that are inline boxes among this container's out-of-flow boxes. */
static GLAY_Result oof_inline_cbs(const GLAY_BlockModeData * data, const GLAY_Box * owner, BlockLocal * l, GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  InlineCBStack stack = {NULL, 0, 0};
  for (size_t i = 0; r == GLAY_OK && data->inl && !data->anonymous && i < l->oof.count; i++) {
    GLAY_Oof * e = &l->oof.items[i];
    const GLAY_Box * inline_box;
    const GMARK_CSS_Computed_Style * style;
    GLAY_Edges padding, border;
    InlineCB cb;
    GLAY_Unit low, size, height;
    if (e->done ||
        !(inline_box = inline_cb_of(data, e->box, owner,
              glay__position(data->props, style_of(e->box)) == GLAY_POSITION_FIXED))) {
      continue;
    }
    style = style_of(inline_box);
    memset(&cb, 0, sizeof cb);
    cb.box = inline_box;
    cb.rtl = gmark_css_flow_used_direction(&l->flow) != gmark_css_computed_flow(style).direction;
    for (size_t k = 0; k < glay__fragment_builder_child_count(l->builder); k++) {
      GLAY_LogicalOffset at;
      const GLAY_Fragment * c = glay__fragment_builder_child(l->builder, k, &at);
      const GLAY_Box * box = glay_fragment_box(c);
      if (r == GLAY_OK && (!box || glay_box_anonymous(box))) {
        r = inline_cb_in(l->allocator, &stack, &cb, data, c, &l->flow, at.inline_offset, at.block_offset,
            glay__fragment_builder_child_suppressed(l->builder, k), &l->clamped, error);
      }
    }
    if (r != GLAY_OK) {
      break;
    }
    if (!cb.found) {
      /* One in a ruby annotation with no text of its own has no fragment: it is empty there, as tall as the line that
         would hold what is in it, at that box's static position. */
      GLAY_LogicalOffset at = {glay_unit_zero(), glay_unit_zero()};
      if (e->child != SIZE_MAX) {
        (void)glay__fragment_builder_child(l->builder, e->child, &at);
      }
      cb.start = cb.end = glay_unit_add(at.inline_offset, e->rect.offset.inline_offset, &l->clamped);
      cb.block_start = glay_unit_add(at.block_offset, e->rect.offset.block_offset, &l->clamped);
      cb.block_end = glay_unit_add(cb.block_start, e->rect.size.block_size, &l->clamped);
      cb.shown = true;
    }
    if ((r = glay__read_padding_border(data->props, style, &l->flow, l->content_inline, &padding, &border, &l->clamped,
             error)) != GLAY_OK) {
      break;
    }
    /* Its padding box: what CSS 2 §10.1 and both browsers take, where css-position-3 says content edges. */
    cb.start = cb.rtl ? glay_unit_sub(cb.start, border.inline_end, &l->clamped)
                      : glay_unit_add(cb.start, border.inline_start, &l->clamped);
    cb.end = cb.rtl ? glay_unit_add(cb.end, border.inline_start, &l->clamped)
                    : glay_unit_sub(cb.end, border.inline_end, &l->clamped);
    cb.block_start = glay_unit_add(cb.block_start, border.block_start, &l->clamped);
    cb.block_end = glay_unit_sub(cb.block_end, border.block_end, &l->clamped);
    size = glay_unit_max_of(cb.rtl ? glay_unit_sub(cb.start, cb.end, &l->clamped)
                                   : glay_unit_sub(cb.end, cb.start, &l->clamped),
        glay_unit_zero());
    low = cb.rtl ? glay_unit_sub(cb.start, size, &l->clamped) : cb.start;
    height = glay_unit_max_of(glay_unit_sub(cb.block_end, cb.block_start, &l->clamped), glay_unit_zero());
    e->inline_cb = true;
    e->cb_box = inline_box;
    e->sticky = NULL;
    for (const GLAY_Box * x = inline_box; x && x != owner && !e->sticky; x = glay_box_parent(x)) {
      e->sticky = sticky_inline(data, x) ? x : NULL;
    }
    e->suppressed = !cb.shown;
    e->cb.offset.inline_offset = low;
    e->cb.offset.block_offset = cb.block_start;
    e->cb.size.inline_size = size;
    e->cb.size.block_size = height;
    e->cb_flow = l->flow;
    e->cb_flow.direction = gmark_css_computed_flow(style).direction;
  }
  l->allocator->free_fn(l->allocator->ctx, stack.items);
  return r;
}

/* The out-of-flow boxes the child just placed propagated. */
static GLAY_Result oof_from_child(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  return glay__oof_take(l->allocator, &l->oof, res, &l->flow, glay__fragment_builder_child_count(l->builder) - 1, &l->clamped,
      error);
}

static GLAY_Result oof_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  return refusal_add(l->allocator, l, box, feature, step, error);
}

static void oof_absorb(void * user, const GLAY_Dependencies * deps) {
  absorb((BlockLocal *)user, deps);
}

static GLAY_Result oof_took(void * user, const GLAY_LayoutResult * res, GLAY_Error * error) {
  BlockLocal * l = (BlockLocal *)user;
  return refusals_take(l->allocator, l, res, error);
}

/* The rectangle from `from` to the content's end edges with the padding past them, and to the margin areas of a grid's items
   without it: `place-content: end`, which the padding makes room for, aligns the grid's tracks (CSS Overflow 3,
   #scrollable-overflow-calculation). */
static GLAY_LogicalRect inflow_rect(BlockLocal * l, GLAY_LogicalOffset from) {
  GLAY_LogicalRect r;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit ie = glay_unit_add(l->inflow_inline_end, l->padding.inline_end, &l->clamped);
  GLAY_Unit be = glay_unit_add(l->inflow_block_end, l->padding.block_end, &l->clamped);
  if (l->has_item_reach) {
    ie = glay_unit_max_of(ie, l->item_reach[0]);
    be = glay_unit_max_of(be, l->item_reach[1]);
  }
  r.offset = from;
  r.size.inline_size = glay_unit_max_of(glay_unit_sub(ie, from.inline_offset, &l->clamped), zero);
  r.size.block_size = glay_unit_max_of(glay_unit_sub(be, from.block_offset, &l->clamped), zero);
  return r;
}

/* Ready the out-of-flow boxes the box is the containing block of, its size `l->size` known: its padding box, inside the
   scrollbar gutters (CSS Positioned Layout 3, 2.1; CSS Overflow 3). The others go on up with its answer. */
static GLAY_Result oof_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  glay__anchor_free(s);
  memset(s, 0, sizeof *s);
  if (!l->oof.count) {
    return GLAY_OK;
  }
  if (!data->anonymous && !data->embedded) {
    glay__oof_contains(data->props, glay_step_box(step), false, &s->absolute, &s->fixed);
  }
  if ((r = oof_inline_cbs(data, glay_step_box(step), l, error)) != GLAY_OK) {
    return r;
  }
  s->props = data->props;
  s->allocator = l->allocator;
  s->holder_box = glay_step_box(step);
  s->max_options = glay__box_tree_max_options(glay__box_tree(glay_step_box(step)));
  s->max_layouts = glay__box_tree_max_layouts(glay__box_tree(glay_step_box(step)));
  s->tree = data->inl ? data->inl->tree : NULL;
  s->inline_mode = data->inl ? &data->inl->inline_mode : NULL;
  s->flow = l->flow;
  s->holder = l->size;
  s->cb.offset.inline_offset = l->border.inline_start;
  s->cb.offset.block_offset = glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped);
  s->cb.size.inline_size = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(l->size.inline_size, l->border.inline_start, &l->clamped), l->border.inline_end, &l->clamped),
      zero);
  s->cb.size.block_size = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(l->size.block_size, l->fs_growth, &l->clamped),
                                      l->border.block_start, &l->clamped),
                        l->border.block_end, &l->clamped),
          l->gutter_block, &l->clamped),
      zero);
  s->scrollport = &l->scrollport;
  s->environment = glay_step_space(step)->environment;
  s->scrolls = l->ov.scroll;
  if (data->grid) {
    s->grid = l->grid;
    s->grid_origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    s->grid_origin.block_offset = content_block_start(l);
  }
  if (s->scrolls) {
    /* The scrollable containing block: the padding box, grown to the in-flow content and the end padding past it
       (css-position-4, "Scrollable Containing Block"). */
    s->extent = s->cb;
    s->has_extent = true;
    if (l->has_inflow) {
      GLAY_LogicalRect in = inflow_rect(l, s->cb.offset);
      glay__logical_rect_union(&s->extent, &in, &l->clamped);
    }
  }
  s->user = l;
  s->refuse = oof_refuse;
  s->absorb = oof_absorb;
  s->took = oof_took;
  s->clamped = &l->clamped;
  return GLAY_OK;
}

static GLAY_Result legend_place(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_Error * error);

/* Where the content of the box starts: its inline formatting context, or its first in-flow child. */
static GLAY_Result content_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  if (l->legend && !l->legend_done) {
    l->on_legend = true;
    l->child = l->legend; /* first, since its size is the block-start border's (legend_place()) */
    return GLAY_OK;
  }
  if (data->flex) {
    l->child = NULL; /* its items are flex.c's (flex_content()) */
    return GLAY_OK;
  }
  if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
    /* An inline formatting context (CSS 2 §9.4.2): its atomic inlines laid out, then its lines, in one go. */
    l->ifc = true;
    l->child = NULL;
    return atoms_find(data, step, l, error);
  }
  return in_flow_noting(l, glay_box_first_child(glay_step_box(step)), &l->child, error);
}

/* Place the outside marker against the principal box (CSS Lists 3, `list-style-position: outside`): on its inline-start
   side, by the directionality `marker-side` names (the list item's, or its parent's under `match-parent`), its edge
   against the principal box's border edge, and its baseline on the list item's first baseline, which is its first line
   box's, the list item's own or a descendant's (CSS Align 3, 9.1). A list item with no line box at all has the marker
   at the top of its content box. The spec leaves the placement to the UA; both pinned browsers place it so (the
   corpus's marker cases; design.md §12, list markers). */
static GLAY_Result place_marker(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_Fragment * mf = glay_layout_result_fragment(l->marker_res);
  GLAY_LogicalSize size = glay_fragment_size_in(mf, &l->flow);
  GLAY_Baselines mb = glay_fragment_baselines(mf);
  const GMARK_CSS_Value * side = gmark_css_computed_root(style_of(box), data->props->marker_side);
  GLAY_LogicalOffset at;
  bool end_side = false;
  if (glay__is_keyword(side, "match-parent")) {
    /* The parent element's directionality: the parent box's (an anonymous block box's is its parent's). The root's
       parent is the initial containing block, which is no element: the root's own. */
    const GLAY_Box * parent = glay_box_parent(box);
    while (parent && glay_box_anonymous(parent) && glay_box_parent(parent)) {
      parent = glay_box_parent(parent);
    }
    if (parent && glay_box_parent(parent) && style_of(parent)) {
      end_side = gmark_css_computed_flow(style_of(parent)).direction != l->flow.direction;
    }
  }
  at.inline_offset = end_side ? l->inline_size : glay_unit_sub(glay_unit_zero(), size.inline_size, &l->clamped);
  if (l->baselines.has_first) {
    /* Aligned on the item's dominant baseline by its own of that kind, not by the one each exports. */
    double move = 0;
    GLAY_Unit by;
    GLAY_Result r = glay__inline_marker_offset(data->inl, style_of(box), l->baseline_source, glay__fragment_baseline_source(mf),
        &move, &l->clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
    if (!glay_unit_from_measure(move, &by, &l->clamped)) {
      return fail(error, GLAY_ERR_INTERNAL, "A list marker's baseline was measured as not a number", "layout-inline");
    }
    at.block_offset = glay_unit_add(glay_unit_sub(l->baselines.first, mb.has_first ? mb.first : glay_unit_zero(), &l->clamped), by,
        &l->clamped);
  }
  else {
    at.block_offset = content_block_start(l);
  }
  {
    /* ::marker takes no margin properties (CSS Lists 3, 3.1.1): its used margins are 0. */
    GLAY_Unit margin[4] = {0};
    GLAY_Result r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(mf), at, error);
    if (r == GLAY_OK) {
      glay__fragment_builder_set_child_margins(l->builder, glay__fragment_builder_child_count(l->builder) - 1, margin);
    }
    return r;
  }
}

/* Grow the in-flow content's end edges (BlockLocal) to `inline_end` and `block_end`. */
static void inflow_reach(BlockLocal * l, GLAY_Unit inline_end, GLAY_Unit block_end) {
  if (!l->has_inflow) {
    l->has_inflow = true;
    l->inflow_inline_end = inline_end;
    l->inflow_block_end = block_end;
    return;
  }
  l->inflow_inline_end = glay_unit_max_of(l->inflow_inline_end, inline_end);
  l->inflow_block_end = glay_unit_max_of(l->inflow_block_end, block_end);
}

/* A line box placed at `at` (in this box's flow) as in-flow content: its block extent, and along it what it holds, its
   overflow (its text's extent and what its inline boxes and atomic inlines add, inline.c) as layout placed it, before
   any transform: a transformed atomic inline adds its projected box to the scrollable overflow (its contribution), and
   the end padding is not added past that (both pinned browsers, the corpus's transform-end-padding). */
static void inflow_line(BlockLocal * l, const GLAY_Fragment * line, GLAY_LogicalOffset at) {
  GLAY_LogicalSize ls = glay_fragment_size_in(line, &l->flow);
  GLAY_LogicalRect o = glay__fragment_inflow(line);
  GLAY_Unit ie = glay_unit_add(at.inline_offset, glay_unit_add(o.offset.inline_offset, o.size.inline_size, &l->clamped), &l->clamped);
  inflow_reach(l, ie, glay_unit_add(at.block_offset, ls.block_size, &l->clamped));
}

/* The next atomic inline to lay out for the inter-character columns, from `l->atom`: before the heights are found
   (`all`), every one in a column, which in a measure has none laid out yet; after, those that read theirs. */
static void atom_column_next(const GLAY_BlockModeData * data, BlockLocal * l, bool all) {
  while (l->atom < l->atom_count && !(atom_in_column(data, l, l->atoms[l->atom].box) &&
                                         (all || glay__inline_reads_column(data->inl, l->atoms[l->atom].box)))) {
    l->atom++;
  }
}

/* The heights of the paragraph's inter-character columns (glay__inline_column_heights()), for a content box `width` wide;
   then the atomic inlines that read them are laid out again. */
static GLAY_Result columns_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit width, int pass,
    GLAY_Error * error) {
  GLAY_Result r = glay__inline_column_heights(data->inl, glay_step_box(step), &l->flow, width, &l->child_percent_block, l->atoms,
      l->atom_count, pass, &l->columns, glay_step_allocator(step), &l->clamped, error);
  l->columns_found = true;
  l->atom = 0;
  return r;
}

/* Lay the inline formatting context out, its atomic inlines laid out: its lines are its content. A line box stops margins
   collapsing as a child box does; a phantom one is not there (CSS 2 §9.4.2). */
/* A line box in the box with `room` left on it, among those `text-group-align` takes together. */
static void line_room_take(BlockLocal * l, GLAY_Unit room) {
  l->line_room = l->has_line_room ? glay_unit_min_of(l->line_room, room) : room;
  l->has_line_room = true;
}

/* A fragment's physical size. */
static GLAY_Result physical_extent(const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Unit * width, GLAY_Unit * height,
    bool * clamped, GLAY_Error * error) {
  GLAY_LogicalRect r;
  GLAY_PhysicalRect p;
  GLAY_Result result;
  memset(&r, 0, sizeof r);
  r.size = glay_fragment_size_in(f, flow);
  if ((result = glay_logical_to_physical(flow, glay_unit_zero(), glay_unit_zero(), &r, &p, clamped)) != GLAY_OK) {
    return fail(error, result, "A fragment's size would not turn into a physical one", NULL);
  }
  *width = p.width;
  *height = p.height;
  return GLAY_OK;
}

/* A fragment being searched: its next child, and where it is in the line, physical px. */
typedef struct Seek {
  const GLAY_Fragment * f;
  size_t next;
  double x, y;
} Seek;

/* Where the fragment of atomic inline `want` is in line fragment `line` of a box in `flow`: `*found`, and its offset in the line in
   `*at`. It can be any depth down, in the fragments of ruby and initial letters, and in one of another writing mode. */
static GLAY_Result find_atom(const BlockLocal * l, const GLAY_Fragment * line, const GLAY_Box * want, bool * found,
    GLAY_LogicalOffset * at, bool * clamped, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  Seek first = {line, 0, 0, 0}, * stack = &first, * grown = NULL;
  size_t depth = 1, cap = 1;
  GLAY_Result r = GLAY_OK;
  *found = false;
  while (depth && !*found && r == GLAY_OK) {
    Seek * s = &stack[depth - 1];
    double x = 0, y = 0;
    const GLAY_Fragment * c;
    const GLAY_Box * box;
    if (s->next >= glay_fragment_child_count(s->f)) {
      depth--;
      continue;
    }
    c = glay_fragment_child(s->f, s->next);
    glay__fragment_child_origin(s->f, s->next++, &x, &y);
    x += s->x;
    y += s->y;
    box = glay_fragment_box(c);
    if (box == want) {
      GLAY_PhysicalRect p;
      GLAY_Unit width, height;
      if (!glay_unit_from_measure(x, &p.x, clamped) || !glay_unit_from_measure(y, &p.y, clamped)) {
        r = fail(error, GLAY_ERR_INTERNAL, "An atomic inline's position is not a number", NULL);
      }
      else if ((r = physical_extent(c, &l->flow, &p.width, &p.height, clamped, error)) == GLAY_OK &&
          (r = physical_extent(line, &l->flow, &width, &height, clamped, error)) == GLAY_OK) {
        *at = glay__logical_in(&l->flow, width, height, &p, clamped).offset;
        *found = true;
      }
    }
    else if (glay_fragment_child_count(c) && (!box || !l->data->inl || !glay__inline_atomic(l->data->inl, box))) {
      if (depth == cap) {
        Seek * bigger = cap > SIZE_MAX / 2 / sizeof *bigger ? NULL
            : (Seek *)a->malloc_fn(a->ctx, 2 * cap * sizeof *bigger);
        if (!bigger) {
          r = fail(error, GLAY_ERR_OOM, "Out of memory finding an atomic inline", NULL);
          break;
        }
        memcpy(bigger, stack, depth * sizeof *bigger);
        a->free_fn(a->ctx, grown);
        stack = grown = bigger;
        cap *= 2;
      }
      stack[depth++] = (Seek){c, 0, x, y};
    }
  }
  a->free_fn(a->ctx, grown);
  return r;
}

static int box_order(const void * a, const void * b) {
  return glay__box_tree_order(((const GLAY_Oof *)a)->box, ((const GLAY_Oof *)b)->box);
}

/* The out-of-flow boxes that escape the atomic inlines on the lines: their static-position rectangles go where the lines
   put the atomic inline. Those of an atomic inline's twin for the first line, or of the box it twins, that is not on a
   line are the other's. */
static GLAY_Result oof_from_atoms(BlockLocal * l, GLAY_Error * error) {
  GLAY_Result r;
  for (size_t k = 0; k < l->atom_count; k++) {
    const GLAY_LayoutOutputs * o = l->held[k] ? glay_layout_result_outputs(l->held[k]) : NULL;
    bool found = false, twinned;
    if (!o || !o->out_of_flow_count) {
      continue;
    }
    for (size_t i = 0; i < glay__fragment_builder_child_count(l->builder) && !found; i++) {
      GLAY_LogicalOffset line_at, at;
      const GLAY_Fragment * line = glay__fragment_builder_child(l->builder, i, &line_at);
      size_t from = l->oof.count;
      bool here;
      if ((r = find_atom(l, line, l->atoms[k].box, &here, &at, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (!here) {
        continue;
      }
      found = true;
      if ((r = glay__oof_take(l->allocator, &l->oof, l->held[k], &l->flow, i, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      for (size_t j = from; j < l->oof.count; j++) {
        GLAY_Oof * e = &l->oof.items[j];
        e->rect.offset.inline_offset = glay_unit_add(e->rect.offset.inline_offset, at.inline_offset, &l->clamped);
        e->rect.offset.block_offset = glay_unit_add(e->rect.offset.block_offset, at.block_offset, &l->clamped);
      }
    }
    twinned = (k && glay__box_line_twin(l->atoms[k - 1].box) == l->atoms[k].box) ||
        (k + 1 < l->atom_count && glay__box_line_twin(l->atoms[k].box) == l->atoms[k + 1].box);
    if (!found && !twinned) {
      /* One no line shows (in a ruby annotation that is hidden, CSS Ruby 1, 2.4) has nowhere it would have stood: the
         static position is a guess (CSS 2 §10.3.7), the start of the content box. */
      size_t from = l->oof.count;
      if ((r = glay__oof_take(l->allocator, &l->oof, l->held[k], &l->flow, SIZE_MAX, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      for (size_t j = from; j < l->oof.count; j++) {
        GLAY_Oof * e = &l->oof.items[j];
        e->rect.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
        e->rect.offset.block_offset = content_block_start(l);
        e->rect.size.inline_size = e->rect.size.block_size = glay_unit_zero();
      }
    }
  }
  return GLAY_OK;
}

static GLAY_Result lay_inline(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  size_t oofs = l->oof.count;
  GLAY_InlineOut io;
  GLAY_LogicalOffset origin;
  GLAY_Result r;
  origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  origin.block_offset = content_block_start(l);
  data->inl->columns = l->reads_columns ? &l->columns : NULL;
  data->inl->inset_owner = glay_step_box(step);
  data->inl->inset.flow = &l->flow;
  data->inl->inset.inline_size = l->content_inline;
  data->inl->inset.block_size = l->inset_block;
  r = glay__inline_layout(data->inl, glay_step_box(step), &l->flow, l->content_inline, &l->child_percent_block, origin, l->atoms, l->atom_count,
           l->clamp.active && !l->clamp_found ? &l->clamp : NULL, &l->group, l->builder, &l->oof, glay_step_allocator(step),
           &io, &l->clamped, error);
  data->inl->columns = NULL;
  if (r != GLAY_OK) {
    return r;
  }
  if ((r = oof_from_atoms(l, error)) != GLAY_OK) {
    return r;
  }
  if (l->oof.count > oofs + 1) {
    qsort(l->oof.items + oofs, l->oof.count - oofs, sizeof *l->oof.items, box_order);
  }
  if (io.has_line_room) {
    line_room_take(l, io.line_room);
  }
  for (size_t i = 0; i < glay__fragment_builder_child_count(l->builder); i++) {
    GLAY_LogicalOffset at;
    const GLAY_Fragment * line = glay__fragment_builder_child(l->builder, i, &at);
    if (!glay__fragment_builder_child_suppressed(l->builder, i)) {
      inflow_line(l, line, at);
    }
  }
  if (io.has_lines) {
    if (l->leading) {
      l->leading_strut = l->strut;
      l->leading = false;
    }
    l->placed = true;
    l->pos = io.block_size;
    memset(&l->strut, 0, sizeof l->strut);
  }
  l->baselines = io.baselines;
  l->baseline_source = io.baseline_source;
  if (l->clamp.active && !l->clamp_found) {
    l->clamp_passed += io.clamp.passed;
    if (io.clamp.found) {
      /* The clamp point is between two of its lines: the content ends at the last line before it. */
      l->clamp_found = true;
      l->pos = io.clamp_end;
      l->clamp_shrink = glay_unit_max_of(glay_unit_sub(io.clamp.reach, io.clamp_end, &l->clamped), glay_unit_zero());
      clamp_snap(l);
    }
    else {
      l->clamp.lines = io.clamp.lines;
      l->clamp.skip = io.clamp.skip;
    }
  }
  l->child = NULL;
  return GLAY_OK;
}

/* Record on child `index`, the box of l->child just placed, what was used to place it: its margins, one `margin-trim`
   discarded as zero (and the other too where the box collapses through, which makes them one margin), and its insets
   where it is relatively positioned. An anonymous box is no element's. */
static GLAY_Result record_used(BlockLocal * l, size_t index, bool trimmed, bool through, GLAY_Error * error) {
  GLAY_Unit margin[4], inset[4];
  GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
  unsigned sides = 0;
  GLAY_Result r;
  if (glay_box_anonymous(l->child)) {
    l->last_inflow = SIZE_MAX;
    return GLAY_OK;
  }
  glay__physical_edges(&l->flow, l->child_used_start, l->child_used_end, trimmed ? glay_unit_zero() : l->child_margin_start,
      trimmed && through ? glay_unit_zero() : l->child_margin_end, margin);
  glay__fragment_builder_set_child_margins(l->builder, index, margin);
  l->last_inflow = index;
  if ((r = glay__used_relative_insets(l->data->props, style_of(l->child), &basis, &sides, inset, &l->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  if (sides) {
    glay__fragment_builder_set_child_insets(l->builder, index, sides, inset);
  }
  return GLAY_OK;
}

/* Place the child whose answer this is (§8.3.1). */
static GLAY_Result place(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Unit content_start = content_block_start(l);
  GLAY_MarginStrut before = l->strut;
  GLAY_LogicalOffset at;
  bool suppressed = l->clamp_found; /* it follows the clamp point */
  bool trimmed = false;
  bool counted = l->clamp.active && !l->clamp_found && l->child_space.line_clamp.active;
  GLAY_Result r;
  absorb(l, glay_layout_result_deps(res));
  if ((r = refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  /* Its line boxes, unless it begins a formatting context of its own or follows the clamp point. */
  if (o->has_line_room && !suppressed) {
    line_room_take(l, o->line_room);
  }
  if (l->clamp.active && !l->clamp_found &&
      (glay_unit_cmp(l->child_margin_start, glay_unit_zero()) < 0 || glay_unit_cmp(l->child_margin_end, glay_unit_zero()) < 0 ||
          (counted && o->clamp.negative_margins))) {
    l->clamp_negative = true;
  }
  if (l->trim_start && !l->placed) {
    /* CSS Box 4, 4.1: margin-trim discards "The block-start margin of a block-level first child, when trimming at the
       block-start edge" and "Any margin collapsed with these margins": its descendants' that collapse with it, and,
       until something that does not collapse through is placed, every later margin collapsing with them. This box's
       own margin is not trimmed. */
    trimmed = true;
  }
  else {
    glay_margin_strut_append(&before, l->child_margin_start);
    before = strut_join(before, &o->start_margin_strut);
  }
  if (l->leading) {
    /* The margins so far collapse with this box's own block-start margin: they are outside it, and the
       child's border box starts at this box's (§8.3.1: "the top border edge of the box is defined to be the
       same as the parent's"). */
    at.block_offset = content_start;
  }
  else {
    at.block_offset = glay_unit_add(glay_unit_add(content_start, l->pos, &l->clamped), glay_margin_strut_sum(&before),
        &l->clamped);
  }
  if (l->child_orthogonal) {
    GLAY_Unit ms, me, extent = glay_fragment_size_in(f, &l->flow).inline_size;
    glay__solve_inline_margins(l->content_inline, extent, l->child_ms, l->child_me, &ms, &me, &l->clamped);
    (void)me;
    if (l->child_justify != GLAY_ALIGN_NORMAL) {
      ms = justify(l->child_justify, l->child_justify_safety, l->content_inline, l->child_ms, l->child_me, extent, &l->clamped);
    }
    l->child_used_start = used_start_margin(l->child_ms, ms);
    l->child_used_end = end_margin(l->child_justify, l->content_inline, l->child_ms, l->child_me, extent, ms, &l->clamped);
    l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
        &l->clamped);
  }
  at.inline_offset = l->child_inline_offset;
  if (!l->child_orthogonal && glay_fragment_flow(f)->writing_mode == l->flow.writing_mode) {
    /* CSS Align 3, 9.1: a block container's first baseline is its first in-flow child's that has one, its last the
       last such child's. An orthogonal child has none in this axis, and one whose block axis runs the other way
       (vertical-lr in vertical-rl) gives none here either. A scroll container's lines are clipped: its
       baselines are clamped into its border box, and one that is a block container gives its block-end margin edge as its
       last (the legacy rule of #baseline-export), which a flex or grid container does not. */
    GLAY_Baselines cb = glay_fragment_baselines(f);
    GLAY_BaselineSource cs = glay__fragment_baseline_source(f);
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(f);
    if (sc && sc->scroll_container && !fieldset_box(glay_fragment_box(f))) {
      GLAY_Unit size = glay_fragment_size_in(f, &l->flow).block_size;
      cb.first = cb.has_first ? glay_unit_min_of(glay_unit_max_of(cb.first, glay_unit_zero()), size) : size;
      cb.has_first = true;
      cb.last = glay__box_flex_container(glay_fragment_box(f)) && cb.has_last
          ? glay_unit_min_of(glay_unit_max_of(cb.last, glay_unit_zero()), size)
          : glay_unit_add(size, l->child_margin_end, &l->clamped);
      cb.has_last = true;
    }
    if (cb.has_first && !l->baselines.has_first) {
      l->baselines.has_first = true;
      l->baselines.first = glay_unit_add(at.block_offset, cb.first, &l->clamped);
      l->baseline_source.first = cs.first;
    }
    if (cb.has_last) {
      l->baselines.has_last = true;
      l->baselines.last = glay_unit_add(at.block_offset, cb.last, &l->clamped);
      l->baseline_source.last = cs.last;
    }
  }
  if (o->collapsed_through) {
    /* The child's own margins collapse together, and with everything adjoining them: it is placed as if it
       had a bottom border, and the strut carries on past it (§8.3.1). */
    l->strut = before;
    if (!trimmed) {
      glay_margin_strut_append(&l->strut, l->child_margin_end);
    }
  }
  else {
    GLAY_Unit start = glay_unit_sub(at.block_offset, content_start, &l->clamped);
    if (l->leading) {
      l->leading_strut = before;
      l->leading = false;
    }
    l->placed = true;
    l->pos = glay_unit_add(start, glay_fragment_size_in(f, &l->flow).block_size, &l->clamped);
    l->strut = o->end_margin_strut;
    glay_margin_strut_append(&l->strut, l->child_margin_end);
  }
  if (!o->collapsed_through) {
    l->trail_empty = SIZE_MAX;
  }
  else if (l->trail_empty == SIZE_MAX) {
    l->trail_empty = glay__fragment_builder_child_count(l->builder);
    l->trail_reach = l->inflow_block_end;
    l->trail_margin = l->child_margin_end;
  }
  else {
    l->trail_margin = glay_unit_max_of(l->trail_margin, l->child_margin_end);
  }
  if (glay_box_anonymous(l->child)) {
    /* An anonymous block box is no content of its own: its line boxes are this box's in-flow content (but those after a
       clamp point). */
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      GLAY_LogicalOffset lo = glay_fragment_child_offset(f, i);
      if (glay_fragment_child_suppressed(f, i)) {
        continue;
      }
      lo.inline_offset = glay_unit_add(lo.inline_offset, at.inline_offset, &l->clamped);
      lo.block_offset = glay_unit_add(lo.block_offset, at.block_offset, &l->clamped);
      inflow_line(l, glay_fragment_child(f, i), lo);
    }
  }
  else {
    /* An in-flow child's margin box, its margins as specified (CSS Overflow 3, 2.2). */
    GLAY_LogicalSize fs = glay_fragment_size_in(f, &l->flow);
    inflow_reach(l,
        glay_unit_add(glay_unit_add(at.inline_offset, fs.inline_size, &l->clamped), l->child_margin_inline_end, &l->clamped),
        glay_unit_add(glay_unit_add(at.block_offset, fs.block_size, &l->clamped), l->child_margin_end, &l->clamped));
  }
  {
    /* `position: relative` moves the fragment from where the flow put it (`at`, which the margins, baselines and in-flow
       reach above are of): the box's own insets, and those of the inline boxes it breaks. */
    GLAY_LogicalOffset moved = at;
    if (!glay_box_anonymous(l->child)) {
      GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
      const GLAY_Box * split = glay__box_split_in(l->child);
      if (split && !l->split_pass) {
        l->split_pass = glay__box_new_pass(split);
      }
      if ((r = glay__relative_offset(l->data->props, style_of(l->child), &basis, &moved, &l->clamped, error)) != GLAY_OK ||
          (split &&
              (r = glay__relative_chain(l->data->props, l->data->inl, split, l->box, &basis, l->split_pass, &moved,
                  &l->clamped, error)) != GLAY_OK)) {
        return r;
      }
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK ||
        (r = record_used(l, glay__fragment_builder_child_count(l->builder) - 1, trimmed, o->collapsed_through, error)) !=
            GLAY_OK ||
        (r = mark_split_sticky(l, glay__fragment_builder_child_count(l->builder) - 1, error)) != GLAY_OK ||
        (!glay_box_anonymous(l->child) &&
            (r = glay__mark_sticky(l->data->props, l->allocator, style_of(l->child), &l->flow, l->content_inline, false, l->builder,
                 glay__fragment_builder_child_count(l->builder) - 1, NULL, &l->clamped, error)) != GLAY_OK)) {
      return r;
    }
  }
  if ((r = oof_from_child(l, res, error)) != GLAY_OK) {
    return r;
  }
  if (suppressed) {
    return glay_fragment_builder_suppress_child(l->builder, glay__fragment_builder_child_count(l->builder) - 1, error);
  }
  if (counted) {
    /* What the child did with the clamp: its lines and opportunities counted, or the clamp point inside it. */
    l->clamp_passed += o->clamp.passed;
    if (o->clamp.found) {
      l->clamp_found = true;
      l->clamp_from = glay__fragment_builder_child_count(l->builder);
      l->clamp_shrink = glay_unit_max_of(glay_unit_sub(o->clamp.reach, glay_fragment_size_in(f, &l->flow).block_size, &l->clamped),
          glay_unit_zero());
      clamp_snap(l);
    }
    else {
      l->clamp.lines = o->clamp.lines;
      l->clamp.skip = o->clamp.skip;
    }
  }
  l->clamp_any = true;
  return GLAY_OK;
}

/* What the box's containment gives it (contain.c): none for an anonymous box (its style is its parent's) or a ::marker
   (`contain` and `content-visibility` do not apply to one, CSS Lists 3, 3.1.1). A box that skips its contents has size
   containment (CSS Containment 2, 4), which `content-visibility: auto` gives only then (glay__box_skip()), and its
   `contain-intrinsic-*: auto` read the element's last remembered size. Box generation made the box independent where it
   is. */
static GLAY_Result read_containment(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GLAY_Containment c;
  bool horizontal, skipping;
  GLAY_Result r;
  l->contain_inline = l->contain_block = l->contain_layout = l->contain_paint = false;
  l->cis_inline = l->cis_block = glay_unit_zero();
  if (data->anonymous || glay__pseudo_marker(glay_box_pseudo(box))) {
    return GLAY_OK;
  }
  glay__containment_read(data->props, style, &c);
  skipping = glay__box_skip(box)->skipping;
  l->contain_layout = c.layout;
  l->contain_paint = c.paint;
  /* `inline-size` contains the box's own inline axis (3.2.1), `size` both. */
  l->contain_inline = c.size || c.inline_size || skipping;
  l->contain_block = c.size || skipping;
  horizontal = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  if (l->contain_inline && (r = glay__contain_used(data->props, box, style, horizontal, &l->cis_inline, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (l->contain_block && (r = glay__contain_used(data->props, box, style, !horizontal, &l->cis_block, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  l->empty_inline = l->contain_inline && glay__contain_empty(data->props, box, style, horizontal);
  l->empty_block = l->contain_block && glay__contain_empty(data->props, box, style, !horizontal);
  return GLAY_OK;
}

/* The box's used overflow, scrollbars and gutters (overflow.c). A box whose overflow is laid out elsewhere reads as
   `visible`: an anonymous box (`overflow` is not inherited, and none of its box properties apply), the one whose values
   went to the viewport (CSS Overflow 3, 3.3), and one whose scrollbars box generation refused (a refused value is laid
   out as its initial one). A scrollbar shows for `scroll`, and for `auto` once layout found the content overflowing
   (finish()); in a measure `scroll` and `scrollbar-gutter: stable` take room here, and an `auto` scrollbar's room where
   it shows at an intrinsic size (measure_scrollbar()). */
static GLAY_Result read_overflow(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GMARK_CSS_Computed_Style * style = style_of(box);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_Result r;
  if (data->anonymous || (data->viewport && data->viewport->source && glay_box_pseudo(box) == GLAY_PSEUDO_NONE &&
                             glay_box_node(box) == data->viewport->source)) {
    style = NULL;
  }
  if ((r = glay__overflow_read(data->props, style, space->environment, &l->ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  /* Paint containment clips as `overflow: clip` (CSS Containment 2, 3.3), the root's and a propagation source's too:
     what went to the viewport is their `overflow`, not their containment. */
  if (l->contain_paint &&
      (r = glay__overflow_paint_contain(data->props, style_of(box), &l->ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (l->ov.scroll) {
    l->reads_environment = true; /* the scrollbars' thickness */
    l->inline_bar = l->inline_bar || glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
    l->block_bar = l->block_bar || glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
  }
  glay__overflow_gutters(&l->ov, &l->flow, l->inline_bar, l->block_bar, &l->gutter);
  return GLAY_OK;
}

/* A scrollport's inner size in one axis, as CSS Writing Modes 4, 7.3.1 reads it: its size there if that is fixed,
   clamped by its min and max as a used size is, else its max if that is fixed, floored by its min if that is, else
   indefinite. Fixed is a length or a percentage: the term is not defined there, and CSS Sizing 3 names "fixed sizes
   (such as <length>s and <percentage>s)" (box-sizing). A percentage is of the containing block's size in the axis
   (`basis`); where that is indefinite it behaves as `auto` (CSS 2 §10.5) or as `none` (§10.7), so it is not fixed.
   Both pinned browsers fall back on the initial containing block under a scroll container whose size is a percentage
   (the corpus's wm-orthogonal-scroll-fixed, ruled against both). In content-box terms (`pb` the axis's padding and
   border, taken off under border-box sizing), less the scrollbar gutters in the axis. */
static GLAY_Result scrollport_inner(const GLAY_SizeValue * size, const GLAY_SizeValue * min, const GLAY_SizeValue * max,
    const GLAY_Unit * basis, bool bb, GLAY_Unit pb, GLAY_Unit gutters, GLAY_Size * out, bool * clamped, GLAY_Error * error) {
  const GLAY_SizeValue * sv[3] = {size, min, max};
  GLAY_Unit v[3];
  bool has[3] = {false, false, false};
  GLAY_Result r;
  out->kind = GLAY_SIZE_INDEFINITE;
  out->value = glay_unit_zero();
  for (int i = 0; i < 3; i++) {
    v[i] = glay_unit_zero();
    /* With no basis a percentage reads as not fixed; block_axis() reads nothing else but the stretch keywords, which
       are not lengths. */
    if (sv[i]->kind == GLAY_SV_LENGTH &&
        (r = glay__block_axis(sv[i], basis, NULL, glay_unit_zero(), bb, pb, &v[i], &has[i], NULL, clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if (has[0]) {
    if (has[2]) {
      v[0] = glay_unit_min_of(v[0], v[2]);
    }
  }
  else if (has[2]) {
    v[0] = v[2];
  }
  else {
    return GLAY_OK;
  }
  if (has[1]) {
    v[0] = glay_unit_max_of(v[0], v[1]);
  }
  out->kind = GLAY_SIZE_DEFINITE;
  out->value = glay_unit_max_of(glay_unit_sub(v[0], gutters, clamped), glay_unit_zero());
  return GLAY_OK;
}

/* The scrollport this box's children's spaces carry (CSS Writing Modes 4, 7.3.1, "the nearest ancestor scrollport"):
   its own when it is a scroll container, from its sizing properties (the block axis's `size`, `min` and `max` are
   begin()'s, with `block_basis` its percentages' basis), else the space's, turned into this box's flow (an orthogonal
   box's inline axis is its space's block axis). */
static GLAY_Result scrollport_begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l,
    const GLAY_SizeValue * size, const GLAY_SizeValue * min, const GLAY_SizeValue * max, const GLAY_Unit * block_basis, bool bb,
    GLAY_Unit pb_block, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = style_of(glay_step_box(step));
  /* The inline axis's percentages are of the containing block's size in that axis: its inline size, or for an
     orthogonal box its block size. */
  const GLAY_Size * ipct = l->orthogonal ? &space->percent_block : &space->percent_inline;
  const GLAY_Unit * inline_basis = ipct->kind == GLAY_SIZE_DEFINITE ? &ipct->value : NULL;
  GLAY_SizeValue isz[3];
  GLAY_Unit pb_inline, gutters_inline;
  GLAY_Result r;
  if (!l->ov.scroll) {
    l->scrollport.inline_size = l->orthogonal ? space->scrollport.block_size : space->scrollport.inline_size;
    l->scrollport.block_size = l->orthogonal ? space->scrollport.inline_size : space->scrollport.block_size;
    return GLAY_OK;
  }
  for (int i = 0; i < 3; i++) {
    if ((r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(data->props, &l->flow, true, i), &isz[i], error)) != GLAY_OK) {
      return r;
    }
  }
  /* The border here holds the inline gutters (begin()), which are not padding or border. */
  gutters_inline = glay_unit_add(l->gutter.inline_start, l->gutter.inline_end, &l->clamped);
  pb_inline = glay_unit_sub(glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
                                glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped),
      gutters_inline, &l->clamped);
  if ((r = scrollport_inner(&isz[0], &isz[1], &isz[2], inline_basis, bb, pb_inline, gutters_inline, &l->scrollport.inline_size,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  return scrollport_inner(size, min, max, block_basis, bb, pb_block, l->gutter_block, &l->scrollport.block_size, &l->clamped,
      error);
}

/* Whether a flex container of `style` is a row that wraps. */
static bool wrapping_row(const GLAY_BlockModeData * data, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * wrap = style ? glay__value_single(gmark_css_computed_root(style, data->props->flex_wrap)) : NULL;
  bool column, reverse;
  glay__flex_direction(data->props, style, &column, &reverse);
  return wrap && !glay__is_keyword(wrap, "nowrap") && !column && !glay__legacy_box(data->props, style);
}

/* What layout and a measure both read of the box: its flow, padding and border, and its block axis. A measure (`measuring`)
   has no used inline size yet, and makes no fragment. */
static GLAY_Result begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GLAY_SizeValue size, min, max;
  GLAY_Unit pb_block, v, zero = glay_unit_zero(), pbasis, block_margins = glay_unit_zero();
  bool definite, bb, automatic, out_of_flow;
  const GLAY_Unit * basis;
  const GLAY_Unit * available = NULL;
  const GLAY_Size * imposed;
  GLAY_Result r;
  if (!style) {
    return fail(error, GLAY_ERR_INTERNAL, "A block box has no style", NULL);
  }
  /* The root's used writing mode and direction are the principal writing mode, which is the space's; an anonymous
     block box's are its parent's used ones. */
  l->flow = gmark_css_computed_flow(style);
  if (data->principal || data->anonymous) {
    l->flow.writing_mode = space->flow.writing_mode;
    l->flow.direction = space->flow.direction;
  }
  l->orthogonal = gmark_css_flow_axis(&l->flow, true) != gmark_css_flow_axis(&space->flow, true);
  if (!measuring) {
    /* The space is in the containing block's flow: an orthogonal box's own inline size is the space's block-axis one. */
    const GLAY_Size * fixed = l->orthogonal ? &space->fixed_block : &space->fixed_inline;
    if (fixed->kind != GLAY_SIZE_DEFINITE) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box was laid out without its used inline size",
          l->orthogonal ? "fixed_block" : "fixed_inline");
    }
    l->inline_size = fixed->value;
  }
  l->independent = data->independent;
  /* An anonymous block box's style is its parent's, whose property is the parent's own. */
  {
    uint8_t own = !measuring && !data->anonymous && data->inl ? glay__inline_text_group(data->inl, style) : 0;
    if (own != GLAY_TEXT_GROUP_NONE) {
      l->group_own = true;
      l->group.align = own; /* with the space a pass before this one found (`group_found`), else none */
    }
    else if (!l->independent) {
      l->group = glay_step_space(step)->text_group;
    }
  }
  if (!data->flex) {
    /* A single-line flex container's content is not aligned by align-content (CSS Flexbox 1, 8.4). */
    glay__align_content(data->props, style_of(glay_step_box(step)), &l->align, &l->align_safety);
  }
  l->flex_item = glay__box_flex_container(glay_box_parent(box)) && glay__box_out_of_flow(box) == GLAY_IN_FLOW &&
                 !glay__box_legend(box);
  /* An anonymous block box's style is its parent's, but it holds only inline-level content, whose margins margin-trim
     does not touch ("It has no effect on any margins of inline-level descendants"). */
  glay__margin_trim(data->props, style_of(glay_step_box(step)), &l->trim_start, &l->trim_end);
  if (data->flex) {
    /* `margin-trim` applies to block and multi-column containers (CSS Box 4): a flex container trims nothing, as in
       both pinned browsers. */
    l->trim_start = l->trim_end = false;
  }
  if ((r = read_containment(data, box, l, error)) != GLAY_OK) {
    return r;
  }
  /* Padding percentages are of the containing block's inline size. It is indefinite only while the containing block is
     itself being measured, where an orthogonal child is laid out to find its contribution: the percentage is cyclic, and
     resolves against zero (CSS Sizing 3, 5.2.1). */
  pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : zero;
  l->margin_basis = pbasis;
  if ((r = glay__read_padding_border(props, style, &l->flow, pbasis, &l->padding, &l->border, &l->clamped, error)) != GLAY_OK ||
      (r = read_overflow(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  if (l->flex_item) {
    /* CSS Box Alignment 3, 9.3: baseline content-alignment "effectively increases the padding on the box". */
    l->padding.block_start = glay_unit_add(l->padding.block_start, space->baseline_shim.start, &l->clamped);
    l->padding.block_end = glay_unit_add(l->padding.block_end, space->baseline_shim.end, &l->clamped);
  }
  /* The inline-axis gutters sit between the border and the padding (CSS Overflow 3, scrollbar-gutter): the content box
     and every child's offset are inside them, as inside a border, which they are counted with from here on (the
     padding box is the border box less the border without them, finish()). The block-axis one is not: the block size
     a box's height gives holds it, so it comes out of its children's room below. */
  if (data->embedded) {
    /* The rectangle is the containing block of every box inside: the root's own edges take no room. */
    memset(&l->padding, 0, sizeof l->padding);
    memset(&l->border, 0, sizeof l->border);
  }
  l->border.inline_start = glay_unit_add(l->border.inline_start, l->gutter.inline_start, &l->clamped);
  l->border.inline_end = glay_unit_add(l->border.inline_end, l->gutter.inline_end, &l->clamped);
  l->gutter_block = glay_unit_add(l->gutter.block_start, l->gutter.block_end, &l->clamped);
  l->content_inline = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(l->inline_size, l->padding.inline_start, &l->clamped),
                                                  l->padding.inline_end, &l->clamped),
                                     l->border.inline_start, &l->clamped),
          l->border.inline_end, &l->clamped),
      glay_unit_zero());
  if (data->anonymous) {
    /* Its style is its parent's, and none of its box properties apply: no padding or border, an `auto` size. */
    memset(&l->padding, 0, sizeof l->padding);
    memset(&l->border, 0, sizeof l->border);
    l->content_inline = l->inline_size;
  }
  pb_block = glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
      glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped);
  bb = glay__border_box(props, style);
  if ((r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 0), &size, error)) != GLAY_OK ||
      (r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 1), &min, error)) != GLAY_OK ||
      (r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 2), &max, error)) != GLAY_OK) {
    return r;
  }
  if (data->anonymous || data->embedded ||
      (l->flex_item && !measuring && space->flex_block == GLAY_FLEX_BLOCK_CONTENT)) {
    /* A flex item asked for its content's block size (CSS Flexbox 1, 9.2: its own sizes and its min and max are
       ignored in the flex base size) lays its content out as an automatic block size. */
    size.kind = GLAY_SV_AUTO;
    min.kind = GLAY_SV_AUTO;
    max.kind = GLAY_SV_NONE;
    size.calc = min.calc = max.calc = NULL;
  }
  out_of_flow = glay__box_out_of_flow(box) != GLAY_IN_FLOW;
  if (!measuring && (l->orthogonal || out_of_flow) && !data->anonymous &&
      !l->flex_item && (l->orthogonal ? &space->fixed_inline : &space->fixed_block)->kind == GLAY_SIZE_DEFINITE &&
      size.kind == GLAY_SV_AUTO) {
    /* An orthogonal box whose parent's justify-self: stretch applies (CSS Box Alignment 3, 6.1: "sets the box's used
       size to the length necessary to make its outer size as close to filling the alignment container as possible
       while still respecting the constraints imposed by min-height/min-width/max-height/max-width"): its parent says so
       by a fixed size in its own inline axis, this box's block axis, and its automatic block size is stretch-fit
       sizing, as `stretch` would make it. An absolutely positioned box's containing block says the same of one that
       stretches, in either orientation (absolute.c). */
    size.kind = GLAY_SV_STRETCH;
  }
  if (l->flex_item && space->flex_block == GLAY_FLEX_BLOCK_STRETCH && size.kind == GLAY_SV_AUTO && !size.calc) {
    size.kind = GLAY_SV_STRETCH;
  }
  if (glay__size_is_stretch(size.kind) || glay__size_is_stretch(min.kind) || glay__size_is_stretch(max.kind)) {
    /* Stretch-fit sizing in the block axis fits the margin box to the containing block's content box, which the parent
       offers as the available block size (an orthogonal box's block axis is its containing block's inline axis); its
       margins as specified, `auto` as zero, margin collapsing ignored (CSS Sizing 4, stretch()). */
    const GLAY_Size * avail = l->orthogonal ? &space->available_inline : &space->available_block;
    GLAY_Margin is, ie, bs, be;
    if ((r = glay__box_read_margins(props, glay_step_box(step), style, &l->flow, pbasis, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    block_margins = glay_unit_add(bs.value, be.value, &l->clamped);
    available = avail->kind == GLAY_SIZE_DEFINITE ? &avail->value : NULL;
    l->reads_available = true;
  }
  /* The containing block's block size, for the percentages of this box's height, min-height and max-height. The
     space's percentage basis is where the percentage height calculation quirk's walk has got to (in no-quirks mode,
     the containing block's own size); the quirk applies to "an element whose height is a <percentage>" (Quirks
     Mode Standard §3.5), so any other box resolves against its containing block's content box, which the parent
     offers as the available block size. Firefox resolves a min-height or max-height so; Chromium extends the quirk
     to them (the corpus's quirks-percent-height-minmax, ruled). */
  /* An orthogonal box's block axis is its containing block's inline axis, whose size is always definite. */
  {
    const GLAY_Size * pblock = l->orthogonal ? &space->percent_inline : &space->percent_block;
    const GLAY_Size * ablock = l->orthogonal ? &space->available_inline : &space->available_block;
    basis = pblock->kind == GLAY_SIZE_DEFINITE ? &pblock->value : NULL;
    if (data->quirks && !needs_basis(&size) && !out_of_flow) {
      basis = ablock->kind == GLAY_SIZE_DEFINITE ? &ablock->value : NULL;
      l->reads_available = true;
    }
  }
  /* §10.7: a min of a percentage of an indefinite size is 0, a max `none`. */
  l->min_block = glay_unit_zero();
  memset(l->content_calc, 0, sizeof l->content_calc);
  l->has_calc_basis = basis != NULL;
  l->calc_basis = basis ? *basis : glay_unit_zero();
  l->calc_bb = bb;
  if ((r = glay__block_axis(&min, basis, available, block_margins, bb, pb_block, &v, &definite, &l->min_block_content, &l->clamped,
           error)) != GLAY_OK) {
    return r;
  }
  if (definite) {
    l->min_block = v;
  }
  else if (min.calc && l->min_block_content) {
    l->content_calc[1] = min;
  }
  else if (min.calc) {
    /* calc-size() on a min whose basis is automatic (or zero, §10.7): the automatic minimum size, zero, through it. */
    if ((r = glay__calc_content(&min, basis, bb, pb_block, &l->min_block, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__block_axis(&max, basis, available, block_margins, bb, pb_block, &l->max_block, &l->has_max, &l->max_block_content,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!l->has_max && max.calc && l->max_block_content) {
    l->content_calc[2] = max;
  }
  if ((r = glay__block_axis(&size, basis, available, block_margins, bb, pb_block, &v, &definite, NULL, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  automatic = !definite;
  l->ratio_block = false;
  l->ratio_floor = false;
  l->ratio_basis = false;
  if (!definite && size.kind == GLAY_SV_AUTO && !data->anonymous && glay__box_html(box)->vertical_marquee &&
      gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_VERTICAL) {
    /* The HTML Standard's rendering, "The marquee element": one whose direction is up or down has a natural height of
       200px, which its automatic height is (its content scrolls inside it), times its effective zoom as a natural size is. */
    if (!glay_unit_from_px(200.0 * gmark_css_computed_effective_zoom(style), &v, &l->clamped)) {
      v = glay_unit_from_px_int(200, &l->clamped);
    }
    definite = true;
  }
  if (!definite && (size.kind == GLAY_SV_AUTO || size.kind == GLAY_SV_LENGTH) &&
      !data->anonymous && data->atomic && !l->orthogonal) {
    /* An atomic initial letter (CSS Inline 3, Sizing the Initial Letter Box): "if the box has an automatic block size
       (height: auto), then its block size is determined as for an inline initial letter with border-box alignment, and
       is definite" (a percentage of an indefinite basis is automatic, CSS 2 §10.5). Its border box's; its min and max
       hold it as any definite size. */
    GLAY_Size letter;
    if ((r = glay__inline_letter_block(data->inl, box, &letter, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (letter.kind == GLAY_SIZE_DEFINITE) {
      v = glay_unit_max_of(glay_unit_sub(letter.value, pb_block, &l->clamped), glay_unit_zero());
      definite = true;
    }
  }
  if (data->embedded && !measuring) {
    definite = true;
    v = space->fixed_block.value;
  }
  if ((!definite || size.kind == GLAY_SV_CONTAIN || l->max_block_content || l->min_block_content) && !data->anonymous &&
      !measuring) {
    /* CSS Sizing 4, 5.2: with a preferred aspect ratio and an automatic block size, the block axis is ratio-dependent: its
       size is the used inline size through the ratio (of the content box, or of the border box for a `<ratio>` alone
       under border-box sizing), and definite, since the inline size is. A content keyword is an automatic block size. */
    GLAY_Ratio ratio;
    bool ratio_border = false;
    if (glay__aspect_ratio(props, style, &l->flow, &ratio, &ratio_border)) {
      GLAY_Unit inl = ratio_border ? l->inline_size : l->content_inline, through;
      bool fitted = definite; /* `contain` with a definite room: its stretch-fit size, in `v` */
      through = glay_unit_mul_div(inl, ratio.h, ratio.w, GLAY_ROUND_ZERO, &l->clamped);
      if (ratio_border) {
        through = glay_unit_sub(through, pb_block, &l->clamped);
      }
      through = glay_unit_max_of(through, glay_unit_zero());
      /* 7.1: `contain` is contain-fit sizing, the largest size with the ratio inside the containing block: the inline
         size is used, so the block size is what the ratio makes of it, held to the room in the block axis. */
      l->ratio_basis = true;
      l->ratio_size = through;
      l->ratio_block = !definite && size.kind != GLAY_SV_CONTAIN;
      if (l->ratio_block || size.kind == GLAY_SV_CONTAIN) {
        v = fitted ? glay_unit_min_of(v, through) : through;
      }
      definite = true;
      /* 5.3: its automatic minimum size (a `min-height` of `auto`) is its content's size, capped by its max, unless it
         is a scroll container (read_overflow(), above). A box with `overflow: clip` is not one, and keeps the floor. */
      l->ratio_floor = l->ratio_block && min.kind == GLAY_SV_AUTO && !l->ov.scroll;
    }
  }
  if (size.calc && automatic && definite) {
    /* A calc-size() whose basis is automatic, and the automatic size definite here: put through the calculation. */
    if ((r = glay__calc_content(&size, basis, bb, pb_block, &v, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (size.calc && !definite) {
    l->content_calc[0] = size; /* the content's block size, once it is laid out (used_block()) */
  }
  /* The block size a flex container imposes: in the space's block axis, or for an orthogonal item, whose block axis is the
     container's inline one, in its inline axis. */
  imposed = l->orthogonal ? &space->fixed_inline : &space->fixed_block;
  if (l->flex_item && (!measuring || space->flex_block == GLAY_FLEX_BLOCK_NONE) && space->flex_block != GLAY_FLEX_BLOCK_CONTENT &&
      imposed->kind == GLAY_SIZE_DEFINITE) {
    /* A block size its flex container imposes: already held to the min and max, and definite (CSS Flexbox 1, 9.8). A
       measure has one for a row item about to be stretched, and its content's percentages resolve against it. */
    v = glay_unit_max_of(glay_unit_sub(imposed->value, pb_block, &l->clamped), glay_unit_zero());
    definite = true;
    l->has_max = false;
    l->min_block = glay_unit_zero();
    l->ratio_block = l->ratio_floor = false;
    memset(l->content_calc, 0, sizeof l->content_calc);
    l->min_block_content = l->max_block_content = false;
  }
  if (data->flex && !data->grid && definite && !measuring && l->max_block_content && !l->flex_item && wrapping_row(data, style)) {
    /* A wrapping row whose definite height a content `max-height` holds: its lines are those of an automatic height that the
       height and the max hold, not those of the height, which would stretch them past their content (Chromium,
       flex-container-max-content-002; a single line keeps the height in both browsers). */
    l->max_block = l->has_max ? glay_unit_min_of(l->max_block, v) : v;
    l->has_max = true;
    definite = false;
  }
  l->height_auto = !definite;
  l->height_zero = false;
  l->content_block.kind = GLAY_SIZE_INDEFINITE;
  l->content_block.value = glay_unit_zero();
  if (definite) {
    /* A definite height clamped by the min and max stays definite (CSS Sizing 3, 5.1), and is what a child's
       percentage resolves against. */
    GLAY_Unit used = v;
    l->height_zero = is_zero(v);
    if (l->has_max) {
      used = glay_unit_min_of(used, l->max_block);
    }
    used = glay_unit_max_of(used, l->min_block);
    l->content_block.kind = GLAY_SIZE_DEFINITE;
    l->content_block.value = used;
  }
  {
    /* A computed block size of `auto` (a refused value reads as its initial value, `auto`). */
    bool computed_auto = size.kind == GLAY_SV_AUTO;
    l->child_percent_block = l->content_block;
    l->child_available_block = l->content_block;
    if (l->content_block.kind != GLAY_SIZE_DEFINITE && data->quirks && computed_auto && !l->orthogonal && !out_of_flow &&
        !data->flex) {
      /* Quirks Mode Standard §3.5: a percentage height's containing block skips an ancestor block container whose
         computed height is auto, up to the initial containing block; this box's own basis is where that walk has
         got to. Both pinned browsers resolve `height` so. The walk stops at an element that "is a not a block
         container" (step 4): a flex container, whose auto height is then no basis for its items' percentages. */
      l->child_percent_block = space->percent_block;
    }
    /* The html and body elements are never orthogonal to their containing blocks: the root's writing mode is the
       body's (CSS Writing Modes 4, 8), and the initial containing block's is the root's. */
    l->fill = data->fill != GLAY_FILL_NONE && computed_auto && !l->orthogonal &&
        space->available_block.kind == GLAY_SIZE_DEFINITE;
    if (data->anonymous) {
      /* "Anonymous block boxes are ignored when resolving percentage values" (CSS 2 §9.2.1.1): its content's basis is
         its containing block's. */
      l->child_percent_block = space->percent_block;
    }
    if (l->flex_item && !measuring && space->flex_block == GLAY_FLEX_BLOCK_INDEFINITE && imposed->kind == GLAY_SIZE_DEFINITE) {
      /* Its flex container imposes this block size without making it definite (CSS Flexbox 1, 9.8): the percentages of
         its content's heights have no basis. */
      l->child_percent_block.kind = GLAY_SIZE_INDEFINITE;
      l->child_percent_block.value = glay_unit_zero();
    }
    if (l->fill) {
      /* §3.6 and §3.7, step 1 and 2: the containing block's block size (the initial containing block's for the html
         element, the html element's content box's for the body element) less the sum of the box's used block
         margins. Step 3, the larger of that and the border box the box has otherwise, is finish()'s. */
      GLAY_Margin is, ie, bs, be;
      GLAY_Unit content;
      if ((r = glay__box_read_margins(props, glay_step_box(step), style, &space->flow, pbasis, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      l->fill_size = glay_unit_max_of(
          glay_unit_sub(glay_unit_sub(space->available_block.value, bs.value, &l->clamped), be.value, &l->clamped),
          glay_unit_zero());
      /* The content box the body element fills: at least the filled border box's, and the min-height's. The
         html element's size depends on the body's, so its own content cannot be waited for; it is at least this. */
      content = glay_unit_max_of(glay_unit_sub(l->fill_size, pb_block, &l->clamped), l->min_block);
      l->child_available_block.kind = GLAY_SIZE_DEFINITE;
      l->child_available_block.value = glay_unit_max_of(content, glay_unit_zero());
    }
  }
  if (!is_zero(l->gutter_block) && l->content_block.kind == GLAY_SIZE_DEFINITE) {
    /* The scrollport's content box is the content box less the block-axis gutter: what the children are offered, as
       their percentage basis and their room, where those are this box's content box. */
    GLAY_Unit full = l->content_block.value;
    GLAY_Size * sizes[3] = {&l->content_block, &l->child_percent_block, &l->child_available_block};
    for (int i = 0; i < 3; i++) {
      if (sizes[i]->kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(sizes[i]->value, full) == 0) {
        sizes[i]->value = glay_unit_max_of(glay_unit_sub(full, l->gutter_block, &l->clamped), glay_unit_zero());
      }
    }
  }
  l->data = data;
  l->box = box;
  l->fieldset = !data->anonymous && glay__box_fieldset(box);
  if (l->fieldset) {
    /* HTML, 15.3.13: the fieldset's content is in an anonymous content box, whose block size is 100% of the fieldset's
       and which takes neither its min-height nor its margin-trim. Its max-height holds the content box as well, as in
       both pinned browsers (a flex one's items shrink to it and a scrolling one scrolls inside it). */
    l->trim_start = l->trim_end = false;
    l->fs_border = l->border.block_start;
    if (l->height_auto) {
      l->fs_min = l->min_block;
      l->min_block = glay_unit_zero();
    }
    for (const GLAY_Box * k = glay_box_first_child(box); k; k = glay_box_next_sibling(k)) {
      if (glay__box_legend(k)) {
        l->legend = k;
        break;
      }
    }
  }
  /* An anonymous block box is offered its containing block's own block size as the available one. */
  l->inset_block = data->anonymous ? space->available_block : l->content_block;
  l->reads_available = l->reads_available || data->anonymous;
  if ((r = scrollport_begin(data, step, l, &size, &min, &max, basis, bb, pb_block, error)) != GLAY_OK) {
    return r;
  }
  l->top_adjoins = !l->independent && is_zero(l->border.block_start) && is_zero(l->padding.block_start);
  l->leading = l->top_adjoins;
  l->trail_empty = SIZE_MAX;
  l->last_inflow = SIZE_MAX;
  if (!measuring && (r = glay_fragment_builder_create(glay_step_allocator(step), box, &l->flow, &l->builder, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

/* What the box does with its overflow, once its size is known (CSS Overflow 3, 2.2 and 3): a box that clips in an axis
   cuts its overflow rectangle at its overflow clip edge there; a scroll container's is its scrollable overflow, the
   scrollport grown by its children's contributions and by its in-flow content's margin boxes with its end padding past
   them. An `auto` axis whose scrollable overflow passes the scrollport's end shows its scrollbar from then on, and the
   box is laid out again around it (`*again`): a scrollbar shows or stays, never goes, so that ends after two. */
static GLAY_Result overflow_finish(BlockLocal * l, GLAY_LogicalSize size, bool * again, GLAY_Error * error) {
  GLAY_Overflow io = glay__overflow_inline(&l->ov, &l->flow), bo = glay__overflow_block(&l->ov, &l->flow);
  GLAY_FragmentScroll sc;
  GLAY_LogicalRect pad, ov;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  bool shows = glay_unit_cmp(l->ov.thickness, zero) > 0;
  *again = false;
  if (!l->ov.scroll && io != GLAY_OVERFLOW_CLIP && bo != GLAY_OVERFLOW_CLIP) {
    return GLAY_OK; /* the fragment's overflow is its own and its children's (glay_fragment_builder_finish()) */
  }
  memset(&sc, 0, sizeof sc);
  sc.inline_axis = io;
  sc.block_axis = bo;
  sc.scroll_container = l->ov.scroll;
  /* The padding box: inside the border, whose inline sides hold the inline-axis gutters here (begin()). */
  pad.offset.inline_offset = glay_unit_sub(l->border.inline_start, l->gutter.inline_start, &l->clamped);
  pad.offset.block_offset = l->border.block_start;
  {
    GLAY_Unit real_start = glay_unit_sub(l->border.inline_start, l->gutter.inline_start, &l->clamped);
    GLAY_Unit real_end = glay_unit_sub(l->border.inline_end, l->gutter.inline_end, &l->clamped);
    pad.size.inline_size = glay_unit_max_of(
        glay_unit_sub(glay_unit_sub(size.inline_size, real_start, &l->clamped), real_end, &l->clamped), zero);
  }
  pad.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, l->border.block_start, &l->clamped),
      l->border.block_end, &l->clamped), zero);
  sc.gutter_inline_start = l->gutter.inline_start;
  sc.gutter_inline_end = l->gutter.inline_end;
  sc.gutter_block_start = l->gutter.block_start;
  sc.gutter_block_end = l->gutter.block_end;
  sc.scrollport.offset.inline_offset = l->border.inline_start;
  sc.scrollport.offset.block_offset = glay_unit_add(pad.offset.block_offset, l->gutter.block_start, &l->clamped);
  sc.scrollport.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(pad.size.inline_size, l->gutter.inline_start,
      &l->clamped), l->gutter.inline_end, &l->clamped), zero);
  sc.scrollport.size.block_size = glay_unit_max_of(glay_unit_sub(pad.size.block_size, l->gutter_block, &l->clamped), zero);
  sc.clip = pad;
  if (l->ov.scroll) {
    GLAY_Unit ie, be, port_ie, port_be, reach[2];
    GLAY_LogicalOffset origin, past;
    port_ie = glay_unit_add(sc.scrollport.offset.inline_offset, sc.scrollport.size.inline_size, &l->clamped);
    port_be = glay_unit_add(sc.scrollport.offset.block_offset, sc.scrollport.size.block_size, &l->clamped);
    /* The scroll origin: the scrollport's start, less what content alignment made reachable before it. In an axis a flex
       container lays out in reverse it is at the end instead (CSS Overflow 3, 2.3): everything before is reachable, and
       what lies past the scrollport's end is not. */
    origin.inline_offset = l->from_end[0] ? glay_unit_min() : sc.scrollport.offset.inline_offset;
    origin.block_offset = l->from_end[1] ? glay_unit_min()
                                         : glay_unit_sub(sc.scrollport.offset.block_offset, l->align_reach, &l->clamped);
    past.inline_offset = l->from_end[0] ? port_ie : glay_unit_max();
    past.block_offset = l->from_end[1] ? port_be : glay_unit_max();
    ov = sc.scrollport;
    glay__fragment_builder_children_scrollable(l->builder, origin, l->from_end[0] || l->from_end[1] ? &past : NULL, &ov,
        &l->clamped);
    if (l->has_inflow) {
      GLAY_LogicalRect r = inflow_rect(l, sc.scrollport.offset);
      glay__logical_rect_union(&ov, &r, &l->clamped);
    }
    /* In a reversed axis the end padding is at the start side: past the items' margin boxes there. */
    reach[0] = reach[1] = zero;
    if (l->from_end[0]) {
      GLAY_Unit lo = ov.offset.inline_offset;
      if (l->has_inflow) {
        lo = glay_unit_min_of(lo, glay_unit_sub(l->items_start[0], l->padding.inline_start, &l->clamped));
      }
      reach[0] = glay_unit_max_of(glay_unit_sub(sc.scrollport.offset.inline_offset, lo, &l->clamped), zero);
      ov.offset.inline_offset = glay_unit_sub(sc.scrollport.offset.inline_offset, reach[0], &l->clamped);
      ov.size.inline_size = glay_unit_sub(port_ie, ov.offset.inline_offset, &l->clamped);
    }
    if (l->from_end[1]) {
      GLAY_Unit lo = ov.offset.block_offset;
      if (l->has_inflow) {
        lo = glay_unit_min_of(lo, glay_unit_sub(l->items_start[1], l->padding.block_start, &l->clamped));
      }
      reach[1] = glay_unit_max_of(glay_unit_sub(sc.scrollport.offset.block_offset, lo, &l->clamped), zero);
      ov.offset.block_offset = glay_unit_sub(sc.scrollport.offset.block_offset, reach[1], &l->clamped);
      ov.size.block_size = glay_unit_sub(port_be, ov.offset.block_offset, &l->clamped);
    }
    ie = glay_unit_add(sc.scrollport.offset.inline_offset, sc.scrollport.size.inline_size, &l->clamped);
    be = glay_unit_add(sc.scrollport.offset.block_offset, sc.scrollport.size.block_size, &l->clamped);
    if (shows && io == GLAY_OVERFLOW_AUTO && !l->inline_bar &&
        (glay_unit_cmp(glay_unit_add(ov.offset.inline_offset, ov.size.inline_size, &l->clamped), ie) > 0 ||
         glay_unit_cmp(reach[0], zero) > 0)) {
      l->inline_bar = true;
      *again = true;
    }
    /* Content alignment that made overflow before the scrollport reachable (align_content()) overflows it too. */
    if (shows && bo == GLAY_OVERFLOW_AUTO && !l->block_bar &&
        (glay_unit_cmp(glay_unit_add(ov.offset.block_offset, ov.size.block_size, &l->clamped), be) > 0 ||
         glay_unit_cmp(l->align_reach, zero) > 0 || glay_unit_cmp(reach[1], zero) > 0)) {
      l->block_bar = true;
      *again = true;
    }
    if (*again) {
      return GLAY_OK;
    }
    sc.inline_scrollbar = shows && l->inline_bar;
    sc.block_scrollbar = shows && l->block_bar;
    sc.block_start_reach = l->from_end[1] ? reach[1] : l->align_reach;
    sc.inline_start_reach = reach[0];
  }
  else {
    /* `clip` in one axis or both, `visible` in any other (3.1 keeps the pair so): cut at the clip edge where it clips. */
    GLAY_LogicalRect edge = glay__overflow_clip_edge(&l->ov, &l->flow, size, &l->padding, &l->border, &l->clamped);
    GLAY_Unit s0, e0;
    ov.offset.inline_offset = zero;
    ov.offset.block_offset = zero;
    ov.size = size;
    glay__fragment_builder_children_overflow(l->builder, &ov, &l->clamped);
    if (io == GLAY_OVERFLOW_CLIP) {
      s0 = glay_unit_max_of(ov.offset.inline_offset, edge.offset.inline_offset);
      e0 = glay_unit_min_of(glay_unit_add(ov.offset.inline_offset, ov.size.inline_size, &l->clamped),
          glay_unit_add(edge.offset.inline_offset, edge.size.inline_size, &l->clamped));
      ov.offset.inline_offset = s0;
      ov.size.inline_size = glay_unit_max_of(glay_unit_sub(e0, s0, &l->clamped), zero);
      sc.clip.offset.inline_offset = edge.offset.inline_offset;
      sc.clip.size.inline_size = edge.size.inline_size;
    }
    if (bo == GLAY_OVERFLOW_CLIP) {
      s0 = glay_unit_max_of(ov.offset.block_offset, edge.offset.block_offset);
      e0 = glay_unit_min_of(glay_unit_add(ov.offset.block_offset, ov.size.block_size, &l->clamped),
          glay_unit_add(edge.offset.block_offset, edge.size.block_size, &l->clamped));
      ov.offset.block_offset = s0;
      ov.size.block_size = glay_unit_max_of(glay_unit_sub(e0, s0, &l->clamped), zero);
      sc.clip.offset.block_offset = edge.offset.block_offset;
      sc.clip.size.block_size = edge.size.block_size;
    }
    sc.scrollport = pad;
  }
  r = glay_fragment_builder_set_overflow(l->builder, ov, error);
  return r != GLAY_OK ? r : glay_fragment_builder_set_scroll(l->builder, &sc, error);
}

/* The box's transform and the perspective it gives its children (transform.c), in its own physical coordinates. An
   anonymous box has neither (`transform` and `perspective` are not inherited); nor has a ::marker (CSS Lists 3, 3.1.1:
   neither applies to one). */
static GLAY_Result set_transforms(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_LogicalSize size,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GLAY_FragmentTransform m;
  GLAY_LogicalRect content;
  GLAY_PhysicalRect pcontent;
  GLAY_Unit w, h, zero = glay_unit_zero();
  GLAY_Result r = GLAY_OK;
  if (data->anonymous || !style || glay__pseudo_marker(glay_box_pseudo(box))) {
    return GLAY_OK;
  }
  if (gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    w = size.inline_size;
    h = size.block_size;
  }
  else {
    w = size.block_size;
    h = size.inline_size;
  }
  /* CSS Transforms 2: a used transform-style of preserve-3d establishes or extends a 3D rendering context (a grouping
     property makes it flat; markup says which). The stacking context and the containing block for all descendants that the
     computed preserve-3d makes are paint order's (paint.c) and glay__oof_contains()'s, as a transform's are. */
  glay__fragment_builder_set_preserve_3d(l->builder, gmark_css_computed_used_preserve_3d(style, false));
  /* The content box: inside the border (which holds the gutters here) and the padding. */
  content.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  content.offset.block_offset = content_block_start(l);
  content.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.inline_size, content.offset.inline_offset,
      &l->clamped), glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped), &l->clamped), zero);
  content.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, content.offset.block_offset,
      &l->clamped), glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), &l->clamped), zero);
  if (glay_logical_to_physical(&l->flow, w, h, &content, &pcontent, &l->clamped) != GLAY_OK) {
    return fail(error, GLAY_ERR_INTERNAL, "A box's used flow is outside markup's enumerations", NULL);
  }
  if (glay__perspective_matrix(data->props, style, w, h, &pcontent, m.m, &l->clamped, error, &r)) {
    if ((r = glay_fragment_builder_set_perspective(l->builder, &m, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (r != GLAY_OK) {
    return r;
  }
  if (data->embedded || !glay__transform_any(data->props, style)) {
    return GLAY_OK; /* the embedded root's transform is its caller's, applied after layout */
  }
  if (glay__motion_any(data->props, style)) {
    /* An offset path: its containing block places it (place_motion()). */
    GLAY_FragmentMotion motion;
    if ((r = glay__transform_matrix(data->props, style, w, h, &pcontent, m.m, &motion, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    return glay__fragment_builder_set_motion(l->builder, &motion, error);
  }
  if ((r = glay__transform_matrix(data->props, style, w, h, &pcontent, m.m, NULL, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  return glay_fragment_builder_set_transform(l->builder, &m, error);
}

/* A physical rectangle in px, as a GLAY_MotionFrame keeps one. */
static void frame_box(const GLAY_PhysicalRect * r, double out[4]) {
  out[0] = (double)glay_unit_to_raw(r->x) / 64.0;
  out[1] = (double)glay_unit_to_raw(r->y) / 64.0;
  out[2] = (double)glay_unit_to_raw(r->width) / 64.0;
  out[3] = (double)glay_unit_to_raw(r->height) / 64.0;
}

/* Motion Path 1: the boxes this box is the containing block of (its in-flow block-level children and the atomic inlines
   on its lines) whose offset path is not `none`, placed on it now that they are placed in it, before what they add to
   its scrollable overflow is read. Their `<coord-box>` names its content, padding or border box ("the boxes being
   referenced are from the element that establishes the containing block"; an anonymous box's are its border box, and
   it has no border-radius). */
static GLAY_Result place_motion(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_LogicalSize size,
    GLAY_Error * error) {
  GLAY_MotionFrame frame;
  GLAY_LogicalRect content, padding, border;
  GLAY_PhysicalRect p;
  GLAY_Unit w, h, zero = glay_unit_zero();
  if (gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    w = size.inline_size;
    h = size.block_size;
  }
  else {
    w = size.block_size;
    h = size.inline_size;
  }
  memset(&frame, 0, sizeof frame);
  frame.props = data->props;
  frame.allocator = l->allocator;
  frame.style = data->anonymous ? NULL : style_of(box);
  frame.clamped = &l->clamped;
  frame.tree = data->inl->tree;
  frame.url_read = &data->inl->url_shape_read;
  border.offset.inline_offset = zero;
  border.offset.block_offset = zero;
  border.size = size;
  /* The content box as set_transforms() finds it: inside the border (which holds the gutters here) and the padding. */
  content.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  content.offset.block_offset = content_block_start(l);
  content.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.inline_size, content.offset.inline_offset,
      &l->clamped), glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped), &l->clamped), zero);
  content.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, content.offset.block_offset,
      &l->clamped), glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), &l->clamped), zero);
  padding.offset.inline_offset = glay_unit_sub(content.offset.inline_offset, l->padding.inline_start, &l->clamped);
  padding.offset.block_offset = glay_unit_sub(content.offset.block_offset, l->padding.block_start, &l->clamped);
  padding.size.inline_size = glay_unit_add(content.size.inline_size,
      glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped), &l->clamped);
  padding.size.block_size = glay_unit_add(content.size.block_size,
      glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped), &l->clamped);
  if (data->anonymous) {
    content = padding = border;
  }
  {
    const GLAY_LogicalRect * rects[GLAY_MOTION_BOXES] = {&content, &padding, &border};
    for (int k = 0; k < GLAY_MOTION_BOXES; k++) {
      memset(&p, 0, sizeof p);
      if (glay_logical_to_physical(&l->flow, w, h, rects[k], &p, &l->clamped) != GLAY_OK) {
        return fail(error, GLAY_ERR_INTERNAL, "A box's used flow is outside markup's enumerations", NULL);
      }
      frame_box(&p, frame.boxes[k]);
    }
  }
  return glay__fragment_builder_place(l->builder, glay__motion_through, glay__motion_place, &frame, error);
}

/* CSS Overflow 4, `text-overflow`: "Ellipsing occurs after relative positioning and other graphical transformations".
   The lines that mark over transformed atomic inlines are judged again now that the box has its perspective and has
   placed what is on motion paths. An anonymous box's lines are judged by the box it is anonymous in. */
static GLAY_Result judge_lines(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_Error * error) {
  GLAY_InlineJudge judge;
  if (data->anonymous) {
    return GLAY_OK;
  }
  judge.perspective = glay__fragment_builder_perspective(l->builder);
  judge.owner = box;
  return glay__fragment_builder_judge(l->builder, glay__inline_judge_overflow, &judge, error);
}

/* A line-clamp container's automatic clamp point (CSS Overflow 4, `max-lines: auto`): "the last clamp opportunity such
   that, for it and all previous clamp opportunities, the container's automatic block size ... is not greater than the
   block size the box would have if its automatic block size were infinite. If the block size would be infinite, then
   there is no auto clamp point", and with a line-based one, "whichever comes earlier takes precedence". `size` is the
   automatic block size of this pass, measured before a block overflow ellipsis shrank its line ("This must not cause a
   reevaluation"). The box is laid out once for its line-based clamp point or a count of its opportunities, then for the
   search (ClampSearch): an automatic block size at a later opportunity holds everything at an earlier one, so it is not
   less, unless a negative margin pulls content back or a max-height drops a margin (then each is tried in order).
   Content that fits whole has no automatic clamp point: the rule read literally puts one at its last opportunity, cutting the line after it with
   nothing to fit for (design.md §12, "Line clamping"). Sets `clamp_again` for another pass. */
static void clamp_decide(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_Unit size) {
  ClampSearch * s = &l->search;
  uint32_t n = 0;
  bool automatic = false, fits;
  GLAY_Unit limit;
  l->clamp_again = false;
  if (s->phase == 2) {
    return;
  }
  glay__max_lines(data->props, style_of(box), &n, &automatic);
  if (!automatic) {
    return;
  }
  /* The block size it would have were its automatic block size infinite, in the frame of `size`: its definite size, or
     its max-height (at least its min-height); else infinite. A size-contained box's automatic size is not its content's
     (CSS Containment 2, 3.2), so every opportunity fits as well as the whole. */
  if (l->contain_block || l->max_block_content) {
    return;
  }
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    limit = glay_unit_add(l->content_block.value, l->gutter_block, &l->clamped);
  }
  else if (l->has_max) {
    limit = glay_unit_max_of(l->max_block, l->min_block);
  }
  else {
    return;
  }
  fits = glay_unit_cmp(size, limit) <= 0;
  if (s->phase == 0) {
    if (fits) {
      return; /* the line-based clamp point fits (and so does all before it), or the whole content does */
    }
    s->lo = 0; /* the container's start: nothing before it */
    s->hi = l->clamp_passed;
    s->linear = l->clamp_negative;
  }
  else {
    /* A pass at `next`, which is before `hi`: found there. */
    if (fits && l->clamp_found) {
      s->lo = s->next;
    }
    else {
      s->hi = s->next;
    }
    if (s->linear) {
      if (s->lo == s->next && s->next + 1 < s->hi) {
        s->next++;
        l->clamp_again = true;
        return;
      }
    }
    else if (s->hi - s->lo > 1) {
      s->next = s->lo + (s->hi - s->lo) / 2;
      l->clamp_again = true;
      return;
    }
    if (s->lo == s->next) {
      return; /* this pass is at `lo` */
    }
    s->next = s->lo;
    s->phase = 2;
    l->clamp_again = true;
    return;
  }
  if (s->hi - s->lo <= 1) {
    s->next = s->lo;
    s->phase = 2;
  }
  else {
    s->next = s->linear ? s->lo + 1 : s->lo + (s->hi - s->lo) / 2;
    s->phase = 1;
  }
  l->clamp_again = true;
}

/* The block size the content's block size `content` gives a height (`which` 0), min-height (1) or max-height (2) whose
   calc-size()'s basis that is: `content` itself without one. */
static GLAY_Result content_size(BlockLocal * l, int which, GLAY_Unit content, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit pb = glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
      glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped);
  *out = content;
  return glay__calc_content(&l->content_calc[which], l->has_calc_basis ? &l->calc_basis : NULL, l->calc_bb, pb, out, &l->clamped, error);
}

/* The box's border-box block size for its automatic block size `content` (its content box's, the block-axis gutter in it):
   its height, or that clamped by its min and max (§10.7), and the fill quirk's. */
static GLAY_Result used_block(BlockLocal * l, GLAY_Unit content, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit block_size, v;
  GLAY_Result r;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    block_size = glay_unit_add(l->content_block.value, l->gutter_block, &l->clamped);
    if (l->ratio_floor) {
      /* CSS Sizing 4, 5.3: never below its content, which its max caps. */
      GLAY_Unit floor = l->has_max ? glay_unit_min_of(content, l->max_block) : content;
      block_size = glay_unit_max_of(block_size, floor);
    }
  }
  else {
    if ((r = content_size(l, 0, content, &block_size, error)) != GLAY_OK) {
      return r;
    }
    if (l->has_max) {
      block_size = glay_unit_min_of(block_size, l->max_block);
    }
    block_size = glay_unit_max_of(block_size, l->min_block);
  }
  /* An intrinsic keyword in max-height or min-height is the content's block size, applied as any max and min are, the
     max first (§10.7). With a preferred aspect ratio that is the automatic block size the ratio gives, above its content's. */
  if (l->ratio_basis) {
    content = glay_unit_max_of(content, l->ratio_size);
  }
  if (l->max_block_content) {
    if ((r = content_size(l, 2, content, &v, error)) != GLAY_OK) {
      return r;
    }
    block_size = glay_unit_min_of(block_size, v);
  }
  if (l->min_block_content) {
    if ((r = content_size(l, 1, content, &v, error)) != GLAY_OK) {
      return r;
    }
    block_size = glay_unit_max_of(block_size, v);
  }
  block_size = glay_unit_add(block_size,
      glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
          glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped),
      &l->clamped);
  if (l->fieldset) {
    if (l->contain_block && l->content_block.kind != GLAY_SIZE_DEFINITE) {
      /* Size containment sizes a fieldset as if it had no content, its legend among it (both pinned browsers). */
      block_size = glay_unit_sub(block_size, l->fs_spill, &l->clamped);
    }
    /* The min-height of an automatic block size is the fieldset's alone: its content box is laid out as without it. */
    GLAY_Unit floor = glay_unit_add(glay_unit_add(l->fs_min, l->fs_border, &l->clamped),
        glay_unit_add(l->border.block_end, glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped), &l->clamped),
        &l->clamped);
    l->fs_growth = glay_unit_cmp(l->fs_min, glay_unit_zero()) > 0 && glay_unit_cmp(floor, block_size) > 0
                       ? glay_unit_sub(floor, block_size, &l->clamped)
                       : glay_unit_zero();
  }
  if (l->fill) {
    /* Quirks Mode Standard §3.6 and §3.7, step 3: "the bigger of size and the normal border box size the element
       would have according to the CSS specification", which is after its min-height and max-height. The computed
       height stays auto, so the last child's block-end margin still collapses through (§8.3.1). */
    block_size = glay_unit_max_of(block_size, l->fill_size);
  }
  *out = block_size;
  return GLAY_OK;
}

/* CSS Box Alignment 3, 5.1, block containers: `align-content` aligns "the entire contents of the block, as a unit" (the
   `subject`'s extent, its in-flow content and the margins inside it) in its content box, in the block axis, once the
   box's block size is known; the content moves, and the box's size does not. "If no <overflow-position> is specified,
   and the block container is not a block-axis scroll container, then alignment is safe": an overflowing subject is
   start-aligned. In a block-axis scroll container the default is unsafe (4.4.1), and content alignment that moves an
   overflowing subject toward the block start makes the unreachable scrollable overflow region reachable "just enough to
   ensure that alignment subject can be scrolled into its start-aligned position" (5.3): `align_reach`. The fragments
   stay at the initial scroll position, the scroll origin position (CSS Overflow 3, 2.2: the area beyond the scroll
   origin is unreachable "unless otherwise adjusted (e.g. by content alignment)"), so an end-aligned subject shows its
   end. */
static GLAY_Unit align_content(BlockLocal * l, GLAY_Unit block_size, GLAY_Unit subject) {
  GLAY_Unit zero = glay_unit_zero(), container, free_space, shift = zero;
  GLAY_Overflow bo = glay__overflow_block(&l->ov, &l->flow);
  bool scrollable = l->ov.scroll && (bo == GLAY_OVERFLOW_HIDDEN || bo == GLAY_OVERFLOW_SCROLL || bo == GLAY_OVERFLOW_AUTO);
  bool safe = l->align_safety == GLAY_ALIGN_SAFE || (l->align_safety == GLAY_ALIGN_DEFAULT && !scrollable);
  l->align_reach = zero;
  if (l->align == GLAY_ALIGN_NORMAL || l->align == GLAY_ALIGN_START) {
    return zero;
  }
  /* The content box: inside the padding and border, and the block-axis gutters the block size holds (begin()). */
  container = glay_unit_sub(glay_unit_sub(block_size, glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end,
      &l->clamped), glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped), &l->clamped),
      l->gutter_block, &l->clamped);
  free_space = glay_unit_sub(glay_unit_max_of(container, zero), subject, &l->clamped);
  if (glay_unit_cmp(free_space, zero) < 0 && safe) {
    return zero;
  }
  shift = l->align == GLAY_ALIGN_END ? free_space : glay_unit_from_raw(glay_unit_to_raw(free_space) / 2, &l->clamped);
  if (glay_unit_cmp(shift, zero) == 0) {
    return zero;
  }
  glay__fragment_builder_shift_children(l->builder, shift, &l->clamped);
  if (l->baselines.has_first) {
    l->baselines.first = glay_unit_add(l->baselines.first, shift, &l->clamped);
  }
  if (l->baselines.has_last) {
    l->baselines.last = glay_unit_add(l->baselines.last, shift, &l->clamped);
  }
  l->inflow_block_end = glay_unit_add(l->inflow_block_end, shift, &l->clamped);
  if (scrollable && glay_unit_cmp(shift, zero) < 0) {
    l->align_reach = glay_unit_sub(zero, shift, &l->clamped);
  }
  return shift;
}

/* The box's size, its content placed in it: what finish() does before the out-of-flow boxes the box contains. */
static GLAY_Result finish_size(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_LayoutOutputs outputs;
  GLAY_Unit content, content_pre, block_size, subject, end = glay_unit_zero(), shift;
  GLAY_LogicalSize size;
  bool end_adjoins, empty_zero;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  if (l->clamp_found) {
    /* CSS Overflow 4: "If a block container contains a clamp point, within itself or in any of its descendants, its
       automatic block size will not take into account any visually suppressed boxes", and its baselines are determined
       "except that visually suppressed boxes are not taken into account": the box as it was when the clamp point was
       found. The child before a clamp point between two children is not suppressed, so its block-end margin is the last
       child's, as it would be with nothing after it (CSS 2 §10.6.3, §10.6.7 and §8.3.1; Firefox). */
    l->pos = l->snap.pos;
    l->strut = l->snap.strut;
    l->leading = l->snap.leading;
    l->leading_strut = l->snap.leading_strut;
    l->placed = l->snap.placed;
    l->baselines = l->snap.baselines;
    l->baseline_source = l->snap.baseline_source;
    l->has_inflow = l->snap.has_inflow;
    l->inflow_inline_end = l->snap.inflow_inline_end;
    l->inflow_block_end = l->snap.inflow_block_end;
    l->trail_empty = l->snap.trail_empty;
    l->last_inflow = l->snap.last_inflow;
    l->trail_reach = l->snap.trail_reach;
    l->trail_margin = l->snap.trail_margin;
  }
  if (l->trim_end) {
    /* CSS Box 4, 4.1: margin-trim discards "The block-end margin of a block-level last child, when trimming at the
       block-end edge" and "Any margin collapsed with these margins": the margins adjoining the content's end, which
       are out of the content. The children after the last that does not collapse through sit where their margins, now
       zero, put them: at its border box's end (CSS 2 §8.3.1), the content's end. Which margin areas a scroll
       container's scrollable overflow holds is the UA's ("the conditions under which such margin areas are included is
       undefined in this level", CSS Overflow 3, 2.2): it holds the in-flow children's margin boxes as specified, trimmed
       or not, as Chromium, which implements margin-trim, does (the corpus's margin-trim-block), those of the children
       moved where they now are. */
    end = glay_unit_add(content_block_start(l), l->pos, &l->clamped);
    memset(&l->strut, 0, sizeof l->strut);
    {
      /* The used values of what was discarded are zero: the last box's block-end margin, and both margins of the boxes
         that collapse through after it. */
      size_t n = glay__fragment_builder_child_count(l->builder);
      GMARK_CSS_Side bs = gmark_css_flow_block_side(&l->flow, false), be = gmark_css_flow_block_side(&l->flow, true);
      if (l->trail_empty != SIZE_MAX) {
        for (size_t i = l->trail_empty; i < n; i++) {
          glay__fragment_builder_trim_child_margin(l->builder, i, bs);
          glay__fragment_builder_trim_child_margin(l->builder, i, be);
        }
        if (l->trail_empty) {
          glay__fragment_builder_trim_child_margin(l->builder, l->trail_empty - 1, be);
        }
      }
      else if (l->last_inflow != SIZE_MAX) {
        glay__fragment_builder_trim_child_margin(l->builder, l->last_inflow, be);
      }
    }
    if (l->trail_empty != SIZE_MAX) {
      GLAY_Unit moved = glay_unit_add(end, l->trail_margin, &l->clamped);
      l->inflow_block_end = glay_unit_max_of(l->trail_reach, moved);
      for (size_t i = l->trail_empty; i < glay__fragment_builder_child_count(l->builder); i++) {
        glay__fragment_builder_set_child_block_offset(l->builder, i, end);
      }
    }
  }
  /* §8.3.1: "top and bottom margins of a box that does not establish a new block formatting context and
     that has zero computed 'min-height', zero or 'auto' computed 'height', and no in-flow children" adjoin;
     children whose own margins collapse through count as none. */
  end_adjoins = !l->independent && is_zero(l->border.block_end) && is_zero(l->padding.block_end);
  {
    /* A calc-size() on the automatic height that gives an empty box a height is a nonzero one. */
    GLAY_Unit empty;
    if ((r = content_size(l, 0, glay_unit_zero(), &empty, error)) != GLAY_OK) {
      return r;
    }
    empty_zero = is_zero(empty);
  }
  if (!l->placed && (!l->contain_block || is_zero(l->cis_block)) && l->top_adjoins && end_adjoins &&
      (l->height_auto || l->height_zero) && empty_zero && is_zero(l->min_block) && !l->fill) {
    outputs.collapsed_through = true;
    outputs.start_margin_strut = l->strut;
    content = glay_unit_zero();
  }
  else if (l->leading) {
    /* The top adjoins and nothing stopped it, but the box does not collapse through: every margin inside
       collapses with its block-start margin. */
    outputs.start_margin_strut = l->strut;
    content = glay_unit_zero();
  }
  else {
    outputs.start_margin_strut = l->leading_strut;
    /* §8.3.1: the last child's block-end margin adjoins this box's "if the parent has 'auto' computed
       height"; otherwise §10.6.3 counts it into the content. Under §10.7 a min-height or max-height that
       changes the tentative auto height applies the rules again with that value as the computed height,
       which is then not 'auto': the margin stays inside, and the height is that value whatever it holds.
       Both pinned browsers agree (the corpus's collapse-min-height-last-child). */
    if (end_adjoins && l->height_auto) {
      /* A calc-size() on the automatic height that changes it is a min or max that does (CSS Sizing 4, 7: the basis
         behaves as `auto` "for all purposes except resolution", and the resolved height is not the content's). */
      GLAY_Unit tentative = glay_unit_max_of(l->pos, glay_unit_zero()), clamped;
      if ((r = content_size(l, 0, tentative, &clamped, error)) != GLAY_OK) {
        return r;
      }
      clamped = l->has_max ? glay_unit_min_of(clamped, l->max_block) : clamped;
      clamped = glay_unit_max_of(clamped, l->min_block);
      if (glay_unit_cmp(clamped, tentative) == 0) {
        outputs.end_margin_strut = l->strut;
      }
      else if (glay_unit_cmp(clamped, tentative) < 0) {
        l->clamp_negative = true;
      }
      content = l->pos;
    }
    else {
      content = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
    }
  }
  /* The alignment subject is the content as laid out, whatever size containment sizes the box as. */
  subject = glay_unit_max_of(content, glay_unit_zero());
  if (l->contain_block && !outputs.collapsed_through) {
    /* CSS Containment 2, 3.2: sized as if it had no content but its contain-intrinsic block size (CSS Sizing 4, 5.2:
       "as if it contained a single in-flow child" of it, which stops the last child's margin adjoining the box's). Its
       children are laid out, and overflow. */
    content = l->cis_block;
    outputs.end_margin_strut = (GLAY_MarginStrut){0};
  }
  /* A content block size is never negative, whatever negative margins pulled it to. Under a scrollbar the content box
     holds the block-axis gutter as well (begin()). Before a block overflow ellipsis shrank the line before a clamp point,
     it was `shrink` more. */
  content_pre = glay_unit_add(glay_unit_max_of(glay_unit_add(content, l->clamp_shrink, &l->clamped), glay_unit_zero()),
      l->gutter_block, &l->clamped);
  content = glay_unit_add(glay_unit_max_of(content, glay_unit_zero()), l->gutter_block, &l->clamped);
  if (l->clamp_root && l->clamp.active) {
    clamp_decide(data, glay_step_box(step), l, l->contain_block ? content : content_pre);
    if (l->clamp_again) {
      return GLAY_OK;
    }
  }
  if ((r = used_block(l, content, &block_size, error)) != GLAY_OK) {
    return r;
  }
  if (l->clamp.active && !l->clamp_root) {
    /* What the box did with its space's clamp, for its parent to go on counting from. */
    outputs.clamp.found = l->clamp_found;
    outputs.clamp.lines = l->clamp_found ? 0 : l->clamp.lines;
    outputs.clamp.skip = l->clamp_found ? 0 : l->clamp.skip;
    outputs.clamp.passed = l->clamp_passed;
    outputs.clamp.negative_margins = l->clamp_negative;
    outputs.clamp.reach = glay_unit_zero();
    if (l->clamp_found && (r = used_block(l, content_pre, &outputs.clamp.reach, error)) != GLAY_OK) {
      return r;
    }
  }
  shift = align_content(l, block_size, subject);
  if (l->legend_done) {
    glay__fragment_builder_set_child_block_offset(l->builder, 0, l->fs_legend_offset); /* no part of the content */
  }
  block_size = glay_unit_add(block_size, l->fs_growth, &l->clamped);
  /* The static positions noted in this box move as its content does. */
  for (size_t i = 0; i < l->oof.count; i++) {
    GLAY_Oof * e = &l->oof.items[i];
    if (e->child != SIZE_MAX) {
      continue;
    }
    if (l->trim_end && l->trail_empty != SIZE_MAX && e->after > l->trail_empty) {
      e->rect.offset.block_offset = end;
    }
    e->rect.offset.block_offset = glay_unit_add(e->rect.offset.block_offset, shift, &l->clamped);
  }
  size.inline_size = l->inline_size;
  size.block_size = block_size;
  if ((r = glay_fragment_builder_set_size(l->builder, size, error)) != GLAY_OK) {
    return r;
  }
  l->outputs = outputs;
  l->size = size;
  l->finishing = true;
  return oof_start(data, step, l, error);
}

/* The box's answer, once its size is known and, one ask at a time (`*waiting`), the out-of-flow boxes it contains are
   laid out. */
/* The contents a box skips that were laid out all the same (GLAY_ContextOptions::lay_out_skipped_contents) are not
   seen: every fragment of the box is suppressed. With none laid out it has none but its marker's, which is placed
   after and is not part of its contents. */
static GLAY_Result suppress_skipped(BlockLocal * l, const GLAY_Box * box, GLAY_Error * error) {
  if (!glay__box_skip(box)->skipping) {
    return GLAY_OK;
  }
  for (size_t i = 0, n = glay__fragment_builder_child_count(l->builder); i < n; i++) {
    GLAY_Result r = glay_fragment_builder_suppress_child(l->builder, i, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  /* Nor is there anything of theirs to scroll to. */
  l->has_inflow = false;
  l->align_reach = glay_unit_zero();
  return GLAY_OK;
}

static GLAY_Result finish(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out,
    bool * again, bool * waiting, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_LogicalSize size;
  GLAY_Fragment * frag = NULL;
  GLAY_Result r;
  *again = false;
  *waiting = false;
  if (!l->finishing && ((r = finish_size(data, step, l, error)) != GLAY_OK || !l->finishing)) {
    return r; /* or a line-clamp container's next pass */
  }
  if (l->oof.count &&
      ((r = glay__oof_run(&l->solve, step, l->builder, &l->oof, waiting, error)) != GLAY_OK || *waiting)) {
    return r;
  }
  if ((r = suppress_skipped(l, glay_step_box(step), error)) != GLAY_OK) {
    return r;
  }
  outputs = l->outputs;
  size = l->size;
  if ((r = place_motion(data, glay_step_box(step), l, size, error)) != GLAY_OK ||
      (r = set_transforms(data, glay_step_box(step), l, size, error)) != GLAY_OK ||
      (r = judge_lines(data, glay_step_box(step), l, error)) != GLAY_OK ||
      (r = overflow_finish(l, size, again, error)) != GLAY_OK || *again) {
    return r;
  }
  /* The outside marker is placed after: it is outside the box, and what a scroll container scrolls is its content. */
  if (l->marker_res && (r = place_marker(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  if (l->contain_layout) {
    /* CSS Containment 2, 3.1: a layout-contained box's baselines are not its content's; it has none of its own. */
    memset(&l->baselines, 0, sizeof l->baselines);
    memset(&l->baseline_source, 0, sizeof l->baseline_source);
  }
  if (!data->anonymous) {
    /* The content box (container queries read a query container's, CSS Conditional 5, 5.1): inside the border, the
       inline-axis gutters counted with it (begin()), the padding, and the block-axis gutters, which the block size
       holds. */
    GLAY_LogicalRect cb;
    GLAY_Unit pbi = glay_unit_add(glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped),
        glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped), &l->clamped);
    GLAY_Unit pbb = glay_unit_add(glay_unit_add(glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped),
                                      glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped), &l->clamped),
        l->gutter_block, &l->clamped);
    cb.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    cb.offset.block_offset = glay_unit_add(glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped),
        l->padding.block_start, &l->clamped);
    cb.size.inline_size = glay_unit_max_of(glay_unit_sub(size.inline_size, pbi, &l->clamped), glay_unit_zero());
    cb.size.block_size = glay_unit_max_of(glay_unit_sub(size.block_size, pbb, &l->clamped), glay_unit_zero());
    glay__fragment_builder_set_content(l->builder, cb);
    {
      GLAY_Unit padding[4];
      glay__physical_edges(&l->flow, l->padding.inline_start, l->padding.inline_end, l->padding.block_start,
          l->padding.block_end, padding);
      glay__fragment_builder_set_padding(l->builder, padding);
    }
    if (!data->anonymous) {
      glay__fragment_builder_set_sticky_containing(l->builder);
    }
  }
  glay_fragment_builder_set_baselines(l->builder, l->baselines);
  glay__fragment_builder_set_baseline_source(l->builder, l->baseline_source);
  if ((r = glay__oof_outputs(a, &l->oof, l->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  outputs.out_of_flow = escaped;
  glay_fragment_builder_set_clamped(l->builder, l->clamped);
  r = glay_fragment_builder_finish(l->builder, &frag, error);
  l->builder = NULL;
  if (r != GLAY_OK) {
    a->free_fn(a->ctx, escaped);
    return r;
  }
  outputs.refusals = l->refusals;
  outputs.refusal_count = l->refusal_count;
  if (!l->independent && l->has_line_room) {
    outputs.has_line_room = true;
    outputs.line_room = l->line_room;
  }
  /* What this answer read: its used inline size, the two percentage bases, and the flow (design.md §4). */
  glay_deps_init(&deps);
  glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_FIXED_BLOCK : GLAY_FIELD_FIXED_INLINE,
      l->orthogonal ? space->fixed_block.value : space->fixed_inline.value);
  if (l->orthogonal) {
    /* Whether its parent stretches it (begin()). */
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, space->fixed_inline.value);
  }
  glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (data->embedded) {
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
  }
  if (glay__box_out_of_flow(glay_step_box(step)) != GLAY_IN_FLOW) {
    /* Whether its containing block stretches it (begin()). */
    glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_FIXED_INLINE : GLAY_FIELD_FIXED_BLOCK,
        l->orthogonal ? space->fixed_inline.value : space->fixed_block.value);
  }
  if (l->flex_item) {
    /* Whether its flex container imposes a block size, and how (begin()). */
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_BASELINE_SHIM, glay_unit_zero());
  }
  if (l->grid && glay__grid_reads_subgrid(l->grid)) {
    glay_deps_exact(&deps, GLAY_FIELD_SUBGRID, glay_unit_zero());
  }
  if (l->grid && glay__grid_reads_content_inline(l->grid)) {
    glay_deps_exact(&deps, GLAY_FIELD_CONTENT_INLINE, glay_unit_zero());
  }
  if (l->fill || l->reads_available) {
    glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK,
        l->orthogonal ? space->available_inline.value : space->available_block.value);
  }
  if (l->reads_environment) {
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  if (l->reads_scrollport) {
    glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  }
  /* Whether a clamp counts through it, and how much of it is left, decides which of its content is suppressed and what
     it reports: every answer read it, the zeroed one included. */
  glay_deps_exact(&deps, GLAY_FIELD_LINE_CLAMP, glay_unit_zero());
  if (!l->independent && !l->group_own) {
    glay_deps_exact(&deps, GLAY_FIELD_TEXT_GROUP, glay_unit_zero());
  }
  r = glay_layout_result_create(a, frag, &outputs, &deps, space, out, error);
  glay_fragment_unref(frag);
  a->free_fn(a->ctx, escaped);
  return r;
}

/* ---- the measure (design.md §12, step 3.5) ---- */

/* Whether a flex item takes no part in its container's intrinsic main size: it is collapsed (CSS Flexbox 1, 9.9). */
static bool flex_item_collapsed(const BlockLocal * l, const GLAY_Box * b) {
  const GMARK_CSS_Computed_Style * st = glay_box_anonymous(b) ? NULL : style_of(b);
  const GMARK_CSS_Value * vis = st ? glay__value_single(gmark_css_computed_root(st, l->flex_in.props->visibility)) : NULL;
  return vis && glay__is_keyword(vis, "collapse");
}

/* The next child the measure takes into account: in flow, and for a row flex container not collapsed. */
static const GLAY_Box * measured_child(const BlockLocal * l, const GLAY_Box * b) {
  b = in_flow(b);
  while (l->flex_sum && b && flex_item_collapsed(l, b)) {
    b = in_flow(glay_box_next_sibling(b));
  }
  return b;
}

/* Take a child's contributions into the box's. */
static void contribute(BlockLocal * l, GLAY_Intrinsic c) {
  if (l->flex_sum) {
    /* CSS Flexbox 1, 9.9: a row's intrinsic main size is its items' contributions and gaps, summed; where it wraps, its
       min-content is the largest min-content contribution. */
    GLAY_Unit gap = l->flex_items++ ? l->flex_gap : glay_unit_zero();
    if (l->flex_sizes) {
      l->flex_sizes[l->flex_items - 1] = glay_unit_to_raw(glay_unit_max_of(c.max_content, glay_unit_zero()));
    }
    l->acc.max_content = glay_unit_add(l->acc.max_content, glay_unit_add(c.max_content, gap, &l->clamped), &l->clamped);
    l->acc.min_content = l->flex_wrap ? glay_unit_max_of(l->acc.min_content, c.min_content)
                                      : glay_unit_add(l->acc.min_content, glay_unit_add(c.min_content, gap, &l->clamped), &l->clamped);
    return;
  }
  l->acc.min_content = glay_unit_max_of(l->acc.min_content, c.min_content);
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, c.max_content);
}

/* Take a flex item's contributions in: those of a row's item are adjusted by its flexibility (CSS Flexbox 1, 9.9.1). `sizes` are
   the item's own min-content and max-content sizes, where they were measured. */
static GLAY_Result flex_contribute(BlockLocal * l, GLAY_Intrinsic c, const GLAY_Intrinsic * sizes, GLAY_Error * error) {
  if (l->flex_sum) {
    GLAY_Result r = glay__flex_contribution(&l->flex_in, l->child, &c, sizes, &c, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  contribute(l, c);
  return GLAY_OK;
}

/* Find the current child's contributions, asking for what they need: its measure, or, for an orthogonal child, its
   layout. `*asked` when a request was made; otherwise the child is done. */
static GLAY_Result measure_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = style_of(l->child);
  GLAY_Size indefinite;
  GLAY_Intrinsic c;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "A block-level box has no style", NULL);
  }
  if (glay_box_anonymous(l->child)) {
    /* An anonymous block box contributes its own sizes: it has no margins, border or padding, and an `auto` width. */
    if (!l->child_sized) {
      ask_measure(step, l, &indefinite);
      *asked = true;
      return GLAY_OK;
    }
    return flex_contribute(l, l->child_sizes, &l->child_sizes, error);
  }
  if (glay__box_replaced(l->child)) {
    if ((r = glay__replaced_contribution(props, l->child, &l->flow, &l->child_percent_block, NULL, &c, &l->clamped, error)) !=
        GLAY_OK) {
      return r;
    }
    return flex_contribute(l, c, NULL, error);
  }
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    if (gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true)) {
      /* CSS Writing Modes 4, 7.3 (orthogonal-shrink-to-fit): an orthogonal child is laid out first, its inline size
         found against this box's block size, and its block size, which lies in this box's inline axis, is both its
         contributions. */
      GLAY_Unit own_inline;
      if ((r = orthogonal_child_size(props, step, l, cs, &indefinite, NULL, false, &own_inline, asked, error)) != GLAY_OK || *asked) {
        return r;
      }
      glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment, &l->scrollport,
          &l->child_space);
      l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
      l->child_space.fixed_block.value = own_inline;
        *glay_step_state(step) = 3;
      glay_step_layout(step, l->child, &l->child_space);
      *asked = true;
      return GLAY_OK;
    }
  }
  if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, NULL, l->child_sized ? &l->child_sizes : NULL, &c, &needs,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs || (l->flex_sum && !l->child_sized)) {
    /* (a row's flex item always needs its own sizes: its flex base size and automatic minimum read them) */
    ask_measure(step, l, &indefinite);
    if (l->flex_measure && l->flex_sum) {
      /* The request is read when this step returns, so a stretched item's definite height still reaches it. */
      if ((r = glay__flex_measure_stretch(&l->flex_in, l->child, &l->child_space.fixed_block, error)) != GLAY_OK) {
        return r;
      }
    }
    *asked = true;
    return GLAY_OK;
  }
  return flex_contribute(l, c, l->child_sized ? &l->child_sizes : NULL, error);
}

/* An orthogonal child's min-content contribution `c`, its block size with its margins `margins`, compressed where its
   min-intrinsic-sizing says (CSS Sizing 4): as if it were empty (glay__orthogonal_compressed()). */
static GLAY_Result compress_orthogonal(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * cs, BlockLocal * l,
    GLAY_Intrinsic * c, GLAY_Unit margins, GLAY_Error * error) {
  GMARK_CSS_Flow own = gmark_css_computed_flow(cs);
  GLAY_Unit empty;
  bool compress;
  GLAY_Result r = glay__orthogonal_compressed(props, cs, &own, &compress, &empty, &l->clamped, error);
  if (r == GLAY_OK && compress) {
    c->min_content = glay_unit_add(empty, margins, &l->clamped);
  }
  return r;
}

/* An orthogonal child's layout came back: its border box's extent in this box's inline axis, and its margins there
   (`auto` and a cyclic percentage as zero), are its contributions. */
static GLAY_Result orthogonal_contribution(const GLAY_FlowProps * props, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_Error * error) {
  GLAY_Margin is, ie, bs, be;
  GLAY_Intrinsic c;
  GLAY_Result r;
  if ((r = glay__read_margins(props, style_of(l->child), &l->flow, glay_unit_zero(), &is, &ie, &bs, &be, &l->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  absorb(l, glay_layout_result_deps(res));
  c.min_content = glay_unit_add(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size,
      glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
  c.max_content = c.min_content;
  if ((r = compress_orthogonal(props, style_of(l->child), l, &c, glay_unit_add(is.value, ie.value, &l->clamped), error)) != GLAY_OK) {
    return r;
  }
  if (l->flex_sum) {
    /* A row flex container's item: its block size is the size of its content in the flex container's inline axis, which its
       flex-basis, flexibility and minimum size then adjust (CSS Flexbox 1, 9.9.1). */
    GLAY_Unit margins = glay_unit_add(is.value, ie.value, &l->clamped);
    GLAY_Intrinsic own;
    own.min_content = glay_unit_max_of(glay_unit_sub(c.min_content, margins, &l->clamped), glay_unit_zero());
    own.max_content = glay_unit_max_of(glay_unit_sub(c.max_content, margins, &l->clamped), glay_unit_zero());
    return flex_contribute(l, c, &own, error);
  }
  contribute(l, c);
  return GLAY_OK;
}

/* Find the current atomic inline's contributions (CSS Sizing 3, 5.1), asking for what they need, as measure_child() does
   for a block-level child: `*asked` when a request was made. */
static GLAY_Result atom_measure(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = style_of(k);
  GLAY_Size indefinite, letter;
  bool needs = false, column;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  *asked = false;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  if ((r = glay__inline_letter_block(data->inl, k, &letter, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  cf = gmark_css_computed_flow(cs);
  l->child = k;
  if (glay__box_replaced(k)) {
    if ((r = glay__replaced_contribution(props, k, &l->flow, &l->child_percent_block, &letter, &l->atoms[l->atom].contribution,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->atom++;
    return GLAY_OK;
  }
  column = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL && glay__inline_in_column(data->inl, k);
  if (gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true)) {
    /* Laid out first, as an orthogonal block child is (CSS Writing Modes 4, 7.3): its extent here is its contribution. */
    GLAY_Unit own_inline;
    if ((r = orthogonal_child_size(props, step, l, cs, &indefinite, &letter, column, &own_inline, asked, error)) != GLAY_OK) {
      return r;
    }
    if (*asked) {
      *glay_step_state(step) = 6;
      return GLAY_OK;
    }
    glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment, &l->scrollport,
        &l->child_space);
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = own_inline;
    *glay_step_state(step) = 7;
    glay_step_layout(step, k, &l->child_space);
    *asked = true;
    return GLAY_OK;
  }
  if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, &letter,
           l->child_sized ? &l->child_sizes : NULL, &l->atoms[l->atom].contribution, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l, &indefinite);
    *glay_step_state(step) = 6;
    *asked = true;
    return GLAY_OK;
  }
  if (column) {
    /* A horizontal one is laid out at one width whatever this box's, its annotation's (column_available()). */
    GLAY_Unit cap;
    GLAY_Intrinsic * c = &l->atoms[l->atom].contribution;
    if ((r = column_available(l, glay_step_space(step), &cap, error)) != GLAY_OK) {
      return r;
    }
    c->min_content = glay_unit_max_of(c->min_content, glay_unit_min_of(c->max_content, cap));
    c->max_content = c->min_content;
  }
  l->child_sized = false;
  l->atom++;
  return GLAY_OK;
}

/* The box's min-content and max-content sizes before an `auto` scrollbar's gutter: the largest of its content's, which
   never go below zero, and its own inline padding and border (which hold the gutters it always has, begin()). */
static void measure_sizes(BlockLocal * l, GLAY_Unit * min, GLAY_Unit * max) {
  GLAY_Unit pb = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  *min = glay_unit_add(glay_unit_max_of(l->acc.min_content, glay_unit_zero()), pb, &l->clamped);
  *max = glay_unit_add(glay_unit_max_of(l->acc.max_content, glay_unit_zero()), pb, &l->clamped);
  /* A child's max-content contribution is never below its min-content one, so neither is the largest of them. */
  *max = glay_unit_max_of(*max, *min);
}

/* Whether the box's `auto` scrollbar that scrolls the block axis (its gutter in the inline axis) is part of its
   intrinsic sizes. CSS Overflow 3, 5.1: "When the box is intrinsically sized, this reserved space is added to the size
   of its contents ... UAs must start with the assumption that no scrollbars are needed, and recalculate sizes if it
   turns out they are". An intrinsic size is the box's size under a min-content or max-content constraint (CSS Sizing
   3), so the box is laid out at each, as no scrollbar leaves it, and the one at which the scrollbar shows holds its
   gutter. Under size containment in the block axis the scrollbar is not "a consequence of contain-intrinsic-size", but
   the box is "sized as if it generated those scrollbar(s)" when content of its `contain-intrinsic-block-size` would
   overflow it (CSS Sizing 4, 5.2.2): its content box's block size, from its own block size, min and max as begin()
   found them in the measure's space, less the block-axis gutters it always has, against that size. Nothing is laid out
   where the gutter is reserved already (`scroll`, `scrollbar-gutter: stable`) or takes no room. `*asked` when a layout
   was asked for. */
static GLAY_Result measure_scrollbar(GLAY_ModeStep * step, BlockLocal * l, bool * asked) {
  GLAY_Unit min, max, at, zero = glay_unit_zero();
  *asked = false;
  if (l->trial == 0) {
    GLAY_Edges with;
    l->trial = 3;
    if (glay__overflow_block(&l->ov, &l->flow) != GLAY_OVERFLOW_AUTO) { /* (an anonymous box's is `visible`) */
      return GLAY_OK;
    }
    glay__overflow_gutters(&l->ov, &l->flow, l->inline_bar, true, &with);
    l->bar_gutter = glay_unit_sub(glay_unit_add(with.inline_start, with.inline_end, &l->clamped),
        glay_unit_add(l->gutter.inline_start, l->gutter.inline_end, &l->clamped), &l->clamped);
    if (glay_unit_cmp(l->bar_gutter, zero) <= 0) {
      return GLAY_OK;
    }
    if (l->contain_block) {
      GLAY_Unit used = l->content_block.value;
      if (l->content_block.kind != GLAY_SIZE_DEFINITE) {
        used = glay_unit_add(l->cis_block, l->gutter_block, &l->clamped);
        if (l->has_max) {
          used = glay_unit_min_of(used, l->max_block);
        }
        used = glay_unit_max_of(used, l->min_block);
      }
      l->bar_at_max = l->bar_at_min =
          glay_unit_cmp(l->cis_block, glay_unit_max_of(glay_unit_sub(used, l->gutter_block, &l->clamped), zero)) > 0;
      return GLAY_OK;
    }
    l->trial = 1;
  }
  else if (l->trial == 1) {
    l->trial = 2;
  }
  else {
    l->trial = 3;
  }
  measure_sizes(l, &min, &max);
  if (l->trial == 2 && glay_unit_cmp(min, max) == 0) {
    l->bar_at_min = l->bar_at_max;
    l->trial = 3;
  }
  if (l->trial == 3) {
    return GLAY_OK;
  }
  at = l->trial == 1 ? max : min;
  l->child_space = *glay_step_space(step);
  if (l->orthogonal) {
    /* The space is in the containing block's flow, whose block axis is this box's inline axis (begin()). */
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = at;
  }
  else {
    l->child_space.fixed_inline.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_inline.value = at;
  }
  *glay_step_state(step) = 8;
  glay_step_layout(step, glay_step_box(step), &l->child_space);
  *asked = true;
  return GLAY_OK;
}

/* The box's min-content and max-content sizes (measure_sizes()), each with the gutter of an `auto` scrollbar that
   shows at it (measure_scrollbar()). */
static GLAY_Result measure_finish(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l,
    GLAY_MeasureResult ** out, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_Dependencies deps;
  GLAY_Unit min, max;
  measure_sizes(l, &min, &max);
  if (l->bar_at_min) {
    min = glay_unit_add(min, l->bar_gutter, &l->clamped);
  }
  if (l->bar_at_max) {
    max = glay_unit_add(max, l->bar_gutter, &l->clamped);
  }
  max = glay_unit_max_of(max, min);
  /* What the answer read (design.md §4): the flow, which its own flow and every child's space follow; the containing
     block's inline size only through its own padding percentages, since its children's are cyclic and resolve against
     nothing it was given; the block-axis basis it derives its children's spaces from; and the environment when an
     orthogonal flow fell back on the initial containing block. */
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (!data->anonymous && glay__inline_padding_needs_basis(data->props, style_of(glay_step_box(step)), &l->flow)) {
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  }
  glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_PERCENT_INLINE : GLAY_FIELD_PERCENT_BLOCK,
      l->orthogonal ? space->percent_inline.value : space->percent_block.value);
  if (l->fill || l->reads_available) {
    glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK,
        l->orthogonal ? space->available_inline.value : space->available_block.value);
  }
  if (l->reads_environment) {
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  if (l->reads_scrollport) {
    glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  }
  if (l->flex_item) {
    /* Whether its flex container imposes a block size (begin()): under one its content's percentages resolve, and every
       padding percentage of its own takes its part of that height. */
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_BASELINE_SHIM, glay_unit_zero());
    if (space->fixed_block.kind == GLAY_SIZE_DEFINITE) {
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
    }
  }
  if (l->grid && glay__grid_reads_subgrid(l->grid)) {
    glay_deps_exact(&deps, GLAY_FIELD_SUBGRID, glay_unit_zero());
    if (space->subgrid) {
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value); /* (its margins) */
    }
  }
  const GLAY_Result r = glay_measure_result_create(glay_step_allocator(step), min, max, l->clamped, &deps, space, out, error);
  if (r == GLAY_OK && l->grid) {
    glay__measure_result_set_asks(*out, glay__subgrid_asks_ref(glay__grid_asks(l->grid)));
  }
  return r;
}

static void flex_absorb(void * user, const GLAY_Dependencies * deps);

/* What a grid container's box gives the grid algorithm. */
static GLAY_Result grid_input(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_GridInput * in,
    GLAY_Error * error) {
  memset(in, 0, sizeof *in);
  in->props = data->props;
  in->box = glay_step_box(step);
  in->flow = l->flow;
  in->content_inline = measuring ? glay_unit_zero() : l->content_inline;
  in->inline_indefinite = measuring;
  in->content_inline_size = glay_step_space(step)->content_inline;
  in->pb_inline = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  in->content_block = &l->content_block;
  in->containing_inline = l->orthogonal ? &glay_step_space(step)->percent_block : &glay_step_space(step)->percent_inline;
  in->min_block = l->min_block;
  in->has_max = l->has_max;
  in->max_block = l->max_block;
  in->block_floor = !measuring && l->ratio_floor;
  in->scrollport = &l->scrollport;
  in->absorb = flex_absorb;
  in->user = l;
  in->clamped = &l->clamped;
  if (!glay_step_space(step)->subgrid) {
    return GLAY_OK;
  }
  /* A subgrid's edges, which its items' contributions to the parent's tracks have in them. (The inline-axis gutters are in
     the border: begin().) */
  in->edge[0] = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  in->edge[1] = glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped);
  in->edge[2] = content_block_start(l);
  in->edge[3] = glay_unit_add(
      glay_unit_add(l->border.block_end, l->gutter.block_end, &l->clamped), l->padding.block_end, &l->clamped);
  GLAY_Margin m[4];
  const GLAY_Result r = glay__read_margins(data->props, style_of(in->box), &l->flow, l->margin_basis, &m[0], &m[1], &m[2],
      &m[3], &l->clamped, error);
  for (int k = 0; r == GLAY_OK && k < 4; k++) {
    in->margin[k] = m[k].is_auto ? glay_unit_zero() : m[k].value;
  }
  return r;
}

/* CSS Containment 2, 3.2: a size-contained grid container with no contain-intrinsic size is as high as its rows would be
   with no items in them. */
static GLAY_Result grid_contained(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_GridInput in;
  GLAY_Grid * empty = NULL;
  bool waiting = false;
  GLAY_Result r;
  if (!data->grid || !l->empty_block || l->content_block.kind == GLAY_SIZE_DEFINITE) {
    return GLAY_OK;
  }
  if ((r = grid_input(data, step, l, false, &in, error)) != GLAY_OK) {
    return r;
  }
  in.no_items = true;
  if ((r = glay__grid_run(&empty, step, &in, &waiting, error)) == GLAY_OK) { /* (nothing to wait for) */
    l->cis_block = glay__grid_block_extent(empty);
    l->empty_block = false;
  }
  glay__grid_free(l->allocator, empty);
  return r;
}

/* CSS Flexbox 1, 9.9.2: the max-content cross size of a column flex container that wraps is the sum of the cross sizes of its
   lines, found by running the algorithm with the largest of its items' max-content cross contributions as the container's
   cross size (the available space of each item), the lines going no further than the main size the container's own
   block size and min and max allow. Run to the lines' cross sizes, no item is stretched or placed. `*asked` when an item
   was asked for. */
static GLAY_Result flex_cross_trial(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  GLAY_FlexInput in = l->flex_in;
  GLAY_Result r;
  in.content_inline = glay_unit_max_of(l->acc.max_content, glay_unit_zero());
  /* A percentage of the cross size being found is cyclic: the contributions are those with it as `auto` (CSS Sizing 3, 5.2.1). */
  in.inline_indefinite = true;
  in.percent_block = &l->child_percent_block;
  in.content_block = &l->content_block;
  in.min_block = l->min_block;
  in.has_max = l->has_max;
  in.max_block = l->max_block;
  in.scrollport = &l->scrollport;
  in.absorb = flex_absorb;
  in.user = l;
  in.sizes_only = true;
  (void)data;
  *glay_step_state(step) = 20;
  if ((r = glay__flex_run(&l->flex, step, &in, asked, error)) != GLAY_OK || *asked) {
    return r;
  }
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, glay__flex_lines_total(l->flex));
  l->flex_trial = false;
  return GLAY_OK;
}

/* The max-content main size of a balancing row with a `flex-line-count`: its items' max-content contributions balanced
   into that many lines (as many as there are items, if fewer), and the longest of the lines. The pinned text gives the sum of
   the contributions, which would be one line; both its tests and Chromium give this. */
static GLAY_Result flex_balanced_width(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  size_t n = l->flex_items, lines = l->flex_min_lines < n ? (size_t)l->flex_min_lines : n;
  size_t * starts = lines ? (size_t *)a->calloc_fn(a->ctx, lines, sizeof *starts) : NULL;
  int64_t gap = glay_unit_to_raw(l->flex_gap);
  GLAY_Result r = GLAY_OK;
  if (lines) {
    if (!starts || !glay__balance(a, n, l->flex_sizes, NULL, gap, -1, lines, starts)) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
    }
    else {
      GLAY_Unit longest = glay_unit_zero();
      for (size_t k = 0; k < lines; k++) {
        size_t end = k + 1 < lines ? starts[k + 1] : n;
        GLAY_Unit line = glay_unit_zero();
        for (size_t i = starts[k]; i < end; i++) {
          line = glay_unit_add(line, glay_unit_from_raw(l->flex_sizes[i], &l->clamped), &l->clamped);
          if (i > starts[k]) {
            line = glay_unit_add(line, l->flex_gap, &l->clamped);
          }
        }
        longest = glay_unit_max_of(longest, line);
      }
      l->acc.max_content = glay_unit_max_of(longest, l->acc.min_content);
    }
  }
  a->free_fn(a->ctx, starts);
  a->free_fn(a->ctx, l->flex_sizes);
  l->flex_sizes = NULL;
  return r;
}

/* The measure operation (design.md §5): the box's min-content and max-content sizes in its own inline axis, border box,
   for a containing block whose flow is the space's (CSS Sizing 3, intrinsic sizes). An inline formatting context asks
   layout-inline; a block container takes the largest of its children's contributions. */
static GLAY_Result measure_step(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  BlockLocal * l = (BlockLocal *)*local;
  GLAY_Result r;
  if (*state == 0) {
    l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return fail(error, GLAY_ERR_OOM, "Out of memory measuring a block box", NULL);
    }
    l->allocator = a;
    *local = l;
    if ((r = begin(data, step, l, true, error)) != GLAY_OK) {
      return r;
    }
    if (l->contain_inline) {
      /* CSS Containment 2, 3.2: its intrinsic sizes are as if it had no content but its contain-intrinsic size. */
      l->acc.min_content = l->acc.max_content = l->cis_inline;
      l->child = NULL;
    }
    else if (data->grid) {
      l->child = NULL;
    }
    else if (data->flex) {
      /* CSS Flexbox 1, 9.9 (the web-compatible algorithm both pinned browsers implement): a row's items' contributions
         summed, each adjusted by the item's flexibility (flex_contribute()), the collapsed ones left out; a column's
         largest. */
      const GMARK_CSS_Computed_Style * fs = style_of(glay_step_box(step));
      const GMARK_CSS_Value * wrap = fs ? glay__value_single(gmark_css_computed_root(fs, data->props->flex_wrap)) : NULL;
      bool column, reverse;
      glay__flex_direction(data->props, fs, &column, &reverse);
      l->flex_sum = !column;
      l->flex_wrap = wrap && !glay__is_keyword(wrap, "nowrap") && !glay__legacy_box(data->props, fs);
      if (l->flex_sum && (r = glay__flex_gap(fs, glay_flow_inline_is_horizontal(&l->flow) ? data->props->column_gap : data->props->row_gap,
               NULL, &l->flex_gap, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      l->flex_measure = true;
      l->flex_trial = column && l->flex_wrap;
      l->flex_indef.kind = GLAY_SIZE_INDEFINITE;
      l->flex_in.props = data->props;
      l->flex_in.box = glay_step_box(step);
      l->flex_in.flow = l->flow;
      l->flex_in.content_inline = glay_unit_zero();
      l->flex_in.inline_indefinite = true;
      /* A definite height of the container's is a basis while the contributions are found (9.8). */
      l->flex_in.percent_block = l->content_block.kind == GLAY_SIZE_DEFINITE ? &l->content_block : &l->flex_indef;
      l->flex_in.content_block = &l->content_block; /* definite where the container's own height is: a stretched item's size is too (9.8) */
      l->flex_in.clamped = &l->clamped;
      l->child = measured_child(l, glay_box_first_child(glay_step_box(step)));
      l->child = measured_child(l, glay_box_first_child(glay_step_box(step)));
      l->flex_min_lines = l->flex_sum ? glay__flex_balanced_minimum(fs, data->props) : 1;
      if (l->flex_min_lines > 1) {
        const GLAY_Allocator * a = glay_step_allocator(step);
        size_t n = 0;
        for (const GLAY_Box * k = l->child; k; k = measured_child(l, glay_box_next_sibling(k))) {
          n++;
        }
        if (n > 1 && !(l->flex_sizes = (int64_t *)a->calloc_fn(a->ctx, n, sizeof *l->flex_sizes))) {
          return fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
        }
      }
    }
    else if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
      l->ifc = true;
      if ((r = atoms_find(data, step, l, error)) != GLAY_OK) {
        return r;
      }
      l->child = NULL;
    }
    else {
      l->child = in_flow(glay_box_first_child(glay_step_box(step)));
    }
  }
  else if (*state == 20) {
    /* A flex item of the container's trial run answered (flex_cross_trial()). */
  }
  else if (*state == 21) {
    /* A grid item answered the measure of its container. */
  }
  else if (*state == 8) {
    /* Its own layout at one of its intrinsic sizes: whether the `auto` scrollbar shows there. */
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    const GLAY_FragmentScroll * sc;
    bool shows;
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box answered its own layout at an intrinsic size with nothing", NULL);
    }
    sc = glay_fragment_scroll(glay_layout_result_fragment(res));
    shows = sc && sc->block_scrollbar;
    if (l->trial == 1) {
      l->bar_at_max = shows;
    }
    else {
      l->bar_at_min = shows;
    }
    /* What it read, the size it was given aside, this answer reads already: the box is a scroll container, so an
       independent formatting context whose content reads only the box's own sizes, its scrollport and the scrollbars'
       thickness (the environment, read for every scroll container); its own sizes are begin()'s, as here. */
    l->clamped = l->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
    goto scrollbar;
  }
  else if (*state == 6) {
    /* An atomic inline's own sizes, measured: its contributions, or its orthogonal layout, follow from them. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->child_sizes.min_content = glay_measure_result_min_content(res);
    l->child_sizes.max_content = glay_measure_result_max_content(res);
    l->child_sized = true;
    l->clamped = l->clamped || glay_measure_result_clamped(res);
  }
  else if (*state == 7) {
    /* An orthogonal atomic inline's layout: its border box's extent in this box's inline axis, and its margins there
       (`auto` and a cyclic percentage as zero), are both its contributions. */
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    GLAY_Margin is, ie, bs, be;
    GLAY_Intrinsic * c = &l->atoms[l->atom].contribution;
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered with no layout", NULL);
    }
    if ((r = glay__read_margins(data->props, style_of(l->atoms[l->atom].box), &l->flow, glay_unit_zero(), &is, &ie, &bs, &be,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    absorb(l, glay_layout_result_deps(res));
    c->min_content = glay_unit_add(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size,
        glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
    c->max_content = c->min_content;
    if ((r = compress_orthogonal(data->props, style_of(l->atoms[l->atom].box), l, c, glay_unit_add(is.value, ie.value, &l->clamped),
             error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->atom++;
  }
  else if (*state == 4) {
    /* An atomic inline of an inter-character column, measured for its layout. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->child_sizes.min_content = glay_measure_result_min_content(res);
    l->child_sizes.max_content = glay_measure_result_max_content(res);
    l->child_sized = true;
    l->clamped = l->clamped || glay_measure_result_clamped(res);
  }
  else if (*state == 5) {
    if ((r = atom_laid_out(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 2) {
    /* The child's own sizes, measured: its contributions follow from them. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box's child answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->child_sizes.min_content = glay_measure_result_min_content(res);
    l->child_sizes.max_content = glay_measure_result_max_content(res);
    l->child_sized = true;
    l->clamped = l->clamped || glay_measure_result_clamped(res);
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box's orthogonal child answered with no layout", NULL);
    }
    if ((r = orthogonal_contribution(data->props, l, res, error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->child = l->on_legend ? NULL : measured_child(l, glay_box_next_sibling(l->child));
  }
  if (l->ifc) {
    /* An inline formatting context: its atomic inlines' contributions, then its paragraph's sizes. With percentages in
       inter-character columns, whose heights no width decides, those in columns are laid out, then those that read them
       again with the heights. */
    while (!l->columns_laying && l->atom < l->atom_count) {
      bool asked;
      if ((r = atom_measure(data, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
    }
    if (l->reads_columns) {
      if (!l->columns_laying) {
        l->columns_laying = true;
        l->child_sized = false;
        l->atom = 0;
      }
      for (;;) {
        atom_column_next(data, l, !l->columns_found);
        if (l->atom < l->atom_count) {
          return atom_ask(data, step, l, error);
        }
        if (l->columns_found) {
          break;
        }
        if ((r = columns_find(data, step, l, glay_unit_from_px_int(COLUMN_EXTENT, NULL), 2, error)) != GLAY_OK) {
          return r;
        }
      }
    }
    l->child = NULL;
    data->inl->columns = l->reads_columns ? &l->columns : NULL;
    r = glay__inline_measure(data->inl, glay_step_box(step), &l->flow, &l->child_percent_block, l->atoms, l->atom_count, a, &l->acc,
        &l->clamped, error);
    data->inl->columns = NULL;
    if (r != GLAY_OK) {
      return r;
    }
  }
  while (l->child) {
    bool asked;
    if ((r = measure_child(data->props, step, l, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
    l->child_sized = false;
    l->child = l->on_legend ? NULL : measured_child(l, glay_box_next_sibling(l->child));
  }
  if (l->flex_sizes && !l->on_legend) {
    GLAY_Result r2 = flex_balanced_width(step, l, error);
    if (r2 != GLAY_OK) {
      return r2;
    }
  }
  /* A subgrid's items size its parent's tracks whatever contains its own size, as in browsers. */
  const GLAY_Subgrid * parent = glay_step_space(step)->subgrid;
  const bool asks = parent && parent->axis[0].collect;
  if (data->grid && (!l->contain_inline || l->empty_inline || asks) && !l->on_legend) {
    /* CSS Grid 2, 5.2: the sum of its columns and gutters under each constraint. */
    GLAY_GridInput in;
    GLAY_Unit min, max;
    bool asked;
    if ((r = grid_input(data, step, l, true, &in, error)) != GLAY_OK) {
      return r;
    }
    in.no_items = l->contain_inline && !asks;
    *glay_step_state(step) = 21;
    if ((r = glay__grid_measure(&l->grid, step, &in, &min, &max, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
    if (!l->contain_inline || l->empty_inline) {
      l->acc.min_content = min;
      l->acc.max_content = max;
    }
  }
  if (l->flex_trial && !l->on_legend) {
    bool asked;
    if ((r = flex_cross_trial(data, step, l, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
  }
  if (l->legend && !l->contain_inline && !l->legend_done) {
    /* A fieldset's intrinsic sizes are the larger of its rendered legend's and its content box's (HTML, 15.3.13): the
       legend is no item of a flex fieldset's, whose items' sizes add up. */
    if (!l->on_legend) {
      l->on_legend = true;
      l->flex_sum = false;
      l->child = l->legend;
      l->child_sized = false;
    }
    if (l->child) {
      bool asked;
      if ((r = measure_child(data->props, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      l->child = NULL;
      l->child_sized = false;
    }
    l->legend_done = true;
  }
scrollbar:
  {
    bool asked;
    if ((l->ov.scroll && (r = grid_contained(data, step, l, error)) != GLAY_OK) ||
        (r = measure_scrollbar(step, l, &asked)) != GLAY_OK || asked) {
      return r;
    }
  }
  {
    GLAY_MeasureResult * out = NULL;
    r = measure_finish(data, step, l, &out, error);
    block_free(a, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_measure(step, out);
  }
  return GLAY_OK;
}

/* The clamp the box counts through its content (BlockLocal::clamp): its space's, or a line-clamp container's own (CSS
   Overflow 4, `max-lines`): the line-based clamp point after its Nth line box, or for `auto` alone a count of its
   opportunities, or the search's opportunity (clamp_decide()). A line-clamp container's start is its first opportunity. */
static void clamp_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_Box * box = glay_step_box(step);
  l->clamp = glay_step_space(step)->line_clamp;
  l->clamp_root = !data->anonymous && !glay__pseudo_marker(glay_box_pseudo(box)) &&
                  glay__line_clamp_container(data->props, style_of(box));
  if (l->clamp_root) {
    uint32_t n = 0;
    bool automatic = false;
    glay__max_lines(data->props, style_of(box), &n, &automatic);
    memset(&l->clamp, 0, sizeof l->clamp);
    l->clamp.active = n || automatic;
    if (l->search.phase == 0) {
      l->clamp.lines = n;
      l->clamp.skip = n ? 0 : UINT32_MAX;
    }
    else {
      l->clamp.skip = l->search.next;
    }
    clamp_opportunity(l, 0);
  }
}

/* Start laying the box out (again, after an `auto` scrollbar showed, or for the next pass of a search for an automatic
   clamp point): `*waiting` when its outside marker was asked for first. */
/* The rendered legend's layout came back (HTML, 15.3.13). The block-start border's room is the larger of its width and
   the legend's margin box; the legend is centered over the border, at its margin where its margin box is the larger; what
   it takes past the border comes out of a definite block size, and of the min and max; and the content box starts after
   it. The legend is the box's first child fragment; then the content starts. */
static GLAY_Result legend_place(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  GLAY_Unit zero = glay_unit_zero(), height, margin_box, space, spill, offset, border_offset;
  GLAY_LogicalSize size;
  GLAY_LogicalOffset at, moved;
  GLAY_FragmentFieldset fs;
  size_t index;
  GLAY_Result r;
  absorb(l, glay_layout_result_deps(res));
  if ((r = refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  size = glay_fragment_size_in(f, &l->flow);
  height = size.block_size;
  margin_box = glay_unit_add(glay_unit_add(l->child_margin_start, height, &l->clamped), l->child_margin_end, &l->clamped);
  space = glay_unit_max_of(l->fs_border, margin_box);
  spill = glay_unit_sub(space, l->fs_border, &l->clamped);
  offset = glay_unit_cmp(margin_box, l->fs_border) > 0
               ? l->child_margin_start
               : glay_unit_from_raw(glay_unit_to_raw(glay_unit_sub(l->fs_border, height, &l->clamped)) / 2, &l->clamped);
  border_offset = glay_unit_add(offset,
      glay_unit_from_raw(glay_unit_to_raw(glay_unit_sub(height, l->fs_border, &l->clamped)) / 2, &l->clamped), &l->clamped);
  border_offset = glay_unit_max_of(glay_unit_min_of(border_offset, spill), zero);
  l->border.block_start = space;
  l->fs_spill = spill;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    l->content_block.value = glay_unit_max_of(glay_unit_sub(l->content_block.value, spill, &l->clamped), zero);
  }
  if (l->has_max) {
    l->max_block = glay_unit_max_of(glay_unit_sub(l->max_block, spill, &l->clamped), zero);
  }
  l->min_block = glay_unit_max_of(glay_unit_sub(l->min_block, spill, &l->clamped), zero);
  if (l->child_orthogonal) {
    GLAY_Unit ms, me;
    glay__solve_inline_margins(l->content_inline, size.inline_size, l->child_ms, l->child_me, &ms, &me, &l->clamped);
    if (l->child_justify != GLAY_ALIGN_NORMAL) {
      ms = justify(l->child_justify, l->child_justify_safety, l->content_inline, l->child_ms, l->child_me, size.inline_size,
          &l->clamped);
    }
    l->child_used_start = used_start_margin(l->child_ms, ms);
    l->child_used_end = end_margin(l->child_justify, l->content_inline, l->child_ms, l->child_me, size.inline_size, ms, &l->clamped);
    l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
        &l->clamped);
  }
  at.inline_offset = l->child_inline_offset;
  at.block_offset = offset;
  fs.border_offset = border_offset;
  fs.border_block_start = l->fs_border;
  fs.legend.offset = at;
  fs.legend.size = size;
  moved = at;
  {
    GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
    if ((r = glay__relative_offset(data->props, style_of(l->child), &basis, &moved, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK) {
    return r;
  }
  index = glay__fragment_builder_child_count(l->builder) - 1;
  if ((r = record_used(l, index, false, false, error)) != GLAY_OK ||
      (r = glay__mark_sticky(data->props, l->allocator, style_of(l->child), &l->flow, l->content_inline, false, l->builder,
           index, NULL, &l->clamped, error)) != GLAY_OK ||
      (r = oof_from_child(l, res, error)) != GLAY_OK) {
    return r;
  }
  glay__fragment_builder_set_child_unscrolled(l->builder, index);
  glay__fragment_builder_set_fieldset(l->builder, &fs);
  l->fs_legend_offset = moved.block_offset;
  /* Its content box's sizes, less what the legend took. */
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    l->child_percent_block = l->child_available_block = l->inset_block = l->content_block;
  }
  l->legend_done = true;
  l->on_legend = false;
  l->child_sized = false;
  l->child = NULL;
  return content_start(data, step, l, error);
}

static GLAY_Result start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  if ((r = begin(data, step, l, false, error)) != GLAY_OK) {
    return r;
  }
  l->ortho_room_scanned = false;
  if (!l->fieldset) {
    clamp_start(data, step, l); /* `continue` is not the anonymous content box's */
  }
  if ((l->marker = outside_marker(data, glay_step_box(step))) != NULL) {
    marker_ask(step, l);
    *waiting = true;
    return GLAY_OK;
  }
  return content_start(data, step, l, error);
}

static void flex_absorb(void * user, const GLAY_Dependencies * deps) {
  absorb((BlockLocal *)user, deps);
}

/* The baseline a flex item with none of its own gives its container, synthesized from its border box of block size
   `block_size` (CSS Align 3, 9.1: "synthesize the alphabetic baseline from the line-under line, and the central baseline
   by averaging the positions of the two edges"; both browsers take the central one where the dominant baseline is: in
   vertical-rl and vertical-lr under mixed and upright orientation, CSS Inline 3, 4.1), measured from the block-start edge. */
GLAY_Unit glay__synthesized_item_baseline(const GMARK_CSS_Flow * flow, GLAY_Unit block_size, bool * clamped) {
  bool central = (flow->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || flow->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR) &&
                 flow->text_orientation != GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
  if (flow->writing_mode == GMARK_CSS_WRITING_MODE_VERTICAL_LR && flow->text_orientation == GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS) {
    /* The line-under side of clockwise sideways text is the left one, which is the block-start edge where blocks flow left to right
       (both pinned browsers: flex-baseline-synthesis-sideways); the other sideways modes have it at the block-end edge. */
    return glay_unit_zero();
  }
  return central ? glay_unit_mul_div(block_size, 1, 2, GLAY_ROUND_ZERO, clamped) : block_size;
}

/* The absolutely positioned children of a flex container: each one's static position is that of a sole flex item (CSS
   Flexbox 1, 4.1), the rectangle the content box, where its alignment puts it. A grid container's (`grid`) have the
   content box too, and their own alignment (CSS Grid 2, #static-position). `end` is where the content ends. */
static GLAY_Result flex_note_oofs(BlockLocal * l, const GLAY_FlexInput * in, bool grid,
    GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_Unit end, GLAY_Error * error) {
  const bool sized = in->content_block->kind == GLAY_SIZE_DEFINITE; /* (or size-contained) */
  GLAY_Unit height = sized ? in->content_block->value : end;
  GLAY_Result r;
  if (!sized) {
    height = l->has_max ? glay_unit_min_of(height, l->max_block) : height;
    height = glay_unit_max_of(height, l->min_block);
  }
  for (const GLAY_Box * b = glay_box_first_child(l->box); b; b = glay_box_next_sibling(b)) {
    GLAY_Oof e;
    int main, cross;
    bool column, safe;
    if (glay__box_out_of_flow(b) == GLAY_IN_FLOW || glay__pseudo_marker(glay_box_pseudo(b))) {
      continue;
    }
    memset(&e, 0, sizeof e);
    e.box = b;
    e.rect.offset.inline_offset = inline_start;
    e.rect.offset.block_offset = block_start;
    e.rect.size.inline_size = l->content_inline;
    e.rect.size.block_size = height;
    e.static_flow = l->flow;
    e.child = SIZE_MAX;
    e.after = glay__fragment_builder_child_count(l->builder);
    if (!grid) {
      glay__flex_static_align(in, b, &main, &cross, &column, &safe);
    }
    for (int logical = 0; !grid && logical < 2; logical++) {
      /* logical 0 is the container's inline axis: a row's main axis, a column's cross axis. */
      bool block = logical == 1;
      int side = block == column ? main : cross;
      int a = gmark_css_flow_axis(&l->flow, !block) == GMARK_CSS_AXIS_HORIZONTAL ? 0 : 1;
      bool start_low = glay__start_is_low(&l->flow, a);
      e.flex_static[a] = side == 0 ? GLAY_STATIC_CENTER : (side < 0) == start_low ? GLAY_STATIC_LOW : GLAY_STATIC_HIGH;
      if (safe && block != column) {
        e.flex_static[a] |= GLAY_STATIC_SAFE;
      }
    }
    if ((r = glay__oof_add(l->allocator, &l->oof, &e, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* A flex container's content (flex.c), then its items placed in the fragment: `*asked` when an item was asked for. */
static GLAY_Result flex_content(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  GLAY_FlexInput in;
  GLAY_Result r;
  GLAY_Unit content_inline_start, content_start, end = glay_unit_zero();
  size_t count;
  size_t first_item, last_item;
  bool first_last = false, last_last = false;
  bool placed_any = false;
  memset(&in, 0, sizeof in);
  in.props = data->props;
  in.box = l->box;
  in.flow = l->flow;
  in.content_inline = l->content_inline;
  in.percent_block = &l->child_percent_block;
  in.content_block = &l->content_block;
  in.min_block = l->min_block;
  in.has_max = l->has_max;
  in.max_block = l->max_block;
  in.scrollport = &l->scrollport;
  in.absorb = flex_absorb;
  in.user = l;
  in.clamped = &l->clamped;
  for (const GLAY_Box * k = in_flow(glay_box_first_child(l->box)); !l->ortho_room_scanned && k; k = in_flow(glay_box_next_sibling(k))) {
    GMARK_CSS_Flow kf;
    if (glay_box_anonymous(k) || glay__box_replaced(k)) {
      continue;
    }
    kf = gmark_css_computed_flow(style_of(k));
    if (gmark_css_flow_axis(&kf, true) != gmark_css_flow_axis(&l->flow, true)) {
      /* An orthogonal item's inline size is fitted into this box's block size (CSS Writing Modes 4, 7.3.1). */
      if ((r = orthogonal_available(l, glay_step_space(step), &l->ortho_room, error)) != GLAY_OK) {
        return r;
      }
      break;
    }
  }
  l->ortho_room_scanned = true;
  in.ortho_room = l->ortho_room;
  if ((r = grid_contained(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Size contained = {GLAY_SIZE_DEFINITE, l->cis_block};
  if (l->contain_block && l->content_block.kind != GLAY_SIZE_DEFINITE) {
    /* CSS Containment 2, 3.2: the container is sized as if it had no content but its contain-intrinsic size, so that is
       its size before its items are laid out: they stretch to it, align in it and flex into it (both pinned browsers).
       Their percentages keep the basis they had. */
    if (l->has_max) {
      contained.value = glay_unit_min_of(contained.value, l->max_block);
    }
    contained.value = glay_unit_max_of(contained.value, l->min_block);
    in.content_block = &contained;
  }
  *glay_step_state(step) = 20;
  if (data->grid) {
    GLAY_GridInput gin;
    const char * feature, * at_step;
    if ((r = grid_input(data, step, l, false, &gin, error)) != GLAY_OK) {
      return r;
    }
    gin.content_block = in.content_block;
    if ((r = glay__grid_run(&l->grid, step, &gin, asked, error)) != GLAY_OK || *asked) {
      return r;
    }
    if (glay__grid_clamped(l->grid) && (r = refusal_add(l->allocator, l, l->box, glay__diag_grid_clamped, "", error)) != GLAY_OK) {
      return r;
    }
    if ((feature = glay__grid_refused(l->grid, &at_step)) &&
        (r = refusal_add(l->allocator, l, l->box, feature, at_step, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = glay__flex_run(&l->flex, step, &in, asked, error)) != GLAY_OK || *asked) {
    return r;
  }
  content_inline_start = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  content_start = content_block_start(l);
  if (data->grid) {
    count = glay__grid_count(l->grid);
    first_item = glay__grid_baseline_item(l->grid, false, &first_last);
    last_item = glay__grid_baseline_item(l->grid, true, &last_last);
  }
  else {
    count = glay__flex_count(l->flex);
    glay__flex_reversed(l->flex, &l->from_end[0], &l->from_end[1]);
    /* CSS Flexbox 1, 8.5: the items the container's baselines are taken from, and which of theirs. */
    first_item = glay__flex_baseline_item(l->flex, false, &first_last);
    last_item = glay__flex_baseline_item(l->flex, true, &last_last);
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_FlexPlaced it;
    const GLAY_Fragment * f;
    GLAY_LogicalOffset at, moved;
    GLAY_LogicalSize fs;
    size_t index;
    if (data->grid) {
      glay__grid_item(l->grid, i, &it);
    }
    else {
      glay__flex_item(l->flex, i, &it);
    }
    f = glay_layout_result_fragment(it.result);
    fs = glay_fragment_size_in(f, &l->flow);
    l->child = it.box;
    l->child_used_start = it.margin[0];
    l->child_used_end = it.margin[1];
    l->child_margin_start = it.margin[2];
    l->child_margin_end = it.margin[3];
    at.inline_offset = glay_unit_add(content_inline_start, it.inline_offset, &l->clamped);
    at.block_offset = glay_unit_add(content_start, it.block_offset, &l->clamped);
    if ((r = refusals_take(l->allocator, l, it.result, error)) != GLAY_OK) {
      return r;
    }
    end = glay_unit_max_of(end,
        glay_unit_add(glay_unit_add(it.block_offset, fs.block_size, &l->clamped), it.margin[3], &l->clamped));
    {
      GLAY_Baselines cb = it.baselines;
      GLAY_BaselineSource cs = glay__fragment_baseline_source(f);
      if (i == first_item) {
        bool has = first_last ? cb.has_last : cb.has_first;
        l->baselines.has_first = true;
        l->baselines.first = glay_unit_add(at.block_offset, has ? (first_last ? cb.last : cb.first) : glay__synthesized_item_baseline(&l->flow, fs.block_size, &l->clamped), &l->clamped);
        /* (a synthesized baseline is of no text, whatever the item holds along its other axis) */
        l->baseline_source.first = !has ? NULL : first_last ? cs.last : cs.first;
      }
      if (i == last_item) {
        bool has = last_last ? cb.has_last : cb.has_first;
        l->baselines.has_last = true;
        l->baselines.last = glay_unit_add(at.block_offset, has ? (last_last ? cb.last : cb.first) : glay__synthesized_item_baseline(&l->flow, fs.block_size, &l->clamped), &l->clamped);
        l->baseline_source.last = !has ? NULL : last_last ? cs.last : cs.first;
      }
    }
    const GLAY_Unit reach[2] = {
        glay_unit_add(glay_unit_add(at.inline_offset, fs.inline_size, &l->clamped), it.margin[1], &l->clamped),
        glay_unit_add(glay_unit_add(at.block_offset, fs.block_size, &l->clamped), it.margin[3], &l->clamped)};
    if (data->grid) {
      l->item_reach[0] = l->has_item_reach ? glay_unit_max_of(l->item_reach[0], reach[0]) : reach[0];
      l->item_reach[1] = l->has_item_reach ? glay_unit_max_of(l->item_reach[1], reach[1]) : reach[1];
      l->has_item_reach = true;
    }
    else {
      inflow_reach(l, reach[0], reach[1]);
    }
    {
      GLAY_Unit is = glay_unit_sub(at.inline_offset, it.margin[0], &l->clamped);
      GLAY_Unit bs = glay_unit_sub(at.block_offset, it.margin[2], &l->clamped);
      l->items_start[0] = placed_any ? glay_unit_min_of(l->items_start[0], is) : is;
      l->items_start[1] = placed_any ? glay_unit_min_of(l->items_start[1], bs) : bs;
      placed_any = true;
    }
    moved = at;
    GLAY_LogicalRect area;
    GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
    if (data->grid) {
      /* A grid item's containing block is its grid area (CSS Grid 2, 9). */
      glay__grid_item_area(l->grid, i, &area);
      basis.inline_size = area.size.inline_size;
      basis.block_size.value = area.size.block_size;
      basis.block_size.kind = GLAY_SIZE_DEFINITE;
      area.offset.inline_offset = glay_unit_add(content_inline_start, area.offset.inline_offset, &l->clamped);
      area.offset.block_offset = glay_unit_add(content_start, area.offset.block_offset, &l->clamped);
    }
    if (!glay_box_anonymous(it.box)) {
      if ((r = glay__relative_offset(data->props, style_of(it.box), &basis, &moved, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK) {
      return r;
    }
    index = glay__fragment_builder_child_count(l->builder) - 1;
    if ((r = record_used(l, index, false, false, error)) != GLAY_OK ||
        (!glay_box_anonymous(it.box) &&
            (r = glay__mark_sticky(data->props, l->allocator, style_of(it.box), &l->flow, basis.inline_size, false,
                 l->builder, index, NULL, &l->clamped, error)) != GLAY_OK) ||
        (r = oof_from_child(l, it.result, error)) != GLAY_OK) {
      return r;
    }
    if (data->grid && !glay_box_anonymous(it.box) && glay__position(data->props, style_of(it.box)) == GLAY_POSITION_STICKY) {
      glay__fragment_builder_set_sticky_area(l->builder, &area);
    }
  }
  l->child = NULL;
  /* A line is as tall as its baseline groups and the struts of its collapsed items (9.4, steps 8 and 10), which the items
     placed in it need not reach. */
  /* A grid's content is its rows, whatever its items reach. */
  end = data->grid ? glay__grid_block_extent(l->grid) : glay_unit_max_of(end, glay__flex_cross_extent(l->flex));
  l->pos = end;
  if (data->grid) {
    GLAY_FragmentTracks * tracks;
    if ((r = glay__grid_used_tracks(l->allocator, l->grid, &tracks, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_tracks(l->builder, tracks);
    glay__fragment_builder_set_asks(l->builder, glay__subgrid_asks_ref(glay__grid_asks(l->grid)));
    /* CSS Grid 2, #overflow: the grid, whatever its items reach, is in the scrollable overflow. */
    inflow_reach(l, glay_unit_add(content_inline_start, glay__grid_end(l->grid, 0), &l->clamped),
        glay_unit_add(content_start, glay__grid_end(l->grid, 1), &l->clamped));
  }
  l->has_inflow = l->has_inflow || count != 0;
  l->placed = count != 0;
  l->leading = false;
  if ((r = flex_note_oofs(l, &in, data->grid, content_inline_start, content_start, end, error)) != GLAY_OK) {
    return r;
  }
  if (glay__gaps_wanted(data->props, style_of(l->box))) {
    GLAY_FragmentGaps * gaps;
    r = data->grid ? glay__grid_gaps(l->grid, l->allocator, content_inline_start, content_start,
                         glay_step_limits(step)->max_grid_cells, &gaps, error)
                   : glay__flex_gaps(l->flex, l->allocator, content_inline_start, content_start, &gaps, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_gaps(l->builder, gaps);
  }
  glay__flex_free(l->allocator, l->flex);
  l->flex = NULL;
  /* The grid stays until the box is done: absolutely positioned boxes name its lines (oof_start()). */
  return GLAY_OK;
}

static GLAY_Result block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_Allocator * a = glay_step_allocator(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  BlockLocal * l = (BlockLocal *)*local;
  bool waiting = false;
  GLAY_Result r;
  if (glay__box_replaced(glay_step_box(step))) {
    /* A replaced element: a block mode's box whose content the caller measured (replaced.c). */
    return glay__replaced_step(data, step, error);
  }
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    return measure_step(data, step, error);
  }
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "Fragmentation is built in step 7", "fragmentation");
  }
  if (l && l->finishing) {
    /* An out-of-flow box the box contains answered: finish() reads it. */
  }
  else if (*state == 20) {
    /* A flex item answered: the flex algorithm reads it, below. */
  }
  else if (*state == 0) {
    l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return fail(error, GLAY_ERR_OOM, "Out of memory starting a block box", NULL);
    }
    l->allocator = a;
    *local = l;
    if ((r = start(data, step, l, &waiting, error)) != GLAY_OK || waiting) {
      return r;
    }
  }
  else if (*state == 8) {
    /* The outside marker's sizes: it is laid out at its max-content size. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A list marker answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block,
        glay_measure_result_max_content(res), glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    *state = 9;
    glay_step_layout(step, l->marker, &l->child_space);
    return GLAY_OK;
  }
  else if (*state == 9) {
    /* The outside marker laid out: held until the list item's first baseline is known; then its content. */
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A list marker answered with no layout", NULL);
    }
    absorb(l, glay_layout_result_deps(res));
    if ((r = refusals_take(a, l, res, error)) != GLAY_OK) {
      return r;
    }
    l->marker_res = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    if ((r = content_start(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 4) {
    /* An atomic inline's min-content and max-content sizes, which its shrink-to-fit width reads. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->child_sizes.min_content = glay_measure_result_min_content(res);
    l->child_sizes.max_content = glay_measure_result_max_content(res);
    l->child_sized = true;
    l->clamped = l->clamped || glay_measure_result_clamped(res);
  }
  else if (*state == 5) {
    if ((r = atom_laid_out(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 2) {
    /* The child's min-content and max-content sizes, which its inline size reads: now it can be asked for. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box's child answered a measure with no sizes", NULL);
    }
    absorb(l, glay_measure_result_deps(res));
    l->child_sizes.min_content = glay_measure_result_min_content(res);
    l->child_sizes.max_content = glay_measure_result_max_content(res);
    l->child_sized = true;
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    return ask_child(data->props, step, l, error);
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box's child answered with no layout", NULL);
    }
    if (l->on_legend) {
      if ((r = legend_place(data, step, l, res, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = place(l, res, error)) != GLAY_OK) {
      return r;
    }
    else {
    l->child_sized = false;
    if ((r = in_flow_noting(l, glay_box_next_sibling(l->child), &l->child, error)) != GLAY_OK) {
      return r;
    }
    if (l->child) {
      /* Between two in-flow block-level siblings: a clamp opportunity. */
      clamp_opportunity(l, glay__fragment_builder_child_count(l->builder));
    }
    }
  }
  for (;;) {
    GLAY_LayoutResult * out = NULL;
    bool again = false;
    if (l->finishing) {
      /* Its content is placed: only the out-of-flow boxes remain. */
    }
    else if (l->on_legend) {
      return ask_child(data->props, step, l, error);
    }
    else if (data->flex) {
      bool asked = false;
      if ((r = flex_content(data, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
    }
    else if (l->ifc) {
      if (l->columns_found) {
        atom_column_next(data, l, false);
      }
      if (l->atom < l->atom_count) {
        return atom_ask(data, step, l, error);
      }
      if (l->reads_columns && !l->columns_found) {
        if ((r = columns_find(data, step, l, l->content_inline, 0, error)) != GLAY_OK) {
          return r;
        }
        continue;
      }
      if ((r = lay_inline(data, step, l, error)) != GLAY_OK) {
        return r;
      }
    }
    else if (l->child) {
      return ask_child(data->props, step, l, error);
    }
    {
      bool boxes = false;
      r = finish(data, step, l, &out, &again, &boxes, error);
      if (r == GLAY_OK && boxes) {
        return GLAY_OK;
      }
    }
    if (r == GLAY_OK && !again && !l->clamp_again && l->group_own && !l->group_found && l->has_line_room &&
        glay_unit_cmp(l->line_room, glay_unit_zero()) > 0) {
      /* `text-group-align`: its line boxes all have that much room left, and it is laid out again with it. Line breaking
         does not change, so the pass finds the same scrollbars and clamp point. */
      glay_layout_result_unref(out);
      out = NULL;
      l->group_again = true;
    }
    if (r == GLAY_OK && (again || l->clamp_again || l->group_again)) {
      /* An `auto` scrollbar shows: the box is laid out again from the start, around its gutter, and a search for its
         automatic clamp point starts again in it. Or the search lays it out again for its next pass, or the box's group
         alignment does, with its space. */
      bool inline_bar = l->inline_bar, block_bar = l->block_bar;
      bool group_found = l->group_found || l->group_again;
      GLAY_Unit group_space = l->group_again ? l->line_room : l->group.space;
      ClampSearch search = l->search;
      if (again || l->group_again) {
        memset(&search, 0, sizeof search);
      }
      block_free(a, l);
      if (!(l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
        *local = NULL;
        return fail(error, GLAY_ERR_OOM, "Out of memory laying a block box out again", NULL);
      }
      l->allocator = a;
      l->inline_bar = inline_bar;
      l->block_bar = block_bar;
      l->search = search;
      l->group_found = group_found;
      l->group.space = group_space;
      *local = l;
      if ((r = start(data, step, l, &waiting, error)) != GLAY_OK || waiting) {
        return r;
      }
      continue;
    }
    block_free(a, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
    return GLAY_OK;
  }
}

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
  GLAY_Scrollport scrollport; /* the initial containing block, as the root's spaces carry it (orthogonal_available()) */
  GLAY_LayoutResult * root_res; /* held until the answer is made */
  bool clamped;
  bool embedded; /* GLAY_ViewportData::embedded */
  bool positioned_root; /* the root is absolutely or fixed positioned: placed as the other such boxes are */
  GLAY_MotionFrame motion; /* the initial containing block's boxes, for their offset paths */
  /* The boxes whose containing block is the initial containing block or the viewport: being laid out (`solving`), and
     what the tree's layouts refused. */
  GLAY_OofList oof;
  GLAY_OofSolve solve;
  bool solving;
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
} ViewportLocal;

static void viewport_free(ViewportLocal * l) {
  glay_fragment_builder_discard(l->builder);
  glay_layout_result_unref(l->root_res);
  glay__anchor_free(&l->solve);
  glay__oof_free(l->allocator, &l->oof);
  l->allocator->free_fn(l->allocator->ctx, l->refusals);
  l->allocator->free_fn(l->allocator->ctx, l);
}

static GLAY_Result viewport_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  ViewportLocal * l = (ViewportLocal *)user;
  return refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

/* The viewport's answer reads the whole environment and the flow, which every space below it is made from. */
static void viewport_absorb(void * user, const GLAY_Dependencies * deps) {
  (void)user;
  (void)deps;
}

static GLAY_Result viewport_took(void * user, const GLAY_LayoutResult * res, GLAY_Error * error) {
  ViewportLocal * l = (ViewportLocal *)user;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r;
  for (size_t i = 0; i < o->refusal_count; i++) {
    if ((r = refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, o->refusals[i].box,
             o->refusals[i].feature, o->refusals[i].step, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

void glay__viewport_release(const GLAY_Mode * mode, void * local) {
  ViewportLocal * l = (ViewportLocal *)local;
  (void)mode;
  if (l) {
    viewport_free(l);
  }
}

/* The initial containing block for the scrollbars shown: the viewport's size (CSS 2 §10.1), in the root's writing mode,
   less the gutters (the scrollbars are outside it). */
static void viewport_icb(ViewportLocal * l, const GLAY_Environment * env) {
  GLAY_Unit zero = glay_unit_zero();
  bool horizontal = gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  glay__overflow_gutters(&l->ov, &l->flow, l->inline_bar, l->block_bar, &l->gutter);
  l->icb.inline_size = horizontal ? env->viewport_width : env->viewport_height;
  l->icb.block_size = horizontal ? env->viewport_height : env->viewport_width;
  l->icb.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(l->icb.inline_size, l->gutter.inline_start, &l->clamped),
      l->gutter.inline_end, &l->clamped), zero);
  l->icb.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(l->icb.block_size, l->gutter.block_start, &l->clamped),
      l->gutter.block_end, &l->clamped), zero);
  l->scrollport.inline_size.kind = GLAY_SIZE_DEFINITE;
  l->scrollport.inline_size.value = l->icb.inline_size;
  l->scrollport.block_size.kind = GLAY_SIZE_DEFINITE;
  l->scrollport.block_size.value = l->icb.block_size;
}

/* Ask for the root: its layout in the initial containing block, or first its measure when an intrinsic keyword in its
   inline size reads it (`have` its sizes once measured). */
static GLAY_Result viewport_ask(const GLAY_FlowProps * props, GLAY_ModeStep * step, ViewportLocal * l, const GLAY_Box * root,
    const GLAY_Intrinsic * have, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * rs = style_of(root);
  uint32_t * state = glay_step_state(step);
  GLAY_InlineUsed used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Size block, inl;
  GLAY_AlignPosition at;
  GLAY_AlignSafety safety;
  bool needs = false, fit;
  GLAY_Result r;
  if (!rs) {
    return fail(error, GLAY_ERR_INTERNAL, "The root box has no style", NULL);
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
  {
    /* The root has no parent: `auto` is normal (CSS Box Alignment 3, 6.1), and any other value aligns it in the initial
       containing block. */
    GMARK_CSS_Flow rf = gmark_css_computed_flow(rs);
    if ((r = child_justify(props, NULL, &l->flow, rs, &rf, is, ie, &at, &safety, &fit, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__block_inline_size(props, rs, &l->flow, l->icb.inline_size, &block, &block, fit, have, NULL, &used, &needs,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    inl.kind = GLAY_SIZE_DEFINITE;
    inl.value = l->icb.inline_size;
    glay__measure_space(&l->flow, &inl, &block, &block, glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    *state = 2;
    glay_step_measure(step, root, &l->child_space);
    return GLAY_OK;
  }
  if (at != GLAY_ALIGN_NORMAL) {
    used.margin_start = justify(at, safety, l->icb.inline_size, is, ie, used.border_box, &l->clamped);
  }
  /* "Margins of the root element's box do not collapse" (§8.3.1): it is placed at its margins. */
  l->root_at.inline_offset = used.margin_start;
  l->root_at.block_offset = bs.value;
  l->root_placed = l->root_at;
  {
    GLAY_InsetBasis basis = {&l->flow, l->icb.inline_size, block};
    if ((r = glay__relative_offset(props, rs, &basis, &l->root_placed, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  l->root_inline_end = ie.value;
  l->root_block_end = be.value;
  glay__physical_edges(&l->flow, used_start_margin(is, used.margin_start),
      end_margin(at, l->icb.inline_size, is, ie, used.border_box, used.margin_start, &l->clamped), bs.value, be.value,
      l->root_margin);
  glay__child_space(&l->flow, l->icb.inline_size, &block, &block, used.border_box, glay_step_space(step)->environment,
      &l->scrollport, &l->child_space);
  *state = 1;
  glay_step_layout(step, root, &l->child_space);
  return GLAY_OK;
}

GLAY_Result glay__block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  GLAY_Result r = block_step(mode, step, error);
  if (r != GLAY_OK && error && !error->node) {
    /* The box the failure happened in names its element, or the one around an anonymous box. */
    for (const GLAY_Box * b = glay_step_box(step); b && !error->node; b = glay_box_parent(b)) {
      error->node = glay_box_node(b);
    }
  }
  return r;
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
    return fail(error, GLAY_ERR_INTERNAL, "The viewport's flow is outside markup's enumerations", NULL);
  }
  for (int k = 0; k < GLAY_MOTION_BOXES; k++) {
    frame_box(&p, l->motion.boxes[k]);
  }
  return GLAY_OK;
}

/* The root box on its offset path, if it has one (Motion Path 1): its containing block is the initial containing block,
   whose `<coord-box>` boxes are all its own rectangle, with no border-radius. `*out` is a new reference, to the placed
   copy or to `rf`. */
static GLAY_Result viewport_place_root(const GLAY_ViewportData * vd, ViewportLocal * l, const GLAY_Fragment * rf,
    GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_LogicalRect own;
  GLAY_PhysicalRect at;
  GLAY_Unit w, h;
  GLAY_Result r;
  if (l->embedded) {
    *out = glay_fragment_ref((GLAY_Fragment *)glay__mutable(rf));
    return GLAY_OK;
  }
  if ((r = viewport_frame(vd, l, error)) != GLAY_OK) {
    return r;
  }
  if (gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    w = l->icb.inline_size;
    h = l->icb.block_size;
  }
  else {
    w = l->icb.block_size;
    h = l->icb.inline_size;
  }
  own.offset = l->root_placed;
  own.size = glay_fragment_size_in(rf, &l->flow);
  memset(&at, 0, sizeof at);
  if (glay_logical_to_physical(&l->flow, w, h, &own, &at, &l->clamped) != GLAY_OK) {
    return fail(error, GLAY_ERR_INTERNAL, "The viewport's flow is outside markup's enumerations", NULL);
  }
  return glay__fragment_place(rf, (double)glay_unit_to_raw(at.x) / 64.0, (double)glay_unit_to_raw(at.y) / 64.0, glay__motion_through,
      glay__motion_place, &l->motion, out, error);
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
  s->environment = env;
  s->absolute = s->fixed = true;
  s->scrolls = !l->embedded;
  s->viewport = !l->embedded;
  s->motion = &l->motion;
  s->user = l;
  s->refuse = viewport_refuse;
  s->absorb = viewport_absorb;
  s->took = viewport_took;
  s->clamped = &l->clamped;
  l->solving = true;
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
  GLAY_FragmentScroll sc;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  if (glay_step_op(step) != GLAY_OP_LAYOUT) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "The initial containing block is only laid out", "initial containing block");
  }
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "The initial containing block needs the environment's viewport", "environment");
  }
  if (*state == 0) {
    l = (ViewportLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return fail(error, GLAY_ERR_OOM, "Out of memory starting the initial containing block", NULL);
    }
    l->allocator = a;
    *local = l;
    l->flow = space->flow;
    if ((r = glay_fragment_builder_create(a, box, &l->flow, &l->builder, error)) != GLAY_OK) {
      return r;
    }
    l->embedded = vd->embedded;
    if (l->embedded) {
      /* The containing block is the space's rectangle: no viewport overflow propagates to it (`l->ov` is zeroed,
         visible, with no scrollbars). */
      l->icb.inline_size = space->available_inline.value;
      l->icb.block_size = space->available_block.value;
      l->scrollport.inline_size = space->available_inline;
      l->scrollport.block_size = space->available_block;
    }
    else {
      glay__overflow_read_viewport(props, vd->style, !root ? NULL : style_of(root), env, &l->ov);
      l->inline_bar = glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
      l->block_bar = glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
      viewport_icb(l, env);
    }
    if (root) {
      if (!l->embedded && glay__box_out_of_flow(root) != GLAY_IN_FLOW) {
        *state = 1;
        if ((r = viewport_positioned_root(vd, l, root, env, error)) != GLAY_OK) {
          return r;
        }
      }
      else {
        return viewport_ask(props, step, l, root, NULL, error);
      }
    }
  }
  else if (*state == 2) {
    /* The root's min-content and max-content sizes, which an intrinsic keyword in its inline size reads. Its report
       needs no carrying: the viewport's answer reads the whole environment and the flow, which the root's spaces are
       made from. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    GLAY_Intrinsic sizes;
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "The root box answered a measure with no sizes", NULL);
    }
    sizes.min_content = glay_measure_result_min_content(res);
    sizes.max_content = glay_measure_result_max_content(res);
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    return viewport_ask(props, step, l, root, &sizes, error);
  }
  if (*state == 1 && !l->solving) {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    GLAY_Fragment * rf = NULL;
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "The root box answered with no layout", NULL);
    }
    if ((r = viewport_place_root(vd, l, glay_layout_result_fragment(res), &rf, error)) != GLAY_OK) {
      return r;
    }
    r = glay_fragment_builder_add_child(l->builder, rf, l->root_placed, error);
    glay_fragment_unref(rf);
    if (r == GLAY_OK) {
      GLAY_InsetBasis basis = {&l->flow, l->icb.inline_size, {GLAY_SIZE_DEFINITE, l->icb.block_size}};
      GLAY_Unit inset[4];
      unsigned sides = 0;
      glay__fragment_builder_set_child_margins(l->builder, 0, l->root_margin);
      r = glay__used_relative_insets(props, style_of(root), &basis, &sides, inset, &l->clamped, error);
      if (r == GLAY_OK && sides) {
        glay__fragment_builder_set_child_insets(l->builder, 0, sides, inset);
      }
    }
    if (r == GLAY_OK && !l->embedded) {
      r = glay__mark_sticky(props, l->allocator, style_of(root), &l->flow, l->icb.inline_size, false, l->builder, 0, NULL, &l->clamped, error);
    }
    if (r != GLAY_OK) {
      return r;
    }
    l->root_res = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    /* What the root's layout refused is the tree's, and what it propagated is contained here: the initial containing
       block is the absolutely positioned boxes', and the viewport, or an embedded layout's rectangle, the fixed ones'. */
    if ((r = viewport_took(l, res, error)) != GLAY_OK ||
        (r = glay__oof_take(a, &l->oof, res, &l->flow, 0, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if ((r = viewport_solving(vd, l, root, env, error)) != GLAY_OK || (r = viewport_top(l, root, error)) != GLAY_OK) {
      return r;
    }
  }
  /* What the viewport scrolls over is the initial containing block itself where the root generates no box. */
  area.offset.inline_offset = zero;
  area.offset.block_offset = zero;
  area.size = l->icb;
  while (l->solving) {
    const GLAY_Fragment * rf;
    GLAY_LogicalOffset at;
    GLAY_LogicalRect contrib, margin;
    GLAY_LogicalOffset start = {zero, zero};
    bool again = false, waiting = false;
    bool shows = glay_unit_cmp(l->ov.thickness, zero) > 0;
    area.offset.inline_offset = zero;
    area.offset.block_offset = zero;
    area.size = l->icb;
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
          !glay__fragment_unreachable(f, at, &l->flow, l->icb, start, &l->clamped) &&
          glay__fragment_contribution(f, at, &l->flow, l->icb, NULL, &contrib, &l->clamped)) {
        glay__logical_rect_union(&area, &contrib, &l->clamped);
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
    }
    if (shows && glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO && !l->inline_bar &&
        glay_unit_cmp(glay_unit_add(area.offset.inline_offset, area.size.inline_size, &l->clamped), l->icb.inline_size) > 0) {
      l->inline_bar = again = true;
    }
    if (shows && glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_AUTO && !l->block_bar &&
        glay_unit_cmp(glay_unit_add(area.offset.block_offset, area.size.block_size, &l->clamped), l->icb.block_size) > 0) {
      l->block_bar = again = true;
    }
    if (again) {
      /* An `auto` scrollbar shows: the root is laid out again in the narrower initial containing block. */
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
      if (!l->positioned_root) {
        return viewport_ask(props, step, l, root, NULL, error);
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
  sc.scrollport.size = l->icb;
  sc.clip = sc.scrollport;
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
    if ((r = glay_fragment_builder_set_size(l->builder, l->icb, error)) != GLAY_OK ||
        (r = glay_fragment_builder_set_overflow(l->builder, area, error)) != GLAY_OK ||
        (!l->embedded && (r = glay_fragment_builder_set_scroll(l->builder, &sc, error)) != GLAY_OK)) {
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
    if (l->embedded) {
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
