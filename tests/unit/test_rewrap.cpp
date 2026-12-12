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

// The no-rewrap invariant (design.md §2): a box sized to its content's max-content fits that content on one line again,
// and one sized to its min-content breaks no word that min-content did not, over paragraphs whose advances are not
// multiples of 1/64 px. A measured size is rounded up to the unit, so the text fits in it.

#include "../test_helpers.h"

extern "C" {
#include "../../src/flow/inline_internal.h"
}

namespace {

struct Line {
  double extent; // px
  double width;  // the block container's, px
};

// The lines of the block container of `node`, and its width, from the fragment tree (iteratively).
std::vector<Line> lines_of(const GLAY_Fragment * root, const void * node) {
  std::vector<Line> out;
  std::vector<const GLAY_Fragment *> todo(1, root);
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    if (b && glay_box_node(b) == node && !glay_box_anonymous(b)) {
      double width = glay_unit_to_px(glay_fragment_size(f).inline_size);
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        const GLAY_Fragment * k = glay_fragment_child(f, i);
        const GLAYINLINE_Line * line = glay__inline_fragment_line(k, nullptr, nullptr);
        if (line) {
          out.push_back({line->extent, width});
        }
      }
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  return out;
}

const char * const kWords = "X XXXXXXX XX XXXXX X XXX XXXX XXXXXXXXX X";

} // namespace

TEST(Rewrap, AMeasuredSizeFitsItsContent) {
  const double ems[] = {13, 17, 31, 13.3, 17.77};
  const char * const spacing[] = {"0px", "0.37px", "0.1px", "-0.21px", "1.013px"};
  size_t cases = 0;
  for (double em : ems) {
    for (const char * ls : spacing) {
      std::string what = std::to_string(em) + "px, letter-spacing " + ls;
      std::string sheet = "body{font:" + std::to_string(em) + "px/1 Ahem;width:9000px}div{letter-spacing:" + ls +
          ";word-spacing:0.13px}#max{width:max-content}#min{width:min-content}#shrink{display:inline-block}";
      Page p(std::string("<div id=max>") + kWords + "</div><div id=min>" + kWords + "</div><div id=shrink>" + kWords +
              "</div>",
          sheet);
      Context cx(p);
      GLAY_Environment env = viewport(20000, 800);
      GLAY_LayoutResult * res = nullptr;
      ASSERT_EQ(glay_context_layout(cx.c, &env, &res, nullptr), GLAY_OK) << what;
      const GLAY_Fragment * root = glay_layout_result_fragment(res);
      for (const char * id : {"#max", "#shrink"}) {
        std::vector<Line> lines = lines_of(root, p.el(id));
        ASSERT_EQ(lines.size(), 1u) << what << " " << id;
        EXPECT_LE(lines[0].extent, lines[0].width) << what << " " << id;
        EXPECT_LT(lines[0].width - lines[0].extent, 1.0 / 64.0) << what << " " << id << ": not sized to its content";
      }
      std::vector<Line> lines = lines_of(root, p.el("#min"));
      ASSERT_FALSE(lines.empty()) << what;
      bool longest = false;
      for (const Line & l : lines) {
        EXPECT_LE(l.extent, l.width) << what << ": a word wider than the min-content size";
        longest = longest || l.width - l.extent < 1.0 / 64.0;
      }
      EXPECT_TRUE(longest) << what << ": no line is as wide as the min-content size";
      glay_layout_result_unref(res);
      cases++;
    }
  }
  EXPECT_EQ(cases, 25u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
