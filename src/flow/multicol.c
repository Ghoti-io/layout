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
 * Multi-column containers (multicol_internal.h): how many columns, how wide and where (CSS Multi-column 1, 3.4), and the layout of the
 * container's column flow in them, one after another.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/macros.h>
#include <ghoti.io/layout/length.h>

#include <stdint.h>
#include <string.h>

#include "align.h"
#include "block_internal.h"
#include "break_internal.h"
#include "flex.h"
#include "fragment_feed.h"
#include "gaps.h"
#include "inline_internal.h"
#include "multicol_balance.h"
#include "multicol_internal.h"
#include "region.h"

/* ---- the boxes ---- */

void glay__multicol_modes_init(GLAY_MulticolModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->data.anonymous = modes->data.independent = modes->data.columns = true;
  modes->flow = (GLAY_Mode){.name = "column flow", .step = glay__block_step, .release = glay__block_release, .ctx = &modes->data};
}

bool glay__multicol_on(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_count)), "auto") ||
      !glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_width)), "auto");
}

static bool is_flow(const GLAY_Box * box) {
  const GLAY_Mode * mode = glay_box_mode(box);
  return mode && mode->step == glay__block_step && ((const GLAY_BlockModeData *)mode->ctx)->columns;
}

const GLAY_Box * glay__multicol_flow(const GLAY_Box * box) {
  const GLAY_Box * k = glay_box_first_child(box);
  while (k && (glay__pseudo_marker(glay_box_pseudo(k)) || glay__box_legend(k))) {
    k = glay_box_next_sibling(k);
  }
  return k && is_flow(k) ? k : NULL;
}

GLAY_Box * glay__multicol_around(GLAY_Box * box) {
  return box && is_flow(box) ? glay_box_parent(box) : box;
}

/* ---- the columns ---- */

struct GLAY_Multicol {
  int64_t room;             /* the content box's inline size, */
  int64_t gap;              /* the used `column-gap`, */
  uint64_t count;           /* the used `column-count`, and */
  GLAY_Unit width;          /* the used `column-width`, each in raw units but the last */
  bool justified;           /* `justify-content` places the columns, which are no wider than their `column-width` */
  bool set;                 /* those above are known */
  bool finding;             /* the content is laid out with no limit, to find its tallest column: `tallest` so far */
  bool limited;             /* the columns are `height` high; else there is one, as high as its content */
  /* `continue: discard`: nothing of the flow is rendered after the last of the `count` columns. */
  bool discards;
  uint32_t lines;           /* a region break is forced after so many (UINT32_MAX: `max-lines` forces none) */
  bool marked;              /* the last column is laid out with the block overflow ellipsis on its last line, where it is to have it: */
  uint32_t marked_line;     /* the line of it, of those counted, */
  bool balanced;            /* `column-fill` is not `auto`: `height` is the least that the content has room at in `count` columns, */
  bool capped;              /* and no more than `most`, */
  bool trying;              /* and is still being looked for */
  bool passed_avoided;      /* at this height a column passed over a break that something avoids, */
  int64_t passed_short;     /* for want of so much, at the least; 0: of none said */
  GLAY_Balance balance;
  GLAY_Unit tallest, height, most;
  GLAY_Feed feed;           /* the fragments so far */
  GLAY_WrapContext * wrap;  /* what the one asked for wraps around */
};

static GLAY_Result multicol_oom(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a multi-column container out", NULL);
}

void glay__multicol_free(const GLAY_Allocator * a, GLAY_Multicol * m) {
  if (m) {
    glay__feed_free(&m->feed, a);
    glay__wrap_unref(m->wrap);
    a->free_fn(a->ctx, m);
  }
}

/* The used `column-gap`: `normal` is 1em (CSS Box Alignment 3, 8.1), and a percentage of an indefinite `basis` 0. */
static GLAY_Result gap_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GLAY_Unit * basis, GLAY_Unit * out,
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(style, props->column_gap));
  if (v && !glay__is_keyword(v, "normal")) {
    return glay__flex_gap(style, props->column_gap, basis, out, clamped, error);
  }
  GLAY_LengthKind kind;
  *out = glay_unit_zero();
  v = glay__value_single(gmark_css_computed_root(style, props->font_size));
  return v ? glay_length_resolve(v, NULL, glay__used_zoom(style), out, &kind, clamped, error) : GLAY_OK;
}

/* `column-count`; 0 for `auto`. */
static uint64_t count_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return glay__is_keyword(glay__value_single(gmark_css_computed_root(style, props->column_count)), "auto")
             ? 0 : glay__inline_break_count(style, props->column_count);
}

/* `column-width` where it is not `auto` (`*has`), at least 1px. Its grammar has lengths alone. */
static GLAY_Result width_of(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * has, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_SizeValue sv;
  GLAY_LengthKind kind = GLAY_LENGTH_RESOLVED;
  GLAY_Result r = glay__read_size(style, props->column_width, &sv, error);
  *has = r == GLAY_OK && sv.kind == GLAY_SV_LENGTH;
  *out = glay_unit_zero();
  if (!*has) {
    return r;
  }
  if ((r = glay_length_resolve(sv.value, NULL, sv.zoom, out, &kind, clamped, error)) == GLAY_OK) {
    *out = glay_unit_max_of(*out, glay_unit_from_px_int(1, NULL));
  }
  return r;
}

/* Where column `k` starts, from the start of the first: k (U + gap) / N to the nearest unit, so that columns that overflow do not drift from
   those that do not. Columns that are aligned, and those the gaps leave no room, are a width and a gap apart. */
static int64_t column_start(const GLAY_Multicol * m, uint64_t k) {
  const int64_t n = (int64_t)m->count, all = m->room + m->gap, i = (int64_t)k;
  if (m->justified || all <= n * m->gap) {
    return i * (glay_unit_to_raw(m->width) + m->gap);
  }
  return i / n * all + (i % n * all + n / 2) / n;
}

/* The used count and width (CSS Multi-column 1, 3.4). */
static GLAY_Result columns_find(BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_FlexAlign align = glay__align_read(gmark_css_computed_root(style, props->justify_content));
  uint64_t count = count_of(props, style);
  bool has;
  GLAY_Unit gap, width;
  GLAY_Result r;
  if ((r = gap_of(props, style, &l->content_inline, &gap, &l->clamped, error)) != GLAY_OK ||
      (r = width_of(props, style, &has, &width, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  m->room = glay_unit_to_raw(l->content_inline);
  if (!glay__multicol_on(props, style)) {
    m->count = 1;
    m->width = l->content_inline;
    m->set = true;
    return GLAY_OK;
  }
  m->gap = glay_unit_to_raw(gap);
  if (has) {
    const int64_t fit = (m->room + m->gap) / (glay_unit_to_raw(width) + m->gap);
    const uint64_t most = fit > 1 ? (uint64_t)fit : 1;
    count = count && count < most ? count : most;
  }
  m->count = count;
  if (has && align.kind != GLAY_AK_NORMAL && align.kind != GLAY_AK_STRETCH) {
    /* CSS Box Alignment 3, 5.1.2: the columns are not stretched, and what they leave is distributed (columns_place()). */
    m->justified = true;
    m->width = glay_unit_min_of(width, l->content_inline);
  }
  else {
    const int64_t left = m->room - ((int64_t)count - 1) * m->gap;
    m->width = glay_unit_from_raw(left > 0 ? left / (int64_t)count : 0, &l->clamped);
  }
  m->set = true;
  return GLAY_OK;
}

/* The columns are as high as that. A cell's is its content's, whose `height` is the least its row is; and so is that of a box with size containment
   and an automatic height (both pinned browsers). */
bool glay__block_height_limit(BlockLocal * l, GLAY_Unit * out) {
  const GLAY_Unit most = l->has_max ? glay_unit_max_of(glay_unit_sub(glay_unit_max_of(l->max_block, l->min_block), l->gutter_block, &l->clamped), glay_unit_zero())
                                    : glay_unit_zero();
  if (l->cell) {
    return false;
  }
  if (l->content_block.kind == GLAY_SIZE_DEFINITE) {
    *out = l->content_block.value;
    return true;
  }
  *out = most;
  return l->has_max;
}

/* How far down the content of `f`, a fragment of the column flow, reaches, what overflows a box in it with it, and with `positioned` what a
   box in it contains that is out of the flow: the boxes in one that is not divided are its own. */
typedef struct Reached {
  const GLAY_Fragment * f;
  GLAY_Unit top;
  size_t next;
} Reached;

static GLAY_Result reach_of(BlockLocal * l, const GLAY_Fragment * f, bool positioned, GLAY_Unit * out, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_FlowProps * props = l->data->props;
  Reached * stack = NULL;
  size_t count = 0, cap = 0;
  GLAY_Result r = GLAY_OK;
  GLAY_Unit reach = glay_fragment_size_in(f, &l->flow).block_size;
  Reached at = {f, glay_unit_zero(), 0};
  for (;;) {
    if (at.next == glay_fragment_child_count(at.f)) {
      if (!count) {
        break;
      }
      at = stack[--count];
      continue;
    }
    const size_t i = at.next++;
    const GLAY_Fragment * k = glay_fragment_child(at.f, i);
    const GLAY_Box * box = glay_fragment_box(k);
    const bool own = box != NULL; /* else a line */
    GLAY_Unit top = glay_unit_add(at.top, glay_fragment_child_offset(at.f, i).block_offset, &l->clamped);
    if (own && ((!positioned && glay__box_out_of_flow(box)) || glay_fragment_child_suppressed(at.f, i))) {
      continue;
    }
    if (own && !glay_box_anonymous(box)) {
      /* Where the flow put it: `position: relative` moves nothing but the box. */
      GLAY_LogicalRect content;
      GLAY_InsetBasis basis = {&l->flow, glay_unit_zero(), {GLAY_SIZE_INDEFINITE, glay_unit_zero()}};
      GLAY_LogicalOffset moved = {glay_unit_zero(), glay_unit_zero()};
      const GLAY_Box * split = glay__box_split_in(box);
      if (glay__fragment_content(at.f, &content)) {
        basis.inline_size = content.size.inline_size;
      }
      if ((r = glay__relative_offset(props, glay__block_style_of(box), &basis, &moved, &l->clamped, error)) != GLAY_OK ||
          (split && (r = glay__relative_chain(props, l->data->inl, split, glay_fragment_box(at.f), &basis, glay__box_new_pass(split), &moved,
                         &l->clamped, error)) != GLAY_OK)) {
        break;
      }
      top = glay_unit_sub(top, moved.block_offset, &l->clamped);
    }
    reach = glay_unit_max_of(reach, glay_unit_add(top, glay_fragment_size_in(k, &l->flow).block_size, &l->clamped));
    if (!own || !glay_fragment_child_count(k) || glay__break_never(props, &l->flow, false, box)) {
      continue;
    }
    if (count == cap) {
      const size_t more = cap ? cap * 2 : 16;
      Reached * grown = (Reached *)a->realloc_fn(a->ctx, stack, more * sizeof *stack);
      if (!grown) {
        r = multicol_oom(error);
        break;
      }
      stack = grown;
      cap = more;
    }
    stack[count++] = at;
    at = (Reached){k, top, 0};
  }
  a->free_fn(a->ctx, stack);
  *out = reach;
  return r;
}

/* The last column there may be takes everything that is left, and overflows. */
static bool takes_rest(const GLAY_ModeStep * step, const GLAY_Multicol * m) {
  return m->limited && !m->trying && (uint64_t)m->feed.count + 1 >= glay_step_limits(step)->max_columns;
}

/* The flow is laid out, as far as it is rendered. */
static bool flow_ended(const GLAY_Multicol * m) {
  return glay__feed_ended(&m->feed) || (m->discards && !m->feed.again && (uint64_t)m->feed.count >= m->count);
}

/* Whether `f` is an anonymous block that has only line boxes "treated as not existing". */
static bool no_line_in(const GLAY_Fragment * f, const GLAY_Box * box) {
  const size_t n = glay_fragment_child_count(f);
  for (size_t i = 0; i < n; i++) {
    if (glay_fragment_box(glay_fragment_child(f, i)) || !glay__inline_line_phantom(glay_fragment_child(f, i))) {
      return false;
    }
  }
  return n && glay_box_anonymous(box);
}

/* Whether the line that ends `f`, a fragment of the column flow, is right before the break that ends it, and its block container has a block
   overflow ellipsis: "Ignoring any intervening absolutely positioned elements or element closing boundaries, this property affects a line box
   that immediately precedes a region break ... when both participate in the same independent formatting context" (CSS Overflow 4). */
static bool ends_with_line(const BlockLocal * l, const GLAY_Fragment * f) {
  for (;;) {
    const GLAY_Fragment * last = NULL;
    const GLAY_Box * box = NULL;
    for (size_t i = glay_fragment_child_count(f); i-- > 0 && !last;) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      box = glay_fragment_box(k);
      if (box ? !glay__box_out_of_flow(box) && !glay__pseudo_marker(glay_box_pseudo(box)) && !no_line_in(k, box) : !glay__inline_line_phantom(k)) {
        last = k;
      }
    }
    if (!last) {
      return false;
    }
    if (!box) {
      const GMARK_CSS_Value * v = glay__value_single(gmark_css_computed_root(glay__block_style_of(glay_fragment_box(f)), l->data->props->block_ellipsis));
      return glay__is_keyword(v, "ellipsis") || (v && v->kind == GMARK_CSS_VAL_STRING && v->text.length);
    }
    if (glay__region_content(box)) { /* its one child is of the flow it shows */
      if (!glay_fragment_child_count(last)) {
        return false;
      }
      f = glay_fragment_child(last, 0);
      continue;
    }
    const GLAY_Mode * mode = glay_box_mode(box);
    const GLAY_BlockModeData * data = mode && mode->step == glay__block_step ? (const GLAY_BlockModeData *)mode->ctx : NULL;
    if (!data || data->independent || data->flex || data->math || glay__box_floats(box) || glay__box_replaced(box)) {
      return false;
    }
    f = last;
  }
}

/* The used count is of regions: whether the last of them is to be laid out once more, for its ellipsis; not while a height is looked for. */
static bool mark_wanted(const BlockLocal * l, GLAY_Multicol * m) {
  const GLAY_LayoutResult * res = m->feed.count ? m->feed.held[m->feed.count - 1] : NULL;
  if (!m->discards || m->marked || m->trying || (m->balanced && m->finding) || !flow_ended(m) || !glay__feed_token(&m->feed) || !ends_with_line(l, glay_layout_result_fragment(res))) {
    return false;
  }
  m->marked_line = m->lines - glay_layout_result_outputs(res)->clamp.lines;
  return m->marked_line > 0;
}

static GLAY_LogicalOffset columns_origin(BlockLocal * l) {
  const GLAY_LogicalOffset at = {glay_unit_add(l->border.inline_start, l->padding.inline_start, &l->clamped), glay__block_content_block_start(l)};
  return at;
}

/* Where `justify-content` has the first of `columns`, and what it adds between two: of the used count at the least, columns that hold
   nothing among them. */
static void columns_spread(const BlockLocal * l, const GLAY_Multicol * m, size_t columns, int64_t * lead, int64_t * between) {
  *lead = *between = 0;
  if (m->justified) {
    const GLAY_FlexAlign align = glay__align_read(gmark_css_computed_root(glay__block_style_of(l->box), l->data->props->justify_content));
    const GLAY_AlignAxis axis = {false, l->flow.direction == GMARK_CSS_DIRECTION_RTL ? -1 : 1, false};
    const int64_t n = (int64_t)(columns > m->count ? columns : m->count);
    const int64_t free = m->room - n * glay_unit_to_raw(m->width) - (n - 1) * m->gap;
    if (!glay__align_gutters(align.kind, free, n, lead, between)) {
      *lead = glay__align_shift(&align, &axis, free);
    }
  }
}

/* The next column is told what is round its place, and where the line grid is from there: both go on from the box the columns are in. */
static GLAY_Result column_tell(const GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const uint64_t most = glay_step_limits(step)->max_columns;
  const size_t k = (uint64_t)m->feed.count < most ? m->feed.count : (size_t)most - 1;
  GLAY_LogicalRect rect = {columns_origin(l), {m->width, m->limited ? m->height : glay_unit_zero()}};
  int64_t lead, between;
  for (size_t i = k; i < m->feed.count; i++) {
    rect.offset.block_offset = glay_unit_add(rect.offset.block_offset,
        glay_fragment_size_in(glay_layout_result_fragment(m->feed.held[i]), &l->flow).block_size, &l->clamped);
  }
  l->child_space.line_grid = glay__line_grid_in(l, rect.offset.block_offset);
  glay__wrap_unref(m->wrap);
  m->wrap = NULL;
  if (!glay__block_wraps(l)) {
    return GLAY_OK;
  }
  columns_spread(l, m, 0, &lead, &between);
  rect.offset.inline_offset = glay_unit_add(rect.offset.inline_offset, glay_unit_from_raw(column_start(m, k) + (int64_t)k * between + lead, &l->clamped), &l->clamped);
  const GLAY_Result r = glay__block_wrap_into(l, l->column_flow, glay__block_wrap_moved(l, glay__block_wrap_context(l)), &rect, &m->wrap, error);
  l->child_space.wrap = m->wrap;
  return r;
}

static GLAY_Result column_ask(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_BreakToken * from = glay__feed_token(&m->feed);
  GLAY_Result r;
  glay__child_space(&l->flow, m->width, &l->child_percent_block, &l->child_available_block, m->width, space->environment, &l->scrollport,
      &l->child_space);
  if ((m->finding || m->limited) &&
      (r = glay__feed_enter(&m->feed, &l->child_space, glay__multicol_on(l->data->props, glay__block_style_of(l->box)) ? GLAY_FRAGMENTATION_COLUMN : GLAY_FRAGMENTATION_REGION, m->height, m->finding || takes_rest(step, m),
           (uint8_t)(space->fragmentainer.enclosing | GLAY_FRAGMENTATION_BIT(space->fragmentainer.kind)), glay_step_limits(step), error)) != GLAY_OK) {
    return r;
  }
  if (m->discards && (m->finding || m->limited)) {
    const bool last = (uint64_t)m->feed.count + 1 == m->count, marked = m->marked && last;
    l->child_space.fragmentainer.discards = last;
    l->child_space.line_clamp.active = l->child_space.line_clamp.breaks = true;
    l->child_space.line_clamp.lines = marked ? m->marked_line : m->lines;
    l->child_space.line_clamp.ellipsis = marked;
    l->child_space.line_clamp.keeps = marked && m->marked_line < m->lines;
  }
  if ((r = column_tell(step, l, m, error)) != GLAY_OK) {
    return r;
  }
  *glay_step_state(step) = GLAY_MULTICOL_ASKED;
  if (from) {
    glay_step_resume(step, l->column_flow, &l->child_space, from);
  }
  else {
    glay_step_layout(step, l->column_flow, &l->child_space);
  }
  return GLAY_OK;
}

/* A fragment of the flow was laid out: it is held, or is to be asked for again. */
static GLAY_Result column_take(BlockLocal * l, GLAY_Multicol * m, const GLAY_LayoutResult * res, GLAY_Error * error) {
  bool again;
  GLAY_Result r;
  glay__block_absorb(l, glay_layout_result_deps(res));
  if ((r = glay__feed_take(&m->feed, res, l->allocator, &again, error)) != GLAY_OK || again) {
    const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
    if (again && o->avoided) {
      /* The column breaks at a better place, before what would have had room but for the break that something avoids. */
      const int64_t more = o->has_shortage ? glay_unit_to_raw(o->shortage) : 0;
      m->passed_avoided = true;
      m->passed_short = more && (!m->passed_short || more < m->passed_short) ? more : m->passed_short;
    }
    return r;
  }
  return GLAY_OK;
}

/* The columns are to be so high as `balance` has it, which is tried first unless `known`; no higher than the container lets them be, where
   that is what it comes to and content is left over, for columns past the used count. */
static void balance_try(BlockLocal * l, GLAY_Multicol * m, bool known) {
  m->trying = !known;
  m->passed_avoided = false;
  m->passed_short = 0;
  m->height = glay_unit_from_raw(m->balance.height, &l->clamped);
  if (m->capped && glay_unit_cmp(m->height, m->most) >= 0) {
    m->height = m->most;
    m->trying = false;
  }
  m->limited = true;
  glay__feed_drop(&m->feed);
}

/* The content is laid out in columns without an end, one for each piece of it between two forced breaks. */
static GLAY_Result balance_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const uint64_t most = glay_step_limits(step)->max_columns;
  int64_t * reach = (int64_t *)a->malloc_fn(a->ctx, m->feed.count * sizeof *reach);
  int64_t beside = 0;
  size_t pieces = 0;
  GLAY_Unit unbreakable = glay_unit_zero();
  GLAY_Result r = reach ? GLAY_OK : multicol_oom(error);
  for (size_t i = 0; r == GLAY_OK && i < m->feed.count; i++) {
    GLAY_Unit one;
    /* What is positioned in the columns is content that they are to hold, in both browsers; the text does not say. */
    r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), true, &one, error);
    reach[i] = r == GLAY_OK ? glay_unit_to_raw(one) : 0;
    if (i && glay_break_token_positioned(glay_fragment_break_token(glay_layout_result_fragment(m->feed.held[i - 1])))) {
      /* The flow has ended: this is beside it, in columns that it may need too, so it is no piece to share out. */
      beside = beside > reach[i] ? beside : reach[i];
    }
    else {
      pieces++;
    }
    unbreakable = glay_unit_max_of(unbreakable, glay_layout_result_outputs(m->feed.held[i])->tallest_unbreakable);
  }
  if (r == GLAY_OK) {
    const bool open = glay__balance_begin(&m->balance, reach, pieces, m->count < most ? m->count : most, glay_unit_to_raw(unbreakable));
    if (beside > m->balance.whole) {
      m->balance.whole = beside;
      if (!open) {
        m->balance.height = m->balance.least = beside;
      }
    }
    m->finding = false;
    balance_try(l, m, !open);
  }
  a->free_fn(a->ctx, reach);
  return r;
}

/* A column was laid out at a height that is tried. `*again`: the content starts anew, at another or for good. */
static GLAY_Result balance_judge(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, bool * again, GLAY_Error * error) {
  const uint64_t most = glay_step_limits(step)->max_columns, columns = m->count < most ? m->count : most;
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(m->feed.held[m->feed.count - 1]);
  const bool open = glay__feed_token(&m->feed) != NULL;
  /* "while honoring forced breaks, 'widows' and 'orphans', and other properties": but `widows` that cannot be met beside `orphans` makes no
     column higher in either browser. Nor does it where the first column ends and it has no room in one so low; past that it does in
     Chromium. */
  const bool avoided = open && o->avoided;
  const bool bad = open && (o->break_appeal < GLAY_BREAK_APPEAL_WIDOWS || avoided || (m->feed.count > 1 && o->few_widows));
  const bool tall = glay_unit_cmp(o->tallest_unbreakable, m->height) > 0; /* (a table's or a flex container's row was not asked before) */
  bool trims = false;
  *again = false;
  if (open && !bad && !tall && (uint64_t)m->feed.count < columns) {
    return GLAY_OK;
  }
  if (!open && !tall) {
    int64_t lower = 0;
    for (size_t i = 0; i < m->feed.count; i++) {
      const GLAY_LayoutOutputs * of = glay_layout_result_outputs(m->feed.held[i]);
      trims = trims || of->trims_breaks;
      lower = glay_unit_to_raw(of->tallest_unbreakable) > lower ? glay_unit_to_raw(of->tallest_unbreakable) : lower;
    }
    if (glay__balance_fits(&m->balance, trims ? lower : INT64_MAX)) {
      m->trying = false;
      return GLAY_OK;
    }
    balance_try(l, m, false);
  }
  else {
    GLAY_BalanceLack lack = {.shortage = m->passed_short, .tallest = glay_unit_to_raw(o->tallest_unbreakable), .avoided = m->passed_avoided || avoided};
    for (size_t i = 0; i < m->feed.count; i++) {
      const GLAY_LayoutOutputs * of = glay_layout_result_outputs(m->feed.held[i]);
      const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(m->feed.held[i]));
      if (of->has_shortage && (!lack.shortage || glay_unit_to_raw(of->shortage) < lack.shortage)) {
        lack.shortage = glay_unit_to_raw(of->shortage);
      }
      lack.anywhere = lack.anywhere || of->cut_anywhere || (!of->has_shortage && t && glay_break_token_cause(t) != GLAY_BREAK_CAUSE_FORCED);
    }
    if (m->balance.tries >= glay_step_limits(step)->max_restarts) {
      return glay__block_fail(error, GLAY_ERR_LIMIT, "Columns were balanced more often than the restart limit", "max_restarts");
    }
    balance_try(l, m, glay__balance_fails(&m->balance, &lack));
  }
  *again = true;
  return GLAY_OK;
}

/* The gaps between the `columns`, as high as those are. */
static GLAY_Result columns_gaps(BlockLocal * l, const GLAY_Multicol * m, size_t columns, GLAY_LogicalOffset origin, int64_t lead, int64_t between,
    GLAY_Unit high, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  const GLAY_GapSpan along = {origin.block_offset, glay_unit_add(origin.block_offset, high, &l->clamped)};
  GLAY_FragmentGaps * gaps = NULL;
  GLAY_GapSpan * spans = NULL;
  GLAY_Result r;
  if (columns > 1 && !(spans = (GLAY_GapSpan *)a->malloc_fn(a->ctx, (columns - 1) * sizeof *spans))) {
    return multicol_oom(error);
  }
  for (size_t k = 0; k + 1 < columns; k++) {
    const int64_t end = column_start(m, k) + (int64_t)k * between + lead + glay_unit_to_raw(m->width);
    const int64_t start = column_start(m, k + 1) + (int64_t)(k + 1) * between + lead;
    spans[k].start = glay_unit_add(origin.inline_offset, glay_unit_from_raw(end, &l->clamped), &l->clamped);
    spans[k].end = glay_unit_add(origin.inline_offset, glay_unit_from_raw(start, &l->clamped), &l->clamped);
  }
  if ((r = glay__gaps_columns(a, spans, columns ? columns - 1 : 0, along, &gaps, error)) == GLAY_OK) {
    glay__fragment_builder_set_gaps(l->builder, gaps);
  }
  a->free_fn(a->ctx, spans);
  return r;
}

/* All fragments are there: put them side by side. */
static GLAY_Result columns_place(GLAY_ModeStep * step, BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const uint64_t most = glay_step_limits(step)->max_columns;
  const size_t columns = (uint64_t)m->feed.count < most ? m->feed.count : (size_t)most;
  const GLAY_Unit zero = glay_unit_zero();
  const GLAY_LogicalOffset origin = columns_origin(l);
  GLAY_Unit high = zero, stacked = zero;
  int64_t lead, between;
  GLAY_Result r;
  columns_spread(l, m, columns, &lead, &between);
  if (glay__block_wraps(l) && m->justified && columns > m->count) {
    /* Those past the used count move the others, which were told of a place without them. */
    int64_t was[2];
    columns_spread(l, m, 0, &was[0], &was[1]);
    if ((was[0] != lead || was[1] != between) &&
        (r = glay__block_refusal_add(l->allocator, l, l->box, "columns that move in a wrapping context", "7.Z9", error)) != GLAY_OK) {
      return r;
    }
  }
  l->child = l->column_flow;
  l->child_used_start = l->child_used_end = l->child_margin_start = l->child_margin_end = zero;
  for (size_t i = 0; i < m->feed.count; i++) {
    const GLAY_LayoutResult * res = m->feed.held[i];
    const GLAY_Fragment * f = glay_layout_result_fragment(res);
    const GLAY_LogicalSize size = glay_fragment_size_in(f, &l->flow);
    const GLAY_Baselines lines = glay_fragment_baselines(f);
    const GLAY_BaselineSource source = glay__fragment_baseline_source(f);
    const size_t k = i < columns ? i : columns - 1; /* what forced breaks divide in the last column there may be is one under another */
    GLAY_LogicalOffset at = origin;
    at.inline_offset = glay_unit_add(at.inline_offset, glay_unit_from_raw(column_start(m, k) + (int64_t)k * between + lead, &l->clamped), &l->clamped);
    if (i < columns) {
      stacked = zero;
    }
    at.block_offset = glay_unit_add(at.block_offset, stacked, &l->clamped);
    stacked = glay_unit_add(stacked, size.block_size, &l->clamped);
    high = glay_unit_max_of(high, stacked);
    l->clamped = l->clamped || glay_layout_result_clamped(res);
    if ((r = glay__block_refusals_take(l->allocator, l, res, error)) != GLAY_OK ||
        (r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(f), at, error)) != GLAY_OK ||
        (r = glay__block_record_used(l, glay__fragment_builder_child_count(l->builder) - 1, false, false, error)) != GLAY_OK ||
        (r = glay__block_oof_from_child(l, res, error)) != GLAY_OK) {
      return r;
    }
    glay__block_inflow_reach(l, glay_unit_add(at.inline_offset, size.inline_size, &l->clamped), glay_unit_add(at.block_offset, size.block_size, &l->clamped));
    /* CSS Box Alignment 3, 9.1: the highest first baseline of the columns, and the lowest last one. */
    if (lines.has_first) {
      const GLAY_Unit first = glay_unit_add(at.block_offset, lines.first, &l->clamped);
      if (!l->baselines.has_first || glay_unit_cmp(first, l->baselines.first) < 0) {
        l->baselines.has_first = true;
        l->baselines.first = first;
        l->baseline_source.first = source.first;
      }
    }
    if (lines.has_last) {
      const GLAY_Unit last = glay_unit_add(at.block_offset, lines.last, &l->clamped);
      if (!l->baselines.has_last || glay_unit_cmp(last, l->baselines.last) > 0) {
        l->baselines.has_last = true;
        l->baselines.last = last;
        l->baseline_source.last = source.last;
      }
    }
  }
  if (m->balanced) {
    high = glay_unit_max_of(high, m->height); /* what margins and gaps lost at the breaks is left at the end of the columns */
  }
  else if (glay__multicol_on(l->data->props, style)) {
    /* "Out-of-flow descendants of a multi-column container do affect ... the block-size of the multi-column container", and what
       overflows a box in the columns does in both browsers. */
    for (size_t i = 0; i < m->feed.count; i++) {
      GLAY_Unit reach;
      if ((r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), true, &reach, error)) != GLAY_OK) {
        return r;
      }
      high = glay_unit_max_of(high, m->limited ? glay_unit_min_of(reach, m->height) : reach);
    }
  }
  l->child = NULL;
  l->columns_used = glay__multicol_on(l->data->props, style) ? m->count : 0;
  l->pos = high;
  l->placed = true;
  l->leading = false;
  if (glay__gaps_wanted(l->data->props, style)) {
    return columns_gaps(l, m, columns, origin, lead, between, l->content_block.kind == GLAY_SIZE_DEFINITE && !l->cell ? l->content_block.value : high, error);
  }
  return GLAY_OK;
}

/* The flow has ended: what begins in an earlier column than knew of it is laid out from that one on. */
static GLAY_Result placed_again(BlockLocal * l, GLAY_Multicol * m, GLAY_Error * error) {
  size_t from;
  const GLAY_Result r = glay__feed_placed(&m->feed, l->allocator, &from, error);
  if (r == GLAY_OK) {
    glay__feed_keep(&m->feed, from);
  }
  return r;
}

GLAY_Result glay__multicol_content(GLAY_ModeStep * step, BlockLocal * l, bool * asked, GLAY_Error * error) {
  const GLAY_Allocator * a = l->allocator;
  GLAY_Multicol * m = l->multicol;
  GLAY_Result r;
  if (!m) {
    if (!(m = l->multicol = (GLAY_Multicol *)a->calloc_fn(a->ctx, 1, sizeof *m))) {
      return multicol_oom(error);
    }
  }
  else if ((r = column_take(l, m, glay_step_child_layout(step), error)) != GLAY_OK) {
    return r;
  }
  if (!m->set) {
    if ((r = columns_find(l, m, error)) != GLAY_OK) {
      return r;
    }
    m->limited = glay__block_height_limit(l, &m->height);
    m->discards = glay__continue_discard(l->data->props, glay__block_style_of(l->box));
    m->lines = UINT32_MAX;
    if (m->discards && !glay__multicol_on(l->data->props, glay__block_style_of(l->box))) {
      /* ("'max-lines' has no effect when applied to multi-column containers".) */
      bool automatic;
      glay__max_lines(l->data->props, glay__block_style_of(l->box), &m->lines, &automatic);
      m->lines = m->lines ? m->lines : UINT32_MAX;
    }
    /* (`continue: discard` alone makes no columns, which `column-fill` is of.) */
    m->balanced = glay__multicol_on(l->data->props, glay__block_style_of(l->box)) &&
        !glay__is_keyword(gmark_css_computed_root(glay__block_style_of(l->box), l->data->props->column_fill), "auto");
    if (m->balanced) {
      m->capped = m->limited;
      m->most = m->height;
      m->limited = false;
      m->finding = true;
    }
    else if ((!m->limited || l->content_block.kind != GLAY_SIZE_DEFINITE) &&
        (m->lines != UINT32_MAX || glay__break_forces(l->data->props, &l->flow, false, l->column_flow))) {
      /* CSS Multi-column 1, 7: columns of an automatic height are as high as what is in them needs, and the forced breaks say what is. */
      m->finding = true;
    }
  }
  if (mark_wanted(l, m)) {
    m->marked = true;
    glay__feed_keep(&m->feed, m->feed.count - 1);
  }
  if (m->finding && flow_ended(m) && (r = placed_again(l, m, error)) != GLAY_OK) {
    return r; /* what is positioned counts */
  }
  if (m->balanced && m->finding && flow_ended(m)) {
    if ((r = balance_begin(step, l, m, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (m->trying && m->feed.count && !m->feed.again) {
    bool again;
    if ((r = balance_judge(step, l, m, &again, error)) != GLAY_OK) {
      return r;
    }
  }
  else if (m->finding && flow_ended(m)) {
    const bool columns = glay__multicol_on(l->data->props, glay__block_style_of(l->box)); /* (else a box with `continue: discard`) */
    for (size_t i = 0; i < m->feed.count; i++) {
      GLAY_Unit reach;
      if ((r = reach_of(l, glay_layout_result_fragment(m->feed.held[i]), columns, &reach, error)) != GLAY_OK) {
        return r;
      }
      m->tallest = glay_unit_max_of(m->tallest, reach);
    }
    if (m->limited && glay_unit_cmp(m->height, m->tallest) < 0) {
      m->marked = false; /* the content may end elsewhere */
    }
    m->height = m->limited ? glay_unit_min_of(m->height, m->tallest) : m->tallest;
    m->limited = true;
    m->finding = false;
    glay__feed_drop(&m->feed);
  }
  if (mark_wanted(l, m)) {
    m->marked = true;
    glay__feed_keep(&m->feed, m->feed.count - 1);
  }
  if (m->limited && !m->finding && flow_ended(m) && (r = placed_again(l, m, error)) != GLAY_OK) {
    return r;
  }
  if (!flow_ended(m)) {
    *asked = true;
    return column_ask(step, l, m, error);
  }
  if ((r = columns_place(step, l, m, error)) == GLAY_OK) {
    glay__multicol_free(a, m);
    l->multicol = NULL;
  }
  return r;
}

/* ---- the measure ---- */

GLAY_Result glay__multicol_sizes(BlockLocal * l, GLAY_Error * error) {
  /* Neither draft says what these are (CSS Multi-column 1 leaves it to CSS Sizing 3, which leaves it open): what both pinned browsers do. */
  const GLAY_FlowProps * props = l->data->props;
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_Intrinsic own = l->acc;
  if (!glay__multicol_on(props, style)) {
    return GLAY_OK; /* "this content is taken into account": all of it (CSS Overflow 4, `continue: discard`) */
  }
  const uint64_t given = count_of(props, style);
  const int64_t count = given ? (int64_t)given : 1;
  GLAY_Unit gap, width;
  bool has;
  GLAY_Result r;
  if ((r = gap_of(props, style, NULL, &gap, &l->clamped, error)) != GLAY_OK ||
      (r = width_of(props, style, &has, &width, &l->clamped, error)) != GLAY_OK) {
    return r;
  }
  const int64_t gaps = (count - 1) * glay_unit_to_raw(gap);
  const int64_t least = glay_unit_to_raw(own.min_content), most = glay_unit_to_raw(glay_unit_max_of(own.max_content, width));
  const int64_t sums[2] = {least > (INT64_MAX - gaps) / count ? INT64_MAX : least * count + gaps, most > (INT64_MAX - gaps) / count ? INT64_MAX : most * count + gaps};
  l->acc.min_content = has ? glay_unit_min_of(width, own.min_content) : glay_unit_from_raw(sums[0], &l->clamped);
  l->acc.max_content = glay_unit_from_raw(sums[1], &l->clamped);
  return GLAY_OK;
}
