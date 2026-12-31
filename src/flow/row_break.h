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
 * The walk that breaks a container of rows across fragmentainers (flex_break.c), and what it asks of the picture it cuts: of a flex
 * container the lines or a column's items, of a grid the tracks of its block axis (design.md section 16).
 */

#ifndef GHOTI_IO_GLAY_ROW_BREAK_H
#define GHOTI_IO_GLAY_ROW_BREAK_H

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "subgrid.h"

/* An item as the picture has it. */
typedef struct GLAY_RowFacts {
  const GLAY_Box * box;
  GLAY_LayoutResult * result; /* its whole layout, borrowed */
  GLAY_Unit start, end;       /* its border box in the content box */
  GLAY_Unit above, below;     /* and the margins at its two ends */
  bool out;                   /* it takes no part: it is a strut */
  bool stretches;             /* it is as high as its row */
  bool gives;                 /* a break in it makes it longer: it is as high as what it holds and its row make it, not one whose height is given */
  bool keeps;                 /* its row goes on as long as it does; else it overflows a row that ends */
  bool shares;                /* it is a subgrid of the rows, which it breaks with them */
  size_t row, rows;           /* of an item over several rows (`rows` more than 1) the first */
  bool spaced;                /* alignment or its margin leaves space above it in its row */
} GLAY_RowFacts;

/* What the walk asks of a picture. Rows are counted from top to bottom in each flow. */
typedef struct GLAY_RowKind {
  /* Whether a row goes to the next fragmentainer for one item that has no room in this one, and is not only one of a line. */
  bool moves;
  /* Make the picture: `*picture`, once nothing is asked. `was` is that of the token's record, made for another width, or NULL. */
  GLAY_Result (*run)(GLAY_ModeStep * step, BlockLocal * l, const void * in, const void * was, void ** picture, bool * asked, GLAY_Error * error);
  void (*free)(const GLAY_Allocator * a, void * picture);
  /* Whether each item is a row of its own, which goes on or not as the item does. */
  bool (*single)(const void * picture);
  /* Whether its one row is as high as the container, whose height is given. */
  bool (*fixed)(GLAY_ModeStep * step, const BlockLocal * l, const void * in, const void * picture);
  size_t (*count)(const void * picture); /* how many items there are in all */
  size_t (*flows)(const void * picture);
  size_t (*rows)(const void * picture, size_t flow);
  /* The items that begin in a row, or that end in it. */
  size_t (*items)(const void * picture, size_t flow, size_t row, bool ending);
  size_t (*item)(const void * picture, size_t flow, size_t row, bool ending, size_t index);
  void (*row)(const void * picture, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end);
  void (*facts)(const void * picture, bool fixed, size_t item, GLAY_RowFacts * out);
  /* The space that the picture laid an item out in. */
  void (*space)(GLAY_ModeStep * step, BlockLocal * l, const void * in, const void * picture, size_t item, GLAY_ConstraintSpace * out);
  /* How far a row's two edges are from the lines it shares with a parent's rows, and whether it shares any (grid.h); NULL: none. */
  void (*lines)(const void * picture, size_t row, int64_t * above, int64_t * below);
  bool (*shared)(const void * picture);
  /* Columns of grid lanes where an item is in several flows; NULL: no item of this kind is. Such flows are walked together: the
     items in the order of their places in the picture, each after what is before it in every flow it is in. */
  bool (*across)(const void * picture);
  void (*crosses)(const void * picture, size_t item, size_t * from, size_t * count); /* the flows it is in */
  size_t (*row_in)(const void * picture, size_t item, size_t flow);                  /* which row of one it is */
  size_t (*swept)(const void * picture, size_t index);                               /* the `index`th item in that order */
  GLAY_Unit (*between)(const void * picture);                                       /* the gap between items of a flow */
  /* A picture that may let its items' layouts go while a token keeps it; NULL: it keeps them. After `let_go` an item that is
     not `held` has no `facts().result`, and `take` gives it one, laid in `space()` again; false: that is not the same layout. */
  void (*let_go)(void * picture);
  bool (*held)(const void * picture, size_t item);
  bool (*take)(void * picture, size_t item, GLAY_LayoutResult * result);
} GLAY_RowKind;

/* The picture of a container, for the width it was made in: immutable but for the count. */
typedef struct RowRecord {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_RowKind * kind;
  void * picture;
  const GLAY_Box * box; /* whose: a container goes on in another box of the same element where its contents have other styles (region_tree.h) */
  GLAY_Unit content_inline;
  bool forces; /* something in an item asks for a break (asks_inside()) */
  /* The same, or an item itself forces one. A forced break is not taken where the container is at the start of its
     fragmentainer and is taken further down, so what the container makes then holds for its own place alone. */
  bool forced_at_start;
} RowRecord;

RowRecord * glay__row_record_ref(RowRecord * record);
void glay__row_record_unref(RowRecord * record);

/* Where a flow goes on, as the token holds it. Of a row that has begun `at` is how much of its height, `of`, is laid out; of
   another it is where that begins from the start of the fragment: less than 0 where a margin before it is partly laid out. */
typedef struct FlowAt {
  uint32_t flow, row, begun;
  int32_t at, of;
  int32_t more; /* how much higher than in the picture the row is, for a gap before it that went */
  int32_t over; /* how far what no break divides reaches past the fragmentainer in it, or has from an earlier one past this */
  int32_t up;   /* and how much higher the rows after this one are, for what reaches past a fragmentainer in the other lines */
} FlowAt;

/* The token's data, after a BlockBreakData: `flows` FlowAt, then for each child of the token the number of its item. */
typedef struct FlexBreakData {
  BlockBreakData box;
  uint32_t flows, items;
  uint32_t past; /* how many of the items, the first, are over but for what overflows their rows */
  uint32_t own;  /* GLAY_FlexBreak::own */
} FlexBreakData;

/* An item of the row that is being placed. */
typedef struct RowItem {
  size_t item;
  GLAY_RowFacts is;             /* that, in the picture */
  const GLAY_BreakToken * from; /* where it goes on; NULL: it begins, or is over */
  GLAY_LayoutResult * result;   /* what of it is here, a reference; NULL: nothing */
  GLAY_Unit top, natural;       /* where that is, and where the item begins in the picture */
  bool over;                    /* it ended in an earlier fragment */
  bool waits;                   /* it begins in a later one */
  bool sliced;                  /* no break may divide it, and it goes on on the next page */
  bool again;                   /* it was asked, and rather began in the next */
  bool rather;                  /* ... and its row could go with it, but a break before that is avoided */
  bool back;                    /* it was asked again, to end at a better break in it */
  bool cut;                     /* it ends here, though its row's end is past the fragmentainer's */
  bool leads;                   /* it is told that nothing is before it: a break it wants there is nobody's */
  bool avoids;                  /* of one over several rows: a break in it is avoided, */
  bool on;                      /* it was asked to go on past this fragment, */
  GLAY_Unit part;               /* or to be so high here */
} RowItem;

typedef struct Placed {
  size_t item;
  GLAY_LayoutResult * result;
  GLAY_Unit top;
  bool again; /* GLAY_FlexPlaced::again */
} Placed;

/* A row that has a part here, and where that is. */
typedef struct Row {
  uint32_t flow, row;
  GLAY_Unit top, bottom;
  GLAY_Unit low; /* its end, also where that is past the fragmentainer */
  bool on;       /* it goes on, */
  bool began;    /* or began in an earlier fragment */
  GLAY_Unit more; /* what it took of a gap that went; a subgrid's row takes that only for an item of its own (Chromium) */
  GLAY_Unit ruled, reach; /* from where to where the rules between its items run, in a flex container (glay__flex_break_gaps()) */
} Row;

/* A token that goes on in a flow parallel to the rows, or in the row the flow stopped in. */
typedef struct Open {
  size_t item;
  GLAY_BreakToken * token;
  bool past; /* its rows are over: what is left of it overflows them */
} Open;

/* What the walk of flows that items cross keeps of each (GLAY_RowKind::across()). */
typedef struct LaneState {
  size_t at;               /* its place in GLAY_FlexBreak::flows; SIZE_MAX: it is over */
  FlowAt from;             /* what the token says of it */
  uint32_t row;            /* the next row of it */
  bool stopped, any, resumed;
  GLAY_Unit end;           /* where the last item placed here ends, or where the flow goes on */
  GLAY_Unit pictured;      /* and where that item ends in the picture */
  GLAY_Unit flow_over;
  GLAY_BreakWish below;
  bool has_best;
  uint32_t best_row;
  GLAY_BreakAppeal best;
  GLAY_BreakPoint * best_in; /* that point is inside the item of `best_row`, not before it */
  uint32_t limit;          /* stop before this row, going back to it; UINT32_MAX: none */
  GLAY_BreakAppeal limit_appeal;
  GLAY_BreakPoint * limit_in; /* or in it, at this point of its item */
} LaneState;

typedef enum Stage { NEXT_FLOW, SPANS_ON, NEXT_ROW, ASK, STRETCH, OVERFLOWING, SYNC, DONE, SPANS_END } Stage;

struct GLAY_FlexBreak {
  RowRecord * record;
  bool single;                  /* GLAY_RowKind::single() */
  Stage stage;
  bool asked;
  bool loading; /* an item's layout that the picture let go is (flex_break.c, load()) */
  GLAY_ConstraintSpace space;   /* alive until the item's answer comes back */
  GLAY_Unit room;               /* how much of the fragmentainer there is, from the content edge */
  GLAY_Unit above;              /* and how much of it is before that edge */
  bool fixed_line;              /* the one line is as high as the container, whose height is given */
  bool remaking;                /* the token has no picture for this width, and one is being made */
  FlowAt * flows;               /* those that are not over, and where they are */
  size_t flow_count, flow;
  FlowAt * later;               /* those that go on in the next fragment */
  size_t later_count;
  size_t child;                 /* the token's next child */
  /* Flows that items cross, walked together: */
  bool across;
  LaneState * lanes;            /* by flow; NULL until the walk begins */
  bool continued; /**< and whether the container goes on from an earlier part */
  size_t swept;                 /* the next item in the order */
  size_t base_placed, base_open, base_rows, base_child; /* what was there before them */
  GLAY_Unit base_end, base_over;
  /* The flow that is being walked: */
  GLAY_Unit at;                 /* where its next row begins */
  bool begun;                   /* that has begun in an earlier fragment */
  bool resumed;                 /* the flow goes on before this row: what is between it and the one before was dealt with */
  bool any;                     /* a row of it is in this fragment */
  bool aligned;                 /* alignment leaves space before its first row, which is the current one */
  bool avoid;                   /* a break before the current row is avoided */
  bool leads_avoid;             /* it is the first one, and a break before it is one before the container, which is avoided */
  /* The best break point of a flow beside others, which goes back to it itself. */
  bool has_best;
  uint32_t best_row;
  GLAY_BreakAppeal best;
  size_t best_placed, best_open, best_rows;
  GLAY_Unit best_end;
  /* The row that is being placed: */
  GLAY_Unit top, high;          /* where it begins, and its height in the picture, with */
  GLAY_Unit more;               /* what it has besides of a gap (gap_left()) */
  RowItem * here;
  size_t here_count, here_cap, here_at;
  GLAY_BreakPoint * back;       /* where the item that is asked is to end, a reference; NULL: where it does */
  GLAY_Unit bottom;             /* what a stretched item in it is to reach */
  GLAY_Unit part_end;           /* where the part of it that is here ends, if it goes on: with the fragmentainer, or its items in one with no end */
  GLAY_Unit flow_over;          /* where the last of what no break divides ends in the current flow, past the fragmentainer; 0 for nothing */
  GLAY_Unit most_over;          /* and in any flow */
  GLAY_Unit ruled;              /* how much of the row that goes on here has had its rules drawn, by an earlier fragment */
  GLAY_Unit part_done;          /* how far what is here takes it: with that, or where something in an item that goes on overflows the fragmentainer */
  bool goes_on;
  /* What only the layouts of items knew, as of a wrapping container in one, is asked of the point after them: */
  GLAY_BreakWish below;         /* of the last row placed */
  GLAY_BreakWish last;          /* of the last rows of the flows that are over */
  /* The items over several rows whose rows are not all over, or end in this fragment: */
  RowItem * spans;
  size_t span_count, span_cap, span_at;
  /* Rows that are shared (subgrid.h): */
  GLAY_Subgrid * tell;          /* what a subgrid that is being asked is told, a reference */
  bool has_low;                 /* the parent has placed the row, */
  GLAY_Unit low;                /* which ends there, */
  bool low_on, low_ends;        /* goes on, or ends here */
  GLAY_Unit lost;               /* what a break took of the row above its start in the parent's, where its own gap is wider; less than 0: narrower */
  uint32_t own;                 /* GLAY_SubgridRows::own, of this one */
  size_t sync_at;
  /* What the container has: */
  Placed * placed;
  size_t placed_count, placed_cap;
  Row * rows;
  size_t row_count, row_cap;
  Open * open;
  size_t open_count, open_cap;
  GLAY_Unit end;                /* how far down its rows reach */
  bool leads;                   /* a flow begins past the room there is */
  bool blocked;                 /* a flow could place nothing of its first row */
  bool first_blocked;           /* ... of a line of a column, which no alignment puts lower */
  bool bare;                    /* an item of a first row waits, as nothing is before it: see row_end() */
  bool forced;
  GLAY_BreakWish wish;
  GLAY_BreakAppeal took;
  char * data;
  uint8_t * keeps;              /* GLAY_FlexInput::keeps, in another width */
};

/* Whether what is in flow in an item, or floats in it, is longer than the item in the picture: a percentage of the item's own size, or a
   line that its container's `max-height` cuts short. */
bool glay__row_item_overfull(const GLAY_LayoutResult * result);

/* Lay out and place what of a container whose rows `kind` describes is in its fragmentainer. `in` is what that reads. */
GLAY_Result glay__rows_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_RowKind * kind, const void * in, bool * asked, GLAY_Error * error);

#endif // GHOTI_IO_GLAY_ROW_BREAK_H
