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

namespace {

// Lay `p` out in a context with the given limits, expecting `want`, into an error that starts as garbage.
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
  EXPECT_EQ(glay_context_layout(c, &env, &res, &e), want) << (e.message ? e.message : "");
  EXPECT_EQ(res, nullptr);
  glay_context_destroy(c);
  return e;
}

const char * const kBase = "body{font:20px Ahem}";

} // namespace

TEST(Errors, ARefusedPropertyNamesItsElement) {
  Page p("<div>X</div><div id=a style='float:left'>X</div>", kBase);
  GLAY_Error e = fails(p, GLAY_ERR_UNSUPPORTED);
  EXPECT_EQ(e.result, GLAY_ERR_UNSUPPORTED);
  EXPECT_STREQ(e.field, "float");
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

TEST(Errors, ALayoutInlineFailureKeepsItsError) {
  // A saturated line height is past what a paragraph's grid holds at this size (design.md §12).
  Page p("<div id=a>X</div>", std::string(kBase) + "#a{line-height:33554431px}");
  GLAY_Error e = fails(p, GLAY_ERR_LIMIT);
  EXPECT_STREQ(e.field, "layout-inline");
  EXPECT_EQ(e.node, p.el("#a"));
  EXPECT_EQ(e.layout_inline.result, GLAYINLINE_ERR_LIMIT);
  ASSERT_NE(e.layout_inline.message, nullptr);
  EXPECT_STREQ(e.message, e.layout_inline.message);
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
