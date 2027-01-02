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
 * What grid.c and grid_lanes.c share: a run's state and its items.
 */

#ifndef GHOTI_IO_GLAY_GRID_INTERNAL_H
#define GHOTI_IO_GLAY_GRID_INTERNAL_H

#include <ghoti.io/layout/macros.h>

#include "grid.h"
#include "subgrid.h"

typedef struct GridItem {
  const GLAY_Box * box;
  int64_t order;
  size_t doc;
  GLAY_Unit margin[4]; /* logical: inline start, inline end, block start, block end */
  GLAY_Unit offset_inline, offset_block, area_inline, area_block;
  GLAY_Baselines baselines;
  GLAY_LayoutResult * result;  /* NULL after glay__grid_let_go(), which keeps the next two of it: */
  GLAY_Unit high;              /* its block size, */
  bool overfull;               /* and glay__row_item_overfull() */
  bool want[2];                /* it lies in a track of the axis that is sized by its items */
  GLAY_FlexAlign self[2];      /* its `justify-self` and `align-self`, `auto` being the container's `*-items` */
  bool stretch[2];             /* that value stretches an automatic size */
  bool fit;                    /* its inline size is found from its own content (fit-content, or a keyword) */
  bool self_flipped[2];        /* its own start side along the axis is the container's end side */
  bool auto_margin[4];         /* which of `margin` are `auto` */
  bool baseline;               /* it takes part in baseline alignment in the block axis, */
  bool baseline_last;          /* with its last baseline, */
  bool flipped;                /* its block-start edge is the container's block-end edge; */
  bool percent_block;          /* its block size reads a percentage of the area; */
  bool percent_inline;         /* its inline size does; */
  bool cyclic_block;           /* its rows are sized from their items and its block size from them; */
  bool cyclic_inline;          /* its columns are, and its inline size; */
  bool ortho;                  /* its inline axis is the container's block axis (CSS Writing Modes 4, 7.3); */
  bool replaced;               /* a replaced element, sized by glay__replaced_size() and not stretched by `normal` */
  bool has_ratio;              /* a non-replaced box with a preferred aspect ratio, which `normal` does not stretch in */
  GLAY_Ratio ratio;            /* the block axis (CSS Grid 2, #grid-item-sizing) */
  bool ratio_border;
  bool table;                  /* a table's wrapper, */
  GLAY_TableIntrinsic grid;    /* what its measure said of its grid, */
  GLAY_Unit captions_need;     /* the width its captions need */
  bool limits_itself;          /* a `min-height` or `max-height` is a keyword or a calc-size(), which only its own layout
                                  knows the size of */
  bool content_column;         /* it `shares` a column's baseline group by its content, not itself, */
  GLAY_Unit column_shim;       /* and what that adds to its own block padding */
  uint8_t content_share;       /* `align-content` baseline alignment with others of its row: 1 first, 2 last */
  GLAY_Unit content_shim;      /* and the padding that adds to it */
  int64_t base_start[2], base_end[2]; /* its baseline's distance to its margin box's start and end edges, */
  int64_t shim[2];             /* and what aligning it adds to what it asks of the rows: at its min-content block size and
                                  at its max-content one, which only an orthogonal item has apart */
  GLAY_GridContribution ask[2]; /* what it asks of the axis's tracks */
  uint8_t shares;              /* `justify-self` baseline alignment with others of its column: 1 in the group flush with
                                  its start, 2 with its end */
  bool shares_last;            /* by its last baseline; */
  bool column_based;           /* an orthogonal one has a baseline of its own along the columns' axis, */
  int64_t column_base;         /* this far from its own block-start edge */
  int64_t shim_inline;         /* and what that adds to its offset */
  GLAY_Unit min_content, max_content; /* its own intrinsic sizes, as the columns were sized with them */
  bool sub[2];                 /* it is a subgrid whose tracks along the axis are this grid's (CSS Grid 2, #subgrids), */
  GLAY_SubgridAsks * asks[2];  /* and what its items ask of them; */
  GLAY_Subgrid * told;         /* what it was last told of them */
  GLAY_Intrinsic own;          /* an orthogonal item's intrinsic sizes along its own inline axis, once measured */
  bool own_known;
  size_t own_round;            /* the pass they were measured in */
  /* Grid lanes (grid_lanes.c). */
  bool lane_auto;              /* it has no definite place in the grid axis */
  uint32_t lane_span;          /* how many lanes an `auto` one takes */
  bool lane_placed;            /* it has a place in the stacking axis: */
  int64_t lane_at, lane_size;  /* where its margin box starts there, and its outer size, not below zero */
  int64_t lane_taken;          /* what it takes of its lanes from `lane_at` on: that and the gap, or nothing where those are less */
  int64_t lane_free;           /* the gap after it, which self-alignment in the stacking axis has */
  int64_t lane_shim[4];        /* what baseline alignment along column lanes adds to the four sizes it asks of them */
  uint8_t lane_measure;        /* in row lanes, measured again for its rows: 1 asked, 2 answered */
  bool lane_fill;              /* and whether it is stretched over that */
  bool lane_again;             /* a subgrid to be laid out again, its tracks' baselines being known now */
  GLAY_Unit lane_box[2];       /* its border box's inline and block sizes, in the container's flow */
  GLAY_Unit lane_synth;        /* the baseline its border box gives where it has none, from its block start */
  bool capped;                 /* it has a `max-height` */
  bool grows;                  /* its block size is its content's, so a break in it may make it longer */
} GridItem;

/* Where a run is: grid sizing's steps (CSS Grid 2, 12.1), each a pass over the items, then their layout. */
typedef enum {
  GRID_COLUMNS = 0, /* measuring items for the columns */
  GRID_ROWS,        /* laying them out at their widths for the rows */
  GRID_RECHECK,     /* measuring again with the rows known */
  GRID_ROWS_AGAIN,  /* the rows again, where a column moved */
  GRID_LANES_WIDTH, /* the content widths of row lanes: the items placed in the rows one after the other */
  GRID_LAYOUT
} GridPhase;

struct GLAY_Grid {
  GridItem * items;
  size_t count;
  GLAY_ConstraintSpace * laid; /* the space of each item's own layout: GLAY_GridInput::breaks */
  GLAY_GridArea * areas;
  GLAY_GridExtent extent;
  GLAY_Unit * start[2]; /* each track's start in the content box, */
  GLAY_Unit * size[2];  /* and its size (0 where it collapses) */
  GLAY_Unit * edge[2];  /* each line's place as an area's start edge and then as its end edge: the two sides of its gutter */
  GLAY_GridAxis axis[2]; /* the explicit grid */
  GLAY_GridTrack * tracks[2];
  GLAY_GridSizing * sizing[2]; /* each track's sizing function */
  const GMARK_CSS_Value * gap_value[2];
  GLAY_Unit gap[2];
  double zoom;
  GLAY_FlexAlign content_align[2]; /* `justify-content` and `align-content` */
  int left[2];                     /* GLAY_AlignAxis::left of each axis */
  bool percent[2];      /* a percentage of the axis's size could not be resolved */
  GLAY_GridContribution * contributions;
  GLAY_Unit total[2];   /* the tracks and the gaps */
  GLAY_Unit block_extent; /* what the rows give an automatic block size */
  GLAY_Unit content[2]; /* a measure's answer: min-content and max-content */
  uint8_t phase;
  bool columns_shared;  /* the columns' baseline groups are known, and the items whose content they move laid out again */
  bool shimming;        /* the rows' pass is laying out again the items whose content baseline alignment moves */
  bool turns;           /* a non-replaced item is orthogonal, or a subgrid in the rows, and these are not another grid's: a
                           measure runs the whole algorithm, */
  uint8_t which;        /* under a min-content constraint, then (1) a max-content one */
  bool changed;         /* a column contribution moved once the rows were known */
  size_t next;          /* the item being asked for */
  size_t round;         /* how many passes are over */
  bool asked;
  bool asking_own;      /* the question is an orthogonal item's own intrinsic sizes */
  /* A subgrid's own side (CSS Grid 2, #subgrids; subgrid.h). */
  GLAY_Subgrid * parent; /* what the parent grid told of its tracks */
  bool sub[2];           /* the axis is subgridded: its tracks are the parent's */
  bool says_subgrid;     /* a track list is `subgrid`, whether or not there is a parent grid */
  int64_t origin[2], room[2]; /* the content box's start in the root's, and its size, where the tracks are sized */
  int64_t lead[2], tail[2];   /* margin, border, padding and gutter at its two edges */
  char * strings[2];          /* the names of the parent's areas */
  GLAY_SubgridAsks * answer;  /* what its items ask, */
  bool collected;             /* which was all a layout was asked for */
  /* The side of a grid that has subgrids. */
  bool mixed;                 /* an item is one */
  GLAY_SubgridNames * names[2];
  GLAY_SubgridTracks * made[2][2]; /* by axis, and whether they are sized */
  const char * refused, * step;
  GLAY_ConstraintSpace space;
  /* Grid lanes (CSS Grid 3; grid_lanes.c): one axis has tracks (the grid axis, `1 - stack`), and the items stack in the
     other, which has one track of the content box's size, standing for it. */
  bool lanes;
  int stack;
  bool dense;
  bool fill_reverse;     /* `grid-lanes-direction: ... fill-reverse`: the items stack from the end of the stacking axis */
  bool track_reverse;    /* `... track-reverse`: an `auto` item takes the last of the lanes it could, not the first */
  uint32_t cursor;       /* the auto-placement cursor, a line of the grid axis */
  int64_t * running;     /* by track of the grid axis: where the next item's margin box starts; */
  int64_t * reach;       /* and the same without the gap after the last, INT64_MIN with no item */
  int64_t lane_gap;      /* the gap in the stacking axis */
  int lane_which;        /* GRID_LANES_WIDTH: 0 while the min-content width is found, 1 the max-content */
  int64_t tolerance;     /* `fit-tolerance`, INT64_MAX where it is infinite */
  int64_t lane_extent;   /* the stacking range */
  GLAY_Unit lane_from, lane_to; /* what the gaps of the grid axis cover in the stacking axis, in the content box */
  bool refilling;        /* the items stretched over the gap after them are being laid out again */
  bool rows_first;       /* a measure of row lanes: the rows are sized, so that the width can be found in them */
  /* An automatic repetition of tracks with no definite size (#intrinsic-auto-repeat) is counted in two more runs: the grid
     axis is sized with the list repeated `probe_repeats` times and every item `auto`, and then again with what that gave. */
  uint32_t probe_repeats, probe_entries, restart_repeats;
  GLAY_Unit * hypothetical;
  uint64_t lane_work;    /* what dense packing has done */
  int64_t * lane_most;   /* in column lanes with subgrids: by column, how far its baseline groups are from its two edges */
};

/** As grid.c's own: a length-percentage of the container against `basis`, `*resolved` false where it needs one and there
    is none. */
GLAY_Result glay__grid_length(const GLAY_GridInput * in, const GMARK_CSS_Value * v, const GLAY_Unit * basis, double zoom,
    GLAY_Unit * out, bool * resolved, GLAY_Error * error);

/* ---- grid lanes (grid_lanes.c) ---- */

/** Whether the computed `display` makes a grid lanes container. */
bool glay__grid_lanes_display(const GMARK_CSS_Value * display);
/** How many asks the items of item `i`, a subgrid, gave for axis `x`, and the `k`th of them in this grid's lines. */
size_t glay__grid_sub_asks(const GLAY_Grid * g, size_t i, int x);
GLAY_SubgridAsk glay__grid_sub_ask(const GLAY_Grid * g, size_t i, int x, size_t k);

/** Place what is definite in the grid axis, give every item its span there and the implicit grid its tracks. */
GLAY_Result glay__grid_lanes_place(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridLines lines[2],
    const GLAY_GridItemLines * items, uint64_t max_tracks, uint64_t max_cells, GLAY_Error * error);
/** How far the baseline that the item `it` is aligned by along the columns' axis is from the inline-start edge of its
    border box, `size` wide; `f` is its fragment, or NULL before it is laid out, when an orthogonal one has none yet. */
/* The baseline-sharing group of an item along rows: 0 flush with the start of its first row, 1 with the end of its last. */
int glay__grid_baseline_group(const GridItem * it);

int64_t glay__grid_column_distance(const GLAY_GridInput * in, GridItem * it, const GLAY_Fragment * f, int64_t size);
/** Where item `i`'s columns begin, and how wide they are. */
void glay__grid_column_area(const GLAY_Grid * g, const GLAY_GridInput * in, size_t i, GLAY_Unit * from, GLAY_Unit * extent);
/** Collapse the empty tracks of a `repeat(auto-fit, ...)` (CSS Grid 3, #repeat-auto-fit). */
GLAY_Result glay__grid_lanes_collapse(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridAxis * axis, GLAY_Error * error);
/** Size the grid axis: a definite item asks of its own tracks, an `auto` one of every place it could take
    (CSS Grid 3, #track-sizing). */
GLAY_Result glay__grid_lanes_size(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, int x,
    const GLAY_GridSpace * space, GLAY_Error * error);
/** Before the first item is placed: the running positions, the stacking axis's gap and the tolerance. */
GLAY_Result glay__grid_lanes_begin(GLAY_Grid * g, GLAY_ModeStep * step, const GLAY_GridInput * in, GLAY_Error * error);
/** Give item `i` its lanes. */
void glay__grid_lanes_choose(GLAY_Grid * g, size_t i);
/** Item `i`, of the outer size `outer` in the stacking axis: its place there, the running positions moved on. */
GLAY_Result glay__grid_lanes_put(GLAY_Grid * g, size_t i, int64_t outer, GLAY_Error * error);
/** The baseline distances that the items of the grid's subgrids set for the groups of axis `x`'s tracks (grid.c). */
void glay__grid_seed_groups(const GLAY_Grid * g, int x, bool placed, int64_t * most);
/** Every item placed: in column lanes, where the baseline groups of the columns are, for the subgrids in them; `*again` is
    set where one was laid out not knowing that, and is marked to be laid out once more. */
GLAY_Result glay__grid_lanes_baselines(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridInput * in, bool * again,
    GLAY_Error * error);
/** Every item placed: the gap after each, and whether there is one to lay out again, stretched over it. */
bool glay__grid_lanes_gaps(GLAY_Grid * g);
/** The record of its gaps (gaps.h), in the border box its content box starts at `origin` of: `live[t]` says how many
    tracks of the grid axis before `t` hold their place, of which there are `tracks`, `gutters` between them over
    `extent`. */
GLAY_Result glay__grid_lanes_gaps_record(const GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_Unit origin[2],
    const uint32_t * live, const GLAY_GapSpan * gutters, size_t tracks, GLAY_GapSpan extent,
    const GLAY_GridPart * part, size_t before, size_t all, uint64_t limit,
    GLAY_FragmentGaps ** out, GLAY_Error * error);
/** Every item laid out and placed: the stacking range aligned in the container, and the items' offsets. */
GLAY_Result glay__grid_lanes_finish(GLAY_Grid * g, const GLAY_Allocator * a, const GLAY_GridInput * in,
    GLAY_Error * error);

#endif // GHOTI_IO_GLAY_GRID_INTERNAL_H
