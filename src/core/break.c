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
 * Break points (break.h). One is a chain through the boxes it is inside, freed and compared in a loop.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/break.h>

struct GLAY_BreakPoint {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GLAY_BreakPlace place;
  GLAY_BreakAppeal appeal;
  size_t index;
  GLAY_BreakPoint * inner;
};

GLAY_Result glay_break_point_create(const GLAY_Allocator * allocator, const GLAY_Box * box, GLAY_BreakPlace place,
    size_t index, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner, GLAY_BreakPoint ** out, GLAY_Error * error) {
  GLAY_BreakPoint * p;
  if (!box || !out || (int)place < (int)GLAY_BREAK_BEFORE_CHILD || (int)place > (int)GLAY_BREAK_INSIDE_CHILD ||
      (int)appeal < (int)GLAY_BREAK_APPEAL_LAST_RESORT || (int)appeal > (int)GLAY_BREAK_APPEAL_PERFECT) {
    glay__error_set(error, GLAY_ERR_INVALID, "A break point needs a box, somewhere to go, and a place and an appeal within their enumerations", NULL);
    return GLAY_ERR_INVALID;
  }
  if ((place == GLAY_BREAK_INSIDE_CHILD) != (inner != NULL)) {
    glay__error_set(error, GLAY_ERR_INVALID, "A break point has an inner point where it is inside a child, and there alone", "inner");
    return GLAY_ERR_INVALID;
  }
  if (place == GLAY_BREAK_AFTER_LINES && index == 0) {
    glay__error_set(error, GLAY_ERR_INVALID, "A break point after lines comes after one at least", "index");
    return GLAY_ERR_INVALID;
  }
  allocator = allocator ? allocator : glay_allocator_default();
  p = (GLAY_BreakPoint *)allocator->malloc_fn(allocator->ctx, sizeof *p);
  if (!p) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory making a break point", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&p->refs, 1);
  p->allocator = allocator;
  p->box = box;
  p->place = place;
  p->appeal = appeal;
  p->index = index;
  p->inner = glay_break_point_ref(inner);
  *out = p;
  return GLAY_OK;
}

GLAY_BreakPoint * glay_break_point_ref(GLAY_BreakPoint * point) {
  if (point) {
    gcu_atomic_size_fetch_add(&point->refs, 1);
  }
  return point;
}

void glay_break_point_unref(GLAY_BreakPoint * point) {
  while (point && gcu_atomic_size_fetch_sub(&point->refs, 1) == 1) {
    GLAY_BreakPoint * inner = point->inner;
    point->allocator->free_fn(point->allocator->ctx, point);
    point = inner;
  }
}

const GLAY_Box * glay_break_point_box(const GLAY_BreakPoint * point) {
  return point->box;
}

GLAY_BreakPlace glay_break_point_place(const GLAY_BreakPoint * point) {
  return point->place;
}

size_t glay_break_point_index(const GLAY_BreakPoint * point) {
  return point->index;
}

GLAY_BreakAppeal glay_break_point_appeal(const GLAY_BreakPoint * point) {
  return point->appeal;
}

GLAY_BreakPoint * glay_break_point_inner(const GLAY_BreakPoint * point) {
  return point->inner;
}

bool glay_break_point_equal(const GLAY_BreakPoint * a, const GLAY_BreakPoint * b) {
  while (a != b) {
    if (!a || !b || a->box != b->box || a->place != b->place || a->index != b->index) {
      return false;
    }
    a = a->inner;
    b = b->inner;
  }
  return true;
}
