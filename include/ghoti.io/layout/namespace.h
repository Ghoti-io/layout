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
#define GLAY_Baselines GHOTIIO_LAYOUT(GLAY_Baselines)
#define GLAY_Box GHOTIIO_LAYOUT(GLAY_Box)
#define GLAY_BoxInit GHOTIIO_LAYOUT(GLAY_BoxInit)
#define GLAY_BoxTree GHOTIIO_LAYOUT(GLAY_BoxTree)
#define GLAY_BreakToken GHOTIIO_LAYOUT(GLAY_BreakToken)
#define GLAY_Change GHOTIIO_LAYOUT(GLAY_Change)
#define GLAY_ConstraintSpace GHOTIIO_LAYOUT(GLAY_ConstraintSpace)
#define GLAY_Dependencies GHOTIIO_LAYOUT(GLAY_Dependencies)
#define GLAY_DriverInterface GHOTIIO_LAYOUT(GLAY_DriverInterface)
#define GLAY_Environment GHOTIIO_LAYOUT(GLAY_Environment)
#define GLAY_Error GHOTIIO_LAYOUT(GLAY_Error)
#define GLAY_Exclusion GHOTIIO_LAYOUT(GLAY_Exclusion)
#define GLAY_ExclusionSide GHOTIIO_LAYOUT(GLAY_ExclusionSide)
#define GLAY_ExclusionSpace GHOTIIO_LAYOUT(GLAY_ExclusionSpace)
#define GLAY_Fragment GHOTIIO_LAYOUT(GLAY_Fragment)
#define GLAY_FragmentBuilder GHOTIIO_LAYOUT(GLAY_FragmentBuilder)
#define GLAY_Fragmentainer GHOTIIO_LAYOUT(GLAY_Fragmentainer)
#define GLAY_FragmentationKind GHOTIIO_LAYOUT(GLAY_FragmentationKind)
#define GLAY_Frame GHOTIIO_LAYOUT(GLAY_Frame)
#define GLAY_LayoutOutputs GHOTIIO_LAYOUT(GLAY_LayoutOutputs)
#define GLAY_LayoutResult GHOTIIO_LAYOUT(GLAY_LayoutResult)
#define GLAY_Limits GHOTIIO_LAYOUT(GLAY_Limits)
#define GLAY_LogicalOffset GHOTIIO_LAYOUT(GLAY_LogicalOffset)
#define GLAY_LogicalRect GHOTIIO_LAYOUT(GLAY_LogicalRect)
#define GLAY_LogicalSize GHOTIIO_LAYOUT(GLAY_LogicalSize)
#define GLAY_MarginStrut GHOTIIO_LAYOUT(GLAY_MarginStrut)
#define GLAY_MarkupReplacedFn GHOTIIO_LAYOUT(GLAY_MarkupReplacedFn)
#define GLAY_MarkupTree GHOTIIO_LAYOUT(GLAY_MarkupTree)
#define GLAY_MarkupTreeOptions GHOTIIO_LAYOUT(GLAY_MarkupTreeOptions)
#define GLAY_MeasureResult GHOTIIO_LAYOUT(GLAY_MeasureResult)
#define GLAY_Mode GHOTIIO_LAYOUT(GLAY_Mode)
#define GLAY_ModeStep GHOTIIO_LAYOUT(GLAY_ModeStep)
#define GLAY_Node GHOTIIO_LAYOUT(GLAY_Node)
#define GLAY_NodeKind GHOTIIO_LAYOUT(GLAY_NodeKind)
#define GLAY_Op GHOTIIO_LAYOUT(GLAY_Op)
#define GLAY_OutOfFlow GHOTIIO_LAYOUT(GLAY_OutOfFlow)
#define GLAY_PhysicalRect GHOTIIO_LAYOUT(GLAY_PhysicalRect)
#define GLAY_PropertyEntry GHOTIIO_LAYOUT(GLAY_PropertyEntry)
#define GLAY_PropertyRole GHOTIIO_LAYOUT(GLAY_PropertyRole)
#define GLAY_Pseudo GHOTIIO_LAYOUT(GLAY_Pseudo)
#define GLAY_Replaced GHOTIIO_LAYOUT(GLAY_Replaced)
#define GLAY_Result GHOTIIO_LAYOUT(GLAY_Result)
#define GLAY_Round GHOTIIO_LAYOUT(GLAY_Round)
#define GLAY_RoundingClass GHOTIIO_LAYOUT(GLAY_RoundingClass)
#define GLAY_SaturationClass GHOTIIO_LAYOUT(GLAY_SaturationClass)
#define GLAY_Size GHOTIIO_LAYOUT(GLAY_Size)
#define GLAY_SizeKind GHOTIIO_LAYOUT(GLAY_SizeKind)
#define GLAY_SpaceField GHOTIIO_LAYOUT(GLAY_SpaceField)
#define GLAY_Step GHOTIIO_LAYOUT(GLAY_Step)
#define GLAY_StepKind GHOTIIO_LAYOUT(GLAY_StepKind)
#define GLAY_StyledCallback GHOTIIO_LAYOUT(GLAY_StyledCallback)
#define GLAY_StyledTree GHOTIIO_LAYOUT(GLAY_StyledTree)
#define GLAY_Unit GHOTIIO_LAYOUT(GLAY_Unit)

/* Public functions. */
#define glay_allocator_default GHOTIIO_LAYOUT(glay_allocator_default)
#define glay_box_anonymous GHOTIIO_LAYOUT(glay_box_anonymous)
#define glay_box_content_version GHOTIIO_LAYOUT(glay_box_content_version)
#define glay_box_first_child GHOTIIO_LAYOUT(glay_box_first_child)
#define glay_box_mode GHOTIIO_LAYOUT(glay_box_mode)
#define glay_box_next_sibling GHOTIIO_LAYOUT(glay_box_next_sibling)
#define glay_box_node GHOTIIO_LAYOUT(glay_box_node)
#define glay_box_parent GHOTIIO_LAYOUT(glay_box_parent)
#define glay_box_pseudo GHOTIIO_LAYOUT(glay_box_pseudo)
#define glay_box_style GHOTIIO_LAYOUT(glay_box_style)
#define glay_box_style_version GHOTIIO_LAYOUT(glay_box_style_version)
#define glay_box_tree_append GHOTIIO_LAYOUT(glay_box_tree_append)
#define glay_box_tree_count GHOTIIO_LAYOUT(glay_box_tree_count)
#define glay_box_tree_create GHOTIIO_LAYOUT(glay_box_tree_create)
#define glay_box_tree_destroy GHOTIIO_LAYOUT(glay_box_tree_destroy)
#define glay_box_tree_root GHOTIIO_LAYOUT(glay_box_tree_root)
#define glay_break_token_box GHOTIIO_LAYOUT(glay_break_token_box)
#define glay_break_token_child GHOTIIO_LAYOUT(glay_break_token_child)
#define glay_break_token_child_count GHOTIIO_LAYOUT(glay_break_token_child_count)
#define glay_break_token_consumed_block_size GHOTIIO_LAYOUT(glay_break_token_consumed_block_size)
#define glay_break_token_create GHOTIIO_LAYOUT(glay_break_token_create)
#define glay_break_token_data GHOTIIO_LAYOUT(glay_break_token_data)
#define glay_break_token_ref GHOTIIO_LAYOUT(glay_break_token_ref)
#define glay_break_token_unref GHOTIIO_LAYOUT(glay_break_token_unref)
#define glay_change_check GHOTIIO_LAYOUT(glay_change_check)
#define glay_context_changed GHOTIIO_LAYOUT(glay_context_changed)
#define glay_context_create GHOTIIO_LAYOUT(glay_context_create)
#define glay_context_destroy GHOTIIO_LAYOUT(glay_context_destroy)
#define glay_context_layout GHOTIIO_LAYOUT(glay_context_layout)
#define glay_context_options_default GHOTIIO_LAYOUT(glay_context_options_default)
#define glay_context_stats GHOTIIO_LAYOUT(glay_context_stats)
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
#define glay_fit_content GHOTIIO_LAYOUT(glay_fit_content)
#define glay_flow_inline_is_horizontal GHOTIIO_LAYOUT(glay_flow_inline_is_horizontal)
#define glay_fragment_baselines GHOTIIO_LAYOUT(glay_fragment_baselines)
#define glay_fragment_box GHOTIIO_LAYOUT(glay_fragment_box)
#define glay_fragment_break_token GHOTIIO_LAYOUT(glay_fragment_break_token)
#define glay_fragment_builder_add_child GHOTIIO_LAYOUT(glay_fragment_builder_add_child)
#define glay_fragment_builder_create GHOTIIO_LAYOUT(glay_fragment_builder_create)
#define glay_fragment_builder_discard GHOTIIO_LAYOUT(glay_fragment_builder_discard)
#define glay_fragment_builder_finish GHOTIIO_LAYOUT(glay_fragment_builder_finish)
#define glay_fragment_builder_set_baselines GHOTIIO_LAYOUT(glay_fragment_builder_set_baselines)
#define glay_fragment_builder_set_break_token GHOTIIO_LAYOUT(glay_fragment_builder_set_break_token)
#define glay_fragment_builder_set_clamped GHOTIIO_LAYOUT(glay_fragment_builder_set_clamped)
#define glay_fragment_builder_set_overflow GHOTIIO_LAYOUT(glay_fragment_builder_set_overflow)
#define glay_fragment_builder_set_size GHOTIIO_LAYOUT(glay_fragment_builder_set_size)
#define glay_fragment_child GHOTIIO_LAYOUT(glay_fragment_child)
#define glay_fragment_child_count GHOTIIO_LAYOUT(glay_fragment_child_count)
#define glay_fragment_child_offset GHOTIIO_LAYOUT(glay_fragment_child_offset)
#define glay_fragment_clamped GHOTIIO_LAYOUT(glay_fragment_clamped)
#define glay_fragment_flow GHOTIIO_LAYOUT(glay_fragment_flow)
#define glay_fragment_overflow GHOTIIO_LAYOUT(glay_fragment_overflow)
#define glay_fragment_ref GHOTIIO_LAYOUT(glay_fragment_ref)
#define glay_fragment_size GHOTIIO_LAYOUT(glay_fragment_size)
#define glay_fragment_size_in GHOTIIO_LAYOUT(glay_fragment_size_in)
#define glay_fragment_unref GHOTIIO_LAYOUT(glay_fragment_unref)
#define glay_layout GHOTIIO_LAYOUT(glay_layout)
#define glay_layout_result_admits GHOTIIO_LAYOUT(glay_layout_result_admits)
#define glay_layout_result_create GHOTIIO_LAYOUT(glay_layout_result_create)
#define glay_layout_result_deps GHOTIIO_LAYOUT(glay_layout_result_deps)
#define glay_layout_result_fragment GHOTIIO_LAYOUT(glay_layout_result_fragment)
#define glay_layout_result_key GHOTIIO_LAYOUT(glay_layout_result_key)
#define glay_layout_result_outputs GHOTIIO_LAYOUT(glay_layout_result_outputs)
#define glay_layout_result_ref GHOTIIO_LAYOUT(glay_layout_result_ref)
#define glay_layout_result_unref GHOTIIO_LAYOUT(glay_layout_result_unref)
#define glay_length_resolve GHOTIIO_LAYOUT(glay_length_resolve)
#define glay_limits_field_count GHOTIIO_LAYOUT(glay_limits_field_count)
#define glay_limits_field_info GHOTIIO_LAYOUT(glay_limits_field_info)
#define glay_limits_resolve GHOTIIO_LAYOUT(glay_limits_resolve)
#define glay_logical_to_physical GHOTIIO_LAYOUT(glay_logical_to_physical)
#define glay_margin_strut_append GHOTIIO_LAYOUT(glay_margin_strut_append)
#define glay_margin_strut_sum GHOTIIO_LAYOUT(glay_margin_strut_sum)
#define glay_markup_tree_create GHOTIIO_LAYOUT(glay_markup_tree_create)
#define glay_markup_tree_destroy GHOTIIO_LAYOUT(glay_markup_tree_destroy)
#define glay_markup_tree_interface GHOTIIO_LAYOUT(glay_markup_tree_interface)
#define glay_markup_tree_last_status GHOTIIO_LAYOUT(glay_markup_tree_last_status)
#define glay_markup_tree_options_default GHOTIIO_LAYOUT(glay_markup_tree_options_default)
#define glay_measure GHOTIIO_LAYOUT(glay_measure)
#define glay_measure_result_admits GHOTIIO_LAYOUT(glay_measure_result_admits)
#define glay_measure_result_clamped GHOTIIO_LAYOUT(glay_measure_result_clamped)
#define glay_measure_result_create GHOTIIO_LAYOUT(glay_measure_result_create)
#define glay_measure_result_deps GHOTIIO_LAYOUT(glay_measure_result_deps)
#define glay_measure_result_key GHOTIIO_LAYOUT(glay_measure_result_key)
#define glay_measure_result_max_content GHOTIIO_LAYOUT(glay_measure_result_max_content)
#define glay_measure_result_min_content GHOTIIO_LAYOUT(glay_measure_result_min_content)
#define glay_measure_result_ref GHOTIIO_LAYOUT(glay_measure_result_ref)
#define glay_measure_result_unref GHOTIIO_LAYOUT(glay_measure_result_unref)
#define glay_property_ledger_at GHOTIIO_LAYOUT(glay_property_ledger_at)
#define glay_property_ledger_count GHOTIIO_LAYOUT(glay_property_ledger_count)
#define glay_property_ledger_find GHOTIIO_LAYOUT(glay_property_ledger_find)
#define glay_refusal_check_count GHOTIIO_LAYOUT(glay_refusal_check_count)
#define glay_refusal_check_create GHOTIIO_LAYOUT(glay_refusal_check_create)
#define glay_refusal_check_destroy GHOTIIO_LAYOUT(glay_refusal_check_destroy)
#define glay_refusal_check_strict GHOTIIO_LAYOUT(glay_refusal_check_strict)
#define glay_refusal_check_style GHOTIIO_LAYOUT(glay_refusal_check_style)
#define glay_refusal_check_tree GHOTIIO_LAYOUT(glay_refusal_check_tree)
#define glay_replaced_check GHOTIIO_LAYOUT(glay_replaced_check)
#define glay_result_from_markup_status GHOTIIO_LAYOUT(glay_result_from_markup_status)
#define glay_result_string GHOTIIO_LAYOUT(glay_result_string)
#define glay_resume GHOTIIO_LAYOUT(glay_resume)
#define glay_space_check GHOTIIO_LAYOUT(glay_space_check)
#define glay_space_field_name GHOTIIO_LAYOUT(glay_space_field_name)
#define glay_space_init GHOTIIO_LAYOUT(glay_space_init)
#define glay_space_size_field GHOTIIO_LAYOUT(glay_space_size_field)
#define glay_step_allocator GHOTIIO_LAYOUT(glay_step_allocator)
#define glay_step_answer_layout GHOTIIO_LAYOUT(glay_step_answer_layout)
#define glay_step_answer_measure GHOTIIO_LAYOUT(glay_step_answer_measure)
#define glay_step_box GHOTIIO_LAYOUT(glay_step_box)
#define glay_step_break_token GHOTIIO_LAYOUT(glay_step_break_token)
#define glay_step_child_layout GHOTIIO_LAYOUT(glay_step_child_layout)
#define glay_step_child_measure GHOTIIO_LAYOUT(glay_step_child_measure)
#define glay_step_layout GHOTIIO_LAYOUT(glay_step_layout)
#define glay_step_limits GHOTIIO_LAYOUT(glay_step_limits)
#define glay_step_local GHOTIIO_LAYOUT(glay_step_local)
#define glay_step_measure GHOTIIO_LAYOUT(glay_step_measure)
#define glay_step_op GHOTIIO_LAYOUT(glay_step_op)
#define glay_step_resume GHOTIIO_LAYOUT(glay_step_resume)
#define glay_step_space GHOTIIO_LAYOUT(glay_step_space)
#define glay_step_state GHOTIIO_LAYOUT(glay_step_state)
#define glay_styled_callback_name GHOTIIO_LAYOUT(glay_styled_callback_name)
#define glay_styled_tree_check GHOTIIO_LAYOUT(glay_styled_tree_check)
#define glay_styled_tree_has GHOTIIO_LAYOUT(glay_styled_tree_has)
#define glay_version_number GHOTIIO_LAYOUT(glay_version_number)
#define glay_version_string GHOTIIO_LAYOUT(glay_version_string)

/// @endcond

#endif // GHOTI_IO_GLAY_NAMESPACE_H
