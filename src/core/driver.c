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
 * The explicit-stack driver (see driver.h).
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/driver.h>

#include <stddef.h>

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
}

static void release_all(const GLAY_DriverInterface * modes, GLAY_Frame * frames, size_t count) {
  size_t i;
  if (modes->release) {
    for (i = count; i > 0; i--) {
      modes->release(modes->ctx, &frames[i - 1]);
    }
  }
}

/** Push a fresh frame, growing the array; GLAY_ERR_LIMIT past max_depth, GLAY_ERR_OOM if it cannot grow. */
static GLAY_Result push(GLAY_Frame ** frames, size_t * count, size_t * capacity, uint64_t max_depth,
    const GLAY_Allocator * allocator, void * node, GLAY_Op op, const void * space, GLAY_Error * error) {
  GLAY_Frame * f;
  if ((uint64_t)*count >= max_depth) {
    fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the depth limit", "max_depth");
    return GLAY_ERR_LIMIT;
  }
  if (*count == *capacity) {
    size_t grown = *capacity ? *capacity * 2 : 16;
    GLAY_Frame * bigger;
    if (grown < *capacity || grown > SIZE_MAX / sizeof(GLAY_Frame)) {
      fail(error, GLAY_ERR_OOM, "The frame stack cannot grow", NULL);
      return GLAY_ERR_OOM;
    }
    bigger = (GLAY_Frame *)allocator->realloc_fn(allocator->ctx, *frames, grown * sizeof(GLAY_Frame));
    if (!bigger) {
      fail(error, GLAY_ERR_OOM, "Out of memory growing the frame stack", NULL);
      return GLAY_ERR_OOM;
    }
    *frames = bigger;
    *capacity = grown;
  }
  f = &(*frames)[(*count)++];
  f->node = node;
  f->op = op;
  f->space = space;
  f->state = 0;
  f->local = NULL;
  f->answer = NULL;
  return GLAY_OK;
}

GLAY_Result glay_drive(const GLAY_DriverInterface * modes, void * node, GLAY_Op op, const void * space,
    const GLAY_Limits * limits, const GLAY_Allocator * allocator, void ** result, GLAY_Error * error) {
  GLAY_Limits lim;
  GLAY_Frame * frames = NULL;
  size_t count = 0;
  size_t capacity = 0;
  GLAY_Result r;

  if (!modes || !modes->step || !result) {
    fail(error, GLAY_ERR_INVALID, "A driver needs a step function and somewhere to put the result", NULL);
    return GLAY_ERR_INVALID;
  }
  r = glay_limits_resolve(limits, &lim, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (!allocator) {
    allocator = glay_allocator_default();
  }

  r = push(&frames, &count, &capacity, lim.max_depth, allocator, node, op, space, error);
  while (r == GLAY_OK) {
    GLAY_Step step;
    step.kind = GLAY_STEP_DONE;
    step.result = NULL;
    step.node = NULL;
    step.op = GLAY_OP_MEASURE;
    step.space = NULL;
    r = modes->step(modes->ctx, &frames[count - 1], &step, error);
    if (r != GLAY_OK) {
      break;
    }
    if (step.kind == GLAY_STEP_DONE) {
      count--;
      if (count == 0) {
        *result = step.result;
        allocator->free_fn(allocator->ctx, frames);
        return GLAY_OK;
      }
      frames[count - 1].answer = step.result;
    }
    else if (step.kind == GLAY_STEP_CALL) {
      r = push(&frames, &count, &capacity, lim.max_depth, allocator, step.node, step.op, step.space, error);
    }
    else {
      fail(error, GLAY_ERR_INTERNAL, "A step returned a kind that is neither done nor call", NULL);
      r = GLAY_ERR_INTERNAL;
    }
  }
  release_all(modes, frames, count);
  if (frames) {
    allocator->free_fn(allocator->ctx, frames);
  }
  return r;
}
