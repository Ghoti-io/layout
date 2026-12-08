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
 * Break tokens, fragments, and layout and measure results (fragment.h).
 *
 * Each is one allocation with an atomic reference count. A token or fragment whose count
 * reaches zero is put on a list threaded through its own `next_free` field, and the list is
 * drained in a loop that drops each child's reference in turn, so freeing a tree takes no
 * C stack proportional to its depth and no allocation.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/geometry.h>

#include "fragment_internal.h"

#include <stdint.h>
#include <string.h>

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  if (error) {
    error->result = result;
    error->message = message;
    error->field = field;
  }
}

static const GLAY_Allocator * pick(const GLAY_Allocator * allocator) {
  return allocator ? allocator : glay_allocator_default();
}

static bool negative(GLAY_Unit u) {
  return glay_unit_cmp(u, glay_unit_zero()) < 0;
}

static bool flow_valid(const GMARK_CSS_Flow * flow) {
  return (int)flow->writing_mode >= (int)GMARK_CSS_WRITING_MODE_HORIZONTAL_TB &&
      (int)flow->writing_mode <= (int)GMARK_CSS_WRITING_MODE_SIDEWAYS_LR &&
      ((int)flow->direction == (int)GMARK_CSS_DIRECTION_LTR || (int)flow->direction == (int)GMARK_CSS_DIRECTION_RTL) &&
      (int)flow->text_orientation >= (int)GMARK_CSS_TEXT_ORIENTATION_MIXED &&
      (int)flow->text_orientation <= (int)GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
}

/* ---- break token ---- */

struct GLAY_BreakToken {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GLAY_Unit consumed;
  size_t data_size;
  size_t child_count;
  GLAY_BreakToken * next_free;
  unsigned char * data;
  GLAY_BreakToken * children[]; /* then the data bytes */
};

GLAY_Result glay_break_token_create(const GLAY_Allocator * allocator, const GLAY_Box * box,
    GLAY_Unit consumed_block_size, const void * data, size_t data_size, GLAY_BreakToken * const * children,
    size_t child_count, GLAY_BreakToken ** out, GLAY_Error * error) {
  GLAY_BreakToken * t;
  size_t i;
  size_t bytes;
  if (!box || !out || (data_size && !data) || (child_count && !children) || negative(consumed_block_size)) {
    fail(error, GLAY_ERR_INVALID, "A break token needs a box, somewhere to go, a non-negative consumed size, and its data and children when it has sizes for them", NULL);
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < child_count; i++) {
    if (!children[i]) {
      fail(error, GLAY_ERR_INVALID, "A break token's child is NULL", "children");
      return GLAY_ERR_INVALID;
    }
  }
  if (child_count > (SIZE_MAX - sizeof(GLAY_BreakToken)) / sizeof(GLAY_BreakToken *) ||
      data_size > SIZE_MAX - sizeof(GLAY_BreakToken) - child_count * sizeof(GLAY_BreakToken *)) {
    fail(error, GLAY_ERR_OOM, "The break token is too large to allocate", NULL);
    return GLAY_ERR_OOM;
  }
  allocator = pick(allocator);
  bytes = sizeof(GLAY_BreakToken) + child_count * sizeof(GLAY_BreakToken *) + data_size;
  t = (GLAY_BreakToken *)allocator->malloc_fn(allocator->ctx, bytes);
  if (!t) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a break token", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&t->refs, 1);
  t->allocator = allocator;
  t->box = box;
  t->consumed = consumed_block_size;
  t->data_size = data_size;
  t->child_count = child_count;
  t->next_free = NULL;
  t->data = (unsigned char *)&t->children[child_count];
  for (i = 0; i < child_count; i++) {
    t->children[i] = glay_break_token_ref(children[i]);
  }
  if (data_size) {
    memcpy(t->data, data, data_size);
  }
  *out = t;
  return GLAY_OK;
}

GLAY_BreakToken * glay_break_token_ref(GLAY_BreakToken * token) {
  if (token) {
    gcu_atomic_size_fetch_add(&token->refs, 1);
  }
  return token;
}

void glay_break_token_unref(GLAY_BreakToken * token) {
  GLAY_BreakToken * list;
  if (!token || gcu_atomic_size_fetch_sub(&token->refs, 1) != 1) {
    return;
  }
  token->next_free = NULL;
  list = token;
  while (list) {
    GLAY_BreakToken * t = list;
    size_t i;
    list = t->next_free;
    for (i = 0; i < t->child_count; i++) {
      GLAY_BreakToken * c = t->children[i];
      if (gcu_atomic_size_fetch_sub(&c->refs, 1) == 1) {
        c->next_free = list;
        list = c;
      }
    }
    t->allocator->free_fn(t->allocator->ctx, t);
  }
}

const GLAY_Box * glay_break_token_box(const GLAY_BreakToken * token) {
  return token->box;
}

GLAY_Unit glay_break_token_consumed_block_size(const GLAY_BreakToken * token) {
  return token->consumed;
}

const void * glay_break_token_data(const GLAY_BreakToken * token, size_t * size) {
  if (size) {
    *size = token->data_size;
  }
  return token->data_size ? token->data : NULL;
}

size_t glay_break_token_child_count(const GLAY_BreakToken * token) {
  return token->child_count;
}

const GLAY_BreakToken * glay_break_token_child(const GLAY_BreakToken * token, size_t index) {
  return index < token->child_count ? token->children[index] : NULL;
}

/* ---- fragment ---- */

typedef struct Child {
  GLAY_Fragment * fragment;
  GLAY_LogicalOffset offset;
} Child;

struct GLAY_Fragment {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_LogicalSize size;
  GLAY_Baselines baselines;
  GLAY_LogicalRect overflow;
  bool has_scroll;
  GLAY_FragmentScroll scroll;
  bool clamped;
  GLAY_BreakToken * break_token;
  void * attachment;               /* internal data a mode keeps reachable from the fragment (fragment_internal.h) */
  void (*release)(void * attachment);
  GLAY_Fragment * next_free;
  size_t child_count;
  Child children[];
};

struct GLAY_FragmentBuilder {
  const GLAY_Allocator * allocator;
  const GLAY_Box * box;
  GMARK_CSS_Flow flow;
  GLAY_LogicalSize size;
  GLAY_Baselines baselines;
  GLAY_LogicalRect overflow;
  bool has_overflow;
  bool has_scroll;
  GLAY_FragmentScroll scroll;
  bool clamped;
  GLAY_BreakToken * break_token;
  void * attachment;
  void (*release)(void * attachment);
  Child * children;
  size_t child_count;
  size_t child_capacity;
};

void glay__fragment_builder_attach(GLAY_FragmentBuilder * builder, void * attachment, void (*release)(void * attachment)) {
  if (builder->release) {
    builder->release(builder->attachment);
  }
  builder->attachment = attachment;
  builder->release = release;
}

const void * glay__fragment_attachment(const GLAY_Fragment * fragment) {
  return fragment->attachment;
}

GLAY_Result glay_fragment_builder_create(const GLAY_Allocator * allocator, const GLAY_Box * box,
    const GMARK_CSS_Flow * flow, GLAY_FragmentBuilder ** out, GLAY_Error * error) {
  GLAY_FragmentBuilder * b;
  if (!out || !flow || !flow_valid(flow)) {
    fail(error, GLAY_ERR_INVALID, "A fragment builder needs somewhere to go and a writing mode within markup's enumerations", "flow");
    return GLAY_ERR_INVALID;
  }
  allocator = pick(allocator);
  b = (GLAY_FragmentBuilder *)allocator->calloc_fn(allocator->ctx, 1, sizeof(*b));
  if (!b) {
    fail(error, GLAY_ERR_OOM, "Out of memory starting a fragment", NULL);
    return GLAY_ERR_OOM;
  }
  b->allocator = allocator;
  b->box = box;
  b->flow = *flow;
  *out = b;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_set_size(GLAY_FragmentBuilder * builder, GLAY_LogicalSize size, GLAY_Error * error) {
  if (negative(size.inline_size) || negative(size.block_size)) {
    fail(error, GLAY_ERR_INVALID, "A fragment's size is negative", "size");
    return GLAY_ERR_INVALID;
  }
  builder->size = size;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_add_child(GLAY_FragmentBuilder * builder, GLAY_Fragment * child,
    GLAY_LogicalOffset offset, GLAY_Error * error) {
  if (!child) {
    fail(error, GLAY_ERR_INVALID, "A fragment's child is NULL", "child");
    return GLAY_ERR_INVALID;
  }
  if (builder->child_count == builder->child_capacity) {
    size_t grown = builder->child_capacity ? builder->child_capacity * 2 : 4;
    Child * bigger;
    if (grown < builder->child_capacity || grown > (SIZE_MAX - sizeof(GLAY_Fragment)) / sizeof(Child)) {
      fail(error, GLAY_ERR_OOM, "The fragment has too many children to allocate", NULL);
      return GLAY_ERR_OOM;
    }
    bigger = (Child *)builder->allocator->realloc_fn(builder->allocator->ctx, builder->children, grown * sizeof(Child));
    if (!bigger) {
      fail(error, GLAY_ERR_OOM, "Out of memory adding a child fragment", NULL);
      return GLAY_ERR_OOM;
    }
    builder->children = bigger;
    builder->child_capacity = grown;
  }
  builder->children[builder->child_count].fragment = glay_fragment_ref(child);
  builder->children[builder->child_count].offset = offset;
  builder->child_count++;
  return GLAY_OK;
}

void glay_fragment_builder_set_baselines(GLAY_FragmentBuilder * builder, GLAY_Baselines baselines) {
  builder->baselines = baselines;
}

GLAY_Result glay_fragment_builder_set_overflow(GLAY_FragmentBuilder * builder, GLAY_LogicalRect overflow,
    GLAY_Error * error) {
  if (negative(overflow.size.inline_size) || negative(overflow.size.block_size)) {
    fail(error, GLAY_ERR_INVALID, "An overflow rectangle's size is negative", "overflow");
    return GLAY_ERR_INVALID;
  }
  builder->overflow = overflow;
  builder->has_overflow = true;
  return GLAY_OK;
}

GLAY_Result glay_fragment_builder_set_scroll(GLAY_FragmentBuilder * builder, const GLAY_FragmentScroll * scroll,
    GLAY_Error * error) {
  if (!builder || !scroll) {
    fail(error, GLAY_ERR_INVALID, "Setting a fragment's overflow handling needs a builder and the record", !builder ? "builder" : "scroll");
    return GLAY_ERR_INVALID;
  }
  if (negative(scroll->scrollport.size.inline_size) || negative(scroll->scrollport.size.block_size) ||
      negative(scroll->clip.size.inline_size) || negative(scroll->clip.size.block_size) || negative(scroll->gutter_inline_start) ||
      negative(scroll->gutter_inline_end) || negative(scroll->gutter_block_start) || negative(scroll->gutter_block_end)) {
    fail(error, GLAY_ERR_INVALID, "A scrollport, an overflow clip edge or a scrollbar gutter is negative", "scroll");
    return GLAY_ERR_INVALID;
  }
  builder->scroll = *scroll;
  builder->has_scroll = true;
  return GLAY_OK;
}

size_t glay__fragment_builder_child_count(const GLAY_FragmentBuilder * builder) {
  return builder->child_count;
}

const GLAY_Fragment * glay__fragment_builder_child(const GLAY_FragmentBuilder * builder, size_t index, GLAY_LogicalOffset * offset) {
  *offset = builder->children[index].offset;
  return builder->children[index].fragment;
}

void glay__logical_rect_union(GLAY_LogicalRect * acc, const GLAY_LogicalRect * r, bool * clamped) {
  GLAY_Unit is = glay_unit_min_of(acc->offset.inline_offset, r->offset.inline_offset);
  GLAY_Unit bs = glay_unit_min_of(acc->offset.block_offset, r->offset.block_offset);
  GLAY_Unit ie = glay_unit_max_of(glay_unit_add(acc->offset.inline_offset, acc->size.inline_size, clamped),
      glay_unit_add(r->offset.inline_offset, r->size.inline_size, clamped));
  GLAY_Unit be = glay_unit_max_of(glay_unit_add(acc->offset.block_offset, acc->size.block_size, clamped),
      glay_unit_add(r->offset.block_offset, r->size.block_size, clamped));
  acc->offset.inline_offset = is;
  acc->offset.block_offset = bs;
  acc->size.inline_size = glay_unit_sub(ie, is, clamped);
  acc->size.block_size = glay_unit_sub(be, bs, clamped);
}

/* The physical size of a rectangle of logical size `s` in `flow`. */
static void physical_size(const GMARK_CSS_Flow * flow, GLAY_LogicalSize s, GLAY_Unit * w, GLAY_Unit * h) {
  bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
  *w = horizontal ? s.inline_size : s.block_size;
  *h = horizontal ? s.block_size : s.inline_size;
}

/* The logical rectangle in `flow` (a container of physical size w by h) of a physical one: glay_logical_to_physical()'s
   inverse, each logical axis measured from the side it starts at. */
static GLAY_LogicalRect to_logical(const GMARK_CSS_Flow * flow, GLAY_Unit w, GLAY_Unit h, const GLAY_PhysicalRect * p, bool * clamped) {
  GLAY_LogicalRect out;
  GMARK_CSS_Side sides[2] = {gmark_css_flow_inline_side(flow, false), gmark_css_flow_block_side(flow, false)};
  GLAY_Unit * offs[2] = {&out.offset.inline_offset, &out.offset.block_offset};
  GLAY_Unit * sizes[2] = {&out.size.inline_size, &out.size.block_size};
  for (int i = 0; i < 2; i++) {
    switch (sides[i]) {
    case GMARK_CSS_SIDE_LEFT:
      *offs[i] = p->x;
      *sizes[i] = p->width;
      break;
    case GMARK_CSS_SIDE_RIGHT:
      *offs[i] = glay_unit_sub(glay_unit_sub(w, p->x, clamped), p->width, clamped);
      *sizes[i] = p->width;
      break;
    case GMARK_CSS_SIDE_TOP:
      *offs[i] = p->y;
      *sizes[i] = p->height;
      break;
    default:
      *offs[i] = glay_unit_sub(glay_unit_sub(h, p->y, clamped), p->height, clamped);
      *sizes[i] = p->height;
      break;
    }
  }
  return out;
}

GLAY_LogicalRect glay__fragment_contribution(const GLAY_Fragment * child, GLAY_LogicalOffset at, const GMARK_CSS_Flow * flow,
    GLAY_LogicalSize parent, bool * clamped) {
  GLAY_LogicalRect box, own;
  GLAY_PhysicalRect p, origin;
  GLAY_Unit cw, ch, pw, ph;
  if (child->has_scroll && child->scroll.scroll_container) {
    box.offset.inline_offset = glay_unit_zero();
    box.offset.block_offset = glay_unit_zero();
    box.size = child->size;
  }
  else {
    box = child->overflow;
  }
  physical_size(&child->flow, child->size, &cw, &ch);
  physical_size(flow, parent, &pw, &ph);
  memset(&p, 0, sizeof p);
  memset(&origin, 0, sizeof origin);
  (void)glay_logical_to_physical(&child->flow, cw, ch, &box, &p, clamped);
  /* Where the child's border box lies in the parent, physically. */
  own.offset = at;
  own.size = glay_fragment_size_in(child, flow);
  (void)glay_logical_to_physical(flow, pw, ph, &own, &origin, clamped);
  p.x = glay_unit_add(p.x, origin.x, clamped);
  p.y = glay_unit_add(p.y, origin.y, clamped);
  return to_logical(flow, pw, ph, &p, clamped);
}

void glay__fragment_builder_children_overflow(const GLAY_FragmentBuilder * builder, GLAY_LogicalRect * acc, bool * clamped) {
  for (size_t i = 0; i < builder->child_count; i++) {
    GLAY_LogicalRect r = glay__fragment_contribution(builder->children[i].fragment, builder->children[i].offset, &builder->flow,
        builder->size, clamped);
    glay__logical_rect_union(acc, &r, clamped);
  }
}

void glay_fragment_builder_set_clamped(GLAY_FragmentBuilder * builder, bool clamped) {
  builder->clamped = clamped;
}

void glay_fragment_builder_set_break_token(GLAY_FragmentBuilder * builder, GLAY_BreakToken * token) {
  GLAY_BreakToken * old = builder->break_token;
  builder->break_token = glay_break_token_ref(token);
  glay_break_token_unref(old);
}

void glay_fragment_builder_discard(GLAY_FragmentBuilder * builder) {
  size_t i;
  if (!builder) {
    return;
  }
  for (i = 0; i < builder->child_count; i++) {
    glay_fragment_unref(builder->children[i].fragment);
  }
  glay_break_token_unref(builder->break_token);
  if (builder->release) {
    builder->release(builder->attachment);
  }
  builder->allocator->free_fn(builder->allocator->ctx, builder->children);
  builder->allocator->free_fn(builder->allocator->ctx, builder);
}

GLAY_Result glay_fragment_builder_finish(GLAY_FragmentBuilder * builder, GLAY_Fragment ** out, GLAY_Error * error) {
  GLAY_Fragment * f;
  const GLAY_Allocator * a;
  if (!builder || !out) {
    fail(error, GLAY_ERR_INVALID, "Finishing a fragment needs the builder and somewhere to put the fragment", NULL);
    glay_fragment_builder_discard(builder);
    return GLAY_ERR_INVALID;
  }
  a = builder->allocator;
  f = (GLAY_Fragment *)a->malloc_fn(a->ctx, sizeof(GLAY_Fragment) + builder->child_count * sizeof(Child));
  if (!f) {
    fail(error, GLAY_ERR_OOM, "Out of memory sealing a fragment", NULL);
    glay_fragment_builder_discard(builder);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&f->refs, 1);
  f->allocator = a;
  f->box = builder->box;
  f->flow = builder->flow;
  f->size = builder->size;
  f->baselines = builder->baselines;
  f->has_scroll = builder->has_scroll;
  f->scroll = builder->scroll;
  if (builder->has_overflow) {
    f->overflow = builder->overflow;
  }
  else {
    /* CSS Overflow 3, 2.2: a box's scrollable overflow is its own border box and what each child adds to it. */
    bool clamped = false;
    f->overflow.offset.inline_offset = glay_unit_zero();
    f->overflow.offset.block_offset = glay_unit_zero();
    f->overflow.size = builder->size;
    glay__fragment_builder_children_overflow(builder, &f->overflow, &clamped);
    builder->clamped = builder->clamped || clamped;
  }
  f->clamped = builder->clamped;
  f->break_token = builder->break_token; /* the builder's reference moves */
  f->attachment = builder->attachment;   /* and so does its attachment */
  f->release = builder->release;
  f->next_free = NULL;
  f->child_count = builder->child_count;
  if (builder->child_count) {
    memcpy(f->children, builder->children, builder->child_count * sizeof(Child)); /* the references move */
  }
  a->free_fn(a->ctx, builder->children);
  a->free_fn(a->ctx, builder);
  *out = f;
  return GLAY_OK;
}

GLAY_Fragment * glay_fragment_ref(GLAY_Fragment * fragment) {
  if (fragment) {
    gcu_atomic_size_fetch_add(&fragment->refs, 1);
  }
  return fragment;
}

void glay_fragment_unref(GLAY_Fragment * fragment) {
  GLAY_Fragment * list;
  if (!fragment || gcu_atomic_size_fetch_sub(&fragment->refs, 1) != 1) {
    return;
  }
  fragment->next_free = NULL;
  list = fragment;
  while (list) {
    GLAY_Fragment * f = list;
    size_t i;
    list = f->next_free;
    for (i = 0; i < f->child_count; i++) {
      GLAY_Fragment * c = f->children[i].fragment;
      if (gcu_atomic_size_fetch_sub(&c->refs, 1) == 1) {
        c->next_free = list;
        list = c;
      }
    }
    glay_break_token_unref(f->break_token);
    if (f->release) {
      f->release(f->attachment);
    }
    f->allocator->free_fn(f->allocator->ctx, f);
  }
}

const GLAY_Box * glay_fragment_box(const GLAY_Fragment * fragment) {
  return fragment->box;
}

const GMARK_CSS_Flow * glay_fragment_flow(const GLAY_Fragment * fragment) {
  return &fragment->flow;
}

GLAY_LogicalSize glay_fragment_size(const GLAY_Fragment * fragment) {
  return fragment->size;
}

GLAY_LogicalSize glay_fragment_size_in(const GLAY_Fragment * fragment, const GMARK_CSS_Flow * flow) {
  GLAY_LogicalSize s = fragment->size;
  if (glay_flow_inline_is_horizontal(&fragment->flow) != glay_flow_inline_is_horizontal(flow)) {
    GLAY_Unit t = s.inline_size;
    s.inline_size = s.block_size;
    s.block_size = t;
  }
  return s;
}

size_t glay_fragment_child_count(const GLAY_Fragment * fragment) {
  return fragment->child_count;
}

const GLAY_Fragment * glay_fragment_child(const GLAY_Fragment * fragment, size_t index) {
  return index < fragment->child_count ? fragment->children[index].fragment : NULL;
}

GLAY_LogicalOffset glay_fragment_child_offset(const GLAY_Fragment * fragment, size_t index) {
  GLAY_LogicalOffset zero;
  if (index < fragment->child_count) {
    return fragment->children[index].offset;
  }
  zero.inline_offset = glay_unit_zero();
  zero.block_offset = glay_unit_zero();
  return zero;
}

GLAY_Baselines glay_fragment_baselines(const GLAY_Fragment * fragment) {
  return fragment->baselines;
}

GLAY_LogicalRect glay_fragment_overflow(const GLAY_Fragment * fragment) {
  return fragment->overflow;
}

bool glay_fragment_clamped(const GLAY_Fragment * fragment) {
  return fragment->clamped;
}

const GLAY_FragmentScroll * glay_fragment_scroll(const GLAY_Fragment * fragment) {
  return fragment && fragment->has_scroll ? &fragment->scroll : NULL;
}

bool glay_fragment_scrolling_area(const GLAY_Fragment * fragment, GLAY_LogicalRect * out) {
  const GLAY_FragmentScroll * s = glay_fragment_scroll(fragment);
  GLAY_Unit is, bs, ie, be, oie, obe;
  bool clamped = false;
  if (!s || !s->scroll_container || !out) {
    return false;
  }
  is = s->scrollport.offset.inline_offset;
  bs = s->scrollport.offset.block_offset;
  ie = glay_unit_add(is, s->scrollport.size.inline_size, &clamped);
  be = glay_unit_add(bs, s->scrollport.size.block_size, &clamped);
  oie = glay_unit_add(fragment->overflow.offset.inline_offset, fragment->overflow.size.inline_size, &clamped);
  obe = glay_unit_add(fragment->overflow.offset.block_offset, fragment->overflow.size.block_size, &clamped);
  out->offset = s->scrollport.offset;
  out->size.inline_size = glay_unit_sub(glay_unit_max_of(ie, oie), is, &clamped);
  out->size.block_size = glay_unit_sub(glay_unit_max_of(be, obe), bs, &clamped);
  return true;
}

const GLAY_BreakToken * glay_fragment_break_token(const GLAY_Fragment * fragment) {
  return fragment->break_token;
}

/* ---- results ---- */

/** The space a result was made for, owned by the result: its exclusions referenced, its environment copied. */
typedef struct Key {
  GLAY_ConstraintSpace space;
  GLAY_Environment environment;
} Key;

static GLAY_Result check_key(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error) {
  GLAY_Result r;
  if (!deps || !key) {
    fail(error, GLAY_ERR_INVALID, "A result needs its dependency report and the space it was made for", NULL);
    return GLAY_ERR_INVALID;
  }
  r = glay_space_check(key, error);
  if (r != GLAY_OK) {
    return r;
  }
  return glay_deps_check(deps, key, error);
}

static void key_take(Key * k, const GLAY_ConstraintSpace * key) {
  k->space = *key;
  k->space.exclusions = glay_exclusions_ref(key->exclusions);
  if (key->environment) {
    k->environment = *key->environment;
    k->space.environment = &k->environment;
  }
}

static void key_drop(Key * k) {
  glay_exclusions_unref(k->space.exclusions);
}

struct GLAY_LayoutResult {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_Fragment * fragment;
  GLAY_LayoutOutputs outputs;
  GLAY_Dependencies deps;
  Key key;
  GLAY_OutOfFlow out_of_flow[];
};

GLAY_Result glay_layout_result_create(const GLAY_Allocator * allocator, GLAY_Fragment * fragment,
    const GLAY_LayoutOutputs * outputs, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_LayoutResult ** out, GLAY_Error * error) {
  GLAY_LayoutResult * r;
  GLAY_Result status;
  size_t n = outputs ? outputs->out_of_flow_count : 0;
  size_t i;
  if (!fragment || !out) {
    fail(error, GLAY_ERR_INVALID, "A layout result needs a fragment and somewhere to go", NULL);
    return GLAY_ERR_INVALID;
  }
  if (n && !outputs->out_of_flow) {
    fail(error, GLAY_ERR_INVALID, "The out-of-flow list is NULL with a count", "out_of_flow");
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < n; i++) {
    if (!outputs->out_of_flow[i].box) {
      fail(error, GLAY_ERR_INVALID, "An out-of-flow entry has no box", "out_of_flow");
      return GLAY_ERR_INVALID;
    }
  }
  if (outputs && (glay_unit_cmp(outputs->start_margin_strut.positive, glay_unit_zero()) < 0 ||
                     glay_unit_cmp(outputs->start_margin_strut.negative, glay_unit_zero()) > 0)) {
    fail(error, GLAY_ERR_INVALID, "The start margin strut's positive part is negative or its negative part positive", "start_margin_strut");
    return GLAY_ERR_INVALID;
  }
  if (outputs && (glay_unit_cmp(outputs->end_margin_strut.positive, glay_unit_zero()) < 0 ||
                     glay_unit_cmp(outputs->end_margin_strut.negative, glay_unit_zero()) > 0)) {
    fail(error, GLAY_ERR_INVALID, "The end margin strut's positive part is negative or its negative part positive", "end_margin_strut");
    return GLAY_ERR_INVALID;
  }
  status = check_key(deps, key, error);
  if (status != GLAY_OK) {
    return status;
  }
  if (n > (SIZE_MAX - sizeof(GLAY_LayoutResult)) / sizeof(GLAY_OutOfFlow)) {
    fail(error, GLAY_ERR_OOM, "The out-of-flow list is too long to allocate", NULL);
    return GLAY_ERR_OOM;
  }
  allocator = pick(allocator);
  r = (GLAY_LayoutResult *)allocator->calloc_fn(allocator->ctx, 1, sizeof(GLAY_LayoutResult) + n * sizeof(GLAY_OutOfFlow));
  if (!r) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a layout result", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = allocator;
  r->fragment = glay_fragment_ref(fragment);
  if (outputs) {
    r->outputs = *outputs;
    r->outputs.exclusions = glay_exclusions_ref(outputs->exclusions);
  }
  if (n) {
    memcpy(r->out_of_flow, outputs->out_of_flow, n * sizeof(GLAY_OutOfFlow));
  }
  r->outputs.out_of_flow = n ? r->out_of_flow : NULL;
  r->outputs.out_of_flow_count = n;
  r->deps = *deps;
  key_take(&r->key, key);
  *out = r;
  return GLAY_OK;
}

GLAY_LayoutResult * glay_layout_result_ref(GLAY_LayoutResult * result) {
  if (result) {
    gcu_atomic_size_fetch_add(&result->refs, 1);
  }
  return result;
}

void glay_layout_result_unref(GLAY_LayoutResult * result) {
  if (!result || gcu_atomic_size_fetch_sub(&result->refs, 1) != 1) {
    return;
  }
  glay_fragment_unref(result->fragment);
  glay_exclusions_unref(result->outputs.exclusions);
  key_drop(&result->key);
  result->allocator->free_fn(result->allocator->ctx, result);
}

const GLAY_Fragment * glay_layout_result_fragment(const GLAY_LayoutResult * result) {
  return result->fragment;
}

const GLAY_LayoutOutputs * glay_layout_result_outputs(const GLAY_LayoutResult * result) {
  return &result->outputs;
}

const GLAY_Dependencies * glay_layout_result_deps(const GLAY_LayoutResult * result) {
  return &result->deps;
}

const GLAY_ConstraintSpace * glay_layout_result_key(const GLAY_LayoutResult * result) {
  return &result->key.space;
}

bool glay_layout_result_admits(const GLAY_LayoutResult * result, const GLAY_ConstraintSpace * space) {
  return glay_deps_admits(&result->deps, &result->key.space, space);
}

struct GLAY_MeasureResult {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  GLAY_Unit min_content;
  GLAY_Unit max_content;
  bool clamped;
  GLAY_Dependencies deps;
  Key key;
};

GLAY_Result glay_measure_result_create(const GLAY_Allocator * allocator, GLAY_Unit min_content,
    GLAY_Unit max_content, bool clamped, const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    GLAY_MeasureResult ** out, GLAY_Error * error) {
  GLAY_MeasureResult * r;
  GLAY_Result status;
  if (!out || negative(min_content) || glay_unit_cmp(max_content, min_content) < 0) {
    fail(error, GLAY_ERR_INVALID, "A measure result needs somewhere to go, a non-negative min-content size and a max-content size at least as large", NULL);
    return GLAY_ERR_INVALID;
  }
  status = check_key(deps, key, error);
  if (status != GLAY_OK) {
    return status;
  }
  allocator = pick(allocator);
  r = (GLAY_MeasureResult *)allocator->calloc_fn(allocator->ctx, 1, sizeof(*r));
  if (!r) {
    fail(error, GLAY_ERR_OOM, "Out of memory making a measure result", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&r->refs, 1);
  r->allocator = allocator;
  r->min_content = min_content;
  r->max_content = max_content;
  r->clamped = clamped;
  r->deps = *deps;
  key_take(&r->key, key);
  *out = r;
  return GLAY_OK;
}

GLAY_MeasureResult * glay_measure_result_ref(GLAY_MeasureResult * result) {
  if (result) {
    gcu_atomic_size_fetch_add(&result->refs, 1);
  }
  return result;
}

void glay_measure_result_unref(GLAY_MeasureResult * result) {
  if (!result || gcu_atomic_size_fetch_sub(&result->refs, 1) != 1) {
    return;
  }
  key_drop(&result->key);
  result->allocator->free_fn(result->allocator->ctx, result);
}

GLAY_Unit glay_measure_result_min_content(const GLAY_MeasureResult * result) {
  return result->min_content;
}

GLAY_Unit glay_measure_result_max_content(const GLAY_MeasureResult * result) {
  return result->max_content;
}

bool glay_measure_result_clamped(const GLAY_MeasureResult * result) {
  return result->clamped;
}

const GLAY_Dependencies * glay_measure_result_deps(const GLAY_MeasureResult * result) {
  return &result->deps;
}

const GLAY_ConstraintSpace * glay_measure_result_key(const GLAY_MeasureResult * result) {
  return &result->key.space;
}

bool glay_measure_result_admits(const GLAY_MeasureResult * result, const GLAY_ConstraintSpace * space) {
  return glay_deps_admits(&result->deps, &result->key.space, space);
}

GLAY_Unit glay_fit_content(GLAY_Unit min_content, GLAY_Unit max_content, GLAY_Size available) {
  switch (available.kind) {
    case GLAY_SIZE_DEFINITE:
      return glay_unit_min_of(max_content, glay_unit_max_of(min_content, available.value));
    case GLAY_SIZE_MIN_CONTENT:
      return glay_unit_min_of(max_content, glay_unit_max_of(min_content, glay_unit_zero()));
    default: /* a max-content constraint or indefinite space: the stretch-fit size is infinite */
      return max_content;
  }
}
