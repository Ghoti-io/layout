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

// Overflow (design.md §12, step 3.6): scroll containers, their scrollbar gutters and `auto` scrollbars, the scrollable
// overflow every fragment carries (CSS Overflow 3, 2.2), the overflow clip edge (CSS Overflow 4), and the viewport's
// overflow (3.3). The environment gives a 15px scrollbar and a 10px thin one; text is set in Ahem (every glyph a 1em
// square), so every expected length is worked by hand.

#include "test_helpers.h"

#include <cstdint>
#include <string>
#include <utility>

namespace {

GLAY_Environment env(double thick = 15, double thin = 10, double w = 1280, double h = 800) {
  GLAY_Environment e = viewport(w, h);
  e.scrollbar_thickness = U(thick);
  e.scrollbar_thin_thickness = U(thin);
  return e;
}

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
  // The fragment of `node`'s box (its first), and where its border box lies in the ICB (horizontal-tb ltr only).
  const GLAY_Fragment * find(const void * node, int32_t * x = nullptr, int32_t * y = nullptr) const {
    return walk(icb(), node, 0, 0, x, y);
  }
  static const GLAY_Fragment * walk(const GLAY_Fragment * f, const void * node, int32_t ox, int32_t oy, int32_t * x, int32_t * y) {
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalOffset o = glay_fragment_child_offset(f, i);
      int32_t kx = ox + glay_unit_to_raw(o.inline_offset), ky = oy + glay_unit_to_raw(o.block_offset);
      const GLAY_Box * b = glay_fragment_box(k);
      if (b && glay_box_node(b) == node && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
        if (x) {
          *x = kx;
        }
        if (y) {
          *y = ky;
        }
        return k;
      }
      if (const GLAY_Fragment * r = walk(k, node, kx, ky, x, y)) {
        return r;
      }
    }
    return nullptr;
  }
};

void lay(Context & cx, Laid & out, const GLAY_Environment & e = env()) {
  GLAY_Error err{};
  GLAY_Result r = glay_context_layout(cx.c, &e, &out.result, &err);
  ASSERT_EQ(r, GLAY_OK) << (err.message ? err.message : "") << " " << (err.field ? err.field : "");
}

// The scrolling area's size (scrollWidth, scrollHeight) and the scrollport's (clientWidth, clientHeight), px.
struct Scroll {
  double sw, sh, cw, ch;
};

Scroll scroll_of(const GLAY_Fragment * f) {
  GLAY_LogicalRect a{};
  const GLAY_FragmentScroll * s = glay_fragment_scroll(f);
  EXPECT_TRUE(s && s->scroll_container);
  EXPECT_TRUE(glay_fragment_scrolling_area(f, &a));
  if (!s) {
    return Scroll{-1, -1, -1, -1};
  }
  return Scroll{glay_unit_to_px(a.size.inline_size), glay_unit_to_px(a.size.block_size), glay_unit_to_px(s->scrollport.size.inline_size),
      glay_unit_to_px(s->scrollport.size.block_size)};
}

double W(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).inline_size) : -1;
}
double H(const GLAY_Fragment * f) {
  return f ? glay_unit_to_px(glay_fragment_size(f).block_size) : -1;
}

const std::string kBase = "body{font:20px/1 Ahem}";

} // namespace

TEST(Overflow, ARootWithNoBoxLeavesTheViewportsOverflowItsOwn) {
  // Nothing is in the initial containing block, so what it scrolls over is itself.
  Page p("<div></div>", "html{display:none}");
  Context cx(p);
  Laid l;
  lay(cx, l);
  GLAY_LogicalRect o = glay_fragment_overflow(l.icb());
  EXPECT_EQ(glay_unit_to_px(o.offset.inline_offset), 0);
  EXPECT_EQ(glay_unit_to_px(o.offset.block_offset), 0);
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 1280);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 800);
}

// ---- the scrollbar gutters ----

// A `scroll` scrollbar always takes its gutter, between the border and the padding (CSS Overflow 3, scrollbar-gutter):
// the content box is 100 - 15 wide, and a child fills it; at the block end the inline-axis scrollbar's gutter is inside
// the definite height, so the scrollport is 50 - 15 tall.
TEST(Overflow, ScrollTakesItsGutterInsideTheSize) {
  Page p("<div id=a><div id=b>X</div></div><div id=c><div id=d>X</div></div>",
      kBase + "#a{width:100px;height:50px;overflow:scroll} #c{width:100px;overflow-x:scroll;padding:5px;border:2px solid}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  ASSERT_NE(a, nullptr);
  EXPECT_EQ(W(a), 100);
  EXPECT_EQ(H(a), 50);
  EXPECT_EQ(W(l.find(p.el("#b"))), 85);
  const GLAY_FragmentScroll * s = glay_fragment_scroll(a);
  ASSERT_NE(s, nullptr);
  EXPECT_TRUE(s->inline_scrollbar);
  EXPECT_TRUE(s->block_scrollbar);
  EXPECT_EQ(s->inline_axis, GLAY_OVERFLOW_SCROLL);
  EXPECT_EQ(glay_unit_to_px(s->gutter_inline_end), 15);
  EXPECT_EQ(glay_unit_to_px(s->gutter_block_end), 15);
  EXPECT_EQ(glay_unit_to_px(s->gutter_inline_start), 0);
  Scroll sc = scroll_of(a);
  EXPECT_EQ(sc.cw, 85);
  EXPECT_EQ(sc.ch, 35);
  // overflow-x: scroll with an auto height: the content (20px), the gutter, the padding and border on top. Its y is
  // auto beside it (3.1), and its content does not overflow, so no scrollbar shows in y.
  const GLAY_Fragment * c = l.find(p.el("#c"));
  EXPECT_EQ(H(c), 20 + 15 + 10 + 4);
  EXPECT_EQ(W(l.find(p.el("#d"))), 100); // content-box sizing: the width is the content box
  EXPECT_FALSE(glay_fragment_scroll(c)->block_scrollbar);
  EXPECT_EQ(glay_fragment_scroll(c)->block_axis, GLAY_OVERFLOW_AUTO);
}

// A definite block size smaller than its scrollbar is the box's all the same, however it is given: the scrollbar takes its
// room out of the box and never adds to it. The room for the content is then none.
TEST(Overflow, AGutterThatDoesNotFitLeavesTheSize) {
  static const struct {
    const char * css;
    double h;
  } rows[] = {{"height:0", 0}, {"height:5px", 5}, {"height:20px", 20}, {"height:0;min-height:5px", 5}, {"height:0;padding:7px", 14},
      {"height:20px;padding:6px;box-sizing:border-box", 20}, {"height:5px;position:absolute", 5}, {"height:5px;display:flex", 5},
      {"height:5px;display:grid", 5}, {"max-height:5px", 5}, {"", 25}};
  for (const auto & k : rows) {
    SCOPED_TRACE(k.css);
    Page p("<div id=a><div id=b></div></div>", kBase + "#b{height:10px}#a{width:100px;overflow:scroll;" + k.css + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    const GLAY_Fragment * a = l.find(p.el("#a"));
    ASSERT_NE(a, nullptr);
    EXPECT_EQ(H(a), k.h);
    EXPECT_EQ(glay_unit_to_px(glay_fragment_scroll(a)->gutter_block_end), 15);
  }
}

// The lines and tracks of a flex or grid container held by a min or max height, or by calc-size(), are laid out in the content
// box less the scrollbar's gutter, as they are under a height: two 50px items are not in one 100px column a 15px scrollbar
// takes from (the pictures of both browsers; web-platform-tests' content-height-with-scrollbars).
TEST(Overflow, AGutterIsTakenFromTheSizeAMinOrMaxHoldsLinesAndTracksTo) {
  static const struct {
    const char * css;
    double x, y; // of the second item from the first's container
    double h;    // the container's height
  } rows[] = {
      {"display:flex;flex-flow:column wrap;align-content:flex-start;max-height:100px", 40, 0, 65},
      {"display:flex;flex-flow:column wrap;align-content:flex-start;max-height:115px", 0, 50, 115},
      {"display:flex;flex-flow:column wrap;align-content:flex-start;box-sizing:border-box;padding:5px;max-height:120px", 45, 5, 75},
      {"display:flex;flex-direction:column;justify-content:flex-end;min-height:200px", 0, 135, 200},
      {"display:flex;align-content:flex-end;flex-wrap:wrap;min-height:120px", 40, 55, 120},
      {"display:grid;justify-content:start;grid-auto-flow:column;grid-template-rows:repeat(auto-fill,50px);max-height:100px", 40, 0, 65},
      {"display:grid;justify-content:start;grid-auto-flow:column;grid-template-rows:repeat(auto-fill,50px);min-height:110px", 0, 50, 115},
      {"display:grid;justify-content:start;grid-auto-flow:column;align-content:end;min-height:120px", 40, 55, 120},
      {"display:flex;flex-direction:column;justify-content:flex-end;height:calc-size(auto, size + 30px)", 0, 80, 145},
      {"display:flex;align-content:flex-end;flex-wrap:wrap;height:calc-size(auto, size * 2)", 40, 65, 130},
      {"display:flex;flex-flow:column wrap;align-content:flex-start;contain:size;contain-intrinsic-size:100px;max-height:90px", 40, 0, 90}};
  for (const auto & k : rows) {
    SCOPED_TRACE(k.css);
    Page p("<div id=a><div></div><div id=b></div></div>", kBase + "#a>div{width:40px;height:50px;flex:none}#a{width:200px;overflow:scroll;" + k.css + "}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    int32_t ax = 0, ay = 0, bx = 0, by = 0;
    const GLAY_Fragment * a = l.find(p.el("#a"), &ax, &ay);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(l.find(p.el("#b"), &bx, &by), nullptr);
    EXPECT_EQ((bx - ax) / double(glay_unit_to_raw(U(1))), k.x);
    EXPECT_EQ((by - ay) / double(glay_unit_to_raw(U(1))), k.y);
    EXPECT_EQ(H(a), k.h);
  }
}

// `auto` shows a scrollbar once the content overflows the scrollport, and the box is laid out again around it: a child
// 200px tall in a 100px box makes the vertical scrollbar show, and the child's auto width becomes 100 - 15.
TEST(Overflow, AutoShowsWhenTheContentOverflows) {
  Page p("<div id=a><div id=b style='height:200px'></div></div><div id=c><div id=d>X</div></div>",
      kBase + "#a,#c{width:100px;height:100px;overflow:auto}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#b"))), 85);
  EXPECT_TRUE(glay_fragment_scroll(l.find(p.el("#a")))->block_scrollbar);
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#a")))->inline_scrollbar);
  Scroll a = scroll_of(l.find(p.el("#a")));
  EXPECT_EQ(a.sh, 200);
  EXPECT_EQ(a.cw, 85);
  EXPECT_EQ(W(l.find(p.el("#d"))), 100);
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#c")))->block_scrollbar);
}

// scrollbar-width (CSS Scrollbars 1): `thin` takes the environment's thin thickness, `none` takes no room and shows no
// scrollbar though the box still scrolls.
TEST(Overflow, ScrollbarWidthPicksTheThickness) {
  Page p("<div id=a><div id=b>X</div></div><div id=c><div id=d>X</div></div>",
      kBase + "#a,#c{width:100px;height:50px;overflow-y:scroll} #a{scrollbar-width:thin} #c{scrollbar-width:none}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#b"))), 90);
  EXPECT_EQ(W(l.find(p.el("#d"))), 100);
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#c")))->block_scrollbar);
  EXPECT_TRUE(glay_fragment_scroll(l.find(p.el("#c")))->scroll_container);
}

// scrollbar-gutter: stable reserves the block-axis scrollbar's gutter whenever the box scrolls, `hidden` too; with
// both-edges on the inline-start edge as well, which moves the content. In rtl the inline-end edge is the left.
TEST(Overflow, StableGutterIsReserved) {
  Page p("<div id=a><div id=b>X</div></div><div id=c><div id=d>X</div></div><div id=e><div id=f>X</div></div>",
      kBase + "#a,#c,#e{width:100px;height:50px;overflow:hidden;scrollbar-gutter:stable} #c{scrollbar-gutter:stable both-edges}"
              " #e{direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  int32_t x = 0;
  EXPECT_EQ(W(l.find(p.el("#b"), &x)), 85);
  EXPECT_EQ(x, 0);
  EXPECT_EQ(W(l.find(p.el("#d"), &x)), 70);
  EXPECT_EQ(x, px(15));
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#a")))->block_scrollbar); // hidden: room, no scrollbar
  // rtl: the logical offset is from the right edge, past the inline-end gutter on the left.
  EXPECT_EQ(W(l.find(p.el("#f"), &x)), 85);
  EXPECT_EQ(x, 0);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_scroll(l.find(p.el("#e")))->gutter_inline_end), 15);
}

// ---- the scrollable overflow ----

// A scroll container's scrolling area (CSS Overflow 3, 2.2): its in-flow children's margin boxes, as specified, with its
// end padding past them; a descendant's own overflow without it; a nested scroll container its border box only.
TEST(Overflow, TheScrollingAreaHoldsTheEndPadding) {
  Page p("<div id=a><div id=b></div></div>"
         "<div id=c><div id=d>XXXXXX</div></div>"
         "<div id=e><div id=f><div id=g></div></div></div>",
      kBase + "#a{width:100px;height:100px;overflow:hidden;padding:10px} #b{width:200px;height:200px;margin:5px}"
              " #c{width:100px;height:100px;overflow:hidden;padding:7px} #d{width:50px}"
              " #e{width:100px;height:100px;overflow:hidden} #f{width:50px;height:50px;overflow:hidden} #g{height:500px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // #b's margin box ends at 10 + 5 + 200 + 5 = 220, and the end padding takes it to 230, both ways.
  Scroll a = scroll_of(l.find(p.el("#a")));
  EXPECT_EQ(a.sw, 230);
  EXPECT_EQ(a.sh, 230);
  EXPECT_EQ(a.cw, 120);
  // #d's text overflows it to 7 + 120: #d's own overflow, which is not padded (its margin box ends at 57 + 7).
  Scroll c = scroll_of(l.find(p.el("#c")));
  EXPECT_EQ(c.sw, 127);
  // #f clips: what #e scrolls is #f's border box.
  Scroll e = scroll_of(l.find(p.el("#e")));
  EXPECT_EQ(e.sh, 100);
  EXPECT_EQ(scroll_of(l.find(p.el("#f"))).sh, 500);
}

// The margins at the content's end collapse (CSS 2 §8.3.1), and the scrollable overflow holds where they end together, not
// where each ends alone: #a's empty box's 50px and the 10px before it are 50px; #b's 30px before an empty box of 100px
// that holds one of -20px make 80px; #c's child ends in a margin of -50px, which comes off its own 100px.
TEST(Overflow, TheMarginsAtTheContentsEndCollapse) {
  Page p("<div id=a><div class=k></div><div id=a2></div></div><div id=b><div id=b1></div><div id=b2><div id=b3></div></div></div>"
         "<div id=c><div id=c1><div id=c2></div></div></div>",
      kBase + "#a,#b,#c{width:100px;height:50px;overflow:hidden} .k{height:100px;margin-bottom:10px} #a2{margin-bottom:50px}"
              " #b1{height:100px;margin-bottom:30px} #b2{margin-bottom:100px} #b3{margin-top:-20px}"
              " #c{padding:10px 0} #c1{margin-bottom:100px} #c2{height:200px;margin-bottom:-50px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(scroll_of(l.find(p.el("#a"))).sh, 150);
  EXPECT_EQ(scroll_of(l.find(p.el("#b"))).sh, 180);
  EXPECT_EQ(scroll_of(l.find(p.el("#c"))).sh, 270);
}

// A trimmed margin is still in a scroll container's scrollable overflow, as specified (which margin areas are is the UA's,
// CSS Overflow 3, 2.2; Chromium's choice): #o's last child ends at 60, its margin box at 90, and the two empty boxes
// after it move to 60, their margins (the larger, 40px) with them, so the in-flow content ends at 100; #x's end padding
// is added past its 90. #z's last child's margin box, ending at 120, is past the empty box's, moved to 70.
TEST(Overflow, ATrimmedMarginIsInTheScrollableOverflowAsSpecified) {
  Page p("<div id=o><div id=k></div><div id=e></div><div id=f></div></div><div id=x><div id=m></div></div>"
         "<div id=z><div id=n></div><div id=g></div></div>",
      kBase + "#o,#x{height:50px;overflow:hidden;margin-trim:block-end} #k{height:60px;margin-bottom:30px}"
              " #e{margin:40px 0} #f{margin:10px 0} #x{padding-bottom:4px}"
              " #z{height:50px;overflow:hidden;margin-trim:block-end} #n{height:60px;margin-bottom:60px} #g{margin:10px 0}"
              " #m{height:60px;margin-bottom:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(scroll_of(l.find(p.el("#o"))).sh, 100);
  EXPECT_EQ(scroll_of(l.find(p.el("#x"))).sh, 94);
  EXPECT_EQ(scroll_of(l.find(p.el("#z"))).sh, 120);
}

// A box that is not a scroll container scrolls nothing, and CSSOM View still gives it a scrolling area: its padding box and
// what it holds. Its own borders are not in it, as they are in glay_fragment_overflow(), which is what it adds to its
// ancestors'. #a holds nothing with an area; #b's child reaches 2px and 3px into the end borders; #c's clips nothing of it.
TEST(Overflow, ABoxThatScrollsNothingScrollsItsPaddingBoxAndWhatItHolds) {
  Page p("<div id=a><div id=k></div></div><div id=b><div id=m></div></div><div id=c><div id=n></div></div><div id=h></div>",
      kBase + "#a,#b,#c{width:200px;height:100px;border:5px solid} #k{position:relative;left:500px;top:300px}"
              " #m{width:202px;height:103px} #c{overflow:clip} #n{width:300px;height:300px} #h{overflow:hidden}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_LogicalRect padding{{U(5), U(5)}, {U(200), U(100)}};
  const struct {
    const char * box;
    double w, h;
  } cases[] = {{"#a", 200, 100}, {"#b", 202, 103}, {"#c", 300, 300}};
  for (const auto & c : cases) {
    GLAY_LogicalRect a{};
    ASSERT_EQ(glay_fragment_unscrolled_area(l.find(p.el(c.box)), &padding, &a, nullptr), GLAY_OK) << c.box;
    EXPECT_EQ(glay_unit_to_px(a.offset.inline_offset), 5) << c.box;
    EXPECT_EQ(glay_unit_to_px(a.size.inline_size), c.w) << c.box;
    EXPECT_EQ(glay_unit_to_px(a.size.block_size), c.h) << c.box;
  }
  GLAY_LogicalRect a{};
  EXPECT_EQ(glay_fragment_unscrolled_area(l.find(p.el("#h")), &padding, &a, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_unscrolled_area(l.find(p.el("#a")), nullptr, &a, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_unscrolled_area(nullptr, &padding, &a, nullptr), GLAY_ERR_INVALID);
}

// overflow-clip-margin is a length, multiplied by the effective zoom (CSS Viewport 1), for `overflow: clip` and for paint
// containment alike: 5px under zoom: 2 puts the clip edge 10px outside the 100px padding box.
TEST(Overflow, TheClipMarginIsZoomed) {
  Page p("<div id=a><div class=k></div></div><div id=b><div class=k></div></div>",
      kBase + "#a,#b{width:50px;height:50px;zoom:2;overflow-clip-margin:5px} #a{overflow:clip} #b{contain:paint}"
              " .k{width:300px;height:300px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  for (const char * id : {"#a", "#b"}) {
    GLAY_LogicalRect o = glay_fragment_overflow(l.find(p.el(id)));
    EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 110) << id;
    EXPECT_EQ(glay_unit_to_px(o.size.block_size), 110) << id;
  }
}

// overflow-clip-margin is `<visual-box> || <length>`: "Negative values shrink the box" (CSS Overflow 4), so -5px on a 100px
// padding box puts the clip edge 5px inside each side, so the 90px that remain are the box's overflow; it is not read as 0.
TEST(Overflow, ANegativeClipMarginShrinksTheClipEdge) {
  Page p("<div id=a><div class=k></div></div><div id=b><div class=k></div></div><div id=c><div class=k></div></div>",
      kBase + "#a,#b,#c{width:100px;height:100px;overflow:clip} #a{overflow-clip-margin:-5px} #b{overflow-clip-margin:content-box -5px}"
              " #c{overflow-clip-margin-left:-10px;overflow-clip-margin-right:3px} .k{width:300px;height:300px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  GLAY_LogicalRect o = glay_fragment_overflow(l.find(p.el("#a")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 90);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 90);
  o = glay_fragment_overflow(l.find(p.el("#b")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 90);
  o = glay_fragment_overflow(l.find(p.el("#c")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 93);
}

// A visible box's overflow is its border box and what its children add; `clip` cuts it at the overflow clip edge in the
// axis it clips (CSS Overflow 4, overflow-clip-margin: here the padding box outset by 5px) and leaves the other.
TEST(Overflow, ClipCutsOneAxis) {
  Page p("<div id=a><div id=b></div></div><div id=c><div id=d></div></div>",
      kBase + "#a,#c{width:100px;height:100px} #b,#d{width:300px;height:300px} #c{overflow-x:clip;overflow-clip-margin:5px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  GLAY_LogicalRect o = glay_fragment_overflow(l.find(p.el("#a")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 300);
  EXPECT_EQ(glay_fragment_scroll(l.find(p.el("#a"))), nullptr);
  const GLAY_Fragment * c = l.find(p.el("#c"));
  o = glay_fragment_overflow(c);
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 105);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 300);
  ASSERT_NE(glay_fragment_scroll(c), nullptr);
  EXPECT_FALSE(glay_fragment_scroll(c)->scroll_container);
  EXPECT_EQ(glay_fragment_scroll(c)->inline_axis, GLAY_OVERFLOW_CLIP);
  EXPECT_EQ(glay_fragment_scroll(c)->block_axis, GLAY_OVERFLOW_VISIBLE);
  GLAY_LogicalRect a{};
  EXPECT_FALSE(glay_fragment_scrolling_area(c, &a));
  // The body holds #a's 300px in x and #c's 300px in y from 100px down.
  o = glay_fragment_overflow(l.find(p.el("body")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 1280);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 400);
}

// A positioned box in a rendered legend is in no part of the content box: what contains it is the fieldset's padding box, the scrollbars' gutters
// and the room of the legend in it, and it does not scroll with the content.
TEST(Overflow, ABoxInALegendIsOutsideTheScroller) {
  Page p("<fieldset id=a><legend><div class=k></div><i id=b></i></legend><div id=c></div><i id=d></i></fieldset>",
      kBase + "fieldset{position:relative;margin:0;padding:0;border:10px solid;width:100px;overflow:scroll}legend{padding:0}.k{height:60px}#c{height:50px}"
              "i{position:absolute;top:0;left:0;right:0;bottom:0}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a")), * b = l.find(p.el("#b")), * d = l.find(p.el("#d"));
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(b).inline_size), 100);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(b).block_size), 115);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(d).inline_size), 85);
  EXPECT_EQ(glay_unit_to_px(glay_fragment_size(d).block_size), 50);
  size_t seen = 0;
  for (size_t i = 0; i < glay_fragment_child_count(a); i++) {
    const GLAY_Fragment * f = glay_fragment_child(a, i);
    const GLAY_LogicalOffset at = glay_fragment_child_offset(a, i);
    if (f == b || f == d) {
      EXPECT_EQ(glay_unit_to_px(at.inline_offset), 10);
      EXPECT_EQ(glay_unit_to_px(at.block_offset), f == b ? 10 : 60);
      EXPECT_EQ(glay_fragment_child_unscrolled(a, i), f == b);
      seen++;
    }
  }
  EXPECT_EQ(seen, 2u);
}

// The same where the scrollbar is at the left or both sides have a gutter, and with a default anchor box, for which the content's containing block is all that scrolls.
TEST(Overflow, ABoxInALegendKeepsThePaddingBox) {
  const std::string css = kBase + "fieldset{position:relative;margin:0;padding:0;border:0;width:100px;height:100px;overflow:scroll}legend{padding:0}"
                                  "#k{height:60px;anchor-name:--k}#c{height:200px}i{position:absolute;top:0;left:0;right:0;bottom:0;position-anchor:--k}";
  for (const char * dir : {"direction:ltr", "direction:rtl", "scrollbar-gutter:stable both-edges"}) {
    Page p(std::string("<fieldset id=a style='") + dir + "'><legend><div id=k></div><i id=b></i></legend><div id=c></div><i id=d></i></fieldset>", css);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    int32_t x = 0, y = 0;
    const GLAY_Fragment * b = l.find(p.el("#b"), &x, &y);
    EXPECT_EQ(glay_unit_to_px(glay_unit_from_raw(x, nullptr)), 0) << dir;
    EXPECT_EQ(glay_unit_to_px(glay_unit_from_raw(y, nullptr)), 0) << dir;
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(b).inline_size), 100) << dir;
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(b).block_size), 100) << dir;
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(l.find(p.el("#d"))).block_size), 200) << dir;
  }
}

// ---- the viewport ----

// The viewport takes the root's overflow, or the body's when the root's is visible (CSS Overflow 3, 3.3); visible is
// auto there. Content taller than the viewport shows its scrollbar, and the initial containing block is the viewport
// less it; the body's `hidden` goes to the viewport, which then shows none, and the body itself does not clip.
TEST(Overflow, TheViewportTakesTheRootsOrTheBodysOverflow) {
  {
    Page p("<div id=a style='height:1000px'></div>", kBase);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(W(l.icb()), 1265);
    EXPECT_TRUE(glay_fragment_scroll(l.icb())->block_scrollbar);
    EXPECT_EQ(W(l.find(p.el("#a"))), 1265);
    Scroll v = scroll_of(l.icb());
    EXPECT_EQ(v.sh, 1000);
    EXPECT_EQ(v.cw, 1265);
  }
  {
    Page p("<div id=a style='height:1000px'></div>", kBase + "body{overflow:hidden}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(W(l.icb()), 1280);
    EXPECT_FALSE(glay_fragment_scroll(l.icb())->block_scrollbar);
    EXPECT_EQ(glay_fragment_scroll(l.icb())->block_axis, GLAY_OVERFLOW_HIDDEN);
    EXPECT_EQ(glay_fragment_scroll(l.find(p.el("body"))), nullptr);
  }
  {
    // The root's own overflow wins over the body's, which is then the body's own.
    Page p("<div id=a style='height:1000px'></div>", kBase + "html{overflow:hidden} body{overflow:hidden;height:100px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(W(l.icb()), 1280);
    ASSERT_NE(glay_fragment_scroll(l.find(p.el("body"))), nullptr);
    EXPECT_EQ(glay_fragment_scroll(l.find(p.el("html"))), nullptr);
  }
}

// The root's border box, transformed wholly before the viewport's scroll origin, adds nothing to the viewport's scrollable
// overflow (CSS Overflow 3, 3.3), however far right it is; 1px within reach, it adds all of itself.
TEST(Overflow, TheRootWhollyBeforeTheScrollOriginAddsNothing) {
  for (auto [dy, sw] : {std::pair<int, double>{-600, 1280}, {-599, 3000 + 1280}}) {
    Page p("", kBase + "html{height:600px;transform:translate(3000px, " + std::to_string(dy) + "px)}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(scroll_of(l.icb()).sw, sw) << dy;
  }
}

// A change of the body's overflow is a change of the viewport's, which box generation reads: it rebuilds, and the
// layout is the one from scratch.
TEST(Overflow, RestylingTheBodysOverflowEqualsScratch) {
  Page live("<div id=a style='height:1000px'></div>", kBase + ".h{overflow:hidden}");
  Context cx(live);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(W(l.icb()), 1265);
  }
  GMARK_Tree_Node * body = live.el("body");
  ASSERT_EQ(gmark_tree_element_set_attribute(body, nullptr, nullptr, "class", "h", 1), GMARK_TREE_OK);
  GLAY_Change ch{body, GLAY_CHANGE_STYLE};
  live.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.icb()), 1280);
  EXPECT_EQ(W(l.find(live.el("#a"))), 1280);
}

// Whether a box is a scroll container decides its mode (an independent formatting context) and the scrollport an
// orthogonal flow inside it falls back on: a restyle that makes one rebuilds, and the layout is a layout's from scratch.
// The first case changes the mode as well; in the second the box is a flow root before and after, so its mode stays and
// only the space it gives its children changes: #b's fallback is #a's fixed height once #a scrolls.
TEST(Overflow, RestylingIntoAScrollContainerEqualsScratch) {
  for (int flow_root = 0; flow_root < 2; flow_root++) {
    SCOPED_TRACE(flow_root);
    Page live("<div id=a><div id=c style='margin-top:10px;height:5px'></div><div><div id=b>XX XX XX XX</div></div></div>",
        kBase + "#b{writing-mode:vertical-rl} .s{overflow:hidden;height:50px}" + (flow_root ? " #a{display:flow-root}" : ""));
    Context cx(live, false);
    int32_t ay = 0, cy = 0;
    {
      Laid l;
      ASSERT_NO_FATAL_FAILURE(lay(cx, l));
      l.find(live.el("#a"), nullptr, &ay);
      l.find(live.el("#c"), nullptr, &cy);
      EXPECT_EQ(cy - ay, flow_root ? 10 * 64 : 0); // the child's margin collapses through #a's top unless it is a root
      EXPECT_EQ(W(l.find(live.el("#b"))), 220);      // its height, its content: #a's is indefinite, and the viewport tall
      EXPECT_TRUE(cx.refused.features.empty());
    }
    GMARK_Tree_Node * a = live.el("#a");
    ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "s", 1), GMARK_TREE_OK);
    GLAY_Change ch{a, GLAY_CHANGE_STYLE};
    live.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    l.find(live.el("#a"), nullptr, &ay);
    l.find(live.el("#c"), nullptr, &cy);
    EXPECT_EQ(cy - ay, 10 * 64);
    EXPECT_EQ(W(l.find(live.el("#b"))), 50); // #a's scrollport, 50px, one "XX" to a column
    EXPECT_EQ(H(l.find(live.el("#b"))), 80);
    EXPECT_TRUE(cx.refused.features.empty());
    Context scratch(live, false);
    Laid s;
    ASSERT_NO_FATAL_FAILURE(lay(scratch, s));
    EXPECT_EQ(W(s.find(live.el("#b"))), W(l.find(live.el("#b"))));
  }
}

// An orthogonal flow whose containing block's block size is indefinite falls back on the nearest scrollport (CSS Writing
// Modes 4, 7.3.1), which the space carries down (GLAY_Scrollport) and the answer reports reading: #a's max-height is
// its scrollport's inner size, and a restyle that changes only that gives #m the same space but for its scrollport, so
// #m's kept layout must not be reused. #b (vertical: its inline size is its height) holds as many "XX" to a column as fit.
TEST(Overflow, AnOrthogonalFallbackIsKeyedOnTheScrollport) {
  Page live("<div id=a class=s><div id=m><div id=b>XX XX XX XX</div></div></div>",
      kBase + "#a{overflow:hidden} #b{writing-mode:vertical-rl} .s{max-height:50px} .t{max-height:100px}");
  Context cx(live, false);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(W(l.find(live.el("#b"))), 50);
    EXPECT_EQ(H(l.find(live.el("#b"))), 80);
  }
  GMARK_Tree_Node * a = live.el("#a");
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "t", 1), GMARK_TREE_OK);
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  live.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(live.el("#b"))), 100);
  EXPECT_EQ(H(l.find(live.el("#b"))), 40);
  Context scratch(live, false);
  Laid s;
  ASSERT_NO_FATAL_FAILURE(lay(scratch, s));
  EXPECT_EQ(W(s.find(live.el("#b"))), 100);
  EXPECT_EQ(H(s.find(live.el("#b"))), 40);
  EXPECT_TRUE(cx.refused.features.empty());
}

// A scrollport's size counts for that fallback where it is fixed, and a percentage of a definite size is not, as both
// pinned browsers have it (design.md): #a's max-height is 50% of #p's 100px, and #b falls back on the viewport's 800px;
// #c's, 50px, is a length. So it is of the containing block of an orthogonal flow, #h, whether or not it scrolls, and
// where #e, vertical, has it for its inline size: #f is horizontal, and #e's scrollport is turned into its block axis.
TEST(Overflow, APercentageIsNoFixedScrollport) {
  Page p("<div id=p><div id=a><div><div id=b>XX XX XX XX</div></div></div></div>"
         "<div id=c><div><div id=d>XX XX XX XX</div></div></div>"
         "<div id=q><div id=e><div id=f><div id=g>XX XX XX XX</div></div></div></div>"
         "<div id=r><div id=h><div id=i>XX XX XX XX</div></div></div>",
      kBase + "#p,#q,#r{height:100px} #a,#e,#h{max-height:50%} #c{max-height:50px} #a,#c,#e{overflow:hidden}"
              " #b,#d,#g,#e,#i{writing-mode:vertical-rl} #f{writing-mode:horizontal-tb}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#b"))), 220);
  EXPECT_EQ(H(l.find(p.el("#b"))), 20);
  EXPECT_EQ(W(l.find(p.el("#d"))), 50);
  EXPECT_EQ(H(l.find(p.el("#d"))), 80);
  EXPECT_EQ(W(l.find(p.el("#g"))), 220);
  EXPECT_EQ(H(l.find(p.el("#g"))), 20);
  EXPECT_EQ(W(l.find(p.el("#i"))), 220);
  EXPECT_EQ(H(l.find(p.el("#i"))), 20);
  EXPECT_TRUE(cx.refused.features.empty());
}

// Above every scroll container that fallback is the whole viewport, the room of its scrollbars included, as both pinned
// browsers have it: with the root's overflow `scroll`, or `auto` once #w overflows, the initial containing block is 15px
// shorter, but the vertical #b holds as many "XX" to a column as 800px fit, #c's height of 50% is 400px, and #g,
// horizontal in the vertical #f (whose width is its content's), has a width of 50% of 1280px.
TEST(Overflow, AnOrthogonalFallbackAboveEveryScrollContainerIsTheWholeViewport) {
  for (const char * root : {"scroll", "auto", "hidden"}) {
    SCOPED_TRACE(root);
    Page p("<div id=b>XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX XX</div>"
           "<div id=c>X</div><div id=w></div><div id=f><div id=g>X</div></div>",
        kBase + "html{overflow:" + root + "} #b,#c,#f{writing-mode:vertical-rl} #c{height:50%} #w{width:2000px;height:5px}"
                " #g{writing-mode:horizontal-tb;width:50%}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    bool bar = std::string(root) != "hidden";
    EXPECT_EQ(H(l.icb()), bar ? 785 : 800);
    EXPECT_EQ(W(l.find(p.el("#b"))), 800);
    EXPECT_EQ(W(l.find(p.el("#c"))), 400);
    EXPECT_EQ(W(l.find(p.el("#g"))), 640);
    EXPECT_TRUE(cx.refused.features.empty());
  }
}

// The root's intrinsic sizes read the same fallback: with `width: max-content` the root is measured first, and #b's
// contribution is its width, its columns of 15px "X"s. 27 fit in 800px (30 * 27 - 15), and 26 would in the 785px the
// forced scrollbar leaves, so the 54 take two columns, 30px, and not three.
TEST(Overflow, TheRootsMeasureFallsBackOnTheWholeViewport) {
  std::string words;
  for (int i = 0; i < 54; i++) {
    words += i ? " X" : "X";
  }
  Page p("<div id=b>" + words + "</div>", "body{font:15px/1 Ahem;margin:0} html{overflow:scroll;width:max-content} "
                                          "#b{writing-mode:vertical-rl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(H(l.find(p.el("#b"))), 30);
  EXPECT_EQ(W(l.find(p.el("html"))), 30);
  EXPECT_TRUE(cx.refused.features.empty());
}

// "Border boxes with zero area do not affect the scrollable overflow area" (CSS Overflow 3, 2.2); what is in one does.
TEST(Overflow, WhatHasNoAreaIsNotScrolledTo) {
  const struct {
    const char * box;
    double sw, sh;
  } cases[] = {
      {"<p style='position:absolute;top:300px;left:300px;width:0;height:0'></p>", 100, 50},
      {"<p style='position:absolute;top:300px;left:300px;width:10px;height:0'></p>", 100, 50},
      {"<p style='position:absolute;top:300px;left:300px;width:0;height:10px'></p>", 100, 50},
      {"<p style='position:absolute;top:300px;left:300px;width:1px;height:1px'></p>", 301, 301},
      {"<p style='position:absolute;top:300px;left:300px;width:0;height:0'><span style='display:inline-block'></span></p>", 100, 50},
      {"<p style='position:absolute;top:300px;left:300px;width:0;height:0'><b style='display:block;width:10px;height:10px;margin-left:-80px'></b></p>", 300, 310},
      {"<p style='width:10px;height:10px;transform:translate(300px,300px) scaleX(0)'></p>", 100, 50},
      {"<p style='width:10px;height:0;transform:translate(300px,300px) rotate(90deg)'></p>", 100, 50},
      {"<p style='transform-style:preserve-3d;transform:translateZ(0)'><b style='display:block;width:0;height:10px;transform:translate(300px,300px)'></b></p>", 100, 50},
      {"X<span style='position:relative;left:300px;top:200px'></span>", 100, 50},
      {"<p style='width:0;height:120px'></p>", 100, 120}, /* in flow: the content reaches there */
      {"<p style='height:0'><b style='display:block;width:0;height:120px'></b></p>", 100, 50},
  };
  for (const auto & c : cases) {
    Page p("<div id=s>" + std::string(c.box) + "</div>", kBase + "p{margin:0}#s{overflow:scroll;scrollbar-width:none;position:relative;width:100px;height:50px}");
    Context cx(p);
    Laid l;
    lay(cx, l);
    const Scroll s = scroll_of(l.find(p.el("#s")));
    EXPECT_EQ(s.sw, c.sw) << c.box;
    EXPECT_EQ(s.sh, c.sh) << c.box;
  }
}

// Text past its line in a right-to-left scroll container runs past the line's inline end, its left: the scrolling area
// holds it from the scrollport's inline start, so it is the text's 160px wide, and starts at the scrollport's start.
TEST(Overflow, TextPastAnRtlLineIsScrollableOverflow) {
  Page p("<div id=a>XXXXXXXX</div>", kBase + "#a{width:100px;height:50px;overflow:hidden;direction:rtl;white-space:nowrap}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  ASSERT_NE(a, nullptr);
  GLAY_LogicalRect area{};
  ASSERT_TRUE(glay_fragment_scrolling_area(a, &area));
  EXPECT_EQ(glay_unit_to_px(area.size.inline_size), 160);
  EXPECT_EQ(glay_unit_to_px(area.offset.inline_offset), 0);
}

// ---- intrinsic sizes ----

// An inline-block's shrink-to-fit width holds a `scroll` gutter and a stable one always, and an `auto` scrollbar's where
// it shows: CSS Overflow 3, 5.1, "When the box is intrinsically sized, this reserved space is added to the size of its
// contents", the UA starting "with the assumption that no scrollbars are needed" and recalculating "if it turns out they
// are". #c's 40px of text is 20px tall in its 10px height, so its scrollbar shows: 55px. #d's fits, so it is 40px with
// none. Each intrinsic size is the box's size at that constraint: #e's text "XX XX" is one 20px line at its 100px
// max-content size, which fits its 20px height, and two at its 40px min-content size, which do not, so its min-content
// size is 55px and in a container of no width it is 55px wide, its scrollbar showing. The gutter is part of the box's
// intrinsic size, so #f, an inline-block around #g (as #c), is as wide as #g is.
TEST(Overflow, AnIntrinsicSizeHoldsTheGutterOfAScrollbarThatShows) {
  Page p("<div><span id=a class=ib>X</span></div><div><span id=b class=ib>X</span></div><div><span id=c class=ib>XX</span></div>"
         "<div><span id=d class=ib>XX</span></div><div style='width:0'><span id=e class=ib>XX XX</span></div>"
         "<div><span id=f class=ib><span id=g class=ib>XX</span></span></div>",
      kBase + ".ib{display:inline-block} #a{overflow-y:scroll} #b{overflow:hidden;scrollbar-gutter:stable}"
              " #c,#g{overflow:auto;height:10px} #d{overflow:auto;height:20px} #e{overflow:auto;height:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#a"))), 35);
  EXPECT_EQ(W(l.find(p.el("#b"))), 35);
  EXPECT_EQ(W(l.find(p.el("#c"))), 55);
  EXPECT_TRUE(glay_fragment_scroll(l.find(p.el("#c")))->block_scrollbar);
  EXPECT_EQ(W(l.find(p.el("#d"))), 40);
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#d")))->block_scrollbar);
  EXPECT_EQ(W(l.find(p.el("#e"))), 55);
  EXPECT_TRUE(glay_fragment_scroll(l.find(p.el("#e")))->block_scrollbar);
  EXPECT_EQ(W(l.find(p.el("#f"))), 55);
  EXPECT_EQ(W(l.find(p.el("#g"))), 55);
}

// Under size containment the scrollbar is never "a consequence of contain-intrinsic-size", but the box is "sized as if it
// generated those scrollbar(s)" when content of that size would overflow it (CSS Sizing 4, 5.2.2, and its examples):
// #a, 100px by 100px of estimated content in a 50px height, is 115px wide and shows no scrollbar, its content being
// empty; #b, with no height, holds the estimate and is 100px wide; #c's estimate fits its 120px max-height and #d's
// overflows its 50px one; #e's min-height of 200px wins over its max-height (CSS 2, 10.7); #f's height holds the
// estimate and the 15px of its horizontal scrollbar.
TEST(Overflow, ASizeContainedBoxIsSizedForTheScrollbarItsEstimateWouldShow) {
  Page p("<div><span id=a class=ib></span></div><div><span id=b class=ib></span></div><div><span id=c class=ib></span></div>"
         "<div><span id=d class=ib></span></div><div><span id=e class=ib></span></div><div><span id=f class=ib></span></div>",
      kBase + ".ib{display:inline-block;overflow:auto;contain:size;contain-intrinsic-size:100px 100px} #a{height:50px}"
              " #c{max-height:120px} #d{max-height:50px} #e{max-height:50px;min-height:200px} #f{overflow-x:scroll}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#a"))), 115);
  EXPECT_FALSE(glay_fragment_scroll(l.find(p.el("#a")))->block_scrollbar);
  EXPECT_EQ(W(l.find(p.el("#b"))), 100);
  EXPECT_EQ(W(l.find(p.el("#c"))), 100);
  EXPECT_EQ(W(l.find(p.el("#d"))), 115);
  EXPECT_EQ(W(l.find(p.el("#e"))), 100);
  EXPECT_EQ(W(l.find(p.el("#f"))), 100);
}

// An orthogonal box's intrinsic inline size is its height, which the gutter of its `auto` horizontal scrollbar (its
// block axis's) is added to where that scrollbar shows: at its min-content height, 40px, its three 20px columns of "XX"
// overflow its 45px width, so `height: min-content` is 55px; at its max-content height, 160px, the one column fits.
TEST(Overflow, AnOrthogonalBoxsIntrinsicSizeHoldsItsScrollbarsGutter) {
  Page p("<div><span id=a class=ib>XX XX XX</span></div><div><span id=b class=ib>XX XX XX</span></div>",
      kBase + ".ib{display:inline-block;overflow:auto;writing-mode:vertical-rl;width:45px} #a{height:min-content}"
              " #b{height:max-content}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(W(l.find(p.el("#a"))), 55); // (its own inline size: the height)
  EXPECT_EQ(W(l.find(p.el("#b"))), 160);
}

// ---- what is refused ----

// Where the scrollbars go outside horizontal-tb, which is UA defined (CSS Overflow 3, 3: "whether scrollbars appear on
// the start or end edge of the box, is UA defined"): the horizontal one at the bottom, the inline-end or inline-start
// edge as the inline axis runs; the vertical one at the right, but at the left in vertical-rl and sideways-rl where the
// environment says so (GLAY_SCROLLBAR_RL_LEFT). A gutter at the block-start edge moves the content after it.
TEST(Overflow, ScrollbarPlacementInVerticalModes) {
  struct Case {
    const char * mode;
    uint32_t placement;
    int inline_start, inline_end, block_start, block_end; // the gutters
  };
  const Case cases[] = {
      {"writing-mode:vertical-rl", 0, 0, 15, 15, 0},
      {"writing-mode:vertical-rl", GLAY_SCROLLBAR_RL_LEFT, 0, 15, 0, 15},
      {"writing-mode:vertical-rl;direction:rtl", 0, 15, 0, 15, 0},
      {"writing-mode:vertical-lr", GLAY_SCROLLBAR_RL_LEFT, 0, 15, 0, 15},
      {"writing-mode:vertical-lr;direction:rtl", 0, 15, 0, 0, 15},
      {"writing-mode:sideways-rl", 0, 0, 15, 15, 0},
      {"writing-mode:sideways-rl", GLAY_SCROLLBAR_RL_LEFT, 0, 15, 0, 15},
      {"writing-mode:sideways-lr", 0, 15, 0, 0, 15},
      {"writing-mode:sideways-lr;direction:rtl", 0, 0, 15, 0, 15},
      // Only the viewport's bit: a box's stays at the right.
      {"writing-mode:vertical-rl", GLAY_SCROLLBAR_RL_LEFT_VIEWPORT, 0, 15, 15, 0},
  };
  for (const Case & k : cases) {
    Page p("<div id=a><div id=b></div></div>", kBase + "#a{width:100px;height:60px;overflow:scroll;" + k.mode + "} #b{block-size:10px}");
    Context cx(p);
    Laid l;
    GLAY_Environment e = env();
    e.scrollbar_placement = k.placement;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l, e));
    const GLAY_Fragment * a = l.find(p.el("#a"));
    ASSERT_NE(a, nullptr);
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(a);
    ASSERT_NE(sc, nullptr);
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_inline_start), px(k.inline_start)) << k.mode << " " << k.placement;
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_inline_end), px(k.inline_end)) << k.mode << " " << k.placement;
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_block_start), px(k.block_start)) << k.mode << " " << k.placement;
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_block_end), px(k.block_end)) << k.mode << " " << k.placement;
    // #b is at the content box's start, after any start gutter, and as long as the content box is.
    for (size_t i = 0; i < glay_fragment_child_count(a); i++) {
      if (glay_box_node(glay_fragment_box(glay_fragment_child(a, i))) == p.el("#b")) {
        GLAY_LogicalOffset o = glay_fragment_child_offset(a, i);
        EXPECT_EQ(glay_unit_to_px(o.inline_offset), k.inline_start) << k.mode;
        EXPECT_EQ(glay_unit_to_px(o.block_offset), k.block_start) << k.mode;
        EXPECT_EQ(glay_unit_to_px(glay_fragment_size(glay_fragment_child(a, i)).inline_size), 45) << k.mode;
      }
    }
  }
}

// The viewport's scrollbars in a vertical principal writing mode, an `auto` one found in layout as well: at the right
// by default, and the horizontal one at the bottom; the initial containing block is the viewport less them.
TEST(Overflow, TheViewportsScrollbarsInVerticalRl) {
  Page p("<div id=a style='inline-size:2000px;block-size:10px'></div>", kBase + "html,body{writing-mode:vertical-rl}");
  for (uint32_t placement : {0u, (uint32_t)GLAY_SCROLLBAR_RL_LEFT_VIEWPORT}) {
    Context cx(p);
    Laid l;
    GLAY_Environment e = env();
    e.scrollbar_placement = placement;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l, e));
    const GLAY_FragmentScroll * sc = glay_fragment_scroll(l.icb());
    ASSERT_NE(sc, nullptr);
    EXPECT_TRUE(sc->inline_scrollbar);
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_block_start), px(placement ? 0 : 15));
    EXPECT_EQ(glay_unit_to_raw(sc->gutter_block_end), px(placement ? 15 : 0));
    EXPECT_EQ(glay_unit_to_px(glay_fragment_size(l.icb()).block_size), 1265);
  }
}

// The fragment's record is validated as it is set.
TEST(Overflow, TheScrollRecordIsValidated) {
  GMARK_CSS_Flow flow{};
  GLAY_FragmentBuilder * b = nullptr;
  ASSERT_EQ(glay_fragment_builder_create(glay_allocator_default(), nullptr, &flow, &b, nullptr), GLAY_OK);
  GLAY_FragmentScroll s{};
  s.scroll_container = true;
  s.scrollport.size.inline_size = U(-1);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, &s, nullptr), GLAY_ERR_INVALID);
  s.scrollport.size.inline_size = U(10);
  s.gutter_block_end = U(-1);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, &s, nullptr), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, nullptr, nullptr), GLAY_ERR_INVALID);
  s.gutter_block_end = U(0);
  s.scrollport.size.block_size = U(20);
  EXPECT_EQ(glay_fragment_builder_set_scroll(b, &s, nullptr), GLAY_OK);
  GLAY_LogicalSize size{U(10), U(20)};
  ASSERT_EQ(glay_fragment_builder_set_size(b, size, nullptr), GLAY_OK);
  GLAY_LogicalRect o{{U(0), U(-5)}, {U(30), U(40)}};
  ASSERT_EQ(glay_fragment_builder_set_overflow(b, o, nullptr), GLAY_OK);
  GLAY_Fragment * f = nullptr;
  ASSERT_EQ(glay_fragment_builder_finish(b, &f, nullptr), GLAY_OK);
  GLAY_LogicalRect a{};
  ASSERT_TRUE(glay_fragment_scrolling_area(f, &a));
  // Grown to the overflow's end sides, not its start: 30 wide, and 35 tall (40 from -5).
  EXPECT_EQ(glay_unit_to_px(a.size.inline_size), 30);
  EXPECT_EQ(glay_unit_to_px(a.size.block_size), 35);
  EXPECT_EQ(glay_unit_to_px(a.offset.block_offset), 0);
  glay_fragment_unref(f);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
