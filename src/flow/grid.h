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
 * CSS Grid Layout 2: grid definition (7), placement (8) and layout with track sizing (12) (design.md section 14). Four
 * parts:
 *
 * * grid_tracks.c turns the computed track lists, `grid-template-areas` and the `grid-auto-*` lists of one axis into a
 *   GLAY_GridAxis: the explicit tracks and their sizing functions, the line names, the areas' line names.
 * * grid_place.c resolves line-based placement and runs the auto-placement algorithm over data only (no styles).
 * * grid_size.c sizes the tracks of one axis from the contributions of the items in them, over data only.
 * * grid.c is the container's algorithm: it places the items, asks them for their contributions, and lays each item out
 *   in its area.
 *
 * Tracks and lines are in the container's logical axes: axis 0 is the columns (inline), axis 1 the rows (block).
 * A line number is relative to the first explicit line, 0.
 */

#ifndef GHOTI_IO_GLAY_GRID_H
#define GHOTI_IO_GLAY_GRID_H

#include <ghoti.io/layout/macros.h>

#include "align.h"
#include "flex.h"
#include "gaps.h"
#include "subgrid.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The furthest a line may lie outside the explicit grid: the implicit grid is clamped here (CSS Grid 2, #overlarge-grids;
    Chromium's limit). The track and cell limits still apply to what is left. */
#define GLAY_GRID_LINE_LIMIT ((int64_t)10000000)

/* ---- line names ---- */

/** One name on one line. The bytes are not NUL-terminated and belong to whoever added them. */
typedef struct GLAY_GridName {
  const char * name;
  uint32_t length;
  int32_t line;
  bool implicit; ///< The edge of an area of `grid-template-areas` gave it.
} GLAY_GridName;

/** The named lines of one axis: after glay__grid_names_sort(), by name and then line, each pair once. */
typedef struct GLAY_GridNames {
  GLAY_GridName * at;
  size_t count, capacity;
} GLAY_GridNames;

/** Add `name` on `line`; ::GLAY_ERR_LIMIT past `limit` entries. */
GLAY_Result glay__grid_names_add(const GLAY_Allocator * a, GLAY_GridNames * names, const char * name, size_t length,
    int32_t line, uint64_t limit, GLAY_Error * error);
void glay__grid_names_sort(GLAY_GridNames * names);
void glay__grid_names_free(const GLAY_Allocator * a, GLAY_GridNames * names);

/** The lines of one axis's explicit grid: `explicit_tracks` tracks, lines 0 to `explicit_tracks`, some named. */
typedef struct GLAY_GridLines {
  uint32_t explicit_tracks;
  bool fixed; ///< A subgridded axis has no implicit tracks: areas are clamped to these (CSS Grid 2, #subgrid-implicit).
  GLAY_GridNames names;
} GLAY_GridLines;

/* ---- placement ---- */

typedef enum {
  GLAY_GRID_LINE_AUTO = 0, ///< `auto`.
  GLAY_GRID_LINE_NUMBER,   ///< `<integer> <custom-ident>?`: `n` (not 0), and `name` (NULL: none).
  GLAY_GRID_LINE_SPAN,     ///< `span`: `n` at least 1, and `name` (NULL: none).
  GLAY_GRID_LINE_IDENT     ///< `<custom-ident>` alone.
} GLAY_GridLineKind;

typedef struct GLAY_GridLine {
  uint8_t kind;
  int64_t n;
  const char * name;
  uint32_t length;
} GLAY_GridLine;

/** An item's four placement properties: `start[axis]` and `end[axis]`, axis 0 the columns. */
typedef struct GLAY_GridItemLines {
  GLAY_GridLine start[2], end[2];
} GLAY_GridItemLines;

/** A grid area in tracks of the implicit grid, per axis: [start, end). */
typedef struct GLAY_GridArea {
  int32_t start[2], end[2];
} GLAY_GridArea;

/** The implicit grid: its tracks per axis, and how many of them lie before the explicit grid. */
typedef struct GLAY_GridExtent {
  uint32_t tracks[2], before[2];
  bool clamped; ///< An item's area reached past ::GLAY_GRID_LINE_LIMIT and was cut there.
} GLAY_GridExtent;

/**
 * Place `count` items, given in order-modified document order (CSS Grid 2, 8.3 to 8.5), into `areas` and `*extent`.
 * `column_flow` is `grid-auto-flow: column`, `dense` its `dense`. ::GLAY_ERR_LIMIT when an axis needs more than
 * `max_tracks` tracks, or the grid more than `max_cells` cells, or placing needs more work than a multiple of
 * `max_cells`.
 */
GLAY_Result glay__grid_place(const GLAY_Allocator * a, const GLAY_GridLines lines[2], const GLAY_GridItemLines * items,
    size_t count, bool column_flow, bool dense, uint64_t max_tracks, uint64_t max_cells, GLAY_GridArea * areas,
    GLAY_GridExtent * extent, GLAY_Error * error);

/** The lines of the grid that an absolutely positioned box's placement in one axis names (CSS Grid 2, #abspos-items):
    `at[0]` its start and `at[1]` its end, each only where `has` says so; the others are `auto`, a padding edge. The grid's
    lines go from `first` to `last`; one outside them does not exist, and is `auto`. */
void glay__grid_abspos_lines(const GLAY_GridLines * lines, GLAY_GridLine start, GLAY_GridLine end, int64_t first,
    int64_t last, bool has[2], int64_t at[2]);

/* ---- tracks ---- */

typedef enum {
  GLAY_BREADTH_LENGTH = 0,  ///< A `<length-percentage>` (`value`).
  GLAY_BREADTH_AUTO,
  GLAY_BREADTH_MIN_CONTENT,
  GLAY_BREADTH_MAX_CONTENT,
  GLAY_BREADTH_FLEX         ///< `<flex>`: `value` is the dimension.
} GLAY_BreadthKind;

/** A track sizing function (CSS Grid 2, 7.2): minimum and maximum, or `fit-content(max)`. */
typedef struct GLAY_GridSizing {
  uint8_t min_kind, max_kind;
  bool fit_content;
  const GMARK_CSS_Value * min, * max;
} GLAY_GridSizing;

/** One axis of the explicit grid. */
typedef struct GLAY_GridAxis {
  GLAY_GridLines lines;
  GLAY_GridSizing * sizing;      ///< Every sizing function the axis reads,
  size_t sizing_count, sizing_capacity;
  uint32_t * track;              ///< `template_tracks` indices into `sizing`: the tracks of the track list, repeat() expanded.
  uint32_t template_tracks;
  uint32_t * automatic;          ///< The `grid-auto-*` list, indices into `sizing`.
  uint32_t automatic_count;
  uint32_t fit_from, fit_to;     ///< The tracks of a `repeat(auto-fit, ...)`, which collapse when empty.
  char * strings;                ///< The area line names' bytes.
  GLAY_SubgridName * areas;      ///< The areas of `grid-template-areas` along the axis, their names the computed value's.
  size_t area_count;
  bool auto_repeat;              ///< The track list holds `repeat(auto-fill, ...)` or `repeat(auto-fit, ...)`,
  uint32_t repeats;              ///< and this is how often that is repeated.
  uint32_t repeat_from;          ///< Its first track.
  uint32_t intrinsic_repeat;     ///< Not 0: the automatic repetition lists so many tracks, one at least of no definite size,
                                 ///< and was counted as one repetition for want of them (CSS Grid 3, #intrinsic-auto-repeat).
  bool subgrid;                  ///< The track list is `subgrid` (its line names are glay__grid_line_names()'s to read).
} GLAY_GridAxis;

/** What counting an auto repetition reads of the container in one axis (CSS Grid 2, 7.2.3.2): its content box's definite
    size, or else maximum, or else minimum; and the gap. */
typedef struct GLAY_GridRoom {
  bool has_size, has_max, has_min;
  GLAY_Unit size, max, min, gap;
  uint32_t repeats; ///< Not 0: the repetitions are not counted, there are so many (GLAY_GridInput::first).
  const GLAY_Unit * hypothetical; ///< The hypothetical size of each track an automatic repetition lists, or NULL.
} GLAY_GridRoom;

/** A named area, its tracks [start, end) per axis. */
typedef struct GLAY_GridNamedArea {
  const char * name;
  uint32_t length;
  uint32_t start[2], end[2];
} GLAY_GridNamedArea;

/** Read the two axes: `template_value[axis]` and `auto_value[axis]` the computed `grid-template-*` and `grid-auto-*`,
    `areas_value` the computed `grid-template-areas`, any of them NULL for its initial value. */
GLAY_Result glay__grid_axes_read(const GLAY_Allocator * a, const GMARK_CSS_Value * const template_value[2],
    const GMARK_CSS_Value * const auto_value[2], const GMARK_CSS_Value * areas_value, const GLAY_GridRoom room[2],
    double zoom, uint64_t max_tracks, uint64_t max_cells, GLAY_GridAxis axis[2], GLAY_Error * error);
void glay__grid_axis_free(const GLAY_Allocator * a, GLAY_GridAxis * axis);

/** The line names and tracks of the computed track list `value`, in order, the repetitions of a `repeat()` one after the
    other and those of an automatic one as many as make `listed` tracks: `emit` gets each name, and NULL for each track.
    It returns false to stop, which is ::GLAY_ERR_OOM. */
GLAY_Result glay__grid_template_walk(const GLAY_Allocator * a, const GMARK_CSS_Value * value, uint32_t listed,
    bool (*emit)(void * user, const char * name, size_t length), void * user, GLAY_Error * error);

/** The line names a `subgrid <line-name-list>` gives the first `lines` lines (CSS Grid 2, #subgrid-listing): `emit` gets
    each name, and NULL after the last of each line that the list has. `*listed` is how many lines the list names, an
    automatic repetition counted for none. */
GLAY_Result glay__grid_line_names(const GLAY_Allocator * a, const GMARK_CSS_Value * value, uint32_t lines,
    bool (*emit)(void * user, const char * name, size_t length), void * user, uint32_t * listed, GLAY_Error * error);

/** The sizing function of track `index` of the explicit grid (negative, or past it, for an implicit one). */
const GLAY_GridSizing * glay__grid_sizing(const GLAY_GridAxis * axis, int64_t index);

/* ---- track sizing (grid_size.c) ---- */

/** A track of one axis as the sizing algorithm reads it (CSS Grid 2, 12.3): a percentage that cannot resolve is already
    `auto`. Lengths are raw layout units. `base` is the result. */
typedef struct GLAY_GridTrack {
  uint8_t min_kind, max_kind; ///< GLAY_BreadthKind.
  bool fit_content;           ///< `max` is the argument; `max_kind` is max-content.
  bool collapsed;             ///< An empty `auto-fit` track: no size, and no gutter.
  int64_t min, max;           ///< Where the kind is a length (or `fit_content`).
  double factor;              ///< The flex factor, where `max_kind` is flex.
  int64_t base, limit;
} GLAY_GridTrack;

/** What one item, or (for a subgrid) one of its items, asks of the tracks `start` to `start + span` of an axis: its outer
    sizes. Where `automatic`, `minimum` is its content size suggestion, which the automatic minimum (6.6) takes only where
    the tracks spanned say so, and `floor` is what it is otherwise. A subgrid's own `edge` asks only for the least size of a
    track, as every browser has it: nothing of one whose minimum is not intrinsic. */
typedef struct GLAY_GridContribution {
  uint32_t start, span;
  int64_t minimum, min_content, max_content, floor;
  bool automatic;
  bool edge;
} GLAY_GridContribution;

typedef enum {
  GLAY_GRID_SIZE_AVAILABLE = 0, ///< Into a definite available space.
  GLAY_GRID_SIZE_MIN_CONTENT,   ///< Under a min-content constraint.
  GLAY_GRID_SIZE_MAX_CONTENT    ///< Under a max-content constraint, and in a size found from the content.
} GLAY_GridConstraint;

/** The container's content box in the axis, raw units. */
typedef struct GLAY_GridSpace {
  GLAY_GridConstraint constraint;
  int64_t available;  ///< With ::GLAY_GRID_SIZE_AVAILABLE.
  int64_t min, max;   ///< Its min and max sizes, read where the space is indefinite.
  bool has_max;
  int64_t gap;
  bool no_stretch; ///< The content-distribution property is neither `normal` nor `stretch`: `auto` tracks keep their size (12.8).
} GLAY_GridSpace;

/** CSS Grid 2, 12.3 to 12.7: set every track's `base`. ::GLAY_ERR_LIMIT when the items' spans, each distinct area counted
    once, sum past `work_limit`. */
GLAY_Result glay__grid_size_tracks(const GLAY_Allocator * a, GLAY_GridTrack * tracks, uint32_t count,
    const GLAY_GridContribution * items, size_t item_count, const GLAY_GridSpace * space, uint64_t work_limit,
    GLAY_Error * error);

/** The tracks and gutters' total. */
int64_t glay__grid_tracks_total(const GLAY_GridTrack * tracks, uint32_t count, int64_t gap);

/* ---- the container ---- */

/** What the container's box gives the algorithm, all in its content box. */
typedef struct GLAY_GridInput {
  const GLAY_FlowProps * props;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_Unit content_inline;        ///< The content inline size (zero while it is being found, `inline_indefinite`).
  bool inline_indefinite;
  const GLAY_Size * content_block; ///< The content block size where it is definite or imposed, or indefinite.
  const GLAY_Size * containing_inline; ///< While measuring: what a percentage of the grid's inline size is of.
  GLAY_Unit pb_inline; ///< The inline border and padding, which a `box-sizing: border-box` width includes.
  GLAY_Unit min_block;
  bool has_max;
  GLAY_Unit max_block;
  GLAY_BlockCalc calc; ///< What its automatic block size goes through besides (`sv` NULL: nothing).
  bool no_items; ///< Size the tracks as if there were no item (size containment).
  /** For a subgrid: the box's border, padding and scrollbar gutters, and its margins (`auto` as zero), by its own inline
      start and end and block start and end. */
  GLAY_Unit edge[4], margin[4];
  bool block_floor; ///< `content_block` comes through a preferred aspect ratio and the content is its minimum.
  const GLAY_Scrollport * scrollport;
  const struct GLAY_Grid * first;       ///< In a later fragment of the container: the grid it was, whose repetitions it has; or NULL.
  bool breaks;                          ///< Keep the space each item is laid out in: glay__grid_item_space().
  const struct GLAY_WrapItems * wrapped; ///< The items' exclusions and what they wrap around; or NULL.
  void (*absorb)(void * user, const GLAY_Dependencies * deps);
  void * user;
  bool * clamped;
} GLAY_GridInput;

typedef struct GLAY_Grid GLAY_Grid;

/** Run the algorithm on from where `*state` (NULL at first) is: `*waiting` when an item was asked for, else it is done. */
GLAY_Result glay__grid_run(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, bool * waiting,
    GLAY_Error * error);
/** The feature the run refused, and with `*step` the step that builds it, or NULL: a refused grid places no item. */
const char * glay__grid_refused(const GLAY_Grid * state, const char ** step);
size_t glay__grid_count(const GLAY_Grid * state);
void glay__grid_item(const GLAY_Grid * state, size_t index, GLAY_FlexPlaced * out);
/** Item `index`'s grid area in the content box, its containing block. */
void glay__grid_item_area(const GLAY_Grid * state, size_t index, GLAY_LogicalRect * area);
/** The containing block of the absolutely positioned `box` (CSS Grid 2, #abspos-items): `*cb`, the grid container's padding
    box, is narrowed to the lines its placement properties name. `content` is the content box's origin in the same
    coordinates, and `rows`, not NULL, where the rows are from it in a grid that breaks. False when a line is no value of the property's. */
bool glay__grid_abspos_area(const GLAY_Grid * state, const GLAY_FlowProps * props, const GLAY_Box * box,
    GLAY_LogicalOffset content, const GLAY_GapSpan * rows, GLAY_LogicalRect * cb, bool * clamped);
/** Whether that depends on where the rows are. */
bool glay__grid_abspos_rows(const GLAY_Grid * state, const GLAY_FlowProps * props, const GLAY_Box * box);
/** The used tracks, for the container's fragment (`a` is its builder's allocator); `*out` NULL where the grid is refused. */
GLAY_Result glay__grid_used_tracks(const GLAY_Allocator * a, const GLAY_Grid * state, struct GLAY_FragmentTracks ** out,
    GLAY_Error * error);
/** Whether the box is a subgrid, or would be one in a grid (its result then depends on GLAY_ConstraintSpace::subgrid). */
bool glay__grid_reads_subgrid(const GLAY_Grid * state);
/** What a subgrid's items ask of the parent's tracks, where the run was asked for that; NULL otherwise. Borrowed. */
GLAY_SubgridAsks * glay__grid_asks(const GLAY_Grid * state);
/** Whether an item's lines were past the furthest a grid reaches, and its area was clamped. */
bool glay__grid_clamped(const GLAY_Grid * state);
/** Where the last track of axis `x` ends in the content box. */
GLAY_Unit glay__grid_end(const GLAY_Grid * state, int x);
/** The item the container's first (or `last`) baseline is taken from (CSS Grid 2, 10.6), and with `*item_last` whether it
    is that item's last baseline; `(size_t)-1` when there is no item. */
size_t glay__grid_baseline_item(const GLAY_Grid * state, bool last, bool * item_last);
/** As that, of the rows `from` to `to` alone, both counted in. */
size_t glay__grid_rows_baseline_item(const GLAY_Grid * state, size_t from, size_t to, bool last, bool * item_last);
/** Whether the rows are a parent grid's, whose places are known. */
bool glay__grid_rows_shared(const GLAY_Grid * state);
/** How far below the start of the root's gutter line before it the row starts, and how far above that after it it ends. */
void glay__grid_row_lines(const GLAY_Grid * state, size_t row, int64_t * above, int64_t * below);
/** Whether the item is a subgrid of the rows, which it breaks with this grid. */
bool glay__grid_item_shares(const GLAY_Grid * state, size_t index);

/** Let go of every item's layout that laying it out again, in the space kept for it, gives back: what stays of it is its
    offsets, margins, baselines, block size and whether it is overfull. glay__grid_item() then has no `result` for it. */
void glay__grid_let_go(GLAY_Grid * state);
bool glay__grid_item_held(const GLAY_Grid * state, size_t index);
/** Take `result`, a layout of an item that was let go (a reference of its own); false where it is not the same size. */
bool glay__grid_item_take(GLAY_Grid * state, size_t index, GLAY_LayoutResult * result);
/** The item's block size as it was laid, and glay__row_item_overfull() of that layout. */
GLAY_Unit glay__grid_item_high(const GLAY_Grid * state, size_t index);
bool glay__grid_item_overfull(const GLAY_Grid * state, size_t index);
/** Whether the box's rows are a parent grid's, if it is in one. */
bool glay__grid_subgrid_rows(const GLAY_FlowProps * props, const GLAY_Box * box);
/** For a break in the grid (grid_break.c): how many rows it has (none where it is refused). */
size_t glay__grid_rows(const GLAY_Grid * state);
/** Where a row lies in the content box, and whether its content could make it longer: a sizing function of it reads that, or it is
    flexible and the container's block size is not `definite`. */
bool glay__grid_row(const GLAY_Grid * state, size_t row, bool definite, GLAY_Unit * start, GLAY_Unit * end);
/** The first of the rows item `index` lies in, and how many they are. */
size_t glay__grid_item_rows(const GLAY_Grid * state, size_t index, size_t * count);
/** The space item `index` was laid out in; its environment, scrollport and exclusions are those of that time. GLAY_GridInput::breaks. */
const GLAY_ConstraintSpace * glay__grid_item_space(const GLAY_Grid * state, size_t index);
/** How a grid lanes container is turned (`grid-lanes-direction`, and CSS Grid 3, #grid-lanes-orientation). */
typedef struct GLAY_LanesDirection {
  int stack;          ///< The axis the items stack in: 1 (block) where the lanes are columns, 0 (inline) where they are rows.
  bool fill_reverse;  ///< They stack from the end of it.
  bool track_reverse; ///< An item with no definite place takes the last lane it could.
} GLAY_LanesDirection;

/** The direction of the grid lanes container whose computed style is `style`. `row` and `column` name the lanes; with
    `normal` they are rows where there is a list of rows and none of columns. */
GLAY_LanesDirection glay__grid_lanes_direction(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style);
/** An item as the container's baselines are taken: its number, its alignment baseline from the container's block start
    (synthesized from its border box where it has none), and whether that is its own. */
typedef struct GLAY_LaneBaseline {
  size_t item;
  int64_t at;
  bool own;
} GLAY_LaneBaseline;
/** The `k`th of the `n` items that are there. */
typedef GLAY_LaneBaseline GLAY_LaneBaselineAt(const void * data, size_t k, bool last);
/** The item the container's first (or `last`) baseline is taken from where the lanes are columns (#grid-lanes-baseline-
    alignment), of those `get` gives: all of them, or a fragment's. `(size_t)-1` with no item. */
size_t glay__grid_lanes_baseline_item(const GLAY_Grid * g, bool last, size_t n, GLAY_LaneBaselineAt * get,
    const void * data);

/** Which of the container's axes reversed grid lanes fill from their end: there its scroll origin is at the end. */
void glay__grid_reversed(const GLAY_Grid * state, bool * inline_axis, bool * block_axis);

/** The gap between items of a lane. */
GLAY_Unit glay__grid_lanes_gap(const GLAY_Grid * state);
/** What glay__grid_lanes_axis() will say of the box's container. */
int glay__grid_lanes_box(const GLAY_Box * box, const GLAY_FlowProps * props);
/** 0: not grid lanes; 1: its lanes are columns, which each break by themselves (CSS Grid 3, #stacking-axis-pagination); 2: rows. */
int glay__grid_lanes_axis(const GLAY_Grid * state);
/** The first lane item `index` of a grid lanes container is in, how many it takes, and whether a break in it may make it longer. */
size_t glay__grid_lanes_lane(const GLAY_Grid * state, size_t index, size_t * span, bool * grows);
/** As glay__grid_item(), of an item whose layout is `result`: a part of it. */
void glay__grid_item_as(const GLAY_Grid * state, const GLAY_FlowProps * props, const GMARK_CSS_Flow * flow, size_t index,
    GLAY_LayoutResult * result, GLAY_FlexPlaced * out);
/** The block size of the rows and their gaps. */
GLAY_Unit glay__grid_block_extent(const GLAY_Grid * state);
/** The rows of a grid that are in a fragment of it: `count` from `first` on, and where each is in the content box there. */
typedef struct GLAY_GridPart {
  size_t first, count;
  const GLAY_GapSpan * rows;
  /* Of grid lanes, besides: what of its items is here, and what the gaps of the grid axis cover in the stacking one, in the
     content box. */
  const struct GLAY_LanePiece * pieces;
  size_t piece_count;
  GLAY_GapSpan range;
} GLAY_GridPart;
/** What of an item of grid lanes is in a fragment: its border box's start and size there, and whether it begins and ends. */
typedef struct GLAY_LanePiece {
  size_t item;
  GLAY_Unit top, size;
  bool begins, ends;
} GLAY_LanePiece;
/** What the gaps of the grid axis of column lanes cover in the whole of the content box. */
GLAY_GapSpan glay__grid_lanes_range(const GLAY_Grid * state);
/** The gaps of a container the run is done with, or those between the rows of `part` where that is given (gaps.h), in the border box its content box starts at (`inline_start`,
    `block_start`) of; `*out` is NULL where it has no tracks or was refused. ::GLAY_ERR_LIMIT where the items span more than
    `limit` tracks in all. */
GLAY_Result glay__grid_gaps(const GLAY_Grid * state, const GLAY_Allocator * a, GLAY_Unit inline_start, GLAY_Unit block_start,
    const GLAY_GridPart * part, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error);
/** The container's min-content and max-content inline sizes: the columns and gutters sized under each constraint (CSS
    Grid 2, 5.2). Zero where the grid is refused, which its layout reports. Run on as glay__grid_run(): `*waiting` when
    an item was asked for. */
GLAY_Result glay__grid_measure(GLAY_Grid ** state, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Unit * min_content,
    GLAY_Unit * max_content, bool * waiting, GLAY_Error * error);
void glay__grid_free(const GLAY_Allocator * a, GLAY_Grid * state);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_GRID_H
