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
  GLAY_EXCLUSION_INLINE_START = 0, ///< A float to the inline-start side (`float: inline-start`, or `left` in an LTR horizontal flow).
  GLAY_EXCLUSION_INLINE_END        ///< A float to the inline-end side.
} GLAY_ExclusionSide;

/** @brief One excluded area: a float's margin box, in the block formatting context's logical coordinates. */
typedef struct GLAY_Exclusion {
  GLAY_LogicalRect rect;
  GLAY_ExclusionSide side;
} GLAY_Exclusion;

/** @brief An immutable, reference-counted list of exclusions; NULL is the empty space. */
typedef struct GLAY_ExclusionSpace GLAY_ExclusionSpace;

/**
 * @brief Make an exclusion space holding a copy of `list` (`count` entries; `list` may be NULL when
 * `count` is 0). Its reference count is 1.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (no `out`, a NULL list with a count, a negative size or a
 *   side outside the enumeration), or ::GLAY_ERR_OOM.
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

/** @brief The fragmentainer a box is laid out in: its block size and how much of it precedes the box. */
typedef struct GLAY_Fragmentainer {
  GLAY_FragmentationKind kind;
  GLAY_Unit block_size;   ///< The fragmentainer's block size (read when `kind` is not NONE).
  GLAY_Unit block_offset; ///< Where in the fragmentainer the box's block-start edge falls.
} GLAY_Fragmentainer;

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
} GLAY_LineClamp;

/**
 * @brief The caller's environment: what a layout reads that no style says (design.md §3).
 *
 * The caller bumps `version` whenever any field changes, scroll state included; two environments
 * are the same input only when their versions and every field are equal, so a caller that forgets
 * to bump the version still never gets a stale result for a changed size.
 */
typedef struct GLAY_Environment {
  uint64_t version;
  GLAY_Unit viewport_width;      ///< The viewport's width; the initial containing block is the viewport less the gutters of the scrollbars it shows.
  GLAY_Unit viewport_height;     ///< Its height.
  /**
   * The thickness of the scrollbar of a box whose `scrollbar-width` is `auto`, and so of its gutter (CSS Overflow 3,
   * `scrollbar-gutter`): the room a scroll container sets aside between its border and its padding for each scrollbar
   * it shows. 0 for scrollbars that overlay the content and take no room. Never negative.
   */
  GLAY_Unit scrollbar_thickness;
  /** The same for a box whose `scrollbar-width` is `thin` (CSS Scrollbars 1); `none` takes no room. Never negative. */
  GLAY_Unit scrollbar_thin_thickness;
  const void * scroll;           ///< The caller's scroll state (offsets, snap choices), opaque here.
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
  GLAY_LogicalOffset bfc_offset;     ///< Where the box's border-box start lies in its block formatting context.
  GLAY_ExclusionSpace * exclusions; ///< The floats in force (NULL: none), in that context's coordinates; borrowed (immutable, so not const: a result that keeps it takes a reference).
  GLAY_MarginStrut margin_strut;     ///< The margins collapsing into the box's block-start margin so far.
  GLAY_Fragmentainer fragmentainer;  ///< The fragmentation context.
  const GLAY_Environment * environment; ///< The caller's environment; NULL means none was given.
  GLAY_LineClamp line_clamp;         ///< The clamp point to look for (zeroed: none).
  GLAY_Scrollport scrollport;        ///< The nearest scroll container above the box, for an orthogonal flow's fallback (zeroed: none).
} GLAY_ConstraintSpace;

/** @brief A zeroed space with `size` set: horizontal-tb, ltr, everything indefinite, no exclusions. */
GLAY_API void glay_space_init(GLAY_ConstraintSpace * space);

/**
 * @brief Check a space's values: `size`, the flow's enumerations, each size's kind (a percentage basis
 * or fixed size is definite or indefinite only, as is each scrollport size), no negative definite size, the strut's
 * signs, and the fragmentainer.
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
  GLAY_FIELD_BFC_OFFSET,           ///< Compared for equality.
  GLAY_FIELD_EXCLUSIONS,           ///< Compared for equality of contents.
  GLAY_FIELD_MARGIN_STRUT,         ///< Compared for equality.
  GLAY_FIELD_FRAGMENTAINER,        ///< Compared for equality.
  GLAY_FIELD_ENVIRONMENT,          ///< Compared by glay_environment_equal().
  GLAY_FIELD_LINE_CLAMP,           ///< Compared for equality, every member.
  GLAY_FIELD_SCROLLPORT,           ///< Compared for equality: each size's kind, and its value where definite.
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
