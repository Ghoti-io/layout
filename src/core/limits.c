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
 * Resolving a limits record: defaults for the zero fields, and the hard maxima.
 */

#include "error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/limits.h>

#include <stddef.h>

/** The one table the defaults, the maxima and the names come from, in the struct's order. */
static const struct {
  const char * name;
  size_t offset;
  uint64_t default_value;
  uint64_t hard_max;
} FIELDS[] = {
#define F(field, def, max) {#field, offsetof(GLAY_Limits, field), (def), (max)}
    F(max_depth, (uint64_t)1 << 20, (uint64_t)1 << 26),
    F(max_boxes, (uint64_t)1 << 24, (uint64_t)1 << 30),
    F(max_fragments, (uint64_t)1 << 24, (uint64_t)1 << 30),
    F(max_text_bytes, (uint64_t)1 << 26, (uint64_t)1 << 30),
    F(max_flex_items, (uint64_t)1 << 20, (uint64_t)1 << 26),
    F(max_grid_tracks, (uint64_t)1 << 16, (uint64_t)1 << 24),
    F(max_grid_cells, (uint64_t)1 << 24, (uint64_t)1 << 30),
    F(max_table_cells, (uint64_t)1 << 22, (uint64_t)1 << 28),
    F(max_table_span, 65534, (uint64_t)1 << 24),
    F(max_table_steps, (uint64_t)1 << 28, (uint64_t)1 << 31),
    F(max_math_glyphs, (uint64_t)1 << 14, (uint64_t)1 << 24),
    F(max_floats, (uint64_t)1 << 20, (uint64_t)1 << 26),
    F(max_shape_pixels, (uint64_t)1 << 24, (uint64_t)1 << 30),
    F(max_shape_steps, (uint64_t)1 << 26, (uint64_t)1 << 31),
    F(max_float_steps, (uint64_t)1 << 28, (uint64_t)1 << 31),
    F(max_columns, (uint64_t)1 << 12, (uint64_t)1 << 20),
    F(max_fragmentainers, (uint64_t)1 << 20, (uint64_t)1 << 28),
    F(max_pages, (uint64_t)1 << 16, (uint64_t)1 << 24),
    F(max_moved_boxes, (uint64_t)1 << 16, (uint64_t)1 << 24),
    F(max_restarts, (uint64_t)1 << 10, (uint64_t)1 << 20),
    F(max_position_options, (uint64_t)64, (uint64_t)1 << 16),
    F(max_position_layouts, (uint64_t)1 << 12, (uint64_t)1 << 31),
#undef F
};

#define FIELD_COUNT (sizeof FIELDS / sizeof FIELDS[0])

static uint64_t * slot(GLAY_Limits * limits, size_t index) {
  return (uint64_t *)((char *)limits + FIELDS[index].offset);
}

GLAY_Result glay_limits_resolve(const GLAY_Limits * in, GLAY_Limits * out, GLAY_Error * error) {
  GLAY_Limits resolved;
  size_t i;
  if (!out) {
    glay__error_set(error, GLAY_ERR_INVALID, "No output limits were given", NULL);
    return GLAY_ERR_INVALID;
  }
  for (i = 0; i < FIELD_COUNT; i++) {
    uint64_t v = in ? *slot((GLAY_Limits *)in, i) : 0;
    if (v == 0) {
      v = FIELDS[i].default_value;
    }
    else if (v > FIELDS[i].hard_max) {
      glay__error_set(error, GLAY_ERR_INVALID, "A limit is above its hard maximum", FIELDS[i].name);
      return GLAY_ERR_INVALID;
    }
    *slot(&resolved, i) = v;
  }
  *out = resolved;
  return GLAY_OK;
}

unsigned glay_limits_field_count(void) {
  return (unsigned)FIELD_COUNT;
}

bool glay_limits_field_info(unsigned index, const char ** name, uint64_t * default_value, uint64_t * hard_max) {
  if (index >= FIELD_COUNT) {
    return false;
  }
  if (name) *name = FIELDS[index].name;
  if (default_value) *default_value = FIELDS[index].default_value;
  if (hard_max) *hard_max = FIELDS[index].hard_max;
  return true;
}
