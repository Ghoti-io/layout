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
 * A region that a fragmentation context around it may divide (region_break.h): CSS Regions 1, "Nested fragmentation contexts".
 *
 * What the region holds is what it held undivided: from where the region before it ended to where it ended itself. So its part of the flow
 * is laid out in the fragmentainers around it, and ends where the undivided one did: once its flow comes to that place or past it, it is laid
 * out again, told to break there. Whether it did is looked at in every case.
 */

#include "region_break.h"

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "break_internal.h"
#include "fragment_feed.h"
#include "inline_internal.h"
#include "placed.h"

#include <string.h>

/* ---- places in a flow ---- */

/* What of `t`, a block's token, is its lines': false where it holds none, or none is laid out. */
static bool lines_of(const GLAY_BreakToken * t, GLAY_LinesData * out) {
  LinesBreakData all;
  size_t size = 0;
  const void * data = t ? glay_break_token_data(t, &size) : NULL;
  if (!data || size != sizeof all) {
    return false;
  }
  memcpy(&all, data, sizeof all);
  *out = all.lines;
  return out->byte || out->lines;
}

static BlockBreakData block_of(const GLAY_BreakToken * t) {
  BlockBreakData out;
  size_t size = 0;
  const void * data = t ? glay_break_token_data(t, &size) : NULL;
  memset(&out, 0, sizeof out);
  if (data && size >= sizeof out) {
    memcpy(&out, data, sizeof out);
  }
  return out;
}

static bool is_block(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  const GLAY_BlockModeData * data = mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
  return data && !data->flex && !data->grid && !data->math;
}

static bool place_of(const GLAY_BreakToken * t, size_t index, GLAY_RowPlace * out) {
  const GLAY_Box * box = glay_break_token_box(t);
  const GLAY_Mode * mode = glay_box_mode(box);
  if (glay__box_table(box)->part == GLAY_TABLE_BOX_GRID) {
    return glay__table_break_place(t, index, out);
  }
  if (!mode || mode->step != glay__block_step || is_block(box)) {
    return false;
  }
  return ((const GLAY_BlockModeData *)mode->ctx)->math ? glay__math_break_place(t, index, out) : glay__flex_break_place(t, index, out);
}

/* Which of two tokens of one box goes on at the earlier row, or line: less than 0 for `a`, 0 where it is the same. A flow that is in one of them
   alone has ended by the other. */
static int rows_order(const GLAY_BreakToken * a, const GLAY_BreakToken * b) {
  /* (A row that goes on in its items is as far as they are; how much of the row that is says one without any.) */
  const bool empty = !glay_break_token_child_count(a) && !glay_break_token_child_count(b);
  GLAY_RowPlace x, y;
  size_t i = 0, k = 0;
  int order = 0;
  for (;;) {
    const bool one = place_of(a, i, &x), other = place_of(b, k, &y);
    if (!one && !other) {
      return order;
    }
    if (!other || (one && x.flow < y.flow)) {
      return -1;
    }
    if (!one || y.flow < x.flow) {
      order = 1;
      k++;
      continue;
    }
    if (x.row != y.row || x.begun != y.begun || (empty && x.done != y.done)) {
      if (x.row != y.row ? x.row < y.row : x.begun != y.begun ? !x.begun : x.done < y.done) {
        return -1;
      }
      order = 1;
    }
    i++;
    k++;
  }
}

typedef struct Pair {
  const GLAY_BreakToken * a, * b;
} Pair;

GLAY_Result glay__region_same_place(const GLAY_Allocator * a, const GLAY_BreakToken * one, const GLAY_BreakToken * other, bool * out,
    GLAY_Error * error) {
  Pair * stack = NULL;
  Pair at = {one, other};
  size_t count = 0, cap = 0;
  GLAY_Result r = GLAY_OK;
  *out = false;
  if (!one || !other) {
    *out = one == other;
    return GLAY_OK;
  }
  for (;;) {
    const size_t n = glay_break_token_child_count(at.a);
    size_t begun = 0;
    GLAY_LinesData x, y;
    const bool lined = lines_of(at.a, &x);
    if (glay_break_token_box(at.a) != glay_break_token_box(at.b) || n != glay_break_token_child_count(at.b) ||
        glay_break_token_before(at.a) != glay_break_token_before(at.b) || glay_break_token_finished(at.a) != glay_break_token_finished(at.b) ||
        lined != lines_of(at.b, &y) || (lined && (x.byte != y.byte || (x.byte == GLAY_LINES_MOVED && (x.at != y.at || x.at_byte != y.at_byte)))) || rows_order(at.a, at.b) ||
        !glay__positioned_same(at.a, at.b, &begun)) {
      break;
    }
    if (!n && glay_break_token_finished(at.a) && is_block(glay_break_token_box(at.a)) && block_of(at.a).done[0] != block_of(at.b).done[0]) {
      break;
    }
    for (size_t i = 0; i < n + begun; i++) {
      if (i >= n && !glay__positioned_begun(at.a, i - n)) {
        continue; /* (of one that is whole on each page nothing is kept) */
      }
      if (count == cap) {
        const size_t more = cap ? cap * 2 : 16;
        Pair * grown = (Pair *)a->realloc_fn(a->ctx, stack, more * sizeof *stack);
        if (!grown) {
          a->free_fn(a->ctx, stack);
          return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory comparing two breaks", NULL);
        }
        stack = grown;
        cap = more;
      }
      stack[count++] = i < n ? (Pair){glay_break_token_child(at.a, i), glay_break_token_child(at.b, i)}
          : (Pair){glay__positioned_begun(at.a, i - n), glay__positioned_begun(at.b, i - n)};
    }
    if (!count) {
      *out = true;
      break;
    }
    at = stack[--count];
  }
  a->free_fn(a->ctx, stack);
  return r;
}

/* The token in `t` of its own content, where the box's flow goes on; NULL: in no child. */
static const GLAY_BreakToken * goes_on(const GLAY_BreakToken * t) {
  const size_t n = t ? glay_break_token_child_count(t) : 0;
  const GLAY_BreakToken * last = n && !glay_break_token_finished(t) ? glay_break_token_child(t, n - 1) : NULL;
  return last && !glay_break_token_ended(last) && !glay__box_floats(glay_break_token_box(last)) ? last : NULL;
}

/* The child of `t`, a container's of items, that is of `box`; NULL for `box`: the first that goes on from inside. */
static const GLAY_BreakToken * item_of(const GLAY_BreakToken * t, const GLAY_Box * box) {
  for (size_t i = 0; t && i < glay_break_token_child_count(t); i++) {
    const GLAY_BreakToken * k = glay_break_token_child(t, i);
    if (box ? glay_break_token_box(k) == box : !glay_break_token_before(k) && !glay_break_token_ended(k)) {
      return k;
    }
  }
  return NULL;
}

/* The place in `f`, a container's of rows that goes on between two of them, of the first box that begins in it: of `*first`, or where that is
   NULL of the highest, which it becomes. False: there is none. */
static bool row_in(const GLAY_Fragment * f, const GLAY_Box ** first, GLAY_Unit * out, bool * clamped) {
  const bool table = glay__box_table(glay_fragment_box(f))->part == GLAY_TABLE_BOX_GRID;
  bool found = false;
  GLAY_Unit top = *out;
  const GLAY_Box * want = *first;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * box = glay_fragment_box(k), * in = want;
    GLAY_Unit at = glay_unit_add(*out, glay_fragment_child_offset(f, i).block_offset, clamped);
    if (!box || glay__box_out_of_flow(box) || glay_fragment_part(k) == GLAY_FRAGMENT_REPEATED) {
      continue;
    }
    while (in && in != box) {
      in = glay_box_parent(in);
    }
    if (want && !in) {
      continue;
    }
    if (want ? box != want : glay_fragment_part(k) == GLAY_FRAGMENT_CONTINUED) {
      /* A group of a table goes on with its next row; what goes on of an item is in no row of this fragment. */
      const GLAY_Box * row = want;
      bool inner = false;
      if (table) {
        for (size_t r = 0; r < glay_fragment_child_count(k) && !inner; r++) {
          const GLAY_Fragment * one = glay_fragment_child(k, r);
          if (glay_fragment_box(one) && (row ? glay_fragment_box(one) == row : glay_fragment_part(one) == GLAY_FRAGMENT_FIRST)) {
            row = glay_fragment_box(one);
            at = glay_unit_add(at, glay_fragment_child_offset(k, r).block_offset, clamped);
            inner = true;
          }
        }
      }
      if (!inner) {
        continue;
      }
      box = row;
    }
    if (!found || glay_unit_cmp(at, top) < 0) {
      found = true;
      top = at;
      *first = box;
    }
  }
  *out = top;
  return found;
}

/* How far down `f`, a fragment of the flow that began at `from` (NULL: with the flow), the place `at` is: where what comes after that break
   starts, in the first of the items where that is in a row whose items each go on. Between two rows it is the start of the box `*first`, which is
   that of the first there where it is NULL and `f` begins at `at`. False: it is not known. */
static GLAY_Result place_in(const GLAY_FlowProps * props, const GLAY_Fragment * f, const GLAY_BreakToken * from, const GLAY_BreakToken * at,
    const GLAY_Box ** first, GLAY_Unit * out, bool * found, GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const GLAY_Unit zero = glay_unit_zero();
  bool clamped = false;
  *found = false;
  *out = zero;
  for (;;) {
    const GLAY_Box * box = glay_break_token_box(at);
    const GLAY_BreakToken * next = goes_on(at);
    const GLAY_Fragment * k = NULL;
    GLAY_LogicalRect content;
    GLAY_LinesData now, was;
    size_t i = 0;
    const bool items = !is_block(box);
    if (glay_fragment_box(f) != box) {
      return GLAY_OK;
    }
    if (items && !(next = item_of(at, NULL))) {
      *found = first && row_in(f, first, out, &clamped);
      return GLAY_OK;
    }
    if (!glay__fragment_content(f, &content)) { /* an anonymous box, without edges */
      content.offset.inline_offset = content.offset.block_offset = zero;
      content.size = glay_fragment_size_in(f, flow);
    }
    if (from && (glay_break_token_box(from) != box || glay_break_token_before(from))) {
      from = NULL;
    }
    if (!items && lines_of(at, &now)) {
      uint32_t left = now.lines - (lines_of(from, &was) ? was.lines : 0);
      for (i = 0; i < glay_fragment_child_count(f); i++) {
        if (!glay_fragment_box(glay_fragment_child(f, i)) && !left--) {
          *out = glay_unit_add(*out, glay_fragment_child_offset(f, i).block_offset, &clamped);
          *found = true;
          break;
        }
      }
      return GLAY_OK;
    }
    if (!next) {
      /* Only the rest of its own height is left. */
      if (glay_break_token_finished(at) && !glay_break_token_child_count(at)) {
        const GLAY_Unit laid = glay_unit_from_raw(block_of(at).laid, NULL), before = glay_unit_from_raw(block_of(from).laid, NULL);
        *out = glay_unit_add(*out, glay_unit_add(content.offset.block_offset, glay_unit_sub(laid, before, &clamped), &clamped), &clamped);
        *found = true;
      }
      return GLAY_OK;
    }
    for (i = 0; i < glay_fragment_child_count(f) && !k; i++) {
      k = glay_fragment_box(glay_fragment_child(f, i)) == glay_break_token_box(next) ? glay_fragment_child(f, i) : NULL;
    }
    if (!k) {
      return GLAY_OK;
    }
    *out = glay_unit_add(*out, glay_fragment_child_offset(f, i - 1).block_offset, &clamped);
    if (!glay_box_anonymous(glay_break_token_box(next))) {
      const GLAY_InsetBasis basis = {flow, content.size.inline_size, {GLAY_SIZE_INDEFINITE, zero}};
      GLAY_LogicalOffset moved = {zero, zero};
      GLAY_Result r = glay__relative_offset(props, glay__block_style_of(glay_break_token_box(next)), &basis, &moved, &clamped, error);
      if (r != GLAY_OK) {
        return r;
      }
      *out = glay_unit_sub(*out, moved.block_offset, &clamped);
    }
    if (glay_break_token_before(next)) {
      *found = true;
      return GLAY_OK;
    }
    from = items ? item_of(from, glay_break_token_box(next)) : from ? goes_on(from) : NULL;
    at = next;
    f = k;
  }
}

/* How far down `f`, a fragment of the flow that ends at `t`, its content reaches: where it was broken it may be as high as its fragmentainer. */
static GLAY_Unit content_end(const GLAY_Fragment * f, const GLAY_BreakToken * t) {
  GLAY_Unit top = glay_unit_zero(), end = top;
  bool clamped = false;
  for (const GLAY_Fragment * k = f; k; f = k) {
    const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
    const GLAY_BreakToken * next = goes_on(t);
    end = top;
    k = NULL;
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * child = glay_fragment_child(f, i);
      const GLAY_Unit at = glay_unit_add(top, glay_fragment_child_offset(f, i).block_offset, &clamped);
      const GLAY_Box * box = glay_fragment_box(child);
      if (next && box == glay_break_token_box(next) && !glay_break_token_before(next)) {
        k = child;
        top = at;
        break;
      }
      if (!box || !glay__box_out_of_flow(box)) {
        end = glay_unit_max_of(end, glay_unit_add(at, glay_fragment_size_in(child, flow).block_size, &clamped));
      }
    }
    t = next;
  }
  return end;
}

typedef struct Level {
  const GLAY_Box * box;
  GLAY_BreakPlace place;
  size_t index;
} Level;

/* The innermost of `levels` as a point in the outermost. */
static GLAY_Result levels_point(const GLAY_Allocator * a, const Level * levels, size_t count, GLAY_BreakAppeal appeal, GLAY_BreakPoint ** out,
    GLAY_Error * error) {
  GLAY_Result r = GLAY_OK;
  for (size_t i = count; i-- > 0 && r == GLAY_OK;) {
    GLAY_BreakPoint * inner = *out;
    r = glay_break_point_create(a, levels[i].box, levels[i].place, levels[i].index, appeal, inner, out, error);
    glay_break_point_unref(inner);
    *out = r == GLAY_OK ? *out : NULL;
  }
  return r;
}

/* The place `to`, or `less` lines before it, as a point to break at, for a fragment of the flow that begins at `from` (NULL: with the flow);
   `*out` NULL where it is none. */
static GLAY_Result place_point(const GLAY_Allocator * a, const GLAY_BreakToken * from, const GLAY_BreakToken * to, uint32_t less, GLAY_BreakPoint ** out,
    GLAY_Error * error) {
  Level * levels = NULL;
  size_t count = 0, cap = 0;
  bool found = false, on = true;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  while (on) {
    const GLAY_Box * box = glay_break_token_box(to), * k;
    const GLAY_BreakToken * next = goes_on(to), * was;
    GLAY_LinesData lines;
    Level at = {box, GLAY_BREAK_AFTER_LINES, 0};
    on = false;
    if (!is_block(box)) {
      break;
    }
    if (from && (glay_break_token_box(from) != box || glay_break_token_before(from))) {
      from = NULL;
    }
    was = from ? goes_on(from) : NULL;
    if (lines_of(to, &lines) && !glay_break_token_child_count(to)) {
      at.index = lines.lines - less;
      found = lines.lines > less;
    }
    else if (next && glay_break_token_child_count(to) == 1 && (!from || was)) {
      const GLAY_InlineEnv * inl = ((const GLAY_BlockModeData *)glay_box_mode(box)->ctx)->inl;
      for (k = was ? glay_break_token_box(was) : glay_box_first_child(box); (k = glay__block_in_flow(k)) && k != glay_break_token_box(next);
           k = glay_box_next_sibling(k)) {
        at.index += !glay__box_floats(k) && !glay__inline_without_lines(inl, k);
      }
      if (!k) {
        break;
      }
      found = glay_break_token_before(next);
      on = !found;
      at.place = found ? GLAY_BREAK_BEFORE_CHILD : GLAY_BREAK_INSIDE_CHILD;
      from = was;
      to = next;
    }
    if (count == cap) {
      const size_t more = cap ? cap * 2 : 16;
      Level * grown = (Level *)a->realloc_fn(a->ctx, levels, more * sizeof *levels);
      if (!grown) {
        r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory finding where a region ends", NULL);
        found = false;
        break;
      }
      levels = grown;
      cap = more;
    }
    levels[count++] = at;
  }
  r = r == GLAY_OK && found ? levels_point(a, levels, count, GLAY_BREAK_APPEAL_PERFECT, out, error) : r;
  a->free_fn(a->ctx, levels);
  return r;
}

/* `orphans` and `widows` of the paragraph that `box` is, or that its parent is where it is anonymous. */
static void counts_of(const GLAY_FlowProps * props, const GLAY_Box * box, uint32_t * orphans, uint32_t * widows) {
  const GMARK_CSS_Computed_Style * style;
  while (glay_box_anonymous(box) && glay_box_parent(box)) {
    box = glay_box_parent(box);
  }
  style = glay__block_style_of(box);
  *orphans = glay__inline_break_count(style, props->orphans);
  *widows = glay__inline_break_count(style, props->widows);
}

/* What of the content is in flow in fragment `f`, a block's: the box of child `i`, or NULL. */
static const GLAY_Box * in_flow(const GLAY_Fragment * f, size_t i) {
  const GLAY_Box * k = glay_fragment_box(glay_fragment_child(f, i));
  return k && glay_box_parent(k) == glay_fragment_box(f) && !glay__box_out_of_flow(k) && !glay__box_floats(k) ? k : NULL;
}

/* One more than the last child of `f` before child `end` that is in flow; 0: there is none. */
static size_t in_flow_before(const GLAY_Fragment * f, size_t end) {
  while (end && !in_flow(f, end - 1)) {
    end--;
  }
  return end;
}

/* A box on the way to a place: `child` of its children are still to be looked at, from the last back, and `avoid` is what it says of breaks in it. */
typedef struct Look {
  const GLAY_Fragment * f;
  const GLAY_BreakToken * from;
  size_t child;
  bool avoid, inside;
} Look;

/* The place after some of the `lines` lines of `box`, of which it leaves `widows` for the next fragment: how many stay, 0 where there is none. */
static size_t lines_stay(const GLAY_FlowProps * props, const GLAY_Box * box, size_t lines, bool begun, GLAY_BreakAppeal * here) {
  uint32_t orphans, widows;
  counts_of(props, box, &orphans, &widows);
  orphans = begun ? 1 : orphans;
  /* (As a paragraph says it of itself, inline_break.c: where not both can be met, `orphans` counts for more.) */
  size_t stay = lines > widows ? lines - widows : 0;
  if (lines < 2) {
    return 0;
  }
  if (stay < orphans) {
    const size_t least = orphans < lines ? orphans : lines - 1;
    const GLAY_BreakAppeal few = least < orphans ? GLAY_BREAK_APPEAL_ORPHANS : GLAY_BREAK_APPEAL_WIDOWS;
    stay = least;
    *here = few < *here ? few : *here;
  }
  return stay;
}

/* The last place in `f`, a fragment of the flow that begins at `from` and ends where its region does, where a break of `kind` could be instead,
   for what comes after the region: one that nothing avoids, or else the best; NULL: there is none. */
static GLAY_Result last_point(const GLAY_FlowProps * props, const GLAY_Allocator * a, GLAY_FragmentationKind kind, const GLAY_Fragment * f,
    const GLAY_BreakToken * from, GLAY_BreakPoint ** out, GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  const uint8_t bit = GLAY_FRAGMENTATION_BIT(kind);
  Level * levels = NULL;
  Look * looks = NULL;
  size_t count = 0, cap = 0;
  Look next = {f, from, glay_fragment_child_count(f), false, false};
  bool enter = true;
  GLAY_Result r = GLAY_OK;
  *out = NULL;
  while (r == GLAY_OK && (enter || count) && !(*out && glay_break_point_appeal(*out) == GLAY_BREAK_APPEAL_PERFECT)) {
    Level found = {NULL, GLAY_BREAK_BEFORE_CHILD, 0};
    GLAY_BreakAppeal here = GLAY_BREAK_APPEAL_PERFECT;
    size_t depth = count;
    if (enter) {
      const GLAY_Box * box = glay_fragment_box(next.f);
      enter = false;
      if (!is_block(box) || (count && glay__break_never(props, flow, false, box))) {
        continue;
      }
      next.avoid = next.avoid || (count && !glay_box_anonymous(box) && (glay__break_inside(props, glay__block_style_of(box)) & bit));
      if (count == cap) {
        const size_t more = cap ? cap * 2 : 16;
        Level * grown = (Level *)a->realloc_fn(a->ctx, levels, more * sizeof *levels);
        Look * wider = grown ? (Look *)a->realloc_fn(a->ctx, looks, more * sizeof *looks) : NULL;
        levels = grown ? grown : levels;
        looks = wider ? wider : looks;
        if (!grown || !wider) {
          r = glay__block_fail(error, GLAY_ERR_OOM, "Out of memory finding a break in a region", NULL);
          break;
        }
        cap = more;
      }
      looks[count] = next;
      levels[count++] = (Level){box, GLAY_BREAK_INSIDE_CHILD, 0};
      depth = count;
      if (!in_flow_before(next.f, next.child)) {
        const bool goes = next.from && glay_break_token_box(next.from) == box && !glay_break_token_before(next.from);
        GLAY_LinesData was;
        const bool begun = goes && lines_of(next.from, &was);
        size_t lines = 0;
        for (size_t i = 0; i < next.child; i++) {
          lines += !glay_fragment_box(glay_fragment_child(next.f, i));
        }
        lines = lines_stay(props, box, lines, begun, &here);
        found = (Level){lines ? box : NULL, GLAY_BREAK_AFTER_LINES, lines + (begun ? was.lines : 0)};
        looks[count - 1].child = 0;
      }
    }
    else {
      Look * at = &looks[count - 1];
      const GLAY_Box * box = levels[count - 1].box;
      if (at->inside) {
        /* What is in the child has been looked at: before it. */
        const GLAY_Box * k = in_flow(at->f, at->child);
        const size_t before = in_flow_before(at->f, at->child);
        const GLAY_Box * was = before ? in_flow(at->f, before - 1) : NULL;
        at->inside = false;
        if (levels[count - 1].index) {
          found = (Level){box, GLAY_BREAK_BEFORE_CHILD, levels[count - 1].index};
          here = (glay__break_wish_at(props, flow, false, was, true).avoid | glay__break_wish_at(props, flow, false, k, false).avoid) & bit
              ? GLAY_BREAK_APPEAL_AVOIDED : here;
        }
      }
      else if ((at->child = in_flow_before(at->f, at->child)) != 0) {
        const bool goes = at->from && glay_break_token_box(at->from) == box && !glay_break_token_before(at->from);
        const GLAY_InlineEnv * inl = ((const GLAY_BlockModeData *)glay_box_mode(box)->ctx)->inl;
        at->child--;
        at->inside = true;
        levels[count - 1].index = 0;
        for (size_t i = at->child; (i = in_flow_before(at->f, i)) != 0;) {
          levels[count - 1].index += !glay__inline_without_lines(inl, in_flow(at->f, --i));
        }
        next = (Look){glay_fragment_child(at->f, at->child), goes ? goes_on(at->from) : NULL, 0, at->avoid, false};
        next.child = glay_fragment_child_count(next.f);
        enter = true;
        continue;
      }
      else {
        count--;
        continue;
      }
    }
    if (found.box) {
      here = looks[depth - 1].avoid && here > GLAY_BREAK_APPEAL_AVOIDED ? GLAY_BREAK_APPEAL_AVOIDED : here;
      if (!*out || glay__break_better(here, glay_break_point_appeal(*out))) {
        const Level kept = levels[depth - 1];
        glay_break_point_unref(*out);
        *out = NULL;
        levels[depth - 1] = found;
        r = levels_point(a, levels, depth, here, out, error);
        levels[depth - 1] = kept;
      }
    }
  }
  a->free_fn(a->ctx, levels);
  a->free_fn(a->ctx, looks);
  return r;
}

/* Whether `t` (NULL: the end of the flow) is after `to`. */
static bool past(const GLAY_BreakToken * t, const GLAY_BreakToken * to) {
  while (t) {
    const GLAY_BreakToken * a = goes_on(t), * b = goes_on(to);
    GLAY_LinesData x, y;
    const int rows = rows_order(t, to);
    if (rows) {
      return rows > 0;
    }
    if (lines_of(to, &y)) {
      return lines_of(t, &x) ? x.byte > y.byte : glay_break_token_finished(t);
    }
    if (!a || !b) {
      return b && glay_break_token_finished(t);
    }
    if (glay_break_token_box(a) != glay_break_token_box(b)) {
      const GLAY_Box * k = glay_break_token_box(b);
      while (k && k != glay_break_token_box(a)) {
        k = glay_box_next_sibling(k);
      }
      return k != NULL;
    }
    if (glay_break_token_before(a) || glay_break_token_before(b)) {
      return !glay_break_token_before(a);
    }
    t = a;
    to = b;
  }
  return true;
}

/* How many lines before `to` a fragment that begins at `from` is to end instead of at `t`, for `widows` of the lines that end the region:
   0: at `t`. False: too few would be before that, in a paragraph that begins in it. */
static bool tail_lines(const GLAY_FlowProps * props, const GLAY_BreakToken * from, const GLAY_BreakToken * t, const GLAY_BreakToken * to, uint32_t * less) {
  *less = 0;
  while (t && to && glay_break_token_box(t) == glay_break_token_box(to) && !glay_break_token_before(t) && !glay_break_token_before(to)) {
    const GLAY_Box * box = glay_break_token_box(t);
    GLAY_LinesData x, y, z;
    if (from && (glay_break_token_box(from) != box || glay_break_token_before(from))) {
      from = NULL;
    }
    if (lines_of(t, &x) && lines_of(to, &y)) {
      uint32_t begun, widows, orphans;
      counts_of(props, box, &orphans, &widows);
      begun = lines_of(from, &z) ? z.lines : 0;
      if (y.lines <= x.lines || y.lines - x.lines >= widows) {
        return true;
      }
      if (y.lines > widows && y.lines - widows > begun && (begun || y.lines - widows >= orphans)) {
        *less = widows;
        return true;
      }
      return begun != 0; /* (they have no room together: `widows` is dropped) */
    }
    from = goes_on(from);
    t = goes_on(t);
    to = goes_on(to);
  }
  return true;
}

/* ---- the region's box in a fragmentainer ---- */

/* The flow's token in `own`, that of the region's box; NULL: it begins, or shows nothing. */
static const GLAY_BreakToken * part_token(const GLAY_BreakToken * own) {
  return own && glay_break_token_child_count(own) ? glay_break_token_child(own, 0) : NULL;
}

/* The fragment has `high` of the fragmentainer. */
static void part_ends(GLAY_RegionPart * p, GLAY_Unit high) {
  p->space.fragmentainer.endless = false;
  p->space.fragmentainer.block_size = glay_unit_max_of(glay_unit_add(p->space.fragmentainer.block_offset, high, NULL), glay__least_progress(p->space.environment));
}

void glay__region_part_begin(GLAY_RegionPart * p, const GLAY_ConstraintSpace * s, const GLAY_BreakToken * own, const GLAY_BreakToken * from,
    const GLAY_LayoutResult * whole, const GLAY_RegionRoom * room, bool empty) {
  const GLAY_BreakToken * at = part_token(own);
  const GLAY_BreakPoint * stop = s->stop_at;
  if (at) {
    size_t size;
    const void * parts = glay_break_token_data(own, &size);
    memcpy(&p->parts, parts, sizeof p->parts);
  }
  p->begun = at != NULL;
  p->start = from;
  p->from = at ? at : from;
  p->to = room->discards ? NULL : glay_fragment_break_token(glay_layout_result_fragment(whole)); /* (else it ends where the box does) */
  p->whole = whole;
  p->space.fragmentainer = s->fragmentainer;
  p->space.fragmentainer.within = room->within;
  p->space.line_clamp = s->line_clamp;
  p->space.fragmentainer.spanners = p->space.fragmentainer.yields = false;
  if (!room->unforced) {
    /* What ended it may be a break that was forced for regions. */
    p->space.fragmentainer.enclosing |= GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION);
  }
  if (p->from) {
    p->space.fragmentainer_start = GLAY_FRAGMENTAINER_AFTER_UNFORCED; /* (which margins are cut its token says) */
    p->space.after_break = true;
  }
  else {
    p->space.fragmentainer_start = s->fragmentainer_start;
    p->space.after_break = s->after_break;
  }
  if (stop && glay_break_point_place(stop) == GLAY_BREAK_INSIDE_CHILD) {
    p->space.stop_at = glay_break_point_inner(stop);
  }
  p->room = glay_unit_sub(s->fragmentainer.block_size, s->fragmentainer.block_offset, NULL);
  p->high = room->endless ? glay_fragment_size_in(glay_layout_result_fragment(whole), &p->space.flow).block_size : room->height;
  p->used = at ? glay_break_token_consumed_block_size(own) : glay_unit_zero();
  p->columns = room->columns != 0;
  if (empty) {
    /* What comes next had no room, so it is asked as something that comes after other content, as by the chain. */
    const GLAY_Unit least = glay_unit_from_raw(1, NULL);
    p->empty = true;
    p->left = glay_unit_max_of(glay_unit_sub(p->high, p->used, NULL), glay_unit_zero());
    p->space.fragmentainer.block_offset = least;
    p->space.fragmentainer.block_size = glay_unit_add(glay_unit_max_of(glay_unit_min_of(p->left, p->room), glay_unit_zero()), least, NULL);
    p->space.fragmentainer.endless = false;
    p->space.fragmentainer_start = GLAY_FRAGMENTAINER_NOT_START;
    p->space.stop_at = NULL;
    return;
  }
  if (!at && p->to && !p->columns && !p->space.stop_at && glay_unit_cmp(p->high, p->room) <= 0) {
    p->ends = true; /* all of it has room */
    part_ends(p, p->high);
  }
}

GLAY_Result glay__region_part_last(const GLAY_RegionPart * p, const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_LayoutResult * res,
    GLAY_BreakPoint ** out, GLAY_Error * error) {
  return last_point(props, a, p->space.fragmentainer.kind, glay_layout_result_fragment(res), p->from, out, error);
}

void glay__region_part_free(GLAY_RegionPart * p) {
  glay__placed_unref(p->placed);
  p->placed = NULL;
  glay_break_point_unref(p->end);
  p->end = NULL;
}

/* The region goes on after `t`, its flow's token, unless too few of the lines it ends with would. */
static GLAY_Result part_goes_on(GLAY_RegionPart * p, const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_BreakToken * t,
    GLAY_RegionPartNext * next, GLAY_Error * error) {
  uint32_t less = 0;
  GLAY_Result r = GLAY_OK;
  *next = GLAY_REGION_PART_GOES_ON;
  if (!tail_lines(props, p->from, t, p->to, &less)) {
    *next = GLAY_REGION_PART_ELSEWHERE;
  }
  else if (less && (r = place_point(a, p->from, p->to, less, &p->end, error)) == GLAY_OK && p->end) {
    p->space.stop_at = p->end;
    *next = GLAY_REGION_PART_AGAIN;
  }
  return r;
}

GLAY_Result glay__region_part_take(GLAY_RegionPart * p, const GLAY_FlowProps * props, const GLAY_Allocator * a, const GLAY_LayoutResult * res,
    GLAY_RegionPartNext * next, GLAY_Error * error) {
  const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
  bool same = false;
  GLAY_Result r;
  *next = GLAY_REGION_PART_DONE;
  if (p->empty) {
    r = glay__region_same_place(a, t, p->to, &same, error);
    *next = !same ? GLAY_REGION_PART_ELSEWHERE : glay_unit_cmp(p->left, p->room) <= 0 ? GLAY_REGION_PART_DONE : GLAY_REGION_PART_GOES_ON;
    return r;
  }
  if (!p->ends && !p->end && t && glay_break_token_before(t)) {
    *next = GLAY_REGION_PART_MOVES;
    return GLAY_OK;
  }
  if (!p->to) {
    *next = t ? GLAY_REGION_PART_GOES_ON : GLAY_REGION_PART_DONE;
    return GLAY_OK;
  }
  if ((r = glay__region_same_place(a, t, p->to, &same, error)) != GLAY_OK || (same && (p->ends || p->end || !p->begun || p->columns))) {
    return r;
  }
  if (p->ends) {
    *next = t && !glay_break_token_before(t) && glay_break_token_cause(t) == GLAY_BREAK_CAUSE_FORCED ? GLAY_REGION_PART_GOES_ON
        : p->begun ? GLAY_REGION_PART_ELSEWHERE : GLAY_REGION_PART_WHOLE;
    return GLAY_OK;
  }
  if (p->end) {
    *next = p->finds ? GLAY_REGION_PART_ELSEWHERE : GLAY_REGION_PART_GOES_ON;
    return GLAY_OK;
  }
  if (!same && !past(t, p->to)) {
    return part_goes_on(p, props, a, t, next, error);
  }
  /* The region ends in this fragmentainer, which has more room, or is lower than the columns that found the end: the flow is told where that is,
     and that no more is left than the region has or this content needs, since a box that is broken fills what is left. */
  if ((r = place_point(a, p->from, p->to, 0, &p->end, error)) != GLAY_OK) {
    return r;
  }
  p->finds = p->end != NULL;
  if (p->end) {
    GLAY_Unit needs = p->room;
    bool found = same;
    p->space.stop_at = p->end;
    if (same) {
      needs = content_end(glay_layout_result_fragment(res), t);
    }
    else if ((r = place_in(props, glay_layout_result_fragment(res), p->from, p->to, NULL, &needs, &found, error)) != GLAY_OK) {
      return r;
    }
    if (!p->columns) {
      needs = glay_unit_max_of(glay_unit_sub(p->high, p->used, NULL), needs);
    }
    part_ends(p, glay_unit_min_of(found ? needs : p->room, p->room));
    *next = GLAY_REGION_PART_AGAIN;
    return GLAY_OK;
  }
  if (!p->columns) {
    /* No such point is in a row, whose items each go on. Its height says it: a break leaves what comes after it as it was, only that it starts
       anew, so as much of the region is left as there was in the undivided one after the same place. */
    GLAY_Unit here = glay_unit_zero(), there = here;
    bool found = !p->from, was = found; /* (with the flow: at the top of both) */
    const GLAY_Box * first = NULL;
    if (p->from && ((r = place_in(props, glay_layout_result_fragment(res), p->from, p->from, &first, &here, &found, error)) != GLAY_OK ||
        (found && (r = place_in(props, glay_layout_result_fragment(p->whole), p->start, p->from, &first, &there, &was, error)) != GLAY_OK))) {
      return r;
    }
    if (!(found && was)) {
      /* In a row with nothing in it: it has what of its height is left. */
      here = glay_unit_zero();
      there = p->used;
      found = was = true;
    }
    if (found && was) {
      p->ends = true;
      part_ends(p, glay_unit_min_of(glay_unit_add(here, glay_unit_sub(p->high, there, NULL), NULL), p->room));
      *next = GLAY_REGION_PART_AGAIN;
      return GLAY_OK;
    }
  }
  *next = GLAY_REGION_PART_ELSEWHERE;
  return GLAY_OK;
}
