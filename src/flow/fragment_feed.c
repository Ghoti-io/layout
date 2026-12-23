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
 * The laying out of one flow through a series of fragmentainers (fragment_feed.h).
 */

#include "fragment_feed.h"

#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>

#include "break_internal.h"
#include "placed.h"

void glay__feed_drop(GLAY_Feed * feed) {
  glay__feed_keep(feed, 0);
  glay__placed_unref(feed->placed);
  feed->placed = NULL;
}

void glay__feed_keep(GLAY_Feed * feed, size_t count) {
  for (size_t i = count; i < feed->count; i++) {
    glay_layout_result_unref(feed->held[i]);
  }
  glay_layout_result_unref(feed->first);
  feed->count = count < feed->count ? count : feed->count;
  feed->first = NULL;
  feed->again = feed->entered = false;
}

void glay__feed_free(GLAY_Feed * feed, const GLAY_Allocator * allocator) {
  glay__feed_drop(feed);
  allocator->free_fn(allocator->ctx, feed->held);
  feed->held = NULL;
  feed->cap = 0;
}

const GLAY_BreakToken * glay__feed_token(const GLAY_Feed * feed) {
  return feed->count ? glay_fragment_break_token(glay_layout_result_fragment(feed->held[feed->count - 1])) : feed->from;
}

bool glay__feed_ended(const GLAY_Feed * feed) {
  return feed->count && !feed->again && !glay__feed_token(feed);
}

GLAY_Result glay__feed_enter(GLAY_Feed * feed, GLAY_ConstraintSpace * space, GLAY_FragmentationKind kind, GLAY_Unit height, bool endless,
    uint8_t enclosing, const GLAY_Limits * limits, GLAY_Error * error) {
  const uint64_t last = limits->max_fragmentainers - 1;
  const uint64_t index = (uint64_t)feed->count < last ? (uint64_t)feed->count : last;
  const GLAY_Result r = glay__fragmentainer_enter(space, kind, height, enclosing, index, glay__feed_token(feed), limits, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (endless) {
    glay__fragmentainer_endless(space);
  }
  if (feed->again) {
    space->stop_at = glay__fragmentainer_better(feed->first);
  }
  space->placed = feed->placed;
  feed->entered = true;
  return GLAY_OK;
}

GLAY_Result glay__feed_take(GLAY_Feed * feed, const GLAY_LayoutResult * result, const GLAY_Allocator * allocator, bool * again,
    GLAY_Error * error) {
  GLAY_LayoutResult * own = (GLAY_LayoutResult *)glay__mutable(result);
  *again = feed->entered && !feed->again && glay__fragmentainer_better(result);
  feed->entered = false;
  if (*again) {
    feed->first = glay_layout_result_ref(own);
    feed->again = true;
    return GLAY_OK;
  }
  feed->again = false;
  glay_layout_result_unref(feed->first);
  feed->first = NULL;
  if (feed->count == feed->cap) {
    const size_t cap = feed->cap ? feed->cap * 2 : 4;
    GLAY_LayoutResult ** grown = cap > SIZE_MAX / sizeof *grown ? NULL
        : (GLAY_LayoutResult **)allocator->realloc_fn(allocator->ctx, feed->held, cap * sizeof *grown);
    if (!grown) {
      glay__error_set(error, GLAY_ERR_OOM, "Out of memory keeping the fragments of a flow", NULL);
      return GLAY_ERR_OOM;
    }
    feed->held = grown;
    feed->cap = cap;
  }
  feed->held[feed->count++] = glay_layout_result_ref(own);
  return GLAY_OK;
}

GLAY_Result glay__feed_placed(GLAY_Feed * feed, const GLAY_Allocator * allocator, size_t * from, GLAY_Error * error) {
  *from = SIZE_MAX;
  for (size_t i = 0; i < feed->count; i++) {
    const GLAY_Result r = glay__fragmentainer_placed(allocator, feed->held[i], i, &feed->placed, from, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}
