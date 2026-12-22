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
 * The record of a math box's graphical items, and the walk over an item's glyphs (math.h).
 */

#include "math_items.h"

#include "../core/error_internal.h"
#include <ghoti.io/layout/geometry.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include <float.h>
#include <string.h>

static double px(GLAY_Unit u) {
  return (double)glay_unit_to_raw(u) / 64.0;
}

static bool positive(GLAY_Unit u) {
  return glay_unit_cmp(u, glay_unit_zero()) > 0;
}

GLAY_MathItem glay__math_item_glyphs(const GLAY_MathFont * font, const GLAY_MathStretched * s, const GLAY_LogicalRect * rect) {
  GLAY_MathItem it;
  memset(&it, 0, sizeof it);
  it.kind = GLAY_MATH_ITEM_GLYPHS;
  it.rect = *rect;
  it.face = font->face;
  it.variation = font->variation;
  it.size_px = font->size_px;
  it.ascent = s->ascent;
  it.glyphs = s;
  return it;
}

/* Whether `it` is what math.h says of its kind. */
static bool item_valid(const GLAY_MathItem * it) {
  bool stroke = it->kind == GLAY_MATH_ITEM_LINE || it->kind == GLAY_MATH_ITEM_ROUND;
  bool glyphs = it->kind == GLAY_MATH_ITEM_GLYPHS;
  if ((int)it->kind < (int)GLAY_MATH_ITEM_BAR || (int)it->kind > (int)GLAY_MATH_ITEM_ROUND ||
      stroke != positive(it->thickness) || glyphs != (it->face != NULL) || glyphs != (it->glyphs != NULL) ||
      glay_unit_cmp(it->radius.inline_size, glay_unit_zero()) < 0 ||
      glay_unit_cmp(it->radius.block_size, glay_unit_zero()) < 0) {
    return false;
  }
  return !glyphs || (it->size_px >= 0 && it->size_px <= DBL_MAX);
}

/* How far a stroke of `thickness` along a line `length` long reaches past its ends in one axis, `across` being the line's
   extent in the other: rounded up, so that the rectangle holds the stroke. */
static GLAY_Unit reach(GLAY_Unit thickness, double across, double length, bool * clamped) {
  GLAY_Unit u = glay_unit_zero();
  (void)glay_unit_from_measure(length > 0 ? px(thickness) / 2 * (gmath_fabs(across) / length) : 0, &u, clamped);
  return u;
}

static void line_rect(GLAY_MathItem * it, bool * clamped) {
  double di = px(it->to.inline_offset) - px(it->from.inline_offset), db = px(it->to.block_offset) - px(it->from.block_offset);
  double length = gmath_hypot(di, db);
  GLAY_Unit ri = reach(it->thickness, db, length, clamped), rb = reach(it->thickness, di, length, clamped);
  GLAY_Unit i0 = glay_unit_min_of(it->from.inline_offset, it->to.inline_offset);
  GLAY_Unit i1 = glay_unit_max_of(it->from.inline_offset, it->to.inline_offset);
  GLAY_Unit b0 = glay_unit_min_of(it->from.block_offset, it->to.block_offset);
  GLAY_Unit b1 = glay_unit_max_of(it->from.block_offset, it->to.block_offset);
  it->rect.offset.inline_offset = glay_unit_sub(i0, ri, clamped);
  it->rect.offset.block_offset = glay_unit_sub(b0, rb, clamped);
  it->rect.size.inline_size = glay_unit_sub(glay_unit_add(i1, ri, clamped), it->rect.offset.inline_offset, clamped);
  it->rect.size.block_size = glay_unit_sub(glay_unit_add(b1, rb, clamped), it->rect.offset.block_offset, clamped);
}

GLAY_Result glay__math_items_make(const GLAY_Allocator * a, const GLAY_MathItem * items, size_t count, GLAY_FragmentMath ** out,
    bool * clamped, GLAY_Error * error) {
  /* One block, from the strictest alignment down: the record, the items, the stretched glyphs, their fonts' locations, their parts, the locations'
     coordinates. */
  _Static_assert(sizeof(GLAY_FragmentMath) % _Alignof(GLAY_MathItem) == 0 &&
          sizeof(GLAY_MathItem) % _Alignof(GLAY_MathStretched) == 0 &&
          sizeof(GLAY_MathStretched) % _Alignof(GFNT_Variation) == 0 && sizeof(GFNT_Variation) % _Alignof(GLAY_MathPart) == 0 &&
          sizeof(GLAY_MathPart) % _Alignof(GFNT_F2Dot14) == 0,
      "the parts of the record are laid out without padding");
  size_t runs = 0, parts = 0, places = 0, coords = 0, bytes;
  char * block;
  GLAY_FragmentMath * math;
  GLAY_MathItem * copy;
  GLAY_MathStretched * run;
  GLAY_MathPart * part;
  GFNT_Variation * place;
  GFNT_F2Dot14 * coord;
  *out = NULL;
  for (size_t i = 0; i < count; i++) {
    if (!item_valid(&items[i])) {
      glay__error_set(error, GLAY_ERR_INTERNAL, "A graphical item of a math box is not one of its kind", "math");
      return GLAY_ERR_INTERNAL;
    }
    if (items[i].glyphs) {
      size_t n = ((const GLAY_MathStretched *)items[i].glyphs)->part_count;
      runs++;
      parts = n > SIZE_MAX - parts ? SIZE_MAX : parts + n;
      if (items[i].variation) {
        places++;
        coords = items[i].variation->count > SIZE_MAX - coords ? SIZE_MAX : coords + items[i].variation->count;
      }
    }
  }
  if (count > SIZE_MAX / 4 / (sizeof *items + sizeof *run + sizeof *place) || parts > SIZE_MAX / 4 / sizeof *part || coords > SIZE_MAX / 8 / sizeof *coord) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory recording a math box's graphical items", NULL);
    return GLAY_ERR_OOM;
  }
  bytes = sizeof *math + count * sizeof *items + runs * sizeof *run + places * sizeof *place + parts * sizeof *part + coords * sizeof *coord;
  if (!(block = (char *)a->calloc_fn(a->ctx, 1, bytes))) {
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory recording a math box's graphical items", NULL);
    return GLAY_ERR_OOM;
  }
  math = (GLAY_FragmentMath *)(void *)block;
  copy = (GLAY_MathItem *)(void *)(block += sizeof *math);
  run = (GLAY_MathStretched *)(void *)(block += count * sizeof *copy);
  place = (GFNT_Variation *)(void *)(block += runs * sizeof *run);
  part = (GLAY_MathPart *)(void *)(block += places * sizeof *place);
  coord = (GFNT_F2Dot14 *)(void *)(block + parts * sizeof *part);
  for (size_t i = 0; i < count; i++) {
    GLAY_MathItem * it = &copy[i];
    *it = items[i];
    if (it->kind == GLAY_MATH_ITEM_LINE) {
      line_rect(it, clamped);
    }
    if (it->glyphs) {
      *run = *(const GLAY_MathStretched *)it->glyphs;
      if (run->part_count) {
        memcpy(part, run->parts, run->part_count * sizeof *part);
      }
      run->parts = part;
      part += run->part_count;
      it->glyphs = run++;
      if (it->variation) {
        const size_t n = it->variation->count;
        *place = *it->variation;
        if (n) {
          memcpy(coord, place->coords, n * sizeof *coord);
        }
        place->coords = coord;
        coord += n;
        it->variation = place++;
      }
    }
  }
  math->items = copy;
  math->count = count;
  *out = math;
  return GLAY_OK;
}

bool glay_math_glyphs(const GLAY_Fragment * fragment, size_t index, GLAY_MathGlyphs * out) {
  const GLAY_FragmentMath * m = glay_fragment_math(fragment);
  const GLAY_MathItem * it;
  const GMARK_CSS_Flow * flow;
  GLAY_LogicalSize size;
  GLAY_PhysicalRect r;
  bool horizontal;
  if (!out) {
    return false;
  }
  memset(out, 0, sizeof *out);
  if (!m || index >= m->count || m->items[index].kind != GLAY_MATH_ITEM_GLYPHS) {
    return false;
  }
  it = &m->items[index];
  flow = glay_fragment_flow(fragment);
  size = glay_fragment_size(fragment);
  horizontal = glay_flow_inline_is_horizontal(flow);
  if (glay_logical_to_physical(flow, horizontal ? size.inline_size : size.block_size, horizontal ? size.block_size : size.inline_size,
          &it->rect, &r, NULL) != GLAY_OK) {
    return false;
  }
  out->item = it;
  out->count = glay__math_glyph_count((const GLAY_MathStretched *)it->glyphs);
  out->deeper = ((const GLAY_MathStretched *)it->glyphs)->deeper;
  /* Line-over is the top of horizontal text, the right of vertical text and of `sideways-rl`, and the left of
     `sideways-lr`; line-left is the left, the top and the bottom (CSS Writing Modes 4, 6.3 and 6.4). */
  if (horizontal) {
    out->left = px(r.x);
    out->over = px(r.y) + px(it->ascent);
  }
  else if (flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR) {
    out->quarter_turns = 3;
    out->left = px(r.y) + px(r.height);
    out->over = px(r.x) + px(it->ascent);
  }
  else {
    out->quarter_turns = 1;
    out->left = px(r.y);
    out->over = px(r.x) + px(r.width) - px(it->ascent);
  }
  return true;
}

bool glay_math_glyphs_next(GLAY_MathGlyphs * glyphs, GLAY_MathPlacedGlyph * out) {
  GLAY_MathWalk walk;
  GLAY_MathPiece piece;
  bool clamped = false;
  if (!glyphs || !out || !glyphs->item) {
    return false;
  }
  glay__math_walk_init(&walk, (const GLAY_MathStretched *)glyphs->item->glyphs);
  walk.part = glyphs->part;
  walk.done = glyphs->done;
  walk.deeper = glyphs->deeper;
  walk.at = glyphs->at;
  if (!glay__math_walk_next(&walk, &piece, &clamped)) {
    return false;
  }
  glyphs->part = walk.part;
  glyphs->done = walk.done;
  glyphs->deeper = walk.deeper;
  glyphs->at = walk.at;
  out->glyph = piece.glyph;
  switch (glyphs->quarter_turns) {
    case 1:
      out->x = glyphs->over - px(piece.y);
      out->y = glyphs->left + px(piece.x);
      break;
    case 3:
      out->x = glyphs->over + px(piece.y);
      out->y = glyphs->left - px(piece.x);
      break;
    default:
      out->x = glyphs->left + px(piece.x);
      out->y = glyphs->over + px(piece.y);
      break;
  }
  return true;
}
