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
 * Outlines (outline.c): what a basic shape (CSS Shapes 1: `circle()`, `ellipse()`, `inset()` and the rectangles markup
 * computes to it, `polygon()`, `path()`, `shape()`), an SVG path data string or a rounded rectangle draws, as a list of
 * segments; and the readers of a computed shape's parts that its users share.
 */

#ifndef GHOTI_IO_GLAY_OUTLINE_H
#define GHOTI_IO_GLAY_OUTLINE_H

#include <ghoti.io/layout/macros.h>
#include <ghoti.io/math/basic.h>

#include "flow_internal.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GLAY_OUTLINE_PI 3.14159265358979323846
/** The largest coordinate an outline keeps, in px: 2^30, past which it is clamped (and the box's clamped flag set). */
#define GLAY_OUTLINE_COORD_MAX 1073741824.0

static inline double glay__outline_lesser(double a, double b) {
  return b < a ? b : a;
}

static inline double glay__outline_greater(double a, double b) {
  return b > a ? b : a;
}

static inline double glay__outline_hyp(double x, double y) {
  return gmath_sqrt(x * x + y * y);
}

static inline double glay__outline_px(GLAY_Unit u) {
  return glay_unit_to_px(u);
}

static inline double glay__outline_least(const double v[4]) {
  return glay__outline_lesser(glay__outline_lesser(v[0], v[1]), glay__outline_lesser(v[2], v[3]));
}

static inline double glay__outline_most(const double v[4]) {
  return glay__outline_greater(glay__outline_greater(v[0], v[1]), glay__outline_greater(v[2], v[3]));
}

/** `v` within ±GLAY_OUTLINE_COORD_MAX (NaN is 0), the flag set when it was not. */
double glay__outline_bounded(double v, bool * clamped);

/** The sine and cosine of an angle in degrees, exact at every quarter turn. */
void glay__outline_turn(double degrees, double * s, double * c);

/** A direction: a unit vector, the x axis for a zero one. */
typedef struct GLAY_OutlineDir {
  double x, y;
} GLAY_OutlineDir;

GLAY_OutlineDir glay__outline_unit(double x, double y);

/* ---- values ---- */

bool glay__outline_is_number(const GMARK_CSS_Value * v);
bool glay__outline_is_word(const GMARK_CSS_Value * v, const char * word);
bool glay__outline_is_function(const GMARK_CSS_Value * v, const char * name);

/** A length or percentage of `basis` (px), in px; `zoom` multiplies a length (CSS Viewport 1). `field` is the property
    an error names. */
GLAY_Result glay__outline_length(const GMARK_CSS_Value * v, double basis, double zoom, double * out, bool * clamped,
    const char * field, GLAY_Error * error);

/** An angle, in degrees. */
GLAY_Result glay__outline_degrees(const GMARK_CSS_Value * v, double * out, const char * field, GLAY_Error * error);

/** A walk over the leaves of a computed value, in order (glay__outline_atoms_next()). */
typedef struct GLAY_OutlineAtomFrame {
  const GMARK_CSS_Value * v;
  size_t n, i;
} GLAY_OutlineAtomFrame;

typedef struct GLAY_OutlineAtoms {
  GLAY_OutlineAtomFrame f[16];
  int depth;
} GLAY_OutlineAtoms;

void glay__outline_atoms_start(GLAY_OutlineAtoms * a, const GMARK_CSS_Value * v, size_t n);
/** The next leaf, or NULL: lists and blocks are opened and the commas between list items skipped. */
const GMARK_CSS_Value * glay__outline_atoms_next(GLAY_OutlineAtoms * a);

/* ---- outlines ---- */

typedef enum GLAY_OutlineSegKind { GLAY_OUTLINE_LINE, GLAY_OUTLINE_CUBIC, GLAY_OUTLINE_ARC } GLAY_OutlineSegKind;

/** One segment, from (x0, y0) to (x1, y1). A cubic's control points are c[0..3]; an arc is the ellipse of center (cx,
    cy), radii rx and ry, rotated by the angle whose cosine and sine are co and si, from parameter t0 through dt (radians,
    positive clockwise on the screen, as SVG's "positive-angle direction" is). `len` is its length once its path is
    measured (motion.c). */
typedef struct GLAY_OutlineSeg {
  GLAY_OutlineSegKind kind;
  bool first; ///< It begins a subpath.
  double x0, y0, x1, y1;
  double c[4];
  double cx, cy, rx, ry, co, si, t0, dt;
  double len;
} GLAY_OutlineSeg;

typedef struct GLAY_Outline {
  const GLAY_Allocator * a;
  GLAY_OutlineSeg * seg;
  size_t n, cap;
  double start_x, start_y; ///< The first moveto: the point a path with no segment is at.
  bool started;
  bool closed;             ///< Its last command closes its subpath (Motion Path 1, 2.5).
  bool fresh;              ///< The next segment begins a subpath: none came yet, or the last command was a move or a close.
  double cur_x, cur_y, sub_x, sub_y;
  double ctl_x, ctl_y;     ///< The previous segment's last control point, for a smooth curve.
  int ctl;                 ///< Which: 0 none, 1 a cubic's, 2 a quadratic's.
  bool unreadable;         ///< The value was no shape (glay__outline_basic_shape()): there is no segment, and the property does as `none` does.
  bool * clamped;
  const char * field;      ///< The property an error names.
} GLAY_Outline;

void glay__outline_init(GLAY_Outline * p, const GLAY_Allocator * a, bool * clamped, const char * field);
void glay__outline_free(GLAY_Outline * p);

/** The point of an arc segment at parameter `t`. */
void glay__outline_arc_point(const GLAY_OutlineSeg * s, double t, double * x, double * y);

/** Add an SVG path data string, its numbers in px multiplied by `zoom`, its origin at (ox, oy). */
GLAY_Result glay__outline_path_data(
    GLAY_Outline * p, const char * s, size_t n, double ox, double oy, double zoom, GLAY_Error * error);

/** Start a subpath at (x, y); add a line to (x, y); close the subpath. */
void glay__outline_move_to(GLAY_Outline * p, double x, double y);
GLAY_Result glay__outline_line_to(GLAY_Outline * p, double x, double y, GLAY_Error * error);
GLAY_Result glay__outline_close(GLAY_Outline * p, GLAY_Error * error);

/** Add a rectangle's outline, its corners rounded by radii[corner][axis] (top-left, top-right, bottom-right, bottom-left;
    horizontal, vertical), which are reduced so that they do not overlap. */
GLAY_Result glay__outline_rounded_rect(
    GLAY_Outline * p, double left, double top, double right, double bottom, double radii[4][2], GLAY_Error * error);

/* ---- basic shapes ---- */

typedef struct GLAY_OutlineRect {
  double x, y, w, h;
} GLAY_OutlineRect;

/** What a shape is built in: the reference box, the point a shape without `at` is centered on when that is not the
    reference box's center (Motion Path 1, 2.6: the box's offset starting position), the box's zoom, and its border box
    (which only a ray() reads). */
typedef struct GLAY_OutlineFrame {
  GLAY_OutlineRect rb;
  bool has_start;
  double sx, sy;
  double zoom;
  double box_w, box_h;
  bool insets_kept;   ///< Insets of an inset() that add up to more than the reference box are not reduced: its top left corner stays where its insets put it.
  bool * clamped;
  const char * field; ///< The property an error names.
} GLAY_OutlineFrame;

/** A position's two values in the reference box (percentages of its width and height). */
GLAY_Result glay__outline_position(const GLAY_OutlineFrame * at, const GMARK_CSS_Value * vx, const GMARK_CSS_Value * vy,
    double * x, double * y, GLAY_Error * error);
/** A position from the leaves: two numbers. */
GLAY_Result glay__outline_atoms_position(const GLAY_OutlineFrame * at, GLAY_OutlineAtoms * a, double * x, double * y,
    GLAY_Error * error);
/** The center a shape or a ray takes when it has no `at`. */
void glay__outline_default_center(const GLAY_OutlineFrame * at, double * x, double * y);
/** The four distances from (x, y) to the reference box's sides, and to its corners. */
void glay__outline_side_distances(const GLAY_OutlineRect * rb, double x, double y, double side[4], double corner[4]);

/** Add the outline of the computed basic shape `fn` (any of them; not ray()). A value that is none, whatever its tree, leaves the
    outline empty and sets GLAY_Outline::unreadable: it is not an error. */
GLAY_Result glay__outline_basic_shape(
    GLAY_Outline * p, const GLAY_OutlineFrame * at, const GMARK_CSS_Value * fn, GLAY_Error * error);

#ifdef __cplusplus
}
#endif

#endif // GHOTI_IO_GLAY_OUTLINE_H
