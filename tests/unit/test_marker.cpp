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

// List markers and run-in boxes (design.md §12): the ::marker inside and outside (CSS Lists 3, 3.5), a list item
// ::before's ::before::marker, marker-side, inline list items, `display: run-in` (CSS Display 3, 5), and the
// generated-content values still refused. Text is Ahem (ascent 0.8em, descent 0.2em, every glyph a 1em square), so
// each length is worked by hand. The pages register the CSS modules' UA sheet, whose ::marker rule is `white-space:
// pre` among others, as the corpus driver does; a marker's width is then its whole string, "1. " three glyphs.
//
// No pinned browser lays out run-in, so its cases are here only, worked from the spec's text (design.md §11).

#include "test_helpers.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using Key = std::pair<const void *, int>; // a node and a pseudo-element

struct Laid {
  std::map<Key, std::vector<Rect>> rects;
  std::map<Key, std::string> text;
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), text(std::move(o.text)), result(o.result) {
    o.result = nullptr;
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  Rect at(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    auto it = rects.find(Key(n, pseudo));
    if (it == rects.end() || it->second.empty()) {
      return Rect{0, 0, 0, 0};
    }
    // In 64 bits: a saturated box sits at the largest length, and its end is past what an int32_t holds.
    int64_t x0 = INT64_MAX, y0 = INT64_MAX, x1 = INT64_MIN, y1 = INT64_MIN;
    for (const Rect & r : it->second) {
      x0 = std::min<int64_t>(x0, r.x);
      y0 = std::min<int64_t>(y0, r.y);
      x1 = std::max<int64_t>(x1, (int64_t)r.x + r.w);
      y1 = std::max<int64_t>(y1, (int64_t)r.y + r.h);
    }
    return Rect{(int32_t)x0, (int32_t)y0, (int32_t)std::min<int64_t>(x1 - x0, INT32_MAX),
        (int32_t)std::min<int64_t>(y1 - y0, INT32_MAX)};
  }
  bool has(const void * n, int pseudo) const {
    return rects.count(Key(n, pseudo)) != 0;
  }
};

void collect(const GLAY_Fragment * f, int32_t ox, int32_t oy, Laid & out) {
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
    if (b && glay_box_node(b)) {
      Key key(glay_box_node(b), glay_box_pseudo(b));
      out.rects[key].push_back(r);
      size_t n = 0;
      const char * t = glay_box_text(b, &n);
      if (t) {
        out.text[key] = std::string(t, n);
      }
    }
    collect(k, r.x, r.y, out);
  }
}

void lay(Laid & out, Context & cx, const GLAY_Environment & env = viewport()) {
  GLAY_Error e{};
  GLAY_Result r = glay_context_layout(cx.c, &env, &out.result, &e);
  ASSERT_EQ(r, GLAY_OK) << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
  if (r == GLAY_OK) {
    collect(glay_layout_result_fragment(out.result), 0, 0, out);
  }
}

const char * const kAhem = "body{font:20px/1 Ahem}ol,ul{margin:0}";

std::string sheet(const std::string & more) {
  return std::string(kAhem) + more;
}

// A page with the CSS modules' sheet.
struct MPage : Page {
  explicit MPage(const std::string & body, const std::string & more = "") : Page(body, sheet(more), false, true) {}
};

// ---- outside markers ----

// Both pinned browsers: the marker box's inline-end edge is on the principal box's border-box start, its baseline on
// the first line's; "1. " is 60px wide, so it runs from 40 to 100 (marker-decimal-outside).
TEST(Marker, OutsideBesideTheBorderBoxOnTheFirstBaseline) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span><li id=b><span id=t>XX</span></ol>", "ol{padding-left:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 0, 60, 20));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER), R(40, 20, 60, 20));
  EXPECT_EQ(l.text[Key(p.el("#a"), GLAY_PSEUDO_MARKER)], "1. ");
  EXPECT_EQ(l.text[Key(p.el("#b"), GLAY_PSEUDO_MARKER)], "2. ");
  EXPECT_EQ(l.at(p.el("#s")), R(100, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")), R(100, 0, 1180, 20));
}

// The marker's own line box joins the list item's first line (the ruled marker-tall case: Firefox's 40, against
// Chromium's 36): a 40px marker's line is 32 above the baseline and 8 below, the text's 16 and 4.
TEST(Marker, OutsideTallMarkerGrowsTheFirstLine) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>", "ol{padding-left:200px} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(200, 0, 1080, 40));
  EXPECT_EQ(l.at(p.el("#s")), R(200, 16, 40, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(80, 0, 120, 40));
}

// On central baselines (CSS Inline 3, 4.1) the marker is aligned by its central baseline on the first line's: a 40px
// Ahem marker's (no BASE table) is 12px above its alphabetic one, halfway through its 40px content area, so it reaches
// 20px each way; the text's 10px each way. The line is 40px, its central baseline 20px down, the text 10px down.
TEST(Marker, OutsideOnTheFirstLinesDominantBaseline) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>",
      "ol{padding-left:200px} li{dominant-baseline:central} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#s")), R(200, 10, 40, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(80, 0, 120, 40));
  EXPECT_TRUE(cx.refused.features.empty());
}

// Its line height is its own: 60px of line height on a 20px marker puts 20 of half-leading on each side, so the line is
// 60 and the baseline 36 down (marker-line-height, ruled: Chromium takes only the part above the baseline, 40).
TEST(Marker, OutsideMarkerLineHeightIsItsOwn) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>", "ol{padding-left:100px} li::marker{line-height:60px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
  EXPECT_EQ(l.at(p.el("#s")).y, px(20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 0, 60, 60));
}

// A line height below the content area: the li's 10px line height, inherited by a 40px marker, gives it a line box 17
// above the baseline and -7 below (a negative descent). Both browsers: 26 high, the text 1 down (marker-small-line-height).
TEST(Marker, OutsideMarkerNegativeDescent) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span> <span id=t>XX</span></ol>",
      "ol{padding-left:100px} li{line-height:10px;width:40px} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(26));
  EXPECT_EQ(l.at(p.el("#s")).y, px(1));
  EXPECT_EQ(l.at(p.el("#t")).y, px(11));
}

// A list item with nothing in it but its marker: the marker makes a line box (marker-empty-item).
TEST(Marker, OutsideEmptyItemMakesALine) {
  MPage p("<ol id=o><li id=a></li><li id=b> </li><li id=c><span id=t>XX</span></ol>", "ol{padding-left:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(100, 0, 1180, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(100, 20, 1180, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(100, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 0, 60, 20));
}

// A first line inside a block child is the child's: the marker is aligned with it and does not join it (Firefox; the
// ruled marker-block-child-tall), and an empty block before it has no line (marker-block-child).
TEST(Marker, OutsideAlignedWithADescendantsFirstLine) {
  MPage p("<ol id=o><li id=a><div id=e style='height:10px'></div><div id=d><span id=s>XX</span></div></ol>",
      "ol{padding-left:100px} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(100, 0, 1180, 30));
  EXPECT_EQ(l.at(p.el("#s")), R(100, 10, 40, 20));
  // The baseline is at 26: the marker's 32 above it.
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(-20, -6, 120, 40));
}

// Inline content before a block child is in an anonymous block box, which is the list item's own first line: the marker
// joins it (Firefox's 60; Chromium 56).
TEST(Marker, OutsideJoinsAnAnonymousFirstLine) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span><div id=d>YY</div></ol>", "ol{padding-left:100px} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(60));
  EXPECT_EQ(l.at(p.el("#s")).y, px(16));
  EXPECT_EQ(l.at(p.el("#d")).y, px(40));
}

// No line box anywhere: the marker is at the top of the content box, and the list item keeps its height.
TEST(Marker, OutsideNoLineAtAll) {
  MPage p("<ol id=o><li id=a style='padding-top:7px'><div id=e style='height:10px'></div></ol>", "ol{padding-left:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(17));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 7, 60, 20));
}

// The principal box's border edge, past its margin, border and padding: 111 - 120 (marker-edges).
TEST(Marker, OutsideAgainstTheBorderEdge) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>",
      "ol{padding-left:100px} li::marker{font-size:40px} li{border-left:7px solid;padding-left:5px;margin-left:11px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(-9, 0, 120, 40));
  EXPECT_EQ(l.at(p.el("#s")), R(123, 16, 40, 20));
}

// Right to left: the inline-start side is the right, so the marker is past the right border edge.
TEST(Marker, OutsideRightToLeft) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>", "ol{padding-right:100px;direction:rtl}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1180, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(1180, 0, 60, 20));
}

// marker-side: match-parent puts a right-to-left item's marker on its list's side, the left.
TEST(Marker, MarkerSideMatchParent) {
  MPage p("<ol id=o><li id=a dir=rtl><span id=s>XX</span><li id=b dir=rtl><span id=t>XX</span></ol>",
      "ol{padding-left:100px} #b{marker-side:match-parent}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER).x, px(1280));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER).x, px(40));
}

// Nested lists: each marker beside its own item (marker-nested).
TEST(Marker, Nested) {
  MPage p("<ol id=o><li id=a><ol id=q><li id=b><span id=s>XX</span></ol></ol>", "ol{padding-left:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 0, 60, 20));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER), R(140, 0, 60, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(200, 0, 40, 20));
}

// A marker string, and a ::marker content string.
TEST(Marker, StringsAndContent) {
  MPage p("<ul id=o><li id=a><span id=s>XX</span><li id=b><span id=t>XX</span></ul>",
      "ul{padding-left:100px;list-style-type:'-- '} #b::marker{content:'QQQQ'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(40, 0, 60, 20));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER), R(20, 20, 80, 20));
}

// ---- inside markers ----

// An inline box at the start of the list item's content; its white space is the UA sheet's `pre`, so the list item's
// must be too, layout-inline taking one white space for a paragraph (marker-inside).
TEST(Marker, InsideIsTheFirstInlineBox) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span><li id=b> <span id=t>XX</span><li id=c></li></ol>",
      "ol{padding-left:100px;list-style-position:inside} li{white-space:pre}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(160, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(180, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#c")), R(100, 40, 1180, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(100, 0, 60, 20));
}

TEST(Marker, InsideTallMarker) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>",
      "ol{padding-left:100px;list-style-position:inside} li{white-space:pre} li::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#s")), R(220, 16, 40, 20));
}

// Before a block child it is inline content of its own anonymous block box: a line of its own (marker-inside-block-child).
TEST(Marker, InsideBeforeABlockChild) {
  MPage p("<ol id=o><li id=a><div id=d>XX</div></ol>", "ol{padding-left:100px;list-style-position:inside} li{white-space:pre}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#d")).y, px(20));
}

// The marker keeps its own `pre` (the CSS Lists 3 UA sheet's) under a list item whose white space collapses: its
// trailing space is preserved and takes room before the content (CSS Text 3, 4.1.1: each box's white space is its own).
TEST(Marker, InsideWhiteSpaceIsItsOwn) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span></ol>", "ol{list-style-position:inside}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#s")).x, l.at(p.el("#a")).x + px(60));
}

// CSS Inline 3 makes initial-letter apply to "inside ::marker boxes", and to no other marker: an inside marker first in
// its list item is an initial letter as a ::first-letter is, its whole string (its UA `pre` keeps the trailing space:
// "1. " is three glyphs) at the letter's size, 45px for two 20px lines of Ahem (cap height 0.8em from the first
// line's cap height to the second's baseline: 0.8s = 20 + 16), and the first two lines beside its 135px. A string
// marker likewise. markup leaves the property out of an outside marker's style, which is then an ordinary one. Both
// pinned browsers ignore initial-letter on ::marker (initial-letter-marker-inside).
TEST(Marker, InsideMarkerIsAnInitialLetter) {
  MPage p("<ol id=o><li id=a><span id=s>XX</span> XX XX XX XX XX XX <span id=t>XX</span></li></ol>"
          "<ol id=o2><li id=b><span id=u>XX</span> XX</li></ol>"
          "<ul id=w><li id=c><span id=v>XX</span> XX</li></ul>",
      "ol,ul{padding:0;width:200px} li{list-style-position:inside} li::marker{initial-letter:2}"
      " #o2{padding-left:100px} #o2 li{list-style-position:outside} #w li::marker{content:'Z'}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(0, 0, 135, 45));
  EXPECT_EQ(l.at(p.el("#s")), R(135, 0, 40, 20));
  // Lines three on are not beside the letter.
  EXPECT_EQ(l.at(p.el("#t")), R(60, 80, 40, 20));
  EXPECT_EQ(l.at(p.el("#a")).h, px(100));
  // Outside: an ordinary 20px marker beside the item, the item's lines its own.
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_MARKER), R(40, 100, 60, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(100, 100, 40, 20));
  EXPECT_EQ(l.at(p.el("#c"), GLAY_PSEUDO_MARKER), R(0, 120, 45, 45));
  EXPECT_EQ(l.at(p.el("#v")), R(45, 120, 40, 20));
  EXPECT_EQ(l.at(p.el("#c")).h, px(20)); // its line: the letter goes on beside what is after the item
}

// An inline list item's marker is inside whatever list-style-position says (CSS Lists 3, 3.5).
TEST(Marker, InlineListItem) {
  MPage p("<div id=d><span id=a style='display:inline list-item;white-space:pre'>XX</span></div>",
      "div{white-space:pre} #a::marker{content:'M'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 60, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(0, 0, 20, 20));
}

// An atomic inline list item (`inline flow-root list-item`) is a block container: its marker is outside it.
TEST(Marker, AtomicListItem) {
  MPage p("<div id=d style='padding-left:100px'><span id=a style='display:inline flow-root list-item'>XX</span></div>",
      "#a::marker{content:'M'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")), R(100, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER), R(80, 0, 20, 20));
}

// ---- list item ::before and ::after ----

// markup's style cache answers the chain `::before::marker` (and `::after::marker`), inheriting from the ::before's
// style: the markers below are styled by markup itself, as an element list item's are.

// `display: list-item` on ::after: its ::after::marker, outside it (marker-pseudo-list-item).
TEST(Marker, AfterListItem) {
  MPage p("<div id=a><span id=s>XX</span></div><div id=z>X</div>",
      "div{padding-left:100px} #a::after{display:list-item;content:'BB';list-style-type:'Q'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(40));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_AFTER), R(100, 20, 1180, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_AFTER_MARKER), R(80, 20, 20, 20));
  EXPECT_EQ(l.text[Key(p.el("#a"), GLAY_PSEUDO_AFTER_MARKER)], "Q");
}

// A list item ::before increments list-item (CSS Lists 3, 4.5): its marker counts with the element list items.
TEST(Marker, BeforeListItemCounts) {
  MPage p("<ol id=o><li id=a>XX</li><li id=b>XX</li></ol>",
      "ol{padding-left:100px} #b::before{display:list-item;content:'BB'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.text[Key(p.el("#a"), GLAY_PSEUDO_MARKER)], "1. ");
  EXPECT_EQ(l.text[Key(p.el("#b"), GLAY_PSEUDO_MARKER)], "2. ");
  EXPECT_EQ(l.text[Key(p.el("#b"), GLAY_PSEUDO_BEFORE_MARKER)], "3. ");
}

// A rule for `::before::marker` styles the nested marker, as `li::marker` styles an element's: its 40px line joins the
// ::before's first line (OutsideTallMarkerGrowsTheFirstLine), and the rule does not reach #a's own ::before text.
TEST(Marker, BeforeMarkerTakesItsOwnRule) {
  MPage p("<div id=a></div>",
      "div{padding-left:200px} #a::before{display:list-item;content:'BB';list-style-type:'Q'} #a::before::marker{font-size:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE), R(200, 0, 1080, 40));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE_MARKER), R(160, 0, 40, 40));
}

// An empty list item ::before still has its marker's line.
TEST(Marker, EmptyBeforeListItem) {
  MPage p("<div id=a></div>", "div{padding-left:100px} #a::before{display:list-item;content:'';list-style-type:'Q'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#a")).h, px(20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE_MARKER), R(80, 0, 20, 20));
}

// A list item ::before, or a details' slot that is a list item, has a marker, so a styled tree that gives it no style is
// wrong about its own pseudo-elements, as one that gives an element none is: the layout fails rather than lay the list
// item out without its marker.
const GLAY_StyledTree * g_inner = nullptr;

GLAY_Result no_nested_marker(void * user, GLAY_Node element, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out,
    uint64_t * version, GLAY_Error * error) {
  if (pseudo == GLAY_PSEUDO_BEFORE_MARKER || pseudo == GLAY_PSEUDO_AFTER_MARKER || pseudo == GLAY_PSEUDO_DETAILS_CONTENT_MARKER) {
    *out = nullptr;
    *version = 0;
    return GLAY_OK;
  }
  return g_inner->style(user, element, pseudo, out, version, error);
}

TEST(Marker, ATreeWithoutTheNestedMarkersStyleFails) {
  struct Case {
    const char * html;
    const char * sheet;
  } cases[] = {
      {"<div id=a>XX</div>", "#a::before{display:list-item;content:'B'}"},
      {"<details open id=a>XX</details>", "#a::details-content{display:list-item}"},
  };
  for (const Case & c : cases) {
    MPage p(c.html, c.sheet);
    g_inner = glay_markup_tree_interface(p.adapter);
    GLAY_StyledTree wrapped = *g_inner;
    wrapped.style = &no_nested_marker;
    p.tree = &wrapped;
    Context cx(p, false);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Environment env = viewport();
    EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_ERR_INVALID) << c.html;
    EXPECT_STREQ(e.field, "style") << c.html;
    EXPECT_TRUE(cx.refused.features.empty()) << c.html;
  }
}

// ---- values still refused ----

TEST(Marker, Refusals) {
  struct Case {
    const char * sheet;
    const char * feature;
  } cases[] = {
      {"#a{display:list-item;list-style-type:symbols(cyclic url(x.png))}",
          "generated content: a counter style with an image symbol, with no image callback in the styled tree (-)"},
      {"#a{display:list-item;list-style-image:url(x.png)}", "list-style-image: an image, with no image callback in the styled tree (-)"},
  };
  for (const Case & k : cases) {
    MPage p("<div id=a>XX</div><div>YY</div>", k.sheet);
    Context cx(p, false);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Environment env = viewport();
    (void)glay_context_layout(cx.c, &env, &res, &e);
    glay_layout_result_unref(res);
    EXPECT_NE(std::find(cx.refused.features.begin(), cx.refused.features.end(), std::string(k.feature)),
        cx.refused.features.end())
        << k.sheet;
  }
}

// ---- counter styles (CSS Counter Styles 3), from markup ----

std::string MT(const Laid & l, const void * n, int pseudo = GLAY_PSEUDO_MARKER) {
  auto it = l.text.find(Key(n, pseudo));
  return it == l.text.end() ? std::string("<none>") : it->second;
}

// The predefined styles, each value past its range in the fallback, decimal (counter-lower-roman, counter-upper-alpha).
TEST(CounterStyle, PredefinedStylesAndTheirRanges) {
  MPage p("<ol style='list-style-type:upper-roman'><li id=a><li id=b value=3999><li id=c></ol>"
          "<ol style='list-style-type:lower-alpha'><li id=d value=27><li id=e value=0></ol>"
          "<ol style='list-style-type:lower-roman' start=-3><li id=f></ol>");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(MT(l, p.el("#a")), "I. ");
  EXPECT_EQ(MT(l, p.el("#b")), "MMMCMXCIX. ");
  EXPECT_EQ(MT(l, p.el("#c")), "4000. ");
  EXPECT_EQ(MT(l, p.el("#d")), "aa. ");
  EXPECT_EQ(MT(l, p.el("#e")), "0. ");
  EXPECT_EQ(MT(l, p.el("#f")), "-3. ");
}

// A marker is the style's prefix, the representation and its suffix, in that order; a negative value takes the
// negative sign inside them ("generate a counter representation"). counter() takes neither prefix nor suffix.
TEST(CounterStyle, PrefixSuffixAndNegativeSign) {
  MPage p("<ol class=b><li id=a value=2><li id=b value=-2></ol><div id=c></div><div id=d></div>",
      "@counter-style bin{system:numeric;symbols:'0' '1';prefix:'<';suffix:'>';negative:'(' ')'}"
      " .b{list-style-type:bin} #c{counter-reset:k -5} #c::before{content:counter(k, bin)} #d{counter-reset:k -5}"
      " #d::before{content:counter(k)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(MT(l, p.el("#a")), "<10>");
  EXPECT_EQ(MT(l, p.el("#b")), "<(10)>");
  EXPECT_EQ(MT(l, p.el("#c"), GLAY_PSEUDO_BEFORE), "(101)");
  EXPECT_EQ(MT(l, p.el("#d"), GLAY_PSEUDO_BEFORE), "-5");
}

// An additive representation of more code points than the limit (markup's default, 150) is the fallback style's
// (counter-length-limit); the prefix and suffix stay the style's own.
TEST(CounterStyle, PastTheLengthLimitTheFallback) {
  MPage p("<ol class=t><li id=a value=150><li id=b></ol>",
      "@counter-style tally{system:additive;additive-symbols:1 X;suffix:'|'} .t{list-style-type:tally}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(MT(l, p.el("#a")), std::string(150, 'X') + "|");
  EXPECT_EQ(MT(l, p.el("#b")), "151|");
}

// counters() joins every counter of the name in scope, outermost first, with its separator, each in the style
// (counter-counters-nested).
TEST(CounterStyle, CountersJoinsEachValueInTheStyle) {
  MPage p("<div class=r><div class=i></div><div class=i><div class=r><div class=i></div><div class=i></div>"
          "<div class=i id=x></div></div></div></div>",
      ".r{counter-reset:c} .i{counter-increment:c} #x::before{content:counters(c, '//', upper-roman)}"
      " #x::after{content:counters(c, '')}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(MT(l, p.el("#x"), GLAY_PSEUDO_BEFORE), "II//III");
  EXPECT_EQ(MT(l, p.el("#x"), GLAY_PSEUDO_AFTER), "23");
}

// symbols() is an anonymous style (prefix none, suffix a space), a list-style-type string is the string itself, and a
// <symbolic-glyph> in content is the predefined style's symbol alone.
TEST(CounterStyle, SymbolsStringsAndGlyphs) {
  MPage p("<ol class=s><li id=a><li id=b><li id=c></ol><ol class=q><li id=d></ol><div id=e></div>",
      ".s{list-style-type:symbols(cyclic '*' '+')} .q{list-style-type:'1. '} #e::before{content:disc '|' square}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(MT(l, p.el("#a")), "* ");
  EXPECT_EQ(MT(l, p.el("#b")), "+ ");
  EXPECT_EQ(MT(l, p.el("#c")), "* ");
  EXPECT_EQ(MT(l, p.el("#d")), "1. ");
  EXPECT_EQ(MT(l, p.el("#e"), GLAY_PSEUDO_BEFORE), "•|▪");
}

// A style that can put an image in the text is refused by name for the caller (`-`) where the styled tree has no image
// callback to measure it: an image among its symbols, in its prefix, or on its fallback chain. The box stays, without the refused item's text.
TEST(CounterStyle, AnImageSymbolIsRefusedByName) {
  const char * rules = "@counter-style img{system:cyclic;symbols:url(a.png)}"
                       " @counter-style pre{system:cyclic;symbols:A;prefix:url(a.png)}"
                       " @counter-style fb{system:fixed;symbols:A;fallback:img}";
  struct Case {
    const char * sheet;
    int pseudo;
    const char * text;
  } cases[] = {
      {"#a{display:list-item;list-style-type:img}", GLAY_PSEUDO_MARKER, ""},
      {"#a{display:list-item;list-style-type:pre}", GLAY_PSEUDO_MARKER, ""},
      {"#a{display:list-item;list-style-type:fb}", GLAY_PSEUDO_MARKER, ""},
      {"#a::before{content:'[' counter(c, img) ']'}", GLAY_PSEUDO_BEFORE, "[]"},
      {"#a::before{content:'[' counters(c, '.', fb) ']'}", GLAY_PSEUDO_BEFORE, "[]"},
  };
  for (const Case & k : cases) {
    MPage p("<div id=a>XX</div>", std::string(rules) + " " + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    ASSERT_EQ(cx.refused.features.size(), 1u) << k.sheet;
    EXPECT_EQ(cx.refused.features[0], "generated content: a counter style with an image symbol, with no image callback in the styled tree (-)") << k.sheet;
    EXPECT_EQ(MT(l, p.el("#a"), k.pseudo), k.text) << k.sheet;
  }
  // The same fixed style without the image fallback, in range and out of it: no refusal.
  MPage p("<ol class=f><li id=a><li id=b></ol>", "@counter-style fx{system:fixed;symbols:A} .f{list-style-type:fx}");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(MT(l, p.el("#a")), "A. ");
  EXPECT_EQ(MT(l, p.el("#b")), "2. ");
}

// A styled tree that stands in for the adapter's: its counter_style answers the name `x` with the style named in
// g_name and the version g_version, or is absent.
const GLAY_StyledTree * g_cs_inner = nullptr;
const char * g_name = "upper-roman";
uint64_t g_version = 1;

GLAY_Result stand_counter_style(void * user, const char * name, size_t length, uint32_t context,
    const GMARK_CSS_Counter_Style ** out, uint64_t * version, GLAY_Error * error) {
  if (length == 1 && name[0] == 'x') {
    name = g_name;
    length = std::strlen(g_name);
  }
  GLAY_Result r = g_cs_inner->counter_style(user, name, length, context, out, version, error);
  *version = g_version;
  return r;
}

struct CSPage : MPage {
  GLAY_StyledTree wrapped{};
  CSPage(const std::string & body, const std::string & more, bool with_callback) : MPage(body, more) {
    g_cs_inner = glay_markup_tree_interface(adapter);
    wrapped = *g_cs_inner;
    wrapped.counter_style = with_callback ? &stand_counter_style : nullptr;
    tree = &wrapped;
  }
};

// Without the optional counter_style a page in decimal is laid out, and one naming another style fails.
TEST(CounterStyle, WithoutTheCallbackOnlyDecimal) {
  {
    CSPage p("<ol><li id=a></ol><div id=b></div>", "#b{counter-reset:c 4} #b::before{content:counter(c, decimal)}", false);
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(MT(l, p.el("#a")), "1. ");
    EXPECT_EQ(MT(l, p.el("#b"), GLAY_PSEUDO_BEFORE), "4");
  }
  CSPage p("<ol style='list-style-type:upper-roman'><li id=a></ol>", "", false);
  Context cx(p);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport();
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "counter_style");
  glay_layout_result_unref(res);
}

// The counter styles are an input of the layout: a new version rebuilds the boxes with no change reported, and the
// same version reuses them.
TEST(CounterStyle, ANewVersionRebuilds) {
  g_name = "upper-roman";
  g_version = 1;
  CSPage p("<ol style='list-style-type:x'><li id=a><li id=b></ol>", "", true);
  Context cx(p);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(MT(l, p.el("#b")), "II. ");
  }
  g_name = "lower-alpha";
  {
    Laid l; // the version has not moved: the boxes, and their text, are kept
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(MT(l, p.el("#b")), "II. ");
  }
  g_version = 2;
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(MT(l, p.el("#b")), "b. ");
  }
  g_name = "upper-roman";
  g_version = 1;
}

// font-variant-numeric is read (the UA sheet's tabular-nums on every marker): no refusal.
TEST(Marker, FontVariantNumericTaken) {
  MPage p("<div id=a style='font-variant-numeric:oldstyle-nums tabular-nums diagonal-fractions ordinal slashed-zero'>12</div>");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#a")).h, px(20));
}

// ---- run-in (CSS Display 3, 5) ----

// A run-in sequence followed by a block box goes into that box's first inline formatting context, before its content.
TEST(RunIn, JoinsTheFollowingBlock) {
  MPage p("<span id=r style='display:run-in'>AB</span> <div id=b><span id=s>CD</span></div>");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 20));
}

// Several run-ins with the white space between them are one sequence, the white space moving with them; white space at
// the block's start now follows them, so it is kept.
TEST(RunIn, ASequence) {
  MPage p("<span id=r style='display:run-in'>AB</span> <span id=q style='display:run-in'>C</span><div id=b> <span id=s>D</span></div>");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#q")), R(60, 0, 20, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(100, 0, 20, 20));
}

// A run-in ::before goes into the element's first block child, the block box after it: on that box's first line before
// its text. With no block child it is an inline box, as in an inline element.
TEST(RunIn, ABefore) {
  MPage p("<div id=a> <p id=p style='margin:0'><span id=s>CD</span></p></div><div id=b><span id=t>CD</span></div>"
          "<span id=c><span id=u>CD</span></span>",
      "#a::before,#b::before,#c::before{display:run-in;content:'AB'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#p")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_BEFORE), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_BEFORE), R(0, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(40, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(40, 40, 40, 20));
}

// The block box's first inline formatting context is its first block child's when its content starts with one.
TEST(RunIn, IntoTheFirstLineOfADescendant) {
  MPage p("<span id=r style='display:run-in'>AB</span><div id=b><p id=q style='margin:0'><span id=s>CD</span></p></div>");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(40, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")).h, px(20));
}

// The box after a run-in that is its parent's last child is the parent's ::after, a sibling of its children's boxes: a
// block one that establishes no formatting context takes the sequence first, before its content (CSS Display 3, 5), so
// #a is one 20px line, not the run-in's line and the ::after's. White space after the run-in stays behind. A run-in
// ::before with no children goes the same way. A flow-root ::after does not take it: #d's run-in is inline, on a line of
// its own. A ::first-letter of the parent is the run-in's first letter, the first on that line: "A" at 40px; past an
// empty run-in it is the ::after's own "C". An inline or inline-block ::after is no block box: #g's and #h's run-ins are inline boxes beside them.
TEST(RunIn, IntoTheParentsBlockAfter) {
  MPage p("<div id=a><span id=r style='display:run-in'>AB</span></div><div id=b><span id=q style='display:run-in'>AB</span> </div>"
          "<div id=c></div><div id=d><span id=t style='display:run-in'>AB</span></div><div id=e><span id=u style='display:run-in'>AB</span></div>"
          "<div id=f><span id=v style='display:run-in'></span></div><div id=g><span id=w style='display:run-in'>AB</span></div>"
          "<div id=h><span id=x style='display:run-in'>AB</span></div>",
      "#a::after,#b::after,#c::after,#e::after,#f::after{display:block;content:'CD'} #d::after{display:flow-root;content:'CD'}"
      " #c::before{display:run-in;content:'AB'} #e::first-letter,#f::first-letter{font-size:40px} #g::after{content:'CD'} #h::after{display:inline-block;content:'CD'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#a")), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_AFTER), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 20));
  EXPECT_EQ(l.at(p.el("#q")), R(0, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#c")), R(0, 40, 1280, 20));
  EXPECT_EQ(l.at(p.el("#c"), GLAY_PSEUDO_BEFORE), R(0, 40, 40, 20));
  EXPECT_EQ(l.at(p.el("#d")), R(0, 60, 1280, 40));
  EXPECT_EQ(l.at(p.el("#t")), R(0, 60, 40, 20));
  EXPECT_EQ(l.at(p.el("#d"), GLAY_PSEUDO_AFTER), R(0, 80, 1280, 20));
  EXPECT_EQ(l.at(p.el("#e")).h, px(40));
  EXPECT_EQ(l.at(p.el("#u")).w, px(60));
  EXPECT_EQ(l.at(p.el("#f")).h, px(40));
  EXPECT_EQ(l.at(p.el("#f"), GLAY_PSEUDO_AFTER).w, px(1280));
  EXPECT_EQ(l.at(p.el("#g")), R(0, 180, 1280, 20)); // an inline ::after takes no run-in: one line, AB then CD
  EXPECT_EQ(l.at(p.el("#w")), R(0, 180, 40, 20));
  EXPECT_EQ(l.at(p.el("#g"), GLAY_PSEUDO_AFTER), R(40, 180, 40, 20));
  EXPECT_EQ(l.at(p.el("#x")), R(0, 200, 40, 20)); // nor an inline-block one
  EXPECT_EQ(l.at(p.el("#h"), GLAY_PSEUDO_AFTER), R(40, 200, 40, 20));
}

// The sequence goes into the block box after it "preceding any other boxes generated by the contents of the block
// (including the box generated by the ::before pseudo-element, if any)", recursing: where that box's ::before is a block
// box, the run-in goes into it, on its first line before its "CD"; #b's own text is on the next line.
TEST(RunIn, IntoTheFollowingBlocksBlockBefore) {
  MPage p("<span id=r style='display:run-in'>AB</span><div id=b><span id=s>EF</span></div>",
      "#b::before{display:block;content:'CD'}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty());
  EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 40));
  EXPECT_EQ(l.at(p.el("#b"), GLAY_PSEUDO_BEFORE), R(0, 0, 1280, 20));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#s")), R(0, 20, 40, 20));
}

// Not followed by a block box that establishes no formatting context: an inline box like any other, in an anonymous
// block box with the inline content after it.
TEST(RunIn, OtherwiseInline) {
  {
    MPage p("<span id=r style='display:run-in'>AB</span><div id=b style='display:flow-root'>CD</div>");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 20));
  }
  {
    // `content-visibility: hidden` gives the block layout containment, so it establishes an independent formatting
    // context (CSS Containment 2, 3.2) and the run-in stays out of it, where its skipped contents would hide it.
    MPage p("<span id=r style='display:run-in'>AB</span><div id=b style='content-visibility:hidden'>CD</div>");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty());
    EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 0));
  }
  {
    MPage p("<span id=r style='display:run-in'>AB</span>CD<div id=b>EF</div>");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 20));
  }
  {
    MPage p("<span><span id=r style='display:run-in'>AB</span></span><div id=b>EF</div>");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 20, 1280, 20));
  }
}

// `run-in flex` and `run-in grid`: the outer display is run-in, so the container goes into the block after it as an atomic
// inline, and its children are items, flex ones side by side and grid ones in their columns.
TEST(RunIn, AFlexOrGridContainer) {
  const char * displays[] = {"run-in flex", "run-in grid;grid-template-columns:30px 50px"};
  for (int i = 0; i < 2; i++) {
    std::string body = std::string("<span id=r style='display:") + displays[i] +
                       "'><i id=j>A</i><i id=k>B</i></span><div id=b><span id=s>C</span></div>";
    MPage p(body.c_str());
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#r")), R(0, 0, i ? 80 : 40, 20));
    EXPECT_EQ(l.at(p.el("#j")), R(0, 0, i ? 30 : 20, 20));
    EXPECT_EQ(l.at(p.el("#k")), R(i ? 30 : 20, 0, i ? 50 : 20, 20));
    EXPECT_EQ(l.at(p.el("#s")), R(i ? 80 : 40, 0, 20, 20));
    EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 20));
  }
  // With no block after it, it is an atomic inline where it is.
  MPage p("<span id=q>C</span><span id=r style='display:run-in flex'><i id=j>A</i></span>");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#r")), R(20, 0, 20, 20));
}

// A run-in inlinifies its contents (CSS Display 3, 5), and an inline box inlinified inlinifies its own in-flow children in
// turn (2.7), as markup computes: a block inside it, directly, in an inline box or in a `display: contents` element, is an
// inline-block, and the run-in runs in. (Before markup computed it, such a run-in was refused: an inline box broken
// around the block, CSS 2 §9.2.1.1, cannot move into the block after it.) With no block after it, it is an inline box
// like any other.
TEST(RunIn, ItsContentIsInlinified) {
  const char * bodies[] = {
      "<span id=r style='display:run-in'>A<div id=k>B</div></span><div id=b>C</div>",
      "<span id=r style='display:run-in'>A<span><div id=k>B</div></span></span><div id=b>C</div>",
      "<span id=r style='display:run-in'>A<span style='display:contents'><div id=k>B</div></span></span><div id=b>C</div>",
  };
  for (const char * body : bodies) {
    MPage p(body);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_TRUE(cx.refused.features.empty()) << body << ": " << cx.refused.features[0];
    EXPECT_EQ(l.at(p.el("#k")), R(20, 0, 20, 20)) << body;
    EXPECT_EQ(l.at(p.el("#b")), R(0, 0, 1280, 20)) << body;
  }
  MPage p("<span id=r style='display:run-in'>A<div id=k>B</div></span>C");
  Context cx(p, false);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(cx.refused.features.empty()) << cx.refused.features[0];
  EXPECT_EQ(l.at(p.el("#k")), R(20, 0, 20, 20));
}

// A run-in that is a scroll container brings block boxes (its marker group) into the block it goes into, beside its
// inline-level box.
TEST(RunIn, AScrollContainerRunInWithAMarkerGroup) {
  MPage p("<button id=r>AB</button><div id=b>CD</div>",
      "button{appearance:none;font:inherit;padding:0;border:0}#r{display:run-in;overflow:auto;height:40px;scroll-marker-group:after}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_TRUE(l.has(p.el("#r"), GLAY_PSEUDO_NONE));
  EXPECT_TRUE(l.has(p.el("#b"), GLAY_PSEUDO_NONE));
}

// A restyle that makes or unmakes a run-in rebuilds: where it goes is a box generation decision.
TEST(RunIn, RestyleRebuilds) {
  MPage p("<span id=r>AB</span><div id=b>CD</div>");
  Context cx(p);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.el("#b")).y, px(20));
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#r"), nullptr, nullptr, "style", "display:run-in", 14), GMARK_TREE_OK);
  p.sync();
  GLAY_Change ch{p.el("#r"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#b")).y, px(0));
  EXPECT_EQ(l.at(p.el("#r")), R(0, 0, 40, 20));
}

// Floats before the item take room from its lines, and its marker moves by what they take of the content box; the
// item's own floats do not move it, nor one that ends above it (both pinned browsers; CSS 2, 12.5 leaves it undefined).
TEST(Marker, OutsideBesideTheFloatsBeforeItsItem) {
  auto marker = [](const std::string & body, const std::string & li, const std::string & ol = "") {
    MPage p("<div style='" + ol + "'>" + body + "</div>", "li{list-style:decimal;margin-inline-start:100px;" + li + "}b{float:left;width:150px;height:20px}b.r{float:right}b.i{width:40px}b.s{height:10px}");
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_TRUE(cx.refused.features.empty());
    return l.at(p.el("#a"), GLAY_PSEUDO_MARKER);
  };
  const std::string item = "<li id=a>XX</li>";
  EXPECT_EQ(marker(item, ""), R(40, 0, 60, 20));
  EXPECT_EQ(marker("<b></b>" + item, ""), R(90, 0, 60, 20)) << "50px of the content box are the float's";
  EXPECT_EQ(marker("<b></b>" + item, "padding-left:20px"), R(70, 0, 60, 20)) << "30px of it are";
  EXPECT_EQ(marker("<b></b>" + item, "padding-left:70px"), R(40, 0, 60, 20));
  EXPECT_EQ(marker("<b></b><li id=a><div>XX</div></li>", ""), R(90, 0, 60, 20)) << "the line of a child";
  EXPECT_EQ(marker("<li id=a><b></b>XX</li>", ""), R(40, 0, 60, 20)) << "its own float";
  EXPECT_EQ(marker("<b></b><li id=a><b class=i></b>XX</li>", ""), R(90, 0, 60, 20));
  EXPECT_EQ(marker("<b class=s></b><li id=a><div style='height:10px'></div>XX</li>", ""), R(40, 10, 60, 20)) << "ends above it";
  EXPECT_EQ(marker("<b class=s></b>" + item, ""), R(90, 0, 60, 20));
  EXPECT_EQ(marker("<b class=r></b>" + item, "", "direction:rtl"), R(1130, 0, 60, 20));
  EXPECT_EQ(marker("<b class=r></b>" + item, "direction:rtl;marker-side:match-parent"), R(-60, 0, 60, 20))
      << "the side of the item's end has no float";
  EXPECT_EQ(marker("<b></b>" + item, "direction:rtl;margin:0 0 0 100px;marker-side:match-parent"), R(90, 0, 60, 20));
}

// The marker is outside the line, so collapsible white space after it begins the line and goes (CSS Text 3, 4.1.1).
TEST(Marker, OutsideBeforeWhiteSpaceThatBeginsTheLine) {
  MPage p("<ol><li id=a><span id=s>XX</span><li id=b> <span id=t>XX</span><li id=c><span id=u> XX</span></ol>", "ol{padding-left:100px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#s")), R(100, 0, 40, 20));
  EXPECT_EQ(l.at(p.el("#t")), R(100, 20, 40, 20));
  EXPECT_EQ(l.at(p.el("#u")), R(100, 40, 40, 20));
}

// A symbol is no text whose letters are spaced, a number is; and the item's indent is not its marker's.
TEST(Marker, SpacingAndIndentOfTheItem) {
  auto marker = [](const std::string & li) {
    MPage p("<ol><li id=a>XX</ol>", "li{margin-left:200px;" + li + "}");
    Context cx(p);
    Laid l;
    lay(l, cx);
    EXPECT_TRUE(cx.refused.features.empty());
    return l.at(p.el("#a"), GLAY_PSEUDO_MARKER);
  };
  for (const char * type : {"disc", "square", "disclosure-open", "decimal"}) {
    const std::string li = std::string("list-style:") + type + ";";
    const Rect plain = marker(li);
    EXPECT_GT(plain.w, 0) << type;
    EXPECT_EQ(marker(li + "text-indent:30px"), plain) << type;
    EXPECT_EQ(marker(li + "text-indent:30px hanging each-line"), plain) << type;
    Rect spaced = plain;
    if (std::string(type) == "decimal") {
      spaced.x -= px(3 * 7 + 5);
      spaced.w += px(3 * 7 + 5);
    }
    EXPECT_EQ(marker(li + "letter-spacing:7px;word-spacing:5px"), spaced) << type;
  }
}

const GLAY_Fragment * marker_fragment(const GLAY_Fragment * f) {
  const GLAY_Box * b = glay_fragment_box(f);
  if (b && glay_box_pseudo(b) == GLAY_PSEUDO_MARKER) {
    return f;
  }
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    if (const GLAY_Fragment * found = marker_fragment(glay_fragment_child(f, i))) {
      return found;
    }
  }
  return nullptr;
}

// `text-align` does not apply to a ::marker, and what its list item has is not that of the marker's lines, in both pinned browsers: the
// lines are at the marker's own start (css/css-pseudo/marker-text-align-001).
TEST(Marker, TextAlignOfTheItem) {
  // Where the shorter line begins in a marker of the lines "X" and "XXX".
  auto first = [](const std::string & css) {
    MPage p("<ol><li id=a>XX</ol>", "li{margin:0 200px;list-style-type:'X\\a XXX';" + css);
    Context cx(p);
    Laid l;
    lay(l, cx);
    const GLAY_Fragment * m = l.result ? marker_fragment(glay_layout_result_fragment(l.result)) : nullptr;
    GLAY_TextRun run{};
    m = m && glay_fragment_child_count(m) ? glay_fragment_child(m, 0) : nullptr; // its first line
    if (!m || !glay_text_run(m, 0, &run) || run.run->glyph_count == 0) {
      ADD_FAILURE() << css;
      return -1.0;
    }
    EXPECT_EQ(l.at(p.el("#a"), GLAY_PSEUDO_MARKER).w, px(60)) << css;
    return run.run->glyphs[0].pen_x;
  };
  for (const char * align : {"start", "end", "right", "center", "justify", "center;text-align-last:right"}) {
    EXPECT_EQ(first(std::string("white-space:pre;text-align:") + align + "}"), 0.0) << align;
    EXPECT_EQ(first(std::string("white-space:pre;text-align:") + align + "}li::marker{direction:rtl}"), 40.0) << align;
  }
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
