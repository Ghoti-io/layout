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
#include <ghoti.io/layout/length.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>
#include <ghoti.io/markup/css/css_atrule_set.h>
#include <ghoti.io/markup/css/css_computed.h>
#include <ghoti.io/markup/css/css_condition.h>
#include <ghoti.io/markup/css/css_container.h>
#include <ghoti.io/markup/css/css_counter_style.h>
#include <ghoti.io/markup/css/css_font_rules.h>
#include <ghoti.io/markup/css/css_page.h>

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
 * natural size, and one with neither a size nor a `viewBox` has none of them. Zero it, then set `size` and what the
 * content has. The fields after `version` were added later: a caller whose `size` stops short of one leaves it absent.
 *
 * The natural dimensions are the content's own, before CSS changes them: layout applies `image-orientation` (with
 * `orientation_swaps`), `image-resolution` (with `raster` and `resolution`) and `frame-sizing` (with the frame
 * fields) itself, so that a change of those properties is a style change and not a new measurement. They are in CSS px at
 * any device pixel ratio.
 */
typedef struct GLAY_Replaced {
  size_t size;               ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  bool has_natural_width;    ///< Whether `natural_width` is set.
  GLAY_Unit natural_width;   ///< Not negative. For a raster image, its width in image pixels taken as CSS px (1dppx).
  bool has_natural_height;   ///< Whether `natural_height` is set.
  GLAY_Unit natural_height;  ///< Not negative. As `natural_width`.
  bool has_natural_ratio;    ///< Whether the ratio is set.
  double ratio_width;        ///< The natural aspect ratio, `ratio_width / ratio_height`: both finite and above 0.
  double ratio_height;
  uint64_t version;          ///< Changes whenever any of the above does (part of the cache key, design.md §4).
  /** Whether `baseline` is set. An image has none: its baseline is synthesized from its margin box (CSS 2 §10.8.1). A
      form control the caller draws has one, its text's. */
  bool has_baseline;
  /** The content's alphabetic baseline, from the block-start edge of the element's content box, in its own writing
      mode. Not negative. */
  GLAY_Unit baseline;
  /** The image's own orientation data (EXIF) turns it a quarter turn (orientations 5 to 8): under `image-orientation:
      from-image`, the initial value, its natural width and height are swapped (CSS Images 3, 5.1). */
  bool orientation_swaps;
  /** The content is a raster image, whose natural size `image-resolution` scales (CSS Images 4, 6.1). A vector image's,
      an embedded document's and a widget's are not scaled. */
  bool raster;
  /** Whether `resolution` is set: the raster image's own resolution, which `image-resolution: from-image` uses. */
  bool has_resolution;
  /** The image's own resolution, in image pixels per CSS px (dppx): finite and above 0. */
  double resolution;
  /** A form control whose native appearance the caller draws (a devolvable widget, CSS UI 4, 7.1): `appearance: none`
      makes it an ordinary element, laid out from its children, as the HTML Standard's rendering section has it. */
  bool devolvable;
  /** Whether the frame fields are set: an embedded document's internal layout intrinsic size (CSS Sizing 4, 4.4), which
      `frame-sizing` other than `auto` takes in its axis. Its document opted in; the caller knows whether it did. */
  bool has_frame_size;
  GLAY_Unit frame_width;     ///< Not negative.
  GLAY_Unit frame_height;    ///< Not negative.
} GLAY_Replaced;

/**
 * @brief What the HTML Standard's rendering section asks of an element beyond its computed values (design.md §12).
 *
 * markup reports these (gmark_css_html_alignment(), the `marquee` element's `direction`); the markup adapter fills them.
 * Zero it, then set `size` and what applies.
 */
typedef enum GLAY_HtmlAlign {
  GLAY_HTML_ALIGN_NONE = 0, ///< No alignment of descendants.
  GLAY_HTML_ALIGN_LEFT,     ///< Descendants aligned to the left (`align=left`, and `justify`).
  GLAY_HTML_ALIGN_CENTER,   ///< Centered (`center`, `align=center` or `middle`).
  GLAY_HTML_ALIGN_RIGHT     ///< To the right.
} GLAY_HtmlAlign;

/** What an `input` element's `type` makes it, as far as its `display` goes ("Form controls"). */
typedef enum GLAY_HtmlInput {
  GLAY_HTML_INPUT_OTHER = 0,    ///< Any other, and an element that is not an `input`: its inner display type is always `flow-root`.
  GLAY_HTML_INPUT_CHECKABLE,    ///< A checkbox or a radio button. With `appearance: none` it is an ordinary element, as in browsers.
  GLAY_HTML_INPUT_IMAGE_BUTTON  ///< An image button, which the Standard leaves out of that rule.
} GLAY_HtmlInput;

/** How an `input` element's `type` has it sized, where its container shrinks to it (CSS Sizing 3, 5.2.2). */
typedef enum GLAY_HtmlInputSizing {
  GLAY_HTML_INPUT_SIZING_FIELD = 0, ///< Any other, and an element that is not an `input`: a compressible replaced element.
  GLAY_HTML_INPUT_SIZING_BUTTON,    ///< Drawn as a button, or as fields it sizes itself by (button, submit, reset, date,
                                    ///< time, datetime-local, month and week): not compressible.
  GLAY_HTML_INPUT_SIZING_RANGE      ///< A slider (`range`): compressible, and with a percentage width its min-content size
                                    ///< is that of no content too, as in both pinned browsers.
} GLAY_HtmlInputSizing;

typedef struct GLAY_HtmlRendering {
  size_t size; ///< `sizeof` this struct as the caller's header has it. Required, and first so that the struct can grow.
  /** "Align descendants" (Rendering, "Alignment"): the block-level descendants whose inline margins are both other than
      `auto` and over-constrained, with the end one forced larger, and that have no applicable `align` of their own, are
      aligned so; the most deeply nested such element wins. */
  GLAY_HtmlAlign align_descendants;
  /** The element has an `align` attribute that applies to it, which keeps an ancestor's from aligning it. */
  bool applicable_align;
  /** `align=center` or `middle` on an image, an embedded element or an image button: the vertical middle of its margin box
      sits on its parent's baseline. */
  bool middle_on_baseline;
  /** A `marquee` whose `direction` is `up` or `down`: its natural height is 200px (Rendering, "The marquee element"). */
  bool vertical_marquee;
  /** An `img` that represents text (Rendering, "Images", the third case): it is a non-replaced phrasing element whose
      content is `text`, `text_length` bytes of UTF-8 that stay valid until the layout call returns. The element is then
      not replaced, whatever `replaced` says. */
  bool represents_text;
  const char * text;
  size_t text_length;
  /** A `frameset`'s `cols` and `rows` as written ("Frames and framesets"), UTF-8 that stays valid until the layout call
      returns; NULL for an absent attribute and for every other element. */
  const char * frameset_columns;
  size_t frameset_columns_length;
  const char * frameset_rows;
  size_t frameset_rows_length;
  /** A `frameset` or `frame` "has a border", its own `frameborder` or else the nearest frameset's around it deciding,
      of those whose value says something: of a frameset's only `0`, `1`, `no` and `yes` do, as in both pinned browsers. */
  bool frame_border;
  uint8_t frame_border_color[3]; ///< Its "frame border color", as RGB.
  /** A `frameset`'s `border` attribute in CSS pixels, which the Standard gives no meaning to and browsers take for the
      width of its borders; -1 only where it has no such attribute, and for every other element. One that is no number is 0,
      as in browsers, and a negative one 1, as in Chromium. */
  int32_t frameset_border_width;
  GLAY_HtmlInput input; ///< Which `display` values other than a block's and an inline-block's the element takes.
  /** The element has a `nowrap` attribute. Read in quirks mode, of a table cell: its `width`, if a length other than 0, is
      then the least its min-content width can be (Quirks Mode Standard, 3.9). */
  bool nowrap;
  GLAY_HtmlInputSizing input_sizing; ///< How an `input` element's `type` has it sized.
} GLAY_HtmlRendering;

/**
 * @brief What a layout knows of its query containers (CSS Conditional 5, 5), which the tree's `containers` callback
 * answers its container queries from. Layout owns it; its callbacks are valid from the `containers` call that gives it
 * until the next, and are called only from inside a layout call (the styles that read a container are computed there).
 *
 * The answers are those of the last layout that found the container's box, in CSS px: a box of an element whose
 * `container-type` is not `normal`, laid out by this layout. Before a container's box has been laid out (the first
 * layout, a container that had no box) there is none, and `content_box` and `scroll_state` return false, which a size
 * or scroll-state feature reads as unknown; the layout lays the tree out again with the answers it found
 * (::glay_context_layout()).
 */
typedef struct GLAY_ContainerSource {
  size_t size; ///< `sizeof` this struct as layout's header has it.
  void * user; ///< Passed to the callbacks.
  /** The content box of `element`'s query container box (`pseudo` ::GMARK_CSS_CONTAINER_NO_PSEUDO for the element's own):
      false when it has none that layout laid out (`display: contents` or `none`, an inline box, a box not yet laid out,
      the contents a closed `details` skips). */
  bool (*content_box)(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, GMARK_CSS_Container_Metrics * out);
  /** The scroll state of that box at the offsets, last relative scroll and snap choices of the environment's
      ::GLAY_ViewSource (without one, at its initial scroll position with no scroll made and snapped to nothing).
      False as for `content_box`. */
  bool (*scroll_state)(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo,
      GMARK_CSS_Container_Scroll_State * out);
  /** Whether the position-try fallback applied to an anchored container matches `value` (markup's
      GMARK_CSS_Container_Interface::anchored_fallback; CSS Anchor Positioning 2, "anchored"). Before the first layout
      no fallback is applied. */
  bool (*anchored_fallback)(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo, const GMARK_CSS_String * value,
      bool * matches);
} GLAY_ContainerSource;

/** @name What a `containers` call says: the bits of its `flags`
 *  @{ */
#define GLAY_CONTAINERS_CHANGED 0x1u ///< The source answers differently from the last call: a style that read a container is stale.
#define GLAY_CONTAINERS_RESTART 0x2u ///< Every style is about to be read again: the report of reads may start again.
#define GLAY_CONTAINERS_GONE 0x4u    ///< `source` is about to be destroyed: a tree that holds it stops reading it.
/** @} */

/** @brief One line of the report of which element read which query container (markup's GMARK_CSS_Container_Read). */
typedef struct GLAY_ContainerRead {
  size_t size;                                 ///< `sizeof` this struct as layout's header has it; set by layout before the call.
  GLAY_Node element;                           ///< The element whose style read it (a pseudo-element's style is its element's line).
  GLAY_Node container;                         ///< The element of the container; NULL for one nobody can name (GMARK_CSS_CONTAINER_READ_UNNAMED).
  GMARK_CSS_Container_Pseudo container_pseudo; ///< Which box of `container` the container is.
  uint32_t kinds;                              ///< GMARK_CSS_CONTAINER_READ_* bits: how it read it.
  uint32_t assumed;                            ///< GMARK_CSS_Assumed_Metric bits: the font metrics nothing measured behind the answers it read.
} GLAY_ContainerRead;

/** @brief A visitor of report lines: return false to stop. */
typedef bool (*GLAY_ContainerReadFn)(void * user, const GLAY_ContainerRead * read);

/**
 * @brief The highlight pseudo-elements (CSS Pseudo-Elements 4, "Highlight Pseudo-elements"): a style of part of an
 * element's text, which no box is made for. They are not ::GLAY_Pseudo values, which each stand for a box (or for the style
 * of one). Their style is asked of the originating element through the tree's `highlight_style`.
 */
typedef enum GLAY_Highlight {
  GLAY_HIGHLIGHT_SELECTION = 1, ///< `::selection`.
  GLAY_HIGHLIGHT_TARGET_TEXT,   ///< `::target-text`.
  GLAY_HIGHLIGHT_SEARCH_TEXT,   ///< `::search-text`.
  GLAY_HIGHLIGHT_SPELLING_ERROR, ///< `::spelling-error`.
  GLAY_HIGHLIGHT_GRAMMAR_ERROR, ///< `::grammar-error`.
  GLAY_HIGHLIGHT_CUSTOM         ///< `::highlight(name)`: the name is the registered highlight's.
} GLAY_Highlight;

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
  GLAY_STYLED_CB_IMAGE,
  GLAY_STYLED_CB_HTML_RENDERING,
  GLAY_STYLED_CB_STYLE_WITH_PARENTS,
  GLAY_STYLED_CB_CONTAINERS,
  GLAY_STYLED_CB_CONTAINER_READS,
  GLAY_STYLED_CB_CONTAINER_STYLE,
  GLAY_STYLED_CB_FEATURE_VALUES,
  GLAY_STYLED_CB_MEDIA_ASSUMED,
  GLAY_STYLED_CB_URL_SHAPE,
  GLAY_STYLED_CB_ELEMENT_NAME,
  GLAY_STYLED_CB_TOP_LAYER,
  GLAY_STYLED_CB_IMPLICIT_ANCHOR,
  GLAY_STYLED_CB_TREE_SCOPE_PARENT,
  GLAY_STYLED_CB_POSITION_OPTION_STYLE,
  GLAY_STYLED_CB_POSITION_OPTION,
  GLAY_STYLED_CB_HIGHLIGHT_STYLE,
  GLAY_STYLED_CB_ANONYMOUS_STYLE,
  GLAY_STYLED_CB_CELL_SPANS,
  GLAY_STYLED_CB_IMAGE_ALPHA,
  GLAY_STYLED_CB_PAGE_STYLE,
  GLAY_STYLED_CB_PAGE_DESCRIPTOR,
  GLAY_STYLED_CB_LINK_TARGET,
  GLAY_STYLED_CB_MATH_ATTRIBUTE,
  GLAY_STYLED_CB_MATH_LENGTH,
  GLAY_STYLED_CB_VIEWPORT,
  GLAY_STYLED_CB_FRAGMENT_STYLE,
  GLAY_STYLED_CB_STYLE_IN_FRAGMENTS,
  GLAY_STYLED_CB_FRAGMENTS_ALIKE,
  GLAY_STYLED_CB_SCROLL_TARGET,
  GLAY_STYLED_CB_SCROLL_STATES,
  GLAY_STYLED_CB_STATE_STYLE,
  GLAY_STYLED_CB_COUNT ///< The number of callbacks; not one.
} GLAY_StyledCallback;

/** @name The states of a scroll control (::GLAY_ScrollControl::states)
 *  CSS Overflow 5: what a scroll marker and a scroll button are, by where their scroll container is.
 *  @{ */
#define GLAY_SCROLL_TARGET_CURRENT 0x1u ///< A scroll marker that is the active one of its group: `:target-current`.
#define GLAY_SCROLL_TARGET_BEFORE 0x2u  ///< A marker before the active one in its group: `:target-before`.
#define GLAY_SCROLL_TARGET_AFTER 0x4u   ///< A marker after it: `:target-after`.
#define GLAY_SCROLL_ENABLED 0x8u        ///< A scroll button whose container can be scrolled its way: `:enabled`.
#define GLAY_SCROLL_DISABLED 0x10u      ///< One whose container cannot: `:disabled`.
/** @} */

/** @brief A scroll marker or a scroll button, and the states the last layout found it in. */
typedef struct GLAY_ScrollControl {
  /** The element: the marker's element (an `a` of a `scroll-target-group`, the originating element of a
      `::scroll-marker`), or the originating element of a `::column::scroll-marker` or of a `::scroll-button()`. */
  GLAY_Node node;
  GLAY_Pseudo pseudo; ///< ::GLAY_PSEUDO_NONE for a marker element, else the marker or button pseudo-element.
  uint32_t column;    ///< Of a `::column::scroll-marker`, its column, from 0; else 0.
  uint32_t states;    ///< ::GLAY_SCROLL_* bits.
} GLAY_ScrollControl;

/** @brief A fragment box: number `index`, from 1, of those of an `element` with `continue: fragments`. */
typedef struct GLAY_InFragment {
  GLAY_Node element;
  uint64_t index;
} GLAY_InFragment;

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
   * pseudo-element at all (a `::backdrop` of an element outside the top layer, a ::GLAY_PSEUDO_DETAILS_CONTENT or one
   * of its pseudo-elements of an element that is no HTML `details`), and may be NULL for a ::GLAY_PSEUDO_BEFORE,
   * ::GLAY_PSEUDO_AFTER, ::GLAY_PSEUDO_FIRST_LINE or ::GLAY_PSEUDO_FIRST_LETTER that nothing declares for, whose style
   * is only what it inherits and so makes no box and changes no text (`*version` is then 0; a tree that gives the style
   * lays out the same, and pays for making it); it is never NULL for ::GLAY_PSEUDO_NONE, nor for
   * the ::GLAY_PSEUDO_BEFORE_MARKER, ::GLAY_PSEUDO_AFTER_MARKER, ::GLAY_PSEUDO_DETAILS_CONTENT_BEFORE_MARKER or
   * ::GLAY_PSEUDO_DETAILS_CONTENT_AFTER_MARKER of a `::before` or `::after` that is a list item (CSS Lists 3, 3.1: a list
   * item has a marker), nor for the ::GLAY_PSEUDO_DETAILS_CONTENT of a `details`, nor for the
   * ::GLAY_PSEUDO_DEFAULT_SUMMARY and ::GLAY_PSEUDO_DEFAULT_SUMMARY_MARKER of a `details` with no `summary` child,
   * which fails the layout. `*version` changes whenever the style's value does and only then (part of the cache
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
   * call. When the table has no `replaced`, the only replaced
   * elements are those that are so whatever their content (the HTML `img` not representing text, `video`, `canvas`,
   * `iframe`, `embed` and `audio`, and an SVG `svg`, known by `element_name`), each with no natural size, and each said
   * in the layout result (::GLAY_DIAG_MISSING_MEASURE). A replaced element with no natural
   * dimensions is sized by CSS 2 §10.3.2 and §10.6.2, whose last resort is 300px by 150px. An HTML `img` that
   * represents nothing (the Rendering section's fourth case) is replaced with a natural size of 0 by 0; one that
   * represents text is not replaced (`html_rendering`).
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
   * The content language that `element` itself declares (HTML's `lang`, XML's `xml:lang`): a BCP 47 tag of `*length`
   * bytes, not NUL-terminated, that stays valid until the layout call returns, or a `*length` of 0 where it declares that
   * the language is not known. NULL for an element that declares none, with `*from` the element whose language it
   * inherits as its document language defines that (its parent, or a shadow tree's host), or NULL when there is none.
   * `*from` is NULL when the callback is called. Layout asks each element at most once in a layout. The language selects
   * the OpenType language system text is shaped with, the case mappings of `text-transform` (Turkish, Azerbaijani and
   * Lithuanian), the CJK rules of line breaking and spacing, and the hyphenation patterns of `hyphens: auto`
   * (::GLAY_ContextOptions::hyphenation). A change of an element's language is reported as a ::GLAY_CHANGE_STYLE of
   * every element whose language it changes (its own and each descendant's that inherits it). Without it no text has a
   * known language.
   */
  const char * (*lang)(void * user, GLAY_Node element, size_t * length, GLAY_Node * from);
  /**
   * What a CSS `<image>` measures (CSS Images 3): a `url()` or an image function in the computed `content` of `element`
   * (`pseudo` ::GLAY_PSEUDO_NONE) or of one of its pseudo-elements, in `list-style-image` of a list item (`pseudo`
   * ::GLAY_PSEUDO_MARKER, ::GLAY_PSEUDO_BEFORE_MARKER or ::GLAY_PSEUDO_AFTER_MARKER), or among the symbols of a counter
   * style that pseudo-element's content or marker writes a counter in (CSS Counter Styles 3, `symbols`). `image` is the computed value
   * (a ::GMARK_CSS_VAL_URL, or a ::GMARK_CSS_VAL_FUNCTION such as `linear-gradient()`, which has no natural size).
   * `*valid` false is an invalid image (CSS Images 3, 2.2: one that failed to load or decode): `content` on an
   * element or a lone image on a pseudo-element then makes it replaced with a natural size of 0x0 (CSS Generated
   * Content 3 leaves the size open; 0x0 is what both pinned browsers give and what "nothing" is), an image among
   * other content or a counter style's invalid image symbol is skipped (CSS Generated Content 3, 2), and a marker has no
   * marker image (CSS Lists 3, 3.3).
   * `out->size` is set by layout before the call; `version` and the fields a widget or a document has are not read.
   * Without it an image in generated content, a marker image or a counter style's image symbol is refused by name (step
   * `-`: the caller decides it).
   */
  GLAY_Result (*image)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image, bool * valid,
      GLAY_Replaced * out, GLAY_Error * error);
  /**
   * What the HTML Standard's rendering section asks of an HTML `element` beyond its computed values. `out->size` is set
   * by layout before the call. Without it no element has any of them: a document whose `center`, `align`, `marquee` or
   * text-representing `img` elements need it is laid out without them, as a tree with no HTML elements is.
   */
  GLAY_Result (*html_rendering)(void * user, GLAY_Node element, GLAY_HtmlRendering * out, GLAY_Error * error);
  /**
   * The computed style of `element` (`pseudo` as for `style`) made from parent styles layout gives, for a box that does
   * not inherit from its parent in the tree (CSS Pseudo 4): `parent` is the style it is made from in place of the one the
   * tree would take (for a pseudo-element, its originating element's), NULL for the tree's own; `first_line_parent` is
   * what it inherits from on a first formatted line (every inherited property but `writing-mode`, `direction` and
   * `text-orientation`; the rest come from the parent), NULL for none. Layout asks it for each inline box on a first
   * line a `::first-line` styles, from the top down, with `first_line_parent` its parent box's style there (the
   * `::first-line` itself for a child of the block container), and for a `::first-letter` inside an inline box, with
   * `parent` that box's style. Both are styles the tree gave this layout (from `style` or from this callback), not kept
   * by the caller past the call.
   *
   * On ::GLAY_OK `*out` is retained for layout, which releases it with gmark_css_computed_free(); NULL as for `style`.
   * `*version` is not read: the result has no version of its own, so a context that holds one generates its boxes again
   * at every layout (design.md §4). With both parents NULL it is `style`. A `::details-content` is asked for as an inline
   * box is, and as the element between a `details` and its other children that it is when it generates no box; a
   * default summary never is. Without it, a `::first-line` that sets what an
   * inline box on its line sets, and a `::first-letter` inside an inline box of another font or line height, are
   * refused by name (step `-`: the caller decides it).
   */
  GLAY_Result (*style_with_parents)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Computed_Style * parent,
      const GMARK_CSS_Computed_Style * first_line_parent, GMARK_CSS_Computed_Style ** out, uint64_t * version,
      GLAY_Error * error);
  /**
   * Container queries (CSS Conditional 5): the three callbacks below go together, and a tree has container queries only
   * with all three. Without them an element whose `container-type` is not `normal` is refused (step `-`: the caller
   * decides how its styles answer a container query), and the styles answer as the caller made them.
   *
   * `containers` gives the tree layout's answers, `source`, which its styles' size features, scroll-state features and
   * `cq*` units read from then on (`source` stays the same object for the layout context's life). Layout calls it at
   * the start of every layout, with `flags` 0, and again inside one (::GLAY_CONTAINERS_CHANGED,
   * ::GLAY_CONTAINERS_RESTART) when a container's box answers differently from what the styles read, before it
   * generates its boxes again. `*restyled` (false on entry) set true says that the tree's styles may have changed
   * otherwise than the changes reported to layout (the tree remade what it computes its styles with), so the boxes are
   * generated again.
   *
   * Destroying a layout context of a tree that has it calls it once more, with ::GLAY_CONTAINERS_GONE and that context's
   * `source`, `error` NULL. A tree that holds that `source` (another context may have given it its own since) reads it no
   * more: its containers answer as before the first layout, and no style computed with the old answers is kept.
   */
  GLAY_Result (*containers)(void * user, const GLAY_ContainerSource * source, uint32_t flags, bool * restyled,
      GLAY_Error * error);
  /**
   * The report of which element read which container, kept since the last ::GLAY_CONTAINERS_RESTART: every line whose
   * `container` and `container_pseudo` are those given and whose kinds meet `kinds`, and every line with
   * GMARK_CSS_CONTAINER_READ_UNNAMED in one of those kinds; `container` NULL visits every line. It may name an element that
   * no longer reads, and never leaves a reader out. `visit` is called until it returns false.
   */
  GLAY_Result (*container_reads)(void * user, GLAY_Node container, GMARK_CSS_Container_Pseudo pseudo, uint32_t kinds,
      GLAY_ContainerReadFn visit, void * visit_user, GLAY_Error * error);
  /**
   * The computed style of a box of `element` that may be a query container other than its principal box: for
   * GMARK_CSS_CONTAINER_DETAILS_CONTENT the `::details-content` of an HTML `details`. Retained as `style`'s is; `*out` NULL
   * when the element has no such box.
   */
  GLAY_Result (*container_style)(void * user, GLAY_Node element, GMARK_CSS_Container_Pseudo pseudo,
      GMARK_CSS_Computed_Style ** out, GLAY_Error * error);
  /**
   * The `@font-feature-values` of a family (CSS Fonts 4, 6.9: the union of the document's rules for it), through which
   * the functional values of `font-variant-alternates` (`stylistic()`, `styleset()`, `character-variant()`, `swash()`,
   * `ornaments()`, `annotation()`) name feature indices. `family` (`length` bytes, not NUL-terminated) is a family name
   * as the computed `font-family` holds it, never a generic family; `context` is the tree scope of the declaration that
   * wrote the family, gmark_css_computed_declaration_context() of the style for `font-family`. `*out` NULL means the
   * family has none; what it returns stays valid until the layout call returns. `*version` moves whenever the document's
   * `@font-feature-values` rules do and only then (a `length` of 0 asks for it alone); a layout whose text read the
   * rules asks for it again at the next layout, and generates the boxes again when it moved (design.md §4). Without it,
   * a functional value of `font-variant-alternates` is refused naming the caller (`-`).
   */
  GLAY_Result (*feature_values)(void * user, const char * family, size_t length, uint32_t context,
      const GMARK_CSS_Feature_Values ** out, uint64_t * version, GLAY_Error * error);
  /**
   * The font metrics that nothing measured behind the media queries that decide which of the tree's rules apply
   * (`@media`, `@import` and `@when`): GMARK_CSS_Assumed_Metric bits in `*out`, 0 for none. A media query is no part of
   * a style, so its assumption carries no mark there: a rule it lets in or keeps out is a guess about every element it
   * reaches. Layout asks at every layout and refuses each bit at the root element (step `-`: the caller answers the
   * initial font's metrics in its media environment, GMARK_CSS_Media_Environment::font_metric and
   * ::normal_line_height). Without it no such query is taken to rest on a guess.
   */
  GLAY_Result (*media_assumed)(void * user, uint32_t * out, GLAY_Error * error);
  /**
   * The geometry of the SVG shape a `url()` of `element`'s computed style names, for `offset-path: url()` (CSS Motion
   * Path 1: "the referenced element's equivalent path"). `url` (`length` bytes, not NUL-terminated) is the computed
   * value's string; `width` and `height` are the coordinate box's, in px before zoom, which the shape's percentages are
   * of. `*path` receives SVG path data of `*path_length` bytes in the coordinate box's space, its origin at that box's
   * top left, in px before zoom, or NULL where the URL names no shape element or one with no geometry: the
   * box is then placed as by `path("m 0 0")`, as the specification has it. The data stays valid until the next call of this callback or until the layout call returns. A context that reads it generates its
   * boxes again at every layout (design.md §4). Without it an `offset-path: url()` is refused naming the caller (`-`).
   */
  GLAY_Result (*url_shape)(void * user, GLAY_Node element, const char * url, size_t length, double width, double height,
      const char ** path, size_t * path_length, GLAY_Error * error);
  /**
   * The local name of `element` and, in `*namespace_uri`, its namespace URI (`http://www.w3.org/2000/svg` for an SVG
   * element), NULL for none; both NUL-terminated UTF-8 that stays valid until the layout call returns. The return is
   * NULL, and `*namespace_uri` not read, only for a node that has no name. Layout asks it of an element the tree has
   * no `replaced` for, to know an SVG `svg`, whose content is replaced whatever it holds (::GLAY_DIAG_MISSING_MEASURE).
   * Without it no element is an SVG `svg`. An element's name never changes. `html_name` is still what names an HTML
   * element.
   */
  const char * (*element_name)(void * user, GLAY_Node element, const char ** namespace_uri);
  /**
   * The document's top layer (CSS Positioned Layout 4, "Top Layer"): element `index` of it in its order, the first
   * painted lowest, and NULL past its end. It holds the elements whose removal is pending too: an element of it is
   * rendered in the top layer while its computed `overlay` is `auto`. Layout then makes its box, and its
   * `::backdrop`'s before it, beside the root's: absolutely positioned unless it is `fixed`, blockified, in the
   * initial containing block or the viewport, its static position that block's start, a stacking context of its own
   * painted after the document's. Layout asks at every layout and generates its boxes again when the list differs;
   * an element's `overlay` change is a ::GLAY_CHANGE_STYLE of it. An element appears once. Without it the document
   * has no top layer.
   */
  GLAY_Node (*top_layer)(void * user, size_t index);
  /**
   * The implicit anchor element the host language gives `element` (CSS Anchor Positioning 1, "implicit anchor
   * element"), NULL for none: what 'position-anchor: auto' refers to, such as the invoker of an HTML popover. A
   * pseudo-element's is its originating element, which layout knows. A change of it is a ::GLAY_CHANGE_STYLE of
   * `element`. Without it no element has one.
   */
  GLAY_Node (*implicit_anchor)(void * user, GLAY_Node element);
  /**
   * The context number of the tree scope that the host of tree scope `context` is in (CSS Scoping: the context of
   * gmark_css_computed_declaration_context()), which is lower than `context`; 0 for the document's. A reference to a
   * tree-scoped name (an anchor name) matches one of its own tree scope or of a tree scope above it, and this walks
   * up. Without it only the document's names are seen from other tree scopes.
   */
  uint32_t (*tree_scope_parent)(void * user, uint32_t context);
  /**
   * The computed style of `element` (`pseudo` as for `style`) with entry `option` of its computed
   * `position-try-fallbacks` applied (CSS Anchor Positioning 1, "Applying Position Fallback"), or its *base style*, the
   * style no option is applied to, for ::GLAY_POSITION_OPTION_NONE: what a positioned box is laid out with while layout
   * chooses among its options. `containing_flow` is the flow of its containing block, which the try tactics read.
   * On ::GLAY_OK `*out` is retained for layout, which releases it with gmark_css_computed_free(); NULL when the entry
   * is no option (a name with no `@position-try` rule). It changes nothing: the option layout settles on is told by
   * glay_context_position_choices(). Without this callback a box with `position-try-fallbacks` is refused naming the
   * caller (`-`).
   */
  GLAY_Result (*position_option_style)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, size_t option,
      const GMARK_CSS_Flow * containing_flow, GMARK_CSS_Computed_Style ** out, GLAY_Error * error);
  /**
   * The position option the caller has recorded for `element` (`pseudo` as for `style`), its *last successful position
   * option*: `*option` receives the entry, or ::GLAY_POSITION_OPTION_NONE, and `*changed` (false on entry) is set where
   * a fallback-sensitive change has happened since it was recorded. The element's style, as `style` answers it, is the
   * one with a recorded option applied. Without this callback nothing is ever recorded.
   */
  GLAY_Result (*position_option)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, size_t * option, bool * changed,
      GLAY_Error * error);
  /**
   * The computed style of `element`'s highlight pseudo-element `highlight` (CSS Pseudo-Elements 4, "Highlight
   * Pseudo-elements"): the style its text takes where a selection, a found match, a spelling error or a registered highlight
   * covers it, made by the specification's rules for it ("Cascading and Per-Element Highlight Styles": what the cascade
   * leaves out is the same highlight pseudo-element's of the parent element, whether or not the property is inherited).
   * `name` (`name_length` bytes, not NUL-terminated) is a `::highlight()`'s registered name, and is read only for
   * ::GLAY_HIGHLIGHT_CUSTOM. On ::GLAY_OK `*out` is a style the caller has retained (gmark_css_computed_retain()), which the
   * caller of layout's glay_context_highlight_style() releases with gmark_css_computed_free(); NULL means the element has
   * no style (it is not rendered). `*version` changes whenever the style's value does and only then, and is 0 where there
   * is no style. It is asked of an element whose box layout has made, after a layout, and never inside one: no box is made
   * for a highlight, and layout reads nothing of it. Without it the tree has no highlight styles, and
   * glay_context_highlight_style() fails with ::GLAY_ERR_UNSUPPORTED naming `highlight_style`.
   */
  GLAY_Result (*highlight_style)(void * user, GLAY_Node element, GLAY_Highlight highlight, const char * name, size_t name_length,
      GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error);
  /**
   * The style of an anonymous box whose inheritance parent has the style `parent` (one the tree gave): each inherited
   * property is `parent`'s, every other its initial value. Layout asks it for an image among the content of a flex or grid
   * container's pseudo-element, which is an item of its own. On ::GLAY_OK `*out` is retained for layout, which releases it
   * with gmark_css_computed_free(). Without it such an image is refused naming the caller (`-`).
   */
  GLAY_Result (*anonymous_style)(void * user, const GMARK_CSS_Computed_Style * parent, GMARK_CSS_Computed_Style ** out,
      GLAY_Error * error);
  /**
   * How many columns and rows an element of a table spans, which its attributes say and no property does. Asked of each
   * element whose box is a cell, a column or a column group. `*columns` and `*rows` are 1 on entry.
   *
   * - A cell: HTML's `colspan` and `rowspan` of a `td` or `th` ("Forming a table": `*columns` 1 to 1000; `*rows` at most
   *   65534, and 0 for every row to the end of the row group), MathML's `columnspan` and `rowspan` of an `mtd`, which
   *   MathML Core gives the same syntax and meaning.
   * - A column or a column group: `*columns` is its `span`, 1 to 1000. Layout reads a group's only where it holds no
   *   column.
   *
   * Any other element spans one of each. A change is reported as a ::GLAY_CHANGE_CHILDREN of the element. Without the
   * callback everything spans one.
   */
  GLAY_Result (*cell_spans)(void * user, GLAY_Node element, uint32_t * columns, uint32_t * rows, GLAY_Error * error);
  /**
   * The alpha of the `<image>` that `shape-outside` or `shape-inside` of `element` (or of its pseudo-element `pseudo`)
   * names, drawn `width` by `height` pixels large (CSS Shapes 1, "Shapes from Image"; at least 1 each). That is one pixel to a
   * device px of the float's content box, or fewer where that would be more than
   * GLAY_Limits::max_shape_pixels. The image is "sized and positioned as if it were a replaced element whose specified width
   * and height are the same as the element's used content box size": it fills the box, its natural size and `object-fit`
   * aside, except as an SVG image keeps its own ratio in the size it is given; one with no natural size (a gradient) is drawn
   * at that size. A larger or smaller image is sampled and not smoothed, as both pinned browsers do it: smoothing would spread its
   * edges into pixels that are then in the shape; where the center of a pixel falls on the edge between two of the image's, it
   * is the one before (to the left, or above), as at a device pixel ratio of 1.5 every third one does. An animated image is its first frame. `*alpha` receives `height` rows of
   * `width` bytes, 0 transparent and 255 opaque, `*stride` bytes from one row to the next, valid until the next call of
   * this callback or the end of the layout call. `*valid` (true on entry) false is an image that failed to load or decode,
   * or that the page may not read (the text asks for a CORS-enabled fetch): there is then no shape, as for `none`. A change
   * of the image is reported as a ::GLAY_CHANGE_STYLE of the element. Without it an image in these properties is refused
   * naming the caller (`-`).
   */
  GLAY_Result (*image_alpha)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, const GMARK_CSS_Value * image, uint32_t width,
      uint32_t height, const uint8_t ** alpha, size_t * stride, bool * valid, GLAY_Error * error);
  /**
   * The computed style of a box of a page: the cascade of the `@page` rules that match `page` (CSS Paged Media 3, 4.4).
   * `area` is ::GLAY_PSEUDO_PAGE for the page context, one of its margin boxes, or ::GLAY_PSEUDO_PAGE_FOOTNOTES. `parent`
   * is the page context's style for the others to inherit from, and NULL for the page context, which inherits from the root element. `size` is the
   * width and height the caller of the layout gives pages, in CSS px: viewport units in these rules, and in what they inherit from the root, are of it, since
   * those of the document are of an area these rules decide (`viewport`). On
   * ::GLAY_OK `*out` is retained for layout, which releases it with gmark_css_computed_free(); a page context always has a
   * style, and so does a footnote area, which is asked for where a page has footnotes; NULL is a margin box no rule names. `*version` is as for `style`. Asked only by a layout in pages, which is
   * refused naming `page_style` without it.
   */
  GLAY_Result (*page_style)(void * user, const GMARK_CSS_Page_Context * page, GLAY_Pseudo area, const GLAY_Unit size[2],
      const GMARK_CSS_Computed_Style * parent, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error);
  /**
   * The cascaded value of an `@page` descriptor for `page`, which is no property and so in no style: `size`,
   * `page-orientation`, `marks`, `bleed` or `page-margin-safety`, by its `name` (NUL-terminated). `area` is ::GLAY_PSEUDO_PAGE, or
   * one of its margin boxes, asked for `page-margin-safety` alone. `*found` false: no rule
   * that matches has it. What `out` points to stays valid until the layout call returns. For a value of one or two lengths
   * (`size: 20em 30em`) `lengths`, two of them, receives what they compute to in CSS px with `style`, that of the page context as `page_style` gave it last: "Values in
   * units of em and ex refer to the page context's font" (CSS Paged Media 3, 7.1). One length is given twice, and for another
   * value they are left alone. Without the callback no descriptor is set, and the page has the size the caller gives.
   */
  GLAY_Result (*page_descriptor)(void * user, const GMARK_CSS_Page_Context * page, GLAY_Pseudo area, const GMARK_CSS_Computed_Style * style,
      const char * name, GMARK_CSS_Atrule_Descriptor * out, double lengths[2], bool * found, GLAY_Error * error);
  /**
   * The element of this tree that a link leads to, for `target-counter()`, `target-counters()` and `target-text()` (CSS
   * Generated Content 3): `url` is the function's computed first argument, in the `content` of `element` or of one of its
   * pseudo-elements, a string or a url(). `*out` is NULL (as on entry) where the link leads out of the document or to nothing, and
   * the function shows nothing then. A change of what a link leads to, as of an element's id, is reported as a change of either element.
   * Without the callback these functions are refused naming the caller (`-`).
   */
  GLAY_Result (*link_target)(void * user, GLAY_Node element, const GMARK_CSS_Value * url, GLAY_Node * out, GLAY_Error * error);
  /**
   * The value as written of the attribute `name` (NUL-terminated, in no namespace) of a MathML `element`: `form` of an
   * `mo`, `accent` of an `mover`. `*value` is NULL (as on entry) where the element has no such attribute; its `*length`
   * bytes need no terminator and stay valid until the caller reports a change of the element or the layout call returns,
   * whichever is first. Layout reads the value by the attribute's own rules. A change of an attribute is reported as a
   * ::GLAY_CHANGE_CHILDREN of the element. Which element it is, `element_name` says. Without the callback a formula is laid
   * out as one with no attributes.
   */
  GLAY_Result (*math_attribute)(void * user, GLAY_Node element, const char * name, const char ** value, size_t * length,
      GLAY_Error * error);
  /**
   * The value of the attribute `name` of a MathML `element` as a `<length-percentage>` (MathML Core, "Types for MathML
   * Attributes in the HTML Namespace"; CSS Values), computed as a declaration of the element would be: a font-relative
   * length is of the font of `style`, the element's computed style as layout has it, and a container-relative one of the
   * element's containers. `*kind` is ::GLAY_LENGTH_NOT_LENGTH (as on entry) where the attribute is absent or its value is
   * not valid, a CSS-wide keyword, `var()`, and `calc()` and the other math functions among those, and ::GLAY_LENGTH_NEEDS_BASIS for a percentage with `basis` NULL.
   * Else `*out` is the length as used, zoomed and in device px, percentages being of `basis`, with `clamped` as for glay_length_resolve().
   * ::GLAY_ERR_UNSUPPORTED is a valid value the caller cannot compute: layout then refuses the element, by `error->field`
   * (step `-`), and lays the rest out. Any other failure fails the layout. Changes are
   * reported as for `math_attribute`. The two callbacks go together: a table with one of them has both.
   */
  GLAY_Result (*math_length)(void * user, GLAY_Node element, const char * name, const GMARK_CSS_Computed_Style * style,
      const GLAY_Unit * basis, GLAY_LengthKind * kind, GLAY_Unit * out, bool * clamped, GLAY_Error * error);
  /**
   * What viewport units are of in the styles that are asked for from now on: `size`, a width and a height in CSS px, which is the page
   * area of the first page in a layout in pages ("The edges of the page area on the first page establish the rectangle that is
   * the initial containing block of the document", CSS Paged Media 3), or NULL for the viewport the caller computes styles
   * with, which each other layout asks for. Layout asks before it reads a style, so a tree of several contexts is told the size of
   * each as each lays out, and their layouts must not run at the same time. `*version` (0 on entry) is a number that is another once
   * the size has been another: a context that finds it moved makes its boxes again, since its styles can no longer be the parents
   * of the tree's (`style_with_parents`).
   * Without the callback the units of the tree's styles are what the caller made them, in pages too.
   */
  GLAY_Result (*viewport)(void * user, const double * size, uint64_t * version, GLAY_Error * error);
  /**
   * The computed style of fragment box number `index`, from 1, of an `element` whose computed `continue` is `fragments` (CSS
   * Overflow 5, "Styling of fragments"): the cascade of the element with that of its `::nth-fragment()` rules for the number over
   * it. `*out` and `*version` are as for `style`; a box always has a style, that of the element where no rule is for it. Its
   * `display` may be `none`: the box is then not made, and is counted. `*inside` (false on entry) is whether what is in the box may have
   * another style than `style` gives it through a rule with the pseudo-element before its subject (`.a::nth-fragment(1) b`,
   * "Styling inside fragments"); what it inherits from the box's style layout sees itself. Without the callback `continue: fragments`
   * is refused naming the caller (`-`).
   */
  GLAY_Result (*fragment_style)(void * user, GLAY_Node element, uint64_t index, GMARK_CSS_Computed_Style ** out, uint64_t * version,
      bool * inside, GLAY_Error * error);
  /**
   * The style of what is in fragment boxes: that `style_with_parents` gives `element` and `pseudo` for these parents, with the rules that
   * apply in the `count` boxes `places` (one for each element above it that has such boxes, in any order). With an `index` that is not 0 it
   * is that of the element's own fragment box of that number, as `fragment_style` gives it, and `pseudo` is ::GLAY_PSEUDO_NONE. Without the
   * callback a fragment box whose contents have other styles than the element's have is refused naming the caller (`-`).
   */
  GLAY_Result (*style_in_fragments)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, uint64_t index, const GLAY_InFragment * places,
      size_t count, const GMARK_CSS_Computed_Style * parent, const GMARK_CSS_Computed_Style * first_line_parent,
      GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error);
  /**
   * Whether the same rules with `::nth-fragment()` before their subject are for what is in the fragment boxes of numbers `a` and `b` of any
   * element, into `*alike`; false where that is not known. Without the callback they are taken not to be, but where `fragment_style` says
   * of both that there is none (`inside`).
   */
  GLAY_Result (*fragments_alike)(void * user, uint64_t a, uint64_t b, bool * alike, GLAY_Error * error);
  /**
   * The scroll target of `element` (CSS Overflow 5, "Scroll markers": what makes an element a scroll marker is the host
   * language's to say, as the HTML `a` element whose link is to an element of the document), or NULL: it is no marker.
   * Asked of the descendants of an element with `scroll-target-group: auto`. NULL: no element is a marker.
   */
  GLAY_Node (*scroll_target)(void * user, GLAY_Node element);
  /**
   * What the scroll markers and scroll buttons are after a layout: which marker of each group is the active one and
   * which way each scroll container can scroll, `count` entries of `controls`, valid for the call. Every button of
   * every scroll container is listed, with a box or without. The tree gives the states to whatever styles it
   * (markup's `state` and `pseudo_state`) and says in `*restyled` whether a style may differ now; layout then makes
   * the boxes again and lays out again, at most four times in one call, keeping the last after that, as a browser
   * shows one frame. A state not listed no longer holds. Not called for a layout in pages, where nothing scrolls.
   * NULL: no marker or button is in any state.
   */
  GLAY_Result (*scroll_states)(void * user, const GLAY_ScrollControl * controls, size_t count, bool * restyled, GLAY_Error * error);
  /**
   * The style `element` and `pseudo` would have in the states `states` (::GLAY_SCROLL_* bits), as `style` gives it:
   * for a `::column::scroll-marker`, whose boxes are of one selector and differ in state. Without the callback they
   * all have the style `style` gives.
   */
  GLAY_Result (*state_style)(void * user, GLAY_Node element, GLAY_Pseudo pseudo, uint32_t states, GMARK_CSS_Computed_Style ** out,
      uint64_t * version, GLAY_Error * error);
} GLAY_StyledTree;

/** @brief No entry of `position-try-fallbacks`: the base styles. */
#define GLAY_POSITION_OPTION_NONE SIZE_MAX

/** @brief The name of a callback ("root", "parent", ...); "unknown" for a number that is not one. Static. */
GLAY_API const char * glay_styled_callback_name(GLAY_StyledCallback callback);

/** @brief Whether the table has a callback: it is there, its `size` reaches the field and the field is not NULL. NULL has none. */
GLAY_API bool glay_styled_tree_has(const GLAY_StyledTree * tree, GLAY_StyledCallback callback);

/**
 * @brief Check the table: it is there, its `size` holds at least `size` and `user`, and every callback a layout needs
 * (all but `replaced`, `html_name`, `counter_style`, `lang`, `image`, `html_rendering`, `style_with_parents`,
 * `containers`, `container_reads`, `container_style`, `feature_values`, `media_assumed`, `url_shape`, `element_name`,
 * `top_layer`, `implicit_anchor`, `tree_scope_parent`, `position_option_style`, `position_option`,
 * `highlight_style`, `anonymous_style`, `cell_spans`, `image_alpha`, `page_style`, `page_descriptor`, `link_target`,
 * `math_attribute`, `math_length`, `viewport`, `fragment_style`, `style_in_fragments`, `fragments_alike`,
 * `scroll_target`, `scroll_states` and `state_style`) is present, those for MathML both or neither.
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
