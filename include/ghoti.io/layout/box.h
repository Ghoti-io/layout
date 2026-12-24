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
 * @file box.h
 *
 * The box tree (design.md §6) and the layout mode each box is laid out by.
 *
 * A box is made from a styled-tree node, from a pseudo-element of one (which has no node of
 * its own), or anonymously (a wrapper the box-generation rules require). Each box names its
 * **mode**, the formatting context that lays it out, as a table of functions: the engine
 * knows no mode by name (design.md §7), and a mode outside CSS joins by supplying a table.
 *
 * Boxes live in a tree that owns them; they are appended parent first and never move, so a
 * box pointer stays valid for the tree's life, and the tree is freed without recursion.
 * Box generation itself (`display`, anonymous wrappers, `display: contents`) is the layout
 * context's (context.h); this is the structure it fills.
 */

#ifndef GHOTI_IO_GLAY_BOX_H
#define GHOTI_IO_GLAY_BOX_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/driver.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/limits.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A layout mode: one formatting context's operations (run.h). */
typedef struct GLAY_Mode GLAY_Mode;

/** @brief Which pseudo-element a box was generated for, if any. */
typedef enum GLAY_Pseudo {
  GLAY_PSEUDO_NONE = 0, ///< The box is its node's own (or anonymous).
  GLAY_PSEUDO_BEFORE,
  GLAY_PSEUDO_AFTER,
  GLAY_PSEUDO_MARKER,
  GLAY_PSEUDO_BACKDROP,
  GLAY_PSEUDO_FIRST_LETTER, ///< Its box is an inline box, or a float, or an initial letter (CSS Inline 3).
  GLAY_PSEUDO_FIRST_LINE,   ///< Its box is the fictional inline box around the first formatted line's content (CSS Pseudo 4, §2.1).
  GLAY_PSEUDO_BEFORE_MARKER, ///< The ::marker of a ::before that is a list item (`::before::marker`, CSS Lists 3, 3.1).
  GLAY_PSEUDO_AFTER_MARKER,  ///< The ::marker of an ::after that is a list item (`::after::marker`).
  /** The `::details-content` of an HTML `details` (CSS Pseudo 4, 9.4; the HTML Standard's rendering, "The details and
      summary elements"): the slot that holds every child of the `details` but its first `summary`, a box of the
      `details` generated after that summary as an element's would be, whose children are those children. */
  GLAY_PSEUDO_DETAILS_CONTENT,
  /** The default summary of an HTML `details` that has no `summary` child: the `summary` of its shadow tree, a box of
      the `details` before its `::details-content`, whose text is the layout context's (GLAY_ContextOptions::details_summary). */
  GLAY_PSEUDO_DEFAULT_SUMMARY,
  GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER, ///< The ::marker of the default summary, which is a list item.
  /** The `::details-content::before` of an HTML `details`: the slot's ::before, a box of the `details` generated
      first among the slot's children (CSS Pseudo 4, 9.4: an element-backed pseudo-element takes the pseudo-elements an
      element does). */
  GLAY_PSEUDO_DETAILS_CONTENT_BEFORE,
  GLAY_PSEUDO_DETAILS_CONTENT_AFTER,         ///< The slot's ::after (`::details-content::after`), last among its children.
  GLAY_PSEUDO_DETAILS_CONTENT_MARKER,        ///< The ::marker of a slot that is a list item (`::details-content::marker`).
  GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER, ///< The ::marker of the slot's ::before that is a list item.
  GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER,  ///< The ::marker of the slot's ::after that is a list item.
  GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LINE,    ///< The slot's ::first-line (`::details-content::first-line`), a style only.
  GLAY_PSEUDO_DETAILS_CONTENT_FIRST_LETTER,  ///< The slot's ::first-letter (`::details-content::first-letter`).
  /** The `::scroll-marker-group` of a scroll container (CSS Overflow 5): a box beside its originating element's, or
      inside it for the root, holding the ::scroll-marker boxes of the elements the container scrolls. */
  GLAY_PSEUDO_SCROLL_MARKER_GROUP,
  GLAY_PSEUDO_SCROLL_MARKER, ///< An element's `::scroll-marker`, a box of the group of its nearest scroll container.
  /** A scroll container's `::scroll-button()`s (CSS Overflow 5): boxes before its own (inside it for the root), one for
      each flow-relative direction of its writing mode, in this order. */
  GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_START,
  GLAY_PSEUDO_SCROLL_BUTTON_INLINE_START,
  GLAY_PSEUDO_SCROLL_BUTTON_INLINE_END,
  GLAY_PSEUDO_SCROLL_BUTTON_BLOCK_END,
  /** The same of a details' `::details-content`, which may be a scroll container as an element may. */
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER_GROUP,
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_MARKER,
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_START,
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_START,
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_INLINE_END,
  GLAY_PSEUDO_DETAILS_CONTENT_SCROLL_BUTTON_BLOCK_END,
  /** The `::column`s of a multicol container (CSS Multi-column 2): a style, and a box for each column that needs one
      (its scroll marker's originating box), all of them the container's. */
  GLAY_PSEUDO_COLUMN,
  GLAY_PSEUDO_COLUMN_SCROLL_MARKER,          ///< A column's `::column::scroll-marker`, a box of the container's group.
  GLAY_PSEUDO_DETAILS_CONTENT_COLUMN,        ///< The `::column`s of a slot that is a multicol container.
  GLAY_PSEUDO_DETAILS_CONTENT_COLUMN_SCROLL_MARKER,
  GLAY_PSEUDO_FOOTNOTE_CALL,   ///< The `::footnote-call` a footnote leaves in the text (CSS GCPM 3, 2.3).
  GLAY_PSEUDO_FOOTNOTE_MARKER, ///< The `::footnote-marker` before a footnote's content (CSS GCPM 3, 2.3).
  /** The boxes of a page (CSS Paged Media 3, 3). They originate in no element: their node is the root element of the
      pages, their styles are the page's (GLAY_StyledTree::page_style, never `style`), and each page has its own. */
  GLAY_PSEUDO_PAGE,
  /** A page's margin boxes (CSS Paged Media 3, 5), clockwise from the top left corner, the order they are painted in. */
  GLAY_PSEUDO_PAGE_TOP_LEFT_CORNER,
  GLAY_PSEUDO_PAGE_TOP_LEFT,
  GLAY_PSEUDO_PAGE_TOP_CENTER,
  GLAY_PSEUDO_PAGE_TOP_RIGHT,
  GLAY_PSEUDO_PAGE_TOP_RIGHT_CORNER,
  GLAY_PSEUDO_PAGE_RIGHT_TOP,
  GLAY_PSEUDO_PAGE_RIGHT_MIDDLE,
  GLAY_PSEUDO_PAGE_RIGHT_BOTTOM,
  GLAY_PSEUDO_PAGE_BOTTOM_RIGHT_CORNER,
  GLAY_PSEUDO_PAGE_BOTTOM_RIGHT,
  GLAY_PSEUDO_PAGE_BOTTOM_CENTER,
  GLAY_PSEUDO_PAGE_BOTTOM_LEFT,
  GLAY_PSEUDO_PAGE_BOTTOM_LEFT_CORNER,
  GLAY_PSEUDO_PAGE_LEFT_BOTTOM,
  GLAY_PSEUDO_PAGE_LEFT_MIDDLE,
  GLAY_PSEUDO_PAGE_LEFT_TOP,
  GLAY_PSEUDO_PAGE_FOOTNOTES ///< A page's footnote area, `@footnote` (CSS GCPM 3, 2.5).
} GLAY_Pseudo;

/** @brief The last value of ::GLAY_Pseudo. */
#define GLAY_PSEUDO_LAST GLAY_PSEUDO_PAGE_FOOTNOTES

/** @brief What a new box is made from. Zeroed fields are none. */
typedef struct GLAY_BoxInit {
  const void * node;        ///< The styled-tree node ; NULL for an anonymous box.
  GLAY_Pseudo pseudo;       ///< The pseudo-element the box is for, with `node` its originating element.
  bool anonymous;           ///< Made by the box-generation rules, not by a node; `node` is then NULL.
  const GLAY_Mode * mode;   ///< The mode that lays the box out. Required.
  const void * style;       ///< The computed style the mode reads, borrowed for the tree's life.
  uint64_t style_version;   ///< Changes whenever the style does (part of the cache key, design.md §4).
  uint64_t content_version; ///< Changes whenever the box's own content (text, replaced size) does.
} GLAY_BoxInit;

/** @brief A tree of boxes that owns them. */
typedef struct GLAY_BoxTree GLAY_BoxTree;

/**
 * @brief Make an empty box tree.
 *
 * @param limits ::GLAY_Limits::max_boxes caps the number of boxes (NULL: the defaults).
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no `out`, or limits above their maxima), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_box_tree_create(const GLAY_Allocator * allocator, const GLAY_Limits * limits,
    GLAY_BoxTree ** out, GLAY_Error * error);

/** @brief Free the tree and every box in it. NULL is accepted. */
GLAY_API void glay_box_tree_destroy(GLAY_BoxTree * tree);

/**
 * @brief Append a box as the last child of `parent`, or as the root when `parent` is NULL.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no tree, init or `out`; no mode; a second root; a parent
 *   from another tree; an anonymous box with a node, or a pseudo-element box with none; a pseudo
 *   kind outside the enumeration), ::GLAY_ERR_LIMIT (`max_boxes`), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_box_tree_append(GLAY_BoxTree * tree, GLAY_Box * parent, const GLAY_BoxInit * init,
    GLAY_Box ** out, GLAY_Error * error);

GLAY_API GLAY_Box * glay_box_tree_root(const GLAY_BoxTree * tree);
GLAY_API size_t glay_box_tree_count(const GLAY_BoxTree * tree);

GLAY_API GLAY_Box * glay_box_parent(const GLAY_Box * box);
GLAY_API GLAY_Box * glay_box_first_child(const GLAY_Box * box);
GLAY_API GLAY_Box * glay_box_next_sibling(const GLAY_Box * box);
GLAY_API const void * glay_box_node(const GLAY_Box * box);
GLAY_API GLAY_Pseudo glay_box_pseudo(const GLAY_Box * box);

/**
 * @brief How an anchor-positioned box follows its default anchor when that scrolls (CSS Anchor Positioning 1, "default
 * scroll shift"): in each axis it compensates in, it is painted moved by how far scrolling and sticky positioning now
 * move the anchor relative to the box's containing block, plus the remembered offset.
 */
typedef struct GLAY_AnchorScroll {
  const GLAY_Box * anchor; ///< The default anchor's box.
  bool x, y;               ///< The physical axes the box compensates in.
  GLAY_Unit remembered_x;  ///< The default anchor's remembered scroll offset (::GLAY_RememberedScroll).
  GLAY_Unit remembered_y;  ///< Vertically.
} GLAY_AnchorScroll;

/** @brief Whether `box`, as the latest layout placed it, compensates for its default anchor's scroll; `*out` then says
 * how. A paint list has it as a ::GLAY_PAINT_NODE_ANCHOR. */
GLAY_API bool glay_box_anchor_scroll(const GLAY_Box * box, GLAY_AnchorScroll * out);

/** @brief Whether the latest layout hid `box`: `position-visibility` makes its `visibility`, or that of a box round it,
 * `force-hidden` (CSS Anchor Positioning 1, "Conditional Hiding"). A painter paints nothing of it, whatever its or its
 * descendants' `visibility` says, and it is the target of no hit. */
GLAY_API bool glay_box_force_hidden(const GLAY_Box * box);
GLAY_API bool glay_box_anonymous(const GLAY_Box * box);
GLAY_API const GLAY_Mode * glay_box_mode(const GLAY_Box * box);
GLAY_API const void * glay_box_style(const GLAY_Box * box);

/**
 * @brief The innermost inline box that the block-level box `box` split (CSS 2, 9.2.1.1). `box` is a descendant of it in the document but
 * not in the box tree, where its parent is in the block container; a text decoration, for one, reaches it from there.
 *
 * @return NULL for a box that split none, and for NULL.
 */
GLAY_API const GLAY_Box * glay_box_split_inline(const GLAY_Box * box);

/**
 * @brief The style `box` has on a first formatted line that a `::first-line` styles (CSS Pseudo-Elements 4, 2.1.2), where
 * box generation made one: it inherits from the `::first-line`. A painter draws a box's fragment on that line in it. NULL
 * where the box has none; the `::first-line` element's own block answers with the `::first-line` style.
 */
GLAY_API const void * glay_box_first_line_style(const GLAY_Box * box);
GLAY_API uint64_t glay_box_style_version(const GLAY_Box * box);
GLAY_API uint64_t glay_box_content_version(const GLAY_Box * box);

/**
 * @brief Which image of its pseudo-element's `content` a replaced box was made for (CSS Generated Content 3, 2): 1 for
 * the first `<image>` of the content list, 2 for the second, counting an invalid image too, which makes no box. A marker
 * image of `list-style-image` is 1.
 *
 * @return 0 for every other box: a replaced element's own box, an element or pseudo-element that a `content` of one image
 * alone replaces, the image
 * symbol of a counter style, a box that is not replaced, and NULL.
 */
GLAY_API size_t glay_box_content_image(const GLAY_Box * box);

/**
 * @brief The style whose `content` glay_box_content_image() counts the images of: the pseudo-element's. The image's box is
 * an anonymous box with a style of its own (glay_box_style()), so what is not inherited there is not the pseudo-element's. It is the box's
 * own where the styled tree gives no anonymous styles.
 *
 * @return The style, which lives as long as the box; NULL for NULL.
 */
GLAY_API const void * glay_box_content_style(const GLAY_Box * box);

/**
 * @brief A box's text, as UTF-8 with a NUL after it. A text run's (a box whose node is a text node) is the text node's
 * data as it was when the box was generated (its content version is the node's). A pseudo-element box's is its
 * generated text: its `content` list (or, for a list item's `::marker` whose `content` is `normal`, its marker string)
 * with the strings, counters and quotation marks resolved (CSS Generated Content 3; CSS Lists 3, 3.2 and 4). The
 * layout context sets it when it generates the box tree; an item it refused contributes nothing.
 *
 * @param length Receives the length in bytes, without the NUL; may be NULL.
 * @return The text, valid as long as the box; NULL (and a length of 0) for a box with none, and for NULL.
 */
GLAY_API const char * glay_box_text(const GLAY_Box * box, size_t * length);

/**
 * @brief Whether `box` is text in a formula: a token's (`mi`, `mn`, `mo`, `ms`, `mtext`), or that of any other element in a `math`.
 *
 * Layout measures a token by the ink of its unhinted outlines, so a painter draws those: a hinted glyph's ink can be up to a
 * device px off where the formula has it. The rest of a formula's text is drawn as its tokens are. False for NULL and for a box
 * with no text.
 */
GLAY_API bool glay_box_math_text(const GLAY_Box * box);

/**
 * @brief Where a box's text is in its text node: its text is the bytes of the node's data from `*offset` for as many as
 * glay_box_text() has.
 *
 * A text run's is the whole of its node's text, or, where a `::first-letter` took part of it, the part before the
 * letter, the letter's own box's or the rest after it, so that the offsets of a text node's boxes are what a range
 * of the node's data (a selection, a `::highlight()`, a spelling error) is mapped to the boxes' text by. A box has none
 * where its text is not a slice of one text node: generated content (`::before`, a marker, an `img`'s alternative
 * text), and a first letter that took punctuation of one node and a letter of the next.
 *
 * @param node Receives the text node (the tree's own node, as the styled tree gave it); NULL when there is none. May be NULL.
 * @param offset Receives the byte offset in that node's data; 0 when there is none. May be NULL.
 * @return Whether the box's text is a slice of a text node's.
 */
GLAY_API bool glay_box_text_source(const GLAY_Box * box, const void ** node, size_t * offset);

/**
 * The box round the content that a fragment box shows a part of.
 *
 * An element with `continue: fragments` has as many boxes as its content needs, and what is in them is not among their children: it is one
 * tree of boxes, or one for each of the styles that `::nth-fragment()` gives it, and each fragment box shows a part of one. The box
 * round it is anonymous. glay_box_parent() leads from it to the first of the fragment boxes that show it.
 *
 * @param box The box; may be NULL.
 * @return That box, or NULL where `box` is no fragment box.
 */
GLAY_API const GLAY_Box * glay_box_fragment_content(const GLAY_Box * box);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_BOX_H
