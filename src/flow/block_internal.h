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
 * The block formatting context as its files share it (design.md §12). block.c lays a block container out and sizes it;
 * block_place.c asks for its children, places them and lays its inline formatting context out; block_float.c has its
 * floats and clearance; block_measure.c finds its
 * min-content and max-content sizes; viewport.c is the initial containing block.
 */

#ifndef GHOTI_IO_GLAY_BLOCK_INTERNAL_H
#define GHOTI_IO_GLAY_BLOCK_INTERNAL_H

#include "break_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>

#include "../core/box_table.h"
#include "../core/fragment_internal.h"
#include "flex.h"
#include "grid.h"
#include "float_internal.h"
#include "../math/row_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"
#include "wrap.h"
#include "wrap_flow.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** What a box had placed when its clamp point was found (BlockLocal::snap): finish() lays the box out from it. */
typedef struct ClampSnap {
  GLAY_Unit pos;
  GLAY_MarginStrut strut, leading_strut;
  bool leading, placed;
  GLAY_Baselines baselines;
  GLAY_BaselineSource baseline_source;
  bool has_inflow;
  GLAY_Unit inflow_inline_end, inflow_block_end;
  size_t trail_empty, last_inflow;
  GLAY_Unit trail_reach, trail_margin;
} ClampSnap;

/** A line-clamp container's search for its automatic clamp point (CSS Overflow 4, `max-lines: auto`; clamp_decide()).
    Phase 0 is its first pass: its line-based clamp point, or with none a count of its opportunities. Then it is laid out
    with the clamp point at opportunity `next`, `lo` being the last known to fit and `hi` the first known not to (or the
    count, which does not), by halves, or one by one where its content has a negative margin; then once more at `lo`. */
typedef struct ClampSearch {
  int phase;     /* 0: the first pass; 1: searching; 2: the last pass */
  bool linear;
  uint32_t lo, hi, next;
} ClampSearch;

/** A child as it was asked for: where its border box starts in the block formatting context (glay__block_child_floats()). */
typedef struct BlockAsk {
  GLAY_Unit base;          /* where the margins of `strut` begin */
  GLAY_MarginStrut strut;  /* the margins before the child, its own block-start margin among them */
  bool has_clear;          /* it starts no higher than `clear_to`: its own clearance (`own_clear`) or that of a box it starts */
  bool own_clear;
  GLAY_Unit clear_to;
  bool settled;            /* it was told that it starts at `top` */
  bool cleared;            /* it has clearance: its margins do not join those before it */
  GLAY_Unit top;           /* where it starts, once its answer is read */
  GLAY_Unit at;            /* that as a block offset in this box */
  bool resettled;          /* it settled where it starts a second time, without the margin of a root it holds */
} BlockAsk;

/** What a box knows of the floats round it and in it (block_float.c). */
/**
 * The place of a formatting context root among floats (CSS 2 §9.5), sought from `y` down. Inline offsets are from the
 * content box's inline start, in this box's flow.
 */
typedef struct BlockBeside {
  bool on;              /* the child is one, and its place is being sought */
  bool pushed;          /* it does not go where its margins put it */
  bool narrow;          /* a float reaches into the content box beside it */
  bool closed;          /* no box fits there, not one of no width either */
  bool fills;           /* it broke, and is as high as the fragmentainer lets it be */
  GLAY_Unit y, high;    /* the start tried, in the context, and the block size it is known to have there */
  GLAY_Unit from, to;   /* the room between the floats and the content box's edges */
  GLAY_Unit lo, hi;     /* that without the content box's edges */
  GLAY_Unit offset;     /* where its border box starts */
  uint64_t rounds;      /* layouts of it asked for */
  bool found;           /* the child whose answer is being read was placed so, at `offset` where the place is `narrow` */
} BlockBeside;

typedef struct BlockFloats {
  GLAY_ExclusionSpace * space; /* every float so far; a reference */
  GLAY_ContextFrame frame;     /* the box in its block formatting context */
  GLAY_FloatState state;       /* its space's, and the margins that begin at its `margin_base` */
  GLAY_MarginStrut given;
  bool settled;                /* the box's block start is known, and is `top`; else margins to come may move it */
  bool told;                   /* its space said so */
  GLAY_Unit top;
  bool stopped;                /* the box settled its start and goes no further: its parent asks again, with it settled */
  GLAY_MarginStrut stopped_strut; /* the margins of its content that joined its own until then */
  /* While the start is not settled: the start its floats were placed for, or that there was more than one. */
  bool has_estimate, estimates_differ;
  GLAY_Unit estimate;
  unsigned adjoining;          /* the sides (GLAY_EXCLUSION_SIDE_*) with a float that starts where the box does, and moves with its margins */
  bool reads;                  /* the answer depends on the space exactly */
  bool has_band;               /* else on no float being in this band of block offsets in the box */
  GLAY_Unit band_from, band_to;
  bool end_held;               /* the last child has clearance and collapsed through: its margins do not join the box's own end */
  /* `margin-trim` at the end discards the margins after the last content, which is known when all is placed. `tail`: the first
     box after the last content so far, with `tail_floats` floats before it. `trim_from`: where the box, laid out again,
     takes no more margins. */
  const GLAY_Box * tail;
  size_t tail_floats;
  const GLAY_Box * trim_from;
  bool trimming, trim_again;
  BlockAsk ask;
  BlockBeside beside;
  const GLAY_Limits * limits;
  size_t steps;                /* nodes of the space looked at for roots, not yet counted (glay__block_beside_count()) */
  GLAY_ExclusionFit sought;    /* the last search for a place: none is between its `top` and `sought_to` for a root at least as
                                  large, in no more room, however many floats have come since */
  GLAY_Unit sought_to;
  bool has_sought;
  bool again;                  /* the child is to be laid out again, with its start settled */
  /* A paragraph's floats, each laid out (its result held) before the paragraph is; `at` is the one being asked for. */
  GLAY_InlineFloat * text;
  GLAY_LayoutResult ** held;
  size_t count, at;
  size_t first;                /* how many are in fragments before this one */
  size_t asking;               /* the one, counted from 1, that is asked for again where the lines put it (GLAY_InlineFloat::wanted) */
  bool text_again;             /* the box is laid out again for that, and `text` and `held` are kept */
  size_t rounds;
} BlockFloats;

/** What the box's lines, and those of the boxes in its block formatting context, are held in besides the floats (shape_inside.c). */
typedef struct BlockWrap {
  GLAY_WrapContext * now;      /* what its space says; a reference */
  GLAY_WrapShape * shape;      /* its own `shape-inside`; NULL for none, or none yet */
  GLAY_LogicalOffset inset;    /* where its content box starts in the shape's coordinates */
  GLAY_Unit height;            /* and that box's block size: below it nothing is excluded */
  GLAY_WrapContext * own;      /* both, with the box where it was last asked for: at `at` */
  GLAY_LogicalOffset at;
  GLAY_WrapContext * view, * view_of; /* that of the second, which it holds, for content that is moved */
  bool ends;                   /* the height is automatic, and content makes the box no higher than `end` */
  GLAY_Unit end;
  /* The shape depends on a height that is automatic: the box is laid out without it (`waits`), and then again (`again`) with its
     content box `hold` high (`held`). */
  bool waits, again, held;
  GLAY_Unit hold;
  GLAY_Result lost;            /* what kept `own` or `child` from being made */
  bool keeps;                  /* the box is an exclusion that keeps its block size, `keep` (glay__wrap_hold()) */
  GLAY_Unit keep;
  /* The child with a formatting context of its own that was asked for last: what it was told, a reference; and one that was elsewhere than it
     was thought to be, or of another size, so many times: where it was the last time. */
  GLAY_WrapContext * child;
  const GLAY_Box * moved;
  GLAY_LogicalRect there;
  uint32_t moves;
  GLAY_LogicalRect kept; /* one of the places before, glay__round_kept() */
  const GLAY_Box * once; /* one that was in the same place twice: no place settles, and it is moved once */
} BlockWrap;

/** The line grid the box is in (line_grid.c). Nothing here is set unless a box of the document moves to one. */
typedef struct BlockLineGrid {
  bool own;           /* it makes the grid itself, which starts at its content box, */
  GLAY_LineGrid now;  /* and has the offset zero here; else what its space says */
  bool reads;         /* the answer depends on what the space says */
  bool meets;         /* a line or a box in it is where a line of a grid from outside of that is */
  GLAY_Unit end;          /* the space put at the end of the box, by its own `box-snap` */
  GLAY_SnapReport found;  /* what of it was moved, */
  GLAY_SnapReport plain;  /* and that of its content alone, whatever size the box is */
  GLAY_Unit shifted;      /* how far its content goes when it is aligned: zero once it did */
  GLAY_LineTold content;  /* where its content is aligned to (`top`) and the space at the end of that, found by the laying before */
  const GLAY_Box * once;  /* a child that was moved to the same place twice, so that none settles: it is moved once */
  GLAY_Unit kept_to, kept_end; /* one of the places it was moved to, glay__round_kept(); and the space at its end */
  bool kept_free;         /* nothing reaches as far down as that, and `kept_to` is in the lines of the grid */
  const GLAY_Box * child; /* the child moved last, so many times, */
  uint32_t moves;
  GLAY_Unit child_from;   /* from here, */
  GLAY_Unit child_end;    /* with so much at its end */
  const GLAY_Box * kept;  /* the child that stays where it is, as it has no room lower */
  const GLAY_Box * trial; /* a child in a fragmentainer that is looked for a place without it, as one that no place settles is not where it was looked for */
  const GLAY_Box * tried; /* and one that was */
} BlockLineGrid;

/** The exclusions the box is the containing block of (CSS Exclusions 1; wrap_flow.h): kept from one laying of the box to the next. */
/** How the items of a flex or grid container are told where the line grid is. */
enum {
  GLAY_ITEMS_TOGETHER, /* all at once, each with the adjustment that its own growing asks for, */
  GLAY_ITEMS_PLAIN,    /* where the others move them: all at once, as they are, */
  GLAY_ITEMS_ALONE     /* and where that does not settle: one after another, the lowest first, each with its adjustment */
};

typedef struct BlockExclusions {
  GLAY_WrapSet found;          /* those of this laying, which knows of none */
  GLAY_WrapSet set;            /* those of the one before, which this one keeps where they were */
  bool bare;                   /* this one is without what is outside the box: "laid out without a wrapping context" */
  bool looked;                 /* one was, and found none */
  bool again;                  /* the box is laid out again: `bare`, with a `set`, or neither */
  bool items_again;            /* or with its items told what their new places say, */
  bool lines_again;            /* of a line grid */
  /* The exclusions laid out again round one another: the next, whether it was asked for, and whether all are. */
  size_t next;
  bool asked, done;
  GLAY_WrapTold told;          /* what each item of a flex or grid container was told, */
  GLAY_WrapTold telling;       /* and what the next laying is to tell them, */
  uint32_t rounds;             /* so many times; */
  GLAY_WrapTold kept;          /* what they were told in one of those, glay__round_kept(); */
  bool lined;                  /* whether a line grid moved one, */
  uint8_t told_by;             /* and how that is answered: GLAY_ITEMS_TOGETHER and what follows it; */
  bool once;                   /* and no more than once from here, as they were told the same twice */
} BlockExclusions;

/** What a block box's break token holds of its own (compared by its bytes, so of one integer size). Of its height, its
    min-height and its max-height, content boxes in raw units: how much is laid out, and the size that is a part of. */
typedef struct BlockBreakData {
  int32_t repeated; /* glay__break_repeated(); a table's token begins with it too */
  int32_t done[3], of[3];
  uint32_t past_first; /* BlockLocal::past_first */
  uint32_t clamp;      /* a line-clamp container's: GLAY_BREAK_CLAMPING with what is still to be counted, or GLAY_BREAK_CLAMPED */
  uint32_t clamp_lines, clamp_skip;
  int32_t laid;        /* how much of its content box is laid out: how far down its `shape-inside` the next fragment starts */
  int32_t hold;        /* the block size that shape was made for where it is the content's (BlockWrap::hold) */
  uint32_t bars;       /* GLAY_BREAK_BARS, and which scrollbars a scroll container shows */
  uint32_t marker;     /* its outside marker is still to be placed */
  int32_t flow;        /* once its content has ended: how much that took in all fragments, for a calc-size() of it */
  int32_t above;       /* how much of its padding box is in those before */
  int32_t passed;      /* and by how much of them positioned boxes in it are further down: less, where a part is higher than its
                          fragmentainer has room, and more once it has ended, by all that is below it */
  int32_t tall;        /* once it has ended: how high its padding box is in all */
  int32_t wide;        /* the initial containing block's, in pages: its inline size, which is the first page's */
  uint32_t fragments;  /* how many there are so far */
  uint32_t inline_oofs; /* glay__inline_boxes_contain(), which the first of them finds for all */
  uint32_t run;        /* BlockBreak::run */
  uint32_t through;    /* content that no break divides is sliced through the fragmentainer's end, where no cloned edge is repeated */
  uint32_t overhangs;  /* a box of lines': how many atomic inlines in them go on past them, which the token's record holds */
  int32_t narrowed;    /* the inline size a flex or grid container in it had beside floats, which it keeps where it goes on; */
  uint32_t narrowed_at; /* and one more than which of the token's children is of it; 0: none */
  int32_t narrowed_start; /* and the margin at its start, which a box kept narrow or beside floats had */
} BlockBreakData;

/** An atomic inline that runs past the end of a page further than its line does: it is on each page it reaches, as a slice is. */
typedef struct BlockOverhang {
  const GLAY_Fragment * fragment;
  GLAY_Unit at;       /* its inline offset in the box */
  GLAY_Unit consumed; /* and how much of it, from its block start, the pages before have shown */
} BlockOverhang;

/** Those of one box of lines, which its break token counts a reference to. */
typedef struct BlockOverhangs {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t count, capacity;
  BlockOverhang * items;
} BlockOverhangs;

/** What a multi-column container's holds more where its flow goes on, whose token is its first child if it has `begun`. */
typedef struct MulticolBreakData {
  BlockBreakData box;
  uint32_t begun;   /* else that is still to begin */
  uint32_t spanned; /* it goes on after a box that spans the columns (a box that is still to be laid out is another child) */
  uint32_t follows; /* a box that spans them is anywhere before it */
  uint32_t lines;   /* how many are left of `max-lines`, after which the rest is discarded; UINT32_MAX: it forces no break */
  int64_t used;     /* how much of a row of a set height was in the fragmentainers before, in raw units; 0: none, or the next begins */
  int64_t high;     /* how high such a row is: that may be the container's height, of which less is left */
  uint64_t row_gaps; /* how many row gaps there were, one that the break fell in among them */
} MulticolBreakData;

enum { GLAY_BREAK_CLAMPING = 1, GLAY_BREAK_CLAMPED = 2 };
enum { GLAY_BREAK_BARS = 1, GLAY_BREAK_BAR_INLINE = 2, GLAY_BREAK_BAR_BLOCK = 4 };

/** And what one that holds lines does. */
typedef struct LinesBreakData {
  BlockBreakData box;
  GLAY_LinesData lines;
} LinesBreakData;

/** The last line before a break between two children is trimmed (`text-box-trim`), which is known once the break is: the box is laid
    out again with this, the point after the child before the break, and breaks there as it did, for want of as much room. */
typedef struct BlockParted {
  GLAY_BreakPoint * point;
  const GLAY_Box * next;        /* the child after the break */
  bool has_shortage;
  GLAY_Unit shortage;
  bool uncut;                   /* or, with no point: it clips, and ended here with something in it to go on, which is not divided (BlockBreak::uncut) */
} BlockParted;

/** What a block box knows of the fragmentainer it is in (fragment_break.c; design.md section 16). */
typedef struct BlockBreak {
  bool on;                      /* it is in one: nothing else here is read where it is not */
  const GLAY_BreakToken * from; /* where it goes on; the step's. NULL: it begins */
  size_t at;                    /* the next of that token's children to go on with */
  uint32_t run;                 /* twice the lines so far of the paragraph that blocks in inline boxes divide, and 1 more where such a block is last */
  BlockBreakData was;           /* the token's */
  GLAY_LinesData lines_were;    /* and its lines, where it is a box that holds some */
  GLAY_LineBreaks lines;        /* what they did in this fragment */
  GLAY_Unit whole[3];           /* the height, min-height and max-height whole, of which the box's own then hold the rest */
  GLAY_Unit origin;             /* where in the fragmentainer the block offset 0 of its formatting context lies */
  GLAY_Unit end;                /* where in that context the fragmentainer ends */
  bool trims;                   /* it goes on after an unforced break: margins are truncated until something is placed */
  uint8_t start;                /* the space's `fragmentainer_start` */
  bool reads_start;             /* and whether what precedes the box decided a margin in it */
  bool placed;                  /* a child of its own flow is placed in this fragment, so that a break may follow it */
  const GLAY_Box * before;      /* the in-flow child before the current one, in whatever fragment */
  bool end_taken;               /* what is forced after it was broken before the floats at its end */
  const GLAY_Box * last;        /* the last child in this fragment that may hold a last line (glay__inline_no_line_of()) */
  const GLAY_Box * looked;      /* the child whose forced breaks were read */
  bool stopped;                 /* its flow goes on in the next fragmentainer, from `next` */
  bool push;                    /* the box does not begin here */
  bool pages;                   /* the fragmentainer is a page: a scroll container breaks, and what may not is sliced */
  bool region;                  /* ... or a region */
  bool paged;                   /* it is a page, or lies in one: there a box that cuts its content off breaks, in columns too */
  bool sliced;                  /* a monolithic child ends in a later page than this one */
  bool slice_last;              /* nothing is placed after the last slice */
  bool partable;                /* the parent lays it out again where it stops with GLAY_BREAK_CAUSE_SLICE_END */
  bool parting;                 /* it does: a slice ended here, and it goes on below, in a fragment of its own */
  GLAY_BreakToken * parted_from; /* the token the child in hand is laid out again from, in this fragmentainer */
  GLAY_Unit after;              /* where the slices that began in earlier pages end: the box's own flow goes on under them */
  GLAY_Unit part_high;          /* How high the padding box of this part is, where `solve.cb` is the whole. */
  bool exact;                   /* its answer depends on the fragmentainer exactly; else on `needed` being left */
  GLAY_Unit needed;
  GLAY_Unit content;            /* how far its content reaches with the last margin, from its content edge */
  GLAY_BreakToken * next;
  GLAY_BreakToken ** beside;    /* the tokens of flows parallel to its own, in tree order */
  const GLAY_Box * narrowed_box; /* the flex or grid child that last was narrower for floats, */
  GLAY_Unit narrowed;            /* and its inline size */
  GLAY_Unit narrowed_start;      /* and the margin at its start; also of another box that was beside floats */
  BlockOverhangs * over;        /* what of its lines the next page has, beside what goes on */
  size_t beside_count, beside_cap;
  const GLAY_Box * waits;       /* the first of the floats put off since the last of those tokens, one token for all of them; NULL: none */
  GLAY_BreakWish waits_wish;    /* what forced the break they are after, if one was */
  uint32_t waiting[2];          /* how many they are, at the start and at the end side */
  const GLAY_Box * walked;      /* of a token for more than one that the box goes on from: the one that `left` counts from */
  uint32_t left[2];             /* how many of them have no place yet */
  GLAY_BreakToken * token;      /* the box's */
  /* Which break is best (CSS Fragmentation 3, 4.4). `index`: the current child's, counted from the fragment's first. */
  size_t index;
  bool avoid;                   /* a break before the current child is avoided */
  uint8_t inside;               /* the box's own `break-inside: avoid` is of this kind of context */
  bool passed;                  /* a break point was passed: the best, and the last of those as good, is `inner` in the child
                                   `best_index`, or where that is NULL before it */
  GLAY_BreakAppeal best_appeal;
  size_t best_index;
  GLAY_BreakPoint * inner;
  bool after_lines;             /* (of a box that holds lines: after so many of them) */
  bool back;                    /* and is better than a break the box took after it: which one is best is known */
  GLAY_BreakAppeal cap;         /* no later point is better than this: a break before all of them was taken */
  GLAY_BreakAppeal took;        /* the worst break taken */
  GLAY_BreakPoint * best;       /* what the box answers */
  bool has_shortage;
  GLAY_Unit shortage, tallest;  /* the outputs of those names */
  bool cut_anywhere, avoided, few_widows, trims_breaks; /* and those */
  GLAY_Unit starts[2];          /* its block-start border and padding, also where it goes on and has none */
  bool again;                   /* laid out again, as `parted` says */
  BlockParted parted;
  bool owes_marker;             /* the outside marker is for a later fragment, which has the first line */
  bool scouts;                  /* this pass, in no fragmentainer, is to find which of its `auto` scrollbars show */
  bool ends_later;              /* its end edges are in a later fragment, and none here */
  /* Of a flex container (flex_break.c): what its token holds after a BlockBreakData, borrowed; whether a forced break stopped it, and which; and
     the record its tokens share. */
  const void * mode_data;
  size_t mode_size;
  bool mode_forced;
  GLAY_BreakWish mode_wish;
  void * mode_record;
  void (*mode_record_ref)(void * record);
  void (*mode_record_unref)(void * record);
  GLAY_BreakWish start_wish;    /* what forced the break before the box, where its parent could not know of it */
  GLAY_BreakWish end_wish;      /* the same of its end; and while it lays its children out, that of the last one placed */
  GLAY_ClonedEdges cloned;      /* the edges it repeats in every fragment */
  GLAY_Fragmentainer within;    /* the fragmentainer as its content has it, between those */
  GLAY_Unit stop;               /* `end` as it is for the box itself */
  bool clips;                   /* it clips its overflow in the block axis and has a size of its own there */
  bool uncut;                   /* and ends in this fragmentainer: what is in it has no end to it */
  /* The float being laid out: where its margin edge was taken to be, in the context, whether it was asked for again because it
     came out elsewhere, and the better break it is to end at. */
  GLAY_Unit float_edge;
  bool float_moved;
  GLAY_BreakPoint * float_stop;
  bool floats_open;             /* the box holds its floats, and one of them goes on */
  unsigned marks;               /* what of the floats in its lines is told those after it: the sides on which one goes on, */
  bool bars;                    /* and that one was put off */
  GLAY_Unit place;              /* where in the fragmentainer it starts, once it has its size */
  /* The positioned boxes it contains (positioned_break.c) that go on in a later fragment or begin in one, as this one found them; the first of
     those its token had waiting that is not here either; and the better break the one being laid out is to end at. */
  const struct Placed * given;  /* what the space says of them (GLAY_ConstraintSpace::placed), */
  bool asked_placed;            /* which was looked up */
  bool anchored;                /* some box of the tree is placed by an anchor */
  bool back_named;              /* one that goes back to an earlier fragment is, or has in it, a box with an anchor name */
  bool inline_oofs;             /* BlockBreakData::inline_oofs */
  void * later;
  size_t later_count, later_cap, later_from;
  GLAY_BreakPoint * positioned_stop;
  size_t oofs_known;            /* so many of the box's out-of-flow boxes were looked up in what is known of them already */
  bool icb;                     /* the box is the initial containing block of a document in pages (icb_page.c); `was.tall` and `was.wide` are its size */
  bool blank;                   /* and this page is left blank */
  struct GLAY_GridRows * grid_rows; /* of a grid that contains them (glay__grid_rows_note()), a reference */
  GLAY_Unit floats_over;        /* how far down the box the whole floats reach that end past the fragmentainer's end */
} BlockBreak;

/** Steps of a block box (glay_step_state()) that block_float.c asks in. */
enum { BLOCK_FLOAT_MEASURED = 10, BLOCK_FLOAT_LAID_OUT = 11, BLOCK_EXCLUSION_LAID_OUT = 12 };
/** And that math_stack_parts.c does: an out-of-flow box that a part of a stack contains. */
enum { BLOCK_MATH_CONTAINED = 13 };
/** And that multicol.c does. */
enum { GLAY_MULTICOL_ASKED = 30 };

/** The layout of a multi-column container's columns in progress. */
typedef struct GLAY_Multicol GLAY_Multicol;

/** The pass that breaks a flex container (flex_break.c). */
typedef struct GLAY_FlexBreak GLAY_FlexBreak;

typedef struct BlockLocal {
  const GLAY_Allocator * allocator; /* what the local was made with, for glay__block_release() */
  /* A fieldset (HTML, 15.3.13): its rendered legend, NULL for none; whether the legend is the
     child being laid out or measured; the border width its style gives its block-start side, which `border.block_start`
     holds until the legend is placed; how much more room the legend takes there (the spill); the min-height of an
     automatic block size, which the box takes and its anonymous content box does not, and what it grew the box by. */
  const GLAY_Box * legend;
  bool fieldset, on_legend, legend_done;
  GLAY_Unit fs_border, fs_spill, fs_min, fs_growth;
  GLAY_Unit fs_taken; /* what the legend's spill took from a definite content block size */
  GLAY_Unit fs_legend_offset; /* the legend fragment's block offset, which align-content leaves where it is */
  GLAY_Flex * flex;                 /* a flex container's content (flex.c) */
  GLAY_FlexBreak * flex_break;      /* and in a fragmentainer what of it is there (flex_break.c) */
  const GLAY_Box * column_flow;     /* a multi-column container's: the box its columns are fragments of (multicol.c), */
  uint64_t columns_used;            /* the used `column-count`, once the columns are placed; 0: it is no such container */
  MulticolBreakData multicol_goes_on; /* and what its token holds */
  GLAY_Multicol * multicol;         /* and how far it has got with them */
  GLAY_PlacedBoxes * columns_placed; /* What the columns are told of positioned boxes in them, once a later row found where one in an earlier */
  bool columns_again;               /* begins, for which the box is laid out again */
  bool columns_measured;
  GLAY_Grid * grid;                 /* a grid container's content (grid.c) */
  bool flex_item;                   /* a flex container's child */
  /* A table cell, whose block size its table imposes as a flex container does an item's: laid out first as tall as its
     content (GLAY_FLEX_BLOCK_CONTENT), then as tall as its rows. `align` is its `vertical-align` where `align-content`
     leaves that to it. */
  bool cell;
  GLAY_CharacterSides character_sides; /* of a cell, measured (inline_character.c) */
  bool cell_baseline;               /* its content goes where its baseline meets the row's, the space's `baseline_shim.start` */
  GLAY_Unit cell_first;             /* and that baseline, once it is there */
  GLAY_Size cell_length;            /* its `height`, a length: what a replaced child's percentages are of, in both passes */
  GLAY_Size cell_scroller;          /* what those of a child that scrolls are of in the first pass: 0, or indefinite like others' */
  GLAY_Unit ortho_room;             /* the room an orthogonal flex item's inline size fits into, once one was found */
  bool ortho_room_scanned;
  GLAY_FragmentBuilder * builder;
  GLAY_ConstraintSpace child_space; /* alive until the child's answer comes back */
  const GLAY_Box * child;
  uint64_t split_pass;             /* keys glay__relative_chain() up the inline boxes its children were split out of */
  const GLAY_BlockModeData * data; /* the mode's */
  const GLAY_Box * box;
  /* The containing block its children's and its lines' relative insets resolve their block-axis percentages against:
     this box's content box, and for an anonymous block box, which percentages pass over, its containing block's. */
  GLAY_Size inset_block;
  bool child_sized;        /* the child has been measured: `child_sizes` are its min-content and max-content sizes */
  GLAY_Intrinsic child_sizes;
  GLAY_Unit child_automatic; /* and a table's preferred size where its width is `auto` */
  GLAY_Unit child_captions;  /* and how wide its captions need it */
  GLAY_TableEdges child_edges; /* and its borders in the collapsed model */
  GLAY_TableEdges grid_edges;  /* of a wrapper measured: its grid's */
  GLAY_Intrinsic acc;      /* measuring: the largest min-content and max-content contributions so far */
  bool flex_sum;           /* measuring a flex container whose main axis is its inline axis: contributions are summed (9.9) */
  bool flex_wrap;          /* and it wraps: its min-content is its largest min-content contribution */
  bool flex_trial;         /* and it is a column that wraps: its max-content is the sum of its lines' cross sizes, found by running the algorithm (9.9.2) */
  bool flex_measure;       /* measuring a flex container: its items' contributions are adjusted by their flexibility (9.9.1) */
  GLAY_FlexInput flex_in;  /* what the adjustment reads of the container */
  GLAY_Size flex_indef;    /* an indefinite size, for the percentages of the items */
  size_t flex_items;       /* the items summed so far */
  GLAY_Unit flex_gap;      /* the gap between them */
  uint64_t flex_min_lines; /* a balancing row with a `flex-line-count` above 1: that count, and */
  int64_t * flex_sizes;    /* the max-content contributions of its items, which its max-content size balances into lines */
  bool reads_environment;  /* an orthogonal child's available space fell back on the initial containing block, here or
                              in a descendant whose space this box passed its environment to */
  bool child_orthogonal;   /* the child's inline axis is this box's block axis (CSS Writing Modes 4, 7.3) */
  GLAY_Margin child_ms, child_me; /* an orthogonal child's inline margins, or a table's, solved once its extent is known */
  GLAY_AlignPosition child_justify; /* and its justify-self (its automatic size there is its block size, content-sized) */
  GLAY_AlignSafety child_justify_safety;
  GLAY_Unit child_inline_offset;
  GLAY_Unit child_margin_start; /* the child's block-start and block-end margins, in this box's flow */
  GLAY_Unit child_margin_end;
  GLAY_Unit child_margin_cut; /* what a break before the child truncated of the first */
  GLAY_Unit child_used_start, child_used_end; /* the used values its inline margins answer there, `auto` ones solved */
  size_t last_inflow; /* the fragment child that is the last in-flow element box placed; SIZE_MAX for none */
  bool past_first;    /* an in-flow child was placed, so a line would not be the box's first formatted one (CSS Pseudo 4) */
  GMARK_CSS_Flow flow;    /* the box's own (used) flow */
  bool orthogonal;        /* its inline axis is its containing block's block axis */
  GLAY_Unit inline_size;  /* border box */
  GLAY_Unit content_inline;
  GLAY_Edges padding, border;
  GLAY_Size content_block; /* the content-box block size when definite */
  GLAY_Size child_percent_block;   /* what a child's block-axis percentages resolve against */
  GLAY_Size child_available_block; /* the block size this box's content box offers a child (the fill quirks read it) */
  bool fill;                       /* a fill quirk applies to this box (Quirks Mode Standard §3.6, §3.7) */
  GLAY_Unit fill_size;             /* its filled border-box block size */
  bool reads_available;            /* the space's available block size decided something (a basis, the fill) */
  bool reads_joined;               /* the sides of the space's `stretch_joined` decided something */
  uint8_t joined;                  /* its block-level children's `stretch_joined` */
  bool height_auto;        /* `height` behaves as auto (§10.5: auto, or a percentage of an indefinite size; an intrinsic keyword) */
  bool min_block_content;  /* `min-height` is an intrinsic keyword: the content's block size */
  bool max_block_content;  /* `max-height` is an intrinsic keyword: the content's block size */
  /* A calc-size() whose basis is the content's block size (CSS Sizing 4, 7): of the height, the min-height and the
     max-height (`calc` NULL: none), its percentages of `calc_basis` (of zero unless `has_calc_basis`), its `size` a
     border box when `calc_bb`. */
  GLAY_SizeValue content_calc[3];
  bool has_calc_basis;
  GLAY_Unit calc_basis;
  bool calc_bb;
  bool height_zero;        /* `height` is a length that is zero */
  bool ratio_basis;        /* the box has a preferred aspect ratio, which gives its inline size the content block size */
  GLAY_Unit ratio_size;    /* `ratio_size`: its automatic block size, as a content keyword reads it */
  bool ratio_block;        /* the block size is ratio-dependent (CSS Sizing 4, 5.2), `content_block` its definite size */
  bool ratio_floor;        /* its automatic minimum is its content's block size, capped by its max (CSS Sizing 4, 5.3) */
  GLAY_Unit min_block, max_block;
  GLAY_Size fixed_max; /* the max, floored by the min, as an orthogonal child's fallback reads them: lengths alone */
  bool has_max;
  bool independent;
  bool top_adjoins;    /* the block-start margin can collapse with the content's */
  bool leading;        /* nothing that stops the collapsing has been placed, and the top adjoins */
  bool placed;         /* a child that does not collapse through has been placed */
  GLAY_MarginStrut strut;   /* the margins adjoining the next child */
  bool trim_start, trim_end; /* margin-trim */
  /* The first of the in-flow children after the last that does not collapse through (SIZE_MAX: none); the in-flow
     content's block-end reach before it (zero, the box's block start, when there was none: inside its padding box, which
     a scrollable overflow holds anyway), and the largest block-end margin of those children. */
  size_t trail_empty;
  GLAY_Unit trail_reach, trail_margin;
  GLAY_MarginStrut leading_strut;
  GLAY_Unit pos;       /* the content block offset after the last placed child's border box */
  GLAY_Baselines baselines; /* the first and last baselines found so far, as block offsets in this box */
  GLAY_BaselineSource baseline_source; /* what generated their sets (fragment_internal.h) */
  /* An inline formatting context's atomic inlines (CSS 2 §9.2.2), in paragraph order, each laid out (its result held)
     or measured before the paragraph is; `atom` is the one being asked for. */
  GLAY_InlineAtom * atoms;
  GLAY_LayoutResult ** held;
  size_t atom_count, atom;
  /* A paragraph with percentages or stretches in an inter-character annotation (glay__inline_reads_columns()): its atomic
     inlines are first laid out with them cyclic, the columns' heights found, and those that read a column laid out
     again with them resolved (`columns_found`). */
  GLAY_InlineColumns columns;
  bool reads_columns, columns_found, columns_laying; /* (a measure's: past the contributions) */
  bool ifc; /* the box lays out an inline formatting context */
  /* A math box whose children an arrange function places (math_internal.h): they are its `atoms`, and `kids` what the
     function reads and says of each. What the box tells its parent, of its content box, is `math_content`, a token's too. */
  bool math;
  struct GLAY_MathKid * kids;
  struct GLAY_MathStackParts * math_parts; /* a stack's */
  struct GLAY_MathLines * math_lines; /* a formula's that may be broken into lines */
  GLAY_MathBox math_box;                   /* the math content box, and where it starts in the border box */
  GLAY_LogicalOffset math_origin;
  GLAY_MathMetrics math_content;
  BlockFloats floats;
  BlockBreak brk;
  /* While a block container is measured: the widths of the floats on each line-relative side since the last box that holds
     none beside it, and whether there is any float to sum (block_measure.c). */
  GLAY_Unit float_sum[2];
  bool sums_floats;
  bool text_floats; /* the box's paragraph is past its atomic inlines, at its floats: `float_sizes`, of which there are `float_count` */
  struct GLAY_FloatSize * float_sizes;
  GLAY_ExclusionSpace * lead; /* the floats just before the text asked to be measured, as the text reads them (block_measure.c, lead_make()) */
  size_t float_count, float_cap;
  GLAY_Unit float_least; /* the largest of their min-content contributions */
  /* A row, and what puts scripts under or over a base, lays its stretchy operators out after what they stretch to (glay__math_next()): which part of that it is at, what
     they are stretched to, and the refusals there were before a part that is laid out again. */
  uint8_t math_shape; /* a GLAY_MathShape: how its children are placed */
  uint8_t math_round;
  GLAY_MathStretch math_stretch;
  size_t math_refusals;
  bool math_broken; /* a formula on several lines, or on one that is indented */
  bool math_drawn; /* an operator whose content is a glyph drawn in its fragment and no text (glay__math_operator_draw()) */
  /* A list item's outside ::marker (CSS Lists 3, 3.5): laid out before its content, held, and placed beside the
     principal box once the first line box's baseline is known. */
  const GLAY_Box * marker;
  GLAY_LayoutResult * marker_res;
  /* Overflow (CSS Overflow 3): the used values, the scrollbars shown (`scroll`, or `auto` once its content was found
     to overflow its scrollport, which lays the box out again), and the gutters they and `scrollbar-gutter` take between
     the border and the padding. `content_inline` and `content_block` are the scrollport's content box, inside them. */
  GLAY_OverflowUsed ov;
  bool inline_bar, block_bar;
  bool bars_known; /* they are found: in fragmentainers, by a pass in none */
  GLAY_Edges gutter;
  GLAY_Unit margin_basis; /* what percentages in the box's own padding are of, and in its margins */
  GLAY_Unit gutter_block; /* the block-axis gutters together: in the content box's block size, not the scrollport's */
  GLAY_Unit bar_block;    /* what of `gutter_block` a definite block size has room for: that size less `content_block` */
  /* The in-flow content's margin boxes' inline-end and block-end edges, in the box's coordinates: a scroll container's
     scrollable overflow reaches its end padding past them (CSS Overflow 3, 2.2). */
  bool has_inflow;
  GLAY_Unit inflow_inline_end, inflow_block_end;
  GLAY_Unit child_margin_inline_end; /* the child's inline-end margin as specified (auto as zero), in this box's flow */
  /* The nearest scroll container above this box's children (CSS Writing Modes 4, 7.3.1), in this box's flow, as their
     spaces carry it: this box's own scrollport when it is a scroll container, else the one its space gave. */
  GLAY_Scrollport scrollport;
  bool reads_scrollport;    /* an orthogonal flow's fallback read the scrollport the space gave, here or below */
  /* Containment (CSS Containment 2, 3): size containment in each axis sizes the box as if it had no content but one of
     its `contain-intrinsic-*` size (CSS Sizing 4, 5.2), in the box's content box; layout containment gives it no
     baseline. Its paint containment is in `ov`, and its independence in `independent`. */
  bool contain_inline, contain_block, contain_layout, contain_paint;
  GLAY_Unit cis_inline, cis_block;
  bool has_item_reach;
  GLAY_Unit item_reach[2]; /* where the margin areas of a grid's items end, whose `inflow_*` is its tracks' end (glay__block_inflow_rect()) */
  bool empty_inline, empty_block; /* and has no contain-intrinsic size there: a grid container's is that of its tracks */
  /* Measuring: whether an `auto` scrollbar that scrolls the block axis shows at the box's max-content and min-content
     sizes, whose gutters (`bar_gutter`, in the inline axis) they then hold (measure_scrollbar()); `trial` is how far that
     has got (0 not started, 1 laid out at the max-content size, 2 at the min-content size, 3 done). */
  uint8_t trial;
  bool bar_at_max, bar_at_min;
  GLAY_Unit bar_gutter;
  bool clamped;
  /* CSS Text 4, `text-group-align`: the group alignment the box's line boxes and in-flow children have, its own
     (`group_own`) or its space's, none in a box that begins a formatting context of its own; and the least room left on
     those line boxes. A box with its own is laid out once to find that room, and again (`group_again`) with it. */
  GLAY_TextGroup group;
  bool group_own, group_found, group_again;
  bool has_line_room;
  GLAY_Unit line_room;
  /* Line clamping (CSS Overflow 4; design.md §12, "Line clamping"): the clamp counted through the box's content, its
     space's or, as a line-clamp container, its own pass's (`active` false: none counts here), and what it found. Once the
     clamp point is found, what the box had placed is kept (`snap`), and the children after it are laid out, placed and
     suppressed; finish() lays the box out as if they were not there. */
  GLAY_LineClamp clamp;
  bool clamp_root;          /* the box is a line-clamp container */
  uint32_t clamp_passed;    /* the opportunities met before the clamp point */
  bool clamp_negative;      /* a later opportunity can leave it smaller: an in-flow block-level box in it has a negative
                               block-axis margin, or it is cut to a max-height, which drops its last child's margin */
  bool clamp_found;         /* the clamp point is in the box */
  bool clamp_any;           /* an in-flow child has been placed: an opportunity lies before the next */
  size_t clamp_from;        /* the first of the builder's children that follows the clamp point */
  GLAY_Unit clamp_shrink;   /* what a block overflow ellipsis took off the content before the clamp point */
  ClampSnap snap;
  /* Block step sizing (rhythm.c): the child whose outer block size is rounded by margins, laid out first with no floats
     beside it (`probing`) for what goes before it, then again; and a flex or grid container whose content box takes the
     space, laid out again (`step_again`) with its content's block size that (`stepped`). */
  struct {
    const GLAY_Box * child;
    bool on, probing, again;
    GLAY_Unit start, own_start;
  } rhythm;
  bool step_again, stepped;
  GLAY_Unit step_content;
  GLAY_TableStep table_step; /* the same of a table's wrapper, for the grid in it; and with `step_across` for one that lies across */
  bool step_across;
  BlockWrap wrap;
  BlockExclusions excl;
  GLAY_WrapContext * oof_told; /* what a positioned box laid out in this fragment was told to go round (positioned_break.c) */
  BlockLineGrid lines;
  ClampSearch search;       /* a line-clamp container's search for its automatic clamp point, kept from pass to pass */
  bool clamp_again;         /* the search lays the box out again */
  /* What the layouts in the box refused once geometry was known (GLAY_LayoutRefusal): its own and its children's. */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  GLAY_PlacedBoxes * placed_boxes; /* and which positioned boxes they found to begin in an earlier fragment */
  /* `align-content` (CSS Box Alignment 3, 5.1): where the content goes in the content box, and, in a block-axis scroll
     container, how far before its scrollport the scrolling area then reaches (5.3). */
  GLAY_AlignPosition align;
  GLAY_AlignSafety align_safety;
  GLAY_Unit align_reach;
  /* A flex container's axes laid out in reverse, inline then block, and where its items' margin boxes start in each:
     what a reversed scroll container reaches back to (overflow_finish()). */
  bool from_end[2];
  GLAY_Unit items_start[2];
  /* The out-of-flow boxes met in the box and passed up to it, and, once its size is known (`finishing`), the ones it is
     the containing block of being laid out, with what finish() had computed. */
  GLAY_OofList oof;
  GLAY_OofSolve solve;
  bool finishing;
  /* A table wrapper's (table_wrap.c): what its grid read, NULL before it answered; and, for a grid whose height fits the
     wrapper into a room, the block size of the captions and their margins, which a pass of their own finds (`counting`). */
  GLAY_Dependencies * grid_deps;
  GLAY_Unit captions;
  GLAY_Unit caption_least; /* measured: the widest min-content contribution of a caption */
  bool counting, counted;
  /* The grid's inline size where collapsed columns make it less than the wrapper was given, and with it the wrapper's; and
     whether what is above the grid is to be laid out again in it, or was. */
  GLAY_Unit narrow;
  bool narrowing, narrowed;
  GLAY_LayoutOutputs outputs;
  GLAY_LogicalSize size;
} BlockLocal;

/** Whether what is in the box is laid out as if in its containing block: an anonymous block box, but one of a table. */
static inline bool glay__block_passed_over(const GLAY_BlockModeData * data, const BlockLocal * l) {
  return data->anonymous && !data->wrapper && !l->cell;
}

/** Whether the transforms, the containment and the positioned boxes of `box`'s style are this box's: no anonymous box's, but
    a table wrapper's, whose style is its table's. */
static inline bool glay__block_styled(const GLAY_BlockModeData * data, const GLAY_Box * box) {
  return !data->anonymous || (data->wrapper && !glay_box_anonymous(box));
}

/* ---- a table wrapper's children (table_wrap.c) ---- */

/** Whether the current child is the grid of the table whose wrapper this is. */
bool glay__table_wrap_grid(const BlockLocal * l);
/** The grid is `size` wide: the wrapper is too (CSS 2, 17.4), whatever width it was laid out for. */
void glay__table_wrap_narrow(BlockLocal * l, GLAY_Unit size);

/** The first child to lay out, or the one after the current: the captions above the grid, the grid, those below it. */
void glay__table_wrap_next(GLAY_ModeStep * step, BlockLocal * l, bool first);
/** Ask for the grid's layout, or for its sizes. */
void glay__table_wrap_ask(GLAY_ModeStep * step, BlockLocal * l, bool measuring);
/** Take what the grid read into what the wrapper did: `into` is of the wrapper's space. */
GLAY_Result glay__table_wrap_keep(BlockLocal * l, const GLAY_Dependencies * deps, GLAY_Error * error);
void glay__table_wrap_reads(const BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Dependencies * into);

/** The height given an atomic inline of an inter-character annotation, in px: more than any content's. */
#define COLUMN_EXTENT (1 << 22)

/** What a region tells the layout of its named flow (region.c): the fragment being made gets it. */
GLAY_Result glay__region_report(BlockLocal * l, GLAY_Error * error);

/* ---- a multi-column container's columns (multicol.c) ---- */

/* What the box's automatic block size goes through: `l`'s calculations, borrowed. */
GLAY_BlockCalc glay__block_calc(BlockLocal * l);
/** A min or max block size `limit` as a flex or grid container's lines and tracks are held to it: less the block-axis scrollbar
    gutter, as `content_block` is already (CSS Overflow 3, 5.1: "It is otherwise subtracted from space allotted to the content area"). */
GLAY_Unit glay__block_limit(BlockLocal * l, GLAY_Unit limit);
/** How high the box's content may be, where that is known before it is laid out: its content box, or as much as its `max-height` leaves that. */
bool glay__block_height_limit(BlockLocal * l, GLAY_Unit * out);


void glay__multicol_free(const GLAY_Allocator * a, GLAY_Multicol * m);

/** Lay the column flow out, a column at a time, and place the columns: `*asked` where one was asked for, whose answer the next call
    reads (glay_step_state() is GLAY_MULTICOL_ASKED). Where it leaves a BlockLocal::child, a box that spans the columns, that is to be laid out and
    placed as any block container's child is, and the call after that goes on below it. Its last call leaves how high they reach in BlockLocal::pos. */
GLAY_Result glay__multicol_content(GLAY_ModeStep * step, BlockLocal * l, bool * asked, GLAY_Error * error);

/** What break is asked for between the row of columns that is placed and the box under it that spans them. */
GLAY_BreakWish glay__multicol_wish(const BlockLocal * l);

/** The box that spans the columns, l->child, is laid out as `res`: where the rows have a set height and it has no room in what is left of
    one, it goes into the next. Whether it does: BlockLocal::pos is there, and it is asked for again; with no BlockLocal::child that is in the next
    outer fragmentainer. */
bool glay__multicol_spanner_moves(BlockLocal * l, const GLAY_LayoutResult * res);

/** Make the content's min-content and max-content sizes, which the measure found, the columns'. */
GLAY_Result glay__multicol_sizes(BlockLocal * l, GLAY_Error * error);

/* ---- block.c ---- */

static inline GLAY_Result glay__block_fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

const GMARK_CSS_Computed_Style * glay__block_style_of(const GLAY_Box * box);

/** Where the content box starts in the block axis: inside the border, a block-start scrollbar gutter (the vertical
    scrollbar of a box in vertical-rl or sideways-rl, by default, glay__overflow_gutters()) and the padding. */
GLAY_Unit glay__block_content_block_start(BlockLocal * l);

void glay__block_free(const GLAY_Allocator * a, BlockLocal * l);

/* ---- block step sizing (rhythm.c) ---- */

/** Before the child is asked for: whether margins round its outer block size, which its first layout is then to tell. */
GLAY_Result glay__rhythm_ask(BlockLocal * l, GLAY_Error * error);

/** Whether the child is being laid out for that, with no floats beside it. */
bool glay__rhythm_probes(const BlockLocal * l);

/** Add what goes before the child to its own block-start margin. */
void glay__rhythm_start(BlockLocal * l, GLAY_Margin * start);

/** The child is laid out: what goes before it is found, and the child to be asked for again (`rhythm.again`), or the rest is
    added to its block-end margin. */
GLAY_Result glay__rhythm_place(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error);

/** Round an orthogonal box's outer size in its containing block's (`flow`'s) block axis, its own inline axis, by its padding
    or its content box. */
GLAY_Result glay__rhythm_orthogonal(BlockLocal * l, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Error * error);

/** Round the box's outer block size by its padding or its content box, given its used one. `*moved` is how far its content
    goes; `step_again` is set where it is to be laid out again. */
GLAY_Result glay__rhythm_box(BlockLocal * l, const GLAY_Box * box, const GMARK_CSS_Flow * flow, GLAY_Unit * block_size,
    GLAY_Unit * moved, GLAY_Error * error);

/** Keep a refusal, once for each box and feature. */
GLAY_Result glay__block_refusal_keep(const GLAY_Allocator * a, GLAY_LayoutRefusal ** items, size_t * count, size_t * capacity,
    const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error);

GLAY_Result glay__block_refusal_add(const GLAY_Allocator * a, BlockLocal * l, const GLAY_Box * box, const char * feature, const char * step,
    GLAY_Error * error);

/** Keep what a child's layout refused. */
GLAY_Result glay__block_refusals_take(const GLAY_Allocator * a, BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error);

/** Keep what the box has placed: the clamp point was found. */
void glay__block_clamp_snap(BlockLocal * l);

/** The first box from `b` on that this mode lays out in flow: a list item's outside ::marker is not in flow (CSS Lists 3,
    3.5), and is laid out and placed by the list item itself (marker_ask(), glay__block_place_marker()). An inside one is an inline
    box, never a block container's child here. Nor is an absolutely or fixed positioned box (absolute.c). */
const GLAY_Box * glay__block_in_flow(const GLAY_Box * b);

/** What an answer read beyond what this box derived its child's space from: the environment, which the space passes on
    as it is. */
void glay__block_absorb(BlockLocal * l, const GLAY_Dependencies * deps);

/** What layout and a measure both read of the box: its flow, padding and border, and its block axis. A measure (`measuring`)
    has no used inline size yet, and makes no fragment. */
GLAY_Result glay__block_begin(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring,
    GLAY_Error * error);

/** A physical rectangle in px, as a GLAY_MotionFrame keeps one. */
void glay__block_frame_box(const GLAY_PhysicalRect * r, double out[4]);

void glay__block_flex_absorb(void * user, const GLAY_Dependencies * deps);

/* ---- block_place.c ---- */

/** The width an atomic inline of an inter-character annotation that is horizontal fits into: the annotation, its
    containing block, is as wide as its content, so its automatic size is an orthogonal flow's fallback (CSS Writing
    Modes 4, 7.3.1), the nearest scrollport's width or the initial containing block's. */
GLAY_Result glay__block_column_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error);

/** The space an orthogonal child's automatic inline size fits into (CSS Writing Modes 4, 7.3.1 and 7.3.2): this box's
    content block size if that is definite (the available inline space; 7.3.3: the special sizing "triggers ... when
    their available inline space is infinite", and both pinned browsers fit a child into a definite size larger than the
    initial containing block), else the smallest of its max-height floored by its min-height if that is fixed, the
    nearest ancestor scrollport's inner size if that is fixed (else its max floored by its min), and the initial
    containing block's size in that axis. This box's content block size is its scrollport's inner size when it is a
    scroll container (its gutters are out of it); then this box is the nearest scrollport, whose candidate is the first,
    and the space's is not read. Further down the space carries the nearest one (::GLAY_Scrollport); above every scroll
    container it is the viewport's, which is the initial containing block: CSS 2 §10.1 gives it "the dimensions of the
    viewport", and §11.1.1 takes "any space taken up by the scrollbars" out of the containing block of the box that has
    them, which for the root's overflow is the viewport (CSS Overflow 3, 3.3); CSS Values 4 reduces the viewport units
    "in accordance with the initial containing block" when the root forces its scrollbars. So the viewport passes its
    scrollport, the viewport less the gutters of the scrollbars it shows (viewport_icb()), to the root. Both pinned
    browsers take the whole viewport here even where the root forces its scrollbars, against the text and against
    their own initial containing block (the corpus's wm-orthogonal-viewport-scroll, ruled against both). The
    environment's viewport size is the last candidate, for a box laid out with no viewport above it. Where the
    containing block's block size is indefinite this is also what the child's inline-axis percentages resolve against
    (glay__block_orthogonal_child_size()). */
GLAY_Result glay__block_orthogonal_available(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error);

/** Ask for the child to be measured, in this box's flow, against `cb_inline` (its containing block's inline size, as this
    box knows it). */
/** The space's `stretch_joined` for `l->child`: `l->joined` for an in-flow block-level child of a block container, none for
    any other. */
uint8_t glay__block_child_joined(const BlockLocal * l);
void glay__block_ask_measure(GLAY_ModeStep * step, BlockLocal * l, const GLAY_Size * cb_inline);

/** Take the measure `res` of the child: its sizes (`l->child_sizes`, and what a table adds to them). */
void glay__block_take_sizes(BlockLocal * l, const GLAY_MeasureResult * res);

/** The inline size of the child, a table in this box's flow fitted into `cb_inline`, a definite one: `*needs` where it is to be measured first. */
GLAY_Result glay__block_fit_table(const GLAY_FlowProps * props, BlockLocal * l, const GLAY_Size * cb_inline,
    const GLAY_Size * block_available, GLAY_Unit * border_box, bool * needs, GLAY_Error * error);

/** The border-box inline size, in its own flow, of an orthogonal child: `*asked` when it had to be measured first. Its
    inline-axis percentages (its inline size, min and max) are of this box's content block size, and where that is
    indefinite of the fallback (CSS Writing Modes 4, 7.3.1: "a percentage of the containing block's inline size cannot be
    defined ... In these cases, an additional constraint is used as a fallback"; both pinned browsers resolve them so).
    The child reads none of them itself: its inline size arrives fixed. `letter`, an atomic initial letter's span
    (glay__inline_letter_block(); NULL or indefinite: none), lies in this box's block axis, which is the child's inline
    axis: an automatic inline size is that span (CSS Inline 3, Sizing the Initial Letter Box). */
GLAY_Result glay__block_orthogonal_child_size(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l,
    const GMARK_CSS_Computed_Style * cs, const GLAY_Size * cb_inline, const GLAY_Size * letter, bool column,
    GLAY_Unit * own_inline, bool * asked, GLAY_Error * error);

/** CSS Box Alignment 3, 6.1, block-level boxes: the used inline-start margin of a box whose `justify-self` is not normal,
    its margin box (`extent` and its margins, `auto` as zero) aligned in the containing block's content box (`cb`). "auto
    margins ... take precedence over justify-self": they absorb positive free space as CSS 2 §10.3.3 shares it. The
    over-constrained rule of §10.3.3 is ignored, so the used margins are as specified. With no overflow position the
    alignment is unsafe: 4.4.3's "smart" default is not built, and "UAs that have not implemented the smart default
    behavior must behave as safe for align-content on block containers and unsafe otherwise". */
GLAY_Unit glay__block_justify(GLAY_AlignPosition position, GLAY_AlignSafety safety, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me,
    GLAY_Unit extent, bool * clamped);

/** What a child's inline margins answer as used values (cssom.c): an `auto` one is what layout solved it to, and any
    other is its own value, percentages resolved, wherever alignment or an over-constrained equation put the box. That is
    what both pinned browsers answer; CSS 2 §10.3.3 would recalculate the end margin of an over-constrained equation
    (documentation/design.md, section 13). Neither function moves anything. */
GLAY_Unit glay__block_used_start_margin(GLAY_Margin ms, GLAY_Unit solved);

/** The end one, for a child of border-box size `extent` placed with the start margin `start`: an `auto` one is, in normal
    block layout, what is left of the containing block (negative where the box is wider than it), and under another
    `justify-self` its share of the positive free space (glay__block_justify()). */
GLAY_Unit glay__block_end_margin(GLAY_AlignPosition position, GLAY_Unit cb, GLAY_Margin ms, GLAY_Margin me, GLAY_Unit extent,
    GLAY_Unit start, bool * clamped);

/** A child's used justify-self, from its parent's justify-items for `auto` (`parent` NULL for the root: normal): a position other than normal aligns it
    (glay__block_justify()). `stretch` fills the containing block where it applies ("When the box's computed width/height is auto and
    neither of its margins ... are auto"), as the automatic size does, and is then start-aligned, which is where the
    filled box is; otherwise it "falls back to flow-start". `*fit` is set where the automatic inline size is fit-content:
    for every value but normal and a stretch that applies. */
GLAY_Result glay__block_child_justify(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * parent,
    const GMARK_CSS_Flow * cb_flow, const GMARK_CSS_Computed_Style * cs, const GMARK_CSS_Flow * cf, GLAY_Margin is, GLAY_Margin ie,
    GLAY_AlignPosition * position, GLAY_AlignSafety * safety, bool * fit, GLAY_Error * error);

/** Solve the next child's inline axis and block margins, and ask for it: its layout, or first its measure, when its
    inline size reads its min-content or max-content size. */
GLAY_Result glay__block_ask_child(const GLAY_FlowProps * props, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Find the atomic inlines of the box's inline formatting context, in the order its paragraph holds them, each followed by
    its twin for the first formatted line when it has one (glay__box_line_twin()), which is laid out as it is. */
GLAY_Result glay__block_atoms_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Ask for the current atomic inline's layout, or first its measure when its inline size reads its intrinsic sizes. Its
    automatic inline size is shrink-to-fit (CSS 2 §10.3.9), into this box's content box; percentages are of that (CSS 2
    §10.3.9, §10.5: its containing block is this box's content box). An orthogonal one (CSS Writing Modes 4, 7.3) is
    sized in its own writing mode against this box's block size, as an orthogonal block child is. */
GLAY_Result glay__block_atom_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** The current atomic inline's layout came back: hold it, with its margins in this box's flow (`auto` is 0, §10.3.9 and
    §10.6.6). */
GLAY_Result glay__block_atom_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** The next in-flow box from `b` on, noting the out-of-flow ones passed over: each one's static position is where the
    flow is now (CSS 2 §10.3.7 and §10.6.4). One that was inline-level would have been on a line of its own, which
    `text-align` and the first line's `text-indent` place it on. */
GLAY_Result glay__block_in_flow_noting(BlockLocal * l, const GLAY_Box * b, const GLAY_Box ** next, GLAY_Error * error);

/** The out-of-flow boxes the child just placed propagated. */
GLAY_Result glay__block_oof_from_child(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error);

/** The rectangle from `from` to the content's end edges with the padding past them, and to the margin areas of a grid's items
    without it: `place-content: end`, which the padding makes room for, aligns the grid's tracks (CSS Overflow 3,
    #scrollable-overflow-calculation). */
GLAY_LogicalRect glay__block_inflow_rect(BlockLocal * l, GLAY_LogicalOffset from);

/** Ready the out-of-flow boxes the box is the containing block of, its size `l->size` known: its padding box, inside the
    scrollbar gutters (CSS Positioned Layout 3, 2.1; CSS Overflow 3). The others go on up with its answer. */
GLAY_Result glay__block_oof_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Where the content of the box starts: its inline formatting context, or its first in-flow child. */
GLAY_Result glay__block_content_start(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Place the outside marker against the principal box (CSS Lists 3, `list-style-position: outside`): on its inline-start
    side, by the directionality `marker-side` names (the list item's, or its parent's under `match-parent`), its edge
    against the principal box's border edge, and its baseline on the list item's first baseline, which is its first line
    box's, the list item's own or a descendant's (CSS Align 3, 9.1). A list item with no line box at all has the marker
    at the top of its content box. The spec leaves the placement to the UA; both pinned browsers place it so (the
    corpus's marker cases; design.md §12, list markers). */
GLAY_Result glay__block_place_marker(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** @name A math box's content (math.c, math_token.c)
 *  @{ */
/** Its in-flow children, as its `atoms`; the others noted, but in a measure. */
GLAY_Result glay__math_kids_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_Error * error);
/** Find the next child to lay out, from the current one on: every one once, and the operators a row stretches after the rest,
    or twice where there is no rest (MathML Core, "Algorithm for stretching operators along the block axis"). False: all are
    laid out. */
bool glay__math_next(GLAY_ModeStep * step, BlockLocal * l);
/** Ask for the current child's layout, or its measure first: glay__block_atom_ask(), or that of an anonymous row. */
GLAY_Result glay__math_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
/** Its min-content and max-content sizes, every child's contributions known. */
GLAY_Result glay__math_measure(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error);
/** Its children placed, every one laid out. `*waiting`: for a box that a part of a stack contains; called again then, it goes on. */
GLAY_Result glay__math_lay_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error);
/**
 * Put the children of the stack `l` in the fragments of its parts, and these in one another, every child's place in the stack's border
 * box in `at`. `*waiting`: a part contains an out-of-flow box, whose layout was asked for; called again once it is there, it goes on.
 */
GLAY_Result glay__math_stack_put(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error);
/** Child `i` in the fragment of `l`, its margin box at `at` in the border box of `l`, in which that fragment's box is at `in`. */
GLAY_Result glay__math_put(const GLAY_BlockModeData * data, BlockLocal * l, size_t i, GLAY_LogicalOffset at, GLAY_LogicalOffset in,
    GLAY_Error * error);
/** The same child once more, an operator that is on two lines. What is out of flow in it is where it was put first. */
GLAY_Result glay__math_put_again(const GLAY_BlockModeData * data, BlockLocal * l, size_t i, GLAY_LogicalOffset at, GLAY_LogicalOffset in,
    GLAY_Error * error);
/** Where the margin box of child `i` goes in the border box of `l`. */
GLAY_LogicalOffset glay__math_place_of(BlockLocal * l, size_t i);
/** @name A formula that may be broken into lines (glay__math_breaks(); math_lines.c)
 *  @{ */
/** Find the boxes of the formula `l` that are never broken: how many. A measure asks for the contributions of these. */
GLAY_Result glay__math_lines_start(const GLAY_BlockModeData * data, BlockLocal * l, size_t * leaves, GLAY_Error * error);
/** Before its layout: the leaves that show something else at a break (`linebreakmultchar`) become the atoms of `l`, to be laid out so. `*any`
    false: there is none, and the atoms are as they were. */
GLAY_Result glay__math_lines_shown(const GLAY_BlockModeData * data, BlockLocal * l, bool * any, GLAY_Error * error);
/** Change the atoms, with what was laid out of them, for those kept: back, once those above are laid out. */
void glay__math_lines_swap(BlockLocal * l);
/** Have the paragraph of the `mo` `box` made with what it shows at a break, where the space asks for that. GLAY_InlineEnv::math_shown is NULL
    otherwise, and is set back by the caller. */
GLAY_Result glay__math_shown_set(const GLAY_BlockModeData * data, const GLAY_ConstraintSpace * space, const GLAY_Box * box, GLAY_Error * error);
/** Its content size, its atoms the leaves and their inline sizes in `kids`: the min-content one first. */
GLAY_Result glay__math_lines_measure(const GLAY_BlockModeData * data, BlockLocal * l, bool max, GLAY_Unit * out, GLAY_Error * error);
/** Break it, laid out on one line after glay__math_lines_shown(), as `math_box` and `kids` say. `*broken` false: it stays as it is. Else `math_box` is of the lines, as wide
    as those that are set flush with one another. `resized`: a glyph in it is of another size than was measured. */
GLAY_Result glay__math_lines_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool resized, bool * broken,
    GLAY_Error * error);
/** Put the children on their lines, and set the baselines. */
GLAY_Result glay__math_lines_put(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error);
/** @} */
/** An operator, in place of its text: whether it is a glyph that is drawn, which is then its whole content (`math_drawn`), or
    in a measure, how wide that may be (`*sized`). */
GLAY_Result glay__math_operator_draw(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
GLAY_Result glay__math_operator_measure(const GLAY_BlockModeData * data, BlockLocal * l, bool * sized, GLAY_Error * error);
/** Make the box as wide as its content came out, `content`, where that is not what was measured and its width is `auto` and
    found from its content: narrower (an operator stretched along the block axis is measured at its widest), and with `grows`
    wider too (one stretched along the inline axis is measured as text). */
GLAY_Result glay__math_resize(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit content, bool grows,
    GLAY_Error * error);
/** What it tells its parent, its border box being of `size`. */
void glay__math_outputs(BlockLocal * l, GLAY_LogicalSize size, GLAY_MathMetrics * out);
/** A token of text alone, its line placed or none: it is as tall as its ink. */
GLAY_Result glay__math_token_fit(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error);
/** @} */

/** Grow the in-flow content's end edges (BlockLocal) to `inline_end` and `block_end`. */
void glay__block_inflow_reach(BlockLocal * l, GLAY_Unit inline_end, GLAY_Unit block_end);

/** The next atomic inline to lay out for the inter-character columns, from `l->atom`: before the heights are found
    (`all`), every one in a column, which in a measure has none laid out yet; after, those that read theirs. */
void glay__block_atom_column_next(const GLAY_BlockModeData * data, BlockLocal * l, bool all);

/** The heights of the paragraph's inter-character columns (glay__inline_column_heights()), for a content box `width` wide;
    then the atomic inlines that read them are laid out again. */
GLAY_Result glay__block_columns_find(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit width, int pass,
    GLAY_Error * error);

/** The fragmentainer for the lines of `l`, a box that holds some, in BlockBreak::lines; false: they are all laid. */
bool glay__block_break_lines(GLAY_ModeStep * step, BlockLocal * l);
/** And for the floats in them. */
void glay__block_break_floats(BlockLocal * l, GLAY_InlineFloats * floats);
/** What it takes that the floats before `floats->placed` are in it, and the others not. */
GLAY_Result glay__block_break_floats_placed(BlockLocal * l, const GLAY_InlineFloats * floats, GLAY_Error * error);

/** `f`, an atomic inline at `at` in a line that ends here: kept for the pages after this one, where it runs past this one's end. */
GLAY_Result glay__block_break_overhang(BlockLocal * l, const GLAY_Fragment * f, GLAY_LogicalOffset at, GLAY_Error * error);

/** What the current child has from the fragment before, where it was beside floats: `width`, its inline size, which a flex or
    grid container keeps, and `start`, its margin at its start edge. `positioned`: nothing of it goes on but positioned boxes,
    which keep their places. */
bool glay__block_break_narrowed(const BlockLocal * l, GLAY_Unit * width, GLAY_Unit * start, bool * positioned);

/** Place what pages before this one handed on (glay__block_break_overhang()). */
GLAY_Result glay__block_break_overhangs_resume(BlockLocal * l, GLAY_Error * error);
/** Whether `box`, a float in the lines, may be divided, and whether a forced break is in it. */
void glay__block_break_float_kind(const BlockLocal * l, GLAY_InlineFloat * fl);

/** Whether the fragmentainer may divide the float that is the current child: then its `end`, and `top` no higher than where the float was asked for
    again, since how high it comes to be there, and so where exclusions leave room for it, depends on the place. */
bool glay__block_break_float_divided(const BlockLocal * l, GLAY_Unit * top, GLAY_Unit * end);
/** Lay the inline formatting context out, its atomic inlines laid out: its lines are its content. A line box stops margins
    collapsing as a child box does; a phantom one is not there (CSS 2 §9.4.2). */
GLAY_Result glay__block_lay_inline(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Record on child `index`, the box of l->child just placed, what was used to place it: its margins, one `margin-trim`
    discarded as zero (and the other too where the box collapses through, which makes them one margin), and its insets
    where it is relatively positioned. An anonymous box is no element's. */
GLAY_Result glay__block_record_used(BlockLocal * l, size_t index, bool trimmed, bool through, GLAY_Error * error);

/** Place the child whose answer this is (§8.3.1). */
GLAY_Result glay__block_place(GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error);

/** The space a replaced child or float of this box is sized in, whatever its own writing mode. */
GLAY_ReplacedSpace glay__block_replaced_space(const BlockLocal * l);

/* ---- shape_inside.c ---- */

/** Read what the box's lines are held in, once glay__block_begin() has its edges and its block size, if that is definite. */
GLAY_Result glay__block_wrap_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
/** Before the box's sizes are settled: one that goes on after a break has the block size its shape was made for. */
void glay__block_wrap_resume(GLAY_ModeStep * step, BlockLocal * l);
void glay__block_wrap_free(BlockLocal * l);

/** That, with the box's content box at `content` in the context: the box's own reference, or NULL. */
GLAY_WrapContext * glay__block_wrap_at(BlockLocal * l, const GLAY_LogicalRect * content);

/** What went wrong since glay__block_wrap_begin() where nothing could be said. */
GLAY_Result glay__block_wrap_end(BlockLocal * l, GLAY_Error * error);

/** The block size of the content for an automatic height: no more than the shape's. */
GLAY_Unit glay__block_wrap_content(BlockLocal * l, GLAY_Unit content);

/** The box's border box is `block_size` high without its shape: true where it is to be laid out again with that and the shape. */
bool glay__block_wrap_holds(BlockLocal * l, GLAY_Unit block_size);

/* ---- block_exclusion.c ---- */

/** Whether the box's content has something to wrap around, or may have. */
bool glay__block_wraps(const BlockLocal * l);

/** What the content of `box`, which has a formatting context of its own and its border box at `rect` in this box, wraps around of `wrap`:
    `*out` is a reference, NULL for nothing. A box that is not laid out so is refused where any of it reaches the box. */
GLAY_Result glay__block_wrap_into(BlockLocal * l, const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LogicalRect * rect,
    GLAY_WrapContext ** out, GLAY_Error * error);

/** Tell the child in l->child_space, whose border box starts at `top` in the context if it has one of its own, what it wraps around. */
void glay__block_wrap_child(BlockLocal * l, GLAY_Unit top);

/** The child, laid out as `res`, is placed with its border box at `at` in this box. Where it was told what is round another place it is left for
    another laying (`*place` false). */
GLAY_Result glay__block_wrap_child_there(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_LogicalOffset at, bool * place, GLAY_Error * error);

/** Leave the child for another laying of it with its border box at `top` in the context, below its margins: as one that has clearance. Where
    this box starts with it, `l->strut` holds the margins that put it where it was. */
void glay__block_ask_lower(BlockLocal * l, GLAY_Unit top);

/** The line grid of a box that begins. */
GLAY_Result glay__line_grid_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Whether the box's grid is where the box is, whose start then has to be known before what is in it is laid out. */
bool glay__line_grid_moves(const BlockLocal * l);

/** Tell the child in l->child_space, whose border box starts at `top` in the context if it has one of its own, of the grid. */
void glay__line_grid_child(BlockLocal * l, GLAY_Unit top);

/** The grid from a border box whose start is `top` below that of this box, for what is in no line of block-level boxes: an item, a positioned
    box. */
GLAY_LineGrid glay__line_grid_in(BlockLocal * l, GLAY_Unit top);

/** What a child's report, and the box's own, say of the grid. */
void glay__line_grid_absorb(BlockLocal * l, const GLAY_Dependencies * deps);
void glay__line_grid_answer(const BlockLocal * l, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps);

/** The box's content was moved by `shift` after it was laid out: where it met a grid, or goes round something, it is laid out for that place. */
GLAY_Result glay__line_grid_shifted(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit shift, GLAY_Unit subject, uint8_t up, GLAY_Error * error);

/** What the lines of the box are moved to, in `io`. */
GLAY_Result glay__line_grid_lines(BlockLocal * l, GLAY_InlineFloats * io, GLAY_Error * error);

/** They were laid out: how far the first of them was moved. */
void glay__line_grid_lined(BlockLocal * l, const GLAY_InlineFloats * io);

/** The child, laid out as `res`, stays where it is: what in it, or it itself, was moved. */
void glay__line_grid_placed(BlockLocal * l, const GLAY_LayoutResult * res);

/** The three heights of its content, for one of `content`, that say how a box with something on the grid grows with it: 0, that without what
    the first thing was moved by; 1, that and two lines of the grid; 2, the middle of what the box is `used` tall with those two. */
GLAY_Unit glay__line_grid_content(BlockLocal * l, GLAY_Unit content, int which, const GLAY_Unit used[2]);

/** The box is `*size` tall, and its content box `used` with those three. The space its `box-snap` puts at its end is added. */
void glay__line_grid_size(BlockLocal * l, GLAY_Unit content, const GLAY_Unit used[3], GLAY_Unit * size);

/** The child, laid out as `res`, has a place: `*place` false where `box-snap` moves it on from there, to be laid out again. */
GLAY_Result glay__line_grid_box(BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error);

/** Whether the child, which has no room where `box-snap` moved it to, is laid out again where it was: that is where the fragmentainer
    starts. */
bool glay__line_grid_keep(BlockLocal * l);

/** The box that l->child was is the fragment's last child: note it where it is an exclusion. */
GLAY_Result glay__block_excl_note(BlockLocal * l, const GLAY_Box * box, const GLAY_Box * within, const GLAY_LayoutResult * res, GLAY_Error * error);

/** The box's exclusions once the rest is placed, each asked for again where others are over it: `*waiting` for one. */
GLAY_Result glay__block_excl_settle(GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error);

/** Those of the exclusions kept that come next among a flex or grid container's `items` in the fragment, put there. */
GLAY_Result glay__block_excl_slot(BlockLocal * l, bool items, GLAY_Error * error);
/** Whether child `child` of the fragment is an exclusion that is kept where it was. */
bool glay__block_excl_held(const BlockLocal * l, size_t child);

/** Called as the box's fragment begins: whether this laying is of the box unbroken, to find where its exclusions are. */
bool glay__block_excl_unbroken(GLAY_ModeStep * step, BlockLocal * l);
/** And, in a fragment that goes on, how much of the box is before it. */
void glay__block_excl_passed(BlockLocal * l);

/** The box is laid out: `l->excl.again` where it has exclusions it did not know of. */
GLAY_Result glay__block_excl_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Tell `box`, a float or an atomic inline whose space is l->child_space, where the line grid is: from where it was placed the last time, or
    else from the start of the content. */
void glay__block_line_tell(BlockLocal * l, const GLAY_Box * box);

/** It is laid out as `res` and its border box starts at `top` in this box: `l->excl.items_again`, at glay__block_items_end(), where it reads
    the grid and was told of another place. */
GLAY_Result glay__block_line_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, GLAY_Unit top, GLAY_Error * error);
/** The same of a float with its border box at `at` in this box, before any relative positioning, and of what its content wraps around. */
GLAY_Result glay__block_float_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, GLAY_LogicalOffset at, GLAY_Error * error);

/** An item of a flex or grid container, laid out as `res`, is at `rect` in it: `l->excl.items_again`, at glay__block_items_end(), where that
    is not what it was told. */
GLAY_Result glay__block_item_at(BlockLocal * l, const GLAY_Box * box, const GLAY_LayoutResult * res, const GLAY_LogicalRect * rect,
    GLAY_Error * error);
GLAY_Result glay__block_items_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** What the box is laid out again with, taken from it; `bars`: with other scrollbars. */
BlockExclusions glay__block_excl_next(BlockLocal * l, bool bars);

void glay__block_excl_free(const GLAY_Allocator * a, BlockExclusions * e);

/* ---- block_float.c ---- */

/** What the box's content wraps around, where the box is now (glay__block_wrap_at()). */
GLAY_WrapContext * glay__block_wrap_context(BlockLocal * l);

/** `wrap`, which is that, as the content is told of it that is moved (BlockLineGrid::shifted) once all of it is laid out: for lines, floats and
    in-flow children. A `shape-inside` of the box is its content's own, which is not. */
GLAY_WrapContext * glay__block_wrap_moved(BlockLocal * l, GLAY_WrapContext * wrap);

/** Read where the box starts and the floats before it from its space, once glay__block_begin() has its edges. A box asked
    only for its start may be `floats.stopped` then. */
void glay__block_floats_begin(GLAY_ModeStep * step, BlockLocal * l);
void glay__block_floats_free(const GLAY_Allocator * a, BlockLocal * l);

/** Something that stops margins collapsing through the box's start is met, `inside` being the margins of its content that
    join its own: its start is settled. False, with `floats.stopped`, where the box goes no further: only its start was
    asked for, or its floats were placed for another. */
bool glay__block_settle(BlockLocal * l, const GLAY_MarginStrut * inside);
/** Where the box starts in its context, were `inside` the margins of its content that join its own. */
GLAY_Unit glay__block_starts_at(BlockLocal * l, const GLAY_MarginStrut * inside);

/** A float was placed as if the box started at `at` in the context. */
void glay__block_estimate(BlockLocal * l, GLAY_Unit at);

/** Tell the in-flow child about to be asked for where it starts and what floats are before it (l->child_space). `clear` is
    read here. The box may be `floats.stopped` after it, and the child is then not asked for. */
void glay__block_child_floats(BlockLocal * l);

/** Whether the margins of the child being placed are discarded (`margin-trim`). */
bool glay__block_child_trimmed(const BlockLocal * l);

/** Whether floats after the last content were placed after margins that `margin-trim` discards: the box is then laid out
    again, taking none from there on. */
bool glay__block_tail_trims(BlockLocal * l);

/** Settle where the child starts whose answer this is. `*place` false: it is not to be placed, but asked for again
    (`floats.again`), or the box stops (`floats.stopped`). */
GLAY_Result glay__block_child_settles(BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error);

/** Ask for the layout of float `box`, or first for its measure (CSS 2 §10.3.5, §10.3.6). */
GLAY_Result glay__block_float_ask(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, const GLAY_Box * box,
    GLAY_Error * error);

/** A float's layout came back: placed here and l->child moved on, or, for a paragraph, held. */
GLAY_Result glay__block_float_laid_out(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** Find the floats of the box's paragraph. */
GLAY_Result glay__block_text_floats_find(const GLAY_BlockModeData * data, BlockLocal * l, GLAY_Error * error);

/** What the paragraph is told of the floats round it and in it. */
GLAY_InlineFloats glay__block_text_floats(GLAY_ModeStep * step, BlockLocal * l);

/** The out-of-flow boxes in its floats, which are the last children of the builder: those before `placed`. */
GLAY_Result glay__block_text_floats_oofs(BlockLocal * l, size_t placed, GLAY_Error * error);

/** And what it did with them; `size` is its lines' height, zero for none. The box may be `floats.stopped` after it. */
void glay__block_text_floats_take(BlockLocal * l, const GLAY_InlineFloats * floats, bool has_lines, GLAY_Unit size);

/** Begin to seek the current child's place, its block margins read, if it is a formatting context root and there are floats:
    `floats.beside.on`, or `floats.stopped` where this box goes no further. */
void glay__block_beside_begin(BlockLocal * l);

/** The margins `ms` and `me` of the root beside floats, and the room they leave it to fill. */
GLAY_Unit glay__block_beside_room(BlockLocal * l, const GLAY_Margin * ms, const GLAY_Margin * me);

/** What a root is as wide as and where it is put in the room: `width` its border box, `shift` its offset from the start of the
    room its margins leave. */
typedef struct BlockBesideFit {
  GLAY_Margin ms, me;
  GLAY_Unit width, shift;
  bool automatic; /* it fills the room: one that negative margins take away does not hold it */
  bool fixed;     /* its size does not depend on the room */
} BlockBesideFit;

/** Whether the root fits where it is tried, its offset then in `floats.beside.offset`. If not, another start is to be tried,
    unless `floats.stopped`. */
bool glay__block_beside_fits(BlockLocal * l, const BlockBesideFit * fit);

/** Whether the child is a table that collapsed columns have left narrower than it was placed for. */
bool glay__block_child_narrower(const BlockLocal * l, const GLAY_Fragment * f);

/** Count the steps the search has taken. ::GLAY_ERR_LIMIT past `max_float_steps`. */
GLAY_Result glay__block_beside_count(BlockLocal * l, GLAY_Error * error);

/** glay__block_beside_fits() for a root whose extent in this box's inline axis its layout gave: an orthogonal one, or a narrowed table. */
bool glay__block_beside_extent(BlockLocal * l, GLAY_Unit extent);

/** Whether `box` is laid out in its parent's block formatting context: a block container that starts none of its own. */
bool glay__block_shares_context(const GLAY_Box * box);

/** Whether `box` has a float among its children, or in its paragraph where it has one (`text`). */
bool glay__block_has_float(const GLAY_BlockModeData * data, const GLAY_Box * box, bool text);

/** The room a line of no height has between the floats at block offset `at` of the box, which is what the static position of
    an inline-level box is found in where no paragraph is: its size, and where it starts in the box. */
GLAY_Unit glay__block_static_room(BlockLocal * l, GLAY_Unit at, GLAY_Unit * start);
/**
 * How far the floats in `before`, those before a list item, reach into its content box from its inline start (`end_side`:
 * from its end, the answer negative then) beside an outside marker `size` high at `at` in it: the marker is moved by that.
 */
GLAY_Unit glay__block_marker_room(BlockLocal * l, const GLAY_ExclusionSpace * before, GLAY_Unit at, GLAY_Unit size, bool end_side);

/** The content's block size with the box's floats in it, where the box begins a formatting context (CSS 2 §10.6.7). */
GLAY_Unit glay__block_floats_end(BlockLocal * l, GLAY_Unit content);

/** What the box answers of floats, and what of `space` that read; its other outputs are known. */
void glay__block_floats_answer(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps);

/* ---- fragment_break.c ---- */

/** Read the token the box goes on from: its start edges are behind it, and of its sizes the rest is left. */
GLAY_Result glay__block_break_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
/** For flex_break.c, of a flex container: whether a break may divide `box` in it. Where not, `*feature` and `*at_step` name what is not
    built yet, or are NULL for what is whole wherever it is. */
bool glay__block_break_divides(const BlockLocal * l, const GLAY_Box * box, const char ** feature, const char ** at_step);
/** A break point was passed: before row `row`, or `inner` in it. */
void glay__block_break_passed(BlockLocal * l, size_t row, GLAY_BreakAppeal appeal, GLAY_BreakPoint * inner);
/** A break was taken; `inner` is a better one that was passed in what it divides. */
void glay__block_break_took(const GLAY_ConstraintSpace * space, BlockLocal * l, GLAY_BreakAppeal appeal, bool forced, GLAY_BreakPoint * inner);
/** So much more room would have let something further in. */
void glay__block_break_short(BlockLocal * l, GLAY_Unit more);
/** Whether `box` is a grid container. Which of its rows is first or last is known once it is laid out. */
bool glay__block_break_grid(const GLAY_Box * box);
/** Whether the box may go to the next fragmentainer whole. */
bool glay__block_break_may_move(const GLAY_ConstraintSpace * space, BlockLocal * l);
/** GLAY_ConstraintSpace::fragmentainer_held for what begins the box: definite where that stays with it and overflows. */
GLAY_Size glay__block_break_held(const GLAY_ConstraintSpace * space, BlockLocal * l);
/** How much of the fragmentainer there is from the box's content edge on. */
GLAY_Unit glay__block_break_left(BlockLocal * l);
/** Add the token of a flow parallel to the others in the box. */
GLAY_Result glay__block_break_beside(BlockLocal * l, const GLAY_BreakToken * token, GLAY_Error * error);
/** Lay out and place what of a flex container is in its fragmentainer (flex_break.c). It is not to begin there: BlockBreak::push. */
GLAY_Result glay__grid_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_GridInput * in, bool * asked, GLAY_Error * error);
/** The grid of a grid container, also where what of it is in the fragmentainer was placed from a break's record of it. */
const GLAY_Grid * glay__block_grid(const BlockLocal * l);
GLAY_Result glay__grid_break_gaps(BlockLocal * l, GLAY_Unit inline_start, GLAY_Unit block_start, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error);
/** Where the rows of a grid that breaks are, in the whole of it, its padding boxes put end to end: what its fragments so far say, shared by
    its tokens. */
typedef struct GLAY_GridRows GLAY_GridRows;
GLAY_GridRows * glay__grid_rows_ref(GLAY_GridRows * rows);
void glay__grid_rows_unref(GLAY_GridRows * rows);
bool glay__grid_rows_equal(const GLAY_GridRows * a, const GLAY_GridRows * b);
/** Whether a positioned box in the grid names rows, as its container may be asked where they are. It looks at every box: once a container. */
bool glay__grid_rows_named(const BlockLocal * l);
/** `before` with the rows of this fragment, a reference; `up` leads from it to the whole. */
GLAY_Result glay__grid_rows_note(BlockLocal * l, GLAY_GridRows * before, GLAY_Unit up, GLAY_GridRows ** out, GLAY_Error * error);
/** Each row, and the grid they are of; NULL while some are to come. */
const GLAY_GapSpan * glay__grid_rows_whole(const GLAY_GridRows * rows, const GLAY_Grid ** grid);
size_t glay__grid_break_item(const BlockLocal * l, size_t index, GLAY_FlexPlaced * out);
size_t glay__grid_break_baseline_item(const BlockLocal * l, bool last, bool * item_last);
/** The rows it shares with a parent grid that are in this fragment, a reference; NULL where it shares none. */
GLAY_Result glay__rows_shared_here(BlockLocal * l, GLAY_SubgridRows ** out, GLAY_Error * error);
GLAY_Result glay__flex_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error);
void glay__flex_break_free(const GLAY_Allocator * a, GLAY_FlexBreak * b);
const GLAY_Flex * glay__flex_break_flex(const BlockLocal * l);
size_t glay__flex_break_count(const BlockLocal * l);
/** As glay__flex_baseline_item() and glay__flex_gaps(), of what is there. */
size_t glay__flex_break_baseline_item(const BlockLocal * l, bool last, bool * item_last);
GLAY_Result glay__flex_break_gaps(BlockLocal * l, GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_FragmentGaps ** out, GLAY_Error * error);
/** The item that lies there, of all the container's, and in `out` what of it does. */
size_t glay__flex_break_item(const BlockLocal * l, size_t index, GLAY_FlexPlaced * out);
/** Whether the box goes on after a break, and then what its token holds: also before glay__block_break_begin(). */
/* What the box that `token` is of, a block box or a table, took of its fragmentainers for the edges it repeats by
   `box-decoration-break: clone`: those at the end of each fragment so far, and those at the start of the next. 0: none, or no token. */
GLAY_Unit glay__break_repeated(const GLAY_BreakToken * token);
bool glay__block_break_was(GLAY_ModeStep * step, BlockBreakData * was);
/** Read where the fragmentainer ends, the box's start known as far as it is (glay__block_floats_begin()). */
void glay__block_break_room(GLAY_ModeStep * step, BlockLocal * l);

/** Whether a box that clips ends in its fragmentainer from `at`, in its formatting context, and did not from where it was thought to
 * start, or the other way round: its content is laid out again. */
bool glay__block_break_clip_moved(BlockLocal * l, GLAY_Unit at);
void glay__block_break_free(const GLAY_Allocator * a, BlockLocal * l);
/** Before a child is asked for: whether a forced break comes before it. The box may be `floats.stopped` after it. */
GLAY_Result glay__block_break_forced(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
/** Ask for the child, told of the fragmentainer: to go on, where it has begun. */
void glay__block_break_ask(GLAY_ModeStep * step, BlockLocal * l);
/** For a box in no fragmentainer, which one that is not divided is: tell its child of the breaks next to its first and last line. */
void glay__block_break_pass(const GLAY_ConstraintSpace * space, BlockLocal * l);
/** And tell the box's own lines (GLAY_InlineEnv::after_break). */
void glay__block_break_edges(const GLAY_ConstraintSpace * space, BlockLocal * l);
/** Drop the block-start margin of l->child, which is to be asked for, where it adjoins a break that truncates it. */
void glay__block_break_cut(BlockLocal * l);
/** Whether the margins that collapse with it, of what is in the child, are to be dropped with it: the child was not told. */
bool glay__block_break_cuts_all(const BlockLocal * l);
/** The box goes on: `pos` is where the child it begins with, l->child, stands. */
void glay__block_break_at(BlockLocal * l);
/** The token l->child goes on from, or NULL where it begins. */
const GLAY_BreakToken * glay__block_break_resumes(const BlockLocal * l);
/** The rendered legend is placed at `top` of the box, `high`: on a page what does not fit is on the next. */
GLAY_Result glay__block_break_legend(BlockLocal * l, GLAY_Unit top, GLAY_Unit high, GLAY_Error * error);
/** The child answered, and where it starts is settled: whether it is placed, or the break comes before it. */
GLAY_Result glay__block_break_child(GLAY_ModeStep * step, BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error);
/** The child was placed, or not: `*moved` where l->child is set to what comes next, and not its next sibling. */
GLAY_Result glay__block_break_next(BlockLocal * l, const GLAY_LayoutResult * res, bool * moved, GLAY_Error * error);
/** The child in `l->child` is placed, and nothing broke in it: where the last of the lines that GLAY_LineClamp::breaks counts was in it,
    or before, the flow stops before the next (`*moved`). */
GLAY_Result glay__block_break_counted(BlockLocal * l, bool * moved, GLAY_Error * error);

/** Whether the box may be `size` tall: not where that is more than a fragmentainer has which it starts, as the next would have no more. */
bool glay__block_break_takes(BlockLocal * l, GLAY_Unit size);

/** Whether the block-start margin of l->child is not there: the child goes on after a break, or begins right after one that truncates it. */
bool glay__block_break_truncates(const BlockLocal * l);

/** How far down the content, which reaches `content` here, would reach with the piece after a break for want of room. */
GLAY_Unit glay__block_break_reach(BlockLocal * l, GLAY_Unit content);
/** The content's block size in this fragment, that `content` is where nothing broke. */
GLAY_Unit glay__block_break_content(BlockLocal * l, GLAY_Unit content);
/** Whether content of it is left for the next fragment. */
bool glay__block_break_goes_on(const BlockLocal * l);
/** Whether what begins the box stays with it (GLAY_ConstraintSpace::fragmentainer_held). */
bool glay__block_break_holds(GLAY_ModeStep * step, BlockLocal * l);
/** Whether its flow stopped before a box that spans the columns, which ends the row of them. */
bool glay__block_break_spanned(const BlockLocal * l);
/** How much its content has taken in this fragment, where that is `content`, and in those before it. */
GLAY_Unit glay__block_break_flow(BlockLocal * l, GLAY_Unit content);
/** The box's block size in this fragment, that `*block_size` is of what is left of it, and its token. */
GLAY_Result glay__block_break_size(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit * block_size, GLAY_Error * error);
/** Whether the box's content, or what is beside it, goes on in another fragment than this one, or began in one. */
bool glay__block_break_content_parted(const BlockLocal * l);
/** What the box says of its breaks, and what of the fragmentainer was read for it; its start margins are in `out`. */
GLAY_Result glay__block_break_answer(BlockLocal * l, const GLAY_ConstraintSpace * space, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps, GLAY_Error * error);
/** Whether l->child, a float, is laid out for the fragmentainer: the floats of lines are not here yet, and what follows a clamp point is not seen. */
bool glay__block_break_float_on(const BlockLocal * l);
/** Ask for it, `edge` being where its margin edge is in the context and `margin` its block-start margin. */
void glay__block_break_float_ask(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit edge, GLAY_Unit margin);
/** How much of l->child, where it is not divided, was on the pages before. */
GLAY_Unit glay__block_break_shown(const BlockLocal * l);
/** Whether l->child is a float that this box, or the lines in it, go on with from a fragment before. */
bool glay__block_break_float_kept(const BlockLocal * l);
/** What becomes of a float that answered. */
typedef enum BlockFloatFate {
  BLOCK_FLOAT_HERE,    /* it is placed, */
  BLOCK_FLOAT_GOES_ON, /* and goes on in the next fragmentainer */
  BLOCK_FLOAT_LATER,   /* it is put off to the next, and l->child is what comes next */
  BLOCK_FLOAT_AGAIN    /* it is asked for again */
} BlockFloatFate;
/** The float l->child, `res`, whose margin edge would be at `edge`: its fate, and nothing more. Its block-end margin is cut at a break.
    `*lacks`: with ::BLOCK_FLOAT_LATER, the least room more that would let more of it in. */
BlockFloatFate glay__block_break_float_judge(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit edge, GLAY_Edges * margins, GLAY_Unit * lacks);
/** How much is still to come of a float that goes on, `res`, whose margin box is laid out as far as `end`: what its height says, and for one whose
    height is its content's no more than that there is something. */
GLAY_Unit glay__block_break_float_left(const BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit end);
/** What follows from that for the box, but for one that is asked for again; ::BLOCK_FLOAT_LATER moves l->child on. */
GLAY_Result glay__block_break_float(BlockLocal * l, const GLAY_LayoutResult * res, GLAY_Unit edge, GLAY_ExclusionSide side,
    const GLAY_Edges * margins, BlockFloatFate fate, GLAY_Error * error);
/** The next float of the box's lines that is asked for again, `floats.asking`; false: none is. */
bool glay__block_text_float_wanted(BlockLocal * l);
/** Free what BlockFloats::text and `held` hold. */
void glay__block_text_floats_drop(const GLAY_Allocator * a, GLAY_InlineFloat * text, GLAY_LayoutResult ** held, size_t count);
/** Mark the exclusion space with what the lines left (glay__block_break_floats_placed()). */
GLAY_Result glay__block_break_floats_mark(BlockLocal * l, GLAY_Error * error);
/** The float is placed, or put off: l->child is what comes next. */
GLAY_Result glay__block_break_float_next(BlockLocal * l, GLAY_Error * error);
/** The box's token, one made for it where it has ended here with none, holds `held` (GLAY_BreakTokenInit::held). */
GLAY_Result glay__block_break_hold(GLAY_ModeStep * step, BlockLocal * l, void * held, void (*ref)(void * held), void (*unref)(void * held),
    GLAY_Error * error);

/* ---- positioned boxes in a fragmentainer (positioned_break.c) ---- */

/** What a positioned box of the box `user` (a BlockLocal) wraps around at `rect`, a reference (GLAY_OofSolve::wrap; block_place.c). */
GLAY_Result glay__block_oof_wrap(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error);

/** How much of the padding box is in the fragments up to this one, which is `high`; how much of their fragmentainers that is, and all that is
    left of this one, `full` high, where the box has `ended`; and how high it is in all, if it has. */
void glay__positioned_reach(BlockLocal * l, GLAY_Unit high, bool ended, GLAY_Unit * above, GLAY_Unit * passed, GLAY_Unit * tall);
/** Add to the box's out-of-flow boxes those its token holds that are in this fragment. Its size is known. */
GLAY_Result glay__positioned_take(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
/** Those of the box's out-of-flow boxes that were added since the last call and are known, by the token or an earlier layout, are not begun by
    this fragment. */
GLAY_Result glay__positioned_known(BlockLocal * l, GLAY_Error * error);
/** Keep those that are fixed to every page, of the initial containing block. They are laid out. */
GLAY_Result glay__positioned_every(BlockLocal * l, GLAY_Error * error);
/** Where in this fragment the content of the whole box, of which its fragments are parts, starts: above it in all but the first. */
GLAY_Unit glay__positioned_content_start(BlockLocal * l);
/** The pieces the fragments so far had of the inline boxes in the box's lines that contain positioned boxes (block_place.c), in the whole box:
    a list that is this fragment's and then `before`, which the tokens of the box share. */
typedef struct GLAY_InlinePieces GLAY_InlinePieces;
GLAY_InlinePieces * glay__inline_pieces_ref(GLAY_InlinePieces * pieces);
void glay__inline_pieces_unref(GLAY_InlinePieces * pieces);
/** Make `*out` the list with this fragment's, a reference; `up` is what leads from the fragment to the whole box. */
GLAY_Result glay__inline_pieces_note(BlockLocal * l, GLAY_InlinePieces * before, GLAY_Unit up, GLAY_InlinePieces ** out, GLAY_Error * error);
/** Whether an inline box in the box's lines may be the containing block of a positioned box. */
bool glay__inline_boxes_contain(const BlockLocal * l);
/** Those of the fragments before this one, NULL for none, and what leads from the whole box to this fragment. */
const GLAY_InlinePieces * glay__positioned_pieces(BlockLocal * l, GLAY_Unit * down);
/** Make the containing block of `s` the whole of the box, where it is in a fragmentainer. */
void glay__positioned_solve(BlockLocal * l, GLAY_OofSolve * s);
/** They are laid out: what is left of them is the token's. */
GLAY_Result glay__positioned_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
void glay__positioned_free(const GLAY_Allocator * a, BlockLocal * l);

/* ---- icb_page.c ---- */

/** On one page, the positioned boxes of the initial containing block: it as a block container that breaks, whose content is the root. `root`:
    where that goes on, NULL for one that has ended; `from`: the initial containing block's token, NULL on page 1; `oof`: what the root and the
    top layer have for it, which it takes over; `solve`: filled but for whose it is. */
GLAY_Result glay__icb_boxes(const GLAY_ViewportData * vd, GLAY_ModeStep * step, GLAY_FragmentBuilder * builder, GLAY_LogicalSize size,
    const GLAY_BreakToken * from, const GLAY_BreakToken * root, GLAY_OofList * oof, const GLAY_OofSolve * solve, BlockLocal ** out, GLAY_Error * error);
/** The exclusions of the initial containing block that the page wraps around (`set`, borrowed), and what says what a box of it does. */
void glay__icb_boxes_wrap(BlockLocal * l, const struct GLAY_WrapSet * set, void * holder,
    GLAY_Result (*wrap)(void * holder, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error));
GLAY_Result glay__icb_boxes_run(GLAY_ModeStep * step, BlockLocal * l, bool * waiting, GLAY_Error * error);
/** They are laid out: `l->brk.token` is the page's token, NULL after the last. */
GLAY_Result glay__icb_boxes_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);
void glay__icb_boxes_free(BlockLocal * l);
/** Make that token. */
GLAY_Result glay__icb_token(BlockLocal * l, GLAY_Error * error);

/* ---- block_measure.c ---- */

/** What a grid container's box gives the grid algorithm. */
GLAY_Result glay__block_grid_input(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, bool measuring, GLAY_GridInput * in,
    GLAY_Error * error);

/** CSS Containment 2, 3.2: a size-contained grid container with no contain-intrinsic size is as high as its rows would be
    with no items in them. */
GLAY_Result glay__block_grid_contained(const GLAY_BlockModeData * data, GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error);

/** The measure operation (design.md §5): the box's min-content and max-content sizes in its own inline axis, border box,
    for a containing block whose flow is the space's (CSS Sizing 3, intrinsic sizes). An inline formatting context asks
    layout-inline; a block container takes the largest of its children's contributions. */
GLAY_Result glay__block_measure_step(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error);

#endif /* GHOTI_IO_GLAY_BLOCK_INTERNAL_H */
