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

// Layout in a fixed containing block (design.md §12, "A root in a fixed containing block"): a styled subtree laid out
// as the content of an SVG foreignObject is, in its positioning rectangle. The corpus compares the same against both
// pinned browsers (the `foreign-object-*` cases).

#include "../test_helpers.h"

#include <map>
#include <memory>

namespace {

const char * const kBase = "body{font:10px/10px Ahem}svg{display:block}";

// A page holding one `#fo` foreignObject, and the adapter whose tree is its subtree.
struct Embedded {
  Page page;
  GLAY_MarkupTree * adapter = nullptr;

  Embedded(const std::string & content, const std::string & sheet = "", const std::string & fo = "")
      : page("<svg width=900 height=700><foreignObject id=fo x=0 y=0 width=200 height=100 " + fo + ">" + content +
              "</foreignObject></svg>",
            std::string(kBase) + sheet) {
    GLAY_MarkupTreeOptions o = glay_markup_tree_options_default();
    o.document = page.doc;
    o.tree = page.markup;
    o.root = page.el("foreignObject");
    o.registry = registry();
    EXPECT_EQ(glay_markup_tree_create(&o, &adapter, nullptr), GLAY_OK);
    page.tree = glay_markup_tree_interface(adapter);
  }
  ~Embedded() {
    glay_markup_tree_destroy(adapter);
  }
};

// The fragments of each node, with their physical border boxes relative to the containing block.
struct Boxes {
  std::map<const void *, std::vector<Rect>> boxes;
  std::map<const void *, const GLAY_Fragment *> fragments;
  Rect containing{0, 0, 0, 0};
  GLAY_LayoutResult * result = nullptr;

  ~Boxes() {
    glay_layout_result_unref(result);
  }
  Rect at(const void * node) const {
    auto it = boxes.find(node);
    return it == boxes.end() || it->second.empty() ? Rect{-1, -1, -1, -1} : it->second[0];
  }
  void walk(const GLAY_Fragment * f, int32_t x, int32_t y) {
    const GLAY_Box * b = glay_fragment_box(f);
    const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
    GLAY_LogicalSize size = glay_fragment_size(f);
    bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
    int32_t w = glay_unit_to_raw(horizontal ? size.inline_size : size.block_size);
    int32_t h = glay_unit_to_raw(horizontal ? size.block_size : size.inline_size);
    if (b && glay_box_node(b) && !glay_box_anonymous(b)) {
      boxes[glay_box_node(b)].push_back(Rect{x, y, w, h});
      fragments[glay_box_node(b)] = f;
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      const GLAY_Fragment * k = glay_fragment_child(f, i);
      GLAY_LogicalRect r;
      GLAY_PhysicalRect p;
      bool clamped = false;
      r.offset = glay_fragment_child_offset(f, i);
      r.size = glay_fragment_size_in(k, flow);
      EXPECT_EQ(glay_logical_to_physical(flow, glay_unit_from_raw(w, &clamped), glay_unit_from_raw(h, &clamped), &r, &p,
                    &clamped),
          GLAY_OK);
      walk(k, x + glay_unit_to_raw(p.x), y + glay_unit_to_raw(p.y));
    }
  }
  void of(GLAY_LayoutResult * res) {
    result = res;
    const GLAY_Fragment * f = glay_layout_result_fragment(res);
    walk(f, 0, 0);
    const GMARK_CSS_Flow * flow = glay_fragment_flow(f);
    GLAY_LogicalSize size = glay_fragment_size(f);
    bool horizontal = gmark_css_flow_axis(flow, true) == GMARK_CSS_AXIS_HORIZONTAL;
    containing = Rect{0, 0, glay_unit_to_raw(horizontal ? size.inline_size : size.block_size),
        glay_unit_to_raw(horizontal ? size.block_size : size.inline_size)};
  }
};

void lay(Boxes & out, Context & cx, double w = 200, double h = 100, const GLAY_Environment & env = viewport()) {
  GLAY_ContainingBlock block = {U(w), U(h)};
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  ASSERT_EQ(glay_context_layout_embedded(cx.c, &block, &env, &res, &e), GLAY_OK) << e.message << " " << (e.field ? e.field : "");
  out.of(res);
}

} // namespace

// The root is the rectangle; its content starts at it, percentages resolve against it, a child's margin does not collapse
// out of it, and content past it overflows it without moving it.
TEST(Embedded, TheRectangleIsTheContainingBlock) {
  Embedded p("<div id=a style='margin-top:20px;width:50%;height:25%'></div><div id=b style='width:300px;height:200px'></div>");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.containing, R(0, 0, 200, 100));
  EXPECT_EQ(l.at(p.page.el("foreignObject")), R(0, 0, 200, 100));
  EXPECT_EQ(l.at(p.page.el("#a")), R(0, 20, 100, 25));
  EXPECT_EQ(l.at(p.page.el("#b")), R(0, 45, 300, 200));
  const GLAY_Fragment * root = glay_layout_result_fragment(l.result);
  GLAY_LogicalRect over = glay_fragment_overflow(root);
  EXPECT_EQ(glay_unit_to_raw(over.size.inline_size), px(300));
  EXPECT_EQ(glay_unit_to_raw(over.size.block_size), px(245));
  EXPECT_EQ(glay_fragment_scroll(root), nullptr) << "the containing block is no scroll container";
  EXPECT_FALSE(glay_fragment_clamped(root));
}

// The root's own box model, sizes, position, float and transforms place nothing: the rectangle does. They are not refused
// in the strict form either.
TEST(Embedded, TheRootsOwnPlacementAndBoxModelHaveNoEffect) {
  Embedded p("<div id=a style='width:50%;height:10px'></div>",
      "foreignObject{margin:11px;border:3px solid;padding:7px;width:900px;height:900px;min-width:300px;max-height:10px;"
      "box-sizing:border-box;position:relative;left:30px;top:40px;float:right;clear:both;transform:scale(3);translate:5px 5px;"
      "aspect-ratio:2/1}");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.page.el("foreignObject")), R(0, 0, 200, 100));
  EXPECT_EQ(l.at(p.page.el("#a")), R(0, 0, 100, 10));
  EXPECT_EQ(glay_fragment_transform(l.fragments[p.page.el("foreignObject")]), nullptr);
}

// Whatever its computed display, the root is a block container; `none` and `contents` make no box.
TEST(Embedded, TheRootIsABlockContainerWhateverItsDisplay) {
  for (const char * display : {"inline", "block", "inline-block", "table", "flex", "grid", "list-item", "table-cell"}) {
    Embedded p("<div id=a style='margin-top:5px;height:10px'></div>", std::string("foreignObject{display:") + display + "}");
    Context cx(p.page);
    Boxes l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.at(p.page.el("foreignObject")), R(0, 0, 200, 100)) << display;
    // Independent: the margin stays inside.
    EXPECT_EQ(l.at(p.page.el("#a")), R(0, 5, 200, 10)) << display;
  }
  for (const char * display : {"none", "contents"}) {
    Embedded p("<div id=a></div>", std::string("foreignObject{display:") + display + "}");
    Context cx(p.page);
    Boxes l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
    EXPECT_EQ(l.containing, R(0, 0, 200, 100)) << display;
    EXPECT_TRUE(l.boxes.empty()) << display;
  }
}

// The root's writing mode and direction are the containing block's: a vertical root stacks its children from the right.
TEST(Embedded, TheRootsWritingModeIsTheContainingBlocks) {
  Embedded p("<div id=a style='block-size:30px'></div>", "foreignObject{writing-mode:vertical-rl}");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.containing, R(0, 0, 200, 100));
  EXPECT_EQ(l.at(p.page.el("#a")), R(170, 0, 30, 100));
}

// Inherited properties come from the element's ancestors as the cascade has them, and SVG-only ones change nothing.
TEST(Embedded, InheritsFromItsAncestorsAndSvgPropertiesChangeNoGeometry) {
  Embedded p("<div id=a><span id=s>XX</span></div>",
      "svg{font-size:20px;line-height:30px;letter-spacing:5px;fill:red;stroke-width:9px;text-anchor:end;vector-effect:non-scaling-stroke}");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.page.el("#a")), R(0, 0, 200, 30));
  EXPECT_EQ(l.at(p.page.el("#s")), R(0, 5, 50, 20));
}

// Viewport units are the environment's viewport, not the rectangle (SVG 2 does not say; both pinned browsers).
TEST(Embedded, ViewportUnitsAreTheViewports) {
  Embedded p("<div id=a style='width:10vw;height:10vh'></div>");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.page.el("#a")), R(0, 0, 128, 80));
}

// `overflow` on the root is its own: a scrollbar shows inside the rectangle, and no viewport takes it.
TEST(Embedded, OverflowOnTheRootClipsInsideTheRectangle) {
  Embedded p("<div id=a style='height:400px'></div>", "foreignObject{overflow:scroll}");
  Context cx(p.page);
  Boxes l;
  GLAY_Environment env = viewport();
  env.scrollbar_thickness = U(15);
  env.scrollbar_thin_thickness = U(10);
  ASSERT_NO_FATAL_FAILURE(lay(l, cx, 200, 100, env));
  EXPECT_EQ(l.at(p.page.el("#a")), R(0, 0, 185, 400));
  const GLAY_FragmentScroll * s = glay_fragment_scroll(l.fragments[p.page.el("foreignObject")]);
  ASSERT_NE(s, nullptr);
  EXPECT_TRUE(s->scroll_container);
  EXPECT_EQ(glay_unit_to_raw(s->scrollport.size.inline_size), px(185));
  EXPECT_EQ(glay_unit_to_raw(s->scrollport.size.block_size), px(85));
}

// Another size of the rectangle lays the same boxes out again, as a layout from scratch does; a cached answer of the old
// size is not reused.
TEST(Embedded, ASizeChangeLaysOutAgainWithoutNewBoxes) {
  const std::string content =
      "<div id=a style='width:50%;height:50%'></div><div id=b>XXXX XXXX XXXX XXXX XXXX XXXX</div><div id=c style='height:100%'></div>";
  Embedded p(content, "foreignObject{overflow:auto}");
  Context cx(p.page);
  const double sizes[][2] = {{200, 100}, {200, 80}, {300, 80}, {50, 400}, {200, 100}, {0, 0}};
  uint64_t builds = 0;
  for (auto & s : sizes) {
    Boxes l, fresh;
    Context scratch(p.page);
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, s[0], s[1]));
    ASSERT_NO_FATAL_FAILURE(lay(fresh, scratch, s[0], s[1]));
    EXPECT_EQ(l.containing, R(0, 0, s[0], s[1]));
    EXPECT_EQ(l.boxes.size(), fresh.boxes.size());
    for (auto & kv : fresh.boxes) {
      EXPECT_EQ(l.at(kv.first), kv.second[0]) << s[0] << "x" << s[1];
    }
    if (!builds) {
      builds = glay_context_stats(cx.c).box_builds;
    }
  }
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, builds) << "the boxes are kept across sizes";
  // The same size again is the cached answer.
  Boxes again;
  uint64_t layouts = glay_context_stats(cx.c).layouts;
  ASSERT_NO_FATAL_FAILURE(lay(again, cx, 0, 0));
  EXPECT_EQ(glay_context_stats(cx.c).layouts, layouts);
}

// The same context can lay its tree out in the viewport and in a rectangle: each call generates that call's boxes. A
// document element laid out in a rectangle takes no margin of its own and passes no writing mode or overflow up.
TEST(Embedded, TheViewportAndARectangleAreDifferentBoxTrees) {
  Page p("<div id=a style='width:50%;height:10px'></div>", std::string(kBase) + "html{margin:5px}body{margin:0}");
  Context cx(p);
  auto document = [&](Boxes & l) {
    GLAY_Environment env = viewport(1000, 600);
    GLAY_LayoutResult * res = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK);
    l.of(res);
  };
  Boxes first, embedded, again;
  ASSERT_NO_FATAL_FAILURE(document(first));
  EXPECT_EQ(first.at(p.el("#a")), R(5, 5, 495, 10));
  ASSERT_NO_FATAL_FAILURE(lay(embedded, cx));
  EXPECT_EQ(embedded.at(p.el("#a")), R(0, 0, 100, 10));
  EXPECT_EQ(embedded.at(p.el("html")), R(0, 0, 200, 100));
  ASSERT_NO_FATAL_FAILURE(document(again));
  EXPECT_EQ(again.at(p.el("#a")), R(5, 5, 495, 10));
  EXPECT_EQ(glay_context_stats(cx.c).box_builds, 3u);
}

// The rectangle is the containing block of the positioned boxes inside, fixed ones too, which are not the viewport's.
TEST(Embedded, TheRectangleContainsPositionedBoxes) {
  Embedded p("<div id=a style='position:absolute;right:0;bottom:0;width:10px;height:10px'></div>"
             "<div id=f style='position:fixed;left:0;bottom:0;width:10px;height:10px'></div>");
  Context cx(p.page);
  Boxes l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.page.el("#a")), R(190, 90, 10, 10));
  EXPECT_EQ(l.at(p.page.el("#f")), R(0, 90, 10, 10));
  const GLAY_Fragment * f = glay_layout_result_fragment(l.result);
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    EXPECT_FALSE(glay_fragment_child_fixed(f, i));
  }
}

TEST(Embedded, RejectsBadArguments) {
  Embedded p("<div></div>");
  Context cx(p.page);
  GLAY_Environment env = viewport();
  GLAY_ContainingBlock block = {U(10), U(10)};
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout_embedded(nullptr, &block, &env, &res, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_layout_embedded(cx.c, nullptr, &env, &res, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "block");
  EXPECT_EQ(glay_context_layout_embedded(cx.c, &block, nullptr, &res, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(glay_context_layout_embedded(cx.c, &block, &env, nullptr, &e), GLAY_ERR_INVALID);
  block.width = U(-1);
  EXPECT_EQ(glay_context_layout_embedded(cx.c, &block, &env, &res, &e), GLAY_ERR_INVALID);
  block.width = U(10);
  block.height = U(-1);
  EXPECT_EQ(glay_context_layout_embedded(cx.c, &block, &env, &res, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(res, nullptr);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
