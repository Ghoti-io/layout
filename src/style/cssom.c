/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

/* The object behind markup's layout interface (cssom.h), and what it keeps of a layout: by element and pseudo-element,
   what its principal box was placed with, and the scroll containers above it. A box pointer is read only while this is
   made: after, the context may free its boxes. */

#include "../core/error_internal.h"
#include "cssom_internal.h"
#include <ghoti.io/layout/markup_tree.h>
#include <ghoti.io/markup/css/css_selector.h>

#include <stddef.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static GLAY_Result oom(GLAY_Error * error) {
  return fail(error, GLAY_ERR_OOM, "Out of memory keeping a layout for the CSSOM", NULL);
}

/* `items`, of `size` bytes each, grown so that it holds one more than `count`: where it is now, or NULL (the old one
   stands). */
static void * room(const GLAY_Allocator * a, void * items, size_t * cap, size_t count, size_t size) {
  size_t next;
  void * grown;
  if (count < *cap) {
    return items;
  }
  next = *cap ? *cap * 2 : 64;
  if (next > SIZE_MAX / size || !(grown = a->realloc_fn(a->ctx, items, next * size))) {
    return NULL;
  }
  *cap = next;
  return grown;
}

GMARK_CSS_Status glay__cssom_status(GLAY_Result r) {
  switch (r) {
  case GLAY_OK: return GMARK_CSS_OK;
  case GLAY_ERR_OOM: return GMARK_CSS_E_OOM;
  case GLAY_ERR_UNSUPPORTED: return GMARK_CSS_E_UNSUPPORTED;
  case GLAY_ERR_INVALID: return GMARK_CSS_E_INVALID;
  default: return GMARK_CSS_E_INTERNAL;
  }
}

/* ---- the entries ---- */

size_t glay__cssom_slot(const void * node, int pseudo, size_t size) {
  uint64_t h = (uint64_t)(uintptr_t)node;
  h = (h ^ (h >> 29)) * 0xbf58476d1ce4e5b9ull;
  h = (h ^ (uint64_t)(pseudo + 1)) * 0x94d049bb133111ebull;
  return (size_t)(h ^ (h >> 31)) & (size - 1);
}

const GLAY_CSSOMEntry * glay__cssom_entry(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo) {
  if (!s->table_size) {
    return NULL;
  }
  for (size_t i = glay__cssom_slot(node, pseudo, s->table_size);; i = (i + 1) & (s->table_size - 1)) {
    uint32_t at = s->table[i];
    if (!at) {
      return NULL;
    }
    if (s->entries[at - 1].node == node && s->entries[at - 1].pseudo == pseudo) {
      return &s->entries[at - 1];
    }
  }
}

static void place(uint32_t * table, size_t size, const GLAY_CSSOMEntry * e, uint32_t index) {
  size_t i = glay__cssom_slot(e->node, e->pseudo, size);
  while (table[i]) {
    i = (i + 1) & (size - 1);
  }
  table[i] = index + 1;
}

/* The entry of a new element box, `box`, with its style held. */
static GLAY_Result enter(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view, const GLAY_Box * box,
    GLAY_CSSOMEntry ** out, GLAY_Error * error) {
  GLAY_CSSOMEntry * e;
  void * grown;
  const GLAY_Mode * mode = glay_box_mode(box);
  if (s->entry_count >= GLAY_CSSOM_NONE - 1 ||
      !(grown = room(o->a, s->entries, &s->entry_cap, s->entry_count, sizeof *s->entries))) {
    return oom(error);
  }
  s->entries = (GLAY_CSSOMEntry *)grown;
  if ((s->entry_count + 1) * 2 > s->table_size) {
    size_t size = s->table_size ? s->table_size * 2 : 256;
    uint32_t * table = (uint32_t *)o->a->calloc_fn(o->a->ctx, size, sizeof *table);
    if (!table) {
      return oom(error);
    }
    for (size_t i = 0; i < s->entry_count; i++) {
      place(table, size, &s->entries[i], (uint32_t)i);
    }
    o->a->free_fn(o->a->ctx, s->table);
    s->table = table;
    s->table_size = size;
  }
  e = &s->entries[s->entry_count];
  memset(e, 0, sizeof *e);
  e->node = glay_box_node(box);
  e->pseudo = (int)glay_box_pseudo(box);
  e->kind = mode == view->inline_mode ? GLAY_CSSOM_INLINE : mode == view->break_mode ? GLAY_CSSOM_BREAK : GLAY_CSSOM_BOX;
  e->box = box;
  e->scroller = e->own_scroller = GLAY_CSSOM_NONE;
  e->skips = glay__box_skip(box)->skipping;
  e->part = (uint8_t)glay__box_table(box)->part;
  if (glay_box_style(box)) {
    e->style = gmark_css_computed_retain((GMARK_CSS_Computed_Style *)glay__mutable(glay_box_style(box)));
    if (!e->style) {
      return oom(error);
    }
  }
  place(s->table, s->table_size, e, (uint32_t)s->entry_count);
  s->entry_count++;
  if (out) {
    *out = e;
  }
  return GLAY_OK;
}

/* Whether `box` is an element's or pseudo-element's own box, which values are asked of. */
static bool element_box(const GLAY_ContextView * view, const GLAY_Box * box) {
  return box && glay_box_node(box) && !glay_box_anonymous(box) && glay_box_mode(box) != view->text_mode;
}

/* ---- the walk of the fragments ---- */

typedef struct Frame {
  const GLAY_Fragment * f;
  size_t next;
  double x, y, width, height; /* its origin in the initial containing block, and its size, in units */
  uint32_t scroller;          /* what its children scroll with */
  uint32_t outer;             /* what the fragment itself scrolls with, which a child that does not scroll with it does */
  bool fixed;
} Frame;

/* A child's rectangle in its parent `frame`, physical, in units from the initial containing block's origin. */
static GLAY_Result child_rect(const Frame * frame, size_t i, const GLAY_Fragment * child, GLAY_CSSOMRect * out,
    GLAY_Error * error) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(frame->f);
  GLAY_LogicalRect r;
  GLAY_PhysicalRect p;
  bool clamped = false;
  GLAY_Result result;
  r.offset = glay_fragment_child_offset(frame->f, i);
  r.size = glay_fragment_size_in(child, flow);
  if ((result = glay_logical_to_physical(flow, glay_unit_from_raw((int32_t)frame->width, &clamped),
           glay_unit_from_raw((int32_t)frame->height, &clamped), &r, &p, &clamped)) != GLAY_OK) {
    return fail(error, result, "A fragment's offset has no physical place", "fragment");
  }
  out->x0 = frame->x + glay_unit_to_raw(p.x);
  out->y0 = frame->y + glay_unit_to_raw(p.y);
  out->x1 = out->x0 + glay_unit_to_raw(p.width);
  out->y1 = out->y0 + glay_unit_to_raw(p.height);
  return GLAY_OK;
}

static void physical_size(const GLAY_Fragment * f, double * width, double * height) {
  GLAY_LogicalSize size = glay_fragment_size(f);
  bool horizontal = glay_flow_inline_is_horizontal(glay_fragment_flow(f));
  *width = glay_unit_to_raw(horizontal ? size.inline_size : size.block_size);
  *height = glay_unit_to_raw(horizontal ? size.block_size : size.inline_size);
}

static GLAY_Result add_scroller(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const GLAY_Fragment * f, const void * node, int pseudo,
    double x, double y, uint32_t * index, GLAY_Error * error) {
  GLAY_CSSOMScroller * sc;
  void * grown;
  if (s->scroller_count >= GLAY_CSSOM_NONE - 1 ||
      !(grown = room(o->a, s->scrollers, &s->scroller_cap, s->scroller_count, sizeof *s->scrollers))) {
    return oom(error);
  }
  s->scrollers = (GLAY_CSSOMScroller *)grown;
  sc = &s->scrollers[s->scroller_count];
  sc->fragment = f;
  sc->node = node;
  sc->pseudo = pseudo;
  sc->x = x;
  sc->y = y;
  *index = (uint32_t)s->scroller_count++;
  return GLAY_OK;
}

/* Takes the border box `rect` of the fragment `f` into the entry, the first of the box's (`begins`), a later one of a divided box, or
   another line's of an inline box. A box's extent is that of all its fragments: "When a box breaks, its content box extends to fill any
   remaining fragmentainer extent" (CSS Fragmentation 4, 5.3). */
static void take_rect(GLAY_CSSOMEntry * e, const GLAY_Fragment * f, const GLAY_CSSOMRect * rect, bool begins) {
  if (begins) {
    e->rect = *rect;
    e->pieces = 1;
  }
  else {
    e->rect.x0 = rect->x0 < e->rect.x0 ? rect->x0 : e->rect.x0;
    e->rect.y0 = rect->y0 < e->rect.y0 ? rect->y0 : e->rect.y0;
    e->rect.x1 = rect->x1 > e->rect.x1 ? rect->x1 : e->rect.x1;
    e->rect.y1 = rect->y1 > e->rect.y1 ? rect->y1 : e->rect.y1;
  }
  if (!begins && glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED) {
    *(glay_flow_inline_is_horizontal(glay_fragment_flow(f)) ? &e->height : &e->width) += glay_unit_to_raw(glay_fragment_size(f).block_size);
    e->pieces++;
  }
  else {
    e->first_width = e->width = e->rect.x1 - e->rect.x0;
    e->first_height = e->height = e->rect.y1 - e->rect.y0;
  }
}

int glay__cssom_block_side(const GMARK_CSS_Flow * flow, bool end) {
  const GLAY_Unit zero = glay_unit_zero(), one = glay_unit_from_raw(1, NULL);
  GLAY_Unit ends[4];
  int side = 0;
  glay__physical_edges(flow, zero, zero, end ? zero : one, end ? one : zero, ends);
  while (side < 3 && glay_unit_cmp(ends[side], zero) == 0) {
    side++;
  }
  return side;
}

/* Takes the block-end margin and padding from a later fragment `f` of a divided box: the last has them. */
static void take_end(GLAY_CSSOMEntry * e, const GLAY_Fragment * f, const GLAY_UsedEdges * used) {
  const int end = glay__cssom_block_side(glay_fragment_flow(f), true);
  GLAY_Unit padding[4];
  if (glay__fragment_padding(f, padding)) {
    e->padding[end] = padding[end];
  }
  if (used && used->has_margin) {
    e->margin[end] = used->margin[end];
  }
}

/* One child fragment's part in its element's entry. */
static GLAY_Result visit(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view, const Frame * frame, size_t i,
    Frame * child, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_fragment_child(frame->f, i);
  const GLAY_Box * box = glay_fragment_box(f);
  const GLAY_UsedEdges * used = glay__fragment_child_used(frame->f, i);
  GLAY_CSSOMRect rect;
  GLAY_CSSOMEntry * e = NULL;
  const GLAY_FragmentScroll * scroll = glay_fragment_scroll(f);
  GLAY_Result r;
  if ((r = child_rect(frame, i, f, &rect, error)) != GLAY_OK) {
    return r;
  }
  memset(child, 0, sizeof *child);
  child->f = f;
  child->x = rect.x0;
  child->y = rect.y0;
  physical_size(f, &child->width, &child->height);
  child->scroller = glay_fragment_child_unscrolled(frame->f, i) ? frame->outer : frame->scroller;
  child->outer = child->scroller;
  child->fixed = frame->fixed || glay_fragment_child_fixed(frame->f, i);
  if (element_box(view, box) && glay_fragment_part(f) != GLAY_FRAGMENT_AHEAD) {
    const GLAY_CSSOMEntry * had = glay__cssom_entry(s, glay_box_node(box), (int)glay_box_pseudo(box));
    if (had) {
      e = &s->entries[had - s->entries];
    }
    else if ((r = enter(o, s, view, box, &e, error)) != GLAY_OK) {
      return r;
    }
    const bool grid = glay__box_table(box)->part == GLAY_TABLE_BOX_GRID;
    if (!e->fragment) {
      e->fragment = f;
      take_rect(e, f, &rect, true);
      e->scroller = child->scroller;
      e->fixed = child->fixed;
      e->has_padding = glay__fragment_padding(f, e->padding);
      e->frame = glay__frameset_mode(glay_box_mode(box));
      e->frameset = glay_fragment_frameset(f) != NULL;
      if (used) {
        e->has_margin = used->has_margin;
        memcpy(e->margin, used->margin, sizeof e->margin);
        /* What a break truncated is the margin's still, as what collapsed with another is (both browsers). */
        const int start = glay__cssom_block_side(glay_fragment_flow(frame->f), false);
        e->margin[start] = glay_unit_add(e->margin[start], used->cut, NULL);
        e->insets = used->insets;
        memcpy(e->inset, used->inset, sizeof e->inset);
      }
    }
    else if (glay_fragment_part(f) == GLAY_FRAGMENT_REPEATED) {
      /* It has no part in the box's size or its rectangle. */
    }
    else if (grid && !e->grid) {
      /* A table's sizes, padding and borders are its grid's; its margins and offsets, its wrapper's. */
      take_rect(e, f, &rect, true);
      e->grid = f;
      e->has_padding = glay__fragment_padding(f, e->padding);
    }
    else {
      /* A later fragment of a box in several: an inline box on more lines, or one that fragmentainers divide. */
      if (grid || !e->grid) {
        take_rect(e, f, &rect, false);
      }
      if (glay_fragment_part(f) == GLAY_FRAGMENT_CONTINUED) {
        take_end(e, f, used);
      }
    }
  }
  if (scroll && scroll->scroll_container) {
    uint32_t index = GLAY_CSSOM_NONE;
    if ((r = add_scroller(o, s, f, box ? glay_box_node(box) : NULL, box ? (int)glay_box_pseudo(box) : 0, child->x, child->y,
             &index, error)) != GLAY_OK) {
      return r;
    }
    if (e && e->fragment == f) {
      e->own_scroller = index;
    }
    child->scroller = index;
  }
  return GLAY_OK;
}

static GLAY_Result walk_fragments(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view,
    const GLAY_Fragment * icb, GLAY_Error * error) {
  Frame * stack = NULL;
  size_t depth = 0, cap = 0;
  uint32_t viewport = GLAY_CSSOM_NONE;
  const GLAY_Box * root = glay__box_root_element(glay_box_tree_root(view->boxes));
  GLAY_Result r = GLAY_OK;
  Frame top;
  /* The viewport's scrolling is the root element's (CSS Overflow 3, 3.3). */
  if (glay_fragment_scroll(icb) && glay_fragment_scroll(icb)->scroll_container &&
      (r = add_scroller(o, s, icb, root ? glay_box_node(root) : NULL, 0, 0, 0, &viewport, error)) != GLAY_OK) {
    return r;
  }
  s->viewport = viewport;
  memset(&top, 0, sizeof top);
  top.f = icb;
  physical_size(icb, &top.width, &top.height);
  top.scroller = viewport;
  top.outer = viewport;
  if (!(stack = (Frame *)room(o->a, NULL, &cap, depth, sizeof *stack))) {
    return oom(error);
  }
  stack[depth++] = top;
  while (depth && r == GLAY_OK) {
    Frame child;
    size_t i = stack[depth - 1].next;
    if (i == glay_fragment_child_count(stack[depth - 1].f)) {
      depth--;
      continue;
    }
    stack[depth - 1].next = i + 1;
    if ((r = visit(o, s, view, &stack[depth - 1], i, &child, error)) != GLAY_OK) {
      break;
    }
    if (glay_fragment_child_count(child.f)) {
      void * grown = room(o->a, stack, &cap, depth, sizeof *stack);
      if (!grown) {
        r = oom(error);
        break;
      }
      stack = (Frame *)grown;
      stack[depth++] = child;
    }
  }
  o->a->free_fn(o->a->ctx, stack);
  return r;
}

/* ---- the walk of the boxes ---- */

static const GLAY_Box * next_box(const GLAY_Box * b, const GLAY_Box * top) {
  if (glay_box_first_child(b)) {
    return glay_box_first_child(b);
  }
  while (b != top && !glay_box_next_sibling(b)) {
    b = glay_box_parent(b);
  }
  return b == top ? NULL : glay_box_next_sibling(b);
}

/* The margins and padding of a box whose layout recorded none, from its style: percentages of its containing block's width,
   `auto` margins 0. They are an inline box's with nothing on a line, which has no fragment (CSS 2 §10.3.1), and those of a
   frameset or a frame: their boxes have the size they were given, and both pinned browsers still answer with the padding, and
   with the margins of one inside a frameset, which nothing is placed by. What contains those is the frameset around, all of
   whose box is shared out. A frameset in no other has the margins its holder recorded, where it did. */
static GLAY_Result edges_of_style(GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view, GLAY_CSSOMEntry * e,
    const GLAY_Box * box, GLAY_Error * error) {
  GLAY_Unit basis = glay_unit_zero();
  GMARK_CSS_Flow flow;
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  bool clamped = false;
  GLAY_Result r;
  if (!(e->frame || (!e->fragment && e->kind == GLAY_CSSOM_INLINE)) || !e->style) {
    return GLAY_OK;
  }
  for (const GLAY_Box * up = glay_box_parent(box); up; up = glay_box_parent(up)) {
    const GLAY_CSSOMEntry * c = element_box(view, up) ? glay__cssom_entry(s, glay_box_node(up), (int)glay_box_pseudo(up)) : NULL;
    GLAY_LogicalRect content;
    if (c && c->kind == GLAY_CSSOM_BOX && c->fragment && glay__fragment_content(c->fragment, &content)) {
      basis = content.size.inline_size;
      break;
    }
  }
  flow = gmark_css_computed_flow(e->style);
  if ((r = glay__read_padding_border(view->props, e->style, &flow, basis, &padding, &border, &clamped, error)) != GLAY_OK ||
      (r = glay__read_margins(view->props, e->style, &flow, basis, &ms, &me, &bs, &be, &clamped, error)) != GLAY_OK) {
    return r;
  }
  glay__physical_edges(&flow, padding.inline_start, padding.inline_end, padding.block_start, padding.block_end, e->padding);
  if (!e->has_margin) {
    glay__physical_edges(&flow, ms.value, me.value, bs.value, be.value, e->margin);
  }
  e->has_margin = e->has_padding = true;
  return GLAY_OK;
}

static GLAY_Result walk_boxes(GLAY_CSSOM * o, GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view, GLAY_Error * error) {
  const GLAY_Box * top = glay_box_tree_root(view->boxes);
  for (const GLAY_Box * b = top; b; b = next_box(b, top)) {
    GLAY_CSSOMEntry * e;
    GLAY_Result r;
    const GLAY_CSSOMEntry * had;
    if (!element_box(view, b)) {
      continue;
    }
    if ((had = glay__cssom_entry(s, glay_box_node(b), (int)glay_box_pseudo(b)))) {
      if (!had->frame) {
        continue;
      }
      e = &s->entries[had - s->entries];
    }
    else if ((r = enter(o, s, view, b, &e, error)) != GLAY_OK) {
      return r;
    }
    if ((r = edges_of_style(s, view, e, b, error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The first in-flow child of `b` (its last for `end`) when that is an element's block-level or atomic box with a
   fragment; NULL otherwise. */
static const GLAY_CSSOMEntry * edge_child(const GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view, const GLAY_Box * b,
    bool end) {
  const GLAY_Box * k = NULL;
  const GLAY_CSSOMEntry * e;
  for (const GLAY_Box * q = glay_box_first_child(b); q; q = glay_box_next_sibling(q)) {
    if (!glay__box_out_of_flow(q) && !(glay_box_node(q) && glay__pseudo_marker(glay_box_pseudo(q)))) {
      k = q;
      if (!end) {
        break;
      }
    }
  }
  if (!k || !element_box(view, k)) {
    return NULL;
  }
  e = glay__cssom_entry(s, glay_box_node(k), (int)glay_box_pseudo(k));
  return e && e->kind == GLAY_CSSOM_BOX && e->fragment ? e : NULL;
}

static double edge_of(const GLAY_CSSOMRect * r, GMARK_CSS_Side side) {
  return side == GMARK_CSS_SIDE_TOP ? r->y0
      : side == GMARK_CSS_SIDE_BOTTOM ? r->y1
      : side == GMARK_CSS_SIDE_LEFT   ? r->x0
                                      : r->x1;
}

/* `margin-trim` (CSS Box 4, 3.2) discards a margin, "truncated to zero", and with it the margins that collapse with it:
   those of the boxes at the same edge inside the trimmed one, which have no effect left. */
static void trim_edges(GLAY_CSSOMSnapshot * s, const GLAY_ContextView * view) {
  for (size_t i = 0; i < s->entry_count; i++) {
    const GLAY_CSSOMEntry * c = &s->entries[i];
    bool trim[2] = {false, false};
    GMARK_CSS_Flow flow;
    if (!c->fragment || !c->style || c->kind != GLAY_CSSOM_BOX) {
      continue;
    }
    glay__margin_trim(view->props, c->style, &trim[0], &trim[1]);
    if (!trim[0] && !trim[1]) {
      continue;
    }
    flow = gmark_css_computed_flow(c->style);
    for (int end = 0; end < 2; end++) {
      GMARK_CSS_Side side = gmark_css_flow_block_side(&flow, end == 1);
      const GLAY_CSSOMEntry * inner = trim[end] ? edge_child(s, view, c->box, end == 1) : NULL;
      /* Down the chain of boxes at that edge: each adjoins the one before while their border edges coincide. */
      while (inner) {
        const GLAY_CSSOMEntry * deeper;
        s->entries[inner - s->entries].margin[side] = glay_unit_zero();
        deeper = edge_child(s, view, inner->box, end == 1);
        inner = deeper && edge_of(&deeper->rect, side) == edge_of(&inner->rect, side) ? deeper : NULL;
      }
    }
  }
}

/* ---- the snapshot ---- */

static void snapshot_free(const GLAY_Allocator * a, GLAY_CSSOMSnapshot * s) {
  if (!s) {
    return;
  }
  for (size_t i = 0; i < s->entry_count; i++) {
    gmark_css_computed_free(s->entries[i].style);
  }
  for (size_t i = 0; i < s->record_count; i++) {
    gmark_css_computed_free(s->records[i].style);
  }
  glay_layout_result_unref(s->result);
  a->free_fn(a->ctx, s->entries);
  a->free_fn(a->ctx, s->table);
  a->free_fn(a->ctx, s->scrollers);
  a->free_fn(a->ctx, s->records);
  a->free_fn(a->ctx, s->record_table);
  a->free_fn(a->ctx, s->refused);
  a->free_fn(a->ctx, s);
}

static GLAY_Result resolve_ids(GLAY_CSSOMSnapshot * s, GLAY_Error * error) {
  static const char * const padding[4] = {"scroll-padding-top", "scroll-padding-right", "scroll-padding-bottom",
      "scroll-padding-left"};
  struct {
    GMARK_CSS_Property_Id * id;
    const char * name;
  } one[] = {{&s->ids.line_height, "line-height"}, {&s->ids.font_size, "font-size"},
      {&s->ids.scroll_name, "scroll-timeline-name"}, {&s->ids.scroll_axis, "scroll-timeline-axis"},
      {&s->ids.view_name, "view-timeline-name"}, {&s->ids.view_axis, "view-timeline-axis"},
      {&s->ids.view_inset, "view-timeline-inset"}, {&s->ids.scope, "timeline-scope"}};
  for (size_t i = 0; i < glay__cssom_value_count; i++) {
    s->ids.value[i] = gmark_css_registry_find_property(s->registry, glay__cssom_value_names[i], strlen(glay__cssom_value_names[i]));
    if (s->ids.value[i] == GMARK_CSS_PROPERTY_NONE) {
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property the CSSOM reads", glay__cssom_value_names[i]);
    }
  }
  for (size_t i = 0; i < sizeof one / sizeof one[0]; i++) {
    *one[i].id = gmark_css_registry_find_property(s->registry, one[i].name, strlen(one[i].name));
    if (*one[i].id == GMARK_CSS_PROPERTY_NONE) {
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property the CSSOM reads", one[i].name);
    }
  }
  for (int i = 0; i < 4; i++) {
    s->ids.scroll_padding[i] = gmark_css_registry_find_property(s->registry, padding[i], strlen(padding[i]));
    if (s->ids.scroll_padding[i] == GMARK_CSS_PROPERTY_NONE) {
      return fail(error, GLAY_ERR_INTERNAL, "The registry lacks a property the CSSOM reads", padding[i]);
    }
  }
  return GLAY_OK;
}

static GLAY_Result snapshot_make(GLAY_CSSOM * o, const GLAY_ContextView * view, const GLAY_LayoutResult * result,
    const GLAY_Environment * environment, GLAY_CSSOMSnapshot * s, GLAY_Error * error) {
  GLAY_Result r;
  s->result = glay_layout_result_ref((GLAY_LayoutResult *)glay__mutable(result));
  s->tree = view->tree;
  s->registry = view->registry;
  s->view = environment->view;
  s->props = *view->props;
  s->viewport = GLAY_CSSOM_NONE;
  if ((r = resolve_ids(s, error)) != GLAY_OK) {
    return r;
  }
  for (size_t i = 0; i < view->refusal_count; i++) {
    if (view->refusals[i].feature == view->diagnostic) {
      continue;
    }
    void * grown = room(o->a, s->refused, &s->refused_cap, s->refused_count, sizeof *s->refused);
    if (!grown) {
      return oom(error);
    }
    s->refused = (GLAY_CSSOMKey *)grown;
    s->refused[s->refused_count].node = view->refusals[i].node;
    s->refused[s->refused_count].pseudo = (int)view->refusals[i].pseudo;
    s->refused_count++;
  }
  if (view->boxes) {
    if ((r = walk_fragments(o, s, view, glay_layout_result_fragment(result), error)) != GLAY_OK ||
        (r = walk_boxes(o, s, view, error)) != GLAY_OK) {
      return r;
    }
    trim_edges(s, view);
  }
  return glay__cssom_records(o, s, error);
}

static bool html_is(const GLAY_StyledTree * t, GLAY_Node n, const char * name) {
  const char * had = t->size >= offsetof(GLAY_StyledTree, html_name) + sizeof t->html_name && t->html_name
      ? t->html_name(t->user, n)
      : NULL;
  return had && !strcmp(had, name);
}

/* Whether `child` is the summary that a details element keeps outside its content slot. */
static bool first_summary(const GLAY_StyledTree * t, const void * details, const void * child) {
  for (GLAY_Node c = t->first_child(t->user, (GLAY_Node)details); c; c = t->next_sibling(t->user, c)) {
    if (t->kind(t->user, c) == GLAY_NODE_ELEMENT && html_is(t, c, "summary")) {
      return c == child;
    }
  }
  return false;
}

/* ---- the object ---- */

bool glay__cssom_absent_unbuilt(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo) {
  const GLAY_StyledTree * t = s->tree;
  const void * up = node;
  /* The reporting form lays out nothing for what it refuses, nor for what is under it. */
  for (const void * n = node; n; n = t->parent(t->user, (GLAY_Node)n)) {
    for (size_t i = 0; i < s->refused_count; i++) {
      if (s->refused[i].node == n && (n != node || s->refused[i].pseudo == pseudo || s->refused[i].pseudo == GLAY_PSEUDO_NONE)) {
        return true;
      }
    }
  }
  /* Contents a box skips are not laid out (GLAY_ContextOptions::lay_out_skipped_contents): its own pseudo-elements
     among them. A closed details element's are in its content slot. */
  for (bool self = pseudo != GLAY_PSEUDO_NONE;; self = false) {
    const void * parent;
    const GLAY_CSSOMEntry * e;
    if (self) {
      e = glay__cssom_entry(s, up, GLAY_PSEUDO_NONE);
      if (e && e->skips) {
        return true;
      }
    }
    parent = t->parent(t->user, (GLAY_Node)up);
    if (!parent) {
      return false;
    }
    e = glay__cssom_entry(s, parent, GLAY_PSEUDO_NONE);
    if (e && e->skips) {
      return true;
    }
    e = glay__cssom_entry(s, parent, GLAY_PSEUDO_DETAILS_CONTENT);
    if (e && e->skips && !first_summary(t, parent, up)) {
      return true;
    }
    up = parent;
  }
}

GLAY_CSSOMOptions glay_cssom_options_default(void) {
  GLAY_CSSOMOptions options;
  memset(&options, 0, sizeof options);
  options.size = sizeof options;
  return options;
}

static GMARK_CSS_Status face_is_rendered(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    bool * rendered) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  if (o->host.is_rendered) {
    return o->host.is_rendered(o->host.user, element, pseudo, rendered);
  }
  *rendered = true;
  return GMARK_CSS_OK;
}

static GMARK_CSS_Status face_animation_time(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    const GMARK_CSS_Anim_Effect * effect, double * time_ms, bool * known) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  return o->host.animation_time(o->host.user, element, pseudo, effect, time_ms, known);
}

static uint64_t face_timeline_version(void * user) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  uint64_t host = o->host.timeline_version ? o->host.timeline_version(o->host.user) : 0;
  return host + o->version * 0x9E3779B97F4A7C15ull;
}

static GMARK_CSS_Status face_transitions(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo,
    const GMARK_CSS_Transition_Set ** set, double * time_ms) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  return o->host.transitions(o->host.user, element, pseudo, set, time_ms);
}

static uint64_t face_transition_version(void * user) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  return o->host.transition_version(o->host.user);
}

GLAY_Result glay_cssom_create(const GLAY_CSSOMOptions * options, GLAY_CSSOM ** out, GLAY_Error * error) {
  const GLAY_Allocator * a;
  GLAY_CSSOM * o;
  if (out) {
    *out = NULL;
  }
  if (!options || !out || options->size < offsetof(GLAY_CSSOMOptions, host) + sizeof options->host) {
    return fail(error, GLAY_ERR_INVALID, "A CSSOM object needs its options, whole, and somewhere to go",
        !options ? "options" : !out ? "out" : "size");
  }
  if (options->host &&
      options->host->size < offsetof(GMARK_CSSOM_Layout_Interface, transition_version) + sizeof options->host->transition_version) {
    return fail(error, GLAY_ERR_INVALID, "The host's layout interface is below the struct's", "host");
  }
  a = options->allocator ? options->allocator : glay_allocator_default();
  o = (GLAY_CSSOM *)a->calloc_fn(a->ctx, 1, sizeof *o);
  if (!o) {
    return oom(error);
  }
  o->a = a;
  if (options->host) {
    size_t n = options->host->size < sizeof o->host ? options->host->size : sizeof o->host;
    memcpy(&o->host, options->host, n);
  }
  o->face.size = sizeof o->face;
  o->face.user = o;
  o->face.is_rendered = face_is_rendered;
  o->face.used_value = glay__cssom_used_value;
  o->face.animation_progress = glay__cssom_animation_progress;
  o->face.animation_time = o->host.animation_time ? face_animation_time : NULL;
  /* A host with a clock and no version of it: nothing may be kept, so none is given (css_cssom_core.h). */
  o->face.timeline_version = o->host.animation_time && !o->host.timeline_version ? NULL : face_timeline_version;
  o->face.transitions = o->host.transitions ? face_transitions : NULL;
  o->face.transition_version = o->host.transition_version ? face_transition_version : NULL;
  *out = o;
  return GLAY_OK;
}

void glay_cssom_destroy(GLAY_CSSOM * o) {
  if (!o) {
    return;
  }
  snapshot_free(o->a, o->snapshot);
  o->a->free_fn(o->a->ctx, o);
}

const GMARK_CSSOM_Layout_Interface * glay_cssom_interface(const GLAY_CSSOM * o) {
  return o ? &o->face : NULL;
}

GLAY_Result glay_cssom_set_layout(GLAY_CSSOM * o, const GLAY_Context * context, const GLAY_LayoutResult * result,
    const GLAY_Environment * environment, GLAY_Error * error) {
  GLAY_CSSOMSnapshot * s;
  GLAY_ContextView view;
  GLAY_Result r;
  if (!o || !context || !result || !environment) {
    return fail(error, GLAY_ERR_INVALID, "A layout needs its object, context, result and environment",
        !o ? "cssom" : !context ? "context" : !result ? "result" : "environment");
  }
  glay__context_view(context, &view);
  if (view.boxes && glay_fragment_box(glay_layout_result_fragment(result)) != glay_box_tree_root(view.boxes)) {
    return fail(error, GLAY_ERR_INVALID, "The result is not of the context's last layout", "result");
  }
  s = (GLAY_CSSOMSnapshot *)o->a->calloc_fn(o->a->ctx, 1, sizeof *s);
  if (!s) {
    return oom(error);
  }
  /* The styles it reads are computed with the answers of the layout before. */
  if ((r = snapshot_make(o, &view, result, environment, s, error)) != GLAY_OK) {
    snapshot_free(o->a, s);
    return r;
  }
  /* No box of this one is read again. */
  for (size_t i = 0; i < s->entry_count; i++) {
    s->entries[i].box = NULL;
  }
  snapshot_free(o->a, o->snapshot);
  o->snapshot = s;
  o->version++;
  return GLAY_OK;
}

void glay_cssom_clear_layout(GLAY_CSSOM * o) {
  if (o && o->snapshot) {
    snapshot_free(o->a, o->snapshot);
    o->snapshot = NULL;
    o->version++;
  }
}

void glay_cssom_scrolled(GLAY_CSSOM * o) {
  if (o) {
    o->version++;
  }
}

bool glay_cssom_element_rendered(const GLAY_CSSOM * o, GLAY_Node element) {
  return o && o->snapshot && glay__cssom_entry(o->snapshot, element, GLAY_PSEUDO_NONE) != NULL;
}

GMARK_CSS_Status glay__cssom_pseudo(const GLAY_CSSOM * o, const GMARK_CSS_Selector_List * list, int * out) {
  char * text = NULL;
  size_t length = 0;
  GMARK_CSS_Status st;
  *out = GLAY_PSEUDO_NONE;
  if (!list) {
    return GMARK_CSS_OK;
  }
  st = gmark_css_selector_serialize_buffer(list, NULL, &text, &length);
  if (st != GMARK_CSS_OK) {
    return st;
  }
  (void)o;
  *out = -1;
  for (int p = GLAY_PSEUDO_BEFORE; p <= GLAY_PSEUDO_LAST; p++) {
    size_t n = 0;
    const char * s = glay__pseudo_selector((GLAY_Pseudo)p, &n);
    if (s && n == length && !memcmp(s, text, n)) {
      *out = p;
      break;
    }
  }
  gmark_css_selector_buffer_free(NULL, text);
  return GMARK_CSS_OK;
}

GMARK_CSS_Status glay__cssom_style(const GLAY_CSSOMSnapshot * s, const void * node, int pseudo,
    GMARK_CSS_Computed_Style ** out) {
  GLAY_Error error;
  uint64_t version = 0;
  *out = NULL;
  memset(&error, 0, sizeof error);
  return glay__cssom_status(s->tree->style(s->tree->user, (GLAY_Node)node, (GLAY_Pseudo)pseudo, out, &version, &error));
}
