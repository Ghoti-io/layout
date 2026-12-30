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
 * @file paint.h
 *
 * The order a layout's fragments are painted in (CSS Positioned Layout 4, "Painting order", which replaces CSS 2
 * Appendix E): the stacking contexts of the document and, in each, the backgrounds and borders, the text and the
 * replaced content in the order they are drawn, each with where it is and what clips, scrolls, transforms and sticks
 * it. Painting draws the list from its start to its end; hit testing walks it from its end. The document's contexts come
 * first and then each box of the top layer, its `::backdrop` before it, as a context of its own. Every length is in device
 * px, as the fragments' are (unit.h).
 *
 * Layout says only that a box makes a stacking context. What an effect looks like (opacity, filters, masks, clip
 * paths, blending) is the painter's, read from the item's box's style.
 */

#ifndef GHOTI_IO_GLAY_PAINT_H
#define GHOTI_IO_GLAY_PAINT_H

#include <ghoti.io/layout/context.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/fragment_index.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief What one item of a paint list is. */
typedef enum GLAY_PaintKind {
  /**
   * A stacking context begins: what follows, up to its ::GLAY_PAINT_CONTEXT_END, is drawn as one group.
   *
   * A box that is divided between fragmentainers and has an effect (`opacity`, a filter, a blend mode, a clip path, a mask, a transform,
   * a perspective, the property `clip`) has a pair for each of its fragments, one after the other, with what is in that fragment: an
   * effect is applied per fragment (CSS Fragmentation 3, 5.5). A departure, as in the browsers: where `mix-blend-mode` is the
   * only effect and no page holds two of the fragments, a list of several pages has one pair for what it shows of all of them. `fragment` and `rect` are that fragment's, also where the box had ended
   * before it and it only holds what overflows, and `copy` tells the places of a repeated header. A context without an effect has one pair,
   * which names its first fragment.
   *
   * A `::first-line` with an `opacity` below 1 has a pair too, which GLAY_PaintItem::first_line tells: the pseudo-element is an inline box
   * round what is on its line (CSS Pseudo-Elements 4, 2.1), and so a stacking context. In it is all that is on the line, of an inline box
   * that goes on in the next only the part on this one, and the floats and positioned boxes that stand in the line's text. `box`
   * is the block container the line is formatted in, whose glay_box_first_line_style() has the opacity, and `fragment` the line's.
   */
  GLAY_PAINT_CONTEXT_BEGIN = 1,
  GLAY_PAINT_CONTEXT_END, ///< It ends.
  /**
   * A box that is painted as if it made a stacking context, though it makes none (a positioned box with `z-index:
   * auto`, an inline block, a float): its own content, together. Its positioned descendants and the stacking contexts in it are
   * not inside the pair; they are its parent context's.
   */
  GLAY_PAINT_CONTAINER_BEGIN,
  GLAY_PAINT_CONTAINER_END, ///< It ends.
  GLAY_PAINT_CANVAS,        ///< The root element's background, over the whole canvas.
  GLAY_PAINT_DECORATIONS,   ///< One fragment's background and borders.
  GLAY_PAINT_CONTENT,       ///< One replaced element's content, or the document a frameset's `frame` shows.
  /**
   * One text box's text on one line: its decorating lines and its glyphs. `fragment` is the line's, `box` the text
   * run's, and `rect` what one run of it covers (a box split by direction or by face has several). A line with no text
   * box that has something to draw all the same (a block overflow ellipsis, a mark of `text-overflow`, a leader) has one
   * item, whose `box` is the line's block container and whose `rect` is the line's. An atomic inline `text-overflow` hides
   * has no item.
   */
  GLAY_PAINT_TEXT,
  /**
   * The outlines of the boxes drawn since the matching begin that no inner pair drew (outlines a painter keeps out of
   * band are drawn here). It comes after what is in flow in the group and before its positioned boxes with `z-index:
   * auto` and its stacking contexts of zero or positive `z-index`, which are over the outlines.
   */
  GLAY_PAINT_OUTLINES,
  /**
   * The rules in one container's gaps (glay_fragment_gaps()), over the container's own background and borders and under
   * everything in it (CSS Gap Decorations 1, "Gap decoration painting order"). `rect` is the container's border box,
   * and the chain its content's: they scroll and are clipped with it.
   */
  GLAY_PAINT_GAPS,
  /**
   * One run of the text of a ruby annotation on one line. `fragment` is the line's, `annotation` the annotation's index there and `index`
   * the run's in it (glay_text_annotation_run()), `box` the box whose text it is, as a ::GLAY_PAINT_TEXT's, and `rect` the run's.
   * It is where that box is in tree order: over the annotation's base, under the line's text after it, and with the box round it that is
   * positioned or makes a stacking context.
   */
  GLAY_PAINT_ANNOTATION,
  /**
   * The borders of a table in the collapsed model (glay_fragment_table()), over the backgrounds of all its parts and over
   * the blocks in its cells, under their floats and text. `fragment` is the grid's and `rect` its border box.
   */
  GLAY_PAINT_TABLE_BORDERS,
  /**
   * The background a `::first-line` gives its line (CSS Pseudo-Elements 4, 2.1): of the fictional inline box around the
   * line's content, over its block's background and the floats and under what is on the line. `fragment` is the line's, `box` the block
   * container the line is formatted in, which has the style (glay_box_first_line_style()), and `rect` the inline box's: along the line the
   * content but for spaces that hang at its end, across it the content area of the `::first-line`'s font. A line with nothing
   * on it has no item; there is one whether or not the `::first-line` has a background.
   */
  GLAY_PAINT_FIRST_LINE,
  /**
   * The borders between the frames of a `frameset` (HTML, "Frames and framesets"): they lie in the space between the columns
   * and between the rows of its grid (glay_fragment_frameset()), not in all its frames leave free of `rect`, its border box.
   * Whether a border is drawn there and in what color is for the frames beside it to say, and the frameset
   * (GLAY_HtmlRendering::frame_border, ::GLAY_HtmlRendering::frame_border_color). There is no item without such a space.
   */
  GLAY_PAINT_FRAME_BORDERS,
  /**
   * A page's `marks` (CSS Paged Media 3), where its sheet has room for them outside the bleed area. `box` and `fragment` are the page
   * box's, and `rect` is the sheet; which marks they are is in GLAY_LayoutOutputs::page_sheet. It is the last of a page's list, and the one
   * item that the bleed area does not clip.
   */
  GLAY_PAINT_PAGE_MARKS,
  /**
   * Something the layout mode of `fragment` draws of its own, in the color of `box`: a graphical item of a math box
   * (glay_fragment_math()), `index` its place there and `rect` what it covers. It comes after the text and backgrounds of
   * the box and of all in it that no inner stacking context holds (MathML Core, "Stacking contexts").
   */
  GLAY_PAINT_MODE,
  /**
   * One row, row group, column or column group of a table, which has a ::GLAY_PAINT_DECORATIONS item of none. Its
   * background shows in the table's cells alone, over the table's own and under theirs (CSS 2, 17.5.1), and it has no
   * borders of its own in the separated model. `rect` is its box, in which its background is positioned.
   */
  GLAY_PAINT_TABLE_PART,
  /**
   * The background of a page, under everything else on it (CSS Paged Media 3, "Page Backgrounds and Painting Order"). `box`
   * and `fragment` are the page box's, and `rect` is the bleed area, which without a larger sheet is the whole page, its margins too, and which the background covers "regardless
   * of `background-clip`"; it is positioned in the page box's padding area, which lies in the border box that
   * ::GLAY_PAINT_PAGE_BORDERS gives. It comes before the root element's group, and the first of a page's list.
   */
  GLAY_PAINT_PAGE_BACKGROUND,
  /**
   * The borders of a page, over its canvas and under all of the document's contents. `box` and `fragment` are the page box's
   * and `rect` its border box. It follows ::GLAY_PAINT_CANVAS, and like that, which "is drawn as the page box's background", it
   * comes before the root element's group on a page and is no part of it.
   */
  GLAY_PAINT_PAGE_BORDERS,
  /**
   * What the outline of a table that has captions goes round: `box` and `fragment` are those of its wrapper, whose style is the table's, and
   * `rect` holds the grid and the captions with their margins. (CSS Tables 3 has the outline round the grid; browsers have the captions in
   * it.) Nothing is drawn at the item, which has its place in the order of the outlines. Every fragment of the wrapper has one, also one that
   * no piece of the grid is in. A table without captions has none: its outline goes round the rect of its ::GLAY_PAINT_DECORATIONS.
   */
  GLAY_PAINT_TABLE_OUTLINE
} GLAY_PaintKind;

/** @brief The last value of ::GLAY_PaintKind. */
#define GLAY_PAINT_LAST GLAY_PAINT_TABLE_OUTLINE

/** @brief The step of the painting algorithm an item is drawn in, within the nearest stacking context around it. */
typedef enum GLAY_PaintPhase {
  GLAY_PAINT_PHASE_ROOT = 1,   ///< The context's own box: its background and borders.
  GLAY_PAINT_PHASE_NEGATIVE,   ///< Stacking contexts with a negative `z-index`.
  GLAY_PAINT_PHASE_BLOCKS,     ///< In-flow, non-positioned block-level descendants' backgrounds and borders.
  GLAY_PAINT_PHASE_FLOATS,     ///< Floats that are not positioned and make no stacking context, each painted as one.
  GLAY_PAINT_PHASE_CONTENT,    ///< In-flow content: line boxes and replaced elements.
  GLAY_PAINT_PHASE_POSITIONED, ///< Positioned boxes with `z-index: auto` or 0, and other contexts at that level.
  GLAY_PAINT_PHASE_POSITIVE,   ///< Stacking contexts with a positive `z-index`.
  GLAY_PAINT_PHASE_OUTLINES    ///< Outlines. Their item comes before those of ::GLAY_PAINT_PHASE_POSITIONED and ::GLAY_PAINT_PHASE_POSITIVE.
} GLAY_PaintPhase;

/** @brief What a node of a paint list's chains does to what is under it. */
typedef enum GLAY_PaintNodeKind {
  GLAY_PAINT_NODE_ROOT = 1, ///< The viewport: node 0, the end of every chain, and where a fixed box's chain starts.
  /**
   * A scroll container: what is under it is clipped to `rect`, its scrollport, and moved back by its scroll offset,
   * which the caller holds.
   */
  GLAY_PAINT_NODE_SCROLL,
  /**
   * Clipped to `rect` in the axes `clip_x` and `clip_y` name (`overflow: clip`, paint containment). Over a float in a line-clamp
   * container it is the container's block-end content edge (CSS Overflow 4): one axis, `rect` going 1048576 px back from it.
   */
  GLAY_PAINT_NODE_CLIP,
  /**
   * A transform or a perspective: a point under it is mapped through `matrix`, which is in the list's coordinates.
   * Where `flattens` is set, the mapped point's z is then dropped: the parent does not preserve 3D.
   */
  GLAY_PAINT_NODE_TRANSFORM,
  /**
   * A sticky box: what is under it is moved by the shifts glay_fragment_sticky_shifts() reports for `fragment`, summed
   * over the scroll containers above it, and by `fixed_x` and `fixed_y`.
   */
  GLAY_PAINT_NODE_STICKY,
  /**
   * An anchor-positioned box that compensates for scroll (CSS Anchor Positioning 1, "default scroll shift"): what is
   * under it follows its default anchor. In each axis it compensates in, it is moved by what the chain of node `anchor`
   * moves its content by (the scroll offsets and sticky shifts on it, and the shifts of any node of this kind) less what
   * the chain of `parent` does, plus `remembered_x` or `remembered_y`. Work each node's chain out once and keep it: an
   * anchor's chain may hold further anchor nodes, and walking them afresh from each is exponential in their depth.
   */
  GLAY_PAINT_NODE_ANCHOR,
  /**
   * The `clip` property of an absolutely positioned box (CSS Masking 1, Appendix A): the box and everything under it is
   * clipped to `rect`, which can be empty. A box fixed to the viewport is clipped by every such ancestor too, and has a node
   * of its own for each, whose `rect` is in the coordinates of the node `space`: scrolling an ancestor moves the clip
   * and not the box. Where `grouped` is set the box is a stacking context, whose filter comes before its clip ("Order of
   * Operations"): the clip then belongs round the result of its whole group, fixed boxes included, and not round each item.
   */
  GLAY_PAINT_NODE_CLIP_RECT
} GLAY_PaintNodeKind;

/** @brief One node: a step of the chain from an item to the viewport. */
typedef struct GLAY_PaintNode {
  GLAY_PaintNodeKind kind;          ///< What it does.
  size_t parent;                    ///< The next node toward the root; 0 for node 0.
  const GLAY_Fragment * fragment;   ///< Whose scroll, clip, transform or sticky position it is; NULL for node 0.
  GLAY_PhysicalRect rect;           ///< The scrollport, the clip rectangle, or the fragment's border box.
  /** A ::GLAY_PAINT_NODE_CLIP: the axes it clips. A ::GLAY_PAINT_NODE_ANCHOR: the axes it compensates in. */
  bool clip_x, clip_y;
  bool flattens;                    ///< A ::GLAY_PAINT_NODE_TRANSFORM: see the kind.
  GLAY_FragmentTransform matrix;    ///< A ::GLAY_PAINT_NODE_TRANSFORM: the matrix, column-major.
  /** A ::GLAY_PAINT_NODE_ANCHOR: the default anchor's chain (a node that may come after this one in the list). */
  size_t anchor;
  GLAY_Unit remembered_x, remembered_y; ///< A ::GLAY_PAINT_NODE_ANCHOR: the default anchor's remembered scroll offset.
  GLAY_Unit fixed_x, fixed_y;       ///< A ::GLAY_PAINT_NODE_STICKY: its shift by the page it is on, whatever is scrolled (glay_page_sticky_shifts()).
  size_t space;                     ///< A ::GLAY_PAINT_NODE_CLIP_RECT: the node whose content `rect` is placed in; a lower index.
  bool grouped;                     ///< A ::GLAY_PAINT_NODE_CLIP_RECT: see the kind.
} GLAY_PaintNode;

/** @brief One item of a paint list. */
typedef struct GLAY_PaintItem {
  GLAY_PaintKind kind;            ///< What it is.
  GLAY_PaintPhase phase;          ///< The step it is drawn in.
  int32_t z_index;                ///< A ::GLAY_PAINT_CONTEXT_BEGIN or its end: the context's stack level.
  const GLAY_Box * box;           ///< The box drawn or grouped; in an atomic inline on a `::first-line`'s line, that line's copy of it, with the styles it has there.
  const GLAY_Fragment * fragment; ///< Its fragment (a text or annotation item's line); NULL for a group whose box has none.
  size_t annotation;              ///< A ::GLAY_PAINT_ANNOTATION: its index among the line's annotations; 0 for any other.
  size_t index;                   ///< A ::GLAY_PAINT_MODE: its index among the items of its fragment; a ::GLAY_PAINT_ANNOTATION: the run's among its annotation's; 0 for any other.
  size_t node;                    ///< The chain it is drawn through: an index for glay_paint_list_node().
  /**
   * 0, or a number for the ::GLAY_FRAGMENT_REPEATED fragment it is in: a table's header or footer that a later fragmentainer
   * shows over again. The places are numbered from 1 in tree order, all rows of one place alike. @p fragment can be the same
   * one in all of them, so it takes both to tell a line's or a box's items in one place from those in another.
   */
  size_t copy;
  /**
   * Whether the pages before show it too. What no break divides and no page holds is on several pages, each of which has the whole of it, moved
   * so that its next slice is on the page: a monolithic box and all in it, or one line. So the item is no further fragment of its box.
   */
  bool again;
  /** A ::GLAY_PAINT_DECORATIONS of a table's grid: the table has captions, and its outline is that of the ::GLAY_PAINT_TABLE_OUTLINE. */
  bool captioned;
  /** A ::GLAY_PAINT_CONTEXT_BEGIN or its end: it is no box's, but that of the `::first-line` of @p box, on the line @p fragment. */
  bool first_line;
  /**
   * Which page it is of: an index into the pages glay_context_paint_list_page() was given, 0 in any other list. What a page shows of another is
   * drawn where the other would have it if it followed (or came before) without a gap.
   */
  size_t page;
  /**
   * Physical, from the top left corner of the layout's root fragment, as laid out: before scrolling, sticky shifts and
   * transforms, which the chain applies.
   */
  GLAY_PhysicalRect rect;
  /** The element whose 3D rendering context the box is in (CSS Transforms 2, 4); NULL when it is in none. */
  const GLAY_Box * rendering_context;
  /**
   * Whether @p margin is what layout used: false where the fragment's parent recorded none (the root's, a group whose box
   * has no fragment).
   */
  bool has_margin;
  /**
   * The margins the box was laid out with, a percentage or `auto` one solved, physical: top, right, bottom, left, in the
   * order of GMARK_CSS_Side, with the element's effective zoom in them, as in the padding of glay_fragment_padding().
   */
  GLAY_Unit margin[4];
} GLAY_PaintItem;

/** @brief A layout's paint order; glay_paint_list_destroy() frees it. */
typedef struct GLAY_PaintList GLAY_PaintList;

/**
 * @brief The paint order of the context's latest layout.
 *
 * `result` must be the one the latest glay_context_layout() (or glay_context_layout_embedded()) of `context` gave:
 * its fragments name the context's boxes, which a later layout may make again. A page's result (GLAY_Page::result) may be of
 * any page laid out since page 1, for as long as no change was reported in between. The list holds what it needs of the
 * result's fragments, and its boxes are valid for as long as the result's are.
 *
 * @param context The context that made `result`.
 * @param result The layout to list.
 * @param out Receives the list.
 * @param error Receives the failure; may be NULL.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a NULL argument, or no layout), ::GLAY_ERR_LIMIT or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_context_paint_list(const GLAY_Context * context, const GLAY_LayoutResult * result,
    GLAY_PaintList ** out, GLAY_Error * error);
/**
 * @brief The paint order of a page, with what other pages move onto it.
 *
 * "In order to reduce dataloss when printing, the separation and transfer of page boxes should occur last" (CSS Fragmentation 4, 5.4): the
 * pages are one picture, cut at the page breaks. What a transform, a relative offset or a negative margin moves past the end of its page, or
 * before its start, and a shadow or an outline there, is on the pages it comes to. Where nothing of another page is on this one, the list is that
 * of glay_context_paint_list().
 *
 * @param context The context that made the pages.
 * @param pages The results (GLAY_Page::result) of all pages of the document, in order, as glay_context_pages_settled() has them. The list holds
 *   what it needs of them.
 * @param count How many.
 * @param index Which one to list.
 * @param out Receives the list.
 * @param error Receives the failure; may be NULL.
 * @return As glay_context_paint_list(); ::GLAY_ERR_INVALID too for an `index` past the end and for a result that is no page.
 */
GLAY_API GLAY_Result glay_context_paint_list_page(const GLAY_Context * context, const GLAY_LayoutResult * const * pages, size_t count, size_t index,
    GLAY_PaintList ** out, GLAY_Error * error);

/**
 * @brief glay_context_paint_list_page() of a document whose pages are not all at hand (glay_page_ledger_create()).
 *
 * @param pages As many as glay_page_ledger_count(): the result of each page at hand at its place, and NULL for the others. Page `index`
 *   and each that glay_page_ledger_needs() names for it are given, and each given one has passed glay_page_ledger_check().
 * @return As glay_context_paint_list(); ::GLAY_ERR_INVALID too for an `index` past the end and for a needed page that was not given.
 */
GLAY_API GLAY_Result glay_context_paint_list_recorded(const GLAY_Context * context, const GLAY_PageLedger * ledger,
    const GLAY_LayoutResult * const * pages, size_t index, GLAY_PaintList ** out, GLAY_Error * error);
/** @brief How many items the list has. 0 for NULL. */
GLAY_API size_t glay_paint_list_count(const GLAY_PaintList * list);
/** @brief Item `index`, in paint order; NULL past the end. Valid while the list is. */
GLAY_API const GLAY_PaintItem * glay_paint_list_item(const GLAY_PaintList * list, size_t index);
/** @brief How many chain nodes the list has, node 0 among them. 0 for NULL. */
GLAY_API size_t glay_paint_list_node_count(const GLAY_PaintList * list);
/** @brief Node `index`; NULL past the end. A node's parent comes before it. Valid while the list is. */
GLAY_API const GLAY_PaintNode * glay_paint_list_node(const GLAY_PaintList * list, size_t index);
/** @brief Free a list. NULL is allowed. */
GLAY_API void glay_paint_list_destroy(GLAY_PaintList * list);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_PAINT_H
