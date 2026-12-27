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

// The layout context over a Markup page with the HTML Standard's user-agent sheet: box generation, block layout
// (CSS 2 §10.3.3, §10.6.3, §10.7, §8.3.1), the refusals, and the result cache against a layout from scratch
// (design.md §12). Every expected length is worked from the section it names, not read off the implementation.

#include <algorithm>
#include <gtest/gtest.h>

#include <ghoti.io/layout/layout.h>
#include <ghoti.io/markup/css.h>
#include <ghoti.io/markup/html.h>
#include <ghoti.io/markup/tree.h>

#include "test_helpers.h"

extern "C" {
#include "../../src/flow/quotes_internal.h"
}

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace {

// The boxes of ::before and ::after found by the last walk, by originating element and pseudo-element.
std::map<std::pair<const void *, int>, Rect> g_pseudo;
// The generated text of every pseudo-element box under a laid-out box (a ::marker has no fragment), "<null>" for none.
std::map<std::pair<const void *, int>, std::string> g_text;

void texts_under(const GLAY_Box * b) {
  for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
    if (glay_box_pseudo(k) != GLAY_PSEUDO_NONE) {
      size_t n = 0;
      const char * t = glay_box_text(k, &n);
      g_text[{glay_box_node(k), int(glay_box_pseudo(k))}] = t ? std::string(t, n) : std::string("<null>");
    }
  }
}

// Walk the fragment tree, turning each child's logical rectangle into a physical one in its parent's.
void walk(const GLAY_Fragment * f, int32_t ox, int32_t oy, std::map<const void *, Rect> & out) {
  const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
  GLAY_LogicalSize own = glay_fragment_size(f);
  bool horizontal = glay_flow_inline_is_horizontal(flow);
  GLAY_Unit pw = horizontal ? own.inline_size : own.block_size;
  GLAY_Unit ph = horizontal ? own.block_size : own.inline_size;
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    GLAY_LogicalRect lr{};
    lr.offset = glay_fragment_child_offset(f, i);
    lr.size = glay_fragment_size_in(k, flow);
    GLAY_PhysicalRect pr{};
    bool c = false;
    EXPECT_EQ(glay_logical_to_physical(flow, pw, ph, &lr, &pr, &c), GLAY_OK);
    Rect r{ox + glay_unit_to_raw(pr.x), oy + glay_unit_to_raw(pr.y), glay_unit_to_raw(pr.width), glay_unit_to_raw(pr.height)};
    const GLAY_Box * b = glay_fragment_box(k);
    if (b) {
      texts_under(b);
    }
    if (b && glay_box_node(b) && glay_box_pseudo(b) == GLAY_PSEUDO_NONE) {
      out[glay_box_node(b)] = r;
    }
    else if (b && glay_box_node(b)) {
      g_pseudo[{glay_box_node(b), int(glay_box_pseudo(b))}] = r;
    }
    walk(k, r.x, r.y, out);
  }
}

std::map<const void *, Rect> layout(Context & cx, const GLAY_Environment & env, GLAY_Result want = GLAY_OK,
    GLAY_Error * err = nullptr) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  std::map<const void *, Rect> out;
  g_pseudo.clear();
  g_text.clear();
  GLAY_Result r = glay_context_layout(cx.c, &env, &res, &e);
  EXPECT_EQ(r, want) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (err) {
    *err = e;
  }
  if (r == GLAY_OK) {
    walk(glay_layout_result_fragment(res), 0, 0, out);
    glay_layout_result_unref(res);
  }
  return out;
}


} // namespace

// ---- CSS 2 §10.3.3: widths and inline margins ----

TEST(BlockInline, AutoWidthFillsTheContainingBlock) {
  Page p("<div id=a></div>", "#a{margin:10px 20px;border:3px solid;padding:5px 7px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  // width = 1280 - 2*20 - 2*3 - 2*7 content, so the border box is 1240 wide; no content, so 3+5+5+3 tall.
  EXPECT_EQ(boxes[p.el("#a")], R(20, 10, 1240, 16));
}

TEST(BlockInline, OverConstrainedIgnoresTheInlineEndMargin) {
  Page p("<div id=c><div id=a></div></div><div id=r><div id=b></div></div>",
      "#c,#r{width:600px} #r{direction:rtl} #a,#b{width:300px;margin-left:10px;margin-right:10px;height:1px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")], R(10, 0, 300, 1));
  // rtl: the inline-start margin is the right one, so the box sits 10px from the right edge.
  EXPECT_EQ(boxes[p.el("#b")], R(600 - 10 - 300, 1, 300, 1));
}

TEST(BlockInline, AutoMarginsCenterAndAnOddRemainderGoesToTheEnd) {
  Page p("<div id=a></div><div id=b></div><div id=c></div>",
      "div{height:1px} #a{width:300px;margin:0 auto} #b{width:300.015625px;margin:0 auto} "
      "#c{width:300px;margin-left:auto;margin-right:40px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")], R(490, 0, 300, 1));
  // 1280 px less 19201/64 px leaves 62719/64: the start half is truncated to 31359/64.
  EXPECT_EQ(boxes[p.el("#b")].x, 31359);
  EXPECT_EQ(boxes[p.el("#c")], R(1280 - 40 - 300, 2, 300, 1));
}

TEST(BlockInline, NegativeMarginsWidenAnAutoWidth) {
  Page p("<div id=c><div id=a></div></div>", "#c{width:400px;margin-left:100px} #a{margin-left:-30px;margin-right:-50px;height:1px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")], R(70, 0, 480, 1));
}

TEST(BlockInline, MinWinsOverMaxAndBothBoundWidth) {
  Page p("<div id=a></div><div id=b></div><div id=d></div>",
      "div{height:1px} #a{width:500px;max-width:300px;min-width:400px} #b{width:100px;min-width:150px} #d{width:900px;max-width:250px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")].w, px(400));
  EXPECT_EQ(boxes[p.el("#b")].w, px(150));
  EXPECT_EQ(boxes[p.el("#d")].w, px(250));
}

TEST(BlockInline, BorderBoxSizingAndPercentages) {
  Page p("<div id=a></div><div id=c><div id=t></div><div id=q></div></div>",
      "#a{box-sizing:border-box;width:200px;height:100px;border:10px solid;padding:5px 15px} "
      "#c{width:1000px} #t{width:33.3333333%;height:10px} #q{width:50%;padding:10% 2%}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")], R(0, 0, 200, 100));
  // 33.3333333% of 1000 px is 333.333333 px, truncated to 21333/64 (design.md §2, rule 1).
  EXPECT_EQ(boxes[p.el("#t")].w, 21333);
  // Padding percentages are of the containing block's inline size: 2% and 10% of 1000 px.
  EXPECT_EQ(boxes[p.el("#q")], R(0, 110, 500 + 40, 200));
}

// ---- CSS 2 §10.6.3, §10.5, §10.7: heights ----

TEST(BlockHeight, AutoHeightEndsAtTheLastChildsMargin) {
  Page p("<div id=a><div id=b></div><div id=d></div></div>",
      "#a{border:2px solid;padding:4px} #b{height:30px;margin:5px 0} #d{height:50px;margin:6px 0}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  // 5 + 30 + max(5,6) + 50 + 6 inside the padding: 97, plus 2*(2+4).
  EXPECT_EQ(boxes[p.el("#a")].h, px(109));
  EXPECT_EQ(boxes[p.el("#b")].y, px(2 + 4 + 5));
  EXPECT_EQ(boxes[p.el("#d")].y, px(2 + 4 + 5 + 30 + 6));
}

TEST(BlockHeight, APercentageOfAnIndefiniteHeightIsAuto) {
  Page p("<div id=a><div id=b></div></div><div id=c><div id=d></div></div>",
      "#a{} #b{height:50%;min-height:10%;max-height:5%} #c{height:200px} #d{height:50%;min-height:10%;max-height:30%}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  // Under #a the percentages are auto, 0 and none: no content, so zero tall.
  EXPECT_EQ(boxes[p.el("#b")].h, 0);
  // Under #c: 100 px, capped at 60.
  EXPECT_EQ(boxes[p.el("#d")].h, px(60));
}

TEST(BlockHeight, TheRootsPercentageIsOfTheViewport) {
  Page p("<div id=a></div>", "html{height:50%} body{height:100%} #a{height:25%}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#a")].h, px(100));
}

// ---- CSS 2 §8.3.1: margin collapsing ----

TEST(MarginCollapse, AdjacentSiblings) {
  Page p("<div id=b></div><div id=d></div><div id=e></div><div id=f></div><div id=g></div><div id=h></div>",
      "div{height:20px} #b{margin-bottom:20px} #d{margin-top:30px;margin-bottom:30px} #e{margin-top:-10px;margin-bottom:-15px} "
      "#f{margin-top:-25px} #g{margin-bottom:5px} #h{margin-top:-5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#d")].y, px(20 + 30));
  EXPECT_EQ(boxes[p.el("#e")].y, px(70 + 30 - 10));          // the largest positive plus the most negative
  EXPECT_EQ(boxes[p.el("#f")].y, px(110 - 25));              // both negative: the most negative
  EXPECT_EQ(boxes[p.el("#h")].y, boxes[p.el("#g")].y + px(20)); // they cancel
}

TEST(MarginCollapse, ParentAndFirstChildUnlessPaddingSeparatesThem) {
  Page p("<div id=p><div id=k></div></div><div id=q><div id=m></div></div>",
      "#p,#q{margin-top:10px} #q{padding-top:1px} #k,#m{height:20px;margin-top:25px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  // 10 and 25 collapse to 25 outside #p; #k's border box starts at #p's.
  EXPECT_EQ(boxes[p.el("#p")], R(0, 25, 1280, 20));
  EXPECT_EQ(boxes[p.el("#k")].y, px(25));
  // #q's padding keeps them apart: #q at 45 + 10, #m after the padding and its own margin.
  EXPECT_EQ(boxes[p.el("#q")].y, px(45 + 10));
  EXPECT_EQ(boxes[p.el("#m")].y, px(55 + 1 + 25));
  EXPECT_EQ(boxes[p.el("#q")].h, px(1 + 25 + 20));
}

TEST(MarginCollapse, LastChildAndAnAutoHeightParent) {
  Page p("<div id=p><div id=k></div></div><div id=d></div><div id=q><div id=m></div></div><div id=e></div>",
      "#p{margin-bottom:10px} #k{height:20px;margin-bottom:25px} #d{height:5px} "
      "#q{height:40px;margin-bottom:10px} #m{height:20px;margin-bottom:25px} #e{height:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#p")].h, px(20));
  EXPECT_EQ(boxes[p.el("#d")].y, px(20 + 25));
  // A height that is not auto keeps the child's margin inside: #e is #q's 40 plus #q's own 10 below.
  EXPECT_EQ(boxes[p.el("#e")].y, boxes[p.el("#q")].y + px(40 + 10));
}

TEST(MarginCollapse, ThroughAnEmptyBlock) {
  Page p("<div id=b></div><div id=e></div><div id=d></div>",
      "#b{height:20px;margin-bottom:10px} #e{margin:15px 0 35px} #d{height:20px;margin-top:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  // 10, 15, 35 and 5 all adjoin: 35.
  EXPECT_EQ(boxes[p.el("#d")].y, px(20 + 35));
  // #e sits as if it had a bottom border: after 10 and 15 collapsed.
  EXPECT_EQ(boxes[p.el("#e")], R(0, 20 + 15, 1280, 0));
}

TEST(MarginCollapse, AFlowRootKeepsItsChildrensMargins) {
  Page p("<div id=f><div id=k></div></div><div id=g><div id=m></div></div>",
      "#f{display:flow-root;margin-top:10px} #k{height:20px;margin:25px 0} #g{min-height:1px} #m{margin:30px 0}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#f")], R(0, 10, 1280, 25 + 20 + 25));
  EXPECT_EQ(boxes[p.el("#k")].y, px(10 + 25));
  // A min-height that is not zero stops #g collapsing through, but its top still adjoins #m's margins.
  EXPECT_EQ(boxes[p.el("#g")].y, px(80 + 30));
  EXPECT_EQ(boxes[p.el("#g")].h, px(1));
}

// CSS 2 §10.7: a min-height or max-height that changes the tentative auto height applies the rules again with it as
// the computed height, which is not 'auto', so the last child's block-end margin no longer adjoins the parent's
// (§8.3.1) and stays inside: #p (min-height decides), #r (min-height decides, the margin would have overflowed it)
// and #s (max-height decides). Where the content decides (#q), the height is auto and the margin collapses past it.
TEST(MarginCollapse, AMinOrMaxHeightThatDecidesKeepsTheLastChildsMarginInside) {
  Page p("<div id=p><div id=k></div></div><div id=n></div><div id=q><div id=m></div></div><div id=o></div>"
         "<div id=r><div id=j></div></div><div id=t></div><div id=s><div id=i></div></div><div id=u></div>",
      "#p{min-height:100px} #k{height:20px;margin-bottom:30px} #q{min-height:10px} #m{height:20px;margin-bottom:30px}"
      " #r{min-height:100px} #j{height:80px;margin-bottom:30px} #s{max-height:40px} #i{height:100px;margin-bottom:30px}"
      " #n,#o,#t,#u{height:10px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#p")].h, px(100));
  EXPECT_EQ(boxes[p.el("#n")].y, px(100));
  EXPECT_EQ(boxes[p.el("#q")], R(0, 110, 1280, 20));
  EXPECT_EQ(boxes[p.el("#o")].y, px(110 + 20 + 30));
  EXPECT_EQ(boxes[p.el("#r")], R(0, 170, 1280, 100));
  EXPECT_EQ(boxes[p.el("#t")].y, px(270));
  EXPECT_EQ(boxes[p.el("#s")], R(0, 280, 1280, 40));
  EXPECT_EQ(boxes[p.el("#u")].y, px(320));
}

// ---- CSS Box 4, 4.1: margin-trim ----

// block-start discards the first in-flow child's block-start margin and every margin collapsed with it: its
// descendants' (#h in #g; `block` trims #g's end margin too), and, while nothing that does not collapse through is placed, the empty boxes' and the next
// child's (#e, #f). The container's own margin and the later siblings' are kept (#p's 10, #m's 15).
TEST(MarginTrim, BlockStartDiscardsTheFirstChildsMarginAndWhatCollapsesWithIt) {
  Page p("<div id=p><div id=k></div><div id=m></div></div>"
         "<div id=q><div id=n></div></div>"
         "<div id=r><div id=e></div><div id=f></div></div>"
         "<div id=s><div id=g><div id=h></div></div></div>",
      "#p{margin-top:10px;margin-trim:block-start} #k{height:20px;margin:25px 0 5px} #m{height:20px;margin-top:15px}"
      " #q{display:flow-root;padding-top:3px;margin-trim:block-start} #n{height:20px;margin-top:25px}"
      " #r{padding-top:1px;margin-trim:block-start} #e{margin:15px 0 35px} #f{height:20px;margin-top:5px}"
      " #s{padding:1px 0;margin-trim:block} #g{margin:10px 0 7px} #h{height:20px;margin-top:30px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#p")], R(0, 10, 1280, 20 + 15 + 20));
  EXPECT_EQ(boxes[p.el("#k")].y, px(10));
  EXPECT_EQ(boxes[p.el("#m")].y, px(10 + 20 + 15));
  EXPECT_EQ(boxes[p.el("#n")].y, boxes[p.el("#q")].y + px(3));
  EXPECT_EQ(boxes[p.el("#e")].y, boxes[p.el("#r")].y + px(1));
  EXPECT_EQ(boxes[p.el("#e")].h, px(0));
  EXPECT_EQ(boxes[p.el("#f")].y, boxes[p.el("#r")].y + px(1));
  EXPECT_EQ(boxes[p.el("#g")].y, boxes[p.el("#s")].y + px(1));
  EXPECT_EQ(boxes[p.el("#h")].y, boxes[p.el("#s")].y + px(1));
  EXPECT_EQ(boxes[p.el("#s")].h, px(1 + 20 + 1)); // `block` trims both edges
  EXPECT_TRUE(cx.refused.features.empty());
}

// block-end discards the last in-flow child's block-end margin and every margin collapsed with it: its descendants'
// (#j in #i), and the empty boxes' after it (#c, which sits at #b's end). The container's own margin is kept (#t's 10),
// and so is the first child's when only the end is trimmed (#d's 7).
TEST(MarginTrim, BlockEndDiscardsTheLastChildsMarginAndWhatCollapsesWithIt) {
  Page p("<div id=t><div id=d></div><div id=i><div id=j></div></div></div><div id=u></div>"
         "<div id=v><div id=b></div><div id=c></div></div>"
         "<div id=w style='height:50px'><div id=a></div></div>",
      "#t{margin-bottom:10px;margin-trim:block-end} #d{height:5px;margin-top:7px} #i{margin-bottom:20px}"
      " #j{height:20px;margin-bottom:25px} #u{height:5px}"
      " #v{padding-bottom:2px;margin-trim:block-end} #b{height:20px;margin-bottom:10px} #c{margin:15px 0 35px}"
      " #w{margin-trim:block-end;overflow:hidden} #a{height:20px;margin-bottom:30px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#t")], R(0, 7, 1280, 5 + 20));
  EXPECT_EQ(boxes[p.el("#u")].y, px(7 + 25 + 10));
  EXPECT_EQ(boxes[p.el("#v")].h, px(20 + 2));
  EXPECT_EQ(boxes[p.el("#c")].y, boxes[p.el("#b")].y + px(20));
  EXPECT_EQ(boxes[p.el("#c")].h, px(0));
  EXPECT_EQ(boxes[p.el("#a")].y, boxes[p.el("#w")].y);
  EXPECT_TRUE(cx.refused.features.empty());
}

// It has no effect on inline-level boxes' margins, nor on an anonymous block box's content.
TEST(MarginTrim, InlineLevelMarginsAreNotTrimmed) {
  Page p("<div id=a><span id=s>X</span><div id=b></div></div>",
      "#a{margin-trim:block;font:20px/1 Ahem} #s{display:inline-block;margin-top:10px;margin-bottom:10px} #b{height:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#s")].y, boxes[p.el("#a")].y + px(10));
  EXPECT_EQ(boxes[p.el("#b")].y, boxes[p.el("#a")].y + px(40));
}

// ---- box generation and refusals ----

TEST(BoxGeneration, DisplayNoneAndWhiteSpaceMakeNoBoxes) {
  Page p("\n  <div id=a></div>\n  <div id=n><div id=k></div></div>\n  <div id=b></div>\n",
      "div{height:10px} #n{display:none}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#b")].y, px(10));
  EXPECT_EQ(boxes.count(p.el("#n")), 0u);
  EXPECT_EQ(boxes.count(p.el("#k")), 0u);
}

TEST(BoxGeneration, ARootWithNoBoxLeavesTheViewportEmpty) {
  Page p("<div id=a></div>", "html{display:none}");
  Context cx(p);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Environment env = viewport();
  ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  EXPECT_EQ(glay_fragment_child_count(f), 0u);
  EXPECT_EQ(glay_unit_to_raw(glay_fragment_size(f).inline_size), px(1280));
  EXPECT_TRUE(glay_box_anonymous(glay_fragment_box(f)));
  glay_layout_result_unref(res);
}

// ---- CSS Display 3, box generation: display: contents ----

// The element makes no box and its children are laid out where it was: their margins adjoin its siblings' and its
// parent's, and its own box properties apply to nothing.
TEST(Contents, TheChildrenStandInTheElementsPlace) {
  Page p("<div id=p><div id=a></div><div id=c><div id=k></div><div id=d><div id=m></div></div></div><div id=b></div></div>",
      "#p{border:1px solid} #a{height:10px;margin-bottom:20px} "
      "#c,#d{display:contents;margin:100px;padding:50px;border:5px solid;width:10px;height:400px} "
      "#k{margin-top:30px;height:5px} #m{height:5px;margin-bottom:40px} #b{height:7px;margin-top:15px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes.count(p.el("#c")), 0u);
  EXPECT_EQ(boxes.count(p.el("#d")), 0u);
  EXPECT_EQ(boxes[p.el("#k")], R(1, 1 + 10 + 30, 1278, 5));
  EXPECT_EQ(boxes[p.el("#m")], R(1, 46, 1278, 5));
  EXPECT_EQ(boxes[p.el("#b")].y, px(51 + 40));
  EXPECT_EQ(boxes[p.el("#p")].h, px(2 + 10 + 30 + 5 + 5 + 40 + 7));
}

// Inheritance follows the element tree, not the box tree (CSS Display 3's note on contents).
TEST(Contents, InheritanceStillPassesThroughTheElement) {
  Page p("<div id=c><div id=k></div></div>", "#c{display:contents;height:33px} #k{height:inherit}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].h, px(33));
}

// A text node's style is its parent element's, so white space under a contents element is judged by that element's
// white-space-collapse; and a child's writing mode is checked against the box it goes into.
TEST(Contents, TextAndFlowAreJudgedByTheRightElement) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"<div id=c> </div>", "#c{display:contents;white-space-collapse:preserve}", nullptr},
      {"<div id=p><div id=c> </div></div>", "#p{white-space-collapse:preserve} #c{display:contents;white-space-collapse:collapse}",
          nullptr},
      {"<div id=c><div id=k>X</div></div>", "#c{display:contents;writing-mode:vertical-rl} #k::first-letter{initial-letter:2}",
          nullptr},
      {"<div id=c><div id=k></div></div>", "#c{display:contents;writing-mode:vertical-rl} #k{writing-mode:horizontal-tb}",
          nullptr},
      {"<div id=c></div>",
          "#c{display:contents} #c::before{content:'x';display:block;writing-mode:vertical-rl;height:9px;dominant-baseline:alphabetic}",
          nullptr},
      {"<div id=c></div>", "#c{display:contents;float:left;width:min-content}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, k.sheet);
    Context cx(p);
    GLAY_Error e{};
    layout(cx, viewport(), k.feature ? GLAY_ERR_UNSUPPORTED : GLAY_OK, &e);
    if (k.feature) {
      ASSERT_NE(e.field, nullptr) << k.body << k.sheet;
      EXPECT_STREQ(e.field, k.feature) << k.body << k.sheet;
    }
  }
  // The writing mode #k inherits through the contents element is the one it is laid out in: an orthogonal flow in the
  // horizontal body, as wide as its one column of 20px Ahem.
  Page p("<div id=c><div id=k>X</div></div>", "#c{display:contents;writing-mode:vertical-rl} #k{height:50px;font:20px/1 Ahem}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].w, px(20));
}

// The depth limit bounds the walk, so a contents element counts though it makes no box.
TEST(Contents, AContentsElementCountsTowardTheDepthLimit) {
  // Only contents elements below the body, so no box is ever appended past the limit: the walk itself must stop.
  Page p("<div id=c><div id=d><div id=k></div></div></div>", "#c,#d,#k{display:contents}");
  GLAY_Limits l{};
  l.max_depth = 5; // the initial containing block, html, body, #c, #d: #k would be the sixth
  GLAY_ContextOptions o = glay_context_options_default();
  o.tree = p.t();
  o.registry = registry();
  o.limits = &l;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_depth");
  glay_context_destroy(c);
}

// A change of display between block and contents changes which boxes there are.
TEST(Contents, ARestyleIntoAndOutOfContentsRebuilds) {
  Page p("<div id=c><div id=k></div></div>", "#c{padding-top:10px} #k{height:5px} #c.u{display:contents}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, px(10));
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#c"), nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{p.el("#c"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes.count(p.el("#c")), 0u);
  EXPECT_EQ(boxes[p.el("#k")].y, 0);
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#c"), nullptr, nullptr, "class", "", 0), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, px(10));
}

// ---- HTML, "The fieldset and legend elements" ----

// The rendered legend is the first legend child that is neither floated nor positioned, so a restyle of one legend changes
// what another is; the legend is in the 4px border's room, its 20px line 16px past it.
TEST(Fieldset, ARestyleChangesWhichLegendIsRendered) {
  Page p("<fieldset><legend id=a>a</legend><legend id=b>b</legend><div id=k></div></fieldset>",
      "body{font:20px/1 Ahem} fieldset{margin:0;padding:0;border:4px solid;min-width:0} legend{padding:0} #k{height:5px}"
      " #a.u{position:absolute}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")].y, 0);
  EXPECT_EQ(boxes[p.el("#b")].y, px(20));
  EXPECT_EQ(boxes[p.el("#k")].y, px(40));
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "class", "u", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#b")].y, 0);
  EXPECT_EQ(boxes[p.el("#a")].y, px(20));
  // And back.
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "class", "v", 1), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")].y, 0);
  EXPECT_EQ(boxes[p.el("#b")].y, px(20));
}

// Size containment sizes a fieldset as if it had no legend, whatever its height (both pinned browsers).
TEST(Fieldset, ASizeContainedFieldsetIgnoresItsLegend) {
  for (const char * height : {"", "height:1px;", "height:50px;"}) {
    double got[2];
    for (int legend = 0; legend < 2; legend++) {
      Page p(legend ? "<fieldset id=f><legend>ab</legend></fieldset>" : "<fieldset id=f></fieldset>",
          std::string("body{font:20px/1 Ahem} fieldset{margin:0;padding:0;border:2px solid;min-width:0;contain:size;") + height + "}");
      Context cx(p);
      got[legend] = layout(cx, viewport())[p.el("#f")].h / 64.0;
    }
    EXPECT_EQ(got[0], got[1]) << height;
  }
}

// What a painter and a scroller ask of a fieldset's fragment: how far down its border is drawn, where the legend is, and
// that the legend does not scroll with the content.
TEST(Fieldset, TheFragmentSaysWhereTheBorderAndLegendAre) {
  Page p("<fieldset id=f><legend>ab</legend><div></div></fieldset>",
      "body{font:20px/1 Ahem} fieldset{margin:0;padding:0;border:4px solid;min-width:0;width:100px;overflow:hidden}"
      " legend{padding:0}");
  Context cx(p);
  GLAY_Environment env = viewport();
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
  const GLAY_Fragment * f = glay_layout_result_fragment(res);
  while (f && !glay_fragment_fieldset(f)) {
    f = glay_fragment_child_count(f) ? glay_fragment_child(f, 0) : nullptr;
  }
  ASSERT_NE(f, nullptr);
  const GLAY_FragmentFieldset * s = glay_fragment_fieldset(f);
  EXPECT_EQ(glay_unit_to_raw(s->border_offset), px(8));
  EXPECT_EQ(glay_unit_to_raw(s->legend.offset.inline_offset), px(4));
  EXPECT_EQ(glay_unit_to_raw(s->legend.size.inline_size), px(40));
  EXPECT_EQ(glay_unit_to_raw(s->legend.size.block_size), px(20));
  EXPECT_TRUE(glay_fragment_child_unscrolled(f, 0));
  EXPECT_FALSE(glay_fragment_child_unscrolled(f, 1));
  glay_layout_result_unref(res);
}

// ---- CSS Generated Content 3 and CSS Display 3: ::before and ::after ----

Rect PS(const Page & p, const char * sel, GLAY_Pseudo which) {
  auto it = g_pseudo.find({p.el(sel), int(which)});
  return it == g_pseudo.end() ? Rect{-1, -1, -1, -1} : it->second;
}

// A ::before box is its element's first child and an ::after box its last, laid out as any block child: the
// ::before's margin collapses with its parent's, and the ::after's with the sibling after the parent.
TEST(Generated, BeforeAndAfterAreTheFirstAndLastChildren) {
  Page p("<div id=q></div><div id=a><div id=k></div></div><div id=r></div>",
      "#q,#r{height:1px} #a{margin-top:10px} #a::before{content:'';display:block;height:10px;margin:30px 0 5px}"
      " #a::after{content:'' '';display:flow-root;height:7px;margin-bottom:20px} #k{height:20px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#a")], R(0, 1 + 30, 1280, 10 + 5 + 20 + 7));
  EXPECT_EQ(PS(p, "#a", GLAY_PSEUDO_BEFORE), R(0, 31, 1280, 10));
  EXPECT_EQ(boxes[p.el("#k")].y, px(31 + 15));
  EXPECT_EQ(PS(p, "#a", GLAY_PSEUDO_AFTER), R(0, 31 + 35, 1280, 7));
  EXPECT_EQ(boxes[p.el("#r")].y, px(31 + 42 + 20));
}

// `content: none` (and `normal`) makes no box whatever the display, and `display: none` makes none whatever the content.
// A display: contents pseudo-element is replaced by its content, which is nothing for empty strings.
TEST(Generated, NoneMakesNoBox) {
  Page p("<div id=a><div id=k></div></div><div id=b><div id=m></div></div><div id=c><div id=n></div></div>",
      "#a::before{content:none;display:block;height:10px} #b::before{content:'';display:none;height:10px}"
      " #c::before{content:'';display:contents;height:10px} #k,#m,#n{height:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, 0);
  EXPECT_EQ(boxes[p.el("#m")].y, px(5));
  EXPECT_EQ(boxes[p.el("#n")].y, px(10));
  EXPECT_TRUE(g_pseudo.empty());
}

// The ::before and ::after of a display: contents element are laid out where it is, around its children.
TEST(Generated, AContentsElementsPseudoElementsGoWhereItIs) {
  Page p("<div id=p><div id=c><div id=k></div></div></div>",
      "#p{padding-top:3px} #c{display:contents} #c::before{content:'';display:block;height:10px}"
      " #c::after{content:'';display:block;height:4px} #k{height:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(PS(p, "#c", GLAY_PSEUDO_BEFORE), R(0, 3, 1280, 10));
  EXPECT_EQ(boxes[p.el("#k")].y, px(13));
  EXPECT_EQ(PS(p, "#c", GLAY_PSEUDO_AFTER), R(0, 18, 1280, 4));
  EXPECT_EQ(boxes[p.el("#p")].h, px(3 + 10 + 5 + 4));
}

// The root's ::before is the first child of the root's box, before the body.
TEST(Generated, TheRootHasThemToo) {
  Page p("<div id=k></div>", "html::before{content:'';display:block;height:12px} #k{height:5px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("body")].y, px(12));
  EXPECT_EQ(boxes[p.el("#k")].y, px(12));
}

// What content puts in the box is refused by the step that builds it, the pseudo-element named; the box is laid out.
// Its text is set (in the test fonts): the box's height is fixed, so the text changes nothing after it.
TEST(Generated, ContentIsRefusedByItsStep) {
  struct Case {
    const char * decl;
    const char * feature; // nullptr: built, nothing refused
  } cases[] = {
      {"content:''", nullptr},
      {"content:'' '' no-open-quote no-close-quote", nullptr},
      {"content:'x'", nullptr},
      {"content:attr(title)", nullptr},
      {"content:counter(c)", nullptr},
      {"content:counters(c, '.')", nullptr},
      {"content:counter(c, upper-roman)", nullptr},
      {"content:counter(c, decimal)", nullptr},
      {"content:disc", nullptr},
      {"content:counter(c, symbols(cyclic url(a.png)))", "generated content: a counter style with an image symbol, with no image callback in the styled tree (-)"},
      {"content:open-quote", nullptr}, // the initial quotes, auto
      {"content:open-quote;quotes:none", nullptr},
      {"content:open-quote;quotes:'' ''", nullptr},
      {"content:open-quote;quotes:'<' '>'", nullptr},
      {"content:close-quote;quotes:'<' '>'", nullptr}, // at depth 0: ignored, no mark
      {"content:contents", nullptr},                   // the element has used its contents
      {"content:target-counter('#a', c)", nullptr},
      {"content:target-text('#a')", nullptr},
      {"content:string(x)", nullptr},
      {"content:leader(dotted)", nullptr},
      {"content:url(a.png)", "generated content: an image, with no image callback in the styled tree (-)"},
      {"content:filter(url(a.png), invert(1))", "generated content: an image, with no image callback in the styled tree (-)"},
      {"content:linear-gradient(red, blue)", "generated content: an image, with no image callback in the styled tree (-)"},
      // The Compatibility Standard's prefixed gradients are aliases of the unprefixed ones: images like them.
      {"content:-webkit-linear-gradient(top, red, blue)", "generated content: an image, with no image callback in the styled tree (-)"},
      {"content:-webkit-repeating-radial-gradient(red, blue)", "generated content: an image, with no image callback in the styled tree (-)"},
      {"content:'' / 'alt text'", nullptr},
  };
  for (const Case & k : cases) {
    std::string sheet = std::string("#a::after{display:block;height:6px;") + k.decl + "} #b{height:1px}";
    Page p("<div id=a title=T></div><div id=b></div>", sheet);
    Context cx(p, false);
    auto boxes = layout(cx, viewport());
    EXPECT_EQ(boxes[p.el("#b")].y, px(6)) << k.decl;
    if (k.feature) {
      ASSERT_EQ(cx.refused.features.size(), 1u) << k.decl;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.decl;
      EXPECT_EQ(cx.refused.nodes[0], p.el("#a")) << k.decl;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.decl << " " << (cx.refused.features.empty() ? "" : cx.refused.features[0]);
    }
  }
}

// On an element, content has no effect unless it is a single image, which makes the element replaced (CSS Generated
// Content 3, <content-replacement>).
TEST(Generated, ContentOnAnElement) {
  struct Case {
    const char * decl;
    const char * feature;
  } cases[] = {
      {"content:normal", nullptr},
      {"content:none", nullptr},
      {"content:'x' counter(c)", nullptr},
      {"content:url(a.png)", "content: an image, with no image callback in the styled tree"},
      {"content:filter(url(a.png), invert(1))", "content: an image, with no image callback in the styled tree"},
      {"content:linear-gradient(red, blue)", "content: an image, with no image callback in the styled tree"},
      {"content:-webkit-radial-gradient(center, red, blue)", "content: an image, with no image callback in the styled tree"},
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", std::string("#a{height:3px;") + k.decl + "}");
    Context cx(p);
    GLAY_Error e{};
    auto boxes = layout(cx, viewport(), k.feature ? GLAY_ERR_UNSUPPORTED : GLAY_OK, &e);
    if (k.feature) {
      EXPECT_STREQ(e.field, k.feature) << k.decl;
    } else {
      EXPECT_EQ(boxes[p.el("#a")].h, px(3)) << k.decl;
    }
  }
}

// A pseudo-element's own display, sizes and ledger properties are checked as an element's are.
TEST(Generated, APseudoElementsDisplayAndPropertiesAreChecked) {
  struct Case {
    const char * decl;
    const char * feature;
  } cases[] = {
      {"content:'';text-autospace:punctuation", "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"}, // display: inline, an inline box
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", std::string("#a::before{") + k.decl + "}");
    Context cx(p, false);
    layout(cx, viewport());
    ASSERT_FALSE(cx.refused.features.empty()) << k.decl;
    EXPECT_EQ(cx.refused.features[0], k.feature) << k.decl;
  }
}

// A style change that gives an element a pseudo-element box, or takes one away, rebuilds.
TEST(Generated, ARestyleThatMakesOrRemovesOneRebuilds) {
  Page p("<div id=a><div id=k></div></div>", "#k{height:5px} #a.g::before{content:'';display:block;height:9px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, 0);
  GMARK_Tree_Node * a = p.el("#a");
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "g", 1), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, px(9));
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "", 0), GMARK_TREE_OK);
  p.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#k")].y, 0);
}

// ---- CSS Lists 3, 4 and CSS Generated Content 3, 4: counters and quotation marks ----

namespace {

// The generated text of an element's pseudo-element box; "<none>" when it has no such box.
std::string TX(const Page & p, const char * sel, GLAY_Pseudo which) {
  auto it = g_text.find({p.el(sel), int(which)});
  return it == g_text.end() ? std::string("<none>") : it->second;
}

} // namespace

// Lists 3, 4.3, the nested-lists example: an instantiation inside a counter's scope nests a new counter.
TEST(Counters, NestedCountersNest) {
  Page p("<div class=ol><div class=li id=a1></div><div class=li id=a2><div class=ol><div class=li id=b1></div>"
         "<div class=li id=b2></div><div class=li id=b3><div class=ol><div class=li id=c1></div></div></div>"
         "<div class=li id=b4><div class=ol><div class=li id=d1></div></div></div><div class=li id=b5></div></div></div>"
         "<div class=li id=a3></div><div class=li id=a4></div></div>"
         "<div class=ol><div class=li id=e1></div><div class=li id=e2></div></div>",
      ".ol{counter-reset:item} .li::before{display:block;content:counters(item,'.');counter-increment:item}");
  Context cx(p, false);
  layout(cx, viewport());
  const char * want[][2] = {{"#a1", "1"}, {"#a2", "2"}, {"#b1", "2.1"}, {"#b2", "2.2"}, {"#b3", "2.3"}, {"#c1", "2.3.1"},
      {"#b4", "2.4"}, {"#d1", "2.4.1"}, {"#b5", "2.5"}, {"#a3", "3"}, {"#a4", "4"}, {"#e1", "1"}, {"#e2", "2"}};
  for (auto & w : want) {
    EXPECT_EQ(TX(p, w[0], GLAY_PSEUDO_BEFORE), w[1]) << w[0];
  }
}

// Lists 3, 4.4.1's example: an element takes a counter from its preceding sibling and the value from the element just
// before it in tree order.
TEST(Counters, TheValueComesFromThePrecedingElement) {
  Page p("<div id=u><div id=foo><div id=bar></div></div><div id=baz></div></div>",
      "#u{counter-reset:example 0} #foo,#bar{counter-increment:example}"
      " #foo::before,#bar::before,#baz::before{display:block;content:counter(example)}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#foo", GLAY_PSEUDO_BEFORE), "1");
  EXPECT_EQ(TX(p, "#bar", GLAY_PSEUDO_BEFORE), "2");
  EXPECT_EQ(TX(p, "#baz", GLAY_PSEUDO_BEFORE), "2");
}

// Lists 3, 4.6's headings example (in decimal): a reset on a later sibling replaces a sibling's counter rather than
// nesting in it.
TEST(Counters, ASiblingsResetReplacesTheCounter) {
  Page p("<div class=h1 id=x1></div><div class=h2 id=x2></div><div class=h2 id=x3></div><div class=h3 id=x4></div>"
         "<div class=h1 id=x5></div><div class=h2 id=x6></div>",
      "body{counter-reset:h1 h2 h3} .h1{counter-increment:h1;counter-reset:h2 h3} .h2{counter-increment:h2;counter-reset:h3}"
      " .h3{counter-increment:h3} .h1::before{display:block;content:counter(h1) ' '}"
      " .h2::before{display:block;content:counter(h1) '.' counter(h2) ' '}"
      " .h3::before{display:block;content:counter(h1) '.' counter(h2) '.' counter(h3) ' '}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#x1", GLAY_PSEUDO_BEFORE), "1 ");
  EXPECT_EQ(TX(p, "#x2", GLAY_PSEUDO_BEFORE), "1.1 ");
  EXPECT_EQ(TX(p, "#x3", GLAY_PSEUDO_BEFORE), "1.2 ");
  EXPECT_EQ(TX(p, "#x4", GLAY_PSEUDO_BEFORE), "1.2.1 ");
  EXPECT_EQ(TX(p, "#x5", GLAY_PSEUDO_BEFORE), "2 ");
  EXPECT_EQ(TX(p, "#x6", GLAY_PSEUDO_BEFORE), "2.1 ");
}

// Lists 3, 4.4.3: an element that generates no box, display: none or contents, changes no counter (the web platform
// tests counter-reset-increment-set-display-contents and counter-increment-inside-display-contents, in blocks).
TEST(Counters, AnElementWithoutABoxChangesNoCounter) {
  Page p("<div><div class=r6></div><div class='c r666 inc'></div><div class='c s666'></div><div class='n inc'></div>"
         "<div class='inc res' id=t></div></div>"
         "<div><div class=r6></div><div class=c><div class=inc></div></div><div class=res id=t2></div></div>"
         "<div id=w3><div id=cp></div><div class=res id=t3></div></div>",
      ".inc{counter-increment:x} .r6{counter-reset:x 6} .r666{counter-reset:x 666} .s666{counter-set:x 666}"
      " .c{display:contents} .n{display:none} .res::before{display:block;content:counter(x)}"
      " #w3{counter-reset:x} #cp::before{display:contents;content:'';counter-increment:x 5}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#t", GLAY_PSEUDO_BEFORE), "7");
  EXPECT_EQ(TX(p, "#t2", GLAY_PSEUDO_BEFORE), "7");
  EXPECT_EQ(TX(p, "#t3", GLAY_PSEUDO_BEFORE), "0"); // a display: contents ::before has no box either
}

// Lists 3, 4.5's tiered-numbering example: list-item follows li's value, ol's start and ol's reversed (the presentational
// hints), and a reversed counter without a starting value takes one computed from its scope (4.4.2).
TEST(Counters, TheListItemCounterFollowsTheHTMLAttributes) {
  Page p("<ol><li id=i1></li><li id=i2 value=5><ol start=3><li id=j1></li><li id=j2><ol reversed><li id=k1></li>"
         "<li id=k2></li><li id=k3></li><li id=k4></li></ol></li><li id=j3></li></ol></li><li id=i3></li></ol>",
      "ol > li::marker { content: counters(list-item,'.') '.'; }");
  Context cx(p, false);
  layout(cx, viewport());
  const char * want[][2] = {{"#i1", "1."}, {"#i2", "5."}, {"#j1", "5.3."}, {"#j2", "5.4."}, {"#k1", "5.4.4."},
      {"#k2", "5.4.3."}, {"#k3", "5.4.2."}, {"#k4", "5.4.1."}, {"#j3", "5.5."}, {"#i3", "6."}};
  for (auto & w : want) {
    EXPECT_EQ(TX(p, w[0], GLAY_PSEUDO_MARKER), w[1]) << w[0];
  }
}

// A list between the items of another does not take over their numbering, which Lists 3, 4.4.1 would have its counter do as any
// other name's: both browsers go back to the counter of an ancestor when `list-item` moves (csswg-drafts 5477 and 9076).
TEST(Counters, AListBetweenTheItemsOfAnotherLeavesThemTheirNumbers) {
  Page p("<ol><ol><li id=a1></li><li id=a2></li></ol><li id=a3></li><p id=a4>x</p><div><li id=a5></li></div><li id=a6></li></ol>"
         "<ol reversed><li id=b1></li><ul><li></li></ul><li id=b2></li></ol>"
         "<ol id=c><ol><li></li></ol><p id=c1>x</p><p id=c2 class=z>x</p><p id=c3 class=s>x</p><li id=c4></li></ol>"
         "<ol id=d><ol></ol><li id=d1 class=f></li></ol>",
      "ol > li::marker { content: counters(list-item,'.') '.'; } p::before { content: counters(list-item,'.'); }"
      ".z{counter-increment:list-item 0} .s{counter-set:list-item 7} #d{counter-reset:list-item f} #d ol{counter-reset:list-item f 5}"
      ".f{counter-increment:f} .f::before{content:counters(f,'.')}");
  Context cx(p, false);
  layout(cx, viewport());
  const char * want[][2] = {{"#a1", "0.1."}, {"#a2", "0.2."}, {"#a3", "1."}, {"#a6", "3."}, {"#b1", "2."}, {"#b2", "1."},
      {"#c4", "8."}, {"#d1", "1."}};
  for (auto & w : want) {
    EXPECT_EQ(TX(p, w[0], GLAY_PSEUDO_MARKER), w[1]) << w[0];
  }
  // What only reads it, or moves it by nothing, does so where the counter of the list before is; and another name's goes on.
  EXPECT_EQ(TX(p, "#a4", GLAY_PSEUDO_BEFORE), "1");
  EXPECT_EQ(TX(p, "#c1", GLAY_PSEUDO_BEFORE), "0.1");
  EXPECT_EQ(TX(p, "#c2", GLAY_PSEUDO_BEFORE), "0.1");
  EXPECT_EQ(TX(p, "#c3", GLAY_PSEUDO_BEFORE), "7");
  EXPECT_EQ(TX(p, "#d1", GLAY_PSEUDO_BEFORE), "0.6");
}

// A marker string in decimal is the list-item counter with decimal's suffix, ". " (CSS Counter Styles 3).
TEST(Counters, DecimalMarkers) {
  Page p("<ol reversed><li id=r1></li><li id=r2></li><li id=r3></li></ol><ol start=-2><li id=s1></li><li id=s2></li></ol>"
         "<ol><li id=t1 value=2147483647></li><li id=t2></li></ol>");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#r1", GLAY_PSEUDO_MARKER), "3. ");
  EXPECT_EQ(TX(p, "#r2", GLAY_PSEUDO_MARKER), "2. ");
  EXPECT_EQ(TX(p, "#r3", GLAY_PSEUDO_MARKER), "1. ");
  EXPECT_EQ(TX(p, "#s1", GLAY_PSEUDO_MARKER), "-2. ");
  EXPECT_EQ(TX(p, "#s2", GLAY_PSEUDO_MARKER), "-1. ");
  // Lists 3, 4: a value pushed past the implementation's range is clamped to it.
  EXPECT_EQ(TX(p, "#t1", GLAY_PSEUDO_MARKER), "2147483647. ");
  EXPECT_EQ(TX(p, "#t2", GLAY_PSEUDO_MARKER), "2147483647. ");
}

// Lists 3, 4.4.2: the computed starting value of a reversed counter, from the increments of its scope and the first set.
TEST(Counters, AReversedCountersStartingValue) {
  Page p("<div class=r><div class='i t' id=f1></div><div class='i t' id=f2></div><div class='i t' id=f3></div></div>"
         "<div class=r><div class='j t' id=g1></div><div class='j t' id=g2></div><div class='s t' id=g3></div>"
         "<div class='j t' id=g4></div></div>",
      ".r{counter-reset:reversed(c)} .i{counter-increment:c -2} .j{counter-increment:c -1} .s{counter-set:c 10}"
      " .t::before{display:block;content:counter(c)}");
  Context cx(p, false);
  layout(cx, viewport());
  // -2 three times: num = 6, plus the last non-zero negated increment, 2: 8.
  EXPECT_EQ(TX(p, "#f1", GLAY_PSEUDO_BEFORE), "6");
  EXPECT_EQ(TX(p, "#f2", GLAY_PSEUDO_BEFORE), "4");
  EXPECT_EQ(TX(p, "#f3", GLAY_PSEUDO_BEFORE), "2");
  // 1 + 1, then the set's 10 ends the loop: 12, plus 1: 13.
  EXPECT_EQ(TX(p, "#g1", GLAY_PSEUDO_BEFORE), "12");
  EXPECT_EQ(TX(p, "#g2", GLAY_PSEUDO_BEFORE), "11");
  EXPECT_EQ(TX(p, "#g3", GLAY_PSEUDO_BEFORE), "10");
  EXPECT_EQ(TX(p, "#g4", GLAY_PSEUDO_BEFORE), "9");
}

// The rules of one element's counter properties (Lists 3, 4.1 and 4.2) and their order: reset, increment, set.
TEST(Counters, OneElementsProperties) {
  struct Case {
    const char * decl;
    const char * text;
  } cases[] = {
      {"#a{counter-reset:c 3 c 7}", "7"},          // of the same name, only the last reset
      {"#a{counter-increment:c 2 c 3}", "5"},      // increments compound
      {"#a{counter-set:c 1 c 4}", "4"},            // the last set takes effect
      {"#a{counter-increment:c}", "1"},            // instantiated with 0, then incremented
      {"#a{counter-reset:c;counter-increment:c;counter-set:c 9}", "9"},
      {"#a{counter-reset:c 3} #a::before{counter-set:c}", "0"}, // the pseudo-element's own apply before its content
      {"#a::before{counter-increment:c 4}", "4"},
      {"#a{counter-reset:reversed(c) 5}", "5"},
      {"#a{counter-reset:c 2147483647;counter-increment:c}", "2147483647"},
      // An increment past the range is ignored, not clamped (csswg-drafts #9029).
      {"#a{counter-reset:c 2147483640;counter-increment:c 10}", "2147483640"},
      {"#a{counter-reset:c -2147483640;counter-increment:c -10}", "-2147483640"},
      {"#a{counter-reset:c 5;counter-increment:c 2147483647 c -9}", "-4"},
      {"#a{counter-reset:c -2147483648;counter-increment:c -1}", "-2147483648"},
      // A reset or set past the range is clamped to it (CSS Lists 3, "implementation-specific limits"; both pinned
      // browsers stop at 32 bits, so web-platform-tests' counter-*-extended pages draw 2147483647 from 10^12 on).
      {"#a{counter-reset:c 1000000000000}", "2147483647"},
      {"#a{counter-reset:c -1000000000000}", "-2147483648"},
      {"#a{counter-set:c 10000000000000000}", "2147483647"},
      {"#a{counter-reset:list-item 4}", "4"},      // not a list item: no implicit increment
      {"#a{counter-reset:C 4}", "0"},              // names are case-sensitive
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", std::string("#a::before{display:block;content:counter(c) } ") + k.decl +
        " #a::before{content:counter(" + (std::strstr(k.decl, "list-item") ? "list-item" : "c") + ")}");
    Context cx(p, false);
    layout(cx, viewport());
    EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_BEFORE), k.text) << k.decl;
  }
}

// What an element with no box holds is as if in the box around it: a counter made there is in scope for what follows (both
// pinned browsers, csswg-drafts #674). The element's own counter properties do nothing.
TEST(Counters, InAnElementWithNoBox) {
  const struct {
    const char * body;
    std::vector<std::string> counts;
  } cases[] = {
      {"<b><p id=p0></p></b><b><p id=p1></p></b><p id=p2></p>", {"1", "2", "3"}},
      {"<b><b><p id=p0></p></b><p id=p1></p></b><p id=p2></p>", {"1", "2", "3"}},
      {"<div><b><p id=p0></p></b></div><p id=p1></p>", {"1", "1"}},
      {"<b><div><p id=p0></p></div></b><p id=p1></p>", {"1", "1"}},
      {"<b style='counter-reset:c 5'><p id=p0></p></b><p id=p1></p>", {"1", "2"}},
      {"<b><i style='counter-reset:c 5'></i></b><p id=p0></p><div><p id=p1></p></div>", {"6", "7"}},
      {"<b><p id=p0></p></b><div><p id=p1></p></div><p id=p2></p>", {"1", "2", "3"}},
  };
  for (const auto & k : cases) {
    Page p(std::string("<div>") + k.body + "</div>",
        "b{display:contents;counter-increment:c 9} i{display:block} p{counter-increment:c} p::before{display:block;content:counter(c)}");
    Context cx(p, false);
    layout(cx, viewport());
    for (size_t i = 0; i < k.counts.size(); i++) {
      EXPECT_EQ(TX(p, ("#p" + std::to_string(i)).c_str(), GLAY_PSEUDO_BEFORE), k.counts[i]) << k.body << " " << i;
    }
  }
}

// counter() with no counter in scope instantiates one, at the pseudo-element (Lists 3, 4.6): its scope is what follows
// it inside the element.
TEST(Counters, ACounterFunctionInstantiates) {
  Page p("<div id=a><div id=k></div></div><div id=b></div>",
      "#a::before,#b::before{display:block;content:counter(x)} #k::before{display:block;counter-increment:x;content:counter(x)}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_BEFORE), "0");
  EXPECT_EQ(TX(p, "#k", GLAY_PSEUDO_BEFORE), "1");
  EXPECT_EQ(TX(p, "#b", GLAY_PSEUDO_BEFORE), "0");
}

// Lists 3, 4.5: a list item increments list-item by 1 unless its counter-increment names list-item.
TEST(Counters, TheImplicitListItemIncrement) {
  Page p("<ol><li id=a1></li><li id=a2></li><li id=a3></li></ol><ol class=z><li id=b1></li><li id=b2></li></ol>"
         "<ol class=n><li id=c1></li><li id=c2></li></ol>",
      "li{counter-increment:list-item 2} .z li{counter-increment:list-item 0} .n li{counter-increment:other}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#a1", GLAY_PSEUDO_MARKER), "2. ");
  EXPECT_EQ(TX(p, "#a2", GLAY_PSEUDO_MARKER), "4. ");
  EXPECT_EQ(TX(p, "#a3", GLAY_PSEUDO_MARKER), "6. ");
  EXPECT_EQ(TX(p, "#b2", GLAY_PSEUDO_MARKER), "0. ");
  EXPECT_EQ(TX(p, "#c2", GLAY_PSEUDO_MARKER), "2. "); // another counter's increment leaves list-item's
}

// Generated Content 3, 4.2: the quote depth runs through all generated text in tree order; deeper than the pairs, the
// last repeats; a close that would go below 0 is ignored; no-close-quote moves the depth without a mark.
TEST(Counters, QuotationMarks) {
  Page p("<div class=q id=q1><div class=q id=q2><div class=q id=q3></div></div></div>"
         "<div class=bq><p id=p1></p><p id=p2></p></div><div id=z></div>",
      ".q{quotes:'«' '»' '’' '’'} .q::before{display:block;content:open-quote} .q::after{display:block;content:close-quote}"
      " .bq{quotes:'“' '”'} .bq p::before{display:block;content:open-quote} .bq p::after{display:block;content:no-close-quote}"
      " .bq p:last-child::after{content:close-quote}"
      " #z::before{display:block;content:'x' close-quote 'y';quotes:'<' '>'}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#q1", GLAY_PSEUDO_BEFORE), "«");
  EXPECT_EQ(TX(p, "#q2", GLAY_PSEUDO_BEFORE), "’");
  EXPECT_EQ(TX(p, "#q3", GLAY_PSEUDO_BEFORE), "’");
  EXPECT_EQ(TX(p, "#q3", GLAY_PSEUDO_AFTER), "’");
  EXPECT_EQ(TX(p, "#q2", GLAY_PSEUDO_AFTER), "’");
  EXPECT_EQ(TX(p, "#q1", GLAY_PSEUDO_AFTER), "»");
  EXPECT_EQ(TX(p, "#p1", GLAY_PSEUDO_BEFORE), "“");
  EXPECT_EQ(TX(p, "#p1", GLAY_PSEUDO_AFTER), "");
  EXPECT_EQ(TX(p, "#p2", GLAY_PSEUDO_BEFORE), "“");
  EXPECT_EQ(TX(p, "#p2", GLAY_PSEUDO_AFTER), "”");
  EXPECT_EQ(TX(p, "#z", GLAY_PSEUDO_BEFORE), "xy");
}

// `quotes: auto` (Generated Content 3, `quotes`): CLDR's marks for the content language of the parent of the element
// whose ::before or ::after holds the mark; the first pair at depth 0 and the alternate pair at every depth below it. CLDR 49's delimiters: en and the root locale “ ” ‘ ’, fr « » « », fr-CH « » ‹ ›, de and de-CH „ “ ‚ ‘,
// pt “ ” ‘ ’ and pt-AO « » “ ”, ja 「 」 『 』.
TEST(Counters, QuotesAutoByLanguage) {
  Page p("<div lang=en><p id=en></p></div><div lang=fr><p id=fr></p></div><div lang=fr-CH><p id=frch></p></div>"
         "<div lang=de-CH><p id=dech></p></div><div lang=pt-AO><p id=ptao></p></div><div lang=PT-br><p id=ptbr></p></div>"
         "<div lang=ja><p id=ja></p></div><div lang=x-unknown><p id=xu></p></div><div><p id=none></p></div>"
         "<div lang=de><p lang=fr id=in></p></div><div lang=zh-Hant-TW><p id=zh></p></div>",
      "p::before{display:block;content:open-quote open-quote open-quote}"
      " p::after{display:block;content:close-quote close-quote close-quote}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty());
  const struct {
    const char * id, * before, * after;
  } want[] = {
      {"#en", "“‘‘", "’’”"},
      {"#fr", "«««", "»»»"},
      {"#frch", "«‹‹", "››»"},
      {"#dech", "„‚‚", "‘‘“"},
      {"#ptao", "«““", "””»"},
      {"#ptbr", "“‘‘", "’’”"},  // pt, case ignored
      {"#ja", "「『『", "』』」"},
      {"#xu", "“‘‘", "’’”"},    // nothing matches: the root locale
      {"#none", "“‘‘", "’’”"},  // no language
      {"#in", "„‚‚", "‘‘“"},    // its parent's language, not its own
      {"#zh", "「『『", "』』」"}, // zh-Hant
  };
  for (const auto & w : want) {
    EXPECT_EQ(TX(p, w.id, GLAY_PSEUDO_BEFORE), w.before) << w.id;
    EXPECT_EQ(TX(p, w.id, GLAY_PSEUDO_AFTER), w.after) << w.id;
  }
}

// The root element has no parent, so its own language chooses (a second <html> tag in the body gives the root its
// attributes, HTML's "in body" insertion mode).
TEST(Counters, QuotesAutoOnTheRoot) {
  Page p("<html lang=fr><p>x</p>", "html::before{display:block;content:open-quote}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(TX(p, "html", GLAY_PSEUDO_BEFORE), "«");
}

// Style containment scopes the quote depth (CSS Containment 2, 3.4): inside the element it starts where its context
// puts it, and what the marks inside do to it does not reach past the element. Here the depth is 1 entering #c, 2 then
// 3 inside it (alternates past the first pair), and 1 again after it, where a close takes it to 0.
TEST(Counters, QuotesUnderStyleContainment) {
  Page p("<div id=o><div id=c><div id=i1></div><div id=i2></div></div><div id=after></div></div>",
      "div{quotes:'<' '>' '[' ']'} #o::before{display:block;content:open-quote} #c{contain:style}"
      " #i1::before,#i2::before{display:block;content:open-quote}"
      " #after::before{display:block;content:close-quote} #after::after{display:block;content:close-quote}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(TX(p, "#o", GLAY_PSEUDO_BEFORE), "<");
  EXPECT_EQ(TX(p, "#i1", GLAY_PSEUDO_BEFORE), "[");
  EXPECT_EQ(TX(p, "#i2", GLAY_PSEUDO_BEFORE), "[");
  EXPECT_EQ(TX(p, "#after", GLAY_PSEUDO_BEFORE), ">"); // depth 1 to 0, not 3 to 2
  EXPECT_EQ(TX(p, "#after", GLAY_PSEUDO_AFTER), "");  // at depth 0: no mark
}

// The lookup by itself (RFC 4647, 3.4 Lookup): subtags dropped from the end, ASCII case ignored, a whole id matched
// and never a prefix of one, and the root locale when nothing matches.
TEST(Counters, QuotesAutoLookup) {
  const struct {
    const char * tag, * open0, * open1;
  } cases[] = {
      {"fr", "«", "«"},
      {"FR-ch", "«", "‹"},
      {"fr-CH-x-private", "«", "‹"},  // x-private, then -x
      {"fr-a-ext-x", "«", "«"},       // -x, -ext, then -a
      {"de-CH-1996", "„", "‚"},
      {"zh-Hant-HK", "「", "『"},
      {"zh-TW", "“", "‘"},            // no likely subtags: zh
      {"i-klingon", "“", "‘"},
      {"x", "“", "‘"},
      {"jaa", "“", "‘"},              // not ja, which is a prefix of it
      {"j", "“", "‘"},                // not ja, which it is a prefix of
      {"-", "“", "‘"},
      {"", "“", "‘"},
  };
  for (const auto & k : cases) {
    const GLAY_QuoteMarks * m = glay__quotes_for_language(k.tag, std::strlen(k.tag));
    ASSERT_NE(m, nullptr) << k.tag;
    EXPECT_STREQ(m->open[0], k.open0) << k.tag;
    EXPECT_STREQ(m->open[1], k.open1) << k.tag;
  }
  EXPECT_STREQ(glay__quotes_for_language(nullptr, 0)->close[0], "”");
  EXPECT_STREQ(glay__quotes_for_language("fr-CH-extra", 5)->open[1], "‹"); // the length bounds the tag
}

// Generated Content 3, "Cross references", in a layout that is not in pages: what comes later is known too.
TEST(Counters, ACrossReferenceShowsWhatIsWhereItLeads) {
  Page p("<div id=a></div><div id=b></div><section><section id=s><h1 id=h>  T\n<i>x</i></h1></section></section>",
      "section{counter-reset:s 4}#s{counter-reset:s 7}h1{counter-increment:c 3}h1::before{content:counter(c) ')'}"
      "#a::before{content:target-counter('#h', c) target-counters('#s', s, '.') target-counter('#s', s) target-text('#h') target-text('#h', before) target-counter('#h', page)}#b::before{content:'[' target-text('#none') ']'}");
  Context cx(p, true);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_BEFORE), "34.77T x3)0");
  EXPECT_EQ(TX(p, "#b", GLAY_PSEUDO_BEFORE), "[]");
  GLAY_StyledTree bare = *p.t();
  EXPECT_TRUE(glay_styled_tree_has(&bare, GLAY_STYLED_CB_LINK_TARGET));
  bare.link_target = nullptr;
  p.tree = &bare;
  Context plain(p, false);
  layout(plain, viewport());
  ASSERT_FALSE(plain.refused.features.empty());
  EXPECT_EQ(plain.refused.features[0], "generated content: a cross-reference, with no link_target callback in the styled tree (-)");
}

// A refused item contributes nothing to the text, and the box is still there.
TEST(Counters, ARefusedItemIsAbsentFromTheText) {
  Page p("<div id=a></div><div id=b></div>",
      "#a::before{display:block;content:'[' counter(c, symbols(cyclic url(a.png))) ']'}"
      " #b::before{display:block;content:'(' string(x) ')'}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_BEFORE), "[]");
  EXPECT_EQ(TX(p, "#b", GLAY_PSEUDO_BEFORE), "()");
  ASSERT_EQ(cx.refused.features.size(), 1u); // string() has no value where there is no page, which is no refusal
  EXPECT_EQ(cx.refused.features[0], "generated content: a counter style with an image symbol, with no image callback in the styled tree (-)");
}

// CSS Viewport 1, zoom: "the used value of a CSS property is pre-multiplied" by the effective zoom, the product of the
// zooms from the root down; a percentage and auto are not (the property's "unzoomed" basis is already zoomed), so a
// calc() mixing the two scales only its length.
TEST(Zoom, AbsoluteLengthsScaleAndPercentagesDoNot) {
  Page p("<div id=c><div id=a><div id=b></div></div><div id=q></div><div id=k></div></div>",
      "#c{width:400px;zoom:2} #a{width:50px;height:10px;margin-left:5px;border-left:1px solid;padding-top:3px;zoom:1.5}"
      " #b{height:2px;width:50%} #q{width:50%;height:4px} #k{width:calc(50% + 10px);height:1px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(boxes[p.el("#c")].w, px(800));
  // #a's effective zoom is 2 x 1.5 = 3: a 150 px content box, a 15 px margin, a 3 px border, 9 px of padding, 30 px tall.
  EXPECT_EQ(boxes[p.el("#a")], R(15, 0, 153, 39));
  // A percentage is of the containing block's used (zoomed) size, unscaled again: half of 150 px.
  EXPECT_EQ(boxes[p.el("#b")], R(18, 9, 75, 6));
  EXPECT_EQ(boxes[p.el("#q")], R(0, 39, 400, 8));
  EXPECT_EQ(boxes[p.el("#k")], R(0, 47, 420, 2));
  // The font size is a length: 10px under zoom: 2 sets a 20px line (line-height: 1 is of the used font size).
  Page f("<div id=t>X</div>", "#t{font:10px/1 Ahem;zoom:2}");
  Context cf(f);
  auto fb = layout(cf, viewport());
  EXPECT_EQ(fb[f.el("#t")].h, px(20));
  // zoom: 1 (and 100%) is the initial value.
  Page q("<div id=a style='height:10px'></div>", "#a{zoom:100%}");
  Context cq(q);
  auto qb = layout(cq, viewport());
  EXPECT_EQ(qb[q.el("#a")].h, px(10));
}

// A container query's size is given to markup unscaled (CSS Viewport 1: script and queries see the unzoomed value): a
// 200 px container under zoom: 2 is 400 px wide, and still matches (width <= 200px).
TEST(Zoom, AContainerQueryReadsTheUnscaledSize) {
  Page p("<div id=c><div id=a></div></div>",
      "#c{container-type:inline-size;width:200px;zoom:2} #a{height:1px} @container (width <= 200px){#a{height:3px}}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#c")].w, px(400));
  EXPECT_EQ(boxes[p.el("#a")].h, px(6));
}

// ---- CSS Sizing 4, 7: calc-size() ----

// The basis resolves as the property would with it alone, in the property's box-sizing terms, and the calculation is
// applied to that (7.2); a nested calc-size() is resolved first and is the outer one's `size`; `any` reads nothing; the
// calculation's lengths are scaled by the zoom, `size` and percentages are not.
TEST(CalcSize, TheBasisIsSizedAndTheCalculationApplied) {
  Page p("<div id=c><div id=a><i></i></div><div id=b></div><div id=d><b></b></div><div id=e></div><div id=f></div>"
         "<div id=g><i></i></div><div id=h><i></i></div><div id=k><i></i></div><div id=z></div>"
         "<span id=s><i></i></span><div id=pp></div><div id=n></div><div id=o></div><div id=nan></div><div id=nan2></div>"
         "<div id=w><div id=o2></div><div id=t2></div></div></div>",
      "#c{width:400px} div{height:1px} i{display:block;width:30px;height:1px} b{display:block;height:10px}"
      " #a{width:calc-size(fit-content, size * 2)} #b{width:calc-size(auto, size / 2 + 1px)}"
      " #d{height:calc-size(auto, size + 5px)} #e{width:calc-size(any, 50% - 20px);height:calc-size(any, 3px)}"
      " #f{box-sizing:border-box;padding:0 10px;width:calc-size(auto, size / 2)}"
      " #g{width:calc-size(calc-size(fit-content, size + 10px), size * 2)}"
      " #h{width:10px;min-width:calc-size(min-content, size + 5px)} #k{max-width:calc-size(max-content, size - 10px)}"
      " #z{zoom:2;width:calc-size(auto, size - 100px)} #s{display:inline-block;width:calc-size(auto, size + 7px)}"
      " #pp{padding:0 10px;width:calc-size(auto, size / 2)} #n{width:10px;min-width:calc-size(auto, size + 50px)}"
      " #o{box-sizing:border-box;padding:0 20px;width:calc-size(auto, size - 1000px)} #nan{width:calc-size(any, NaN * 1px)}"
      " #nan2{width:calc-size(auto, size * NaN)} #w{width:min-content} #t2{width:10px}"
      " #o2{box-sizing:border-box;padding:0 20px;width:calc-size(auto, size - 1000px)}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(boxes[p.el("#a")].w, px(60));  // fit-content is the child's 30 px
  EXPECT_EQ(boxes[p.el("#b")].w, px(201)); // auto fills 400 px
  EXPECT_EQ(boxes[p.el("#d")].h, px(15));  // the content's 10 px
  EXPECT_EQ(boxes[p.el("#e")].w, px(180));
  EXPECT_EQ(boxes[p.el("#e")].h, px(3));
  EXPECT_EQ(boxes[p.el("#f")].w, px(200)); // `size` is the 400 px border box, not the 380 px content box
  EXPECT_EQ(boxes[p.el("#g")].w, px(80));  // (30 + 10) * 2
  EXPECT_EQ(boxes[p.el("#h")].w, px(35));
  EXPECT_EQ(boxes[p.el("#k")].w, px(20));
  EXPECT_EQ(boxes[p.el("#z")].w, px(200)); // (400 / 2 - 100) * 2
  EXPECT_EQ(boxes[p.el("#s")].w, px(37));  // the shrink-to-fit width, 30 px
  EXPECT_EQ(boxes[p.el("#pp")].w, px(210)); // content-box: `size` is the 380 px content box, halved, then the padding
  EXPECT_EQ(boxes[p.el("#n")].w, px(50));   // a min whose basis is auto: the automatic minimum, zero, plus 50 px
  EXPECT_EQ(boxes[p.el("#o")].w, px(40));   // below zero content: the content box is floored at zero
  EXPECT_EQ(boxes[p.el("#nan")].w, 0);      // a NaN result is 0 (CSS Values 4, 10.9)
  EXPECT_EQ(boxes[p.el("#nan2")].w, 0);     // ...also when only the used `size` makes it NaN
  EXPECT_EQ(boxes[p.el("#w")].w, px(40));   // the floored 40 px is #o2's min-content contribution too
}

// The basis behaves as its keyword for every purpose but resolution: under calc-size(auto, ...) a child's percentage
// height is of an indefinite size (auto), and a percentage in the calculation is of the containing block where it is
// definite and of zero where not.
TEST(CalcSize, TheBasisBehavesAsItsKeyword) {
  Page p("<div id=c><div id=a><div id=q></div><b></b></div></div><div id=d><div id=e></div></div>",
      "#c{width:400px;height:100px} b{display:block;height:10px} #a{height:calc-size(auto, size + 10%)} #q{height:50%}"
      " #e{height:calc-size(auto, size + 50% + 4px)}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#q")].h, 0);
  EXPECT_EQ(boxes[p.el("#a")].h, px(20)); // 10 px of content and 10% of 100 px
  EXPECT_EQ(boxes[p.el("#e")].h, px(4));  // #d's height is auto: 50% of zero
}

// ---- CSS Lists 3, 2 and 3: list items and their markers ----

// A marker's content: its own content list, else the list item's marker string; none makes no box (3.2). It comes
// before ::before in tree order (3.1).
TEST(Lists, MarkerContents) {
  struct Case {
    const char * sheet;
    const char * text;
  } cases[] = {
      {"#a{list-style-type:'* '}", "* "},
      {"#a{list-style-type:decimal}", "1. "},
      {"#a{list-style-type:none}", "<none>"},
      {"#a{list-style-type:none} #a::marker{content:'m'}", "m"},
      {"#a{counter-increment:note} #a::marker{content:'Note ' counter(note) ':'}", "Note 1:"},
      {"#a::marker{content:none}", "<none>"},
      {"#a{list-style-type:upper-roman}", "I. "},
      {"#a{list-style-type:disc}", "\u2022 "},
      {"#a{list-style-type:symbols(cyclic url(a.png))}", ""}, // refused by name (-): an image symbol, and no image callback
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", std::string("#a{display:list-item} ") + k.sheet);
    Context cx(p, false);
    layout(cx, viewport());
    EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_MARKER), k.text) << k.sheet;
  }
  {
    Page p("<div id=a></div>", "#a{display:list-item;quotes:'[' ']' '(' ')'} #a::marker{content:open-quote}"
                               " #a::before{display:block;content:open-quote}");
    Context cx(p, false);
    layout(cx, viewport());
    EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_MARKER), "[");
    EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_BEFORE), "(");
  }
}

// Only a list item has a marker (3.1), whatever its ::marker's content.
TEST(Lists, OnlyAListItemHasAMarker) {
  Page p("<div id=a></div>", "#a::marker{content:'m'}");
  Context cx(p);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_MARKER), "<none>");
}

// A list item is a block box; with no marker it is laid out in full, and with one its marker is laid out beside it
// (test_marker.cpp has the placement), the list item's height its own.
TEST(Lists, AListItemIsABlock) {
  Page p("<ul id=u><li id=l1></li><li id=l2></li></ul>", "ul{list-style:none} li{height:10px}");
  Context cx(p);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(boxes[p.el("#l1")], R(40, 16, 1240, 10));
  EXPECT_EQ(boxes[p.el("#l2")], R(40, 26, 1240, 10));
  Page q("<div id=a></div><div id=b></div>", "#a{display:list-item;list-style-type:'x';height:7px} #b{height:1px}");
  Context cq(q, false);
  boxes = layout(cq, viewport());
  EXPECT_EQ(boxes[q.el("#b")].y, px(7));
  EXPECT_TRUE(cq.refused.features.empty());
  EXPECT_EQ(boxes[q.el("#a")].h, px(7));
  Page f("<div id=a></div>", "#a{display:flow-root list-item;list-style-type:none;height:4px}");
  Context cf(f);
  boxes = layout(cf, viewport());
  EXPECT_EQ(boxes[f.el("#a")].h, px(4));
}

// A style change that changes a counter, whether an element is a list item, or whether a list item's marker makes a box,
// rebuilds, so the text after it follows.
TEST(Lists, ARestyleOfACounterRebuilds) {
  Page p("<div id=a></div><div id=b></div>",
      ".inc{counter-increment:c} #b::before{display:block;content:counter(c) '/' counter(list-item)} #a.li{display:list-item}"
      " #a{list-style-type:none} #a.t{list-style-type:'m'}");
  Context cx(p, false);
  layout(cx, viewport());
  EXPECT_EQ(TX(p, "#b", GLAY_PSEUDO_BEFORE), "0/0");
  GMARK_Tree_Node * a = p.el("#a");
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  // A list item increments list-item (Lists 3, 4.5), which #b then reads.
  const char * steps[][2] = {{"inc", "1/0"}, {"inc li", "1/1"}, {"inc li t", "1/1"}, {"li t", "0/1"}};
  const char * markers[] = {"<none>", "<none>", "m", "m"};
  for (size_t i = 0; i < 4; i++) {
    ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", steps[i][0], std::strlen(steps[i][0])), GMARK_TREE_OK);
    p.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
    layout(cx, viewport());
    EXPECT_EQ(TX(p, "#b", GLAY_PSEUDO_BEFORE), steps[i][1]) << steps[i][0];
    EXPECT_EQ(TX(p, "#a", GLAY_PSEUDO_MARKER), markers[i]) << steps[i][0];
  }
}

// ---- CSS Writing Modes 4: the principal writing mode, parallel and orthogonal flows ----

// The body's writing mode and direction are the root's used ones and the initial containing block's (8): in vertical-rl
// the blocks stack from the right edge, each as tall as the viewport.
TEST(WritingModes, TheBodysWritingModeIsThePrincipalOne) {
  Page p("<div id=a></div><div id=b></div>", "body{writing-mode:vertical-rl} #a{width:30px} #b{width:20px}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#a")], R(1250, 0, 30, 800));
  EXPECT_EQ(boxes[p.el("#b")], R(1230, 0, 20, 800));
  EXPECT_EQ(boxes[p.el("html")], R(1230, 0, 50, 800));
}

// The body is then in the writing mode of its parent box, so it establishes no formatting context by that: a child's margin collapses
// with its own. With containment on it nothing propagates, and it is in another writing mode.
TEST(WritingModes, MarginsCollapseThroughTheBodyThatTurnsTheRoot) {
  for (const char * html : {"horizontal-tb", "vertical-lr", "sideways-rl", "vertical-rl"}) {
    Page p("<div id=a></div>", std::string("html{writing-mode:") + html + "} body{writing-mode:vertical-rl;margin:8px} #a{width:30px;margin-right:16px}");
    Context cx(p);
    auto boxes = layout(cx, viewport(1280, 800));
    EXPECT_EQ(boxes[p.el("#a")], R(1280 - 16 - 30, 8, 30, 784)) << html;
    EXPECT_EQ(boxes[p.el("body")], R(1280 - 16 - 30, 8, 30, 784)) << html;
  }
  // A body that asks for a flow root is one.
  for (const char * own : {"contain:layout", "display:flow-root", "display:block flow-root", "--d:flow-root;display:var(--d)"}) {
    Page p("<div id=a></div>", std::string("body{writing-mode:vertical-rl;margin:8px;") + own + "} #a{width:30px;margin-right:16px}");
    Context cx(p);
    auto boxes = layout(cx, viewport(1280, 800));
    EXPECT_EQ(boxes[p.el("body")].w, px(46)) << own;
  }
}

// The body's direction, too: under rtl an over-constrained root ignores its left margin, so it sits at the right.
TEST(WritingModes, TheBodysDirectionIsTheRootsUsedOne) {
  Page p("", "html{width:600px} body{direction:rtl}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("html")].x, px(680));
}

// A body that is display: none gives nothing, and the root keeps its own writing mode.
TEST(WritingModes, ABodyThatIsNoneIsPassedOver) {
  Page p("", "html{writing-mode:vertical-lr;height:100px} body{display:none;writing-mode:vertical-rl}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  // vertical-lr: the root's block-start is the left edge; its inline size (height) is 100px, its width its content's.
  EXPECT_EQ(boxes[p.el("html")], R(0, 0, 0, 100));
}

// A parallel flow with the opposite block direction establishes an independent formatting context (3.1): its child's
// margin stays inside it, and it stacks in its parent's direction.
TEST(WritingModes, AReversedBlockDirectionIsIndependent) {
  Page p("<div id=c><div id=k></div></div><div id=d></div>",
      "body{writing-mode:vertical-rl} #c{writing-mode:vertical-lr;margin-right:7px} #k{width:10px;margin-left:5px}"
      " #d{width:4px;margin-right:3px}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#c")], R(1280 - 7 - 15, 0, 15, 800));
  EXPECT_EQ(boxes[p.el("#k")], R(1258 + 5, 0, 10, 800));
  // #c has no margin on its left, so #d's 3px is the whole gap.
  EXPECT_EQ(boxes[p.el("#d")], R(1258 - 3 - 4, 0, 4, 800));
}

// The parent box is the nearest ancestor that is not `display: contents` (3.2): a block in the writing mode of that box
// is not independent, whatever its parent element's writing mode, so its child's margin collapses through it. markup
// computes the display (flow-root for a box whose writing mode differs), and layout reads it.
TEST(WritingModes, TheParentBoxNotTheParentElement) {
  Page p("<div id=c><div id=k><div id=j></div></div></div><div id=d><div id=m><div id=n></div></div></div>",
      "#c{display:contents;writing-mode:vertical-rl} #k{writing-mode:horizontal-tb} #j,#n{height:10px;margin-top:6px}"
      " #d{display:contents} #m{writing-mode:vertical-lr;height:40px} #n{width:5px;margin-left:4px}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#j")].y, boxes[p.el("#k")].y);    // collapsed through #k
  EXPECT_EQ(boxes[p.el("#n")].x, boxes[p.el("#m")].x + px(4)); // #m is independent: its child's margin stays inside
}

// An orthogonal flow with a definite inline size (7.3): sized in its own writing mode (its height is its inline size,
// its width its content's), positioned in its parent's (its vertical margins collapse with its siblings', its auto
// horizontal margins centre it), and its percentages are of its containing block's sizes in the physical axes.
TEST(WritingModes, AnOrthogonalFlowWithADefiniteInlineSize) {
  Page p("<div id=a></div><div id=v><div id=k></div></div><div id=w></div><div id=b></div>",
      "#a{height:10px;margin-bottom:30px} #v{writing-mode:vertical-rl;height:100px;margin:20px auto 0} #k{width:30px}"
      " #w{writing-mode:vertical-lr;height:50px;width:25%;padding-top:10%} #b{height:1px}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#v")], R((1280 - 30) / 2.0, 40, 30, 100));
  EXPECT_EQ(boxes[p.el("#k")], R((1280 - 30) / 2.0, 40, 30, 100));
  EXPECT_EQ(boxes[p.el("#w")], R(0, 140, 320, 128 + 50));
  EXPECT_EQ(boxes[p.el("#b")].y, px(140 + 178));
}

// An orthogonal box's inline size is given in the space's block axis, and the cache keys on it. In quirks mode a
// parent whose height turns from auto to definite gives the child the same percentage basis (the walk had already
// reached that size) but a different max-height, so only that key tells the cached result is stale.
TEST(WritingModes, AnOrthogonalBoxsInlineSizeIsInItsCacheKey) {
  Page p("<div id=g><div id=p><div id=v></div></div></div>",
      "#g{height:200px} #v{writing-mode:vertical-rl;height:150px;max-height:50%} #p.h{height:200px}", true);
  Context cx(p, true, GLAY_DOCUMENT_QUIRKS);
  EXPECT_EQ(layout(cx, viewport())[p.el("#v")].h, px(150));
  GMARK_Tree_Node * par = p.el("#p");
  ASSERT_EQ(gmark_tree_element_set_attribute(par, nullptr, nullptr, "class", "h", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{par, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  EXPECT_EQ(layout(cx, viewport())[p.el("#v")].h, px(100));
}

// Changing the body's writing mode rebuilds, and the root follows it.
TEST(WritingModes, ARestyleOfTheBodysWritingModeReachesTheRoot) {
  Page p("<div id=a></div>", "#a{width:30px;height:20px} body.v{writing-mode:vertical-rl}");
  Context cx(p);
  auto boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#a")], R(0, 0, 30, 20));
  GMARK_Tree_Node * body = p.el("body");
  ASSERT_EQ(gmark_tree_element_set_attribute(body, nullptr, nullptr, "class", "v", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{body, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  boxes = layout(cx, viewport(1280, 800));
  EXPECT_EQ(boxes[p.el("#a")], R(1250, 0, 30, 20));
}

TEST(Refusal, TheStrictFormFailsNamingTheFeature) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"<div>X</div>", "", nullptr},
      {"<span></span>", "", nullptr},
      {"<div id=a>X</div>", "#a{unicode-bidi:plaintext}", nullptr},
      {"<div id=a>X<br>Y</div>", "#a{unicode-bidi:plaintext}", nullptr},
      {"<span id=a></span>", "#a{unicode-bidi:isolate}", nullptr},
      {"<div id=a>X</div>", "#a{writing-mode:vertical-rl;height:50px}", nullptr},
      {"<div id=a>X</div>", "#a{writing-mode:vertical-rl;height:50px;text-box-trim:trim-both}", nullptr},
      {"<div id=a></div>", "#a{display:flex}", nullptr},
      {"<div id=a></div>", "#a{display:grid-lanes}", nullptr},
      {"<div id=a></div>", "#a{display:inline-grid-lanes}", nullptr},
      {"<div id=a></div>", "#a{display:-webkit-box}", nullptr},
      {"<div id=a></div>", "#a{display:-webkit-inline-box}", nullptr},
      {"<div id=a></div>", "#a{display:-webkit-flex}", nullptr}, // markup computes it to flex
      {"<div id=a></div>", "#a{display:inline-table}", nullptr},
      {"<span id=a>X</span>", "#a{display:math}", nullptr}, // off MathML markup computes it to inline (CSS Display 3, 2.6)
      {"<div id=a>X</div>", "#a{display:block math}", nullptr}, // and this to block
      {"<div id=a></div>", "#a{display:list-item}", nullptr},
      {"<div id=a></div>", "#a{display:list-item;list-style-type:symbols(cyclic url(a.png))}",
          "generated content: a counter style with an image symbol, with no image callback in the styled tree"},
      {"<div id=a></div>", "#a{display:list-item;list-style-type:none}", nullptr},
      {"<div id=a></div>", "#a{display:list-item;list-style-type:none;list-style-image:url(a.png)}", "list-style-image: an image, with no image callback in the styled tree"},
      {"<span id=a>X</span><div>Y</div>", "#a{display:run-in}", nullptr},
      {"<div id=a></div>", "#a{float:left}", nullptr},
      {"<div id=a></div>", "#a{float:footnote}", nullptr},
      {"<div id=a></div>", "#a{width:min-content}", nullptr},
      {"<div id=a></div>", "#a{max-height:fit-content}", nullptr},
      {"<div id=a></div>", "#a{min-width:calc-size(max-content, size * 2)}", nullptr},
      {"<div id=a></div>", "#a{writing-mode:vertical-rl}", nullptr},
      {"<div id=a></div>", "#a{writing-mode:vertical-rl;height:50%}", nullptr},
      {"<div id=a></div>", "#a{writing-mode:vertical-rl;height:50px}", nullptr},
      {"<div id=a></div>", "#a::before{content:'x'}", nullptr},
      {"<div id=a></div>", "#a::before{content:'x';display:list-item}", nullptr},
      {"<div id=a></div>", "#a{white-space-collapse:preserve}", nullptr},
      {"<div id=a> </div>", "#a{white-space-collapse:preserve}", nullptr},
      {"<div id=a> <span id=s>x</span></div>", "#s{white-space-collapse:preserve}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, k.sheet);
    Context cx(p);
    GLAY_Error e{};
    layout(cx, viewport(), k.feature ? GLAY_ERR_UNSUPPORTED : GLAY_OK, &e);
    if (k.feature) {
      ASSERT_NE(e.field, nullptr) << k.body << k.sheet;
      EXPECT_STREQ(e.field, k.feature) << k.body << k.sheet;
    }
  }
}

// Every display a later step builds is refused by name with that step: each keyword, and each value markup keeps as two
// keywords.
TEST(Refusal, DisplaysGoToTheirSteps) {
  struct Case {
    const char * declaration;
    const char * want;
  } cases[] = {
      {"display:layout(x)", "display: layout() (custom layout is not implemented) (out)"},
      {"display:inline layout(x)", "display: layout() (custom layout is not implemented) (out)"},
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", std::string("#a{") + k.declaration + "}", false, true);
    Context cx(p, false);
    GLAY_Error e{};
    layout(cx, viewport(), GLAY_OK, &e);
    ASSERT_EQ(cx.refused.features.size(), 1u) << k.declaration;
    EXPECT_EQ(cx.refused.features[0], k.want) << k.declaration;
  }
}

// anchor-size() in a sizing property is anchor positioning's (4), on the absolutely positioned box it can name an anchor
// for; on any other box markup computes it to the initial value (CSS Anchor Positioning 1, "Resolution of
// anchor-size()"), so nothing is refused.
// MathML Core's displays, from the CSS modules' sheet: the math root is `inline math` (`block math` for display=block),
// every other MathML element `block math`, and mtable, mtr and mtd a table, a row and a cell. Each makes its box.
TEST(Refusal, EveryDisplayOfMathMLIsBuilt) {
  struct Case {
    const char * body;
    std::vector<std::string> want;
  } cases[] = {
      {"<math id=m><mo id=t>x</mo></math>", {}},
      {"<math id=m><mi>x</mi></math>", {}},
      {"<math id=m display=block><mi>x</mi></math>", {}},
      {"<math id=m style='display:block'><mtable id=t><mtr><mtd>x</mtd></mtr></mtable></math>", {}},
      {"<math id=m style='display:block'><mtr id=t><mtd>x</mtd></mtr></math>", {}},
      {"<math id=m style='display:block'><mtd id=t>x</mtd></math>", {}},
      // semantics shows its first child only; it is a math box itself, so neither is walked into.
      {"<math id=m style='display:block'><mi id=t>x</mi><semantics><mi>y</mi><annotation>z</annotation></semantics></math>",
          {}},
  };
  for (const Case & k : cases) {
    Page p(k.body, "mtd{padding:0}", false, true); // (the sheet's are in ex, which no font here has)
    Context cx(p, false);
    auto boxes = layout(cx, viewport());
    EXPECT_EQ(cx.refused.features, k.want) << k.body;
    EXPECT_EQ(boxes.count(p.el("#m")), 1u) << k.body;
    if (strstr(k.body, "id=t")) {
      EXPECT_EQ(boxes.count(p.el("#t")), k.want.empty() ? 1u : 0u) << k.body;
    }
  }
}

TEST(Refusal, TheReportingFormLaysOutTheRest) {
  Page p("<div id=a>X</div><span id=s>Y</span><div id=b></div>",
      "#a{height:20px;text-autospace:punctuation} #s{text-autospace:punctuation} #b{height:5px}");
  Context cx(p, false);
  auto boxes = layout(cx, viewport());
  // A refused property is laid out as its initial value: text-autospace as normal. The span's line is
  // 16px of the test font at line-height: normal, its anonymous block's.
  EXPECT_EQ(boxes[p.el("#a")], R(0, 0, 1280, 20));
  EXPECT_EQ(boxes[p.el("#s")], R(0, 20, 16, 16));
  EXPECT_EQ(boxes[p.el("#b")].y, px(36));
  std::vector<std::string> want = {"text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)",
      "text-autospace: punctuation (the pinned text defines it only by a reference outside the pin) (out)"};
  EXPECT_EQ(cx.refused.features, want);
  // Reported again at every layout, for the tree as it is.
  layout(cx, viewport(1000));
  EXPECT_EQ(cx.refused.features.size(), 4u);
}

// A context in one document mode over a page (the reporting form, its refusals kept).
struct ModeContext {
  Refused refused;
  GLAY_Context * c = nullptr;
  ModeContext(const GLAY_StyledTree * t, GLAY_DocumentMode mode) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = t;
    o.registry = registry();
    o.strict = false;
    o.mode = mode;
    o.refused = &Refused::fn;
    o.refused_user = &refused;
    EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  }
  ModeContext(const ModeContext &) = delete;
  ModeContext & operator=(const ModeContext &) = delete;
  ~ModeContext() {
    glay_context_destroy(c);
  }
  // The block sizes of the root, the body and the body's children, in 1/64 px.
  std::vector<int32_t> sizes(const GLAY_Environment & env) {
    std::vector<int32_t> out;
    GLAY_LayoutResult * res = nullptr;
    EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
    if (!res) {
      return out;
    }
    const GLAY_Fragment * root = glay_fragment_child(glay_layout_result_fragment(res), 0);
    const GLAY_Fragment * body = root ? glay_fragment_child(root, 0) : nullptr;
    if (root && body) {
      out.push_back(glay_unit_to_raw(glay_fragment_size(root).block_size));
      out.push_back(glay_unit_to_raw(glay_fragment_size(body).block_size));
      for (size_t i = 0; i < glay_fragment_child_count(body); i++) {
        out.push_back(glay_unit_to_raw(glay_fragment_size(glay_fragment_child(body, i)).block_size));
      }
    }
    glay_layout_result_unref(res);
    return out;
  }
};

// The Quirks Mode Standard's block quirks, in quirks mode only: the html element fills the viewport less its margins
// (§3.6), the body element fills the html element's content box less its own (§3.7), and a percentage height skips
// auto-height block containers up to the initial containing block (§3.5). Limited-quirks mode has only line quirks,
// so its blocks lay out as no-quirks mode's, and nothing is refused for the mode itself.
TEST(Quirks, TheBlockQuirksHoldInQuirksModeOnly) {
  Page p("<div id=a></div><div id=p></div>", "body{margin:5px 0 7px} #a{height:10px} #p{height:25%}", true);
  {
    ModeContext q(p.t(), GLAY_DOCUMENT_QUIRKS);
    std::vector<int32_t> want = {px(800), px(800 - 12), px(10), px(197)}; // (a quarter of 788)
    EXPECT_EQ(q.sizes(viewport()), want);
    EXPECT_TRUE(q.refused.features.empty());
  }
  for (GLAY_DocumentMode m : {GLAY_DOCUMENT_NO_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS}) {
    ModeContext q(p.t(), m);
    // The percentage of an auto height is auto, and nothing fills.
    std::vector<int32_t> want = {px(5 + 10 + 7), px(10), px(10), px(0)};
    EXPECT_EQ(q.sizes(viewport()), want) << m;
    EXPECT_TRUE(q.refused.features.empty()) << m;
  }
}

// §3.6 and §3.7 step 3 take the larger of the filled size and the size the box has otherwise, after its max-height;
// content taller than the fill makes the box taller; a non-auto height does not fill.
TEST(Quirks, TheFillIsAFloorOverTheNormalSize) {
  struct Case {
    const char * sheet;
    std::vector<int32_t> want;
  } cases[] = {
      {"html{max-height:200px} body{max-height:100px} #a{height:10px}", {px(800), px(800), px(10)}},
      {"#a{height:900px}", {px(900), px(900), px(900)}},
      {"html{height:300px;padding:6px} body{margin:8px} #a{height:10px}", {px(312), px(284), px(10)}},
      {"body{height:50px} #a{height:10px}", {px(800), px(50), px(10)}},
      // calc-size(auto, ...) is not `auto`: such a box does not fill, and a percentage's containing block does not skip it (3.5).
      {"body{height:calc-size(auto,size)} #a{height:10px}", {px(800), px(10), px(10)}},
      {"html{height:calc-size(auto,size)} #a{height:10px}", {px(10), px(10), px(10)}},
      {"body{height:calc-size(auto,size + 3px)} #a{height:50%}", {px(800), px(3), px(0)}},
      {"body{float:left;width:50px} #a{height:10px}", {px(800), px(10), px(10)}}, // (§3.7: a floated body does not fill)
  };
  for (const Case & k : cases) {
    Page p("<div id=a></div>", k.sheet, true);
    ModeContext q(p.t(), GLAY_DOCUMENT_QUIRKS);
    EXPECT_EQ(q.sizes(viewport()), k.want) << k.sheet;
  }
}

// Where the walk of §3.5 passes the html and body elements, what they are filled to is the basis: both browsers do so, and the text,
// which says the initial containing block, has an issue on it (whatwg/quirks 28). The values are web-platform-tests' in a 200px
// high viewport, with body margins of 8px where the sheet sets none.
TEST(Quirks, APercentageHeightIsOfTheFilledBody) {
  const struct {
    const char * sheet;
    double want;
  } cases[] = {{"", 184}, {"body{margin:0}", 200}, {"body{margin:0;padding:10px}", 180}, {"body{margin:0;border:10px solid}", 180},
      {"html{margin:10px}", 164}, {"html{padding:10px}", 164}, {"html{border:10px solid}", 164}, {"html{height:100%;margin:10px}", 184},
      {"body{height:100%;margin:10px}", 200}, {"body{margin:99px 0}", 2}, {"body{margin:110px 0}", 0}, {"body{float:left}", 200}};
  for (const auto & k : cases) {
    Page p("<div><div id=a></div></div>", (std::string("body{margin:8px} #a{height:100%}") + k.sheet).c_str(), true);
    ModeContext q(p.t(), GLAY_DOCUMENT_QUIRKS);
    EXPECT_EQ(q.sizes(viewport(400, 200)).back(), px(k.want)) << k.sheet;
  }
}

// §3.5 is for "an element whose height is a <percentage>": a min-height or max-height percentage of a box whose
// height is not one resolves against its containing block, which is auto here (0 and none); a percentage height's
// min and max share its walked containing block.
TEST(Quirks, OnlyAPercentageHeightWalksUp) {
  Page p("<div id=m></div><div id=n><div id=k></div></div><div id=h></div>",
      "#m{min-height:10%} #n{max-height:5%} #k{height:100px} #h{height:1%;min-height:20%}", true);
  ModeContext q(p.t(), GLAY_DOCUMENT_QUIRKS);
  std::vector<int32_t> want = {px(800), px(800), px(0), px(100), px(160)};
  EXPECT_EQ(q.sizes(viewport()), want);
}

// The quirks name the html and body elements, so quirks mode needs a tree that can say which they are.
TEST(Quirks, QuirksModeNeedsTheTreesHtmlNames) {
  Page p("", "", true);
  GLAY_StyledTree t = *p.t();
  t.html_name = nullptr;
  for (GLAY_DocumentMode m : {GLAY_DOCUMENT_NO_QUIRKS, GLAY_DOCUMENT_LIMITED_QUIRKS, GLAY_DOCUMENT_QUIRKS}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = &t;
    o.registry = registry();
    o.strict = true;
    o.mode = m;
    GLAY_Context * c = nullptr;
    GLAY_Error e{};
    GLAY_Result r = glay_context_create(&o, &c, &e);
    if (m == GLAY_DOCUMENT_QUIRKS) {
      EXPECT_EQ(r, GLAY_ERR_UNSUPPORTED);
      EXPECT_STREQ(e.field, "html_name");
    } else {
      EXPECT_EQ(r, GLAY_OK) << m;
    }
    glay_context_destroy(c);
  }
}

// The margin collapsing quirks (HTML Standard, Rendering) are markup's, and depend on the body's other children: a
// blank `p` with no substantial previous sibling loses both its block margins, and a text sibling that is not white
// space makes it keep them. Markup's style version for the `p` moves exactly when its computed value changes, after
// the tree version moves on the text edit; a text edit regenerates layout's boxes, so the layout after it is the
// scratch layout of the page as it now is. (The non-blank text is refused as inline content until 3.3, and laid out
// as absent, but it is still a substantial sibling to markup.)
TEST(Quirks, ASiblingTextEditReachesTheMarginQuirk) {
  Page p("<p id=a style=height:10px></p><div id=b style=height:5px></div>", "body{margin:0}", true);
  GMARK_Tree_Node * body = p.el("body");
  GMARK_Tree_Node * a = p.el("#a");
  GMARK_Tree_Node * text = nullptr;
  ASSERT_EQ(gmark_tree_create_text(p.markup, " ", 1, &text), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_insert_before(body, text, a), GMARK_TREE_OK);
  p.sync();
  ModeContext q(p.t(), GLAY_DOCUMENT_QUIRKS);
  auto version = [&]() {
    uint64_t v = 0;
    EXPECT_EQ(gmark_cssom_document_computed_style_version(p.doc, a, nullptr, 0, &v), GMARK_CSS_OK);
    return v;
  };
  // The body fills the viewport (800); the p's two margins are zero, so b is right under it.
  auto b_offset = [&]() {
    GLAY_LayoutResult * res = nullptr;
    GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(q.c, &env, &res, nullptr), GLAY_OK);
    const GLAY_Fragment * bd = glay_fragment_child(glay_fragment_child(glay_layout_result_fragment(res), 0), 0);
    int32_t y = glay_unit_to_raw(glay_fragment_child_offset(bd, 1).block_offset);
    glay_layout_result_unref(res);
    return y;
  };
  EXPECT_EQ(b_offset(), px(10));
  const char * edits[] = {"x", "y"};
  uint64_t before = version();
  uint64_t tree = gmark_cssom_markup_tree_version(p.markup);
  for (const char * d : edits) {
    ASSERT_EQ(gmark_tree_node_set_data(text, d, std::strlen(d)), GMARK_TREE_OK);
    p.sync();
    EXPECT_NE(gmark_cssom_markup_tree_version(p.markup), tree) << "the tree version moves on a text-data edit";
    tree = gmark_cssom_markup_tree_version(p.markup);
    GLAY_Change ch{text, GLAY_CHANGE_TEXT};
    ASSERT_EQ(glay_context_changed(q.c, &ch, 1, nullptr), GLAY_OK);
    // The p now has a substantial previous sibling: both its 1em margins come back. Its block-start margin collapses
    // through the body's top (the refused text is laid out as absent), so inside the body only the end margin shows.
    EXPECT_EQ(b_offset(), px(10 + 16)) << d;
    if (std::strcmp(d, "x") == 0) {
      EXPECT_NE(version(), before) << "white space to text changes the p's computed margins";
    } else {
      EXPECT_EQ(version(), before) << "one text for another leaves them";
    }
    before = version();
  }
}

TEST(Context, OptionsAreChecked) {
  Page p("");
  GLAY_Context * c = nullptr;
  GLAY_ContextOptions o = glay_context_options_default();
  GLAY_Error e{};
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "tree");
  o.tree = p.t();
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "registry");
  o.registry = registry();
  o.strict = false;
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "refused");
  o.strict = true;
  o.size = 4;
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "size");
  o.size = offsetof(GLAY_ContextOptions, mode); // a header from before the mode
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "size");
  o.size = sizeof o;
  o.mode = static_cast<GLAY_DocumentMode>(3);
  EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "mode");
  o.mode = GLAY_DOCUMENT_NO_QUIRKS;
  ASSERT_EQ(glay_context_create(&o, &c, &e), GLAY_OK);
  GLAY_Environment env = viewport();
  env.viewport_height = U(-1);
  GLAY_LayoutResult * res = nullptr;
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_layout(c, nullptr, &res, &e), GLAY_ERR_INVALID);
  GLAY_Change bad{};
  EXPECT_EQ(glay_context_changed(c, &bad, 1, &e), GLAY_ERR_INVALID);
  glay_context_destroy(c);
  glay_context_destroy(nullptr);
}

// ---- the result cache (design.md §4) ----

TEST(Cache, AnUnchangedLayoutIsTheCachedOne) {
  Page p("<div id=a></div><div id=b></div>", "div{height:10px}");
  Context cx(p);
  layout(cx, viewport());
  GLAY_ContextStats s1 = glay_context_stats(cx.c);
  EXPECT_EQ(s1.box_builds, 1u);
  EXPECT_EQ(s1.cache_hits, 0u);
  layout(cx, viewport());
  GLAY_ContextStats s2 = glay_context_stats(cx.c);
  EXPECT_EQ(s2.layouts, s1.layouts);
  EXPECT_EQ(s2.cache_hits, 1u); // the initial containing block, whole
  // A wider viewport: every box is laid out again (their used widths changed).
  layout(cx, viewport(1000));
  GLAY_ContextStats s3 = glay_context_stats(cx.c);
  EXPECT_EQ(s3.layouts, s2.layouts + 5); // the viewport, html, body, #a, #b
}

TEST(Cache, ARestyleRelaysTheBoxAndItsAncestorsOnly) {
  Page p("<div id=a><div id=k></div></div><div id=b><div id=m></div></div>", "#k,#m{height:10px} #a.w{padding-top:3px}");
  Context cx(p);
  layout(cx, viewport());
  GLAY_ContextStats s1 = glay_context_stats(cx.c);
  GMARK_Tree_Node * a = p.el("#a");
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "w", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  auto boxes = layout(cx, viewport());
  GLAY_ContextStats s2 = glay_context_stats(cx.c);
  EXPECT_EQ(s2.box_builds, 1u);
  // #a, body, html and the viewport are laid out again; #k (same space) and #b (same space) come from the cache.
  EXPECT_EQ(s2.layouts - s1.layouts, 4u);
  EXPECT_EQ(s2.cache_hits - s1.cache_hits, 2u);
  EXPECT_EQ(boxes[p.el("#k")].y, px(3));
  EXPECT_EQ(boxes[p.el("#m")].y, px(13));
}

// The boxes an edit generates again (GLAY_ContextStats::boxes): none for a style its box takes in place or a new viewport, and at
// most as many as the tree has for any other.
TEST(Cache, TheBoxesAnEditGeneratesAreCounted) {
  Page p("<div id=a>X</div><div id=b><div id=c></div></div>", "body{font:10px/10px Ahem} .h{height:5px}");
  Context cx(p);
  layout(cx, viewport());
  // The viewport's, html, body, #a and its text, #b, #c.
  EXPECT_EQ(glay_context_stats(cx.c).boxes, 7u);
  layout(cx, viewport(900));
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#c"), nullptr, nullptr, "class", "h", 1), GMARK_TREE_OK);
  p.sync();
  GLAY_Change style{p.el("#c"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &style, 1, nullptr), GLAY_OK);
  layout(cx, viewport(900));
  EXPECT_EQ(glay_context_stats(cx.c).boxes, 7u);
  GMARK_Tree_Node * t = gmark_tree_node_first_child(p.el("#a"));
  ASSERT_EQ(gmark_tree_node_set_data(t, "XX", 2), GMARK_TREE_OK);
  GLAY_Change text{t, GLAY_CHANGE_TEXT};
  ASSERT_EQ(glay_context_changed(cx.c, &text, 1, nullptr), GLAY_OK);
  layout(cx, viewport(900));
  EXPECT_GT(glay_context_stats(cx.c).boxes, 7u);
  EXPECT_LE(glay_context_stats(cx.c).boxes, 14u);
}

TEST(Cache, AChangeOfDisplayRebuildsTheBoxes) {
  Page p("<div id=a></div><div id=b></div>", "div{height:10px} .gone{display:none}");
  Context cx(p);
  layout(cx, viewport());
  GMARK_Tree_Node * a = p.el("#a");
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "gone", 4), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, 2u);
  EXPECT_EQ(boxes.count(a), 0u);
  EXPECT_EQ(boxes[p.el("#b")].y, 0);
}

// markup makes a document's compute context again when an @property rule changes. The styles the kept boxes hold are of
// the old one, and a restyle reads them beside the new ones (it compares the two): they keep their context alive (a run
// under ASan sees a read of freed memory where they do not).
TEST(Cache, HeldStylesOutliveTheirComputeContext) {
  Page p("<style id=s2>#a{color:red}</style><div id=a><div id=k></div></div>", "#k{height:10px}");
  // The adapter's table cut short before the container callbacks: with them, a new compute context is a new conditions
  // object and a new report of container reads, and the boxes are generated again (the test below).
  GLAY_StyledTree t = *p.t();
  t.size = offsetof(GLAY_StyledTree, containers);
  p.tree = &t;
  Context cx(p);
  layout(cx, viewport());
  GMARK_CSSOM_Sheet * sh = gmark_cssom_markup_sheet_of(p.binding, p.el("#s2"));
  ASSERT_NE(sh, nullptr);
  const std::string reg = "@property --m { syntax: \"<length>\"; inherits: false; initial-value: 4px }";
  const std::string use = "#a { padding-top: var(--m) }";
  ASSERT_EQ(gmark_cssom_sheet_insert_rule(sh, reg.data(), reg.size(), 0, nullptr, nullptr), GMARK_CSS_OK);
  ASSERT_EQ(gmark_cssom_sheet_insert_rule(sh, use.data(), use.size(), 1, nullptr, nullptr), GMARK_CSS_OK);
  gmark_cssom_sheet_release(sh);
  p.sync();
  GLAY_Change ch{p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, 1u) << "restyled in place";
  EXPECT_EQ(boxes[p.el("#k")].y, px(4));
}

// With the container callbacks, a new compute context (an @property rule inserted) makes the adapter give the document a
// new conditions object, whose container interface computes in that context: the boxes are generated again, and a
// container query is still answered. Markup keeps its report of container reads across the change.
TEST(Cache, ANewComputeContextMakesTheConditionsAgain) {
  Page p("<style id=s2>#a{color:red}</style><div id=a><div id=k></div></div>",
      "#a{container-type:inline-size;width:300px} #k{height:10px} @container (width > 200px) { #k { width: 7px } }");
  Context cx(p);
  layout(cx, viewport());
  const uint64_t builds = glay_context_stats(cx.c).box_builds;
  GMARK_CSSOM_Sheet * sh = gmark_cssom_markup_sheet_of(p.binding, p.el("#s2"));
  ASSERT_NE(sh, nullptr);
  const std::string reg = "@property --m { syntax: \"<length>\"; inherits: false; initial-value: 4px }";
  const std::string use = "#a { padding-top: var(--m) }";
  ASSERT_EQ(gmark_cssom_sheet_insert_rule(sh, reg.data(), reg.size(), 0, nullptr, nullptr), GMARK_CSS_OK);
  ASSERT_EQ(gmark_cssom_sheet_insert_rule(sh, use.data(), use.size(), 1, nullptr, nullptr), GMARK_CSS_OK);
  gmark_cssom_sheet_release(sh);
  p.sync();
  GLAY_Change ch{p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  auto boxes = layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, builds + 1);
  EXPECT_EQ(boxes[p.el("#k")], R(0, 4, 7, 10));
}

// A style made with its parents given (a box on a ::first-line's line) has no version to compare: a context that holds
// one builds its boxes again at every layout, and lays out the same.
TEST(Cache, ParentedStylesRebuildEveryLayout) {
  Page p("<div id=a><span id=s>X</span></div>", "body{font:20px/1 Ahem} #a::first-line{font-size:30px}");
  Context cx(p);
  auto first = layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, 1u);
  auto second = layout(cx, viewport());
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, 2u);
  EXPECT_EQ(first[p.el("#s")], second[p.el("#s")]);
  EXPECT_EQ(second[p.el("#s")].w, px(30));
  // Without a ::first-line that reaches a box, the boxes are kept.
  Page q("<div id=a>X</div>", "body{font:20px/1 Ahem} #a::first-line{font-size:30px}");
  Context cq(q);
  layout(cq, viewport());
  layout(cq, viewport());
  EXPECT_EQ(glay_context_stats(cq.c).box_builds, 1u);
}

// The result cache's gate (design.md §4, §12): over generated edit sequences, the incremental layout equals a
// layout from scratch after every edit. It is seen to fail: an edit the caller does not report leaves the
// incremental result stale, and the comparison catches it.
// A layout that may be refused: the boxes, or the result, the refused feature and the message.
std::map<const void *, Rect> try_layout(Context & cx, const GLAY_Environment & env, GLAY_Result * r, std::string * field,
    std::string * message) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  std::map<const void *, Rect> out;
  g_pseudo.clear();
  g_text.clear();
  *r = glay_context_layout(cx.c, &env, &res, &e);
  *field = e.field ? e.field : "";
  *message = e.message ? e.message : "";
  if (*r == GLAY_OK) {
    walk(glay_layout_result_fragment(res), 0, 0, out);
    glay_layout_result_unref(res);
  }
  return out;
}

TEST(Cache, IncrementalEqualsScratchOverGeneratedEdits) {
  const char * classes[] = {"", "w1", "w2", "m1", "m2", "p1", "h1", "h2", "n", "f", "bb", "mx", "c", "g", "vr", "vl", "ht", "li",
      "q", "i1", "i2", "i3", "i4", "t1", "t2", "t3", "k1", "k2", "k3", "k4", "k5", "k6", "k7", "ko", "a1", "a2", "a3", "a4",
      "a5", "l1", "l2", "l3", "cr", "ri", "fl", "fe", "fx", "ix", "tb", "td"};
  const std::string sheet =
      ".w1{width:300px} .w2{width:40%} .m1{margin:7px auto 3px} .m2{margin:-5px 11px 13px -2px} .p1{padding:9px 1% 4px}"
      ".h1{height:33px} .h2{height:20%;min-height:6px} .n{display:none} .f{display:flow-root;margin-top:12px}"
      ".bb{box-sizing:border-box;width:50%;padding:5px;border:2px solid} .mx{max-width:120px;min-height:9px}"
      ".c{display:contents;padding-top:8px} .g::before{content:'';display:block;height:4px;margin-top:6px}"
      ".g::after{content:'';display:flow-root;height:3px}"
      ".vr{writing-mode:vertical-rl;height:60px;margin:4px auto} .vl{writing-mode:vertical-lr;height:40px}"
      ".ht{writing-mode:horizontal-tb;width:50px;margin-left:auto}"
      ".li{display:list-item;list-style-type:none;counter-increment:k;margin-top:3px}"
      ".q::after{content:open-quote;quotes:none;display:block;height:2px}"
      // Inline boxes and what an inline formatting context reads (step 3.3a).
      // (unicode-bidi: the user-agent sheet isolates a div, and an isolate around more than one text run is refused; an
      // override and an embedding are taken on an inline box, and plaintext on a block container, step 3.3g.)
      ".i1,.i2,.i3,.i4{display:inline;unicode-bidi:normal} .i1{padding:0 3px;margin-left:2px;unicode-bidi:bidi-override;direction:rtl}"
      ".i2{vertical-align:5px;line-height:30px} .i3{box-decoration-break:clone;border-right:4px solid;unicode-bidi:embed;direction:rtl}"
      ".i4{font-size:10px}"
      ".t1{text-align:center;width:90px} .t2{text-indent:15px;line-height:25px;unicode-bidi:plaintext} .t3{white-space:pre;width:70px}"
      // The intrinsic size keywords, which measure (step 3.5), and an orthogonal flow sized from its content.
      ".k1{width:min-content} .k2{width:max-content;padding-left:5%} .k3{width:fit-content;padding:0 4px}"
      ".k4{width:30px;min-width:max-content} .k5{width:fit-content(50px)} .k6{max-width:min-content}"
      ".k7{width:stretch;margin:0 5px;min-height:min-content} .ko{writing-mode:vertical-rl;margin:2px}"
      // Atomic inlines (step 3.3b): #e11 is an inline-block in #e9's line, edited by its own width, its child's text
      // and its vertical-align; a4 makes any box one, a5 an inline-block that is a scroll container.
      " span#e11{display:inline-block;unicode-bidi:normal} .a1{width:35px} .a2{vertical-align:top}"
      " .a3{vertical-align:7px;margin:3px -4px 0 6px} .a4{display:inline-block;padding:2px}"
      " .a5{display:inline-block;overflow:hidden;width:50%;margin-bottom:4px}"
      // Markers (step 3.3c): a list-style-type change (l1 and l2), a list-style-position change (l3), a counter change
      // (cr, which every decimal marker after it reads), and a run-in (ri) inserted before a parent's first child, so
      // that it joins the block after it when there is one.
      " .l1,.l2,.l3{display:list-item;padding-left:30px} .l1{list-style-type:'* '} .l2{list-style-type:decimal}"
      " .l3{list-style-type:'- ';list-style-position:inside} .cr{counter-reset:list-item 4}"
      " .ri{display:run-in;unicode-bidi:normal}"
      // The first line and the first letter (step 3.3d): a ::first-line font size and spacing, which move where the
      // first line ends (fl, fe), a ::first-letter (fx) and an initial letter (ix), text-box-trim (tb) and a decoration
      // (td), which moves nothing.
      " .fl::first-line{font-size:30px} .fe::first-line{word-spacing:25px;text-decoration:underline}"
      " .fx::first-letter{font-size:35px;padding-left:2px} .ix::first-letter{initial-letter:2}"
      " .tb{text-box:trim-both cap alphabetic;line-height:30px} .td{text-decoration:underline}";
  const std::string body_text = "<div id=e0><div id=e1></div><div id=e2><div id=e3></div><div id=e4></div></div></div>"
                           "<div id=e5><div id=e6><div id=e7></div></div></div><div id=e8> </div><div id=e9>Y<span "
                           "id=e10>Z Z</span><span id=e11>W W</span></div>";
  // White space, which makes no box between blocks, and text, which makes lines (wrapping in the narrower widths); the
  // last is Thai, whose breaks the context's word-list segmenter finds (step 3.3e).
  const char * spaces[] = {" ", "\n\t", "  \r\n ", "", "X", "XX XX XXX", " X  X\nX XXXXXXX XX X X X ",
      "\u0e20\u0e32\u0e29\u0e32\u0e44\u0e17\u0e22 \u0e1b\u0e23\u0e30\u0e40\u0e17\u0e28\u0e44\u0e17\u0e22"};
  std::mt19937 rng(20261207);
  // The br edits draw from a stream of their own, so that the other edits, and the counts below, are what they were.
  std::mt19937 brng(20261208);
  size_t compared = 0, hits = 0, refused = 0, measures = 0, measure_hits = 0, run_ins = 0, segmenters = 0, br_inserts = 0,
         br_removes = 0, br_laid = 0, plain = 0, plain_hits = 0;
  std::map<std::string, size_t> why; // what was refused, and how often
  // Forty sequences in no-quirks mode, then twenty in quirks mode, where the html and body fill quirks read the
  // available block size, percentage heights walk up through auto heights (the h2 class), and the line height quirks
  // shape every line box (step 3.3e).
  for (int seq = 0; seq < 60; seq++) {
    bool quirks = seq >= 40;
    GLAY_DocumentMode mode = quirks ? GLAY_DOCUMENT_QUIRKS : GLAY_DOCUMENT_NO_QUIRKS;
    const char * const * texts = spaces;
    size_t text_count = sizeof spaces / sizeof spaces[0];
    Page live(body_text, sheet, quirks);
    Context inc(live, true, mode);
    GLAY_Environment env = viewport(1280, 800, 1);
    layout(inc, env);
    std::vector<std::pair<GMARK_Tree_Node *, GMARK_Tree_Node *>> brs; // each br inserted and still in, with its parent
    auto pick = [&]() {
      return classes[rng() % (sizeof classes / sizeof classes[0])];
    };
    for (int step = 0; step < 12; step++) {
      unsigned kind = rng() % 10;
      if (kind < 2) {
        env = viewport(600 + rng() % 1000, 300 + rng() % 600, env.version + 1);
      }
      else if (kind == 2) {
        // A child list: a new element, with a class, at the end of one of the ten; a run-in is a span with text,
        // inserted before the first child.
        char sel[8];
        std::snprintf(sel, sizeof sel, "#e%u", unsigned(rng() % 12));
        GMARK_Tree_Node * parent = live.el(sel);
        GMARK_Tree_Node * k = nullptr;
        // One in four is a run-in, so that the sequences hold enough of them.
        bool run_in = rng() % 4 == 0;
        const char * cls = run_in ? "ri" : pick();
        run_ins += run_in;
        ASSERT_EQ(gmark_tree_create_element(live.markup, GMARK_TREE_NS_HTML, nullptr, run_in ? "span" : "div", &k),
            GMARK_TREE_OK);
        ASSERT_EQ(gmark_tree_element_set_attribute(k, nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
        if (run_in) {
          GMARK_Tree_Node * t = nullptr;
          ASSERT_EQ(gmark_tree_create_text(live.markup, "R", 1, &t), GMARK_TREE_OK);
          ASSERT_EQ(gmark_tree_append_child(k, t), GMARK_TREE_OK);
        }
        ASSERT_EQ(gmark_tree_insert_before(parent, k, run_in ? gmark_tree_node_first_child(parent) : nullptr), GMARK_TREE_OK);
        live.sync();
        GLAY_Change ch{parent, GLAY_CHANGE_CHILDREN};
        ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
      }
      else if (kind == 3) {
        // A text node's data.
        // #e8's, #e10's, or the text inside the inline-block #e11.
        static const char * const holders[] = {"#e8", "#e10", "#e11"};
        // (Its first text child: a run-in may have been inserted before it.)
        GMARK_Tree_Node * t = gmark_tree_node_first_child(live.el(holders[rng() % 3]));
        while (t && gmark_tree_node_kind(t) != GMARK_TREE_KIND_TEXT) {
          t = gmark_tree_node_next_sibling(t);
        }
        ASSERT_NE(t, nullptr);
        const char * sp = texts[rng() % text_count];
        ASSERT_EQ(gmark_tree_node_set_data(t, sp, std::strlen(sp)), GMARK_TREE_OK);
        live.sync();
        GLAY_Change ch{t, GLAY_CHANGE_TEXT};
        ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
      }
      else {
        // A class on one of the ten, or on the html or the body element: in quirks mode a change of the html
        // element's margins changes what the body is offered to fill and nothing the body's percentages read.
        char sel[8];
        unsigned which = rng() % 14;
        if (which < 12) {
          std::snprintf(sel, sizeof sel, "#e%u", which);
        } else {
          std::snprintf(sel, sizeof sel, "%s", which == 12 ? "html" : "body");
        }
        GMARK_Tree_Node * n = live.el(sel);
        const char * cls = pick();
        ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "class", cls, std::strlen(cls)), GMARK_TREE_OK);
        live.sync();
        GLAY_Change ch{n, GLAY_CHANGE_STYLE};
        ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
      }
      bool br_step = brng() % 6 == 0;
      if (br_step) {
        // A br inserted among the inline content of #e9 or #e10, before any of its children or at the end, or one
        // inserted earlier removed: a forced line break made or taken away.
        GMARK_Tree_Node * parent = nullptr;
        if (brs.empty() || brng() % 2 == 0) {
          parent = live.el(brng() % 2 ? "#e9" : "#e10");
          std::vector<GMARK_Tree_Node *> kids{nullptr};
          for (GMARK_Tree_Node * k = gmark_tree_node_first_child(parent); k; k = gmark_tree_node_next_sibling(k)) {
            kids.push_back(k);
          }
          GMARK_Tree_Node * br = nullptr;
          ASSERT_EQ(gmark_tree_create_element(live.markup, GMARK_TREE_NS_HTML, nullptr, "br", &br), GMARK_TREE_OK);
          ASSERT_EQ(gmark_tree_insert_before(parent, br, kids[brng() % kids.size()]), GMARK_TREE_OK);
          brs.emplace_back(br, parent);
          br_inserts++;
        } else {
          size_t i = brng() % brs.size();
          parent = brs[i].second;
          ASSERT_EQ(gmark_tree_remove(brs[i].first), GMARK_TREE_OK);
          brs.erase(brs.begin() + std::ptrdiff_t(i));
          br_removes++;
        }
        live.sync();
        GLAY_Change ch{parent, GLAY_CHANGE_CHILDREN};
        ASSERT_EQ(glay_context_changed(inc.c, &ch, 1, nullptr), GLAY_OK);
      }
      // A refusal (text in a vertical writing mode, an inline box in another writing mode) must be the same one. A
      // refusal is GLAY_ERR_UNSUPPORTED and nothing else: any other failure of either layout (an internal error above
      // all, which is a defect, never a refusal) fails the gate, even when both layouts fail alike.
      GLAY_Result rg, rw;
      std::string fg, fw, mg, mw;
      uint64_t hits_before = glay_context_stats(inc.c).cache_hits;
      auto got = try_layout(inc, env, &rg, &fg, &mg);
      if (br_step) {
        br_laid += rg == GLAY_OK;
      } else {
        plain++;
        plain_hits += glay_context_stats(inc.c).cache_hits - hits_before;
      }
      Context scratch(live, true, mode);
      auto want = try_layout(scratch, env, &rw, &fw, &mw);
      ASSERT_TRUE(rg == GLAY_OK || rg == GLAY_ERR_UNSUPPORTED)
          << "sequence " << seq << " step " << step << ": the incremental layout failed (" << rg << "): " << mg << " ["
          << fg << "]";
      ASSERT_TRUE(rw == GLAY_OK || rw == GLAY_ERR_UNSUPPORTED)
          << "sequence " << seq << " step " << step << ": the layout from scratch failed (" << rw << "): " << mw << " ["
          << fw << "]";
      ASSERT_EQ(rg, rw) << "sequence " << seq << " step " << step << ": " << fg << " / " << fw;
      ASSERT_EQ(fg, fw) << "sequence " << seq << " step " << step;
      refused += rg != GLAY_OK;
      if (rg != GLAY_OK) {
        why[fg]++;
      }
      ASSERT_EQ(got.size(), want.size()) << "sequence " << seq << " step " << step;
      for (const auto & kv : want) {
        ASSERT_EQ(got.count(kv.first), 1u);
        ASSERT_EQ(got[kv.first], kv.second) << "sequence " << seq << " step " << step;
      }
      compared++;
    }
    hits += glay_context_stats(inc.c).cache_hits;
    measures += glay_context_stats(inc.c).measures;
    measure_hits += glay_context_stats(inc.c).measure_hits;
    // One segmenter a context, however many paragraphs and layouts held Thai.
    EXPECT_LE(glay_context_stats(inc.c).sa_dictionaries, 1u) << "sequence " << seq;
    segmenters += glay_context_stats(inc.c).sa_dictionaries;
  }
  EXPECT_EQ(compared, 720u);
  // The cache answered, so the comparison measured it. Fewer than one hit a layout: a restyle of a block container with
  // inline content, and every text edit, generate the boxes again (design.md §12), and a refused layout asks nothing.
  // So does a br made or taken away, a change of an inline formatting context's children: the floor is over the
  // layouts after the other edits.
  EXPECT_GE(plain_hits * 2, plain);
  EXPECT_LT(refused * 4, compared); // most layouts are laid out, so the comparison measured boxes
  // Measures were asked for, and some answered from the cache, so the comparison measured the measure cache too.
  EXPECT_GT(measures, 0u);
  EXPECT_GT(measure_hits, 0u);
  EXPECT_GE(run_ins, 10u);
  EXPECT_GE(segmenters, 5u); // Thai text was laid out in enough of the sequences (8 with this seed)
  EXPECT_GE(br_inserts, 50u);
  EXPECT_GE(br_removes, 20u);
  EXPECT_GE(br_laid * 2, br_inserts + br_removes); // most of them laid out, not refused
  std::printf("incremental: %zu layouts compared with scratch, %zu answered in part from the cache, %zu refused alike;"
              " %zu measures, %zu answered from the cache; %zu run-ins inserted; %zu contexts segmented Thai;"
              " %zu brs inserted and %zu removed, %zu of those layouts laid out\n",
      compared, hits, refused, measures, measure_hits, run_ins, segmenters, br_inserts, br_removes, br_laid);
  for (const auto & kv : why) {
    std::printf("  refused %zu times: %s\n", kv.second, kv.first.c_str());
  }

  // The control: a change made and not reported.
  Page live(body_text, sheet);
  Context inc(live);
  layout(inc, viewport());
  ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#e3"), nullptr, nullptr, "class", "h1", 2), GMARK_TREE_OK);
  live.sync();
  auto got = layout(inc, viewport());
  Context scratch(live);
  auto want = layout(scratch, viewport());
  EXPECT_FALSE(got[live.el("#e3")] == want[live.el("#e3")]);

  // And for a measure: a change inside a box sized by its content, not reported, leaves the box its old width.
  Page mlive(body_text, sheet + " #e2{width:min-content}");
  Context minc(mlive);
  layout(minc, viewport());
  ASSERT_EQ(gmark_tree_element_set_attribute(mlive.el("#e3"), nullptr, nullptr, "class", "w1", 2), GMARK_TREE_OK);
  mlive.sync();
  auto mgot = layout(minc, viewport());
  Context mscratch(mlive);
  auto mwant = layout(mscratch, viewport());
  EXPECT_EQ(mwant[mlive.el("#e2")].w, px(300));
  EXPECT_FALSE(mgot[mlive.el("#e2")] == mwant[mlive.el("#e2")]);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
