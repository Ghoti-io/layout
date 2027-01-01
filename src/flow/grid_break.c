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

/*
 * A grid container across fragmentainers (CSS Grid 2, "Fragmenting Grid Layout"; design.md section 16): what the walk of flex_break.c asks
 * of the picture it cuts. The grid of grid.c runs once, in no fragmentainer; its rows are the walk's, in one flow. An item over several
 * rows is beside them.
 *
 * Of a grid lanes container whose lanes are rows that holds as well. Where they are columns each lane is a flow of its own, and each of
 * its items a row, as the columns of a flex container are (CSS Grid 3, #stacking-axis-pagination).
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <stdlib.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "row_break.h"
#include "wrap_flow.h"

typedef struct GridPicture {
  GLAY_Grid * grid;
  bool definite;   /* the container's block size is given */
  size_t * by[2];  /* the items by the row they begin in, and by the one they end in; in item order in each */
  size_t * at[2];  /* where those of each row are in that */
  bool * apart;    /* the subgrids that a break is forced in: each breaks by itself, as both pinned browsers have it; NULL: none */
  size_t lanes;    /* of columns of grid lanes, how many hold an item: by[0] and at[0] are then by lane, */
  bool spanner;    /* and one of their items is in several of them */
  size_t * order;  /* the items by where they are in the picture, */
  size_t * first;  /* each item's lanes, */
  size_t * wide;
  size_t * where;  /* and, from row_at[item] on, its place in each */
  size_t * row_at;
} GridPicture;

static const GLAY_Grid * grid_of(const void * picture) {
  return ((const GridPicture *)picture)->grid;
}

static void grid_free(const GLAY_Allocator * a, void * picture) {
  GridPicture * p = (GridPicture *)picture;
  glay__grid_free(a, p->grid);
  a->free_fn(a->ctx, p->apart);
  a->free_fn(a->ctx, p->order);
  a->free_fn(a->ctx, p->first);
  a->free_fn(a->ctx, p->wide);
  a->free_fn(a->ctx, p->where);
  a->free_fn(a->ctx, p->row_at);
  for (int i = 0; i < 2; i++) {
    a->free_fn(a->ctx, p->by[i]);
    a->free_fn(a->ctx, p->at[i]);
  }
  a->free_fn(a->ctx, p);
}

static bool grid_single(const void * picture) {
  (void)picture;
  return false;
}

static bool grid_fixed(GLAY_ModeStep * step, const BlockLocal * l, const void * in, const void * picture) {
  (void)step, (void)l, (void)in, (void)picture;
  return false; /* a row of a given height is one that does not grow: glay__grid_row() */
}

static size_t grid_count(const void * picture) {
  return glay__grid_rows(grid_of(picture)) ? glay__grid_count(grid_of(picture)) : 0;
}

static size_t grid_flows(const void * picture) {
  return glay__grid_rows(grid_of(picture)) != 0;
}

static size_t grid_rows(const void * picture, size_t flow) {
  (void)flow;
  return glay__grid_rows(grid_of(picture));
}

static size_t grid_items(const void * picture, size_t flow, size_t row, bool ending) {
  const size_t * at = ((const GridPicture *)picture)->at[ending];
  (void)flow;
  return at[row + 1] - at[row];
}

static size_t grid_item(const void * picture, size_t flow, size_t row, bool ending, size_t index) {
  const GridPicture * p = (const GridPicture *)picture;
  (void)flow;
  return p->by[ending][p->at[ending][row] + index];
}

static void grid_row(const void * picture, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end) {
  (void)flow;
  glay__grid_row(grid_of(picture), row, false, start, end);
}

/* An item that was let go is as high as it was laid (grid.h, glay__grid_let_go()). */
static void grid_let_go(void * picture) {
  glay__grid_let_go(((GridPicture *)picture)->grid);
}

static bool grid_held(const void * picture, size_t item) {
  return glay__grid_item_held(grid_of(picture), item);
}

static bool grid_take(void * picture, size_t item, GLAY_LayoutResult * result) {
  return glay__grid_item_take(((GridPicture *)picture)->grid, item, result);
}

static void grid_facts(const void * picture, bool fixed, size_t item, GLAY_RowFacts * out) {
  const GridPicture * p = (const GridPicture *)picture;
  const GLAY_ConstraintSpace * space = glay__grid_item_space(p->grid, item);
  GLAY_FlexPlaced is;
  GLAY_Unit start, end;
  (void)fixed;
  glay__grid_item(p->grid, item, &is);
  out->box = is.box;
  out->result = (GLAY_LayoutResult *)glay__mutable(is.result);
  out->start = is.block_offset;
  out->end = glay_unit_add(is.block_offset, glay__grid_item_high(p->grid, item), NULL);
  out->above = is.margin[2];
  out->below = is.margin[3];
  out->row = glay__grid_item_rows(p->grid, item, &out->rows);
  out->shares = glay__grid_item_shares(p->grid, item) && !(p->apart && p->apart[item]);
  out->keeps = glay__grid_row(p->grid, out->row, p->definite, &start, &end) && out->rows == 1 && !out->shares;
  out->stretches = space->fixed_block.kind == GLAY_SIZE_DEFINITE && space->flex_block == GLAY_FLEX_BLOCK_NONE && !glay__box_replaced(is.box);
  out->gives = out->stretches && out->keeps && !glay__table_wrapper(is.box) && !glay__grid_item_overfull(p->grid, item);
  out->spaced = glay_unit_cmp(is.block_offset, start) > 0;
}

static void grid_space(GLAY_ModeStep * step, BlockLocal * l, const void * input, const void * picture, size_t item, GLAY_ConstraintSpace * out) {
  const GLAY_GridInput * in = (const GLAY_GridInput *)input;
  GLAY_FlexPlaced is;
  (void)l;
  glay__grid_item(grid_of(picture), item, &is);
  *out = *glay__grid_item_space(grid_of(picture), item);
  /* (What it points to may be gone since the picture was made.) */
  out->environment = glay_step_space(step)->environment;
  out->scrollport = *in->scrollport;
  out->wrap = in->wrapped ? glay__wrap_told(in->wrapped->told, is.box) : NULL;
}

static size_t lane_flows(const void * picture) {
  return ((const GridPicture *)picture)->lanes;
}

static bool lane_single(const void * picture) {
  (void)picture;
  return true;
}

static size_t lane_rows(const void * picture, size_t flow) {
  const size_t * at = ((const GridPicture *)picture)->at[0];
  return at[flow + 1] - at[flow];
}

static size_t lane_items(const void * picture, size_t flow, size_t row, bool ending) {
  (void)picture, (void)flow, (void)row, (void)ending;
  return 1;
}

static size_t lane_item(const void * picture, size_t flow, size_t row, bool ending, size_t index) {
  const GridPicture * p = (const GridPicture *)picture;
  (void)ending, (void)index;
  return p->by[0][p->at[0][flow] + row];
}

static void lane_facts(const void * picture, bool fixed, size_t item, GLAY_RowFacts * out) {
  const GridPicture * p = (const GridPicture *)picture;
  const GLAY_ConstraintSpace * space = glay__grid_item_space(p->grid, item);
  GLAY_FlexPlaced is;
  size_t span;
  bool grows;
  (void)fixed;
  glay__grid_item(p->grid, item, &is);
  glay__grid_lanes_lane(p->grid, item, &span, &grows);
  out->box = is.box;
  out->result = (GLAY_LayoutResult *)glay__mutable(is.result);
  out->start = is.block_offset;
  out->end = glay_unit_add(is.block_offset, glay__grid_item_high(p->grid, item), NULL);
  out->above = is.margin[2];
  out->below = is.margin[3];
  out->rows = 1;
  out->keeps = true;
  /* (As an item of a flex container's column that is as high as its content.) */
  out->stretches = out->gives = grows && space->fixed_block.kind != GLAY_SIZE_DEFINITE;
}

/* The margin box of the item. */
static void lane_row(const void * picture, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end) {
  GLAY_RowFacts is;
  memset(&is, 0, sizeof is);
  lane_facts(picture, false, lane_item(picture, flow, row, false, 0), &is);
  *start = glay_unit_sub(is.start, is.above, NULL);
  *end = glay_unit_add(is.end, is.below, NULL);
}

static bool lane_across(const void * picture) {
  return ((const GridPicture *)picture)->spanner;
}

static void lane_crosses(const void * picture, size_t item, size_t * from, size_t * count) {
  const GridPicture * p = (const GridPicture *)picture;
  *from = p->first[item];
  *count = p->wide[item];
}

static size_t lane_row_in(const void * picture, size_t item, size_t flow) {
  const GridPicture * p = (const GridPicture *)picture;
  return p->where[p->row_at[item] + flow - p->first[item]];
}

static size_t lane_swept(const void * picture, size_t index) {
  return ((const GridPicture *)picture)->order[index];
}

static GLAY_Unit lane_between(const void * picture) {
  return glay__grid_lanes_gap(((const GridPicture *)picture)->grid);
}

/* Where an item's margin box begins in the picture. */
typedef struct LanePlace {
  GLAY_Unit start;
  size_t item;
} LanePlace;

static int place_cmp(const void * a, const void * b) {
  const LanePlace * x = (const LanePlace *)a, * y = (const LanePlace *)b;
  const int c = glay_unit_cmp(x->start, y->start);
  return c ? c : x->item < y->item ? -1 : x->item > y->item;
}

/* The items by their lane, from the top of each down, which is not the order they were placed in where lanes are filled from their
   end or densely. One in several lanes is in each of them. A lane with nothing in it is no flow. */
static bool by_lane(const GLAY_Allocator * a, GridPicture * p, uint64_t limit, bool * over) {
  const size_t count = glay__grid_count(p->grid), n = count ? count : 1;
  LanePlace * places;
  size_t top = 0, total = 0, span;
  size_t * map = NULL;
  bool grows, done = false;
  *over = false;
  for (size_t i = 0; i < count; i++) {
    const size_t lane = glay__grid_lanes_lane(p->grid, i, &span, &grows);
    top = lane + span > top ? lane + span : top;
    total += span;
    p->spanner = p->spanner || span > 1;
    if (total > limit) {
      *over = true;
      return false;
    }
  }
  places = (LanePlace *)a->calloc_fn(a->ctx, n, sizeof *places);
  map = (size_t *)a->calloc_fn(a->ctx, top + 1, sizeof *map);
  if (!places || !map || !(p->order = (size_t *)a->calloc_fn(a->ctx, n, sizeof *p->order)) ||
      !(p->first = (size_t *)a->calloc_fn(a->ctx, n, sizeof *p->first)) || !(p->wide = (size_t *)a->calloc_fn(a->ctx, n, sizeof *p->wide)) ||
      !(p->row_at = (size_t *)a->calloc_fn(a->ctx, n, sizeof *p->row_at)) ||
      !(p->where = (size_t *)a->calloc_fn(a->ctx, total + 1, sizeof *p->where)) ||
      !(p->by[0] = (size_t *)a->calloc_fn(a->ctx, total + 1, sizeof *p->by[0])) ||
      !(p->at[0] = (size_t *)a->calloc_fn(a->ctx, top + 1, sizeof *p->at[0]))) {
    goto out;
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_FlexPlaced is;
    glay__grid_item(p->grid, i, &is);
    places[i] = (LanePlace){glay_unit_sub(is.block_offset, is.margin[2], NULL), i};
    const size_t lane = glay__grid_lanes_lane(p->grid, i, &span, &grows);
    for (size_t t = lane; t < lane + span; t++) {
      map[t]++;
    }
  }
  if (count > 1) {
    qsort(places, count, sizeof *places, place_cmp);
  }
  /* Which flow each lane that holds an item is. */
  for (size_t t = 0; t < top; t++) {
    const size_t held = map[t];
    map[t] = p->lanes;
    p->lanes += held != 0;
  }
  {
    size_t * filled = (size_t *)a->calloc_fn(a->ctx, p->lanes + 1, sizeof *filled);
    size_t used = 0;
    if (!filled) {
      goto out;
    }
    for (size_t k = 0; k < count; k++) {
      const size_t i = places[k].item, lane = glay__grid_lanes_lane(p->grid, i, &span, &grows);
      p->order[k] = i;
      p->first[i] = map[lane];
      p->wide[i] = span;
      p->row_at[i] = used;
      for (size_t t = map[lane]; t < map[lane] + span; t++) {
        p->where[used++] = filled[t]++;
      }
    }
    for (size_t t = 0, at = 0; t < p->lanes; t++) {
      p->at[0][t] = at;
      at += filled[t];
      filled[t] = 0;
    }
    p->at[0][p->lanes] = used;
    for (size_t k = 0; k < count; k++) {
      const size_t i = p->order[k];
      for (size_t t = p->first[i]; t < p->first[i] + p->wide[i]; t++) {
        p->by[0][p->at[0][t] + filled[t]++] = i;
      }
    }
    a->free_fn(a->ctx, filled);
  }
  done = true;
out:
  a->free_fn(a->ctx, places);
  a->free_fn(a->ctx, map);
  return done;
}

static GLAY_Result grid_run(GLAY_ModeStep * step, BlockLocal * l, const void * input, const void * was, void ** picture, bool * asked, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_GridInput in = *(const GLAY_GridInput *)input;
  GridPicture * p;
  GLAY_Result r;
  size_t count, rows;
  in.first = was ? grid_of(was) : NULL;
  in.breaks = true;
  if ((r = glay__grid_run(&l->grid, step, &in, asked, error)) != GLAY_OK || *asked) {
    return r;
  }
  if (!(p = (GridPicture *)a->calloc_fn(a->ctx, 1, sizeof *p))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a grid container", NULL);
  }
  p->grid = l->grid;
  p->definite = in.content_block->kind == GLAY_SIZE_DEFINITE;
  l->grid = NULL;
  if (glay__grid_lanes_axis(p->grid) == 1) {
    bool over;
    if (!by_lane(a, p, glay_step_limits(step)->max_grid_cells, &over)) {
      grid_free(a, p);
      return over ? glay__block_fail(error, GLAY_ERR_LIMIT, "A grid lanes container's items take more lanes than the limit on grid cells",
                        "max_grid_cells")
                  : glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a grid container", NULL);
    }
    *picture = p;
    return GLAY_OK;
  }
  rows = glay__grid_rows(p->grid);
  count = grid_count(p);
  for (int k = 0; rows && k < 2; k++) {
    if (!(p->at[k] = (size_t *)a->calloc_fn(a->ctx, rows + 1, sizeof *p->at[k])) || (count && !(p->by[k] = (size_t *)a->calloc_fn(a->ctx, count, sizeof *p->by[k])))) {
      grid_free(a, p);
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a grid container", NULL);
    }
    /* Counted, summed, and put in from the last on. */
    for (size_t i = 0; i < count; i++) {
      size_t n, row = glay__grid_item_rows(p->grid, i, &n);
      p->at[k][row + (k ? n - 1 : 0)]++;
    }
    for (size_t t = 1; t <= rows; t++) {
      p->at[k][t] += p->at[k][t - 1];
    }
    for (size_t i = count; i > 0; i--) {
      size_t n, row = glay__grid_item_rows(p->grid, i - 1, &n);
      p->by[k][--p->at[k][row + (k ? n - 1 : 0)]] = i - 1;
    }
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_FlexPlaced is;
    glay__grid_item(p->grid, i, &is);
    if (!glay__grid_item_shares(p->grid, i) || !glay__break_forces(l->data->props, &l->flow, &l->brk.within, is.box)) {
      continue;
    }
    if (!p->apart && !(p->apart = (bool *)a->calloc_fn(a->ctx, count, sizeof *p->apart))) {
      grid_free(a, p);
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a grid container", NULL);
    }
    p->apart[i] = true;
  }
  *picture = p;
  return GLAY_OK;
}

static void grid_lines(const void * picture, size_t row, int64_t * above, int64_t * below) {
  glay__grid_row_lines(grid_of(picture), row, above, below);
}

static bool grid_shared(const void * picture) {
  return glay__grid_rows_shared(grid_of(picture));
}

static const GLAY_RowKind kGridRows = {true, grid_run, grid_free, grid_single, grid_fixed, grid_count, grid_flows, grid_rows, grid_items, grid_item, grid_row,
    grid_facts, grid_space, grid_lines, grid_shared, NULL, NULL, NULL, NULL, NULL, grid_let_go, grid_held, grid_take};

static const GLAY_RowKind kLaneColumns = {false, grid_run, grid_free, lane_single, grid_fixed, grid_count, lane_flows, lane_rows, lane_items, lane_item,
    lane_row, lane_facts, grid_space, NULL, NULL, lane_across, lane_crosses, lane_row_in, lane_swept, lane_between,
    grid_let_go, grid_held, grid_take};

/* Which of the two a container is is known from its picture, which is made before the walk. A token's record says it again. */
static const GLAY_RowKind * grid_kind(const GLAY_Box * box, const GLAY_FlowProps * props) {
  return glay__grid_lanes_box(box, props) == 1 ? &kLaneColumns : &kGridRows;
}

GLAY_Result glay__grid_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_GridInput * in, bool * asked, GLAY_Error * error) {
  return glay__rows_break(step, l, grid_kind(l->box, l->data->props), in, asked, error);
}

/* Whether this is a part of the container, and not all of it. */
static bool in_parts(const BlockLocal * l) {
  return l->brk.from || l->flex_break->later_count;
}

const GLAY_Grid * glay__block_grid(const BlockLocal * l) {
  return l->data->grid && l->flex_break && l->flex_break->record ? grid_of(l->flex_break->record->picture) : l->grid;
}

size_t glay__grid_break_item(const BlockLocal * l, size_t index, GLAY_FlexPlaced * out) {
  const Placed * p = &l->flex_break->placed[index];
  glay__grid_item_as(glay__block_grid(l), l->data->props, &l->flow, p->item, p->result, out);
  out->block_offset = p->top;
  out->again = p->again;
  return p->item;
}

/* The `k`th fragment of an item of grid lanes here, for the fragment's baselines. */
static GLAY_LaneBaseline lane_here(const void * data, size_t k, bool last) {
  const BlockLocal * l = (const BlockLocal *)data;
  GLAY_FlexPlaced it;
  const size_t item = glay__grid_break_item(l, k, &it);
  const bool own = last ? it.baselines.has_last : it.baselines.has_first;
  bool clamped = false; /* (what saturates here saturates again where the baseline is set) */
  const GLAY_Unit line = !own ? glay__synthesized_item_baseline(&l->flow,
                                    glay_fragment_size_in(glay_layout_result_fragment(it.result), &l->flow).block_size, &clamped)
                         : last ? it.baselines.last
                                : it.baselines.first;
  return (GLAY_LaneBaseline){item, glay_unit_to_raw(it.block_offset) + glay_unit_to_raw(line), own};
}

size_t glay__grid_break_baseline_item(const BlockLocal * l, bool last, bool * item_last) {
  const GLAY_FlexBreak * b = l->flex_break;
  *item_last = last;
  if (glay__grid_lanes_axis(glay__block_grid(l)) == 1) {
    /* Of what is here: the items first and last in their lanes in this fragment, each with the baselines it has here
       (web-platform-tests; #grid-lanes-baseline-alignment speaks of the container, not of its fragments). */
    return glay__grid_lanes_baseline_item(glay__block_grid(l), last, b->placed_count, lane_here, l);
  }
  return b->row_count ? glay__grid_rows_baseline_item(glay__block_grid(l), b->rows[0].row, b->rows[b->row_count - 1].row, last, item_last) : (size_t)-1;
}

/* The gaps of the part of a grid lanes container that is here (CSS Gap Decorations 1, "fragmentation"): of what of its items is,
   between the columns over all of the part, between rows over the rows that are here. */
static GLAY_Result lane_part_gaps(BlockLocal * l, int axis, GLAY_Unit inline_start, GLAY_Unit block_start, uint64_t limit,
    GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Grid * grid = glay__block_grid(l);
  GLAY_LanePiece * pieces = NULL;
  GLAY_GapSpan * rows = NULL;
  GLAY_GridPart part;
  GLAY_Result r;
  memset(&part, 0, sizeof part);
  if ((b->placed_count && !(pieces = (GLAY_LanePiece *)a->calloc_fn(a->ctx, b->placed_count, sizeof *pieces))) ||
      (axis == 2 && !(rows = (GLAY_GapSpan *)a->calloc_fn(a->ctx, b->row_count, sizeof *rows)))) {
    r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
    goto done;
  }
  for (size_t i = 0; i < b->placed_count; i++) {
    const Placed * p = &b->placed[i];
    const GLAY_Fragment * f = glay_layout_result_fragment(p->result);
    const GLAY_BreakToken * on = glay_fragment_break_token(f);
    pieces[i] = (GLAY_LanePiece){p->item, p->top, glay_fragment_size_in(f, &l->flow).block_size,
        glay_fragment_part(f) == GLAY_FRAGMENT_FIRST, !on || glay_break_token_ended(on)};
  }
  part.pieces = pieces;
  part.piece_count = b->placed_count;
  if (axis == 2) {
    for (size_t i = 0; i < b->row_count; i++) {
      rows[i] = (GLAY_GapSpan){b->rows[i].top, b->rows[i].bottom};
    }
    part.first = b->rows[0].row;
    part.count = b->row_count;
    part.rows = rows;
  }
  else {
    /* The stacking range as far as it is here: what is left of the picture's, within the room, where the height is given. */
    const GLAY_GapSpan whole = glay__grid_lanes_range(grid);
    const GLAY_Unit done = l->brk.from ? glay_break_token_consumed_block_size(l->brk.from) : glay_unit_zero();
    part.range = (GLAY_GapSpan){l->brk.from ? glay_unit_zero() : whole.start, b->end};
    if (((const GridPicture *)b->record->picture)->definite) {
      part.range.end = glay_unit_max_of(b->end, glay_unit_min_of(b->room, glay_unit_sub(whole.end, done, NULL)));
    }
    rows = (GLAY_GapSpan *)a->calloc_fn(a->ctx, 1, sizeof *rows);
    if (!rows) {
      r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
      goto done;
    }
    rows[0] = part.range;
    part.count = 1;
    part.rows = rows;
  }
  r = glay__grid_gaps(grid, a, inline_start, block_start, &part, limit, out, error);
done:
  a->free_fn(a->ctx, rows);
  a->free_fn(a->ctx, pieces);
  return r;
}

GLAY_Result glay__grid_break_gaps(BlockLocal * l, GLAY_Unit inline_start, GLAY_Unit block_start, uint64_t limit, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  GLAY_GapSpan * rows;
  GLAY_Result r;
  *out = NULL;
  if (!b->row_count) {
    return GLAY_OK;
  }
  const int axis = glay__grid_lanes_axis(glay__block_grid(l));
  if (axis) {
    /* All of it is as it was: its gaps are those. */
    if (!in_parts(l)) {
      return glay__grid_gaps(glay__block_grid(l), a, inline_start, block_start, NULL, limit, out, error);
    }
    return lane_part_gaps(l, axis, inline_start, block_start, limit, out, error);
  }
  if (!(rows = (GLAY_GapSpan *)a->calloc_fn(a->ctx, b->row_count, sizeof *rows))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
  }
  for (size_t i = 0; i < b->row_count; i++) {
    rows[i] = (GLAY_GapSpan){b->rows[i].top, b->rows[i].bottom};
  }
  if (b->later_count) {
    /* What is between the last row here and the end of the fragment is no gap, so what is between the columns goes on beside it. */
    rows[b->row_count - 1].end = glay_unit_max_of(rows[b->row_count - 1].end, b->end);
  }
  r = glay__grid_gaps(glay__block_grid(l), a, inline_start, block_start, &(GLAY_GridPart){.first = b->rows[0].row, .count = b->row_count, .rows = rows}, limit, out, error);
  a->free_fn(a->ctx, rows);
  return r;
}

/* ---- where the rows are in the whole of it ---- */

typedef struct RowPart {
  uint32_t row;
  bool begins, ends;
  GLAY_GapSpan at;
} RowPart;

struct GLAY_GridRows {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  RowRecord * record;
  GLAY_GridRows * before;
  GLAY_GapSpan * whole; /* each row, once all of them are over; until then NULL, and `parts` are those of one fragment */
  size_t count;
  RowPart parts[];
};

GLAY_GridRows * glay__grid_rows_ref(GLAY_GridRows * rows) {
  if (rows) {
    gcu_atomic_size_fetch_add(&rows->refs, 1);
  }
  return rows;
}

void glay__grid_rows_unref(GLAY_GridRows * rows) {
  while (rows && gcu_atomic_size_fetch_sub(&rows->refs, 1) == 1) {
    GLAY_GridRows * before = rows->before;
    glay__row_record_unref(rows->record);
    rows->allocator->free_fn(rows->allocator->ctx, rows->whole);
    rows->allocator->free_fn(rows->allocator->ctx, rows);
    rows = before;
  }
}

static bool same_span(GLAY_GapSpan a, GLAY_GapSpan b) {
  return glay_unit_cmp(a.start, b.start) == 0 && glay_unit_cmp(a.end, b.end) == 0;
}

bool glay__grid_rows_equal(const GLAY_GridRows * a, const GLAY_GridRows * b) {
  /* Of those some rows of which are to come, what each fragment has. */
  for (; a != b && a && b && !a->whole && !b->whole; a = a->before, b = b->before) {
    if (a->count != b->count) {
      return false;
    }
    for (size_t i = 0; i < a->count; i++) {
      const RowPart * x = &a->parts[i], * y = &b->parts[i];
      if (x->row != y->row || x->begins != y->begins || x->ends != y->ends || !same_span(x->at, y->at)) {
        return false;
      }
    }
  }
  if (a == b) {
    return true;
  }
  if (!a || !b || !a->whole || !b->whole || a->count != b->count) {
    return false;
  }
  for (size_t i = 0; i < a->count; i++) {
    if (!same_span(a->whole[i], b->whole[i])) {
      return false;
    }
  }
  return true;
}

const GLAY_GapSpan * glay__grid_rows_whole(const GLAY_GridRows * rows, const GLAY_Grid ** grid) {
  if (!rows || !rows->whole) {
    return NULL;
  }
  *grid = grid_of(rows->record->picture);
  return rows->whole;
}

static GLAY_GridRows * rows_new(const BlockLocal * l, size_t parts) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_GridRows * rows = parts > (SIZE_MAX - sizeof *rows) / sizeof(RowPart) ? NULL : (GLAY_GridRows *)a->calloc_fn(a->ctx, 1, sizeof *rows + parts * sizeof(RowPart));
  if (rows) {
    gcu_atomic_size_init(&rows->refs, 1);
    rows->allocator = a;
    rows->record = glay__row_record_ref(l->flex_break->record);
  }
  return rows;
}

GLAY_Result glay__grid_rows_note(BlockLocal * l, GLAY_GridRows * before, GLAY_Unit up, GLAY_GridRows ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  GLAY_GridRows * here, * all;
  size_t n;
  *out = NULL;
  /* (Columns of grid lanes have no rows to keep.) */
  if ((before && before->whole) || !b || !b->record || b->record->kind == &kLaneColumns) {
    *out = glay__grid_rows_ref(before);
    return GLAY_OK;
  }
  if (!(here = rows_new(l, b->row_count))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping where the rows of a grid are", NULL);
  }
  const GLAY_Unit content = glay_unit_add(glay__block_content_block_start(l), up, &l->clamped);
  here->before = glay__grid_rows_ref(before);
  here->count = b->row_count;
  for (size_t i = 0; i < b->row_count; i++) {
    const Row * r = &b->rows[i];
    here->parts[i] = (RowPart){r->row, !r->began, !r->on, {glay_unit_add(content, r->top, &l->clamped), glay_unit_add(content, r->bottom, &l->clamped)}};
  }
  if (b->later_count && !l->brk.within.discards) {
    *out = here;
    return GLAY_OK;
  }
  n = glay__grid_rows(grid_of(b->record->picture));
  if (!(all = rows_new(l, 0)) || !(all->whole = (GLAY_GapSpan *)l->allocator->calloc_fn(l->allocator->ctx, n ? n : 1, sizeof *all->whole))) {
    glay__grid_rows_unref(all);
    glay__grid_rows_unref(here);
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory keeping where the rows of a grid are", NULL);
  }
  all->count = n;
  for (size_t i = 0; b->later_count && i < n; i++) {
    /* What is after this is not shown: the rows end with what is. */
    all->whole[i].start = all->whole[i].end = glay_unit_add(content, b->end, &l->clamped);
  }
  for (const GLAY_GridRows * k = here; k; k = k->before) {
    for (size_t i = 0; i < k->count; i++) {
      const RowPart * p = &k->parts[i];
      all->whole[p->row].start = p->begins ? p->at.start : all->whole[p->row].start;
      all->whole[p->row].end = p->ends ? p->at.end : all->whole[p->row].end;
    }
  }
  glay__grid_rows_unref(here);
  *out = all;
  return GLAY_OK;
}
