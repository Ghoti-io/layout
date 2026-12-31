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
 * above it, and a sibling's margin change does not invalidate it. Where its border box lands in its formatting
 * context changes nothing inside it unless a float is there: block_float.c reads the space's BFC offset, margin strut
 * and floats, and reports that it does only for a box that has a float or `clear` in it or a float beside it.
 *
 * Its parts (block_internal.h): block_place.c asks for the children and places them, block_float.c places floats and finds
 * clearance, block_measure.c finds the intrinsic sizes, and viewport.c is the initial containing block.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/length.h>

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "flex.h"
#include "grid.h"
#include "flow_internal.h"
#include "block_internal.h"
#include "break_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "table_internal.h"
#include "region.h"

#include <stdint.h>
#include <string.h>

const GMARK_CSS_Computed_Style * glay__block_style_of(const GLAY_Box * box) {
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

GLAY_Result glay__block_held(const GLAY_BlockCalc * calc, GLAY_Unit content, const GLAY_Unit * max, GLAY_Unit min, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  GLAY_Unit v[3] = {content, content, content};
  GLAY_Result r;
  for (int i = 0; calc->sv && i < 3; i++) {
    if (!calc->sv[i].calc) {
      continue;
    }
    v[i] = glay_unit_add(content, calc->gutter, clamped);
    if ((r = glay__calc_content(&calc->sv[i], calc->basis, calc->border_box, calc->pb, &v[i], clamped, error)) != GLAY_OK) {
      return r;
    }
    v[i] = glay_unit_max_of(glay_unit_sub(v[i], calc->gutter, clamped), glay_unit_zero());
  }
  *out = max ? glay_unit_min_of(v[0], *max) : v[0];
  *out = glay_unit_max_of(*out, min);
  if (calc->sv && calc->sv[2].calc) {
    *out = glay_unit_min_of(*out, v[2]);
  }
  if (calc->sv && calc->sv[1].calc) {
    *out = glay_unit_max_of(*out, v[1]);
  }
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
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block-axis stretch() argument is not a length", NULL);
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
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block-axis sizing value is not a length", NULL);
  }
  if (border_box) {
    *out = glay_unit_sub(*out, pb, clamped);
  }
  *out = glay_unit_max_of(*out, glay_unit_zero());
  *definite = true;
  return glay__calc_content(sv, basis, border_box, pb, out, clamped, error);
}

GLAY_Result glay__block_axis_min(const GLAY_SizeValue * sv, const GLAY_Unit * basis, const GLAY_Unit * available, GLAY_Unit margins,
    bool border_box, GLAY_Unit pb, GLAY_Unit * out, bool * definite, bool * content, bool * clamped, GLAY_Error * error) {
  const GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r = glay__block_axis(sv, basis, available, margins, border_box, pb, out, definite, content, clamped, error);
  if (r != GLAY_OK || *definite || basis || sv->kind != GLAY_SV_LENGTH) {
    return r;
  }
  return glay__block_axis(sv, &zero, available, margins, border_box, pb, out, definite, content, clamped, error);
}

/* Whether a sizing value is a length-percentage with a percentage in it. */
bool glay__block_needs_basis(const GLAY_SizeValue * sv) {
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

GLAY_Unit glay__block_content_block_start(BlockLocal * l) {
  return glay_unit_add(glay_unit_add(l->border.block_start, l->gutter.block_start, &l->clamped), l->padding.block_start,
      &l->clamped);
}

void glay__block_free(const GLAY_Allocator * a, BlockLocal * l) {
  if (l) {
    glay_fragment_builder_discard(l->builder);
    glay__block_floats_free(a, l);
    glay__block_wrap_free(l);
    glay__block_excl_free(a, &l->excl);
    glay__wrap_unref(l->solve.told);
    glay__block_break_free(a, l);
    glay__flex_free(a, l->flex);
    glay__flex_break_free(a, l->flex_break);
    glay__grid_free(a, l->grid);
    glay__multicol_free(a, l->multicol);
    glay__placed_unref(l->columns_placed);
    for (size_t i = 0; l->held && i < l->atom_count; i++) {
      glay_layout_result_unref(l->held[i]);
    }
    a->free_fn(a->ctx, l->held);
    a->free_fn(a->ctx, l->kids);
    glay__math_stack_parts_free(a, l->math_parts);
    glay__math_lines_free(a, l->math_lines);
    a->free_fn(a->ctx, l->flex_sizes);
    a->free_fn(a->ctx, l->float_sizes);
    glay_exclusions_unref(l->lead);
    a->free_fn(a->ctx, l->columns.at);
    a->free_fn(a->ctx, l->atoms);
    glay_layout_result_unref(l->marker_res);
    glay__anchor_free(&l->solve);
    l->solve.anchors = NULL;
    glay__oof_free(a, &l->oof);
    a->free_fn(a->ctx, l->refusals);
    glay__placed_unref(l->placed_boxes);
    a->free_fn(a->ctx, l->grid_deps);
    a->free_fn(a->ctx, l);
  }
}

/* ---- what a layout refuses (GLAY_LayoutRefusal) ---- */

GLAY_Result glay__block_refusal_keep(const GLAY_Allocator * a, GLAY_LayoutRefusal ** items, size_t * count, size_t * capacity,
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
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping what a layout refused", NULL);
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

GLAY_Result glay__block_refusal_add(const GLAY_Allocator * a, BlockLocal * l, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error) {
  return glay__block_refusal_keep(a, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

GLAY_Result glay__block_refusals_take(const GLAY_Allocator * a, BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r;
  for (size_t i = 0; i < o->refusal_count; i++) {
    if ((r = glay__block_refusal_add(a, l, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error)) != GLAY_OK) {
      return r;
    }
  }
  return glay__placed_join(a, &l->placed_boxes, o->placed, NULL, error);
}

/* ---- line clamping (CSS Overflow 4) ---- */

void glay__block_clamp_snap(BlockLocal * l) {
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
   an inline formatting context count theirs (inline_clamp.c, glay__inline_clamp_meet()). True when it is the clamp point. */
static bool clamp_opportunity(BlockLocal * l, size_t children) {
  if (!l->clamp.active || l->clamp_found || l->clamp.breaks) {
    return false;
  }
  if (l->clamp.lines == 0 && l->clamp.skip == 0) {
    glay__block_clamp_snap(l);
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

bool glay__box_flex_container(const GLAY_Box * box) {
  const GLAY_Mode * m = box ? glay_box_mode(box) : NULL;
  return m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->flex;
}

void glay__block_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    glay__block_free(((BlockLocal *)local)->allocator, (BlockLocal *)local);
  }
}

const GLAY_Box * glay__block_in_flow(const GLAY_Box * b) {
  while (b && (glay__pseudo_marker(glay_box_pseudo(b)) || glay__box_out_of_flow(b) || glay__box_legend(b))) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

void glay__block_absorb(BlockLocal * l, const GLAY_Dependencies * deps) {
  if (glay_deps_has(deps, GLAY_FIELD_ENVIRONMENT)) {
    l->reads_environment = true;
  }
  glay__line_grid_absorb(l, deps);
  /* The scrollport its children's spaces carry is the space's, passed on, unless this box is a scroll container, whose
     own is of its style alone (lengths, its padding, border and gutters). */
  if (glay_deps_has(deps, GLAY_FIELD_SCROLLPORT) && !l->ov.scroll) {
    l->reads_scrollport = true;
  }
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
  glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->child_available_block, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  *glay_step_state(step) = 8;
  glay_step_measure(step, l->marker, &l->child_space);
}

static GLAY_Result legend_place(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res,
    GLAY_Error * error);

/* The border-box width of the columns of a cell that lies across its table's inline axis, which is its block size: NULL for
   any other box, and for such a cell while its columns are not known. */
static const GLAY_Size * cell_columns(const BlockLocal * l, const GLAY_Box * box, const GLAY_ConstraintSpace * space) {
  return l->orthogonal && space->fixed_inline.kind == GLAY_SIZE_DEFINITE && glay__box_table(box)->part == GLAY_TABLE_BOX_CELL
             ? &space->fixed_inline
             : NULL;
}

/* What the box's containment gives it (contain.c): none for an anonymous box (its style is its parent's) or a ::marker
   (`contain` and `content-visibility` do not apply to one, CSS Lists 3, 3.1.1). A box that skips its contents has size
   containment (CSS Containment 2, 4), which `content-visibility: auto` gives only then (glay__box_skip()), and its
   `contain-intrinsic-*: auto` read the element's last remembered size. Box generation made the box independent where it
   is. */
static GLAY_Result read_containment(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  GLAY_Containment c;
  bool horizontal, skipping;
  GLAY_Result r;
  l->contain_inline = l->contain_block = l->contain_layout = l->contain_paint = false;
  l->cis_inline = l->cis_block = glay_unit_zero();
  if (!glay__block_styled(data, box) || glay__pseudo_marker(glay_box_pseudo(box))) {
    return GLAY_OK;
  }
  glay__containment_read(data->props, style, &c);
  if (data->wrapper) {
    l->contain_layout = c.layout;
    return GLAY_OK;
  }
  skipping = glay__box_skip(box)->skipping;
  l->contain_layout = c.layout;
  l->contain_paint = c.paint;
  /* `inline-size` contains the box's own inline axis (3.2.1), `size` both. */
  l->contain_inline = c.size || c.inline_size || skipping;
  l->contain_block = c.size || skipping;
  if (glay__box_table(box)->part == GLAY_TABLE_BOX_CELL) {
    /* "Giving an element size containment has no effect if [...] its principal box is an internal table box" (3.1). */
    l->contain_inline = l->contain_block = false;
  }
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
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  BlockBreakData was;
  GLAY_Result r;
  if ((data->anonymous && !data->wrapper) || (data->viewport && data->viewport->source && glay_box_pseudo(box) == GLAY_PSEUDO_NONE &&
                             glay_box_node(box) == data->viewport->source)) {
    style = NULL;
  }
  if (data->wrapper) {
    /* `overflow` is "used on the table-wrapper box" (CSS Tables 3, "Overrides applying in all modes"), which cuts its captions and the
       positioned boxes it contains. */
    const GMARK_CSS_Computed_Style * own = glay_box_anonymous(box) ? NULL : glay__block_style_of(box);
    GLAY_Containment contain;
    glay__containment_read(data->props, glay__block_style_of(box), &contain);
    r = glay__overflow_read_table(data->props, style ? own : NULL, contain.paint ? own : NULL, &l->ov, &l->clamped, error);
    glay__overflow_gutters(&l->ov, &l->flow, false, false, &l->gutter);
    return r;
  }
  if ((r = glay__overflow_read(data->props, style, space->environment, &l->ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  /* Paint containment clips as `overflow: clip` (CSS Containment 2, 3.3), the root's and a propagation source's too:
     what went to the viewport is their `overflow`, not their containment. */
  if (l->contain_paint &&
      (r = glay__overflow_paint_contain(data->props, glay__block_style_of(box), &l->ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (l->ov.scroll) {
    l->reads_environment = true; /* the scrollbars' thickness */
    l->inline_bar = l->inline_bar || glay__overflow_inline(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
    l->block_bar = l->block_bar || glay__overflow_block(&l->ov, &l->flow) == GLAY_OVERFLOW_SCROLL;
    if (glay__block_break_was(step, &was) && was.bars) {
      l->bars_known = true;
      l->inline_bar = l->inline_bar || (was.bars & GLAY_BREAK_BAR_INLINE);
      l->block_bar = l->block_bar || (was.bars & GLAY_BREAK_BAR_BLOCK);
    }
  }
  glay__overflow_gutters(&l->ov, &l->flow, l->inline_bar, l->block_bar, &l->gutter);
  return GLAY_OK;
}

/* A scrollport's inner size in one axis, as CSS Writing Modes 4, 7.3.1 reads it: its size there if that is fixed,
   clamped by its min and max as a used size is, else its max if that is fixed, floored by its min if that is, else
   indefinite; with no `size`, a containing block's max alone. Fixed is a length: the term is not defined there, and both
   pinned browsers take a size with a percentage for none, of a definite size too (csswg-drafts issues 1391 and 2239 do
   not say). In content-box terms (`pb` the axis's padding and border, taken off under border-box sizing), less the
   scrollbar gutters in the axis. */
static GLAY_Result scrollport_inner(const GLAY_SizeValue * size, const GLAY_SizeValue * min, const GLAY_SizeValue * max, bool bb,
    GLAY_Unit pb, GLAY_Unit gutters, GLAY_Size * out, bool * clamped, GLAY_Error * error) {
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
    if (sv[i] && sv[i]->kind == GLAY_SV_LENGTH &&
        (r = glay__block_axis(sv[i], NULL, NULL, glay_unit_zero(), bb, pb, &v[i], &has[i], NULL, clamped, error)) != GLAY_OK) {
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
   glay__block_begin()'s), else the space's, turned into this box's flow (an orthogonal box's inline axis is its space's
   block axis). */
static GLAY_Result scrollport_begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l,
    const GLAY_SizeValue * size, const GLAY_SizeValue * min, const GLAY_SizeValue * max, bool bb, GLAY_Unit pb_block,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(glay_step_box(step));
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
  /* The border here holds the inline gutters (glay__block_begin()), which are not padding or border. */
  gutters_inline = glay_unit_add(l->gutter.inline_start, l->gutter.inline_end, &l->clamped);
  pb_inline = glay_unit_sub(glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
                                glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped),
      gutters_inline, &l->clamped);
  if ((r = scrollport_inner(&isz[0], &isz[1], &isz[2], bb, pb_inline, gutters_inline, &l->scrollport.inline_size,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  return scrollport_inner(size, min, max, bb, pb_block, l->gutter_block, &l->scrollport.block_size, &l->clamped,
      error);
}

/* Whether a flex container of `style` is a row that wraps. */
static bool wrapping_row(const GLAY_BlockModeData * data, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * wrap = style ? glay__value_single(gmark_css_computed_root(style, data->props->flex_wrap)) : NULL;
  bool column, reverse;
  glay__flex_direction(data->props, style, &column, &reverse);
  return wrap && !glay__is_keyword(wrap, "nowrap") && !column && !glay__legacy_box(data->props, style);
}

/* Whether the block axis of `box`, a flex or grid item, lies along its flex container's cross axis. */
static bool cross_block(const GLAY_BlockModeData * data, const GLAY_Box * box, const BlockLocal * l) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(glay_box_parent(box));
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  bool column, reverse;
  glay__flex_direction(data->props, style, &column, &reverse);
  return column == (gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(&l->flow, true));
}

/* Whether the containing block of `box` is an html or body element that fills the viewport (Quirks Mode Standard §3.6, §3.7):
   its height is offered as room, which `stretch` reads, and stays `auto` to a percentage (CSS 2 §10.5). */
GLAY_Result glay__block_in_filled(const GLAY_Box * box, bool * out, GLAY_Error * error) {
  const GLAY_Box * p = glay_box_parent(box);
  const GLAY_Mode * m;
  const GLAY_BlockModeData * d;
  GLAY_SizeValue size;
  GLAY_Result r;
  *out = false;
  while (p && glay_box_anonymous(p)) {
    p = glay_box_parent(p);
  }
  m = p ? glay_box_mode(p) : NULL;
  if (!m || m->step != glay__block_step) {
    return GLAY_OK;
  }
  d = (const GLAY_BlockModeData *)m->ctx;
  if (d->fill == GLAY_FILL_NONE || d->flex) {
    return GLAY_OK;
  }
  GMARK_CSS_Flow flow = gmark_css_computed_flow(glay__block_style_of(p));
  if ((r = glay__box_read_size(p, glay__block_style_of(p), glay__axis_property(d->props, &flow, false, 0), &size, error)) != GLAY_OK) {
    return r;
  }
  *out = size.kind == GLAY_SV_AUTO;
  return GLAY_OK;
}

/* Where a cell's content goes in the height of its rows (glay__table_cell_align()). */
static void cell_align(const GLAY_BlockModeData * data, BlockLocal * l, const GLAY_Box * box) {
  GLAY_AlignSafety safety = l->align_safety;
  const GLAY_TableCellAlign at = glay__table_cell_align(data->props, box, &safety);
  l->align_safety = safety;
  l->cell_baseline = at == GLAY_TABLE_ALIGN_BASELINE && !l->orthogonal && !glay__table_cell_empty(box);
  l->align = at == GLAY_TABLE_ALIGN_MIDDLE   ? GLAY_ALIGN_CENTER
             : at == GLAY_TABLE_ALIGN_BOTTOM ? GLAY_ALIGN_END
                                             : GLAY_ALIGN_START;
}

/* What the percentages of a cell's children are of where that is not its content box (BlockLocal::cell_length). `size` is the
   cell's `height`, NULL where it has none. In the first pass its space's percentage basis, 0 or indefinite, is that of
   the children that scroll. */
static GLAY_Result cell_bases(BlockLocal * l, const GLAY_ConstraintSpace * space, const GLAY_SizeValue * size, bool bb,
    GLAY_Unit pb_block, GLAY_Error * error) {
  bool definite = false;
  GLAY_Result r = GLAY_OK;
  l->cell_length.value = glay_unit_zero();
  if (size && size->kind == GLAY_SV_LENGTH) {
    r = glay__block_axis(size, NULL, NULL, glay_unit_zero(), bb, pb_block, &l->cell_length.value, &definite, NULL, &l->clamped, error);
  }
  l->cell_length.kind = definite ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
  l->cell_scroller.kind = GLAY_SIZE_INDEFINITE;
  if (space->flex_block == GLAY_FLEX_BLOCK_CONTENT) {
    l->cell_scroller = space->percent_block;
  }
  return r;
}

/* Whether the quirk's walk from a box in `box`, of an automatic height, ends at the containing block of `box`: in a table cell, of
   whose height only its children's percentages are ("a UA-defined value", Quirks Mode Standard, 3.5; both pinned browsers), and
   at a table's wrapper, for its captions. */
static bool ends_walk(const GLAY_Box * box) {
  const GLAY_Box * p = glay_box_parent(box);
  while (p && glay_box_anonymous(p) && glay__box_table(p)->part == GLAY_TABLE_BOX_NONE) {
    p = glay_box_parent(p);
  }
  return p && (glay__box_table(p)->part == GLAY_TABLE_BOX_CELL || glay__box_table(box)->part == GLAY_TABLE_BOX_CAPTION);
}

GLAY_Result glay__block_begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  GLAY_SizeValue size, min, max;
  GLAY_Unit pb_block, v, zero = glay_unit_zero(), pbasis, block_margins = glay_unit_zero();
  bool definite, bb, automatic, out_of_flow;
  const GLAY_Unit * basis;
  GLAY_Size room;
  const GLAY_Unit * available = NULL;
  const GLAY_Size * imposed;
  GLAY_Result r;
  if (!style) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box has no style", NULL);
  }
  /* The root's used writing mode and direction are the principal writing mode, which is the space's; an anonymous
     block box's are its parent's used ones, but a cell's are those that its row or row group hands on, which the table that
     lays it out does not have. */
  l->flow = gmark_css_computed_flow(style);
  if (data->anonymous && glay__box_table(box)->part == GLAY_TABLE_BOX_CELL) {
    l->flow = glay__table_cell_flow(box, &space->flow);
  }
  else if (data->principal || (data->anonymous && !data->wrapper) || (data->wrapper && glay__table_root(box))) {
    l->flow.writing_mode = space->flow.writing_mode;
    l->flow.direction = space->flow.direction;
  }
  l->orthogonal = gmark_css_flow_axis(&l->flow, true) != gmark_css_flow_axis(&space->flow, true);
  if (!measuring) {
    /* The space is in the containing block's flow: an orthogonal box's own inline size is the space's block-axis one. */
    const GLAY_Size * fixed = l->orthogonal ? &space->fixed_block : &space->fixed_inline;
    if (fixed->kind != GLAY_SIZE_DEFINITE) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box was laid out without its used inline size",
          l->orthogonal ? "fixed_block" : "fixed_inline");
    }
    l->inline_size = fixed->value;
  }
  l->independent = data->independent;
  l->column_flow = data->anonymous ? NULL : glay__multicol_flow(box);
  /* An anonymous block box's style is its parent's, whose property is the parent's own. */
  {
    /* (The lines of a multi-column container are in its column flow, one group in each column.) */
    uint8_t own = !measuring && (!data->anonymous || data->columns) && !l->column_flow && data->inl ? glay__inline_text_group(data->inl, style) : 0;
    if (own != GLAY_TEXT_GROUP_NONE) {
      l->group_own = true;
      l->group.align = own; /* with the space a pass before this one found (`group_found`), else none */
    }
    else if (!l->independent) {
      l->group = glay_step_space(step)->text_group;
    }
  }
  if (!data->flex && !data->wrapper && !data->columns) {
    /* A single-line flex container's content is not aligned by align-content (CSS Flexbox 1, 8.4). */
    if (!data->math && !glay__region_flex(box)) { /* "align-content ... have no effect on MathML elements" */
      glay__align_content(data->props, glay__block_style_of(glay_step_box(step)), &l->align, &l->align_safety);
    }
  }
  l->cell = glay__box_table(box)->part == GLAY_TABLE_BOX_CELL;
  l->flex_item = l->cell || (glay__box_flex_container(glay_box_parent(box)) && glay__box_out_of_flow(box) == GLAY_IN_FLOW &&
                                !glay__box_legend(box));
  if (l->cell) {
    cell_align(data, l, box);
  }
  /* An anonymous block box's style is its parent's, but it holds only inline-level content, whose margins margin-trim
     does not touch ("It has no effect on any margins of inline-level descendants"). */
  glay__margin_trim(data->props, glay__block_style_of(glay_step_box(step)), &l->trim_start, &l->trim_end);
  if (data->flex || data->wrapper || (l->column_flow && !glay__multicol_on(data->props, style))) {
    /* (A box whose content is discarded has it in a flow of its own, which trims it as the box would. The columns trim what is in them, and their
       container what spans them.) `margin-trim` applies to block and multi-column containers (CSS Box 4): a flex container trims nothing, as in
       both pinned browsers, nor does a table. */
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
  glay__take_cell_borders(&space->cell_borders, &l->flow, &l->border);
  if (l->flex_item && !l->cell) {
    /* CSS Box Alignment 3, 9.3: baseline content-alignment "effectively increases the padding on the box". */
    l->padding.block_start = glay_unit_add(l->padding.block_start, space->baseline_shim.start, &l->clamped);
    l->padding.block_end = glay_unit_add(l->padding.block_end, space->baseline_shim.end, &l->clamped);
  }
  l->data = data;
  if (!measuring && (r = glay__rhythm_orthogonal(l, box, &space->flow, error)) != GLAY_OK) {
    return r;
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
  l->bar_block = l->gutter_block;
  l->content_inline = glay_unit_max_of(
      glay_unit_sub(glay_unit_sub(glay_unit_sub(glay_unit_sub(l->inline_size, l->padding.inline_start, &l->clamped),
                                                  l->padding.inline_end, &l->clamped),
                                     l->border.inline_start, &l->clamped),
          l->border.inline_end, &l->clamped),
      glay_unit_zero());
  if (data->anonymous) {
    /* Its style is its parent's, and none of its box properties apply: no padding or border, an `auto` size. A cell has its
       halves of the collapsed borders around it all the same. */
    memset(&l->padding, 0, sizeof l->padding);
    memset(&l->border, 0, sizeof l->border);
    if (l->narrowed) {
      l->inline_size = l->narrow; /* (glay__table_wrap_narrow()) */
    }
    glay__take_cell_borders(&space->cell_borders, &l->flow, &l->border);
    l->content_inline = glay_unit_max_of(
        glay_unit_sub(glay_unit_sub(l->inline_size, l->border.inline_start, &l->clamped), l->border.inline_end, &l->clamped), zero);
  }
  pb_block = glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
      glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped);
  bb = glay__border_box(props, style);
  if ((r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 0), &size, error)) != GLAY_OK ||
      (r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 1), &min, error)) != GLAY_OK ||
      (r = glay__box_read_size(glay_step_box(step), style, glay__axis_property(props, &l->flow, false, 2), &max, error)) != GLAY_OK) {
    return r;
  }
  if (l->cell && (r = cell_bases(l, space, data->anonymous || l->orthogonal ? NULL : &size, bb, pb_block, error)) != GLAY_OK) {
    return r;
  }
  if (glay__block_passed_over(data, l)) {
    l->cell_length = space->cell_length;
  }
  if (data->anonymous || data->embedded ||
      (l->flex_item && !measuring && (space->flex_block == GLAY_FLEX_BLOCK_CONTENT || space->flex_block == GLAY_FLEX_BLOCK_LEAST)) ||
      (l->cell && !measuring && l->orthogonal && space->fixed_inline.kind != GLAY_SIZE_DEFINITE)) {
    /* So does a cell across its table's inline axis that is asked how wide its content is (table.c, try_across()): its table
       reads its sizes along that axis itself. A flex item asked for its content's block size (CSS Flexbox 1, 9.2: its own sizes and its min and max are
       ignored in the flex base size) lays its content out as an automatic block size. */
    size.kind = GLAY_SV_AUTO;
    min.kind = GLAY_SV_AUTO;
    max.kind = GLAY_SV_NONE;
    size.calc = min.calc = max.calc = NULL;
  }
  out_of_flow = glay__box_abspos(box);
  if ((out_of_flow || (!measuring && l->orthogonal)) && !data->anonymous &&
      !l->flex_item && !cell_columns(l, box, space) &&
      (l->orthogonal ? &space->fixed_inline : &space->fixed_block)->kind == GLAY_SIZE_DEFINITE &&
      size.kind == GLAY_SV_AUTO) {
    /* An orthogonal box whose parent's justify-self: stretch applies (CSS Box Alignment 3, 6.1: "sets the box's used
       size to the length necessary to make its outer size as close to filling the alignment container as possible
       while still respecting the constraints imposed by min-height/min-width/max-height/max-width"): its parent says so
       by a fixed size in its own inline axis, this box's block axis, and its automatic block size is stretch-fit
       sizing, as `stretch` would make it. An absolutely positioned box's containing block says the same of one that
       stretches, in either orientation (absolute.c). */
    size.kind = GLAY_SV_STRETCH;
  }
  if (l->flex_item && !data->wrapper && space->flex_block == GLAY_FLEX_BLOCK_STRETCH && size.kind == GLAY_SV_AUTO && !size.calc) {
    size.kind = GLAY_SV_STRETCH;
  }
  if (glay__size_is_stretch(size.kind) || glay__size_is_stretch(min.kind) || glay__size_is_stretch(max.kind)) {
    /* Stretch-fit sizing in the block axis fits the margin box to the containing block's content box, which the parent
       offers as the available block size (an orthogonal box's block axis is its containing block's inline axis); its
       margins as specified, `auto` as zero, and zero where one could collapse with the parent's (glay__stretch_room()),
       whether it does or not. `stretch(L)` counts them all: it ignores margin collapsing (CSS Sizing 4). */
    const GLAY_Size * avail = l->orthogonal ? &space->available_inline : &space->available_block;
    GLAY_Margin is, ie, bs, be;
    if ((r = glay__box_read_margins(props, glay_step_box(step), style, &l->flow, pbasis, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    block_margins = glay_unit_add(bs.value, be.value, &l->clamped);
    room = glay__stretch_room(avail, &l->flow, false, bs.value, be.value, space->stretch_joined, &l->clamped);
    l->reads_joined = true;
    available = room.kind == GLAY_SIZE_DEFINITE ? &room.value : NULL;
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
    if (data->quirks && !glay__block_needs_basis(&size) && !out_of_flow) {
      bool filled = false;
      if ((r = glay__block_in_filled(glay_step_box(step), &filled, error)) != GLAY_OK) {
        return r;
      }
      basis = ablock->kind == GLAY_SIZE_DEFINITE && !filled ? &ablock->value : NULL;
      l->reads_available = true;
    }
  }
  /* §10.7: a percentage of an indefinite size is 0 in a min, and makes a max `none`. */
  l->min_block = glay_unit_zero();
  memset(l->content_calc, 0, sizeof l->content_calc);
  l->has_calc_basis = basis != NULL;
  l->calc_basis = basis ? *basis : glay_unit_zero();
  l->calc_bb = bb;
  if ((r = glay__block_axis_min(&min, basis, available, block_margins, bb, pb_block, &v, &definite, &l->min_block_content, &l->clamped,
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
  /* A slider whose height is a percentage has no min-content height either (both pinned browsers): as its `min-height`,
     the keyword is zero. */
  if (min.kind == GLAY_SV_MIN_CONTENT && glay__box_slider(glay_step_box(step)) && glay__block_needs_basis(&size)) {
    l->min_block_content = false;
    l->min_block = glay_unit_zero();
  }
  if (!l->has_max && max.calc && l->max_block_content) {
    l->content_calc[2] = max;
  }
  if ((r = scrollport_inner(NULL, &min, &max, bb, pb_block, glay_unit_zero(), &l->fixed_max, &l->clamped, error)) != GLAY_OK) {
    return r;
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
    if (!glay_unit_from_px(200.0 * glay__used_zoom(style), &v, &l->clamped)) {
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
      !measuring && !l->cell) {
    /* CSS Sizing 4, 5.2: with a preferred aspect ratio and an automatic block size, the block axis is ratio-dependent: its
       size is the used inline size through the ratio (of the content box, or of the border box for a `<ratio>` alone
       under border-box sizing), and definite, since the inline size is. A content keyword is an automatic block size. */
    GLAY_Ratio ratio;
    bool ratio_border = false;
    if (glay__aspect_ratio(props, style, &l->flow, &ratio, &ratio_border)) {
      GLAY_Unit inl = l->inline_size, through;
      if (!ratio_border) {
        /* The specified size's box: a scrollbar's room is taken out of the content box and not off the ratio. */
        inl = glay_unit_add(l->content_inline, glay_unit_add(l->gutter.inline_start, l->gutter.inline_end, &l->clamped), &l->clamped);
        inl = glay_unit_min_of(inl, l->inline_size);
      }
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
         is a scroll container in that axis. A box with `overflow: clip` in it is not one, and keeps the floor. */
      l->ratio_floor = l->ratio_block && min.kind == GLAY_SV_AUTO && !glay__scroll_overflow(props, style, &l->flow, false);
      if (l->ratio_floor && min.calc) {
        /* calc-size() with that for its basis: its content's size goes through it, once it is laid out (used_block()). */
        l->min_block = glay_unit_zero();
        l->content_calc[1] = min;
      }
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
  if (cell_columns(l, box, space)) {
    /* A cell across its table's inline axis is as wide as its columns, which its own width, min and max have already had
       their part in (css-tables 3, 3.9.3). */
    v = glay_unit_max_of(glay_unit_sub(imposed->value, pb_block, &l->clamped), glay_unit_zero());
    definite = true;
    l->has_max = false;
    l->min_block = glay_unit_zero();
    l->ratio_block = l->ratio_floor = false;
    memset(l->content_calc, 0, sizeof l->content_calc);
    l->min_block_content = l->max_block_content = false;
  }
  if (l->flex_item && !(data->wrapper && cross_block(data, box, l)) && (!measuring || space->flex_block == GLAY_FLEX_BLOCK_NONE) && space->flex_block != GLAY_FLEX_BLOCK_CONTENT &&
      space->flex_block != GLAY_FLEX_BLOCK_LEAST && space->flex_block != GLAY_FLEX_BLOCK_EXACT && imposed->kind == GLAY_SIZE_DEFINITE) {
    /* A block size its flex container imposes: already held to the min and max, and definite (CSS Flexbox 1, 9.8). A
       measure has one for a row item about to be stretched, and its content's percentages resolve against it. (A table's wrapper is as
       high as its captions and its grid, which fills what they leave, and lower where rows collapse; its main size
       is what it was flexed to all the same: Chromium.) */
    v = glay_unit_max_of(glay_unit_sub(imposed->value, pb_block, &l->clamped), glay_unit_zero());
    definite = true;
    l->has_max = false;
    l->min_block = glay_unit_zero();
    l->ratio_block = l->ratio_floor = false;
    memset(l->content_calc, 0, sizeof l->content_calc);
    l->min_block_content = l->max_block_content = false;
  }
  if (data->anonymous && data->flex && space->fragmentainer.within.given) {
    /* The flex or grid container whose content fragment boxes divide is as high as the first of them says. */
    const GLAY_FragmentWithin * in = &space->fragmentainer.within;
    v = in->least;
    definite = in->definite;
    l->min_block = in->definite ? glay_unit_zero() : in->least;
    l->has_max = in->limited;
    l->max_block = in->most;
    l->fixed_max.kind = in->limited ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE;
    l->fixed_max.value = in->most;
  }
  if (data->flex && !data->grid && definite && !measuring && l->max_block_content && !l->flex_item && wrapping_row(data, style)) {
    /* A wrapping row whose definite height a content `max-height` holds: its lines are those of an automatic height that the
       height and the max hold, not those of the height, which would stretch them past their content (Chromium,
       flex-container-max-content-002; a single line keeps the height in both browsers). */
    l->max_block = l->has_max ? glay_unit_min_of(l->max_block, v) : v;
    l->has_max = true;
    l->fixed_max.kind = GLAY_SIZE_DEFINITE;
    l->fixed_max.value = glay_unit_max_of(l->max_block, l->min_block);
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
    /* One that depends on the preferred aspect ratio is not `auto` for margin collapsing (CSS Sizing 4, 5.2), nor zero. */
    l->height_zero = is_zero(v) && !l->ratio_block;
    if (l->has_max) {
      used = glay_unit_min_of(used, l->max_block);
    }
    used = glay_unit_max_of(used, l->min_block);
    l->content_block.kind = GLAY_SIZE_DEFINITE;
    l->content_block.value = used;
  }
  if (!measuring) {
    glay__block_wrap_resume(step, l);
  }
  if ((l->stepped && !data->wrapper) || l->wrap.held) {
    /* The block size that makes its outer size a multiple of its step, in place of its own (glay__rhythm_box()); or the one it has
       without its `shape-inside` (glay__block_wrap_holds()). */
    v = glay_unit_add(l->stepped && !data->wrapper ? l->step_content : l->wrap.hold, l->gutter_block, &l->clamped);
    if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
      l->content_block.value = v;
    }
    l->min_block = l->max_block = v;
    l->has_max = true;
    l->min_block_content = l->max_block_content = false;
  }
  {
    /* A computed block size of `auto` (a refused value reads as its initial value, `auto`). */
    const bool computed_auto = size.kind == GLAY_SV_AUTO && !size.calc; /* calc-size(auto, ...) computes to itself */
    l->child_percent_block = l->content_block;
    l->child_available_block = l->content_block;
    if (l->content_block.kind != GLAY_SIZE_DEFINITE && data->quirks && computed_auto && !l->orthogonal && !out_of_flow &&
        !data->flex && !ends_walk(box)) {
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
    if (glay__block_passed_over(data, l)) {
      /* "Anonymous block boxes are ignored when resolving percentage values" (CSS 2 §9.2.1.1): its content's basis is
         its containing block's. */
      l->child_percent_block = space->percent_block;
      /* So is the room of a `stretch` in the block axis, which is where percentages resolve. */
      l->child_available_block = space->available_block;
      l->reads_available = true;
    }
    if (l->flex_item && !measuring && space->flex_block == GLAY_FLEX_BLOCK_INDEFINITE && imposed->kind == GLAY_SIZE_DEFINITE) {
      /* Its flex container imposes this block size without making it definite (CSS Flexbox 1, 9.8): the percentages of
         its content's heights have no basis. */
      l->child_percent_block.kind = GLAY_SIZE_INDEFINITE;
      l->child_percent_block.value = glay_unit_zero();
    }
    if ((l->cell || l->flex_item) && !measuring && (space->flex_block >= GLAY_FLEX_BLOCK_LEAST) && space->percent_block.kind == GLAY_SIZE_DEFINITE) {
      /* A cell or a flex item that breaks: its children's percentages are of all its height, as where it does not. */
      l->child_percent_block.kind = GLAY_SIZE_DEFINITE;
      l->child_percent_block.value = glay_unit_max_of(glay_unit_sub(space->percent_block.value, pb_block, &l->clamped), glay_unit_zero());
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
      /* §3.5's walk goes on to the initial containing block; both pinned browsers, and web-platform-tests, take the html and body
         elements' margins, borders and padding off it (whatwg/quirks issue 28): the box being filled, its size is known. */
      l->child_percent_block.kind = GLAY_SIZE_DEFINITE;
      l->child_percent_block.value = glay_unit_max_of(glay_unit_sub(l->fill_size, pb_block, &l->clamped), glay_unit_zero());
      if (data->flex) {
        /* A flex or grid container's lines and tracks are laid out in the size it is set to: a least size, as a
           min-height is, that no max-height takes from (step 3). Its items' percentages are of it (Chromium; Firefox
           has neither quirk). */
        l->min_block = l->child_available_block.value;
        l->child_percent_block = l->child_available_block;
      }
    }
  }
  if (!is_zero(l->gutter_block) && l->content_block.kind == GLAY_SIZE_DEFINITE) {
    /* The scrollport's content box is the content box less the block-axis gutter: what the children are offered, as
       their percentage basis and their room, where those are this box's content box. */
    GLAY_Unit full = l->content_block.value;
    l->bar_block = glay_unit_min_of(l->gutter_block, full); /* the box is no larger for a gutter that does not fit in it */
    GLAY_Size * sizes[3] = {&l->content_block, &l->child_percent_block, &l->child_available_block};
    for (int i = 0; i < 3; i++) {
      if (sizes[i]->kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(sizes[i]->value, full) == 0) {
        sizes[i]->value = glay_unit_max_of(glay_unit_sub(full, l->gutter_block, &l->clamped), glay_unit_zero());
      }
    }
  }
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
  l->inset_block = glay__block_passed_over(data, l) ? space->available_block : l->content_block;
  l->reads_available = l->reads_available || glay__block_passed_over(data, l);
  if ((r = scrollport_begin(data, step, l, &size, &min, &max, bb, pb_block, error)) != GLAY_OK) {
    return r;
  }
  l->top_adjoins = !l->independent && is_zero(l->border.block_start) && is_zero(l->padding.block_start);
  if (!l->independent && !data->anonymous) {
    /* "if the ancestor element percentages resolve against does not have a block-start border or padding and is not an
       independent formatting context", and the block-end likewise. An anonymous block box is no such element, and
       holds only inline-level content. */
    if (l->top_adjoins) {
      l->joined |= (uint8_t)(1u << gmark_css_flow_block_side(&l->flow, false));
    }
    if (is_zero(l->border.block_end) && is_zero(l->padding.block_end)) {
      l->joined |= (uint8_t)(1u << gmark_css_flow_block_side(&l->flow, true));
    }
  }
  l->leading = l->top_adjoins;
  l->trail_empty = SIZE_MAX;
  l->last_inflow = SIZE_MAX;
  l->past_first = false;
  if (!measuring && (r = glay__block_break_begin(step, l, error)) != GLAY_OK) {
    return r;
  }
  if (!measuring && (r = glay_fragment_builder_create(glay_step_allocator(step), box, &l->flow, &l->builder, error)) != GLAY_OK) {
    return r;
  }
  if (!measuring) {
    glay__block_floats_begin(step, l);
    glay__block_break_room(step, l);
    if ((r = glay__line_grid_begin(step, l, error)) != GLAY_OK) {
      return r;
    }
    return glay__block_wrap_begin(step, l, error);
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
  GLAY_Edges border = l->border, padding = l->padding;
  if (l->brk.on && l->brk.ends_later) {
    border.block_end = padding.block_end = zero; /* they are in the box's last fragment: this one is cut at its own end */
  }
  memset(&sc, 0, sizeof sc);
  sc.inline_axis = io;
  sc.block_axis = bo;
  sc.scroll_container = l->ov.scroll;
  /* The padding box: inside the border, whose inline sides hold the inline-axis gutters here (glay__block_begin()). */
  pad.offset.inline_offset = glay_unit_sub(l->border.inline_start, l->gutter.inline_start, &l->clamped);
  pad.offset.block_offset = l->border.block_start;
  {
    GLAY_Unit real_start = glay_unit_sub(l->border.inline_start, l->gutter.inline_start, &l->clamped);
    GLAY_Unit real_end = glay_unit_sub(l->border.inline_end, l->gutter.inline_end, &l->clamped);
    pad.size.inline_size = glay_unit_max_of(
        glay_unit_sub(glay_unit_sub(size.inline_size, real_start, &l->clamped), real_end, &l->clamped), zero);
  }
  pad.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, l->border.block_start, &l->clamped),
      border.block_end, &l->clamped), zero);
  sc.gutter_inline_start = l->gutter.inline_start;
  sc.gutter_inline_end = l->gutter.inline_end;
  sc.gutter_block_start = l->gutter.block_start;
  sc.gutter_block_end = l->gutter.block_end;
  sc.scrollport.offset.inline_offset = l->border.inline_start;
  /* (Not outside the padding box where that has no room for the gutter.) */
  sc.scrollport.offset.block_offset = glay_unit_add(pad.offset.block_offset,
      glay_unit_min_of(l->gutter.block_start, pad.size.block_size), &l->clamped);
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
      GLAY_LogicalRect r = glay__block_inflow_rect(l, sc.scrollport.offset);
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
    /* A scrollport empty in one axis, past which nothing reaches in that axis, makes a rectangle of no area with what it
       holds, and both pinned browsers scroll to none of it. The text has no such words, and counts it; of a scrollport
       empty in both axes the browsers disagree, and the text is followed. */
    if ((glay_unit_cmp(sc.scrollport.size.inline_size, zero) == 0) != (glay_unit_cmp(sc.scrollport.size.block_size, zero) == 0) &&
        (glay_unit_cmp(ov.size.inline_size, zero) == 0 || glay_unit_cmp(ov.size.block_size, zero) == 0)) {
      ov = sc.scrollport;
      reach[0] = reach[1] = zero;
    }
    ie = glay_unit_add(sc.scrollport.offset.inline_offset, sc.scrollport.size.inline_size, &l->clamped);
    be = glay_unit_add(sc.scrollport.offset.block_offset, sc.scrollport.size.block_size, &l->clamped);
    if (shows && io == GLAY_OVERFLOW_AUTO && !l->inline_bar && !l->bars_known &&
        (glay_unit_cmp(glay_unit_add(ov.offset.inline_offset, ov.size.inline_size, &l->clamped), ie) > 0 ||
         glay_unit_cmp(reach[0], zero) > 0)) {
      l->inline_bar = true;
      *again = true;
    }
    /* Content alignment that made overflow before the scrollport reachable (align_content()) overflows it too. */
    if (shows && bo == GLAY_OVERFLOW_AUTO && !l->block_bar && !l->bars_known &&
        (glay_unit_cmp(glay_unit_add(ov.offset.block_offset, ov.size.block_size, &l->clamped), be) > 0 ||
         glay_unit_cmp(l->align_reach, zero) > 0 || glay_unit_cmp(reach[1], zero) > 0)) {
      l->block_bar = true;
      *again = true;
    }
    if (*again) {
      return GLAY_OK;
    }
    /* (Of a box that breaks, in the fragment that has its edge.) */
    sc.inline_scrollbar = shows && l->inline_bar && !(l->brk.on && (l->brk.from || l->brk.token) && is_zero(l->gutter_block));
    sc.block_scrollbar = shows && l->block_bar;
    sc.block_start_reach = l->from_end[1] ? reach[1] : l->align_reach;
    sc.inline_start_reach = reach[0];
  }
  else {
    /* `clip` in one axis or both, `visible` in any other (3.1 keeps the pair so): cut at the clip edge where it clips. */
    GLAY_LogicalRect edge = glay__overflow_clip_edge(&l->ov, &l->flow, size, &padding, &border, &l->clamped);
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
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  GLAY_FragmentTransform m;
  GLAY_LogicalRect content;
  GLAY_PhysicalRect pcontent;
  GLAY_Unit w, h, zero = glay_unit_zero();
  GLAY_Result r = GLAY_OK;
  if (!glay__block_styled(data, box) || !style || glay__pseudo_marker(glay_box_pseudo(box))) {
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
  content.offset.block_offset = glay__block_content_block_start(l);
  content.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.inline_size, content.offset.inline_offset,
      &l->clamped), glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped), &l->clamped), zero);
  content.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, content.offset.block_offset,
      &l->clamped), glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), &l->clamped), zero);
  if (glay_logical_to_physical(&l->flow, w, h, &content, &pcontent, &l->clamped) != GLAY_OK) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A box's used flow is outside markup's enumerations", NULL);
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

void glay__block_frame_box(const GLAY_PhysicalRect * r, double out[4]) {
  out[0] = glay_unit_to_px(r->x);
  out[1] = glay_unit_to_px(r->y);
  out[2] = glay_unit_to_px(r->width);
  out[3] = glay_unit_to_px(r->height);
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
  frame.style = data->anonymous ? NULL : glay__block_style_of(box);
  frame.clamped = &l->clamped;
  frame.tree = data->inl->tree;
  frame.url_read = &data->inl->url_shape_read;
  border.offset.inline_offset = zero;
  border.offset.block_offset = zero;
  border.size = size;
  /* The content box as set_transforms() finds it: inside the border (which holds the gutters here) and the padding. */
  content.offset.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  content.offset.block_offset = glay__block_content_block_start(l);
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
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A box's used flow is outside markup's enumerations", NULL);
      }
      glay__block_frame_box(&p, frame.boxes[k]);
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

/* What the fragment box says whose content the box is, where that is a line-clamp container, which the box then is in its place; else NULL. */
static const GLAY_FragmentWithin * clamps_within(const GLAY_BlockModeData * data, const GLAY_ModeStep * step) {
  const GLAY_FragmentWithin * in = &glay_step_space(step)->fragmentainer.within;
  return data->anonymous && in->clamps ? in : NULL;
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
static void clamp_decide(const GLAY_BlockModeData * data, const GLAY_Box * box, BlockLocal * l, const GLAY_FragmentWithin * within, GLAY_Unit size) {
  ClampSearch * s = &l->search;
  uint32_t n = 0;
  bool automatic = false, fits;
  GLAY_Unit limit;
  l->clamp_again = false;
  if (s->phase == 2) {
    return;
  }
  if (within) {
    automatic = within->automatic;
  }
  else {
    glay__max_lines(data->props, glay__block_style_of(box), &n, &automatic);
  }
  if (!automatic) {
    return;
  }
  /* The block size it would have were its automatic block size infinite, in the frame of `size`: its definite size, or
     its max-height (at least its min-height); else infinite. A size-contained box's automatic size is not its content's
     (CSS Containment 2, 3.2), so every opportunity fits as well as the whole. */
  if (l->contain_block || l->max_block_content) {
    return;
  }
  if (within) {
    if (!within->definite && !within->limited) {
      return;
    }
    limit = within->definite ? within->least : glay_unit_max_of(within->most, within->least);
  }
  else if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    limit = glay_unit_add(l->content_block.value, l->bar_block, &l->clamped);
  }
  else if (l->has_max) {
    limit = glay_unit_max_of(l->max_block, l->min_block);
  }
  else {
    return;
  }
  if (l->brk.on && s->phase == 0) {
    size = glay__block_break_reach(l, size); /* else the clamp point is where the content breaks, the last opportunity that is here */
  }
  fits = glay_unit_cmp(size, limit) <= 0;
  if (s->phase == 0) {
    if (fits) {
      return; /* the line-based clamp point fits (and so does all before it), or the whole content does */
    }
    s->lo = 0; /* the container's start: nothing before it */
    s->hi = l->clamp_passed;
    if (l->brk.stopped) { /* the one at the break is met with the line after it, and `widows` may have taken lines from before it */
      s->hi += 1 + glay__inline_break_count(glay__block_style_of(box), data->props->widows);
    }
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
   calc-size()'s basis that is: `content` itself without one. In a box that breaks it is what of that size is left for this
   fragment. */
static GLAY_Result content_size(BlockLocal * l, int which, GLAY_Unit content, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_SizeValue * sv = &l->content_calc[which];
  const GLAY_Unit * basis = l->has_calc_basis ? &l->calc_basis : NULL;
  const bool parted = l->brk.on && sv->calc;
  const GLAY_Unit starts = parted ? glay_unit_add(l->brk.starts[0], l->brk.starts[1], &l->clamped)
                                  : glay_unit_add(l->padding.block_start, l->border.block_start, &l->clamped);
  const GLAY_Unit pb = glay_unit_add(starts, glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
  GLAY_Unit most;
  GLAY_Result r;
  *out = parted ? glay__block_break_flow(l, content) : content;
  if ((r = glay__calc_content(sv, basis, l->calc_bb, pb, out, &l->clamped, error)) != GLAY_OK || !parted) {
    return r;
  }
  if (glay__block_break_goes_on(l)) {
    /* What its content takes is not known before all of it is laid out; a calculation that does not ask for it needs none. */
    most = glay_unit_from_raw(INT32_MAX / 4, NULL);
    if ((r = glay__calc_content(sv, basis, l->calc_bb, pb, &most, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (glay_unit_cmp(most, *out) != 0) {
      *out = content;
      return GLAY_OK;
    }
  }
  *out = glay_unit_max_of(glay_unit_sub(*out, glay_unit_from_raw(l->brk.was.laid, NULL), &l->clamped), glay_unit_zero());
  return GLAY_OK;
}

GLAY_BlockCalc glay__block_calc(BlockLocal * l) {
  GLAY_BlockCalc c;
  c.sv = l->content_calc;
  c.basis = l->has_calc_basis ? &l->calc_basis : NULL;
  c.border_box = l->calc_bb;
  c.pb = glay_unit_add(glay_unit_add(l->padding.block_start, l->border.block_start, &l->clamped),
      glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
  c.gutter = l->gutter_block;
  return c;
}

GLAY_Unit glay__block_limit(BlockLocal * l, GLAY_Unit limit) {
  return glay_unit_max_of(glay_unit_sub(limit, l->gutter_block, &l->clamped), glay_unit_zero());
}

/* The box's border-box block size for its automatic block size `content` (its content box's, the block-axis gutter in it):
   its height, or that clamped by its min and max (§10.7), and the fill quirk's. */
static GLAY_Result used_block(BlockLocal * l, GLAY_Unit content, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit block_size, v;
  GLAY_Result r;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    block_size = glay_unit_add(l->content_block.value, l->bar_block, &l->clamped);
    if (l->ratio_floor) {
      /* CSS Sizing 4, 5.3: never below its content, which its max caps. */
      GLAY_Unit floor = l->has_max ? glay_unit_min_of(content, l->max_block) : content;
      if (l->content_calc[1].calc && (r = content_size(l, 1, floor, &floor, error)) != GLAY_OK) {
        return r;
      }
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
     max first (§10.7). With a preferred aspect ratio that is the automatic block size the ratio gives, whatever its content
     needs, which only an automatic minimum asks for (both pinned browsers). */
  if (l->ratio_basis) {
    content = l->ratio_size;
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
    if (l->contain_block) {
      /* Size containment sizes a fieldset as if it had no content, its legend among it (both pinned browsers): an
         automatic height and a definite one. */
      block_size = glay_unit_sub(block_size, glay_unit_sub(l->fs_spill, l->fs_taken, &l->clamped), &l->clamped);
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

/* Move the box's content, which is placed, in the block axis. */
static void shift_content(BlockLocal * l, GLAY_Unit shift) {
  if (glay_unit_cmp(shift, glay_unit_zero()) == 0) {
    return;
  }
  glay__fragment_builder_shift_children(l->builder, shift, &l->clamped);
  for (size_t i = 0; i < l->excl.set.count; i++) {
    const GLAY_WrapItem * it = &l->excl.set.item[i];
    if (it->placed != SIZE_MAX) {
      glay__fragment_builder_set_child_block_offset(l->builder, it->placed,
          glay_unit_sub(it->rect.offset.block_offset, glay__wrap_set_passed(l->data->props, &l->excl.set, it->box), &l->clamped));
    }
  }
  if (l->baselines.has_first) {
    l->baselines.first = glay_unit_add(l->baselines.first, shift, &l->clamped);
  }
  if (l->baselines.has_last) {
    l->baselines.last = glay_unit_add(l->baselines.last, shift, &l->clamped);
  }
  l->baseline_source.auto_at = glay_unit_add(l->baseline_source.auto_at, shift, &l->clamped);
  l->inflow_block_end = glay_unit_add(l->inflow_block_end, shift, &l->clamped);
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
static GLAY_Unit align_content(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit block_size, GLAY_Unit subject) {
  GLAY_Unit zero = glay_unit_zero(), container, free_space, shift = zero;
  GLAY_Overflow bo = glay__overflow_block(&l->ov, &l->flow);
  bool scrollable = l->ov.scroll && (bo == GLAY_OVERFLOW_HIDDEN || bo == GLAY_OVERFLOW_SCROLL || bo == GLAY_OVERFLOW_AUTO);
  bool safe = l->align_safety == GLAY_ALIGN_SAFE || (l->align_safety == GLAY_ALIGN_DEFAULT && !scrollable);
  l->align_reach = zero;
  if (!l->cell_baseline && (l->align == GLAY_ALIGN_NORMAL || l->align == GLAY_ALIGN_START)) {
    return zero;
  }
  if (l->cell_baseline) {
    /* A cell's baseline is its first line's or row's, else the end of its content. */
    const GLAY_Unit own = l->baselines.has_first && !l->contain_layout
                              ? l->baselines.first
                              : glay_unit_add(glay__block_content_block_start(l), subject, &l->clamped);
    shift = glay_unit_max_of(glay_unit_sub(space->baseline_shim.start, own, &l->clamped), zero);
    l->cell_first = glay_unit_add(own, shift, &l->clamped);
  }
  else {
    /* The content box: inside the padding and border, and the block-axis gutters the block size holds (glay__block_begin()). */
    container = glay_unit_sub(glay_unit_sub(block_size, glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end,
        &l->clamped), glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped), &l->clamped),
        l->gutter_block, &l->clamped);
    if (l->brk.on && l->brk.ends_later) {
      container = glay_unit_add(container, glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
    }
    free_space = glay_unit_sub(glay_unit_max_of(container, zero), subject, &l->clamped);
    if (glay_unit_cmp(free_space, zero) < 0 && safe) {
      return zero;
    }
    shift = l->align == GLAY_ALIGN_END ? free_space : glay_unit_from_raw(glay_unit_to_raw(free_space) / 2, &l->clamped);
  }
  shift_content(l, shift);
  if (scrollable && glay_unit_cmp(shift, zero) < 0) {
    l->align_reach = glay_unit_sub(zero, shift, &l->clamped);
  }
  return shift;
}

/* Whether child fragment `i` is a float, whose margins collapse with none and are never trimmed. */
/* Whether a child of the fragment is no part of the flow: a float, or an exclusion that is kept where it was. */
static bool child_floats(BlockLocal * l, size_t i) {
  GLAY_LogicalOffset at;
  const GLAY_Box * b = glay_fragment_box(glay__fragment_builder_child(l->builder, i, &at));
  return (b && glay__box_floats(b)) || glay__block_excl_held(l, i);
}

/* The box's size, its content placed in it: what finish() does before the out-of-flow boxes the box contains. */
static GLAY_Result finish_size(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_LayoutOutputs outputs;
  GLAY_Unit content, content_pre, block_size, subject, end = glay_unit_zero(), shift, stepped;
  GLAY_LogicalSize size;
  bool end_adjoins, empty_zero, rest_zero;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  if (data->columns && l->brk.on && l->brk.stopped) {
    l->trim_end = false; /* more of the flow is in another column, or after what spans them */
  }
  if (glay__block_tail_trims(l)) {
    return GLAY_OK;
  }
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
    end = glay_unit_add(glay__block_content_block_start(l), l->pos, &l->clamped);
    memset(&l->strut, 0, sizeof l->strut);
    {
      /* The used values of what was discarded are zero: the last box's block-end margin, and both margins of the boxes
         that collapse through after it. */
      size_t n = glay__fragment_builder_child_count(l->builder);
      GMARK_CSS_Side bs = gmark_css_flow_block_side(&l->flow, false), be = gmark_css_flow_block_side(&l->flow, true);
      if (l->trail_empty != SIZE_MAX) {
        size_t last = l->trail_empty;
        for (size_t i = l->trail_empty; i < n; i++) {
          if (child_floats(l, i)) {
            continue;
          }
          glay__fragment_builder_trim_child_margin(l->builder, i, bs);
          glay__fragment_builder_trim_child_margin(l->builder, i, be);
        }
        while (last && child_floats(l, last - 1)) {
          last--;
        }
        if (last) {
          glay__fragment_builder_trim_child_margin(l->builder, last - 1, be);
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
        if (!child_floats(l, i)) {
          glay__fragment_builder_set_child_block_offset(l->builder, i, end);
        }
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
    /* So is one, of the height or the min-height, that leaves some of it after the content of a box that breaks. */
    if ((r = content_size(l, 1, glay_unit_zero(), &empty, error)) != GLAY_OK) {
      return r;
    }
    rest_zero = empty_zero && is_zero(empty);
  }
  if (l->brk.from && !l->placed && !l->brk.slice_last && !l->brk.stopped && end_adjoins && rest_zero && is_zero(l->min_block) &&
      (l->content_block.kind != GLAY_SIZE_DEFINITE || is_zero(l->content_block.value))) {
    /* What went on of it holds nothing: the margins round it adjoin the break. */
    outputs.collapsed_through = true;
    outputs.start_margin_strut = l->strut;
    content = glay_unit_zero();
  }
  else if (!l->placed && (!l->contain_block || is_zero(l->cis_block)) && l->top_adjoins && end_adjoins &&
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
    if (!glay__block_settle(l, &l->strut)) {
      return GLAY_OK;
    }
  }
  else {
    outputs.start_margin_strut = l->leading_strut;
    /* §8.3.1: the last child's block-end margin adjoins this box's "if the parent has 'auto' computed
       height"; otherwise §10.6.3 counts it into the content. Under §10.7 a min-height or max-height that
       changes the tentative auto height applies the rules again with that value as the computed height,
       which is then not 'auto': the margin stays inside, and the height is that value whatever it holds.
       Both pinned browsers agree (the corpus's collapse-min-height-last-child). */
    if (end_adjoins && l->height_auto && !l->floats.end_held) {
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
    else if (end_adjoins && l->ratio_block) {
      /* The content's size that the ratio's block size is held to is that of an automatic height, which ends at the last
         child's border edge; the margin is not the parent's either, and overflows it (both pinned browsers). */
      content = l->pos;
    }
    else {
      content = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
    }
  }
  content = glay_unit_add(glay__block_floats_end(l, content), l->lines.content.end, &l->clamped); /* (which its alignment puts there) */
  /* The alignment subject is the content as laid out, whatever size containment sizes the box as. */
  subject = glay_unit_max_of(content, glay_unit_zero());
  content = glay__block_wrap_content(l, content);
  if (l->contain_block && !outputs.collapsed_through) {
    /* CSS Containment 2, 3.2: sized as if it had no content but its contain-intrinsic block size (CSS Sizing 4, 5.2:
       "as if it contained a single in-flow child" of it, which stops the last child's margin adjoining the box's). Its
       children are laid out, and overflow. */
    content = l->cis_block;
    outputs.end_margin_strut = (GLAY_MarginStrut){0};
  }
  /* A content block size is never negative, whatever negative margins pulled it to. Under a scrollbar the content box
     holds the block-axis gutter as well (glay__block_begin()). Before a block overflow ellipsis shrank the line before a clamp point,
     it was `shrink` more. */
  content_pre = glay_unit_add(glay_unit_max_of(glay_unit_add(content, l->clamp_shrink, &l->clamped), glay_unit_zero()),
      l->gutter_block, &l->clamped);
  content = glay_unit_add(glay_unit_max_of(content, glay_unit_zero()), l->gutter_block, &l->clamped);
  if (l->clamp_root && l->clamp.active) {
    clamp_decide(data, glay_step_box(step), l, clamps_within(data, step), l->contain_block ? content : content_pre);
    if (l->clamp_again) {
      return GLAY_OK;
    }
  }
  if (l->brk.on) {
    content = glay_unit_add(glay__block_break_content(l, glay_unit_sub(content, l->gutter_block, &l->clamped)), l->gutter_block, &l->clamped);
  }
  if ((r = used_block(l, content, &block_size, error)) != GLAY_OK) {
    return r;
  }
  stepped = glay_unit_zero();
  if (l->wrap.keeps) {
    block_size = l->wrap.keep; /* "the position and size of the exclusions are not re-processed" */
  }
  if (l->brk.on) {
    /* A fieldset's own min-height breaks as any other; what it grew the box by is in the last of what is here. */
    GLAY_Unit plain;
    const GLAY_Edges padding = l->padding;
    if ((r = glay__rhythm_box(l, glay_step_box(step), &glay_step_space(step)->flow, &block_size, &stepped, error)) != GLAY_OK || l->step_again) {
      return r;
    }
    plain = block_size;
    block_size = glay_unit_add(block_size, l->fs_growth, &l->clamped);
    if ((r = glay__block_break_size(step, l, &block_size, error)) != GLAY_OK || l->brk.push) {
      return r;
    }
    if (l->brk.token && !glay_break_token_ended(l->brk.token)) {
      l->padding = padding; /* with that it goes on, and has none here */
      stepped = glay_unit_zero();
    }
    l->fs_growth = glay_unit_min_of(l->fs_growth, glay_unit_max_of(glay_unit_sub(block_size, plain, &l->clamped), glay_unit_zero()));
    block_size = glay_unit_sub(block_size, l->fs_growth, &l->clamped);
  }
  if ((r = glay__block_wrap_end(l, error)) != GLAY_OK || glay__block_wrap_holds(l, block_size)) {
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
  if (!l->brk.on && ((r = glay__rhythm_box(l, glay_step_box(step), &glay_step_space(step)->flow, &block_size, &stepped, error)) != GLAY_OK ||
                        l->step_again)) {
    return r;
  }
  if (l->lines.found.has && !l->brk.on) {
    const GLAY_Unit growth = l->fs_growth;
    const GLAY_Unit ring = glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
        glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped);
    GLAY_Unit used[3];
    for (int i = 0; i < 3; i++) {
      if ((r = used_block(l, glay__line_grid_content(l, content, i, used), &used[i], error)) != GLAY_OK) {
        return r;
      }
      used[i] = glay_unit_sub(used[i], ring, &l->clamped);
    }
    l->fs_growth = growth; /* (that of the height it has) */
    glay__line_grid_size(l, content, used, &block_size);
  }
  /* Content that breaks is in no one place to be aligned in; what begins and ends in this fragment is aligned in the part of the
     box that is here. */
  shift = glay__block_break_content_parted(l) ? glay_unit_zero() : align_content(l, glay_step_space(step), block_size, subject);
  shift_content(l, stepped);
  shift = glay_unit_add(shift, stepped, &l->clamped);
  const uint8_t up = glay_unit_cmp(stepped, glay_unit_zero()) != 0 || l->cell_baseline ? 0 : l->align == GLAY_ALIGN_END ? 2 : 1;
  if ((r = glay__line_grid_shifted(step, l, shift, subject, up, error)) != GLAY_OK || l->excl.items_again) {
    return r;
  }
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
  if (l->cell) {
    /* Its padding and borders may be more than its columns, or than what collapsed rows leave of its own (both browsers). */
    const GLAY_ConstraintSpace * space = glay_step_space(step);
    const GLAY_Size * extent = l->orthogonal ? &space->fixed_inline : &space->fixed_block;
    if (extent->kind == GLAY_SIZE_DEFINITE) {
      block_size = space->flex_block == GLAY_FLEX_BLOCK_LEAST ? glay_unit_max_of(block_size, extent->value) : extent->value;
    }
  }
  size.block_size = block_size;
  if ((r = glay_fragment_builder_set_size(l->builder, size, error)) != GLAY_OK) {
    return r;
  }
  if (l->clamp_root) {
    /* What its floats are clipped at: its content box's block-end edge. */
    GLAY_Unit edges = glay_unit_add(glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), l->gutter_block, &l->clamped);
    GLAY_Unit end = glay_unit_sub(block_size, edges, &l->clamped);
    if (clamps_within(data, step)) {
      end = glay_unit_max_of(end, glay_step_space(step)->fragmentainer.within.least); /* that of the box round it, which may be higher */
    }
    glay__fragment_builder_set_clamp_edge(l->builder, glay_unit_max_of(end, glay__block_content_block_start(l)));
  }
  if (l->independent && l->brk.from && !l->brk.stopped && (data->grid || !(l->placed || l->ifc || l->cell || data->flex || data->wrapper || data->columns)) &&
      is_zero(size.block_size)) {
    /* What went on of a grid container, or of a root that holds no more, is of no height, whatever overflows it there: the margins round it
       adjoin the break, as they do round a block above. (Those round a flex container do not in Chromium, the one browser that takes a
       line without height over the break.) */
    outputs.collapsed_through = true;
    outputs.start_margin_strut = outputs.end_margin_strut = (GLAY_MarginStrut){0};
  }
  l->outputs = outputs;
  l->size = size;
  l->finishing = true;
  return GLAY_OK;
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

/* What an answer read: the box's used inline size, the two percentage bases, and the flow (design.md §4). */
static void answer_reads(const GLAY_BlockModeData * data, GLAY_ModeStep * step, const BlockLocal * l, GLAY_Dependencies * deps) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  glay_deps_init(deps);
  glay_deps_exact(deps, l->orthogonal ? GLAY_FIELD_FIXED_BLOCK : GLAY_FIELD_FIXED_INLINE,
      l->orthogonal ? space->fixed_block.value : space->fixed_inline.value);
  if (l->orthogonal) {
    /* Whether its parent stretches it (glay__block_begin()). */
    glay_deps_exact(deps, GLAY_FIELD_FIXED_INLINE, space->fixed_inline.value);
  }
  glay_deps_exact(deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  glay_deps_exact(deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
  glay_deps_exact(deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (data->embedded) {
    glay_deps_exact(deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
  }
  if (l->cell || glay__math_cell_row(l->box)) {
    glay_deps_exact(deps, GLAY_FIELD_CHARACTER_AXIS, glay_unit_zero());
  }
  if (l->cell) {
    glay_deps_exact(deps, GLAY_FIELD_CELL_BORDERS, glay_unit_zero());
  }
  if (glay__box_abspos(glay_step_box(step))) {
    /* Whether its containing block stretches it (glay__block_begin()). */
    glay_deps_exact(deps, l->orthogonal ? GLAY_FIELD_FIXED_INLINE : GLAY_FIELD_FIXED_BLOCK,
        l->orthogonal ? space->fixed_inline.value : space->fixed_block.value);
  }
  if (l->flex_item) {
    /* Whether its flex container imposes a block size, and how (glay__block_begin()). */
    glay_deps_exact(deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    glay_deps_exact(deps, GLAY_FIELD_BASELINE_SHIM, glay_unit_zero());
  }
  if (glay__block_grid(l) && glay__grid_reads_subgrid(glay__block_grid(l))) {
    glay_deps_exact(deps, GLAY_FIELD_SUBGRID, glay_unit_zero());
  }
  if (l->reads_joined) {
    glay_deps_exact(deps, GLAY_FIELD_STRETCH_JOINED, glay_unit_zero());
  }
  if (glay__block_passed_over(data, l)) {
    glay_deps_exact(deps, GLAY_FIELD_CELL_LENGTH, glay_unit_zero());
  }
  if (l->fill || l->reads_available) {
    glay_deps_exact(deps, l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK,
        l->orthogonal ? space->available_inline.value : space->available_block.value);
  }
  if (data->math) {
    glay_deps_exact(deps, GLAY_FIELD_CONTENT_INLINE, glay_unit_zero()); /* (glay__math_resize()) */
    if (glay__box_math(glay_step_box(step))->embellishment.core) {
      glay_deps_exact(deps, GLAY_FIELD_MATH_STRETCH, glay_unit_zero());
    }
  }
  if (l->reads_environment) {
    glay_deps_exact(deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  if (l->reads_scrollport) {
    glay_deps_exact(deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  }
  /* Whether a clamp counts through it, and how much of it is left, decides which of its content is suppressed and what
     it reports: every answer read it, the zeroed one included. */
  glay_deps_exact(deps, GLAY_FIELD_LINE_CLAMP, glay_unit_zero());
  if (!l->independent && !l->group_own) {
    glay_deps_exact(deps, GLAY_FIELD_TEXT_GROUP, glay_unit_zero());
  }
  if (data->wrapper) {
    glay__table_wrap_reads(l, space, deps);
  }
}

/* The answer of a box that settled where it starts and stopped there (BlockFloats::stopped): no content, and the start; and
   of one that does not begin in this fragmentainer (BlockBreak::push): a token alone. */
static GLAY_Result finish_stopped(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out,
    GLAY_Error * error) {
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  GLAY_FragmentBuilder * b = NULL;
  GLAY_Fragment * frag = NULL;
  GLAY_LogicalSize size = {l->inline_size, glay_unit_zero()};
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  if (l->floats.stopped) {
    outputs.settled_only = true;
    outputs.start_margin_strut = l->floats.stopped_strut;
  }
  else {
    outputs.start_margin_strut = l->leading ? l->strut : l->leading_strut; /* (it does not begin here) */
  }
  if ((r = glay_fragment_builder_create(l->allocator, glay_step_box(step), &l->flow, &b, error)) != GLAY_OK) {
    return r;
  }
  if ((r = glay_fragment_builder_set_size(b, size, error)) != GLAY_OK) {
    glay_fragment_builder_discard(b);
    return r;
  }
  if (!l->floats.stopped) {
    GLAY_BreakTokenInit init;
    memset(&init, 0, sizeof init);
    init.box = glay_step_box(step);
    init.before = true;
    /* (finish() may have made a token before the box was found to stop: this one takes its place.) */
    glay_break_token_unref(l->brk.token);
    l->brk.token = NULL;
    if ((r = glay_break_token_create(l->allocator, &init, &l->brk.token, error)) != GLAY_OK) {
      glay_fragment_builder_discard(b);
      return r;
    }
    glay_fragment_builder_set_break_token(b, l->brk.token);
  }
  if ((r = glay_fragment_builder_finish(b, &frag, error)) != GLAY_OK) {
    return r;
  }
  answer_reads(data, step, l, &deps);
  if ((r = glay__block_break_answer(l, glay_step_space(step), &outputs, &deps, error)) == GLAY_OK) {
    glay__block_floats_answer(l, glay_step_space(step), &outputs, &deps);
    r = glay_layout_result_create(l->allocator, frag, &outputs, &deps, glay_step_space(step), out, error);
  }
  glay_fragment_unref(frag);
  return r;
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
    return r; /* or a line-clamp container's next pass, or its floats' */
  }
  if (!l->excl.done) {
    if ((r = glay__block_excl_settle(step, l, waiting, error)) != GLAY_OK || *waiting) {
      return r;
    }
    l->excl.done = true;
    if ((r = glay__block_wrap_end(l, error)) != GLAY_OK || (r = glay__block_oof_start(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  if (l->oof.count &&
      ((r = glay__oof_run(&l->solve, step, l->builder, &l->oof, waiting, error)) != GLAY_OK || *waiting)) {
    return r;
  }
  if ((r = glay__positioned_end(step, l, error)) != GLAY_OK || (r = suppress_skipped(l, glay_step_box(step), error)) != GLAY_OK) {
    return r;
  }
  outputs = l->outputs;
  size = l->size;
  if (data->math) {
    glay__math_outputs(l, size, &outputs.math);
  }
  if ((r = place_motion(data, glay_step_box(step), l, size, error)) != GLAY_OK ||
      (r = set_transforms(data, glay_step_box(step), l, size, error)) != GLAY_OK ||
      (r = judge_lines(data, glay_step_box(step), l, error)) != GLAY_OK ||
      (r = overflow_finish(l, size, again, error)) != GLAY_OK || *again || (r = glay__block_wrap_end(l, error)) != GLAY_OK ||
      (r = glay__block_excl_end(step, l, error)) != GLAY_OK || l->excl.again) {
    return r;
  }
  if (l->brk.scouts) {
    *again = l->bars_known = true; /* and now in the fragmentainer */
    return GLAY_OK;
  }
  /* The outside marker is placed after: it is outside the box, and what a scroll container scrolls is its content. */
  if (l->marker_res && !l->brk.owes_marker && (r = glay__block_place_marker(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  if (data->wrapper && glay__box_math(glay_step_box(step))) {
    if ((r = glay__math_table_baseline(data->inl, a, glay__block_style_of(glay_step_box(step)), size.block_size,
             &l->flow, &l->baselines.first, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    l->baselines.last = l->baselines.first;
    l->baselines.has_first = l->baselines.has_last = true;
    memset(&l->baseline_source, 0, sizeof l->baseline_source); /* of no line's */
  }
  if (l->contain_layout) {
    /* CSS Containment 2, 3.1: a layout-contained box's baselines are not its content's; it has none of its own. */
    memset(&l->baselines, 0, sizeof l->baselines);
    memset(&l->baseline_source, 0, sizeof l->baseline_source);
  }
  if (!data->anonymous) {
    /* The content box (container queries read a query container's, CSS Conditional 5, 5.1): inside the border, the
       inline-axis gutters counted with it (glay__block_begin()), the padding, and the block-axis gutters, which the block size
       holds. */
    GLAY_LogicalRect cb;
    GLAY_Unit pbi = glay_unit_add(glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped),
        glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped), &l->clamped);
    GLAY_Unit pbb = glay_unit_add(glay_unit_add(glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped),
                                      glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped), &l->clamped),
        l->gutter_block, &l->clamped);
    if (l->brk.ends_later) { /* (its end edges are in a later fragment) */
      pbb = glay_unit_sub(pbb, glay_unit_add(l->border.block_end, l->padding.block_end, &l->clamped), &l->clamped);
    }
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
    const GLAY_CellBorders * borders = &glay_step_space(step)->cell_borders;
    const bool empty = !borders->collapsed && glay__box_table(glay_step_box(step))->part == GLAY_TABLE_BOX_CELL &&
        glay__table_cell_empty(glay_step_box(step));
    if (borders->collapsed || empty) {
      GLAY_FragmentTable * record = (GLAY_FragmentTable *)a->calloc_fn(a->ctx, 1, sizeof *record);
      if (!record) {
        glay__error_set(error, GLAY_ERR_OOM, "Out of memory for the borders of a table's cell", NULL);
        return GLAY_ERR_OOM;
      }
      record->empty_cell = empty;
      record->has_border = borders->collapsed;
      if (borders->collapsed) {
        memcpy(record->border, borders->width, sizeof record->border);
      }
      glay__fragment_builder_set_table(l->builder, record);
    }
    glay__fragment_builder_set_sticky_containing(l->builder);
    if (glay__box_region(glay_step_box(step)) && (r = glay__region_report(l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (data->wrapper) {
    glay__fragment_builder_set_sticky_containing(l->builder);
  }
  if (l->cell_baseline) {
    l->baselines.has_first = true;
    l->baselines.first = l->cell_first; /* its table reads it */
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
    glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
    return r;
  }
  outputs.refusals = l->refusals;
  outputs.placed = l->placed_boxes;
  outputs.refusal_count = l->refusal_count;
  if (!l->independent && l->has_line_room) {
    outputs.has_line_room = true;
    outputs.line_room = l->line_room;
  }
  answer_reads(data, step, l, &deps);
  if ((r = glay__block_break_answer(l, space, &outputs, &deps, error)) == GLAY_OK) {
    glay__block_floats_answer(l, space, &outputs, &deps);
    r = glay_layout_result_create(a, frag, &outputs, &deps, space, out, error);
  }
  glay_fragment_unref(frag);
  glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
  return r;
}

/* The clamp the box counts through its content (BlockLocal::clamp): its space's, or a line-clamp container's own (CSS
   Overflow 4, `max-lines`): the line-based clamp point after its Nth line box, or for `auto` alone a count of its
   opportunities, or the search's opportunity (clamp_decide()). A line-clamp container's start is its first opportunity. */
static void clamp_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_Box * box = glay_step_box(step);
  l->clamp = glay_step_space(step)->line_clamp;
  const GLAY_FragmentWithin * within = clamps_within(data, step);
  l->clamp_root = within || (!data->anonymous && !glay__pseudo_marker(glay_box_pseudo(box)) && !glay__region_clamped(box) &&
                                !glay__box_textarea(box) && glay__line_clamp_container(data->props, glay__block_style_of(box)));
  if (l->clamp_root) {
    uint32_t n = 0;
    bool automatic = false;
    if (within) {
      n = within->lines;
    }
    else {
      glay__max_lines(data->props, glay__block_style_of(box), &n, &automatic);
    }
    memset(&l->clamp, 0, sizeof l->clamp);
    /* (With no limit there is no clamp point; its floats are clipped as any line-clamp container's.) */
    l->clamp.active = true;
    if (l->brk.from && l->brk.was.clamp == GLAY_BREAK_CLAMPED) {
      /* The clamp point is behind it: what goes on is a box that holds it, and the next opportunity is after that. */
      l->search.phase = 2;
      return;
    }
    if (l->search.phase == 0 && l->brk.from && l->brk.was.clamp == GLAY_BREAK_CLAMPING) {
      l->clamp.lines = l->brk.was.clamp_lines;
      l->clamp.skip = l->brk.was.clamp_skip;
    }
    else if (l->search.phase == 0) {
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
  GLAY_Unit zero = glay_unit_zero(), height, margin_box, space, spill, offset, border_offset, more[2];
  GLAY_LogicalSize size;
  GLAY_LogicalOffset at, moved;
  GLAY_FragmentFieldset fs;
  size_t index;
  GLAY_Result r;
  const size_t found = l->oof.count;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK) {
    return r;
  }
  size = glay_fragment_size_in(f, &l->flow);
  height = size.block_size;
  if ((r = glay__rhythm_margins(data->props, l->child, height, glay_unit_add(l->child_margin_start, l->child_margin_end, &l->clamped), &more[0],
           &more[1], &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  l->child_margin_start = glay_unit_add(l->child_margin_start, more[0], &l->clamped);
  l->child_margin_end = glay_unit_add(l->child_margin_end, more[1], &l->clamped);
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
  l->fs_taken = zero;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    l->fs_taken = glay_unit_min_of(l->content_block.value, spill);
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
      ms = glay__block_justify(l->child_justify, l->child_justify_safety, l->content_inline, l->child_ms, l->child_me, size.inline_size,
          &l->clamped);
    }
    l->child_used_start = glay__block_used_start_margin(l->child_ms, ms);
    l->child_used_end = glay__block_end_margin(l->child_justify, l->content_inline, l->child_ms, l->child_me, size.inline_size, ms, &l->clamped);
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
    const GLAY_LogicalRect rect = {at, size};
    if ((r = glay__block_item_at(l, l->child, res, &rect, error)) != GLAY_OK) {
      return r;
    }
  }
  {
    GLAY_InsetBasis basis = {&l->flow, l->content_inline, l->inset_block};
    if ((r = glay__relative_offset(data->props, glay__block_style_of(l->child), &basis, &moved, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK) {
    return r;
  }
  index = glay__fragment_builder_child_count(l->builder) - 1;
  {
    GLAY_WrapItem * own = glay__wrap_set_find(&l->excl.set, l->child);
    if (own) {
      own->placed = index;
    }
  }
  if ((r = glay__block_record_used(l, index, false, false, error)) != GLAY_OK ||
      (r = glay__mark_sticky(data->props, l->allocator, glay__block_style_of(l->child), &l->flow, l->content_inline, false, l->builder,
           index, NULL, &l->clamped, error)) != GLAY_OK ||
      (r = glay__block_oof_from_child(l, res, error)) != GLAY_OK || (r = glay__block_excl_note(l, l->child, NULL, res, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = found; i < l->oof.count; i++) {
    l->oof.items[i].of_legend = true;
    l->oof.items[i].legend_room = spill;
  }
  glay__fragment_builder_set_child_unscrolled(l->builder, index);
  glay__fragment_builder_set_fieldset(l->builder, &fs);
  l->fs_legend_offset = moved.block_offset;
  if (l->brk.on && (r = glay__block_break_legend(l, offset, height, error)) != GLAY_OK) {
    return r;
  }
  /* Its content box's sizes, less what the legend took. */
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    l->child_percent_block = l->child_available_block = l->inset_block = l->content_block;
  }
  l->legend_done = true;
  l->on_legend = false;
  l->child_sized = false;
  l->child = NULL;
  return glay__block_content_start(data, step, l, error);
}

static GLAY_Result start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error) {
  GLAY_Result r;
  *waiting = false;
  if ((r = glay__block_begin(data, step, l, false, error)) != GLAY_OK) {
    return r;
  }
  l->ortho_room_scanned = false;
  if (!l->fieldset) {
    clamp_start(data, step, l); /* `continue` is not the anonymous content box's */
  }
  if ((!l->brk.from || l->brk.was.marker) && (l->marker = outside_marker(data, glay_step_box(step))) != NULL) {
    marker_ask(step, l);
    *waiting = true;
    return GLAY_OK;
  }
  return glay__block_content_start(data, step, l, error);
}

void glay__block_flex_absorb(void * user, const GLAY_Dependencies * deps) {
  glay__block_absorb((BlockLocal *)user, deps);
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
    const GLAY_LanesDirection * lanes, GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_Unit end, GLAY_Error * error) {
  const bool sized = in->content_block->kind == GLAY_SIZE_DEFINITE; /* (or size-contained) */
  GLAY_Unit height = sized ? in->content_block->value : end;
  GLAY_Result r;
  /* In one that breaks, those at its content's block start are found where it starts, and the others in the fragment its content ends in. */
  const bool goes_on = l->brk.on && glay__block_break_goes_on(l);
  const GLAY_Unit part = l->brk.from ? glay_unit_neg(glay__positioned_content_start(l)) : glay_unit_zero();
  const GLAY_Unit part_end = l->brk.on ? glay_unit_add(part, glay__block_break_left(l), &l->clamped) : glay_unit_max();
  const bool past = l->brk.on && sized && glay_unit_cmp(height, part_end) > 0; /* its own size goes on */
  if (l->brk.from && glay_break_token_finished(l->brk.from)) {
    return GLAY_OK;
  }
  if (!sized) {
    height = l->has_max ? glay_unit_min_of(height, l->max_block) : height;
    height = glay_unit_max_of(height, l->min_block);
  }
  for (const GLAY_Box * b = glay_box_first_child(l->box); b; b = glay_box_next_sibling(b)) {
    GLAY_Oof e;
    int main, cross;
    bool column, safe, starts = !grid || !l->brk.on || glay__static_at_start(l->data->props, b, glay__block_style_of(l->box), &l->flow);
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
      starts = starts && (!block || side < 0);
    }
    /* Grid lanes (CSS Grid 3, #abspos): filled from the end of its stacking axis, a container has the static position of a
       child at that end of its content box, whatever the child's alignment; with its grid axis reversed, at the far side of
       that where the alignment says nothing (as Chromium does). */
    for (int logical = 0; lanes && logical < 2; logical++) {
      const bool block = logical == 1;
      const int a = gmark_css_flow_axis(&l->flow, !block) == GMARK_CSS_AXIS_HORIZONTAL ? 0 : 1;
      if (lanes->fill_reverse && lanes->stack == logical) {
        e.flex_static[a] = (glay__start_is_low(&l->flow, a) ? GLAY_STATIC_HIGH : GLAY_STATIC_LOW) | GLAY_STATIC_CONTENT;
        starts = starts && !block;
      }
      else if (lanes->track_reverse && lanes->stack != logical) {
        e.flex_static[a] |= GLAY_STATIC_FROM_END;
        starts = starts && !block;
      }
    }
    if (starts ? l->brk.from != NULL : goes_on) {
      continue;
    }
    if (!starts && (l->brk.from || past)) {
      /* Where it goes is known in the whole of the container, and here only one that is in the fragmentainer can find that. */
      e.flex_static[gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? 0 : 1] |= GLAY_STATIC_PARTED;
      e.static_part[0] = part;
      e.static_part[1] = past ? part_end : glay_unit_max();
      e.static_consumed = l->brk.from ? glay_break_token_consumed_block_size(l->brk.from) : glay_unit_zero();
    }
    if (l->brk.from) {
      const GLAY_Unit from = glay__positioned_content_start(l);
      e.rect.size.block_size = sized ? height : glay_unit_sub(glay_unit_add(block_start, height, &l->clamped), from, &l->clamped);
      e.rect.offset.block_offset = from;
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
  const bool parts = l->brk.on; /* what of it is in its fragmentainer (flex_break.c) */
  const GLAY_Flex * flex;
  const GLAY_Grid * grid = NULL;
  memset(&in, 0, sizeof in);
  in.props = data->props;
  in.box = l->box;
  in.flow = l->flow;
  in.content_inline = l->content_inline;
  in.percent_block = &l->child_percent_block;
  in.content_block = &l->content_block;
  in.min_block = glay__block_limit(l, l->min_block);
  in.has_max = l->has_max;
  in.max_block = glay__block_limit(l, l->max_block);
  in.calc = glay__block_calc(l);
  in.scrollport = &l->scrollport;
  in.absorb = glay__block_flex_absorb;
  in.user = l;
  const GLAY_WrapItems wrapped = {&l->excl.set, &l->excl.told, glay__line_grid_in(l, glay__block_content_block_start(l))};
  in.wrapped = &wrapped;
  in.clamped = &l->clamped;
  for (const GLAY_Box * k = glay__block_in_flow(glay_box_first_child(l->box)); !l->ortho_room_scanned && k; k = glay__block_in_flow(glay_box_next_sibling(k))) {
    GMARK_CSS_Flow kf;
    if (glay_box_anonymous(k) || glay__box_replaced(k)) {
      continue;
    }
    kf = gmark_css_computed_flow(glay__block_style_of(k));
    if (gmark_css_flow_axis(&kf, true) != gmark_css_flow_axis(&l->flow, true)) {
      /* An orthogonal item's inline size is fitted into this box's block size (CSS Writing Modes 4, 7.3.1). */
      if ((r = glay__block_orthogonal_available(l, glay_step_space(step), &l->ortho_room, error)) != GLAY_OK) {
        return r;
      }
      break;
    }
  }
  l->ortho_room_scanned = true;
  in.ortho_room = l->ortho_room;
  if ((r = glay__block_grid_contained(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Size contained = {GLAY_SIZE_DEFINITE, l->cis_block};
  if (l->contain_block && l->content_block.kind != GLAY_SIZE_DEFINITE) {
    /* CSS Containment 2, 3.2: the container is sized as if it had no content but its contain-intrinsic size, so that is
       its size before its items are laid out: they stretch to it, align in it and flex into it (both pinned browsers).
       Their percentages keep the basis they had. */
    if (l->has_max) {
      contained.value = glay_unit_min_of(contained.value, in.max_block);
    }
    contained.value = glay_unit_max_of(contained.value, in.min_block);
    in.content_block = &contained;
  }
  GLAY_Size whole = l->content_block;
  if (parts) {
    /* The lines are those of the whole box, whatever of its height is left. */
    whole.value = l->brk.whole[0];
    in.min_block = glay__block_limit(l, l->brk.whole[1]);
    in.max_block = glay__block_limit(l, l->brk.whole[2]);
    if (l->flex_item && !l->cell && (glay_step_space(step)->flex_block == GLAY_FLEX_BLOCK_LEAST || glay_step_space(step)->flex_block == GLAY_FLEX_BLOCK_REST) && l->child_percent_block.kind == GLAY_SIZE_DEFINITE) {
      whole = l->child_percent_block; /* the size it was flexed or stretched to, which is held to the limits already */
      in.min_block = glay_unit_zero();
      in.has_max = false;
    }
    if (in.content_block == &l->content_block) {
      in.content_block = &whole;
    }
  }
  *glay_step_state(step) = 20;
  if (data->grid) {
    GLAY_GridInput gin;
    const char * feature, * at_step;
    if ((r = glay__block_grid_input(data, step, l, false, &gin, error)) != GLAY_OK) {
      return r;
    }
    gin.content_block = in.content_block;
    gin.wrapped = &wrapped;
    if (parts) {
      gin.min_block = in.min_block;
      gin.has_max = in.has_max;
      gin.max_block = in.max_block;
    }
    if ((r = parts ? glay__grid_break(step, l, &gin, asked, error) : glay__grid_run(&l->grid, step, &gin, asked, error)) != GLAY_OK || *asked || l->brk.push) {
      return r;
    }
    grid = glay__block_grid(l);
    if (glay__grid_clamped(grid) && (r = glay__block_refusal_add(l->allocator, l, l->box, glay__diag_grid_clamped, "", error)) != GLAY_OK) {
      return r;
    }
    if ((feature = glay__grid_refused(grid, &at_step)) &&
        (r = glay__block_refusal_add(l->allocator, l, l->box, feature, at_step, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (parts) {
    if ((r = glay__flex_break(step, l, &in, asked, error)) != GLAY_OK || *asked || l->brk.push) {
      return r;
    }
  }
  else if ((r = glay__flex_run(&l->flex, step, &in, asked, error)) != GLAY_OK || *asked) {
    return r;
  }
  flex = data->grid ? NULL : parts ? glay__flex_break_flex(l) : l->flex;
  content_inline_start = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  content_start = glay__block_content_block_start(l);
  if (data->grid) {
    count = parts ? glay__flex_break_count(l) : glay__grid_count(grid);
    first_item = parts ? glay__grid_break_baseline_item(l, false, &first_last) : glay__grid_baseline_item(grid, false, &first_last);
    last_item = parts ? glay__grid_break_baseline_item(l, true, &last_last) : glay__grid_baseline_item(grid, true, &last_last);
    glay__grid_reversed(grid, &l->from_end[0], &l->from_end[1]);
  }
  else {
    count = parts ? glay__flex_break_count(l) : glay__flex_count(flex);
    glay__flex_reversed(flex, &l->from_end[0], &l->from_end[1]);
    /* CSS Flexbox 1, 8.5: the items the container's baselines are taken from, and which of theirs. */
    first_item = parts ? glay__flex_break_baseline_item(l, false, &first_last) : glay__flex_baseline_item(flex, false, &first_last);
    last_item = parts ? glay__flex_break_baseline_item(l, true, &last_last) : glay__flex_baseline_item(flex, true, &last_last);
  }
  if ((r = glay__block_excl_slot(l, true, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_FlexPlaced it;
    const GLAY_Fragment * f;
    GLAY_LogicalOffset at, moved;
    GLAY_LogicalSize fs;
    size_t index, item = i;
    if (data->grid && parts) {
      item = glay__grid_break_item(l, i, &it);
    }
    else if (data->grid) {
      glay__grid_item(grid, i, &it);
    }
    else if (parts) {
      item = glay__flex_break_item(l, i, &it);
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
    if ((r = glay__block_refusals_take(l->allocator, l, it.result, error)) != GLAY_OK) {
      return r;
    }
    end = glay_unit_max_of(end,
        glay_unit_add(glay_unit_add(it.block_offset, fs.block_size, &l->clamped), it.margin[3], &l->clamped));
    {
      GLAY_Baselines cb = it.baselines;
      GLAY_BaselineSource cs = glay__fragment_baseline_source(f);
      if (item == first_item) {
        bool has = first_last ? cb.has_last : cb.has_first;
        l->baselines.has_first = true;
        l->baselines.first = glay_unit_add(at.block_offset, has ? (first_last ? cb.last : cb.first) : glay__synthesized_item_baseline(&l->flow, fs.block_size, &l->clamped), &l->clamped);
        /* (a synthesized baseline is of no text, whatever the item holds along its other axis) */
        l->baseline_source.first = !has ? NULL : first_last ? cs.last : cs.first;
      }
      if (item == last_item) {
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
      glay__block_inflow_reach(l, reach[0], reach[1]);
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
      /* A grid item's containing block is its grid area (CSS Grid 2, 9), which a relative offset is a percentage of; a sticky
         item is held in the grid's content box all the same, as in both pinned browsers. */
      glay__grid_item_area(grid, item, &area);
      basis.inline_size = area.size.inline_size;
      basis.block_size.value = area.size.block_size;
      basis.block_size.kind = GLAY_SIZE_DEFINITE;
    }
    const GLAY_Unit placed = moved.block_offset;
    if (!glay_box_anonymous(it.box)) {
      if ((r = glay__relative_offset(data->props, glay__block_style_of(it.box), &basis, &moved, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), moved, error)) != GLAY_OK) {
      return r;
    }
    index = glay__fragment_builder_child_count(l->builder) - 1;
    glay__fragment_builder_set_child_shift(l->builder, index, glay_unit_sub(moved.block_offset, placed, &l->clamped));
    if (parts && it.again) {
      glay__fragment_builder_set_child_again(l->builder, index);
    }
    if ((r = glay__block_record_used(l, index, false, false, error)) != GLAY_OK ||
        (!glay_box_anonymous(it.box) &&
            (r = glay__mark_sticky(data->props, l->allocator, glay__block_style_of(it.box), &l->flow, basis.inline_size, false,
                 l->builder, index, NULL, &l->clamped, error)) != GLAY_OK) ||
        (r = glay__block_oof_from_child(l, it.result, error)) != GLAY_OK || (r = glay__block_excl_note(l, it.box, NULL, it.result, error)) != GLAY_OK ||
        (r = glay__block_excl_slot(l, true, error)) != GLAY_OK) {
      return r;
    }
    const GLAY_LogicalRect border = {at, fs};
    if ((r = glay__block_item_at(l, it.box, it.result, &border, error)) != GLAY_OK) {
      return r;
    }
  }
  l->child = NULL;
  if ((r = glay__block_items_end(step, l, error)) != GLAY_OK || l->excl.items_again) {
    return r;
  }
  /* A line is as tall as its baseline groups and the struts of its collapsed items (9.4, steps 8 and 10), which the items
     placed in it need not reach. */
  /* A grid's content is its rows, whatever its items reach. */
  end = parts ? l->pos : data->grid ? glay__grid_block_extent(grid) : glay_unit_max_of(end, glay__flex_cross_extent(flex));
  if (!parts && !data->grid && (l->content_calc[0].calc || l->content_calc[1].calc || l->content_calc[2].calc)) {
    /* The items are already where the calculated size puts them, and it is calculated from the size before that. */
    glay__flex_automatic(flex, &end);
  }
  l->pos = end;
  if (data->grid) {
    GLAY_FragmentTracks * tracks;
    if ((r = glay__grid_used_tracks(l->allocator, grid, &tracks, error)) != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_tracks(l->builder, tracks);
    glay__fragment_builder_set_asks(l->builder, glay__subgrid_asks_ref(glay__grid_asks(grid)));
    if (parts) {
      GLAY_SubgridRows * rows;
      if ((r = glay__rows_shared_here(l, &rows, error)) != GLAY_OK) {
        return r;
      }
      glay__fragment_builder_set_rows(l->builder, rows);
    }
    /* CSS Grid 2, #overflow: the grid, whatever its items reach, is in the scrollable overflow. */
    glay__block_inflow_reach(l, glay_unit_add(content_inline_start, glay__grid_end(grid, 0), &l->clamped),
        glay_unit_add(content_start, parts ? end : glay__grid_end(grid, 1), &l->clamped));
  }
  l->has_inflow = l->has_inflow || count != 0;
  l->placed = count != 0;
  l->leading = false;
  GLAY_LanesDirection lanes;
  const bool in_lanes = data->grid && glay__grid_lanes_box(l->box, data->props) != 0;
  if (in_lanes) {
    lanes = glay__grid_lanes_direction(data->props, glay__block_style_of(l->box));
  }
  if ((r = flex_note_oofs(l, &in, data->grid, in_lanes ? &lanes : NULL, content_inline_start, content_start, end, error)) != GLAY_OK) {
    return r;
  }
  if (glay__gaps_wanted(data->props, glay__block_style_of(l->box))) {
    GLAY_FragmentGaps * gaps;
    const uint64_t limit = glay_step_limits(step)->max_grid_cells;
    r = data->grid && parts ? glay__grid_break_gaps(l, content_inline_start, content_start, limit, &gaps, error)
        : data->grid        ? glay__grid_gaps(grid, l->allocator, content_inline_start, content_start, NULL, limit, &gaps, error)
        : parts    ? glay__flex_break_gaps(l, content_inline_start, content_start, &gaps, error)
                   : glay__flex_gaps(flex, l->allocator, content_inline_start, content_start, &gaps, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay__fragment_builder_set_gaps(l->builder, gaps);
  }
  glay__flex_free(l->allocator, l->flex);
  l->flex = NULL;
  /* The grid stays until the box is done: absolutely positioned boxes name its lines (glay__block_oof_start()). */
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
    return glay__block_measure_step(data, step, error);
  }
  if (l && l->finishing) {
    /* An out-of-flow box the box contains answered: finish() reads it. */
  }
  else if (*state == BLOCK_MATH_CONTAINED) {
    /* The same of a part of a stack: glay__math_lay_out() reads it, below. */
  }
  else if (*state == 20) {
    /* A flex item answered: the flex algorithm reads it, below. */
  }
  else if (*state == GLAY_MULTICOL_ASKED) {
    /* A column answered: glay__multicol_content() reads it, below. */
  }
  else if (*state == 0) {
    l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory starting a block box", NULL);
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
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A list marker answered a measure with no sizes", NULL);
    }
    glay__block_absorb(l, glay_measure_result_deps(res));
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->child_available_block,
        glay_measure_result_max_content(res), glay_step_space(step)->environment, &l->scrollport, &l->child_space);
    *state = 9;
    glay_step_layout(step, l->marker, &l->child_space);
    return GLAY_OK;
  }
  else if (*state == 9) {
    /* The outside marker laid out: held until the list item's first baseline is known; then its content. */
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A list marker answered with no layout", NULL);
    }
    glay__block_absorb(l, glay_layout_result_deps(res));
    if ((r = glay__block_refusals_take(a, l, res, error)) != GLAY_OK) {
      return r;
    }
    l->marker_res = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
    if ((r = glay__block_content_start(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 4) {
    /* An atomic inline's min-content and max-content sizes, which its shrink-to-fit width reads. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    glay__block_take_sizes(l, res);
  }
  else if (*state == 5) {
    if ((r = glay__block_atom_laid_out(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 2 || *state == BLOCK_FLOAT_MEASURED) {
    /* The child's min-content and max-content sizes, which its inline size reads: now it can be asked for. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box's child answered a measure with no sizes", NULL);
    }
    glay__block_take_sizes(l, res);
    if (*state == BLOCK_FLOAT_MEASURED) {
      return glay__block_float_ask(data, step, l, l->child, error);
    }
    if ((r = glay__block_ask_child(data->props, step, l, error)) != GLAY_OK || !l->floats.stopped) {
      return r;
    }
  }
  else if (*state == BLOCK_FLOAT_LAID_OUT) {
    if ((r = glay__block_float_laid_out(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    const bool whole = l->clamp_found; /* the child follows the clamp point, and was not in the fragmentainer */
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box's child answered with no layout", NULL);
    }
    if (l->on_legend) {
      if ((r = legend_place(data, step, l, res, error)) != GLAY_OK) {
        return r;
      }
    }
    else if ((r = glay__block_place(step, l, res, error)) != GLAY_OK) {
      return r;
    }
    else if (!l->floats.again && !l->floats.stopped && !l->rhythm.again) {
    bool moved = false;
    l->child_sized = false;
    if (l->brk.on && !whole && ((r = glay__block_break_next(l, res, &moved, error)) != GLAY_OK || (!moved && (r = glay__block_break_counted(l, &moved, error)) != GLAY_OK))) {
      return r;
    }
    if (l->column_flow) {
      l->child = NULL; /* (it spans the columns: what comes after it is multicol.c's) */
    }
    else if (data->wrapper && !moved) {
      glay__table_wrap_next(step, l, false);
    }
    else if (!moved && (r = glay__block_in_flow_noting(l, glay_box_next_sibling(l->child), &l->child, error)) != GLAY_OK) {
      return r;
    }
    if (glay__block_in_flow(l->child)) {
      /* Between two in-flow block-level siblings: a clamp opportunity, before the floats between them. */
      clamp_opportunity(l, glay__fragment_builder_child_count(l->builder));
    }
    }
  }
  for (;;) {
    GLAY_LayoutResult * out = NULL;
    bool again = false;
    if (l->brk.on && l->child && !l->on_legend && !l->floats.stopped && !l->finishing &&
        (r = glay__block_break_forced(step, l, error)) != GLAY_OK) {
      return r;
    }
    if (l->floats.stopped || l->brk.push || l->brk.again) {
      goto stopped;
    }
    if (l->finishing) {
      /* Its content is placed: only the out-of-flow boxes remain. */
    }
    else if (l->on_legend) {
      return glay__block_ask_child(data->props, step, l, error);
    }
    else if (data->flex) {
      bool asked = false;
      if ((r = flex_content(data, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      if (l->brk.push) {
        goto stopped;
      }
    }
    else if (l->column_flow && !l->child) {
      bool asked = false;
      if ((r = glay__multicol_content(step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      if (l->columns_again) {
        goto stopped;
      }
      if (l->child) {
        continue;
      }
      if (l->brk.push) {
        goto stopped;
      }
    }
    else if (l->math) {
      if (glay__math_next(step, l)) {
        return glay__math_ask(data, step, l, error);
      }
      if ((r = glay__math_lay_out(data, step, l, &waiting, error)) != GLAY_OK || waiting) {
        return r;
      }
    }
    else if (l->ifc && l->child && glay__block_break_float_kept(l)) {
      return glay__block_float_ask(data, step, l, l->child, error);
    }
    else if (l->ifc) {
      if (l->columns_found) {
        glay__block_atom_column_next(data, l, false);
      }
      if (l->atom < l->atom_count) {
        return glay__block_atom_ask(data, step, l, error);
      }
      if (l->floats.at < l->floats.count) {
        return glay__block_float_ask(data, step, l, l->floats.text[l->floats.at].box, error);
      }
      if (glay__block_text_float_wanted(l)) {
        return glay__block_float_ask(data, step, l, l->floats.text[l->floats.asking - 1].box, error);
      }
      if (l->reads_columns && !l->columns_found) {
        if ((r = glay__block_columns_find(data, step, l, l->content_inline, 0, error)) != GLAY_OK) {
          return r;
        }
        continue;
      }
      if ((r = glay__block_lay_inline(data, step, l, error)) != GLAY_OK) {
        return r;
      }
      if (l->floats.text_again) {
        goto stopped;
      }
    }
    else if (l->child && glay__box_floats(l->child)) {
      return glay__block_float_ask(data, step, l, l->child, error);
    }
    else if (l->child) {
      if ((r = glay__block_ask_child(data->props, step, l, error)) != GLAY_OK || !l->floats.stopped) {
        return r;
      }
    }
    if (!l->floats.stopped && data->math && !l->math && !l->math_drawn && !l->finishing && (r = glay__math_token_fit(data, l, error)) != GLAY_OK) {
      return r;
    }
    if (!data->flex && !l->finishing && !l->floats.stopped && (r = glay__block_items_end(step, l, error)) != GLAY_OK) {
      return r;
    }
    if (l->counting || l->narrowing || l->excl.items_again) {
      r = GLAY_OK; /* and again, with the grid, or in its width */
    }
    else if (!l->floats.stopped) {
      bool boxes = false;
      r = finish(data, step, l, &out, &again, &boxes, error);
      if (r == GLAY_OK && boxes) {
        return GLAY_OK;
      }
    }
stopped:
    if (l->floats.stopped || l->brk.push) {
      r = finish_stopped(data, step, l, &out, error);
    }
    if (r == GLAY_OK && !l->floats.stopped && !l->floats.text_again && !l->brk.push && !again && !l->brk.again && !l->clamp_again && !l->floats.trim_again && !l->step_again && !l->wrap.again && !l->excl.again && !l->excl.items_again && !l->columns_again && l->group_own &&
        !l->group_found && l->has_line_room && glay_unit_cmp(l->line_room, glay_unit_zero()) > 0) {
      /* `text-group-align`: its line boxes all have that much room left, and it is laid out again with it. Line breaking
         does not change, so the pass finds the same scrollbars and clamp point. */
      glay_layout_result_unref(out);
      out = NULL;
      l->group_again = true;
    }
    const bool parted = l->brk.again && !l->floats.stopped && !l->brk.push;
    if (r == GLAY_OK && (again || parted || l->floats.text_again || l->clamp_again || l->group_again || l->floats.trim_again || l->step_again || l->wrap.again || l->excl.again || l->excl.items_again || l->columns_again || l->counting || l->narrowing)) {
      /* An `auto` scrollbar shows: the box is laid out again from the start, around its gutter, and a search for its
         automatic clamp point starts again in it. Or the search lays it out again for its next pass, or the box's group
         alignment does, with its space; or the last line before a break, which is trimmed once the break is known. */
      BlockParted cut;
      memset(&cut, 0, sizeof cut);
      if (parted) {
        glay_layout_result_unref(out);
        cut = l->brk.parted;
        l->brk.parted.point = NULL; /* (it is the next pass's) */
      }
      else if (l->floats.text_again && !again) {
        /* The break this pass was told to stop at is the next one's too: a pass without it would ask for the floats as the
           pass before this one did, and so on without end. */
        cut = l->brk.parted;
        l->brk.parted.point = NULL;
      }
      const size_t rounds = l->floats.rounds;
      BlockFloats kept;
      memset(&kept, 0, sizeof kept);
      if (l->floats.text_again) {
        kept = l->floats;
        l->floats.text = NULL;
        l->floats.held = NULL;
      }
      bool inline_bar = l->inline_bar, block_bar = l->block_bar;
      const bool bars_known = l->bars_known;
      bool group_found = l->group_found || l->group_again;
      GLAY_Unit group_space = l->group_again ? l->line_room : l->group.space;
      ClampSearch search = l->search;
      const GLAY_Unit captions = l->captions;
      const bool counted = l->counting, narrowed = l->narrowing || l->narrowed;
      const GLAY_Unit narrow = l->narrow, step_content = l->step_content;
      const bool stepped = l->step_again || (l->stepped && !again && !l->excl.again);
      const bool held = l->wrap.again || (l->wrap.held && !again && !l->excl.again);
      const GLAY_TableStep table_step = l->table_step;
      const BlockExclusions excl = glay__block_excl_next(l, again);
      const GLAY_Unit hold = l->wrap.hold;
      const GLAY_Box * trim_from = l->floats.trim_again ? l->floats.tail : l->floats.trim_from;
      if (l->excl.again) {
        group_found = false;
        group_space = glay_unit_zero();
        trim_from = NULL;
      }
      if (again || l->group_again || l->excl.again) {
        memset(&search, 0, sizeof search);
      }
      GLAY_PlacedBoxes * const placed = glay__placed_ref(l->columns_placed);
      glay__block_free(a, l);
      if (!(l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
        glay__placed_unref(placed);
        BlockExclusions lost = excl;
        glay__block_excl_free(a, &lost);
        *local = NULL;
        glay_break_point_unref(cut.point);
        glay__block_text_floats_drop(a, kept.text, kept.held, kept.count);
        return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a block box out again", NULL);
      }
      l->allocator = a;
      l->brk.parted = cut;
      l->columns_placed = placed;
      l->floats.text = kept.text;
      l->floats.held = kept.held;
      l->floats.count = kept.count;
      l->floats.rounds = kept.text ? kept.rounds + 1 : (parted ? rounds : 0);
      l->inline_bar = inline_bar;
      l->block_bar = block_bar;
      l->bars_known = bars_known;
      l->search = search;
      l->floats.trim_from = trim_from;
      l->group_found = group_found;
      l->group.space = group_space;
      l->captions = captions;
      l->counted = counted;
      l->narrowed = narrowed;
      l->narrow = narrow;
      l->stepped = stepped;
      l->step_content = step_content;
      if (stepped) {
        l->table_step = table_step;
      }
      l->wrap.held = held;
      l->wrap.hold = hold;
      l->excl = excl;
      *local = l;
      if ((r = start(data, step, l, &waiting, error)) != GLAY_OK || waiting) {
        return r;
      }
      continue;
    }
    glay__block_free(a, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
    return GLAY_OK;
  }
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
