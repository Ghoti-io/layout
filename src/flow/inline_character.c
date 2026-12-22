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
 * `text-align` by a string: the lines of a table's cells set so that the centers of their alignment characters lie on one axis of
 * their column (CSS Text 4, "Character-based Alignment in a Table Column"). table_character.c finds the axis; here is what one cell's
 * lines have to its two sides, and how far each line stands from the right to be on it. No browser has any of it, and the text leaves
 * much open; design.md section 12 says what was read into it:
 *
 * - each stretch of the cell's own text between two forced breaks is a string to align, by the first instance of the character in it;
 * - without one it is aligned as if the character stood at its end, in the cell's own font, whose room is left empty there;
 * - a stretch that has wrapped is set by the keyword, `right`;
 * - a line is moved only as far as it stays in its cell.
 */

#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout-inline/layout.h>

#include "inline_internal.h"
#include "paragraph_internal.h"

#include <string.h>

const char * glay__inline_character(const GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, size_t * length) {
  const GMARK_CSS_Value * v = glay__inline_get(s, env->p.text_align_all);
  *length = 0;
  if (!v || v->kind != GMARK_CSS_VAL_STRING) {
    return NULL;
  }
  *length = v->text.length;
  return v->text.length ? v->text.data : "";
}

/* How long `text` is alone on a line of style `s`. */
static GLAY_Result advance_of(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow, const char * text,
    size_t length, double * out, bool * clamped, GLAY_Error * error) {
  GLAYINLINE_ParagraphOptions po;
  GLAYINLINE_TextSpan span;
  GLAYINLINE_Paragraph * para = NULL;
  GLAYINLINE_Error ie;
  GLAY_Result r;
  *out = 0;
  if (!length) {
    return GLAY_OK;
  }
  memset(&po, 0, sizeof po);
  memset(&span, 0, sizeof span);
  memset(&ie, 0, sizeof ie);
  if ((r = glay__inline_text_style(env, s, &span.style, clamped, error)) != GLAY_OK) {
    return r;
  }
  span.length = length;
  po.writing_mode = glay__inline_writing_mode(flow);
  po.text_orientation = glay__inline_text_orientation_of(flow);
  po.no_wrap = true;
  po.strut_style = &span.style;
  GLAYINLINE_Result lr = glayinline_paragraph_create(text, length, &span, 1, &po, env->a, &para, &ie);
  if (lr == GLAYINLINE_OK) {
    lr = glayinline_paragraph_max_content(para, out);
  }
  glayinline_paragraph_free(para);
  return lr == GLAYINLINE_OK ? GLAY_OK : glay__inline_to_glay(lr, &ie, error);
}

GLAY_Result glay__inline_character_half(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    GLAY_Unit * out, bool * clamped, GLAY_Error * error) {
  size_t length;
  double advance = 0;
  const char * text = glay__inline_character(env, s, &length);
  GLAY_Result r = text ? advance_of(env, s, flow, text, length, &advance, clamped, error) : GLAY_OK;
  *out = glay_unit_zero();
  if (r == GLAY_OK && !glay_unit_from_measure(advance / 2, out, clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline measured a character as not a number", "layout-inline");
  }
  return r;
}

/* A line to be aligned: what it has from the axis to its two ends, the room of a character that is not there counted. */
typedef struct Aligned {
  double left, right;
  double missing; /* that room, which is past the text's right end */
} Aligned;

/* Of line `i` of `p`, by the string `text` of `length` bytes, `room` long in the cell's font. `*is` false: it is set by the keyword. */
static GLAY_Result align_line(const Para * p, size_t i, const GMARK_CSS_Flow * flow, bool begins, const char * text, size_t length,
    double advance, Aligned * out, bool * is, GLAY_Error * error) {
  const Holder * h = p->h;
  const GLAYINLINE_Line * l = &h->layout.lines[i];
  const bool vertical = glay__inline_vertical_flow(flow), upward = flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR;
  memset(out, 0, sizeof *out);
  *is = begins && l->last && !glay__inline_phantom(&p->b, h->text, l);
  if (!*is) {
    return GLAY_OK;
  }
  for (size_t at = l->start; length && at + length <= l->end; at++) {
    GLAYINLINE_Rect rects[1];
    size_t count = 0;
    if (memcmp(h->text + at, text, length) != 0) {
      continue;
    }
    const GLAYINLINE_Result lr = glayinline_layout_range_rects(h->paragraph, &h->layout, at, at + length, rects, 1, &count);
    if (lr != GLAYINLINE_OK) {
      GLAYINLINE_Error ie;
      memset(&ie, 0, sizeof ie);
      return glay__inline_to_glay(lr, &ie, error);
    }
    if (!count) {
      break; /* it has no room on the line: as good as not there */
    }
    /* (Where bidirectional text parts a string of several characters, the first piece on the line.) */
    const double center = vertical ? rects[0].y + rects[0].height / 2 : rects[0].x + rects[0].width / 2;
    const double low = center - l->offset, high = l->offset + l->extent - center;
    out->left = upward ? high : low;
    out->right = upward ? low : high;
    return GLAY_OK;
  }
  out->left = l->extent + advance / 2;
  out->right = advance / 2;
  out->missing = advance;
  return GLAY_OK;
}

/* A line's part in what is asked of all: `ctx`'s. */
typedef GLAY_Result (*LineFn)(void * ctx, const Para * p, size_t line, const Aligned * at, GLAY_Error * error);

static GLAY_Result each_line(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow, const Laid * laid,
    LineFn fn, void * ctx, bool * clamped, GLAY_Error * error) {
  const Para * ps[2] = {laid->first, laid->rest};
  size_t length;
  double advance;
  bool begins = true;
  const char * text = glay__inline_character(env, s, &length);
  GLAY_Result r;
  if (!text) {
    return GLAY_OK;
  }
  if ((r = advance_of(env, s, flow, text, length, &advance, clamped, error)) != GLAY_OK) {
    return r;
  }
  for (int k = 0; k < 2; k++) {
    for (size_t i = 0; ps[k] && i < ps[k]->h->layout.line_count; i++) {
      Aligned at;
      bool is;
      if ((r = align_line(ps[k], i, flow, begins, text, length, advance, &at, &is, error)) != GLAY_OK ||
          (is && (r = fn(ctx, ps[k], i, &at, error)) != GLAY_OK)) {
        return r;
      }
      begins = ps[k]->h->layout.lines[i].last;
    }
  }
  return GLAY_OK;
}

typedef struct Sides {
  GLAY_CharacterSides * out;
  bool * clamped;
} Sides;

static GLAY_Result widen(void * ctx, const Para * p, size_t line, const Aligned * at, GLAY_Error * error) {
  const Sides * s = (const Sides *)ctx;
  GLAY_Unit left, right;
  (void)p;
  (void)line;
  if (!glay_unit_from_measure(at->left, &left, s->clamped) || !glay_unit_from_measure(at->right, &right, s->clamped)) {
    return glay__inline_fail(error, GLAY_ERR_INTERNAL, "layout-inline placed a character at a position that is not a number", "layout-inline");
  }
  s->out->left = s->out->aligned ? glay_unit_max_of(s->out->left, left) : left;
  s->out->right = s->out->aligned ? glay_unit_max_of(s->out->right, right) : right;
  s->out->aligned = true;
  return GLAY_OK;
}

GLAY_Result glay__inline_character_sides(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    const Laid * laid, GLAY_CharacterSides * out, bool * clamped, GLAY_Error * error) {
  Sides sides = {out, clamped};
  return each_line(env, s, flow, laid, widen, &sides, clamped, error);
}

typedef struct Shifts {
  Room * room;
  const GMARK_CSS_Flow * flow;
  double axis;
} Shifts;

static GLAY_Result shift(void * ctx, const Para * p, size_t line, const Aligned * at, GLAY_Error * error) {
  const Shifts * s = (const Shifts *)ctx;
  const GLAYINLINE_Line * l = &p->h->layout.lines[line];
  const double top = glay__inline_line_block_pos(s->flow, &p->h->layout, l);
  double by = s->axis - at->right + at->missing;
  (void)error;
  by = by < l->remaining ? by : l->remaining;
  if (by > 0) {
    s->room->shifts[s->room->shift_count++] = (LineShift){top, top + glay__inline_line_thickness(s->flow, l), by};
  }
  return GLAY_OK;
}

GLAY_Result glay__inline_character_shifts(GLAY_InlineEnv * env, const GMARK_CSS_Computed_Style * s, const GMARK_CSS_Flow * flow,
    const Laid * laid, Room * room, bool * clamped, GLAY_Error * error) {
  const size_t lines = (laid->first ? laid->first->h->layout.line_count : 0) + (laid->rest ? laid->rest->h->layout.line_count : 0);
  Shifts shifts = {room, flow, glay_unit_to_px(env->character_axis.distance)};
  size_t length;
  if (!lines || !glay__inline_character(env, s, &length)) {
    return GLAY_OK;
  }
  room->upward = flow->writing_mode == GMARK_CSS_WRITING_MODE_SIDEWAYS_LR;
  if (!(room->shifts = (LineShift *)env->a->calloc_fn(env->a->ctx, lines, sizeof *room->shifts))) {
    return glay__inline_fail(error, GLAY_ERR_OOM, "Out of memory aligning the lines of a cell", NULL);
  }
  return each_line(env, s, flow, laid, shift, &shifts, clamped, error);
}

void glay__inline_character_free(const GLAY_Allocator * a, Room * room) {
  if (room->shifts) {
    a->free_fn(a->ctx, room->shifts);
  }
  room->shifts = NULL;
  room->shift_count = 0;
}
