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

#include <algorithm>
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

// A fieldset and a pseudo-element without content are regions as a block is, and take their places in the chain in document order.
TEST(RegionLayout, FieldsetsAndPseudoElementsAreRegions) {
  const std::string bare = "margin:0;border:0;padding:0;min-width:0;";
  check({
      {kEight + "<fieldset id=r class=r style='" + bare + "width:100px;height:40px'><legend>L</legend>c</fieldset>" + region("s", "width:40px"),
          {"a", "r", "s"}, "a: 0,0 100x40 0,40 40x80; r: 0,0 100x40; s: 0,40 40x80"},
      {kEight + "<fieldset id=r class=r style='margin:0;border:5px solid;padding:10px;width:100px'></fieldset>", {"a", "r"},
          "a: 15,15 100x80; r: 0,0 130x110"},
  });
  const std::string before = "#h::before{flow-from:x;display:block;width:100px;height:40px}";
  check({
      {kEight + "<div id=h>aa</div>" + region("s", "width:40px"), {"a", "h", "s"}, "a: 0,0 100x40 0,60 40x80; h: 0,0 800x60; s: 0,60 40x80"},
  }, before);
  // The element's ::before, then what is in it, then its ::after.
  check({
      {kEight + "<div id=h>" + region("r", "width:180px;height:20px") + "</div>", {"a"}, "a: 0,0 40x20 0,20 180x20 0,40 100x40"},
  }, "#h::before{flow-from:x;display:block;width:40px;height:20px} #h::after{flow-from:x;display:block;width:100px}");
  // Positioned against the pseudo-element's box as against any region's.
  check({
      {"<div id=a class=x>aa<div id=b style='position:absolute;right:0;top:5px;width:10px;height:10px'></div></div><div id=h></div>", {"b"},
          "b: 90,5 10x10"},
  }, before);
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
      EXPECT_EQ(list[i].pseudo, GLAY_PSEUDO_NONE);
    }
    return out;
  };
  const std::string low = "width:40px;height:40px";
  EXPECT_EQ(states("<div>aa</div>"), "");
  // One that is a pseudo-element is its element's, and says which.
  {
    const Page p("<div class=x>aa</div><div id=h></div>", kBase + "#h::before{flow-from:x;display:block}");
    const RecycledContext cx(p);
    const Laid l(cx, viewport(800, 600));
    size_t n = 0;
    const GLAY_Region * list = glay_context_regions(cx.c, &n);
    ASSERT_EQ(n, 1u);
    EXPECT_EQ(list[0].element, p.el("#h"));
    EXPECT_EQ(list[0].pseudo, GLAY_PSEUDO_BEFORE);
  }
  EXPECT_EQ(states(kEight + region("r", low) + region("s", "")), "x0-fit x1-fit");
  EXPECT_EQ(states(kEight + region("r", low) + region("s", low)), "x0-fit x1-overset");
  EXPECT_EQ(states(kEight + region("r", low) + region("s", low + ";region-fragment:break")), "x0-fit x1-overset");
  EXPECT_EQ(states("<div class=x>aa</div>" + region("r", low) + region("s", low)), "x0-fit x1-empty");
  EXPECT_EQ(states(region("r", low)), "x0-empty");
  EXPECT_EQ(states("<div class=x>aa</div>" + region("q", low, "q") + region("r", low)), "x0-fit y0-empty");
  const std::string two = "columns:2 40px;column-gap:0;width:80px;height:40px", cut = "width:40px;continue:discard;max-lines:2";
  EXPECT_EQ(states("<div class=x>" + words(4) + "</div>" + region("r", two)), "x0-fit");
  EXPECT_EQ(states("<div class=x>" + words(5) + "</div>" + region("r", two)), "x0-overset");
  EXPECT_EQ(states("<div class=x>" + words(2) + "</div>" + region("r", cut)), "x0-fit");
  EXPECT_EQ(states("<div class=x>" + words(3) + "</div>" + region("r", cut) + region("s", "")), "x0-overset x1-empty");
  EXPECT_EQ(states("<div class=x>" + words(3) + "</div>" + region("r", cut + ";height:100px") + region("s", "")), "x0-overset x1-empty");
  // A region in what the last region cuts off is nowhere, also where that is laid out for a positioned box of what goes on there.
  const std::string inner = "<div style='position:relative'><i style='position:absolute;bottom:0'></i>", last = region("r", low + ";region-fragment:break");
  EXPECT_EQ(states("<div class=y>aa</div><div class=x>" + inner + region("q", low, "q") + words(2) + "</div></div>" + last), "y0-fit x0-overset");
  EXPECT_EQ(states("<div class=y>aa</div><div class=x>" + inner + words(1) + region("q", low, "q") + "</div></div>" + last), "y0-fit x0-overset");
  EXPECT_EQ(states("<div class=y>aa</div><div class=x>" + inner + words(3) + region("q", low, "q") + "</div></div>" + last), "y0-empty x0-overset");
}

// A restyle of a region, of what is in the flow and of what is round either is laid out as the document that has it from the start.
void restyles(const std::string & flow, const std::vector<std::pair<const char *, const char *>> & styles, const std::string & sheet = "") {
  const Page p(flow + "<div id=c>" + region("r", "width:40px;height:40px") + region("s", "width:80px;height:40px") + region("t", "width:40px") + "</div>", kBase + sheet);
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
  // A pseudo-element that comes to be a region, changes and ceases to be one.
  restyles("<div id=a class=x>" + words(6) + "</div><div id=h></div>",
      {{"#h", "color:red"}, {"#h", "width:60px;color:red"}, {"#h", "display:none"}, {"#h", "color:red"}, {"#h", ""}},
      "#h[style*=red]::before{flow-from:x;display:block;height:20px}");
}

// What goes into a flow from inside an inline box of it comes after that box: in its last line where it is inline-level, after the whole of it
// where it makes a block, and never between two lines of it.
TEST(RegionLayout, AFlowFromItsOwnInlineContent) {
  const std::string r = region("r", "width:400px");
  check({
      {"<i id=a class=x>aa<b class=x>bb</b>aa</i>" + r, {"r"}, "r: 0,0 400x20"},
      {"<i id=a class=x>aa<div class=x>bb</div>aa</i>" + r, {"r"}, "r: 0,0 400x40"},
      {"<i id=a class=x><b class=x>bb</b>aa</i>" + r, {"r"}, "r: 0,0 400x20"},
      // The inline box's own block divides it; what waited is in its last line.
      {"<i id=a class=x>aa<div>aa</div><b class=x>bb</b></i>" + r, {"r"}, "r: 0,0 400x60"},
      {"<i id=a class=x>aa<div><b class=x>bb</b></div>aa</i>" + r, {"r"}, "r: 0,0 400x40"},
      // A block and then what is inline-level, twice over, then what follows the inline box.
      {"<i id=a class=x>aa<div class=x>bb</div><b class=x>cc</b><div class=x>dd</div><b class=x>ee</b>aa</i><i class=x>ff</i>" + r, {"r"},
          "r: 0,0 400x100"},
  });
  restyles("<i id=a class=x>aa<div id=b class=x>bb</div>aa</i>", {{"#b", "display:inline"}, {"#a", "color:red"}, {"#b", "display:none"}, {"#b", ""}});
}

// Where every line of `body` is, `x,y`, in the order of the boxes, and the rectangles of `ids` as in places().
std::string lines(const std::string & body, const std::vector<std::string> & ids, const std::string & sheet = "") {
  struct At {
    const GLAY_Fragment * f;
    int32_t x, y;
  };
  const Page p(body, kBase + sheet);
  const RecycledContext cx(p, false);
  const Laid l(cx, viewport(800, 600));
  if (!l.r) {
    return "none: " + l.field;
  }
  std::string out;
  std::vector<At> todo{{glay_layout_result_fragment(l.r), 0, 0}};
  while (!todo.empty()) {
    const At at = todo.back();
    todo.pop_back();
    if (!glay_fragment_box(at.f)) {
      out += (out.empty() ? "" : " ") + px(at.x) + "," + px(at.y);
      continue;
    }
    for (size_t i = glay_fragment_child_count(at.f); i-- > 0;) {
      const GLAY_LogicalOffset o = glay_fragment_child_offset(at.f, i);
      todo.push_back({glay_fragment_child(at.f, i), at.x + glay_unit_to_raw(o.inline_offset), at.y + glay_unit_to_raw(o.block_offset)});
    }
  }
  for (const std::string & id : ids) {
    out += "; " + id + ": " + of(p, l.r, id);
  }
  for (const std::string & f : cx.refused.features) {
    out += " ! " + f;
  }
  return out;
}

std::string columns(int height, const std::string & content) {
  return "<div style='columns:12;column-gap:0;column-fill:auto;width:720px;height:" + std::to_string(height) + "px'>" + content + "</div>";
}

// A region in columns "should break as if it were a simple div containing the fragment contents": the same content in a div, in columns of
// every height, after nothing or after a block that puts it anywhere in a column.
TEST(RegionLayout, ADividedRegionBreaksAsADiv) {
  struct One {
    const char * name;
    std::string style, first, second; // of the region, and what of the flow is in it and in the one after it
    std::string flow = {};            // where it is not those two together
  };
  const std::string p2 = "<p>aa aa</p>", tall = "<div style='height:50px'></div>";
  const std::string at = "<i id=z style='position:absolute;left:0;width:5px;";
  const One all[] = {
      {"text", "height:60px", "aa aa aa", ""},
      {"text for two", "height:60px", "aa aa aa ", "aa aa"},
      {"text with some room left", "height:70px", "aa aa aa ", "aa aa"},
      {"an automatic height", "", "aa aa aa aa", ""},
      {"a forced break ends it", "", "<p>aa aa aa</p>", "<p style='break-before:region'>aa</p>"},
      {"blocks with margins", "height:110px", "<p style='margin:0 0 10px'>aa aa</p><p style='margin:10px 0'>aa aa</p>", "<p>aa aa</p>"},
      {"a box divided between them", "height:80px", p2 + "<p>aa aa ", "aa</p>"},
      {"a height", "height:90px", tall + p2, p2},
      {"edges", "height:60px;padding:5px 0;border-top:3px solid", "aa aa aa ", "aa"},
      {"a box that is not divided", "height:70px", "<p>aa<br><i style='display:inline-block;height:35px;width:10px'></i></p>", "<p>aa</p>"},
      {"break-inside", "height:60px;break-inside:avoid", "aa aa aa ", "aa"},
      {"orphans", "height:80px", "<p style='orphans:2;widows:2'>aa aa aa aa ", "aa aa</p>"},
      {"a table", "", "<table style='border-spacing:0'><tr><td>aa<tr><td>aa<tr><td>aa</table>", ""},
      {"a flex container", "", "<div style='display:flex'><p>aa aa aa</p></div>aa", ""},
      {"a float", "", "<p style='float:left'>aa aa aa</p>", ""},
      {"end edges after blocks", "height:80px;padding-bottom:15px", p2 + "<p>aa</p><p>aa</p>", "<p>aa</p>"},
      {"end edges after a paragraph", "height:80px;border-bottom:15px solid", "<p>aa</p><p style='orphans:2;widows:2'>aa aa aa</p>", "<p>aa</p>"},
      {"no break is to be after it", "height:60px;break-after:avoid", "<p>aa</p>" + p2, p2},
      {"nor in its last box", "height:120px;break-after:avoid", p2 + "<p style='break-inside:avoid'>aa aa aa aa</p>", p2},
      {"nor between its last two", "height:80px;break-after:avoid", p2 + "<p>aa</p><p style='break-before:avoid'>aa</p>", p2},
      {"all of it avoids a break", "height:80px;break-after:avoid", "<p style='break-inside:avoid'>aa aa aa aa</p>", p2},
      {"and it has no other place", "height:40px;break-after:avoid", "<p>aa</p><p style='break-before:avoid'>aa</p>", p2},
      {"in the last box that avoids one", "break-after:avoid", "<p>aa</p><p>aa</p><div style='break-inside:avoid'><p>aa</p><p>aa</p></div>", p2, "<p>aa</p><p>aa</p><div style='break-inside:avoid'><p>aa</p><p>aa</p></div><p style='break-before:region'>aa aa</p>"},
      {"in one that avoids a break of pages", "break-after:avoid", "<p>aa</p><p>aa</p><div style='break-inside:avoid-page'><p>aa</p><p>aa</p></div>", p2, "<p>aa</p><p>aa</p><div style='break-inside:avoid-page'><p>aa</p><p>aa</p></div><p style='break-before:region'>aa aa</p>"},
      {"before one that avoids it", "break-after:avoid", "<p>aa</p><p>aa</p><p>aa</p><p style='break-before:avoid'>aa</p>", p2, "<p>aa</p><p>aa</p><p>aa</p><p style='break-before:avoid'>aa</p><p style='break-before:region'>aa aa</p>"},
      {"after one that avoids it", "break-after:avoid", "<p>aa</p><p>aa</p><p style='break-after:avoid'>aa</p><p>aa</p>", p2, "<p>aa</p><p>aa</p><p style='break-after:avoid'>aa</p><p>aa</p><p style='break-before:region'>aa aa</p>"},
      {"before one that avoids it on pages", "break-after:avoid", "<p>aa</p><p>aa</p><p>aa</p><p style='break-before:avoid-page'>aa</p>", p2, "<p>aa</p><p>aa</p><p>aa</p><p style='break-before:avoid-page'>aa</p><p style='break-before:region'>aa aa</p>"},
      {"in the box before the last", "break-after:avoid", "<p>aa</p><div><p>aa</p><p>aa</p></div><p style='break-before:avoid'>aa</p>", p2, "<p>aa</p><div><p>aa</p><p>aa</p></div><p style='break-before:avoid'>aa</p><p style='break-before:region'>aa aa</p>"},
      {"in the lines before the last box", "break-after:avoid", "<p>aa aa aa</p><p style='break-before:avoid'>aa</p>", p2, "<p>aa aa aa</p><p style='break-before:avoid'>aa</p><p style='break-before:region'>aa aa</p>"},
      {"in the last lines", "break-after:avoid", "<p>aa</p><p>aa aa aa</p>", p2, "<p>aa</p><p>aa aa aa</p><p style='break-before:region'>aa aa</p>"},
      {"it has only a box that is not divided", "height:50px", "<div style='overflow:hidden;height:45px'>aa</div>", ""},
      {"the next begins with a margin", "height:40px", p2, p2, p2 + "<p style='margin-top:10px'>aa aa</p>"},
      {"items that each go on", "height:60px", "<div style='display:flex'><p>aa aa aa</p><p>aa aa aa</p></div>", "<div style='display:flex'><p>aa aa</p><p>aa aa</p></div>",
          "<div style='display:flex'><p>aa aa aa aa aa</p><p>aa aa aa aa aa</p></div>"},
      {"items that each go on, and no break is to be after it", "height:60px;break-after:avoid", "<div style='display:flex'><p>aa aa aa</p><p>aa aa aa</p></div>",
          "<div style='display:flex'><p>aa aa</p><p>aa aa</p></div>", "<div style='display:flex'><p>aa aa aa aa aa</p><p>aa aa aa aa aa</p></div>"},
      {"after a block, items that each go on", "height:80px;break-after:avoid", "<p>aa</p><div style='display:flex'><p>aa aa aa</p><p>aa aa aa</p></div>",
          "<div style='display:flex'><p>aa aa</p><p>aa aa</p></div>", "<p>aa</p><div style='display:flex'><p>aa aa aa aa aa</p><p>aa aa aa aa aa</p></div>"},
      {"a forced break in an item", "height:90px", "<div style='display:flex'><div>" + p2 + "</div></div>", "<div style='display:flex'><div>" + p2 + "</div></div>",
          "<div style='display:flex'><div>" + p2 + "<p style='break-before:region'>aa aa</p></div></div>"},
      {"rows of a grid", "height:80px", "<div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"rows of a grid after a block", "height:100px", "<p>aa</p><div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p></div>", "<p>aa</p><div style='display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"rows of a grid with gaps", "height:80px", "<div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"rows of a grid with gaps after a block", "height:100px", "<p>aa</p><div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p></div>", "<p>aa</p><div style='display:grid;grid-auto-rows:15px;row-gap:5px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"items of a column", "height:80px", "<div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p></div>", "<div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"items of a column after a block", "height:100px", "<p>aa</p><div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>", "<div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p></div>", "<p>aa</p><div style='display:flex;flex-direction:column'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p></div>"},
      {"lines of a row", "height:80px", "<div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>", "<div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>", "<div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>"},
      {"lines of a row after a block", "height:100px", "<p>aa</p><div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>", "<div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>", "<p>aa</p><div style='display:flex;flex-wrap:wrap'><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p><p style='width:40px'>aa</p></div>"},
      {"rows of a table", "height:80px", "<table style='border-spacing:0'><tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa</table>", "<table style='border-spacing:0'><tr><td>aa<tr><td>aa</table>", "<table style='border-spacing:0'><tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa</table>"},
      {"groups of rows", "height:80px", "<table style='border-spacing:0'><tbody><tr><td>aa<tbody><tr><td>aa<tr><td>aa<tr><td>aa</table>", "<table style='border-spacing:0'><tbody><tr><td>aa<tbody><tr><td>aa</table>", "<table style='border-spacing:0'><tbody><tr><td>aa<tbody><tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa<tbody><tr><td>aa</table>"},
      {"an empty row of a grid", "height:60px", "<div style='display:grid;grid-template-rows:20px 40px'><p>aa</p></div>",
          "<div style='display:grid;grid-template-rows:60px 20px'><p style='grid-row:2'>aa</p></div>", "<div style='display:grid;grid-template-rows:20px 100px 20px'><p>aa</p><p style='grid-row:3'>aa</p></div>"},
      {"a part of an empty row", "max-height:60px", "<div style='display:grid;grid-template-rows:60px'></div>",
          "<div style='display:grid;grid-template-rows:60px 20px'><p style='grid-row:2'>aa</p></div>", "<div style='display:grid;grid-template-rows:120px 20px'><p style='grid-row:2'>aa</p></div>"},
      {"rows after a header", "height:80px", "<table style='border-spacing:0'><thead><tr><td>hh</thead><tr><td>aa<tr><td>aa<tr><td>aa</table>", "<table style='border-spacing:0'><tr><td>aa<tr><td>aa</table>", "<table style='border-spacing:0'><thead><tr><td>hh</thead><tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa<tr><td>aa</table>"},
      {"it overflows its region, the last", "height:30px", "aa aa aa aa", ""},
      {"a positioned box", "height:60px", "<div style='position:relative'>aa aa aa" + at + "top:25px;height:10px'></i></div>", ""},
      {"one that is divided", "height:60px", "<div style='position:relative'>aa aa aa" + at + "top:5px;height:50px'></i></div>", p2},
      {"one placed by an end that is later", "height:60px", "<div style='position:relative'>aa aa aa" + at + "bottom:35px;height:10px'></i></div>", p2},
      {"one by the end of an inline box", "height:60px", "<p><b style='position:relative'>aa aa aa" + at + "bottom:25px;height:10px'></i></b></p>", p2},
      {"one placed by an anchor", "height:60px", "<div style='position:relative'>aa <b style='anchor-name:--b'>aa</b> aa" + at + "top:anchor(--b top);height:10px'></i></div>", p2},
      {"one in a row of a grid", "height:60px", "<div style='display:grid;position:relative;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p>" + at + "top:0;grid-row:2;height:10px'></i></div>", p2},
      {"one that goes on after what contains it", "", "<div style='position:relative'>aa" + at + "top:5px;height:50px'></i></div>aa aa aa", ""},
  };
  for (const One & k : all) {
    const bool two = !k.second.empty();
    const bool parted = k.second.find("</p>") != std::string::npos && k.second.find("<p") == std::string::npos;
    const size_t p = k.first.rfind("<p");
    const std::string open = parted ? k.first.substr(p, k.first.find('>', p) + 1 - p) : "";
    for (int height = 20; height <= 130; height += 10) {
      for (int before = 0; before < height; before += 10) {
        const std::string lead = before ? "<div style='height:" + std::to_string(before) + "px'></div>" : "";
        const std::string style = "width:40px;" + k.style;
        const std::string got = lines("<div class=x>" + (k.flow.empty() ? k.first + k.second : k.flow) + "</div>" + columns(height, lead + region("r", style) + (two ? region("s", "width:40px") : "")),
            {"r", "z"}, "p{margin:0} td{padding:0}");
        const std::string want = lines(columns(height, lead + "<div id=r style='display:flow-root;" + style + "'>" + k.first + (parted ? "</p>" : "") + "</div>" +
                                                           (two ? "<div style='width:40px;display:flow-root'>" + open + k.second + "</div>" : "")),
            {"r", "z"}, "p{margin:0} td{padding:0}");
        EXPECT_EQ(got, want) << k.name << ", columns of " << height << " after " << before;
      }
    }
  }
}

// The lines of a formula are in the one region or in the other, or it is refused.
TEST(RegionLayout, AFormulaOverDividedRegions) {
  const auto count = [](const std::string & got) { return std::count(got.begin(), got.begin() + (long)got.find(';'), ','); };
  std::string body = "<div class=x><math display=block><mn>1</mn>";
  for (int i = 0; i < 9; i++) {
    body += "<mo linebreak=newline>+</mo>";
  }
  body += "</math></div>";
  const long all = count(lines(body + region("r", "width:40px;height:400px"), {"r"}));
  int parted = 0;
  EXPECT_EQ(all, 5);
  for (int height = 20; height <= 130; height += 10) {
    const std::string got = lines(body + columns(height, region("r", "width:40px;height:90px") + region("s", "width:40px")), {"r"});
    if (got.find("a divided region that does not end where it did undivided") == std::string::npos) {
      EXPECT_EQ(count(got), all) << "columns of " << height << ": " << got;
      parted++;
    }
  }
  EXPECT_GT(parted, 3);
}

// A header that is repeated in each region is in each column too, where rows have room beside it: as a table's that begins in the region.
TEST(RegionLayout, ARepeatedHeaderOverDividedRegions) {
  const std::string head = "<table style='border-spacing:0'><thead style='break-inside:avoid'><tr><td>hh</thead>", sheet = "p{margin:0} td{padding:0}";
  const auto rows = [](int n) {
    std::string out;
    for (int i = 0; i < n; i++) {
      out += "<tr><td>aa";
    }
    return out + "</table>";
  };
  int refused = 0;
  for (int height = 80; height <= 130; height += 10) {
    for (int before = 0; before < height; before += 10) {
      const std::string lead = before ? "<div style='height:" + std::to_string(before) + "px'></div>" : "";
      const std::string got = lines("<div class=x>" + head + rows(7) + "</div>" + columns(height, lead + region("r", "width:40px;height:120px") + region("s", "width:40px")), {"r"}, sheet);
      // (Beside the second region's first row is no room for the header where one row fills the column: the row is there alone.)
      const int top = height - before < 40 ? 0 : before; // (where the first region has no room for the header with a row it is in the next column)
      const std::string second = height - (top + 120) % height == 20 ? "<table style='border-spacing:0'>" + rows(1) + "<div style='break-before:column'>" + head + rows(1) + "</div>" : head + rows(2);
      const std::string want = lines(columns(height, lead + "<div id=r style='display:flow-root;width:40px;height:120px'>" + head + rows(5) + "</div><div style='width:40px;display:flow-root'>" + second + "</div>"), {"r"}, sheet);
      if (got.find("a divided region that does not end where it did undivided") == std::string::npos) {
        EXPECT_EQ(got, want) << "columns of " << height << " after " << before;
      }
      else {
        refused++;
      }
    }
  }
  EXPECT_EQ(refused, 0);
}

// A region that has no room for what comes next shows nothing, however it is divided itself.
TEST(RegionLayout, ADividedRegionWithNothingInIt) {
  const std::string flow = "<div class=x>aa<div style='overflow:hidden;height:35px'>aa</div></div>";
  for (int height = 20; height <= 60; height += 10) {
    const std::string cols = region("r", "width:40px;height:20px") + region("s", "width:40px;height:30px") + region("t", "width:40px");
    const std::string plain = "<div id=r style='width:40px;height:20px'>aa</div><div id=s style='width:40px;height:30px'></div><div style='width:40px'><div style='overflow:hidden;height:35px'>aa</div></div>";
    EXPECT_EQ(lines(flow + columns(height, cols), {"r", "s"}), lines(columns(height, plain), {"r", "s"})) << "columns of " << height;
  }
  // The box around both goes through it.
  EXPECT_EQ(lines("<div class=x><div id=z>aa<div style='overflow:hidden;height:35px'>aa</div></div></div>" +
                      columns(20, region("r", "width:40px;height:20px") + region("s", "width:40px;height:30px") + region("t", "width:40px")), {"s", "z"}),
      "0,0 180,0; s: 60,0 40x20 120,0 40x10; z: 0,0 40x20 60,0 40x20 120,0 40x10 180,0 40x35");
}

// A region that goes on in a later column of a nested row goes to the next outer one with what has no room in it: that has no other region to go to.
TEST(RegionLayout, WhatHasNoRoomInARegionIsNotLeftOutOfIt) {
  const std::string flow = "<div class=x><div id=y style='height:50px'></div><div id=z style='height:60px;contain:size'></div></div>";
  EXPECT_EQ(places(flow + "<div style='columns:2;column-gap:0;column-fill:auto;width:200px;height:100px'><div style='height:50px'></div>"
                          "<div style='columns:5;column-gap:0;column-fill:auto'>" + region("r", "float:left;width:5px;height:100px") +
                      "<div id=a style='height:50px'></div><div id=g style='height:100px;contain:size'></div></div></div>", {"y", "z", "r", "g"}),
      "y: 0,50 5x50; z: 100,0 5x60; r: 0,50 5x50 100,0 5x50; g: 100,0 20x100");
}

// What of a positioned box is in a region is what was undivided, or it is refused: nothing of it is lost between two regions, or in both.
TEST(RegionLayout, PositionedBoxesOverDividedRegions) {
  const std::string pos = "<div id=z style='position:absolute;left:0;width:5px;";
  int parted = 0;
  for (const std::string & own : {std::string("top:5px;height:100px"), std::string("top:65px;height:10px"), std::string("top:85px;height:10px"), std::string("top:80px;height:10px"), std::string("top:90px;height:10px"),
           std::string("top:100px;height:10px"), std::string("top:110px;height:10px"), std::string("bottom:5px;height:10px"),
           std::string("bottom:45px;height:10px"), std::string("bottom:85px;height:30px")}) {
    for (int height = 20; height <= 100; height += 10) {
      const std::string got = lines("<div class=x><div style='position:relative'>" + words(6) + pos + own + "'></div></div></div>" +
              columns(height, region("r", "width:40px;height:80px") + region("s", "width:40px")), {"z"});
      if (got.find("a divided region that does not end where it did undivided") != std::string::npos) {
        // (What is all in the first region is placed by an end that the chain has found.)
        EXPECT_TRUE(own.find("bottom:45px") && own.find("bottom:85px")) << own << ", columns of " << height << ": " << got;
        continue;
      }
      parted++;
      // Its fragments add up to its height, and it has one at least.
      const std::string of_z = got.substr(got.find("z:"));
      int sum = 0;
      for (size_t i = of_z.find('x'); i != std::string::npos; i = of_z.find('x', i + 1)) {
        sum += std::atoi(of_z.c_str() + i + 1);
      }
      EXPECT_EQ(sum, std::atoi(own.c_str() + own.find("height:") + 7)) << own << ", columns of " << height << ": " << got;
    }
  }
  EXPECT_GT(parted, 20);
  // So has what is in a row of a grid that goes on, whose rows are known when all are; and no row is lost.
  int refused = 0;
  for (int row = 1; row <= 6; row++) {
    for (int height = 20; height <= 100; height += 10) {
      const std::string got = lines("<div class=x><div style='position:relative;display:grid;grid-auto-rows:20px'><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p>" + pos +
              "top:0;grid-row:" + std::to_string(row) + ";height:10px'></div></div></div>" + columns(height, region("r", "width:40px;height:80px") + region("s", "width:40px")), {"z"}, "p{margin:0}");
      if (got.find("a divided region that does not end where it did undivided") != std::string::npos) {
        refused++;
        EXPECT_TRUE(height < 80 || height == 100) << "row " << row << ", columns of " << height << ": " << got; // (a region is divided)
        continue;
      }
      EXPECT_EQ(std::count(got.begin(), got.begin() + (long)got.find(';'), ','), 6) << "row " << row << ", columns of " << height << ": " << got;
      // It is where the row begins that it is in.
      const std::string at = got.substr(got.find("z:") + 3);
      std::string from = got;
      for (int i = 1; i < row; i++) {
        from = from.substr(from.find(' ') + 1);
      }
      EXPECT_EQ(at, from.substr(0, from.find_first_of(" ;")) + " 5x10") << "row " << row << ", columns of " << height << ": " << got;
    }
  }
  EXPECT_GT(refused, 0);
  // An anchor in the region has another place in what it is divided into than the next region was told.
  EXPECT_NE(lines("<div class=x><div style='position:relative'><b style='anchor-name:--b'>aa</b> " + words(5) + pos + "top:anchor(--b bottom);height:10px'></div></div></div>" +
                      columns(30, region("r", "width:40px;height:80px") + region("s", "width:40px")), {"z"}).find("a divided region that does not end where it did undivided"),
      std::string::npos);
}

// A containing block that the last region cuts off is as high as if there were another region: what of its boxes is in a region is shown, and what
// is after them is not.
TEST(RegionLayout, PositionedBoxesOfWhatTheLastRegionCutsOff) {
  const std::string pos = "<div id=z style='position:absolute;left:0;width:5px;height:10px;", sheet = "p{margin:0}";
  const std::string six = "<p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p><p>aa</p>", at = "position:relative";
  const std::string r = region("r", "width:40px;height:40px"), s = "width:40px;height:40px";
  const auto z = [&](const std::string & body) {
    const std::string got = lines(body, {"z"}, sheet);
    return got.substr(got.find("; z: ") + 5);
  };
  const auto grid = [&](const std::string & own) {
    return "<div class=x><div style='" + at + ";display:grid;grid-auto-rows:20px'>" + six + pos + own + "'></div></div></div>";
  };
  const auto block = [&](const std::string & own) {
    return "<div class=x><div style='" + at + "'>" + six + pos + own + "'></div></div></div>";
  };
  const std::pair<std::string, std::string> all[] = {
      {grid("top:0;grid-row:1"), "0,0 5x10"},
      {grid("bottom:0;grid-row:2/3"), "0,30 5x10"},
      {grid("bottom:0;grid-row:2"), ""}, // (down to the end of the grid)
      {grid("top:0;grid-row:3"), "0,40 5x10"},
      {grid("top:0;grid-row:5"), ""},
      {block("top:5px"), "0,5 5x10"},
      {block("bottom:85px"), "0,25 5x10"},
      {block("bottom:45px"), "0,65 5x10"},
      {block("bottom:5px"), ""},
      {"<div class=x><div style='" + at + "'>" + pos + "bottom:85px'></div>" + six + "</div></div>", "0,25 5x10"},
      {"<div class=x><div style='" + at + "'>" + pos + "bottom:5px'></div>" + six + "</div></div>", ""},
      {"<div class=x><div style='" + at + "'>" + pos + "top:anchor(--b top)'></div>" + six + "<p style='anchor-name:--b'>aa</p></div></div>", ""},
      {"<div class=x><div style='" + at + "'><p style='anchor-name:--b'>aa</p>" + six + pos + "top:anchor(--b bottom)'></div></div></div>", "0,20 5x10"},
  };
  for (const auto & k : all) {
    EXPECT_EQ(z(k.first + r + region("s", s + ";region-fragment:break")), k.second) << k.first;
    EXPECT_EQ(z(k.first + r + region("s", s + ";columns:1;region-fragment:break")), k.second) << k.first << " in a column";
  }
  // Where nothing goes on, the containing block ends there: as in a box of the same style.
  for (const auto & k : all) {
    const std::string style = "width:40px;height:40px;continue:discard";
    std::string plain = k.first;
    plain.replace(0, std::string("<div class=x>").size(), "<div style='" + style + "'>");
    EXPECT_EQ(z(k.first + region("r", style)), z(plain)) << k.first;
    for (int height = 20; height <= 60; height += 10) {
      const std::string got = z(k.first + columns(height, region("r", style)));
      if (got.find(" ! ") == std::string::npos) {
        EXPECT_EQ(got, z(columns(height, plain))) << k.first << ", columns of " << height;
      }
    }
  }
}

// A region that is a multi-column container shows what a container of the same style shows that has the same content, and passes on what its columns
// have no room for.
TEST(RegionLayout, MultiColumnRegions) {
  struct One {
    std::string style, first, second; // of the region, and what of the flow is in it and in the one after it
  };
  const std::string p2 = "<p>aa aa</p>";
  const One all[] = {
      // The last of its chain has everything: in the columns there are, balanced or not, or in more.
      {"height:60px", "aa aa aa", ""},
      {"height:60px;column-fill:auto", "aa aa aa aa", ""},
      {"height:40px", words(7), ""},
      {"height:40px;column-fill:auto", words(9), ""},
      {"", words(5), ""},
      {"column-fill:auto", words(5), ""},
      {"max-height:40px", words(3), ""},
      {"min-height:90px", words(3), ""},
      {"", p2 + "<p style='break-before:column'>aa aa aa</p>", ""},
      // Its columns are full, and the rest is in the next one.
      {"height:40px", words(4) + " ", words(3)},
      {"height:40px;column-fill:auto", words(4) + " ", words(3)},
      {"height:50px;padding:5px;border:1px solid", words(4) + " ", words(3)},
      {"max-height:40px", words(4) + " ", words(3)},
      {"height:40px", p2 + p2, p2},
      {"height:60px", p2 + "<p style='break-inside:avoid'>aa aa</p>", "<p style='break-inside:avoid'>aa aa</p>"},
      {"height:40px", "<p>aa</p><p style='break-before:column'>aa aa</p>", "<p style='break-before:column'>aa</p>"},
      // A break for regions ends it before that, and its columns are balanced.
      {"height:80px", "<p>aa aa aa aa</p>", "<p style='break-before:region'>aa</p>"},
      {"", "<p>aa aa aa</p>", "<p style='break-before:region'>aa</p>"},
  };
  for (const One & k : all) {
    const std::string style = "columns:2 40px;column-gap:10px;width:90px;" + k.style;
    for (const char * sheet : {"p{margin:0}", "p{margin:0} #r::before{content:'';display:block;height:20px}", "p{margin:0} #r::after{content:'';display:block;height:5px}"}) {
      const bool beside = std::string(sheet).find("#r") != std::string::npos;
      if (beside && !k.second.empty()) {
        continue; /* it holds less, below */
      }
      EXPECT_EQ(lines("<div class=x>" + k.first + k.second + "</div>" + region("r", style) + (k.second.empty() ? "" : region("s", "width:40px")), {"r"}, sheet),
          lines("<div id=r style='" + style + "'>" + k.first + "</div>" + (k.second.empty() ? "" : "<div style='width:40px'>" + k.second + "</div>"), {"r"}, sheet))
          << k.style << " " << k.first << " | " << k.second << " " << sheet;
    }
  }
}

// By hand: what stands beside the flow takes room of the first column and the last, and a region of columns may be anywhere in a chain.
TEST(RegionLayout, MultiColumnRegionsInAChain) {
  const std::string cols = "columns:2 40px;column-gap:10px;width:90px;height:40px";
  EXPECT_EQ(lines("<div class=x>" + words(6) + "</div>" + region("r", cols) + region("s", "width:40px"), {"r"}, "#r::before{content:'';display:block;height:20px}"),
      "0,20 50,0 50,20 0,40 0,60 0,80; r: 0,0 90x40");
  EXPECT_EQ(lines("<div class=x>" + words(6) + "</div>" + region("r", cols) + region("s", "width:40px"), {"r"}, "#r::after{content:'';display:block;height:20px}"),
      "0,0 0,20 50,0 0,40 0,60 0,80; r: 0,0 90x40");
  EXPECT_EQ(lines("<div class=x>" + words(7) + "</div>" + region("q", "width:40px;height:20px") + region("r", cols) + region("s", "width:40px"), {"r"}),
      "0,0 0,20 0,40 50,20 50,40 0,60 0,80; r: 0,20 90x40");
  // "is equivalent in rendering to" regions beside each other.
  EXPECT_EQ(lines("<div class=x>" + words(7) + "</div>" + region("r", cols) + region("s", "width:40px"), {}),
      lines("<div class=x>" + words(7) + "</div><div style='display:flex;column-gap:10px'>" + region("r", "width:40px;height:40px") + region("t", "width:40px;height:40px") + "</div>" +
              region("s", "width:40px"), {}));
}

// `continue: discard` on a region: what has no room in it is nowhere, whatever regions come after it.
TEST(RegionLayout, RegionsThatDiscard) {
  const std::string flow = "<div class=x>" + words(6) + "</div>";
  for (const std::string & style : {std::string("height:40px"), std::string("max-height:40px"), std::string("max-lines:2"),
           std::string("max-lines:2;max-height:100px"), std::string("height:100px"), std::string("columns:2 40px;column-gap:0;width:80px;height:40px")}) {
    const std::string own = "width:50px;continue:discard;" + style;
    EXPECT_EQ(lines(flow + region("r", own) + region("s", "width:40px"), {"r"}), lines("<div id=r style='" + own + "'>" + words(6) + "</div><div></div>", {"r"})) << style;
  }
  EXPECT_EQ(lines(flow + region("r", "width:50px;height:40px;continue:discard") + region("s", "width:40px"), {"r", "s"}), "0,0 0,20; r: 0,0 50x40; s: 0,40 40x0");
}

// The same where the regions are in columns, and have some.
TEST(RegionLayout, RestyledDividedRegionsAreLaidOutAsFreshOnes) {
  const std::string body = "<div id=a class=x>" + words(6) + "</div><div id=b class=x>" + words(5) + "</div><div id=c style='columns:6;column-gap:0;column-fill:auto;width:600px;height:50px'>" +
      region("r", "width:40px;height:70px") + region("s", "columns:2;column-gap:0;width:80px;height:40px") + region("t", "width:40px") + "</div>";
  const Page p(body, kBase);
  const RecycledContext cx(p, false);
  Page & live = const_cast<Page &>(p);
  const Laid before(cx, viewport(800, 600));
  const std::string styles[][2] = {{"#a", "height:10px"}, {"#c", "columns:6;column-gap:0;column-fill:auto;width:600px;height:70px"}, {"#r", "height:30px"}, {"#s", "width:80px;height:90px"},
      {"#b", "break-before:region"}, {"#t", "columns:2;width:80px;height:40px"}, {"#c", ""}, {"#a", ""}, {"#r", "columns:3;width:120px;height:20px"}, {"#c", "columns:2;height:40px"},
      {"#r", "width:40px;height:40px;continue:discard"}, {"#r", "display:none"}};
  for (const auto & s : styles) {
    const GLAY_Change change = {p.el(s[0].c_str()), GLAY_CHANGE_STYLE};
    ASSERT_EQ(gmark_tree_element_set_attribute(live.el(s[0].c_str()), nullptr, nullptr, "style", s[1].c_str(), s[1].size()), GMARK_TREE_OK);
    live.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    const Laid now(cx, viewport(800, 600));
    const RecycledContext other(p, false);
    const Laid anew(other, viewport(800, 600));
    ASSERT_EQ(now.result, GLAY_OK) << now.field;
    for (const char * id : {"a", "b", "c", "r", "s", "t"}) {
      EXPECT_EQ(of(p, now.r, id), of(p, anew.r, id)) << s[0] << " " << s[1] << " " << id;
    }
  }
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
void every_failure(const std::string & body, size_t regions, const std::string & want);

TEST(RegionLayout, EveryAllocationFailureIsReported) {
  every_failure("<div id=a class=x>aa aa<div id=q class=q style='break-before:region'></div></div><div class=y>aa</div>" +
          region("r", "width:40px;height:30px") + region("s", "") +
          "<ul style='margin:0;padding:0'><li id=g style='continue:fragments;width:40px;height:20px'>aa<br>aa</li></ul>",
      3, "0,0 40x30 0,30 800x40; 0,50 800x20; 0,30 800x40; 0,70 40x20 0,90 40x20");
}

// A box that spans the columns a later region of a flow is divided in: what comes next in those is not looked for in the flow, whose place in
// the tree is the first region's.
TEST(RegionLayout, ABoxThatSpansTheColumnsAroundADividedRegion) {
  const std::string body = "<div class=x>" + words(6) + "</div>" + region("r", "width:40px;height:20px") + "<div id=c style='columns:2;column-gap:0;width:80px;height:200px'>" +
      region("s", "width:40px") + "<p id=k style='column-span:all;height:10px'></p><p id=e style='height:20px'></p></div>";
  EXPECT_EQ(places(body, {"r", "s", "k", "e"}, "p{margin:0}"), "r: 0,0 40x20; s: 0,20 40x60 40,20 40x40; k: 0,80 80x10; e: 0,90 40x10 40,90 40x10");
}

// What of a flow spans the columns of a region is refused by name, and laid out as if it did not. In a region without columns, or in a
// formatting context of its own, it spans nothing.
TEST(RegionLayout, ABoxThatSpansTheColumnsOfARegionIsRefused) {
  const std::string flow = "<div class=x><p id=a>aa</p><p id=s style='column-span:all'>aa</p><p id=b>aa</p></div>";
  const std::string two = "columns:2;column-gap:0;column-fill:auto;width:80px;height:40px", no = " ! column-span in a region with columns (7.Z2b)";
  EXPECT_EQ(places(flow + region("r", two), {"a", "s", "b"}, "p{margin:0}"), "a: 0,0 40x20; s: 0,20 40x20; b: 40,0 40x20" + no);
  EXPECT_EQ(places(flow + region("r", "columns:2;column-gap:0;width:80px"), {"a", "s", "b"}, "p{margin:0}"), "a: 0,0 40x20; s: 0,20 40x20; b: 40,0 40x20" + no);
  EXPECT_EQ(places(flow + region("r", "width:80px"), {"a", "s", "b"}, "p{margin:0}"), "a: 0,0 80x20; s: 0,20 80x20; b: 0,40 80x20");
  // So are rows of columns, which its columns are laid out without; `column-height` alone makes a region one with columns.
  const std::string plain = "<div class=x><p id=a>aa</p></div>";
  EXPECT_EQ(places(plain + region("r", two + ";column-height:20px"), {"a"}, "p{margin:0}"), "a: 0,0 40x20 ! column-height or column-wrap in a region (7.Z2b)");
  EXPECT_EQ(places(plain + region("r", two + ";column-wrap:wrap"), {"a"}, "p{margin:0}"), "a: 0,0 40x20 ! column-height or column-wrap in a region (7.Z2b)");
  EXPECT_EQ(places(plain + region("r", "width:80px;column-height:20px"), {"a"}, "p{margin:0}"), "a: 0,0 80x20 ! column-height or column-wrap in a region (7.Z2b)");
  // Only the region it is in refuses it, not one whose columns it comes after; and it does not reach the columns around a region.
  const std::string three = "<div class=x><p id=a>aa</p><p id=c>aa</p><p id=s style='column-span:all'>aa</p><p id=b>aa</p></div>";
  const std::string full = region("r", "columns:2;column-gap:0;column-fill:auto;width:80px;height:20px");
  EXPECT_EQ(places(three + full + region("q", "width:80px"), {"a", "c", "s", "b"}, "p{margin:0}"), "a: 0,0 40x20; c: 40,0 40x20; s: 0,20 80x20; b: 0,40 80x20");
  EXPECT_EQ(places(three + full + region("q", two), {"a", "c", "s", "b"}, "p{margin:0}"), "a: 0,0 40x20; c: 40,0 40x20; s: 0,20 40x20; b: 0,40 40x20" + no);
  EXPECT_EQ(places(flow + "<div style='columns:2;column-gap:0;column-fill:auto;width:80px;height:40px'>" + region("r", "") + "</div>", {"a", "s", "b"}, "p{margin:0}"),
      "a: 0,0 40x20; s: 0,20 40x20; b: 40,0 40x20");
  EXPECT_EQ(places("<div class=x><div style='display:flow-root'><p id=a>aa</p><p id=s style='column-span:all'>aa</p><p id=b>aa</p></div></div>" + region("r", two), {"a", "s", "b"}, "p{margin:0}"),
      "a: 0,0 40x20; s: 0,20 40x20; b: 40,0 40x20");
}

// A region that goes on in the next column holds what is of a flow elsewhere: what spans the columns after it ends the row there all the same.
TEST(RegionLayout, ABoxThatSpansTheColumnsComesAfterADividedRegion) {
  const std::string inner = "<div style='columns:2;column-gap:0;column-fill:auto'>" + region("r", "") +
      "<div id=s style='column-span:all;height:10px'></div></div>";
  EXPECT_EQ(places("<div class=x><p id=a>aa aa aa aa aa aa</p></div>" + columns(40, inner), {"a", "s"}, "p{margin:0;width:20px}"),
      "a: 0,0 20x40 30,0 20x40 60,0 20x20 90,0 20x20; s: 60,20 60x10");
}

// The same of a region that a column divides, and of one that has columns.
TEST(RegionLayout, EveryAllocationFailureIsReportedOfDividedRegions) {
  every_failure("<div id=a class=x><p>aa aa</p><p id=q>aa aa aa</p></div>" + columns(50, region("r", "width:40px;height:70px") + region("s", "width:40px")), 2,
      "0,0 40x50 60,0 40x20 60,20 40x30 120,0 40x20; 60,0 40x20 60,20 40x30 120,0 40x20; 60,20 40x30 120,0 40x20");
  every_failure("<div id=a class=x><p>aa aa</p><p id=q>aa aa aa</p></div>" + region("r", "columns:2 40px;column-gap:0;width:80px;height:20px") + region("s", "width:40px"), 2,
      "0,0 40x20 40,0 40x20 0,20 40x60; 0,20 40x60; 0,20 40x60");
}

void every_failure(const std::string & body, size_t regions, const std::string & want) {
  const Page p(body, kBase + " p{margin:0}");
  const bool boxes = body.find("id=g") != std::string::npos;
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
    const std::string got = of(p, res, "a") + "; " + of(p, res, "q") + "; " + of(p, res, "s") + (boxes ? "; " + of(p, res, "g") : "");
    whole = k < 0 ? got : whole;
    EXPECT_EQ(got, whole) << k;
    size_t n = 0;
    glay_context_regions(c, &n);
    EXPECT_EQ(n, regions) << k;
    glay_layout_result_unref(res);
    glay_context_destroy(c);
    EXPECT_EQ(budget.live, 0) << k;
    if (k >= 0 && !failed) {
      break;
    }
  }
  EXPECT_EQ(whole, want);
  EXPECT_GT(failures, 200);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
