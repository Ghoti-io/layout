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
 * The public text accessor for painting (paint_text.h): a line fragment's runs, with where each is, what it is of, and
 * the bytes of the box's text it stands for; the annotations, overflow marks and leaders of the line; and the styles of
 * the highlight pseudo-elements. The line's data is inline_lines.c's (one view of it, in inline_internal.h); this file only
 * puts the views in the shape a painter reads, and does the arithmetic of mapping a byte to its box and back.
 */

#include "../core/scale.h"
#include "../core/box_internal.h"
#include "../core/error_internal.h"
#include "../core/fragment_internal.h"
#include "inline_internal.h"

#include <ghoti.io/layout/paint_text.h>
#include <ghoti.io/markup/css/css_computed.h>

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

/* The style a run's box is drawn in: on a first-line paragraph its style as the ::first-line made it (box generation
   keeps it), where the box has one; else its own. */
static const void * style_of(const GLAY_Box * box, bool first_line) {
  const void * l = box && first_line ? glay__box_line_style(box) : NULL;
  return l ? l : box ? glay_box_style(box) : NULL;
}

static double zoom_of(const void * style) {
  return style ? glay__used_zoom((const GMARK_CSS_Computed_Style *)style) : 1.0;
}

bool glay_fragment_line_text(const GLAY_Fragment * fragment, GLAY_LineText * out) {
  GLAY_InlineLineView v;
  GLAY_InlineTextOverflow o;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !out || !glay__inline_line_view(fragment, &v)) {
    return false;
  }
  out->line = v.line;
  out->text = v.text;
  out->length = v.length;
  out->run_count = v.line->run_count;
  out->annotation_count = v.line->annotation_count;
  out->first_line = v.first_line;
  out->suppressed = v.suppressed;
  out->phantom = v.phantom;
  out->block_ellipsis = glay__inline_fragment_mark(fragment, &out->ellipsis_start, &out->ellipsis_end);
  out->text_overflow = glay__inline_fragment_text_overflow(fragment, &o);
  return true;
}

/* Whether every glyph of run `j` is one `text-overflow` hides (an object's run is hidden whole). */
static bool run_hidden(const GLAY_TextOverflow * o, size_t j, const GLAYINLINE_LineRun * run) {
  size_t glyphs = 0;
  bool whole = false;
  for (size_t i = 0; i < o->hidden_count; i++) {
    if (o->hidden[i].run == j) {
      glyphs += o->hidden[i].glyph_count;
      whole = whole || o->hidden[i].glyph_count == 0;
    }
  }
  return run->glyph_count ? glyphs >= run->glyph_count : whole;
}

/* What a run of a line and one of an annotation's text are told alike. */
static void run_out(const GLAY_InlineRunView * v, bool first_line, size_t index, GLAY_TextRun * out) {
  out->index = index;
  out->run = v->run;
  out->kind = (GLAY_TextRunKind)v->kind;
  out->box = v->kind == GLAY_INLINE_SPAN_HYPHEN ? NULL : v->box;
  out->style = v->style ? (const void *)v->style : style_of(v->box, first_line);
  out->zoom = zoom_of(out->style);
  out->span_start = v->span_start;
  out->span_end = v->span_end;
  out->x = v->x + v->dx;
  out->y = v->y + v->dy;
  out->width = v->width;
  out->height = v->height;
  out->dx = v->dx;
  out->dy = v->dy;
  out->origin_x = v->origin_x;
  out->origin_y = v->origin_y;
  out->quarter_turns = v->run->orientation == GLAYINLINE_ORIENT_RUN_CW ? 1u : v->run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? 3u : 0u;
}

/* The square of a symbol marker's shape, as Chromium places it: from the font's ascent A in whole px, its side (2A/3 + 1) / 2 and its top
   3 (A - 2A/3) / 2 under the ascent, in integer division. Along the line it begins at the marker's start; an outside marker is 2A/3 + 8 wide
   (glay__inline_symbol_marker()), and the shape is 1px in from its start, the side away from the item. */
static void symbol_square(const GLAY_InlineRunView * v, GLAY_TextRun * out) {
  const int ascent = (int)v->symbol_ascent, two = ascent * 2 / 3;
  const double side = (two + 1) / 2, in = v->symbol_outside ? 1 : 0;
  out->symbol = (GLAY_MarkerSymbol)v->symbol;
  out->symbol_size = side;
  out->symbol_x = out->x + (v->run->level & 1 ? out->width - side - in : in);
  out->symbol_y = v->run->glyphs[0].pen_y - v->origin_y + v->dy - ascent + 3 * (ascent - two) / 2;
}

bool glay_text_run(const GLAY_Fragment * fragment, size_t index, GLAY_TextRun * out) {
  GLAY_InlineLineView lv;
  GLAY_InlineRunView v;
  GLAY_InlineTextOverflow o;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !out || !glay__inline_line_view(fragment, &lv) || !glay__inline_run_view(fragment, index, &v)) {
    return false;
  }
  run_out(&v, lv.first_line, index, out);
  if (v.kind == GLAY_INLINE_SPAN_TEXT && v.run->start >= v.span_start) {
    out->box_offset = v.run->start - v.span_start;
  }
  out->vertical = !glay_flow_inline_is_horizontal(glay_fragment_flow(fragment));
  if (v.symbol && v.run->glyph_count) {
    symbol_square(&v, out);
  }
  if (glay__inline_fragment_text_overflow(fragment, &o)) {
    out->hidden = run_hidden(&o, index, v.run);
  }
  out->decorations = glay__inline_run_decorations(fragment, index, &out->decoration_count);
  return true;
}

bool glay_text_leader(const GLAY_Fragment * fragment, size_t run, const GLAYINLINE_Line ** line, const char ** text,
    size_t * length) {
  GLAY_InlineRunView v;
  const GLAYINLINE_Line * l;
  if (line) {
    *line = NULL;
  }
  if (text) {
    *text = NULL;
  }
  if (length) {
    *length = 0;
  }
  if (!fragment || !glay__inline_run_view(fragment, run, &v) || v.kind != GLAY_INLINE_SPAN_LEADER) {
    return false;
  }
  l = glay__inline_fragment_leader(fragment, v.run->start, text, length);
  if (line) {
    *line = l;
  }
  return l != NULL;
}

bool glay_text_letter_origin(const GLAY_Fragment * fragment, double * x, double * y) {
  double at[2] = {0, 0};
  const bool is = fragment && glay__inline_fragment_letter_origin(fragment, &at[0], &at[1]);
  if (x) {
    *x = at[0];
  }
  if (y) {
    *y = at[1];
  }
  return is;
}

bool glay_text_letter(const GLAY_Fragment * fragment, const GLAYINLINE_Line ** line, const char ** text, size_t * length) {
  const GLAYINLINE_Line * l = fragment ? glay__inline_fragment_letter(fragment, text, length) : NULL;
  if (!l) {
    if (text) {
      *text = NULL;
    }
    if (length) {
      *length = 0;
    }
  }
  if (line) {
    *line = l;
  }
  return l != NULL;
}

bool glay_text_overflow(const GLAY_Fragment * fragment, GLAY_TextOverflow * out) {
  if (!out) {
    return false;
  }
  if (!fragment) {
    memset(out, 0, sizeof *out);
    return false;
  }
  return glay__inline_fragment_text_overflow(fragment, out);
}

/* The index of the span of a line's paragraph that holds `byte`, SIZE_MAX for none: the first whose end is past it, if
   it begins at or before it (a span of no bytes holds none). */
static size_t span_of(const GLAY_Fragment * fragment, size_t byte, GLAY_InlineSpanView * out) {
  size_t lo = 0, hi = glay__inline_span_count(fragment);
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2;
    GLAY_InlineSpanView s;
    glay__inline_span_view(fragment, mid, &s);
    if (s.end <= byte) {
      lo = mid + 1;
    }
    else {
      hi = mid;
    }
  }
  if (lo < glay__inline_span_count(fragment)) {
    glay__inline_span_view(fragment, lo, out);
    if (out->start <= byte && byte < out->end) {
      return lo;
    }
  }
  return SIZE_MAX;
}

bool glay_text_annotation(const GLAY_Fragment * fragment, size_t index, GLAY_TextAnnotation * out) {
  GLAY_InlineAnnotationView v;
  GLAY_InlineLineView lv;
  size_t run;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !out || !glay__inline_line_view(fragment, &lv) || !glay__inline_annotation_view(fragment, index, &v)) {
    return false;
  }
  out->index = index;
  out->annotation = v.annotation;
  out->box = v.box;
  out->container = v.container;
  if (v.box || v.container) {
    out->style = style_of(v.box ? v.box : v.container, lv.first_line);
  }
  out->x = v.x;
  out->y = v.y;
  out->origin_x = v.origin_x;
  out->origin_y = v.origin_y;
  if (v.box || v.container) {
    out->dx = v.dx;
    out->dy = v.dy;
    out->x += v.dx;
    out->y += v.dy;
    return true;
  }
  /* An emphasis mark is drawn in the style of the text it marks, and moves with it. */
  run = glay__inline_run_of_byte(fragment, v.annotation->base_start);
  if (run != SIZE_MAX) {
    GLAY_InlineRunView rv;
    if (glay__inline_run_view(fragment, run, &rv)) {
      out->dx = rv.dx;
      out->dy = rv.dy;
      out->x += rv.dx;
      out->y += rv.dy;
      if (!out->style && !v.annotation->children && v.annotation->kind == GLAYINLINE_ANNOTATION_EMPHASIS) {
        out->style = style_of(rv.box, lv.first_line);
      }
    }
  }
  return true;
}

size_t glay_text_annotation_run_count(const GLAY_Fragment * fragment, size_t index) {
  GLAY_InlineAnnotationView v;
  return fragment && glay__inline_annotation_view(fragment, index, &v) ? v.run_count : 0;
}

bool glay_text_annotation_run(const GLAY_Fragment * fragment, size_t index, size_t run, GLAY_TextAnnotationRun * out) {
  GLAY_InlineLineView lv;
  GLAY_InlineAnnotationRunView v;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !out || !glay__inline_line_view(fragment, &lv) || !glay__inline_annotation_run_view(fragment, index, run, &v)) {
    return false;
  }
  run_out(&v.run, lv.first_line, run, &out->text);
  out->text.vertical = v.track->vertical;
  out->text.decorations = v.decorations;
  out->text.decoration_count = v.decoration_count;
  out->track = v.track;
  out->bytes = v.bytes;
  out->room_before = v.room_before;
  out->room_after = v.room_after;
  return true;
}

double glay_text_annotation_box_shift(const GLAY_Fragment * fragment, size_t index, size_t run, const GLAY_Box * box) {
  return fragment && box ? glay__inline_annotation_box_shift(fragment, index, run, box) : 0.0;
}

/* Whether the span is not its box's text but what a formula shows in place of it at a break (`linebreakmultchar`): all of it stands for all of
   that. (One of as many bytes needs no telling apart.) */
static bool stands_in(const GLAY_InlineSpanView * s) {
  size_t length = 0;
  (void)glay_box_text(s->box, &length);
  return glay__box_math(glay_box_parent(s->box)) && length != s->end - s->start;
}

bool glay_text_source(const GLAY_Fragment * fragment, size_t byte, GLAY_TextSource * out) {
  GLAY_InlineSpanView s;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !out || span_of(fragment, byte, &s) == SIZE_MAX) {
    return false;
  }
  out->box = s.box;
  out->kind = (GLAY_TextRunKind)s.kind;
  out->box_offset = byte - s.start;
  if (s.kind == GLAY_INLINE_SPAN_TEXT && s.box) {
    size_t at = 0;
    if (glay_box_text_source(s.box, &out->node, &at)) {
      out->node_offset = stands_in(&s) ? at : at + out->box_offset;
    }
  }
  return true;
}

bool glay_text_range(const GLAY_Fragment * fragment, const void * node, size_t node_start, size_t node_end, size_t * start,
    size_t * end) {
  GLAY_InlineLineView lv;
  size_t lo = SIZE_MAX, hi = 0;
  if (start) {
    *start = 0;
  }
  if (end) {
    *end = 0;
  }
  if (!fragment || !node || node_end < node_start || !glay__inline_line_view(fragment, &lv)) {
    return false;
  }
  for (size_t i = 0, n = glay__inline_span_count(fragment); i < n; i++) {
    GLAY_InlineSpanView s;
    const void * owner = NULL;
    size_t at = 0, from, to;
    glay__inline_span_view(fragment, i, &s);
    if (s.kind != GLAY_INLINE_SPAN_TEXT || !s.box || !glay_box_text_source(s.box, &owner, &at) || owner != node) {
      continue;
    }
    if (stands_in(&s)) {
      size_t length = 0;
      (void)glay_box_text(s.box, &length);
      if (node_start >= at + length || node_end <= at) {
        continue;
      }
      from = s.start;
      to = s.end;
    }
    else {
      /* The box's text is the node's data from `at`, for as many bytes as its span has. */
      from = node_start > at ? node_start : at;
      to = node_end < at + (s.end - s.start) ? node_end : at + (s.end - s.start);
      if (from >= to) {
        continue;
      }
      from = s.start + (from - at);
      to = s.start + (to - at);
    }
    /* Clipped to the line. */
    if (from < lv.line->start) {
      from = lv.line->start;
    }
    if (to > lv.line->end) {
      to = lv.line->end;
    }
    if (from >= to) {
      continue;
    }
    lo = from < lo ? from : lo;
    hi = to > hi ? to : hi;
  }
  if (lo == SIZE_MAX) {
    return false;
  }
  if (start) {
    *start = lo;
  }
  if (end) {
    *end = hi;
  }
  return true;
}

/* The number of UTF-16 code units the UTF-8 sequence at `text[i]` is, and its length in bytes (an ill-formed byte is one
   unit of one byte). */
static void unit_at(const char * text, size_t length, size_t i, size_t * bytes, size_t * units) {
  unsigned char c = (unsigned char)text[i];
  size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
  if (n > length - i) {
    n = 1;
  }
  for (size_t k = 1; k < n; k++) {
    if (((unsigned char)text[i + k] >> 6) != 2) {
      n = 1;
      break;
    }
  }
  *bytes = n;
  *units = n == 4 ? 2 : 1;
}

GLAY_Result glay_text_utf16_to_utf8(const char * text, size_t length, size_t offset, size_t * out) {
  size_t i = 0, units = 0;
  if (out) {
    *out = 0;
  }
  if (!out || (!text && length)) {
    return GLAY_ERR_INVALID;
  }
  while (i < length) {
    size_t bytes, u;
    unit_at(text, length, i, &bytes, &u);
    if (units + u > offset) {
      break; /* `offset` is at this character's start, or in the middle of its pair */
    }
    units += u;
    i += bytes;
  }
  if (units < offset && i >= length && units != offset) {
    return GLAY_ERR_INVALID;
  }
  *out = i;
  return GLAY_OK;
}

GLAY_Result glay_text_utf8_to_utf16(const char * text, size_t length, size_t offset, size_t * out) {
  size_t i = 0, units = 0;
  if (out) {
    *out = 0;
  }
  if (!out || (!text && length) || offset > length) {
    return GLAY_ERR_INVALID;
  }
  while (i < offset) {
    size_t bytes, u;
    unit_at(text, length, i, &bytes, &u);
    if (i + bytes > offset) {
      return GLAY_ERR_INVALID; /* in the middle of a character */
    }
    units += u;
    i += bytes;
  }
  *out = units;
  return GLAY_OK;
}

GLAY_Result glay_text_decoration_layout(const GLAY_Fragment * fragment, size_t start, size_t end,
    GLAYINLINE_DecorationLine kind, double offset, double thickness, GLAYINLINE_DecorationSkipInk skip_ink,
    GLAYINLINE_DecorationLayout * out, GLAY_Error * error) {
  GLAY_InlineLineView lv;
  if (!fragment || !out || !glay__inline_line_view(fragment, &lv)) {
    return fail(error, GLAY_ERR_INVALID, "A decoration is laid out over a line's fragment, into somewhere to go",
        !fragment ? "fragment" : !out ? "out" : "fragment");
  }
  if (start < lv.line->start) {
    start = lv.line->start;
  }
  if (end > lv.line->end) {
    end = lv.line->end;
  }
  if (start > end) {
    return fail(error, GLAY_ERR_INVALID, "The bytes to decorate are not on the line", "start");
  }
  return glay__inline_decoration_layout(fragment, start, end, kind, offset, thickness, skip_ink, out, error);
}

bool glay_text_box_fragments(const GLAY_Fragment * fragment, const GLAY_Box * box, GLAY_TextBoxFragments * out) {
  GLAY_InlineLineView lv;
  size_t lo = SIZE_MAX, hi = 0;
  GLAYINLINE_DecorationLayout lay;
  if (out) {
    memset(out, 0, sizeof *out);
  }
  if (!fragment || !box || !out || !glay__inline_line_view(fragment, &lv)) {
    return false;
  }
  for (size_t i = 0, n = glay__inline_span_count(fragment); i < n; i++) {
    GLAY_InlineSpanView s;
    bool inside = false;
    glay__inline_span_view(fragment, i, &s);
    if (s.kind != GLAY_INLINE_SPAN_TEXT || !s.box || s.end <= s.start) {
      continue;
    }
    for (const GLAY_Box * b = s.box; b && !inside; b = glay_box_parent(b)) {
      inside = b == box;
    }
    if (inside) {
      lo = s.start < lo ? s.start : lo;
      hi = s.end > hi ? s.end : hi;
    }
  }
  if (lo == SIZE_MAX) {
    return false;
  }
  /* The box's text begins on this line, or an earlier one; it ends on this line, or a later one. */
  out->first = lo >= lv.line->start;
  out->last = hi <= lv.line->end;
  memset(&lay, 0, sizeof lay);
  if (glay__inline_decoration_layout(fragment, lo, hi, GLAYINLINE_DECORATION_UNDERLINE, 0.0, 1.0, GLAYINLINE_DECORATION_SKIP_INK_NONE, &lay, NULL) ==
      GLAY_OK) {
    GLAYINLINE_DecorationLayout here;
    size_t at = SIZE_MAX;
    memset(&here, 0, sizeof here);
    /* Which line of the paragraph this is: the one the segments over its own bytes are on. */
    if (glay__inline_decoration_layout(fragment, lo > lv.line->start ? lo : lv.line->start, hi < lv.line->end ? hi : lv.line->end,
            GLAYINLINE_DECORATION_UNDERLINE, 0.0, 1.0, GLAYINLINE_DECORATION_SKIP_INK_NONE, &here, NULL) == GLAY_OK) {
      if (here.segment_count) {
        at = here.segments[0].line;
      }
      glayinline_decoration_layout_free(&here);
    }
    /* A segment is one thick along the line's cross axis; its length is the other side. */
    for (size_t i = 0; i < lay.segment_count; i++) {
      double len = lay.segments[i].box.width > lay.segments[i].box.height ? lay.segments[i].box.width : lay.segments[i].box.height;
      out->total += len;
      if (at != SIZE_MAX && lay.segments[i].line < at) {
        out->before += len;
      }
    }
    glayinline_decoration_layout_free(&lay);
  }
  return true;
}

double glay_text_box_shift(const GLAY_Fragment * fragment, const GLAY_Box * box) {
  return fragment && box ? glay__inline_box_shift(fragment, box) : 0.0;
}

GLAY_Result glay_context_box_element(const GLAY_Context * context, const GLAY_Box * box, GLAY_Node * element) {
  GLAY_ContextView v;
  GLAY_Node n;
  if (element) {
    *element = NULL;
  }
  if (!context || !box || !element) {
    return GLAY_ERR_INVALID;
  }
  glay__context_view(context, &v);
  n = (GLAY_Node)glay_box_node(box);
  if (!n || glay_box_anonymous(box)) {
    return GLAY_OK;
  }
  if (v.tree->kind(v.tree->user, n) == GLAY_NODE_TEXT) {
    n = v.tree->parent(v.tree->user, n);
  }
  *element = n;
  return GLAY_OK;
}

GLAY_Result glay_context_highlight_style(const GLAY_Context * context, GLAY_Node element, GLAY_Highlight highlight,
    const char * name, size_t name_length, GMARK_CSS_Computed_Style ** out, uint64_t * version, GLAY_Error * error) {
  GLAY_ContextView v;
  uint64_t ignored = 0;
  if (out) {
    *out = NULL;
  }
  if (version) {
    *version = 0;
  }
  if (!context || !element || !out) {
    return fail(error, GLAY_ERR_INVALID, "A highlight style is asked of a context, for an element, into somewhere to go",
        !context ? "context" : !element ? "element" : "out");
  }
  glay__context_view(context, &v);
  if (!v.tree->highlight_style) {
    return fail(error, GLAY_ERR_UNSUPPORTED, "The styled tree has no highlight_style callback", "highlight_style");
  }
  return v.tree->highlight_style(v.tree->user, element, highlight, name, name_length, out, version ? version : &ignored, error);
}
