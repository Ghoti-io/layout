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
 * @file driver.h
 *
 * The explicit stack that runs every layout mode.
 *
 * A mode is a resumable state machine. It never calls another mode, or itself, on the C
 * stack: when it needs a child measured or laid out it **returns a request**, and the
 * driver pushes a frame on a heap stack, runs the child, and hands the answer back to the
 * parent's next step. So the C stack's depth does not grow with the tree's, and the depth
 * a hostile tree can reach is a limit (::GLAY_Limits::max_depth) with its own error.
 *
 * The driver knows no mode by name and no box type: a node, a constraint space and a
 * result are opaque pointers until the box and fragment trees give them a type, and one
 * step function (the caller's) picks the mode for a node.
 */

#ifndef GHOTI_IO_GLAY_DRIVER_H
#define GHOTI_IO_GLAY_DRIVER_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What a frame is asked to do. The fourth operation, `report`, is an output of the others. */
typedef enum GLAY_Op {
  GLAY_OP_MEASURE = 0, ///< Intrinsic min-content, max-content and fit-content contributions.
  GLAY_OP_LAYOUT,      ///< Place the children for a constraint space.
  GLAY_OP_RESUME       ///< Continue a layout from a break token.
} GLAY_Op;

/**
 * @brief One activation of a mode: a node, an operation, and the mode's own progress.
 *
 * A mode owns `state` and `local`; the driver sets them to 0 and NULL on entry and
 * never reads them, except that it passes every live frame to the interface's `release`
 * when a run ends in an error.
 */
typedef struct GLAY_Frame {
  void * node;        ///< The box being worked on.
  GLAY_Op op;         ///< What it is asked to do.
  const void * space; ///< The constraint space (or break token) the call was made with.
  uint32_t state;     ///< The mode's program counter: 0 on entry, whatever the mode sets after.
  void * local;       ///< The mode's scratch, NULL on entry. The mode frees it before it returns ::GLAY_STEP_DONE.
  void * answer;      ///< The result of the child call this frame last made; NULL on entry.
} GLAY_Frame;

/** @brief What a step asks the driver to do next. */
typedef enum GLAY_StepKind {
  GLAY_STEP_DONE = 0, ///< This frame is finished; `result` is its answer.
  GLAY_STEP_CALL      ///< Run `node` with `op` and `space` first, then step this frame again with the answer.
} GLAY_StepKind;

/** @brief A step's answer. */
typedef struct GLAY_Step {
  GLAY_StepKind kind;
  void * result;      ///< For ::GLAY_STEP_DONE.
  void * node;        ///< For ::GLAY_STEP_CALL.
  GLAY_Op op;         ///< For ::GLAY_STEP_CALL.
  const void * space; ///< For ::GLAY_STEP_CALL.
} GLAY_Step;

/**
 * @brief The caller's modes, behind one function.
 *
 * `step` runs one frame until it needs a child or is finished, writing `out`; it returns
 * ::GLAY_OK, or an error, which ends the run. `release` (optional) is called for every
 * live frame when a run ends in an error, so a mode's `local` is freed on the failure path
 * as on the success one; it must accept a `local` of NULL. A mode that never sets `local`
 * passes NULL.
 */
typedef struct GLAY_DriverInterface {
  GLAY_Result (*step)(void * ctx, GLAY_Frame * frame, GLAY_Step * out, GLAY_Error * error);
  void (*release)(void * ctx, GLAY_Frame * frame);
  void * ctx;
} GLAY_DriverInterface;

/**
 * @brief Run `op` on `node` and everything it asks for, on a heap stack.
 *
 * @param modes The step function. Required.
 * @param node The root box.
 * @param op The root operation.
 * @param space The root constraint space.
 * @param limits Resource limits (resolved here; NULL for the defaults). A call that would make the
 *   stack deeper than ::GLAY_Limits::max_depth fails with ::GLAY_ERR_LIMIT.
 * @param allocator The allocator for the stack, or NULL for the default.
 * @param result Receives the root's result. Required.
 * @param error Receives the detail of a failure, or NULL.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a missing step function or result, or limits above their
 *   maxima), ::GLAY_ERR_LIMIT, ::GLAY_ERR_OOM, or what a step returned. On failure `release` has been
 *   called for every live frame and the stack is freed.
 */
GLAY_API GLAY_Result glay_drive(const GLAY_DriverInterface * modes, void * node, GLAY_Op op, const void * space,
    const GLAY_Limits * limits, const GLAY_Allocator * allocator, void ** result, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_DRIVER_H
