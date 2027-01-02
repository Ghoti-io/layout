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
 * The table grid box and its parts: their modes (table_internal.h).
 *
 * The grid measures its cells, finds its columns from them (table_columns.c) and lays each cell out as wide as the columns
 * it spans and as tall as its content. The rows and the table have their heights from that (table_height.h), and a cell
 * that is not as its rows would have it is laid out a second time, as tall as they are (CSS Tables 3, "Row layout" and
 * "Table-cell content layout"). Then the fragments of the rows, the row groups, the columns and the column groups are made
 * round them: none of these is laid out on its own.
 *
 * A cell is laid out three times at the most, in spaces that no more than the heights tell apart.
 *
 * - The first pass (GLAY_FLEX_BLOCK_CONTENT) leaves out the cell's own `height`, `min-height` and `max-height`. Percentages
 *   of the cell's height in it are automatic, or of 0 for a box that scrolls: the space's `percent_block` says which.
 * - The last gives it the height of its rows, and in `baseline_shim.start` where the baselines of its row meet. The cell
 *   places its content (block.c, align_content()). Percentages are of that height where the cell's `height` is a length or
 *   the table's a length or a percentage, else automatic (GLAY_FLEX_BLOCK_INDEFINITE).
 * - Percentages that are resolved move the baselines of a row, which meet where the lowest is now, though the row stays as
 *   tall as it was (both browsers). So such a cell is laid out with nothing for its baseline to meet in between.
 * - A cell with a `height` of `auto` that its rows leave as tall as it was keeps its first layout, percentages and all (both
 *   browsers; the text has every one resolved).
 *
 * In a fragmentainer all of that is done once, as if there were none, and says how tall the rows are. A table that has no room
 * is then laid row by row: one that fits is placed as it was found, and the cells of one that does not are asked to break
 * (design.md, section 16). What was found is kept in the break token's record, for the table's other fragments.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "table_height.h"
#include "table_internal.h"
#include "wrap_flow.h"

#include <string.h>

/* What a step waits for (glay_step_state()). */
enum { BEGIN, CELL_MEASURED, CELL_TRIED, CELL_LAID_OUT, CELL_LEVELED, CELL_STRETCHED, PART_SOLVED, CELL_BROKEN };

/* A part being made, and the boxes in it that are placed elsewhere. */
typedef struct Part {
  GLAY_FragmentBuilder * builder;
  GLAY_OofList oof;
  GLAY_LogicalRect at;
  GLAY_InsetBasis basis; /* of the offsets of what is in it: its width, and its `height` where that is a length (both browsers) */
} Part;

/* What a table's break token holds of its own (compared by its bytes): the row it goes on with, and of that row's height, in raw
   units, how much is laid out, of what; `begun` is 0 where none of the row is. After it are `open` of the next. The token's
   children are the tokens of those, and then of the cells that begin in the row, where it has begun. */
typedef struct TableBreakData {
  int32_t repeated; /* glay__break_repeated() */
  uint32_t row, begun;
  int32_t done, of;
  uint32_t open;
  uint32_t foot; /* whether the repeated footer has been in a fragment */
  const GLAY_Box * next; /* the box of `row`, or of its group; NULL where only cells go on */
  uint32_t small; /* and of the header (1) and the footer (2), whether they are small enough to be repeated: find_repeated() */
} TableBreakData;

const GLAY_Box * glay__table_token_row(const GLAY_BreakToken * from) {
  size_t size = 0;
  const void * bytes = glay_break_token_data(from, &size);
  TableBreakData data;
  if (!bytes || size < sizeof data) {
    return NULL;
  }
  memcpy(&data, bytes, sizeof data);
  return data.next;
}

/* A cell of an earlier row that goes on: it spans into the rows that are left, or its content overflows it. `done` is how much
   of the row it begins in is laid out, in raw units. */
typedef struct TableOpenCell {
  uint32_t cell;
  int32_t done;
} TableOpenCell;

/* How often its cells are told anew where the line grid is, however few rows it has. */
#define LINE_ROUNDS 32

/* What of a table that breaks is being asked. */
typedef enum BreakStage {
  STAGE_ROWS = 0, /* nothing: the next row is to be placed */
  STAGE_OVER,     /* the cells whose rows are all in earlier fragments, and whose content is not */
  STAGE_ROW,      /* the cells that end in the row being placed */
  STAGE_STRETCH,  /* those of them that are lower than it turned out, once more */
  STAGE_SPANS     /* the rows here are placed: the cells that go on past the last of them */
} BreakStage;

/* A table in a fragmentainer that has no room for all of it. */
typedef struct GridBreak {
  uint32_t barred;    /* not 0: the row that is not to begin here, as the grid has no line for its start in this fragmentainer, */
  GLAY_Unit lacks;    /* by so much */
  bool on;                        /* this fragment holds some of the rows, or does not begin */
  const GLAY_BreakToken * from;   /* where it goes on; the step's. NULL: it begins */
  TableBreakData was;             /* the token's */
  GLAY_Unit left;                 /* how much of the fragmentainer is left from the table's block-start edge */
  uint8_t start;                  /* the space's `fragmentainer_start` */
  bool past;                      /* it begins where the fragmentainer has ended, or past that */
  uint32_t first, end, cap;       /* the rows that are here, and how many `tracks` can hold */
  size_t cells_cap;
  GLAY_Unit body;                 /* where the rows go on: after the header that is repeated here */
  uint32_t least;                 /* no break but a forced one is before this row or an earlier one: with nothing under it the header does not begin */
  uint32_t small;                 /* TableBreakData::small */
  uint32_t head, foot;            /* the rows of the repeated header are those before `head`, the footer's those from `foot` on */
  bool head_here, foot_here;      /* and they are in this fragment besides its own rows */
  GLAY_Unit above, below;         /* what of the fragmentainer they take from the rows between them */
  GLAY_ClonedEdges cloned;        /* and what the table's own edges do in each fragment, under `box-decoration-break: clone` */
  GLAY_TableTrack * again;        /* where their rows are: the header's, then the footer's */
  size_t next_group;              /* the group that the rows go on with after the header */
  GLAY_Unit lift;                 /* a row's place here is its place in the whole table less this */
  size_t held_count;              /* how many of `held` are set, or NULL */
  uint32_t * open;                /* the cells of earlier rows that go on here, in grid order; the token's first children */
  int32_t * open_done;            /* TableOpenCell::done of each */
  GLAY_LayoutResult ** open_held; /* and its result here */
  size_t open_count, open_at;     /* how many, and the one whose row is made next */
  uint32_t * live, * list, * out; /* cells that span past the row being placed; those being asked; those that go on in later rows */
  size_t live_count, live_cap, list_count, list_cap, out_count;
  uint8_t stage;                  /* a BreakStage */
  uint32_t grown;                 /* the rows before this one may have another height than in the whole table */
  bool ended;                     /* it is the table's overflow alone that goes on here */
  GLAY_Unit top, rest, tall;      /* of the row being placed: where it is, what is left of its height, and how tall it is here */
  bool goes_on;                   /* it goes on in the next fragmentainer */
  GLAY_BreakWish wish;            /* of the forced break taken; zeroed where it is for want of room */
  bool push, stopped;             /* the table does not begin here; rows are left for later */
  GLAY_BreakAppeal took, best;    /* how good the break taken is, and the best one passed, before row `best_row` */
  uint32_t best_row;
  bool passed;
  GLAY_BreakPoint * better;       /* what the table answers */
  GLAY_BreakPoint * back;         /* where the cell being asked is to break: better than where it did */
  bool has_shortage, cut_anywhere, avoided, few_widows, trims_breaks;
  GLAY_Unit shortage, tallest;
  GLAY_Unit rise;                 /* how far above its start, no more than 0, what overflows it does */
  GLAY_Unit reach;                /* how far down the table and what overflows it reach, where all of it has room */
  GLAY_Unit step_more;            /* how much more `block-step-insert` puts after the rows than when they were found */
} GridBreak;

typedef struct GridRecord GridRecord;
typedef struct GridKept GridKept;

/* Where the cells are told that the line grid is, or what they wrap around, which is from their rows: each row's place is guessed when its cells are first laid out,
   from the ones before it, and all are laid out again with better guesses where one was wrong. */
typedef struct GridLineRow {
  GLAY_Unit at, high; /* where it is thought to begin, and how tall its cells are */
  GLAY_Unit step;     /* how far after it the next one began the last time, */
  int is;             /* and whether that was less than its cells and the spacing are, or more: another thing gave it */
} GridLineRow;

/* The exclusions whose containing block is a row or a row group. */
typedef struct GridExclusions {
  GLAY_WrapSet set;
  const GLAY_Box * lacks; /* one with an image for its shape that the caller cannot give; or NULL */
} GridExclusions;

typedef struct GridLines {
  GLAY_LineGrid grid;   /* from the table's border box; not `active` where nothing is told */
  GridLineRow * rows;
  uint32_t row, rounds; /* the row whose cells are being laid out first; and how often all were laid out again */
  bool reads;           /* a cell read the grid */
  bool once;            /* they were told the same twice, so that none settles: told nothing, and then once where that puts them */
  GLAY_LogicalRect * kept; /* where each was in one of those times, glay__round_kept() */
  const GLAY_FlowProps * props;
  GLAY_WrapContext * wrap; /* what the cells wrap around, from the table's border box: the space's; NULL for nothing */
  GLAY_WrapContext * told; /* that, as the cell being laid out was told; owned */
  GLAY_LogicalRect * was;  /* where each cell was the last time; NULL the first time */
  /* The rows' exclusions, and after them the row groups'. A table that turns out to have some is laid out again: without what is round it,
     where something is, to find where they are "without a wrapping context", and then with them. */
  GridExclusions * parts;  /* those its cells wrap around; NULL: none */
  GridExclusions * found;  /* those this layout has found; NULL: none */
  size_t part_count;
  bool bare;               /* it is laid out without what is round it */
  bool fragments;          /* it is in a fragmentainer */
  GLAY_WrapContext * view; /* what the cells of part `view_of` wrap around, from the table's border box; owned */
  size_t view_of;
  bool view_has;
  size_t settling;         /* the exclusion of the part being finished that is laid out next, */
  bool settle_asked, settled;
} GridLines;

typedef struct GridLocal {
  const GLAY_Allocator * allocator;
  GridRecord * record;                /* not NULL: it owns what the members up to `specified` point to */
  GridKept * kept;                    /* what the table's token takes on: that record, and one of another width */
  GridBreak brk;
  uint32_t row_base;                  /* the row that `tracks` begins with, and the cell `held` does, both 0 but in a fragment of many */
  size_t cell_base;
  bool forces;                        /* a break is forced somewhere in it */
  uint32_t * group_first;             /* of each row group, its first row */
  GLAY_TableColumns columns;
  GLAY_Edges padding, border;
  GLAY_Unit step_end; /* of `padding.block_end`, what `block-step-insert` puts there (GLAY_TableStep) */
  GLAY_Unit edges;                    /* the two of them in the inline axis */
  bool orthogonal;                    /* to the space it is given */
  GLAY_Scrollport scrollport;         /* in its own flow */
  bool reads_environment, reads_scrollport, reads_available, clamped;
  bool reads_captions;                /* columns have collapsed: how wide the captions need the table counts */
  size_t measured;                    /* how many cells are to be measured, */
  bool only_across;                   /* and of those the ones across the table, or that align a character, alone */
  size_t cell;                        /* the one being measured or laid out */
  GLAY_Unit * lengths;                /* of each cell across the table's inline axis, its own inline size; 0 for the others.
                                         Made with the first */
  GLAY_ConstraintSpace child_space;   /* alive until the child's answer comes back */
  uint32_t pass;                      /* CELL_LAID_OUT, CELL_LEVELED or CELL_STRETCHED: which layout of the cells this is; BEGIN before */
  GLAY_Unit content, start;           /* the content box's inline size, and where it begins in the block axis */
  GLAY_TableCellHeight * cells;       /* what the rows' heights are found from, in the order of the grid's */
  GLAY_TableHeight * row_heights;
  GLAY_TableRowGroup * groups;
  GLAY_TableRowHeight * rows;
  GLAY_TableTrack * tracks;           /* where the rows lie */
  GLAY_Unit * extents;                /* of each cell, the height of its rows */
  GLAY_LayoutResult ** held;          /* each cell's layout, a reference */
  GLAY_Unit * snapped;                /* of each row, what `box-snap` made it taller by; NULL: none */
  GLAY_Unit block;                    /* the content box's block size */
  GLAY_Unit shown;                    /* the content box's inline size, less than `content` by the collapsed columns, as
                                         far as the captions let it be */
  GLAY_Size specified;                /* that of its `height`, not over its `max-height`; indefinite for one that is `auto` */
  bool sized;                         /* the table's `height` is a length or a percentage, of something definite or not */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  GLAY_PlacedBoxes * placed_boxes; /* and which positioned boxes they found to begin in an earlier fragment */
  Part whole, group, row;             /* the fragments being made: the grid's, and those of the row and the row group it is at */
  size_t group_at;
  uint32_t row_at, group_end;         /* `group_end`: the row after the group's last */
  bool in_group;
  GLAY_OofSolve solve;                /* the positioned boxes of the part being finished, which contains them, */
  bool solving;                       /* being laid out */
  const Part * solving_part; /* whose boxes those are */
  uint8_t solving_kind;      /* GLAY_FRAGMENTATION_*: what the table is in */
  bool quirks;                        /* the document is in quirks mode */
  GridLines lines;
} GridLocal;

/* A table laid out as if nothing broke it, shared by its fragments: immutable but for the count. */
struct GridRecord {
  GCU_Atomic_Size refs;
  const GLAY_Box * box; /* whose: a table goes on in another box of its element where its contents have other styles (region_tree.h) */
  GridLocal whole;
};

/* The records of a table for two widths, those of left and right pages, so that no more is laid out where they alternate. Immutable but for
   the count. */
struct GridKept {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GridRecord * records[2]; /* the one found last first; the second may be NULL */
};

/* Whether row or row group `box` is of a header or footer that is repeated, at which each copy has what it contains. */
static bool repeated_part(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, const GLAY_Box * box);

/* Whether row `y` is one of the header or footer that is repeated here. */
static bool is_again(const GridLocal * l, uint32_t y) {
  return (l->brk.head_here && y < l->brk.head) || (l->brk.foot_here && y >= l->brk.foot);
}

static const GLAY_TableTrack * track(const GridLocal * l, uint32_t y) {
  if (is_again(l, y)) {
    return &l->brk.again[y < l->brk.head ? y : l->brk.head + y - l->brk.foot];
  }
  return &l->tracks[y - l->row_base];
}

/* Where in GridBreak::open `cell`, of an earlier row, is. */
static size_t open_index(const GridLocal * l, size_t cell) {
  size_t from = 0, to = l->brk.open_count;
  while (from < to) {
    const size_t at = from + (to - from) / 2;
    if (l->brk.open[at] < cell) {
      from = at + 1;
    }
    else {
      to = at;
    }
  }
  return from;
}

static GLAY_LayoutResult ** held_at(GridLocal * l, size_t cell) {
  return cell < l->cell_base ? &l->brk.open_held[open_index(l, cell)] : &l->held[cell - l->cell_base];
}

/* What of the cell is in this fragment; NULL: nothing. */
static const GLAY_LayoutResult * held(const GridLocal * l, size_t cell) {
  if (is_again(l, l->columns.grid.areas[cell].row)) {
    return l->record->whole.held[cell];
  }
  return cell < l->cell_base ? l->brk.open_held[open_index(l, cell)] : l->held[cell - l->cell_base];
}

static void part_free(const GLAY_Allocator * a, Part * p) {
  if (p->builder) {
    glay_fragment_builder_discard(p->builder);
  }
  glay__oof_free(a, &p->oof);
  memset(p, 0, sizeof *p);
}

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message) {
  glay__error_set(error, result, message, NULL);
  return result;
}

static GLAY_Result refuse(GridLocal * l, const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  return glay__block_refusal_keep(l->allocator, &l->refusals, &l->refusal_count, &l->refusal_cap, box, feature, step, error);
}

/* What was found of the whole table: the record's, where there is one. */
static void solved_free(const GLAY_Allocator * a, GridLocal * l) {
  const size_t cells = l->columns.grid.cells;
  glay__table_columns_free(a, &l->columns);
  for (size_t i = 0; l->held && i < cells; i++) {
    glay_layout_result_unref(l->held[i]);
  }
  void * const taken[] = {l->lengths, l->cells, l->row_heights, l->groups, l->rows, l->tracks, l->extents, l->held, l->group_first, l->snapped};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
}

static GridRecord * record_ref(GridRecord * r) {
  gcu_atomic_size_fetch_add(&r->refs, 1);
  return r;
}

static void record_unref(GridRecord * r) {
  if (gcu_atomic_size_fetch_sub(&r->refs, 1) == 1) {
    const GLAY_Allocator * a = r->whole.allocator;
    solved_free(a, &r->whole);
    a->free_fn(a->ctx, r);
  }
}

static void kept_ref(void * kept) {
  gcu_atomic_size_fetch_add(&((GridKept *)kept)->refs, 1);
}

static void kept_unref(void * kept) {
  GridKept * k = (GridKept *)kept;
  if (gcu_atomic_size_fetch_sub(&k->refs, 1) == 1) {
    const GLAY_Allocator * a = k->allocator;
    for (int i = 0; i < 2 && k->records[i]; i++) {
      record_unref(k->records[i]);
    }
    a->free_fn(a->ctx, k);
  }
}

static void exclusions_free(const GLAY_Allocator * a, GridExclusions * e, size_t count) {
  for (size_t i = 0; e && i < count; i++) {
    glay__wrap_set_free(&e[i].set);
  }
  if (e) {
    a->free_fn(a->ctx, e);
  }
}

static void grid_free(const GLAY_Allocator * a, GridLocal * l) {
  if (!l) {
    return;
  }
  exclusions_free(a, l->lines.parts, l->lines.part_count);
  exclusions_free(a, l->lines.found, l->lines.part_count);
  glay__wrap_unref(l->lines.view);
  part_free(a, &l->row);
  part_free(a, &l->group);
  part_free(a, &l->whole);
  glay__anchor_free(&l->solve);
  glay_break_point_unref(l->brk.better);
  glay_break_point_unref(l->brk.back);
  if (l->record) {
    if (l->brk.on) {
      for (size_t i = 0; i < l->brk.held_count; i++) {
        glay_layout_result_unref(l->held[i]);
      }
      for (size_t i = 0; l->brk.open_held && i < l->brk.open_count; i++) {
        glay_layout_result_unref(l->brk.open_held[i]);
      }
      void * const taken[] = {l->held, l->tracks, l->brk.open, l->brk.open_done, l->brk.open_held, l->brk.again, l->brk.live, l->brk.list, l->brk.out};
      for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
        if (taken[i]) {
          a->free_fn(a->ctx, taken[i]);
        }
      }
    }
    record_unref(l->record);
    if (l->kept) {
      kept_unref(l->kept);
    }
  }
  else {
    solved_free(a, l);
  }
  void * const own[] = {l->refusals, l->lines.rows, l->lines.was, l->lines.kept};
  glay__wrap_unref(l->lines.told);
  for (size_t i = 0; i < sizeof own / sizeof *own; i++) {
    if (own[i]) {
      a->free_fn(a->ctx, own[i]);
    }
  }
  glay__placed_unref(l->placed_boxes);
  a->free_fn(a->ctx, l);
}

static void grid_release(const GLAY_Mode * mode, void * local) {
  (void)mode;
  if (local) {
    grid_free(((GridLocal *)local)->allocator, (GridLocal *)local);
  }
}

/* The collapsing table quirk (Quirks Mode Standard, 3.10): a table without rows, row groups or cells is 0 high, whatever its
   sizes, and has no border. The text makes an exception of one with a caption or a column box and drops the borders at its
   sides too; neither pinned browser does either. (Chromium keeps the others as well.) */
static bool collapses(const GridLocal * l) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  return l->quirks && !b->row_count && !b->group_count && !b->cell_count;
}

static GLAY_Result grid_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Unit basis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : glay_unit_zero();
  /* The root's used writing mode and direction are the principal ones, which are the space's. */
  const GLAY_Box * wrapper = glay_box_parent(box);
  const GMARK_CSS_Flow own = wrapper && glay__table_root(wrapper) ? space->flow : gmark_css_computed_flow(glay__block_style_of(box));
  GLAY_Result r = glay__table_columns_read(l->allocator, props, box, &own, glay_step_limits(step), &l->columns, &l->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  const GMARK_CSS_Flow * flow = &l->columns.flow;
  if (!glay_box_anonymous(box) && (r = glay__read_padding_border(props, glay__block_style_of(box), flow, basis, &l->padding,
                                       &l->border, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__table_take_edges(&l->columns, &l->padding, &l->border);
  if (collapses(l)) {
    l->border.block_start = l->border.block_end = glay_unit_zero();
  }
  l->padding.inline_start = glay_unit_add(l->padding.inline_start, space->table_step.inline_start, &l->clamped);
  l->padding.inline_end = glay_unit_add(l->padding.inline_end, space->table_step.inline_end, &l->clamped);
  l->padding.block_start = glay_unit_add(l->padding.block_start, space->table_step.block_start, &l->clamped);
  l->padding.block_end = glay_unit_add(l->padding.block_end, space->table_step.block_end, &l->clamped);
  l->step_end = space->table_step.block_end;
  l->edges = glay_unit_add(glay_unit_add(l->padding.inline_start, l->padding.inline_end, &l->clamped),
      glay_unit_add(l->border.inline_start, l->border.inline_end, &l->clamped), &l->clamped);
  l->orthogonal = gmark_css_flow_axis(flow, true) != gmark_css_flow_axis(&space->flow, true);
  l->scrollport = space->scrollport;
  if (l->orthogonal) {
    l->scrollport.inline_size = space->scrollport.block_size;
    l->scrollport.block_size = space->scrollport.inline_size;
  }
  l->measured = glay__table_columns_measured(&l->columns);
  if (glay_step_op(step) == GLAY_OP_LAYOUT && l->columns.fixed) {
    /* No width of fixed mode is read off a cell, but one across the table has an inline size to be found, and one that aligns a
       character a place for it. */
    l->measured = l->columns.grid.cells;
    l->only_across = true;
  }
  return GLAY_OK;
}

static void absorb(GridLocal * l, const GLAY_Dependencies * deps) {
  l->reads_environment = l->reads_environment || glay_deps_has(deps, GLAY_FIELD_ENVIRONMENT);
  l->reads_scrollport = l->reads_scrollport || glay_deps_has(deps, GLAY_FIELD_SCROLLPORT);
  l->lines.reads = l->lines.reads || glay_deps_has(deps, GLAY_FIELD_LINE_GRID);
}

bool glay__table_root(const GLAY_Box * box) {
  const GLAY_Box * parent = glay_box_parent(box);
  return !parent || (!glay_box_parent(parent) && glay_box_first_child(parent) == box);
}

GMARK_CSS_Flow glay__table_cell_flow(const GLAY_Box * cell, const GMARK_CSS_Flow * table) {
  const GLAY_Box * p = cell;
  while (p && glay_box_anonymous(p)) {
    p = glay_box_parent(p);
  }
  return p && glay__table_root(p) ? *table : gmark_css_computed_flow(glay__block_style_of(cell));
}

static bool across(const GridLocal * l, const GLAY_Box * cell) {
  const GMARK_CSS_Flow flow = glay__table_cell_flow(cell, &l->columns.flow);
  return gmark_css_flow_axis(&flow, true) != gmark_css_flow_axis(&l->columns.flow, true);
}

/* Whether the lengths a cell has in the table's block axis are of its border box. In quirks mode those of a `height` are,
   whatever `box-sizing` says (Quirks Mode Standard, 3.13), and so are those of the `width` of a cell that lies along a vertical
   table, in both pinned browsers. */
static bool cell_border_box(const GLAY_FlowProps * props, const GridLocal * l, const GLAY_Box * cell) {
  return glay__border_box(props, glay__block_style_of(cell)) ||
         (l->quirks && (!across(l, cell) || gmark_css_flow_axis(&l->columns.flow, false) == GMARK_CSS_AXIS_VERTICAL));
}

/* The room a cell's inline size fits into where it lies across the table's: no row has a height yet, so it is the
   scrollport's or the initial containing block's (CSS Writing Modes 4, 7.3.1). */
static GLAY_Result across_room(GridLocal * l, const GLAY_ConstraintSpace * space, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Environment * env = space->environment;
  if (!env) {
    return fail(error, GLAY_ERR_INVALID, "An orthogonal cell's automatic inline size needs the environment's viewport");
  }
  l->reads_environment = l->reads_scrollport = true;
  *out = gmark_css_flow_axis(&l->columns.flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? glay__viewport_width(env) : glay__viewport_height(env);
  if (l->scrollport.block_size.kind == GLAY_SIZE_DEFINITE) {
    *out = glay_unit_min_of(*out, l->scrollport.block_size.value);
  }
  return GLAY_OK;
}

static void ask_measure(GLAY_ModeStep * step, GridLocal * l) {
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  glay__measure_space(&l->columns.flow, &indefinite, &indefinite, &indefinite, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  l->child_space.cell_borders = glay__table_cell_borders(&l->columns, l->cell);
  *glay_step_state(step) = CELL_MEASURED;
  glay_step_measure(step, l->columns.boxes.cells[l->cell], &l->child_space);
}

/* A cell across the table's inline axis: its own inline size, from its min-content and max-content sizes `sizes` (NULL: not
   known), then a layout at that, whose block size is what the cell asks of its columns. */
static GLAY_Result try_across(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const GLAY_Intrinsic * sizes,
    GLAY_Error * error) {
  const GLAY_Box * cell = l->columns.boxes.cells[l->cell];
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GMARK_CSS_Flow flow = glay__table_cell_flow(cell, &l->columns.flow);
  GLAY_Unit room = glay_unit_zero(), length;
  bool needs = false;
  GLAY_Result r;
  if (!l->lengths && !(l->lengths = (GLAY_Unit *)a->calloc_fn(a->ctx, l->columns.boxes.cell_count, sizeof *l->lengths))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the cells of a table");
  }
  const GLAY_CellBorders borders = glay__table_cell_borders(&l->columns, l->cell);
  if ((r = across_room(l, glay_step_space(step), &room, error)) != GLAY_OK ||
      (r = glay__fit_cell_inline_size(props, &borders, glay__block_style_of(cell), &flow, &indefinite, &indefinite, &indefinite,
           &indefinite, room, sizes, cell_border_box(props, l, cell), &length, &needs, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (needs) {
    ask_measure(step, l);
    return GLAY_OK;
  }
  l->lengths[l->cell] = length;
  glay__measure_space(&l->columns.flow, &indefinite, &indefinite, &indefinite, glay_step_space(step)->environment, &l->scrollport,
      &l->child_space);
  l->child_space.fixed_block.kind = GLAY_SIZE_DEFINITE;
  l->child_space.fixed_block.value = length;
  l->child_space.cell_borders = borders;
  *glay_step_state(step) = CELL_TRIED;
  glay_step_layout(step, cell, &l->child_space);
  return GLAY_OK;
}

/* Ask for what is not known yet of the cells from `cell` on; `*asked` false once there is nothing. */
static GLAY_Result measure_next(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, bool * asked,
    GLAY_Error * error) {
  while (l->only_across && l->cell < l->measured && !across(l, l->columns.boxes.cells[l->cell]) &&
         !(l->columns.characters.asks && l->columns.characters.asks[l->cell])) {
    l->cell++;
  }
  *asked = l->cell < l->measured;
  if (!*asked) {
    return GLAY_OK;
  }
  if (across(l, l->columns.boxes.cells[l->cell])) {
    return try_across(props, step, l, NULL, error);
  }
  ask_measure(step, l);
  return GLAY_OK;
}

/* What the cell being measured holds, from its border box. */
static void cell_contents(GridLocal * l, GLAY_Unit min, GLAY_Unit max) {
  GLAY_TableCellWidth * c = &l->columns.cells[l->cell++];
  c->min_content = glay_unit_max_of(glay_unit_sub(min, c->offsets, &l->clamped), glay_unit_zero());
  if (c->nowrap && c->size.kind == GLAY_TABLE_SIZE_LENGTH) {
    c->min_content = glay_unit_max_of(c->min_content, c->size.width);
  }
  c->max_content = glay_unit_max_of(glay_unit_sub(max, c->offsets, &l->clamped), c->min_content);
}

static GLAY_Result answer_measure(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_TableIntrinsic own;
  GLAY_Dependencies deps;
  GLAY_MeasureResult * out = NULL;
  GLAY_Result r = glay__table_columns_intrinsic(l->allocator, &l->columns, l->edges, &own, error);
  if (r != GLAY_OK) {
    return r;
  }
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
  if (!glay_box_anonymous(box) && !l->columns.collapsed &&
      glay__inline_padding_needs_basis(props, glay__block_style_of(box), &l->columns.flow)) {
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  }
  if (l->reads_environment) {
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  }
  if (l->reads_scrollport) {
    glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
  }
  if ((r = glay_measure_result_create(l->allocator, own.sizes.min_content, own.sizes.max_content, l->clamped, &deps, space, &out,
           error)) != GLAY_OK) {
    return r;
  }
  const GLAY_TableEdges edges = {l->columns.collapsed, l->edges, glay_unit_add(l->border.block_start, l->border.block_end, NULL)};
  glay__measure_result_set_table_automatic(out, own.automatic);
  glay__measure_result_set_table_edges(out, edges);
  glay_step_answer_measure(step, out);
  return GLAY_OK;
}

static bool collapsed(const GLAY_FlowProps * props, const GLAY_Box * box) {
  return box && glay__is_keyword(gmark_css_computed_root(glay__block_style_of(box), props->visibility), "collapse");
}

static const GMARK_CSS_Value * property_of(const GLAY_Box * box, GMARK_CSS_Property_Id property) {
  return gmark_css_computed_root(glay__block_style_of(box), property);
}

GLAY_TableCellAlign glay__table_cell_align(const GLAY_FlowProps * props, const GLAY_Box * cell, GLAY_AlignSafety * safety) {
  const GMARK_CSS_Value * v = glay_box_anonymous(cell) ? NULL : property_of(cell, props->align_content);
  GLAY_AlignPosition position = GLAY_ALIGN_NORMAL;
  bool last = false, baseline = false;
  *safety = GLAY_ALIGN_SAFE;
  if (glay_box_anonymous(cell)) {
    return GLAY_TABLE_ALIGN_BASELINE; /* neither property is inherited */
  }
  for (size_t i = 0; v && v->kind == GMARK_CSS_VAL_LIST && i < v->child_count; i++) {
    last = last || glay__is_keyword(&v->children[i], "last");
    baseline = baseline || glay__is_keyword(&v->children[i], "baseline");
  }
  baseline = baseline || glay__is_keyword(v, "baseline");
  if (!last) {
    glay__align_content(props, glay__block_style_of(cell), &position, safety);
  }
  if (position == GLAY_ALIGN_NORMAL) {
    /* `vertical-align` is a shorthand of two: `top` and `bottom` are of the one, `middle` of the other. */
    const GMARK_CSS_Value * shift = property_of(cell, props->baseline_shift);
    *safety = GLAY_ALIGN_SAFE;
    return glay__is_keyword(shift, "top")                                                   ? GLAY_TABLE_ALIGN_TOP
           : glay__is_keyword(shift, "bottom")                                              ? GLAY_TABLE_ALIGN_BOTTOM
           : glay__is_keyword(property_of(cell, props->alignment_baseline), "middle") ? GLAY_TABLE_ALIGN_MIDDLE
                                                                                            : GLAY_TABLE_ALIGN_BASELINE;
  }
  return baseline                         ? GLAY_TABLE_ALIGN_BASELINE
         : position == GLAY_ALIGN_CENTER ? GLAY_TABLE_ALIGN_MIDDLE
         : position == GLAY_ALIGN_END    ? GLAY_TABLE_ALIGN_BOTTOM
                                         : GLAY_TABLE_ALIGN_TOP;
}

/* The `height` of a cell, a row or a row group. `edges` is what of a length is a cell's padding and borders. */
static GLAY_Result read_height(const GLAY_FlowProps * props, GridLocal * l, const GLAY_Box * box, GLAY_Unit edges,
    GLAY_TableHeight * out, GLAY_Error * error) {
  memset(out, 0, sizeof *out);
  if (!box || glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  const GLAY_Result r = glay__table_read_value(glay__block_style_of(box), glay__axis_property(props, &l->columns.flow, false, 0),
      out, &l->clamped, error);
  if (r == GLAY_OK && glay__box_table(box)->part == GLAY_TABLE_BOX_CELL) {
    out->length = cell_border_box(props, l, box) ? glay_unit_max_of(out->length, edges)
                                                                     : glay_unit_add(out->length, edges, &l->clamped);
  }
  return r;
}

/* What a percentage of a cell's padding is of, the row: what the spacing at the two edges leaves of the table (the
   text and Firefox; Chromium takes the table itself). */
static GLAY_Unit row_width(GridLocal * l) {
  const GLAY_Unit spacing = l->columns.spacing;
  return glay_unit_max_of(glay_unit_sub(glay_unit_sub(l->content, spacing, &l->clamped), spacing, &l->clamped), glay_unit_zero());
}

/* A cell's padding, percentages of `basis`, and borders in the table's block axis: at each of its edges. Its layout has the same
   (block.c, of the space's `cell_borders` in the collapsed model). */
static GLAY_Result cell_edges(const GLAY_FlowProps * props, GridLocal * l, size_t cell, GLAY_Unit basis, GLAY_Unit * start,
    GLAY_Unit * end, GLAY_Error * error) {
  const GLAY_Box * box = l->columns.boxes.cells[cell];
  const GLAY_CellBorders borders = glay__table_cell_borders(&l->columns, cell);
  GLAY_Edges padding, border;
  GLAY_Result r;
  memset(&padding, 0, sizeof padding);
  memset(&border, 0, sizeof border);
  if (!glay_box_anonymous(box) && (r = glay__read_padding_border(props, glay__block_style_of(box), &l->columns.flow, basis,
                                       &padding, &border, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__take_cell_borders(&borders, &l->columns.flow, &border);
  *end = glay_unit_add(padding.block_end, border.block_end, &l->clamped);
  *start = glay_unit_add(padding.block_start, border.block_start, &l->clamped);
  return GLAY_OK;
}

/* What the rows, their groups and the cells ask of the heights, but for the cells' contents. */
static GLAY_Result read_heights(const GLAY_FlowProps * props, GridLocal * l, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < b->row_count; i++) {
    r = read_height(props, l, b->rows[i], glay_unit_zero(), &l->row_heights[i], error);
    l->groups[b->group_of_row[i]].rows++;
  }
  for (size_t i = 0; r == GLAY_OK && i < b->group_count; i++) {
    r = read_height(props, l, b->groups[i], glay_unit_zero(), &l->groups[i].specified, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < b->cell_count; i++) {
    GLAY_TableCellHeight * c = &l->cells[i];
    GLAY_AlignSafety safety;
    c->align = across(l, b->cells[i]) ? GLAY_TABLE_ALIGN_TOP : glay__table_cell_align(props, b->cells[i], &safety);
    c->empty = glay__table_cell_empty(b->cells[i]);
    if ((r = cell_edges(props, l, i, row_width(l), &c->content_start, &c->content_end, error)) != GLAY_OK) {
      break;
    }
    const GLAY_Unit edges = glay_unit_add(c->content_start, c->content_end, &l->clamped);
    if ((r = read_height(props, l, b->cells[i], edges, &c->specified, error)) == GLAY_OK && across(l, b->cells[i])) {
      /* Its own inline size was found while percentages of its padding were 0. */
      GLAY_Unit * length = &l->lengths[i];
      GLAY_Unit start, end;
      if ((r = cell_edges(props, l, i, glay_unit_zero(), &start, &end, error)) == GLAY_OK) {
        const GLAY_Unit without = glay_unit_add(start, end, &l->clamped);
        *length = c->specified.kind == GLAY_TABLE_SIZE_LENGTH && cell_border_box(props, l, b->cells[i])
            ? glay_unit_max_of(*length, edges)
            : glay_unit_add(*length, glay_unit_sub(edges, without, &l->clamped), &l->clamped);
      }
    }
  }
  return r;
}

static void * take(const GLAY_Allocator * a, size_t count, size_t size) {
  return a->calloc_fn(a->ctx, count ? count : 1, size);
}

/* The room that an `auto` height of the table is to fill, if any: its containing block says so of one that is absolutely
   positioned, or lies across it (block.c, glay__block_begin()). */
static const GLAY_Size * imposed_block(const GridLocal * l, const GLAY_ConstraintSpace * space) {
  return l->orthogonal ? &space->fixed_inline : &space->fixed_block;
}

/* Whether the table is a flex or grid item, whose container says its block size (GLAY_FlexBlock). */
static bool is_item(const GLAY_Box * box) {
  const GLAY_Box * wrapper = glay_box_parent(box);
  return glay__box_flex_container(glay_box_parent(wrapper)) && glay__box_out_of_flow(wrapper) == GLAY_IN_FLOW;
}

/* Whether the table's `height` lets percentages of its cells' heights be resolved: "a length or percentage", whatever that
   percentage is of. */
static GLAY_Result read_sized(const GLAY_FlowProps * props, GridLocal * l, const GLAY_ConstraintSpace * space, const GLAY_Box * box,
    GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_Result r = GLAY_OK;
  if (!glay_box_anonymous(box) && (r = glay__box_read_size(box, glay__block_style_of(box),
                                       glay__axis_property(props, &l->columns.flow, false, 0), &sv, error)) == GLAY_OK) {
    l->sized = sv.kind == GLAY_SV_LENGTH || glay__size_is_stretch(sv.kind) ||
        (imposed_block(l, space)->kind == GLAY_SIZE_DEFINITE && (sv.kind == GLAY_SV_AUTO || is_item(box)));
  }
  return r;
}

static GLAY_Result lines_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error);

/* The columns are known: place them. */
static GLAY_Result layout_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Size * given = l->orthogonal ? &space->fixed_block : &space->fixed_inline;
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const GLAY_Allocator * a = l->allocator;
  GLAY_Result r;
  if (given->kind != GLAY_SIZE_DEFINITE) {
    return fail(error, GLAY_ERR_INTERNAL, "A table was laid out without its used inline size");
  }
  l->content = glay_unit_max_of(glay_unit_sub(given->value, l->edges, &l->clamped), glay_unit_zero());
  l->start = glay_unit_add(l->border.block_start, l->padding.block_start, &l->clamped);
  if (!(l->cells = (GLAY_TableCellHeight *)take(a, b->cell_count, sizeof *l->cells)) ||
      !(l->group_first = (uint32_t *)take(a, b->group_count, sizeof *l->group_first)) ||
      !(l->held = (GLAY_LayoutResult **)take(a, b->cell_count, sizeof *l->held)) ||
      !(l->extents = (GLAY_Unit *)take(a, b->cell_count, sizeof *l->extents)) ||
      !(l->row_heights = (GLAY_TableHeight *)take(a, b->row_count, sizeof *l->row_heights)) ||
      !(l->rows = (GLAY_TableRowHeight *)take(a, b->row_count, sizeof *l->rows)) ||
      !(l->groups = (GLAY_TableRowGroup *)take(a, b->group_count, sizeof *l->groups))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
  }
  if ((r = glay__table_columns_place(a, &l->columns, l->content,
           glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), error)) != GLAY_OK ||
      (r = read_heights(props, l, error)) != GLAY_OK || (r = read_sized(props, l, space, glay_step_box(step), error)) != GLAY_OK) {
    return r;
  }
  if (l->orthogonal && glay_unit_cmp(space->table_step.content, glay_unit_zero()) < 0) {
    GLAY_Unit all = l->columns.spacing;
    for (uint32_t x = 0; x < l->columns.grid.columns; x++) {
      all = glay_unit_add(all, glay_unit_add(l->columns.widths[x], l->columns.spacing, &l->clamped), &l->clamped);
    }
    if (l->columns.grid.columns && glay_unit_cmp(all, l->content) > 0 &&
        (r = refuse(l, glay_step_box(step), "block-step-insert: a table whose columns have no less room", "7.Z9", error)) != GLAY_OK) {
      return r;
    }
  }
  for (size_t i = 1; i < b->group_count; i++) {
    l->group_first[i] = l->group_first[i - 1] + l->groups[i - 1].rows;
  }
  l->cell = 0;
  l->pass = CELL_LAID_OUT;
  return lines_begin(props, step, l, error);
}

/* Whether percentages in the cell are of the height its rows give it. */
static bool resolves(const GridLocal * l, size_t cell) {
  return l->sized || l->cells[cell].specified.kind == GLAY_TABLE_SIZE_LENGTH;
}

/* ---- the line grid ---- */

static GLAY_LogicalRect cell_rect(const GridLocal * l, size_t cell);

static GLAY_Result lines_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const size_t rows = l->columns.boxes.row_count;
  GridLines * g = &l->lines;
  g->props = props;
  g->grid = space->line_grid;
  /* As block_exclusion.c does: were it found out anew each time, tables in one another would be asked about each choice of what is round them. */
  g->bare = g->bare || (space->wrap && !g->parts && glay__box_excludes(glay_step_box(step)));
  g->wrap = g->bare ? NULL : space->wrap;
  g->part_count = rows + l->columns.boxes.group_count;
  g->fragments = space->fragmentainer.kind != GLAY_FRAGMENTATION_NONE;
  if ((!g->grid.active && !g->wrap && !g->parts) || !rows) {
    return GLAY_OK;
  }
  if (!g->rows && !(g->rows = (GridLineRow *)take(l->allocator, rows, sizeof *g->rows))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
  }
  g->rows[0].at = glay_unit_add(l->start, l->columns.row_spacing, &l->clamped);
  return GLAY_OK;
}

static bool wraps(const GridLocal * l) {
  return l->lines.wrap || l->lines.parts;
}

static GLAY_ContextFrame table_frame(GridLocal * l) {
  const GLAY_LogicalOffset origin = {glay_unit_zero(), glay_unit_zero()};
  return glay__context_frame(&l->columns.flow, origin, glay_unit_add(l->pass == CELL_LAID_OUT ? l->content : l->shown, l->edges, &l->clamped));
}

static void row_extent(GridLocal * l, GLAY_Unit * from, GLAY_Unit * width);

/* What is in part `part` (as GridLines::parts has them) wraps around, from the table's border box: what the table does, the exclusions of the
   row group, and those of the row. `placed`: the rows are where they will be, and not where they are thought to. Borrowed. */
static GLAY_Result part_wrap(GridLocal * l, size_t part, bool placed, GLAY_WrapContext ** out, GLAY_Error * error) {
  GridLines * g = &l->lines;
  const size_t rows = l->columns.boxes.row_count;
  const size_t chain[2] = {part < rows ? rows + l->columns.boxes.group_of_row[part] : part, part};
  *out = g->wrap;
  if (!g->parts) {
    return GLAY_OK;
  }
  if (!g->view_has || g->view_of != part) {
    const GLAY_ContextFrame frame = table_frame(l);
    GLAY_WrapContext * made = glay__wrap_ref(g->wrap);
    GLAY_LogicalRect at;
    row_extent(l, &at.offset.inline_offset, &at.size.inline_size);
    at.size.block_size = glay_unit_zero();
    for (size_t i = part < rows ? 0 : 1; i < 2; i++) {
      const size_t first = chain[i] < rows ? chain[i] : l->group_first[chain[i] - rows];
      GLAY_WrapContext * next = NULL;
      if (!g->parts[chain[i]].set.count) {
        continue;
      }
      /* (A group of no rows is being finished, or nothing is in it.) */
      at.offset.block_offset = chain[i] >= rows && !l->groups[chain[i] - rows].rows ? l->group.at.offset.block_offset
          : placed ? l->tracks[first].start : g->rows[first].at;
      const GLAY_ContextFrame own = glay__context_frame(&l->columns.flow, glay__context_from_box(&frame, at, &l->clamped).offset, at.size.inline_size);
      const GLAY_Result r = glay__wrap_set_context(g->props, &g->parts[chain[i]].set, &own, made, &next, error);
      glay__wrap_unref(made);
      if (r != GLAY_OK) {
        return r;
      }
      made = next;
    }
    glay__wrap_unref(g->view);
    g->view = made;
    g->view_of = part;
    g->view_has = true;
  }
  *out = g->view;
  return GLAY_OK;
}

/* What `box`, a cell or a positioned box in part `part`, wraps around with its border box at `rect` in the table's, a reference. */
static GLAY_Result box_wrap(GridLocal * l, const GLAY_Box * box, size_t part, bool placed, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out,
    GLAY_Error * error) {
  const GLAY_ContextFrame frame = table_frame(l);
  GLAY_WrapContext * wrap;
  const GLAY_Result r = part_wrap(l, part, placed, &wrap, error);
  *out = NULL;
  return r != GLAY_OK ? r : glay__wrap_into(l->allocator, l->lines.props, &frame, &l->columns.flow, box, wrap, rect, out, &l->clamped, error);
}

/* What the cell being laid out is told: its row's place is guessed with its first layout, and stays for the others. */
static GLAY_Result lines_tell(GridLocal * l, GLAY_ConstraintSpace * space, GLAY_Error * error) {
  GridLines * g = &l->lines;
  const uint32_t y = l->columns.grid.areas[l->cell].row;
  if (!g->grid.active && !wraps(l)) {
    return GLAY_OK;
  }
  for (; l->pass == CELL_LAID_OUT && g->row < y; g->row++) {
    const GridLineRow * w = &g->rows[g->row];
    const GLAY_Unit own = glay_unit_add(w->high, l->columns.row_spacing, &l->clamped);
    g->rows[g->row + 1].at = glay_unit_add(w->at, w->is < 0 ? w->step : w->is > 0 ? glay_unit_max_of(w->step, own) : own, &l->clamped);
  }
  space->line_grid = glay__line_grid_at(&g->grid, g->rows[y].at);
  if (g->once && !g->rounds) {
    return GLAY_OK; /* where it is "without a wrapping context" comes first */
  }
  if (wraps(l) && l->pass != CELL_LAID_OUT) {
    space->wrap = glay_layout_result_key(l->held[l->cell])->wrap; /* (which holds it until that is let go of, with its next layout) */
  }
  else if (wraps(l)) {
    const GLAY_TableArea * area = &l->columns.grid.areas[l->cell];
    GLAY_LogicalRect rect;
    if (g->was) {
      rect = g->was[l->cell];
    }
    else {
      /* (the rows have no heights yet) */
      glay__table_extent(l->columns.tracks, area->column, area->columns, l->columns.spacing, &rect.offset.inline_offset, &rect.size.inline_size);
      rect.size.block_size = glay_unit_zero();
    }
    rect.offset.block_offset = g->rows[y].at;
    glay__wrap_unref(g->told);
    g->told = NULL;
    const GLAY_Result r = box_wrap(l, l->columns.boxes.cells[l->cell], y, false, &rect, &g->told, error);
    space->wrap = g->told;
    return r;
  }
  return GLAY_OK;
}

/* The rows have their places: whether a cell that read the grid was told of another. */
static GLAY_Result lines_moved(GridLocal * l, bool * out, GLAY_Error * error) {
  GridLines * g = &l->lines;
  bool moved = false;
  for (size_t i = 0; wraps(l) && i < l->columns.grid.cells && !moved; i++) {
    if (l->held[i]) {
      const GLAY_LogicalRect rect = cell_rect(l, i);
      GLAY_WrapContext * now;
      const GLAY_Result r = box_wrap(l, l->columns.boxes.cells[i], l->columns.grid.areas[i].row, true, &rect, &now, error);
      moved = r == GLAY_OK && !glay__wrap_equal(now, glay_layout_result_key(l->held[i])->wrap);
      glay__wrap_unref(now);
      if (r != GLAY_OK) {
        return r;
      }
    }
  }
  for (size_t i = 0; g->grid.active && g->reads && i < l->columns.grid.cells && !moved; i++) {
    if (l->held[i] && glay_deps_has(glay_layout_result_deps(l->held[i]), GLAY_FIELD_LINE_GRID)) {
      const GLAY_LineGrid at = glay__line_grid_at(&g->grid, cell_rect(l, i).offset.block_offset);
      moved = glay_unit_cmp(at.offset, glay_layout_result_key(l->held[i])->line_grid.offset) != 0;
    }
  }
  *out = moved;
  return GLAY_OK;
}

/* Whether every cell is where it was in the time that was kept. */
static bool lines_same(const GridLocal * l) {
  for (size_t i = 0; l->lines.kept && i < l->columns.grid.cells; i++) {
    const GLAY_LogicalRect now = cell_rect(l, i), * was = &l->lines.kept[i];
    if (glay_unit_cmp(now.offset.inline_offset, was->offset.inline_offset) != 0 || glay_unit_cmp(now.offset.block_offset, was->offset.block_offset) != 0 ||
        glay_unit_cmp(now.size.inline_size, was->size.inline_size) != 0 || glay_unit_cmp(now.size.block_size, was->size.block_size) != 0) {
      return false;
    }
  }
  return l->lines.kept;
}

/* Start again, with the rows' places as they were found; `once`: with nothing round the cells, to find where they are then, for one more time. */
static GLAY_Result lines_again(GLAY_ModeStep * step, const GLAY_BlockModeData * data, GridLocal ** local, bool once, GLAY_Error * error) {
  GridLocal * l = *local, * next;
  const GLAY_Allocator * a = l->allocator;
  GLAY_Result r;
  if ((r = glay__line_grid_again(data->inl, glay_step_limits(step), l->lines.rounds, error)) != GLAY_OK) {
    return r;
  }
  if (wraps(l) && !l->lines.was &&
      !(l->lines.was = (GLAY_LogicalRect *)take(a, l->columns.grid.cells, sizeof *l->lines.was))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
  }
  for (size_t i = 0; wraps(l) && i < l->columns.grid.cells; i++) {
    l->lines.was[i] = cell_rect(l, i);
  }
  if (wraps(l) && !once && glay__round_kept(l->lines.rounds + 1)) {
    if (!l->lines.kept && !(l->lines.kept = (GLAY_LogicalRect *)take(a, l->columns.grid.cells, sizeof *l->lines.kept))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
    }
    memcpy(l->lines.kept, l->lines.was, l->columns.grid.cells * sizeof *l->lines.kept);
  }
  if (!(next = (GridLocal *)a->calloc_fn(a->ctx, 1, sizeof *next))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
  }
  next->allocator = a;
  next->quirks = l->quirks;
  next->lines.kept = l->lines.kept;
  l->lines.kept = NULL;
  next->lines.once = l->lines.once || once;
  next->lines.bare = l->lines.bare;
  next->lines.parts = l->lines.parts;
  next->lines.part_count = l->lines.part_count;
  l->lines.parts = NULL;
  if (!once) {
    next->lines.was = l->lines.was;
    l->lines.was = NULL;
    next->lines.rounds = l->lines.rounds + 1;
  }
  next->lines.rows = l->lines.rows;
  l->lines.rows = NULL;
  if (once) {
    memset(next->lines.rows, 0, l->columns.boxes.row_count * sizeof *next->lines.rows);
  }
  for (size_t y = 0; !once && y < l->columns.boxes.row_count; y++) {
    GridLineRow * w = &next->lines.rows[y];
    if (y + 1 < l->columns.boxes.row_count) {
      w->step = glay_unit_sub(l->tracks[y + 1].start, l->tracks[y].start, &next->clamped);
      w->is = glay_unit_cmp(w->step, glay_unit_add(w->high, l->columns.row_spacing, &next->clamped));
    }
    w->high = glay_unit_zero();
  }
  grid_free(a, l);
  *local = next;
  return grid_begin(data->props, step, next, error);
}

/* Whether the table is to be laid out again for exclusions of its rows and row groups: some were found, or it was laid out without what is
   round it, as it had some before, and has none now. */
static bool parts_wanted(const GridLocal * l) {
  return l->lines.found || (l->lines.bare && !l->lines.parts);
}

static GLAY_Result parts_again(GLAY_ModeStep * step, const GLAY_BlockModeData * data, GridLocal ** local, GLAY_Error * error) {
  GridLocal * l = *local, * next;
  const GLAY_Allocator * a = l->allocator;
  glay__box_note_excludes(glay_step_box(step), l->lines.found);
  if (!(next = (GridLocal *)a->calloc_fn(a->ctx, 1, sizeof *next))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
  }
  next->allocator = a;
  next->quirks = l->quirks;
  if (l->lines.found) {
    next->lines.parts = l->lines.found;
    next->lines.part_count = l->lines.part_count;
    l->lines.found = NULL;
  }
  grid_free(a, l);
  *local = next;
  return grid_begin(data->props, step, next, error);
}

static GLAY_Result ask_layout(GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()}, zero = {GLAY_SIZE_DEFINITE, glay_unit_zero()};
  const GLAY_TableArea * at = &l->columns.grid.areas[l->cell];
  const GLAY_Box * box = l->columns.boxes.cells[l->cell];
  const bool turned = across(l, box);
  GLAY_ConstraintSpace * sp = &l->child_space;
  GLAY_Unit start, width;
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &start, &width);
  glay__child_space(&l->columns.flow, row_width(l), l->pass == CELL_LAID_OUT && resolves(l, l->cell) ? &zero : &indefinite,
      &indefinite, width, glay_step_space(step)->environment, &l->scrollport, sp);
  if (l->pass != CELL_LAID_OUT) {
    sp->fixed_block.kind = GLAY_SIZE_DEFINITE;
    sp->fixed_block.value = l->extents[l->cell];
    if (l->pass == CELL_STRETCHED && l->cells[l->cell].align == GLAY_TABLE_ALIGN_BASELINE && !l->cells[l->cell].empty) {
      sp->baseline_shim.start = glay_unit_max_of(l->rows[at->row].baseline, glay_unit_zero());
    }
    sp->flex_block = turned || resolves(l, l->cell) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE;
  }
  else if (turned) {
    sp->fixed_block.kind = GLAY_SIZE_DEFINITE;
    sp->fixed_block.value = l->lengths[l->cell];
  }
  else {
    sp->flex_block = GLAY_FLEX_BLOCK_CONTENT;
  }
  sp->cell_borders = glay__table_cell_borders(&l->columns, l->cell);
  sp->character_axis = glay__table_character_axis(&l->columns, l->cell);
  const GLAY_Result r = lines_tell(l, sp, error);
  if (r == GLAY_OK) {
    *glay_step_state(step) = l->pass;
    glay_step_layout(step, box, sp);
  }
  return r;
}

/* A cell's layout: the first gives its height, and the first two its baseline. */
static void take_cell(GridLocal * l, const GLAY_LayoutResult * res) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  GLAY_TableCellHeight * c = &l->cells[l->cell];
  absorb(l, glay_layout_result_deps(res));
  const GLAY_Baselines baselines = glay_fragment_baselines(f);
  if (l->pass == CELL_LAID_OUT) {
    c->height = glay_fragment_size_in(f, &l->columns.flow).block_size;
    c->content_end = glay_unit_sub(c->height, c->content_end, &l->clamped); /* (it was the edges after it until now) */
    c->baseline = c->content_end;
    if (l->lines.rows && l->columns.grid.areas[l->cell].rows == 1) {
      GridLineRow * w = &l->lines.rows[l->columns.grid.areas[l->cell].row];
      w->high = glay_unit_max_of(w->high, c->height);
    }
  }
  if (l->pass != CELL_STRETCHED && c->align == GLAY_TABLE_ALIGN_BASELINE && !c->empty && baselines.has_first) {
    c->baseline = baselines.first;
  }
  glay_layout_result_unref(l->held[l->cell]);
  l->held[l->cell++] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
}

/* Whether percentages in the cell are of the height its rows give it, and it is not one that keeps its first layout. */
static bool resolved(const GridLocal * l, size_t cell) {
  const GLAY_TableCellHeight * c = &l->cells[cell];
  return !across(l, l->columns.boxes.cells[cell]) && resolves(l, cell) &&
         (c->specified.kind != GLAY_TABLE_SIZE_AUTO || glay_unit_cmp(l->extents[cell], c->height) != 0);
}

/* Whether collapsed rows and columns have left the cell another size than it was laid out in. */
static bool reduced(const GridLocal * l, size_t cell) {
  const GLAY_LogicalSize size = glay_fragment_size_in(glay_layout_result_fragment(l->held[cell]), &l->columns.flow);
  const GLAY_TableArea * at = &l->columns.grid.areas[cell];
  GLAY_Unit start, width;
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &start, &width);
  return glay_unit_cmp(size.inline_size, width) != 0 || glay_unit_cmp(size.block_size, l->extents[cell]) != 0;
}

/* Whether the cell is to be laid out in this pass. */
static bool again(const GridLocal * l, size_t cell) {
  const GLAY_TableCellHeight * c = &l->cells[cell];
  const bool baseline = c->align == GLAY_TABLE_ALIGN_BASELINE && !c->empty;
  if (l->pass == CELL_LAID_OUT) {
    return true;
  }
  if (l->pass == CELL_LEVELED) {
    return baseline && resolved(l, cell);
  }
  return reduced(l, cell) || (!baseline && resolved(l, cell)) ||
         (!across(l, l->columns.boxes.cells[cell]) &&
             glay_unit_cmp(glay__table_cell_shift(c, &l->rows[l->columns.grid.areas[cell].row], l->extents[cell]), glay_unit_zero()) != 0);
}

/* The block size of the table's content box, by its `height`, `min-height`, `max-height` and `aspect-ratio`, where its rows
   and the spacing take `natural`: at least that. */
static GLAY_Result used_block(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Unit natural, GLAY_Unit * out,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Box * box = glay_step_box(step);
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const GMARK_CSS_Flow * flow = &l->columns.flow;
  const GLAY_Size * percent = l->orthogonal ? &space->percent_inline : &space->percent_block;
  const GLAY_Size * available = l->orthogonal ? &space->available_inline : &space->available_block;
  const GLAY_Size * imposed = imposed_block(l, space);
  bool fills = false;
  GLAY_Size rooms[3] = {*available, *available, *available};
  const GLAY_Unit pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : glay_unit_zero();
  const GLAY_Unit * basis = percent->kind == GLAY_SIZE_DEFINITE ? &percent->value : NULL;
  const GLAY_Unit * limit_basis = basis;
  /* (Without what a step adds, which goes on top of any size.) */
  const GLAY_Unit edges = glay_unit_sub(glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
      glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped),
      glay_unit_add(space->table_step.block_start, space->table_step.block_end, &l->clamped), &l->clamped);
  GLAY_Unit v[3], margins = glay_unit_zero();
  bool is[3], bb;
  GLAY_SizeValue sv[3];
  GLAY_Margin ms, me, bs, be;
  GLAY_Result r;
  *out = natural;
  if (glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  if (collapses(l)) {
    *out = glay_unit_zero();
    l->specified = (GLAY_Size){GLAY_SIZE_DEFINITE, *out};
    return GLAY_OK;
  }
  if (is_item(box) && space->flex_block != GLAY_FLEX_BLOCK_STRETCH) {
    if (space->flex_block == GLAY_FLEX_BLOCK_CONTENT) {
      return GLAY_OK; /* (its content's: its own sizes are left aside) */
    }
    if (imposed->kind == GLAY_SIZE_DEFINITE) {
      /* Its container has held it to its limits already (CSS Flexbox 1, 9.8). */
      *out = glay_unit_max_of(glay_unit_sub(imposed->value, edges, &l->clamped), natural);
      l->specified = (GLAY_Size){space->flex_block == GLAY_FLEX_BLOCK_NONE ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE, *out};
      return GLAY_OK;
    }
  }
  bb = glay__border_box(props, style);
  for (int i = 0; i < 3; i++) {
    if ((r = glay__box_read_size(box, style, glay__axis_property(props, flow, false, i), &sv[i], error)) != GLAY_OK) {
      return r;
    }
    if (i == 0 && sv[0].kind == GLAY_SV_AUTO && !sv[0].calc && is_item(box) && space->flex_block == GLAY_FLEX_BLOCK_STRETCH) {
      sv[0].kind = GLAY_SV_STRETCH;
    }
    else if (i == 0 && sv[0].kind == GLAY_SV_AUTO && imposed->kind == GLAY_SIZE_DEFINITE) {
      memset(&sv[0], 0, sizeof sv[0]);
      sv[0].kind = GLAY_SV_STRETCH;
      fills = true;
    }
    if (glay__size_is_stretch(sv[i].kind)) {
      if ((r = glay__box_read_margins(props, box, style, flow, pbasis, &ms, &me, &bs, &be, &l->clamped, error)) != GLAY_OK) {
        return r;
      }
      margins = glay_unit_add(bs.value, be.value, &l->clamped);
      rooms[i] = i == 0 && fills ? *imposed
          : glay__stretch_room(available, flow, false, bs.value, be.value, space->stretch_joined, &l->clamped);
      l->reads_available = true;
    }
  }
  if (l->quirks && !glay__block_needs_basis(&sv[0]) && !glay__box_abspos(glay_box_parent(box))) {
    /* As block.c has it for any box: `min-height` and `max-height` are of the containing block, whatever a percentage height
       would be of by the quirk, but where the `height` is such a percentage. */
    bool filled = false;
    if ((r = glay__block_in_filled(glay_box_parent(box), &filled, error)) != GLAY_OK) {
      return r;
    }
    limit_basis = available->kind == GLAY_SIZE_DEFINITE && !filled ? &available->value : NULL;
    l->reads_available = true;
  }
  for (int i = 0; i < 3; i++) {
    bool content = false; /* a content keyword: the rows' height, which is the least anyway */
    if ((r = (i == 1 ? glay__block_axis_min : glay__block_axis)(&sv[i], i ? limit_basis : basis, rooms[i].kind == GLAY_SIZE_DEFINITE ? &rooms[i].value : NULL, margins, bb, edges,
             &v[i], &is[i], i ? &content : NULL, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  GLAY_Ratio ratio;
  bool ratio_border = false;
  if (!is[0] && glay__aspect_ratio(props, style, flow, &ratio, &ratio_border)) {
    const GLAY_Unit through = glay_unit_mul_div(ratio_border ? glay_unit_add(l->content, l->edges, &l->clamped) : l->content, ratio.h,
        ratio.w, GLAY_ROUND_ZERO, &l->clamped);
    v[0] = ratio_border ? glay_unit_sub(through, edges, &l->clamped) : through;
    is[0] = true;
  }
  if (is[0]) {
    *out = v[0];
  }
  if (is[2]) {
    *out = glay_unit_min_of(*out, v[2]);
  }
  l->specified = (GLAY_Size){is[0] ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE, *out};
  if (is[1]) {
    *out = glay_unit_max_of(*out, v[1]);
  }
  *out = glay_unit_max_of(*out, natural);
  return GLAY_OK;
}

/* What `box-snap` makes row `y` taller by, which would end at `end`: "To snap a before edge on a table row or row group, the preceding
   row's height is increased. To snap an after edge on a table row or row group, the affected row's height is increased", but for the edges
   that are the table's. The edge that comes last is on the grid, where the spacing between two is not of its lines. */
static GLAY_Unit row_added(const GLAY_FlowProps * props, GridLocal * l, uint32_t y, GLAY_Unit end, GLAY_Unit spacing) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const GLAY_LineGrid * grid = &l->lines.grid;
  uint32_t next = y + 1;
  GLAY_Unit by;
  while (next < b->row_count && (collapsed(props, b->rows[next]) || collapsed(props, b->groups[b->group_of_row[next]]))) {
    next++;
  }
  if (next >= b->row_count || !grid->active || collapsed(props, b->rows[y]) || collapsed(props, b->groups[b->group_of_row[y]])) {
    return glay_unit_zero();
  }
  l->lines.reads = true;
  by = glay__line_grid_edge(props, b->rows[y], grid, true, end);
  if (b->group_of_row[next] != b->group_of_row[y] && glay_unit_cmp(by, glay_unit_zero()) == 0) {
    by = glay__line_grid_edge(props, b->groups[b->group_of_row[y]], grid, true, end);
  }
  end = glay_unit_add(glay_unit_add(end, by, &l->clamped), spacing, &l->clamped);
  GLAY_Unit more = glay__line_grid_edge(props, b->rows[next], grid, false, end);
  if (b->group_of_row[next] != b->group_of_row[y] && glay_unit_cmp(more, glay_unit_zero()) == 0) {
    more = glay__line_grid_edge(props, b->groups[b->group_of_row[next]], grid, false, end);
  }
  return glay_unit_add(by, more, &l->clamped);
}

/* The rows have their heights, but for their edges that are to be on the line grid. */
static GLAY_Result rows_snap(const GLAY_FlowProps * props, GridLocal * l, GLAY_Unit spacing, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  GLAY_Unit at = glay_unit_add(l->start, spacing, &l->clamped);
  for (uint32_t y = 0; l->lines.grid.active && y < b->row_count; y++) {
    GLAY_Unit added;
    if (collapsed(props, b->rows[y]) || collapsed(props, b->groups[b->group_of_row[y]])) {
      continue; /* what follows is where it was */
    }
    at = glay_unit_add(at, l->rows[y].height, &l->clamped);
    added = row_added(props, l, y, at, spacing);
    at = glay_unit_add(glay_unit_add(at, added, &l->clamped), spacing, &l->clamped);
    if (glay_unit_cmp(added, glay_unit_zero()) == 0) {
      continue;
    }
    if (!l->snapped && !(l->snapped = (GLAY_Unit *)take(l->allocator, b->row_count, sizeof *l->snapped))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
    }
    l->snapped[y] = added;
    l->rows[y].height = glay_unit_add(l->rows[y].height, added, &l->clamped);
    l->block = glay_unit_add(l->block, added, &l->clamped);
  }
  return GLAY_OK;
}

/* Every cell has been laid out once: the heights of the rows, and where they lie. */
static GLAY_Result place_rows(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_TableGrid * grid = &l->columns.grid;
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Unit spacing = grid->columns ? l->columns.row_spacing : glay_unit_zero();
  const GLAY_TableHeightInput in = {.grid = grid, .cells = l->cells, .rows = l->row_heights, .groups = l->groups,
      .group_count = l->columns.boxes.group_count, .spacing = l->columns.row_spacing, .max_steps = glay_step_limits(step)->max_table_steps};
  GLAY_Unit * heights;
  GLAY_Unit natural = glay_unit_zero();
  GLAY_Result r;
  if (!(heights = (GLAY_Unit *)take(a, (size_t)grid->rows + 1, sizeof *heights))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
  }
  if (!(l->tracks = (GLAY_TableTrack *)take(a, (size_t)grid->rows + 1, sizeof *l->tracks))) {
    a->free_fn(a->ctx, heights);
    return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
  }
  r = glay__table_row_heights(a, &in, l->rows, NULL, error);
  for (uint32_t y = 0; r == GLAY_OK && y < grid->rows; y++) {
    natural = glay_unit_add(natural, glay_unit_add(l->rows[y].height, spacing, &l->clamped), &l->clamped);
  }
  if (r == GLAY_OK && grid->rows) {
    natural = glay_unit_add(natural, spacing, &l->clamped);
  }
  if (r == GLAY_OK && (r = used_block(props, step, l, natural, &l->block, error)) == GLAY_OK && !collapses(l) && !l->orthogonal) {
    l->block = glay_unit_max_of(glay_unit_add(l->block, glay_step_space(step)->table_step.content, &l->clamped), natural);
  }
  if (r == GLAY_OK && grid->rows) {
    if (glay_unit_cmp(l->block, natural) > 0) {
      glay__table_share_height(&in, l->block, l->rows);
    }
    r = rows_snap(props, l, spacing, error);
    for (uint32_t y = 0; y < grid->rows; y++) {
      heights[y] = l->rows[y].height;
    }
    (void)glay__table_place(heights, grid->rows, l->start, spacing, l->tracks);
    for (size_t i = 0; i < grid->cells; i++) {
      GLAY_Unit start;
      glay__table_extent(l->tracks, grid->areas[i].row, grid->areas[i].rows, spacing, &start, &l->extents[i]);
    }
  }
  a->free_fn(a->ctx, heights);
  return r;
}

/* The rows of a table without columns lie one at the other, though their spacing is not theirs to share (Chromium). */
static GLAY_Unit row_spacing(const GridLocal * l) {
  return l->columns.grid.columns ? l->columns.row_spacing : glay_unit_zero();
}

static GLAY_LogicalRect cell_rect(const GridLocal * l, size_t cell) {
  const GLAY_TableArea * at = &l->columns.grid.areas[cell];
  GLAY_LogicalRect r;
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &r.offset.inline_offset, &r.size.inline_size);
  if (l->brk.on) {
    /* From its row's start, or where the rows here start, to the end of its last row here. */
    const bool again = is_again(l, at->row);
    const uint32_t end = again || at->row + at->rows < l->brk.end ? at->row + at->rows : l->brk.end;
    r.offset.block_offset = !again && at->row < l->brk.first ? l->brk.body : track(l, at->row)->start;
    r.size.block_size = (again || end > l->brk.first) && !l->record->whole.tracks[at->row].collapsed
        ? glay_unit_max_of(glay_unit_sub(glay_unit_add(track(l, end - 1)->start, track(l, end - 1)->size, NULL), r.offset.block_offset, NULL), glay_unit_zero())
        : glay_unit_zero();
    return r;
  }
  glay__table_extent(l->tracks, at->row, at->rows, row_spacing(l), &r.offset.block_offset, &r.size.block_size);
  if (track(l, at->row)->collapsed) {
    r.size.block_size = glay_unit_zero(); /* with its row, whatever others it spans (both browsers) */
  }
  return r;
}

/* Place `count` tracks again, some of them collapsed: whether, and in `*lost` by how much they are shorter together. */
static bool close_up(GridLocal * l, const GLAY_Unit * sizes, uint32_t count, GLAY_Unit spacing, GLAY_TableTrack * tracks, GLAY_Unit * lost) {
  bool any = false;
  GLAY_Unit start, all;
  for (uint32_t i = 0; i < count; i++) {
    any = any || tracks[i].collapsed;
  }
  if (any) {
    start = tracks[0].start;
    all = glay_unit_add(glay_unit_add(tracks[count - 1].start, tracks[count - 1].size, &l->clamped), spacing, &l->clamped);
    *lost = glay_unit_sub(all, glay__table_place(sizes, count, glay_unit_sub(start, spacing, &l->clamped), spacing, tracks), &l->clamped);
  }
  return any;
}

/* Whether nothing of a cell is drawn, nor counts in what can be scrolled to: it begins in a collapsed row, or all its columns
   are collapsed (both browsers, whatever its own `visibility` is). One that spans on into others is drawn whole. */
static bool vanished(const GridLocal * l, size_t cell) {
  const GLAY_TableArea * at = &l->columns.grid.areas[cell];
  uint32_t x = at->column;
  while (x < at->column + at->columns && l->columns.tracks[x].collapsed) {
    x++;
  }
  return (l->brk.on ? l->record->whole.tracks : l->tracks)[at->row].collapsed || (at->columns && x == at->column + at->columns);
}

/* Take the rows and columns that are `visibility: collapse`, or in a group that is, out of the table. The others are sized
   as if they were there (CSS 2, 17.5.5); a cell that spans some of them is laid out again in what is left of it. The table
   stays as wide as its `captions` need it (CSS Tables 3, CAPMIN), with nothing after its last column (Chromium). */
static GLAY_Result collapse(const GLAY_FlowProps * props, GridLocal * l, GLAY_Unit captions, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const GLAY_TableGrid * g = &l->columns.grid;
  const GLAY_Allocator * a = l->allocator;
  GLAY_Unit lost = glay_unit_zero();
  uint32_t y = 0;
  for (size_t i = 0; i < b->group_count; i++) {
    const bool group = collapsed(props, b->groups[i]);
    for (const uint32_t end = y + l->groups[i].rows; y < end; y++) {
      l->tracks[y].collapsed = group || collapsed(props, b->rows[y]);
    }
  }
  for (uint32_t x = 0; x < g->columns; x++) {
    if (g->column_box[x] != GLAY_TABLE_NONE) {
      const GLAY_Box * box = b->columns[g->column_box[x]], * group = glay_box_parent(box);
      l->columns.tracks[x].collapsed = collapsed(props, box) ||
          (group && glay__box_table(group)->part == GLAY_TABLE_BOX_COLUMN_GROUP && collapsed(props, group));
    }
  }
  l->shown = l->content;
  if (close_up(l, l->columns.widths, g->columns, l->columns.spacing, l->columns.tracks, &lost)) {
    l->shown = glay_unit_max_of(glay_unit_sub(l->content, lost, &l->clamped), glay_unit_zero());
    l->shown = glay_unit_max_of(l->shown, glay_unit_sub(captions, l->edges, &l->clamped));
    l->reads_captions = true;
  }
  if (g->rows) {
    GLAY_Unit * heights = (GLAY_Unit *)take(a, g->rows, sizeof *heights);
    if (!heights) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
    }
    for (y = 0; y < g->rows; y++) {
      heights[y] = l->rows[y].height;
    }
    if (close_up(l, heights, g->rows, row_spacing(l), l->tracks, &lost)) {
      l->block = glay_unit_max_of(glay_unit_sub(l->block, lost, &l->clamped), glay_unit_zero());
    }
    a->free_fn(a->ctx, heights);
  }
  for (size_t i = 0; i < g->cells; i++) {
    l->extents[i] = cell_rect(l, i).size.block_size;
  }
  return GLAY_OK;
}

/* ---- the fragments ---- */

/* Where a part lies, in the grid's border box. */
static GLAY_LogicalRect lies(GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_Unit inline_size, GLAY_Unit block_size) {
  const GLAY_LogicalRect r = {{inline_start, block_start}, {inline_size, block_size}};
  return r;
}

/* All the columns, or all the rows, together. */
static void whole(const GLAY_TableTrack * tracks, uint32_t count, GLAY_Unit spacing, GLAY_Unit start, GLAY_Unit * from, GLAY_Unit * size) {
  *from = start;
  *size = glay_unit_zero();
  if (count) {
    glay__table_extent(tracks, 0, count, spacing, from, size);
  }
}

static GLAY_Unit content_start(GridLocal * l) {
  return glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped);
}

/* Where every row lies in the inline axis: over the columns, and over the content box where there are none. */
static void row_extent(GridLocal * l, GLAY_Unit * from, GLAY_Unit * width) {
  whole(l->columns.tracks, l->columns.grid.columns, l->columns.spacing, content_start(l), from, width);
  if (!l->columns.grid.columns) {
    *width = l->shown;
  }
  else if (l->reads_captions) {
    /* (in all of a table that its captions hold wider than its columns, too) */
    const GLAY_Unit around = glay_unit_add(l->columns.spacing, l->columns.spacing, &l->clamped);
    *width = glay_unit_max_of(*width, glay_unit_sub(l->shown, around, &l->clamped));
  }
}

static GLAY_Result part_begin(GridLocal * l, const GLAY_Box * box, GLAY_LogicalRect at, Part * p, GLAY_Error * error) {
  const GLAY_Result r = glay_fragment_builder_create(l->allocator, box, &l->columns.flow, &p->builder, error);
  p->at = at;
  return r != GLAY_OK ? r : glay_fragment_builder_set_size(p->builder, at.size, error);
}

/* Put a part or a cell, which lies at `at` in the grid, in the part `in`. */
static GLAY_Result put(const GLAY_FlowProps * props, GridLocal * l, Part * in, const GLAY_LayoutResult * res, GLAY_LogicalRect at,
    GLAY_Error * error) {
  GLAY_Fragment * f = (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res));
  const GLAY_Box * box = glay_fragment_box(f);
  GLAY_LogicalOffset offset = {glay_unit_sub(at.offset.inline_offset, in->at.offset.inline_offset, &l->clamped),
      glay_unit_sub(at.offset.block_offset, in->at.offset.block_offset, &l->clamped)};
  GLAY_Unit inset[4];
  unsigned sides = 0;
  GLAY_Result r;
  if (!glay_box_anonymous(box)) {
    if ((r = glay__relative_offset(props, glay__block_style_of(box), &in->basis, &offset, &l->clamped, error)) != GLAY_OK ||
        (r = glay__used_relative_insets(props, glay__block_style_of(box), &in->basis, &sides, inset, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = glay__oof_take(l->allocator, &in->oof, res, &l->columns.flow, glay__fragment_builder_child_count(in->builder), &l->clamped,
           error)) != GLAY_OK) {
    return r;
  }
  const size_t index = glay__fragment_builder_child_count(in->builder);
  if ((r = glay_fragment_builder_add_child(in->builder, f, offset, error)) == GLAY_OK && sides) {
    glay__fragment_builder_set_child_insets(in->builder, index, sides, inset);
  }
  if (r == GLAY_OK && !glay_box_anonymous(box)) {
    r = glay__mark_sticky(props, l->allocator, glay__block_style_of(box), &l->columns.flow, in->basis.inline_size, false, in->builder,
        index, NULL, &l->clamped, error);
  }
  return r;
}

static GLAY_Result oof_refuse(void * user, const GLAY_Box * box, const char * feature, const char * step, GLAY_Error * error) {
  return refuse((GridLocal *)user, box, feature, step, error);
}

static void oof_absorb(void * user, const GLAY_Dependencies * deps) {
  absorb((GridLocal *)user, deps);
}

/* Which of GridLines::parts is being finished. */
static size_t part_at(const GridLocal * l) {
  return l->row.builder ? l->row_at : l->columns.boxes.row_count + l->group_at;
}

/* What a laid out box could not do, and whether it met a limit of the numbers. */
static GLAY_Result take_result(GridLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r = GLAY_OK;
  l->clamped = l->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
  for (size_t i = 0; r == GLAY_OK && i < o->refusal_count; i++) {
    r = refuse(l, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error);
  }
  return r == GLAY_OK ? glay__placed_join(l->allocator, &l->placed_boxes, o->placed, NULL, error) : r;
}

/* How far down positioned box `res`, the last child of the part that contains it, reaches. Where a break divides the table it is
   of a repeated header or footer, each copy of which has all of it (Chromium): no break divides it. */
static void oof_reach(GridLocal * l, const GLAY_LayoutResult * res) {
  const Part * p = l->solving_part;
  GLAY_LogicalOffset from;
  if (l->solving_kind == GLAY_FRAGMENTATION_NONE) {
    return;
  }
  (void)glay__fragment_builder_child(p->builder, glay__fragment_builder_child_count(p->builder) - 1, &from);
  const GLAY_Unit top = glay_unit_add(p->at.offset.block_offset, from.block_offset, &l->clamped);
  const GLAY_Unit low = glay_unit_add(top, glay_fragment_size_in(glay_layout_result_fragment(res), &l->columns.flow).block_size, &l->clamped);
  l->brk.reach = glay_unit_max_of(l->brk.reach, glay_unit_max_of(top, low));
}

static GLAY_Result oof_took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  GridLocal * l = (GridLocal *)user;
  GridLines * g = &l->lines;
  const Part * p = l->row.builder ? &l->row : &l->group;
  GLAY_ExclusionSide side;
  GLAY_Result r = take_result(l, res, error);
  if (r == GLAY_OK) {
    oof_reach(l, res);
  }
  if (r != GLAY_OK || g->parts || !glay__wrap_flow(l->solve.props, e->box, &side)) {
    return r;
  }
  /* A header or a footer that is repeated: a later piece of the table is laid out from what was recorded, which has none of this. */
  if (g->fragments || !g->part_count) {
    return oof_refuse(user, e->box, "an exclusion of a table row where a break may divide it", "7.Z9", error);
  }
  if (!g->found && !(g->found = (GridExclusions *)take(l->allocator, g->part_count, sizeof *g->found))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the exclusions in a table");
  }
  return glay__wrap_set_note(l->allocator, l->solve.props, &g->found[part_at(l)].set, e->box, NULL, res,
      glay__fragment_builder_child_count(p->builder) - 1, error);
}

/* The exclusions that part `p` was found to contain, as those the table is laid out again with: they take what is in it, and it goes on with
   the same. */
static GLAY_Result exclusions_ready(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GridLocal * l, Part * p, const GLAY_Box * box,
    GLAY_Error * error) {
  GridExclusions * e = &l->lines.found[part_at(l)];
  GLAY_FragmentBuilder * same = NULL;
  GLAY_WrapHolder h;
  GLAY_Result r = glay_fragment_builder_create(l->allocator, box, &l->columns.flow, &same, error);
  if (r == GLAY_OK) {
    r = glay_fragment_builder_set_size(same, p->at.size, error);
  }
  for (size_t i = 0; r == GLAY_OK && i < glay__fragment_builder_child_count(p->builder); i++) {
    r = glay__fragment_builder_copy_child(same, p->builder, i, error);
  }
  if (r == GLAY_OK) {
    memset(&h, 0, sizeof h);
    h.props = data->props;
    h.tree = data->inl ? data->inl->tree : NULL;
    h.limits = glay_step_limits(step);
    h.box = box;
    h.flow = l->columns.flow;
    h.cb_inline = p->at.size.inline_size;
    h.clamped = &l->clamped;
    r = glay__wrap_set_ready(&e->set, &h, &p->builder, &e->lacks, error);
    if (!p->builder) {
      p->builder = same;
      return r;
    }
  }
  if (same) {
    glay_fragment_builder_discard(same);
  }
  return r;
}

/* An exclusion of part `p` laid out, `res`: in its place, with what it says and what escapes it. */
static GLAY_Result exclusion_settled(GridLocal * l, Part * p, const GLAY_WrapSet * set, const GLAY_WrapItem * it, const GLAY_LayoutResult * res,
    GLAY_Error * error) {
  const size_t had = p->oof.count;
  GLAY_Result r;
  absorb(l, glay_layout_result_deps(res));
  if ((r = take_result(l, res, error)) != GLAY_OK) {
    return r;
  }
  if (res != it->res) {
    glay__fragment_builder_replace_child(p->builder, it->placed, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)));
  }
  r = glay__oof_take(l->allocator, &p->oof, res, &l->columns.flow, it->placed, &l->clamped, error);
  glay__wrap_set_have(set, &p->oof, had);
  return r;
}

/* The exclusions of part `p` where they were, those that others are painted over laid out round these. `*waiting`: for one's layout. */
static GLAY_Result exclusions_settle(GLAY_ModeStep * step, GridLocal * l, Part * p, bool * waiting, GLAY_Error * error) {
  GridLines * g = &l->lines;
  GridExclusions * e = &g->parts[part_at(l)];
  GLAY_WrapContext * wrap;
  GLAY_Result r;
  if (g->settle_asked) {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "An exclusion answered with no layout");
    }
    g->settle_asked = false;
    if ((r = exclusion_settled(l, p, &e->set, &e->set.item[g->settling++], res, error)) != GLAY_OK) {
      return r;
    }
  }
  else {
    if (e->lacks && (r = refuse(l, e->lacks, "shape-outside: an image, with no image_alpha callback in the styled tree", "-", error)) != GLAY_OK) {
      return r;
    }
    glay__wrap_set_have(&e->set, &p->oof, 0);
    for (size_t i = 0; i < e->set.count; i++) {
      if ((r = glay__wrap_set_place(&e->set, i, p->builder, error)) != GLAY_OK) {
        return r;
      }
    }
    g->settling = 0;
  }
  if ((r = part_wrap(l, part_at(l), true, &wrap, error)) != GLAY_OK) {
    return r;
  }
  for (; g->settling < e->set.count; g->settling++) {
    const GLAY_WrapItem * it = &e->set.item[g->settling];
    const GLAY_ContextFrame frame = table_frame(l);
    GLAY_LogicalRect at = it->rect;
    GLAY_WrapContext * over = NULL;
    at.offset.inline_offset = glay_unit_add(at.offset.inline_offset, p->at.offset.inline_offset, &l->clamped);
    at.offset.block_offset = glay_unit_add(at.offset.block_offset, p->at.offset.block_offset, &l->clamped);
    if ((r = glay__wrap_into(l->allocator, g->props, &frame, &l->columns.flow, it->box, glay__wrap_outer(wrap, g->settling + 1), &at, &over,
             &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (over) {
      glay__wrap_unref(g->told);
      g->told = NULL;
      r = glay__wrap_hold(l->allocator, over, glay__wrap_block_size(&l->columns.flow, it->box, it->rect.size), &g->told, error);
      glay__wrap_unref(over);
      if (r != GLAY_OK) {
        return r;
      }
      l->child_space = *glay_layout_result_key(it->res);
      l->child_space.environment = glay_step_space(step)->environment;
      l->child_space.wrap = g->told;
      g->settle_asked = *waiting = true;
      *glay_step_state(step) = PART_SOLVED;
      glay_step_layout(step, it->box, &l->child_space);
      return GLAY_OK;
    }
    if ((r = exclusion_settled(l, p, &e->set, it, it->res, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* What a positioned box in the part that is being finished wraps around, with its border box at `rect` in that. */
static GLAY_Result oof_wrap(void * user, const GLAY_Box * box, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, GLAY_Error * error) {
  GridLocal * l = (GridLocal *)user;
  const Part * p = l->row.builder ? &l->row : &l->group;
  GLAY_LogicalRect at = *rect;
  *out = NULL;
  if (!wraps(l)) {
    return GLAY_OK;
  }
  at.offset.inline_offset = glay_unit_add(at.offset.inline_offset, p->at.offset.inline_offset, &l->clamped);
  at.offset.block_offset = glay_unit_add(at.offset.block_offset, p->at.offset.block_offset, &l->clamped);
  return box_wrap(l, box, part_at(l), true, &at, out, error);
}

/* Lay out and place the positioned boxes in part `p` that `box`, whose part it is, contains: its border box does, for want
   of padding and borders (both browsers). `*waiting`: for one's layout. */
static GLAY_Result contain(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GridLocal * l, Part * p, const GLAY_Box * box,
    bool * waiting, GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  *waiting = false;
  if (l->lines.parts && !l->brk.on && !l->lines.settled) {
    if (l->lines.parts[part_at(l)].set.count) {
      const GLAY_Result r = exclusions_settle(step, l, p, waiting, error);
      if (r != GLAY_OK || *waiting) {
        return r;
      }
    }
    l->lines.settled = true;
  }
  /* Where a break may divide the table, what a row or a row group contains by its position waits for all of its pieces: the wrapper has them. */
  if (!p->oof.count || glay_box_anonymous(box) ||
      (glay_step_space(step)->fragmentainer.kind != GLAY_FRAGMENTATION_NONE && glay__table_part_contains(data->props, box) &&
          !repeated_part(data->props, step, l, box))) {
    l->lines.settled = false;
    return GLAY_OK;
  }
  if (!l->solving) {
    memset(s, 0, sizeof *s);
    glay__oof_contains(data->props, box, false, &s->absolute, &s->fixed);
    if (!s->absolute && !s->fixed) {
      l->lines.settled = false;
      return GLAY_OK;
    }
    s->props = data->props;
    s->allocator = l->allocator;
    s->holder_box = box;
    s->max_options = glay__box_tree_max_options(glay__box_tree(box));
    s->max_layouts = glay__box_tree_max_layouts(glay__box_tree(box));
    s->tree = data->inl ? data->inl->tree : NULL;
    s->inline_mode = data->inl ? &data->inl->inline_mode : NULL;
    s->flow = l->columns.flow;
    s->holder = s->cb.size = p->at.size;
    s->scrollport = &l->scrollport;
    s->environment = glay_step_space(step)->environment;
    s->user = l;
    s->refuse = oof_refuse;
    s->absorb = oof_absorb;
    s->took = oof_took;
    s->wrap = oof_wrap;
    s->lines_env = data->inl;
    s->lines = glay__line_grid_at(&l->lines.grid, p->at.offset.block_offset);
    s->lines_box = box;
    s->clamped = &l->clamped;
    l->solving = true;
    l->solving_part = p;
    l->solving_kind = glay_step_space(step)->fragmentainer.kind;
  }
  const GLAY_Result r = glay__oof_run(s, step, p->builder, &p->oof, waiting, error);
  if (r != GLAY_OK) {
    return r;
  }
  if (*waiting) {
    *glay_step_state(step) = PART_SOLVED;
    return GLAY_OK;
  }
  glay__anchor_free(s);
  l->solving = l->lines.settled = false;
  return l->lines.found && l->lines.found[part_at(l)].set.count ? exclusions_ready(data, step, l, p, box, error) : GLAY_OK;
}

/* What the offsets of what is in part `p` are percentages of, by the part's own `height`. */
static void offsets_of(const GridLocal * l, Part * p, GLAY_Unit width, const GLAY_TableHeight * height) {
  const bool length = height->kind == GLAY_TABLE_SIZE_LENGTH;
  p->basis = (GLAY_InsetBasis){&l->columns.flow, width, {length ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE,
      length ? height->length : glay_unit_zero()}};
}

/* What those of the grid's own children are percentages of. */
static GLAY_InsetBasis grid_offsets(const GridLocal * l) {
  return (GLAY_InsetBasis){&l->columns.flow, l->content, l->specified};
}

/* The transform and the perspective of a part, whose reference boxes are all its border box: it has no padding or borders. */
GLAY_Result glay__table_set_transforms(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize size, GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  const GLAY_Unit w = horizontal ? size.inline_size : size.block_size, h = horizontal ? size.block_size : size.inline_size;
  const GLAY_PhysicalRect all = {glay_unit_zero(), glay_unit_zero(), w, h};
  GLAY_FragmentTransform m;
  GLAY_FragmentMotion motion;
  GLAY_Result r = GLAY_OK;
  if (glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  glay__fragment_builder_set_preserve_3d(builder, gmark_css_computed_used_preserve_3d(style, false));
  if (glay__perspective_matrix(props, style, w, h, &all, m.m, clamped, error, &r)) {
    r = glay_fragment_builder_set_perspective(builder, &m, error);
  }
  if (r != GLAY_OK || !glay__transform_any(props, style)) {
    return r;
  }
  const bool moves = glay__motion_any(props, style);
  if ((r = glay__transform_matrix(props, style, w, h, &all, m.m, moves ? &motion : NULL, clamped, error)) != GLAY_OK) {
    return r;
  }
  return moves ? glay__fragment_builder_set_motion(builder, &motion, error) : glay_fragment_builder_set_transform(builder, &m, error);
}

/* Move `at` by the relative position of `box`, a part or a cell, whose offsets are percentages of `basis`. */
static GLAY_Result shift(const GLAY_FlowProps * props, GridLocal * l, const GLAY_Box * box, const GLAY_InsetBasis * basis,
    GLAY_LogicalOffset * at, GLAY_Error * error) {
  return !box || glay_box_anonymous(box) ? GLAY_OK
                                         : glay__relative_offset(props, glay__block_style_of(box), basis, at, &l->clamped, error);
}

/* Where a cell is shown within the part `p`: moved with the row and the row group it is in, where those are in `p` and not `p`. */
static GLAY_Result shown(const GLAY_FlowProps * props, GridLocal * l, const Part * p, const GLAY_Box * part, size_t cell,
    GLAY_LogicalRect * out, GLAY_Error * error) {
  const uint32_t y = l->columns.grid.areas[cell].row;
  const uint32_t group = l->columns.boxes.group_of_row[y];
  const GLAY_Box * const row = l->columns.boxes.rows[y], * const rows = l->columns.boxes.groups[group];
  Part in = {0};
  GLAY_Unit from, width;
  GLAY_Result r;
  *out = cell_rect(l, cell);
  out->offset.inline_offset = glay_unit_sub(out->offset.inline_offset, p->at.offset.inline_offset, &l->clamped);
  out->offset.block_offset = glay_unit_sub(out->offset.block_offset, p->at.offset.block_offset, &l->clamped);
  row_extent(l, &from, &width);
  offsets_of(l, &in, width, &l->row_heights[y]);
  r = shift(props, l, l->columns.boxes.cells[cell], &in.basis, &out->offset, error);
  if (r != GLAY_OK || part == row) {
    return r;
  }
  if (rows) {
    offsets_of(l, &in, width, &l->groups[group].specified);
  }
  else {
    in.basis = grid_offsets(l);
  }
  r = shift(props, l, row, &in.basis, &out->offset, error);
  if (r == GLAY_OK && rows && part != rows) {
    in.basis = grid_offsets(l);
    r = shift(props, l, rows, &in.basis, &out->offset, error);
  }
  return r;
}

/* The record of a part, `box`: the cells `list` (NULL: all from `first` on), `count` of them. */
static GLAY_Result record_cells(const GLAY_FlowProps * props, GridLocal * l, Part * p, const GLAY_Box * box, const uint32_t * list, size_t first,
    size_t count, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  char * block;
  if (!(block = (char *)a->calloc_fn(a->ctx, 1, sizeof(GLAY_FragmentTable) + count * (sizeof(GLAY_TablePartCell) + sizeof(GLAY_LogicalRect))))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the parts of a table");
  }
  GLAY_FragmentTable * t = (GLAY_FragmentTable *)(void *)block;
  GLAY_TablePartCell * parts = (GLAY_TablePartCell *)(void *)(block + sizeof *t);
  GLAY_LogicalRect * rects = (GLAY_LogicalRect *)(void *)(block + sizeof *t + count * sizeof *parts);
  GLAY_Result r = GLAY_OK;
  size_t n = 0;
  for (size_t k = 0; r == GLAY_OK && k < count; k++) {
    const size_t cell = list ? list[k] : first + k, i = n;
    if (!held(l, cell)) {
      continue; /* (none of it is in this fragment) */
    }
    n++;
    const GLAY_FragmentTable * own = glay_fragment_table(glay_layout_result_fragment(held(l, cell)));
    r = shown(props, l, p, box, cell, &rects[i], error);
    parts[i].box = l->columns.boxes.cells[cell];
    if (own) {
      parts[i].empty = own->empty_cell;
      memcpy(parts[i].border, own->border, sizeof parts[i].border);
    }
  }
  t->cells = rects;
  t->cell_parts = parts;
  t->column = glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN || glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN_GROUP;
  t->cell_count = n;
  glay__fragment_builder_set_table(p->builder, t);
  return r;
}

/* Finish a part and put it in `in`. */
static GLAY_Result part_end(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, Part * p, const GLAY_Box * box,
    Part * in, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const bool column = glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN || glay__box_table(box)->part == GLAY_TABLE_BOX_COLUMN_GROUP;
  GLAY_LayoutOutputs outputs;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_Fragment * f = NULL;
  GLAY_LayoutResult * res = NULL;
  GLAY_Dependencies deps;
  GLAY_Result r = GLAY_OK;
  memset(&outputs, 0, sizeof outputs);
  if ((!column && (r = glay__table_set_transforms(props, box, &l->columns.flow, p->at.size, p->builder, &l->clamped, error)) != GLAY_OK) ||
      (r = glay__oof_outputs(a, &p->oof, p->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay_fragment_builder_set_clamped(p->builder, l->clamped);
  r = glay_fragment_builder_finish(p->builder, &f, error);
  p->builder = NULL;
  if (r == GLAY_OK) {
    outputs.out_of_flow = escaped;
    glay_deps_init(&deps);
    r = glay_layout_result_create(a, f, &outputs, &deps, glay_step_space(step), &res, error);
    glay_fragment_unref(f);
  }
  if (escaped) {
    glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
  }
  if (r == GLAY_OK) {
    if (column) {
      const GLAY_LogicalOffset at = {glay_unit_sub(p->at.offset.inline_offset, in->at.offset.inline_offset, &l->clamped),
          glay_unit_sub(p->at.offset.block_offset, in->at.offset.block_offset, &l->clamped)};
      r = glay_fragment_builder_add_child(in->builder, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)), at, error);
    }
    else {
      r = put(props, l, in, res, p->at, error);
    }
    glay_layout_result_unref(res);
  }
  return r;
}

/* A collapsed row has its baseline where it is (both browsers). One synthesized is of the dominant baseline of the table's lines, the middle
   between the edges in most vertical ones (CSS Align 3, 9.1; Firefox, but by each cell's middle. Chromium: always the lowest edge). */
static GLAY_Unit row_baseline(GridLocal * l, uint32_t y) {
  if (track(l, y)->collapsed) {
    return glay_unit_zero();
  }
  const GLAY_TableRowEdges e = glay__table_row_baseline(&l->columns.grid, l->cells, l->rows, l->extents, y);
  return glay_unit_add(e.high, glay__synthesized_item_baseline(&l->columns.flow, glay_unit_sub(e.low, e.high, &l->clamped), &l->clamped), &l->clamped);
}

/* The rows that are in this fragment: from the first up to the last. */
static uint32_t first_row(const GridLocal * l) {
  return l->brk.on ? l->brk.first : 0;
}

static uint32_t last_row(const GridLocal * l) {
  return l->brk.on ? l->brk.end : l->columns.grid.rows;
}

/* And how many of them are row group `g`'s. */
static uint32_t rows_here(const GridLocal * l, size_t g) {
  const uint32_t from = l->group_first[g], to = from + l->groups[g].rows;
  if (from < to && is_again(l, from)) {
    return to - from;
  }
  const uint32_t first = from > first_row(l) ? from : first_row(l), end = to < last_row(l) ? to : last_row(l);
  return end > first ? end - first : 0;
}

/* Whether none of the groups from `g` on is here, since the fragment ended. */
static bool groups_end(const GridLocal * l, size_t g) {
  return l->brk.on && l->brk.stopped && l->group_first[g] >= l->brk.end && !is_again(l, l->group_first[g]);
}

/* Whether a cell that begins in rows `from` to `to` goes on in the next fragmentainer after them. */
static bool goes_out(const GridLocal * l, uint32_t from, uint32_t to) {
  const uint32_t * first = l->columns.grid.first_cell;
  size_t low = 0, high = l->brk.out_count;
  while (low < high) {
    const size_t at = low + (high - low) / 2;
    if (l->brk.out[at] < first[from]) {
      low = at + 1;
    }
    else {
      high = at;
    }
  }
  return low < l->brk.out_count && l->brk.out[low] < first[to];
}

/* Whether row `y` is the footer's, which was in an earlier fragment. */
static bool foot_before(const GridLocal * l, uint32_t y) {
  return l->brk.was.foot && y >= l->group_first[l->columns.boxes.group_count - 1];
}

/* Whether row `y`, which is here, is in a header or footer that an earlier fragment has too. */
static bool is_copy(const GridLocal * l, uint32_t y) {
  return (is_again(l, y) && y < l->brk.head) || foot_before(l, y);
}

/* Say of a repeated header's or footer's fragment, or of a row's in it, that it is one. (The footer's first is the box's own.) */
static GLAY_Result again_mark(const GridLocal * l, Part * p, uint32_t y, GLAY_Error * error) {
  return !is_copy(l, y) ? GLAY_OK : glay_fragment_builder_set_part(p->builder, GLAY_FRAGMENT_REPEATED, glay_unit_zero(), error);
}

/* Say of a row's or a row group's fragment that `before` of the box is in earlier ones, and whether it goes on. */
static GLAY_Result part_mark(GridLocal * l, Part * p, const GLAY_Box * box, GLAY_Unit before, bool begun, bool goes_on, GLAY_Error * error) {
  GLAY_BreakToken * t = NULL;
  GLAY_BreakTokenInit init;
  GLAY_Result r = GLAY_OK;
  if (begun && (r = glay_fragment_builder_set_part(p->builder, GLAY_FRAGMENT_CONTINUED, before, error)) != GLAY_OK) {
    return r;
  }
  if (goes_on) {
    memset(&init, 0, sizeof init);
    init.box = box;
    init.consumed_block_size = glay_unit_add(before, p->at.size.block_size, &l->clamped);
    if ((r = glay_break_token_create(l->allocator, &init, &t, error)) == GLAY_OK) {
      glay_fragment_builder_set_break_token(p->builder, t);
      glay_break_token_unref(t);
    }
  }
  return r;
}

static bool row_begun(const GridLocal * l, uint32_t y) {
  return l->brk.from && y == l->brk.first && l->brk.was.begun;
}

/* The token the cell goes on from here; NULL: it begins here. */
static const GLAY_BreakToken * cell_from(const GridLocal * l, size_t cell) {
  if (cell < l->cell_base) {
    return glay_break_token_child(l->brk.from, open_index(l, cell));
  }
  if (!row_begun(l, l->columns.grid.areas[cell].row)) {
    return NULL;
  }
  const size_t i = l->brk.open_count + cell - l->cell_base;
  return i < glay_break_token_child_count(l->brk.from) ? glay_break_token_child(l->brk.from, i) : NULL;
}

/* How much of a cell that is placed whole again was in earlier fragments. */
static GLAY_Unit cell_sliced(const GridLocal * l, size_t cell) {
  const GLAY_BreakToken * t = l->brk.from && !is_again(l, l->columns.grid.areas[cell].row) ? cell_from(l, cell) : NULL;
  return t ? glay_break_token_consumed_block_size(t) : glay_unit_zero();
}

/* Row `y` with its cells, as far as the positioned boxes it contains. */
static GLAY_Result row_begin(const GLAY_FlowProps * props, GridLocal * l, uint32_t y, GLAY_Error * error) {
  const GLAY_TableGrid * grid = &l->columns.grid;
  Part * p = &l->row;
  GLAY_Baselines baselines;
  GLAY_Unit from, width;
  row_extent(l, &from, &width);
  /* (A row that is all in earlier fragments has one more here, of no height, for the cells that go on out of it: Chromium.) */
  const bool past = y < first_row(l) && !is_again(l, y);
  const uint32_t * list = past ? &l->brk.open[l->brk.open_at] : NULL;
  uint32_t count = past ? 0 : grid->first_cell[y + 1] - grid->first_cell[y];
  while (past && l->brk.open_at + count < l->brk.open_count && list[count] < grid->first_cell[y + 1]) {
    count++;
  }
  GLAY_Result r = part_begin(l, l->columns.boxes.rows[y], past ? lies(from, l->brk.body, width, glay_unit_zero())
      : lies(from, track(l, y)->start, width, track(l, y)->size), p, error);
  offsets_of(l, p, width, &l->row_heights[y]);
  for (uint32_t k = 0; r == GLAY_OK && k < count; k++) {
    const uint32_t i = past ? list[k] : grid->first_cell[y] + k;
    if (!held(l, i)) {
      continue; /* a cell that no break divides, which is all in an earlier fragment of its row */
    }
    GLAY_LogicalRect at = cell_rect(l, i);
    if (l->brk.on && held(l, i) == l->record->whole.held[i]) {
      at.offset.block_offset = glay_unit_sub(at.offset.block_offset, cell_sliced(l, i), &l->clamped);
    }
    if ((r = take_result(l, held(l, i), error)) == GLAY_OK) {
      r = put(props, l, p, held(l, i), at, error);
      if (r == GLAY_OK && l->brk.on && held(l, i) == l->record->whole.held[i] && glay_unit_cmp(cell_sliced(l, i), glay_unit_zero()) > 0) {
        glay__fragment_builder_set_child_again(p->builder, glay__fragment_builder_child_count(p->builder) - 1);
      }
      if (r == GLAY_OK && vanished(l, i)) {
        r = glay_fragment_builder_suppress_child(p->builder, glay__fragment_builder_child_count(p->builder) - 1, error);
      }
    }
  }
  if (r == GLAY_OK && (r = record_cells(props, l, p, l->columns.boxes.rows[y], list, grid->first_cell[y], count, error)) == GLAY_OK && past) {
    r = part_mark(l, p, l->columns.boxes.rows[y], glay_unit_from_raw(l->brk.open_done[l->brk.open_at], NULL), true, goes_out(l, y, y + 1), error);
  }
  else if (r == GLAY_OK) {
    memset(&baselines, 0, sizeof baselines);
    baselines.has_first = baselines.has_last = true;
    baselines.first = baselines.last = row_baseline(l, y);
    glay_fragment_builder_set_baselines(p->builder, baselines);
    if (l->brk.on && is_again(l, y)) {
      r = again_mark(l, p, y, error);
    }
    else if (l->brk.on) {
      const bool begun = y == l->brk.first && l->brk.was.begun;
      r = part_mark(l, p, l->columns.boxes.rows[y], begun ? glay_unit_from_raw(l->brk.was.done, NULL) : glay_unit_zero(), begun,
          (y + 1 == l->brk.end && l->brk.goes_on) || goes_out(l, y, y + 1), error);
      if (r == GLAY_OK && !begun) {
        r = again_mark(l, p, y, error); /* the footer where the table ends */
      }
    }
  }
  return r;
}

/* Row group `g`, which has a box and whose first row here is `first`, without its rows. */
static GLAY_Result group_begin(const GLAY_FlowProps * props, GridLocal * l, size_t g, uint32_t first, GLAY_Error * error) {
  const GLAY_TableGrid * slots = &l->columns.grid;
  const uint32_t count = rows_here(l, g);
  Part * p = &l->group;
  GLAY_Unit from, width, start, height = glay_unit_zero();
  row_extent(l, &from, &width);
  if (count) {
    glay__table_extent(track(l, first), 0, count, row_spacing(l), &start, &height);
  }
  else if (l->brk.on && l->group_first[g] < l->brk.first) {
    start = l->brk.body; /* only cells that go on are here */
  }
  else if (first < last_row(l)) {
    start = track(l, first)->start; /* where a row of its own would be */
  }
  else {
    GLAY_Unit all;
    const uint32_t here = last_row(l) - first_row(l);
    whole(l->tracks, here, row_spacing(l), l->brk.on ? l->brk.body : l->start, &start, &all);
    start = glay_unit_add(start, here ? glay_unit_add(all, row_spacing(l), &l->clamped) : glay_unit_zero(), &l->clamped);
  }
  const GLAY_Result r = part_begin(l, l->columns.boxes.groups[g], lies(from, start, width, height), p, error);
  offsets_of(l, p, width, &l->groups[g].specified);
  if (r == GLAY_OK && count && is_again(l, first)) {
    const GLAY_Result marked = again_mark(l, p, first, error);
    if (marked != GLAY_OK) {
      return marked;
    }
  }
  else if (r == GLAY_OK && l->brk.on) {
    const GridBreak * b = &l->brk;
    const uint32_t from = l->group_first[g], to = from + l->groups[g].rows;
    const GLAY_TableTrack * rows = l->record->whole.tracks;
    const bool begun = b->from && from < to && (from < b->first || (from == b->first && b->was.begun));
    const bool goes_on = from < to && ((b->stopped && (to > b->end || (to == b->end && b->goes_on))) || goes_out(l, from, to));
    /* How much of it is in earlier fragments, by the places of its rows in the whole table. */
    const GLAY_Unit upto = !begun ? glay_unit_zero() : to <= b->first ? glay_unit_add(rows[to - 1].start, rows[to - 1].size, &l->clamped)
        : glay_unit_add(rows[b->first].start, glay_unit_from_raw(b->was.done, NULL), &l->clamped);
    const GLAY_Unit before = begun ? glay_unit_max_of(glay_unit_sub(upto, rows[from].start, &l->clamped), glay_unit_zero()) : glay_unit_zero();
    GLAY_Result marked = part_mark(l, p, l->columns.boxes.groups[g], before, begun, goes_on, error);
    if (marked == GLAY_OK && count && !begun) {
      marked = again_mark(l, p, first, error);
    }
    if (marked != GLAY_OK) {
      return marked;
    }
  }
  return r != GLAY_OK ? r : record_cells(props, l, p, l->columns.boxes.groups[g], NULL, count ? slots->first_cell[first] : 0,
                                count ? slots->first_cell[first + count] - slots->first_cell[first] : 0, error);
}

/* The row groups and the rows from where `l` is: each row goes in its group's box, or in the grid where it is in none. */
static GLAY_Result make_rows(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GridLocal * l, bool * waiting, GLAY_Error * error) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const GLAY_FlowProps * props = data->props;
  GLAY_Result r = GLAY_OK;
  while (r == GLAY_OK && l->group_at < b->group_count) {
    if (groups_end(l, l->group_at)) {
      if (!l->brk.foot_here) {
        break;
      }
      l->group_at = b->group_count - 1;
    }
    const GLAY_Box * box = b->groups[l->group_at];
    const uint32_t group_to = l->group_first[l->group_at] + l->groups[l->group_at].rows;
    if (l->brk.on && !l->in_group && l->groups[l->group_at].rows && group_to <= l->brk.first && !is_again(l, group_to - 1) &&
        (l->brk.open_at >= l->brk.open_count || l->brk.open[l->brk.open_at] >= l->columns.grid.first_cell[group_to])) {
      l->group_at++; /* all of it is in earlier fragments */
      continue;
    }
    if (!l->in_group) {
      if (l->groups[l->group_at].rows && is_again(l, group_to - 1)) {
        l->row_at = l->group_first[l->group_at];
      }
      l->group_end = l->row_at + rows_here(l, l->group_at);
      if (box && (r = group_begin(props, l, l->group_at, l->row_at, error)) != GLAY_OK) {
        return r;
      }
      l->in_group = true;
    }
    while (l->brk.open_at < l->brk.open_count && l->brk.open[l->brk.open_at] < l->columns.grid.first_cell[group_to]) {
      const uint32_t y = l->columns.grid.areas[l->brk.open[l->brk.open_at]].row;
      if ((!l->row.builder && (r = row_begin(props, l, y, error)) != GLAY_OK) ||
          (r = contain(data, step, l, &l->row, b->rows[y], waiting, error)) != GLAY_OK || *waiting ||
          (r = part_end(props, step, l, &l->row, b->rows[y], box ? &l->group : &l->whole, error)) != GLAY_OK) {
        return r;
      }
      part_free(l->allocator, &l->row);
      while (l->brk.open_at < l->brk.open_count && l->brk.open[l->brk.open_at] < l->columns.grid.first_cell[y + 1]) {
        l->brk.open_at++;
      }
    }
    while (l->row_at < l->group_end) {
      if ((!l->row.builder && (r = row_begin(props, l, l->row_at, error)) != GLAY_OK) ||
          (r = contain(data, step, l, &l->row, b->rows[l->row_at], waiting, error)) != GLAY_OK || *waiting ||
          (r = part_end(props, step, l, &l->row, b->rows[l->row_at], box ? &l->group : &l->whole, error)) != GLAY_OK) {
        return r;
      }
      part_free(l->allocator, &l->row);
      l->row_at++;
    }
    if (box) {
      if ((r = contain(data, step, l, &l->group, box, waiting, error)) != GLAY_OK || *waiting) {
        return r;
      }
      if (l->brk.on && l->groups[l->group_at].rows && is_copy(l, l->group_first[l->group_at])) {
        glay__oof_free(l->allocator, &l->group.oof); /* what a box around it contains is there once (Chromium) */
      }
      r = part_end(props, step, l, &l->group, box, &l->whole, error);
      part_free(l->allocator, &l->group);
    }
    l->in_group = false;
    if (l->brk.head_here && !l->group_at) {
      l->group_at = l->brk.next_group;
      l->row_at = l->brk.first;
    }
    else {
      l->group_at++;
    }
  }
  return r;
}

/* The slots' columns by the column box that defines them, and the cells by the column they originate in. */
typedef struct ColumnParts {
  uint32_t * first;  /* of each column box, its first column, or the number of them all, */
  uint32_t * count;  /* and how many it has */
  uint32_t * begins; /* of each column, where its cells begin in `cells` */
  uint32_t * cells;
} ColumnParts;

/* Where the rows of this fragment lie, together with what is repeated in it. */
static void rows_extent(const GridLocal * l, GLAY_Unit * start, GLAY_Unit * size, bool * clamped) {
  const GridBreak * b = &l->brk;
  const uint32_t own = last_row(l) - first_row(l);
  const struct {
    const GLAY_TableTrack * tracks;
    uint32_t count;
  } parts[] = {{b->again, b->head_here ? b->head : 0}, {b->foot_here ? &b->again[b->head] : NULL, b->foot_here ? l->columns.grid.rows - b->foot : 0}};
  whole(l->tracks, own, row_spacing(l), l->start, start, size);
  for (int i = 0; i < 2; i++) {
    GLAY_Unit from, more;
    if (!parts[i].count) {
      continue;
    }
    glay__table_extent(parts[i].tracks, 0, parts[i].count, row_spacing(l), &from, &more);
    if (glay_unit_cmp(more, glay_unit_zero()) > 0) {
      const GLAY_Unit end = glay_unit_max_of(glay_unit_add(*start, *size, clamped), glay_unit_add(from, more, clamped));
      *start = glay_unit_cmp(*size, glay_unit_zero()) > 0 ? glay_unit_min_of(*start, from) : from;
      *size = glay_unit_sub(end, *start, clamped);
    }
  }
}

/* The rows of this fragment for the borders of the collapsed model: the repeated header's, its own, and the repeated footer's. */
static size_t bands_here(const GridLocal * l, GLAY_TableBand out[3]) {
  const GridBreak * b = &l->brk;
  const uint32_t rows = l->columns.grid.rows;
  size_t n = 0;
  memset(out, 0, 3 * sizeof *out);
  if (!b->on) {
    out[0].to = rows;
    out[0].rows = l->tracks;
    out[0].start = l->start;
    return 1;
  }
  if (b->push || b->ended) {
    return 0;
  }
  if (b->head_here) {
    out[n].to = b->head;
    out[n++].rows = b->again;
  }
  GLAY_TableBand * own = &out[n++];
  own->from = b->first;
  own->to = b->end;
  own->rows = l->tracks;
  own->start = b->body;
  own->begun = b->from && b->was.begun;
  own->goes_on = b->goes_on;
  own->cut_before = !b->head_here && (b->first > 0 || own->begun);
  own->cut_after = b->stopped && !b->foot_here;
  if (b->foot_here) {
    out[n].from = b->foot;
    out[n].to = rows;
    out[n++].rows = &b->again[b->head];
  }
  return n;
}

/* The cells that are here, by a count: those that go on, the header's, those of the rows, and the footer's. */
static size_t cells_here(const GridLocal * l) {
  const uint32_t * f = l->columns.grid.first_cell;
  if (!l->columns.grid.rows) {
    return l->columns.grid.cells;
  }
  return (l->brk.on ? l->brk.open_count : 0) + (l->brk.head_here ? f[l->brk.head] : 0) + f[last_row(l)] - f[first_row(l)] +
      (l->brk.foot_here ? l->columns.grid.cells - f[l->brk.foot] : 0);
}

static size_t cell_here(const GridLocal * l, size_t k) {
  const uint32_t * f = l->columns.grid.first_cell;
  const size_t open = l->brk.on ? l->brk.open_count : 0, head = l->brk.head_here ? f[l->brk.head] : 0;
  if (!l->columns.grid.rows) {
    return k;
  }
  if (k < open) {
    return l->brk.open[k];
  }
  k -= open;
  if (k < head) {
    return k;
  }
  k -= head;
  const size_t own = f[last_row(l)] - f[first_row(l)];
  return k < own ? f[first_row(l)] + k : f[l->brk.foot] + (k - own);
}

/* Where the column boxes from `box` on, `boxes` of them, lie: a point where the first cell is, for one whose columns no cell
   is in (Chromium; Firefox puts it after the last column). */
static GLAY_LogicalRect column_rect(GridLocal * l, const ColumnParts * c, size_t box, size_t boxes, uint32_t * first, uint32_t * count) {
  GLAY_LogicalRect r = lies(l->columns.grid.columns ? l->columns.tracks[0].start : content_start(l),
      last_row(l) > first_row(l) ? track(l, first_row(l))->start : l->start, glay_unit_zero(), glay_unit_zero());
  *first = *count = 0;
  for (size_t i = box; i < box + boxes; i++) {
    if (c->count[i]) {
      *first = *count ? *first : c->first[i];
      *count += c->count[i];
    }
  }
  if (*count) {
    glay__table_extent(l->columns.tracks, *first, *count, l->columns.spacing, &r.offset.inline_offset, &r.size.inline_size);
    rows_extent(l, &r.offset.block_offset, &r.size.block_size, &l->clamped);
  }
  return r;
}

/* A column or a column group of a table that breaks is a box in several fragments, as a row group is, so that its background is
   positioned by the whole of it (CSS Fragmentation 3, 5.4, `slice`). */
static GLAY_Result column_mark(GridLocal * l, Part * p, const GLAY_Box * box, GLAY_Error * error) {
  const GridBreak * b = &l->brk;
  const uint32_t rows = l->columns.grid.rows;
  if (!b->on || !rows) {
    return GLAY_OK;
  }
  const GLAY_TableTrack * tracks = l->record->whole.tracks;
  const bool begun = b->from && (b->first > 0 || b->was.begun);
  const bool goes_on = (b->stopped && (rows > b->end || b->goes_on)) || goes_out(l, 0, rows);
  /* How much of it is in earlier fragments, by the places of its rows in the whole table. */
  const GLAY_Unit before = !begun ? glay_unit_zero()
      : b->first >= rows ? glay_unit_sub(glay_unit_add(tracks[rows - 1].start, tracks[rows - 1].size, &l->clamped), tracks[0].start, &l->clamped)
      : glay_unit_sub(glay_unit_add(tracks[b->first].start, glay_unit_from_raw(b->was.done, NULL), &l->clamped), tracks[0].start, &l->clamped);
  return part_mark(l, p, box, before, begun, goes_on, error);
}

static GLAY_Result make_column(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const ColumnParts * c, size_t at,
    Part * in, GLAY_Error * error) {
  const GLAY_Box * box = l->columns.boxes.columns[at];
  uint32_t first, count;
  Part p = {0};
  GLAY_Result r = part_begin(l, box, column_rect(l, c, at, 1, &first, &count), &p, error);
  if (r == GLAY_OK && (r = column_mark(l, &p, box, error)) == GLAY_OK &&
      (!count || (r = record_cells(props, l, &p, box, c->cells + c->begins[first], 0, c->begins[first + count] - c->begins[first], error)) == GLAY_OK)) {
    r = part_end(props, step, l, &p, box, in, error);
  }
  part_free(l->allocator, &p);
  return r;
}

static GLAY_Result make_columns(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, Part * grid, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const GLAY_Allocator * a = l->allocator;
  ColumnParts c = {0};
  const size_t here = cells_here(l);
  GLAY_Result r = GLAY_OK;
  if (!b->column_count) {
    return GLAY_OK;
  }
  if (!(c.first = (uint32_t *)take(a, b->column_count, sizeof *c.first)) ||
      !(c.count = (uint32_t *)take(a, b->column_count, sizeof *c.count)) ||
      !(c.begins = (uint32_t *)take(a, (size_t)g->columns + 2, sizeof *c.begins)) ||
      !(c.cells = (uint32_t *)take(a, here + 1, sizeof *c.cells))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory for the columns of a table");
  }
  else {
    for (uint32_t x = g->columns; x-- > 0;) {
      if (g->column_box[x] != GLAY_TABLE_NONE) {
        c.first[g->column_box[x]] = x;
        c.count[g->column_box[x]]++;
      }
    }
    for (size_t k = 0; k < here; k++) {
      const size_t i = cell_here(l, k);
      c.begins[g->areas[i].column + 2]++;
    }
    for (uint32_t x = 2; x < g->columns + 2; x++) {
      c.begins[x] += c.begins[x - 1];
    }
    for (size_t k = 0; k < here; k++) {
      const size_t i = cell_here(l, k);
      c.cells[c.begins[g->areas[i].column + 1]++] = (uint32_t)i;
    }
  }
  for (size_t i = 0; r == GLAY_OK && i < b->column_count;) {
    const GLAY_Box * group = glay_box_parent(b->columns[i]);
    size_t n = 1;
    if (!group || glay__box_table(group)->part != GLAY_TABLE_BOX_COLUMN_GROUP) {
      r = make_column(props, step, l, &c, i++, grid, error);
      continue;
    }
    while (i + n < b->column_count && glay_box_parent(b->columns[i + n]) == group) {
      n++;
    }
    uint32_t first, count;
    Part p = {0};
    r = part_begin(l, group, column_rect(l, &c, i, n, &first, &count), &p, error);
    if (r == GLAY_OK) {
      r = column_mark(l, &p, group, error);
    }
    for (size_t k = i; r == GLAY_OK && k < i + n; k++) {
      r = make_column(props, step, l, &c, k, &p, error);
    }
    if (r == GLAY_OK && (!count || (r = record_cells(props, l, &p, group, c.cells + c.begins[first], 0, c.begins[first + count] - c.begins[first],
                                        error)) == GLAY_OK)) {
      r = part_end(props, step, l, &p, group, grid, error);
    }
    part_free(a, &p);
    i += n;
  }
  void * const taken[] = {c.first, c.count, c.begins, c.cells};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
  return r;
}

/* Leave of a stretch what lies in another. */
static void cut(GLAY_Unit * start, GLAY_Unit * size, GLAY_Unit from, GLAY_Unit length, bool * clamped) {
  const GLAY_Unit end = glay_unit_min_of(glay_unit_add(*start, *size, clamped), glay_unit_add(from, length, clamped));
  *start = glay_unit_max_of(*start, from);
  *size = glay_unit_max_of(glay_unit_sub(end, *start, clamped), glay_unit_zero());
}

/* What the grid does with the table's overflow: it is cut at the grid's padding box. (What the wrapper contains besides is cut at the wrapper's
   edges: read_overflow() in block.c.) */
static GLAY_Result set_overflow(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_LogicalSize size,
    GLAY_FragmentBuilder * builder, GLAY_Error * error) {
  const GLAY_Box * box = glay_step_box(step);
  const GMARK_CSS_Flow * flow = &l->columns.flow;
  GLAY_Containment contain;
  GLAY_OverflowUsed ov;
  GLAY_FragmentScroll sc;
  GLAY_LogicalRect all = {{glay_unit_zero(), glay_unit_zero()}, size}, inside;
  GLAY_Result r;
  if (glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  glay__containment_read(props, glay__block_style_of(box), &contain);
  if ((r = glay__overflow_read_table(props, glay__block_style_of(box), contain.paint ? glay__block_style_of(box) : NULL, &ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  memset(&sc, 0, sizeof sc);
  sc.inline_axis = glay__overflow_inline(&ov, flow);
  sc.block_axis = glay__overflow_block(&ov, flow);
  if (sc.inline_axis != GLAY_OVERFLOW_CLIP && sc.block_axis != GLAY_OVERFLOW_CLIP) {
    return GLAY_OK;
  }
  inside.offset.inline_offset = l->border.inline_start;
  inside.offset.block_offset = l->border.block_start;
  inside.size.inline_size = glay_unit_max_of(glay_unit_zero(),
      glay_unit_sub(glay_unit_sub(size.inline_size, l->border.inline_start, &l->clamped), l->border.inline_end, &l->clamped));
  inside.size.block_size = glay_unit_max_of(glay_unit_zero(),
      glay_unit_sub(glay_unit_sub(size.block_size, l->border.block_start, &l->clamped), l->border.block_end, &l->clamped));
  const GLAY_LogicalRect edge = glay__overflow_clip_edge(&ov, flow, size, &l->padding, &l->border, &l->clamped);
  sc.clip = sc.scrollport = inside;
  glay__fragment_builder_children_overflow(builder, &all, &l->clamped);
  if (sc.inline_axis == GLAY_OVERFLOW_CLIP) {
    cut(&all.offset.inline_offset, &all.size.inline_size, edge.offset.inline_offset, edge.size.inline_size, &l->clamped);
    sc.clip.offset.inline_offset = edge.offset.inline_offset;
    sc.clip.size.inline_size = edge.size.inline_size;
  }
  if (sc.block_axis == GLAY_OVERFLOW_CLIP) {
    cut(&all.offset.block_offset, &all.size.block_size, edge.offset.block_offset, edge.size.block_size, &l->clamped);
    sc.clip.offset.block_offset = edge.offset.block_offset;
    sc.clip.size.block_size = edge.size.block_size;
  }
  r = glay_fragment_builder_set_overflow(builder, all, error);
  return r != GLAY_OK ? r : glay_fragment_builder_set_scroll(builder, &sc, error);
}

/* ---- breaking (design.md, section 16) ---- */

/* Whether `break-inside` of `box` avoids a break of the fragmentation's kind. */
static bool avoids(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GLAY_Box * box) {
  return box && !glay_box_anonymous(box) &&
      (glay__break_inside(props, glay__block_style_of(box)) & GLAY_FRAGMENTATION_BIT(glay_step_space(step)->fragmentainer.kind));
}

/* What the break properties that meet between row `y`, which is not the first, and the one before it ask for: theirs, their
   groups' at a group's edge, and what propagates out of their cells. */
static GLAY_BreakWish wish_before(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, uint32_t y) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const bool pages = glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE;
  const uint32_t g = b->group_of_row[y], h = b->group_of_row[y - 1];
  GLAY_BreakWish all = {0, 0, 0};
  const GLAY_Box * const at[] = {g != h ? b->groups[h] : NULL, b->rows[y - 1], g != h ? b->groups[g] : NULL, b->rows[y]};
  for (int i = 0; i < 4; i++) {
    const bool group = i == 0 || i == 2;
    if (at[i]) {
      const GLAY_BreakWish w = !group ? glay__break_wish_at(props, &l->columns.flow, &glay_step_space(step)->fragmentainer, at[i], i < 2)
          : glay__break_wish(props, glay_box_anonymous(at[i]) ? NULL : glay__block_style_of(at[i]), i < 2);
      all.force |= w.force;
      all.avoid |= w.avoid;
      if (w.side && (i > 1 || !all.side)) {
        all.side = w.side; /* (of one end the outermost counts after a box, and the innermost before one) */
      }
    }
  }
  if (pages && glay__page_changes(props, b->rows[y - 1] ? b->rows[y - 1] : b->groups[h], b->rows[y] ? b->rows[y] : b->groups[g])) {
    all.force |= GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE);
  }
  return all;
}

/* How good a break before row `y` is, which is not the first. `spanned`: a cell that avoids breaks in it spans over it. */
static GLAY_BreakAppeal appeal_before(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, uint32_t y, bool spanned) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const uint32_t g = b->group_of_row[y];
  return spanned || (g == b->group_of_row[y - 1] && avoids(props, step, b->groups[g])) ||
          (wish_before(props, step, l, y).avoid & GLAY_FRAGMENTATION_BIT(glay_step_space(step)->fragmentainer.kind)) ?
      GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT;
}

/* The grid's edges after its rows, padding and border, and the gap before them: spacing, and what a height of the table left over.
   The gap ends where the fragmentainer does, and moves no row; the edges have room or go on (Chromium). Cloned ones have theirs in
   every fragment, which GridBreak::left is without. */
static GLAY_Unit end_edges(GridLocal * l) {
  if (glay_unit_cmp(l->brk.cloned.end, glay_unit_zero()) > 0) {
    return glay_unit_zero();
  }
  const GridLocal * w = &l->record->whole;
  return glay_unit_add(glay_unit_add(w->padding.block_end, l->brk.step_more, &l->clamped), w->border.block_end, &l->clamped);
}

static GLAY_Unit end_gap(GridLocal * l) {
  const GridLocal * w = &l->record->whole;
  const GLAY_TableTrack * t = &w->tracks[w->columns.grid.rows - 1];
  return glay_unit_max_of(glay_unit_sub(glay_unit_add(w->start, w->block, &l->clamped), glay_unit_add(t->start, t->size, &l->clamped), &l->clamped),
      glay_unit_zero());
}

/* What was found of the whole table becomes the record that its fragments share, beside that of the width before, `from`'s (NULL: none). */
static GLAY_Result record_make(GridLocal * l, const GLAY_Box * box, const GLAY_BreakToken * from, GLAY_Error * error) {
  const GridKept * was = from ? (const GridKept *)glay_break_token_record(from) : NULL;
  GridRecord * r = (GridRecord *)take(l->allocator, 1, sizeof *r);
  if (!r) {
    return fail(error, GLAY_ERR_OOM, "Out of memory breaking a table");
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->box = box;
  r->whole = *l;
  memset(&r->whole.brk, 0, sizeof r->whole.brk);
  memset(&r->whole.lines, 0, sizeof r->whole.lines);
  r->whole.refusals = NULL;
  r->whole.placed_boxes = NULL;
  r->whole.refusal_count = r->whole.refusal_cap = 0;
  l->record = r;
  l->tracks = NULL;
  l->held = NULL;
  if (!(l->kept = (GridKept *)take(l->allocator, 1, sizeof *l->kept))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory breaking a table");
  }
  gcu_atomic_size_init(&l->kept->refs, 1);
  l->kept->allocator = l->allocator;
  l->kept->records[0] = record_ref(r);
  l->kept->records[1] = was && was->records[0]->box == box ? record_ref(was->records[0]) : NULL;
  return GLAY_OK;
}

/* Go on with a table whose rows were found before in this width; false: they were not. */
static bool record_take(GLAY_ModeStep * step, GridLocal * l) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GridKept * kept = (const GridKept *)glay_break_token_record(glay_step_break_token(step));
  const GLAY_Allocator * a = l->allocator;
  for (int i = 0; kept && i < 2 && kept->records[i]; i++) {
    const GridLocal * was = &kept->records[i]->whole;
    const GLAY_Size * given = was->orthogonal ? &space->fixed_block : &space->fixed_inline;
    if (kept->records[i]->box == glay_step_box(step) && given->kind == GLAY_SIZE_DEFINITE &&
        !glay_unit_cmp(glay_unit_max_of(glay_unit_sub(given->value, was->edges, NULL), glay_unit_zero()), was->content)) {
      *l = *was;
      l->allocator = a;
      l->record = record_ref(kept->records[i]);
      l->kept = (GridKept *)glay__mutable(kept);
      kept_ref(l->kept);
      l->tracks = NULL;
      l->held = NULL;
      return true;
    }
  }
  return false;
}

/* Make room for `n` numbers in a list of cells. */
static GLAY_Result list_room(GridLocal * l, uint32_t ** list, size_t * cap, size_t n, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  if (n > *cap) {
    uint32_t * grown = (uint32_t *)a->realloc_fn(a->ctx, *list, n * 2 * sizeof **list);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the cells of a table that breaks");
    }
    *list = grown;
    *cap = n * 2;
  }
  return GLAY_OK;
}

static uint32_t end_of(const GridLocal * l, size_t cell) {
  return l->columns.grid.areas[cell].row + l->columns.grid.areas[cell].rows;
}

/* Read the cells of earlier rows that go on here from the token. */
static GLAY_Result open_take(GridLocal * l, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GridBreak * b = &l->brk;
  const size_t n = b->was.open;
  size_t size;
  if (!n) {
    return GLAY_OK;
  }
  const char * data = (const char *)glay_break_token_data(b->from, &size) + sizeof b->was;
  if (!(b->open = (uint32_t *)take(a, n, sizeof *b->open)) || !(b->open_done = (int32_t *)take(a, n, sizeof *b->open_done)) ||
      !(b->open_held = (GLAY_LayoutResult **)take(a, n, sizeof(GLAY_LayoutResult *)))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for the cells of a table that breaks");
  }
  b->open_count = n;
  for (size_t i = 0; i < n; i++) {
    TableOpenCell open;
    memcpy(&open, data + i * sizeof open, sizeof open);
    if (open.cell >= l->columns.grid.cells || l->columns.boxes.cells[open.cell] != glay_break_token_box(glay_break_token_child(b->from, i))) {
      return fail(error, GLAY_ERR_INTERNAL, "A table's break token names a cell that is not its own");
    }
    b->open[i] = open.cell;
    b->open_done[i] = open.done;
  }
  for (size_t i = 0; i < n; i++) {
    const bool spans = end_of(l, b->open[i]) > b->was.row;
    uint32_t ** list = spans ? &b->live : &b->list;
    size_t * count = spans ? &b->live_count : &b->list_count;
    const GLAY_Result r = list_room(l, list, spans ? &b->live_cap : &b->list_cap, *count + 1, error);
    if (r != GLAY_OK) {
      return r;
    }
    (*list)[(*count)++] = b->open[i];
  }
  b->stage = b->list_count ? STAGE_OVER : STAGE_ROWS;
  l->cell = 0;
  return GLAY_OK;
}

/* Make room for row `y` and its cells in this fragment. */
static GLAY_Result reserve(GridLocal * l, uint32_t y, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GridBreak * b = &l->brk;
  const size_t rows = (size_t)(y - b->first) + 1, cells = l->columns.grid.first_cell[y + 1] - l->cell_base;
  if (rows > b->cap) {
    const size_t cap = rows * 2;
    GLAY_TableTrack * grown = (GLAY_TableTrack *)a->realloc_fn(a->ctx, l->tracks, cap * sizeof *grown);
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
    }
    l->tracks = grown;
    b->cap = (uint32_t)cap;
  }
  if (cells > b->cells_cap || !l->held) {
    const size_t cap = cells * 2 + 1;
    GLAY_LayoutResult ** grown = (GLAY_LayoutResult **)a->realloc_fn(a->ctx, l->held, cap * sizeof(GLAY_LayoutResult *));
    if (!grown) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the rows of a table");
    }
    l->held = grown;
    b->cells_cap = cap;
  }
  for (; b->held_count < cells; b->held_count++) {
    l->held[b->held_count] = NULL;
  }
  return GLAY_OK;
}

/* How tall the cell is that no break divides. */
static GLAY_Unit whole_tall(const GridLocal * l, size_t cell) {
  return glay_fragment_size_in(glay_layout_result_fragment(l->record->whole.held[cell]), &l->columns.flow).block_size;
}

static void hold(GridLocal * l, size_t cell, const GLAY_LayoutResult * res) {
  GLAY_LayoutResult ** at = held_at(l, cell);
  GLAY_LayoutResult * now = res ? glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res)) : NULL;
  glay_layout_result_unref(*at);
  *at = now;
}

/* The rows from row `y` on are for the next fragmentainer. */
static void stop_rows(GridLocal * l, GLAY_BreakAppeal appeal) {
  l->brk.stopped = true;
  l->brk.took = appeal;
}

/* How far down the rows may reach: for those before a repeated footer, where that begins at the latest. */
static GLAY_Unit limit(const GridLocal * l, uint32_t y) {
  return y < l->brk.foot ? glay_unit_sub(l->brk.left, l->brk.below, NULL) : l->brk.left;
}

/* Whether something in the fragmentainer comes before row `y`, so that it may be moved. */
static bool preceded(const GridLocal * l, uint32_t y) {
  return y > l->brk.least || l->brk.past || (!l->brk.from && l->brk.start == GLAY_FRAGMENTAINER_NOT_START);
}

/* What is left of row `y`'s height, of which part may be in earlier fragments: css-break-4, 5.1, "progress". */
static GLAY_Unit rest_of(const GridLocal * l, uint32_t y, bool begun) {
  const GLAY_Unit now = l->record->whole.tracks[y].size;
  const TableBreakData * was = &l->brk.was;
  if (!begun) {
    return now;
  }
  const GLAY_Unit done = was->done >= was->of ? now
      : was->of == glay_unit_to_raw(now) ? glay_unit_from_raw(was->done, NULL) : glay_unit_mul_div(now, was->done, was->of, GLAY_ROUND_UP, NULL);
  return glay_unit_max_of(glay_unit_sub(now, done, NULL), glay_unit_zero());
}

/* Where the cell starts, whose row is placed or is the one being placed. */
static GLAY_Unit cell_top(const GridLocal * l, size_t cell) {
  const uint32_t y = l->columns.grid.areas[cell].row;
  return y < l->brk.first ? l->brk.body : y < l->brk.end ? track(l, y)->start : l->brk.top;
}

/* Whether a cell is laid out whole wherever its row breaks. */
static bool cell_whole(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, size_t cell) {
  return glay__break_never(props, &l->columns.flow, &glay_step_space(step)->fragmentainer, l->columns.boxes.cells[cell]);
}

/* Whether what no break divides is sliced, so that all of it is seen: on pages (design.md, section 16, "Slices"). */
static bool slices(GLAY_ModeStep * step) {
  return glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE;
}

/* Whether the cell, laid out as `res` in the whole table, is on no line grid here: a break before it moved it, or the grid starts again. */
static bool off_grid(GridLocal * l, size_t cell, const GLAY_LayoutResult * res) {
  const GLAY_LineGrid at = glay__line_grid_at(&l->lines.grid, cell_top(l, cell));
  return at.active && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_LINE_GRID) &&
      glay_unit_cmp(at.offset, glay_layout_result_key(res)->line_grid.offset) != 0;
}

/* Where the cells that are being asked are to reach. */
static GLAY_Unit bottom_of(const GridLocal * l) {
  const GridBreak * b = &l->brk;
  if (b->stage == STAGE_OVER) {
    return l->brk.body;
  }
  if (b->stage != STAGE_SPANS) {
    return glay_unit_add(b->top, b->tall, NULL);
  }
  const GLAY_TableTrack * last = track(l, b->end - 1);
  return glay_unit_add(last->start, last->size, NULL);
}

static bool cell_fits(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, size_t cell);
static bool before_here(GLAY_ModeStep * step, GridLocal * l, GLAY_Unit y);
static GLAY_Unit rise_of(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const GLAY_LayoutResult * res, size_t cell, GLAY_Unit start);

/* Whether a child in the flow of the cell of `res`, laid out unbroken, ends past the cell: it is sized from the cell's height, or the
   cell would be taller. */
static bool taller_child(GridLocal * l, const GLAY_LayoutResult * res) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_Unit tall = glay_fragment_size_in(f, &l->columns.flow).block_size;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Box * box = glay_fragment_box(glay_fragment_child(f, i));
    const GLAY_Unit low = glay_unit_add(glay_fragment_child_offset(f, i).block_offset,
        glay_fragment_size_in(glay_fragment_child(f, i), &l->columns.flow).block_size, &l->clamped);
    if (box && !glay__box_abspos(box) && glay_unit_cmp(low, tall) > 0) {
      return true;
    }
  }
  return false;
}

/* Ask `cell` for what of it is here. */
static GLAY_Result ask_broken(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, size_t cell, bool whole, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GLAY_TableArea * at = &l->columns.grid.areas[cell];
  const GLAY_Box * box = l->columns.boxes.cells[cell];
  GridBreak * b = &l->brk;
  GLAY_ConstraintSpace * sp = &l->child_space;
  const GLAY_BreakToken * t = cell_from(l, cell);
  const GLAY_Size all = {resolves(l, cell) ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE, resolves(l, cell) ? l->extents[cell] : glay_unit_zero()};
  const GLAY_Unit top = cell_top(l, cell), bottom = bottom_of(l);
  GLAY_Unit start, width;
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &start, &width);
  glay__child_space(&l->columns.flow, row_width(l), &all, &indefinite, width, space->environment, &l->scrollport, sp);
  sp->fixed_block.kind = GLAY_SIZE_DEFINITE;
  sp->fixed_block.value = glay_unit_max_of(glay_unit_sub(bottom, top, &l->clamped), glay_unit_zero());
  sp->flex_block = GLAY_FLEX_BLOCK_LEAST;
  sp->cell_borders = glay__table_cell_borders(&l->columns, cell);
  sp->character_axis = glay__table_character_axis(&l->columns, cell);
  sp->line_grid = glay__line_grid_at(&l->lines.grid, top);
  if (resolves(l, cell) && taller_child(l, l->record->whole.held[cell])) {
    /* It makes the cell no taller where it breaks either: each fragment of the cell is what its row has there. */
    sp->flex_block = GLAY_FLEX_BLOCK_EXACT;
  }
  if (l->lines.wrap) {
    /* What is round the table in this fragment, from the cell's place in it. */
    GLAY_LogicalRect rect = cell_rect(l, cell);
    rect.offset.block_offset = top;
    rect.size.block_size = sp->fixed_block.value;
    glay__wrap_unref(l->lines.told);
    l->lines.told = NULL;
    const GLAY_Result r = box_wrap(l, box, at->row, true, &rect, &l->lines.told, error);
    if (r != GLAY_OK) {
      return r;
    }
    sp->wrap = l->lines.told;
  }
  *glay_step_state(step) = CELL_BROKEN;
  if (whole) {
    glay_step_layout(step, box, sp);
    return GLAY_OK;
  }
  sp->fragmentainer = space->fragmentainer;
  sp->placed = space->placed;
  sp->fragmentainer.block_offset = glay_unit_add(space->fragmentainer.block_offset, top, &l->clamped);
  sp->fragmentainer.spanners = sp->fragmentainer.spanned = sp->fragmentainer.contained = false;
  sp->fragmentainer.spanner = NULL;
  sp->fragmentainer.yields = sp->fragmentainer.yields && t; /* (a row that begins goes whole) */
  /* A cell that is asked only for what is above the fragmentainer (before_here()) is in a row that ends here. So is one asked once
     more in a row that turned out not to break, in a table with a forced break: one at a cell's very start divides nothing. */
  sp->fragmentainer.whole_row = (l->forces && b->stage == STAGE_STRETCH && !b->goes_on && !cell_from(l, cell)) ||
      (b->stage != STAGE_SPANS && cell_fits(props, step, l, cell) &&
          before_here(step, l, rise_of(props, step, l, l->record->whole.held[cell], cell, top)));
  if (sp->fragmentainer.whole_row) {
    sp->flex_block = resolves(l, cell) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE; /* as where nothing breaks */
  }
  glay__fragmentainer_within(&sp->fragmentainer, &b->cloned, &l->clamped);
  if (at->row >= b->head && at->row < b->foot) {
    /* The rows have what is between the repeated header and footer. */
    sp->fragmentainer.block_offset = glay_unit_sub(sp->fragmentainer.block_offset, b->above, &l->clamped);
    sp->fragmentainer.block_size = glay_unit_sub(glay_unit_sub(sp->fragmentainer.block_size, b->above, &l->clamped), b->below, &l->clamped);
  }
  if (b->stage == STAGE_SPANS && !b->goes_on) {
    /* The break is between two rows: for a cell that spans over it the fragmentainer ends there too (css-break-4, 5.3). */
    sp->fragmentainer.block_size = glay_unit_add(sp->fragmentainer.block_offset, glay_unit_sub(bottom, top, &l->clamped), &l->clamped);
    sp->fragmentainer.endless = false;
  }
  sp->fragmentainer_start = !preceded(l, at->row) ? GLAY_FRAGMENTAINER_FIXED : t ? GLAY_FRAGMENTAINER_AFTER_EDGES : GLAY_FRAGMENTAINER_NOT_START;
  sp->stop_at = b->back;
  if (t) {
    glay_step_resume(step, box, sp, t);
    return GLAY_OK;
  }
  glay_step_layout(step, box, sp);
  return GLAY_OK;
}

static GLAY_Unit tall_of(GridLocal * l, size_t cell) {
  return glay_fragment_size_in(glay_layout_result_fragment(held(l, cell)), &l->columns.flow).block_size;
}

/* A cell that was asked has answered. */
static GLAY_Result take_broken(GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  GridBreak * b = &l->brk;
  if (!res) {
    return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
  }
  absorb(l, glay_layout_result_deps(res));
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
  GLAY_BreakPoint * better = b->back || (t && glay_break_token_before(t)) ? NULL : glay__fragmentainer_better(res);
  const size_t cell = b->list[l->cell];
  glay_break_point_unref(b->back); /* (it has been answered) */
  b->back = NULL;
  if (better) {
    /* The cells of a row break apart from each other, so each goes back to its own best point: one for all of them has no name. */
    b->back = glay_break_point_ref(better);
    return GLAY_OK;
  }
  l->cell++;
  hold(l, cell, res);
  b->tallest = glay_unit_max_of(b->tallest, o->tallest_unbreakable);
  b->cut_anywhere = b->cut_anywhere || o->cut_anywhere;
  b->trims_breaks = b->trims_breaks || o->trims_breaks;
  b->avoided = b->avoided || o->avoided;
  b->few_widows = b->few_widows || o->few_widows;
  if (o->has_shortage && (!b->has_shortage || glay_unit_cmp(o->shortage, b->shortage) < 0)) {
    b->has_shortage = true;
    b->shortage = o->shortage;
  }
  return GLAY_OK;
}

/* Ask the next of the listed cells that has to be; false: all of them are here. */
static bool ask_listed(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Result * r, GLAY_Error * error) {
  GridBreak * b = &l->brk;
  if (b->back) {
    *r = ask_broken(props, step, l, b->list[l->cell], false, error);
    return true;
  }
  for (; l->cell < b->list_count; l->cell++) {
    const size_t cell = b->list[l->cell];
    /* (In a row that turned out not to break, one that was asked to was given all of the row, with its content at the top.) */
    GLAY_AlignSafety safety;
    const bool lower = b->stage != STAGE_STRETCH || (held(l, cell) &&
        (glay_unit_cmp(tall_of(l, cell), glay_unit_sub(bottom_of(l), cell_top(l, cell), &l->clamped)) < 0 ||
            (l->forces && !b->goes_on && !cell_from(l, cell) && glay__table_cell_align(props, l->columns.boxes.cells[cell], &safety) != GLAY_TABLE_ALIGN_TOP)));
    if (!cell_whole(props, step, l, cell)) {
      if (lower) {
        *r = ask_broken(props, step, l, cell, false, error);
        return true;
      }
      continue;
    }
    /* It is all in the first fragment of its rows, and may overflow that; there is none of it in the others, but on pages, where it is
       placed again for what was not seen of it. */
    if (b->stage != STAGE_STRETCH && (!cell_from(l, cell) || (slices(step) && glay_unit_cmp(cell_sliced(l, cell), whole_tall(l, cell)) < 0))) {
      if (!cell_from(l, cell) && off_grid(l, cell, l->record->whole.held[cell])) {
        *r = ask_broken(props, step, l, cell, true, error);
        return true;
      }
      hold(l, cell, l->record->whole.held[cell]);
      b->tallest = glay_unit_max_of(b->tallest, tall_of(l, cell));
    }
    else if (b->stage == STAGE_STRETCH && lower && !b->goes_on && !cell_from(l, cell)) {
      *r = ask_broken(props, step, l, cell, true, error);
      return true;
    }
  }
  return false;
}

/* The first row that one of the listed cells begins in which can place nothing in the room there is; UINT32_MAX: none does. */
static void moved_row(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, uint32_t * out) {
  GridBreak * b = &l->brk;
  *out = UINT32_MAX;
  for (size_t k = 0; k < b->list_count; k++) {
    const size_t cell = b->list[k];
    const uint32_t y = l->columns.grid.areas[cell].row;
    if (!held(l, cell) || cell_from(l, cell)) {
      continue;
    }
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(held(l, cell)));
    bool moves = t && glay_break_token_before(t);
    if (cell_whole(props, step, l, cell) && glay_unit_cmp(glay_unit_add(cell_top(l, cell), tall_of(l, cell), &l->clamped), limit(l, y)) > 0) {
      moves = preceded(l, y);
      if (!moves && slices(step)) {
        b->foot = l->columns.grid.rows; /* it is sliced here, over all the room there is */
        b->below = glay_unit_zero();
      }
    }
    else if (cell_whole(props, step, l, cell) && b->stage == STAGE_SPANS) {
      moves = preceded(l, y); /* it has room, but the rows it needs are not here */
    }
    if (moves && y < *out) {
      *out = y;
    }
  }
}

/* The cells that end in the row being placed, and those that span on, have answered: how tall it is here, and whether it goes
   on. True: some are to be asked once more, since it is taller than they are. */
static bool row_answered(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, uint32_t y) {
  const GLAY_TableBoxes * boxes = &l->columns.boxes;
  GridBreak * b = &l->brk;
  const GLAY_Unit room = glay_unit_max_of(glay_unit_sub(limit(l, y), b->top, &l->clamped), glay_unit_zero());
  GLAY_BreakAppeal appeal = GLAY_BREAK_APPEAL_PERFECT;
  bool avoid = avoids(props, step, boxes->rows[y]) || avoids(props, step, boxes->groups[boxes->group_of_row[y]]);
  GLAY_Unit most = glay_unit_zero(), least = glay_unit_from_raw(GLAY_UNIT_MAX_RAW, NULL); /* (of those that go on: how far down the shortest reaches) */
  b->goes_on = false;
  for (size_t k = 0; k < b->list_count; k++) {
    const size_t cell = b->list[k];
    if (!held(l, cell) || cell_whole(props, step, l, cell)) {
      continue;
    }
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(held(l, cell));
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(held(l, cell)));
    most = glay_unit_max_of(most, glay_unit_sub(glay_unit_add(cell_top(l, cell), tall_of(l, cell), &l->clamped), b->top, &l->clamped));
    avoid = avoid || avoids(props, step, boxes->cells[cell]);
    if (t && !glay_break_token_ended(t)) {
      b->goes_on = true;
      least = glay_unit_min_of(least, glay_unit_sub(glay_unit_add(cell_top(l, cell), tall_of(l, cell), &l->clamped), b->top, &l->clamped));
      if (glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED) {
        b->wish = glay_break_token_wish(t);
      }
      appeal = o->break_appeal < appeal ? o->break_appeal : appeal;
    }
  }
  /* What no break divides may overflow the fragmentainer in a cell, and be all of the row's height or more: it is done then. */
  b->goes_on = b->goes_on || glay_unit_cmp(b->rest, glay_unit_max_of(room, most)) > 0;
  /* What overflows the fragmentainer undivided is in the row's height there all the same, and is that much of the height it was to
     have: Chromium, where Firefox does not divide such a row, and the text says nothing of it (css-break-3 4.4). Where a shorter
     cell goes on, it is the room that is done, and that cell has all the rest of its content (Chromium too). A fragmentainer without an end
     (GLAY_Fragmentainer::endless) has no room to fill: only a forced break ends it, and the row there is as tall as its cells are, which is
     what the whole table gave it, or what they hold (Chromium). */
  const GLAY_Unit done = glay_step_space(step)->fragmentainer.endless ? most : glay_unit_cmp(least, most) < 0 ? room : glay_unit_max_of(most, room);
  b->tall = b->goes_on ? done : glay_unit_max_of(most, b->rest);
  if (b->stage == STAGE_ROW) {
    b->stage = STAGE_STRETCH;
    l->cell = 0;
    return true;
  }
  for (size_t k = 0; k < b->live_count; k++) {
    avoid = avoid || avoids(props, step, boxes->cells[b->live[k]]);
  }
  b->stage = STAGE_ROWS;
  if (b->goes_on) {
    stop_rows(l, avoid && appeal > GLAY_BREAK_APPEAL_AVOIDED ? GLAY_BREAK_APPEAL_AVOIDED : appeal);
  }
  return false;
}

/* In a table without rows, what is left of its height. (After its last row a table has only its end edges left.) */
static GLAY_Unit rowless(GridLocal * l) {
  const GridLocal * w = &l->record->whole;
  const GLAY_Unit all = glay_unit_add(w->start, w->block, &l->clamped);
  const GLAY_Unit done = l->brk.from ? glay_break_token_consumed_block_size(l->brk.from) : glay_unit_zero();
  return l->columns.grid.rows ? glay_unit_zero() : glay_unit_max_of(glay_unit_sub(all, done, &l->clamped), glay_unit_zero());
}

/* How far down the content of `cell`, laid out whole to `res`, reaches from its start, where it overflows it. */
static GLAY_Unit reach_of(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const GLAY_LayoutResult * res, size_t cell) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  if (glay_fragment_scroll(f) || cell_whole(props, step, l, cell)) {
    return glay_unit_zero();
  }
  const GLAY_LogicalRect o = glay_fragment_overflow(f);
  return glay_unit_add(o.offset.block_offset, o.size.block_size, &l->clamped);
}

/* Where the content of `cell`, which is at `start` and laid out whole to `res`, begins from the table's start, where that is above it: 0, or less. */
static GLAY_Unit rise_of(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const GLAY_LayoutResult * res, size_t cell, GLAY_Unit start) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  return glay_fragment_scroll(f) || cell_whole(props, step, l, cell) ? glay_unit_zero()
      : glay_unit_min_of(glay_unit_add(start, glay_fragment_overflow(f).offset.block_offset, &l->clamped), glay_unit_zero());
}

/* Whether what is at `y` from the table's start is above the fragmentainer it begins in, and there is one before that: a positioned box in a cell
   that is there begins in that one, which a cell that is not divided does not find. */
static bool before_here(GLAY_ModeStep * step, GridLocal * l, GLAY_Unit y) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  return space->fragmentainer.later && glay_unit_cmp(glay_unit_add(space->fragmentainer.block_offset, y, &l->clamped), glay_unit_zero()) < 0;
}

/* Whether no break is to divide a cell that ends in the row being placed: it began here, its rows are as tall as in the whole
   table, and neither a forced break in it nor its overflow is to break. */
static bool cell_fits(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, size_t cell) {
  const uint32_t y = l->columns.grid.areas[cell].row;
  return y >= l->brk.first && !cell_from(l, cell) && !off_grid(l, cell, l->record->whole.held[cell]) && (l->columns.grid.areas[cell].rows == 1 || y >= l->brk.grown) &&
      glay_unit_cmp(glay_unit_add(cell_top(l, cell), reach_of(props, step, l, l->record->whole.held[cell], cell), &l->clamped), limit(l, y)) <= 0 &&
      !(l->forces && glay__break_forces(props, &l->columns.flow, &glay_step_space(step)->fragmentainer,
          l->columns.boxes.cells[cell]));
}

/* Whether such a cell is as in the whole table: it also has nothing above the fragmentainer to go back to the one before. */
static bool cell_same(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, size_t cell) {
  return cell_fits(props, step, l, cell) &&
      !before_here(step, l, rise_of(props, step, l, l->record->whole.held[cell], cell, cell_top(l, cell)));
}

/* Whether a cell that avoids breaks in it spans over the next row's start. */
static bool spans_avoid(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l) {
  for (size_t k = 0; k < l->brk.live_count; k++) {
    if (avoids(props, step, l->columns.boxes.cells[l->brk.live[k]])) {
      return true;
    }
  }
  return false;
}

/* List the cells that end in row `y`, and take them off those that span on; the row's own that span join these. */
static GLAY_Result row_cells(GridLocal * l, uint32_t y, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  GridBreak * b = &l->brk;
  const size_t own = g->first_cell[y + 1] - g->first_cell[y];
  size_t kept = 0;
  GLAY_Result r;
  b->list_count = 0;
  l->cell = 0;
  if ((r = list_room(l, &b->list, &b->list_cap, b->live_count + own, error)) != GLAY_OK ||
      (r = list_room(l, &b->live, &b->live_cap, b->live_count + own, error)) != GLAY_OK) {
    return r;
  }
  for (size_t k = 0; k < b->live_count; k++) {
    if (end_of(l, b->live[k]) == y + 1) {
      b->list[b->list_count++] = b->live[k];
    }
    else {
      b->live[kept++] = b->live[k];
    }
  }
  b->live_count = kept;
  for (uint32_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
    if (g->areas[i].rows > 1) {
      b->live[b->live_count++] = i;
    }
    else {
      b->list[b->list_count++] = i;
    }
  }
  return GLAY_OK;
}

/* Row `y` is not here after all, nor any after it: a cell that begins in it can place nothing. */
static GLAY_Result go_back(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, uint32_t y, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  GridBreak * b = &l->brk;
  b->stage = STAGE_ROWS;
  b->stopped = b->goes_on = b->passed = false;
  b->best = b->took = GLAY_BREAK_APPEAL_LAST_RESORT;
  memset(&b->wish, 0, sizeof b->wish);
  for (size_t i = g->first_cell[y] - l->cell_base; i < b->held_count; i++) {
    glay_layout_result_unref(l->held[i]);
    l->held[i] = NULL;
  }
  b->end = y <= b->least ? b->first : y;
  b->live_count = 0;
  if (!preceded(l, y)) {
    return fail(error, GLAY_ERR_INTERNAL, "A cell did not begin in an empty fragmentainer");
  }
  if (y <= b->least) {
    b->push = true;
    return GLAY_OK;
  }
  const size_t before = g->first_cell[y] - l->cell_base;
  const GLAY_Result r = list_room(l, &b->live, &b->live_cap, b->open_count + before, error);
  if (r != GLAY_OK) {
    return r;
  }
  for (size_t k = 0; k < b->open_count + before; k++) {
    const size_t cell = k < b->open_count ? b->open[k] : l->cell_base + k - b->open_count;
    if (end_of(l, cell) > y) {
      hold(l, cell, NULL);
      b->live[b->live_count++] = (uint32_t)cell;
    }
  }
  /* The best break passed is one before it. */
  uint32_t spanned = 0;
  size_t k = 0;
  for (uint32_t x = b->first + 1; x <= y; x++) {
    for (; k < b->open_count + (g->first_cell[x] - l->cell_base); k++) {
      const size_t cell = k < b->open_count ? b->open[k] : l->cell_base + k - b->open_count;
      if (end_of(l, cell) > spanned && g->areas[cell].rows > 1 && avoids(props, step, l->columns.boxes.cells[cell])) {
        spanned = end_of(l, cell);
      }
    }
    const GLAY_BreakAppeal appeal = appeal_before(props, step, l, x, spanned > x);
    if (x == y) {
      stop_rows(l, appeal);
    }
    else if (x > b->least && (!b->passed || appeal >= b->best)) {
      b->passed = true;
      b->best = appeal;
      b->best_row = x;
    }
  }
  return GLAY_OK;
}

/* Decide on the next row: it stops the fragment, or it is placed as in the whole table, or its cells are to be asked. */
static GLAY_Result next_row(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_BreakPoint * stop = glay_step_space(step)->stop_at;
  const GLAY_TableGrid * g = &l->columns.grid;
  GridBreak * b = &l->brk;
  const uint32_t y = b->end;
  const GLAY_TableTrack * t = &l->record->whole.tracks[y];
  const bool begun = row_begun(l, y);
  const GLAY_BreakAppeal before = y > b->least ? appeal_before(props, step, l, y, spans_avoid(props, step, l)) : GLAY_BREAK_APPEAL_LAST_RESORT;
  GLAY_BreakWish wish = l->forces && y > b->first ? wish_before(props, step, l, y) : (GLAY_BreakWish){0, 0, 0};
  const GLAY_Unit left = limit(l, y);
  GLAY_Result r;
  b->rest = rest_of(l, y, begun);
  b->top = begun ? b->body : glay_unit_sub(t->start, b->lift, &l->clamped);
  if (!wish.force && y == b->barred && y > b->least) {
    b->has_shortage = true;
    b->shortage = b->lacks;
    stop_rows(l, before);
    return GLAY_OK;
  }
  const GLAY_Unit rest = b->rest;
  if (l->lines.grid.active) {
    /* As tall as where it is now makes it; a row that goes before a break has no edge to be on the grid. */
    const GLAY_Unit bare = l->snapped ? glay_unit_max_of(glay_unit_sub(rest, l->snapped[y], &l->clamped), glay_unit_zero()) : rest;
    const GLAY_Unit bottom = glay_unit_add(b->top, bare, &l->clamped);
    const GLAY_Unit with = glay_unit_add(bare, row_added(props, l, y, bottom, row_spacing(l)), &l->clamped);
    const GLAY_Unit over = glay_unit_sub(glay_unit_add(b->top, with, &l->clamped), limit(l, y), &l->clamped);
    b->rest = glay_unit_cmp(over, glay_unit_zero()) > 0 ? bare : with;
    if (glay_unit_cmp(b->rest, with) != 0) {
      b->barred = y + 1;
      b->lacks = over;
    }
  }
  if (wish.force && glay__break_wish_here(&glay_step_space(step)->fragmentainer, &wish)) {
    b->wish = wish;
    stop_rows(l, GLAY_BREAK_APPEAL_PERFECT);
    return GLAY_OK;
  }
  if (stop && y > b->least && glay_break_point_place(stop) == GLAY_BREAK_BEFORE_ROW && glay_break_point_index(stop) == y) {
    stop_rows(l, before);
    return GLAY_OK;
  }
  const GLAY_Unit end = glay_unit_add(b->top, b->rest, &l->clamped);
  const GLAY_Unit needed = y + 1 == g->rows ? glay_unit_add(end, end_edges(l), &l->clamped) : end;
  const bool fits = glay_unit_cmp(end, left) <= 0;
  if (preceded(l, y) && glay_unit_cmp(needed, left) > 0 && (glay_unit_cmp(b->top, left) >= 0 || fits)) {
    /* No room for any of it, or none for the table's end edges, before which no break is. (A row of no
       height at the very end takes none.) */
    if (y <= b->least) {
      b->push = true;
      b->end = b->first;
      return GLAY_OK;
    }
    b->has_shortage = true;
    b->shortage = glay_unit_sub(needed, left, &l->clamped);
    stop_rows(l, before);
    return GLAY_OK;
  }
  if (y > b->least && (!b->passed || before >= b->best)) {
    b->passed = true;
    b->best = before;
    b->best_row = y;
  }
  if (!b->from && !t->collapsed && glay_unit_cmp(needed, left) > 0 && glay_unit_cmp(b->top, left) >= 0 &&
      glay_unit_cmp(b->top, glay_unit_zero()) > 0) {
    stop_rows(l, GLAY_BREAK_APPEAL_LAST_RESORT); /* the table's start edges fill the fragmentainer */
    return GLAY_OK;
  }
  if ((r = reserve(l, y, error)) != GLAY_OK || (r = row_cells(l, y, error)) != GLAY_OK) {
    return r;
  }
  bool same = !begun && (fits || t->collapsed) && glay_unit_cmp(b->rest, rest) == 0;
  for (size_t k = 0; same && k < b->list_count; k++) {
    same = cell_same(props, step, l, b->list[k]) || (t->collapsed && !cell_from(l, b->list[k]) && g->areas[b->list[k]].row == y);
  }
  b->tall = same ? b->rest : glay_unit_min_of(b->rest, glay_unit_max_of(glay_unit_sub(left, b->top, &l->clamped), glay_unit_zero()));
  if (!same) {
    b->stage = STAGE_ROW;
    return GLAY_OK;
  }
  for (size_t k = 0; k < b->list_count; k++) {
    hold(l, b->list[k], l->record->whole.held[b->list[k]]);
  }
  if (avoids(props, step, l->columns.boxes.rows[y])) {
    b->tallest = glay_unit_max_of(b->tallest, b->rest);
  }
  return GLAY_OK;
}

/* The row being placed is here, `tall` high. */
static void row_here(GridLocal * l) {
  GridBreak * b = &l->brk;
  const uint32_t y = b->end;
  const GLAY_TableTrack * was = &l->record->whole.tracks[y];
  GLAY_TableTrack * t = &l->tracks[y - l->row_base];
  *t = *was;
  t->start = b->top;
  t->size = b->tall;
  if (glay_unit_cmp(b->tall, was->size) != 0) {
    b->grown = y + 1;
  }
  b->lift = glay_unit_sub(glay_unit_add(was->start, was->size, &l->clamped), glay_unit_add(b->top, b->tall, &l->clamped), &l->clamped);
  b->end = y + 1;
}

/* Which cells go on after the rows of this fragment, for the token. */
static GLAY_Result find_out(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  GridBreak * b = &l->brk;
  /* (What is repeated is not among them.) */
  const uint32_t next = b->goes_on ? b->end - 1 : b->end; /* the row the next fragment begins with */
  const size_t own = g->rows && next > b->first ? g->first_cell[next] - l->cell_base : 0;
  for (int fill = 0; fill < 2; fill++) {
    size_t n = 0;
    for (size_t k = 0; k < b->open_count + own; k++) {
      const size_t cell = k < b->open_count ? b->open[k] : l->cell_base + k - b->open_count;
      const GLAY_LayoutResult * res = held(l, cell);
      if (res && (glay_fragment_break_token(glay_layout_result_fragment(res)) || (end_of(l, cell) > next && (slices(step) || !cell_whole(props, step, l, cell))))) {
        if (fill) {
          b->out[n] = (uint32_t)cell;
        }
        n++;
      }
    }
    if (!n) {
      return GLAY_OK;
    }
    if (!fill && !(b->out = (uint32_t *)take(l->allocator, n, sizeof *b->out))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory for the cells of a table that breaks");
    }
    b->out_count = fill ? n : 0;
  }
  return GLAY_OK;
}

/* Of rows `from` to `to` of the whole table, how tall they are together. */
static GLAY_Unit height_of(const GridLocal * l, uint32_t from, uint32_t to) {
  const GLAY_TableTrack * t = (l->record ? l->record->whole.tracks : l->tracks);
  return from < to ? glay_unit_sub(glay_unit_add(t[to - 1].start, t[to - 1].size, NULL), t[from].start, NULL) : glay_unit_zero();
}

/* Whether the first or the last group of the table is a header or a footer that may be repeated: css-tables-3, "Repeating headers across
   pages", but for its size. */
static bool may_repeat(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, bool head) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  if (!b->group_count) {
    return false;
  }
  const size_t g = head ? 0 : b->group_count - 1;
  return b->groups[g] && l->groups[g].rows && avoids(props, step, b->groups[g]) &&
      glay__box_table(b->groups[g])->part == (head ? GLAY_TABLE_BOX_HEADER_GROUP : GLAY_TABLE_BOX_FOOTER_GROUP);
}

static bool repeated_part(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, const GLAY_Box * box) {
  const GLAY_Box * group = glay__box_table(box)->part == GLAY_TABLE_BOX_ROW ? glay_box_parent(box) : box;
  const GLAY_TableBoxes * b = &l->columns.boxes;
  if (!l->brk.on || !b->group_count) {
    return false;
  }
  return (group == b->groups[0] && (l->brk.small & 1) && may_repeat(props, step, l, true)) ||
      (group == b->groups[b->group_count - 1] && (l->brk.small & 2) && may_repeat(props, step, l, false));
}

/* Whether a caption is above the grid `box`: the table's fragment then holds something before the rows, and both pinned browsers
   leave a header alone under it where they would else begin the table on the next page. */
static bool captioned_above(const GLAY_FlowProps * props, const GLAY_Box * box) {
  for (const GLAY_Box * c = glay_box_next_sibling(box); c; c = glay_box_next_sibling(c)) {
    if (!glay__table_caption_below(props, c)) {
      return true;
    }
  }
  return false;
}

/* In the collapsed model the table's halves of its first and last borders are repeated with the header and the footer (Chromium). */
static GLAY_Unit edge_again(const GridLocal * l, bool head) {
  const GLAY_Edges * e = &l->record->whole.border;
  return !l->columns.collapsed || glay_unit_cmp(head ? l->brk.cloned.start : l->brk.cloned.end, glay_unit_zero()) > 0 ? glay_unit_zero() : head ? e->block_start : e->block_end;
}

/* Whether a cell that no break divides goes on here from an earlier page. */
static bool slice_here(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l) {
  const GridBreak * b = &l->brk;
  const uint32_t * f = l->columns.grid.first_cell;
  if (!slices(step) || !b->from) {
    return false;
  }
  const size_t own = b->was.begun ? f[b->first + 1] - f[b->first] : 0;
  for (size_t k = 0; k < b->open_count + own; k++) {
    const size_t cell = k < b->open_count ? b->open[k] : f[b->first] + k - b->open_count;
    if (cell_whole(props, step, l, cell) && glay_unit_cmp(cell_sliced(l, cell), whole_tall(l, cell)) < 0) {
      return true;
    }
  }
  return false;
}

/* Whether what is `tall` may be repeated in a fragmentainer that is `all` high, for its size: one that takes at most a quarter of it. `bit` is the
   header's or the footer's in TableBreakData. "The height required to do so" is by css-tables-3 a part "of the page height", of each page. Of
   columns that differ, as those in what is left of an outer fragmentainer do, it does not speak: that where the table begins decides (Chromium). */
static bool small_enough(GLAY_ModeStep * step, GridBreak * b, GLAY_Unit tall, GLAY_Unit all, uint32_t bit) {
  const bool given = b->from && glay_step_space(step)->fragmentainer.kind != GLAY_FRAGMENTATION_PAGE;
  const bool small = given ? (b->was.small & bit) != 0 : (int64_t)glay_unit_to_raw(tall) * 4 <= glay_unit_to_raw(all);
  b->small |= small ? bit : 0;
  return small;
}

/* Which of the two are repeated in this fragmentainer: those small enough, if rows have room between them. */
static void find_repeated(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l) {
  GridBreak * b = &l->brk;
  const uint32_t rows = l->columns.grid.rows;
  const GLAY_Unit all = glay_step_space(step)->fragmentainer.block_size;
  /* (A table that goes on is at the top of a fragmentainer, but for one in a region that begins farther down.) */
  const GLAY_Unit down = b->from ? glay_unit_max_of(glay_step_space(step)->fragmentainer.block_offset, glay_unit_zero()) : glay_unit_zero();
  const GLAY_Unit within = glay_unit_sub(glay_unit_sub(all, down, &l->clamped), glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped), &l->clamped);
  b->head = b->small = 0;
  b->foot = rows;
  b->above = b->below = glay_unit_zero();
  if (!slice_here(props, step, l) && may_repeat(props, step, l, true)) {
    const GLAY_Unit tall = height_of(l, 0, l->groups[0].rows), takes = glay_unit_add(glay_unit_add(tall, row_spacing(l), &l->clamped), edge_again(l, true), &l->clamped);
    /* (Where a cell of it goes on itself, it is not over yet. And what is sliced has the whole page.) */
    if (small_enough(step, b, tall, all, 1) && glay_unit_cmp(takes, within) < 0 &&
        !(b->from && (b->was.row < l->groups[0].rows || (b->open_count && b->open[0] < l->columns.grid.first_cell[l->groups[0].rows])))) {
      b->head = l->groups[0].rows;
      b->above = takes;
    }
  }
  if (!slice_here(props, step, l) && may_repeat(props, step, l, false)) {
    const uint32_t foot = l->group_first[l->columns.boxes.group_count - 1];
    const GLAY_Unit tall = height_of(l, foot, rows), takes = glay_unit_add(glay_unit_add(tall, row_spacing(l), &l->clamped), edge_again(l, false), &l->clamped);
    if (small_enough(step, b, tall, all, 2) && foot > b->head && foot > b->first &&
        glay_unit_cmp(glay_unit_add(b->above, takes, &l->clamped), within) < 0) {
      b->foot = foot;
      b->below = takes;
    }
  }
}

/* Say where the rows of the repeated header or footer are, the first of them at `start`. */
static GLAY_Result repeat(GridLocal * l, bool head, GLAY_Unit start, GLAY_Error * error) {
  GridBreak * b = &l->brk;
  const uint32_t from = head ? 0 : b->foot, to = head ? b->head : l->columns.grid.rows;
  const GLAY_TableTrack * was = l->record->whole.tracks;
  if (!b->again && !(b->again = (GLAY_TableTrack *)take(l->allocator, (size_t)b->head + (l->columns.grid.rows - b->foot), sizeof *b->again))) {
    return fail(error, GLAY_ERR_OOM, "Out of memory for a table's repeated rows");
  }
  for (uint32_t y = from; y < to; y++) {
    GLAY_TableTrack * t = &b->again[head ? y : b->head + y - b->foot];
    *t = was[y];
    t->start = glay_unit_add(start, glay_unit_sub(was[y].start, was[from].start, &l->clamped), &l->clamped);
  }
  *(head ? &b->head_here : &b->foot_here) = true;
  return GLAY_OK;
}

/* Put the repeated footer after the rows that are here, where others are left: right after them, and in the fragmentainer (Chromium). A break
   right before the footer leaves it to the next one, and it does not go on alone. */
static GLAY_Result put_foot(GridLocal * l, GLAY_Error * error) {
  GridBreak * b = &l->brk;
  if (b->push || !b->stopped || b->foot == l->columns.grid.rows || b->end == b->first || b->end < b->head || b->end > b->foot ||
      (b->end == b->foot && !b->goes_on)) {
    return GLAY_OK;
  }
  const GLAY_TableTrack * last = track(l, b->end - 1);
  const GLAY_Unit after = glay_unit_add(glay_unit_add(last->start, last->size, &l->clamped), b->goes_on ? glay_unit_zero() : row_spacing(l), &l->clamped);
  return repeat(l, false, glay_unit_min_of(after,
      glay_unit_sub(glay_unit_sub(b->left, height_of(l, b->foot, l->columns.grid.rows), &l->clamped), edge_again(l, false), &l->clamped)), error);
}

/* Place the rows that are in this fragment, from where `l` is. `*asked`: a cell is being laid out. */
static GLAY_Result break_rows(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, bool * asked, GLAY_Error * error) {
  const uint32_t rows = l->columns.grid.rows;
  GridBreak * b = &l->brk;
  const GLAY_Unit tail = end_edges(l), zero = glay_unit_zero();
  uint32_t back;
  GLAY_Result r = GLAY_OK;
  if (b->first == rows && glay_unit_cmp(b->left, zero) <= 0 && preceded(l, rows)) {
    b->push = true;
  }
  else if (b->first == rows && !b->ended && glay_unit_cmp(rowless(l), zero) > 0 && glay_unit_cmp(b->left, zero) > 0 &&
      glay_unit_cmp(glay_unit_add(rowless(l), tail, &l->clamped), b->left) > 0) {
    stop_rows(l, GLAY_BREAK_APPEAL_PERFECT);
  }
  for (;;) {
    if (b->stage != STAGE_ROWS) {
      GLAY_Result r = GLAY_OK;
      if (ask_listed(props, step, l, &r, error)) {
        *asked = true;
        return r;
      }
      if (b->stage == STAGE_OVER) {
        b->stage = STAGE_ROWS;
        continue;
      }
      if (b->stage != STAGE_STRETCH) {
        moved_row(props, step, l, &back);
        if (back != UINT32_MAX && (r = go_back(props, step, l, back, error)) != GLAY_OK) {
          return r;
        }
        if (back != UINT32_MAX) {
          continue;
        }
      }
      if (b->stage == STAGE_SPANS) {
        break;
      }
      if (row_answered(props, step, l, b->end)) {
        continue;
      }
      row_here(l);
    }
    if (!b->stopped && !b->push && b->end < rows) {
      if ((r = next_row(props, step, l, error)) != GLAY_OK) {
        return r;
      }
      if (b->stage == STAGE_ROWS && !b->stopped && !b->push) {
        row_here(l);
      }
      continue;
    }
    if (!b->stopped && !b->push && b->end > b->first) {
      const GLAY_TableTrack * last = track(l, rows - 1);
      if (glay_unit_cmp(tail, zero) > 0 &&
          glay_unit_cmp(glay_unit_add(glay_unit_add(last->start, last->size, &l->clamped), tail, &l->clamped), b->left) > 0) {
        stop_rows(l, GLAY_BREAK_APPEAL_LAST_RESORT); /* all its rows are here, and its end edges go on alone */
      }
    }
    if (b->push || !b->live_count || b->end == b->first) {
      break;
    }
    /* The cells that span on past the rows that are here. */
    if ((r = list_room(l, &b->list, &b->list_cap, b->live_count, error)) != GLAY_OK) {
      return r;
    }
    memcpy(b->list, b->live, b->live_count * sizeof *b->list);
    b->list_count = b->live_count;
    b->stage = STAGE_SPANS;
    l->cell = 0;
  }
  b->stage = STAGE_ROWS;
  if (b->push || (r = find_out(props, step, l, error)) != GLAY_OK) {
    return r;
  }
  return put_foot(l, error);
}

/* The whole table is known, or was when the first of its fragments was laid out: whether it breaks here, and where it goes on. */
static GLAY_Result break_begin(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GridBreak * b = &l->brk;
  const GLAY_BreakToken * from = glay_step_op(step) == GLAY_OP_RESUME && !glay_break_token_before(glay_step_break_token(step))
      ? glay_step_break_token(step) : NULL;
  GLAY_Result r;
  size_t size;
  if (space->fragmentainer.kind == GLAY_FRAGMENTATION_NONE) {
    return from ? fail(error, GLAY_ERR_INTERNAL, "A table was resumed outside a fragmentainer") : GLAY_OK;
  }
  b->from = from;
  b->start = space->fragmentainer_start;
  b->left = glay_unit_sub(space->fragmentainer.block_size, space->fragmentainer.block_offset, &l->clamped);
  /* A table that begins where the fragmentainer has ended, or past that, has something before it, whatever its parent says of
     its start and whether or not it goes on from another. */
  b->past = glay_unit_cmp(space->fragmentainer.block_offset, glay_unit_zero()) > 0 &&
      glay_unit_cmp(space->fragmentainer.block_offset, space->fragmentainer.block_size) >= 0;
  if (!from) {
    const GLAY_Unit all = glay_unit_add(glay_unit_add(l->start, l->block, &l->clamped),
        glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
    b->reach = all;
    for (size_t i = 0; i < l->columns.grid.cells; i++) {
      const GLAY_TableTrack * t = &l->tracks[l->columns.grid.areas[i].row];
      if (!t->collapsed) {
        b->reach = glay_unit_max_of(b->reach, glay_unit_add(t->start, reach_of(props, step, l, l->held[i], i), &l->clamped));
        b->rise = glay_unit_min_of(b->rise, rise_of(props, step, l, l->held[i], i, t->start));
      }
    }
    l->forces = glay__break_forces(props, &l->columns.flow, &space->fragmentainer, glay_step_box(step));
    if (!l->forces && glay_unit_cmp(b->reach, b->left) <= 0 && !space->stop_at && !before_here(step, l, b->rise)) {
      const uint32_t least = may_repeat(props, step, l, true) ? l->groups[0].rows : 0; /* (whatever its size) */
      uint32_t spanned = 0; /* the row after the last that a cell which avoids breaks spans */
      size_t i = 0;
      for (uint32_t y = 1; y < l->columns.grid.rows; y++) {
        for (; i < l->columns.grid.first_cell[y]; i++) {
          const GLAY_TableArea * at = &l->columns.grid.areas[i];
          if (at->rows > 1 && at->row + at->rows > spanned && avoids(props, step, l->columns.boxes.cells[i])) {
            spanned = at->row + at->rows;
          }
        }
        const GLAY_BreakAppeal appeal = appeal_before(props, step, l, y, spanned > y);
        if (y > least && (!b->passed || appeal >= b->best)) {
          b->passed = true;
          b->best = appeal;
          b->best_row = y;
        }
      }
      return GLAY_OK;
    }
  }
  else {
    const char * data = (const char *)glay_break_token_data(from, &size);
    if (!data || size < sizeof b->was) {
      return fail(error, GLAY_ERR_INTERNAL, "A table was resumed from another box's break token");
    }
    memcpy(&b->was, data, sizeof b->was);
    if (b->was.row > l->columns.grid.rows || size != sizeof b->was + b->was.open * sizeof(TableOpenCell) ||
        glay_break_token_child_count(from) < b->was.open) {
      return fail(error, GLAY_ERR_INTERNAL, "A table was resumed from another box's break token");
    }
    b->ended = glay_break_token_ended(from);
  }
  if (!l->record && (r = record_make(l, glay_step_box(step), from, error)) != GLAY_OK) {
    return r;
  }
  b->on = true;
  /* The rows of a record were found with what the step asked then; only the last fragment is stepped, and asks again. */
  l->padding.block_end = glay_unit_add(glay_unit_sub(l->padding.block_end, l->step_end, &l->clamped), space->table_step.block_end, &l->clamped);
  b->step_more = glay_unit_sub(space->table_step.block_end, l->step_end, &l->clamped);
  l->step_end = space->table_step.block_end;
  l->lines.grid = space->line_grid; /* (of this fragment, which the grid "is restarted" in) */
  if (!l->lines.props) { /* (a later piece, from what was recorded) */
    l->lines.props = props;
    l->lines.wrap = space->wrap;
    l->lines.part_count = l->columns.boxes.row_count + l->columns.boxes.group_count;
  }
  if ((r = open_take(l, error)) != GLAY_OK) {
    return r;
  }
  b->first = b->end = l->row_base = l->row_at = b->was.row;
  const bool rows = b->first < l->columns.grid.rows;
  l->cell_base = l->columns.grid.rows ? l->columns.grid.first_cell[b->first] : 0;
  l->group_at = b->open_count ? l->columns.boxes.group_of_row[l->columns.grid.areas[b->open[0]].row]
      : rows ? l->columns.boxes.group_of_row[b->first] : from ? l->columns.boxes.group_count : 0;
  while (from && !b->ended && !b->was.begun && l->group_at && !l->groups[l->group_at - 1].rows && l->group_first[l->group_at - 1] == b->first) {
    l->group_at--; /* one without rows, right after the break */
  }
  b->cloned = glay__fragment_edges(props, glay_box_anonymous(glay_step_box(step)) ? NULL : glay__block_style_of(glay_step_box(step)), from,
      &l->border, &l->padding, &l->clamped);
  b->left = glay_unit_sub(b->left, b->cloned.end, &l->clamped);
  find_repeated(props, step, l);
  b->least = from ? b->first : captioned_above(props, glay_step_box(step)) ? 0 : b->head;
  b->body = l->start;
  if (from) {
    /* Neither the edges before the rows nor the spacing before the first of these are here again. */
    l->start = b->body = b->cloned.start;
    if (rows && !b->ended && b->head) {
      const GLAY_Unit edge = edge_again(l, true);
      l->start = glay_unit_add(l->start, edge, &l->clamped);
      l->border.block_start = glay_unit_add(l->border.block_start, edge, &l->clamped);
      if ((r = repeat(l, true, l->start, error)) != GLAY_OK) {
        return r;
      }
      b->body = glay_unit_add(b->cloned.start, b->above, &l->clamped);
      b->next_group = l->group_at;
      l->group_at = 0;
    }
    b->lift = rows ? glay_unit_sub(l->record->whole.tracks[b->first].start, b->body, &l->clamped) : glay_unit_zero();
  }
  return GLAY_OK;
}

/* The rows are placed: how tall the grid is here. */
static void break_size(GridLocal * l, bool endless) {
  GridBreak * b = &l->brk;
  const GLAY_TableTrack * last = b->end > b->first ? track(l, b->end - 1) : NULL;
  const GLAY_Unit reached = last ? glay_unit_add(last->start, last->size, &l->clamped) : b->body;
  if (b->stopped) {
    /* "its content box extends to fill any remaining fragmentainer extent" (css-break-4, 5.3) */
    if (!glay_unit_cmp(b->cloned.end, glay_unit_zero())) {
      l->border.block_end = b->foot_here ? edge_again(l, false) : glay_unit_zero();
      l->padding.block_end = glay_unit_zero();
    }
    /* (One without an end has nothing to fill: the fragment ends after its rows, and a repeated footer under them.) */
    const GLAY_Unit end = !endless ? glay_unit_max_of(b->left, reached) : b->foot_here ? glay_unit_add(reached, b->below, &l->clamped) : reached;
    l->block = glay_unit_sub(glay_unit_sub(end, l->start, &l->clamped), b->foot_here ? edge_again(l, false) : glay_unit_zero(), &l->clamped);
    return;
  }
  if (b->ended) {
    l->block = glay_unit_zero();
    return;
  }
  const GLAY_Unit after = last ? glay_unit_add(reached, end_edges(l), &l->clamped) : glay_unit_zero();
  const GLAY_Unit end = !last ? glay_unit_max_of(rowless(l), l->start)
      : glay_unit_add(reached, glay_unit_max_of(glay_unit_min_of(end_gap(l), glay_unit_sub(b->left, after, &l->clamped)), glay_unit_zero()), &l->clamped);
  l->block = glay_unit_sub(end, l->start, &l->clamped);
}

/* The token of a cell that goes on. Where its content is all laid out, that is what its rows have left of their height. */
static GLAY_Result cell_token(GridLocal * l, size_t cell, GLAY_BreakToken ** out, GLAY_Error * error) {
  const GLAY_LayoutResult * res = held(l, cell);
  const GLAY_BreakToken * t = res ? glay_fragment_break_token(glay_layout_result_fragment(res)) : NULL, * was = cell_from(l, cell);
  BlockBreakData data;
  GLAY_BreakTokenInit init;
  if (t) {
    *out = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
    return GLAY_OK;
  }
  memset(&data, 0, sizeof data);
  memset(&init, 0, sizeof init);
  init.box = l->columns.boxes.cells[cell];
  /* (Of one that is placed whole, what its rows had room for.) */
  init.consumed_block_size = glay_unit_add(was ? glay_break_token_consumed_block_size(was) : glay_unit_zero(),
      !res ? glay_unit_zero() : res == l->record->whole.held[cell] ? cell_rect(l, cell).size.block_size : tall_of(l, cell), &l->clamped);
  init.data = &data;
  init.data_size = sizeof data;
  init.finished = true;
  return glay_break_token_create(l->allocator, &init, out, error);
}

/* Say of the grid's fragment which of them it is, and where the table goes on. */
static GLAY_Result break_mark(GLAY_ModeStep * step, GridLocal * l, GLAY_Unit size, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GridBreak * b = &l->brk;
  const GLAY_Unit before = b->from ? glay_break_token_consumed_block_size(b->from) : glay_unit_zero();
  GLAY_BreakToken ** cells = NULL;
  GLAY_BreakToken * t = NULL;
  GLAY_BreakTokenInit init;
  TableBreakData data;
  char * bytes = NULL;
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  if (!b->on || (b->from && (r = glay_fragment_builder_set_part(l->whole.builder, GLAY_FRAGMENT_CONTINUED, before, error)) != GLAY_OK) ||
      !(b->stopped || b->push || b->out_count)) {
    return r;
  }
  memset(&init, 0, sizeof init);
  memset(&data, 0, sizeof data);
  init.box = glay_step_box(step);
  init.before = b->push;
  init.cause = b->wish.force ? GLAY_BREAK_CAUSE_FORCED : GLAY_BREAK_CAUSE_ROOM;
  init.wish = b->wish;
  if (!b->push) {
    init.ended = !b->stopped; /* only what overflows its cells is left */
    data.row = b->end;
    if (b->goes_on) {
      const GLAY_Unit all = l->record->whole.tracks[--data.row].size;
      const GLAY_Unit left = glay_unit_max_of(glay_unit_sub(b->rest, b->tall, &l->clamped), glay_unit_zero());
      data.begun = 1;
      data.of = glay_unit_to_raw(all);
      data.done = glay_unit_to_raw(glay_unit_sub(all, left, &l->clamped));
      n = l->columns.grid.first_cell[data.row + 1] - l->columns.grid.first_cell[data.row];
    }
    if (b->stopped && data.row < l->columns.boxes.row_count) {
      const GLAY_TableBoxes * boxes = &l->columns.boxes;
      data.next = boxes->rows[data.row] ? boxes->rows[data.row] : boxes->groups[boxes->group_of_row[data.row]];
    }
    data.repeated = glay_unit_to_raw(glay_unit_add(glay_unit_from_raw(b->was.repeated, NULL), glay_unit_add(b->cloned.start, b->cloned.end, &l->clamped), &l->clamped));
    data.open = (uint32_t)b->out_count;
    data.foot = b->was.foot || b->foot_here;
    data.small = b->small;
    n += b->out_count;
    init.data_size = sizeof data + b->out_count * sizeof(TableOpenCell);
    cells = n ? (GLAY_BreakToken **)take(a, n, sizeof(GLAY_BreakToken *)) : NULL;
    bytes = (char *)a->calloc_fn(a->ctx, 1, init.data_size);
    if (!bytes || (n && !cells)) {
      r = fail(error, GLAY_ERR_OOM, "Out of memory for a table's break token");
    }
    for (size_t i = 0; r == GLAY_OK && i < n; i++) {
      const size_t cell = i < b->out_count ? b->out[i] : l->columns.grid.first_cell[data.row] + i - b->out_count;
      if (i < b->out_count) {
        const uint32_t y = l->columns.grid.areas[cell].row;
        TableOpenCell open = {(uint32_t)cell, 0};
        open.done = y < b->first ? b->open_done[open_index(l, cell)]
            : glay_unit_to_raw(glay_unit_add(row_begun(l, y) ? glay_unit_from_raw(b->was.done, NULL) : glay_unit_zero(), track(l, y)->size, &l->clamped));
        memcpy(bytes + sizeof data + i * sizeof open, &open, sizeof open);
      }
      r = cell_token(l, cell, &cells[i], error);
    }
    if (r == GLAY_OK) {
      memcpy(bytes, &data, sizeof data);
    }
    init.data = bytes;
    init.consumed_block_size = glay_unit_add(before, size, &l->clamped);
    init.children = cells;
    init.child_count = n;
    init.record = l->kept;
    init.record_ref = kept_ref;
    init.record_unref = kept_unref;
  }
  if (r == GLAY_OK && (r = glay_break_token_create(a, &init, &t, error)) == GLAY_OK) {
    glay_fragment_builder_set_break_token(l->whole.builder, t);
    glay_break_token_unref(t);
  }
  for (size_t i = 0; cells && i < n; i++) {
    glay_break_token_unref(cells[i]);
  }
  void * const taken[] = {cells, bytes};
  for (size_t i = 0; i < 2; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
  return r;
}

/* What the table answers of its breaks, and what of its fragmentainer it read. */
static GLAY_Result break_answer(GLAY_ModeStep * step, GridLocal * l, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps,
    GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GridBreak * b = &l->brk;
  if (space->fragmentainer.kind == GLAY_FRAGMENTATION_NONE) {
    glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
    return GLAY_OK;
  }
  glay_deps_exact(deps, GLAY_FIELD_STOP_AT, glay_unit_zero());
  out->break_appeal = b->stopped ? b->took : GLAY_BREAK_APPEAL_PERFECT;
  out->has_shortage = b->has_shortage;
  out->shortage = b->shortage;
  out->cut_anywhere = b->cut_anywhere;
  out->trims_breaks = b->trims_breaks;
  out->avoided = b->avoided || (b->stopped && b->took == GLAY_BREAK_APPEAL_AVOIDED);
  out->few_widows = b->few_widows;
  out->tallest_unbreakable = b->tallest;
  /* (With a token, one offered is where to go back to. That of a table whose overflow alone goes on asks for nothing better.) */
  if (!b->push && b->passed && (b->stopped ? b->best > b->took : !b->out_count)) {
    const GLAY_Result r = glay_break_point_create(l->allocator, glay_step_box(step), GLAY_BREAK_BEFORE_ROW, b->best_row, b->best, NULL, &b->better, error);
    if (r != GLAY_OK) {
      return r;
    }
    out->best_break = b->better;
  }
  if (!b->on && !l->refusal_count && glay_unit_cmp(b->rise, glay_unit_zero()) >= 0) {
    glay_deps_room(deps, b->reach);
    return GLAY_OK;
  }
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_PLACED, glay_unit_zero()); /* (its cells are told) */
  return GLAY_OK;
}

static GLAY_Result answer_layout(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GridLocal * l, bool * waiting, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Allocator * a = l->allocator;
  GLAY_LogicalSize size;
  GLAY_LayoutOutputs outputs;
  GLAY_OutOfFlow * escaped = NULL;
  GLAY_Fragment * fragment = NULL;
  GLAY_LayoutResult * out = NULL;
  GLAY_Dependencies deps;
  GLAY_LogicalRect content;
  GLAY_Baselines baselines;
  GLAY_Unit padding[4];
  GLAY_FragmentTable * record;
  Part * grid = &l->whole;
  GLAY_Result r = GLAY_OK;
  *waiting = false;
  size.inline_size = glay_unit_add(l->shown, l->edges, &l->clamped);
  size.block_size = l->brk.push ? glay_unit_zero() : glay_unit_add(glay_unit_add(l->start, l->block, &l->clamped),
      glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
  memset(&outputs, 0, sizeof outputs);
  memset(&baselines, 0, sizeof baselines);
  if (!grid->builder) {
    grid->basis = grid_offsets(l);
    if ((r = part_begin(l, glay_step_box(step), lies(glay_unit_zero(), glay_unit_zero(), size.inline_size, size.block_size), grid,
             error)) != GLAY_OK ||
        (!l->brk.push && (r = make_columns(props, step, l, grid, error)) != GLAY_OK)) {
      return r;
    }
    if ((r = break_mark(step, l, size.block_size, error)) != GLAY_OK) {
      return r;
    }
    /* A part that sticks stays in the grid's content box, whatever row or row group it is in (both browsers). */
    glay__fragment_builder_set_sticky_containing(grid->builder);
  }
  if ((r = make_rows(data, step, l, waiting, error)) != GLAY_OK || *waiting || parts_wanted(l)) {
    return r;
  }
  GLAY_TableBand bands[3];
  const size_t band_count = bands_here(l, bands);
  if ((r = glay__table_record(a, &l->columns, glay_step_box(step), bands, band_count, &record, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__fragment_builder_set_table(grid->builder, record);
  if ((r = set_overflow(props, step, l, size, grid->builder, error)) != GLAY_OK ||
      (r = glay__oof_outputs(a, &grid->oof, grid->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (last_row(l) > first_row(l)) {
    const uint32_t top = l->brk.head_here ? 0 : first_row(l), low = l->brk.foot_here ? l->columns.grid.rows - 1 : last_row(l) - 1;
    baselines.has_first = baselines.has_last = true;
    baselines.first = glay_unit_add(track(l, top)->start, row_baseline(l, top), &l->clamped);
    baselines.last = glay_unit_add(track(l, low)->start, row_baseline(l, low), &l->clamped);
    glay_fragment_builder_set_baselines(grid->builder, baselines);
  }
  glay__physical_edges(&l->columns.flow, l->padding.inline_start, l->padding.inline_end, l->padding.block_start,
      l->padding.block_end, padding);
  glay__fragment_builder_set_padding(grid->builder, padding);
  content = lies(content_start(l), l->start, l->shown, l->block);
  glay__fragment_builder_set_content(grid->builder, content);
  glay_fragment_builder_set_clamped(grid->builder, l->clamped);
  r = glay_fragment_builder_finish(grid->builder, &fragment, error);
  grid->builder = NULL;
  if (r == GLAY_OK) {
    outputs.out_of_flow = escaped;
    outputs.refusals = l->refusals;
    outputs.placed = l->placed_boxes;
    outputs.refusal_count = l->refusal_count;
    glay_deps_init(&deps);
    if ((r = break_answer(step, l, &outputs, &deps, error)) != GLAY_OK) {
      glay_fragment_unref(fragment);
      if (escaped) {
        glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
      }
      return r;
    }
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, space->fixed_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
    if (is_item(glay_step_box(step))) {
      glay_deps_exact(&deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    }
    if (l->reads_available) {
      glay_deps_exact(&deps, GLAY_FIELD_STRETCH_JOINED, glay_unit_zero());
      glay_deps_exact(&deps, l->orthogonal ? GLAY_FIELD_AVAILABLE_INLINE : GLAY_FIELD_AVAILABLE_BLOCK,
          l->orthogonal ? space->available_inline.value : space->available_block.value);
    }
    if (l->reads_environment) {
      glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
    }
    if (l->reads_scrollport) {
      glay_deps_exact(&deps, GLAY_FIELD_SCROLLPORT, glay_unit_zero());
    }
    glay_deps_exact(&deps, GLAY_FIELD_WRAP, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_TABLE_STEP, glay_unit_zero());
    if (l->lines.reads) {
      glay_deps_exact(&deps, GLAY_FIELD_LINE_GRID, glay_unit_zero());
    }
    if (l->reads_captions) {
      glay_deps_exact(&deps, GLAY_FIELD_TABLE_CAPTIONS, glay_unit_zero());
    }
    r = glay_layout_result_create(a, fragment, &outputs, &deps, space, &out, error);
    glay_fragment_unref(fragment);
  }
  if (escaped) {
    glay__oof_outputs_free(a, escaped, outputs.out_of_flow_count);
  }
  if (r == GLAY_OK) {
    glay_step_answer_layout(step, out);
  }
  return r;
}

static GLAY_Result grid_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_FlowProps * props = data->props;
  void ** local = glay_step_local(step);
  GridLocal * l = (GridLocal *)*local;
  const GLAY_Allocator * a = glay_step_allocator(step);
  const bool measuring = glay_step_op(step) == GLAY_OP_MEASURE;
  bool asked = false;
  GLAY_Result r = GLAY_OK;
  switch (*glay_step_state(step)) {
  case BEGIN:
    if (!(l = (GridLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return fail(error, GLAY_ERR_OOM, "Out of memory laying out a table");
    }
    l->allocator = a;
    l->quirks = data->quirks;
    *local = l;
    if (glay_step_op(step) == GLAY_OP_RESUME && record_take(step, l)) {
      if ((r = break_begin(props, step, l, error)) != GLAY_OK) {
        return r;
      }
      l->pass = CELL_BROKEN;
      break;
    }
    r = grid_begin(props, step, l, error);
    break;
  case CELL_MEASURED: {
    const GLAY_MeasureResult * res = glay_step_child_measure(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered a measure with no sizes");
    }
    absorb(l, glay_measure_result_deps(res));
    l->clamped = l->clamped || glay_measure_result_clamped(res);
    if (across(l, l->columns.boxes.cells[l->cell])) {
      const GLAY_Intrinsic sizes = {glay_measure_result_min_content(res), glay_measure_result_max_content(res)};
      return try_across(props, step, l, &sizes, error);
    }
    if (l->columns.characters.asks) {
      l->columns.characters.sides[l->cell] = glay__measure_result_character_sides(res);
    }
    cell_contents(l, glay_measure_result_min_content(res), glay_measure_result_max_content(res));
    break;
  }
  case CELL_TRIED: {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
    }
    absorb(l, glay_layout_result_deps(res));
    const GLAY_Unit width = glay_fragment_size_in(glay_layout_result_fragment(res), &l->columns.flow).inline_size;
    cell_contents(l, width, width);
    break;
  }
  case PART_SOLVED:
    break;
  case CELL_BROKEN:
    if ((r = take_broken(step, l, error)) != GLAY_OK) {
      return r;
    }
    break;
  default: {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    if (!res) {
      return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
    }
    take_cell(l, res);
    break;
  }
  }
begin:
  if (r != GLAY_OK) {
    return r;
  }
  if (l->pass == BEGIN) {
    if ((r = measure_next(props, step, l, &asked, error)) != GLAY_OK || asked) {
      return r;
    }
    r = measuring ? answer_measure(props, step, l, error) : layout_begin(props, step, l, error);
  }
  if (r == GLAY_OK && !measuring) {
    while (l->pass != CELL_BROKEN) {
      while (l->cell < l->columns.grid.cells && !again(l, l->cell)) {
        l->cell++;
      }
      if (l->cell < l->columns.grid.cells) {
        return ask_layout(step, l, error);
      }
      if (l->pass == CELL_STRETCHED) {
        bool moved;
        if ((r = lines_moved(l, &moved, error)) != GLAY_OK) {
          return r;
        }
        if (moved) {
          /* A row's place follows from those before it, so that one more settles with each round at the least. */
          if (!l->lines.once || !l->lines.rounds) {
            /* (Cells that read a line grid have an answer though this does not find it.) */
            const bool same = l->lines.rounds && wraps(l) && !(l->lines.grid.active && l->lines.reads) && lines_same(l);
            if (same || l->lines.rounds <= LINE_ROUNDS ||
                (l->lines.rounds <= l->columns.boxes.row_count && l->lines.rounds < glay_step_limits(step)->max_restarts)) {
              r = lines_again(step, data, &l, same, error);
              *local = l;
              goto begin;
            }
            if ((r = l->lines.grid.active && l->lines.reads
                        ? refuse(l, glay_step_box(step), "line-grid: a box whose place in its line grid does not settle", "7.Z9", error)
                        : refuse(l, glay_step_box(step), "a box whose place in a wrapping context does not settle", "7.Z9", error)) != GLAY_OK) {
              return r;
            }
          }
          /* (or its cells are told of where they were without that, wherever they are then) */
        }
        if ((r = break_begin(props, step, l, error)) != GLAY_OK) {
          return r;
        }
        l->pass = CELL_BROKEN;
        break;
      }
      if (l->pass == CELL_LEVELED) {
        glay__table_level_rows(&l->columns.grid, l->cells, l->rows);
        if ((r = collapse(props, l, glay_step_space(step)->table_captions, error)) != GLAY_OK) {
          return r;
        }
      }
      else if ((r = place_rows(props, step, l, error)) != GLAY_OK) {
        return r;
      }
      l->pass++;
      l->cell = 0;
    }
    if (l->brk.on && !l->whole.builder) {
      if ((r = break_rows(props, step, l, &asked, error)) != GLAY_OK || asked) {
        return r;
      }
      break_size(l, glay_step_space(step)->fragmentainer.endless);
    }
    if ((r = answer_layout(data, step, l, &asked, error)) == GLAY_OK && asked) {
      return GLAY_OK;
    }
    if (r == GLAY_OK && parts_wanted(l)) {
      r = parts_again(step, data, &l, error);
      *local = l;
      goto begin;
    }
  }
  if (r == GLAY_OK) {
    *local = NULL;
    grid_free(a, l);
  }
  return r;
}

static GLAY_Result part_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  (void)mode;
  (void)step;
  return fail(error, GLAY_ERR_INTERNAL, "A part of a table was asked for its layout, which is its table's");
}

void glay__table_modes_init(GLAY_TableModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->wrapper_data = *base;
  modes->wrapper_data.anonymous = modes->wrapper_data.independent = modes->wrapper_data.wrapper = true;
  modes->wrapper =
      (GLAY_Mode){.name = "table wrapper", .step = glay__table_wrap_step, .release = glay__block_release, .ctx = &modes->wrapper_data};
  modes->grid = (GLAY_Mode){.name = "table", .step = grid_step, .release = grid_release, .ctx = &modes->data};
  modes->cell = (GLAY_Mode){.name = "table cell", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->data};
  modes->caption = modes->cell;
  modes->caption.name = "table caption";
  modes->anonymous_data = *base;
  modes->anonymous_data.anonymous = true;
  modes->anonymous_cell = modes->cell;
  modes->anonymous_cell.name = "anonymous table cell";
  modes->anonymous_cell.ctx = &modes->anonymous_data;
  modes->part = (GLAY_Mode){.name = "part of a table", .step = part_step, .ctx = &modes->data};
}

bool glay__table_break_place(const GLAY_BreakToken * token, size_t index, GLAY_RowPlace * out) {
  size_t size = 0;
  const void * data = glay_break_token_data(token, &size);
  TableBreakData at;
  if (index || !data || size < sizeof at) {
    return false;
  }
  memcpy(&at, data, sizeof at);
  *out = (GLAY_RowPlace){0, at.row, at.begun != 0, at.begun ? at.done : 0};
  return true;
}
