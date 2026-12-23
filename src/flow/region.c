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
 * What the layout of a region (CSS Regions 1) says of itself, for that of its named flow.
 */

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"

/* ---- what the layout of a region says ---- */

GLAY_Result glay__region_report(BlockLocal * l, GLAY_Error * error) {
  GLAY_FragmentRegion * out = (GLAY_FragmentRegion *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *out);
  if (!out) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a region out", NULL);
  }
  out->limited = glay__block_height_limit(l, &out->limit);
  if (l->flex_item && l->content_block.kind == GLAY_SIZE_DEFINITE && glay__box_out_of_flow(l->box) == GLAY_IN_FLOW) {
    /* A flex or a grid container stretches, grows or shrinks an item by what is in all of them, and that is still to be found: a height it gives
       in place of an automatic one is no limit. A `max-height` is. */
    const GLAY_FlowProps * props = l->data->props;
    GLAY_SizeValue height;
    GLAY_Result r = glay__read_size(glay__block_style_of(l->box), gmark_css_flow_axis(&l->flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? props->height : props->width,
        &height, error);
    if (r != GLAY_OK) {
      l->allocator->free_fn(l->allocator->ctx, out);
      return r;
    }
    if (height.kind != GLAY_SV_LENGTH) {
      out->limited = l->fixed_max.kind == GLAY_SIZE_DEFINITE;
      out->limit = out->limited ? glay_unit_max_of(glay_unit_sub(l->fixed_max.value, l->gutter_block, &l->clamped), glay_unit_zero()) : glay_unit_zero();
    }
  }
  out->percent_block = l->child_percent_block;
  out->scrollport = l->scrollport;
  glay__fragment_builder_set_region(l->builder, out);
  return GLAY_OK;
}
