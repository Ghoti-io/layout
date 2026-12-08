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

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/length.h>

#include "../core/box_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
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
static GLAY_Result block_axis(const GLAY_SizeValue * sv, const GLAY_Unit * basis, const GLAY_Unit * available, GLAY_Unit margins,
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
      if ((r = glay_length_resolve(sv->value, basis, &outer, &kind, clamped, error)) != GLAY_OK) {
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
    return GLAY_OK;
  }
  if (sv->kind != GLAY_SV_LENGTH) {
    return GLAY_OK;
  }
  r = glay_length_resolve(sv->value, basis, out, &kind, clamped, error);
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
  return GLAY_OK;
}

/* Whether `overflow` makes the box clip its content in either axis (anything but `visible`). */
static bool overflow_clips(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return !glay__is_keyword(gmark_css_computed_root(style, props->overflow_x), "visible") ||
         !glay__is_keyword(gmark_css_computed_root(style, props->overflow_y), "visible");
}

/* Whether a sizing value is a length-percentage with a percentage in it. */
static bool needs_basis(const GLAY_SizeValue * sv) {
  GLAY_Unit out;
  GLAY_LengthKind kind;
  bool clamped = false;
  if (sv->kind != GLAY_SV_LENGTH) {
    return false;
  }
  return glay_length_resolve(sv->value, NULL, &out, &kind, &clamped, NULL) == GLAY_OK && kind == GLAY_LENGTH_NEEDS_BASIS;
}

static bool is_zero(GLAY_Unit u) {
  return glay_unit_cmp(u, glay_unit_zero()) == 0;
}

static GLAY_MarginStrut strut_join(GLAY_MarginStrut a, const GLAY_MarginStrut * b) {
  glay_margin_strut_append(&a, b->positive);
  glay_margin_strut_append(&a, b->negative);
  return a;
}

typedef struct BlockLocal {
  const GLAY_Allocator * allocator; /* what the local was made with, for glay__block_release() */
  GLAY_FragmentBuilder * builder;
  GLAY_ConstraintSpace child_space; /* alive until the child's answer comes back */
  const GLAY_Box * child;
  bool child_sized;        /* the child has been measured: `child_sizes` are its min-content and max-content sizes */
  GLAY_Intrinsic child_sizes;
  GLAY_Intrinsic acc;      /* measuring: the largest min-content and max-content contributions so far */
  bool reads_environment;  /* an orthogonal child's available space fell back on the initial containing block, here or
                              in a descendant whose space this box passed its environment to */
  bool child_orthogonal;   /* the child's inline axis is this box's block axis (CSS Writing Modes 4, 7.3) */
  GLAY_Margin child_ms, child_me; /* an orthogonal child's inline margins, solved once its extent is known */
  GLAY_Unit child_inline_offset;
  GLAY_Unit child_margin_start; /* the child's block-start and block-end margins, in this box's flow */
  GLAY_Unit child_margin_end;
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
  bool height_zero;        /* `height` is a length that is zero */
  bool ratio_block;        /* the block size is ratio-dependent (CSS Sizing 4, 5.2), `content_block` its definite size */
  bool ratio_floor;        /* its automatic minimum is its content's block size, capped by its max (CSS Sizing 4, 5.3) */
  GLAY_Unit min_block, max_block;
  bool has_max;
  bool independent;
  bool top_adjoins;    /* the block-start margin can collapse with the content's */
  bool leading;        /* nothing that stops the collapsing has been placed, and the top adjoins */
  bool placed;         /* a child that does not collapse through has been placed */
  GLAY_MarginStrut strut;   /* the margins adjoining the next child */
  GLAY_MarginStrut leading_strut;
  GLAY_Unit pos;       /* the content block offset after the last placed child's border box */
  GLAY_Baselines baselines; /* the first and last baselines found so far, as block offsets in this box */
  /* An inline formatting context's atomic inlines (CSS 2 §9.2.2), in paragraph order, each laid out (its result held)
     or measured before the paragraph is; `atom` is the one being asked for. */
  GLAY_InlineAtom * atoms;
  GLAY_LayoutResult ** held;
  size_t atom_count, atom;
  bool ifc; /* the box lays out an inline formatting context */
  /* A list item's outside ::marker (CSS Lists 3, 3.5): laid out before its content, held, and placed beside the
     principal box once the first line box's baseline is known. */
  const GLAY_Box * marker;
  GLAY_LayoutResult * marker_res;
  bool clamped;
} BlockLocal;

static void block_free(const GLAY_Allocator * a, BlockLocal * l) {
  if (l) {
    glay_fragment_builder_discard(l->builder);
    for (size_t i = 0; l->held && i < l->atom_count; i++) {
      glay_layout_result_unref(l->held[i]);
    }
    a->free_fn(a->ctx, l->held);
    a->free_fn(a->ctx, l->atoms);
    glay_layout_result_unref(l->marker_res);
    a->free_fn(a->ctx, l);
  }
}

void glay__block_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    block_free(((BlockLocal *)local)->allocator, (BlockLocal *)local);
  }
}

/* The first box from `b` on that this mode lays out in flow: a list item's outside ::marker is not in flow (CSS Lists 3,
   3.5), and is laid out and placed by the list item itself (marker_ask(), place_marker()). An inside one is an inline
   box, never a block container's child here. */
static const GLAY_Box * in_flow(const GLAY_Box * b) {
  while (b && glay__pseudo_marker(glay_box_pseudo(b))) {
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
}

/* The space an orthogonal child's automatic inline size fits into (CSS Writing Modes 4, 7.3.1 and 7.3.2): the smallest of
   this box's content block size if that is definite, else its max-height floored by its min-height if that is fixed, and
   the initial containing block's size in that axis. A scroll container's scrollport, the third candidate, is step 3.6's,
   which box generation refuses until then. */
static GLAY_Result orthogonal_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  bool have = false;
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    *out = l->content_block.value;
    have = true;
  }
  else if (l->has_max) {
    *out = glay_unit_max_of(l->max_block, l->min_block);
    have = true;
  }
  if (env) {
    GLAY_Unit icb = gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? env->viewport_width : env->viewport_height;
    *out = have ? glay_unit_min_of(*out, icb) : icb;
    l->reads_environment = true;
    have = true;
  }
  if (!have) {
    return fail(error, GLAY_ERR_INVALID, "An orthogonal flow's automatic inline size needs the environment's viewport",
        "environment");
  }
  return GLAY_OK;
}

/* Ask for the child to be measured, in this box's flow, against `cb_inline` (its containing block's inline size, as this
   box knows it). */
static void ask_measure(GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * cb_inline) {
  glay__measure_space(&l->flow, cb_inline, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment,
      &l->child_space);
  *glay_step_state(step) = 2;
  glay_step_measure(step, l->child, &l->child_space);
}

/* The border-box inline size, in its own flow, of an orthogonal child: `*asked` when it had to be measured first. */
static GLAY_Result orthogonal_child_size(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l,
    const GMARK_CSS_Computed_Style * cs, const GLAY_Size * cb_inline, GLAY_Unit * own_inline, bool * asked, GLAY_Error * error) {
  GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
  GLAY_Unit available;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  if ((r = orthogonal_available(l, glay_step_space(step), &available, error)) != GLAY_OK ||
      (r = glay__fit_inline_size(props, cs, &cf, cb_inline, &l->content_block, cb_inline, cb_inline, available,
           l->child_sized ? &l->child_sizes : NULL, own_inline, &needs, &l->clamped, error)) != GLAY_OK) {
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
  GLAY_Result r;
  if ((r = glay__replaced_size(props, l->child, &sp, &used, &l->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__solve_inline_margins(l->content_inline, used.inline_size, is, ie, &ms, &me, &l->clamped);
  html_align(l, l->child, is, ie, used.inline_size, &ms, &l->clamped);
  l->child_orthogonal = false;
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
      &l->clamped);
  glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, used.inline_size,
      glay_step_space(step)->environment, &l->child_space);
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
  bool needs = false;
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
    l->child_inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, l->content_inline,
        glay_step_space(step)->environment, &l->child_space);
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
      bool asked;
      if ((r = orthogonal_child_size(props, step, l, cs, &cb_inline, &own_inline, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &l->child_ms, &l->child_me, &bs, &be, &l->clamped,
               error)) != GLAY_OK) {
        return r;
      }
      l->child_margin_start = bs.value;
      l->child_margin_end = be.value;
      glay__child_space(&l->flow, l->content_inline, &l->child_percent_block, &l->content_block, own_inline,
          glay_step_space(step)->environment, &l->child_space);
      /* The space is in this box's flow: the child's own inline size is its block-axis size here. */
      l->child_space.fixed_block = l->child_space.fixed_inline;
      l->child_space.fixed_inline.kind = GLAY_SIZE_INDEFINITE;
      l->child_space.fixed_inline.value = glay_unit_zero();
      glay_step_layout(step, l->child, &l->child_space);
      return GLAY_OK;
    }
  }
  if ((r = glay__block_inline_size(props, cs, &l->flow, l->content_inline, &l->child_percent_block, &l->content_block,
           l->child_sized ? &l->child_sizes : NULL, &used, &needs,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    /* An intrinsic size keyword: the child's min-content and max-content sizes first (CSS Sizing 3, intrinsic sizes). */
    ask_measure(step, l, &cb_inline);
    return GLAY_OK;
  }
  if ((r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  /* §10.6.3: an `auto` block-axis margin of a block-level box in normal flow is zero. */
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
  html_align(l, l->child, is, ie, used.border_box, &used.margin_start, &l->clamped);
  l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped),
      used.margin_start, &l->clamped);
  {
    /* The body element fills this box's content box (§3.7); every other child is offered the content box as it is. */
    const GLAY_Mode * m = glay_box_mode(l->child);
    bool body = m && m->step == glay__block_step && ((const GLAY_BlockModeData *)m->ctx)->fill == GLAY_FILL_BODY;
    glay__child_space(&l->flow, l->content_inline, &l->child_percent_block,
        body ? &l->child_available_block : &l->content_block, used.border_box, glay_step_space(step)->environment,
        &l->child_space);
  }
  glay_step_layout(step, l->child, &l->child_space);
  return GLAY_OK;
}

/* ---- atomic inlines (CSS 2 §9.2.2, §10.3.9) ---- */

/* Find the atomic inlines of the box's inline formatting context, in the order its paragraph holds them. */
static GLAY_Result atoms_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_Box * box = glay_step_box(step);
  size_t n = 0;
  for (const GLAY_Box * k = glay__inline_next_atom(data->inl, box, NULL); k; k = glay__inline_next_atom(data->inl, box, k)) {
    n++;
  }
  l->atom_count = 0;
  l->atom = 0;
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
  }
  return GLAY_OK;
}

/* Ask for the current atomic inline's layout, or first its measure when its inline size reads its intrinsic sizes. Its
   automatic inline size is shrink-to-fit (CSS 2 §10.3.9), into this box's content box; percentages are of that (CSS 2
   §10.3.9, §10.5: its containing block is this box's content box). An orthogonal one (CSS Writing Modes 4, 7.3) is
   sized in its own writing mode against this box's block size, as an orthogonal block child is. */
static GLAY_Result atom_ask(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = style_of(k);
  GLAY_Size cb_inline;
  GLAY_Unit bb;
  bool needs = false, orthogonal;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  cf = gmark_css_computed_flow(cs);
  orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
  l->child = k; /* what a measure asks for */
  cb_inline.kind = GLAY_SIZE_DEFINITE;
  cb_inline.value = l->content_inline;
  if (glay__box_replaced(k)) {
    /* An inline replaced element (CSS 2 §10.3.2, §10.6.2): sized in this box's axes whatever its own writing mode. */
    GLAY_ReplacedSpace sp = replaced_space(l);
    GLAY_LogicalSize used;
    if ((r = glay__replaced_size(props, k, &sp, &used, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    bb = used.inline_size;
    orthogonal = false;
  }
  else if (orthogonal) {
    bool asked = false;
    if ((r = orthogonal_child_size(props, step, l, cs, &cb_inline, &bb, &asked, error)) != GLAY_OK) {
      return r;
    }
    needs = asked;
  }
  else if ((r = glay__fit_inline_size(props, cs, &l->flow, &cb_inline, &cb_inline, &l->child_percent_block, &l->content_block,
                l->content_inline,
                l->child_sized ? &l->child_sizes : NULL, &bb, &needs, &l->clamped, error)) != GLAY_OK) {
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
      glay_step_space(step)->environment, &l->child_space);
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
static GLAY_Result atom_laid_out(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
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
  else if ((r = glay__read_margins(props, style_of(at->box), &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped,
                error)) != GLAY_OK) {
    return r;
  }
  absorb(l, glay_layout_result_deps(res));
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
  glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment,
      &l->child_space);
  *glay_step_state(step) = 8;
  glay_step_measure(step, l->marker, &l->child_space);
}

/* Where the content of the box starts: its inline formatting context, or its first in-flow child. */
static GLAY_Result content_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
    /* An inline formatting context (CSS 2 §9.4.2): its atomic inlines laid out, then its lines, in one go. */
    l->ifc = true;
    l->child = NULL;
    return atoms_find(data, step, l, error);
  }
  l->child = in_flow(glay_box_first_child(glay_step_box(step)));
  return GLAY_OK;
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
    at.block_offset = glay_unit_sub(l->baselines.first, mb.has_first ? mb.first : glay_unit_zero(), &l->clamped);
  }
  else {
    at.block_offset = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
  }
  return glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(mf), at, error);
}

/* Lay the inline formatting context out, its atomic inlines laid out: its lines are its content. A line box stops margins
   collapsing as a child box does; a phantom one is not there (CSS 2 §9.4.2). */
static GLAY_Result lay_inline(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_InlineOut io;
  GLAY_LogicalOffset origin;
  GLAY_Result r;
  origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  origin.block_offset = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
  if ((r = glay__inline_layout(data->inl, glay_step_box(step), &l->flow, l->content_inline, origin, l->atoms, l->atom_count,
           l->builder, glay_step_allocator(step), &io, &l->clamped, error)) != GLAY_OK) {
    return r;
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
  l->child = NULL;
  return GLAY_OK;
}

/* Place the child whose answer this is (§8.3.1). */
static GLAY_Result place(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Unit content_start = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
  GLAY_MarginStrut before = l->strut;
  GLAY_LogicalOffset at;
  absorb(l, glay_layout_result_deps(res));
  glay_margin_strut_append(&before, l->child_margin_start);
  before = strut_join(before, &o->start_margin_strut);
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
    GLAY_Unit ms, me;
    glay__solve_inline_margins(l->content_inline, glay_fragment_size_in(f, &l->flow).inline_size, l->child_ms, l->child_me, &ms,
        &me, &l->clamped);
    (void)me;
    l->child_inline_offset = glay_unit_add(glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), ms,
        &l->clamped);
  }
  at.inline_offset = l->child_inline_offset;
  if (!l->child_orthogonal && glay_fragment_flow(f)->writing_mode == l->flow.writing_mode) {
    /* CSS Align 3, 9.1: a block container's first baseline is its first in-flow child's that has one, its last the
       last such child's. An orthogonal child has none in this axis, and one whose block axis runs the other way
       (vertical-lr in vertical-rl) gives none here either. */
    GLAY_Baselines cb = glay_fragment_baselines(f);
    if (cb.has_first && !l->baselines.has_first) {
      l->baselines.has_first = true;
      l->baselines.first = glay_unit_add(at.block_offset, cb.first, &l->clamped);
    }
    if (cb.has_last) {
      l->baselines.has_last = true;
      l->baselines.last = glay_unit_add(at.block_offset, cb.last, &l->clamped);
    }
  }
  if (o->collapsed_through) {
    /* The child's own margins collapse together, and with everything adjoining them: it is placed as if it
       had a bottom border, and the strut carries on past it (§8.3.1). */
    l->strut = before;
    glay_margin_strut_append(&l->strut, l->child_margin_end);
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
  return glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), at, error);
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
  bool definite, bb;
  const GLAY_Unit * basis;
  const GLAY_Unit * available = NULL;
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
  /* Padding percentages are of the containing block's inline size. It is indefinite only while the containing block is
     itself being measured, where an orthogonal child is laid out to find its contribution: the percentage is cyclic, and
     resolves against zero (CSS Sizing 3, 5.2.1). */
  pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : zero;
  if ((r = glay__read_padding_border(props, style, &l->flow, pbasis, &l->padding, &l->border, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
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
  if ((r = glay__read_size(style, glay__axis_property(props, &l->flow, false, 0), &size, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, &l->flow, false, 1), &min, error)) != GLAY_OK ||
      (r = glay__read_size(style, glay__axis_property(props, &l->flow, false, 2), &max, error)) != GLAY_OK) {
    return r;
  }
  if (data->anonymous) {
    size.kind = GLAY_SV_AUTO;
    min.kind = GLAY_SV_AUTO;
    max.kind = GLAY_SV_NONE;
  }
  if (glay__size_is_stretch(size.kind) || glay__size_is_stretch(min.kind) || glay__size_is_stretch(max.kind)) {
    /* Stretch-fit sizing in the block axis fits the margin box to the containing block's content box, which the parent
       offers as the available block size (an orthogonal box's block axis is its containing block's inline axis); its
       margins as specified, `auto` as zero, margin collapsing ignored (CSS Sizing 4, stretch()). */
    const GLAY_Size * avail = l->orthogonal ? &space->available_inline : &space->available_block;
    GLAY_Margin is, ie, bs, be;
    if ((r = glay__read_margins(props, style, &l->flow, pbasis, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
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
    if (data->quirks && !needs_basis(&size)) {
      basis = ablock->kind == GLAY_SIZE_DEFINITE ? &ablock->value : NULL;
      l->reads_available = true;
    }
  }
  /* §10.7: a min of a percentage of an indefinite size is 0, a max `none`. */
  l->min_block = glay_unit_zero();
  if ((r = block_axis(&min, basis, available, block_margins, bb, pb_block, &v, &definite, &l->min_block_content, &l->clamped,
           error)) != GLAY_OK) {
    return r;
  }
  if (definite) {
    l->min_block = v;
  }
  if ((r = block_axis(&max, basis, available, block_margins, bb, pb_block, &l->max_block, &l->has_max, &l->max_block_content,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((r = block_axis(&size, basis, available, block_margins, bb, pb_block, &v, &definite, NULL, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  l->ratio_block = false;
  l->ratio_floor = false;
  if (!definite && size.kind == GLAY_SV_AUTO && !data->anonymous && glay__box_html(box)->vertical_marquee &&
      gmark_css_flow_axis(&l->flow, false) == GMARK_CSS_AXIS_VERTICAL) {
    /* The HTML Standard's rendering, "The marquee element": one whose direction is up or down has a natural height of
       200px, which its automatic height is (its content scrolls inside it). */
    v = glay_unit_from_px_int(200, &l->clamped);
    definite = true;
  }
  if ((!definite || size.kind == GLAY_SV_CONTAIN) && !data->anonymous && !measuring && !glay__size_is_intrinsic(size.kind)) {
    /* CSS Sizing 4, 5.2: with a preferred aspect ratio and an automatic block size, the block axis is ratio-dependent: its
       size is the used inline size through the ratio (of the content box, or of the border box for a `<ratio>` alone
       under border-box sizing), and definite, since the inline size is. */
    GLAY_Ratio ratio;
    bool ratio_border = false;
    if (glay__aspect_ratio(props, style, &ratio, &ratio_border)) {
      GLAY_Unit inl = ratio_border ? l->inline_size : l->content_inline, through;
      bool fitted = definite; /* `contain` with a definite room: its stretch-fit size, in `v` */
      through = glay_unit_mul_div(inl, ratio.h, ratio.w, GLAY_ROUND_ZERO, &l->clamped);
      if (ratio_border) {
        through = glay_unit_sub(through, pb_block, &l->clamped);
      }
      through = glay_unit_max_of(through, glay_unit_zero());
      /* 7.1: `contain` is contain-fit sizing, the largest size with the ratio inside the containing block: the inline
         size is used, so the block size is what the ratio makes of it, held to the room in the block axis. */
      v = fitted ? glay_unit_min_of(v, through) : through;
      definite = true;
      l->ratio_block = size.kind != GLAY_SV_CONTAIN;
      /* 5.3: its automatic minimum size (a `min-height` of `auto`) is its content's size, capped by its max, unless it
         is a scroll container in the axis (which box generation refuses until 3.6 builds them, but for an atomic
         inline's `hidden` and `clip`, which clip and keep the ratio as a scroll container does). */
      l->ratio_floor = l->ratio_block && min.kind == GLAY_SV_AUTO && !overflow_clips(props, style);
    }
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
    bool computed_auto = size.kind == GLAY_SV_AUTO || size.kind == GLAY_SV_REFUSED;
    l->child_percent_block = l->content_block;
    l->child_available_block = l->content_block;
    if (l->content_block.kind != GLAY_SIZE_DEFINITE && data->quirks && computed_auto && !l->orthogonal) {
      /* Quirks Mode Standard §3.5: a percentage height's containing block skips an ancestor block container whose
         computed height is auto, up to the initial containing block; this box's own basis is where that walk has
         got to. Both pinned browsers resolve `height` so. */
      l->child_percent_block = space->percent_block;
    }
    /* The html and body elements are never orthogonal to their containing blocks: the root's writing mode is the
       body's (CSS Writing Modes 4, 8), and the initial containing block's is the root's. */
    l->fill = data->fill != GLAY_FILL_NONE && computed_auto && !l->orthogonal &&
        space->available_block.kind == GLAY_SIZE_DEFINITE;
    if (l->fill) {
      /* §3.6 and §3.7, step 1 and 2: the containing block's block size (the initial containing block's for the html
         element, the html element's content box's for the body element) less the sum of the box's used block
         margins. Step 3, the larger of that and the border box the box has otherwise, is finish()'s. */
      GLAY_Margin is, ie, bs, be;
      GLAY_Unit content;
      if ((r = glay__read_margins(props, style, &space->flow, pbasis, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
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
  l->top_adjoins = !l->independent && is_zero(l->border.block_start) && is_zero(l->padding.block_start);
  l->leading = l->top_adjoins;
  if (!measuring && (r = glay_fragment_builder_create(glay_step_allocator(step), box, &l->flow, &l->builder, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

static GLAY_Result finish(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  GLAY_Unit content, block_size;
  GLAY_LogicalSize size;
  GLAY_Fragment * frag = NULL;
  bool end_adjoins;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
  if (l->marker_res && (r = place_marker(data, step, l, error)) != GLAY_OK) {
    return r;
  }
  /* §8.3.1: "top and bottom margins of a box that does not establish a new block formatting context and
     that has zero computed 'min-height', zero or 'auto' computed 'height', and no in-flow children" adjoin;
     children whose own margins collapse through count as none. */
  end_adjoins = !l->independent && is_zero(l->border.block_end) && is_zero(l->padding.block_end);
  if (!l->placed && l->top_adjoins && end_adjoins && (l->height_auto || l->height_zero) && is_zero(l->min_block) && !l->fill) {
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
      GLAY_Unit tentative = glay_unit_max_of(l->pos, glay_unit_zero());
      GLAY_Unit clamped = l->has_max ? glay_unit_min_of(tentative, l->max_block) : tentative;
      clamped = glay_unit_max_of(clamped, l->min_block);
      if (glay_unit_cmp(clamped, tentative) == 0) {
        outputs.end_margin_strut = l->strut;
      }
      content = l->pos;
    }
    else {
      content = glay_unit_add(l->pos, glay_margin_strut_sum(&l->strut), &l->clamped);
    }
  }
  /* A content block size is never negative, whatever negative margins pulled it to. */
  content = glay_unit_max_of(content, glay_unit_zero());

  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    block_size = l->content_block.value;
    if (l->ratio_floor) {
      /* CSS Sizing 4, 5.3: never below its content, which its max caps. */
      GLAY_Unit floor = l->has_max ? glay_unit_min_of(content, l->max_block) : content;
      block_size = glay_unit_max_of(block_size, floor);
    }
  }
  else {
    block_size = content;
    if (l->has_max) {
      block_size = glay_unit_min_of(block_size, l->max_block);
    }
    block_size = glay_unit_max_of(block_size, l->min_block);
  }
  /* An intrinsic keyword in max-height or min-height is the content's block size, applied as any max and min are, the
     max first (§10.7). */
  if (l->max_block_content) {
    block_size = glay_unit_min_of(block_size, content);
  }
  if (l->min_block_content) {
    block_size = glay_unit_max_of(block_size, content);
  }
  block_size = glay_unit_add(block_size,
      glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
          glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped),
      &l->clamped);
  if (l->fill) {
    /* Quirks Mode Standard §3.6 and §3.7, step 3: "the bigger of size and the normal border box size the element
       would have according to the CSS specification", which is after its min-height and max-height. The computed
       height stays auto, so the last child's block-end margin still collapses through (§8.3.1). */
    block_size = glay_unit_max_of(block_size, l->fill_size);
  }
  size.inline_size = l->inline_size;
  size.block_size = block_size;
  if ((r = glay_fragment_builder_set_size(l->builder, size, error)) != GLAY_OK) {
    return r;
  }
  glay_fragment_builder_set_baselines(l->builder, l->baselines);
  glay_fragment_builder_set_clamped(l->builder, l->clamped);
  r = glay_fragment_builder_finish(l->builder, &frag, error);
  l->builder = NULL;
  if (r != GLAY_OK) {
    return r;
  }
  /* What this answer read: its used inline size, the two percentage bases, and the flow (design.md §4). */
  glay_deps_init(&deps);
  glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_FIXED_BLOCK : GLAY_FIELD_FIXED_INLINE,
      l->orthogonal ? space->fixed_block.value : space->fixed_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (l->fill || l->reads_available) {
    glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK,
        l->orthogonal ? space->available_inline.value : space->available_block.value);
  }
  if (l->reads_environment) {
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  r = glay_layout_result_create(glay_step_allocator(step), frag, &outputs, &deps, space, out, error);
  glay_fragment_unref(frag);
  return r;
}

/* ---- the measure (design.md §12, step 3.5) ---- */

/* Take a child's contributions into the box's. */
static void contribute(BlockLocal * l, GLAY_Intrinsic c) {
  l->acc.min_content = glay_unit_max_of(l->acc.min_content, c.min_content);
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, c.max_content);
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
    contribute(l, l->child_sizes);
    return GLAY_OK;
  }
  if (glay__box_replaced(l->child)) {
    if ((r = glay__replaced_contribution(props, l->child, &l->flow, &l->child_percent_block, &c, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    contribute(l, c);
    return GLAY_OK;
  }
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    if (gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true)) {
      /* CSS Writing Modes 4, 7.3 (orthogonal-shrink-to-fit): an orthogonal child is laid out first, its inline size
         found against this box's block size, and its block size, which lies in this box's inline axis, is both its
         contributions. */
      GLAY_Unit own_inline;
      if ((r = orthogonal_child_size(props, step, l, cs, &indefinite, &own_inline, asked, error)) != GLAY_OK || *asked) {
        return r;
      }
      glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment,
          &l->child_space);
      l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
      l->child_space.fixed_block.value = own_inline;
      *glay_step_state(step) = 3;
      glay_step_layout(step, l->child, &l->child_space);
      *asked = true;
      return GLAY_OK;
    }
  }
  if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, l->child_sized ? &l->child_sizes : NULL, &c, &needs,
           &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l, &indefinite);
    *asked = true;
    return GLAY_OK;
  }
  contribute(l, c);
  return GLAY_OK;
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
  contribute(l, c);
  return GLAY_OK;
}

/* Find the current atomic inline's contributions (CSS Sizing 3, 5.1), asking for what they need, as measure_child() does
   for a block-level child: `*asked` when a request was made. */
static GLAY_Result atom_measure(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = style_of(k);
  GLAY_Size indefinite;
  bool needs = false;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  *asked = false;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  cf = gmark_css_computed_flow(cs);
  l->child = k;
  if (glay__box_replaced(k)) {
    if ((r = glay__replaced_contribution(props, k, &l->flow, &l->child_percent_block, &l->atoms[l->atom].contribution,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->atom++;
    return GLAY_OK;
  }
  if (gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true)) {
    /* Laid out first, as an orthogonal block child is (CSS Writing Modes 4, 7.3): its extent here is its contribution. */
    GLAY_Unit own_inline;
    if ((r = orthogonal_child_size(props, step, l, cs, &indefinite, &own_inline, asked, error)) != GLAY_OK) {
      return r;
    }
    if (*asked) {
      *glay_step_state(step) = 6;
      return GLAY_OK;
    }
    glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->content_block, glay_step_space(step)->environment,
        &l->child_space);
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = own_inline;
    *glay_step_state(step) = 7;
    glay_step_layout(step, k, &l->child_space);
    *asked = true;
    return GLAY_OK;
  }
  if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, l->child_sized ? &l->child_sizes : NULL,
           &l->atoms[l->atom].contribution, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l, &indefinite);
    *glay_step_state(step) = 6;
    *asked = true;
    return GLAY_OK;
  }
  l->child_sized = false;
  l->atom++;
  return GLAY_OK;
}

/* The box's min-content and max-content sizes: the largest of its content's, which never go below zero, and its own
   inline padding and border. */
static GLAY_Result measure_finish(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l,
    GLAY_MeasureResult ** out, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_Dependencies deps;
  GLAY_Unit pb = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  GLAY_Unit min = glay_unit_add(glay_unit_max_of(l->acc.min_content, glay_unit_zero()), pb, &l->clamped);
  GLAY_Unit max = glay_unit_add(glay_unit_max_of(l->acc.max_content, glay_unit_zero()), pb, &l->clamped);
  /* A child's max-content contribution is never below its min-content one, so neither is the largest of them. */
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
  return glay_measure_result_create(glay_step_allocator(step), min, max, l->clamped, &deps, space, out, error);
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
    if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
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
    l->child_sized = false;
    l->atom++;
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
    l->child = in_flow(glay_box_next_sibling(l->child));
  }
  if (l->ifc) {
    /* An inline formatting context: its atomic inlines' contributions, then its paragraph's sizes. */
    while (l->atom < l->atom_count) {
      bool asked;
      if ((r = atom_measure(data->props, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
    }
    l->child = NULL;
    if ((r = glay__inline_measure(data->inl, glay_step_box(step), &l->flow, l->atoms, l->atom_count, a, &l->acc, &l->clamped,
             error)) != GLAY_OK) {
      return r;
    }
  }
  while (l->child) {
    bool asked;
    if ((r = measure_child(data->props, step, l, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
    l->child_sized = false;
    l->child = in_flow(glay_box_next_sibling(l->child));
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

GLAY_Result glay__block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_Allocator * a = glay_step_allocator(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  BlockLocal * l = (BlockLocal *)*local;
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
  if (*state == 0) {
    l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return fail(error, GLAY_ERR_OOM, "Out of memory starting a block box", NULL);
    }
    l->allocator = a;
    *local = l;
    if ((r = begin(data, step, l, false, error)) != GLAY_OK) {
      return r;
    }
    if ((l->marker = outside_marker(data, glay_step_box(step))) != NULL) {
      marker_ask(step, l);
      return GLAY_OK;
    }
    if ((r = content_start(data, step, l, error)) != GLAY_OK) {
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
        glay_measure_result_max_content(res), glay_step_space(step)->environment, &l->child_space);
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
    if ((r = atom_laid_out(data->props, step, l, error)) != GLAY_OK) {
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
    if ((r = place(l, res, error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->child = in_flow(glay_box_next_sibling(l->child));
  }
  if (l->ifc) {
    if (l->atom < l->atom_count) {
      return atom_ask(data->props, step, l, error);
    }
    if ((r = lay_inline(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (l->child) {
    return ask_child(data->props, step, l, error);
  }
  {
    GLAY_LayoutResult * out = NULL;
    r = finish(data, step, l, &out, error);
    block_free(a, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
  }
  return GLAY_OK;
}

/* ---- the initial containing block ---- */

typedef struct ViewportLocal {
  const GLAY_Allocator * allocator;
  GLAY_FragmentBuilder * builder;
  GLAY_ConstraintSpace child_space;
  GLAY_LogicalOffset root_at;
  GMARK_CSS_Flow flow;
  bool clamped;
} ViewportLocal;

void glay__viewport_release(const GLAY_Mode * mode, void * local) {
  ViewportLocal * l = (ViewportLocal *)local;
  (void)mode;
  if (l) {
    glay_fragment_builder_discard(l->builder);
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

GLAY_Result glay__viewport_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_FlowProps * props = (const GLAY_FlowProps *)mode->ctx;
  const GLAY_Allocator * a = glay_step_allocator(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Box * box = glay_step_box(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  ViewportLocal * l = (ViewportLocal *)*local;
  const GLAY_Environment * env = space->environment;
  GLAY_LogicalSize icb;
  GLAY_Result r;
  if (glay_step_op(step) != GLAY_OP_LAYOUT) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "The initial containing block is only laid out", "initial containing block");
  }
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "The initial containing block needs the environment's viewport", "environment");
  }
  /* CSS 2 §10.1: the initial containing block has the dimensions of the viewport, in the root's writing mode. */
  if (gmark_css_flow_axis(&space->flow, true) == GMARK_CSS_AXIS_HORIZONTAL) {
    icb.inline_size = env->viewport_width;
    icb.block_size = env->viewport_height;
  }
  else {
    icb.inline_size = env->viewport_height;
    icb.block_size = env->viewport_width;
  }
  if (*state == 0 || *state == 2) {
    const GLAY_Box * root = glay_box_first_child(box);
    GLAY_Intrinsic sizes;
    const GLAY_Intrinsic * have = NULL;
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
    }
    else {
      /* The root's min-content and max-content sizes, which an intrinsic keyword in its inline size reads. */
      const GLAY_MeasureResult * res = glay_step_child_measure(step);
      if (!res) {
        return fail(error, GLAY_ERR_INTERNAL, "The root box answered a measure with no sizes", NULL);
      }
      sizes.min_content = glay_measure_result_min_content(res);
      sizes.max_content = glay_measure_result_max_content(res);
      have = &sizes;
      /* Its report needs no carrying: the viewport's answer reads the whole environment and the flow, which the root's
         spaces are made from. */
      l->clamped = l->clamped || glay_measure_result_clamped(res);
    }
    if (root) {
      const GMARK_CSS_Computed_Style * rs = style_of(root);
      GLAY_InlineUsed used;
      GLAY_Margin is, ie, bs, be;
      GLAY_Size block, inl;
      bool needs = false;
      if (!rs) {
        return fail(error, GLAY_ERR_INTERNAL, "The root box has no style", NULL);
      }
      block.kind = GLAY_SIZE_DEFINITE;
      block.value = icb.block_size;
      if ((r = glay__block_inline_size(props, rs, &l->flow, icb.inline_size, &block, &block, have, &used, &needs, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      if (needs) {
        inl.kind = GLAY_SIZE_DEFINITE;
        inl.value = icb.inline_size;
        glay__measure_space(&l->flow, &inl, &block, &block, env, &l->child_space);
        *state = 2;
        glay_step_measure(step, root, &l->child_space);
        return GLAY_OK;
      }
      if ((r = glay__read_margins(props, rs, &l->flow, icb.inline_size, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      /* "Margins of the root element's box do not collapse" (§8.3.1): it is placed at its margins. */
      l->root_at.inline_offset = used.margin_start;
      l->root_at.block_offset = bs.value;
      glay__child_space(&l->flow, icb.inline_size, &block, &block, used.border_box, env, &l->child_space);
      *state = 1;
      glay_step_layout(step, root, &l->child_space);
      return GLAY_OK;
    }
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "The root box answered with no layout", NULL);
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)),
             l->root_at, error)) != GLAY_OK) {
      return r;
    }
  }
  {
    GLAY_Fragment * frag = NULL;
    GLAY_LayoutResult * out = NULL;
    GLAY_Dependencies deps;
    if ((r = glay_fragment_builder_set_size(l->builder, icb, error)) != GLAY_OK) {
      return r;
    }
    glay_fragment_builder_set_clamped(l->builder, l->clamped);
    r = glay_fragment_builder_finish(l->builder, &frag, error);
    l->builder = NULL;
    a->free_fn(a->ctx, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_deps_init(&deps);
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
    r = glay_layout_result_create(a, frag, NULL, &deps, space, &out, error);
    glay_fragment_unref(frag);
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
  }
  return GLAY_OK;
}
