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
#define GLAY_ConstraintSpace GHOTIIO_LAYOUT(GLAY_ConstraintSpace)
#define GLAY_Dependencies GHOTIIO_LAYOUT(GLAY_Dependencies)
#define GLAY_DriverInterface GHOTIIO_LAYOUT(GLAY_DriverInterface)
#define GLAY_Environment GHOTIIO_LAYOUT(GLAY_Environment)
#define GLAY_Error GHOTIIO_LAYOUT(GLAY_Error)
#define GLAY_Exclusion GHOTIIO_LAYOUT(GLAY_Exclusion)
#define GLAY_ExclusionSide GHOTIIO_LAYOUT(GLAY_ExclusionSide)
#define GLAY_ExclusionSpace GHOTIIO_LAYOUT(GLAY_ExclusionSpace)
#define GLAY_Fragmentainer GHOTIIO_LAYOUT(GLAY_Fragmentainer)
#define GLAY_FragmentationKind GHOTIIO_LAYOUT(GLAY_FragmentationKind)
#define GLAY_Frame GHOTIIO_LAYOUT(GLAY_Frame)
#define GLAY_Limits GHOTIIO_LAYOUT(GLAY_Limits)
#define GLAY_LogicalOffset GHOTIIO_LAYOUT(GLAY_LogicalOffset)
#define GLAY_LogicalRect GHOTIIO_LAYOUT(GLAY_LogicalRect)
#define GLAY_LogicalSize GHOTIIO_LAYOUT(GLAY_LogicalSize)
#define GLAY_MarginStrut GHOTIIO_LAYOUT(GLAY_MarginStrut)
#define GLAY_Op GHOTIIO_LAYOUT(GLAY_Op)
#define GLAY_PhysicalRect GHOTIIO_LAYOUT(GLAY_PhysicalRect)
#define GLAY_Result GHOTIIO_LAYOUT(GLAY_Result)
#define GLAY_Round GHOTIIO_LAYOUT(GLAY_Round)
#define GLAY_Size GHOTIIO_LAYOUT(GLAY_Size)
#define GLAY_SizeKind GHOTIIO_LAYOUT(GLAY_SizeKind)
#define GLAY_SpaceField GHOTIIO_LAYOUT(GLAY_SpaceField)
#define GLAY_Step GHOTIIO_LAYOUT(GLAY_Step)
#define GLAY_StepKind GHOTIIO_LAYOUT(GLAY_StepKind)
#define GLAY_Unit GHOTIIO_LAYOUT(GLAY_Unit)

/* Public functions. */
#define glay_allocator_default GHOTIIO_LAYOUT(glay_allocator_default)
#define glay_deps_admits GHOTIIO_LAYOUT(glay_deps_admits)
#define glay_deps_check GHOTIIO_LAYOUT(glay_deps_check)
#define glay_deps_exact GHOTIIO_LAYOUT(glay_deps_exact)
#define glay_deps_has GHOTIIO_LAYOUT(glay_deps_has)
#define glay_deps_init GHOTIIO_LAYOUT(glay_deps_init)
#define glay_deps_merge GHOTIIO_LAYOUT(glay_deps_merge)
#define glay_deps_range GHOTIIO_LAYOUT(glay_deps_range)
#define glay_drive GHOTIIO_LAYOUT(glay_drive)
#define glay_environment_equal GHOTIIO_LAYOUT(glay_environment_equal)
#define glay_exclusions_at GHOTIIO_LAYOUT(glay_exclusions_at)
#define glay_exclusions_count GHOTIIO_LAYOUT(glay_exclusions_count)
#define glay_exclusions_create GHOTIIO_LAYOUT(glay_exclusions_create)
#define glay_exclusions_equal GHOTIIO_LAYOUT(glay_exclusions_equal)
#define glay_exclusions_ref GHOTIIO_LAYOUT(glay_exclusions_ref)
#define glay_exclusions_unref GHOTIIO_LAYOUT(glay_exclusions_unref)
#define glay_flow_inline_is_horizontal GHOTIIO_LAYOUT(glay_flow_inline_is_horizontal)
#define glay_limits_field_count GHOTIIO_LAYOUT(glay_limits_field_count)
#define glay_limits_field_info GHOTIIO_LAYOUT(glay_limits_field_info)
#define glay_limits_resolve GHOTIIO_LAYOUT(glay_limits_resolve)
#define glay_logical_to_physical GHOTIIO_LAYOUT(glay_logical_to_physical)
#define glay_margin_strut_append GHOTIIO_LAYOUT(glay_margin_strut_append)
#define glay_margin_strut_sum GHOTIIO_LAYOUT(glay_margin_strut_sum)
#define glay_result_string GHOTIIO_LAYOUT(glay_result_string)
#define glay_space_check GHOTIIO_LAYOUT(glay_space_check)
#define glay_space_field_name GHOTIIO_LAYOUT(glay_space_field_name)
#define glay_space_init GHOTIIO_LAYOUT(glay_space_init)
#define glay_space_size_field GHOTIIO_LAYOUT(glay_space_size_field)
#define glay_version_number GHOTIIO_LAYOUT(glay_version_number)
#define glay_version_string GHOTIIO_LAYOUT(glay_version_string)

/// @endcond

#endif // GHOTI_IO_GLAY_NAMESPACE_H
