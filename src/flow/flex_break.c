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
 * A flex container across fragmentainers (CSS Flexbox 1, "Fragmenting Flex Layout"; design.md section 16). The algorithm of
 * flex.c runs once, in no fragmentainer, and what it finds is the record that all the container's break tokens share. The pass
 * here cuts that picture: it goes from one row to the next, and changes what it finds in two ways only. A gap at a break goes
 * (CSS Gap Decorations 1, "In all cases, the gap disappears when it coincides with a fragmentation break"), and what a
 * break makes longer moves what comes after it. Nothing is flexed or aligned again: "grid, flex, and table fragmentation align
 * globally before fragments are created" (csswg-drafts 6812, resolved).
 *
 * A container whose main axis is the inline one is one flow, whose rows are its lines. One whose main axis is the block one
 * has a flow for each line, side by side, in which each item is a row. Rows are counted from top to bottom, as they lie.
 */

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "flex_internal.h"

/* The picture of a container, for the width it was made in: immutable but for the count. */
typedef struct FlexRecord {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_Flex * flex;
  GLAY_Unit content_inline;
  size_t * gaps;    /* the number of the first gap between items of each line */
  size_t gap_count; /* and how many there are */
  bool forces;      /* something in an item asks for a break (asks_inside()) */
} FlexRecord;

/* Where a flow goes on, as the token holds it. Of a row that has begun `at` is how much of its height, `of`, is laid out; of
   another it is where that begins from the start of the fragment: less than 0 where a margin before it is partly laid out. */
typedef struct FlowAt {
  uint32_t flow, row, begun;
  int32_t at, of;
} FlowAt;

/* The token's data, after a BlockBreakData: `flows` FlowAt, then for each child of the token the number of its item. */
typedef struct FlexBreakData {
  BlockBreakData box;
  uint32_t flows, items;
} FlexBreakData;

/* An item of the row that is being placed. */
typedef struct RowItem {
  size_t item;
  const GLAY_BreakToken * from; /* where it goes on; NULL: it begins, or is over */
  GLAY_LayoutResult * result;   /* what of it is here, a reference; NULL: nothing */
  GLAY_Unit top, natural;       /* where that is, and where the item begins in the picture */
  bool over;                    /* it ended in an earlier fragment */
  bool waits;                   /* it begins in a later one */
  bool sliced;                  /* no break may divide it, and it goes on on the next page */
  bool again;                   /* it was asked, and rather began in the next */
  bool cut;                     /* it ends here, though its line's end is past the fragmentainer's */
  bool leads;                   /* it is told that nothing is before it: a break it wants there is nobody's */
} RowItem;

typedef struct Placed {
  size_t item;
  GLAY_LayoutResult * result;
  GLAY_Unit top;
} Placed;

/* A row that has a part here, and where that is. */
typedef struct Row {
  uint32_t flow, row;
  GLAY_Unit top, bottom;
} Row;

/* A token that goes on in a flow parallel to the rows, or in the row the flow stopped in. */
typedef struct Open {
  size_t item;
  GLAY_BreakToken * token;
} Open;

typedef enum Stage { NEXT_FLOW, NEXT_ROW, ASK, STRETCH, OVERFLOWING, DONE } Stage;

struct GLAY_FlexBreak {
  FlexRecord * record;
  Stage stage;
  bool asked;
  GLAY_ConstraintSpace space;   /* alive until the item's answer comes back */
  GLAY_Unit room;               /* how much of the fragmentainer there is, from the content edge */
  GLAY_Unit above;              /* and how much of it is before that edge */
  bool fixed_line;              /* the one line is as high as the container, whose height is given */
  FlowAt * flows;               /* those that are not over, and where they are */
  size_t flow_count, flow;
  FlowAt * later;               /* those that go on in the next fragment */
  size_t later_count;
  size_t child;                 /* the token's next child */
  /* The flow that is being walked: */
  GLAY_Unit at;                 /* where its next row begins */
  bool begun;                   /* that has begun in an earlier fragment */
  bool resumed;                 /* the flow goes on before this row: what is between it and the one before was dealt with */
  bool any;                     /* a row of it is in this fragment */
  bool aligned;                 /* alignment leaves space before its first row, which is the current one */
  bool avoid;                   /* a break before the current row is avoided */
  /* The best break point of a flow beside others, which goes back to it itself. */
  bool has_best;
  uint32_t best_row;
  GLAY_BreakAppeal best;
  size_t best_placed, best_open, best_rows;
  GLAY_Unit best_end;
  /* The row that is being placed: */
  GLAY_Unit top, high;          /* where it begins, and its height in the picture */
  RowItem * here;
  size_t here_count, here_cap, here_at;
  GLAY_Unit bottom;             /* what a stretched item in it is to reach */
  GLAY_Unit part_end;           /* where the part of it that is here ends, if it goes on: with the fragmentainer, or its items in one with no end */
  bool goes_on;
  /* What only the layouts of items knew, as of a wrapping container in one, is asked of the point after them: */
  GLAY_BreakWish below;         /* of the last row placed */
  GLAY_BreakWish last;          /* of the last rows of the flows that are over */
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
  bool forced;
  GLAY_BreakWish wish;
  GLAY_BreakAppeal took;
  char * data;
  uint8_t * keeps;              /* GLAY_FlexInput::keeps, in another width */
};

/* ---- the record ---- */

static void record_ref(void * record) {
  gcu_atomic_size_fetch_add(&((FlexRecord *)record)->refs, 1);
}

static void record_unref(void * record) {
  FlexRecord * r = (FlexRecord *)record;
  if (gcu_atomic_size_fetch_sub(&r->refs, 1) == 1) {
    glay__flex_free(r->allocator, r->flex);
    r->allocator->free_fn(r->allocator->ctx, r->gaps);
    r->allocator->free_fn(r->allocator->ctx, r);
  }
}

void glay__flex_break_free(const GLAY_Allocator * a, GLAY_FlexBreak * b) {
  if (!b) {
    return;
  }
  for (size_t i = 0; i < b->here_count; i++) {
    glay_layout_result_unref(b->here[i].result);
  }
  for (size_t i = 0; i < b->placed_count; i++) {
    glay_layout_result_unref(b->placed[i].result);
  }
  for (size_t i = 0; i < b->open_count; i++) {
    glay_break_token_unref(b->open[i].token);
  }
  a->free_fn(a->ctx, b->here);
  a->free_fn(a->ctx, b->placed);
  a->free_fn(a->ctx, b->open);
  a->free_fn(a->ctx, b->rows);
  a->free_fn(a->ctx, b->flows);
  a->free_fn(a->ctx, b->later);
  a->free_fn(a->ctx, b->data);
  a->free_fn(a->ctx, b->keeps);
  if (b->record) {
    record_unref(b->record);
  }
  a->free_fn(a->ctx, b);
}

/* `list` with room for one more of `size` bytes; NULL when there is no memory, and the old one stays. */
static void * grown(const GLAY_Allocator * a, void * list, size_t count, size_t * cap, size_t size, GLAY_Error * error) {
  if (count == *cap) {
    const size_t n = *cap ? *cap * 2 : 8;
    list = n > SIZE_MAX / size ? NULL : a->realloc_fn(a->ctx, list, n * size);
    if (!list) {
      glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
      return NULL;
    }
    *cap = n;
  }
  return list;
}

/* ---- the picture ---- */

static size_t flows_of(const GLAY_Flex * f) {
  return f->column ? f->line_count : f->line_count != 0;
}

static size_t rows_of(const GLAY_Flex * f, size_t flow) {
  return f->column ? f->lines[flow].count : f->line_count;
}

/* The items of a row, from `*first`. */
static size_t row_items(const GLAY_Flex * f, size_t flow, size_t row, size_t * first) {
  const FlexLine * ln = &f->lines[f->column ? flow : f->wrap_reverse ? f->line_count - 1 - row : row];
  if (!f->column) {
    *first = ln->first;
    return ln->count;
  }
  *first = f->reverse ? ln->first + ln->count - 1 - row : ln->first + row;
  return 1;
}

static GLAY_Unit high_of(const GLAY_Flex * f, const GLAY_LayoutResult * result) {
  return glay_fragment_size_in(glay_layout_result_fragment(result), &f->flow).block_size;
}

static void item_at(const GLAY_Flex * f, size_t item, GLAY_Unit * start, GLAY_Unit * end, GLAY_FlexPlaced * p) {
  glay__flex_item(f, item, p);
  *start = p->block_offset;
  *end = glay_unit_add(p->block_offset, high_of(f, p->result), NULL);
}

/* Where a row lies: a line, or the margin box of a column's item. */
static void row_at(const GLAY_Flex * f, size_t flow, size_t row, GLAY_Unit * start, GLAY_Unit * end) {
  size_t first;
  row_items(f, flow, row, &first);
  if (f->column) {
    GLAY_FlexPlaced p;
    item_at(f, first, start, end, &p);
    *start = glay_unit_sub(*start, p.margin[2], NULL);
    *end = glay_unit_add(*end, p.margin[3], NULL);
    return;
  }
  const FlexLine * ln = &f->lines[f->items[first].line];
  *start = ln->cpos;
  *end = glay_unit_add(ln->cpos, ln->cross, NULL);
}

/* How far down an item laid out whole to `result` reaches from its start, with what overflows it. */
static GLAY_Unit reach_of(const GLAY_Flex * f, const GLAY_LayoutResult * result, bool divides) {
  const GLAY_Fragment * fr = glay_layout_result_fragment(result);
  const GLAY_Unit high = high_of(f, result);
  if (!divides || glay_fragment_scroll(fr)) {
    return high;
  }
  const GLAY_LogicalRect o = glay_fragment_overflow(fr);
  return glay_unit_max_of(high, glay_unit_add(o.offset.block_offset, o.size.block_size, NULL));
}

/* ---- asking ---- */

/* Whether what is in flow in an item, or floats in it, is longer than the item in the picture: a percentage of the item's own size, or a
   line that its container's `max-height` cuts short. */
static bool overfull(const FlexItem * it) {
  const GLAY_Fragment * fr = glay_layout_result_fragment(it->result);
  const GMARK_CSS_Flow * flow = glay_fragment_flow(fr);
  const GLAY_Unit high = glay_fragment_size(fr).block_size;
  const GLAY_LogicalRect all = glay_fragment_overflow(fr);
  if (glay_unit_cmp(glay_unit_add(all.offset.block_offset, all.size.block_size, NULL), high) <= 0) {
    return false;
  }
  for (size_t i = glay_fragment_child_count(fr); i-- > 0;) {
    const GLAY_Fragment * k = glay_fragment_child(fr, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const GLAY_UsedEdges * used = glay__fragment_child_used(fr, i);
    if ((box && glay__box_out_of_flow(box) && !glay__box_floats(box)) || (used && used->insets)) {
      continue; /* (one that is moved leaves its place as it was) */
    }
    if (glay_unit_cmp(glay_unit_add(glay_fragment_child_offset(fr, i).block_offset, glay_fragment_size_in(k, flow).block_size, NULL), high) > 0) {
      return true;
    }
  }
  return false;
}

/* Whether an item is as high as what it holds and its row make it, so that a break in it makes it longer: not one whose height is given, or
   that is shorter than its content. */
static bool gives(const GLAY_FlexBreak * b, const FlexItem * it) {
  const GLAY_Flex * f = b->record->flex;
  if (it->table || it->ortho || it->collapsed) {
    return false;
  }
  return f->column ? !it->main_pref_def && it->blk_measured && glay_unit_cmp(glay_unit_add(it->target, it->pb_main, NULL), it->blk_content) >= 0
                   : it->stretch && !b->fixed_line && !overfull(it);
}

/* The margin below an item. */
static GLAY_Unit after_of(const GLAY_Flex * f, const FlexItem * it) {
  GLAY_FlexPlaced p;
  glay__flex_item(f, (size_t)(it - f->items), &p);
  return p.margin[3];
}

/* The space of an item, as the picture has it; one that gives is at least down to `bottom`. */
static void item_space(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, const RowItem * k, GLAY_Unit bottom) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const FlexItem * it = &f->items[k->item];
  const FlexLine * ln = &f->lines[it->line];
  const GLAY_Unit main = glay_unit_add(it->target, it->pb_main, &l->clamped);
  GLAY_FlexInput line = *in;
  GLAY_Size room = {GLAY_SIZE_DEFINITE, ln->cross};
  if (glay__flex_iblk(f, it)) {
    /* (A table that is as high as its rows is as high as what a break makes of them.) */
    const bool own = it->table && f->column && it->blk_measured && glay_unit_cmp(main, it->blk_content) == 0;
    glay__flex_item_space(f, step, in, it, it->cross, own ? NULL : &main,
        it->basis_definite || !f->column || glay__flex_container_definite(in) ? GLAY_FLEX_BLOCK_NONE : GLAY_FLEX_BLOCK_INDEFINITE, &b->space);
  }
  else {
    if (it->cross_line) {
      line.content_block = &room; /* (as the picture was made: CSS Flexbox 1, 9.4, step 11) */
    }
    glay__flex_item_space(f, step, &line, it, main, it->stretch ? &it->cross : NULL, GLAY_FLEX_BLOCK_NONE, &b->space);
  }
  if (gives(b, it)) {
    /* Percentages in it are of its size in the picture. */
    b->space.percent_block = b->space.flex_block == GLAY_FLEX_BLOCK_NONE ? b->space.fixed_block : (GLAY_Size){GLAY_SIZE_INDEFINITE, glay_unit_zero()};
    b->space.flex_block = GLAY_FLEX_BLOCK_LEAST;
    b->space.fixed_block.value = glay_unit_max_of(glay_unit_sub(glay_unit_sub(bottom, after_of(f, it), &l->clamped), k->top, &l->clamped), glay_unit_zero());
  }
}

/* Whether something in `box`, an item, asks for or against a break in a way that only a layout in a fragmentainer tells: it forces one, or it
   is in a container of several lines, whose first and last are not known before. */
static bool asks_inside(const BlockLocal * l, const GLAY_Box * box) {
  const GLAY_FlowProps * props = l->data->props;
  const GLAY_Box * k = box;
  if (glay__break_forces(props, &l->flow, l->brk.pages, box)) {
    return true;
  }
  while (k) {
    const GLAY_Box * child = glay_box_first_child(k);
    if (child && glay__box_flex_container(k) && !glay__flex_end_box(props, k, false, NULL)) {
      for (const GLAY_Box * it = child; it; it = glay_box_next_sibling(it)) {
        if (glay__break_wish_at(props, &l->flow, l->brk.pages, it, false).avoid || glay__break_wish_at(props, &l->flow, l->brk.pages, it, true).avoid) {
          return true;
        }
      }
    }
    if (child) {
      k = child;
      continue;
    }
    while (k != box && !glay_box_next_sibling(k)) {
      k = glay_box_parent(k);
    }
    k = k == box ? NULL : glay_box_next_sibling(k);
  }
  return false;
}

/* Whether a break before the row is possible here: something is before it. */
static bool may_stop(GLAY_ModeStep * step, BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  return b->any || b->aligned || glay__block_break_may_move(glay_step_space(step), l);
}

/* Whether there is space above the item in its row, where a break is possible too (CSS Fragmentation 3, 4.1, class C): what alignment leaves,
   and the item's own margin, which that text counts to the item, but both pinned browsers to the space. */
static bool spaced(const BlockLocal * l, const RowItem * k) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const FlexItem * it = &f->items[k->item];
  return !f->column && (b->begun || glay_unit_cmp(it->within, glay_unit_zero()) > 0 || glay_unit_cmp(it->m[2], glay_unit_zero()) > 0);
}

/* Whether item `k` stays with the container, whose given block size ends in this fragmentainer, and so overflows, as what begins a block
   does. It is the very first item alone: one beside it that has no room moves the container (Chromium; the text has the container move
   where "none of its flex items fit", and says nothing of some). */
static GLAY_Size held(const GLAY_ConstraintSpace * space, BlockLocal * l, const RowItem * k) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Size none = {GLAY_SIZE_INDEFINITE, glay_unit_zero()};
  GLAY_Size h;
  if (b->stage != ASK || b->flow || b->flows[b->flow].row || b->begun || b->any || k->from) {
    return none;
  }
  for (const RowItem * i = b->here; i != k; i++) {
    if (!glay__flex_is_out(b->record->flex, &b->record->flex->items[i->item])) {
      return none;
    }
  }
  h = glay__block_break_held(space, l);
  return h.kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(h.value, glay_unit_zero()) >= 0 ? h : none;
}

static void ask(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, const RowItem * k, GLAY_Unit bottom) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakPoint * at = glay_step_space(step)->stop_at;
  item_space(step, l, in, k, bottom);
  b->space.fragmentainer = l->brk.within;
  b->space.fragmentainer.block_offset = glay_unit_add(b->above, k->top, &l->clamped);
  b->space.fragmentainer.spanners = false;
  b->space.fragmentainer.contained = l->brk.within.contained && !b->any && !b->begun && !b->flows[b->flow].row;
  b->space.fragmentainer_start = !k->from && glay_unit_cmp(b->space.fragmentainer.block_offset, glay_unit_zero()) > 0 &&
          !k->again && !k->leads && (may_stop(step, l) || spaced(l, k)) ? GLAY_FRAGMENTAINER_NOT_START : GLAY_FRAGMENTAINER_AFTER_EDGES;
  b->space.fragmentainer_held = held(glay_step_space(step), l, k);
  if (at && b->stage == ASK && glay_break_point_place(at) == GLAY_BREAK_INSIDE_CHILD && b->flows[b->flow].row == glay_break_point_index(at)) {
    b->space.stop_at = glay_break_point_inner(at);
  }
  b->asked = true;
  if (k->from) {
    glay_step_resume(step, b->record->flex->items[k->item].box, &b->space, k->from);
  }
  else {
    glay_step_layout(step, b->record->flex->items[k->item].box, &b->space);
  }
}

static const GLAY_BreakToken * token_of(const GLAY_LayoutResult * result) {
  return result ? glay_fragment_break_token(glay_layout_result_fragment(result)) : NULL;
}

/* An item goes on: its content does, or its own size. */
static bool goes_on(const RowItem * k) {
  const GLAY_BreakToken * t = token_of(k->result);
  return k->sliced || (t && !glay_break_token_ended(t));
}

/* ---- placing ---- */

static GLAY_Result put(BlockLocal * l, size_t item, GLAY_LayoutResult * result, GLAY_Unit top, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  Placed * list = (Placed *)grown(l->allocator, b->placed, b->placed_count, &b->placed_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->placed = list;
  list[b->placed_count++] = (Placed){item, glay_layout_result_ref(result), top};
  return GLAY_OK;
}

static GLAY_Result keep_open(BlockLocal * l, size_t item, const GLAY_BreakToken * token, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  Open * list = (Open *)grown(l->allocator, b->open, b->open_count, &b->open_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->open = list;
  list[b->open_count++] = (Open){item, glay_break_token_ref((GLAY_BreakToken *)glay__mutable(token))};
  return GLAY_OK;
}

/* The current row has a part here, down to `bottom`. */
static GLAY_Result put_row(BlockLocal * l, GLAY_Unit bottom, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  Row * list = (Row *)grown(l->allocator, b->rows, b->row_count, &b->row_cap, sizeof *list, error);
  if (!list) {
    return GLAY_ERR_OOM;
  }
  b->rows = list;
  list[b->row_count++] = (Row){b->flows[b->flow].flow, b->flows[b->flow].row, glay_unit_max_of(b->top, glay_unit_zero()), bottom};
  return GLAY_OK;
}

/* The token of an item that begins in a later fragment, or of one that is sliced, of which `consumed` is here. */
static GLAY_Result mark(BlockLocal * l, size_t item, bool before, GLAY_Unit consumed, GLAY_Error * error) {
  GLAY_BreakTokenInit init;
  GLAY_BreakToken * t = NULL;
  GLAY_Result r;
  memset(&init, 0, sizeof init);
  init.box = l->flex_break->record->flex->items[item].box;
  init.before = before;
  init.consumed_block_size = before ? glay_unit_zero() : glay_unit_max_of(consumed, glay_unit_zero());
  if ((r = glay_break_token_create(l->allocator, &init, &t, error)) == GLAY_OK) {
    r = keep_open(l, item, t, error);
    glay_break_token_unref(t);
  }
  return r;
}

static void here_clear(GLAY_FlexBreak * b) {
  for (size_t i = 0; i < b->here_count; i++) {
    glay_layout_result_unref(b->here[i].result);
  }
  b->here_count = b->here_at = 0;
}

/* Leave out what the flow has from the given place in the lists on. */
static void take_back(GLAY_FlexBreak * b, size_t placed, size_t open, size_t rows) {
  b->row_count = rows;
  while (b->placed_count > placed) {
    glay_layout_result_unref(b->placed[--b->placed_count].result);
  }
  while (b->open_count > open) {
    glay_break_token_unref(b->open[--b->open_count].token);
  }
}

static bool several(const GLAY_FlexBreak * b) {
  return b->record->flex->column && b->record->flex->line_count > 1;
}

/* Where the flow is as it stops before a row: the rest of the fragmentainer is left blank. One with no end has none to leave, and what was
   placed is all there is. */
static GLAY_Unit stops_before(const BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  if (!l->brk.within.endless) {
    return b->room;
  }
  return b->row_count && b->rows[b->row_count - 1].flow == b->flows[b->flow].flow ? b->rows[b->row_count - 1].bottom : b->at;
}

/* The flow stops: at its row `row`, which goes on as `at` says. */
static void stop(GLAY_ModeStep * step, BlockLocal * l, FlowAt at, GLAY_BreakAppeal appeal, bool forced, GLAY_BreakPoint * inner) {
  GLAY_FlexBreak * b = l->flex_break;
  if (!several(b)) {
    glay__block_break_took(glay_step_space(step), l, appeal, forced, inner);
  }
  else {
    if (!forced && b->has_best && b->best > appeal) {
      /* Flows side by side break apart from each other, so each goes back to its own best point. */
      take_back(b, b->best_placed, b->best_open, b->best_rows);
      at = (FlowAt){at.flow, b->best_row, 0, 0, 0};
      b->at = b->best_end;
      appeal = b->best;
    }
    b->took = appeal < b->took ? appeal : b->took;
  }
  b->forced = b->forced || forced;
  b->later[b->later_count++] = at;
  b->end = glay_unit_max_of(b->end, b->at);
  b->flow++;
  b->stage = NEXT_FLOW;
}

/* How good a break before the current row is. Between two lines one that is avoided is taken all the same where no better one was passed
   in the container: neither pinned browser moves the container for it, as they move a column. */
static GLAY_BreakAppeal appeal_before(const BlockLocal * l) {
  const GLAY_FlexBreak * b = l->flex_break;
  if (!b->avoid || (!b->record->flex->column && !(l->brk.passed && l->brk.best_appeal > GLAY_BREAK_APPEAL_AVOIDED))) {
    return GLAY_BREAK_APPEAL_PERFECT;
  }
  return GLAY_BREAK_APPEAL_AVOIDED;
}

/* Whether a point in the item of the current row may be gone back to. Lines side by side go back to their own points alone. Neither pinned
   browser goes back into a line where the break after it is avoided. */
static bool points_in(const GLAY_FlexBreak * b) {
  const FlowAt * at = &b->flows[b->flow];
  return !several(b) && (b->record->flex->column || at->row + 1 == rows_of(b->record->flex, at->flow));
}

/* A break point was passed: before the current row. */
static void passed(BlockLocal * l, uint32_t row) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakAppeal appeal = b->avoid ? GLAY_BREAK_APPEAL_AVOIDED : GLAY_BREAK_APPEAL_PERFECT;
  if (!b->any || b->begun) {
    return;
  }
  if (!several(b)) {
    glay__block_break_passed(l, row, appeal, NULL);
  }
  else if (!b->has_best || appeal >= b->best) {
    b->has_best = true;
    b->best = appeal;
    b->best_row = row;
    b->best_placed = b->placed_count;
    b->best_open = b->open_count;
    b->best_rows = b->row_count;
    b->best_end = b->at;
  }
}

static void wish_add(GLAY_BreakWish * all, const GLAY_BreakWish * w) {
  all->force |= w->force;
  all->avoid |= w->avoid;
  all->side = w->side ? w->side : all->side;
}

/* What the break values that meet above row `row` ask for: by where the items lie, also in a reversed container (both pinned browsers). */
static GLAY_BreakWish wish_above(BlockLocal * l, size_t flow, size_t row, bool upper, bool lower) {
  const GLAY_Flex * f = l->flex_break->record->flex;
  GLAY_BreakWish all = {0, 0, 0};
  for (int side = 0; side < 2; side++) {
    size_t first, n;
    if (!(side ? lower : upper)) {
      continue;
    }
    n = row_items(f, flow, side ? row : row - 1, &first);
    for (size_t i = first; i < first + n; i++) {
      GLAY_BreakWish w;
      if (glay__flex_is_out(f, &f->items[i])) {
        continue;
      }
      w = glay__break_wish_at(l->data->props, &l->flow, l->brk.pages, f->items[i].box, side == 0);
      wish_add(&all, &w);
    }
  }
  return all;
}

/* Begin the walk of the next flow. */
static void flow_begin(GLAY_FlexBreak * b) {
  const FlowAt * at = &b->flows[b->flow];
  const GLAY_Flex * f = b->record->flex;
  b->begun = at->begun != 0;
  b->resumed = at->row || at->begun || at->at;
  b->any = b->avoid = b->has_best = false;
  memset(&b->below, 0, sizeof b->below);
  b->aligned = !at->row && !at->begun && at->at > 0;
  if (at->begun) {
    GLAY_Unit start, end, high;
    row_at(f, at->flow, at->row, &start, &end);
    high = glay_unit_sub(end, start, NULL);
    /* "progress is recorded as a percentage" (CSS Fragmentation 3, 5.1) */
    b->at = glay_unit_neg(glay_unit_to_raw(high) == at->of || at->at >= at->of ? glay_unit_add(high, glay_unit_from_raw(at->at - at->of, NULL), NULL)
                                                                              : glay_unit_mul_div(high, at->at, at->of, GLAY_ROUND_UP, NULL));
  }
  else {
    b->at = glay_unit_from_raw(at->at, NULL);
  }
}

/* "discard: Margins adjoining a fragmentation break are always truncated" (CSS Fragmentation 4, 5.2). `auto`, which cuts a block's,
   cuts none here: "we will not truncate margins at any break when aligning globally" (csswg-drafts 6812, resolved). */
static bool discards(const BlockLocal * l, size_t item) {
  const GLAY_Box * box = l->flex_break->record->flex->items[item].box;
  const GMARK_CSS_Value * v = glay_box_anonymous(box) && !glay__table_wrapper(box) ? NULL
      : gmark_css_computed_root(glay__block_style_of(box), l->data->props->margin_break);
  return v && glay__is_keyword(v, "discard");
}

/* Row `row` of the flow is about to be placed: stop before it, or list its items. */
static GLAY_Result row_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  FlowAt * at = &b->flows[b->flow];
  GLAY_Unit start, end;
  size_t first, n;
  bool as_is = !b->begun, ask_points = false;
  row_at(f, at->flow, at->row, &start, &end);
  b->high = glay_unit_sub(end, start, &l->clamped);
  b->top = b->at;
  if (!b->begun && !(b->resumed && !b->any)) {
    /* The break before a first row is the container's; one it wraps to is known only here. */
    GLAY_BreakWish w = wish_above(l, at->flow, at->row, at->row != 0, true);
    wish_add(&w, &b->below);
    b->avoid = at->row && (w.avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind));
    if (glay__break_wish_here(&space->fragmentainer, &w)) {
      if (at->row) {
        b->at = stops_before(l);
        b->wish = w;
        stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0}, GLAY_BREAK_APPEAL_PERFECT, true, NULL);
        return GLAY_OK;
      }
      if (!l->brk.within.contained && glay__block_break_may_move(space, l)) {
        l->brk.start_wish = w;
        l->brk.push = l->brk.exact = true;
        return GLAY_OK;
      }
    }
  }
  if (space->stop_at && !b->begun && glay_break_point_place(space->stop_at) == GLAY_BREAK_BEFORE_ROW && glay_break_point_index(space->stop_at) == at->row && b->any) {
    stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0}, GLAY_BREAK_APPEAL_PERFECT, false, NULL);
    return GLAY_OK;
  }
  if (!b->begun && glay_unit_cmp(b->top, b->room) >= 0 && (glay_unit_cmp(b->high, glay_unit_zero()) > 0 || glay_unit_cmp(b->top, b->room) > 0) &&
      glay_unit_cmp(glay_unit_add(b->above, b->top, &l->clamped), glay_unit_zero()) > 0) {
    /* It begins past the end of the fragmentainer. What is before it is a gap, which goes, but for the space alignment leaves before
       the first. */
    const bool lead = !at->row;
    glay__block_break_short(l, glay_unit_sub(glay_unit_add(b->top, b->high, &l->clamped), b->room, &l->clamped));
    b->leads = b->leads || lead;
    b->at = b->room;
    stop(step, l, (FlowAt){at->flow, at->row, 0, lead ? glay_unit_to_raw(glay_unit_sub(b->top, b->room, &l->clamped)) : 0, 0},
        appeal_before(l), false, NULL);
    return GLAY_OK;
  }
  here_clear(b);
  n = row_items(f, at->flow, at->row, &first);
  for (size_t i = first; i < first + n; i++) {
    const size_t children = l->brk.from ? glay_break_token_child_count(l->brk.from) : 0;
    const GLAY_BreakToken * t = b->begun && b->child < children ? glay_break_token_child(l->brk.from, b->child) : NULL;
    GLAY_FlexPlaced p;
    GLAY_Unit from, to;
    GLAY_Unit cut = glay_unit_zero();
    RowItem k, * list;
    memset(&k, 0, sizeof k);
    k.item = i;
    if (b->begun) {
      if (t && glay_break_token_box(t) == f->items[i].box) {
        b->child++;
        k.from = glay_break_token_before(t) ? NULL : t;
      }
      else {
        k.over = true;
      }
    }
    item_at(f, i, &from, &to, &p);
    if (!(b->begun && f->column) && !k.from && !k.over && discards(l, i) && !b->any && (b->resumed || glay_unit_cmp(b->above, glay_unit_zero()) <= 0) && glay_unit_cmp(p.margin[2], glay_unit_zero()) > 0 &&
        glay_unit_cmp(glay_unit_sub(glay_unit_add(b->top, glay_unit_sub(from, start, &l->clamped), &l->clamped), p.margin[2], &l->clamped), glay_unit_zero()) <= 0) {
      /* The margin adjoins the break. A line is as high as it was; a column goes up. */
      if (f->column) {
        b->top = glay_unit_sub(start, from, &l->clamped);
      }
      else {
        cut = p.margin[2];
      }
    }
    k.natural = glay_unit_add(b->top, glay_unit_sub(from, start, &l->clamped), &l->clamped);
    /* (After an item that repeated its edges a row may begin above the fragment; one that begins it has a margin before it there.) */
    k.top = b->begun || (!b->any && glay_unit_cmp(b->top, glay_unit_zero()) < 0) ? glay_unit_max_of(k.natural, glay_unit_zero()) : k.natural;
    k.top = glay_unit_max_of(glay_unit_sub(k.top, cut, &l->clamped), glay_unit_min_of(k.top, glay_unit_zero()));
    if (k.from) {
      k.top = glay_unit_zero();
    }
    {
      const char * feature, * at_step;
      const bool divides = glay__block_break_divides(l, f->items[i].box, &feature, &at_step);
      const GLAY_Unit reach = glay_unit_add(k.top, reach_of(f, p.result, divides), &l->clamped);
      /* Where a break after it may turn out to be avoided, the points in the item are wanted, which only it knows. */
      ask_points = divides && n == 1 && points_in(b) && !glay__flex_is_out(f, &f->items[i]) &&
          (at->row + 1 == rows_of(f, at->flow) ||
              (wish_above(l, at->flow, at->row + 1, true, true).avoid & GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind)));
      as_is = as_is && (glay_unit_cmp(reach, b->room) <= 0 || glay__flex_is_out(f, &f->items[i])) &&
          !(b->record->forces && asks_inside(l, f->items[i].box));
      l->brk.needed = glay_unit_max_of(l->brk.needed, glay_unit_add(reach, glay__block_content_block_start(l), &l->clamped));
      if (!divides) {
        l->brk.tallest = glay_unit_max_of(l->brk.tallest, high_of(f, p.result));
      }
    }
    list = (RowItem *)grown(l->allocator, b->here, b->here_count, &b->here_cap, sizeof *list, error);
    if (!list) {
      return GLAY_ERR_OOM;
    }
    b->here = list;
    list[b->here_count++] = k;
  }
  as_is = as_is && glay_unit_cmp(glay_unit_add(b->top, b->high, &l->clamped), b->room) <= 0;
  l->brk.exact = l->brk.exact || !as_is;
  if (as_is && !ask_points && !(space->stop_at && glay_break_point_place(space->stop_at) == GLAY_BREAK_INSIDE_CHILD && glay_break_point_index(space->stop_at) == at->row)) {
    /* All of it has room. */
    passed(l, at->row);
    GLAY_Result r;
    for (size_t i = 0; i < b->here_count; i++) {
      r = put(l, b->here[i].item, f->items[b->here[i].item].result, b->here[i].top, error);
      if (r != GLAY_OK) {
        return r;
      }
    }
    b->at = glay_unit_add(b->top, b->high, &l->clamped);
    memset(&b->below, 0, sizeof b->below);
    if ((r = put_row(l, b->at, error)) != GLAY_OK) {
      return r;
    }
    b->goes_on = false;
    here_clear(b);
    b->stage = DONE; /* (of the row) */
    return GLAY_OK;
  }
  b->bottom = glay_unit_add(b->top, b->high, &l->clamped);
  b->stage = ASK;
  return GLAY_OK;
}

/* An item that begins here has no room for anything of it. True: it begins in the next fragment, and the row stays. */
static bool no_room(GLAY_ModeStep * step, BlockLocal * l, RowItem * k) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const FlowAt * at = &b->flows[b->flow];
  GLAY_Unit lead = glay_unit_zero();
  glay_layout_result_unref(k->result);
  k->result = NULL;
  if (spaced(l, k) || (!f->column && !may_stop(step, l))) { /* (a line that nothing is before gains nothing by going) */
    k->waits = true;
    return true;
  }
  /* The row goes. A column item's margin stays before the break as far as it has room there (csswg-drafts 6812: "we will not truncate
     margins at any break when aligning globally"). */
  if (f->column) {
    GLAY_FlexPlaced p;
    GLAY_Unit from, to;
    item_at(f, k->item, &from, &to, &p);
    lead = glay_unit_max_of(glay_unit_sub(b->top, b->room, &l->clamped), glay_unit_neg(glay_unit_max_of(p.margin[2], glay_unit_zero())));
    lead = glay_unit_min_of(lead, glay_unit_zero());
  }
  b->blocked = b->blocked || !b->any;
  b->first_blocked = b->first_blocked || (f->column && !b->any && !at->row && !b->aligned);
  b->leads = b->leads || b->aligned;
  here_clear(b);
  b->at = b->room;
  stop(step, l, (FlowAt){at->flow, at->row, 0, glay_unit_to_raw(lead), 0},
      !may_stop(step, l) ? GLAY_BREAK_APPEAL_LAST_RESORT : appeal_before(l), false, NULL);
  return false;
}

/* Item `k` begins with a break that its own layout found to be forced. True: the row goes for it, or the container. False: nothing is
   before the row, so there is no point to break at. */
static bool goes_for(GLAY_ModeStep * step, BlockLocal * l, const GLAY_BreakWish * wish) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  const FlowAt * at = &b->flows[b->flow];
  if (b->begun || (!b->any && (l->brk.within.contained || !glay__block_break_may_move(space, l)))) {
    return false;
  }
  l->brk.exact = true;
  if (!b->any) {
    l->brk.start_wish = *wish;
    l->brk.push = true;
    return true;
  }
  here_clear(b);
  b->at = b->room;
  b->wish = *wish;
  stop(step, l, (FlowAt){at->flow, at->row, 0, 0, 0}, GLAY_BREAK_APPEAL_PERFECT, true, NULL);
  return true;
}

/* Ask the row's items one after another: `*asked` when one was. */
static GLAY_Result row_ask(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  for (; b->here_at < b->here_count; b->here_at++) {
    RowItem * k = &b->here[b->here_at];
    const FlexItem * it = &f->items[k->item];
    const char * feature, * at_step;
    const bool divides = glay__block_break_divides(l, it->box, &feature, &at_step);
    if (b->asked) {
      const GLAY_LayoutResult * res = glay_step_child_layout(step);
      const GLAY_BreakToken * t = token_of(res);
      const GLAY_LayoutOutputs * o;
      b->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A flex item answered with no layout", NULL);
      }
      in->absorb(in->user, glay_layout_result_deps(res));
      o = glay_layout_result_outputs(res);
      l->brk.tallest = glay_unit_max_of(l->brk.tallest, o->tallest_unbreakable);
      if (o->has_shortage) {
        glay__block_break_short(l, o->shortage);
      }
      if (t && glay_break_token_before(t) && o->break_before.force) {
        const GLAY_BreakWish wish = o->break_before;
        if (goes_for(step, l, &wish)) {
          return GLAY_OK;
        }
        k->leads = true;
        ask(step, l, in, k, b->bottom);
        *asked = true;
        return GLAY_OK;
      }
      if (k->again) {
        /* Text that `orphans` or `widows` alone keeps together breaks rather than leave its line (both pinned browsers). */
        const GLAY_Unit left = glay_unit_sub(b->room, k->top, &l->clamped);
        if (!t || !glay_fragment_child_count(glay_layout_result_fragment(res)) || glay_unit_cmp(reach_of(f, res, true), left) > 0) {
          k->waits = true;
          continue;
        }
      }
      else if (t && glay_break_token_before(t) && spaced(l, k)) {
        k->again = true;
        ask(step, l, in, k, b->bottom);
        *asked = true;
        return GLAY_OK;
      }
      if (t && glay_break_token_before(t)) {
        if (!no_room(step, l, k)) {
          return GLAY_OK;
        }
        continue;
      }
      k->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
      continue;
    }
    if (k->over) {
      continue;
    }
    if (glay__flex_is_out(f, it)) {
      k->top = k->natural;
      k->result = glay_layout_result_ref(it->result); /* collapsed: it is where its line begins */
      continue;
    }
    if (!divides) {
      /* It is placed as it is, where it has room or nothing is before it. On a page the rest of it is on the next ones. */
      const GLAY_Unit high = high_of(f, it->result);
      const GLAY_Unit top = k->from ? k->natural : k->top;
      const GLAY_Unit bottom = glay_unit_add(top, high, &l->clamped);
      if (!k->from && glay_unit_cmp(top, b->room) >= 0 && glay_unit_cmp(high, glay_unit_zero()) > 0 && !f->column) {
        k->waits = true;
        continue;
      }
      const bool stays = glay_unit_cmp(top, b->room) <= 0 && held(glay_step_space(step), l, k).kind == GLAY_SIZE_DEFINITE;
      if (!stays && glay_unit_cmp(bottom, b->room) > 0 && !k->from && glay_unit_cmp(glay_unit_add(b->above, top, &l->clamped), glay_unit_zero()) > 0) {
        GLAY_Result r;
        glay__block_break_short(l, glay_unit_sub(bottom, b->room, &l->clamped));
        if (feature && (r = glay__block_refusal_add(l->allocator, l, it->box, feature, at_step, error)) != GLAY_OK) {
          return r;
        }
        if (!no_room(step, l, k)) {
          return GLAY_OK;
        }
        continue;
      }
      k->top = top;
      k->result = glay_layout_result_ref(it->result);
      k->sliced = l->brk.pages && glay_unit_cmp(bottom, b->room) > 0;
      if (feature && glay_unit_cmp(bottom, b->room) > 0) {
        GLAY_Result r = glay__block_refusal_add(l->allocator, l, it->box, feature, at_step, error);
        if (r != GLAY_OK) {
          return r;
        }
      }
      continue;
    }
    if (!k->from && glay_unit_cmp(k->top, b->room) >= 0 && glay_unit_cmp(glay_unit_add(b->above, k->top, &l->clamped), glay_unit_zero()) > 0 &&
        glay_unit_cmp(glay_unit_add(k->top, reach_of(f, it->result, true), &l->clamped), b->room) > 0) {
      /* It begins past the end, for its margin or by alignment, or at the end with something in it. */
      if (f->column) {
        if (!no_room(step, l, k)) {
          return GLAY_OK;
        }
      }
      k->waits = true;
      continue;
    }
    ask(step, l, in, k, b->bottom);
    *asked = true;
    return GLAY_OK;
  }
  /* How long the row is, and whether it ends here. */
  {
    GLAY_Unit most = glay_unit_zero(), over = b->bottom;
    b->part_end = l->brk.within.endless ? b->top : b->room;
    bool overflows = false, rest = false;
    b->goes_on = false;
    for (size_t i = 0; i < b->here_count; i++) {
      const RowItem * k = &b->here[i];
      GLAY_FlexPlaced p;
      GLAY_Unit from, to, bottom, past;
      b->goes_on = b->goes_on || k->waits || goes_on(k);
      rest = rest || k->waits || (goes_on(k) && !(gives(b, &f->items[k->item]) && !k->sliced && glay_break_token_finished(token_of(k->result)) &&
          !glay_break_token_child_count(token_of(k->result)))); /* (what overflows a part of it may go on too) */
      if (!k->result || glay__flex_is_out(f, &f->items[k->item])) {
        continue;
      }
      item_at(f, k->item, &from, &to, &p);
      bottom = glay_unit_add(k->top, high_of(f, k->result), &l->clamped);
      if (l->brk.within.endless) {
        b->part_end = glay_unit_max_of(b->part_end, bottom);
      }
      if (!goes_on(k) && glay_unit_cmp(bottom, b->room) > 0) {
        overflows = true;
        over = glay_unit_max_of(over, bottom);
      }
      /* It makes the row longer by as much as it is longer than in the picture, less the room it had under it there. */
      if (f->column && glay_unit_cmp(glay__break_repeated(k->from), glay_unit_zero()) > 0) {
        /* What follows it in a column begins as if it repeated no edges, and may overlap them, or begin above this fragment (both pinned
           browsers). The container holds all of it. */
        b->end = glay_unit_max_of(b->end, goes_on(k) ? bottom : glay_unit_add(bottom, p.margin[3], &l->clamped));
        bottom = glay_unit_sub(bottom, glay__break_repeated(k->from), &l->clamped);
      }
      past = glay_unit_sub(bottom, glay_unit_add(k->natural, glay_unit_sub(to, from, &l->clamped), &l->clamped), &l->clamped);
      past = glay_unit_min_of(past, glay_unit_sub(glay_unit_add(bottom, p.margin[3], &l->clamped), b->bottom, &l->clamped));
      most = glay_unit_max_of(most, past);
    }
    b->bottom = glay_unit_add(b->bottom, most, &l->clamped);
    if (overflows && b->goes_on && !rest && !f->column) {
      /* The line ends where its longest item does, past the fragmentainer. An item that would go on only to be as long as that ends here. */
      b->goes_on = false;
      for (size_t i = 0; i < b->here_count; i++) {
        b->here[i].cut = goes_on(&b->here[i]);
      }
    }
    if (f->column && !b->goes_on && !overflows && glay_unit_cmp(b->bottom, b->room) > 0 && discards(l, b->here[0].item)) {
      b->bottom = b->room; /* only its margin is past the end, and what is after it is after the break */
    }
    if (!b->goes_on && !overflows && glay_unit_cmp(b->bottom, b->room) > 0) {
      b->goes_on = true; /* what is left of it is blank */
    }
    if (overflows) {
      b->end = glay_unit_max_of(b->end, over);
    }
  }
  b->here_at = 0;
  b->stage = STRETCH;
  return GLAY_OK;
}

/* Ask the stretched items that end above their row's end once more: "the used value of the cross size property ... is the length
   necessary to make the cross size of the item's margin box as close to the same size as the line as possible" (CSS Flexbox 1, 8.3). One in
   a row that goes on goes on with it. */
static GLAY_Result row_stretch(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  /* (Where the fragmentainer has an end, by the least there is past it, so that the item goes on as the row does.) */
  const GLAY_Unit past = l->brk.within.endless ? b->part_end : glay_unit_add(b->part_end, glay_unit_from_raw(1, NULL), &l->clamped);
  if (f->column) {
    return GLAY_OK;
  }
  for (; b->here_at < b->here_count; b->here_at++) {
    RowItem * k = &b->here[b->here_at];
    const FlexItem * it = &f->items[k->item];
    const char * feature, * at_step;
    GLAY_Unit bottom;
    if (b->asked) {
      const GLAY_LayoutResult * res = glay_step_child_layout(step);
      b->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A flex item answered with no layout", NULL);
      }
      in->absorb(in->user, glay_layout_result_deps(res));
      glay_layout_result_unref(k->result);
      k->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
      continue;
    }
    if (!k->result || !it->stretch || (goes_on(k) && !k->cut) || !gives(b, it) || !glay__block_break_divides(l, it->box, &feature, &at_step)) {
      continue;
    }
    /* (A row that ends below the fragmentainer, where something in it overflows that, has no other fragment for the rest of this one.) */
    bottom = b->goes_on ? past : glay_unit_min_of(glay_unit_sub(b->bottom, it->m[3], &l->clamped), b->room);
    if (!k->cut && glay_unit_cmp(glay_unit_add(k->top, high_of(f, k->result), &l->clamped), bottom) >= 0) {
      continue;
    }
    ask(step, l, in, k, bottom);
    *asked = true;
    return GLAY_OK;
  }
  return GLAY_OK;
}

/* The row is known: place what of it is here. */
static GLAY_Result row_end(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const FlowAt * at = &b->flows[b->flow];
  GLAY_BreakAppeal appeal = GLAY_BREAK_APPEAL_PERFECT;
  GLAY_BreakPoint * inner = NULL;
  const GLAY_BreakToken * forced = NULL;
  GLAY_Result r;
  passed(l, at->row);
  memset(&b->below, 0, sizeof b->below);
  if ((r = put_row(l, b->goes_on ? b->part_end : b->bottom, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < b->here_count; i++) {
    RowItem * k = &b->here[i];
    const GLAY_BreakToken * t = token_of(k->result);
    if (k->result && (r = put(l, k->item, k->result, k->top, error)) != GLAY_OK) {
      return r;
    }
    if (k->waits || k->sliced) {
      if ((r = mark(l, k->item, k->waits, glay_unit_sub(b->room, k->top, &l->clamped), error)) != GLAY_OK) {
        return r;
      }
      continue;
    }
    if (k->result && k->result != f->items[k->item].result) {
      const GLAY_LayoutOutputs * o = glay_layout_result_outputs(k->result);
      wish_add(&b->below, &o->break_after);
      if (t) {
        appeal = !k->again && o->break_appeal < appeal ? o->break_appeal : appeal; /* (no better break was to be had for it) */
        forced = !forced && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED ? t : forced;
      }
      /* A point in one of several items side by side would have to name one in each. */
      inner = b->here_count == 1 && !several(b) ? o->best_break : NULL;
    }
    if (t && (r = keep_open(l, k->item, t, error)) != GLAY_OK) {
      return r;
    }
  }
  if (b->goes_on) {
    const GLAY_Unit done = glay_unit_sub(b->part_end, b->top, &l->clamped);
    if (forced) {
      b->wish = glay_break_token_wish(forced);
    }
    b->at = b->part_end;
    stop(step, l, (FlowAt){at->flow, at->row, 1, glay_unit_to_raw(done), glay_unit_to_raw(b->high)}, appeal, forced != NULL, inner);
  }
  else {
    if (inner && points_in(b)) {
      glay__block_break_passed(l, at->row, glay_break_point_appeal(inner), inner);
    }
    b->at = b->bottom;
    b->stage = DONE;
  }
  here_clear(b);
  return GLAY_OK;
}

/* On to the next row, as far below the last one as in the picture. */
static void row_next(BlockLocal * l) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  FlowAt * at = &b->flows[b->flow];
  b->any = true;
  b->begun = b->aligned = false;
  if (at->row + 1 < rows_of(f, at->flow)) {
    GLAY_Unit from, to, start, end;
    row_at(f, at->flow, at->row, &from, &to);
    row_at(f, at->flow, at->row + 1, &start, &end);
    b->end = glay_unit_max_of(b->end, b->at);
    b->at = glay_unit_add(b->at, glay_unit_sub(start, to, &l->clamped), &l->clamped);
    at->row++;
    b->stage = NEXT_ROW;
    return;
  }
  b->end = glay_unit_max_of(b->end, b->at);
  wish_add(&b->last, &b->below);
  b->flow++;
  b->stage = NEXT_FLOW;
}

/* ---- the container ---- */

/* What goes on of items that have ended, which overflows them: flows parallel to the rows, first in the token. */
static GLAY_Result overflowing(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_BreakToken * from = l->brk.from;
  size_t size = 0;
  const char * data = from ? (const char *)glay_break_token_data(from, &size) : NULL;
  FlexBreakData head;
  if (!data || size < sizeof head) {
    b->stage = NEXT_FLOW;
    return GLAY_OK;
  }
  memcpy(&head, data, sizeof head);
  for (;;) {
    const GLAY_BreakToken * t = b->child < glay_break_token_child_count(from) ? glay_break_token_child(from, b->child) : NULL;
    uint32_t item;
    RowItem k;
    if (!t || !glay_break_token_ended(t)) {
      break;
    }
    memcpy(&item, data + sizeof head + head.flows * sizeof(FlowAt) + b->child * sizeof item, sizeof item);
    memset(&k, 0, sizeof k);
    k.item = item;
    k.from = t;
    if (!b->asked) {
      ask(step, l, in, &k, glay_unit_zero());
      *asked = true;
      return GLAY_OK;
    }
    {
      GLAY_LayoutResult * res = (GLAY_LayoutResult *)glay__mutable(glay_step_child_layout(step));
      const GLAY_BreakToken * on = token_of(res);
      GLAY_Result r;
      b->asked = false;
      if (!res) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A flex item answered with no layout", NULL);
      }
      in->absorb(in->user, glay_layout_result_deps(res));
      if ((r = put(l, item, res, glay_unit_zero(), error)) != GLAY_OK || (on && (r = keep_open(l, item, on, error)) != GLAY_OK)) {
        return r;
      }
    }
    b->child++;
  }
  b->stage = NEXT_FLOW;
  return GLAY_OK;
}

/* Where the container is in its fragmentainer, and which of its flows go on. */
static GLAY_Result begin(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  const GLAY_Flex * f = b->record->flex;
  const GLAY_BreakToken * from = l->brk.from;
  size_t size = 0;
  const char * data = from ? (const char *)glay_break_token_data(from, &size) : NULL;
  size_t n = flows_of(f);
  b->room = glay__block_break_left(l);
  b->above = glay_unit_sub(l->brk.within.block_size, b->room, &l->clamped);
  if (from && glay_unit_cmp(b->room, glay_unit_from_raw(64, NULL)) < 0 && glay_unit_cmp(b->above, l->brk.cloned.start) <= 0) {
    b->room = glay_unit_from_raw(64, NULL); /* (its repeated edges leave none: it goes on by a pixel, as a fragmentainer is at least one high) */
  }
  b->took = GLAY_BREAK_APPEAL_PERFECT;
  b->fixed_line = !f->column && !f->wrap && in->content_block->kind == GLAY_SIZE_DEFINITE &&
      !(l->flex_item && glay_step_space(step)->flex_block == GLAY_FLEX_BLOCK_LEAST);
  if (from) {
    FlexBreakData head;
    memset(&head, 0, sizeof head);
    if (size >= sizeof head) {
      memcpy(&head, data, sizeof head);
      if (size != sizeof head + head.flows * sizeof(FlowAt) + head.items * sizeof(uint32_t)) {
        return glay__block_fail(error, GLAY_ERR_INTERNAL, "A flex container was resumed from another mode's break token", NULL);
      }
    }
    n = head.flows; /* (none for one that its row alone keeps going) */
  }
  if (n && (!(b->flows = (FlowAt *)a->calloc_fn(a->ctx, n, sizeof *b->flows)) || !(b->later = (FlowAt *)a->calloc_fn(a->ctx, n, sizeof *b->later)))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
  }
  b->flow_count = n;
  if (from && n) {
    memcpy(b->flows, data + sizeof(FlexBreakData), n * sizeof *b->flows);
  }
  for (size_t i = 0; !from && i < n; i++) {
    GLAY_Unit start, end;
    b->flows[i].flow = (uint32_t)i;
    row_at(f, i, 0, &start, &end);
    b->flows[i].at = glay_unit_to_raw(start);
  }
  b->stage = OVERFLOWING;
  return GLAY_OK;
}

/* All flows are walked: what the container's token holds, where it goes on. */
static GLAY_Result finish(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  FlexBreakData head;
  size_t size, at, ended = 0;
  bool begun = false;
  GLAY_Result r;
  for (size_t i = 0; i < b->later_count; i++) {
    begun = begun || b->later[i].begun;
  }
  /* The first item of one line of a column is enough, whatever the others have placed (both pinned browsers). */
  if (!l->brk.from && b->flow_count && glay__block_break_may_move(space, l) &&
      (b->first_blocked || (b->later_count == b->flow_count && !b->placed_count && !begun && (b->blocked || !b->record->flex->column) &&
          !(b->record->flex->column && b->leads) && !b->forced))) {
    /* "If ... none of its flex items fit in the remaining space on the page, the entire fragment is moved to the next page." A column
       that only its alignment puts lower stays all the same (both pinned browsers). */
    l->brk.push = l->brk.exact = true;
    return GLAY_OK;
  }
  if (several(b) && b->later_count) {
    glay__block_break_took(space, l, b->took, b->forced, NULL);
  }
  l->pos = b->end;
  l->brk.stopped = b->later_count != 0;
  if (l->brk.stopped) {
    l->brk.exact = true;
  }
  l->brk.mode_forced = b->forced;
  l->brk.mode_wish = b->wish;
  memset(&head, 0, sizeof head);
  head.flows = (uint32_t)b->later_count;
  head.items = (uint32_t)b->open_count;
  size = sizeof head + b->later_count * sizeof(FlowAt) + b->open_count * sizeof(uint32_t);
  if (!(b->data = (char *)a->calloc_fn(a->ctx, 1, size))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory for a flex container's break token", NULL);
  }
  memcpy(b->data, &head, sizeof head);
  if (b->later_count) {
    memcpy(b->data + sizeof head, b->later, b->later_count * sizeof(FlowAt));
  }
  at = sizeof head + b->later_count * sizeof(FlowAt);
  /* Those of items that have ended first, then those of the rows that go on. */
  for (int pass = 0; pass < 2; pass++) {
    for (size_t i = 0; i < b->open_count; i++) {
      const uint32_t item = (uint32_t)b->open[i].item;
      if (glay_break_token_ended(b->open[i].token) != !pass) {
        continue;
      }
      memcpy(b->data + at + ended * sizeof item, &item, sizeof item);
      ended++;
      if ((r = glay__block_break_beside(l, b->open[i].token, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  l->brk.mode_data = b->data;
  l->brk.mode_size = size;
  l->brk.mode_record = b->record;
  l->brk.mode_record_ref = record_ref;
  l->brk.mode_record_unref = record_unref;
  if (!b->later_count && b->record->flex->line_count) {
    /* What its last rows ask of the point after it, which its parent could not read before their items were known. */
    const GLAY_Flex * f = b->record->flex;
    for (size_t i = 0; i < flows_of(f); i++) {
      const GLAY_BreakWish w = wish_above(l, i, rows_of(f, i), true, false);
      wish_add(&l->brk.end_wish, &w);
    }
    wish_add(&l->brk.end_wish, &b->last);
  }
  return GLAY_OK;
}

/* In a fragmentainer of another width "the used sizes ... are recalculated" (CSS Fragmentation 3, 5.1). The lines that have begun keep
   their items; the others are collected again. */
static GLAY_Result keep_lines(BlockLocal * l, const FlexRecord * was, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = was->flex;
  FlexBreakData head;
  FlowAt at;
  size_t size = 0;
  const char * data = (const char *)glay_break_token_data(l->brk.from, &size);
  if (!f->wrap || !f->count || !data || size < sizeof head) {
    return GLAY_OK;
  }
  memcpy(&head, data, sizeof head);
  memset(&at, 0, sizeof at);
  at.row = f->line_count ? (uint32_t)(f->line_count - 1) : 0; /* (where only what overflows goes on) */
  if (head.flows && size >= sizeof head + sizeof at) {
    memcpy(&at, data + sizeof head, sizeof at);
  }
  if (!(b->keeps = (uint8_t *)l->allocator->calloc_fn(l->allocator->ctx, f->count, 1))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
  }
  for (size_t i = 0; i < f->line_count; i++) {
    const size_t row = f->wrap_reverse ? f->line_count - 1 - i : i;
    /* (All the lines of a column have begun, and even lines are even only together.) */
    if (f->column || f->balance || row < at.row || (row == at.row && (at.begun || !head.flows))) {
      for (size_t k = 0; k < f->lines[i].count; k++) {
        b->keeps[f->lines[i].first + k] = k ? GLAY_FLEX_KEEP_GOES_ON : GLAY_FLEX_KEEP_STARTS;
      }
    }
  }
  return GLAY_OK;
}

/* Find the picture: the one of the token, or a new one. */
static GLAY_Result picture(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Allocator * a = l->allocator;
  FlexRecord * r;
  GLAY_FlexInput with = *in;
  GLAY_Result result;
  if (l->brk.from && !l->flex) {
    r = (FlexRecord *)glay__mutable(glay_break_token_record(l->brk.from));
    if (r && glay_unit_cmp(r->content_inline, in->content_inline) == 0) {
      record_ref(r);
      b->record = r;
      return GLAY_OK;
    }
    if (r && (result = keep_lines(l, r, error)) != GLAY_OK) {
      return result;
    }
  }
  with.keeps = b->keeps;
  if ((result = glay__flex_run(&l->flex, step, &with, asked, error)) != GLAY_OK || *asked) {
    return result;
  }
  if (!(r = (FlexRecord *)a->calloc_fn(a->ctx, 1, sizeof *r))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = a;
  r->flex = l->flex;
  r->content_inline = in->content_inline;
  l->flex = NULL;
  b->record = r;
  if (r->flex->line_count && !(r->gaps = (size_t *)a->calloc_fn(a->ctx, r->flex->line_count, sizeof *r->gaps))) {
    return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
  }
  for (size_t i = 0, n = 0; i < r->flex->line_count; i++) {
    const FlexLine * ln = &r->flex->lines[i];
    size_t live = 0;
    r->gaps[i] = n;
    for (size_t k = ln->first; k < ln->first + ln->count; k++) {
      live += !glay__flex_is_out(r->flex, &r->flex->items[k]);
    }
    r->gap_count = n += live ? live - 1 : 0;
  }
  for (size_t i = 0; i < r->flex->count && !r->forces; i++) {
    r->forces = asks_inside(l, r->flex->items[i].box);
  }
  return GLAY_OK;
}

GLAY_Result glay__flex_break(GLAY_ModeStep * step, BlockLocal * l, const GLAY_FlexInput * in, bool * asked, GLAY_Error * error) {
  GLAY_FlexBreak * b = l->flex_break;
  GLAY_Result r = GLAY_OK;
  if (!b) {
    if (!(b = l->flex_break = (GLAY_FlexBreak *)l->allocator->calloc_fn(l->allocator->ctx, 1, sizeof *b))) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory breaking a flex container", NULL);
    }
  }
  if (!b->record) {
    if ((r = picture(step, l, in, asked, error)) != GLAY_OK || *asked || (r = begin(step, l, in, error)) != GLAY_OK) {
      return r;
    }
  }
  while (r == GLAY_OK && !*asked) {
    switch (b->stage) {
    case OVERFLOWING:
      r = overflowing(step, l, in, asked, error);
      break;
    case NEXT_FLOW:
      if (b->flow == b->flow_count) {
        return finish(step, l, error);
      }
      flow_begin(b);
      b->stage = NEXT_ROW;
      break;
    case NEXT_ROW:
      if ((r = row_begin(step, l, error)) == GLAY_OK && l->brk.push) {
        return GLAY_OK;
      }
      break;
    case ASK:
      if ((r = row_ask(step, l, in, asked, error)) == GLAY_OK && l->brk.push) {
        return GLAY_OK;
      }
      break;
    case STRETCH:
      if ((r = row_stretch(step, l, in, asked, error)) == GLAY_OK && !*asked) {
        r = row_end(step, l, error);
      }
      break;
    case DONE:
      row_next(l);
      break;
    }
  }
  return r;
}

const GLAY_Flex * glay__flex_break_flex(const BlockLocal * l) {
  return l->flex_break->record->flex;
}

size_t glay__flex_break_count(const BlockLocal * l) {
  return l->flex_break->placed_count;
}

size_t glay__flex_break_item(const BlockLocal * l, size_t index, GLAY_FlexPlaced * out) {
  const Placed * p = &l->flex_break->placed[index];
  glay__flex_item_as(l->flex_break->record->flex, p->item, p->result, out);
  out->block_offset = p->top;
  return p->item;
}

size_t glay__flex_break_baseline_item(const BlockLocal * l, bool last, bool * item_last) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const uint32_t line = f->line_count ? (uint32_t)(last != f->wrap_reverse ? f->line_count - 1 : 0) : 0;
  *item_last = last;
  if (!f->column) {
    /* Of the first line that is here, or the last. */
    const Row * w = b->row_count ? &b->rows[last ? b->row_count - 1 : 0] : NULL;
    return w ? glay__flex_line_baseline_item(f, f->wrap_reverse ? f->line_count - 1 - w->row : w->row, last, item_last) : (size_t)-1;
  }
  for (size_t i = 0; i < b->row_count; i++) {
    const Row * w = &b->rows[last ? b->row_count - 1 - i : i];
    if (w->flow == line) {
      size_t item;
      row_items(f, w->flow, w->row, &item);
      return item;
    }
  }
  return (size_t)-1;
}

GLAY_Result glay__flex_break_gaps(BlockLocal * l, GLAY_Unit inline_start, GLAY_Unit block_start, GLAY_FragmentGaps ** out, GLAY_Error * error) {
  const GLAY_FlexBreak * b = l->flex_break;
  const GLAY_Flex * f = b->record->flex;
  const GLAY_Allocator * a = l->allocator;
  const size_t count = f->column ? f->line_count : b->row_count;
  GLAY_GapLine * lines = NULL;
  GLAY_GapSpan * gaps = NULL, main;
  GLAY_Result r = GLAY_OK;
  size_t n = 0;
  *out = NULL;
  if (!count || !f->count) {
    return GLAY_OK;
  }
  if (!(lines = (GLAY_GapLine *)a->calloc_fn(a->ctx, count, sizeof *lines)) || !(gaps = (GLAY_GapSpan *)a->calloc_fn(a->ctx, f->count, sizeof *gaps))) {
    r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory recording a container's gaps", NULL);
    goto done;
  }
  for (size_t i = 0; i < count; i++) {
    GLAY_GapLine * g = &lines[i];
    if (!f->column) {
      const Row * w = &b->rows[f->wrap_reverse ? count - 1 - i : i];
      g->line = f->wrap_reverse ? f->line_count - 1 - w->row : w->row;
      g->cross = (GLAY_GapSpan){glay_unit_add(block_start, w->top, &l->clamped), glay_unit_add(block_start, w->bottom, &l->clamped)};
      g->number = b->record->gaps[g->line];
      g->first = n;
      n = glay__flex_line_gaps(f, g->line, inline_start, gaps, n);
    }
    else {
      const FlexLine * ln = &f->lines[i];
      const Row * was = NULL;
      size_t live = 0;
      g->line = i;
      g->first = n;
      g->cross.start = glay_unit_add(inline_start, ln->cpos, &l->clamped);
      g->cross.end = glay_unit_add(g->cross.start, ln->cross, &l->clamped);
      /* Between the items that are here, in their order: along a reversed column the rows go the other way. */
      for (size_t k = 0; k < b->row_count; k++) {
        const Row * w = &b->rows[f->reverse ? b->row_count - 1 - k : k];
        size_t item;
        if (w->flow != i || (row_items(f, w->flow, w->row, &item), glay__flex_is_out(f, &f->items[item]))) {
          continue;
        }
        if (was) {
          const Row * up = f->reverse ? w : was, * down = f->reverse ? was : w;
          gaps[n++] = (GLAY_GapSpan){glay_unit_add(block_start, up->bottom, &l->clamped), glay_unit_add(block_start, down->top, &l->clamped)};
        }
        else {
          for (size_t q = ln->first; q < item; q++) {
            live += !glay__flex_is_out(f, &f->items[q]);
          }
          g->number = b->record->gaps[i] + live;
        }
        was = w;
      }
    }
    g->count = n - g->first;
  }
  if (f->column) {
    GLAY_Unit high = b->later_count ? b->room : l->pos;
    if (!b->later_count && l->content_block.kind == GLAY_SIZE_DEFINITE) {
      high = glay_unit_min_of(l->content_block.value, b->room);
    }
    main = (GLAY_GapSpan){block_start, glay_unit_add(block_start, high, &l->clamped)};
  }
  else {
    main = (GLAY_GapSpan){inline_start, glay_unit_add(inline_start, f->inner, &l->clamped)};
  }
  r = glay__gaps_flex(a, lines, count, gaps, main, f->column, f->wrap_reverse, out, error);
  if (r == GLAY_OK) {
    (*out)->total[f->column ? GLAY_GAP_ROW : GLAY_GAP_COLUMN] = b->record->gap_count;
    (*out)->total[f->column ? GLAY_GAP_COLUMN : GLAY_GAP_ROW] = f->line_count - 1;
  }
done:
  a->free_fn(a->ctx, lines);
  a->free_fn(a->ctx, gaps);
  return r;
}
