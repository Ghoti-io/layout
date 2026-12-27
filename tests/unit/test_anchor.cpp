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

// A block inside an inline anchor box is one of that box's fragments, as wide as its containing block, both where the
// anonymous blocks round it are the containing block's children and where they are further down.
TEST(Anchor, AnInlineAnchorIncludesTheBlockThatSplitsIt) {
  const std::string sheet = std::string(kBase) +
      "#a{anchor-name:--a}#b{width:60px;height:10px}#w{width:300px}"
      "#p{position:absolute;position-anchor:--a;left:anchor(left);top:anchor(top);width:anchor-size(width);height:anchor-size(height)}";
  const std::string inline_box = "<span id=a>aa<div id=b></div></span>";
  {
    Page page("<div id=cb>" + inline_box + "<div id=p></div></div>", sheet, false, true);
    Context cx(page);
    EXPECT_EQ(where(cx, page, "p"), "0 0 400 20");
  }
  {
    Page page("<div id=cb><div id=w>" + inline_box + "</div><div id=p></div></div>", sheet, false, true);
    Context cx(page);
    EXPECT_EQ(where(cx, page, "p"), "0 0 300 20");
  }
}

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

// A box placed by its default anchor with no anchor function follows it too.
TEST(Anchor, APositionAreaFollowsItsAnchor) {
  Page page(kBody, std::string(kBase) + kSheet + "#p{left:auto;top:auto;width:10px;position-area:bottom right}", false,
      true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "p"), "50 10 10 5");
  restyle(cx, page, "#a", "margin-left:100px;height:40px");
  EXPECT_EQ(where(cx, page, "p"), "130 40 10 5");
  Context fresh(page);
  EXPECT_EQ(where(fresh, page, "p"), "130 40 10 5");
  restyle(cx, page, "#p", "position-area:bottom left");
  EXPECT_EQ(where(cx, page, "p"), "90 40 10 5");
  restyle(cx, page, "#a", "anchor-name:--b");
  // No default anchor box: `position-area` does nothing, and the box is at its static position.
  EXPECT_EQ(where(cx, page, "p"), "0 10 10 5");
}

TEST(Anchor, AnAnchorCenteredBoxFollowsItsAnchor) {
  Page page(kBody,
      std::string(kBase) + kSheet + "#p{left:auto;width:10px;justify-self:anchor-center}", false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "p"), "30 10 10 5");
  restyle(cx, page, "#a", "margin-left:100px;height:40px");
  EXPECT_EQ(where(cx, page, "p"), "110 40 10 5");
  Context fresh(page);
  EXPECT_EQ(where(fresh, page, "p"), "110 40 10 5");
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

// anchor-size() is a length in either argument of calc-size() (CSS Sizing 4): a calculation's is answered by the
// containing block and kept, at its own nesting level, for the box's own layout.
TEST(Anchor, ACalcSizeTakesAnAnchorSizeInEitherArgument) {
  const struct {
    const char * declarations;
    const char * box;
  } cases[] = {
      {"width:calc-size(anchor-size(--a width), size * 2)", "0 20 60 0"},
      {"width:calc-size(30px, size + anchor-size(--a width))", "0 20 60 0"},
      {"width:calc-size(calc-size(10px, size + anchor-size(--a width)), size * 2 + anchor-size(--a height))", "0 20 100 0"},
      {"width:calc-size(10px, size + anchor-size(--none width, 7px))", "0 20 17 0"},
      {"width:calc-size(30px, size + anchor-size(--none width))", "0 20 0 0"},
      {"width:50px;max-width:calc-size(min-content, size + anchor-size(--a width))", "0 20 30 0"},
      {"height:calc-size(30px, size + anchor-size(--a height))", "0 20 0 50"},
  };
  for (const auto & c : cases) {
    Page page("<div id=cb><div id=a></div><div id=t></div></div>",
        std::string(kBase) + "#a{anchor-name:--a;width:30px;height:20px}#t{position:absolute;" + c.declarations + "}", false,
        true);
    Context cx(page);
    EXPECT_EQ(where(cx, page, "t"), c.box) << c.declarations;
  }
}

// A kept answer that has changed lays the box out again.
TEST(Anchor, ACalcSizeFollowsItsAnchorsSize) {
  Page page("<div id=cb><div id=a></div><div id=t></div></div>",
      std::string(kBase) + "#cb{width:50%}#a{anchor-name:--a;width:10%;height:20px}"
                           "#t{position:absolute;width:calc-size(30px, size + anchor-size(--a width));height:5px}",
      false, true);
  Context cx(page);
  const void * node = page.el("#t");
  for (const auto & [wide, expected] : {std::pair<double, double>{800, 70}, {400, 50}}) {
    GLAY_Environment env = viewport(wide, 600, static_cast<uint64_t>(wide));
    GLAY_Error e{};
    GLAY_LayoutResult * result = nullptr;
    GLAY_PaintList * list = nullptr;
    ASSERT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    ASSERT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK);
    double got = -1;
    for (size_t i = 0; i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == node) {
        got = glay_unit_to_px(it->rect.width);
      }
    }
    EXPECT_EQ(got, expected) << wide;
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
  }
}

// What the caller knows of how the document is viewed: one scroll container's offset, and the offsets it remembers.
struct Viewed {
  const void * scroller = nullptr;
  int scrolled = 0; // down, in px
  std::vector<GLAY_RememberedScroll> remembered;
  GLAY_ViewSource source{};

  Viewed() {
    source.size = sizeof source;
    source.user = this;
    source.state = [](void * user, const void * node, int, GLAY_ScrollState * out) {
      const Viewed * v = static_cast<Viewed *>(user);
      bool clamped = false;
      if (node != v->scroller) {
        return false;
      }
      out->block_offset = glay_unit_from_raw(v->scrolled * 64, &clamped);
      return true;
    };
    source.anchor_scroll = [](void * user, const void * element, int, const void * anchor, int, GLAY_Unit * x, GLAY_Unit * y) {
      for (const GLAY_RememberedScroll & r : static_cast<Viewed *>(user)->remembered) {
        if (r.element == element && r.anchor == anchor) {
          *x = r.x;
          *y = r.y;
          return true;
        }
      }
      return false;
    };
  }
};

// The block size of the offsets the latest layout used, in px, one per entry.
std::vector<int> remembered(const Context & cx) {
  size_t n = 0;
  const GLAY_RememberedScroll * list = glay_context_remembered_scrolls(cx.c, &n);
  std::vector<int> out;
  for (size_t i = 0; i < n; i++) {
    out.push_back(glay_unit_to_raw(list[i].y) / 64);
  }
  return out;
}

const char * const kScrollBody = "<div id=cb><div id=s><div style='height:40px'></div><div id=a></div>"
                                 "<div style='height:500px'></div></div><div id=p></div></div>";
const char * const kScrollSheet = "#s{overflow:hidden;width:200px;height:100px}#a{anchor-name:--a;width:30px;height:10px}"
                                  "#p{position:absolute;position-anchor:--a;top:anchor(bottom);left:anchor(left);"
                                  "width:5px;height:5px}";

TEST(Anchor, AScrollOffsetIsTakenWhenTheBoxIsFirstPlacedAndThenRemembered) {
  Page page(kScrollBody, std::string(kBase) + kScrollSheet, false, true);
  Context cx(page);
  Viewed view;
  view.scroller = page.el("#s");
  view.scrolled = 30;
  uint64_t version = 0;
  const auto lay = [&](const Context & context) {
    GLAY_Environment env = viewport(800, 600);
    env.view = &view.source;
    env.version = ++version;
    std::string out;
    GLAY_LayoutResult * result = nullptr;
    GLAY_PaintList * list = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_layout(context.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
    EXPECT_EQ(glay_context_paint_list(context.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
    for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
      const GLAY_PaintItem * it = glay_paint_list_item(list, i);
      const GLAY_PaintNode * node = glay_paint_list_node(list, it->node);
      if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == page.el("#p")) {
        out = std::to_string(glay_unit_to_raw(it->rect.y) / 64);
        // It is drawn through the chain that follows the anchor's: the anchor's goes through the scroll container.
        EXPECT_EQ(node->kind, GLAY_PAINT_NODE_ANCHOR);
        EXPECT_TRUE(node->clip_y);
        bool through = false;
        for (size_t at = node->anchor; at; at = glay_paint_list_node(list, at)->parent) {
          through = through || glay_paint_list_node(list, at)->kind == GLAY_PAINT_NODE_SCROLL;
        }
        EXPECT_TRUE(through);
        GLAY_AnchorScroll follows{};
        EXPECT_TRUE(glay_box_anchor_scroll(it->box, &follows));
        EXPECT_TRUE(follows.y);
        EXPECT_EQ(glay_unit_to_raw(follows.remembered_y), glay_unit_to_raw(node->remembered_y));
      }
    }
    glay_paint_list_destroy(list);
    glay_layout_result_unref(result);
    return out;
  };
  // Scrolled 30 before the box is first placed: it is placed where the anchor is seen (50 - 30).
  EXPECT_EQ(lay(cx), "20");
  EXPECT_EQ(remembered(cx), std::vector<int>{30});
  // The caller keeps the offset, and scrolls on: layout places the box as before, and the chain shifts it.
  size_t n = 0;
  const GLAY_RememberedScroll * list = glay_context_remembered_scrolls(cx.c, &n);
  view.remembered.assign(list, list + n);
  view.scrolled = 45;
  EXPECT_EQ(lay(cx), "20");
  EXPECT_EQ(remembered(cx), std::vector<int>{30});
  // A caller that keeps nothing has the offset as it is now, as a layout that never saw another does.
  view.remembered.clear();
  EXPECT_EQ(lay(cx), "5");
  EXPECT_EQ(remembered(cx), std::vector<int>{45});
  Context fresh(page);
  EXPECT_EQ(lay(fresh), "5");
}

// A caller keeps offsets as CSS px, in a double: setting back what it read moves nothing. One set between two device px is
// at the nearer.
TEST(Anchor, AnOffsetReadInCssPxAndSetBackMovesNothing) {
  for (double ratio : {1.25, 1.5, 2.25, 3.0}) {
    const AtRatio at(ratio);
    Page page(kScrollBody, std::string(kBase) + kScrollSheet, false, true);
    Context cx(page);
    struct Kept {
      const void * scroller;
      double ratio, offset; // CSS px
      double remembered = 0;
      bool has = false;
    } kept{page.el("#s"), ratio, 0};
    GLAY_ViewSource source{};
    source.size = sizeof source;
    source.user = &kept;
    source.state = [](void * user, const void * node, int, GLAY_ScrollState * out) {
      const Kept * k = static_cast<Kept *>(user);
      out->block_offset = glay_unit_from_css_px(k->offset, k->ratio, nullptr);
      return node == k->scroller;
    };
    source.anchor_scroll = [](void * user, const void *, int, const void *, int, GLAY_Unit * x, GLAY_Unit * y) {
      const Kept * k = static_cast<Kept *>(user);
      *x = glay_unit_zero();
      *y = glay_unit_from_css_px(k->remembered, k->ratio, nullptr);
      return k->has;
    };
    uint64_t version = 0;
    const auto top = [&] {
      GLAY_Environment env = viewport(800, 600);
      env.view = &source;
      env.version = ++version;
      int32_t y = INT32_MIN;
      GLAY_LayoutResult * result = nullptr;
      GLAY_PaintList * list = nullptr;
      EXPECT_EQ(glay_context_layout(cx.c, &env, &result, nullptr), GLAY_OK);
      EXPECT_EQ(glay_context_paint_list(cx.c, result, &list, nullptr), GLAY_OK);
      for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
        const GLAY_PaintItem * it = glay_paint_list_item(list, i);
        if (it->kind == GLAY_PAINT_DECORATIONS && it->box && glay_box_node(it->box) == page.el("#p")) {
          y = glay_unit_to_raw(it->rect.y);
        }
      }
      glay_paint_list_destroy(list);
      glay_layout_result_unref(result);
      return y;
    };
    for (int32_t set : {1, 63, 64, 7 * 64, 31 * 64, 1000, 1001, 2333}) {
      SCOPED_TRACE(::testing::Message() << set << " units at " << ratio);
      const int32_t raw = (set + 32) / 64 * 64;
      kept.has = false;
      kept.offset = glay_unit_to_css_px(U(set / 64.0), ratio);
      const int32_t first = top();
      size_t n = 0;
      const GLAY_RememberedScroll * list = glay_context_remembered_scrolls(cx.c, &n);
      ASSERT_EQ(n, 1u);
      EXPECT_EQ(glay_unit_to_raw(list[0].y), raw);
      EXPECT_EQ(first, static_cast<int32_t>(50 * 64 * ratio) - raw);
      kept.remembered = glay_unit_to_css_px(list[0].y, ratio);
      kept.has = true;
      EXPECT_EQ(top(), first);
      list = glay_context_remembered_scrolls(cx.c, &n);
      ASSERT_EQ(n, 1u);
      EXPECT_EQ(glay_unit_to_raw(list[0].y), raw);
    }
  }
}

TEST(Anchor, AStickyAnchorIsFollowedWhereItSticks) {
  Page page("<div id=cb><div id=s><div id=a></div><div style='height:500px'></div></div><div id=p></div></div>",
      std::string(kBase) + "#s{overflow:hidden;width:200px;height:100px}"
                           "#a{position:sticky;top:25px;anchor-name:--a;width:30px;height:10px}"
                           "#p{position:absolute;position-anchor:--a;top:anchor(bottom);left:anchor(left);width:5px;height:5px}",
      false, true);
  Context cx(page);
  // Stuck at 25 with nothing scrolled: the box is below it there.
  EXPECT_EQ(where(cx, page, "p"), "0 35 5 5");
  EXPECT_EQ(remembered(cx), std::vector<int>{-25});
}

// A header that the next column shows over again holds the anchor twice: each place has the one shift. The box goes with the first.
TEST(Anchor, AStickyAnchorInARepeatedHeaderIsShiftedOnceInEachPlace) {
  std::string rows;
  for (int i = 0; i < 8; i++) {
    rows += "<tr><td><div style='height:40px'></div></td></tr>";
  }
  const std::string table = "<table><thead><tr><th>%<div id=a></div>@</th></tr></thead><tbody>" + rows + "</tbody></table>";
  const std::string sheet = std::string(kBase) + "#s,.i{overflow:hidden} #s{width:200px;height:300px} #m{columns:2;column-gap:0;column-fill:auto;height:200px}"
                                                 "table{border-spacing:0;width:100px} thead,tr{break-inside:avoid} td,th{padding:0;height:40px;vertical-align:top}"
                                                 "#a{position:sticky;top:25px;anchor-name:--a;width:30px;height:10px} .i{height:40px}"
                                                 "#p{position:absolute;position-anchor:--a;top:anchor(bottom);left:anchor(left);width:5px;height:5px}";
  // The scroll container is outside the columns, and is in the header.
  for (const bool inside : {false, true}) {
    std::string t = table;
    t.replace(t.find('%'), 1, inside ? "<div class=i>" : "");
    t.replace(t.find('@'), 1, inside ? "<div style='height:200px'></div></div>" : "");
    Page page("<div id=cb><div id=s><div id=m>" + t + "</div></div><div id=p></div></div>", sheet, false, true);
    Context cx(page);
    EXPECT_EQ(where(cx, page, "p"), "0 35 5 5") << inside;
    EXPECT_EQ(remembered(cx), std::vector<int>{-25}) << inside;
  }
}

// Lays `page` out with each allocation failing in turn, until none does.
void fails_everywhere(const Page & page) {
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

TEST(Anchor, EveryAllocationCanFail) {
  Page page(std::string(kBody) + "<div id=q style='position:absolute;left:anchor(--a left);margin-left:anchor-size(--a width)'></div>",
      std::string(kBase) + kSheet, false, true);
  fails_everywhere(page);
}

TEST(Anchor, EveryAllocationOfAScrolledAnchorCanFail) {
  // A sticky anchor stuck with nothing scrolled, which the box is laid out a second time for.
  Page page("<div id=cb><div id=s><div id=a></div><div style='height:500px'></div></div><div id=p></div></div>",
      std::string(kBase) + "#s{overflow:hidden;width:200px;height:100px}"
                           "#a{position:sticky;top:25px;anchor-name:--a;width:30px;height:10px}"
                           "#p{position:absolute;position-anchor:--a;top:anchor(bottom);left:anchor(left);width:5px;height:5px}",
      false, true);
  fails_everywhere(page);
}

// A box whose position option the last layout chose: whether `glay_box_force_hidden` says it is hidden, too.
bool force_hidden(Context & cx, const Page & p, const char * id) {
  GLAY_Environment env = viewport(800, 600);
  GLAY_Error e{};
  GLAY_LayoutResult * result = nullptr;
  GLAY_PaintList * list = nullptr;
  bool hidden = false, found = false;
  const void * node = p.el((std::string("#") + id).c_str());
  EXPECT_EQ(glay_context_layout(cx.c, &env, &result, &e), GLAY_OK) << (e.message ? e.message : "");
  EXPECT_EQ(glay_context_paint_list(cx.c, result, &list, &e), GLAY_OK) << (e.message ? e.message : "");
  for (size_t i = 0; list && i < glay_paint_list_count(list); i++) {
    const GLAY_PaintItem * it = glay_paint_list_item(list, i);
    if (it->box && glay_box_node(it->box) == node) {
      hidden = glay_box_force_hidden(it->box);
      found = true;
      break;
    }
  }
  EXPECT_TRUE(found) << id;
  glay_paint_list_destroy(list);
  glay_layout_result_unref(result);
  return hidden;
}

// The option the last layout laid #p out with, or -1 for its base styles and -2 where it lists none.
long choice(Context & cx, const Page & p) {
  size_t n = 0;
  const GLAY_PositionChoice * c = glay_context_position_choices(cx.c, &n);
  for (size_t i = 0; i < n; i++) {
    if (c[i].element == p.el("#p")) {
      return c[i].option == GLAY_POSITION_OPTION_NONE ? -1 : static_cast<long>(c[i].option);
    }
  }
  return -2;
}

// The anchor's margin stays inside #cb, a flow root, and moves it down the containing block.
const char * const kOptions =
    "#cb{display:flow-root}#a{anchor-name:--a;margin-left:20px;width:30px;height:10px}"
    "#p{position:absolute;position-anchor:--a;position-area:bottom right;width:10px;height:20px;"
    "position-try-fallbacks:--none,flip-block}";

TEST(Anchor, APositionOptionIsTakenWhereTheBoxOverflows) {
  Page page(kBody, std::string(kBase) + kOptions, false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "p"), "50 10 10 20");
  EXPECT_EQ(choice(cx, page), -1);
  // No room below: the first entry that is an option, `flip-block`, puts it above.
  restyle(cx, page, "#a", "margin-top:285px");
  EXPECT_EQ(where(cx, page, "p"), "50 265 10 20");
  EXPECT_EQ(choice(cx, page), 1);
  Context fresh(page);
  EXPECT_EQ(where(fresh, page, "p"), "50 265 10 20");
  // Nothing was recorded, so the base styles are current again, and fit.
  restyle(cx, page, "#a", "margin-top:100px");
  EXPECT_EQ(where(cx, page, "p"), "50 110 10 20");
  EXPECT_EQ(choice(cx, page), -1);
}

TEST(Anchor, ARecordedPositionOptionIsKeptWhileItFits) {
  Page page(kBody, std::string(kBase) + kOptions, false, true);
  Context cx(page);
  restyle(cx, page, "#a", "margin-top:285px");
  EXPECT_EQ(where(cx, page, "p"), "50 265 10 20");
  size_t n = 0;
  const GLAY_PositionChoice * c = glay_context_position_choices(cx.c, &n);
  ASSERT_EQ(n, 1u);
  ASSERT_EQ(c[0].option, 1u);
  ASSERT_EQ(gmark_cssom_document_set_position_option(page.doc, c[0].element, nullptr, 0, c[0].option, &c[0].containing_flow),
      GMARK_CSS_OK);
  restyle(cx, page, "#a", "margin-top:100px");
  restyle(cx, page, "#p", "");
  EXPECT_EQ(where(cx, page, "p"), "50 80 10 20");
  EXPECT_EQ(choice(cx, page), 1);
  // Where the recorded option no longer fits, the base styles do.
  restyle(cx, page, "#a", "margin-top:5px");
  EXPECT_EQ(where(cx, page, "p"), "50 15 10 20");
  EXPECT_EQ(choice(cx, page), -1);
}

TEST(Anchor, TheOptionLimitIsNeverBelowFive) {
  // `flip-block` is the fifth entry of #p's list, and then the sixth.
  auto placed = [](const char * list) {
    Page page(kBody,
        std::string(kBase) + kOptions + "#a{margin-top:285px}#p{position-try-fallbacks:" + list + "}", false, true);
    GLAY_Limits limits = {};
    limits.max_position_options = 1;
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = page.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.limits = &limits;
    Context cx(page);
    glay_context_destroy(cx.c);
    cx.c = nullptr;
    EXPECT_EQ(glay_context_create(&o, &cx.c, nullptr), GLAY_OK);
    return where(cx, page, "p");
  };
  EXPECT_EQ(placed("--a,--b,--c,--d,flip-block"), "50 265 10 20");
  // Out of reach, the base styles stay, the box shifted back into its containing block.
  EXPECT_EQ(placed("--a,--b,--c,--d,--e,flip-block"), "50 280 10 20");
}

// Boxes with options nested in one another multiply, so GLAY_Limits::max_position_layouts bounds them together: the
// inner box tries its own only while (1 + 2) * (1 + 2) is within it, and the outer one always does.
TEST(Anchor, NestedOptionsAreBoundedTogether) {
  const std::string sheet = std::string(kBase) +
      "@position-try --t{top:0px}"
      "#o{position:absolute;left:0;top:295px;width:100px;height:20px;position-try-fallbacks:--t}"
      "#i{position:absolute;left:0;top:15px;width:10px;height:10px;position-try-fallbacks:--t}";
  const char * const body = "<div id=cb><div id=o><div id=i></div></div></div>";
  for (uint64_t limit : {(uint64_t)1, (uint64_t)8, (uint64_t)9}) {
    Page page(body, sheet, false, true);
    GLAY_Limits limits = {};
    limits.max_position_layouts = limit;
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = page.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.limits = &limits;
    Context cx(page);
    glay_context_destroy(cx.c);
    cx.c = nullptr;
    ASSERT_EQ(glay_context_create(&o, &cx.c, nullptr), GLAY_OK);
    const std::string tried = "0 0 10 10", kept = "0 15 10 10";
    EXPECT_EQ(where(cx, page, "o"), "0 0 100 20") << limit;
    EXPECT_EQ(where(cx, page, "i"), limit < 9 ? kept : tried) << limit;
    // Once the outer box has no options the inner one is in none: a relayout decides as a layout from nothing does.
    restyle(cx, page, "#o", "top:0px;position-try-fallbacks:none");
    EXPECT_EQ(where(cx, page, "i"), tried) << limit;
    restyle(cx, page, "#o", "");
    EXPECT_EQ(where(cx, page, "i"), limit < 9 ? kept : tried) << limit;
  }
}

TEST(Anchor, PositionVisibilityFollowsTheAnchor) {
  Page page(kBody, std::string(kBase) + kOptions, false, true);
  Context cx(page);
  EXPECT_FALSE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#a", "visibility:hidden");
  EXPECT_TRUE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#p", "position-visibility:always");
  EXPECT_FALSE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#a", "anchor-name:--b");
  restyle(cx, page, "#p", "position-visibility:anchor-valid;top:0;left:anchor(left)");
  EXPECT_TRUE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#a", "");
  EXPECT_FALSE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#p", "position-visibility:no-overflow;height:500px");
  EXPECT_TRUE(force_hidden(cx, page, "p"));
  restyle(cx, page, "#p", "position-visibility:no-overflow");
  EXPECT_FALSE(force_hidden(cx, page, "p"));
}

// #q1 hides with its invisible anchor, #q2 with #q1 and #q3 with #q2. Each comes before the one it anchors to, whose
// containing block is inside its own, so each is found a pass after it.
TEST(Anchor, HidingAChainOfAnchoredBoxesIsHeldToTheRestartLimit) {
  Page page("<div id=cb class=r><div id=q3 class=q></div><div class=r><div id=q2 class=q></div>"
            "<div class=r><div id=a></div><div id=q1 class=q></div></div></div></div>",
      std::string(kBase) + "#a{anchor-name:--a;visibility:hidden;height:10px;width:10px}.r{position:relative}"
                           ".q{position:absolute;width:5px;height:5px;top:anchor(bottom);left:anchor(left)}"
                           "#q1{position-anchor:--a;anchor-name:--b}#q2{position-anchor:--b;anchor-name:--c}"
                           "#q3{position-anchor:--c}",
      false, true);
  auto lay = [&](uint64_t restarts, std::string * field) {
    GLAY_Limits limits = {};
    limits.max_restarts = restarts;
    GLAY_ContextOptions o = glay_context_options_default();
    o.tree = page.t();
    o.registry = registry();
    o.fonts = glay_test_fonts(true);
    o.limits = &limits;
    GLAY_Context * c = nullptr;
    GLAY_Error e{};
    EXPECT_EQ(glay_context_create(&o, &c, &e), GLAY_OK);
    GLAY_Environment env = viewport(800, 600);
    GLAY_LayoutResult * result = nullptr;
    GLAY_Result r = glay_context_layout(c, &env, &result, &e);
    *field = e.field ? e.field : "";
    glay_layout_result_unref(result);
    glay_context_destroy(c);
    return r;
  };
  std::string field;
  EXPECT_EQ(lay(3, &field), GLAY_OK) << field;
  Context cx(page);
  EXPECT_TRUE(force_hidden(cx, page, "q3"));
  EXPECT_EQ(lay(2, &field), GLAY_ERR_LIMIT);
  EXPECT_EQ(field, "max_restarts");
}

TEST(Anchor, AnAnchoredQueryFollowsThePositionOption) {
  Page page(kBody,
      std::string(kBase) + kOptions +
          "#p{container-type:anchored}#c{width:1px;height:1px}@container anchored(fallback:flip-block){#c{width:7px}}",
      false, true);
  Context cx(page);
  EXPECT_EQ(where(cx, page, "c"), "50 10 1 1");
  restyle(cx, page, "#a", "margin-top:285px");
  EXPECT_EQ(where(cx, page, "c"), "50 265 7 1");
  restyle(cx, page, "#a", "margin-top:100px");
  EXPECT_EQ(where(cx, page, "c"), "50 110 1 1");
}

TEST(Anchor, EveryAllocationOfAPositionOptionCanFail) {
  Page page(kBody,
      std::string(kBase) + kOptions +
          "@position-try --w{width:12px}"
          "#a{margin-top:285px}#p{container-type:anchored;position-try-order:most-height;position-try-fallbacks:--w,flip-block}"
          "@container anchored(fallback:--w){#c{width:7px}}",
      false, true);
  fails_everywhere(page);
}

} // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
