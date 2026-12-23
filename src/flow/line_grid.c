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
 * Line grids (CSS Line Grid 1; design.md §12, "Line grids"): the grid a box makes from its own font and line height, where the
 * boxes in it are told it lies, and how far a line or a block-level box is moved to meet it.
 */

#include "../core/box_internal.h"
#include "../core/box_table.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include <ghoti.io/layout/box.h>
#include <ghoti.io/layout/fragment.h>
#include <ghoti.io/layout/macros.h>

#include "block_internal.h"
#include "flow_internal.h"
#include "paragraph_internal.h"
#include "text_internal.h"
#include "wrap.h"

#include <string.h>

/* What another laying of a box and all that is in it counts as, of GLAY_Limits::max_float_steps: 65,536 of them in a layout by default; and
   the first of a box that is told of the grid only then, as many boxes may need one. */
#define AGAIN_STEPS 4096
#define ONCE_STEPS 64

/* layout-inline's kinds in ::GLAY_GridBaseline's order. */
static const GLAYINLINE_DominantBaseline kinds[GLAY_GRID_BASELINES] = {
    [GLAY_GRID_BASELINE_ALPHABETIC] = GLAYINLINE_DOMINANT_BASELINE_ALPHABETIC,
    [GLAY_GRID_BASELINE_IDEOGRAPHIC] = GLAYINLINE_DOMINANT_BASELINE_IDEOGRAPHIC,
    [GLAY_GRID_BASELINE_MIDDLE] = GLAYINLINE_DOMINANT_BASELINE_MIDDLE,
    [GLAY_GRID_BASELINE_CENTRAL] = GLAYINLINE_DOMINANT_BASELINE_CENTRAL,
    [GLAY_GRID_BASELINE_MATHEMATICAL] = GLAYINLINE_DOMINANT_BASELINE_MATHEMATICAL,
    [GLAY_GRID_BASELINE_HANGING] = GLAYINLINE_DOMINANT_BASELINE_HANGING,
    [GLAY_GRID_BASELINE_TEXT_OVER] = GLAYINLINE_DOMINANT_BASELINE_TEXT_TOP,
    [GLAY_GRID_BASELINE_TEXT_UNDER] = GLAYINLINE_DOMINANT_BASELINE_TEXT_BOTTOM,
};

static GLAY_GridBaseline grid_kind(GLAYINLINE_DominantBaseline kind) {
  for (int i = 0; i < GLAY_GRID_BASELINES; i++) {
    if (kinds[i] == kind) {
      return (GLAY_GridBaseline)i;
    }
  }
  return GLAY_GRID_BASELINE_ALPHABETIC;
}

/* ---- the grid ---- */

/* `value` less as many `pitch`es as leave it from 0 to less than one. */
static int64_t remainder_of(int64_t value, int64_t pitch) {
  const int64_t over = value % pitch;
  return over < 0 ? over + pitch : over;
}

GLAY_Unit glay__line_grid_shift(const GLAY_LineGrid * grid, GLAY_GridBaseline kind, GLAY_Unit at) {
  const int64_t line = (int64_t)glay_unit_to_raw(grid->offset) + glay_unit_to_raw(grid->baseline[kind]);
  return glay_unit_from_raw(remainder_of(line - glay_unit_to_raw(at), glay_unit_to_raw(grid->pitch)), NULL);
}

GLAY_Unit glay__line_grid_shift_center(const GLAY_LineGrid * grid, GLAY_Unit from, GLAY_Unit to) {
  /* Between the text-over edge of a line and the text-under edge of it or of one so many after it: half a line apart, each. All here is
     twice what it is, so that the half is whole; the least unit is not halved. */
  const int64_t line = 2 * (int64_t)glay_unit_to_raw(grid->offset) + glay_unit_to_raw(grid->baseline[GLAY_GRID_BASELINE_TEXT_OVER]) +
      glay_unit_to_raw(grid->baseline[GLAY_GRID_BASELINE_TEXT_UNDER]);
  return glay_unit_from_raw(
      remainder_of(line - glay_unit_to_raw(from) - glay_unit_to_raw(to), glay_unit_to_raw(grid->pitch)) / 2, NULL);
}

/* How far below a line's block start the baseline of kind `want` is, where that of kind `has` is at `at`. */
static GLAY_Result baseline_from(GLAY_InlineEnv * env, const GLAYINLINE_TextStyle * ts, const GMARK_CSS_Flow * flow, double at,
    GLAYINLINE_DominantBaseline has, GLAYINLINE_DominantBaseline want, double * out, GLAY_Error * error) {
  const GLAYINLINE_WritingMode wm = glay__inline_writing_mode(flow);
  const GLAYINLINE_TextOrientation to = glay__inline_text_orientation_of(flow);
  double h = 0, w = 0;
  GLAY_Result r = GLAY_OK;
  if (has != want && ((r = glay__inline_baseline_height(env->a, ts, wm, to, has, &h, error)) != GLAY_OK ||
                         (r = glay__inline_baseline_height(env->a, ts, wm, to, want, &w, error)) != GLAY_OK)) {
    return r;
  }
  *out = glay__inline_over_at_block_start(flow) ? at - (w - h) : at + (w - h);
  return r;
}

GLAY_Result glay__line_grid_make(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_LineGrid * out, bool * clamped, GLAY_Error * error) {
  /* "positioned where they would fall if the contents of this element consisted entirely of line boxes filled with text (no sub-elements)
     using the first available font", which is one that has U+0020. */
  static const char text[] = " ";
  const GLAY_FontEntry * fonts = NULL;
  const GLAYINLINE_DominantBaseline kind = glay__inline_resolved_kind(glay__inline_dominant_of(env, style), flow);
  GLAYINLINE_ParagraphOptions po;
  GLAYINLINE_TextStyle ts;
  GLAYINLINE_Paragraph * para = NULL;
  GLAYINLINE_Layout layout;
  double advance = 0, thickness, axis;
  GLAY_Result r = glay__inline_fonts_for(env, style, &fonts, error);
  memset(out, 0, sizeof *out);
  memset(&layout, 0, sizeof layout);
  if (r != GLAY_OK || !fonts) {
    return r; /* (with no font there is no text to be on a grid) */
  }
  if ((r = glay__inline_text_style(env, style, &ts, clamped, error)) != GLAY_OK) {
    return r;
  }
  memset(&po, 0, sizeof po);
  if ((r = glay__rhythm_line_step(env->flow, style, &po.line_height_step, clamped, error)) != GLAY_OK) {
    return r;
  }
  po.white_space_collapse = GLAYINLINE_WHITE_SPACE_COLLAPSE_PRESERVE;
  po.strut = true;
  po.no_wrap = true;
  po.writing_mode = glay__inline_writing_mode(flow);
  po.text_orientation = glay__inline_text_orientation_of(flow);
  po.dominant_baseline = kind;
  if ((r = glay__inline_lay_alone(env->a, ts, &po, text, sizeof text - 1, &para, &layout, &advance, error)) != GLAY_OK) {
    goto done;
  }
  thickness = glay__inline_line_thickness(flow, &layout.lines[0]);
  axis = glay__inline_line_axis(flow, &layout.lines[0]);
  if (!glay_unit_from_measure(thickness, &out->pitch, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline");
    goto done;
  }
  /* A grid whose lines have no block size has one wherever a line or a box may be. */
  out->pitch = glay_unit_max_of(out->pitch, glay_unit_from_raw(1, NULL));
  for (int i = 0; i < GLAY_GRID_BASELINES; i++) {
    double at = 0;
    if ((r = baseline_from(env, &ts, flow, axis, kind, kinds[i], &at, error)) != GLAY_OK) {
      goto done;
    }
    if (!glay_unit_from_measure(at, &out->baseline[i], clamped)) {
      r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a baseline that is not a number", "layout-inline");
      goto done;
    }
  }
  out->active = true;
done:
  if (r != GLAY_OK) {
    memset(out, 0, sizeof *out);
  }
  glayinline_layout_free(&layout);
  glayinline_paragraph_free(para);
  return r;
}

/* ---- the properties ---- */

typedef enum BoxSnap { BOX_SNAP_NONE = 0, BOX_SNAP_START, BOX_SNAP_END, BOX_SNAP_CENTER, BOX_SNAP_BASELINE, BOX_SNAP_LAST_BASELINE } BoxSnap;

static BoxSnap box_snap(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->box_snap);
  return glay__is_keyword(v, "block-start")   ? BOX_SNAP_START
      : glay__is_keyword(v, "block-end")      ? BOX_SNAP_END
      : glay__is_keyword(v, "center")         ? BOX_SNAP_CENTER
      : glay__is_keyword(v, "baseline")       ? BOX_SNAP_BASELINE
      : glay__is_keyword(v, "last-baseline")  ? BOX_SNAP_LAST_BASELINE
                                              : BOX_SNAP_NONE;
}

static GLAY_LineSnapKind line_snap(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->line_snap);
  return glay__is_keyword(v, "baseline") ? GLAY_LINE_SNAP_BASELINE : glay__is_keyword(v, "contain") ? GLAY_LINE_SNAP_CONTAIN : GLAY_LINE_SNAP_NONE;
}

bool glay__box_snaps(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return box_snap(props, style) != BOX_SNAP_NONE;
}

bool glay__line_grid_used(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  return line_snap(props, style) != GLAY_LINE_SNAP_NONE || glay__box_snaps(props, style);
}

/* ---- where a box has it ---- */

GLAY_Result glay__line_grid_begin(GLAY_ModeStep * step, BlockLocal * l, GLAY_Error * error) {
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  BlockLineGrid * g = &l->lines;
  const struct GLAY_WrapToldBox * told = glay__wrap_told_box(&l->excl.told, l->box);
  if (told) {
    g->content = told->line;
    g->shifted = g->content.next;
  }
  if (!l->data->props->line_grids) {
    return GLAY_OK;
  }
  g->now = space->line_grid;
  g->end = g->now.end;
  g->now.end = glay_unit_zero();
  /* "If the box has a writing mode that is different than its parent, then the box creates a new line grid". */
  g->own = l->flow.writing_mode != space->flow.writing_mode ||
      (glay__block_styled(l->data, l->box) && glay__is_keyword(gmark_css_computed_root(style, l->data->props->line_grid), "create"));
  if (!g->own) {
    return GLAY_OK;
  }
  memset(&g->now, 0, sizeof g->now);
  return l->data->inl ? glay__line_grid_make(l->data->inl, style, &l->flow, &g->now, &l->clamped, error) : GLAY_OK;
}

/* The grid in the block formatting context `l`'s content is in. It "is restarted on each page": one the box makes starts in each of
   its fragments where that one's content does, and one from outside is where the space of the fragment says. */
static GLAY_LineGrid grid_in_context(BlockLocal * l) {
  GLAY_LineGrid out = l->lines.now;
  if (out.active && l->lines.own) {
    out.offset = glay_unit_add(glay__block_starts_at(l, &l->strut), glay__block_content_block_start(l), &l->clamped);
  }
  if (out.active) {
    out.offset = glay_unit_sub(out.offset, l->lines.shifted, &l->clamped); /* (its content is moved so far when all of it is laid out) */
  }
  return out;
}

GLAY_LineGrid glay__line_grid_at(const GLAY_LineGrid * grid, GLAY_Unit top) {
  GLAY_LineGrid out = *grid;
  if (out.active) {
    out.offset = glay_unit_from_raw(remainder_of((int64_t)glay_unit_to_raw(grid->offset) - glay_unit_to_raw(top), glay_unit_to_raw(grid->pitch)), NULL);
  }
  return out;
}

bool glay__line_grid_moves(const BlockLocal * l) {
  return l->lines.own && l->lines.now.active;
}

void glay__line_grid_child(BlockLocal * l, GLAY_Unit top) {
  const GLAY_LineGrid grid = grid_in_context(l);
  l->child_space.line_grid = glay__block_shares_context(l->child) ? grid : glay__line_grid_at(&grid, top);
  l->child_space.line_grid.end = l->lines.child == l->child ? l->lines.child_end : glay_unit_zero();
}

GLAY_LineGrid glay__line_grid_in(BlockLocal * l, GLAY_Unit top) {
  const GLAY_LineGrid grid = grid_in_context(l);
  return glay__line_grid_at(&grid, glay_unit_add(glay__block_starts_at(l, &l->strut), top, &l->clamped));
}

bool glay__line_grid_from(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_Box * holder) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const GLAY_Box * b = glay_box_parent(box);
  const GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  for (; b && b != holder; b = glay_box_parent(b)) {
    const GMARK_CSS_Computed_Style * s = glay__block_style_of(b);
    const GMARK_CSS_Flow f = gmark_css_computed_flow(s);
    if (f.writing_mode != flow.writing_mode || (!glay_box_anonymous(b) && glay__is_keyword(gmark_css_computed_root(s, props->line_grid), "create"))) {
      return false;
    }
  }
  return b == holder;
}

GLAY_Result glay__line_grid_spacing(GLAY_InlineEnv * env, const GLAY_Box * holder, double height, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  const GLAY_LineSnapKind kind = env->flow->line_grids ? line_snap(env->flow, glay__block_style_of(holder)) : GLAY_LINE_SNAP_NONE;
  const GMARK_CSS_Computed_Style * style;
  const GLAY_Box * parent;
  GMARK_CSS_Flow flow, over;
  GLAY_LineGrid grid;
  double step = 0;
  int64_t every, lines;
  GLAY_Result r;
  *out = glay_unit_zero();
  if (kind == GLAY_LINE_SNAP_NONE) {
    return GLAY_OK;
  }
  if ((r = glay__rhythm_line_step(env->flow, glay__block_style_of(holder), &step, clamped, error)) != GLAY_OK) {
    return r;
  }
  /* (The initial containing block, round the root element, has no style; its flow is the principal one.) */
  for (;; holder = parent) {
    style = glay__block_style_of(holder);
    parent = glay_box_parent(holder);
    flow = gmark_css_computed_flow(style);
    if (!parent || !glay_box_parent(parent) ||
        (!glay_box_anonymous(holder) && glay__is_keyword(gmark_css_computed_root(style, env->flow->line_grid), "create"))) {
      break;
    }
    over = glay_box_parent(glay_box_parent(parent)) ? gmark_css_computed_flow(glay__block_style_of(parent)) : env->root_flow;
    if (over.writing_mode != flow.writing_mode) {
      break;
    }
  }
  if ((r = glay__line_grid_make(env, style, &flow, &grid, clamped, error)) != GLAY_OK || !grid.active) {
    return r;
  }
  if (!glay_unit_from_measure(glay__rhythm_line(height, step), out, clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a line a height that is not a number", "layout-inline");
  }
  /* (Twice what it is: with `contain` lines are half a line of the grid apart.) */
  every = (int64_t)glay_unit_to_raw(grid.pitch) * (kind == GLAY_LINE_SNAP_CONTAIN ? 1 : 2);
  lines = (2 * (int64_t)glay_unit_to_raw(*out) + every - 1) / every;
  *out = glay_unit_from_raw((lines > 1 ? lines : 1) * every / 2, clamped);
  return GLAY_OK;
}

GLAY_Result glay__line_grid_again(GLAY_InlineEnv * env, const GLAY_Limits * limits, uint32_t rounds, GLAY_Error * error) {
  if (env) {
    env->root_steps += rounds ? AGAIN_STEPS : ONCE_STEPS;
    if (env->root_steps > limits->max_float_steps) {
      return glay__block_fail(error, GLAY_ERR_LIMIT, "Boxes in a line grid were laid out again too often", "max_float_steps");
    }
  }
  return GLAY_OK;
}

void glay__line_grid_absorb(BlockLocal * l, const GLAY_Dependencies * deps) {
  if (glay_deps_has(deps, GLAY_FIELD_LINE_GRID)) {
    l->lines.meets = true;
    l->lines.reads = l->lines.reads || !l->lines.own;
  }
}

void glay__line_grid_answer(const BlockLocal * l, GLAY_LayoutOutputs * out, GLAY_Dependencies * deps) {
  if (l->lines.found.has && !l->lines.own) {
    out->snap = l->lines.found;
  }
  /* Boxes that move to the grid, one in another, are each laid out where they were and where they go. The last is on the grid, whole
     lines from where the others are that went there, so that what is in them is laid out at a few places and not at two for each. (A box
     with a context of its own is told where the grid is from it, less so many whole lines.) */
  if (l->lines.reads && !l->independent) {
    glay_deps_whole_lines(deps);
  }
  else if (l->lines.reads) {
    glay_deps_exact(deps, GLAY_FIELD_LINE_GRID, glay_unit_zero());
  }
}

/* The grid is read, for a line of the box or a child of it. */
static void meet(BlockLocal * l) {
  l->lines.meets = true;
  l->lines.reads = l->lines.reads || !l->lines.own;
}

GLAY_Result glay__line_grid_shifted(GLAY_ModeStep * step, BlockLocal * l, GLAY_Unit shift, GLAY_Unit subject, uint8_t up, GLAY_Error * error) {
  BlockLineGrid * g = &l->lines;
  const GLAY_Unit was = g->shifted;
  GLAY_LineTold told = g->content;
  GLAY_LineGrid grid;
  GLAY_Result r;
  const bool wraps = glay__block_wraps(l) && !l->wrap.shape;
  bool reads;
  g->shifted = glay_unit_zero();
  if ((!g->meets && !wraps) || (!told.placed && glay_unit_cmp(shift, glay_unit_zero()) == 0)) {
    return GLAY_OK;
  }
  grid = glay__line_grid_in(l, glay_unit_zero());
  reads = g->meets && grid.active; /* (what met one that is not is refused) */
  if (!reads && !wraps) {
    return GLAY_OK;
  }
  if (reads) {
    told.placed = false; /* (how it goes up is known) */
    told.up = up;
    if (glay__line_grid_next(&told, &grid, glay__line_grid_at(&grid, was).offset, g->content.end, &g->plain, shift, subject, &l->clamped)) {
      l->excl.items_again = l->excl.lines_again = true;
    }
  }
  else {
    told.placed = true;
    told.top = told.next = shift;
    told.high = subject;
  }
  if (wraps && glay_unit_cmp(shift, was) != 0) {
    /* Unless all of it is above the content, in the one place and the other. */
    const GLAY_LogicalRect content = {{glay_unit_zero(), glay_unit_add(glay__block_content_block_start(l), glay_unit_min_of(shift, was), &l->clamped)},
        {l->content_inline, glay_unit_zero()}};
    const GLAY_LogicalRect at = glay__context_from_box(&l->floats.frame, content, &l->clamped);
    if (glay_unit_cmp(glay__wrap_end(glay__block_wrap_context(l)), at.offset.block_offset) > 0) {
      l->excl.items_again = true;
    }
  }
  if ((r = glay__wrap_told_add(l->allocator, &l->excl.telling, l->box, NULL, &told, error)) != GLAY_OK) {
    return r;
  }
  return glay__block_items_end(step, l, error);
}

/* What was moved to the grid in the box, `r`, after what was before. */
static void found(BlockLocal * l, const GLAY_SnapReport * r) {
  GLAY_SnapReport * f = &l->lines.found;
  const bool whole = f->whole || r->whole, loose = f->loose || r->loose;
  if (!f->has) {
    *f = *r;
  }
  f->whole = whole;
  f->loose = loose;
  f->has = true;
}

/* By how much a shift of `shift` makes taller what reports `r`. */
static int64_t grown(const GLAY_SnapReport * r, int64_t shift) {
  const int64_t to = shift < glay_unit_to_raw(r->room) ? shift : glay_unit_to_raw(r->room);
  return to > glay_unit_to_raw(r->gap) ? to - glay_unit_to_raw(r->gap) : 0;
}

GLAY_Unit glay__line_grid_content(BlockLocal * l, GLAY_Unit content, int which, const GLAY_Unit used[2]) {
  const GLAY_SnapReport * f = &l->lines.found;
  const GLAY_Unit base = glay_unit_sub(content, glay_unit_from_raw(grown(f, glay_unit_to_raw(f->shift)), &l->clamped), &l->clamped);
  if (which == 1) {
    return glay_unit_add(base, glay_unit_from_raw(2 * (int64_t)glay_unit_to_raw(l->lines.now.pitch), &l->clamped), &l->clamped);
  }
  return which == 0 ? base : glay_unit_from_raw(((int64_t)glay_unit_to_raw(glay_unit_max_of(base, used[0])) + glay_unit_to_raw(used[1])) / 2, NULL);
}

void glay__line_grid_size(BlockLocal * l, GLAY_Unit content, const GLAY_Unit used[3], GLAY_Unit * size) {
  GLAY_SnapReport * f = &l->lines.found;
  GLAY_Rhythm rhythm;
  bool clamped = false;
  l->lines.plain = *f;
  const int64_t base = glay_unit_to_raw(glay__line_grid_content(l, content, 0, used)), most = glay_unit_to_raw(glay__line_grid_content(l, content, 1, used));
  const int64_t low = glay_unit_to_raw(used[0]), high = glay_unit_to_raw(used[1]);
  int64_t gap = glay_unit_to_raw(f->gap), room = glay_unit_to_raw(f->room);
  /* As its content between a least height and a greatest one: else it is as tall as it is, wherever its lines are. */
  const bool grows = !l->clamp.active && !l->wrap.keeps && !l->wrap.held && !l->stepped && !l->contain_block && !l->cell &&
      glay_unit_cmp(used[2], glay__line_grid_content(l, content, 2, used)) == 0 &&
      glay__rhythm_inside(l->data->props, l->box, &rhythm, &clamped, NULL) == GLAY_OK && !rhythm.step;
  if (high < most && gap + high - base < room) {
    room = gap + high - base;
  }
  gap += low > base ? low - base : 0;
  f->gap = glay_unit_from_raw(grows && gap < room ? gap : GLAY_UNIT_MAX_RAW, NULL);
  f->room = glay_unit_from_raw(grows && gap < room ? room : GLAY_UNIT_MAX_RAW, NULL);
  *size = glay_unit_add(*size, l->lines.end, &l->clamped);
}

/* ---- lines ---- */

void glay__line_grid_lined(BlockLocal * l, const GLAY_InlineFloats * io) {
  if (io->snap.kind && io->snap.settled) {
    GLAY_SnapReport r;
    memset(&r, 0, sizeof r);
    r.whole = io->snap.kind != GLAY_LINE_SNAP_CONTAIN;
    r.shift = io->snap.moved;
    r.room = glay_unit_from_raw(GLAY_UNIT_MAX_RAW, NULL);
    found(l, &r);
  }
}

GLAY_Result glay__line_grid_lines(BlockLocal * l, GLAY_InlineFloats * io, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(l->box);
  const GLAY_LineSnapKind kind = l->data->props->line_grids ? line_snap(l->data->props, style) : GLAY_LINE_SNAP_NONE;
  if (kind == GLAY_LINE_SNAP_NONE) {
    return GLAY_OK;
  }
  meet(l);
  io->snap.grid = grid_in_context(l);
  if (!io->snap.grid.active) {
    return glay__block_refusal_add(l->allocator, l, l->box, "line-snap: lines whose place in their line grid is not known", "7.Z9", error);
  }
  io->snap.kind = kind;
  return GLAY_OK;
}

GLAY_Result glay__line_grid_line(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * style, const GLAYINLINE_TextStyle * strut,
    const GMARK_CSS_Flow * flow, GLAY_LineSnap * snap, bool * clamped, GLAY_Error * error) {
  const GLAYINLINE_DominantBaseline kind = glay__inline_resolved_kind(glay__inline_dominant_of(env, style), flow);
  double central = 0;
  GLAY_Result r;
  snap->baseline = grid_kind(kind);
  if (snap->kind != GLAY_LINE_SNAP_CONTAIN) {
    return GLAY_OK;
  }
  if ((r = baseline_from(env, strut, flow, 0, kind, GLAYINLINE_DOMINANT_BASELINE_CENTRAL, &central, error)) == GLAY_OK &&
      !glay_unit_from_measure(central, &snap->central, clamped)) {
    r = glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a baseline that is not a number", "layout-inline");
  }
  return r;
}

GLAY_Unit glay__line_grid_line_shift(const GLAY_LineSnap * snap, GLAY_Unit baseline, bool * clamped) {
  if (snap->kind == GLAY_LINE_SNAP_CONTAIN) {
    baseline = glay_unit_add(baseline, snap->central, clamped);
    return glay__line_grid_shift_center(&snap->grid, baseline, baseline);
  }
  return glay__line_grid_shift(&snap->grid, snap->baseline, baseline);
}

GLAY_Unit glay__line_grid_scaled_shift(const GLAY_LineSnap * snap, GLAY_Unit baseline, double factor, bool * clamped) {
  GLAY_LineSnap scaled = *snap;
  if (!glay_unit_from_measure(glay_unit_to_px(snap->central) * factor, &scaled.central, clamped)) {
    *clamped = true;
  }
  return glay__line_grid_line_shift(&scaled, baseline, clamped);
}

/* ---- boxes that are placed once they are laid out ---- */

/* The box starts `up` halves of what it grows by further up, so that a shift of its first line moves that by the rest, and space at its end
   by as much. The smaller of the two that puts its lines on the grid is taken, and of equal ones the shift. */
static void adjust(GLAY_LineTold * told, const GLAY_LineGrid * grid, int64_t line, int64_t had, const GLAY_SnapReport * report, bool * clamped) {
  const int64_t pitch = glay_unit_to_raw(grid->pitch), every = report->whole || pitch % 2 ? pitch : pitch / 2;
  const int64_t moved = glay_unit_to_raw(report->shift), gap = glay_unit_to_raw(report->gap), room = glay_unit_to_raw(report->room);
  const int64_t high = glay_unit_to_raw(told->high), low = high - had - grown(report, moved);
  const int64_t top = glay_unit_to_raw(told->top) + told->up * (high - low) / 2; /* of the box with neither */
  /* How far its first line, unmoved, is there below the grid's. */
  const int64_t past = top + line - moved - glay_unit_to_raw(grid->offset);
  const int64_t down = remainder_of(-past, every), space = told->up == 2 ? remainder_of(past, every) : 2 * remainder_of(past, every);
  const int64_t shift = down <= gap ? down : told->up == 2 ? every : 2 * down - gap;
  const bool shifts = shift < every && shift <= room, spaced = space <= room - gap;
  int64_t taller;
  if (!shifts && !spaced) {
    return;
  }
  taller = shifts && (!spaced || shift <= space) ? (shift > gap ? shift - gap : 0) : space;
  told->end = glay_unit_from_raw(shifts && (!spaced || shift <= space) ? 0 : space, clamped);
  told->next = glay_unit_from_raw(top - told->up * taller / 2, clamped);
}

bool glay__line_grid_next(GLAY_LineTold * told, const GLAY_LineGrid * grid, GLAY_Unit line, GLAY_Unit end, const GLAY_SnapReport * report,
    GLAY_Unit top, GLAY_Unit high, bool * clamped) {
  const int64_t rose = (int64_t)glay_unit_to_raw(told->top) - glay_unit_to_raw(top), grew = (int64_t)glay_unit_to_raw(high) - glay_unit_to_raw(told->high);
  if (told->placed && !told->up && grew != 0) {
    told->up = rose == grew ? 2 : 2 * rose - grew >= -1 && 2 * rose - grew <= 1 ? 1 : 0;
  }
  /* (Half of an odd number is not a unit.) */
  const int64_t unlike = 2 * rose - (int64_t)told->up * grew;
  told->odd = told->placed && (unlike < -1 || unlike > 1);
  told->placed = true;
  told->top = top;
  told->high = high;
  told->next = top;
  told->line = line;
  told->end = end;
  told->off = glay_unit_cmp(glay__line_grid_at(grid, top).offset, line) != 0;
  if (!told->off) {
    return false;
  }
  if (told->up && report->has) {
    adjust(told, grid, glay_unit_to_raw(line), glay_unit_to_raw(end), report, clamped);
  }
  told->line = glay__line_grid_at(grid, told->next).offset;
  return true;
}

/* ---- block-level boxes ---- */

/* "either the text-over-edge or text-under-edge baseline is chosen: whichever one is on the matching side of the central baseline". */
static bool over_first(const GLAY_LineGrid * grid) {
  return glay_unit_cmp(grid->baseline[GLAY_GRID_BASELINE_TEXT_OVER], grid->baseline[GLAY_GRID_BASELINE_TEXT_UNDER]) <= 0;
}

GLAY_Unit glay__line_grid_edge(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_LineGrid * grid, bool end, GLAY_Unit at) {
  if (box_snap(props, glay__block_style_of(box)) != (end ? BOX_SNAP_END : BOX_SNAP_START)) {
    return glay_unit_zero();
  }
  return glay__line_grid_shift(grid, over_first(grid) != end ? GLAY_GRID_BASELINE_TEXT_OVER : GLAY_GRID_BASELINE_TEXT_UNDER, at);
}

GLAY_Result glay__line_grid_box_shift(const GLAY_FlowProps * props, GLAY_InlineEnv * env, const GLAY_Box * box, const GLAY_Fragment * f,
    const GMARK_CSS_Flow * flow, const GLAY_LineGrid * grid, GLAY_Unit top, GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Computed_Style * style = glay__block_style_of(box);
  const GLAY_Unit end = glay_unit_add(top, glay_fragment_size_in(f, flow).block_size, clamped);
  const GLAY_Baselines at = glay_fragment_baselines(f);
  const GLAY_BaselineSource of = glay__fragment_baseline_source(f);
  const BoxSnap snap = box_snap(props, style);
  const bool last = snap == BOX_SNAP_LAST_BASELINE;
  const GMARK_CSS_Computed_Style * text = last ? of.last : of.first;
  GMARK_CSS_Flow tf;
  GLAYINLINE_TextStyle ts;
  GLAYINLINE_DominantBaseline kind;
  GLAY_Unit moved;
  double by = 0;
  GLAY_Result r;
  *out = glay_unit_zero();
  switch (snap) {
    case BOX_SNAP_NONE:
      return GLAY_OK;
    case BOX_SNAP_START:
      *out = glay__line_grid_shift(grid, over_first(grid) ? GLAY_GRID_BASELINE_TEXT_OVER : GLAY_GRID_BASELINE_TEXT_UNDER, top);
      return GLAY_OK;
    case BOX_SNAP_END:
      *out = glay__line_grid_shift(grid, over_first(grid) ? GLAY_GRID_BASELINE_TEXT_UNDER : GLAY_GRID_BASELINE_TEXT_OVER, end);
      return GLAY_OK;
    case BOX_SNAP_CENTER:
      *out = glay__line_grid_shift_center(grid, top, end);
      return GLAY_OK;
    case BOX_SNAP_BASELINE:
    case BOX_SNAP_LAST_BASELINE:
      break;
  }
  if (!env || !text || !(last ? at.has_last : at.has_first)) {
    return GLAY_OK; /* it has no line box, or none along this axis */
  }
  /* A box's baselines are its lines' alphabetic ones, or the central ones of a column of upright glyphs. */
  tf = gmark_css_computed_flow(text);
  kind = glay__inline_resolved_kind(glay__inline_dominant_of(env, text), &tf);
  if ((r = glay__inline_text_style(env, text, &ts, clamped, error)) != GLAY_OK ||
      (r = baseline_from(env, &ts, &tf, 0, glay__inline_resolved_kind(GLAYINLINE_DOMINANT_BASELINE_AUTO, &tf), kind, &by, error)) != GLAY_OK) {
    return r;
  }
  if (!glay_unit_from_measure(by, &moved, clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline gave a baseline that is not a number", "layout-inline");
  }
  *out = glay__line_grid_shift(grid, grid_kind(kind), glay_unit_add(glay_unit_add(top, last ? at.last : at.first, clamped), moved, clamped));
  return GLAY_OK;
}

/* A box that has lines on the grid (or boxes), and is to be on it itself. CSS Line Grid 1, "Interacting with other alignments": "Line snap as
   if the layout constraint does not apply", which is how it is laid out at `*top`, `size` tall; "Apply the layout constraint to the block";
   then "Adjust exactly one line box shift or space at the beginning or end of the block such that all of the snapping lines meet the line
   grid while maintaining the block layout constraint. The single adjustment chosen must be the smallest shift needed to achieve the result
   without causing overflow." It goes to `*top`, with `*end` more at its end; false where the text has nothing to choose.

   All is counted from the place where the first line needs no shift, `at`, where the box is `low` tall. Shifted by `s` there it is as much
   taller as `s` is more than `gap`, its height below its `min-height`, but for what is more than `room`, where its `max-height` ends it. A
   box whose height is its own is all gap. */
static bool one_adjustment(BoxSnap snap, const GLAY_LineGrid * grid, const GLAY_SnapReport * in, GLAY_Unit size, GLAY_Unit * top,
    GLAY_Unit * end, bool * clamped) {
  const int64_t pitch = glay_unit_to_raw(grid->pitch), from = glay_unit_to_raw(*top), moved = glay_unit_to_raw(in->shift);
  const int64_t every = in->whole || pitch % 2 ? pitch : pitch / 2;
  const int64_t gap = glay_unit_to_raw(in->gap), room = glay_unit_to_raw(in->room), more = room - gap;
  const int64_t at = from + moved, low = glay_unit_to_raw(size) - grown(in, moved);
  const int64_t over = glay_unit_to_raw(grid->baseline[GLAY_GRID_BASELINE_TEXT_OVER]), under = glay_unit_to_raw(grid->baseline[GLAY_GRID_BASELINE_TEXT_UNDER]);
  const int64_t first = glay_unit_to_raw(grid->offset) + (over > under ? over : under);
  int64_t s, to, space = 0;
  if (!in->has || (snap != BOX_SNAP_END && snap != BOX_SNAP_CENTER)) {
    return false;
  }
  if (snap == BOX_SNAP_END) {
    /* Its lines stay, and its end goes to the grid by space there. */
    space = remainder_of(first - from - glay_unit_to_raw(size), pitch);
    if (space <= more - grown(in, moved)) {
      *end = glay_unit_from_raw(space, NULL);
      return true;
    }
    /* That makes it higher than it may be: not so, maybe, where its first line needs no shift, or at the line's next place after that. */
    for (int64_t down = 0; down < pitch; down += every) {
      space = remainder_of(first - at - down - low, pitch);
      if (space <= more) {
        *top = glay_unit_from_raw(at + down, clamped);
        *end = glay_unit_from_raw(space, NULL);
        return true;
      }
    }
    space = 0;
    s = remainder_of(at + low - first, pitch) % every;
    if (s > gap) {
      s = room + remainder_of(at + low - first - gap, every); /* past its `max-height`, and over it */
    }
  }
  else {
    /* The example of a centered block: "remove the shift for the very first snapping line", center it, and where the lines are then nearer
       to the line of the grid above them, "add space below the last line in the block equal to twice that distance"; else "the first
       snapped line is shifted downward by twice that distance", or by it where that makes the box no taller. */
    const int64_t past = 2 * at + low - (2 * (int64_t)glay_unit_to_raw(grid->offset) + over + under);
    s = (remainder_of(past, pitch) + 1) / 2; /* (no further down than the middle) */
    if (s > gap) {
      s = gap + remainder_of(past - 2 * gap, pitch);
    }
    space = remainder_of(-past, pitch);
    if (space <= more && (space < s || s > room || s >= every)) { /* (shifted by `every` its line would be a line of the grid before that) */
      s = 0;
    }
    else {
      space = 0;
      if (s > room) {
        s = room + (remainder_of(past - gap - room, pitch) + 1) / 2; /* past its `max-height`, and over it */
      }
    }
  }
  if (s >= every) {
    return false;
  }
  to = from + remainder_of(moved - s, every);
  if (snap == BOX_SNAP_END && remainder_of(first - to - low - (s > gap ? (s < room ? s : room) - gap : 0), pitch) != 0) {
    to += every; /* (its end is on the grid once in a line, and its lines may be twice) */
  }
  *top = glay_unit_from_raw(to, clamped);
  *end = glay_unit_from_raw(space, NULL);
  return true;
}

GLAY_Result glay__line_grid_move(const GLAY_FlowProps * props, GLAY_InlineEnv * env, const GLAY_Box * box, const GLAY_LayoutResult * res,
    const GMARK_CSS_Flow * flow, const GLAY_LineGrid * grid, GLAY_Unit * top, GLAY_Unit * end, bool * settled, bool * clamped, GLAY_Error * error) {
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  const GLAY_Unit from = *top, had = *end;
  GLAY_Unit down;
  GLAY_Result r = glay__line_grid_box_shift(props, env, box, f, flow, grid, from, &down, clamped, error);
  *settled = r != GLAY_OK || glay_unit_cmp(down, glay_unit_zero()) == 0;
  if (*settled) {
    return r;
  }
  /* (what is in it may be of another size at each place, beside floats: then the same is asked of what it is there) */
  if (!one_adjustment(box_snap(props, glay__block_style_of(box)), grid, &glay_layout_result_outputs(res)->snap,
          glay_unit_sub(glay_fragment_size_in(f, flow).block_size, had, clamped), top, end, clamped) ||
      (glay_unit_cmp(*top, from) == 0 && glay_unit_cmp(*end, had) == 0)) {
    *top = glay_unit_add(from, down, clamped); /* as it is, until it and what is in it stay where they are */
    *end = glay_unit_zero();
  }
  return GLAY_OK;
}

void glay__line_grid_placed(BlockLocal * l, const GLAY_LayoutResult * res) {
  const GLAY_SnapReport * in = &glay_layout_result_outputs(res)->snap;
  const BlockLineGrid * g = &l->lines;
  const BoxSnap snap = l->data->props->line_grids && !l->data->wrapper && g->child == l->child
      ? box_snap(l->data->props, glay__block_style_of(l->child))
      : BOX_SNAP_NONE;
  GLAY_SnapReport r = *in;
  if (snap != BOX_SNAP_NONE) {
    const GLAY_Unit by = glay_unit_sub(l->floats.ask.top, g->child_from, &l->clamped);
    /* One at the place its margins gave it is there for what is in it, or because it is on the grid as it is. */
    if (!in->has || snap == BOX_SNAP_START || snap == BOX_SNAP_CENTER || glay_unit_cmp(by, glay_unit_zero()) != 0) {
      r.shift = by;
    }
    r.whole = in->whole || snap != BOX_SNAP_CENTER;
    r.loose = in->loose || g->once == l->child;
    r.gap = glay_unit_zero();
    r.room = glay_unit_from_raw(GLAY_UNIT_MAX_RAW, NULL);
    r.has = true;
  }
  if (r.has) {
    found(l, &r);
  }
}

/* Whether the edge or the baseline the current child is moved by is in this fragment of it. One that goes on after a break starts
   where its fragmentainer does, and is not moved from there. */
static bool snaps_here(const BlockLocal * l, const GLAY_LayoutResult * res) {
  const BoxSnap snap = box_snap(l->data->props, glay__block_style_of(l->child));
  const GLAY_BreakToken * t = glay_fragment_break_token(glay_layout_result_fragment(res));
  return !l->brk.on || (!glay__block_break_resumes(l) && !(t && glay_break_token_before(t)) &&
      (!t || glay_break_token_ended(t) || snap == BOX_SNAP_START || snap == BOX_SNAP_BASELINE));
}

bool glay__line_grid_keep(BlockLocal * l) {
  BlockLineGrid * g = &l->lines;
  if (g->child != l->child || !g->moves || g->kept == l->child ||
      glay_unit_cmp(glay_unit_add(g->child_from, l->brk.origin, &l->clamped), glay_unit_zero()) > 0) {
    return false;
  }
  g->kept = l->child;
  g->child_end = glay_unit_zero();
  glay__block_ask_lower(l, g->child_from);
  return true;
}

/* Whether a float or what the box wraps around reaches below `top`, in the context. */
static bool reached(BlockLocal * l, GLAY_Unit top) {
  return glay_unit_cmp(glay__exclusions_end(l->floats.space, GLAY_EXCLUSION_SIDE_START | GLAY_EXCLUSION_SIDE_END), top) > 0 ||
      (glay__block_wraps(l) && glay_unit_cmp(glay__wrap_end(glay__block_wrap_moved(l, glay__block_wrap_context(l))), top) > 0);
}

/* The current child is where it is to be, `r` as it is: if that was found without the fragmentainer, it is laid out there in it. */
static GLAY_Result placed_there(BlockLocal * l, bool * place, GLAY_Result r) {
  if (r == GLAY_OK && l->lines.trial == l->child) {
    l->lines.trial = NULL;
    l->lines.tried = l->child;
    glay__block_ask_lower(l, l->floats.ask.top);
    *place = false;
  }
  return r;
}

GLAY_Result glay__line_grid_box(BlockLocal * l, const GLAY_LayoutResult * res, bool * place, GLAY_Error * error) {
  const GLAY_LayoutOutputs * o = glay_layout_result_outputs(res);
  BlockAsk * ask = &l->floats.ask;
  BlockLineGrid * g = &l->lines;
  GLAY_LineGrid grid;
  GLAY_Unit to, end;
  bool settled;
  GLAY_Result r;
  if (!l->data->props->line_grids || l->data->wrapper) {
    return GLAY_OK;
  }
  grid = grid_in_context(l);
  if (grid.active && !glay__block_shares_context(l->child) && glay_deps_has(glay_layout_result_deps(res), GLAY_FIELD_LINE_GRID) &&
      glay_unit_cmp(glay__line_grid_at(&grid, ask->top).offset, glay_layout_result_key(res)->line_grid.offset) != 0) {
    return glay__block_fail(error, GLAY_ERR_INTERNAL, "A box was told of another place in its line grid than it has", "line-grid");
  }
  if ((glay_box_anonymous(l->child) && !glay__table_wrapper(l->child)) || o->collapsed_through ||
      box_snap(l->data->props, glay__block_style_of(l->child)) == BOX_SNAP_NONE) {
    return GLAY_OK;
  }
  if (g->kept == l->child || !snaps_here(l, res)) {
    return GLAY_OK;
  }
  meet(l);
  if (!grid.active) {
    return glay__block_refusal_add(l->allocator, l, l->child, "box-snap: a box whose place in its line grid is not known", "7.Z9", error);
  }
  if (g->child != l->child) {
    g->child = l->child;
    g->moves = 0;
    g->child_from = ask->top;
    g->child_end = glay_unit_zero();
    g->trial = g->tried = NULL;
  }
  to = ask->top;
  end = g->child_end;
  if ((r = glay__line_grid_move(l->data->props, l->data->inl, l->child, res, &l->flow, &grid, &to, &end, &settled, &l->clamped, error)) !=
          GLAY_OK ||
      settled || o->refusal_count) {
    return placed_there(l, place, r); /* (what is refused in it has no size to go by) */
  }
  if (g->moves && (o->snap.loose || g->once == l->child)) {
    g->once = l->child;
    return placed_there(l, place, GLAY_OK); /* (one that does not settle is moved no more often for those round it) */
  }
  /* Where a box goes from a place, and what it takes there, follows from where the grid is from it, and is the same whole lines lower: unless
     there is something round it. */
  const bool free = !reached(l, to);
  const GLAY_Unit in_line = free ? glay__line_grid_at(&grid, to).offset : to;
  if (g->moves && free == g->kept_free && glay_unit_cmp(in_line, g->kept_to) == 0 && glay_unit_cmp(end, g->kept_end) == 0) {
    /* "take the unsnapped result of layout ... then shift the block downward": from where it was, and by what it takes there. */
    g->once = l->child;
    g->moves = 0;
    end = glay_unit_zero();
    to = g->child_from;
    g->trial = NULL;
    g->tried = l->child;
  }
  else if (++g->moves > GLAY_LINE_GRID_MOVES) {
    g->trial = NULL;
    return glay__block_refusal_add(l->allocator, l, l->child, "box-snap: a box that no place in the grid settles", "7.Z9", error);
  }
  else if (glay__round_kept(g->moves)) {
    g->kept_to = in_line;
    g->kept_free = free;
    g->kept_end = end;
  }
  if (g->moves > 1) {
    if (l->brk.on && g->tried != l->child) {
      g->trial = l->child;
    }
    /* What is in it is of another size where it was put. Boxes that do so in one another multiply what each of them takes, which is
       held to a budget: that of the boxes that look for a place beside floats. */
    l->floats.steps += AGAIN_STEPS;
    if ((r = glay__block_beside_count(l, error)) != GLAY_OK) {
      return r;
    }
  }
  /* "take the unsnapped result of layout (including margin collapsing, clearance, etc.) as the block's initial position, then shift the
     block downward": as one with clearance is, whose margins do not join those before it. */
  if (l->leading) {
    if (!glay__block_child_trimmed(l)) {
      glay_margin_strut_append(&l->strut, l->child_margin_start);
      glay_margin_strut_append(&l->strut, o->start_margin_strut.positive);
      glay_margin_strut_append(&l->strut, o->start_margin_strut.negative);
    }
  }
  g->child_end = end;
  glay__block_ask_lower(l, to);
  *place = false;
  return GLAY_OK;
}
