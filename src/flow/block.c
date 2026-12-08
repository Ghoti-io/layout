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
   and `none` (the max): the caller supplies those. */
static GLAY_Result block_axis(const GLAY_SizeValue * sv, const GLAY_Unit * basis, bool border_box, GLAY_Unit pb,
    GLAY_Unit * out, bool * definite, bool * clamped, GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  *definite = false;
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
  bool height_auto;        /* `height` behaves as auto (§10.5: auto, or a percentage of an indefinite size) */
  bool height_zero;        /* `height` is a length that is zero */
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
  bool clamped;
} BlockLocal;

static void block_free(const GLAY_Allocator * a, BlockLocal * l) {
  if (l) {
    glay_fragment_builder_discard(l->builder);
    a->free_fn(a->ctx, l);
  }
}

void glay__block_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    block_free(((BlockLocal *)local)->allocator, (BlockLocal *)local);
  }
}

/* The first box from `b` on that this mode lays out: a list item's ::marker is placed by inline layout (CSS Lists 3, 3.5;
   3.3), and box generation reports it, so the list item is laid out as if it had none. */
static const GLAY_Box * in_flow(const GLAY_Box * b) {
  while (b && glay_box_pseudo(b) == GLAY_PSEUDO_MARKER) {
    b = glay_box_next_sibling(b);
  }
  return b;
}

/* Solve the next child's inline axis and block margins, and ask for it. */
static GLAY_Result ask_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = style_of(l->child);
  GLAY_InlineUsed used;
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r;
  if (!cs) {
    return fail(error, GLAY_ERR_INTERNAL, "A block-level box has no style", NULL);
  }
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
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    l->child_orthogonal = gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true);
    if (l->child_orthogonal) {
      /* CSS Writing Modes 4, 7.3: sized in its own writing mode, against this box's block size, then positioned in
         this box's, where its margins (and its auto inline margins, once its extent is known) are this box's sides. */
      GLAY_Unit own_inline;
      if ((r = glay__orthogonal_inline_size(props, cs, &cf, l->content_inline, &l->content_block, &own_inline, &l->clamped,
               error)) != GLAY_OK ||
          (r = glay__read_margins(props, cs, &l->flow, l->content_inline, &l->child_ms, &l->child_me, &bs, &be, &l->clamped,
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
  if ((r = glay__block_inline_size(props, cs, &l->flow, l->content_inline, &used, &l->clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(props, cs, &l->flow, l->content_inline, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  /* §10.6.3: an `auto` block-axis margin of a block-level box in normal flow is zero. */
  l->child_margin_start = bs.value;
  l->child_margin_end = be.value;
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

/* Place the child whose answer this is (§8.3.1). */
static GLAY_Result place(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Unit content_start = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
  GLAY_MarginStrut before = l->strut;
  GLAY_LogicalOffset at;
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

static GLAY_Result begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GLAY_SizeValue size, min, max;
  GLAY_Unit pb_block, v;
  bool definite, bb;
  const GLAY_Unit * basis;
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
  {
    /* The space is in the containing block's flow: an orthogonal box's own inline size is the space's block-axis one. */
    const GLAY_Size * fixed = l->orthogonal ? &space->fixed_block : &space->fixed_inline;
    if (fixed->kind != GLAY_SIZE_DEFINITE || space->percent_inline.kind != GLAY_SIZE_DEFINITE) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box was laid out without its used inline size",
          l->orthogonal ? "fixed_block" : "fixed_inline");
    }
    l->inline_size = fixed->value;
  }
  l->independent = data->independent;
  if ((r = glay__read_padding_border(props, style, &l->flow, space->percent_inline.value, &l->padding, &l->border,
           &l->clamped, error)) != GLAY_OK) {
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
  if ((r = block_axis(&min, basis, bb, pb_block, &v, &definite, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (definite) {
    l->min_block = v;
  }
  if ((r = block_axis(&max, basis, bb, pb_block, &l->max_block, &l->has_max, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if ((r = block_axis(&size, basis, bb, pb_block, &v, &definite, &l->clamped, error)) != GLAY_OK) {
    return r;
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
      if ((r = glay__read_margins(props, style, &space->flow, space->percent_inline.value, &is, &ie, &bs, &be, &l->clamped,
               error)) != GLAY_OK) {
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
  if ((r = glay_fragment_builder_create(glay_step_allocator(step), box, &l->flow, &l->builder, error)) != GLAY_OK) {
    return r;
  }
  return GLAY_OK;
}

static GLAY_Result finish(GLAY_ModeStep * step, BlockLocal * l, GLAY_LayoutResult ** out, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  GLAY_Unit content, block_size;
  GLAY_LogicalSize size;
  GLAY_Fragment * frag = NULL;
  bool end_adjoins;
  GLAY_Result r;
  memset(&outputs, 0, sizeof outputs);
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
  }
  else {
    block_size = content;
    if (l->has_max) {
      block_size = glay_unit_min_of(block_size, l->max_block);
    }
    block_size = glay_unit_max_of(block_size, l->min_block);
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
  r = glay_layout_result_create(glay_step_allocator(step), frag, &outputs, &deps, space, out, error);
  glay_fragment_unref(frag);
  return r;
}

GLAY_Result glay__block_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_Allocator * a = glay_step_allocator(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  BlockLocal * l = (BlockLocal *)*local;
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "Intrinsic sizing is built in step 3.5", "intrinsic sizing");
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
    if ((r = begin(data, step, l, error)) != GLAY_OK) {
      return r;
    }
    if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
      /* An inline formatting context (CSS 2 §9.4.2): its lines, laid out in one go, are its content. A line box stops
         margins collapsing as a child box does; a phantom one is not there. */
      GLAY_InlineOut io;
      GLAY_LogicalOffset origin;
      origin.inline_offset = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
      origin.block_offset = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
      if ((r = glay__inline_layout(data->inl, glay_step_box(step), &l->flow, l->content_inline, origin, l->builder, a, &io,
               &l->clamped, error)) != GLAY_OK) {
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
    }
    else {
      l->child = in_flow(glay_box_first_child(glay_step_box(step)));
    }
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A block box's child answered with no layout", NULL);
    }
    if ((r = place(l, res, error)) != GLAY_OK) {
      return r;
    }
    l->child = in_flow(glay_box_next_sibling(l->child));
  }
  if (l->child) {
    *state = 1;
    return ask_child(data->props, step, l, error);
  }
  {
    GLAY_LayoutResult * out = NULL;
    r = finish(step, l, &out, error);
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
  if (*state == 0) {
    const GLAY_Box * root = glay_box_first_child(box);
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
    if (root) {
      const GMARK_CSS_Computed_Style * rs = style_of(root);
      GLAY_InlineUsed used;
      GLAY_Margin is, ie, bs, be;
      GLAY_Size block;
      if (!rs) {
        return fail(error, GLAY_ERR_INTERNAL, "The root box has no style", NULL);
      }
      if ((r = glay__block_inline_size(props, rs, &l->flow, icb.inline_size, &used, &l->clamped, error)) != GLAY_OK ||
          (r = glay__read_margins(props, rs, &l->flow, icb.inline_size, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      /* "Margins of the root element's box do not collapse" (§8.3.1): it is placed at its margins. */
      l->root_at.inline_offset = used.margin_start;
      l->root_at.block_offset = bs.value;
      block.kind = GLAY_SIZE_DEFINITE;
      block.value = icb.block_size;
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
