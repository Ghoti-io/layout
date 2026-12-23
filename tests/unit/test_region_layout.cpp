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

// The layout of named flows in their region chains (CSS Regions 1, "Regions Visual Formatting Steps"; design.md section 21). No browser has them;
// every place here is worked out by hand from the text. A line is 20px high and a word 40px wide.

extern "C" { // the flow headers are only ever read as C elsewhere
#include "../../src/flow/gen_region.h"
}

#include "fragments.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace fragments;

namespace {

const std::string kBase = "body{margin:0;font:20px/20px Ahem;orphans:1;widows:1} .x{flow-into:x} .y{flow-into:y} .w{flow-into:w} .r{flow-from:x} .q{flow-from:y} .v{flow-from:w}";

struct Laid {
  GLAY_LayoutResult * r = nullptr;
  GLAY_Result result = GLAY_OK;
  std::string field;
  Laid(const Context & cx, const GLAY_Environment & env) {
    GLAY_Error e{};
    result = glay_context_layout(cx.c, &env, &r, &e);
    field = e.field ? e.field : e.message ? e.message : "";
  }
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_layout_result_unref(r);
  }
};

// The rectangles of `#id` on the page, `x,y wxh`, one for each fragment: horizontal text from the left.
std::string of(const Page & p, const GLAY_LayoutResult * r, const std::string & id) {
  struct At {
    const GLAY_Fragment * f;
    int32_t x, y;
  };
  std::string out;
  const void * node = p.el(("#" + id).c_str());
  std::vector<At> todo{{glay_layout_result_fragment(r), 0, 0}};
  while (!todo.empty()) {
    const At at = todo.back();
    todo.pop_back();
    const GLAY_Box * box = glay_fragment_box(at.f);
    if (box && node && glay_box_node(box) == node && glay_box_pseudo(box) == GLAY_PSEUDO_NONE) {
      const GLAY_LogicalSize s = glay_fragment_size(at.f);
      out += (out.empty() ? "" : " ") + px(at.x) + "," + px(at.y) + " " + px(glay_unit_to_raw(s.inline_size)) + "x" + px(glay_unit_to_raw(s.block_size));
    }
    for (size_t i = glay_fragment_child_count(at.f); i-- > 0;) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      todo.push_back({glay_fragment_child(at.f, i), at.x + glay_unit_to_raw(o.inline_offset), at.y + glay_unit_to_raw(o.block_offset)});
    }
  }
  return out;
}


// The rectangles of `ids`, each after its id and a colon.
std::string places(const std::string & body, const std::vector<std::string> & ids, const std::string & sheet = "") {
  const Page p(body, kBase + sheet);
  const RecycledContext cx(p, false);
  const Laid l(cx, viewport(800, 600));
  EXPECT_EQ(l.result, GLAY_OK) << l.field;
  std::string out;
  for (const std::string & id : ids) {
    out += (out.empty() ? "" : "; ") + id + ": " + (l.r ? of(p, l.r, id) : "");
  }
  for (const std::string & f : cx.refused.features) {
    out += " ! " + f;
  }
  return out;
}

std::string region(const std::string & id, const std::string & style, const std::string & name = "r") {
  return "<div id=" + id + " class=" + name + " style='" + style + "'></div>";
}

std::string words(int n) {
  std::string out;
  for (int i = 0; i < n; i++) {
    out += i ? " aa" : "aa";
  }
  return out;
}

const std::string kEight = "<div id=a class=x>" + words(8) + "</div>";

// An allocator that refuses the allocation numbered `fail_at`, and counts what is live.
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

struct Case {
  std::string body;
  std::vector<std::string> ids;
  std::string want;
};

void check(const std::vector<Case> & cases, const std::string & sheet = "") {
  for (const Case & c : cases) {
    EXPECT_EQ(places(c.body, c.ids, sheet), c.want) << c.body;
  }
}

} // namespace

// Two words to a line in the first, one in the second: each region has its own width, and the text goes on where it was.
TEST(RegionLayout, FixedHeightsAndWidthsThatDiffer) {
  check({
      {kEight + region("r", "width:100px;height:40px") + region("s", "width:40px;height:100px"), {"a", "r", "s"},
          "a: 0,0 100x40 0,40 40x80; r: 0,0 100x40; s: 0,40 40x100"},
      // The regions come first in the document, and one is narrower, then wider.
      {region("r", "width:40px;height:40px") + region("s", "width:180px;height:40px") + kEight, {"a"}, "a: 0,0 40x40 0,40 180x40"},
      // What is beside the room of whole lines is the box's: it goes to the end of its region.
      {kEight + region("r", "width:100px;height:50px") + region("s", "width:100px;height:100px"), {"a"}, "a: 0,0 100x50 0,50 100x40"},
  });
}

// "The min-content and max-content" widths of a region are those of the whole flow, whichever part of it the region has.
TEST(RegionLayout, WidthsThatTheFlowGives) {
  check({
      {"<div id=a class=x>aa aa aa</div>" + region("r", "width:min-content;height:20px") + region("s", "width:max-content"), {"a", "r", "s"},
          "a: 0,0 40x20 0,20 160x20; r: 0,0 40x20; s: 0,20 160x20"},
      {"<div class=x>aa aa aa</div><div id=b class=x>aaaa</div>" + region("r", "width:min-content;height:60px") + region("s", "width:fit-content"),
          {"b", "r", "s"}, "b: 0,60 160x20; r: 0,0 80x60; s: 0,60 160x20"},
  });
}

// A query container in regions of two widths has one answer, by its first fragment.
TEST(RegionLayout, AQueryContainer) {
  const std::string flow = "<div class=x><div id=k><div id=c></div><div id=e></div></div></div>",
                    sheet = "#k{container-type:inline-size} #c,#e{height:60px} @container (min-width:150px){#c{height:90px}}",
                    narrow = "width:100px;height:100px", wide = "width:200px;height:100px";
  EXPECT_EQ(places(flow + region("p", narrow) + region("q", wide), {"k", "c"}, sheet), "k: 0,0 100x100 0,100 200x20; c: 0,0 100x60");
  EXPECT_EQ(places(flow + region("p", wide) + region("q", narrow), {"k", "c"}, sheet), "k: 0,0 200x100 0,100 100x50; c: 0,0 200x90");
}

// "The region's height is automatic": as high as its part of the flow is, up to a forced break.
TEST(RegionLayout, AutomaticHeights) {
  const std::string two = "<div id=a class=x>" + words(2) + "</div><div id=b class=x style='break-before:region'>" + words(6) + "</div>";
  check({
      {kEight + region("r", "width:100px") + "<div id=z>.</div>", {"a", "r", "z"}, "a: 0,0 100x80; r: 0,0 100x80; z: 0,80 800x20"},
      {two + region("r", "width:100px") + region("s", "width:40px"), {"a", "b", "r", "s"},
          "a: 0,0 100x20; b: 0,20 40x120; r: 0,0 100x20; s: 0,20 40x120"},
      // The last one has the rest, and no break is forced there.
      {two + region("r", "width:100px"), {"a", "b", "r"}, "a: 0,0 100x20; b: 0,20 100x60; r: 0,0 100x80"},
      // Between two insets it is what they leave.
      {kEight + "<div style='position:relative;height:40px'>" + region("r", "position:absolute;top:0;bottom:0;width:100px") + "</div>" + region("s", "width:40px"),
          {"a", "r", "s"}, "a: 0,0 100x40 0,40 40x80; r: 0,0 100x40; s: 0,40 40x80"},
      // A limit is a height, where the flow reaches it.
      {kEight + region("r", "width:40px;max-height:50px") + region("s", "width:40px"), {"a", "r", "s"},
          "a: 0,0 40x50 0,50 40x120; r: 0,0 40x50; s: 0,50 40x120"},
      {kEight + region("r", "width:100px;max-height:200px") + region("s", "width:40px"), {"a", "r", "s"}, "a: 0,0 100x80; r: 0,0 100x80; s: 0,80 40x0"},
      {kEight + region("r", "width:100px;min-height:100px") + "<div id=z>.</div>", {"a", "r", "z"}, "a: 0,0 100x80; r: 0,0 100x100; z: 0,100 800x20"},
  });
}

// An item is as high as its part of the flow, stretched or grown it is that high in the end, and the flow is laid out in what it came to.
TEST(RegionLayout, ItemsOfFlexAndGridContainers) {
  check({
      {kEight + "<div style='display:flex;width:200px'>" + region("r", "flex:1") + region("s", "flex:1") + "</div>", {"a", "r", "s"},
          "a: 0,0 100x80; r: 0,0 100x80; s: 100,0 100x80"},
      // Its `max-height` is a limit, and a `height` too.
      {kEight + "<div style='display:flex;width:200px'>" + region("r", "flex:1;max-height:40px") + region("s", "flex:1") + "</div>", {"a", "r", "s"},
          "a: 0,0 100x40 100,0 100x40; r: 0,0 100x40; s: 100,0 100x40"},
      {kEight + "<div style='display:flex;width:200px'>" + region("r", "flex:1;height:20px") + region("s", "flex:1") + "</div>", {"a", "r", "s"},
          "a: 0,0 100x20 100,0 100x60; r: 0,0 100x20; s: 100,0 100x60"},
      // 100px of a column are shared: 50 each, though the flow asked for 80 and 0.
      {kEight + "<div style='display:flex;flex-direction:column;height:100px;width:100px'>" + region("r", "flex:1 1 0;min-height:0") +
              region("s", "flex:1 1 0;min-height:0") + "</div>",
          {"a", "r", "s"}, "a: 0,0 100x50 0,50 100x40; r: 0,0 100x50; s: 0,50 100x50"},
      {kEight + "<div style='display:grid;grid:40px 60px/100px'>" + region("r", "") + region("s", "") + "</div>", {"a", "r", "s"},
          "a: 0,0 100x40 0,40 100x40; r: 0,0 100x40; s: 0,40 100x60"},
      // The widths of a region sized by its content are those of the whole flow.
      {kEight + region("r", "width:min-content") + region("s", "float:left"), {"r"}, "r: 0,0 40x160"},
      {kEight + region("r", "float:left;height:20px"), {"r"}, "r: 0,0 460x20"},
  });
}

// The flow has the room that ::before and ::after leave it.
TEST(RegionLayout, GeneratedContentBesideTheFlow) {
  const std::string sheet = "#r::before{content:'b';display:block;margin-bottom:5px} #r::after{content:'c';display:block;margin:5px 0 10px}";
  check({
      {kEight + region("r", "width:40px;height:100px") + region("s", "width:40px"), {"a", "s"}, "a: 0,25 40x40 0,100 40x120; s: 0,100 40x120"},
      {kEight + region("r", "width:40px") + "<div id=z>.</div>", {"a", "r", "z"}, "a: 0,25 40x160; r: 0,0 40x220; z: 0,220 800x20"},
      // Nothing is left: the region is passed.
      {kEight + region("r", "width:40px;height:30px") + region("s", "width:40px"), {"a"}, "a: 0,30 40x160"},
  }, sheet);
  // One that is moved, floats or is out of flow takes no more than its place in the flow.
  check({
      {kEight + region("r", "width:40px;height:60px") + region("s", "width:40px"), {"a"}, "a: 0,0 40x40 0,60 40x120"},
  }, "#r::after{content:'c';display:block;position:relative;top:-30px}");
  check({
      {kEight + region("r", "width:40px;height:60px") + region("s", "width:40px"), {"a"}, "a: 0,0 40x60 0,60 40x100"},
  }, "#r::after{content:'c';position:absolute}");
}

// The last region has what is left: it overflows with `auto`, and with `break` that is nowhere. Its size is the same.
TEST(RegionLayout, TheEndOfTheChain) {
  const std::string forced = "<div id=a class=x>" + words(1) + "</div><div id=b class=x style='break-before:region'>" + words(1) + "</div>";
  check({
      {kEight + region("r", "width:40px;height:40px") + region("s", "width:40px;height:40px"), {"a", "s"}, "a: 0,0 40x40 0,40 40x120; s: 0,40 40x40"},
      {kEight + region("r", "width:40px;height:40px") + region("s", "width:40px;height:40px;region-fragment:break"), {"a", "s"},
          "a: 0,0 40x40 0,40 40x40; s: 0,40 40x40"},
      {forced + region("r", "width:40px;height:100px"), {"a", "b"}, "a: 0,0 40x20; b: 0,20 40x20"},
      {forced + region("r", "width:40px;height:100px;region-fragment:break"), {"a", "b"}, "a: 0,0 40x20; b: "},
      // It is as high for both, though a break ends it.
      {forced + region("r", "width:40px;region-fragment:break"), {"a", "b", "r"}, "a: 0,0 40x20; b: ; r: 0,0 40x40"},
      // The value counts in the last one alone.
      {kEight + region("r", "width:40px;height:40px;region-fragment:break") + region("s", "width:40px"), {"a"}, "a: 0,0 40x40 0,40 40x120"},
      // One with layout containment is the last.
      {kEight + region("r", "width:40px;height:40px;contain:layout") + region("s", "width:40px"), {"a", "s"}, "a: 0,0 40x160; s: 0,40 40x0"},
      // The flow is shorter than the chain.
      {"<div id=a class=x>aa</div>" + region("r", "width:40px;height:40px") + region("s", "width:40px") + "<div id=z>.</div>", {"a", "s", "z"},
          "a: 0,0 40x20; s: 0,40 40x0; z: 0,40 800x20"},
  });
}

// "The named flow fragment may be empty (for example if the region is too small to accommodate any content)": what does not fit goes on, up to the
// last region, which it overflows. The chain ends, and nothing is lost.
TEST(RegionLayout, RegionsTooSmallForAnything) {
  const std::string small = "width:40px;height:10px", tall = "<div id=a class=x>" + words(3) + "</div>";
  const std::string image = "<img id=a class=x style='display:block;width:40px;height:60px'><div id=b class=x>aa</div>";
  check({
      // All but the last.
      {tall + region("r", small) + region("s", small) + region("t", small) + region("u", "width:40px"), {"a", "u"}, "a: 0,30 40x60; u: 0,30 40x60"},
      // All of them.
      {tall + region("r", small) + region("s", small) + region("t", small), {"a", "t"}, "a: 0,20 40x60; t: 0,20 40x10"},
      // In the middle: the box goes on through it, and no line does.
      {tall + region("r", "width:40px;height:20px") + region("s", small) + region("t", "width:40px"), {"a"}, "a: 0,0 40x20 0,20 40x10 0,30 40x40"},
      // One of no height.
      {tall + region("r", "width:40px;height:0") + region("s", "width:40px"), {"a"}, "a: 0,0 40x60"},
      {tall + region("r", "width:40px;height:20px") + region("s", "width:40px;height:0") + region("t", "width:40px"), {"a"}, "a: 0,0 40x20 0,20 40x40"},
      // What is not divided.
      {image + region("r", "width:40px;height:40px") + region("s", "width:40px;height:100px"), {"a", "b"}, "a: 0,40 40x60; b: 0,100 40x20"},
      {image + region("r", "width:40px;height:40px"), {"a", "b"}, "a: 0,0 40x60; b: 0,60 40x20"},
      // The last region shows it, though what comes after it is cut off there.
      {image + region("r", "width:40px;height:40px;region-fragment:break"), {"a", "b"}, "a: 0,0 40x60; b: "},
  });
}

// "Each CSS Region establishes a containing block for absolutely positioned elements", and the first is that of the flow.
TEST(RegionLayout, PositionedBoxes) {
  const std::string at = "position:absolute;right:0;top:5px;width:10px;height:10px";
  check({
      {"<div id=a class=x>aa<div id=b style='" + at + "'></div></div>" + region("r", "width:100px;padding:10px"), {"b"}, "b: 110,5 10x10"},
      {"<div id=a class=x style='position:relative'>aa<div id=b style='" + at + "'></div></div>" + region("r", "width:100px;padding:10px"), {"b"},
          "b: 100,15 10x10"},
      {"<div id=a class=x>aa<div id=b style='position:fixed;right:0;top:5px;width:10px;height:10px'></div></div>" + region("r", "margin:30px"), {"b"},
          "b: 790,5 10x10"},
      // By the end of a box that two regions divide: it is known in the second, and the box begins in the first.
      {"<div class=x><div id=a style='position:relative'>" + words(3) + "<div id=b style='position:absolute;left:0;bottom:45px;width:10px;height:10px'></div></div></div>" +
              region("r", "width:40px;height:20px") + region("s", "width:40px;height:40px"),
          {"a", "b"}, "a: 0,0 40x20 0,20 40x40; b: 0,5 10x10"},
      {"<div class=x><div style='position:relative'>" + words(3) + "<div id=b style='position:absolute;left:0;bottom:0;width:10px;height:10px'></div></div></div>" +
              region("r", "width:40px;height:20px") + region("s", "width:40px;height:40px"),
          {"b"}, "b: 0,50 10x10"},
      // By an anchor in the region before.
      {"<div class=x><div style='position:relative'>aa <b style='anchor-name:--b'>aa</b> aa<div id=b style='position:absolute;left:0;top:anchor(--b bottom);width:10px;height:10px'></div></div></div>" +
              region("r", "width:40px;height:20px") + region("s", "width:40px;height:20px") + region("t", "width:40px"),
          {"b"}, "b: 0,40 10x10"},
      {"<div class=x><div style='position:relative'>aa <b style='anchor-name:--b'>aa</b> aa<div id=b style='position:absolute;left:0;top:anchor(--b top);width:10px;height:10px'></div></div></div>" +
              region("r", "width:40px;height:20px") + region("s", "width:40px;height:20px") + region("t", "width:40px"),
          {"b"}, "b: 0,20 10x10"},
      // Divided itself.
      {"<div class=x><div style='position:relative'>" + words(3) + "<div id=b style='position:absolute;left:0;top:5px;width:10px;height:30px'></div></div></div>" +
              region("r", "width:40px;height:20px") + region("s", "width:40px;height:40px"),
          {"b"}, "b: 0,5 10x15 0,20 10x15"},
      // A percentage height is of the first region's, where that is definite.
      {"<div id=a class=x style='height:50%'></div>" + region("r", "width:100px;height:80px"), {"a"}, "a: 0,0 100x40"},
      {"<div id=a class=x style='height:50%'></div>" + region("r", "width:100px"), {"a"}, "a: 0,0 100x0"},
  });
}

// A region in a flow is a block in it, and shows a flow of its own.
TEST(RegionLayout, FlowsInFlows) {
  check({
      {kEight + "<div id=c class=x>aa" + region("q", "width:40px", "q") + "</div><div id=b class=y>" + words(3) + "</div>" + region("r", "width:180px"),
          {"a", "b", "c", "q", "r"}, "a: 0,0 180x60; b: 0,80 40x60; c: 0,60 180x80; q: 0,80 40x60; r: 0,0 180x140"},
      // One flow through a region in another flow and one in the document.
      {"<div id=c class=x>" + region("q", "width:40px;height:20px", "q") + "</div><div id=b class=y>" + words(3) + "</div>" + region("r", "width:180px") +
              region("s", "width:40px", "q"),
          {"b", "r", "s"}, "b: 0,0 40x20 0,20 40x40; r: 0,0 180x20; s: 0,20 40x40"},
      // A flow that holds a region and has no room for all of itself is laid out more than once, from its start each time.
      {"<div class=x><div id=a>" + words(3) + "</div>" + region("q", "width:40px", "q") + "</div><div class=y>aa</div>" +
              region("r", "width:40px;height:40px;region-fragment:break"), {"a"}, "a: 0,0 40x40"},
  });
}

// What a script binding answers `regionOverset` from.
TEST(RegionLayout, WhatEachRegionSays) {
  auto states = [](const std::string & body) {
    const Page p(body, kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport(800, 600));
    size_t n = 0;
    const GLAY_Region * list = glay_context_regions(cx.c, &n);
    std::string out;
    for (size_t i = 0; i < n; i++) {
      EXPECT_EQ(list[i].scope, nullptr);
      out += (out.empty() ? "" : " ") + std::string(list[i].flow) + std::to_string(list[i].place) +
          (list[i].state == GLAY_REGION_EMPTY ? "-empty" : list[i].state == GLAY_REGION_FIT ? "-fit" : "-overset");
    }
    return out;
  };
  const std::string low = "width:40px;height:40px";
  EXPECT_EQ(states("<div>aa</div>"), "");
  EXPECT_EQ(states(kEight + region("r", low) + region("s", "")), "x0-fit x1-fit");
  EXPECT_EQ(states(kEight + region("r", low) + region("s", low)), "x0-fit x1-overset");
  EXPECT_EQ(states(kEight + region("r", low) + region("s", low + ";region-fragment:break")), "x0-fit x1-overset");
  EXPECT_EQ(states("<div class=x>aa</div>" + region("r", low) + region("s", low)), "x0-fit x1-empty");
  EXPECT_EQ(states(region("r", low)), "x0-empty");
  EXPECT_EQ(states("<div class=x>aa</div>" + region("q", low, "q") + region("r", low)), "x0-fit y0-empty");
}

// A restyle of a region, of what is in the flow and of what is round either is laid out as the document that has it from the start.
void restyles(const std::string & flow, const std::vector<std::pair<const char *, const char *>> & styles) {
  const Page p(flow + "<div id=c>" + region("r", "width:40px;height:40px") + region("s", "width:80px;height:40px") + region("t", "width:40px") + "</div>", kBase);
  const RecycledContext cx(p);
  Page & live = const_cast<Page &>(p);
  const Laid before(cx, viewport(800, 600));
  for (const auto & s : styles) {
    const GLAY_Change change = {p.el(s.first), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(live.el(s.first), nullptr, nullptr, "style", s.second, std::strlen(s.second)), GMARK_TREE_OK);
    live.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const Laid now(cx, viewport(800, 600));
    const RecycledContext other(p);
    const Laid anew(other, viewport(800, 600));
    ASSERT_EQ(now.result, GLAY_OK) << now.field;
    for (const char * id : {"a", "b", "c", "r", "s", "t"}) {
      EXPECT_EQ(of(p, now.r, id), of(p, anew.r, id)) << s.first << " " << s.second << " " << id;
    }
  }
}

TEST(RegionLayout, ARestyledDocumentIsLaidOutAsAFreshOne) {
  restyles("<div id=a class=x>" + words(6) + "</div><div id=b class=x>" + words(2) + "</div>",
      {{"#a", "height:10px"}, {"#s", "width:40px"}, {"#r", "display:none"}, {"#b", "break-before:region"}, {"#c", "font-size:10px"},
          {"#r", "width:80px;height:60px"}, {"#a", "display:none"}, {"#t", "contain:layout"}, {"#a", ""}, {"#b", "display:none"}});
  // A box that begins in a region before the one that knows where.
  restyles("<div id=a class=x style='position:relative'>" + words(6) + "<div id=b style='position:absolute;left:0;top:0;width:10px;height:10px'></div></div>",
      {{"#b", "position:absolute;left:0;top:5px;width:10px;height:10px"}, {"#a", "position:relative;height:150px"},
          {"#b", "position:absolute;left:0;bottom:0;width:10px;height:10px"}, {"#s", "width:40px"}, {"#b", "display:none"}});
}

// Each flow is laid out four times at most, however deep it is, and one without a region in it twice.
TEST(RegionLayout, TheWorkIsBounded) {
  std::string body = "<div id=a class=f0>" + words(2) + "</div>", sheet = ".f0{flow-into:f0}";
  const int deep = 12;
  for (int i = 0; i < deep; i++) {
    const std::string n = std::to_string(i), up = std::to_string(i + 1);
    body += "<div class=f" + up + "><div style='flow-from:f" + n + "'></div></div>";
    sheet += " .f" + up + "{flow-into:f" + up + "}";
  }
  body += "<div id=r style='width:40px;flow-from:f" + std::to_string(deep) + "'></div>";
  const Page p(body, kBase + sheet);
  const RecycledContext cx(p);
  const GLAY_Environment env = viewport(800, 600);
  const Laid l(cx, env);
  ASSERT_EQ(l.result, GLAY_OK) << l.field;
  EXPECT_EQ(of(p, l.r, "a"), "0,0 40x40");
  EXPECT_EQ(of(p, l.r, "r"), "0,0 40x40");
  GLAY_ContextView v;
  glay__context_view(cx.c, &v);
  ASSERT_EQ(v.regions->flow_count, (size_t)deep + 1);
  uint64_t most = 0, least = 9;
  for (size_t i = 0; i < v.regions->flow_count; i++) {
    most = most < v.regions->flows[i].layouts ? v.regions->flows[i].layouts : most;
    least = least > v.regions->flows[i].layouts ? v.regions->flows[i].layouts : least;
  }
  EXPECT_LE(most, 4u);
  EXPECT_LE(least, 2u);
  // Asked again with nothing changed, the answer is the one there is.
  const Laid second(cx, env);
  EXPECT_EQ(second.r, l.r);
}

// A document without a `flow-from` runs none of it.
TEST(RegionLayout, ADocumentWithoutRegionsPaysNothing) {
  std::vector<uint64_t> counts;
  for (const char * name : {"n", "x"}) { // no property, and a `flow-into` alone
    const Page p("<div id=a>" + words(8) + "</div><div class=" + name + "></div>", kBase);
    const RecycledContext cx(p);
    const Laid l(cx, viewport(800, 600));
    ASSERT_EQ(l.result, GLAY_OK) << l.field;
    GLAY_ContextView v;
    glay__context_view(cx.c, &v);
    for (size_t i = 0; i < v.regions->flow_count; i++) {
      EXPECT_EQ(v.regions->flows[i].layouts, 0u);
    }
    EXPECT_EQ(v.regions->on, name[0] == 'x');
    counts.push_back(glay_context_stats(cx.c).layouts);
  }
  EXPECT_EQ(counts[0], counts[1] + 1); // the box that is not there
}

// Every allocation of a first layout failed in turn: it says so, and the next one of the same context is whole.
TEST(RegionLayout, EveryAllocationFailureIsReported) {
  const Page p("<div id=a class=x>aa aa<div id=q class=q style='break-before:region'></div></div><div class=y>aa</div>" +
          region("r", "width:40px;height:30px") + region("s", ""),
      kBase);
  std::string whole;
  long failures = 0;
  for (long k = -1; k < 100000; k++) {
    Budget budget;
    GLAY_Allocator a{&budget, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.allocator = &a;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    const GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    budget.fail_at = k < 0 ? -1 : budget.count + k;
    const GLAY_Result r = glay_context_layout(c, &env, &res, nullptr);
    const bool failed = k >= 0 && budget.count > budget.fail_at;
    budget.fail_at = -1;
    if (failed && r != GLAY_OK) {
      EXPECT_EQ(r, GLAY_ERR_OOM) << k;
      EXPECT_EQ(res, nullptr) << k;
      failures++;
      ASSERT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK) << k;
    }
    ASSERT_NE(res, nullptr) << k;
    const std::string got = of(p, res, "a") + "; " + of(p, res, "q") + "; " + of(p, res, "s");
    whole = k < 0 ? got : whole;
    EXPECT_EQ(got, whole) << k;
    size_t n = 0;
    glay_context_regions(c, &n);
    EXPECT_EQ(n, 3u) << k;
    glay_layout_result_unref(res);
    glay_context_destroy(c);
    EXPECT_EQ(budget.live, 0) << k;
    if (k >= 0 && !failed) {
      break;
    }
  }
  EXPECT_EQ(whole, "0,0 40x30 0,30 800x40; 0,50 800x20; 0,30 800x40");
  EXPECT_GT(failures, 200);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
