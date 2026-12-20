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
 * Logical geometry, the constraint space, the exclusion space and the dependency report
 * (geometry.h, space.h, deps.h).
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/cutil/atomic.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/layout/space.h>

#include "box_internal.h"

#include <stdint.h>
#include <string.h>

static void fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
}

static bool flow_valid(const GMARK_CSS_Flow * flow) {
  return (int)flow->writing_mode >= (int)GMARK_CSS_WRITING_MODE_HORIZONTAL_TB &&
      (int)flow->writing_mode <= (int)GMARK_CSS_WRITING_MODE_SIDEWAYS_LR &&
      ((int)flow->direction == (int)GMARK_CSS_DIRECTION_LTR || (int)flow->direction == (int)GMARK_CSS_DIRECTION_RTL) &&
      (int)flow->text_orientation >= (int)GMARK_CSS_TEXT_ORIENTATION_MIXED &&
      (int)flow->text_orientation <= (int)GMARK_CSS_TEXT_ORIENTATION_SIDEWAYS;
}

/* ---- geometry ---- */

bool glay_flow_inline_is_horizontal(const GMARK_CSS_Flow * flow) {
  return gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
}

/** The start of one axis on the page: an offset from that edge if it is top or left, else from the far edge. */
static GLAY_Unit place(GMARK_CSS_Side start, GLAY_Unit extent, GLAY_Unit offset, GLAY_Unit size, bool * clamped) {
  if (start == GMARK_CSS_SIDE_TOP || start == GMARK_CSS_SIDE_LEFT) {
    return offset;
  }
  return glay_unit_sub(glay_unit_sub(extent, offset, clamped), size, clamped);
}

GLAY_Result glay_logical_to_physical(const GMARK_CSS_Flow * flow, GLAY_Unit container_width,
    GLAY_Unit container_height, const GLAY_LogicalRect * rect, GLAY_PhysicalRect * out, bool * clamped) {
  GMARK_CSS_Side inline_start;
  GMARK_CSS_Side block_start;
  if (!flow || !rect || !out || !flow_valid(flow)) {
    return GLAY_ERR_INVALID;
  }
  inline_start = gmark_css_flow_inline_side(flow, false);
  block_start = gmark_css_flow_block_side(flow, false);
  if (glay_flow_inline_is_horizontal(flow)) {
    out->width = rect->size.inline_size;
    out->height = rect->size.block_size;
    out->x = place(inline_start, container_width, rect->offset.inline_offset, rect->size.inline_size, clamped);
    out->y = place(block_start, container_height, rect->offset.block_offset, rect->size.block_size, clamped);
  }
  else {
    out->width = rect->size.block_size;
    out->height = rect->size.inline_size;
    out->x = place(block_start, container_width, rect->offset.block_offset, rect->size.block_size, clamped);
    out->y = place(inline_start, container_height, rect->offset.inline_offset, rect->size.inline_size, clamped);
  }
  return GLAY_OK;
}

/* ---- margin strut ---- */

void glay_margin_strut_append(GLAY_MarginStrut * strut, GLAY_Unit margin) {
  if (glay_unit_cmp(margin, glay_unit_zero()) > 0) {
    strut->positive = glay_unit_max_of(strut->positive, margin);
  }
  else {
    strut->negative = glay_unit_min_of(strut->negative, margin);
  }
}

GLAY_Unit glay_margin_strut_sum(const GLAY_MarginStrut * strut) {
  return glay_unit_add(strut->positive, strut->negative, NULL);
}

/* ---- exclusion space ---- */

struct GLAY_ExclusionSpace {
  GCU_Atomic_Size refs;
  const GLAY_Allocator * allocator;
  size_t count;
  GLAY_Exclusion items[];
};

GLAY_Result glay_exclusions_create(const GLAY_Allocator * allocator, const GLAY_Exclusion * list,
    size_t count, GLAY_ExclusionSpace ** out, GLAY_Error * error) {
  GLAY_ExclusionSpace * s;
  size_t i;
  if (!out || (count && !list)) {
    fail(error, GLAY_ERR_INVALID, "An exclusion space needs somewhere to go, and a list when it has a count", NULL);
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < count; i++) {
    if (glay_unit_cmp(list[i].rect.size.inline_size, glay_unit_zero()) < 0 ||
        glay_unit_cmp(list[i].rect.size.block_size, glay_unit_zero()) < 0) {
      fail(error, GLAY_ERR_INVALID, "An exclusion has a negative size", "rect");
      return GLAY_ERR_INVALID;
    }
    if ((int)list[i].side != (int)GLAY_EXCLUSION_INLINE_START && (int)list[i].side != (int)GLAY_EXCLUSION_INLINE_END) {
      fail(error, GLAY_ERR_INVALID, "An exclusion's side is outside the enumeration", "side");
      return GLAY_ERR_INVALID;
    }
  }
  if (count > (SIZE_MAX - sizeof(GLAY_ExclusionSpace)) / sizeof(GLAY_Exclusion)) {
    fail(error, GLAY_ERR_OOM, "The exclusion list is too long to allocate", NULL);
    return GLAY_ERR_OOM;
  }
  if (!allocator) {
    allocator = glay_allocator_default();
  }
  s = (GLAY_ExclusionSpace *)allocator->malloc_fn(allocator->ctx, sizeof(GLAY_ExclusionSpace) + count * sizeof(GLAY_Exclusion));
  if (!s) {
    fail(error, GLAY_ERR_OOM, "Out of memory making an exclusion space", NULL);
    return GLAY_ERR_OOM;
  }
  gcu_atomic_size_init(&s->refs, 1);
  s->allocator = allocator;
  s->count = count;
  if (count) {
    memcpy(s->items, list, count * sizeof(GLAY_Exclusion));
  }
  *out = s;
  return GLAY_OK;
}

GLAY_ExclusionSpace * glay_exclusions_ref(GLAY_ExclusionSpace * space) {
  if (space) {
    gcu_atomic_size_fetch_add(&space->refs, 1);
  }
  return space;
}

void glay_exclusions_unref(GLAY_ExclusionSpace * space) {
  if (space && gcu_atomic_size_fetch_sub(&space->refs, 1) == 1) {
    space->allocator->free_fn(space->allocator->ctx, space);
  }
}

size_t glay_exclusions_count(const GLAY_ExclusionSpace * space) {
  return space ? space->count : 0;
}

const GLAY_Exclusion * glay_exclusions_at(const GLAY_ExclusionSpace * space, size_t index) {
  return (space && index < space->count) ? &space->items[index] : NULL;
}

static bool rect_equal(const GLAY_LogicalRect * a, const GLAY_LogicalRect * b) {
  return glay_unit_cmp(a->offset.inline_offset, b->offset.inline_offset) == 0 &&
      glay_unit_cmp(a->offset.block_offset, b->offset.block_offset) == 0 &&
      glay_unit_cmp(a->size.inline_size, b->size.inline_size) == 0 &&
      glay_unit_cmp(a->size.block_size, b->size.block_size) == 0;
}

bool glay_exclusions_equal(const GLAY_ExclusionSpace * a, const GLAY_ExclusionSpace * b) {
  size_t i;
  size_t n = glay_exclusions_count(a);
  if (a == b) {
    return true;
  }
  if (n != glay_exclusions_count(b)) {
    return false;
  }
  for (i = 0; i < n; i++) {
    if (a->items[i].side != b->items[i].side || !rect_equal(&a->items[i].rect, &b->items[i].rect)) {
      return false;
    }
  }
  return true;
}

/* ---- environment and space ---- */

double glay__device_pixel_ratio(const GLAY_Environment * env) {
  double d = env ? env->device_pixel_ratio : 0;
  return d > 0 && d <= 1e6 ? d : 1.0; /* NaN fails both */
}

bool glay_environment_equal(const GLAY_Environment * a, const GLAY_Environment * b) {
  if (a == b) {
    return true;
  }
  if (!a || !b) {
    return false;
  }
  return a->version == b->version && glay_unit_cmp(a->viewport_width, b->viewport_width) == 0 &&
      glay_unit_cmp(a->viewport_height, b->viewport_height) == 0 &&
      glay_unit_cmp(a->scrollbar_thickness, b->scrollbar_thickness) == 0 &&
      glay_unit_cmp(a->scrollbar_thin_thickness, b->scrollbar_thin_thickness) == 0 &&
      a->scrollbar_placement == b->scrollbar_placement && a->view == b->view &&
      glay__device_pixel_ratio(a) == glay__device_pixel_ratio(b);
}

void glay_space_init(GLAY_ConstraintSpace * space) {
  memset(space, 0, sizeof(*space));
  space->size = sizeof(*space);
}

static const char * const field_names[GLAY_FIELD_COUNT] = {
  "available_inline", "available_block", "percent_inline", "percent_block", "fixed_inline", "fixed_block",
  "flow", "bfc_offset", "exclusions", "margin_strut", "fragmentainer", "environment", "line_clamp",
  "scrollport", "text_group", "flex_block",
};

const char * glay_space_field_name(GLAY_SpaceField field) {
  return ((int)field >= 0 && (int)field < (int)GLAY_FIELD_COUNT) ? field_names[field] : NULL;
}

const GLAY_Size * glay_space_size_field(const GLAY_ConstraintSpace * space, GLAY_SpaceField field) {
  switch (field) {
    case GLAY_FIELD_AVAILABLE_INLINE: return &space->available_inline;
    case GLAY_FIELD_AVAILABLE_BLOCK: return &space->available_block;
    case GLAY_FIELD_PERCENT_INLINE: return &space->percent_inline;
    case GLAY_FIELD_PERCENT_BLOCK: return &space->percent_block;
    case GLAY_FIELD_FIXED_INLINE: return &space->fixed_inline;
    case GLAY_FIELD_FIXED_BLOCK: return &space->fixed_block;
    default: return NULL;
  }
}

GLAY_Result glay_space_check(const GLAY_ConstraintSpace * space, GLAY_Error * error) {
  int f;
  if (!space || space->size != sizeof(*space)) {
    fail(error, GLAY_ERR_INVALID, "A constraint space must come from glay_space_init()", "size");
    return GLAY_ERR_INVALID;
  }
  if (!flow_valid(&space->flow)) {
    fail(error, GLAY_ERR_INVALID, "The space's writing mode is outside markup's enumerations", "flow");
    return GLAY_ERR_INVALID;
  }
  for (f = 0; f < GLAY_FIELD_SIZE_COUNT; f++) {
    const GLAY_Size * s = glay_space_size_field(space, (GLAY_SpaceField)f);
    bool available = f <= (int)GLAY_FIELD_AVAILABLE_BLOCK;
    int k = (int)s->kind;
    if (k < (int)GLAY_SIZE_INDEFINITE || k > (int)(available ? GLAY_SIZE_MAX_CONTENT : GLAY_SIZE_DEFINITE)) {
      fail(error, GLAY_ERR_INVALID, "A size has a kind it cannot have", field_names[f]);
      return GLAY_ERR_INVALID;
    }
    if (s->kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(s->value, glay_unit_zero()) < 0) {
      fail(error, GLAY_ERR_INVALID, "A definite size is negative", field_names[f]);
      return GLAY_ERR_INVALID;
    }
  }
  {
    const GLAY_Size * sp[2] = {&space->scrollport.inline_size, &space->scrollport.block_size};
    for (f = 0; f < 2; f++) {
      if ((int)sp[f]->kind < (int)GLAY_SIZE_INDEFINITE || (int)sp[f]->kind > (int)GLAY_SIZE_DEFINITE ||
          (sp[f]->kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(sp[f]->value, glay_unit_zero()) < 0)) {
        fail(error, GLAY_ERR_INVALID, "A scrollport size is neither definite nor indefinite, or is negative", "scrollport");
        return GLAY_ERR_INVALID;
      }
    }
  }
  if (glay_unit_cmp(space->margin_strut.positive, glay_unit_zero()) < 0 ||
      glay_unit_cmp(space->margin_strut.negative, glay_unit_zero()) > 0) {
    fail(error, GLAY_ERR_INVALID, "A margin strut's positive part is negative or its negative part positive", "margin_strut");
    return GLAY_ERR_INVALID;
  }
  if (space->text_group.align > GLAY_TEXT_GROUP_CENTER || glay_unit_cmp(space->text_group.space, glay_unit_zero()) < 0) {
    fail(error, GLAY_ERR_INVALID, "A text group's alignment is unknown or its space negative", "text_group");
    return GLAY_ERR_INVALID;
  }
  if (space->flex_block > GLAY_FLEX_BLOCK_CONTENT) {
    fail(error, GLAY_ERR_INVALID, "A flex block mode is unknown", "flex_block");
    return GLAY_ERR_INVALID;
  }
  if ((int)space->fragmentainer.kind < (int)GLAY_FRAGMENTATION_NONE ||
      (int)space->fragmentainer.kind > (int)GLAY_FRAGMENTATION_REGION ||
      (space->fragmentainer.kind != GLAY_FRAGMENTATION_NONE &&
          (glay_unit_cmp(space->fragmentainer.block_size, glay_unit_zero()) < 0 ||
              glay_unit_cmp(space->fragmentainer.block_offset, glay_unit_zero()) < 0))) {
    fail(error, GLAY_ERR_INVALID, "The fragmentainer's kind is unknown or a size is negative", "fragmentainer");
    return GLAY_ERR_INVALID;
  }
  return GLAY_OK;
}

/* ---- dependency report ---- */

#define ALL_FIELDS ((uint32_t)((1u << GLAY_FIELD_COUNT) - 1u))

void glay_deps_init(GLAY_Dependencies * deps) {
  int f;
  deps->fields = 0;
  for (f = 0; f < GLAY_FIELD_SIZE_COUNT; f++) {
    deps->lo[f] = glay_unit_min();
    deps->hi[f] = glay_unit_max();
  }
}

static bool is_field(GLAY_SpaceField field) {
  return (int)field >= 0 && (int)field < (int)GLAY_FIELD_COUNT;
}

static bool is_size_field(GLAY_SpaceField field) {
  return (int)field >= 0 && (int)field < GLAY_FIELD_SIZE_COUNT;
}

/** Narrow field f's interval to its intersection with [lo, hi]; an empty result stays empty and admits nothing. */
static void narrow(GLAY_Dependencies * deps, int f, GLAY_Unit lo, GLAY_Unit hi) {
  if (deps->fields & (1u << f)) {
    deps->lo[f] = glay_unit_max_of(deps->lo[f], lo);
    deps->hi[f] = glay_unit_min_of(deps->hi[f], hi);
  }
  else {
    deps->fields |= 1u << f;
    deps->lo[f] = lo;
    deps->hi[f] = hi;
  }
}

GLAY_Result glay_deps_exact(GLAY_Dependencies * deps, GLAY_SpaceField field, GLAY_Unit at) {
  if (!is_field(field)) {
    return GLAY_ERR_INVALID;
  }
  if (is_size_field(field)) {
    narrow(deps, (int)field, at, at);
  }
  else {
    deps->fields |= 1u << (int)field;
  }
  return GLAY_OK;
}

GLAY_Result glay_deps_range(GLAY_Dependencies * deps, GLAY_SpaceField field, GLAY_Unit lo, GLAY_Unit hi) {
  if (!is_size_field(field) || glay_unit_cmp(lo, hi) > 0) {
    return GLAY_ERR_INVALID;
  }
  narrow(deps, (int)field, lo, hi);
  return GLAY_OK;
}

bool glay_deps_has(const GLAY_Dependencies * deps, GLAY_SpaceField field) {
  return is_field(field) && (deps->fields & (1u << (int)field)) != 0;
}

void glay_deps_merge(GLAY_Dependencies * into, const GLAY_Dependencies * from) {
  int f;
  for (f = 0; f < GLAY_FIELD_COUNT; f++) {
    if (!(from->fields & (1u << f))) {
      continue;
    }
    if (f < GLAY_FIELD_SIZE_COUNT) {
      narrow(into, f, from->lo[f], from->hi[f]);
    }
    else {
      into->fields |= 1u << f;
    }
  }
  into->fields |= from->fields & ~ALL_FIELDS; /* keep a malformed bit visible to glay_deps_check() */
}

GLAY_Result glay_deps_check(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error) {
  int f;
  if (deps->fields & ~ALL_FIELDS) {
    fail(error, GLAY_ERR_INTERNAL, "A dependency report names a field that does not exist", NULL);
    return GLAY_ERR_INTERNAL;
  }
  for (f = 0; f < GLAY_FIELD_SIZE_COUNT; f++) {
    const GLAY_Size * s;
    if (!(deps->fields & (1u << f))) {
      continue;
    }
    s = glay_space_size_field(key, (GLAY_SpaceField)f);
    /* An empty interval holds no value, so this also catches two disjoint reads of one field. An
       interval under a kind that is not definite is never read, by this or by glay_deps_admits(). */
    if (s->kind == GLAY_SIZE_DEFINITE &&
        (glay_unit_cmp(s->value, deps->lo[f]) < 0 || glay_unit_cmp(s->value, deps->hi[f]) > 0)) {
      fail(error, GLAY_ERR_INTERNAL, "A dependency report's interval does not hold the space it was made for", field_names[f]);
      return GLAY_ERR_INTERNAL;
    }
  }
  return GLAY_OK;
}

/* Two sizes are the same input: the same kind, and the same value where that is read (definite). */
static bool size_equal(const GLAY_Size * a, const GLAY_Size * b) {
  return a->kind == b->kind && (a->kind != GLAY_SIZE_DEFINITE || glay_unit_cmp(a->value, b->value) == 0);
}

bool glay_deps_admits(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    const GLAY_ConstraintSpace * space) {
  int f;
  if (glay_deps_check(deps, key, NULL) != GLAY_OK) {
    return false;
  }
  for (f = 0; f < GLAY_FIELD_COUNT; f++) {
    if (!(deps->fields & (1u << f))) {
      continue;
    }
    if (f < GLAY_FIELD_SIZE_COUNT) {
      const GLAY_Size * a = glay_space_size_field(key, (GLAY_SpaceField)f);
      const GLAY_Size * b = glay_space_size_field(space, (GLAY_SpaceField)f);
      if (a->kind != b->kind) {
        return false;
      }
      if (b->kind == GLAY_SIZE_DEFINITE &&
          (glay_unit_cmp(b->value, deps->lo[f]) < 0 || glay_unit_cmp(b->value, deps->hi[f]) > 0)) {
        return false;
      }
      continue;
    }
    switch ((GLAY_SpaceField)f) {
      case GLAY_FIELD_FLOW:
        if (key->flow.writing_mode != space->flow.writing_mode || key->flow.direction != space->flow.direction ||
            key->flow.text_orientation != space->flow.text_orientation) {
          return false;
        }
        break;
      case GLAY_FIELD_BFC_OFFSET:
        if (glay_unit_cmp(key->bfc_offset.inline_offset, space->bfc_offset.inline_offset) != 0 ||
            glay_unit_cmp(key->bfc_offset.block_offset, space->bfc_offset.block_offset) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_EXCLUSIONS:
        if (!glay_exclusions_equal(key->exclusions, space->exclusions)) {
          return false;
        }
        break;
      case GLAY_FIELD_MARGIN_STRUT:
        if (glay_unit_cmp(key->margin_strut.positive, space->margin_strut.positive) != 0 ||
            glay_unit_cmp(key->margin_strut.negative, space->margin_strut.negative) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_FRAGMENTAINER:
        if (key->fragmentainer.kind != space->fragmentainer.kind ||
            (key->fragmentainer.kind != GLAY_FRAGMENTATION_NONE &&
                (glay_unit_cmp(key->fragmentainer.block_size, space->fragmentainer.block_size) != 0 ||
                    glay_unit_cmp(key->fragmentainer.block_offset, space->fragmentainer.block_offset) != 0))) {
          return false;
        }
        break;
      case GLAY_FIELD_ENVIRONMENT:
        if (!glay_environment_equal(key->environment, space->environment)) {
          return false;
        }
        break;
      case GLAY_FIELD_LINE_CLAMP:
        if (key->line_clamp.active != space->line_clamp.active || key->line_clamp.lines != space->line_clamp.lines ||
            key->line_clamp.skip != space->line_clamp.skip || key->line_clamp.follows != space->line_clamp.follows) {
          return false;
        }
        break;
      case GLAY_FIELD_TEXT_GROUP:
        if (key->text_group.align != space->text_group.align ||
            glay_unit_cmp(key->text_group.space, space->text_group.space) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_FLEX_BLOCK:
        if (key->flex_block != space->flex_block) {
          return false;
        }
        break;
      case GLAY_FIELD_SCROLLPORT:
        if (!size_equal(&key->scrollport.inline_size, &space->scrollport.inline_size) ||
            !size_equal(&key->scrollport.block_size, &space->scrollport.block_size)) {
          return false;
        }
        break;
      default:
        return false;
    }
  }
  return true;
}
