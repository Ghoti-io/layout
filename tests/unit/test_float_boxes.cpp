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

// The boxes that floats make (CSS 2 9.5 and 9.7; box_internal.h, GLAY_OOF_FLOAT): what floats, where its box is in the
// tree, what a restyle changes, and which slice each float no layout places yet is refused by.

#include "../test_helpers.h"

#include <string>
#include <vector>

// Read as C elsewhere: one of its structures ends with a flexible array member, which ISO C++ lacks.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
extern "C" {
#include "../../src/core/box_internal.h"
}
#pragma GCC diagnostic pop
extern "C" {
#include "../../src/flow/flow_internal.h"
}

namespace {

// A box and what is in it: its element's id (`_` an anonymous one), or its text in quotes (a `br`'s is a line feed); `~` before a float, `^`
// before an absolutely positioned box, and what is in it in parentheses.
std::string Shape(const GLAY_Box * b) {
  std::string s = glay__box_floats(b) ? "~" : glay__box_abspos(b) ? "^" : "";
  size_t n = 0;
  const char * text = glay_box_text(b, &n);
  if (text) {
    return s + "'" + std::string(text, n) + "'";
  }
  if (glay_box_anonymous(b)) {
    s += "_";
  } else {
    GMARK_Tree_Attribute at{};
    bool named = gmark_tree_element_get_attribute(static_cast<const GMARK_Tree_Node *>(glay_box_node(b)), nullptr, "id", &at);
    s += glay_box_pseudo(b) != GLAY_PSEUDO_NONE ? "::" : named ? std::string(at.value, at.value_length) : "?";
  }
  if (const GLAY_Box * k = glay_box_first_child(b)) {
    s += "(";
    for (; k; k = glay_box_next_sibling(k)) {
      s += Shape(k) + (glay_box_next_sibling(k) ? " " : "");
    }
    s += ")";
  }
  return s;
}

const GLAY_Box * Find(const GLAY_Box * b, const void * node) {
  if (!glay_box_anonymous(b) && glay_box_node(b) == node) {
    return b;
  }
  for (const GLAY_Box * k = glay_box_first_child(b); k; k = glay_box_next_sibling(k)) {
    if (const GLAY_Box * f = Find(k, node)) {
      return f;
    }
  }
  return nullptr;
}

// Lays the page out in the reporting form, and gives the shape of element `id`'s box.
std::string Lay(Context & cx, const Page & p, const char * id) {
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e{};
  GLAY_Environment env = viewport(800, 600);
  EXPECT_EQ(glay_context_layout(cx.c, &env, &res, &e), GLAY_OK) << e.message;
  glay_layout_result_unref(res);
  GLAY_ContextView v;
  glay__context_view(cx.c, &v);
  const GLAY_Box * b = v.boxes ? Find(glay_box_tree_root(v.boxes), p.el(id)) : nullptr;
  return b ? Shape(b) : "";
}

struct Case {
  const char * body;
  const char * sheet;
  const char * shape; // #a's
  std::vector<std::string> refused;
};

void Check(const std::vector<Case> & cases) {
  for (const Case & k : cases) {
    SCOPED_TRACE(std::string(k.body) + " " + k.sheet);
    Page p(k.body, std::string(".f{float:left}") + k.sheet);
    Context cx(p, false);
    EXPECT_EQ(Lay(cx, p, "#a"), k.shape);
    EXPECT_EQ(cx.refused.features, k.refused);
  }
}

} // namespace

// CSS 2 9.7: `float` other than `none` computes the display to a block-level one, whatever it was.
TEST(FloatBoxes, AFloatIsBlockLevel) {
  for (const char * display : {"inline", "inline-block", "block", "inline-flex", "inline-grid", "flow-root", "list-item"}) {
    SCOPED_TRACE(display);
    Page p("<div id=a><i id=f>X</i></div>", std::string("#f{float:left;list-style:none;display:") + display + "}");
    Context cx(p, false);
    std::string shape = Lay(cx, p, "#a");
    EXPECT_EQ(shape.substr(0, 5), "a(~f(") << shape;
    EXPECT_EQ(cx.refused.features, std::vector<std::string>{"float (7.F2)"});
  }
}

TEST(FloatBoxes, EverySideFloats) {
  for (const char * side : {"left", "right", "inline-start", "inline-end"}) {
    Page p("<div id=a><div id=f></div></div>", std::string("#f{float:") + side + "}");
    Context cx(p, false);
    EXPECT_EQ(Lay(cx, p, "#a"), "a(~f)") << side;
  }
}

// CSS 2 9.5: a float is out of flow. It is in the box it is met in, breaks no inline box, and neither starts nor ends
// the anonymous block box of the inline content around it.
TEST(FloatBoxes, AFloatIsInTheBoxItIsMetIn) {
  Check({
      {"<div id=a>X<i id=f class=f>Y</i>Z</div>", "", "a('X' ~f('Y') 'Z')", {"float in text (7.F3)"}},
      {"<div id=a><b id=b>X<div id=f class=f>Y</div>Z</b></div>", "", "a(b('X' ~f('Y') 'Z'))", {"float in text (7.F3)"}},
      {"<div id=a><b id=b><i id=i>X<div id=f class=f></div></i></b></div>", "", "a(b(i('X' ~f)))", {"float in text (7.F3)"}},
      {"<div id=a><div id=f class=f></div><div id=b></div></div>", "", "a(~f b)", {"float (7.F2)"}},
      {"<div id=a><div id=b></div>X<div id=f class=f></div>Y</div>", "", "a(b _('X' ~f 'Y'))", {"float in text (7.F3)"}},
      {"<div id=a><i id=f class=f></i><i id=g class=f></i></div>", "", "a(~f ~g)", {"float (7.F2)", "float (7.F2)"}},
  });
}

// CSS Flexbox 1, 4, and CSS Grid 2: `float` has no effect on an item. CSS 2 9.7: it computes to `none` on an absolutely
// positioned box. `display: none` and `contents` have no box to float.
TEST(FloatBoxes, WhatDoesNotFloat) {
  Check({
      {"<div id=a><div id=f class=f></div></div>", "#a{display:flex}", "a(f)", {}},
      {"<div id=a><div id=f class=f></div></div>", "#a{display:grid}", "a(f)", {}},
      {"<div id=a><div id=c><div id=f class=f></div></div></div>", "#a{display:flex}#c{display:contents}", "a(f)", {}},
      {"<div id=a><div id=f class=f></div></div>", "#f{position:absolute}", "a(^f)", {}},
      {"<div id=a><div id=f class=f></div></div>", "#f{position:fixed}", "a(^f)", {}},
      {"<div id=a><div id=f class=f></div></div>", "#f{display:none}", "a", {}},
      {"<div id=a><div id=f class=f><div id=b></div></div></div>", "#f{display:contents}", "a(b)", {}},
      {"<div id=a><div id=f class=f></div></div>", "#f{position:relative}", "a(~f)", {"float (7.F2)"}},
      {"<div id=a><div id=b><div id=f class=f></div></div></div>", "#a{display:flex}", "a(b(~f))", {"float (7.F2)"}},
  });
}

// What other slices build is refused by their names, and `clear` where it applies: to a block-level box and to a `br`
// (CSS 2 9.5.2), not to an inline-level box or an item.
TEST(FloatBoxes, RefusalsNameTheirSlice) {
  Check({
      {"<div id=a><div id=f></div></div>", "#f{float:footnote}", "a(f)", {"float: footnote (7.Z5)"}},
      {"<div id=a><div id=f></div></div>", "#f{float:block-start}", "a(f)", {"float: a page float (7.Z4)"}},
      {"<div id=a></div>", "html{float:left}", "a", {"float on the root element (7.F2)"}},
      {"<div id=a><div id=b></div></div>", "#b{clear:both}", "a(b)", {"clear (7.F2)"}},
      {"<div id=a>X<br id=b></div>", "#b{clear:left}", "a('X' '\n')", {"clear on a br (7.F3)"}},
      {"<div id=a>X<i id=b></i></div>", "#b{clear:left}", "a('X' b)", {}},
      {"<div id=a>X<i id=b></i></div>", "#b{clear:left;display:inline-block}", "a('X' b)", {}},
      {"<div id=a><i id=b></i></div>", "#a{display:flex}#b{clear:left}", "a(b)", {}},
  });
}

// A change of `float` moves a box out of the flow and back, and the tree is the one a new context makes.
TEST(FloatBoxes, ARestyleOfFloat) {
  Page p("<div id=a>X<b id=b>Y<span id=s>Z</span></b></div>");
  Context cx(p, false);
  EXPECT_EQ(Lay(cx, p, "#a"), "a('X' b('Y' s('Z')))");
  for (const char * style : {"float:left", "float:right", "position:absolute", "float:left", "", "display:block", "display:block;float:left", ""}) {
    SCOPED_TRACE(style);
    ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#s"), nullptr, nullptr, "style", style, std::strlen(style)), GMARK_TREE_OK);
    GLAY_Change change = {p.el("#s"), GLAY_CHANGE_STYLE};
    p.sync();
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, nullptr), GLAY_OK);
    cx.refused.features.clear();
    std::string shape = Lay(cx, p, "#a");
    Context fresh(p, false);
    EXPECT_EQ(shape, Lay(fresh, p, "#a"));
    EXPECT_EQ(shape.find("~s") != std::string::npos, std::string(style).find("float") != std::string::npos) << shape;
    EXPECT_EQ(cx.refused.features, fresh.refused.features);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
