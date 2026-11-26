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
 * @file core.h
 *
 * Result codes and the version this build reports.
 */

#ifndef GHOTI_IO_GLAY_CORE_H
#define GHOTI_IO_GLAY_CORE_H

#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Result of an operation.
 *
 * Zero is success.  ::GLAY_RESULT_COUNT closes the enum so that a test
 * can check the string table is complete.  This is the vocabulary the Ghoti.io
 * libraries share; no function of this library returns one yet, because none of
 * them can fail.
 */
typedef enum {
  GLAY_OK = 0,          ///< Operation succeeded.
  GLAY_ERR_IO,          ///< I/O error (read/write/seek failed).
  GLAY_ERR_FORMAT,      ///< Unrecognized or invalid format.
  GLAY_ERR_UNSUPPORTED, ///< Feature not supported.
  GLAY_ERR_LIMIT,       ///< Resource or size limit exceeded.
  GLAY_ERR_CORRUPT,     ///< Corrupt or invalid data.
  GLAY_ERR_OOM,         ///< Out of memory.
  GLAY_ERR_INVALID,     ///< Invalid argument.
  GLAY_ERR_INTERNAL,    ///< Internal library error.
  GLAY_RESULT_COUNT     ///< Number of result codes; not itself one.
} GLAY_Result;

/**
 * @brief Convert a result code to a human-readable string.
 *
 * @param result The result code, including a value outside the enum.
 * @return A static description, never NULL; it must not be freed.
 */
GLAY_API const char * glay_result_string(GLAY_Result result);

/**
 * @brief The version of the library that is linked.
 *
 * ::GLAY_VERSION_STRING is the version of the headers a program was
 * compiled against; this is the version of the library it runs with.
 *
 * @return A static string such as "1.2.3", never NULL.
 */
GLAY_API const char * glay_version_string(void);

/**
 * @brief The linked library's version, packed as ::GLAY_MAKE_VERSION.
 *
 * @return The packed version.
 */
GLAY_API unsigned glay_version_number(void);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_CORE_H
