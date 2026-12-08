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

// Containment (design.md §12, step 3.6): what `contain` and `content-visibility` do to layout (CSS Containment 2) and the
// size `contain-intrinsic-*` gives a size-contained box (CSS Sizing 4, 5.2). Text is set in Ahem (every glyph a 1em
// square), so every expected length is worked by hand.

#include "test_helpers.h"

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

const std::string kBase = "body{font:20px/1 Ahem} .k{width:100px;height:50px}";

} // namespace

// ---- size containment (3.2) ----

// Sized as if it had no content but its contain-intrinsic size, in both axes (`size`) or the inline axis alone
// (`inline-size`); its children are laid out all the same, and overflow it.
TEST(Contain, SizeContainmentSizesAsIfEmpty) {
  Page p("<div id=a><div id=a1 class=k></div></div><div id=b><div class=k></div></div><div id=c><div class=k></div></div>"
         "<div id=d><div class=k></div></div><div id=e><div class=k></div></div>",
      kBase + "#a{contain:size} #b{contain:size;contain-intrinsic-height:40px} #c{contain:size;contain-intrinsic-size:70px 30px;"
              "width:max-content} #d{contain:inline-size;width:fit-content} #e{contain:size;min-height:10px;padding:3px;width:max-content}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  EXPECT_EQ(W(a), 1280);
  EXPECT_EQ(H(a), 0);
  EXPECT_EQ(H(l.find(p.el("#a1"))), 50); // laid out, overflowing
  EXPECT_EQ(H(l.find(p.el("#b"))), 40);
  EXPECT_EQ(W(l.find(p.el("#c"))), 70);
  EXPECT_EQ(H(l.find(p.el("#c"))), 30);
  EXPECT_EQ(W(l.find(p.el("#d"))), 0);
  EXPECT_EQ(H(l.find(p.el("#d"))), 50); // its block axis is not contained
  EXPECT_EQ(W(l.find(p.el("#e"))), 6);
  EXPECT_EQ(H(l.find(p.el("#e"))), 16);
  // The overflow is still the box's, and its ancestors': a1 reaches 50px below a's top.
  GLAY_LogicalRect o = glay_fragment_overflow(a);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 50);
}

// Size containment makes no formatting context: the first child's block-start margin collapses through the box's, but
// with the box's content standing as its contain-intrinsic size, the last child's block-end margin is inside it.
TEST(Contain, SizeContainmentAndMarginCollapsing) {
  Page p("<div id=s style='height:5px'></div><div id=a><div id=a1 style='margin-top:10px;height:20px'></div></div>"
         "<div id=t style='height:5px'></div><div id=b><div style='margin-bottom:15px;height:5px'></div></div><div id=u></div>",
      kBase + "#a{contain:size} #b{contain:size;contain-intrinsic-height:20px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.y(p.el("#a")), 15);
  EXPECT_EQ(l.y(p.el("#a1")), 15);
  EXPECT_EQ(l.y(p.el("#t")), 15);
  EXPECT_EQ(l.y(p.el("#b")), 20);
  EXPECT_EQ(l.y(p.el("#u")), 40);
}

// ---- layout, paint and style containment (3.1, 3.3, 3.4) ----

// An empty size-contained box is as tall as its contain-intrinsic height, so its margins do not collapse through it, as
// they would through an empty box; with no contain-intrinsic height it is empty, and they do (CSS Sizing 4, 5.2: as if
// it held a single in-flow child of that size).
TEST(Contain, AnEmptySizeContainedBoxDoesNotCollapseThrough) {
  Page p("<div id=s style='height:5px'></div><div id=a></div><div id=t style='height:5px'></div><div id=b></div>"
         "<div id=u style='height:5px'></div>",
      kBase + " #a,#b{margin:10px 0;contain:size} #a{contain-intrinsic-height:30px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.y(p.el("#a")), 15);
  EXPECT_EQ(H(l.find(p.el("#a"))), 30);
  EXPECT_EQ(l.y(p.el("#t")), 55);
  EXPECT_EQ(H(l.find(p.el("#b"))), 0);
  EXPECT_EQ(l.y(p.el("#u")), 70); // #b's margins collapse through it into one 10px margin
}

// Layout and paint containment make an independent formatting context; style containment does not.
TEST(Contain, LayoutAndPaintContainmentAreIndependent) {
  Page p("<div id=a><div id=a1 class=m></div></div><div id=b><div id=b1 class=m></div></div><div id=c><div id=c1 class=m></div></div>",
      kBase + ".m{height:20px;margin:10px 0} #a{contain:layout} #b{contain:paint} #c{contain:style}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(l.y(p.el("#a")), 0);
  EXPECT_EQ(l.y(p.el("#a1")), 10);
  EXPECT_EQ(H(l.find(p.el("#a"))), 40);
  EXPECT_EQ(l.y(p.el("#b")), 40);
  EXPECT_EQ(H(l.find(p.el("#b"))), 40);
  EXPECT_EQ(l.y(p.el("#c")), 90); // its child's margin collapses through its top
  EXPECT_EQ(H(l.find(p.el("#c"))), 20);
}

// Paint containment clips as `overflow: clip` does, so the box's overflow stops at its overflow clip edge; it is no
// scroll container.
TEST(Contain, PaintContainmentClips) {
  Page p("<div id=a><div class=big></div></div><div id=b><div class=big></div></div>",
      kBase + ".big{width:300px;height:200px} #a,#b{width:50px;height:20px;contain:paint} #b{overflow-clip-margin:10px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"));
  GLAY_LogicalRect o = glay_fragment_overflow(a);
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 50);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 20);
  ASSERT_NE(glay_fragment_scroll(a), nullptr);
  EXPECT_FALSE(glay_fragment_scroll(a)->scroll_container);
  EXPECT_EQ(glay_fragment_scroll(a)->inline_axis, GLAY_OVERFLOW_CLIP);
  o = glay_fragment_overflow(l.find(p.el("#b")));
  EXPECT_EQ(glay_unit_to_px(o.size.inline_size), 60);
  EXPECT_EQ(glay_unit_to_px(o.size.block_size), 30);
  EXPECT_EQ(glay_unit_to_px(o.offset.inline_offset), 0); // the clip edge grows outwards on the end sides only here
}

// A layout-contained box has no baseline: as an inline-block it sits on its bottom margin edge. A size-contained one
// keeps its content's.
TEST(Contain, LayoutContainmentHasNoBaseline) {
  Page p("<div id=a class=ib>X</div><div id=b class=ib>X</div><div id=c class=ib>X</div>",
      kBase + ".ib{display:inline-block} #b{contain:layout} #c{contain:size;contain-intrinsic-height:40px}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  GLAY_Baselines a = glay_fragment_baselines(l.find(p.el("#a")));
  GLAY_Baselines b = glay_fragment_baselines(l.find(p.el("#b")));
  GLAY_Baselines c = glay_fragment_baselines(l.find(p.el("#c")));
  EXPECT_TRUE(a.has_first);
  EXPECT_FALSE(b.has_first);
  EXPECT_FALSE(b.has_last);
  EXPECT_TRUE(c.has_first);
}

// Style containment scopes counter-increment and counter-set to the subtree, where they create a new counter: the
// counter outside goes on as if the contained element were not there. Ahem makes the text's length its width.
TEST(Contain, StyleContainmentScopesCounters) {
  Page p("<div id=w><div><span id=a class=i></span></div><div id=c><span id=b class=i></span><span id=b2 class=i></span></div>"
         "<div><span id=d class=i></span></div><div id=e><span id=f class=i></span></div><div><span id=g class=i></span></div></div>",
      kBase + "#w{counter-reset:n 9} .i::before{content:counter(n);counter-increment:n} #c{contain:style} "
              "#e{contain:style;counter-increment:n 5}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // a: 10; b and b2: a new counter each, 1; d: 11; f: e's own new counter, 5, then 6; g: 12.
  const char * ids[] = {"#a", "#b", "#b2", "#d", "#f", "#g"};
  const double want[] = {40, 20, 20, 40, 20, 40};
  for (int i = 0; i < 6; i++) {
    EXPECT_EQ(W(l.find(p.el(ids[i]))), want[i]) << ids[i];
  }
}

// ---- content-visibility (4) ----

// `hidden` skips the box's contents: its children, its ::before and ::after, and a list item's ::marker generate no
// boxes, and it is sized by its contain-intrinsic size alone.
TEST(Contain, ContentVisibilityHiddenSkipsTheContents) {
  Page p("<div id=a><div class=k></div>X</div><div id=b><div class=k></div></div><ul><li id=c>X</li></ul><div id=d></div>",
      kBase + "#a,#b,#c,#d{content-visibility:hidden} #b{contain-intrinsic-size:80px 40px;width:max-content} "
              "#d::before{content:'XX';display:block}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const char * ids[] = {"#a", "#b", "#c", "#d"};
  for (const char * id : ids) {
    const GLAY_Fragment * f = l.find(p.el(id));
    ASSERT_NE(f, nullptr) << id;
    EXPECT_EQ(glay_fragment_child_count(f), 0u) << id;
  }
  EXPECT_EQ(H(l.find(p.el("#a"))), 0);
  EXPECT_EQ(W(l.find(p.el("#b"))), 80);
  EXPECT_EQ(H(l.find(p.el("#b"))), 40);
  EXPECT_EQ(l.find(p.el("#c"), nullptr, nullptr, GLAY_PSEUDO_MARKER), nullptr);
  EXPECT_EQ(l.find(p.el("#d"), nullptr, nullptr, GLAY_PSEUDO_BEFORE), nullptr);
}

// ---- propagation from the body (3) ----

// Containment on the html element or the body stops the body's overflow and writing mode propagating: the body is a
// scroll container of its own, and the viewport takes the root's.
TEST(Contain, ContainmentStopsTheBodysPropagation) {
  {
    Page p("<div id=a style='height:400px'></div>", kBase + "html,body{margin:0} body{contain:paint;overflow:scroll;height:200px}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    const GLAY_FragmentScroll * s = glay_fragment_scroll(l.find(p.el("body")));
    ASSERT_NE(s, nullptr);
    EXPECT_TRUE(s->scroll_container);
    EXPECT_EQ(glay_fragment_scroll(l.icb())->block_axis, GLAY_OVERFLOW_AUTO);
    EXPECT_EQ(W(l.icb()), 1280);
  }
  {
    Page p("<div id=a style='width:100px;height:40px'></div>", kBase + "html{contain:layout} body{writing-mode:vertical-rl}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(glay_fragment_flow(l.icb())->writing_mode, GMARK_CSS_WRITING_MODE_HORIZONTAL_TB);
  }
  {
    // Without it, both propagate.
    Page p("<div id=a style='width:100px;height:40px'></div>", kBase + "body{writing-mode:vertical-rl}");
    Context cx(p);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(glay_fragment_flow(l.icb())->writing_mode, GMARK_CSS_WRITING_MODE_VERTICAL_RL);
  }
}

// A change of `contain` or `content-visibility` changes what box generation made: it rebuilds, and the layout is the one
// from scratch.
TEST(Contain, RestylingContainmentEqualsScratch) {
  Page live("<div id=a><div id=a1 class=k></div></div>", kBase + ".h{content-visibility:hidden} .l{contain:layout}");
  Context cx(live);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(H(l.find(live.el("#a"))), 50);
  }
  GMARK_Tree_Node * a = live.el("#a");
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "h", 1), GMARK_TREE_OK);
  GLAY_Change ch{a, GLAY_CHANGE_STYLE};
  live.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(H(l.find(live.el("#a"))), 0);
    EXPECT_EQ(l.find(live.el("#a1")), nullptr);
  }
  ASSERT_EQ(gmark_tree_element_set_attribute(a, nullptr, nullptr, "class", "l", 1), GMARK_TREE_OK);
  live.sync();
  ASSERT_EQ(glay_context_changed(cx.c, &ch, 1, nullptr), GLAY_OK);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  EXPECT_EQ(H(l.find(live.el("#a"))), 50);
  EXPECT_NE(l.find(live.el("#a1")), nullptr);
}

// ---- what is refused ----

TEST(Contain, WhatIsRefusedIsNamed) {
  struct Case {
    const char * body;
    const char * sheet;
    const char * feature; // the first refusal, or none
  };
  const Case cases[] = {
      {"<div id=a>X</div>", "#a{contain:strict}", nullptr},
      {"<div id=a>X</div>", "#a{content-visibility:auto}", "content-visibility: auto (3.9)"},
      {"<div id=a>X</div>", "#a{contain:size;contain-intrinsic-height:auto 10px}",
          "contain-intrinsic-height: auto (a last remembered size) (3.9)"},
      // A last remembered size is asked for only where size containment applies.
      {"<div id=a>X</div>", "#a{contain-intrinsic-height:auto 10px}", nullptr},
      {"<div id=a>X</div>", "#a::before{content:'X';contain:style}", "contain: style on a ::before or ::after (3.9)"},
      {"<div id=a>X</div>", "#a::after{content:'X';display:block;content-visibility:hidden}",
          "content-visibility: hidden on a ::before or ::after (3.9)"},
      {"<div id=a><span id=b>X</span></div>", "#a{counter-reset:n} #b{contain:style} #b::before{content:counter(n)}",
          "contain: style: counter() or counters() reading a counter from outside the style-contained element (3.9)"},
      {"<div id=a><span id=b>X</span></div>", "#b{contain:style} #b::before{content:counter(n)}", nullptr},
      {"<div id=a><q>X</q></div>", "#a{contain:style;quotes:'<' '>'}",
          "contain: style: a quotation mark inside a style-contained element (3.9)"},
      {"<div id=a><q>X</q></div>", "#a{contain:layout paint size;quotes:'<' '>'}", nullptr},
  };
  for (const Case & k : cases) {
    Page p(k.body, kBase + k.sheet);
    Context cx(p, false);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    if (k.feature) {
      ASSERT_FALSE(cx.refused.features.empty()) << k.sheet;
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.sheet;
    } else {
      EXPECT_TRUE(cx.refused.features.empty()) << k.sheet << ": " << cx.refused.features[0];
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
