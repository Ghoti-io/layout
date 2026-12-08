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
 * @file styled.h
 *
 * The styled tree: what a layout reads, as a table of callbacks over the caller's own tree (design.md §10).
 *
 * Layout never owns, copies or walks a tree except through a ::GLAY_StyledTree. A node is an opaque
 * ::GLAY_Node; NULL is "no node". The tree is the **flat tree** (a shadow host's children are its shadow
 * tree's, a slot's are the nodes assigned to it), and it holds only elements and text: a comment, a
 * processing instruction or a doctype is not a node here. `display: contents` and `display: none` are a
 * style's, not the tree's, so an element with either is still a node.
 *
 * A computed style always comes from markup, as a ::GMARK_CSS_Computed_Style: layout derives no style of
 * its own. A pseudo-element has no node; its style is asked of its originating element with a
 * ::GLAY_Pseudo, and the box made for it carries that element as its node (box.h).
 *
 * The table's first field is its own size, so a caller built against an older header passes a smaller table
 * and one built against a newer header a larger one: a callback outside the size given is the same as a
 * NULL one. A callback the layout needs and the table lacks is never worked around: the call fails with
 * ::GLAY_ERR_UNSUPPORTED naming it (::GLAY_Error::field).
 *
 * **Change notification is part of the interface.** When a node's style, text, children or replaced content
 * changes, or the environment does, the caller says which and why (::GLAY_Change). An attribute or state
 * change reaches layout only as the style or structure change it causes; deriving that is the caller's
 * (markup's, for its own tree). The call that takes changes belongs to the layout context and its result
 * cache, which come with block and inline layout; ::glay_change_check() is the contract they are held to.
 *
 * Callbacks are called on the caller's thread, from inside the layout call, and must not call into the same
 * layout.
 */

#ifndef GHOTI_IO_GLAY_STYLED_H
#define GHOTI_IO_GLAY_STYLED_H

#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_counter_style.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A node of the caller's tree. Opaque to layout; NULL is none. */
typedef const void * GLAY_Node;

/** @brief What a node is. */
typedef enum GLAY_NodeKind {
  GLAY_NODE_ELEMENT = 1, ///< An element: it has a computed style and may have children.
  GLAY_NODE_TEXT         ///< A text node: its style is its flat-tree parent's, and it has no children.
} GLAY_NodeKind;

/**
 * @brief What a replaced element's content measures (CSS Images 3, §4: natural dimensions).
 *
 * Each of the three may be absent: an SVG image with neither `width` nor `height` has a natural ratio and no
 * natural size. Zero it, then set `size` and what the content has.
 */
typedef struct GLAY_Replaced {
  size_t size;               ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  bool has_natural_width;    ///< Whether `natural_width` is set.
  GLAY_Unit natural_width;   ///< Not negative.
  bool has_natural_height;   ///< Whether `natural_height` is set.
  GLAY_Unit natural_height;  ///< Not negative.
  bool has_natural_ratio;    ///< Whether the ratio is set.
  double ratio_width;        ///< The natural aspect ratio, `ratio_width / ratio_height`: both finite and above 0.
  double ratio_height;
  uint64_t version;          ///< Changes whenever any of the above does (part of the cache key, design.md §4).
} GLAY_Replaced;

/** @brief The callbacks of the styled tree, by number (for the errors that name one). */
typedef enum GLAY_StyledCallback {
  GLAY_STYLED_CB_ROOT = 0,
  GLAY_STYLED_CB_PARENT,
  GLAY_STYLED_CB_FIRST_CHILD,
  GLAY_STYLED_CB_NEXT_SIBLING,
  GLAY_STYLED_CB_KIND,
  GLAY_STYLED_CB_STYLE,
  GLAY_STYLED_CB_TEXT,
  GLAY_STYLED_CB_REPLACED,
  GLAY_STYLED_CB_HTML_NAME,
  GLAY_STYLED_CB_COUNTER_STYLE,
  GLAY_STYLED_CB_LANG,
  GLAY_STYLED_CB_COUNT ///< The number of callbacks; not one.
} GLAY_StyledCallback;

/**
 * @struct GLAY_StyledTree
 * @brief The table of callbacks over the caller's tree. Zero it, then set `size` and what the tree can answer.
 */
typedef struct GLAY_StyledTree {
  /** `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow. */
  size_t size;
  /** Passed to every callback. */
  void * user;
  /** The root element: the one whose box is the initial containing block's child. NULL for an empty tree. */
  GLAY_Node (*root)(void * user);
  /** The flat-tree parent element, or NULL for the root. */
  GLAY_Node (*parent)(void * user, GLAY_Node node);
  /** The first flat-tree child (an element or text), or NULL. A text node has none. */
  GLAY_Node (*first_child)(void * user, GLAY_Node node);
  /** The next flat-tree sibling (an element or text), or NULL. */
  GLAY_Node (*next_sibling)(void * user, GLAY_Node node);
  /** What `node` is: one of ::GLAY_NodeKind. Any other value is a defect of the caller and fails the layout. */
  GLAY_NodeKind (*kind)(void * user, GLAY_Node node);
  /**
   * The computed style of `element` (`pseudo` ::GLAY_PSEUDO_NONE) or of one of its pseudo-elements.
   *
   * On ::GLAY_OK `*out` is a style the caller has retained for layout (gmark_css_computed_retain()); layout
   * releases it with gmark_css_computed_free(). `*out` NULL means the element originates no such
   * pseudo-element at all (a `::backdrop` of an element outside the top layer); it is never NULL for
   * ::GLAY_PSEUDO_NONE, nor for the ::GLAY_PSEUDO_BEFORE_MARKER or ::GLAY_PSEUDO_AFTER_MARKER of a `::before` or
   * `::after` that is a list item (CSS Lists 3, 3.1: a list item has a marker), which fails the layout. `*version` changes whenever the style's value does and only then (part of the cache
   * key, design.md §4). Any other result fails the layout with it; `error` names why.
   */
  GLAY_Result (*style)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
      uint64_t * version, GLAY_Error * error);
  /**
   * The text of a text node, as UTF-8 bytes (not NUL-terminated; `*length` 0 is an empty node). The bytes stay
   * valid and unchanged until the caller reports a ::GLAY_CHANGE_TEXT for the node or the layout call returns,
   * whichever is first. `*version` changes whenever the text does.
   */
  GLAY_Result (*text)(void * user, GLAY_Node text, const char ** utf8, size_t * length, uint64_t * version,
      GLAY_Error * error);
  /**
   * Whether `element` is replaced content (an image, a video, a canvas, a form control the caller draws, an
   * embedded document) and, if it is, what that content measures. `out->size` is set by layout before the
   * call. When the table has no `replaced`, no element is replaced. A replaced element with no natural
   * dimensions is laid out by the pinned fallback and reported, never guessed.
   */
  GLAY_Result (*replaced)(void * user, GLAY_Node element, bool * is_replaced, GLAY_Replaced * out, GLAY_Error * error);
  /**
   * The local name of `element` when it is in the HTML namespace (`http://www.w3.org/1999/xhtml`), as NUL-terminated
   * UTF-8 that stays valid until the layout call returns; NULL for an element in any other namespace or none. The
   * principal writing mode (CSS Writing Modes 4, 8) and the Quirks Mode Standard's quirks name the `html` and `body`
   * elements. Without it a tree has no HTML elements, so the root's own writing mode is the principal one, and a
   * context in quirks mode cannot be made: glay_context_create() fails with ::GLAY_ERR_UNSUPPORTED naming
   * `html_name`. An element's name never changes.
   */
  const char * (*html_name)(void * user, GLAY_Node element);
  /**
   * The counter style a `<counter-style-name>` denotes (CSS Counter Styles 3: the author's `@counter-style` rules
   * over the predefined styles), for `list-style-type`, `counter()` and `counters()`. `name` (`length` bytes, not
   * NUL-terminated) is the name as the computed value holds it; `context` is the tree scope of the declaration that
   * wrote it, gmark_css_computed_declaration_context() of the style holding it for `list-style-type` or `content`.
   * `*out` NULL means the name denotes no counter style, which CSS treats as `decimal`; a style returned has its
   * `extends` and `fallback` chains resolved (gmark_cssom_document_counter_style()) and stays valid until the layout
   * call returns. `*version` moves whenever the definitions of counter styles do and only then; it is part of the
   * cache key (design.md §4), so it is asked again at every layout that reuses boxes whose text read a counter style.
   * Without it, `decimal` and `symbols()` are all a layout can use: any other name fails the layout with
   * ::GLAY_ERR_UNSUPPORTED naming `counter_style`.
   */
  GLAY_Result (*counter_style)(void * user, const char * name, size_t length, uint32_t context,
      const GMARK_CSS_Counter_Style ** out, uint64_t * version, GLAY_Error * error);
  /**
   * The content language of `element` as its document language defines it (HTML's `lang`, XML's `xml:lang`, each
   * inherited from the nearest ancestor that has one): a BCP 47 tag of `*length` bytes, not NUL-terminated, that stays
   * valid until the layout call returns. NULL, or a `*length` of 0, when the language is not known. The language selects
   * the OpenType language system text is shaped with, the case mappings of `text-transform` (Turkish, Azerbaijani and
   * Lithuanian), the CJK rules of line breaking and spacing, and the hyphenation patterns of `hyphens: auto`
   * (::GLAY_ContextOptions::hyphenation). A change of an element's language is reported as a ::GLAY_CHANGE_STYLE of
   * every element whose language it changes (its own and each descendant's that inherits it). Without it no text has a
   * known language.
   */
  const char * (*lang)(void * user, GLAY_Node element, size_t * length);
} GLAY_StyledTree;

/** @brief The name of a callback ("root", "parent", ...); "unknown" for a number that is not one. Static. */
GLAY_API const char * glay_styled_callback_name(GLAY_StyledCallback callback);

/** @brief Whether the table has a callback: it is there, its `size` reaches the field and the field is not NULL. NULL has none. */
GLAY_API bool glay_styled_tree_has(const GLAY_StyledTree * tree, GLAY_StyledCallback callback);

/**
 * @brief Check the table: it is there, its `size` holds at least `size` and `user`, and every callback a layout needs
 * (all but `replaced`, `html_name`, `counter_style` and `lang`) is present.
 *
 * @param tree The table.
 * @param error Names the first missing callback (::GLAY_Error::field), or NULL.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no table, or a size too small); ::GLAY_ERR_UNSUPPORTED (a callback a
 *   layout needs is absent).
 */
GLAY_API GLAY_Result glay_styled_tree_check(const GLAY_StyledTree * tree, GLAY_Error * error);

/**
 * @brief Check what a replaced callback returned: `size` at least the struct as it was first published, sizes
 * not negative, a ratio finite and above 0 on both sides.
 *
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID naming the field.
 */
GLAY_API GLAY_Result glay_replaced_check(const GLAY_Replaced * replaced, GLAY_Error * error);

/** @name Why a node changed: the bits of ::GLAY_Change::reasons
 *  @{ */
#define GLAY_CHANGE_STYLE 0x1u          ///< An element's computed style, or one of its pseudo-elements'.
#define GLAY_CHANGE_TEXT 0x2u           ///< A text node's text.
#define GLAY_CHANGE_CHILDREN 0x4u       ///< An element's flat-tree child list (a child added, removed, moved, slotted or unslotted).
#define GLAY_CHANGE_REPLACED 0x8u       ///< A replaced element's natural dimensions, or whether it is replaced.
#define GLAY_CHANGE_ENVIRONMENT 0x10u   ///< The environment (the viewport, the scrollbar thickness, the scroll offsets); `node` is NULL.
#define GLAY_CHANGE_CONTAINER_SIZE 0x20u ///< The size the caller gives an element from outside (an embedded root's containing block).
#define GLAY_CHANGE_ALL 0x3fu           ///< Every bit defined.
/** @} */

/** @brief One change: a node and why it changed. */
typedef struct GLAY_Change {
  GLAY_Node node;   ///< The node that changed; NULL exactly for ::GLAY_CHANGE_ENVIRONMENT.
  uint32_t reasons; ///< ::GLAY_CHANGE_* bits.
} GLAY_Change;

/**
 * @brief Check a change against the tree it names a node of.
 *
 * `reasons` is not 0 and has no bit outside ::GLAY_CHANGE_ALL. ::GLAY_CHANGE_ENVIRONMENT stands alone, with no
 * node. Every other reason names a node, of the kind it is a reason for: ::GLAY_CHANGE_TEXT a text node, the rest
 * an element. The node's kind is asked of `tree`.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID naming the field (`reasons` or `node`); or what ::glay_styled_tree_check()
 *   returns for the tree when a node's kind must be asked.
 */
GLAY_API GLAY_Result glay_change_check(const GLAY_StyledTree * tree, const GLAY_Change * change, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_STYLED_H
