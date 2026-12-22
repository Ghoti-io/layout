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

// The padding accessor for painting (paint_box.h; design.md, "The box accessor"). Each test lays a page out and checks
// what the accessor says against the specification's arithmetic: a percentage `padding` is a percentage of the width
// of the containing block (CSS Box Model 3, 5.1), whatever the box is an item or a cell of. A defect planted in what
// the accessor says (the sides in the wrong order, a percentage kept as a length, the box's width in place of its
// containing block's) is seen to fail the same check that passes the clean accessor.

#include "../test_helpers.h"

#include <ghoti.io/markup/css/css_computed.h>

#include <string>
#include <vector>

namespace {

const char * const kBase = "body{margin:0;font:10px/10px Ahem}";

struct Laid {
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  Laid() = default;
  Laid(const Laid &) = delete;
  Laid & operator=(const Laid &) = delete;
  ~Laid() {
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
  }
  void lay(Context & cx, double width = 800, double height = 600) {
    GLAY_Environment env = viewport(width, height);
    GLAY_Error e{};
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  }
  // The decorations item of the element `selector`.
  const GLAY_PaintItem * decorations(const Page & p, const char * selector) const {
    const void * node = p.el(selector);
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == node) {
        return it;
      }
    }
    return nullptr;
  }
};

enum class Plant { NONE, SIDES_ROTATED, PERCENT_AS_LENGTH, OWN_WIDTH };

// What the accessor says of `id`, with `plant` applied to its answer; the sides in px.
std::vector<double> said(const Laid & d, const Page & p, const char * id, Plant plant) {
  const GLAY_PaintItem * it = d.decorations(p, id);
  GLAY_Unit u[4];
  if (!it || !glay_fragment_padding(it->fragment, u)) {
    return {};
  }
  std::vector<double> v{glay_unit_to_px(u[0]), glay_unit_to_px(u[1]), glay_unit_to_px(u[2]), glay_unit_to_px(u[3])};
  if (plant == Plant::SIDES_ROTATED) {
    v = {v[3], v[0], v[1], v[2]};
  }
  else if (plant == Plant::PERCENT_AS_LENGTH) {
    v = {10, 5, 2.5, 20};
  }
  else if (plant == Plant::OWN_WIDTH) {
    double w = glay_unit_to_px(glay_fragment_size(it->fragment).inline_size);
    v = {w * 0.1, w * 0.05, w * 0.025, 20};
  }
  return v;
}

const char * const kPadding = "padding:10% 5% 2.5% 20px;";

}  // namespace

// A block in a 400px container: the percentages are of 400px, the sides are in the order top, right, bottom, left.
TEST(PaintBox, PercentagePaddingOfABlockIsOfItsContainingBlock) {
  Page p("<div id=c><div id=b>x</div></div>",
      std::string(kBase) + "#c{width:400px}#b{width:100px;" + kPadding + "}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  const std::vector<double> want{40, 20, 10, 20};
  EXPECT_EQ(said(d, p, "#b", Plant::NONE), want);
  EXPECT_NE(said(d, p, "#b", Plant::SIDES_ROTATED), want);
  EXPECT_NE(said(d, p, "#b", Plant::PERCENT_AS_LENGTH), want);
  EXPECT_NE(said(d, p, "#b", Plant::OWN_WIDTH), want);
}

// The same of an inline box (its containing block is the block it is in, 400px), of an absolutely positioned box (the
// padding box of its containing block: 300px plus its padding), and of a replaced element.
TEST(PaintBox, PercentagePaddingOfAnInlineBoxAnAbsoluteBoxAndAReplacedElement) {
  Page p("<div id=c><span id=s>x</span><div id=a>x</div></div><div id=r style='width:400px'><img id=i width=10 height=10></div>",
      std::string(kBase) + "#c{width:300px;padding:0 50px;position:relative}#s{" + kPadding +
          "}#a{position:absolute;width:10px;" + kPadding + "}#i{" + kPadding + "}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  EXPECT_EQ(said(d, p, "#s", Plant::NONE), (std::vector<double>{30, 15, 7.5, 20}));
  EXPECT_EQ(said(d, p, "#a", Plant::NONE), (std::vector<double>{40, 20, 10, 20}));
  EXPECT_EQ(said(d, p, "#i", Plant::NONE), (std::vector<double>{40, 20, 10, 20}));
  EXPECT_NE(said(d, p, "#a", Plant::OWN_WIDTH), said(d, p, "#a", Plant::NONE));
}

// A flex or grid container's, and an item's: of the container's content box, and of the item's grid area.
TEST(PaintBox, PercentagePaddingOfFlexAndGrid) {
  Page p("<div id=c><div id=f><div id=i>x</div></div><div id=g><div id=j>x</div></div></div>",
      std::string(kBase) + "#c{width:400px}#f{display:flex;" + kPadding + "}#g{display:grid;grid-template-columns:200px;" +
          kPadding + "}#i,#j{" + kPadding + "}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  EXPECT_EQ(said(d, p, "#f", Plant::NONE), (std::vector<double>{40, 20, 10, 20}));
  EXPECT_EQ(said(d, p, "#g", Plant::NONE), (std::vector<double>{40, 20, 10, 20}));
  EXPECT_EQ(said(d, p, "#i", Plant::NONE), (std::vector<double>{36, 18, 9, 20}));
  EXPECT_EQ(said(d, p, "#j", Plant::NONE), (std::vector<double>{20, 10, 5, 20}));
}

// The element's zoom is in the padding and the margins, as it is in the fragment's size: a painter multiplies none of them.
TEST(PaintBox, TheZoomIsInThePaddingAndTheMargins) {
  Page p("<div id=b>x</div><img id=i width=10 height=10><p><span id=s>x</span></p>",
      std::string(kBase) + "#b,#i,#s{zoom:2;padding:3px 4px 5px 6px;margin:1px 2px 3px 4px}#b{width:50px;height:10px}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  for (const char * id : {"#b", "#i", "#s"}) {
    EXPECT_EQ(said(d, p, id, Plant::NONE), (std::vector<double>{6, 8, 10, 12})) << id;
  }
  const GLAY_PaintItem * it = d.decorations(p, "#b");
  ASSERT_NE(it, nullptr);
  EXPECT_EQ(glay_unit_to_px(it->rect.width), 100 + 8 + 12);
  ASSERT_TRUE(it->has_margin);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_TOP]), 2);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_LEFT]), 8);
}

// A padding that is a length is the length, and no padding is zero; the writing mode turns the physical sides, not the
// order.
TEST(PaintBox, LengthsZeroAndWritingModes) {
  Page p("<div id=a style='padding:3px 4px 5px 6px'>x</div><div id=z>x</div>"
         "<div id=v style='writing-mode:vertical-rl;padding-inline-start:7px;padding-block-end:9px'>x</div>",
      std::string(kBase));
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  EXPECT_EQ(said(d, p, "#a", Plant::NONE), (std::vector<double>{3, 4, 5, 6}));
  EXPECT_EQ(said(d, p, "#z", Plant::NONE), (std::vector<double>{0, 0, 0, 0}));
  // vertical-rl: inline-start is the top, block-end is the left.
  EXPECT_EQ(said(d, p, "#v", Plant::NONE), (std::vector<double>{7, 0, 0, 9}));
}

// A fragment that is no box's, or none at all, has no padding to give, and the call does not touch what it is given.
TEST(PaintBox, NoPaddingForNothing) {
  Page p("<p id=p>X</p>", std::string(kBase) + "p{margin:0}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  GLAY_Unit u[4];
  for (GLAY_Unit & x : u) {
    x.raw = 4928;
  }
  EXPECT_FALSE(glay_fragment_padding(nullptr, u));
  EXPECT_FALSE(glay_fragment_padding(glay_layout_result_fragment(d.result), nullptr));
  EXPECT_EQ(u[0].raw, 4928);
}

// The margins on a paint item are the ones layout used: a percentage of the containing block's width and an `auto` solved.
TEST(PaintBox, ItemsCarryTheUsedMargins) {
  Page p("<div id=c><div id=b>x</div></div>", std::string(kBase) + "#c{width:400px}#b{width:100px;margin:5% auto 0 auto}");
  Context cx(p);
  Laid d;
  ASSERT_NO_FATAL_FAILURE(d.lay(cx));
  const GLAY_PaintItem * it = d.decorations(p, "#b");
  ASSERT_NE(it, nullptr);
  ASSERT_TRUE(it->has_margin);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_TOP]), 20);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_RIGHT]), 150);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_BOTTOM]), 0);
  EXPECT_EQ(glay_unit_to_px(it->margin[GMARK_CSS_SIDE_LEFT]), 150);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
