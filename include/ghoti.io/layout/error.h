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
 * @file error.h
 *
 * What a failing call says beyond its result code.
 */

#ifndef GHOTI_IO_GLAY_ERROR_H
#define GHOTI_IO_GLAY_ERROR_H

#include <ghoti.io/layout-inline/core.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief The detail of a failure. A function that takes one writes every member on failure and
 * leaves it alone on success; NULL records nothing.
 */
typedef struct GLAY_Error {
  GLAY_Result result;   ///< The code the function returned.
  const char * message; ///< A static sentence, never NULL once written.
  const char * field;   ///< A static name of the option, limit or property concerned, or NULL.
  /**
   * The node of the caller's tree (a GLAY_Node) the failure is about, or NULL where it is about none: the element of
   * the refused property, or the node being laid out or boxed when the failure happened.
   */
  const void * node;
  /**
   * When the failure began in a call into layout-inline, that library's own error, with its offset in the paragraph's
   * text, its glyph and font's diagnostic; otherwise its result is ::GLAYINLINE_OK.
   */
  GLAYINLINE_Error layout_inline;
} GLAY_Error;

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_ERROR_H
