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
 * CSS Box Alignment 3 for a flex container (align.h).
 */

#include "align.h"

GLAY_FlexAlign glay__align_read(const GMARK_CSS_Value * v) {
  GLAY_FlexAlign out = {GLAY_AK_NORMAL, GLAY_ALIGN_DEFAULT};
  size_t n = v && v->kind == GMARK_CSS_VAL_LIST ? v->child_count : (v ? 1 : 0);
  bool last = false;
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * k = v->kind == GMARK_CSS_VAL_LIST ? &v->children[i] : v;
    if (glay__is_keyword(k, "auto")) {
      out.kind = GLAY_AK_AUTO;
    }
    else if (glay__is_keyword(k, "normal")) {
      out.kind = GLAY_AK_NORMAL;
    }
    else if (glay__is_keyword(k, "stretch")) {
      out.kind = GLAY_AK_STRETCH;
    }
    else if (glay__is_keyword(k, "safe")) {
      out.safety = GLAY_ALIGN_SAFE;
    }
    else if (glay__is_keyword(k, "unsafe")) {
      out.safety = GLAY_ALIGN_UNSAFE;
    }
    else if (glay__is_keyword(k, "last")) {
      last = true;
    }
    else if (glay__is_keyword(k, "last baseline")) {
      /* Markup computes a lone `last baseline` as one keyword, and `first baseline` as `baseline`. */
      out.kind = GLAY_AK_LAST_BASELINE;
    }
    else if (glay__is_keyword(k, "baseline") || glay__is_keyword(k, "first") || glay__is_keyword(k, "first baseline")) {
      out.kind = GLAY_AK_BASELINE;
    }
    else if (glay__is_keyword(k, "flow-start") || glay__is_keyword(k, "flex-start")) {
      out.kind = GLAY_AK_FLOW_START;
    }
    else if (glay__is_keyword(k, "flow-end") || glay__is_keyword(k, "flex-end")) {
      out.kind = GLAY_AK_FLOW_END;
    }
    else if (glay__is_keyword(k, "start")) {
      out.kind = GLAY_AK_START;
    }
    else if (glay__is_keyword(k, "end")) {
      out.kind = GLAY_AK_END;
    }
    else if (glay__is_keyword(k, "self-start")) {
      out.kind = GLAY_AK_SELF_START;
    }
    else if (glay__is_keyword(k, "self-end")) {
      out.kind = GLAY_AK_SELF_END;
    }
    else if (glay__is_keyword(k, "center") || glay__is_keyword(k, "anchor-center")) {
      /* `anchor-center` is `center` for a box that is not absolutely positioned (CSS Anchor Positioning 1). */
      out.kind = GLAY_AK_CENTER;
    }
    else if (glay__is_keyword(k, "left")) {
      out.kind = GLAY_AK_LEFT;
    }
    else if (glay__is_keyword(k, "right")) {
      out.kind = GLAY_AK_RIGHT;
    }
    else if (glay__is_keyword(k, "space-between")) {
      out.kind = GLAY_AK_BETWEEN;
    }
    else if (glay__is_keyword(k, "space-around")) {
      out.kind = GLAY_AK_AROUND;
    }
    else if (glay__is_keyword(k, "space-evenly")) {
      out.kind = GLAY_AK_EVENLY;
    }
  }
  if (last && out.kind == GLAY_AK_BASELINE) {
    out.kind = GLAY_AK_LAST_BASELINE;
  }
  return out;
}

GLAY_AlignWhere glay__align_where(const GLAY_FlexAlign * align, const GLAY_AlignAxis * axis, bool * safe) {
  /* `logical_start`: where the value puts the subject, as the axis's logical start (true) or end (false) edge. */
  bool logical_start;
  *safe = align->safety == GLAY_ALIGN_SAFE;
  switch (align->kind) {
  case GLAY_AK_FLOW_START:
  case GLAY_AK_NORMAL:
  case GLAY_AK_STRETCH:
  case GLAY_AK_AUTO:
    return GLAY_AT_START;
  case GLAY_AK_FLOW_END:
    return GLAY_AT_END;
  case GLAY_AK_CENTER:
    return GLAY_AT_CENTER;
  case GLAY_AK_BETWEEN:
    return GLAY_AT_START;
  case GLAY_AK_AROUND:
  case GLAY_AK_EVENLY:
    *safe = true;
    return GLAY_AT_CENTER;
  case GLAY_AK_START:
    logical_start = true;
    break;
  case GLAY_AK_END:
    logical_start = false;
    break;
  case GLAY_AK_SELF_START:
    logical_start = !axis->self_flipped;
    break;
  case GLAY_AK_SELF_END:
    logical_start = axis->self_flipped;
    break;
  case GLAY_AK_LEFT:
    logical_start = axis->left >= 0;
    break;
  case GLAY_AK_RIGHT:
    logical_start = axis->left <= 0;
    break;
  case GLAY_AK_BASELINE:
    /* The fallback alignment of `first baseline`: safe self-start (self-alignment) or safe start (content distribution),
       where the caller does not align by baseline. */
    *safe = true;
    logical_start = !axis->self_flipped;
    break;
  case GLAY_AK_LAST_BASELINE:
    *safe = true;
    logical_start = axis->self_flipped;
    break;
  default:
    return GLAY_AT_START;
  }
  return logical_start != axis->reversed ? GLAY_AT_START : GLAY_AT_END;
}

int64_t glay__align_distribute(GLAY_AlignKind kind, int64_t free, int64_t n, int64_t k, bool up) {
  /* `free` is below 2^40 (a length) and `n` below 2^26 (`max_flex_items`), so the products fit 64 bits. */
  int64_t num, den;
  switch (kind) {
  case GLAY_AK_BETWEEN:
    if (n < 2) {
      return 0;
    }
    num = free * k;
    den = n - 1;
    break;
  case GLAY_AK_AROUND:
    num = free * (2 * k + 1);
    den = 2 * n;
    break;
  case GLAY_AK_EVENLY:
    num = free * (k + 1);
    den = n + 1;
    break;
  default:
    return 0;
  }
  return (num + (up ? den - 1 : 0)) / den;
}

int glay__flow_start_side(const GMARK_CSS_Flow * flow, bool block) {
  bool rtl = flow->direction == GMARK_CSS_DIRECTION_RTL;
  switch (flow->writing_mode) {
  case GMARK_CSS_WRITING_MODE_VERTICAL_RL:
  case GMARK_CSS_WRITING_MODE_SIDEWAYS_RL:
    return block ? 1 : (rtl ? 3 : 2);
  case GMARK_CSS_WRITING_MODE_VERTICAL_LR:
    return block ? 0 : (rtl ? 3 : 2);
  case GMARK_CSS_WRITING_MODE_SIDEWAYS_LR:
    return block ? 0 : (rtl ? 2 : 3);
  default:
    return block ? 2 : (rtl ? 1 : 0);
  }
}

static int64_t half_floor(int64_t a) {
  return a >= 0 ? a / 2 : -((-a + 1) / 2);
}

int64_t glay__align_shift(const GLAY_FlexAlign * align, const GLAY_AlignAxis * axis, int64_t free) {
  bool safe;
  const GLAY_AlignWhere where = glay__align_where(align, axis, &safe);
  if (safe && free < 0) {
    return 0;
  }
  return where == GLAY_AT_END ? free : where == GLAY_AT_CENTER ? half_floor(free) : 0;
}

bool glay__align_gutters(GLAY_AlignKind kind, int64_t free, int64_t n, int64_t * lead, int64_t * between) {
  *lead = *between = 0;
  if ((kind != GLAY_AK_BETWEEN && kind != GLAY_AK_AROUND && kind != GLAY_AK_EVENLY) || free <= 0 ||
      n < (kind == GLAY_AK_BETWEEN ? 2 : 1)) {
    return false;
  }
  /* Each gutter takes the same whole share, and the outer two of `space-around` half of one (both pinned browsers, of a grid). */
  *between = free / (kind == GLAY_AK_BETWEEN ? n - 1 : kind == GLAY_AK_AROUND ? n : n + 1);
  *lead = kind == GLAY_AK_BETWEEN ? 0 : kind == GLAY_AK_AROUND ? *between / 2 : *between;
  return true;
}
