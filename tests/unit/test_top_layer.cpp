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

// The top layer (CSS Positioned Layout 4). The corpus compares dialogs and popovers against both pinned browsers (the
// `top-layer-*` cases); these hold what it cannot: the list's changes, its errors and its allocations.

#include "../test_helpers.h"

#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace {

// Zeroes what markup's user-agent sheet gives a dialog and a popover beyond their position, so that sizes are the
// case's own.
const char * const kBase =
    "body{margin:0;font:10px/10px Ahem}dialog,[popover]{margin:0;border:0;padding:0;width:40px;height:20px;"
    "max-width:none;max-height:none}::backdrop{background:none}";

// An allocator that refuses the allocation numbered `fail_at`, and counts what is live.
struct Budget {
  long count = 0, fail_at = -1, live = 0;
  bool take() {
    return count++ != fail_at;
  }
  static void * m(void * c, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::malloc(n ? n : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * z(void * c, size_t n, size_t size) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::calloc(n ? n : 1, size ? size : 1) : nullptr;
    b->live += q != nullptr;
    return q;
  }
  static void * r(void * c, void * old, size_t n) {
    Budget * b = static_cast<Budget *>(c);
    void * q = b->take() ? std::realloc(old, n ? n : 1) : nullptr;
    b->live += !old && q;
    return q;
  }
  static void f(void * c, void * q) {
    static_cast<Budget *>(c)->live -= q != nullptr;
    std::free(q);
  }
};

struct Painted {
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  std::map<const void *, std::string> names;
  Painted() = default;
  Painted(const Painted &) = delete;
  Painted & operator=(const Painted &) = delete;
  ~Painted() {
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
  }
  void paint(Context & cx, const Page & p, const std::vector<std::string> & ids) {
    GLAY_Environment env = viewport(800, 600);
    GLAY_Error e{};
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
    list = nullptr;
    result = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
    names.clear();
    for (const std::string & id : ids) {
      names[p.el(("#" + id).c_str())] = id;
    }
  }
  std::string name(const GLAY_PaintItem * it) const {
    const void * node = it->box ? glay_box_node(it->box) : nullptr;
    auto f = names.find(node);
    if (f == names.end() || glay_box_anonymous(it->box)) {
      return "";
    }
    return glay_box_pseudo(it->box) == GLAY_PSEUDO_BACKDROP ? f->second + "::backdrop" : f->second;
  }
  // The named elements' decorations, in painting order.
  std::string backgrounds() const {
    std::string out;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      std::string n = it->kind == GLAY_PAINT_DECORATIONS ? name(it) : "";
      if (!n.empty()) {
        out += (out.empty() ? "" : " ") + n;
      }
    }
    return out;
  }
  // The border box of a named element, where it is drawn in its chain.
  Rect rect(const std::string & n) const {
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_DECORATIONS && name(it) == n) {
        return Rect{glay_unit_to_raw(it->rect.x), glay_unit_to_raw(it->rect.y), glay_unit_to_raw(it->rect.width),
            glay_unit_to_raw(it->rect.height)};
      }
    }
    return Rect{-1, -1, -1, -1};
  }
};

struct Shown {
  TopLayer top;
  Page page;
  Context cx;
  Painted d;
  std::vector<std::string> ids;
  Shown(const std::string & body, const std::string & sheet, std::vector<TopLayer::Shown> shown,
      std::vector<std::string> names)
      : top{std::move(shown), {}, {}},
        page(body, std::string(kBase) + sheet, false, true, nullptr, nullptr, &top), cx(page), ids(std::move(names)) {
    d.paint(cx, page, ids);
  }
  // The list changed as the caller would report it.
  void changed(const char * id) {
    gmark_cssom_document_tree_changed(page.doc);
    GLAY_Change change{};
    change.node = page.el(id);
    change.reasons = GLAY_CHANGE_STYLE;
    GLAY_Error e{};
    ASSERT_EQ(glay_context_changed(cx.c, &change, 1, &e), GLAY_OK) << (e.message ? e.message : "");
    d.paint(cx, page, ids);
  }
};

} // namespace

// css-position-4, "paint a document": the document, then each element of the top layer in its order, each over its own
// ::backdrop, whatever the z-index of anything.
TEST(TopLayer, IsPaintedAfterTheDocumentInItsOrder) {
  Shown s("<div id=over></div><dialog id=m></dialog><div id=p popover=manual></div>",
      "#over{position:absolute;z-index:2147483647;width:10px;height:10px}#p{z-index:-5}",
      {{"p", false}, {"m", true}}, {"over", "m", "p"});
  EXPECT_EQ(s.d.backgrounds(), "over p::backdrop p m::backdrop m");
}

// The boxes are the initial containing block's or the viewport's, whatever holds the element: no ancestor's clip,
// transform or position reaches them.
TEST(TopLayer, IsInNoAncestorsBox) {
  Shown s("<div id=a><dialog id=m></dialog><div id=p popover=manual></div></div>",
      "#a{position:relative;left:100px;top:100px;width:5px;height:5px;overflow:hidden;transform:translate(3px)}"
      "#m{margin:auto}#p{position:absolute;inset:auto;right:0;bottom:0}",
      {{"m", true}, {"p", false}}, {"m", "p"});
  EXPECT_EQ(s.d.rect("m"), R(380, 290, 40, 20));
  EXPECT_EQ(s.d.rect("p"), R(760, 580, 40, 20));
  EXPECT_EQ(s.d.rect("m::backdrop"), R(0, 0, 800, 600));
}

// "Top Layer Styling": position computes to absolute unless fixed, contents to block, and an inline is blockified; with
// no insets the box is at the initial containing block's start, not where its element is.
TEST(TopLayer, IsAbsolutelyPositionedAndBlockified) {
  Shown s("<p>XXX <span id=p popover=manual>X</span> X</p><div id=q popover=manual></div><div id=r popover=manual></div>",
      "[popover]{inset:auto}#p{position:static;display:inline}#q{position:relative;left:50px;display:contents}"
      "#r{position:sticky;top:30px;float:right;clear:both}::backdrop{display:none}",
      {{"p", false}, {"q", false}, {"r", false}}, {"p", "q", "r"});
  EXPECT_EQ(s.d.rect("p"), R(0, 0, 40, 20));
  EXPECT_EQ(s.d.rect("q"), R(50, 0, 40, 20));
  EXPECT_EQ(s.d.rect("r"), R(0, 30, 40, 20));
}

// A ::backdrop with `content: none` makes no box; any other content only gives it one, which is empty.
TEST(TopLayer, ABackdropIsAnEmptyBoxUnlessItsContentIsNone) {
  Shown s("<div id=p popover=manual></div><div id=q popover=manual></div><div id=r popover=manual></div>",
      "#q::backdrop{content:none}#r::backdrop{content:\"XXXX\";inset:auto}", {{"p", false}, {"q", false}, {"r", false}},
      {"p", "q", "r"});
  EXPECT_EQ(s.d.backgrounds(), "p::backdrop p q r::backdrop r");
  EXPECT_EQ(s.d.rect("r::backdrop").w, 0);
  for (size_t i = 0; i < glay_paint_list_count(s.d.list); i++) {
    EXPECT_NE(glay_paint_list_item(s.d.list, i)->kind, GLAY_PAINT_TEXT);
  }
}

// An element with a display:none ancestor is not rendered, its ::backdrop with it.
TEST(TopLayer, AnElementUnderDisplayNoneIsNotRendered) {
  Shown s("<div style=display:none><div id=p popover=manual></div></div><div id=q popover=manual></div>", "", {{"p", false}, {"q", false}},
      {"p", "q"});
  EXPECT_EQ(s.d.backgrounds(), "q::backdrop q");
}

// The list is read at every layout: an element that leaves it, or comes into it, or moves, is laid out so.
TEST(TopLayer, FollowsItsChanges) {
  Shown s("<div id=p popover=manual></div><div id=q popover=manual></div>", "", {{"p", false}, {"q", false}}, {"p", "q"});
  EXPECT_EQ(s.d.backgrounds(), "p::backdrop p q::backdrop q");
  std::swap(s.top.nodes[0], s.top.nodes[1]);
  s.d.paint(s.cx, s.page, s.ids);
  EXPECT_EQ(s.d.backgrounds(), "q::backdrop q p::backdrop p");
  const GMARK_Tree_Node * q = s.top.nodes[0];
  s.top.nodes.erase(s.top.nodes.begin());
  s.top.modal.erase(s.top.modal.begin());
  ASSERT_NO_FATAL_FAILURE(s.changed("#q"));
  EXPECT_EQ(s.d.backgrounds(), "p::backdrop p"); // no longer open, a popover is display: none
  s.top.nodes.push_back(q);
  s.top.modal.push_back(false);
  ASSERT_NO_FATAL_FAILURE(s.changed("#q"));
  EXPECT_EQ(s.d.backgrounds(), "p::backdrop p q::backdrop q");
}

// CSS Conditional 5, 5.1: a container whose box is no ancestor of the element's is not eligible, so `cqw` in a dialog
// inside a container is the small viewport's, while one outside the top layer is the container's.
TEST(TopLayer, ContainersAboveATopLayerBoxAreNotItsContainers) {
  Shown s("<div id=c><dialog id=m><div id=in></div></dialog><div id=out></div></div>",
      "#c{container-type:inline-size;width:100px}#in,#out{width:50cqw;height:10px}", {{"m", true}}, {"m", "in", "out"});
  EXPECT_EQ(s.d.rect("in").w, px(640)); // of the document environment's viewport, 1280 px
  EXPECT_EQ(s.d.rect("out").w, px(50));
}

// The root element shown as a popover is in the top layer itself, its ::backdrop painted before the document.
TEST(TopLayer, TheRootElementCanBeInIt) {
  Shown s("<html id=r popover=manual><div id=a style=height:10px></div>",
      "html#r{margin:0;border:0;padding:0;width:300px;height:200px;inset:10px auto auto 20px}#a{width:50%}", {{"r", false}},
      {"r", "a"});
  EXPECT_EQ(s.d.backgrounds(), "r::backdrop r a");
  EXPECT_EQ(s.d.rect("r"), R(20, 10, 300, 200));
  EXPECT_EQ(s.d.rect("a"), R(20, 10, 150, 10));
}

// No box of the top layer asks for a face it sets no text in: the fonts need only Ahem, which the text uses.
TEST(TopLayer, ABoxWithoutTextNeedsNoFace) {
  TopLayer top{{{"r", false}}, {}, {}};
  Page p("<html id=r popover=manual><div id=a style='font:10px Ahem'>X</div>", "html#r{width:300px}", false, true, nullptr,
      nullptr, &top);
  Context cx(p, false, GLAY_DOCUMENT_NO_QUIRKS, glay_test_fonts(false));
  Painted d;
  ASSERT_NO_FATAL_FAILURE(d.paint(cx, p, {"r", "a"}));
  for (size_t i = 0; i < cx.refused.features.size(); i++) {
    ADD_FAILURE() << cx.refused.features[i] << " of pseudo-element " << cx.refused.pseudos[i];
  }
}

TEST(TopLayer, AnElementListedTwiceIsRefused) {
  TopLayer top{{{"p", false}}, {}, {}};
  Page p("<div id=p popover=manual></div>", kBase, false, true, nullptr, nullptr, &top);
  top.nodes.push_back(top.nodes[0]);
  top.modal.push_back(false);
  Context cx(p);
  GLAY_Environment env = viewport(800, 600);
  GLAY_LayoutResult * result = nullptr;
  GLAY_Error e{};
  EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_ERR_INVALID);
  EXPECT_STREQ(e.field, "top_layer");
  glay_layout_result_unref(result);
}

// Every allocation of a layout with a top layer can fail: the call says so and what it had is released.
TEST(TopLayer, EveryAllocationCanFail) {
  TopLayer top{{{"p", false}, {"m", true}}, {}, {}};
  Page p("<dialog id=m></dialog><div id=p popover=manual></div>", kBase, false, true, nullptr, nullptr, &top);
  Refused refused;
  for (long fail = 0;; fail++) {
    Budget b;
    b.fail_at = fail;
    GLAY_Allocator a{&b, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = p.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.allocator = &a;
    GLAY_Context * c = nullptr;
    GLAY_Error e{};
    GLAY_Result r = glay_context_create(&o, &c, &e);
    GLAY_LayoutResult * result = nullptr;
    GLAY_Environment env = viewport(800, 600);
    if (r == GLAY_OK) {
      r = glay_context_layout(c, &env, &result, &e);
    }
    glay_layout_result_unref(result);
    glay_context_destroy(c);
    ASSERT_EQ(b.live, 0) << "failing allocation " << fail;
    if (r == GLAY_OK) {
      break;
    }
    ASSERT_EQ(r, GLAY_ERR_OOM) << "failing allocation " << fail << ": " << (e.message ? e.message : "");
  }
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
