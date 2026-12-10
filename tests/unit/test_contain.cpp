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
#include <utility>
#include <vector>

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

void lay(Context & cx, Laid & out, const GLAY_ViewSource * view = nullptr, uint64_t version = 1) {
  GLAY_Error err{};
  GLAY_Environment e = viewport();
  e.version = version;
  e.scrollbar_thickness = U(15);
  e.scrollbar_thin_thickness = U(10);
  e.view = view;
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
         "<div id=d><div class=k></div></div><div id=e><div class=k></div></div><div id=f><div class=k></div></div>",
      kBase + "#a{contain:size} #b{contain:size;contain-intrinsic-height:40px} #c{contain:size;contain-intrinsic-size:70px 30px;"
              "width:max-content} #d{contain:inline-size;width:fit-content} #e{contain:size;min-height:10px;padding:3px;width:max-content}"
              " #f{contain:size;contain-intrinsic-height:40px;zoom:2}");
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
  EXPECT_EQ(H(l.find(p.el("#f"))), 80); // a length, multiplied by the effective zoom (CSS Viewport 1)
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
// counter outside goes on as if the subtree were not there. The contained element itself is outside its subtree, so
// its own counter-increment acts on the counter outside (CSS Containment 2, 3.4). Ahem makes the text's length its width.
TEST(Contain, StyleContainmentScopesCounters) {
  Page p("<div id=w><div><span id=a class=i></span></div><div id=c><span id=b class=i></span><span id=b2 class=i></span></div>"
         "<div><span id=d class=i></span></div><div id=e><span id=f class=i></span></div><div><span id=g class=i></span></div></div>",
      kBase + "#w{counter-reset:n 9} .i::before{content:counter(n);counter-increment:n} #c{contain:style} "
              "#e{contain:style;counter-increment:n 95}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  // a: 10; b and b2: a new counter each, 1; d: 11; e's own increment takes the outer counter to 106; f: a new counter
  // inside e, 1; g: 107.
  const char * ids[] = {"#a", "#b", "#b2", "#d", "#f", "#g"};
  const double want[] = {40, 20, 20, 40, 20, 60};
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

// A ::before or ::after that skips its contents (CSS Containment 2, 4: its contents are its generated content and its
// ::marker) is a box of its contain-intrinsic size with none of them; its counter properties are its own, and act.
TEST(Contain, APseudoElementSkipsItsGeneratedContent) {
  Page p("<div id=a></div><div id=b></div><div id=c></div>",
      kBase + "body{counter-reset:n} #a::before{content:'XXX';display:block;content-visibility:hidden;"
              "contain-intrinsic-size:30px 7px;width:max-content;counter-increment:n 5}"
              " #b::after{content:'XX';display:inline-block;content-visibility:hidden;contain-intrinsic-width:15px}"
              " #c::before{content:counter(n)}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"), nullptr, nullptr, GLAY_PSEUDO_BEFORE);
  const GLAY_Fragment * b = l.find(p.el("#b"), nullptr, nullptr, GLAY_PSEUDO_AFTER);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(glay_fragment_child_count(a), 0u);
  EXPECT_EQ(W(a), 30);
  EXPECT_EQ(H(a), 7);
  EXPECT_EQ(glay_fragment_child_count(b), 0u);
  EXPECT_EQ(W(b), 15);
  EXPECT_EQ(W(l.find(p.el("#c"), nullptr, nullptr, GLAY_PSEUDO_BEFORE)), 20); // "5"
}

namespace {
// A caller's view source: which elements are relevant to the user, and the sizes it remembered of them.
struct View {
  std::vector<const void *> relevant;
  std::vector<std::pair<const void *, std::pair<double, double>>> remembered;
  int asked = 0;
  GLAY_ViewSource source() {
    GLAY_ViewSource s{};
    s.size = sizeof s;
    s.user = this;
    s.relevant = [](void * user, const void * element, int) {
      auto * me = static_cast<View *>(user);
      me->asked++;
      for (const void * e : me->relevant) {
        if (e == element) {
          return true;
        }
      }
      return false;
    };
    s.remembered = [](void * user, const void * element, GLAY_Unit * w, GLAY_Unit * h) {
      auto * me = static_cast<View *>(user);
      for (auto & e : me->remembered) {
        if (e.first == element) {
          *w = U(e.second.first);
          *h = U(e.second.second);
          return true;
        }
      }
      return false;
    };
    return s;
  }
};
} // namespace

// `content-visibility: auto` (CSS Containment 2, 4) gives layout, style and paint containment, and skips the contents,
// with size containment, while the element is not relevant to the user: the caller's "currently relevant to the user"
// flag, "initially false" (4.1), so without a view source it skips them. A change of the flag generates the boxes again.
TEST(Contain, ContentVisibilityAutoFollowsRelevance) {
  Page p("<div id=a><div class=k></div></div><div id=b><div class=k></div></div>",
      kBase + "#a,#b{content-visibility:auto;contain-intrinsic-size:auto 70px auto 30px} #b{margin-top:5px}");
  Context cx(p);
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l));
    EXPECT_EQ(glay_fragment_child_count(l.find(p.el("#a"))), 0u);
    EXPECT_EQ(H(l.find(p.el("#a"))), 30);
    // No remembered size yet: the length after `auto`.
    size_t n = 1;
    EXPECT_EQ(glay_context_remembered_sizes(cx.c, &n), nullptr);
    EXPECT_EQ(n, 0u);
  }
  View v;
  v.relevant = {p.el("#a")};
  GLAY_ViewSource src = v.source();
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l, &src, 2));
    const GLAY_Fragment * a = l.find(p.el("#a"));
    EXPECT_EQ(glay_fragment_child_count(a), 1u);
    EXPECT_EQ(W(a), 1280);
    EXPECT_EQ(H(a), 50);
    EXPECT_EQ(H(l.find(p.el("#b"))), 30);
    // #a has `auto` and no size containment (layout, style and paint only): its inner size is remembered; #b skips.
    size_t n = 0;
    const GLAY_RememberedSize * r = glay_context_remembered_sizes(cx.c, &n);
    ASSERT_EQ(n, 1u);
    EXPECT_EQ(r[0].element, (const void *)p.el("#a"));
    EXPECT_EQ(glay_unit_to_px(r[0].width), 1280);
    EXPECT_EQ(glay_unit_to_px(r[0].height), 50);
  }
  // The caller keeps it; #a stops being relevant and skips, sized by it ("auto 30px" gives way to it).
  v.relevant.clear();
  v.remembered = {{p.el("#a"), {1280, 50}}, {p.el("#b"), {200, 12}}};
  {
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(cx, l, &src, 3));
    EXPECT_EQ(glay_fragment_child_count(l.find(p.el("#a"))), 0u);
    EXPECT_EQ(H(l.find(p.el("#a"))), 50);
    EXPECT_EQ(H(l.find(p.el("#b"))), 12);
    size_t n = 1;
    glay_context_remembered_sizes(cx.c, &n);
    EXPECT_EQ(n, 0u);
  }
}

// Layout containment, which `auto` always gives, makes the box independent: a child's margin does not collapse through
// it, while relevant, and its `contain-intrinsic-size: auto` is read only while it skips.
TEST(Contain, ContentVisibilityAutoContainsLayout) {
  Page p("<div id=a><div id=c style='margin-top:10px;height:5px'></div></div>",
      kBase + "#a{content-visibility:auto;contain-intrinsic-size:auto 100px}");
  View v;
  v.relevant = {p.el("#a")};
  v.remembered = {{p.el("#a"), {1280, 99}}};
  GLAY_ViewSource src = v.source();
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l, &src));
  int32_t x = 0, y = 0;
  ASSERT_NE(l.find(p.el("#c"), &x, &y), nullptr);
  EXPECT_EQ(y, px(10));
  EXPECT_EQ(H(l.find(p.el("#a"))), 15);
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

// container-type on a ::before or ::after gives it a query container's containment (CSS Conditional 5, 5.1): an
// inline-size one sizes its inline axis as if empty, so an inline-block ::before shrinks to no width. markup asks no
// pseudo-element of these for a size, so no answer of theirs is kept.
TEST(Contain, AQueryContainersContainmentOnAPseudoElement) {
  Page p("<div id=a></div><div id=b></div>",
      kBase + "#a::before,#b::before{content:'xx';display:inline-block} #a::before{container-type:inline-size}");
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(cx, l));
  const GLAY_Fragment * a = l.find(p.el("#a"), nullptr, nullptr, GLAY_PSEUDO_BEFORE);
  const GLAY_Fragment * b = l.find(p.el("#b"), nullptr, nullptr, GLAY_PSEUDO_BEFORE);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_EQ(W(a), 0);
  EXPECT_EQ(W(b), 40);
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
      {"<div id=a>X</div>", "#a{content-visibility:auto}", nullptr},
      {"<div id=a>X</div>", "#a{contain:size;contain-intrinsic-height:auto 10px}", nullptr},
      {"<div id=a>X</div>", "#a{contain-intrinsic-height:auto 10px}", nullptr},
      {"<div id=a>X</div>", "#a::before{content:'X';contain:style}", nullptr},
      {"<div id=a>X</div>", "#a::after{content:'X';display:block;content-visibility:hidden}", nullptr},
      {"<div id=a><span id=b>X</span></div>", "#a{counter-reset:n} #b{contain:style} #b::before{content:counter(n)}", nullptr},
      {"<div id=a><span id=b>X</span></div>", "#b{contain:style} #b::before{content:counter(n)}", nullptr},
      {"<div id=a><q>X</q></div>", "#a{contain:style;quotes:'<' '>'}", nullptr},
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
