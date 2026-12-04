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
 * @file namespace.h
 *
 * Maps every public name of this library into its version namespace.
 *
 * Kept in one file rather than beside each declaration: a type rename has to
 * be in effect before any struct tag that uses the name, and an internal
 * header may define such a tag without including the public header that
 * declares the typedef.
 *
 * `make check-symbols` fails if an exported symbol is missing from this list.
 */

#ifndef GHOTI_IO_GLAY_NAMESPACE_H
#define GHOTI_IO_GLAY_NAMESPACE_H

#include <ghoti.io/layout/libver.h>

/// @cond HIDDEN_SYMBOLS

/* Public types. */
#define GLAY_Allocator GHOTIIO_LAYOUT(GLAY_Allocator)
#define GLAY_DriverInterface GHOTIIO_LAYOUT(GLAY_DriverInterface)
#define GLAY_Error GHOTIIO_LAYOUT(GLAY_Error)
#define GLAY_Frame GHOTIIO_LAYOUT(GLAY_Frame)
#define GLAY_Op GHOTIIO_LAYOUT(GLAY_Op)
#define GLAY_Step GHOTIIO_LAYOUT(GLAY_Step)
#define GLAY_StepKind GHOTIIO_LAYOUT(GLAY_StepKind)
#define GLAY_Limits GHOTIIO_LAYOUT(GLAY_Limits)
#define GLAY_Result GHOTIIO_LAYOUT(GLAY_Result)
#define GLAY_Round GHOTIIO_LAYOUT(GLAY_Round)
#define GLAY_Unit GHOTIIO_LAYOUT(GLAY_Unit)

/* Public functions. */
#define glay_allocator_default GHOTIIO_LAYOUT(glay_allocator_default)
#define glay_drive GHOTIIO_LAYOUT(glay_drive)
#define glay_limits_field_count GHOTIIO_LAYOUT(glay_limits_field_count)
#define glay_limits_field_info GHOTIIO_LAYOUT(glay_limits_field_info)
#define glay_limits_resolve GHOTIIO_LAYOUT(glay_limits_resolve)
#define glay_result_string GHOTIIO_LAYOUT(glay_result_string)
#define glay_version_number GHOTIIO_LAYOUT(glay_version_number)
#define glay_version_string GHOTIIO_LAYOUT(glay_version_string)

/// @endcond

#endif // GHOTI_IO_GLAY_NAMESPACE_H
