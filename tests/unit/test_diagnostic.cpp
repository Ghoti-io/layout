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

// A replaced element nothing measured is laid out as one with no natural size and said in the layout result
// (GLAY_DIAG_MISSING_MEASURE; context.h, design.md §12).

#include "../test_helpers.h"

#include <cstdlib>
#include <vector>

namespace {

const char * const kBase = "body{font:20px/1 Ahem}";

struct Out {
  GLAY_Result result = GLAY_OK;
  GLAY_LayoutResult * res = nullptr;
  GLAY_Error error{};
  std::vector<const void *> nodes;
  ~Out() {
    glay_layout_result_unref(res);
  }
  void lay(GLAY_Context * c) {
    GLAY_Environment env = viewport(800, 600);
    glay_layout_result_unref(res);
    res = nullptr;
    nodes.clear();
    result = glay_context_layout(c, &env, &res, &error);
    size_t n = 99;
    const GLAY_Diagnostic * d = glay_layout_result_diagnostics(res, &n);
    EXPECT_EQ(d == nullptr, n == 0);
    for (size_t i = 0; i < n; i++) {
      EXPECT_EQ(d[i].code, GLAY_DIAG_MISSING_MEASURE);
      nodes.push_back(d[i].node);
    }
  }
};

GLAY_Context * make(const Page & p, bool strict_diagnostics) {
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = p.t();
  o.registry = registry();
  o.strict_diagnostics = strict_diagnostics;
  GLAY_Context * c = nullptr;
  EXPECT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  return c;
}

// The size of the first fragment of `node`'s box.
Rect size_of(const GLAY_LayoutResult * res, const void * node) {
  std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
  while (!todo.empty()) {
    const GLAY_Fragment * f = todo.back();
    todo.pop_back();
    const GLAY_Box * b = glay_fragment_box(f);
    if (b && glay_box_node(b) == node) {
      GLAY_LogicalSize s = glay_fragment_size(f);
      return Rect{0, 0, s.inline_size.raw, s.block_size.raw};
    }
    for (size_t i = glay_fragment_child_count(f); i-- > 0;) {
      todo.push_back(glay_fragment_child(f, i));
    }
  }
  return Rect{-1, -1, -1, -1};
}

} // namespace

TEST(Diagnostics, AReplacedElementNothingMeasuredIsLaidOutAndSaid) {
  Page p("<div><img id=a></div><div><video id=b></video></div><canvas id=c></canvas><iframe id=d></iframe>"
         "<embed id=e><audio id=f controls></audio><div><img id=g style='display:block;width:10px'></div>"
         "<img id=h style='display:none'>",
      std::string(kBase) + "iframe{border:0}");
  GLAY_Context * c = make(p, false);
  Out out;
  out.lay(c);
  ASSERT_EQ(out.result, GLAY_OK) << out.error.message;
  std::vector<const void *> want;
  for (const char * sel : {"#a", "#b", "#c", "#d", "#e", "#f", "#g"}) {
    want.push_back(p.el(sel));
  }
  EXPECT_EQ(out.nodes, want);
  for (const char * sel : {"#a", "#b", "#c", "#d", "#e", "#f"}) {
    EXPECT_EQ(size_of(out.res, p.el(sel)), (Rect{0, 0, px(300), px(150)})) << sel;
  }
  // The style's width is the used one, and with no ratio the height stays the fallback.
  EXPECT_EQ(size_of(out.res, p.el("#g")), (Rect{0, 0, px(10), px(150)}));
  // The same layout asked again says the same.
  out.lay(c);
  EXPECT_EQ(out.nodes, want);
  glay_context_destroy(c);
}

TEST(Diagnostics, TheStrictOptionFailsTheLayoutAtTheFirst) {
  Page p("<div>X</div><img id=a><canvas></canvas>", kBase);
  GLAY_Context * c = make(p, true);
  Out out;
  out.lay(c);
  EXPECT_EQ(out.result, GLAY_ERR_INVALID);
  EXPECT_EQ(out.res, nullptr);
  EXPECT_STREQ(out.error.field, "replaced");
  EXPECT_EQ(out.error.node, p.el("#a"));
  glay_context_destroy(c);
}

TEST(Diagnostics, AnImageThatRepresentsItsTextNeedsNoMeasure) {
  Page p("<div id=d><img id=a></div>", kBase);
  GLAY_StyledTree t = *p.t();
  t.html_rendering = [](void *, GLAY_Node, GLAY_HtmlRendering * out, GLAY_Error *) {
    // Asked of every HTML element; only the img's answer is read as text.
    out->size = sizeof *out;
    out->represents_text = true;
    out->text = "XX";
    out->text_length = 2;
    return GLAY_OK;
  };
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = &t;
  o.registry = registry();
  o.strict_diagnostics = true;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  Out out;
  out.lay(c);
  EXPECT_EQ(out.result, GLAY_OK) << out.error.message;
  EXPECT_TRUE(out.nodes.empty());
  glay_context_destroy(c);
}

// An SVG `svg` is replaced content too, known by its namespace: nothing inside it makes a box, and it is said.
TEST(Diagnostics, AnInlineSvgNothingMeasuredIsSaid) {
  Page p("<div id=d><svg id=a>XX<text>Y</text></svg></div><svg id=b style='display:block;width:10px'><svg id=c></svg></svg>"
         "<svg id=e style='display:none'></svg>",
      kBase);
  GLAY_Context * c = make(p, false);
  Out out;
  out.lay(c);
  ASSERT_EQ(out.result, GLAY_OK) << out.error.message;
  EXPECT_EQ(out.nodes, (std::vector<const void *>{p.el("#a"), p.el("#b")}));
  EXPECT_EQ(size_of(out.res, p.el("#a")), (Rect{0, 0, px(300), px(150)}));
  EXPECT_EQ(size_of(out.res, p.el("#b")), (Rect{0, 0, px(10), px(150)}));
  EXPECT_EQ(size_of(out.res, p.el("#c")), (Rect{-1, -1, -1, -1}));
  glay_context_destroy(c);
  GLAY_Context * strict = make(p, true);
  out.lay(strict);
  EXPECT_EQ(out.result, GLAY_ERR_INVALID);
  EXPECT_EQ(out.error.node, p.el("#a"));
  glay_context_destroy(strict);
}

// The name and the namespace are both the test: an element called `svg` in another namespace, or in none, and another
// SVG element, are ordinary, and so is every element of a tree with no `element_name`.
TEST(Diagnostics, OnlyAnSvgNamespaceSvgIsOne) {
  struct {
    const char * ns;
    const char * name;
  } const others[] = {{GMARK_TREE_NS_HTML, "svg"}, {nullptr, "svg"}, {"urn:other", "svg"}, {GMARK_TREE_NS_SVG, "g"}};
  Page p("<div id=d></div>", kBase);
  for (const auto & o : others) {
    GMARK_Tree_Node * e = nullptr;
    ASSERT_EQ(gmark_tree_create_element(p.markup, o.ns, nullptr, o.name, &e), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(p.el("#d"), e), GMARK_TREE_OK);
  }
  p.sync();
  GLAY_Context * c = make(p, true);
  Out out;
  out.lay(c);
  EXPECT_EQ(out.result, GLAY_OK) << out.error.message;
  EXPECT_TRUE(out.nodes.empty());
  glay_context_destroy(c);

  Page q("<svg id=a></svg>", kBase);
  GLAY_StyledTree t = *q.t();
  t.element_name = nullptr;
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = &t;
  o.registry = registry();
  o.strict_diagnostics = true;
  GLAY_Context * without = nullptr;
  ASSERT_EQ(glay_context_create(&o, &without, nullptr), GLAY_OK);
  out.lay(without);
  EXPECT_EQ(out.result, GLAY_OK) << out.error.message;
  EXPECT_TRUE(out.nodes.empty());
  glay_context_destroy(without);
}

// A tree that can be asked has answered: an element it says is not replaced is laid out as an ordinary one.
TEST(Diagnostics, ATreeWithTheCallbackHasNone) {
  Page p("<img id=a><canvas id=c>X</canvas>", kBase);
  GLAY_StyledTree t = *p.t();
  t.replaced = [](void *, GLAY_Node, bool * is, GLAY_Replaced *, GLAY_Error *) {
    *is = false;
    return GLAY_OK;
  };
  GLAY_ContextOptions o = glay_context_options_default();
  o.fonts = glay_test_fonts(true);
  o.tree = &t;
  o.registry = registry();
  o.strict_diagnostics = true;
  GLAY_Context * c = nullptr;
  ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
  Out out;
  out.lay(c);
  EXPECT_EQ(out.result, GLAY_OK) << out.error.message;
  EXPECT_TRUE(out.nodes.empty());
  glay_context_destroy(c);
}

// The diagnostics follow the tree through changes.
TEST(Diagnostics, TheyAreThoseOfTheTreeAsItIs) {
  Page p("<div id=d><img id=a></div><div id=e></div>", kBase);
  GLAY_Context * c = make(p, false);
  Out out;
  out.lay(c);
  EXPECT_EQ(out.nodes, (std::vector<const void *>{p.el("#a")}));
  GMARK_Tree_Node * img = nullptr;
  ASSERT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, "img", &img), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(p.el("#e"), img), GMARK_TREE_OK);
  p.sync();
  GLAY_Change change{p.el("#e"), GLAY_CHANGE_CHILDREN};
  ASSERT_EQ(glay_context_changed(c, &change, 1, nullptr), GLAY_OK);
  out.lay(c);
  EXPECT_EQ(out.nodes, (std::vector<const void *>{p.el("#a"), img}));
  ASSERT_EQ(gmark_tree_element_set_attribute(p.el("#a"), nullptr, nullptr, "style", "display:none", 12), GMARK_TREE_OK);
  p.sync();
  change = {p.el("#a"), GLAY_CHANGE_STYLE};
  ASSERT_EQ(glay_context_changed(c, &change, 1, nullptr), GLAY_OK);
  out.lay(c);
  EXPECT_EQ(out.nodes, (std::vector<const void *>{img}));
  glay_context_destroy(c);
}

// A grid item past the furthest line has its area clamped there (CSS Grid 2, 6.4), which is said too, once for the grid.
// Such a grid has ten million tracks and its layout takes 1.4 GB, so the test runs where it is asked for; what it rests on,
// that placing says it clamped, is tested always (GridPlacement.Limits).
TEST(Diagnostics, AClampedGridIsLaidOutAndSaid) {
  if (!std::getenv("GLAY_TEST_LARGE")) {
    GTEST_SKIP() << "needs 1.4 GB: set GLAY_TEST_LARGE=1";
  }
  Page p("<div id=g><i id=x></i><i></i></div>",
      "#g{display:grid;grid-template-columns:1px;grid-auto-columns:0} #g i{grid-column:2000000000;grid-row:1}");
  GLAY_Limits limits{}; // 0: the default
  limits.max_grid_tracks = uint64_t{1} << 24;
  for (bool strict : {false, true}) {
    GLAY_ContextOptions o = glay_context_options_default();
    o.fonts = glay_test_fonts(true);
    o.tree = p.t();
    o.registry = registry();
    o.limits = &limits;
    o.strict_diagnostics = strict;
    GLAY_Context * c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &c, nullptr), GLAY_OK);
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    const GLAY_Result r = glay_context_layout(c, &env, &res, &e);
    if (strict) {
      EXPECT_EQ(r, GLAY_ERR_INVALID);
      EXPECT_STREQ(e.field, "grid");
      EXPECT_EQ(e.node, p.el("#g"));
    }
    else {
      ASSERT_EQ(r, GLAY_OK) << (e.message ? e.message : "");
      size_t n = 0;
      const GLAY_Diagnostic * d = glay_layout_result_diagnostics(res, &n);
      ASSERT_EQ(n, 1u);
      EXPECT_EQ(d[0].code, GLAY_DIAG_GRID_CLAMPED);
      EXPECT_EQ(d[0].node, p.el("#g"));
    }
    glay_layout_result_unref(res);
    glay_context_destroy(c);
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
