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
 * Framesets (frameset_internal.h; HTML, Rendering, "Frames and framesets"; design.md §19). A frameset that is in no other is a
 * block-level box of the viewport's size, whatever properties are set on it: only its margins, its transform and what is
 * inherited or drawn apply, as in both pinned browsers (whatwg/html 12501). So that nothing that lays blocks out reads the others, it is in an
 * anonymous block box, the holder, which is in the flow in its place and has its margins. One that is the root element is the
 * initial containing block's child itself, and one in the top layer is an absolutely positioned box of the viewport's size,
 * which its insets and margins place.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "block_internal.h"
#include "break_internal.h"
#include "frameset_internal.h"
#include "gen_internal.h"
#include "inline_internal.h"
#include "share.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/* The width of a frameset's borders where no `border` says: both pinned browsers'. */
#define BORDER_PX 6

/* A percentage in the millionths the lists are kept in. */
#define PERCENT 1000000u

/* ---- the lists of columns and rows ---- */

static bool space(char ch) {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\f' || ch == '\r';
}

static bool digit(char ch) {
  return ch >= '0' && ch <= '9';
}

/* One token of a list, from `s` to `end` with no white space around it. The number is held to 32 bits, as in Chromium: nothing
   larger could be told from it in a box.

   The text says to take a fraction after a U+002E, but has its position at the "." when it collects digits, so that it finds none
   and the unit after it neither. What both pinned browsers do is taken: the digits are passed over and the unit is read. A
   percentage keeps its fraction, as in Chromium (Firefox drops it); another number is its whole part in both. A number that
   begins with "." is 0 and absolute, as the text's steps have it when they are followed to the letter, and Chromium. */
static GLAY_FramesetTrack track_of(const char * s, const char * end, double zoom) {
  GLAY_FramesetTrack t = {0, GLAY_FRAMESET_ABSOLUTE};
  uint64_t whole = 0, fraction = 0, place = PERCENT / 10;
  if (s == end) {
    t.unit = GLAY_FRAMESET_RELATIVE;
  }
  const char * from = s;
  for (; s < end && digit(*s); s++) {
    whole = whole * 10 + (uint64_t)(*s - '0');
    whole = whole > UINT32_MAX ? UINT32_MAX : whole;
  }
  if (s > from && s < end && *s == '.') {
    for (s++; s < end && (digit(*s) || space(*s)); s++) {
      if (digit(*s)) {
        fraction += (uint64_t)(*s - '0') * place;
        place /= 10;
      }
    }
  }
  while (s < end && space(*s)) {
    s++;
  }
  if (s < end && *s == '%') {
    t.unit = GLAY_FRAMESET_PERCENTAGE;
  }
  else if (s < end && *s == '*') {
    t.unit = GLAY_FRAMESET_RELATIVE;
  }
  switch (t.unit) {
    case GLAY_FRAMESET_PERCENTAGE:
      t.amount = whole * PERCENT + fraction;
      break;
    case GLAY_FRAMESET_RELATIVE:
      t.amount = whole ? whole : 1; /* "change the entry's number to one" */
      break;
    default: {
      double units = floor((double)whole * GLAY_UNIT_PER_PX * zoom + 0.5);
      t.amount = units < 0x1p52 ? (uint64_t)units : (uint64_t)1 << 52;
      break;
    }
  }
  return t;
}

/* The "rules for parsing a list of dimensions" over `length` bytes at `s`: how many tracks there are, a list with none being
   one of `1*`; and with `out`, the tracks. Counting stops past `most`. */
static size_t tracks_of(const char * s, size_t length, double zoom, uint64_t most, GLAY_FramesetTrack * out) {
  size_t n = 0;
  if (length && s[length - 1] == ',') {
    length--;
  }
  for (size_t at = 0; at < length && (uint64_t)n <= most; n++) {
    /* (An empty token at the end is no token: Infra splits while there is something left.) */
    size_t end = at, last;
    while (end < length && s[end] != ',') {
      end++;
    }
    if (out) {
      last = end;
      while (at < last && space(s[at])) {
        at++;
      }
      while (last > at && space(s[last - 1])) {
        last--;
      }
      out[n] = track_of(s + at, s + last, zoom);
    }
    at = end + 1;
  }
  if (!n) {
    if (out) {
      out[0] = (GLAY_FramesetTrack){1, GLAY_FRAMESET_RELATIVE};
    }
    n = 1;
  }
  return n;
}

/* Deal `amount` out among the tracks of `unit`, whose numbers add up to `total`, in equal parts where that is 0. This is the one place that rounds: a track ends
   at the layout unit under its exact end, as other fractions are shared out (share.h), so that tracks meet and none is more
   than a unit from its share. The text has no rounding. (Chromium takes whole px and gives the last track what is left.) */
static void deal(const GLAY_FramesetTrack * track, size_t n, GLAY_FramesetUnit unit, uint64_t amount, uint64_t total, uint64_t * out) {
  const bool equal = !total;
  for (size_t i = 0; i < n && equal; i++) {
    total += track[i].unit == unit;
  }
  GLAY_Shares s = {amount, total, 0, 0};
  for (size_t i = 0; i < n; i++) {
    if (track[i].unit == unit) {
      out[i] = glay__next_share(&s, equal ? 1 : track[i].amount);
    }
  }
}

/* "Convert a list of dimensions to a list of pixel values", for `size`, in layout units.

   Space that no track asks for (`100,100` in 1000px) is left empty by the text; both pinned browsers fill the box, and so is it here.
   Where nothing is relative the percentages are widened in proportion, or, where there are none, the absolute lengths. Beside
   percentages that are all 0 the browsers widen different tracks (`100,0%`), so there the text is kept. */
static void convert(const GLAY_FramesetTrack * track, size_t n, uint64_t size, uint64_t * out) {
  uint64_t total[3] = {0, 0, 0}, left = size;
  size_t count[3] = {0, 0, 0};
  for (size_t i = 0; i < n; i++) {
    count[track[i].unit]++;
    total[track[i].unit] = glay__sum64(total[track[i].unit], track[i].amount);
  }
  const bool fill = !count[GLAY_FRAMESET_RELATIVE];
  uint64_t absolute = total[GLAY_FRAMESET_ABSOLUTE] < left ? total[GLAY_FRAMESET_ABSOLUTE] : left;
  if (fill && !count[GLAY_FRAMESET_PERCENTAGE]) {
    absolute = left;
  }
  deal(track, n, GLAY_FRAMESET_ABSOLUTE, absolute, total[GLAY_FRAMESET_ABSOLUTE], out);
  left -= absolute;
  uint64_t percent = glay__mul_div64(size, total[GLAY_FRAMESET_PERCENTAGE], 0, (uint64_t)100 * PERCENT);
  percent = percent < left ? percent : left;
  if (fill && (total[GLAY_FRAMESET_PERCENTAGE] || !count[GLAY_FRAMESET_ABSOLUTE])) {
    percent = left;
  }
  deal(track, n, GLAY_FRAMESET_PERCENTAGE, percent, total[GLAY_FRAMESET_PERCENTAGE], out);
  left -= percent;
  deal(track, n, GLAY_FRAMESET_RELATIVE, left, total[GLAY_FRAMESET_RELATIVE], out);
}

/* The places of `n` tracks in an axis of `size`, `border` between each two; borders with no room for them all leave the tracks
   none, and go past the end (as in Chromium; Firefox takes no border wider than 100px). `scratch` holds `n`. */
static void place_tracks(const GLAY_FramesetTrack * track, size_t n, GLAY_Unit size, GLAY_Unit border, uint64_t * scratch,
    GLAY_FramesetSpan * out, bool * clamped) {
  uint64_t whole = (uint64_t)glay_unit_to_raw(size), wide = (uint64_t)glay_unit_to_raw(border);
  uint64_t gaps = glay__mul_div64(wide, n - 1, 0, 1);
  GLAY_Unit at = glay_unit_zero();
  convert(track, n, gaps < whole ? whole - gaps : 0, scratch);
  for (size_t i = 0; i < n; i++) {
    out[i].start = at;
    out[i].size = glay_unit_from_raw((int64_t)scratch[i], clamped);
    at = glay_unit_add(glay_unit_add(at, out[i].size, clamped), border, clamped);
  }
}

/* ---- the modes ---- */

/* The used size of a box a frameset or a holder lays out, in physical axes. */
static bool imposed(const GLAY_ConstraintSpace * s, GLAY_Unit * width, GLAY_Unit * height) {
  const bool horizontal = glay_flow_inline_is_horizontal(&s->flow);
  if (s->fixed_inline.kind != GLAY_SIZE_DEFINITE || s->fixed_block.kind != GLAY_SIZE_DEFINITE) {
    return false;
  }
  *width = horizontal ? s->fixed_inline.value : s->fixed_block.value;
  *height = horizontal ? s->fixed_block.value : s->fixed_inline.value;
  return true;
}

/* The space of a box `width` by `height`, in `flow`. */
static void impose(const GMARK_CSS_Flow * flow, GLAY_Unit width, GLAY_Unit height, const GLAY_Environment * environment,
    GLAY_ConstraintSpace * out) {
  const bool horizontal = glay_flow_inline_is_horizontal(flow);
  glay_space_init(out);
  out->flow = *flow;
  out->environment = environment;
  out->fixed_inline = (GLAY_Size){GLAY_SIZE_DEFINITE, horizontal ? width : height};
  out->fixed_block = (GLAY_Size){GLAY_SIZE_DEFINITE, horizontal ? height : width};
  out->available_inline = out->percent_inline = out->fixed_inline;
  out->available_block = out->percent_block = out->fixed_block;
}

/* A builder of a frameset's or a frame's fragment, `width` by `height`. Its flow is horizontal and from the left whatever its
   `writing-mode` and `direction`: the text has columns from left to right and rows from top to bottom, and Chromium. It has no
   border or padding. */
static GLAY_Result start(const GLAY_BlockModeData * data, const GLAY_Allocator * a, const GLAY_Box * box, GLAY_Unit width,
    GLAY_Unit height, GLAY_FragmentBuilder ** out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = (const GMARK_CSS_Computed_Style *)glay_box_style(box);
  const GMARK_CSS_Flow flow = {.writing_mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB};
  const GLAY_Unit none[4] = {glay_unit_zero(), glay_unit_zero(), glay_unit_zero(), glay_unit_zero()};
  const GLAY_LogicalRect all = {{glay_unit_zero(), glay_unit_zero()}, {width, height}};
  const GLAY_PhysicalRect content = {.x = glay_unit_zero(), .y = glay_unit_zero(), .width = width, .height = height};
  GLAY_FragmentBuilder * b = NULL;
  GLAY_FragmentTransform m;
  GLAY_Result r = glay_fragment_builder_create(a, box, &flow, &b, error);
  if (r != GLAY_OK) {
    return r;
  }
  r = glay_fragment_builder_set_size(b, all.size, error);
  glay__fragment_builder_set_content(b, all);
  glay__fragment_builder_set_padding(b, none);
  glay__fragment_builder_set_preserve_3d(b, gmark_css_computed_used_preserve_3d(style, false));
  if (r == GLAY_OK && glay__perspective_matrix(data->props, style, width, height, &content, m.m, clamped, error, &r)) {
    r = glay_fragment_builder_set_perspective(b, &m, error);
  }
  if (r == GLAY_OK && glay__motion_any(data->props, style)) {
    /* An offset path: its containing block places it (glay__motion_place()). */
    GLAY_FragmentMotion motion;
    if ((r = glay__transform_matrix(data->props, style, width, height, &content, m.m, &motion, clamped, error)) == GLAY_OK) {
      r = glay__fragment_builder_set_motion(b, &motion, error);
    }
  }
  else if (r == GLAY_OK && glay__transform_any(data->props, style) &&
      (r = glay__transform_matrix(data->props, style, width, height, &content, m.m, NULL, clamped, error)) == GLAY_OK) {
    r = glay_fragment_builder_set_transform(b, &m, error);
  }
  if (r != GLAY_OK) {
    glay_fragment_builder_discard(b);
    return r;
  }
  *out = b;
  return GLAY_OK;
}

/* Seal `b`, which is taken, and answer with it. */
static GLAY_Result answer(GLAY_ModeStep * step, GLAY_FragmentBuilder * b, bool clamped, const GLAY_LayoutOutputs * outputs,
    const GLAY_Dependencies * deps, GLAY_Error * error) {
  GLAY_Fragment * f = NULL;
  GLAY_LayoutResult * res = NULL;
  GLAY_Result r;
  glay_fragment_builder_set_clamped(b, clamped);
  if ((r = glay_fragment_builder_finish(b, &f, error)) != GLAY_OK) {
    return r;
  }
  r = glay_layout_result_create(glay_step_allocator(step), f, outputs, deps, glay_step_space(step), &res, error);
  glay_fragment_unref(f);
  if (r == GLAY_OK) {
    glay_step_answer_layout(step, res);
  }
  return r;
}

static void imposed_deps(const GLAY_ConstraintSpace * s, GLAY_Dependencies * deps) {
  glay_deps_init(deps);
  glay_deps_exact(deps, GLAY_FIELD_FIXED_INLINE, s->fixed_inline.value);
  glay_deps_exact(deps, GLAY_FIELD_FIXED_BLOCK, s->fixed_block.value);
  glay_deps_exact(deps, GLAY_FIELD_FLOW, glay_unit_zero());
}

static GLAY_Result not_imposed(GLAY_Error * error) {
  return glay__block_fail(error, GLAY_ERR_INTERNAL, "A frame was not given its size", "fixed_inline");
}

/* A frame: the place of the document it shows, which is the caller's to draw. */
static GLAY_Result frame_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  GLAY_Dependencies deps;
  GLAY_FragmentBuilder * b = NULL;
  GLAY_Unit w, h;
  bool clamped = false;
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return glay__monolith_resume(step, error);
  }
  if (glay_step_op(step) != GLAY_OP_LAYOUT || !imposed(glay_step_space(step), &w, &h)) {
    return not_imposed(error);
  }
  if ((r = start((const GLAY_BlockModeData *)mode->ctx, glay_step_allocator(step), glay_step_box(step), w, h, &b, &clamped, error)) !=
      GLAY_OK) {
    return r;
  }
  imposed_deps(glay_step_space(step), &deps);
  return answer(step, b, clamped, NULL, &deps, error);
}

typedef struct FramesetLocal {
  const GLAY_Allocator * allocator;
  GLAY_FragmentBuilder * builder;
  const GLAY_FragmentFrameset * grid; /* the builder's */
  const GLAY_Box * child;             /* the one being laid out */
  size_t index;                       /* its cell */
  GLAY_Unit width, height;            /* the frameset's */
  GLAY_ConstraintSpace space;
  GLAY_LogicalRect overflow; /* the frameset's box and what its children with an area add to it */
  bool reaches;              /* there is a child without one */
  bool clamped;
} FramesetLocal;

static void frameset_release(const GLAY_Mode * mode, void * local) {
  FramesetLocal * l = (FramesetLocal *)local;
  (void)mode;
  if (l) {
    glay_fragment_builder_discard(l->builder);
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

static const char root_name[] = "root frameset";

/* A frameset on a line, or the root element, which its parent does not size: it is as large as the viewport. */
static bool own_size(const GLAY_Mode * mode, const GLAY_ConstraintSpace * s, GLAY_Unit * width, GLAY_Unit * height, GLAY_Dependencies * deps) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  if ((mode->name != root_name && (!data->inl || !glay__inline_frameset(data->inl, mode))) || !s->environment) {
    return false;
  }
  glay_deps_init(deps);
  glay_deps_exact(deps, GLAY_FIELD_FLOW, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_ENVIRONMENT, glay_unit_zero());
  *width = glay__viewport_width(s->environment);
  *height = glay__viewport_height(s->environment);
  return true;
}

/* A fragment's record and the tracks it points to, in one allocation. */
typedef struct Grid {
  GLAY_FragmentFrameset frameset; /* first: freeing it frees both */
  GLAY_FramesetSpan spans[];
} Grid;

/* The grid of `rec` in `width` by `height`. */
static GLAY_FragmentFrameset * grid_of(const GLAY_Allocator * a, const GLAY_BoxFrameset * rec, GLAY_Unit width, GLAY_Unit height,
    bool * clamped, GLAY_Error * error) {
  const size_t n = rec->columns + rec->rows, most = rec->columns > rec->rows ? rec->columns : rec->rows;
  /* (Each count is within max_grid_tracks, whose hard limit is far from what these could overflow at.) */
  Grid * g = (Grid *)a->malloc_fn(a->ctx, sizeof *g + n * sizeof g->spans[0]);
  uint64_t * scratch = (uint64_t *)a->calloc_fn(a->ctx, most, sizeof *scratch);
  if (!g || !scratch) {
    a->free_fn(a->ctx, g);
    a->free_fn(a->ctx, scratch);
    glay__error_set(error, GLAY_ERR_OOM, "Out of memory laying a frameset out", NULL);
    return NULL;
  }
  GLAY_FramesetSpan * spans = g->spans;
  place_tracks(rec->track, rec->columns, width, rec->border, scratch, spans, clamped);
  place_tracks(rec->track + rec->columns, rec->rows, height, rec->border, scratch, spans + rec->columns, clamped);
  a->free_fn(a->ctx, scratch);
  g->frameset = (GLAY_FragmentFrameset){.columns = spans, .column_count = rec->columns, .rows = spans + rec->columns, .row_count = rec->rows,
      .border_width = rec->border};
  return &g->frameset;
}

static GLAY_Result frameset_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  FramesetLocal * l = (FramesetLocal *)*glay_step_local(step);
  GLAY_Dependencies deps;
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return glay__monolith_resume(step, error);
  }
  if (!l) {
    GLAY_FragmentFrameset * grid;
    GLAY_Unit w, h;
    const bool line = own_size(mode, s, &w, &h, &deps);
    if (line && glay_step_op(step) == GLAY_OP_MEASURE) {
      const GLAY_Unit along = glay_flow_inline_is_horizontal(&s->flow) ? w : h;
      GLAY_MeasureResult * out = NULL;
      if ((r = glay_measure_result_create(a, along, along, false, &deps, s, &out, error)) == GLAY_OK) {
        glay_step_answer_measure(step, out);
      }
      return r;
    }
    if (glay_step_op(step) != GLAY_OP_LAYOUT || (!line && !imposed(s, &w, &h))) {
      return not_imposed(error);
    }
    if (!(l = (FramesetLocal *)a->calloc_fn(a->ctx, 1, sizeof *l))) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a frameset out", NULL);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    if ((r = start(data, a, glay_step_box(step), w, h, &l->builder, &l->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (!(grid = grid_of(a, glay__box_frameset(glay_step_box(step)), w, h, &l->clamped, error))) {
      return GLAY_ERR_OOM;
    }
    glay__fragment_builder_set_frameset(l->builder, grid);
    l->grid = grid;
    l->width = w;
    l->height = h;
    l->overflow = (GLAY_LogicalRect){.size = {.inline_size = w, .block_size = h}};
    l->child = glay_box_first_child(glay_step_box(step));
  }
  else {
    const GLAY_FramesetSpan * column = &l->grid->columns[l->index % l->grid->column_count];
    const GLAY_FramesetSpan * row = &l->grid->rows[l->index / l->grid->column_count];
    const GLAY_LogicalOffset at = {.inline_offset = column->start, .block_offset = row->start};
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    const GMARK_CSS_Flow physical = {.writing_mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB};
    GLAY_LogicalSize size;
    if (!own_size(mode, s, &size.inline_size, &size.block_size, &deps) && !imposed(s, &size.inline_size, &size.block_size)) {
      return not_imposed(error);
    }
    if ((r = glay_fragment_builder_add_child(l->builder, (GLAY_Fragment *)glay__mutable(glay_layout_result_fragment(res)), at, error)) !=
        GLAY_OK) {
      return r;
    }
    l->clamped = l->clamped || glay_layout_result_clamped(res);
    /* A cell with no area adds nothing to the scrollable overflow, as in both pinned browsers: borders wider than the
       frameset put such cells past its end. */
    if (glay_unit_cmp(column->size, glay_unit_zero()) > 0 && glay_unit_cmp(row->size, glay_unit_zero()) > 0) {
      GLAY_LogicalRect adds;
      if (glay__fragment_contribution(glay_layout_result_fragment(res), at, &physical, size, NULL, &adds, &l->clamped)) {
        glay__logical_rect_union(&l->overflow, &adds, &l->clamped);
      }
    }
    else {
      l->reaches = true;
    }
    l->child = glay_box_next_sibling(l->child);
    l->index++;
  }
  if (l->child) {
    /* (Box generation made no more boxes than there are cells.) */
    const GMARK_CSS_Flow flow = {.writing_mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB};
    impose(&flow, l->grid->columns[l->index % l->grid->column_count].size, l->grid->rows[l->index / l->grid->column_count].size,
        s->environment, &l->space);
    glay_step_layout(step, l->child, &l->space);
    return GLAY_OK;
  }
  GLAY_Unit width, height;
  if (!own_size(mode, s, &width, &height, &deps)) {
    imposed_deps(s, &deps);
  }
  GLAY_FragmentBuilder * b = l->builder;
  {
    /* The frames on offset paths are placed in the frameset, which has no border or padding, so the three boxes are one. */
    GLAY_MotionFrame frame = {.props = data->props, .allocator = a, .style = glay__block_style_of(glay_step_box(step)),
        .clamped = &l->clamped, .tree = data->inl->tree, .url_read = &data->inl->url_shape_read};
    const GLAY_PhysicalRect whole = {.width = l->width, .height = l->height};
    for (int k = 0; k < GLAY_MOTION_BOXES; k++) {
      glay__block_frame_box(&whole, frame.boxes[k]);
    }
    if ((r = glay__fragment_builder_place(b, glay__motion_through, glay__motion_place, &frame, error)) != GLAY_OK) {
      return r;
    }
  }
  if (l->reaches && (r = glay_fragment_builder_set_overflow(b, l->overflow, error)) != GLAY_OK) {
    return r;
  }
  const bool clamped = l->clamped;
  l->builder = NULL;
  frameset_release(mode, l); /* a mode holds nothing when it answers */
  *glay_step_local(step) = NULL;
  return answer(step, b, clamped, NULL, &deps, error);
}

/* The margins of the frameset in a holder, on the sides of the holder's flow. */
typedef struct HolderMargins {
  GLAY_Margin is, ie, bs, be;
} HolderMargins;

/* What a holder keeps while its frameset is laid out: the space must outlive the step that asks. */
typedef struct HolderLocal {
  const GLAY_Allocator * allocator;
  GLAY_ConstraintSpace space;
} HolderLocal;

static void holder_release(const GLAY_Mode * mode, void * local) {
  HolderLocal * l = (HolderLocal *)local;
  (void)mode;
  if (l) {
    l->allocator->free_fn(l->allocator->ctx, l);
  }
}

/* An anonymous block box around a frameset that is in no other. Its inline size is its container's, which the frameset may be
   wider or narrower than, and its margins are the frameset's: in a block container they collapse as those of a block's first
   and last child do, and in a flex or grid container, whose items' do not, they are in the holder. The frameset adds nothing
   to an intrinsic inline size but its margins, as in both pinned browsers. */
static GLAY_Result holder_step(const GLAY_Mode * mode, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_BlockModeData * data = (const GLAY_BlockModeData *)mode->ctx;
  const GLAY_ConstraintSpace * s = glay_step_space(step);
  const GLAY_Box * box = glay_step_box(step), * child = glay_box_first_child(box), * parent = glay_box_parent(box);
  const GLAY_Unit zero = glay_unit_zero();
  const GLAY_Unit basis = s->percent_inline.kind == GLAY_SIZE_DEFINITE ? s->percent_inline.value : zero;
  const bool item = parent && glay__box_flex_container(parent);
  GLAY_Dependencies deps;
  HolderMargins m;
  GLAY_Unit both;
  bool clamped = false;
  GLAY_Result r;
  if (glay_step_op(step) == GLAY_OP_RESUME) {
    return glay__monolith_resume(step, error);
  }
  if ((r = glay__read_margins(data->props, (const GMARK_CSS_Computed_Style *)glay_box_style(child), &s->flow, basis, &m.is, &m.ie, &m.bs,
           &m.be, &clamped, error)) != GLAY_OK) {
    return r;
  }
  both = glay_unit_add(m.is.value, m.ie.value, &clamped);
  glay_deps_init(&deps);
  glay_deps_exact(&deps, GLAY_FIELD_PERCENT_INLINE, s->percent_inline.value);
  glay_deps_exact(&deps, GLAY_FIELD_FLOW, zero);
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    GLAY_MeasureResult * out = NULL;
    both = glay_unit_max_of(both, zero);
    if ((r = glay_measure_result_create(glay_step_allocator(step), both, both, clamped, &deps, s, &out, error)) == GLAY_OK) {
      glay_step_answer_measure(step, out);
    }
    return r;
  }
  if (!s->environment) {
    return glay__block_fail(error, GLAY_ERR_INVALID, "A frameset is the size of the viewport, and there is no environment", "environment");
  }
  if (!*glay_step_local(step)) {
    const GLAY_Allocator * a = glay_step_allocator(step);
    HolderLocal * l = (HolderLocal *)a->calloc_fn(a->ctx, 1, sizeof *l);
    if (!l) {
      return glay__block_fail(error, GLAY_ERR_OOM, "Out of memory laying a frameset out", NULL);
    }
    l->allocator = a;
    *glay_step_local(step) = l;
    impose(&s->flow, glay__viewport_width(s->environment), glay__viewport_height(s->environment), s->environment, &l->space);
    glay_step_layout(step, child, &l->space);
    return GLAY_OK;
  }
  holder_release(mode, *glay_step_local(step)); /* a mode holds nothing when it answers */
  *glay_step_local(step) = NULL;
  {
    const GLAY_LayoutResult * res = glay_step_child_layout(step);
    const GLAY_Fragment * f = glay_layout_result_fragment(res);
    const GLAY_LogicalSize inside = glay_fragment_size_in(f, &s->flow);
    const GLAY_Box * split = glay__box_split_in(child);
    GLAY_LogicalSize size = inside;
    GLAY_LogicalOffset at = {.inline_offset = m.is.value, .block_offset = zero};
    GLAY_LayoutOutputs outputs;
    GLAY_FragmentBuilder * b = NULL;
    GLAY_Unit margins[4];
    memset(&outputs, 0, sizeof outputs);
    size.inline_size = s->fixed_inline.kind == GLAY_SIZE_DEFINITE ? s->fixed_inline.value
        : s->available_inline.kind == GLAY_SIZE_DEFINITE          ? s->available_inline.value
                                                                  : glay_unit_max_of(glay_unit_add(inside.inline_size, both, &clamped), zero);
    if (m.is.is_auto || m.ie.is_auto) {
      /* CSS 2 §10.3.3: what is left of the container goes to them, and nothing where nothing is. */
      GLAY_Unit left = glay_unit_sub(glay_unit_sub(size.inline_size, inside.inline_size, &clamped), both, &clamped);
      left = glay_unit_max_of(left, zero);
      at.inline_offset = !m.is.is_auto ? m.is.value : m.ie.is_auto ? glay_unit_mul_div(left, 1, 2, GLAY_ROUND_ZERO, &clamped) : left;
    }
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_INLINE, s->fixed_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_FIXED_BLOCK, s->fixed_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_INLINE, s->available_inline.value);
    glay_deps_exact(&deps, GLAY_FIELD_ENVIRONMENT, zero);
    if (item) {
      at.block_offset = m.bs.value;
      size.block_size = glay_unit_max_of(glay_unit_add(glay_unit_add(size.block_size, m.bs.value, &clamped), m.be.value, &clamped), zero);
      if (s->fixed_block.kind == GLAY_SIZE_DEFINITE) {
        size.block_size = s->fixed_block.value;
      }
    }
    else {
      glay_margin_strut_append(&outputs.start_margin_strut, m.bs.value);
      glay_margin_strut_append(&outputs.end_margin_strut, m.be.value);
    }
    if (split) {
      /* The inline boxes it breaks move it with them (CSS 2 §9.4.3). */
      GLAY_InsetBasis inset = {&s->flow, basis, s->percent_block};
      glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, s->percent_block.value);
      if ((r = glay__relative_chain(data->props, data->inl, split, parent, &inset, glay__box_new_pass(split), &at, &clamped, error)) !=
          GLAY_OK) {
        return r;
      }
    }
    glay__physical_edges(&s->flow, at.inline_offset, m.ie.value, m.bs.value, m.be.value, margins);
    if ((r = glay_fragment_builder_create(glay_step_allocator(step), box, &s->flow, &b, error)) != GLAY_OK) {
      return r;
    }
    if ((r = glay_fragment_builder_set_size(b, size, error)) != GLAY_OK ||
        (r = glay_fragment_builder_add_child(b, (GLAY_Fragment *)glay__mutable(f), at, error)) != GLAY_OK) {
      glay_fragment_builder_discard(b);
      return r;
    }
    if (!split) {
      glay__fragment_builder_set_child_margins(b, 0, margins);
    }
    return answer(step, b, clamped || glay_layout_result_clamped(res), &outputs, &deps, error);
  }
}

void glay__frameset_modes_init(GLAY_FramesetModes * modes, const GLAY_BlockModeData * base) {
  modes->data = *base;
  modes->holder = (GLAY_Mode){.name = "frameset holder", .step = holder_step, .release = holder_release, .ctx = &modes->data};
  modes->frameset = (GLAY_Mode){.name = "frameset", .step = frameset_step, .release = frameset_release, .ctx = &modes->data};
  modes->frame = (GLAY_Mode){.name = "frame", .step = frame_step, .ctx = &modes->data};
  modes->root = modes->frameset;
  modes->root.name = root_name;
}

bool glay__frameset_whole(const GLAY_Mode * mode) {
  return mode && (mode->step == holder_step || glay__frameset_mode(mode));
}

bool glay__frameset_frame(const GLAY_Mode * mode) {
  return mode && mode->step == frame_step;
}

bool glay__frameset_mode(const GLAY_Mode * mode) {
  return mode && (mode->step == frameset_step || mode->step == frame_step);
}

/* ---- box generation ---- */

GLAY_Result glay__gen_frameset(GLAY_Context * c, GLAY_Node n, GMARK_CSS_Computed_Style * style, uint64_t version, bool is_root,
    const Place * place, Made * out, GLAY_Error * error) {
  /* (CSS Positioned Layout 4: in the top layer while its `overlay` is `auto`.) */
  const uint32_t at = is_root ? 0 : glay__gen_top_index(c, n);
  const bool top = at && glay__is_keyword(gmark_css_computed_root(style, c->props.overlay), "auto");
  (void)error;
  out->makes_box = true;
  out->frameset = true;
  if (top) {
    /* Both pinned browsers: absolutely positioned whatever its `position` says, the viewport's size, placed by its insets
       and margins. */
    out->top = 2 * at;
    out->oof = GLAY_OOF_WAS_BLOCK; /* (where it would be, for insets that are `auto`) */
  }
  /* CSS Ruby 1, 2.2 inlinifies what a ruby box holds. */
  out->atomic = out->inline_level = !top && !is_root && place && place->ruby;
  out->mode = out->atomic ? &c->inl.atomic_frameset_mode : is_root ? &c->frameset.root : &c->frameset.frameset;
  out->style = style;
  out->version = version;
  return GLAY_OK;
}

/* A frameset whose children are being made boxes of. */
typedef struct Open {
  GLAY_Box * box;
  GLAY_Node next;  /* its next child to look at, or NULL */
  uint64_t cells;  /* the cells left */
  int32_t border;  /* its borders' width in px, before `zoom`: what a frameset in it with no `border` has */
} Open;

/* Read frameset `n`'s attributes onto its box, and open it. `around`: the frameset it is in, or NULL. */
static GLAY_Result open_frameset(GLAY_Context * c, GLAY_Node n, GLAY_Box * box, const Open * around, Open * out, GLAY_Error * error) {
  const double zoom = glay__used_zoom((const GMARK_CSS_Computed_Style *)glay_box_style(box));
  const uint64_t most = c->limits.max_grid_tracks;
  GLAY_HtmlRendering h;
  GLAY_BoxFrameset * rec;
  size_t columns, rows;
  GLAY_Result r;
  memset(&h, 0, sizeof h);
  h.size = sizeof h;
  h.frameset_border_width = -1;
  if (glay_styled_tree_has(c->tree, GLAY_STYLED_CB_HTML_RENDERING) &&
      (r = c->tree->html_rendering(c->tree->user, n, &h, error)) != GLAY_OK) {
    return r;
  }
  columns = tracks_of(h.frameset_columns, h.frameset_columns ? h.frameset_columns_length : 0, zoom, most, NULL);
  rows = tracks_of(h.frameset_rows, h.frameset_rows ? h.frameset_rows_length : 0, zoom, most, NULL);
  if ((uint64_t)columns > most || (uint64_t)rows > most) {
    return glay__gen_fail(error, GLAY_ERR_LIMIT, "A frameset has more columns or rows than the limit allows", "max_grid_tracks");
  }
  if (!(rec = glay__box_make_frameset(box, columns, rows, error))) {
    return GLAY_ERR_OOM;
  }
  tracks_of(h.frameset_columns, h.frameset_columns ? h.frameset_columns_length : 0, zoom, most, rec->track);
  tracks_of(h.frameset_rows, h.frameset_rows ? h.frameset_rows_length : 0, zoom, most, rec->track + columns);
  out->box = box;
  out->next = c->tree->first_child(c->tree->user, n);
  out->cells = (uint64_t)columns * rows;
  /* The Standard says when there is a border and never how wide; both pinned browsers: its own `border`, or the used width of the
     frameset around it, and no width without a border. */
  out->border = !h.frame_border ? 0 : h.frameset_border_width >= 0 ? h.frameset_border_width : around ? around->border : BORDER_PX;
  if (!glay_unit_from_px(out->border * zoom, &rec->border, NULL)) {
    rec->border = glay_unit_zero();
  }
  return GLAY_OK;
}

static GLAY_Result count_in(GLAY_Context * c, const GLAY_Box * box, GLAY_Error * error) {
  return glay__counters_element(c->counters, &c->props, (const GMARK_CSS_Computed_Style *)glay_box_style(box), false, error);
}

/* "The list of frame and frameset elements that are children of the frameset element", each in the next cell, row by row; every
   other child, and one past the last cell, has no box. `display` and `position` and the rest say nothing of them. */
GLAY_Result glay__gen_frameset_boxes(GLAY_Context * c, size_t count, GLAY_Node n, const Made * made, GLAY_Box * parent, GLAY_Error * error) {
  const GLAY_StyledTree * t = c->tree;
  GLAY_Box * holder = NULL, * box = NULL;
  Open * open = NULL;
  size_t depth = 0, cap = 0;
  GLAY_Result r;
  if (made->atomic || made->oof || made->mode == &c->frameset.root) {
    holder = parent; /* it is on a line, which it has no box for, or positioned, or the root */
  }
  else if ((r = glay__gen_append_sharing(c, parent, NULL, GLAY_PSEUDO_NONE, &c->frameset.holder,
           (const GMARK_CSS_Computed_Style *)glay_box_style(parent), glay_box_style_version(parent), 0, &holder, error)) != GLAY_OK) {
    gmark_css_computed_free(made->style);
    return r;
  }
  if ((r = glay__gen_append(c, holder, n, GLAY_PSEUDO_NONE, made, &box, error)) != GLAY_OK) {
    return r;
  }
  for (;;) {
    /* `box` of `n` has just been made. */
    if ((r = count_in(c, box, error)) != GLAY_OK) {
      break;
    }
    if (glay_box_mode(box)->step == frameset_step) {
      if ((uint64_t)count + depth + 3 > c->limits.max_depth) {
        r = glay__gen_fail(error, GLAY_ERR_LIMIT, "The tree is deeper than the limit allows", "max_depth");
        break;
      }
      if (depth == cap) {
        size_t more = cap ? cap * 2 : 8;
        Open * grown = (Open *)c->a->realloc_fn(c->a->ctx, open, more * sizeof *grown);
        if (!grown) {
          r = glay__gen_fail(error, GLAY_ERR_OOM, "Out of memory making a frameset's boxes", NULL);
          break;
        }
        open = grown;
        cap = more;
      }
      if ((r = open_frameset(c, n, box, depth ? &open[depth - 1] : NULL, &open[depth], error)) != GLAY_OK) {
        break;
      }
      depth++;
    }
    else {
      glay__counters_close(c->counters);
    }
    /* The next frame, here or in a frameset around. */
    Made next;
    memset(&next, 0, sizeof next);
    for (n = NULL; depth && !n;) {
      Open * o = &open[depth - 1];
      GLAY_Node at = o->next;
      if (!at || !o->cells) {
        glay__counters_close(c->counters);
        depth--;
        continue;
      }
      o->next = t->next_sibling(t->user, at);
      if (t->kind(t->user, at) != GLAY_NODE_ELEMENT) {
        continue;
      }
      next.mode = glay__gen_html_named(c, at, "frameset") ? &c->frameset.frameset
          : glay__gen_html_named(c, at, "frame")          ? &c->frameset.frame
                                                          : NULL;
      if (next.mode) {
        o->cells--;
        n = at;
      }
    }
    if (!n) {
      break;
    }
    if ((r = glay__gen_style(c, n, GLAY_PSEUDO_NONE, &next.style, &next.version, error)) != GLAY_OK) {
      break;
    }
    if (!next.style) {
      r = glay__gen_fail(error, GLAY_ERR_INTERNAL, "The tree gave an element no style", "style");
      break;
    }
    if ((r = glay__gen_append(c, open[depth - 1].box, n, GLAY_PSEUDO_NONE, &next, &box, error)) != GLAY_OK) {
      break;
    }
  }
  if (r != GLAY_OK && error && !error->node) {
    error->node = n;
  }
  c->a->free_fn(c->a->ctx, open);
  return r;
}
