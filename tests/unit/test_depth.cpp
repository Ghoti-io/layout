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

// The stack-depth gate (design.md §1): layout takes no more of the C stack for a deeper tree. Two parts:
//
// - a tree 100,000 deep of blocks, inline-blocks and a mix, on a stack of 256 KiB, and one 20,000 deep of inline
//   boxes (layout-inline's pieces of nested boxes take time quadratic in the depth, so 100,000 take minutes; 20,000
//   still overflow the stack with any frame of 16 bytes a level). The tree is the test's own (every element of a kind has the computed style of one prototype), so that what is measured is layout:
//   markup computing 100,000 styles is markup's cost and takes minutes;
// - over markup's styles, a chain of 4,000 elements on a stack of 64 KiB, too small for any function of 32 bytes of
//   frame that recursed with it: query containers, last remembered sizes, ruby annotations, 3D rendering contexts,
//   motion paths, generated content, `display: contents` and run-ins.

#include "../small_stack.h"
#include "../test_helpers.h"

#include <string>
#include <vector>

namespace {

const size_t kDepth = 100000;
const size_t kInlineDepth = 20000;
const size_t kStack = 256 * 1024;

/* Lay `cx` out on a stack of `stack` bytes and check that the deepest element's first fragment is there, `width` px
   wide (0: that it is there). */
void lay_on(Context & cx, const void * deepest, double width, size_t stack) {
  bool ok = RunOnSmallStack(stack, [&] {
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * res = nullptr;
    GLAY_Error e{};
    if (glay_context_layout(cx.c, &env, &res, &e) != GLAY_OK) {
      std::fprintf(stderr, "layout: %s (%s)\n", e.message, e.field ? e.field : "");
      return false;
    }
    // Iteratively, so that the check itself takes no stack.
    std::vector<const GLAY_Fragment *> todo(1, glay_layout_result_fragment(res));
    bool found = false;
    while (!todo.empty() && !found) {
      const GLAY_Fragment * f = todo.back();
      todo.pop_back();
      const GLAY_Box * b = glay_fragment_box(f);
      if (b && glay_box_node(b) == deepest) {
        found = width == 0 || glay_unit_to_raw(glay_fragment_size(f).inline_size) == px(width);
        if (!found) {
          std::fprintf(stderr, "layout: the deepest element is %g px wide\n",
              glay_unit_to_px(glay_fragment_size(f).inline_size));
          break;
        }
      }
      for (size_t i = 0; i < glay_fragment_child_count(f); i++) {
        todo.push_back(glay_fragment_child(f, i));
      }
    }
    if (!found) {
      std::fprintf(stderr, "layout: the deepest element has no fragment of that width\n");
    }
    glay_layout_result_unref(res);
    return found;
  });
  EXPECT_TRUE(ok);
}

/* ---- a chain of the test's own ---- */

struct Node {
  Node * parent;
  Node * child;
  GMARK_CSS_Computed_Style * style; /* NULL: a text node */
};

struct Chain {
  std::vector<Node> nodes;
  GLAY_StyledTree table{};

  static GLAY_Node root(void * u) {
    return &static_cast<Chain *>(u)->nodes[0];
  }
  static GLAY_Node parent(void *, GLAY_Node n) {
    return static_cast<const Node *>(n)->parent;
  }
  static GLAY_Node first_child(void *, GLAY_Node n) {
    return static_cast<const Node *>(n)->child;
  }
  static GLAY_Node next_sibling(void *, GLAY_Node) {
    return nullptr;
  }
  static GLAY_NodeKind kind(void *, GLAY_Node n) {
    return static_cast<const Node *>(n)->style ? GLAY_NODE_ELEMENT : GLAY_NODE_TEXT;
  }
  static GLAY_Result style(void *, GLAY_Node n, GLAY_Pseudo pseudo, GMARK_CSS_Computed_Style ** out, uint64_t * version,
      GLAY_Error *) {
    *version = 1;
    *out = pseudo == GLAY_PSEUDO_NONE ? gmark_css_computed_retain(static_cast<const Node *>(n)->style) : nullptr;
    return GLAY_OK;
  }
  static GLAY_Result text(void *, GLAY_Node, const char ** utf8, size_t * length, uint64_t * version, GLAY_Error *) {
    *utf8 = "XX";
    *length = 2;
    *version = 1;
    return GLAY_OK;
  }

  /* html, body, then `depth` elements taking the styles of `kinds` of `p` in turn, the innermost holding "XX". */
  Chain(Page & p, const std::vector<const char *> & kinds, size_t depth) {
    std::vector<GMARK_CSS_Computed_Style *> styles;
    const GLAY_StyledTree * real = p.t();
    std::vector<const char *> wanted = {"html", "body"};
    wanted.insert(wanted.end(), kinds.begin(), kinds.end());
    for (const char * selector : wanted) {
      GMARK_CSS_Computed_Style * s = nullptr;
      uint64_t v = 0;
      EXPECT_EQ(real->style(real->user, p.el(selector), GLAY_PSEUDO_NONE, &s, &v, nullptr), GLAY_OK);
      styles.push_back(s);
    }
    nodes.resize(depth + 3);
    for (size_t i = 0; i < nodes.size(); i++) {
      nodes[i].parent = i ? &nodes[i - 1] : nullptr;
      nodes[i].child = i + 1 < nodes.size() ? &nodes[i + 1] : nullptr;
      nodes[i].style = i < 2 ? styles[i] : i + 1 < nodes.size() ? styles[2 + (i - 2) % kinds.size()] : nullptr;
    }
    table.size = sizeof table;
    table.user = this;
    table.root = &root;
    table.parent = &parent;
    table.first_child = &first_child;
    table.next_sibling = &next_sibling;
    table.kind = &kind;
    table.style = &style;
    table.text = &text;
    p.tree = &table;
    prototypes = styles;
  }
  ~Chain() {
    for (GMARK_CSS_Computed_Style * s : prototypes) {
      gmark_css_computed_free(s);
    }
  }
  const void * deepest() const {
    return &nodes[nodes.size() - 2];
  }
  std::vector<GMARK_CSS_Computed_Style *> prototypes;
};

void lay_chain(const std::string & sheet, const std::vector<const char *> & kinds, double width, size_t depth = kDepth) {
  Page p("<div id=a></div><div id=b></div>", "body{font:10px/10px Ahem}" + sheet);
  Chain chain(p, kinds, depth);
  Context cx(p);
  lay_on(cx, chain.deepest(), width, kStack);
}

/* ---- over markup ---- */

const size_t kMarkupDepth = 4000;
const size_t kMarkupStack = 64 * 1024;

/* A chain of elements under the body, their tags taken from `tags` in turn, the innermost holding "XX". Built through
   the tree, since an HTML parser is free to stop nesting. */
GMARK_Tree_Node * chain(Page & p, const std::vector<const char *> & tags) {
  GMARK_Tree_Node * parent = p.el("body");
  GMARK_Tree_Node * node = nullptr;
  for (size_t i = 0; i < kMarkupDepth; i++) {
    EXPECT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, tags[i % tags.size()], &node), GMARK_TREE_OK);
    EXPECT_EQ(gmark_tree_append_child(parent, node), GMARK_TREE_OK);
    parent = node;
  }
  GMARK_Tree_Node * t = nullptr;
  EXPECT_EQ(gmark_tree_create_text(p.markup, "XX", 2, &t), GMARK_TREE_OK);
  EXPECT_EQ(gmark_tree_append_child(parent, t), GMARK_TREE_OK);
  return node;
}

void lay_markup(const std::string & sheet, const std::vector<const char *> & tags) {
  Page p("", "body{font:10px/10px Ahem}" + sheet);
  GMARK_Tree_Node * n = chain(p, tags);
  p.sync();
  Context cx(p);
  lay_on(cx, n, 0, kMarkupStack);
}

} // namespace

TEST(Depth, NestedBlocks) {
  lay_chain("#a{display:block}", {"#a"}, 800);
}

TEST(Depth, NestedInlineBlocks) {
  lay_chain("#a{display:inline-block}", {"#a"}, 20);
}

TEST(Depth, NestedInlineBoxes) {
  lay_chain("#a{display:inline}", {"#a"}, 20, kInlineDepth);
}

// Blocks with a percentage width and a transform, and clipping ones, on the way down.
TEST(Depth, AMixOfBoxes) {
  lay_chain("#a{display:block;width:100%;transform:translate(0px)}#b{display:flow-root;overflow:hidden}", {"#a", "#b"}, 800);
}

TEST(Depth, QueryContainersAndRememberedSizes) {
  lay_markup("div{container-type:inline-size;contain-intrinsic-height:auto 10px}", {"div"});
}

TEST(Depth, ThreeDimensionalContexts) {
  lay_markup("div{transform-style:preserve-3d;transform:translate(0px);perspective:900px}", {"div"});
}

TEST(Depth, MotionPathsAlongTheChain) {
  lay_markup("span{offset-path:ray(0deg)}", {"span", "div"});
}

TEST(Depth, InlineBoxesInARubyAnnotation) {
  Page p("<ruby>X<rt></rt></ruby>", "body{font:10px/10px Ahem}");
  GMARK_Tree_Node * parent = p.el("rt");
  GMARK_Tree_Node * node = nullptr;
  for (size_t i = 0; i < kMarkupDepth; i++) {
    ASSERT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, "span", &node), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(parent, node), GMARK_TREE_OK);
    parent = node;
  }
  GMARK_Tree_Node * t = nullptr;
  ASSERT_EQ(gmark_tree_create_text(p.markup, "XX", 2, &t), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(parent, t), GMARK_TREE_OK);
  p.sync();
  Context cx(p);
  lay_on(cx, p.el("ruby"), 0, kMarkupStack);
}

TEST(Depth, GeneratedContentAndContents) {
  lay_markup("div::before{content:'X'}span{display:contents}span::after{content:counter(c)}", {"div", "span"});
}

TEST(Depth, InlineBoxesHoldingABlock) {
  Page p("", "body{font:10px/10px Ahem}");
  GMARK_Tree_Node * n = chain(p, {"span"});
  GMARK_Tree_Node * block = nullptr;
  ASSERT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, "div", &block), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(n, block), GMARK_TREE_OK);
  p.sync();
  Context cx(p);
  lay_on(cx, block, 800, kMarkupStack);
}

// A run-in's content is searched for a block before the run-in moves into the block after it (CSS Display 3, 2.3).
TEST(Depth, ARunInHoldingInlineBoxes) {
  Page p("<div id=r></div><div id=next>XX</div>", "body{font:10px/10px Ahem}#r{display:run-in}");
  GMARK_Tree_Node * parent = p.el("#r");
  GMARK_Tree_Node * node = nullptr;
  for (size_t i = 0; i < kMarkupDepth; i++) {
    ASSERT_EQ(gmark_tree_create_element(p.markup, GMARK_TREE_NS_HTML, nullptr, "span", &node), GMARK_TREE_OK);
    ASSERT_EQ(gmark_tree_append_child(parent, node), GMARK_TREE_OK);
    parent = node;
  }
  GMARK_Tree_Node * t = nullptr;
  ASSERT_EQ(gmark_tree_create_text(p.markup, "XX", 2, &t), GMARK_TREE_OK);
  ASSERT_EQ(gmark_tree_append_child(parent, t), GMARK_TREE_OK);
  p.sync();
  Context cx(p);
  lay_on(cx, p.el("#next"), 800, kMarkupStack);
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
