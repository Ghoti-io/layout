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
 * @file context.h
 *
 * The layout context: the entry point that lays out a styled tree (design.md §12).
 *
 * A context is made over a ::GLAY_StyledTree. glay_context_layout() generates the box tree from the tree's
 * styles, lays it out in the initial containing block the caller's environment describes, and returns the
 * layout result of that block, whose one child (when the root generates a box) is the root element's
 * fragment. The context keeps the box tree and each box's last layout result between calls, so a later
 * call reuses every result whose dependency report still holds (design.md §4). The caller says what changed
 * in between (glay_context_changed()); a change the context is not told of is never seen.
 *
 * **What is not built is refused by name.** A property the ledger refuses (refusal.h), a `display` value, a
 * kind of content or a flow a later step builds is a refusal: a ::GLAY_Refusal naming the element, the
 * feature and the Build Order step that owns it. The strict form fails the layout on the first, with
 * ::GLAY_ERR_UNSUPPORTED and the feature in ::GLAY_Error::field. The reporting form calls back once per
 * refusal and lays out the rest, in a way that is defined for each kind: an element whose box cannot be
 * generated generates none (its subtree is neither laid out nor asked); a refused property is laid out as
 * if it had its initial value; refused content (text, until inline layout) is laid out as if absent, and a
 * refused item of generated content is absent from its box's text (glay_box_text()); a list item's marker box is
 * generated, with its text, and laid out as if absent. A refused element and its subtree change no counter. The
 * reporting form's output is never a conforming layout when it reported anything.
 *
 * **Lifetimes.** The result's fragments name boxes (glay_fragment_box()), which belong to the context: a box
 * pointer is valid until the context is destroyed or until a later glay_context_layout() rebuilds the box
 * tree (after a structural change). The fragments themselves are reference-counted and outlive both.
 *
 * A context is single threaded and is not re-entered from the tree's callbacks.
 */

#ifndef GHOTI_IO_GLAY_CONTEXT_H
#define GHOTI_IO_GLAY_CONTEXT_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/markup/css/css_registry.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A layout context (the struct is private). */
typedef struct GLAY_Context GLAY_Context;

/** @brief One refusal: what is not built, where, and which step builds it. Every string is static. */
typedef struct GLAY_Refusal {
  GLAY_Node node;      ///< The element (for text, the text node) the refusal is about; NULL for the document's mode.
  GLAY_Pseudo pseudo;  ///< The pseudo-element, or ::GLAY_PSEUDO_NONE.
  const char * feature; ///< What is refused: a property's name (`float`), or a feature (`display: inline`, `inline content`).
  const char * step;   ///< The Build Order step that builds it (`3.3`, `7`), or `?` for one no step owns yet.
} GLAY_Refusal;

/** @brief The reporting form's callback: called once per refusal, in tree order. */
typedef void (*GLAY_RefusedFn)(void * user, const GLAY_Refusal * refusal);

/**
 * @brief The document's mode (the HTML Standard's "document mode"), which the quirks of the Quirks Mode Standard
 * read. A tree that is not an HTML document is in no-quirks mode.
 */
typedef enum GLAY_DocumentMode {
  GLAY_DOCUMENT_NO_QUIRKS = 0, ///< The default.
  GLAY_DOCUMENT_LIMITED_QUIRKS, ///< Its quirks, the line height calculation quirk and the blocks ignore line-height quirk, act on inline content only, which is refused until inline layout (step 3.3) builds them with it.
  GLAY_DOCUMENT_QUIRKS          ///< The block quirks (the html element fills the viewport, the body element fills the html element, the percentage height calculation quirk) are applied; its line quirks act on inline content and its table quirks on tables, each refused until built. Needs the tree's `html_name`.
} GLAY_DocumentMode;

/** @brief What a context is made with. Start from glay_context_options_default(). */
typedef struct GLAY_ContextOptions {
  size_t size;                        ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  const GLAY_StyledTree * tree;       ///< The styled tree. Required; it passes glay_styled_tree_check() and outlives the context.
  const GMARK_CSS_Registry * registry; ///< The registry the tree's styles are computed with. Required; it outlives the context.
  bool strict;                        ///< True (the default): the first refusal fails the layout. False: each is reported to `refused`.
  GLAY_RefusedFn refused;             ///< The reporting form's callback; required when `strict` is false, ignored otherwise.
  void * refused_user;                ///< Passed to `refused`.
  const GLAY_Limits * limits;         ///< Resolved when the context is made (NULL: the defaults).
  const GLAY_Allocator * allocator;   ///< NULL: the default.
  GLAY_DocumentMode mode;             ///< The document's mode.
} GLAY_ContextOptions;

/** @brief The defaults: `size` set, `strict` true, everything else NULL. */
GLAY_API GLAY_ContextOptions glay_context_options_default(void);

/**
 * @brief Make a context.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID naming the field (no options or `out`, a size too small, no tree or
 *   registry, the reporting form with no callback, limits above their maxima, a mode outside the enumeration);
 *   what glay_styled_tree_check() returns for the tree; ::GLAY_ERR_UNSUPPORTED naming `html_name` (quirks mode, and
 *   the tree has no `html_name`); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_context_create(const GLAY_ContextOptions * options, GLAY_Context ** out, GLAY_Error * error);

/** @brief Free a context, its box tree and its cached results. NULL is accepted. */
GLAY_API void glay_context_destroy(GLAY_Context * context);

/**
 * @brief Tell the context what changed in the tree since its last layout.
 *
 * Each change is checked (glay_change_check()). A change of a node's style or text, or of a replaced
 * element's content, drops the cached results of the boxes it reaches and of their ancestors. A change of a
 * child list, or of a style in a way that changes which boxes are generated, rebuilds the box tree at the
 * next layout. An environment change drops nothing: a cached result that read the environment is checked
 * against the new one when it is next asked. Nothing is laid out here.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no context, NULL changes with a count, or a change glay_change_check()
 *   refuses, which leaves the context as it was before the call).
 */
GLAY_API GLAY_Result glay_context_changed(GLAY_Context * context, const GLAY_Change * changes, size_t count,
    GLAY_Error * error);

/**
 * @brief Lay the tree out in the initial containing block of `environment`.
 *
 * The initial containing block is the environment's viewport (`viewport_width` by `viewport_height`); its
 * writing mode is the principal writing mode: the root element's, or, for an HTML document, its `body`'s (CSS Writing
 * Modes 4, 8). `*out` receives the initial containing block's layout result with one
 * reference: its fragment's box is the block's own anonymous box (no node), its size is the viewport's, and
 * the root element's fragment is its one child, unless the root generates no box.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no context, environment or `out`; a negative viewport size);
 *   ::GLAY_ERR_UNSUPPORTED (the strict form: the first refusal, its feature in `error->field`);
 *   ::GLAY_ERR_LIMIT (`max_boxes`, `max_depth`); ::GLAY_ERR_OOM; what the tree's callbacks return. On failure
 *   `*out` is untouched, and the next call starts again from the tree.
 */
GLAY_API GLAY_Result glay_context_layout(GLAY_Context * context, const GLAY_Environment * environment,
    GLAY_LayoutResult ** out, GLAY_Error * error);

/** @brief What the context has done, for tests and tools: every count since the context was made. */
typedef struct GLAY_ContextStats {
  uint64_t box_builds;   ///< Times the box tree was generated from the styled tree.
  uint64_t layouts;      ///< Layouts a mode computed (a box laid out, not taken from the cache).
  uint64_t cache_hits;   ///< Layouts answered from a box's cached result.
} GLAY_ContextStats;

/** @brief The context's counts. Zeroes for NULL. */
GLAY_API GLAY_ContextStats glay_context_stats(const GLAY_Context * context);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_CONTEXT_H
