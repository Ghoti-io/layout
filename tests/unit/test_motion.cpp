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

// Motion paths (design.md §12, "Motion paths"; Motion Path 1): the offset transform a box's offset-path, offset-distance,
// offset-position, offset-anchor and offset-rotate give it, read from the transformation matrix of its fragment, which
// is in the box's own px with the origin at its border box's top-left. Most boxes here sit at their containing block's
// top-left with offset-anchor: 0 0 and offset-rotate: 0deg, so the matrix's translation is the point on the path.
// Expected values are worked by hand, or, for the length of a curve, by numerical integration of its speed (30-point
// Gauss-Legendre on 4000 intervals, an independent method), to well within the tolerance.

#include "test_helpers.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <string>

namespace {

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(result);
  }
  const GLAY_Fragment * icb() const {
    return glay_layout_result_fragment(result);
  }
  // The fragment of `node`'s box, as its parent holds it.
  const GLAY_Fragment * find(const void * node) const {
    return walk(icb(), node);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node)) {
        return r;
      }
    }
    return nullptr;
  }
};

void lay(Context & cx, Laid & out) {
  GLAY_Error err{};
  GLAY_Environment e = viewport();
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

// The matrix of `node`'s box: {m[0], m[1], m[12], m[13]} (cos, sin, x, y for a 2D rotation and translation).
using M = std::array<double, 4>;
M matrix(const Laid & l, const void * node) {
  const GLAY_Fragment * f = l.find(node);
  const GLAY_FragmentTransform * t = f ? glay_fragment_transform(f) : nullptr;
  if (!t) {
    return {NAN, NAN, NAN, NAN};
  }
  return {t->m[0], t->m[1], t->m[12], t->m[13]};
}

// The translation of `node`'s box's matrix.
std::array<double, 2> at(const Laid & l, const void * node) {
  M m = matrix(l, node);
  return {m[2], m[3]};
}

using P = std::array<double, 2>;

// The scrolling area of a scroll container, in px: {inline offset, block offset, inline size, block size}.
std::array<double, 4> area(const GLAY_Fragment * f) {
  GLAY_LogicalRect r{};
  if (!f || !glay_fragment_scrolling_area(f, &r)) {
    return {-1, -1, -1, -1};
  }
  return {glay_unit_to_px(r.offset.inline_offset), glay_unit_to_px(r.offset.block_offset), glay_unit_to_px(r.size.inline_size),
      glay_unit_to_px(r.size.block_size)};
}

// The page: a containing block #c, 200 by 100 with no border or padding, at the top-left; each box in it is 20 by 10
// (a rule an id's beats). Boxes are given one per page, so each sits at #c's top-left.
const std::string kBase = "body{font:20px/1 Ahem} #c{width:200px;height:100px} div div{width:20px;height:10px;"
                          "offset-anchor:0 0;offset-rotate:0deg;transform-origin:0 0}";

// One box #b on `path` (the offset-path value) at `distance`, `extra` more style for it; the translation of its matrix.
P one(const std::string & path, const std::string & distance, const std::string & extra = "") {
  Page p("<div id=c><div id=b></div></div>",
      kBase + " #b{offset-path:" + path + ";offset-distance:" + distance + ";" + extra + "}");
  Context cx(p);
  Laid l;
  lay(cx, l);
  return at(l, p.el("#b"));
}

constexpr double kTol = 1.0 / 4096; // the point is found to within twice the length's 2^-14 px

} // namespace

// ---- path() of straight lines (Motion Path 1, 2.5: offset-distance) ----

// The distance is along the path's length: 120px along M 10 10 H 110 V 60 is 20px down the vertical side; a percentage
// is of the length (150px); an unclosed path's distance is clamped to its ends.
TEST(Motion, AlongStraightLines) {
  EXPECT_EQ(one("path('M 10 10 H 110 V 60')", "120px"), (P{110, 30}));
  EXPECT_EQ(one("path('M 10 10 H 110 V 60')", "50%"), (P{85, 10}));
  EXPECT_EQ(one("path('M 10 10 H 110 V 60')", "-10px"), (P{10, 10}));
  EXPECT_EQ(one("path('M 10 10 H 110 V 60')", "200%"), (P{110, 60}));
  EXPECT_EQ(one("path('M 10 10 H 110 V 60')", "0%"), (P{10, 10}));
  // Relative commands are from the current point; a calc() mixes the length's percentage and a length.
  EXPECT_EQ(one("path('m 10 10 h 100 v 50')", "calc(50% + 10px)"), (P{95, 10}));
}

// A closed path (its last command closes it) takes the distance modulo its length, negative ones too: the square's
// perimeter is 400px, so 450px is 50px and -50px is 350px, up the closing side.
TEST(Motion, AClosedPathWraps) {
  EXPECT_EQ(one("path('M 0 0 H 100 V 100 H 0 Z')", "450px"), (P{50, 0}));
  EXPECT_EQ(one("path('M 0 0 H 100 V 100 H 0 Z')", "-50px"), (P{0, 50}));
  EXPECT_EQ(one("path('M 0 0 H 100 V 100 H 0 Z')", "100%"), (P{0, 0}));
  // Not closed: the same square without Z stops at its last point.
  EXPECT_EQ(one("path('M 0 0 H 100 V 100 H 0 V 0')", "450px"), (P{0, 0}));
  // A path whose closing command is not its last is not closed (a move after it).
  EXPECT_EQ(one("path('M 0 0 H 100 Z M 0 0')", "250px"), (P{0, 0}));
}

// SVG 2's path directionality: a distance on a boundary is in the later segment, so a gap between two subpaths has no
// length and its far side is where the box is; a zero-length segment adds nothing.
TEST(Motion, SegmentBoundaries) {
  EXPECT_EQ(one("path('M 0 50 H 50 M 100 50 H 150')", "50%"), (P{100, 50}));
  EXPECT_EQ(one("path('M 0 0 L 0 0 H 100')", "30px"), (P{30, 0}));
}

// Path data as it may be written (SVG 2, "The grammar for path data"): numbers run together where the grammar can tell
// them apart (0.6.5 is 0.6 then .5, 100-50 is 100 then -50), with exponents, and commas; an arc's flags need no
// separator after them; pairs after a moveto are linetos, and more argument groups repeat their command. (Markup
// refuses a path() whose data is not in the grammar, so data in error does not reach layout.)
TEST(Motion, PathDataAsWritten) {
  EXPECT_EQ(one("path('M0.6.5L100-50')", "100%"), (P{100, -50}));
  EXPECT_EQ(one("path('M1e1 1e1 H 5e1')", "100%"), (P{50, 10}));
  EXPECT_EQ(one("path('M 10,10 L 60,10')", "100%"), (P{60, 10}));
  EXPECT_EQ(one("path(' M 10 10 H 50 ')", "100%"), (P{50, 10}));
  EXPECT_EQ(one("path('M 0 0 a 50 50 0 1150 0')", "100%"), (P{50, 0}));
  EXPECT_EQ(one("path('M 10 10 A5,5,0,1,0,20,10')", "100%"), (P{20, 10}));
  EXPECT_EQ(one("path('m 10 10 20 0')", "100%"), (P{30, 10}));
  EXPECT_EQ(one("path('M 10 10 H50 L 60 10 70 10')", "100%"), (P{70, 10}));
  EXPECT_EQ(one("path('M 10 10 h 10 20')", "100%"), (P{40, 10}));
  // After a close, the current point is the subpath's start; a second moveto starts a new subpath.
  EXPECT_EQ(one("path('M 10 10 H 50 z m 0 10 h 10')", "100%"), (P{20, 20}));
  EXPECT_EQ(one("path('M 10 10 M 20 20 H 50')", "100%"), (P{50, 20}));
}

// ---- curves: length by arc length ----

// A cubic, an elliptical arc (rotated, its radii scaled up to reach its end), and a quadratic followed by a smooth one
// whose control point is the reflection of the first's: each point is where the arc length is that share of the whole.
TEST(Motion, CurvesByArcLength) {
  P a = one("path('M 0 0 C 10 90 80 -30 100 40')", "30%"); // 139.299478 long
  EXPECT_NEAR(a[0], 18.324609294010, kTol);
  EXPECT_NEAR(a[1], 34.706970159489, kTol);
  P b = one("path('M 0 50 A 100 50 0 0 1 200 50')", "25%"); // 242.211206 long
  EXPECT_NEAR(b[0], 40.552810851594, kTol);
  EXPECT_NEAR(b[1], 9.794180451228, kTol);
  P c = one("path('M 10 10 A 60 30 30 0 1 90 60')", "60%"); // 98.340529 long
  EXPECT_NEAR(c[0], 64.344704831634, kTol);
  EXPECT_NEAR(c[1], 30.740814161732, kTol);
  P d = one("path('M 0 0 Q 30 60 60 0 T 120 0')", "70%"); // 177.473143 long
  EXPECT_NEAR(d[0], 81.553564329434, kTol);
  EXPECT_NEAR(d[1], -27.621924148767, kTol);
  // A symmetric cubic's middle is its middle parameter, exactly; a circular arc's length is r times its angle.
  EXPECT_EQ(one("path('M 0 0 C 0 100 100 100 100 0')", "50%"), (P{50, 75}));
  // S reflects the previous cubic's second control point: the two halves are the same curve turned half about (50, 0),
  // the same length, so half the path is where they meet.
  P s = one("path('M 0 0 C 0 50 50 50 50 0 S 100 -50 100 0')", "50%");
  EXPECT_NEAR(s[0], 50, kTol);
  EXPECT_NEAR(s[1], 0, kTol);
  P e = one("path('M 0 0 A 1 1 0 0 1 100 0')", "50%"); // radii scaled to 50: the half circle above, through (50, -50)
  EXPECT_NEAR(e[0], 50, 1e-9);
  EXPECT_NEAR(e[1], -50, 1e-9);
}

// An arc whose end is its start is omitted; one with a zero radius is a straight line.
TEST(Motion, ArcEdgeCases) {
  EXPECT_EQ(one("path('M 0 0 A 10 10 0 0 1 0 0 H 40')", "50%"), (P{20, 0}));
  EXPECT_EQ(one("path('M 0 0 A 0 10 0 0 1 40 0')", "50%"), (P{20, 0}));
}

// ---- direction: offset-rotate auto and reverse ----

// auto turns the box to the path's direction (at a boundary, the later segment's: 100px is the start of the vertical
// side, down); reverse adds a half turn; an angle after auto is added. The rotation is about the anchor (0 0 here), and
// the anchor is at the point.
TEST(Motion, RotateFollowsTheDirection) {
  auto rot = [](const std::string & rotate, const std::string & distance) {
    Page p("<div id=c><div id=b></div></div>",
        kBase + " #b{offset-path:path('M 0 0 H 100 V 100');offset-distance:" + distance + ";offset-rotate:" + rotate + "}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return matrix(l, p.el("#b"));
  };
  M a = rot("auto", "100px");
  EXPECT_NEAR(a[0], 0, 1e-12);
  EXPECT_NEAR(a[1], 1, 1e-12);
  EXPECT_NEAR(a[2], 100, 1e-12);
  EXPECT_NEAR(a[3], 0, 1e-12);
  M b = rot("reverse", "50px");
  EXPECT_NEAR(b[0], -1, 1e-12);
  EXPECT_NEAR(b[1], 0, 1e-12);
  M c = rot("auto 90deg", "50px"); // a quarter turn is exact
  EXPECT_EQ(c, (M{0, 1, 50, 0}));
  EXPECT_EQ(rot("auto -270deg", "50px"), (M{0, 1, 50, 0}));
  M d = rot("30deg", "150px"); // a fixed angle ignores the direction
  EXPECT_NEAR(d[0], std::cos(std::numbers::pi / 6), 1e-12);
  EXPECT_NEAR(d[1], std::sin(std::numbers::pi / 6), 1e-12);
  // At the very end, the end of the last segment of any length: down.
  M e = rot("auto", "100%");
  EXPECT_NEAR(e[1], 1, 1e-12);
  // A segment of no length after it is passed over, there too: still down, not the x axis a zero vector gives.
  Page p("<div id=c><div id=b></div></div>",
      kBase + " #b{offset-path:path('M 0 0 H 100 V 100 L 100 100');offset-distance:100%;offset-rotate:auto}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  M f = matrix(l, p.el("#b"));
  EXPECT_NEAR(f[0], 0, 1e-12);
  EXPECT_NEAR(f[1], 1, 1e-12);
}

// An arc's point and direction are the way it is drawn, whichever its sweep: half way along each half circle (and half
// ellipse) from (0, 0) to (100, 0), the one below (sweep 0) and the one above (sweep 1), is the point furthest from the
// chord, moving along +x.
TEST(Motion, AnArcWhicheverItsSweep) {
  struct K {
    const char * d;
    double y;
  } cases[] = {{"M 0 0 A 50 50 0 0 0 100 0", 50}, {"M 0 0 A 50 50 0 0 1 100 0", -50}, {"M 0 0 A 50 25 0 0 0 100 0", 25},
      {"M 0 0 A 50 25 0 0 1 100 0", -25}};
  for (const K & k : cases) {
    const char * d = k.d;
    Page p("<div id=c><div id=b></div></div>",
        kBase + " #b{offset-path:path('" + std::string(d) + "');offset-distance:50%;offset-rotate:auto}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    M m = matrix(l, p.el("#b"));
    EXPECT_NEAR(m[0], 1, 1e-9) << d; // the point is within 2^-13 px along the curve, the direction so within 2^-13 x
    EXPECT_NEAR(m[1], 0, 1e-5) << d; // the curvature, at most 1/50 here
    EXPECT_NEAR(m[2], 50, kTol) << d;
    EXPECT_NEAR(m[3], k.y, kTol) << d;
  }
  // Inside a piece of the measured arc, not at one's end: a quarter of the way along, each half ellipse is the other's
  // mirror image in the chord.
  auto at25 = [](const std::string & d) {
    Page p("<div id=c><div id=b></div></div>", kBase + " #b{offset-path:path('" + d + "');offset-distance:25%}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return at(l, p.el("#b"));
  };
  P below = at25("M 0 0 A 50 25 0 0 0 100 0"), above = at25("M 0 0 A 50 25 0 0 1 100 0");
  EXPECT_NEAR(below[0], above[0], 2 * kTol);
  EXPECT_NEAR(below[1], -above[1], 2 * kTol);
  EXPECT_GT(below[1], 10);
  // And a flat arc, measured in long pieces, so that its point is found by bisection over most of one.
  P flat_below = at25("M 0 0 A 5000 4000 0 0 0 100 0"), flat_above = at25("M 0 0 A 5000 4000 0 0 1 100 0");
  EXPECT_NEAR(flat_below[0], flat_above[0], 2 * kTol);
  EXPECT_NEAR(flat_below[1], -flat_above[1], 2 * kTol);
  EXPECT_NEAR(flat_below[0], 25, 0.01);
  EXPECT_GT(flat_below[1], 0.1);
}

// T reflects only a quadratic's control point, S only a cubic's: after the other, the control point is the current point
// and the curve is the straight line to its end, which it points along there.
TEST(Motion, ReflectionOnlyFromItsOwnKind) {
  for (const char * d : {"M 0 0 C 0 50 50 50 50 0 T 100 0", "M 0 0 Q 25 50 50 0 S 100 0 100 0"}) {
    Page p("<div id=c><div id=b></div></div>", kBase + " #b{offset-path:path('" + d + "');offset-distance:100%;offset-rotate:auto}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    M m = matrix(l, p.el("#b"));
    EXPECT_EQ(m[0], 1) << d;
    EXPECT_EQ(m[1], 0) << d;
  }
}

// The direction where the first derivative of a cubic is zero is its first derivative that is not: a control point on
// the start point gives the direction of the second (here straight down), not the x axis.
TEST(Motion, DirectionAtADegenerateEnd) {
  Page p("<div id=c><div id=b></div><div id=d></div></div>",
      kBase + " #b{offset-path:path('M 0 0 C 0 0 0 100 100 100');offset-rotate:auto}"
              " #d{offset-path:path('M 0 0 C 100 0 100 100 100 100');offset-distance:100%;offset-rotate:auto}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  M b = matrix(l, p.el("#b"));
  EXPECT_NEAR(b[0], 0, 1e-12);
  EXPECT_NEAR(b[1], 1, 1e-12);
  M d = matrix(l, p.el("#d")); // coming in to the end along the second derivative's opposite: straight down
  EXPECT_NEAR(d[0], 0, 1e-12);
  EXPECT_NEAR(d[1], 1, 1e-12);
}

// Through a cusp (the first derivative zero, the second not) the curve comes in along one direction and goes out along
// the opposite one; the direction "between" them is a quarter turn counter-clockwise on the screen from the outgoing
// one. This cubic runs out to x = 120 and back along the x axis, its cusp at the middle of its 240px.
TEST(Motion, DirectionThroughACusp) {
  auto rot = [](const std::string & distance) {
    Page p("<div id=c><div id=b></div></div>",
        kBase + " #b{offset-path:path('M 0 0 C 160 0 160 0 0 0');offset-distance:" + distance + ";offset-rotate:auto}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return matrix(l, p.el("#b"));
  };
  EXPECT_EQ(rot("50%"), (M{0, 1, 120, 0})); // going back is -x, and a quarter turn from it is +y
  M out = rot("25%"), back = rot("75%");
  EXPECT_EQ(out[0], 1);
  EXPECT_EQ(back[0], -1);
}

// A path of no length points along the x axis, and the box is at its point.
TEST(Motion, APathOfNoLength) {
  Page p("<div id=c><div id=b></div></div>",
      kBase + " #b{offset-path:path('M 30 40');offset-distance:50%;offset-rotate:auto 0deg}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(matrix(l, p.el("#b")), (M{1, 0, 30, 40}));
}

// ---- ray() ----

// A ray from the offset starting position, or the reference box's centre without one, at a bearing (0deg up,
// clockwise); its length from its size keyword against the reference box; contain shortens it by half the box's larger
// side; auto points along it.
TEST(Motion, Rays) {
  EXPECT_EQ(one("ray(90deg closest-side)", "100%"), (P{150, 50}));
  EXPECT_EQ(one("ray(90deg closest-side contain)", "100%"), (P{140, 50}));
  EXPECT_EQ(one("ray(90deg farthest-side)", "100%"), (P{200, 50}));
  P a = one("ray(180deg farthest-corner at 0 0)", "100%");
  EXPECT_NEAR(a[0], 0, 1e-9);
  EXPECT_NEAR(a[1], std::sqrt(50000.0), 1e-9);
  P b = one("ray(45deg sides)", "100%"); // leaves the box through its top at (150, 0)
  EXPECT_NEAR(b[0], 150, 1e-9);
  EXPECT_NEAR(b[1], 0, 1e-9);
  // Without contain the distance is not clamped; with it, it is.
  EXPECT_EQ(one("ray(90deg closest-side)", "200%"), (P{200, 50}));
  EXPECT_EQ(one("ray(90deg closest-side contain)", "200%"), (P{140, 50}));
  EXPECT_EQ(one("ray(90deg closest-side)", "-10px"), (P{90, 50}));
  EXPECT_EQ(one("ray(450deg closest-side)", "100%"), (P{150, 50})); // a bearing a whole turn on is the same, exactly
  EXPECT_EQ(one("ray(-90deg closest-side)", "100%"), (P{50, 50}));
  // From the edge a ray goes on to where it leaves the box, along an edge too; from outside, sides is zero long.
  EXPECT_EQ(one("ray(90deg sides at 0 50%)", "100%"), (P{200, 50}));
  EXPECT_EQ(one("ray(-90deg sides at 0 50%)", "100%"), (P{0, 50}));
  EXPECT_EQ(one("ray(90deg sides at 0 0)", "100%"), (P{200, 0}));
  EXPECT_EQ(one("ray(90deg sides at -10px 50%)", "100%"), (P{-10, 50}));
  // offset-position: a position in the reference box; auto, the box's own top-left (here the containing block's).
  EXPECT_EQ(one("ray(90deg closest-side)", "50px", "offset-position:20px 30px"), (P{70, 30}));
  EXPECT_EQ(one("ray(90deg closest-side)", "50px", "offset-position:auto"), (P{50, 0}));
}

// ray()'s direction with offset-rotate auto is its bearing less a quarter turn: 0deg points up.
TEST(Motion, ARaysDirection) {
  Page p("<div id=c><div id=b></div></div>", kBase + " #b{offset-path:ray(0deg);offset-rotate:auto}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  M m = matrix(l, p.el("#b"));
  EXPECT_NEAR(m[0], 0, 1e-12);
  EXPECT_NEAR(m[1], -1, 1e-12);
}

// ---- basic shapes and coord-box ----

// circle() starts at its rightmost point and runs clockwise; inset() at the left end of its top edge, right of the
// corner; polygon() at its first vertex. A missing at is the offset starting position, else the centre.
TEST(Motion, BasicShapes) {
  EXPECT_EQ(one("circle(50px at 100px 50px)", "0%"), (P{150, 50}));
  P a = one("circle(50px at 100px 50px)", "25%");
  EXPECT_NEAR(a[0], 100, 1e-9);
  EXPECT_NEAR(a[1], 100, 1e-9);
  EXPECT_EQ(one("circle()", "0%"), (P{150, 50})); // closest-side from the centre
  EXPECT_EQ(one("circle()", "0%", "offset-position:20px 30px"), (P{40, 30})); // closest-side from there: the left side
  EXPECT_EQ(one("ellipse()", "0%"), (P{200, 50}));
  P b = one("ellipse(farthest-side closest-side at 50px 50px)", "25%"); // 150 by 50 about (50, 50): its bottom
  EXPECT_NEAR(b[0], 50, kTol);
  EXPECT_NEAR(b[1], 100, kTol);
  EXPECT_EQ(one("inset(10px round 10px)", "0%"), (P{20, 10}));
  EXPECT_EQ(one("inset(10px)", "160px"), (P{170, 10})); // from (10, 10), along the 180px top edge
  EXPECT_EQ(one("inset(60px 0 60px 0)", "0%"), (P{0, 50})); // insets past the height are reduced to it, in proportion
  // Radii past a side are reduced by the corner-overlap rule: 150px on the 100px sides is a third, 50px.
  EXPECT_EQ(one("inset(0 round 150px)", "0%"), (P{50, 0}));
  // A corner with a radius of zero in one axis is square.
  EXPECT_EQ(one("inset(0 round 20px / 0px)", "0%"), (P{0, 0}));
  EXPECT_EQ(one("xywh(10px 20px 50px 30px)", "60px"), (P{60, 30}));
  EXPECT_EQ(one("polygon(0 0, 100px 0, 100px 100px)", "150px"), (P{100, 50}));
  EXPECT_EQ(one("polygon(0 0, 100px 0, 100px 100px)", "100%"), (P{0, 0}));
}

// polygon() with round: each vertex rounded by an arc of the radius tangent to both sides; the path starts where the
// first vertex's rounding ends (as inset() starts right of its corner), and the rounding is clamped to the sides.
TEST(Motion, ARoundedPolygon) {
  EXPECT_EQ(one("polygon(round 10px, 10px 10px, 110px 10px, 110px 110px, 10px 110px)", "0%"), (P{20, 10}));
  // A radius past half a side is clamped to it: this 20px square is rounded to a circle of 10px, from (10, 0).
  EXPECT_EQ(one("polygon(round 100px, 0 0, 20px 0, 20px 20px, 0 20px)", "0%"), (P{10, 0}));
  // The square's perimeter: four 80px sides and four quarter circles of radius 10.
  P a = one("polygon(round 10px, 10px 10px, 110px 10px, 110px 110px, 10px 110px)", "80px");
  EXPECT_NEAR(a[0], 100, 1e-9);
  EXPECT_NEAR(a[1], 10, 1e-9);
  // 80 + 15.703125px (a used length is in 1/64 px) is that far round the corner about (100, 20): 1.5703125 radians.
  P b = one("polygon(round 10px, 10px 10px, 110px 10px, 110px 110px, 10px 110px)", "95.703125px");
  EXPECT_NEAR(b[0], 100 + 10 * std::sin(1.5703125), kTol);
  EXPECT_NEAR(b[1], 20 - 10 * std::cos(1.5703125), kTol);
}

// shape(): from a position, to is in the reference box and by from the current point; hline and vline take a keyword;
// a curve's control point is in the reference box under to and from the start under by, or as its from says.
TEST(Motion, Shape) {
  EXPECT_EQ(one("shape(from 20px 20px, line to 120px 20px, vline by 40px)", "120px"), (P{120, 40}));
  EXPECT_EQ(one("shape(from 20px 20px, hline to right, vline to bottom)", "200px"), (P{200, 40}));
  EXPECT_EQ(one("shape(from 20px 20px, hline by 100px, close)", "150px"), (P{70, 20}));
  EXPECT_EQ(one("shape(from 20px 20px, curve to 120px 20px with 70px 120px)", "50%"), (P{70, 70}));
  EXPECT_EQ(one("shape(from 20px 20px, curve by 100px 0 with 50px 100px)", "50%"), (P{70, 70}));
  EXPECT_EQ(one("shape(from 20px 20px, curve to 120px 20px with 50px 100px from start)", "50%"), (P{70, 70}));
  for (const char * with : {"-50px -80px from end", "70px -60px from origin"}) { // both the control point (70, -60)
    P c = one(std::string("shape(from 20px 20px, curve to 120px 20px with ") + with + ")", "50%");
    EXPECT_NEAR(c[0], 70, kTol) << with;
    EXPECT_NEAR(c[1], -20, kTol) << with;
  }
  // arc: cw is the positive angle direction, up from left to right; one radius is of the reference box's
  // direction-agnostic size.
  P a = one("shape(from 0 50px, arc to 100px 50px of 50px cw)", "50%");
  EXPECT_NEAR(a[0], 50, 1e-9);
  EXPECT_NEAR(a[1], 0, 1e-9);
  P b = one("shape(from 0 50px, arc to 100px 50px of 50px)", "50%"); // ccw by default: down
  EXPECT_NEAR(b[0], 50, 1e-9);
  EXPECT_NEAR(b[1], 100, 1e-9);
}

// A coord-box alone is inset(0 round X) on that box of the containing block, X its border-radius: it starts at the left
// end of the top edge, right of the corner. The coord-box names the reference box of a shape or a path too.
TEST(Motion, CoordBoxes) {
  auto pos = [](const std::string & cb, const std::string & b) {
    Page p("<div id=c><div id=b></div></div>",
        "body{font:20px/1 Ahem} #c{width:200px;height:100px;" + cb + "} #b{width:20px;height:10px;offset-anchor:0 0;"
                                                                     "offset-rotate:0deg;transform-origin:0 0;" + b + "}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    return at(l, p.el("#b"));
  };
  // #b is at (15, 15) in #c, inside its 10px border and 5px padding; the translation is the point less that.
  const std::string box = "border:10px solid;padding:5px;border-radius:20px";
  EXPECT_EQ(pos(box, "offset-path:border-box"), (P{20 - 15, 0 - 15}));
  EXPECT_EQ(pos(box, "offset-path:padding-box"), (P{30 - 15, 10 - 15}));
  EXPECT_EQ(pos(box, "offset-path:content-box"), (P{35 - 15, 15 - 15}));
  EXPECT_EQ(pos(box, "offset-path:border-box;offset-distance:50%"), (P{230 - 20 - 15, 130 - 15}));
  EXPECT_EQ(pos(box, "offset-path:shape(from 0 0, hline to 9px) content-box"), (P{0, 0}));
  EXPECT_EQ(pos(box, "offset-path:shape(from 0 0, hline to 9px) padding-box"), (P{-5, -5}));
  EXPECT_EQ(pos(box, "offset-path:shape(from 0 0, hline to 9px)"), (P{-15, -15}));
  EXPECT_EQ(pos(box, "offset-path:shape(from 0 0, hline to 9px) fill-box"), (P{0, 0}));
  EXPECT_EQ(pos(box, "offset-path:shape(from 0 0, hline to 9px) view-box"), (P{-15, -15}));
  // A path() starts at the box's own place whatever box is named, as both pinned browsers have it.
  for (const char * named : {"", "content-box", "padding-box", "border-box"}) {
    EXPECT_EQ(pos(box, std::string("offset-path:path('M 3 4 H 9') ") + named), (P{3, 4})) << named;
  }
  // A percentage radius is of the box's width horizontally and its height vertically: 50% of 200 by 100 is an ellipse,
  // whose path starts at its top, (100, 0).
  EXPECT_EQ(pos("border-radius:50%", "offset-path:border-box"), (P{100, 0}));
  // No border-radius: the corners are square.
  EXPECT_EQ(pos("border:10px solid", "offset-path:border-box"), (P{-10, -10}));
  // offset-position: auto is the box's own top-left, where it is in its containing block.
  EXPECT_EQ(pos(box, "offset-path:ray(90deg closest-side);offset-position:auto"), (P{0, 0}));
  EXPECT_EQ(pos(box, "offset-path:ray(90deg closest-side);offset-position:auto;offset-distance:10px"), (P{10, 0}));
}

// ---- the transform ----

// The anchor (offset-anchor; auto is transform-origin) is put at the point and the box turned about it: translate(P -
// B), rotate, translate(-A), B the box's place in its containing block.
TEST(Motion, AnchorAndRotation) {
  EXPECT_EQ(one("path('M 50 50 H 150')", "0%", "offset-anchor:auto;transform-origin:50% 50%"), (P{40, 45}));
  EXPECT_EQ(one("path('M 50 50 H 150')", "0%", "offset-anchor:100% 100%"), (P{30, 40}));
  P a = one("path('M 50 50 H 150')", "0%", "offset-anchor:10px 5px;offset-rotate:90deg");
  EXPECT_NEAR(a[0], 55, 1e-12);
  EXPECT_NEAR(a[1], 40, 1e-12);
  // offset-anchor's percentages are of the transform reference box.
  EXPECT_EQ(one("path('M 50 50 H 150')", "0%", "offset-anchor:100% 100%;transform-box:content-box;padding:5px"), (P{25, 35}));
}

// CSS Transforms 2, 6: translate, rotate and scale, then the offset transform, then transform. With the origin at the
// top-left, translate moves 5px, the offset transform puts the box at (50, 50) turned a quarter, and transform's 7px is
// along the turned x axis, down.
TEST(Motion, BetweenScaleAndTransform) {
  P a = one("path('M 50 50 H 150')", "0%", "translate:5px 0;offset-rotate:90deg;transform:translateX(7px)");
  EXPECT_NEAR(a[0], 55, 1e-12);
  EXPECT_NEAR(a[1], 57, 1e-12);
  P b = one("path('M 50 50 H 150')", "0%", "scale:2;transform:translateX(7px)");
  EXPECT_NEAR(b[0], 100 + 14, 1e-12);
  EXPECT_NEAR(b[1], 100, 1e-12);
}

// CSS Viewport 1: the box's zoom multiplies its offset lengths and the numbers of its path() data.
TEST(Motion, Zoom) {
  EXPECT_EQ(one("path('M 10 10 H 50')", "20px", "zoom:2"), (P{60, 20}));
  EXPECT_EQ(one("path('M 10 10 H 50')", "100%", "zoom:2"), (P{100, 20}));
  EXPECT_EQ(one("circle(10px at 30px 20px)", "0%", "zoom:2"), (P{80, 40}));
}

// ---- where the box is placed from ----

// An atomic inline on a line has its block container as its containing block; its place there is B. A box in an
// anonymous block (beside a block sibling) has that anonymous box as its containing block, whose boxes are all its border
// box: here it starts 10px into #c, below #d.
TEST(Motion, ContainingBlocks) {
  Page p("<div id=c><span id=b></span></div><div id=e style='padding:10px'><div id=d></div>XX<span id=f></span></div>",
      "body{font:20px/1 Ahem} #c,#e{width:200px} #b,#f{display:inline-block;vertical-align:top;width:20px;height:10px;"
      "offset-anchor:0 0;offset-rotate:0deg;offset-path:shape(from 0 0, hline to 100px) border-box;offset-distance:50%} #d{height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(at(l, p.el("#b")), (P{50, 0}));
  // #f is 40px into the anonymous box (after XX), whose border box starts at (10, 20) in #e: the shape is from there.
  EXPECT_EQ(at(l, p.el("#f")), (P{50 - 40, 0}));
}

// An anonymous box has no element, so no border-radius: a coord-box alone on it is a square-cornered rectangle, though
// the element it is in is rounded.
TEST(Motion, AnAnonymousContainingBlockHasNoRadius) {
  Page p("<div id=e><div id=d></div>XX<span id=f></span></div>",
      "body{font:20px/1 Ahem} #e{width:200px;border-radius:30px} #f{display:inline-block;vertical-align:top;width:20px;"
      "height:10px;offset-anchor:0 0;offset-rotate:0deg;offset-path:border-box} #d{height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(at(l, p.el("#f")), (P{-40, 0})); // the anonymous box's top-left corner, 40px before #f
}

// The root's containing block is the initial containing block.
TEST(Motion, TheRoot) {
  Page p("", "html{width:100px;height:50px;offset-path:path('M 0 0 H 300');offset-distance:100%;offset-anchor:0 0;"
             "offset-rotate:0deg}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * root = glay_fragment_child(l.icb(), 0);
  const GLAY_FragmentTransform * t = glay_fragment_transform(root);
  ASSERT_NE(t, nullptr);
  EXPECT_EQ(t->m[12], 300);
  EXPECT_EQ(t->m[13], 0);
}

// The box's place on its path extends its containing block's scrollable overflow, as a transform does; its place in
// the flow is unchanged.
TEST(Motion, ExtendsTheScrollableOverflow) {
  Page p("<div id=c><div id=b></div><div id=d></div></div>",
      kBase + " #c{overflow:hidden} #b{offset-path:path('M 0 0 H 300 V 200');offset-distance:100%} #d{height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#c"))), (std::array<double, 4>{0, 0, 320, 210}));
}

// A box on a line is placed on its path through the line, whose overflow is found again with it there.
TEST(Motion, ABoxOnALineExtendsTheScrollableOverflow) {
  Page p("<div id=c><span id=b></span></div>",
      kBase + " #c{overflow:hidden} #b{display:inline-block;width:20px;height:10px;offset-anchor:0 0;offset-rotate:0deg;"
              "offset-path:path('M 0 0 H 300 V 200');offset-distance:100%}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // (from its own place, 6px down its line, where its bottom is on the baseline)
  EXPECT_EQ(area(l.find(p.el("#c"))), (std::array<double, 4>{0, 0, 320, 216}));
}

// Laid out again from the same context (and so from what it kept), the boxes are placed the same.
TEST(Motion, RelayoutPlacesTheSame) {
  Page p("<div id=c><div id=a></div><span id=b style='display:inline-block'></span></div>",
      kBase + " #a,#b{offset-path:path('M 0 0 C 10 90 80 -30 100 40');offset-distance:30%}");
  Context cx(p);
  Laid l1, l2;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l1));
  ASSERT_NO_FATAL_FAILURE(lay(cx, l2));
  EXPECT_EQ(matrix(l1, p.el("#a")), matrix(l2, p.el("#a")));
  EXPECT_EQ(matrix(l1, p.el("#b")), matrix(l2, p.el("#b")));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// ---- url() (Motion Path 1, 2.3: the referenced shape element's equivalent path) ----

// The shape's geometry is its own in the coordinate box's space, its percentages of that box, without the element's
// transforms or the svg's; a URL naming no shape, or one with no geometry, is path("M 0 0"), at the box's own place. `zoom` scales both alike.
TEST(Motion, AShapeElementsEquivalentPath) {
  const struct {
    const char * sheet;
    P at;
  } cases[] = {
      {"#b{offset-path:url(#p);offset-distance:50%}", {60, 30}},
      // 10% and 50% of the 200px coordinate box.
      {"#b{offset-path:url(#r)}", {20, 10}},
      {"#b{offset-path:url(#r) content-box}#c{padding:5px;border:solid 3px}", {20, 10}},
      {"#b{offset-path:url(#r) border-box}#c{padding:5px;border:solid 3px}", {13.6, 2}},
      // r of the box's diagonal over root two.
      {"#b{offset-path:url(#o)}", {65.81138830084187, 40}},
      {"#b{offset-path:url(#g);offset-distance:50%}", {0, 0}},
      {"#b{offset-path:url(#none) border-box}#c{padding:5px}", {0, 0}},
      {"#b{offset-path:url(#e) border-box}#c{padding:5px}", {0, 0}},
      {"#b{offset-path:url(#p)}#c{zoom:2}", {40, 60}},
      // Percentages are of the reference box in CSS px: the same 10% of 200px, used at twice the size.
      {"#b{offset-path:url(#r)}#c{zoom:2}", {40, 20}},
  };
  for (const auto & k : cases) {
    Page p("<div id=c><div id=b></div></div><svg width=0 height=0 viewBox='0 0 1 1'><g id=g></g><path id=e /><path id=p d='M 20 30 L 100 30'"
           " transform='translate(7)'/><rect id=r x='10%' y=10 width='50%' height=20 /><circle id=o cx=50 cy=40 r='10%'/></svg>",
        kBase + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    for (const std::string & f : cx.refused.features) {
      EXPECT_EQ(f.find("offset-path"), std::string::npos) << k.sheet << ": " << f;
    }
    P got = at(l, p.el("#b"));
    EXPECT_NEAR(got[0], k.at[0], 1.0 / 64) << k.sheet;
    EXPECT_NEAR(got[1], k.at[1], 1.0 / 64) << k.sheet;
  }
}

// The shape's geometry has no version: a context that read one asks again at every layout.
TEST(Motion, AShapeThatChangesMovesTheBox) {
  Page p("<div id=c><div id=b></div></div><svg width=0 height=0><path id=p d='M 20 30 L 100 30'/></svg>",
      kBase + " #b{offset-path:url(#p)}");
  Context cx(p);
  Laid l1;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l1));
  EXPECT_EQ(at(l1, p.el("#b")), (P{20, 30}));
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#p"), nullptr, nullptr, "d", "M 40 50 L 90 50", 15), GMARK_TREE_OK);
  p.sync();
  Laid l2;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l2));
  EXPECT_EQ(at(l2, p.el("#b")), (P{40, 50}));
}

// A <coord-box> alone follows the corner-shape of the containing block's corners (CSS Borders 4, the border contour path):
// the border box is 420 by 420, its radii 105. Along a bevel 273.63961 = 210 of the top side and 45 root 2 of the chord; in a
// notch 367 = 210 of the top side, the 105 down to (315, 105) and 52 back out. The box starts at (10, 10).
TEST(Motion, ACoordBoxFollowsItsCornerShape) {
  const std::pair<const char *, std::pair<double, P>> cases[] = {
      {"bevel", {273.63961, {350, 35}}}, {"notch", {367, {357, 95}}}, {"square", {420, {410, -10}}}};
  for (const auto & c : cases) {
    Page p("<div id=c><div id=b></div></div>",
        kBase + " #c{width:400px;height:400px;border:10px solid;border-radius:105px;corner-shape:" + c.first +
            "} #b{offset-path:border-box;offset-distance:" + std::to_string(c.second.first) + "px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    P got = at(l, p.el("#b"));
    EXPECT_NEAR(got[0], c.second.second[0], 0.01) << c.first;
    EXPECT_NEAR(got[1], c.second.second[1], 0.01) << c.first;
  }
}

// A styled tree without url_shape cannot say what a url() names.
TEST(Motion, AShapeWithoutUrlShapeIsRefused) {
  Page p("<div id=c><div id=b></div></div>", kBase + " #b{offset-path:url(#p);offset-distance:50%}");
  GLAY_StyledTree t = *p.t();
  t.url_shape = nullptr;
  p.tree = &t;
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  ASSERT_EQ(cx.refused.features.size(), 1u);
  EXPECT_EQ(cx.refused.features[0], "offset-path: url() in a styled tree without url_shape (-)");
  EXPECT_EQ(at(l, p.el("#b")), (P{0, 0}));
}
