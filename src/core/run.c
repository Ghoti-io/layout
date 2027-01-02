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
 * Running modes on the explicit stack (run.h): one driver step function that hands each
 * frame to its box's mode, checks what the mode did against the contract, and turns it
 * into the driver's request or answer.
 *
 * Each frame's `local` is the run's own record (`Wrap`): the mode's scratch, the request
 * the frame last made (the driver's `space` points at it, so the child reads the space and
 * break token through it), and which kind of answer is pending. The answer a frame reads
 * is dropped after the step that read it.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/run.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../flow/break_internal.h"
#include "box_internal.h"
#include "fragment_internal.h"

typedef struct Request {
  const GLAY_ConstraintSpace * space;
  const GLAY_BreakToken * token;
} Request;

typedef struct Wrap {
  void * mode_local;
  Request request; /* the child call this frame made */
  GLAY_ConstraintSpace paged; /* its space, where the mode's did not say that it is laid out for pages */
  bool pending;    /* an answer to that call is, or will be, in the frame */
  GLAY_Op pending_op;
} Wrap;

typedef struct Run {
  const GLAY_Allocator * allocator;
  GLAY_Limits limits;
} Run;

struct GLAY_ModeStep {
  const GLAY_Box * box;
  GLAY_Op op;
  const Request * request;
  uint32_t * state;
  void ** local;
  const GLAY_LayoutResult * child_layout;
  const GLAY_MeasureResult * child_measure;
  const GLAY_Allocator * allocator;
  const GLAY_Limits * limits;
  int actions;
  const GLAY_Box * ask_box;
  GLAY_Op ask_op;
  const GLAY_ConstraintSpace * ask_space;
  const GLAY_BreakToken * ask_token;
  bool asked;
  GLAY_LayoutResult * answer_layout;
  GLAY_MeasureResult * answer_measure;
};

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
}

/* ---- what a mode reads ---- */

const GLAY_Box * glay_step_box(const GLAY_ModeStep * step) {
  return step->box;
}

GLAY_Op glay_step_op(const GLAY_ModeStep * step) {
  return step->op;
}

const GLAY_ConstraintSpace * glay_step_space(const GLAY_ModeStep * step) {
  return step->request->space;
}

const GLAY_BreakToken * glay_step_break_token(const GLAY_ModeStep * step) {
  return step->request->token;
}

uint32_t * glay_step_state(GLAY_ModeStep * step) {
  return step->state;
}

void ** glay_step_local(GLAY_ModeStep * step) {
  return step->local;
}

const GLAY_LayoutResult * glay_step_child_layout(const GLAY_ModeStep * step) {
  return step->child_layout;
}

const GLAY_MeasureResult * glay_step_child_measure(const GLAY_ModeStep * step) {
  return step->child_measure;
}

const GLAY_Allocator * glay_step_allocator(const GLAY_ModeStep * step) {
  return step->allocator;
}

const GLAY_Limits * glay_step_limits(const GLAY_ModeStep * step) {
  return step->limits;
}

/* ---- what a mode does next ---- */

static void ask(GLAY_ModeStep * step, const GLAY_Box * child, GLAY_Op op, const GLAY_ConstraintSpace * space,
    const GLAY_BreakToken * token) {
  if (step->actions++ == 0) {
    step->asked = true;
    step->ask_box = child;
    step->ask_op = op;
    step->ask_space = space;
    step->ask_token = token;
  }
}

void glay_step_measure(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space) {
  ask(step, child, GLAY_OP_MEASURE, space, NULL);
}

void glay_step_layout(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space) {
  ask(step, child, GLAY_OP_LAYOUT, space, NULL);
}

void glay_step_resume(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space,
    const GLAY_BreakToken * token) {
  ask(step, child, GLAY_OP_RESUME, space, token);
}

void glay_step_answer_layout(GLAY_ModeStep * step, GLAY_LayoutResult * result) {
  if (step->actions++ == 0) {
    step->answer_layout = result;
  }
  else {
    glay_layout_result_unref(result); /* a second action: the run owns the reference, and drops it */
  }
}

void glay_step_answer_measure(GLAY_ModeStep * step, GLAY_MeasureResult * result) {
  if (step->actions++ == 0) {
    step->answer_measure = result;
  }
  else {
    glay_measure_result_unref(result);
  }
}

/* ---- the driver's step ---- */

static void drop_answer(Wrap * w, GLAY_Frame * frame) {
  if (w->pending && frame->answer) {
    if (w->pending_op == GLAY_OP_MEASURE) {
      glay_measure_result_unref((GLAY_MeasureResult *)frame->answer);
    }
    else {
      glay_layout_result_unref((GLAY_LayoutResult *)frame->answer);
    }
  }
  frame->answer = NULL;
  w->pending = false;
}

static void drop_given(GLAY_ModeStep * s) {
  glay_layout_result_unref(s->answer_layout);
  glay_measure_result_unref(s->answer_measure);
  s->answer_layout = NULL;
  s->answer_measure = NULL;
}

static GLAY_Result breach(GLAY_ModeStep * s, GLAY_Error * error, const char * message, const char * mode_name) {
  drop_given(s);
  fail(error, GLAY_ERR_INTERNAL, message, mode_name);
  return GLAY_ERR_INTERNAL;
}

/* Every box has a mode: glay_box_tree_append() refuses one without. */
static GLAY_Result check_request(const GLAY_Box * child, GLAY_Op op, const GLAY_ConstraintSpace * space,
    const GLAY_BreakToken * token, const char ** why) {
  if (!child) {
    *why = "A mode asked for a child that is NULL";
    return GLAY_ERR_INTERNAL;
  }
  if (glay_space_check(space, NULL) != GLAY_OK) {
    *why = "A mode asked with a space that glay_space_check() refuses";
    return GLAY_ERR_INTERNAL;
  }
  /* glay_step_measure() and glay_step_layout() pass no token, so only a resume can carry one. */
  if (op == GLAY_OP_RESUME && (!token || !glay__break_token_of(token, child))) {
    *why = "A mode asked to resume without the child's own break token";
    return GLAY_ERR_INTERNAL;
  }
  return GLAY_OK;
}

static GLAY_Result run_step(void * ctx, GLAY_Frame * frame, GLAY_Step * out, GLAY_Error * error) {
  Run * run = (Run *)ctx;
  const GLAY_Box * box = (const GLAY_Box *)frame->node;
  const GLAY_Mode * mode = glay_box_mode(box);
  Wrap * w = (Wrap *)frame->local;
  GLAY_ModeStep s;
  GLAY_Result r;

  if (!w) {
    w = (Wrap *)run->allocator->calloc_fn(run->allocator->ctx, 1, sizeof(Wrap));
    if (!w) {
      fail(error, GLAY_ERR_OOM, "Out of memory starting a frame", NULL);
      return GLAY_ERR_OOM;
    }
    frame->local = w;
  }
again:
  s.box = box;
  s.op = frame->op;
  s.request = (const Request *)frame->space;
  s.state = &frame->state;
  s.local = &w->mode_local;
  s.child_layout = (w->pending && w->pending_op != GLAY_OP_MEASURE) ? (const GLAY_LayoutResult *)frame->answer : NULL;
  s.child_measure = (w->pending && w->pending_op == GLAY_OP_MEASURE) ? (const GLAY_MeasureResult *)frame->answer : NULL;
  s.allocator = run->allocator;
  s.limits = &run->limits;
  s.actions = 0;
  s.ask_box = NULL;
  s.ask_op = GLAY_OP_MEASURE;
  s.ask_space = NULL;
  s.ask_token = NULL;
  s.asked = false;
  s.answer_layout = NULL;
  s.answer_measure = NULL;

  r = mode->step(mode, &s, error);
  drop_answer(w, frame); /* borrowed for that one step */
  if (r != GLAY_OK) {
    drop_given(&s);
    return r;
  }
  if (s.actions == 0) {
    return breach(&s, error, "A mode's step neither asked nor answered", mode->name);
  }
  if (s.actions > 1) {
    return breach(&s, error, "A mode asked or answered more than once in one step", mode->name);
  }
  if (s.asked) {
    const char * why = NULL;
    if (check_request(s.ask_box, s.ask_op, s.ask_space, s.ask_token, &why) != GLAY_OK) {
      return breach(&s, error, why, mode->name);
    }
    /* What a box laid out for pages asks of its children is for pages too, what it measures outside any fragmentainer included
       (GLAY_Fragmentainer::paged). Here, so that no mode has it to pass on. */
    if (glay__fragmentainer_paged(&s.request->space->fragmentainer) && !glay__fragmentainer_paged(&s.ask_space->fragmentainer)) {
      w->paged = *s.ask_space;
      w->paged.fragmentainer.paged = true;
      s.ask_space = &w->paged;
    }
    w->request.space = s.ask_space;
    w->request.token = s.ask_token;
    w->pending = true;
    w->pending_op = s.ask_op;
    if (s.ask_op == GLAY_OP_LAYOUT) {
      /* A cached result of the child's is the answer when it admits the space (design.md §4): the mode is
         stepped again with it, and no frame is pushed. */
      GLAY_LayoutResult * hit = glay__box_cached_admitting(s.ask_box, s.ask_space);
      if (hit) {
        glay__box_tree_counts(glay__box_tree(s.ask_box))->hits++;
        frame->answer = glay_layout_result_ref(hit);
        goto again;
      }
    }
    else if (s.ask_op == GLAY_OP_RESUME) {
      /* The same question again, of the same token in the same space. */
      GLAY_LayoutResult * hit = glay__box_resumed(s.ask_box, s.ask_space, s.ask_token);
      if (hit) {
        glay__box_tree_counts(glay__box_tree(s.ask_box))->hits++;
        frame->answer = glay_layout_result_ref(hit);
        goto again;
      }
    }
    else if (s.ask_op == GLAY_OP_MEASURE) {
      /* A measure likewise, from the child's measure results (design.md §4: keyed by what the measure read). */
      GLAY_MeasureResult * hit = glay__box_measure_cached(s.ask_box, s.ask_space);
      if (hit) {
        glay__box_tree_counts(glay__box_tree(s.ask_box))->measure_hits++;
        frame->answer = glay_measure_result_ref(hit);
        goto again;
      }
    }
    out->kind = GLAY_STEP_CALL;
    out->node = (void *)(uintptr_t)s.ask_box; /* the driver's node is untyped; it is handed back as const */
    out->op = s.ask_op;
    out->space = &w->request;
    return GLAY_OK;
  }
  /* an answer */
  if (frame->op == GLAY_OP_MEASURE ? s.answer_layout != NULL : s.answer_measure != NULL) {
    return breach(&s, error, "A mode answered with a result of the wrong kind for its operation", mode->name);
  }
  if (s.answer_layout && glay_fragment_box(glay_layout_result_fragment(s.answer_layout)) != box) {
    return breach(&s, error, "A mode answered a layout with a fragment of another box", mode->name);
  }
  if (w->mode_local) {
    return breach(&s, error, "A mode answered while still holding its local", mode->name);
  }
  /* A fragment holds its subtree, so the tree a layout would give is counted as it grows: the first answer past the
     limit ends the run, a cached child's counted with it, whatever was reused (design.md §8). */
  if (s.answer_layout && glay__fragment_count(glay_layout_result_fragment(s.answer_layout)) > run->limits.max_fragments) {
    drop_given(&s);
    fail(error, GLAY_ERR_LIMIT, "The layout has more fragments than the limit allows", "max_fragments");
    for (const GLAY_Box * b = box; error && b && !error->node; b = glay_box_parent(b)) {
      error->node = glay_box_node(b);
    }
    return GLAY_ERR_LIMIT;
  }
  run->allocator->free_fn(run->allocator->ctx, w);
  frame->local = NULL;
  if (frame->op == GLAY_OP_LAYOUT) {
    glay__box_tree_counts(glay__box_tree(box))->layouts++;
    glay__box_cache_store(box, s.answer_layout);
  }
  else if (frame->op == GLAY_OP_MEASURE) {
    glay__box_tree_counts(glay__box_tree(box))->measures++;
    glay__box_measure_store(box, s.answer_measure);
  }
  else {
    glay__box_tree_counts(glay__box_tree(box))->resumes++;
    glay__box_resumed_store(box, s.answer_layout, s.request->token);
  }
  out->kind = GLAY_STEP_DONE;
  out->result = s.answer_layout ? (void *)s.answer_layout : (void *)s.answer_measure;
  return GLAY_OK;
}

static void run_release(void * ctx, GLAY_Frame * frame) {
  Run * run = (Run *)ctx;
  Wrap * w = (Wrap *)frame->local;
  const GLAY_Mode * mode = glay_box_mode((const GLAY_Box *)frame->node);
  if (!w) {
    return;
  }
  /* No answer is pending here: the driver steps a frame as soon as its answer arrives, and
     run_step() drops it whether the mode's step succeeds or fails. */
  if (w->mode_local && mode->release) {
    mode->release(mode, w->mode_local);
  }
  run->allocator->free_fn(run->allocator->ctx, w);
  frame->local = NULL;
}

static GLAY_Result start(const GLAY_Box * box, GLAY_Op op, const GLAY_ConstraintSpace * space,
    const GLAY_BreakToken * token, const GLAY_Limits * limits, const GLAY_Allocator * allocator, void ** out,
    GLAY_Error * error) {
  Run run;
  Request root;
  GLAY_DriverInterface iface;
  GLAY_Result r;
  if (!box || !out) {
    fail(error, GLAY_ERR_INVALID, "A run needs a box and somewhere to put the result", NULL);
    return GLAY_ERR_INVALID;
  }
  r = glay_space_check(space, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (op == GLAY_OP_RESUME && (!token || !glay__break_token_of(token, box))) {
    fail(error, GLAY_ERR_INVALID, "Resuming needs the box's own break token", "token");
    return GLAY_ERR_INVALID;
  }
  r = glay_limits_resolve(limits, &run.limits, error);
  if (r != GLAY_OK) {
    return r;
  }
  run.allocator = allocator ? allocator : glay_allocator_default();
  root.space = space;
  root.token = op == GLAY_OP_RESUME ? token : NULL;
  iface.step = run_step;
  iface.release = run_release;
  iface.ctx = &run;
  return glay_drive(&iface, (void *)(uintptr_t)box, op, &root, &run.limits, run.allocator, out, error);
}

GLAY_Result glay_layout(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_Limits * limits,
    const GLAY_Allocator * allocator, GLAY_LayoutResult ** out, GLAY_Error * error) {
  void * r = NULL;
  GLAY_Result status = start(box, GLAY_OP_LAYOUT, space, NULL, limits, allocator, out ? &r : NULL, error);
  if (status == GLAY_OK) {
    *out = (GLAY_LayoutResult *)r;
  }
  return status;
}

GLAY_Result glay_measure(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_Limits * limits,
    const GLAY_Allocator * allocator, GLAY_MeasureResult ** out, GLAY_Error * error) {
  void * r = NULL;
  GLAY_Result status = start(box, GLAY_OP_MEASURE, space, NULL, limits, allocator, out ? &r : NULL, error);
  if (status == GLAY_OK) {
    *out = (GLAY_MeasureResult *)r;
  }
  return status;
}

GLAY_Result glay_resume(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_BreakToken * token,
    const GLAY_Limits * limits, const GLAY_Allocator * allocator, GLAY_LayoutResult ** out, GLAY_Error * error) {
  void * r = NULL;
  GLAY_Result status = start(box, GLAY_OP_RESUME, space, token, limits, allocator, out ? &r : NULL, error);
  if (status == GLAY_OK) {
    *out = (GLAY_LayoutResult *)r;
  }
  return status;
}
