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

// Flow-relative longhands (CSS Logical 1) lay out as the physical ones they map to in the element's own writing mode
// and direction, and the flow-relative overflow properties (CSS Overflow 3) as theirs.

#include "../test_helpers.h"

#include <string>
#include <vector>

namespace {

const char * const kBody = "<div id=o><div id=a><div id=b>X</div></div></div><div id=z></div>";

// Every fragment's place, size and scrollable overflow, in preorder, under `sheet`.
std::string rects(const std::string & sheet) {
  Page p(kBody, "body{font:20px/1 Ahem}" + sheet);
  Context cx(p);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << sheet << ": " << (e.message ? e.message : "");
  if (!res) {
    return std::string();
  }
  std::string out;
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    GLAY_LogicalSize size = glay_fragment_size(f);
    GLAY_LogicalRect v = glay_fragment_overflow(f);
    out += "[" + std::to_string(glay_unit_to_px(size.inline_size)) + " " + std::to_string(glay_unit_to_px(size.block_size)) + " " +
           std::to_string(glay_unit_to_px(v.size.inline_size)) + " " + std::to_string(glay_unit_to_px(v.size.block_size)) + "]";
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      GLAY_LogicalOffset at = glay_fragment_child_offset(f, i);
      out += std::to_string(glay_unit_to_px(at.inline_offset)) + "," + std::to_string(glay_unit_to_px(at.block_offset)) + ";";
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

} // namespace

TEST(Logical, LonghandsAreThePhysicalOnesOfTheElementsOwnFlow) {
  const struct {
    const char * flow;
    const char * logical;
    const char * physical;
  } cases[] = {
      {"", "margin-inline-start:7px;margin-block-start:11px", "margin-left:7px;margin-top:11px"},
      {"direction:rtl", "margin-inline-start:7px;width:50px", "margin-right:7px;width:50px"},
      {"writing-mode:vertical-rl", "margin-inline-start:7px;margin-block-start:11px", "margin-top:7px;margin-right:11px"},
      {"writing-mode:vertical-lr", "padding-inline-end:7px;padding-block-end:11px", "padding-bottom:7px;padding-right:11px"},
      {"writing-mode:sideways-lr", "margin-inline-start:7px;margin-block-start:11px;height:50px",
          "margin-bottom:7px;margin-left:11px;height:50px"},
      {"", "border-inline-start:3px solid;border-block-end:5px solid", "border-left:3px solid;border-bottom:5px solid"},
      {"writing-mode:vertical-rl", "inline-size:50px;block-size:30px", "height:50px;width:30px"},
      {"writing-mode:vertical-rl", "inline-size:50px;min-block-size:60px;max-inline-size:40px",
          "height:50px;min-width:60px;max-height:40px"},
  };
  for (const auto & k : cases) {
    std::string base = std::string("#a{") + k.flow + ";";
    EXPECT_EQ(rects(base + k.logical + "}"), rects(base + k.physical + "}")) << k.flow << " " << k.logical;
    EXPECT_NE(rects(base + k.logical + "}"), rects(base + "}")) << "the case shows nothing: " << k.logical;
  }
}

// A box that is not `overflow: visible` establishes a block formatting context, so its child's margin stays inside it
// (CSS 2 §8.3.1). The flow-relative properties name the same two axes.
TEST(Logical, FlowRelativeOverflowIsThePhysicalPropertyOfTheAxis) {
  const std::string base = "#b{margin-top:20px;margin-left:30px}#a{";
  const std::string visible = rects(base + "}");
  for (const char * value : {"hidden", "scroll", "auto"}) {
    for (const char * flow : {"", "writing-mode:vertical-rl;"}) {
      bool vertical = *flow != 0;
      std::string v = value;
      std::string block = rects(base + flow + "overflow-block:" + v + "}");
      std::string inl = rects(base + flow + "overflow-inline:" + v + "}");
      EXPECT_EQ(block, rects(base + flow + (vertical ? "overflow-x:" : "overflow-y:") + v + "}")) << flow << v;
      EXPECT_EQ(inl, rects(base + flow + (vertical ? "overflow-y:" : "overflow-x:") + v + "}")) << flow << v;
      if (!vertical) {
        EXPECT_NE(block, visible) << v;
      }
    }
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
