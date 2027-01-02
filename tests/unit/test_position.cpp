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

// Positioned layout (design.md §12, "Positioning"). The corpus compares where boxes are seen against both pinned
// browsers (the `relative-*` cases); these hold what it cannot see (text-overflow's marks, the restyle in place, the
// refusals).

#include "../test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

#include <map>
#include <string>
#include <vector>

namespace {

const char * const kBase = "body{font:10px/10px Ahem}";

// One layout of a page: each element's fragments' border boxes in the initial containing block.
struct Seen {
  std::map<const void *, std::vector<Rect>> boxes;
  std::map<const void *, const GLAY_Fragment *> fragments;
  GLAY_LayoutResult * result = nullptr;
  Seen() = default;
  Seen(const Seen &) = delete;
  Seen & operator=(const Seen &) = delete;
  ~Seen() {
    glay_layout_result_unref(result);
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
  void lay(Context & cx) {
    glay_layout_result_unref(result);
    result = nullptr;
    boxes.clear();
    fragments.clear();
    GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK)
        << (e.message ? e.message : "") << " " << (e.field ? e.field : "");
    walk(glay_layout_result_fragment(result), 0, 0);
  }
  Rect at(const void * node, size_t i = 0) const {
    auto it = boxes.find(node);
    return it == boxes.end() || i >= it->second.size() ? Rect{-1, -1, -1, -1} : it->second[i];
  }
};

// The line fragments of an element's fragment.
std::vector<const GLAY_Fragment *> lines(const GLAY_Fragment * f) {
  std::vector<const GLAY_Fragment *> out;
  for (size_t i = 0; f && i < glay_fragment_child_count(f); i++) {
    if (!glay_fragment_box(glay_fragment_child(f, i))) {
      out.push_back(glay_fragment_child(f, i));
    }
  }
  return out;
}

// Where an element's one line is marked at its end edge, px (-1: it is not), and how many clusters are hidden.
struct Marked {
  double at;
  size_t hidden;
};

Marked marked(const Seen & s, const void * node) {
  GLAY_InlineTextOverflow t;
  auto it = s.fragments.find(node);
  std::vector<const GLAY_Fragment *> ls = lines(it == s.fragments.end() ? nullptr : it->second);
  if (ls.size() != 1 || !glay__inline_fragment_text_overflow(ls[0], &t) || !t.high.marked) {
    return Marked{-1, 0};
  }
  return Marked{t.high.pos, t.hidden_count};
}

} // namespace

// CSS Positioned Layout 3, 3.3: offsets move the box and nothing else; the containing block's start side wins.
TEST(Position, RelativeOffsetsMoveOnlyTheirBox) {
  Page p("<div id=c><div id=a></div><div id=b></div></div><div id=r><div id=d></div></div><div id=n></div>",
      std::string(kBase) + "#c{width:100px}#a{position:relative;height:10px;top:5px;bottom:50px;left:7px;right:50px}"
                           "#b{height:10px}#r{direction:rtl;width:100px}"
                           "#d{position:relative;height:10px;width:20px;left:7px;right:30px}#n{position:relative;height:10px;top:10%}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#a")), R(7, 5, 100, 10));
  EXPECT_EQ(s.at(p.el("#b")), R(0, 10, 100, 10));
  EXPECT_EQ(s.at(p.el("#c")), R(0, 0, 100, 20));
  EXPECT_EQ(s.at(p.el("#d")), R(50, 20, 20, 10));
  EXPECT_EQ(s.at(p.el("#n")), R(0, 30, 800, 10)); // a percentage of an indefinite height behaves as auto
}

// CSS Anchor Positioning 1: an anchor() on a box that is not absolutely positioned is its fallback, and with none the
// inset is as if not given.
TEST(Position, AnAnchorFunctionOnARelativeBoxIsItsFallback) {
  Page p("<div id=a></div><div id=b></div>",
      std::string(kBase) + "div{position:relative;width:10px;height:10px}#a{left:anchor(--a right, 7px)}"
                           "#b{left:anchor(--a right)}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#a")), R(7, 0, 10, 10));
  EXPECT_EQ(s.at(p.el("#b")), R(0, 10, 10, 10));
}

// An inline box's offset moves each of its fragments and all they hold, nested offsets add, and the line is as it was.
TEST(Position, RelativeInlineBoxesMoveTheirContent) {
  Page p("<div id=d><span id=o>XX <span id=i>XX<b id=b></b></span></span> <span id=after>XX</span></div>",
      std::string(kBase) + "#d{width:40px}#o{position:relative;top:3px;left:4px}#i{position:relative;top:2px;left:1px}"
                           "b{display:inline-block;width:10px;height:4px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#o"), 0), R(4, 3, 20, 10));
  EXPECT_EQ(s.at(p.el("#i")), R(5, 15, 30, 10));
  EXPECT_EQ(s.at(p.el("#b")), R(25, 19, 10, 4));
  EXPECT_EQ(s.at(p.el("#after")), R(0, 20, 20, 10));
}

// Each box is moved by every relative inline box it is in, at whatever depth, and whichever of them are asked about
// first.
TEST(Position, EveryRelativeInlineBoxAroundOneMovesIt) {
  Page p("<div id=d><span id=a><span id=b><span id=c><span id=e><b id=deep></b></span> <b id=in-c></b></span>"
         " <b id=in-b></b></span> <b id=in-a></b></span></div>",
      std::string(kBase) + "span{position:relative}#a{left:1px;top:1px}#b{left:2px;top:2px}#c{left:4px;top:4px}"
                           "#e{left:8px;top:8px}b{display:inline-block;width:10px;height:10px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#deep")), R(15, 15, 10, 10));
  EXPECT_EQ(s.at(p.el("#in-c")), R(27, 7, 10, 10));
  EXPECT_EQ(s.at(p.el("#in-b")), R(43, 3, 10, 10));
  EXPECT_EQ(s.at(p.el("#in-a")), R(61, 1, 10, 10));
}

// Blocks that break nested relative inline boxes are moved by each box they were split out of, the first of them by the
// innermost, so that the walk up from it passes every box above before the others ask.
TEST(Position, EveryRelativeInlineBoxABlockWasSplitOutOfMovesIt) {
  Page p("<div id=d><span id=a><span id=b><span id=c><span id=e><div id=x></div></span><div id=y></div></span>"
         "<div id=z></div></span></span></div>",
      std::string(kBase) + "span{position:relative}#a{left:1px;top:1px}#b{left:2px;top:2px}#c{left:4px;top:4px}"
                           "#e{left:8px;top:8px}div div{height:10px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#x")), R(15, 15, 800, 10));
  EXPECT_EQ(s.at(p.el("#y")), R(7, 17, 800, 10));
  EXPECT_EQ(s.at(p.el("#z")), R(3, 23, 800, 10));
}

// "Anonymous block boxes are ignored when resolving percentage values" (CSS 2 §9.2.1.1).
TEST(Position, AnAnonymousBlockIsNoPercentageBasis) {
  Page p("<div id=d><b id=b></b><div></div></div>",
      std::string(kBase) + "#d{height:100px}b{display:inline-block;width:10px;height:50%;position:relative;top:10%}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#b")), R(0, 10, 10, 50));
}

// CSS Overflow 4: "Ellipsing occurs after relative positioning". In a 50px box, content moved past the end edge is
// marked though it fitted where the flow put it, and content moved back inside is not though it did not.
TEST(Position, TextOverflowJudgesTextWhereItIsMoved) {
  Page p("<div id=out><span style='left:20px'>aaaa</span></div><div id=in><span style='left:-30px'>aaaaaaaa</span></div>"
         "<div id=atom><b></b></div><div id=still>aaaa</div>",
      std::string(kBase) + "div{width:50px;white-space:nowrap;overflow:hidden;text-overflow:'x'}span,b{position:relative}"
                           "b{display:inline-block;width:40px;height:4px;left:20px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_DOUBLE_EQ(marked(s, p.el("#still")).at, -1);
  EXPECT_DOUBLE_EQ(marked(s, p.el("#in")).at, -1);
  EXPECT_DOUBLE_EQ(marked(s, p.el("#out")).at, 40);
  EXPECT_EQ(marked(s, p.el("#out")).hidden, 2u);
  EXPECT_GE(marked(s, p.el("#atom")).at, 0);
}

// A change of `position` or of an inset lays out again: a block keeps its box; inline content is generated again, as it
// is for any change of its style.
TEST(Position, ARestyleMovesWhatItChanges) {
  Page p("<div id=a></div><div><span id=s>XX</span></div>", std::string(kBase) + "#a{height:10px;width:10px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  uint64_t builds = glay_context_stats(cx.c).box_builds;
  const char * const styles[] = {"position:relative;left:7px;top:2px", "position:relative;left:9px", "position:static"};
  const Rect a[] = {R(7, 2, 10, 10), R(9, 0, 10, 10), R(0, 0, 10, 10)};
  const Rect span[] = {R(7, 12, 20, 10), R(9, 10, 20, 10), R(0, 10, 20, 10)};
  auto restyle = [&](const char * id, const char * style) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el(id), nullptr, nullptr, "style", style, std::strlen(style)),
        GMARK_TREE_OK);
    GLAY_Change change = {p.el(id), GLAY_CHANGE_STYLE};
    p.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  };
  // (#a keeps its size, which the sheet gives it.)
  for (int i = 0; i < 3; i++) {
    ASSERT_NO_FATAL_FAILURE(restyle("#a", styles[i]));
    EXPECT_EQ(s.at(p.el("#a")), a[i]) << styles[i];
    EXPECT_EQ(glay_context_stats(cx.c).box_builds, builds) << styles[i];
  }
  for (int i = 0; i < 3; i++) {
    ASSERT_NO_FATAL_FAILURE(restyle("#s", styles[i]));
    EXPECT_EQ(s.at(p.el("#s")), span[i]) << styles[i];
  }
}

// What later slices of step 4 build is refused by name; the insets of a box that is not positioned apply to nothing.
TEST(Position, ValuesNotBuiltAreRefusedByName) {
  const struct {
    const char * body, * style, * feature;
  } cases[] = {
      {"<div id=a></div>", "top:5px;left:5px", nullptr},
      {"<div><span id=a>X</span></div>", "position:absolute", nullptr},
      {"<div>X<div id=a></div></div>", "position:fixed", nullptr},
      {"<div><span style='position:relative'><b id=a></b></span></div>", "position:absolute;left:0;top:0", nullptr},
      {"<div style='display:inline-block'><div id=a></div></div>", "position:absolute", nullptr},
      {"<div style='line-clamp:2'><div id=a></div></div>", "position:absolute", nullptr},
      {"<ruby>X<rt>p<span id=a></span></rt></ruby>", "position:absolute", nullptr},
      {"<div><span style='position:sticky;top:0'>X<b id=a></b></span></div>", "position:absolute;left:0;top:0",
          nullptr},
      {"<div><span style='padding:0 3px'></span><span id=a></span></div>", "position:absolute", nullptr},
      {"<div><span id=a>X</span></div>", "display:run-in;position:absolute",
          nullptr},
      {"<div id=a></div>", "position:absolute;left:anchor(--x left)", nullptr},
      {"<div id=a></div>", "position:running(header)", nullptr},
      {"<div><span id=a>X</span></div>", "position:running(header)", nullptr},
  };
  for (const auto & k : cases) {
    Page p(k.body, std::string(kBase) + "#a{" + k.style + "}", false, true);
    Context cx(p, false);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    ASSERT_EQ(cx.refused.features.size(), k.feature ? 1u : 0u)
        << k.style << " " << k.body << " " << (cx.refused.features.empty() ? "" : cx.refused.features[0]);
    if (k.feature) {
      EXPECT_EQ(cx.refused.features[0], k.feature) << k.body;
    }
  }
}

// A property that makes or unmakes a containing block between a box and the block that contains it moves the box, the
// boxes between answered from their caches or not.
TEST(Position, ARestyleChangesTheContainingBlock) {
  const std::string css = std::string(kBase) +
      "#cb{margin:10px;width:100px;height:60px}#m{margin:5px;height:20px}#a{position:absolute;left:1px;top:2px;width:8px;height:8px}";
  Page p("<div id=cb><div id=m><div id=a></div></div></div>", css, false, true);
  Context cx(p, false);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  const auto outside = s.at(p.el("#a"));
  auto restyle = [&](const char * id, const char * style) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el(id), nullptr, nullptr, "style", style, std::strlen(style)),
        GMARK_TREE_OK);
    GLAY_Change change = {p.el(id), GLAY_CHANGE_STYLE};
    p.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  };
  const char * const makes[] = {"position:relative", "transform:translate(0px)", "filter:blur(0px)", "will-change:transform",
      "contain:paint"};
  for (const char * style : makes) {
    ASSERT_NO_FATAL_FAILURE(restyle("#cb", style));
    EXPECT_NE(s.at(p.el("#a")), outside) << style;
    ASSERT_NO_FATAL_FAILURE(restyle("#cb", ""));
    EXPECT_EQ(s.at(p.el("#a")), outside) << style;
  }
}

// CSS Positioned Layout 3, 3.1: with both insets of an axis auto a box is where it would have stood, on a line of
// text or one of its own. The corpus compares these with both pinned browsers (the `static-position-*` cases).
TEST(Position, AutoInsetsStandWhereTheBoxWouldHave) {
  const std::string css = "body{margin:0;font:10px/10px Ahem}div{width:100px}.a{position:absolute;width:4px;height:4px}";
  const struct {
    const char * body;
    Rect want;
  } cases[] = {
      {"<div style='text-align:center'><span id=a class=a></span></div>", R(50, 0, 4, 4)},
      {"<div style='text-align:right'><span id=a class=a></span></div>", R(100, 0, 4, 4)},
      {"<div style='direction:rtl'><span id=a class=a></span></div>", R(96, 0, 4, 4)},
      {"<div style='text-align:center;text-indent:20px'><span id=a class=a></span></div>", R(60, 0, 4, 4)},
      {"<div>aaa<span id=a class=a></span>bbb</div>", R(30, 0, 4, 4)},
      {"<div>aaa<div id=a class=a></div>bbb</div>", R(0, 10, 4, 4)},
      {"<div><div id=a class=a></div>bbb</div>", R(0, 0, 4, 4)},
      {"<div style='direction:rtl'>aaa<span id=a class=a></span>bb</div>", R(76, 0, 4, 4)},
      {"<div>aa<br><span id=a class=a></span></div>", R(0, 10, 4, 4)},
      {"<div>aa<span style='display:inline-block;padding:2px'>x<span id=a class=a></span>y</span></div>", R(32, 2, 4, 4)},
      {"<div style='writing-mode:vertical-rl;height:50px;width:40px'>aa<span id=a class=a></span></div>", R(36, 20, 4, 4)},
      {"<div style='line-clamp:1'>aa<br>bb<span id=a class=a></span></div>", R(20, 10, 4, 4)},
      {"<div>aa<ruby>bb<span id=a class=a></span><rt>c</rt></ruby></div>", R(40, 0, 4, 4)},
      {"<div>aa<ruby>bb<rt>c</rt><span id=a class=a></span></ruby></div>", R(40, 0, 4, 4)},
      // After an empty inline box's edges where it comes first in the document, and before them where it follows.
      {"<div>aa<span style='padding:0 3px'></span><span id=a class=a></span>bb</div>", R(26, 0, 4, 4)},
      {"<div>aa<span id=a class=a></span><span style='padding:0 3px'></span>bb</div>", R(20, 0, 4, 4)},
      // In an empty one where a line is broken: with the text after it (both pinned browsers), and with a float in it before.
      {"<div>aaaaaaa <span style='padding:0 3px'><span id=a class=a></span></span>bbbb</div>", R(3, 10, 4, 4)},
      {"<div>aaaaaaa <span><span><span id=a class=a></span></span></span>bbbb</div>", R(0, 10, 4, 4)},
      {"<div>aaaaaaa <span style='padding:0 3px'><i class=a></i></span><span id=a class=a></span>bbbb</div>", R(6, 10, 4, 4)},
      {"<div>aaaaaaa <span id=a style='padding:0 3px'><i style='float:left'></i></span>bbbb</div>", R(70, 0, 6, 10)},
  };
  for (const auto & k : cases) {
    Page p(k.body, css, false, true);
    Context cx(p, false);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << " " << cx.refused.features[0];
    EXPECT_EQ(s.at(p.el("#a")), k.want) << k.body;
  }
}

// CSS Positioned Layout 3, 2.1: a positioned inline box is the containing block of what is in it, from the start of its
// first fragment to the end of its last.
TEST(Position, APositionedInlineBoxIsTheContainingBlockOfWhatIsInIt) {
  const std::string css = "body{margin:0;font:10px/10px Ahem}div{width:60px}.r{position:relative}"
                          ".a{position:absolute;left:0;top:0;width:100%;height:100%}";
  const struct {
    const char * body;
    Rect want;
  } cases[] = {
      {"<div>aa <span class=r>bb cccc dd<b id=a class=a></b></span> ee</div>", R(30, 0, 0, 30)},
      {"<div><span class=r>aaaa<div style='height:5px'></div>bb<b id=a class=a></b></span></div>", R(0, 0, 20, 25)},
      {"<div><span class=r style='border:solid;border-width:1px 2px;padding:3px'>aaaa bbbb cc<b id=a class=a></b></span></div>",
          R(2, -3, 21, 36)},
      {"<div>aa<span class=r>bb<span style='display:inline-block;padding:2px'>x<b id=a class=a></b></span></span></div>",
          R(20, 2, 34, 10)},
  };
  for (const auto & k : cases) {
    Page p(k.body, css, false, true);
    Context cx(p, false);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << " " << cx.refused.features[0];
    EXPECT_EQ(s.at(p.el("#a")), k.want) << k.body;
  }
}

// Whether the fragment of `node` below `f` is visually suppressed: -1 where it has none.
static int suppressed_below(const GLAY_Fragment * f, const void * node) {
  for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
    const GLAY_Fragment * k = glay_fragment_child(f, i);
    const GLAY_Box * b = glay_fragment_box(k);
    if (b && glay_box_node(b) == node) {
      return glay_fragment_child_suppressed(f, i) ? 1 : 0;
    }
    int below = suppressed_below(k, node);
    if (below >= 0) {
      return below;
    }
  }
  return -1;
}

// CSS Overflow 4: what a line clamp suppresses takes the boxes whose containing block it is with it.
TEST(Position, ABoxWhoseInlineContainingBlockIsClampedAwayIsSuppressed) {
  const std::string css = "body{margin:0;font:10px/10px Ahem}div{width:100px}.r{position:relative}"
                          ".a{position:absolute;left:0;top:0;width:4px;height:4px}";
  const struct {
    const char * body;
    int want;
  } cases[] = {
      {"<div style='line-clamp:1'>aa<br><span class=r>bb<b id=a class=a></b></span></div>", 1},
      {"<div style='line-clamp:2'>aa<br><span class=r>bb<b id=a class=a></b></span></div>", 0},
      {"<div style='line-clamp:1'><span class=r>aa<br>bb<b id=a class=a></b></span></div>", 0},
  };
  for (const auto & k : cases) {
    Page p(k.body, css, false, true);
    Context cx(p, false);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_TRUE(cx.refused.features.empty()) << k.body << " " << cx.refused.features[0];
    EXPECT_EQ(suppressed_below(glay_layout_result_fragment(s.result), p.el("#a")), k.want) << k.body;
  }
}

// CSS Positioned Layout 3: the containing block is a positioned box's padding box; insets size and place the box, and
// auto margins take what is left. The corpus compares these with both pinned browsers (the `absolute-*` cases).
TEST(Position, AbsoluteBoxesAreSizedAndPlacedInThePaddingBox) {
  const std::string cb = "#cb{position:relative;width:200px;height:100px;padding:10px;border:5px solid}"
                         "#a{position:absolute}";
  const struct {
    const char * style;
    Rect want;
  } cases[] = {
      {"left:10px;top:20px;width:30px;height:40px", R(15, 25, 30, 40)},
      {"right:10px;bottom:20px;width:30px;height:40px", R(185, 65, 30, 40)},
      {"inset:0", R(5, 5, 220, 120)},
      {"inset:0;width:100px;height:20px;margin:auto", R(65, 55, 100, 20)},
      {"left:0;top:0;width:50%;height:50%", R(5, 5, 110, 60)},
      {"width:30px;height:10px", R(15, 45, 30, 10)},
      {"left:0;height:10px", R(5, 45, 40, 10)},
      {"inset:0;width:100px;height:20px;justify-self:end;align-self:center", R(125, 55, 100, 20)},
  };
  for (const auto & k : cases) {
    Page p("<div id=cb><div style='height:30px'></div><div id=a>XXXX</div></div>",
        std::string(kBase) + cb + "#a{" + k.style + "}");
    Context cx(p);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_EQ(s.at(p.el("#a")), k.want) << k.style;
    EXPECT_EQ(s.at(p.el("#cb")), R(0, 0, 230, 130)) << k.style; // it takes no part in the flow
  }
}

// A fixed box's containing block is the viewport, through any positioned ancestor, and its fragment is marked fixed. An
// absolutely positioned box with no positioned ancestor goes to the initial containing block.
TEST(Position, FixedBoxesAreTheViewports) {
  Page p("<div id=r><div id=f></div><div id=a></div></div>",
      std::string(kBase) + "#r{margin-left:20px;width:100px;height:50px}#f{position:fixed;right:0;bottom:0;width:10px;height:10px}"
                           "#a{position:absolute;right:0;top:0;width:10px;height:10px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#f")), R(790, 590, 10, 10));
  EXPECT_EQ(s.at(p.el("#a")), R(790, 0, 10, 10));
  const GLAY_Fragment * icb = glay_layout_result_fragment(s.result);
  size_t fixed = 0;
  for (size_t i = 0; i < glay_fragment_child_count(icb); i++) {
    if (glay_fragment_child_fixed(icb, i)) {
      fixed++;
      EXPECT_EQ(glay_fragment_box(glay_fragment_child(icb, i)), glay_fragment_box(s.fragments[p.el("#f")]));
    }
  }
  EXPECT_EQ(fixed, 1u);
}

// A change of `position` moves a box out of the flow and back.
TEST(Position, ARestyleTakesABoxOutOfFlowAndBack) {
  Page p("<div id=a></div><div id=b></div>", std::string(kBase) + "div{height:10px;width:10px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  const char * const styles[] = {"position:absolute;left:7px;top:30px", "position:fixed;left:9px", "position:static"};
  const Rect a[] = {R(7, 30, 10, 10), R(9, 0, 10, 10), R(0, 0, 10, 10)};
  const Rect b[] = {R(0, 0, 10, 10), R(0, 0, 10, 10), R(0, 10, 10, 10)};
  for (int i = 0; i < 3; i++) {
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", styles[i], std::strlen(styles[i])),
        GMARK_TREE_OK);
    GLAY_Change change = {p.el("#a"), GLAY_CHANGE_STYLE};
    p.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_EQ(s.at(p.el("#a")), a[i]) << styles[i];
    EXPECT_EQ(s.at(p.el("#b")), b[i]) << styles[i];
  }
}

namespace {

// A scroll container's sticky shifts at a block offset, px: each fragment's y, or its x.
std::map<const GLAY_Fragment *, double> shifted(const GLAY_Fragment * f, double block, bool x = false) {
  GLAY_ScrollState at{};
  at.size = sizeof at;
  at.block_offset = U(block);
  GLAY_Error e{};
  size_t count = 0;
  std::map<const GLAY_Fragment *, double> out;
  EXPECT_EQ(glay_fragment_sticky_shifts(f, &at, nullptr, 0, &count, &e), GLAY_OK);
  std::vector<GLAY_StickyShift> s(count);
  EXPECT_EQ(glay_fragment_sticky_shifts(f, &at, s.data(), s.size(), &count, &e), GLAY_OK);
  EXPECT_EQ(count, s.size());
  for (const GLAY_StickyShift & k : s) {
    out[k.fragment] += glay_unit_to_px(x ? k.x : k.y);
  }
  return out;
}

} // namespace

// CSS Positioned Layout 3, 3.4: a scroll moves a sticky box with no new layout, never past its containing block.
TEST(Position, StickyShiftsFollowTheScrollOffset) {
  Page p("<div id=s><div id=w><div></div><div id=t></div></div><div id=after></div></div>",
      std::string(kBase) + "#s{width:100px;height:100px;overflow:hidden}#w{height:150px}#w>div:first-child{height:30px}"
                           "#t{position:sticky;top:0;height:20px}#after{height:300px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#t")), R(0, 30, 100, 20)); // laid out where the flow puts it
  const GLAY_Fragment * scroller = s.fragments[p.el("#s")], * t = s.fragments[p.el("#t")];
  const struct {
    double offset, shift;
  } cases[] = {{0, 0}, {30, 0}, {50, 20}, {140, 100}, {200, 100}};
  for (const auto & k : cases) {
    EXPECT_EQ(shifted(scroller, k.offset)[t], k.shift) << k.offset;
  }
  // No scroll container below the viewport's takes it, and the viewport takes nothing of it.
  EXPECT_TRUE(shifted(glay_layout_result_fragment(s.result), 50).empty());
}

// A box in the second column, 10px above the end of its containing block, which it does not pass.
TEST(Position, AStickyBoxInALaterColumnStaysInItsContainingBlock) {
  Page p("<div id=s><div id=c><div><i style='height:110px'></i><i id=t></i><i style='height:10px'></i></div></div><div id=after></div></div>",
      std::string(kBase) + "#s{height:100px;overflow:hidden}#c{columns:6;column-gap:0;column-fill:auto;height:100px}i{display:block}"
                           "#after{height:200px}#t{position:sticky;top:0;height:20px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  const auto got = shifted(s.fragments[p.el("#s")], 90);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got.begin()->second, 10);
}

// CSS Positioned Layout 3, 3.4, and css-break-3 5: a box that columns divide, or that is in a block they divide, moves as
// one, as high as its pieces end to end, and as far as what follows it in the later columns is high. Chromium 159 at each
// scroll offset (probes st1, st2 and st3), but where a comment says otherwise.
TEST(Position, StickyBoxesInSeveralColumnsMoveAsOne) {
  const auto d = [](const std::string & style, const std::string & inner = "") { return "<div style='" + style + "'>" + inner + "</div>"; };
  const auto t = [](const std::string & style, const std::string & inner = "") {
    return "<div id=t style='position:sticky;" + style + "'>" + inner + "</div>";
  };
  const std::string columns = "columns:4;column-gap:0;column-fill:auto;height:100px";
  const std::string header = "<table style='border-spacing:0'><thead id=t style='position:sticky;top:0'><tr><td><div style='height:20px'></div>"
                             "</td></tr></thead><tbody>";
  std::string rows;
  for (int i = 0; i < 7; i++) {
    rows += "<tr><td><div style='height:30px'></div></td></tr>";
  }
  const struct {
    std::string name, columns, inner;
    std::vector<std::pair<double, double>> at; // the scroll offset, and the shift there
  } cases[] = {
      {"divided", columns, d("", d("height:50px") + t("top:0;height:100px") + d("height:60px")), {{0, 0}, {30, 0}, {70, 20}, {200, 60}}},
      {"divided, at the bottom", "columns:4;column-gap:0;column-fill:auto;height:200px",
          d("", d("height:150px") + t("bottom:0;height:100px") + d("height:10px")), {{0, -150}, {30, -120}, {60, -90}}},
      {"whole, at the end of the first column", columns, d("", d("height:50px") + t("top:0;height:20px") + d("height:70px")),
          {{60, 10}, {90, 40}, {200, 70}}},
      {"in three columns", columns, d("", d("height:50px") + t("top:0;height:20px") + d("height:160px")), {{90, 40}, {150, 100}, {250, 160}}},
      {"divided by three columns", columns, d("", d("height:50px") + t("top:0;height:200px") + d("height:70px")), {{60, 10}, {150, 70}}},
      {"the block begins below the column's start", columns,
          d("height:40px") + d("", d("height:20px") + t("top:0;height:20px") + d("height:70px")), {{50, 0}, {70, 10}, {100, 40}}},
      // Chromium moves it 80 at 90, past the end of its containing block; the text does not let it (UQ 219).
      {"whole, in the second", columns, d("height:40px") + d("", d("height:70px") + t("top:0;height:20px") + d("height:40px")),
          {{30, 20}, {90, 40}}},
      {"edges and margins", columns,
          d("padding:10px 0;border:5px solid", d("height:40px") + t("top:0;height:20px;margin:10px 0 15px") + d("height:60px")),
          {{65, 0}, {90, 25}, {200, 60}}},
      {"edges over again", columns,
          d("padding:10px 0;border:5px solid;box-decoration-break:clone", d("height:50px") + t("top:0;height:20px") + d("height:70px")),
          {{65, 0}, {90, 25}, {200, 70}}},
      {"an inline box", columns,
          d("", d("height:60px") + "<span id=t style='position:sticky;top:0'>X<br>X<br>X<br>X</span>" + d("height:60px")), {{70, 10}, {100, 40}}},
      {"columns in columns", columns,
          d("columns:2;column-gap:0;column-fill:auto", d("", d("height:50px") + t("top:0;height:20px") + d("height:120px"))), {{60, 10}, {90, 40}}},
      {"a repeated header", columns, header + rows + "</tbody></table>", {{20, 20}, {100, 100}, {170, 170}, {200, 200}}},
      // Both browsers keep it above the block's place in its own column, though there is room in the one before.
      {"at the bottom, in the second", "columns:4;column-gap:0;column-fill:auto;height:200px",
          d("", d("height:190px") + d("height:30px;break-inside:avoid") + t("bottom:0;height:20px;margin-top:90px") + d("height:10px")), {{0, -30}}},
  };
  for (const auto & k : cases) {
    SCOPED_TRACE(k.name);
    Page p("<div id=s><div style='" + k.columns + "'>" + k.inner + "</div><div style='height:500px'></div></div>",
        std::string(kBase) + "#s{width:300px;height:100px;overflow:hidden;font:20px/1 Ahem}td{padding:0}div{orphans:1;widows:1}");
    Context cx(p);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    for (const auto & at : k.at) {
      const auto got = shifted(s.fragments[p.el("#s")], at.first);
      EXPECT_FALSE(got.empty());
      for (const auto & g : got) {
        EXPECT_EQ(g.second, at.second) << at.first;
      }
    }
  }
}

// Where the blocks go to the left, the later fragments of the containing block are past its end, not its start: the text (probe st4).
// Chromium 159 moves this one 20, and Firefox 162 90, which is out of the containing block.
TEST(Position, AStickyBoxInVerticalColumnsStaysAfterItsContainingBlocksStart) {
  Page p("<div id=s><div id=c><i style='width:100px'></i><div><i style='width:10px'></i><i id=t></i><i style='width:20px'></i></div></div></div>",
      std::string(kBase) + "#s{writing-mode:vertical-rl;width:100px;height:300px;overflow:hidden}"
                           "#c{columns:4;column-gap:0;column-fill:auto;width:200px;height:300px}i{display:block}#t{position:sticky;left:0;width:80px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  const auto got = shifted(s.fragments[p.el("#s")], 0, true);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got.begin()->second, 10);
}

// A scroll position is on whole device px. Chromium 159's answers for `scrollTop` and `scrollLeft`, in device px, at a
// ratio of 1, 1.5 and 2.25: halves go to the right and the bottom, and an end of the range on the left is inside the area.
TEST(Position, AScrollPositionIsOnWholeDevicePixels) {
  const struct {
    double ratio, size, wanted, block, inline_, reversed;
  } rows[] = {
      {1, 300, 0.49, 0, 0, 0}, {1, 300, 0.5, 1, 1, 0}, {1, 300, 15.5, 16, 16, 15}, {1, 300, 9999, 200, 200, 200},
      {1, 300.3, 9999, 200, 200, 200}, {1, 300.7, 9999, 201, 201, 200}, {1.5, 300, 0.5, 1, 1, 0}, {1.5, 300, 0.53, 1, 1, 1},
      {1.5, 300, 15.75, 16, 16, 16}, {1.5, 300.3, 9999, 300, 300, 300}, {1.5, 300.7, 9999, 301, 301, 301},
      {2.25, 300, 15.5, 16, 16, 15}, {2.25, 300.3, 9999, 451, 451, 450}, {2.25, 300.7, 9999, 452, 452, 451},
  };
  for (const auto & row : rows) {
    for (const bool rtl : {false, true}) {
      SCOPED_TRACE(::testing::Message() << row.wanted << " of " << row.size << " at " << row.ratio << (rtl ? " rtl" : ""));
      const AtRatio at(row.ratio);
      const std::string side = std::to_string(row.size) + "px";
      Page p("<div id=s><div id=w></div></div>", std::string(kBase) + "#s{width:100px;height:100px;overflow:hidden;direction:" +
          (rtl ? "rtl" : "ltr") + "}#w{width:" + side + ";height:" + side + "}");
      Context cx(p);
      Seen s;
      ASSERT_NO_FATAL_FAILURE(s.lay(cx));
      const GLAY_Fragment * f = s.fragments[p.el("#s")];
      GLAY_ScrollState wanted{}, used{}, again{};
      wanted.size = sizeof wanted;
      wanted.scrolled = GMARK_CSS_EDGE_TOP;
      wanted.inline_offset = wanted.block_offset = U(row.wanted);
      ASSERT_TRUE(glay_fragment_scroll_position(f, &wanted, &used));
      EXPECT_EQ(glay_unit_to_px(used.block_offset), row.block);
      EXPECT_EQ(glay_unit_to_px(used.inline_offset), rtl ? row.reversed : row.inline_);
      EXPECT_EQ(used.scrolled, wanted.scrolled);
      // What a caller reads in CSS px and sets again moves nothing.
      wanted.inline_offset = glay_unit_from_css_px(glay_unit_to_css_px(used.inline_offset, row.ratio), row.ratio, nullptr);
      wanted.block_offset = glay_unit_from_css_px(glay_unit_to_css_px(used.block_offset, row.ratio), row.ratio, nullptr);
      ASSERT_TRUE(glay_fragment_scroll_position(f, &wanted, &again));
      EXPECT_EQ(glay_unit_to_raw(again.inline_offset), glay_unit_to_raw(used.inline_offset));
      EXPECT_EQ(glay_unit_to_raw(again.block_offset), glay_unit_to_raw(used.block_offset));
    }
  }
}

// The ends of the range where the area reaches past the start, and what has none.
TEST(Position, AScrollRangeReachesPastTheInitialPosition) {
  Page p("<div id=s><div id=w></div></div>",
      std::string(kBase) + "#s{width:100px;height:100px;overflow:hidden;align-content:end}#w{width:80px;height:120.7px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  GLAY_ScrollRange range{};
  ASSERT_TRUE(glay_fragment_scroll_range(s.fragments[p.el("#s")], &range));
  EXPECT_EQ(glay_unit_to_px(range.block_min), -20) << "above: inside the area";
  EXPECT_EQ(glay_unit_to_px(range.block_max), 0);
  EXPECT_EQ(glay_unit_to_px(range.inline_min), 0);
  EXPECT_EQ(glay_unit_to_px(range.inline_max), 0);
  GLAY_ScrollState used{};
  ASSERT_TRUE(glay_fragment_scroll_position(s.fragments[p.el("#s")], nullptr, &used));
  EXPECT_EQ(glay_unit_to_px(used.block_offset), 0);
  EXPECT_FALSE(glay_fragment_scroll_range(s.fragments[p.el("#w")], &range));
  EXPECT_FALSE(glay_fragment_scroll_position(s.fragments[p.el("#w")], nullptr, &used));
}

// Where content alignment starts a scroller at the far end of its content, its offsets run from -block_start_reach to
// what is left past the initial position, and sticky boxes are resolved over that range.
TEST(Position, StickyShiftsOfAScrollerThatStartsAtItsEnd) {
  Page p("<div id=s><div id=w><div id=t></div></div></div>",
      std::string(kBase) + "#s{width:100px;height:100px;overflow:hidden;align-content:end}#w{height:120px}"
                           "#t{position:sticky;top:0;height:20px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(s.at(p.el("#t")), R(0, -20, 100, 20)); // above the scrollport at the initial position
  const GLAY_Fragment * scroller = s.fragments[p.el("#s")], * t = s.fragments[p.el("#t")];
  ASSERT_EQ(glay_unit_to_px(glay_fragment_scroll(scroller)->block_start_reach), 20);
  const struct {
    double offset, shift;
  } cases[] = {{0, 20}, {-5, 15}, {-20, 0}, {-30, 0}, {10, 20}};
  for (const auto & k : cases) {
    EXPECT_EQ(shifted(scroller, k.offset)[t], k.shift) << k.offset;
  }
}

// A positioned inline box in an initial letter, the letter's own box or one in it, contains what it holds: its
// fragments are in the letter's, not on a line. (Neither pinned browser makes a letter of a box holding such a box.)
TEST(Position, APositionedInlineBoxInAnInitialLetterIsAContainingBlock) {
  const char * const bodies[] = {
      "<p><span class=l><span id=r class=r>A<i id=z></i></span></span> XX</p>",
      "<p><span id=r class='l r'>A<i id=z></i></span> XX</p>",
      "<p style='width:60px'><span class=l><span id=r class=r>X <i id=z></i>X</span></span> X</p>",
  };
  for (const char * body : bodies) {
    Page p(body, std::string(kBase) + "p{width:300px}.l{initial-letter:2}.r{position:relative}"
                                      "#z{position:absolute;left:1px;top:2px;width:3px;height:3px}");
    Context cx(p);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    const Rect r = s.at(p.el("#r")), z = s.at(p.el("#z"));
    ASSERT_GE(r.w, 0) << body;
    EXPECT_EQ(z, (Rect{r.x + px(1), r.y + px(2), px(3), px(3)})) << body;
  }
}

// An absolutely positioned box in an atomic inline has one fragment however the atomic inline is held: deep in nested
// rubies, in the bases and annotations of a ruby nested in an annotation, and in an initial letter.
TEST(Position, ABoxInAnAtomicInlineHasOneFragmentHoweverDeepItIs) {
  const char * const bodies[] = {
      "<div><ruby><span class=ib>X<i id=z></i></span><rt>a</rt></ruby></div>",
      "<div><ruby>XXXX<rt><span class=ib>X<i id=z></i></span></rt></ruby></div>",
      "<div><ruby><ruby><ruby><ruby><span class=ib>X<i id=z></i></span><rt>a</rt></ruby><rt>b</rt></ruby><rt>c</rt></ruby>"
      "<rt>d</rt></ruby></div>",
      "<div><ruby>XXXXXXXX<rt><ruby><span class=ib>X<i id=z></i></span><rt>q</rt></ruby></rt></ruby></div>",
      "<div><ruby>XXXXXXXX<rt><ruby>XX<rt><span class=ib>X<i id=z></i></span></rt></ruby></rt></ruby></div>",
      "<div><ruby>XXXXXXXX<rt><ruby><ruby><span class=ib>X<i id=z></i></span><rt>q</rt></ruby><rt>r</rt></ruby></rt></ruby></div>",
      "<p><span class=l>A<span class=ib>B<i id=z></i></span></span> XX</p>",
  };
  for (const char * body : bodies) {
    Page p(body, std::string(kBase) + ".l{initial-letter:2}.ib{display:inline-block}#z{position:absolute;width:3px;height:3px}");
    Context cx(p);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_EQ(s.boxes[p.el("#z")].size(), 1u) << body;
  }
}

// An absolutely positioned box in what a ruby annotation does not show is still laid out, once: in an atomic inline of
// a collapsed annotation, which no line holds, and with an empty positioned inline box as its containing block in an
// annotation that has no text of its own.
TEST(Position, ABoxInAnAnnotationThatShowsNothingIsLaidOut) {
  const char * const bodies[] = {
      "<div><ruby>aa<rt style='visibility:collapse'><span>pp<span class=ib><i id=z></i></span></span></rt></ruby></div>",
      "<div><ruby>aa<rt><span class=r><i id=z></i></span></rt></ruby></div>",
      "<div><ruby>aa<rt><span class=r><i id=z style='left:0;top:0'></i></span></rt></ruby></div>",
      "<div><ruby>aa<rt><span><span class=ib><i id=z></i></span></span></rt></ruby></div>",
      // Auto-hidden, its text being its base's, and collapsed with text of its own.
      "<div><ruby>aa<rt>a<i id=z></i>a</rt></ruby></div>",
      "<div><ruby>aa<rt style='visibility:collapse'>pp<i id=z></i></rt></ruby></div>",
  };
  for (const char * body : bodies) {
    Page p(body, std::string(kBase) + ".r{position:relative}.ib{display:inline-block}"
                                      "#z{position:absolute;width:3px;height:3px}");
    Context cx(p);
    Seen s;
    ASSERT_NO_FATAL_FAILURE(s.lay(cx));
    EXPECT_EQ(s.boxes[p.el("#z")].size(), 1u) << body;
  }
}

// A box in a sticky inline box is shifted with it.
TEST(Position, StickyInlineBoxesCarryWhatTheyHold) {
  Page p("<div id=s><span id=o><b id=b></b></span><div></div></div>",
      std::string(kBase) + "#s{width:100px;height:30px;overflow:hidden}#o{position:sticky;top:0}"
                           "b{display:inline-block;width:5px;height:5px}#s>div{height:100px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  std::map<const GLAY_Fragment *, double> at = shifted(s.fragments[p.el("#s")], 8);
  ASSERT_EQ(at.count(s.fragments[p.el("#o")]), 1u);
  EXPECT_EQ(at.count(s.fragments[p.el("#b")]), 1u);
  EXPECT_EQ(at[s.fragments[p.el("#o")]], 8);
  EXPECT_EQ(at[s.fragments[p.el("#b")]], 8);
}

// CSS Position 3, 3.4: a sticky box stays in its containing block. A grid item's is its grid area by the text, and the grid's
// content box in both pinned browsers, which is followed.
TEST(Position, StickyGridItemsStayInTheGrid) {
  Page p("<div id=s><div id=g><i id=a></i><i id=b></i></div></div>",
      std::string(kBase) + "#s{width:100px;height:30px;overflow:hidden}#g{display:grid;grid-template-rows:40px 200px}"
                           "i{position:sticky;top:0;height:10px;align-self:start}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  EXPECT_EQ(shifted(s.fragments[p.el("#s")], 20)[s.fragments[p.el("#a")]], 20);
  EXPECT_EQ(shifted(s.fragments[p.el("#s")], 35)[s.fragments[p.el("#a")]], 35);
  EXPECT_EQ(shifted(s.fragments[p.el("#s")], 90)[s.fragments[p.el("#a")]], 90);
  EXPECT_EQ(shifted(s.fragments[p.el("#s")], 90)[s.fragments[p.el("#b")]], 50);
}

// The grid holds a sticky row as it holds the sticky group the row is in: the group's shift does not move it. A row is moved with its group and then by its own.
TEST(Position, StickyRowsOfAStickyGroupStayInTheGrid) {
  Page p("<div id=s><table><thead id=h><tr id=r><td></thead><tbody><tr><td></tbody></table><div></div></div>",
      std::string(kBase) + "#s{width:100px;height:30px;overflow:hidden}#s>div{height:300px}table{border-spacing:0}"
                           "td{padding:0;height:10px}tbody td{height:100px}#h{position:sticky;top:0}#r{position:sticky;top:5px}");
  Context cx(p);
  Seen s;
  ASSERT_NO_FATAL_FAILURE(s.lay(cx));
  const struct {
    double offset, group, row;
  } cases[] = {{0, 0, 5}, {40, 40, 5}, {105, 100, 0}, {200, 100, 0}};
  for (const auto & k : cases) {
    std::map<const GLAY_Fragment *, double> at = shifted(s.fragments[p.el("#s")], k.offset);
    EXPECT_EQ(at[s.fragments[p.el("#h")]], k.group) << k.offset;
    EXPECT_EQ(at[s.fragments[p.el("#r")]], k.row) << k.offset;
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// CSS Writing Modes 4, 8: the root element's used writing mode is the principal one, the body's where it has one, whatever
// the root's style says. A root that is out of flow is sized in it too, so it is laid out as if its style said so.
TEST(Position, ARootOutOfFlowHasThePrincipalWritingMode) {
  const char * roots[] = {"position:absolute", "position:fixed", "position:absolute;display:flex", "position:absolute;display:grid",
      "position:absolute;display:table", "position:absolute;columns:2", "position:absolute;right:10px;top:5px", "float:left"};
  for (const char * root : roots) {
    SCOPED_TRACE(root);
    std::vector<decltype(R(0, 0, 0, 0))> said[2];
    for (int own = 0; own < 2; own++) {
      Page p("<div id=a></div><div id=b></div>", std::string(kBase) + "html{" + root + "}" +
          (own ? "html{writing-mode:vertical-rl}" : "") + "body{writing-mode:vertical-rl}#a{width:30px;height:20px}#b{width:10px;height:40px}");
      Context cx(p);
      Seen s;
      ASSERT_NO_FATAL_FAILURE(s.lay(cx));
      said[own] = {s.at(p.el("#a")), s.at(p.el("#b"))};
    }
    EXPECT_EQ(said[0][0], said[1][0]);
    EXPECT_EQ(said[0][1], said[1][1]);
  }
}
