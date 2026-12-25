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
 * What a grid and its subgrids tell each other (CSS Grid 2, #subgrids; design.md section 14, "Subgrid").
 *
 * Down, in the constraint space (::GLAY_ConstraintSpace::subgrid): a GLAY_Subgrid says, for each axis of the subgrid's own
 * that is subgridded, which lines of the parent grid it spans, their names, and where they are once they are known. The
 * lines are those of the root grid, the nearest one that is not subgridded in the axis, so that a subgrid of a subgrid
 * shares one record of them however deep it is.
 *
 * Up, in the result: a GLAY_SubgridAsks says what the subgrid's items ask of the tracks it spans, margins, border and
 * padding of the subgrid counted in, which its parent takes as if they were its own items. A measure answers for the
 * subgrid's inline axis and a layout for its block axis, where the space asks for it (`collect`).
 *
 * Where the parent breaks across fragmentainers, both also say where the rows they share are in the fragment (GLAY_SubgridRows;
 * design.md section 16): down, those the parent has placed so far, and up, those the subgrid placed. So a row has one break.
 *
 * Every record is immutable once made, and counted. Lengths are raw layout units.
 */

#ifndef GHOTI_IO_GLAY_SUBGRID_H
#define GHOTI_IO_GLAY_SUBGRID_H

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/space.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An explicit line name of the parent (`start` its line), or a named area of its `grid-template-areas`; on its explicit
    grid's lines, the first 0. */
typedef struct GLAY_SubgridName {
  const char * name;
  uint32_t length;
  int32_t start, end;
} GLAY_SubgridName;

/** The names of one axis of a grid that has subgrids. */
typedef struct GLAY_SubgridNames {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t line_count, area_count;
  GLAY_SubgridName * lines, * areas;
} GLAY_SubgridNames;

/** A line of the root grid and the track after it (the last line has none). */
typedef struct GLAY_SubgridTrack {
  int64_t start;    ///< Where an area that starts at the line starts, in the root's content box, and
  int64_t end;      ///< where one that ends at it ends: the two sides of the gutter.
  int64_t fixed;    ///< The track's fixed maximum size, or -1.
  int64_t most[2];  ///< How far the shared baseline of the track's first and last baseline groups is from its start and end.
  bool grows;       ///< A break in it makes it longer (glay__grid_row()).
  bool intrinsic;   ///< It is sized by its items, as far as a baseline cycle goes (#row-align).
} GLAY_SubgridTrack;

/** The tracks of one axis of a root grid. */
typedef struct GLAY_SubgridTracks {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  uint32_t count;
  bool sized;  ///< The places and baselines are known.
  GLAY_SubgridTrack * track; ///< `count + 1` of them, in the same block of memory.
} GLAY_SubgridTracks;

/** One axis of a subgrid, in the subgrid's own direction. */
typedef struct GLAY_SubgridAxis {
  bool subgridded;
  bool collect;               ///< Its items' contributions are asked for.
  uint32_t span;              ///< The tracks it spans.
  GLAY_SubgridNames * names;  ///< The parent's names, on whose lines
  int32_t name_from;          ///< the subgrid starts (its lowest line);
  bool name_flip;             ///< the parent's axis runs the other way.
  GLAY_SubgridTracks * tracks;
  uint32_t root_from;         ///< The lowest root line it spans.
  bool root_flip;
  int64_t area_at;            ///< Where its area starts in the root's content box, negated where `root_flip`,
  int64_t area_size;          ///< and its size there; where the tracks are sized.
  int64_t gap;                ///< The parent's `gap`, and whether it
  bool root_gap;              ///< is the root's own, `normal` in every subgrid since.
} GLAY_SubgridAxis;

/** Where a line's two sides are in a fragment, from the subgrid's border box there: those of the root's gutters. */
typedef struct GLAY_SubgridRow {
  int64_t start, end;
  int64_t more; ///< What it is longer by than that in the subgrid: what a gap that went had past the break, where an item there is over it.
} GLAY_SubgridRow;

/** The rows of a subgrid that are in one fragment, from its row `from` on. */
typedef struct GLAY_SubgridRows {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  uint32_t from, count;
  bool on;     ///< The last of them goes on in the next fragment.
  bool ends;   ///< Those after them are in later fragments. Down, where it is false, they are the subgrid's to place.
  uint32_t own; ///< The subgrid's row from which on it breaks by itself, whatever the parent's rows do; UINT32_MAX: none.
  GLAY_SubgridRow * at; ///< In the same block of memory. The first one's start is 0 where the row began in an earlier fragment.
} GLAY_SubgridRows;

struct GLAY_Subgrid {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  uint64_t weight; ///< The lines and names of every subgrid from the root down to this one.
  GLAY_SubgridAxis axis[2];
  GLAY_SubgridRows * rows; ///< Those of this fragment that are placed, or NULL.
};

/** What one or more items of a subgrid ask of the tracks `start` to `start + span`. In a baseline group (1 flush with the
    area's start, 2 with its end) `base` is the distance from that edge to the baseline and `ask` the rest. The margin,
    border, padding and scrollbar gutter of a subgrid at its own edges ask one track each: `edges` is 1 for its start, 2
    for its end, 3 for both where it spans one track, and 0 for items. */
typedef struct GLAY_SubgridAsk {
  uint32_t start, span;
  uint8_t group;
  uint8_t edges;
  bool both;       ///< An item of a subgrid with no definite place in grid lanes: what both edges take is its own, wherever it goes.
  int64_t ask[4]; ///< Its minimum, min-content and max-content contributions, and what is left of an automatic minimum where the tracks give it none.
  int64_t base[4];
} GLAY_SubgridAsk;

typedef struct GLAY_SubgridAsks {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  uint64_t weight; ///< The entries of this list and of those it was made of.
  size_t count;
  GLAY_SubgridAsk * at; ///< In the same block of memory.
} GLAY_SubgridAsks;

GLAY_Subgrid * glay__subgrid_ref(GLAY_Subgrid * subgrid);
void glay__subgrid_unref(GLAY_Subgrid * subgrid);
/** Whether the two say the same to a subgrid, wherever in the root grid it lies. */
bool glay__subgrid_equal(const GLAY_Subgrid * a, const GLAY_Subgrid * b);

/** `subgrid` with `rows`, of which it takes a reference. NULL when out of memory. */
GLAY_Subgrid * glay__subgrid_with_rows(const GLAY_Allocator * a, const GLAY_Subgrid * subgrid, GLAY_SubgridRows * rows);

/** Room for `count` rows, zeroed; NULL when out of memory. */
GLAY_SubgridRows * glay__subgrid_rows_create(const GLAY_Allocator * a, uint32_t count);
GLAY_SubgridRows * glay__subgrid_rows_ref(GLAY_SubgridRows * rows);
void glay__subgrid_rows_unref(GLAY_SubgridRows * rows);
/** Whether the two have the same rows in the same places, whatever ended them. */
bool glay__subgrid_rows_equal(const GLAY_SubgridRows * a, const GLAY_SubgridRows * b);

/** Names whose bytes are copied; `lines` and `areas` hold what is given. NULL when out of memory. */
GLAY_SubgridNames * glay__subgrid_names_create(const GLAY_Allocator * a, const GLAY_SubgridName * lines, size_t line_count,
    const GLAY_SubgridName * areas, size_t area_count);
GLAY_SubgridNames * glay__subgrid_names_ref(GLAY_SubgridNames * names);
void glay__subgrid_names_unref(GLAY_SubgridNames * names);

/** `count` tracks, zeroed; NULL when out of memory. */
GLAY_SubgridTracks * glay__subgrid_tracks_create(const GLAY_Allocator * a, uint32_t count);
GLAY_SubgridTracks * glay__subgrid_tracks_ref(GLAY_SubgridTracks * tracks);
void glay__subgrid_tracks_unref(GLAY_SubgridTracks * tracks);

/** The root track the subgrid's track `index` is. */
const GLAY_SubgridTrack * glay__subgrid_track(const GLAY_SubgridAxis * axis, uint32_t index);
/** Where an area that starts, and one that ends, at the subgrid's line `line` does so in the root, negated where flipped. */
void glay__subgrid_line(const GLAY_SubgridAxis * axis, uint32_t line, int64_t * start, int64_t * end);
/** GLAY_SubgridTrack::most of the subgrid's track `index`, by its own start (0) or end (1). */
int64_t glay__subgrid_most(const GLAY_SubgridAxis * axis, uint32_t index, int end);

/**
 * The list a subgrid answers with: `asks`, its items' in its own lines (changed and reordered), with its edges added (at
 * its own two `lead` and `tail`: margin, border, padding and scrollbar gutter; elsewhere half of what its `gap` has over
 * the parent's), merged by area and group, and each edge as an ask of the outer track by itself, whether or not an item is
 * there. The specification adds edges to the nearest items (#subgrid-edge-placeholders); every browser does this, and
 * the text is to follow (csswg-drafts issue 7465).
 * ::GLAY_ERR_LIMIT where the weight passes `limit`.
 */
GLAY_Result glay__subgrid_asks_create(const GLAY_Allocator * a, GLAY_SubgridAsk * asks, size_t count, uint64_t weight,
    const GLAY_SubgridAxis * axis, int64_t lead, int64_t tail, int64_t gap, uint64_t limit, GLAY_SubgridAsks ** out,
    GLAY_Error * error);
GLAY_SubgridAsks * glay__subgrid_asks_ref(GLAY_SubgridAsks * asks);
void glay__subgrid_asks_unref(GLAY_SubgridAsks * asks);
bool glay__subgrid_asks_equal(const GLAY_SubgridAsks * a, const GLAY_SubgridAsks * b);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_SUBGRID_H
