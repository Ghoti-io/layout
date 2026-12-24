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
 * One character's face, asked of the caller's fonts from outside a layout (glay_context_font_for()).
 */

#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/font/cmap.h>
#include <ghoti.io/font/shape.h>

#include "fonts_internal.h"

#include <string.h>

/* The query as the key of the cache, its families in `values`. */
static void key_of(const GFNT_FontQuery * query, GMARK_CSS_Value * list, GMARK_CSS_Value * values, GLAY_FontKey * key) {
  memset(key, 0, sizeof *key);
  memset(list, 0, sizeof *list);
  for (size_t i = 0; i < query->family_count; i++) {
    /* Without `family_named` every name is a family's: a caller that means a generic one says so. */
    const bool generic = query->family_named && !query->family_named[i];
    memset(&values[i], 0, sizeof values[i]);
    values[i].kind = generic ? GMARK_CSS_VAL_KEYWORD : GMARK_CSS_VAL_STRING;
    values[i].text.data = (char *)query->families[i];
    values[i].text.length = strlen(query->families[i]);
  }
  list->kind = GMARK_CSS_VAL_LIST;
  list->separator = GMARK_CSS_SEP_COMMA;
  list->children = values;
  list->child_count = query->family_count;
  key->family = list;
  key->has_weight = key->has_width = true;
  key->weight = query->weight / 65536.0;
  key->width = query->width / 65536.0;
  key->slant = query->slant;
  key->italic_not_oblique = query->italic_not_oblique;
  key->oblique_angle_set = query->oblique_angle_set;
  key->oblique_angle = query->oblique_angle / 65536.0;
}

GLAY_Result glay__font_for(GLAY_FontCache * cache, const GFNT_FontQuery * query, uint32_t codepoint, GFNT_Tag language,
    GLAY_FontFor * out, GLAY_Error * error) {
  const GLAY_Allocator * a = cache->a;
  const GLAY_FontEntry * entry = NULL;
  GMARK_CSS_Value list;
  GLAY_FontKey key;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (!cache->has_fonts || !query->family_count) {
    return GLAY_OK;
  }
  GMARK_CSS_Value * values = (GMARK_CSS_Value *)a->calloc_fn(a->ctx, query->family_count, sizeof *values);
  if (!values) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory asking for the face of a character", NULL);
    return GLAY_ERR_OOM;
  }
  key_of(query, &list, values, &key);
  r = glay__font_cache_find(cache, &key, &entry, error);
  a->free_fn(a->ctx, values);
  if (r != GLAY_OK || !entry) {
    return r;
  }
  const GLAY_FontMatch * m = &entry->match;
  for (size_t i = 0; i < m->count; i++) {
    uint32_t glyph = 0;
    if (gfnt_face_glyph_for_codepoint(m->faces[i], codepoint, &glyph, NULL) != GFNT_OK || !glyph) {
      continue;
    }
    out->face = m->faces[i];
    out->order = i;
    out->variation = m->variations ? m->variations[i] : NULL;
    out->axes = m->axes ? m->axes[i] : NULL;
    out->optical_size_set = m->optical_size_set && m->optical_size_set[i];
    if (m->features && m->feature_counts && m->features[i]) {
      out->features = m->features[i];
      out->feature_count = m->feature_counts[i];
    }
    return GLAY_OK;
  }
  if (cache->fonts.provider.font_for) {
    out->face = cache->fonts.provider.font_for(cache->fonts.provider.ctx, codepoint, gfnt_shape_script_of(&codepoint, 1), language,
        m->faces[0]);
    out->order = m->count;
    out->provided = out->face != NULL;
  }
  return GLAY_OK;
}
