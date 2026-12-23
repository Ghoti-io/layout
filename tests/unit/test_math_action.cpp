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

// `maction` with `selection` (MathML 4, "Bind Action to Sub-Expression"), which markup's styling shows where the caller asks for
// it (GMARK_CSS_STYLE_MATHML_ACTION_SELECTION), laid out. The children are spaces, so that every width is written in the page.

#include "../test_helpers.h"

#include <cstdint>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

struct ActionPage : Page {
  explicit ActionPage(const std::string & body, unsigned extensions = GMARK_CSS_STYLE_MATHML_ACTION_SELECTION)
      : Page(body, "body, math { font: 20px/1 Ahem }", false, true, glay_test_fonts(true), nullptr, nullptr, nullptr, nullptr, true) {
    EXPECT_EQ(gmark_cssom_document_register_mathml_presentational_hints(doc, nullptr), GMARK_CSS_OK);
    EXPECT_EQ(gmark_cssom_document_set_mathml_extensions(doc, extensions, nullptr), GMARK_CSS_OK);
    sync();
  }
};

// Every fragment's size and place, in px.
std::vector<double> flat(GLAY_Context * c) {
  std::vector<double> out;
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << (e.message ? e.message : "");
  if (!res) {
    return out;
  }
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    out.push_back(static_cast<double>(glay_unit_to_raw(glay_fragment_size(f).inline_size)) / 64);
    out.push_back(static_cast<double>(glay_unit_to_raw(glay_fragment_size(f).block_size)) / 64);
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      out.push_back(static_cast<double>(glay_unit_to_raw(glay_fragment_child_offset(f, i).inline_offset)) / 64);
      out.push_back(static_cast<double>(glay_unit_to_raw(glay_fragment_child_offset(f, i).block_offset)) / 64);
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return out;
}

// How wide the box of an element is, or -1.
double width_of(GLAY_Context * c, const GMARK_Tree_Node * node) {
  const GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  double width = -1;
  EXPECT_EQ(glay_context_layout(c, &env, &res, nullptr), GLAY_OK);
  std::vector<const GLAY_Fragment *> todo;
  if (res) {
    todo.push_back(glay_layout_result_fragment(res));
  }
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    const GLAY_Box * b = glay_fragment_box(f);
    todo.pop_back();
    if (b && !glay_box_anonymous(b) && glay_box_node(b) == node) {
      width = static_cast<double>(glay_unit_to_raw(glay_fragment_size(f).inline_size)) / 64;
    }
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  glay_layout_result_unref(res);
  return width;
}

// The size of the last fragment of the page that is the only child of the one before it: the child an `maction` shows.
std::vector<double> shown(const std::string & attributes, unsigned extensions = GMARK_CSS_STYLE_MATHML_ACTION_SELECTION,
    const std::string & second = "<mspace width=20px height=30px></mspace>") {
  ActionPage page("<math><maction " + attributes + "><mspace width=10px height=15px></mspace>" + second + "<mspace width=30px height=45px></mspace></maction></math>",
      extensions);
  Context context(page, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true));
  const std::vector<double> all = flat(context.c);
  return all.size() < 2 ? all : std::vector<double>(all.end() - 2, all.end());
}

using Size = std::vector<double>;

} // namespace

TEST(MathAction, ShowsTheChildThatIsSelected) {
  EXPECT_EQ(shown(""), (Size{10, 15}));
  EXPECT_EQ(shown("selection=1"), (Size{10, 15}));
  EXPECT_EQ(shown("actiontype=toggle selection=2"), (Size{20, 30}));
  EXPECT_EQ(shown("selection=3"), (Size{30, 45}));
  EXPECT_EQ(shown("selection=4"), (Size{10, 15})) << "beyond the last child";
  EXPECT_EQ(shown("selection=2", 0), (Size{10, 15})) << "MathML Core";
}

// A selected operator is the only child that has a box, so the action is an embellished operator (MathML Core, 3.2.4.1), with the
// operator's spacing about it, as where the operator stands there itself.
TEST(MathAction, ASelectedOperatorEmbellishesTheAction) {
  const auto row = [](const std::string & middle) {
    ActionPage page("<math id=f><mspace width=5px height=5px></mspace>" + middle + "<mspace width=5px height=5px></mspace></math>");
    Context context(page, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true));
    return width_of(context.c, page.el("#f"));
  };
  const double plain = row("<mo>=</mo>");
  EXPECT_GT(plain, 5 + 20 + 5 + 10) << "5/18em, 5.6px, on each side";
  EXPECT_EQ(row("<maction selection=2><mi>X</mi><mo>=</mo></maction>"), plain);
  EXPECT_EQ(row("<maction selection=1><mi>X</mi><mo>=</mo></maction>"), 30) << "no operator is shown";
}

TEST(MathAction, AnotherSelectionIsLaidOutAsFromScratch) {
  const std::string body = "<math><mrow><maction id=m><mi id=k1>X</mi><mspace id=k2 width=20px height=30px></mspace><mtable id=k3><mtr><mtd><mi>XX</mi></mtd></mtr></mtable>"
                           "<maction id=k4 selection=2><mi>X</mi><mi>XXXX</mi></maction></maction><mo>)</mo></mrow></math>";
  const char * const values[] = {"1", "2", "3", "4", "5", "0", "x"};
  std::mt19937 random(820);
  ActionPage live(body);
  Context cx(live, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true));
  std::vector<double> last = flat(cx.c);
  size_t moved = 0;
  for (int step = 0; step < 40 && !HasFailure(); step++) {
    const char * const value = values[random() % (sizeof values / sizeof values[0])];
    ASSERT_EQ(gmark_tree_element_set_attribute(live.el("#m"), nullptr, nullptr, "selection", value, std::strlen(value)), GMARK_TREE_OK);
    live.sync();
    const GLAY_Change changes[] = {{live.el("#k1"), GLAY_CHANGE_STYLE}, {live.el("#k2"), GLAY_CHANGE_STYLE}, {live.el("#k3"), GLAY_CHANGE_STYLE},
        {live.el("#k4"), GLAY_CHANGE_STYLE}};
    ASSERT_EQ(glay_context_changed(cx.c, changes, 4, nullptr), GLAY_OK);
    const std::vector<double> got = flat(cx.c);
    Context fresh(live, true, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(true));
    ASSERT_EQ(got, flat(fresh.c)) << step << ": " << value;
    moved += got != last;
    last = got;
  }
  EXPECT_GT(moved, 15u);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
