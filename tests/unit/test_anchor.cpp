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

// Anchor positioning (CSS Anchor Positioning 1). The corpus compares where anchored boxes go against both pinned
// browsers (the `anchor-*` cases); these hold what it cannot: what changes move, the caller's implicit anchors, and the
// allocations.

#include "../test_helpers.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace {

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

const char * const kBase = "body{margin:0;font:10px/10px Ahem}#cb{position:relative;width:400px;height:300px}";

// The border box of the element with `id`, as it is painted: x, y, width, height in px.
std::string where(Context & cx, const Page & p, const char * id) {
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  std::string out = "not painted";
  const void * node = p.el((std::string("#") + id).c_str());
  if (glay_context_layout(cx.c, &env, &result, &e) != GLAY_OK ||
      glay_context_paint_list(cx.c, result, &list, &e) != GLAY_OK) {
    out = e.message ? e.message : "failed";
  }
  for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == node &&
        glay_box_pseudo(it->box) == GLAY_PSEUDO_NONE) {
      out = std::to_string(glay_unit_to_raw(it->rect.x) / 64) + " " + std::to_string(glay_unit_to_raw(it->rect.y) / 64) + " " +
          std::to_string(glay_unit_to_raw(it->rect.width) / 64) + " " + std::to_string(glay_unit_to_raw(it->rect.height) / 64);
      break;
    }
  }
  glay_paint_list_destroy(list);
  glay_layout_result_unref(result);
  return out;
}

void restyle(Context & cx, Page & p, const char * id, const std::string & style) {
  GMARK_Tree_Node * n = p.el(id);
  ASSERT_EQ(gmark_tree_element_set_attribute(n, nullptr, nullptr, "style", style.data(), style.size()), GMARK_TREE_OK);
  p.sync();
  GLAY_Change change{};
  change.node = n;
  change.reasons = GLAY_CHANGE_STYLE;
  GLAY_Error e{};
  ASSERT_EQ(glay_context_changed(cx.c, &change, 1, &e), GLAY_OK) << (e.message ? e.message : "");
}

const char * const kSheet =
    "#a{anchor-name:--a;margin-left:20px;width:30px;height:10px}"
    "#p{position:absolute;position-anchor:--a;left:anchor(right);top:anchor(bottom);width:anchor-size(width);height:5px}"
    "#c{width:50%;height:100%}";
const char * const kBody = "<div id=cb><div id=a></div><div id=p><div id=c></div></div></div>";

TEST(Anchor, AMovedAnchorMovesWhatItAnchors) {
  Page page(kBody, std::string(kBase) + kSheet, false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "p"), "50 10 30 5");
  restyle(cx, page, "#a", "margin-left:100px;height:40px");
  EXPECT_EQ(where(cx, page, "p"), "130 40 30 5");
  // The same as a layout that never saw the first.
  Context fresh(page);
  EXPECT_EQ(where(fresh, page, "p"), "130 40 30 5");
}

TEST(Anchor, AResizedAnchorResizesWhatReadsItsSize) {
  Page page(kBody, std::string(kBase) + kSheet, false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "c"), "50 10 15 5");
  restyle(cx, page, "#a", "width:80px");
  EXPECT_EQ(where(cx, page, "p"), "100 10 80 5");
  EXPECT_EQ(where(cx, page, "c"), "100 10 40 5");
}

TEST(Anchor, ARenamedAnchorIsNoLongerFound) {
  Page page(kBody, std::string(kBase) + kSheet, false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "p"), "50 10 30 5");
  restyle(cx, page, "#a", "anchor-name:--b");
  // Both functions are invalid at computed-value time: the insets and the width are `auto`.
  EXPECT_EQ(where(cx, page, "p"), "0 10 0 5");
}

TEST(Anchor, TheImplicitAnchorIsTheCallers) {
  TopLayer top{{}, {}, {}};
  Page page("<div id=cb><div id=inv style='margin-left:70px;width:20px;height:10px'></div><div id=pop></div></div>",
      std::string(kBase) +
          "#pop{position:absolute;width:40px;height:20px;position-anchor:auto;left:anchor(right,1px);top:anchor(bottom,2px)}",
      false, true, nullptr, nullptr, &top);
  {
    Context cx(page);
    EXPECT_EQ(where(cx, page, "pop"), "1 2 40 20");
  }
  top.invokers.push_back({page.el("#pop"), page.el("#inv")});
  Context cx(page);
  EXPECT_EQ(where(cx, page, "pop"), "90 10 40 20");
}

TEST(Anchor, EverySizingPropertyTakesAnAnchorSize) {
  const struct {
    const char * declarations;
    const char * box;
  } cases[] = {
      {"width:anchor-size(--a width)", "0 20 30 0"},
      {"height:anchor-size(--a width)", "0 20 0 30"},
      {"min-width:anchor-size(--a width)", "0 20 30 0"},
      {"min-height:anchor-size(--a width)", "0 20 0 30"},
      {"width:50px;max-width:anchor-size(--a width)", "0 20 30 0"},
      {"height:50px;max-height:anchor-size(--a width)", "0 20 0 30"},
  };
  for (const auto & c : cases) {
    Page page("<div id=cb><div id=a></div><div id=t></div></div>",
        std::string(kBase) + "#a{anchor-name:--a;width:30px;height:20px}#t{position:absolute;" + c.declarations + "}", false,
        true);
    Context cx(page);
    EXPECT_EQ(where(cx, page, "t"), c.box) << c.declarations;
  }
}

TEST(Anchor, EveryAllocationCanFail) {
  Page page(std::string(kBody) + "<div id=q style='position:absolute;left:anchor(--a left);margin-left:anchor-size(--a width)'></div>",
      std::string(kBase) + kSheet, false, true);
  for (long fail = 0;; fail++) {
    Budget b;
    b.fail_at = fail;
    GLAY_Allocator a{&b, Budget::m, Budget::z, Budget::r, Budget::f};
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = page.t();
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

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
