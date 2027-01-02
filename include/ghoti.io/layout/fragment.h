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
 * @file fragment.h
 *
 * What a layout returns (design.md §3, §4, §5): the fragment, its break token, and the
 * propagated outputs, gathered in a layout result that also carries the dependency report
 * and the space it was made for, so it can be cached and reused on its own.
 *
 * Fragments, break tokens and results are **immutable once made and reference-counted**,
 * with atomic counts, so a sealed tree is shared across threads with no lock and a
 * relayout shares every unchanged subtree. Dropping the last reference to a tree frees it
 * without recursion, so a tree as deep as the depth limit allows is freed on any C stack.
 *
 * Offsets are logical, in the parent fragment's writing mode; a fragment's size is in its
 * own (glay_fragment_size_in() reads it in another); physical rectangles are derived at the
 * edge (geometry.h). Every length is in 1/64 device px (unit.h), and glay_layout_result_device_pixel_ratio() says how many
 * of those px a CSS px has.
 */

#ifndef GHOTI_IO_GLAY_FRAGMENT_H
#define GHOTI_IO_GLAY_FRAGMENT_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/break.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief A box of the box tree (box.h). */
typedef struct GLAY_Box GLAY_Box;

/* ---- break token ---- */

/** @brief Where a layout that did not finish stopped (design.md §5): immutable, reference-counted. */
typedef struct GLAY_BreakToken GLAY_BreakToken;

/** @brief Why a box stopped. */
typedef enum GLAY_BreakCause {
  GLAY_BREAK_CAUSE_ROOM = 0, ///< It ran out of room: an unforced break.
  GLAY_BREAK_CAUSE_FORCED,   ///< A forced break: ::GLAY_BreakTokenInit::wish says of what.
  /** A box that spans the columns (`column-span`) comes next, which ends the row of columns: the token's last descendant
      is that box's, with ::GLAY_BreakTokenInit::before set. */
  GLAY_BREAK_CAUSE_SPANNER,
  /** Content that no break divides, sliced through the earlier fragmentainers, ends in this one inside a box whose
      edges are cloned: the box ends after it and goes on below, so that it has two fragments in one fragmentainer. */
  GLAY_BREAK_CAUSE_SLICE_END
} GLAY_BreakCause;

/** @brief What a break token holds. Start from a zeroed one; only `box` has to be set. */
typedef struct GLAY_BreakTokenInit {
  const GLAY_Box * box;
  GLAY_Unit consumed_block_size; ///< The block size laid out before the break, over every fragment so far.
  /** The mode's own resume state (for inline content, the byte and line count), copied; NULL when `data_size` is 0. Tokens
      are compared by these bytes, so padding in it is zeroed. */
  const void * data;
  size_t data_size;
  /** The break tokens of the children that broke, one for each parallel flow; each gains a reference. Those of flows
      parallel to the box's own content (a float, a box that has `ended`) come first, in tree order, and the child its
      content goes on in, if there is one, last. */
  GLAY_BreakToken * const * children;
  size_t child_count;
  bool before;        ///< The box broke before it started: it has no fragment yet, and resuming it lays it out from its start.
  /** With `before`, of a float: so did every float after it that its parent met, up to the box of the parent's next child token or, with
      none, to the last (CSS 2, 9.5.1, rule 5: none is above one before it). One token stands for them all, however many wait. */
  bool rest;
  bool finished;      ///< Its own content is all laid out, and only what is in `children`, or the rest of its own block size, is left.
  /** Its own block size is all laid out, and what is left overflows it: a flow parallel to what follows the box (CSS
      Fragmentation 4, "Parallel Fragmentation Flows"), so its parent goes on past it in the same fragmentainer. */
  bool ended;
  GLAY_BreakCause cause;
  GLAY_BreakWish wish;   ///< With ::GLAY_BREAK_CAUSE_FORCED: what was to break, and the side of the page to go on on.
  /** What the mode found once for all the box's fragments (a flex container's main sizes, a grid's tracks, a table's
      columns), shared by its tokens: immutable, and counted by the mode through the two functions. NULL: none. */
  void * record;
  void (*record_ref)(void * record);
  void (*record_unref)(void * record);
  /** The positioned boxes the box is the containing block of that go on in a later fragmentainer, or begin in one: flows parallel to
      its own that have no token in `children`, as they are no children of the box. Kept as `record` is. NULL: none. */
  void * held;
  void (*held_ref)(void * held);
  void (*held_unref)(void * held);
} GLAY_BreakTokenInit;

/**
 * @brief Make a break token. Its reference count is 1.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no `init`, box or `out`, NULL data or children with a size, a NULL child, a
 *   negative consumed size, one that is not zero with `before`, `ended` with `before`, `rest` without it, a cause outside the enumeration, a record or `held` without its
 *   two functions, `held` with `before`), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_break_token_create(const GLAY_Allocator * allocator, const GLAY_BreakTokenInit * init,
    GLAY_BreakToken ** out, GLAY_Error * error);
GLAY_API GLAY_BreakToken * glay_break_token_ref(GLAY_BreakToken * token);
GLAY_API void glay_break_token_unref(GLAY_BreakToken * token);
/** @brief The box it was made for. The token holds no reference: once the box tree is made again this is an address and no box,
 * and glay_resume() refuses the token, as it does after a change of the box or of anything below it. */
GLAY_API const GLAY_Box * glay_break_token_box(const GLAY_BreakToken * token);
GLAY_API GLAY_Unit glay_break_token_consumed_block_size(const GLAY_BreakToken * token);
/** @brief The mode's resume state; `*size` receives its length. */
GLAY_API const void * glay_break_token_data(const GLAY_BreakToken * token, size_t * size);
GLAY_API size_t glay_break_token_child_count(const GLAY_BreakToken * token);
GLAY_API const GLAY_BreakToken * glay_break_token_child(const GLAY_BreakToken * token, size_t index);
/** @brief Whether the box broke before it started (::GLAY_BreakTokenInit::before). */
GLAY_API bool glay_break_token_before(const GLAY_BreakToken * token);
/** @brief Whether the floats after it wait with it (::GLAY_BreakTokenInit::rest). */
GLAY_API bool glay_break_token_rest(const GLAY_BreakToken * token);
/** @brief Whether the box's own content is all laid out (::GLAY_BreakTokenInit::finished). */
GLAY_API bool glay_break_token_finished(const GLAY_BreakToken * token);
/** @brief Whether the box's own block size is all laid out, and only overflow is left (::GLAY_BreakTokenInit::ended). */
GLAY_API bool glay_break_token_ended(const GLAY_BreakToken * token);
GLAY_API GLAY_BreakCause glay_break_token_cause(const GLAY_BreakToken * token);
/** @brief What a forced break was to break; zeroed for any other cause. */
GLAY_API GLAY_BreakWish glay_break_token_wish(const GLAY_BreakToken * token);
/** @brief The mode's shared record, or NULL. It lives as long as the token. */
GLAY_API const void * glay_break_token_record(const GLAY_BreakToken * token);
/** @brief The positioned boxes that go on or begin later (::GLAY_BreakTokenInit::held), or NULL. It lives as long as the token. */
GLAY_API const void * glay_break_token_held(const GLAY_BreakToken * token);
/** @brief Whether nothing but positioned boxes is left: the box has ended, and so has every box a token in it is of. Such a break
 * divides no flow, so it is none that `break-inside` avoids. */
GLAY_API bool glay_break_token_positioned(const GLAY_BreakToken * token);
/**
 * @brief Whether resuming from either token gives the same layout: every member the same, the data by its bytes, the
 * boxes, the record and `held` by identity (a box as it was when the token was made), and the children in turn. NULL equals only NULL.
 *
 * It also answers false when there is no memory to compare with: a caller that then lays out again is still right.
 */
GLAY_API bool glay_break_token_equal(const GLAY_BreakToken * a, const GLAY_BreakToken * b);

/* ---- fragment ---- */

/** @brief A box's laid-out piece: immutable, reference-counted. */
typedef struct GLAY_Fragment GLAY_Fragment;

/** @brief A box's first and last baselines, each present or not, as block offsets in the fragment. */
typedef struct GLAY_Baselines {
  bool has_first;
  bool has_last;
  GLAY_Unit first;
  GLAY_Unit last;
} GLAY_Baselines;

/** @brief A used value of `overflow-x` or `overflow-y` (CSS Overflow 3, 3), in a fragment's own axes. */
typedef enum GLAY_Overflow {
  GLAY_OVERFLOW_VISIBLE = 0, ///< Content is not clipped.
  GLAY_OVERFLOW_HIDDEN,      ///< Clipped to the scrollport; scrollable by the caller's program, with no scrollbar.
  GLAY_OVERFLOW_CLIP,        ///< Clipped to the overflow clip edge; not a scroll container in this axis.
  GLAY_OVERFLOW_SCROLL,      ///< A scroll container that always shows a scrollbar in this axis.
  GLAY_OVERFLOW_AUTO         ///< A scroll container that shows a scrollbar in this axis when its content overflows it.
} GLAY_Overflow;

/**
 * @brief What a box whose `overflow` is not `visible` in both axes does with its content (CSS Overflow 3, 2 and 3), in
 * its fragment's coordinates and writing mode. The fragment's overflow (glay_fragment_overflow()) is then the
 * scrollable overflow rectangle of its content: for a scroll container the area its scrollport scrolls over (its
 * padding box, its content and its in-flow content's end padding), and for a box that clips its content to the overflow
 * clip edge in an axis, cut there. What such a box adds to its ancestors' scrollable overflow is its border box in each
 * axis it does not leave visible.
 */
typedef struct GLAY_FragmentScroll {
  GLAY_Overflow inline_axis;    ///< The used overflow along the fragment's inline axis.
  GLAY_Overflow block_axis;     ///< Along its block axis.
  bool scroll_container;        ///< Either axis is hidden, scroll or auto.
  GLAY_LogicalRect scrollport;  ///< The padding box less the scrollbar gutters: what the scroll offset moves the content under.
  /** The overflow clip edge (CSS Overflow 4, `overflow-clip-margin`) in each axis that is `clip`; the padding box in the others. */
  GLAY_LogicalRect clip;
  GLAY_Unit gutter_inline_start, gutter_inline_end, gutter_block_start, gutter_block_end; ///< The scrollbar gutters, each side.
  bool inline_scrollbar;        ///< A scrollbar that scrolls the inline axis is shown (in the block-end gutter).
  bool block_scrollbar;         ///< A scrollbar that scrolls the block axis is shown (in the inline-end gutter).
  /** How far before the scrollport's block-start edge its scrolling area reaches: the overflow there is unreachable
      unless content alignment adjusts it (CSS Overflow 3, 2.2), as `align-content` does for an overflowing subject
      (CSS Box Alignment 3, 5.3). Zero otherwise. The fragments are at the initial scroll position, the scroll origin
      position, so the scroll offset there is this far from the scrolling area's start. */
  GLAY_Unit block_start_reach;
  /** The same in the inline axis. A flex container that lays an axis out in reverse (`row-reverse`, `column-reverse`,
      `wrap-reverse`) has its scroll origin at that axis's end (CSS Overflow 3, 2.3): its scrolling area reaches toward
      the start side by what overflows there, and ends at the scrollport's end. Zero otherwise. */
  GLAY_Unit inline_start_reach;
  /** Of an initial containing block's fragment, how far from the scroll origin what is in it reaches, in each axis: the
      root's margin box and the scrollable overflow of what the block contains, fixed boxes apart, and not the block's own
      size. glay_result_content_size() reads it. Zero for any other fragment. */
  GLAY_LogicalSize content_extent;
} GLAY_FragmentScroll;

/**
 * @brief A 3D transformation matrix (CSS Transforms 2): sixteen numbers, column by column as `matrix3d()` lists them, that
 * map a point (x, y, z, 1) of a fragment's own physical coordinate space, in device px, with x to the right, y down and the
 * origin at the fragment's border box's top-left corner, to the homogeneous point it is drawn at in the same space.
 */
typedef struct GLAY_FragmentTransform {
  double m[16];
} GLAY_FragmentTransform;

/** @brief A fragment being made; glay_fragment_builder_finish() seals it. */
typedef struct GLAY_FragmentBuilder GLAY_FragmentBuilder;

/**
 * @brief Start a fragment of `box` (NULL for an anonymous fragment such as a line box), laid out in `flow`.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no `out`, or a flow outside markup's enumerations), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_builder_create(const GLAY_Allocator * allocator, const GLAY_Box * box,
    const GMARK_CSS_Flow * flow, GLAY_FragmentBuilder ** out, GLAY_Error * error);

/** @brief The fragment's size, in its own writing mode. A negative size is ::GLAY_ERR_INVALID. */
GLAY_API GLAY_Result glay_fragment_builder_set_size(GLAY_FragmentBuilder * builder, GLAY_LogicalSize size,
    GLAY_Error * error);

/** @brief Add a child at `offset` (in this fragment's writing mode); the child gains a reference. */
GLAY_API GLAY_Result glay_fragment_builder_add_child(GLAY_FragmentBuilder * builder, GLAY_Fragment * child,
    GLAY_LogicalOffset offset, GLAY_Error * error);

/**
 * @brief Mark the child at `index` visually suppressed (CSS Overflow 4, `continue: collapse`): laid out, but not painted,
 * and adding nothing to the fragment's scrollable overflow, its baselines or its automatic size. An index past the
 * children added is ::GLAY_ERR_INVALID.
 */
GLAY_API GLAY_Result glay_fragment_builder_suppress_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Error * error);

/**
 * @brief Mark the child at `index` fixed to the viewport (a `position: fixed` box whose containing block is the initial
 * fixed containing block, CSS Positioned Layout 3): it does not move when the document scrolls, and it is in no scroll
 * container's scrollable overflow. An index past the children added is ::GLAY_ERR_INVALID.
 */
GLAY_API GLAY_Result glay_fragment_builder_fix_child(GLAY_FragmentBuilder * builder, size_t index, GLAY_Error * error);

GLAY_API void glay_fragment_builder_set_baselines(GLAY_FragmentBuilder * builder, GLAY_Baselines baselines);

/** @brief The scrollable overflow rectangle, in this fragment's coordinates. A negative size is ::GLAY_ERR_INVALID. */
GLAY_API GLAY_Result glay_fragment_builder_set_overflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect overflow,
    GLAY_Error * error);

/**
 * @brief What the box does with its overflow (copied). Not set: its overflow is `visible` in both axes. A negative size
 * in either rectangle or a negative gutter is ::GLAY_ERR_INVALID.
 */
GLAY_API GLAY_Result glay_fragment_builder_set_scroll(GLAY_FragmentBuilder * builder, const GLAY_FragmentScroll * scroll,
    GLAY_Error * error);

/**
 * @brief The box's current transformation matrix (CSS Transforms 2, 6), copied; NULL clears it. What the fragment adds
 * to its parent's scrollable overflow is its own (its border box when it is a scroll container) under it, and under the
 * parent's perspective (glay_fragment_builder_set_perspective()). A number that is not finite is ::GLAY_ERR_INVALID.
 */
GLAY_API GLAY_Result glay_fragment_builder_set_transform(GLAY_FragmentBuilder * builder, const GLAY_FragmentTransform * transform,
    GLAY_Error * error);

/**
 * @brief The perspective matrix the box gives its children (CSS Transforms 2, 6: `perspective` and
 * `perspective-origin`), in this fragment's coordinates as a transform is in its own; copied, NULL clears it. A number
 * that is not finite is ::GLAY_ERR_INVALID.
 */
GLAY_API GLAY_Result glay_fragment_builder_set_perspective(GLAY_FragmentBuilder * builder,
    const GLAY_FragmentTransform * perspective, GLAY_Error * error);

/** @brief Set when a length in this fragment saturated (design.md §2). A child's flag is not copied up; read each. */
GLAY_API void glay_fragment_builder_set_clamped(GLAY_FragmentBuilder * builder, bool clamped);

/** @brief The break token, when the box did not finish; it gains a reference. NULL clears it. */
GLAY_API void glay_fragment_builder_set_break_token(GLAY_FragmentBuilder * builder, GLAY_BreakToken * token);

/** @brief Which of its box's fragments a fragment is (glay_fragment_part()). */
typedef enum GLAY_FragmentPart {
  GLAY_FRAGMENT_FIRST = 0, ///< The first, or the only one.
  GLAY_FRAGMENT_CONTINUED, ///< One that goes on from an earlier one.
  /** The whole box over again, in a later fragmentainer: a table's repeated header or footer. (A fixed box that is on every page is told by
      GLAY_PaintItem::again.) It has no part in the box's size or its client rectangles, which are those of the box's other fragments. */
  GLAY_FRAGMENT_REPEATED,
  /** Of no block size, in a fragmentainer that the box is not in: round a positioned box that begins there and is in it, which its effects are
      on. Nothing else is in it, nothing of its own is painted, and it is none of the box's client rectangles. */
  GLAY_FRAGMENT_AHEAD
} GLAY_FragmentPart;

/**
 * @brief Say which of its box's fragments this is; unset, the first. `consumed` is the block size of the box in the
 * fragments before a continued one, and zero for any other.
 * @return ::GLAY_OK, or ::GLAY_ERR_INVALID for a part outside the enumeration, or a consumed size that is negative or
 *   does not belong.
 */
GLAY_API GLAY_Result glay_fragment_builder_set_part(GLAY_FragmentBuilder * builder, GLAY_FragmentPart part, GLAY_Unit consumed,
    GLAY_Error * error);

/**
 * @brief Say which block-side edges of a box with `box-decoration-break: clone` this fragment does not repeat; unset,
 * none. That is at a break that content which no break divides is sliced through: the box's edges are not there, on
 * either side of the break, as in both pinned browsers.
 */
GLAY_API void glay_fragment_builder_set_unrepeated_edges(GLAY_FragmentBuilder * builder, bool start, bool end);

/**
 * @brief Seal the fragment: `*out` receives it with one reference, and the builder is freed whatever happens.
 *
 * When no overflow was set it is the scrollable overflow rectangle of CSS Overflow 3, 2.2 for a box that does not clip:
 * the fragment's own rectangle, grown by what each child adds (a child that is a scroll container its border box, any
 * other its own overflow rectangle; a visually suppressed child, and one whose rectangle has no area, add nothing).
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no builder or `out`), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_builder_finish(GLAY_FragmentBuilder * builder, GLAY_Fragment ** out,
    GLAY_Error * error);

/** @brief Drop a builder without sealing it, releasing every reference it took. NULL is accepted. */
GLAY_API void glay_fragment_builder_discard(GLAY_FragmentBuilder * builder);

GLAY_API GLAY_Fragment * glay_fragment_ref(GLAY_Fragment * fragment);
/** @brief Drop a reference; the last frees the fragment and every subtree it alone held, without recursion. */
GLAY_API void glay_fragment_unref(GLAY_Fragment * fragment);
GLAY_API const GLAY_Box * glay_fragment_box(const GLAY_Fragment * fragment);
GLAY_API const GMARK_CSS_Flow * glay_fragment_flow(const GLAY_Fragment * fragment);
GLAY_API GLAY_LogicalSize glay_fragment_size(const GLAY_Fragment * fragment);
/** @brief The size in the axes of `flow`: the inline and block sizes swap when the two flows are orthogonal. */
GLAY_API GLAY_LogicalSize glay_fragment_size_in(const GLAY_Fragment * fragment, const GMARK_CSS_Flow * flow);
GLAY_API size_t glay_fragment_child_count(const GLAY_Fragment * fragment);
GLAY_API const GLAY_Fragment * glay_fragment_child(const GLAY_Fragment * fragment, size_t index);
/** @brief The child's offset in this fragment's writing mode; a zero offset past the end. */
GLAY_API GLAY_LogicalOffset glay_fragment_child_offset(const GLAY_Fragment * fragment, size_t index);
/**
 * @brief Whether the child is visually suppressed (glay_fragment_builder_suppress_child()): it follows a line-clamp
 * container's clamp point, or it is a table's cell in a collapsed row or column, and is neither painted nor counted in
 * this fragment's scrollable overflow. False past the end.
 */
GLAY_API bool glay_fragment_child_suppressed(const GLAY_Fragment * fragment, size_t index);
/** @brief Whether the child is fixed to the viewport (glay_fragment_builder_fix_child()); false past the end. */
GLAY_API bool glay_fragment_child_fixed(const GLAY_Fragment * fragment, size_t index);

/**
 * Whether child `index` neither scrolls with the fragment nor is clipped by it: the rendered legend of a fieldset that
 * clips or scrolls its content (HTML, 15.3.13: the fieldset's `overflow` is its anonymous content box's, and the legend
 * is no part of that box).
 */
GLAY_API bool glay_fragment_child_unscrolled(const GLAY_Fragment * fragment, size_t index);

/** What a fieldset with a rendered legend is drawn with (glay_fragment_fieldset()). */
typedef struct GLAY_FragmentFieldset {
  /** Where the fieldset's border starts, from its border box's block-start edge: the border is drawn that much further
      in on that side, centered over the legend. */
  GLAY_Unit border_offset;
  /** The width of the border drawn there, which the space on that side (the used block-start border) may be larger
      than: the border is not drawn behind the legend. */
  GLAY_Unit border_block_start;
  /** The legend's border box in the fieldset's border box, before any relative positioning or transform of it: the
      block-start border is not drawn behind it. */
  GLAY_LogicalRect legend;
} GLAY_FragmentFieldset;

/**
 * @brief A copy of `fragment` alone, for what a box that pages or columns divide takes from its first or last fragment after that
 * fragment's page has been let go.
 *
 * It has the flow, the size, the part, the padding, the content box, the scroll record, the fieldset's legend, and of a table record the
 * widths of the borders: no box, no children, no break token and nothing else. It holds on to nothing of the layout.
 *
 * @return The copy, the caller's to glay_fragment_unref(); NULL for NULL or out of memory.
 */
GLAY_API GLAY_Fragment * glay_fragment_edge_copy(const GLAY_Fragment * fragment);

/** The rendered legend of the fieldset `fragment` is of; NULL for any other fragment, a fieldset without one included.
    Borrowed from the fragment. */
GLAY_API const GLAY_FragmentFieldset * glay_fragment_fieldset(const GLAY_Fragment * fragment);
GLAY_API GLAY_Baselines glay_fragment_baselines(const GLAY_Fragment * fragment);
GLAY_API GLAY_LogicalRect glay_fragment_overflow(const GLAY_Fragment * fragment);
GLAY_API bool glay_fragment_clamped(const GLAY_Fragment * fragment);
/** @brief The box's transform; NULL when it has none. Valid while the fragment is. */
GLAY_API const GLAY_FragmentTransform * glay_fragment_transform(const GLAY_Fragment * fragment);
/** @brief The perspective the box gives its children; NULL when it gives none. Valid while the fragment is. */
GLAY_API const GLAY_FragmentTransform * glay_fragment_perspective(const GLAY_Fragment * fragment);
/** @brief What the box does with its overflow; NULL when it is `visible` in both axes. Valid while the fragment is. */
GLAY_API const GLAY_FragmentScroll * glay_fragment_scroll(const GLAY_Fragment * fragment);
/**
 * @brief A scroll container's scrolling area (CSSOM View, "scrolling area"): its scrollport, grown to its scrollable
 * overflow toward the inline-end and block-end sides, and toward the start sides by its `inline_start_reach` and
 * `block_start_reach` (GLAY_FragmentScroll); other overflow toward a start side is not reachable by scrolling.
 * Its size is what CSSOM View's `scrollWidth` and `scrollHeight` report, the scrollport's what `clientWidth` and
 * `clientHeight` do. False, with `*out` untouched, for a fragment that is not a scroll container.
 */
GLAY_API bool glay_fragment_scrolling_area(const GLAY_Fragment * fragment, GLAY_LogicalRect * out);

/**
 * @brief The scrolling area (CSSOM View) of a box that is not a scroll container, which `scrollWidth` and `scrollHeight`
 * report for it too: its padding box grown toward the inline-end and block-end sides by the scrollable overflow of what it
 * holds. `overflow: clip` does not cut it, as in both browsers.
 *
 * glay_fragment_overflow() does not give it: that rectangle holds the box's whole border box, which is what the box adds
 * to its ancestors', so the box's own end borders would be counted.
 *
 * @param fragment a fragment of the box.
 * @param padding_box the box's padding box, in the fragment's coordinates and writing mode. The fragment does not keep
 *   its borders' widths, which are the computed ones, for the caller to take off the fragment's size.
 * @param out the scrolling area; its offset is `padding_box`'s.
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID for a NULL argument or a scroll container (glay_fragment_scrolling_area()), or
 *   ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_fragment_unscrolled_area(const GLAY_Fragment * fragment, const GLAY_LogicalRect * padding_box,
    GLAY_LogicalRect * out, GLAY_Error * error);

/** @brief How far a scroll container can be scrolled in each of its axes, from its initial position, in device px. */
typedef struct GLAY_ScrollRange {
  GLAY_Unit inline_min; ///< The least inline offset: 0, or as much less as the area reaches past the start side.
  GLAY_Unit inline_max; ///< The largest.
  GLAY_Unit block_min;  ///< The least block offset.
  GLAY_Unit block_max;  ///< The largest.
} GLAY_ScrollRange;

/**
 * @brief The scroll positions a scroll container has: whole device px, as far as its scrolling area reaches past its
 * scrollport.
 *
 * An end on the right or below is at the nearest whole device px, one on the left or above at the one inside the area.
 * False, with `*out` untouched, for a fragment that is not a scroll container.
 */
GLAY_API bool glay_fragment_scroll_range(const GLAY_Fragment * fragment, GLAY_ScrollRange * out);

/**
 * @brief The scroll position a scroll container is at when its caller asks for `wanted` (NULL: its initial position).
 *
 * The position is the nearest whole device px, that nearer the right or the bottom of two equally near, held to
 * glay_fragment_scroll_range(). Layout and painting use it wherever ::GLAY_ViewSource gives a state, and a caller that
 * answers CSSOM View's `scrollTop` and `scrollLeft` answers from it: a position it gave is given back unchanged.
 * `used->scrolled` is `wanted`'s. False, with `*used` untouched, for a fragment that is not a scroll container.
 */
GLAY_API bool glay_fragment_scroll_position(const GLAY_Fragment * fragment, const GLAY_ScrollState * wanted,
    GLAY_ScrollState * used);

/** @brief How far sticky positioning shifts one fragment, at its scroll container's offsets. */
typedef struct GLAY_StickyShift {
  const GLAY_Fragment * fragment; ///< The sticky box's fragment, a descendant of the scroll container's.
  GLAY_Unit x; ///< Physical: positive toward the right.
  GLAY_Unit y; ///< Physical: positive downward.
} GLAY_StickyShift;

/**
 * @brief The sticky positioning (CSS Positioned Layout 3, 3.4) a scroll container's fragment resolves, at given scroll
 * offsets, so that a scroll moves boxes with no new layout.
 *
 * `fragment` is a scroll container's (the initial containing block's, for the viewport). `scroll` is where it is
 * scrolled (as glay_fragment_scroll_position() takes it; NULL: its initial position). One
 * entry is written for each fragment below it whose sticky position is relative to its scrollport in either axis, an
 * ancestor before its descendants; the shift moves the fragment and all it holds, and is zero in an axis another scroll
 * container resolves. A fragment's whole shift is the sum of its entries in the containers above it. `*count` is how
 * many there are, which may be more than `capacity`; `out` may be NULL with a capacity of 0.
 */
GLAY_API GLAY_Result glay_fragment_sticky_shifts(const GLAY_Fragment * fragment, const GLAY_ScrollState * scroll,
    GLAY_StickyShift * out, size_t capacity, size_t * count, GLAY_Error * error);
GLAY_API const GLAY_BreakToken * glay_fragment_break_token(const GLAY_Fragment * fragment);
/** @brief Which of its box's fragments it is. The box has another one after it when it has a break token. */
GLAY_API GLAY_FragmentPart glay_fragment_part(const GLAY_Fragment * fragment);
/** @brief Whether the block-start edge, or the block-end one, is one that is not repeated here
    (glay_fragment_builder_set_unrepeated_edges()). */
GLAY_API bool glay_fragment_edge_unrepeated(const GLAY_Fragment * fragment, bool end);
/** @brief The block size of the box in the fragments before this one (zero for a first or repeated one). */
GLAY_API GLAY_Unit glay_fragment_consumed_block_size(const GLAY_Fragment * fragment);

/* ---- results ---- */

/**
 * @brief An absolutely or fixed positioned box whose containing block lies outside the subtree, and its static-position
 * rectangle (CSS Positioned Layout 3, "Calculating the Static Position"): where it would have been.
 */
typedef struct GLAY_OutOfFlow {
  const GLAY_Box * box;
  GLAY_LogicalRect static_rect; ///< In the returning fragment's writing mode, from its border box's start corner.
  GMARK_CSS_Flow static_flow;   ///< The writing mode of the box's static-position containing block.
  /** For a flex container's child, per physical axis (x, y), how its container's alignment puts it on the rectangle: 0 not
      a flex child's (its own `justify-self` and `align-self` do), 1 at the low edge, 2 at the high edge, 3 centered. */
  uint8_t flex_static[2];
  /** Where a break divides that container: from where to where of the rectangle, in the block axis of `static_flow`, this fragment has. */
  GLAY_Unit static_part[2];
  /** The block size that fragment's box has in the fragments before it. */
  GLAY_Unit static_consumed;
  /** The container's block-end padding and border, where a later fragment finds how high the rectangle is. */
  GLAY_Unit static_after;
  /** It begins in a fragmentainer before its containing block does: what the fragmented flow, which places it, is told of that containing
      block and the boxes it is in. NULL for any other. */
  struct GLAY_Ahead * ahead;
} GLAY_OutOfFlow;

/**
 * @brief What a box laid out with an active ::GLAY_LineClamp found (CSS Overflow 4, "line-clamp containers"). Zeroed
 * for any other box.
 */
typedef struct GLAY_ClampReport {
  /**
   * The clamp point is inside the box: between two of its line boxes or two of its in-flow children, or inside one of
   * them. What follows it in the box is visually suppressed (glay_fragment_child_suppressed()), and the box's automatic
   * block size ends at it.
   */
  bool found;
  uint32_t lines;  ///< When not found: the space's `lines` less the in-flow line boxes the box holds (never below 0).
  uint32_t skip;   ///< When not found: the space's `skip` less the opportunities in the box met once `lines` was 0.
  uint32_t passed; ///< The clamp opportunities in the box before its clamp point, or all of them when it has none.
  /**
   * An in-flow block-level box in the box, or the box itself, has a negative block-axis margin: the automatic block size
   * of a container clamped at a later opportunity may be less than at an earlier one.
   */
  bool negative_margins;
  /**
   * When found: the border-box block size the box has, but with the line before the clamp point as it was before a block
   * overflow ellipsis shrank it (which "must not cause a reevaluation" of the clamp point): what a line-clamp container's
   * automatic clamp point is measured with.
   */
  GLAY_Unit reach;
} GLAY_ClampReport;

/**
 * @brief A feature a layout met that is not supported yet, found only once geometry was known (design.md
 * §9): the reporting form of a context reports it as box generation's refusals are, and its strict form fails.
 */
typedef struct GLAY_LayoutRefusal {
  const GLAY_Box * box;  ///< The box whose style uses it.
  const char * feature;  ///< Static: what is refused.
  const char * step;     ///< Static: the planned step that builds it, as in ::GLAY_Refusal.
} GLAY_LayoutRefusal;

/**
 * @brief What a math box tells its parent of its border box, besides its size and its baselines (MathML Core, "Box Model").
 *
 * The text's "top accent attachment" is not here: it would place an accent over its base, and an accent is centered by its
 * inline size, as browsers do.
 */
typedef struct GLAY_MathMetrics {
  /** Whether the box has an ink ascent and descent. Without, its ink-over and ink-under baselines are its line-over and
      line-under edges, the text's "if not specified". */
  bool has_ink;
  GLAY_Unit ink_ascent;        ///< From its alphabetic baseline up to its ink-over baseline; negative where all ink is below.
  GLAY_Unit ink_descent;       ///< From its alphabetic baseline down to its ink-under baseline.
  GLAY_Unit italic_correction; ///< How far it slants past its inline end; 0 for none, which the text gives the same meaning.
  bool resized; ///< It came out of another inline size than was measured, a glyph in it being stretched to one that no measure knows.
} GLAY_MathMetrics;

/**
 * @brief What a box says of the lines and boxes in it that were moved to a line grid from outside of it (::GLAY_LineGrid): what its parent
 * needs to move the box itself, by its `box-snap`. Zeroed: there are none.
 */
typedef struct GLAY_SnapReport {
  bool has;
  bool loose;      ///< One of them is where no place settles: it was moved once, and what holds it is to be moved no more often.
  bool whole;      ///< One of them has a place once in a line of the grid; else each has one every half line.
  GLAY_Unit shift; ///< How far the first of them was moved: a box that starts so much further down has it where it is without that.
  GLAY_Unit gap;   ///< Without that, by how much it may be moved until the box is taller: ::GLAY_UNIT_MAX_RAW for one whose height is its own.
  GLAY_Unit room;  ///< And until the box is as tall as its `max-height` lets it be; no less than `gap`.
} GLAY_SnapReport;

/**
 * @brief How far what is on a page goes along the pages, which follow each other in the block direction of the document's flow: px from the
 * start of its page area, its effects such as shadows too, and no less than it does.
 */
typedef struct GLAY_PageReach {
  double low;   ///< Negative where something goes before the page.
  double high;  ///< No less than the area's extent.
  double moved; ///< The end of what a transform or a relative offset moves, without effects; 0 for none. The document has pages as far as this.
  double before; ///< How far along the pages the page area starts: the extents of those of the pages before it.
} GLAY_PageReach;

/** @brief The sheet a page is on (CSS Paged Media 3, `marks` and `bleed`), device px by ::GMARK_CSS_Side. */
typedef struct GLAY_PageSheet {
  GLAY_Unit room[4];  ///< How far the sheet goes past the page box: GLAY_PageInput::sheet_room.
  GLAY_Unit bleed[4]; ///< How far what is on the page is shown past the page box, no farther than the sheet goes; negative: less than the page box is shown.
  bool crop, cross;   ///< `marks`: crop marks, registration marks. They are outside the bleed area.
} GLAY_PageSheet;

/** @brief The propagated outputs of a layout besides its fragment (design.md §3). Zeroed: none. */
typedef struct GLAY_LayoutOutputs {
  const GLAY_OutOfFlow * out_of_flow;  ///< Copied.
  size_t out_of_flow_count;
  const GLAY_LayoutRefusal * refusals; ///< Copied: those met in the box's subtree.
  size_t refusal_count;
  GLAY_ClampReport clamp;              ///< For a box laid out with an active line clamp.
  GLAY_PageReach page_reach;           ///< Of a page.
  GLAY_PageSheet page_sheet;           ///< Of a page.
  /** Whether its block formatting context has an in-flow line box in the box, none where the box begins one of its own. */
  bool has_line_room;
  GLAY_Unit line_room; ///< With `has_line_room`: the least room left on those line boxes before alignment, never negative.
  /**
   * The whole exclusion space after the box, its own floats added to those its space gave: the same space, by identity,
   * where it added none. NULL where the answer did not read the space (it holds for any whose floats are clear of the
   * box, so the parent goes on with its own), and where there is no float. Gains a reference.
   */
  GLAY_ExclusionSpace * exclusions;
  GLAY_MarginStrut start_margin_strut; ///< The margins of its content that collapse through the box's block-start edge (its own margins are its parent's to add).
  GLAY_MarginStrut end_margin_strut;   ///< The margins of its content that collapse through the box's block-end edge (its own excluded, as above).
  bool collapsed_through;              ///< Whether the box's own block-start and block-end margins collapsed together; its content's margins are then all in `start_margin_strut`.
  /**
   * With `has_bfc_block_offset`: where the box's border-box start lies in its block formatting context, as the box itself
   * settled it (by its border or padding, its content or clearance). Its space's offset is an estimate until then, and a
   * parent that gave another one lays the box out again where the box, or a float in it, read it.
   */
  bool has_bfc_block_offset;
  GLAY_Unit bfc_block_offset;
  /** The box settled its offset and stopped there: its content is not laid out, and `start_margin_strut` holds the margins
      met until then. Its space asked for that (::GLAY_FloatState::settle_only), or a float it had placed at the estimate
      moves. The parent lays it out again with the offset settled. */
  bool settled_only;
  uint8_t adjoining_floats;     ///< With `collapsed_through`: ::GLAY_FloatState::adjoining after the box.
  /** With `collapsed_through` and no settled offset: the box start its floats were placed for, right only if the box is
      settled there; and whether they were placed for more than one. */
  bool has_float_estimate, float_estimates_differ;
  GLAY_Unit float_estimate;
  GLAY_BreakWish break_before; ///< Of a box that does not begin here for a forced break which only its layout found, as in a wrapped flex line: that break. Of any
                               ///< other: whether its content avoids a break before it, where only its layout found that.
  GLAY_BreakWish break_after;  ///< Of one that ends here: what the end of its content asks of the point after it, where only its layout found that.
  GLAY_BreakAppeal break_appeal; ///< With a break token: how good the break is that it took.
  GLAY_BreakPoint * best_break;  ///< The best possible break it passed, where that is better than the one it took (NULL: none); gains a reference.
  /** With `has_shortage`: the least room more, in the fragmentainer, that would have let something further in before the break. */
  bool has_shortage;
  GLAY_Unit shortage;            ///< Greater than zero.
  bool cut_anywhere;             ///< A box in it, or it itself, is cut where it is empty: any room more, less than `shortage` too, would let more of it in.
  bool avoided;                  ///< A break it took is one that a `break-*` or `break-inside` value avoids, though `break_appeal` may say that a box
                                 ///< around it is not to move for that.
  bool few_widows;               ///< Fewer lines than `widows` go on, since so many have no room even alone in a fragmentainer as high as
                                 ///< this: `break_appeal` leaves that out.
  bool trims_breaks;             ///< A line in it that is next to a break is trimmed there: what a break divides is less high in all than it was whole.
  GLAY_Unit tallest_unbreakable; ///< The block size of the tallest piece in it that no break may divide; never negative.
  bool ends_with_slice;          ///< Its block-end edge is where the last slice of a box in it that no break may divide ends: the margins after
                                 ///< that are truncated with those at the breaks before it.
  GLAY_MathMetrics math;         ///< Of a math box: what its parent sets it by, besides its size and baselines (zeroed: nothing).
  GLAY_PlacedBoxes * placed;     ///< The positioned boxes in it whose place is in an earlier fragment (NULL: none), for the fragmented flow to be laid out
                                 ///< again with (::GLAY_ConstraintSpace::placed); gains a reference.
  GLAY_SnapReport snap;          ///< What was moved to a line grid in it.
} GLAY_LayoutOutputs;

/** @brief A layout's whole answer: fragment, outputs, dependency report and the space it was made for. */
typedef struct GLAY_LayoutResult GLAY_LayoutResult;

/**
 * @brief Make a layout result.
 *
 * `key` is copied (its exclusion space gains a reference and its environment is copied), so the
 * result can be compared against a later space on its own (glay_layout_result_admits()).
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no fragment, key or `out`; a key glay_space_check() refuses;
 *   NULL out-of-flow entries with a count, or one with no box; a shortage or an unbreakable size out of its range), ::GLAY_ERR_INTERNAL (a report
 *   glay_deps_check() refuses against `key`: the mode under-reported), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_layout_result_create(const GLAY_Allocator * allocator, GLAY_Fragment * fragment,
    const GLAY_LayoutOutputs * outputs, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_LayoutResult ** out, GLAY_Error * error);
GLAY_API GLAY_LayoutResult * glay_layout_result_ref(GLAY_LayoutResult * result);
GLAY_API void glay_layout_result_unref(GLAY_LayoutResult * result);
GLAY_API const GLAY_Fragment * glay_layout_result_fragment(const GLAY_LayoutResult * result);
/**
 * @brief The device pixels in a CSS px of a result's fragment tree, whose lengths are all in 1/64 device px (unit.h): the
 * environment's ratio it was laid out at (::GLAY_Environment::device_pixel_ratio), 1 where it was given none.
 */
GLAY_API double glay_layout_result_device_pixel_ratio(const GLAY_LayoutResult * result);
/** @brief What a layout says of its input beside the fragments it made (glay_layout_result_diagnostics()). */
typedef enum {
  /**
   * A replaced element nothing measured: an HTML `img` that does not represent text, `video`, `canvas`, `iframe`,
   * `embed` or `audio`, in a styled tree with no `replaced` callback. It is laid out as a replaced element with no
   * natural size and no ratio (CSS 2.1 §10.3.2 and §10.6.2: 300px by 150px where its style gives no size).
   */
  GLAY_DIAG_MISSING_MEASURE,
  /**
   * A grid container with an item placed further than 10,000,000 lines outside the explicit grid: the item's area is
   * clamped there (CSS Grid 2, "Clamping Overlarge Grids"). It takes a GLAY_Limits::max_grid_tracks above that: a grid
   * of more tracks than the limit allows is ::GLAY_ERR_LIMIT.
   */
  GLAY_DIAG_GRID_CLAMPED
} GLAY_DiagnosticCode;

/** @brief One diagnostic of a layout. */
typedef struct GLAY_Diagnostic {
  GLAY_DiagnosticCode code;
  const void * node; ///< The node of the caller's tree it is about.
} GLAY_Diagnostic;

/**
 * @brief The diagnostics of a layout the context made: each node once for each code, in the order box generation met
 * them. `*count` (when given) is how many; NULL with none. They belong to the result.
 */
GLAY_API const GLAY_Diagnostic * glay_layout_result_diagnostics(const GLAY_LayoutResult * result, size_t * count);
/** @brief Whether any length in the result saturated: some fragment of it is flagged (glay_fragment_clamped()). */
GLAY_API bool glay_layout_result_clamped(const GLAY_LayoutResult * result);
/** @brief The outputs; the out-of-flow list, the refusals and the exclusion space belong to the result. */
GLAY_API const GLAY_LayoutOutputs * glay_layout_result_outputs(const GLAY_LayoutResult * result);
/**
 * @brief The sticky positioning on a page that no scroll container on it resolves: what glay_fragment_sticky_shifts() answers for the
 * viewport of a document that is not in pages.
 *
 * Nothing scrolls a page, so the shifts are the page's own, and its paint list has them (GLAY_PaintNode::fixed_x). A box is held in the page
 * area by its insets across the pages, and one that is fixed to the page by all four. Along the pages only the inset at the start moves a box
 * in the flow, and is from the start of the document: in effect it is page 1's, unless it is larger than a page.
 *
 * @param page A page (GLAY_Page::result). Any other result has no such shifts.
 * @param out Receives the shifts, as those of glay_fragment_sticky_shifts(); may be NULL with a `capacity` of 0.
 * @param capacity How many `out` has room for.
 * @param count Receives how many there are, which may be more than `capacity`.
 * @param error Receives the failure; may be NULL.
 */
GLAY_API GLAY_Result glay_page_sticky_shifts(const GLAY_LayoutResult * page, GLAY_StickyShift * out, size_t capacity, size_t * count,
    GLAY_Error * error);
GLAY_API const GLAY_Dependencies * glay_layout_result_deps(const GLAY_LayoutResult * result);
GLAY_API const GLAY_ConstraintSpace * glay_layout_result_key(const GLAY_LayoutResult * result);
/** @brief Whether this result is the answer for `space` too (glay_deps_admits() against its key). */
GLAY_API bool glay_layout_result_admits(const GLAY_LayoutResult * result, const GLAY_ConstraintSpace * space);

/** @brief A measure's answer (design.md §5): the min-content and max-content contributions. */
typedef struct GLAY_MeasureResult GLAY_MeasureResult;

/**
 * @brief Make a measure result. This contract requires `max_content` at least
 * `min_content` (a mode orders them before it answers), so crossed values are ::GLAY_ERR_INVALID, as
 * are negative sizes; the report and key are checked as for glay_layout_result_create().
 */
GLAY_API GLAY_Result glay_measure_result_create(const GLAY_Allocator * allocator, GLAY_Unit min_content,
    GLAY_Unit max_content, bool clamped, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_MeasureResult ** out, GLAY_Error * error);
GLAY_API GLAY_MeasureResult * glay_measure_result_ref(GLAY_MeasureResult * result);
GLAY_API void glay_measure_result_unref(GLAY_MeasureResult * result);
GLAY_API GLAY_Unit glay_measure_result_min_content(const GLAY_MeasureResult * result);
GLAY_API GLAY_Unit glay_measure_result_max_content(const GLAY_MeasureResult * result);
GLAY_API bool glay_measure_result_clamped(const GLAY_MeasureResult * result);
GLAY_API const GLAY_Dependencies * glay_measure_result_deps(const GLAY_MeasureResult * result);
GLAY_API const GLAY_ConstraintSpace * glay_measure_result_key(const GLAY_MeasureResult * result);
GLAY_API bool glay_measure_result_admits(const GLAY_MeasureResult * result, const GLAY_ConstraintSpace * space);

/**
 * @brief The fit-content size, as the pinned CSS Sizing 4 defines it:
 * `min(max-content, max(min-content, stretch-fit))`.
 *
 * `available` is the stretch-fit size: a definite size, a min-content constraint (zero, so the
 * answer is min-content), or a max-content constraint or indefinite space (infinite, so the answer
 * is max-content).
 */
GLAY_API GLAY_Unit glay_fit_content(GLAY_Unit min_content, GLAY_Unit max_content, GLAY_Size available);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_FRAGMENT_H
