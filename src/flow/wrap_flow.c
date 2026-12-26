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
 * Exclusions (wrap_flow.h; design.md section 12, "Exclusions"; CSS Exclusions 1).
 *
 * A containing block that turns out to have one is laid out twice, as the processing model has it. First "without a wrapping context":
 * that gives each exclusion its place and size, which "are not re-processed". Then "all exclusion boxes in that wrapping context are removed
 * from the normal flow", and the rest is laid out around their areas; each exclusion stays where it was, its own content around those
 * painted over it.
 */

#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "region.h"
#include "wrap_flow.h"

#include <stdlib.h>
#include <string.h>

/* A stacking context an exclusion is in, below the containing block, or the exclusion itself. */
typedef struct GLAY_WrapLevel {
  const GLAY_Box * box;
  int32_t z;
  uint8_t layer;
} Level;

/* The root element, which all others are in; below the text of the containing block; with it; over it as positioned boxes of `z-index` 0 or auto are; over
   those; in the top layer. */
enum { LAYER_ROOT, LAYER_NEGATIVE, LAYER_FLOW, LAYER_ZERO, LAYER_POSITIVE, LAYER_TOP };

static GLAY_Result oom(GLAY_Error * error) {
  glay__error_set(error, GLAY_ERR_OOM, "Out of memory keeping what text wraps around", "wrap-flow");
  return GLAY_ERR_OOM;
}

static const GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(box);
}

bool glay__wrap_flow(const GLAY_FlowProps * props, const GLAY_Box * box, GLAY_ExclusionSide * side) {
  static const struct {
    const char * word;
    GLAY_ExclusionSide side;
  } sides[] = {{"both", GLAY_EXCLUSION_BOTH}, {"start", GLAY_EXCLUSION_INLINE_START}, {"end", GLAY_EXCLUSION_INLINE_END},
      {"minimum", GLAY_EXCLUSION_MINIMUM}, {"maximum", GLAY_EXCLUSION_MAXIMUM}, {"clear", GLAY_EXCLUSION_NEITHER}};
  const GLAY_TableBoxPart part = glay__box_table(box)->part;
  const GMARK_CSS_Value * v;
  if ((glay_box_anonymous(box) && part != GLAY_TABLE_BOX_WRAPPER) || glay__box_floats(box) ||
      (part != GLAY_TABLE_BOX_NONE && part != GLAY_TABLE_BOX_WRAPPER) || !style_of(box)) {
    return false;
  }
  v = gmark_css_computed_root(style_of(box), props->wrap_flow);
  for (size_t i = 0; v && i < sizeof sides / sizeof sides[0]; i++) {
    if (glay__is_keyword(v, sides[i].word)) {
      *side = sides[i].side;
      return true;
    }
  }
  return false;
}

bool glay__wrap_flow_set(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->wrap_flow);
  return v && !glay__is_keyword(v, "auto");
}

bool glay__wrap_through(const GLAY_FlowProps * props, const GLAY_Box * box) {
  const GLAY_TableBoxPart part = glay__box_table(box)->part;
  if (glay__box_replaced(box) || (!glay_box_first_child(box) && !glay__region_content(box))) {
    return false; /* (the content of a region is no child of its box) */
  }
  /* "Applies to: block-level elements": a table's wrapper has it from the table, and no part of one has it. */
  return (part != GLAY_TABLE_BOX_NONE && part != GLAY_TABLE_BOX_WRAPPER) || (glay_box_anonymous(box) && !glay__table_wrapper(box)) || !style_of(box) ||
      !glay__is_keyword(gmark_css_computed_root(style_of(box), props->wrap_through), "none");
}

/* Where the axes of a flow are: along its lines, from line-left, and down its blocks, each to the right and down the page. */
static void axes(GMARK_CSS_Writing_Mode mode, int along[2], int down[2]) {
  const bool vertical = mode != GMARK_CSS_WRITING_MODE_HORIZONTAL_TB;
  along[0] = !vertical;
  along[1] = !vertical ? 0 : mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR ? -1 : 1;
  down[0] = !vertical ? 0 : mode == GMARK_CSS_WRITING_MODE_VERTICAL_RL || mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_RL ? -1 : 1;
  down[1] = !vertical;
}

/* From the axes of `flow` to those of `box`. The root element's are those of its containing block, the principal writing mode, whatever its
   style says. */
static GLAY_WrapTurn turn_of(const GMARK_CSS_Flow * flow, const GLAY_Box * box) {
  const GLAY_Box * around = glay_box_parent(box);
  const bool root = around && (!glay_box_parent(around) || glay__box_principal(box)) && (glay__box_out_of_flow(box) == GLAY_IN_FLOW || glay__box_floats(box));
  const bool as_flow = root || (glay_box_anonymous(box) && !glay__table_wrapper(box));
  const GMARK_CSS_Computed_Style * style = as_flow ? NULL : style_of(box);
  int x0[2], y0[2], x1[2], y1[2];
  axes(flow->writing_mode, x0, y0);
  axes(style ? gmark_css_computed_flow(style).writing_mode : flow->writing_mode, x1, y1);
  const GLAY_WrapTurn t = {x0[0] * x1[0] + x0[1] * x1[1], y0[0] * x1[0] + y0[1] * x1[1], x0[0] * y1[0] + x0[1] * y1[1], y0[0] * y1[0] + y0[1] * y1[1]};
  return t;
}

GLAY_Result glay__wrap_into(const GLAY_Allocator * a, const GLAY_FlowProps * props, const GLAY_ContextFrame * frame, const GMARK_CSS_Flow * flow,
    const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LogicalRect * rect, GLAY_WrapContext ** out, bool * clamped, GLAY_Error * error) {
  GLAY_LogicalRect at;
  GLAY_WrapTurn turn;
  GLAY_Result r;
  *out = NULL;
  if (!wrap || !glay__wrap_through(props, box)) {
    return GLAY_OK;
  }
  at = glay__context_from_box(frame, *rect, clamped);
  turn = turn_of(flow, box);
  if (turn.xx == 1 && turn.yy == 1) {
    r = glay__wrap_from(a, wrap, at.offset, out, error);
  }
  else {
    if (turn.xx + turn.yx < 0) {
      at.offset.inline_offset = glay_unit_add(at.offset.inline_offset, at.size.inline_size, clamped);
    }
    if (turn.xy + turn.yy < 0) {
      at.offset.block_offset = glay_unit_add(at.offset.block_offset, at.size.block_size, clamped);
    }
    r = glay__wrap_turn(a, wrap, &turn, at.offset, out, error);
  }
  if (r == GLAY_OK && glay_unit_cmp(glay__wrap_end(*out), glay_unit_zero()) <= 0) {
    glay__wrap_unref(*out); /* all of it is before the box, wherever that is */
    *out = NULL;
  }
  return r;
}

GLAY_Unit glay__wrap_block_size(const GMARK_CSS_Flow * flow, const GLAY_Box * box, GLAY_LogicalSize size) {
  return turn_of(flow, box).xy ? size.inline_size : size.block_size;
}

/* ---- the set ---- */

static bool room_for(const GLAY_Allocator * a, void ** list, size_t * cap, size_t count, size_t size) {
  size_t grown = *cap ? *cap : 4;
  void * bigger;
  if (count < *cap) {
    return true;
  }
  while (grown <= count) {
    if (grown > SIZE_MAX / 2 / size) {
      return false;
    }
    grown *= 2;
  }
  if (!(bigger = a->realloc_fn(a->ctx, *list, grown * size))) {
    return false;
  }
  *list = bigger;
  *cap = grown;
  return true;
}

GLAY_Result glay__wrap_set_note(const GLAY_Allocator * a, const GLAY_FlowProps * props, GLAY_WrapSet * set, const GLAY_Box * box,
    const GLAY_Box * within, const GLAY_LayoutResult * res, size_t child, GLAY_Error * error) {
  GLAY_ExclusionSide side;
  GLAY_WrapItem * it;
  void * list = set->item;
  if (!glay__wrap_flow(props, box, &side)) {
    return GLAY_OK;
  }
  if (!room_for(a, &list, &set->cap, set->count, sizeof *set->item)) {
    return oom(error);
  }
  set->a = a;
  set->item = (GLAY_WrapItem *)list;
  it = &set->item[set->count++];
  memset(it, 0, sizeof *it);
  it->box = box;
  it->res = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(res));
  it->child = child;
  it->placed = SIZE_MAX;
  it->side = side;
  it->within = within;
  return GLAY_OK;
}

void glay__wrap_set_free(GLAY_WrapSet * set) {
  if (set->a) {
    for (size_t i = 0; i < set->count; i++) {
      glay_layout_result_unref(set->item[i].res);
      glay__wrap_shape_unref(set->item[i].area);
      set->a->free_fn(set->a->ctx, set->item[i].level);
    }
    set->a->free_fn(set->a->ctx, set->item);
    set->a->free_fn(set->a->ctx, set->by_box);
    glay_fragment_builder_discard(set->from);
  }
  memset(set, 0, sizeof *set);
}

/* ---- painting order ---- */

/* How `box` is painted in the stacking context round it. */
static Level level_of(const GLAY_FlowProps * props, const GLAY_Box * box, bool * context) {
  Level l;
  bool set = false;
  const GLAY_Position position = glay__box_position(props, box);
  const bool item = position == GLAY_POSITION_STATIC && glay_box_parent(box) && glay__box_flex_container(glay_box_parent(box));
  const bool effects = glay__paint_stacks(props, box);
  memset(&l, 0, sizeof l);
  l.box = box;
  if (position != GLAY_POSITION_STATIC || item) {
    l.z = glay__paint_z(props, box, &set);
  }
  *context = set || effects || position == GLAY_POSITION_FIXED || position == GLAY_POSITION_STICKY;
  l.layer = l.z < 0 ? LAYER_NEGATIVE : l.z > 0 ? LAYER_POSITIVE : *context || position != GLAY_POSITION_STATIC ? LAYER_ZERO : LAYER_FLOW;
  if (glay_box_parent(box) && !glay_box_parent(glay_box_parent(box)) && glay_box_first_child(glay_box_parent(box)) != box) {
    l.layer = LAYER_TOP; /* (beside the root element's box) */
    l.z = 0;
    *context = true;
  }
  else if (glay_box_parent(box) && !glay_box_parent(glay_box_parent(box))) {
    l.layer = LAYER_ROOT;
  }
  return l;
}

/* The levels of an exclusion, from the outermost stacking context in the containing block to itself. */
static GLAY_Result levels_find(GLAY_WrapSet * set, GLAY_WrapItem * it, const GLAY_WrapHolder * holder, GLAY_Error * error) {
  size_t cap = 0;
  bool context;
  for (const GLAY_Box * b = it->box; b && b != holder->box; b = glay_box_parent(b)) {
    void * list = it->level;
    Level l;
    if (b != it->box && (glay_box_anonymous(b) || !style_of(b))) {
      continue;
    }
    l = level_of(holder->props, b, &context);
    if (b != it->box && !context) {
      continue;
    }
    if (!room_for(set->a, &list, &cap, it->levels, sizeof *it->level)) {
      return oom(error);
    }
    it->level = (Level *)list;
    it->level[it->levels++] = l;
  }
  for (size_t i = 0; i < it->levels / 2; i++) {
    const Level l = it->level[i];
    it->level[i] = it->level[it->levels - 1 - i];
    it->level[it->levels - 1 - i] = l;
  }
  return GLAY_OK;
}

static int by_paint(const void * x, const void * y) {
  const GLAY_WrapItem * a = (const GLAY_WrapItem *)x;
  const GLAY_WrapItem * b = (const GLAY_WrapItem *)y;
  for (size_t i = 0; i < a->levels && i < b->levels; i++) {
    const Level * p = &a->level[i];
    const Level * q = &b->level[i];
    if (p->box == q->box) {
      continue;
    }
    if (p->layer != q->layer) {
      return p->layer < q->layer ? -1 : 1;
    }
    if (p->z != q->z) {
      return p->z < q->z ? -1 : 1;
    }
    break;
  }
  return a->rank < b->rank ? -1 : a->rank > b->rank;
}

typedef struct GLAY_WrapKey {
  const GLAY_Box * box;
  size_t i;
} Keyed;

static int by_address(const void * x, const void * y) {
  const Keyed * a = (const Keyed *)x;
  const Keyed * b = (const Keyed *)y;
  return a->box < b->box ? -1 : a->box > b->box;
}

static int by_number(const void * x, const void * y) {
  const Keyed * a = (const Keyed *)x;
  const Keyed * b = (const Keyed *)y;
  return a->i < b->i ? -1 : a->i > b->i;
}

static size_t keyed_find(const Keyed * k, size_t count, const GLAY_Box * box) {
  size_t lo = 0, hi = count;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (k[mid].box < box) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return lo < count && k[lo].box == box ? k[lo].i : SIZE_MAX;
}

/* The place of each in the order of the tree; among a flex or grid container's items, in that of their `order`, which their places among
   the children of the fragment are in. */
static GLAY_Result rank_find(GLAY_WrapSet * set, const GLAY_Box * holder, GLAY_Error * error) {
  Keyed * k;
  size_t left = set->count, n = 0;
  if (!set->count || !(k = (Keyed *)set->a->calloc_fn(set->a->ctx, set->count, sizeof *k))) {
    return set->count ? oom(error) : GLAY_OK;
  }
  for (size_t i = 0; i < set->count; i++) {
    k[i].box = set->item[i].box;
    k[i].i = i;
  }
  qsort(k, set->count, sizeof *k, by_address);
  for (const GLAY_Box * b = holder; b && left;) {
    const size_t i = keyed_find(k, set->count, b);
    if (i != SIZE_MAX) {
      set->item[i].rank = n++;
      left--;
    }
    if (glay_box_first_child(b)) {
      b = glay_box_first_child(b);
      continue;
    }
    while (b && b != holder && !glay_box_next_sibling(b)) {
      b = glay_box_parent(b);
    }
    b = !b || (b == holder && glay_box_parent(b)) ? NULL : glay_box_next_sibling(b);
  }
  if (glay__box_flex_container(holder)) {
    /* The ranks its items in flow have among them, given out again in the order of their places. Exclusions nested in one of them are
       absolutely positioned ones, a layer over it. */
    size_t in_flow = 0, next = 0;
    for (size_t i = 0; i < set->count; i++) {
      if (glay__box_out_of_flow(set->item[i].box) == GLAY_IN_FLOW) {
        k[in_flow++].i = set->item[i].rank;
      }
    }
    qsort(k, in_flow, sizeof *k, by_number);
    for (size_t i = 0; i < set->count; i++) {
      if (glay__box_out_of_flow(set->item[i].box) == GLAY_IN_FLOW) {
        set->item[i].rank = k[next++].i;
      }
    }
  }
  set->a->free_fn(set->a->ctx, k);
  return GLAY_OK;
}

/* ---- the areas ---- */

static GLAY_Result area_find(GLAY_WrapSet * set, GLAY_WrapItem * it, const GLAY_WrapHolder * holder, const GLAY_Box ** lacks,
    GLAY_Error * error) {
  const GLAY_ShapeProps * props = &holder->props->shape;
  const GMARK_CSS_Computed_Style * style = style_of(it->box);
  GLAY_WrapWork work = {0, holder->limits->max_shape_steps};
  GLAY_ShapeKind kind = glay__shape_kind(props, style);
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->shape_outside);
  const GLAY_Edges none = {0};
  const GLAY_FloatShapeAsk ask = {set->a, holder->props, holder->tree, holder->limits->max_shape_pixels, it->box, style,
      glay_layout_result_fragment(it->res), &none, &holder->flow, holder->cb_inline};
  GLAY_ShapeEdges edges;
  GLAY_ShapeBox b, bare;
  double margin = 0;
  bool shaped = false;
  GLAY_Result r = glay__float_shape_box(&ask, &b, holder->clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  memset(&edges, 0, sizeof edges);
  glay__fragment_builder_child_margins(set->from, it->child, b.margin);
  bare = b;
  memset(bare.border, 0, sizeof bare.border);
  memset(bare.padding, 0, sizeof bare.padding);
  memset(bare.gutter, 0, sizeof bare.gutter);
  it->inset = glay__shape_content(&bare, holder->clamped).offset;
  if (kind == GLAY_SHAPE_GEOMETRY) {
    r = glay__shape_edges(set->a, props, style, &b, v, false, &edges, holder->clamped, error);
    shaped = r == GLAY_OK && !edges.none;
  }
  else if (kind == GLAY_SHAPE_IMAGE) {
    const uint8_t * alpha = NULL;
    uint32_t width = 0, height = 0;
    size_t stride = 0;
    bool valid = true;
    if (!holder->tree || !glay_styled_tree_has(holder->tree, GLAY_STYLED_CB_IMAGE_ALPHA)) {
      *lacks = it->box;
    }
    else if (!glay__shape_image_size(&b, holder->limits->max_shape_pixels, &width, &height)) {
      return GLAY_OK; /* nothing is drawn, and nothing kept out of */
    }
    else if ((r = holder->tree->image_alpha(holder->tree->user, (GLAY_Node)glay_box_node(it->box), glay_box_pseudo(it->box), glay__value_single(v),
                  width, height, &alpha, &stride, &valid, error)) == GLAY_OK && valid) {
      GLAY_ShapePixels pixels;
      if (!alpha || stride < width) {
        glay__error_set(error, GLAY_ERR_INVALID, "The caller's image_alpha gave no alpha, or rows shorter than their width", "image_alpha");
        return GLAY_ERR_INVALID;
      }
      glay__shape_pixels(props, style, &b, alpha, width, height, stride, &pixels);
      r = glay__wrap_pixels(set->a, &pixels, &edges, error);
      shaped = r == GLAY_OK;
    }
  }
  if (r == GLAY_OK && shaped) {
    r = glay__shape_margin(props, style, holder->cb_inline, &margin, holder->clamped, error);
  }
  if (r == GLAY_OK && !shaped) {
    /* "The exclusion area is equivalent to the border box for an exclusion box." */
    const double x = glay_unit_to_px(it->inset.inline_offset), y = glay_unit_to_px(it->inset.block_offset);
    const double x1 = x + glay_unit_to_px(it->rect.size.inline_size), y1 = y + glay_unit_to_px(it->rect.size.block_size);
    set->a->free_fn(set->a->ctx, edges.edge);
    memset(&edges, 0, sizeof edges);
    if (!(x1 > x) || !(y1 > y)) {
      return GLAY_OK;
    }
    if (!(edges.edge = (GLAY_ShapeEdge *)set->a->calloc_fn(set->a->ctx, 4, sizeof *edges.edge))) {
      return oom(error);
    }
    edges.count = 4;
    edges.edge[0] = (GLAY_ShapeEdge){x, y, x1, y, false};
    edges.edge[1] = (GLAY_ShapeEdge){x1, y, x1, y1, false};
    edges.edge[2] = (GLAY_ShapeEdge){x, y1, x1, y1, true};
    edges.edge[3] = (GLAY_ShapeEdge){x, y, x, y1, true};
  }
  if (r == GLAY_OK) {
    r = glay__wrap_shape_create(set->a, &edges, margin, 0, &work, &it->area, error);
  }
  set->a->free_fn(set->a->ctx, edges.edge);
  return r;
}

GLAY_Result glay__wrap_set_ready(GLAY_WrapSet * set, const GLAY_WrapHolder * holder, GLAY_FragmentBuilder ** builder, const GLAY_Box ** lacks,
    GLAY_Error * error) {
  Keyed * k;
  GLAY_Result r;
  *lacks = NULL;
  set->from = *builder;
  *builder = NULL;
  if ((uint64_t)set->count > holder->limits->max_floats) {
    glay__error_set(error, GLAY_ERR_LIMIT, "A containing block has more exclusions than the limit on floats", "max_floats");
    return GLAY_ERR_LIMIT;
  }
  for (size_t i = 0; i < set->count; i++) {
    GLAY_WrapItem * it = &set->item[i];
    it->rect.size = glay_fragment_size_in(glay__fragment_builder_child(set->from, it->child, &it->rect.offset), &holder->flow);
    if ((r = area_find(set, it, holder, lacks, error)) != GLAY_OK || (r = levels_find(set, it, holder, error)) != GLAY_OK) {
      return r;
    }
  }
  if ((r = rank_find(set, holder->box, error)) != GLAY_OK) {
    return r;
  }
  qsort(set->item, set->count, sizeof *set->item, by_paint);
  if (!(k = (Keyed *)set->a->calloc_fn(set->a->ctx, set->count + 1, sizeof *k))) {
    return oom(error);
  }
  for (size_t i = 0; i < set->count; i++) {
    k[i].box = set->item[i].box;
    k[i].i = i;
  }
  qsort(k, set->count, sizeof *k, by_address);
  set->by_box = k;
  return GLAY_OK;
}

GLAY_WrapItem * glay__wrap_set_find(const GLAY_WrapSet * set, const GLAY_Box * box) {
  const size_t i = set && set->by_box ? keyed_find(set->by_box, set->count, box) : SIZE_MAX;
  return i == SIZE_MAX ? NULL : &set->item[i];
}

static bool positioned(const GLAY_Box * box) {
  const GLAY_OutOfFlowBox kind = glay__box_out_of_flow(box);
  return kind != GLAY_IN_FLOW && kind != GLAY_OOF_FLOAT;
}

void glay__wrap_set_have(const GLAY_WrapSet * set, GLAY_OofList * list, size_t from) {
  for (size_t i = from; i < list->count; i++) {
    const GLAY_Box * box = list->items[i].box;
    list->items[i].done = list->items[i].done || (glay__wrap_set_find(set, box) && !(set->fragmented && positioned(box)));
  }
}

GLAY_Unit glay__wrap_set_passed(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_Box * box) {
  return !set->fragmented || (set->pages && glay__box_position(props, box) == GLAY_POSITION_FIXED) ? glay_unit_zero() : set->passed;
}

bool glay__wrap_set_moved(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_Box * box, const GLAY_Fragment * f,
    GLAY_LogicalOffset at) {
  const GLAY_WrapItem * it = set->fragmented && positioned(box) ? glay__wrap_set_find(set, box) : NULL;
  return it && glay_fragment_part(f) == GLAY_FRAGMENT_FIRST &&
      (glay_unit_cmp(at.inline_offset, it->rect.offset.inline_offset) != 0 ||
          glay_unit_cmp(at.block_offset, glay_unit_sub(it->rect.offset.block_offset, glay__wrap_set_passed(props, set, box), NULL)) != 0);
}

GLAY_WrapContext * glay__wrap_set_over(const GLAY_WrapSet * set, GLAY_WrapContext * wrap, size_t i) {
  size_t links = 0;
  for (size_t k = 0; k <= i && k < set->count; k++) {
    links += set->item[k].area != NULL; /* (one with no area has no link) */
  }
  return glay__wrap_outer(wrap, links);
}

GLAY_Result glay__wrap_set_context(const GLAY_FlowProps * props, const GLAY_WrapSet * set, const GLAY_ContextFrame * frame, GLAY_WrapContext * outer,
    GLAY_WrapContext ** out, GLAY_Error * error) {
  GLAY_WrapContext * made = glay__wrap_ref(outer);
  *out = NULL;
  for (size_t i = set->count; i-- > 0;) {
    const GLAY_WrapItem * it = &set->item[i];
    GLAY_WrapContext * next = NULL;
    GLAY_LogicalRect rect = it->rect;
    GLAY_LogicalOffset at;
    GLAY_Result r;
    rect.offset.block_offset = glay_unit_sub(rect.offset.block_offset, glay__wrap_set_passed(props, set, it->box), NULL);
    at = glay__context_from_box(frame, rect, NULL).offset;
    if (!it->area) {
      continue; /* (of no width or height, it keeps nothing out) */
    }
    at.inline_offset = glay_unit_sub(at.inline_offset, it->inset.inline_offset, NULL);
    at.block_offset = glay_unit_sub(at.block_offset, it->inset.block_offset, NULL);
    r = glay__wrap_exclude(set->a, made, it->area, at, it->side, &next, error);
    glay__wrap_unref(made);
    if (r != GLAY_OK) {
      return r;
    }
    glay__wrap_within(next, it->within);
    made = next;
  }
  *out = made;
  return GLAY_OK;
}

GLAY_Result glay__wrap_set_copy(const GLAY_FlowProps * props, GLAY_WrapSet * set, size_t i, GLAY_FragmentBuilder * builder, GLAY_Error * error) {
  GLAY_WrapItem * it = &set->item[i];
  GLAY_Result r = glay__fragment_builder_copy_child(builder, set->from, it->child, error);
  if (r == GLAY_OK) {
    it->placed = glay__fragment_builder_child_count(builder) - 1;
    if (set->fragmented) {
      glay__fragment_builder_set_child_block_offset(builder, it->placed,
          glay_unit_sub(it->rect.offset.block_offset, glay__wrap_set_passed(props, set, it->box), NULL));
    }
  }
  return r;
}

GLAY_Result glay__wrap_set_place(GLAY_WrapSet * set, size_t i, GLAY_FragmentBuilder * builder, GLAY_Error * error) {
  return set->fragmented ? GLAY_OK : glay__wrap_set_copy(NULL, set, i, builder, error);
}

/* ---- what the others were told ---- */

const struct GLAY_WrapToldBox * glay__wrap_told_box(const GLAY_WrapTold * told, const GLAY_Box * box) {
  size_t lo = 0, hi = told ? told->count : 0;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    if (told->at[mid].box < box) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  return told && lo < told->count && told->at[lo].box == box ? &told->at[lo] : NULL;
}

GLAY_WrapContext * glay__wrap_told(const GLAY_WrapTold * told, const GLAY_Box * box) {
  const struct GLAY_WrapToldBox * at = glay__wrap_told_box(told, box);
  return at ? at->wrap : NULL;
}

void glay__wrap_items_tell(const GLAY_WrapItems * items, const GLAY_Box * box, GLAY_ConstraintSpace * space) {
  const struct GLAY_WrapToldBox * at = items ? glay__wrap_told_box(items->told, box) : NULL;
  space->wrap = at ? at->wrap : NULL;
  if (items) {
    space->line_grid = items->lines;
    if (at && items->lines.active) {
      space->line_grid.offset = at->line.line;
      space->line_grid.end = at->line.end;
    }
  }
}

GLAY_Result glay__wrap_told_add(const GLAY_Allocator * a, GLAY_WrapTold * told, const GLAY_Box * box, GLAY_WrapContext * wrap, const GLAY_LineTold * line,
    GLAY_Error * error) {
  void * list = told->at;
  if (!room_for(a, &list, &told->cap, told->count, sizeof *told->at)) {
    return oom(error);
  }
  told->at = (struct GLAY_WrapToldBox *)list;
  told->at[told->count].box = box;
  told->at[told->count].line = *line;
  told->at[told->count].order = told->count;
  told->at[told->count++].wrap = glay__wrap_ref(wrap);
  return GLAY_OK;
}

static int by_told(const void * x, const void * y) {
  const struct GLAY_WrapToldBox * a = (const struct GLAY_WrapToldBox *)x;
  const struct GLAY_WrapToldBox * b = (const struct GLAY_WrapToldBox *)y;
  return a->box < b->box ? -1 : a->box > b->box;
}

void glay__wrap_told_sort(GLAY_WrapTold * told) {
  if (told->count) {
    qsort(told->at, told->count, sizeof *told->at, by_told);
  }
}

bool glay__wrap_told_equal(const GLAY_WrapTold * a, const GLAY_WrapTold * b) {
  for (size_t i = 0; a->count == b->count && i < a->count; i++) {
    const struct GLAY_WrapToldBox * x = &a->at[i];
    const struct GLAY_WrapToldBox * y = &b->at[i];
    if (x->box != y->box || !glay__wrap_equal(x->wrap, y->wrap) || glay_unit_cmp(x->line.line, y->line.line) != 0 || glay_unit_cmp(x->line.end, y->line.end) != 0 ||
        glay_unit_cmp(x->line.next, y->line.next) != 0) {
      return false;
    }
  }
  return a->count == b->count;
}

void glay__wrap_told_free(const GLAY_Allocator * a, GLAY_WrapTold * told) {
  for (size_t i = 0; i < told->count; i++) {
    glay__wrap_unref(told->at[i].wrap);
  }
  a->free_fn(a->ctx, told->at);
  memset(told, 0, sizeof *told);
}

bool glay__wrap_items_skip(const GLAY_WrapItems * items, const GLAY_Box * box) {
  return glay__wrap_set_find(items->set, box) != NULL;
}
