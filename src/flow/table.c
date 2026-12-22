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
   units, how much is laid out, of what; `begun` is 0 where none of the row is. */
typedef struct TableBreakData {
  uint32_t row, begun;
  int32_t done, of;
} TableBreakData;

/* A table in a fragmentainer that has no room for all of it. */
typedef struct GridBreak {
  bool on;                        /* this fragment holds some of the rows, or does not begin */
  const GLAY_BreakToken * from;   /* where it goes on; the step's. NULL: it begins */
  TableBreakData was;             /* the token's */
  GLAY_Unit left;                 /* how much of the fragmentainer is left from the table's block-start edge */
  uint8_t start;                  /* the space's `fragmentainer_start` */
  uint32_t first, end, cap;       /* the rows that are here, and how many `tracks` can hold */
  size_t cells_cap;
  GLAY_Unit lift;                 /* a row's place here is its place in the whole table less this */
  bool asking, second;            /* a row's cells are being asked: again, for those that are to be taller */
  GLAY_Unit top, rest, tall;      /* of that row: where it is, what is left of its height, and how tall it is here */
  bool goes_on;                   /* it goes on in the next fragmentainer */
  GLAY_BreakWish wish;            /* of the forced break taken; zeroed where it is for want of room */
  bool push, stopped;             /* the table does not begin here; rows are left for later */
  GLAY_BreakAppeal took, best;    /* how good the break taken is, and the best one passed, before row `best_row` */
  uint32_t best_row;
  bool passed;
  GLAY_BreakPoint * better;       /* what the table answers */
  bool has_shortage;
  GLAY_Unit shortage, tallest;
  GLAY_Unit reach;                /* how far down the table and what overflows it reach, where all of it has room */
} GridBreak;

typedef struct GridRecord GridRecord;

typedef struct GridLocal {
  const GLAY_Allocator * allocator;
  GridRecord * record;                /* not NULL: it owns what the members up to `specified` point to */
  GridBreak brk;
  uint32_t row_base;                  /* the row that `tracks` begins with, and the cell `held` does, both 0 but in a fragment of many */
  size_t cell_base;
  bool forces;                        /* a break is forced somewhere in it */
  uint32_t * group_first;             /* of each row group, its first row */
  GLAY_TableColumns columns;
  GLAY_Edges padding, border;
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
  GLAY_Unit block;                    /* the content box's block size */
  GLAY_Unit shown;                    /* the content box's inline size, less than `content` by the collapsed columns, as
                                         far as the captions let it be */
  GLAY_Size specified;                /* that of its `height`, not over its `max-height`; indefinite for one that is `auto` */
  bool sized;                         /* the table's `height` is a length or a percentage, of something definite or not */
  GLAY_LayoutRefusal * refusals;
  size_t refusal_count, refusal_cap;
  Part whole, group, row;             /* the fragments being made: the grid's, and those of the row and the row group it is at */
  size_t group_at;
  uint32_t row_at, group_end;         /* `group_end`: the row after the group's last */
  bool in_group;
  GLAY_OofSolve solve;                /* the positioned boxes of the part being finished, which contains them, */
  bool solving;                       /* being laid out */
  bool quirks;                        /* the document is in quirks mode */
} GridLocal;

/* A table laid out as if nothing broke it, shared by its fragments: immutable but for the count. */
struct GridRecord {
  GCU_Atomic_Size refs;
  GridLocal whole;
};

static const GLAY_TableTrack * track(const GridLocal * l, uint32_t y) {
  return &l->tracks[y - l->row_base];
}

static const GLAY_LayoutResult * held(const GridLocal * l, size_t cell) {
  return l->held[cell - l->cell_base];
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
  void * const taken[] = {l->lengths, l->cells, l->row_heights, l->groups, l->rows, l->tracks, l->extents, l->held, l->group_first};
  for (size_t i = 0; i < sizeof taken / sizeof *taken; i++) {
    if (taken[i]) {
      a->free_fn(a->ctx, taken[i]);
    }
  }
}

static void record_ref(void * record) {
  gcu_atomic_size_fetch_add(&((GridRecord *)record)->refs, 1);
}

static void record_unref(void * record) {
  GridRecord * r = (GridRecord *)record;
  if (gcu_atomic_size_fetch_sub(&r->refs, 1) == 1) {
    const GLAY_Allocator * a = r->whole.allocator;
    solved_free(a, &r->whole);
    a->free_fn(a->ctx, r);
  }
}

static void grid_free(const GLAY_Allocator * a, GridLocal * l) {
  if (!l) {
    return;
  }
  part_free(a, &l->row);
  part_free(a, &l->group);
  part_free(a, &l->whole);
  glay__anchor_free(&l->solve);
  glay_break_point_unref(l->brk.better);
  if (l->record) {
    if (l->brk.on) {
      const size_t n = l->held ? l->columns.grid.first_cell[l->brk.end + (l->brk.asking ? 1 : 0)] - l->cell_base : 0;
      for (size_t i = 0; i < n; i++) {
        glay_layout_result_unref(l->held[i]);
      }
      if (l->held) {
        a->free_fn(a->ctx, l->held);
      }
      if (l->tracks) {
        a->free_fn(a->ctx, l->tracks);
      }
    }
    record_unref(l->record);
  }
  else {
    solved_free(a, l);
  }
  if (l->refusals) {
    a->free_fn(a->ctx, l->refusals);
  }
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
  *out = gmark_css_flow_axis(&l->columns.flow, false) == GMARK_CSS_AXIS_HORIZONTAL ? env->viewport_width : env->viewport_height;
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
  GLAY_Unit room, length;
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
  for (size_t i = 1; i < b->group_count; i++) {
    l->group_first[i] = l->group_first[i - 1] + l->groups[i - 1].rows;
  }
  l->cell = 0;
  l->pass = CELL_LAID_OUT;
  return GLAY_OK;
}

/* Whether percentages in the cell are of the height its rows give it. */
static bool resolves(const GridLocal * l, size_t cell) {
  return l->sized || l->cells[cell].specified.kind == GLAY_TABLE_SIZE_LENGTH;
}

static void ask_layout(GLAY_ModeStep * step, GridLocal * l) {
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
  *glay_step_state(step) = l->pass;
  glay_step_layout(step, box, sp);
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
  const GLAY_Unit edges = glay_unit_add(glay_unit_add(l->padding.block_start, l->padding.block_end, &l->clamped),
      glay_unit_add(l->border.block_start, l->border.block_end, &l->clamped), &l->clamped);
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
    if ((r = glay__block_axis(&sv[i], i ? limit_basis : basis, rooms[i].kind == GLAY_SIZE_DEFINITE ? &rooms[i].value : NULL, margins, bb, edges,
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
  if (r == GLAY_OK && (r = used_block(props, step, l, natural, &l->block, error)) == GLAY_OK && grid->rows) {
    if (glay_unit_cmp(l->block, natural) > 0) {
      glay__table_share_height(&in, l->block, l->rows);
    }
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
  glay__table_extent(track(l, at->row), 0, at->rows, row_spacing(l), &r.offset.block_offset, &r.size.block_size);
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
  return track(l, at->row)->collapsed || (at->columns && x == at->column + at->columns);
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
  if (l->brk.on && glay_layout_result_outputs(res)->out_of_flow_count &&
      (r = refuse(l, box, "a positioned box in a table that breaks", "7.B4b", error)) != GLAY_OK) {
    return r;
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

/* What a laid out box could not do, and whether it met a limit of the numbers. */
static GLAY_Result take_result(GridLocal * l, const GLAY_LayoutResult * res, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  GLAY_Result r = GLAY_OK;
  l->clamped = l->clamped || glay_fragment_clamped(glay_layout_result_fragment(res));
  for (size_t i = 0; r == GLAY_OK && i < o->refusal_count; i++) {
    r = refuse(l, o->refusals[i].box, o->refusals[i].feature, o->refusals[i].step, error);
  }
  return r;
}

static GLAY_Result oof_took(void * user, const GLAY_Oof * e, const GLAY_LayoutResult * res, GLAY_Error * error) {
  GridLocal * l = (GridLocal *)user;
  GLAY_ExclusionSide side;
  GLAY_Result r = take_result(l, res, error);
  return r == GLAY_OK && glay__wrap_flow(l->solve.props, e->box, &side)
      ? oof_refuse(user, e->box, "an exclusion whose containing block is a part of a table", "7.Z9", error)
      : r;
}

/* Lay out and place the positioned boxes in part `p` that `box`, whose part it is, contains: its border box does, for want
   of padding and borders (both browsers). `*waiting`: for one's layout. */
static GLAY_Result contain(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GridLocal * l, Part * p, const GLAY_Box * box,
    bool * waiting, GLAY_Error * error) {
  GLAY_OofSolve * s = &l->solve;
  *waiting = false;
  if (!p->oof.count || glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  if (!l->solving) {
    memset(s, 0, sizeof *s);
    glay__oof_contains(data->props, box, false, &s->absolute, &s->fixed);
    if (!s->absolute && !s->fixed) {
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
    s->clamped = &l->clamped;
    l->solving = true;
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
  l->solving = false;
  return GLAY_OK;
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
    a->free_fn(a->ctx, escaped);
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
  const uint32_t first = from > first_row(l) ? from : first_row(l), end = to < last_row(l) ? to : last_row(l);
  return end > first ? end - first : 0;
}

/* Whether the last group here has rows left for the next fragmentainer, or none of the groups from `g` on is here. */
static bool groups_end(const GridLocal * l, size_t g) {
  return l->brk.on && l->brk.stopped && l->group_first[g] >= l->brk.end;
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

/* Row `y` with its cells, as far as the positioned boxes it contains. */
static GLAY_Result row_begin(const GLAY_FlowProps * props, GridLocal * l, uint32_t y, GLAY_Error * error) {
  const GLAY_TableGrid * grid = &l->columns.grid;
  Part * p = &l->row;
  GLAY_Baselines baselines;
  GLAY_Unit from, width;
  row_extent(l, &from, &width);
  GLAY_Result r = part_begin(l, l->columns.boxes.rows[y], lies(from, track(l, y)->start, width, track(l, y)->size), p, error);
  offsets_of(l, p, width, &l->row_heights[y]);
  for (uint32_t i = grid->first_cell[y]; r == GLAY_OK && i < grid->first_cell[y + 1]; i++) {
    if (!held(l, i)) {
      continue; /* a cell that no break divides, which is all in an earlier fragment of its row */
    }
    const GLAY_LogicalRect at = cell_rect(l, i);
    if ((r = take_result(l, held(l, i), error)) == GLAY_OK) {
      r = put(props, l, p, held(l, i), at, error);
      if (r == GLAY_OK && vanished(l, i)) {
        r = glay_fragment_builder_suppress_child(p->builder, glay__fragment_builder_child_count(p->builder) - 1, error);
      }
    }
  }
  if (r == GLAY_OK && (r = record_cells(props, l, p, l->columns.boxes.rows[y], NULL, grid->first_cell[y], grid->first_cell[y + 1] - grid->first_cell[y], error)) ==
                          GLAY_OK) {
    memset(&baselines, 0, sizeof baselines);
    baselines.has_first = baselines.has_last = true;
    baselines.first = baselines.last = row_baseline(l, y);
    glay_fragment_builder_set_baselines(p->builder, baselines);
    if (l->brk.on) {
      const bool begun = y == l->brk.first && l->brk.was.begun;
      r = part_mark(l, p, l->columns.boxes.rows[y], begun ? glay_unit_from_raw(l->brk.was.done, NULL) : glay_unit_zero(), begun,
          y + 1 == l->brk.end && l->brk.goes_on, error);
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
  else if (first < last_row(l)) {
    start = track(l, first)->start; /* where a row of its own would be */
  }
  else {
    GLAY_Unit all;
    const uint32_t here = last_row(l) - first_row(l);
    whole(l->tracks, here, row_spacing(l), l->start, &start, &all);
    start = glay_unit_add(start, here ? glay_unit_add(all, row_spacing(l), &l->clamped) : glay_unit_zero(), &l->clamped);
  }
  const GLAY_Result r = part_begin(l, l->columns.boxes.groups[g], lies(from, start, width, height), p, error);
  offsets_of(l, p, width, &l->groups[g].specified);
  if (r == GLAY_OK && l->brk.on) {
    const GridBreak * b = &l->brk;
    const uint32_t from = l->group_first[g], to = from + l->groups[g].rows;
    const bool begun = b->from && count && (from < b->first || (from == b->first && b->was.begun));
    const bool goes_on = b->stopped && count && (to > b->end || (to == b->end && b->goes_on));
    /* How much of it is in earlier fragments, by the places of its rows in the whole table. */
    const GLAY_Unit before = begun ? glay_unit_max_of(glay_unit_sub(glay_unit_add(l->record->whole.tracks[b->first].start,
        glay_unit_from_raw(b->was.done, NULL), &l->clamped), l->record->whole.tracks[from].start, &l->clamped), glay_unit_zero()) : glay_unit_zero();
    const GLAY_Result marked = part_mark(l, p, l->columns.boxes.groups[g], before, begun, goes_on, error);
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
  while (r == GLAY_OK && l->group_at < b->group_count && !groups_end(l, l->group_at)) {
    const GLAY_Box * box = b->groups[l->group_at];
    if (!l->in_group) {
      l->group_end = l->row_at + rows_here(l, l->group_at);
      if (box && (r = group_begin(props, l, l->group_at, l->row_at, error)) != GLAY_OK) {
        return r;
      }
      l->in_group = true;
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
      r = part_end(props, step, l, &l->group, box, &l->whole, error);
      part_free(l->allocator, &l->group);
    }
    l->in_group = false;
    l->group_at++;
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
    whole(l->tracks, last_row(l) - first_row(l), row_spacing(l), l->start, &r.offset.block_offset, &r.size.block_size);
  }
  return r;
}

static GLAY_Result make_column(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, const ColumnParts * c, size_t at,
    Part * in, GLAY_Error * error) {
  const GLAY_Box * box = l->columns.boxes.columns[at];
  uint32_t first, count;
  Part p = {0};
  GLAY_Result r = part_begin(l, box, column_rect(l, c, at, 1, &first, &count), &p, error);
  if (r == GLAY_OK && (!count || (r = record_cells(props, l, &p, box, c->cells + c->begins[first], 0, c->begins[first + count] - c->begins[first],
                                      error)) == GLAY_OK)) {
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
  const size_t cells_from = g->rows ? g->first_cell[first_row(l)] : 0, cells_to = g->rows ? g->first_cell[last_row(l)] : g->cells;
  GLAY_Result r = GLAY_OK;
  if (!b->column_count) {
    return GLAY_OK;
  }
  if (!(c.first = (uint32_t *)take(a, b->column_count, sizeof *c.first)) ||
      !(c.count = (uint32_t *)take(a, b->column_count, sizeof *c.count)) ||
      !(c.begins = (uint32_t *)take(a, (size_t)g->columns + 2, sizeof *c.begins)) ||
      !(c.cells = (uint32_t *)take(a, cells_to - cells_from + 1, sizeof *c.cells))) {
    r = fail(error, GLAY_ERR_OOM, "Out of memory for the columns of a table");
  }
  else {
    for (uint32_t x = g->columns; x-- > 0;) {
      if (g->column_box[x] != GLAY_TABLE_NONE) {
        c.first[g->column_box[x]] = x;
        c.count[g->column_box[x]]++;
      }
    }
    for (size_t i = cells_from; i < cells_to; i++) {
      c.begins[g->areas[i].column + 2]++;
    }
    for (uint32_t x = 2; x < g->columns + 2; x++) {
      c.begins[x] += c.begins[x - 1];
    }
    for (size_t i = cells_from; i < cells_to; i++) {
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

/* What the table does with its overflow: `clip` and `hidden` cut it at the grid's padding box, and what would scroll it is
   `visible` (CSS Tables 3, "Overrides applying in all modes"). */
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
  if ((r = glay__overflow_read(props, glay__block_style_of(box), NULL, &ov, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  GLAY_Overflow * const axes[2] = {&ov.x, &ov.y};
  for (int i = 0; i < 2; i++) {
    *axes[i] = *axes[i] == GLAY_OVERFLOW_HIDDEN || *axes[i] == GLAY_OVERFLOW_CLIP ? GLAY_OVERFLOW_CLIP : GLAY_OVERFLOW_VISIBLE;
  }
  ov.scroll = false;
  glay__containment_read(props, glay__block_style_of(box), &contain);
  if (contain.paint && (r = glay__overflow_paint_contain(props, glay__block_style_of(box), &ov, &l->clamped, error)) != GLAY_OK) {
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
      const GLAY_BreakWish w = !group ? glay__break_wish_at(props, &l->columns.flow, pages, at[i], i < 2)
          : glay__break_wish(props, glay_box_anonymous(at[i]) ? NULL : glay__block_style_of(at[i]), i < 2);
      all.force |= w.force;
      all.avoid |= w.avoid;
      if (w.side && (i > 1 || !all.side)) {
        all.side = w.side; /* (of one end the outermost counts after a box, and the innermost before one) */
      }
    }
  }
  return all;
}

/* How good a break before row `y` is, which is not the first. */
static GLAY_BreakAppeal appeal_before(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, uint32_t y) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  const uint32_t g = b->group_of_row[y];
  return (g == b->group_of_row[y - 1] && avoids(props, step, b->groups[g])) ||
          (wish_before(props, step, l, y).avoid & GLAY_FRAGMENTATION_BIT(glay_step_space(step)->fragmentainer.kind)) ?
      GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT;
}

typedef struct Unbuilt {
  const char * feature, * step;
} Unbuilt;

/* What of this table's breaks is not built; its feature is NULL where all is. */
static Unbuilt unbuilt(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l) {
  const GLAY_TableBoxes * b = &l->columns.boxes;
  if (l->columns.collapsed) {
    return (Unbuilt){"collapsed borders in a table that breaks", "7.B7"};
  }
  for (size_t i = 0; i < b->cell_count; i++) {
    if (l->columns.grid.areas[i].rows > 1) {
      return (Unbuilt){"a cell that spans rows in a table that breaks", "7.B7"};
    }
  }
  for (size_t i = 0; i < b->group_count; i++) {
    const GLAY_Box * g = b->groups[i];
    if (g && avoids(props, step, g) && (glay__box_table(g)->part == GLAY_TABLE_BOX_HEADER_GROUP || glay__box_table(g)->part == GLAY_TABLE_BOX_FOOTER_GROUP)) {
      return (Unbuilt){"a table's repeated header or footer", "7.B7"};
    }
  }
  return (Unbuilt){NULL, NULL};
}

/* The grid's edges after its rows, padding and border, and the gap before them: spacing, and what a height of the table left over.
   The gap ends where the fragmentainer does, and moves no row; the edges have room or go on (Chromium). */
static GLAY_Unit end_edges(GridLocal * l) {
  const GridLocal * w = &l->record->whole;
  return glay_unit_add(w->padding.block_end, w->border.block_end, &l->clamped);
}

static GLAY_Unit end_gap(GridLocal * l) {
  const GridLocal * w = &l->record->whole;
  const GLAY_TableTrack * t = &w->tracks[w->columns.grid.rows - 1];
  return glay_unit_max_of(glay_unit_sub(glay_unit_add(w->start, w->block, &l->clamped), glay_unit_add(t->start, t->size, &l->clamped), &l->clamped),
      glay_unit_zero());
}

/* What was found of the whole table becomes the record that its fragments share. */
static GLAY_Result record_make(GridLocal * l, GLAY_Error * error) {
  GridRecord * r = (GridRecord *)take(l->allocator, 1, sizeof *r);
  if (!r) {
    return fail(error, GLAY_ERR_OOM, "Out of memory breaking a table");
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->whole = *l;
  memset(&r->whole.brk, 0, sizeof r->whole.brk);
  r->whole.refusals = NULL;
  r->whole.refusal_count = r->whole.refusal_cap = 0;
  l->record = r;
  l->tracks = NULL;
  l->held = NULL;
  return GLAY_OK;
}

/* Go on with a table whose rows were found before. */
static void record_take(GridLocal * l, const GridRecord * from) {
  const GLAY_Allocator * a = l->allocator;
  record_ref(glay__mutable(from));
  *l = from->whole;
  l->allocator = a;
  l->record = (GridRecord *)glay__mutable(from);
  l->tracks = NULL;
  l->held = NULL;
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
  return GLAY_OK;
}

/* Row `y` is here, at `top` and `size` tall; its cells are in `held` already, or as in the whole table (`same`). */
static void row_here(GridLocal * l, uint32_t y, GLAY_Unit top, GLAY_Unit size, bool same) {
  const GridLocal * w = &l->record->whole;
  const GLAY_TableGrid * g = &l->columns.grid;
  GLAY_TableTrack * t = &l->tracks[y - l->row_base];
  *t = w->tracks[y];
  t->start = top;
  t->size = size;
  for (size_t i = g->first_cell[y]; same && i < g->first_cell[y + 1]; i++) {
    l->held[i - l->cell_base] = glay_layout_result_ref(w->held[i]);
  }
  l->brk.end = y + 1;
}

/* The rows from row `y` on are for the next fragmentainer. */
static void stop_rows(GridLocal * l, GLAY_BreakAppeal appeal) {
  l->brk.stopped = true;
  l->brk.took = appeal;
}

/* Whether something in the fragmentainer comes before the row being placed, so that the row may be moved. */
static bool preceded(const GridLocal * l) {
  return l->brk.end > l->brk.first || (!l->brk.from && l->brk.start == GLAY_FRAGMENTAINER_NOT_START);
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

static bool row_begun(const GridLocal * l, uint32_t y) {
  return l->brk.from && y == l->brk.first && l->brk.was.begun;
}

/* Whether a cell is laid out whole wherever its row breaks. */
static bool cell_whole(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, size_t cell) {
  return glay__break_never(props, &l->columns.flow, glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE, l->columns.boxes.cells[cell]);
}

/* Ask the cell `l->cell` of the row that breaks for what of it is here. */
static GLAY_Result ask_broken(GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Size indefinite = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  const GLAY_TableArea * at = &l->columns.grid.areas[l->cell];
  const GLAY_Box * box = l->columns.boxes.cells[l->cell];
  GridBreak * b = &l->brk;
  GLAY_ConstraintSpace * sp = &l->child_space;
  const GLAY_BreakToken * t = NULL;
  const GLAY_Size all = {resolves(l, l->cell) ? GLAY_SIZE_DEFINITE : GLAY_SIZE_INDEFINITE, resolves(l, l->cell) ? l->extents[l->cell] : glay_unit_zero()};
  GLAY_Unit start, width;
  glay__table_extent(l->columns.tracks, at->column, at->columns, l->columns.spacing, &start, &width);
  glay__child_space(&l->columns.flow, row_width(l), &all, &indefinite, width, space->environment, &l->scrollport, sp);
  sp->fixed_block.kind = GLAY_SIZE_DEFINITE;
  sp->fixed_block.value = b->tall;
  sp->flex_block = GLAY_FLEX_BLOCK_LEAST;
  sp->cell_borders = glay__table_cell_borders(&l->columns, l->cell);
  sp->character_axis = glay__table_character_axis(&l->columns, l->cell);
  sp->fragmentainer = space->fragmentainer;
  sp->fragmentainer.block_offset = glay_unit_add(space->fragmentainer.block_offset, b->top, &l->clamped);
  sp->fragmentainer.spanners = false;
  sp->fragmentainer_start = preceded(l) ? GLAY_FRAGMENTAINER_NOT_START : GLAY_FRAGMENTAINER_AFTER_EDGES;
  *glay_step_state(step) = CELL_BROKEN;
  if (row_begun(l, at->row)) {
    const size_t i = l->cell - l->cell_base;
    t = i < glay_break_token_child_count(b->from) ? glay_break_token_child(b->from, i) : NULL;
    if (!t || glay_break_token_box(t) != box) {
      return fail(error, GLAY_ERR_INTERNAL, "A table's break token has no token for a cell of its row");
    }
    glay_step_resume(step, box, sp, t);
    return GLAY_OK;
  }
  glay_step_layout(step, box, sp);
  return GLAY_OK;
}

static GLAY_Unit tall_of(GridLocal * l, size_t cell) {
  return glay_fragment_size_in(glay_layout_result_fragment(held(l, cell)), &l->columns.flow).block_size;
}

/* The cells of the row that is being asked have all answered: how tall it is here, and whether it goes on. `*again`: some of
   them are to be asked once more, since the row is taller than they are. */
static GLAY_Result row_answered(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, uint32_t y, bool * again, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  const GLAY_TableBoxes * boxes = &l->columns.boxes;
  GridBreak * b = &l->brk;
  const GLAY_Unit room = glay_unit_max_of(glay_unit_sub(b->left, b->top, &l->clamped), glay_unit_zero());
  GLAY_BreakAppeal appeal = GLAY_BREAK_APPEAL_PERFECT;
  bool avoid = avoids(props, step, boxes->rows[y]) || avoids(props, step, boxes->groups[boxes->group_of_row[y]]);
  GLAY_Unit most = glay_unit_zero();
  b->goes_on = false;
  for (size_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
    if (cell_whole(props, step, l, i)) {
      continue;
    }
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(held(l, i));
    const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(held(l, i)));
    most = glay_unit_max_of(most, tall_of(l, i));
    avoid = avoid || avoids(props, step, boxes->cells[i]);
    b->tallest = glay_unit_max_of(b->tallest, o->tallest_unbreakable);
    if (o->has_shortage && (!b->has_shortage || glay_unit_cmp(o->shortage, b->shortage) < 0)) {
      b->has_shortage = true;
      b->shortage = o->shortage;
    }
    if (t && glay_break_token_ended(t)) {
      GLAY_Result r = b->second ? GLAY_OK : refuse(l, boxes->cells[i], "content that overflows a cell across a break", "7.B7", error);
      if (r != GLAY_OK) {
        return r;
      }
    }
    else if (t) {
      b->goes_on = true;
      if (glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED) {
        b->wish = glay_break_token_wish(t);
      }
      appeal = o->break_appeal < appeal ? o->break_appeal : appeal;
    }
  }
  /* What no break divides may overflow the fragmentainer in a cell, and be all of the row's height or more: it is done then. */
  b->goes_on = b->goes_on || glay_unit_cmp(b->rest, glay_unit_max_of(room, most)) > 0;
  const GLAY_Unit tall = b->goes_on ? room : glay_unit_max_of(most, b->rest);
  *again = false;
  for (size_t i = g->first_cell[y]; !b->second && i < g->first_cell[y + 1]; i++) {
    *again = *again || (!cell_whole(props, step, l, i) && glay_unit_cmp(tall_of(l, i), tall) < 0);
  }
  b->tall = tall;
  if (b->goes_on && avoid && appeal > GLAY_BREAK_APPEAL_AVOIDED) {
    appeal = GLAY_BREAK_APPEAL_AVOIDED;
  }
  if (!*again) {
    b->asking = false;
    if (b->goes_on) {
      stop_rows(l, appeal);
    }
  }
  return GLAY_OK;
}

/* Give up the answers of row `y`, which is not here. */
static void row_drop(GridLocal * l, uint32_t y) {
  const GLAY_TableGrid * g = &l->columns.grid;
  for (size_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
    glay_layout_result_unref(l->held[i - l->cell_base]);
    l->held[i - l->cell_base] = NULL;
  }
  l->brk.asking = false;
}

/* A cell of the row that breaks has answered. */
static GLAY_Result take_broken(GLAY_ModeStep * step, GridLocal * l, GLAY_Error * error) {
  const GLAY_LayoutResult * res = glay_step_child_layout(step);
  const size_t i = l->cell - l->cell_base;
  if (!res) {
    return fail(error, GLAY_ERR_INTERNAL, "A cell answered with no layout");
  }
  absorb(l, glay_layout_result_deps(res));
  glay_layout_result_unref(l->held[i]);
  l->held[i] = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  l->cell++;
  return GLAY_OK;
}

/* In a table without rows, what is left of its height. (After its last row a table has only its end edges left.) */
static GLAY_Unit rowless(GridLocal * l) {
  const GridLocal * w = &l->record->whole;
  const GLAY_Unit all = glay_unit_add(w->start, w->block, &l->clamped);
  const GLAY_Unit done = l->brk.from ? glay_break_token_consumed_block_size(l->brk.from) : glay_unit_zero();
  return l->columns.grid.rows ? glay_unit_zero() : glay_unit_max_of(glay_unit_sub(all, done, &l->clamped), glay_unit_zero());
}

/* Whether a break may be forced in a cell of the row. */
static bool row_forces(const GLAY_FlowProps * props, GLAY_ModeStep * step, const GridLocal * l, uint32_t y) {
  return l->forces && glay__break_forces(props, &l->columns.flow, glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE,
      l->columns.boxes.rows[y]);
}

/* How far down the content of the row's cells reaches from the row's start, where it overflows them. */
static GLAY_Unit reach_of(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, GLAY_LayoutResult * const * held, uint32_t y) {
  const GLAY_TableGrid * g = &l->columns.grid;
  GLAY_Unit most = glay_unit_zero();
  for (size_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
    const GLAY_Fragment * f = glay_layout_result_fragment(held[i]);
    if (!glay_fragment_scroll(f) && !cell_whole(props, step, l, i)) {
      const GLAY_LogicalRect o = glay_fragment_overflow(f);
      most = glay_unit_max_of(most, glay_unit_add(o.offset.block_offset, o.size.block_size, &l->clamped));
    }
  }
  return most;
}

/* Place the rows that are in this fragment, from where `l` is. `*asked`: a cell is being laid out. */
static GLAY_Result break_rows(const GLAY_FlowProps * props, GLAY_ModeStep * step, GridLocal * l, bool * asked, GLAY_Error * error) {
  const GLAY_BreakPoint * stop = glay_step_space(step)->stop_at;
  const GridLocal * w = &l->record->whole;
  const GLAY_TableGrid * g = &l->columns.grid;
  GridBreak * b = &l->brk;
  const GLAY_Unit tail = end_edges(l);
  GLAY_Result r;
  if (b->first == g->rows && glay_unit_cmp(b->left, glay_unit_zero()) <= 0 && preceded(l)) {
    b->push = true;
  }
  else if (b->first == g->rows && glay_unit_cmp(rowless(l), glay_unit_zero()) > 0 && glay_unit_cmp(b->left, glay_unit_zero()) > 0 &&
      glay_unit_cmp(glay_unit_add(rowless(l), tail, &l->clamped), b->left) > 0) {
    stop_rows(l, GLAY_BREAK_APPEAL_PERFECT);
  }
  while (!b->stopped && !b->push && b->end < g->rows) {
    const uint32_t y = b->end;
    const GLAY_TableTrack * t = &w->tracks[y];
    if (!b->asking) {
      const bool begun = row_begun(l, y);
      const bool told = stop && glay_break_point_place(stop) == GLAY_BREAK_BEFORE_ROW && glay_break_point_index(stop) == y;
      const GLAY_BreakAppeal before = y > b->first ? appeal_before(props, step, l, y) : GLAY_BREAK_APPEAL_LAST_RESORT;
      b->rest = rest_of(l, y, begun);
      b->top = begun ? glay_unit_zero() : glay_unit_sub(t->start, b->lift, &l->clamped);
      GLAY_BreakWish wish = l->forces && y > b->first ? wish_before(props, step, l, y) : (GLAY_BreakWish){0, 0, 0};
      if (wish.force && glay__break_wish_here(&glay_step_space(step)->fragmentainer, &wish)) {
        b->wish = wish;
        stop_rows(l, GLAY_BREAK_APPEAL_PERFECT);
        break;
      }
      if (told && y > b->first) {
        stop_rows(l, before);
        break;
      }
      const GLAY_Unit end = glay_unit_add(b->top, b->rest, &l->clamped);
      const GLAY_Unit needed = y + 1 == g->rows ? glay_unit_add(end, tail, &l->clamped) : end;
      const bool fits = glay_unit_cmp(end, b->left) <= 0;
      if (y > b->first && (glay_unit_cmp(b->top, b->left) >= 0 || (fits && glay_unit_cmp(needed, b->left) > 0))) {
        /* No room for any of it, or none for the table's end edges, before which no break is. */
        b->has_shortage = true;
        b->shortage = glay_unit_sub(needed, b->left, &l->clamped);
        stop_rows(l, before);
        break;
      }
      if (y == b->first && preceded(l) && (glay_unit_cmp(b->top, b->left) >= 0 || (fits && glay_unit_cmp(needed, b->left) > 0))) {
        b->push = true;
        break;
      }
      if (y > b->first && (!b->passed || before >= b->best)) {
        b->passed = true;
        b->best = before;
        b->best_row = y;
      }
      if ((r = reserve(l, y, error)) != GLAY_OK) {
        return r;
      }
      if (!begun && (t->collapsed || (fits && !row_forces(props, step, l, y) && glay_unit_cmp(glay_unit_add(b->top, reach_of(props, step, l, w->held, y), &l->clamped), b->left) <= 0))) {
        b->tallest = glay_unit_max_of(b->tallest, avoids(props, step, l->columns.boxes.rows[y]) ? b->rest : glay_unit_zero());
        row_here(l, y, b->top, b->rest, true);
        continue;
      }
      if (glay_unit_cmp(b->top, b->left) >= 0 && glay_unit_cmp(b->top, glay_unit_zero()) > 0) {
        stop_rows(l, GLAY_BREAK_APPEAL_LAST_RESORT); /* the table's start edges fill the fragmentainer */
        break;
      }
      for (size_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
        l->held[i - l->cell_base] = NULL;
      }
      b->asking = true;
      b->second = false;
      b->tall = glay_unit_min_of(b->rest, glay_unit_max_of(glay_unit_sub(b->left, b->top, &l->clamped), glay_unit_zero()));
      l->cell = g->first_cell[y];
    }
    while (l->cell < g->first_cell[y + 1]) {
      const size_t i = l->cell - l->cell_base;
      if (cell_whole(props, step, l, l->cell)) {
        /* It is all in the row's first fragment, and overflows that; there is none of it in the others. */
        if (!b->second && !row_begun(l, y)) {
          l->held[i] = glay_layout_result_ref(w->held[l->cell]);
          b->tallest = glay_unit_max_of(b->tallest, tall_of(l, l->cell));
        }
      }
      else if (!b->second || glay_unit_cmp(tall_of(l, l->cell), b->tall) < 0) {
        break;
      }
      l->cell++;
    }
    if (l->cell < g->first_cell[y + 1]) {
      *asked = true;
      return ask_broken(step, l, error);
    }
    bool moves = false, again = false;
    for (size_t i = g->first_cell[y]; i < g->first_cell[y + 1]; i++) {
      if (cell_whole(props, step, l, i)) {
        if (!b->second && !row_begun(l, y) && glay_step_space(step)->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE && !preceded(l) &&
            (r = refuse(l, l->columns.boxes.cells[i], "a cell that stays whole and is taller than its page", "7.B7", error)) != GLAY_OK) {
          return r;
        }
        moves = moves || (!row_begun(l, y) && preceded(l)); /* (it is as tall as the row, which has no room) */
        continue;
      }
      const GLAY_BreakToken * token = glay_fragment_break_token(glay_layout_result_fragment(held(l, i)));
      moves = moves || (token && glay_break_token_before(token));
    }
    if (moves) {
      /* Nothing of one of its cells has room: the row begins in the next fragmentainer. */
      row_drop(l, y);
      if (y > b->first) {
        stop_rows(l, appeal_before(props, step, l, y));
      }
      else if (preceded(l)) {
        b->push = true;
      }
      else {
        return fail(error, GLAY_ERR_INTERNAL, "A cell did not begin in an empty fragmentainer");
      }
      break;
    }
    if ((r = row_answered(props, step, l, y, &again, error)) != GLAY_OK) {
      return r;
    }
    if (again) {
      b->second = true;
      l->cell = g->first_cell[y];
      continue;
    }
    row_here(l, y, b->top, b->tall, false);
    b->lift = glay_unit_sub(glay_unit_add(t->start, t->size, &l->clamped), glay_unit_add(b->top, b->tall, &l->clamped), &l->clamped);
  }
  if (!b->stopped && !b->push && b->end > b->first) {
    const GLAY_TableTrack * last = track(l, b->end - 1);
    if (glay_unit_cmp(tail, glay_unit_zero()) > 0 &&
        glay_unit_cmp(glay_unit_add(glay_unit_add(last->start, last->size, &l->clamped), tail, &l->clamped), b->left) > 0) {
      stop_rows(l, GLAY_BREAK_APPEAL_LAST_RESORT); /* all its rows are here, and its end edges go on alone */
    }
  }
  return GLAY_OK;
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
  if (!from) {
    const GLAY_Unit all = glay_unit_add(glay_unit_add(l->start, l->block, &l->clamped),
        glay_unit_add(l->padding.block_end, l->border.block_end, &l->clamped), &l->clamped);
    const Unbuilt why = unbuilt(props, step, l);
    b->reach = all;
    for (uint32_t y = 0; y < l->columns.grid.rows; y++) {
      if (!l->tracks[y].collapsed) {
        b->reach = glay_unit_max_of(b->reach, glay_unit_add(l->tracks[y].start, reach_of(props, step, l, l->held, y), &l->clamped));
      }
    }
    l->forces = glay__break_forces(props, &l->columns.flow, space->fragmentainer.kind == GLAY_FRAGMENTATION_PAGE, glay_step_box(step));
    if (!l->forces && glay_unit_cmp(b->reach, b->left) <= 0 && !space->stop_at) {
      for (uint32_t y = l->columns.grid.rows; !why.feature && y-- > 1 && b->best != GLAY_BREAK_APPEAL_PERFECT;) {
        const GLAY_BreakAppeal appeal = appeal_before(props, step, l, y);
        if (!b->passed || appeal > b->best) {
          b->passed = true;
          b->best = appeal;
          b->best_row = y;
        }
      }
      return GLAY_OK;
    }
    if (why.feature) {
      return refuse(l, glay_step_box(step), why.feature, why.step, error);
    }
  }
  else {
    const TableBreakData * was = (const TableBreakData *)glay_break_token_data(from, &size);
    if (size != sizeof b->was || was->row > l->columns.grid.rows) {
      return fail(error, GLAY_ERR_INTERNAL, "A table was resumed from another box's break token");
    }
    b->was = *was;
  }
  if (!l->record && (r = record_make(l, error)) != GLAY_OK) {
    return r;
  }
  b->on = true;
  b->first = b->end = l->row_base = l->row_at = b->was.row;
  const bool rows = b->first < l->columns.grid.rows;
  l->cell_base = l->columns.grid.rows ? l->columns.grid.first_cell[b->first] : 0;
  l->group_at = rows ? l->columns.boxes.group_of_row[b->first] : from ? l->columns.boxes.group_count : 0;
  if (from) {
    /* Neither the edges before the rows nor the spacing before the first of these are here again. */
    b->lift = rows ? l->record->whole.tracks[b->first].start : glay_unit_zero();
    l->start = l->border.block_start = l->padding.block_start = glay_unit_zero();
  }
  return GLAY_OK;
}

/* The rows are placed: how tall the grid is here. */
static void break_size(GridLocal * l) {
  GridBreak * b = &l->brk;
  const GLAY_TableTrack * last = b->end > b->first ? track(l, b->end - 1) : NULL;
  const GLAY_Unit reached = last ? glay_unit_add(last->start, last->size, &l->clamped) : l->start;
  if (b->stopped) {
    /* "its content box extends to fill any remaining fragmentainer extent" (css-break-4, 5.3) */
    l->border.block_end = l->padding.block_end = glay_unit_zero();
    l->block = glay_unit_sub(glay_unit_max_of(b->left, reached), l->start, &l->clamped);
    return;
  }
  const GLAY_Unit after = last ? glay_unit_add(reached, end_edges(l), &l->clamped) : glay_unit_zero();
  const GLAY_Unit end = !last ? glay_unit_max_of(rowless(l), l->start)
      : glay_unit_add(reached, glay_unit_max_of(glay_unit_min_of(end_gap(l), glay_unit_sub(b->left, after, &l->clamped)), glay_unit_zero()), &l->clamped);
  l->block = glay_unit_sub(end, l->start, &l->clamped);
}

/* The tokens of the cells of the row that goes on, one for each. */
static GLAY_Result cell_tokens(GridLocal * l, uint32_t y, GLAY_BreakToken ** out, GLAY_Error * error) {
  const GLAY_TableGrid * g = &l->columns.grid;
  const GridBreak * b = &l->brk;
  const size_t first = g->first_cell[y], n = g->first_cell[y + 1] - first;
  GLAY_Result r = GLAY_OK;
  for (size_t i = 0; r == GLAY_OK && i < n; i++) {
    const GLAY_LayoutResult * res = held(l, first + i);
    const GLAY_BreakToken * t = res ? glay_fragment_break_token(glay_layout_result_fragment(res)) : NULL;
    if (t) {
      out[i] = glay_break_token_ref((GLAY_BreakToken *)glay__mutable(t));
      continue;
    }
    /* Its content is all laid out, and only what its row has left of its height is still to come. */
    const GLAY_BreakToken * was = row_begun(l, y) ? glay_break_token_child(b->from, i) : NULL;
    BlockBreakData data;
    GLAY_BreakTokenInit init;
    memset(&data, 0, sizeof data);
    memset(&init, 0, sizeof init);
    init.box = l->columns.boxes.cells[first + i];
    init.consumed_block_size = glay_unit_add(was ? glay_break_token_consumed_block_size(was) : glay_unit_zero(), b->tall, &l->clamped);
    init.data = &data;
    init.data_size = sizeof data;
    init.finished = true;
    r = glay_break_token_create(l->allocator, &init, &out[i], error);
  }
  return r;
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
  size_t n = 0;
  GLAY_Result r = GLAY_OK;
  if (!b->on || (b->from && (r = glay_fragment_builder_set_part(l->whole.builder, GLAY_FRAGMENT_CONTINUED, before, error)) != GLAY_OK) ||
      !(b->stopped || b->push)) {
    return r;
  }
  memset(&init, 0, sizeof init);
  memset(&data, 0, sizeof data);
  init.box = glay_step_box(step);
  init.before = b->push;
  init.cause = b->wish.force ? GLAY_BREAK_CAUSE_FORCED : GLAY_BREAK_CAUSE_ROOM;
  init.wish = b->wish;
  if (!b->push) {
    data.row = b->end;
    if (b->goes_on) {
      const GLAY_Unit all = l->record->whole.tracks[--data.row].size;
      const GLAY_Unit left = glay_unit_max_of(glay_unit_sub(b->rest, b->tall, &l->clamped), glay_unit_zero());
      data.begun = 1;
      data.of = glay_unit_to_raw(all);
      data.done = glay_unit_to_raw(glay_unit_sub(all, left, &l->clamped));
      n = l->columns.grid.first_cell[data.row + 1] - l->columns.grid.first_cell[data.row];
      if (!(cells = (GLAY_BreakToken **)take(a, n, sizeof(GLAY_BreakToken *)))) {
        return fail(error, GLAY_ERR_OOM, "Out of memory for the break tokens of a table's row");
      }
      r = cell_tokens(l, data.row, cells, error);
    }
    init.data = &data;
    init.data_size = sizeof data;
    init.consumed_block_size = glay_unit_add(before, size, &l->clamped);
    init.children = cells;
    init.child_count = n;
    init.record = l->record;
    init.record_ref = record_ref;
    init.record_unref = record_unref;
  }
  if (r == GLAY_OK && (r = glay_break_token_create(a, &init, &t, error)) == GLAY_OK) {
    glay_fragment_builder_set_break_token(l->whole.builder, t);
    glay_break_token_unref(t);
  }
  for (size_t i = 0; i < n; i++) {
    glay_break_token_unref(cells[i]);
  }
  if (cells) {
    a->free_fn(a->ctx, cells);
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
  out->tallest_unbreakable = b->tallest;
  if (!b->push && b->passed && (!b->stopped || b->best > b->took)) {
    const GLAY_Result r = glay_break_point_create(l->allocator, glay_step_box(step), GLAY_BREAK_BEFORE_ROW, b->best_row, b->best, NULL, &b->better, error);
    if (r != GLAY_OK) {
      return r;
    }
    out->best_break = b->better;
  }
  if (!b->on && !l->refusal_count) {
    glay_deps_room(deps, b->reach);
    return GLAY_OK;
  }
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_FRAGMENTAINER_START, glay_unit_zero());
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
  if ((r = make_rows(data, step, l, waiting, error)) != GLAY_OK || *waiting ||
      (r = glay__table_record(a, &l->columns, glay_step_box(step), l->tracks, &record, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__fragment_builder_set_table(grid->builder, record);
  if ((r = set_overflow(props, step, l, size, grid->builder, error)) != GLAY_OK ||
      (r = glay__oof_outputs(a, &grid->oof, grid->builder, &escaped, &outputs.out_of_flow_count, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  if (last_row(l) > first_row(l)) {
    const uint32_t top = first_row(l), low = last_row(l) - 1;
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
    outputs.refusal_count = l->refusal_count;
    glay_deps_init(&deps);
    if ((r = break_answer(step, l, &outputs, &deps, error)) != GLAY_OK) {
      glay_fragment_unref(fragment);
      if (escaped) {
        a->free_fn(a->ctx, escaped);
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
    if (l->reads_captions) {
      glay_deps_exact(&deps, GLAY_FIELD_TABLE_CAPTIONS, glay_unit_zero());
    }
    r = glay_layout_result_create(a, fragment, &outputs, &deps, space, &out, error);
    glay_fragment_unref(fragment);
  }
  if (escaped) {
    a->free_fn(a->ctx, escaped);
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
    if (glay_step_op(step) == GLAY_OP_RESUME) {
      const GridRecord * record = (const GridRecord *)glay_break_token_record(glay_step_break_token(step));
      const GLAY_ConstraintSpace * space = glay_step_space(step);
      const GLAY_Size * given = record && record->whole.orthogonal ? &space->fixed_block : &space->fixed_inline;
      if (record && given->kind == GLAY_SIZE_DEFINITE &&
          !glay_unit_cmp(glay_unit_max_of(glay_unit_sub(given->value, record->whole.edges, NULL), glay_unit_zero()), record->whole.content)) {
        record_take(l, record);
        if ((r = break_begin(props, step, l, error)) != GLAY_OK) {
          return r;
        }
        l->pass = CELL_BROKEN;
        break;
      }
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
        ask_layout(step, l);
        return GLAY_OK;
      }
      if (l->pass == CELL_STRETCHED) {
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
      break_size(l);
    }
    if ((r = answer_layout(data, step, l, &asked, error)) == GLAY_OK && asked) {
      return GLAY_OK;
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
