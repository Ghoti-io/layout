/*
 * SPDX-License-Identifier: LGPL-3.0-only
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
 * @file cssom.h
 * The answers layout gives markup's CSSOM (markup's ::GMARK_CSSOM_Layout_Interface, css_cssom_core.h): the resolved
 * values that are used values (CSSOM, "Resolved Values"), and the timelines of scroll-driven animations
 * (Scroll-driven Animations 1). design.md §13 says what each value is.
 *
 * A CSSOM document copies the interface when it is made, so an object of this kind is made first, its interface put in
 * the document's ::GMARK_CSSOM_Config::layout, and each layout given to it afterwards with glay_cssom_set_layout().
 * The element handles of the interface must be the styled tree's nodes: with markup's element adapter and
 * glay_markup_tree_create() they are.
 *
 * **What is answered from.** Every value comes from the last layout given, by element and pseudo-element: an element
 * that had no box in it has the computed value, and one added since has too. A host that answers script lays out and
 * gives the result again before a read that must see a change (a browser "flushes layout" there). Before any layout is
 * given, a used value is ::GMARK_CSS_E_UNSUPPORTED. markup refuses the property asked for alone, so the element's
 * other properties still read. The callbacks run no layout and are safe to call while markup
 * computes a style.
 *
 * **What it keeps.** The layout result given is referenced until the next one; the context, its styled tree and the
 * environment's `view` must outlive the object or the next glay_cssom_set_layout() or glay_cssom_clear_layout(). Not
 * thread safe: one object per CSSOM document, used on that document's thread.
 */

#ifndef GHOTI_IO_GLAY_CSSOM_H
#define GHOTI_IO_GLAY_CSSOM_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/markup/css/css_cssom_core.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The object (the struct is private). */
typedef struct GLAY_CSSOM GLAY_CSSOM;

/** @brief What an object is made with. Start from glay_cssom_options_default(). */
typedef struct GLAY_CSSOMOptions {
  size_t size; ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  const GLAY_Allocator * allocator; ///< NULL: the default.
  /**
   * The caller's part of markup's layout interface, copied: the clock and the transitions, which layout does not have.
   * `is_rendered` (whether the document's browsing context container, if it has one, is being rendered:
   * glay_cssom_element_rendered() of the outer document's object says), `animation_time`, `timeline_version`,
   * `transitions` and `transition_version` are used, each with its `user`; `used_value` and `animation_progress` are
   * layout's and ignored. NULL, or a NULL callback: the document is rendered, and no time or transition is given.
   */
  const GMARK_CSSOM_Layout_Interface * host;
} GLAY_CSSOMOptions;

/** @brief The defaults: `size` set, everything else NULL. */
GLAY_API GLAY_CSSOMOptions glay_cssom_options_default(void);

/**
 * @brief Make an object with no layout.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no options or `out`, a size too small, a host whose size stops before its
 *   callbacks' members); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_cssom_create(const GLAY_CSSOMOptions * options, GLAY_CSSOM ** out, GLAY_Error * error);

/** @brief Free an object. NULL is accepted. The CSSOM document that copied its interface must not be read after. */
GLAY_API void glay_cssom_destroy(GLAY_CSSOM * cssom);

/** @brief The interface to put in ::GMARK_CSSOM_Config::layout, valid for the object's life. NULL for NULL. */
GLAY_API const GMARK_CSSOM_Layout_Interface * glay_cssom_interface(const GLAY_CSSOM * cssom);

/**
 * @brief Give the object the layout its answers come from: `result`, made by `context` in `environment`, replacing the
 * one it had. Reads the styled tree's styles of every element (for the named timelines), and so may be called with the
 * CSSOM document's callbacks answering from the layout before.
 *
 * Elements inside contents a box skips (`content-visibility: hidden`, `auto` while not relevant, a closed `details`)
 * have boxes only in a layout of a context made with ::GLAY_ContextOptions::lay_out_skipped_contents. Without it, a
 * used value of one of them is ::GMARK_CSS_E_UNSUPPORTED, as is one of an element the reporting form refused.
 *
 * On failure the object keeps the layout it had.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no object, context, result or environment); ::GLAY_ERR_OOM; what the styled
 *   tree's callbacks return.
 */
GLAY_API GLAY_Result glay_cssom_set_layout(GLAY_CSSOM * cssom, const GLAY_Context * context,
    const GLAY_LayoutResult * result, const GLAY_Environment * environment, GLAY_Error * error);

/** @brief Forget the layout: used values are unsupported again, and no timeline is found. NULL is accepted. */
GLAY_API void glay_cssom_clear_layout(GLAY_CSSOM * cssom);

/**
 * @brief Say that the view source's answers changed with no new layout: a scroll. The timeline version
 * (::GMARK_CSSOM_Layout_Interface::timeline_version) moves, so styles that read a timeline are computed again. NULL is
 * accepted.
 */
GLAY_API void glay_cssom_scrolled(GLAY_CSSOM * cssom);

/**
 * @brief Whether `element` had a box in the last layout given: whether it "is being rendered" (HTML), which is what a
 * nested document asks of its container. False for NULL or with no layout.
 */
GLAY_API bool glay_cssom_element_rendered(const GLAY_CSSOM * cssom, GLAY_Node element);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_CSSOM_H
