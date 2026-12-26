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
 * The record of a container's gaps (gaps.h; design.md section 14, "Gap decorations"), made from data alone: the gutters
 * and the items' areas of a grid, or the lines and the gaps in them of a flex container.
 */

#ifndef GHOTI_IO_GLAY_GAPS_INTERNAL_H
#define GHOTI_IO_GLAY_GAPS_INTERNAL_H

#include <ghoti.io/layout/gaps.h>
#include <ghoti.io/layout/macros.h>

#include "flow_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** An interval along one axis, in the container's border box. */
typedef struct GLAY_GapSpan {
  GLAY_Unit start, end;
} GLAY_GapSpan;

/** The tracks an item covers, per axis (0 the columns), as [start, end): a gutter `i` is between tracks `i` and `i + 1`. */
typedef struct GLAY_GapArea {
  uint32_t start[2], end[2];
} GLAY_GapArea;

/** One flex line: its extent in the cross axis, and the `count` gaps between its items, from `first`. */
typedef struct GLAY_GapLine {
  GLAY_GapSpan cross;
  size_t first, count;
  size_t number; /* of the first gap in it, */
  size_t line;   /* and of the line, in the whole container */
} GLAY_GapLine;

/** Whether one of the container's rules has a style that draws. */
bool glay__gaps_wanted(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);

/**
 * A grid's record. `gutters[x]` are the `count[x]` gutters between the tracks of axis `x`, and `extent[x]` runs from its
 * first track to its last; `rows_before` gutters of its rows are in earlier fragments. ::GLAY_ERR_LIMIT where the items
 * span more than `limit` tracks in all. `*out` is one allocation of `a`'s.
 */
GLAY_Result glay__gaps_grid(const GLAY_Allocator * a, const GLAY_GapSpan * const gutters[2], const size_t count[2],
    size_t rows_before, const GLAY_GapSpan extent[2], const GLAY_GapArea * areas, size_t area_count, uint64_t limit, GLAY_FragmentGaps ** out,
    GLAY_Error * error);

/** An item of a grid lanes container: the tracks [start, end) of the grid axis it covers, where its margin box was placed
    in the stacking axis (`at`, which the gutter before it ends at), where that box is once aligned there, and its border
    box along the grid axis and along the stacking one. */
typedef struct GLAY_LaneItem {
  uint32_t start, end;
  GLAY_Unit at;
  GLAY_GapSpan margin;
  GLAY_GapSpan across, along;
  bool leads; /**< a part's: the gap before it is beside it even where what it follows is in an earlier part */
} GLAY_LaneItem;

/** What of a container that breaks a record of its grid lanes counts: the gaps of the grid axis that are before those here
    and there are in all (`all` 0: these are all), and, of each track here, how many of its items are before the first here
    and how many it has (NULL: all are here). */
typedef struct GLAY_GapNumbering {
  size_t before, all;
  const size_t * skipped, * whole;
} GLAY_GapNumbering;

/**
 * A grid lanes container's record. `gutters` are the `tracks - 1` gutters of the grid axis, `extent` what its tracks and
 * their gaps cover there, `range` what its gaps cover in the stacking axis, `gap` the gutter there, and `stacking` that
 * axis. The gaps of an axis are numbered, for the lists of gap decorations, from its end where its `_back` is true: the
 * direction the lanes are filled and searched in. The record is linear in the items and the tracks they cover; ::GLAY_ERR_LIMIT where those are more than `limit`.
 */
GLAY_Result glay__gaps_lanes(const GLAY_Allocator * a, const GLAY_GapSpan * gutters, size_t tracks, GLAY_GapSpan extent,
    GLAY_GapSpan range, GLAY_Unit gap, GLAY_GapAxis stacking, bool stacking_back, bool tracks_back, const GLAY_LaneItem * items, size_t item_count, const GLAY_GapNumbering * numbering, uint64_t limit,
    GLAY_FragmentGaps ** out, GLAY_Error * error);

/** A row of a multi-column container's columns. */
typedef struct GLAY_ColumnRow {
  GLAY_GapSpan along;     ///< Where its columns are along them.
  int64_t lead, between;  ///< What aligning the columns put before the first and between each two, in units.
  size_t columns;         ///< How many are there.
  bool spanner;           ///< It is no row, but what spans the columns there; of `along` then only the end counts, and that only of the last.
  bool under;             ///< A row gap is above it, `gap` along the columns, the container's `number`th. All rows then have their columns in the same places.
  GLAY_GapSpan gap;
  size_t number;
} GLAY_ColumnRow;

/** Where the gap after column `k` lies across the columns of a row. */
typedef GLAY_GapSpan (*GLAY_ColumnGapFn)(const void * ctx, const GLAY_ColumnRow * row, size_t k);

/**
 * A multi-column container's record. It has `count` columns in each of its `row_count` rows, whether something is in them or not, and those
 * that overflow a row. The gap between two columns goes through all rows, and what spans the columns between two rows lies across it.
 * A row gap is as long as the content box, `across`; the container has `row_total` of them as far as is known.
 * Columns that overflow have gaps in their own row alone, and so have the columns of a row that is aligned otherwise than the one above.
 * ::GLAY_ERR_LIMIT where what is beside the gaps changes more than `limit` times in all. `*out` is one allocation of `a`'s.
 */
GLAY_Result glay__gaps_columns(const GLAY_Allocator * a, const GLAY_ColumnRow * rows, size_t row_count, size_t count, GLAY_GapSpan across,
    size_t row_total, GLAY_ColumnGapFn where, const void * ctx, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error);

/**
 * A flex container's record. `gaps` are the gaps between the items, in item order, line after line, along the main axis;
 * `lines` are in line order, which with `reversed` runs from the cross axis's end. `main` is the content box's extent in
 * the main axis; `column` says that axis is the block axis.
 */
GLAY_Result glay__gaps_flex(const GLAY_Allocator * a, const GLAY_GapLine * lines, size_t line_count,
    const GLAY_GapSpan * gaps, GLAY_GapSpan main, bool column, bool reversed, GLAY_FragmentGaps ** out, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GAPS_INTERNAL_H
