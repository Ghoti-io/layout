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
 * @file
 *
 * What the exclusion space (space.h) answers inside the library: adding a float to one, the room beside the floats at a
 * block position, and the first position where a box fits (design.md §12, "Floats").
 *
 * A space is immutable and shares what it has in common with the space it was made from, so a layout that is only being
 * tried may add floats to its own copy: the cost is of the order of the logarithm of the number of floats, in time and
 * in memory, and the space it started from is untouched, also when the memory for the new one runs out.
 *
 * Every position is an offset in the block formatting context, along its block axis and from line-left, so nothing here
 * knows a writing mode or a direction; float_internal.h has the way there and back from a box in it. A float takes up
 * the block positions from its outer top to its outer bottom, the bottom itself not included; one whose margin box has
 * no block size, or a negative one, takes up none and still counts for the last top and the end (CSS 2 §9.5: "floats
 * with zero outer height or negative outer height do not shorten line boxes"). So does one whose margin box has no
 * inline size, or a negative one: the text would have a line, a box and another float end at it, and browsers put them
 * across it (csswg-drafts issue 2312, open).
 *
 * Boxes and floats are placed by margin boxes, and so is every answer here but glay__exclusions_line_room(), which lines
 * go by: that one reads the contours of the exclusions that have one (shape_outside.h).
 */

#ifndef GHOTI_IO_GLAY_EXCLUSION_H
#define GHOTI_IO_GLAY_EXCLUSION_H

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The room the floats leave over a band of block positions. */
typedef struct GLAY_ExclusionRoom {
  GLAY_Unit start; ///< The furthest inline end of the inline-start floats in the band; glay_unit_min() for none.
  GLAY_Unit end;   ///< The nearest inline start of the inline-end floats in the band; glay_unit_max() for none.
  /** The lowest and highest band tops, both included, between which a band of the same block size is known to have the
      same room (it may have it further too): what a result that read the room may be reused for. */
  GLAY_Unit same_from, same_to;
} GLAY_ExclusionRoom;

/** Where a box is to fit beside the floats. */
typedef struct GLAY_ExclusionFit {
  GLAY_ExclusionSide side;            ///< The side it is put against.
  GLAY_Unit top;                      ///< The least block offset it may have.
  GLAY_Unit inline_start, inline_end; ///< The edges of the containing block it is put between.
  GLAY_LogicalSize size;              ///< Its size. A block size of zero or less asks about the position `top` alone.
} GLAY_ExclusionFit;

/** One bit for each side, as a set of them (`clear`). */
#define GLAY_EXCLUSION_SIDE_START 1u
#define GLAY_EXCLUSION_SIDE_END 2u

/**
 * `space` (NULL: the empty one) with one exclusion more, as `*out`, a new reference; `space` stays as it was. Unlike
 * glay_exclusions_create() this takes a margin box of a negative size, which negative margins give. `allocator` (NULL:
 * the default one) is read only when `space` is NULL: spaces that share parts share an allocator.
 *
 * @return ::GLAY_OK, ::GLAY_ERR_INVALID (a side outside the enumeration), ::GLAY_ERR_UNSUPPORTED (one of `wrap-flow`) or ::GLAY_ERR_OOM; `*out` is untouched then.
 */
GLAY_Result glay__exclusions_add(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space,
    const GLAY_Exclusion * exclusion, GLAY_ExclusionSpace ** out, GLAY_Error * error);

/** The room over the band of `block_size` from `top` (zero or less: at the position `top` alone). `visits` (may be NULL)
    has the tree nodes looked at added to it, here and below. */
void glay__exclusions_room(const GLAY_ExclusionSpace * space, GLAY_Unit top, GLAY_Unit block_size, GLAY_ExclusionRoom * out,
    size_t * visits);

/**
 * The room a line has over the band (CSS Shapes 1): as glay__exclusions_room(), but an exclusion with a contour reaches
 * only as far as its float area does in the band, and nowhere where the area is not in it. Without contours in the band it
 * is that function's answer at its cost; with them each exclusion of the band is looked at, and each contour that could
 * matter is asked (a bounded number of steps, counted in `visits`), and the room is known to be the same at `top` alone.
 */
void glay__exclusions_line_room(const GLAY_ExclusionSpace * space, GLAY_Unit top, GLAY_Unit block_size,
    GLAY_ExclusionRoom * out, size_t * visits);

/**
 * Where a line `line` large (its inline size what its first piece needs) goes that starts at `top` and does not fit there
 * between the edges of `content`, the content box it is in: `*next`, below `top`, or `top` itself where nothing narrows the
 * content box there and it is wider than that box, so that it fits no better anywhere (CSS 2 §9.5: "shifted downward ... until either some content fits or there
 * are no more floats present"). Beside a contour the room is another at every position, and it is the first whole number of
 * CSS px down with room over the line's whole height, as both pinned browsers look for it; the text names no step. With no
 * contour in the band it is only where the floats beside it next change, from where to ask again.
 *
 * False when it took more than `most` steps, `*next` being as far as it came. A band that holds the middle of the line at
 * each of several positions rules them all out at once, so the steps are of the order of the distance divided by the
 * line's height, times the logarithm of it and of the contours' pieces. `visits` as in glay__exclusions_room().
 */
bool glay__exclusions_line_fit(const GLAY_ExclusionSpace * space, GLAY_Unit top, const GLAY_LogicalRect * content,
    GLAY_LogicalSize line, size_t most, GLAY_Unit * next, size_t * visits);

/**
 * The first block offset at or below `fit->top` where the box overlaps no float over its whole block size, and, unless it
 * touches the containing block's edge on its own side, does not reach past the other one. There always is one: below the
 * floats a box fits however wide it is.
 */
GLAY_Unit glay__exclusions_fit(const GLAY_ExclusionSpace * space, const GLAY_ExclusionFit * fit, size_t * visits);

/** The lowest outer bottom of the floats on `sides` (GLAY_EXCLUSION_SIDE_*): what `clear` clears; glay_unit_min() for none. */
GLAY_Unit glay__exclusions_end(const GLAY_ExclusionSpace * space, unsigned sides);

/** The same of the initial letters on `sides` (GLAY_Exclusion::letter), which are no floats. */
GLAY_Unit glay__exclusions_letters_end(const GLAY_ExclusionSpace * space, unsigned sides);

/**
 * `space` (NULL: the empty one) with the marks of a fragmentainer whose floats do not all end in it, as `*out`, a new reference: floats on
 * `sides` (GLAY_EXCLUSION_SIDE_*) go on in a later one, so that nothing here is past them, and with `barred` no float may be placed any
 * more, since one before it has been put off ("the order of floats is preserved across all fragments": CSS Fragmentation 3, 5.1). Marks
 * are kept by glay__exclusions_add(), and spaces of other marks are not equal.
 */
GLAY_Result glay__exclusions_mark(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space, unsigned sides, bool barred,
    GLAY_ExclusionSpace ** out, GLAY_Error * error);
/** The side of `e` that lines go up to. */
static inline GLAY_Unit glay__exclusion_edge(const GLAY_Exclusion * e) {
  return e->side == GLAY_EXCLUSION_INLINE_START ? glay_unit_add(e->rect.offset.inline_offset, e->rect.size.inline_size, NULL) : e->rect.offset.inline_offset;
}
/** What is told of a float that goes on: how much of its margin box is still to come, and the side of it that lines go up to. */
typedef struct GLAY_ExclusionRest {
  GLAY_Unit high; ///< 0: nothing goes on.
  GLAY_Unit edge;
} GLAY_ExclusionRest;
/**
 * `space` marked for a float on `side` that goes on, with what is still to come of it. It takes no room here: lines that are to be in the next
 * fragmentainer, which are laid out in this one only to be counted, are beside it there (glay__exclusions_next_room()).
 */
GLAY_Result glay__exclusions_rest(const GLAY_Allocator * allocator, const GLAY_ExclusionSpace * space, GLAY_ExclusionSide side,
    GLAY_ExclusionRest rest, GLAY_ExclusionSpace ** out, GLAY_Error * error);
/** The room `at` far down the next fragmentainer beside the floats that go on there; `same_to` as in glay__exclusions_room(). */
void glay__exclusions_next_room(const GLAY_ExclusionSpace * space, GLAY_Unit at, GLAY_ExclusionRoom * out);
/** The sides so marked. */
unsigned glay__exclusions_go_on(const GLAY_ExclusionSpace * space);
/** Whether it is marked as barred. */
bool glay__exclusions_barred(const GLAY_ExclusionSpace * space);

/** The lowest outer top of any float, which no later float may be above (CSS 2 §9.5.1, rule 5); glay_unit_min() for none. */
GLAY_Unit glay__exclusions_last_top(const GLAY_ExclusionSpace * space);

/** The index of the first exclusion at or after `from` that takes up a position of the band; the count when none does. */
size_t glay__exclusions_in_band(const GLAY_ExclusionSpace * space, size_t from, GLAY_Unit top, GLAY_Unit block_size,
    size_t * visits);

/** A hash of the exclusions in their order: equal for equal spaces, however each was made. */
uint64_t glay__exclusions_hash(const GLAY_ExclusionSpace * space);

/** glay_exclusions_equal(), counting the nodes it compared. */
bool glay__exclusions_same(const GLAY_ExclusionSpace * a, const GLAY_ExclusionSpace * b, size_t * visits);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_EXCLUSION_H
