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
 * @file markup_tree.h
 *
 * The styled tree of a Markup document (design.md §10): a ::GLAY_StyledTree over markup's own tree, whose styles
 * are the ones markup's CSSOM document has computed and cached.
 *
 * The caller makes the CSSOM document with markup's element interface over the same Markup document
 * (gmark_css_markup_interface()), so that an element handle is the tree's node, and keeps its sheets current
 * (a markup binding and its sync). The adapter reads; it changes neither the tree nor the document.
 *
 * - **Visited links**: with a history (GMARK_CSS_Markup_Options::visited) the styles are the ones an element is drawn with
 *   (gmark_css_computed_painted()), so a style read through this tree may say what was visited and is not to be handed to script.
 * - **Element state** is the caller's, given where markup's element interface is made (gmark_css_markup_adapter_new()'s
 *   options): `state` for an element (`:hover`, `:focus`), `backing_state` for the element that backs
 *   `::details-content` (`::details-content:hover`), and `pseudo_state` for a pseudo-element that is no element
 *   (`::before:hover`, `::file-selector-button:hover`). The styles the document computes carry it, and a change of it
 *   is a style change of the element (::GLAY_CHANGE_STYLE).
 *
 * - **The tree** is the flat tree (GMARK_Tree_Flat): a shadow host's children are its shadow root's, a slot's are the
 *   nodes assigned to it and otherwise its own, and a host's child no slot takes is not laid out. Elements, text and
 *   CDATA sections are nodes; comments, processing instructions and doctypes are not. A `template`'s content is
 *   not a child of its element. An unresolved XML entity reference is a text node whose text is refused by
 *   name (::GLAY_ERR_UNSUPPORTED, field `entity-reference`): its replacement text is not in the tree, and layout
 *   never guesses it.
 * - **Styles** come from gmark_cssom_document_computed_style(), retained, with the version of
 *   gmark_cssom_document_computed_style_version(), which moves exactly when the style's value does. An element
 *   markup reports as not rendered (the document's `element_state`) has no style, and asking for one is
 *   ::GLAY_ERR_INVALID: such an element is not laid out.
 * - **The top layer** (CSS Positioned Layout 4) is the caller's (`top_layer` in the options): the elements whose
 *   element interface answers `top_layer` true, or that are still leaving it, in its order. An element of it originates
 *   a `::backdrop`; no other does (its style is NULL). The caller reports a change of the answer to markup
 *   (gmark_cssom_document_tree_changed()) and to layout (::GLAY_CHANGE_STYLE of the element, whose `overlay` it
 *   moves). Its element's ancestors stay the size containers of such an element and of its `::backdrop`, as both
 *   pinned browsers have it, though their boxes are not around its own.
 * - **Text versions** are markup's per-node data stamp (gmark_tree_node_data_generation()): a text node's moves
 *   when its own data is set, and on no other change (another node's text, a move, an attribute).
 * - **Counter styles** are gmark_cssom_document_counter_style()'s: the document's `@counter-style` rules over the
 *   predefined styles, each name looked up in the tree scope of the declaration that wrote it.
 * - **Replaced content** is the caller's (`replaced` in the options), because only the caller has decoded the
 *   image or made the widget. Without it, the table has no `replaced` callback, and a layout says of each element that is replaced whatever its content that nothing measured it (::GLAY_DIAG_MISSING_MEASURE). So is what a CSS `<image>` measures
 *   (`image`): without it, the table has no `image` callback.
 * - **The spans of a table's parts** (`cell_spans`) are read from the attributes of HTML's `td`, `th`, `col` and
 *   `colgroup` and MathML's `mtd`. The alpha of an image in `shape-outside` is the caller's (`image_alpha` in the
 *   options), as its measures are.
 * - **MathML's attributes** (`math_attribute`, `math_length`) are the tree's, in no namespace. A length is computed by
 *   markup, from the grammar and the units of CSS, with the document's environment and, for a container-relative
 *   unit, the element's query containers, whose reports of who read them have the element.
 * - **The fragment boxes** of an element with `continue: fragments` (`fragment_style`) have the styles of its
 *   `::nth-fragment()`, as markup numbers them, and what is in one the style it has there (`style_in_fragments`).
 * - **The HTML rendering rules** (`html_rendering`) are markup's where markup reports them: the alignment of
 *   gmark_css_html_alignment(), a `marquee`'s `direction`, the attributes of frames and the
 *   `type` of an `input`. Whether an `img` represents text depends on whether its
 *   image is available, which only the caller knows: the options' `html_rendering`, when set, is called after the
 *   adapter has filled its part, and may set `represents_text` and its text.
 *
 * - **Container queries** (CSS Conditional 5) are answered from layout's boxes when the options give the document's
 *   `registry`: the adapter then makes the conditions object the document evaluates with, from the options'
 *   `conditions` (NULL: those of the conditions the document had) and a container interface of its own, gives it to the document
 *   (gmark_cssom_document_set_conditions()), and keeps markup's report of which element read which container
 *   (gmark_cssom_document_track_container_reads()). Its container interface reads the document's computed styles
 *   and asks layout for a container's content box and scroll state (::GLAY_ContainerSource), so a `cq*` unit and a
 *   size feature are one fact: the content box of the container's box as the last layout laid it out. The table then
 *   has `containers`, `container_reads` and `container_style`. The conditions are the adapter's for its life: the
 *   caller changes the media environment (a resize) with glay_markup_tree_set_conditions(), and a layout fails with
 *   ::GLAY_ERR_INVALID naming `conditions` if the document's were replaced behind it. When the document's compute
 *   context changes (its `@property` registrations), the adapter makes its conditions again at the next layout. The
 *   adapter gives back the conditions the document had when it is destroyed, and stops the report. Without a registry
 *   the adapter leaves the conditions alone and the table has no container callbacks, so layout refuses a query
 *   container (design.md §12).
 * - **Media queries** are the document's conditions' (the media environment above, its `env()` variables and font
 *   metrics the caller's): the table's `media_assumed` gives the metrics nothing measured behind the media queries of
 *   the document's rules (gmark_css_rule_index_media_assumed()), which layout refuses.
 *
 * - **Scroll state** (CSS Overflow 5) goes from layout to the styles through the caller, because markup's element
 *   interface is made before the adapter and is the caller's: its `state` option adds glay_markup_tree_state() and its
 *   `pseudo_state` option glay_markup_tree_pseudo_state(), of the adapter made next. A layout that finds another
 *   active marker, or a container that can now scroll another way, records it, has markup drop the styles that may
 *   have read it (gmark_cssom_document_containers_changed()) and lays out again. A marker element is an HTML `a` or
 *   `area` with an `href`, or an SVG `a`, that is only a fragment and names an element of the document; a link written
 *   as a full URL of the same document is not known to be one. Without the two options no marker is current and no
 *   button is enabled or disabled.
 *
 * When markup fails a call, the layout error says which kind of failure it was, and
 * ::glay_markup_tree_last_status() keeps markup's own status.
 */

#ifndef GHOTI_IO_GLAY_MARKUP_TREE_H
#define GHOTI_IO_GLAY_MARKUP_TREE_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/styled.h>
#include <ghoti.io/markup/css/css_condition.h>
#include <ghoti.io/markup/css/css_cssom_core.h>
#include <ghoti.io/markup/css/css_selector.h>
#include <ghoti.io/markup/tree/tree_document.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The adapter (the struct is private). Single threaded, like the documents it reads. */
typedef struct GLAY_MarkupTree GLAY_MarkupTree;

/** @brief The caller's measurement of a replaced element: the same contract as ::GLAY_StyledTree's `replaced`. */
typedef GLAY_Result (*GLAY_MarkupReplacedFn)(void * user, const GMARK_Tree_Node * element, bool * is_replaced,
    GLAY_Replaced * out, GLAY_Error * error);

/** @brief The caller's measurement of a CSS `<image>`: the same contract as ::GLAY_StyledTree's `image`. */
typedef GLAY_Result (*GLAY_MarkupImageFn)(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo,
    const GMARK_CSS_Value * image, bool * valid, GLAY_Replaced * out, GLAY_Error * error);

/** @brief The caller's alpha of an `<image>` in a shape: the same contract as ::GLAY_StyledTree's `image_alpha`. */
typedef GLAY_Result (*GLAY_MarkupImageAlphaFn)(void * user, const GMARK_Tree_Node * element, GLAY_Pseudo pseudo,
    const GMARK_CSS_Value * image, uint32_t width, uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid,
    GLAY_Error * error);

/** @brief The caller's part of an element's HTML rendering rules: `out` holds what markup reported, which it may add to. */
typedef GLAY_Result (*GLAY_MarkupHtmlRenderingFn)(void * user, const GMARK_Tree_Node * element, GLAY_HtmlRendering * out,
    GLAY_Error * error);

/** @brief The caller's top layer: the same contract as ::GLAY_StyledTree's `top_layer`. */
typedef const GMARK_Tree_Node * (*GLAY_MarkupTopLayerFn)(void * user, size_t index);

/** @brief The caller's implicit anchor elements: the same contract as ::GLAY_StyledTree's `implicit_anchor`. */
typedef const GMARK_Tree_Node * (*GLAY_MarkupImplicitAnchorFn)(void * user, const GMARK_Tree_Node * element);

/** @brief What an adapter is made with. Start from glay_markup_tree_options_default(). */
typedef struct GLAY_MarkupTreeOptions {
  size_t size;                         ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  GMARK_CSSOM_Document * document;     ///< The CSSOM document whose computed styles are read. Required; it outlives the adapter.
  const GMARK_Tree_Document * tree;    ///< The Markup document it styles. Required; it outlives the adapter.
  const GMARK_Tree_Node * root;        ///< The element whose subtree is laid out, as the root. NULL: the document element.
  GLAY_MarkupReplacedFn replaced;      ///< Measures replaced content. NULL: no element is replaced, and the table has no `replaced`.
  void * replaced_user;                ///< Passed to `replaced`.
  const GLAY_Allocator * allocator;    ///< NULL: the default.
  GLAY_MarkupImageFn image;            ///< Measures a CSS `<image>`. NULL, or a size that stops short of it: the table has no `image`.
  void * image_user;                   ///< Passed to `image`.
  GLAY_MarkupHtmlRenderingFn html_rendering; ///< The caller's part of the HTML rendering rules (an `img` as text). NULL: none.
  void * html_rendering_user;          ///< Passed to `html_rendering`.
  /** The registry the document was made with: given, the adapter answers container queries (see the file's
      description). NULL: it does not, and leaves the document's conditions alone. It outlives the adapter. */
  const GMARK_CSS_Registry * registry;
  /** What the conditions the adapter makes are made of, but their `container` (the adapter's own); copied. What its
      pointers name (the media environment, the policy, the definitions, the element interface) must stay valid for the
      adapter's life or until glay_markup_tree_set_conditions() replaces them: the adapter makes the object again when the
      document's compute context changes. An `element_interface` of NULL is the one of the conditions the document had
      when the adapter was made, so `selector()` in `@supports` is checked as the document checked it. NULL: the options
      of the conditions the document had (gmark_css_conditions_options()), its media environment included. Read only
      with `registry`. */
  const GMARK_CSS_Conditions_Options * conditions;
  /** The document's top layer, which the caller holds: what the element interface's `top_layer` says of an element,
      and its order. NULL: no element is in the top layer, and none originates a `::backdrop`. */
  GLAY_MarkupTopLayerFn top_layer;
  void * top_layer_user; ///< Passed to `top_layer`.
  /** The implicit anchor element the host language gives an element (a popover's invoker), which the caller holds: see
      ::GLAY_StyledTree. NULL: no element has one. */
  GLAY_MarkupImplicitAnchorFn implicit_anchor;
  void * implicit_anchor_user; ///< Passed to `implicit_anchor`.
  GLAY_MarkupImageAlphaFn image_alpha; ///< Draws an `<image>` for its alpha. NULL: the table has no `image_alpha`.
  void * image_alpha_user;             ///< Passed to `image_alpha`.
} GLAY_MarkupTreeOptions;

/** @brief The defaults: `size` set, everything else NULL. */
GLAY_API GLAY_MarkupTreeOptions glay_markup_tree_options_default(void);

/**
 * @brief Make an adapter.
 *
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID naming the field (no options or `out`, a size too small, no document or
 *   tree, a root that is not an element of the tree); ::GLAY_ERR_OOM; with a `registry`, what markup failed with in
 *   making and giving the document its conditions.
 */
GLAY_API GLAY_Result glay_markup_tree_create(const GLAY_MarkupTreeOptions * options, GLAY_MarkupTree ** out,
    GLAY_Error * error);

/**
 * @brief Give the document new conditions (an environment change: a resize, a color scheme) made from `conditions` as
 * the options' `conditions` are, with the adapter's container interface. The layout context is told of the change as
 * of any environment change (::GLAY_CHANGE_ENVIRONMENT, and the style changes that markup's outcome reports).
 *
 * @param outcome markup's outcome of gmark_cssom_document_set_conditions(); NULL if not wanted.
 * @return ::GLAY_OK; ::GLAY_ERR_INVALID (no adapter or conditions, or an adapter made without a registry); what markup
 *   failed with (glay_markup_tree_last_status() keeps its status); ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_markup_tree_set_conditions(GLAY_MarkupTree * adapter, const GMARK_CSS_Conditions_Options * conditions,
    GMARK_CSSOM_Outcome * outcome, GLAY_Error * error);

/** @brief Free an adapter. NULL is accepted. */
GLAY_API void glay_markup_tree_destroy(GLAY_MarkupTree * adapter);

/** @brief The styled tree the adapter answers, valid for its life; it passes glay_styled_tree_check(). NULL for NULL. */
GLAY_API const GLAY_StyledTree * glay_markup_tree_interface(const GLAY_MarkupTree * adapter);

/**
 * @brief The states layout's last layout found an element in as a scroll marker (CSS Overflow 5): the
 * GMARK_CSS_STATE_TARGET_CURRENT, _BEFORE and _AFTER bits (css_element.h); 0 for none and a NULL argument.
 *
 * The host's `state` option of markup's element interface adds these to its own (`:hover`, `:focus`), and its
 * `pseudo_state` option returns glay_markup_tree_pseudo_state(). The adapter keeps what a style asked, so that only a
 * layout that changes an answer some style read lays out again (file description, "Scroll state").
 */
GLAY_API uint64_t glay_markup_tree_state(GLAY_MarkupTree * adapter, const GMARK_Tree_Node * element);

/**
 * @brief The same for a pseudo-element, with the arguments markup's `pseudo_state` option is called with: a
 * `::scroll-marker`'s state as for a marker element, and GMARK_CSS_STATE_ENABLED or _DISABLED for a
 * `::scroll-button()`. A button is known by its flow-relative name (`::scroll-button(inline-end)`), as layout asks
 * for it; another spelling answers 0.
 */
GLAY_API uint64_t glay_markup_tree_pseudo_state(GLAY_MarkupTree * adapter, const GMARK_Tree_Node * element,
    const GMARK_CSS_Selector_List * pseudo, size_t links);

/** @brief markup's status from the last of the adapter's calls that markup failed; ::GMARK_CSS_OK if none has. */
GLAY_API GMARK_CSS_Status glay_markup_tree_last_status(const GLAY_MarkupTree * adapter);

/**
 * @brief The layout result for a markup status, for any styled tree whose styles come from markup: ::GMARK_CSS_OK is
 * ::GLAY_OK; invalid, out of memory and unsupported are themselves; every limit of markup's is ::GLAY_ERR_LIMIT;
 * anything else (a defect of markup's, or a status no read of a style returns) is ::GLAY_ERR_INTERNAL.
 */
GLAY_API GLAY_Result glay_result_from_markup_status(GMARK_CSS_Status status);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_MARKUP_TREE_H
