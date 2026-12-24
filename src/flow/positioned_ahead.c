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

/*
 * A positioned box that begins above the first fragment of its containing block, where that is not in the first fragmentainer
 * (design.md section 16). It begins in a fragmentainer before that, as in Chromium, so its containing block cannot place it: the entry goes up
 * to the fragmented flow, which has a fragment in each, with what is to be known of the containing block and of the boxes round that. There it is
 * placed as one that an inline box contains (positioned_break.c). This is what goes up.
 */

#include "flow_internal.h"
#include "placed.h"

#include <stdint.h>
#include <string.h>

GLAY_Ahead * glay__ahead_ref(GLAY_Ahead * k) {
  if (k) {
    gcu_atomic_size_fetch_add(&k->refs, 1);
  }
  return k;
}

void glay__ahead_unref(GLAY_Ahead * k) {
  if (k && gcu_atomic_size_fetch_sub(&k->refs, 1) == 1) {
    k->allocator->free_fn(k->allocator->ctx, k);
  }
}

typedef struct Block {
  GLAY_Ahead ahead;
  GLAY_AheadLevel levels[]; /* `ahead.levels` */
} Block;

/* `from`, or nothing where that is NULL, with room for one level more. */
static GLAY_Ahead * copy_of(const GLAY_Allocator * a, const GLAY_Ahead * from, GLAY_Error * error) {
  const size_t n = from ? from->count : 0;
  Block * b = n >= (SIZE_MAX - sizeof *b) / sizeof *b->levels ? NULL : (Block *)a->calloc_fn(a->ctx, 1, sizeof *b + (n + 1) * sizeof *b->levels);
  GLAY_Ahead * k;
  if (!b) {
    if (error) {
      error->node = NULL;
      error->field = NULL;
      error->message = "Out of memory passing a positioned box to an earlier fragmentainer";
    }
    return NULL;
  }
  k = &b->ahead;
  k->levels = b->levels;
  if (from) {
    k->cb_box = from->cb_box;
    k->cb = from->cb;
    k->moved = from->moved;
    k->cb_flow = from->cb_flow;
    k->count = n;
    if (n) {
      memcpy(k->levels, from->levels, n * sizeof *k->levels);
    }
  }
  gcu_atomic_size_init(&k->refs, 1);
  k->allocator = a;
  return k;
}

GLAY_Result glay__ahead_begin(const GLAY_Allocator * a, const GLAY_Oof * e, const GLAY_Box * box, const GLAY_LogicalRect * cb, const GMARK_CSS_Flow * flow,
    GLAY_Ahead ** out, GLAY_Error * error) {
  GLAY_Ahead * k = copy_of(a, NULL, error);
  if (!k) {
    return GLAY_ERR_OOM;
  }
  k->cb_box = e->inline_cb ? e->cb_box : box;
  k->cb = e->inline_cb ? e->cb : *cb;
  k->cb_flow = e->inline_cb ? e->cb_flow : *flow;
  if (e->inline_cb) {
    k->moved = e->cb_moved;
  }
  *out = k;
  return GLAY_OK;
}

static bool into(const GMARK_CSS_Flow * in, const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, GLAY_LogicalRect * r, bool * clamped) {
  GLAY_PhysicalRect p;
  if (glay_logical_to_physical(in, width, height, r, &p, clamped) != GLAY_OK) {
    return false;
  }
  *r = glay__logical_in(flow, width, height, &p, clamped);
  return true;
}

GLAY_Result glay__ahead_into(const GLAY_Allocator * a, const GLAY_Fragment * f, const GMARK_CSS_Flow * flow, GLAY_Ahead ** ahead, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Flow * in = glay_fragment_flow(f);
  const GLAY_LogicalSize s = glay_fragment_size_in(f, flow);
  const bool horizontal = glay_flow_inline_is_horizontal(flow);
  const GLAY_Unit width = horizontal ? s.inline_size : s.block_size, height = horizontal ? s.block_size : s.inline_size;
  GLAY_Ahead * k = copy_of(a, *ahead, error);
  bool ok;
  if (!k) {
    return GLAY_ERR_OOM;
  }
  ok = into(in, flow, width, height, &k->cb, clamped);
  for (size_t i = 0; ok && i < k->count; i++) {
    ok = into(in, flow, width, height, &k->levels[i].rect, clamped);
  }
  if (gmark_css_flow_used_direction(in) != gmark_css_flow_used_direction(flow)) {
    k->moved.inline_offset = glay_unit_neg(k->moved.inline_offset);
  }
  glay__ahead_unref(*ahead);
  *ahead = k;
  if (!ok && error) {
    error->node = NULL;
    error->field = NULL;
    error->message = "A writing mode is outside markup's enumerations";
  }
  return ok ? GLAY_OK : GLAY_ERR_INTERNAL;
}

GLAY_Result glay__ahead_from(const GLAY_Allocator * a, GLAY_LogicalOffset at, GLAY_Unit shift, const GLAY_Box * box, GLAY_LogicalSize size, GLAY_Ahead ** ahead,
    bool * clamped, GLAY_Error * error) {
  GLAY_Ahead * k = copy_of(a, *ahead, error);
  if (!k) {
    return GLAY_ERR_OOM;
  }
  k->cb.offset.inline_offset = glay_unit_add(k->cb.offset.inline_offset, at.inline_offset, clamped);
  k->cb.offset.block_offset = glay_unit_add(k->cb.offset.block_offset, glay_unit_sub(at.block_offset, shift, clamped), clamped);
  k->moved.block_offset = glay_unit_add(k->moved.block_offset, shift, clamped);
  for (size_t i = 0; i < k->count; i++) {
    GLAY_AheadLevel * v = &k->levels[i];
    v->rect.offset.inline_offset = glay_unit_add(v->rect.offset.inline_offset, at.inline_offset, clamped);
    v->down = glay_unit_add(v->down, shift, clamped);
  }
  if (box) {
    k->levels[k->count].box = box;
    k->levels[k->count++].rect.size = size;
  }
  glay__ahead_unref(*ahead);
  *ahead = k;
  return GLAY_OK;
}

static bool same(GLAY_Unit a, GLAY_Unit b) {
  return glay_unit_cmp(a, b) == 0;
}

bool glay__ahead_equal(const GLAY_Ahead * a, const GLAY_Ahead * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b || a->cb_box != b->cb_box || a->count != b->count || !same(a->moved.inline_offset, b->moved.inline_offset) ||
      !same(a->moved.block_offset, b->moved.block_offset)) {
    return false; /* (the containing block's place is the entry's own) */
  }
  for (size_t i = 0; i < a->count; i++) {
    const GLAY_AheadLevel * x = &a->levels[i], * y = &b->levels[i];
    if (x->box != y->box || !same(x->rect.offset.inline_offset, y->rect.offset.inline_offset) || !same(x->rect.size.inline_size, y->rect.size.inline_size) ||
        !same(x->down, y->down)) {
      return false;
    }
  }
  return true;
}
