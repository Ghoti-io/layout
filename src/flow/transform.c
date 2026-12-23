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
 * Transforms (design.md §12, "Transforms"): a box's current transformation matrix (CSS Transforms 2, 6, "The Transform
 * Rendering Model"), from `transform`, `translate`, `rotate`, `scale`, `transform-origin` and `transform-box`, and the
 * perspective matrix a box gives its children (`perspective`, `perspective-origin`). Layout uses them for one thing:
 * what a transformed box adds to its ancestors' scrollable overflow (CSS Overflow 3, 2.2). Matrices are column-major,
 * as `matrix3d()` lists its arguments, in px, in the box's own physical coordinates (x right, y down, the origin at its
 * border box's top-left corner).
 */

#include "../core/scale.h"
#include "../core/error_internal.h"
#include "../style/length_internal.h"
#include <ghoti.io/layout/length.h>
#include <ghoti.io/markup/css/css_function.h>
#include <ghoti.io/math/basic.h>
#include <ghoti.io/math/elementary.h>

#include "flow_internal.h"

#include <string.h>

static GLAY_Result fail(GLAY_Error * error, GLAY_Result result, const char * message, const char * field) {
  glay__error_set(error, result, message, field);
  return result;
}

#define PI 3.14159265358979323846

static void identity(double m[16]) {
  memset(m, 0, 16 * sizeof *m);
  m[0] = m[5] = m[10] = m[15] = 1.0;
}

/* `m` = `m` x `b`: `b` applies first to a point, then what `m` held (CSS Transforms 2 post-multiplies each function). */
static void post(double m[16], const double b[16]) {
  double r[16];
  for (int c = 0; c < 4; c++) {
    for (int row = 0; row < 4; row++) {
      double s = 0;
      for (int k = 0; k < 4; k++) {
        s += m[k * 4 + row] * b[c * 4 + k];
      }
      r[c * 4 + row] = s;
    }
  }
  memcpy(m, r, sizeof r);
}

static void post_translate(double m[16], double x, double y, double z) {
  double t[16];
  identity(t);
  t[12] = x;
  t[13] = y;
  t[14] = z;
  post(m, t);
}

static void post_scale(double m[16], double x, double y, double z) {
  double t[16];
  identity(t);
  t[0] = x;
  t[5] = y;
  t[10] = z;
  post(m, t);
}

/* CSS Transforms 2, 13: rotate3d(x, y, z, angle), the direction normalized; a zero direction is no rotation. Turns by whole quarters are
   exact, as pi in a double is not: a full turn is the identity. */
static void post_rotate(double m[16], double x, double y, double z, double degrees) {
  double len2 = x * x + y * y + z * z, t[16], a = degrees * PI / 180.0, len, sc, sq, turn = gmath_fmod(degrees, 360.0);
  if (!(len2 > 0)) {
    return;
  }
  len = gmath_sqrt(len2);
  x /= len;
  y /= len;
  z /= len;
  if (turn < 0) {
    turn += 360.0;
  }
  if (turn == 0 || turn == 90 || turn == 180 || turn == 270) {
    sc = turn == 90 ? 0.5 : turn == 270 ? -0.5 : 0;
    sq = turn == 0 ? 0 : turn == 180 ? 1 : 0.5;
  }
  else {
    sc = gmath_sin(a / 2) * gmath_cos(a / 2);
    sq = gmath_sin(a / 2) * gmath_sin(a / 2);
  }
  identity(t);
  t[0] = 1 - 2 * (y * y + z * z) * sq;
  t[1] = 2 * (x * y * sq + z * sc);
  t[2] = 2 * (x * z * sq - y * sc);
  t[4] = 2 * (x * y * sq - z * sc);
  t[5] = 1 - 2 * (x * x + z * z) * sq;
  t[6] = 2 * (y * z * sq + x * sc);
  t[8] = 2 * (x * z * sq + y * sc);
  t[9] = 2 * (y * z * sq - x * sc);
  t[10] = 1 - 2 * (x * x + y * y) * sq;
  post(m, t);
}

static void post_skew(double m[16], double ax, double ay) {
  double t[16];
  identity(t);
  t[4] = gmath_tan(ax * PI / 180.0);
  t[1] = gmath_tan(ay * PI / 180.0);
  post(m, t);
}

static void post_perspective(double m[16], double d) {
  double t[16];
  identity(t);
  /* CSS Transforms 2, 13: a length below 1px is 1px (a value of zero or less is invalid, markup's to refuse). */
  t[11] = -1.0 / (d < 1.0 ? 1.0 : d);
  post(m, t);
}

/* A matrix whose numbers are in unscaled px, as the effective zoom makes it used (CSS Viewport 1: the used value "is
   pre-multiplied ... by the used value of 'zoom'"): the same map in coordinates `zoom` times larger, scale(zoom) x m x
   scale(1/zoom). Its translations are lengths and grow by it; its projective row is per length and shrinks by it, as
   perspective(d) with d a zoomed length does; the rest is a ratio of lengths and stays. */
static void zoom_matrix(double t[16], double zoom) {
  if (zoom == 1.0) {
    return;
  }
  t[12] *= zoom;
  t[13] *= zoom;
  t[14] *= zoom;
  t[3] /= zoom;
  t[7] /= zoom;
  t[11] /= zoom;
}

static double px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

/* A length or percentage of `basis` (px), in px; `zoom` is the effective zoom that multiplies a length (CSS Viewport 1). It is a number
   of a matrix, which another function of the list may scale by any amount, so it is not rounded to layout's unit; it has its range. */
static GLAY_Result length_of(const GMARK_CSS_Value * v, GLAY_Unit basis, double zoom, double * out, bool * clamped,
    GLAY_Error * error) {
  const double most = (double)GLAY_UNIT_MAX_RAW * GLAY_UNIT_LEAST_PX;
  GLAY_LengthKind kind;
  GLAY_Result r;
  if (v && v->kind == GMARK_CSS_VAL_PERCENTAGE) {
    /* A transform's percentage is not a layout length: it stays a double, resolved by markup (design.md §2). */
    return gmark_css_percentage_resolve(v, px(basis), out) ? GLAY_OK
                                                           : fail(error, GLAY_ERR_INTERNAL, "A transform percentage did not resolve", "transform");
  }
  if (!v || (r = glay__length_px(v, &basis, zoom, out, &kind, error)) != GLAY_OK) {
    return v ? r : fail(error, GLAY_ERR_INTERNAL, "A transform length is missing", "transform");
  }
  if (kind != GLAY_LENGTH_RESOLVED) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed transform length is not a length", "transform");
  }
  if (*out != *out) {
    return fail(error, GLAY_ERR_INTERNAL, "A computed length is NaN", "transform");
  }
  if (*out > most || *out < -most) {
    *out = *out > 0 ? most : -most;
    if (clamped) {
      *clamped = true;
    }
  }
  return GLAY_OK;
}

/* An angle in degrees, or a number. */
static double degrees_of(const GMARK_CSS_Value * v) {
  double deg = 0;
  if (!v) {
    return 0;
  }
  if (v->kind == GMARK_CSS_VAL_DIMENSION && gmark_css_unit_to_canonical(v->unit, v->number, &deg)) {
    return deg;
  }
  return v->number;
}

/* An argument of a transform function: a length or percentage of `basis`, in px. */
static GLAY_Result arg_length(const GMARK_CSS_Transform_Arg * a, GLAY_Unit basis, double zoom, double * out, bool * clamped,
    GLAY_Error * error) {
  switch (a->kind) {
  case GMARK_CSS_TARG_NUMBER: /* a unitless zero */
    *out = a->value;
    return GLAY_OK;
  default:
    return length_of(a->source, basis, zoom, out, clamped, error);
  }
}

/* A number, or a percentage as the number it stands for (`scale()`, CSS Transforms 2): the percentage of 1. */
static double number_of(const GMARK_CSS_Value * v, double number) {
  double n;
  return v && v->kind == GMARK_CSS_VAL_PERCENTAGE && gmark_css_percentage_resolve(v, 1.0, &n) ? n : number;
}

static double arg_number(const GMARK_CSS_Transform_Arg * a) {
  return a->kind == GMARK_CSS_TARG_PERCENT ? number_of(a->source, a->value) : a->value;
}

/* The items of a list value, or the value alone. */
static size_t items(const GMARK_CSS_Value * v, const GMARK_CSS_Value ** out) {
  if (!v) {
    return 0;
  }
  if (v->kind == GMARK_CSS_VAL_LIST) {
    *out = v->children;
    return v->child_count;
  }
  *out = v;
  return 1;
}

/* One transform function, post-multiplied into `m`. `w` and `h` are the reference box's size. */
static GLAY_Result function(double m[16], const GMARK_CSS_Value * v, GLAY_Unit w, GLAY_Unit h, double zoom, bool * clamped,
    GLAY_Error * error) {
  GMARK_CSS_Transform_Function f;
  bool valid = false;
  double a = 0, b = 0, c = 0, t[16];
  GLAY_Unit zero = glay_unit_zero();
  GLAY_Result r = GLAY_OK;
  if (gmark_css_transform_function_from_value(v, NULL, &valid, &f) != GMARK_CSS_OK) {
    return fail(error, GLAY_ERR_OOM, "Out of memory reading a transform function", "transform");
  }
  if (!valid) {
    return fail(error, GLAY_ERR_INTERNAL, "markup computed a transform that holds no transform function", "transform");
  }
  switch (f.op) {
  case GMARK_CSS_TRANSFORM_MATRIX:
    identity(t);
    t[0] = arg_number(&f.args[0]);
    t[1] = arg_number(&f.args[1]);
    t[4] = arg_number(&f.args[2]);
    t[5] = arg_number(&f.args[3]);
    t[12] = arg_number(&f.args[4]);
    t[13] = arg_number(&f.args[5]);
    zoom_matrix(t, zoom);
    post(m, t);
    break;
  case GMARK_CSS_TRANSFORM_MATRIX_3D:
    for (int i = 0; i < 16; i++) {
      t[i] = arg_number(&f.args[i]);
    }
    zoom_matrix(t, zoom);
    post(m, t);
    break;
  case GMARK_CSS_TRANSFORM_TRANSLATE:
    if ((r = arg_length(&f.args[0], w, zoom, &a, clamped, error)) == GLAY_OK && f.arg_count > 1) {
      r = arg_length(&f.args[1], h, zoom, &b, clamped, error);
    }
    post_translate(m, a, b, 0);
    break;
  case GMARK_CSS_TRANSFORM_TRANSLATE_X:
    r = arg_length(&f.args[0], w, zoom, &a, clamped, error);
    post_translate(m, a, 0, 0);
    break;
  case GMARK_CSS_TRANSFORM_TRANSLATE_Y:
    r = arg_length(&f.args[0], h, zoom, &b, clamped, error);
    post_translate(m, 0, b, 0);
    break;
  case GMARK_CSS_TRANSFORM_TRANSLATE_Z:
    r = arg_length(&f.args[0], zero, zoom, &c, clamped, error);
    post_translate(m, 0, 0, c);
    break;
  case GMARK_CSS_TRANSFORM_TRANSLATE_3D:
    if ((r = arg_length(&f.args[0], w, zoom, &a, clamped, error)) == GLAY_OK &&
        (r = arg_length(&f.args[1], h, zoom, &b, clamped, error)) == GLAY_OK) {
      r = arg_length(&f.args[2], zero, zoom, &c, clamped, error);
    }
    post_translate(m, a, b, c);
    break;
  case GMARK_CSS_TRANSFORM_SCALE:
    a = arg_number(&f.args[0]);
    post_scale(m, a, f.arg_count > 1 ? arg_number(&f.args[1]) : a, 1);
    break;
  case GMARK_CSS_TRANSFORM_SCALE_X:
    post_scale(m, arg_number(&f.args[0]), 1, 1);
    break;
  case GMARK_CSS_TRANSFORM_SCALE_Y:
    post_scale(m, 1, arg_number(&f.args[0]), 1);
    break;
  case GMARK_CSS_TRANSFORM_SCALE_Z:
    post_scale(m, 1, 1, arg_number(&f.args[0]));
    break;
  case GMARK_CSS_TRANSFORM_SCALE_3D:
    post_scale(m, arg_number(&f.args[0]), arg_number(&f.args[1]), arg_number(&f.args[2]));
    break;
  case GMARK_CSS_TRANSFORM_ROTATE:
  case GMARK_CSS_TRANSFORM_ROTATE_Z:
    post_rotate(m, 0, 0, 1, f.args[0].value);
    break;
  case GMARK_CSS_TRANSFORM_ROTATE_X:
    post_rotate(m, 1, 0, 0, f.args[0].value);
    break;
  case GMARK_CSS_TRANSFORM_ROTATE_Y:
    post_rotate(m, 0, 1, 0, f.args[0].value);
    break;
  case GMARK_CSS_TRANSFORM_ROTATE_3D:
    post_rotate(m, f.args[0].value, f.args[1].value, f.args[2].value, f.args[3].value);
    break;
  case GMARK_CSS_TRANSFORM_SKEW:
    post_skew(m, f.args[0].value, f.arg_count > 1 ? f.args[1].value : 0);
    break;
  case GMARK_CSS_TRANSFORM_SKEW_X:
    post_skew(m, f.args[0].value, 0);
    break;
  case GMARK_CSS_TRANSFORM_SKEW_Y:
    post_skew(m, 0, f.args[0].value);
    break;
  case GMARK_CSS_TRANSFORM_PERSPECTIVE:
    /* `perspective(none)` is the identity. */
    if (f.args[0].kind != GMARK_CSS_TARG_NONE && (r = arg_length(&f.args[0], zero, zoom, &a, clamped, error)) == GLAY_OK) {
      post_perspective(m, a);
    }
    break;
  default:
    return fail(error, GLAY_ERR_INTERNAL, "markup gave a transform function layout does not know", "transform");
  }
  for (size_t i = 0; i < f.arg_count && r == GLAY_OK; i++) {
    if (f.args[i].kind == GMARK_CSS_TARG_MATH && f.op != GMARK_CSS_TRANSFORM_TRANSLATE && f.op != GMARK_CSS_TRANSFORM_TRANSLATE_X &&
        f.op != GMARK_CSS_TRANSFORM_TRANSLATE_Y && f.op != GMARK_CSS_TRANSFORM_TRANSLATE_Z &&
        f.op != GMARK_CSS_TRANSFORM_TRANSLATE_3D && f.op != GMARK_CSS_TRANSFORM_PERSPECTIVE) {
      /* A calculation is resolved here only as a length; a number or an angle one is the cascade's to compute. */
      return fail(error, GLAY_ERR_INTERNAL, "markup computed a transform function's number or angle as a calculation", "transform");
    }
  }
  return r;
}

GLAY_Result glay__transform_list_matrix(const GMARK_CSS_Value * list, GLAY_Unit width, GLAY_Unit height, double out[16],
    bool * clamped, GLAY_Error * error) {
  const GMARK_CSS_Value * parts;
  size_t n = items(list, &parts);
  identity(out);
  for (size_t i = 0; i < n; i++) {
    GLAY_Result r = function(out, &parts[i], width, height, 1.0, clamped, error);
    if (r != GLAY_OK) {
      return r;
    }
  }
  return GLAY_OK;
}

bool glay__transform_any(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style) {
  const GMARK_CSS_Property_Id ids[4] = {props->transform, props->translate, props->rotate, props->scale};
  if (!style) {
    return false;
  }
  if (glay__motion_any(props, style)) {
    return true;
  }
  for (int i = 0; i < 4; i++) {
    if (!glay__is_keyword(gmark_css_computed_root(style, ids[i]), "none")) {
      return true;
    }
  }
  return false;
}

/* The reference box (CSS Transforms 1, transform-box): a box with a CSS layout box takes `fill-box` as `content-box`, and
   `stroke-box` and `view-box` as `border-box`. */
static void reference(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit width, GLAY_Unit height,
    const GLAY_PhysicalRect * content, GLAY_PhysicalRect * ref) {
  const GMARK_CSS_Value * v = gmark_css_computed_root(style, props->transform_box);
  if (glay__is_keyword(v, "content-box") || glay__is_keyword(v, "fill-box")) {
    *ref = *content;
  }
  else {
    ref->x = ref->y = glay_unit_zero();
    ref->width = width;
    ref->height = height;
  }
}

GLAY_Result glay__transform_matrix(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit width,
    GLAY_Unit height, const GLAY_PhysicalRect * content, double out[16], GLAY_FragmentMotion * motion, bool * clamped,
    GLAY_Error * error) {
  const GMARK_CSS_Value * parts;
  const GMARK_CSS_Value * v;
  GLAY_PhysicalRect ref;
  double ox = 0, oy = 0, oz = 0;
  GLAY_Unit zero = glay_unit_zero();
  double zoom = glay__used_zoom(style);
  size_t n;
  GLAY_Result r;
  identity(out);
  reference(props, style, width, height, content, &ref);
  /* transform-origin: x and y of the reference box, and a z length. */
  n = items(gmark_css_computed_root(style, props->transform_origin), &parts);
  if ((n > 0 && (r = length_of(&parts[0], ref.width, zoom, &ox, clamped, error)) != GLAY_OK) ||
      (n > 1 && (r = length_of(&parts[1], ref.height, zoom, &oy, clamped, error)) != GLAY_OK) ||
      (n > 2 && (r = length_of(&parts[2], zero, zoom, &oz, clamped, error)) != GLAY_OK)) {
    return r;
  }
  ox += px(ref.x);
  oy += px(ref.y);
  /* CSS Transforms 2, 6: the origin, then translate, rotate and scale, then the offset transform (Motion Path 1), then
     each function of `transform`, then the origin back. The offset transform needs the box's place in its containing
     block, so a box with an offset path keeps the parts on either side of it (`motion`), and its containing block puts
     them together once it has placed it (glay__motion_place()). */
  post_translate(out, ox, oy, oz);
  v = gmark_css_computed_root(style, props->translate);
  if (!glay__is_keyword(v, "none")) {
    double t[3] = {0, 0, 0};
    GLAY_Unit bases[3] = {ref.width, ref.height, zero};
    n = items(v, &parts);
    for (size_t i = 0; i < n && i < 3; i++) {
      if ((r = length_of(&parts[i], bases[i], zoom, &t[i], clamped, error)) != GLAY_OK) {
        return r;
      }
    }
    post_translate(out, t[0], t[1], t[2]);
  }
  v = gmark_css_computed_root(style, props->rotate);
  if (!glay__is_keyword(v, "none")) {
    /* `<angle> | [x | y | z | <number>{3}] && <angle>`: markup computes the axis to three numbers. */
    double axis[3] = {0, 0, 1}, angle = 0;
    n = items(v, &parts);
    for (size_t i = 0; i < n; i++) {
      const GMARK_CSS_Value * p = &parts[i];
      if (p->kind == GMARK_CSS_VAL_LIST && p->child_count == 3) {
        for (int k = 0; k < 3; k++) {
          axis[k] = p->children[k].number;
        }
      }
      else if (glay__is_keyword(p, "x") || glay__is_keyword(p, "y") || glay__is_keyword(p, "z")) {
        axis[0] = glay__is_keyword(p, "x");
        axis[1] = glay__is_keyword(p, "y");
        axis[2] = glay__is_keyword(p, "z");
      }
      else {
        angle = degrees_of(p);
      }
    }
    post_rotate(out, axis[0], axis[1], axis[2], angle);
  }
  v = gmark_css_computed_root(style, props->scale);
  if (!glay__is_keyword(v, "none")) {
    double s[3] = {1, 1, 1};
    n = items(v, &parts);
    for (size_t i = 0; i < n && i < 3; i++) {
      s[i] = number_of(&parts[i], parts[i].number);
    }
    if (n == 1) {
      s[1] = s[0];
    }
    post_scale(out, s[0], s[1], s[2]);
  }
  if (motion) {
    /* The part before: translate, rotate and scale about the origin. The part after starts again from the origin. */
    post_translate(out, -ox, -oy, -oz);
    memcpy(motion->pre, out, sizeof motion->pre);
    identity(out);
    post_translate(out, ox, oy, oz);
    motion->ox = ox;
    motion->oy = oy;
    motion->reference = ref;
  }
  v = gmark_css_computed_root(style, props->transform);
  if (!glay__is_keyword(v, "none")) {
    n = items(v, &parts);
    for (size_t i = 0; i < n; i++) {
      if ((r = function(out, &parts[i], ref.width, ref.height, zoom, clamped, error)) != GLAY_OK) {
        return r;
      }
    }
  }
  post_translate(out, -ox, -oy, -oz);
  if (motion) {
    memcpy(motion->post, out, sizeof motion->post);
    memcpy(out, motion->pre, sizeof motion->pre);
    post(out, motion->post);
  }
  return GLAY_OK;
}

bool glay__perspective_matrix(const GLAY_FlowProps * props, const GMARK_CSS_Computed_Style * style, GLAY_Unit width,
    GLAY_Unit height, const GLAY_PhysicalRect * content, double out[16], bool * clamped, GLAY_Error * error,
    GLAY_Result * result) {
  const GMARK_CSS_Value * d = style ? gmark_css_computed_root(style, props->perspective) : NULL;
  const GMARK_CSS_Value * parts;
  GLAY_PhysicalRect ref;
  double depth = 0, ox, oy, zoom = glay__used_zoom(style);
  size_t n;
  *result = GLAY_OK;
  identity(out);
  if (!d || glay__is_keyword(d, "none")) {
    return false;
  }
  if ((*result = length_of(d, glay_unit_zero(), zoom, &depth, clamped, error)) != GLAY_OK) {
    return false;
  }
  /* CSS Transforms 2, 6: translate(perspective-origin), perspective(d), translate(-perspective-origin). The origin is "an
     offset ... from the top left corner of the reference box", and its percentages are of that box's size: the box
     transform-box names, as for transform-origin. */
  reference(props, style, width, height, content, &ref);
  ox = px(ref.width) / 2;
  oy = px(ref.height) / 2;
  n = items(gmark_css_computed_root(style, props->perspective_origin), &parts);
  if ((n > 0 && (*result = length_of(&parts[0], ref.width, zoom, &ox, clamped, error)) != GLAY_OK) ||
      (n > 1 && (*result = length_of(&parts[1], ref.height, zoom, &oy, clamped, error)) != GLAY_OK)) {
    return false;
  }
  ox += px(ref.x);
  oy += px(ref.y);
  post_translate(out, ox, oy, 0);
  post_perspective(out, depth);
  post_translate(out, -ox, -oy, 0);
  return true;
}
