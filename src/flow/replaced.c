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
 * Replaced elements (design.md §12, step 3.4): the size of a box whose content the caller measured, and its layout.
 *
 * **Sized physically.** A replaced element's natural dimensions are a width and a height, and CSS 2 §10.3.2 and §10.6.2
 * are written in them, so the size is found in physical axes and given to the caller in its containing block's logical
 * ones. The element's own writing mode changes nothing but which of `frame-sizing`'s logical keywords is which.
 *
 * **One function** (glay__replaced_size()) answers the parent that places the box, the box laying itself out, and a
 * measure of either, from the same inputs, so that they cannot disagree.
 *
 * **Ratios are integers** (AL-6): a natural ratio and an `aspect-ratio` arrive as `double`s, at the caller's and markup's
 * edges, and are held from there as a pair of integers (glay__ratio_from()); a size through a ratio is one muldiv,
 * rounded toward zero as a specified length is.
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include <ghoti.io/layout/macros.h>

#include <ghoti.io/layout/deps.h>
#include <ghoti.io/layout/length.h>

#include "../core/box_internal.h"
#include "../core/fragment_internal.h"
#include "break_internal.h"
#include "flow_internal.h"
#include "inline_internal.h"

#include <math.h>
#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

static const GMARK_CSS_Computed_Style * style_of(const GLAY_Box * box) {
  return (const GMARK_CSS_Computed_Style *)glay_box_style(box);
}

/* ---- ratios ---- */

static int32_t gcd32(int32_t a, int32_t b) {
  while (b) {
    int32_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

/* The simplest ratio of two 31-bit integers that is `x` (at least 1) to a relative 2^-42, which is past what a `<number>` of the
   few digits an author writes says: the convergents of its continued fraction. False where none of them is that near. */
static bool simplest(double x, int64_t * num, int64_t * den) {
  int64_t p0 = 1, q0 = 0, p1, q1;
  double rest = x, whole = (double)(int64_t)x;
  p1 = (int64_t)whole;
  q1 = 1;
  for (int i = 0; i < 48; i++) {
    double err = (double)p1 - x * (double)q1, term;
    int64_t t, p, q;
    if ((err < 0 ? -err : err) <= x * (double)q1 / 4398046511104.0) {
      *num = p1;
      *den = q1;
      return true;
    }
    rest = 1.0 / (rest - whole);
    if (!(rest < 2147483648.0)) {
      return false;
    }
    whole = (double)(int64_t)rest;
    term = whole;
    t = (int64_t)term;
    p = t * p1 + p0;
    q = t * q1 + q0;
    if (p > INT32_MAX || q > INT32_MAX) {
      return false;
    }
    p0 = p1;
    q0 = q1;
    p1 = p;
    q1 = q;
  }
  return false;
}

bool glay__ratio_from(double w, double h, GLAY_Ratio * out) {
  double scale = 65536.0, big;
  int64_t a, b;
  int32_t g;
  if (!__builtin_isfinite(w) || !__builtin_isfinite(h) || !(w > 0.0) || !(h > 0.0)) {
    return false;
  }
  big = w > h ? w : h;
  {
    /* Exactly what was written, 1.6 as 8 / 5: a size through the ratio is then no unit short. */
    const double x = w > h ? w / h : h / w;
    int64_t n, d;
    if (x < 2147483648.0 && simplest(x, &n, &d)) {
      out->w = (int32_t)(w > h ? n : d);
      out->h = (int32_t)(w > h ? d : n);
      return true;
    }
  }
  /* Fewer fraction bits for a side too large for 1/65536: the larger side then keeps 31 bits. */
  while (scale > 1.0 && big * scale > 2147483647.0) {
    scale /= 2.0;
  }
  while (big * scale > 2147483647.0) {
    /* A side past 2^31 even in whole units: the two scaled down together, the smaller kept at least 1. */
    w /= 2.0;
    h /= 2.0;
    big /= 2.0;
  }
  a = (int32_t)(w * scale + 0.5); /* 32 bits: x87 is not used (check-no-x87) */
  b = (int32_t)(h * scale + 0.5);
  if (a < 1) {
    a = 1;
  }
  if (b < 1) {
    b = 1;
  }
  g = gcd32((int32_t)a, (int32_t)b);
  out->w = (int32_t)a / g;
  out->h = (int32_t)b / g;
  return true;
}

void glay__replaced_read(const GLAY_Replaced * given, GLAY_Replaced * out) {
  size_t n = given->size < sizeof *out ? given->size : sizeof *out;
  memset(out, 0, sizeof *out);
  memcpy(out, given, n);
  out->size = sizeof *out;
}

/* ---- the computed values replaced sizing reads ---- */

/* A computed value, as markup gives it: a keyword may come as a list of one (glay__is_keyword takes its one part) and a
   juxtaposition as nested lists (markup gives `image-resolution: 2dppx` as a list of one list of one: parts_of
   flattens them). */
static const GMARK_CSS_Value * value_of(const GMARK_CSS_Computed_Style * style, GMARK_CSS_Property_Id id) {
  return style ? gmark_css_computed_root(style, id) : NULL;
}

/* The physical axis a `frame-sizing` value names, its logical keywords by the element's own writing mode. */
static GLAY_FrameSizing frame_sizing_of(const GMARK_CSS_Value * v, const GMARK_CSS_Computed_Style * style) {
  if (!v) {
    return GLAY_FRAME_SIZING_NONE;
  }
  if (glay__is_keyword(v, "content-width")) {
    return GLAY_FRAME_SIZING_WIDTH;
  }
  if (glay__is_keyword(v, "content-height")) {
    return GLAY_FRAME_SIZING_HEIGHT;
  }
  const bool block = glay__is_keyword(v, "content-block-size");
  if (!block && !glay__is_keyword(v, "content-inline-size")) {
    return GLAY_FRAME_SIZING_NONE;
  }
  GMARK_CSS_Flow own = gmark_css_computed_flow(style);
  return (gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL) != block ? GLAY_FRAME_SIZING_WIDTH : GLAY_FRAME_SIZING_HEIGHT;
}

GLAY_FrameSizing glay_frame_sizing(const GMARK_CSS_Registry * registry, const GMARK_CSS_Computed_Style * style) {
  if (!registry || !style) {
    return GLAY_FRAME_SIZING_NONE;
  }
  return frame_sizing_of(value_of(style, gmark_css_registry_find_property(registry, "frame-sizing", 12)), style);
}

bool glay_result_content_size(const GLAY_LayoutResult * result, const GLAY_Environment * environment, GLAY_Unit * width, GLAY_Unit * height) {
  const GLAY_Fragment * f = result ? glay_layout_result_fragment(result) : NULL;
  const GLAY_FragmentScroll * s = f ? glay_fragment_scroll(f) : NULL;
  if (!s || !environment || !width || !height || glay_fragment_box(f) == NULL || glay_box_parent(glay_fragment_box(f))) {
    return false;
  }
  const double ratio = glay__device_pixel_ratio(environment);
  const bool horizontal = gmark_css_flow_axis(glay_fragment_flow(f), true) == GMARK_CSS_AXIS_HORIZONTAL;
  const GLAY_Unit x = horizontal ? s->content_extent.inline_size : s->content_extent.block_size;
  const GLAY_Unit y = horizontal ? s->content_extent.block_size : s->content_extent.inline_size;
  *width = glay_unit_from_css_px(glay_unit_to_css_px(x, ratio), 1.0, NULL);
  *height = glay_unit_from_css_px(glay_unit_to_css_px(y, ratio), 1.0, NULL);
  return true;
}

/* The parts of a juxtaposed value (`from-image 2dppx snap`), its nested lists flattened, at most `max`: their number. */
#define PARTS_MAX 8
static size_t parts_of(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out, size_t n, size_t max) {
  if (!v) {
    return n;
  }
  if (v->kind != GMARK_CSS_VAL_LIST) {
    if (n < max) {
      out[n++] = v;
    }
    return n;
  }
  for (size_t i = 0; i < v->child_count; i++) {
    n = parts_of(&v->children[i], out, n, max);
  }
  return n;
}

/* `aspect-ratio: auto || <ratio>` (CSS Sizing 4, 5.1): whether `auto` is in it, and its ratio when there is one that is not
   degenerate. markup gives a `<ratio>` as a ratio value, and a lone number as the number (a ratio over 1). */
static void read_aspect_ratio(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, bool * has_auto,
    bool * has_ratio, GLAY_Ratio * ratio) {
  const GMARK_CSS_Value * v = value_of(style, props->aspect_ratio);
  size_t n = 0;
  *has_auto = false;
  *has_ratio = false;
  if (!v) {
    *has_auto = true;
    return;
  }
  const GMARK_CSS_Value * parts[PARTS_MAX];
  n = parts_of(v, parts, 0, PARTS_MAX);
  for (size_t i = 0; i < n; i++) {
    const GMARK_CSS_Value * c = parts[i];
    if (glay__is_keyword(c, "auto")) {
      *has_auto = true;
    }
    else if (c->kind == GMARK_CSS_VAL_RATIO) {
      *has_ratio = glay__ratio_from(c->number, c->number2, ratio);
    }
    else if (c->kind == GMARK_CSS_VAL_NUMBER || c->kind == GMARK_CSS_VAL_INTEGER) {
      *has_ratio = glay__ratio_from(c->number, 1.0, ratio);
    }
  }
  if (!*has_ratio) {
    /* A degenerate ratio makes the property behave as `auto`. */
    *has_auto = true;
  }
}

bool glay__aspect_ratio(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * flow,
    GLAY_Ratio * ratio, bool * border_box) {
  bool has_auto, has_ratio;
  read_aspect_ratio(props, style, &has_auto, &has_ratio, ratio);
  /* A non-replaced box has no natural ratio: `auto` alone gives none, and `auto && <ratio>` the ratio, of the content box. */
  *border_box = has_ratio && !has_auto && glay__border_box(props, style);
  /* The property is a width over a height; the callers work along the flow's axes. */
  if (has_ratio && gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_VERTICAL) {
    const int32_t w = ratio->w;
    ratio->w = ratio->h;
    ratio->h = w;
  }
  return has_ratio;
}

bool glay__appearance_devolves(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  /* CSS UI 4, 7.1: `none` renders the element by the usual rules of CSS, which for a devolvable widget is its children; the
     HTML Standard's rendering section says the same of each widget. `auto` and the compatibility keywords keep the
     native appearance, which the caller draws. */
  return glay__is_keyword(value_of(style, props->appearance), "none");
}

bool glay__replaced_snaps(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Value * parts[PARTS_MAX];
  size_t n = parts_of(value_of(style, props->image_resolution), parts, 0, PARTS_MAX);
  for (size_t i = 0; i < n; i++) {
    if (glay__is_keyword(parts[i], "snap")) {
      return true;
    }
  }
  return false;
}

/* CSS Images 4, 6.1 `snap`: "the specified resolution rounded to the nearest value that would map one image pixel to an
   integer number of device pixels", `dpr` of them to a CSS px. One image pixel at `dppx` is dpr / dppx device pixels, so
   the values are dpr / k for a whole k of at least 1: of the two around dppx, the nearer, and of two as near the larger
   (the smaller image). */
static double snap_dppx(double dppx, double dpr) {
  double k, lo, hi;
  if (!(dppx > 0) || !(dpr > 0)) {
    return dppx;
  }
  k = dpr / dppx;
  if (k <= 1.0 || !(k < 1e9)) {
    return k <= 1.0 ? dpr : dppx;
  }
  {
    int32_t f = (int32_t)k; /* k > 1: truncation is the floor */
    hi = dpr / (double)f;       /* k rounded down: the larger resolution */
    lo = dpr / (double)(f + 1); /* k rounded up */
  }
  return hi - dppx <= dppx - lo ? hi : lo;
}

/* CSS Images 4, 6.1: a resolution as image pixels per CSS px (markup's canonical resolution unit is dppx). */
static bool resolution_dppx(const GMARK_CSS_Value * v, double * out) {
  if (!v || v->kind != GMARK_CSS_VAL_DIMENSION || !gmark_css_unit_to_canonical(v->unit, v->number, out)) {
    return false;
  }
  return __builtin_isfinite(*out) && *out > 0.0;
}

/* A length scaled by 1/dppx, as a computed length becomes a unit (truncated toward zero, saturated). */
static GLAY_Unit scale_by(GLAY_Unit v, double dppx, bool * clamped) {
  double raw = (double)glay_unit_to_raw(v) / dppx;
  if (raw >= 2147483647.0) {
    *clamped = true;
    return glay_unit_max();
  }
  if (raw <= -2147483648.0) {
    *clamped = true;
    return glay_unit_min();
  }
  return glay_unit_from_raw((int32_t)raw, clamped);
}

/* A size the content gives in unscaled CSS px, as the element's effective zoom makes it used (CSS Viewport 1: zoom "also
   multiplies the natural size of all replaced elements, background images, and nested frames"). */
static GLAY_Unit zoomed(GLAY_Unit v, double zoom, bool * clamped) {
  GLAY_Unit u;
  if (zoom == 1.0 || !glay_unit_from_px(glay_unit_to_px(v) * zoom, &u, clamped)) {
    return v;
  }
  return u;
}

/* What the box's content measures, as CSS makes it: physical, its natural width, height and ratio. */
typedef struct Natural {
  bool has_w, has_h, has_ratio;
  GLAY_Unit w, h;
  GLAY_Ratio ratio;
} Natural;

/* The arguments of an inset() before `round`, its nested lists flattened, at most four: their number, or 5
   for more. */
static size_t rect_args(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out, size_t n, bool * stop) {
  for (size_t i = 0; i < v->child_count && !*stop; i++) {
    const GMARK_CSS_Value * k = &v->children[i];
    if (k->kind == GMARK_CSS_VAL_LIST) {
      n = rect_args(k, out, n, stop);
    }
    else if (glay__is_keyword(k, "round")) {
      *stop = true;
    }
    else if (n < 4) {
      out[n++] = k;
    }
    else {
      n = 5;
    }
  }
  return n;
}

/* One argument of an inset(), against `basis`. */
static GLAY_Result rect_arg(const GMARK_CSS_Value * v, GLAY_Unit basis, double zoom, GLAY_Unit * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_LengthKind kind;
  GLAY_Result r;
  if ((r = glay_length_resolve(v, &basis, zoom, out, &kind, clamped, error)) != GLAY_OK) {
    return r;
  }
  return kind == GLAY_LENGTH_RESOLVED ? GLAY_OK : fail(error, GLAY_ERR_INTERNAL, "markup gave object-view-box an argument that is no length", "object-view-box");
}

/* CSS Images 5, 4 `object-view-box`: a <basic-shape-rect> "has no effect" without both a natural width and height;
   otherwise it is resolved "against a reference box formed by the element's natural sizes", and "the element is now
   treated as having natural sizes equal to the view box's width and height. If the element had a natural aspect ratio,
   it's now treated as instead having the same ratio as the view box." markup computes every <basic-shape-rect> to the
   equivalent inset() (CSS Shapes 1, 3.2: xywh() and rect() "compute to the equivalent inset() function"). The draft has
   "not yet defined what happens if the view box is zero-area": a view box of no or negative width or height has no
   effect, as both pinned browsers draw it. Painting places the contents in it (5). */
static GLAY_Result view_box(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, Natural * out, bool * clamped,
    GLAY_Error * error) {
  const GMARK_CSS_Value * v = value_of(style, props->object_view_box);
  const GMARK_CSS_Value * a[4];
  GLAY_Unit e[4], w, h, zero = glay_unit_zero();
  double zoom = glay__used_zoom(style);
  bool stop = false;
  size_t n;
  GLAY_Result r = GLAY_OK;
  while (v && v->kind == GMARK_CSS_VAL_LIST && v->child_count == 1) {
    v = &v->children[0];
  }
  if (!v || glay__is_keyword(v, "none") || !out->has_w || !out->has_h) {
    return GLAY_OK;
  }
  n = v->kind == GMARK_CSS_VAL_FUNCTION ? rect_args(v, a, 0, &stop) : 0;
  if (glay__is_function(v, "inset") && n >= 1 && n <= 4) {
    /* inset(top right bottom left), the later ones defaulting as the margin shorthand's do. */
    const GMARK_CSS_Value * t = a[0], * rt = n > 1 ? a[1] : a[0], * b = n > 2 ? a[2] : a[0], * l = n > 3 ? a[3] : rt;
    if ((r = rect_arg(t, out->h, zoom, &e[0], clamped, error)) != GLAY_OK || (r = rect_arg(rt, out->w, zoom, &e[1], clamped, error)) != GLAY_OK ||
        (r = rect_arg(b, out->h, zoom, &e[2], clamped, error)) != GLAY_OK || (r = rect_arg(l, out->w, zoom, &e[3], clamped, error)) != GLAY_OK) {
      return r;
    }
    w = glay_unit_sub(glay_unit_sub(out->w, e[3], clamped), e[1], clamped);
    h = glay_unit_sub(glay_unit_sub(out->h, e[0], clamped), e[2], clamped);
  }
  else {
    return fail(error, GLAY_ERR_INTERNAL, "markup gave object-view-box a value that is no inset()", "object-view-box");
  }
  if (glay_unit_to_raw(w) <= glay_unit_to_raw(zero) || glay_unit_to_raw(h) <= glay_unit_to_raw(zero)) {
    return GLAY_OK;
  }
  out->w = w;
  out->h = h;
  if (out->has_ratio) {
    out->has_ratio = glay__ratio_from((double)glay_unit_to_raw(out->w), (double)glay_unit_to_raw(out->h), &out->ratio);
  }
  return GLAY_OK;
}

static GLAY_Result natural_of(const GLAY_FlowProps * props, const GLAY_BoxReplaced * rep, const GMARK_CSS_Computed_Style * style,
    Natural * out, bool * clamped, GLAY_Error * error) {
  const GLAY_Replaced * c = &rep->content;
  bool swap = false;
  double dppx = 1.0, zoom = glay__used_zoom(style);
  memset(out, 0, sizeof *out);
  out->has_w = c->has_natural_width;
  out->w = zoomed(c->natural_width, zoom, clamped);
  out->has_h = c->has_natural_height;
  out->h = zoomed(c->natural_height, zoom, clamped);
  out->has_ratio = c->has_natural_ratio && glay__ratio_from(c->ratio_width, c->ratio_height, &out->ratio);
  {
    /* CSS Images 3, 5.1 `image-orientation`: `from-image` (the initial value) turns the image by its own orientation
       data; `none` does not. (Markup takes no other value: no browser has the angles that section still lists.) */
    const GMARK_CSS_Value * v = value_of(style, props->image_orientation);
    swap = c->orientation_swaps && (!v || glay__is_keyword(v, "from-image"));
  }
  if (swap) {
    GLAY_Unit t = out->w;
    bool th = out->has_w;
    out->w = out->h;
    out->has_w = out->has_h;
    out->h = t;
    out->has_h = th;
    if (out->has_ratio) {
      int32_t r = out->ratio.w;
      out->ratio.w = out->ratio.h;
      out->ratio.h = r;
    }
  }
  if (c->raster) {
    /* CSS Images 4, 6.1 `image-resolution: [from-image || <resolution>] && snap?`: `from-image` takes the image's own
       resolution when it has one, else the given one, else 1dppx (the initial value is 1dppx). */
    const GMARK_CSS_Value * parts[PARTS_MAX];
    size_t n = parts_of(value_of(style, props->image_resolution), parts, 0, PARTS_MAX);
    bool from_image = false;
    double given = 0;
    bool has_given = false;
    for (size_t i = 0; i < n; i++) {
      const GMARK_CSS_Value * k = parts[i];
      if (glay__is_keyword(k, "from-image")) {
        from_image = true;
      }
      else if (resolution_dppx(k, &given)) {
        has_given = true;
      }
    }
    if (from_image && c->has_resolution) {
      dppx = c->resolution;
    }
    else if (has_given) {
      dppx = given;
    }
    if (glay__replaced_snaps(props, style)) {
      /* The computed resolution, or "if the resolution is taken from the image, then the used natural resolution is
         the image's native resolution similarly adjusted"; the default 1dppx is a computed one too. */
      /* The element's device pixels, as a border width's are: its used zoom has the device pixel ratio in it. */
      dppx = snap_dppx(dppx, zoom);
    }
    if (dppx != 1.0) {
      out->w = scale_by(out->w, dppx, clamped);
      out->h = scale_by(out->h, dppx, clamped);
    }
  }
  if (c->has_frame_size && style && !rep->anonymous) {
    /* CSS Sizing 4, 4.4 `frame-sizing`: the internal layout intrinsic size in the axis it names, logical keywords by
       the element's own writing mode. */
    const GLAY_FrameSizing axis = frame_sizing_of(value_of(style, props->frame_sizing), style);
    if (axis == GLAY_FRAME_SIZING_WIDTH) {
      out->has_w = true;
      out->w = zoomed(c->frame_width, zoom, clamped);
    }
    else if (axis == GLAY_FRAME_SIZING_HEIGHT) {
      out->has_h = true;
      out->h = zoomed(c->frame_height, zoom, clamped);
    }
  }
  return rep->anonymous ? GLAY_OK : view_box(props, style, out, clamped, error);
}

/* ---- one axis ---- */

/* What one physical axis's sizing properties resolve to, as content-box sizes. */
typedef struct Ax {
  GLAY_SizeValue sv[3];
  const GLAY_Unit * basis;  /* percentages: NULL where indefinite */
  GLAY_Size avail;          /* stretch-fit room (the containing block's content box in the axis) */
  GLAY_Unit pb, margins;    /* padding and border; the two margins, `auto` as zero */
  bool border_box;
  bool zero_cyclic;         /* a cyclic percentage resolves against zero (a min-content contribution's inline axis) */
  /* resolved */
  bool has_pref;
  GLAY_Unit pref;
  GLAY_Unit min;            /* 0 for `auto` (a replaced element's automatic minimum size is 0) */
  bool has_max;
  GLAY_Unit max;
  bool contain;             /* the preferred size is `contain`, with a ratio: contain-fit sizing, found below */
  bool calc_auto;           /* the preferred size is a calc-size() whose basis is automatic here: found below */
} Ax;

typedef struct Sizer {
  Natural nat;
  bool contribution; /* an intrinsic contribution is asked, not a used size */
  bool has_ratio;
  GLAY_Ratio ratio;
  bool ratio_border; /* the ratio is of the border box (an `aspect-ratio` `<ratio>` alone under border-box sizing) */
  GLAY_Unit dw, dh;  /* the default object size */
  Ax ax[2];          /* width, height */
  int inline_axis;   /* the containing block's inline axis: 0 width, 1 height */
  bool object_sized; /* CSS Images 3's default sizing algorithm alone (GLAY_BoxReplaced) */
  bool * clamped;
} Sizer;

static GLAY_Unit floor0(GLAY_Unit v) {
  return glay_unit_max_of(v, glay_unit_zero());
}

/* The content size in axis `to` that the ratio gives for content size `v` in the other axis. */
static GLAY_Unit through(const Sizer * s, int to, GLAY_Unit v) {
  const Ax * from = &s->ax[1 - to];
  const Ax * dest = &s->ax[to];
  int32_t num = to == 0 ? s->ratio.w : s->ratio.h;
  int32_t den = to == 0 ? s->ratio.h : s->ratio.w;
  GLAY_Unit r;
  if (s->ratio_border) {
    v = glay_unit_add(v, from->pb, s->clamped);
  }
  r = glay_unit_mul_div(v, num, den, GLAY_ROUND_ZERO, s->clamped);
  if (s->ratio_border) {
    r = glay_unit_sub(r, dest->pb, s->clamped);
  }
  return floor0(r);
}

/* The box's size in axis `a` were both its preferred sizes `auto`, its min and max not applied, and no space to stretch
   into: its natural size, or the default object size the ratio is fitted into (CSS Images 3, 4.3, the default sizing
   algorithm). What an intrinsic size keyword reads. `other` is the definite preferred size of the other axis, or NULL. */
static GLAY_Unit intrinsic_in(const Sizer * s, int a, const GLAY_Unit * other) {
  const Natural * n = &s->nat;
  bool has_a = a == 0 ? n->has_w : n->has_h;
  GLAY_Unit nat_a = a == 0 ? n->w : n->h;
  bool has_o = a == 0 ? n->has_h : n->has_w;
  GLAY_Unit nat_o = a == 0 ? n->h : n->w;
  if (other && s->has_ratio) {
    return through(s, a, *other);
  }
  if (has_a) {
    return nat_a;
  }
  if (s->has_ratio && has_o) {
    return through(s, a, nat_o);
  }
  if (s->has_ratio) {
    /* Contain the ratio in the default object size. */
    GLAY_Unit w = through(s, 0, s->dh);
    if (glay_unit_cmp(w, s->dw) <= 0) {
      return a == 0 ? w : s->dh;
    }
    return a == 0 ? s->dw : through(s, 1, s->dw);
  }
  return a == 0 ? s->dw : s->dh;
}

/* The stretch-fit content size into the axis's room, or false where the room is not definite. */
static bool stretch_in(const Ax * x, GLAY_Unit outer, GLAY_Unit * out, bool * clamped) {
  *out = floor0(glay_unit_sub(glay_unit_sub(outer, x->margins, clamped), x->pb, clamped));
  return true;
}

/* One sizing value of axis `a` (`which`: 0 preferred, 1 min, 2 max), as a content size; false for its initial value. */
static GLAY_Result resolve_basis(Sizer * s, int a, int which, bool * has, GLAY_Unit * out, GLAY_Error * error) {
  Ax * x = &s->ax[a];
  const GLAY_SizeValue * sv = &x->sv[which];
  GLAY_LengthKind kind;
  GLAY_Unit v;
  GLAY_Result r;
  *has = false;
  *out = glay_unit_zero();
  switch (sv->kind) {
  case GLAY_SV_LENGTH: {
    GLAY_Unit zero = glay_unit_zero();
    const GLAY_Unit * basis = x->basis;
    if ((r = glay_length_resolve(sv->value, basis, sv->zoom, &v, &kind, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_LENGTH_NEEDS_BASIS) {
      /* No basis: a preferred size behaves as `auto` and a max as `none` (CSS 2 §10.5, §10.7); a min resolves against
         zero. A replaced box's min-content contribution resolves a cyclic preferred or max percentage against zero
         (CSS Sizing 3, 5.2.1), which is what lets an image of `width: 100%` shrink with its container. */
      if (which != 1 && !x->zero_cyclic) {
        return GLAY_OK;
      }
      if ((r = glay_length_resolve(sv->value, &zero, sv->zoom, &v, &kind, s->clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    if (kind != GLAY_LENGTH_RESOLVED) {
      return fail(error, GLAY_ERR_INTERNAL, "A replaced element's sizing value is not a length", NULL);
    }
    *out = x->border_box ? floor0(glay_unit_sub(v, x->pb, s->clamped)) : floor0(v);
    *has = true;
    return GLAY_OK;
  }
  case GLAY_SV_MIN_CONTENT:
  case GLAY_SV_MAX_CONTENT:
  case GLAY_SV_FIT_CONTENT:
  case GLAY_SV_FIT_CONTENT_FN:
    /* A replaced element's min-content and max-content sizes are the same, the size it has with `auto` sizes and nothing
       to stretch into (CSS Sizing 3, 5.1), so fit-content, which lies between them, is that size too. */
    *out = intrinsic_in(s, a, NULL);
    *has = true;
    return GLAY_OK;
  case GLAY_SV_STRETCH:
    if (x->avail.kind == GLAY_SIZE_DEFINITE) {
      *has = stretch_in(x, x->avail.value, out, s->clamped);
    }
    return GLAY_OK;
  case GLAY_SV_CONTAIN:
    if (s->has_ratio && which == 0) {
      /* Found once both axes are read (contain_fit()). */
      x->contain = true;
      return GLAY_OK;
    }
    if (x->avail.kind == GLAY_SIZE_DEFINITE) {
      *has = stretch_in(x, x->avail.value, out, s->clamped);
    }
    return GLAY_OK;
  case GLAY_SV_STRETCH_FN:
    if ((r = glay_length_resolve(sv->value, x->basis, sv->zoom, &v, &kind, s->clamped, error)) != GLAY_OK) {
      return r;
    }
    if (kind == GLAY_LENGTH_RESOLVED) {
      *has = stretch_in(x, v, out, s->clamped);
    }
    return GLAY_OK;
  default:
    /* auto, none, and a refused value (box generation reported it; it reads as the initial value). */
    return GLAY_OK;
  }
}

/* A content size `*out` of axis `x` put through `sv`'s calc-size() (CSS Sizing 4, 7.2), its `size` in the property's
   box-sizing terms. Nothing without a calc-size(). */
static GLAY_Result calc_axis(Sizer * s, const Ax * x, const GLAY_SizeValue * sv, GLAY_Unit * out, GLAY_Error * error) {
  GLAY_Unit v;
  GLAY_Result r;
  if (!sv->calc) {
    return GLAY_OK;
  }
  if ((r = glay__calc_size(sv, x->border_box ? glay_unit_add(*out, x->pb, s->clamped) : *out, x->basis, &v, s->clamped,
           error)) != GLAY_OK) {
    return r;
  }
  *out = floor0(x->border_box ? glay_unit_sub(v, x->pb, s->clamped) : v);
  return GLAY_OK;
}

/* One sizing property of axis `a` (`which`: 0 the preferred size, 1 the min, 2 the max), as a content size. */
static GLAY_Result resolve(Sizer * s, int a, int which, bool * has, GLAY_Unit * out, GLAY_Error * error) {
  Ax * x = &s->ax[a];
  const GLAY_SizeValue * sv = &x->sv[which];
  GLAY_Result r = resolve_basis(s, a, which, has, out, error);
  if (r != GLAY_OK || !sv->calc) {
    return r;
  }
  if (!*has) {
    if (which == 1) {
      /* A min whose basis is automatic: a replaced element's automatic minimum size, zero, through the calculation. */
      *has = true;
    }
    else {
      /* A preferred size whose basis behaves as `auto` is the automatic size, put through the calculation once it is
         found (sizer_init()); `contain` is contain-fit sizing's (the same); a max whose basis behaves as `none` is none. */
      x->calc_auto = which == 0 && !x->contain;
      return GLAY_OK;
    }
  }
  return calc_axis(s, x, sv, out, error);
}

/* CSS Sizing 4, 7.1 contain-fit sizing, for the axes whose preferred size is `contain`: the target rectangle is the
   containing block (an indefinite side infinite; both indefinite, the stretch-fit size, which is then the initial value
   and leaves the axis `auto`), clamped to the margin box at the max sizes, then reduced in one dimension to the ratio. */
static void contain_fit(Sizer * s) {
  GLAY_Unit t[2];
  bool inf[2];
  if (!s->ax[0].contain && !s->ax[1].contain) {
    return;
  }
  for (int a = 0; a < 2; a++) {
    Ax * x = &s->ax[a];
    inf[a] = x->avail.kind != GLAY_SIZE_DEFINITE;
    /* As a content box: the room less the margins and the padding and border. */
    t[a] = inf[a] ? glay_unit_max() : floor0(glay_unit_sub(glay_unit_sub(x->avail.value, x->margins, s->clamped), x->pb, s->clamped));
    if (x->has_max) {
      GLAY_Unit m = glay_unit_max_of(x->max, x->min);
      t[a] = inf[a] ? m : glay_unit_min_of(t[a], m);
      inf[a] = false;
    }
  }
  if (inf[0] && inf[1]) {
    s->ax[0].contain = s->ax[1].contain = false;
    return;
  }
  if (inf[0]) {
    t[0] = through(s, 0, t[1]);
  }
  else if (inf[1]) {
    t[1] = through(s, 1, t[0]);
  }
  else {
    GLAY_Unit h = through(s, 1, t[0]);
    if (glay_unit_cmp(h, t[1]) > 0) {
      t[0] = through(s, 0, t[1]);
    }
    else {
      t[1] = h;
    }
  }
  for (int a = 0; a < 2; a++) {
    if (s->ax[a].contain) {
      s->ax[a].has_pref = true;
      s->ax[a].pref = t[a];
      s->ax[a].contain = false;
    }
  }
}

/* min, then max floored by it: CSS 2 §10.4 and §10.7, the min winning a conflict. */
static GLAY_Unit clamp_axis(const Ax * x, GLAY_Unit v) {
  if (x->has_max) {
    v = glay_unit_min_of(v, x->max);
  }
  return glay_unit_max_of(v, x->min);
}

/* CSS 2 §10.4's constraint table, for a replaced element with a ratio whose width and height are both `auto`: `w` and `h`
   the tentative content sizes the ratio relates, each max first taken as max(min, max). */
static void constraint_table(Sizer * s, GLAY_Unit * pw, GLAY_Unit * ph) {
  const Ax * X = &s->ax[0];
  const Ax * Y = &s->ax[1];
  GLAY_Unit w = *pw, h = *ph, minw = X->min, minh = Y->min;
  GLAY_Unit maxw = X->has_max ? glay_unit_max_of(X->max, minw) : glay_unit_max();
  GLAY_Unit maxh = Y->has_max ? glay_unit_max_of(Y->max, minh) : glay_unit_max();
  bool wmax = glay_unit_cmp(w, maxw) > 0, wmin = glay_unit_cmp(w, minw) < 0;
  bool hmax = glay_unit_cmp(h, maxh) > 0, hmin = glay_unit_cmp(h, minh) < 0;
  /* The diagonal cases compare max-width/w with max-height/h: cross-multiplied in 64 bits (each side below 2^31). */
  int64_t W = glay_unit_to_raw(w), H = glay_unit_to_raw(h);
  if (wmax && hmax) {
    if ((int64_t)glay_unit_to_raw(maxw) * H <= (int64_t)glay_unit_to_raw(maxh) * W) {
      w = maxw;
      h = glay_unit_max_of(minh, through(s, 1, maxw));
    }
    else {
      w = glay_unit_max_of(minw, through(s, 0, maxh));
      h = maxh;
    }
  }
  else if (wmin && hmin) {
    if ((int64_t)glay_unit_to_raw(minw) * H <= (int64_t)glay_unit_to_raw(minh) * W) {
      w = glay_unit_min_of(maxw, through(s, 0, minh));
      h = minh;
    }
    else {
      w = minw;
      h = glay_unit_min_of(maxh, through(s, 1, minw));
    }
  }
  else if (wmin && hmax) {
    w = minw;
    h = maxh;
  }
  else if (wmax && hmin) {
    w = maxw;
    h = minh;
  }
  else if (wmax) {
    w = maxw;
    h = glay_unit_max_of(through(s, 1, maxw), minh);
  }
  else if (wmin) {
    w = minw;
    h = glay_unit_min_of(through(s, 1, minw), maxh);
  }
  else if (hmax) {
    w = glay_unit_max_of(through(s, 0, maxh), minw);
    h = maxh;
  }
  else if (hmin) {
    w = glay_unit_min_of(through(s, 0, minh), maxw);
    h = minh;
  }
  *pw = w;
  *ph = h;
}

/* Whether axis `a`'s preferred size is `auto`, or in the containing block's block axis behaves as it: a content keyword (CSS
   Sizing 3, 5.1: "in the block axis ... equivalent to auto") or a percentage of an indefinite size (CSS 2 §10.5). */
static bool automatic(const Sizer * s, int a) {
  const Ax * x = &s->ax[a];
  return x->sv[0].kind == GLAY_SV_AUTO ||
         (a != s->inline_axis && !x->has_pref && (x->sv[0].kind == GLAY_SV_LENGTH || glay__size_is_intrinsic(x->sv[0].kind)));
}

/* The two content sizes (§10.3.2, §10.6.2, §10.4, §10.7). */
static void solve_sizes(Sizer * s, GLAY_Unit * cw, GLAY_Unit * ch) {
  Ax * X = &s->ax[0];
  Ax * Y = &s->ax[1];
  const Natural * n = &s->nat;
  GLAY_Unit w, h;
  if (X->has_pref && Y->has_pref) {
    *cw = clamp_axis(X, X->pref);
    *ch = clamp_axis(Y, Y->pref);
    return;
  }
  if (X->has_pref || Y->has_pref) {
    /* One definite: the other from the used size through the ratio (§10.3.2's third rule, §10.6.2's second), else its
       natural size, else the default object size; then its own min and max. The transferred min and max (CSS Sizing 4,
       5.4) change nothing here: the used size already lies within them. */
    int d = X->has_pref ? 0 : 1, o = 1 - d;
    const Ax * D = &s->ax[d];
    GLAY_Unit used = clamp_axis(D, D->pref), other;
    bool has_o = o == 0 ? n->has_w : n->has_h;
    if (s->has_ratio) {
      other = through(s, o, used);
    }
    else if (has_o) {
      other = o == 0 ? n->w : n->h;
    }
    else {
      other = o == 0 ? s->dw : s->dh;
    }
    other = clamp_axis(&s->ax[o], other);
    *cw = d == 0 ? used : other;
    *ch = d == 0 ? other : used;
    return;
  }
  /* Both `auto`: the natural size, what the ratio makes of one natural side, or for a ratio alone the containing block's
     inline size by the constraint equation of a block-level box (CSS 2 §10.3.2, its suggestion for the case it leaves
     undefined: "if the containing block's width does not itself depend on the replaced element's width"), the other side
     through the ratio. Where that size does depend on it (an intrinsic contribution) a ratio alone, with both sizes automatic, contributes nothing,
     then held to its min and max, as both pinned browsers have it (the corpus's replaced-ratio-only-shrink-to-fit); in
     any other place with no definite size the ratio is contained in the default object size (CSS Images 3, 4.3). */
  if (n->has_w && n->has_h) {
    w = n->w;
    h = n->h;
  }
  else if (n->has_w && s->has_ratio) {
    w = n->w;
    h = through(s, 1, w);
  }
  else if (n->has_h && s->has_ratio) {
    h = n->h;
    w = through(s, 0, h);
  }
  else if (s->has_ratio && !s->object_sized && s->ax[s->inline_axis].avail.kind == GLAY_SIZE_DEFINITE) {
    int i = s->inline_axis;
    GLAY_Unit v;
    stretch_in(&s->ax[i], s->ax[i].avail.value, &v, s->clamped);
    if (i == 0) {
      w = v;
      h = through(s, 1, w);
    }
    else {
      h = v;
      w = through(s, 0, h);
    }
  }
  else if (s->has_ratio && !s->object_sized && s->contribution && !n->has_w && !n->has_h && automatic(s, 0) &&
           automatic(s, 1)) {
    w = h = glay_unit_zero();
  }
  else if (s->has_ratio && !s->object_sized && s->contribution && !n->has_w && !n->has_h && automatic(s, 1 - s->inline_axis) &&
           s->ax[s->inline_axis].sv[0].kind == GLAY_SV_LENGTH) {
    /* Through a cyclic percentage in the inline axis a ratio alone contributes the default object size of that axis, and not
       the ratio contained in it (Chromium; Firefox nothing; css-sizing/svg-intrinsic-size-006 of web-platform-tests). */
    if (s->inline_axis == 0) {
      w = s->dw;
      h = through(s, 1, w);
    }
    else {
      h = s->dh;
      w = through(s, 0, h);
    }
  }
  else {
    w = intrinsic_in(s, 0, NULL);
    h = intrinsic_in(s, 1, NULL);
  }
  if (s->has_ratio) {
    constraint_table(s, &w, &h);
  }
  else {
    w = clamp_axis(X, w);
    h = clamp_axis(Y, h);
  }
  *cw = w;
  *ch = h;
}

static GLAY_Result read_axis(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Computed_Style * style, bool anonymous, int a,
    GLAY_SizeValue sv[3], GLAY_Error * error) {
  const GMARK_CSS_Property_Id ids[2][3] = {
      {props->width, props->min_width, props->max_width},
      {props->height, props->min_height, props->max_height},
  };
  GLAY_Result r;
  for (int i = 0; i < 3; i++) {
    if (anonymous) {
      memset(&sv[i], 0, sizeof sv[i]);
      sv[i].kind = i == 2 ? GLAY_SV_NONE : GLAY_SV_AUTO;
      continue;
    }
    if ((r = glay__box_read_size(box, style, ids[a][i], &sv[i], error)) != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

/* The sizer of a replaced box in `space`; its padding and border (`pb`) and margins per physical axis. */
static GLAY_Result sizer_init(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ReplacedSpace * space, Sizer * s,
    bool * clamped, GLAY_Error * error) {
  const GLAY_BoxReplaced * rep = glay__box_replaced(box);
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GMARK_CSS_Flow phys;
  GLAY_Edges padding, border;
  GLAY_Margin ms, me, bs, be;
  GLAY_Unit zero = glay_unit_zero(), pbasis;
  bool has_auto, has_value, parallel = true;
  GLAY_Ratio value;
  GLAY_Result r;
  if (!rep || !style) {
    return fail(error, GLAY_ERR_INTERNAL, "A replaced box has no content or no style", NULL);
  }
  memset(s, 0, sizeof *s);
  s->clamped = clamped;
  s->contribution = space->contribution != 0;
  /* The default object size is a natural size too: "the image and iframe will be twice as large as their default
     sizing" under `zoom: 2` (CSS Viewport 1's example). */
  s->dw = zoomed(rep->default_width, glay__used_zoom(style), clamped);
  s->dh = zoomed(rep->default_height, glay__used_zoom(style), clamped);
  s->object_sized = rep->object_sized;
  if ((r = natural_of(props, rep, style, &s->nat, clamped, error)) != GLAY_OK) {
    return r;
  }
  if (!rep->anonymous) {
    /* CSS Containment 2, 3.2: under size containment a replaced element is sized as having a natural width and height
       of zero and no natural ratio, which `contain-intrinsic-width` and `-height` replace (CSS Sizing 4, 5.2). One that
       skips its contents (`content-visibility`, whose `auto` gives size containment only then) has it, and reads its
       last remembered size there. */
    GLAY_Containment k;
    glay__containment_read(props, style, &k);
    if (k.size || glay__box_skip(box)->skipping) {
      if ((r = glay__contain_used(props, box, style, true, &s->nat.w, clamped, error)) != GLAY_OK ||
          (r = glay__contain_used(props, box, style, false, &s->nat.h, clamped, error)) != GLAY_OK) {
        return r;
      }
      s->nat.has_w = s->nat.has_h = true;
      s->nat.has_ratio = false;
    }
    else if (k.inline_size) {
      /* 3.2.1: inline-size containment "applies size containment to the inline-axis sizing of its principal box": its
         inline-axis intrinsic sizes are "determined as if the element had no content", while "content continues to
         impact the box's block-axis intrinsic sizes as usual". So its natural size in its own inline axis is that of
         size containment, its `contain-intrinsic-*` size, and in its block axis its content's. Whether its natural ratio
         stays the draft does not say; both pinned browsers drop it, so that a given inline size does not give the
         block size (the corpus's contain-inline-size-replaced), and so does this. */
      GMARK_CSS_Flow own = gmark_css_computed_flow(style);
      bool horizontal = gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL;
      if ((r = glay__contain_used(props, box, style, horizontal, horizontal ? &s->nat.w : &s->nat.h, clamped, error)) != GLAY_OK) {
        return r;
      }
      if (horizontal) {
        s->nat.has_w = true;
      }
      else {
        s->nat.has_h = true;
      }
      s->nat.has_ratio = false;
    }
  }
  /* CSS Sizing 4, 5.1: the preferred aspect ratio. */
  if (rep->anonymous) {
    has_auto = true;
    has_value = false;
  }
  else {
    read_aspect_ratio(props, style, &has_auto, &has_value, &value);
  }
  if (has_value && !has_auto) {
    s->has_ratio = true;
    s->ratio = value;
    s->ratio_border = glay__border_box(props, style);
  }
  else if (s->nat.has_ratio) {
    s->has_ratio = true;
    s->ratio = s->nat.ratio;
  }
  else if (has_value) {
    s->has_ratio = true;
    s->ratio = value;
  }
  /* Padding and margins: percentages of the containing block's inline size, cyclic (zero) where it is not definite. Read
     in physical sides: a flow whose inline axis is horizontal names left and right as its inline sides. */
  pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : zero;
  memset(&phys, 0, sizeof phys); /* horizontal-tb, ltr: left and right its inline sides, top and bottom its block ones */
  if (rep->anonymous) {
    memset(&padding, 0, sizeof padding);
    memset(&border, 0, sizeof border);
    memset(&ms, 0, sizeof ms);
    me = bs = be = ms;
  }
  else if ((r = glay__read_padding_border(props, style, &phys, pbasis, &padding, &border, clamped, error)) != GLAY_OK ||
           (r = glay__box_read_margins(props, box, style, &phys, pbasis, &ms, &me, &bs, &be, clamped, error)) != GLAY_OK) {
    return r;
  }
  s->ax[0].pb = glay_unit_add(glay_unit_add(padding.inline_start, padding.inline_end, clamped),
      glay_unit_add(border.inline_start, border.inline_end, clamped), clamped);
  s->ax[1].pb = glay_unit_add(glay_unit_add(padding.block_start, padding.block_end, clamped),
      glay_unit_add(border.block_start, border.block_end, clamped), clamped);
  s->ax[0].margins = glay_unit_add(ms.value, me.value, clamped);
  s->ax[1].margins = glay_unit_add(bs.value, be.value, clamped);
  s->inline_axis = gmark_css_flow_axis(&space->cb_flow, true) == GMARK_CSS_AXIS_HORIZONTAL ? 0 : 1;
  if (has_value && !has_auto && s->nat.has_w && s->nat.has_h) {
    /* CSS Sizing 4, 5.1: a `<ratio>` without `auto` replaces the natural ratio, and the automatic sizes are found as for
       a replaced element with that ratio "and an unspecified natural size in that dimension": the ratio-dependent one,
       which with both sizes automatic is the block axis (5.2), so its natural size is not used. */
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    if (gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL) {
      s->nat.has_h = false;
    }
    else {
      s->nat.has_w = false;
    }
  }
  if (!rep->anonymous) {
    /* The compression is of the replaced element's own inline size: in an orthogonal one the containing block's inline axis is
       its block axis, whose percentage of an indefinite size is `auto` or `none` (CSS Writing Modes 4, 7.3: sizes are found
       "using the writing mode of the box establishing the orthogonal flow"; both pinned browsers). */
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    parallel = (gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL) == (s->inline_axis == 0);
  }
  for (int a = 0; a < 2; a++) {
    Ax * x = &s->ax[a];
    bool inl = a == s->inline_axis;
    const GLAY_Size * pct = inl ? &space->percent_inline : &space->percent_block;
    x->basis = pct->kind == GLAY_SIZE_DEFINITE ? &pct->value : NULL;
    x->avail = glay__stretch_room(inl ? &space->available_inline : &space->available_block, &phys, a == 0,
        a == 0 ? ms.value : bs.value, a == 0 ? me.value : be.value, space->stretch_joined, clamped);
    x->border_box = !rep->anonymous && glay__border_box(props, style);
    x->zero_cyclic = inl && space->contribution == 1 && parallel;
    if ((r = read_axis(props, box, style, rep->anonymous, a, x->sv, error)) != GLAY_OK) {
      return r;
    }
    if ((inl ? space->stretch_inline : space->stretch_block) && x->sv[0].kind == GLAY_SV_AUTO) {
      /* "sets the box's used size to the length necessary to make its outer size as close to filling the alignment
         container as possible while still respecting the constraints imposed by min-width/max-width" (CSS Box Alignment
         3, 6.1, `stretch`): stretch-fit sizing, which CSS Sizing 4 gives `stretch` the same way. */
      x->sv[0].kind = GLAY_SV_STRETCH;
    }
  }
  /* The min and max first, then the preferred sizes (an intrinsic keyword reads the other axis's preferred size). */
  for (int a = 0; a < 2; a++) {
    Ax * x = &s->ax[a];
    bool has;
    if ((r = resolve(s, a, 1, &has, &x->min, error)) != GLAY_OK || (r = resolve(s, a, 2, &x->has_max, &x->max, error)) != GLAY_OK) {
      return r;
    }
    if (!has) {
      x->min = glay_unit_zero();
    }
  }
  for (int a = 0; a < 2; a++) {
    if ((r = resolve(s, a, 0, &s->ax[a].has_pref, &s->ax[a].pref, error)) != GLAY_OK) {
      return r;
    }
  }
  if (s->has_ratio) {
    /* With a ratio a content keyword is the automatic size, which the ratio relates to the other axis's: the min and max
       sizes of both hold it as they do `auto` (§10.4's table). In the inline axis Firefox does so for `max-content` alone;
       Chromium for all of them. */
    for (int a = 0; a < 2; a++) {
      Ax * x = &s->ax[a];
      x->has_pref = x->has_pref && (x->sv[0].calc || !glay__size_is_intrinsic(x->sv[0].kind));
    }
  }
  for (int a = 0; a < 2; a++) {
    /* As a min or max size a content keyword is the natural size held to the other axis's own limits through the ratio (CSS
       Sizing 4, 5.4, whose transferred sizes a content size carries; Chromium). */
    Ax * x = &s->ax[a];
    const Ax * o = &s->ax[1 - a];
    if (!s->has_ratio || s->object_sized || !s->nat.has_w || !s->nat.has_h || o->has_pref || glay__size_is_intrinsic(o->sv[1].kind) ||
        glay__size_is_intrinsic(o->sv[2].kind)) {
      continue;
    }
    for (int which = 1; which < 3; which++) {
      if (glay__size_is_intrinsic(x->sv[which].kind) && !x->sv[which].calc) {
        Sizer t = *s;
        GLAY_Unit c[2];
        t.ax[a].min = glay_unit_zero();
        t.ax[a].has_max = t.ax[a].has_pref = false;
        solve_sizes(&t, &c[0], &c[1]);
        *(which == 1 ? &x->min : &x->max) = c[a];
      }
    }
  }
  for (int a = 0; a < 2; a++) {
    /* So does an intrinsic keyword as a min or max: the size the axis has with `auto` is through the ratio there. */
    Ax * x = &s->ax[a];
    if (!s->has_ratio || !s->ax[1 - a].has_pref || glay__size_is_intrinsic(s->ax[1 - a].sv[0].kind)) {
      continue;
    }
    for (int which = 1; which < 3; which++) {
      if (glay__size_is_intrinsic(x->sv[which].kind)) {
        GLAY_Unit v = intrinsic_in(s, a, &s->ax[1 - a].pref);
        if ((r = calc_axis(s, x, &x->sv[which], &v, error)) != GLAY_OK) {
          return r;
        }
        *(which == 1 ? &x->min : &x->max) = v;
      }
    }
  }
  if (space->letter_block.kind == GLAY_SIZE_DEFINITE) {
    /* An atomic initial letter (CSS Inline 3, Sizing the Initial Letter Box): "if the box has an automatic block size
       (height: auto), then its block size is determined as for an inline initial letter with border-box alignment, and
       is definite", a preferred size like any other, which its min and max hold and its ratio reads. A percentage of an
       indefinite basis is automatic (CSS 2 §10.5). */
    Ax * x = &s->ax[1 - s->inline_axis];
    if (!x->has_pref && (x->sv[0].kind == GLAY_SV_AUTO || x->sv[0].kind == GLAY_SV_LENGTH)) {
      x->has_pref = true;
      x->pref = floor0(glay_unit_sub(space->letter_block.value, x->pb, clamped));
    }
  }
  if (space->free_main) {
    Ax * x = &s->ax[space->free_main_inline ? s->inline_axis : 1 - s->inline_axis];
    x->has_pref = false; /* the container reads the main size property itself (the flex basis); the item's content sizes are its own */
    x->min = glay_unit_zero();
    x->has_max = false;
  }
  if (space->ignore_block) {
    /* Its container asks for its content's block size: the block axis's own sizes are as if initial (CSS Flexbox 1, 9.2). */
    Ax * x = &s->ax[1 - s->inline_axis];
    x->has_pref = false;
    x->min = glay_unit_zero();
    x->has_max = false;
  }
  for (int i = 0; i < 2; i++) {
    /* The sizes a flex container imposes are the axes' preferred sizes, held to nothing further. */
    const GLAY_Size * f = i == 0 ? &space->forced_inline : &space->forced_block;
    Ax * x = &s->ax[i == 0 ? s->inline_axis : 1 - s->inline_axis];
    if (f->kind == GLAY_SIZE_DEFINITE) {
      x->has_pref = true;
      x->pref = floor0(glay_unit_sub(f->value, x->pb, clamped));
      x->min = glay_unit_zero();
      x->has_max = false;
    }
  }
  for (int a = 0; a < 2; a++) {
    /* An intrinsic keyword whose axis is ratio-dependent: through the other axis's definite preferred size. */
    Ax * x = &s->ax[a];
    if (glay__size_is_intrinsic(x->sv[0].kind) && s->ax[1 - a].has_pref && !glay__size_is_intrinsic(s->ax[1 - a].sv[0].kind)) {
      GLAY_Unit o = clamp_axis(&s->ax[1 - a], s->ax[1 - a].pref);
      x->pref = intrinsic_in(s, a, &o);
      if ((r = calc_axis(s, x, &x->sv[0], &x->pref, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  {
    bool contained[2] = {s->ax[0].contain, s->ax[1].contain};
    contain_fit(s);
    for (int a = 0; a < 2; a++) {
      if (contained[a] && s->ax[a].has_pref && (r = calc_axis(s, &s->ax[a], &s->ax[a].sv[0], &s->ax[a].pref, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  if (s->ax[0].calc_auto || s->ax[1].calc_auto) {
    /* calc-size() on an automatic preferred size (CSS Sizing 4, 7.2): the size the axis has with `auto`, before its own
       min and max, put through the calculation, is then its preferred size. */
    Sizer t = *s;
    GLAY_Unit c[2];
    for (int a = 0; a < 2; a++) {
      if (t.ax[a].calc_auto) {
        t.ax[a].min = glay_unit_zero();
        t.ax[a].has_max = false;
      }
    }
    solve_sizes(&t, &c[0], &c[1]);
    for (int a = 0; a < 2; a++) {
      Ax * x = &s->ax[a];
      if (x->calc_auto) {
        x->pref = c[a];
        x->has_pref = true;
        if ((r = calc_axis(s, x, &x->sv[0], &x->pref, error)) != GLAY_OK) {
          return r;
        }
      }
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__replaced_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ReplacedSpace * space,
    GLAY_LogicalSize * border, bool * clamped, GLAY_Error * error) {
  Sizer s;
  GLAY_Unit cw, ch, bw, bh;
  GLAY_Result r = sizer_init(props, box, space, &s, clamped, error);
  if (r != GLAY_OK) {
    return r;
  }
  solve_sizes(&s, &cw, &ch);
  bw = glay_unit_add(cw, s.ax[0].pb, clamped);
  bh = glay_unit_add(ch, s.ax[1].pb, clamped);
  border->inline_size = s.inline_axis == 0 ? bw : bh;
  border->block_size = s.inline_axis == 0 ? bh : bw;
  return GLAY_OK;
}

GLAY_Result glay__replaced_through_ratio(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * cb_flow,
    const GLAY_Size * percent_inline, const GLAY_Size * percent_block, bool main_inline, bool from_main, GLAY_Unit given,
    bool * has_ratio, GLAY_Unit * other, bool * clamped, GLAY_Error * error) {
  GLAY_ReplacedSpace sp;
  Sizer s;
  GLAY_Unit cw, ch;
  GLAY_Result r;
  memset(&sp, 0, sizeof sp);
  sp.cb_flow = *cb_flow;
  sp.percent_inline = *percent_inline;
  sp.percent_block = *percent_block;
  /* The axis `given` is for: the block axis where the main axis is the inline one and `given` is the cross size, or the other way. */
  if (main_inline != from_main) {
    sp.forced_block.kind = GLAY_SIZE_DEFINITE;
    sp.forced_block.value = given;
  }
  else {
    sp.forced_inline.kind = GLAY_SIZE_DEFINITE;
    sp.forced_inline.value = given;
  }
  if (!from_main) {
    /* A main size through the ratio is the cross size's to give (CSS Flexbox 1, 4.5's transferred size suggestion and the
       content size suggestion, the min-content size): the item's own main size, min and max are not read. */
    sp.free_main = true;
    sp.free_main_inline = main_inline;
  }
  if ((r = sizer_init(props, box, &sp, &s, clamped, error)) != GLAY_OK) {
    return r;
  }
  *has_ratio = s.has_ratio;
  solve_sizes(&s, &cw, &ch);
  /* The size in the axis not given: the containing block's inline axis for a row's main (and a column's cross). */
  *other = (main_inline != from_main) == (s.inline_axis == 0) ? glay_unit_add(cw, s.ax[0].pb, clamped) : glay_unit_add(ch, s.ax[1].pb, clamped);
  return GLAY_OK;
}

/* The min-content and max-content contributions, with or without the inline margins. */
static GLAY_Result contributions_with(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * cb_flow,
    const GLAY_Size * percent_block, const GLAY_Size * letter_block, bool margins, const GLAY_ReplacedSpace * flags,
    GLAY_Intrinsic * out, bool * clamped, GLAY_Error * error) {
  GLAY_ReplacedSpace sp;
  for (int c = 1; c <= 2; c++) {
    Sizer s;
    GLAY_Unit cw, ch, v;
    GLAY_Result r;
    memset(&sp, 0, sizeof sp);
    sp.cb_flow = *cb_flow;
    sp.percent_block = *percent_block;
    sp.available_inline.kind = c == 1 ? GLAY_SIZE_MIN_CONTENT : GLAY_SIZE_MAX_CONTENT;
    sp.available_block = *percent_block;
    sp.contribution = c;
    sp.ignore_block = flags->ignore_block;
    sp.free_main = flags->free_main;
    sp.free_main_inline = flags->free_main_inline;
    sp.stretch_joined = flags->stretch_joined;
    if (letter_block) {
      sp.letter_block = *letter_block;
    }
    if ((r = sizer_init(props, box, &sp, &s, clamped, error)) != GLAY_OK) {
      return r;
    }
    solve_sizes(&s, &cw, &ch);
    v = s.inline_axis == 0 ? glay_unit_add(cw, s.ax[0].pb, clamped) : glay_unit_add(ch, s.ax[1].pb, clamped);
    if (margins) {
      v = glay_unit_add(v, s.ax[s.inline_axis].margins, clamped);
    }
    if (c == 1) {
      out->min_content = v;
    }
    else {
      out->max_content = v;
    }
  }
  return GLAY_OK;
}

GLAY_Result glay__replaced_contribution(const GLAY_FlowProps * props, const GLAY_Box * box, const GMARK_CSS_Flow * cb_flow,
    const GLAY_Size * percent_block, uint8_t joined, const GLAY_Size * letter_block, GLAY_Intrinsic * out, bool * clamped,
    GLAY_Error * error) {
  GLAY_ReplacedSpace flags;
  memset(&flags, 0, sizeof flags);
  flags.stretch_joined = joined;
  return contributions_with(props, box, cb_flow, percent_block, letter_block, true, &flags, out, clamped, error);
}

/* ---- the mode ---- */

/* The box's baselines in its own flow (fragment.h: from the block-start of its border box): the caller's baseline below the
   content box's start; or, for `align=middle` on an image, the middle of its margin box (the HTML Standard's rendering,
   "aligns the vertical middle of the element with the parent element's baseline"); otherwise none, and a line synthesizes
   one from its margin box (CSS 2 §10.8.1). */
static GLAY_Result baselines_of(const GLAY_FlowProps * props, const GLAY_Box * box, bool atomic, const GMARK_CSS_Flow * own,
    GLAY_Unit pbasis, GLAY_Unit block_size, GLAY_Baselines * out, bool * clamped, GLAY_Error * error) {
  const GLAY_BoxReplaced * rep = glay__box_replaced(box);
  GLAY_Edges padding, border;
  GLAY_Margin is, ie, bs, be;
  GLAY_Result r;
  memset(out, 0, sizeof *out);
  if (rep->anonymous) {
    return GLAY_OK;
  }
  if (atomic && glay__box_html(box)->middle_on_baseline) {
    GLAY_Unit margin_box;
    if ((r = glay__box_read_margins(props, box, style_of(box), own, pbasis, &is, &ie, &bs, &be, clamped, error)) != GLAY_OK) {
      return r;
    }
    margin_box = glay_unit_add(glay_unit_add(block_size, bs.value, clamped), be.value, clamped);
    out->has_first = out->has_last = true;
    out->first = out->last =
        glay_unit_sub(glay_unit_mul_div(margin_box, 1, 2, GLAY_ROUND_ZERO, clamped), bs.value, clamped);
    return GLAY_OK;
  }
  if (rep->content.has_baseline) {
    if ((r = glay__read_padding_border(props, style_of(box), own, pbasis, &padding, &border, clamped, error)) != GLAY_OK) {
      return r;
    }
    out->has_first = out->has_last = true;
    out->first = out->last = glay_unit_add(glay_unit_add(border.block_start, padding.block_start, clamped),
        zoomed(rep->content.baseline, glay__used_zoom(style_of(box)), clamped), clamped);
  }
  return GLAY_OK;
}

/* What a flex item's sizing reads of its container (GLAY_ReplacedSpace::free_main, ::ignore_block); false for any other box. */
static bool flex_space(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ConstraintSpace * space, GLAY_ReplacedSpace * sp) {
  const GLAY_Box * parent = glay_box_parent(box);
  const GMARK_CSS_Computed_Style * ps;
  bool column, reverse;
  if (glay__box_out_of_flow(box) != GLAY_IN_FLOW || glay__box_legend(box) || !parent || !glay__box_flex_container(parent)) {
    return false;
  }
  ps = style_of(parent);
  glay__flex_direction(props, ps, &column, &reverse);
  sp->free_main = true;
  sp->free_main_inline = !column;
  sp->ignore_block = space->flex_block == GLAY_FLEX_BLOCK_CONTENT;
  return true;
}

static GLAY_ReplacedSpace space_from(const GLAY_ConstraintSpace * space) {
  GLAY_ReplacedSpace sp;
  memset(&sp, 0, sizeof sp);
  sp.cb_flow = space->flow;
  sp.percent_inline = space->percent_inline;
  sp.percent_block = space->percent_block;
  sp.available_inline = space->available_inline;
  sp.available_block = space->available_block;
  sp.stretch_joined = space->stretch_joined;
  return sp;
}

static void report(const GLAY_ConstraintSpace * space, GLAY_Dependencies * deps, bool fixed) {
  /* What the size read: both percentage bases, both rooms (stretch, contain-fit and a ratio alone fill them), the flow
     (its axes), and for a layout the sizes its parent gave it. */
  glay_deps_init(deps);
  if (fixed) {
    glay_deps_exact(deps, GLAY_FIELD_FIXED_INLINE, space->fixed_inline.value);
    glay_deps_exact(deps, GLAY_FIELD_FIXED_BLOCK, space->fixed_block.value);
  }
  glay_deps_exact(deps, GLAY_FIELD_PERCENT_INLINE, space->percent_inline.value);
  glay_deps_exact(deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
  glay_deps_exact(deps, GLAY_FIELD_AVAILABLE_INLINE, space->available_inline.value);
  glay_deps_exact(deps, GLAY_FIELD_AVAILABLE_BLOCK, space->available_block.value);
  glay_deps_exact(deps, GLAY_FIELD_STRETCH_JOINED, glay_unit_zero());
  glay_deps_exact(deps, GLAY_FIELD_FLOW, glay_unit_zero());
}

/* What block step sizing adds to the padding, or takes from it, physical. */
static void add_padding(const GMARK_CSS_Flow * flow, const GLAY_Unit stepped[4], GLAY_Edges * padding, bool * clamped) {
  padding->inline_start = glay_unit_add(padding->inline_start, stepped[gmark_css_flow_inline_side(flow, false)], clamped);
  padding->inline_end = glay_unit_add(padding->inline_end, stepped[gmark_css_flow_inline_side(flow, true)], clamped);
  padding->block_start = glay_unit_add(padding->block_start, stepped[gmark_css_flow_block_side(flow, false)], clamped);
  padding->block_end = glay_unit_add(padding->block_end, stepped[gmark_css_flow_block_side(flow, true)], clamped);
}

/* Round the outer block size of block-level replaced box `box`, `used` its size in its containing block's axes, by its padding,
   `stepped` physical, or its content box, which the object then fills as `object-fit` has it: its aspect ratio sizes neither
   axis again. (Margins are its parent's to add.) */
static GLAY_Result step_size(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ConstraintSpace * space, GLAY_Unit pbasis,
    GLAY_LogicalSize * used, GLAY_Unit stepped[4], bool * clamped, GLAY_Error * error) {
  GLAY_Rhythm rhythm;
  GLAY_Margin is, ie, bs, be;
  GLAY_Edges padding, border;
  int64_t extra;
  GLAY_Result r = glay__rhythm_inside(props, box, &rhythm, clamped, error);
  memset(stepped, 0, 4 * sizeof stepped[0]);
  if (r != GLAY_OK || !rhythm.step) {
    return r;
  }
  if ((r = glay__box_read_margins(props, box, style_of(box), &space->flow, pbasis, &is, &ie, &bs, &be, clamped, error)) != GLAY_OK ||
      (r = glay__read_padding_border(props, style_of(box), &space->flow, pbasis, &padding, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  extra = glay__rhythm_round(glay_unit_to_raw(glay_unit_add(glay_unit_add(used->block_size, bs.value, clamped), be.value, clamped)),
      rhythm.step, rhythm.round);
  used->block_size = glay_unit_max_of(glay_unit_add(used->block_size, glay_unit_from_raw(extra, clamped), clamped), glay_unit_zero());
  if (rhythm.insert == GLAY_STEP_PADDING) {
    const GLAY_Unit start = padding.block_start, end = padding.block_end;
    (void)glay__rhythm_padding(&rhythm, extra, &padding.block_start, &padding.block_end, clamped);
    glay__physical_edges(&space->flow, glay_unit_zero(), glay_unit_zero(), glay_unit_sub(padding.block_start, start, clamped),
        glay_unit_sub(padding.block_end, end, clamped), stepped);
  }
  return GLAY_OK;
}

/* A replaced element's transform (transform.c): its border box is `w` by `h` px physically. An anonymous replaced box has
   none (`transform` is not inherited). `perspective` applies to it too, but it has no children for it to reach. */
static GLAY_Result set_transform(const GLAY_FlowProps * props, const GLAY_Box * box, const GLAY_ReplacedSpace * space,
    const GLAY_Unit stepped[4], GLAY_FragmentBuilder * builder, GLAY_Unit w, GLAY_Unit h, bool * clamped, GLAY_Error * error) {
  const GLAY_BoxReplaced * rep = glay__box_replaced(box);
  const GMARK_CSS_Computed_Style * style = style_of(box);
  GLAY_FragmentTransform m;
  GMARK_CSS_Flow phys;
  GLAY_Edges padding, border;
  GLAY_PhysicalRect content;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Unit pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : zero;
  GLAY_Result r;
  if (!rep || rep->anonymous || !style || !glay__transform_any(props, style)) {
    return GLAY_OK;
  }
  /* Read in physical sides, as sizer_init() does: horizontal-tb's inline sides are left and right. */
  memset(&phys, 0, sizeof phys);
  if ((r = glay__read_padding_border(props, style, &phys, pbasis, &padding, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  add_padding(&phys, stepped, &padding, clamped);
  content.x = glay_unit_add(border.inline_start, padding.inline_start, clamped);
  content.y = glay_unit_add(border.block_start, padding.block_start, clamped);
  content.width = glay_unit_max_of(glay_unit_sub(glay_unit_sub(w, content.x, clamped),
      glay_unit_add(border.inline_end, padding.inline_end, clamped), clamped), zero);
  content.height = glay_unit_max_of(glay_unit_sub(glay_unit_sub(h, content.y, clamped),
      glay_unit_add(border.block_end, padding.block_end, clamped), clamped), zero);
  if (glay__motion_any(props, style)) {
    /* An offset path: its containing block places it (glay__motion_place()). */
    GLAY_FragmentMotion motion;
    if ((r = glay__transform_matrix(props, style, w, h, &content, m.m, &motion, clamped, error)) != GLAY_OK) {
      return r;
    }
    return glay__fragment_builder_set_motion(builder, &motion, error);
  }
  if ((r = glay__transform_matrix(props, style, w, h, &content, m.m, NULL, clamped, error)) != GLAY_OK) {
    return r;
  }
  return glay_fragment_builder_set_transform(builder, &m, error);
}

/* The content box, in its own flow (CSS Box 4, 2: inside the padding): the inner box whose size is the element's last
   remembered size (glay_context_remembered_sizes()). */
static GLAY_Result set_content(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, const GMARK_CSS_Flow * own,
    GLAY_Unit pbasis, const GLAY_Unit stepped[4], GLAY_LogicalSize size, GLAY_FragmentBuilder * builder, bool * clamped, GLAY_Error * error) {
  GLAY_Edges padding, border;
  GLAY_LogicalRect content;
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r;
  if ((r = glay__read_padding_border(props, style, own, pbasis, &padding, &border, clamped, error)) != GLAY_OK) {
    return r;
  }
  add_padding(own, stepped, &padding, clamped);
  content.offset.inline_offset = glay_unit_add(border.inline_start, padding.inline_start, clamped);
  content.offset.block_offset = glay_unit_add(border.block_start, padding.block_start, clamped);
  content.size.inline_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.inline_size, content.offset.inline_offset, clamped),
      glay_unit_add(border.inline_end, padding.inline_end, clamped), clamped), zero);
  content.size.block_size = glay_unit_max_of(glay_unit_sub(glay_unit_sub(size.block_size, content.offset.block_offset, clamped),
      glay_unit_add(border.block_end, padding.block_end, clamped), clamped), zero);
  glay__fragment_builder_set_content(builder, content);
  {
    GLAY_Unit used[4];
    glay__physical_edges(own, padding.inline_start, padding.inline_end, padding.block_start, padding.block_end, used);
    glay__fragment_builder_set_padding(builder, used);
  }
  return GLAY_OK;
}

GLAY_Result glay__replaced_step(const GLAY_BlockModeData * data, GLAY_ModeStep * step, GLAY_Error * error) {
  const GLAY_FlowProps * props = data->props;
  const GLAY_Box * box = glay_step_box(step);
  const GLAY_ConstraintSpace * space = glay_step_space(step);
  const GLAY_Allocator * a = glay_step_allocator(step);
  GLAY_ReplacedSpace sp = space_from(space);
  GLAY_Dependencies deps;
  bool clamped = false;
  GLAY_Result r;
  /* An atomic initial letter's automatic block size, from its block container's styles (one function for its parent
     and itself). */
  if ((r = glay__inline_letter_block(data->inl, box, &sp.letter_block, &clamped, error)) != GLAY_OK) {
    return r;
  }
  if (glay_step_op(step) == GLAY_OP_MEASURE) {
    /* Its own min-content and max-content sizes, border box, in the space's inline axis: its contributions without its
       margins. */
    GLAY_Intrinsic c;
    GLAY_MeasureResult * out = NULL;
    flex_space(props, box, space, &sp);
    if ((r = contributions_with(props, box, &space->flow, &space->percent_block, &sp.letter_block, false, &sp, &c, &clamped,
             error)) != GLAY_OK) {
      return r;
    }
    glay_deps_init(&deps);
    glay_deps_exact(&deps, GLAY_FIELD_FLEX_BLOCK, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_PERCENT_BLOCK, space->percent_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_AVAILABLE_BLOCK, space->available_block.value);
    glay_deps_exact(&deps, GLAY_FIELD_STRETCH_JOINED, glay_unit_zero());
    glay_deps_exact(&deps, GLAY_FIELD_FLOW, glay_unit_zero());
    r = glay_measure_result_create(a, c.min_content, glay_unit_max_of(c.max_content, c.min_content), clamped, &deps, space,
        &out, error);
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_measure(step, out);
    return GLAY_OK;
  }
  if (glay_step_op(step) != GLAY_OP_LAYOUT) {
    return glay__monolith_resume(step, error);
  }
  if (space->fixed_inline.kind != GLAY_SIZE_DEFINITE) {
    return fail(error, GLAY_ERR_INTERNAL, "A replaced box was laid out without its used inline size", "fixed_inline");
  }
  if (flex_space(props, box, space, &sp)) {
    /* A flex item: its container imposes the inline size, and the block size where it has one, which the ratio carries to
       the axis it does not (CSS Flexbox 1, 9.4, step 7: an item with a ratio and an automatic cross size takes it from
       its main size). */
    sp.forced_inline = space->fixed_inline;
    sp.forced_block = space->fixed_block;
  }
  {
    const GMARK_CSS_Computed_Style * style = style_of(box);
    GMARK_CSS_Flow own = gmark_css_computed_flow(style);
    GLAY_LogicalSize used, size;
    GLAY_FragmentBuilder * builder = NULL;
    GLAY_Fragment * frag = NULL;
    GLAY_LayoutResult * out = NULL;
    GLAY_Baselines bl;
    GLAY_Unit pbasis = space->percent_inline.kind == GLAY_SIZE_DEFINITE ? space->percent_inline.value : glay_unit_zero();
    GLAY_Unit stepped[4] = {{0}, {0}, {0}, {0}};
    bool own_orthogonal, own_horizontal = gmark_css_flow_axis(&own, true) == GMARK_CSS_AXIS_HORIZONTAL;
    if ((r = glay__replaced_size(props, box, &sp, &used, &clamped, error)) != GLAY_OK) {
      return r;
    }
    /* The parent placed it at the inline size glay__replaced_size() gave it; that is its used size. A parent that
       stretched it (`justify-self: stretch`, which its own space cannot say) gives its block size too. */
    used.inline_size = space->fixed_inline.value;
    if (space->fixed_block.kind == GLAY_SIZE_DEFINITE) {
      used.block_size = space->fixed_block.value;
    }
    if (!data->atomic && !glay__box_replaced(box)->anonymous &&
        (r = step_size(props, box, space, pbasis, &used, stepped, &clamped, error)) != GLAY_OK) {
      return r;
    }
    own_orthogonal = gmark_css_flow_axis(&own, true) != gmark_css_flow_axis(&space->flow, true);
    size.inline_size = own_orthogonal ? used.block_size : used.inline_size;
    size.block_size = own_orthogonal ? used.inline_size : used.block_size;
    if ((r = baselines_of(props, box, data->atomic, &own, pbasis, size.block_size, &bl, &clamped, error)) != GLAY_OK ||
        (r = glay_fragment_builder_create(a, box, &own, &builder, error)) != GLAY_OK) {
      return r;
    }
    if ((r = glay_fragment_builder_set_size(builder, size, error)) != GLAY_OK ||
        (r = set_transform(props, box, &sp, stepped, builder, own_horizontal ? size.inline_size : size.block_size,
            own_horizontal ? size.block_size : size.inline_size, &clamped, error)) != GLAY_OK ||
        (r = set_content(props, style, &own, pbasis, stepped, size, builder, &clamped, error)) != GLAY_OK) {
      glay_fragment_builder_discard(builder);
      return r;
    }
    glay_fragment_builder_set_baselines(builder, bl);
    glay_fragment_builder_set_clamped(builder, clamped);
    if ((r = glay_fragment_builder_finish(builder, &frag, error)) != GLAY_OK) {
      return r;
    }
    report(space, &deps, true);
    r = glay_layout_result_create(a, frag, NULL, &deps, space, &out, error);
    glay_fragment_unref(frag);
    if (r != GLAY_OK) {
      return r;
    }
    glay_step_answer_layout(step, out);
  }
  return GLAY_OK;
}
