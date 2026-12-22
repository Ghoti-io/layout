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


// The float area of `shape-outside` and `shape-margin` as geometry alone (shape_outside.c; CSS Shapes 1 and 2, CSS
// Borders 4's border contour path): the room it leaves beside a line. Values in px unless they say otherwise.

#include "../test_helpers.h"

#include "../../src/flow/exclusion.h"
#include "../../src/flow/shape_outside.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace {

struct Budget {
  long count = 0, fail_at = -1, live = 0;
  bool take() {
    return count++ != fail_at;
  }
  static void * m(void * c, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::malloc(n ? n : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * z(void * c, size_t n, size_t size) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * r(void * c, void * old, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::realloc(old, n ? n : 1) : nullptr;
    b->live += !old && q;
    return q;
  }
  static void f(void * c, void * q) {
    static_cast<Budget *>(c)->live -= q != nullptr;
    std::free(q);
  }
};

const GLAY_ShapeProps & props() {
  static const GLAY_ShapeProps p = [] {
    GLAY_ShapeProps out;
    GLAY_Error e{};
    EXPECT_EQ(glay__shape_props_init(&out, registry(), &e), GLAY_OK) << (e.message ? e.message : "");
    return out;
  }();
  return p;
}

// A box's sizes. The default: a 100 by 100 border box with nothing around it in horizontal-tb.
GLAY_ShapeBox box(double w = 100, double h = 100, GMARK_CSS_Writing_Mode mode = GMARK_CSS_WRITING_MODE_HORIZONTAL_TB) {
  GLAY_ShapeBox b{};
  b.width = U(w);
  b.height = U(h);
  b.margin_basis = U(400);
  b.flow.writing_mode = mode;
  return b;
}

void all(GLAY_Unit side[4], double v) {
  for (int k = 0; k < 4; k++) {
    side[k] = U(v);
  }
}

// The style `css` computes to on a div, and the contour of a box with it.
struct Shape {
  Page page;
  GMARK_CSS_Computed_Style * style = nullptr;
  GLAY_ShapeContour * contour = nullptr;
  GLAY_Result result = GLAY_ERR_INTERNAL;
  GLAY_Error error{};
  bool clamped = false;
  explicit Shape(const std::string & css, const GLAY_ShapeBox & b = box(), bool build = true) : page("<div id=t></div>", "#t{" + css + "}") {
    const GLAY_StyledTree * t = page.t();
    uint64_t version = 0;
    EXPECT_EQ(t->style(t->user, page.el("#t"), GLAY_PSEUDO_NONE, &style, &version, &error), GLAY_OK);
    if (build) {
      EXPECT_EQ(glay__shape_kind(&props(), style), GLAY_SHAPE_GEOMETRY) << css;
      make(b);
      EXPECT_EQ(result, GLAY_OK) << css << ": " << (error.message ? error.message : "");
    }
  }
  void make(const GLAY_ShapeBox & b, const GLAY_Allocator * a = glay_allocator_default()) {
    glay__shape_unref(contour);
    contour = nullptr;
    result = glay__shape_create(a, &props(), style, &b, &clamped, &contour, &error);
  }
  Shape(const Shape &) = delete;
  Shape & operator=(const Shape &) = delete;
  ~Shape() {
    glay__shape_unref(contour);
    gmark_css_computed_free(style);
  }
  GLAY_ShapeRoom ask(double from, double to) const {
    return glay__shape_room(contour, U(from), U(to));
  }
  // "left right", the room on the line-left and the line-right side, or "none".
  std::string room(double from, double to) const {
    if (!contour) {
      return "no contour";
    }
    GLAY_ShapeRoom r = ask(from, to);
    char out[80];
    std::snprintf(out, sizeof out, "%g %g", glay_unit_to_px(r.line_left), glay_unit_to_px(r.line_right));
    return r.any ? out : "none";
  }
};

// A length as the room rounds it: down to 1/64 px.
double down(double v) {
  return std::floor(v * 64 + 1e-4) / 64;
}

// As glay__shape_room() rounds them: the ends of the area, from the margin box's left edge, are lengths, rounded down. (Every
// width here is whole.)
std::string pair(double left, double right) {
  char out[80];
  std::snprintf(out, sizeof out, "%g %g", down(left), std::fabs(std::ceil(right * 64 - 1e-4) / 64)); // (no -0)
  return out;
}

const double kPi = 3.14159265358979323846, kRoot2 = std::sqrt(2.0), kRoot3 = std::sqrt(3.0);

} // namespace

TEST(ShapeOutside, WhatAComputedValueIs) {
  struct {
    const char * css;
    GLAY_ShapeKind kind;
  } cases[] = {{"", GLAY_SHAPE_NONE}, {"shape-outside:none", GLAY_SHAPE_NONE}, {"shape-outside:margin-box", GLAY_SHAPE_GEOMETRY},
      {"shape-outside:circle()", GLAY_SHAPE_GEOMETRY}, {"shape-outside:polygon(0 0,1px 1px) content-box", GLAY_SHAPE_GEOMETRY},
      {"shape-outside:padding-box inset(1px)", GLAY_SHAPE_GEOMETRY}, {"shape-outside:url(a.png)", GLAY_SHAPE_IMAGE},
      {"shape-outside:linear-gradient(red,blue)", GLAY_SHAPE_IMAGE}};
  for (const auto & c : cases) {
    Shape s(c.css, box(), false);
    EXPECT_EQ(glay__shape_kind(&props(), s.style), c.kind) << c.css;
  }
}

TEST(ShapeOutside, ACircleIsAsWideAsItsWidestInTheBand) {
  // Center (50, 50), radius 50. In the band 0 to 20 the circle is widest at 20: sqrt(50^2 - 30^2) = 40 each side of the
  // center, so 10 to 90. A band over the middle has all of it; one that starts where it ends has none.
  Shape s("shape-outside:circle(50%)");
  EXPECT_EQ(s.room(0, 20), "10 10");
  EXPECT_EQ(s.room(80, 100), "10 10");
  EXPECT_EQ(s.room(40, 60), "0 0");
  EXPECT_EQ(s.room(0, 100), "0 0");
  EXPECT_EQ(s.room(20, 20), "10 10");
  EXPECT_EQ(s.room(0, 10), "20 20"); // sqrt(2500 - 1600) = 30
  EXPECT_EQ(s.room(100, 120), "none");
  EXPECT_EQ(s.room(-10, 0), "none");
  // The rounding is outward: at 25, sqrt(2500 - 625) = 25 sqrt(3) = 43.3013, room 6.6987.
  EXPECT_EQ(s.room(0, 25), pair(50 - 25 * kRoot3, 50 - 25 * kRoot3));
}

TEST(ShapeOutside, AnEllipseAndAnOffCentreCircle) {
  // Radii 40 and 20 about (50, 30): at 18, 12 above the center, 40 sqrt(1 - 0.36) = 32: 18 to 82.
  Shape e("shape-outside:ellipse(40px 20px at 50px 30px)");
  EXPECT_EQ(e.room(0, 18), "18 18");
  EXPECT_EQ(e.room(0, 10), "none");
  // Radius 30 about (20, 50) runs from -10 to 50, and is clipped to the margin box at 0.
  Shape c("shape-outside:circle(30px at 20px 50px)");
  EXPECT_EQ(c.room(40, 60), "0 50");
  // At 26 (24 above): sqrt(900 - 576) = 18: 2 to 38.
  EXPECT_EQ(c.room(0, 26), "2 62");
}

TEST(ShapeOutside, APolygonsSlopesAndNotches) {
  // A right triangle (0,0) (100,0) (0,100): its right edge is x = 100 - y, furthest at the band's top.
  Shape t("shape-outside:polygon(0 0,100px 0,0 100px)");
  EXPECT_EQ(t.room(0, 20), "0 0");
  EXPECT_EQ(t.room(20, 40), "0 20");
  EXPECT_EQ(t.room(99, 120), "0 99");
  // A V, open at the top between two peaks: the notch between them is not room, for text goes on one side only.
  Shape v("shape-outside:polygon(10px 0,50px 80px,90px 0,70px 100px,30px 100px)");
  EXPECT_EQ(v.room(0, 10), "10 10");
  EXPECT_EQ(v.room(80, 100), pair(26, 26)); // the left edge from (10,0) to (30,100) is at 26 at 80
  // An hourglass is narrowest at 50; a band over it is as wide as its ends: at 40, 10 from the waist: half width 10.
  Shape h("shape-outside:polygon(0 0,100px 0,0 100px,100px 100px)");
  EXPECT_EQ(h.room(40, 60), "40 40");
  EXPECT_EQ(h.room(50, 50), "50 50");
  EXPECT_EQ(h.room(45, 60), "40 40");
}

TEST(ShapeOutside, BandsAreOpenAndPositionsHalfOpen) {
  // A 20 by 20 square from (30, 40): a line ending where it starts, or starting where it ends, is beside nothing.
  Shape s("shape-outside:inset(40px 50px 40px 30px)");
  EXPECT_EQ(s.room(20, 40), "none");
  EXPECT_EQ(s.room(60, 80), "none");
  EXPECT_EQ(s.room(20, 40.015625), "30 50");
  EXPECT_EQ(s.room(59.984375, 80), "30 50");
  EXPECT_EQ(s.room(40, 40), "30 50");
  EXPECT_EQ(s.room(60, 60), "none");
  EXPECT_EQ(s.room(59, 59), "30 50");
  EXPECT_EQ(s.room(50, 45), "30 50"); // a band turned over is its start
}

// Of a polygon a line of no height is beside the sides it crosses, and not those that only end at it: both pinned browsers.
TEST(ShapeOutside, ALineOfNoHeightBesideAPolygon) {
  Shape s("shape-outside:polygon(0 20px,100px 20px,100px 60px,60px 60px,60px 80px,0 80px)");
  EXPECT_EQ(s.room(20, 20), "none");
  EXPECT_EQ(s.room(30, 30), "0 0");
  EXPECT_EQ(s.room(60, 60), pair(0, 100)); // the side at 0 alone goes on past 60
  EXPECT_EQ(s.room(70, 70), "0 40");
  EXPECT_EQ(s.room(80, 80), "none");
  // Any height at all takes the whole band.
  EXPECT_EQ(s.room(60, 60.015625), "0 40");
  EXPECT_EQ(s.room(59.984375, 60), "0 0");
  // Grown by a margin it starts higher, by the same rule.
  Shape m("shape-outside:polygon(0 20px,100px 20px,100px 60px,60px 60px,60px 80px,0 80px);shape-margin:10px");
  EXPECT_EQ(m.room(10, 10), "none");
  EXPECT_EQ(m.room(20, 20), "0 0");
  EXPECT_EQ(m.room(60, 60), "0 0");
  // At the top margin edge nothing is beside a line of no height.
  EXPECT_EQ(Shape("shape-outside:circle(60px)").room(0, 0), "none");
}

// Insets of more than the box: the shape, of no size, stays where the top and left ones put it, in both pinned browsers.
TEST(ShapeOutside, InsetsOfMoreThanTheBox) {
  EXPECT_EQ(Shape("shape-outside:inset(0 80% 0 60%)").room(0, 100), "60 40");
  EXPECT_EQ(Shape("shape-outside:inset(0 80% 0 60%);shape-margin:10px").room(0, 100), "50 30");
  EXPECT_EQ(Shape("shape-outside:inset(75%)").room(0, 100), "none");
  Shape s("shape-outside:inset(75% round 10px);shape-margin:10px"); // a disc about (75, 75)
  EXPECT_EQ(s.room(0, 65), "none");
  EXPECT_EQ(s.room(70, 80), "65 15");
  EXPECT_EQ(s.room(85, 100), "none");
}

TEST(ShapeOutside, APathsCurves) {
  // The cubic (0,0) (100,0) (100,100) (0,100): x = 300 t(1-t) = 75 at t = 1/2, y = 100 (3t^2 - 2t^3). At t = 1/4,
  // x = 56.25 and y = 15.625; at t = 1/8, x = 32.8125 and y = 4.296875.
  Shape c("shape-outside:path('M0 0C100 0 100 100 0 100')");
  EXPECT_EQ(c.room(0, 15.625), "0 43.75");
  EXPECT_EQ(c.room(0, 4.296875), "0 67.1875");
  EXPECT_EQ(c.room(0, 100), "0 25");
  EXPECT_EQ(c.room(84.375, 100), "0 43.75");
  // A quadratic (0,0) (50,100) (100,0) reaches down to 50, at 50; at t = 1/4, (25, 37.5).
  Shape q("shape-outside:path('M0 0Q50 100 100 0Z')");
  EXPECT_EQ(q.room(37.5, 60), "25 25");
  EXPECT_EQ(q.room(50, 60), "none");
  // The same half disc drawn by path() and by shape(), left open: both are closed for it.
  Shape a("shape-outside:path('M50 0A50 50 0 0 1 50 100')");
  EXPECT_EQ(a.room(0, 20), "50 10");
  Shape b("shape-outside:shape(from 50px 0,arc to 50px 100px of 50px cw)");
  EXPECT_EQ(b.room(0, 20), "50 10");
}

TEST(ShapeOutside, OpenSubpathsAreClosedEach) {
  // Two open corners. Closed, the first is a triangle with the edge from (40,40) to (0,0), the second one with that from
  // (100,100) to (60,60): on the band 10 to 20 the first runs from 10 (at 10) to 40, and on 70 to 80 the second from 70.
  Shape s("shape-outside:path('M0 0H40V40M60 60H100V100')");
  EXPECT_EQ(s.room(10, 20), "10 60");
  EXPECT_EQ(s.room(70, 80), "70 0");
  // The right edge alone, without its closing edge, would begin at 40.
  EXPECT_EQ(s.room(39, 40), "39 60");
}

TEST(ShapeOutside, ShapesThatEncloseNothing) {
  // "The shape's edges are still used": a slanted and a vertical line are areas.
  Shape slant("shape-outside:polygon(10px 0,60px 50px)");
  EXPECT_EQ(slant.room(10, 20), "20 70");
  Shape upright("shape-outside:polygon(30px 0,30px 50px)");
  EXPECT_EQ(upright.room(10, 20), "30 70");
  // "If the shape is only a horizontal line, then it is an empty float area", and so is a point.
  for (const char * css : {"polygon(0 50px,100px 50px)", "polygon(50px 50px)", "circle(0)", "ellipse(40px 0)", "inset(50%)", "path('M5 5')",
           "path('M5 5Z')", "inset(50px 0 50px 0)"}) {
    Shape s(std::string("shape-outside:") + css);
    EXPECT_EQ(s.room(0, 100), "none") << css;
    EXPECT_EQ(s.room(50, 50), "none") << css;
  }
  // A horizontal line that is part of a shape with a block extent is an edge like the others.
  Shape t("shape-outside:path('M0 50H100M40 0V80')");
  EXPECT_EQ(t.room(40, 60), "0 0");
  EXPECT_EQ(t.room(0, 50), "40 60");
}

TEST(ShapeOutside, AMarginOfAPointAndALine) {
  // Radius 0 and a margin of 25: a disc of 25 about (50, 50). 15 above the center it is sqrt(625 - 225) = 20 either side.
  Shape p("shape-outside:circle(0);shape-margin:25px");
  EXPECT_EQ(p.room(0, 35), "30 30");
  EXPECT_EQ(p.room(40, 60), "25 25");
  EXPECT_EQ(p.room(0, 25), "none");
  EXPECT_EQ(p.room(75, 80), "none");
  // A horizontal line is no longer empty: from 20 to 60 at 50, with a margin of 10; 6 above it, sqrt(100 - 36) = 8.
  Shape l("shape-outside:polygon(20px 50px,60px 50px);shape-margin:10px");
  EXPECT_EQ(l.room(0, 44), "12 32");
  EXPECT_EQ(l.room(45, 55), "10 30");
  // A percentage is of the containing block's inline size, 400: 5% is 20.
  Shape q("shape-outside:polygon(50px 50px);shape-margin:5%");
  EXPECT_EQ(q.room(45, 55), "30 30");
}

TEST(ShapeOutside, AMarginRoundsCornersAndMovesSlopes) {
  // A 40 square from (30, 30) with a margin of 10. Beside it: 20 to 80. Over its top edge by 6 (at 24): 8 past its corners.
  Shape s("shape-outside:inset(30px);shape-margin:10px");
  EXPECT_EQ(s.room(40, 50), "20 20");
  EXPECT_EQ(s.room(0, 24), "22 22");
  EXPECT_EQ(s.room(0, 20), "none");
  EXPECT_EQ(s.room(29, 90), "20 20");
  // The slope x = 100 - y moved by 10 along its normal is x = 100 - y + 10 sqrt(2). On the band 60 to 80 it is furthest
  // at 60: 40 + 14.1421.
  Shape t("shape-outside:polygon(0 0,100px 0,0 100px);shape-margin:10px");
  EXPECT_EQ(t.room(60, 80), pair(0, 60 - 10 * kRoot2));
  // A circle of 30 with a margin of 20 is a circle of 50.
  Shape c("shape-outside:circle(30px);shape-margin:20px");
  EXPECT_EQ(c.room(0, 20), "10 10");
  EXPECT_EQ(c.room(0, 25), pair(50 - 25 * kRoot3, 50 - 25 * kRoot3));
  // And an ellipse arc drawn by path() is held to the same: the half disc of 30 with a margin of 20.
  Shape a("shape-outside:path('M50 20A30 30 0 0 1 50 80Z');shape-margin:20px");
  EXPECT_EQ(a.room(0, 20), pair(30, 10)); // its flat side moves by 20: 30 at 20, where its corner is
}

TEST(ShapeOutside, AMarginInANotch) {
  // Between two teeth, from 0 to 20 and from 60 to 80 in the block direction and 80 wide, a margin of 15 leaves the
  // bar joining them (20 wide) with its own 15 where neither tooth's comes: from 35 to 45. Elsewhere the teeth reach in.
  Shape s("shape-outside:polygon(0 0,80px 0,80px 20px,20px 20px,20px 60px,80px 60px,80px 80px,0 80px);shape-margin:15px");
  EXPECT_EQ(s.room(35, 45), "0 65");
  EXPECT_EQ(s.room(29, 45), "0 8"); // 9 below the upper tooth: 80 + sqrt(225 - 81) = 92
  EXPECT_EQ(s.room(0, 20), "0 5");
}

TEST(ShapeOutside, ClippedToTheMarginBox) {
  // A square past every side covers the box; its outline never comes inside.
  Shape s("shape-outside:inset(-50px)");
  EXPECT_EQ(s.room(0, 100), "0 0");
  EXPECT_EQ(s.room(40, 40), "0 0");
  EXPECT_EQ(s.room(100, 120), "none");
  EXPECT_EQ(s.room(100, 100), "none");
  EXPECT_EQ(s.room(-20, 0), "none");
  // One wholly line-right of the box, or line-left of it, reaches the edge on its side, as in both pinned browsers: content
  // after a left float keeps out of the whole box beside the one, and content before a right float beside the other.
  EXPECT_EQ(Shape("shape-outside:inset(0 -80px 0 120px)").room(0, 100), "100 0");
  EXPECT_EQ(Shape("shape-outside:inset(0 120px 0 -80px)").room(0, 100), "0 100");
  EXPECT_EQ(Shape("shape-outside:inset(20px -80px 20px 120px)").room(0, 20), "none");
  // But its margin may come in: 20 from the edge, 30 wide.
  EXPECT_EQ(Shape("shape-outside:inset(0 -80px 0 120px);shape-margin:30px").room(40, 60), "90 0");
  EXPECT_EQ(Shape("shape-outside:inset(0 120px 0 -80px);shape-margin:30px").room(40, 60), "0 90");
  // A ring around the box covers it by either fill rule.
  const char * ring = "'M-50 -50H150V150H-50ZM-20 -20H120V120H-20Z'";
  EXPECT_EQ(Shape(std::string("shape-outside:path(") + ring + ")").room(0, 100), "0 0");
  EXPECT_EQ(Shape(std::string("shape-outside:path(evenodd,") + ring + ")").room(0, 100), "0 0");
  // A wedge entering from the right with its tip at (60, 50): its upper edge is x = 160 - 2y, at 80 at 40.
  EXPECT_EQ(Shape("shape-outside:polygon(60px 50px,160px 0,160px 100px)").room(0, 40), "80 0");
}

TEST(ShapeOutside, NegativeMarginsClipToo) {
  // The margin box of a 100 square with a margin-right of -40 is 60 wide; one of -100 leaves no width, -120 no box.
  GLAY_ShapeBox b = box();
  b.margin[GMARK_CSS_SIDE_RIGHT] = U(-40);
  Shape s("shape-outside:circle(50px at 50px 50px)", b);
  EXPECT_EQ(s.room(0, 20), "10 0");
  b.margin[GMARK_CSS_SIDE_RIGHT] = U(-120);
  s.make(b);
  ASSERT_EQ(s.result, GLAY_OK);
  EXPECT_EQ(s.room(0, 20), "none");
  EXPECT_EQ(glay_unit_to_px(s.ask(0, 20).line_left), 0);
}

TEST(ShapeOutside, TheReferenceBox) {
  // Margins 10, borders 4, paddings 6 around a border box of 100: the margin box is 120, and in its coordinates the
  // border box starts at 10, the half-border box at 12, the padding box at 14 and the content box at 20.
  GLAY_ShapeBox b = box();
  all(b.margin, 10);
  all(b.border, 4);
  all(b.padding, 6);
  struct {
    const char * box;
    double at;
  } boxes[] = {{"", 0}, {" margin-box", 0}, {" border-box", 10}, {" half-border-box", 12}, {" padding-box", 14}, {" content-box", 20}};
  for (const auto & c : boxes) {
    SCOPED_TRACE(c.box);
    Shape f(std::string("shape-outside:inset(0)") + c.box, b);
    EXPECT_EQ(f.room(50, 60), pair(c.at, c.at));
    if (c.at > 0) {
      EXPECT_EQ(f.room(0, c.at), "none");
    }
    if (*c.box) {
      Shape v(std::string("shape-outside:") + c.box, b);
      EXPECT_EQ(v.room(50, 60), pair(c.at, c.at));
      if (c.at > 0) {
        EXPECT_EQ(v.room(0, c.at), "none");
      }
      EXPECT_EQ(v.room(c.at, c.at), c.at > 0 ? pair(c.at, c.at) : "none"); // "below the top margin edge"
      EXPECT_EQ(v.room(120 - c.at, 120), "none");
    }
  }
}

TEST(ShapeOutside, ABoxesRoundedCorners) {
  // A radius of 50 on a 100 square is the circle of the first test, by any of its boxes that is the border box.
  EXPECT_EQ(Shape("shape-outside:border-box;border-radius:50%").room(0, 20), "10 10");
  EXPECT_EQ(Shape("shape-outside:margin-box;border-radius:50px").room(0, 20), "10 10");
  // Only the top right, 40 by 20: 8 down it is 12 above its center: 40 sqrt(1 - .36) = 32, 8 short of the edge.
  EXPECT_EQ(Shape("shape-outside:border-box;border-top-right-radius:40px 20px").room(0, 8), "0 8");
  EXPECT_EQ(Shape("shape-outside:border-box;border-bottom-left-radius:40px 20px").room(92, 100), "8 0");
  // Radii of 100 and 100 on one side of 100 are halved, and all the others with them.
  EXPECT_EQ(Shape("shape-outside:border-box;border-radius:100px 100px 0 0").room(0, 20), "10 10");
  // The padding box inside a border of 20 has radii of 50 - 20 = 30 about the same centers: at 26, 24 above the center,
  // sqrt(900 - 576) = 18.
  GLAY_ShapeBox b = box();
  all(b.border, 20);
  EXPECT_EQ(Shape("shape-outside:padding-box;border-radius:50px", b).room(0, 26), "32 32");
  // The margin box outside a margin of 30: 50 > 30, so 80 about the same center, (80, 80): at 16, 64 above: 48.
  GLAY_ShapeBox m = box();
  all(m.margin, 30);
  EXPECT_EQ(Shape("shape-outside:margin-box;border-radius:50px", m).room(0, 16), "32 32");
  // A radius of 10 under an outset of 30: coverage 2 * 10 / 100 = 0.2 and ratio 1/3, so the outset counts for
  // 1 - (2/3)^3 (1 - 0.008) = 0.706074: the radius is 10 + 30 * 0.706074 = 31.18222. 10 down it is 21.18222 above its
  // center: sqrt(31.18222^2 - 21.18222^2) = sqrt(523.6444) = 22.88328, 8.29894 short.
  Shape a("shape-outside:margin-box;border-radius:10px", m);
  EXPECT_EQ(a.room(0, 10), pair(8.29894, 8.29894));
  // An inset past the radius leaves a square corner.
  GLAY_ShapeBox w = box();
  all(w.border, 20);
  EXPECT_EQ(Shape("shape-outside:padding-box;border-radius:15px", w).room(0, 21), "20 20");
}

TEST(ShapeOutside, ABoxesCornerShapes) {
  auto css = [](const char * shape, const char * box = "border-box") {
    return std::string("shape-outside:") + box + ";border-radius:40px;corner-shape:" + shape;
  };
  // 10 down a corner of 40, how far the edge is from the side (the band ends there, and every corner widens downward).
  EXPECT_EQ(Shape(css("bevel")).room(0, 10), "30 30");                                              // x + y = 40
  EXPECT_EQ(Shape(css("scoop")).room(0, 10), pair(std::sqrt(1500.0), std::sqrt(1500.0)));           // x^2 + y^2 = 40^2
  EXPECT_EQ(Shape(css("notch")).room(0, 10), "40 40");
  EXPECT_EQ(Shape(css("notch")).room(0, 41), "0 0");
  EXPECT_EQ(Shape(css("square")).room(0, 10), "0 0");
  // squircle, n = 4: ((40 - x) / 40)^4 + (30 / 40)^4 = 1.
  double sq = 40 - 40 * std::pow(1 - std::pow(0.75, 4), 0.25);
  EXPECT_EQ(Shape(css("squircle")).room(0, 10), pair(sq, sq));
  // superellipse(-2): (x / 40)^4 + (y / 40)^4 = 1 about the corner itself.
  double cs = 40 * std::pow(1 - std::pow(0.25, 4), 0.25);
  EXPECT_EQ(Shape(css("superellipse(-2)")).room(0, 10), pair(cs, cs));
  // Between a bevel and a scoop (superellipse(-0.5)) the curve goes through the half corner h = 1 - 0.5^(1/2^0.5),
  // 40 (1 - h) from both edges.
  double half = 40 * std::pow(0.5, 1 / kRoot2);
  Shape between(css("superellipse(-0.5)"));
  GLAY_ShapeRoom r = between.ask(0, half);
  EXPECT_NEAR(glay_unit_to_px(r.line_left), half, 0.04);
  EXPECT_NEAR(glay_unit_to_px(between.ask(half, half).line_left), half, 0.04);
}

TEST(ShapeOutside, InsetCornerShapes) {
  // A border of 5 all round keeps its width beside each corner. In the margin box's coordinates (the border box's here):
  GLAY_ShapeBox b = box();
  all(b.border, 5);
  auto css = [](const char * shape) {
    return std::string("shape-outside:padding-box;border-radius:40px;corner-shape:") + shape;
  };
  // The bevel x + y = 40 moved in by 5 along its normal: x + y = 40 + 5 sqrt(2); at 10: 30 + 7.0711.
  EXPECT_EQ(Shape(css("bevel"), b).room(0, 10), pair(30 + 5 * kRoot2, 30 + 5 * kRoot2));
  // The scoop's radius grows to 45 about the border box's corner.
  EXPECT_EQ(Shape(css("scoop"), b).room(0, 10), pair(std::sqrt(2025.0 - 100), std::sqrt(2025.0 - 100)));
  // The notch's sides move by 5: its corner is at (45, 45).
  EXPECT_EQ(Shape(css("notch"), b).room(0, 44), "45 45");
  EXPECT_EQ(Shape(css("notch"), b).room(0, 46), "5 5");
  // Outward, a bevel under a margin of 10: x + y = 40 - 10 sqrt(2) from the border box's corner, which is at (10, 10) of
  // the margin box: x + y = 60 - 14.1421 there; at 8, 37.8579.
  GLAY_ShapeBox m = box();
  all(m.margin, 10);
  double out = 60 - 10 * kRoot2 - 8;
  EXPECT_EQ(Shape("shape-outside:margin-box;border-radius:40px;corner-shape:bevel", m).room(0, 8), pair(out, out));
}

TEST(ShapeOutside, OppositeConcaveCornersAreScaledApart) {
  // Two notches of 80 at opposite corners of a 100 square would cross; the largest that do not are 50, where their corners
  // meet. Beside the first, the box runs from 50.
  Shape s("shape-outside:border-box;border-radius:80px 0;corner-shape:notch");
  EXPECT_NEAR(glay_unit_to_px(s.ask(10, 20).line_left), 50, 0.02);
  EXPECT_EQ(glay_unit_to_px(s.ask(10, 20).line_right), 0);
  EXPECT_NEAR(glay_unit_to_px(s.ask(80, 90).line_right), 50, 0.02);
  EXPECT_EQ(glay_unit_to_px(s.ask(80, 90).line_left), 0);
}

TEST(ShapeOutside, CutsThatOverlapInsideAThickBorder) {
  // Notches of 45 with a border of 20: each padding corner is cut to 65 of 100, past the middle, so two cuts side by side
  // take every part of the padding box (20 to 80) and nothing is left.
  GLAY_ShapeBox b = box();
  all(b.border, 20);
  EXPECT_EQ(Shape("shape-outside:padding-box;border-radius:45px;corner-shape:notch", b).room(0, 100), "none");
  // Only the top two: from 65 down the whole padding box is left.
  Shape top("shape-outside:padding-box;border-radius:45px 45px 0 0;corner-shape:notch", b);
  EXPECT_EQ(top.room(0, 65), "none");
  EXPECT_EQ(top.room(60, 70), "20 20");
  // Bevels of 48 under a border of 10: x + y = 48 + 10 sqrt(2) = 62.1421 from either side meet at 50, at 12.1421.
  GLAY_ShapeBox t = box();
  all(t.border, 10);
  Shape bevel("shape-outside:padding-box;border-radius:48px;corner-shape:bevel", t);
  EXPECT_EQ(bevel.room(0, 12), "none");
  EXPECT_EQ(bevel.room(0, 20), pair(28 + 10 * kRoot2, 28 + 10 * kRoot2));
}

TEST(ShapeOutside, FourWritingModes) {
  // The triangle (0,0) (100,0) (0,50) of a box 100 wide and 50 high: x from 0 to 100 - 2y.
  const char * css = "shape-outside:polygon(0 0,100px 0,0 50px)";
  // Lines run right, blocks down: at 10 to 20 it is from 0 to 80.
  EXPECT_EQ(Shape(css, box(100, 50)).room(10, 20), "0 20");
  // Blocks go left from the right edge, lines down from the top: x from 80 to 90 is y from 0 to 10.
  EXPECT_EQ(Shape(css, box(100, 50, GMARK_CSS_WRITING_MODE_VERTICAL_RL)).room(10, 20), "0 40");
  EXPECT_EQ(Shape(css, box(100, 50, GMARK_CSS_WRITING_MODE_SIDEWAYS_RL)).room(10, 20), "0 40");
  // Blocks go right, lines down: x from 10 to 20 is y from 0 to 45.
  EXPECT_EQ(Shape(css, box(100, 50, GMARK_CSS_WRITING_MODE_VERTICAL_LR)).room(10, 20), "0 5");
  // Blocks go right, lines up from the bottom: the same, seen from the other end.
  EXPECT_EQ(Shape(css, box(100, 50, GMARK_CSS_WRITING_MODE_SIDEWAYS_LR)).room(10, 20), "5 0");
  // The direction does not change which side is line-left.
  GLAY_ShapeBox rtl = box(100, 50);
  rtl.flow.direction = GMARK_CSS_DIRECTION_RTL;
  EXPECT_EQ(Shape(css, rtl).room(10, 20), "0 20");
  GLAY_ShapeBox up = box(100, 50, GMARK_CSS_WRITING_MODE_SIDEWAYS_LR);
  up.flow.direction = GMARK_CSS_DIRECTION_RTL;
  EXPECT_EQ(Shape(css, up).room(10, 20), "5 0");
}

TEST(ShapeOutside, ZoomScalesLengths) {
  // zoom: 2 doubles the shape's px; the box's used sizes are given doubled already.
  Shape s("zoom:2;shape-outside:circle(25px at 25px 25px);shape-margin:5px");
  EXPECT_EQ(s.room(40, 60), "0 0");
  EXPECT_EQ(s.room(0, 2), pair(50 - std::sqrt(3600.0 - 48 * 48), 50 - std::sqrt(3600.0 - 48 * 48)));
  Shape p("zoom:2;shape-outside:path('M10 10H30V30H10Z')");
  EXPECT_EQ(p.room(30, 40), "20 40");
}

// ---- a second model: the outline sampled densely ----

namespace {

struct P {
  double x, y;
};

// An outline as points close together, drawn in the test's own way, and the CSS that draws it.
struct Drawn {
  std::string d;                    // the path data
  std::vector<std::vector<P>> subs; // each closed
  double step = 0;                  // the furthest apart two neighbours are
};

std::string num(double v) {
  char out[40];
  std::snprintf(out, sizeof out, " %.9f", v);
  return out;
}

void walk(Drawn & o, const P & p) {
  std::vector<P> & sub = o.subs.back();
  if (!sub.empty()) {
    o.step = std::max(o.step, std::hypot(p.x - sub.back().x, p.y - sub.back().y));
  }
  sub.push_back(p);
}

void line(Drawn & o, P to) {
  P from = o.subs.back().back();
  int n = static_cast<int>(std::hypot(to.x - from.x, to.y - from.y) / 0.05) + 1;
  for (int k = 1; k <= n; k++) {
    double t = static_cast<double>(k) / n;
    walk(o, {from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t});
  }
}

Drawn draw(std::mt19937 & g) {
  auto in = [&](double lo, double hi) {
    return std::floor((lo + (hi - lo) * (g() / 4294967296.0)) * 256) / 256;
  };
  Drawn o;
  int subs = 1 + static_cast<int>(g() % 2);
  for (int s = 0; s < subs; s++) {
    // Mostly inside the box, sometimes far past its sides.
    double lo = g() % 3 == 0 ? -80 : 5, hi = g() % 3 == 0 ? 180 : 95;
    P start{in(lo, hi), in(lo, hi)}, at = start;
    o.subs.emplace_back();
    o.subs.back().push_back(start);
    o.d += "M" + num(start.x) + num(start.y);
    int n = 1 + static_cast<int>(g() % 5);
    for (int k = 0; k < n; k++) {
      switch (g() % 3) {
      case 0: {
        P to{in(lo, hi), in(lo, hi)};
        line(o, to);
        o.d += "L" + num(to.x) + num(to.y);
        at = to;
        break;
      }
      case 1: {
        P a{in(lo, hi), in(lo, hi)}, b{in(lo, hi), in(lo, hi)}, to{in(lo, hi), in(lo, hi)};
        for (int i = 1; i <= 6000; i++) {
          double t = i / 6000.0, u = 1 - t;
          walk(o, {u * u * u * at.x + 3 * u * u * t * a.x + 3 * u * t * t * b.x + t * t * t * to.x,
                      u * u * u * at.y + 3 * u * u * t * a.y + 3 * u * t * t * b.y + t * t * t * to.y});
        }
        o.d += "C" + num(a.x) + num(a.y) + num(b.x) + num(b.y) + num(to.x) + num(to.y);
        at = to;
        break;
      }
      default: {
        // An arc from its own center form: the ellipse with radii rx and ry turned by phi, from t0 through dt.
        double rx = in(3, 45), ry = in(3, 45), phi = in(0, 180), t0 = in(0, 6), dt = in(0.3, 5.9) * (g() % 2 ? 1 : -1);
        double c = std::cos(phi * kPi / 180), si = std::sin(phi * kPi / 180);
        auto off = [&](double t) {
          return P{rx * c * std::cos(t) - ry * si * std::sin(t), rx * si * std::cos(t) + ry * c * std::sin(t)};
        };
        P begin = off(t0), to{};
        for (int i = 1; i <= 6000; i++) {
          P q = off(t0 + dt * i / 6000);
          to = {at.x + q.x - begin.x, at.y + q.y - begin.y};
          walk(o, to);
        }
        o.d += "A" + num(rx) + num(ry) + num(phi) + (std::fabs(dt) > kPi ? " 1" : " 0") + (dt > 0 ? " 1" : " 0") + num(to.x) + num(to.y);
        at = to;
        break;
      }
      }
    }
    line(o, start);
    if (g() % 2) {
      o.d += "Z";
    }
  }
  return o;
}

struct Extent {
  bool any = false;
  double left = 0, right = 0;
};

// How far the sampled area reaches over the band, clipped to the margin box w by h (line-relative coordinates). `slack` widens the band, the
// margin and the reach by that much: what the samples may miss.
Extent sampled(const std::vector<std::vector<P>> & subs, double w, double h, double from, double to, double m, double slack) {
  Extent e;
  double a = std::max(from, 0.0) - slack, b = std::min(to, h) + slack, r = m + slack;
  double lo = 1e300, hi = -1e300;
  auto cover = [&](double x0, double x1) {
    lo = std::min(lo, x0);
    hi = std::max(hi, x1);
  };
  for (const auto & sub : subs) {
    for (const P & p : sub) {
      double d = p.y < a ? a - p.y : p.y > b ? p.y - b : 0;
      if (r > 0 ? d < r : d == 0 && p.y > a && p.y < b) {
        double reach = r > 0 ? std::sqrt(r * r - d * d) : 0;
        cover(p.x - reach, p.x + reach);
      }
    }
  }
  e.any = lo <= hi;
  e.left = std::clamp(lo, 0.0, w);
  e.right = std::clamp(hi, 0.0, w);
  return e;
}

} // namespace

TEST(ShapeOutside, RandomOutlinesAgainstDenseSamples) {
  // Every point of the outline is within a sample step of a sample. So the true reach is at least that of the samples,
  // and at most that of the samples with the band, the margin and the reach all grown by the step. The answer must lie
  // between, but for its rounding outward to 1/64 px (and 10^-6 for the digits of the path data).
  static const GMARK_CSS_Writing_Mode modes[] = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_WRITING_MODE_VERTICAL_RL,
      GMARK_CSS_WRITING_MODE_VERTICAL_LR, GMARK_CSS_WRITING_MODE_SIDEWAYS_LR};
  std::mt19937 g(20261221);
  int bands = 0, held = 0, clipped = 0;
  double widest = 0;
  size_t steps = 0;
  for (int round = 0; round < 240; round++) {
    Drawn o = draw(g);
    int mode = static_cast<int>(g() % 4);
    double margin = g() % 2 ? 0 : (g() % 256) / 8.0;
    bool even_odd = g() % 2;
    const double W = 100, H = 90;
    std::string css = std::string("shape-outside:path(") + (even_odd ? "evenodd," : "") + "'" + o.d + "');shape-margin:" + num(margin) + "px";
    SCOPED_TRACE(css + " mode " + std::to_string(mode));
    Shape s(css, box(W, H, modes[mode]));
    ASSERT_EQ(s.result, GLAY_OK);
    double w = mode == 0 ? W : H, h = mode == 0 ? H : W;
    for (auto & sub : o.subs) {
      for (P & p : sub) {
        p = mode == 0 ? p : mode == 1 ? P{p.y, W - p.x} : mode == 2 ? P{p.y, p.x} : P{H - p.y, p.x};
      }
    }
    for (int k = 0; k < 12; k++) {
      double from = std::floor((g() % 1000) / 1000.0 * (h + 10) * 64) / 64 - 5, to = from + (1 + g() % 1600) / 64.0;
      Extent least = sampled(o.subs, w, h, from, to, margin, 0);
      Extent most = sampled(o.subs, w, h, from, to, margin, o.step + 1e-6);
      GLAY_ShapeRoom r = s.ask(from, to);
      double left = glay_unit_to_px(r.line_left), right = w - glay_unit_to_px(r.line_right);
      SCOPED_TRACE("band " + num(from) + num(to));
      bands++;
      steps = std::max(steps, r.steps);
      if (to <= 0 || from >= h) {
        ASSERT_FALSE(r.any);
        continue;
      }
      if (least.any) {
        ASSERT_TRUE(r.any);
        ASSERT_LE(left, least.left + 1e-5);
        ASSERT_GE(right, least.right - 1.0 / 64 - 1e-5); // (the box is a unit narrower where its width is not whole)
      }
      if (r.any) {
        ASSERT_TRUE(most.any);
        ASSERT_GE(left, most.left - 1.0 / 64 - 1e-5);
        ASSERT_LE(right, most.right + 1.0 / 64 + 1e-5);
        held++;
        clipped += left == 0 || right == w;
        if (least.any) {
          widest = std::max(widest, std::max(least.left - left, right - least.right));
        }
      }
    }
  }
  // The population: most bands meet the shape, many of them where it is clipped, and many where it is not.
  EXPECT_EQ(bands, 2880);
  EXPECT_GT(held, 1500);
  EXPECT_GT(clipped, 300);
  EXPECT_GT(held - clipped, 300);
  RecordProperty("held", held);
  RecordProperty("clipped", clipped);
  RecordProperty("steps", static_cast<int>(steps));
}

TEST(ShapeOutside, RandomCornersAgainstTheirEquations) {
  // Without insets a corner of radii (a, b) and parameter K takes away, for n = 2^|K| and distances x and y from the
  // box's sides: (1 - x/a)^n + (1 - y/b)^n > 1 where K >= 0, (x/a)^n + (y/b)^n < 1 where K <= -1. The room beside a band
  // is the least over its rows.
  static const char * const names[] = {"top-left", "top-right", "bottom-right", "bottom-left"};
  std::mt19937 g(7);
  for (int round = 0; round < 150; round++) {
    const double W = 120, H = 90;
    double rx[4], ry[4], k[4];
    std::string css = "shape-outside:border-box";
    for (int c = 0; c < 4; c++) {
      rx[c] = 1 + g() % 58;
      ry[c] = 1 + g() % 43; // two never overlap: no scaling
      k[c] = g() % 2 ? (g() % 65) / 16.0 : -1 - (g() % 49) / 16.0;
      css += std::string(";border-") + names[c] + "-radius:" + num(rx[c]) + "px" + num(ry[c]) + "px;corner-" + names[c] + "-shape:superellipse(" + num(k[c]) + ")";
    }
    SCOPED_TRACE(css);
    Shape s(css, box(W, H));
    auto cut = [&](int c, double y) {
      double n = std::pow(2, std::fabs(k[c])), v = y / ry[c];
      if (v >= 1) {
        return 0.0;
      }
      return k[c] >= 0 ? rx[c] * (1 - std::pow(1 - std::pow(1 - v, n), 1 / n)) : rx[c] * std::pow(1 - std::pow(v, n), 1 / n);
    };
    for (int b = 0; b < 12; b++) {
      double from = (g() % (90 * 64)) / 64.0, to = std::min(H, from + (1 + g() % 640) / 64.0), left = 1e9, right = 1e9;
      if (!(to > from)) {
        continue;
      }
      for (int row = 0; row <= 400; row++) {
        double y = from + (to - from) * row / 400;
        left = std::min(left, std::max(cut(0, y), cut(3, H - y)));
        right = std::min(right, std::max(cut(1, y), cut(2, H - y)));
      }
      GLAY_ShapeRoom r = s.ask(from, to);
      SCOPED_TRACE("band " + num(from) + num(to));
      ASSERT_TRUE(r.any);
      // A notch's flat side makes the reach jump within a row's distance of the band's end; elsewhere it is the rows'.
      ASSERT_LE(glay_unit_to_px(r.line_left), left + 1e-4);
      ASSERT_LE(glay_unit_to_px(r.line_right), right + 1.0 / 64 + 1e-4);
      ASSERT_GE(glay_unit_to_px(r.line_left), left - 1.0 / 64 - 1e-4);
      ASSERT_GE(glay_unit_to_px(r.line_right), right - 1.0 / 64 - 1e-4);
    }
  }
}

TEST(ShapeOutside, HugeAndDegenerateNumbers) {
  // Whatever the numbers, a contour is made and answers within the box.
  const char * cases[] = {
      "circle(1e30px)", "circle(1e30px at -1e30px 50px)", "ellipse(1e30px 1e-30px)", "inset(-1e30px)", "inset(1e30px)",
      "polygon(-1e30px -1e30px,1e30px 1e30px,1e30px -1e30px)", "path('M0 0C1e300 1e300 -1e300 1e300 50 50Z')",
      "path('M0 0A1e-200 1e-200 0 0 1 100 100Z')", "path('M0 0A1e300 1e300 0 0 1 100 100Z')", "path('M0 0A1e-300 1e300 45 1 0 100 100Z')",
      "path('M0 0A1e-9 1e9 30 1 1 100 100Z')", "path('M0 0A5 5 1e400 0 1 100 100Z')", "path('M0 0A0 5 0 0 1 100 100Z')",
      "path('M10 10A5 5 0 0 1 10 10Z')", "path('M1e400 1e400L-1e400 5L5 -1e400Z')", "path('')", "path('M')",
      "path('M0 0L1e-320 1e-320L0 50Z')"};
  for (const char * c : cases) {
    for (const char * margin : {"0", "10px", "1e30px"}) {
      std::string css = std::string("shape-outside:") + c + ";shape-margin:" + margin;
      SCOPED_TRACE(css);
      Shape s(css, box(), false);
      if (glay__shape_kind(&props(), s.style) != GLAY_SHAPE_GEOMETRY) {
        continue; // markup refused the text
      }
      s.make(box());
      ASSERT_EQ(s.result, GLAY_OK) << (s.error.message ? s.error.message : "");
      for (double y = -10; y < 110; y += 7) {
        for (double size : {0.0, 0.015625, 20.0, 1e6}) {
          GLAY_ShapeRoom r = s.ask(y, y + size);
          double left = glay_unit_to_px(r.line_left), right = glay_unit_to_px(r.line_right);
          ASSERT_GE(left, 0);
          ASSERT_GE(right, 0);
          ASSERT_LE(r.any ? left + right : left, 100.0);
        }
      }
    }
  }
  // A circle so large that its edge is a line: center 10^7 px to the left, reaching x = 50 at 50.
  EXPECT_EQ(Shape("shape-outside:circle(10000050px at -10000000px 50px)").room(0, 100), "0 50");
  // An arc of radius 10^9 through (0, 0) and (0, 100) bulges by 50^2 / (2 10^9) = 1.25 10^-6: what a double loses at that
  // size is given away, and it is less than a unit.
  Shape arc("shape-outside:path('M0 0A1e9 1e9 0 0 1 0 100Z')");
  EXPECT_EQ(arc.room(20, 40), "0 100");
  EXPECT_TRUE(Shape("shape-outside:circle(1e30px)").clamped);
}

TEST(ShapeOutside, AnArcWhoseNumbersOverflow) {
  // Radii too small to reach are scaled up until they do (SVG 2, 9.5.1), whatever is left of them in a double: the half
  // circle on (0, 50) (100, 50), which at 20 is sqrt(2500 - 900) = 40 either side of 50.
  for (const char * radius : {"1", "1e-9", "1e-160", "1e-200", "1e-300"}) {
    Shape s(std::string("shape-outside:path('M0 50A") + radius + " " + radius + " 0 0 1 100 50Z')");
    EXPECT_EQ(s.room(0, 20), "10 10") << radius;
    EXPECT_EQ(s.room(50, 90), "none") << radius;
  }
}

TEST(ShapeOutside, VeryLongPathsAreBounded) {
  // A comb of 50,000 teeth, one with 20,000 cubics, and one with the hardest thing for a margin, many circles nested to
  // the same reach.
  std::string comb = "M0 0", waves = "M0 0", rings;
  for (int i = 0; i < 50000; i++) {
    char step[80];
    std::snprintf(step, sizeof step, "L%d %.5fL0 %.5f", 40 + (i * 7919) % 60, i * 0.002 + 0.001, i * 0.002 + 0.002);
    comb += step;
    if (i < 20000) {
      std::snprintf(step, sizeof step, "C99 %.5f 99 %.5f 0 %.5f", i * 0.005, i * 0.005 + 0.004, i * 0.005 + 0.005);
      waves += step;
    }
    if (i < 5000) {
      double r = 20 + i * 0.004;
      std::snprintf(step, sizeof step, "M%.5f 50A%.5f %.5f 0 1 1 %.5f 49Z", 90 - r + r, r, r, 90 - r + r - 0.001);
      rings += step;
    }
  }
  for (const std::string * d : {&comb, &waves, &rings}) {
    for (const char * margin : {"0", "3px", "30px"}) {
      Shape s("shape-outside:path('" + *d + "');shape-margin:" + margin, box(), false);
      auto begin = std::chrono::steady_clock::now();
      s.make(box());
      auto built = std::chrono::steady_clock::now();
      ASSERT_EQ(s.result, GLAY_OK);
      size_t worst = 0, total = 0;
      int asked = 0;
      int exhausted = 0;
      double loosest = 0;
      for (double y = 0; y < 100; y += 0.25) {
        GLAY_ShapeRoom r = s.ask(y, y + 1 + (asked % 5) * 5);
        double to = y + 1 + (asked % 5) * 5;
        if (d != &rings) {
          ASSERT_TRUE(r.any) << y;
        }
        else {
          // Every ring goes the long way round between the same two points, so the largest holds the others. Its radius
          // is 39.996, and its center, 39.9929 from the middle of the chord along the chord's normal, is at (50.006645,
          // 49.539993). The chord cuts off 0.0032 px of it at the right. Out of steps or not, there is no more room than
          // beside that ring.
          const double cx = 50.006645, cy = 49.539993, reach = 39.996 + std::atof(margin);
          double off = std::max(0.0, std::max(y - cy, cy - std::min(to, 100.0)));
          if (off < reach - 0.01) {
            double half = std::sqrt(reach * reach - off * off);
            double left = std::max(0.0, cx - half), right = std::max(0.0, 100 - cx - half);
            ASSERT_TRUE(r.any) << y;
            ASSERT_LE(glay_unit_to_px(r.line_left), left + 1e-4) << y;
            ASSERT_LE(glay_unit_to_px(r.line_right), right + 1.0 / 64 + 0.0033) << y;
            loosest = std::max(loosest, std::max(left - glay_unit_to_px(r.line_left), right - glay_unit_to_px(r.line_right)));
          }
          exhausted += r.steps >= 4096;
        }
        worst = std::max(worst, r.steps);
        total += r.steps;
        asked++;
      }
      auto done = std::chrono::steady_clock::now();
      if (d == &rings) {
        EXPECT_GT(exhausted, 100); // the population: bands that take the bounded work
        std::printf("  %d of %d bands took 4096 steps or more; at most %.4f px less room than there is\n", exhausted, asked, loosest);
      }
      // At most the bounded work for each side, and once more for each side's clip.
      EXPECT_LE(worst, 4u * 4096u);
      std::printf("  %zu bytes, margin %s: %zu pieces built in %.2f ms; a band %.2f us, %.0f steps, at most %zu\n", d->size(), margin,
          glay__shape_pieces(s.contour), std::chrono::duration<double, std::milli>(built - begin).count(),
          std::chrono::duration<double, std::micro>(done - built).count() / asked, static_cast<double>(total) / asked, worst);
    }
  }
}

// An exclusion space keeps the contours of its exclusions, and so does every space made from it; two exclusions with
// one rectangle and different contours are different.
TEST(ShapeOutside, AnExclusionSpaceSharesTheContour) {
  Budget budget;
  GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
  {
    Shape s("shape-outside:circle()", box(), false);
    s.make(box(), &a);
    ASSERT_EQ(s.result, GLAY_OK);
    GLAY_ShapeContour * other = nullptr;
    GLAY_ShapeBox b = box();
    b.width = U(101);
    ASSERT_EQ(glay__shape_create(&a, &props(), s.style, &b, &s.clamped, &other, nullptr), GLAY_OK);
    GLAY_Exclusion e{};
    e.rect.size.inline_size = U(10);
    e.rect.size.block_size = U(10);
    GLAY_ExclusionSpace * plain = nullptr;
    ASSERT_EQ(glay_exclusions_create(&a, &e, 1, &plain, nullptr), GLAY_OK);
    e.shape = other;
    GLAY_ExclusionSpace * odd = nullptr;
    ASSERT_EQ(glay_exclusions_create(&a, &e, 1, &odd, nullptr), GLAY_OK);
    e.shape = s.contour;
    GLAY_ExclusionSpace *one = nullptr, *twin = nullptr, *more = nullptr;
    ASSERT_EQ(glay_exclusions_create(&a, &e, 1, &one, nullptr), GLAY_OK);
    ASSERT_EQ(glay_exclusions_create(&a, &e, 1, &twin, nullptr), GLAY_OK);
    // `one` is held here, so adding to it copies the leaf that holds the contour.
    ASSERT_EQ(glay__exclusions_add(&a, one, &e, &more, nullptr), GLAY_OK);
    glay__shape_unref(s.contour);
    glay__shape_unref(other);
    EXPECT_TRUE(glay_exclusions_equal(one, twin));
    EXPECT_FALSE(glay_exclusions_equal(one, plain));
    EXPECT_FALSE(glay_exclusions_equal(one, odd));
    EXPECT_FALSE(glay_exclusions_equal(one, more));
    for (GLAY_ExclusionSpace * x : {one, twin, plain, odd}) glay_exclusions_unref(x);
    // The last space still answers from the contour.
    EXPECT_EQ(glay_exclusions_at(more, 0)->shape, s.contour);
    EXPECT_TRUE(glay__shape_room(glay_exclusions_at(more, 1)->shape, U(1), U(2)).any);
    glay_exclusions_unref(more);
    s.contour = nullptr;
  }
  EXPECT_EQ(budget.live, 0);
}

// The room of a line: up to each float's area where the area is in the band, and past the float where it is not.
TEST(ShapeOutside, ALineGoesUpToTheAreas) {
  Shape s("shape-outside:inset(20px 30px 40px 10px)"); // of 100 by 100: 10 to 70 across, 20 to 60 down
  ASSERT_EQ(s.result, GLAY_OK);
  GLAY_Exclusion e[3] = {};
  for (GLAY_Exclusion & x : e) {
    x.rect.size.inline_size = U(100);
    x.rect.size.block_size = U(100);
    x.shape = s.contour;
  }
  e[1].side = GLAY_EXCLUSION_INLINE_END; // from 300
  e[1].rect.offset.inline_offset = U(300);
  e[2].rect.offset.block_offset = U(200); // a plain one further down
  e[2].shape = nullptr;
  GLAY_ExclusionSpace * space = nullptr;
  ASSERT_EQ(glay_exclusions_create(nullptr, e, 3, &space, nullptr), GLAY_OK);
  const int64_t none = -static_cast<int64_t>(GLAY_UNIT_MAX_RAW), all = GLAY_UNIT_MAX_RAW;
  struct {
    double top, size;
    int64_t start, end;
  } const cases[] = {{20, 10, px(70), px(310)}, {0, 20, none, all}, {0, 21, px(70), px(310)}, {59, 50, px(70), px(310)},
      {60, 40, none, all}, {20, 0, px(70), px(310)}, {60, 0, none, all}, {200, 5, px(100), all}};
  for (const auto & c : cases) {
    GLAY_ExclusionRoom r;
    glay__exclusions_line_room(space, U(c.top), U(c.size), &r, nullptr);
    EXPECT_EQ(glay_unit_to_raw(r.start), c.start) << c.top << " " << c.size;
    EXPECT_EQ(glay_unit_to_raw(r.end), c.end) << c.top << " " << c.size;
    // The answer is known to stay only where no contour is in the band.
    EXPECT_EQ(glay_unit_cmp(r.same_from, r.same_to) == 0, c.top < 200) << c.top;
  }
  // Boxes and floats go by the margin box all the same.
  GLAY_ExclusionRoom r;
  glay__exclusions_room(space, U(0), U(5), &r, nullptr);
  EXPECT_EQ(glay_unit_to_raw(r.start), px(100));
  EXPECT_EQ(glay_unit_to_raw(r.end), px(300));
  glay_exclusions_unref(space);
}

// Random floats on both sides, some with one of a few rectangular areas: the room is the plainest search's.
TEST(ShapeOutside, RandomLinesAmongShapesMatchAPlainSearch) {
  const int insets[4][4] = {{0, 0, 0, 0}, {20, 30, 40, 10}, {5, 60, 5, 20}, {90, 1, 2, 3}}; // top, right, bottom, left
  std::vector<std::unique_ptr<Shape>> shapes;
  for (const auto & i : insets) {
    char css[80];
    std::snprintf(css, sizeof css, "shape-outside:inset(%dpx %dpx %dpx %dpx)", i[0], i[1], i[2], i[3]);
    shapes.push_back(std::make_unique<Shape>(css));
    ASSERT_EQ(shapes.back()->result, GLAY_OK);
  }
  std::mt19937 g(11);
  auto in = [&g](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(g); };
  int narrowed = 0;
  for (int round = 0; round < 200; round++) {
    struct Area {
      bool start;
      int x0, x1, y0, y1; // what holds content off, and where
    };
    std::vector<Area> areas;
    GLAY_ExclusionSpace * space = nullptr;
    bool any_shape = round % 8 != 0;
    for (int k = in(1, 30); k > 0; k--) {
      int shape = any_shape ? in(-1, 3) : -1, x = in(0, 300), y = in(0, 300);
      GLAY_Exclusion e{};
      e.side = in(0, 1) ? GLAY_EXCLUSION_INLINE_START : GLAY_EXCLUSION_INLINE_END;
      e.rect.offset.inline_offset = U(x);
      e.rect.offset.block_offset = U(y);
      e.rect.size.inline_size = U(100);
      e.rect.size.block_size = U(100);
      Area a{e.side == GLAY_EXCLUSION_INLINE_START, x, x + 100, y, y + 100};
      if (shape >= 0) {
        e.shape = shapes[static_cast<size_t>(shape)]->contour;
        a.x0 += insets[shape][3];
        a.x1 -= insets[shape][1];
        a.y0 += insets[shape][0];
        a.y1 -= insets[shape][2];
      }
      areas.push_back(a);
      GLAY_ExclusionSpace * next = nullptr;
      ASSERT_EQ(glay__exclusions_add(nullptr, space, &e, &next, nullptr), GLAY_OK);
      glay_exclusions_unref(space);
      space = next;
    }
    for (int q = 0; q < 60; q++) {
      int top = in(-20, 420), size = in(0, 60);
      int64_t start = -static_cast<int64_t>(GLAY_UNIT_MAX_RAW), end = GLAY_UNIT_MAX_RAW;
      for (const Area & a : areas) {
        if (a.y0 < a.y1 && (size ? a.y0 < top + size && a.y1 > top : a.y0 <= top && a.y1 > top)) {
          (a.start ? start : end) = a.start ? std::max<int64_t>(start, px(a.x1)) : std::min<int64_t>(end, px(a.x0));
        }
      }
      GLAY_ExclusionRoom r, plain;
      size_t visits = 0, plain_visits = 0;
      glay__exclusions_line_room(space, U(top), U(size), &r, &visits);
      glay__exclusions_room(space, U(top), U(size), &plain, &plain_visits);
      ASSERT_EQ(glay_unit_to_raw(r.start), start) << "round " << round << ", " << size << " at " << top;
      ASSERT_EQ(glay_unit_to_raw(r.end), end) << "round " << round << ", " << size << " at " << top;
      narrowed += glay_unit_cmp(r.start, plain.start) != 0;
      if (!any_shape) { // the same question at the same cost
        ASSERT_EQ(visits, plain_visits);
        ASSERT_EQ(glay_unit_cmp(r.same_to, plain.same_to), 0);
      }
      for (GLAY_Unit at : {r.same_from, r.same_to}) { // where the answer is said to hold, it does
        if (glay_unit_cmp(at, glay_unit_min()) > 0 && glay_unit_cmp(at, glay_unit_max()) < 0) {
          GLAY_ExclusionRoom same;
          glay__exclusions_line_room(space, at, U(size), &same, nullptr);
          ASSERT_EQ(glay_unit_cmp(same.start, r.start), 0);
          ASSERT_EQ(glay_unit_cmp(same.end, r.end), 0);
        }
      }
    }
    glay_exclusions_unref(space);
  }
  EXPECT_GT(narrowed, 1000); // the population: lines a contour gave more room than the margin box
}

// Where a line goes that does not fit, among random shapes: the plainest search in whole px finds the same place.
TEST(ShapeOutside, WhereALineFitsMatchesAPlainSearch) {
  std::vector<std::unique_ptr<Shape>> shapes;
  for (const char * css : {"polygon(0 0,100px 100px,0 100px)", "circle(40px at 30px 50px)", "polygon(0 0,100px 0,20px 50px,100px 100px,0 100px)",
           "inset(20px 0 30.4px 0)", "polygon(100px 0,100px 100px,0 100px)", "path('M0 0H90V3H5V40H70V44H5V90H0Z')"}) {
    shapes.push_back(std::make_unique<Shape>(std::string("shape-outside:") + css));
    ASSERT_EQ(shapes.back()->result, GLAY_OK);
  }
  std::mt19937 g(23);
  auto in = [&g](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(g); };
  int moved = 0, stepped = 0, stayed = 0, gave_up = 0;
  for (int round = 0; round < 1500; round++) {
    GLAY_ExclusionSpace * space = nullptr;
    int n = in(1, 6);
    for (int k = 0; k < n; k++) {
      GLAY_Exclusion e{};
      bool start = in(0, 1) != 0;
      int which = in(-1, static_cast<int>(shapes.size()) - 1);
      e.side = start ? GLAY_EXCLUSION_INLINE_START : GLAY_EXCLUSION_INLINE_END;
      e.rect.offset.inline_offset = U(start ? in(0, 80) : in(120, 200));
      e.rect.offset.block_offset = U(in(0, 800) / 4.0);
      e.rect.size.inline_size = U(100);
      e.rect.size.block_size = U(100);
      e.shape = which < 0 ? nullptr : shapes[static_cast<size_t>(which)]->contour;
      GLAY_ExclusionSpace * next = nullptr;
      ASSERT_EQ(glay__exclusions_add(nullptr, space, &e, &next, nullptr), GLAY_OK);
      glay_exclusions_unref(space);
      space = next;
    }
    for (int q = 0; q < 8; q++) {
      GLAY_LogicalRect content{};
      GLAY_LogicalSize line;
      const int64_t size = in(0, 3) ? in(0, 45 * 64) : in(0, 3), width = in(0, 330) * 64;
      GLAY_Unit top = U(in(0, 1200) / 4.0), next, want = top;
      content.size.inline_size = U(300);
      line.block_size = glay_unit_from_raw(size, nullptr);
      line.inline_size = glay_unit_from_raw(width, nullptr);
      // Whether a contour is in the band shows in the answer being known at the top alone.
      auto room = [&](GLAY_Unit at, bool & shaped) {
        GLAY_ExclusionRoom r;
        // (One of no height that is too wide for the content box is below the floats it starts level with.)
        glay__exclusions_line_room(space, at, glay_unit_from_raw(size == 0 && width > px(300) ? 1 : size, nullptr), &r, nullptr);
        shaped = glay_unit_cmp(r.same_from, at) == 0 && glay_unit_cmp(r.same_to, at) == 0;
        return r;
      };
      auto wide = [&](const GLAY_ExclusionRoom & r) {
        return std::min<int64_t>(glay_unit_to_raw(r.end), px(300)) - std::max<int64_t>(glay_unit_to_raw(r.start), 0);
      };
      bool shaped;
      GLAY_ExclusionRoom r = room(top, shaped);
      if (wide(r) == px(300) && width > px(300)) {
        stayed++;
      }
      else if (!shaped) {
        want = glay_unit_cmp(r.same_to, glay_unit_max()) < 0 ? glay_unit_from_raw(glay_unit_to_raw(r.same_to) + 1, nullptr) : top;
      }
      else {
        do {
          want = glay_unit_from_raw(glay_unit_to_raw(want) + 64, nullptr);
          r = room(want, shaped);
          stepped++;
        } while (shaped && wide(r) < std::clamp<int64_t>(width, 1, px(300)));
      }
      size_t visits = 0;
      ASSERT_TRUE(glay__exclusions_line_fit(space, top, &content, line, 1000000, &next, &visits));
      ASSERT_EQ(glay_unit_to_raw(next), glay_unit_to_raw(want)) << "round " << round << ", from " << glay_unit_to_px(top) << " " << width / 64 << " by "
                                                                << static_cast<double>(size) / 64;
      moved += glay_unit_cmp(next, top) > 0;
      // Out of steps, it says so, no further than the place.
      if (!glay__exclusions_line_fit(space, top, &content, line, 0, &next, nullptr)) {
        gave_up++;
        ASSERT_LE(glay_unit_to_raw(next), glay_unit_to_raw(want));
      }
      else {
        ASSERT_EQ(glay_unit_to_raw(next), glay_unit_to_raw(want));
      }
    }
    glay_exclusions_unref(space);
  }
  EXPECT_GT(moved, 3000);
  EXPECT_GT(stepped, 50000);
  EXPECT_GT(stayed, 20);
  EXPECT_GT(gave_up, 1000);
}

// Down a wedge a hundred thousand px tall, the steps are in proportion to the lines that would fit above, not to the px.
TEST(ShapeOutside, ALineGoesDownATallShapeInFewSteps) {
  size_t steps[2] = {0, 0};
  for (int k = 0; k < 2; k++) {
    double tall = k ? 100000 : 50000;
    Shape s("shape-outside:polygon(0 0,100px 0,0 100%)", box(100, tall));
    GLAY_Exclusion e{};
    e.rect.size.inline_size = U(100);
    e.rect.size.block_size = U(tall);
    e.shape = s.contour;
    GLAY_ExclusionSpace * space = nullptr;
    ASSERT_EQ(glay_exclusions_create(nullptr, &e, 1, &space, nullptr), GLAY_OK);
    GLAY_LogicalRect content{};
    GLAY_LogicalSize line{U(250), U(20)};
    GLAY_Unit next;
    content.size.inline_size = U(300);
    ASSERT_TRUE(glay__exclusions_line_fit(space, U(0), &content, line, 1000000, &next, &steps[k]));
    // Half as wide half way down, and less than a unit wider in the whole px before that, which is no wider rounded.
    EXPECT_EQ(glay_unit_to_px(next), tall / 2 - std::floor(tall / 6400));
    glay_exclusions_unref(space);
  }
  EXPECT_LT(steps[1], 60000u); // 5,000 half lines of a few looks each
  EXPECT_LT(steps[1], 2 * steps[0] + 200);
}

namespace {

// The contour of a box whose image has this alpha.
GLAY_ShapeContour * image_shape(const Shape & s, const GLAY_ShapeBox & b, const std::vector<uint8_t> & alpha, uint32_t w, uint32_t h,
    const GLAY_Allocator * a = glay_allocator_default(), GLAY_Result expect = GLAY_OK) {
  GLAY_ShapeContour * out = nullptr;
  bool clamped = false;
  GLAY_Error error{};
  EXPECT_EQ(glay__shape_create_image(a, &props(), s.style, &b, alpha.data(), w, h, w, &clamped, &out, &error), expect);
  return out;
}

} // namespace

// Random images: every pixel above the threshold grows by whole px to those whose centers are within the margin, and the
// room is up to the furthest one in a row of the band.
TEST(ShapeOutside, RandomImagesMatchAPlainCount) {
  static const GMARK_CSS_Writing_Mode modes[] = {GMARK_CSS_WRITING_MODE_HORIZONTAL_TB, GMARK_CSS_WRITING_MODE_VERTICAL_RL,
      GMARK_CSS_WRITING_MODE_VERTICAL_LR, GMARK_CSS_WRITING_MODE_SIDEWAYS_LR};
  std::mt19937 g(31);
  auto in = [&g](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(g); };
  int held = 0, none = 0, inner = 0;
  for (int round = 0; round < 400; round++) {
    int mode = round % 4, W = in(1, 40), H = in(1, 40), threshold = in(0, 4);
    double margin = in(0, 1) ? 0 : in(0, 60) / 4.0;
    GLAY_ShapeBox b = box(W, H, modes[mode]);
    int side[4]; // top, right, bottom, left
    for (int k = 0; k < 4; k++) {
      side[k] = in(-6, 12);
      b.margin[k] = U(side[k]);
    }
    std::vector<uint8_t> alpha(static_cast<size_t>(W * H));
    int some = in(1, 60);
    for (uint8_t & v : alpha) {
      v = in(0, some) ? static_cast<uint8_t>(in(0, 1) ? 0 : 60) : static_cast<uint8_t>(in(100, 255));
    }
    char css[120];
    std::snprintf(css, sizeof css, "shape-outside:url(a.png);shape-image-threshold:%g;shape-margin:%gpx", threshold / 4.0, margin);
    Shape s(css, b, false);
    GLAY_ShapeContour * c = image_shape(s, b, alpha, static_cast<uint32_t>(W), static_cast<uint32_t>(H));
    ASSERT_NE(c, nullptr);
    const double mw = W + side[1] + side[3], mh = H + side[0] + side[2];
    const double w = mode == 0 ? mw : mh, h = mode == 0 ? mh : mw;
    for (int q = 0; q < 12; q++) {
      double from = in(-8, static_cast<int>(4 * std::max(h, 0.0)) + 8) / 4.0, to = from + in(0, 40) / 4.0;
      double lo = 1e9, hi = -1e9;
      bool point = to == from;
      double a = std::max(from, 0.0), z = std::min(to, h);
      if (w >= 0 && h > 0 && (point ? from > 0 && from < h : a < z)) {
        for (int y = 0; y < H; y++) {
          for (int x = 0; x < W; x++) {
            if (!(alpha[static_cast<size_t>(y * W + x)] / 255.0 > threshold / 4.0)) {
              continue;
            }
            // The pixel in the margin box's physical coordinates, then along the line and down the block.
            double x0 = x + side[3], y0 = y + side[0];
            double l = mode == 0 ? x0 : mode == 3 ? mh - y0 - 1 : y0, t = mode == 0 ? y0 : mode == 1 ? mw - x0 - 1 : x0;
            for (int d = -16; d <= 16; d++) { // rows away
              bool hit = point ? t + d <= from && t + d + 1 > from : t + d < z && t + d + 1 > a;
              if (hit && std::abs(d) <= margin) {
                double by = std::floor(std::sqrt(margin * margin - d * d) + 1e-9);
                lo = std::min(lo, l - by);
                hi = std::max(hi, l + 1 + by);
              }
            }
          }
        }
      }
      GLAY_ShapeRoom r = glay__shape_room(c, U(from), U(to));
      SCOPED_TRACE(std::string(css) + " mode " + std::to_string(mode) + " band " + num(from) + num(to));
      ASSERT_EQ(r.any, lo <= hi);
      if (r.any) {
        held++;
        inner += lo > 0 && hi < w;
        ASSERT_EQ(glay_unit_to_px(r.line_left), std::clamp(lo, 0.0, w));
        ASSERT_EQ(glay_unit_to_px(r.line_right), w - std::clamp(hi, 0.0, w));
      }
      else {
        none++;
      }
    }
    glay__shape_unref(c);
  }
  EXPECT_GT(held, 1500);
  EXPECT_GT(inner, 300);
  EXPECT_GT(none, 500);
}

TEST(ShapeOutside, AnImagesThresholdSizeAndRows) {
  Shape s("shape-outside:url(a.png)", box(), false), half("shape-outside:url(a.png);shape-image-threshold:0.5", box(), false);
  // One pixel for 25 px each way; alpha 127/255 is below a half, 128/255 above it.
  std::vector<uint8_t> four = {0, 1, 0, 0, 127, 128, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255};
  GLAY_ShapeContour * c = image_shape(s, box(), four, 4, 4);
  auto room = [](GLAY_ShapeContour * k, double from, double to) {
    GLAY_ShapeRoom r = glay__shape_room(k, U(from), U(to));
    return r.any ? std::to_string(static_cast<int>(glay_unit_to_px(r.line_left))) + " " + std::to_string(static_cast<int>(glay_unit_to_px(r.line_right))) : "none";
  };
  EXPECT_EQ(room(c, 0, 25), "25 50");
  EXPECT_EQ(room(c, 25, 50), "0 50");
  EXPECT_EQ(room(c, 50, 75), "none");
  EXPECT_EQ(room(c, 70, 76), "50 0");
  GLAY_ShapeContour * d = image_shape(half, box(), four, 4, 4);
  EXPECT_EQ(room(d, 0, 25), "none");
  EXPECT_EQ(room(d, 25, 50), "25 50");
  // The same picture twice is the same area; another threshold or pixel is not, unless no row's ends move.
  GLAY_ShapeContour * again = image_shape(s, box(), four, 4, 4);
  EXPECT_TRUE(glay__shape_equal(c, again));
  EXPECT_FALSE(glay__shape_equal(c, d));
  EXPECT_FALSE(glay__shape_equal(c, nullptr));
  glay__shape_unref(again);
  four[14] = 0;
  again = image_shape(s, box(), four, 4, 4);
  EXPECT_FALSE(glay__shape_equal(c, again));
  for (GLAY_ShapeContour * k : {c, d, again}) glay__shape_unref(k);
  // How large to draw it: the content box to the px, at least one, and under the limit in proportion.
  GLAY_ShapeBox b = box(80.5, 40.25);
  uint32_t w = 0, h = 0;
  ASSERT_TRUE(glay__shape_image_size(&b, 1 << 24, &w, &h));
  EXPECT_EQ(w, 81u);
  EXPECT_EQ(h, 40u);
  b = box(1000000, 250000);
  ASSERT_TRUE(glay__shape_image_size(&b, 1000000, &w, &h));
  EXPECT_EQ(w, 2000u);
  EXPECT_EQ(h, 500u);
  b = box(1000000, 0.25);
  ASSERT_TRUE(glay__shape_image_size(&b, 1000, &w, &h));
  EXPECT_EQ(w, 1000u);
  EXPECT_EQ(h, 1u);
  all(b.padding, 1);
  EXPECT_FALSE(glay__shape_image_size(&b, 1000, &w, &h)); // nothing is left for the content
}

// A noise of a thousand rows with a wide margin: the search is bounded, and what it gives up it gives up safely.
TEST(ShapeOutside, AHostileImageIsBounded) {
  const uint32_t W = 64, H = 20000;
  Shape s("shape-outside:url(a.png);shape-margin:3000px", box(W, H), false), tight("shape-outside:url(a.png)", box(W, H), false);
  std::vector<uint8_t> alpha(static_cast<size_t>(W) * H);
  std::mt19937 g(5);
  for (uint32_t y = 0; y < H; y++) {
    alpha[y * W + g() % W] = 255;
  }
  for (const Shape * k : {&s, &tight}) {
    GLAY_ShapeContour * c = image_shape(*k, box(W, H), alpha, W, H);
    EXPECT_LE(glay__shape_pieces(c), 2u * H);
    size_t worst = 0;
    for (int y = 0; y < 19000; y += 97) {
      GLAY_ShapeRoom r = glay__shape_room(c, U(y), U(y + 1 + y % 900));
      ASSERT_TRUE(r.any);
      worst = std::max(worst, r.steps);
    }
    EXPECT_LE(worst, 2u * 4096u);
    glay__shape_unref(c);
  }
}

TEST(ShapeOutside, EveryAllocationOfAnImageCanFail) {
  Shape s("shape-outside:url(a.png);shape-margin:2px", box(), false);
  std::vector<uint8_t> alpha = {255, 0, 0, 255};
  int failed = 0;
  for (long at = 0;; at++) {
    Budget budget;
    budget.fail_at = at;
    GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ShapeContour * out = nullptr;
    bool clamped = false;
    GLAY_ShapeBox b = box();
    GLAY_Result r = glay__shape_create_image(&a, &props(), s.style, &b, alpha.data(), 2, 2, 2, &clamped, &out, nullptr);
    glay__shape_unref(out);
    ASSERT_EQ(budget.live, 0) << at;
    if (r == GLAY_OK && budget.count <= at) {
      break;
    }
    ASSERT_TRUE(r == GLAY_ERR_OOM || r == GLAY_OK) << at; // giving memory back may fail without harm
    failed += r == GLAY_ERR_OOM;
  }
  EXPECT_GE(failed, 6);
}

TEST(ShapeOutside, EveryAllocationCanFail) {
  for (const char * css : {"shape-outside:path('M0 0C99 0 99 99 0 99L5 5L1 9L4 7L3 3L9 1L2 2L8 3L1 1A9 9 0 1 1 30 30Z');shape-margin:5px",
           "shape-outside:border-box;border-radius:30px;corner-shape:scoop"}) {
    Shape s(css, box(), false);
    GLAY_ShapeBox b = box();
    long failed = 0;
    for (long at = 0;; at++) {
      Budget budget;
      budget.fail_at = at;
      GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
      s.make(b, &a);
      GLAY_Result r = s.result;
      glay__shape_unref(s.contour);
      s.contour = nullptr;
      ASSERT_EQ(budget.live, 0) << at;
      if (r == GLAY_OK) {
        break;
      }
      ASSERT_EQ(r, GLAY_ERR_OOM) << at;
      failed++;
    }
    EXPECT_GE(failed, 4); // the contour, its curves, its pieces and its tree
  }
}

int main(int argc, char ** argv) {
  testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
