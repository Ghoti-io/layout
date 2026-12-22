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

// Flex containers and items, single line (CSS Flexbox 1, sections 4, 9.2 to 9.8; design.md section 14). Text is set in
// Ahem (ascent 0.8em, descent 0.2em, every glyph a 1em square) at 20px, so every expected length is worked by hand.

#include "../test_helpers.h"

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

// Every fragment that has a box, by its node and pseudo-element, in tree order; and each one's baselines.
struct Laid {
  std::map<std::pair<const void *, int>, std::vector<Rect>> rects;
  std::map<std::pair<const void *, int>, GLAY_Baselines> baselines;
  GLAY_LayoutResult * result = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  Laid(Laid && o) noexcept : rects(std::move(o.rects)), baselines(std::move(o.baselines)), result(o.result) {
    o.result = nullptr;
  }
  ~Laid() {
    glay_layout_result_unref(result);
  }
  // The `i`th fragment of the node's (or its pseudo-element's) boxes, in tree order; {0, 0, 0, 0} when there is none.
  Rect at(const void * n, int pseudo = GLAY_PSEUDO_NONE, size_t i = 0) const {
    auto it = rects.find({n, pseudo});
    if (it == rects.end() || it->second.size() <= i) {
      return Rect{0, 0, 0, 0};
    }
    return it->second[i];
  }
  size_t count(const void * n, int pseudo = GLAY_PSEUDO_NONE) const {
    auto it = rects.find({n, pseudo});
    return it == rects.end() ? 0 : it->second.size();
  }
  int32_t baseline(const void * n) const {
    auto it = baselines.find({n, GLAY_PSEUDO_NONE});
    if (it == baselines.end() || !it->second.has_first) {
      return -1;
    }
    return glay_unit_to_raw(it->second.first);
  }
  int32_t last_baseline(const void * n) const {
    auto it = baselines.find({n, GLAY_PSEUDO_NONE});
    if (it == baselines.end() || !it->second.has_last) {
      return -1;
    }
    return glay_unit_to_raw(it->second.last);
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
    if (b && glay_box_node(b) && !glay_box_anonymous(b)) {
      std::pair<const void *, int> key{glay_box_node(b), glay_box_pseudo(b)};
      out.rects[key].push_back(r);
      if (out.baselines.find(key) == out.baselines.end()) {
        out.baselines[key] = glay_fragment_baselines(k);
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


const std::string kBase = "body{font:20px/1 Ahem} .f{display:flex;width:300px} .f>div{min-width:0}";

// Lays out `body` under kBase and `sheet`; the boxes by element.
struct FlexPage {
  Page p;
  Context cx;
  Laid l;
  FlexPage(const std::string & body, const std::string & sheet, GLAY_Limits * limits = nullptr)
      : p(body, kBase + sheet), cx(p) {
    if (limits) {
      glay_context_destroy(cx.c);
      GLAY_ContextOptions o = glay_context_options_default();
      o.tree = p.t();
      o.registry = registry();
      o.fonts = glay_test_fonts(true);
      o.limits = limits;
      EXPECT_EQ(glay_context_create(&o, &cx.c, nullptr), GLAY_OK);
    }
  }
  GLAY_Result run(GLAY_Error * e) {
    GLAY_Environment env = viewport();
    return glay_context_layout(cx.c, &env, &l.result, e);
  }
  void lay_out() {
    ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  }
  Rect at(const char * id) const {
    return l.at(p.el(id));
  }
};

} // namespace

// The items' used widths of a one-line row, from the flex factors (CSS Flexbox 1, 9.7). Three equal items grown by
// 100px share it 2133, 2134, 2133 sixty-fourths: the remainder goes to the middle one, by round-to-nearest, halves up.
TEST(Flex, ResolvingFlexibleLengths) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  Case cases[] = {
      // Positive free space, by the grow factors.
      {"<div class=f><div id=a style='flex:1 1 0;height:10px'></div><div id=b style='flex:2 1 0;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 100, 10)}, {"#b", R(100, 0, 200, 10)}}},
      // Rounding: three equal items in 96px.
      {"<div class=f style='width:96px'><div id=a style='flex:1 1 0;height:10px'></div><div id=b style='flex:1 1 0;height:10px'></div>"
       "<div id=c style='flex:1 1 0;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 32, 10)}, {"#b", R(32, 0, 32, 10)}, {"#c", R(64, 0, 32, 10)}}},
      // Negative free space, by the scaled shrink factors: 400px of basis into 300px, the second item three times as
      // eager as the first, 100 * (200 * 1) / (200 * 1 + 200 * 3) off the first.
      {"<div class=f><div id=a style='flex-basis:200px;height:10px'></div><div id=b style='flex-basis:200px;flex-shrink:3;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 175, 10)}, {"#b", R(175, 0, 125, 10)}}},
      // A sum of grow factors below 1 gives out only that part of the free space.
      {"<div class=f><div id=a style='flex:0.2 1 0;height:10px'></div><div id=b style='flex:0.3 1 0;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 60, 10)}, {"#b", R(60, 0, 90, 10)}}},
      // A max-width freezes an item, and what it gives up goes to the others.
      {"<div class=f><div id=a style='flex:1 1 0;max-width:40px;height:10px'></div><div id=b style='flex:1 1 0;height:10px'></div>"
       "<div id=c style='flex:1 1 0;min-width:180px;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 40, 10)}, {"#b", R(40, 0, 80, 10)}, {"#c", R(120, 0, 180, 10)}}},
      // A min-width holds a shrinking item, and the other takes the rest of the loss.
      {"<div class=f style='width:100px'><div id=a style='flex:0 1 80px;min-width:70px;height:10px'></div><div id=b style='flex:0 1 80px;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 70, 10)}, {"#b", R(70, 0, 30, 10)}}},
      // A flex basis of 0 is a content box of 0 under either box-sizing: item a is 31px of margins, border and padding,
      // b 20px, and the 249px left is shared in halves.
      {"<div class=f><div id=a style='flex:1 0 0;padding:0 10px;border-left:5px solid;margin:0 3px;height:10px'></div>"
       "<div id=b style='flex:1 0 0;box-sizing:border-box;width:100px;padding:0 10px;height:10px'></div></div>", "",
          {{"#a", R(3, 0, 149.5, 10)}, {"#b", R(155.5, 0, 144.5, 10)}}},
      // A negative margin lets items overlap.
      {"<div class=f style='width:60px'><div id=a style='flex:0 0 40px;margin-right:-10px;height:10px'></div><div id=b style='flex:0 0 40px;height:10px'></div></div>", "",
          {{"#a", R(0, 0, 40, 10)}, {"#b", R(30, 0, 40, 10)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.body << " " << w.first;
    }
  }
}

// Each in-flow child, and each run of text, is an item; white space between them is none, and the properties of
// block layout that do not apply to a flex item do not.
TEST(Flex, GeneratingItems) {
  // Anonymous items for text around elements: "XX" (40px), the div, "XXX" (60px), the white space between dropped.
  FlexPage a("<div class=f id=c>XX<div id=a>Y</div>  <div id=b>Z</div> XXX </div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#a"), R(40, 0, 20, 20));
  EXPECT_EQ(a.at("#b"), R(60, 0, 20, 20));
  EXPECT_EQ(a.at("#c"), R(0, 0, 300, 20));
  // A float does not float, and clear and vertical-align do nothing: the items stay side by side.
  FlexPage b("<div class=f><div id=a style='float:right'>XX</div><div id=b style='clear:both;vertical-align:bottom'>Y</div></div>", "");
  ASSERT_NO_FATAL_FAILURE(b.lay_out());
  EXPECT_EQ(b.at("#a"), R(0, 0, 40, 20));
  EXPECT_EQ(b.at("#b"), R(40, 0, 20, 20));
  // display: contents gives its children as items of the container.
  FlexPage c("<div class=f><div style='display:contents'><div id=a>YY</div>text<div id=b>Z</div></div><div id=c>W</div></div>", "");
  ASSERT_NO_FATAL_FAILURE(c.lay_out());
  EXPECT_EQ(c.at("#a"), R(0, 0, 40, 20));
  EXPECT_EQ(c.at("#b"), R(120, 0, 20, 20));
  EXPECT_EQ(c.at("#c"), R(140, 0, 20, 20));
  // ::before and ::after are items.
  FlexPage d("<div class=f id=c><div id=a>Y</div></div>", ".f::before{content:'B'} .f::after{content:'AA'}");
  ASSERT_NO_FATAL_FAILURE(d.lay_out());
  EXPECT_EQ(d.at("#a"), R(20, 0, 20, 20));
  EXPECT_EQ(d.l.at(d.p.el("#c"), GLAY_PSEUDO_AFTER), R(40, 0, 40, 20));
  // Margins do not collapse: not with the container's, not between items, not through an item.
  FlexPage e("<div class=f id=c style='margin-top:10px'><div id=a style='margin:10px 4px'>X</div></div>", "");
  ASSERT_NO_FATAL_FAILURE(e.lay_out());
  EXPECT_EQ(e.at("#c"), R(0, 10, 300, 40));
  EXPECT_EQ(e.at("#a"), R(4, 20, 20, 20));
  // A run of nothing but white space is not rendered, preserved or not (CSS Flexbox 1, 4).
  FlexPage f("<div class=f id=c style='white-space:pre'>  <div id=a>X</div>\n<div id=b>Y</div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(0, 0, 20, 20));
  EXPECT_EQ(f.at("#b"), R(20, 0, 20, 20));
}

// An item of automatic height stretches to the line, within its min and max heights, and its stretched size is
// definite to what it holds (CSS Flexbox 1, 9.4 and 9.8).
TEST(Flex, TheCrossSizeAndStretch) {
  FlexPage a("<div class=f id=c><div id=a>XX XX</div><div id=b style='height:50px'></div><div id=d></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#c"), R(0, 0, 300, 50));
  EXPECT_EQ(a.at("#a").h, px(50));
  EXPECT_EQ(a.at("#d").h, px(50));
  FlexPage b("<div class=f id=c style='height:80px'><div id=a style='margin:5px 0;padding:2px'><div id=i style='height:50%'></div></div>"
             "<div id=b style='max-height:30px'></div><div id=d style='height:10px'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(b.lay_out());
  EXPECT_EQ(b.at("#a"), R(0, 5, 4, 70));
  EXPECT_EQ(b.at("#i").h, px(33)); // half of the stretched content height, 66px
  EXPECT_EQ(b.at("#b").h, px(30));
  EXPECT_EQ(b.at("#d").h, px(10));
}

// The main-start edge by flex-direction and direction: a reversed row starts at the inline end, a right-to-left one at
// the right edge, both reversed again at the left; the margins are physical and stay with their sides (CSS Flexbox 1,
// 5.1 and 9.5).
TEST(Flex, RowDirections) {
  const char * items = "<div id=a style='width:50px;height:10px;margin:0 7px 0 3px'></div><div id=b style='width:80px;height:20px'></div>";
  struct Case {
    const char * sheet;
    Rect a, b;
  } cases[] = {
      {"", R(3, 0, 50, 10), R(60, 0, 80, 20)},
      {".f{flex-direction:row-reverse}", R(243, 0, 50, 10), R(160, 0, 80, 20)},
      {".f{direction:rtl}", R(243, 0, 50, 10), R(160, 0, 80, 20)},
      {".f{direction:rtl;flex-direction:row-reverse}", R(3, 0, 50, 10), R(60, 0, 80, 20)},
      // Overflowing a reversed row, the items run off the main-end edge, the left: the first at the right, the second left of 0.
      {".f{flex-direction:row-reverse;width:100px}.f>div{flex:0 0 80px}", R(13, 0, 80, 10), R(-70, 0, 80, 20)},
  };
  for (const Case & k : cases) {
    FlexPage f(std::string("<div class=f>") + items + "</div>", k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a"), k.a) << k.sheet;
    EXPECT_EQ(f.at("#b"), k.b) << k.sheet;
  }
}

// A column's main axis is the block axis: the items flex in the height of a definite container, a container of
// automatic height takes its items' (held to its min and max) and its items flex within that, and the reverse starts
// at the bottom.
TEST(Flex, Columns) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  Case cases[] = {
      {"<div class=f id=c><div id=a style='flex:1 1 0'></div><div id=b style='flex:2 1 0'></div></div>", ".f{flex-direction:column;width:100px;height:300px}",
          {{"#a", R(0, 0, 100, 100)}, {"#b", R(0, 100, 100, 200)}, {"#c", R(0, 0, 100, 300)}}},
      // An automatic height: 30px, two lines of text at the stretched width (40px), and a flex basis of 25px.
      {"<div class=f id=c><div id=a style='height:30px'></div><div id=b>XX XX XX</div><div id=d style='flex-basis:25px'></div></div>",
          ".f{flex-direction:column;width:100px}",
          {{"#a", R(0, 0, 100, 30)}, {"#b", R(0, 30, 100, 40)}, {"#d", R(0, 70, 100, 25)}, {"#c", R(0, 0, 100, 95)}}},
      // A min-height the items grow into, 90px shared 1:2.
      {"<div class=f id=c><div id=a style='height:30px;flex-grow:1'></div><div id=b style='height:30px;flex-grow:2'></div></div>",
          ".f{flex-direction:column;width:100px;min-height:150px}",
          {{"#a", R(0, 0, 100, 60)}, {"#b", R(0, 60, 100, 90)}, {"#c", R(0, 0, 100, 150)}}},
      // A max-height they shrink into: 30 and 60 lose 30 between them in proportion to their sizes.
      {"<div class=f id=c><div id=a style='height:30px'></div><div id=b style='height:60px'></div></div>",
          ".f{flex-direction:column;width:100px;max-height:60px}",
          {{"#a", R(0, 0, 100, 20)}, {"#b", R(0, 20, 100, 40)}, {"#c", R(0, 0, 100, 60)}}},
      // An item's automatic minimum is its content: two lines of 20px, though the container is 30px.
      {"<div class=f id=c><div id=a>XXXXXX XXXXX</div></div>", ".f{flex-direction:column;width:100px;height:30px}",
          {{"#a", R(0, 0, 100, 40)}}},
      // Reversed, from the bottom: the first item last, its margins with it.
      {"<div class=f id=c><div id=a style='height:10px;margin:2px 0 3px'></div><div id=b style='height:20px;flex-grow:1'></div></div>",
          ".f{flex-direction:column-reverse;width:100px;height:100px}",
          {{"#a", R(0, 87, 100, 10)}, {"#b", R(0, 0, 100, 85)}}},
      // The cross size: a width, a max-width, a fit-content width for align-self: flex-start, and a left margin.
      {"<div class=f id=c><div id=a style='width:40px;height:10px'></div><div id=b style='align-self:flex-start;height:10px'>XX</div>"
       "<div id=d style='max-width:60px;height:10px;margin-left:5px'></div></div>",
          ".f{flex-direction:column;width:100px}",
          {{"#a", R(0, 0, 40, 10)}, {"#b", R(0, 10, 40, 10)}, {"#d", R(5, 20, 60, 10)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.body << " " << k.sheet << " " << w.first;
    }
  }
}

// Writing modes: the main axis of a row is the container's inline axis, wherever that runs, and cross-start is its
// block-start edge (CSS Flexbox 1, 5.1).
TEST(Flex, WritingModes) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  const char * two = "<div class=f><div id=a style='flex:1 1 0;width:20px'></div><div id=b style='flex:2 1 0;width:30px'></div></div>";
  Case cases[] = {
      // Vertical-rl: the row runs down from the top, cross-start at the right edge.
      {two, ".f{writing-mode:vertical-rl;height:300px;width:100px}", {{"#a", R(80, 0, 20, 100)}, {"#b", R(70, 100, 30, 200)}}},
      // Vertical-lr: cross-start at the left edge.
      {two, ".f{writing-mode:vertical-lr;height:300px;width:100px}", {{"#a", R(0, 0, 20, 100)}, {"#b", R(0, 100, 30, 200)}}},
      // Sideways-lr runs the inline axis upward: the row starts at the bottom.
      {two, ".f{writing-mode:sideways-lr;height:300px;width:100px}", {{"#a", R(0, 200, 20, 100)}, {"#b", R(0, 0, 30, 200)}}},
      // A column in vertical-rl runs the block axis, which goes leftward from the right edge.
      {"<div class=f><div id=a style='flex:1 1 0'></div><div id=b style='flex:2 1 0'></div></div>",
          ".f{writing-mode:vertical-rl;flex-direction:column;height:100px;width:300px}", {{"#a", R(200, 0, 100, 100)}, {"#b", R(0, 0, 200, 100)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.sheet << " " << w.first;
    }
  }
}

// Auto margins share the positive free space equally before anything else, and an overflowing item ignores them
// (CSS Flexbox 1, 8.1 and 9.5).
TEST(Flex, AutoMargins) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  Case cases[] = {
      {"<div class=f><div id=a style='width:50px;height:10px'></div><div id=b style='width:50px;height:10px;margin-left:auto'></div></div>", "",
          {{"#a", R(0, 0, 50, 10)}, {"#b", R(250, 0, 50, 10)}}},
      {"<div class=f><div id=a style='width:50px;height:10px;margin:0 auto'></div></div>", "", {{"#a", R(125, 0, 50, 10)}}},
      // Three margins, 180px of free space, 60px each.
      {"<div class=f><div id=a style='width:60px;height:10px;margin:0 auto'></div><div id=b style='width:60px;height:10px;margin-left:auto'></div></div>", "",
          {{"#a", R(60, 0, 60, 10)}, {"#b", R(240, 0, 60, 10)}}},
      // Overflowing: the margins are 0.
      {"<div class=f><div id=a style='flex:0 0 80px;height:10px;margin:0 auto'></div><div id=b style='flex:0 0 60px;height:10px;margin-left:auto'></div></div>",
          ".f{width:100px}", {{"#a", R(0, 0, 80, 10)}, {"#b", R(80, 0, 60, 10)}}},
      // The cross axis: they take the line's free space instead of the stretch, and an item with one is not stretched.
      {"<div class=f style='height:100px'><div id=a style='width:50px;height:10px;margin:auto 0'></div>"
       "<div id=b style='width:50px;margin-top:auto;height:20px'></div><div id=c style='width:50px'></div></div>", "",
          {{"#a", R(0, 45, 50, 10)}, {"#b", R(50, 80, 50, 20)}, {"#c", R(100, 0, 50, 100)}}},
      // In a column, main-axis margins split what the items leave; reversed, from the bottom.
      {"<div class=f><div id=a style='height:30px;margin-top:auto'></div><div id=b style='height:30px;margin-bottom:auto'></div></div>",
          ".f{flex-direction:column;width:100px;height:200px}", {{"#a", R(0, 70, 100, 30)}, {"#b", R(0, 100, 100, 30)}}},
      {"<div class=f><div id=a style='height:30px;margin-top:auto'></div><div id=b style='height:30px;margin-bottom:auto'></div></div>",
          ".f{flex-direction:column-reverse;width:100px;height:200px}", {{"#a", R(0, 170, 100, 30)}, {"#b", R(0, 0, 100, 30)}}},
      // A column's cross margins are the inline ones.
      {"<div class=f><div id=a style='height:30px;width:40px;margin:0 70px 0 auto'></div><div id=b style='height:30px;width:40px;margin:auto'></div></div>",
          ".f{flex-direction:column;width:100px}", {{"#a", R(0, 0, 40, 30)}, {"#b", R(30, 30, 40, 30)}}},
      // Three margins in 170px of free space: 3626.67 units of 1/64 px each, the running total rounded to the nearest
      // unit as Chromium does (the text leaves it open): 3627, 3626 and 3627.
      {"<div class=f><div id=a style='width:10px;height:10px;margin-left:auto'></div><div id=b style='width:10px;height:10px;margin-left:auto'></div>"
       "<div id=c style='width:10px;height:10px;margin-left:auto'></div></div>", ".f{width:200px}",
          {{"#a", R(3627 / 64.0, 0, 10, 10)}, {"#b", R(7893 / 64.0, 0, 10, 10)}, {"#c", R(190, 0, 10, 10)}}},
      // A reversed row: the margin of the first item that lies toward the main end.
      {"<div class=f><div id=a style='width:50px;height:10px;margin-left:auto'></div><div id=b style='width:50px;height:10px;margin-right:auto'></div></div>",
          ".f{flex-direction:row-reverse}", {{"#a", R(250, 0, 50, 10)}, {"#b", R(0, 0, 50, 10)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.body << " " << k.sheet << " " << w.first;
    }
  }
}

// Multi-line containers (CSS Flexbox 1, 9.3 and 9.4, 8.4): lines, their cross sizes, wrap-reverse, align-content, gaps and
// order. Every figure is one both pinned browsers agree on (the corpus cases flex-wrap-*, flex-gaps and flex-order).
TEST(Flex, MultiLine) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  const char * four = "<div class=f><div id=a style='width:100px;height:10px'></div><div id=b style='width:100px;height:20px'></div>"
                      "<div id=c style='width:100px;height:30px'></div><div id=d style='width:100px;height:5px'></div></div>";
  Case cases[] = {
      // Three items fill the line, the fourth wraps below the tallest of them.
      {four, ".f{flex-wrap:wrap}", {{"#a", R(0, 0, 100, 10)}, {"#c", R(200, 0, 100, 30)}, {"#d", R(0, 30, 100, 5)}, {".f", R(0, 0, 300, 35)}}},
      // wrap-reverse: the first line is at the bottom, and an item that does not stretch sits at the cross-start edge.
      {four, ".f{flex-wrap:wrap-reverse}", {{"#a", R(0, 25, 100, 10)}, {"#c", R(200, 5, 100, 30)}, {"#d", R(0, 0, 100, 5)}}},
      // A definite height is shared by the lines, 150px more to each of two lines than they need: 75 apiece.
      {four, ".f{flex-wrap:wrap;height:200px;width:200px}", {{"#c", R(0, 95, 100, 30)}, {"#a", R(0, 0, 100, 10)}, {"#d", R(100, 95, 100, 5)}}},
      {four, ".f{flex-wrap:wrap;height:200px;width:200px;align-content:space-between}", {{"#a", R(0, 0, 100, 10)}, {"#c", R(0, 170, 100, 30)}}},
      {four, ".f{flex-wrap:wrap;height:200px;width:200px;align-content:center}", {{"#a", R(0, 75, 100, 10)}, {"#c", R(0, 95, 100, 30)}}},
      {four, ".f{flex-wrap:wrap;height:200px;width:200px;align-content:flex-end}", {{"#a", R(0, 150, 100, 10)}, {"#c", R(0, 170, 100, 30)}}},
      // Overflowing lines: space-around falls back to a safe center, which is the start edge.
      {four, ".f{flex-wrap:wrap;height:30px;width:200px;align-content:space-around}", {{"#a", R(0, 0, 100, 10)}, {"#c", R(0, 20, 100, 30)}}},
      // Gaps: the column-gap is in the fit (100 + 10 + 100 + 10 + 80 = 300) and out of the free space; the row-gap separates lines.
      {"<div class=f><div id=a style='width:100px;height:10px'></div><div id=b style='width:100px;height:10px'></div>"
       "<div id=c style='flex:1;height:20px'></div><div id=d style='width:100px;height:10px'></div></div>",
          ".f{flex-wrap:wrap;column-gap:10px;row-gap:7px}",
          {{"#b", R(110, 0, 100, 10)}, {"#c", R(220, 0, 80, 20)}, {"#d", R(0, 27, 100, 10)}, {".f", R(0, 0, 300, 37)}}},
      // A percentage column-gap is of the content width (21px) and breaks the line; the row-gap of an auto-height container is 0.
      {four, ".f{flex-wrap:wrap;gap:10%;width:210px}", {{"#b", R(0, 10, 100, 20)}, {"#c", R(0, 30, 100, 30)}}},
      // order: ascending, ties in document order, and the container's lines follow it.
      {"<div class=f><div id=a style='width:50px;height:10px;order:2'></div><div id=b style='width:60px;height:10px;order:-1'></div>"
       "<div id=c style='width:70px;height:10px'></div><div id=d style='width:30px;height:10px;order:2'></div></div>",
          "", {{"#b", R(0, 0, 60, 10)}, {"#c", R(60, 0, 70, 10)}, {"#a", R(130, 0, 50, 10)}, {"#d", R(180, 0, 30, 10)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.sheet << " " << w.first;
    }
  }
}

// Collapsed items (CSS Flexbox 1, 4.4 and 9.4 step 10): the container is laid out once with the item, then again with it at
// zero main size and ignored but for its strut, which a line is at least as tall as; the lines are collected again.
TEST(Flex, CollapsedItems) {
  struct Case {
    const char * body;
    const char * sheet;
    std::vector<std::pair<const char *, Rect>> want;
  };
  const char * three = "<div class=f><div id=a style='width:100px;height:10px'></div><div id=b style='width:100px;height:30px;visibility:collapse'></div>"
                       "<div id=c style='width:100px;height:10px'></div></div>";
  Case cases[] = {
      // The strut keeps the container 30px tall; the item after the collapsed one moves up to its place.
      {three, "", {{"#a", R(0, 0, 100, 10)}, {"#b", R(100, 0, 0, 30)}, {"#c", R(100, 0, 100, 10)}, {".f", R(0, 0, 300, 30)}}},
      // Flexible lengths are resolved without it.
      {"<div class=f><div id=a style='flex:1;height:10px'></div><div id=b style='flex:1;height:30px;visibility:collapse'></div>"
       "<div id=c style='flex:1;height:10px'></div></div>", "", {{"#a", R(0, 0, 150, 10)}, {"#c", R(150, 0, 150, 10)}}},
      // Lines are collected again: the third item now fits the first line, and the strut is the first line's old height.
      {"<div class=f style='flex-wrap:wrap'><div id=a style='width:100px;height:10px'></div><div id=b style='width:100px;height:10px'></div>"
       "<div id=c style='width:100px;height:25px;visibility:collapse'></div><div id=d style='width:100px;height:10px'></div></div>", "",
          {{"#d", R(200, 0, 100, 10)}, {".f", R(0, 0, 300, 25)}}},
      // Gaps and margins of a collapsed item are not there.
      {three, ".f{column-gap:10px}.f>div:nth-child(2){margin:0 5px}", {{"#c", R(110, 0, 100, 10)}}},
  };
  for (const Case & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    for (const auto & w : k.want) {
      EXPECT_EQ(f.at(w.first), w.second) << k.sheet << " " << w.first;
    }
  }
}

// A flexed main size is definite to an item's content when its container's main size or its own flex basis is, and
// only then (CSS Flexbox 1, 9.8): the percentage height of a child of the item resolves in those cases only.
TEST(Flex, DefiniteSizes) {
  const char * body = "<div class=f><div id=a><div id=i style='height:50%;min-height:10px'></div></div></div>";
  struct Case {
    const char * sheet;
    int a_height, i_height;
  } cases[] = {
      // An indefinite container and a percentage basis, which is then the content size: indefinite after flexing.
      {".f{flex-direction:column;width:100px;min-height:100px}.f>div{flex:1}", 100, 10},
      // A definite basis makes the flexed size definite, in an indefinite container.
      {".f{flex-direction:column;width:100px;min-height:100px}.f>div{flex:1 1 40px}", 100, 50},
      // A definite container makes it so whatever the basis.
      {".f{flex-direction:column;width:100px;height:100px}.f>div{flex:1}", 100, 50},
      // A row's stretched cross size is definite.
      {".f{height:100px}", 100, 50},
  };
  for (const Case & k : cases) {
    FlexPage f(body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").h, px(k.a_height)) << k.sheet;
    EXPECT_EQ(f.at("#i").h, px(k.i_height)) << k.sheet;
  }
}

// max_flex_items bounds the items of one container.
TEST(Flex, MaxFlexItems) {
  GLAY_Limits limits = {};
  limits.max_flex_items = 3;
  for (int n : {3, 4}) {
    std::string body = "<div class=f>";
    for (int i = 0; i < n; i++) {
      body += "<div style='height:10px'></div>";
    }
    FlexPage f(body + "</div>", "", &limits);
    GLAY_Error e{};
    GLAY_Result r = f.run(&e);
    if (n == 3) {
      EXPECT_EQ(r, GLAY_OK);
    }
    else {
      EXPECT_EQ(r, GLAY_ERR_LIMIT);
      ASSERT_NE(e.field, nullptr);
      EXPECT_STREQ(e.field, "max_flex_items");
    }
  }
}

// The items of each line of a row, by their ids "i0" on: a line is the items with one `y`.
static std::vector<size_t> line_lengths(const FlexPage & f, size_t n) {
  std::vector<size_t> out;
  int32_t y = INT32_MIN;
  for (size_t i = 0; i < n; i++) {
    Rect r = f.at(("#i" + std::to_string(i)).c_str());
    if (out.empty() || r.y != y) {
      out.push_back(0);
      y = r.y;
    }
    out.back()++;
  }
  return out;
}

static std::string balance_page(const std::vector<int> & widths, const std::vector<std::string> & extra = {}) {
  std::string body = "<div class=f id=c>";
  for (size_t i = 0; i < widths.size(); i++) {
    body += "<div id=i" + std::to_string(i) + " style='height:10px;flex:none;width:" + std::to_string(widths[i]) + "px;" +
            (i < extra.size() ? extra[i] : std::string()) + "'></div>";
  }
  return body + "</div>";
}

// The division `flex-wrap: balance` makes, found by trying every one: exactly `lines` lines, a line of more than one item no
// longer than `limit`, the least sum of squared differences from the limit, and of those the fullest first line, then
// second, and so on.
static std::vector<size_t> brute_balance(const std::vector<int> & w, int gap, int limit, size_t lines) {
  std::vector<size_t> best, at;
  long long best_cost = -1;
  std::function<void(size_t, long long)> go = [&](size_t i, long long cost) {
    if (at.size() == lines) {
      if (i == w.size() && (best_cost < 0 || cost < best_cost || (cost == best_cost && at > best))) {
        best_cost = cost;
        best = at;
      }
      return;
    }
    long long len = -gap;
    for (size_t j = i; j < w.size(); j++) {
      len += w[j] + gap;
      if (j > i && len > limit) {
        break;
      }
      at.push_back(j - i + 1);
      go(j + 1, cost + (len - limit) * (len - limit));
      at.pop_back();
    }
  };
  go(0, 0);
  return best;
}

// Random item sizes, zero and overflowing ones among them, with and without gaps and a minimum line count, against trying
// every division.
TEST(Flex, BalanceAgreesWithEveryDivisionTried) {
  unsigned seed = 1;
  auto next = [&](unsigned m) {
    seed = seed * 1103515245u + 12345u;
    return (seed >> 16) % m;
  };
  for (int round = 0; round < 300; round++) {
    size_t n = 2 + next(11);
    int gap = next(3) == 0 ? 7 : 0;
    std::vector<int> w;
    for (size_t i = 0; i < n; i++) {
      unsigned kind = next(8);
      w.push_back(kind == 0 ? 0 : kind == 1 ? 130 : kind < 5 ? 20 : (int)next(90));
    }
    size_t greedy = 1;
    int len = w[0];
    for (size_t i = 1; i < n; i++) {
      if (len + gap + w[i] > 100) {
        greedy++;
        len = w[i];
      }
      else {
        len += gap + w[i];
      }
    }
    size_t minimum = next(2) ? 1 : 1 + next((unsigned)n + 2);
    size_t lines = std::max(greedy, std::min(minimum, n));
    FlexPage f(balance_page(w), ".f{width:100px;flex-wrap:balance;column-gap:" + std::to_string(gap) +
                                    "px;flex-line-count:" + std::to_string(minimum) + "}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    std::string what = "gap " + std::to_string(gap) + " count " + std::to_string(minimum) + ":";
    for (int x : w) {
      what += " " + std::to_string(x);
    }
    EXPECT_EQ(line_lengths(f, n), brute_balance(w, gap, 100, lines)) << what;
  }
}

// What no browser has: `wrap-before` and `wrap-after` in a balancing container. A forced break is kept, and the lines
// balanced about it; an avoided one is made only where the lines cannot be had without it.
TEST(Flex, BalanceKeepsForcedBreaksAndAvoidsAvoidedOnes) {
  struct Case {
    std::vector<std::string> extra;
    int count;
    std::vector<size_t> want;
  } cases[] = {
      // Six 30px items in 100px: two lines of three.
      {{}, 1, {3, 3}},
      // Forced before the second: it stands alone, and the five after take two more lines.
      {{"", "wrap-before:flex"}, 1, {1, 3, 2}},
      // Forced after the fourth, with three lines asked for: of the four before it, two and two.
      {{"", "", "", "wrap-after:flex"}, 3, {2, 2, 2}},
      // A break before the fourth is avoided, where filling lines in turn breaks: it breaks one item earlier, which makes
      // three lines, and they are balanced.
      {{"", "", "", "wrap-before:avoid"}, 1, {2, 2, 2}},
      // Every break is avoided, and four lines are asked for: they are made all the same.
      {{"", "wrap-before:avoid", "wrap-before:avoid", "wrap-before:avoid", "wrap-before:avoid", "wrap-before:avoid"}, 4,
          {2, 2, 1, 1}},
  };
  for (const Case & k : cases) {
    FlexPage f(balance_page({30, 30, 30, 30, 30, 30}, k.extra),
        ".f{width:100px;flex-wrap:balance;flex-line-count:" + std::to_string(k.count) + "}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(line_lengths(f, 6), k.want) << (k.extra.empty() ? "" : k.extra.back()) << " " << k.count;
  }
}

// A collapsed item is no item of the balanced lines: it has no size and no gap, and leaves its strut.
TEST(Flex, BalanceWithoutCollapsedItems) {
  FlexPage f(balance_page({40, 40, 40, 40}, {"", "visibility:collapse;height:30px"}),
      ".f{width:100px;flex-wrap:balance}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  // [40, -, 40][40]: the tie of 80 and 40 goes to the fuller first line, which the strut makes 30px tall.
  EXPECT_EQ(f.at("#i2"), R(40, 0, 40, 10));
  EXPECT_EQ(f.at("#i3"), R(0, 30, 40, 10));
}

// A container of many items and many lines, which the search for the lines' price goes a long way for, against the
// division found a line at a time from the end (a line of 100px holds few items, so this is quick).
TEST(Flex, BalanceOfManyItems) {
  const size_t n = 2000, lines = 1200;
  std::vector<int> w(n, 30);
  for (size_t i = 0; i < n; i += 7) {
    w[i] = 0;
  }
  // cost[k][i] is the least sum of squared differences for items i on in k lines; next[k][i] the furthest first break.
  std::vector<long long> before(n + 1, -1), cost;
  std::vector<std::vector<uint16_t>> next(lines + 1, std::vector<uint16_t>(n + 1, 0));
  before[n] = 0;
  for (size_t k = 1; k <= lines; k++) {
    cost.assign(n + 1, -1);
    for (size_t i = 0; i < n; i++) {
      long long len = 0;
      for (size_t j = i; j < n; j++) {
        len += w[j];
        if (j > i && len > 100) {
          break;
        }
        if (before[j + 1] >= 0) {
          long long c = before[j + 1] + (100 - len) * (100 - len);
          if (cost[i] < 0 || c <= cost[i]) {
            cost[i] = c;
            next[k][i] = static_cast<uint16_t>(j + 1);
          }
        }
      }
    }
    before = cost;
  }
  std::vector<size_t> want;
  for (size_t i = 0, k = lines; k > 0; k--) {
    want.push_back(next[k][i] - i);
    i = next[k][i];
  }
  FlexPage f(balance_page(w), ".f{width:100px;flex-wrap:balance;flex-line-count:1200}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(line_lengths(f, n), want);
}

// What is not built is refused by name, never laid out wrongly.
TEST(Flex, UnbuiltFeaturesAreRefused) {
  struct Case {
    const char * sheet;
    const char * feature;
  } cases[] = {
      {".f{display:grid-lanes}", "grid-lanes"},
  };
  for (const Case & k : cases) {
    Page p("<div class=f><div>X</div></div>", kBase + k.sheet);
    Context cx(p);
    GLAY_Environment env = viewport();
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    GLAY_Result r = glay_context_layout(cx.c, &env, &res, &e);
    glay_layout_result_unref(res);
    EXPECT_NE(r, GLAY_OK) << k.sheet;
    EXPECT_EQ(r, GLAY_ERR_UNSUPPORTED) << k.sheet;
    ASSERT_NE(e.field, nullptr) << k.sheet;
    EXPECT_NE(std::string(e.field).find(k.feature), std::string::npos) << k.sheet << ": " << e.field;
  }
}

// The initial values, and the properties CSS says do not apply to a single-line flex container or its items, are
// laid out as the initial ones (so the refusals above refuse nothing that is built).
TEST(Flex, InitialAndInapplicablePropertiesAreLaidOut) {
  const char * body = "<div class=f><div id=a style='width:50px;height:10px'>X</div><div id=b style='width:60px;height:10px'></div></div>";
  const char * sheets[] = {
      "",
      ".f{flex-wrap:nowrap;gap:normal;row-gap:normal;column-gap:normal;flex-flow:row nowrap;flex-line-count:auto}",
      ".f>div{order:0}",
      // The legacy box's properties have no effect on a box that is not one.
      ".f>div{-webkit-box-flex:1;-webkit-box-ordinal-group:2}",
      ".f{-webkit-box-pack:center;-webkit-box-align:center;-webkit-box-orient:vertical;-webkit-box-direction:reverse}",
      // "This property has no effect on a single-line flex container" (css-flexbox-1 8.4).
      ".f{height:100px;align-content:center}",
      ".f{height:100px;align-content:flex-end}",
      // justify-self and justify-items "do not apply to flex items" (css-align-3, 6.1 and 6.2).
      ".f>div{justify-self:center}",
      ".f{justify-items:center}",
      // float, clear and vertical-align "do not apply" to flex items (css-flexbox-1, 4).
      ".f>div{float:right;clear:both;vertical-align:middle}",
  };
  for (const char * sheet : sheets) {
    FlexPage f(body, sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << sheet;
    EXPECT_EQ(f.at("#a"), R(0, 0, 50, 10)) << sheet;
    EXPECT_EQ(f.at("#b"), R(50, 0, 60, 10)) << sheet;
  }
}

// An item whose inline axis is its container's block axis (CSS Writing Modes 4, 7.3): in a row its cross size is its
// fit-content inline size and its main size its content's block size; in a column the other way round. The figures are both
// pinned browsers' (the corpus's flex-orthogonal cases).
TEST(Flex, OrthogonalItemsInARow) {
  // Stretched to a definite height; a narrow item's height leaves its text to wrap.
  FlexPage f("<div class=f style='height:120px'><div id=a>XXXX XXX</div><div id=b style='height:40px'>XX XX XX XX</div></div>",
      "body{font-size:10px}.f>div{writing-mode:vertical-rl}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(0, 0, 10, 120));
  EXPECT_EQ(f.at("#b"), R(10, 0, 40, 40));
  // An automatic height: the items' fit-content heights, which the line takes.
  FlexPage g("<div class=f id=c><div id=a>XXXX XXX</div><div id=b>XX XX XX XX</div></div>",
      "body{font-size:10px}.f>div{writing-mode:vertical-rl}");
  ASSERT_NO_FATAL_FAILURE(g.lay_out());
  EXPECT_EQ(g.at("#c").h, px(110));
  EXPECT_EQ(g.at("#a"), R(0, 0, 10, 110));
  EXPECT_EQ(g.at("#b"), R(10, 0, 10, 110));
}

TEST(Flex, OrthogonalItemsInAColumnAndInAnIntrinsicContainer) {
  // The main axis is the item's inline axis: the two shrink from their fit-content heights of 80 and 110 to fill 114px.
  FlexPage f("<div class=f style='height:114px'><div id=a>XXXX XXX</div><div id=b>XX XX XX XX</div></div>",
      "body{font-size:10px}.f{flex-direction:column;width:200px}.f>div{writing-mode:vertical-rl}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(0, 0, 200, 48));
  EXPECT_EQ(f.at("#b"), R(0, 48, 200, 66));
  // A row inline-flex is as wide as its items' block sizes, at their heights in the container's 100px.
  FlexPage g("<div id=c style='display:inline-flex;height:100px;vertical-align:top'><div id=a>XXXX XXX</div>"
             "<div id=b>XX XX XX XX</div></div>", "body{font-size:10px}#c>div{writing-mode:vertical-rl}");
  ASSERT_NO_FATAL_FAILURE(g.lay_out());
  EXPECT_EQ(g.at("#c").w, px(30));
  EXPECT_EQ(g.at("#a").w, px(10));
  EXPECT_EQ(g.at("#b").w, px(20));
}

// A row's main size is definite (its inline size), so an orthogonal item flexed to it gives its content's percentages a
// basis, whatever the container's block size is.
TEST(Flex, AnOrthogonalItemsFlexedMainSizeIsDefinite) {
  FlexPage f("<div><div class=f style='writing-mode:vertical-rl;width:auto;height:100px'><div style='writing-mode:"
             "horizontal-tb;flex-grow:1'><div id=s style='height:100%'></div></div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#s").h, px(100));
}

// Baseline alignment in a row: an orthogonal item has no baseline along the cross axis and one is synthesized from the
// bottom of its border box, which the horizontal item's text is aligned to.
TEST(Flex, OrthogonalItemsTakeASynthesizedBaseline) {
  FlexPage f("<div class=f style='height:120px;align-items:baseline'><div id=a style='writing-mode:vertical-rl'>XXXX XXX</div>"
             "<div id=b>XX XX</div></div>", "body{font-size:10px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(0, 0, 10, 80));
  EXPECT_EQ(f.at("#b").y, px(72));
}

// The automatic minimum size is zero for an item whose overflow is scrollable in the container's main axis, and its
// content size where that axis' overflow is `visible` or `clip`, whatever the other axis' is (CSS Flexbox 1, 4.5).
TEST(Flex, AutomaticMinimumReadsTheMainAxisOverflow) {
  // kBase zeroes the minimum of every item; this test needs the automatic one.
  const std::string kAuto = ".f>div{min-width:auto;min-height:auto}";
  struct Case {
    const char * sheet; // item #a's style; #b is the plain 100px-wide item next to it
    int32_t a_width;
  } rows[] = {
      {"#a{overflow-x:hidden}", 0},
      {"#a{overflow-x:scroll}", 0},
      {"#a{overflow-x:auto}", 0},
      {"#a{overflow-y:hidden}", 0},           // a visible axis beside a scrolling one computes to auto (css-overflow-3),
      {"#a{overflow-y:clip}", 100},           // but beside clip it stays visible,
      {"#a{overflow-x:clip;overflow-y:hidden}", 100}, // clip does not scroll,
      {"#a{overflow-x:clip}", 100},
      {"#a{overflow-x:hidden;overflow-y:clip}", 0},
  };
  const char * body = "<div class=f style='width:20px'><div id=a><div style='width:100px;height:10px'></div></div>"
                      "<div id=b><div style='width:100px;height:10px'></div></div></div>";
  for (const Case & k : rows) {
    FlexPage f(body, kAuto + k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << k.sheet;
    EXPECT_EQ(f.at("#a").w, px(k.a_width)) << k.sheet;
  }
  // In a column the block axis is the main axis.
  const char * column = "<div class=f style='flex-direction:column;height:20px'><div id=a><div style='width:10px;height:100px'></div></div>"
                        "<div id=b><div style='width:10px;height:100px'></div></div></div>";
  Case columns[] = {{"#a{overflow-y:hidden}", 0}, {"#a{overflow-x:clip}", 100}, {"#a{overflow-y:clip;overflow-x:hidden}", 100}};
  for (const Case & k : columns) {
    FlexPage f(column, kAuto + k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << k.sheet;
    EXPECT_EQ(f.at("#a").h, px(k.a_width)) << k.sheet;
  }
  // In a vertical writing mode the main axis of a row is vertical.
  FlexPage v("<div class=f style='writing-mode:vertical-rl;height:20px'><div id=a><div style='width:10px;height:100px'></div></div>"
             "<div id=b><div style='width:10px;height:100px'></div></div></div>",
      kAuto + "#a{overflow-y:hidden}");
  ASSERT_NO_FATAL_FAILURE(v.lay_out());
  EXPECT_EQ(v.at("#a").h, px(0));
  FlexPage w("<div class=f style='writing-mode:vertical-rl;height:20px'><div id=a><div style='width:10px;height:100px'></div></div>"
             "<div id=b><div style='width:10px;height:100px'></div></div></div>",
      kAuto + "#a{overflow-x:clip}");
  ASSERT_NO_FATAL_FAILURE(w.lay_out());
  EXPECT_EQ(w.at("#a").h, px(100));
}

// Quirks mode (Quirks 3.5, the percentage height calculation quirk, step 4): the walk up the containing blocks stops at an
// element that is not a block container, so an automatic-height flex container is no basis for its items' percentages;
// a flex item stretched to the line is one, and its content's percentages are of it.
TEST(Flex, QuirksPercentageWalkStopsAtFlexContainer) {
  Page p("<div style='height:100px'><div class=f style='border:3px solid'><div id=a>"
         "<div id=p style='height:100%;min-height:10px;width:50px;display:inline-block;vertical-align:top'></div>"
         "<div style='height:50px;width:50px;display:inline-block;vertical-align:top'></div></div></div></div>"
         "<div style='height:50px'><div class='f' style='flex-direction:column'><div id=q style='height:50%'></div>"
         "<div id=r style='height:10px;min-height:50%'></div></div></div>",
      kBase, true);
  Context cx(p, true, GLAY_DOCUMENT_QUIRKS);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.at(p.el("#p")).h, px(50));
  EXPECT_EQ(l.at(p.el("#q")).h, px(0));
  EXPECT_EQ(l.at(p.el("#r")).h, px(10));
}

// Quirks mode's html and body elements fill the viewport (Quirks 3.6 and 3.7). A flex container that does is laid out in
// that size: its items stretch, flex and pack in it, take percentages of it, and make it larger where they do not fit.
TEST(Flex, TheFillQuirkIsTheContainersLeastSize) {
  const struct {
    const char * css;
    Rect a, b;
  } cases[] = {{"display:flex", R(0, 0, 10, 600), R(10, 0, 10, 300)},
      {"display:flex;align-items:end", R(0, 600, 10, 0), R(10, 300, 10, 300)},
      {"display:flex;flex-direction:column;justify-content:end", R(0, 300, 10, 0), R(0, 300, 10, 300)},
      {"display:flex;max-height:50px", R(0, 0, 10, 600), R(10, 0, 10, 300)},
      {"display:grid", R(0, 0, 10, 300), R(0, 300, 10, 150)}, {"display:-webkit-box", R(0, 0, 10, 600), R(10, 0, 10, 300)}};
  for (const auto & k : cases) {
    std::string css = std::string("html,body{margin:0}body{") + k.css + "}#a,#b{width:10px}#b{height:50%}";
    Page p("<div id=a></div><div id=b></div>", css.c_str(), true);
    Context cx(p, true, GLAY_DOCUMENT_QUIRKS);
    Laid l;
    ASSERT_NO_FATAL_FAILURE(lay(l, cx, viewport(800, 600)));
    EXPECT_EQ(l.at(p.el("#a")), k.a) << k.css;
    EXPECT_EQ(l.at(p.el("#b")), k.b) << k.css;
  }
}

// A pseudo-element that is a flex or grid container is laid out as an element is: an item ordered and aligned by its own
// style, or a positioned box.
TEST(Flex, APseudoElementThatIsAContainer) {
  const struct {
    const char * body;
    const char * sheet;
    int pseudo;
    Rect want;
  } cases[] = {
      {"<div id=a class=f><div style='width:10px'></div></div>", "#a::before{content:'AB';display:flex;order:2}",
          GLAY_PSEUDO_BEFORE, R(10, 0, 40, 20)},
      {"<div id=a class=f></div>", "#a::after{content:'C';display:inline-flex;margin-left:auto}", GLAY_PSEUDO_AFTER, R(280, 0, 20, 20)},
      {"<div id=a class=f style='height:50px'></div>", "#a::before{content:'A';display:grid;align-self:end}", GLAY_PSEUDO_BEFORE,
          R(0, 30, 20, 20)},
      {"<div id=a style='position:relative;width:200px;height:50px'></div>",
          "#a::before{content:'AB';display:grid;position:absolute;right:0;bottom:0}", GLAY_PSEUDO_BEFORE, R(160, 30, 40, 20)},
  };
  for (const auto & k : cases) {
    FlexPage f(k.body, k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << k.sheet;
    EXPECT_EQ(f.l.at(f.p.el("#a"), k.pseudo), k.want) << k.sheet;
  }
}

// The pseudo-elements that no element is the parent of: a details slot's, blockified in a slot that is a flex container and a
// container themselves, and a ::backdrop, a container of nothing.
TEST(Flex, SlotAndBackdropPseudoElements) {
  FlexPage f("<details open id=d><summary></summary><div id=x style='width:10px;height:10px'></div></details>",
      "#d::details-content{display:flex} #d::details-content::before{content:'A'}"
      " #d::details-content::after{content:'B';display:inline-grid;width:50px;justify-items:end}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  const void * d = f.p.el("#d");
  Rect a = f.l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_BEFORE), b = f.l.at(d, GLAY_PSEUDO_DETAILS_CONTENT_AFTER), x = f.at("#x");
  EXPECT_EQ(a, R(0, x.y / 64, 20, 20));
  EXPECT_EQ(x.x, px(20));
  EXPECT_EQ(b, R(30, x.y / 64, 50, 20));

  TopLayer top;
  top.shown = {{"m", true}};
  Page p("<dialog id=m></dialog>", "#m::backdrop{display:flex}", false, false, nullptr, nullptr, &top);
  Context cx(p);
  Laid l;
  ASSERT_NO_FATAL_FAILURE(lay(l, cx));
  EXPECT_EQ(l.count(p.el("#m"), GLAY_PSEUDO_BACKDROP), 1u);
}

// A flex or grid container has no first letter to give, and none after it is the element's (CSS Pseudo-Elements 4, 3.2).
TEST(Flex, APseudoElementContainerHasNoFirstLetter) {
  for (const char * d : {"flex", "inline-flex", "grid", "inline-grid"}) {
    FlexPage f("<div id=a>cd<span id=s>e</span></div>",
        std::string("#a::before{content:'Ab';display:") + d + "} #a::first-letter{font-size:40px}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << d;
    EXPECT_EQ(f.at("#s").w, px(20)) << d;
    EXPECT_EQ(f.at("#s").x, px(std::strncmp(d, "inline", 6) ? 40 : 80)) << d;
  }
}

// A pseudo-element is a subgrid as an element is (CSS Grid 2, #subgrids): its text sizes the parent's column.
TEST(Flex, ASubgridPseudoElementSizesItsParentsTracks) {
  FlexPage f("<div id=a><div id=s style='grid-area:2/2'></div></div>",
      "#a{display:grid;grid-template-columns:auto 40px;justify-content:start}"
      "#a::before{content:'ABC';display:grid;grid-template-columns:subgrid;grid-area:1/1/2/3}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#s").x, px(60));
  EXPECT_EQ(f.at("#s").w, px(40));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

// justify-content (CSS Box Alignment 3, 4 and 5; CSS Flexbox 1, 8.2): three 50px items in 300px leave 150px, which each value
// packs or shares out; reversed directions put the main-start edge at the right and `start` at the left; a negative free space
// makes the distributing values fall back (space-between to flex-start, the others to a safe center, which is the start edge)
// and `safe` do the same for any value; an `auto` margin takes the free space first.
TEST(Flex, JustifyContent) {
  struct Case {
    const char * sheet;
    double a, b, c; // the x of the three items
  };
  const char * three = "<div class=f><div id=a></div><div id=b></div><div id=c></div></div>";
  const std::string items = ".f>div{width:50px;height:10px;flex:none}";
  Case cases[] = {
      {".f{justify-content:normal}", 0, 50, 100},
      {".f{justify-content:stretch}", 0, 50, 100},
      {".f{justify-content:center}", 75, 125, 175},
      {".f{justify-content:flex-end}", 150, 200, 250},
      {".f{justify-content:end}", 150, 200, 250},
      {".f{justify-content:left}", 0, 50, 100},
      {".f{justify-content:right}", 150, 200, 250},
      {".f{justify-content:space-between}", 0, 125, 250},
      {".f{justify-content:space-around}", 25, 125, 225},
      {".f{justify-content:space-evenly}", 37.5, 125, 212.5},
      {".f{flex-direction:row-reverse}", 250, 200, 150},
      {".f{flex-direction:row-reverse;justify-content:flex-end}", 100, 50, 0},
      {".f{flex-direction:row-reverse;justify-content:start}", 100, 50, 0},
      {".f{flex-direction:row-reverse;justify-content:end}", 250, 200, 150},
      {".f{flex-direction:row-reverse;justify-content:center}", 175, 125, 75},
      {".f{flex-direction:row-reverse;justify-content:space-between}", 250, 125, 0},
      {".f{direction:rtl;justify-content:left}", 100, 50, 0},
      {".f{direction:rtl;justify-content:start}", 250, 200, 150},
      {".f{width:100px;justify-content:center}", -25, 25, 75},
      {".f{width:100px;justify-content:safe center}", 0, 50, 100},
      {".f{width:100px;justify-content:space-between}", 0, 50, 100},
      {".f{width:100px;justify-content:space-around}", 0, 50, 100},
      {".f{width:100px;justify-content:unsafe flex-end}", -50, 0, 50},
      {".f{width:100px;justify-content:safe flex-end}", 0, 50, 100},
      {".f{width:100px;flex-direction:row-reverse;justify-content:safe center}", 100, 50, 0},
  };
  for (const Case & k : cases) {
    FlexPage f(three, items + k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << k.sheet;
    EXPECT_EQ(f.at("#a").x, px(k.a)) << k.sheet;
    EXPECT_EQ(f.at("#b").x, px(k.b)) << k.sheet;
    EXPECT_EQ(f.at("#c").x, px(k.c)) << k.sheet;
  }
  {
    // An auto margin takes the free space, and justify-content has none left.
    FlexPage f("<div class=f><div id=a></div><div id=b style='margin-left:auto'></div><div id=c></div></div>", items + ".f{justify-content:center}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").x, px(0));
    EXPECT_EQ(f.at("#b").x, px(200));
    EXPECT_EQ(f.at("#c").x, px(250));
  }
  {
    // A column: the same, down the block axis; the gap is part of what is packed, and space-between leaves it between.
    FlexPage f("<div class=f><div id=a></div><div id=b></div><div id=c></div></div>",
        ".f{flex-direction:column;height:300px;width:100px;column-gap:0;row-gap:10px;justify-content:space-between}.f>div{height:50px;width:20px}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(0));
    EXPECT_EQ(f.at("#b").y, px(125));
    EXPECT_EQ(f.at("#c").y, px(250));
  }
  {
    // 100px, items of 32px: 4px of free space, shared by space-around as 2/3, 2 and 10/3 px before the three items, exact
    // positions floored (in sixty-fourths: 42, 128, 213), which the reversed row ceilings, since the position it floors is
    // measured from the other edge.
    FlexPage f("<div class=f><div id=a></div><div id=b></div><div id=c></div></div>",
        ".f{width:100px;justify-content:space-around}.f>div{width:32px;height:10px;flex:none}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").x, 42);
    EXPECT_EQ(f.at("#b").x, 2048 + 128);
    EXPECT_EQ(f.at("#c").x, 4096 + 213);
    FlexPage r("<div class=f><div id=a></div><div id=b></div><div id=c></div></div>",
        ".f{width:100px;justify-content:space-around;flex-direction:row-reverse}.f>div{width:32px;height:10px;flex:none}");
    ASSERT_NO_FATAL_FAILURE(r.lay_out());
    EXPECT_EQ(r.at("#a").x, 6400 - 2048 - 43);
    EXPECT_EQ(r.at("#c").x, 6400 - 2048 - 4096 - 214);
  }
}

// align-items and align-self in the cross axis (CSS Box Alignment 3, 6.2; CSS Flexbox 1, 8.3): a 100px line holds a 20px item
// that is placed by each value, `safe` and `unsafe` differ for an item that overflows the line, and wrap-reverse mirrors them.
TEST(Flex, CrossAlignment) {
  struct Case {
    const char * sheet;
    double y;
  };
  const char * body = "<div class=f><div id=a></div></div>";
  const std::string items = ".f{height:100px}.f>div{width:50px;height:20px}";
  Case cases[] = {
      {".f{align-items:flex-start}", 0},    {".f{align-items:flex-end}", 80},     {".f{align-items:center}", 40},
      {".f{align-items:end}", 80},          {".f>div{align-self:center}", 40},     {".f>div{align-self:self-end}", 80},
      {".f{align-items:flex-end}.f>div{align-self:auto}", 80},
      {".f{align-items:center}.f>div{align-self:flex-start}", 0},
      {".f{flex-wrap:wrap-reverse;align-items:flex-start}", 80},
      {".f{flex-wrap:wrap-reverse;align-items:flex-end}", 0},
      {".f{align-items:baseline}", 0},
      {".f{align-items:last baseline}", 80},
      {".f{height:10px;align-items:center}", -5},
      {".f{height:10px;align-items:safe center}", 0},
      {".f{height:10px;align-items:unsafe flex-end}", -10},
      {".f{height:10px;align-items:safe flex-end}", 0},
  };
  for (const Case & k : cases) {
    FlexPage f(body, items + k.sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out()) << k.sheet;
    EXPECT_EQ(f.at("#a").y, px(k.y)) << k.sheet;
  }
}

// Baseline groups and a flex container's own baselines (CSS Flexbox 1, 9.4 step 8 and 8.5; CSS Box Alignment 3, 9). Ahem at
// 20px: a text line's baseline is 16px below its top, and a box with no baseline has one synthesized at its bottom edge.
TEST(Flex, BaselineGroups) {
  const std::string two = ".f>div{width:50px;flex:none}";
  {
    // Items of different sizes share a first baseline: the group is flush with the cross-start edge, the line is as tall as
    // the largest ascent plus the largest descent (32 + 8, the 40px glyphs').
    FlexPage f("<div class=f style='align-items:baseline'><div id=a>X</div><div id=b style='font-size:40px'>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(16));
    EXPECT_EQ(f.at("#b").y, px(0));
    EXPECT_EQ(f.at(".f").h, px(40));
    EXPECT_EQ(f.l.baseline(f.p.el("#a")) >= 0, true);
  }
  {
    // last baseline: the group is flush with the cross-end edge instead.
    FlexPage f("<div class=f style='align-items:last baseline'><div id=a>X</div><div id=b style='font-size:40px'>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(16));
    EXPECT_EQ(f.at("#b").y, px(0));
  }
  {
    // An item with no baseline has one synthesized from its border box; an auto margin leaves an item out of the group.
    FlexPage f("<div class=f style='align-items:baseline'><div id=a>X</div><div id=b style='height:30px'></div>"
               "<div id=c style='margin-top:auto;height:5px'></div></div>", two);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(14));
    EXPECT_EQ(f.at("#b").y, px(0));
  }
  {
    // The container's first baseline in a row is that of the items aligned by baseline; in a reversed row, the first item that
    // has one is the one at the main-end side; a column's is its startmost item's.
    FlexPage f("<div class=f style='align-items:baseline'><div id=a style='font-size:40px'>X</div><div id=b>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.l.baseline(f.p.el(".f")), px(32));
    FlexPage r("<div class=f style='flex-direction:row-reverse;align-items:flex-start'><div id=a style='font-size:40px'>X</div><div id=b>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(r.lay_out());
    EXPECT_EQ(r.l.baseline(r.p.el(".f")), px(16));
    EXPECT_EQ(r.l.last_baseline(r.p.el(".f")), px(32));
    FlexPage c("<div class=f style='flex-direction:column;height:200px'><div id=a>X</div><div id=b style='font-size:40px'>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(c.lay_out());
    EXPECT_EQ(c.l.baseline(c.p.el(".f")), px(16));
    EXPECT_EQ(c.l.last_baseline(c.p.el(".f")), px(20 + 32));
  }
  {
    // A scroll container's first baseline is clamped into its border box.
    FlexPage f("<div class=f style='align-items:baseline'><div id=a style='overflow:hidden;height:10px'>X</div><div id=b>X</div></div>", two);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(6));
  }
}

// The baseline a flex item with none gives is the alphabetic one on the line-under side of its border box for sideways text: the left
// edge in vertical-lr (the block-start one), where the items' left edges line up; the right edge in sideways-lr, where their right
// edges do (flex-baseline-synthesis-sideways, both pinned browsers; the web-platform-tests' baseline-synthesis-003).
TEST(Flex, SidewaysBaselineSynthesisIsOnTheLineUnderSide) {
  const std::string items = "<div id=a style='width:100px;height:50px'></div><div id=b style='width:60px;height:50px'></div>";
  FlexPage l("<div class=f style='align-items:baseline;writing-mode:vertical-lr;text-orientation:sideways;width:auto;height:auto'>" + items + "</div>", "");
  ASSERT_NO_FATAL_FAILURE(l.lay_out());
  EXPECT_EQ(l.at("#b").x, px(0));
  FlexPage s("<div class=f style='align-items:baseline;writing-mode:sideways-lr;width:auto;height:auto'>" + items + "</div>", "");
  ASSERT_NO_FATAL_FAILURE(s.lay_out());
  EXPECT_EQ(s.at("#b").x, px(40));
}

// `safe` in align-content of a multi-line container falls back to the container's own start edge, which wrap-reverse makes the
// far one, for flex-start too (CSS Box Alignment 3, 4.4): a 100px line in a 90px container lies at the top.
TEST(Flex, SafeAlignContentOfWrapReverse) {
  const char * body = "<div class=f style='width:90px;height:90px;flex-wrap:wrap-reverse'><div id=a style='flex:0 0 100px;height:100px'></div></div>";
  struct { const char * align; int y; } cases[] = {
      {"safe flex-start", 0}, {"safe flex-end", 0}, {"safe start", 0}, {"safe end", 0}, {"safe center", 0},
      // Unsafe, the line is where the value puts it: flex-start is the bottom edge here, so it overflows the top.
      {"unsafe flex-start", -10}, {"flex-start", -10}, {"unsafe end", -10},
  };
  for (const auto & k : cases) {
    FlexPage f(body, std::string(".f{align-content:") + k.align + "}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").y, px(k.y)) << k.align;
  }
}

// A line is as tall as its baseline groups, the collapsed item's among them, and the container of automatic height as its
// lines (CSS Flexbox 1, 9.4 steps 8 and 10): the item that is left is aligned by its own group, at the line's start.
TEST(Flex, CollapsedItemKeepsItsBaselineStrut) {
  const std::string sheet = ".f{align-items:baseline}.l{font-size:20px;padding-top:5px}.s{font-size:10px;padding-bottom:20px}.k{visibility:collapse}";
  FlexPage a("<div class=f><div id=a class=l>a</div><div id=b class='s k'>b</div></div>", sheet);
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  FlexPage c("<div class=f><div id=a class=l>a</div><div id=b class=s>b</div></div>", sheet);
  ASSERT_NO_FATAL_FAILURE(c.lay_out());
  EXPECT_EQ(a.at(".f").h, c.at(".f").h);
  EXPECT_GT(a.at(".f").h, px(40));
  EXPECT_EQ(a.at("#a").y, px(0));
  FlexPage b("<div class=f><div id=a class='l k'>a</div><div id=b class=s>b</div></div>", sheet);
  ASSERT_NO_FATAL_FAILURE(b.lay_out());
  EXPECT_EQ(b.at(".f").h, c.at(".f").h);
  EXPECT_EQ(b.at("#b").y, px(0));
}

// `inline-flex` is an atomic inline with a flex formatting context: laid out in a line by its first baseline, as wide as its
// items' contributions summed in a row (the largest in a column), where its width is automatic.
TEST(Flex, InlineFlexOnALine) {
  {
    FlexPage f("<div>ab<span id=i class=i><span id=a style='width:30px'>X</span><span id=b style='width:40px;font-size:40px'>X</span></span><span id=t>cd</span></div>",
        ".i{display:inline-flex;vertical-align:baseline}.i>span{display:block}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#i").x, px(40));
    EXPECT_EQ(f.at("#i").w, px(70));
    EXPECT_EQ(f.at("#b").x, px(70));
    // The first item's baseline (16px) is the line's: the container is 24px down, level with the text beside it.
    EXPECT_EQ(f.at("#i").y, px(0));
    EXPECT_EQ(f.at("#a").y, f.at("#i").y);
    // The text beside it is level with the first item's baseline, not the last item's (which would put it 16px lower).
    EXPECT_EQ(f.at("#t").y, px(0));
  }
  {
    // A column is as wide as its widest item; a wrapping row's min-content is its largest item, its max-content their sum.
    FlexPage f("<div><span id=i class=i style='flex-direction:column'><span id=a>XX</span><span id=b>XXXX</span></span></div>",
        ".i{display:inline-flex}.i>span{display:block}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#i").w, px(80));
    FlexPage g("<div><span id=i class=i style='column-gap:10px'><span id=a>XX</span><span id=b>XXXX</span></span></div>",
        ".i{display:inline-flex}.i>span{display:block}");
    ASSERT_NO_FATAL_FAILURE(g.lay_out());
    EXPECT_EQ(g.at("#i").w, px(40 + 10 + 80));
    EXPECT_EQ(g.at("#b").x, px(50));
  }
}

// An item whose block direction is the opposite of its container's, on the same axis, is baseline-aligned from the other edge.
TEST(Flex, BaselineOfAnItemOfTheOppositeBlockDirection) {
  FlexPage f("<div class=f style='writing-mode:vertical-lr;align-items:baseline;height:120px;width:150px'>"
             "<div id=a style='writing-mode:vertical-rl;width:60px'>X</div><div id=b style='writing-mode:vertical-rl;width:80px;font-size:40px'>X</div></div>",
      "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  // Both lie in the line, which is as wide as their baseline groups need; neither is refused.
  EXPECT_GT(f.at(".f").w, px(0));
  EXPECT_EQ(f.at("#a").w, px(60));
}

// An orthogonal item of a column takes part in baseline alignment by its own baselines (CSS Flexbox 1, 8.3), and one whose
// block direction is the opposite of the container's inline one shares no group with the rest (CSS Align 3, 9.2).
TEST(Flex, OrthogonalItemsOfAColumnAreBaselineAligned) {
  const char * items = "<div class=f><div id=a style='width:30px;height:40px;writing-mode:%A'>x</div>"
                       "<div id=b style='width:60px;height:40px;font-size:20px;writing-mode:%B'>x<br>x</div></div>";
  const char * sheet = "body{font-size:10px}.f{flex-direction:column;align-items:baseline;width:200px;line-height:20px}.f>div{flex:none}";
  auto run = [&](const char * a, const char * b, double ax, double bx) {
    std::string body = items;
    body.replace(body.find("%A"), 2, a);
    body.replace(body.find("%B"), 2, b);
    FlexPage f(body, sheet);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").x, px(ax)) << a << " " << b;
    EXPECT_EQ(f.at("#b").x, px(bx)) << a << " " << b;
  };
  run("vertical-rl", "vertical-rl", 170, 140);
  run("vertical-lr", "horizontal-tb", 0, 10);
}

// Baseline sharing groups (CSS Align 3, 9.2): first-baseline items of one block direction share with last-baseline items of
// the opposite one (flex-align-baseline-002's figures).
TEST(Flex, OppositeDirectionsOfOppositePreferenceShareABaselineGroup) {
  FlexPage f("<div class=f><div id=a class=r style='align-self:first baseline'>X</div><div id=b class=l>X</div>"
             "<div id=c class=l style='align-self:first baseline'>X</div><div id=d class=r>X</div></div>",
      ".f{writing-mode:vertical-lr;align-items:last baseline;width:200px;height:300px}.f>div{width:50px;height:40px}"
      ".l{writing-mode:vertical-lr}.r{writing-mode:vertical-rl}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").x, px(120));
  EXPECT_EQ(f.at("#b").x, px(150));
  EXPECT_EQ(f.at("#c").x, px(30));
  EXPECT_EQ(f.at("#d").x, px(0));
}

// A scroll container item's last baseline is its content's last one, clamped to its border box, not its end edge.
TEST(Flex, AScrollContainersLastBaselineIsItsContents) {
  FlexPage f("<div class=f style='align-items:last baseline;width:200px'><div id=a>X</div>"
             "<div id=b style='overflow:hidden;height:60px;width:40px'><div>X</div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").y, px(0));
  EXPECT_EQ(f.at("#b").y, px(0));
}

// The last baseline of an item that holds a scroll container is that of the last line in it, and one without a line is passed
// over (Chromium, and both pinned browsers in a grid; Firefox takes its margin edge in a flex container).
TEST(Flex, LastBaselineOfAnItemAroundAScrollContainer) {
  FlexPage f("<div class=f style='align-items:last baseline;width:200px'><div id=a>X</div>"
             "<div><div style='overflow:hidden;height:60px;width:40px'>X</div></div></div>"
             "<div class=f id=g style='align-items:last baseline;width:200px'><div id=b>X</div>"
             "<div>X<div style='overflow:hidden;height:60px;width:40px'></div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").y, px(0));
  EXPECT_EQ(f.at("#b").y, f.at("#g").y);
}

// The baselines of a wrapped column container are its startmost line's (CSS Flexbox 1, 8.5): with wrap-reverse the last one.
TEST(Flex, AWrappedColumnsBaselineIsItsStartmostLines) {
  FlexPage f("<div class=f style='align-items:baseline'><div id=a>X</div><div id=b style='display:flex;"
             "flex-flow:column wrap-reverse;height:40px;width:80px;align-items:flex-start'><div style='height:40px;width:30px'>X</div>"
             "<div style='height:40px;width:30px;padding-top:15px'>X</div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").y, px(15));
}

// A content max-height holds a wrapping row whose height is definite to its content, lines and all; a column's central
// baseline in a vertical writing mode.
TEST(Flex, ContentMaxHeightOfAWrappingRowAndAVerticalColumnsCentralBaseline) {
  FlexPage a("<div class=f id=c style='height:200px;max-height:max-content;flex-wrap:wrap'><div id=a style='width:60px'>X</div>"
             "<div style='width:60px'>X<br>X</div></div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#c").h, px(40));
  EXPECT_EQ(a.at("#a").h, px(40));
  FlexPage v("<div class=f id=c style='writing-mode:vertical-rl;flex-direction:column;align-items:baseline;height:100px;width:100px'>"
             "<div id=a style='writing-mode:horizontal-tb;width:30px;height:20px'></div>"
             "<div style='writing-mode:horizontal-tb;width:30px;height:40px'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(v.lay_out());
  EXPECT_EQ(v.at("#a").y, px(10));
}

// CSS Flexbox 1, 9.8: a stretched item of a single line of definite height has that height while its contributions are
// measured, so a percentage inside it carries through a ratio; and in the trial that finds a wrapping column's max-content
// width a percentage width is cyclic (CSS Sizing 3, 5.2.1).
TEST(Flex, StretchedAndCyclicPercentagesInIntrinsicSizes) {
  const char * sheet = ".f{height:50px}.f>div{display:flex;flex-direction:%D}.ar{height:100%;aspect-ratio:2/1}";
  for (const char * d : {"column", "row"}) {
    std::string css = sheet;
    css.replace(css.find("%D"), 2, d);
    FlexPage f("<div class=f><div id=a><div class=ar></div></div></div>", css);
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").w, px(100)) << d;
  }
  FlexPage c("<div id=c style='display:flex;flex-flow:column wrap;width:max-content;height:100px'>"
             "<div style='width:100px;flex:0 0 100px;min-height:0'></div><div id=b style='width:100%;flex:0 0 100px;min-height:0'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(c.lay_out());
  EXPECT_EQ(c.at("#c").w, px(100));
  EXPECT_EQ(c.at("#b").x, px(100));
}

// HTML, "The fieldset and legend elements": a flex fieldset's content box is the flex container. It takes no min-height, so
// its item stays 20px tall, and it is held to the max-height less the 16px the legend takes past the border.
TEST(Flex, AFieldsetsContentBoxIsTheFlexContainer) {
  const std::string css = "fieldset{display:flex;margin:0;padding:0;border:4px solid;min-width:0} legend{padding:0}";
  FlexPage tall("<fieldset id=f style='min-height:100px'><legend id=l>X</legend><div id=k>X</div></fieldset>", css);
  ASSERT_NO_FATAL_FAILURE(tall.lay_out());
  EXPECT_EQ(tall.at("#f").h, px(108)); // the minimum is of its content height, border-box 4px more on each side
  EXPECT_EQ(tall.at("#l").y, 0);
  EXPECT_EQ(tall.at("#k").y, px(20));
  EXPECT_EQ(tall.at("#k").h, px(20));
  FlexPage held("<fieldset id=f style='max-height:40px'><legend id=l>X</legend><div id=k>X<br>X</div></fieldset>", css);
  ASSERT_NO_FATAL_FAILURE(held.lay_out());
  EXPECT_EQ(held.at("#f").h, px(20 + 24 + 4));
  EXPECT_EQ(held.at("#k").h, px(24));
}

// CSS Flexbox 1, 4.1: an absolutely positioned child's static position is that of a sole item in the content box.
TEST(Flex, AbsolutelyPositionedChildrenSitAsASoleItemWould) {
  FlexPage f("<div class=f id=c><div id=i style='width:30px;height:10px'></div><div class=a id=a></div>"
             "<div class=a id=b style='align-self:flex-start;left:4px'></div></div>"
             "<div class=f id=r style='flex-flow:column wrap-reverse;justify-content:space-around'><div class=a id=d></div></div>",
      ".f{display:flex;position:relative;width:100px;height:60px;padding:3px 5px;justify-content:flex-end;align-items:center}"
      ".a{position:absolute;width:20px;height:10px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(85, 28, 20, 10));
  EXPECT_EQ(f.at("#b"), R(4, 3, 20, 10));
  // A column, wrapped in reverse: centered in the column's axis, and its cross start is the right.
  EXPECT_EQ(f.at("#d"), R(45, 66 + 28, 20, 10));
}

// CSS Flexbox 1, 4.1: the static-position rectangle is the content box in the cross axis, and `safe` (CSS Box
// Alignment 3, 4.4) is `start` there when the box overflows it, `start` of the container's writing mode.
TEST(Flex, ASafeAbsolutelyPositionedChildStartsAtTheContentEdgeWhenItOverflows) {
  FlexPage f("<div class=f id=c><div class=a id=a style='align-self:safe center'></div></div>"
             "<div class=f id=d style='flex-wrap:wrap-reverse'><div class=a id=b style='align-self:safe flex-end'></div></div>"
             "<div class=f id=e style='align-items:safe center'><div class=a id=g style='height:10px'></div></div>",
      ".f{position:relative;width:100px;height:40px;padding:3px 7px}.a{position:absolute;width:20px;height:60px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").y, f.at("#c").y + px(3));
  EXPECT_EQ(f.at("#b").y, f.at("#d").y + px(3));
  EXPECT_EQ(f.at("#g").y, f.at("#e").y + px(3 + 15));
}

// CSS Box Alignment 3, 4.4: content that is centered or end-aligned and overflows a scroll container lies before the start
// edge, where it cannot be scrolled to (both pinned browsers).
TEST(Flex, AScrollContainerAlignsContentThatOverflowsIt) {
  FlexPage f("<div class=f id=c><div id=a></div><div id=b></div></div>"
             "<div class=f id=w style='flex-wrap:wrap;align-content:center'><div id=d></div><div id=e></div></div>",
      ".f{display:flex;width:100px;height:40px;overflow:hidden;justify-content:center}.f>div{width:80px;height:30px;flex:none}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(-30, 0, 80, 30));
  EXPECT_EQ(f.at("#b"), R(50, 0, 80, 30));
  EXPECT_EQ(f.at("#d"), R(10, 30, 80, 30));
  EXPECT_EQ(f.at("#e"), R(10, 60, 80, 30));
}

// `align-items` and `justify-items` of a parent apply to a statically positioned box only where they would apply were it in the
// flow: a block container has `justify-items` for its block-level children and no `align-items`; an inline box has neither.
TEST(Flex, StaticPositionTakesOnlyTheItemsThatApply) {
  FlexPage f("<div style='position:relative;width:200px;height:200px'><div id=blk style='width:100px;height:100px;justify-items:center;align-items:center'>"
             "<div id=a style='position:absolute;width:50px;height:50px'></div></div>"
             "<div id=inl style='display:inline;justify-items:center;align-items:center'>t<div id=b style='position:absolute;width:50px;height:50px'></div></div></div>",
      "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").x, px(25));
  EXPECT_EQ(f.at("#a").y, px(0));
}

// 6.4: a flex item with a preferred aspect ratio takes its main size from its definite cross size (CSS Flexbox 1, 9.2
// step B; stretch counts), an automatic cross size follows the used main size (9.4 step 7), and an inline-flex
// container's width is that same size (9.9). Each value is the one both pinned browsers give.
TEST(Flex, AspectRatioItems) {
  FlexPage a("<div class=f id=c style='width:200px;height:50px'><div id=a style='aspect-ratio:2/1'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#a"), R(0, 0, 100, 50));
  FlexPage b("<div class=f id=c style='width:200px;height:50px;align-items:flex-start'><div id=a style='aspect-ratio:2/1;flex:1'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(b.lay_out());
  EXPECT_EQ(b.at("#a"), R(0, 0, 200, 100));
  FlexPage c("<div id=c style='display:inline-flex;height:100px'><div id=a style='aspect-ratio:1/1'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(c.lay_out());
  EXPECT_EQ(c.at("#c").w, px(100));
}

// 6.4: a column container that wraps is as wide, at max-content, as the sum of its lines' cross sizes (CSS Flexbox 1,
// 9.9.1): here the 90px and 10px items fill the first 100px line and the 100px one makes the second.
TEST(Flex, ColumnWrapIntrinsicCrossSize) {
  FlexPage a("<div id=c style='display:inline-flex;flex-flow:column wrap;height:100px'>"
             "<div style='height:90px;width:50px'></div><div style='height:100px;width:50px;order:2'></div>"
             "<div style='height:10px;width:50px;order:1'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#c").w, px(100));
}

// 6.4: a base-size cap: a row's contribution of a non-growing item is capped by its flex base size (9.9.1).
TEST(Flex, ContributionCappedByBasis) {
  FlexPage a("<div id=c style='display:inline-flex'><div style='flex:0 1 20px;width:80px;height:10px'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(a.lay_out());
  EXPECT_EQ(a.at("#c").w, px(20));
}

// 6.4: the sizing keywords and calc-size() on flex items. In the inline axis (a row item's main size, a column item's cross
// size) min-content and max-content are the item's measured sizes, fit-content fits its margin box into the container, and
// `stretch` fills it (CSS Sizing 3 and 4). The text is "XX XXXX XX" in Ahem at 20px: 80px at its narrowest, 200px in all.
TEST(Flex, InlineSizingKeywords) {
  struct Case {
    const char * style;
    int width;
  };
  Case cases[] = {
      {"width:min-content", 80}, {"width:max-content", 200}, {"width:fit-content", 200}, {"width:stretch", 300},
      {"width:calc-size(min-content, size + 10px)", 90}, {"flex:0 0 min-content", 80}, {"flex:0 0 max-content", 200},
      {"flex:0 0 stretch", 300}, {"min-width:max-content;flex:0 1 10px", 200}, {"min-width:stretch;flex:0 1 10px", 300},
      {"max-width:min-content;flex:1 1 auto", 80}, {"max-width:fit-content;flex:1 1 auto", 200},
      {"width:stretch;margin:0 10px", 280}, {"width:fit-content;margin:0 10px;flex:0 1 auto;width:fit-content", 200},
      // min-width wins over max-width.
      {"min-width:min-content;max-width:50px;flex:0 1 10px", 80},
  };
  for (const Case & k : cases) {
    FlexPage f(std::string("<div class=f><div id=a style='") + k.style + "'>XX XXXX XX</div></div>", "");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").w, px(k.width)) << k.style;
  }
  // A column item's cross size is its inline size.
  struct Col {
    const char * style;
    int width;
  };
  Col cols[] = {{"width:min-content", 80}, {"width:max-content", 200}, {"width:fit-content", 200}, {"width:stretch", 300},
      {"width:stretch;margin:0 10px", 280}, {"min-width:max-content;width:20px", 200}, {"max-width:min-content", 80}};
  for (const Col & k : cols) {
    FlexPage f(std::string("<div class=f style='flex-direction:column'><div id=a style='") + k.style + "'>XX XXXX XX</div></div>", "");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").w, px(k.width)) << k.style;
  }
}

// 6.4: in a block axis min-content, max-content and fit-content are the automatic size, the content height, and a min size of
// one is that height and is not held to the item's own height or max height (CSS Sizing 3; flex-item-min-block-size-intrinsic-
// max-block-size): `min-height: min-content` on a column item does not make its automatic minimum size apply.
TEST(Flex, BlockSizingKeywords) {
  struct Case {
    const char * style;
    int height;
  };
  // The item is 60px of content in a column of 300px by 120px.
  Case cases[] = {
      {"min-height:min-content;max-height:10px;flex:0 1 10px", 60}, {"min-height:max-content;height:30px;flex:0 1 10px", 60},
      {"height:min-content", 60}, {"flex:0 0 min-content", 60}, {"height:stretch", 120}, {"flex:0 0 stretch", 120},
      {"min-height:stretch;flex:0 1 10px", 120}, {"max-height:min-content;flex:1 1 100px", 60},
      {"max-height:stretch;flex:0 0 200px", 120}, {"height:calc-size(min-content, size + 10px)", 70},
      {"height:calc-size(auto, size * 2)", 120},
  };
  for (const Case & k : cases) {
    FlexPage f(std::string("<div class=f style='flex-direction:column;height:120px'><div id=a style='") + k.style +
               "'><div style='height:60px'></div></div></div>", "");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a").h, px(k.height)) << k.style;
  }
  // A row item's height is its cross size: a keyword is its content height, and is not stretched.
  FlexPage r("<div class=f style='height:100px'><div id=a style='height:min-content'><div style='height:60px'></div></div>"
             "<div id=b style='max-height:min-content'><div style='height:60px'></div></div><div id=c></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(r.lay_out());
  EXPECT_EQ(r.at("#a").h, px(60));
  EXPECT_EQ(r.at("#b").h, px(60)); // stretched to 100px, held to the content height
  EXPECT_EQ(r.at("#c").h, px(100));
  // `min-height: min-content` on a column item acts as its automatic size (flex-minimum-height-flex-items-023): the item
  // cannot shrink below its content.
  FlexPage m("<div class=f style='flex-direction:column;height:0;width:100px'><div id=a style='min-height:min-content;height:100px'>"
             "<div style='height:50px'></div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(m.lay_out());
  EXPECT_EQ(m.at("#a").h, px(50));
}

namespace {

// `depth` flex containers inside one another, `column` or not, the innermost holding a line of text, and how many layouts a
// context's run computed.
uint64_t nest_layouts(int depth, bool column) {
  std::string body = "XX";
  for (int i = 0; i < depth; i++) {
    body = std::string("<div style='display:flex;") + (column ? "flex-direction:column" : "") + "'>" + body + "</div>";
  }
  FlexPage f(body, "");
  f.lay_out();
  return glay_context_stats(f.cx.c).layouts;
}

// The shapes in which a stretch or an imposed size is not the size the item already has, so that the second layout is made at
// every level: a sibling taller than the nest at every level of a row, the same in a column whose items grow, and a
// percentage below the nest (every ancestor's layout reads it).
enum class NestShape { TallerSibling, GrowingColumn, PercentBelow };

uint64_t adversarial_nest_layouts(int depth, NestShape shape) {
  std::string body = shape == NestShape::PercentBelow ? "<div style='height:50%'></div>" : "XX";
  for (int i = 0; i < depth; i++) {
    std::string size = std::to_string(30 * (i + 2));
    if (shape == NestShape::GrowingColumn) {
      body = "<div style='display:flex;flex-direction:column;flex:1;height:" + size + "px'><div style='flex:none;height:10px'></div>" +
             "<div style='display:flex;flex-direction:column;flex:1'>" + body + "</div></div>";
    }
    else {
      body = "<div style='display:flex'><div style='height:" + size + "px'></div>" + body + "</div>";
    }
  }
  FlexPage f(body, "");
  f.lay_out();
  return glay_context_stats(f.cx.c).layouts;
}

} // namespace

// 6.4, E2: a nest of flex containers costs layouts in proportion to its depth. Each container laid its items out twice, the
// second time at the size the stretch gives (or the size it imposes on a column item), so a nest took twice the layouts at each
// level; one that stretches an item to the size it has, where nothing below reads it through a percentage, keeps the layout it
// has. The layouts of 6, 12 and 18 levels are on a line (equal steps), which neither an exponential nor a quadratic count is;
// the depths are small so that the exponential count it fails on ends.
TEST(Flex, NestedContainersAreLinearInTheirDepth) {
  for (bool column : {false, true}) {
    uint64_t a = nest_layouts(6, column), b = nest_layouts(12, column), c = nest_layouts(18, column);
    EXPECT_EQ(c - b, b - a) << (column ? "column" : "row") << ": " << a << " " << b << " " << c;
    EXPECT_LE(c, 4 * 18u + 8) << (column ? "column" : "row");
  }
}

// Where the second layout is made at every level, each box keeps the results it was asked before, so a nest costs no more
// than the square of its depth: without that it is two to the depth.
TEST(Flex, NestedContainersAreNotExponentialWhenEveryLevelIsLaidOutTwice) {
  for (NestShape shape : {NestShape::TallerSibling, NestShape::GrowingColumn, NestShape::PercentBelow}) {
    uint64_t c = adversarial_nest_layouts(10, shape);
    EXPECT_LE(c, 4 * 10u * 10u) << static_cast<int>(shape) << ": " << c;
  }
}

// ... and a percentage below an item makes the second layout a different one, so it is made: the item's height is the
// stretch's, and its child's percentage is of it (CSS Flexbox 1, 9.8).
TEST(Flex, StretchedItemWithAPercentageBelowIsLaidOutAgain) {
  FlexPage f("<div class=f style='height:100px'><div id=a><div id=b style='height:50%'></div></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").h, px(100));
  EXPECT_EQ(f.at("#b").h, px(50));
}

// CSS Flexbox 1, 9.8: a row item that will be stretched in a single line of definite height has that height while the
// contributions are measured, so a percentage height inside it reaches the container's max-content width through a ratio.
// The padding percentage of the second pass is of a width the first pass did not have, so the measure is made again.
TEST(Flex, AStretchedItemsHeightIsDefiniteWhileItIsMeasured) {
  FlexPage f("<div class=f id=f><div id=i><div id=r class=r></div></div></div>"
             "<div class=f id=g><div id=j style='padding-top:10%'><div id=s class=r></div></div></div>",
      ".f{display:flex;width:max-content;height:80px}.r{height:100%;aspect-ratio:1/1}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#f").w, px(80));
  EXPECT_EQ(f.at("#r").w, px(80));
  EXPECT_EQ(f.at("#g").w, px(80));
  EXPECT_EQ(f.at("#j").w, px(72));
}

// CSS Flexbox 1, 9.9.2 and CSS Sizing 3, 5.2.1: while a wrapping column's max-content cross size is found its items'
// percentage paddings and margins are zero; then they are of that size.
TEST(Flex, AWrappingColumnsIntrinsicWidthTakesCyclicEdgesAsZero) {
  const char * sheet = ".f{display:flex;flex-flow:column wrap;width:max-content;height:100px}.c{width:50px;height:5px}";
  FlexPage p("<div class=f id=f><div id=i style='padding-left:10%'><div id=c class=c></div></div></div>", sheet);
  ASSERT_NO_FATAL_FAILURE(p.lay_out());
  EXPECT_EQ(p.at("#f").w, px(50));
  EXPECT_EQ(p.at("#i").w, px(55));
  EXPECT_EQ(p.at("#c").x, px(5));
  FlexPage m("<div class=f id=f><div id=i style='margin-left:25%'><div class=c></div></div></div>", sheet);
  ASSERT_NO_FATAL_FAILURE(m.lay_out());
  EXPECT_EQ(m.at("#f").w, px(50));
}

// CSS Containment 2, 3.2: a size-contained flex container has its size before its items are laid out, so a stretched item
// has the empty container's height, or its contain-intrinsic one held to the min and max, and a column's items flex into it.
TEST(Flex, ASizeContainedContainerGivesItsItemsItsOwnSize) {
  FlexPage f("<div class=f style='contain:size'><div id=a></div></div>"
             "<div class=f style='contain:size;contain-intrinsic-height:40px;max-height:25px'><div id=b></div></div>"
             "<div class=f style='contain:size;flex-direction:column;contain-intrinsic-height:40px'><div id=c style='flex:1'></div>"
             "<div style='flex:1'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").h, px(0));
  EXPECT_EQ(f.at("#b").h, px(25));
  EXPECT_EQ(f.at("#c").h, px(20));
}

// CSS Flexbox 1, 9.4 step 10: the second round of a column with a collapsed item shares out the free space afresh.
TEST(Flex, AColumnsAutoMarginsAreThoseOfTheRoundWithoutItsCollapsedItem) {
  FlexPage f("<div class=f style='flex-direction:column;height:60px'><div id=a style='height:10px;margin-top:auto'></div>"
             "<div style='visibility:collapse;height:10px'></div></div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a").y, px(50));
}

namespace {

// The scrolling area of `id`, as its start in each logical axis and its size, in px.
struct Area {
  int x = 0, y = 0, w = 0, h = 0;
};

Area scrolling_area(const FlexPage & f, const char * id) {
  Area a;
  std::vector<const GLAY_Fragment *> stack{glay_layout_result_fragment(f.l.result)};
  while (!stack.empty()) {
    const GLAY_Fragment * k = stack.back();
    stack.pop_back();
    const GLAY_Box * b = glay_fragment_box(k);
    GLAY_LogicalRect r{};
    if (b && glay_box_node(b) == f.p.el(id) && glay_fragment_scrolling_area(k, &r)) {
      a = Area{glay_unit_to_raw(r.offset.inline_offset) / 64, glay_unit_to_raw(r.offset.block_offset) / 64,
          glay_unit_to_raw(r.size.inline_size) / 64, glay_unit_to_raw(r.size.block_size) / 64};
    }
    for (size_t i = 0; i < glay_fragment_child_count(k); i++) {
      stack.push_back(glay_fragment_child(k, i));
    }
  }
  return a;
}

} // namespace

// CSS Overflow 3, 2.3: a reversed axis has its scroll origin at its end: its scrolling area reaches toward the start by
// what overflows there, the end padding past it, and ends at the scrollport's end.
TEST(Flex, AReversedScrollContainerReachesTowardTheStart) {
  FlexPage f("<div class=f id=c style='flex-direction:column-reverse;padding:4px 0 8px'><div></div><div></div></div>"
             "<div class=f id=r style='flex-direction:row-reverse'><div style='width:80px'></div><div style='width:80px'></div></div>"
             "<div class=f id=w style='flex-wrap:wrap-reverse'><div style='width:80px'></div><div style='width:80px'></div></div>"
             "<div class=f id=u style='flex-direction:column-reverse;position:relative'><div></div>"
             "<div style='position:absolute;top:100px;width:200px'></div></div>",
      ".f{display:flex;overflow:hidden;width:100px;height:50px}.f>div{flex:none;width:30px;height:30px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  Area c = scrolling_area(f, "#c"), r = scrolling_area(f, "#r"), w = scrolling_area(f, "#w"), u = scrolling_area(f, "#u");
  EXPECT_EQ(c.y, -10);
  EXPECT_EQ(c.h, 72);
  EXPECT_EQ(r.x, -60);
  EXPECT_EQ(r.w, 160);
  EXPECT_EQ(w.y, -10);
  EXPECT_EQ(w.h, 60);
  EXPECT_EQ(u.w, 100);
  EXPECT_EQ(u.h, 50);
}

// CSS Box 4: `margin-trim` applies to block containers and multi-column containers, so a flex container trims nothing.
TEST(Flex, MarginTrimDoesNotApplyToAFlexContainer) {
  FlexPage f("<div class=f id=c style='flex-direction:column;margin-trim:block'><div id=a></div></div>",
      ".f>div{height:10px;margin:5px 0}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#c").h, px(20));
  EXPECT_EQ(f.at("#a").y, px(5));
}

// CSS Flexbox 1, 4: an absolutely positioned child ends the child text sequence before it.
TEST(Flex, AnAbsolutelyPositionedChildEndsATextSequence) {
  FlexPage f("<div class=f id=c style='flex-direction:column'>XX <span style='position:absolute'></span>XX</div>", "");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#c").h, px(40));
}

// CSS Flexbox 1, 4.1: an absolutely positioned child is painted as `order: 0` among the flex items.
TEST(Flex, AnAbsolutelyPositionedChildsOrderDoesNotOrderItsPainting) {
  FlexPage f("<div class=f style='height:20px'><div id=a style='order:10'></div><div id=b style='order:5'></div></div>",
      ".f>div{position:absolute;width:10px;height:10px;top:0;background:red}#b{background:lime}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  GLAY_PaintList * list = nullptr;
  ASSERT_EQ(glay_context_paint_list(f.cx.c, f.l.result, &list, nullptr), GLAY_OK);
  std::vector<const void *> painted;
  for (size_t i = 0; i < glay_paint_list_count(list); i++) {
    const GLAY_Box * b = glay_paint_list_item(list, i)->box;
    if (b && (glay_box_node(b) == f.p.el("#a") || glay_box_node(b) == f.p.el("#b"))) {
      painted.push_back(glay_box_node(b));
    }
  }
  glay_paint_list_destroy(list);
  ASSERT_FALSE(painted.empty());
  EXPECT_EQ(painted.back(), f.p.el("#b"));
}

namespace {

const std::string kLegacy = ".w{display:-webkit-box;width:100px;height:40px}";

std::vector<const void *> painted(FlexPage & f) {
  std::vector<const void *> out;
  GLAY_PaintList * list = nullptr;
  EXPECT_EQ(glay_context_paint_list(f.cx.c, f.l.result, &list, nullptr), GLAY_OK);
  for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
    const GLAY_Box * b = glay_paint_list_item(list, i)->box;
    if (b && !glay_box_anonymous(b) && (glay_box_node(b) == f.p.el("#a") || glay_box_node(b) == f.p.el("#b"))) {
      out.push_back(glay_box_node(b));
    }
  }
  glay_paint_list_destroy(list);
  return out;
}

} // namespace

// Compatibility Standard: a legacy box is a flex container whose items grow and shrink by -webkit-box-flex alone and
// have no automatic minimum; flex-grow has no effect.
TEST(Flex, ALegacyBoxSizesItsItemsByBoxFlex) {
  FlexPage f("<div class=w><div id=a style='-webkit-box-flex:1;width:10px'></div>"
             "<div id=b style='flex-grow:5;width:30px'></div></div>"
             "<div class=w style='width:30px'><div id=c style='-webkit-box-flex:1'>XXXX</div></div>"
             "<div class=w style='width:60px'><div id=d>XX XX</div><div id=e>XXXXXX</div></div>",
      kLegacy + ".w{font-size:10px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(0, 0, 70, 40));
  EXPECT_EQ(f.at("#b"), R(70, 0, 30, 40));
  EXPECT_EQ(f.at("#c").w, px(30));
  // A row item's automatic width is its shrink-to-fit width in the box, not its max-content one.
  EXPECT_EQ(f.at("#d").w, px(50));
  EXPECT_EQ(f.at("#e").x, px(50));
}

// -webkit-box-ordinal-group orders, -webkit-box-pack and -webkit-box-align align; order, align-self and
// justify-content have no effect.
TEST(Flex, ALegacyBoxOrdersAndAlignsByItsOwnProperties) {
  FlexPage f("<div class=w style='-webkit-box-pack:end;-webkit-box-align:end;justify-content:center'>"
             "<div id=a style='-webkit-box-ordinal-group:2'></div><div id=b style='order:-1;align-self:flex-start'></div></div>",
      kLegacy + ".w>div{width:10px;height:10px;background:red}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#b"), R(80, 30, 10, 10));
  EXPECT_EQ(f.at("#a"), R(90, 30, 10, 10));
  std::vector<const void *> order = painted(f);
  ASSERT_FALSE(order.empty());
  EXPECT_EQ(order.front(), f.p.el("#b"));
  EXPECT_EQ(order.back(), f.p.el("#a"));
}

// Inline-level children are not blockified: a run of them is one anonymous item, which an absolutely positioned child
// does not end (as Chromium).
TEST(Flex, ALegacyBoxMakesOneItemOfARunOfInlineChildren) {
  FlexPage f("<div class=w>XX<div style='position:absolute'></div><span>XX</span><div id=a></div></div>"
             "<div class=w style='-webkit-box-orient:vertical'><span id=s>XX</span> <span id=t>XX</span></div>",
      kLegacy + ".w{font:10px/10px Ahem}#a{width:10px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#a"), R(40, 0, 10, 40));
  EXPECT_EQ(f.at("#t").y, f.at("#s").y);
}

// A block-level box inside an inline box of a legacy box ends no item: the whole run is one, and holds the block between the
// anonymous blocks of what is before and after it. The item is independent, so the block's margins stay in it.
TEST(Flex, ABlockInsideAnInlineInALegacyBox) {
  FlexPage f("<div class=w><i id=a></i><span id=s>X<div id=b></div>YY</span><i id=c>Z</i><div id=d></div></div>",
      kLegacy + ".w{font:10px/10px Ahem}#b{height:5px;margin:3px 0}#d{width:10px}");
  ASSERT_NO_FATAL_FAILURE(f.lay_out());
  EXPECT_EQ(f.at("#b"), R(0, 13, 30, 5));
  EXPECT_EQ(f.at("#c"), R(20, 21, 10, 10));
  EXPECT_EQ(f.at("#d"), R(30, 0, 10, 40));
  FlexPage m("<div class=w><span><div id=b></div></span></div>", kLegacy + "#b{height:5px;margin:3px 0}");
  ASSERT_NO_FATAL_FAILURE(m.lay_out());
  EXPECT_EQ(m.at("#b").y, px(3));
}

// White space is rendered with the child text sequence it is part of, and not when the sequence is nothing else (CSS Flexbox
// 1, 4): what comes after it decides, a comment or a `display: none` element between them or not.
TEST(Flex, PreservedWhiteSpaceBelongsToItsSequence) {
  const struct {
    const char * body;
    int x;
  } cases[] = {{" X", 20}, {" <!-- -->X", 20}, {" <b style='display:none'></b>X", 20},
      {" <b style='display:contents'>X</b>", 20}, {" <b style='display:contents'> </b> X", 40}, {" ", 0}, {" <!-- --> ", 0},
      {" <b style='position:absolute'></b>X", 10}, {" <i></i>X", 10}, {" <b style='display:contents'><i></i></b>X", 10}};
  for (const char * display : {"flex", "inline-flex"}) {
    for (const auto & k : cases) {
      std::string body = std::string("<div class=w>") + k.body + "<div id=d></div></div>";
      FlexPage f(body.c_str(),
          std::string("body{font:10px/10px Ahem}.w{white-space:pre;height:20px;display:") + display + "}");
      ASSERT_NO_FATAL_FAILURE(f.lay_out());
      EXPECT_EQ(f.at("#d").x, px(k.x)) << display << " " << k.body;
    }
  }
}

// A column's item whose width is its fit-content width has its height from that width through its ratio. Content that is taller
// is its automatic minimum, which `min-height` turns off, and never its flex base size (CSS Flexbox 1, 9.2 E and 4.5).
TEST(Flex, AColumnItemsRatioGivesItsBaseAndItsContentItsMinimum) {
  const struct {
    const char * style;
    int width, height;
  } cases[] = {{"min-height:0", 60, 60}, {"", 130, 130}, {"min-height:0;height:min-content", 60, 60}, {"min-height:min-content", 60, 60},
      {"min-height:0;flex-basis:max-content", 60, 60}, {"min-height:0;width:50px;height:min-content", 50, 50},
      {"min-height:0;aspect-ratio:2/1", 60, 30}, {"min-height:0;min-width:80px", 80, 80}, {"min-height:0;max-width:40px", 40, 40}};
  for (const auto & k : cases) {
    std::string body = std::string("<div class=w><div id=a style='") + k.style + "'><div id=b></div></div></div>";
    FlexPage f(body.c_str(), ".w{display:flex;flex-direction:column;width:200px}#a{aspect-ratio:1/1;align-self:start;flex-shrink:0}"
                             "#b{width:60px;height:130px}");
    ASSERT_NO_FATAL_FAILURE(f.lay_out());
    EXPECT_EQ(f.at("#a"), R(0, 0, k.width, k.height)) << k.style;
  }
}
