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
 * How a ::GLAY_Error is written: every member at once, so that none is left from a caller's memory. Whatever knows the
 * node, or has another library's error, sets it after.
 */

#ifndef GHOTI_IO_GLAY_ERROR_INTERNAL_H
#define GHOTI_IO_GLAY_ERROR_INTERNAL_H

#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>

#include <string.h>

static inline void glay__error_set(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    memset(error, 0, sizeof *error);
    error->result = result;
    error->message = message;
    error->field = field;
  }
}

#endif // GHOTI_IO_GLAY_ERROR_INTERNAL_H
