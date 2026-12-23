/*
 * SPDX-License-Identifier: LGPL-3.0-only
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

/* The used values (CSSOM, "Resolved Values"; design.md §13): a value is written as CSS text, in unscaled px (CSS
   Viewport 1, `zoom`), and read back by markup as the property's value, so that markup serializes it as any other. */

#include "../core/scale.h"
#include "cssom_internal.h"
#include "../flow/grid.h"
#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_property.h>
#include <ghoti.io/markup/css/css_serialize.h>
#include <ghoti.io/math/decimal.h>

#include <stddef.h>
#include <string.h>

typedef enum Code {
  CODE_WIDTH,
  CODE_HEIGHT,
  CODE_INLINE_SIZE,
  CODE_BLOCK_SIZE,
  CODE_MARGIN,
  CODE_PADDING,
  CODE_INSET,
  CODE_TRANSFORM,
  CODE_TRANSFORM_ORIGIN,
  CODE_PERSPECTIVE_ORIGIN,
  CODE_LINE_HEIGHT,
  CODE_GRID
} Code;

/* A side: the four physical ones (GMARK_CSS_Side), then block-start, block-end, inline-start and inline-end. */
enum { BLOCK_START = 4, BLOCK_END, INLINE_START, INLINE_END };

/* Each used value's property, in the order of GLAY_CSSOMIds::value. */
#define VALUES(X) \
  X("width", CODE_WIDTH, 0) X("height", CODE_HEIGHT, 0) X("inline-size", CODE_INLINE_SIZE, 0) \
  X("block-size", CODE_BLOCK_SIZE, 0) \
  X("margin-top", CODE_MARGIN, 0) X("margin-right", CODE_MARGIN, 1) X("margin-bottom", CODE_MARGIN, 2) \
  X("margin-left", CODE_MARGIN, 3) X("margin-block-start", CODE_MARGIN, BLOCK_START) \
  X("margin-block-end", CODE_MARGIN, BLOCK_END) X("margin-inline-start", CODE_MARGIN, INLINE_START) \
  X("margin-inline-end", CODE_MARGIN, INLINE_END) \
  X("padding-top", CODE_PADDING, 0) X("padding-right", CODE_PADDING, 1) X("padding-bottom", CODE_PADDING, 2) \
  X("padding-left", CODE_PADDING, 3) X("padding-block-start", CODE_PADDING, BLOCK_START) \
  X("padding-block-end", CODE_PADDING, BLOCK_END) X("padding-inline-start", CODE_PADDING, INLINE_START) \
  X("padding-inline-end", CODE_PADDING, INLINE_END) \
  X("top", CODE_INSET, 0) X("right", CODE_INSET, 1) X("bottom", CODE_INSET, 2) X("left", CODE_INSET, 3) \
  X("inset-block-start", CODE_INSET, BLOCK_START) X("inset-block-end", CODE_INSET, BLOCK_END) \
  X("inset-inline-start", CODE_INSET, INLINE_START) X("inset-inline-end", CODE_INSET, INLINE_END) \
  X("transform", CODE_TRANSFORM, 0) X("transform-origin", CODE_TRANSFORM_ORIGIN, 0) \
  X("perspective-origin", CODE_PERSPECTIVE_ORIGIN, 0) X("line-height", CODE_LINE_HEIGHT, 0) \
  X("grid-template-rows", CODE_GRID, 1) X("grid-template-columns", CODE_GRID, 0)

#define NAME(name, code, side) name,
const char * const glay__cssom_value_names[] = {VALUES(NAME)};
const size_t glay__cssom_value_count = sizeof glay__cssom_value_names / sizeof glay__cssom_value_names[0];

_Static_assert(sizeof glay__cssom_value_names / sizeof glay__cssom_value_names[0] <=
        sizeof((GLAY_CSSOMIds *)0)->value / sizeof(GMARK_CSS_Property_Id),
    "GLAY_CSSOMIds holds every used value");

typedef struct Value {
  Code code;
  int side;
} Value;

#define ENTRY(name, code, side) {code, side},
static const Value kValues[] = {VALUES(ENTRY)};

/* ---- writing ---- */

/* Text being written: in `fixed` until it is longer, which only a track list can be. */
typedef struct Text {
  char fixed[640];
  char * s;
  size_t n, capacity;
  const GLAY_Allocator * allocator;
  bool oom;
} Text;

static void put_bytes(Text * t, const char * s, size_t n) {
  if (n > t->capacity - t->n) {
    const size_t most = SIZE_MAX / 2 - t->n;
    char * grown = n > most ? NULL : (char *)t->allocator->malloc_fn(t->allocator->ctx, 2 * (t->n + n));
    if (!grown) {
      t->oom = true;
      return;
    }
    memcpy(grown, t->s, t->n);
    if (t->s != t->fixed) {
      t->allocator->free_fn(t->allocator->ctx, t->s);
    }
    t->s = grown;
    t->capacity = 2 * (t->n + n);
  }
  memcpy(t->s + t->n, s, n);
  t->n += n;
}

static void put(Text * t, const char * s) {
  put_bytes(t, s, strlen(s));
}

/* Room for a sign, "0.", the zeros of the smallest double and its digits; or the digits and zeros of the largest. */
enum { NUMBER_MAX = 360 };

/* A number with every digit it has, whatever the locale: the value is read from this text, and the engine rounds what it
   shows of the value. Rounding here as well would round twice, and leave the wrong value behind. */
static void put_number(Text * t, double v) {
  char buf[NUMBER_MAX];
  size_t at = 0;
  GMATH_Decimal d;
  int point; /* digits before the point */
  if (v == 0 || gmath_decimal_shortest(v, &d) != GMATH_OK) {
    put(t, "0");
    return;
  }
  point = (int)d.length + d.exponent;
  if (d.negative) {
    buf[at++] = '-';
  }
  if (point <= 0) {
    buf[at++] = '0';
    buf[at++] = '.';
    for (; point < 0; point++) {
      buf[at++] = '0';
    }
    point = -1;
  }
  for (size_t i = 0; i < d.length; i++) {
    if (point >= 0 && i == (size_t)point) {
      buf[at++] = '.';
    }
    buf[at++] = d.digits[i];
  }
  for (int i = (int)d.length; i < point; i++) {
    buf[at++] = '0';
  }
  put_bytes(t, buf, at);
}

/* An entry of a matrix, 0 below 1e-9: the engine shows a number that small with an exponent, as one the page wrote, and
   here it is what the arithmetic left (the cosine in `matrix(6.12323e-17, 1, -1, 6.12323e-17, 0, 0)`). */
static void put_entry(Text * t, double v) {
  put_number(t, v > -1e-9 && v < 1e-9 ? 0 : v);
}

static void put_px(Text * t, double v) {
  put_number(t, v);
  put(t, "px");
}

/* The value set of `text` as a value of property `id`. */
static GMARK_CSS_Status parsed(const GLAY_CSSOMSnapshot * s, GMARK_CSS_Property_Id id, const Text * t,
    GMARK_CSS_Value_Set ** out) {
  GMARK_CSS_Property_Info info;
  GMARK_CSS_Property_Value value;
  GMARK_CSS_Status st;
  if (!gmark_css_registry_property_info(s->registry, id, &info)) {
    return GMARK_CSS_E_INTERNAL;
  }
  st = gmark_css_parse_property_text(s->registry, info.name, strlen(info.name), t->s, t->n, NULL, &value);
  if (st == GMARK_CSS_OK && (value.outcome != GMARK_CSS_PROP_RESULT_VALID || !value.set)) {
    st = GMARK_CSS_E_INTERNAL;
  }
  if (st == GMARK_CSS_OK) {
    *out = value.set;
    value.set = NULL;
  }
  gmark_css_property_value_free(&value);
  return st;
}

/* ---- reading ---- */

static const GMARK_CSS_Value * computed(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  return gmark_css_computed_root(style, id);
}

double glay__cssom_ranged(double px) {
  double most = glay_unit_to_px(glay_unit_max());
  return px > most ? most : px < -most ? -most : px;
}

GMARK_CSS_Status glay__cssom_length(const GMARK_CSS_Value * v, double basis, double * out) {
  GLAY_Unit b, u;
  GLAY_LengthKind kind;
  GLAY_Error error;
  bool clamped = false;
  GLAY_Result r;
  if (!v) {
    return GMARK_CSS_E_INTERNAL;
  }
  if (v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    if (!gmark_css_percentage_resolve(v, basis, out)) {
      return GMARK_CSS_E_INTERNAL;
    }
    *out = glay__cssom_ranged(*out);
    return GMARK_CSS_OK;
  }
  if (!v->math && v->kind == GMARK_CSS_VAL_DIMENSION && v->unit == GMARK_CSS_UNIT_PX) {
    *out = glay__cssom_ranged(v->number);
    return GMARK_CSS_OK;
  }
  memset(&error, 0, sizeof error);
  if (!glay_unit_from_px(basis, &b, &clamped)) {
    return GMARK_CSS_E_INTERNAL;
  }
  r = glay_length_resolve(v, &b, 1.0, &u, &kind, &clamped, &error);
  if (r != GLAY_OK || kind != GLAY_LENGTH_RESOLVED) {
    return r != GLAY_OK ? glay__cssom_status(r) : GMARK_CSS_E_INTERNAL;
  }
  *out = glay_unit_to_px(u);
  return GMARK_CSS_OK;
}

double glay__cssom_zoom(const GMARK_CSS_Computed_Style * style) {
  double z = glay__used_zoom(style);
  return z > 0 ? z : 1;
}

static int physical_side(const GMARK_CSS_Computed_Style * style, int side) {
  GMARK_CSS_Flow flow = gmark_css_computed_flow(style);
  switch (side) {
  case BLOCK_START: return (int)gmark_css_flow_block_side(&flow, false);
  case BLOCK_END: return (int)gmark_css_flow_block_side(&flow, true);
  case INLINE_START: return (int)gmark_css_flow_inline_side(&flow, false);
  case INLINE_END: return (int)gmark_css_flow_inline_side(&flow, true);
  default: return side;
  }
}

/* ---- sizes ---- */

/* The border box of `e`, and its content box's offset in it and size: physical, unzoomed px. */
typedef struct Boxes {
  double width, height;
  double content_x, content_y, content_width, content_height;
} Boxes;

/* Of the box a used value is of: all its fragments', or its first fragment's. "Such effects are applied per fragment: for example,
   rotation applied to a fragmented box will calculate a rotation origin for each fragment" (CSS Fragmentation 4, 6): what a transform and
   its origin are of is a fragment, and one value can be that of the first alone. */
typedef enum Extent { EXTENT_BOX, EXTENT_FIRST } Extent;

/* Whether `e` is a row, a column or a group of either, and whether a column or a group of them. */
static bool is_track(const GLAY_CSSOMEntry * e) {
  return e->part >= GLAY_TABLE_BOX_ROW_GROUP && e->part <= GLAY_TABLE_BOX_COLUMN && e->part != GLAY_TABLE_BOX_CELL;
}

static bool is_column(const GLAY_CSSOMEntry * e) {
  return e->part == GLAY_TABLE_BOX_COLUMN || e->part == GLAY_TABLE_BOX_COLUMN_GROUP;
}

/* A margin or padding where it does not apply: its own value, where a percentage or `auto` is nothing. */
static GMARK_CSS_Status unapplied(const GMARK_CSS_Value * v, double * px) {
  v = glay__value_single(v);
  *px = 0;
  return !v || v->kind == GMARK_CSS_VAL_KEYWORD ? GMARK_CSS_OK : glay__cssom_length(v, 0, px);
}

static GMARK_CSS_Status boxes_of(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e, Extent of, Boxes * out) {
  double z = glay__cssom_zoom(e->style) * GLAY_UNIT_PER_PX;
  GMARK_CSS_Flow flow = gmark_css_computed_flow(e->style);
  GLAY_Edges padding, border;
  GLAY_Unit side[4];
  GLAY_Error error;
  const GLAY_FragmentScroll * scroll;
  bool clamped = false;
  GLAY_Result r;
  double pad[4], edge[4], gutter[4] = {0, 0, 0, 0};
  if (is_track(e)) {
    /* It has no padding and no borders of its own, but both browsers take the padding of a column off its size. */
    GMARK_CSS_Status st = GMARK_CSS_OK;
    memset(out, 0, sizeof *out);
    out->width = out->content_width = (of == EXTENT_BOX ? e->width : e->first_width) / z;
    out->height = out->content_height = (of == EXTENT_BOX ? e->height : e->first_height) / z;
    for (int i = 0; is_column(e) && i < 4 && st == GMARK_CSS_OK; i++) {
      double * size = i == GMARK_CSS_SIDE_LEFT || i == GMARK_CSS_SIDE_RIGHT ? &out->content_width : &out->content_height;
      double px;
      st = unapplied(computed(e->style, s->props.padding[i]), &px);
      *size = *size > px ? *size - px : 0;
    }
    return st;
  }
  if (!e->has_padding) {
    return GMARK_CSS_E_INTERNAL;
  }
  memset(&error, 0, sizeof error);
  if ((r = glay__read_padding_border(&s->props, e->style, &flow, glay_unit_zero(), &padding, &border, &clamped, &error)) !=
      GLAY_OK) {
    return glay__cssom_status(r);
  }
  glay__physical_edges(&flow, border.inline_start, border.inline_end, border.block_start, border.block_end, side);
  const GLAY_FragmentTable * table = glay_fragment_table(e->grid ? e->grid : e->fragment);
  for (int i = 0; i < 4; i++) {
    /* (A frameset has no border of CSS, and its computed width is still what the style says, as in Chromium.) */
    edge[i] = e->frameset ? 0 : glay_unit_to_raw(table && table->has_border ? table->border[i] : side[i]) / z;
    pad[i] = glay_unit_to_raw(e->padding[i]) / z;
  }
  scroll = glay_fragment_scroll(e->fragment);
  if (scroll && scroll->scroll_container) {
    const GMARK_CSS_Flow * own = glay_fragment_flow(e->fragment);
    glay__physical_edges(own, scroll->gutter_inline_start, scroll->gutter_inline_end, scroll->gutter_block_start,
        scroll->gutter_block_end, side);
    for (int i = 0; i < 4; i++) {
      gutter[i] = glay_unit_to_raw(side[i]) / z;
    }
  }
  out->width = (of == EXTENT_BOX ? e->width : e->first_width) / z;
  out->height = (of == EXTENT_BOX ? e->height : e->first_height) / z;
  if (e->pieces > 1) {
    const bool horizontal = glay_flow_inline_is_horizontal(glay_fragment_flow(e->fragment));
    if (glay__is_keyword(computed(e->style, s->props.box_decoration_break), "clone")) {
      /* Each fragment has edges of its own; the box's size has them once, as `box-sizing` has it. */
      if (of == EXTENT_BOX) {
        *(horizontal ? &out->height : &out->width) -= (e->pieces - 1) * (horizontal ? edge[GMARK_CSS_SIDE_TOP] + pad[GMARK_CSS_SIDE_TOP] + edge[GMARK_CSS_SIDE_BOTTOM] + pad[GMARK_CSS_SIDE_BOTTOM]
                                                                                        : edge[GMARK_CSS_SIDE_LEFT] + pad[GMARK_CSS_SIDE_LEFT] + edge[GMARK_CSS_SIDE_RIGHT] + pad[GMARK_CSS_SIDE_RIGHT]);
      }
    }
    else if (of == EXTENT_FIRST) {
      const int cut = glay__cssom_block_side(glay_fragment_flow(e->fragment), true);
      edge[cut] = pad[cut] = 0; /* the last fragment's */
    }
  }
  out->content_x = edge[GMARK_CSS_SIDE_LEFT] + pad[GMARK_CSS_SIDE_LEFT] + gutter[GMARK_CSS_SIDE_LEFT];
  out->content_y = edge[GMARK_CSS_SIDE_TOP] + pad[GMARK_CSS_SIDE_TOP] + gutter[GMARK_CSS_SIDE_TOP];
  out->content_width = out->width - out->content_x -
      (edge[GMARK_CSS_SIDE_RIGHT] + pad[GMARK_CSS_SIDE_RIGHT] + gutter[GMARK_CSS_SIDE_RIGHT]);
  out->content_height = out->height - out->content_y -
      (edge[GMARK_CSS_SIDE_BOTTOM] + pad[GMARK_CSS_SIDE_BOTTOM] + gutter[GMARK_CSS_SIDE_BOTTOM]);
  out->content_width = out->content_width > 0 ? out->content_width : 0;
  out->content_height = out->content_height > 0 ? out->content_height : 0;
  return GMARK_CSS_OK;
}

/* The reference box of a transform (CSS Transforms 1, transform-box): a box with a CSS layout box takes `fill-box` as
   `content-box`, and `stroke-box` and `view-box` as `border-box`. Zero with no box. */
static GMARK_CSS_Status reference(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e,
    const GMARK_CSS_Computed_Style * style, double * width, double * height) {
  const GMARK_CSS_Value * v = computed(style, s->props.transform_box);
  Boxes b;
  GMARK_CSS_Status st;
  *width = *height = 0;
  if (!e || !e->fragment || e->kind == GLAY_CSSOM_BREAK) {
    return GMARK_CSS_OK;
  }
  if ((st = boxes_of(s, e, EXTENT_FIRST, &b)) != GMARK_CSS_OK) {
    return st;
  }
  if (glay__is_keyword(v, "content-box") || glay__is_keyword(v, "fill-box")) {
    *width = b.content_width;
    *height = b.content_height;
  }
  else {
    *width = b.width;
    *height = b.height;
  }
  return GMARK_CSS_OK;
}

static GMARK_CSS_Status transform_value(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e,
    const GMARK_CSS_Computed_Style * style, bool * applies, Text * t) {
  const GMARK_CSS_Value * v = computed(style, s->props.transform);
  double width, height, m[16];
  GLAY_Unit w, h;
  GLAY_Error error;
  bool clamped = false, flat;
  GMARK_CSS_Status st;
  GLAY_Result r;
  if (!v || glay__is_keyword(v, "none")) {
    return GMARK_CSS_OK;
  }
  if ((st = reference(s, e, style, &width, &height)) != GMARK_CSS_OK) {
    return st;
  }
  memset(&error, 0, sizeof error);
  if (!glay_unit_from_px(width, &w, &clamped) || !glay_unit_from_px(height, &h, &clamped)) {
    return GMARK_CSS_E_INTERNAL;
  }
  if ((r = glay__transform_list_matrix(v, w, h, m, &clamped, &error)) != GLAY_OK) {
    return glay__cssom_status(r);
  }
  /* Column-major: a 2D matrix leaves the third row and column, and the perspective row, those of the identity. */
  flat = m[2] == 0 && m[3] == 0 && m[6] == 0 && m[7] == 0 && m[8] == 0 && m[9] == 0 && m[10] == 1 && m[11] == 0 &&
      m[14] == 0 && m[15] == 1;
  if (flat) {
    static const int at[6] = {0, 1, 4, 5, 12, 13};
    put(t, "matrix(");
    for (int i = 0; i < 6; i++) {
      put(t, i ? ", " : "");
      put_entry(t, m[at[i]]);
    }
  }
  else {
    put(t, "matrix3d(");
    for (int i = 0; i < 16; i++) {
      put(t, i ? ", " : "");
      put_entry(t, m[i]);
    }
  }
  put(t, ")");
  *applies = true;
  return GMARK_CSS_OK;
}

/* `transform-origin` and `perspective-origin`, "like height": the used offsets from the reference box's corner. */
static GMARK_CSS_Status origin_value(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e, Code code, bool * applies,
    Text * t) {
  GMARK_CSS_Property_Id id = code == CODE_TRANSFORM_ORIGIN ? s->props.transform_origin : s->props.perspective_origin;
  const GMARK_CSS_Value * v = computed(e->style, id);
  const GMARK_CSS_Value * parts;
  size_t n;
  double width, height, at[3] = {0, 0, 0};
  GMARK_CSS_Status st;
  if (!v) {
    return GMARK_CSS_E_INTERNAL;
  }
  if ((st = reference(s, e, e->style, &width, &height)) != GMARK_CSS_OK) {
    return st;
  }
  parts = v->kind == GMARK_CSS_VAL_LIST ? v->children : v;
  n = v->kind == GMARK_CSS_VAL_LIST ? v->child_count : 1;
  for (size_t i = 0; i < n && i < 3; i++) {
    if ((st = glay__cssom_length(&parts[i], i == 0 ? width : i == 1 ? height : 0, &at[i])) != GMARK_CSS_OK) {
      return st;
    }
  }
  put_px(t, at[0]);
  put(t, " ");
  put_px(t, at[1]);
  if (at[2] != 0) {
    put(t, " ");
    put_px(t, at[2]);
  }
  *applies = true;
  return GMARK_CSS_OK;
}

/* `line-height` computed to a number: the used value is that many of the font size (CSS Inline 3). */
static GMARK_CSS_Status line_height_value(const GLAY_CSSOMSnapshot * s, const GMARK_CSS_Computed_Style * style,
    bool * applies, Text * t) {
  const GMARK_CSS_Value * v = glay__value_single(computed(style, s->ids.line_height));
  const GMARK_CSS_Value * size = glay__value_single(computed(style, s->ids.font_size));
  double px;
  GMARK_CSS_Status st;
  if (!v || v->math || (v->kind != GMARK_CSS_VAL_NUMBER && v->kind != GMARK_CSS_VAL_INTEGER && v->kind != GMARK_CSS_VAL_ZERO)) {
    return GMARK_CSS_OK;
  }
  if ((st = glay__cssom_length(size, 0, &px)) != GMARK_CSS_OK) {
    return st;
  }
  put_px(t, v->kind == GMARK_CSS_VAL_ZERO ? 0 : px * v->number);
  *applies = true;
  return GMARK_CSS_OK;
}

/* A sticky box's inset is its own where it is not `auto`, a percentage of its scrollport (CSS Position 3, 3.1) less the
   padding there, as both pinned browsers have it (sticky_port(), fragment.c). */
static GMARK_CSS_Status sticky_inset(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e, int side, double * px,
    bool * applies) {
  const GLAY_CSSOMScroller * sc;
  const GLAY_FragmentScroll * scroll;
  GLAY_LogicalSize port;
  GLAY_Unit basis, v, padding[4];
  GLAY_Error error;
  bool set = false, clamped = false, vertical = side == GMARK_CSS_SIDE_TOP || side == GMARK_CSS_SIDE_BOTTOM;
  GLAY_Result r;
  if (e->scroller == GLAY_CSSOM_NONE) {
    return GMARK_CSS_OK;
  }
  sc = &s->scrollers[e->scroller];
  scroll = glay_fragment_scroll(sc->fragment);
  port = scroll->scrollport.size;
  basis = vertical == glay_flow_inline_is_horizontal(glay_fragment_flow(sc->fragment)) ? port.block_size : port.inline_size;
  if (glay__fragment_padding(sc->fragment, padding)) {
    basis = glay_unit_sub(basis, glay_unit_add(padding[vertical ? GMARK_CSS_SIDE_TOP : GMARK_CSS_SIDE_LEFT],
        padding[vertical ? GMARK_CSS_SIDE_BOTTOM : GMARK_CSS_SIDE_RIGHT], &clamped), &clamped);
    basis = glay_unit_max_of(basis, glay_unit_zero());
  }
  memset(&error, 0, sizeof error);
  if ((r = glay__inset(e->style, s->props.inset[side], &basis, &set, &v, &clamped, &error)) != GLAY_OK) {
    return glay__cssom_status(r);
  }
  if (set) {
    *px = glay_unit_to_raw(v) / (glay__cssom_zoom(e->style) * GLAY_UNIT_PER_PX);
    *applies = true;
  }
  return GMARK_CSS_OK;
}

/* The value of a property of a box. */
static GMARK_CSS_Status box_value(const GLAY_CSSOMSnapshot * s, const GLAY_CSSOMEntry * e, Value what, bool * applies,
    Text * t) {
  double z = glay__cssom_zoom(e->style) * GLAY_UNIT_PER_PX;
  GMARK_CSS_Status st;
  double px = 0;
  int side;
  switch (what.code) {
  case CODE_WIDTH:
  case CODE_HEIGHT:
  case CODE_INLINE_SIZE:
  case CODE_BLOCK_SIZE: {
    /* They do not apply to non-replaced inline boxes (CSS 2 §10.2 and §10.5). */
    GMARK_CSS_Flow flow = gmark_css_computed_flow(e->style);
    bool horizontal = glay_flow_inline_is_horizontal(&flow);
    bool width = what.code == CODE_WIDTH || (what.code == CODE_INLINE_SIZE && horizontal) ||
        (what.code == CODE_BLOCK_SIZE && !horizontal);
    Boxes b;
    if (e->kind != GLAY_CSSOM_BOX || !e->fragment) {
      return GMARK_CSS_OK;
    }
    if ((st = boxes_of(s, e, EXTENT_BOX, &b)) != GMARK_CSS_OK) {
      return st;
    }
    /* The property's own value: the box `box-sizing` names. */
    if (glay__is_keyword(computed(e->style, s->props.box_sizing), "border-box")) {
      px = width ? b.width : b.height;
    }
    else {
      px = width ? b.content_width : b.content_height;
    }
    break;
  }
  case CODE_MARGIN:
  case CODE_PADDING: {
    bool margin = what.code == CODE_MARGIN;
    if (e->fragment && (is_track(e) || (margin && e->part == GLAY_TABLE_BOX_CELL))) {
      side = physical_side(e->style, what.side);
      if ((st = unapplied(computed(e->style, margin ? s->props.margin[side] : s->props.padding[side]), &px)) != GMARK_CSS_OK) {
        return st;
      }
      break;
    }
    const GLAY_FragmentTable * grid = margin || !e->grid ? NULL : glay_fragment_table(e->grid);
    if (grid && grid->collapsed) { /* it has none */
      side = physical_side(e->style, what.side);
      if ((st = unapplied(computed(e->style, s->props.padding[side]), &px)) != GMARK_CSS_OK) {
        return st;
      }
      break;
    }
    if (margin ? !e->has_margin : !e->has_padding) {
      /* A forced break takes neither; a box with no fragment was never placed. */
      return e->kind == GLAY_CSSOM_BREAK || !e->fragment ? GMARK_CSS_OK : GMARK_CSS_E_INTERNAL;
    }
    side = physical_side(e->style, what.side);
    px = glay_unit_to_raw(margin ? e->margin[side] : e->padding[side]) / z;
    break;
  }
  case CODE_INSET: {
    GLAY_Position position = e->frame ? GLAY_POSITION_STATIC : glay__position(&s->props, e->style);
    side = physical_side(e->style, what.side);
    if (position == GLAY_POSITION_STATIC || !e->fragment || is_column(e)) {
      return GMARK_CSS_OK;
    }
    if (position == GLAY_POSITION_STICKY) {
      st = sticky_inset(s, e, side, &px, applies);
      if (st != GMARK_CSS_OK || !*applies) {
        return st;
      }
      break;
    }
    if (!(e->insets & (1u << side))) {
      return GMARK_CSS_E_INTERNAL;
    }
    px = glay_unit_to_raw(e->inset[side]) / z;
    break;
  }
  case CODE_TRANSFORM_ORIGIN:
  case CODE_PERSPECTIVE_ORIGIN:
    /* They apply to transformable boxes. */
    return e->kind == GLAY_CSSOM_BOX && e->fragment ? origin_value(s, e, what.code, applies, t) : GMARK_CSS_OK;
  default:
    return GMARK_CSS_E_INTERNAL;
  }
  put_px(t, px);
  *applies = true;
  return GMARK_CSS_OK;
}

/* ---- the tracks of a grid ---- */

typedef struct TrackText {
  Text * t;
  const GLAY_Unit * size;
  uint32_t at, count;
  double unit; /* raw units in an unzoomed px */
  bool open;   /* a line's names are being written */
} TrackText;

static void put_track(TrackText * w) {
  put(w->t, w->open ? "] " : w->at ? " " : "");
  w->open = false;
  put_px(w->t, glay_unit_to_raw(w->size[w->at++]) / w->unit);
}

static GMARK_Tree_Status put_ident(void * user, const char * bytes, size_t length) {
  put_bytes((Text *)user, bytes, length);
  return GMARK_TREE_OK;
}

static bool put_listed(void * user, const char * name, size_t length) {
  TrackText * w = (TrackText *)user;
  if (!name) {
    if (w->at < w->count) {
      put_track(w);
    }
    return !w->t->oom;
  }
  const GMARK_Tree_Sink sink = {put_ident, w->t};
  put(w->t, w->open ? " " : w->at ? " [" : "[");
  w->open = true;
  return gmark_css_serialize_identifier(name, length, &sink) == GMARK_CSS_OK && !w->t->oom;
}

/* The names of a subgrid's own list, a bracketed set for each line. */
static bool put_line_name(void * user, const char * name, size_t length) {
  TrackText * w = (TrackText *)user;
  if (name) {
    const GMARK_Tree_Sink sink = {put_ident, w->t};
    put(w->t, w->open ? " " : " [");
    w->open = true;
    return gmark_css_serialize_identifier(name, length, &sink) == GMARK_CSS_OK && !w->t->oom;
  }
  put(w->t, w->open ? "]" : " []");
  w->open = false;
  w->at++;
  return !w->t->oom;
}

/* A grid container's tracks (CSS Grid 2, #resolved-track-list-standalone): every one in px, the implicit ones too, and
   the names the track list gives its lines (not those of areas, nor of implicit lines). A subgridded axis has
   the names its own list gives each of its lines (#resolved-track-list-subgrid). */
static GMARK_CSS_Status tracks_value(const GLAY_CSSOMEntry * e, const GMARK_CSS_Value * list, int axis, bool * applies,
    Text * t) {
  const GLAY_FragmentTracks * f = glay__fragment_tracks(e->fragment);
  TrackText w = {t, f->size + (axis ? f->count[0] : 0), 0, f->count[axis], glay__cssom_zoom(e->style) * GLAY_UNIT_PER_PX,
      false};
  GLAY_Error error;
  GLAY_Result r;
  *applies = true;
  if (f->subgrid[axis]) {
    uint32_t listed;
    put(t, "subgrid");
    memset(&error, 0, sizeof error);
    if ((r = glay__grid_line_names(t->allocator, list, w.count + 1, put_line_name, &w, &listed, &error)) != GLAY_OK) {
      return glay__cssom_status(r);
    }
    while (w.at <= w.count) {
      put_line_name(&w, NULL, 0);
    }
    return GMARK_CSS_OK;
  }
  while (w.at < f->before[axis]) {
    put_track(&w);
  }
  memset(&error, 0, sizeof error);
  if ((r = glay__grid_template_walk(t->allocator, list, f->listed[axis], put_listed, &w, &error)) != GLAY_OK) {
    return glay__cssom_status(r);
  }
  while (w.at < w.count) {
    put_track(&w);
  }
  put(t, w.open ? "]" : w.count ? "" : "none");
  return GMARK_CSS_OK;
}

GMARK_CSS_Status glay__cssom_used_value(void * user, const void * element, const GMARK_CSS_Selector_List * pseudo_list,
    GMARK_CSS_Property_Id property, bool * applies, GMARK_CSS_Value_Set ** out) {
  const GLAY_CSSOM * o = (const GLAY_CSSOM *)user;
  const GLAY_CSSOMSnapshot * s = o->snapshot;
  const GLAY_CSSOMEntry * e;
  GMARK_CSS_Computed_Style * made = NULL;
  const GMARK_CSS_Computed_Style * style;
  Value what = {CODE_WIDTH, 0};
  GMARK_CSS_Status st;
  Text t;
  size_t i;
  int pseudo;
  *applies = false;
  *out = NULL;
  if (!s) {
    return GMARK_CSS_E_UNSUPPORTED; /* no layout has been given */
  }
  for (i = 0; i < glay__cssom_value_count && s->ids.value[i] != property; i++) {
  }
  if (i == glay__cssom_value_count) {
    return GMARK_CSS_OK;
  }
  what = kValues[i];
  if ((st = glay__cssom_pseudo(o, pseudo_list, &pseudo)) != GMARK_CSS_OK || pseudo < 0) {
    return st; /* a pseudo-element with no box has the computed value */
  }
  t.n = 0;
  t.s = t.fixed;
  t.capacity = sizeof t.fixed;
  t.allocator = o->a;
  t.oom = false;
  e = glay__cssom_entry(s, element, pseudo);
  if (!e && what.code != CODE_LINE_HEIGHT && glay__cssom_absent_unbuilt(s, element, pseudo)) {
    return GMARK_CSS_E_UNSUPPORTED;
  }
  style = e ? e->style : NULL;
  if (!style && (what.code == CODE_LINE_HEIGHT || what.code == CODE_TRANSFORM)) {
    if ((st = glay__cssom_style(s, element, pseudo, &made)) != GMARK_CSS_OK || !made) {
      return st;
    }
    style = made;
  }
  if (what.code == CODE_LINE_HEIGHT) {
    st = line_height_value(s, style, applies, &t);
  }
  else if (what.code == CODE_TRANSFORM) {
    st = transform_value(s, e, style, applies, &t);
  }
  else if (e && style && what.code == CODE_GRID) {
    /* A grid container's tracks resolve to its used track sizes; on any other box the computed value is the resolved
       one. A grid that was not laid out has none to give. */
    if (e->frame) {
      st = GMARK_CSS_OK; /* whatever its `display`, it is no grid */
    }
    else if (glay__fragment_tracks(e->fragment)) {
      st = tracks_value(e, computed(style, property), what.side, applies, &t);
    }
    else {
      GLAY_DisplayRead display;
      GLAY_Error error;
      memset(&error, 0, sizeof error);
      GLAY_Result r = glay__read_display(&s->props, style, &display, &error);
      st = r != GLAY_OK ? glay__cssom_status(r) : display.grid ? GMARK_CSS_E_UNSUPPORTED : GMARK_CSS_OK;
    }
  }
  else if (e && style) {
    st = box_value(s, e, what, applies, &t);
  }
  gmark_css_computed_free(made);
  if (st == GMARK_CSS_OK && *applies) {
    st = t.oom ? GMARK_CSS_E_OOM : parsed(s, property, &t, out);
  }
  if (t.s != t.fixed) {
    t.allocator->free_fn(t.allocator->ctx, t.s);
  }
  if (st != GMARK_CSS_OK) {
    *applies = false;
  }
  return st;
}
