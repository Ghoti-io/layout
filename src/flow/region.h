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
 * The layout of named flows in their region chains (region.c; CSS Regions 1, "Regions Visual Formatting Steps"; design.md section 21).
 */

#ifndef GHOTI_IO_GLAY_REGION_H
#define GHOTI_IO_GLAY_REGION_H

#include <ghoti.io/layout/macros.h>

#include "../core/fragment_internal.h"
#include "gen_region.h"

#ifdef __cplusplus
extern "C" {
#endif

/** What the last layout of a region's box, or of a flow, was asked with. */
typedef struct GLAY_RegionRoom {
  GLAY_Unit width;
  GLAY_Unit height;
  bool endless;  ///< `height` is no limit.
  bool unforced; ///< The breaks its regions would be forced to have are none.
  bool last;     ///< What has no room in it has none anywhere.
} GLAY_RegionRoom;

/** One region. It stands at one address, since the mode of its box is in it. */
typedef struct GLAY_RegionRecord {
  GLAY_BlockModeData data; ///< The mode's `ctx`, so first.
  GLAY_Mode mode;
  struct GLAY_RegionRecord * next;
  GLAY_Node node;
  GLAY_Box * box;     ///< The region flow content box: the anonymous box in the region that its part of the flow is in.
  GLAY_NamedFlow * flow; ///< Which it shows.
  bool first;         ///< Of its chain.
  /* What the layout of its box found. */
  bool seen;          ///< It has a fragment.
  bool limited;       ///< Its height is limited, to
  GLAY_Unit limit;    ///< that much for the flow, beside its ::before and ::after.
  GLAY_Unit room;     ///< What there is for the flow.
  GLAY_Unit width;
  GLAY_Size percent_block;
  GLAY_Scrollport scrollport;
  /* What the layout of its flow found. */
  GLAY_RegionRoom asked; ///< With what `held` was laid out.
  size_t held;        ///< Its fragment among those of the flow (GLAY_NamedFlow::feed); SIZE_MAX for none.
  GLAY_Unit measure;  ///< How high its box is.
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  bool shows;         ///< The fragment goes into the box.
  GLAY_RegionState state;
} GLAY_RegionRecord;

/** A record for a region of flow `flow` that is in flow `in`, to give its box the mode of; freed with the flows. */
GLAY_Result glay__region_make(GLAY_Context * c, size_t flow, size_t in, GLAY_RegionRecord ** out, GLAY_Error * error);
/** Its box is made, `node` the region's element. */
GLAY_Result glay__region_place(GLAY_Context * c, GLAY_RegionRecord * region, GLAY_Box * box, GLAY_Node node, GLAY_Error * error);
void glay__region_records_free(const GLAY_Allocator * allocator, GLAY_NamedFlow * flow);

/** Lay the box tree out, and the named flows in it. Each flow is laid out at most four times, however deep regions are in other flows. */
GLAY_Result glay__regions_lay_out(GLAY_Context * c, const GLAY_Environment * env, GLAY_LayoutResult ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REGION_H
