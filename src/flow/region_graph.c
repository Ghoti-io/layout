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
 * The graph of named flows (region_graph.h). A candidate in a flow is an edge from that flow to the one it names, so it is in a cycle
 * exactly if both are in one strongly connected component. Those are found by Tarjan's algorithm, which ends them in an order that has
 * every flow after those it leads to: read backwards, that is the order of layout.
 */

#include "region_graph.h"

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

/* What the search keeps, all in one block: `flows` of each, but for `first` (one more) and `edge` and `boxless` (one a candidate). */
enum { ROWS_OF_FLOWS = 7 };

GLAY_Result glay__region_graph(const GLAY_Allocator * allocator, GLAY_RegionCandidate * candidates, size_t count, size_t flows,
    size_t * order, bool * shown, GLAY_Error * error) {
  size_t *block, *first, *edge, *number, *low, *component, *open, *path, *next, *boxless;
  size_t numbered = 0, opened = 0, ended = flows;
  if (flows == 0) {
    return GLAY_OK;
  }
  if (count > SIZE_MAX / sizeof *block / 4 || flows > (SIZE_MAX / sizeof *block - 2 * count) / (ROWS_OF_FLOWS + 1) ||
      !(block = (size_t *)allocator->calloc_fn(allocator->ctx, ROWS_OF_FLOWS * flows + 1 + 2 * count, sizeof *block))) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory ordering named flows", NULL);
    return GLAY_ERR_OOM;
  }
  first = block; /* where the edges of each flow begin in `edge` */
  number = first + flows + 1; /* from 1, in the order the flows are met */
  low = number + flows; /* the least number known to be reached; 0 once the component is ended */
  component = low + flows; /* the flow by which it is known */
  open = component + flows; /* the flows whose component is not ended */
  path = open + flows; /* the flows the search is in, */
  next = path + flows; /* and which edge each is to take */
  edge = next + flows;
  boxless = edge + count; /* for each candidate: it is in what a region does not show */
  for (size_t i = 0; i < count; i++) {
    if (candidates[i].in != GLAY_NO_FLOW) {
      first[candidates[i].in + 1]++;
    }
  }
  for (size_t f = 0; f < flows; f++) {
    first[f + 1] += first[f];
    next[f] = first[f];
  }
  for (size_t i = 0; i < count; i++) {
    if (candidates[i].in != GLAY_NO_FLOW) {
      edge[next[candidates[i].in]++] = candidates[i].from;
    }
  }
  for (size_t f = 0; f < flows; f++) {
    next[f] = first[f];
  }
  for (size_t root = 0; root < flows; root++) {
    size_t depth = 0;
    if (number[root]) {
      continue;
    }
    path[depth++] = root;
    while (depth) {
      const size_t f = path[depth - 1];
      if (!number[f]) {
        number[f] = low[f] = ++numbered;
        open[opened++] = f;
      }
      if (next[f] < first[f + 1]) {
        const size_t to = edge[next[f]];
        if (!number[to]) {
          path[depth++] = to; /* its answer is read when it is back, by the same edge */
          continue;
        }
        if (low[to] && low[to] < low[f]) {
          low[f] = low[to];
        }
        next[f]++;
        continue;
      }
      if (low[f] == number[f]) {
        size_t member;
        do {
          member = open[--opened];
          component[member] = f;
          low[member] = 0;
          order[--ended] = member;
        } while (member != f);
      }
      depth--;
    }
  }
  for (size_t f = 0; f < flows; f++) {
    shown[f] = false;
    next[f] = first[f];
  }
  /* From here on an edge is told by its candidate. */
  for (size_t i = 0; i < count; i++) {
    GLAY_RegionCandidate * c = &candidates[i];
    const bool cyclic = c->in != GLAY_NO_FLOW && component[c->in] == component[c->from];
    boxless[i] = c->under != GLAY_NO_FLOW && (boxless[c->under] || candidates[c->under].region);
    c->region = !cyclic && !boxless[i];
    if (c->in == GLAY_NO_FLOW) {
      shown[c->from] = shown[c->from] || c->region;
    }
    else {
      edge[next[c->in]++] = i;
    }
  }
  /* An edge that stays leads to a later flow of the order, so one walk along it finds all that is shown. */
  for (size_t k = 0; k < flows; k++) {
    const size_t f = order[k];
    for (size_t e = first[f]; shown[f] && e < first[f + 1]; e++) {
      const GLAY_RegionCandidate * c = &candidates[edge[e]];
      shown[c->from] = shown[c->from] || c->region;
    }
  }
  allocator->free_fn(allocator->ctx, block);
  return GLAY_OK;
}
