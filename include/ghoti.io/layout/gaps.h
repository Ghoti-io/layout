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
 * @file gaps.h
 *
 * The gaps of a container (CSS Gap Decorations 1): where each gutter between a flex or grid container's items lies,
 * which other gutters it meets, and what is on either side of it. A painter draws the rules in them; layout says
 * nothing of how a rule looks. Lengths are in device px, as every length of a fragment.
 *
 * A container has gaps recorded only where its style gives one of its rules a style that draws, so that no other
 * container pays for them. The record is linear in the tracks, the items and the tracks the items span: a grid of
 * many tracks and few items has a short one, however many cells it has.
 */

#ifndef GHOTI_IO_GLAY_GAPS_H
#define GHOTI_IO_GLAY_GAPS_H

#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Which gaps: the ones `column-rule-*` draws in, or `row-rule-*`. They are the container's logical axes. */
typedef enum GLAY_GapAxis {
  GLAY_GAP_COLUMN = 0, ///< A gap between columns: it runs along the block axis.
  GLAY_GAP_ROW = 1     ///< A gap between rows: it runs along the inline axis.
} GLAY_GapAxis;

/** @brief What laid the gaps out: `normal` in `rule-break` and `rule-visibility-items` depends on it. */
typedef enum GLAY_GapContainer {
  GLAY_GAPS_FLEX = 1,
  GLAY_GAPS_GRID,
  GLAY_GAPS_MULTICOL, ///< One column gap between each two columns that are there, those that overflow too, and a row gap between rows that wrap.
  /** A grid lanes container. In its grid axis, a gap between each two tracks, as a grid's; in its stacking axis
      (::GLAY_FragmentGaps::stacking), a gap of its own in each track before each item but the first there. */
  GLAY_GAPS_LANES
} GLAY_GapContainer;

/** @brief ::GLAY_GapJunction::crossing where no one gap crosses. */
#define GLAY_GAP_NONE SIZE_MAX

/**
 * @brief Where a gap meets gaps of the other axis.
 *
 * `start` and `end` are along the gap, from the fragment's border-box start edge in that axis, and bound the union of
 * the gaps met there.
 */
typedef struct GLAY_GapJunction {
  GLAY_Unit start, end;
  /** The gap of the other axis met there, an index into its ::GLAY_FragmentGaps::gaps. ::GLAY_GAP_NONE where nothing
      is, and between flex lines, where the gaps met are the two lines' own and may be several. */
  size_t crossing;
  /** A second gap of the other axis met there, ::GLAY_GAP_NONE where there is none: in grid lanes the two tracks beside
      a gap of the grid axis each have gaps of their own, and two of them may meet it at one place. */
  size_t beside;
} GLAY_GapJunction;

/** @brief What a segment of a gap has beside it, as bits. */
typedef enum GLAY_GapFlag {
  /** An item lies across the gap there. ::GLAY_GAP_BEFORE and ::GLAY_GAP_AFTER are set with it. */
  GLAY_GAP_CROSSED = 1,
  GLAY_GAP_BEFORE = 2, ///< An item is beside it on the start side of the gap.
  GLAY_GAP_AFTER = 4   ///< An item is beside it on the end side.
} GLAY_GapFlag;

/** @brief Consecutive segments of one gap with the same flags. */
typedef struct GLAY_GapRun {
  size_t end;    ///< One past its last segment; it starts where the run before it ends, the first at 0.
  unsigned flags; ///< ::GLAY_GapFlag bits. Always 0 in a flex container, whose items never cross a gap.
} GLAY_GapRun;

/** @brief A stretch along a gap, from the fragment's border-box start edge in that axis. */
typedef struct GLAY_GapStretch {
  GLAY_Unit start, end;
} GLAY_GapStretch;

/**
 * @brief One gap.
 *
 * Its junctions cut it into `junction_count + 1` segments: segment `k` runs from the end of junction `k - 1` (or the
 * gap's start) to the start of junction `k` (or the gap's end). `before` and `after` are where a gap of the other axis
 * touches its start and end from outside it, as the gap between two flex lines does; their `crossing` is
 * ::GLAY_GAP_NONE, and both offsets the gap's own edge, where none does.
 */
typedef struct GLAY_Gap {
  GLAY_LogicalRect rect; ///< The gutter, in the fragment's border box and flow. It holds the space an alignment added.
  const GLAY_GapJunction * junctions; ///< In order, apart. Several gaps may share one array.
  size_t junction_count;
  const GLAY_GapRun * runs; ///< At least one; the last one's `end` is `junction_count + 1`.
  size_t run_count;
  GLAY_GapJunction before, after;
  /** Which of the whole container's gaps of its axis it is, from 0. A fragment of a container that breaks has some of
      them, and one that a break falls in is in none, but keeps its place in the rules' lists of values. */
  size_t number;
  /** Among how many gaps `number` counts, for a repeater that fills a list of values; 0 is the container's
      ::GLAY_FragmentGaps::total of the axis. The gaps of one track in a grid lanes container's stacking axis are
      a list of their own. */
  size_t among;
  /** In the grid axis of a grid lanes container, where items are on both sides of the gap, which a segment's flags
      cannot say: the items of the tracks beside it lie at their own places along it. The stretches are in order and
      apart, and a gutter of the stacking axis between two items does not part them. NULL and 0 in every other gap. */
  const GLAY_GapStretch * both;
  size_t both_count;
} GLAY_Gap;

/** @brief A container's gaps. Everything it points to is the fragment's. */
typedef struct GLAY_FragmentGaps {
  GLAY_GapContainer container;
  /** By ::GLAY_GapAxis, in the order the rules' lists of values are handed out in: from the side the container places
      its items from, a flex container's gaps between items line after line. Gutters that collapsed together are one. */
  const GLAY_Gap * gaps[2];
  size_t count[2];
  /** How many gaps the whole container has in each axis, which ::GLAY_Gap::number counts among: what a repeater that
      fills a list of values (`repeat(auto, ...)`) is measured by. `count`, but in a fragment of a container that breaks: that of a
      multi-column container counts the row gaps up to its own end, for its rows are not known before they are laid out. */
  size_t total[2];
  /** Of ::GLAY_GAPS_LANES, the axis of the gaps within the tracks, which items part; 0 in every other container. */
  GLAY_GapAxis stacking;
} GLAY_FragmentGaps;

/**
 * @brief The gaps of the container `fragment` is of; NULL where it has none to draw in: another kind of box, or a
 *   container whose `column-rule-style` and `row-rule-style` are all `none` or `hidden`. Valid while the fragment is.
 */
GLAY_API const GLAY_FragmentGaps * glay_fragment_gaps(const GLAY_Fragment * fragment);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GAPS_H
