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
 * Lines of a formula (lines_internal.h).
 */

#include <ghoti.io/layout/macros.h>

#include "lines_internal.h"

#include <string.h>

static GLAY_Unit end_of(const GLAY_MathLeaf * leaf, bool * clamped) {
  return glay_unit_add(leaf->x, leaf->inline_size, clamped);
}

/* What the first leaf of a line that starts at the break `at` is wider by. */
static GLAY_Unit more_at_start(const GLAY_MathLeaf * leaves, size_t at) {
  return !at || (leaves[at].follows && !leaves[at].repeats) ? glay_unit_zero() : leaves[leaves[at].repeats ? at - 1 : at].more;
}

/* And the last of one that ends at the break `end`. */
static GLAY_Unit more_at_end(const GLAY_MathLeaf * leaves, size_t count, size_t end) {
  return end < count && (leaves[end].follows || leaves[end].repeats) ? leaves[end - 1].more : glay_unit_zero();
}

/* The size of a line, from the start of its first leaf to the end of the one before `end`. */
static GLAY_Unit extent(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathLine * line, size_t end, bool * clamped) {
  const GLAY_Unit size = glay_unit_sub(end_of(&leaves[end - 1], clamped), leaves[line->first].x, clamped);
  return glay_unit_add(glay_unit_add(size, line->more, clamped), more_at_end(leaves, count, end), clamped);
}

/* Where the leaf `at` starts, or where it `ends`, on the `made` lines so far, and whether in the group. False: it is on none. */
static bool leaf_place(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathLine * lines, size_t made, size_t at, bool ends, GLAY_Unit * x,
    bool * grouped, bool * clamped) {
  size_t low = 0, high = made;
  while (low < high) { /* the first line that ends after it */
    const size_t mid = low + (high - low) / 2;
    if (lines[mid].end > at) {
      high = mid;
    }
    else {
      low = mid + 1;
    }
  }
  if (low == made || at < lines[low].first) {
    return false;
  }
  *x = glay_unit_add(lines[low].x, glay_unit_sub(leaves[at].x, leaves[lines[low].first].x, clamped), clamped);
  if (at != lines[low].first || ends) {
    *x = glay_unit_add(*x, lines[low].more, clamped);
  }
  if (ends) {
    *x = glay_unit_add(*x, leaves[at].inline_size, clamped);
    *x = at + 1 == lines[low].end ? glay_unit_add(*x, more_at_end(leaves, count, at + 1), clamped) : *x;
  }
  *grouped = lines[low].grouped;
  return true;
}

/* The start of a line of `size` indented so. `from`: the edge of the leaf it is aligned with. */
static GLAY_Unit start_of(const GLAY_MathRoom * room, const GLAY_MathIndent * indent, GLAY_Unit from, GLAY_Unit size, bool * clamped) {
  GLAY_Unit x = from;
  if (room->bounded && indent->align == GLAY_MATH_INDENT_CENTER) {
    x = glay_unit_from_raw(glay_unit_div_(glay_unit_to_raw(room->inline_size) - glay_unit_to_raw(size), 2, GLAY_ROUND_ZERO), clamped);
  }
  else if (room->bounded && indent->align == GLAY_MATH_INDENT_END) {
    x = glay_unit_sub(room->inline_size, size, clamped);
  }
  else if (indent->align == GLAY_MATH_INDENT_LEAF_END) {
    x = glay_unit_sub(from, size, clamped);
  }
  return glay_unit_add(x, indent->shift, clamped);
}

/* The longest line indented so that does not leave the room; negative for none. */
static GLAY_Unit capacity_of(const GLAY_MathRoom * room, const GLAY_MathIndent * indent, GLAY_Unit from, bool * clamped) {
  const GLAY_Unit zero = glay_unit_zero(), none = glay_unit_from_raw(-1, clamped);
  const GLAY_Unit start = glay_unit_add(from, indent->shift, clamped);
  const int shift = glay_unit_cmp(indent->shift, zero);
  switch (indent->align) {
  case GLAY_MATH_INDENT_CENTER: {
    const GLAY_Unit off = shift < 0 ? indent->shift : glay_unit_sub(zero, indent->shift, clamped);
    return glay_unit_add(glay_unit_add(room->inline_size, off, clamped), off, clamped);
  }
  case GLAY_MATH_INDENT_END: return shift > 0 ? none : glay_unit_add(room->inline_size, indent->shift, clamped);
  case GLAY_MATH_INDENT_LEAF_END: return glay_unit_cmp(start, room->inline_size) > 0 ? none : start;
  case GLAY_MATH_INDENT_AUTO:
  case GLAY_MATH_INDENT_START:
  case GLAY_MATH_INDENT_LEAF: break;
  }
  return glay_unit_cmp(start, zero) < 0 ? none : glay_unit_sub(room->inline_size, start, clamped);
}

/* Where a line of the capacity ends whose start is set. */
static size_t line_end(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathRoom * room, const GLAY_MathLine * line, GLAY_Unit capacity,
    bool overflows, bool * clamped) {
  size_t best[GLAY_MATH_BREAK_FORCED] = {0}; /* the last that fits, by kind */
  for (size_t k = line->at + 1; k <= count; k++) {
    const GLAY_MathBreakKind kind = k == count ? GLAY_MATH_BREAK_FORCED : leaves[k].before;
    if (kind == GLAY_MATH_BREAK_NONE || (kind != GLAY_MATH_BREAK_FORCED && !(room->bounded && room->automatic))) {
      continue;
    }
    if (room->bounded && room->automatic && glay_unit_cmp(extent(leaves, count, line, k, clamped), capacity) > 0) {
      for (int i = GLAY_MATH_BREAK_GOOD; i > GLAY_MATH_BREAK_NONE; i--) {
        if (best[i]) {
          return best[i];
        }
      }
      return overflows ? k : 0;
    }
    if (kind == GLAY_MATH_BREAK_FORCED) {
      return k;
    }
    best[kind] = k;
  }
  return count;
}

/* The line `lines[made]`, whose break is set, in the way `place` has it. `*fits` false: with its indent nothing does. */
static GLAY_Result try_line(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathRoom * room, GLAY_MathIndentOf indent_of, void * user,
    GLAY_MathLinePlace place, GLAY_MathLine * lines, size_t made, bool * fits, bool * clamped, GLAY_Error * error) {
  GLAY_MathLine * line = &lines[made];
  GLAY_MathIndent indent;
  GLAY_Unit from = glay_unit_zero();
  GLAY_Result r;
  memset(&indent, 0, sizeof indent);
  if ((r = indent_of(user, line->at, place, &indent, error)) != GLAY_OK) {
    return r;
  }
  line->grouped = indent.align == GLAY_MATH_INDENT_AUTO;
  if (indent.align == GLAY_MATH_INDENT_LEAF || indent.align == GLAY_MATH_INDENT_LEAF_END) {
    if (!leaf_place(leaves, count, lines, made, indent.leaf, indent.align == GLAY_MATH_INDENT_LEAF_END, &from, &line->grouped, clamped)) {
      indent.align = GLAY_MATH_INDENT_AUTO;
      line->grouped = true;
    }
  }
  line->end = line_end(leaves, count, room, line, room->bounded ? capacity_of(room, &indent, from, clamped) : glay_unit_zero(),
      false, clamped);
  *fits = line->end != 0;
  if (*fits && room->bounded && !room->automatic &&
      glay_unit_cmp(extent(leaves, count, line, line->end, clamped), capacity_of(room, &indent, from, clamped)) > 0) {
    *fits = false; /* a line nothing shortens: with its indent it leaves the room */
  }
  if (*fits) {
    line->inline_size = extent(leaves, count, line, line->end, clamped);
    line->x = start_of(room, &indent, from, line->inline_size, clamped);
  }
  return GLAY_OK;
}

GLAY_Result glay__math_lines_break(const GLAY_MathLeaf * leaves, size_t count, const GLAY_MathRoom * room, GLAY_MathIndentOf indent, void * user,
    GLAY_MathLine * lines, size_t * line_count, bool * clamped, GLAY_Error * error) {
  size_t made = 0, at = room->from;
  *line_count = 0;
  while (at < count) {
    GLAY_MathLine * line = &lines[made];
    bool fits = false;
    GLAY_Result r;
    memset(line, 0, sizeof *line);
    line->at = at;
    line->first = at && leaves[at].repeats ? at - 1 : at;
    line->more = more_at_start(leaves, at);
    if (at) {
      /* It is the last if what is left is on it. */
      if ((r = try_line(leaves, count, room, indent, user, GLAY_MATH_LINE_LAST, lines, made, &fits, clamped, error)) != GLAY_OK) {
        return r;
      }
      fits = fits && line->end == count;
    }
    if (!fits && (r = try_line(leaves, count, room, indent, user, at ? GLAY_MATH_LINE_MIDDLE : GLAY_MATH_LINE_FIRST, lines, made, &fits, clamped,
                      error)) != GLAY_OK) {
      return r;
    }
    if (!fits) {
      line->end = line_end(leaves, count, room, line, room->inline_size, true, clamped);
      line->inline_size = extent(leaves, count, line, line->end, clamped);
      line->x = glay_unit_zero();
      line->grouped = true;
    }
    at = line->end;
    made++;
  }
  *line_count = made;
  return GLAY_OK;
}

GLAY_Unit glay__math_lines_size(const GLAY_MathLine * lines, size_t count, GLAY_Unit * group, bool * clamped) {
  GLAY_Unit all = glay_unit_zero();
  *group = glay_unit_zero();
  for (size_t i = 0; i < count; i++) {
    const GLAY_Unit end = glay_unit_add(lines[i].x, lines[i].inline_size, clamped);
    if (lines[i].grouped) {
      *group = glay_unit_max_of(*group, end);
    }
    all = glay_unit_max_of(all, end);
  }
  return all;
}

void glay__math_lines_stack(const GLAY_MathLeaf * leaves, GLAY_MathLine * lines, size_t count, const GLAY_Unit * space, GLAY_Unit * ascent,
    GLAY_Unit * descent, bool * clamped) {
  GLAY_Unit under = glay_unit_zero(); /* the line-under edge of the line before */
  *ascent = *descent = glay_unit_zero();
  for (size_t i = 0; i < count; i++) {
    GLAY_Unit over = leaves[lines[i].first].ascent, below = leaves[lines[i].first].descent;
    for (size_t k = lines[i].first + 1; k < lines[i].end; k++) {
      over = glay_unit_max_of(over, leaves[k].ascent);
      below = glay_unit_max_of(below, leaves[k].descent);
    }
    if (i) {
      under = glay_unit_add(under, space[i], clamped);
    }
    else {
      *ascent = over;
    }
    lines[i].ascent = over;
    lines[i].descent = below;
    lines[i].baseline = glay_unit_add(under, over, clamped);
    under = glay_unit_add(lines[i].baseline, below, clamped);
  }
  *descent = glay_unit_sub(under, *ascent, clamped);
}
