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
 * @file space.h
 *
 * The constraint space: everything a box's layout or measure may read from outside its
 * subtree (design.md §3), and nothing else.
 *
 * A mode reads its inputs from the space and its box's style, and from nothing else, so
 * that a result is a function of the space and the subtree, which is what makes a cached
 * result sound (design.md §4) and a subtree movable to a worker. Each field the answer depended
 * on is named in the answer's dependency report (deps.h), keyed by ::GLAY_SpaceField.
 *
 * Its lengths are in device px (unit.h); those of the environment, which a caller fills, are in CSS px.
 *
 * A space is a plain value. Its two pointers, the exclusion space and the environment,
 * are borrowed for as long as the space is in use; the exclusion space is immutable and
 * reference-counted, so a result that keeps one takes a reference.
 */

#ifndef GHOTI_IO_GLAY_SPACE_H
#define GHOTI_IO_GLAY_SPACE_H

#include <ghoti.io/layout/allocator.h>
#include <ghoti.io/layout/core.h>
#include <ghoti.io/layout/error.h>
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/unit.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief What an available size, a percentage basis or a fixed size is (CSS Sizing 3, "available space").
 *
 * A percentage basis and a fixed size are only ::GLAY_SIZE_DEFINITE or ::GLAY_SIZE_INDEFINITE (for a
 * fixed size: none given).
 */
typedef enum GLAY_SizeKind {
  GLAY_SIZE_INDEFINITE = 0, ///< No size is known (zero-initialised spaces start here).
  GLAY_SIZE_DEFINITE,       ///< `value` is the size.
  GLAY_SIZE_MIN_CONTENT,    ///< A min-content constraint (available space, only).
  GLAY_SIZE_MAX_CONTENT     ///< A max-content constraint (available space, only).
} GLAY_SizeKind;

/** @brief A size and what kind it is; `value` is read only when the kind is ::GLAY_SIZE_DEFINITE. */
typedef struct GLAY_Size {
  GLAY_SizeKind kind;
  GLAY_Unit value;
} GLAY_Size;

/**
 * @brief Adjoining margins collapsing into one (CSS 2.1 section 8.3.1).
 *
 * The collapsed margin is the largest positive margin plus the most negative one, so the strut
 * keeps the two apart: `positive` is at least zero and `negative` at most zero. A zeroed strut is
 * empty.
 */
typedef struct GLAY_MarginStrut {
  GLAY_Unit positive;
  GLAY_Unit negative;
} GLAY_MarginStrut;

/** @brief Add one margin to a strut. */
GLAY_API void glay_margin_strut_append(GLAY_MarginStrut * strut, GLAY_Unit margin);

/** @brief The collapsed margin: `positive + negative`, saturating. */
GLAY_API GLAY_Unit glay_margin_strut_sum(const GLAY_MarginStrut * strut);

/** @brief Which side of the line an exclusion is on. */
typedef enum GLAY_ExclusionSide {
  /* An exclusion space is read from line-left to line-right, whatever the `direction` of any box in it is: the boxes of a
     block formatting context share a writing mode and not a direction (CSS Writing Modes 4, 3.2). */
  GLAY_EXCLUSION_INLINE_START = 0, ///< A float to the line-left side: `float: left`, or `inline-start` in an LTR containing block.
  GLAY_EXCLUSION_INLINE_END,       ///< A float to the line-right side.
  /* What an element with `wrap-flow` leaves to a line (CSS Exclusions 1). Its area is in the wrapping context
     (::GLAY_WrapContext), and no entry of an exclusion space has one of these. */
  GLAY_EXCLUSION_BOTH,    ///< `both`: the room before it and the room after it.
  GLAY_EXCLUSION_MINIMUM, ///< `minimum`: the lesser of the two.
  GLAY_EXCLUSION_MAXIMUM, ///< `maximum`: the greater of the two.
  GLAY_EXCLUSION_NEITHER  ///< `clear`: neither, so a line goes below it.
} GLAY_ExclusionSide;

/** @brief The outline of a float area smaller than its margin box (`shape-outside`): immutable and reference-counted,
 * made by layout alone. */
typedef struct GLAY_ShapeContour GLAY_ShapeContour;

/** @brief One excluded area: a float's margin box, in the block formatting context's coordinates, whose inline axis runs
 * from line-left (::GLAY_ExclusionSide). */
typedef struct GLAY_Exclusion {
  GLAY_LogicalRect rect;
  GLAY_ExclusionSide side;
  /** The float area inside `rect`, which lines go up to; or NULL for all of it. Boxes and other floats are placed by
      `rect` whatever it is. A space holding the exclusion takes a reference. Two exclusions are the same only with the
      same area, whichever contour holds it: a float laid out again to the same size has a new one. */
  GLAY_ShapeContour * shape;
  /** It is no float but an initial letter that reaches into the blocks after its own (CSS Inline 3, "Short paragraphs with initial
      letters"): what is beside it goes round it, a float on its side starts below it, and `clear` on a float does not see it. */
  bool letter;
} GLAY_Exclusion;

/** @brief An immutable, reference-counted list of exclusions; NULL is the empty space. */
typedef struct GLAY_ExclusionSpace GLAY_ExclusionSpace;

/**
 * @brief The areas lines keep out of besides the floats, for the boxes whose `shape-inside` holds them and those of `wrap-flow` (the wrapping
 * context of CSS Exclusions 1): immutable and reference-counted, made by layout alone. In the block formatting context's coordinates, as an
 * exclusion space is.
 */
typedef struct GLAY_WrapContext GLAY_WrapContext;

/**
 * @brief Make an exclusion space holding a copy of `list` (`count` entries; `list` may be NULL when
 * `count` is 0). Its reference count is 1.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no `out`, a NULL list with a count, a negative size or a
 *   side that is no float's), or ::GLAY_ERR_OOM.
 */
GLAY_API GLAY_Result glay_exclusions_create(const GLAY_Allocator * allocator, const GLAY_Exclusion * list,
    size_t count, GLAY_ExclusionSpace ** out, GLAY_Error * error);

/** @brief Take a reference; returns `space`. NULL is accepted and returned. */
GLAY_API GLAY_ExclusionSpace * glay_exclusions_ref(GLAY_ExclusionSpace * space);

/** @brief Drop a reference, freeing the space with the last. NULL is accepted. */
GLAY_API void glay_exclusions_unref(GLAY_ExclusionSpace * space);

/** @brief The number of exclusions (0 for NULL). */
GLAY_API size_t glay_exclusions_count(const GLAY_ExclusionSpace * space);

/** @brief The exclusion at `index`, or NULL past the end. */
GLAY_API const GLAY_Exclusion * glay_exclusions_at(const GLAY_ExclusionSpace * space, size_t index);

/** @brief Whether two spaces hold the same exclusions in the same order (NULL equals an empty space). */
GLAY_API bool glay_exclusions_equal(const GLAY_ExclusionSpace * a, const GLAY_ExclusionSpace * b);

/** @brief What kind of fragmentation context a box is laid out in (design.md §5). */
typedef enum GLAY_FragmentationKind {
  GLAY_FRAGMENTATION_NONE = 0, ///< One unbroken block axis.
  GLAY_FRAGMENTATION_PAGE,
  GLAY_FRAGMENTATION_COLUMN,
  GLAY_FRAGMENTATION_REGION
} GLAY_FragmentationKind;

/** @brief The bit of a ::GLAY_FragmentationKind in a set of them; ::GLAY_FRAGMENTATION_NONE has none. */
#define GLAY_FRAGMENTATION_BIT(kind) ((uint8_t)((1u << (unsigned)(kind)) & 0xeu))

/** @brief A box of the box tree, opaque here: ghoti.io/layout/box.h. */
typedef struct GLAY_Box GLAY_Box;

/** @brief What a fragment box (CSS Overflow 5) says of itself to the anonymous box that holds its content: how high it is, to a flex or grid
 * container, which is as the first of them is; and that it is a line-clamp container (CSS Overflow 4), which makes that box one. */
typedef struct GLAY_FragmentWithin {
  bool given;    ///< It is said; else the container is as high as what is in it.
  bool definite; ///< It is `least` high.
  bool limited;  ///< It is no higher than `most`.
  GLAY_Unit least, most;
  bool clamps;    ///< It is a line-clamp container,
  bool automatic; ///< whose `max-lines` has `auto`: its lines end where it is `least` high if `definite`, else `most` if `limited`;
  uint32_t lines; ///< and after this many of them; 0 for no such limit.
} GLAY_FragmentWithin;

/** @brief The fragmentainer a box is laid out in: its block size and how much of it precedes the box. Every other member
 * is read only when `kind` is not NONE, but for `paged`. */
typedef struct GLAY_Fragmentainer {
  GLAY_FragmentationKind kind;
  GLAY_Unit block_size;   ///< The fragmentainer's block size, never negative. A nested one is no larger than what is left of the one around it.
  GLAY_Unit block_offset; ///< Where in the fragmentainer the box's block-start edge falls: before its start where a negative margin moved it there.
  uint8_t enclosing;      ///< The kinds of the fragmentation contexts around this one (GLAY_FRAGMENTATION_BIT()): a forced break of one of them is passed out.
  bool spanners;          ///< The box is in flow in the multi-column container's own block formatting context, where `column-span` takes effect.
  bool spanned;           ///< The box that spans the columns which the flow goes on from (::GLAY_BREAK_CAUSE_SPANNER) is laid out: what follows it is here.
  bool endless;           ///< It has no end: only a forced break ends what is in it, and a box divided there is as high as what it holds.
  bool contained;         ///< The break before the box, if it asks for one, would be at the start edge of a box around it with layout containment, or its own, which passes none out: it has none.
  bool unforced;          ///< It is the last of its context and takes what is left: a break its own context would be forced to have is none.
  bool discards;          ///< What is after its end is not rendered: a containing block ends with it, and a positioned box in that is whole in it.
  bool later;             ///< Others of its context come before it.
  bool followed;          ///< A page that others follow though the document ends on it: what is moved past its end is on them.
  bool spread;            ///< A page whose end is also that of a spread: the leaf is turned after it (`hyphenate-limit-last`, CSS Text 4).
  bool blank;             ///< A page that is left blank, for a break to the other side: only what is fixed to every page is on it.
  uint32_t lines_before;  ///< How many lines of the box's paragraph come before the box: more than none where a block in an inline box divides the paragraph. `orphans` counts them.
  GLAY_Unit cloned_end;   ///< How much lies under it for the edges that the boxes around repeat at their breaks: what is not divided may take that room.
  GLAY_Unit cloned_start; ///< And above its start: a positioned box, which is over those edges and not between them, has the whole.
  const GLAY_Box * spanner; ///< The box that spans the columns before which the row of them ends, where `spanners`: what follows it is after it. NULL: there is none.
  const GLAY_Box * parts;   ///< The block container that lays the box out again below itself where it stops with ::GLAY_BREAK_CAUSE_SLICE_END. NULL: none does.
  bool after_spanner;     ///< It is a column of a row that follows a box which spans the columns: `text-box-trim` of the container is not for its first line.
  bool before_spanner;    ///< It is a column of a row that such a box ends: nor for its last line.
  bool yields;            ///< It is a column in an outer fragmentainer that is followed by one with more room: what has no room at the start of the column, or would break against a rule there, is not in it, and goes on after the row of columns. What is beside that is.
  bool paged;             ///< The box is laid out for pages, whatever `kind` is: one measured for what holds it on a page, which has no fragmentainer, and the columns in that. A box that cuts off or scrolls what is in it breaks there as on a page. A run gives it to what a box laid out for pages asks of its children, a page itself and what lies in one included, so only a caller that lays out something for a page outside any has it to set. It is the one member that every dependency report holds the space to, whether the box read its fragmentainer or not.
  bool whole_row;         ///< The box is a table cell whose row no break is known to divide, laid out in the fragmentainer all the same: what of its content is all here is aligned in it, as `vertical-align` says.
  GLAY_FragmentWithin within; ///< Zeroed but for the containers that it says.
} GLAY_Fragmentainer;

/**
 * @brief What precedes a box in its fragmentainer, which says whether it must take something (an empty fragmentainer
 * always accepts one line, row or unbreakable box) and what `margin-break` does with its block-start margin. Zero: a
 * box outside any fragmentainer, or one that something precedes.
 */
typedef enum GLAY_FragmentainerStart {
  GLAY_FRAGMENTAINER_NOT_START = 0,  ///< Content precedes the box, or it is in no fragmentainer.
  GLAY_FRAGMENTAINER_FIRST,          ///< Nothing precedes it, in the first fragmentainer of its context.
  GLAY_FRAGMENTAINER_AFTER_FORCED,   ///< Nothing precedes it, after a forced break.
  GLAY_FRAGMENTAINER_AFTER_UNFORCED, ///< Nothing precedes it, after an unforced break.
  GLAY_FRAGMENTAINER_AFTER_EDGES,    ///< It starts where the fragmentainer does, but what is in it adjoins no break: it establishes a
                                     ///< formatting context, or is in a box that does, or that has start edges.
  GLAY_FRAGMENTAINER_FIXED           ///< Its place is given, below the fragmentainer's start: it does not move to the next one for want of
                                     ///< room, as a positioned box does not. Its start edges stay, and what is in it may begin there.
} GLAY_FragmentainerStart;

/** @brief Where a box is to break when it is laid out again to end at a better break (break.h). */
typedef struct GLAY_BreakPoint GLAY_BreakPoint;

/** @brief Positioned boxes that begin in an earlier fragment of their containing block than the one that found where, and how high each such
 * containing block is in all its fragments (CSS Fragmentation 3, 5.1); made by layout (::GLAY_LayoutOutputs::placed). */
typedef struct GLAY_PlacedBoxes GLAY_PlacedBoxes;

/**
 * @brief The clamp point a box looks for in itself (CSS Overflow 4, "line-clamp containers").
 *
 * A line-clamp container sets it for the boxes of its own block formatting context it lays out, which pass it on to
 * theirs; everywhere else it is zeroed (`active` false), and a box laid out past the clamp point, or one that
 * establishes an independent formatting context, is given a zeroed one. The clamp opportunities a box holds are the
 * points between two of its consecutive line boxes and between two of its in-flow block-level children (and theirs,
 * inside them), in the order of the box tree; the box's own start and end are its parent's. While `lines` is more than
 * zero each in-flow line box the box holds counts it down, and no opportunity is the clamp point; once it is zero, each
 * opportunity counts `skip` down, and the one met while `skip` is zero is the clamp point. So `lines` N with `skip` 0
 * is the line-based clamp point after the Nth line box, and `lines` 0 with `skip` K the Kth opportunity from here.
 * What the box did not use is in its result (::GLAY_ClampReport).
 */
typedef struct GLAY_LineClamp {
  bool active;    ///< The box is in a line-clamp container's block formatting context, before its clamp point.
  uint32_t lines; ///< In-flow line boxes still to come before opportunities count.
  uint32_t skip;  ///< Then opportunities to pass before the one that is the clamp point.
  /**
   * An in-flow block-level box follows this one inside the container (a later sibling of it or of an ancestor of it
   * below the container), so that an opportunity follows the box's last line box with nothing in flow between: the
   * line a block overflow ellipsis goes on when that opportunity is the clamp point.
   */
  bool follows;
  /**
   * There is no clamp point: the container is a fragmentation container (`continue: discard`), and in it a region break is
   * forced after the last line box of `lines`, where something follows that. `skip` is not used.
   */
  bool breaks;
  /** That line box holds the block overflow ellipsis (with `breaks`): it is the last before the break. */
  bool ellipsis;
  /** The break after it is not `max-lines`'s (with `breaks`): a positioned box between the line and the break is before the break. */
  bool keeps;
} GLAY_LineClamp;

/**
 * @brief Where one scroll container is scrolled to, as the caller (the toolkit that scrolls) has it.
 *
 * Layout keeps no scroll offsets; it computes a scroll container's scrolling area and scrollport, and the caller says
 * where in that area it is. The offsets are logical, in the scroll container's own writing mode, from its initial scroll
 * position (its start edges, CSS Overflow 3, 2.2) toward its end edges, in device px as a fragment's lengths are (a caller
 * that keeps CSS px has them from glay_unit_to_css_px() and gives them back with glay_unit_from_css_px(), which moves
 * nothing). The position used is on whole device px and within what the scrolling area leaves of the scrollport
 * (glay_fragment_scroll_position()). Where the initial
 * position is `inline_start_reach` or `block_start_reach` (GLAY_FragmentScroll) past the start of the scrolling area,
 * both ends of that offset's range are that much lower: a negative one goes back toward the start.
 */
typedef struct GLAY_ScrollState {
  size_t size;            ///< `sizeof` this struct as the caller's header has it; set by layout before the call.
  GLAY_Unit inline_offset; ///< How far it is scrolled toward its inline-end edge.
  GLAY_Unit block_offset;  ///< How far it is scrolled toward its block-end edge.
  /** The direction of its most recent relative scroll (CSS Conditional 5, `scrolled`): one GMARK_CSS_EDGE_* bit of
      css_container.h, or two of different axes for a scroll in both, the physical edge it moved toward; 0 for none. */
  uint32_t scrolled;
} GLAY_ScrollState;

/**
 * @brief What the caller (the toolkit that shows the document) knows of how it is viewed, which no style says: where
 * its scroll containers are scrolled to and which snap targets it chose (AL-15's input; design.md §3), which elements
 * are relevant to the user, and the sizes it remembered of them. Each callback may be NULL, and the struct may stop
 * before it (`size`): then the answer in its description's "NULL:" is taken.
 *
 * The pointer is compared, not what it says: a caller whose answers changed bumps the environment's `version`.
 */
typedef struct GLAY_ViewSource {
  size_t size; ///< `sizeof` this struct as the caller's header has it.
  void * user; ///< Passed to the callbacks.
  /** Where `scroll_container` (a ::GLAY_Node, an element whose box is a scroll container; `pseudo` the ::GLAY_Pseudo of
      the box, ::GLAY_PSEUDO_NONE for the element's own or ::GLAY_PSEUDO_DETAILS_CONTENT for a details' slot) is, which
      scroll-state container queries read (CSS Conditional 5, 6.3): false for its initial scroll position and no scroll
      made, which `out` is set to before the call. A box is placed the same at any offset (scrolling moves the painted
      content, AL-15). NULL: false for every one. */
  bool (*state)(void * user, const void * scroll_container, int pseudo, GLAY_ScrollState * out);
  /** The axes in which `element` (a ::GLAY_Node, with `pseudo` as for `state`) is the snap target the caller has snapped
      its snap container to (CSS Scroll Snap 2: "an element ... which the user-agent has chosen to snap a given snap
      container to"): GMARK_CSS_SNAP_AXIS_* bits of css_container.h, physical; 0 when it is no snap target. NULL: 0 for
      every one. */
  uint32_t (*snapped)(void * user, const void * element, int pseudo);
  /** The "currently relevant to the user" flag (CSS Containment 2, 4.1) of `element` (a ::GLAY_Node; `pseudo` its
      ::GLAY_Pseudo, a ::before, an ::after or a details' ::details-content, or ::GLAY_PSEUDO_NONE for the element), whose `content-visibility` is
      `auto`: when false it skips its contents. The caller keeps the flag and updates it as the draft's "update content
      relevancy for a document" says, from the geometry of a layout (its first determination for an element taking
      effect at once: lay out again). Asked at each glay_context_layout(); an answer that changes regenerates the boxes.
      NULL: false for every one, the flag's initial value. */
  bool (*relevant)(void * user, const void * element, int pseudo);
  /** The last remembered size (CSS Sizing 4, 5.2.2) of `element` (a ::GLAY_Node): its principal box's inner width and
      height in CSS px, as the caller recorded them from glay_context_remembered_sizes(). False when it has none. NULL:
      none for every one. */
  bool (*remembered)(void * user, const void * element, GLAY_Unit * width, GLAY_Unit * height);
  /** The remembered scroll offset (CSS Anchor Positioning 1, "Taking Scroll Into Account") of `anchor` (a ::GLAY_Node,
      with `anchor_pseudo` as for `state`) for the anchor-positioned box of `element` (with `pseudo`), as the caller
      recorded it from glay_context_remembered_scrolls(). False when it has none, and then layout takes the offset as it
      is now, in device px as it was given: an anchor recalculation point, which the draft has when the element begins to generate boxes (so a caller
      forgets the offsets of an element that stopped). NULL: false for every one. */
  bool (*anchor_scroll)(void * user, const void * element, int pseudo, const void * anchor, int anchor_pseudo,
      GLAY_Unit * x, GLAY_Unit * y);
  /** The current scroll target of `scroll_container` (with `pseudo` as for `state`; CSS Overflow 5, "Scrolling overflow"):
      what the last scrolling operation in it that had a target brought into view, as activating a scroll marker does. Into
      `*target` (a ::GLAY_Node) and `*target_pseudo`: ::GLAY_PSEUDO_NONE for the element, ::GLAY_PSEUDO_DETAILS_CONTENT, or
      ::GLAY_PSEUDO_COLUMN for column `*column`, from 0, of the multi-column container `*target`. False when there is none,
      as after the user scrolled, or a script without a target: the active marker is then found from the scroll position.
      The caller keeps it, since it does the scrolling; layout reads it to choose the active marker of each group that the
      container scrolls. NULL: none for every one. */
  bool (*current_target)(void * user, const void * scroll_container, int pseudo, const void ** target, int * target_pseudo,
      uint32_t * column);
} GLAY_ViewSource;

/** @name Where the scrollbars go (::GLAY_Environment::scrollbar_placement)
 *  @{ */
#define GLAY_SCROLLBAR_RL_LEFT 0x1u          ///< In vertical-rl and sideways-rl a box's vertical scrollbar is at the left, its block-end edge.
#define GLAY_SCROLLBAR_RL_LEFT_VIEWPORT 0x2u ///< The same for the viewport's, in such a principal writing mode.
/** @} */

/**
 * @brief The caller's environment: what a layout reads that no style says (design.md §3).
 *
 * The caller bumps `version` whenever any field changes, or any answer of its `view`; two environments
 * are the same input only when their versions and every field are equal, so a caller that forgets
 * to bump the version still never gets a stale result for a changed size.
 *
 * The lengths here are in CSS px (unit.h), at any `device_pixel_ratio`.
 */
typedef struct GLAY_Environment {
  uint64_t version;
  GLAY_Unit viewport_width;      ///< The viewport's width; the initial containing block is the viewport less the gutters of the scrollbars it shows.
  GLAY_Unit viewport_height;     ///< Its height.
  /**
   * The thickness of the scrollbar of a box whose `scrollbar-width` is `auto`, and so of its gutter (CSS Overflow 3,
   * `scrollbar-gutter`): the room a scroll container sets aside between its border and its padding for each scrollbar
   * it shows. 0 for scrollbars that overlay the content and take no room. Never negative. It is used as the nearest whole
   * number of device px (15px is 23 device px at a ratio of 1.5), as both pinned browsers have it.
   */
  GLAY_Unit scrollbar_thickness;
  /** The same for a box whose `scrollbar-width` is `thin` (CSS Scrollbars 1); `none` takes no room. Never negative. */
  GLAY_Unit scrollbar_thin_thickness;
  /**
   * Where the scrollbars go where that is the caller's to say (CSS Overflow 3, 3: "whether scrollbars appear on the
   * start or end edge of the box, is UA defined"): GLAY_SCROLLBAR_* bits; 0 for the default. In horizontal-tb the
   * scrollbar that scrolls the block axis is at the inline-end edge and the other at the bottom. In a vertical or
   * sideways writing mode the horizontal scrollbar is at the bottom and the vertical one at the right, but for the bits.
   */
  uint32_t scrollbar_placement;
  const GLAY_ViewSource * view;  ///< What the caller knows of how the document is viewed; NULL for nothing (::GLAY_ViewSource). It outlives the layout call.
  /**
   * Device pixels per CSS px. Everything is laid out in device px, so another ratio is another first layout: nothing
   * kept from a layout at the ratio before is used. On whole device px are a font's ascent, descent and line gap and the
   * half-leading over its text, and `image-resolution: snap` rounds to them (CSS Images 4, 6.1: "rounded to the nearest
   * value that would map one image pixel to an integer number of device pixels"). The styles have to be computed at the
   * same ratio (markup's GMARK_CSS_Environment::device_pixel_ratio), since a computed border width is a whole number of
   * device px: a layout whose root's style has another is refused (::GLAY_ERR_INVALID, `device_pixel_ratio`). 0, or
   * anything not finite and positive, for 1.
   */
  double device_pixel_ratio;
  /**
   * The initial containing block's width, in CSS px, where it is not the viewport's (CSS Sizing 4, "locked embedded ICB
   * size"): of a document sized by its content in an `iframe`, the size it was first laid out at, in the axis
   * `frame-sizing` names, so that sizing the frame to the content does not change what percentages of the block are of.
   * Viewport units and fixed boxes are of the viewport all the same. Read when `lock_icb_width` is set.
   */
  GLAY_Unit icb_width;
  GLAY_Unit icb_height; ///< The same for the height, read when `lock_icb_height` is set.
  bool lock_icb_width;  ///< `icb_width` is set.
  bool lock_icb_height; ///< `icb_height` is set.
} GLAY_Environment;

/** @brief Whether two environments are the same input (NULL equals only NULL). */
GLAY_API bool glay_environment_equal(const GLAY_Environment * a, const GLAY_Environment * b);

/**
 * @brief The nearest scroll container above a box, as an orthogonal flow's available space reads it (CSS Writing
 * Modes 4, 7.3.1): in each axis of the space's flow, its scrollport's inner size (its content box less the scrollbar
 * gutters) if that is fixed (its sizing property a length, clamped by its min and max), else its inner max size floored
 * by its inner min size if the max is a length, else indefinite. A percentage is not fixed here: both pinned browsers
 * fall back on the initial containing block under a scroll container sized by one. Both are indefinite (zeroed) when no scroll
 * container lies between the box and the viewport, whose scrollport is the initial containing block, which the
 * environment gives. Only ::GLAY_SIZE_DEFINITE and ::GLAY_SIZE_INDEFINITE.
 */
typedef struct GLAY_Scrollport {
  GLAY_Size inline_size; ///< In the space's inline axis.
  GLAY_Size block_size;  ///< In the space's block axis.
} GLAY_Scrollport;

/** @brief CSS `text-group-align` (CSS Text 4): to which side a group of line boxes is padded. */
typedef enum GLAY_TextGroupAlign {
  GLAY_TEXT_GROUP_NONE = 0, ///< `none`.
  GLAY_TEXT_GROUP_START,    ///< Each line's inline end side is padded.
  GLAY_TEXT_GROUP_END,      ///< Each line's inline start side.
  GLAY_TEXT_GROUP_LEFT,     ///< Each line's line-right side.
  GLAY_TEXT_GROUP_RIGHT,    ///< Each line's line-left side.
  GLAY_TEXT_GROUP_CENTER    ///< Each side by half.
} GLAY_TextGroupAlign;

/**
 * @brief The group alignment of the line boxes of the block container that has it (CSS Text 4, `text-group-align`), as
 * the boxes of its block formatting context are told it: each line box is padded by `space`, the shortest room left on
 * any of them (::GLAY_LayoutOutputs::line_room). Zeroed: none.
 */
typedef struct GLAY_TextGroup {
  uint8_t align;   ///< A ::GLAY_TextGroupAlign.
  GLAY_Unit space; ///< Never negative.
} GLAY_TextGroup;

/**
 * @brief What a flex container asks of a flex item in the item's block axis (CSS Flexbox 1, 9.2 and 9.8). Zero: nothing
 * beyond ::GLAY_ConstraintSpace::fixed_block, whose definite size is the used block size and is definite to the content.
 */
typedef enum GLAY_FlexBlock {
  GLAY_FLEX_BLOCK_NONE = 0,   ///< A definite `fixed_block` is the used block size, and definite to the box's content.
  GLAY_FLEX_BLOCK_INDEFINITE, ///< A definite `fixed_block` is the used block size, but the box's content sees it as indefinite.
  GLAY_FLEX_BLOCK_CONTENT,    ///< No `fixed_block`: the box's content block size, as if its `height`, `min-height` and `max-height` were initial.
  GLAY_FLEX_BLOCK_STRETCH,    ///< No `fixed_block`: an automatic `height` is `stretch`, filling `available_block`, held by the box's own `min-height` and `max-height`.
  GLAY_FLEX_BLOCK_LEAST,       ///< To a table cell in a fragmentainer: as ::GLAY_FLEX_BLOCK_CONTENT, but the fragment is at least as tall as a definite `fixed_block`, which is what its row has of its height there. A definite `percent_block` is the cell's height in all its fragments, which the percentages in it are of.
  GLAY_FLEX_BLOCK_REST,       ///< To an item over several rows of a grid that a break divides: a definite `fixed_block` is what is left of the box's height, in this fragment and those after it, which is not what the first of them had less what is done, since a gap at a break goes and rows grow. `percent_block` as with ::GLAY_FLEX_BLOCK_LEAST.
  GLAY_FLEX_BLOCK_EXACT       ///< To a table cell in a fragmentainer that a child is taller than, being sized from the cell's height: as ::GLAY_FLEX_BLOCK_LEAST, but the fragment is as tall as a definite `fixed_block` and no taller, and what of the content is past that overflows it.
} GLAY_FlexBlock;

/**
 * @brief What baseline content-alignment (CSS Box Alignment 3, 9.3) adds to a box's block padding, for its content to
 * share a baseline with that of other items of its grid row.
 */
typedef struct GLAY_BaselineShim {
  GLAY_Unit start; ///< At the box's own block start (first baselines).
  GLAY_Unit end;   ///< At its own block end (last baselines).
} GLAY_BaselineShim;

/**
 * @brief The border widths of a table cell in the collapsing border model (CSS 2 §17.6.2), where its table found them:
 * its half of each collapsed border around it, which stands in place of its own `border-*-width`. The table paints the
 * borders. Zeroed: the box has its own borders.
 */
typedef struct GLAY_CellBorders {
  bool collapsed;
  GLAY_Unit width[4]; ///< Physical, by ::GMARK_CSS_Side; never negative.
} GLAY_CellBorders;

/**
 * @brief Where the alignment axis of a table's column lies in a cell of it whose `text-align` is a string (CSS Text 4,
 * "Character-based Alignment in a Table Column"), as its table found it. Zeroed: none, and the cell's lines are set to the right.
 */
typedef struct GLAY_CharacterAxis {
  bool active;
  GLAY_Unit distance; ///< From the line-right edge of the cell's border box; negative past it.
} GLAY_CharacterAxis;

/** @brief The baselines each line of a line grid has (CSS Line Grid 1: "all the baselines"). */
typedef enum GLAY_GridBaseline {
  GLAY_GRID_BASELINE_ALPHABETIC = 0,
  GLAY_GRID_BASELINE_IDEOGRAPHIC,
  GLAY_GRID_BASELINE_MIDDLE,
  GLAY_GRID_BASELINE_CENTRAL,
  GLAY_GRID_BASELINE_MATHEMATICAL,
  GLAY_GRID_BASELINE_HANGING,
  GLAY_GRID_BASELINE_TEXT_OVER,  ///< The text-over edge, `text-top`.
  GLAY_GRID_BASELINE_TEXT_UNDER, ///< The text-under edge, `text-bottom`.
  GLAY_GRID_BASELINES            ///< How many there are.
} GLAY_GridBaseline;

/**
 * @brief The line grid a box is in (CSS Line Grid 1, `line-grid`), as the box that has it made it from its own font and
 * line height: what `line-snap` and `box-snap` move lines and boxes to. Zeroed: the box is told of none, because nothing in
 * the document snaps, or because its place in the grid is not known where it is.
 */
typedef struct GLAY_LineGrid {
  bool active;
  /** The start of a line of the grid: as a block offset of its block formatting context in a box whose content is in one that began
      above it (as `bfc_offset`), else from the box's border-box start. It may be negative. */
  GLAY_Unit offset;
  GLAY_Unit pitch;                         ///< The block size of each of its lines, greater than zero.
  GLAY_Unit baseline[GLAY_GRID_BASELINES]; ///< From a line's block start to each of its baselines, by ::GLAY_GridBaseline.
  /** The box's own, and told to nothing in it: the space `box-snap` puts at the end of its content, that both the box and its lines are
      on the grid. Never negative; only a box whose ::GLAY_SnapReport said that it can grow so far is given any. */
  GLAY_Unit end;
} GLAY_LineGrid;

/** @brief What a ::GLAY_MathStretch asks for. */
typedef enum GLAY_MathStretchKind {
  GLAY_MATH_STRETCH_NONE = 0, ///< Nothing.
  GLAY_MATH_STRETCH_INLINE,   ///< "An inline stretch size constraint": to be `inline_size` wide.
  GLAY_MATH_STRETCH_BLOCK,    ///< "A block stretch size constraint": to reach `ascent` above the baseline and `descent` below it.
  /** No size: an operator that is an invisible times is at a break of the formula's lines, and is set as the character its
      `linebreakmultchar` has (MathML 4, "Linebreaking of Expressions"). */
  GLAY_MATH_STRETCH_SHOWN
} GLAY_MathStretchKind;

/**
 * @brief The size an operator is to be stretched to (MathML Core, "Algorithm for stretching operators along the block
 * axis" and "... along the inline axis"). A math box gives it to the child that is an embellished operator, which hands it
 * on to its own, down to the `mo`; a box off that path neither reads it nor reports it, so its result stands whatever the
 * operator is asked. Zeroed: none.
 *
 * The sizes are the text's own, which are zero or negative where what is beside the operator is.
 */
typedef struct GLAY_MathStretch {
  GLAY_MathStretchKind kind;
  GLAY_Unit inline_size; ///< Zero but for ::GLAY_MATH_STRETCH_INLINE.
  GLAY_Unit ascent;      ///< Zero but for ::GLAY_MATH_STRETCH_BLOCK, as `descent` is.
  GLAY_Unit descent;
} GLAY_MathStretch;

/** @brief What a grid tells an item that is a subgrid of the tracks it shares (CSS Grid 2, #subgrids); made by layout
 * alone. */
typedef struct GLAY_Subgrid GLAY_Subgrid;

/**
 * @brief How a box settles where it starts among the floats of its block formatting context, where its space's
 * `bfc_offset` is an estimate (design.md §12, "Floats"). Zeroed: nothing to add to `bfc_offset`.
 */
typedef struct GLAY_FloatState {
  GLAY_Unit margin_base;  ///< The block offset the margins of `margin_strut` start at, and those of the box's content that join them.
  bool has_clear;         ///< Clearance above the box, or above a box it starts: it starts no higher than `clear_to`.
  GLAY_Unit clear_to;     ///< With `has_clear`: the outer bottom of the floats to clear.
  bool settle_only;       ///< Only where the box starts is asked for: one that settles it returns before its content is laid out (::GLAY_LayoutOutputs::settled_only).
  uint8_t adjoining;      ///< The sides with a float placed since `margin_base`, which moves with the margins (bit 0 line-left, bit 1 line-right).
} GLAY_FloatState;

/**
 * @brief What `block-step-insert` puts inside the border of a table (CSS Rhythmic Sizing 1), in the table's own flow: on each side what its
 * padding is larger or smaller by, and what its rows get beyond the block size it has without. Negative where the size is rounded down.
 */
typedef struct GLAY_TableStep {
  GLAY_Unit inline_start, inline_end, block_start, block_end; ///< Padding.
  GLAY_Unit content;                                          ///< Block size of the rows; of a table across its container the columns', which `fixed_block` holds.
} GLAY_TableStep;

/** @brief The constraint space (design.md §3). Start from glay_space_init(). */
typedef struct GLAY_ConstraintSpace {
  size_t size;                       ///< `sizeof(GLAY_ConstraintSpace)`, set by glay_space_init().
  GMARK_CSS_Flow flow;               ///< The writing mode the space is expressed in.
  GLAY_Size available_inline;        ///< The available inline size.
  GLAY_Size available_block;         ///< The available block size.
  GLAY_Size percent_inline;          ///< What an inline-axis percentage resolves against.
  GLAY_Size percent_block;           ///< What a block-axis percentage resolves against.
  GLAY_Size fixed_inline;            ///< A used inline size the parent imposes (flex, grid, stretch), or indefinite for none.
  GLAY_Size fixed_block;             ///< A used block size the parent imposes, or indefinite for none.
  GLAY_LogicalOffset bfc_offset;     ///< Where the box's border box starts in its block formatting context, as far as the parent knows: its block-start edge, and its line-left edge whatever its direction is.
  /**
   * `bfc_offset` is where the box lies whatever its content is, `margin_strut` counted in. Unset, it is the parent's
   * estimate: a box whose own margins, content or clearance settle another returns it
   * (::GLAY_LayoutOutputs::bfc_block_offset), and is laid out once more with this set where the estimate was read.
   */
  bool bfc_settled;
  GLAY_ExclusionSpace * exclusions; ///< The floats in force (NULL: none), in that context's coordinates; borrowed (immutable, so not const: a result that keeps it takes a reference).
  GLAY_MarginStrut margin_strut;     ///< The margins collapsing into the box's block-start margin so far.
  GLAY_Fragmentainer fragmentainer;  ///< The fragmentation context.
  const GLAY_Environment * environment; ///< The caller's environment; NULL means none was given.
  GLAY_LineClamp line_clamp;         ///< The clamp point to look for (zeroed: none).
  GLAY_Scrollport scrollport;        ///< The nearest scroll container above the box, for an orthogonal flow's fallback (zeroed: none).
  GLAY_TextGroup text_group;         ///< The group alignment in force in the box's block formatting context (zeroed: none).
  uint8_t flex_block;                ///< A ::GLAY_FlexBlock: what the box's flex container asks of its block size (zeroed: nothing).
  GLAY_BaselineShim baseline_shim;   ///< Block padding the box's grid container adds to its own (zeroed: none).
  bool content_inline;               ///< The parent found the box's own inline size, where `auto`, from the box's content (shrink-to-fit), so it is indefinite (CSS Sizing 3).
  GLAY_Subgrid * subgrid;            ///< The parent grid's tracks, where the box is a subgrid; or NULL. Borrowed, as `exclusions` is.
  uint8_t fragmentainer_start;       ///< A ::GLAY_FragmentainerStart: what precedes the box in its fragmentainer.
  /** Definite: the box begins one whose own block size ends in this fragmentainer, and which therefore stays in it, unless
      the box starts further than this below `bfc_offset`. Content of the box that finds no room, and has nothing before it to
      break after, then overflows, as there is nowhere for it to go with. */
  GLAY_Size fragmentainer_held;
  /** Whether nothing of the boxes round it that go on after a break comes before the box in this fragment: its first line may be
      the first one after the break. Also of a box that is not divided, and is told no fragmentainer. Read with
      `fragmentainer_start`. */
  bool after_break;
  GLAY_BreakPoint * stop_at;         ///< Where the box is to break, a point in it, or NULL for where it has to. Borrowed, as `exclusions` is.
  GLAY_CellBorders cell_borders;     ///< A cell's collapsed borders (zeroed: its own).
  GLAY_LineGrid line_grid;           ///< The line grid in force (zeroed: none).
  GLAY_CharacterAxis character_axis; ///< Where a cell's column aligns characters (zeroed: nowhere).
  GLAY_MathStretch math_stretch;     ///< What an operator is to be stretched to (zeroed: nothing).
  GLAY_FloatState float_state;       ///< With `bfc_offset`: how the box settles it.
  /**
   * The physical sides on which stretch-fit sizing counts the box's margin as zero, a bit `1 << GMARK_CSS_Side` each: the
   * block-start and block-end sides of `flow` where the margin could collapse with the parent's (CSS Sizing 3, "Stretch-fit
   * Sizing"). Zero for none.
   */
  uint8_t stretch_joined;
  GLAY_Size cell_length;             ///< To an anonymous block in a table cell with a length for its `height`: that, which percentages of replaced elements are of (zeroed: none).
  GLAY_Unit table_captions;          ///< To a table: how wide its captions need it, border box, whatever columns collapse (zeroed: they need nothing).
  GLAY_WrapContext * wrap;           ///< What the box's lines keep out of besides the floats (NULL: nothing). Borrowed, as `exclusions` is.
  GLAY_PlacedBoxes * placed;         ///< In a fragmentainer: what an earlier layout of the fragmented flow found of its positioned boxes (NULL: nothing). Borrowed, as `exclusions` is.
  GLAY_TableStep table_step;         ///< To a table: what `block-step-size` puts inside its border (zeroed: nothing).
} GLAY_ConstraintSpace;

/** @brief A zeroed space with `size` set: horizontal-tb, ltr, everything indefinite, no exclusions. */
GLAY_API void glay_space_init(GLAY_ConstraintSpace * space);

/**
 * @brief Check a space's values: `size`, the flow's enumerations, each size's kind (a percentage basis
 * or fixed size is definite or indefinite only, as is each scrollport size), no negative definite size, the strut's
 * signs, the fragmentainer and what precedes the box in it, a cell's border widths, the line grid's pitch and
 * what a math stretch asks for.
 *
 * @return ::GLAY_OK or ::GLAY_ERR_INVALID with `error->field` naming the field.
 */
GLAY_API GLAY_Result glay_space_check(const GLAY_ConstraintSpace * space, GLAY_Error * error);

/** @brief The fields of a space, as a dependency report names them (deps.h). */
typedef enum GLAY_SpaceField {
  GLAY_FIELD_AVAILABLE_INLINE = 0, ///< A size field: the report gives an interval.
  GLAY_FIELD_AVAILABLE_BLOCK,      ///< A size field.
  GLAY_FIELD_PERCENT_INLINE,       ///< A size field.
  GLAY_FIELD_PERCENT_BLOCK,        ///< A size field.
  GLAY_FIELD_FIXED_INLINE,         ///< A size field.
  GLAY_FIELD_FIXED_BLOCK,          ///< A size field. The size fields come first and are GLAY_FIELD_SIZE_COUNT in number.
  GLAY_FIELD_FLOW,                 ///< Compared for equality.
  GLAY_FIELD_BFC_OFFSET,           ///< Compared for equality, with `bfc_settled` and `float_state`.
  GLAY_FIELD_EXCLUSIONS,           ///< Compared for equality of contents, or by whether any reaches a band (glay_deps_clear_band()).
  GLAY_FIELD_MARGIN_STRUT,         ///< Compared for equality.
  GLAY_FIELD_FRAGMENTAINER,        ///< Compared for equality, every member; or by the room left (glay_deps_room()).
  GLAY_FIELD_ENVIRONMENT,          ///< Compared by glay_environment_equal().
  GLAY_FIELD_LINE_CLAMP,           ///< Compared for equality, every member.
  GLAY_FIELD_SCROLLPORT,           ///< Compared for equality: each size's kind, and its value where definite.
  GLAY_FIELD_TEXT_GROUP,           ///< Compared for equality, every member.
  GLAY_FIELD_FLEX_BLOCK,           ///< Compared for equality.
  GLAY_FIELD_BASELINE_SHIM,        ///< Compared for equality, every member.
  GLAY_FIELD_CONTENT_INLINE,       ///< Compared for equality.
  GLAY_FIELD_SUBGRID,              ///< Compared for equality of contents.
  GLAY_FIELD_FRAGMENTAINER_START,  ///< Compared for equality, `fragmentainer_held` with it.
  GLAY_FIELD_STOP_AT,              ///< Compared by glay_break_point_equal().
  GLAY_FIELD_CELL_BORDERS,         ///< Compared for equality, every member.
  GLAY_FIELD_LINE_GRID,            ///< Compared for equality, every member.
  GLAY_FIELD_MATH_STRETCH,         ///< Compared for equality, every member.
  GLAY_FIELD_STRETCH_JOINED,       ///< Compared for equality.
  GLAY_FIELD_CELL_LENGTH,          ///< Compared for equality: the kind, and the value where definite.
  GLAY_FIELD_TABLE_CAPTIONS,       ///< Compared for equality.
  GLAY_FIELD_CHARACTER_AXIS,       ///< Compared for equality, every member.
  GLAY_FIELD_WRAP,                 ///< Compared for equality of contents.
  GLAY_FIELD_PLACED,               ///< Compared for equality of contents.
  GLAY_FIELD_TABLE_STEP,           ///< Compared for equality, every member.
  GLAY_FIELD_COUNT                ///< The number of fields; not itself one.
} GLAY_SpaceField;

/** @brief The number of size fields, which are the first fields of ::GLAY_SpaceField. */
#define GLAY_FIELD_SIZE_COUNT 6

/** @brief A static name for a field ("available_inline", ...), or NULL outside the enumeration. */
GLAY_API const char * glay_space_field_name(GLAY_SpaceField field);

/** @brief The size field `field` of `space`, or NULL when `field` is not a size field. */
GLAY_API const GLAY_Size * glay_space_size_field(const GLAY_ConstraintSpace * space, GLAY_SpaceField field);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_SPACE_H
