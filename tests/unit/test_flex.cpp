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

// What is not built is refused by name, never laid out wrongly.
TEST(Flex, UnbuiltFeaturesAreRefused) {
  struct Case {
    const char * sheet;
    const char * feature;
  } cases[] = {
      {".f{flex-direction:column}", "flex-direction"},
      {".f{justify-content:center}", "justify-content"},
      {".f{align-items:center}", "align-items"},
      {".f{writing-mode:vertical-rl}", "vertical writing mode"},
      {".f{direction:rtl}", "right-to-left"},
      {".f>div{margin-left:auto}", "auto margin"},
      {".f>div{aspect-ratio:2}", "aspect-ratio"},
      {".f>div{align-self:center}", "align-self"},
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

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
