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
 * The measure of a block container (design.md §12, step 3.5): its min-content and max-content sizes from its children's
 * contributions, those of a flex or grid container included.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "balance.h"
#include "flex.h"
#include "grid.h"
#include "flow_internal.h"
#include "block_internal.h"
#include "float_internal.h"
#include "inline_internal.h"
#include "math_internal.h"
#include "paragraph_internal.h"

#include <stdint.h>
#include <string.h>

/* ---- the measure (design.md §12, step 3.5) ---- */

/* Whether a flex item takes no part in its container's intrinsic main size: it is collapsed (CSS Flexbox 1, 9.9). */
static bool flex_item_collapsed(const BlockLocal * l, const GLAY_Box * b) {
  const GMARK_CSS_Computed_Style * st = glay_box_anonymous(b) ? NULL : glay__block_style_of(b);
  const GMARK_CSS_Value * vis = st ? glay__value_single(gmark_css_computed_root(st, l->flex_in.props->visibility)) : NULL;
  return vis && glay__is_keyword(vis, "collapse");
}

/* The next child the measure takes into account: in flow, or a float where floats are summed, and for a row flex container not
   collapsed. */
static const GLAY_Box * measured_child(const BlockLocal * l, const GLAY_Box * b) {
  if (l->sums_floats) {
    while (b && !glay__box_floats(b) && (glay__block_in_flow(b) != b || glay__multicol_spans(l->data->props, b))) {
      b = glay_box_next_sibling(b);
    }
    return b;
  }
  b = glay__block_in_flow(b);
  while (b && !l->flex_sum && glay__multicol_spans(l->data->props, b)) {
    b = glay__block_in_flow(glay_box_next_sibling(b)); /* no column holds it: it is the container's own (below) */
  }
  while (l->flex_sum && b && flex_item_collapsed(l, b)) {
    b = glay__block_in_flow(glay_box_next_sibling(b));
  }
  return b;
}

/* What the margin `margin` of a formatting context root leaves of the room beside floats of `sum` on its side: it lies over
   them, so the larger counts, and a negative one draws the root in over them. */
static GLAY_Unit beside_floats(GLAY_Unit sum, GLAY_Unit margin, bool * clamped) {
  return glay_unit_cmp(margin, glay_unit_zero()) > 0 ? glay_unit_max_of(sum, margin) : glay_unit_add(sum, margin, clamped);
}

/* The floats just before the anonymous block about to be measured lie beside the first line of its text, as those in the text
   do (they are the block container's children only because no text comes before them). The text is told what they take on each
   side by a space of its own: the rectangles from zero to what is taken, at the position zero. */
static GLAY_Result lead_make(BlockLocal * l, GLAY_Error * error) {
  glay_exclusions_unref(l->lead);
  l->lead = NULL;
  for (int k = 0; k < 2; k++) {
    GLAY_Exclusion x;
    GLAY_ExclusionSpace * next = NULL;
    if (glay_unit_cmp(l->float_sum[k], glay_unit_zero()) <= 0) {
      continue;
    }
    memset(&x, 0, sizeof x);
    x.side = k == 0 ? GLAY_EXCLUSION_INLINE_START : GLAY_EXCLUSION_INLINE_END;
    x.rect.offset.inline_offset = k == 0 ? glay_unit_zero() : glay_unit_sub(glay_unit_zero(), l->float_sum[k], &l->clamped);
    x.rect.size.inline_size = l->float_sum[k];
    x.rect.size.block_size = glay_unit_from_px_int(1, NULL);
    GLAY_Result r = glay__exclusions_add(l->allocator, l->lead, &x, &next, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay_exclusions_unref(l->lead);
    l->lead = next;
  }
  return GLAY_OK;
}

/* What lead_make() told this box's text, by side. */
static void lead_read(const GLAY_ConstraintSpace * space, GLAY_Unit out[2], bool * clamped) {
  GLAY_ExclusionRoom room;
  out[0] = out[1] = glay_unit_zero();
  if (space->exclusions) {
    glay__exclusions_room(space->exclusions, glay_unit_zero(), glay_unit_zero(), &room, NULL);
    out[0] = glay_unit_max_of(room.start, out[0]);
    out[1] = glay_unit_max_of(glay_unit_sub(glay_unit_zero(), room.end, clamped), out[1]);
  }
}

/* Take the contributions `c` of a child of a block container that holds floats into the box's max-content size. CSS leaves the
   sizes of floats open (CSS Sizing 3, 5.1; CSS 2, 10.3.5: "the preferred width by formatting the content without breaking
   lines other than where explicit line breaks occur"). Floats that follow one another lie side by side with no limit on the
   width, those of a side that is cleared aside; a formatting context root lies beside them; any other block has them before
   it end, whether or not anything of it would come beside them. Its min-content size is the largest of all, since each float
   goes below the others where there is no room. */
static GLAY_Result contribute_beside(BlockLocal * l, GLAY_Intrinsic c, GLAY_Error * error) {
  const GLAY_BlockModeData * data = l->data;
  const GMARK_CSS_Computed_Style * cs = glay_box_anonymous(l->child) ? NULL : glay__block_style_of(l->child);
  GLAY_Unit * sum = l->float_sum, all, zero = glay_unit_zero();
  GLAY_ExclusionSide side;
  unsigned clear = 0;
  GLAY_Result r = GLAY_OK;
  if (cs) {
    (void)glay__clear_sides(gmark_css_computed_root(cs, data->props->clear), &l->flow, &clear);
  }
  if (l->text_floats) {
    /* (The paragraph's own sizes are found with them, and only then the box's.) */
    GLAY_FloatSize * f = (GLAY_FloatSize *)glay__inline_grow(l->allocator, l->float_sizes, &l->float_cap, l->float_count + 1, sizeof *f, &r, error);
    if (r != GLAY_OK) {
      return r;
    }
    l->float_sizes = f;
    f += l->float_count++;
    f->width = glay_unit_max_of(c.max_content, zero);
    f->clear = clear;
    l->float_least = glay_unit_max_of(l->float_least, c.min_content);
    return glay__float_side(gmark_css_computed_root(cs, data->inl->p.float_), &l->flow, &f->side)
        ? GLAY_OK : glay__block_fail(error, GLAY_ERR_INTERNAL, "A float goes to no side", "float");
  }
  l->acc.min_content = glay_unit_max_of(l->acc.min_content, c.min_content);
  all = glay_unit_add(sum[0], sum[1], &l->clamped);
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, all);
  if (clear & GLAY_EXCLUSION_SIDE_START) {
    sum[0] = zero;
  }
  if (clear & GLAY_EXCLUSION_SIDE_END) {
    sum[1] = zero;
  }
  if (glay__box_floats(l->child)) {
    if (!data->inl || !glay__float_side(gmark_css_computed_root(cs, data->inl->p.float_), &l->flow, &side)) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A float goes to no side", "float");
    }
    const int k = side == GLAY_EXCLUSION_INLINE_START ? 0 : 1;
    sum[k] = glay_unit_add(sum[k], glay_unit_max_of(c.max_content, zero), &l->clamped);
    l->acc.max_content = glay_unit_max_of(l->acc.max_content, glay_unit_add(sum[0], sum[1], &l->clamped));
    return GLAY_OK;
  }
  if (!glay__block_shares_context(l->child)) {
    GLAY_Margin is = {false, zero}, ie = is, bs, be;
    if (cs && (r = glay__read_margins(data->props, cs, &l->flow, zero, &is, &ie, &bs, &be, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    const bool rtl = gmark_css_flow_used_direction(&l->flow) == GMARK_CSS_DIRECTION_RTL;
    c.max_content = glay_unit_sub(c.max_content, glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
    c.max_content = glay_unit_add(c.max_content, beside_floats(sum[0], rtl ? ie.value : is.value, &l->clamped), &l->clamped);
    c.max_content = glay_unit_add(c.max_content, beside_floats(sum[1], rtl ? is.value : ie.value, &l->clamped), &l->clamped);
  }
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, c.max_content);
  sum[0] = sum[1] = zero;
  return GLAY_OK;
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
  if (l->data->wrapper && !glay__table_wrap_grid(l)) {
    /* A caption asks only that the table be no narrower than its min-content contribution (CSS Tables 3, CAPMIN). */
    c.max_content = c.min_content;
    l->captions = glay_unit_max_of(l->captions, c.min_content);
    l->caption_least = glay_unit_max_of(l->caption_least, c.min_content);
  }
  l->acc.min_content = glay_unit_max_of(l->acc.min_content, c.min_content);
  l->acc.max_content = glay_unit_max_of(l->acc.max_content, c.max_content);
}

/* Take a flex item's contributions in: those of a row's item are adjusted by its flexibility (CSS Flexbox 1, 9.9.1). `sizes` are
   the item's own min-content and max-content sizes, where they were measured; `captions` how high those of a vertical table are. */
static GLAY_Result flex_contribute(BlockLocal * l, GLAY_Intrinsic c, const GLAY_Intrinsic * sizes, GLAY_Unit captions, GLAY_Error * error) {
  if (l->flex_sum) {
    const GLAY_FlexTable table = {l->child_edges, captions};
    GLAY_Result r = glay__flex_contribution(&l->flex_in, l->child, &c, sizes, glay__table_wrapper(l->child) ? &table : NULL, &c, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  if (l->sums_floats) {
    return contribute_beside(l, c, error);
  }
  contribute(l, c);
  return GLAY_OK;
}

/* Find the current child's contributions, asking for what they need: its measure, or, for an orthogonal child, its
   layout. `*asked` when a request was made; otherwise the child is done. */
static GLAY_Result measure_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(l->child);
  GLAY_Size indefinite;
  GLAY_Intrinsic c;
  bool needs = false;
  GLAY_Result r;
  *asked = false;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  if (!cs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block-level box has no style", NULL);
  }
  if (glay__table_wrap_grid(l)) {
    if (!l->child_sized) {
      glay__table_wrap_ask(step, l, true);
      *asked = true;
      return GLAY_OK;
    }
    l->captions = glay_unit_max_of(l->captions, l->child_automatic);
    l->grid_edges = l->child_edges;
    contribute(l, l->child_sizes);
    return GLAY_OK;
  }
  const bool table = glay__table_wrapper(l->child);
  if (glay_box_anonymous(l->child) && !table) {
    /* An anonymous block box contributes its own sizes: it has no margins, border or padding, and an `auto` width. */
    if (!l->child_sized) {
      if (l->sums_floats && (r = lead_make(l, error)) != GLAY_OK) {
        return r;
      }
      glay__block_ask_measure(step, l, &indefinite);
      *asked = true;
      return GLAY_OK;
    }
    return flex_contribute(l, l->child_sizes, &l->child_sizes, glay_unit_zero(), error);
  }
  if (glay__box_replaced(l->child)) {
    if ((r = glay__replaced_contribution(props, l->child, &l->flow, &l->child_percent_block, glay__block_child_joined(l), NULL, &c,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    return flex_contribute(l, c, NULL, glay_unit_zero(), error);
  }
  {
    GMARK_CSS_Flow cf = gmark_css_computed_flow(cs);
    if (gmark_css_flow_axis(&cf, true) != gmark_css_flow_axis(&l->flow, true)) {
      /* CSS Writing Modes 4, 7.3 (orthogonal-shrink-to-fit): an orthogonal child is laid out first, its inline size
         found against this box's block size, and its block size, which lies in this box's inline axis, is both its
         contributions. */
      GLAY_Unit own_inline;
      if ((r = glay__block_orthogonal_child_size(props, step, l, cs, &indefinite, NULL, false, &own_inline, asked, error)) != GLAY_OK || *asked) {
        return r;
      }
      glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->child_available_block, glay_step_space(step)->environment, &l->scrollport,
          &l->child_space);
      l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
      l->child_space.fixed_block.value = own_inline;
      l->child_space.stretch_joined = glay__block_child_joined(l);
      *glay_step_state(step) = 3;
      glay_step_layout(step, l->child, &l->child_space);
      *asked = true;
      return GLAY_OK;
    }
  }
  if (table) {
    const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
    needs = !l->child_sized;
    if (!needs && (r = glay__table_contribution(props, l->child, &l->flow, &indefinite, &l->child_percent_block, &l->child_available_block,
                       glay__block_child_joined(l), &sizes, &c,
                       &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, &l->child_available_block,
           glay__block_child_joined(l), NULL, l->child_sized ? &l->child_sizes : NULL, &c, &needs,
           &l->clamped, glay__box_compressible(l->child), error)) != GLAY_OK) {
    return r;
  }
  if (needs || (l->flex_sum && !l->child_sized)) {
    /* (a row's flex item always needs its own sizes: its flex base size and automatic minimum read them) */
    glay__block_ask_measure(step, l, &indefinite);
    if (l->flex_measure && l->flex_sum) {
      /* The request is read when this step returns, so a stretched item's definite height still reaches it. */
      if ((r = glay__flex_measure_stretch(&l->flex_in, l->child, &l->child_space.fixed_block, error)) != GLAY_OK) {
        return r;
      }
    }
    *asked = true;
    return GLAY_OK;
  }
  return flex_contribute(l, c, l->child_sized ? &l->child_sizes : NULL, glay_unit_zero(), error);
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
  if ((r = glay__read_margins(props, glay__block_style_of(l->child), &l->flow, glay_unit_zero(), &is, &ie, &bs, &be, &l->clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  glay__block_absorb(l, glay_layout_result_deps(res));
  c.min_content = glay_unit_add(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size,
      glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
  c.max_content = c.min_content;
  if ((r = compress_orthogonal(props, glay__block_style_of(l->child), l, &c, glay_unit_add(is.value, ie.value, &l->clamped), error)) != GLAY_OK) {
    return r;
  }
  if (l->flex_sum) {
    /* A row flex container's item: its block size is the size of its content in the flex container's inline axis, which its
       flex-basis, flexibility and minimum size then adjust (CSS Flexbox 1, 9.9.1). */
    GLAY_Unit margins = glay_unit_add(is.value, ie.value, &l->clamped);
    GLAY_Intrinsic own;
    own.min_content = glay_unit_max_of(glay_unit_sub(c.min_content, margins, &l->clamped), glay_unit_zero());
    own.max_content = glay_unit_max_of(glay_unit_sub(c.max_content, margins, &l->clamped), glay_unit_zero());
    return flex_contribute(l, c, &own,
        glay__table_wrapper(l->child) ? glay__table_captions_size(glay_layout_result_fragment(res), &l->clamped) : glay_unit_zero(), error);
  }
  return flex_contribute(l, c, NULL, glay_unit_zero(), error);
}

/* Find the current atomic inline's contributions (CSS Sizing 3, 5.1), asking for what they need, as measure_child() does
   for a block-level child: `*asked` when a request was made. */
static GLAY_Result atom_measure(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * k = l->atoms[l->atom].box;
  const GMARK_CSS_Computed_Style * cs = glay__block_style_of(k);
  GLAY_Size indefinite, letter;
  bool needs = false, column;
  GMARK_CSS_Flow cf;
  GLAY_Result r;
  *asked = false;
  indefinite.kind = GLAY_SIZE_INDEFINITE;
  indefinite.value = glay_unit_zero();
  if (!cs) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline has no style", NULL);
  }
  const bool table = glay__table_wrapper(k);
  if (glay_box_anonymous(k) && !glay__box_replaced(k) && !table) {
    /* An anonymous mrow: it has no box properties of its own. */
    if (!l->child_sized) {
      l->child = k;
      glay__block_ask_measure(step, l, &indefinite);
      *glay_step_state(step) = 6;
      *asked = true;
      return GLAY_OK;
    }
    l->atoms[l->atom].contribution = l->child_sizes;
    l->child_sized = false;
    l->atom++;
    return GLAY_OK;
  }
  if ((r = glay__inline_letter_block(data->inl, k, &letter, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  cf = gmark_css_computed_flow(cs);
  l->child = k;
  if (glay__box_replaced(k)) {
    if ((r = glay__replaced_contribution(props, k, &l->flow, &l->child_percent_block, 0, &letter, &l->atoms[l->atom].contribution,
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
    if ((r = glay__block_orthogonal_child_size(props, step, l, cs, &indefinite, &letter, column, &own_inline, asked, error)) != GLAY_OK) {
      return r;
    }
    if (*asked) {
      *glay_step_state(step) = 6;
      return GLAY_OK;
    }
    glay__measure_space(&l->flow, &indefinite, &l->child_percent_block, &l->child_available_block, glay_step_space(step)->environment, &l->scrollport,
        &l->child_space);
    l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
    l->child_space.fixed_block.value = own_inline;
    *glay_step_state(step) = 7;
    glay_step_layout(step, k, &l->child_space);
    *asked = true;
    return GLAY_OK;
  }
  if (table) {
    const GLAY_TableIntrinsic sizes = {l->child_sizes, l->child_automatic, l->child_edges};
    needs = !l->child_sized;
    if (!needs && (r = glay__table_contribution(props, k, &l->flow, &indefinite, &l->child_percent_block, &l->child_available_block, 0, &sizes,
                       &l->atoms[l->atom].contribution, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  else if ((r = glay__inline_contribution(props, cs, &l->flow, &indefinite, &l->child_percent_block, &l->child_available_block, 0, &letter,
                l->child_sized ? &l->child_sizes : NULL, &l->atoms[l->atom].contribution, &needs, &l->clamped, glay__box_compressible(l->child), error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    glay__block_ask_measure(step, l, &indefinite);
    *glay_step_state(step) = 6;
    *asked = true;
    return GLAY_OK;
  }
  if (column) {
    /* A horizontal one is laid out at one width whatever this box's, its annotation's (glay__block_column_available()). */
    GLAY_Unit cap;
    GLAY_Intrinsic * c = &l->atoms[l->atom].contribution;
    if ((r = glay__block_column_available(l, glay_step_space(step), &cap, error)) != GLAY_OK) {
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
   never go below zero, and its own inline padding and border (which hold the gutters it always has, glay__block_begin()). */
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
   overflow it (CSS Sizing 4, 5.2.2): its content box's block size, from its own block size, min and max as glay__block_begin()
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
    /* The space is in the containing block's flow, whose block axis is this box's inline axis (glay__block_begin()). */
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
  /* A slider whose width is a percentage has no min-content size of its own, which its `min-width: min-content` asks for
     (csswg-drafts issue 15140; both pinned browsers). */
  if (glay__box_slider(glay_step_box(step)) &&
      glay__inline_size_needs_basis(data->props, glay__block_style_of(glay_step_box(step)), &l->flow)) {
    min = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
        glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  }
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
  if (l->ifc && glay_box_anonymous(l->box)) {
    glay_deps_exact(&deps, GLAY_FIELD_EXCLUSIONS, glay_unit_zero()); /* (lead_read()) */
  }
  if (!data->anonymous && glay__inline_padding_needs_basis(data->props, glay__block_style_of(glay_step_box(step)), &l->flow)) {
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  }
  glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_PERCENT_INLINE : GLAY_FIELD_PERCENT_BLOCK,
      l->orthogonal ? space->percent_inline.value : space->percent_block.value);
  if (l->reads_joined) {
    glay_deps_exact(&deps, GLAY_FIELD_STRETCH_JOINED, glay_unit_zero());
  }
  if (glay__block_passed_over(data, l)) {
    glay_deps_exact(&deps, GLAY_FIELD_CELL_LENGTH, glay_unit_zero());
  }
  if (glay__box_table(glay_step_box(step))->part == GLAY_TABLE_BOX_CELL) {
    glay_deps_exact(&deps, GLAY_FIELD_CELL_BORDERS, glay_unit_zero());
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
  if (l->flex_item) {
    /* Whether its flex container imposes a block size (glay__block_begin()): under one its content's percentages resolve, and every
       padding percentage of its own takes its part of that height. */
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_BASELINE_SHIM, glay_unit_zero());
    if (space->fixed_block.kind == GLAY_SIZE_DEFINITE) {
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
    }
  }
  else if (glay__box_out_of_flow(glay_step_box(step)) != GLAY_IN_FLOW) {
    /* Whether both insets give it a block size (glay__block_begin()). */
    glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_FIXED_INLINE : GLAY_FIELD_FIXED_BLOCK,
        l->orthogonal ? space->fixed_inline.value : space->fixed_block.value);
  }
  if (l->grid && glay__grid_reads_subgrid(l->grid)) {
    glay_deps_exact(&deps, GLAY_FIELD_SUBGRID, glay_unit_zero());
    if (space->subgrid) {
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value); /* (its margins) */
    }
  }
  if (data->wrapper) {
    glay__table_wrap_reads(l, space, &deps);
  }
  GLAY_Result r = GLAY_OK;
  if (glay__box_table(l->box)->part == GLAY_TABLE_BOX_CELL && (r = glay__math_cell_sides(data->inl, l->box, &l->flow,
          glay_unit_max_of(l->acc.max_content, l->acc.min_content), &l->character_sides, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  r = glay_measure_result_create(glay_step_allocator(step), min, max, l->clamped, &deps, space, out, error);
  if (r == GLAY_OK && data->wrapper) {
    glay__measure_result_set_table_automatic(*out, l->captions); /* (the grid's own among them) */
    glay__measure_result_set_table_captions(*out, l->caption_least);
    glay__measure_result_set_table_edges(*out, l->grid_edges);
  }
  if (r == GLAY_OK) {
    glay__measure_result_set_character_sides(*out, l->character_sides);
  }
  if (r == GLAY_OK && l->grid) {
    glay__measure_result_set_asks(*out, glay__subgrid_asks_ref(glay__grid_asks(l->grid)));
  }
  return r;
}

GLAY_Result glay__block_grid_input(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_GridInput * in,
    GLAY_Error * error) {
  memset(in, 0, sizeof *in);
  in->props = data->props;
  in->box = glay_step_box(step);
  in->flow = l->flow;
  in->content_inline = measuring ? glay_unit_zero() : l->content_inline;
  in->inline_indefinite = measuring;
  in->pb_inline = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  in->content_block = &l->content_block;
  in->containing_inline = l->orthogonal ? &glay_step_space(step)->percent_block : &glay_step_space(step)->percent_inline;
  in->min_block = glay__block_limit(l, l->min_block);
  in->has_max = l->has_max;
  in->max_block = glay__block_limit(l, l->max_block);
  in->calc = glay__block_calc(l);
  in->block_floor = !measuring && l->ratio_floor;
  in->scrollport = &l->scrollport;
  in->absorb = glay__block_flex_absorb;
  in->user = l;
  in->clamped = &l->clamped;
  if (!glay_step_space(step)->subgrid) {
    return GLAY_OK;
  }
  /* A subgrid's edges, which its items' contributions to the parent's tracks have in them. (The inline-axis gutters are in
     the border: glay__block_begin().) */
  in->edge[0] = glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
  in->edge[1] = glay_unit_add(l->border.inline_end, l->padding.inline_end, &l->clamped);
  in->edge[2] = glay__block_content_block_start(l);
  in->edge[3] = glay_unit_add(
      glay_unit_add(l->border.block_end, l->gutter.block_end, &l->clamped), l->padding.block_end, &l->clamped);
  GLAY_Margin m[4];
  const GLAY_Result r = glay__read_margins(data->props, glay__block_style_of(in->box), &l->flow, l->margin_basis, &m[0], &m[1], &m[2],
      &m[3], &l->clamped, error);
  for (int k = 0; r == GLAY_OK && k < 4; k++) {
    in->margin[k] = m[k].is_auto ? glay_unit_zero() : m[k].value;
  }
  return r;
}

GLAY_Result glay__block_grid_contained(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_GridInput in;
  GLAY_Grid * empty = NULL;
  bool waiting = false;
  GLAY_Result r;
  if (!data->grid || !l->empty_block || l->content_block.kind == GLAY_SIZE_DEFINITE) {
    return GLAY_OK;
  }
  if ((r = glay__block_grid_input(data, step, l, false, &in, error)) != GLAY_OK) {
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
  in.min_block = glay__block_limit(l, l->min_block);
  in.has_max = l->has_max;
  in.max_block = glay__block_limit(l, l->max_block);
  in.calc = glay__block_calc(l);
  in.scrollport = &l->scrollport;
  in.absorb = glay__block_flex_absorb;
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
      r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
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

/* The child to measure after the current one. */
static const GLAY_Box * next_measured(const BlockLocal * l) {
  return l->on_legend  ? NULL
      : l->columns_measured ? glay__multicol_spanner(l->data->props, l->column_flow, l->child)
      : l->text_floats ? glay__inline_next_float(l->data->inl, l->box, l->child)
                       : measured_child(l, glay_box_next_sibling(l->child));
}

/* Measure the current child and those after it, until one has to be asked for (`*asked`). */
static GLAY_Result measure_children(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * asked,
    GLAY_Error * error) {
  *asked = false;
  while (l->child) {
    GLAY_Result r = measure_child(data->props, step, l, asked, error);
    if (r != GLAY_OK || *asked) {
      return r;
    }
    l->child_sized = false;
    l->child = next_measured(l);
  }
  return GLAY_OK;
}

GLAY_Result glay__block_measure_step(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_Allocator * a = glay_step_allocator(step);
  void ** local = glay_step_local(step);
  uint32_t * state = glay_step_state(step);
  BlockLocal * l = (BlockLocal *)*local;
  bool glyph = false, asked_child;
  GLAY_Result r;
  if (*state == 0) {
    l = (BlockLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory measuring a block box", NULL);
    }
    l->allocator = a;
    *local = l;
    if ((r = glay__block_begin(data, step, l, true, error)) != GLAY_OK) {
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
      const GMARK_CSS_Computed_Style * fs = glay__block_style_of(glay_step_box(step));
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
      l->flex_in.wraps = l->flex_sum && l->flex_wrap;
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
          return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a flex container out", NULL);
        }
      }
    }
    else if (data->math && glay__math_arranged(glay_step_box(step))) {
      if ((r = glay__math_kids_find(data, step, l, true, error)) != GLAY_OK) {
        return r;
      }
    }
    else if (data->math && ((r = glay__math_operator_measure(data, l, &glyph, error)) != GLAY_OK || glyph)) {
      if (r != GLAY_OK) {
        return r;
      }
      l->child = NULL;
    }
    else if (data->inl && glay__inline_owner(data->inl, glay_step_box(step))) {
      l->ifc = true;
      if ((r = glay__block_atoms_find(data, step, l, error)) != GLAY_OK) {
        return r;
      }
      l->child = NULL;
    }
    else {
      l->sums_floats = glay__block_has_float(data, glay_step_box(step), false);
      l->child = measured_child(l, glay_box_first_child(glay_step_box(step)));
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
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box answered its own layout at an intrinsic size with nothing", NULL);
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
       thickness (the environment, read for every scroll container); its own sizes are glay__block_begin()'s, as here. */
    l->clamped = l->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
    goto scrollbar;
  }
  else if (*state == 6) {
    /* An atomic inline's own sizes, measured: its contributions, or its orthogonal layout, follow from them. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    glay__block_take_sizes(l, res);
  }
  else if (*state == 7) {
    /* An orthogonal atomic inline's layout: its border box's extent in this box's inline axis, and its margins there
       (`auto` and a cyclic percentage as zero), are both its contributions. */
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    GLAY_Margin is, ie, bs, be;
    GLAY_Intrinsic * c = &l->atoms[l->atom].contribution;
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered with no layout", NULL);
    }
    if ((r = glay__read_margins(data->props, glay__block_style_of(l->atoms[l->atom].box), &l->flow, glay_unit_zero(), &is, &ie, &bs, &be,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    glay__block_absorb(l, glay_layout_result_deps(res));
    c->min_content = glay_unit_add(glay_fragment_size_in(glay_layout_result_fragment(res), &l->flow).inline_size,
        glay_unit_add(is.value, ie.value, &l->clamped), &l->clamped);
    c->max_content = c->min_content;
    if ((r = compress_orthogonal(data->props, glay__block_style_of(l->atoms[l->atom].box), l, c, glay_unit_add(is.value, ie.value, &l->clamped),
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
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "An atomic inline answered a measure with no sizes", NULL);
    }
    glay__block_take_sizes(l, res);
  }
  else if (*state == 5) {
    if ((r = glay__block_atom_laid_out(data, step, l, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (*state == 2) {
    /* The child's own sizes, measured: its contributions follow from them. */
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box's child answered a measure with no sizes", NULL);
    }
    glay__block_take_sizes(l, res);
    if (glay__table_wrap_grid(l) && (r = glay__table_wrap_keep(l, glay_measure_result_deps(res), error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return glay__block_fail(error, GLAY_ERR_INTERNAL, "A block box's orthogonal child answered with no layout", NULL);
    }
    if ((r = orthogonal_contribution(data->props, l, res, error)) != GLAY_OK) {
      return r;
    }
    l->child_sized = false;
    l->child = next_measured(l);
  }
  if (l->math) {
    while (l->atom < l->atom_count) {
      bool asked;
      if ((r = atom_measure(data, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
    }
    if ((r = glay__math_measure(data, l, error)) != GLAY_OK) {
      return r;
    }
    l->child = NULL; /* (none is block-level content, whose largest would be taken below) */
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
    if (l->reads_columns && !l->text_floats) {
      if (!l->columns_laying) {
        l->columns_laying = true;
        l->child_sized = false;
        l->atom = 0;
      }
      for (;;) {
        glay__block_atom_column_next(data, l, !l->columns_found);
        if (l->atom < l->atom_count) {
          return glay__block_atom_ask(data, step, l, error);
        }
        if (l->columns_found) {
          break;
        }
        if ((r = glay__block_columns_find(data, step, l, glay_unit_from_px_int(COLUMN_EXTENT, NULL), 2, error)) != GLAY_OK) {
          return r;
        }
      }
    }
    if (!l->text_floats) {
      l->text_floats = l->sums_floats = true;
      l->child_sized = false;
      l->child = glay__inline_next_float(data->inl, l->box, NULL);
    }
    if ((r = measure_children(data, step, l, &asked_child, error)) != GLAY_OK || asked_child) {
      return r;
    }
    data->inl->columns = l->reads_columns ? &l->columns : NULL;
    GLAY_Unit lead[2] = {glay_unit_zero(), glay_unit_zero()};
    if (glay_box_anonymous(l->box)) {
      lead_read(glay_step_space(step), lead, &l->clamped);
    }
    data->inl->character_sides = glay__box_table(glay_step_box(step))->part == GLAY_TABLE_BOX_CELL ? &l->character_sides : NULL;
    r = glay__inline_measure(data->inl, glay_step_box(step), &l->flow, &l->child_percent_block, l->atoms, l->atom_count, l->float_sizes,
        l->float_count, lead, a, &l->acc, &l->clamped, error);
    data->inl->columns = NULL;
    data->inl->character_sides = NULL;
    l->acc.min_content = glay_unit_max_of(l->acc.min_content, l->float_least);
    l->text_floats = l->sums_floats = false; /* (a legend measured after it is no float) */
    if (r != GLAY_OK) {
      return r;
    }
  }
  if ((r = measure_children(data, step, l, &asked_child, error)) != GLAY_OK || asked_child) {
    return r;
  }
  if (l->flex_sizes && !l->on_legend) {
    GLAY_Result r2 = flex_balanced_width(step, l, error);
    if (r2 != GLAY_OK) {
      return r2;
    }
  }
  else if (l->flex_in.wraps && !l->on_legend) {
    /* The largest min-content contribution of a row that wraps can be more than what its items' flexibility leaves of their sum. */
    l->acc.max_content = glay_unit_max_of(l->acc.max_content, l->acc.min_content);
  }
  if (l->column_flow && (!l->contain_inline || l->empty_inline) && !l->on_legend && !l->columns_measured) {
    l->columns_measured = true; /* (once: a fieldset's legend is measured after it) */
    if ((r = glay__multicol_sizes(l, error)) != GLAY_OK) {
      return r;
    }
    if (!l->contain_inline && glay__multicol_on(data->props, glay__block_style_of(l->box))) {
      l->child = glay__multicol_spanner(data->props, l->column_flow, NULL);
      l->child_sized = false;
      if ((r = measure_children(data, step, l, &asked_child, error)) != GLAY_OK || asked_child) {
        return r;
      }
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
    if ((r = glay__block_grid_input(data, step, l, true, &in, error)) != GLAY_OK) {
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
      l->sums_floats = false;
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
    if ((l->ov.scroll && (r = glay__block_grid_contained(data, step, l, error)) != GLAY_OK) ||
        (r = measure_scrollbar(step, l, &asked)) != GLAY_OK || asked) {
      return r;
    }
  }
  {
    GLAY_MeasureResult * out = NULL;
    r = measure_finish(data, step, l, &out, error);
    glay__block_free(a, l);
    *local = NULL;
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_measure(step, out);
  }
  return GLAY_OK;
}
