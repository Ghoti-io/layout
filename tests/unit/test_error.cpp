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

// What a failing layout says (design.md §8): every member of the GLAY_Error written, the node where the failure has
// one, and layout-inline's own error where it began there.

#include "../test_helpers.h"

#include <string>
#include <vector>

// src/flow/paragraph_internal.h, which is no header for C++.
extern "C" GLAY_Result glay__inline_to_glay(GLAYINLINE_Result r, const GLAYINLINE_Error * e, GLAY_Error * error);

namespace {

// Lay `p` out in a context with the given limits, expecting `want`, into an error that starts as garbage. An error with no field
// is a failure here, and has an empty one for the caller to compare.
GLAY_Error fails(const Page & p, GLAY_Result want, uint64_t max_text_bytes = 0) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  GLAY_Limits limits{};
  limits.max_text_bytes = max_text_bytes;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e;
  std::memset(&e, 0xA5, sizeof e);
  const GLAY_Result got = glay_context_layout(c, &env, &res, &e);
  if (got == GLAY_OK) { // which writes no error
    e = GLAY_Error{};
  }
  EXPECT_EQ(got, want) << (e.message ? e.message : "");
  EXPECT_EQ(res, nullptr);
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  if (!e.field) {
    ADD_FAILURE() << "the layout named no field: is what this page asks for built now?";
    e.field = "";
  }
  return e;
}

const char * const kBase = "body{font:20px Ahem}";

} // namespace

TEST(Errors, ARefusedPropertyNamesItsElement) {
  // "copy-into" is not built (7.P3c), so this stays refused.
  Page p("<div>X</div><div id=a style='copy-into:h element'>X</div>", kBase, false, true);
  GLAY_Error e = fails(p, GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(e.result, GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "copy-into");
  EXPECT_EQ(e.node, p.el("#a"));
  EXPECT_EQ(e.layout_inline.result, GLAYINLINE_OK);
  EXPECT_EQ(e.layout_inline.message, nullptr);
}

TEST(Errors, ALimitNamesTheNodeItWasReachedAt) {
  Page p("<div id=a>XXXXXXXXXXXXXXXX</div>", kBase);
  GLAY_Error e = fails(p, GLAY_ERR_LIMIT, 8);
  EXPECT_STREQ(e.field, "max_text_bytes");
  EXPECT_EQ(e.node, gmark_tree_node_first_child(p.el("#a")));
  EXPECT_EQ(e.layout_inline.result, GLAYINLINE_OK);
}

namespace {

// The fragments of a fragment tree, the root among them.
uint64_t fragments(const GLAY_Fragment * root) {
  uint64_t n = 0;
  std::vector<const GLAY_Fragment *> todo(1, root);
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    n++;
    for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  return n;
}

// Lay `p` out under `max_fragments`; `*made`, when given, is how many the tree has.
GLAY_Result under(const Page & p, uint64_t max_fragments, uint64_t * made, GLAY_Error * e) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  GLAY_Limits limits{};
  limits.max_fragments = max_fragments;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Result r = glay_context_layout(c, &env, &res, e);
  if (made && res) {
    *made = fragments(glay_layout_result_fragment(res));
  }
  glay_layout_result_unref(res);
  glay_context_destroy(c);
  return r;
}

} // namespace

TEST(Errors, TheFragmentLimitIsTheTreesCount) {
  Page p("<div id=a><div>X</div><div>X<br>X</div></div><div style='display:inline-block'><div>X</div></div>", kBase);
  uint64_t made = 0;
  GLAY_Error e{};
  ASSERT_EQ(under(p, 0, &made, &e), GLAY_OK);
  ASSERT_GT(made, 8u);
  EXPECT_EQ(under(p, made, nullptr, &e), GLAY_OK) << e.message;
  EXPECT_EQ(under(p, made - 1, nullptr, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_fragments");
  EXPECT_EQ(e.node, nullptr); // the whole tree's count, which is no node's
  // Reached inside an element, it names the element whose subtree first passed it.
  EXPECT_EQ(under(p, 2, nullptr, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_fragments");
  EXPECT_NE(e.node, nullptr);
}

// The count is the tree's, not the work's: a relayout that reuses what it laid out before is held to the same limit.
TEST(Errors, TheFragmentLimitHoldsOnARelayout) {
  Page p("<div id=a><div>X</div></div><div id=b><div>X</div></div>", kBase);
  uint64_t made = 0;
  GLAY_Error e{};
  ASSERT_EQ(under(p, 0, &made, &e), GLAY_OK);
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  GLAY_Limits limits{};
  limits.max_fragments = made;
  o.limits = &limits;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * res = nullptr;
  ASSERT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_OK) << e.message;
  glay_layout_result_unref(res);
  res = nullptr;
  GMARK_Tree_Node * more = nullptr;
  ASSERT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, "div", &more), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(p.el("#b"), more), GMARK_TREE_OK);
  p.sync();
  GLAY_Change change{p.el("#b"), GLAY_CHANGE_CHILDREN};
  ASSERT_EQ(glay_context_changed(c, &change, 1, &e), GLAY_OK);
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "max_fragments");
  EXPECT_EQ(res, nullptr);
  glay_context_destroy(c);
}

// No length of a page makes layout-inline fail (Saturation.NoLengthOnAParagraphEndsInAnError), so its error is given here.
TEST(Errors, ALayoutInlineFailureKeepsItsError) {
  GLAYINLINE_Error from{};
  from.result = GLAYINLINE_ERR_LIMIT;
  from.message = "a paragraph's message";
  from.offset = 7;
  GLAY_Error e{};
  EXPECT_EQ(glay__inline_to_glay(from.result, &from, &e), GLAY_ERR_LIMIT);
  EXPECT_EQ(e.result, GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "layout-inline");
  EXPECT_STREQ(e.message, from.message);
  EXPECT_EQ(e.layout_inline.result, GLAYINLINE_ERR_LIMIT);
  EXPECT_STREQ(e.layout_inline.message, from.message);
  EXPECT_EQ(e.layout_inline.offset, 7u);
}

TEST(Errors, AFailureOfTheCallHasNoNode) {
  Page p("<div>X</div>", kBase);
  Context cx(p);
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error e;
  std::memset(&e, 0xA5, sizeof e);
  EXPECT_EQ(glay_context_layout(cx.c, nullptr, &res, &e), GLAY_ERR_INVALID);
  EXPECT_EQ(e.node, nullptr);
  EXPECT_EQ(e.layout_inline.result, GLAYINLINE_OK);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
