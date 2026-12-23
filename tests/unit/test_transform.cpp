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

// Transforms (design.md §12, step 3.6): what `transform`, its individual properties (`translate`, `rotate`, `scale`),
// `transform-origin`, `transform-box` and the parent's `perspective` add to scrollable overflow (CSS Transforms 1 and 2),
// and what is refused. Text is set in Ahem, and every expected length is worked by hand.

#include "test_helpers.h"

#include <array>
#include <cstdint>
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
  // The fragment of `node`'s box (its first, or its `pseudo`'s), and where its border box lies in the ICB
  // (horizontal-tb ltr only).
  const GLAY_Fragment * find(const void * node, int32_t * x = nullptr, int32_t * y = nullptr,
      GLAY_Pseudo pseudo = GLAY_PSEUDO_NONE) const {
    return walk(icb(), node, pseudo, 0, 0, x, y);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node, GLAY_Pseudo pseudo, int32_t ox, int32_t oy,
      int32_t * x, int32_t * y) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      int32_t kx = ox + glay_unit_to_raw(o.inline_offset), ky = oy + glay_unit_to_raw(o.block_offset);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == pseudo) {
        if (x) {
          *x = kx;
        }
        if (y) {
          *y = ky;
        }
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node, pseudo, kx, ky, x, y)) {
        return r;
      }
    }
    return nullptr;
  }
  double y(const void * node) const {
    int32_t x = 0, y = 0;
    return find(node, &x, &y) ? y / 64.0 : -1;
  }
};

void lay(Context & cx, Laid & out) {
  GLAY_Error err{};
  GLAY_Environment e = viewport();
  e.scrollbar_thickness = U(15);
  e.scrollbar_thin_thickness = U(10);
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

double W(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).inline_size) : -1;
}
double H(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).block_size) : -1;
}

const std::string kBase = "body{font:20px/1 Ahem} .s{width:100px;height:50px;overflow:hidden} .k{width:40px;height:20px}";

// The scrolling area of `f` (a scroll container), in px: {inline offset, block offset, inline size, block size}.
std::array<double, 4> area(const GLAY_Fragment * f) {
  GLAY_LogicalRect r{};
  if (!f || !glay_fragment_scrolling_area(f, &r)) {
    return {-1, -1, -1, -1};
  }
  return {glay_unit_to_px(r.offset.inline_offset), glay_unit_to_px(r.offset.block_offset), glay_unit_to_px(r.size.inline_size),
      glay_unit_to_px(r.size.block_size)};
}

// The overflow rectangle of `f`, in px, in the same order.
std::array<double, 4> overflow(const GLAY_Fragment * f) {
  GLAY_LogicalRect r = glay_fragment_overflow(f);
  return {glay_unit_to_px(r.offset.inline_offset), glay_unit_to_px(r.offset.block_offset), glay_unit_to_px(r.size.inline_size),
      glay_unit_to_px(r.size.block_size)};
}

using A = std::array<double, 4>;


} // namespace

// ---- what a transform adds to its parent's scrollable overflow (CSS Transforms 1, 3; CSS Overflow 3, 2.2) ----

// A box's transformed border box extends its parent's scrollable overflow; its untransformed margin box is the parent's
// in-flow content all the same. The matrix is in the box's own px, the origin at its border box's top-left.
TEST(Transform, ATranslationExtendsTheScrollingArea) {
  Page p("<div id=a class=s><div id=b class=k></div></div><div id=c class=s><div id=d class=k></div></div>",
      kBase + " #b{transform:translate(100px, 50px)} #d{-webkit-transform:translate(100px, 50px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 140, 70}));
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 140, 70})); // the -webkit- alias is the same property
  const GLAY_FragmentTransform * t = glay_fragment_transform(l.find(p.el("#b")));
  ASSERT_NE(t, nullptr);
  EXPECT_EQ(t->m[12], 100);
  EXPECT_EQ(t->m[13], 50);
  EXPECT_EQ(t->m[0], 1);
  EXPECT_EQ(glay_fragment_transform(l.find(p.el("#a"))), nullptr);
  EXPECT_EQ(H(l.find(p.el("#a"))), 50); // a transform changes no box's layout
}

// CSS Overflow 3, 3.3: a scroll container takes the border box of a box it is the containing block of, and that box's own
// scrollable overflow, only when the border box is not wholly within its unreachable scrollable overflow region, the area
// before the scroll origin in either axis. Each box here is translated 150px along the inline axis as well, so that what
// it adds shows in the scrolling area's width.
TEST(Transform, ABoxWhollyBeforeTheScrollOriginAddsNothing) {
  Page p("<div id=a class=s><div id=b class=k></div></div><div id=c class=s><div id=d class=k></div></div>"
         "<div id=e class=s><div id=f class=k></div></div><div id=g class=s><div id=h class=k><div id=i class=k></div></div></div>"
         "<div id=j class=s><div id=k class=k></div></div><div id=m class=s><div id=n class=k></div></div>"
         "<div id=o class=s><div id=q class=k></div></div><div id=r class=s><div id=t class=k></div></div>"
         "<div id=u class=s><div id=z style='width:0;height:0'>XXXXXXX</div></div>",
      kBase + " #b{transform:translate(150px, -30px)} #d{transform:translate(150px, -10px)} #f{transform:translate(-50px, 100px)}"
              " #h{transform:translateY(-100px)} #i{transform:translateY(300px)} #j,#m{direction:rtl} #k{transform:translate(60px, 100px)}"
              " #n{transform:translate(30px, 100px)}"
              " #o{align-content:end} #o::before{content:'';display:block;height:80px} #q{transform:translate(150px, -75px)}"
              " #t{transform:translate(-40px, 100px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 100, 50})); // wholly above: nothing
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 190, 50})); // 10px of it below the origin: all of it, cut at the origin
  EXPECT_EQ(area(l.find(p.el("#e"))), (A{0, 0, 100, 50})); // wholly before the inline start, though far below the end
  EXPECT_EQ(area(l.find(p.el("#r"))), (A{0, 0, 100, 50})); // its end on the origin: wholly before it all the same
  // A box with no area at the origin is not within the region, and its scrollable overflow (its text, 140px) counts.
  EXPECT_EQ(area(l.find(p.el("#u"))), (A{0, 0, 140, 50}));
  EXPECT_EQ(area(l.find(p.el("#g"))), (A{0, 0, 100, 50})); // its child, 200px below, goes with it
  // rtl: the inline start is on the right, and a box wholly right of it is before the origin, though below the end; one
  // that reaches back in past it counts. (Each is 100px down, so what it adds shows in the height.)
  EXPECT_EQ(area(l.find(p.el("#j"))), (A{0, 0, 100, 50}));
  EXPECT_EQ(area(l.find(p.el("#m"))), (A{0, 0, 100, 120}));
  // End-aligned content (the 80px ::before and q, 100px in all) makes 50px before the scrollport reachable (CSS Box
  // Alignment 3), so the scroll origin moves up with it: q, 45px to 25px above the scrollport, is within reach and counts.
  EXPECT_EQ(area(l.find(p.el("#o"))), (A{0, -50, 190, 100}));
}

// CSS Viewport 1, zoom: a transform's lengths are multiplied by the effective zoom; a matrix() is the same transform written
// with scaled lengths, its translation multiplied and a matrix3d()'s perspective terms divided; a percentage is of the
// (zoomed) reference box and is not multiplied again.
TEST(Transform, ZoomScalesItsLengths) {
  Page p("<div id=a><div id=b class=k></div><div id=c class=k></div><div id=d class=k></div><div id=e class=k></div></div>",
      kBase + " #a{zoom:2} #b{transform:translate(10px, 5px)} #c{transform:matrix(1, 0, 0, 1, 10, 5)}"
      " #d{transform:translateX(50%)} #e{transform:matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0.01, 7,0,0,1)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_FragmentTransform * b = glay_fragment_transform(l.find(p.el("#b")));
  const GLAY_FragmentTransform * c = glay_fragment_transform(l.find(p.el("#c")));
  const GLAY_FragmentTransform * d = glay_fragment_transform(l.find(p.el("#d")));
  const GLAY_FragmentTransform * e = glay_fragment_transform(l.find(p.el("#e")));
  ASSERT_TRUE(b && c && d && e);
  EXPECT_EQ(W(l.find(p.el("#b"))), 80);
  EXPECT_EQ(b->m[12], 20);
  EXPECT_EQ(b->m[13], 10);
  EXPECT_EQ(c->m[12], 20);
  EXPECT_EQ(c->m[13], 10);
  EXPECT_EQ(d->m[12], 40); // half the 80px box
  EXPECT_EQ(e->m[12], 14);
  EXPECT_EQ(e->m[11], 0.005);
}

// A length of a function is a number of the matrix, which the functions before it scale: 0.001px is not 0 (layout's unit is 1/64px).
TEST(Transform, ALengthIsNotRoundedToLayoutsUnit) {
  Page p("<div id=a class=k></div><div id=b class=k></div><div id=c class=k></div>",
      kBase + " #a{transform:scale(100000) translate(0.001px) scale(0.00001)} #b{zoom:2;translate:calc(0.01px + 1%) 0.001px}"
              " #c{transform:translate(1e30px, 0.3px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_FragmentTransform * a = glay_fragment_transform(l.find(p.el("#a")));
  const GLAY_FragmentTransform * b = glay_fragment_transform(l.find(p.el("#b")));
  const GLAY_FragmentTransform * c = glay_fragment_transform(l.find(p.el("#c")));
  ASSERT_TRUE(a && b && c);
  EXPECT_NEAR(a->m[12], 100, 1e-6);
  EXPECT_NEAR(b->m[12], 0.82, 1e-9);
  EXPECT_NEAR(b->m[13], 0.002, 1e-12);
  EXPECT_NEAR(c->m[12], (double)GLAY_UNIT_MAX_RAW * GLAY_UNIT_LEAST_PX, 1e-6);
  EXPECT_NEAR(c->m[13], 0.3, 1e-12);
}

// The current transformation matrix (CSS Transforms 2, 6): the origin, translate, rotate, scale, then each function of
// transform, then the origin back. Here the origin is the box's top-left, so #b's box (40 by 20) maps to x 10 + 3 * (5 +
// [0, 40]) and y 3 * [0, 20]; with scale before translate it would start at 45.
TEST(Transform, TheIndividualPropertiesComeBeforeTransformInOrder) {
  Page p("<div id=a class=s><div id=b class=k></div></div>",
      kBase + " #b{transform-origin:0 0;translate:10px;scale:3;transform:translateX(5px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 145, 60}));
}

// A quarter turn about the centre (the initial transform-origin, 50% 50%): the 40 by 20 box stands 20 wide and 40 tall
// about the same centre, x 10 to 30 and y -10 to 30, exactly (a sine's last ulp does not push it a unit outward). A box
// that is no scroll container takes it into its overflow, above its top.
TEST(Transform, AQuarterTurnAboutTheCentre) {
  Page p("<div id=a style='width:100px;height:50px'><div id=b class=k style='rotate:90deg'></div></div>"
         "<div id=c style='width:100px;height:50px'><div id=d class=k style='transform:rotate(0.25turn)'></div></div>",
      kBase);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(overflow(l.find(p.el("#a"))), (A{0, -10, 100, 60}));
  EXPECT_EQ(overflow(l.find(p.el("#c"))), (A{0, -10, 100, 60}));
}

// Turns by whole quarters are exact: a full one is the identity.
TEST(Transform, WholeQuarterTurnsAreExact) {
  Page p("<div id=a class=k></div><div id=b class=k></div><div id=c class=k></div><div id=d class=k></div>",
      kBase + " div{transform-origin:0 0} #a{transform:rotate(360deg)} #b{transform:rotate(-270deg)} #c{rotate:x .5turn} #d{transform:rotateY(-810deg)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const double want[4][16] = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1},
      {1, 0, 0, 0, 0, -1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1}, {0, 0, 1, 0, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 0, 1}};
  const char * ids[] = {"#a", "#b", "#c", "#d"};
  for (int i = 0; i < 4; i++) {
    const GLAY_FragmentTransform * t = glay_fragment_transform(l.find(p.el(ids[i])));
    ASSERT_NE(t, nullptr);
    for (int k = 0; k < 16; k++) {
      EXPECT_EQ(t->m[k], want[i][k]) << ids[i] << " " << k;
    }
  }
}

// transform-box: content-box takes the origin's percentages and the box's own from the content box. #b's border box is
// 60 by 40 and its content box starts at (10, 10): scale(2) about that maps it to x -10 to 110 and y -10 to 70; about the
// border box's top-left it would be 120 by 80. What lies before the scrollport's start is out of reach.
TEST(Transform, TransformBoxContentBox) {
  Page p("<div id=a class=s><div id=b class=k></div></div><div id=c class=s><div id=d class=k></div></div>",
      kBase + " #b,#d{padding:10px;transform-origin:0 0;scale:2} #b{transform-box:content-box}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 110, 70}));
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 120, 80}));
}

// The parent's perspective (CSS Transforms 2, 6) reaches a child's contribution: 50px towards the viewer through a
// perspective of 100px at the top-left doubles the 60px box to 120. A box wholly behind the viewer adds nothing; the
// part of one that is only partly behind is cut away first.
TEST(Transform, TheParentsPerspective) {
  Page p("<div id=a class=s><div id=b></div></div><div id=c class=s><div id=d></div></div>"
         "<div id=e class=s><div id=f></div></div><div id=g class=s style='perspective:none'><div id=h></div></div>",
      kBase + " .s{height:100px;perspective:100px;perspective-origin:0 0} #b,#d,#f,#h{width:60px;height:60px;transform-origin:0 0}"
              " #b,#h{transform:translateZ(50px)} #d{transform:translateZ(150px)}"
              " #f{width:200px;transform:rotateY(-60deg)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 120, 120}));
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 100, 100})); // behind the viewer: its untransformed box alone
  EXPECT_EQ(area(l.find(p.el("#g"))), (A{0, 0, 100, 100})); // no perspective: translateZ moves nothing on the page
  ASSERT_NE(glay_fragment_perspective(l.find(p.el("#a"))), nullptr);
  EXPECT_EQ(glay_fragment_perspective(l.find(p.el("#g"))), nullptr);
  // #f turns its right side towards the viewer: a point x along it comes to z = x sin 60deg, which passes the viewer's
  // plane (z = 100) past x = 115.5. What is left once that part is cut at w = 2^-20 reaches millions of px.
  A f = area(l.find(p.el("#e")));
  EXPECT_EQ(f[0], 0);
  EXPECT_GT(f[2], 1e6);
}

// An atomic inline's transform extends its line box's overflow, and so its block container's.
TEST(Transform, AnAtomicInlineInALine) {
  Page p("<div id=a class=s><span id=b class=k></span></div>",
      kBase + " #b{display:inline-block;vertical-align:top;transform:translateX(200px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 240, 50}));
}

// The end padding a scroll container adds past its in-flow content is past the content as layout placed it: a translated
// block child or inline-block adds its transformed border box (to x 150, y 80 here, with 10px padding) and nothing past
// it, while an untransformed one at the same reach has the padding past it.
TEST(Transform, NoEndPaddingPastATransformedBox) {
  Page p("<div id=a class=s><div class=k style='transform:translate(100px, 50px)'></div></div>"
         "<div id=b class=s><span class=k style='display:inline-block;vertical-align:top;transform:translate(100px, 50px)'></span></div>"
         "<div id=c class=s><div class=k style='margin-left:100px'></div></div>",
      kBase + " .s{padding:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  for (const char * id : {"#a", "#b"}) {
    A r = area(l.find(p.el(id)));
    EXPECT_EQ(r[2], 150) << id;
    EXPECT_EQ(r[3], 80) << id;
  }
  EXPECT_EQ(area(l.find(p.el("#c")))[2], 160);
}

// A transform is physical: in vertical-rl a box's block axis runs right to left, and a move to the left is towards the
// block end, which the scrolling area reaches.
TEST(Transform, IsPhysicalInAVerticalWritingMode) {
  Page p("<div id=a><div id=b></div></div>",
      kBase + " #a{writing-mode:vertical-rl;width:50px;height:100px;overflow:hidden} #b{width:20px;height:40px;"
              "transform:translateX(-60px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 100, 80}));
}

// The root's transform extends the viewport's scrollable overflow (the initial containing block's fragment).
TEST(Transform, TheRootsTransformReachesTheViewport) {
  Page p("<div></div>", kBase + " html{height:100px;transform:translateY(1000px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(overflow(l.icb())[3], 1100);
}

// A restyle of a transform lays the box's parent out again, as from scratch; one that adds a perspective to a block
// container lays it out again, and the transformed atomic inline on its line takes it, as from scratch.
TEST(Transform, RestylesEqualScratch) {
  Page live("<div id=a class=s><div id=b class=k></div></div><div id=c class=s><span id=d class=k></span></div>",
      kBase + " #b.t{transform:translateX(100px)} #d{display:inline-block;transform:translateZ(7.5px)} #c.p{perspective:10px;perspective-origin:0 0}");
  Context cx(live, false);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(area(l.find(live.el("#a"))), (A{0, 0, 100, 50}));
    EXPECT_TRUE(cx.refused.features.empty());
  }
  GLAY_Change ch[2] = {{live.el("#b"), GLAY_CHANGE_STYLE}, {live.el("#c"), GLAY_CHANGE_STYLE}};
  ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#b"), nullptr, nullptr, "class", "k t", 3), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#c"), nullptr, nullptr, "class", "s p", 3), GMARK_TREE_OK);
  live.sync();
  ASSERT_EQ(glay_context_changed(cx.c, ch, 2, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(live.el("#a"))), (A{0, 0, 140, 50}));
  EXPECT_TRUE(cx.refused.features.empty());
  Page scratch("<div id=a class=s><div id=b class='k t'></div></div><div id=c class='s p'><span id=d class=k></span></div>",
      kBase + " #b.t{transform:translateX(100px)} #d{display:inline-block;transform:translateZ(7.5px)} #c.p{perspective:10px;perspective-origin:0 0}");
  Context cs(scratch);
  Laid ls;
  ASSERT_NO_FATAL_FAILURE(lay(cs, ls));
  // 7.5px towards the viewer through 10px at the top-left makes #d's 40 by 20 four times as large.
  EXPECT_EQ(area(ls.find(scratch.el("#c"))), (A{0, 0, 160, 80}));
  EXPECT_EQ(area(l.find(live.el("#c"))), area(ls.find(scratch.el("#c"))));
}

// The perspective of a block container reaches the transformed atomic inlines on its lines (CSS Transforms 2, 6: the
// accumulated matrix takes the perspective of the transformed element's parent element), through an anonymous block
// box as well: 50px towards the viewer through 100px at the top-left doubles the 60px box. One inside an inline box has
// that box as its parent element, whose perspective is none (perspective applies to transformable elements only).
TEST(Transform, APerspectiveReachesTheAtomicInlinesOnItsLines) {
  Page p("<div id=a class=t><span class=z></span></div><div id=b class=t><span><span class=z></span></span></div>"
         "<div id=c class=t><span class=z></span><div style='height:1px'></div></div>"
         "<div id=d class=t style='perspective:none'><span class=z></span></div>",
      kBase + " .t{width:100px;height:100px;overflow:hidden;perspective:100px;perspective-origin:0 0}"
              " .z{display:inline-block;width:60px;height:60px;vertical-align:top;transform-origin:0 0;transform:translateZ(50px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 120, 120}));
  EXPECT_EQ(area(l.find(p.el("#b"))), (A{0, 0, 100, 100}));
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 120, 120}));
  EXPECT_EQ(area(l.find(p.el("#d"))), (A{0, 0, 100, 100}));
}

// A used transform-style of preserve-3d establishes or extends a 3D rendering context (CSS Transforms 2, 4), and a
// box's scrollable overflow projects each box "onto the plane of the element that establishes its 3D rendering context"
// (CSS Overflow 3, 2.2). In #a the context is .p's, extended by .m: .q is 25px and 25px more towards the viewer in it, and
// .p's perspective (100px at its top-left) doubles it to 120px in .p's plane, which .t's scrollable overflow takes. When
// .m is flat (#b), or a grouping property makes its used value flat (#c: paint containment, whose clip is pushed out of
// the way), or .p is flat and .m roots a context of its own (#d), .q is flattened into .m's plane and only .m's 25px
// count: 80px. The perspective of the root's parent does not reach a member: in #e .q is flattened into .p's plane
// (60px), and in #f into .p's, which is then 25px towards the viewer under .t's perspective (80px).
TEST(Transform, Preserve3dKeepsTheDepthOfItsContext) {
  const std::string inner = "<div class=m><div class=q></div></div>";
  Page p("<div id=a class=t><div class=p>" + inner + "</div></div>"
         "<div id=b class=t><div class=p><div class=m style='transform-style:flat'><div class=q></div></div></div></div>"
         "<div id=c class=t><div class=p><div class=m style='contain:paint;overflow-clip-margin:100px'><div class=q></div></div></div></div>"
         "<div id=d class=t><div class=p style='transform-style:flat'>" + inner + "</div></div>"
         "<div id=e class=t><div class=p style='perspective:none'><div class=q style='transform:translateZ(50px)'></div></div></div>"
         "<div id=f class=t><div class=p style='perspective:none;transform-origin:0 0;transform:translateZ(25px)'><div class=q></div></div></div>",
      kBase + " .t{width:50px;height:50px;overflow:hidden;perspective:100px;perspective-origin:0 0}"
              " .p{width:60px;height:60px;transform-style:preserve-3d;perspective:100px;perspective-origin:0 0}"
              " .m{width:60px;height:60px;transform-style:preserve-3d;transform-origin:0 0;transform:translateZ(25px)}"
              " .q{width:60px;height:60px;transform-origin:0 0;transform:translateZ(25px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 120, 120}));
  EXPECT_EQ(area(l.find(p.el("#b"))), (A{0, 0, 80, 80}));
  EXPECT_EQ(area(l.find(p.el("#c"))), (A{0, 0, 80, 80}));
  EXPECT_EQ(area(l.find(p.el("#d"))), (A{0, 0, 80, 80}));
  EXPECT_EQ(area(l.find(p.el("#e"))), (A{0, 0, 60, 60}));
  EXPECT_EQ(area(l.find(p.el("#f"))), (A{0, 0, 80, 80}));
}

// Every member of a context is taken, however many are waiting to be at once.
TEST(Transform, AWideContextTakesEveryMember) {
  std::string body = "<div id=a class=t><div class=p><div class=p>";
  for (int i = 0; i < 40; i++) {
    body += "<div class=m><div class=q style='transform:translateX(" + std::to_string(10 * i) + "px)'></div></div>";
  }
  Page p(body + "</div></div></div>",
      kBase + " .t{width:50px;height:50px;overflow:hidden} .p,.m{width:10px;transform-style:preserve-3d} .m{height:10px}"
              " .q{width:10px;height:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 400, 400}));
}

// A member of a 3D rendering context gives its perspective to the boxes whose parent element it is, and to no other: in
// #g the transformed atomic inline's parent element is an inline box, which is flat in .p's plane, so it stays 60px; as
// .p's child (#h) .p's perspective doubles it to 120px. Under a perspective a line passes through its own extent, the
// text included: in #k the text past the 50px line box reaches 100px in the box with the perspective, and so in the
// scroll container around it.
TEST(Transform, AMembersPerspectiveAndALinesOwnExtent) {
  Page p("<div id=g class=t><div class=r><div class=p><span><span class=z></span></span></div></div></div>"
         "<div id=h class=t><div class=r><div class=p><span class=z></span></div></div></div>"
         "<div id=k class=t><div style='perspective:100px;white-space:nowrap'>XXXXX</div></div>",
      kBase + " .t{width:50px;height:50px;overflow:hidden} .r,.p{width:50px;height:50px;transform-style:preserve-3d}"
              " .p{perspective:100px;perspective-origin:0 0}"
              " .z{display:inline-block;width:60px;height:60px;vertical-align:top;transform-origin:0 0;transform:translateZ(50px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(area(l.find(p.el("#g"))), (A{0, 0, 60, 60}));
  EXPECT_EQ(area(l.find(p.el("#h"))), (A{0, 0, 120, 120}));
  EXPECT_EQ(area(l.find(p.el("#k"))), (A{0, 0, 100, 50}));
}

// perspective-origin is an offset from the top-left of the reference box, and its percentages are of that box: under
// transform-box: content-box the vanishing point is at the content box's corner (20, 20), so the child there doubles to
// reach 140; about the border box's corner it would reach 160.
TEST(Transform, ThePerspectiveOriginIsInTheReferenceBox) {
  Page p("<div id=a class=t style='transform-box:content-box'><div class=q></div></div><div id=b class=t><div class=q></div></div>",
      kBase + " .t{width:100px;height:100px;padding:20px;overflow:hidden;perspective:100px;perspective-origin:0 0}"
              " .q{width:60px;height:60px;transform-origin:0 0;transform:translateZ(50px)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(area(l.find(p.el("#a"))), (A{0, 0, 140, 140}));
  EXPECT_EQ(area(l.find(p.el("#b"))), (A{0, 0, 160, 160}));
}

// What is not built is refused by name, with its step, and laid out as the initial value: a motion path that is a url(),
// whose geometry markup does not give layout (step `markup`), with a coord-box or without. With offset-path: none the
// other offset properties move nothing, and are not refused; nor is any other motion path, a 3D rendering context or a
// perspective over the transformed atomic inlines of a line.
TEST(Transform, WhatIsNotBuiltIsRefusedByName) {
  struct K {
    const char * html;
    const char * style;
    const char * feature;
  } cases[] = {
      {"<div id=a></div>", "#a{offset-path:url(#p)}", nullptr},
      {"<div id=a></div>", "#a{offset-path:url(#p) content-box}", nullptr},
      {"<div id=a></div>", "#a{offset-path:path('M0 0 H 10')}", nullptr},
      {"<div id=a></div>", "#a{offset-path:ray(45deg) padding-box}", nullptr},
      {"<div id=a></div>", "#a{transform-style:preserve-3d}", nullptr},
      {"<div id=a><span id=b style='display:inline-block;rotate:5deg'></span></div>", "#a{perspective:100px}", nullptr},
      {"<div id=a>X<span><span id=b style='display:inline-block;scale:2'></span></span></div>", "#a{perspective:100px}", nullptr},
      {"<div id=a></div>", "#a{offset-distance:10px;offset-rotate:30deg;offset-anchor:0 0;offset-position:10px 10px}", nullptr},
      {"<div id=a>X<span id=b style='display:inline-block'></span></div>", "#a{perspective:100px}", nullptr},
      {"<div id=a><div style='rotate:5deg'></div></div>", "#a{perspective:100px}", nullptr},
      {"<div id=a><span style='rotate:5deg'>X</span></div>", "#a{perspective:100px}", nullptr}, // an inline box takes none
  };
  for (const K & k : cases) {
    Page p(k.html, kBase + " " + k.style);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    if (k.feature) {
      ASSERT_EQ(cx.refused.features.size(), 1u) << k.style;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.style;
    }
    else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.html << k.style;
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
