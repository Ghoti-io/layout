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
 * @file run.h
 *
 * Running layout modes on the explicit stack (design.md §7, §3): the mode table, what a mode
 * sees at each step, and the three entry points.
 *
 * A mode is a resumable state machine. At each step it reads its box, the operation, the
 * constraint space (and, to resume, the break token), its own `state` and `local`, and the
 * answer to the child call it made last; then it either **asks** for a child to be measured,
 * laid out or resumed (glay_step_measure(), glay_step_layout(), glay_step_resume()) or
 * **answers** (glay_step_answer_layout(), glay_step_answer_measure()). It never calls a
 * mode itself, so the C stack does not grow with the tree.
 *
 * **The run holds every mode to the contract, at every step**, and a breach ends the run
 * with ::GLAY_ERR_INTERNAL naming it: an answer of the wrong kind for the operation, a
 * layout answer whose fragment is not the box's, a request with an invalid space, a resume
 * without a break token for that child, a step that neither asks nor answers, or an answer
 * given while the mode's `local` is still held. A dependency report that does not hold
 * its space was refused when the result was made (fragment.h).
 *
 * **Ownership.** The answer a mode reads is borrowed for that one step: a mode that keeps
 * it (a parent keeping its child's fragment) takes its own reference. A space or break
 * token a mode passes in a request must stay alive until the answer comes back (keep it in
 * `local`). A mode frees `local` before it answers; when a run fails, the mode's
 * `release` is called for every `local` still held.
 */

#ifndef GHOTI_IO_GLAY_RUN_H
#define GHOTI_IO_GLAY_RUN_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/driver.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief One step of a mode: what it reads and, through the glay_step_* calls, what it does next. */
typedef struct GLAY_ModeStep GLAY_ModeStep;

/** @brief A layout mode's operations (design.md §7). */
struct GLAY_Mode {
  const char * name; ///< A static name, used in errors and refusals ("block", "flex").
  /** Run one step; ::GLAY_OK once it has asked or answered through `step`, or an error that ends the run. */
  GLAY_Result (*step)(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error);
  /** Free a `local` the mode still held when a run failed (optional when the mode never sets one). */
  void (*release)(const GLAY_Mode * mode, void * local);
  void * ctx; ///< The mode's own data.
};

/* ---- what a mode reads ---- */

GLAY_API const GLAY_Box * glay_step_box(const GLAY_ModeStep * step);
GLAY_API GLAY_Op glay_step_op(const GLAY_ModeStep * step);
GLAY_API const GLAY_ConstraintSpace * glay_step_space(const GLAY_ModeStep * step);
/** @brief The break token to resume from, for ::GLAY_OP_RESUME; NULL otherwise. */
GLAY_API const GLAY_BreakToken * glay_step_break_token(const GLAY_ModeStep * step);
/** @brief The mode's program counter: 0 on entry, whatever the mode sets after. */
GLAY_API uint32_t * glay_step_state(GLAY_ModeStep * step);
/** @brief The mode's scratch: NULL on entry; the mode frees it before it answers. */
GLAY_API void ** glay_step_local(GLAY_ModeStep * step);
/** @brief The answer to the last layout or resume the mode asked for, borrowed for this step; NULL otherwise. */
GLAY_API const GLAY_LayoutResult * glay_step_child_layout(const GLAY_ModeStep * step);
/** @brief The answer to the last measure the mode asked for, borrowed for this step; NULL otherwise. */
GLAY_API const GLAY_MeasureResult * glay_step_child_measure(const GLAY_ModeStep * step);
/** @brief The run's allocator, for the results and scratch the mode makes. */
GLAY_API const GLAY_Allocator * glay_step_allocator(const GLAY_ModeStep * step);
/** @brief The run's resolved limits. */
GLAY_API const GLAY_Limits * glay_step_limits(const GLAY_ModeStep * step);

/* ---- what a mode does next (exactly one per step) ---- */

/** @brief Ask for `child` to be measured for `space`. */
GLAY_API void glay_step_measure(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space);
/** @brief Ask for `child` to be laid out for `space`. */
GLAY_API void glay_step_layout(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space);
/** @brief Ask for `child` to be resumed from `token` (made for `child`) in `space`. */
GLAY_API void glay_step_resume(GLAY_ModeStep * step, const GLAY_Box * child, const GLAY_ConstraintSpace * space,
    const GLAY_BreakToken * token);
/** @brief Answer a layout or resume; the run takes over the reference the mode passes. */
GLAY_API void glay_step_answer_layout(GLAY_ModeStep * step, GLAY_LayoutResult * result);
/** @brief Answer a measure; the run takes over the reference the mode passes. */
GLAY_API void glay_step_answer_measure(GLAY_ModeStep * step, GLAY_MeasureResult * result);

/* ---- entry points ---- */

/**
 * @brief Lay `box` and everything it asks for out for `space`.
 *
 * @return ::GLAY_OK with `*out` holding one reference; ::GLAY_ERR_INVALID (a missing argument, a
 *   space glay_space_check() refuses, limits above their maxima);
 *   ::GLAY_ERR_LIMIT (`max_depth`); ::GLAY_ERR_OOM; ::GLAY_ERR_INTERNAL for a mode that broke the
 *   contract; or what a mode returned (::GLAY_ERR_UNSUPPORTED for a refusal, naming the feature
 *   in `error->field`). On failure nothing is left allocated.
 */
GLAY_API GLAY_Result glay_layout(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_Limits * limits,
    const GLAY_Allocator * allocator, GLAY_LayoutResult ** out, GLAY_Error * error);

/** @brief Measure `box` for `space`; as glay_layout(). */
GLAY_API GLAY_Result glay_measure(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_Limits * limits,
    const GLAY_Allocator * allocator, GLAY_MeasureResult ** out, GLAY_Error * error);

/**
 * @brief Resume `box` from `token` in `space`; as glay_layout(), and `token` must be `box`'s.
 *
 * A token is of its box as that was when the token was made. After a change of the box or of anything below it (its boxes made
 * again, or its style changed) the token is refused with ::GLAY_ERR_INVALID, wherever the new box is in memory: the box is
 * then laid out from its start. So is every token of a context's boxes between glay_context_changed() and the next layout of
 * the context, unless only the environment changed.
 *
 * Give the allocator of the box's context. With any other the answer is the same, but a paragraph that goes on over n
 * fragmentainers is made anew for each of them, and the work grows with n times its text.
 */
GLAY_API GLAY_Result glay_resume(const GLAY_Box * box, const GLAY_ConstraintSpace * space, const GLAY_BreakToken * token,
    const GLAY_Limits * limits, const GLAY_Allocator * allocator, GLAY_LayoutResult ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_RUN_H
