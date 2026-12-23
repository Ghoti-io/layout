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
 * @file refusal.h
 *
 * Which unbuilt properties a style uses (design.md §9): the report that keeps a layout from quietly ignoring a
 * property it does not implement.
 *
 * A property is **refused** in a style when the property ledger gives it to layout or to layout-inline
 * (::GLAY_PROPERTY_LAYOUT, ::GLAY_PROPERTY_INLINE), it is not an alias, it is not implemented, and the style's
 * computed value for it is not the property's initial value, as markup decides that
 * (gmark_css_computed_is_initial_status(): what `property: initial` computes to in the style's own context, compared
 * as computed values are written). A paint or none property is never refused here. An alias is never asked: its
 * target is. A logical property and the physical one that shares its slot are both asked, so one declaration can
 * name both.
 *
 * Markup's answer is never guessed at. Markup computes a value for every longhand of its pin; a failure of markup's
 * (out of memory, a style from another registry, a property markup has no value for) fails the call, naming the
 * property.
 *
 * Reporting is the caller's choice. The non-strict form calls back once per refused property and goes on; a
 * callback that returns false stops it, which is how the strict form fails on the first.
 */

#ifndef GHOTI_IO_GLAY_REFUSAL_H
#define GHOTI_IO_GLAY_REFUSAL_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/ledger.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_registry.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The properties to ask of a style, resolved once against a registry (the struct is private). Read only once made. */
typedef struct GLAY_RefusalCheck GLAY_RefusalCheck;

/**
 * @brief Make a check for the styles of `registry`'s contexts.
 *
 * Every property the ledger would refuse is looked up in `registry` by name.
 *
 * @param registry The registry the styles are computed with. It outlives the check.
 * @param allocator NULL: the default.
 * @param out Receives the check.
 * @param error Names the problem, or NULL.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no registry or `out`, naming it); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_refusal_check_create(const GMARK_CSS_Registry * registry, const GLAY_Allocator * allocator,
    GLAY_RefusalCheck ** out, GLAY_Error * error);

/** @brief Free a check. NULL is accepted. */
GLAY_API void glay_refusal_check_destroy(GLAY_RefusalCheck * check);

/** @brief How many properties the check asks of each style (the ledger's unimplemented layout and inline longhands). 0 for NULL. */
GLAY_API size_t glay_refusal_check_count(const GLAY_RefusalCheck * check);

/** @brief Called once per refused property of a style, in the ledger's order. Return false to stop. */
typedef bool (*GLAY_RefusalFn)(void * user, const GLAY_PropertyEntry * property);

/**
 * @brief Ask every property of the check of `style`, calling `fn` for each one refused.
 *
 * @param check The check.
 * @param style A style computed with the check's registry.
 * @param fn Called per refusal; NULL counts only.
 * @param user Passed to `fn`.
 * @param refused Receives the number of refusals found (those reported, the one that stopped the call included);
 *   NULL is accepted. Written on ::GLAY_OK.
 * @param error Names the problem, or NULL.
 * @return ::GLAY_OK (also when `fn` stopped the call); ::GLAY_ERR_INVALID (no check or style); otherwise markup's
 *   failure for one property, with `field` naming it: ::GLAY_ERR_OOM, ::GLAY_ERR_INVALID (a style from another
 *   registry), ::GLAY_ERR_INTERNAL (markup has no value for the property, which its pin does not allow, or another
 *   status), through glay_result_from_markup_status() otherwise.
 */
GLAY_API GLAY_Result glay_refusal_check_style(const GLAY_RefusalCheck * check, const GMARK_CSS_Computed_Style * style,
    GLAY_RefusalFn fn, void * user, size_t * refused, GLAY_Error * error);

/**
 * @brief The strict form: fail on the first refused property of `style`.
 *
 * @return ::GLAY_OK when `style` has no refused property; ::GLAY_ERR_UNSUPPORTED with `field` naming the first
 *   refused property in the ledger's order; or what glay_refusal_check_style() returns.
 */
GLAY_API GLAY_Result glay_refusal_check_strict(const GLAY_RefusalCheck * check, const GMARK_CSS_Computed_Style * style,
    GLAY_Error * error);

/** @brief Called once per refused property of a node's style or of one of its pseudo-elements'. Return false to stop. */
typedef bool (*GLAY_TreeRefusalFn)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GLAY_PropertyEntry * property);

/**
 * @brief Ask the style of every element of a styled tree, and of each pseudo-element it originates, in tree order.
 *
 * The walk asks every element under the root, those under an element whose box would not be generated included:
 * which elements generate boxes is box generation's to say, and `display` is itself refused until box generation is
 * built. Of the pseudo-elements it asks ::before and ::after when their `content` is not none (otherwise they make
 * no box: CSS Generated Content 3, `content: none`), ::backdrop of the elements of the tree's top layer, and for the
 * root also ::first-letter and ::first-line where the tree gives them a style (the root
 * is a block container while its display, blockified, is still initial). Otherwise ::marker, ::first-letter and
 * ::first-line are not asked: they are made only for a list item or a block container, which a display that is not
 * initial makes, and that display is itself refused. Box generation asks each where it makes it. Each style is released after it is asked. The walk keeps no stack
 * of its own and does not recurse.
 *
 * @param check The check, made with the registry the tree's styles are computed with.
 * @param tree The styled tree; it passes glay_styled_tree_check().
 * @param fn Called per refusal; NULL counts only.
 * @param user Passed to `fn`.
 * @param refused Receives the number of refusals found; NULL is accepted. Written on ::GLAY_OK.
 * @param error Names the problem, or NULL.
 * @return ::GLAY_OK (also when `fn` stopped the walk); ::GLAY_ERR_INVALID (no check), what glay_styled_tree_check()
 *   returns for the tree, what the tree's callbacks return (a node of a kind that is not one, field `kind`), or what
 *   glay_refusal_check_style() returns.
 */
GLAY_API GLAY_Result glay_refusal_check_tree(const GLAY_RefusalCheck * check, const GLAY_StyledTree * tree,
    GLAY_TreeRefusalFn fn, void * user, size_t * refused, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_REFUSAL_H
