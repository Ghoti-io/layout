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
 * Which elements are regions, and in what order named flows are laid out (region_graph.c; CSS Regions 1, "Cycle Detection"). A flow
 * depends on the elements in it that take content from a flow, and each of those on the flow it names.
 */

#ifndef GHOTI_IO_GLAY_REGION_GRAPH_H
#define GHOTI_IO_GLAY_REGION_GRAPH_H

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/error.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** In place of a flow: the element is in none, but in the document. */
#define GLAY_NO_FLOW SIZE_MAX

/** An element (or pseudo-element) that would be a region if no cycle had it. */
typedef struct GLAY_RegionCandidate {
  size_t in;   ///< The flow it is in, or ::GLAY_NO_FLOW.
  size_t from; ///< The flow it names.
  size_t under; ///< The candidate before it whose children it is among, which make no boxes in a region; ::GLAY_NO_FLOW for none.
  bool region;  ///< Out: it is one, and has a box as far as that candidate goes.
} GLAY_RegionCandidate;

/**
 * Find the regions among `count` candidates of `flows` flows. Writes for each flow, unless there are none, `order`: all flows, each
 * before every flow that has a region in it; and `shown`: whether it has a region that is itself in the document or in a flow that
 * is shown. The content of a flow that is not makes no boxes. The time is linear in `count` and `flows`, and there is no recursion.
 */
GLAY_Result glay__region_graph(const GLAY_Allocator * allocator, GLAY_RegionCandidate * candidates, size_t count, size_t flows,
    size_t * order, bool * shown, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REGION_GRAPH_H
