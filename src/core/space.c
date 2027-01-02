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
 * Logical geometry, the constraint space and the dependency report (geometry.h, space.h, deps.h); the exclusion space
 * is in flow/exclusion.c.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/break.h>
#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/layout/space.h>
#include <ghoti.io/math/basic.h>

#include "../flow/break_internal.h"
#include "../flow/exclusion.h"
#include "../flow/placed.h"
#include "../flow/subgrid.h"
#include "../flow/wrap.h"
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

/* ---- environment and space ---- */

double glay__device_pixel_ratio(const GLAY_Environment * env) {
  double d = env ? env->device_pixel_ratio : 0;
  return d > 0 && d <= 1e6 ? d : 1.0; /* NaN fails both */
}

GLAY_Unit glay__viewport_width(const GLAY_Environment * env) {
  return glay__device(env->viewport_width, glay__device_pixel_ratio(env));
}

GLAY_Unit glay__viewport_height(const GLAY_Environment * env) {
  return glay__device(env->viewport_height, glay__device_pixel_ratio(env));
}

GLAY_Unit glay__scrollbar_thickness(const GLAY_Environment * env, bool thin) {
  const GLAY_Unit css = thin ? env->scrollbar_thin_thickness : env->scrollbar_thickness;
  /* A scrollbar is a whole number of device px thick, the nearest one and the greater of two, as both browsers have it. */
  GLAY_Unit px = glay_unit_zero();
  (void)glay_unit_from_px(gmath_floor(glay_unit_to_px(glay__device(glay_unit_max_of(css, glay_unit_zero()), glay__device_pixel_ratio(env))) + 0.5), &px, NULL);
  return px;
}

GLAY_Environment glay__environment_of(const GLAY_Environment * env, GLAY_Unit width, GLAY_Unit height) {
  const double ratio = glay__device_pixel_ratio(env);
  GLAY_Environment own = *env;
  own.viewport_width = glay_unit_from_css_px(glay_unit_to_css_px(width, ratio), 1.0, NULL);
  own.viewport_height = glay_unit_from_css_px(glay_unit_to_css_px(height, ratio), 1.0, NULL);
  return own;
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
      a->lock_icb_width == b->lock_icb_width && (!a->lock_icb_width || glay_unit_cmp(a->icb_width, b->icb_width) == 0) &&
      a->lock_icb_height == b->lock_icb_height && (!a->lock_icb_height || glay_unit_cmp(a->icb_height, b->icb_height) == 0) &&
      glay__device_pixel_ratio(a) == glay__device_pixel_ratio(b);
}

void glay_space_init(GLAY_ConstraintSpace * space) {
  memset(space, 0, sizeof(*space));
  space->size = sizeof(*space);
}

static const char * const field_names[GLAY_FIELD_COUNT] = {
  "available_inline", "available_block", "percent_inline", "percent_block", "fixed_inline", "fixed_block",
  "flow", "bfc_offset", "exclusions", "margin_strut", "fragmentainer", "environment", "line_clamp",
  "scrollport", "text_group", "flex_block", "baseline_shim", "content_inline", "subgrid",
  "fragmentainer_start", "stop_at", "cell_borders", "line_grid", "math_stretch",
  "stretch_joined",
  "cell_length",
  "table_captions",
  "character_axis",
  "wrap", "placed",
  "table_step",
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

/* Every fragmentation context's bit. */
#define ALL_CONTEXTS \
  (GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_PAGE) | GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_COLUMN) | \
      GLAY_FRAGMENTATION_BIT(GLAY_FRAGMENTATION_REGION))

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
  if ((int)space->cell_length.kind < (int)GLAY_SIZE_INDEFINITE || (int)space->cell_length.kind > (int)GLAY_SIZE_DEFINITE ||
      (space->cell_length.kind == GLAY_SIZE_DEFINITE && glay_unit_cmp(space->cell_length.value, glay_unit_zero()) < 0)) {
    fail(error, GLAY_ERR_INVALID, "A cell's length is neither definite nor indefinite, or is negative", "cell_length");
    return GLAY_ERR_INVALID;
  }
  if (glay_unit_cmp(space->table_captions, glay_unit_zero()) < 0) {
    fail(error, GLAY_ERR_INVALID, "The width a table's captions need is negative", "table_captions");
    return GLAY_ERR_INVALID;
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
  if (glay_unit_cmp(space->baseline_shim.start, glay_unit_zero()) < 0 ||
      glay_unit_cmp(space->baseline_shim.end, glay_unit_zero()) < 0) {
    fail(error, GLAY_ERR_INVALID, "A baseline shim is negative", "baseline_shim");
    return GLAY_ERR_INVALID;
  }
  if (space->flex_block > GLAY_FLEX_BLOCK_EXACT) {
    fail(error, GLAY_ERR_INVALID, "A flex block mode is unknown", "flex_block");
    return GLAY_ERR_INVALID;
  }
  if ((int)space->fragmentainer.kind < (int)GLAY_FRAGMENTATION_NONE ||
      (int)space->fragmentainer.kind > (int)GLAY_FRAGMENTATION_REGION ||
      (space->fragmentainer.kind != GLAY_FRAGMENTATION_NONE &&
          (glay_unit_cmp(space->fragmentainer.block_size, glay_unit_zero()) < 0 ||
              (space->fragmentainer.enclosing & ~(unsigned)(ALL_CONTEXTS | GLAY_BREAK_COLUMN_AROUND))))) {
    fail(error, GLAY_ERR_INVALID, "The fragmentainer's kind, or one around it, is unknown or its size is negative", "fragmentainer");
    return GLAY_ERR_INVALID;
  }
  if (space->fragmentainer_start > GLAY_FRAGMENTAINER_FIXED ||
      (space->fragmentainer_start && space->fragmentainer.kind == GLAY_FRAGMENTATION_NONE)) {
    fail(error, GLAY_ERR_INVALID, "What precedes the box in its fragmentainer is unknown, or it is in none", "fragmentainer_start");
    return GLAY_ERR_INVALID;
  }
  if (space->fragmentainer_held.kind > GLAY_SIZE_DEFINITE ||
      (space->fragmentainer_held.kind == GLAY_SIZE_DEFINITE && space->fragmentainer.kind == GLAY_FRAGMENTATION_NONE)) {
    fail(error, GLAY_ERR_INVALID, "How a box is held in its fragmentainer is unknown, or it is in none", "fragmentainer_held");
    return GLAY_ERR_INVALID;
  }
  for (f = 0; f < 4; f++) {
    if (glay_unit_cmp(space->cell_borders.width[f], glay_unit_zero()) < 0) {
      fail(error, GLAY_ERR_INVALID, "A cell's collapsed border has a negative width", "cell_borders");
      return GLAY_ERR_INVALID;
    }
  }
  if (space->line_grid.active && glay_unit_cmp(space->line_grid.pitch, glay_unit_zero()) <= 0) {
    fail(error, GLAY_ERR_INVALID, "A line grid's lines have no block size", "line_grid");
    return GLAY_ERR_INVALID;
  }
  {
    const GLAY_MathStretch * m = &space->math_stretch;
    const GLAY_Unit zero = glay_unit_zero();
    if ((int)m->kind < (int)GLAY_MATH_STRETCH_NONE || (int)m->kind > (int)GLAY_MATH_STRETCH_SHOWN ||
        (m->kind != GLAY_MATH_STRETCH_INLINE && glay_unit_cmp(m->inline_size, zero) != 0) ||
        (m->kind != GLAY_MATH_STRETCH_BLOCK && (glay_unit_cmp(m->ascent, zero) != 0 || glay_unit_cmp(m->descent, zero) != 0))) {
      fail(error, GLAY_ERR_INVALID, "A math stretch is of no known kind, or has a size its kind does not", "math_stretch");
      return GLAY_ERR_INVALID;
    }
  }
  if (space->stretch_joined & ~((1u << gmark_css_flow_block_side(&space->flow, false)) |
                                (1u << gmark_css_flow_block_side(&space->flow, true)))) {
    fail(error, GLAY_ERR_INVALID, "A margin that stretch-fit sizing counts as zero is on no block side of the flow", "stretch_joined");
    return GLAY_ERR_INVALID;
  }
  return GLAY_OK;
}

/* ---- dependency report ---- */

#define ALL_FIELDS ((uint32_t)((1u << GLAY_FIELD_COUNT) - 1u))
#define ROOM_BIT ((uint32_t)1 << GLAY_FIELD_FRAGMENTAINER)
#define BAND_BIT ((uint32_t)1 << GLAY_FIELD_EXCLUSIONS)
#define LINES_BIT ((uint32_t)1 << GLAY_FIELD_LINE_GRID)
#define LOOSE_BITS (ROOM_BIT | BAND_BIT | LINES_BIT)

void glay_deps_init(GLAY_Dependencies * deps) {
  int f;
  deps->fields = deps->loose = 0;
  deps->room = deps->clear_from = deps->clear_to = glay_unit_zero();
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
    deps->loose &= ~(1u << (int)field);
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

/* Whether a loose read of the field of `bit` has anything to add: not where it was read exactly. A first one sets the
   bits, and `*first` says so. */
static bool loosen(GLAY_Dependencies * deps, uint32_t bit, bool * first) {
  *first = !(deps->fields & bit);
  if (*first) {
    deps->fields |= bit;
    deps->loose |= bit;
  }
  return (deps->loose & bit) != 0;
}

void glay_deps_room(GLAY_Dependencies * deps, GLAY_Unit needed) {
  bool first;
  if (loosen(deps, ROOM_BIT, &first)) {
    deps->room = first ? needed : glay_unit_max_of(deps->room, needed);
  }
}

void glay_deps_clear_band(GLAY_Dependencies * deps, GLAY_Unit from, GLAY_Unit to) {
  bool first;
  if (glay_unit_cmp(from, to) >= 0) {
    return;
  }
  if (loosen(deps, BAND_BIT, &first)) {
    deps->clear_from = first ? from : glay_unit_min_of(deps->clear_from, from);
    deps->clear_to = first ? to : glay_unit_max_of(deps->clear_to, to);
  }
}

void glay_deps_whole_lines(GLAY_Dependencies * deps) {
  bool first;
  (void)loosen(deps, LINES_BIT, &first);
}

/* The questions a loose report asks, of `space`. */
/* Whether `a` and `b` stand to pages alike: a page, a fragmentainer in one, or neither. A box that reaches no break is still not
   the same box in all three: on a page what no break divides is sliced, and in one or in its columns a scroll container breaks
   (design.md section 16). */
static bool same_in_pages(const GLAY_Fragmentainer * a, const GLAY_Fragmentainer * b) {
  return glay__fragmentainer_paged(a) == glay__fragmentainer_paged(b) &&
      (a->kind == GLAY_FRAGMENTATION_PAGE) == (b->kind == GLAY_FRAGMENTATION_PAGE);
}

static bool room_left(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * space) {
  const GLAY_Fragmentainer * f = &space->fragmentainer;
  return f->kind == GLAY_FRAGMENTATION_NONE ||
      glay_unit_cmp(glay_unit_sub(f->block_size, f->block_offset, NULL), deps->room) >= 0;
}

static bool band_clear(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * space) {
  GLAY_Unit from = glay_unit_add(space->bfc_offset.block_offset, deps->clear_from, NULL);
  /* Clearance may start the box lower than the estimate. */
  GLAY_Unit lowest = space->float_state.has_clear && !space->bfc_settled
      ? glay_unit_max_of(space->bfc_offset.block_offset, space->float_state.clear_to) : space->bfc_offset.block_offset;
  GLAY_Unit to = glay_unit_add(lowest, deps->clear_to, NULL);
  return !space->exclusions ||
      glay__exclusions_in_band(space->exclusions, 0, from, glay_unit_sub(to, from, NULL), NULL) ==
      glay_exclusions_count(space->exclusions);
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
    else if (!(from->loose & (1u << f))) {
      into->fields |= 1u << f;
      into->loose &= ~(1u << f);
    }
    else if (f == GLAY_FIELD_FRAGMENTAINER) {
      glay_deps_room(into, from->room);
    }
    else if (f == GLAY_FIELD_LINE_GRID) {
      glay_deps_whole_lines(into);
    }
    else {
      glay_deps_clear_band(into, from->clear_from, from->clear_to);
    }
  }
  into->fields |= from->fields & ~ALL_FIELDS; /* keep a malformed bit visible to glay_deps_check() */
  into->loose |= from->loose & ~LOOSE_BITS;
}

GLAY_Result glay_deps_check(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key, GLAY_Error * error) {
  int f;
  if (deps->fields & ~ALL_FIELDS) {
    fail(error, GLAY_ERR_INTERNAL, "A dependency report names a field that does not exist", NULL);
    return GLAY_ERR_INTERNAL;
  }
  if (deps->loose & ~(deps->fields & LOOSE_BITS)) {
    fail(error, GLAY_ERR_INTERNAL, "A dependency report is loose of a field it did not read, or that has no loose form", NULL);
    return GLAY_ERR_INTERNAL;
  }
  if ((deps->loose & ROOM_BIT) && !room_left(deps, key)) {
    fail(error, GLAY_ERR_INTERNAL, "A dependency report needs more room than the space it was made for has", field_names[GLAY_FIELD_FRAGMENTAINER]);
    return GLAY_ERR_INTERNAL;
  }
  if ((deps->loose & BAND_BIT) && !band_clear(deps, key)) {
    fail(error, GLAY_ERR_INTERNAL, "A dependency report's band is not clear in the space it was made for", field_names[GLAY_FIELD_EXCLUSIONS]);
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

static bool float_state_equal(const GLAY_FloatState * a, const GLAY_FloatState * b) {
  return glay_unit_cmp(a->margin_base, b->margin_base) == 0 && a->has_clear == b->has_clear &&
      (!a->has_clear || glay_unit_cmp(a->clear_to, b->clear_to) == 0) && a->settle_only == b->settle_only && a->adjoining == b->adjoining;
}

bool glay__space_same(const GLAY_ConstraintSpace * a, const GLAY_ConstraintSpace * b) {
  GLAY_Dependencies all;
  glay_deps_init(&all);
  all.fields = ALL_FIELDS;
  for (int f = 0; f < GLAY_FIELD_SIZE_COUNT; f++) {
    const GLAY_Size * s = glay_space_size_field(a, (GLAY_SpaceField)f);
    if (s->kind == GLAY_SIZE_DEFINITE) {
      all.lo[f] = all.hi[f] = s->value;
    }
  }
  return glay_deps_admits(&all, a, b);
}

static bool line_grid_equal(const GLAY_LineGrid * a, const GLAY_LineGrid * b) {
  if (a->active != b->active || glay_unit_cmp(a->pitch, b->pitch) != 0 || glay_unit_cmp(a->end, b->end) != 0) {
    return false;
  }
  for (int i = 0; i < GLAY_GRID_BASELINES; i++) {
    if (glay_unit_cmp(a->baseline[i], b->baseline[i]) != 0) {
      return false;
    }
  }
  return true;
}

bool glay__line_grid_same(const GLAY_LineGrid * a, const GLAY_LineGrid * b) {
  return line_grid_equal(a, b) && glay_unit_cmp(a->offset, b->offset) == 0;
}

/* Whether the box starts in `b` where it does in `a`, but for so many whole lines of the grid. A start that is not settled is that of the
   margins and the clearance before it, which are then to be the same. */
static bool whole_lines_apart(const GLAY_ConstraintSpace * a, const GLAY_ConstraintSpace * b) {
  const GLAY_FloatState * s = &a->float_state, * t = &b->float_state;
  const int64_t by = (int64_t)glay_unit_to_raw(b->bfc_offset.block_offset) - glay_unit_to_raw(a->bfc_offset.block_offset);
  const int64_t grid = (int64_t)glay_unit_to_raw(b->line_grid.offset) - glay_unit_to_raw(a->line_grid.offset);
  if (!line_grid_equal(&a->line_grid, &b->line_grid) || a->bfc_settled != b->bfc_settled ||
      (a->line_grid.active ? (by - grid) % glay_unit_to_raw(a->line_grid.pitch) != 0 : by != grid)) {
    return false;
  }
  return a->bfc_settled ||
      (glay_unit_cmp(a->margin_strut.positive, b->margin_strut.positive) == 0 && glay_unit_cmp(a->margin_strut.negative, b->margin_strut.negative) == 0 &&
          (int64_t)glay_unit_to_raw(t->margin_base) - glay_unit_to_raw(s->margin_base) == by && s->has_clear == t->has_clear &&
          (!s->has_clear || (int64_t)glay_unit_to_raw(t->clear_to) - glay_unit_to_raw(s->clear_to) == by) && s->settle_only == t->settle_only &&
          s->adjoining == t->adjoining);
}

bool glay__fragment_within_same(const GLAY_FragmentWithin * a, const GLAY_FragmentWithin * b) {
  return a->given == b->given && a->definite == b->definite && a->limited == b->limited && a->clamps == b->clamps &&
      a->automatic == b->automatic && a->lines == b->lines && glay_unit_cmp(a->least, b->least) == 0 &&
      glay_unit_cmp(a->most, b->most) == 0;
}

bool glay_deps_admits(const GLAY_Dependencies * deps, const GLAY_ConstraintSpace * key,
    const GLAY_ConstraintSpace * space) {
  int f;
  /* `paged` is compared whatever was read: it is not of a fragmentainer the box is in, but says what the box and all it holds are, and a
     measure, which reads none, may hold columns that are another height for it (design.md section 4). */
  if (glay_deps_check(deps, key, NULL) != GLAY_OK || key->fragmentainer.paged != space->fragmentainer.paged) {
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
        if (key->bfc_settled != space->bfc_settled ||
            glay_unit_cmp(key->bfc_offset.inline_offset, space->bfc_offset.inline_offset) != 0 ||
            glay_unit_cmp(key->bfc_offset.block_offset, space->bfc_offset.block_offset) != 0 ||
            !float_state_equal(&key->float_state, &space->float_state)) {
          return false;
        }
        break;
      case GLAY_FIELD_EXCLUSIONS:
        if (deps->loose & BAND_BIT ? !band_clear(deps, space) : !glay_exclusions_equal(key->exclusions, space->exclusions)) {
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
        if (deps->loose & ROOM_BIT) {
          if (!room_left(deps, space) || key->fragmentainer.endless != space->fragmentainer.endless ||
              !same_in_pages(&key->fragmentainer, &space->fragmentainer)) {
            return false;
          }
          break;
        }
        if (key->fragmentainer.kind != space->fragmentainer.kind ||
            (key->fragmentainer.kind != GLAY_FRAGMENTATION_NONE &&
                (key->fragmentainer.enclosing != space->fragmentainer.enclosing ||
                    key->fragmentainer.spanners != space->fragmentainer.spanners ||
                    key->fragmentainer.spanned != space->fragmentainer.spanned ||
                    key->fragmentainer.spanner != space->fragmentainer.spanner ||
                    key->fragmentainer.after_spanner != space->fragmentainer.after_spanner ||
                    key->fragmentainer.before_spanner != space->fragmentainer.before_spanner ||
                    key->fragmentainer.yields != space->fragmentainer.yields ||
                    key->fragmentainer.whole_row != space->fragmentainer.whole_row ||
                    key->fragmentainer.endless != space->fragmentainer.endless ||
                    key->fragmentainer.contained != space->fragmentainer.contained ||
                    key->fragmentainer.unforced != space->fragmentainer.unforced ||
                    key->fragmentainer.later != space->fragmentainer.later ||
                    key->fragmentainer.discards != space->fragmentainer.discards ||
                    key->fragmentainer.spread != space->fragmentainer.spread ||
                    key->fragmentainer.followed != space->fragmentainer.followed ||
                    key->fragmentainer.blank != space->fragmentainer.blank ||
                    !glay__fragment_within_same(&key->fragmentainer.within, &space->fragmentainer.within) ||
                    key->fragmentainer.lines_before != space->fragmentainer.lines_before ||
                    glay_unit_cmp(key->fragmentainer.cloned_end, space->fragmentainer.cloned_end) != 0 ||
                    glay_unit_cmp(key->fragmentainer.cloned_start, space->fragmentainer.cloned_start) != 0 ||
                    glay_unit_cmp(key->fragmentainer.block_size, space->fragmentainer.block_size) != 0 ||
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
            key->line_clamp.skip != space->line_clamp.skip || key->line_clamp.follows != space->line_clamp.follows ||
            key->line_clamp.breaks != space->line_clamp.breaks || key->line_clamp.ellipsis != space->line_clamp.ellipsis ||
            key->line_clamp.keeps != space->line_clamp.keeps) {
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
      case GLAY_FIELD_BASELINE_SHIM:
        if (glay_unit_cmp(key->baseline_shim.start, space->baseline_shim.start) != 0 ||
            glay_unit_cmp(key->baseline_shim.end, space->baseline_shim.end) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_CONTENT_INLINE:
        if (key->content_inline != space->content_inline) {
          return false;
        }
        break;
      case GLAY_FIELD_SUBGRID:
        if (!glay__subgrid_equal(key->subgrid, space->subgrid)) {
          return false;
        }
        break;
      case GLAY_FIELD_FRAGMENTAINER_START:
        if (key->fragmentainer_start != space->fragmentainer_start || key->after_break != space->after_break ||
            !size_equal(&key->fragmentainer_held, &space->fragmentainer_held)) {
          return false;
        }
        break;
      case GLAY_FIELD_STOP_AT:
        if (!glay_break_point_equal(key->stop_at, space->stop_at)) {
          return false;
        }
        break;
      case GLAY_FIELD_CELL_LENGTH:
        if (key->cell_length.kind != space->cell_length.kind || (key->cell_length.kind == GLAY_SIZE_DEFINITE &&
                glay_unit_cmp(key->cell_length.value, space->cell_length.value) != 0)) {
          return false;
        }
        break;
      case GLAY_FIELD_TABLE_CAPTIONS:
        if (glay_unit_cmp(key->table_captions, space->table_captions) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_TABLE_STEP:
        if (glay_unit_cmp(key->table_step.inline_start, space->table_step.inline_start) != 0 ||
            glay_unit_cmp(key->table_step.inline_end, space->table_step.inline_end) != 0 ||
            glay_unit_cmp(key->table_step.block_start, space->table_step.block_start) != 0 ||
            glay_unit_cmp(key->table_step.block_end, space->table_step.block_end) != 0 ||
            glay_unit_cmp(key->table_step.content, space->table_step.content) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_WRAP:
        if (!glay__wrap_equal(key->wrap, space->wrap)) {
          return false;
        }
        break;
      case GLAY_FIELD_PLACED:
        if (!glay__placed_equal(key->placed, space->placed)) {
          return false;
        }
        break;
      case GLAY_FIELD_CELL_BORDERS:
        if (key->cell_borders.collapsed != space->cell_borders.collapsed) {
          return false;
        }
        for (int s = 0; s < 4; s++) {
          if (glay_unit_cmp(key->cell_borders.width[s], space->cell_borders.width[s]) != 0) {
            return false;
          }
        }
        break;
      case GLAY_FIELD_CHARACTER_AXIS:
        if (key->character_axis.active != space->character_axis.active ||
            glay_unit_cmp(key->character_axis.distance, space->character_axis.distance) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_LINE_GRID:
        if (deps->loose & LINES_BIT ? !whole_lines_apart(key, space)
                                    : !glay__line_grid_same(&key->line_grid, &space->line_grid)) {
          return false;
        }
        break;
      case GLAY_FIELD_MATH_STRETCH:
        if (key->math_stretch.kind != space->math_stretch.kind ||
            glay_unit_cmp(key->math_stretch.inline_size, space->math_stretch.inline_size) != 0 ||
            glay_unit_cmp(key->math_stretch.ascent, space->math_stretch.ascent) != 0 ||
            glay_unit_cmp(key->math_stretch.descent, space->math_stretch.descent) != 0) {
          return false;
        }
        break;
      case GLAY_FIELD_STRETCH_JOINED:
        if (key->stretch_joined != space->stretch_joined) {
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
